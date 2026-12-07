//------------------------------------------------------------------------------
// gf_plugin.h - Any family synth as a VST3 instrument (plan S5), written once.
//
// A synth supplies a SynthInfo (its engine, name, factory patches, engine extras and its
// editor); this shell does the rest: parameters from the param tables (engine, host and
// midi-ranger's), MIDI in (notes + controllers through IMidiMapping), sample-accurate rendering
// through gf_host (common/host), state, SysEx preset export / import, and what editors need
// (meters, scope samples, the chord, midi-ranger's panel and destinations).
//
// Parameter IDs (VST3): engine table id (an engine ID >= kHost0 sits at kEngineHi0 - kHost0 + id:
// engineVst()), host table kHost0 + id, midi-ranger kRanger0 + id, hidden MIDI controllers
// kMidi0 + channel * kMidiCtrls + controller (never saved). Fuzz Buck and Gnomerheim stay below
// 2000; Formula Drum's voices go past it.
//
// An engine with a sequencer (engine->command) also has data that isn't parameters (patterns):
// the shell keeps a copy for the UI (SynthInfo.data*, the same pure functions the engine uses),
// sends edits to the audio thread as commands, takes the engine's own edits (live recording) back,
// and saves the copy with the project.
//
// Threading (as in midi-ranger's shell): gf_host / engine / mr_plugin calls happen on the audio
// thread inside process(); setState only stores; the UI reads atomics and snapshots.
//
// Include this before any other SDK header (vstsinglecomponenteffect.h renames
// setState/getState with a macro).
//------------------------------------------------------------------------------
#pragma once

#include "public.sdk/source/vst/vstsinglecomponenteffect.h"

#include <array>
#include <atomic>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "pluginterfaces/vst/ivstmidicontrollers.h"

extern "C" {
#include "gf_host.h"
#include "gf_midi.h"
#include "gf_mod.h"
#include "gf_preset.h"
#include "gf_scene_host.h"
#include "panel.h"
#include "settings.h"
}

