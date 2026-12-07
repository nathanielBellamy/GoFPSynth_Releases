//------------------------------------------------------------------------------
// fd_vst3.cpp - Formula Drum as a VST3 instrument (formula-drum/plan.md): its SynthInfo, factory
// and editor, after formula-drum/images/vst3_gui_reference.jpg: a charcoal rack, cream title
// tabs, orange / cream / amber / slate step keys, an RPM gauge for the master VU.
//
//   ┌ LOGO (light throws) ┐┌ TRACK n: VU  VOLUME FILTER ┐┌ RPM ┐┌ LCD ┐┌ MASTER ┐
//   │                     ││              TUNE  PUNCH   ││     ││     ││        │
//   │ P1 P2 P3 P4         │├ VOICE 1 │ VOICE 2 │ VOICE 3 │ VOICE 4 ┤│ DRIVE  │
//   │ pads 1..8 (x4 = 32) ││ (an external track: its port / channel) ││ EQ     │
//   │ PLAY STOP REC  BPM  │├ drawer: VOICE TRACK TRIG SEQ             ┤│ CRT    │
//   │                     ││     (the centre, in TRACK mode)          ││ TRACK  │
//   │                     ││ PERFORM / MIX mode: the whole centre     ││ PERFORM│
//   │ FILL  SWING         │├ steps 1..16 (pages to 64) ─────────────────┤│ MIX    │
//   └─────────────────────┘└──────────────────────────────────────────┘└ fader ─┘
//
// No midi-ranger here (SynthInfo.ranger = false): no arp pages, no "Ranger" parameters.
//
// The top row: the selected track (its own gauge: its post-fader level; VOLUME = part.level, an
// external track's velocity; TUNE PUNCH FILTER), the master's RPM gauge dead centre, the LCD.
// The centre has three modes (the right rail's TRACK / PERFORM / MIX): the selected track's voices
// and drawer, the performance FX, the mixer (16 tracks a page: FILTER, VOLUME, mute, solo, meter).
// Pads: every click = select + play (fast repeats too), Shift-click = mute, Option-click = solo.
// A voice's NUDGE starts it up to 50 ms before / after the track's hit (a strum, a flam). Steps: click = trig on / off,
// hold a step and turn a knob = a parameter lock on it, Shift-click = edit that step (TRIG page).
// While recording (REC + playing), knob moves lock the step playing. PATTERN: the steps pick
// patterns (queued; Shift adds to a chain).
// The logo: each transient of the output throws a point of light onto one of the logo's speed
// stripes, at its base by the car, that runs out to its tip: brighter the louder (peak dB). More
// hits, more often: more lights, and the car looks faster.
//------------------------------------------------------------------------------
#include "gf_editor.h" // first: the SDK's single-component header

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "public.sdk/source/main/pluginfactory.h"
#include "vstgui/lib/cgradient.h"
#include "vstgui/lib/cgraphicspath.h"

extern "C" {
#include "fd_engine.h"
}
#include "fd_stripes.h"

#define FD_VERSION_STR "0.1.0"

namespace fd {

using namespace gf;
using namespace VSTGUI;
namespace D = gf::draw;

static const FUID kUID(0x6F1D2C83, 0x4A7E4B19, 0x8E3D5C27, 0x19B04F6A);

// ---- colours (the reference) ------------------------------------------------------------------
static const CColor kCream(236, 226, 200), kOrange(222, 92, 52), kAmber(240, 182, 56), kSlate(150, 164, 178),
    kRedKey(204, 74, 46), kInk(24, 25, 28), kLedRed(255, 70, 50), kGreen(84, 200, 96);
// the step keys' four groups (as on the reference): orange, cream, amber, slate
static const CColor kGroup[4] = {CColor(214, 88, 50), CColor(232, 222, 196), CColor(236, 178, 52), CColor(156, 170, 186)};

static void fillGradientCircle(CDrawContext* c, CPoint ctr, double r, CColor top, CColor bottom)
{
    auto p = VSTGUI::owned(c->createGraphicsPath());
    auto g = VSTGUI::owned(CGradient::create(0, 1, top, bottom));
    if (!p || !g) return;
    p->addEllipse(CRect(ctr.x - r, ctr.y - r, ctr.x + r, ctr.y + r));
    c->fillLinearGradient(p, *g, CPoint(ctr.x, ctr.y - r), CPoint(ctr.x, ctr.y + r));
}

static void arc(CDrawContext* c, CPoint ctr, double r, double a0, double a1, CColor col, double w)
{
    auto p = VSTGUI::owned(c->createGraphicsPath());
    if (!p) return;
    p->addArc(CRect(ctr.x - r, ctr.y - r, ctr.x + r, ctr.y + r), a0, a1, true);
    c->setLineWidth(w);
    c->setLineStyle(CLineStyle(CLineStyle::kLineCapRound));
    c->setFrameColor(col);
    c->drawGraphicsPath(p, CDrawContext::kPathStroked);
}

// A brushed-steel knob in a glowing orange arc (the reference's).
static void knobArt(CDrawContext* c, CPoint ctr, double r, double value, bool bipolar, int steps, bool hot)
{
    const D::Style& S = D::style();
    value = std::clamp(value, 0.0, 1.0);
    double a0 = 135, a1 = 405, av = a0 + 270 * value;
    arc(c, ctr, r * 1.22, a0, a1, CColor(12, 12, 14), std::max(2.5, r * 0.2));
    double from = bipolar ? 270 : a0;
    if (std::fabs(av - from) > 0.5) {
        arc(c, ctr, r * 1.22, std::min(from, av), std::max(from, av), D::withAlpha(S.accent, 0.35), std::max(4.0, r * 0.34));
        arc(c, ctr, r * 1.22, std::min(from, av), std::max(from, av), hot ? S.accentHot : S.accent, std::max(2.0, r * 0.15));
    }
    if (steps > 0 && steps <= 12)
        for (int i = 0; i <= steps; i++) {
            double a = (a0 + 270.0 * i / steps) * M_PI / 180;
            D::fillCircle(c, CPoint(ctr.x + std::cos(a) * r * 1.45, ctr.y + std::sin(a) * r * 1.45), 1.1, D::withAlpha(S.dim, 0.8));
        }
    D::fillCircle(c, CPoint(ctr.x, ctr.y + r * 0.12), r * 0.98, D::withAlpha(CColor(0, 0, 0), 0.65)); // shadow
    fillGradientCircle(c, ctr, r * 0.94, CColor(88, 90, 96), CColor(26, 27, 30));                   // skirt
    c->setLineWidth(std::max(0.8, r * 0.035));
    c->setFrameColor(D::withAlpha(CColor(0, 0, 0), 0.45));
    for (int i = 0; i < 36; i++) { // knurling
        double a = i * M_PI / 18;
        c->drawLine(CPoint(ctr.x + std::cos(a) * r * 0.78, ctr.y + std::sin(a) * r * 0.78),
                    CPoint(ctr.x + std::cos(a) * r * 0.93, ctr.y + std::sin(a) * r * 0.93));
    }
    fillGradientCircle(c, ctr, r * 0.72, CColor(128, 130, 136), CColor(46, 47, 52)); // brushed cap
    D::strokeRound(c, CRect(ctr.x - r * 0.72, ctr.y - r * 0.72, ctr.x + r * 0.72, ctr.y + r * 0.72), r * 0.72,
                   D::withAlpha(CColor(255, 255, 255), 0.18), 1);
    double a = av * M_PI / 180;
    c->setLineStyle(kLineSolid);
    c->setLineWidth(std::max(1.6, r * 0.1));
    c->setFrameColor(hot ? S.accentHot : S.accent);
    c->drawLine(CPoint(ctr.x + std::cos(a) * r * 0.2, ctr.y + std::sin(a) * r * 0.2),
                CPoint(ctr.x + std::cos(a) * r * 0.7, ctr.y + std::sin(a) * r * 0.7));
}

// A dark rubber key; lit, it glows in its colour.
static void buttonArt(CDrawContext* c, const CRect& r, bool down, bool lit, CColor litColor)
{
    CRect sh = r;
    sh.offset(0, down ? 1 : 2.5);
    D::fillRound(c, CRect(sh).inset(-1, -1), 5, D::withAlpha(CColor(0, 0, 0), 0.75));
    CRect body = r;
    if (down) body.offset(0, 1.5);
    if (lit) {
        D::fillRound(c, CRect(body).inset(-3, -3), 7, D::withAlpha(litColor, 0.22));
        D::gradientRound(c, body, 4, D::mix(litColor, CColor(255, 255, 255), 0.25), D::mix(litColor, CColor(0, 0, 0), 0.3));
    } else {
        D::gradientRound(c, body, 4, CColor(52, 54, 60), CColor(22, 23, 26));
    }
    D::strokeRound(c, CRect(body).inset(0.5, 0.5), 4, D::withAlpha(CColor(0, 0, 0), 0.9));
    c->setLineWidth(1);
    c->setFrameColor(D::withAlpha(CColor(255, 255, 255), lit ? 0.35 : 0.08));
    c->drawLine(CPoint(body.left + 4, body.top + 1.5), CPoint(body.right - 4, body.top + 1.5));
}

static void faderTrackArt(CDrawContext* c, const CRect& slot)
{
    c->setLineWidth(1);
    c->setFrameColor(D::withAlpha(kCream, 0.45));
    for (int i = 0; i <= 12; i++) {
        double y = slot.top + slot.getHeight() * i / 12, w = i % 3 == 0 ? 8 : 4;
        c->drawLine(CPoint(slot.left - 6 - w, y), CPoint(slot.left - 6, y));
    }
    D::gradientRound(c, CRect(slot).inset(1, 0), 2, CColor(4, 4, 5), CColor(30, 31, 34));
}

// Ribbed chrome caps (the reference's).
static void faderCapArt(CDrawContext* c, const CRect& cap, bool hot)
{
    CRect r(cap.left + 1, cap.top + 2, cap.right - 1, cap.bottom - 2);
    CRect sh = r;
    sh.offset(0, 3);
    D::fillRound(c, sh, 3, D::withAlpha(CColor(0, 0, 0), 0.65));
    D::gradientRound(c, r, 3, CColor(206, 206, 210), CColor(92, 93, 98));
    c->setLineWidth(1);
    for (int i = 1; i < 6; i++) {
        double y = r.top + r.getHeight() * i / 6;
        c->setFrameColor(D::withAlpha(CColor(0, 0, 0), 0.4));
        c->drawLine(CPoint(r.left + 3, y), CPoint(r.right - 3, y));
        c->setFrameColor(D::withAlpha(CColor(255, 255, 255), 0.3));
        c->drawLine(CPoint(r.left + 3, y + 1), CPoint(r.right - 3, y + 1));
    }
    if (hot) D::strokeRound(c, r, 3, D::withAlpha(D::style().accent, 0.8), 1.2);
}

static const D::Style kStyle = [] {
    D::Style s = {
        CColor(20, 21, 24),    CColor(40, 42, 47),                        // chassis
        CColor(32, 33, 37),    CColor(78, 80, 86),    CColor(10, 10, 12),  // plates
        CColor(14, 15, 17),                                               // well
        kCream,                kCream,               CColor(150, 146, 132), // text, title, dim
        kOrange,               CColor(255, 160, 104), CColor(92, 40, 24), // accent: orange
        kAmber,                                                           // alt
        kGreen,                kAmber,                                    // LEDs
        CColor(18, 20, 16),    CColor(222, 218, 188), CColor(60, 62, 50, 90), // LCD
        kAmber,                CColor(26, 26, 22),                        // hazard
        CColor(110, 112, 118), CColor(30, 31, 35),                        // knob caps
        CColor(0, 0, 0, 0),                                               // no cracks
        "DIN Alternate",       "DIN Alternate",
    };
    s.knobArt = knobArt;
    s.buttonArt = buttonArt;
    s.faderTrackArt = faderTrackArt;
    s.faderCapArt = faderCapArt;
    return s;
}();

// ---- layout -------------------------------------------------------------------------------------
// 800 high (as Fuzz Buck): a laptop screen shows all of it under Reaper's FX window chrome
constexpr int W = 1400, H = 800;
// the top row (404..1172): TRACK | RPM (centred: 788) | LCD
static const CRect kLeft(12, 12, 394, 788), kLogo(56, 12, 350, 306), kTrackBox(404, 12, 707, 196), kRpmBox(713, 12, 863, 196),
    kLcdBox(869, 12, 1172, 196), kGauge(724, 40, 852, 168), kTrackGauge(414, 56, 514, 156), kLcdScreen(883, 24, 1158, 116), kVoices(404, 204, 1172, 470), kDrawer(404, 478, 1172, 682), kSteps(404, 690, 1172, 788),
    kMaster(1182, 12, 1388, 788), kPads(28, 356, 378, 656), kScope(1194, 300, 1376, 420),
    kCenter(404, 204, 1172, 686), kModes(1196, 432, 1374, 576);
// (no midi-ranger pages: a drum machine has no arp; SynthInfo.ranger = false)
enum { kPageVoice, kPageTrack, kPageTrig, kPageSeq, kPageMod, kNumPages };
static const char* const kPageNames[kNumPages] = {"VOICE", "TRACK", "TRIG", "SEQ", "MOD"};
// the centre's modes (the right rail's buttons)
enum { kModeTrack, kModePerf, kModeMix, kNumModes };
static const char* const kModeNames[kNumModes] = {"TRACK", "PERFORM", "MIX"};
// ui state slots (SynthPlugin::uiState)
enum { kUiTrack, kUiVoice, kUiStepPage, kUiStep /* +1 */, kUiPatMode, kUiBank, kUiKit, kUiMode, kUiMixPage };

static const char* const kRoleNames[GF_NUM_ROLES] = {"-", "KICK", "SNARE", "HAT", "PERC", "CYMBAL"};

// The sequencer's step: a track's condition in a few characters.
static std::string condText(int c)
{
    static const char* const names[] = {"ALWAYS", "1ST", "!1ST", "FILL", "!FILL", "PRE", "!PRE", "NEI", "!NEI", "LAST"};
    if (c < GF_COND_AB) return names[c];
    uint8_t a = 0, b = 0;
    gf_seq_cond_ab((uint8_t)c, &a, &b);
    char t[8];
    std::snprintf(t, sizeof t, "%d:%d", a, b);
    return t;
}

class FdEditor : public EditorBase
{
public:
    explicit FdEditor(SynthPlugin* p) : EditorBase(p, W, H) { D::setStyle(kStyle); }
    void build(CFrame* f) override;
    void tick() override;
    bool interceptEdit(CControl* c, int phase) override;

private:
    // what's being edited
    int track() const { return std::clamp(plug->uiState[kUiTrack], 0, 31); }
    bool external() const { return track() >= FD_TRACKS; }
    int voice() const { return std::clamp(plug->uiState[kUiVoice], 0, FD_LAYERS - 1); }
    int editPat() { return std::clamp((int)std::lround(plug->uiNorm(E("seq.pattern")) * (GF_SEQ_PATTERNS - 1)), 0, GF_SEQ_PATTERNS - 1); }
    const gf_seq_data_t* data() { return static_cast<const gf_seq_data_t*>(plug->data()); }
    const gf_seq_pattern_t& pat() { return data()->pat[editPat()]; }
    const gf_seq_track_t& trk() { return pat().trk[track()]; }
    int selStep() const { return plug->uiState[kUiStep] - 1; }
    int mode() const { return std::clamp(plug->uiState[kUiMode], 0, kNumModes - 1); }
    int mixPage() const { return std::clamp(plug->uiState[kUiMixPage], 0, 1); }
    ParamID E(const char* k, int inst = 0) const { return plug->engineId(k, inst); }
    ParamID V(int layer, const char* k) const
    {
        char key[32];
        std::snprintf(key, sizeof key, "v%d.%s", layer + 1, k);
        return plug->engineId(key, 0);
    }
    double norm(const char* key, int inst) { return plug->uiNorm(E(key, inst)); }
    void selectTrack(int t);
    void setStep(int t, int k, const gf_seq_step_t& s);
    void setTrack(int t, const gf_seq_track_t& s);
    void loadKit(int index);
    void stepSound(int d);
    std::string trackName(int t);
    bool muted(int t);
    bool soloed(int t);
    void setMute(int t, bool on);
    void setSolo(int t, bool on);
    uint32_t solo32();

