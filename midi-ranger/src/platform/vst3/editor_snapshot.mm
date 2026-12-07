//------------------------------------------------------------------------------
// editor_snapshot.mm - Opens the built midi-ranger.vst3's editor the way a host
// does (IPlugView in an NSView), checks it attaches, and saves a PNG of it.
//
//     mr_vst3_editor_snapshot path/to/midi-ranger.vst3 out.png
//
// Runs as ctest `vst3_editor`: catches a broken .uidesc or editor before you
// open Reaper, and the PNG shows the layout without a DAW.
//------------------------------------------------------------------------------
#import <Cocoa/Cocoa.h>

#include <cstdio>

#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/plugprovider.h"
#include "public.sdk/source/common/memorystream.h"

#include <cstdlib>
#include <cstring>
#include <vector>

extern "C" {
#include "params.h"
#include "settings.h"
}

using namespace Steinberg;
using namespace Steinberg::Vst;

// Parameters by their table key (src/core/params.c), never by number: IDs move when
// the table changes shape (e.g. 7 -> 8 outs). Values are indexes, stored normalized.
static const param_desc_t* desc(const char* key)
{
    const param_desc_t* d = param_by_key(key);
    if (!d) {
        std::fprintf(stderr, "FAIL: no parameter \"%s\"\n", key);
        std::exit(1);
    }
    return d;
}
static ParamID pid(const char* key, int inst = 0) { return (ParamID)(desc(key)->id + inst); }
static double norm(const char* key, int index) { return (double)index / (desc(key)->count - 1); }

// A saved project with patterns (state v7), built from the plug-in's own state:
// its parameter values with a few changed, then a pattern per out. Loaded through
// IComponent::setState like a host opening a project, so the grid has something to show.
static bool loadPatternProject(IComponent* component)
{
    MemoryStream in;
    if (component->getState(&in) != kResultOk) return false;
    std::vector<char> b((size_t)in.getSize());
    std::memcpy(b.data(), in.getData(), b.size());
    auto i32 = [&](size_t at) { int32 v; std::memcpy(&v, &b[at], 4); return v; };
    if (b.size() < 8 || i32(0) < 7) return false;
    int32 count = i32(4);
    auto setParam = [&](const char* key, int out, int index) {
        ParamID id = pid(key, out);
        double v = norm(key, index);
        if ((int32)id < count) std::memcpy(&b[8 + 8 * (size_t)id], &v, 8);
    };
    setParam("part.clock", 0, CHORD_CLOCK_PATTERN);  // out 1 clock: Pattern
    setParam("part.clock", 1, CHORD_CLOCK_PATTERN);  // out 2 clock: Pattern
    setParam("part.pat_length", 1, 11);              // out 2 length: 12 steps
    setParam("part.quantize", 0, 5);                 // out 1 quantize: 50%
    setParam("part.rhythm", 2, CHORD_RHYTHM_SEQ);    // out 3 rhythm: Sequence
    setParam("part.seq_gate", 2, 1);                 // out 3 gating: Held
    setParam("part.seq_mode", 2, 1);                 // out 3 transpose: Chromatic
    size_t end = 8 + 8 * (size_t)count + 4 + 4; // + chord memory
    b.resize(end);
    auto put32 = [&](int32 v) { const char* c = (const char*)&v; b.insert(b.end(), c, c + 4); };
    put32(PARAM_PARTS);
    for (int out = 0; out < PARAM_PARTS; out++) {
        std::vector<uint8_t> pat = {'M', 'P', 1};
        // out 1: a rhythm with accents and a late / early trig; out 2: every 3rd step
        for (int step = 0; step < 64; step++) {
            int s16 = step % 16;
            bool on = out == 0 ? (s16 == 0 || s16 == 3 || s16 == 6 || s16 == 10 || step == 30)
                    : out == 1 ? step % 3 == 0 && step < 12 : false;
            if (out == 2 && step % 2 == 0 && step < 32) { // out 3: a sequence (a rising line + chords)
                static const uint8_t k_line[] = {48, 55, 60, 62, 63, 62, 60, 55};
                uint8_t n0 = k_line[(step / 2) % 8];
                if (step % 8 == 0) {
                    pat.insert(pat.end(), {(uint8_t)step, 15, 1, 100, 0, 0, 0, 0, 2, n0, 100, 0, 0, (uint8_t)(n0 + 7), 90, 0, 0});
                } else {
                    pat.insert(pat.end(), {(uint8_t)step, 11, 1, 100, 0, 0, 0, 0, 1, n0, 100, 0, 0});
                }
                continue;
            }
            if (!on) continue;
            uint8_t vel = out == 0 && s16 == 0 ? 127 : step % 2 ? 60 : 100;
            int8_t micro = s16 == 6 ? 40 : s16 == 10 ? -40 : 0;
            pat.insert(pat.end(), {(uint8_t)step, 7, 1, vel, (uint8_t)micro, 0, 0, 0, 0});
        }
        put32((int32)pat.size());
        b.insert(b.end(), pat.begin(), pat.end());
    }
    MemoryStream outStream;
    int32 written = 0;
    outStream.write(b.data(), (int32)b.size(), &written);
    outStream.seek(0, IBStream::kIBSeekSet, nullptr);
    return component->setState(&outStream) == kResultOk;
}