namespace gf {

using namespace Steinberg;
using namespace Steinberg::Vst;

constexpr ParamID kEngine0 = 0, kHost0 = 2000, kRanger0 = 3000, kMidi0 = 5000, kEngineHi0 = 10000;
constexpr int kMidiCtrls = kCtrlProgramChange + 1; // CC 0-127, aftertouch, pitch bend, program
constexpr ParamID kMidiEnd = kMidi0 + 16 * kMidiCtrls;
constexpr int kStored = (int)kMidi0; // IDs below this are settings (saved); and kEngineHi0 on
static_assert(kMidiEnd <= kEngineHi0, "MIDI controllers overlap the engine's high IDs");
// An engine table ID -> its VST3 ID.
constexpr ParamID engineVst(uint32_t id) { return id < kHost0 ? kEngine0 + id : kEngineHi0 - kHost0 + id; }
// A VST3 ID -> the engine table ID, if it's one of the engine's.
constexpr bool vstEngine(ParamID v, uint16_t& id)
{
    if (v < kHost0) return id = (uint16_t)v, true;
    if (v >= kEngineHi0 && v - kEngineHi0 + kHost0 < 65536) return id = (uint16_t)(v - kEngineHi0 + kHost0), true;
    return false;
}
constexpr int kParts = GF_PARTS;
constexpr int kScopeLen = 8192;     // samples per channel the scope can look back

class SynthPlugin;
class EditorBase;

struct SynthInfo {
    const synth_engine_t* engine;
    const char* name;   // "Fuzz Buck"
    const char* syxName; // default export file name, "fuzz-buck.syx"
    // Factory patches: names, and the values of one (gf_param, plain) for a part.
    int patchCount;
    const char* const* patchNames;
    void (*patchValues)(uint8_t index, void (*set)(void* ctx, const struct gf_param* p, float plain), void* ctx);
    // The engine's own data (Fuzz Buck: its key map), on the engine state. Optional.
    size_t (*extraWrite)(void* st, uint8_t* buf, size_t cap);
    bool (*extraRead)(void* st, const uint8_t* buf, size_t len);
    // The editor (UI thread).
    IPlugView* (*createEditor)(SynthPlugin* plugin);
    // Initial values that differ from the tables' defaults (key, instance, plain). Optional.
    void (*initialValues)(SynthPlugin* plugin);
    // Sequencer data (engine->command): the UI's copy. Optional (dataSize 0: none).
    size_t dataSize = 0;
    void (*dataInit)(void* data) = nullptr;
    void (*dataCommand)(void* data, const uint8_t* cmd) = nullptr; // the engine's own rules
    size_t (*dataWrite)(const void* data, uint8_t* buf, size_t cap) = nullptr; // 0: didn't fit
    bool (*dataRead)(void* data, const uint8_t* buf, size_t len) = nullptr;
    void (*dataLoad)(void* st, const void* data) = nullptr; // audio thread: the engine takes it all
    // engine->status_ex: how many floats, and how many of the first are peaks (held until read).
    int statusExCount = 0, statusExPeaks = 0;
    // midi-ranger as the synth's arpeggiator. false (Formula Drum): no arp: midi-ranger's settings,
    // "ranger.on", its patterns and SysEx records aren't exposed, saved or applied; it still keeps
    // time (the host's tempo and position -> engine clock) and the MIDI outputs are plain "MIDI Out n".
    bool ranger = true;
    // Scene crossfade mode: false = dual-engine voice stealing (Fuzz Buck, Gnomerheim);
    // true = single-engine Octatrack-style continuous parameter morphing (Formula Drum).
    bool sceneMorph = false;
};

// The audio thread's latest outputs, for the UI.
struct Meters {
    std::array<std::atomic<float>, kParts> partPeak {};
    std::array<std::atomic<int>, kParts> partVoices {};
    std::array<std::atomic<float>, 2> outPeak {};
    std::atomic<int> chainsUsed {0}, chainsTotal {0};
    std::atomic<uint32_t> midiIn {0}, clips {0}, steals {0};
    std::atomic<uint64_t> harmony {0};
    std::atomic<int> lastNote {-1}; // the last note-on in (key maps: "lock this key")
    // engine->status_ex, as SynthInfo describes it (peaks: exchange(0) when read)
    std::array<std::atomic<float>, 1024> ex {};
};

// A single-producer, single-consumer queue of engine commands (lock-free).
template <size_t N> struct CmdQueue {
    std::array<std::array<uint8_t, GF_ENGINE_CMD>, N> buf {};
    std::atomic<uint32_t> head {0}, tail {0}; // head: next write, tail: next read
    bool push(const uint8_t* c)
    {
        uint32_t h = head.load(std::memory_order_relaxed);
        if (h - tail.load(std::memory_order_acquire) >= N) return false;
        std::memcpy(buf[h % N].data(), c, GF_ENGINE_CMD);
        head.store(h + 1, std::memory_order_release);
        return true;
    }
    bool pop(uint8_t* c)
    {
        uint32_t t = tail.load(std::memory_order_relaxed);
        if (t == head.load(std::memory_order_acquire)) return false;
        std::memcpy(c, buf[t % N].data(), GF_ENGINE_CMD);
        tail.store(t + 1, std::memory_order_release);
        return true;
    }
};

class SynthPlugin : public SingleComponentEffect, public IMidiMapping
{
public:
    explicit SynthPlugin(const SynthInfo* info);
    ~SynthPlugin() override;

    OBJ_METHODS(SynthPlugin, SingleComponentEffect)
    REFCOUNT_METHODS(SingleComponentEffect)
    tresult PLUGIN_API queryInterface(const TUID _iid, void** obj) SMTG_OVERRIDE;
    tresult PLUGIN_API getMidiControllerAssignment(int32 busIndex, int16 channel, CtrlNumber ctrl,
                                                   ParamID& id) SMTG_OVERRIDE;

