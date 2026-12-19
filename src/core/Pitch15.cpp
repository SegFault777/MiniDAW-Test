// MiniDAW - a lightweight Logic Pro-inspired digital audio workstation
// Copyright (C) 2026 MiniDAW contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// Session: vocal pitch (v0.15): finding the sung notes of an audio region and correcting the pitch of a section or of whole notes.
#include <algorithm>
#include <cmath>
#include <limits>
#include "../dsp/AudioAnalysis.h"
#include "../dsp/Stretch.h"
#include "Internal.h"
#include "Session.h"

namespace core {

namespace {

struct Shift { i64 a, b; double semitones; };

/// The region audio with every [a, b) of 'shifts' moved in pitch (the length does not change). The edges of a part are blended with the
/// untouched audio over up to 10 ms so that the join does not click.
std::vector<float> shiftParts(const std::vector<float>& in, const std::vector<Shift>& shifts, bool formants) {
    std::vector<float> out = in;
    const i64 n = i64(in.size() / 2);
    for (const Shift& sh : shifts) {
        const i64 a = std::clamp<i64>(sh.a, 0, n), b = std::clamp<i64>(sh.b, 0, n);
        if (b - a < 64) continue;
        std::vector<float> seg = formants ? dsp::shiftPitchFormant(in.data() + a * 2, size_t(b - a), sh.semitones) : dsp::flex(in.data() + a * 2, size_t(b - a), 1.0, sh.semitones);
        seg.resize(size_t(b - a) * 2, 0.f);
        const i64 e = std::min<i64>(441, (b - a) / 4);
        for (i64 i = 0; i < b - a; ++i) {
            float w = 1.f;
            if (i < e) w = float(i + 1) / float(e + 1);
            else if (i >= b - a - e) w = float(b - a - i) / float(e + 1);
            for (int c = 0; c < 2; ++c) out[size_t(2 * (a + i) + c)] = in[size_t(2 * (a + i) + c)] * (1.f - w) + seg[size_t(2 * i + c)] * w;
        }
    }
    return out;
}

}  // namespace

std::vector<dsp::PitchSegment> Session::pitchNotes(int t, int r) const {
    Region rg;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t < 0 || t >= int(m_tracks.size()) || r < 0 || r >= int(m_tracks[size_t(t)].regions.size())) return {};
        rg = m_tracks[size_t(t)].regions[size_t(r)];
    }
    if (rg.midi || !rg.audio || rg.flexed() || rg.frames < 4096 || rg.offset < 0 || rg.offset + rg.frames > rg.audio->frames()) return {};
    return dsp::segmentPitch(dsp::trackPitch(rg.audio->pcm.data() + rg.offset * 2, size_t(rg.frames)));
}

/// Builds the new audio of the region from 'shifts' (computed from the used part) and puts it in as one undo step.
static bool commitShifts(Session& s, std::mutex& mtx, std::vector<Track>& tracks, int t, int r, const std::vector<Shift>& shifts, bool formants,
                         const std::function<void()>& checkpoint, const std::function<void()>& changed) {
    (void)s;
    Region rg;
    {
        std::lock_guard<std::mutex> l(mtx);
        rg = tracks[size_t(t)].regions[size_t(r)];
    }
    const i64 n = rg.frames;
    std::vector<float> in(rg.audio->pcm.begin() + rg.offset * 2, rg.audio->pcm.begin() + (rg.offset + n) * 2);
    auto d = std::make_shared<AudioData>();
    d->name = rg.audio->name;
    d->pcm = shiftParts(in, shifts, formants);
    computePeaks(*d);
    checkpoint();
    {
        std::lock_guard<std::mutex> l(mtx);
        if (t >= int(tracks.size()) || r >= int(tracks[size_t(t)].regions.size())) return false;
        Region& x = tracks[size_t(t)].regions[size_t(r)];
        x.audio = x.source = d;
        x.offset = x.srcOffset = 0;
        x.frames = x.srcFrames = n;
        x.follow = false; x.semitones = 0; x.flexBpm = 0;
    }
    changed();
    return true;
}

#define MD_PITCH_PREP()                                                                                                                    \
    Region rg;                                                                                                                             \
    {                                                                                                                                      \
        std::lock_guard<std::mutex> l(m_mutex);                                                                                            \
        if (t < 0 || t >= int(m_tracks.size()) || r < 0 || r >= int(m_tracks[size_t(t)].regions.size())) return 0;                         \
        rg = m_tracks[size_t(t)].regions[size_t(r)];                                                                                       \
    }                                                                                                                                      \
    if (rg.midi) return 0;                                                                                                                 \
    if (!rg.audio) { message(tr("This audio is still loading.")); return 0; }                                                               \
    if (rg.flexed()) { message(tr("Pitch correction needs a region that is not time-stretched or transposed.")); return 0; }              \
    if (rg.frames < 4096 || rg.offset < 0 || rg.offset + rg.frames > rg.audio->frames()) return 0;

