// The C bridge of the Apple app (src/apple/MiniDAWBridge.*), tested on any platform: everything the SwiftUI / Metal front end calls.
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
#include "../src/apple/include/MiniDAWBridge.h"
#include "../src/core/AudioIO.h"
#include "../src/core/Base.h"

static int g_fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++g_fails; } } while (0)

int main() {
    std::string wav = "/tmp/bridge_test.wav";
    {
        std::vector<float> pcm(size_t(kSampleRate) * 4);   // two seconds, stereo: a quiet first half and a loud second half
        for (int i = 0; i < kSampleRate * 2; ++i) pcm[size_t(2 * i)] = pcm[size_t(2 * i + 1)] = (i < kSampleRate ? 0.1f : 0.8f) * std::sin(0.05f * float(i));
        std::string err;
        CHECK(core::writeWavFile(wav, pcm, &err));
    }
    CHECK(std::string(md_version()).size() > 0);
    MDSession* s = md_create();
    CHECK(s != nullptr);
    const int base = md_track_count(s);
    const int a = md_add_track(s, MD_TRACK_AUDIO, "Vocals");
    const int k = md_add_track(s, MD_TRACK_INSTRUMENT, "Keys");
    CHECK(a == base && k == base + 1 && md_track_count(s) == base + 2);
    char name[64];
    CHECK(md_track_name(s, a, name, sizeof name) == 6 && std::string(name) == "Vocals");
    CHECK(md_track_name(s, a, name, 3) == 6 && std::string(name) == "Vo");               // a small buffer is cut, the full length is returned
    CHECK(md_track_type(s, a) == MD_TRACK_AUDIO && md_track_type(s, k) == MD_TRACK_INSTRUMENT && md_track_type(s, 99) == -1);

    // mixer
    md_set_track_volume(s, a, 0.5f); md_set_track_pan(s, a, -0.25f); md_set_track_muted(s, a, 1); md_set_track_solo(s, k, 1);
    CHECK(md_track_volume(s, a) == 0.5f && md_track_pan(s, a) == -0.25f && md_track_muted(s, a) == 1 && md_track_solo(s, k) == 1 && md_track_solo(s, a) == 0);
    md_set_track_volume(s, a, 9.f); md_set_track_pan(s, a, 7.f);
    CHECK(md_track_volume(s, a) <= 1.5f && md_track_pan(s, a) <= 1.f);                    // out of range values are clamped
    md_set_track_muted(s, a, 0); md_set_track_solo(s, k, 0);
    md_set_track_volume(s, 99, 1.f); md_set_track_pan(s, -3, 1.f);                         // bad indexes are ignored, not a crash
    float l = -1, r = -1;
    md_track_meter(s, a, &l, &r);
    CHECK(l >= 0 && r >= 0);

    // import and waveform
    CHECK(md_import_audio(s, wav.c_str(), a, 4.0) == 1);
    CHECK(md_import_audio(s, "/tmp/does-not-exist.wav", a, 0.0) == 0);
    CHECK(md_region_count(s, a) == 1 && md_region_count(s, 99) == 0);
    MDRegionInfo ri{};
    CHECK(md_region_info(s, a, 0, &ri) == 1 && ri.isMidi == 0 && std::fabs(ri.startBeat - 4.0) < 1e-9 && ri.lengthBeats > 3.5 && ri.lengthBeats < 4.5);   // 2 s at 120 bpm
    CHECK(md_region_info(s, a, 5, &ri) == 0 && md_region_info(s, a, 0, nullptr) == 0);
    float pk[8] = {};
    CHECK(md_region_peaks(s, a, 0, 8, pk) == 8);
    CHECK(pk[0] < 0.2f && pk[7] > 0.6f && pk[0] >= 0.f && pk[7] <= 1.f);                    // quiet left, loud right
    CHECK(md_region_peaks(s, k, 0, 8, pk) == 0);

    // transport and tempo
    md_set_bpm(s, 90);
    CHECK(std::fabs(md_bpm(s) - 90) < 1e-9);
    md_set_bpm(s, 9999);
    CHECK(md_bpm(s) <= 400);
    md_set_bpm(s, 120);
    md_seek_beats(s, 6.0);
    CHECK(std::fabs(md_position_beats(s) - 6.0) < 1e-6);
    md_seek_beats(s, -5.0);
    CHECK(md_position_beats(s) >= 0.0);
    CHECK(!md_is_playing(s));
    md_play(s);
    CHECK(md_is_playing(s));
    md_stop(s);
    CHECK(!md_is_playing(s));

    // sound output: a machine without sound hardware gets the silent device, and it can be started and stopped again
    CHECK(md_audio_start(s, 128) == 1);
    char st[128];
    CHECK(md_audio_status(s, st, sizeof st) > 0);
    md_audio_stop(s);
    CHECK(md_audio_start(s, 100000) == 1);                                                  // an absurd buffer size is clamped
    md_audio_stop(s);

    // project file, undo
    char err[200] = {};
    CHECK(md_save(s, "/tmp/bridge_test.mdaw", err, sizeof err) == 1);
    MDSession* t = md_create();
    CHECK(md_load(t, "/tmp/bridge_test.mdaw", err, sizeof err) == 1);
    CHECK(md_track_count(t) == md_track_count(s) && md_region_count(t, a) == 1);
    CHECK(md_load(t, "/tmp/no/such/file.mdaw", err, sizeof err) == 0 && err[0] != '\0');
    CHECK(md_undo(s) == 1);
    CHECK(md_redo(s) == 1);
    md_destroy(t);
    md_destroy(s);
    md_destroy(nullptr);                                                                    // harmless
    CHECK(md_track_count(nullptr) == 0 && md_is_playing(nullptr) == 0);
    std::printf("bridge fails=%d\n", g_fails);
    return g_fails ? 1 : 0;
}
