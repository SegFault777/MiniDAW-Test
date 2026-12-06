// MiniDAW - a lightweight Logic Pro-inspired digital audio workstation
// Copyright (C) 2026 MiniDAW contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// Session: fifteen more functions borrowed from Logic Pro, Ableton Live and Pro Tools (v0.14).
#include <algorithm>
#include <cmath>
#include <functional>
#include <set>
#include "../dsp/AudioAnalysis.h"
#include "../dsp/AudioOps.h"
#include "../dsp/Stretch.h"
#include "Internal.h"
#include "MidiOps.h"
#include "Session.h"

namespace core {

namespace {

constexpr double kPiF = 3.14159265358979323846;

std::shared_ptr<AudioData> makeAudio(const std::string& name, std::vector<float>&& pcm) {
    auto d = std::make_shared<AudioData>();
    d->name = name;
    d->pcm = std::move(pcm);
    computePeaks(*d);
    return d;
}

Region audioRegionOf(const std::shared_ptr<AudioData>& d, double start, const std::string& name) {
    Region r;
    r.name = name;
    r.start = start;
    r.audio = r.source = d;
    r.offset = r.srcOffset = 0;
    r.frames = r.srcFrames = d->frames();
    return r;
}

const char* const kPitchNames[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

/// The name of the chord that the pitch classes spell ("" when they spell none): triads, suspended chords, sixth and seventh chords.
std::string chordName(const std::set<int>& pcs, int bassPc) {
    struct Type { const char* suffix; std::vector<int> iv; };
    static const Type types[] = {{"", {0, 4, 7}}, {"m", {0, 3, 7}}, {"dim", {0, 3, 6}}, {"aug", {0, 4, 8}}, {"sus2", {0, 2, 7}},
                                 {"sus4", {0, 5, 7}}, {"7", {0, 4, 7, 10}}, {"maj7", {0, 4, 7, 11}}, {"m7", {0, 3, 7, 10}}, {"6", {0, 4, 7, 9}}};
    if (pcs.size() < 3) return {};
    double best = -1e9;
    std::string name;
    for (int root = 0; root < 12; ++root)
        for (const Type& ty : types) {
            int matched = 0;
            for (int iv : ty.iv) if (pcs.count((root + iv) % 12)) ++matched;
            const int missing = int(ty.iv.size()) - matched, extra = int(pcs.size()) - matched;
            const double score = matched - 1.2 * missing - 0.8 * extra + (root == bassPc ? 0.3 : 0.0);
            if (score > best) { best = score; name = std::string(kPitchNames[root]) + ty.suffix; }
        }
    return best >= 2.0 ? name : std::string();
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------- Logic Pro

int Session::audioHitsToMidi(int t, int r, double sensitivity) {
    Region rg;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t < 0 || t >= int(m_tracks.size()) || r < 0 || r >= int(m_tracks[size_t(t)].regions.size())) return 0;
        rg = m_tracks[size_t(t)].regions[size_t(r)];
    }
    if (rg.midi) return 0;
    if (!rg.audio) { message(tr("This audio is still loading.")); return 0; }
    const i64 n = rg.frames;
    if (n < 4410 || rg.offset < 0 || rg.offset + n > rg.audio->frames()) return 0;
    const float* in = rg.audio->pcm.data() + rg.offset * 2;
    const auto marks = dsp::findTransients(in, size_t(n), sensitivity, 2205);
    if (marks.empty()) { message(tr("No transients found. Try a higher sensitivity.")); return 0; }
    struct Hit { size_t p; int pitch; float peak; };
    std::vector<Hit> hits;
    float maxPeak = 1e-6f;
    const double a = 1.0 - std::exp(-2.0 * kPiF * 180.0 / double(kSampleRate));   // a low-pass at 180 Hz tells a kick from the rest
    for (size_t p : marks) {
        const size_t w = std::min<size_t>(2048, size_t(n) - p);
        if (w < 64) continue;
        double E = 0, El = 0, lp = 0;
        int zc = 0;
        float pk = 0, prev = 0;
        for (size_t i = 0; i < w; ++i) {
            const float x = 0.5f * (in[2 * (p + i)] + in[2 * (p + i) + 1]);
            lp += a * (double(x) - lp);
            E += double(x) * x;
            El += lp * lp;
            if (i && ((x >= 0) != (prev >= 0))) ++zc;
            prev = x;
            pk = std::max(pk, std::fabs(x));
        }
        const double low = El / (E + 1e-12), zcr = double(zc) / double(w);
        hits.push_back({p, low > 0.55 ? 36 : zcr > 0.22 ? 42 : 38, pk});    // kick: mostly low; hi-hat: noisy; the rest is a snare
        maxPeak = std::max(maxPeak, pk);
    }
    if (hits.empty()) return 0;
    const auto tm = tempoMap();
    const double base = tm->beatToFrame(rg.start);
    std::vector<Note> notes;
    for (const Hit& h : hits) {
        Note nt;
        nt.pitch = h.pitch;
        nt.start = std::max(0.0, tm->frameToBeat(base + double(h.p)) - rg.start);
        nt.length = h.pitch == 42 ? 0.125 : 0.25;
        nt.velocity = std::clamp(int(35 + 92 * h.peak / maxPeak), 1, 127);
        notes.push_back(nt);
    }
    checkpoint();
    {
        std::lock_guard<std::mutex> l(m_mutex);
        Track nt = makeTrack(TrackType::Instrument, rg.name + " (drums)");
        nt.instrumentId = "drumkit";
        nt.instrument = makeInstrument("drumkit");
        Region mr;
        mr.midi = true;
        mr.name = "Drum hits";
        mr.start = rg.start;
        mr.lengthBeats = std::max(0.25, regionBeats(rg));
        mr.notes = notes;
        nt.regions.push_back(mr);
        m_tracks.push_back(std::move(nt));
    }
    changed(true);
    return int(notes.size());
}

int Session::detectChords(int t, int r) {
    Region rg;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t < 0 || t >= int(m_tracks.size()) || r < 0 || r >= int(m_tracks[size_t(t)].regions.size())) return 0;
        rg = m_tracks[size_t(t)].regions[size_t(r)];
    }
    if (!rg.midi || rg.notes.empty()) return 0;
    const double len = regionBeats(rg);
    std::vector<std::pair<double, std::string>> found;
    std::string cur;
    for (int k = 0; k < int(std::ceil(len - 1e-9)); ++k) {      // one beat at a time
        std::set<int> pcs;
        int lowest = 127;
        for (const Note& n : rg.notes)
            if (n.start < k + 1 - 0.01 && n.start + n.length > k + 0.05) { pcs.insert(n.pitch % 12); lowest = std::min(lowest, n.pitch); }
        const std::string c = pcs.empty() ? std::string() : chordName(pcs, lowest % 12);
        if (!c.empty() && c != cur) { found.push_back({rg.start + k, c}); cur = c; }
    }
    if (found.empty()) { message(tr("No chords found in this region.")); return 0; }
    checkpoint();
    {
        std::lock_guard<std::mutex> l(m_mutex);
        for (const auto& f : found) {
            Marker m;
            m.beat = f.first;
            m.name = f.second;
            const auto it = std::upper_bound(m_markers.begin(), m_markers.end(), m.beat, [](double b, const Marker& x) { return b < x.beat; });
            m_markers.insert(it, m);
        }
    }
    changed(false);
    return int(found.size());
}

