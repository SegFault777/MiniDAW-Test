// MiniDAW - a lightweight Logic Pro-inspired digital audio workstation
// Copyright (C) 2026 MiniDAW contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// Session: beat markers of audio regions (v0.15): finding the hits, moving a single hit, and groove correction of audio.
#include <algorithm>
#include <cmath>
#include <functional>
#include "../dsp/AudioAnalysis.h"
#include "../dsp/Stretch.h"
#include "Internal.h"
#include "MidiOps.h"
#include "Session.h"

namespace core {

namespace {

constexpr size_t kMinGap = 1323;        // hits closer than 30 ms are one hit
constexpr double kMinSeg = 441;         // no stretch is allowed to squeeze a part below 10 ms
constexpr double kLo = 0.25, kHi = 4.0; // ... or to stretch it more than 4 times

/// Renders the audio with every part between two anchors stretched from its source length to its target length. The result is 'n' frames.
std::vector<float> renderWarp(const float* in, i64 n, const std::vector<double>& src, const std::vector<double>& dst) {
    std::vector<float> pcm;
    pcm.reserve(size_t(n) * 2 + 64);
    for (size_t k = 0; k + 1 < src.size(); ++k) {
        const size_t a = size_t(std::llround(src[k])), b = size_t(std::llround(src[k + 1]));
        if (b <= a) continue;
        const double want = std::max(1.0, std::round(dst[k + 1]) - std::round(dst[k]));
        std::vector<float> seg;
        if (std::fabs(want - double(b - a)) < 0.5) seg.assign(in + a * 2, in + b * 2);
        else seg = dsp::flex(in + a * 2, b - a, want / double(b - a), 0.0);
        seg.resize(size_t(want) * 2, 0.f);   // flex may be a frame or two off
        pcm.insert(pcm.end(), seg.begin(), seg.end());
    }
    pcm.resize(size_t(n) * 2, 0.f);
    return pcm;
}

/// nullptr when the region can be warped; otherwise the reason (empty = nothing to say).
const char* warpProblem(const Region& rg, i64 n, const char* notFlexed) {
    if (rg.midi) return "";
    if (!rg.audio) return "This audio is still loading.";
    if (rg.flexed()) return notFlexed;
    return (n >= 4410 && rg.offset >= 0 && rg.offset + n <= rg.audio->frames()) ? nullptr : "";
}

}  // namespace

std::vector<i64> Session::beatMarkers(int t, int r, double sensitivity, bool syllables) const {
    Region rg;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t < 0 || t >= int(m_tracks.size()) || r < 0 || r >= int(m_tracks[size_t(t)].regions.size())) return {};
        rg = m_tracks[size_t(t)].regions[size_t(r)];
    }
    if (rg.midi || !rg.audio || rg.flexed() || rg.frames < 4410 || rg.offset < 0 || rg.offset + rg.frames > rg.audio->frames()) return {};
    const float* pcmIn = rg.audio->pcm.data() + rg.offset * 2;
    const auto marks = syllables ? dsp::findSyllables(pcmIn, size_t(rg.frames), std::clamp(sensitivity, 0.0, 1.0)) : dsp::findTransients(pcmIn, size_t(rg.frames), std::clamp(sensitivity, 0.0, 1.0), kMinGap);
    std::vector<i64> out;
    for (size_t p : marks) out.push_back(i64(p));
    return out;
}

