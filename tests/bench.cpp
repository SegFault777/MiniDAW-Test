// Benchmarks for the audio engine: how much of the real-time budget does a busy project use? Not part of run.sh:
//   g++ -std=c++20 -O2 bench.cpp ../src/core/*.cpp ../src/dsp/*.cpp -lpthread -ldl -o /tmp/minidaw_bench && /tmp/minidaw_bench
#include <algorithm>
#include <atomic>
#include <thread>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>
#include "../src/core/AudioIO.h"
#include "../src/core/Session.h"

using namespace core;
using Clock = std::chrono::steady_clock;

static std::string wav(const std::string& name, float freq, int frames) {
    std::vector<float> pcm(size_t(frames) * 2);
    for (int i = 0; i < frames; ++i) pcm[size_t(2 * i)] = pcm[size_t(2 * i + 1)] = 0.4f * std::sin(6.2831853f * freq * float(i) / float(kSampleRate)) + 0.1f * std::sin(6.2831853f * freq * 2.01f * float(i) / float(kSampleRate));
    const std::string p = "/tmp/bench_" + name + ".wav";
    std::string err;
    writeWavFile(p, pcm, &err);
    return p;
}

/// 'tail': eight short clips with echo + reverb + chorus. The audio ends after half a second and the effects ring on: their feedback decays into
/// denormal numbers, which is where a CPU without flush-to-zero gets slow. Prints the time per block of the seconds 3 to 20 (the decay).
static int tailBench() {
    Session s;
    for (int i = s.trackCount() - 1; i >= 0; --i) s.removeTrack(i);
    const std::string w = wav("tail", 330.f, kSampleRate / 2);
    for (int i = 0; i < 8; ++i) s.importAudio(w, -1, 0);
    for (int i = 0; i < s.trackCount(); ++i) { s.addInsert(i, "echo"); s.addInsert(i, "reverb"); s.addInsert(i, "chorus"); s.setSendA(i, 0.6f); s.setSendB(i, 0.6f); }
    s.seekBeats(0);
    s.play();
    const int block = 256;
    std::vector<std::int16_t> out(size_t(block) * 2);
    const int skip = 3 * kSampleRate / block, blocks = 17 * kSampleRate / block;
    for (int i = 0; i < skip; ++i) s.fillInt16(out.data(), block);
    double total = 0, worst = 0;
    for (int i = 0; i < blocks; ++i) {
        const auto a = Clock::now();
        s.fillInt16(out.data(), block);
        const double ms = std::chrono::duration<double, std::milli>(Clock::now() - a).count();
        total += ms; worst = std::max(worst, ms);
    }
    std::printf("tail: mean %.3f ms per block of %d frames, worst %.3f ms (budget %.2f ms)\n", total / blocks, block, worst, 1000.0 * block / kSampleRate);
    return 0;
}

/// 'project': a big MIDI project (20 tracks x 20 regions x 500 notes = 200 000 notes): save, load, snapshot and undo times and the file size.
static int projectBench() {
    Session s;
    for (int i = s.trackCount() - 1; i >= 0; --i) s.removeTrack(i);
    for (int t = 0; t < 20; ++t) {
        const int ti = s.addTrack(TrackType::Instrument, "Track " + std::to_string(t));
        for (int r = 0; r < 20; ++r) {
            const int ri = s.addMidiRegion(ti, double(r) * 8, 8);
            std::vector<Note> notes;
            for (int n = 0; n < 500; ++n) notes.push_back({36 + (n * 7 + t) % 48, double(n) * 0.0155, 0.25, 40 + (n % 80)});
            s.setRegionNotes(ti, ri, notes);
        }
    }
    auto ms = [](Clock::time_point a) { return std::chrono::duration<double, std::milli>(Clock::now() - a).count(); };
    std::string err;
    auto t0 = Clock::now();
    const bool saved = s.saveProject("/tmp/bench_big.mdaw", &err);
    const double tSave = ms(t0);
    FILE* f = std::fopen("/tmp/bench_big.mdaw", "rb");
    long size = 0; if (f) { std::fseek(f, 0, SEEK_END); size = std::ftell(f); std::fclose(f); }
    Session l;
    t0 = Clock::now();
    const bool loaded = l.loadProject("/tmp/bench_big.mdaw", &err);
    const double tLoad = ms(t0);
    t0 = Clock::now();
    auto snap = s.snapshot();
    const double tSnap = ms(t0);
    t0 = Clock::now();
    s.setBpm(121);
    s.setRegionNotes(0, 0, snap[0].regions[0].notes);   // one edit: an undo step copies everything
    const double tEdit = ms(t0);
    t0 = Clock::now();
    s.undo();
    const double tUndo = ms(t0);
    std::printf("project of %d tracks, 200000 notes: file %.1f MB; save %.0f ms (%s), load %.0f ms (%s), snapshot() %.1f ms, one edit with its undo step %.1f ms, undo %.1f ms\n", s.trackCount(),
                double(size) / 1e6, tSave, saved ? "ok" : "FAILED", tLoad, loaded ? "ok" : "FAILED", tSnap, tEdit, tUndo);
    return 0;
}

