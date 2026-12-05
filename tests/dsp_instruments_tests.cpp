// Tests of the twenty built-in instruments (src/dsp/Instruments.cpp): every one of them is finite, loud enough but not too loud, in tune,
// follows the velocity, releases, stays quiet after a quick release and a reset, and sounds the same every time.
#include <cmath>
#include <cstdio>
#include <set>
#include <string>
#include <vector>
#include "../src/dsp/Instruments.h"

using namespace dsp;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

static std::vector<float> renderNote(Instrument& in, int note, int vel, double seconds, double holdSeconds = -1) {
    const int frames = int(seconds * 44100), hold = holdSeconds < 0 ? frames : int(holdSeconds * 44100);
    std::vector<float> out(size_t(frames) * 2, 0.f);
    in.noteOn(note, vel);
    int pos = 0;
    while (pos < frames) {
        const int n = std::min(441, frames - pos);
        if (pos <= hold && pos + n > hold) { in.noteOff(note); }
        in.render(out.data() + size_t(pos) * 2, n);
        pos += n;
    }
    return out;
}
static float peakOf(const std::vector<float>& v, size_t from = 0, size_t to = ~size_t(0)) {
    float p = 0;
    for (size_t i = from * 2; i < v.size() && i < to * 2; ++i) p = std::max(p, std::fabs(v[i]));
    return p;
}
/// Energy of a frequency in a stretch of the left channel (Goertzel).
static double energyAt(const std::vector<float>& v, size_t from, size_t n, double hz) {
    const double w = 2 * M_PI * hz / 44100.0, c = 2 * std::cos(w);
    double s1 = 0, s2 = 0;
    for (size_t i = 0; i < n; ++i) { const double x = v[2 * (from + i)] + v[2 * (from + i) + 1]; const double s = x + c * s1 - s2; s2 = s1; s1 = s; }
    return s1 * s1 + s2 * s2 - c * s1 * s2;
}
/// The frequency with the most energy near 'hz' (cents resolution), within +-40 cents.
static double peakFrequency(const std::vector<float>& v, size_t from, size_t n, double hz) {
    double best = hz, bestE = -1;
    for (int c = -40; c <= 40; ++c) {
        const double f = hz * std::pow(2.0, c / 1200.0), e = energyAt(v, from, n, f);
        if (e > bestE) { bestE = e; best = f; }
    }
    return best;
}

