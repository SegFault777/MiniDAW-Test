// MiniDAW - a lightweight Logic Pro-inspired digital audio workstation
// Copyright (C) 2026 MiniDAW contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <utility>
#include <vector>

namespace dsp {

/// Integrated loudness in LUFS (ITU-R BS.1770 / EBU R128: K-weighting, 400 ms blocks with 75 % overlap, absolute
/// gate -70 LUFS and relative gate -10 LU) of interleaved 44.1 kHz stereo audio. Returns kSilentLufs for silence or
/// audio shorter than 400 ms.
constexpr double kSilentLufs = -120.0;
double integratedLoudness(const float* stereo, size_t frames);

/// Sections of interleaved 44.1 kHz stereo audio that are louder than 'thresholdDb' (dBFS peak per 5 ms window),
/// like Logic's Strip Silence. Quiet gaps shorter than 'minSilenceFrames' are kept inside a section; every section
/// is widened by 'padFrames' on both sides. Returns [begin, end) frame ranges, sorted and non-overlapping.
std::vector<std::pair<size_t, size_t>> findSoundRanges(const float* stereo, size_t frames, double thresholdDb,
                                                       size_t minSilenceFrames, size_t padFrames);

/// Onset positions (frame indices) of a stereo buffer: drum hits, plucks, syllables. 'sensitivity' 0..1 (higher finds more),
/// 'minGapFrames' is the shortest distance between two transients. Used by Tab to Transient and Beat Detective.
/// The starts of the syllables of a voice (or the phrases of any sustained sound): the level envelope (10 ms) is searched for peaks, and two peaks
/// are two syllables when the level between them falls by at least 14 - 12 * sensitivity dB (8 dB at 0.5) below the lower one and they are at least
/// 'minGapFrames' apart. The first start is where the first peak begins to rise; the others are the lowest points between the peaks.
std::vector<size_t> findSyllables(const float* stereo, size_t frames, double sensitivity = 0.5, size_t minGapFrames = 3528);

std::vector<size_t> findTransients(const float* stereo, size_t frames, double sensitivity = 0.5, size_t minGapFrames = 2205);

/// One analysis frame of the pitch tracker: 'frame' is the centre of the window, 'midi' the pitch as a (fractional) MIDI note number
/// (69 = A4 = 440 Hz), 0 when the frame has no clear pitch (silence, noise, consonants).
struct PitchFrame { size_t frame = 0; double midi = 0; double confidence = 0; };
/// YIN pitch tracking of the mono mix of interleaved 44.1 kHz stereo audio, 70 .. 1000 Hz, one result every 'hop' frames (window 2048).
std::vector<PitchFrame> trackPitch(const float* stereo, size_t frames, size_t hop = 512);

/// A steady stretch of pitch (a sung note): [start, end) in frames and its median pitch as a MIDI note number.
struct PitchSegment { size_t start = 0, end = 0; double midi = 0; };
/// Groups the voiced frames of trackPitch into notes: a new note starts when the pitch leaves the running median by more than
/// 'splitSemitones' or after a gap; notes shorter than 'minFrames' are dropped.
std::vector<PitchSegment> segmentPitch(const std::vector<PitchFrame>& frames, size_t hop = 512, double splitSemitones = 0.7, size_t minFrames = 2646);

}  // namespace dsp
