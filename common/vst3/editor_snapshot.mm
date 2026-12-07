//------------------------------------------------------------------------------
// editor_snapshot.mm - Opens a family synth's editor the way a host does (IPlugView in an
// NSView), checks it attaches, optionally plays a chord into it (meters, scope, LCD), and saves
// a PNG. Catches a broken editor before Reaper, and shows the layout without a DAW.
//
//     gf_vst3_snapshot path/to/synth.vst3 out.png
//
// Environment: GF_DRAWER_PAGE=n (the editor opens on that drawer page), GF_PLAY=1 (a chord
// plays through the processor while the editor is open), GF_PART=n (the selected part),
// GF_PARAMS="Part 2 Solo=1,Part 1 Mute=1" (parameters by title = normalized value, to the editor
// and the processor).
//------------------------------------------------------------------------------
#import <Cocoa/Cocoa.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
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

static constexpr ParamID kHost0 = 2000;

static double t0 = CFAbsoluteTimeGetCurrent();
static void phase(const char* what)
{
    if (std::getenv("GF_PROFILE")) std::fprintf(stderr, "[%6.0f ms] %s\n", (CFAbsoluteTimeGetCurrent() - t0) * 1000, what);
}

int main(int argc, char** argv)
{
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s path/to/synth.vst3 out.png\n", argv[0]);
        return 2;
    }
    @autoreleasepool {
        [NSApplication sharedApplication];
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
        phase("plug-in created");
        FUnknownPtr<IAudioProcessor> processor(component);
        ProcessSetup setup {kRealtime, kSample32, 512, 48000.0};
        processor->setupProcessing(setup);
        component->setActive(true);
        processor->setProcessing(true);
        HostProcessData data;
        data.prepare(*component, 512, kSample32);
        data.numSamples = 512;
        // inputs (HostProcessData doesn't clear them): silence, but a kick on Sidechain 1 (the MOD
        // page's meter moves)
        for (int32 b = 0; b < data.numInputs; b++)
            for (int32 c = 0; c < data.inputs[b].numChannels; c++)
                for (int32 i = 0; i < 512; i++)
                    data.inputs[b].channelBuffers32[c][i] =
                        b == 1 && i < 240 ? 0.8f * std::exp(-i / 120.f) * std::sin(6.2831853f * 60.f * i / 48000.f) : 0.f;
        EventList in(64);
        data.inputEvents = &in;

        if (const char* part = std::getenv("GF_PART")) {
            ParamID id = kHost0 + gf_param_by_key(&gf_host_params, "edit.part")->id;
            controller->setParamNormalized(id, std::atoi(part) / 15.0);
        }

        ParameterChanges changes(64);
        if (const char* list = std::getenv("GF_PARAMS")) {
            std::string all(list);
            for (size_t at = 0; at < all.size();) {
                size_t end = all.find(',', at), eq = all.find('=', at);
                if (end == std::string::npos) end = all.size();
                if (eq == std::string::npos || eq > end) break;
                std::string title = all.substr(at, eq - at);
                double v = std::atof(all.substr(eq + 1, end - eq - 1).c_str());
                bool found = false;
                for (int32 i = 0, n = controller->getParameterCount(); i < n && !found; i++) {
                    ParameterInfo pi {};
                    controller->getParameterInfo(i, pi);
                    char t[128] = {};
                    for (int k = 0; k < 127 && pi.title[k]; k++) t[k] = (char)pi.title[k];
                    if (title != t) continue;
                    found = true;
                    controller->setParamNormalized(pi.id, v);
                    int32 idx = 0;
                    if (IParamValueQueue* q = changes.addParameterData(pi.id, idx)) q->addPoint(0, v, idx);
                }
                if (!found) std::fprintf(stderr, "GF_PARAMS: no parameter \"%s\"\n", title.c_str());
                at = end + 1;
            }
            data.inputParameterChanges = &changes;
        }

        IPtr<IPlugView> view = owned(controller->createView(ViewType::kEditor));
        if (!view) {
            std::fprintf(stderr, "FAIL: createView(\"editor\") returned nothing\n");
            return 1;
        }
        ViewRect r;
        view->getSize(&r);
        NSRect frame = NSMakeRect(0, 0, r.getWidth(), r.getHeight());
        NSWindow* win = [[NSWindow alloc] initWithContentRect:frame
                                                    styleMask:NSWindowStyleMaskBorderless
                                                      backing:NSBackingStoreBuffered
                                                        defer:NO];
        if (std::getenv("GF_SHOW")) { // on screen, like a real host window
            [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
            [win setFrameOrigin:NSMakePoint(40, 40)];
            [win orderFrontRegardless];
        }
        if (view->attached((__bridge void*)win.contentView, kPlatformTypeNSView) != kResultOk) {
            std::fprintf(stderr, "FAIL: editor didn't attach\n");
            return 1;
        }
        ViewRect want(0, 0, (int32)frame.size.width, (int32)frame.size.height);
        view->onSize(&want);
        phase("editor attached");

        // play a chord through the processor while the editor runs (meters, scope, LCD)
        bool play = std::getenv("GF_PLAY") != nullptr;
        if (play) {
            for (int16 p : {45, 52, 57, 60, 64}) {
                Event e {};
                e.type = Event::kNoteOnEvent;
                e.noteOn = {0, p, 0.f, 0.85f, 0, -1};
                in.addEvent(e);
            }
        }
        for (int i = 0; i < 30; i++) {
            if (play) {
                processor->process(data);
                in.clear();
                changes.clearQueue();
            }
            [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
        }
        phase("ran");
        NSView* content = win.contentView;
        NSBitmapImageRep* rep = [content bitmapImageRepForCachingDisplayInRect:content.bounds];
        [content cacheDisplayInRect:content.bounds toBitmapImageRep:rep];
        NSData* png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
        bool saved = [png writeToFile:[NSString stringWithUTF8String:argv[2]] atomically:YES];
        phase("snapshot saved");

        view->removed();
        view = nullptr;
        processor->setProcessing(false);
        component->setActive(false);
        data.unprepare();
        controller = nullptr;
        component = nullptr;
        provider = nullptr;
        std::printf("editor %dx%d attached; snapshot %s: %s\n", r.getWidth(), r.getHeight(),
                    saved ? "saved" : "NOT saved", argv[2]);
        return saved ? 0 : 1;
    }
}
