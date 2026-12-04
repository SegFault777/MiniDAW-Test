// MiniDAW - a lightweight Logic Pro-inspired digital audio workstation
// Copyright (C) 2026 MiniDAW contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// Session: features borrowed from Ableton Live, Logic Pro, FL Studio, Pro Tools and Cubase (v0.13).
#include <algorithm>
#include <cmath>
#include <map>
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

bool Session::insertSilence(double beat, double beats) {
    if (beat < 0 || beats < 0.01) return false;
    const auto tm = tempoMap();
    checkpoint();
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
    }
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

}  // namespace core
