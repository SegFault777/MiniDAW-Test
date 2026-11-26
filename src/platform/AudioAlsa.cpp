// MiniDAW - a lightweight Logic Pro-inspired digital audio workstation
// Copyright (C) 2026 MiniDAW contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// System sound backend for Linux: ALSA. PipeWire and PulseAudio both offer ALSA devices ("default", "pipewire", "pulse"), so this one
// backend reaches every desktop sound server as well as raw hardware. libasound is loaded at run time (dlopen): a machine without it
// simply has no system audio and the program uses the silent device, instead of failing to start.
//
// Latency: the buffer is two periods of 'bufferFrames / 2' frames; the audio thread asks for real-time priority (SCHED_FIFO, silently
// skipped when the system does not allow it) and blocks in snd_pcm_writei, so every period is rendered just before it is needed.
#include "AudioBackends.h"

#if defined(__linux__)
#include <dlfcn.h>
#include <pthread.h>
#include <sched.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <mutex>
#include <thread>

namespace platform::backend {
namespace {

// The few ALSA declarations that are used, written out here: libasound is loaded at run time, so building needs neither libasound nor its
// headers (libasound2-dev). The values are those of <alsa/asoundlib.h>, which does not change.
struct snd_pcm_t;
struct snd_pcm_hw_params_t;
struct snd_pcm_sw_params_t;
using snd_pcm_uframes_t = unsigned long;
using snd_pcm_sframes_t = long;
constexpr int SND_PCM_STREAM_PLAYBACK = 0, SND_PCM_STREAM_CAPTURE = 1, SND_PCM_NONBLOCK = 1, SND_PCM_ACCESS_RW_INTERLEAVED = 3, SND_PCM_FORMAT_S16_LE = 2;
using snd_lib_error_handler_t = void (*)(const char*, int, const char*, int, const char*, ...);

void quietError(const char*, int, const char*, int, const char*, ...) {}

// ---- the functions of libasound that are used, resolved once
struct Alsa {
    void* lib = nullptr;
    int (*pcm_open)(snd_pcm_t**, const char*, int, int) = nullptr;
    int (*pcm_close)(snd_pcm_t*) = nullptr;
    int (*hw_malloc)(snd_pcm_hw_params_t**) = nullptr;
    void (*hw_free)(snd_pcm_hw_params_t*) = nullptr;
    int (*hw_any)(snd_pcm_t*, snd_pcm_hw_params_t*) = nullptr;
    int (*hw_access)(snd_pcm_t*, snd_pcm_hw_params_t*, int) = nullptr;
    int (*hw_format)(snd_pcm_t*, snd_pcm_hw_params_t*, int) = nullptr;
    int (*hw_channels)(snd_pcm_t*, snd_pcm_hw_params_t*, unsigned) = nullptr;
    int (*hw_rate)(snd_pcm_t*, snd_pcm_hw_params_t*, unsigned*, int*) = nullptr;
    int (*hw_period)(snd_pcm_t*, snd_pcm_hw_params_t*, snd_pcm_uframes_t*, int*) = nullptr;
    int (*hw_periods)(snd_pcm_t*, snd_pcm_hw_params_t*, unsigned*, int*) = nullptr;
    int (*hw_buffer)(snd_pcm_t*, snd_pcm_hw_params_t*, snd_pcm_uframes_t*) = nullptr;
    int (*hw_apply)(snd_pcm_t*, snd_pcm_hw_params_t*) = nullptr;
    int (*hw_get_period)(const snd_pcm_hw_params_t*, snd_pcm_uframes_t*, int*) = nullptr;
    int (*hw_get_buffer)(const snd_pcm_hw_params_t*, snd_pcm_uframes_t*) = nullptr;
    int (*sw_malloc)(snd_pcm_sw_params_t**) = nullptr;
    void (*sw_free)(snd_pcm_sw_params_t*) = nullptr;
    int (*sw_current)(snd_pcm_t*, snd_pcm_sw_params_t*) = nullptr;
    int (*sw_start)(snd_pcm_t*, snd_pcm_sw_params_t*, snd_pcm_uframes_t) = nullptr;
    int (*sw_avail)(snd_pcm_t*, snd_pcm_sw_params_t*, snd_pcm_uframes_t) = nullptr;
    int (*sw_apply)(snd_pcm_t*, snd_pcm_sw_params_t*) = nullptr;
    snd_pcm_sframes_t (*writei)(snd_pcm_t*, const void*, snd_pcm_uframes_t) = nullptr;
    snd_pcm_sframes_t (*readi)(snd_pcm_t*, void*, snd_pcm_uframes_t) = nullptr;
    int (*recover)(snd_pcm_t*, int, int) = nullptr;
    int (*prepare)(snd_pcm_t*) = nullptr;
    int (*start)(snd_pcm_t*) = nullptr;
    int (*drop)(snd_pcm_t*) = nullptr;
    int (*wait)(snd_pcm_t*, int) = nullptr;
    int (*name_hint)(int, const char*, void***) = nullptr;
    char* (*name_get)(const void*, const char*) = nullptr;
    int (*name_free)(void**) = nullptr;
    const char* (*strerror_)(int) = nullptr;
    int (*set_error_handler)(snd_lib_error_handler_t) = nullptr;
    bool ok = false;

