// MiniDAW - a lightweight Logic Pro-inspired digital audio workstation
// Copyright (C) 2026 MiniDAW contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "include/MiniDAWBridge.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <sys/stat.h>

#include "../core/Session.h"
#include "../platform/Audio.h"

#ifndef MINIDAW_VERSION
#define MINIDAW_VERSION "0.13"
#endif

struct MDSession {
    core::Session session;
    std::unique_ptr<platform::AudioStream> out;
};

namespace {

size_t copyText(const std::string& s, char* buf, size_t cap) {
    if (buf && cap > 0) {
        const size_t n = std::min(s.size(), cap - 1);
        std::memcpy(buf, s.data(), n);
        buf[n] = '\0';
    }
    return s.size();
}

bool validTrack(MDSession* s, int t) { return s && t >= 0 && t < s->session.trackCount(); }

}  // namespace

extern "C" {

const char* md_version(void) { return MINIDAW_VERSION; }

MDSession* md_create(void) { return new MDSession(); }

void md_destroy(MDSession* s) {
    if (!s) return;
    s->out.reset();   // stop the audio thread before the session goes away
    delete s;
}

int md_audio_start(MDSession* s, int bufferFrames) {
    if (!s) return 0;
    s->out.reset();
    std::string err;
    MDSession* raw = s;
    s->out = platform::openOutput("", std::clamp(bufferFrames, 64, 1024), [raw](std::int16_t* o, int n) { raw->session.fillInt16(o, n); }, &err);
    return s->out ? 1 : 0;
}

void md_audio_stop(MDSession* s) { if (s) s->out.reset(); }

size_t md_audio_status(MDSession* s, char* buf, size_t cap) { return copyText(s && s->out ? s->out->status() : std::string("No audio output"), buf, cap); }

void md_play(MDSession* s) { if (s) s->session.play(); }
void md_stop(MDSession* s) { if (s) s->session.stop(); }
int md_is_playing(MDSession* s) { return s && s->session.isPlaying() ? 1 : 0; }
double md_position_beats(MDSession* s) { return s ? s->session.positionBeats() : 0.0; }
void md_seek_beats(MDSession* s, double beat) { if (s) s->session.seekBeats(std::max(0.0, beat)); }
double md_bpm(MDSession* s) { return s ? s->session.bpm() : 120.0; }
void md_set_bpm(MDSession* s, double bpm) { if (s) s->session.setBpm(std::clamp(bpm, 20.0, 400.0)); }

int md_track_count(MDSession* s) { return s ? s->session.trackCount() : 0; }

int md_add_track(MDSession* s, int type, const char* name) {
    if (!s) return -1;
    const core::TrackType tt = type == MD_TRACK_INSTRUMENT ? core::TrackType::Instrument : type == MD_TRACK_DRUMS ? core::TrackType::Drums
                             : type == MD_TRACK_DRUMMER ? core::TrackType::Drummer : core::TrackType::Audio;
    return s->session.addTrack(tt, name ? name : "");
}

size_t md_track_name(MDSession* s, int t, char* buf, size_t cap) { return validTrack(s, t) ? copyText(s->session.snapshot()[size_t(t)].name, buf, cap) : copyText("", buf, cap); }

int md_track_type(MDSession* s, int t) {
    if (!validTrack(s, t)) return -1;
    switch (s->session.snapshot()[size_t(t)].type) {
    case core::TrackType::Audio: return MD_TRACK_AUDIO;
    case core::TrackType::Instrument: return MD_TRACK_INSTRUMENT;
    case core::TrackType::Drums: return MD_TRACK_DRUMS;
    default: return MD_TRACK_DRUMMER;
    }
}

float md_track_volume(MDSession* s, int t) { return validTrack(s, t) ? s->session.snapshot()[size_t(t)].volume : 0.f; }
void md_set_track_volume(MDSession* s, int t, float v) { if (validTrack(s, t)) s->session.setVolume(t, std::clamp(v, 0.f, 1.5f)); }
float md_track_pan(MDSession* s, int t) { return validTrack(s, t) ? s->session.snapshot()[size_t(t)].pan : 0.f; }
void md_set_track_pan(MDSession* s, int t, float p) { if (validTrack(s, t)) s->session.setPan(t, std::clamp(p, -1.f, 1.f)); }
int md_track_muted(MDSession* s, int t) { return validTrack(s, t) && s->session.snapshot()[size_t(t)].mute ? 1 : 0; }
void md_set_track_muted(MDSession* s, int t, int on) { if (validTrack(s, t)) s->session.setMute(t, on != 0); }
int md_track_solo(MDSession* s, int t) { return validTrack(s, t) && s->session.snapshot()[size_t(t)].solo ? 1 : 0; }
void md_set_track_solo(MDSession* s, int t, int on) { if (validTrack(s, t)) s->session.setSolo(t, on != 0); }

void md_track_meter(MDSession* s, int t, float* left, float* right) {
    float l = 0, r = 0;
    if (validTrack(s, t)) { const auto tr = s->session.snapshot(); l = tr[size_t(t)].peakL; r = tr[size_t(t)].peakR; }
    if (left) *left = l;
    if (right) *right = r;
}

int md_region_count(MDSession* s, int t) { return validTrack(s, t) ? int(s->session.snapshot()[size_t(t)].regions.size()) : 0; }

int md_region_info(MDSession* s, int t, int r, MDRegionInfo* out) {
    if (!validTrack(s, t) || !out) return 0;
    const auto tracks = s->session.snapshot();
    const auto& regs = tracks[size_t(t)].regions;
    if (r < 0 || r >= int(regs.size())) return 0;
    const core::Region& rg = regs[size_t(r)];
    out->startBeat = rg.start;
    out->lengthBeats = s->session.regionBeats(rg);
    out->isMidi = rg.midi ? 1 : 0;
    out->isMuted = rg.mute ? 1 : 0;
    out->gainDb = rg.gainDb;
    out->noteCount = int(rg.notes.size());
    return 1;
}

int md_region_peaks(MDSession* s, int t, int r, int buckets, float* out) {
    if (!validTrack(s, t) || !out || buckets <= 0) return 0;
    const auto tracks = s->session.snapshot();
    const auto& regs = tracks[size_t(t)].regions;
    if (r < 0 || r >= int(regs.size())) return 0;
    const core::Region& rg = regs[size_t(r)];
    if (rg.midi || !rg.audio || rg.frames <= 0) { std::fill(out, out + buckets, 0.f); return 0; }
    const auto& peaks = rg.audio->peaks;
    for (int b = 0; b < buckets; ++b) {
        const double f0 = double(rg.offset) + double(rg.frames) * double(b) / buckets, f1 = double(rg.offset) + double(rg.frames) * double(b + 1) / buckets;
        size_t i0 = size_t(std::max(0.0, f0) / ::kPeakStride), i1 = size_t(std::max(0.0, f1) / ::kPeakStride);
        float pk = 0;
        if (i0 < peaks.size()) {
            i1 = std::min(i1, peaks.size() - 1);
            for (size_t i = i0; i <= i1; ++i) pk = std::max(pk, peaks[i]);
        }
        out[b] = std::min(pk, 1.f);
    }
    return buckets;
}

int md_import_audio(MDSession* s, const char* path, int track, double startBeat) {
    struct stat st;
    if (!s || !path || stat(path, &st) != 0) return 0;
    int before = 0;
    for (int i = 0; i < s->session.trackCount(); ++i) before += md_region_count(s, i);
    s->session.importAudio(path, track, std::max(0.0, startBeat));
    int after = 0;
    for (int i = 0; i < s->session.trackCount(); ++i) after += md_region_count(s, i);
    return after > before ? 1 : 0;
}

int md_save(MDSession* s, const char* path, char* error, size_t errorCap) {
    std::string err;
    const bool ok = s && path && s->session.saveProject(path, &err);
    if (!ok) copyText(err.empty() ? "Could not save" : err, error, errorCap);
    return ok ? 1 : 0;
}

int md_load(MDSession* s, const char* path, char* error, size_t errorCap) {
    std::string err;
    const bool ok = s && path && s->session.loadProject(path, &err);
    if (!ok) copyText(err.empty() ? "Could not open" : err, error, errorCap);
    return ok ? 1 : 0;
}

int md_undo(MDSession* s) { if (!s || !s->session.canUndo()) return 0; s->session.undo(); return 1; }
int md_redo(MDSession* s) { if (!s || !s->session.canRedo()) return 0; s->session.redo(); return 1; }

}  // extern "C"