/// 'mix': 32 audio tracks with fades, no effects, volume + pan + send automation on every track: the cost of the mixing loops themselves
/// (region copy with fades, fader, pan law, sends). Prints the speed and a checksum of the output.
static int mixBench(int block) {
    Session s;
    for (int i = s.trackCount() - 1; i >= 0; --i) s.removeTrack(i);
    s.setBpm(120);
    const std::string w = wav("mix", 330.f, kSampleRate * 10);
    for (int i = 0; i < 32; ++i) s.importAudio(w, -1, 0);
    for (int i = 0; i < s.trackCount(); ++i) {
        if (s.snapshot()[size_t(i)].type != TrackType::Audio) continue;
        s.setRegionAudio(i, 0, 0.f, 4410, 8820, false);
        s.setSendA(i, 0.2f); s.setSendB(i, 0.1f);
        s.setAuto(i, AutoParam::Volume, {{0, 0.6f}, {5, 1.0f}, {10, 0.5f}});
        s.setAuto(i, AutoParam::Pan, {{0, -1.f}, {10, 1.f}});
        s.setAuto(i, AutoParam::SendA, {{0, 0.f}, {10, 0.4f}});
    }
    s.setLoop(true, 0, 16);
    s.seekBeats(0);
    s.play();
    const int blocks = int(7.0 * kSampleRate / block);
    std::vector<std::int16_t> out(size_t(block) * 2);
    for (int i = 0; i < 50; ++i) s.fillInt16(out.data(), block);
    s.seekBeats(0);
    std::uint64_t hash = 1469598103934665603ull;
    const auto t0 = Clock::now();
    for (int i = 0; i < blocks; ++i) {
        s.fillInt16(out.data(), block);
        for (std::int16_t v : out) hash = (hash ^ std::uint16_t(v)) * 1099511628211ull;
    }
    const double total = std::chrono::duration<double>(Clock::now() - t0).count();
    std::printf("mix: %.2f s for %.1f s of audio = %.1f x real time, %.3f ms per block of %d frames, output checksum %016llx\n", total, double(blocks) * block / kSampleRate,
                double(blocks) * block / kSampleRate / total, total * 1000 / blocks, block, (unsigned long long)hash);
    return 0;
}