    tresult PLUGIN_API initialize(FUnknown* context) SMTG_OVERRIDE;
    IPlugView* PLUGIN_API createView(FIDString name) SMTG_OVERRIDE;
    tresult PLUGIN_API setParamNormalized(ParamID tag, ParamValue value) SMTG_OVERRIDE;
    tresult PLUGIN_API setupProcessing(ProcessSetup& setup) SMTG_OVERRIDE;
    tresult PLUGIN_API setActive(TBool state) SMTG_OVERRIDE;
    tresult PLUGIN_API canProcessSampleSize(int32 size) SMTG_OVERRIDE;
    tresult PLUGIN_API setBusArrangements(SpeakerArrangement* ins, int32 numIns, SpeakerArrangement* outs,
                                          int32 numOuts) SMTG_OVERRIDE;
    tresult PLUGIN_API process(ProcessData& data) SMTG_OVERRIDE;
    tresult PLUGIN_API setState(IBStream* state) SMTG_OVERRIDE;
    tresult PLUGIN_API getState(IBStream* state) SMTG_OVERRIDE;

    // ---- for editors (UI thread) ---------------------------------------------------------
    const SynthInfo& info() const { return *inf; }
    const gf_param_table_t* engineTable() const { return inf->engine->params; }
    // VST3 IDs by key (instance = part for per-part settings); 0xFFFFFFFF if unknown.
    ParamID engineId(const char* key, int inst = 0) const;
    ParamID hostId(const char* key, int inst = 0) const;
    ParamID rangerId(const char* key, int inst = 0) const;
    // What a parameter ID is: its gf descriptor (engine / host tables) or nullptr.
    const gf_param_t* gfParam(ParamID id, uint8_t* inst = nullptr) const;

    double uiNorm(ParamID id) { return getParamNormalized(id); }
    void uiEdit(ParamID id, double norm); // one gesture: begin, perform, end
    void uiBegin(ParamID id) { beginEdit(id); }
    void uiPerform(ParamID id, double norm);
    void uiEnd(ParamID id) { endEdit(id); }
    std::string paramText(ParamID id, double norm);
    std::string paramTitle(ParamID id);
    double defaultNorm(ParamID id);

    int selectedPart(); // host "edit.part", 0-based
    void selectPart(int part);
    int partOffset() const { return bankStart; } // the mixer's first strip (UI state)
    void setPartOffset(int first) { bankStart = first; }
    int drawerPage = 0; // UI state that survives closing the editor
    int modSlot = 0;    // the MOD page's slot: 0..3 the selected part's, 4..7 the master's
    int rangerPage = 0; // midi-ranger panel page shown
    int envPage = 0;    // which envelope the faders show

    void loadPatch(int part, int index); // factory patch -> the part's sound (host edits)
    int patchOf(int part);               // the part's "part.patch" value (-1: none)

    // The mixer: enable / mute / solo / solo safe (gf_mix.h's rules), as host edits. Bit p = Part p + 1.
    uint16_t mixMask(const char* key); // parts with this toggle on ("part.on", "part.solo"...)
    uint16_t soloMask() { return mixMask("part.solo"); }
    uint16_t enabledMask();        // parts enabled (an engine without "part.on": all)
    uint16_t audibleMask();        // parts heard
    void setMix(const char* key, int part, bool on);
    void soloExclusive(int part);  // solo only this part (already the only one: un-solo it)
    void toggleUnsolo();           // UNSOLO: solos off (remembered), or the remembered ones back
    uint16_t soloMemory() const { return lastSolo; } // what UNSOLO would bring back
    void toggleUnmute();           // UNMUTE: mutes off (remembered), or the remembered ones back
    uint16_t muteMemory() const { return lastMute; } // what UNMUTE would bring back

    Meters& meters() { return meter; }
    int scopeRead(float* l, float* r, int n) const; // the latest n samples, oldest first
    uint32_t sampleRate() const { return rate.load(std::memory_order_relaxed); } // the scope's
    size_t chordName(char* buf, size_t cap) const;

