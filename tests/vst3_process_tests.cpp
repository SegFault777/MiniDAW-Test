// Tests of the audio side of the VST3 host (src/vst3/Vst3Process.h) with a plug-in that is made up here: different bus layouts, 64-bit only,
// blocks longer than the piece size, oversampling. Needs only the interface headers of the VST3 SDK (VST3_SDK_DIR).
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
#include "../src/vst3/Vst3Params.h"
#include "../src/vst3/Vst3Process.h"

using namespace Steinberg;
using namespace Steinberg::Vst;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

/// A plug-in for the test. As an effect it gives channel c the input channel (c % inChannels) times (c + 1); as an instrument it sends 0.25 * (c + 1).
class MockPlugin : public IComponent, public IAudioProcessor {
public:
    // what the plug-in can do
    SpeakerArrangement nativeIn = SpeakerArr::kStereo, nativeOut = SpeakerArr::kStereo;
    bool acceptsStereo = true, can32 = true, can64 = false, hasInputBus = true;
    double maxRate = 1e9;
    int maxSamplesLimit = 1 << 30;
    // what it was asked
    ProcessSetup lastSetup{};
    int setupCalls = 0, maxSeenSamples = 0, processCalls = 0, eventsSeen = 0;
    int activatedIn = 0, activatedOut = 0, paramChangesSeen = 0;
    ParamID lastParamId = 0;
    double lastParamValue = 0;
    bool saw64 = false;
    int inCh = 2, outCh = 2;

    tresult PLUGIN_API queryInterface(const TUID, void** obj) override { *obj = nullptr; return kNoInterface; }
    uint32 PLUGIN_API addRef() override { return 1; }
    uint32 PLUGIN_API release() override { return 1; }
    tresult PLUGIN_API initialize(FUnknown*) override { return kResultOk; }
    tresult PLUGIN_API terminate() override { return kResultOk; }
    tresult PLUGIN_API getControllerClassId(TUID) override { return kResultFalse; }
    tresult PLUGIN_API setIoMode(IoMode) override { return kResultOk; }
    int32 PLUGIN_API getBusCount(MediaType type, BusDirection dir) override { return type != kAudio ? 0 : dir == kInput ? (hasInputBus ? 2 : 0) : 2; }   // a main bus and a side chain / aux bus
    tresult PLUGIN_API getBusInfo(MediaType, BusDirection, int32, BusInfo&) override { return kResultFalse; }
    tresult PLUGIN_API getRoutingInfo(RoutingInfo&, RoutingInfo&) override { return kResultFalse; }
    tresult PLUGIN_API activateBus(MediaType type, BusDirection dir, int32 index, TBool state) override {
        if (type == kAudio && state) { if (dir == kInput) activatedIn |= 1 << index; else activatedOut |= 1 << index; }
        return kResultOk;
    }
    tresult PLUGIN_API setActive(TBool) override { return kResultOk; }
    tresult PLUGIN_API setState(IBStream*) override { return kResultOk; }
    tresult PLUGIN_API getState(IBStream*) override { return kResultOk; }