    void paintBackground(CDrawContext* c, const CRect& r);
    void paintThrows(CDrawContext* c);
    void paintGauge(CDrawContext* c, const CRect& r, D::Cache& face, double v, double peak, const char* label, const char* sub);
    void paintLcd(CDrawContext* c, const CRect& r);
    void paintPad(CDrawContext* c, const CRect& r, int slot);
    void paintSteps(CDrawContext* c, const CRect& r);
    void paintMixHead(CDrawContext* c, const CRect& r, int page);
    void paintMixLow(CDrawContext* c, const CRect& r, int page);
    void paintScope(CDrawContext* c, const CRect& r);
    void buildLeft();
    void buildTop();
    void buildVoices();
    void buildDrawer();
    void buildPerform();
    void buildMix();
    void buildSteps();
    void buildMaster();
    void showPage(int p);
    void setMode(int m);
    void showVoiceOrExt(); // every view's visibility: the mode, the drawer page, an internal / external track
    Painter* key(const CRect& r, std::function<std::string()> text, std::function<bool()> lit, std::function<void()> press,
                 std::function<void()> release, CColor col, std::vector<CView*>* page = nullptr, double size = 11);

    std::array<std::vector<CView*>, kNumPages> pages;
    std::vector<CView*> voiceViews, extViews; // the centre's (TRACK mode)
    std::vector<CView*> topViews, topExtViews; // the top row's TRACK section
    std::vector<CView*> drawerTabs;
    std::array<std::vector<CView*>, kNumModes> modeViews; // PERFORM's, MIX's (both pages)
    std::array<std::vector<CView*>, 2> mixPages;           // MIX: tracks 1-16, 17-32
    std::vector<Knob*> voicePageKnobs;
    std::vector<const char*> voicePageKeys;
    D::Cache bgCache, gaugeFace, trackFace, scopeGlass;
    double scopeGain = 1;
    std::vector<CPoint> trace, lastTrace;
    // meters
    double vu = 0, peakHold = 0, trackVu = 0, trackHold = 0; // the RPM gauge, the track's gauge
    int vuTrack = -1;
    std::array<double, 32> trackLevel {}, flash {};
    std::array<double, 64> voiceLevel {};
    std::array<double, 2> outLevel {};
    std::array<float, 32> lastHits {};
    // the logo's light throws
    struct Throw {
        int stripe;
        double pos, bright;
    };
    std::vector<Throw> throws;
    float lastMasterHits = -1;
    int nextStripe = 0;
    uint32_t rng = 0x2545F491u;
    // a held step (locks)
    int heldStep = -1;
    bool lockedWhileHeld = false;
    uint32_t frameCount = 0, lastMidi = 0, lastClip = 0;
    int midiHold = 0, clipHold = 0;
    uint16_t lastSolo32 = 0, lastMute32 = 0; // UNSOLO / UNMUTE memories (32 tracks)
    uint32_t solo32Mem = 0, mute32Mem = 0;
    Painter* stepRow = nullptr;
    Painter* logoView = nullptr;
    bool demo = false; // FD_DEMO_THROWS: still lights, for a snapshot
};

// ---- helpers ------------------------------------------------------------------------------------
void FdEditor::selectTrack(int t)
{
    t = std::clamp(t, 0, 31);
    plug->uiState[kUiTrack] = t;
    plug->selectPart(t % FD_TRACKS); // an external track: its row instance (ext.* follow edit.part)
    plug->uiState[kUiStep] = 0;
    showVoiceOrExt();
}

void FdEditor::setStep(int t, int k, const gf_seq_step_t& s)
{
    uint8_t c[GF_SEQ_CMD];
    gf_seq_cmd_step(c, (uint8_t)editPat(), (uint8_t)t, (uint8_t)k, &s);
    plug->edit(c);
}

void FdEditor::setTrack(int t, const gf_seq_track_t& s)
{
    uint8_t c[GF_SEQ_CMD];
    gf_seq_cmd_track(c, (uint8_t)editPat(), (uint8_t)t, &s);
    plug->edit(c);
}

std::string FdEditor::trackName(int t)
{
    if (t >= FD_TRACKS) {
        char b[32];
        int x = t - FD_TRACKS;
        std::snprintf(b, sizeof b, "EXT %d/%d", (int)std::lround(norm("ext.port", x) * 7) + 1,
                      (int)std::lround(norm("ext.channel", x) * 15) + 1);
        return b;
    }
    int s = (int)std::lround(norm("part.patch", t) * (FD_SOUND_COUNT - 1));
    return fd_sound_names[std::clamp(s, 0, FD_SOUND_COUNT - 1)];
}

bool FdEditor::muted(int t) { return t < FD_TRACKS ? norm("part.mute", t) >= 0.5 : norm("ext.mute", t - FD_TRACKS) >= 0.5; }
bool FdEditor::soloed(int t) { return t < FD_TRACKS ? norm("part.solo", t) >= 0.5 : norm("ext.solo", t - FD_TRACKS) >= 0.5; }
void FdEditor::setMute(int t, bool on)
{
    ParamID id = t < FD_TRACKS ? E("part.mute", t) : E("ext.mute", t - FD_TRACKS);
    if ((plug->uiNorm(id) >= 0.5) != on) plug->uiEdit(id, on ? 1.0 : 0.0);
}
void FdEditor::setSolo(int t, bool on)
{
    ParamID id = t < FD_TRACKS ? E("part.solo", t) : E("ext.solo", t - FD_TRACKS);
    if ((plug->uiNorm(id) >= 0.5) != on) plug->uiEdit(id, on ? 1.0 : 0.0);
}
uint32_t FdEditor::solo32()
{
    uint32_t m = 0;
    for (int t = 0; t < 32; t++)
        if (soloed(t)) m |= 1u << t;
    return m;
}

void FdEditor::loadKit(int index)
{
    index = (index % FD_KIT_COUNT + FD_KIT_COUNT) % FD_KIT_COUNT;
    struct Ctx {
        SynthPlugin* p;
    } c {plug};
    fd_kit_values((uint8_t)index,
                  [](void* ctx, const struct gf_param* p, uint8_t inst, float plain) {
                      auto* k = static_cast<Ctx*>(ctx);
                      ParamID id = engineVst((uint32_t)p->id + (p->scope == GF_SCOPE_PART ? inst : 0));
                      double n = gf_param_to_norm(p, plain);
                      if (std::fabs(k->p->uiNorm(id) - n) > 1e-9) k->p->uiEdit(id, n);
                  },
                  &c);
    std::vector<uint8_t> buf(sizeof(gf_seq_data_t));
    fd_kit_data((uint8_t)index, reinterpret_cast<gf_seq_data_t*>(buf.data()));
    plug->setData(buf.data());
}

void FdEditor::stepSound(int d)
{
    if (external()) return;
    int t = track(), s = plug->patchOf(t) + d;
    plug->loadPatch(t, (s + FD_SOUND_COUNT) % FD_SOUND_COUNT);
}

// A momentary or toggling key drawn like the reference's rubber keys.
Painter* FdEditor::key(const CRect& r, std::function<std::string()> text, std::function<bool()> lit, std::function<void()> press,
                       std::function<void()> release, CColor col, std::vector<CView*>* page, double size)
{
    auto down = std::make_shared<bool>(false);
    auto* p = add(new Painter(
        r,
        [=](CDrawContext* c, const CRect& rr) {
            bool on = lit && lit();
            D::button(c, CRect(rr).inset(1, 1), *down, on, col);
            D::text(c, CRect(rr).inset(2, 0), text(), size, on ? kInk : D::style().text);
        },
        [=]() { return D::hashOf((int)(lit && lit()) + 2 * (int)*down, D::hashBytes(text().data(), text().size())); }));
    p->onDown = [=](CPoint, int, bool) {
        *down = true;
        if (press) press();
        return true;
    };
    p->onUp = [=]() {
        *down = false;
        if (release) release();
    };
    if (page) page->push_back(p);
    return p;
}

// ---- painting -------------------------------------------------------------------------------------
static void rackEars(CDrawContext* c)
{
    for (double y : {200.0, 760.0}) {
        D::fillRound(c, CRect(2, y - 14, 8, y + 14), 3, CColor(6, 6, 8));
        D::fillRound(c, CRect(W - 8, y - 14, W - 2, y + 14), 3, CColor(6, 6, 8));
    }
}

static void tab(CDrawContext* c, const CRect& r, const std::string& t, double size = 20)
{
    D::gradientRound(c, r, 5, CColor(240, 230, 204), CColor(206, 194, 164));
    D::text(c, r, t, size, kInk);
}

void FdEditor::paintBackground(CDrawContext* c, const CRect& r)
{
    const D::Style& S = D::style();
    D::chassis(c, r);
    rackEars(c);
    // the orange rails either side (the reference's)
    for (double x : {8.0, (double)W - 10}) D::fillRound(c, CRect(x, 30, x + 2.5, H - 30), 1, D::withAlpha(kOrange, 0.8));
    // left column: the logo, the pads, the transport
    D::plate(c, kLeft, 1, true, 0);
    D::strokeRound(c, CRect(kLeft).inset(5.5, 5.5), 8, D::withAlpha(kCream, 0.35), 1.2);
    D::bitmapFit(c, kLogo, "formula-drum-logo.png");
    D::well(c, CRect(kPads.left - 8, kPads.top - 8, kPads.right + 8, kPads.bottom + 8), 8);
    D::text(c, CRect(30, 672, 90, 686), "PLAY", 11, S.text);
    D::text(c, CRect(96, 672, 156, 686), "STOP", 11, S.text);
    D::text(c, CRect(162, 672, 222, 686), "REC", 11, S.text);
    D::text(c, CRect(232, 672, 312, 686), "BPM", 11, S.text);
    D::text(c, CRect(316, 672, 386, 686), "SWING", 11, S.text);
    // top: the track, the RPM gauge, the LCD (the track's title is live: buildTop)
    uint32_t seed = 2;
    for (const CRect& b : {kTrackBox, kRpmBox, kLcdBox}) {
        D::plate(c, b, seed++, true, 0);
        D::strokeRound(c, CRect(b).inset(5.5, 5.5), 8, D::withAlpha(kCream, 0.35), 1.2);
    }
    D::lcdScreen(c, kLcdScreen);
    // the centre: voices + drawer (TRACK), or PERFORM / MIX over all of it
    D::plate(c, kCenter, 3, false, 0);
    D::strokeRound(c, CRect(kCenter).inset(5.5, 5.5), 10, D::withAlpha(kCream, 0.35), 1.2);
    if (mode() == kModeTrack) {
        for (int k = 1; k < 4; k++) {
            double x = kVoices.left + 8 + k * (kVoices.getWidth() - 16) / 4;
            c->setLineWidth(2);
            c->setFrameColor(D::withAlpha(kCream, 0.55));
            c->drawLine(CPoint(x, kVoices.top + 44), CPoint(x, kVoices.bottom - 8));
        }
        D::well(c, CRect(kDrawer.left + 8, kDrawer.top + 30, kDrawer.right - 8, kDrawer.bottom - 22), 6);
    } else if (mode() == kModePerf) {
        tab(c, CRect(kCenter.left + 16, kCenter.top + 13, kCenter.right - 16, kCenter.top + 37), "PERFORM", 16);
        D::well(c, CRect(kCenter.left + 8, kCenter.top + 42, kCenter.right - 8, kCenter.bottom - 26), 6);
    } else {
        D::titleText(c, CRect(kCenter.left + 290, kCenter.top + 11, kCenter.right - 290, kCenter.top + 39), "MIXER", 19);
        D::well(c, CRect(kCenter.left + 8, kCenter.top + 42, kCenter.right - 8, kCenter.bottom - 26), 6);
        // the strips' dividers
        double w = (kCenter.getWidth() - 28) / 16;
        c->setLineWidth(1);
        c->setFrameColor(D::withAlpha(kCream, 0.12));
        for (int i = 1; i < 16; i++) {
            double x = std::round(kCenter.left + 14 + i * w) + 0.5;
            c->drawLine(CPoint(x, kCenter.top + 50), CPoint(x, kCenter.bottom - 34));
        }
    }
    // the step row's brackets and numbers
    c->setLineWidth(1.5);
    c->setFrameColor(D::withAlpha(kCream, 0.7));
    double sw = (kSteps.getWidth() - 16) / 16.0;
    for (int g = 0; g < 4; g++) {
        double x0 = kSteps.left + 8 + g * 4 * sw + 4, x1 = x0 + 4 * sw - 8, y = kSteps.top + 26;
        c->drawLine(CPoint(x0, y + 6), CPoint(x0, y));
        c->drawLine(CPoint(x0, y), CPoint(x1, y));
        c->drawLine(CPoint(x1, y), CPoint(x1, y + 6));
    }
    // master
    D::plate(c, kMaster, 4, true, 0);
    // the tabs: ~8 px inside the plate's line (inset 5.5), clear of the corner screws
    CRect mt(kMaster.left + 22, kMaster.top + 14, kMaster.right - 22, kMaster.top + 48);
    tab(c, mt, "MASTER", 19);
    D::strokeRound(c, CRect(kMaster).inset(5.5, 5.5), 10, D::withAlpha(kCream, 0.5), 1.4);
    tab(c, CRect(kMaster.left + 22, kMaster.bottom - 46, kMaster.right - 22, kMaster.bottom - 14), "MASTER BUS", 16);
    // the centre's mode buttons
    D::well(c, kModes, 8);
    // the CRT's bezel
    D::fillRound(c, CRect(kScope).inset(-4, -4), 16, CColor(8, 8, 10));
    D::strokeRound(c, CRect(kScope).inset(-4.5, -4.5), 16, D::withAlpha(kCream, 0.25), 1);
}

// An F1 tacho: 0..10 over 240 degrees, 0 dB at 8, red from 8 (`v`, `peak` 0..1.05). Drawn for the
// master's (full size) and the track's (smaller: every other number).
void FdEditor::paintGauge(CDrawContext* c, const CRect& r, D::Cache& face, double v, double peak, const char* label, const char* sub)
{
    CPoint ctr = r.getCenter();
    double rad = r.getWidth() / 2 - 4, k = rad / 78; // 78: the full size's radius
    bool small = k < 0.7; // the track's gauge (the RPM one: ~0.77)
    const double a0 = 150, a1 = 390;
    D::cached(c, r, face, 2, [&](CDrawContext* g) {
        fillGradientCircle(g, ctr, rad + 4, CColor(90, 92, 98), CColor(10, 10, 12));
        fillGradientCircle(g, ctr, rad - 2, CColor(26, 27, 30), CColor(8, 8, 10));
        arc(g, ctr, rad - 16 * k, a0 + 240 * 0.8, a1, D::withAlpha(kOrange, 0.9), 6 * k);
        for (int i = 0; i <= 50; i++) {
            double a = (a0 + 240.0 * i / 50) * M_PI / 180, l = (i % 5 == 0 ? 12 : 6) * k;
            g->setLineWidth(i % 5 == 0 ? 2 * std::max(k, 0.6) : 1);
            g->setFrameColor(i >= 40 ? kOrange : kCream);
            g->drawLine(CPoint(ctr.x + std::cos(a) * (rad - 8 * k), ctr.y + std::sin(a) * (rad - 8 * k)),
                        CPoint(ctr.x + std::cos(a) * (rad - 8 * k - l), ctr.y + std::sin(a) * (rad - 8 * k - l)));
            if (i % (small ? 10 : 5) == 0) {
                double tr = rad - 32 * k, fs = std::max(9.0, 13 * k);
                CPoint p(ctr.x + std::cos(a) * tr, ctr.y + std::sin(a) * tr);
                D::text(g, CRect(p.x - 12, p.y - 8, p.x + 12, p.y + 8), std::to_string(i / 5), fs, i >= 40 ? kOrange : kCream);
            }
        }
        double ly = ctr.y + rad * 0.45, ls = std::max(10.0, 15 * k);
        D::text(g, CRect(ctr.x - 40, ly, ctr.x + 40, ly + ls + 3), label, ls, kCream);
        if (sub) D::text(g, CRect(ctr.x - 40, ly + ls + 1, ctr.x + 40, ly + ls + 13), sub, 8, D::style().dim);
    });
    auto needle = [&](double x, CColor col, double w) {
        double a = (a0 + 240 * std::clamp(x, 0.0, 1.05)) * M_PI / 180;
        c->setLineWidth(w);
        c->setLineStyle(CLineStyle(CLineStyle::kLineCapRound));
        c->setFrameColor(col);
        c->drawLine(CPoint(ctr.x - std::cos(a) * 12 * k, ctr.y - std::sin(a) * 12 * k),
                    CPoint(ctr.x + std::cos(a) * (rad - 18 * k), ctr.y + std::sin(a) * (rad - 18 * k)));
    };
    if (peak > 0.02) needle(peak, D::withAlpha(kOrange, 0.45), 1.5);
    needle(v, CColor(255, 120, 70), small ? 2.5 : 3);
    fillGradientCircle(c, ctr, 11 * std::max(k, 0.7), CColor(80, 82, 88), CColor(14, 14, 16));
}

void FdEditor::paintLcd(CDrawContext* c, const CRect& r)
{
    const D::Style& S = D::style();
    int kit = (int)std::lround(norm("kit", 0) * (FD_KIT_COUNT - 1));
    int playing = (int)plug->ex(FD_EX_PATTERN), queued = (int)plug->ex(FD_EX_QUEUED), sel = editPat();
    bool run = plug->ex(FD_EX_PLAYING) > 0.5f;
    char l1[40], l2[40], l3[40], l4[40];
    std::snprintf(l1, sizeof l1, "PRESET:");
    std::snprintf(l2, sizeof l2, "%s", fd_kit_names[std::clamp(kit, 0, FD_KIT_COUNT - 1)]);
    auto pname = [](int p) {
        char b[8];
        std::snprintf(b, sizeof b, "%c%d", "ABCD"[(p / 16) & 3], p % 16 + 1);
        return std::string(b);
    };
    if (run && queued >= 0) std::snprintf(l3, sizeof l3, "PTN %s>%s", pname(playing).c_str(), pname(queued).c_str());
    else std::snprintf(l3, sizeof l3, "PTN %s%s", pname(run ? playing : sel).c_str(), run ? " PLAY" : "");
    std::snprintf(l4, sizeof l4, "T%02d %s", track() + 1, trackName(track()).c_str());
    D::lcdText(c, CPoint(r.left + 10, r.top + 8), l1, 1.8, S.lcdOn);
    D::lcdText(c, CPoint(r.left + 10, r.top + 26), l2, 2.6, S.lcdOn);
    D::lcdText(c, CPoint(r.left + 10, r.top + 56), l3, 1.6, S.lcdOn);
    l4[20] = 0;
    D::lcdText(c, CPoint(r.left + 10, r.top + 72), l4, 1.6, S.lcdOn);
}

void FdEditor::paintPad(CDrawContext* c, const CRect& r, int slot)
{
    int t = plug->uiState[kUiBank] * 8 + slot;
    bool sel = t == track(), mute = muted(t), solo = soloed(t), ext = t >= FD_TRACKS;
    double f = flash[(size_t)t];
    CColor col = ext ? kSlate : kOrange;
    CRect body = CRect(r).inset(3, 3);
    // glow when hit, a ring when selected
    if (f > 0.05) D::fillRound(c, CRect(body).inset(-5, -5), 12, D::withAlpha(col, 0.18 * f));
    D::fillRound(c, body, 9, CColor(14, 14, 16));
    D::gradientRound(c, CRect(body).inset(3, 3), 7, D::mix(CColor(40, 30, 28), col, 0.15 + 0.7 * f),
                     D::mix(CColor(20, 16, 16), col, 0.08 + 0.5 * f));
    D::strokeRound(c, CRect(body).inset(1.5, 1.5), 9, solo ? kSoloColor : D::withAlpha(col, mute ? 0.25 : 0.75 + 0.25 * f),
                   sel ? 3.0 : 1.8);
    char n[8];
    std::snprintf(n, sizeof n, "%d", t + 1);
    D::text(c, CRect(body.left, body.top + 6, body.right, body.bottom - 18), n, 34,
            mute ? D::withAlpha(kCream, 0.35) : (f > 0.6 ? kInk : kCream));
    std::string name = trackName(t);
    D::text(c, CRect(body.left + 4, body.bottom - 22, body.right - 4, body.bottom - 9), name, 9.5,
            mute ? D::withAlpha(kCream, 0.3) : D::withAlpha(kCream, 0.85));
    // the track's meter along the bottom edge
    double lv = std::clamp(trackLevel[(size_t)t], 0.0, 1.0);
    CRect bar(body.left + 10, body.bottom - 7, body.left + 10 + (body.getWidth() - 20) * lv, body.bottom - 4);
    if (lv > 0.01) D::fillRound(c, bar, 1.5, lv > 0.9 ? kLedRed : kAmber);
    if (mute) D::text(c, CRect(body.right - 26, body.top + 4, body.right - 4, body.top + 16), "M", 10, kLedRed);
    if (solo) D::text(c, CRect(body.left + 4, body.top + 4, body.left + 26, body.top + 16), "S", 10, kSoloColor);
}

void FdEditor::paintSteps(CDrawContext* c, const CRect& r)
{
    const gf_seq_pattern_t& p = pat();
    int t = track(), page = plug->uiState[kUiStepPage], len = p.trk[t].length;
    bool patMode = plug->uiState[kUiPatMode] != 0;
    int head = plug->ex(FD_EX_PLAYING) > 0.5f && (int)plug->ex(FD_EX_PATTERN) == editPat() ? (int)plug->ex(FD_EX_STEP + t) : -1;
    double sw = (r.getWidth() - 16) / 16.0;
    for (int i = 0; i < 16; i++) {
        int k = page * 16 + i;
        CRect key(r.left + 8 + i * sw + 4, r.top + 38, r.left + 8 + (i + 1) * sw - 4, r.bottom - 6);
        CColor col = kGroup[i / 4];
        char num[8];
        if (patMode) {
            int pi = (editPat() / 16) * 16 + i;
            bool cur = pi == editPat(), play = pi == (int)plug->ex(FD_EX_PATTERN) && plug->ex(FD_EX_PLAYING) > 0.5f;
            bool q = pi == (int)plug->ex(FD_EX_QUEUED), empty = gf_seq_pattern_empty(&data()->pat[pi]);
            bool chained = false;
            for (int j = 0; j < data()->chain_len; j++) chained |= data()->chain[j] == pi;
            D::button(c, key, false, cur || play, play ? kGreen : col);
            std::snprintf(num, sizeof num, "%c%d", "ABCD"[(pi / 16) & 3], pi % 16 + 1);
            D::text(c, CRect(key.left, key.top + 8, key.right, key.top + 26), num, 13, cur || play ? kInk : (empty ? D::style().dim : kCream));
            if (q) D::led(c, CPoint(key.getCenter().x, key.bottom - 12), 4, kAmber, (frameCount / 8) % 2 ? 1.0 : 0.3);
            if (chained) D::fillCircle(c, CPoint(key.right - 8, key.top + 8), 3, kSlate);
            std::snprintf(num, sizeof num, "%d", i + 1);
            D::text(c, CRect(key.left, r.top + 4, key.right, r.top + 22), num, 15, kCream);
            continue;
        }
        const gf_seq_step_t& s = p.step[t][k];
        bool trig = s.flags & GF_STEP_TRIG, lock = (s.flags & GF_STEP_LOCK) && !trig, beyond = k >= len;
        bool euclid = gf_seq_euclid_hit(&p.trk[t], (uint8_t)k) && !beyond;
        uint16_t first = 0;
        bool locks = gf_seq_locks_at(&p, (uint8_t)t, (uint8_t)k, &first) > 0;
        bool held = k == heldStep, edited = k == selStep();
        D::button(c, key, held, trig && !beyond, trig && (s.flags & GF_STEP_ACCENT) ? D::mix(col, CColor(255, 255, 255), 0.25) : col);
        if (beyond) D::fillRound(c, key, 4, D::withAlpha(CColor(0, 0, 0), 0.55));
        // its LED: lit for a trig, half for a lock trig or an euclid hit, the playhead white
        CPoint led(key.getCenter().x, key.top + 14);
        double lv = k == head ? 1.0 : trig ? 0.9 : (lock || euclid) ? 0.4 : 0.0;
        D::led(c, led, 5, k == head ? CColor(255, 255, 255) : (trig ? CColor(255, 230, 150) : kAmber), lv);
        if (locks) D::fillCircle(c, CPoint(key.right - 8, key.bottom - 9), 3, kLedRed);
        if (trig && (s.cond || s.prob < 100)) D::text(c, CRect(key.left, key.bottom - 20, key.right, key.bottom - 6), s.prob < 100 ? "%" : "?", 10, kInk);
        if (trig && s.retrig >= 2) D::text(c, CRect(key.left + 2, key.bottom - 20, key.left + 20, key.bottom - 6), "r", 10, kInk);
        if (edited) D::strokeRound(c, CRect(key).inset(-3, -3), 6, kCream, 1.5);
        std::snprintf(num, sizeof num, "%d", k + 1);
        D::text(c, CRect(key.left, r.top + 4, key.right, r.top + 22), num, 15, beyond ? D::style().dim : kCream);
    }
}

void FdEditor::paintThrows(CDrawContext* c)
{
    const CRect& L = kLogo;
    double s = L.getWidth();
    for (const Throw& th : throws) {
        const Stripe& st = kStripes[th.stripe];
        CPoint b(L.left + st.bx * s, L.top + st.by * s), t(L.left + st.tx * s, L.top + st.ty * s);
        double len = std::hypot(t.x - b.x, t.y - b.y);
        double p = std::clamp(th.pos, 0.0, 1.0);
        CPoint head(b.x + (t.x - b.x) * p, b.y + (t.y - b.y) * p);
        double tl = std::min(p, 0.22 + 0.25 * th.bright) * len; // the comet's tail, along the stripe
        CPoint tail(head.x - (t.x - b.x) / len * tl, head.y - (t.y - b.y) / len * tl);
        double fade = th.pos < 0.8 ? 1.0 : std::max(0.0, (1.15 - th.pos) / 0.35);
        double a = th.bright * fade;
        CColor col(st.r, st.g, st.b);
        CColor hot = D::mix(col, CColor(255, 250, 235), 0.6);
        double w = std::max(1.5, st.width * s * 1.2);
        c->setLineStyle(CLineStyle(CLineStyle::kLineCapRound));
        c->setLineWidth(w * 2.2);
        c->setFrameColor(D::withAlpha(hot, 0.18 * a));
        c->drawLine(tail, head);
        c->setLineWidth(w);
        c->setFrameColor(D::withAlpha(hot, 0.65 * a));
        c->drawLine(tail, head);
        D::radialGlow(c, head, 5 + 9 * th.bright, D::withAlpha(CColor(255, 248, 230), 0.8 * a));
        D::fillCircle(c, head, 1.3 + 1.2 * th.bright, D::withAlpha(CColor(255, 255, 255), std::min(1.0, 1.2 * a)));
    }
}

// MIX: a page of 16 strips (tracks 1-16: internal; 17-32: external). The head: number, name.
static double mixStripW() { return (kCenter.getWidth() - 28) / 16; }
static double mixStripX(int i) { return kCenter.left + 14 + i * mixStripW(); }

void FdEditor::paintMixHead(CDrawContext* c, const CRect& r, int page)
{
    double w = mixStripW();
    for (int i = 0; i < 16; i++) {
        int t = page * 16 + i;
        double x = mixStripX(i);
        bool sel = t == track();
        if (sel) D::fillRound(c, CRect(x + 3, r.top, x + w - 3, r.bottom), 4, D::withAlpha(t >= FD_TRACKS ? kSlate : kOrange, 0.35));
        D::text(c, CRect(x, r.top + 1, x + w, r.top + 17), std::to_string(t + 1), 13, sel ? kCream : D::style().text);
        std::string n = trackName(t);
        if (n.size() > 7) n.resize(7);
        D::text(c, CRect(x + 1, r.top + 18, x + w - 1, r.top + 30), n, 8, D::withAlpha(kCream, sel ? 0.95 : 0.6));
    }
}

// The low part: M, S, a meter.
void FdEditor::paintMixLow(CDrawContext* c, const CRect& r, int page)
{
    double w = mixStripW();
    for (int i = 0; i < 16; i++) {
        int t = page * 16 + i;
        double x = mixStripX(i);
        CRect m(x + 6, r.top, x + w - 6, r.top + 20), so(x + 6, r.top + 24, x + w - 6, r.top + 44);
        D::button(c, m, false, muted(t), kLedRed);
        D::text(c, m, "M", 10, muted(t) ? kInk : D::style().dim);
        D::button(c, so, false, soloed(t), kSoloColor);
        D::text(c, so, "S", 10, soloed(t) ? kInk : D::style().dim);
        CRect mt(x + w / 2 - 5, r.top + 52, x + w / 2 + 5, r.bottom);
        D::fillRound(c, mt, 3, CColor(8, 8, 10));
        double lv = std::clamp(trackLevel[(size_t)t], 0.0, 1.0);
        if (lv > 0.01)
            D::fillRound(c, CRect(mt.left + 2, mt.bottom - 2 - (mt.getHeight() - 4) * lv, mt.right - 2, mt.bottom - 2), 2,
                         lv > 0.9 ? kLedRed : (t >= FD_TRACKS ? kSlate : kAmber));
    }
}

// The CRT (Gnomerheim's, in orange): triggered on a rising zero crossing so a hit's wave stands still.
void FdEditor::paintScope(CDrawContext* c, const CRect& r)
{
    const D::Style& S = D::style();
    D::cached(c, r, scopeGlass, 1, [&](CDrawContext* g) {
        auto p = D::roundPath(g, r, 12);
        auto grad = VSTGUI::owned(CGradient::create(0, 1, CColor(52, 26, 14), CColor(8, 4, 2)));
        if (p && grad) g->fillRadialGradient(p, *grad, r.getCenter(), r.getWidth() * 0.62);
        g->setLineWidth(1);
        g->setFrameColor(D::withAlpha(S.accent, 0.13));
        for (int i = 1; i < 8; i++) {
            double x = r.left + r.getWidth() * i / 8;
            g->drawLine(CPoint(x, r.top + 5), CPoint(x, r.bottom - 5));
        }
        for (int i = 1; i < 6; i++) {
            double y = r.top + r.getHeight() * i / 6;
            g->drawLine(CPoint(r.left + 5, y), CPoint(r.right - 5, y));
        }
        auto vg = VSTGUI::owned(CGradient::create(0, 1, D::withAlpha(CColor(0, 0, 0), 0), D::withAlpha(CColor(0, 0, 0), 0.6)));
        if (p && vg) g->fillRadialGradient(p, *vg, r.getCenter(), r.getWidth() * 0.6);
        CRect sheen(r.left + 12, r.top + 5, r.right - 12, r.top + r.getHeight() * 0.4);
        if (auto sp = D::roundPath(g, sheen, 30)) {
            auto gr = VSTGUI::owned(CGradient::create(0, 1, D::withAlpha(CColor(255, 240, 220), 0.06),
                                                      D::withAlpha(CColor(255, 240, 220), 0)));
            g->fillLinearGradient(sp, *gr, sheen.getTopLeft(), sheen.getBottomLeft());
        }
        D::strokeRound(g, r, 12, D::withAlpha(CColor(0, 0, 0), 0.9), 2);
    });
    static float l[2048], rr[2048];
    plug->scopeRead(l, rr, 2048);
    for (int i = 0; i < 2048; i++) l[i] = 0.5f * (l[i] + rr[i]);
    int trig = 0;
    for (int i = 1; i < 1100; i++)
        if (l[i - 1] < 0 && l[i] >= 0) {
            trig = i;
            break;
        }
    const int n = 900, pts = 160;
    double peak = 0.02;
    for (int i = trig; i < trig + n; i++) peak = std::max(peak, (double)std::fabs(l[i]));
    scopeGain = scopeGain * 0.85 + 0.15 * std::min(1.0 / peak, 6.0);
    double half = r.getHeight() * 0.42, cy = r.getCenter().y;
    lastTrace = trace;
    trace.clear();
    for (int k = 0; k < pts; k++) {
        int i = trig + k * n / pts;
        double x = r.left + 8 + (r.getWidth() - 16) * k / (pts - 1);
        trace.emplace_back(x, cy - std::tanh(l[i] * scopeGain * 0.9) * half);
    }
    // thin strokes only (translucent fills into the window are slow on this Mac: CLAUDE.md)
    c->saveGlobalState();
    c->setClipRect(CRect(r).inset(3, 3));
    c->setLineStyle(CLineStyle(CLineStyle::kLineCapButt, CLineStyle::kLineJoinBevel));
    auto stroke = [&](const std::vector<CPoint>& p, double width, CColor col) {
        auto path = VSTGUI::owned(c->createGraphicsPath());
        if (!path || p.empty()) return;
        path->beginSubpath(p[0]);
        for (size_t i = 1; i < p.size(); i++) path->addLine(p[i]);
        c->setLineWidth(width);
        c->setFrameColor(col);
        c->drawGraphicsPath(path, CDrawContext::kPathStroked);
    };
    if (!lastTrace.empty()) stroke(lastTrace, 2.2, D::withAlpha(S.accent, 0.25));
    stroke(trace, 4.0, D::withAlpha(S.accent, 0.3));
    stroke(trace, 1.8, D::mix(S.accent, CColor(255, 240, 200), 0.3));
    c->restoreGlobalState();
}

// ---- build ----------------------------------------------------------------------------------------
void FdEditor::build(CFrame*)
{
    // test hooks. GF_DRAWER_PAGE: 0..3 the drawer's first pages, 4 PERFORM, 5 MIX (the drawer's old pages,
    // modes now: the snapshots keep their numbers), 6 MOD
    if (const char* page = std::getenv("GF_DRAWER_PAGE")) {
        int v = std::atoi(page);
        if (v == 4 || v == 5) plug->uiState[kUiMode] = v == 4 ? kModePerf : kModeMix, plug->drawerPage = 0;
        else plug->drawerPage = v == 6 ? kPageMod : v;
    }
    if (const char* mp = std::getenv("FD_MIX_PAGE")) plug->uiState[kUiMixPage] = std::atoi(mp);
    if (plug->drawerPage >= kNumPages) plug->drawerPage = 0;
    if (const char* t = std::getenv("FD_TRACK")) plug->uiState[kUiTrack] = std::atoi(t);
    if (std::getenv("FD_PATTERN_MODE")) plug->uiState[kUiPatMode] = 1;
    if (std::getenv("FD_DEMO_THROWS")) // every stripe with a light on it, along its run (the snapshot)
        for (int i = 0; i < kNumStripes; i++) throws.push_back({i, 0.15 + 0.06 * (i % 12), 0.4 + 0.6 * ((i * 7) % 10) / 9.0}), demo = true;
    auto* bg = add(new Painter(CRect(0, 0, W, H), [this](CDrawContext* c, const CRect& r) {
        D::cached(c, r, bgCache, 4 + 16 * (uint64_t)mode(), [&](CDrawContext* cc) { paintBackground(cc, r); });
    }));
    bg->setMouseEnabled(false);
    buildLeft();
    buildTop();
    buildVoices();
    buildDrawer();
    buildPerform();
    buildMix();
    buildSteps();
    buildMaster();
    showVoiceOrExt();
}

void FdEditor::buildLeft()
{
    // the logo's light throws (invalidated piecewise by tick)
    logoView = add(new Painter(kLogo, [this](CDrawContext* c, const CRect&) { paintThrows(c); }));
    logoView->setMouseEnabled(false);
    // pad banks
    for (int b = 0; b < 4; b++) {
        char t[4];
        std::snprintf(t, sizeof t, "P%d", b + 1);
        auto* k = key(CRect(30 + b * 88, 312, 106 + b * 88, 340), [t = std::string(t)]() { return t; },
                      [this, b]() { return plug->uiState[kUiBank] == b; }, [this, b]() { plug->uiState[kUiBank] = b; }, nullptr,
                      b < 2 ? kOrange : kSlate, nullptr, 14);
        (void)k;
    }
    // 8 pads
    for (int i = 0; i < 8; i++) {
        int col = i % 2, row = i / 2;
        double pw = (kPads.getWidth() - 12) / 2, ph = (kPads.getHeight() - 18) / 4;
        CRect r(kPads.left + col * (pw + 12), kPads.top + row * (ph + 6), kPads.left + col * (pw + 12) + pw, kPads.top + row * (ph + 6) + ph);
        auto* pad = add(new Painter(
            r, [this, i](CDrawContext* c, const CRect& rr) { paintPad(c, rr, i); },
            [this, i]() {
                int t = plug->uiState[kUiBank] * 8 + i;
                uint64_t h = D::hashOf(t * 2 + (t == track()));
                h = D::hashOf((int)(flash[(size_t)t] * 12), h);
                h = D::hashOf((int)(trackLevel[(size_t)t] * 16), h);
                h = D::hashOf((int)muted(t) + 2 * (int)soloed(t), h);
                std::string n = trackName(t);
                return D::hashBytes(n.data(), n.size(), h);
            }));
        // Every plain click plays and selects, whatever its click count: a quick second hit arrives as a
        // double-click (which used to toggle solo, so the pad didn't play and the others went quiet).
        pad->onDown = [this, i, pad](CPoint, int, bool shift) {
            int t = plug->uiState[kUiBank] * 8 + i;
            if (shift) {
                setMute(t, !muted(t));
                return true;
            }
            if (pad->alt) {
                setSolo(t, !soloed(t));
                return true;
            }
            selectTrack(t);
            if (t < FD_TRACKS) { // play it: its drum-map note
                int note = (int)std::lround(norm("track.note", t) * 127);
                plug->playMidi(0x99, (uint8_t)note, 110);
            }
            return true;
        };
    }
    // transport
    auto* play = add(new Toggle(CRect(32, 690, 88, 732), this, E("seq.play"), kFixed, 0, ""));
    play->lamp = true;
    play->litColor = kGreen;
    key(CRect(98, 690, 154, 732), []() { return std::string(""); }, nullptr,
        [this]() { plug->uiEdit(E("seq.play"), 0.0); }, nullptr, kRedKey);
    auto* rec = add(new Toggle(CRect(164, 690, 220, 732), this, E("seq.rec"), kFixed, 0, ""));
    rec->lamp = true;
    rec->litColor = kLedRed;
    // BPM: an LCD you drag (its own tempo; the host's while it plays)
    struct Drag {
        double y = 0, v = 0;
    };
    auto drag = std::make_shared<Drag>();
    auto* bpm = add(new Painter(
        CRect(232, 690, 312, 732),
        [this](CDrawContext* c, const CRect& r) {
            D::lcdScreen(c, r);
            char b[16];
            double v = plug->ex(FD_EX_PLAYING) > 0.5f ? plug->ex(FD_EX_BPM) : 40 + norm("seq.bpm", 0) * 260;
            std::snprintf(b, sizeof b, "%.1f", v);
            D::lcdText(c, CPoint(r.left + 8, r.top + 13), b, 2.2, D::style().lcdOn);
        },
        [this]() { return D::hashOf((int)(norm("seq.bpm", 0) * 26000) + (int)(plug->ex(FD_EX_BPM) * 10) * 100000); }));
    bpm->onDown = [this, drag](CPoint at, int clicks, bool) {
        if (clicks == 2) {
            plug->uiEdit(E("seq.bpm"), plug->defaultNorm(E("seq.bpm")));
            return true;
        }
        drag->y = at.y;
        drag->v = norm("seq.bpm", 0) * 260;
        plug->uiBegin(E("seq.bpm"));
        return true;
    };
    bpm->onDrag = [this, drag](CPoint at) {
        double v = std::clamp(std::round(drag->v + (drag->y - at.y) * 0.5), 0.0, 260.0);
        plug->uiPerform(E("seq.bpm"), v / 260);
    };
    bpm->onUp = [this]() { plug->uiEnd(E("seq.bpm")); };
    knobAt(CRect(322, 686, 382, 0), E("seq.swing"), "", 17, ValueShow::kHover, 9, kFixed);
    // FILL (held) and PATTERN mode
    key(CRect(32, 744, 154, 772), []() { return std::string("FILL"); }, [this]() { return norm("seq.fill", 0) >= 0.5; },
        [this]() { plug->uiEdit(E("seq.fill"), 1.0); }, [this]() { plug->uiEdit(E("seq.fill"), 0.0); }, kAmber);
    key(CRect(164, 744, 312, 772), []() { return std::string("PATTERN"); }, [this]() { return plug->uiState[kUiPatMode] != 0; },
        [this]() { plug->uiState[kUiPatMode] = !plug->uiState[kUiPatMode]; }, nullptr, kCream);
    // LEDs: MIDI in, clip
    auto* leds = add(new Painter(
        CRect(318, 744, 386, 772),
        [this](CDrawContext* c, const CRect& r) {
            D::led(c, CPoint(r.left + 14, r.top + 9), 4.5, kGreen, midiHold > 0 ? 1.0 : 0.0);
            D::led(c, CPoint(r.right - 14, r.top + 9), 4.5, kLedRed, clipHold > 0 ? 1.0 : 0.0);
            D::text(c, CRect(r.left, r.top + 15, r.left + 30, r.bottom), "IN", 8, D::style().dim);
            D::text(c, CRect(r.right - 30, r.top + 15, r.right, r.bottom), "CLIP", 8, D::style().dim);
        },
        [this]() { return D::hashOf((int)(midiHold > 0) + 2 * (int)(clipHold > 0)); }));
    leds->setMouseEnabled(false);
}

void FdEditor::buildTop()
{
    // the master's RPM gauge, centred in the top row
    auto* gauge = add(new Painter(
        kGauge, [this](CDrawContext* c, const CRect& r) { paintGauge(c, r, gaugeFace, vu, peakHold, "RPM", "x1000  MASTER"); },
        [this]() { return D::hashOf((int)(vu * 400) + (int)(peakHold * 100) * 1000); }));
    gauge->setMouseEnabled(false);
    // TRACK n: its title, its own gauge, VOLUME, TUNE / PUNCH / FILTER
    auto* title = add(new Painter(
        CRect(kTrackBox.left + 10, kTrackBox.top + 6, kTrackBox.right - 10, kTrackBox.top + 32),
        [this](CDrawContext* c, const CRect& r) { D::titleText(c, r, "TRACK " + std::to_string(track() + 1), 20); },
        [this]() { return (uint64_t)track() + 1; }));
    title->setMouseEnabled(false);
    auto* tg = add(new Painter(
        kTrackGauge, [this](CDrawContext* c, const CRect& r) { paintGauge(c, r, trackFace, trackVu, trackHold, "TRACK", nullptr); },
        [this]() { return D::hashOf((int)(trackVu * 400) + (int)(trackHold * 100) * 1000); }));
    tg->setMouseEnabled(false);
    // (an internal track's: hidden while an external one is selected; an external one's VOLUME = its velocity)
    // top row: VOLUME, FILTER (big); bottom row: TUNE, PUNCH (small)
    topViews.push_back(knobAt(CRect(516, 49, 608, 0), E("part.level"), "VOLUME", 24, ValueShow::kHover, 13));
    topExtViews.push_back(knobAt(CRect(516, 49, 608, 0), E("ext.level"), "VELOCITY", 24, ValueShow::kHover, 13));
    topViews.push_back(knobAt(CRect(608, 55, 700, 0), E("track.cutoff"), "FILTER", 20, ValueShow::kHover, 12));
    topViews.push_back(knobAt(CRect(516, 139, 608, 0), E("track.tune"), "TUNE", 11, ValueShow::kHover, 10));
    topViews.push_back(knobAt(CRect(608, 139, 700, 0), E("track.punch"), "PUNCH", 11, ValueShow::kHover, 10));
    auto* lcd = add(new Painter(
        kLcdScreen, [this](CDrawContext* c, const CRect& r) { paintLcd(c, r); },
        [this]() {
            uint64_t h = D::hashOf(track() * 100 + editPat());
            h = D::hashOf((int)plug->ex(FD_EX_PATTERN) * 1000 + (int)plug->ex(FD_EX_QUEUED) * 7 + (int)plug->ex(FD_EX_PLAYING), h);
            h = D::hashOf(norm("kit", 0), h);
            std::string n = trackName(track());
            return D::hashBytes(n.data(), n.size(), h);
        }));
    lcd->setMouseEnabled(false);
    auto small = [&](const CRect& r, const char* t, std::function<void()> f) {
        auto* b = add(new ActionButton(r, t, std::move(f)));
        b->textSize = 10.5;
        return b;
    };
    small(CRect(883, 126, 947, 148), "KIT<", [this]() { loadKit((int)std::lround(norm("kit", 0) * (FD_KIT_COUNT - 1)) - 1); });
    small(CRect(953, 126, 1017, 148), "KIT>", [this]() { loadKit((int)std::lround(norm("kit", 0) * (FD_KIT_COUNT - 1)) + 1); });
    small(CRect(1024, 126, 1088, 148), "SND<", [this]() { stepSound(-1); });
    small(CRect(1094, 126, 1158, 148), "SND>", [this]() { stepSound(1); });
    small(CRect(883, 158, 1017, 180), "SAVE SYX", [this]() { plug->exportDialog(getFrameView()); });
    small(CRect(1024, 158, 1158, 180), "LOAD SYX", [this]() { plug->importDialog(getFrameView()); });
}

void FdEditor::buildVoices()
{
    double sw = (kVoices.getWidth() - 16) / 4;
    for (int l = 0; l < FD_LAYERS; l++) {
        double x0 = kVoices.left + 8 + l * sw;
        char t[16];
        std::snprintf(t, sizeof t, "VOICE %d", l + 1);
        // the tab: selects the voice the VOICE page edits
        auto* tabv = add(new Painter(
            CRect(x0 + 8, kVoices.top + 13, x0 + sw - 8, kVoices.top + 37),
            [this, l, t = std::string(t)](CDrawContext* c, const CRect& r) {
                bool sel = voice() == l;
                D::gradientRound(c, r, 5, sel ? CColor(248, 238, 212) : CColor(206, 194, 164),
                                 sel ? CColor(222, 208, 176) : CColor(160, 150, 126));
                D::text(c, r, t, 16, kInk);
                if (sel) D::fillRound(c, CRect(r.left + 10, r.bottom - 4, r.right - 10, r.bottom - 1), 1, kOrange);
            },
            [this]() { return (uint64_t)voice(); }));
        tabv->onDown = [this, l](CPoint, int, bool) {
            plug->uiState[kUiVoice] = l;
            for (size_t i = 0; i < voicePageKnobs.size(); i++) {
                voicePageKnobs[i]->base = V(l, voicePageKeys[i]);
                voicePageKnobs[i]->label = voicePageKeys[i] == std::string("filter") ? "FILTER" : voicePageKnobs[i]->label;
            }
            retarget();
            showPage(kPageVoice);
            return true;
        };
        voiceViews.push_back(tabv);
        // ENGINE: the model, a key that steps through them (wheel / drag too); ON beside it
        ParamID mid = V(l, "model");
        auto* eng = add(new Painter(
            CRect(x0 + 10, kVoices.top + 42, x0 + sw - 62, kVoices.top + 70),
            [this, mid](CDrawContext* c, const CRect& r) {
                ParamID id = mid + (ParamID)plug->selectedPart();
                int m = std::clamp((int)std::lround(plug->uiNorm(id) * (FD_NUM_MODELS - 1)), 0, FD_NUM_MODELS - 1);
                D::text(c, CRect(r.left, r.top, r.left + 46, r.bottom), "ENGINE", 10, D::style().text, 0);
                CRect box(r.left + 48, r.top + 2, r.right, r.bottom - 2);
                D::lcdScreen(c, box);
                D::lcdText(c, CPoint(box.left + 6, box.top + 6), fd_model_names[m], 1.8, D::style().lcdOn);
            },
            [this, mid]() { return D::hashOf(plug->uiNorm(mid + (ParamID)plug->selectedPart())); }));
        auto stepModel = [this, mid](int d) {
            ParamID id = mid + (ParamID)plug->selectedPart();
            int m = (int)std::lround(plug->uiNorm(id) * (FD_NUM_MODELS - 1)) + d;
            m = (m + FD_NUM_MODELS) % FD_NUM_MODELS;
            plug->uiEdit(id, (double)m / (FD_NUM_MODELS - 1));
        };
        eng->onDown = [stepModel](CPoint at, int, bool shift) {
            (void)at;
            stepModel(shift ? -1 : 1);
            return true;
        };
        eng->onWheel = [stepModel](CPoint, double dy) { stepModel(dy > 0 ? 1 : -1); };
        voiceViews.push_back(eng);
        // knobs: PITCH, DRIVE on the left; DECAY, TONE, NUDGE (its microtiming, +-50 ms) beside them;
        // a level fader with its meter
        voiceViews.push_back(knobAt(CRect(x0 + 6, kVoices.top + 76, x0 + 92, 0), V(l, "tune"), "PITCH", 26, ValueShow::kHover, 13));
        voiceViews.push_back(knobAt(CRect(x0 + 6, kVoices.top + 166, x0 + 92, 0), V(l, "drive"), "DRIVE", 26, ValueShow::kHover, 13));
        voiceViews.push_back(knobAt(CRect(x0 + 84, kVoices.top + 76, x0 + 140, 0), V(l, "decay"), "DECAY", 15, ValueShow::kHover, 10));
        voiceViews.push_back(knobAt(CRect(x0 + 84, kVoices.top + 135, x0 + 140, 0), V(l, "tone"), "TONE", 15, ValueShow::kHover, 10));
        voiceViews.push_back(knobAt(CRect(x0 + 84, kVoices.top + 194, x0 + 140, 0), V(l, "nudge"), "NUDGE", 15, ValueShow::kHover, 10));
        auto* f = add(new Fader(CRect(x0 + 142, kVoices.top + 78, x0 + sw - 8, kVoices.top + 254), this, V(l, "level"), kSelected, 0, ""));
        f->meter = [this, l]() { return voiceLevel[(size_t)(plug->selectedPart() * 4 + l)]; };
        voiceViews.push_back(f);
        auto* on = add(new Toggle(CRect(x0 + sw - 58, kVoices.top + 42, x0 + sw - 10, kVoices.top + 70), this, V(l, "on"), kSelected, 0, "ON"));
        on->litColor = kAmber;
        voiceViews.push_back(on);
    }
    // an external track instead: where it goes (over the voices, opaque)
    auto* backing = add(new Painter(CRect(kVoices.left + 7, kVoices.top + 7, kVoices.right - 7, kVoices.bottom - 2),
                                    [](CDrawContext* c, const CRect& r) { D::fillRound(c, r, 8, CColor(30, 31, 35)); }));
    extViews.push_back(backing);
    auto* title = add(new Painter(CRect(kVoices.left + 20, kVoices.top + 12, kVoices.right - 20, kVoices.top + 46),
                                  [this](CDrawContext* c, const CRect& r) {
                                      char b[48];
                                      std::snprintf(b, sizeof b, "EXTERNAL TRACK %d  ->  MIDI OUT", track() + 1);
                                      D::gradientRound(c, r, 5, CColor(206, 214, 222), CColor(150, 160, 172));
                                      D::text(c, r, b, 18, kInk);
                                  },
                                  [this]() { return (uint64_t)track(); }));
    extViews.push_back(title);
    double w = (kVoices.getWidth() - 40) / 4;
    const char* keys[4] = {"ext.port", "ext.channel", "ext.note", "ext.level"};
    const char* names[4] = {"PORT", "CHANNEL", "NOTE", "VELOCITY"};
    for (int i = 0; i < 4; i++)
        extViews.push_back(knobAt(CRect(kVoices.left + 20 + i * w, kVoices.top + 56, kVoices.left + 20 + (i + 1) * w, 0), E(keys[i]),
                                  names[i], 28, ValueShow::kAlways, 14));
    auto* em = add(new Toggle(CRect(kVoices.left + 220, kVoices.top + 196, kVoices.left + 360, kVoices.top + 226), this, E("ext.mute"),
                              kSelected, 0, "MUTE"));
    em->litColor = kLedRed;
    auto* es = add(new Toggle(CRect(kVoices.left + 400, kVoices.top + 196, kVoices.left + 540, kVoices.top + 226), this, E("ext.solo"),
                              kSelected, 0, "SOLO"));
    es->litColor = kSoloColor;
    extViews.push_back(em);
    extViews.push_back(es);
    auto* note = add(new Painter(CRect(kVoices.left + 20, kVoices.top + 234, kVoices.right - 20, kVoices.top + 256),
                                 [](CDrawContext* c, const CRect& r) {
                                     D::text(c, r, "Notes go to the plug-in's MIDI outputs (port = output 1..8). Step note = +semitones.",
                                             11, D::style().dim);
                                 }));
    note->setMouseEnabled(false);
    extViews.push_back(note);
}

void FdEditor::buildDrawer()
{
    const CRect& d = kDrawer;
    double tw = (d.getWidth() - 16) / kNumPages;
    for (int p = 0; p < kNumPages; p++) {
        auto* b = add(new ActionButton(CRect(d.left + 8 + p * tw + 2, d.top + 4, d.left + 8 + (p + 1) * tw - 2, d.top + 26), kPageNames[p],
                                       [this, p]() { showPage(p); }, [this, p]() { return plug->drawerPage == p; }));
        b->textSize = 11;
        b->litColor = kOrange;
        drawerTabs.push_back(b);
    }
    CRect area(d.left + 14, d.top + 36, d.right - 14, d.bottom - 8);
    auto row = [&](int page, double top, double r, std::vector<std::pair<const char*, const char*>> keys) {
        knobRow(area, top, r, std::move(keys), ValueShow::kHover, 10, &pages[(size_t)page]);
    };
    // VOICE: the selected voice, deep (bases move with the voice tab)
    {
        static const char* const k1[] = {"sweep", "sweep.time", "color", "snap", "attack", "vel", "pan", "vintage", "eq.low", "eq.mid", "eq.freq", "eq.high"};
        static const char* const n1[] = {"SWEEP", "SWP T", "COLOR", "SNAP", "ATTACK", "VELO", "PAN", "VINTAGE", "LOW", "MID", "M FREQ", "HIGH"};
        static const char* const k2[] = {"filter", "cutoff", "reso", "delay", "delay.time", "delay.fb", "reverb", "reverb.size"};
        static const char* const n2[] = {"FILTER", "CUTOFF", "RESO", "DELAY", "D TIME", "D FB", "REVERB", "R SIZE"};
        double w1 = area.getWidth() / 12, w2 = area.getWidth() / 12;
        for (int i = 0; i < 12; i++) {
            Knob* k = knobAt(CRect(area.left + i * w1, area.top, area.left + (i + 1) * w1, 0), V(voice(), k1[i]), n1[i], 15,
                             ValueShow::kHover, 10);
            voicePageKnobs.push_back(k), voicePageKeys.push_back(k1[i]), pages[kPageVoice].push_back(k);
        }
        for (int i = 0; i < 8; i++) {
            Knob* k = knobAt(CRect(area.left + i * w2, area.top + 82, area.left + (i + 1) * w2, 0), V(voice(), k2[i]), n2[i], 15,
                             ValueShow::kHover, 10);
            voicePageKnobs.push_back(k), voicePageKeys.push_back(k2[i]), pages[kPageVoice].push_back(k);
        }
        auto* lbl = add(new Painter(CRect(area.left + 8 * w2, area.top + 90, area.right, area.top + 150),
                                    [this](CDrawContext* c, const CRect& r) {
                                        char b[64];
                                        std::snprintf(b, sizeof b, "VOICE %d  -  TRACK %d", voice() + 1, track() + 1);
                                        D::text(c, CRect(r.left, r.top, r.right, r.top + 18), b, 13, kCream);
                                        D::text(c, CRect(r.left, r.top + 22, r.right, r.top + 36),
                                                "hold a step + turn = lock", 10, D::style().dim);
                                    },
                                    [this]() { return (uint64_t)(voice() * 64 + track()); }));
        lbl->setMouseEnabled(false);
        pages[kPageVoice].push_back(lbl);
    }
    // TRACK: the track's bus
    row(kPageTrack, area.top, 14,
        {{"part.level", "LEVEL"}, {"part.pan", "PAN"}, {"track.accent", "ACCENT"}, {"track.choke", "CHOKE"}, {"track.note", "NOTE"},
         {"track.eq.low", "LOW"}, {"track.eq.mid", "MID"}, {"track.eq.freq", "M FREQ"}, {"track.eq.high", "HIGH"},
         {"track.filter", "FILTER"}, {"track.reso", "RESO"}, {"track.vintage", "VINTAGE"}, {"track.reverb.damp", "R DAMP"}});
    row(kPageTrack, area.top + 82, 14,
        {{"comp.threshold", "THRESH"}, {"comp.ratio", "RATIO"}, {"comp.attack", "ATTACK"}, {"comp.release", "RELEASE"},
         {"comp.makeup", "MAKEUP"}, {"track.delay", "DELAY"}, {"track.delay.time", "D TIME"}, {"track.delay.fb", "D FB"},
         {"track.reverb", "REVERB"}, {"track.reverb.size", "R SIZE"}});
    // TRIG: the selected step (Shift-click a step)
    {
        auto stepGet = [this](auto f) {
            return [this, f]() {
                int k = selStep();
                if (k < 0) return 0;
                return f(pat().step[track()][k]);
            };
        };
        auto stepSet = [this](auto f) {
            return [this, f](int v) {
                int k = selStep();
                if (k < 0) return;
                gf_seq_step_t s = pat().step[track()][k];
                f(s, v);
                setStep(track(), k, s);
            };
        };
        double w = area.getWidth() / 10;
        auto cell = [&](int i) { return CRect(area.left + i * w, area.top, area.left + (i + 1) * w, area.top + 80); };
        auto num = [](int v) { return std::to_string(v); };
        pages[kPageTrig].push_back(uiKnob(cell(0), "VEL", stepGet([](const gf_seq_step_t& s) { return (int)s.vel - 1; }),
                                          stepSet([](gf_seq_step_t& s, int v) { s.vel = (uint8_t)(v + 1); }), 127,
                                          [](int v) { return std::to_string(v + 1); }, nullptr));
        pages[kPageTrig].push_back(uiKnob(cell(1), "NOTE", stepGet([](const gf_seq_step_t& s) { return (int)s.note + 48; }),
                                          stepSet([](gf_seq_step_t& s, int v) { s.note = (int8_t)(v - 48); }), 97,
                                          [](int v) { return (v >= 48 ? "+" : "") + std::to_string(v - 48); }, nullptr));
        pages[kPageTrig].push_back(uiKnob(cell(2), "NUDGE", stepGet([](const gf_seq_step_t& s) { return (int)s.micro + 23; }),
                                          stepSet([](gf_seq_step_t& s, int v) { s.micro = (int8_t)(v - 23); }), 47,
                                          [](int v) { return std::to_string(v - 23) + "/48"; }, nullptr));
        pages[kPageTrig].push_back(uiKnob(cell(3), "COND", stepGet([](const gf_seq_step_t& s) { return (int)s.cond; }),
                                          stepSet([](gf_seq_step_t& s, int v) { s.cond = (uint8_t)v; }), GF_NUM_CONDS, condText, nullptr));
        pages[kPageTrig].push_back(uiKnob(cell(4), "CHANCE", stepGet([](const gf_seq_step_t& s) { return (int)s.prob; }),
                                          stepSet([](gf_seq_step_t& s, int v) { s.prob = (uint8_t)v; }), 101,
                                          [](int v) { return std::to_string(v) + "%"; }, nullptr));
        pages[kPageTrig].push_back(uiKnob(cell(5), "RATCHET", stepGet([](const gf_seq_step_t& s) { return s.retrig < 2 ? 0 : s.retrig - 1; }),
                                          stepSet([](gf_seq_step_t& s, int v) { s.retrig = (uint8_t)(v ? v + 1 : 0); }), 16,
                                          [](int v) { return v ? std::to_string(v + 1) + "x" : std::string("OFF"); }, nullptr));
        pages[kPageTrig].push_back(uiKnob(cell(6), "RATE", stepGet([](const gf_seq_step_t& s) { return (int)s.rrate; }),
                                          stepSet([](gf_seq_step_t& s, int v) { s.rrate = (uint8_t)v; }), GF_NUM_RRATES,
                                          [](int v) { return std::string(gf_seq_rrate_names[v]); }, nullptr));
        pages[kPageTrig].push_back(uiKnob(cell(7), "RAMP", stepGet([](const gf_seq_step_t& s) { return (int)s.rcurve / 10 + 10; }),
                                          stepSet([](gf_seq_step_t& s, int v) { s.rcurve = (int8_t)((v - 10) * 10); }), 21,
                                          [](int v) { return std::to_string((v - 10) * 10); }, nullptr));
        pages[kPageTrig].push_back(uiKnob(cell(8), "LENGTH", stepGet([](const gf_seq_step_t& s) { return (int)s.len; }),
                                          stepSet([](gf_seq_step_t& s, int v) { s.len = (uint8_t)v; }), 65,
                                          [](int v) { return v ? std::to_string(v) + "/8" : std::string("1/2"); }, nullptr));
        (void)num;
        double bw = area.getWidth() / 6;
        auto flag = [&](int i, const char* name, uint8_t bit) {
            key(CRect(area.left + i * bw + 6, area.top + 98, area.left + (i + 1) * bw - 6, area.top + 126), [name]() { return std::string(name); },
                [this, bit]() {
                    int k = selStep();
                    return k >= 0 && (pat().step[track()][k].flags & bit);
                },
                [this, bit]() {
                    int k = selStep();
                    if (k < 0) return;
                    gf_seq_step_t s = pat().step[track()][k];
                    s.flags ^= bit;
                    setStep(track(), k, s);
                },
                nullptr, kAmber, &pages[kPageTrig]);
        };
        flag(0, "TRIG", GF_STEP_TRIG);
        flag(1, "ACCENT", GF_STEP_ACCENT);
        flag(2, "LOCK TRIG", GF_STEP_LOCK);
        flag(3, "SLIDE", GF_STEP_SLIDE);
        key(CRect(area.left + 4 * bw + 6, area.top + 98, area.left + 5 * bw - 6, area.top + 126), []() { return std::string("CLEAR LOCKS"); },
            nullptr,
            [this]() {
                int k = selStep();
                if (k < 0) return;
                uint8_t c[GF_SEQ_CMD];
                gf_seq_cmd_unlock(c, (uint8_t)editPat(), (uint8_t)track(), (uint8_t)k, 0xFFFF);
                plug->edit(c);
            },
            nullptr, kRedKey, &pages[kPageTrig]);
        auto* info = add(new Painter(CRect(area.left + 5 * bw, area.top + 98, area.right, area.top + 126),
                                     [this](CDrawContext* c, const CRect& r) {
                                         int k = selStep();
                                         char b[48];
                                         uint16_t first = 0;
                                         if (k < 0) std::snprintf(b, sizeof b, "Shift-click a step");
                                         else std::snprintf(b, sizeof b, "STEP %d: %d LOCKS", k + 1,
                                                            gf_seq_locks_at(&pat(), (uint8_t)track(), (uint8_t)k, &first));
                                         D::text(c, r, b, 11, D::style().text);
                                     },
                                     [this]() {
                                         uint16_t first = 0;
                                         int k = selStep();
                                         return D::hashOf(k * 1000 + (k >= 0 ? gf_seq_locks_at(&pat(), (uint8_t)track(), (uint8_t)k, &first) : 0));
                                     }));
        info->setMouseEnabled(false);
        pages[kPageTrig].push_back(info);
    }
    // SEQ: the track's settings in this pattern, the pattern's, and edits
    {
        auto tGet = [this](auto f) { return [this, f]() { return f(trk()); }; };
        auto tSet = [this](auto f) {
            return [this, f](int v) {
                gf_seq_track_t t = trk();
                f(t, v);
                setTrack(track(), t);
            };
        };
        double w = area.getWidth() / 10;
        auto cell = [&](int i) { return CRect(area.left + i * w, area.top, area.left + (i + 1) * w, area.top + 80); };
        auto& pg = pages[kPageSeq];
        pg.push_back(uiKnob(cell(0), "LENGTH", tGet([](const gf_seq_track_t& t) { return t.length - 1; }),
                            tSet([](gf_seq_track_t& t, int v) { t.length = (uint8_t)(v + 1); }), GF_SEQ_STEPS,
                            [](int v) { return std::to_string(v + 1); }, nullptr));
        pg.push_back(uiKnob(cell(1), "SCALE", tGet([](const gf_seq_track_t& t) { return (int)t.scale; }),
                            tSet([](gf_seq_track_t& t, int v) { t.scale = (uint8_t)v; }), GF_NUM_SCALES,
                            [](int v) { return std::string(gf_seq_scale_names[v]); }, nullptr));
        pg.push_back(uiKnob(cell(2), "EUCLID", tGet([](const gf_seq_track_t& t) { return (int)t.pulses; }),
                            tSet([](gf_seq_track_t& t, int v) { t.pulses = (uint8_t)std::min(v, (int)t.length); }), GF_SEQ_STEPS + 1,
                            [](int v) { return v ? std::to_string(v) : std::string("OFF"); }, nullptr));
        pg.push_back(uiKnob(cell(3), "ROTATE", tGet([](const gf_seq_track_t& t) { return (int)t.rotate; }),
                            tSet([](gf_seq_track_t& t, int v) { t.rotate = (uint8_t)v; }), GF_SEQ_STEPS,
                            [](int v) { return std::to_string(v); }, nullptr));
        pg.push_back(uiKnob(cell(4), "DENSITY", tGet([](const gf_seq_track_t& t) { return (int)t.density / 10 + 10; }),
                            tSet([](gf_seq_track_t& t, int v) { t.density = (int8_t)((v - 10) * 10); }), 21,
                            [](int v) { return std::to_string((v - 10) * 10); }, nullptr));
        pg.push_back(uiKnob(cell(5), "VARIATION", tGet([](const gf_seq_track_t& t) { return (int)t.variation / 5; }),
                            tSet([](gf_seq_track_t& t, int v) { t.variation = (uint8_t)(v * 5); }), 21,
                            [](int v) { return std::to_string(v * 5) + "%"; }, nullptr));
        pg.push_back(uiKnob(cell(6), "SEED", tGet([](const gf_seq_track_t& t) { return (int)t.seed; }),
                            tSet([](gf_seq_track_t& t, int v) { t.seed = (uint8_t)v; }), 100,
                            [](int v) { return std::to_string(v); }, nullptr));
        pg.push_back(uiKnob(cell(7), "FILL ROLE", tGet([](const gf_seq_track_t& t) { return (int)t.role; }),
                            tSet([](gf_seq_track_t& t, int v) { t.role = (uint8_t)v; }), GF_NUM_ROLES,
                            [](int v) { return std::string(kRoleNames[v]); }, nullptr));
        pg.push_back(uiKnob(cell(8), "MASTER LEN", [this]() { return (int)pat().master; },
                            [this](int v) {
                                uint8_t c[GF_SEQ_CMD];
                                gf_seq_cmd_simple(c, GF_SEQ_OP_MASTER, (uint8_t)editPat(), (uint8_t)v, 0, 0);
                                plug->edit(c);
                            },
                            129, [](int v) { return v ? std::to_string(v) : std::string("OFF"); }, nullptr));
        double bw = area.getWidth() / 7;
        auto act = [&](int i, const char* name, std::function<void()> f, CColor col) {
            key(CRect(area.left + i * bw + 5, area.top + 98, area.left + (i + 1) * bw - 5, area.top + 126), [name]() { return std::string(name); },
                nullptr, std::move(f), nullptr, col, &pg);
        };
        auto simple = [this](uint8_t op, int a, int b, int c2, int d2) {
            uint8_t c[GF_SEQ_CMD];
            gf_seq_cmd_simple(c, op, (uint8_t)a, (uint8_t)b, (uint8_t)c2, (uint8_t)d2);
            plug->edit(c);
        };
        act(0, "<< SHIFT", [this, simple]() { simple(GF_SEQ_OP_SHIFT, editPat(), track(), (uint8_t)-1, 0); }, kCream);
        act(1, "SHIFT >>", [this, simple]() { simple(GF_SEQ_OP_SHIFT, editPat(), track(), 1, 0); }, kCream);
        act(2, "MUTATE", [this, simple]() {
                rng ^= rng << 13, rng ^= rng >> 17, rng ^= rng << 5;
                simple(GF_SEQ_OP_MUTATE, editPat(), track(), (int)(rng & 0xFF), 50);
            }, kAmber);
        act(3, "CLEAR TRK", [this, simple]() { simple(GF_SEQ_OP_CLEAR_TRACK, editPat(), track(), 0, 0); }, kRedKey);
        act(4, "CLEAR PTN", [this, simple]() { simple(GF_SEQ_OP_CLEAR_PAT, editPat(), 0, 0, 0); }, kRedKey);
        act(5, "COPY > NEXT", [this, simple]() {
                int to = (editPat() + 1) % GF_SEQ_PATTERNS;
                simple(GF_SEQ_OP_COPY_PAT, editPat(), to, 0, 0);
            }, kSlate);
        act(6, "TRK > ALL PTN", [this, simple]() {
                for (int p = 0; p < 16; p++) {
                    int to = (editPat() / 16) * 16 + p;
                    if (to != editPat()) simple(GF_SEQ_OP_COPY_TRACK, editPat(), track(), to, track());
                }
            }, kSlate);
    }
    // MOD: audio-reactive modulation, the track's slots and the master's (gf_mod.h)
    modPage(CRect(area.left, area.top + 6, area.right, area.top + 112), pages[kPageMod], FD_EX_MOD, "TRACK", 16, ValueShow::kAlways, 10);
}

// PERFORM (a mode: the whole centre): live FX (held), fills, recording, pattern change
void FdEditor::buildPerform()
{
    auto& pg = modeViews[kModePerf];
    const double l = kCenter.left + 16, r = kCenter.right - 16, bw = (r - l) / 5;
    for (int i = 1; i < FD_NUM_PERF; i++) {
        int col = (i - 1) % 5, rw = (i - 1) / 5;
        CRect k(l + col * bw + 5, kCenter.top + 50 + rw * 98, l + (col + 1) * bw - 5, kCenter.top + 50 + rw * 98 + 90);
        std::string name = fd_perf_names[i];
        for (auto& ch : name) ch = (char)std::toupper((unsigned char)ch);
        key(k, [name]() { return name; }, [this, i]() { return (int)std::lround(norm("perf.fx", 0) * (FD_NUM_PERF - 1)) == i; },
            [this, i]() { plug->uiEdit(E("perf.fx"), (double)i / (FD_NUM_PERF - 1)); },
            [this]() { plug->uiEdit(E("perf.fx"), 0.0); }, i <= 4 ? kOrange : i <= 7 ? kAmber : kSlate, &pg, 15);
    }
    const double y = kCenter.top + 258;
    knobRow(CRect(l, 0, l + 560, 0), y, 24,
            {{"perf.amount", "AMOUNT"}, {"fill.every", "FILL EVERY"}, {"fill.style", "FILL"}, {"rec.quantize", "REC QUANT"}},
            ValueShow::kAlways, 12, &pg);
    auto* sw = add(new Toggle(CRect(r - 190, y + 26, r - 10, y + 62), this, E("seq.switch"), kFixed, 0, "PTN: AT END"));
    sw->onText = "PTN: AT ONCE";
    sw->textSize = 12;
    pg.push_back(sw);
    auto* hint = add(new Painter(CRect(l, kCenter.bottom - 70, r, kCenter.bottom - 46), [](CDrawContext* c, const CRect& rr) {
        D::text(c, rr, "hold a key: the effect plays while it's down (on the master)", 12, D::style().dim);
    }));
    hint->setMouseEnabled(false);
    pg.push_back(hint);
}

// MIX (a mode: the whole centre): 16 tracks a page, each FILTER, VOLUME (an external one's VELOCITY),
// mute, solo, meter; UNSOLO / UNMUTE, the keyboard's map
void FdEditor::buildMix()
{
    auto& pg = modeViews[kModeMix];
    const double top = kCenter.top + 13, l = kCenter.left + 14, r = kCenter.right - 14;
    for (int p = 0; p < 2; p++) {
        auto* b = add(new ActionButton(CRect(l + p * 116, top, l + p * 116 + 110, top + 24), p ? "TRACKS 17-32" : "TRACKS 1-16",
                                       [this, p]() {
                                           plug->uiState[kUiMixPage] = p;
                                           showVoiceOrExt();
                                       },
                                       [this, p]() { return mixPage() == p; }));
        b->textSize = 11;
        b->litColor = p ? kSlate : kOrange;
        pg.push_back(b);
    }
    auto* us = add(new ActionButton(CRect(r - 300, top, r - 206, top + 24), "UNSOLO",
                                    [this]() {
                                        uint32_t s = solo32();
                                        uint32_t want = s ? 0 : solo32Mem;
                                        if (s) solo32Mem = s;
                                        for (int t = 0; t < 32; t++) setSolo(t, (want >> t) & 1u);
                                    },
                                    [this]() { return solo32() != 0; }));
    us->litColor = kSoloColor;
    us->textSize = 11;
    us->label = [this]() { return solo32() == 0 && solo32Mem ? std::string("RESOLO") : std::string("UNSOLO"); };
    auto* um = add(new ActionButton(CRect(r - 200, top, r - 106, top + 24), "UNMUTE",
                                    [this]() {
                                        uint32_t m = 0;
                                        for (int t = 0; t < 32; t++) m |= (uint32_t)muted(t) << t;
                                        uint32_t want = m ? 0 : mute32Mem;
                                        if (m) mute32Mem = m;
                                        for (int t = 0; t < 32; t++) setMute(t, (want >> t) & 1u);
                                    },
                                    [this]() {
                                        for (int t = 0; t < 32; t++)
                                            if (muted(t)) return true;
                                        return false;
                                    }));
    um->litColor = kLedRed;
    um->textSize = 11;
    auto* kb = add(new Toggle(CRect(r - 100, top, r, top + 24), this, E("input.map"), kFixed, 0, "IN: CHROM"));
    kb->onText = "IN: DRUM MAP";
    kb->textSize = 10;
    pg.push_back(us);
    pg.push_back(um);
    pg.push_back(kb);
    // the strips
    const double y0 = kCenter.top + 46, w = mixStripW();
    for (int p = 0; p < 2; p++) {
        auto& mp = mixPages[(size_t)p];
        auto* head = add(new Painter(
            CRect(l, y0, r, y0 + 32), [this, p](CDrawContext* c, const CRect& rr) { paintMixHead(c, rr, p); },
            [this, p]() {
                uint64_t h = D::hashOf(track() * 3 + p);
                for (int i = 0; i < 16; i++) {
                    std::string n = trackName(p * 16 + i);
                    h = D::hashBytes(n.data(), n.size(), h);
                }
                return h;
            }));
        head->onDown = [this, p, l, w](CPoint at, int, bool) {
            selectTrack(p * 16 + std::clamp((int)((at.x - l) / w), 0, 15));
            return true;
        };
        mp.push_back(head);
        for (int i = 0; i < 16; i++) {
            int t = p * 16 + i;
            double x = mixStripX(i);
            if (t < FD_TRACKS) {
                mp.push_back(knobAt(CRect(x, y0 + 36, x + w, 0), E("track.cutoff", t), "FILTER", 13, ValueShow::kHover, 9, kFixed));
                mp.push_back(knobAt(CRect(x, y0 + 88, x + w, 0), E("part.level", t), "VOLUME", 15, ValueShow::kHover, 9, kFixed));
            } else {
                int k = t - FD_TRACKS;
                // where it goes (in FILTER's place: an external track has none)
                auto* dest = add(new Painter(
                    CRect(x, y0 + 40, x + w, y0 + 82),
                    [this, k](CDrawContext* c, const CRect& rr) {
                        ParamID port = E("ext.port", k), ch = E("ext.channel", k);
                        D::text(c, CRect(rr.left, rr.top + 2, rr.right, rr.top + 14), "OUT " + text(port, plug->uiNorm(port)), 8.5,
                                D::style().text);
                        D::text(c, CRect(rr.left, rr.top + 16, rr.right, rr.top + 28), "CH " + text(ch, plug->uiNorm(ch)), 8.5,
                                D::style().text);
                    },
                    [this, k]() { return D::hashOf(plug->uiNorm(E("ext.port", k)), D::hashOf(plug->uiNorm(E("ext.channel", k)))); }));
                dest->setMouseEnabled(false);
                mp.push_back(dest);
                mp.push_back(knobAt(CRect(x, y0 + 88, x + w, 0), E("ext.level", k), "VELO", 15, ValueShow::kHover, 9, kFixed));
            }
        }
        const double ly = y0 + 146;
        auto* low = add(new Painter(
            CRect(l, ly, r, kCenter.bottom - 34), [this, p](CDrawContext* c, const CRect& rr) { paintMixLow(c, rr, p); },
            [this, p]() {
                uint64_t h = D::hashOf(p);
                for (int i = 0; i < 16; i++) {
                    int t = p * 16 + i;
                    h = D::hashOf((int)(trackLevel[(size_t)t] * 40) + 64 * (int)muted(t) + 128 * (int)soloed(t), h);
                }
                return h;
            }));
        low->onDown = [this, p, l, w, ly](CPoint at, int, bool) {
            int t = p * 16 + std::clamp((int)((at.x - l) / w), 0, 15);
            double y = at.y - ly;
            if (y < 22) setMute(t, !muted(t));
            else if (y < 46) setSolo(t, !soloed(t));
            else selectTrack(t);
            return true;
        };
        mp.push_back(low);
    }
}

void FdEditor::buildSteps()
{
    stepRow = add(new Painter(
        CRect(kSteps.left, kSteps.top, kSteps.right, kSteps.bottom), [this](CDrawContext* c, const CRect& r) { paintSteps(c, r); },
        [this]() {
            const gf_seq_pattern_t& p = pat();
            int t = track(), pg = plug->uiState[kUiStepPage];
            uint64_t h = D::hashBytes(&p.step[t][pg * 16], 16 * sizeof(gf_seq_step_t), D::hashOf(t * 64 + pg));
            h = D::hashOf(p.trk[t], h);
            h = D::hashOf(p.nlocks, h);
            h = D::hashOf((int)plug->ex(FD_EX_STEP + t) * 4 + (plug->ex(FD_EX_PLAYING) > 0.5f) + 2 * ((int)plug->ex(FD_EX_PATTERN) == editPat()), h);
            h = D::hashOf(heldStep * 1000 + selStep() + 100000 * plug->uiState[kUiPatMode] + editPat() * 7, h);
            if (plug->uiState[kUiPatMode]) h = D::hashOf((int)plug->ex(FD_EX_QUEUED) * 3 + (int)(frameCount / 8) % 2, D::hashOf(data()->chain, h));
            return h;
        }));
    stepRow->onDown = [this](CPoint at, int, bool shift) {
        double sw = (kSteps.getWidth() - 16) / 16.0;
        int i = std::clamp((int)((at.x - kSteps.left - 8) / sw), 0, 15);
        if (plug->uiState[kUiPatMode]) {
            int pi = (editPat() / 16) * 16 + i;
            if (shift) { // add it to the chain
                const gf_seq_data_t* d = data();
                std::vector<int> ch(d->chain, d->chain + d->chain_len);
                if (ch.empty()) ch.push_back(editPat());
                if ((int)ch.size() < GF_SEQ_CHAIN) ch.push_back(pi);
                uint8_t c[GF_SEQ_CMD] = {GF_SEQ_OP_CHAIN, (uint8_t)ch.size()};
                for (size_t k = 0; k < ch.size() && k < 12; k++) c[2 + k] = (uint8_t)ch[k];
                plug->edit(c);
                for (size_t k = 12; k < ch.size(); k++) {
                    uint8_t c2[GF_SEQ_CMD] = {GF_SEQ_OP_CHAIN_AT, (uint8_t)k, (uint8_t)ch[k]};
                    plug->edit(c2);
                }
            } else {
                uint8_t c[GF_SEQ_CMD] = {GF_SEQ_OP_CHAIN, 0};
                if (data()->chain_len) plug->edit(c);
                plug->uiEdit(E("seq.pattern"), (double)pi / (GF_SEQ_PATTERNS - 1));
            }
            return true;
        }
        int k = plug->uiState[kUiStepPage] * 16 + i;
        if (shift) {
            plug->uiState[kUiStep] = k + 1;
            showPage(kPageTrig);
            return true;
        }
        heldStep = k;
        lockedWhileHeld = false;
        return true;
    };
    stepRow->onUp = [this]() {
        int k = heldStep;
        heldStep = -1;
        if (k < 0) return;
        if (!lockedWhileHeld) {
            gf_seq_step_t s = pat().step[track()][k];
            if (s.flags & (GF_STEP_TRIG | GF_STEP_LOCK)) {
                s = gf_seq_step_default();
                uint8_t c[GF_SEQ_CMD];
                gf_seq_cmd_unlock(c, (uint8_t)editPat(), (uint8_t)track(), (uint8_t)k, 0xFFFF);
                plug->edit(c);
            } else {
                s.flags |= GF_STEP_TRIG;
            }
            setStep(track(), k, s);
        }
        retarget(); // the knobs back to the sound's own values
    };
    // pages of 16 (up to 64 steps), and bank buttons for patterns
    for (int p = 0; p < 4; p++) {
        char t[8];
        std::snprintf(t, sizeof t, "%d-%d", p * 16 + 1, p * 16 + 16);
        auto* b = add(new ActionButton(CRect(kSteps.right - 4 - (4 - p) * 54, kSteps.top - 21, kSteps.right - 8 - (3 - p) * 54, kSteps.top - 4), t,
                                       [this, p]() {
                                           if (plug->uiState[kUiPatMode]) {
                                               int pi = p * 16 + editPat() % 16;
                                               plug->uiEdit(E("seq.pattern"), (double)pi / (GF_SEQ_PATTERNS - 1));
                                           } else {
                                               plug->uiState[kUiStepPage] = p;
                                           }
                                       },
                                       [this, p]() {
                                           return plug->uiState[kUiPatMode] ? editPat() / 16 == p : plug->uiState[kUiStepPage] == p;
                                       }));
        b->textSize = 9.5;
        b->label = [this, p]() {
            if (plug->uiState[kUiPatMode]) return std::string("BANK ") + "ABCD"[p];
            char tt[8];
            std::snprintf(tt, sizeof tt, "%d-%d", p * 16 + 1, p * 16 + 16);
            return std::string(tt);
        };
    }
}

void FdEditor::buildMaster()
{
    const CRect& m = kMaster;
    double cx = m.getCenter().x;
    knobAt(CRect(m.left + 10, 60, cx, 0), E("master.drive"), "DRIVE", 24, ValueShow::kHover, 13, kFixed);
    knobAt(CRect(cx, 60, m.right - 10, 0), E("master.comp"), "COMP", 24, ValueShow::kHover, 13, kFixed);
    knobAt(CRect(m.left + 14, 148, cx, 0), E("master.eq.low"), "LOW", 14, ValueShow::kHover, 10, kFixed);
    knobAt(CRect(cx, 148, m.right - 14, 0), E("master.eq.lowmid"), "LO MID", 14, ValueShow::kHover, 10, kFixed);
    knobAt(CRect(m.left + 14, 220, cx, 0), E("master.eq.highmid"), "HI MID", 14, ValueShow::kHover, 10, kFixed);
    knobAt(CRect(cx, 220, m.right - 14, 0), E("master.eq.high"), "HIGH", 14, ValueShow::kHover, 10, kFixed);
    // the CRT: the master output, one beam (as Gnomerheim's)
    auto* scope = add(new Painter(kScope, [this](CDrawContext* c, const CRect& r) { paintScope(c, r); },
                                  [this]() { return (uint64_t)(frameCount / 2); })); // 15 fps
    scope->setMouseEnabled(false);
    // the centre's modes: TRACK, PERFORM, MIX
    for (int md = 0; md < kNumModes; md++) {
        auto* b = add(new Painter(
            CRect(kModes.left + 8, kModes.top + 8 + md * 46, kModes.right - 8, kModes.top + 44 + md * 46),
            [this, md](CDrawContext* c, const CRect& r) {
                bool sel = mode() == md;
                D::gradientRound(c, r, 5, sel ? CColor(248, 238, 212) : CColor(120, 114, 98), sel ? CColor(222, 208, 176) : CColor(78, 74, 64));
                D::text(c, r, kModeNames[md], 18, sel ? kInk : D::withAlpha(kCream, 0.85));
                if (sel) D::fillRound(c, CRect(r.left + 12, r.bottom - 4, r.right - 12, r.bottom - 1), 1, kOrange);
            },
            [this]() { return (uint64_t)mode(); }));
        b->onDown = [this, md](CPoint, int, bool) {
            setMode(md);
            return true;
        };
    }
    auto* f = add(new Fader(CRect(cx - 50, 590, cx + 6, 738), this, E("master.volume"), kFixed, 0, "OUT"));
    f->ladder = false;
    auto* meter = add(new Painter(
        CRect(cx + 18, 598, cx + 48, 730),
        [this](CDrawContext* c, const CRect& r) {
            for (int ch = 0; ch < 2; ch++) {
                CRect b(r.left + ch * 16, r.top, r.left + ch * 16 + 10, r.bottom);
                D::fillRound(c, b, 3, CColor(8, 8, 10));
                double v = std::clamp(outLevel[(size_t)ch], 0.0, 1.0);
                if (v > 0.005) {
                    CRect lit(b.left + 2, b.bottom - 2 - (b.getHeight() - 4) * v, b.right - 2, b.bottom - 2);
                    D::fillRound(c, lit, 2, v > 0.92 ? kLedRed : kAmber);
                }
            }
        },
        [this]() { return D::hashOf((int)(outLevel[0] * 60) * 100 + (int)(outLevel[1] * 60)); }));
    meter->setMouseEnabled(false);
}

void FdEditor::showPage(int p) // a drawer page (TRACK mode)
{
    plug->drawerPage = std::clamp(p, 0, kNumPages - 1);
    plug->uiState[kUiMode] = kModeTrack;
    showVoiceOrExt();
}

void FdEditor::setMode(int m)
{
    plug->uiState[kUiMode] = std::clamp(m, 0, kNumModes - 1);
    showVoiceOrExt();
}

void FdEditor::showVoiceOrExt()
{
    bool ext = external(), tm = mode() == kModeTrack;
    plug->drawerPage = std::clamp(plug->drawerPage, 0, kNumPages - 1);
    for (CView* v : topViews) v->setVisible(!ext);
    for (CView* v : topExtViews) v->setVisible(ext);
    for (CView* v : voiceViews) v->setVisible(tm && !ext);
    for (CView* v : extViews) v->setVisible(tm && ext);
    for (CView* v : drawerTabs) v->setVisible(tm);
    for (int i = 0; i < kNumPages; i++)
        for (CView* v : pages[(size_t)i]) v->setVisible(tm && i == plug->drawerPage);
    for (int m = 0; m < kNumModes; m++)
        for (CView* v : modeViews[(size_t)m]) v->setVisible(mode() == m);
    for (int p = 0; p < 2; p++)
        for (CView* v : mixPages[(size_t)p]) v->setVisible(mode() == kModeMix && mixPage() == p);
    if (getFrameView()) getFrameView()->invalid();
}

// ---- edits: parameter locks -----------------------------------------------------------------------
// While a step is held (or, recording, the step playing), a knob of the track's sound or bus sets a
// lock on that step instead of the sound.
bool FdEditor::interceptEdit(CControl* c, int phase)
{
    auto* pc = dynamic_cast<ParamControl*>(c);
    if (!pc) return false;
    uint8_t inst = 0;
    const gf_param_t* p = plug->gfParam((ParamID)c->getTag(), &inst);
    // the FILTER macro opens the track's filter (low-pass) if it was off
    if (p && phase == 0 && std::strcmp(p->key, "track.cutoff") == 0 && norm("track.filter", inst) < 0.01)
        plug->uiEdit(E("track.filter", inst), 1.0 / (FD_NUM_FILTERS - 1));
    if (!p || p->scope != GF_SCOPE_PART || external()) return false;
    bool lockable = (p->slot & 0xF000u) == FD_SLOT_VOICE || ((p->slot & 0xF000u) == FD_SLOT_TRACK && fd_param_in_sound(p));
    if (!lockable || inst != track()) return false;
    int step = heldStep;
    bool rec = norm("seq.rec", 0) >= 0.5 && plug->ex(FD_EX_PLAYING) > 0.5f;
    if (step < 0 && rec) step = (int)plug->ex(FD_EX_STEP + track());
    if (step < 0) return false;
    if (phase == 1) {
        uint8_t cmd[GF_SEQ_CMD];
        gf_seq_cmd_lock(cmd, (uint8_t)editPat(), (uint8_t)track(), (uint8_t)step, p->id,
                        (uint16_t)std::lround(std::clamp((double)c->getValue(), 0.0, 1.0) * 65535));
        plug->edit(cmd);
        const gf_seq_step_t& s = pat().step[track()][step];
        if (!(s.flags & (GF_STEP_TRIG | GF_STEP_LOCK))) { // an empty step becomes a lock trig
            gf_seq_step_t n = s;
            n.flags |= GF_STEP_LOCK;
            setStep(track(), step, n);
        }
        lockedWhileHeld = true;
    }
    return true;
}

// ---- 30 Hz -----------------------------------------------------------------------------------------
void FdEditor::tick()
{
    ++frameCount;
    plug->syncData();
    // the selection follows edit.part when the host changes it
    if (!external() && plug->selectedPart() != track()) plug->uiState[kUiTrack] = plug->selectedPart();
    // meters
    double trackPeak = 0;
    for (int t = 0; t < 32; t++) {
        double pk = plug->exPeak(FD_EX_TRACK + t);
        if (t == track()) trackPeak = pk;
        trackLevel[(size_t)t] = std::max(std::min(1.0, std::sqrt(pk)), trackLevel[(size_t)t] * 0.8);
        float hits = plug->ex(FD_EX_THITS + t);
        if (hits != lastHits[(size_t)t]) flash[(size_t)t] = 1.0, lastHits[(size_t)t] = hits;
        else flash[(size_t)t] *= 0.75;
    }
    for (int v = 0; v < 64; v++) voiceLevel[(size_t)v] = std::max(std::min(1.0, std::sqrt((double)plug->exPeak(FD_EX_VOICE + v))), voiceLevel[(size_t)v] * 0.8);
    double peak = 0;
    for (int ch = 0; ch < 2; ch++) {
        double pk = plug->exPeak(FD_EX_MASTER + ch);
        peak = std::max(peak, pk);
        outLevel[(size_t)ch] = std::max(std::min(1.0, std::sqrt(pk)), outLevel[(size_t)ch] * 0.85);
    }
    plug->meters().outPeak[0].exchange(0.f), plug->meters().outPeak[1].exchange(0.f);
    // the RPM needle: -40 dB .. +2 dB over the dial, 0 dB at 8 (VU ballistics)
    double target = peak > 1e-5 ? std::clamp((20 * std::log10(peak) + 40) / 50, 0.0, 1.05) : 0.0;
    vu += (target - vu) * 0.3;
    peakHold = std::max(target, peakHold - 0.01);
    // the track's gauge: the same scale, the selected track's post-fader peak (an external one: its velocity)
    if (vuTrack != track()) trackVu = trackHold = 0, vuTrack = track();
    target = trackPeak > 1e-5 ? std::clamp((20 * std::log10(trackPeak) + 40) / 50, 0.0, 1.05) : 0.0;
    trackVu += (target - trackVu) * 0.3;
    trackHold = std::max(target, trackHold - 0.01);
    Meters& m = plug->meters();
    uint32_t mi = m.midiIn.load(), cl = m.clips.load();
    if (mi != lastMidi) midiHold = 4, lastMidi = mi;
    if (cl != lastClip) clipHold = 15, lastClip = cl;
    if (midiHold > 0) midiHold--;
    if (clipHold > 0) clipHold--;
    // the logo's light throws: one per transient, brighter for a louder one
    CFrame* fr = getFrameView();
    CViewContainer* bv = getBodyView();
    auto bounds = [&](const Throw& th, double from, double to) {
        const Stripe& st = kStripes[th.stripe];
        double s = kLogo.getWidth();
        double x0 = kLogo.left + (st.bx + (st.tx - st.bx) * from) * s, y0 = kLogo.top + (st.by + (st.ty - st.by) * from) * s;
        double x1 = kLogo.left + (st.bx + (st.tx - st.bx) * to) * s, y1 = kLogo.top + (st.by + (st.ty - st.by) * to) * s;
        CRect r(std::min(x0, x1), std::min(y0, y1), std::max(x0, x1), std::max(y0, y1));
        return r.inset(-16, -16);
    };
    float hits = plug->ex(FD_EX_HITS);
    if (lastMasterHits < 0) lastMasterHits = hits;
    int spawn = std::min(3, (int)(hits - lastMasterHits));
    lastMasterHits = hits;
    double db = 20 * std::log10(std::max(1e-5f, plug->ex(FD_EX_HITPEAK)));
    double bright = std::clamp((db + 36) / 36, 0.12, 1.0);
    for (int i = 0; i < spawn && throws.size() < 32 && !demo; i++) {
        rng ^= rng << 13, rng ^= rng >> 17, rng ^= rng << 5;
        nextStripe = (nextStripe + 1 + (int)(rng % 5)) % kNumStripes;
        throws.push_back({nextStripe, -0.04 * i, bright});
    }
    for (Throw& th : throws) {
        if (demo) {
            if (bv) bv->invalidRect(bounds(th, 0.0, 1.0));
            continue;
        }
        double from = th.pos;
        th.pos += 0.085;
        if (bv) bv->invalidRect(bounds(th, std::max(0.0, from - 0.5), std::min(1.0, th.pos)));
    }
    throws.erase(std::remove_if(throws.begin(), throws.end(), [&](const Throw& th) {
                     if (th.pos <= 1.2) return false;
                     if (bv) bv->invalidRect(bounds(th, 0.5, 1.0));
                     return true;
                 }), throws.end());
    // a held step shows its locks on the knobs
    if (heldStep >= 0 && !external()) {
        const gf_seq_pattern_t& p = pat();
        for (ParamControl* c : controls) {
            if (c->dragging) continue;
            uint8_t inst = 0;
            const gf_param_t* gp = plug->gfParam((ParamID)c->getTag(), &inst);
            uint16_t v = 0;
            if (gp && inst == track() && gf_seq_lock_get(&p, (uint8_t)track(), (uint8_t)heldStep, gp->id, &v)) {
                c->setValue((float)(v / 65535.0));
                dirty(c);
            }
        }
    }
    if (fr) {
        std::vector<ActionButton*> buttons;
        fr->getChildViewsOfType<ActionButton>(buttons, true);
        for (ActionButton* b : buttons)
            if (b->poll()) dirty(b);
    }
}

// ---- the synth ---------------------------------------------------------------------------------------
static IPlugView* createEditor(SynthPlugin* p) { return new FdEditor(p); }

// A new instance opens on SUZUKA_90 (the reference's preset), the drum map, its patterns.
static void initialValues(SynthPlugin* p)
{
    struct Ctx {
        SynthPlugin* p;
    } c {p};
    fd_kit_values(0,
                  [](void* ctx, const struct gf_param* prm, uint8_t inst, float plain) {
                      auto* k = static_cast<Ctx*>(ctx);
                      ParamID id = engineVst((uint32_t)prm->id + (prm->scope == GF_SCOPE_PART ? inst : 0));
                      k->p->setInitial(id, gf_param_to_norm(prm, plain));
                  },
                  &c);
    const gf_param_t* map = gf_param_by_key(&fd_params, "input.map");
    p->setInitial(engineVst(map->id), gf_param_to_norm(map, FD_INPUT_DRUM_MAP));
}

static void dataInit(void* d) { fd_kit_data(0, static_cast<gf_seq_data_t*>(d)); }
static void dataCommand(void* d, const uint8_t* c) { gf_seq_apply(static_cast<gf_seq_data_t*>(d), c); }
static size_t dataWrite(const void* d, uint8_t* buf, size_t cap) { return gf_seq_write(static_cast<const gf_seq_data_t*>(d), buf, cap); }
static bool dataRead(void* d, const uint8_t* buf, size_t len) { return gf_seq_read(static_cast<gf_seq_data_t*>(d), buf, len); }
static void dataLoad(void* st, const void* d) { fd_data_load(st, static_cast<const gf_seq_data_t*>(d)); }

static const SynthInfo kInfo = [] {
    SynthInfo i {&fd_engine, "Formula Drum", "formula-drum.syx", FD_SOUND_COUNT, fd_sound_names, fd_sound_values, nullptr, nullptr,
                 createEditor, initialValues};
    i.dataSize = sizeof(gf_seq_data_t);
    i.dataInit = dataInit;
    i.dataCommand = dataCommand;
    i.dataWrite = dataWrite;
    i.dataRead = dataRead;
    i.dataLoad = dataLoad;
    i.statusExCount = FD_EX_COUNT;
    i.statusExPeaks = FD_EX_PEAKS;
    i.ranger = false; // a drum machine: no arp (midi-ranger only keeps time)
    i.sceneMorph = true; // Octatrack-style continuous parameter morphing between Scene A and B
    return i;
}();

static FUnknown* createInstance(void*) { return (IAudioProcessor*)new SynthPlugin(&kInfo); }

} // namespace fd

BEGIN_FACTORY_DEF("GoFPSynth", "https://github.com/nathanielBellamy", "mailto:")

DEF_CLASS2(INLINE_UID_FROM_FUID(fd::kUID), PClassInfo::kManyInstances, kVstAudioEffectClass, "Formula Drum (GoFP)", 0,
           Steinberg::Vst::PlugType::kInstrumentDrum, FD_VERSION_STR, kVstVersionString, fd::createInstance)

END_FACTORY
