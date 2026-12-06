// MiniDAW - a lightweight Logic Pro-inspired digital audio workstation
// Copyright (C) 2026 MiniDAW contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The audio side of the VST3 host, without Qt (it needs only the interface headers of the Steinberg VST3 SDK), so that it can be tested with a
// plug-in that is made up for the test (tests/vst3_process_tests.cpp). It takes the limits out of the first host:
//   * the bus layout of the plug-in is accepted as it is (mono, stereo, 5.1, ...): MiniDAW's stereo signal is spread over the channels of the
//     plug-in's main input bus and the main output bus is mixed down to stereo,
//   * a plug-in that can only process 64-bit floating point numbers is run with them,
//   * the block size the plug-in is prepared for is a parameter (up to 8192 frames; longer blocks are cut into pieces),
//   * the sample rate the plug-in runs at is a multiple of MiniDAW's: oversampling by 2 or 4 (a linear-phase filter in both directions).
// VST is a trademark of Steinberg Media Technologies GmbH.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/vstspeaker.h"

namespace vst3 {

/// Sample rate conversion by 2 or 4 for up to 8 channels. The same linear-phase low-pass filter is used for going up and for going down; the
/// delay of the pair is latencyFrames() frames of the base rate.
class Oversampler {
public:
    static constexpr int kMaxChannels = 8;
    void setup(int factor) {
        m_f = factor == 4 ? 4 : factor == 2 ? 2 : 1;
        m_taps = m_f == 1 ? 1 : 64 * m_f + 1;      // odd (linear phase); (taps - 1) / factor = 64 frames of delay in all
        m_h.assign(size_t(m_taps), 0.0);
        if (m_f == 1) { m_h[0] = 1.0; }
        else {
            const double fc = 0.45 / m_f, mid = 0.5 * (m_taps - 1);   // cycles per sample of the high rate; 90 % of the old Nyquist frequency
            double sum = 0;
            for (int k = 0; k < m_taps; ++k) {
                const double x = k - mid, pi = 3.14159265358979323846;
                const double sinc = std::fabs(x) < 1e-9 ? 2 * fc : std::sin(2 * pi * fc * x) / (pi * x);
                const double w = 0.42 - 0.5 * std::cos(2 * pi * k / (m_taps - 1)) + 0.08 * std::cos(4 * pi * k / (m_taps - 1));   // Blackman
                m_h[size_t(k)] = sinc * w;
                sum += m_h[size_t(k)];
            }
            for (double& v : m_h) v /= sum;
        }
        reset();
    }
    int factor() const { return m_f; }
    /// The delay of up() followed by down(), in frames of the base rate.
    int latencyFrames() const { return m_f == 1 ? 0 : (m_taps - 1) / m_f; }
    void reset() {
        for (int c = 0; c < kMaxChannels; ++c) {
            m_upHist[c].assign(size_t(m_taps / std::max(1, m_f) + 2), 0.f);
            m_downBuf[c].assign(size_t(2 * m_taps), 0.f);
            m_downPos[c] = 0;
        }
    }
    /// n frames of the base rate -> n * factor frames.
    void up(int ch, const float* in, int n, float* out) {
        if (m_f == 1) { std::copy(in, in + n, out); return; }
        std::vector<float>& hist = m_upHist[ch];                     // hist[q] = the input q frames ago
        const int q = int(hist.size());
        for (int i = 0; i < n; ++i) {
            for (int j = q - 1; j > 0; --j) hist[size_t(j)] = hist[size_t(j - 1)];
            hist[0] = in[i];
            for (int p = 0; p < m_f; ++p) {
                double acc = 0;
                for (int k = 0, tap = p; tap < m_taps && k < q; ++k, tap += m_f) acc += m_h[size_t(tap)] * hist[size_t(k)];
                out[i * m_f + p] = float(acc * m_f);                 // the zeros between the samples take away 1 / factor of the level
            }
        }
    }
    /// n * factor frames -> n frames of the base rate (every factor-th output of the low-pass filter, the first one of each group).
    void down(int ch, const float* in, int n, float* out) {
        if (m_f == 1) { std::copy(in, in + n, out); return; }
        std::vector<float>& buf = m_downBuf[ch];                     // a ring written twice (at pos and pos + taps): the window is one piece
        int& pos = m_downPos[ch];
        for (int i = 0; i < n; ++i) {
            double acc = 0;
            for (int s = 0; s < m_f; ++s) {
                pos = pos == 0 ? m_taps - 1 : pos - 1;
                buf[size_t(pos)] = buf[size_t(pos + m_taps)] = in[i * m_f + s];
                if (s == 0) for (int k = 0; k < m_taps; ++k) acc += m_h[size_t(k)] * buf[size_t(pos + k)];   // newest sample at pos
            }
            out[i] = float(acc);
        }
    }
private:
    int m_f = 1, m_taps = 1;
    std::vector<double> m_h;
    std::vector<float> m_upHist[kMaxChannels], m_downBuf[kMaxChannels];
    int m_downPos[kMaxChannels] = {};
};

/// Everything that is needed to give a plug-in audio and to take its audio back.
class AudioCore {
public:
    struct Layout {
        int inChannels = 2, outChannels = 2;   ///< channels of the main buses as the plug-in wants them
        bool hasInput = false;
        bool use64 = false;                    ///< the plug-in is run with 64-bit floating point numbers
        int oversample = 1;                    ///< 1, 2 or 4
        int maxBlock = 2048;                   ///< frames per piece, at MiniDAW's sample rate
        Steinberg::Vst::SpeakerArrangement inArr = Steinberg::Vst::SpeakerArr::kStereo, outArr = Steinberg::Vst::SpeakerArr::kStereo;
    };