    // midi-ranger, for its panel and destinations
    mr_panel_host_t panelHost();
    const app_dest_t* destList(uint8_t& n) const
    {
        n = destCount;
        return dests.data();
    }
    // midi-ranger part -> (port, channel) on / off (UI thread). Port 1 = the synth.
    bool hasDest(int part, int port, int channel) const;
    void toggleDest(int part, int port, int channel);
    int partChannel(int part); // the synth part's MIDI channel, 0..15 (16 = off)

    // Presets / Scenes: the whole setup as SysEx (the synth's preset with midi-ranger's settings inside,
    // then midi-ranger's pattern messages; Formula Drum includes sequencer data).
    std::vector<uint8_t> exportSyx();
    bool importSyx(const std::vector<uint8_t>& bytes);
    void exportDialog(void* frame); // VSTGUI::CFrame*
    void importDialog(void* frame);

    // 16-slot global Scenes + A/B crossfader (UI thread).
    int sceneSlotA() const { return uiSceneA; }
    int sceneSlotB() const { return uiSceneB; }
    int sceneEditSide() const { return uiEditSide; }
    double sceneXfade() { return getParamNormalized(kSceneXfade); }
    bool sceneSlotUsed(int s) const { return s >= 0 && s < GF_SCENE_COUNT && uiSlots[(size_t)s].used; }
    void copyScene(int fromSide, int toSide);

    // The engine's own data (key map), UI side: edit a copy, hand it back (audio thread applies).
    const std::vector<uint8_t>& extraBlob() const { return extraUi; }
    void setExtra(const std::vector<uint8_t>& blob)
    {
        setPendingExtra(blob);
        setDirty(true);
    }

    void editorOpened(EditorBase* e) { openEditor = e; }
    void editorClosed(EditorBase* e)
    {
        if (openEditor == e) openEditor = nullptr;
    }

    // Initial values (SynthInfo.initialValues): a parameter's default, before the host loads anything.
    void setInitial(ParamID id, double norm);

    // Sequencer data (SynthInfo.data*), UI thread. data(): the UI's copy, up to date with what
    // the engine did itself (syncData() first); edit(): a command to the copy and the engine.
    const void* data() { return dataUi.empty() ? nullptr : dataUi.data(); }
    bool syncData(); // true if the engine changed anything
    void edit(const uint8_t* cmd);
    void editMany(const std::vector<std::array<uint8_t, GF_ENGINE_CMD>>& cmds); // one undo-able batch
    void setData(const void* data); // replace it all (a factory project, undo)
    // status_ex; past the peaks (playheads, the playing pattern...) as heard, once syncTimeline() runs.
    float ex(int i)
    {
        if (exShownValid && i >= inf->statusExPeaks && (size_t)(i - inf->statusExPeaks) < exShown.size())
            return exShown[(size_t)(i - inf->statusExPeaks)];
        return meter.ex[(size_t)i].load(std::memory_order_relaxed);
    }
    // UI thread, once per frame: the timeline values due by now. A host that renders ahead of what
    // you hear (REAPER's anticipative FX, ~200 ms) would otherwise light step 2 as step 1 sounds.
    // The lead comes from REAPER's GetPlayPosition (what you hear); other hosts: none.
    void syncTimeline();
    // A MIDI message from the editor (a pad auditions its sound), played at the next block.
    void playMidi(uint8_t status, uint8_t d1, uint8_t d2);
    // Editor state that survives closing the editor (a synth's own use: selected track, page...).
    std::array<int, 16> uiState {};
    float exPeak(int i) { return meter.ex[(size_t)i].exchange(0.f, std::memory_order_relaxed); }

private:
    struct PatternSnapshot {
        std::array<chord_pattern_t, kParts> pats {};
        std::atomic<uint32_t> seq {0};
        std::atomic_flag lock = ATOMIC_FLAG_INIT;
        bool tryWrite(const chord_pattern_t* const* src, bool wait);
        void read(std::array<chord_pattern_t, kParts>& out) const;
    };

