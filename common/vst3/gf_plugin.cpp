// gf_plugin.cpp - see gf_plugin.h. Must include gf_plugin.h (the SDK's single-component header)
// before any other SDK header.
#include "gf_plugin.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "base/source/fstreamer.h"
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "public.sdk/source/vst/vsteventshelper.h"
#include "public.sdk/source/vst/vstparameters.h"
#include "vstgui/lib/cfileselector.h"
#include "vstgui/lib/cframe.h"

#include "gf_editor.h"
#include "gf_mix.h"

#include <chrono>

// REAPER's VST3 extension (reaper-sdk, reaper_vst3_interfaces.h): its API by name, from the host
// context. Other hosts don't answer to it.
namespace Steinberg {
class IReaperHostApplication : public FUnknown {
public:
    virtual void* PLUGIN_API getReaperApi(CStringA funcname) = 0;
    virtual void* PLUGIN_API getReaperParent(uint32 w) = 0; // track 1, take 2, project 3, ...
    virtual void* PLUGIN_API reaperExtended(uint32 call, void* parm1, void* parm2, void* parm3) = 0;
    static const FUID iid;
};
DECLARE_CLASS_IID(IReaperHostApplication, 0x79655E36, 0x77EE4267, 0xA573FEF7, 0x4912C27C)
DEF_CLASS_IID(IReaperHostApplication)
} // namespace Steinberg

static int64_t wallNs()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