    /// Negotiates buses and sample size and calls setupProcessing. Returns "" or the reason why it failed. 'oversample' falls back to 1 when the
    /// plug-in refuses the higher rate. The plug-in is not activated here.
    std::string setup(Steinberg::Vst::IComponent* comp, Steinberg::Vst::IAudioProcessor* proc, double baseRate, int maxBlock, int oversample) {
        using namespace Steinberg;
        using namespace Steinberg::Vst;
        m_layout = Layout{};
        m_layout.maxBlock = std::clamp(maxBlock, 64, 8192);
        const int32 inBuses = comp->getBusCount(kAudio, kInput), outBuses = comp->getBusCount(kAudio, kOutput);
        if (outBuses < 1) return "The plug-in has no audio output.";
        m_layout.hasInput = inBuses > 0;
        // 1. ask for stereo; a plug-in that does not accept it keeps (or tells us) the layout it has
        SpeakerArrangement stereo = SpeakerArr::kStereo;
        const tresult asked = m_layout.hasInput ? proc->setBusArrangements(&stereo, 1, &stereo, 1) : proc->setBusArrangements(nullptr, 0, &stereo, 1);
        SpeakerArrangement inArr = stereo, outArr = stereo;
        if (asked != kResultTrue && asked != kResultOk) {
            if (m_layout.hasInput && proc->getBusArrangement(kInput, 0, inArr) != kResultOk) inArr = stereo;
            if (proc->getBusArrangement(kOutput, 0, outArr) != kResultOk) outArr = stereo;
        }
        m_layout.inArr = inArr;
        m_layout.outArr = outArr;
        m_layout.inChannels = m_layout.hasInput ? std::clamp<int>(SpeakerArr::getChannelCount(inArr), 0, kMaxPlugChannels) : 0;
        m_layout.outChannels = std::clamp<int>(SpeakerArr::getChannelCount(outArr), 1, kMaxPlugChannels);
        if (m_layout.inChannels == 0) m_layout.hasInput = false;
        for (int32 i = 0; i < inBuses; ++i) comp->activateBus(kAudio, kInput, i, i == 0);
        for (int32 i = 0; i < outBuses; ++i) comp->activateBus(kAudio, kOutput, i, i == 0);
        // 2. 32 bit, or 64 bit for a plug-in that can only do that
        const bool can32 = proc->canProcessSampleSize(kSample32) == kResultTrue, can64 = proc->canProcessSampleSize(kSample64) == kResultTrue;
        m_layout.use64 = !can32 && can64;
        // 3. the rate and the block size; try the wished oversampling, then fewer
        int os = oversample == 4 ? 4 : oversample == 2 ? 2 : 1;
        std::string lastError;
        for (;; os = os == 4 ? 2 : 1) {
            ProcessSetup setup{kRealtime, m_layout.use64 ? kSample64 : kSample32, m_layout.maxBlock * os, baseRate * os};
            if (proc->setupProcessing(setup) == kResultOk) break;
            if (!m_layout.use64 && can64 && !can32) { m_layout.use64 = true; os = os == 1 ? 1 : os; }   // (cannot happen: use64 is already set then)
            lastError = "The plug-in does not accept " + std::to_string(int(baseRate * os)) + " Hz / " + (m_layout.use64 ? "64" : "32") + "-bit processing.";
            if (os == 1) return lastError;
        }
        m_layout.oversample = os;
        m_os.setup(os);
        allocate();
        return {};
    }

