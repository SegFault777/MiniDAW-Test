// MiniDAW - a lightweight Logic Pro-inspired digital audio workstation
// Copyright (C) 2026 MiniDAW contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// Session: features borrowed from Ableton Live, Logic Pro, FL Studio, Pro Tools and Cubase (v0.13).
#include <algorithm>
#include <cmath>
#include <map>
#include "../dsp/AudioAnalysis.h"
#include "../dsp/Stretch.h"
#include "Internal.h"
#include "MidiOps.h"
#include "Session.h"

namespace core {

bool Session::flamRegion(int t, int r, double spacing, int velocityPercent) {
    return editNotes(t, r, [&](const std::vector<Note>& n, double) { return flamNotes(n, spacing, velocityPercent); });
}

bool Session::chopRegion(int t, int r, int parts) {
    return editNotes(t, r, [&](const std::vector<Note>& n, double) { return chopNotes(n, parts); });
}

namespace {

using detail::autoValue;

/// Insert Silence on one automation lane: the points behind 'beat' move later; the value at 'beat' is held across the gap.
void insertAutomationGap(std::vector<AutoPoint>& pts, double beat, double beats) {
    if (pts.empty()) return;
    const float v = autoValue(pts, beat, 0.f);
    bool before = false, after = false;
    std::vector<AutoPoint> out;
    for (const AutoPoint& p : pts) {
        if (p.beat < beat - 1e-9) { before = true; out.push_back(p); }
        else { after = true; out.push_back({p.beat + beats, p.value}); }
    }
    auto has = [&](double b) { for (const AutoPoint& p : out) if (std::fabs(p.beat - b) < 1e-9) return true; return false; };
    if (before && after) {
        if (!has(beat)) out.push_back({beat, v});
        if (!has(beat + beats)) out.push_back({beat + beats, v});
    }
    std::stable_sort(out.begin(), out.end(), [](const AutoPoint& a, const AutoPoint& b) { return a.beat < b.beat; });
    pts = std::move(out);
}

/// Delete Time on one automation lane: the points inside [beat, end) go, the later ones move earlier, and the value that was at 'end' starts at 'beat'.
void deleteAutomationSpan(std::vector<AutoPoint>& pts, double beat, double end) {
    if (pts.empty()) return;
    const double beats = end - beat;
    const float v = autoValue(pts, end, 0.f);
    bool dropped = false;
    std::vector<AutoPoint> out;
    for (const AutoPoint& p : pts) {
        if (p.beat < beat - 1e-9) out.push_back(p);
        else if (p.beat >= end - 1e-9) out.push_back({p.beat - beats, p.value});
        else dropped = true;
    }
    if (dropped) {
        bool has = false;
        for (const AutoPoint& p : out) if (std::fabs(p.beat - beat) < 1e-9) has = true;
        if (!has) out.push_back({beat, v});
    }
    std::stable_sort(out.begin(), out.end(), [](const AutoPoint& a, const AutoPoint& b) { return a.beat < b.beat; });
    pts = std::move(out);
}

/// The tempo track after Insert Silence: later points move later; a tempo ramp that crosses the cut is held across the gap.
std::vector<dsp::TempoPoint> tempoAfterInsert(const dsp::TempoMap& tm, double beat, double beats) {
    std::vector<dsp::TempoPoint> out;
    const dsp::TempoPoint* gov = nullptr;
    bool laterPoint = false;
    for (const dsp::TempoPoint& p : tm.tempoPoints()) {
        if (p.beat <= 1e-9 || p.beat < beat - 1e-9) { out.push_back(p); gov = &p; }
        else { out.push_back({p.beat + beats, p.bpm, p.ramp}); laterPoint = true; }
    }
    auto has = [&](double b) { for (const auto& p : out) if (std::fabs(p.beat - b) < 1e-9) return true; return false; };
    if (gov && gov->ramp && laterPoint && beat > 1e-9) {
        const double bpm = tm.bpmAt(beat);
        if (!has(beat)) out.push_back({beat, bpm, false});
        if (!has(beat + beats)) out.push_back({beat + beats, bpm, true});
    }
    std::stable_sort(out.begin(), out.end(), [](const dsp::TempoPoint& a, const dsp::TempoPoint& b) { return a.beat < b.beat; });
    return out;
}

/// The tempo track after Delete Time: points inside the span go, later ones move earlier, and the tempo in force at the end of the span starts at its beginning.
std::vector<dsp::TempoPoint> tempoAfterDelete(const dsp::TempoMap& tm, double beat, double end) {
    const double beats = end - beat;
    std::vector<dsp::TempoPoint> out;
    const dsp::TempoPoint* govAtEnd = nullptr;
    bool govRemoved = false;
    for (const dsp::TempoPoint& p : tm.tempoPoints()) {
        if (p.beat <= end + 1e-9) govAtEnd = &p;
        if (p.beat <= 1e-9 || p.beat < beat + 1e-9) out.push_back(p);                  // before the span (a point at its start stays)
        else if (p.beat >= end - 1e-9) out.push_back({p.beat - beats, p.bpm, p.ramp});   // behind it
    }
    if (govAtEnd && govAtEnd->beat > beat + 1e-9 && govAtEnd->beat < end - 1e-9) govRemoved = true;
    if (govRemoved) {
        bool has = false;
        for (auto& p : out) if (std::fabs(p.beat - beat) < 1e-9) { p.bpm = govAtEnd->bpm; p.ramp = govAtEnd->ramp; has = true; }
        if (!has) out.push_back({beat, govAtEnd->bpm, govAtEnd->ramp});
    }
    std::stable_sort(out.begin(), out.end(), [](const dsp::TempoPoint& a, const dsp::TempoPoint& b) { return a.beat < b.beat; });
    return out;
}

}  // namespace

bool Session::insertSilenceImpl(double beat, double beats) {
    if (beat < 0 || beats < 0.01) return false;
    const auto tm = tempoMap();
    bool any = false;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        for (Track& tr : m_tracks) {
            std::vector<Region> out;
            for (const Region& rg : tr.regions) {
                Region a, b;
                if (splitPieces(rg, beat, *tm, a, b)) { out.push_back(a); out.push_back(b); }
                else out.push_back(rg);
            }
            for (Region& rg : out)
                if (rg.start >= beat - 1e-9) { rg.start += beats; any = true; }
            tr.regions = std::move(out);
        }
        for (Marker& m : m_markers)
            if (m.beat >= beat - 1e-9) { m.beat += beats; any = true; }
        for (Track& tr : m_tracks)
            for (AutoParam ap : {AutoParam::Volume, AutoParam::Pan, AutoParam::SendA, AutoParam::SendB}) {
                const size_t before = tr.autoOf(ap).size();
                const auto old = tr.autoOf(ap);
                insertAutomationGap(tr.autoOf(ap), beat, beats);
                if (tr.autoOf(ap).size() != before || (!old.empty() && old.back().beat != tr.autoOf(ap).back().beat)) any = true;
            }
    }
    {   // the tempo track moves with the music
        const auto pts = tempoAfterInsert(*tm, beat, beats);
        const auto& cur = tm->tempoPoints();
        bool same = pts.size() == cur.size();
        for (size_t i = 0; same && i < pts.size(); ++i) same = std::fabs(pts[i].beat - cur[i].beat) < 1e-9 && pts[i].bpm == cur[i].bpm && pts[i].ramp == cur[i].ramp;
        if (!same) { setTempoPoints(pts, true); any = true; }
    }
    return any;
}