    struct SceneSlot {
        std::vector<double> params;
        std::array<app_dest_t, APP_MAX_DESTS> dests {};
        uint8_t destCount = 0;
        std::array<chord_pattern_t, kParts> patterns {};
        std::vector<uint8_t> extra;
        std::vector<uint8_t> data;
        bool used = false;
    };

    bool isSceneParam(ParamID id) const
    {
        return id == kSceneXfade || id == kSceneA || id == kSceneB || id == kSceneEdit;
    }
    uint8_t activeUiSlot() const { return uiEditSide == 0 ? uiSceneA : uiSceneB; }
    uint8_t activeAudioSlot() const { return audioEditSide == 0 ? audioSceneA : audioSceneB; }
    void pullMirrorSlots();
    void pushPendingSlot(uint8_t s);
    void pushAllPendingSlots();
    void captureUiIntoSlot(uint8_t s, bool fromCurrent = false);
    void loadSlotIntoUi(uint8_t s);
    void onSceneFocusChange();
    void applyAudioSlot(uint8_t side, const SceneSlot& sc);
    void syncCurrentFromAudioSlot(uint8_t s);
    void applyParamToSide(uint8_t side, ParamID id, ParamValue v);

    void applyParam(ParamID id, ParamValue v);
    void applyPending();
    void readParameterChanges(IParameterChanges* changes);
    void readTransport(const ProcessContext* ctx);
    uint32 readEvents(IEventList* list, uint32 first);
    void publish(int32 frames);
    void setDests(const app_dest_t* d, uint8_t n);
    void setPendingPatterns(const std::array<chord_pattern_t, kParts>& pats);
    void setPendingExtra(const std::vector<uint8_t>& blob);
    std::vector<uint8_t> extraNow(void* engineState);
    void collectValues(std::vector<uint8_t>& mrValues);

    static uint8_t panelGet(void* ctx, uint16_t id);
    static void panelSet(void* ctx, uint16_t id, uint8_t index);
    static size_t panelStatus(void* ctx, char* buf, size_t cap);
    static const app_dest_t* panelDests(void* ctx, uint8_t* count);
    static void panelDestToggle(void* ctx, uint8_t part, uint8_t port, uint8_t channel);
    static void panelDestOctave(void* ctx, uint8_t part, uint8_t port, uint8_t channel, int delta);
    static size_t panelPortName(void* ctx, uint8_t port, char* buf, size_t cap);
    static size_t panelChannelName(void* ctx, uint8_t port, uint8_t channel, char* buf, size_t cap);

    const SynthInfo* inf;
    std::unique_ptr<gf_scene_host_t> sceneHost;
    void* stA = nullptr; // Scene A engine state (aligned); single engine in MORPH mode
    void* stB = nullptr; // Scene B engine state (aligned; nullptr in MORPH mode)
    std::array<SceneSlot, GF_SCENE_COUNT> uiSlots {}, audioSlots {}, pendingSlots {}, mirrorSlots {};
    uint16_t pendingSlotMask = 0, audioMirrorMask = 0;
    std::atomic<uint16_t> mirrorSlotMask {0};
    std::atomic_flag sceneLock = ATOMIC_FLAG_INIT;
    uint8_t uiSceneA = 0, uiSceneB = 1, uiEditSide = 0;
    uint8_t audioSceneA = 0, audioSceneB = 1, audioEditSide = 0;
    bool morphLoadedB = false;
    bool loadingScene = false, inSetState = false;
    ParamID kSceneXfade = kHost0 + 32, kSceneA = kHost0 + 33, kSceneB = kHost0 + 34, kSceneEdit = kHost0 + 35;
    std::atomic<uint32_t> rate {48000}; // set in setupProcessing, read by the UI (sampleRate)
    std::vector<float> bufL, bufR;
    // Audio-reactive modulation (gf_mod.h): bus 0 = a main input we ignore (so REAPER's pins put
    // Sidechain 1 on track channels 3/4, its own sidechain convention), buses 1..4 = Sidechain 1..4.
    // 64-bit hosts: converted into auxBuf.
    bool hasAudioIn = false;
    std::vector<float> auxBuf[2 * GF_MOD_INS];
    bool auxInputs(ProcessData& data, int32 pos, int32 n);
    // Out 2..8 (buses 1..7): parts' pre-fader copies ("part.output"). 64-bit hosts: outBuf, converted.
    bool hasAudioOut = false;
    std::vector<float> outBuf[2 * GF_AUX_OUTS];
    bool auxOutputs(ProcessData& data, int32 pos, int32 n);
    void auxOutputsDone(ProcessData& data, int32 pos, int32 n);