bool Session::transposeProject(int semitones) {
    if (semitones == 0) return false;
    const auto tm = tempoMap();
    checkpoint();
    int n = 0;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        for (Track& tr : m_tracks)
            for (Region& rg : tr.regions) {
                if (rg.midi) {
                    if (rg.drummer) continue;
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

int Session::splitStereoRegion(int t, int r) {
    Region rg;
    std::string trackName;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t < 0 || t >= int(m_tracks.size()) || r < 0 || r >= int(m_tracks[size_t(t)].regions.size())) return 0;
        rg = m_tracks[size_t(t)].regions[size_t(r)];
        trackName = m_tracks[size_t(t)].name;
    }
    if (rg.midi || !rg.audio) return 0;
    const i64 n = rg.frames;
    if (n < 16 || rg.offset < 0 || rg.offset + n > rg.audio->frames()) return 0;
    const float* in = rg.audio->pcm.data() + rg.offset * 2;
    std::vector<float> left(size_t(n) * 2), right(size_t(n) * 2);
    for (i64 i = 0; i < n; ++i) {      // 0.7071: the pan law (+3 dB at the side) then gives the original level back
        left[size_t(2 * i)] = left[size_t(2 * i + 1)] = in[2 * i] * 0.70710678f;
        right[size_t(2 * i)] = right[size_t(2 * i + 1)] = in[2 * i + 1] * 0.70710678f;
    }
    const auto dl = makeAudio(rg.name + " L", std::move(left)), dr = makeAudio(rg.name + " R", std::move(right));
    checkpoint();
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t >= int(m_tracks.size()) || r >= int(m_tracks[size_t(t)].regions.size())) return 0;
        Track a = makeTrack(TrackType::Audio, trackName + " L"), b = makeTrack(TrackType::Audio, trackName + " R");
        a.pan = -1.f;
        b.pan = 1.f;
        Region ra = audioRegionOf(dl, rg.start, rg.name + " L"), rb = audioRegionOf(dr, rg.start, rg.name + " R");
        ra.gainDb = rb.gainDb = rg.gainDb;
        ra.fadeIn = rb.fadeIn = rg.fadeIn;
        ra.fadeOut = rb.fadeOut = rg.fadeOut;
        a.regions.push_back(ra);
        b.regions.push_back(rb);
        m_tracks.push_back(std::move(a));
        m_tracks.push_back(std::move(b));
        m_tracks[size_t(t)].regions[size_t(r)].mute = true;       // the two halves replace it
    }
    changed(true);
    return 2;
}