bool Session::shiftPitchRange(int t, int r, i64 a, i64 b, double semitones, bool keepFormants) {
    if (!std::isfinite(semitones)) return false;
    semitones = std::clamp(semitones, -12.0, 12.0);
    if (std::fabs(semitones) < 0.005) return false;
    {
        Region rg;
        {
            std::lock_guard<std::mutex> l(m_mutex);
            if (t < 0 || t >= int(m_tracks.size()) || r < 0 || r >= int(m_tracks[size_t(t)].regions.size())) return false;
            rg = m_tracks[size_t(t)].regions[size_t(r)];
        }
        if (rg.midi) return false;
        if (!rg.audio) { message(tr("This audio is still loading.")); return false; }
        if (rg.flexed()) { message(tr("Pitch correction needs a region that is not time-stretched or transposed.")); return false; }
        if (rg.frames < 4096 || rg.offset < 0 || rg.offset + rg.frames > rg.audio->frames()) return false;
        a = std::clamp<i64>(a, 0, rg.frames); b = std::clamp<i64>(b, 0, rg.frames);
        if (b - a < 64) return false;
    }
    return commitShifts(*this, m_mutex, m_tracks, t, r, {{a, b, semitones}}, keepFormants, [&] { checkpoint(); }, [&] { changed(false); });
}

int Session::tunePitchRange(int t, int r, i64 a, i64 b, double strength, unsigned scaleMask, int root, bool keepFormants) {
    strength = std::clamp(strength, 0.0, 1.0);
    scaleMask &= 0xFFFu;
    if (scaleMask == 0) return 0;
    root = ((root % 12) + 12) % 12;
    MD_PITCH_PREP()
    const auto notes = dsp::segmentPitch(dsp::trackPitch(rg.audio->pcm.data() + rg.offset * 2, size_t(rg.frames)));
    if (notes.empty()) { message(tr("No sung notes found in this region.")); return 0; }
    std::vector<Shift> shifts;
    for (const dsp::PitchSegment& n : notes) {
        if (i64(n.end) <= a || i64(n.start) >= b) continue;
        // the nearest note that the scale allows
        double target = std::round(n.midi), bestD = 1e9;
        for (int cand = int(std::floor(n.midi)) - 12; cand <= int(std::ceil(n.midi)) + 12; ++cand)
            if ((scaleMask >> (((cand - root) % 12 + 12) % 12)) & 1u) { const double dd = std::fabs(double(cand) - n.midi); if (dd < bestD) { bestD = dd; target = double(cand); } }
        const double off = (target - n.midi) * strength;
        if (std::fabs(off) < 0.02) continue;   // within 2 cents
        shifts.push_back({i64(n.start), i64(n.end), off});
    }
    if (shifts.empty()) return 0;
    if (!commitShifts(*this, m_mutex, m_tracks, t, r, shifts, keepFormants, [&] { checkpoint(); }, [&] { changed(false); })) return 0;
    return int(shifts.size());
}

int Session::convertVocalToMidi(int t, int r, double splitSemitones, double minNoteMs) {
    MD_PITCH_PREP()
    splitSemitones = std::clamp(splitSemitones, 0.3, 2.0);
    minNoteMs = std::clamp(minNoteMs, 20.0, 500.0);
    const float* in = rg.audio->pcm.data() + rg.offset * 2;
    const auto fr = dsp::trackPitch(in, size_t(rg.frames));
    const auto segs = dsp::segmentPitch(fr, 512, splitSemitones, size_t(minNoteMs * kSampleRate / 1000.0));
    if (segs.empty()) { message(tr("No clear melody found: this works for one voice or instrument at a time.")); return 0; }
    struct N { size_t s, e; int pitch; };
    std::vector<N> merged;
    for (const dsp::PitchSegment& sg : segs) {
        const int pitch = std::clamp(int(std::lround(sg.midi)), 24, 108);
        if (!merged.empty() && merged.back().pitch == pitch && sg.start < merged.back().e + size_t(0.05 * kSampleRate)) merged.back().e = sg.end;
        else merged.push_back({sg.start, std::min<size_t>(sg.end, size_t(rg.frames)), pitch});
    }
    std::vector<float> level;
    float top = 1e-6f;
    for (const N& n : merged) {
        double sum = 0;
        for (size_t i = n.s; i < n.e; ++i) { const float m = 0.5f * (in[2 * i] + in[2 * i + 1]); sum += double(m) * m; }
        const float rms = float(std::sqrt(sum / double(std::max<size_t>(1, n.e - n.s))));
        level.push_back(rms);
        top = std::max(top, rms);
    }
    const auto tm = tempoMap();
    const double base = tm->beatToFrame(rg.start);
    std::vector<Note> notes;
    for (size_t k = 0; k < merged.size(); ++k) {
        Note nt;
        nt.pitch = merged[k].pitch;
        nt.start = std::max(0.0, tm->frameToBeat(base + double(merged[k].s)) - rg.start);
        nt.length = std::max(0.1, tm->frameToBeat(base + double(merged[k].e)) - tm->frameToBeat(base + double(merged[k].s)));
        nt.velocity = std::clamp(int(45 + 75 * level[k] / top), 1, 127);
        notes.push_back(nt);
    }
    checkpoint();
    {
        std::lock_guard<std::mutex> l(m_mutex);
        Track nt = makeTrack(TrackType::Instrument, rg.name + " (vocal)");
        Region mr;
        mr.midi = true;
        mr.name = "Vocal";
        mr.start = rg.start;
        mr.lengthBeats = std::max(0.25, regionBeats(rg));
        mr.notes = notes;
        nt.regions.push_back(mr);
        m_tracks.push_back(std::move(nt));
    }
    changed(true);
    return int(notes.size());
}

