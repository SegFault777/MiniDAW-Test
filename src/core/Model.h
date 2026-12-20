// MiniDAW - a lightweight Logic Pro-inspired digital audio workstation
// Copyright (C) 2026 MiniDAW contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The Qt-free project model: tracks, regions, notes, automation and markers.
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <cstdint>
#include <string>
#include <vector>
#include "Id3.h"
#include "../dsp/AudioOps.h"
#include "../dsp/DrumKit.h"
#include "../dsp/Drummer.h"
#include "../dsp/Effects.h"
#include "../dsp/Instrument.h"
#include "Base.h"

namespace core {

using DrumPattern = std::array<std::array<bool, kSteps>, kDrumRows>;

enum class TrackType { Audio, Instrument, Drums, Drummer };

struct Color {
    std::uint8_t r = 0, g = 0, b = 0;
};

/// Decoded audio shared between regions (split / duplicated regions reference the same data).
struct AudioData {
    std::string name;
    mutable std::string path;    // source file; empty for fresh recordings until the project is saved
    std::vector<float> pcm;      // interleaved stereo, 44.1 kHz
    std::vector<float> peaks;    // max |sample| per kPeakStride frames
    i64 frames() const { return i64(pcm.size() / 2); }
};

/// One MIDI note. Times are in beats relative to the start of the owning region.
struct Note {
    int pitch = 60;
    double start = 0, length = 0.25;
    int velocity = 100;
};

/// A region on a track. Positions are in quarter-note beats so music follows tempo changes.
struct Region {
    std::string name;
    bool midi = false;
    double start = 0;                        // timeline position in beats
    double lengthBeats = 4;                  // MIDI regions only
    std::vector<Note> notes;
    bool drummer = false;                    // notes are generated from 'drum'
    dsp::DrummerParams drum;

    // Audio regions. 'audio' is what is played: either 'source' itself or a time-stretched copy of it.
    std::shared_ptr<const AudioData> audio;
    std::shared_ptr<const AudioData> source;
    std::string pendingPath;                 // audio still being decoded after a project load
    i64 offset = 0, frames = 0;              // used part of 'audio'
    i64 srcOffset = 0, srcFrames = 0;        // used part of 'source'
    bool follow = false;                     // stretch to the project tempo
    double sourceBpm = 0;                    // tempo of the recording (needed for 'follow')
    double semitones = 0;                    // pitch transposition
    bool mute = false;                       // muted regions stay on the timeline but make no sound (v0.6)
    float gainDb = 0;                        // region gain (v0.5)
    i64 fadeIn = 0, fadeOut = 0;             // fade lengths in frames of the played audio (v0.5)
    double flexBpm = 0;                      // project tempo that 'audio' was stretched for
    // Waveform editing (v0.15): the audio as it was before the first range edit, so that a part of it can be restored. Frame f of 'audio' is
    // frame f + origDelta of 'orig'. Only valid while 'audio' is 'origFor' (any other change of the audio drops the link). Not saved.
    std::shared_ptr<const AudioData> orig, origFor;
    i64 origDelta = 0;
    bool canRestore() const { return orig && origFor && origFor == audio; }
    int launchScene = -1;                    // clip launcher (v0.15): the scene this region was placed by (-1 = an ordinary region). Not saved.
    bool flexed() const { return follow || std::abs(semitones) > 0.01; }
};

/// How the line goes from one automation point to the next one (the segment that starts at the point).
enum AutoCurve : std::uint8_t { kCurveLinear = 0, kCurveSmooth = 1, kCurveStep = 2 };

struct AutoPoint {
    double beat = 0;
    float value = 0;   // value of the automated parameter (see autoRange)
    std::uint8_t curve = kCurveLinear;   // linear, smooth (slow at both ends) or step (holds the value until the next point)
};

/// What a lane does during playback (v0.15). Off: the lane is ignored. Read: the lane moves the parameter. Write: the parameter is written into
/// the lane from the moment playback starts. Touch: only while the control is held. Latch: from the first touch until playback stops.
enum class AutoMode : std::uint8_t { Off, Read, Touch, Latch, Write };

/// What the engine remembers while it records a lane (not saved).
struct LaneRt {
    bool touched = false, latched = false, writing = false, wrote = false;
    double lastBeat = -1, lastHead = 0, wFrom = 0, wTo = 0;
    float lastValue = 0;
    std::vector<AutoPoint> old;   // the lane as it was when the pass began: where it returns to when the control is let go
};

/// A lane for any parameter of the track's instrument (slot -1) or of one of its inserts (slot 0, 1, ...), found by the parameter's name. Plug-in
/// parameters (VST3) are parameters like the others. The values are in the parameter's own range.
struct ParamLane {
    int slot = -1;
    std::string param;
    std::vector<AutoPoint> points;
    AutoMode mode = AutoMode::Read;
    bool locked = false;
    LaneRt rt;
};

/// Parameters of a track that can be automated.
enum class AutoParam { Volume, Pan, SendA, SendB };

/// Value range of an automation lane.
inline std::pair<float, float> autoRange(AutoParam p) {
    switch (p) {
    case AutoParam::Volume: return {0.f, 1.5f};
    case AutoParam::Pan: return {-1.f, 1.f};
    default: return {0.f, 1.f};
    }
}

struct Track {
    int id = 0;
    std::string name;
    Color color;
    TrackType type = TrackType::Audio;
    float volume = 0.8f, pan = 0.f, sendA = 0.f, sendB = 0.f;
    bool mute = false, solo = false, armed = false;
    int midiChannel = 0;                           ///< MIDI channel used when the track is exported to a MIDI file: 0 = automatic, 1..16 (Drummer tracks are automatic = 10)
    int group = 0;                                 ///< mixer group: 0 = none, 1..8 = A..H. Grouped tracks move their faders, pans, sends, mute and solo together
    std::vector<Region> regions;
    DrumPattern steps{};
    std::vector<std::shared_ptr<dsp::Effect>> inserts;
    std::shared_ptr<dsp::Instrument> instrument;   // Instrument and Drummer tracks
    std::string instrumentId;                      // "synth", "drumkit" or "vst3:..."
    int preset = 0;
    std::vector<AutoPoint> volAuto, panAuto, sendAAuto, sendBAuto;
    AutoMode autoMode[4] = {AutoMode::Read, AutoMode::Read, AutoMode::Read, AutoMode::Read};   // of the four lanes above
    bool autoLocked[4] = {false, false, false, false};
    LaneRt autoRt[4];
    std::vector<ParamLane> paramLanes;                                                          // v0.15: lanes for other parameters
    float peakL = 0, peakR = 0;

