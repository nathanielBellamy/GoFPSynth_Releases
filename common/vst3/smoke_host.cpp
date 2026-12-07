//------------------------------------------------------------------------------
// smoke_host.cpp - Loads a family synth's .vst3 like a DAW and checks it end to end: it makes
// sound on a note, stays under full scale, goes quiet after the release, arpeggiates with
// midi-ranger on, survives deactivation, and its state round-trips.
//
//     gf_vst3_smoke path/to/synth.vst3          (ctest vst3_smoke)
//------------------------------------------------------------------------------
#include <cmath>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivstmidicontrollers.h"
#include "public.sdk/source/common/memorystream.h"
#include "public.sdk/source/vst/hosting/eventlist.h"
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/parameterchanges.h"
#include "public.sdk/source/vst/hosting/plugprovider.h"
#include "public.sdk/source/vst/hosting/processdata.h"

extern "C" {
#include "gf_host.h"
}

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace {
constexpr int32 kBlock = 512;
constexpr double kRate = 48000.0;
constexpr ParamID kHost0 = 2000; // gf_plugin.h

int failures = 0;
void check(bool ok, const char* what)
{
    std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) failures++;
}

Event note(bool on, int16 pitch, int32 offset, int16 channel = 0)
{
    Event e {};
    e.sampleOffset = offset;
    e.flags = Event::kIsLive;
    if (on) {
        e.type = Event::kNoteOnEvent;
        e.noteOn = {channel, pitch, 0.f, 100 / 127.f, 0, -1};
    } else {
        e.type = Event::kNoteOffEvent;
        e.noteOff = {channel, pitch, 0.f, -1, 0.f};
    }
    return e;
}
} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s path/to/synth.vst3\n", argv[0]);
        return 2;
    }
    std::string error;
    auto module = VST3::Hosting::Module::create(argv[1], error);
    if (!module) {
        std::fprintf(stderr, "can't load %s: %s\n", argv[1], error.c_str());
        return 1;
    }
    static HostApplication host;
    PluginContextFactory::instance().setPluginContext(&host);
    auto factory = module->getFactory();
    IPtr<PlugProvider> provider;
    for (auto& info : factory.classInfos()) {
        std::printf("class: %s [%s / %s]\n", info.name().c_str(), info.category().c_str(),
                    info.subCategoriesString().c_str());
        if (info.category() == kVstAudioEffectClass) {
            provider = owned(new PlugProvider(factory, info, true));
            break;
        }
    }
    IPtr<IComponent> component = provider ? owned(provider->getComponent()) : nullptr;
    IPtr<IEditController> controller = provider ? owned(provider->getController()) : nullptr;
    if (!component || !controller) {
        std::fprintf(stderr, "couldn't create the plug-in\n");
        return 1;
    }
    FUnknownPtr<IAudioProcessor> processor(component);
    ProcessSetup setup {kRealtime, kSample32, kBlock, kRate};
    check(processor->setupProcessing(setup) == kResultOk, "setupProcessing 48 kHz");
    component->setActive(true);
    processor->setProcessing(true);

    HostProcessData data;
    data.prepare(*component, kBlock, kSample32);
    check(data.numOutputs == 8 && data.outputs[0].numChannels == 2 && data.outputs[1].numChannels == 2,
          "stereo Main + Out 2..8");
    // inputs (the unused main + Sidechain 1..4): HostProcessData doesn't clear them
    for (int32 b = 0; b < data.numInputs; b++)
        for (int32 c = 0; c < data.inputs[b].numChannels; c++)
            std::fill_n(data.inputs[b].channelBuffers32[c], kBlock, 0.f);
    check(data.numInputs == 5, "audio inputs: main + Sidechain 1..4");
    ProcessContext context {};
    context.state = ProcessContext::kTempoValid;
    context.sampleRate = kRate;
    context.tempo = 120.0;
    data.processContext = &context;
    data.numSamples = kBlock;
    EventList in(64);
    data.inputEvents = &in;
    ParameterChanges params(8);

    double sumSq = 0, peak = 0;
    long n = 0;
    bool finite = true;
    auto run = [&](int blocks) {
        sumSq = 0, peak = 0, n = 0;
        for (int b = 0; b < blocks; b++) {
            processor->process(data);
            in.clear();
            data.inputParameterChanges = nullptr;
            for (int c = 0; c < 2; c++) {
                float* x = data.outputs[0].channelBuffers32[c];
                for (int32 i = 0; i < kBlock; i++) {
                    finite &= std::isfinite(x[i]);
                    sumSq += (double)x[i] * x[i];
                    peak = std::max(peak, (double)std::fabs(x[i]));
                    n++;
                }
            }
        }
        return std::sqrt(sumSq / std::max(1L, n));
    };
    auto setParam = [&](ParamID id, double v) {
        params.clearQueue();
        int32 qi = 0, pi = 0;
        if (IParamValueQueue* q = params.addParameterData(id, qi)) q->addPoint(0, v, pi);
        data.inputParameterChanges = &params;
        controller->setParamNormalized(id, v);
    };

    // The notes it plays (a drum machine answers to its drum map): GF_SMOKE_CHORD="a,b,c",
    // GF_SMOKE_KEY (the arpeggiated key), GF_SMOKE_NOTE (after a state reload).
    int16 chord[3] = {48, 55, 64}, key = 60, single = 57;
    if (const char* c = std::getenv("GF_SMOKE_CHORD")) std::sscanf(c, "%hd,%hd,%hd", &chord[0], &chord[1], &chord[2]);
    if (const char* k = std::getenv("GF_SMOKE_KEY")) key = (int16)std::atoi(k);
    if (const char* k = std::getenv("GF_SMOKE_NOTE")) single = (int16)std::atoi(k);
    std::printf("synth smoke test (48 kHz, %d-sample blocks)\n", kBlock);
    double silence = run(4);
    check(silence == 0.0, "silent before any note");
    for (int16 p : chord) { Event ev_ = note(true, p, 100); in.addEvent(ev_); }
    double rms = run(47); // ~0.5 s
    std::printf("        chord: rms %.4f, peak %.3f\n", rms, peak);
    check(rms > 0.02, "a chord makes sound");
    check(peak <= 1.0 && finite, "under full scale, finite");
    for (int16 p : chord) { Event ev_ = note(false, p, 0); in.addEvent(ev_); }
    run(400); // releases + fx tails (~4 s)
    double tail = run(10);
    check(tail < 1e-3, "quiet again after the release");

    // Audio-reactive modulation, end to end: the master's slot 1 = Sidechain 1 -> Volume -100 %; a
    // loud 60 Hz tone into Sidechain 1 ducks the chord (every part it plays).
    {
        auto find = [&](const char* suffix, ParameterInfo& out) {
            for (int32 i = 0; i < controller->getParameterCount(); i++) {
                ParameterInfo info {};
                controller->getParameterInfo(i, info);
                std::string t;
                for (int k = 0; info.title[k]; k++) t += (char)info.title[k];
                if (t == suffix) {
                    out = info;
                    return true;
                }
            }
            return false;
        };
        ParameterInfo src {}, amt {};
        bool found = find("Master mod 1 source", src) && find("Master mod 1 amount", amt);
        check(found, "the master's Mod 1 slot is there");
        auto playChord = [&](bool tone) {
            for (int16 p : chord) { Event ev_ = note(true, p, 100); in.addEvent(ev_); }
            double sum = 0;
            for (int b = 0; b < 20; b++) {
                for (int32 c = 0; c < data.inputs[1].numChannels; c++)
                    for (int32 i = 0; i < kBlock; i++)
                        data.inputs[1].channelBuffers32[c][i] = tone ? 0.9f * std::sin(6.2831853f * 60.f * (float)(b * kBlock + i) / kRate) : 0.f;
                sum += run(1);
            }
            for (int16 p : chord) { Event ev_ = note(false, p, 0); in.addEvent(ev_); }
            for (int32 c = 0; c < data.inputs[1].numChannels; c++) std::fill_n(data.inputs[1].channelBuffers32[c], kBlock, 0.f);
            run(400);
            return sum / 20;
        };
        if (found) {
            setParam(src.id, 1.0 / src.stepCount); // In 1
            run(1);
            setParam(amt.id, 0.0);                 // -100 % (dest: Volume, the default)
            run(1);
            double plain = playChord(false), ducked = playChord(true);
            std::printf("        sidechain: rms %.4f plain, %.4f ducked\n", plain, ducked);
            check(plain > 0.01 && ducked < plain * 0.3, "Sidechain 1 ducks the mix");
            setParam(src.id, 0.0);
            run(1);
            setParam(amt.id, 0.5);
            run(2);
        }
    }

    // Copy out: Part 1 -> Out 2 (pre-fader, still in Main); Out 3 stays silent.
    {
        ParamID outId = 0;
        double outSteps = 1;
        for (int32 i = 0; i < controller->getParameterCount(); i++) {
            ParameterInfo info {};
            controller->getParameterInfo(i, info);
            std::string t;
            for (int k = 0; info.title[k]; k++) t += (char)info.title[k];
            if (t == "Part 1 Copy to out" || t == "Track 1 Copy to out") outId = info.id, outSteps = info.stepCount;
        }
        check(outId != 0, "Part 1's Copy to out is there");
        auto outRms = [&](int bus) {
            double s2 = 0;
            for (int c = 0; c < 2; c++)
                for (int32 i = 0; i < kBlock; i++) s2 += (double)data.outputs[bus].channelBuffers32[c][i] * data.outputs[bus].channelBuffers32[c][i];
            return std::sqrt(s2 / (2.0 * kBlock));
        };
        if (outId) {
            setParam(outId, 1.0 / outSteps); // Out 2
            run(1);
            for (int16 p : chord) { Event ev_ = note(true, p, 100); in.addEvent(ev_); }
            double o2 = 0, o3 = 0, mainr = 0;
            for (int b = 0; b < 20; b++) mainr += run(1), o2 += outRms(1), o3 += outRms(2);
            for (int16 p : chord) { Event ev_ = note(false, p, 0); in.addEvent(ev_); }
            run(400);
            std::printf("        copy out: Out 2 rms %.4f, Out 3 %.4f, Main %.4f\n", o2 / 20, o3 / 20, mainr / 20);
            check(o2 / 20 > 0.01 && o3 == 0.0 && mainr / 20 > 0.01, "Part 1 copied to Out 2, still in Main");
            setParam(outId, 0.0);
            run(2);
        }
    }

    // midi-ranger on: one key -> an arpeggio (several notes over a second). GF_SMOKE_NO_RANGER: a
    // synth without the arp (SynthInfo.ranger false, Formula Drum): ranger.on must do nothing.
    ParamID ranger = kHost0 + gf_param_by_key(&gf_host_params, "ranger.on")->id;
    if (!std::getenv("GF_SMOKE_NO_RANGER")) {
        setParam(ranger, 1.0);
        { Event ev_ = note(true, key, 0); in.addEvent(ev_); }
        int loud = 0;
        for (int b = 0; b < 94; b++) loud += run(1) > 0.01;
        check(loud > 40, "midi-ranger: one key keeps playing (arp)");
        { Event ev_ = note(false, key, 0); in.addEvent(ev_); }
        run(400);
        setParam(ranger, 0.0);
        run(2);
    } else {
        setParam(ranger, 1.0); // not a parameter of this synth: ignored, the key plays once
        { Event ev_ = note(true, key, 0); in.addEvent(ev_); }
        int loud = 0;
        for (int b = 0; b < 94; b++) loud += run(1) > 0.01;
        check(loud < 40, "no midi-ranger: one key is one hit (no arp)");
        { Event ev_ = note(false, key, 0); in.addEvent(ev_); }
        run(400);
        setParam(ranger, 0.0);
    }

    // Deactivate mid-note: nothing hangs on resume.
    { Event ev_ = note(true, 50, 0); in.addEvent(ev_); }
    run(10);
    processor->setProcessing(false);
    component->setActive(false);
    component->setActive(true);
    processor->setProcessing(true);
    run(400);
    check(run(4) < 1e-3, "deactivate mid-note: silent after resume");

    // State round trip: change a setting, save, load into a fresh instance's state.
    MemoryStream s1;
    check(component->getState(&s1) == kResultOk && s1.getSize() > 100, "getState");
    s1.seek(0, IBStream::kIBSeekSet, nullptr);
    check(component->setState(&s1) == kResultOk, "setState takes its own state back");
    MemoryStream bad;
    int32 junk = 7, w = 0;
    bad.write(&junk, 4, &w);
    bad.seek(0, IBStream::kIBSeekSet, nullptr);
    check(component->setState(&bad) != kResultOk, "setState refuses garbage");
    // after loading its own state it still plays
    { Event ev_ = note(true, single, 0); in.addEvent(ev_); }
    check(run(20) > 0.01, "plays after a state reload");
    { Event ev_ = note(false, single, 0); in.addEvent(ev_); }
    run(300);

    // Scenes: MIDI CC 48 maps to scene.xfade; sweeping xfade 0 -> 0.5 -> 1 plays cleanly across A & B.
    {
        ParamID pXf = kHost0 + gf_param_by_key(&gf_host_params, "scene.xfade")->id;
        FUnknownPtr<IMidiMapping> mapping(component);
        ParamID mapped = 0;
        check(mapping && mapping->getMidiControllerAssignment(0, 0, 48, mapped) == kResultTrue && mapped == pXf,
              "scenes: MIDI CC 48 maps to scene.xfade");
        setParam(pXf, 0.5);
        run(1);
        for (int16 p : chord) { Event ev_ = note(true, p, 0); in.addEvent(ev_); }
        double midRms = run(20);
        for (int16 p : chord) { Event ev_ = note(false, p, 0); in.addEvent(ev_); }
        run(40);
        setParam(pXf, 1.0);
        run(1);
        for (int16 p : chord) { Event ev_ = note(true, p, 0); in.addEvent(ev_); }
        double bRms = run(20);
        for (int16 p : chord) { Event ev_ = note(false, p, 0); in.addEvent(ev_); }
        run(300);
        check(midRms > 0.005 && bRms > 0.005 && finite, "scenes: crossfader 50% and 100% produce clean audio");
        setParam(pXf, 0.0);
        run(2);
    }

    // Parameter count / ids sanity: every parameter has a title.
    int32 count = controller->getParameterCount(), untitled = 0;
    for (int32 i = 0; i < count; i++) {
        ParameterInfo info {};
        controller->getParameterInfo(i, info);
        untitled += info.title[0] == 0;
    }
    std::printf("        %d parameters\n", count);
    check(count > 500 && untitled == 0, "parameters all have titles");

    processor->setProcessing(false);
    component->setActive(false);
    data.unprepare();
    controller = nullptr;
    component = nullptr;
    provider = nullptr;
    std::printf("%s\n", failures ? "FAILED" : "all ok");
    return failures ? 1 : 0;
}