bool Session::setLocatorsFromRegion(int t, int r, bool roundToBars) {
    double a, b;
    const auto tm = tempoMap();
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t < 0 || t >= int(m_tracks.size()) || r < 0 || r >= int(m_tracks[size_t(t)].regions.size())) return false;
        const Region& rg = m_tracks[size_t(t)].regions[size_t(r)];
        a = rg.start;
        b = rg.start + regionBeats(rg);
    }
    if (roundToBars) {
        a = tm->barStart(tm->barAt(a + 1e-6));
        const double e = tm->barStart(tm->barAt(b - 1e-6));
        b = std::fabs(e - b) < 1e-6 ? b : tm->barStart(tm->barAt(b - 1e-6) + 1);
    }
    if (b - a < 0.01) return false;
    setLoop(true, a, b);
    return true;
}

// ---------------------------------------------------------------------------------------------------------------- Ableton Live

bool Session::duplicateLoop() {
    const double A = loopA(), B = loopB(), L = B - A;
    if (L < 0.25) { message(tr("Set the locators first: the right one has to be behind the left one.")); return false; }
    const auto tm = tempoMap();
    std::vector<std::vector<Region>> copies;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        copies.resize(m_tracks.size());
        for (size_t i = 0; i < m_tracks.size(); ++i)
            for (const Region& rg : m_tracks[i].regions) {
                std::vector<Region> pieces{rg};
                for (double cut : {A, B}) {
                    std::vector<Region> next;
                    for (const Region& p : pieces) {
                        Region x, y;
                        if (splitPieces(p, cut, *tm, x, y)) { next.push_back(x); next.push_back(y); }
                        else next.push_back(p);
                    }
                    pieces = std::move(next);
                }
                for (Region& p : pieces)
                    if (p.start >= A - 0.011 && p.start + regionBeats(p) <= B + 0.011) { p.start += L; copies[i].push_back(p); }
            }
    }
    checkpoint();
    insertSilenceImpl(B, L);                      // what is behind the loop makes room
    {
        std::lock_guard<std::mutex> l(m_mutex);
        for (size_t i = 0; i < m_tracks.size() && i < copies.size(); ++i)
            m_tracks[i].regions.insert(m_tracks[i].regions.end(), copies[i].begin(), copies[i].end());
    }
    m_loopB = B + L;                               // the loop is twice as long now
    changed(false);
    return true;
}

