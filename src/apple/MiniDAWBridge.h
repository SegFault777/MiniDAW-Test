// MiniDAW - a lightweight Logic Pro-inspired digital audio workstation
// Copyright (C) 2026 MiniDAW contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// A plain C interface to the engine for the Apple app (SwiftUI / AppKit / Metal): Swift imports this header through the module map, so no C++
// has to cross into Swift. Everything is thread-safe in the way the engine is: call it from the main thread; the audio thread is the engine's own.
// All strings are UTF-8; functions that return text write into a caller's buffer and return the length that the full text needs.
#ifdef __cplusplus
extern "C" {
#endif
#include <stddef.h>
#include <stdint.h>

typedef struct MDSession MDSession;

enum { MD_TRACK_AUDIO = 0, MD_TRACK_INSTRUMENT = 1, MD_TRACK_DRUMS = 2, MD_TRACK_DRUMMER = 3 };

typedef struct {
    double startBeat;     // where the region begins, in quarter notes
    double lengthBeats;
    int isMidi;           // 1: notes, 0: audio
    int isMuted;
    float gainDb;         // audio regions
    int noteCount;        // MIDI regions
} MDRegionInfo;

const char* md_version(void);

MDSession* md_create(void);
void md_destroy(MDSession* s);

// ---- sound output (the platform backend: CoreAudio on macOS). bufferFrames: the smaller, the lower the delay (64 .. 1024).
int md_audio_start(MDSession* s, int bufferFrames);          // 1 on success
void md_audio_stop(MDSession* s);
size_t md_audio_status(MDSession* s, char* buf, size_t cap);  // "Built-in Output - 44100 Hz, 16-bit, 2.9 ms"

// ---- transport
void md_play(MDSession* s);
void md_stop(MDSession* s);
int md_is_playing(MDSession* s);
double md_position_beats(MDSession* s);
void md_seek_beats(MDSession* s, double beat);
double md_bpm(MDSession* s);
void md_set_bpm(MDSession* s, double bpm);

// ---- tracks
int md_track_count(MDSession* s);
int md_add_track(MDSession* s, int type, const char* name);   // returns the new index
size_t md_track_name(MDSession* s, int track, char* buf, size_t cap);
int md_track_type(MDSession* s, int track);
float md_track_volume(MDSession* s, int track);               // 0 .. 1.5 (1 = unity)
void md_set_track_volume(MDSession* s, int track, float v);
float md_track_pan(MDSession* s, int track);                  // -1 .. 1
void md_set_track_pan(MDSession* s, int track, float p);
int md_track_muted(MDSession* s, int track);
void md_set_track_muted(MDSession* s, int track, int on);
int md_track_solo(MDSession* s, int track);
void md_set_track_solo(MDSession* s, int track, int on);
void md_track_meter(MDSession* s, int track, float* left, float* right);   // the recent peak, 0 .. 1

// ---- regions and waveforms
int md_region_count(MDSession* s, int track);
int md_region_info(MDSession* s, int track, int region, MDRegionInfo* out);   // 1 on success
/// Fills 'out' with 'buckets' peak values (0 .. 1) of an audio region, left to right, for drawing the waveform. Returns the number written.
int md_region_peaks(MDSession* s, int track, int region, int buckets, float* out);
int md_import_audio(MDSession* s, const char* path, int track, double startBeat);   // track -1: a new track; 1 when the file was accepted

// ---- project files
int md_save(MDSession* s, const char* path, char* error, size_t errorCap);
int md_load(MDSession* s, const char* path, char* error, size_t errorCap);
int md_undo(MDSession* s);
int md_redo(MDSession* s);

#ifdef __cplusplus
}
#endif