bool Session::insertSilence(double beat, double beats) {
    if (beat < 0 || beats < 0.01) return false;
    checkpoint();
    const bool any = insertSilenceImpl(beat, beats);
    changed(false);
    return any;
}

bool Session::deleteTime(double beat, double beats) {
    if (beat < 0 || beats < 0.01) return false;
    const double end = beat + beats;
    const auto tm = tempoMap();
    checkpoint();
    bool any = false;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        for (Track& tr : m_tracks) {
            std::vector<Region> out;
            for (const Region& rg0 : tr.regions) {
                std::vector<Region> pieces{rg0};
                for (double cut : {beat, end}) {
                    std::vector<Region> next;
                    for (const Region& p : pieces) {
                        Region a, b;
                        if (splitPieces(p, cut, *tm, a, b)) { next.push_back(a); next.push_back(b); }
                        else next.push_back(p);
                    }
                    pieces = std::move(next);
                }
                for (Region& p : pieces) {
                    const double pend = p.start + regionBeats(p);
                    if (p.start >= beat - 1e-9 && pend <= end + 1e-9) { any = true; continue; }   // inside the span: gone
                    if (p.start >= end - 1e-9) { p.start -= beats; any = true; }
                    out.push_back(std::move(p));
                }
            }
            tr.regions = std::move(out);
        }
        for (Marker& m : m_markers) {
            if (m.beat >= end) { m.beat -= beats; any = true; }
            else if (m.beat > beat) { m.beat = beat; any = true; }
        }
        for (Track& tr : m_tracks)
            for (AutoParam ap : {AutoParam::Volume, AutoParam::Pan, AutoParam::SendA, AutoParam::SendB}) {
                const auto old = tr.autoOf(ap);
                deleteAutomationSpan(tr.autoOf(ap), beat, end);
                const auto& now = tr.autoOf(ap);
                bool same = old.size() == now.size();
                for (size_t i = 0; same && i < old.size(); ++i) same = old[i].beat == now[i].beat && old[i].value == now[i].value;
                if (!same) any = true;
            }
    }
    {
        const auto pts = tempoAfterDelete(*tm, beat, end);
        const auto& cur = tm->tempoPoints();
        bool same = pts.size() == cur.size();
        for (size_t i = 0; same && i < pts.size(); ++i) same = std::fabs(pts[i].beat - cur[i].beat) < 1e-9 && pts[i].bpm == cur[i].bpm && pts[i].ramp == cur[i].ramp;
        if (!same) { setTempoPoints(pts, true); any = true; }
    }
    changed(false);
    return any;
}

