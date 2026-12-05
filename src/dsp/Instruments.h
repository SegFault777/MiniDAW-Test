// MiniDAW - a lightweight Logic Pro-inspired digital audio workstation
// Copyright (C) 2026 MiniDAW contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The built-in instruments of v0.14: twenty instruments that are calculated, not sampled (no sample files are needed).
// Five kinds of sound generator share one voice handling (sixteen voices, the oldest released note is taken first):
//   modal      - decaying partials (piano, vibraphone)
//   string     - a plucked string, the Karplus-Strong model (guitars, bass, harp, harpsichord)
//   fm         - frequency modulation (electric piano, FM synthesizer)
//   organ      - additive drawbars and stops (Hammond, pipe organ)
//   subtractive- sawtooth / pulse / sine oscillators through a filter (pad, strings, brass, sax, flute, choir, lead, 808 bass)
// Every instrument has the parameters Volume, Tone (brightness) and Release (a factor for the release time).
#pragma once
#include <memory>
#include <string>
#include <vector>
#include "Instrument.h"

namespace dsp {

struct InstrumentInfo {
    std::string id;         ///< stored in projects, for example "inst:grand-piano"
    std::string name;       ///< shown to the user, for example "Grand Piano"
    std::string category;   ///< "Keys", "Organ", "Synth", "Bass", "Guitar", "Strings", "Winds", "Brass", "Mallets", "Voice"
};

/// The built-in instruments in the order of the browser.
const std::vector<InstrumentInfo>& builtinInstruments();
/// A new instrument for an id from builtinInstruments(), or nullptr for an unknown id.
std::shared_ptr<Instrument> createBuiltinInstrument(const std::string& id);
/// The display name of an id ("" when the id is not a built-in instrument).
std::string builtinInstrumentName(const std::string& id);
/// What a track's instrument card is called: the name of a built-in instrument, else the id itself (a VST3 plug-in).
inline std::string instrumentTitle(const std::string& id) { const std::string n = builtinInstrumentName(id); return n.empty() ? id : n; }

}  // namespace dsp