    std::vector<std::atomic<double>> pending; // from setState, -1 = unset
    std::vector<std::atomic<double>> current; // what the processor uses (getState saves these)
    std::atomic<bool> stateDirty {false};

    std::array<mr_plugin_event_t, 2048> inEvents {};
    std::array<mr_plugin_event_t, 1024> ctrlEvents {};
    std::array<mr_plugin_event_t, GF_HOST_MAX_EVENTS> outEvents {};
    uint32 nCtrl = 0;

    // destinations, patterns, engine extras: UI-side copies, handed to the audio thread
    std::array<app_dest_t, APP_MAX_DESTS> dests {}, pendingDests {};
    uint8_t destCount = 0, pendingDestCount = 0;
    std::atomic<bool> destsDirty {false}, patternsDirty {false}, extraDirty {false};
    std::array<chord_pattern_t, kParts> pendingPatterns {};
    std::vector<uint8_t> extraUi, pendingExtra;
    std::atomic_flag pendingLock = ATOMIC_FLAG_INIT;
    PatternSnapshot snapshot;
    uint32_t publishedRev = 0;

    Meters meter;
    std::array<std::atomic<float>, kScopeLen> scopeL {}, scopeR {};
    std::atomic<uint32_t> scopePos {0};

    // sequencer data: the UI's copy, a whole-copy hand-over (state loads), the command queues
    std::vector<uint8_t> dataUi, dataPending;
    std::atomic<bool> dataDirty {false};
    uint32_t dataSkip = 0; // the queue position a hand-over covers (under dataLock)
    std::atomic_flag dataLock = ATOMIC_FLAG_INIT;
    std::unique_ptr<CmdQueue<8192>> toEngine;
    std::unique_ptr<CmdQueue<32768>> fromEngine;
    std::array<float, 1024> exBuf {};
    // the timeline values (status_ex past the peaks), a frame per block, stamped with the wall
    // clock (ns) when processed: audio thread -> syncTimeline()
    static constexpr uint32_t kExFrames = 1024;
    std::vector<float> exRing, exShown;
    std::array<int64_t, kExFrames> exStamp {};
    std::atomic<uint32_t> exHead {0}, exTail {0};
    bool exShownValid = false;
    // where the last block ended in project time (s), when (wall clock, ns): the lead vs REAPER
    std::atomic<double> procSec {0.0};
    std::atomic<int64_t> procWall {0};
    double projSec = 0.0; // audio thread: this block's start (readTransport)
    double leadSec = 0.0; // UI: how far processing runs ahead of what you hear
    void* reaperProject = nullptr;
    double (*reaperPlayPos)(void* proj) = nullptr;
    int (*reaperPlayState)(void* proj) = nullptr;
    CmdQueue<256> uiMidi; // the editor's notes (bytes 0..2)
    void handData(); // dataUi -> dataPending (UI thread)
    bool stored(ParamID id) const { return id < (ParamID)kStored || (id >= kEngineHi0 && id < storedEnd); }
    ParamID storedEnd = kStored;
    size_t slot(ParamID id) const { return id < (ParamID)kStored ? id : (size_t)kStored + (id - kEngineHi0); }

    EditorBase* openEditor = nullptr;
    uint16_t lastSolo = 0; // UNSOLO's memory (UI thread; this session)
    uint16_t lastMute = 0; // UNMUTE's memory (UI thread; this session)
    int bankStart = 0;
    ParamID kEditPart = 0, kPatch0 = 0;
};

} // namespace gf