bool Session::moveBeat(int t, int r, i64 fromFrame, i64 toFrame, double sensitivity, bool syllables) {
    Region rg;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t < 0 || t >= int(m_tracks.size()) || r < 0 || r >= int(m_tracks[size_t(t)].regions.size())) return false;
        rg = m_tracks[size_t(t)].regions[size_t(r)];
    }
    const i64 n = rg.frames;
    if (const char* why = warpProblem(rg, n, "Moving a beat needs a region that is not time-stretched or transposed.")) { if (*why) message(tr(why)); return false; }
    const float* in = rg.audio->pcm.data() + rg.offset * 2;
    const auto marks = syllables ? dsp::findSyllables(in, size_t(n), std::clamp(sensitivity, 0.0, 1.0)) : dsp::findTransients(in, size_t(n), std::clamp(sensitivity, 0.0, 1.0), kMinGap);
    // the hit that is moved: the nearest one (within 50 ms), else the point itself
    double m = double(fromFrame);
    {
        double best = 2205;
        for (size_t p : marks) if (std::fabs(double(p) - double(fromFrame)) < best) { best = std::fabs(double(p) - double(fromFrame)); m = double(p); }
    }
    if (m < kMinSeg || m > double(n) - kMinSeg) return false;
    double prev = 0, next = double(n);
    for (size_t p : marks) {
        const double d = double(p);
        if (d < m - kMinGap + 1) prev = std::max(prev, d);
        if (d > m + kMinGap - 1) { next = std::min(next, d); }
    }
    // where it may go: both parts next to it keep a stretch between 1/4 and 4 and at least 10 ms
    double lo = std::max({prev + kMinSeg, prev + (m - prev) * kLo, next - (next - m) * kHi});
    double hi = std::min({next - kMinSeg, prev + (m - prev) * kHi, next - (next - m) * kLo});
    if (lo > hi) return false;
    const double to = std::clamp(double(toFrame), lo, hi);
    if (std::fabs(to - m) < 1.0) return false;
    std::vector<double> src{0.0}, dst{0.0};
    auto add = [&](double s, double d) { if (s > src.back() + 0.5) { src.push_back(s); dst.push_back(d); } };
    add(prev, prev); add(m, to); add(next, next); add(double(n), double(n));
    auto d = std::make_shared<AudioData>();
    d->name = rg.audio->name;
    d->pcm = renderWarp(in, n, src, dst);
    computePeaks(*d);
    checkpoint();
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t >= int(m_tracks.size()) || r >= int(m_tracks[size_t(t)].regions.size())) return false;
        Region& x = m_tracks[size_t(t)].regions[size_t(r)];
        x.audio = x.source = d;
        x.offset = x.srcOffset = 0;
        x.frames = x.srcFrames = n;
        x.follow = false; x.semitones = 0; x.flexBpm = 0;
    }
    changed(false);
    return true;
}

int Session::grooveCorrectAudio(int t, int r, double sensitivity, double strength) {
    strength = std::clamp(strength, 0.0, 1.0);
    if (!m_groove.valid()) { message(tr("There is no groove template yet. Make one from a MIDI region first (Make Groove Template).")); return 0; }
    Region rg;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t < 0 || t >= int(m_tracks.size()) || r < 0 || r >= int(m_tracks[size_t(t)].regions.size())) return 0;
        rg = m_tracks[size_t(t)].regions[size_t(r)];
    }
    const i64 n = rg.frames;
    if (const char* why = warpProblem(rg, n, "Groove correction needs a region that is not time-stretched or transposed.")) { if (*why) message(tr(why)); return 0; }
    const float* in = rg.audio->pcm.data() + rg.offset * 2;
    const auto marks = dsp::findTransients(in, size_t(n), std::clamp(sensitivity, 0.0, 1.0), kMinGap);
    if (marks.empty()) { message(tr("No transients found. Try a higher sensitivity.")); return 0; }
    const auto tm = tempoMap();
    const double base = tm->beatToFrame(rg.start);
    std::vector<double> src{0.0}, dst{0.0};
    int moved = 0;
    for (size_t p : marks) {
        const double now = double(p);
        if (now < kMinSeg || now > double(n) - kMinSeg) continue;
        const double beat = tm->frameToBeat(base + now) - rg.start;   // beats from the start of the region, as the groove was made from MIDI regions
        Note nt; nt.start = std::max(0.0, beat);
        const double target = applyGroove({nt}, m_groove, strength).front().start;
        double want = tm->beatToFrame(rg.start + target) - base;
        const double prevS = src.back(), prevD = dst.back();
        double lo = std::max(prevD + (now - prevS) * kLo, prevD + kMinSeg), hi = prevD + (now - prevS) * kHi;
        const double rest = double(n) - now;
        lo = std::max(lo, double(n) - rest * kHi);
        hi = std::min(hi, double(n) - rest * kLo);
        if (lo > hi) continue;
        want = std::clamp(want, lo, hi);
        if (std::fabs(want - now) > 1.0) ++moved;
        src.push_back(now); dst.push_back(want);
    }
    if (moved == 0) return 0;
    src.push_back(double(n)); dst.push_back(double(n));
    auto d = std::make_shared<AudioData>();
    d->name = rg.audio->name;
    d->pcm = renderWarp(in, n, src, dst);
    computePeaks(*d);
    checkpoint();
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t >= int(m_tracks.size()) || r >= int(m_tracks[size_t(t)].regions.size())) return 0;
        Region& x = m_tracks[size_t(t)].regions[size_t(r)];
        x.audio = x.source = d;
        x.offset = x.srcOffset = 0;
        x.frames = x.srcFrames = n;
        x.follow = false; x.semitones = 0; x.flexBpm = 0;
    }
    changed(false);
    return moved;
}

}  // namespace core