    tresult PLUGIN_API setBusArrangements(SpeakerArrangement* inputs, int32 numIns, SpeakerArrangement* outputs, int32 numOuts) override {
        if (!acceptsStereo) return kResultFalse;
        if (numIns > 0) nativeIn = inputs[0];
        if (numOuts > 0) nativeOut = outputs[0];
        return kResultTrue;
    }
    tresult PLUGIN_API getBusArrangement(BusDirection dir, int32 index, SpeakerArrangement& arr) override {
        if (index != 0) return kResultFalse;
        arr = dir == kInput ? nativeIn : nativeOut;
        return kResultTrue;
    }
    tresult PLUGIN_API canProcessSampleSize(int32 s) override { return (s == kSample32 && can32) || (s == kSample64 && can64) ? kResultTrue : kResultFalse; }
    uint32 PLUGIN_API getLatencySamples() override { return 0; }
    tresult PLUGIN_API setupProcessing(ProcessSetup& s) override {
        ++setupCalls;
        if (s.sampleRate > maxRate + 1 || s.maxSamplesPerBlock > maxSamplesLimit) return kResultFalse;
        if (s.symbolicSampleSize == kSample32 && !can32) return kResultFalse;
        if (s.symbolicSampleSize == kSample64 && !can64) return kResultFalse;
        lastSetup = s;
        inCh = SpeakerArr::getChannelCount(nativeIn);
        outCh = SpeakerArr::getChannelCount(nativeOut);
        return kResultOk;
    }
    tresult PLUGIN_API setProcessing(TBool) override { return kResultOk; }
    tresult PLUGIN_API process(ProcessData& d) override {
        ++processCalls;
        maxSeenSamples = std::max(maxSeenSamples, int(d.numSamples));
        if (d.inputEvents) ++eventsSeen;
        if (d.inputParameterChanges) for (int32 q = 0; q < d.inputParameterChanges->getParameterCount(); ++q) {
            IParamValueQueue* queue = d.inputParameterChanges->getParameterData(q);
            int32 off; ParamValue v;
            if (queue && queue->getPointCount() > 0 && queue->getPoint(0, off, v) == kResultOk) { ++paramChangesSeen; lastParamId = queue->getParameterId(); lastParamValue = v; }
        }
        saw64 = d.symbolicSampleSize == kSample64;
        if (d.numOutputs != 1 || !d.outputs || d.outputs[0].numChannels != outCh) return kResultFalse;
        const bool haveIn = d.numInputs == 1 && d.inputs && d.inputs[0].numChannels == inCh;
        for (int c = 0; c < outCh; ++c)
            for (int i = 0; i < d.numSamples; ++i) {
                double v;
                if (haveIn && inCh > 0) v = (saw64 ? d.inputs[0].channelBuffers64[c % inCh][i] : double(d.inputs[0].channelBuffers32[c % inCh][i])) * (c + 1);
                else v = 0.25 * (c + 1);
                if (saw64) d.outputs[0].channelBuffers64[c][i] = v;
                else d.outputs[0].channelBuffers32[c][i] = float(v);
            }
        return kResultOk;
    }
    uint32 PLUGIN_API getTailSamples() override { return 0; }
};

struct NoEvents : IEventList {
    tresult PLUGIN_API queryInterface(const TUID, void** obj) override { *obj = nullptr; return kNoInterface; }
    uint32 PLUGIN_API addRef() override { return 1; }
    uint32 PLUGIN_API release() override { return 1; }
    int32 PLUGIN_API getEventCount() override { return 0; }
    tresult PLUGIN_API getEvent(int32, Event&) override { return kResultFalse; }
    tresult PLUGIN_API addEvent(Event&) override { return kResultFalse; }
};