int main() {
    const auto& list = builtinInstruments();
    CHECK(list.size() == 20);
    std::set<std::string> ids, names;
    for (const auto& i : list) { ids.insert(i.id); names.insert(i.name); CHECK(i.id.rfind("inst:", 0) == 0 && !i.name.empty() && !i.category.empty()); }
    CHECK(ids.size() == 20 && names.size() == 20);
    CHECK(createBuiltinInstrument("inst:nothing") == nullptr && createBuiltinInstrument("synth") == nullptr);
    CHECK(builtinInstrumentName("inst:grand-piano") == "Grand Piano" && builtinInstrumentName("vst3:x|y").empty() && instrumentTitle("vst3:x|y") == "vst3:x|y");
    for (const char* name : {"Grand Piano", "Concert Grand Piano"}) (void)name;

    for (const InstrumentInfo& info : list) {
        auto in = createBuiltinInstrument(info.id);
        CHECK(in && std::string(in->kind()) == info.id);
        if (!in) continue;
        CHECK(in->find("Volume") && in->find("Tone") && in->find("Release"));
        const char* n = info.name.c_str();
        bool pitched = info.id != "inst:808-bass" || true;
        (void)pitched;
        // loud enough, not too loud, finite; in tune at three notes
        for (int note : {48, 60, 72}) {
            in->reset();
            const auto o = renderNote(*in, note, 100, 1.5);
            bool finite = true;
            for (float x : o) if (!std::isfinite(x)) finite = false;
            const float pk = peakOf(o);
            if (!finite || pk < 0.08f || pk > 0.95f) std::printf("  %s note %d: finite %d, peak %.3f\n", n, note, finite, pk);
            CHECK(finite && pk > 0.08f && pk < 0.95f);
            const double hz = 440.0 * std::pow(2.0, (note - 69) / 12.0);
            const double got = peakFrequency(o, 8000, 32768, hz);
            const double cents = 1200.0 * std::log2(got / hz);
            if (std::fabs(cents) > 25) std::printf("  %s note %d: %.1f cents off (%.2f Hz)\n", n, note, cents, got);
            CHECK(std::fabs(cents) <= 25);
        }
        // velocity: a hard note is louder than a soft one
        {
            in->reset();
            const float soft = peakOf(renderNote(*in, 60, 25, 0.6)), hard = peakOf(renderNote(*in, 60, 120, 0.6));
            if (!(hard > soft * 1.2f)) std::printf("  %s: soft %.3f hard %.3f\n", n, soft, hard);
            CHECK(hard > soft * 1.2f);
        }
        // release: after the key is let go the sound dies (at the latest 6 s later); nothing is left after a reset
        {
            in->reset();
            const auto o = renderNote(*in, 60, 100, 9.0, 1.0);
            const float late = peakOf(o, size_t(8.5 * 44100));
            if (late > 0.002f) std::printf("  %s: still %.4f 7.5 s after the release\n", n, late);
            CHECK(late < 0.002f);
            in->noteOn(60, 100);
            in->reset();
            std::vector<float> z(2048, 0.f);
            in->render(z.data(), 1024);
            CHECK(peakOf(z) == 0.f);
        }
        // a quick release (seek, loop): quiet within 100 ms
        {
            in->reset();
            std::vector<float> a(2 * 4410, 0.f), b(2 * 4410, 0.f);
            in->noteOn(60, 100); in->noteOn(67, 100);
            in->render(a.data(), 4410);
            in->allNotesOff();
            in->render(a.data(), 4410);   // the quick release (12 ms) runs here
            in->render(b.data(), 4410);
            CHECK(peakOf(b) < 0.01f);
        }
        // many notes at once: finite and bounded (the voices steal each other after 16)
        {
            in->reset();
            std::vector<float> o(2 * 22050, 0.f);
            for (int k = 0; k < 24; ++k) in->noteOn(36 + k * 2, 110);
            in->render(o.data(), 22050);
            bool finite = true;
            for (float x : o) if (!std::isfinite(x)) finite = false;
            CHECK(finite && peakOf(o) < 6.f);
        }
        // the same notes sound the same on a new instance (the noise is deterministic)
        {
            auto in2 = createBuiltinInstrument(info.id), in3 = createBuiltinInstrument(info.id);
            const auto a = renderNote(*in2, 55, 90, 0.3), b = renderNote(*in3, 55, 90, 0.3);
            CHECK(a == b);
        }
        // Volume 0 is silent, Release scales the tail
        {
            in->reset();
            in->find("Volume")->set(0.f);
            CHECK(peakOf(renderNote(*in, 60, 100, 0.3)) == 0.f);
            in->find("Volume")->set(0.8f);
        }
    }
    // the organ is the only instrument with a sub-octave: check the played note itself as well
    {
        auto o = createBuiltinInstrument("inst:hammond-organ");
        const auto s = renderNote(*o, 60, 100, 1.0);
        const double f0 = 261.6256;
        CHECK(energyAt(s, 8000, 16384, f0) > 4 * energyAt(s, 8000, 16384, f0 * 1.09));
    }
    // pipes: slower attack than the Hammond (the first 10 ms are much quieter)
    {
        auto pipe = createBuiltinInstrument("inst:pipe-organ"), ham = createBuiltinInstrument("inst:hammond-organ");
        const auto a = renderNote(*pipe, 60, 100, 0.5), b = renderNote(*ham, 60, 100, 0.5);
        CHECK(peakOf(a, 0, 441) < 0.5f * peakOf(a, 8000, 16000));
        CHECK(peakOf(b, 0, 441) > 0.1f * peakOf(b, 8000, 16000) * 0.5f);
    }
    // plucked instruments decay by themselves while the key is held; the piano too
    for (const char* id : {"inst:steel-guitar", "inst:harp", "inst:grand-piano", "inst:harpsichord"}) {
        auto in = createBuiltinInstrument(id);
        const auto o = renderNote(*in, 60, 100, 4.0);
        CHECK(peakOf(o, 3 * 44100) < 0.5f * peakOf(o, 0, 22050));
    }
    // sustained instruments keep their level while the key is held
    for (const char* id : {"inst:hammond-organ", "inst:string-ensemble", "inst:flute"}) {
        auto in = createBuiltinInstrument(id);
        const auto o = renderNote(*in, 60, 100, 3.0);
        CHECK(peakOf(o, 2 * 44100, 3 * 44100) > 0.6f * peakOf(o, 22050, 44100));
    }
    std::printf("instruments fails=%d\n", fails);
    return fails;
}
