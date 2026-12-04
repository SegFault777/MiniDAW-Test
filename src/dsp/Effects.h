// MiniDAW - a lightweight Logic Pro-inspired digital audio workstation
// Copyright (C) 2026 MiniDAW contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <memory>
#include <string>
#include <vector>
#include "Param.h"

namespace dsp {

constexpr float kSampleRate = 44100.f;

/// Base class of every insert / aux / master effect. Audio is interleaved stereo float.
class Effect : public ParamSet {
public:
    virtual const char* id() const = 0;
    virtual const char* displayName() const = 0;
    virtual void process(float* io, int frames) = 0;  ///< In-place processing.
    virtual void reset() {}                           ///< Clears delay lines and filter state.
    /// The tempo (beats per minute) at the start of the block that is processed next, for the effects that follow it (Auto Pan, Gater, Beat Repeat ...).
    void setTempo(double bpm) { m_bpm = bpm > 1.0 ? bpm : 120.0; }
    std::atomic<bool> bypass{false};

protected:
    double m_bpm = 120.0;
};

/// Creates an effect by id: "eq", "comp", "echo", "reverb", "drive", "chorus", "filter", "limiter", and the ones of EffectsExtra.cpp: "utility", "autopan",
/// "beatrepeat", "phaser", "flanger", "tremolo", "ringshift", "maximizer", "gater", "pingpong", "gate", "deesser", "stereo".
std::shared_ptr<Effect> createEffect(const std::string& id);
/// The effects of EffectsExtra.cpp (createEffect finds them too) and their ids.
std::shared_ptr<Effect> createExtraEffect(const std::string& id);
const std::vector<std::string>& extraEffectIds();

/// Ids of the effects that can be inserted on a channel strip.
const std::vector<std::string>& insertEffectIds();

}  // namespace dsp