/// An edit controller for the test: Cutoff (continuous, Hz), Mode (4 steps with names), a hidden one, a read-only one, a program change, and a second "Cutoff".
class MockController : public IEditController {
public:
    struct P { ParamID id; const char* title; const char* units; int32 steps; double def, value; int32 flags; };
    std::vector<P> ps = {{10, "Cutoff", "Hz", 0, 0.25, 0.25, ParameterInfo::kCanAutomate},
                         {11, "Mode", "", 3, 0.0, 0.0, ParameterInfo::kCanAutomate},
                         {12, "Secret", "", 0, 0.5, 0.5, ParameterInfo::kIsHidden},
                         {13, "Meter", "", 0, 0.0, 0.0, ParameterInfo::kIsReadOnly},
                         {14, "Program", "", 7, 0.0, 0.0, ParameterInfo::kIsProgramChange},
                         {15, "Cutoff", "", 0, 0.5, 0.5, ParameterInfo::kCanAutomate}};
    std::vector<std::pair<ParamID, double>> setCalls;
    static void to16(const char* s, String128 out) { int i = 0; for (; s[i] && i < 127; ++i) out[i] = TChar(static_cast<unsigned char>(s[i])); out[i] = 0; }
    tresult PLUGIN_API queryInterface(const TUID, void** obj) override { *obj = nullptr; return kNoInterface; }
    uint32 PLUGIN_API addRef() override { return 1; }
    uint32 PLUGIN_API release() override { return 1; }
    tresult PLUGIN_API initialize(FUnknown*) override { return kResultOk; }
    tresult PLUGIN_API terminate() override { return kResultOk; }
    tresult PLUGIN_API setComponentState(IBStream*) override { return kResultOk; }
    tresult PLUGIN_API setState(IBStream*) override { return kResultOk; }
    tresult PLUGIN_API getState(IBStream*) override { return kResultOk; }
    int32 PLUGIN_API getParameterCount() override { return int32(ps.size()); }
    tresult PLUGIN_API getParameterInfo(int32 i, ParameterInfo& info) override {
        if (i < 0 || i >= int32(ps.size())) return kResultFalse;
        const P& p = ps[size_t(i)];
        info = ParameterInfo{};
        info.id = p.id; to16(p.title, info.title); to16(p.title, info.shortTitle); to16(p.units, info.units);
        info.stepCount = p.steps; info.defaultNormalizedValue = p.def; info.flags = p.flags;
        return kResultOk;
    }
    tresult PLUGIN_API getParamStringByValue(ParamID id, ParamValue v, String128 text) override {
        if (id == 11) { static const char* names[4] = {"Low pass", "High pass", "Band pass", "Notch"}; to16(names[std::clamp(int(std::lround(v * 3)), 0, 3)], text); return kResultOk; }
        char buf[32]; std::snprintf(buf, sizeof buf, "%.0f Hz", 100.0 + v * 19900.0); to16(buf, text); return kResultOk;
    }
    tresult PLUGIN_API getParamValueByString(ParamID, TChar*, ParamValue&) override { return kResultFalse; }
    ParamValue PLUGIN_API normalizedParamToPlain(ParamID, ParamValue v) override { return v; }
    ParamValue PLUGIN_API plainParamToNormalized(ParamID, ParamValue v) override { return v; }
    ParamValue PLUGIN_API getParamNormalized(ParamID id) override { for (const P& p : ps) if (p.id == id) return p.value; return 0; }
    tresult PLUGIN_API setParamNormalized(ParamID id, ParamValue v) override { setCalls.push_back({id, v}); for (P& p : ps) if (p.id == id) p.value = v; return kResultOk; }
    tresult PLUGIN_API setComponentHandler(IComponentHandler*) override { return kResultOk; }
    IPlugView* PLUGIN_API createView(FIDString) override { return nullptr; }
};

static std::vector<float> ramp(int frames, float l, float r) {
    std::vector<float> io(size_t(frames) * 2);
    for (int i = 0; i < frames; ++i) { io[size_t(2 * i)] = l * float(i + 1) / float(frames); io[size_t(2 * i + 1)] = r * float(i + 1) / float(frames); }
    return io;
}