int Session::flattenVibrato(int t, int r, i64 a, i64 b, double amount) {
    amount = std::clamp(amount, 0.0, 1.0);
    if (amount < 0.01) return 0;
    MD_PITCH_PREP()
    const float* src = rg.audio->pcm.data() + rg.offset * 2;
    const i64 n = rg.frames;
    const auto fr = dsp::trackPitch(src, size_t(n));
    const auto notes = dsp::segmentPitch(fr);
    std::vector<float> out(src, src + n * 2);
    int done = 0;
    for (const dsp::PitchSegment& note : notes) {
        if (i64(note.end) <= a || i64(note.start) >= b) continue;
        // the pitch error of each frame of the note, smoothed over three frames, as the shift that takes it out
        std::vector<std::pair<i64, double>> dev;   // (centre frame, semitones to shift)
        for (const dsp::PitchFrame& f : fr)
            if (f.midi > 0 && i64(f.frame) >= i64(note.start) && i64(f.frame) < i64(note.end)) dev.push_back({i64(f.frame), -(f.midi - note.midi)});
        if (dev.size() < 3) continue;
        std::vector<double> sm(dev.size());
        for (size_t k = 0; k < dev.size(); ++k) {
            const size_t lo = k ? k - 1 : 0, hi = std::min(dev.size() - 1, k + 1);
            double sum = 0; for (size_t q = lo; q <= hi; ++q) sum += dev[q].second;
            sm[k] = std::clamp(sum / double(hi - lo + 1) * amount, -1.5, 1.5);
        }
        const i64 s0 = std::max<i64>(0, i64(note.start)), e0 = std::min<i64>(n, i64(note.end));
        const i64 len = e0 - s0;
        if (len < 2048) continue;
        // the shift as a curve over the note (linear between the centres of the frames), and the playback of the note at a speed that follows
        // it: a pitch that is too high is played back a little slower. A vibrato has no mean, so the read position drifts by a few ms at most;
        // what is left of the drift at the end is spread over the note.
        std::vector<double> pos(static_cast<size_t>(len));
        double drift = 0;
        size_t k = 0;
        for (i64 i = 0; i < len; ++i) {
            const i64 abs = s0 + i;
            while (k + 1 < dev.size() && dev[k + 1].first <= abs) ++k;
            double shift;
            if (abs <= dev.front().first) shift = sm.front();
            else if (k + 1 >= dev.size()) shift = sm.back();
            else { const double u = double(abs - dev[k].first) / double(std::max<i64>(1, dev[k + 1].first - dev[k].first)); shift = sm[k] + (sm[k + 1] - sm[k]) * std::clamp(u, 0.0, 1.0); }
            pos[size_t(i)] = double(i) + drift;
            drift += std::pow(2.0, shift / 12.0) - 1.0;
        }
        for (i64 i = 0; i < len; ++i) pos[size_t(i)] -= drift * double(i) / double(len);
        auto at = [&](i64 idx, int c) { return src[size_t(2 * std::clamp<i64>(idx, 0, n - 1) + c)]; };
        const i64 e = std::min<i64>(441, len / 4);
        for (i64 i = 0; i < len; ++i) {
            const double x = double(s0) + pos[size_t(i)];
            const i64 i1 = i64(std::floor(x));
            const float f = float(x - double(i1));
            float w = 1.f;
            if (i < e) w = float(i + 1) / float(e + 1); else if (i >= len - e) w = float(len - i) / float(e + 1);
            for (int c = 0; c < 2; ++c) {
                const float p0 = at(i1 - 1, c), p1 = at(i1, c), p2 = at(i1 + 1, c), p3 = at(i1 + 2, c);
                const float v = p1 + 0.5f * f * (p2 - p0 + f * (2.f * p0 - 5.f * p1 + 4.f * p2 - p3 + f * (3.f * (p1 - p2) + p3 - p0)));   // Catmull-Rom
                out[size_t(2 * (s0 + i) + c)] = src[size_t(2 * (s0 + i) + c)] * (1.f - w) + v * w;
            }
        }
        ++done;
    }
    if (done == 0) { message(tr("No sung notes found in this selection.")); return 0; }
    auto d = std::make_shared<AudioData>();
    d->name = rg.audio->name;
    d->pcm = std::move(out);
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
    this->changed(false);
    return done;
}

}  // namespace core
