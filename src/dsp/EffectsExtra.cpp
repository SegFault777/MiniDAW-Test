// MiniDAW - a lightweight Logic Pro-inspired digital audio workstation
// Copyright (C) 2026 MiniDAW contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// Thirteen more effects, taken from the effect lists of five DAWs:
//   Ableton Live   Utility, Auto Pan, Beat Repeat
//   Logic Pro      Phaser, Flanger, Tremolo, Ring Shifter
//   FL Studio      Maximizer (Soundgoodizer), Gater (Gross Beat), Ping-Pong Delay
//   Pro Tools      Gate (Dyn3 Expander / Gate)
//   Cubase         De-esser, Stereo Enhancer
// Audio is interleaved stereo float at 44.1 kHz, as everywhere in the engine. The tempo-synced ones follow Effect::setTempo().
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "Effects.h"

namespace dsp {
namespace {

constexpr float kTwoPi = 6.28318530717958647692f;

/// A note value in beats for the "Sync" choice of the effects below (0 = off: the Rate in Hz is used).
double syncBeats(int choice) {
    static const double table[] = {0.0, 1.0, 0.5, 0.25, 2.0, 0.75};   // off, 1/4, 1/8, 1/16, 1/2, dotted 1/8
    return table[std::clamp(choice, 0, 5)];
}

/// Adds the usual Sync parameter (a choice).
Param* addSync(ParamSet& ps) {
    Param& p = ps.add("Sync", 0, 5, 0);
    p.stepped = true;
    p.choices = {"Off", "1/4", "1/8", "1/16", "1/2", "1/8 dotted"};
    return &p;
}

/// LFO shape in -1 .. 1: 0 sine, 1 triangle, 2 square. 'phase' is in cycles.
float lfoValue(int shape, float phase) {
    phase -= std::floor(phase);
    switch (shape) {
    case 1: return 4.f * std::fabs(phase - 0.5f) - 1.f;   // triangle: starts at 1, down to -1 at half a cycle
    case 2: return phase < 0.5f ? 1.f : -1.f;
    default: return std::sin(kTwoPi * phase);
    }
}

Param* addShape(ParamSet& ps) {
    Param& p = ps.add("Shape", 0, 2, 0);
    p.stepped = true;
    p.choices = {"Sine", "Triangle", "Square"};
    return &p;
}

Param* addSwitch(ParamSet& ps, const char* name, bool on = false) {
    Param& p = ps.add(name, 0, 1, on ? 1.f : 0.f);
    p.stepped = true;
    p.choices = {"Off", "On"};
    return &p;
}

float dbToLin(float db) { return std::pow(10.f, db / 20.f); }

// ------------------------------------------------------------------------------------------------------------------ Utility (Ableton)
/// Gain, balance, stereo width, mono, phase invert per channel and mute: the tool that every channel strip needs.
class Utility : public Effect {
public:
    Utility() {
        pGain = &add("Gain", -60, 24, 0, "dB");
        pPan = &add("Pan", -1, 1, 0);
        pWidth = &add("Width", 0, 2, 1);
        pMono = addSwitch(*this, "Mono");
        pInvL = addSwitch(*this, "Invert L");
        pInvR = addSwitch(*this, "Invert R");
        pMute = addSwitch(*this, "Mute");
    }
    const char* id() const override { return "utility"; }
    const char* displayName() const override { return "Utility"; }
    void reset() override { m_first = true; }
    void process(float* io, int n) override {
        const float pan = pPan->get();
        const float target = pMute->get() > 0.5f ? 0.f : dbToLin(pGain->get());
        const float gl = pan > 0 ? 1.f - pan : 1.f, gr = pan < 0 ? 1.f + pan : 1.f;
        const float width = pWidth->get();
        const bool mono = pMono->get() > 0.5f;
        const float sl = pInvL->get() > 0.5f ? -1.f : 1.f, sr = pInvR->get() > 0.5f ? -1.f : 1.f;
        if (m_first) { m_gain = target; m_first = false; }
        const float step = (target - m_gain) / float(std::max(n, 1));   // a gain change is a ramp over the block, not a click
        for (int i = 0; i < n; ++i) {
            m_gain += step;
            float l = io[2 * i] * sl, r = io[2 * i + 1] * sr;
            const float m = 0.5f * (l + r), s = 0.5f * (l - r) * width;
            l = mono ? m : m + s;
            r = mono ? m : m - s;
            io[2 * i] = l * gl * m_gain;
            io[2 * i + 1] = r * gr * m_gain;
        }
        m_gain = target;
    }
private:
    Param *pGain, *pPan, *pWidth, *pMono, *pInvL, *pInvR, *pMute;
    float m_gain = 1.f;
    bool m_first = true;
};

// ------------------------------------------------------------------------------------------------------------------ Auto Pan (Ableton)
class AutoPan : public Effect {
public:
    AutoPan() {
        pRate = &add("Rate", 0.05f, 20, 1, "Hz"); pRate->log = true;
        pSync = addSync(*this);
        pDepth = &add("Depth", 0, 1, 1);
        pShape = addShape(*this);
    }
    const char* id() const override { return "autopan"; }
    const char* displayName() const override { return "Auto Pan"; }
    void reset() override { m_phase = 0; }
    void process(float* io, int n) override {
        const double beats = syncBeats(int(pSync->get()));
        const double hz = beats > 0 ? (m_bpm / 60.0) / beats : double(pRate->get());
        const float inc = float(hz / kSampleRate), depth = pDepth->get();
        const int shape = int(pShape->get());
        for (int i = 0; i < n; ++i) {
            const float p = depth * lfoValue(shape, m_phase - 0.25f);   // starts in the middle and goes to the left first? no: sine of (phase - 1/4) = -cos: starts at -1 (left)
            const float angle = (p + 1.f) * 0.78539816339f;             // equal power: 0 .. pi/2
            io[2 * i] *= std::cos(angle) * 1.41421356f;
            io[2 * i + 1] *= std::sin(angle) * 1.41421356f;
            m_phase += inc;
            if (m_phase >= 1.f) m_phase -= 1.f;
        }
    }
private:
    Param *pRate, *pSync, *pDepth, *pShape;
    float m_phase = 0.25f;   // the sweep starts in the centre
};

// ------------------------------------------------------------------------------------------------------------------ Tremolo (Logic)
class Tremolo : public Effect {
public:
    Tremolo() {
        pRate = &add("Rate", 0.1f, 20, 5, "Hz"); pRate->log = true;
        pSync = addSync(*this);
        pDepth = &add("Depth", 0, 1, 0.5f);
        pShape = addShape(*this);
        pStereo = &add("Stereo", 0, 1, 0);   // 1: the right channel runs half a cycle behind (the tremolo pans)
    }
    const char* id() const override { return "tremolo"; }
    const char* displayName() const override { return "Tremolo"; }
    void reset() override { m_phase = 0; }
    void process(float* io, int n) override {
        const double beats = syncBeats(int(pSync->get()));
        const double hz = beats > 0 ? (m_bpm / 60.0) / beats : double(pRate->get());
        const float inc = float(hz / kSampleRate), depth = pDepth->get(), off = 0.5f * pStereo->get();
        const int shape = int(pShape->get());
        for (int i = 0; i < n; ++i) {
            const float gl = 1.f - depth * (0.5f - 0.5f * lfoValue(shape, m_phase));
            const float gr = 1.f - depth * (0.5f - 0.5f * lfoValue(shape, m_phase + off));
            io[2 * i] *= gl;
            io[2 * i + 1] *= gr;
            m_phase += inc;
            if (m_phase >= 1.f) m_phase -= 1.f;
        }
    }
private:
    Param *pRate, *pSync, *pDepth, *pShape, *pStereo;
    float m_phase = 0;
};

// ------------------------------------------------------------------------------------------------------------------ Phaser (Logic)
/// A chain of first-order all-pass filters whose corner frequency is swept by an LFO, mixed with the dry signal: notches that move.
class Phaser : public Effect {
public:
    Phaser() {
        pRate = &add("Rate", 0.05f, 5, 0.5f, "Hz"); pRate->log = true;
        pDepth = &add("Depth", 0, 1, 0.7f);
        pFeedback = &add("Feedback", 0, 0.95f, 0.4f);
        pStages = &add("Stages", 2, 12, 4); pStages->stepped = true;
        pCenter = &add("Center", 200, 4000, 800, "Hz"); pCenter->log = true;
        pMix = &add("Mix", 0, 1, 0.5f);
    }
    const char* id() const override { return "phaser"; }
    const char* displayName() const override { return "Phaser"; }
    void reset() override { std::memset(m_z, 0, sizeof m_z); m_fb[0] = m_fb[1] = 0; m_phase = 0; }
    void process(float* io, int n) override {
        const float inc = pRate->get() / kSampleRate, depth = pDepth->get(), fb = pFeedback->get(), mix = pMix->get(), center = pCenter->get();
        const int stages = std::clamp(int(pStages->get()) / 2 * 2, 2, 12);
        float a = 0;
        for (int i = 0; i < n; ++i) {
            if ((i & 7) == 0) {   // the coefficient follows the sweep every 8 samples
                const float fc = std::clamp(center * std::exp2(depth * 2.f * std::sin(kTwoPi * m_phase)), 20.f, 0.45f * kSampleRate);
                const float t = std::tan(3.14159265f * fc / kSampleRate);
                a = (t - 1.f) / (t + 1.f);
            }
            for (int ch = 0; ch < 2; ++ch) {
                const float dry = io[2 * i + ch];
                float x = dry + fb * m_fb[ch];
                for (int s = 0; s < stages; ++s) {
                    const float y = a * x + m_z[ch][s];
                    m_z[ch][s] = x - a * y;
                    x = y;
                }
                m_fb[ch] = std::clamp(x, -4.f, 4.f);
                io[2 * i + ch] = dry * (1.f - mix) + x * mix;
            }
            m_phase += inc;
            if (m_phase >= 1.f) m_phase -= 1.f;
        }
    }
private:
    Param *pRate, *pDepth, *pFeedback, *pStages, *pCenter, *pMix;
    float m_z[2][12] = {};
    float m_fb[2] = {0, 0};
    float m_phase = 0;
};

// ------------------------------------------------------------------------------------------------------------------ Flanger (Logic)
class Flanger : public Effect {
public:
    Flanger() {
        pRate = &add("Rate", 0.05f, 5, 0.25f, "Hz"); pRate->log = true;
        pDepth = &add("Depth", 0, 1, 0.7f);
        pDelay = &add("Delay", 0.1f, 10, 2, "ms");
        pFeedback = &add("Feedback", -0.95f, 0.95f, 0.5f);
        pMix = &add("Mix", 0, 1, 0.5f);
        for (auto& b : m_buf) b.assign(kMax, 0.f);
    }
    const char* id() const override { return "flanger"; }
    const char* displayName() const override { return "Flanger"; }
    void reset() override { for (auto& b : m_buf) std::fill(b.begin(), b.end(), 0.f); m_idx = 0; m_phase = 0; }
    void process(float* io, int n) override {
        const float inc = pRate->get() / kSampleRate, depth = pDepth->get(), fb = pFeedback->get(), mix = pMix->get();
        const float baseDelay = pDelay->get() * 0.001f * kSampleRate;
        for (int i = 0; i < n; ++i) {
            const float lfo = std::sin(kTwoPi * m_phase);
            const float d = std::max(1.f, baseDelay * (1.f + 0.9f * depth * lfo));   // 0.1 .. 1.9 times the delay time at full depth
            for (int ch = 0; ch < 2; ++ch) {
                float rpos = float(m_idx) - d;
                if (rpos < 0) rpos += float(kMax);
                const int i0 = int(rpos), i1 = (i0 + 1) % kMax;
                const float frac = rpos - float(i0);
                const float wet = m_buf[ch][size_t(i0)] * (1 - frac) + m_buf[ch][size_t(i1)] * frac;
                const float dry = io[2 * i + ch];
                m_buf[ch][size_t(m_idx)] = dry + fb * wet;
                io[2 * i + ch] = dry * (1.f - 0.5f * mix) + wet * 0.5f * mix;
            }
            m_phase += inc;
            if (m_phase >= 1.f) m_phase -= 1.f;
            if (++m_idx >= kMax) m_idx = 0;
        }
    }
private:
    static constexpr int kMax = 2048;   // 46 ms, more than the 19 ms of the largest sweep
    Param *pRate, *pDepth, *pDelay, *pFeedback, *pMix;
    std::vector<float> m_buf[2];
    int m_idx = 0;
    float m_phase = 0;
};

// ------------------------------------------------------------------------------------------------------------------ Ring Shifter (Logic)
class RingShifter : public Effect {
public:
    RingShifter() {
        pFreq = &add("Frequency", 1, 2000, 100, "Hz"); pFreq->log = true;
        pMix = &add("Mix", 0, 1, 1);
    }
    const char* id() const override { return "ringshift"; }
    const char* displayName() const override { return "Ring Shifter"; }
    void reset() override { m_phase = 0; }
    void process(float* io, int n) override {
        const double inc = double(pFreq->get()) / kSampleRate;
        const float mix = pMix->get();
        for (int i = 0; i < n; ++i) {
            const float c = std::sin(kTwoPi * float(m_phase));
            for (int ch = 0; ch < 2; ++ch) io[2 * i + ch] = io[2 * i + ch] * (1.f - mix) + io[2 * i + ch] * c * mix;
            m_phase += inc;
            if (m_phase >= 1.0) m_phase -= 1.0;
        }
    }
private:
    Param *pFreq, *pMix;
    double m_phase = 0;
};

// ------------------------------------------------------------------------------------------------------------------ Maximizer (FL Studio Soundgoodizer)
/// One knob: drive the signal into a soft clipper that is scaled so that a full scale input stays full scale, then a ceiling. Quiet things get louder,
/// peaks do not grow.
class Maximizer : public Effect {
public:
    Maximizer() {
        pAmount = &add("Amount", 0, 1, 0.5f);
        pCeiling = &add("Ceiling", -12, 0, -0.3f, "dB");
    }
    const char* id() const override { return "maximizer"; }
    const char* displayName() const override { return "Maximizer"; }
    void process(float* io, int n) override {
        const float amount = pAmount->get(), ceiling = dbToLin(pCeiling->get());
        const float drive = 1.f + 5.f * amount;                 // up to +14 dB into the clipper
        const float norm = ceiling / std::tanh(drive);          // a full scale input lands on the ceiling
        for (int i = 0; i < 2 * n; ++i) {
            const float y = std::tanh(io[i] * drive) * norm;
            io[i] = std::clamp(y, -ceiling, ceiling);
        }
    }
private:
    Param *pAmount, *pCeiling;
};

// ------------------------------------------------------------------------------------------------------------------ Gater (FL Studio Gross Beat)
/// A tempo-synced step gate: eight steps open or close the volume. Smoothed so that it does not click.
class Gater : public Effect {
public:
    Gater() {
        pPattern = &add("Pattern", 0, 5, 0);
        pPattern->stepped = true;
        pPattern->choices = {"X.X.X.X.", "XX..XX..", "X...X...", "XXX.XXX.", "X.XX.XX.", "XXXX...."};
        pStep = &add("Step", 0, 2, 1);
        pStep->stepped = true;
        pStep->choices = {"1/4", "1/8", "1/16"};
        pDepth = &add("Depth", 0, 1, 1);
        pSmooth = &add("Smooth", 0.1f, 20, 2, "ms");
    }
    const char* id() const override { return "gater"; }
    const char* displayName() const override { return "Gater"; }
    void reset() override { m_beat = 0; m_gain = 1.f; }
    void process(float* io, int n) override {
        static const std::uint8_t patterns[6] = {0xAA, 0xCC, 0x88, 0xEE, 0xB6, 0xF0};   // bit 7 is step 0
        const std::uint8_t pat = patterns[std::clamp(int(pPattern->get()), 0, 5)];
        const double stepBeats = std::clamp(int(pStep->get()), 0, 2) == 0 ? 1.0 : pStep->get() < 1.5f ? 0.5 : 0.25;
        const float depth = pDepth->get();
        const float coef = 1.f - std::exp(-1.f / (std::max(0.1f, pSmooth->get()) * 0.001f * kSampleRate));
        const double beatsPerFrame = m_bpm / 60.0 / kSampleRate;
        for (int i = 0; i < n; ++i) {
            const int step = int(std::floor(m_beat / stepBeats)) & 7;
            const float target = (pat >> (7 - step)) & 1 ? 1.f : 1.f - depth;
            m_gain += (target - m_gain) * coef;
            io[2 * i] *= m_gain;
            io[2 * i + 1] *= m_gain;
            m_beat += beatsPerFrame;
        }
    }
private:
    Param *pPattern, *pStep, *pDepth, *pSmooth;
    double m_beat = 0;
    float m_gain = 1.f;
};

// ------------------------------------------------------------------------------------------------------------------ Ping-Pong Delay (FL Studio)
class PingPong : public Effect {
public:
    PingPong() {
        pTime = &add("Time", 20, 1500, 375, "ms"); pTime->log = true;
        pSync = addSync(*this);
        pFeedback = &add("Feedback", 0, 0.95f, 0.5f);
        pMix = &add("Mix", 0, 1, 0.4f);
        for (auto& b : m_buf) b.assign(kMax, 0.f);
    }
    const char* id() const override { return "pingpong"; }
    const char* displayName() const override { return "Ping-Pong Delay"; }
    void reset() override { for (auto& b : m_buf) std::fill(b.begin(), b.end(), 0.f); m_idx = 0; }
    void process(float* io, int n) override {
        const double beats = syncBeats(int(pSync->get()));
        const double ms = beats > 0 ? beats * 60000.0 / m_bpm : double(pTime->get());
        const int delay = std::clamp(int(std::lround(ms * 0.001 * kSampleRate)), 1, kMax - 1);
        const float fb = pFeedback->get(), mix = pMix->get();
        for (int i = 0; i < n; ++i) {
            const int rp = (m_idx - delay + kMax) % kMax;
            const float outL = m_buf[0][size_t(rp)], outR = m_buf[1][size_t(rp)];
            const float in = 0.5f * (io[2 * i] + io[2 * i + 1]);
            m_buf[0][size_t(m_idx)] = in + fb * outR;   // the echo crosses from one side to the other, a little quieter each time
            m_buf[1][size_t(m_idx)] = fb * outL;
            io[2 * i] += outL * mix;
            io[2 * i + 1] += outR * mix;
            if (++m_idx >= kMax) m_idx = 0;
        }
    }
private:
    static constexpr int kMax = 88200 + 1;   // two seconds
    Param *pTime, *pSync, *pFeedback, *pMix;
    std::vector<float> m_buf[2];
    int m_idx = 0;
};

// ------------------------------------------------------------------------------------------------------------------ Gate (Pro Tools Dyn3 Expander/Gate)
class Gate : public Effect {
public:
    Gate() {
        pThreshold = &add("Threshold", -80, 0, -45, "dB");
        pAttack = &add("Attack", 0.1f, 50, 1, "ms"); pAttack->log = true;
        pHold = &add("Hold", 0, 500, 50, "ms");
        pRelease = &add("Release", 5, 2000, 150, "ms"); pRelease->log = true;
        pRange = &add("Range", -80, 0, -80, "dB");
    }
    const char* id() const override { return "gate"; }
    const char* displayName() const override { return "Gate"; }
    void reset() override { m_env = 0; m_hold = 0; m_gain = 0; }
    void process(float* io, int n) override {
        const float thr = dbToLin(pThreshold->get()), floorGain = dbToLin(pRange->get());
        const float atk = 1.f - std::exp(-1.f / (pAttack->get() * 0.001f * kSampleRate)), rel = 1.f - std::exp(-1.f / (pRelease->get() * 0.001f * kSampleRate));
        const int holdFrames = int(pHold->get() * 0.001f * kSampleRate);
        const float detRel = 1.f - std::exp(-1.f / (0.005f * kSampleRate));   // the level detector falls over 5 ms
        for (int i = 0; i < n; ++i) {
            const float level = std::max(std::fabs(io[2 * i]), std::fabs(io[2 * i + 1]));
            m_env = level > m_env ? level : m_env + (level - m_env) * detRel;
            if (m_env > thr) m_hold = holdFrames;
            const bool open = m_env > thr || m_hold > 0;
            if (m_hold > 0) --m_hold;
            const float target = open ? 1.f : floorGain;
            m_gain += (target - m_gain) * (target > m_gain ? atk : rel);
            io[2 * i] *= m_gain;
            io[2 * i + 1] *= m_gain;
        }
    }
private:
    Param *pThreshold, *pAttack, *pHold, *pRelease, *pRange;
    float m_env = 0, m_gain = 0;
    int m_hold = 0;
};

// ------------------------------------------------------------------------------------------------------------------ De-esser (Cubase)
/// Finds the sibilance band with a band-pass filter and turns that band down when it gets louder than the threshold; the rest of the signal is untouched.
class DeEsser : public Effect {
public:
    DeEsser() {
        pFreq = &add("Frequency", 3000, 12000, 6500, "Hz"); pFreq->log = true;
        pThreshold = &add("Threshold", -50, 0, -28, "dB");
        pAmount = &add("Reduction", 0, 24, 10, "dB");
    }
    const char* id() const override { return "deesser"; }
    const char* displayName() const override { return "De-esser"; }
    void reset() override { std::memset(m_ic, 0, sizeof m_ic); m_env = 0; m_gain = 1.f; }
    void process(float* io, int n) override {
        const float fc = std::clamp(pFreq->get(), 1000.f, 0.45f * kSampleRate);
        const float g = std::tan(3.14159265f * fc / kSampleRate), k = 1.f / 1.4f;   // state variable filter, Q about 1.4
        const float a1 = 1.f / (1.f + g * (g + k)), a2 = g * a1, a3 = g * a2;
        const float thr = dbToLin(pThreshold->get()), maxCut = pAmount->get();
        const float follow = 1.f - std::exp(-1.f / (0.002f * kSampleRate)), release = 1.f - std::exp(-1.f / (0.05f * kSampleRate));
        for (int i = 0; i < n; ++i) {
            float band[2];
            for (int ch = 0; ch < 2; ++ch) {   // band-pass of each channel
                const float v0 = io[2 * i + ch];
                const float v3 = v0 - m_ic[ch][1];
                const float v1 = a1 * m_ic[ch][0] + a2 * v3;
                const float v2 = m_ic[ch][1] + a2 * m_ic[ch][0] + a3 * v3;
                m_ic[ch][0] = 2.f * v1 - m_ic[ch][0];
                m_ic[ch][1] = 2.f * v2 - m_ic[ch][1];
                band[ch] = v1 * k;   // v1 is the band-pass output times 1/k
            }
            const float level = std::max(std::fabs(band[0]), std::fabs(band[1]));
            m_env += (level - m_env) * (level > m_env ? follow : release);
            float cutDb = 0.f;
            if (m_env > thr) cutDb = std::min(maxCut, 20.f * std::log10(m_env / thr));   // as many dB down as the band is over the threshold
            const float target = dbToLin(-cutDb);
            m_gain += (target - m_gain) * 0.1f;
            for (int ch = 0; ch < 2; ++ch) io[2 * i + ch] -= band[ch] * (1.f - m_gain);   // only the sibilance band is attenuated
        }
    }
private:
    Param *pFreq, *pThreshold, *pAmount;
    float m_ic[2][2] = {};
    float m_env = 0, m_gain = 1.f;
};

// ------------------------------------------------------------------------------------------------------------------ Stereo Enhancer (Cubase)
/// Mid / side width with the bass kept in the middle: the side signal is high-passed, so low notes stay mono however wide the rest gets.
class StereoEnhancer : public Effect {
public:
    StereoEnhancer() {
        pWidth = &add("Width", 0, 2, 1.4f);
        pBass = &add("Bass Mono", 20, 500, 120, "Hz"); pBass->log = true;
    }
    const char* id() const override { return "stereo"; }
    const char* displayName() const override { return "Stereo Enhancer"; }
    void reset() override { m_lp = 0; }
    void process(float* io, int n) override {
        const float width = pWidth->get();
        const float a = 1.f - std::exp(-kTwoPi * pBass->get() / kSampleRate);   // one-pole low-pass of the side signal
        for (int i = 0; i < n; ++i) {
            const float l = io[2 * i], r = io[2 * i + 1];
            const float m = 0.5f * (l + r), s = 0.5f * (l - r);
            m_lp += (s - m_lp) * a;
            const float sHigh = s - m_lp;   // the side signal without its bass
            const float side = sHigh * width;
            io[2 * i] = m + side;
            io[2 * i + 1] = m - side;
        }
    }
private:
    Param *pWidth, *pBass;
    float m_lp = 0;
};

// ------------------------------------------------------------------------------------------------------------------ Beat Repeat (Ableton)
/// Every 'Interval' there is a chance that the last slice of the input (one 'Grid' long) is repeated for 'Gate' beats: the stutter.
class BeatRepeat : public Effect {
public:
    BeatRepeat() {
        pInterval = &add("Interval", 0, 3, 1);
        pInterval->stepped = true;
        pInterval->choices = {"1 Bar", "2 Beats", "1 Beat", "1/2 Beat"};
        pGrid = &add("Grid", 0, 3, 1);
        pGrid->stepped = true;
        pGrid->choices = {"1/4", "1/8", "1/16", "1/32"};
        pGate = &add("Gate", 0.25f, 4, 1, "beats");
        pChance = &add("Chance", 0, 1, 1);
        pMix = &add("Mix", 0, 1, 1);
        m_ring[0].assign(kRing, 0.f);
        m_ring[1].assign(kRing, 0.f);
        m_slice[0].assign(kRing, 0.f);
        m_slice[1].assign(kRing, 0.f);
    }
    const char* id() const override { return "beatrepeat"; }
    const char* displayName() const override { return "Beat Repeat"; }
    void reset() override {
        for (auto& v : m_ring) std::fill(v.begin(), v.end(), 0.f);
        m_w = 0; m_beat = 0; m_repeating = false; m_nextTrigger = 0; m_rng = 0x9E3779B97F4A7C15ull;
    }
    void process(float* io, int n) override {
        static const double intervals[4] = {4.0, 2.0, 1.0, 0.5}, grids[4] = {1.0, 0.5, 0.25, 0.125};
        const double interval = intervals[std::clamp(int(pInterval->get()), 0, 3)], grid = grids[std::clamp(int(pGrid->get()), 0, 3)];
        const int sliceFrames = std::clamp(int(std::lround(grid * 60.0 / m_bpm * kSampleRate)), 16, kRing - 1);
        const double beatsPerFrame = m_bpm / 60.0 / kSampleRate;
        const float chance = pChance->get(), mix = pMix->get();
        for (int i = 0; i < n; ++i) {
            const float dry[2] = {io[2 * i], io[2 * i + 1]};
            if (m_beat >= m_nextTrigger) {   // an interval boundary: maybe start repeating
                m_nextTrigger += interval;
                m_rng ^= m_rng << 13; m_rng ^= m_rng >> 7; m_rng ^= m_rng << 17;   // xorshift: the same chance every time the project plays
                const float roll = float(double(m_rng >> 11) / double(1ull << 53));
                if (roll < chance) {
                    for (int k = 0; k < sliceFrames; ++k)   // the last slice that went by
                        for (int ch = 0; ch < 2; ++ch) m_slice[ch][size_t(k)] = m_ring[ch][size_t((m_w - sliceFrames + k + kRing) % kRing)];
                    m_repeating = true;
                    m_pos = 0;
                    m_until = m_beat + pGate->get();
                    m_sliceLen = sliceFrames;
                }
            }
            if (m_repeating && m_beat >= m_until) m_repeating = false;
            for (int ch = 0; ch < 2; ++ch) {
                m_ring[ch][size_t(m_w)] = dry[ch];   // always the dry input: the repeat is never recorded into itself
                io[2 * i + ch] = m_repeating ? dry[ch] * (1.f - mix) + m_slice[ch][size_t(m_pos)] * mix : dry[ch];
            }
            if (m_repeating && ++m_pos >= m_sliceLen) m_pos = 0;
            if (++m_w >= kRing) m_w = 0;
            m_beat += beatsPerFrame;
        }
    }
private:
    static constexpr int kRing = 132300;   // three seconds
    Param *pInterval, *pGrid, *pGate, *pChance, *pMix;
    std::vector<float> m_ring[2], m_slice[2];
    int m_w = 0, m_pos = 0, m_sliceLen = 1;
    double m_beat = 0, m_nextTrigger = 0, m_until = 0;
    bool m_repeating = false;
    std::uint64_t m_rng = 0x9E3779B97F4A7C15ull;
};

}  // namespace

std::shared_ptr<Effect> createExtraEffect(const std::string& id) {
    if (id == "utility") return std::make_shared<Utility>();
    if (id == "autopan") return std::make_shared<AutoPan>();
    if (id == "beatrepeat") return std::make_shared<BeatRepeat>();
    if (id == "phaser") return std::make_shared<Phaser>();
    if (id == "flanger") return std::make_shared<Flanger>();
    if (id == "tremolo") return std::make_shared<Tremolo>();
    if (id == "ringshift") return std::make_shared<RingShifter>();
    if (id == "maximizer") return std::make_shared<Maximizer>();
    if (id == "gater") return std::make_shared<Gater>();
    if (id == "pingpong") return std::make_shared<PingPong>();
    if (id == "gate") return std::make_shared<Gate>();
    if (id == "deesser") return std::make_shared<DeEsser>();
    if (id == "stereo") return std::make_shared<StereoEnhancer>();
    return nullptr;
}

const std::vector<std::string>& extraEffectIds() {
    static const std::vector<std::string> ids = {"utility", "gate", "deesser", "phaser", "flanger", "tremolo", "autopan", "ringshift", "pingpong", "gater", "beatrepeat", "maximizer", "stereo"};
    return ids;
}

}  // namespace dsp