int Session::consolidateRegions(int t) {
    const double A = loopA(), B = loopB();
    const bool useRange = B - A >= 0.25;
    const auto tm = tempoMap();
    std::vector<Region> parts;
    std::vector<size_t> idx;
    bool midi = false, audio = false, drummer = false;
    double s0 = 1e18, e0 = -1e18;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t < 0 || t >= int(m_tracks.size())) return 0;
        const auto& regs = m_tracks[size_t(t)].regions;
        for (size_t i = 0; i < regs.size(); ++i) {
            const Region& rg = regs[i];
            const double e = rg.start + regionBeats(rg);
            if (useRange && !(rg.start < B && e > A)) continue;
            idx.push_back(i);
            parts.push_back(rg);
            (rg.midi ? midi : audio) = true;
            drummer = drummer || rg.drummer;
            s0 = std::min(s0, rg.start);
            e0 = std::max(e0, e);
        }
    }
    if (idx.size() < 2) { message(tr("Select the part of the track with the locators: at least two regions have to be inside.")); return 0; }
    if (midi && audio) { message(tr("This track has MIDI and audio regions in that range: they cannot be merged.")); return 0; }
    if (drummer) { message(tr("Drummer regions are generated: bounce or convert them before merging.")); return 0; }
    Region merged;
    if (midi) {
        merged.midi = true;
        merged.name = parts[0].name;
        merged.start = s0;
        merged.lengthBeats = e0 - s0;
        for (const Region& p : parts)
            for (Note n : p.notes) { n.start += p.start - s0; merged.notes.push_back(n); }
        std::stable_sort(merged.notes.begin(), merged.notes.end(), [](const Note& a, const Note& b) { return a.start < b.start; });
    } else {
        const i64 f0 = i64(std::llround(tm->beatToFrame(s0))), f1 = i64(std::llround(tm->beatToFrame(e0)));
        const i64 N = f1 - f0;
        if (N <= 0 || N > i64(kSampleRate) * 3 * 3600) return 0;
        std::vector<float> pcm(size_t(N) * 2, 0.f);
        for (const Region& p : parts) {
            if (p.mute || !p.audio || p.offset < 0 || p.offset + p.frames > p.audio->frames()) continue;
            const i64 off = i64(std::llround(tm->beatToFrame(p.start))) - f0;
            const float lin = p.gainDb == 0.f ? 1.f : dsp::dbToLinear(p.gainDb);
            const float* src = p.audio->pcm.data() + p.offset * 2;
            for (i64 f = 0; f < p.frames; ++f) {
                const i64 d = off + f;
                if (d < 0 || d >= N) continue;
                const float g = lin * dsp::fadeGain(f, p.frames, p.fadeIn, p.fadeOut);
                pcm[size_t(2 * d)] += src[2 * f] * g;
                pcm[size_t(2 * d + 1)] += src[2 * f + 1] * g;
            }
        }
        merged = audioRegionOf(makeAudio(parts[0].name + " (consolidated)", std::move(pcm)), s0, parts[0].name + " (consolidated)");
    }
    checkpoint();
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t >= int(m_tracks.size())) return 0;
        auto& regs = m_tracks[size_t(t)].regions;
        for (size_t k = idx.size(); k-- > 0;) if (idx[k] < regs.size()) regs.erase(regs.begin() + long(idx[k]));
        regs.push_back(merged);
    }
    changed(false);
    return int(idx.size());
}