int main(int argc, char** argv)
{
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s path/to/midi-ranger.vst3 out.png\n", argv[0]);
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

        // First a project with patterns (setState sets every parameter, so it goes first).
        if (!loadPatternProject(component)) {
            std::fprintf(stderr, "FAIL: couldn't load a project with patterns (setState v7)\n");
            return 1;
        }

        // Non-default values, as a saved project would have them: stepped menus
        // (gate, strum) must show the right entry, not a blank.
        auto set = [&](const char* key, int inst, int index) {
            controller->setParamNormalized(pid(key, inst), norm(key, index));
        };
        set("part.plays", 0, 1);                       // out 1 plays: Bass (root)
        set("part.octave", 0, 2);                      // out 1 octave: -1
        set("part.rhythm", 0, CHORD_RHYTHM_UP);    // out 1 rhythm: Arp up
        set("part.gate", 0, 4);                        // out 1 gate: 25%
        set("part.plays", 1, 2);                       // out 2 plays: Upper (no root)
        set("part.rhythm", 1, CHORD_RHYTHM_CHORD);     // out 2 rhythm: Chord
        set("part.rhythm", 3, CHORD_RHYTHM_ECHO);      // out 4 rhythm: Echo
        set("part.rhythm", 4, CHORD_RHYTHM_PLAYED); // out 5 rhythm: Arp as played
        set("part.rhythm", 5, CHORD_RHYTHM_RANDOM); // out 6 rhythm: Arp random
        set("part.rhythm", 6, CHORD_RHYTHM_ENSEMBLE);  // out 7 rhythm: Ensemble
        set("part.rhythm", 7, CHORD_RHYTHM_ENSEMBLE);  // out 8 rhythm: Ensemble
        set("detect.reach", 0, 1);                     // reach: Inversion
        set("part.reach", 0, 2);                       // out 1 reach: Bass
        set("part.reach", 1, 1);                       // out 2 reach: Off
        set("part.chance", 0, 10);                     // out 1 chance: 50%
        set("part.cond", 1, 9);                        // out 2 condition: 1:2
        set("part.rand_oct", 0, 6);                    // out 1 random octave: 30%
        set("part.ratchet", 0, 5);                     // out 1 ratchet: 25%
        set("part.lock", 0, 1);                        // out 1 lock: 1 bar
        set("part.mute", 3, 1);                        // the mixer: part 4 muted,
        set("part.solo", 0, 1);                        // parts 1 and 2 soloed (the rest dim),
        set("part.solo", 1, 1);
        set("part.gain", 0, 16);                       // part 1 gain 80 %, part 2 150 %
        set("part.gain", 1, 30);
        set("part.seed", 0, 7);                        // out 1 seed: 7
        set("part.vintage", 1, 8);                     // out 2 vintage: 40%
        set("part.drift", 1, 0);                       // out 2 drift: Slow
        set("part.bend_range", 1, 11);                 // out 2 bend range: 12 st
        set("part.swing", 0, 3);                       // out 1 swing: 65%
        set("part.strum_dir", 1, 1);                   // out 2 strum dir: Down
        set("part.balance", 1, 1);                     // out 2 balance: Top +10
        set("latch", 0, 1);                            // latch on
        set("part.velocity", 1, 1);                    // out 2 velocity: Soft
        set("part.humanize", 0, 3);                    // out 1 humanize: 30%
        set("part.follow", 3, 0);                      // out 4 follows Out 1
        set("part.delay", 3, 7);                       // out 4 delay: 1/2.
        set("part.shift", 3, 19);                      // out 4 shift: +7
        set("ens.deal", 0, CHORD_DEAL_STEPS);          // ensemble deal: Steps
        set("detect.mode", 0, CHORD_MODE_DIATONIC);    // chord mode: Diatonic
        set("detect.key", 0, 7);                       // key: G
        set("detect.scale", 0, CHORD_SCALE_DORIAN);    // scale: Dorian
        set("ens.density", 0, 1);                      // ensemble density: 2
        set("part.rate", 1, CHORD_RATE_1_8);            // out 2 rate: 1/8
        set("part.strum", 1, 6);                       // out 2 strum: 30 ms
        set("part.harmony", 1, 1);                     // out 2 harmony: 2
        set("part.harmony_mode", 1, CHORD_HARMONY_TIE);// out 2 harm mode: Leapfrog
        set("step.part", 0, 8);                        // step 1: Part 8
        set("step.part", 1, PARAM_PARTS + 1);          // step 2: All


        // One part at a time: open on Part 3 (the editor binds its per-part controls to the
        // selection when it opens)...
        set("edit.part", 0, 2);
        std::string exportPath = std::string(argv[2]) + ".syx";
        std::remove(exportPath.c_str());
        setenv("MR_VST3_EXPORT_PATH", exportPath.c_str(), 1);
        setenv("MR_VST3_SELECT_STEP", "3", 1); // step 4: one of out 2's trigs, in the step strip
        // Destinations (plan/04), in the grid while Part 2 shows: Part 2 on Out 1 ch 2 (its
        // default), doubled on Out 3 ch 5 an octave up and Out 8 ch 10 two down; Part 1 on
        // Out 1 ch 1 and also on Out 3 ch 5 (a shared cell: a dot).
        setenv("MR_VST3_DESTS", "0:1:0:0,1:1:1:0,1:3:4:1,1:8:9:-2,0:3:4:0", 1);
        IPtr<IPlugView> view = owned(controller->createView(ViewType::kEditor));
        if (!view) {
            std::fprintf(stderr, "FAIL: createView(\"editor\") returned nothing\n");
            return 1;
        }
        if (view->isPlatformTypeSupported(kPlatformTypeNSView) != kResultTrue) {
            std::fprintf(stderr, "FAIL: editor doesn't support NSView\n");
            return 1;
        }
        ViewRect r;
        view->getSize(&r);
        NSRect frame = NSMakeRect(0, 0, r.getWidth(), r.getHeight());
        NSWindow* win = [[NSWindow alloc] initWithContentRect:frame
                                                    styleMask:NSWindowStyleMaskBorderless
                                                      backing:NSBackingStoreBuffered
                                                        defer:NO];
        if (view->attached((__bridge void*)win.contentView, kPlatformTypeNSView) != kResultOk) {
            std::fprintf(stderr, "FAIL: editor didn't attach (bad .uidesc?)\n");
            return 1;
        }
        // Like a host: after attaching, tell the view its size.
        ViewRect want(0, 0, (int32)frame.size.width, (int32)frame.size.height);
        if (view->onSize(&want) != kResultTrue) {
            std::fprintf(stderr, "FAIL: editor rejected its own size\n");
            return 1;
        }
        view->getSize(&r);
        // ...then switch to Out 2 while it's open, like clicking the selector: the snapshot
        // must show Out 2's settings (Upper, Chord, 1/8, 30 ms, 1:2, 40%, 12 steps).
        set("edit.part", 0, 1);
        // Let VSTGUI finish setting up and draw once.
        [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.5]];

        NSView* content = win.contentView;
        view->getSize(&r);
        if (r.getWidth() <= 0 || r.getHeight() <= 0) {
            std::fprintf(stderr, "FAIL: editor has no size after attaching\n");
            return 1;
        }
        NSBitmapImageRep* rep = [content bitmapImageRepForCachingDisplayInRect:content.bounds];
        [content cacheDisplayInRect:content.bounds toBitmapImageRep:rep];
        NSData* png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
        bool saved = [png writeToFile:[NSString stringWithUTF8String:argv[2]] atomically:YES];

        // "Export for board": the plug-in wrote its .syx on open (MR_VST3_EXPORT_PATH, set
        // here): settings, then 8 outs' patterns, readable the way the board reads them.
        bool exported = false;
        if (FILE* f = std::fopen(exportPath.c_str(), "rb")) {
            std::vector<uint8_t> syx(64 * 1024);
            syx.resize(std::fread(syx.data(), 1, syx.size(), f));
            std::fclose(f);
            std::vector<std::vector<uint8_t>> msgs;
            for (size_t i = 0; i < syx.size(); i++) {
                if (syx[i] == 0xF0) msgs.emplace_back();
                if (!msgs.empty()) msgs.back().push_back(syx[i]);
            }
            app_config_t cfg {};
            param_default_config(&cfg);
            int patternMsgs = 0, outsWithTrigs = 0;
            for (size_t m = 0; m < msgs.size(); m++) {
                uint8_t port, chunk, count, data[SETTINGS_PATTERN_CHUNK];
                size_t n = 0;
                if (settings_pattern_chunk(msgs[m].data(), msgs[m].size(), &port, &chunk, &count, data, &n)) {
                    patternMsgs++;
                    chord_pattern_t pat;
                    if (count == 1 && settings_read_pattern(&pat, data, n))
                        for (const chord_pat_step_t& st : pat.steps) {
                            if (st.flags & CHORD_PAT_TRIG) {
                                outsWithTrigs++;
                                break;
                            }
                        }
                }
            }
            // settings (chunked, plan/04) first, then every part's pattern
            exported = !msgs.empty() && settings_from_sysex(&cfg, syx.data(), syx.size()) &&
                       cfg.chord.mode == CHORD_MODE_DIATONIC && cfg.chord.key == 7 &&
                       cfg.chord.parts[1].rhythm == CHORD_RHYTHM_CHORD && cfg.dest_count == 5 &&
                       cfg.dest[1].part == 1 && cfg.dest[1].port == 1 && cfg.dest[1].channel == 1 &&
                       cfg.dest[3].port == 8 && cfg.dest[3].channel == 9 && cfg.dest[3].octave == -2 &&
                       patternMsgs >= PARAM_PARTS && outsWithTrigs == 3;
        }
        if (!exported) {
            std::fprintf(stderr, "FAIL: Export for board: %s missing or wrong\n", exportPath.c_str());
            return 1;
        }

        view->removed();
        view = nullptr;
        controller = nullptr;
        component = nullptr;
        provider = nullptr;

        std::printf("editor %dx%d attached; snapshot %s: %s\n", r.getWidth(), r.getHeight(),
                    saved ? "saved" : "NOT saved", argv[2]);
        return saved ? 0 : 1;
    }
}
