// Tests of the Qt-free platform layer (the silent backend, decoding, MIDI stubs) wired to the core Session the
// same way the Qt Engine does it, and of the translation tables.
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include "../src/core/Files.h"
#include "../src/core/FileTypes.h"
#include "aiff_util.h"
#include "../src/core/I18n.h"
#include "../src/core/Session.h"
#include "../src/platform/Audio.h"
#include "../src/platform/AudioBackends.h"
#include "../src/platform/Decode.h"
#include "../src/platform/Midi.h"
#include "../src/platform/Mp3Encode.h"
#include "../src/platform/PluginHost.h"
int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)
using namespace core;

static void sleepMs(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

static void testDevices() {
    const auto outs = platform::audioOutputs(), ins = platform::audioInputs();
    if (!platform::backend::hasSystemAudio()) {   // a machine without a sound system (a build server): only the silent devices
        CHECK(outs.size() == 1 && outs[0].id == "null" && outs[0].isDefault);
        CHECK(ins.size() == 1 && ins[0].id == "null");
        CHECK(platform::midiInputs().empty() && platform::openMidiInput(0, [](int, int, int) {}) == nullptr);
    } else {                                      // a machine with sound (Windows, macOS, Linux with ALSA): the system's devices, one of them the default
        int defaults = 0;
        for (const auto& d : outs) defaults += d.isDefault ? 1 : 0;
        CHECK(!outs.empty() && defaults == 1);
    }
}

struct Counter {
    std::atomic<long> frames{0};
    std::atomic<int> calls{0};
};

static void testOutputStream() {
    // a raw stream pulls audio at about the real-time rate
    Counter c;
    std::string err;
    auto out = platform::openOutput("null", 1024, [&](std::int16_t* o, int n) { for (int i = 0; i < n * 2; ++i) o[i] = 0; c.frames += n; ++c.calls; }, &err);
    CHECK(out != nullptr && !out->failed() && out->status().find("44100 Hz") != std::string::npos);
    sleepMs(400);
    out.reset();                                              // stops and joins
    CHECK(c.frames > 44100 * 0.3 && c.frames < 44100 * 0.6);  // ~0.4 s of audio
    const long after = c.frames;
    sleepMs(60); CHECK(c.frames == after);                    // really stopped

    // the Session drives it exactly like the Qt Engine does
    Session s;
    int t = s.addTrack(TrackType::Instrument, "Keys");
    int r = s.addMidiRegion(t, 0, 4);
    s.setRegionNotes(t, r, {{60, 0, 2, 100}});
    std::atomic<float> peak{0};
    out = platform::openOutput("null", 512, [&](std::int16_t* o, int n) {
        s.fillInt16(o, n);
        float p = peak; for (int i = 0; i < n * 2; ++i) p = std::max(p, std::fabs(o[i] / 32768.f)); peak = p;
    }, &err);
    CHECK(out != nullptr);
    s.play();
    sleepMs(500);
    CHECK(s.isPlaying() && s.positionBeats() > 0.5 && s.positionBeats() < 1.6);   // 120 bpm: 0.5 s = 1 beat
    CHECK(peak > 0.01f);                                                          // the synth was heard
    s.stop();
    out.reset();
}

static void testRecording() {
    Session s;
    std::unique_ptr<platform::AudioStream> in;
    Session::Hooks h;
    h.startInput = [&] { std::string e; in = platform::openInput("null", [&](const float* st, int n) { s.pushRecorded(std::vector<float>(st, st + size_t(n) * 2)); }, &e); };
    h.stopInput = [&] { in.reset(); };
    s.setHooks(h);
    while (s.trackCount() > 0) s.removeTrack(0);
    int t = s.addTrack(TrackType::Audio, "Mic");
    s.setArmed(t, true);
    auto out = platform::openOutput("null", 512, [&](std::int16_t* o, int n) { s.fillInt16(o, n); }, nullptr);
    CHECK(s.startRecording());
    CHECK(in != nullptr);
    sleepMs(600);
    s.stopRecording();
    CHECK(in == nullptr);
    const auto tr = s.snapshot();
    CHECK(tr[0].regions.size() == 1 && tr[0].regions[0].frames > 44100 * 0.35 && tr[0].regions[0].frames < 44100 * 0.8);
    out.reset();
}

static std::string wavFile(const char* name, int frames) {
    std::vector<float> pcm(size_t(frames) * 2);
    for (int i = 0; i < frames; ++i) pcm[2*i] = pcm[2*i+1] = 0.3f * std::sin(float(i) * 0.1f);
    const std::string p = std::string("/tmp/minidaw_platform_") + name;
    std::string e; CHECK(writeWavFile(p, pcm, &e));
    return p;
}

static void testDecode() {
    std::vector<float> pcm; std::string err;
    CHECK(platform::decodeFile(wavFile("a.wav", 5000), pcm, &err) && pcm.size() == 10000);
    const std::string odd = wavFile("b.dat", 3000);                     // a WAV with another extension is still read
    CHECK(platform::decodeFile(odd, pcm, &err) && pcm.size() == 6000);
    CHECK(!platform::decodeFile("/tmp/minidaw_platform_missing.wav", pcm, &err) && !err.empty());
    // the MP3 encoder is the operating system\'s: on this platform it says so clearly instead of failing silently
    {
        std::vector<float> st(2000, 0.f);
        std::string merr;
        const bool ok = platform::encodeMp3(st, 44100, 192, "/tmp/minidaw_platform_enc.mp3", &merr);
        CHECK(ok == platform::mp3EncoderAvailable());
        CHECK(ok || !merr.empty());
        CHECK(!platform::encodeMp3(st, 22050, 192, "/tmp/minidaw_platform_enc2.mp3", &merr));   // MP3 export is 44.1 / 48 kHz only
    }
    // AIFF is read by the core on every platform, by extension; the list of decodable extensions includes it
    {
        const std::string aif = writeTestAiff("/tmp/minidaw_platform_test.aiff", false, false, 44100, 700);
        CHECK(platform::decodeFile(aif, pcm, &err) && pcm.size() == 1400 && std::fabs(pcm[100] - 0.25f) < 1e-4f);
        bool listed = false;
        for (const auto& e : platform::decodableExtensions()) if (e == ".aiff") listed = true;
        CHECK(listed);
    }
    writeFile("/tmp/minidaw_platform_c.mp3", "not really an mp3");
    CHECK(!platform::decodeFile("/tmp/minidaw_platform_c.mp3", pcm, &err));
    const auto ext = platform::decodableExtensions(); CHECK(!ext.empty() && ext[0] == ".wav");
    // importing through a Session without a decode hook uses the same WAV reader
    Session s; while (s.trackCount() > 0) s.removeTrack(0);
    s.importAudio(wavFile("d.wav", 44100), -1, 0);
    CHECK(s.trackCount() == 1 && s.snapshot()[0].regions[0].frames == 44100);
}

// The ALSA backend (Linux) against ALSA's own "null" device, which needs no sound card: the stream opens, asks for audio from its own
// thread in whole periods of the size that was asked for, reports a status, and stops cleanly. A bad device name is an error, not a crash.
static void testAlsaBackend() {
#if defined(__linux__)
    std::string err;
    std::atomic<long long> frames{0};
    std::atomic<int> calls{0}, biggest{0};
    auto stream = platform::backend::openOutput("null", 256, [&](std::int16_t* out, int n) {
        for (int i = 0; i < n * 2; ++i) out[i] = 0;
        frames += n; ++calls; int b = biggest.load(); while (n > b && !biggest.compare_exchange_weak(b, n)) {}
    }, &err);
    if (!stream) { std::printf("alsa: skipped (%s)\n", err.c_str()); return; }   // no libasound on this machine
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    CHECK(calls > 2 && frames > 256);
    CHECK(biggest.load() >= 64 && biggest.load() <= 256);               // a period is half of the 256 frames that were asked for
    CHECK(!stream->failed() && stream->status().find("44100 Hz") != std::string::npos);
    stream.reset();                                                        // the thread has stopped: no more calls
    const int after = calls.load();
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    CHECK(calls.load() == after);
    {   // the smallest buffer: 64 frames are two periods of 32
        std::atomic<int> big{0};
        auto small = platform::backend::openOutput("null", 64, [&](std::int16_t* o, int n) { for (int i = 0; i < n * 2; ++i) o[i] = 0; int b = big.load(); while (n > b && !big.compare_exchange_weak(b, n)) {} }, &err);
        if (small) { std::this_thread::sleep_for(std::chrono::milliseconds(60)); CHECK(big.load() > 0 && big.load() <= 32); }
    }
    std::string err2;
    CHECK(platform::backend::openOutput("no-such-device-xyz", 256, [](std::int16_t*, int) {}, &err2) == nullptr && !err2.empty());
    auto in = platform::backend::openInput("null", [&](const float*, int) {}, &err);
    if (in) { std::this_thread::sleep_for(std::chrono::milliseconds(60)); CHECK(!in->failed()); }
    std::printf("alsa null device: %d periods of up to %d frames in 150 ms\n", after, biggest.load());
#endif
}

static void testI18n() {
    TranslationTable t;
    CHECK(t.parse("\xEF\xBB\xBF#name\tFran\xC3\xA7" "ais\r\n# comment\r\nHello\tBonjour\r\nTwo\\nLines\tDeux\\nlignes\r\nTab\\tx\tT\\\\y\r\n\r\nbad line without tab\r\n\tno key\r\nEmpty\t\r\n"));
    CHECK(t.languageName() == "Fran\xC3\xA7" "ais" && t.size() == 3);
    CHECK(*t.find("Hello") == "Bonjour" && *t.find("Two\nLines") == "Deux\nlignes" && *t.find("Tab\tx") == "T\\y");
    CHECK(t.find("Nothing") == nullptr && t.translate("Nothing") == "Nothing" && t.find("Empty") == nullptr);
    CHECK(!t.parse("# only comments\n"));

    // the real translation files
    const std::string dir = "../translations";
    const auto langs = findLanguages(dir);
    CHECK(langs.size() == 4);
    bool hasKo = false;
    for (const auto& l : langs) {
        TranslationTable tt;
        CHECK(tt.load(l.path) && tt.size() > 150);
        if (l.code == "ko") { hasKo = true; CHECK(l.name == "\xED\x95\x9C\xEA\xB5\xAD\xEC\x96\xB4"); CHECK(tt.find("Bounce in Place") != nullptr); }
        CHECK(tt.find("Chord Trigger…") != nullptr);                           // the newest strings are in every language
        CHECK(tt.find("Legato") != nullptr && tt.find("Join Regions") != nullptr && tt.find("The pattern is empty.") != nullptr);   // v0.8 strings
        { const std::string* v = tt.find("Detected tempo: %1 BPM"); CHECK(v && v->find("%1") != std::string::npos); }
        for (const char* key : {"%1 copy", "Marker %1"}) { const std::string* v = tt.find(key); CHECK(v && v->find("%1") != std::string::npos); }   // placeholders survive
    }
    CHECK(hasKo);
    CHECK(pickLanguage(langs, "ko_KR") == "ko" && pickLanguage(langs, "zh_TW") == "zh_CN" && pickLanguage(langs, "ja") == "ja"
          && pickLanguage(langs, "es_MX") == "es" && pickLanguage(langs, "de_DE") == "" && pickLanguage(langs, "zh_CN") == "zh_CN");
    CHECK(findLanguages("/nonexistent_dir_xyz").empty());

    // the Session translates its messages with a table when there is no hook
    auto table = std::make_shared<TranslationTable>();
    table->parse("This track has no regions to bounce.\tKeine Regionen zum Bouncen.\n%1 copy\t%1 Kopie\n");
    Session s; s.setTranslations(table);
    std::string heard;
    Session::Hooks h; h.message = [&](const std::string& m) { heard = m; }; s.setHooks(h);
    while (s.trackCount() > 0) s.removeTrack(0);
    int pt = s.addTrack(TrackType::Instrument, "Piano");
    CHECK(s.bounceTrackInPlace(pt) == -1 && heard == "Keine Regionen zum Bouncen.");
    s.duplicateTrack(pt); CHECK(s.snapshot()[1].name == "Piano Kopie");
}

int main() {
    testDevices(); testOutputStream(); testRecording(); testDecode(); testAlsaBackend(); testI18n();
    {   // MiniDAW plug-ins without Qt: scan a folder, create effects, process audio
        // the folder with the two example plug-ins: tests/run.sh builds them into /tmp/mdplugins, CMake into <build>/mdplugins (MINIDAW_TEST_PLUGINS)
        const char* fromEnv = std::getenv("MINIDAW_TEST_PLUGINS");
        const std::string pluginDir = fromEnv && *fromEnv ? fromEnv : "/tmp/mdplugins";
        platform::scanNativePlugins({pluginDir, "/tmp/does-not-exist"});
        platform::scanNativePlugins({pluginDir});   // a second scan must not list anything twice
        const auto list = platform::nativePlugins();
        CHECK(list.size() == 2);
        bool trem = false;
        for (const auto& i : list) trem |= i.id == "native:minidaw.example.tremolo" && i.name == "Tremolo";
        CHECK(trem);
        auto fx = platform::createNativePlugin("native:minidaw.example.tremolo");
        CHECK(fx != nullptr && std::string(fx->displayName()) == "Tremolo");
        CHECK(platform::createNativePlugin("native:nothing") == nullptr);
        if (fx) { std::vector<float> io(2 * 512, 0.5f); fx->process(io.data(), 512); CHECK(std::isfinite(io[100])); }
    }
    std::printf("platform fails=%d\n", fails);
    return fails;
}
