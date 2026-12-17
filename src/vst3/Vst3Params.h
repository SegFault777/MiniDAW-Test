// MiniDAW - a lightweight Logic Pro-inspired digital audio workstation
// Copyright (C) 2026 MiniDAW contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The parameters of a VST3 plug-in as ordinary MiniDAW parameters (dsp::Param), so that they can be automated like the parameters of the built-in
// instruments and effects. No Qt, only the interface headers of the Steinberg VST3 SDK (tested in tests/vst3_process_tests.cpp).
//   * setup():     one dsp::Param for every visible parameter of the edit controller (name, range, steps and their names)
//   * collect():   audio thread, before process(): the parameters that changed since the last block become IParameterChanges for the processor
//   * edit():      a plug-in window turned a knob (IComponentHandler::performEdit): the matching dsp::Param follows
//   * touch():     beginEdit / endEdit: dsp::Param::held, which Touch and Latch automation read
//   * syncController(): UI thread: what automation (or the host) changed is told to the controller, so that an open plug-in window shows it
// VST is a trademark of Steinberg Media Technologies GmbH.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "../dsp/Param.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"

namespace vst3 {

inline std::string utf8From16(const Steinberg::Vst::String128 s) {
    std::string out;
    for (int i = 0; i < 128 && s[i]; ++i) {
        unsigned c = static_cast<unsigned short>(s[i]);
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < 128 && s[i + 1]) { c = 0x10000 + ((c - 0xD800) << 10) + (static_cast<unsigned short>(s[++i]) - 0xDC00); }
        if (c < 0x80) out += char(c);
        else if (c < 0x800) { out += char(0xC0 | (c >> 6)); out += char(0x80 | (c & 0x3F)); }
        else if (c < 0x10000) { out += char(0xE0 | (c >> 12)); out += char(0x80 | ((c >> 6) & 0x3F)); out += char(0x80 | (c & 0x3F)); }
        else { out += char(0xF0 | (c >> 18)); out += char(0x80 | ((c >> 12) & 0x3F)); out += char(0x80 | ((c >> 6) & 0x3F)); out += char(0x80 | (c & 0x3F)); }
    }
    return out;
}

class ParamBridge {
public:
    static constexpr int kMaxParams = 512;      ///< a plug-in with more (some have thousands) gets its first 512 visible ones
    static constexpr int kMaxQueues = 256;      ///< changes per block (more than that wait for the next block)

    /// Adds the plug-in's parameters to 'owner'. Returns how many were added.
    int setup(Steinberg::Vst::IEditController* controller, dsp::ParamSet& owner) {
        using namespace Steinberg;
        using namespace Steinberg::Vst;
        m_controller = controller;
        m_entries.clear();
        if (!controller) return 0;
        const int32 count = controller->getParameterCount();
        std::map<std::string, int> used;
        for (const auto& p : owner.params) used[p->name] = 1;
        for (int32 i = 0; i < count && int(m_entries.size()) < kMaxParams; ++i) {
            ParameterInfo info{};
            if (controller->getParameterInfo(i, info) != kResultOk) continue;
            if ((info.flags & ParameterInfo::kIsHidden) || (info.flags & ParameterInfo::kIsReadOnly) || (info.flags & ParameterInfo::kIsProgramChange) || (info.flags & ParameterInfo::kIsBypass)) continue;
            std::string name = utf8From16(info.title);
            if (name.empty()) name = "Parameter " + std::to_string(info.id);
            if (used[name]++) name += " (" + std::to_string(info.id) + ")";
            Entry e;
            e.id = info.id;
            e.steps = info.stepCount > 0 ? info.stepCount : 0;
            const double def = std::clamp<double>(info.defaultNormalizedValue, 0.0, 1.0);
            dsp::Param& p = e.steps > 0 ? owner.add(name, 0.f, float(e.steps), float(std::lround(def * e.steps)), {}) : owner.add(name, 0.f, 1.f, float(def), utf8From16(info.units));
            if (e.steps > 0) {
                p.stepped = true;
                const int shown = std::min<int>(e.steps + 1, 64);
                for (int k = 0; k < shown; ++k) {
                    String128 text{};
                    std::string label;
                    if (controller->getParamStringByValue(info.id, double(k) / double(e.steps), text) == kResultOk) label = utf8From16(text);
                    p.choices.push_back(label.empty() ? std::to_string(k) : label);
                }
            }
            e.param = &p;
            e.lastSent = e.lastController = p.get();
            // the value the plug-in has now (a state that was loaded) rather than its default
            const double now = controller->getParamNormalized(info.id);
            p.set(float(e.steps > 0 ? now * e.steps : now));
            e.lastSent = e.lastController = p.get();
            m_entries.push_back(e);
        }
        return int(m_entries.size());
    }
    int count() const { return int(m_entries.size()); }