    const Layout& layout() const { return m_layout; }
    /// Delay that oversampling adds, in frames (a plug-in's own latency is reported by the plug-in).
    int latencyFrames() const { return m_os.latencyFrames(); }
    void reset() { m_os.reset(); }

    /// Processes interleaved stereo. An effect's output replaces the buffer; an instrument's output is added to it. 'events' go to the first piece only.
    void run(Steinberg::Vst::IAudioProcessor* proc, float* io, int frames, bool effect, Steinberg::Vst::IEventList* events,
             Steinberg::Vst::IParameterChanges* params) {
        using namespace Steinberg::Vst;
        const Layout& L = m_layout;
        const int os = L.oversample;
        for (int off = 0; off < frames; off += L.maxBlock) {
            const int n = std::min(L.maxBlock, frames - off);
            float* x = io + 2 * size_t(off);
            // MiniDAW's stereo -> the channels of the plug-in
            for (int c = 0; c < L.inChannels; ++c) std::fill(m_inBase[size_t(c)].begin(), m_inBase[size_t(c)].begin() + n, 0.f);
            if (effect && L.inChannels > 0) {
                if (L.inChannels == 1) for (int i = 0; i < n; ++i) m_inBase[0][size_t(i)] = 0.5f * (x[2 * i] + x[2 * i + 1]);
                else for (int i = 0; i < n; ++i) { m_inBase[0][size_t(i)] = x[2 * i]; m_inBase[1][size_t(i)] = x[2 * i + 1]; }
            }
            for (int c = 0; c < L.inChannels; ++c) {
                if (os > 1) m_os.up(c, m_inBase[size_t(c)].data(), n, m_inOs[size_t(c)].data());
                if (L.use64) {
                    const float* src = os > 1 ? m_inOs[size_t(c)].data() : m_inBase[size_t(c)].data();
                    for (int i = 0; i < n * os; ++i) m_in64[size_t(c)][size_t(i)] = double(src[i]);
                }
            }
            AudioBusBuffers in{}, out{};
            in.numChannels = L.inChannels;
            out.numChannels = L.outChannels;
            for (int c = 0; c < L.inChannels; ++c) m_inPtr32[size_t(c)] = os > 1 ? m_inOs[size_t(c)].data() : m_inBase[size_t(c)].data();
            for (int c = 0; c < L.outChannels; ++c) m_outPtr32[size_t(c)] = os > 1 ? m_outOs[size_t(c)].data() : m_outBase[size_t(c)].data();
            for (int c = 0; c < L.inChannels; ++c) m_inPtr64[size_t(c)] = m_in64[size_t(c)].data();
            for (int c = 0; c < L.outChannels; ++c) m_outPtr64[size_t(c)] = m_out64[size_t(c)].data();
            if (L.use64) { in.channelBuffers64 = m_inPtr64.data(); out.channelBuffers64 = m_outPtr64.data(); }
            else { in.channelBuffers32 = m_inPtr32.data(); out.channelBuffers32 = m_outPtr32.data(); }
            ProcessData d{};
            d.processMode = kRealtime;
            d.symbolicSampleSize = L.use64 ? kSample64 : kSample32;
            d.numSamples = n * os;
            d.numInputs = L.hasInput ? 1 : 0;
            d.inputs = L.hasInput ? &in : nullptr;
            d.numOutputs = 1;
            d.outputs = &out;
            d.inputEvents = off == 0 ? events : nullptr;
            d.inputParameterChanges = params;
            proc->process(d);
            // the channels of the plug-in -> stereo
            for (int c = 0; c < L.outChannels; ++c) {
                if (L.use64) {
                    float* dst = os > 1 ? m_outOs[size_t(c)].data() : m_outBase[size_t(c)].data();
                    for (int i = 0; i < n * os; ++i) dst[i] = float(m_out64[size_t(c)][size_t(i)]);
                }
                if (os > 1) m_os.down(c, m_outOs[size_t(c)].data(), n, m_outBase[size_t(c)].data());
            }
            for (int i = 0; i < n; ++i) {
                float l, r;
                mixOut(i, l, r);
                if (effect) { x[2 * i] = l; x[2 * i + 1] = r; }
                else { x[2 * i] += l; x[2 * i + 1] += r; }
            }
        }
    }

private:
    static constexpr int kMaxPlugChannels = Oversampler::kMaxChannels;
    void allocate() {
        const int cap = m_layout.maxBlock, capOs = m_layout.maxBlock * m_layout.oversample;
        m_inBase.assign(size_t(kMaxPlugChannels), std::vector<float>(size_t(cap), 0.f));
        m_outBase.assign(size_t(kMaxPlugChannels), std::vector<float>(size_t(cap), 0.f));
        const int osCap = m_layout.oversample > 1 ? capOs : 1;
        m_inOs.assign(size_t(kMaxPlugChannels), std::vector<float>(size_t(osCap), 0.f));
        m_outOs.assign(size_t(kMaxPlugChannels), std::vector<float>(size_t(osCap), 0.f));
        const int cap64 = m_layout.use64 ? capOs : 1;
        m_in64.assign(size_t(kMaxPlugChannels), std::vector<double>(size_t(cap64), 0.0));
        m_out64.assign(size_t(kMaxPlugChannels), std::vector<double>(size_t(cap64), 0.0));
        m_inPtr32.assign(size_t(kMaxPlugChannels), nullptr);
        m_outPtr32.assign(size_t(kMaxPlugChannels), nullptr);
        m_inPtr64.assign(size_t(kMaxPlugChannels), nullptr);
        m_outPtr64.assign(size_t(kMaxPlugChannels), nullptr);
    }
    /// One frame of the plug-in's output channels as left and right. 5.1 and 7.1 get the usual downmix: centre and surround at -3 dB.
    void mixOut(int i, float& l, float& r) const {
        const int ch = m_layout.outChannels;
        const auto at = [&](int c) { return m_outBase[size_t(c)][size_t(i)]; };
        if (ch == 1) { l = r = at(0); return; }
        l = at(0);
        r = at(1);
        if (ch >= 6) {                         // L R C LFE Ls Rs (Ls and Rs behind the side pair in 7.1)
            const float c = 0.70710678f * at(2);
            l += c + 0.70710678f * at(4);
            r += c + 0.70710678f * at(5);
        }
    }
    Layout m_layout;
    Oversampler m_os;
    std::vector<std::vector<float>> m_inBase, m_outBase, m_inOs, m_outOs;
    std::vector<std::vector<double>> m_in64, m_out64;
    std::vector<float*> m_inPtr32, m_outPtr32;
    std::vector<double*> m_inPtr64, m_outPtr64;
};

}  // namespace vst3