bool Session::fitRegionToLocators(int t, int r) {
    const double a = loopA(), b = loopB();
    if (b - a < 0.25) { message(tr("Set the locators first: the right one has to be behind the left one.")); return false; }
    const auto tm = tempoMap();
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t < 0 || t >= int(m_tracks.size()) || r < 0 || r >= int(m_tracks[size_t(t)].regions.size())) return false;
        const Region& rg = m_tracks[size_t(t)].regions[size_t(r)];
        if (rg.midi || !rg.source || rg.srcFrames < 64) return false;
    }
    checkpoint();
    {
        std::lock_guard<std::mutex> l(m_mutex);
        Region& rg = m_tracks[size_t(t)].regions[size_t(r)];
        const double seconds = double(rg.srcFrames) / double(kSampleRate);
        const double startSec = tm->beatToFrame(a) / double(kSampleRate), endSec = tm->beatToFrame(b) / double(kSampleRate);
        rg.start = a;
        rg.follow = true;
        // the stretched copy is source * (sourceBpm / projectBpm), so its length in seconds is seconds * sourceBpm / projectBpm:
        // choose sourceBpm so that it lasts exactly as long as the locator span at the tempo of its start
        const double bpm = tm->bpmAt(a);
        rg.sourceBpm = std::clamp(bpm * (endSec - startSec) / seconds, 10.0, 1000.0);
        applyFlex(rg, bpm);
    }
    changed(false);
    return true;
}

int Session::separateRegionAtLocators(int t, int r) {
    const double a = loopA(), b = loopB();
    const auto tm = tempoMap();
    std::vector<Region> pieces;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t < 0 || t >= int(m_tracks.size()) || r < 0 || r >= int(m_tracks[size_t(t)].regions.size())) return 0;
        pieces.push_back(m_tracks[size_t(t)].regions[size_t(r)]);
        for (double cut : {a, b}) {
            std::vector<Region> next;
            for (const Region& p : pieces) {
                Region x, y;
                if (splitPieces(p, cut, *tm, x, y)) { next.push_back(x); next.push_back(y); }
                else next.push_back(p);
            }
            pieces = std::move(next);
        }
    }
    if (pieces.size() < 2) return 0;
    checkpoint();
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t >= int(m_tracks.size()) || r >= int(m_tracks[size_t(t)].regions.size())) return 0;
        auto& regs = m_tracks[size_t(t)].regions;
        regs[size_t(r)] = pieces[0];
        regs.insert(regs.begin() + r + 1, pieces.begin() + 1, pieces.end());
    }
    changed(false);
    return int(pieces.size());
}