    Alsa() {
        for (const char* n : {"libasound.so.2", "libasound.so"}) { lib = dlopen(n, RTLD_NOW | RTLD_LOCAL); if (lib) break; }
        if (!lib) return;
        bool all = true;
        auto sym = [&](auto& fn, const char* name) { fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(dlsym(lib, name)); if (!fn) all = false; };
        sym(pcm_open, "snd_pcm_open"); sym(pcm_close, "snd_pcm_close");
        sym(hw_malloc, "snd_pcm_hw_params_malloc"); sym(hw_free, "snd_pcm_hw_params_free"); sym(hw_any, "snd_pcm_hw_params_any");
        sym(hw_access, "snd_pcm_hw_params_set_access"); sym(hw_format, "snd_pcm_hw_params_set_format");
        sym(hw_channels, "snd_pcm_hw_params_set_channels"); sym(hw_rate, "snd_pcm_hw_params_set_rate_near");
        sym(hw_period, "snd_pcm_hw_params_set_period_size_near"); sym(hw_periods, "snd_pcm_hw_params_set_periods_near");
        sym(hw_buffer, "snd_pcm_hw_params_set_buffer_size_near"); sym(hw_apply, "snd_pcm_hw_params");
        sym(hw_get_period, "snd_pcm_hw_params_get_period_size"); sym(hw_get_buffer, "snd_pcm_hw_params_get_buffer_size");
        sym(sw_malloc, "snd_pcm_sw_params_malloc"); sym(sw_free, "snd_pcm_sw_params_free"); sym(sw_current, "snd_pcm_sw_params_current");
        sym(sw_start, "snd_pcm_sw_params_set_start_threshold"); sym(sw_avail, "snd_pcm_sw_params_set_avail_min"); sym(sw_apply, "snd_pcm_sw_params");
        sym(writei, "snd_pcm_writei"); sym(readi, "snd_pcm_readi"); sym(recover, "snd_pcm_recover"); sym(prepare, "snd_pcm_prepare");
        sym(start, "snd_pcm_start"); sym(drop, "snd_pcm_drop"); sym(wait, "snd_pcm_wait");
        sym(name_hint, "snd_device_name_hint"); sym(name_get, "snd_device_name_get_hint"); sym(name_free, "snd_device_name_free_hint");
        sym(strerror_, "snd_strerror");
        sym(set_error_handler, "snd_lib_error_set_handler");
        if (all) set_error_handler(quietError);   // probing devices on a machine without sound would print pages of configuration errors
        ok = all;
    }
};

const Alsa& alsa() { static const Alsa a; return a; }

constexpr unsigned kRate = 44100;   // the engine's rate; "default" / "plughw" convert to the card's rate when the card does not do 44.1 kHz

/// Whether the system has a sound device that can be opened (checked once). A machine without sound hardware (a build server) answers false.
bool systemHasAudio() {
    static const bool has = [] {
        const Alsa& a = alsa();
        if (!a.ok) return false;
        snd_pcm_t* h = nullptr;
        for (const char* name : {"default", "pipewire", "pulse", "sysdefault"}) {
            if (a.pcm_open(&h, name, SND_PCM_STREAM_PLAYBACK, SND_PCM_NONBLOCK) == 0) { a.pcm_close(h); return true; }
        }
        return false;
    }();
    return has;
}

/// The PCM that 'id' stands for: "" = the default device.
std::string pcmName(const std::string& id) { return id.empty() ? "default" : id; }

/// Opens the PCM with the smallest buffer it will take close to 'bufferFrames'. Returns the handle and the period / buffer it got.
snd_pcm_t* openPcm(const std::string& id, bool capture, int bufferFrames, snd_pcm_uframes_t& period, snd_pcm_uframes_t& buffer, std::string* error) {
    const Alsa& a = alsa();
    snd_pcm_t* pcm = nullptr;
    const std::string name = pcmName(id);
    int err = a.pcm_open(&pcm, name.c_str(), capture ? SND_PCM_STREAM_CAPTURE : SND_PCM_STREAM_PLAYBACK, 0);
    if (err < 0) { if (error) *error = "Cannot open " + name + ": " + a.strerror_(err); return nullptr; }
    snd_pcm_hw_params_t* hw = nullptr;
    a.hw_malloc(&hw);
    a.hw_any(pcm, hw);
    unsigned rate = kRate;
    snd_pcm_uframes_t per = snd_pcm_uframes_t(std::max(32, bufferFrames / 2)), buf = per * 2;
    unsigned periods = 2;
    err = a.hw_access(pcm, hw, SND_PCM_ACCESS_RW_INTERLEAVED);
    if (err >= 0) err = a.hw_format(pcm, hw, SND_PCM_FORMAT_S16_LE);
    if (err >= 0) err = a.hw_channels(pcm, hw, 2);
    if (err >= 0) err = a.hw_rate(pcm, hw, &rate, nullptr);
    if (err >= 0) err = a.hw_period(pcm, hw, &per, nullptr);
    if (err >= 0) err = a.hw_periods(pcm, hw, &periods, nullptr);
    if (err >= 0) err = a.hw_buffer(pcm, hw, &buf);
    if (err >= 0) err = a.hw_apply(pcm, hw);
    if (err < 0) {
        a.hw_free(hw);
        a.pcm_close(pcm);
        if (error) *error = "Cannot set up " + name + ": " + a.strerror_(err);
        return nullptr;
    }
    a.hw_get_period(hw, &period, nullptr);
    a.hw_get_buffer(hw, &buffer);
    a.hw_free(hw);
    snd_pcm_sw_params_t* sw = nullptr;
    a.sw_malloc(&sw);
    a.sw_current(pcm, sw);
    a.sw_start(pcm, sw, capture ? 1 : period);   // playback starts when the first period is written
    a.sw_avail(pcm, sw, period);                 // wake up once per period
    a.sw_apply(pcm, sw);
    a.sw_free(sw);
    return pcm;
}

void realtimePriority() {
    sched_param sp{};
    sp.sched_priority = 70;
    if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) != 0) {   // not allowed without rtkit / limits: normal priority is fine
        sp.sched_priority = 0;
    }
}