bool Session::regionSpeed(int t, int r, double factor) {
    factor = std::clamp(factor, 0.25, 4.0);
    Region rg;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t < 0 || t >= int(m_tracks.size()) || r < 0 || r >= int(m_tracks[size_t(t)].regions.size())) return false;
        rg = m_tracks[size_t(t)].regions[size_t(r)];
    }
    if (rg.midi) {
        if (rg.drummer) return false;
        checkpoint();
        {
            std::lock_guard<std::mutex> l(m_mutex);
            if (t >= int(m_tracks.size()) || r >= int(m_tracks[size_t(t)].regions.size())) return false;
            Region& x = m_tracks[size_t(t)].regions[size_t(r)];
            x.lengthBeats = std::max(0.25, x.lengthBeats / factor);
            for (Note& n : x.notes) { n.start /= factor; n.length = std::max(0.01, n.length / factor); }
        }
        changed(false);
        return true;
    }
    if (!rg.audio) { message(tr("This audio is still loading.")); return false; }
    if (rg.flexed()) { message(tr("Speed needs a region that is not time-stretched or transposed.")); return false; }
    const i64 n = rg.frames;
    if (n < 64 || rg.offset < 0 || rg.offset + n > rg.audio->frames()) return false;
    std::vector<float> out = dsp::flex(rg.audio->pcm.data() + rg.offset * 2, size_t(n), 1.0 / factor, 0.0);   // twice as fast: half as long, same pitch
    if (out.size() < 4) return false;
    const auto d = makeAudio(rg.audio->name, std::move(out));
    checkpoint();
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t >= int(m_tracks.size()) || r >= int(m_tracks[size_t(t)].regions.size())) return false;
        Region& x = m_tracks[size_t(t)].regions[size_t(r)];
        x.audio = x.source = d;
        x.offset = x.srcOffset = 0;
        x.frames = x.srcFrames = d->frames();
        x.follow = false;
        x.semitones = 0;
        x.flexBpm = 0;
        x.fadeIn = std::min<i64>(x.fadeIn, x.frames / 2);
        x.fadeOut = std::min<i64>(x.fadeOut, x.frames / 2);
    }
    changed(false);
    return true;
}

bool Session::insertBars(double beat, int bars) {
    bars = std::clamp(bars, 1, 64);
    const auto tm = tempoMap();
    return insertSilence(beat, bars * tm->barLength(tm->barAt(beat)));
}

bool Session::deleteBars(double beat, int bars) {
    bars = std::clamp(bars, 1, 64);
    const auto tm = tempoMap();
    return deleteTime(beat, bars * tm->barLength(tm->barAt(beat)));
}