bool Session::trimRegionToLocators(int t, int r) {
    const double a = loopA(), b = loopB();
    if (b - a < 0.01) return false;
    const auto tm = tempoMap();
    Region keep;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t < 0 || t >= int(m_tracks.size()) || r < 0 || r >= int(m_tracks[size_t(t)].regions.size())) return false;
        std::vector<Region> pieces{m_tracks[size_t(t)].regions[size_t(r)]};
        for (double cut : {a, b}) {
            std::vector<Region> next;
            for (const Region& p : pieces) {
                Region x, y;
                if (splitPieces(p, cut, *tm, x, y)) { next.push_back(x); next.push_back(y); }
                else next.push_back(p);
            }
            pieces = std::move(next);
        }
        bool found = false;
        for (const Region& p : pieces) {
            const double pend = p.start + regionBeats(p);
            if (p.start >= a - 0.011 && pend <= b + 0.011 && pend - p.start > 0.005) { keep = p; found = true; break; }
        }
        if (!found) return false;
        if (pieces.size() == 1) return false;   // already inside the locators
    }
    checkpoint();
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t >= int(m_tracks.size()) || r >= int(m_tracks[size_t(t)].regions.size())) return false;
        m_tracks[size_t(t)].regions[size_t(r)] = keep;
    }
    changed(false);
    return true;
}

int Session::autoCrossfade(int t) {
    const auto tm = tempoMap();
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t < 0 || t >= int(m_tracks.size())) return 0;
    }
    checkpoint();
    int n = 0;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        auto& regs = m_tracks[size_t(t)].regions;
        std::vector<size_t> order;
        for (size_t i = 0; i < regs.size(); ++i) if (!regs[i].midi && regs[i].audio && regs[i].frames > 0) order.push_back(i);
        std::sort(order.begin(), order.end(), [&](size_t x, size_t y) { return regs[x].start < regs[y].start; });
        for (size_t k = 0; k + 1 < order.size(); ++k) {
            Region& first = regs[order[k]];
            Region& second = regs[order[k + 1]];
            const double firstEnd = first.start + regionBeats(first);
            if (second.start >= firstEnd - 1e-6) continue;   // no overlap
            const i64 overlap = i64(std::llround(tm->beatToFrame(firstEnd) - tm->beatToFrame(second.start)));
            const i64 len = std::min({overlap, first.frames, second.frames});
            if (len < 2) continue;
            first.fadeOut = len;
            second.fadeIn = len;
            ++n;
        }
    }
    changed(false);
    if (n == 0) message(tr("No audio regions overlap on this track."));
    return n;
}

bool Session::transposeTrack(int t, int semitones) {
    if (semitones == 0) return false;
    const auto tm = tempoMap();
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t < 0 || t >= int(m_tracks.size())) return false;
    }
    checkpoint();
    int n = 0;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        for (Region& rg : m_tracks[size_t(t)].regions) {
            if (rg.midi) {
                if (rg.drummer) continue;   // generated drum notes: pitch is the instrument, not a melody
                rg.notes = transposeNotes(rg.notes, semitones);
                ++n;
            } else if (rg.source) {
                rg.semitones = std::clamp(rg.semitones + semitones, -24.0, 24.0);
                applyFlex(rg, tm->bpmAt(rg.start));
                ++n;
            }
        }
    }
    changed(false);
    return n > 0;
}

