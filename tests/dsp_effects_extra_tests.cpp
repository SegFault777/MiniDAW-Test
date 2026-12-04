// The thirteen effects of EffectsExtra.cpp (Utility, Auto Pan, Beat Repeat, Phaser, Flanger, Tremolo, Ring Shifter, Maximizer, Gater, Ping-Pong Delay,
// Gate, De-esser, Stereo Enhancer): each one is checked against what it is supposed to do, not only that it runs.
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
#include "../src/dsp/Effects.h"

int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)
using namespace dsp;

using Buf = std::vector<float>;   // interleaved stereo

static Buf sine(float hz, float amp, int frames, bool opposite = false) {
    Buf b(size_t(frames) * 2);
    for (int i = 0; i < frames; ++i) {
        const float v = amp * std::sin(2.f * 3.14159265f * hz * float(i) / float(kSampleRate));
        b[size_t(2 * i)] = v;
        b[size_t(2 * i + 1)] = opposite ? -v : v;
    }
    return b;
}
static Buf constant(float v, int frames) { return Buf(size_t(frames) * 2, v); }
static Buf impulse(int frames) { Buf b(size_t(frames) * 2, 0.f); b[0] = b[1] = 1.f; return b; }

static std::shared_ptr<Effect> make(const char* id) {
    auto fx = createEffect(id);
    CHECK(fx != nullptr);
    return fx;
}
static void set(Effect& fx, const char* name, float v) {
    Param* p = fx.find(name);
    CHECK(p != nullptr);
    if (p) p->set(v);
}
/// Runs a buffer through the effect in blocks of 512 (and a block that is not a multiple of anything).
static void run(Effect& fx, Buf& b, double bpm = 120.0) {
    const int n = int(b.size() / 2);
    for (int off = 0; off < n;) {
        const int len = std::min(off == 0 ? 333 : 512, n - off);
        fx.setTempo(bpm);
        fx.process(b.data() + size_t(2 * off), len);
        off += len;
    }
}
static float rms(const Buf& b, int from, int to, int ch = 0) {
    double s = 0;
    for (int i = from; i < to; ++i) s += double(b[size_t(2 * i + ch)]) * b[size_t(2 * i + ch)];
    return float(std::sqrt(s / double(std::max(to - from, 1))));
}
static float goertzel(const Buf& b, float hz, int from, int to) {   // the amplitude of one frequency
    double c = 0, s = 0;
    for (int i = from; i < to; ++i) { const double ph = 2.0 * 3.14159265358979 * hz * i / kSampleRate; c += b[size_t(2 * i)] * std::cos(ph); s += b[size_t(2 * i)] * std::sin(ph); }
    return float(2.0 * std::sqrt(c * c + s * s) / double(to - from));
}
static bool finite(const Buf& b) { for (float v : b) if (!std::isfinite(v)) return false; return true; }

