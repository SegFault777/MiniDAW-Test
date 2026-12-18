// MiniDAW - a lightweight Logic Pro-inspired digital audio workstation
// Copyright (C) 2026 MiniDAW contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// Session: vocal pitch (v0.15): finding the sung notes of an audio region and correcting the pitch of a section or of whole notes.
#include <algorithm>
#include <cmath>
#include "../dsp/AudioAnalysis.h"
#include "../dsp/Stretch.h"
#include "Internal.h"
#include "Session.h"

namespace core {

namespace {

struct Shift { i64 a, b; double semitones; };

/// The region audio with every [a, b) of 'shifts' moved in pitch (the length does not change). The edges of a part are blended with the
/// untouched audio over up to 10 ms so that the join does not click.
std::vector<float> shiftParts(const std::vector<float>& in, const std::vector<Shift>& shifts) {
    std::vector<float> out = in;
    const i64 n = i64(in.size() / 2);
    for (const Shift& sh : shifts) {
        const i64 a = std::clamp<i64>(sh.a, 0, n), b = std::clamp<i64>(sh.b, 0, n);
        if (b - a < 64) continue;
        std::vector<float> seg = dsp::flex(in.data() + a * 2, size_t(b - a), 1.0, sh.semitones);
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
static bool commitShifts(Session& s, std::mutex& mtx, std::vector<Track>& tracks, int t, int r, const std::vector<Shift>& shifts,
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
    d->pcm = shiftParts(in, shifts);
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

bool Session::shiftPitchRange(int t, int r, i64 a, i64 b, double semitones) {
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
    return commitShifts(*this, m_mutex, m_tracks, t, r, {{a, b, semitones}}, [&] { checkpoint(); }, [&] { changed(false); });
}

int Session::tunePitchRange(int t, int r, i64 a, i64 b, double strength) {
    strength = std::clamp(strength, 0.0, 1.0);
    MD_PITCH_PREP()
    const auto notes = dsp::segmentPitch(dsp::trackPitch(rg.audio->pcm.data() + rg.offset * 2, size_t(rg.frames)));
    if (notes.empty()) { message(tr("No sung notes found in this region.")); return 0; }
    std::vector<Shift> shifts;
    for (const dsp::PitchSegment& n : notes) {
        if (i64(n.end) <= a || i64(n.start) >= b) continue;
        const double off = (std::round(n.midi) - n.midi) * strength;
        if (std::fabs(off) < 0.02) continue;   // within 2 cents
        shifts.push_back({i64(n.start), i64(n.end), off});
    }
    if (shifts.empty()) return 0;
    if (!commitShifts(*this, m_mutex, m_tracks, t, r, shifts, [&] { checkpoint(); }, [&] { changed(false); })) return 0;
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

}  // namespace core