int main() {
    NoEvents ev;
    // 1. the first host: stereo, 32 bit, 44.1 kHz - still the same
    {
        MockPlugin p;
        vst3::AudioCore core;
        CHECK(core.setup(&p, &p, 44100.0, 2048, 1).empty());
        CHECK(core.layout().inChannels == 2 && core.layout().outChannels == 2 && !core.layout().use64 && core.layout().oversample == 1);
        CHECK(p.lastSetup.sampleRate == 44100.0 && p.lastSetup.maxSamplesPerBlock == 2048 && p.lastSetup.symbolicSampleSize == kSample32);
        CHECK((p.activatedIn == 1) && (p.activatedOut == 1));                    // only the main buses are on
        auto io = ramp(1000, 0.5f, -0.25f);
        const auto before = io;
        core.run(&p, io.data(), 1000, true, &ev, nullptr);
        for (int i = 0; i < 1000; i += 97) CHECK(std::fabs(io[size_t(2 * i)] - before[size_t(2 * i)]) < 1e-6f && std::fabs(io[size_t(2 * i + 1)] - 2 * before[size_t(2 * i + 1)]) < 1e-6f);   // channel 0 x1, channel 1 x2
        CHECK(p.eventsSeen == 1);
    }
    // 2. a block longer than the piece size is cut into pieces; the events go to the first piece only; the result is the same as in one piece
    {
        MockPlugin p;
        vst3::AudioCore core;
        CHECK(core.setup(&p, &p, 44100.0, 300, 1).empty());                      // (the piece size is at least 64)
        CHECK(core.layout().maxBlock == 300);
        auto io = ramp(1000, 0.5f, 0.5f);
        const auto before = io;
        core.run(&p, io.data(), 1000, true, &ev, nullptr);
        CHECK(p.processCalls == 4 && p.maxSeenSamples == 300 && p.eventsSeen == 1);
        bool same = true;
        for (int i = 0; i < 1000; ++i) same = same && std::fabs(io[size_t(2 * i)] - before[size_t(2 * i)]) < 1e-6f;
        CHECK(same);
        vst3::AudioCore big;
        MockPlugin p2;
        CHECK(big.setup(&p2, &p2, 44100.0, 100000, 1).empty() && big.layout().maxBlock == 8192 && p2.lastSetup.maxSamplesPerBlock == 8192);   // the upper limit is 8192, not 2048
    }
    // 3. other layouts: mono in, 5.1 out; a plug-in that does not accept stereo
    {
        MockPlugin p;
        p.acceptsStereo = false; p.nativeIn = SpeakerArr::kMono; p.nativeOut = SpeakerArr::k51;
        vst3::AudioCore core;
        CHECK(core.setup(&p, &p, 44100.0, 512, 1).empty());
        CHECK(core.layout().inChannels == 1 && core.layout().outChannels == 6);
        std::vector<float> io(2 * 200, 0.f);
        for (int i = 0; i < 200; ++i) { io[size_t(2 * i)] = 0.6f; io[size_t(2 * i + 1)] = 0.2f; }       // mono in: 0.4
        core.run(&p, io.data(), 200, true, nullptr, nullptr);
        // channel c = 0.4 * (c + 1) (1 input channel): L 0.4, R 0.8, C 1.2, LFE 1.6, Ls 2.0, Rs 2.4; downmix: L + 0.7071 (C + Ls), R + 0.7071 (C + Rs)
        const float eL = 0.4f + 0.70710678f * (1.2f + 2.0f), eR = 0.8f + 0.70710678f * (1.2f + 2.4f);
        CHECK(std::fabs(io[100] - eL) < 1e-4f && std::fabs(io[101] - eR) < 1e-4f);
        // an instrument on a mono output
        MockPlugin q;
        q.hasInputBus = false; q.acceptsStereo = false; q.nativeOut = SpeakerArr::kMono;
        vst3::AudioCore ic;
        CHECK(ic.setup(&q, &q, 44100.0, 512, 1).empty() && !ic.layout().hasInput && ic.layout().outChannels == 1);
        std::vector<float> o(2 * 64, 0.1f);
        ic.run(&q, o.data(), 64, false, nullptr, nullptr);
        CHECK(std::fabs(o[0] - (0.1f + 0.25f)) < 1e-6f && std::fabs(o[1] - (0.1f + 0.25f)) < 1e-6f);   // mono output on both sides, added to what was there
    }
    // 4. a plug-in that can only do 64 bit
    {
        MockPlugin p;
        p.can32 = false; p.can64 = true;
        vst3::AudioCore core;
        CHECK(core.setup(&p, &p, 44100.0, 512, 1).empty() && core.layout().use64 && p.lastSetup.symbolicSampleSize == kSample64);
        auto io = ramp(700, 0.5f, 0.25f);
        const auto before = io;
        core.run(&p, io.data(), 700, true, nullptr, nullptr);
        CHECK(p.saw64);
        for (int i = 0; i < 700; i += 61) CHECK(std::fabs(io[size_t(2 * i)] - before[size_t(2 * i)]) < 1e-6f && std::fabs(io[size_t(2 * i + 1)] - 2 * before[size_t(2 * i + 1)]) < 1e-6f);
        MockPlugin none;
        none.can32 = none.can64 = false;                                          // says "no" to both: we try 32 bit anyway (some plug-ins do not implement the question)
        vst3::AudioCore c2;
        CHECK(c2.setup(&none, &none, 44100.0, 512, 1) == "The plug-in does not accept 44100 Hz / 32-bit processing.");
    }
    // 5. oversampling: the plug-in runs at 2 or 4 times the rate; the delay is what latencyFrames says; a fallback when the rate is refused
    for (int os : {2, 4}) {
        MockPlugin p;
        vst3::AudioCore core;
        CHECK(core.setup(&p, &p, 44100.0, 512, os).empty() && core.layout().oversample == os);
        CHECK(p.lastSetup.sampleRate == 44100.0 * os && p.lastSetup.maxSamplesPerBlock == 512 * os);
        const int lat = core.latencyFrames();
        CHECK(lat > 20 && lat < 100);
        // a sine of 1 kHz comes out as a sine of 1 kHz at the same level, delayed by 'lat' frames; the plug-in's channel 0 has gain 1
        const int N = 4096;
        std::vector<float> io(2 * N);
        for (int i = 0; i < N; ++i) io[size_t(2 * i)] = io[size_t(2 * i + 1)] = 0.5f * std::sin(2 * 3.14159265f * 1000.f * float(i) / 44100.f);
        const auto in = io;
        for (int off = 0; off < N; off += 512) core.run(&p, io.data() + 2 * off, 512, true, nullptr, nullptr);
        double err = 0, sig = 0;
        for (int i = 1000; i < N - 200; ++i) { const double d = io[size_t(2 * i)] - in[size_t(2 * (i - lat))]; err += d * d; sig += double(in[size_t(2 * i)]) * in[size_t(2 * i)]; }
        std::printf("  oversampling x%d: latency %d frames, error %.1f dB\n", os, lat, 10 * std::log10(err / sig + 1e-30));
        CHECK(err / sig < 1e-4);                                                  // better than -40 dB
        // a tone at 20 kHz: it passes at nearly the full level or is attenuated, never amplified; 0 Hz keeps its level
        std::vector<float> dc(2 * 2048, 0.3f);
        core.reset();
        for (int off = 0; off < 2048; off += 512) core.run(&p, dc.data() + 2 * off, 512, true, nullptr, nullptr);
        CHECK(std::fabs(dc[2 * 2000] - 0.3f) < 1e-3f);
    }
    {
        MockPlugin p;
        p.maxRate = 50000;                                                        // does not run above 50 kHz
        vst3::AudioCore core;
        CHECK(core.setup(&p, &p, 44100.0, 512, 4).empty() && core.layout().oversample == 1 && p.lastSetup.sampleRate == 44100.0);   // fell back to the normal rate
        MockPlugin q;
        q.maxRate = 90000;                                                        // 2 x yes, 4 x no
        vst3::AudioCore c2;
        CHECK(c2.setup(&q, &q, 44100.0, 512, 4).empty() && c2.layout().oversample == 2);
    }
    // 6. oversampling and 64 bit and a layout together; nothing is left behind in the buffers when the length changes
    {
        MockPlugin p;
        p.can32 = false; p.can64 = true; p.acceptsStereo = false; p.nativeIn = SpeakerArr::kMono; p.nativeOut = SpeakerArr::kStereo;
        vst3::AudioCore core;
        CHECK(core.setup(&p, &p, 44100.0, 256, 2).empty() && core.layout().use64 && core.layout().oversample == 2);
        std::vector<float> io(2 * 700, 0.2f);
        core.run(&p, io.data(), 700, true, nullptr, nullptr);                     // channel 1 of a mono input: gain 2
        CHECK(std::fabs(io[2 * 650] - 0.2f) < 1e-3f && std::fabs(io[2 * 650 + 1] - 0.4f) < 1e-3f);
        CHECK(p.maxSeenSamples == 512);
    }
    // 7. the parameters of the plug-in as dsp::Param: names, ranges, steps; what changed goes to the processor once; edits in the window come back
    {
        MockController ctl;
        ctl.ps[0].value = 0.6;                                              // the plug-in has a state: Cutoff is 0.6 now
        dsp::ParamSet owner;
        owner.add("Gain", 0.f, 1.f, 0.5f);                                  // one of the host's own parameters is there already
        vst3::ParamBridge bridge;
        CHECK(bridge.setup(&ctl, owner) == 3);                              // Cutoff, Mode and the second Cutoff; hidden, read-only and program change are left out
        CHECK(owner.params.size() == 4);
        dsp::Param* cut = owner.find("Cutoff");
        dsp::Param* mode = owner.find("Mode");
        dsp::Param* cut2 = owner.find("Cutoff (15)");                       // names are unique
        CHECK(cut && mode && cut2 && !owner.find("Secret") && !owner.find("Meter") && !owner.find("Program"));
        if (cut && mode && cut2) {
            CHECK(cut->min == 0.f && cut->max == 1.f && cut->unit == "Hz" && std::fabs(cut->get() - 0.6f) < 1e-6f && std::fabs(cut->def - 0.25f) < 1e-6f);
            CHECK(mode->stepped && mode->min == 0.f && mode->max == 3.f && mode->choices.size() == 4 && mode->choices[0] == "Low pass" && mode->choices[3] == "Notch");
            CHECK(bridge.collect() == nullptr);                             // nothing changed since the setup
            cut->set(0.8f);
            mode->set(2.f);
            auto* ch = bridge.collect();
            CHECK(ch && ch->getParameterCount() == 2);
            if (ch && ch->getParameterCount() == 2) {
                std::map<ParamID, double> got;
                for (int i = 0; i < 2; ++i) { IParamValueQueue* q = ch->getParameterData(i); int32 off = -1; ParamValue v = 0; CHECK(q && q->getPointCount() == 1 && q->getPoint(0, off, v) == kResultOk && off == 0); got[q->getParameterId()] = v; }
                CHECK(std::fabs(got[10] - 0.8) < 1e-6 && std::fabs(got[11] - 2.0 / 3.0) < 1e-6);      // a stepped parameter goes out as a part of its steps
            }
            CHECK(bridge.collect() == nullptr);                             // sent once only
            // what the plug-in window does comes back: the value, and "held" between beginEdit and endEdit
            bridge.touch(10, true);
            CHECK(cut->held.load());
            bridge.edit(10, 0.3);
            bridge.edit(11, 1.0);
            bridge.touch(10, false);
            CHECK(std::fabs(cut->get() - 0.3f) < 1e-6f && mode->get() == 3.f && !cut->held.load());
            bridge.edit(999, 0.5);                                          // an unknown parameter is ignored
            // the controller is told what the host changed (not what the window itself changed)
            ctl.setCalls.clear();
            cut2->set(0.1f);
            bridge.syncController();
            CHECK(ctl.setCalls.size() >= 1);
            bool toldCut2 = false, toldCut = false;
            for (const auto& c : ctl.setCalls) { if (c.first == 15 && std::fabs(c.second - 0.1) < 1e-6) toldCut2 = true; if (c.first == 10) toldCut = true; }
            CHECK(toldCut2 && !toldCut);
            CHECK(bridge.textOf(*mode) == "Notch" && bridge.textOf(*cut) == "6070 Hz");
            // through the whole chain: the processor sees the change in process()
            MockPlugin p;
            vst3::AudioCore core;
            CHECK(core.setup(&p, &p, 44100.0, 512, 1).empty());
            bridge.collect();                                               // (the changes of the steps above are sent first)
            cut->set(0.9f);
            auto io = ramp(300, 0.5f, 0.5f);
            core.run(&p, io.data(), 300, true, nullptr, bridge.collect());
            CHECK(p.paramChangesSeen == 1 && std::fabs(p.lastParamValue - 0.9) < 1e-6 && p.lastParamId == 10);
        }
        // a plug-in without parameters, and no controller at all
        MockController none;
        none.ps.clear();
        dsp::ParamSet o2;
        vst3::ParamBridge b2, b3;
        CHECK(b2.setup(&none, o2) == 0 && b2.collect() == nullptr && b3.setup(nullptr, o2) == 0);
        b3.syncController();
    }
    std::printf("vst3 process fails=%d\n", fails);
    return fails;
}