int main() {
    // every id is registered, creates an effect and shows up in the list of insert effects
    for (const char* id : {"utility", "autopan", "beatrepeat", "phaser", "flanger", "tremolo", "ringshift", "maximizer", "gater", "pingpong", "gate", "deesser", "stereo"}) {
        auto fx = createEffect(id);
        CHECK(fx != nullptr && std::string(fx->id()) == id && std::string(fx->displayName()).size() > 2 && !fx->params.empty());
        bool listed = false;
        for (const auto& s : insertEffectIds()) listed |= s == id;
        CHECK(listed);
        if (fx) {   // noise in, finite out, for any block size, from the defaults
            Buf b(size_t(4096) * 2);
            unsigned x = 12345;
            for (auto& v : b) { x = x * 1664525u + 1013904223u; v = float(int(x >> 8) & 0xffff) / 32768.f - 1.f; }
            run(*fx, b);
            CHECK(finite(b));
        }
    }
    CHECK(createEffect("no-such-effect") == nullptr);

    // ---- Utility
    {
        auto fx = make("utility"); set(*fx, "Gain", 6.0206f);
        Buf a = sine(440, 0.25f, 4410); run(*fx, a);
        CHECK(std::fabs(rms(a, 2205, 4410) - 0.5f / std::sqrt(2.f)) < 0.01f);               // +6 dB doubles the level
        auto m = make("utility"); set(*m, "Mute", 1);
        Buf z = sine(440, 0.5f, 4410); run(*m, z); CHECK(rms(z, 1000, 4410) < 1e-4f);
        auto inv = make("utility"); set(*inv, "Invert L", 1);
        Buf i = constant(0.5f, 1000); run(*inv, i); CHECK(std::fabs(i[2 * 500] + 0.5f) < 1e-5f && std::fabs(i[2 * 500 + 1] - 0.5f) < 1e-5f);
        auto mono = make("utility"); set(*mono, "Mono", 1);
        Buf st(2000, 0.f); for (int k = 0; k < 1000; ++k) { st[size_t(2 * k)] = 1.f; st[size_t(2 * k + 1)] = 0.f; }
        run(*mono, st); CHECK(std::fabs(st[2 * 500] - 0.5f) < 1e-5f && std::fabs(st[2 * 500 + 1] - 0.5f) < 1e-5f);
        auto w0 = make("utility"); set(*w0, "Width", 0);
        Buf ws(2000, 0.f); for (int k = 0; k < 1000; ++k) { ws[size_t(2 * k)] = 0.8f; ws[size_t(2 * k + 1)] = -0.2f; }
        run(*w0, ws); CHECK(std::fabs(ws[2 * 500] - ws[2 * 500 + 1]) < 1e-5f);              // width 0 = mono
        auto pan = make("utility"); set(*pan, "Pan", 1);
        Buf pb = constant(0.5f, 1000); run(*pan, pb); CHECK(std::fabs(pb[2 * 500]) < 1e-5f && std::fabs(pb[2 * 500 + 1] - 0.5f) < 1e-5f);
        auto ramp = make("utility");   // a gain change is a ramp: no click
        Buf rb = sine(100, 0.5f, 8000); { Buf head(rb.begin(), rb.begin() + 2 * 4000), tail(rb.begin() + 2 * 4000, rb.end()); run(*ramp, head); set(*ramp, "Gain", 24); run(*ramp, tail);
                                           float jump = 0; for (size_t k = 2; k < tail.size(); k += 2) jump = std::max(jump, std::fabs(tail[k] - tail[k - 2])); CHECK(jump < 0.7f); }
    }
    // ---- Auto Pan: starts in the centre, goes right at a quarter cycle; the sync follows the tempo
    {
        auto fx = make("autopan"); set(*fx, "Rate", 1);
        Buf b = constant(1.f, 44100); run(*fx, b);
        CHECK(std::fabs(b[0] - 1.f) < 0.01f && std::fabs(b[1] - 1.f) < 0.01f);
        CHECK(b[2 * 11025] < 0.05f && b[2 * 11025 + 1] > 1.35f);                           // a quarter cycle: all the way to the right
        CHECK(b[2 * 33075] > 1.35f && b[2 * 33075 + 1] < 0.05f);                           // three quarters: all the way to the left
        auto sync = make("autopan"); set(*sync, "Sync", 1);                                // 1/4 note at 120 bpm = 2 Hz: full right after 0.125 s
        Buf s = constant(1.f, 22050); run(*sync, s, 120.0); CHECK(s[2 * 5512] < 0.1f && s[2 * 5512 + 1] > 1.3f);
        Buf s60 = constant(1.f, 22050); auto sync60 = make("autopan"); set(*sync60, "Sync", 1); run(*sync60, s60, 60.0);   // at 60 bpm the same point is after 0.25 s
        CHECK(s60[2 * 11025] < 0.1f && s60[2 * 11025 + 1] > 1.3f);
        auto d0 = make("autopan"); set(*d0, "Depth", 0); Buf c = constant(0.7f, 5000); run(*d0, c); CHECK(std::fabs(c[2 * 3000] - 0.7f) < 1e-4f && std::fabs(c[2 * 3000 + 1] - 0.7f) < 1e-4f);
    }
    // ---- Tremolo
    {
        auto fx = make("tremolo"); set(*fx, "Rate", 2); set(*fx, "Depth", 1);
        Buf b = constant(1.f, 44100); run(*fx, b);
        float lo = 9, hi = -9; double mean = 0;
        for (int i = 0; i < 44100; ++i) { lo = std::min(lo, b[size_t(2 * i)]); hi = std::max(hi, b[size_t(2 * i)]); mean += b[size_t(2 * i)]; }
        CHECK(lo < 0.02f && hi > 0.98f && std::fabs(mean / 44100 - 0.5) < 0.02);
        auto st = make("tremolo"); set(*st, "Rate", 2); set(*st, "Depth", 1); set(*st, "Stereo", 1);
        Buf s = constant(1.f, 44100); run(*st, s);
        CHECK(s[2 * 5512] > 0.98f && s[2 * 5512 + 1] < 0.02f);                              // a quarter cycle: left at its peak, right at its dip
        auto sq = make("tremolo"); set(*sq, "Rate", 1); set(*sq, "Depth", 1); set(*sq, "Shape", 2);
        Buf q = constant(1.f, 44100); run(*sq, q); CHECK(q[2 * 11025] > 0.99f && q[2 * 33075] < 0.01f);   // square: on, then off
    }
    // ---- Phaser: with two stages the notch is at the centre frequency; the bass passes; mix 0 is dry
    {
        auto fx = make("phaser"); set(*fx, "Stages", 2); set(*fx, "Depth", 0); set(*fx, "Feedback", 0); set(*fx, "Center", 800);
        Buf n = sine(800, 0.5f, 22050); run(*fx, n);
        auto fx2 = make("phaser"); set(*fx2, "Stages", 2); set(*fx2, "Depth", 0); set(*fx2, "Feedback", 0); set(*fx2, "Center", 800);
        Buf lowTone = sine(100, 0.5f, 22050); run(*fx2, lowTone);
        CHECK(rms(n, 11025, 22050) < 0.05f && rms(lowTone, 11025, 22050) > 0.5f / std::sqrt(2.f) * 0.9f);
        auto dry = make("phaser"); set(*dry, "Mix", 0); Buf d = sine(800, 0.5f, 4410); const Buf d0 = d; run(*dry, d);
        float diff = 0; for (size_t k = 0; k < d.size(); ++k) diff = std::max(diff, std::fabs(d[k] - d0[k])); CHECK(diff < 1e-6f);
        auto fb = make("phaser"); set(*fb, "Feedback", 0.95f); Buf f = sine(300, 0.9f, 44100); run(*fb, f); CHECK(finite(f));
        float peak = 0; for (float v : f) peak = std::max(peak, std::fabs(v)); CHECK(peak < 12.f);   // feedback does not blow up
    }
    // ---- Flanger: one echo, delayed by the delay time (1 ms = 44.1 frames), half as loud as the dry sound at mix 1
    {
        auto fx = make("flanger"); set(*fx, "Depth", 0); set(*fx, "Feedback", 0); set(*fx, "Delay", 1); set(*fx, "Mix", 1);
        Buf b = impulse(300); run(*fx, b);
        CHECK(std::fabs(b[0] - 0.5f) < 1e-4f);
        CHECK(std::fabs(b[2 * 44] + b[2 * 45] - 0.5f) < 0.01f && b[2 * 44] > 0.4f);
        auto neg = make("flanger"); set(*neg, "Depth", 0); set(*neg, "Delay", 1); set(*neg, "Feedback", -0.5f); set(*neg, "Mix", 1);
        Buf n = impulse(400); run(*neg, n); float second = 0; for (int k = 86; k <= 91; ++k) second += n[size_t(2 * k)]; CHECK(second < -0.05f);   // negative feedback flips the second echo
    }
    // ---- Ring Shifter: a 1000 Hz tone and a 100 Hz carrier give 900 and 1100 Hz, and no 1000 Hz
    {
        auto fx = make("ringshift"); set(*fx, "Frequency", 100);
        Buf b = sine(1000, 0.5f, 44100); run(*fx, b);
        const float a900 = goertzel(b, 900, 4410, 44100), a1100 = goertzel(b, 1100, 4410, 44100), a1000 = goertzel(b, 1000, 4410, 44100);
        CHECK(a900 > 0.2f && a1100 > 0.2f && a1000 < 0.01f);
        auto dry = make("ringshift"); set(*dry, "Mix", 0); Buf d = sine(1000, 0.5f, 4410); const Buf d0 = d; run(*dry, d); CHECK(d == d0);
    }
    // ---- Maximizer: quiet things get louder, a peak never goes over the ceiling
    {
        auto fx = make("maximizer"); set(*fx, "Amount", 1); set(*fx, "Ceiling", 0);
        Buf q = sine(440, 0.2f, 8820); const float before = rms(q, 4410, 8820); run(*fx, q); CHECK(rms(q, 4410, 8820) > before * 1.8f);
        auto fx2 = make("maximizer"); set(*fx2, "Amount", 0.5f); set(*fx2, "Ceiling", -6);
        Buf p = sine(440, 1.5f, 8820); run(*fx2, p); float peak = 0; for (float v : p) peak = std::max(peak, std::fabs(v)); CHECK(peak <= std::pow(10.f, -6.f / 20.f) + 1e-4f);
    }
    // ---- Gater: pattern X.X.X.X. in 1/8 notes at 120 bpm = open, closed, open, closed ... for 0.25 s each
    {
        auto fx = make("gater"); set(*fx, "Pattern", 0); set(*fx, "Step", 1); set(*fx, "Smooth", 0.1f);
        Buf b = constant(1.f, 44100); run(*fx, b, 120.0);
        CHECK(b[2 * 5000] > 0.98f && b[2 * 16000] < 0.02f && b[2 * 27000] > 0.98f && b[2 * 38000] < 0.02f);
        auto half = make("gater"); set(*half, "Depth", 0.5f); set(*half, "Smooth", 0.1f);
        Buf h = constant(1.f, 20000); run(*half, h, 120.0); CHECK(std::fabs(h[2 * 16000] - 0.5f) < 0.02f);   // depth 0.5: the closed step is half
        auto slow = make("gater"); set(*slow, "Smooth", 0.1f); Buf s = constant(1.f, 30000); run(*slow, s, 60.0);   // at 60 bpm the steps are twice as long
        CHECK(s[2 * 16000] > 0.98f && s[2 * 27000] < 0.02f);
    }
    // ---- Ping-Pong Delay: the echo goes right, then left, getting quieter
    {
        auto fx = make("pingpong"); set(*fx, "Time", 100); set(*fx, "Feedback", 0.5f); set(*fx, "Mix", 1);
        Buf b = impulse(20000); run(*fx, b);
        CHECK(b[2 * 4410] > 0.95f && std::fabs(b[2 * 4410 + 1]) < 1e-4f);                  // the first echo is on the left (the side of the first delay line)
        CHECK(std::fabs(b[2 * 8820 + 1] - 0.5f) < 0.01f && std::fabs(b[2 * 8820]) < 1e-4f);   // then on the right, half as loud
        CHECK(std::fabs(b[2 * 13230] - 0.25f) < 0.01f);
        auto sync = make("pingpong"); set(*sync, "Sync", 2); set(*sync, "Mix", 1); set(*sync, "Feedback", 0.5f);   // 1/8 at 120 bpm = 250 ms = 11025 frames
        Buf s = impulse(14000); run(*sync, s, 120.0); CHECK(s[2 * 11025] > 0.95f);
    }
    // ---- Gate: loud passes, quiet is closed
    {
        auto fx = make("gate"); set(*fx, "Threshold", -30); set(*fx, "Attack", 0.1f); set(*fx, "Hold", 10); set(*fx, "Release", 20); set(*fx, "Range", -80);
        Buf loud = sine(440, 0.5f, 22050); run(*fx, loud);
        CHECK(rms(loud, 4410, 22050) > 0.5f / std::sqrt(2.f) * 0.95f);
        Buf quiet = sine(440, 0.005f, 22050); run(*fx, quiet);                              // 46 dB below full scale: under the threshold
        CHECK(rms(quiet, 11025, 22050) < 0.0005f);
        auto range = make("gate"); set(*range, "Threshold", -30); set(*range, "Range", -12); set(*range, "Release", 5); set(*range, "Hold", 0);
        Buf q2 = sine(440, 0.01f, 22050); run(*range, q2); const float ratio = rms(q2, 11025, 22050) / (0.01f / std::sqrt(2.f));
        CHECK(ratio > 0.2f && ratio < 0.32f);                                              // range -12 dB: a quarter of the level
    }
    // ---- De-esser: the sibilance band is turned down, the rest stays
    {
        auto fx = make("deesser");
        Buf s = sine(7000, 0.5f, 22050); run(*fx, s);
        const float ref = 0.5f / std::sqrt(2.f);
        CHECK(rms(s, 11025, 22050) < ref * 0.5f);
        auto fx2 = make("deesser");
        Buf low = sine(300, 0.5f, 22050); run(*fx2, low); CHECK(rms(low, 11025, 22050) > ref * 0.95f);
        auto quiet = make("deesser"); Buf qs = sine(7000, 0.01f, 22050); run(*quiet, qs); CHECK(rms(qs, 11025, 22050) > 0.01f / std::sqrt(2.f) * 0.95f);   // under the threshold: untouched
    }
    // ---- Stereo Enhancer
    {
        auto w0 = make("stereo"); set(*w0, "Width", 0);
        Buf st = sine(2000, 0.5f, 4410, true); run(*w0, st); CHECK(rms(st, 1000, 4410, 0) < 1e-4f && std::fabs(rms(st, 1000, 4410, 0) - rms(st, 1000, 4410, 1)) < 1e-4f);
        auto bass = make("stereo"); set(*bass, "Width", 1); set(*bass, "Bass Mono", 500);
        Buf lowSide = sine(40, 0.5f, 22050, true); run(*bass, lowSide); CHECK(rms(lowSide, 11025, 22050) < 0.5f / std::sqrt(2.f) * 0.12f);   // a pure side signal in the bass is removed
        auto wide = make("stereo"); set(*wide, "Width", 2); set(*wide, "Bass Mono", 20);
        Buf hi = sine(4000, 0.2f, 22050, true); run(*wide, hi); CHECK(rms(hi, 11025, 22050) > 0.2f / std::sqrt(2.f) * 1.9f);   // width 2: the side doubles
        auto same = make("stereo"); set(*same, "Width", 1); set(*same, "Bass Mono", 20);
        Buf c = sine(1000, 0.4f, 8820); const Buf c0 = c; run(*same, c); float diff = 0; for (size_t k = 0; k < c.size(); ++k) diff = std::max(diff, std::fabs(c[k] - c0[k])); CHECK(diff < 1e-5f);   // a mono signal is not touched
    }
    // ---- Beat Repeat: at the interval the last slice is repeated; chance 0 never does
    {
        auto fx = make("beatrepeat"); set(*fx, "Interval", 1); set(*fx, "Grid", 1); set(*fx, "Gate", 1); set(*fx, "Chance", 1); set(*fx, "Mix", 1);   // every 2 beats, 1/8 slice, 1 beat long
        const int N = 88200;
        Buf in(size_t(N) * 2); for (int i = 0; i < N; ++i) in[size_t(2 * i)] = in[size_t(2 * i + 1)] = float(i + 1) * 1e-5f;
        Buf b = in; run(*fx, b, 120.0);
        // at beat 2 (frame 44100) the slice of the 11025 frames before it repeats for 22050 frames
        CHECK(std::fabs(b[size_t(2 * 44100)] - in[size_t(2 * 33075)]) < 1e-6f);
        CHECK(std::fabs(b[size_t(2 * 49100)] - in[size_t(2 * (33075 + 5000))]) < 1e-6f);
        CHECK(std::fabs(b[size_t(2 * (44100 + 11025))] - in[size_t(2 * 33075)]) < 1e-6f);       // the slice starts again
        CHECK(std::fabs(b[size_t(2 * 70000)] - in[size_t(2 * 70000)]) < 1e-6f);                  // after the gate: dry again
        auto none = make("beatrepeat"); set(*none, "Chance", 0);
        Buf d = in; run(*none, d, 120.0); CHECK(d == in);
    }
    std::printf("effects extra fails=%d\n", fails);
    return fails ? 1 : 0;
}
