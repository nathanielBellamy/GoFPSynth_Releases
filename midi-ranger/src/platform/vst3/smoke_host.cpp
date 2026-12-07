//------------------------------------------------------------------------------
// smoke_host.cpp - Loads the built midi-ranger.vst3 like a DAW would, plays a
// note into it, and checks the chord that comes out on channels 1 and 2.
//
// This is the end-to-end check of the real binary (factory, buses, event
// conversion, block processing). Runs as a ctest in the vst3-* presets:
//     ctest --preset vst3-debug
//------------------------------------------------------------------------------
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstmidicontrollers.h"
#include "public.sdk/source/common/memorystream.h"
#include "public.sdk/source/vst/hosting/eventlist.h"
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/parameterchanges.h"
#include "public.sdk/source/vst/hosting/plugprovider.h"
#include "public.sdk/source/vst/hosting/processdata.h"

extern "C" {
#include "params.h"
}

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace {

// Parameters by their table key (src/core/params.c), never by number: IDs move when
// the table changes shape (e.g. 7 -> 8 outs).
ParamID pid(const char* key)
{
    const param_desc_t* d = param_by_key(key);
    if (!d) {
        std::fprintf(stderr, "FAIL: no parameter \"%s\"\n", key);
        std::exit(1);
    }
    return d->id;
}

constexpr int32 kBlock = 512;
// Rhythm list in mr_vst3.cpp: Hold, Arp up, Arp down, Arp up-down, Chord, Ensemble, Echo,
// Arp as played, Arp random, Sequence.
double rhythm(int index) { return index / (double)(param_by_key("part.rhythm")->count - 1); }
enum { kHold, kArpUp, kArpDown, kArpUpDown, kChord, kEnsemble, kEcho };
constexpr double kRate = 48000.0;

struct OutEvent {
    int64 at;
    bool on;
    int16 channel, pitch;
};

int failures = 0;

void check(bool ok, const char* what)
{
    std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) failures++;
}

Event note(bool on, int16 pitch, int32 offset)
{
    Event e {};
    e.sampleOffset = offset;
    e.flags = Event::kIsLive;
    if (on) {
        e.type = Event::kNoteOnEvent;
        e.noteOn = {0, pitch, 0.f, 100 / 127.f, 0, -1};
    } else {
        e.type = Event::kNoteOffEvent;
        e.noteOff = {0, pitch, 0.f, -1, 0.f};
    }
    return e;
}