class AlsaOutput : public AudioStream {
public:
    AlsaOutput(snd_pcm_t* pcm, std::string name, snd_pcm_uframes_t period, snd_pcm_uframes_t buffer, RenderFn render)
        : m_pcm(pcm), m_name(std::move(name)), m_period(period), m_buffer(buffer), m_render(std::move(render)) {
        m_thread = std::thread([this] { run(); });
    }
    ~AlsaOutput() override {
        m_stop = true;
        if (m_thread.joinable()) m_thread.join();
        alsa().drop(m_pcm);
        alsa().pcm_close(m_pcm);
    }
    std::string status() const override {
        char b[160];
        std::snprintf(b, sizeof b, "%s - 44100 Hz, 16-bit, %.1f ms", m_name.c_str(), 1000.0 * double(m_buffer) / kRate);
        return b;
    }
    bool failed() const override { return m_failed; }

private:
    void run() {
        realtimePriority();
        const Alsa& a = alsa();
        std::vector<std::int16_t> buf(size_t(m_period) * 2, 0);
        a.prepare(m_pcm);
        while (!m_stop) {
            m_render(buf.data(), int(m_period));
            const std::int16_t* p = buf.data();
            snd_pcm_uframes_t left = m_period;
            while (left > 0 && !m_stop) {
                const snd_pcm_sframes_t n = a.writei(m_pcm, p, left);
                if (n >= 0) { p += size_t(n) * 2; left -= snd_pcm_uframes_t(n); continue; }
                if (a.recover(m_pcm, int(n), 1) < 0) {   // an underrun is repaired; anything else means the device is gone
                    if (++m_errors > 20) { m_failed = true; return; }
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                } else if (n == -EPIPE) {
                    break;   // underrun repaired: render the next period instead of the rest of this one
                }
            }
        }
    }
    snd_pcm_t* m_pcm;
    std::string m_name;
    snd_pcm_uframes_t m_period, m_buffer;
    RenderFn m_render;
    std::atomic<bool> m_stop{false}, m_failed{false};
    int m_errors = 0;
    std::thread m_thread;
};