    /// Audio thread, before IAudioProcessor::process(): what changed since the last block. Null when nothing did.
    Steinberg::Vst::IParameterChanges* collect() {
        m_changes.n = 0;
        for (Entry& e : m_entries) {
            const float v = e.param->get();
            if (v == e.lastSent) continue;
            if (m_changes.n >= kMaxQueues) break;
            m_changes.queues[m_changes.n].id = e.id;
            m_changes.queues[m_changes.n].value = e.steps > 0 ? double(v) / e.steps : double(v);
            ++m_changes.n;
            e.lastSent = v;
        }
        return m_changes.n > 0 ? &m_changes : nullptr;
    }
    /// A plug-in window changed a parameter (IComponentHandler::performEdit, UI thread).
    void edit(Steinberg::Vst::ParamID id, double normalized) {
        for (Entry& e : m_entries) if (e.id == id) {
            const float v = float(e.steps > 0 ? std::lround(std::clamp(normalized, 0.0, 1.0) * e.steps) : std::clamp(normalized, 0.0, 1.0));
            e.param->set(v);
            e.lastController = e.param->get();   // the plug-in knows it already
            return;
        }
    }
    /// beginEdit / endEdit of a plug-in window.
    void touch(Steinberg::Vst::ParamID id, bool down) {
        for (Entry& e : m_entries) if (e.id == id) { e.param->held.store(down); return; }
    }
    /// UI thread: tell the controller what changed in the parameters (automation, the host's own knobs) so that an open window shows it.
    void syncController() {
        if (!m_controller) return;
        for (Entry& e : m_entries) {
            const float v = e.param->get();
            if (v == e.lastController) continue;
            m_controller->setParamNormalized(e.id, e.steps > 0 ? double(v) / e.steps : double(v));
            e.lastController = v;
        }
    }
    /// The text that the plug-in shows for a parameter at its current value ("2.5 kHz"); empty when the plug-in has none.
    std::string textOf(const dsp::Param& p) const {
        using namespace Steinberg;
        using namespace Steinberg::Vst;
        if (!m_controller) return {};
        for (const Entry& e : m_entries) if (e.param == &p) {
            String128 text{};
            if (m_controller->getParamStringByValue(e.id, e.steps > 0 ? double(p.get()) / e.steps : double(p.get()), text) == kResultOk) return utf8From16(text);
        }
        return {};
    }

private:
    struct Entry {
        Steinberg::Vst::ParamID id = 0;
        int steps = 0;
        dsp::Param* param = nullptr;
        float lastSent = 0, lastController = 0;
    };
    /// IParameterChanges without allocation: a queue with one point at sample 0 for each parameter that changed.
    struct Changes : Steinberg::Vst::IParameterChanges {
        struct Queue : Steinberg::Vst::IParamValueQueue {
            Steinberg::Vst::ParamID id = 0;
            double value = 0;
            Steinberg::tresult PLUGIN_API queryInterface(const Steinberg::TUID, void** obj) override { *obj = nullptr; return Steinberg::kNoInterface; }
            Steinberg::uint32 PLUGIN_API addRef() override { return 1; }
            Steinberg::uint32 PLUGIN_API release() override { return 1; }
            Steinberg::Vst::ParamID PLUGIN_API getParameterId() override { return id; }
            Steinberg::int32 PLUGIN_API getPointCount() override { return 1; }
            Steinberg::tresult PLUGIN_API getPoint(Steinberg::int32 index, Steinberg::int32& sampleOffset, Steinberg::Vst::ParamValue& v) override {
                if (index != 0) return Steinberg::kResultFalse;
                sampleOffset = 0;
                v = value;
                return Steinberg::kResultOk;
            }
            Steinberg::tresult PLUGIN_API addPoint(Steinberg::int32, Steinberg::Vst::ParamValue, Steinberg::int32&) override { return Steinberg::kResultFalse; }
        };
        Queue queues[kMaxQueues];
        int n = 0;
        Steinberg::tresult PLUGIN_API queryInterface(const Steinberg::TUID, void** obj) override { *obj = nullptr; return Steinberg::kNoInterface; }
        Steinberg::uint32 PLUGIN_API addRef() override { return 1; }
        Steinberg::uint32 PLUGIN_API release() override { return 1; }
        Steinberg::int32 PLUGIN_API getParameterCount() override { return n; }
        Steinberg::Vst::IParamValueQueue* PLUGIN_API getParameterData(Steinberg::int32 index) override { return index >= 0 && index < n ? &queues[index] : nullptr; }
        Steinberg::Vst::IParamValueQueue* PLUGIN_API addParameterData(const Steinberg::Vst::ParamID&, Steinberg::int32&) override { return nullptr; }   // the plug-in's own output parameters are not used
    };
    Steinberg::Vst::IEditController* m_controller = nullptr;
    std::vector<Entry> m_entries;
    Changes m_changes;
};

}  // namespace vst3