int Session::dissolveRegionByPitch(int t, int r) {
    std::vector<Region> made;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t < 0 || t >= int(m_tracks.size()) || r < 0 || r >= int(m_tracks[size_t(t)].regions.size())) return 0;
        const Region& rg = m_tracks[size_t(t)].regions[size_t(r)];
        if (!rg.midi) return 0;
        std::map<int, std::vector<Note>> byPitch;
        for (const Note& n : rg.notes) byPitch[n.pitch].push_back(n);
        if (byPitch.size() < 2 || byPitch.size() > 48) return 0;
        for (auto& kv : byPitch) {
            Region c = rg;
            c.drummer = false;
            c.notes = kv.second;
            c.name = rg.name + " " + noteName(kv.first % 12) + std::to_string(kv.first / 12 - 1);
            made.push_back(std::move(c));
        }
    }
    checkpoint();
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t >= int(m_tracks.size()) || r >= int(m_tracks[size_t(t)].regions.size())) return 0;
        auto& regs = m_tracks[size_t(t)].regions;
        regs[size_t(r)] = made[0];
        regs.insert(regs.begin() + r + 1, made.begin() + 1, made.end());
    }
    changed(false);
    return int(made.size());
}

int Session::swipeComp(int t, int r, double beatA, double beatB) {
    const auto tm = tempoMap();
    std::vector<Region> out;
    int muted = 0;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t < 0 || t >= int(m_tracks.size()) || r < 0 || r >= int(m_tracks[size_t(t)].regions.size())) return -1;
        const auto& regs = m_tracks[size_t(t)].regions;
        const Region& chosen = regs[size_t(r)];
        if (chosen.midi || !chosen.audio || chosen.frames <= 0) return -1;
        const double cEnd = chosen.start + regionBeats(chosen);
        double a = beatA, b = beatB;
        if (b <= a) { a = chosen.start; b = cEnd; }
        a = std::max(a, chosen.start);
        b = std::min(b, cEnd);
        if (b - a < 0.01) return -1;
        for (size_t i = 0; i < regs.size(); ++i) {
            const Region& rg = regs[i];
            if (rg.midi || !rg.audio || rg.frames <= 0) { out.push_back(rg); continue; }
            std::vector<Region> pieces{rg};
            for (double cut : {a, b}) {
                std::vector<Region> next;
                for (const Region& p : pieces) {
                    Region x, y;
                    if (splitPieces(p, cut, *tm, x, y)) { next.push_back(x); next.push_back(y); }
                    else next.push_back(p);
                }
                pieces = std::move(next);
            }
            for (Region& p : pieces) {
                const double pEnd = p.start + regionBeats(p);
                const bool inside = p.start >= a - 0.011 && pEnd <= b + 0.011;
                if (inside) {
                    if (i == size_t(r)) {
                        p.mute = false;
                        p.fadeIn = std::max<i64>(p.fadeIn, std::min<i64>(220, p.frames / 2));    // 5 ms: clean edges where the takes meet
                        p.fadeOut = std::max<i64>(p.fadeOut, std::min<i64>(220, p.frames / 2));
                    } else if (!p.mute) { p.mute = true; ++muted; }
                }
                out.push_back(std::move(p));
            }
        }
    }
    checkpoint();
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t >= int(m_tracks.size())) return -1;
        m_tracks[size_t(t)].regions = std::move(out);
    }
    changed(false);
    return muted;
}

int Session::flattenComp(int t) {
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t < 0 || t >= int(m_tracks.size())) return 0;
    }
    checkpoint();
    int removed = 0;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        auto& regs = m_tracks[size_t(t)].regions;
        std::vector<Region> keep;
        for (const Region& rg : regs) {
            bool covered = false;
            if (!rg.midi && rg.audio && rg.mute) {
                const double s0 = rg.start, e0 = rg.start + regionBeats(rg);
                for (const Region& o : regs)
                    if (!o.midi && o.audio && !o.mute && o.start < e0 - 1e-6 && o.start + regionBeats(o) > s0 + 1e-6) { covered = true; break; }
            }
            if (covered) ++removed; else keep.push_back(rg);
        }
        regs = std::move(keep);
    }
    changed(false);
    if (removed == 0) message(tr("There are no muted takes under playing regions on this track."));
    return removed;
}