int Session::convertMelodyToMidi(int t, int r) {
    Region rg;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t < 0 || t >= int(m_tracks.size()) || r < 0 || r >= int(m_tracks[size_t(t)].regions.size())) return 0;
        rg = m_tracks[size_t(t)].regions[size_t(r)];
    }
    if (rg.midi) return 0;
    if (!rg.audio) { message(tr("This audio is still loading.")); return 0; }
    const i64 n = rg.frames;
    if (n < 4410 || rg.offset < 0 || rg.offset + n > rg.audio->frames()) return 0;
    std::vector<float> x(static_cast<size_t>(n));
    const float* in = rg.audio->pcm.data() + rg.offset * 2;
    for (i64 i = 0; i < n; ++i) x[size_t(i)] = 0.5f * (in[2 * i] + in[2 * i + 1]);
    std::vector<size_t> starts = dsp::findTransients(in, size_t(n), 0.5, 4410);
    {   // a note that begins at the very start of the region is not an "onset"
        double e = 0;
        for (size_t i = 0; i < 2048 && i < x.size(); ++i) e += double(x[i]) * x[i];
        if (std::sqrt(e / 2048.0) > 0.02 && (starts.empty() || starts[0] > 4410)) starts.insert(starts.begin(), 0);
    }
    if (starts.empty()) { message(tr("No notes found.")); return 0; }
    struct Seg { size_t s, e; int pitch; float rms; };
    std::vector<Seg> segs;
    float maxRms = 1e-6f;
    for (size_t k = 0; k < starts.size(); ++k) {
        const size_t s = starts[k];
        size_t e = k + 1 < starts.size() ? starts[k + 1] : size_t(n);
        float pk = 0;
        for (size_t i = s; i < e; ++i) pk = std::max(pk, std::fabs(x[i]));
        if (pk < 0.01f) continue;
        while (e > s + 256) {      // cut the silence behind the note
            float bp = 0;
            for (size_t i = e - 256; i < e; ++i) bp = std::max(bp, std::fabs(x[i]));
            if (bp > 0.1f * pk) break;
            e -= 256;
        }
        if (e - s < 2205) continue;
        const size_t ws = s + (e - s) / 4, wn = std::min<size_t>(4096, e - ws);
        if (wn < 1200) continue;
        const int maxLag = int(std::min<size_t>(802, wn / 2));
        std::vector<double> nac(size_t(maxLag) + 2, 0.0);
        double best = 0;
        for (int lag = 29; lag <= maxLag; ++lag) {
            double sxy = 0, sxx = 0, syy = 0;
            for (size_t i = 0; i + size_t(lag) < wn; ++i) {
                const double a = x[ws + i], b = x[ws + i + size_t(lag)];
                sxy += a * b; sxx += a * a; syy += b * b;
            }
            nac[size_t(lag)] = sxy / std::sqrt(sxx * syy + 1e-12);
            best = std::max(best, nac[size_t(lag)]);
        }
        if (best < 0.8) continue;                  // not a clear pitch
        int lag = 29;
        for (int c = 30; c < maxLag; ++c)         // the first peak that is nearly as high as the best one (avoids octave errors)
            if (nac[size_t(c)] >= 0.9 * best && nac[size_t(c)] >= nac[size_t(c) - 1] && nac[size_t(c)] >= nac[size_t(c) + 1]) { lag = c; break; }
        double refined = lag;
        const double y0 = nac[size_t(lag) - 1], y1 = nac[size_t(lag)], y2 = nac[size_t(lag) + 1], den = y0 - 2 * y1 + y2;
        if (std::fabs(den) > 1e-9) refined += 0.5 * (y0 - y2) / den;
        const double hz = double(kSampleRate) / refined;
        double sum2 = 0;
        for (size_t i = s; i < e; ++i) sum2 += double(x[i]) * x[i];
        const float rms = float(std::sqrt(sum2 / double(e - s)));
        segs.push_back({s, e, std::clamp(int(std::lround(69 + 12 * std::log2(hz / 440.0))), 24, 108), rms});
        maxRms = std::max(maxRms, rms);
    }
    if (segs.empty()) { message(tr("No clear melody found: this works for one voice or instrument at a time.")); return 0; }
    const auto tm = tempoMap();
    const double base = tm->beatToFrame(rg.start);
    std::vector<Note> notes;
    for (const Seg& sg : segs) {
        Note nt;
        nt.pitch = sg.pitch;
        nt.start = std::max(0.0, tm->frameToBeat(base + double(sg.s)) - rg.start);
        nt.length = std::max(0.1, tm->frameToBeat(base + double(sg.e)) - tm->frameToBeat(base + double(sg.s)));
        nt.velocity = std::clamp(int(45 + 75 * sg.rms / maxRms), 1, 127);
        notes.push_back(nt);
    }
    checkpoint();
    {
        std::lock_guard<std::mutex> l(m_mutex);
        Track nt = makeTrack(TrackType::Instrument, rg.name + " (melody)");
        Region mr;
        mr.midi = true;
        mr.name = "Melody";
        mr.start = rg.start;
        mr.lengthBeats = std::max(0.25, regionBeats(rg));
        mr.notes = notes;
        nt.regions.push_back(mr);
        m_tracks.push_back(std::move(nt));
    }
    changed(true);
    return int(notes.size());
}

// ---------------------------------------------------------------------------------------------------------------- Pro Tools

int Session::closeGaps(int t) {
    std::vector<std::pair<size_t, double>> moves;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t < 0 || t >= int(m_tracks.size())) return 0;
        const auto& regs = m_tracks[size_t(t)].regions;
        std::vector<size_t> order(regs.size());
        for (size_t i = 0; i < order.size(); ++i) order[i] = i;
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return regs[a].start < regs[b].start; });
        double cursor = regs.empty() ? 0.0 : regs[order[0]].start;
        for (size_t i : order) {
            const Region& rg = regs[i];
            double start = rg.start;
            if (start > cursor + 1e-6) { start = cursor; moves.push_back({i, start}); }
            cursor = std::max(cursor, start + regionBeats(rg));
        }
    }
    if (moves.empty()) return 0;
    checkpoint();
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t >= int(m_tracks.size())) return 0;
        auto& regs = m_tracks[size_t(t)].regions;
        for (const auto& m : moves) if (m.first < regs.size()) regs[m.first].start = m.second;
    }
    changed(false);
    return int(moves.size());
}