class AlsaInput : public AudioStream {
public:
    AlsaInput(snd_pcm_t* pcm, std::string name, snd_pcm_uframes_t period, snd_pcm_uframes_t buffer, CaptureFn capture)
        : m_pcm(pcm), m_name(std::move(name)), m_period(period), m_buffer(buffer), m_capture(std::move(capture)) {
        m_thread = std::thread([this] { run(); });
    }
    ~AlsaInput() override {
        m_stop = true;
        if (m_thread.joinable()) m_thread.join();
        alsa().drop(m_pcm);
        alsa().pcm_close(m_pcm);
    }
    std::string status() const override {
        char b[160];
        std::snprintf(b, sizeof b, "%s - 44100 Hz, 16-bit, %.1f ms", m_name.c_str(), 1000.0 * double(m_buffer) / kRate);
        return b;
    }
    bool failed() const override { return m_failed; }

private:
    void run() {
        realtimePriority();
        const Alsa& a = alsa();
        std::vector<std::int16_t> raw(size_t(m_period) * 2);
        std::vector<float> pcm(size_t(m_period) * 2);
        a.prepare(m_pcm);
        a.start(m_pcm);
        while (!m_stop) {
            const snd_pcm_sframes_t n = a.readi(m_pcm, raw.data(), m_period);
            if (n < 0) {
                if (a.recover(m_pcm, int(n), 1) < 0 && ++m_errors > 20) { m_failed = true; return; }
                a.start(m_pcm);
                continue;
            }
            for (size_t i = 0; i < size_t(n) * 2; ++i) pcm[i] = float(raw[i]) / 32768.f;
            m_capture(pcm.data(), int(n));
        }
    }
    snd_pcm_t* m_pcm;
    std::string m_name;
    snd_pcm_uframes_t m_period, m_buffer;
    CaptureFn m_capture;
    std::atomic<bool> m_stop{false}, m_failed{false};
    int m_errors = 0;
    std::thread m_thread;
};

}  // namespace

bool hasSystemAudio() { return systemHasAudio(); }

std::vector<AudioDevice> enumerate(bool capture) {
    std::vector<AudioDevice> list;
    const Alsa& a = alsa();
    if (!systemHasAudio()) return list;
    list.push_back({"", capture ? "System default input" : "System default output", true});
    void** hints = nullptr;
    if (a.name_hint(-1, "pcm", &hints) < 0 || !hints) return list;
    for (void** h = hints; *h; ++h) {
        char* name = a.name_get(*h, "NAME");
        char* desc = a.name_get(*h, "DESC");
        char* io = a.name_get(*h, "IOID");   // null = both directions
        const bool dirOk = !io || std::string(io) == (capture ? "Input" : "Output");
        const std::string n = name ? name : "";
        // plug devices convert the sample rate for us: "plughw:", and the sound servers' own devices; skip the rest of the long ALSA list
        const bool wanted = n == "pipewire" || n == "pulse" || n.rfind("plughw:", 0) == 0;
        if (dirOk && wanted) {
            std::string d = desc ? desc : n;
            for (char& c : d) if (c == '\n') c = ' ';
            list.push_back({n, d, false});
        }
        free(name); free(desc); free(io);
    }
    a.name_free(hints);
    return list;
}

std::unique_ptr<AudioStream> openOutput(const std::string& id, int bufferFrames, RenderFn render, std::string* error) {
    if (!alsa().ok) { if (error) *error = "ALSA (libasound) is not installed"; return nullptr; }
    snd_pcm_uframes_t period = 0, buffer = 0;
    snd_pcm_t* pcm = openPcm(id, false, bufferFrames, period, buffer, error);
    if (!pcm) return nullptr;
    return std::make_unique<AlsaOutput>(pcm, id.empty() ? "System default" : id, period, buffer, std::move(render));
}

std::unique_ptr<AudioStream> openInput(const std::string& id, CaptureFn capture, std::string* error) {
    if (!alsa().ok) { if (error) *error = "ALSA (libasound) is not installed"; return nullptr; }
    snd_pcm_uframes_t period = 0, buffer = 0;
    snd_pcm_t* pcm = openPcm(id, true, 256, period, buffer, error);
    if (!pcm) return nullptr;
    return std::make_unique<AlsaInput>(pcm, id.empty() ? "System default" : id, period, buffer, std::move(capture));
}

}  // namespace platform::backend
#endif  // __linux__
