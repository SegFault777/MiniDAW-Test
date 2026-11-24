// MiniDAW - a lightweight Logic Pro-inspired digital audio workstation
// Copyright (C) 2026 MiniDAW contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// System sound backend for macOS: Core Audio (the default output unit). NOT BUILT OR TRIED on the machine that wrote it (it has no Mac): this
// file is compiled only on Apple platforms, and the first build there may need small fixes.
//
// Latency: the unit's input is our own 44.1 kHz float stereo; the system converts to the device. The device's I/O buffer is asked for
// 'bufferFrames' frames (kAudioDevicePropertyBufferFrameSize, clamped to what the device allows), so the delay is what the device can do.
#include "AudioBackends.h"

#if defined(__APPLE__)
#include <AudioToolbox/AudioToolbox.h>
#include <CoreAudio/CoreAudio.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <vector>

namespace platform::backend {
namespace {

constexpr double kRate = 44100.0;

/// Asks the default output device for a smaller I/O buffer; returns the size that it has afterwards (0 when unknown).
UInt32 setDeviceBuffer(UInt32 wanted) {
    AudioObjectPropertyAddress addr{kAudioHardwarePropertyDefaultOutputDevice, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    AudioDeviceID dev = kAudioObjectUnknown;
    UInt32 size = sizeof dev;
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &addr, 0, nullptr, &size, &dev) != noErr || dev == kAudioObjectUnknown) return 0;
    AudioObjectPropertyAddress rangeAddr{kAudioDevicePropertyBufferFrameSizeRange, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    AudioValueRange range{64, 4096};
    size = sizeof range;
    AudioObjectGetPropertyData(dev, &rangeAddr, 0, nullptr, &size, &range);
    UInt32 frames = std::clamp<UInt32>(wanted, UInt32(range.mMinimum), UInt32(range.mMaximum));
    AudioObjectPropertyAddress bufAddr{kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    AudioObjectSetPropertyData(dev, &bufAddr, 0, nullptr, sizeof frames, &frames);
    size = sizeof frames;
    UInt32 now = 0;
    return AudioObjectGetPropertyData(dev, &bufAddr, 0, nullptr, &size, &now) == noErr ? now : 0;
}

class CoreAudioOutput : public AudioStream {
public:
    explicit CoreAudioOutput(RenderFn render) : m_render(std::move(render)), m_pcm(8192 * 2) {}
    ~CoreAudioOutput() override {
        if (m_unit) {
            AudioOutputUnitStop(m_unit);
            AudioUnitUninitialize(m_unit);
            AudioComponentInstanceDispose(m_unit);
        }
    }
    bool start(int bufferFrames, std::string* error) {
        m_deviceFrames = setDeviceBuffer(UInt32(std::max(64, bufferFrames)));
        AudioComponentDescription desc{kAudioUnitType_Output, kAudioUnitSubType_DefaultOutput, kAudioUnitManufacturer_Apple, 0, 0};
        AudioComponent comp = AudioComponentFindNext(nullptr, &desc);
        if (!comp || AudioComponentInstanceNew(comp, &m_unit) != noErr) { if (error) *error = "No Core Audio output unit"; return false; }
        AudioStreamBasicDescription fmt{};
        fmt.mSampleRate = kRate;
        fmt.mFormatID = kAudioFormatLinearPCM;
        fmt.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;   // interleaved
        fmt.mChannelsPerFrame = 2;
        fmt.mBitsPerChannel = 32;
        fmt.mBytesPerFrame = 8;
        fmt.mFramesPerPacket = 1;
        fmt.mBytesPerPacket = 8;
        if (AudioUnitSetProperty(m_unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &fmt, sizeof fmt) != noErr) { if (error) *error = "Core Audio refused the stream format"; return false; }
        AURenderCallbackStruct cb{&CoreAudioOutput::callback, this};
        if (AudioUnitSetProperty(m_unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &cb, sizeof cb) != noErr) { if (error) *error = "Core Audio refused the callback"; return false; }
        if (AudioUnitInitialize(m_unit) != noErr || AudioOutputUnitStart(m_unit) != noErr) { if (error) *error = "Core Audio could not start"; return false; }
        return true;
    }
    std::string status() const override {
        char b[120];
        std::snprintf(b, sizeof b, "Default output - 44100 Hz, float, %.1f ms", m_deviceFrames ? 1000.0 * double(m_deviceFrames) / kRate : 0.0);
        return b;
    }
    bool failed() const override { return false; }

private:
    static OSStatus callback(void* refCon, AudioUnitRenderActionFlags*, const AudioTimeStamp*, UInt32, UInt32 frames, AudioBufferList* io) {
        auto* self = static_cast<CoreAudioOutput*>(refCon);
        float* out = static_cast<float*>(io->mBuffers[0].mData);
        if (self->m_pcm.size() < size_t(frames) * 2) self->m_pcm.resize(size_t(frames) * 2);   // only when the device asks for more than before
        self->m_render(self->m_pcm.data(), int(frames));
        for (UInt32 i = 0; i < frames * 2; ++i) out[i] = float(self->m_pcm[i]) * (1.f / 32768.f);
        return noErr;
    }
    RenderFn m_render;
    AudioUnit m_unit = nullptr;
    UInt32 m_deviceFrames = 0;
    std::vector<std::int16_t> m_pcm;
};

}  // namespace

bool hasSystemAudio() { return true; }

std::vector<AudioDevice> enumerate(bool capture) {
    std::vector<AudioDevice> list;
    if (!capture) list.push_back({"", "System default output", true});   // choosing another device: the system's Sound settings
    return list;
}

std::unique_ptr<AudioStream> openOutput(const std::string&, int bufferFrames, RenderFn render, std::string* error) {
    auto out = std::make_unique<CoreAudioOutput>(std::move(render));
    if (!out->start(bufferFrames, error)) return nullptr;
    return out;
}

std::unique_ptr<AudioStream> openInput(const std::string&, CaptureFn, std::string* error) {
    if (error) *error = "Recording on macOS is not available yet";
    return nullptr;
}

}  // namespace platform::backend
#endif  // __APPLE__