bool Session::invertPolarity(int t, int r) {
    return processRegionAudio(t, r, [](const float* in, float* out, i64 frames) { for (i64 i = 0; i < frames * 2; ++i) out[i] = -in[i]; });
}

bool Session::monoMixdown(int t, int r) {
    return processRegionAudio(t, r, [](const float* in, float* out, i64 frames) {
        for (i64 i = 0; i < frames; ++i) out[2 * i] = out[2 * i + 1] = 0.5f * (in[2 * i] + in[2 * i + 1]);
    });
}

bool Session::processRegionAudio(int t, int r, const std::function<void(const float*, float*, i64)>& f) {
    Region rg;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t < 0 || t >= int(m_tracks.size()) || r < 0 || r >= int(m_tracks[size_t(t)].regions.size())) return false;
        rg = m_tracks[size_t(t)].regions[size_t(r)];
    }
    if (rg.midi) return false;
    if (!rg.audio) { message(tr("This audio is still loading.")); return false; }
    if (rg.flexed()) { message(tr("This needs a region that is not time-stretched or transposed.")); return false; }
    const i64 n = rg.frames;
    if (n < 1 || rg.offset < 0 || rg.offset + n > rg.audio->frames()) return false;
    std::vector<float> out(size_t(n) * 2);
    f(rg.audio->pcm.data() + rg.offset * 2, out.data(), n);
    const auto d = makeAudio(rg.audio->name, std::move(out));
    checkpoint();
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t >= int(m_tracks.size()) || r >= int(m_tracks[size_t(t)].regions.size())) return false;
        Region& x = m_tracks[size_t(t)].regions[size_t(r)];
        x.audio = x.source = d;
        x.offset = x.srcOffset = 0;
        x.frames = x.srcFrames = n;
        x.follow = false;
        x.semitones = 0;
        x.flexBpm = 0;
    }
    changed(false);
    return true;
}

int Session::batchFades(int t, i64 fadeInFrames, i64 fadeOutFrames) {
    fadeInFrames = std::max<i64>(0, fadeInFrames);
    fadeOutFrames = std::max<i64>(0, fadeOutFrames);
    int n = 0;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t < 0 || t >= int(m_tracks.size())) return 0;
        for (const Region& rg : m_tracks[size_t(t)].regions) if (!rg.midi && rg.frames > 0) ++n;
    }
    if (n == 0) return 0;
    checkpoint();
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t >= int(m_tracks.size())) return 0;
        for (Region& rg : m_tracks[size_t(t)].regions)
            if (!rg.midi && rg.frames > 0) {
                rg.fadeIn = std::min(fadeInFrames, rg.frames / 2);
                rg.fadeOut = std::min(fadeOutFrames, rg.frames / 2);
            }
    }
    changed(false);
    return n;
}

int Session::removeShortRegions(int t, double minBeats) {
    std::vector<size_t> idx;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t < 0 || t >= int(m_tracks.size())) return 0;
        const auto& regs = m_tracks[size_t(t)].regions;
        for (size_t i = 0; i < regs.size(); ++i) if (regionBeats(regs[i]) < minBeats - 1e-9) idx.push_back(i);
    }
    if (idx.empty()) return 0;
    checkpoint();
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t >= int(m_tracks.size())) return 0;
        auto& regs = m_tracks[size_t(t)].regions;
        for (size_t k = idx.size(); k-- > 0;) if (idx[k] < regs.size()) regs.erase(regs.begin() + long(idx[k]));
    }
    changed(false);
    return int(idx.size());
}

}  // namespace core