    std::vector<AutoPoint>& autoOf(AutoParam p) {
        return p == AutoParam::Volume ? volAuto : p == AutoParam::Pan ? panAuto : p == AutoParam::SendA ? sendAAuto : sendBAuto;
    }
    const std::vector<AutoPoint>& autoOf(AutoParam p) const {
        return p == AutoParam::Volume ? volAuto : p == AutoParam::Pan ? panAuto : p == AutoParam::SendA ? sendAAuto : sendBAuto;
    }
    /// Value of the parameter when it has no automation.
    float baseValue(AutoParam p) const { return p == AutoParam::Volume ? volume : p == AutoParam::Pan ? pan : p == AutoParam::SendA ? sendA : sendB; }
};

/// A named position on the timeline (v0.6).
struct Marker {
    double beat = 0;
    std::string name;
};

/// Options of "Bounce to WAV" (v0.5).
/// Cubase MixConsole style snapshot: the level, pan, send and mute / solo state of every channel under a name.
struct MixChannel {
    int trackId = 0;
    float volume = 0.8f, pan = 0.f, sendA = 0.f, sendB = 0.f;
    bool mute = false, solo = false;
};
struct MixSnapshot {
    std::string name;
    float master = 0.9f;
    std::vector<MixChannel> channels;
};

/// The file type of an export. MP3 needs an encoder from the platform layer (Session::Hooks::encodeMp3).
enum class ExportContainer { Wav, Aiff, Mp3 };

/// What a MIDI file import does with the tempo map and the time signatures of the file.
enum class MidiTempoPolicy {
    Auto,          ///< adopt them when the project has no regions yet, otherwise keep the project's (the default)
    UseFile,       ///< always replace the project's tempo map and time signatures with the file's
    KeepProject,   ///< never touch the project's tempo map and time signatures
};

struct MidiImportOptions {
    MidiTempoPolicy tempo = MidiTempoPolicy::Auto;
    bool splitChannels = false;   ///< a file track that uses several MIDI channels becomes one track per channel
};

struct ExportOptions {
    ExportContainer container = ExportContainer::Wav;
    int sampleRate = 44100;                              ///< 44100, 48000, 88200 or 96000 (MP3: 44100 or 48000).
    int mp3Kbps = 192;                                   ///< 128, 160, 192, 224, 256 or 320.
    Id3Tags tags;                                        ///< title / artist / album / year / comment of an MP3 file.
    bool cycleOnly = false;                              ///< Bounce only the cycle range instead of the whole project.
    dsp::WavFormat format = dsp::WavFormat::Pcm16;       ///< 16-bit, 24-bit or 32-bit float.
    bool normalize = false;                              ///< Scale the result so that its peak reaches 'normalizeDb'.
    float normalizeDb = -1.f;
    bool dither = false;                                 ///< TPDF dither (16-bit only).
    bool tail = true;                                    ///< Add 2 s for reverb and echo tails.
    bool stemSends = true;                               ///< Stems: keep the reverb and echo of the sends (false = dry stems, only the insert effects).
    bool masterEffects = true;                           ///< Stems: keep the master volume and the limiter (false = the stems carry only the track effects).
};

}  // namespace core
