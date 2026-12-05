// MiniDAW - a lightweight Logic Pro-inspired digital audio workstation
// Copyright (C) 2026 MiniDAW contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Instruments.h"
#include "Effects.h"   // kSampleRate

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>

namespace dsp {

namespace {

constexpr double kSr = double(kSampleRate);
constexpr double kPi = 3.14159265358979323846;   // M_PI is not defined by MSVC
constexpr double kTwoPi = 6.283185307179586476925286766559;

inline float noiseNext(std::uint32_t& s) {   // xorshift32, the same sound every time
    s ^= s << 13; s ^= s >> 17; s ^= s << 5;
    return float(std::int32_t(s)) * (1.f / 2147483648.f);
}
inline double noteFreq(int note) { return 440.0 * std::exp2((note - 69) / 12.0); }
inline double clamp01(double x) { return x < 0 ? 0 : x > 1 ? 1 : x; }
/// Time constant (seconds) -> per-sample multiplier of an exponential decay.
inline double decayK(double tau) { return std::exp(-1.0 / (std::max(tau, 1e-4) * kSr)); }

/// What every voice has: the note, the release and a one-stage amplitude envelope (attack, decay, sustain).
struct VoiceBase {
    bool active = false, gate = false;
    int note = 0;
    float vel = 0;
    std::uint64_t age = 0;
    double t = 0;                // seconds since the note started
    std::uint32_t rng = 1;
    float lvl = 0;               // attack / decay level
    int stage = 0;               // 0 attack, 1 decay, 2 sustain
    float relEnv = 1.f;          // multiplier that falls after the note off
    float relK = 1.f;            // per-sample multiplier of the release
    float fade = 0.f;            // 0.5 ms fade-in against clicks (a stolen voice, a hard attack)
};

/// Attack (linear) and decay to the sustain level; returns the level. The release is VoiceBase::relEnv.
inline float stepAdsr(VoiceBase& v, float aInc, float dDec, float sustain) {
    if (v.stage == 0) { v.lvl += aInc; if (v.lvl >= 1.f) { v.lvl = 1.f; v.stage = 1; } }
    else if (v.stage == 1) { v.lvl -= dDec; if (v.lvl <= sustain) { v.lvl = sustain; v.stage = 2; } }
    return v.lvl;
}

/// Sixteen voices, the parameters Volume / Tone / Release and the note handling. A concrete instrument supplies start() and renderVoice().
template <class V>
class Poly : public Instrument {
public:
    Poly(std::string id, float trim) : m_id(std::move(id)), m_trim(trim) {
        pVol = &add("Volume", 0.f, 1.f, 0.8f);
        pTone = &add("Tone", 0.f, 1.f, 0.5f);
        pRel = &add("Release", 0.25f, 4.f, 1.f, "x");
    }
    void noteOn(int note, int velocity) override {
        if (velocity <= 0) { noteOff(note); return; }
        V* slot = nullptr;
        for (V& v : m_v) if (v.active && v.gate && v.note == note) { slot = &v; break; }   // the same key again: restart that voice
        if (!slot) for (V& v : m_v) if (!v.active) { slot = &v; break; }
        if (!slot) {   // steal: the oldest voice that is already released, else the oldest one
            for (V& v : m_v) if (!v.gate && (!slot || v.age < slot->age)) slot = &v;
            if (!slot) for (V& v : m_v) if (!slot || v.age < slot->age) slot = &v;
        }
        VoiceBase& b = *slot;
        b.active = true; b.gate = true; b.note = note; b.vel = float(std::min(velocity, 127)) / 127.f; b.age = ++m_age;
        b.t = 0; b.rng = std::uint32_t(note * 2654435761u + m_age * 40503u) | 1u; b.lvl = 0; b.stage = 0; b.relEnv = 1.f; b.relK = 1.f; b.fade = 0.f;
        start(*slot);
    }
    void noteOff(int note) override {
        for (V& v : m_v)
            if (v.active && v.gate && v.note == note) { v.gate = false; v.relK = float(decayK(releaseTau(v) * pRel->get())); }
    }
    void allNotesOff() override {   // a quick release (12 ms), also for notes that are already fading out slowly
        const float quick = float(decayK(0.012));
        for (V& v : m_v)
            if (v.active) { v.gate = false; v.relK = std::min(v.relK, quick); }
    }
    void reset() override { for (V& v : m_v) v.active = false; }
    void render(float* io, int frames) override {
        const float gain = pVol->get() * pVol->get() * m_trim;   // a squared fader feels more natural
        for (V& v : m_v) {
            if (!v.active) continue;
            if (!renderVoice(v, io, frames, gain)) v.active = false;
        }
    }
    const char* kind() const override { return m_id.c_str(); }

protected:
    virtual void start(V& v) = 0;
    virtual double releaseTau(const V& v) const = 0;
    /// Adds the voice to io; false when it is finished.
    virtual bool renderVoice(V& v, float* io, int frames, float gain) = 0;
    float tone() const { return pTone->get(); }
    std::array<V, 16> m_v;
    Param *pVol, *pTone, *pRel;
private:
    std::string m_id;
    float m_trim;
    std::uint64_t m_age = 0;
};

// ---------------------------------------------------------------------------------------------------------------- modal (piano, vibraphone)

struct ModalSpec {
    int partials;
    double inharm0, inharmSlope;       // B = inharm0 + inharmSlope * (pitch position)
    double ratios[8];                  // used by the bell-like kinds (partials <= 8 and ratio[0] > 0)
    double ampTilt;                    // amplitude of partial k: k^-ampTilt
    double t60Low, t60High, partialDecay;   // fundamental decay time at note 30 and note 100 (seconds), faster decay of the higher partials
    double relTau;
    double tremRate, tremDepth;        // vibraphone motor
    double hammer;                     // noise at the attack
    double trim;
};

struct ModalVoice : VoiceBase {
    static constexpr int P = 16;
    int n = 0;
    double zr[P], zi[P], cr[P], ci[P];
    float amp[P];
    float panL = 0.7f, panR = 0.7f;
    float noiseEnv = 0.f, lpN = 0.f;
    double lfo = 0;
    float tail = 0.f;
};

class ModalInstrument : public Poly<ModalVoice> {
public:
    ModalInstrument(std::string id, const ModalSpec& s) : Poly(std::move(id), float(s.trim)), m_s(s) {}
protected:
    double releaseTau(const ModalVoice&) const override { return m_s.relTau; }
    void start(ModalVoice& v) override {
        const double f = noteFreq(v.note), pos = clamp01((v.note - 30) / 70.0);
        const double bright = clamp01(0.25 + 0.75 * v.vel * (0.4 + 1.2 * tone()));
        const double t1 = m_s.t60Low + (m_s.t60High - m_s.t60Low) * pos;
        const double B = m_s.inharm0 + m_s.inharmSlope * pos;
        v.n = 0;
        double sum2 = 0;
        for (int k = 1; k <= m_s.partials && v.n < ModalVoice::P; ++k) {
            const bool bell = m_s.ratios[0] > 0;
            const double ratio = bell ? m_s.ratios[k - 1] : k * std::sqrt(1.0 + B * k * k);
            const double fk = f * ratio;
            if (fk > 17000.0) break;
            double a = std::pow(double(k), -m_s.ampTilt) * std::exp(-(k - 1) * (1.0 - bright) * 0.45);
            if (!bell) a *= 0.35 + 0.65 * std::fabs(std::sin(kPi * k * 0.118));   // the hammer hits the string a little off the end
            const double tau = t1 / (1.0 + m_s.partialDecay * (k - 1));
            const double w = kTwoPi * fk / kSr, d = std::exp(-6.9078 / (tau * kSr));   // 60 dB in 'tau' seconds
            const int i = v.n++;
            v.cr[i] = d * std::cos(w); v.ci[i] = d * std::sin(w);
            v.zr[i] = a; v.zi[i] = 0;
            v.amp[i] = 1.f;
            sum2 += a * a;
        }
        const double norm = 0.45 * (0.2 + 0.8 * std::pow(v.vel, 1.2)) / std::sqrt(std::max(sum2, 1e-9));
        for (int i = 0; i < v.n; ++i) { v.zr[i] *= norm; }
        const double pan = clamp01((v.note - 21) / 87.0) - 0.5;   // low notes left, high notes right
        v.panL = float(std::cos((pan * 0.6 + 0.5) * kPi * 0.5) * 1.41421), v.panR = float(std::sin((pan * 0.6 + 0.5) * kPi * 0.5) * 1.41421);
        v.noiseEnv = float(m_s.hammer * v.vel);
        v.lpN = 0; v.lfo = 0; v.tail = 1.f;
    }
    bool renderVoice(ModalVoice& v, float* io, int frames, float gain) override {
        const double lfoInc = kTwoPi * m_s.tremRate / kSr;
        for (int i = 0; i < frames; ++i) {
            double s = 0, mag = 0;
            for (int k = 0; k < v.n; ++k) {
                s += v.zr[k];
                mag += std::fabs(v.zr[k]) + std::fabs(v.zi[k]);
                const double nr = v.zr[k] * v.cr[k] - v.zi[k] * v.ci[k];
                v.zi[k] = v.zr[k] * v.ci[k] + v.zi[k] * v.cr[k];
                v.zr[k] = nr;
            }
            float x = float(s);
            if (v.noiseEnv > 1e-5f) { v.lpN += 0.25f * (noiseNext(v.rng) - v.lpN); x += v.lpN * v.noiseEnv; v.noiseEnv *= 0.9965f; }
            if (m_s.tremDepth > 0) { x *= float(1.0 - m_s.tremDepth * 0.5 + m_s.tremDepth * 0.5 * std::sin(v.lfo)); v.lfo += lfoInc; }
            if (!v.gate) v.relEnv *= v.relK;
            if (v.fade < 1.f) v.fade = std::min(1.f, v.fade + 1.f / 32.f);
            x *= v.relEnv * v.fade * gain;
            io[2 * i] += x * v.panL;
            io[2 * i + 1] += x * v.panR;
            v.t += 1.0 / kSr;
            v.tail = float(mag);
            if (v.relEnv < 1e-4f || (mag < 2e-5 && v.noiseEnv < 1e-4f)) return false;
        }
        return true;
    }
private:
    ModalSpec m_s;
};

// ---------------------------------------------------------------------------------------------------------------- plucked string (Karplus-Strong)

struct StringSpec {
    double c0;          // loop filter: 0.02 (bright) .. 0.48 (dark)
    double t60;         // decay time of the string at A4 (seconds); lower notes ring longer
    double pick;        // pick position, as a part of the string length
    double exciteBright;// 0 (soft noise) .. 1 (full noise)
    double relTau;
    double drive;       // 0: clean; otherwise a tanh amplifier behind the string
    double cabinet;     // lowpass of the amplifier (Hz), 0: none
    double trim;
};

struct StringVoice : VoiceBase {
    static constexpr int N = 8192;
    std::array<float, N> buf;
    int len = 64, pos = 0;
    float prev = 0.f, apIn = 0.f, apOut = 0.f, eta = 0.f, c = 0.3f, g = 0.99f, cab = 0.f, env = 0.f;
};

class StringInstrument : public Poly<StringVoice> {
public:
    StringInstrument(std::string id, const StringSpec& s) : Poly(std::move(id), float(s.trim)), m_s(s) {}
protected:
    double releaseTau(const StringVoice&) const override { return m_s.relTau; }
    void start(StringVoice& v) override {
        const double f = noteFreq(v.note);
        const double c = std::clamp(m_s.c0 - (tone() - 0.5) * 0.24, 0.02, 0.48);
        const double D = kSr / f;
        int N = int(std::floor(D - c - 0.5));
        N = std::clamp(N, 4, StringVoice::N - 4);
        const double d = D - c - N;                               // 0.5 .. 1.5 samples for the allpass
        v.len = N; v.pos = 0; v.c = float(c); v.eta = float((1.0 - d) / (1.0 + d));
        v.prev = v.apIn = v.apOut = v.cab = v.env = 0.f;
        const double t60 = m_s.t60 * std::pow(440.0 / f, 0.35) + 0.1;
        v.g = float(std::exp(-6.9078 / (f * t60)));
        // the excitation: a burst of noise, softer for a weak note, with the comb of the pick position
        std::array<float, StringVoice::N>& b = v.buf;
        const double bright = clamp01(m_s.exciteBright * (0.35 + 0.65 * v.vel) * (0.6 + 0.8 * tone()));
        const float a = float(1.0 - bright * 0.92);
        float lp = 0.f, sum2 = 0.f;
        for (int i = 0; i < N; ++i) { lp = a * lp + (1.f - a) * noiseNext(v.rng); m_tmp[size_t(i)] = lp; }
        const int k = std::max(1, int(m_s.pick * N));                 // the comb of the pick position
        for (int i = 0; i < N; ++i) { b[size_t(i)] = m_tmp[size_t(i)] - (i >= k ? m_tmp[size_t(i - k)] : 0.f); sum2 += b[size_t(i)] * b[size_t(i)]; }
        const float rms = std::sqrt(sum2 / float(N)) + 1e-6f;
        const float want = float(0.22 * std::pow(v.vel, 0.9) + 0.02);
        for (int i = 0; i < N; ++i) b[size_t(i)] *= want / rms;
    }
    bool renderVoice(StringVoice& v, float* io, int frames, float gain) override {
        const float cabK = m_s.cabinet > 0 ? float(1.0 - std::exp(-kTwoPi * m_s.cabinet / kSr)) : 1.f;
        const float pl = 0.7071f * 1.41421f, pr = 0.7071f * 1.41421f;
        for (int i = 0; i < frames; ++i) {
            const float cur = v.buf[size_t(v.pos)];
            const float f = (1.f - v.c) * cur + v.c * v.prev;
            v.prev = cur;
            const float ap = v.eta * (f - v.apOut) + v.apIn;
            v.apIn = f; v.apOut = ap;
            const float nw = v.g * ap;
            v.buf[size_t(v.pos)] = nw;
            if (++v.pos >= v.len) v.pos = 0;
            float x = nw;
            if (m_s.drive > 0) { x = std::tanh(x * float(m_s.drive)) * 0.5f; v.cab += cabK * (x - v.cab); x = v.cab; }
            if (!v.gate) v.relEnv *= v.relK;
            if (v.fade < 1.f) v.fade = std::min(1.f, v.fade + 1.f / 32.f);
            x *= v.relEnv * v.fade * gain;
            io[2 * i] += x * pl;
            io[2 * i + 1] += x * pr;
            v.env = std::max(v.env * 0.9997f, std::fabs(nw));
            v.t += 1.0 / kSr;
        }
        return !(v.relEnv < 1e-4f || (v.t > 0.2 && v.env < 2e-5f));
    }
private:
    StringSpec m_s;
    std::array<float, StringVoice::N> m_tmp{};
};

// ---------------------------------------------------------------------------------------------------------------- FM (electric piano, FM synthesizer)

struct FmSpec {
    bool rhodes;
    double t60, relTau, trim;
};

struct FmVoice : VoiceBase {
    double pc = 0, pm1 = 0, pm2 = 0, pc2 = 0;
    double f = 440, dec = 1.0;
};

class FmInstrument : public Poly<FmVoice> {
public:
    FmInstrument(std::string id, const FmSpec& s) : Poly(std::move(id), float(s.trim)), m_s(s) {}
protected:
    double releaseTau(const FmVoice&) const override { return m_s.relTau; }
    void start(FmVoice& v) override { v.f = noteFreq(v.note); v.pc = v.pm1 = v.pm2 = v.pc2 = 0; v.dec = 1.0; }
    bool renderVoice(FmVoice& v, float* io, int frames, float gain) override {
        const double w = kTwoPi * v.f / kSr;
        const double tn = 0.4 + 1.2 * tone();
        const double pos = clamp01((v.note - 36) / 60.0);
        const double tau = m_s.t60 / (1.0 + 1.5 * pos);
        const double bark = (m_s.rhodes && v.f * 14.0 < 16000.0) ? 1.0 : 0.0;
        const double kDec = std::exp(-1.0 / (tau * kSr));
        const float panL = 0.7071f * 1.41421f;
        for (int i = 0; i < frames; ++i) {
            double s;
            const double tt = v.t;
            if (m_s.rhodes) {
                const double i1 = (0.5 + 1.5 * v.vel) * tn * std::exp(-tt / (tau * 0.5)), i2 = (0.25 + 1.0 * v.vel) * tn * bark * std::exp(-tt / 0.12);
                s = std::sin(v.pc + i1 * std::sin(v.pm1) + i2 * std::sin(v.pm2));
                v.pm2 += w * 14.0;
            } else {
                const double dec = 0.35 + 0.65 * std::exp(-tt / 0.28);
                const double i1 = (1.0 + 3.0 * v.vel) * tn * dec, i2 = 0.8 * (0.4 + v.vel) * tn * std::exp(-tt / 0.45);
                s = 0.65 * std::sin(v.pc + i1 * std::sin(v.pm1)) + 0.35 * std::sin(v.pc2 + i2 * std::sin(v.pm2));
                v.pm2 += w * 3.5;
                v.pc2 += w * 1.003;
            }
            v.pc += w; v.pm1 += w * (m_s.rhodes ? 1.0 : 2.0);
            if (v.pc >= kTwoPi) v.pc -= kTwoPi;
            if (v.pm1 >= kTwoPi) v.pm1 -= kTwoPi;
            if (v.pm2 >= kTwoPi) v.pm2 -= kTwoPi;
            if (v.pc2 >= kTwoPi) v.pc2 -= kTwoPi;
            float amp;
            if (m_s.rhodes) { v.lvl = std::min(1.f, v.lvl + 1.f / 88.f); v.dec *= kDec; amp = v.lvl * float(v.dec); }
            else { amp = stepAdsr(v, 1.f / 220.f, 0.45f / (0.5f * float(kSr)), 0.55f); }
            if (!v.gate) v.relEnv *= v.relK;
            if (v.fade < 1.f) v.fade = std::min(1.f, v.fade + 1.f / 32.f);
            const float x = float(s) * amp * v.relEnv * v.fade * gain * (0.25f + 0.75f * v.vel);
            io[2 * i] += x * panL;
            io[2 * i + 1] += x * panL;
            v.t += 1.0 / kSr;
            if (v.relEnv < 1e-4f || amp < 2e-5f) return false;
        }
        return true;
    }
private:
    FmSpec m_s;
};

// ---------------------------------------------------------------------------------------------------------------- organ

struct OrganSpec {
    bool pipe;
    double trim;
};

struct OrganVoice : VoiceBase {
    double ph[10] = {};
    double lfo = 0;
    float click = 0.f, lpN = 0.f;
};

class OrganInstrument : public Poly<OrganVoice> {
public:
    OrganInstrument(std::string id, const OrganSpec& s) : Poly(std::move(id), float(s.trim)), m_s(s) {}
protected:
    double releaseTau(const OrganVoice&) const override { return m_s.pipe ? 0.22 : 0.025; }
    void start(OrganVoice& v) override { for (double& p : v.ph) p = 0; v.lfo = 0; v.click = 1.f; v.lpN = 0.f; }
    bool renderVoice(OrganVoice& v, float* io, int frames, float gain) override {
        // Hammond: 16', 5 1/3', 8', 4', 2 2/3', 2', 1 3/5', 1 1/3', 1'  at drawbar levels 8 8 8 4 0 3 0 0 2 (a bright jazz setting)
        static const double hr[9] = {0.5, 1.5, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 8.0};
        static const double hl[9] = {1.0, 1.0, 1.0, 0.5, 0.0, 0.375, 0.0, 0.0, 0.25};
        // pipe organ: 16', 8', 4', 2 2/3', 2' and a mixture
        static const double pr[7] = {0.5, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0};
        static const double pl[7] = {0.55, 1.0, 0.7, 0.3, 0.35, 0.18, 0.12};
        const double f = noteFreq(v.note), tn = 0.35 + 1.3 * tone();
        const int n = m_s.pipe ? 7 : 9;
        const float panL = 0.7071f * 1.41421f;
        double norm = 0;
        for (int k = 0; k < n; ++k) { const double a = m_s.pipe ? pl[k] : hl[k]; norm += a * a * (k >= 3 ? tn : 1.0); }
        const float scale = float(0.42 / std::sqrt(norm));
        const double attack = m_s.pipe ? 0.035 : 0.004;
        for (int i = 0; i < frames; ++i) {
            const double vib = m_s.pipe ? 1.0 + 0.0008 * std::sin(v.lfo * 0.8) : 1.0 + 0.0016 * std::sin(v.lfo);   // Leslie-like movement
            double s = 0;
            for (int k = 0; k < n; ++k) {
                const double r = m_s.pipe ? pr[k] : hr[k];
                double a = m_s.pipe ? pl[k] : hl[k];
                if (k >= 3) a *= tn;
                if (a <= 0 || f * r > 17000) continue;
                s += a * std::sin(v.ph[k]);
                v.ph[k] += kTwoPi * f * r * vib / kSr;
                if (v.ph[k] > kTwoPi) v.ph[k] -= kTwoPi;
            }
            if (!m_s.pipe) s += 0.35 * std::exp(-v.t / 0.28) * std::sin(v.ph[3] * 1.0 + 0.0);   // key percussion on the second harmonic
            float x = float(s) * scale;
            x *= float(1.0 + (m_s.pipe ? 0.0 : 0.09) * std::sin(v.lfo * 1.0));
            v.lfo += kTwoPi * 6.7 / kSr;
            if (v.click > 1e-4f) { x += noiseNext(v.rng) * v.click * (m_s.pipe ? 0.04f : 0.09f) * (m_s.pipe ? std::min(1.f, float(v.t) * 20.f) : 1.f); v.click *= m_s.pipe ? 0.9994f : 0.992f; }
            const float att = float(std::min(1.0, v.t / attack));
            if (!v.gate) v.relEnv *= v.relK;
            if (v.fade < 1.f) v.fade = std::min(1.f, v.fade + 1.f / 32.f);
            x *= att * v.relEnv * v.fade * gain * (0.55f + 0.45f * v.vel);
            io[2 * i] += x * panL;
            io[2 * i + 1] += x * panL;
            v.t += 1.0 / kSr;
            if (v.relEnv < 1e-4f) return false;
        }
        return true;
    }
private:
    OrganSpec m_s;
};

// ---------------------------------------------------------------------------------------------------------------- subtractive

struct SubSpec {
    int nOsc;                  // oscillators (saw), alternately left and right
    float detune[8];           // cents
    float saw, pulse, sine;    // level of the oscillator shapes
    float pulseW;
    float cut, kt, res;        // filter: cutoff at middle C (Hz), key tracking (0..1), resonance (0..1)
    float fEnv, fAtk, fDec;    // filter envelope: octaves, swell time (0: decay from the top), decay time
    float a, d, s, r;          // amplitude: seconds, sustain level
    float vibRate, vibCents, vibDelay;
    float breath;
    int formants;
    float fmtF[3], fmtQ[3], fmtG[3];
    float fmtMix;              // 0: no formants; else the formant bank is mixed in (1: only the bank)
    float pitchOct, pitchTau;  // pitch drop at the start (808)
    float decayTau;            // > 0: the level falls exponentially while the key is held (808)
    float drive;
    float trim;
};

struct Svf { float ic1 = 0, ic2 = 0; };

struct SubVoice : VoiceBase {
    double ph[8] = {};
    Svf lp[2];
    Svf fm[2][3];
    double vib = 0;
    double dec = 1.0;
    float g = 0.1f, k = 1.f, a1 = 0, a2 = 0, a3 = 0;   // current filter coefficients
    int coefCount = 0;
    double f = 261.6;
};

class SubInstrument : public Poly<SubVoice> {
public:
    SubInstrument(std::string id, const SubSpec& s) : Poly(std::move(id), s.trim), m_s(s) {}
protected:
    double releaseTau(const SubVoice&) const override { return m_s.r; }
    void start(SubVoice& v) override {
        v.f = noteFreq(v.note);
        for (int i = 0; i < 8; ++i) v.ph[i] = double((v.rng = v.rng * 1664525u + 1013904223u) >> 8) / 16777216.0;
        v.lp[0] = v.lp[1] = Svf{};
        for (auto& ch : v.fm) for (Svf& s : ch) s = Svf{};
        v.vib = 0; v.coefCount = 0; v.dec = 1.0;
    }
    static inline void coefs(float fc, float q, float& g, float& k, float& a1, float& a2, float& a3) {
        g = std::tan(float(kPi) * std::min(fc, 18000.f) / float(kSr));
        k = 1.f / q;
        a1 = 1.f / (1.f + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }
    static inline void tick(Svf& s, float x, float a1, float a2, float a3, float k, float& lowOut, float& bandOut) {
        const float v3 = x - s.ic2;
        const float v1 = a1 * s.ic1 + a2 * v3;
        const float v2 = s.ic2 + a2 * s.ic1 + a3 * v3;
        s.ic1 = 2.f * v1 - s.ic1;
        s.ic2 = 2.f * v2 - s.ic2;
        lowOut = v2; bandOut = v1;
        (void)k;
    }
    bool renderVoice(SubVoice& v, float* io, int frames, float gain) override {
        const SubSpec& sp = m_s;
        const float aInc = 1.f / std::max(1.f, sp.a * float(kSr));
        const float dDec = sp.d > 0 ? (1.f - sp.s) / (sp.d * float(kSr)) : 1.f;
        const double kDecay = sp.decayTau > 0 ? std::exp(-1.0 / (sp.decayTau * kSr)) : 1.0;
        const float toneMul = std::exp2((tone() - 0.5f) * 3.f);
        const float q = 0.6f + sp.res * 7.f;
        const double vibInc = kTwoPi * sp.vibRate / kSr;
        double detMul[8];
        for (int k = 0; k < 8; ++k) detMul[k] = std::exp2(sp.detune[k] / 1200.0);
        float fmtA1[3], fmtA2[3], fmtA3[3], fmtK[3], fmtG[3];
        for (int i = 0; i < sp.formants; ++i) {
            float g, k;
            coefs(sp.fmtF[i] * (0.8f + 0.4f * toneMul * 0.5f), sp.fmtQ[i], g, k, fmtA1[i], fmtA2[i], fmtA3[i]);
            fmtK[i] = k; fmtG[i] = sp.fmtG[i];
        }
        for (int i = 0; i < frames; ++i) {
            // per-sample envelope and pitch
            float amp;
            if (sp.decayTau > 0) { v.lvl = std::min(1.f, v.lvl + aInc); v.dec *= kDecay; amp = v.lvl * float(v.dec); }
            else amp = stepAdsr(v, aInc, dDec, sp.s);
            double fHz = v.f;
            if (sp.pitchOct != 0) fHz *= std::exp2(sp.pitchOct * std::exp(-v.t / sp.pitchTau));
            double vibMul = 1.0;
            if (sp.vibCents > 0) {
                const double ramp = clamp01((v.t - sp.vibDelay) / 0.4);
                vibMul = std::exp2(sp.vibCents * ramp * std::sin(v.vib) / 1200.0);
                v.vib += vibInc;
            }
            float oL = 0.f, oR = 0.f;
            if (sp.nOsc > 0) {
                for (int k = 0; k < sp.nOsc; ++k) {
                    const double fk = fHz * vibMul * detMul[k];
                    const double dt = fk / kSr;
                    double& ph = v.ph[k];
                    ph += dt; if (ph >= 1.0) ph -= 1.0;
                    float s = 0.f;
                    if (sp.saw > 0) {
                        float x = float(2.0 * ph - 1.0);
                        // polyBLEP: removes most of the aliasing of the jump
                        if (ph < dt) { const double t = ph / dt; x -= float(t + t - t * t - 1.0); }
                        else if (ph > 1.0 - dt) { const double t = (ph - 1.0) / dt; x -= float(t * t + t + t + 1.0); }
                        s += x * sp.saw;
                    }
                    if (sp.pulse > 0) {
                        double p2 = ph + 1.0 - sp.pulseW; if (p2 >= 1.0) p2 -= 1.0;
                        float x = ph < sp.pulseW ? 1.f : -1.f;
                        if (ph < dt) { const double t = ph / dt; x += float(t + t - t * t - 1.0); }
                        else if (ph > 1.0 - dt) { const double t = (ph - 1.0) / dt; x += float(t * t + t + t + 1.0); }
                        if (p2 < dt) { const double t = p2 / dt; x -= float(t + t - t * t - 1.0); }
                        else if (p2 > 1.0 - dt) { const double t = (p2 - 1.0) / dt; x -= float(t * t + t + t + 1.0); }
                        s += x * sp.pulse;
                    }
                    if (sp.sine > 0) s += float(std::sin(kTwoPi * ph)) * sp.sine + (sp.saw > 0 || sp.pulse > 0 ? 0.f : float(0.18 * std::sin(kTwoPi * 2 * ph) + 0.07 * std::sin(kTwoPi * 3 * ph)) * sp.sine);
                    if (sp.nOsc == 1) { oL += s; oR += s; }
                    else if (k % 2 == 0) oL += s;
                    else oR += s;
                }
                const float norm = 1.f / std::sqrt(float(std::max(1, (sp.nOsc + 1) / 2)));
                oL *= norm; oR *= norm;
                if (sp.nOsc % 2 == 1 && sp.nOsc > 1) {}   // the centre oscillator (even index) is already on the left: both sides are mixed below
            }
            if (sp.breath > 0) { const float n = noiseNext(v.rng) * sp.breath * (0.5f + 0.5f * v.vel); oL += n; oR += n; }
            // filter with its envelope; the coefficients are renewed every 8 samples
            if ((v.coefCount++ & 7) == 0) {
                float env = 0.f;
                if (sp.fEnv != 0) env = sp.fAtk > 0 ? float(1.0 - std::exp(-v.t / sp.fAtk)) * float(std::exp(-v.t / std::max(sp.fDec, 0.05f))) * 1.4f : float(std::exp(-v.t / std::max(sp.fDec, 0.02f)));
                const float vk = 0.6f + 0.8f * v.vel;
                const float fc = sp.cut * std::pow(float(v.f) / 261.63f, sp.kt) * std::exp2(sp.fEnv * env) * toneMul * vk;
                coefs(std::max(fc, 40.f), q, v.g, v.k, v.a1, v.a2, v.a3);
            }
            float lowL, bandL, lowR, bandR;
            tick(v.lp[0], oL, v.a1, v.a2, v.a3, v.k, lowL, bandL);
            tick(v.lp[1], oR, v.a1, v.a2, v.a3, v.k, lowR, bandR);
            float xl = lowL, xr = lowR;
            if (sp.formants > 0) {
                float bl = 0, br = 0;
                for (int j = 0; j < sp.formants; ++j) {
                    float lo, b1, b2;
                    tick(v.fm[0][j], oL, fmtA1[j], fmtA2[j], fmtA3[j], fmtK[j], lo, b1);
                    tick(v.fm[1][j], oR, fmtA1[j], fmtA2[j], fmtA3[j], fmtK[j], lo, b2);
                    bl += b1 * fmtG[j] / fmtQ(j); br += b2 * fmtG[j] / fmtQ(j);
                }
                xl = xl * (1.f - sp.fmtMix) + bl * sp.fmtMix * 4.f;
                xr = xr * (1.f - sp.fmtMix) + br * sp.fmtMix * 4.f;
            }
            if (sp.drive > 0) { xl = std::tanh(xl * sp.drive) / std::tanh(sp.drive); xr = std::tanh(xr * sp.drive) / std::tanh(sp.drive); }
            if (!v.gate) v.relEnv *= v.relK;
            if (v.fade < 1.f) v.fade = std::min(1.f, v.fade + 1.f / 32.f);
            const float out = amp * v.relEnv * v.fade * gain * (0.35f + 0.65 * v.vel);
            io[2 * i] += xl * out;
            io[2 * i + 1] += xr * out;
            v.t += 1.0 / kSr;
            if (v.relEnv < 1e-4f || (v.t > 0.05 && amp < 1e-5f)) return false;
        }
        return true;
    }
private:
    float fmtQ(int j) const { return m_s.fmtQ[j]; }
    SubSpec m_s;
};

// ---------------------------------------------------------------------------------------------------------------- the list

struct Entry {
    InstrumentInfo info;
    std::function<std::shared_ptr<Instrument>()> make;
};

SubSpec subDefault() {
    SubSpec s{};
    s.nOsc = 1; s.saw = 1.f; s.pulseW = 0.5f; s.cut = 3000.f; s.kt = 0.6f; s.res = 0.1f; s.fDec = 0.3f;
    s.a = 0.01f; s.d = 0.1f; s.s = 1.f; s.r = 0.2f;
    s.trim = 0.3f;
    return s;
}

std::vector<Entry> buildList() {
    std::vector<Entry> v;
    auto add = [&](const char* id, const char* name, const char* cat, std::function<std::shared_ptr<Instrument>()> f) { v.push_back({{id, name, cat}, std::move(f)}); };

    ModalSpec piano{};
    piano.partials = 14; piano.inharm0 = 0.00012; piano.inharmSlope = 0.0007; piano.ampTilt = 0.9; piano.t60Low = 7.0; piano.t60High = 2.2; piano.partialDecay = 0.9;
    piano.relTau = 0.14; piano.hammer = 0.045; piano.trim = 1.2f;
    add("inst:grand-piano", "Grand Piano", "Keys", [piano] { return std::make_shared<ModalInstrument>("inst:grand-piano", piano); });

    FmSpec rhodes{true, 3.0, 0.3, 1.f};
    add("inst:rhodes-piano", "Rhodes Piano", "Keys", [rhodes] { return std::make_shared<FmInstrument>("inst:rhodes-piano", rhodes); });

    StringSpec harpsi{0.07, 1.6, 0.18, 1.0, 0.05, 0, 0, 1.3f};
    add("inst:harpsichord", "Harpsichord", "Keys", [harpsi] { return std::make_shared<StringInstrument>("inst:harpsichord", harpsi); });

    add("inst:hammond-organ", "Hammond Organ", "Organ", [] { return std::make_shared<OrganInstrument>("inst:hammond-organ", OrganSpec{false, 1.f}); });
    add("inst:pipe-organ", "Pipe Organ", "Organ", [] { return std::make_shared<OrganInstrument>("inst:pipe-organ", OrganSpec{true, 1.f}); });

    FmSpec fmsyn{false, 2.0, 0.3, 1.f};
    add("inst:fm-synthesizer", "FM Synthesizer", "Synth", [fmsyn] { return std::make_shared<FmInstrument>("inst:fm-synthesizer", fmsyn); });

    SubSpec pad = subDefault();
    pad.nOsc = 6; pad.detune[0] = -13; pad.detune[1] = 13; pad.detune[2] = -6; pad.detune[3] = 7; pad.detune[4] = 0; pad.detune[5] = 3;
    pad.cut = 1900; pad.kt = 0.5f; pad.res = 0.15f; pad.a = 0.7f; pad.d = 0.4f; pad.s = 0.85f; pad.r = 1.0f; pad.vibRate = 0; pad.trim = 0.55f;
    add("inst:synth-pad", "Synth Pad", "Synth", [pad] { return std::make_shared<SubInstrument>("inst:synth-pad", pad); });

    SubSpec lead = subDefault();
    lead.nOsc = 7; for (int i = 0; i < 7; ++i) lead.detune[i] = (i - 3) * 7.f;
    lead.cut = 6500; lead.kt = 0.7f; lead.res = 0.12f; lead.a = 0.005f; lead.d = 0.25f; lead.s = 0.9f; lead.r = 0.25f;
    lead.vibRate = 5.5f; lead.vibCents = 7; lead.vibDelay = 0.25f; lead.trim = 0.4f;
    add("inst:supersaw-lead", "Supersaw Lead", "Synth", [lead] { return std::make_shared<SubInstrument>("inst:supersaw-lead", lead); });

    SubSpec b808 = subDefault();
    b808.nOsc = 1; b808.saw = 0; b808.sine = 1.f; b808.cut = 600; b808.kt = 0.2f; b808.res = 0.05f; b808.a = 0.002f; b808.d = 0.f; b808.s = 1.f; b808.r = 0.14f;
    b808.pitchOct = 0.9f; b808.pitchTau = 0.035f; b808.decayTau = 1.1f; b808.drive = 2.2f; b808.trim = 0.9f;
    add("inst:808-bass", "808 Bass", "Bass", [b808] { return std::make_shared<SubInstrument>("inst:808-bass", b808); });

    StringSpec ebass{0.36, 2.4, 0.3, 0.55, 0.16, 0, 0, 1.2f};
    add("inst:electric-bass", "Electric Bass", "Bass", [ebass] { return std::make_shared<StringInstrument>("inst:electric-bass", ebass); });

    StringSpec steel{0.13, 3.2, 0.16, 1.0, 0.22, 0, 0, 1.4f};
    add("inst:steel-guitar", "Acoustic Steel Guitar", "Guitar", [steel] { return std::make_shared<StringInstrument>("inst:steel-guitar", steel); });
    StringSpec nylon{0.3, 2.2, 0.22, 0.7, 0.2, 0, 0, 1.4f};
    add("inst:nylon-guitar", "Acoustic Nylon Guitar", "Guitar", [nylon] { return std::make_shared<StringInstrument>("inst:nylon-guitar", nylon); });
    StringSpec eguitar{0.15, 3.0, 0.12, 1.0, 0.18, 4.0, 4200, 1.6f};
    add("inst:electric-guitar", "Electric Guitar", "Guitar", [eguitar] { return std::make_shared<StringInstrument>("inst:electric-guitar", eguitar); });

    SubSpec strings = subDefault();
    strings.nOsc = 6; strings.detune[0] = -15; strings.detune[1] = 15; strings.detune[2] = -7; strings.detune[3] = 8; strings.detune[4] = 0; strings.detune[5] = 2;
    strings.cut = 2700; strings.kt = 0.75f; strings.res = 0.1f; strings.a = 0.28f; strings.d = 0.5f; strings.s = 0.9f; strings.r = 0.5f;
    strings.vibRate = 5.2f; strings.vibCents = 6; strings.vibDelay = 0.4f; strings.trim = 0.55f;
    add("inst:string-ensemble", "String Ensemble", "Strings", [strings] { return std::make_shared<SubInstrument>("inst:string-ensemble", strings); });

    StringSpec harp{0.2, 4.0, 0.25, 0.55, 0.9, 0, 0, 1.2f};
    add("inst:harp", "Harp", "Strings", [harp] { return std::make_shared<StringInstrument>("inst:harp", harp); });

    SubSpec flute = subDefault();
    flute.nOsc = 1; flute.saw = 0; flute.sine = 1.f; flute.cut = 5200; flute.kt = 0.8f; flute.res = 0.05f; flute.a = 0.07f; flute.d = 0.06f; flute.s = 0.95f; flute.r = 0.13f;
    flute.vibRate = 5.0f; flute.vibCents = 9; flute.vibDelay = 0.4f; flute.breath = 0.03f; flute.trim = 0.7f;
    add("inst:flute", "Flute", "Winds", [flute] { return std::make_shared<SubInstrument>("inst:flute", flute); });

    SubSpec trumpet = subDefault();
    trumpet.nOsc = 1; trumpet.saw = 0.8f; trumpet.pulse = 0.35f; trumpet.pulseW = 0.3f; trumpet.cut = 650; trumpet.kt = 0.9f; trumpet.res = 0.18f;
    trumpet.fEnv = 2.6f; trumpet.fAtk = 0.06f; trumpet.fDec = 0.5f; trumpet.a = 0.04f; trumpet.d = 0.12f; trumpet.s = 0.85f; trumpet.r = 0.12f;
    trumpet.vibRate = 5.5f; trumpet.vibCents = 9; trumpet.vibDelay = 0.35f; trumpet.breath = 0.01f; trumpet.trim = 0.8f;
    add("inst:trumpet", "Trumpet", "Brass", [trumpet] { return std::make_shared<SubInstrument>("inst:trumpet", trumpet); });

    SubSpec sax = subDefault();
    sax.nOsc = 1; sax.saw = 0.7f; sax.pulse = 0.5f; sax.pulseW = 0.4f; sax.cut = 1800; sax.kt = 0.8f; sax.res = 0.3f; sax.a = 0.05f; sax.d = 0.1f; sax.s = 0.9f; sax.r = 0.1f;
    sax.vibRate = 5.0f; sax.vibCents = 13; sax.vibDelay = 0.3f; sax.breath = 0.05f;
    sax.formants = 2; sax.fmtF[0] = 900; sax.fmtF[1] = 1900; sax.fmtQ[0] = 3.5f; sax.fmtQ[1] = 4.f; sax.fmtG[0] = 1.f; sax.fmtG[1] = 0.6f; sax.fmtMix = 0.4f; sax.trim = 0.85f;
    add("inst:alto-saxophone", "Alto Saxophone", "Winds", [sax] { return std::make_shared<SubInstrument>("inst:alto-saxophone", sax); });

    SubSpec vib{};
    ModalSpec vibes{};
    vibes.partials = 3; vibes.ratios[0] = 1.0; vibes.ratios[1] = 3.98; vibes.ratios[2] = 9.9; vibes.ampTilt = 1.0; vibes.t60Low = 6.0; vibes.t60High = 2.5; vibes.partialDecay = 2.5;
    vibes.relTau = 0.4; vibes.tremRate = 5.5; vibes.tremDepth = 0.3; vibes.hammer = 0.03; vibes.trim = 1.2f;
    (void)vib;
    add("inst:vibraphone", "Vibraphone", "Mallets", [vibes] { return std::make_shared<ModalInstrument>("inst:vibraphone", vibes); });

    SubSpec choir = subDefault();
    choir.nOsc = 3; choir.detune[0] = -11; choir.detune[1] = 11; choir.detune[2] = 0; choir.cut = 5000; choir.kt = 0.3f; choir.res = 0.f;
    choir.a = 0.35f; choir.d = 0.3f; choir.s = 0.9f; choir.r = 0.6f; choir.vibRate = 5.0f; choir.vibCents = 14; choir.vibDelay = 0.3f; choir.breath = 0.01f;
    choir.formants = 3; choir.fmtF[0] = 800; choir.fmtF[1] = 1150; choir.fmtF[2] = 2900; choir.fmtQ[0] = 6.f; choir.fmtQ[1] = 7.f; choir.fmtQ[2] = 9.f;
    choir.fmtG[0] = 1.f; choir.fmtG[1] = 0.5f; choir.fmtG[2] = 0.15f; choir.fmtMix = 1.f; choir.trim = 0.5f;
    add("inst:choir", "Choir", "Voice", [choir] { return std::make_shared<SubInstrument>("inst:choir", choir); });
    return v;
}

const std::vector<Entry>& list() { static const std::vector<Entry> l = buildList(); return l; }

}  // namespace

const std::vector<InstrumentInfo>& builtinInstruments() {
    static const std::vector<InstrumentInfo> infos = [] { std::vector<InstrumentInfo> r; for (const Entry& e : list()) r.push_back(e.info); return r; }();
    return infos;
}

std::shared_ptr<Instrument> createBuiltinInstrument(const std::string& id) {
    for (const Entry& e : list()) if (e.info.id == id) return e.make();
    return nullptr;
}

std::string builtinInstrumentName(const std::string& id) {
    for (const Entry& e : list()) if (e.info.id == id) return e.info.name;
    return {};
}

}  // namespace dsp