int main(int argc, char** argv) {
    if (argc > 1 && std::string(argv[1]) == "mix") return mixBench(argc > 2 ? std::atoi(argv[2]) : 256);
    if (argc > 1 && std::string(argv[1]) == "project") return projectBench();
    if (argc > 1 && std::string(argv[1]) == "tail") return tailBench();
    // usage: bench [blockFrames] [contend]   - 'contend': another thread keeps taking snapshots, the way the user interface does while something is dragged
    const int blockArg = argc > 1 ? std::atoi(argv[1]) : 256;
    const bool contend = argc > 2 && std::string(argv[2]) == "contend";
    Session s;
    for (int i = s.trackCount() - 1; i >= 0; --i) s.removeTrack(i);
    s.setBpm(124);
    const std::string w = wav("a", 220.f, kSampleRate * 20);
    for (int i = 0; i < 8; ++i) {                                  // 8 audio tracks with three effects each
        s.importAudio(w, -1, 0);
    }
    int audioTracks = 0;
    for (int i = 0; i < s.trackCount(); ++i) {
        if (s.snapshot()[size_t(i)].type != TrackType::Audio) continue;
        ++audioTracks;
        s.addInsert(i, "eq"); s.addInsert(i, "comp"); s.addInsert(i, i % 2 ? "chorus" : "reverb");
        s.setSendA(i, 0.3f); s.setSendB(i, 0.2f);
    }
    for (int k = 0; k < 6; ++k) {                                  // 6 synth tracks with 200 notes each
        const int t = s.addTrack(TrackType::Instrument, "Synth " + std::to_string(k));
        const int r = s.addMidiRegion(t, 0, 16);
        std::vector<Note> notes;
        for (int n = 0; n < 200; ++n) notes.push_back({48 + (n * 7 + k * 3) % 36, double(n) * 0.075, 0.5, 90});
        s.setRegionNotes(t, r, notes);
        s.addInsert(t, "filter"); s.addInsert(t, "echo");
    }
    const int d = s.addTrack(TrackType::Drummer, "Drums");
    (void) s.addMidiRegion(d, 0, 16);
    s.addInsert(0, "limiter");
    s.setLoop(true, 0, 16);
    s.seekBeats(0);
    s.play();

    const int block = blockArg, blocks = int(23.0 * kSampleRate / block);   // 23 s of audio
    std::vector<std::int16_t> out(size_t(block) * 2);
    std::uint64_t hash = 1469598103934665603ull;   // FNV-1a of every sample: a change in the output shows up as a different number
    std::vector<double> ms;
    ms.reserve(blocks);
    for (int i = 0; i < 200; ++i) s.fillInt16(out.data(), block);  // warm up
    std::atomic<bool> stop{false};
    std::vector<double> snapMs;
    std::thread contender;
    if (contend) contender = std::thread([&] {
        while (!stop) {
            const auto a = Clock::now();
            auto copy = s.snapshot();
            snapMs.push_back(std::chrono::duration<double, std::milli>(Clock::now() - a).count());
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    });
    const auto t0 = Clock::now();
    for (int i = 0; i < blocks; ++i) {
        const auto a = Clock::now();
        s.fillInt16(out.data(), block);
        for (std::int16_t v : out) hash = (hash ^ std::uint16_t(v)) * 1099511628211ull;
        ms.push_back(std::chrono::duration<double, std::milli>(Clock::now() - a).count());
    }
    const double total = std::chrono::duration<double>(Clock::now() - t0).count();
    stop = true;
    if (contender.joinable()) contender.join();
    std::sort(ms.begin(), ms.end());
    const double budget = 1000.0 * block / kSampleRate;
    std::printf("tracks %d (audio %d)  block %d frames = %.2f ms budget\n", s.trackCount(), audioTracks, block, budget);
    std::printf("render: %.2f s for %.1f s of audio = %.1f x real time; mean %.3f ms, median %.3f ms, p99 %.3f ms, worst %.3f ms (%.1f %% of the budget)\n",
                total, double(blocks) * block / kSampleRate, double(blocks) * block / kSampleRate / total, total * 1000 / blocks, ms[ms.size() / 2], ms[size_t(double(ms.size()) * 0.99)], ms.back(),
                100.0 * ms.back() / budget);
    if (contend && !snapMs.empty()) { std::sort(snapMs.begin(), snapMs.end()); std::printf("snapshot() while playing: %zu calls, median %.3f ms, worst %.3f ms\n", snapMs.size(), snapMs[snapMs.size() / 2], snapMs.back()); }
    std::printf("blocks over the budget: %d of %d\n", int(std::count_if(ms.begin(), ms.end(), [&](double v) { return v > budget; })), blocks);
    std::printf("output checksum %016llx\n", (unsigned long long) hash);
    return 0;
}