namespace gf {

static constexpr ParamID kNone = 0xFFFFFFFF;
static constexpr int32 kStateVersion = 1;
static constexpr uint32 kMaxIn = 2048;

// UTF-8 -> UTF-16 (BMP).
static void toTChar(String128 dst, const char* src)
{
    size_t k = 0;
    for (const unsigned char* c = (const unsigned char*)src; *c && k < 127; k++) {
        if (*c < 0x80) {
            dst[k] = (TChar)*c++;
        } else if ((*c & 0xE0) == 0xC0 && c[1]) {
            dst[k] = (TChar)(((c[0] & 0x1F) << 6) | (c[1] & 0x3F));
            c += 2;
        } else if ((*c & 0xF0) == 0xE0 && c[1] && c[2]) {
            dst[k] = (TChar)(((c[0] & 0x0F) << 12) | ((c[1] & 0x3F) << 6) | (c[2] & 0x3F));
            c += 3;
        } else {
            dst[k] = (TChar)'?';
            c++;
        }
    }
    dst[k] = 0;
}

static std::string toUtf8(const TChar* s)
{
    std::string out;
    for (; s && *s; s++) {
        unsigned c = (unsigned)*s;
        if (c < 0x80) out += (char)c;
        else if (c < 0x800) out += (char)(0xC0 | (c >> 6)), out += (char)(0x80 | (c & 0x3F));
        else out += (char)(0xE0 | (c >> 12)), out += (char)(0x80 | ((c >> 6) & 0x3F)), out += (char)(0x80 | (c & 0x3F));
    }
    return out;
}

// A gf table parameter (engine or host): plain values and text from gf_params.
class GfParameter : public Parameter
{
public:
    GfParameter(const gf_param_t* p, uint8_t inst, ParamID id, int32 flags) : desc(p)
    {
        char title[64];
        gf_param_title(p, inst, title, sizeof title);
        toTChar(info.title, title);
        toTChar(info.shortTitle, p->short_name);
        info.id = id;
        info.stepCount = (int32)gf_param_steps(p);
        info.defaultNormalizedValue = gf_param_to_norm(p, gf_param_default(p, inst));
        info.flags = flags;
        info.unitId = kRootUnitId;
        setNormalized(info.defaultNormalizedValue);
    }
    void toString(ParamValue norm, String128 string) const SMTG_OVERRIDE
    {
        char buf[48];
        gf_param_format(desc, gf_param_to_plain(desc, norm), buf, sizeof buf);
        toTChar(string, buf);
    }
    bool fromString(const TChar* string, ParamValue& norm) const SMTG_OVERRIDE
    {
        float v = 0;
        if (!gf_param_parse(desc, toUtf8(string).c_str(), &v)) return false;
        norm = gf_param_to_norm(desc, v);
        return true;
    }
    ParamValue toPlain(ParamValue norm) const SMTG_OVERRIDE { return gf_param_to_plain(desc, norm); }
    ParamValue toNormalized(ParamValue plain) const SMTG_OVERRIDE { return gf_param_to_norm(desc, (float)plain); }
    const gf_param_t* desc;
};

// A midi-ranger parameter: plain = value index (its table's convention).
class RangerParameter : public Parameter
{
public:
    RangerParameter(const param_desc_t* d, uint8_t inst, ParamID id, uint8_t def, int32 flags) : desc(d)
    {
        char title[64];
        char full[80];
        param_title(d, inst, title, sizeof title);
        std::snprintf(full, sizeof full, "Ranger %s", title);
        toTChar(info.title, full);
        toTChar(info.shortTitle, d->short_name);
        info.id = id;
        info.stepCount = d->count - 1;
        info.defaultNormalizedValue = d->count > 1 ? (double)def / (d->count - 1) : 0;
        info.flags = flags;
        info.unitId = kRootUnitId;
        setNormalized(info.defaultNormalizedValue);
    }
    void toString(ParamValue norm, String128 string) const SMTG_OVERRIDE
    {
        char buf[64];
        param_format(desc, (uint8_t)std::lround(norm * (desc->count - 1)), buf, sizeof buf);
        toTChar(string, buf);
    }
    ParamValue toPlain(ParamValue norm) const SMTG_OVERRIDE { return std::round(norm * (desc->count - 1)); }
    ParamValue toNormalized(ParamValue plain) const SMTG_OVERRIDE
    {
        return desc->count > 1 ? plain / (desc->count - 1) : 0;
    }
    const param_desc_t* desc;
};

// midi-ranger parameters the synth doesn't expose: its bypass and panic (the synth has its
// own ranger switch), its part selector (follows the synth's), and its own scene params (the
// synth exposes its own top-level gf_host_params scene.xfade / a / b / edit).
static bool rangerHidden(const param_desc_t* d)
{
    return d == param_by_key("bypass") || d == param_by_key("panic") || d == param_by_key("edit.part") ||
           d == param_by_key("scene.xfade") || d == param_by_key("scene.a") || d == param_by_key("scene.b") ||
           d == param_by_key("scene.edit");
}

// ---- pattern snapshot (seqlock), as in midi-ranger's shell --------------------------------
bool SynthPlugin::PatternSnapshot::tryWrite(const chord_pattern_t* const* src, bool wait)
{
    while (lock.test_and_set(std::memory_order_acquire)) {
        if (!wait) return false;
    }
    seq.fetch_add(1, std::memory_order_acq_rel);
    for (int i = 0; i < kParts; i++) pats[i] = *src[i];
    seq.fetch_add(1, std::memory_order_release);
    lock.clear(std::memory_order_release);
    return true;
}

void SynthPlugin::PatternSnapshot::read(std::array<chord_pattern_t, kParts>& out) const
{
    for (;;) {
        uint32_t a = seq.load(std::memory_order_acquire);
        if (a & 1u) continue;
        out = pats;
        std::atomic_thread_fence(std::memory_order_acquire);
        if (seq.load(std::memory_order_relaxed) == a) return;
    }
}

// ---- life --------------------------------------------------------------------------------
static ParamID storedEndOf(const SynthInfo* i)
{
    uint16_t end = i->engine->params->id_end;
    return end > kHost0 ? engineVst(end) : kEngineHi0;
}

static size_t slotCount(const SynthInfo* i) { return (size_t)kStored + (storedEndOf(i) - kEngineHi0); }

SynthPlugin::SynthPlugin(const SynthInfo* i)
    : inf(i), pending(slotCount(i)), current(slotCount(i)), storedEnd(storedEndOf(i))
{
    size_t size = (inf->engine->state_size + 63) & ~(size_t)63;
    stA = std::aligned_alloc(64, size);
    std::memset(stA, 0, size);
    if (!inf->sceneMorph) {
        stB = std::aligned_alloc(64, size);
        std::memset(stB, 0, size);
    }
    sceneHost.reset(new gf_scene_host_t());
    gf_scene_host_init(sceneHost.get(), inf->engine,
                       inf->sceneMorph ? GF_SCENE_MODE_MORPH : GF_SCENE_MODE_DUAL_VOICE, stA, stB, rate.load());
    app_config_t c {};
    gf_host_ranger_default_dests(&c);
    destCount = c.dest_count;
    std::copy(c.dest, c.dest + c.dest_count, dests.begin());
    for (auto& v : pending) v.store(-1.0);
    for (auto& v : current) v.store(0.0);
    extraUi = extraNow(stA);
    if (inf->dataSize && inf->engine->command) {
        dataUi.assign(inf->dataSize, 0);
        dataPending.assign(inf->dataSize, 0);
        inf->dataInit(dataUi.data());
        toEngine.reset(new CmdQueue<8192>());
        fromEngine.reset(new CmdQueue<32768>());
        handData();
    }
    bufL.resize(8192);
    bufR.resize(8192);
}

SynthPlugin::~SynthPlugin()
{
    std::free(stA);
    std::free(stB);
}

tresult PLUGIN_API SynthPlugin::queryInterface(const TUID _iid, void** obj)
{
    DEF_INTERFACE(IMidiMapping)
    return SingleComponentEffect::queryInterface(_iid, obj);
}

tresult PLUGIN_API SynthPlugin::getMidiControllerAssignment(int32 busIndex, int16 channel, CtrlNumber ctrl,
                                                            ParamID& id)
{
    if (busIndex != 0 || channel < 0 || channel > 15 || ctrl < 0 || ctrl >= kMidiCtrls) return kResultFalse;
    if (ctrl == (CtrlNumber)GF_CC_SCENE_XFADE) {
        id = kSceneXfade;
        return kResultTrue;
    }
    id = kMidi0 + (ParamID)(channel * kMidiCtrls + ctrl);
    return kResultTrue;
}

tresult PLUGIN_API SynthPlugin::initialize(FUnknown* context)
{
    tresult r = SingleComponentEffect::initialize(context);
    if (r != kResultOk) return r;
    if (inf->statusExCount > inf->statusExPeaks) {
        size_t n = (size_t)(inf->statusExCount - inf->statusExPeaks);
        exRing.assign(kExFrames * n, 0.f);
        exShown.assign(n, 0.f);
    }
    if (FUnknownPtr<IReaperHostApplication> reaper {context}) {
        reaperPlayPos = (double (*)(void*))reaper->getReaperApi("GetPlayPositionEx");
        reaperPlayState = (int (*)(void*))reaper->getReaperApi("GetPlayStateEx");
        reaperProject = reaper->getReaperParent(3);
        if (!reaperPlayPos || !reaperPlayState) reaperPlayPos = nullptr, reaperPlayState = nullptr;
    }
    addEventInput(STR16("MIDI In"), 16);
    addAudioOutput(STR16("Stereo Out"), SpeakerArr::kStereo);
    hasAudioIn = inf->engine->audio_in != nullptr;
    hasAudioOut = inf->engine->audio_out != nullptr;
    if (hasAudioOut) { // Out 2..8: parts' pre-fader copies (a part's sidechain key for another instance)
        static const char16* const kOutBusNames[GF_AUX_OUTS] = {STR16("Out 2"), STR16("Out 3"), STR16("Out 4"), STR16("Out 5"),
                                                                STR16("Out 6"), STR16("Out 7"), STR16("Out 8")};
        for (const char16* n : kOutBusNames) addAudioOutput(n, SpeakerArr::kStereo, BusTypes::kAux, BusInfo::kDefaultActive);
    }
    if (hasAudioIn) { // audio-reactive modulation: a main input (unused) + Sidechain 1..4
        addAudioInput(STR16("Main In (unused)"), SpeakerArr::kStereo, BusTypes::kMain, 0);
        static const char16* const kScNames[GF_MOD_INS] = {STR16("Sidechain 1"), STR16("Sidechain 2"), STR16("Sidechain 3"),
                                                           STR16("Sidechain 4")};
        for (const char16* n : kScNames) addAudioInput(n, SpeakerArr::kStereo, BusTypes::kAux, BusInfo::kDefaultActive);
    }
    // midi-ranger's ports 1..8 as MIDI outputs (port 1 also plays the synth itself); without the
    // arp, the engine's own MIDI (Formula Drum's external tracks)
    static const char16* const kOutNames[MR_PLUGIN_OUTS] = {
        STR16("Ranger Out 1"), STR16("Ranger Out 2"), STR16("Ranger Out 3"), STR16("Ranger Out 4"),
        STR16("Ranger Out 5"), STR16("Ranger Out 6"), STR16("Ranger Out 7"), STR16("Ranger Out 8")};
    static const char16* const kMidiOutNames[MR_PLUGIN_OUTS] = {
        STR16("MIDI Out 1"), STR16("MIDI Out 2"), STR16("MIDI Out 3"), STR16("MIDI Out 4"),
        STR16("MIDI Out 5"), STR16("MIDI Out 6"), STR16("MIDI Out 7"), STR16("MIDI Out 8")};
    for (const char16* n : inf->ranger ? kOutNames : kMidiOutNames) addEventOutput(n, 16);

    auto addTable = [&](const gf_param_table_t* t, ParamID base) {
        for (size_t i = 0; i < t->count; i++) {
            const gf_param_t* p = &t->params[i];
            if (!inf->ranger && t == &gf_host_params && std::strcmp(p->key, "ranger.on") == 0) continue; // no arp
            for (uint8_t k = 0; k < gf_param_instances(p); k++) {
                int32 flags = (p->flags & GF_PF_NOAUTO) ? 0 : ParameterInfo::kCanAutomate;
                if (p->kind == GF_KIND_LIST) flags |= ParameterInfo::kIsList;
                if (p->flags & GF_PF_HIDDEN) flags |= ParameterInfo::kIsHidden;
                ParamID id = base == kEngine0 ? engineVst((uint32_t)p->id + k) : base + p->id + k;
                parameters.addParameter(new GfParameter(p, k, id, flags));
            }
        }
    };
    addTable(inf->engine->params, kEngine0);
    addTable(&gf_host_params, kHost0);
    for (size_t i = 0; i < param_count() && inf->ranger; i++) {
        const param_desc_t* d = param_at(i);
        if (rangerHidden(d)) continue;
        for (uint8_t k = 0; k < param_instances(d); k++) {
            uint16_t id = (uint16_t)(d->id + k);
            int32 flags = (d->flags & (PARAM_FLAG_PANEL | PARAM_FLAG_MOMENTARY)) ? 0 : ParameterInfo::kCanAutomate;
            if (d->labels && !(d->flags & PARAM_FLAG_TOGGLE)) flags |= ParameterInfo::kIsList;
            parameters.addParameter(new RangerParameter(d, k, kRanger0 + id, gf_host_ranger_default(id), flags));
        }
    }
    for (int ch = 0; ch < 16; ch++) {
        for (int c = 0; c < kMidiCtrls; c++) {
            String128 title;
            char t[48];
            const char* what = c == kAfterTouch ? "Aftertouch" : c == kPitchBend ? "Pitch bend"
                               : c == kCtrlProgramChange ? "Program" : nullptr;
            if (what) std::snprintf(t, sizeof t, "MIDI ch %d %s", ch + 1, what);
            else std::snprintf(t, sizeof t, "MIDI ch %d CC %d", ch + 1, c);
            toTChar(title, t);
            parameters.addParameter(title, nullptr, c == kPitchBend ? 16383 : 127, c == kPitchBend ? 0.5 : 0.0,
                                    ParameterInfo::kIsHidden | ParameterInfo::kIsReadOnly,
                                    kMidi0 + (ParamID)(ch * kMidiCtrls + c));
        }
    }
    kEditPart = hostId("edit.part");
    kSceneXfade = hostId("scene.xfade");
    kSceneA = hostId("scene.a");
    kSceneB = hostId("scene.b");
    kSceneEdit = hostId("scene.edit");
    if (inf->initialValues) inf->initialValues(this);
    // The processor starts from the same values the controller shows, across all 16 scene slots.
    for (ParamID i = 0; i < storedEnd; i++) {
        if (!stored(i)) continue;
        if (Parameter* p = getParameterObject(i)) {
            current[slot(i)].store(p->getNormalized());
            pending[slot(i)].store(p->getNormalized());
        }
    }
    uiSceneA = 0;
    uiSceneB = 1;
    uiEditSide = 0;
    audioSceneA = 0;
    audioSceneB = 1;
    audioEditSide = 0;
    captureUiIntoSlot(0, false);
    for (uint8_t s = 1; s < GF_SCENE_COUNT; s++) {
        uiSlots[s] = uiSlots[0];
        uiSlots[s].used = false;
    }
    audioSlots = uiSlots;
    mirrorSlots = uiSlots;
    pushAllPendingSlots();
    stateDirty.store(true);
    return kResultOk;
}

void SynthPlugin::setInitial(ParamID id, double norm)
{
    if (Parameter* p = getParameterObject(id)) {
        p->getInfo().defaultNormalizedValue = norm;
        p->setNormalized(norm);
    }
}

IPlugView* PLUGIN_API SynthPlugin::createView(FIDString name)
{
    if (FIDStringsEqual(name, ViewType::kEditor) && inf->createEditor) return inf->createEditor(this);
    return nullptr;
}

tresult PLUGIN_API SynthPlugin::setParamNormalized(ParamID tag, ParamValue value)
{
    tresult r = SingleComponentEffect::setParamNormalized(tag, value);
    if (!loadingScene && !inSetState) {
        if (tag == kSceneEdit || tag == kSceneA || tag == kSceneB) {
            onSceneFocusChange();
        } else if (stored(tag) && !isSceneParam(tag) && tag != kEditPart) {
            uint8_t s = activeUiSlot();
            if (uiSlots[s].params.size() == current.size()) {
                uiSlots[s].params[slot(tag)] = value;
                uiSlots[s].used = true;
            }
        }
    }
    if (openEditor) openEditor->paramChanged(tag);
    return r;
}

// ---- lookups -----------------------------------------------------------------------------
ParamID SynthPlugin::engineId(const char* key, int inst) const
{
    const gf_param_t* p = gf_param_by_key(engineTable(), key);
    return p ? engineVst(gf_param_edit_id(p, (uint8_t)inst)) : kNone;
}

ParamID SynthPlugin::hostId(const char* key, int inst) const
{
    const gf_param_t* p = gf_param_by_key(&gf_host_params, key);
    return p ? kHost0 + gf_param_edit_id(p, (uint8_t)inst) : kNone;
}

ParamID SynthPlugin::rangerId(const char* key, int inst) const
{
    const param_desc_t* d = param_by_key(key);
    return d ? kRanger0 + param_edit_id(d, (uint8_t)inst) : kNone;
}

const gf_param_t* SynthPlugin::gfParam(ParamID id, uint8_t* inst) const
{
    uint16_t e = 0;
    if (vstEngine(id, e)) return gf_param_find(engineTable(), e, inst);
    if (id < kRanger0) return gf_param_find(&gf_host_params, (uint16_t)(id - kHost0), inst);
    return nullptr;
}

void SynthPlugin::uiEdit(ParamID id, double norm)
{
    beginEdit(id);
    setParamNormalized(id, norm);
    performEdit(id, norm);
    endEdit(id);
}

void SynthPlugin::uiPerform(ParamID id, double norm)
{
    setParamNormalized(id, norm);
    performEdit(id, norm);
}

std::string SynthPlugin::paramText(ParamID id, double norm)
{
    String128 s {};
    if (Parameter* p = getParameterObject(id)) p->toString(norm, s);
    return toUtf8(s);
}

std::string SynthPlugin::paramTitle(ParamID id)
{
    if (Parameter* p = getParameterObject(id)) return toUtf8(p->getInfo().title);
    return "";
}

double SynthPlugin::defaultNorm(ParamID id)
{
    if (Parameter* p = getParameterObject(id)) return p->getInfo().defaultNormalizedValue;
    return 0;
}

int SynthPlugin::selectedPart()
{
    return std::clamp((int)std::lround(getParamNormalized(kEditPart) * (kParts - 1)), 0, kParts - 1);
}

void SynthPlugin::selectPart(int part)
{
    part = std::clamp(part, 0, kParts - 1);
    if (part != selectedPart()) uiEdit(kEditPart, (double)part / (kParts - 1));
}

namespace {
struct PatchCtx {
    SynthPlugin* plug;
    int part;
};
} // namespace

void SynthPlugin::loadPatch(int part, int index)
{
    if (!inf->patchValues || index < 0 || index >= inf->patchCount) return;
    PatchCtx c {this, part};
    inf->patchValues((uint8_t)index,
                     [](void* ctx, const struct gf_param* p, float plain) {
                         auto* pc = static_cast<PatchCtx*>(ctx);
                         ParamID id = engineVst(gf_param_edit_id(p, (uint8_t)pc->part));
                         double n = gf_param_to_norm(p, plain);
                         if (std::fabs(pc->plug->uiNorm(id) - n) > 1e-9) pc->plug->uiEdit(id, n);
                     },
                     &c);
}

int SynthPlugin::patchOf(int part)
{
    const gf_param_t* p = gf_param_by_key(engineTable(), "part.patch");
    if (!p) return -1;
    return (int)gf_param_to_plain(p, getParamNormalized(engineVst(gf_param_edit_id(p, (uint8_t)part))));
}

uint16_t SynthPlugin::mixMask(const char* key)
{
    uint16_t m = 0;
    if (const gf_param_t* p = gf_param_by_key(engineTable(), key))
        for (int k = 0; k < kParts; k++)
            if (getParamNormalized(engineVst(gf_param_edit_id(p, (uint8_t)k))) >= 0.5) m = gf_solo_set(m, (uint8_t)k, true);
    return m;
}

uint16_t SynthPlugin::enabledMask()
{
    return gf_param_by_key(engineTable(), "part.on") ? mixMask("part.on") : (uint16_t)0xFFFF;
}

uint16_t SynthPlugin::audibleMask()
{
    uint16_t on = enabledMask(), mute = mixMask("part.mute"), safe = mixMask("part.safe"), solo = soloMask(), m = 0;
    for (int k = 0; k < kParts; k++)
        if (gf_part_audible((on >> k) & 1u, (mute >> k) & 1u, (safe >> k) & 1u, solo, (uint8_t)k))
            m = gf_solo_set(m, (uint8_t)k, true);
    return m;
}

void SynthPlugin::setMix(const char* key, int part, bool on)
{
    const gf_param_t* p = gf_param_by_key(engineTable(), key);
    if (!p || part < 0 || part >= kParts) return;
    ParamID id = engineVst(gf_param_edit_id(p, (uint8_t)part));
    if ((getParamNormalized(id) >= 0.5) != on) uiEdit(id, on ? 1.0 : 0.0);
}

static void setSolos(SynthPlugin* plug, uint16_t want)
{
    for (int k = 0; k < kParts; k++) plug->setMix("part.solo", k, (want >> k) & 1u);
}

void SynthPlugin::soloExclusive(int part)
{
    if (part < 0 || part >= kParts) return;
    setSolos(this, soloMask() == (1u << part) ? 0 : (uint16_t)(1u << part));
}

void SynthPlugin::toggleUnsolo() { setSolos(this, gf_solo_toggle(soloMask(), &lastSolo)); }

void SynthPlugin::toggleUnmute()
{
    uint16_t want = gf_mute_toggle(mixMask("part.mute"), &lastMute);
    for (int k = 0; k < kParts; k++) setMix("part.mute", k, (want >> k) & 1u);
}

// ---- processing --------------------------------------------------------------------------
void SynthPlugin::syncTimeline()
{
    if (exShown.empty()) return;
    int64_t now = wallNs();
    if (reaperPlayState && (reaperPlayState(reaperProject) & 1)) {
        // the last block processed ended at procSec, at procWall; you hear `heard` now
        double heard = reaperPlayPos(reaperProject);
        double lead = procSec.load(std::memory_order_relaxed) - heard +
                      (double)(now - procWall.load(std::memory_order_relaxed)) * 1e-9;
        if (lead >= 0.0 && lead < 1.0) leadSec = lead; // else a loop's wrap, a locate: keep the last
    } else {
        leadSec = 0.0; // stopped: nothing to line up with
    }
    // without REAPER: everything at once (the host doesn't run ahead), as status_ex is now
    int64_t due = now - (int64_t)(leadSec * 1e9);
    uint32_t t = exTail.load(std::memory_order_relaxed), h = exHead.load(std::memory_order_acquire);
    size_t m = exShown.size();
    bool took = false;
    for (; t != h && (exStamp[t % kExFrames] <= due || h - t > kExFrames / 2); t++) // (overdue: catch up)
        took = true;
    if (took) {
        std::copy_n(exRing.begin() + (ptrdiff_t)(((t - 1) % kExFrames) * m), m, exShown.begin());
        exShownValid = true;
    }
    exTail.store(t, std::memory_order_release);
}

tresult PLUGIN_API SynthPlugin::setupProcessing(ProcessSetup& setup)
{
    uint32_t r = (uint32_t)std::lround(setup.sampleRate);
    if (r != rate && r > 0) {
        rate = r;
        gf_scene_host_set_sample_rate(sceneHost.get(), r); // not processing now: safe
        if (!dataUi.empty()) handData(); // a re-init forgets the engine's data: hand it back
    }
    if (setup.maxSamplesPerBlock > (int32)bufL.size()) {
        bufL.resize((size_t)setup.maxSamplesPerBlock);
        bufR.resize((size_t)setup.maxSamplesPerBlock);
    }
    if (hasAudioIn && setup.symbolicSampleSize == kSample64)
        for (auto& b : auxBuf) b.resize(bufL.size());
    if (hasAudioOut && setup.symbolicSampleSize == kSample64)
        for (auto& b : outBuf) b.resize(bufL.size());
    return SingleComponentEffect::setupProcessing(setup);
}

tresult PLUGIN_API SynthPlugin::setActive(TBool state)
{
    if (!state) gf_scene_host_panic(sceneHost.get(), true);
    return SingleComponentEffect::setActive(state);
}

tresult PLUGIN_API SynthPlugin::canProcessSampleSize(int32 size)
{
    return (size == kSample32 || size == kSample64) ? kResultTrue : kResultFalse;
}

tresult PLUGIN_API SynthPlugin::setBusArrangements(SpeakerArrangement* ins, int32 numIns, SpeakerArrangement* outs,
                                                   int32 numOuts)
{
    if (numOuts < 1 || numOuts > (hasAudioOut ? 1 + GF_AUX_OUTS : 1)) return kResultFalse;
    for (int32 i = 0; i < numOuts; i++)
        if (outs[i] != SpeakerArr::kStereo) return kResultFalse;
    if (numIns > (hasAudioIn ? 1 + GF_MOD_INS : 0)) return kResultFalse;
    for (int32 i = 0; i < numIns; i++) // inputs: mono or stereo (mono: L = R)
        if (ins[i] != SpeakerArr::kStereo && ins[i] != SpeakerArr::kMono) return kResultFalse;
    return SingleComponentEffect::setBusArrangements(ins, numIns, outs, numOuts);
}

// ---- scenes across threads ---------------------------------------------------------------

void SynthPlugin::pullMirrorSlots()
{
    uint16_t mask = mirrorSlotMask.load(std::memory_order_acquire);
    if (!mask) return;
    while (sceneLock.test_and_set(std::memory_order_acquire)) {}
    mask = mirrorSlotMask.exchange(0, std::memory_order_acq_rel);
    for (uint8_t s = 0; s < GF_SCENE_COUNT; s++) {
        if ((mask >> s) & 1u) uiSlots[s] = mirrorSlots[s];
    }
    sceneLock.clear(std::memory_order_release);
}

void SynthPlugin::pushPendingSlot(uint8_t s)
{
    if (s >= GF_SCENE_COUNT) return;
    while (sceneLock.test_and_set(std::memory_order_acquire)) {}
    pendingSlots[s] = uiSlots[s];
    pendingSlotMask |= (uint16_t)(1u << s);
    sceneLock.clear(std::memory_order_release);
}

void SynthPlugin::pushAllPendingSlots()
{
    while (sceneLock.test_and_set(std::memory_order_acquire)) {}
    pendingSlots = uiSlots;
    pendingSlotMask = 0xFFFFu;
    sceneLock.clear(std::memory_order_release);
}

void SynthPlugin::captureUiIntoSlot(uint8_t s, bool fromCurrent)
{
    if (s >= GF_SCENE_COUNT) return;
    SceneSlot& dst = uiSlots[s];
    dst.params.resize(current.size(), 0.0);
    for (ParamID i = 0; i < storedEnd; i++) {
        if (!stored(i) || isSceneParam(i) || i == kEditPart) continue;
        if (!getParameterObject(i)) continue;
        dst.params[slot(i)] = fromCurrent ? current[slot(i)].load() : getParamNormalized(i);
    }
    dst.destCount = destCount;
    dst.dests = dests;
    snapshot.read(dst.patterns);
    dst.extra = extraUi;
    if (!dataUi.empty()) {
        syncData();
        dst.data = dataUi;
    }
    dst.used = true;
}

void SynthPlugin::loadSlotIntoUi(uint8_t s)
{
    if (s >= GF_SCENE_COUNT) return;
    loadingScene = true;
    const SceneSlot& src = uiSlots[s];
    if (src.params.size() == current.size()) {
        for (ParamID i = 0; i < storedEnd; i++) {
            if (!stored(i) || isSceneParam(i) || i == kEditPart) continue;
            if (Parameter* p = getParameterObject(i)) {
                double v = src.params[slot(i)];
                SingleComponentEffect::setParamNormalized(i, v);
                current[slot(i)].store(v);
                p->changed();
            }
        }
    }
    destCount = src.destCount;
    dests = src.dests;
    const chord_pattern_t* ps[kParts];
    for (int i = 0; i < kParts; i++) ps[i] = &src.patterns[(size_t)i];
    snapshot.tryWrite(ps, true);
    extraUi = src.extra;
    if (!dataUi.empty() && src.data.size() == dataUi.size()) {
        dataUi = src.data;
    }
    loadingScene = false;
    if (openEditor) openEditor->stateLoaded();
}

void SynthPlugin::onSceneFocusChange()
{
    pullMirrorSlots();
    uint8_t prev = activeUiSlot();
    captureUiIntoSlot(prev, false);
    uiSceneA = (uint8_t)std::clamp((int)std::lround(getParamNormalized(kSceneA) * (GF_SCENE_COUNT - 1)), 0,
                                   GF_SCENE_COUNT - 1);
    uiSceneB = (uint8_t)std::clamp((int)std::lround(getParamNormalized(kSceneB) * (GF_SCENE_COUNT - 1)), 0,
                                   GF_SCENE_COUNT - 1);
    uiEditSide = getParamNormalized(kSceneEdit) >= 0.5 ? 1u : 0u;
    uint8_t next = activeUiSlot();
    if (next != prev) loadSlotIntoUi(next);
}

void SynthPlugin::copyScene(int fromSide, int toSide)
{
    uint8_t f = fromSide ? 1u : 0u;
    uint8_t t = toSide ? 1u : 0u;
    pullMirrorSlots();
    captureUiIntoSlot(activeUiSlot(), false);
    uint8_t src = f == 0 ? uiSceneA : uiSceneB;
    uint8_t dst = t == 0 ? uiSceneA : uiSceneB;
    uiSlots[dst] = uiSlots[src];
    uiSlots[dst].used = true;
    pushPendingSlot(dst);
    if (dst == activeUiSlot()) loadSlotIntoUi(dst);
    setDirty(true);
}

void SynthPlugin::applyParamToSide(uint8_t side, ParamID id, ParamValue v)
{
    uint16_t e = 0;
    if (vstEngine(id, e)) {
        const gf_param_t* p = gf_param_find(engineTable(), e, nullptr);
        if (!p) return;
        if (inf->sceneMorph) {
            if (std::strcmp(p->key, "seq.play") == 0 || std::strcmp(p->key, "seq.rec") == 0 ||
                std::strcmp(p->key, "seq.fill") == 0) {
                inf->engine->set_param(stA, e, gf_param_to_plain(p, v));
            } else {
                gf_scene_host_morph_set(sceneHost.get(), side, e, (float)v);
            }
        } else {
            inf->engine->set_param(side == 0 ? stA : stB, e, gf_param_to_plain(p, v));
        }
    } else if (id < kRanger0) {
        uint16_t hid = (uint16_t)(id - kHost0);
        const gf_param_t* p = gf_param_find(&gf_host_params, hid, nullptr);
        if (!p) return;
        if (!inf->ranger && std::strcmp(p->key, "ranger.on") == 0) return;
        float plain = gf_param_to_plain(p, v);
        if (p->slot == GF_HOST_EDIT_PART) {
            gf_host_set_param(gf_scene_host_side(sceneHost.get(), 0), hid, plain);
            if (!inf->sceneMorph) gf_host_set_param(gf_scene_host_side(sceneHost.get(), 1), hid, plain);
        } else if (inf->sceneMorph) {
            gf_scene_host_morph_set_host(sceneHost.get(), side, hid, plain);
        } else {
            gf_host_set_param(gf_scene_host_side(sceneHost.get(), side), hid, plain);
        }
    } else if (id < kMidi0) {
        if (!inf->ranger) return;
        uint16_t mid = (uint16_t)(id - kRanger0);
        if (const param_desc_t* d = param_find(mid, nullptr)) {
            gf_host_t* h = gf_scene_host_side(sceneHost.get(), side);
            mr_plugin_set_param(&h->mr, mid, (uint8_t)std::lround(v * (d->count - 1)));
        }
    }
}

void SynthPlugin::applyAudioSlot(uint8_t side, const SceneSlot& sc)
{
    if (!inf->sceneMorph) {
        gf_scene_host_flush_side(sceneHost.get(), side);
    }
    if (sc.params.size() == current.size()) {
        for (ParamID i = 0; i < storedEnd; i++) {
            if (!stored(i) || isSceneParam(i) || i == kEditPart) continue;
            if (!getParameterObject(i)) continue;
            applyParamToSide(side, i, sc.params[slot(i)]);
        }
    }
    if (inf->sceneMorph) {
        gf_scene_host_morph_apply(sceneHost.get());
        if (inf->dataLoad && !sc.data.empty()) {
            bool wantB = gf_scene_host_morph_side_b(sceneHost.get());
            if ((side == 1) == wantB) {
                inf->dataLoad(stA, sc.data.data());
                morphLoadedB = wantB;
            }
        }
    } else {
        gf_host_t* h = gf_scene_host_side(sceneHost.get(), side);
        if (inf->ranger) {
            mr_plugin_set_dests(&h->mr, sc.dests.data(), sc.destCount);
            for (int i = 0; i < kParts; i++) mr_plugin_set_pattern(&h->mr, (uint8_t)i, &sc.patterns[(size_t)i]);
        }
        if (inf->extraRead && !sc.extra.empty()) {
            inf->extraRead(side == 0 ? stA : stB, sc.extra.data(), sc.extra.size());
        }
    }
}

void SynthPlugin::syncCurrentFromAudioSlot(uint8_t s)
{
    if (s >= GF_SCENE_COUNT) return;
    const SceneSlot& sc = audioSlots[s];
    if (sc.params.size() == current.size()) {
        for (ParamID i = 0; i < storedEnd; i++) {
            if (!stored(i) || isSceneParam(i) || i == kEditPart) continue;
            if (getParameterObject(i)) current[slot(i)].store(sc.params[slot(i)]);
        }
    }
    publishedRev = ~0u;
}

void SynthPlugin::applyParam(ParamID id, ParamValue v)
{
    if (stored(id)) current[slot(id)].store(v);
    if (id == kSceneXfade) {
        gf_scene_host_set_xfade(sceneHost.get(), (float)v);
        if (inf->sceneMorph && inf->dataLoad) {
            bool wantB = gf_scene_host_morph_side_b(sceneHost.get());
            if (wantB != morphLoadedB) {
                morphLoadedB = wantB;
                uint8_t sl = wantB ? audioSceneB : audioSceneA;
                if (!audioSlots[sl].data.empty()) inf->dataLoad(stA, audioSlots[sl].data.data());
            }
        }
        return;
    }
    if (id == kSceneA || id == kSceneB) {
        uint8_t side = id == kSceneA ? 0u : 1u;
        uint8_t want = (uint8_t)std::clamp((int)std::lround(v * (GF_SCENE_COUNT - 1)), 0, GF_SCENE_COUNT - 1);
        uint8_t& cur = (side == 0) ? audioSceneA : audioSceneB;
        if (cur != want) {
            cur = want;
            applyAudioSlot(side, audioSlots[want]);
            if (audioEditSide == side) syncCurrentFromAudioSlot(want);
        }
        return;
    }
    if (id == kSceneEdit) {
        uint8_t side = v >= 0.5 ? 1u : 0u;
        if (audioEditSide != side) {
            audioEditSide = side;
            syncCurrentFromAudioSlot(activeAudioSlot());
        }
        return;
    }
    uint8_t actSlot = activeAudioSlot();
    if (stored(id) && id != kEditPart && audioSlots[actSlot].params.size() == current.size()) {
        audioSlots[actSlot].params[slot(id)] = v;
        audioSlots[actSlot].used = true;
        audioMirrorMask |= (uint16_t)(1u << actSlot);
    }
    applyParamToSide(audioEditSide, id, v);
    if (audioSceneA == audioSceneB && id != kEditPart) {
        applyParamToSide(audioEditSide ^ 1u, id, v);
    }
}

void SynthPlugin::applyPending()
{
    bool loadedAll = false;
    if (!sceneLock.test_and_set(std::memory_order_acquire)) {
        if (pendingSlotMask) {
            loadedAll = (pendingSlotMask == 0xFFFFu);
            for (uint8_t s = 0; s < GF_SCENE_COUNT; s++) {
                if ((pendingSlotMask >> s) & 1u) {
                    audioSlots[s] = pendingSlots[s];
                    if (!loadedAll) {
                        if (audioSceneA == s) applyAudioSlot(0, audioSlots[s]);
                        if (audioSceneB == s) applyAudioSlot(1, audioSlots[s]);
                    }
                }
            }
            pendingSlotMask = 0;
        }
        sceneLock.clear(std::memory_order_release);
    }
    if (stateDirty.exchange(false)) {
        // Apply scene controls first so scene A / B / edit / xfade point to the loaded state.
        for (ParamID sid : {kSceneA, kSceneB, kSceneEdit, kSceneXfade, kEditPart}) {
            double v = pending[slot(sid)].exchange(-1.0);
            if (v >= 0) {
                current[slot(sid)].store(v);
                if (sid == kSceneA)
                    audioSceneA = (uint8_t)std::clamp((int)std::lround(v * (GF_SCENE_COUNT - 1)), 0, GF_SCENE_COUNT - 1);
                else if (sid == kSceneB)
                    audioSceneB = (uint8_t)std::clamp((int)std::lround(v * (GF_SCENE_COUNT - 1)), 0, GF_SCENE_COUNT - 1);
                else if (sid == kSceneEdit)
                    audioEditSide = v >= 0.5 ? 1u : 0u;
                else if (sid == kSceneXfade)
                    gf_scene_host_set_xfade(sceneHost.get(), (float)v);
                else if (sid == kEditPart)
                    applyParamToSide(0, sid, v);
            }
        }
        if (loadedAll) {
            // Apply both scenes completely from audioSlots (carries initialValues / full SCEN state).
            applyAudioSlot(0, audioSlots[audioSceneA]);
            applyAudioSlot(1, audioSlots[audioSceneB]);
            if (inf->sceneMorph && inf->dataLoad) {
                morphLoadedB = gf_scene_host_morph_side_b(sceneHost.get());
                uint8_t sl = morphLoadedB ? audioSceneB : audioSceneA;
                if (!audioSlots[sl].data.empty()) inf->dataLoad(stA, audioSlots[sl].data.data());
            }
            for (ParamID i = 0; i < storedEnd; i++) {
                if (stored(i)) pending[slot(i)].store(-1.0);
            }
        } else {
            for (ParamID i = 0; i < storedEnd; i++) {
                if (!stored(i)) continue;
                double v = pending[slot(i)].exchange(-1.0);
                if (v >= 0) applyParam(i, v);
            }
        }
    } else if (loadedAll) {
        applyAudioSlot(0, audioSlots[audioSceneA]);
        applyAudioSlot(1, audioSlots[audioSceneB]);
    }
    if (dataDirty.load(std::memory_order_acquire) && !dataLock.test_and_set(std::memory_order_acquire)) {
        uint8_t actSlot = activeAudioSlot();
        audioSlots[actSlot].data = dataPending;
        audioSlots[actSlot].used = true;
        audioMirrorMask |= (uint16_t)(1u << actSlot);
        if (inf->dataLoad && (!inf->sceneMorph || (audioEditSide == 1) == morphLoadedB || audioSceneA == audioSceneB)) {
            inf->dataLoad(stA, dataPending.data());
        }
        toEngine->tail.store(dataSkip, std::memory_order_release); // the audio thread reads the queue
        dataDirty.store(false);
        dataLock.clear(std::memory_order_release);
    }
    if (toEngine && !dataDirty.load(std::memory_order_acquire)) { // after a hand-over: edits since
        uint8_t c[GF_ENGINE_CMD];
        uint8_t actSlot = activeAudioSlot();
        bool liveOnEngine = !inf->sceneMorph || (audioEditSide == 1) == morphLoadedB || audioSceneA == audioSceneB;
        while (toEngine->pop(c)) {
            if (inf->dataCommand && !audioSlots[actSlot].data.empty()) {
                inf->dataCommand(audioSlots[actSlot].data.data(), c);
                audioSlots[actSlot].used = true;
                audioMirrorMask |= (uint16_t)(1u << actSlot);
            }
            if (liveOnEngine) inf->engine->command(stA, c);
        }
    }
    if (patternsDirty.load(std::memory_order_acquire) && !pendingLock.test_and_set(std::memory_order_acquire)) {
        uint8_t actSlot = activeAudioSlot();
        audioSlots[actSlot].patterns = pendingPatterns;
        audioSlots[actSlot].used = true;
        audioMirrorMask |= (uint16_t)(1u << actSlot);
        gf_host_t* h = gf_scene_host_side(sceneHost.get(), audioEditSide);
        for (int i = 0; i < kParts; i++) mr_plugin_set_pattern(&h->mr, (uint8_t)i, &pendingPatterns[(size_t)i]);
        if (!inf->sceneMorph && audioSceneA == audioSceneB) {
            gf_host_t* h2 = gf_scene_host_side(sceneHost.get(), audioEditSide ^ 1u);
            for (int i = 0; i < kParts; i++) mr_plugin_set_pattern(&h2->mr, (uint8_t)i, &pendingPatterns[(size_t)i]);
        }
        patternsDirty.store(false);
        pendingLock.clear(std::memory_order_release);
    }
    if (destsDirty.load(std::memory_order_acquire) && !pendingLock.test_and_set(std::memory_order_acquire)) {
        uint8_t actSlot = activeAudioSlot();
        audioSlots[actSlot].dests = pendingDests;
        audioSlots[actSlot].destCount = pendingDestCount;
        audioSlots[actSlot].used = true;
        audioMirrorMask |= (uint16_t)(1u << actSlot);
        gf_host_t* h = gf_scene_host_side(sceneHost.get(), audioEditSide);
        mr_plugin_set_dests(&h->mr, pendingDests.data(), pendingDestCount);
        if (!inf->sceneMorph && audioSceneA == audioSceneB) {
            gf_host_t* h2 = gf_scene_host_side(sceneHost.get(), audioEditSide ^ 1u);
            mr_plugin_set_dests(&h2->mr, pendingDests.data(), pendingDestCount);
        }
        destsDirty.store(false);
        pendingLock.clear(std::memory_order_release);
    }
    if (extraDirty.load(std::memory_order_acquire) && !pendingLock.test_and_set(std::memory_order_acquire)) {
        uint8_t actSlot = activeAudioSlot();
        audioSlots[actSlot].extra = pendingExtra;
        audioSlots[actSlot].used = true;
        audioMirrorMask |= (uint16_t)(1u << actSlot);
        if (inf->extraRead && !pendingExtra.empty()) {
            inf->extraRead(audioEditSide == 0 || inf->sceneMorph ? stA : stB, pendingExtra.data(), pendingExtra.size());
            if (!inf->sceneMorph && audioSceneA == audioSceneB) {
                inf->extraRead(audioEditSide == 0 ? stB : stA, pendingExtra.data(), pendingExtra.size());
            }
        }
        extraDirty.store(false);
        pendingLock.clear(std::memory_order_release);
    }
}

static mr_plugin_event_t ctrlToMidi(ParamID id, int32 offset, ParamValue v)
{
    int ch = (int)(id - kMidi0) / kMidiCtrls, c = (int)(id - kMidi0) % kMidiCtrls;
    uint32_t at = (uint32_t)(offset > 0 ? offset : 0);
    int v7 = (int)std::lround(v * 127.0);
    if (c == kPitchBend) {
        int v14 = (int)std::lround(v * 16383.0);
        return {at, 3, {(uint8_t)(0xE0 | ch), (uint8_t)(v14 & 0x7F), (uint8_t)(v14 >> 7)}, 0};
    }
    if (c == kAfterTouch) return {at, 2, {(uint8_t)(0xD0 | ch), (uint8_t)v7, 0}, 0};
    if (c == kCtrlProgramChange) return {at, 2, {(uint8_t)(0xC0 | ch), (uint8_t)v7, 0}, 0};
    return {at, 3, {(uint8_t)(0xB0 | ch), (uint8_t)c, (uint8_t)v7}, 0};
}

void SynthPlugin::readParameterChanges(IParameterChanges* changes)
{
    nCtrl = 0;
    if (!changes) return;
    int32 n = changes->getParameterCount();
    for (int32 i = 0; i < n; i++) {
        IParamValueQueue* q = changes->getParameterData(i);
        if (!q || q->getPointCount() <= 0) continue;
        ParamID id = q->getParameterId();
        int32 offset;
        ParamValue v;
        if (id >= kMidi0 && id < kMidiEnd) {
            for (int32 k = 0; k < q->getPointCount() && nCtrl < ctrlEvents.size(); k++) {
                if (q->getPoint(k, offset, v) == kResultTrue) ctrlEvents[nCtrl++] = ctrlToMidi(id, offset, v);
            }
            continue;
        }
        // settings: every point in order, at the block start (a press + release in one block counts)
        for (int32 k = 0; k < q->getPointCount(); k++) {
            if (q->getPoint(k, offset, v) == kResultTrue) applyParam(id, v);
        }
    }
}

void SynthPlugin::readTransport(const ProcessContext* ctx)
{
    if (!ctx) return;
    if (ctx->sampleRate > 0) projSec = (double)ctx->projectTimeSamples / ctx->sampleRate;
    uint32_t usPerQuarter = TRANSPORT_DEFAULT_US_PER_QUARTER;
    if ((ctx->state & ProcessContext::kTempoValid) && ctx->tempo > 0.0)
        usPerQuarter = (uint32_t)std::llround(60000000.0 / ctx->tempo);
    bool hasPosition = (ctx->state & ProcessContext::kProjectTimeMusicValid) != 0;
    double quarters = hasPosition ? std::max(0.0, ctx->projectTimeMusic) : 0.0;
    double exact = quarters * TRANSPORT_PPQ, whole = std::floor(exact);
    uint16_t frac16 = (uint16_t)std::min(65535.0, std::floor((exact - whole) * 65536.0));
    gf_scene_host_set_transport(sceneHost.get(), usPerQuarter, hasPosition, (uint32_t)(uint64_t)whole, frac16,
                                (ctx->state & ProcessContext::kPlaying) != 0);
}

static uint8 toVelocity(float v, bool on)
{
    int vel = std::clamp((int)std::lround(v * 127.0f), on ? 1 : 0, 127);
    return (uint8)vel;
}

uint32 SynthPlugin::readEvents(IEventList* list, uint32 first)
{
    uint32 n = first;
    int32 count = list ? list->getEventCount() : 0;
    for (int32 i = 0; i < count && n < kMaxIn; i++) {
        Event e {};
        if (list->getEvent(i, e) != kResultOk) continue;
        mr_plugin_event_t& m = inEvents[n];
        m.offset = (uint32_t)(e.sampleOffset > 0 ? e.sampleOffset : 0);
        m.len = 3;
        m.port = 0;
        if (e.type == Event::kNoteOnEvent && e.noteOn.pitch >= 0 && e.noteOn.pitch < 128) {
            m.data[0] = (uint8)(0x90 | (e.noteOn.channel & 0x0F));
            m.data[1] = (uint8)e.noteOn.pitch;
            m.data[2] = toVelocity(e.noteOn.velocity, true);
            meter.lastNote.store(e.noteOn.pitch, std::memory_order_relaxed);
        } else if (e.type == Event::kNoteOffEvent && e.noteOff.pitch >= 0 && e.noteOff.pitch < 128) {
            m.data[0] = (uint8)(0x80 | (e.noteOff.channel & 0x0F));
            m.data[1] = (uint8)e.noteOff.pitch;
            m.data[2] = toVelocity(e.noteOff.velocity, false);
        } else {
            continue; // controllers arrive as parameters (IMidiMapping)
        }
        n++;
    }
    for (uint32 i = 1; i < n; i++) { // stable insertion sort by offset
        mr_plugin_event_t e = inEvents[i];
        uint32 j = i;
        for (; j > 0 && inEvents[j - 1].offset > e.offset; j--) inEvents[j] = inEvents[j - 1];
        inEvents[j] = e;
    }
    return n;
}

// midi-ranger's MIDI -> the host's event outputs (bus = its port - 1).
static void writeEvents(IEventList* list, const mr_plugin_event_t* events, uint32 n, int32 base)
{
    if (!list) return;
    for (uint32 i = 0; i < n; i++) {
        const mr_plugin_event_t& m = events[i];
        Event e {};
        uint8 type = m.data[0] & 0xF0, ch = m.data[0] & 0x0F;
        switch (type) {
        case 0x90:
        case 0x80:
            if (type == 0x90 && m.data[2] > 0) {
                e.type = Event::kNoteOnEvent;
                e.noteOn = {(int16)ch, (int16)m.data[1], 0.f, m.data[2] / 127.f, 0, -1};
            } else {
                e.type = Event::kNoteOffEvent;
                e.noteOff = {(int16)ch, (int16)m.data[1], m.data[2] / 127.f, -1, 0.f};
            }
            break;
        case 0xA0:
            e.type = Event::kPolyPressureEvent;
            e.polyPressure = {(int16)ch, (int16)m.data[1], m.data[2] / 127.f, -1};
            break;
        case 0xB0: Helpers::initLegacyMIDICCOutEvent(e, m.data[1], ch, (int8)m.data[2]); break;
        case 0xC0: Helpers::initLegacyMIDICCOutEvent(e, kCtrlProgramChange, ch, (int8)m.data[1]); break;
        case 0xD0: Helpers::initLegacyMIDICCOutEvent(e, kAfterTouch, ch, (int8)m.data[1]); break;
        case 0xE0: Helpers::initLegacyMIDICCOutEvent(e, kPitchBend, ch, (int8)m.data[1], (int8)m.data[2]); break;
        default: continue;
        }
        e.busIndex = m.port;
        e.sampleOffset = base + (int32)m.offset;
        e.flags = Event::kIsLive;
        list->addEvent(e);
    }
}

// The sidechain buses' audio for frames [pos, pos + n) -> the engine (gf_host_audio_in). Missing,
// inactive or silent buses read as silence. Returns whether anything was handed over.
bool SynthPlugin::auxInputs(ProcessData& data, int32 pos, int32 n)
{
    const float* in[2 * GF_MOD_INS] = {};
    bool any = false;
    for (int k = 0; k < GF_MOD_INS; k++) {
        int32 b = 1 + k; // bus 0: the unused main input
        if (b >= data.numInputs || !data.inputs) break;
        const AudioBusBuffers& bus = data.inputs[b];
        if (bus.numChannels < 1) continue;
        uint64 all = bus.numChannels >= 64 ? ~(uint64)0 : (((uint64)1 << bus.numChannels) - 1);
        if ((bus.silenceFlags & all) == all) continue;
        for (int c = 0; c < 2; c++) {
            int32 ch = c < bus.numChannels ? c : 0; // mono: L = R
            if (data.symbolicSampleSize == kSample64) {
                if (!bus.channelBuffers64 || !bus.channelBuffers64[ch] || auxBuf[2 * k + c].size() < (size_t)n) continue;
                const double* src = bus.channelBuffers64[ch] + pos;
                float* dst = auxBuf[2 * k + c].data();
                for (int32 i = 0; i < n; i++) dst[i] = (float)src[i];
                in[2 * k + c] = dst;
            } else {
                if (!bus.channelBuffers32 || !bus.channelBuffers32[ch]) continue;
                in[2 * k + c] = bus.channelBuffers32[ch] + pos;
            }
            any = true;
        }
    }
    if (any) gf_scene_host_audio_in(sceneHost.get(), in, (uint32_t)n);
    return any;
}

// Out 2..8 for frames [pos, pos + n): the host's buffers (32-bit) or ours (64-bit), zeroed and
// filled by the engine. Returns whether any were handed over.
bool SynthPlugin::auxOutputs(ProcessData& data, int32 pos, int32 n)
{
    float* out[2 * GF_AUX_OUTS] = {};
    bool any = false;
    for (int k = 0; k < GF_AUX_OUTS; k++) {
        int32 b = 1 + k;
        if (b >= data.numOutputs || !data.outputs) break;
        AudioBusBuffers& bus = data.outputs[b];
        bus.silenceFlags = 0;
        for (int c = 0; c < 2 && c < bus.numChannels; c++) {
            if (data.symbolicSampleSize == kSample64) {
                if (!bus.channelBuffers64 || !bus.channelBuffers64[c]) continue;
                if (outBuf[2 * k + c].size() < (size_t)n) { // not set up for 64-bit: silence, never garbage
                    std::fill_n(bus.channelBuffers64[c] + pos, n, 0.0);
                    continue;
                }
                out[2 * k + c] = outBuf[2 * k + c].data();
            } else {
                if (!bus.channelBuffers32 || !bus.channelBuffers32[c]) continue;
                out[2 * k + c] = bus.channelBuffers32[c] + pos;
            }
            any = true;
        }
    }
    if (any) gf_scene_host_audio_out(sceneHost.get(), out, (uint32_t)n);
    return any;
}

void SynthPlugin::auxOutputsDone(ProcessData& data, int32 pos, int32 n)
{
    gf_scene_host_audio_out(sceneHost.get(), nullptr, 0);
    if (data.symbolicSampleSize != kSample64) return;
    for (int k = 0; k < GF_AUX_OUTS && 1 + k < data.numOutputs; k++) {
        AudioBusBuffers& bus = data.outputs[1 + k];
        for (int c = 0; c < 2 && c < bus.numChannels; c++) {
            if (!bus.channelBuffers64 || !bus.channelBuffers64[c] || outBuf[2 * k + c].size() < (size_t)n) continue;
            const float* src = outBuf[2 * k + c].data();
            double* dst = bus.channelBuffers64[c] + pos;
            for (int32 i = 0; i < n; i++) dst[i] = src[i];
        }
    }
}

tresult PLUGIN_API SynthPlugin::process(ProcessData& data)
{
    applyPending();
    readParameterChanges(data.inputParameterChanges);
    readTransport(data.processContext);
    std::copy(ctrlEvents.begin(), ctrlEvents.begin() + nCtrl, inEvents.begin());
    uint8_t um[GF_ENGINE_CMD];
    while (nCtrl < ctrlEvents.size() && uiMidi.pop(um)) // the editor's notes, at the block's start
        inEvents[nCtrl++] = {0, (uint8_t)((um[0] & 0xF0) == 0xC0 || (um[0] & 0xF0) == 0xD0 ? 2 : 3), {um[0], um[1], um[2]}, 0};
    uint32 nIn = readEvents(data.inputEvents, nCtrl);
    if (nIn > nCtrl) meter.midiIn.fetch_add(1, std::memory_order_relaxed);
    int32 frames = data.numSamples;
    if (frames <= 0 || data.numOutputs < 1) {
        // a flush: still take the events
        uint32 m = gf_scene_host_process_midi(sceneHost.get(), inEvents.data(), nIn, bufL.data(), bufR.data(), 0,
                                              outEvents.data(), (uint32)outEvents.size());
        writeEvents(data.outputEvents, outEvents.data(), m, 0);
        return kResultOk;
    }
    // In chunks of our buffer (hosts keep to maxSamplesPerBlock; this is a safety net).
    uint32 ev = 0;
    for (int32 pos = 0; pos < frames;) {
        int32 n = std::min<int32>(frames - pos, (int32)bufL.size());
        uint32 first = ev;
        while (ev < nIn && (int32)inEvents[ev].offset < pos + n) {
            inEvents[ev].offset = inEvents[ev].offset > (uint32_t)pos ? inEvents[ev].offset - (uint32_t)pos : 0;
            ev++;
        }
        bool aux = hasAudioIn && auxInputs(data, pos, n);
        bool outs = hasAudioOut && auxOutputs(data, pos, n);
        uint32 m = gf_scene_host_process_midi(sceneHost.get(), inEvents.data() + first, ev - first, bufL.data(),
                                              bufR.data(), (uint32_t)n, outEvents.data(), (uint32)outEvents.size());
        if (aux) gf_scene_host_audio_in(sceneHost.get(), nullptr, 0);
        if (outs) auxOutputsDone(data, pos, n);
        writeEvents(data.outputEvents, outEvents.data(), m, pos);
        AudioBusBuffers& out = data.outputs[0];
        for (int32 c = 0; c < out.numChannels && c < 2; c++) {
            const float* src = c == 0 ? bufL.data() : bufR.data();
            if (data.symbolicSampleSize == kSample64) {
                double* dst = out.channelBuffers64[c] + pos;
                for (int32 i = 0; i < n; i++) dst[i] = src[i];
            } else {
                std::memcpy(out.channelBuffers32[c] + pos, src, (size_t)n * sizeof(float));
            }
        }
        uint32_t w = scopePos.load(std::memory_order_relaxed);
        for (int32 i = 0; i < n; i++, w++) {
            scopeL[w % kScopeLen].store(bufL[i], std::memory_order_relaxed);
            scopeR[w % kScopeLen].store(bufR[i], std::memory_order_relaxed);
        }
        scopePos.store(w, std::memory_order_release);
        pos += n;
    }
    publish(frames);
    return kResultOk;
}

static void raise(std::atomic<float>& a, float v)
{
    if (v > a.load(std::memory_order_relaxed)) a.store(v, std::memory_order_relaxed);
}

void SynthPlugin::publish(int32 frames)
{
    if (inf->engine->status_ex && inf->statusExCount > 0) {
        uint32_t n = gf_scene_host_status_ex(sceneHost.get(), exBuf.data(),
                                             (uint32_t)std::min<size_t>(exBuf.size(), (size_t)inf->statusExCount));
        for (uint32_t i = 0; i < n; i++) {
            if ((int)i < inf->statusExPeaks) raise(meter.ex[i], exBuf[i]);
            else meter.ex[i].store(exBuf[i], std::memory_order_relaxed);
        }
        int64_t now = wallNs();
        uint32_t h = exHead.load(std::memory_order_relaxed);
        if (!exShown.empty() && h - exTail.load(std::memory_order_acquire) < kExFrames) { // full: the editor is closed
            size_t m = exShown.size();
            std::copy(exBuf.begin() + inf->statusExPeaks, exBuf.begin() + inf->statusExPeaks + (ptrdiff_t)m,
                      exRing.begin() + (ptrdiff_t)((h % kExFrames) * m));
            exStamp[h % kExFrames] = now;
            exHead.store(h + 1, std::memory_order_release);
        }
        procSec.store(projSec + (double)frames / (double)rate.load(std::memory_order_relaxed), std::memory_order_relaxed);
        procWall.store(now, std::memory_order_relaxed);
    }
    if (fromEngine && inf->engine->command_out) {
        uint8_t c[64 * GF_ENGINE_CMD];
        uint8_t liveSlot = inf->sceneMorph ? (morphLoadedB ? audioSceneB : audioSceneA) : activeAudioSlot();
        for (;;) {
            uint32_t n = inf->engine->command_out(stA, c, 64);
            for (uint32_t i = 0; i < n; i++) {
                const uint8_t* cmd = c + i * GF_ENGINE_CMD;
                if (inf->dataCommand && !audioSlots[liveSlot].data.empty()) {
                    inf->dataCommand(audioSlots[liveSlot].data.data(), cmd);
                    audioSlots[liveSlot].used = true;
                    audioMirrorMask |= (uint16_t)(1u << liveSlot);
                }
                if (liveSlot == activeAudioSlot()) fromEngine->push(cmd);
            }
            if (n < 64) break;
        }
    }
    gf_engine_status_t s;
    gf_scene_host_status(sceneHost.get(), &s);
    for (int p = 0; p < kParts; p++) {
        raise(meter.partPeak[p], s.part_peak[p]);
        meter.partVoices[p].store(s.part_voices[p], std::memory_order_relaxed);
    }
    raise(meter.outPeak[0], s.out_peak[0]);
    raise(meter.outPeak[1], s.out_peak[1]);
    if (s.out_peak[0] >= 0.999f || s.out_peak[1] >= 0.999f) meter.clips.fetch_add(1, std::memory_order_relaxed);
    meter.chainsUsed.store(s.chains_used, std::memory_order_relaxed);
    meter.chainsTotal.store(s.chains_total, std::memory_order_relaxed);
    meter.steals.store(s.steals, std::memory_order_relaxed);
    const gf_host_t* actHost = gf_scene_host_side_c(sceneHost.get(), audioEditSide);
    const chord_harmony_t* h = app_harmony(&actHost->mr.app);
    uint64_t packed = (uint64_t)h->count | (uint64_t)h->root << 8 | (uint64_t)(uint8_t)h->inversion << 16;
    for (int i = 0; i < CHORD_MAX_VOICES; i++) packed |= (uint64_t)h->intervals[i] << (24 + 8 * i);
    meter.harmony.store(actHost->ranger && h->count ? packed : 0, std::memory_order_relaxed);
    uint32_t rev = mr_plugin_pattern_rev(&actHost->mr);
    if (rev != publishedRev) {
        const chord_pattern_t* src[kParts];
        for (int i = 0; i < kParts; i++) src[i] = mr_plugin_pattern(&actHost->mr, (uint8_t)i);
        if (snapshot.tryWrite(src, false)) publishedRev = rev;
        uint8_t actSlot = activeAudioSlot();
        for (int i = 0; i < kParts; i++) audioSlots[actSlot].patterns[(size_t)i] = *src[i];
        audioSlots[actSlot].used = true;
        audioMirrorMask |= (uint16_t)(1u << actSlot);
    }
    if (audioMirrorMask && !sceneLock.test_and_set(std::memory_order_acquire)) {
        for (uint8_t sl = 0; sl < GF_SCENE_COUNT; sl++) {
            if ((audioMirrorMask >> sl) & 1u) mirrorSlots[sl] = audioSlots[sl];
        }
        mirrorSlotMask.fetch_or(audioMirrorMask, std::memory_order_release);
        audioMirrorMask = 0;
        sceneLock.clear(std::memory_order_release);
    }
}

int SynthPlugin::scopeRead(float* l, float* r, int n) const
{
    uint32_t end = scopePos.load(std::memory_order_acquire);
    n = std::min(n, kScopeLen);
    for (int i = 0; i < n; i++) {
        uint32_t k = (end - (uint32_t)n + (uint32_t)i) % kScopeLen;
        l[i] = scopeL[k].load(std::memory_order_relaxed);
        r[i] = scopeR[k].load(std::memory_order_relaxed);
    }
    return n;
}

size_t SynthPlugin::chordName(char* buf, size_t cap) const
{
    uint64_t h = meter.harmony.load(std::memory_order_relaxed);
    chord_harmony_t hm {};
    hm.count = (uint8_t)(h & 0xFF);
    hm.root = (uint8_t)(h >> 8);
    hm.inversion = (int8_t)(uint8_t)(h >> 16);
    for (int i = 0; i < CHORD_MAX_VOICES; i++) hm.intervals[i] = (uint8_t)(h >> (24 + 8 * i));
    return mr_panel_chord_name(&hm, buf, cap);
}

// ---- state -------------------------------------------------------------------------------
std::vector<uint8_t> SynthPlugin::extraNow(void* engineState)
{
    std::vector<uint8_t> b;
    if (!inf->extraWrite || !engineState) return b;
    b.resize(GF_PRESET_MAX);
    b.resize(inf->extraWrite(engineState, b.data(), b.size()));
    return b;
}

void SynthPlugin::setDests(const app_dest_t* d, uint8_t n)
{
    destCount = n > APP_MAX_DESTS ? APP_MAX_DESTS : n;
    std::copy(d, d + destCount, dests.begin());
    if (!inSetState) {
        uint8_t s = activeUiSlot();
        uiSlots[s].destCount = destCount;
        uiSlots[s].dests = dests;
        uiSlots[s].used = true;
    }
    while (pendingLock.test_and_set(std::memory_order_acquire)) {}
    pendingDests = dests;
    pendingDestCount = destCount;
    destsDirty.store(true, std::memory_order_release);
    pendingLock.clear(std::memory_order_release);
}

void SynthPlugin::setPendingPatterns(const std::array<chord_pattern_t, kParts>& pats)
{
    if (!inSetState) {
        uint8_t s = activeUiSlot();
        uiSlots[s].patterns = pats;
        uiSlots[s].used = true;
    }
    while (pendingLock.test_and_set(std::memory_order_acquire)) {}
    pendingPatterns = pats;
    patternsDirty.store(true, std::memory_order_release);
    pendingLock.clear(std::memory_order_release);
    const chord_pattern_t* src[kParts];
    for (int i = 0; i < kParts; i++) src[i] = &pats[i];
    snapshot.tryWrite(src, true);
}

void SynthPlugin::setPendingExtra(const std::vector<uint8_t>& blob)
{
    extraUi = blob;
    if (!inSetState) {
        uint8_t s = activeUiSlot();
        uiSlots[s].extra = blob;
        uiSlots[s].used = true;
    }
    while (pendingLock.test_and_set(std::memory_order_acquire)) {}
    pendingExtra = blob;
    extraDirty.store(true, std::memory_order_release);
    pendingLock.clear(std::memory_order_release);
}

tresult PLUGIN_API SynthPlugin::getState(IBStream* state)
{
    pullMirrorSlots();
    uint8_t sA = (uint8_t)std::clamp((int)std::lround(current[slot(kSceneA)].load() * (GF_SCENE_COUNT - 1)), 0,
                                     GF_SCENE_COUNT - 1);
    uint8_t sB = (uint8_t)std::clamp((int)std::lround(current[slot(kSceneB)].load() * (GF_SCENE_COUNT - 1)), 0,
                                     GF_SCENE_COUNT - 1);
    uint8_t ed = current[slot(kSceneEdit)].load() >= 0.5 ? 1u : 0u;
    uint8_t actSlot = ed == 0 ? sA : sB;
    captureUiIntoSlot(actSlot, true);

    IBStreamer s(state, kLittleEndian);
    s.writeInt32(kStateVersion);
    std::string name = inf->engine->name;
    s.writeInt32((int32)name.size());
    s.writeRaw(name.data(), (int32)name.size());
    std::vector<int32> ids;
    for (ParamID u = 0; u < storedEnd; u++) {
        int32 i = (int32)u;
        if (!stored(u) || !getParameterObject(u)) continue;
        if (u >= kRanger0 && u < kMidi0) {
            const param_desc_t* d = param_find((uint16_t)(i - kRanger0), nullptr);
            if (d && (d->flags & PARAM_FLAG_MOMENTARY)) continue; // never saved
        }
        ids.push_back(i);
    }
    s.writeInt32((int32)ids.size());
    for (int32 id : ids) {
        s.writeInt32(id);
        s.writeDouble(current[slot((ParamID)id)].load());
    }
    s.writeInt32(destCount);
    for (int i = 0; i < destCount; i++) {
        s.writeInt8((int8)dests[i].part);
        s.writeInt8((int8)dests[i].port);
        s.writeInt8((int8)dests[i].channel);
        s.writeInt8(dests[i].octave);
    }
    std::array<chord_pattern_t, kParts> pats;
    snapshot.read(pats);
    s.writeInt32(kParts);
    for (const chord_pattern_t& pat : pats) {
        std::array<uint8_t, SETTINGS_PATTERN_MAX_BYTES> buf;
        size_t n = settings_write_pattern(&pat, buf.data(), buf.size());
        s.writeInt32((int32)n);
        s.writeRaw(buf.data(), (int32)n);
    }
    s.writeInt32((int32)extraUi.size());
    if (!extraUi.empty()) s.writeRaw(extraUi.data(), (int32)extraUi.size());
    if (!dataUi.empty() && inf->dataWrite) { // the sequencer's data, after everything else
        syncData();
        std::vector<uint8_t> buf(dataUi.size() + 65536);
        size_t n = inf->dataWrite(dataUi.data(), buf.data(), buf.size());
        s.writeInt32((int32)n);
        if (n) s.writeRaw(buf.data(), (int32)n);
    }
    // Optional "SCEN" trailer: 16-slot global Scene bank (backwards-compatible with older loaders).
    s.writeRaw("SCEN", 4);
    s.writeInt32(1); // scene bank version
    s.writeInt32(GF_SCENE_COUNT);
    for (uint8_t sl = 0; sl < GF_SCENE_COUNT; sl++) {
        const SceneSlot& sc = uiSlots[sl];
        s.writeInt8(sc.used ? 1 : 0);
        if (!sc.used) continue;
        std::vector<std::pair<int32, double>> diff;
        if (sc.params.size() == current.size()) {
            for (int32 id : ids) {
                if (isSceneParam((ParamID)id) || (ParamID)id == kEditPart) continue;
                Parameter* p = getParameterObject((ParamID)id);
                double val = sc.params[slot((ParamID)id)];
                if (p && std::fabs(val - p->getInfo().defaultNormalizedValue) > 1e-9) {
                    diff.emplace_back(id, val);
                }
            }
        }
        s.writeInt32((int32)diff.size());
        for (const auto& kv : diff) {
            s.writeInt32(kv.first);
            s.writeDouble(kv.second);
        }
        s.writeInt32(sc.destCount);
        for (int i = 0; i < sc.destCount; i++) {
            s.writeInt8((int8)sc.dests[(size_t)i].part);
            s.writeInt8((int8)sc.dests[(size_t)i].port);
            s.writeInt8((int8)sc.dests[(size_t)i].channel);
            s.writeInt8(sc.dests[(size_t)i].octave);
        }
        s.writeInt32(inf->ranger ? kParts : 0);
        if (inf->ranger) {
            for (const chord_pattern_t& pat : sc.patterns) {
                std::array<uint8_t, SETTINGS_PATTERN_MAX_BYTES> buf;
                size_t n = settings_write_pattern(&pat, buf.data(), buf.size());
                s.writeInt32((int32)n);
                s.writeRaw(buf.data(), (int32)n);
            }
        }
        s.writeInt32((int32)sc.extra.size());
        if (!sc.extra.empty()) s.writeRaw(sc.extra.data(), (int32)sc.extra.size());
        if (!sc.data.empty() && inf->dataWrite) {
            std::vector<uint8_t> buf(sc.data.size() + 65536);
            size_t n = inf->dataWrite(sc.data.data(), buf.data(), buf.size());
            s.writeInt32((int32)n);
            if (n) s.writeRaw(buf.data(), (int32)n);
        } else {
            s.writeInt32(0);
        }
    }
    return kResultOk;
}

tresult PLUGIN_API SynthPlugin::setState(IBStream* state)
{
    IBStreamer s(state, kLittleEndian);
    int32 version = 0, len = 0;
    if (!s.readInt32(version) || version < 1 || !s.readInt32(len) || len < 0 || len > 64) return kResultFalse;
    std::string name((size_t)len, '\0');
    if (s.readRaw(name.data(), len) != len || name != inf->engine->name) return kResultFalse;
    int32 count = 0;
    if (!s.readInt32(count) || count < 0) return kResultFalse;
    // Anything the project doesn't mention goes back to its default.
    std::vector<double> v(current.size(), -1.0);
    for (int32 i = 0; i < count; i++) {
        int32 id = 0;
        double x = 0;
        if (!s.readInt32(id) || !s.readDouble(x)) return kResultFalse;
        if (id >= 0 && stored((ParamID)id)) v[slot((ParamID)id)] = std::clamp(x, 0.0, 1.0);
    }
    inSetState = true;
    for (ParamID i = 0; i < storedEnd; i++) {
        if (!stored(i)) continue;
        Parameter* p = getParameterObject(i);
        if (!p) continue;
        double x = v[slot(i)] >= 0 ? v[slot(i)] : p->getInfo().defaultNormalizedValue;
        pending[slot(i)].store(x);
        current[slot(i)].store(x);
        SingleComponentEffect::setParamNormalized(i, x);
    }
    std::array<app_dest_t, APP_MAX_DESTS> d {};
    int32 n = 0;
    if (s.readInt32(n) && n >= 0 && n <= APP_MAX_DESTS) {
        for (int32 i = 0; i < n; i++) {
            int8 part = 0, port = 0, ch = 0, oct = 0;
            if (!s.readInt8(part) || !s.readInt8(port) || !s.readInt8(ch) || !s.readInt8(oct)) {
                n = i;
                break;
            }
            d[(size_t)i] = {(uint8_t)part, (uint8_t)port, (uint8_t)ch, oct};
        }
        setDests(d.data(), (uint8_t)n);
    }
    std::array<chord_pattern_t, kParts> pats {};
    int32 parts = 0;
    if (s.readInt32(parts) && parts >= 0) {
        for (int32 i = 0; i < parts; i++) {
            int32 k = 0;
            if (!s.readInt32(k) || k < 0 || k > (int32)SETTINGS_PATTERN_MAX_BYTES) break;
            std::array<uint8_t, SETTINGS_PATTERN_MAX_BYTES> buf;
            if (s.readRaw(buf.data(), k) != k) break;
            if (i < kParts && !settings_read_pattern(&pats[(size_t)i], buf.data(), (size_t)k)) pats[(size_t)i] = {};
        }
    }
    setPendingPatterns(pats);
    int32 extra = 0;
    if (s.readInt32(extra) && extra > 0 && extra <= GF_PRESET_MAX) {
        std::vector<uint8_t> blob((size_t)extra);
        if (s.readRaw(blob.data(), extra) == extra) setPendingExtra(blob);
    }
    if (!dataUi.empty()) { // the sequencer's data (none in the project: empty, as a new one)
        std::vector<uint8_t> fresh(dataUi.size());
        inf->dataInit(fresh.data());
        int32 dn = 0;
        if (s.readInt32(dn) && dn > 0 && dn <= (int32)(dataUi.size() + 65536)) {
            std::vector<uint8_t> buf((size_t)dn);
            if (s.readRaw(buf.data(), dn) == dn && inf->dataRead && !inf->dataRead(fresh.data(), buf.data(), buf.size()))
                inf->dataInit(fresh.data());
        }
        setData(fresh.data());
    }

    // Build default SceneSlot template, then read optional "SCEN" bank trailer if present.
    SceneSlot defSlot {};
    defSlot.params.assign(current.size(), 0.0);
    for (ParamID i = 0; i < storedEnd; i++) {
        if (!stored(i)) continue;
        if (Parameter* p = getParameterObject(i)) defSlot.params[slot(i)] = p->getInfo().defaultNormalizedValue;
    }
    app_config_t defc {};
    gf_host_ranger_default_dests(&defc);
    defSlot.destCount = defc.dest_count;
    std::copy(defc.dest, defc.dest + defc.dest_count, defSlot.dests.begin());
    defSlot.extra = extraNow(stA);
    if (!dataUi.empty()) {
        defSlot.data.assign(dataUi.size(), 0);
        inf->dataInit(defSlot.data.data());
    }
    for (uint8_t sl = 0; sl < GF_SCENE_COUNT; sl++) {
        uiSlots[sl] = defSlot;
        uiSlots[sl].used = false;
    }
    uiSceneA = (uint8_t)std::clamp((int)std::lround(getParamNormalized(kSceneA) * (GF_SCENE_COUNT - 1)), 0,
                                   GF_SCENE_COUNT - 1);
    uiSceneB = (uint8_t)std::clamp((int)std::lround(getParamNormalized(kSceneB) * (GF_SCENE_COUNT - 1)), 0,
                                   GF_SCENE_COUNT - 1);
    uiEditSide = getParamNormalized(kSceneEdit) >= 0.5 ? 1u : 0u;

    char magic[4] = {};
    int32 sver = 0, scount = 0;
    if (s.readRaw(magic, 4) == 4 && std::memcmp(magic, "SCEN", 4) == 0 && s.readInt32(sver) && sver >= 1 &&
        s.readInt32(scount) && scount > 0 && scount <= GF_SCENE_COUNT) {
        for (int32 sl = 0; sl < scount; sl++) {
            int8 used = 0;
            if (!s.readInt8(used)) break;
            if (!used) continue;
            SceneSlot sc = defSlot;
            sc.used = true;
            int32 np = 0;
            if (!s.readInt32(np) || np < 0) break;
            for (int32 k = 0; k < np; k++) {
                int32 pid = 0;
                double val = 0;
                if (!s.readInt32(pid) || !s.readDouble(val)) break;
                if (pid >= 0 && stored((ParamID)pid)) sc.params[slot((ParamID)pid)] = std::clamp(val, 0.0, 1.0);
            }
            int32 dn = 0;
            if (s.readInt32(dn) && dn >= 0 && dn <= APP_MAX_DESTS) {
                sc.destCount = (uint8_t)dn;
                for (int32 k = 0; k < dn; k++) {
                    int8 pa = 0, po = 0, ch = 0, oc = 0;
                    if (!s.readInt8(pa) || !s.readInt8(po) || !s.readInt8(ch) || !s.readInt8(oc)) break;
                    sc.dests[(size_t)k] = {(uint8_t)pa, (uint8_t)po, (uint8_t)ch, oc};
                }
            }
            int32 pn = 0;
            if (s.readInt32(pn) && pn >= 0) {
                for (int32 k = 0; k < pn; k++) {
                    int32 b = 0;
                    if (!s.readInt32(b) || b < 0 || b > (int32)SETTINGS_PATTERN_MAX_BYTES) break;
                    std::array<uint8_t, SETTINGS_PATTERN_MAX_BYTES> buf;
                    if (s.readRaw(buf.data(), b) != b) break;
                    if (k < kParts && !settings_read_pattern(&sc.patterns[(size_t)k], buf.data(), (size_t)b))
                        sc.patterns[(size_t)k] = {};
                }
            }
            int32 en = 0;
            if (s.readInt32(en) && en >= 0 && en <= GF_PRESET_MAX) {
                sc.extra.resize((size_t)en);
                if (en > 0) s.readRaw(sc.extra.data(), en);
            }
            int32 qn = 0;
            if (s.readInt32(qn) && qn > 0 && !dataUi.empty() && qn <= (int32)(dataUi.size() + 65536)) {
                std::vector<uint8_t> buf((size_t)qn);
                if (s.readRaw(buf.data(), qn) == qn && inf->dataRead) {
                    if (!inf->dataRead(sc.data.data(), buf.data(), buf.size())) inf->dataInit(sc.data.data());
                }
            }
            uiSlots[(size_t)sl] = std::move(sc);
        }
    }
    // Always sync active slot from the top-level v1 active state (backwards compatibility).
    captureUiIntoSlot(activeUiSlot(), false);
    pushAllPendingSlots();
    inSetState = false;
    stateDirty.store(true);
    if (openEditor) openEditor->stateLoaded();
    return kResultOk;
}

void SynthPlugin::playMidi(uint8_t status, uint8_t d1, uint8_t d2)
{
    uint8_t c[GF_ENGINE_CMD] = {status, d1, d2};
    uiMidi.push(c);
}

// ---- sequencer data ------------------------------------------------------------------------
void SynthPlugin::handData()
{
    while (dataLock.test_and_set(std::memory_order_acquire)) {}
    dataPending = dataUi;
    dataSkip = toEngine->head.load(std::memory_order_acquire); // commands before this: in the copy
    dataDirty.store(true, std::memory_order_release);
    dataLock.clear(std::memory_order_release);
}

bool SynthPlugin::syncData()
{
    if (!fromEngine) return false;
    bool any = false;
    uint8_t c[GF_ENGINE_CMD];
    while (fromEngine->pop(c)) {
        inf->dataCommand(dataUi.data(), c);
        any = true;
    }
    if (any) setDirty(true);
    return any;
}

void SynthPlugin::edit(const uint8_t* cmd)
{
    if (dataUi.empty()) return;
    syncData();
    inf->dataCommand(dataUi.data(), cmd);
    if (!inSetState) {
        uint8_t s = activeUiSlot();
        uiSlots[s].data = dataUi;
        uiSlots[s].used = true;
    }
    if (!toEngine->push(cmd)) handData(); // full: hand the whole copy over instead
    setDirty(true);
}

void SynthPlugin::editMany(const std::vector<std::array<uint8_t, GF_ENGINE_CMD>>& cmds)
{
    for (const auto& c : cmds) edit(c.data());
}

void SynthPlugin::setData(const void* data)
{
    if (dataUi.empty()) return;
    syncData();
    std::memcpy(dataUi.data(), data, dataUi.size());
    if (!inSetState) {
        uint8_t s = activeUiSlot();
        uiSlots[s].data = dataUi;
        uiSlots[s].used = true;
    }
    handData();
    setDirty(true);
}

// ---- presets / scenes as SysEx -------------------------------------------------------------
namespace {
struct PresetCtx {
    SynthPlugin* plug;
    std::vector<uint8_t>* extra;
    std::vector<uint8_t>* seqData;
};
} // namespace

void SynthPlugin::collectValues(std::vector<uint8_t>& mrValues)
{
    mrValues.assign(PARAM_ID_END, 0);
    for (size_t i = 0; i < param_count(); i++) {
        const param_desc_t* d = param_at(i);
        for (uint8_t k = 0; k < param_instances(d); k++) {
            uint16_t id = (uint16_t)(d->id + k);
            if (rangerHidden(d)) mrValues[id] = param_default(d, k);
            else mrValues[id] = (uint8_t)std::lround(getParamNormalized(kRanger0 + id) * (d->count - 1));
        }
    }
}

std::vector<uint8_t> SynthPlugin::exportSyx()
{
    if (!dataUi.empty()) syncData();
    std::vector<uint8_t> mrValues;
    collectValues(mrValues);
    app_config_t ranger;
    mr_plugin_board_config(&ranger, mrValues.data(), mrValues.size(), dests.data(), destCount);
    PresetCtx ctx {this, &extraUi, &dataUi};
    gf_preset_io_t io {};
    io.engine = inf->engine->name;
    io.table[0] = engineTable();
    io.table[1] = &gf_host_params;
    io.ctx = &ctx;
    io.get = [](void* c, uint8_t t, uint16_t id) -> float {
        auto* pc = static_cast<PresetCtx*>(c);
        ParamID pid = t == 0 ? engineVst(id) : kHost0 + id;
        uint8_t inst = 0;
        const gf_param_t* p = pc->plug->gfParam(pid, &inst);
        if (!p) return 0.f;
        // Single-scene .syx files do not carry global crossfader / Scene A/B slot selections.
        if (t == 1 && pc->plug->isSceneParam(pid)) return gf_param_default(p, inst);
        return gf_param_to_plain(p, pc->plug->uiNorm(pid));
    };
    io.set = [](void*, uint8_t, uint16_t, float) {};
    if (inf->extraWrite)
        io.extra_write = [](void* c, uint8_t* buf, size_t cap) -> size_t {
            auto* pc = static_cast<PresetCtx*>(c);
            if (pc->extra->empty() || pc->extra->size() > cap) return 0;
            std::memcpy(buf, pc->extra->data(), pc->extra->size());
            return pc->extra->size();
        };
    if (!dataUi.empty() && inf->dataWrite)
        io.data_write = [](void* c, uint8_t* buf, size_t cap) -> size_t {
            auto* pc = static_cast<PresetCtx*>(c);
            return pc->plug->inf->dataWrite(pc->seqData->data(), buf, cap);
        };
    std::vector<uint8_t> blob(GF_PRESET_MAX);
    char name[GF_PRESET_NAME_MAX] = "";
    int part = selectedPart(), patch = patchOf(part);
    if (patch >= 0 && patch < inf->patchCount) std::snprintf(name, sizeof name, "%s", inf->patchNames[patch]);
    size_t n = gf_preset_write(&io, name, inf->ranger ? &ranger : nullptr, blob.data(), blob.size());
    if (!n) return {};
    std::vector<uint8_t> out(GF_PRESET_SYSEX_MAX);
    out.resize(gf_preset_to_sysex(blob.data(), n, out.data(), out.size()));
    if (!inf->ranger) return out;
    // then midi-ranger's patterns, as its own pattern messages (ports 1..16 = parts)
    std::array<chord_pattern_t, kParts> pats;
    snapshot.read(pats);
    for (int p = 0; p < kParts; p++) {
        uint8_t count = 1;
        for (uint8_t c = 0; c < count; c++) {
            uint8_t msg[SETTINGS_PATTERN_SYSEX_MAX];
            size_t m = settings_pattern_to_sysex(&pats[(size_t)p], (uint8_t)(p + 1), c, msg, sizeof msg, &count);
            if (!m) break;
            out.insert(out.end(), msg, msg + m);
        }
    }
    return out;
}

bool SynthPlugin::importSyx(const std::vector<uint8_t>& bytes)
{
    std::vector<uint8_t> blob(GF_PRESET_MAX);
    size_t n = gf_preset_from_sysex(bytes.data(), bytes.size(), blob.data(), blob.size());
    if (!n) return false;
    std::vector<uint8_t> extra;
    std::vector<uint8_t> seqBuf;
    PresetCtx ctx {this, &extra, &seqBuf};
    gf_preset_io_t io {};
    io.engine = inf->engine->name;
    io.table[0] = engineTable();
    io.table[1] = &gf_host_params;
    io.ctx = &ctx;
    io.get = [](void*, uint8_t, uint16_t) -> float { return 0.f; };
    io.set = [](void* c, uint8_t t, uint16_t id, float plain) {
        auto* pc = static_cast<PresetCtx*>(c);
        ParamID pid = t == 0 ? engineVst(id) : kHost0 + id;
        if (t == 1 && pc->plug->isSceneParam(pid)) return; // preserve current xfade / slot / edit side
        if (const gf_param_t* p = pc->plug->gfParam(pid)) {
            double norm = gf_param_to_norm(p, plain);
            if (std::fabs(pc->plug->uiNorm(pid) - norm) > 1e-9) pc->plug->uiEdit(pid, norm);
        }
    };
    io.extra_read = [](void* c, const uint8_t* buf, size_t len) -> bool {
        static_cast<PresetCtx*>(c)->extra->assign(buf, buf + len);
        return true;
    };
    if (!dataUi.empty() && inf->dataRead)
        io.data_read = [](void* c, const uint8_t* buf, size_t len) -> bool {
            static_cast<PresetCtx*>(c)->seqData->assign(buf, buf + len);
            return true;
        };
    app_config_t ranger;
    param_default_config(&ranger);
    bool hasRanger = false;
    if (!gf_preset_read(&io, blob.data(), n, nullptr, inf->ranger ? &ranger : nullptr, &hasRanger)) return false;
    if (hasRanger) {
        for (size_t i = 0; i < param_count(); i++) {
            const param_desc_t* d = param_at(i);
            if (rangerHidden(d) || d->apply == PARAM_APPLY_PLATFORM) continue;
            for (uint8_t k = 0; k < param_instances(d); k++) {
                ParamID pid = kRanger0 + d->id + k;
                double norm = d->count > 1 ? (double)param_get(d, &ranger, k) / (d->count - 1) : 0;
                if (std::fabs(uiNorm(pid) - norm) > 1e-9) uiEdit(pid, norm);
            }
        }
        setDests(ranger.dest, ranger.dest_count);
    }
    if (!extra.empty()) setPendingExtra(extra);
    if (!seqBuf.empty() && !dataUi.empty() && inf->dataRead) {
        std::vector<uint8_t> fresh(dataUi.size());
        inf->dataInit(fresh.data());
        if (inf->dataRead(fresh.data(), seqBuf.data(), seqBuf.size())) setData(fresh.data());
    }
    if (!inf->ranger) {
        setDirty(true);
        return true;
    }
    // midi-ranger's pattern messages, if the file has them
    std::array<chord_pattern_t, kParts> pats;
    snapshot.read(pats);
    std::vector<uint8_t> acc;
    int got = 0;
    for (size_t i = 0; i < bytes.size(); i++) {
        if (bytes[i] != 0xF0) continue;
        size_t end = i;
        while (end < bytes.size() && bytes[end] != 0xF7) end++;
        if (end >= bytes.size()) break;
        uint8_t port = 0, chunk = 0, count = 0;
        uint8_t data[SETTINGS_PATTERN_CHUNK];
        size_t dn = 0;
        if (settings_pattern_chunk(&bytes[i], end - i + 1, &port, &chunk, &count, data, &dn)) {
            if (chunk == 0) acc.clear();
            acc.insert(acc.end(), data, data + dn);
            if (chunk + 1 == count && port >= 1 && port <= kParts) {
                chord_pattern_t pat {};
                if (settings_read_pattern(&pat, acc.data(), acc.size())) {
                    pats[(size_t)port - 1] = pat;
                    got++;
                }
            }
        }
        i = end;
    }
    if (got) setPendingPatterns(pats);
    setDirty(true);
    return true;
}

void SynthPlugin::exportDialog(void* f)
{
    auto* frame = static_cast<VSTGUI::CFrame*>(f);
    std::vector<uint8_t> dump = exportSyx();
    if (dump.empty() || !frame) return;
    auto* sel = VSTGUI::CNewFileSelector::create(frame, VSTGUI::CNewFileSelector::kSelectSaveFile);
    if (!sel) return;
    sel->setTitle("Export preset (SysEx)");
    sel->setDefaultSaveName(inf->syxName);
    sel->addFileExtension(VSTGUI::CFileExtension("SysEx", "syx"));
    sel->run([dump](VSTGUI::CNewFileSelector* s) {
        if (s->getNumSelectedFiles() == 0) return;
        if (FILE* fp = std::fopen(s->getSelectedFile(0), "wb")) {
            std::fwrite(dump.data(), 1, dump.size(), fp);
            std::fclose(fp);
        }
    });
    sel->forget();
}

void SynthPlugin::importDialog(void* f)
{
    auto* frame = static_cast<VSTGUI::CFrame*>(f);
    if (!frame) return;
    auto* sel = VSTGUI::CNewFileSelector::create(frame, VSTGUI::CNewFileSelector::kSelectFile);
    if (!sel) return;
    sel->setTitle("Import preset (SysEx)");
    sel->addFileExtension(VSTGUI::CFileExtension("SysEx", "syx"));
    sel->run([this](VSTGUI::CNewFileSelector* s) {
        if (s->getNumSelectedFiles() == 0) return;
        if (FILE* fp = std::fopen(s->getSelectedFile(0), "rb")) {
            std::vector<uint8_t> bytes;
            uint8_t buf[4096];
            size_t n;
            while ((n = std::fread(buf, 1, sizeof buf, fp)) > 0) bytes.insert(bytes.end(), buf, buf + n);
            std::fclose(fp);
            importSyx(bytes);
        }
    });
    sel->forget();
}

// ---- midi-ranger's panel -------------------------------------------------------------------
mr_panel_host_t SynthPlugin::panelHost()
{
    mr_panel_host_t h {};
    h.ctx = this;
    h.get = panelGet;
    h.set = panelSet;
    h.status = panelStatus;
    h.dests = panelDests;
    h.dest_toggle = panelDestToggle;
    h.dest_octave = panelDestOctave;
    h.port_name = panelPortName;
    h.channel_name = panelChannelName;
    return h;
}

uint8_t SynthPlugin::panelGet(void* ctx, uint16_t id)
{
    auto* p = static_cast<SynthPlugin*>(ctx);
    const param_desc_t* d = param_find(id, nullptr);
    if (!d) return 0;
    if (d == param_by_key("edit.part")) return (uint8_t)p->selectedPart();
    if (rangerHidden(d)) return 0;
    return (uint8_t)std::lround(p->uiNorm(kRanger0 + id) * (d->count - 1));
}

void SynthPlugin::panelSet(void* ctx, uint16_t id, uint8_t index)
{
    auto* p = static_cast<SynthPlugin*>(ctx);
    const param_desc_t* d = param_find(id, nullptr);
    if (!d || d->count < 2) return;
    if (d == param_by_key("edit.part")) {
        p->selectPart(index);
        return;
    }
    if (rangerHidden(d)) return;
    p->uiEdit(kRanger0 + id, (double)index / (d->count - 1));
}

size_t SynthPlugin::panelStatus(void* ctx, char* buf, size_t cap)
{
    return static_cast<SynthPlugin*>(ctx)->chordName(buf, cap);
}

const app_dest_t* SynthPlugin::panelDests(void* ctx, uint8_t* count)
{
    return static_cast<SynthPlugin*>(ctx)->destList(*count);
}

void SynthPlugin::panelDestToggle(void* ctx, uint8_t part, uint8_t port, uint8_t channel)
{
    auto* p = static_cast<SynthPlugin*>(ctx);
    std::array<app_dest_t, APP_MAX_DESTS> d = p->dests;
    uint8_t n = p->destCount;
    app_dest_toggle(d.data(), &n, part, port, channel);
    p->setDests(d.data(), n);
    p->setDirty(true);
}

void SynthPlugin::panelDestOctave(void* ctx, uint8_t part, uint8_t port, uint8_t channel, int delta)
{
    auto* p = static_cast<SynthPlugin*>(ctx);
    std::array<app_dest_t, APP_MAX_DESTS> d = p->dests;
    if (!app_dest_octave(d.data(), p->destCount, part, port, channel, delta)) return;
    p->setDests(d.data(), p->destCount);
    p->setDirty(true);
}

size_t SynthPlugin::panelPortName(void* ctx, uint8_t port, char* buf, size_t cap)
{
    if (port < 1 || port > MR_PLUGIN_OUTS || cap == 0) return 0;
    if (port == 1) return (size_t)std::snprintf(buf, cap, "%s", static_cast<SynthPlugin*>(ctx)->inf->name); // + Out 1
    return (size_t)std::snprintf(buf, cap, "Out %d", port);
}

bool SynthPlugin::hasDest(int part, int port, int channel) const
{
    for (int i = 0; i < destCount; i++) {
        const app_dest_t& d = dests[(size_t)i];
        if (d.part == part && d.port == port && d.channel == channel) return true;
    }
    return false;
}

void SynthPlugin::toggleDest(int part, int port, int channel)
{
    panelDestToggle(this, (uint8_t)part, (uint8_t)port, (uint8_t)channel);
}

int SynthPlugin::partChannel(int part)
{
    return (int)std::lround(uiNorm(hostId("part.channel", part)) * GF_PARTS);
}

size_t SynthPlugin::panelChannelName(void* ctx, uint8_t port, uint8_t channel, char* buf, size_t cap)
{
    auto* p = static_cast<SynthPlugin*>(ctx);
    if (port != 1 || cap == 0) return 0;
    // which synth parts listen on that channel: "P3" (or "P3+" for several)
    int first = -1, more = 0;
    for (int part = 0; part < kParts; part++) {
        double n = p->uiNorm(p->hostId("part.channel", part));
        int ch = (int)std::lround(n * GF_PARTS);
        if (ch == channel) {
            if (first < 0) first = part;
            else more++;
        }
    }
    if (first < 0) return (size_t)std::snprintf(buf, cap, "-");
    return (size_t)std::snprintf(buf, cap, "P%d%s", first + 1, more ? "+" : "");
}

} // namespace gf
