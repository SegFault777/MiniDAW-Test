// How long does the Vulkan user interface take to build one frame (everything up to the vertices: layout, drawing, text), for a project of 15 tracks?
//   g++ -std=c++20 -O2 bench_ui.cpp ../src/vulkan/[A-UW-Z]*.cpp ../src/vulkan/Vk[!MR]*.cpp ../src/ui/FontData.cpp ../src/core/*.cpp ../src/dsp/*.cpp -lpthread -ldl -o /tmp/bench_ui
// (the sources of vulkan_tests.cpp without VkMain / VkMainLinux / VkRenderer)
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
#include "../src/core/AudioIO.h"
#include "../src/core/Session.h"
#include "../src/vulkan/Gui.h"
#include "../src/vulkan/Studio.h"
#include "../src/vulkan/Text.h"

using namespace core;
using Clock = std::chrono::steady_clock;

static std::string wav(float freq, int frames) {
    std::vector<float> pcm(size_t(frames) * 2);
    for (int i = 0; i < frames; ++i) pcm[size_t(2 * i)] = pcm[size_t(2 * i + 1)] = 0.4f * std::sin(6.2831853f * freq * float(i) / float(kSampleRate)) * (0.5f + 0.5f * std::sin(0.0002f * float(i)));
    const std::string p = "/tmp/benchui.wav";
    std::string err;
    writeWavFile(p, pcm, &err);
    return p;
}

int main(int argc, char** argv) {
    const bool playing = argc > 1 && std::string(argv[1]) == "play";
    Session s;
    for (int i = s.trackCount() - 1; i >= 0; --i) s.removeTrack(i);
    s.setBpm(124);
    const std::string w = wav(220.f, kSampleRate * 20);
    for (int i = 0; i < 8; ++i) s.importAudio(w, -1, double(i) * 2);
    for (int k = 0; k < 6; ++k) {
        const int t = s.addTrack(TrackType::Instrument, "Synth " + std::to_string(k));
        for (int r = 0; r < 4; ++r) {
            const int ri = s.addMidiRegion(t, double(r) * 4, 4);
            std::vector<Note> notes;
            for (int n = 0; n < 60; ++n) notes.push_back({48 + (n * 7 + k * 3) % 36, double(n) * 0.065, 0.5, 90});
            s.setRegionNotes(t, ri, notes);
        }
    }
    const int d = s.addTrack(TrackType::Drummer, "Drums");
    (void) s.addMidiRegion(d, 0, 16);
    s.setLoop(true, 0, 16);
    if (playing) { s.seekBeats(0); s.play(); }
    vkui::Host host;
    vkui::Studio st(s, host);
    auto fonts = std::make_shared<vkui::Fonts>(vkui::makeBuiltinFontSource());
    vkui::Gui gui;
    vkui::DrawList dl;
    double t = 1.0;
    size_t verts = 0;
    auto frame = [&] { dl.begin(1440, 900, 1.f, fonts.get()); gui.beginFrame(dl, t); st.frame(gui, t); gui.endFrame(); t += 1.0 / 60; verts = dl.vertices().size(); };
    for (int i = 0; i < 30; ++i) frame();   // warm up: the glyph atlas fills
    std::vector<double> ms;
    for (int i = 0; i < 400; ++i) {
        const auto a = Clock::now();
        frame();
        ms.push_back(std::chrono::duration<double, std::milli>(Clock::now() - a).count());
    }
    std::sort(ms.begin(), ms.end());
    double sum = 0; for (double v : ms) sum += v;
    std::printf("%s: %d tracks, %zu vertices per frame; frame build: mean %.3f ms, median %.3f ms, p99 %.3f ms, worst %.3f ms (a 60 fps frame is 16.7 ms)\n",
                playing ? "playing" : "idle", s.trackCount(), verts, sum / double(ms.size()), ms[ms.size() / 2], ms[size_t(double(ms.size()) * 0.99)], ms.back());
    return 0;
}