int Session::elasticQuantize(int t, int r, double gridBeats, double sensitivity, double strength) {
    gridBeats = std::clamp(gridBeats, 1.0 / 64.0, 4.0);
    strength = std::clamp(strength, 0.0, 1.0);
    Region rg;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t < 0 || t >= int(m_tracks.size()) || r < 0 || r >= int(m_tracks[size_t(t)].regions.size())) return 0;
        rg = m_tracks[size_t(t)].regions[size_t(r)];
    }
    if (rg.midi) return 0;
    if (!rg.audio) { message(tr("This audio is still loading.")); return 0; }
    if (rg.flexed()) { message(tr("Elastic Quantize needs a region that is not time-stretched or transposed.")); return 0; }
    const i64 n = rg.frames;
    if (n < 4410 || rg.offset < 0 || rg.offset + n > rg.audio->frames()) return 0;
    const float* in = rg.audio->pcm.data() + rg.offset * 2;
    const auto marks = dsp::findTransients(in, size_t(n), sensitivity, 1323);   // 30 ms apart at least
    if (marks.empty()) { message(tr("No transients found. Try a higher sensitivity.")); return 0; }
    const auto tm = tempoMap();
    const double base = tm->beatToFrame(rg.start);
    constexpr double kMinSeg = 441;      // no stretch is allowed to squeeze a part below 10 ms
    constexpr double kLo = 0.25, kHi = 4.0;
    std::vector<double> src{0.0}, dst{0.0};   // anchors: where a hit is now, where it should be
    int moved = 0;
    for (size_t p : marks) {
        const double now = double(p);
        if (now < kMinSeg || now > double(n) - kMinSeg) continue;
        const double beat = tm->frameToBeat(base + now);
        const double grid = std::round(beat / gridBeats) * gridBeats;
        double want = tm->beatToFrame(beat + (grid - beat) * strength) - base;
        const double prevS = src.back(), prevD = dst.back();
        // keep the stretch of the part before this hit, and of the part after it, within sane limits
        double lo = prevD + (now - prevS) * kLo, hi = prevD + (now - prevS) * kHi;
        lo = std::max(lo, prevD + kMinSeg);
        const double rest = double(n) - now;
        lo = std::max(lo, double(n) - rest * kHi);
        hi = std::min(hi, double(n) - rest * kLo);
        if (lo > hi) continue;
        want = std::clamp(want, lo, hi);
        if (std::fabs(want - now) > 1.0) ++moved;
        src.push_back(now);
        dst.push_back(want);
    }
    if (moved == 0) return 0;
    src.push_back(double(n));
    dst.push_back(double(n));
    std::vector<float> pcm;
    pcm.reserve(size_t(n) * 2 + 64);
    for (size_t k = 0; k + 1 < src.size(); ++k) {
        const size_t a = size_t(std::llround(src[k])), b = size_t(std::llround(src[k + 1]));
        if (b <= a) continue;
        const double want = std::max(1.0, std::round(dst[k + 1]) - std::round(dst[k]));
        std::vector<float> seg;
        if (std::fabs(want - double(b - a)) < 0.5) seg.assign(in + a * 2, in + b * 2);
        else seg = dsp::flex(in + a * 2, b - a, want / double(b - a), 0.0);
        const size_t wf = size_t(want);
        seg.resize(wf * 2, 0.f);     // flex may be a frame or two off
        pcm.insert(pcm.end(), seg.begin(), seg.end());
    }
    pcm.resize(size_t(n) * 2, 0.f);
    auto d = std::make_shared<AudioData>();
    d->name = rg.audio->name;
    d->pcm = std::move(pcm);
    computePeaks(*d);
    checkpoint();
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t >= int(m_tracks.size()) || r >= int(m_tracks[size_t(t)].regions.size())) return 0;
        Region& x = m_tracks[size_t(t)].regions[size_t(r)];
        x.audio = x.source = d;
        x.offset = x.srcOffset = 0;
        x.frames = x.srcFrames = n;
        x.follow = false;
        x.semitones = 0;
        x.flexBpm = 0;
    }
    changed(false);
    return moved;
}

}  // namespace core