int count(const std::vector<OutEvent>& v, bool on, int16 ch)
{
    int n = 0;
    for (auto& e : v) n += (e.on == on && e.channel == ch);
    return n;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s path/to/midi-ranger.vst3\n", argv[0]);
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
        std::printf("class: %s [%s]\n", info.name().c_str(), info.category().c_str());
        if (info.category() == kVstAudioEffectClass) {
            provider = owned(new PlugProvider(factory, info, true));
            break;
        }
    }
    // getComponent() creates and initializes the plug-in (lazily) and addRefs it.
    IPtr<IComponent> component = provider ? owned(provider->getComponent()) : nullptr;
    if (!component) {
        std::fprintf(stderr, "couldn't create the audio effect in %s\n", argv[1]);
        return 1;
    }
    FUnknownPtr<IAudioProcessor> processor(component);

    ProcessSetup setup {kRealtime, kSample32, kBlock, kRate};
    processor->setupProcessing(setup);
    component->setActive(true);
    processor->setProcessing(true);

    HostProcessData data;
    data.prepare(*component, kBlock, kSample32);
    // A playing host at 100 BPM, like Reaper sends every block.
    ProcessContext context {};
    context.state = ProcessContext::kPlaying | ProcessContext::kTempoValid |
                    ProcessContext::kProjectTimeMusicValid;
    context.sampleRate = kRate;
    context.tempo = 100.0;
    data.processContext = &context;
    data.numSamples = kBlock;
    EventList in(64), out(512);
    data.inputEvents = &in;
    data.outputEvents = &out;

    std::vector<OutEvent> got;
    struct CcOut {
        int64 at;
        int channel, control, value, value2;
    };
    std::vector<CcOut> ccs;
    auto run_blocks = [&](int n, int64& pos) {
        for (int b = 0; b < n; b++) {
            out.clear();
            context.projectTimeMusic = (double)pos / kRate * context.tempo / 60.0;
            processor->process(data);
            in.clear();
            for (int32 i = 0; i < out.getEventCount(); i++) {
                Event e {};
                out.getEvent(i, e);
                if (e.type == Event::kNoteOnEvent)
                    got.push_back({pos + e.sampleOffset, true, e.noteOn.channel, e.noteOn.pitch});
                else if (e.type == Event::kNoteOffEvent)
                    got.push_back({pos + e.sampleOffset, false, e.noteOff.channel, e.noteOff.pitch});
                else if (e.type == Event::kLegacyMIDICCOutEvent)
                    ccs.push_back({pos + e.sampleOffset, e.midiCCOut.channel, e.midiCCOut.controlNumber,
                                   (uint8)e.midiCCOut.value, (uint8)e.midiCCOut.value2});
            }
            pos += kBlock;
        }
    };

    std::printf("midi-ranger.vst3 smoke test (48 kHz, %d-sample blocks)\n", kBlock);
    int64 pos = 0;

    // C3 down at sample 100 (ms 2). Default: chords on, 15 ms settle, out 1 -> ch 1, out 2 -> ch 2.
    Event on = note(true, 48, 100);
    in.addEvent(on);
    run_blocks(10, pos); // ~107 ms

    check(count(got, true, 0) == 3, "C major (3 note-ons) on channel 1");
    check(count(got, true, 1) == 3, "C major (3 note-ons) on channel 2");
    bool pitches = true, timing = true;
    for (auto& e : got) {
        pitches &= (e.pitch == 48 || e.pitch == 52 || e.pitch == 55);
        timing &= (e.at == 100 + 15 * 48); // exactly 15 ms after the key (sample-accurate)
    }
    check(pitches, "pitches are C3 E3 G3");
    check(timing, "chord lands exactly 15 ms after the key, at sample 820");

    // Release: everything turns off immediately.
    got.clear();
    Event off = note(false, 48, 7);
    in.addEvent(off);
    run_blocks(2, pos);
    check(count(got, false, 0) == 3 && count(got, false, 1) == 3, "release: 6 note-offs");
    check(count(got, true, 0) + count(got, true, 1) == 0, "release: no stray note-ons");

    // Deactivating with a chord held must not strand notes: note-offs on resume.
    got.clear();
    Event on2 = note(true, 50, 0);
    in.addEvent(on2);
    run_blocks(4, pos);
    processor->setProcessing(false);
    component->setActive(false);
    component->setActive(true);
    processor->setProcessing(true);
    int ons = count(got, true, 0) + count(got, true, 1);
    got.clear();
    run_blocks(1, pos);
    check(ons == 6 && count(got, false, 0) + count(got, false, 1) == 6,
          "deactivate mid-chord: all 6 notes released on resume");

    // Parts (M2) through real parameter changes: out 1 = bass an octave down,
    // out 2 = upper tones. Normalization mirrors mr_vst3.cpp: roles list has
    // 7 entries (index 1 = Bass, 2 = Upper), octave is -3..+3.
    const ParamID kPartRole0 = pid("part.plays"), kPartOctave0 = pid("part.octave");
    ParameterChanges params(8);
    auto set = [&](ParamID id, ParamValue v) {
        int32 qi = 0, pi = 0;
        if (IParamValueQueue* q = params.addParameterData(id, qi)) q->addPoint(0, v, pi);
    };
    set(kPartRole0 + 0, 1.0 / 21.0);   // out 1: Bass (root)
    set(kPartOctave0 + 0, 2.0 / 6.0);  // out 1: octave -1
    set(kPartRole0 + 1, 2.0 / 21.0);   // out 2: Upper (no root)
    data.inputParameterChanges = &params;
    got.clear();
    Event on3 = note(true, 48, 0);
    in.addEvent(on3);
    run_blocks(1, pos);
    data.inputParameterChanges = nullptr;
    run_blocks(3, pos);
    bool bass_ok = count(got, true, 0) == 1 && got.size() == 3;
    for (auto& e : got) {
        if (e.channel == 0) bass_ok &= e.pitch == 36;
        if (e.channel == 1) bass_ok &= (e.pitch == 52 || e.pitch == 55);
    }
    check(bass_ok, "parts: out 1 plays bass C2 on ch 1, out 2 plays E3 G3 on ch 2");

    // Arp (M4): out 1 (bass C2) -> Arp up at 1/16, synced to the host at 100 BPM:
    // a step is 0.15 s = 7200 samples, on the host's grid.
    Event off3 = note(false, 48, 0);
    in.addEvent(off3);
    run_blocks(1, pos);
    const ParamID kPartRhythm0 = pid("part.rhythm");
    params.clearQueue();
    set(kPartRhythm0 + 0, rhythm(kArpUp)); // out 1
    data.inputParameterChanges = &params;
    got.clear();
    Event on4 = note(true, 48, 0);
    in.addEvent(on4);
    run_blocks(1, pos);
    data.inputParameterChanges = nullptr;
    run_blocks(80, pos); // ~0.85 s
    std::vector<int64> steps;
    for (auto& e : got)
        if (e.on && e.channel == 0) steps.push_back(e.at);
    if (std::getenv("MR_SMOKE_VERBOSE"))
        for (auto t : steps) std::printf("    step at %lld (%%7200 = %lld)\n", (long long)t, (long long)(t % 7200));
    // On the grid to within 1 sample: the core counts whole µs, a sample is 20.8 µs,
    // so a step can round onto the next sample. No drift: every step is checked
    // against the grid itself, not the previous step.
    bool grid = steps.size() >= 5;
    for (size_t k = 1; k < steps.size(); k++) grid &= (steps[k] % 7200 <= 1);
    check(grid, "arp: out 1 steps on the host's 1/16 grid (7200 samples), within 1 sample, no drift");
    bool held = count(got, true, 1) == 2; // out 2 still holds E3 G3 (struck once)
    check(held, "arp: out 2 keeps holding its notes");
    Event off4 = note(false, 48, 0);
    in.addEvent(off4);
    run_blocks(2, pos);
    int on_total = 0, off_total = 0;
    for (auto& e : got) (e.on ? on_total : off_total)++;
    check(on_total == off_total, "arp: every note-on got its note-off after release");

    // Ensemble (M5): outs 1 and 2 join; round-robin deals Up over C E G alternately.
    // Each plays in its own register: out 1 is still an octave down (from the parts test).
    params.clearQueue();
    set(kPartRhythm0 + 0, rhythm(kEnsemble));
    set(kPartRhythm0 + 1, rhythm(kEnsemble));
    data.inputParameterChanges = &params;
    got.clear();
    Event on5 = note(true, 48, 0);
    in.addEvent(on5);
    run_blocks(1, pos);
    data.inputParameterChanges = nullptr;
    run_blocks(60, pos);
    std::vector<OutEvent> ensOns;
    for (auto& e : got)
        if (e.on) ensOns.push_back(e);
    bool ens = ensOns.size() >= 4 && ensOns[0].channel == 0 && ensOns[0].pitch == 36 && ensOns[1].channel == 1 &&
               ensOns[1].pitch == 52 && ensOns[2].channel == 0 && ensOns[2].pitch == 43 && ensOns[3].channel == 1 &&
               ensOns[3].pitch == 48;
    for (size_t k = 1; k < ensOns.size(); k++) ens &= (ensOns[k].at % 7200 <= 1);
    check(ens, "ensemble: C2 (out 1), E3 (out 2), G2 (out 1), C3 (out 2)... on the 1/16 grid");
    Event off5 = note(false, 48, 0);
    in.addEvent(off5);
    run_blocks(2, pos);
    on_total = off_total = 0;
    for (auto& e : got) (e.on ? on_total : off_total)++;
    check(on_total == off_total, "ensemble: every note-on got its note-off after release");

    // Echo (M5 canon): out 2 replays out 1 a quarter note later (100 BPM: 0.6 s = 28800
    // samples), 12 semitones up. Out 1 is still bass, an octave down: C2 -> echo C3.
    const ParamID kPartFollow0 = pid("part.follow"), kPartShift0 = pid("part.shift");
    params.clearQueue();
    set(kPartRhythm0 + 0, rhythm(kArpUp));
    set(kPartRhythm0 + 1, rhythm(kEcho));
    set(kPartFollow0 + 1, 0.0); // follows Out 1
    set(kPartShift0 + 1, 1.0);  // +12
    data.inputParameterChanges = &params;
    got.clear();
    Event on6 = note(true, 48, 0);
    in.addEvent(on6);
    run_blocks(1, pos);
    data.inputParameterChanges = nullptr;
    run_blocks(80, pos);
    std::vector<OutEvent> lead, echo;
    for (auto& e : got)
        if (e.on) (e.channel == 0 ? lead : echo).push_back(e);
    if (std::getenv("MR_SMOKE_VERBOSE")) {
        for (auto& e : lead) std::printf("    lead %lld pitch %d\n", (long long)e.at, e.pitch);
        for (auto& e : echo) std::printf("    echo %lld pitch %d ch %d\n", (long long)e.at, e.pitch, e.channel);
    }
    bool canon = lead.size() >= 4 && echo.size() >= 2;
    for (size_t k = 0; k < echo.size() && k < lead.size(); k++) {
        canon &= echo[k].pitch == lead[k].pitch + 12;
        canon &= std::llabs(echo[k].at - (lead[k].at + 28800)) <= 1;
    }
    check(canon, "echo: out 2 replays out 1 a quarter note later, an octave up");
    Event off6 = note(false, 48, 0);
    in.addEvent(off6);
    run_blocks(70, pos); // the echo's tail
    on_total = off_total = 0;
    for (auto& e : got) (e.on ? on_total : off_total)++;
    check(on_total == off_total, "echo: every note-on got its note-off, tail included");

    // CC + pitch bend (step 7): the host asks IMidiMapping which parameter stands for
    // (channel 1, CC 1) and (channel 1, pitch bend), then sends changes to it. They must come
    // out as MIDI on every output channel (ch 1 and ch 2), at their sample offsets.
    {
        FUnknownPtr<IMidiMapping> mapping(component);
        ParamID modId = 0, bendId = 0;
        bool mapped = mapping && mapping->getMidiControllerAssignment(0, 0, 1, modId) == kResultTrue &&
                      mapping->getMidiControllerAssignment(0, 0, kPitchBend, bendId) == kResultTrue;
        check(mapped && modId != bendId, "MIDI mapping: CC 1 and pitch bend map to parameters");
        params.clearQueue();
        int32 qi = 0, pi = 0;
        if (IParamValueQueue* q = params.addParameterData(modId, qi)) q->addPoint(40, 1.0, pi);
        if (IParamValueQueue* q = params.addParameterData(bendId, qi)) {
            q->addPoint(100, 0.75, pi); // bend up: 0.75 * 16383 = 12287 = MSB 95, LSB 127
            q->addPoint(300, 0.5, pi);  // back to centre (8192 = MSB 64, LSB 0)
        }
        data.inputParameterChanges = &params;
        ccs.clear();
        int64 blockStart = pos;
        run_blocks(1, pos);
        data.inputParameterChanges = nullptr;
        auto has = [&](int ch, int ctl, int v, int v2, int64 at) {
            for (auto& c : ccs)
                if (c.channel == ch && c.control == ctl && c.value == v && c.value2 == v2 &&
                    c.at == blockStart + at)
                    return true;
            return false;
        };
        check(has(0, 1, 127, 0, 40) && has(1, 1, 127, 0, 40), "CC 1 (mod wheel) reaches both outs");
        check(has(0, kPitchBend, 127, 95, 100) && has(1, kPitchBend, 127, 95, 100) &&
                  has(0, kPitchBend, 0, 64, 300) && has(1, kPitchBend, 0, 64, 300),
              "pitch bend reaches both outs, every point, at its sample");
    }

    // Fingered mode (M6) via parameters: out 1 back to a held full chord, then an
    // inverted C (E3 G3 C4) must be recognised as C: C3 E3 G3 on ch 1.
    {
        const ParamID kChordMode = pid("detect.mode");
        params.clearQueue();
        set(kChordMode, 1.0 / 3.0);          // "Fingered" (2nd of 4)
        set(kPartRole0 + 0, 0.0);            // Full chord
        set(kPartOctave0 + 0, 0.5);          // octave 0
        set(kPartRhythm0 + 0, rhythm(kHold));
        data.inputParameterChanges = &params;
        run_blocks(1, pos);
        data.inputParameterChanges = nullptr;
        got.clear();
        Event a = note(true, 52, 0), b = note(true, 55, 0), c = note(true, 60, 0);
        in.addEvent(a);
        in.addEvent(b);
        in.addEvent(c);
        run_blocks(4, pos);
        std::vector<int> pitches;
        for (auto& e : got)
            if (e.on && e.channel == 0) pitches.push_back(e.pitch);
        std::sort(pitches.begin(), pitches.end());
        check(pitches == std::vector<int>({48, 52, 55}), "fingered: E3 G3 C4 is recognised as C (C3 E3 G3)");
        Event ra = note(false, 52, 0), rb = note(false, 55, 0), rc = note(false, 60, 0);
        in.addEvent(ra);
        in.addEvent(rb);
        in.addEvent(rc);
        run_blocks(2, pos);
    }

    // Chord memory is saved with the project: capture a fifth, save, capture something
    // else, load: one key plays a fifth again.
    {
        const ParamID kChordMode = pid("detect.mode");
        params.clearQueue();
        set(kChordMode, 1.0); // "Memory" (last of 4)
        data.inputParameterChanges = &params;
        run_blocks(1, pos);
        data.inputParameterChanges = nullptr;
        auto chordOf = [&](std::initializer_list<int16> keys) {
            got.clear();
            for (int16 k : keys) {
                Event e = note(true, k, 0);
                in.addEvent(e);
            }
            run_blocks(4, pos);
            for (int16 k : keys) {
                Event e = note(false, k, 0);
                in.addEvent(e);
            }
            std::vector<int> p;
            for (auto& e : got)
                if (e.on && e.channel == 0) p.push_back(e.pitch);
            run_blocks(2, pos);
            std::sort(p.begin(), p.end());
            return p;
        };
        chordOf({48, 55}); // capture C + G
        MemoryStream blob;
        bool saved = component->getState(&blob) == kResultOk;
        chordOf({50, 53, 57}); // capture D minor instead
        blob.seek(0, IBStream::kIBSeekSet, nullptr);
        bool loaded = component->setState(&blob) == kResultOk;
        run_blocks(1, pos); // applied on the next block
        auto e = chordOf({52});
        check(saved && loaded && e == std::vector<int>({52, 59}),
              "chord memory: saved with the project, restored on load (E -> E + B)");
    }

    // Save -> load round trip. The settings above reached the plug-in only through
    // process() (like automation); the saved state must still have them.
    {
        FUnknownPtr<IEditController> edit(component);
        MemoryStream blob;
        bool saved = component->getState(&blob) == kResultOk;
        if (edit) edit->setParamNormalized(kPartRhythm0 + 1, 0.0);
        blob.seek(0, IBStream::kIBSeekSet, nullptr);
        bool loaded = component->setState(&blob) == kResultOk;
        double after = edit ? edit->getParamNormalized(kPartRhythm0 + 1) : -1;
        check(saved && loaded && std::abs(after - rhythm(kEcho)) < 1e-9,
              "state: save -> load keeps settings that arrived via process()");
    }

    // Patterns (M13, state v7+): a project's patterns load, reach the processor, and
    // come back in the next save byte for byte.
    {
        MemoryStream blob;
        component->getState(&blob);
        std::vector<char> b((size_t)blob.getSize());
        std::memcpy(b.data(), blob.getData(), b.size());
        int32 version = 0, count = 0;
        std::memcpy(&version, &b[0], 4);
        std::memcpy(&count, &b[4], 4);
        size_t at = 8 + 8 * (size_t)count + 8; // after params + chord memory
        b.resize(at);
        const int32 outs = PARAM_PARTS;
        b.insert(b.end(), (const char*)&outs, (const char*)&outs + 4);
        std::vector<char> pats;
        for (int o = 0; o < outs; o++) {
            std::vector<uint8_t> pat = {'M', 'P', 1};
            if (o == 1) pat.insert(pat.end(), {5, 7, 1, 90, (uint8_t)-20, 0, 0x40, 0x01, 0}); /* step 5 */
            int32 n = (int32)pat.size();
            pats.insert(pats.end(), (const char*)&n, (const char*)&n + 4);
            pats.insert(pats.end(), pat.begin(), pat.end());
        }
        b.insert(b.end(), pats.begin(), pats.end());
        // v12: destinations (plan/04): part 1 -> Out 1 ch 1, part 2 -> Out 1 ch 2 and Out 3 ch 5 +1 oct
        std::vector<char> dtail;
        int32 dn = 3;
        dtail.insert(dtail.end(), (const char*)&dn, (const char*)&dn + 4);
        const int8_t entries[] = {0, 1, 0, 0, 1, 1, 1, 0, 1, 3, 4, 1};
        dtail.insert(dtail.end(), (const char*)entries, (const char*)entries + sizeof entries);
        b.insert(b.end(), dtail.begin(), dtail.end());
        MemoryStream load;
        int32 w = 0;
        load.write(b.data(), (int32)b.size(), &w);
        load.seek(0, IBStream::kIBSeekSet, nullptr);
        bool loaded = component->setState(&load) == kResultOk;
        run_blocks(2, pos);
        MemoryStream again;
        component->getState(&again);
        std::vector<char> c((size_t)again.getSize());
        std::memcpy(c.data(), again.getData(), c.size());
        bool same = version >= 12 && c.size() >= b.size() && std::memcmp(&c[at + 4], pats.data(), pats.size()) == 0;
        check(loaded && same, "patterns: saved with the project (v7), restored on load");
        size_t dpos = at + 4 + pats.size();
        bool dsame = c.size() >= dpos + dtail.size() && std::memcmp(&c[dpos], dtail.data(), dtail.size()) == 0;
        check(loaded && dsame, "destinations: saved with the project (v12), restored on load");
    }

    // Scenes (v14): CC 48 maps to scene.xfade; Scene A (octave 0) and Scene B (octave +1) crossfade
    // and survive save -> load.
    {
        FUnknownPtr<IMidiMapping> mapping(component);
        ParamID xfId = 0;
        check(mapping && mapping->getMidiControllerAssignment(0, 0, 48, xfId) == kResultTrue &&
                  xfId == pid("scene.xfade"),
              "scenes: MIDI CC 48 maps to scene.xfade");

        const ParamID kEdit = pid("scene.edit"), kSA = pid("scene.a"), kSB = pid("scene.b"), kXF = pid("scene.xfade");
        params.clearQueue();
        set(kSA, 0.0);               // Scene A = slot 1
        set(kSB, 1.0 / 15.0);        // Scene B = slot 2
        set(kEdit, 0.0);             // Edit A
        set(kPartOctave0 + 0, 0.5);  // Scene A part 1 octave = 0
        set(kPartRhythm0 + 0, rhythm(kHold));
        set(pid("detect.mode"), 0.0); // Casio
        set(kXF, 0.0);
        data.inputParameterChanges = &params;
        run_blocks(1, pos);

        // Edit Scene B: part 1 octave +1
        params.clearQueue();
        set(kEdit, 1.0);
        set(kPartOctave0 + 0, 4.0 / 6.0); // +1 octave
        set(kPartRhythm0 + 0, rhythm(kHold));
        set(pid("detect.mode"), 0.0);
        data.inputParameterChanges = &params;
        run_blocks(1, pos);

        // Save both scenes, switch xfade to 100% B, play C3 -> must hear C4 E4 G4 (60, 64, 67).
        MemoryStream scBlob;
        bool scSaved = component->getState(&scBlob) == kResultOk;
        params.clearQueue();
        set(kXF, 1.0);
        data.inputParameterChanges = &params;
        run_blocks(1, pos);
        data.inputParameterChanges = nullptr;

        got.clear();
        Event onB = note(true, 48, 0);
        in.addEvent(onB);
        run_blocks(4, pos);
        Event offB = note(false, 48, 0);
        in.addEvent(offB);
        run_blocks(2, pos);
        std::vector<int> pB;
        for (auto& e : got)
            if (e.on && e.channel == 0) pB.push_back(e.pitch);
        std::sort(pB.begin(), pB.end());
        check(pB == std::vector<int>({60, 64, 67}), "scenes: xfade=100% plays Scene B (+1 oct: C4 E4 G4)");

        // Reload saved state (xfade=0, Scene A octave 0, Scene B octave +1) and verify Scene A plays C3 E3 G3.
        scBlob.seek(0, IBStream::kIBSeekSet, nullptr);
        bool scLoaded = component->setState(&scBlob) == kResultOk;
        run_blocks(1, pos);
        got.clear();
        Event onA = note(true, 48, 0);
        in.addEvent(onA);
        run_blocks(4, pos);
        Event offA = note(false, 48, 0);
        in.addEvent(offA);
        run_blocks(2, pos);
        std::vector<int> pA;
        for (auto& e : got)
            if (e.on && e.channel == 0) pA.push_back(e.pitch);
        std::sort(pA.begin(), pA.end());
        check(scSaved && scLoaded && pA == std::vector<int>({48, 52, 55}),
              "scenes: v14 save -> load restores Scene A (C3 E3 G3) and Scene B");
    }

    processor->setProcessing(false);
    component->setActive(false);
    data.unprepare();
    provider = nullptr;

    std::printf("%s (%d failure%s)\n", failures ? "FAILED" : "passed", failures,
                failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
