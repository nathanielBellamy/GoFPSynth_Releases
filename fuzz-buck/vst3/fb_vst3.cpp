//------------------------------------------------------------------------------
// fb_vst3.cpp - Fuzz Buck as a VST3 instrument (plan S5): its SynthInfo, factory and editor.
//
// Everything generic (parameters, MIDI, state, presets, midi-ranger) is the family shell
// (common/vst3/gf_plugin.*). This file is the look: a layout in code, drawn with gf_draw in the
// style of fuzz-buck/images/vst3-gui-reference*.jpg.
//
//   ┌ LOGO + LEDs ┐┌──── CRT SCOPE ────┐┌ LCD: patch / part / voices ┐
//   │             ││                   │├ MOD / MASTER + out meter   ┤
//   ├ PARTS mixer ┤├ UNISON / DETUNE ──┤├ FILTER ┐┌ ENVELOPE (A/F) ┐
//   │ 4 strips,   │├ FUZZ / CRUSH ─────┤│        ││                │
//   │ bank 1..4   │├ drawer: VOICE STEREO LFO PLAY FX MOD ARP..KEYS ──┤
//   └─────────────┘└─────────────────────────────────────────────────┘
// Per-part controls follow the selected part (a strip's PART button heads it).
// The logo glitches with the sound: slices of the picture itself slip sideways (nothing new is
// drawn): thick ones with the low end (a big one on a kick), thinner with the mids, hairlines
// with the treble. Louder: more of them, slipping further.
//------------------------------------------------------------------------------
#include "gf_editor.h" // first: the SDK's single-component header
#include "gf_react.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "public.sdk/source/main/pluginfactory.h"
#include "vstgui/lib/cgradient.h"
#include "vstgui/lib/cgraphicspath.h"
#include "vstgui/lib/cgraphicstransform.h"
#include "vstgui/lib/coffscreencontext.h"

extern "C" {
#include "fb_engine.h"
#include "fb_keymap.h"
#include "fb_patches.h"
}

#define FB_VERSION_STR "0.1.0"

namespace fb {

using namespace gf;
using namespace VSTGUI;
namespace D = gf::draw;

static const FUID kUID(0x6F1D2B3A, 0x4C5E4F60, 0x8A9B0C1D, 0x2E3F4A5B);

static const D::Style kStyle = {
    CColor(18, 11, 22),    CColor(38, 24, 44),                       // chassis
    CColor(46, 30, 52),    CColor(104, 74, 114), CColor(22, 13, 26), // plate
    CColor(16, 9, 19),                                               // well
    CColor(236, 214, 204), CColor(240, 208, 190), CColor(150, 118, 140), // text, title, dim
    CColor(255, 50, 52),   CColor(255, 140, 118), CColor(96, 22, 32), // accent
    CColor(176, 96, 255),                                            // alt (scope R)
    CColor(130, 235, 96),  CColor(255, 172, 52),                     // LEDs
    CColor(38, 6, 10),     CColor(255, 72, 56), CColor(80, 18, 22, 110), // LCD
    CColor(206, 124, 62),  CColor(26, 16, 20),                       // hazard
    CColor(58, 48, 60),    CColor(12, 8, 14),                        // knob caps
    CColor(5, 2, 7, 235),                                            // crack
    "DIN Alternate",       "DIN Alternate",
};

constexpr int W = 1280, H = 800;
static const CRect kLogo(10, 10, 380, 300), kMix(10, 308, 380, 790), kScope(388, 10, 860, 300),
    kOsc(388, 308, 860, 470), kFuzz(388, 478, 860, 640), kLcd(868, 10, 1270, 190), kMod(868, 198, 1270, 300),
    kFilt(868, 308, 1050, 640), kEnv(1058, 308, 1270, 640), kDrawer(388, 648, 1270, 790);
static const CRect kScreen(410, 30, 838, 280);    // the CRT glass
static const CRect kLcdScreen(888, 46, 1250, 128); // the LCD glass
static const CRect kGlitch(96, 18, 362, 294);      // where the logo's static plays
enum { kPageVoice, kPageStereo, kPageLfo, kPagePlay, kPageFx, kPageMod, kPageArp, kPageChords, kPageRanger, kPageKeys, kNumPages };
static const char* const kPageNames[kNumPages] = {"VOICE", "STEREO", "LFO", "PLAY", "FX", "MOD", "ARP", "CHORDS", "RANGER", "KEYS"};

static std::string noteName(int n)
{
    static const char* names[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    if (n < 0 || n > 127) return "--";
    return std::string(names[n % 12]) + std::to_string(n / 12 - 1);
}

static std::string two(int n)
{
    char b[8];
    std::snprintf(b, sizeof b, "%02d", n);
    return b;
}

class FbEditor : public EditorBase
{
public:
    explicit FbEditor(SynthPlugin* p) : EditorBase(p, W, H) { D::setStyle(kStyle); }
    void build(CFrame* f) override;
    void tick() override;
    bool interceptEdit(CControl* c, int phase) override;

private:
    ParamID E(const char* k) const { return plug->engineId(k, 0); }
    // (the shared pieces: knobAt, knobRow, uiKnob, arpPage, chordsPage, rangerPage, gf_editor.h)
    Knob* knob(const CRect& cell, ParamID id, const char* label, double r, ValueShow show = ValueShow::kHover,
               double labelSize = 13)
    {
        return knobAt(cell, id, label, r, show, labelSize);
    }
    void row(const CRect& area, double top, double r, std::vector<std::pair<const char*, const char*>> keys,
             ValueShow show, double labelSize, std::vector<CView*>* page = nullptr)
    {
        knobRow(area, top, r, std::move(keys), show, labelSize, page);
    }

    void paintBackground(CDrawContext* c, const CRect& r);
    void paintScope(CDrawContext* c, const CRect& r);
    void paintLcd(CDrawContext* c, const CRect& r);
    void buildMixer();
    void buildDrawer();
    void buildKeys(std::vector<CView*>& page);
    void showPage(int page);
    void showEnv(int which);
    void glitchTick();
    void paintGlitch(CDrawContext* c);

    // the logo's glitch: one frame of it, made on the timer (15 fps), drawn as often as asked
    struct Slice {
        CRect r;
        double dx;
    };
    std::vector<Slice> slices, lastSlices;
    AudioReact react;
    uint32_t rng = 0x2545F491u;
    double rnd()
    {
        rng ^= rng << 13, rng ^= rng >> 17, rng ^= rng << 5;
        return (rng >> 8) / 16777216.0;
    }

    // the key map, UI side (decoded from the plug-in's copy, edited, handed back)
    fb_keymap_t keymap();
    void storeKeymap(const fb_keymap_t& km);
    void lockKeys(int lo, int hi);

    std::array<std::vector<CView*>, kNumPages> pages;
    std::array<std::vector<CView*>, 2> envViews;
    std::array<ActionButton*, 4> stripButtons {};
    D::Cache bgCache, scopeGlass, lcdGlass;
    std::vector<std::vector<CPoint>> trailL, trailR;
    double scopeGain = 1;
    std::array<double, kParts> level {};
    std::array<double, 2> outLevel {};
    int keyNote = 60, keyPatch = 1;
    bool learn = false;       // key-map learn armed
    std::string learned;      // what the last learn wrote, for the LCD
    uint32_t frameCount = 0;
};

// ---- static artwork ------------------------------------------------------------------------
void FbEditor::paintBackground(CDrawContext* c, const CRect& r)
{
    const D::Style& S = D::style();
    D::chassis(c, r);
    D::plate(c, kLogo, 1, true, 3);
    D::plate(c, kMix, 2, true, 2);
    D::plate(c, kScope, 3, true, 2);
    D::plate(c, kOsc, 4, true, 1);
    D::plate(c, kFuzz, 5, true, 2);
    D::plate(c, kLcd, 6, true, 1);
    D::plate(c, kMod, 7, true, 1);
    D::plate(c, kFilt, 8, true, 1);
    D::plate(c, kEnv, 9, true, 2);
    D::plate(c, kDrawer, 10, true, 1);

    // logo plate: an LED bay and the logo
    D::well(c, CRect(26, 40, 70, 214), 6); // the CLIP label ends at 203: padding below it
    D::bitmapFit(c, CRect(80, 18, 372, 292), "fuzz-buck-logo.png");
    // the CRT: a thick bezel
    CRect bez = CRect(kScreen).inset(-12, -12);
    D::fillRound(c, CRect(bez).offset(0, 3), 22, D::withAlpha(CColor(0, 0, 0), 0.6));
    D::gradientRound(c, bez, 22, D::mix(S.plateHi, S.plate, 0.4), D::mix(S.plateLo, CColor(0, 0, 0), 0.4));
    D::strokeRound(c, CRect(bez).inset(0.5, 0.5), 22, D::withAlpha(S.plateHi, 0.6));
    D::gradientRound(c, CRect(kScreen).inset(-4, -4), 18, CColor(8, 4, 10), CColor(30, 18, 34));
    // LCD module
    D::hazard(c, CRect(888, 22, 1250, 36));
    D::lcdScreen(c, kLcdScreen);
    D::text(c, CRect(888, 172, 972, 186), "PATCH", 10, S.dim);
    D::text(c, CRect(986, 172, 1106, 186), "MIDI-RANGER", 10, S.dim);
    D::text(c, CRect(1120, 172, 1250, 186), "SYSEX", 10, S.dim);
    // section titles
    D::titleText(c, CRect(kOsc.left, kOsc.top + 8, kOsc.right, kOsc.top + 34), "UNISON / DETUNE", 22);
    D::titleText(c, CRect(kFuzz.left, kFuzz.top + 8, kFuzz.right, kFuzz.top + 34), "FUZZ / CRUSH", 22);
    D::titleText(c, CRect(kMod.left, kMod.top + 6, kMod.right - 40, kMod.top + 28), "MOD / MASTER", 18);
    D::titleText(c, CRect(kFilt.left, kFilt.top + 8, kFilt.right, kFilt.top + 34), "FILTER", 22);
    D::titleText(c, CRect(kEnv.left, kEnv.top + 8, kEnv.right, kEnv.top + 34), "ENVELOPE", 22);
    D::titleText(c, CRect(kMix.left, kMix.top + 8, kMix.right, kMix.top + 34), "PARTS", 22);
    D::separator(c, CPoint(kOsc.left + 20, kOsc.bottom - 4), CPoint(kOsc.right - 20, kOsc.bottom - 4));
    // envelope letters
    for (int i = 0; i < 4; i++) {
        double x = kEnv.left + 16 + i * 48;
        D::titleText(c, CRect(x, 374, x + 48, 394), std::string(1, "ADSR"[i]), 18);
        D::titleText(c, CRect(x, 608, x + 48, 628), std::string(1, "ADSR"[i]), 14);
    }
    // output meter well, mixer hazard strip, footer
    D::well(c, CRect(kMod.right - 34, kMod.top + 12, kMod.right - 12, kMod.bottom - 12), 4);
    D::hazard(c, CRect(kMix.left + 24, kMix.bottom - 26, kMix.right - 24, kMix.bottom - 14));
    D::text(c, CRect(kFuzz.left, kFuzz.bottom - 18, kFuzz.right, kFuzz.bottom - 4), "MULTITIMBRAL SUPERSAW SYNTHESIZER",
            10, D::withAlpha(S.dim, 0.9));
    D::well(c, CRect(kDrawer.left + 10, kDrawer.top + 34, kDrawer.right - 10, kDrawer.bottom - 8), 6);
}

// ---- the CRT scope --------------------------------------------------------------------------
void FbEditor::paintScope(CDrawContext* c, const CRect& r)
{
    const D::Style& S = D::style();
    auto T0 = std::chrono::steady_clock::now();
    auto lap = [&](const char* what) {
        static const bool on = std::getenv("GF_PROFILE") != nullptr;
        if (!on) return;
        auto t = std::chrono::steady_clock::now();
        std::fprintf(stderr, "  scope %-8s %.1f ms\n", what, std::chrono::duration<double, std::milli>(t - T0).count());
        T0 = t;
    };
    D::cached(c, r, scopeGlass, 1, [&](CDrawContext* g) {
        auto p = D::roundPath(g, r, 16);
        auto grad = VSTGUI::owned(CGradient::create(0, 1, CColor(46, 22, 52), CColor(10, 4, 12)));
        if (p && grad) g->fillRadialGradient(p, *grad, r.getCenter(), r.getWidth() * 0.62);
        g->setLineWidth(1);
        g->setFrameColor(D::withAlpha(S.alt, 0.07));
        for (int i = 1; i < 10; i++) {
            double x = r.left + r.getWidth() * i / 10;
            g->drawLine(CPoint(x, r.top + 6), CPoint(x, r.bottom - 6));
        }
        for (int i = 1; i < 6; i++) {
            double y = r.top + r.getHeight() * i / 6;
            g->drawLine(CPoint(r.left + 6, y), CPoint(r.right - 6, y));
        }
        g->setFrameColor(D::withAlpha(S.alt, 0.14));
        g->drawLine(CPoint(r.left + 6, r.getCenter().y), CPoint(r.right - 6, r.getCenter().y));
        auto vg = VSTGUI::owned(CGradient::create(0, 1, D::withAlpha(CColor(0, 0, 0), 0), D::withAlpha(CColor(0, 0, 0), 0.55)));
        if (p && vg) g->fillRadialGradient(p, *vg, r.getCenter(), r.getWidth() * 0.62);
        if (auto sl = VSTGUI::owned(g->createGraphicsPath())) { // scanlines
            for (double y = r.top + 1; y < r.bottom; y += 3) sl->addRect(CRect(r.left + 4, y, r.right - 4, y + 1));
            g->setFillColor(D::withAlpha(CColor(0, 0, 0), 0.22));
            g->drawGraphicsPath(sl, CDrawContext::kPathFilled);
        }
        CRect sheen(r.left + 14, r.top + 6, r.right - 14, r.top + r.getHeight() * 0.42); // curved-glass sheen
        if (auto sp = D::roundPath(g, sheen, 40)) {
            auto gr = VSTGUI::owned(CGradient::create(0, 1, D::withAlpha(CColor(255, 255, 255), 0.05),
                                                      D::withAlpha(CColor(255, 255, 255), 0)));
            g->fillLinearGradient(sp, *gr, sheen.getTopLeft(), sheen.getBottomLeft());
        }
        D::strokeRound(g, r, 16, D::withAlpha(CColor(0, 0, 0), 0.9), 2);
    });
    // samples: trigger on a rising zero crossing of L, so the wave stands still
    lap("glass");
    static float l[2048], rr[2048];
    plug->scopeRead(l, rr, 2048);
    lap("read");
    int trig = 0;
    for (int i = 1; i < 1100; i++) {
        if (l[i - 1] < 0 && l[i] >= 0) {
            trig = i;
            break;
        }
    }
    const int n = 900, pts = 220;
    double peak = 0.02;
    for (int i = trig; i < trig + n; i++) peak = std::max({peak, (double)std::fabs(l[i]), (double)std::fabs(rr[i])});
    scopeGain = scopeGain * 0.85 + 0.15 * std::min(1.0 / peak, 6.0);
    double amp = r.getHeight() * 0.40 * scopeGain, cy = r.getCenter().y;
    std::vector<CPoint> pl, pr;
    for (int k = 0; k < pts; k++) {
        int i = trig + k * n / pts;
        double x = r.left + 10 + (r.getWidth() - 20) * k / (pts - 1);
        pl.emplace_back(x, cy - std::tanh(l[i] * amp / (r.getHeight() * 0.45)) * r.getHeight() * 0.45);
        pr.emplace_back(x, cy - std::tanh(rr[i] * amp / (r.getHeight() * 0.45)) * r.getHeight() * 0.45);
    }
    trailL.push_back(pl);
    trailR.push_back(pr);
    while (trailL.size() > 2) trailL.erase(trailL.begin());
    while (trailR.size() > 2) trailR.erase(trailR.begin());
    // The beams: the only thing drawn live. Blending into the window's backing store is slow on
    // this Mac (~20 ns a pixel for any translucent op, measured), so the glass, scanlines and
    // sheen are baked into the cached bitmap above, and the beams are four thin strokes: the
    // previous frame faintly (phosphor), the newest bright. Bevel joins (miter spikes on the
    // sharp corners of a supersaw).
    c->saveGlobalState();
    CRect clip = CRect(r).inset(4, 4);
    c->setClipRect(clip);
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
    for (int ch = 0; ch < 2; ch++) {
        const auto& trail = ch ? trailL : trailR;
        CColor col = ch ? S.accent : S.alt;
        if (trail.size() >= 2) stroke(trail[trail.size() - 2], 2.4, D::withAlpha(col, 0.28));
        stroke(trail.back(), 1.8, D::mix(col, CColor(255, 255, 255), 0.2));
    }
    c->restoreGlobalState();
    lap("beams");
}

void FbEditor::paintLcd(CDrawContext* c, const CRect& r)
{
    const D::Style& S = D::style();
    int part = plug->selectedPart(), patch = plug->patchOf(part);
    const Meters& m = plug->meters();
    std::string name = patch >= 0 && patch < FB_PATCH_COUNT ? fb_patch_names[patch] : "?";
    double small = 2.1, big = 3.6;
    double x = r.left + 10;
    D::lcdText(c, CPoint(x, r.top + 8), "PATCH " + two(patch + 1) + "/" + two(FB_PATCH_COUNT), small, S.lcdOn);
    std::string pt = "PART " + two(part + 1);
    D::lcdText(c, CPoint(r.right - 10 - pt.size() * D::lcdCharWidth(small), r.top + 8), pt, small, S.lcdOn);
    D::lcdText(c, CPoint(x, r.top + 28), name.substr(0, 16), big, S.lcdOn, false);
    int ch = plug->partChannel(part);
    bool channels = plug->uiNorm(plug->hostId("input.mode")) >= 0.5;
    std::string l3 = (!channels ? std::string("LAYER ") + two(__builtin_popcount(plug->enabledMask()))
                      : ch >= GF_PARTS ? std::string("CH --")
                                       : "CH " + two(ch + 1)) +
                     "  VOX " + two(m.chainsUsed.load()) + "/" + two(m.chainsTotal.load());
    if (learn) {
        int n = m.lastNote.load();
        l3 = "LEARN " + (n >= 0 ? noteName(n) : std::string("-- PLAY A KEY")) + (learned.empty() ? "" : "  " + learned);
    }
    bool ranger = plug->uiNorm(plug->hostId("ranger.on")) >= 0.5;
    if (ranger) {
        char chord[24];
        plug->chordName(chord, sizeof chord);
        l3 += std::string("  ARP ") + chord;
    }
    D::lcdText(c, CPoint(x, r.bottom - 22), l3, small, S.lcdOn);
}

// ---- layout ----------------------------------------------------------------------------------
void FbEditor::build(CFrame*)
{
    const D::Style& S = D::style();
    if (const char* page = std::getenv("GF_DRAWER_PAGE")) plug->drawerPage = std::atoi(page); // test hook
    auto* bg = add(new Painter(CRect(0, 0, W, H), [this](CDrawContext* c, const CRect& r) {
        D::cached(c, r, bgCache, 7, [&](CDrawContext* cc) { paintBackground(cc, r); });
    }));
    bg->setMouseEnabled(false);

    // logo plate LEDs: MIDI in, ranger on, voices (amber), clip
    auto* leds = add(new Painter(
        CRect(26, 40, 70, 200),
        [this](CDrawContext* c, const CRect& r) {
            const D::Style& St = D::style();
            Meters& m = plug->meters();
            static uint32_t lastMidi = 0, lastClip = 0;
            static int midiHold = 0, clipHold = 0;
            uint32_t mi = m.midiIn.load(), cl = m.clips.load();
            if (mi != lastMidi) midiHold = 4, lastMidi = mi;
            if (cl != lastClip) clipHold = 15, lastClip = cl;
            bool ranger = plug->uiNorm(plug->hostId("ranger.on")) >= 0.5;
            double x = r.getCenter().x;
            D::led(c, CPoint(x, r.top + 22), 6, St.ledGreen, midiHold > 0 ? 1.0 : 0.0);
            D::led(c, CPoint(x, r.top + 62), 6, St.ledAmber, ranger ? 1.0 : 0.0);
            D::led(c, CPoint(x, r.top + 102), 6, St.accent, m.chainsUsed.load() > 0 ? 0.4 + 0.6 * outLevel[0] : 0.0);
            D::led(c, CPoint(x, r.top + 142), 6, St.accentHot, clipHold > 0 ? 1.0 : 0.0);
            if (midiHold > 0) midiHold--;
            if (clipHold > 0) clipHold--;
        }));
    leds->signature = [this]() {
        Meters& m = plug->meters();
        return D::hashOf(m.midiIn.load() / 1, D::hashOf(m.clips.load(), D::hashOf((int)(outLevel[0] * 8) +
               100 * (plug->uiNorm(plug->hostId("ranger.on")) >= 0.5) + 1000 * (m.chainsUsed.load() > 0))));
    };
    for (int i = 0; i < 4; i++) {
        static const char* names[4] = {"IN", "ARP", "VOX", "CLIP"};
        // labels ride along in the LED bay's background (drawn by the painter's neighbours)
        auto* lab = add(new Painter(CRect(26, 40 + 22 + i * 40 + 9, 70, 40 + 22 + i * 40 + 21),
                                    [=](CDrawContext* c, const CRect& r) { D::text(c, r, names[i], 8.5, S.dim); }));
        lab->setMouseEnabled(false);
    }

    // the logo's glitch (over the background's logo; it invalidates its own pieces)
    auto* glitchView = add(new Painter(kGlitch, [this](CDrawContext* c, const CRect&) { paintGlitch(c); }));
    glitchView->setMouseEnabled(false);

    // CRT
    auto* scope = add(new Painter(kScreen, [this](CDrawContext* c, const CRect& r) { paintScope(c, r); },
                                  [this]() { return (uint64_t)(frameCount / 2); })); // 15 fps
    scope->setMouseEnabled(false);

    // LCD + its buttons
    auto* lcd = add(new Painter(
        kLcdScreen, [this](CDrawContext* c, const CRect& r) { paintLcd(c, r); },
        [this]() {
            int part = plug->selectedPart();
            char chord[24];
            plug->chordName(chord, sizeof chord);
            uint64_t h = D::hashOf(part);
            h = D::hashOf(plug->patchOf(part), h);
            h = D::hashOf(plug->meters().chainsUsed.load(), h);
            h = D::hashOf(plug->uiNorm(plug->hostId("part.channel", part)), h);
            h = D::hashOf(plug->uiNorm(plug->hostId("ranger.on")), h);
            h = D::hashOf(plug->uiNorm(plug->hostId("input.mode")), h);
            h = D::hashOf(plug->enabledMask(), h);
            h = D::hashOf(learn * 1000 + plug->meters().lastNote.load(), h);
            h = D::hashBytes(learned.data(), learned.size(), h);
            return D::hashBytes(chord, std::strlen(chord), h);
        }));
    lcd->setMouseEnabled(false);
    auto patchStep = [this](int d) {
        int part = plug->selectedPart(), p = plug->patchOf(part) + d;
        p = (p + FB_PATCH_COUNT) % FB_PATCH_COUNT;
        plug->loadPatch(part, p);
    };
    // (no PART < > here: the mixer strips' PART buttons select the part)
    add(new ActionButton(CRect(888, 140, 928, 166), "<", [=]() { patchStep(-1); }))->textSize = 14;
    add(new ActionButton(CRect(932, 140, 972, 166), ">", [=]() { patchStep(1); }))->textSize = 14;
    add(new Toggle(CRect(986, 140, 1044, 166), this, plug->hostId("ranger.on"), kFixed, 0, "ARP"));
    add(new Toggle(CRect(1048, 140, 1106, 166), this, plug->rangerId("latch"), kFixed, 0, "HOLD"));
    add(new ActionButton(CRect(1120, 140, 1182, 166), "SAVE", [this]() { plug->exportDialog(getFrameView()); }))
        ->textSize = 11;
    add(new ActionButton(CRect(1188, 140, 1250, 166), "LOAD", [this]() { plug->importDialog(getFrameView()); }))
        ->textSize = 11;

    // MOD / MASTER
    row(CRect(kMod.left + 6, 0, kMod.right - 40, 0), kMod.top + 28, 19,
        {{"lfo.rate", "LFO RATE"}, {"lfo.cutoff", "LFO>FILT"}, {"part.reverb", "REVERB"}, {"master.volume", "MASTER"}},
        ValueShow::kHover, 11);
    auto* out = add(new Painter(
        CRect(kMod.right - 31, kMod.top + 16, kMod.right - 15, kMod.bottom - 16),
        [this](CDrawContext* c, const CRect& r) {
            double w = (r.getWidth() - 2) / 2;
            D::ledLadder(c, CRect(r.left, r.top, r.left + w, r.bottom), 12, outLevel[0]);
            D::ledLadder(c, CRect(r.right - w, r.top, r.right, r.bottom), 12, outLevel[1]);
        },
        [this]() { return D::hashOf((int)(outLevel[0] * 24) * 100 + (int)(outLevel[1] * 24)); }));
    out->setMouseEnabled(false);

    // UNISON / DETUNE, with the stereo switch
    row(CRect(kOsc.left + 8, 0, kOsc.right - 8, 0), kOsc.top + 46, 24,
        {{"osc.saws", "SAWS"}, {"osc.detune", "DETUNE"}, {"osc.mix", "MIX"}, {"osc.sub", "SUB"},
         {"stereo.width", "WIDTH"}, {"stereo.motion", "MOTION"}},
        ValueShow::kHover, 13);
    auto* stereo = add(new Toggle(CRect(kOsc.right - 106, kOsc.top + 12, kOsc.right - 22, kOsc.top + 32), this,
                                  E("voice.mode"), kSelected, 0, "STEREO", true));
    (void)stereo;
    // FUZZ / CRUSH
    row(CRect(kFuzz.left + 8, 0, kFuzz.right - 8, 0), kFuzz.top + 44, 24,
        {{"voice.drive", "DIRT"}, {"fuzz.drive", "FUZZ"}, {"fuzz.crush", "CRUSH"}, {"fuzz.tone", "TONE"},
         {"fuzz.mix", "WET"}, {"fuzz.glitch", "GLITCH"}},
        ValueShow::kHover, 13);

    // FILTER
    knob(CRect(kFilt.left, kFilt.top + 40, kFilt.right, 0), E("filter.cutoff"), "CUTOFF", 32);
    knob(CRect(kFilt.left + 6, kFilt.top + 140, kFilt.left + 91, 0), E("filter.reso"), "RESONANCE", 20, ValueShow::kHover, 11);
    knob(CRect(kFilt.left + 91, kFilt.top + 140, kFilt.right - 6, 0), E("filter.env"), "ENV MOD", 20, ValueShow::kHover, 11);
    knob(CRect(kFilt.left + 6, kFilt.top + 206, kFilt.left + 91, 0), E("filter.key"), "KEY TRK", 14, ValueShow::kHover, 11);
    knob(CRect(kFilt.left + 91, kFilt.top + 206, kFilt.right - 6, 0), E("filter.vel"), "VELO", 14, ValueShow::kHover, 11);
    auto* fmode = add(new Segmented(CRect(kFilt.left + 12, kFilt.bottom - 58, kFilt.right - 12, kFilt.bottom - 10), this,
                                    E("filter.mode"), kSelected, 0, {"LP24", "LP12", "BP12", "HP12"}));
    fmode->columns = 2;

    // ENVELOPE: amp or filter, four faders each
    static const char* ampKeys[4] = {"amp.attack", "amp.decay", "amp.sustain", "amp.release"};
    static const char* fltKeys[4] = {"fenv.attack", "fenv.decay", "fenv.sustain", "fenv.release"};
    for (int e = 0; e < 2; e++) {
        for (int i = 0; i < 4; i++) {
            double x = kEnv.left + 16 + i * 48;
            auto* f = add(new Fader(CRect(x, 398, x + 48, 606), this, E(e ? fltKeys[i] : ampKeys[i]), kSelected, 0,
                                    std::string(1, "ADSR"[i])));
            envViews[e].push_back(f);
        }
    }
    add(new ActionButton(CRect(kEnv.left + 16, kEnv.top + 40, kEnv.left + 104, kEnv.top + 62), "AMP",
                         [this]() { showEnv(0); }, [this]() { return plug->envPage == 0; }))->textSize = 11;
    add(new ActionButton(CRect(kEnv.left + 110, kEnv.top + 40, kEnv.right - 14, kEnv.top + 62), "FILTER",
                         [this]() { showEnv(1); }, [this]() { return plug->envPage == 1; }))->textSize = 11;
    showEnv(plug->envPage);

    buildMixer();
    buildDrawer();
}

void FbEditor::buildMixer()
{
    const D::Style& S = D::style();
    // what the keyboard plays: the selected part (default) or each part on its MIDI channel
    auto* kbd = add(new Toggle(CRect(kMix.right - 126, kMix.top + 12, kMix.right - 24, kMix.top + 34), this,
                               plug->hostId("input.mode"), kFixed, 0, "KEYS: LAYER"));
    kbd->onText = "KEYS: CH";
    // UNSOLO: lit while any part is soloed, wherever it is; a click clears them and remembers
    // them, the next click (RESOLO, a lamp in the corner) brings them back
    auto* unsolo = add(new ActionButton(CRect(kMix.left + 24, kMix.top + 12, kMix.left + 126, kMix.top + 34), "UNSOLO",
                                        [this]() { plug->toggleUnsolo(); }, [this]() { return plug->soloMask() != 0; }));
    unsolo->textSize = 11;
    unsolo->litColor = kSoloColor;
    unsolo->label = [this]() { return plug->soloMask() == 0 && plug->soloMemory() ? "RESOLO" : "UNSOLO"; };
    unsolo->flag = [this]() { return plug->soloMask() == 0 && plug->soloMemory() != 0; };
    unsolo->flagColor = kSoloColor;
    // UNMUTE: the same for mutes (REMUTE brings them back)
    auto* unmute = add(new ActionButton(CRect(kMix.left + 134, kMix.top + 12, kMix.left + 236, kMix.top + 34), "UNMUTE",
                                        [this]() { plug->toggleUnmute(); },
                                        [this]() { return plug->mixMask("part.mute") != 0; }));
    unmute->textSize = 11;
    unmute->litColor = S.accent;
    unmute->label = [this]() { return plug->mixMask("part.mute") == 0 && plug->muteMemory() ? "REMUTE" : "UNMUTE"; };
    unmute->flag = [this]() { return plug->mixMask("part.mute") == 0 && plug->muteMemory() != 0; };
    unmute->flagColor = S.accent;
    // bank buttons: parts 1-4, 5-8, 9-12, 13-16; each lights when it holds the selected part,
    // and shows a solo lamp when it holds a soloed part
    for (int b = 0; b < 4; b++) {
        CRect br(kMix.left + 20 + b * 86, kMix.top + 42, kMix.left + 100 + b * 86, kMix.top + 64);
        char t[16];
        std::snprintf(t, sizeof t, "%d-%d", b * 4 + 1, b * 4 + 4);
        auto* bank = add(new ActionButton(br, t, [this, b]() { plug->setPartOffset(b * 4); },
                                          [this, b]() { return plug->partOffset() == b * 4; }));
        bank->textSize = 11;
        bank->flag = [this, b]() { return ((plug->soloMask() >> (b * 4)) & 0xFu) != 0; };
        bank->flagColor = kSoloColor;
    }
    // 16 activity LEDs: one per part, the selected one ringed. Soloed parts light yellow; parts
    // silenced by mute or someone else's solo are hollow (bright while they hold voices);
    // disabled parts are a faint dot.
    auto* act = add(new Painter(
        CRect(kMix.left + 20, kMix.top + 70, kMix.right - 20, kMix.top + 86),
        [this](CDrawContext* c, const CRect& r) {
            const D::Style& St = D::style();
            int sel = plug->selectedPart();
            uint16_t solo = plug->soloMask(), heard = plug->audibleMask();
            for (int p = 0; p < kParts; p++) {
                double x = r.left + 10 + p * (r.getWidth() - 20) / 15.0;
                CPoint ctr(x, r.getCenter().y);
                if (p == sel) D::strokeRound(c, CRect(x - 7, ctr.y - 7, x + 7, ctr.y + 7), 7, St.accentHot, 1.2);
                if (!((plug->enabledMask() >> p) & 1u)) {
                    D::fillCircle(c, ctr, 1.5, D::withAlpha(St.dim, 0.45));
                } else if ((heard >> p) & 1u) {
                    D::led(c, ctr, 3.5, (solo >> p) & 1u ? kSoloColor : St.accent, std::min(1.0, level[(size_t)p] * 2.5));
                } else {
                    bool busy = plug->meters().partVoices[(size_t)p].load() > 0;
                    D::strokeRound(c, CRect(x - 3.5, ctr.y - 3.5, x + 3.5, ctr.y + 3.5), 3.5,
                                   busy ? St.text : D::withAlpha(St.dim, 0.6), 1.0);
                }
            }
        },
        [this]() {
            uint64_t h = D::hashOf(plug->selectedPart());
            h = D::hashOf((int)plug->soloMask() << 16 | plug->audibleMask(), h);
            h = D::hashOf(plug->enabledMask(), h);
            for (int p = 0; p < kParts; p++) {
                h = D::hashOf((int)(level[(size_t)p] * 20), h);
                h = D::hashOf(plug->meters().partVoices[(size_t)p].load() > 0, h);
            }
            return h;
        }));
    act->onDown = [this, act](CPoint at, int, bool) {
        CRect r = act->getViewSize();
        int p = (int)std::lround((at.x - r.left - 10) / ((r.getWidth() - 20) / 15.0));
        if (p >= 0 && p < kParts) {
            plug->selectPart(p);
            plug->setPartOffset(p / 4 * 4);
        }
        return true;
    };
    for (int k = 0; k < 4; k++) {
        double x0 = kMix.left + 18 + k * 87, x1 = x0 + 84;
        const double T = kMix.top;
        // the strip's header: PART n, a button that selects the part (lit when selected)
        stripButtons[(size_t)k] = add(new ActionButton(
            CRect(x0 + 2, T + 96, x1 - 2, T + 120), "PART",
            [this, k]() { plug->selectPart(plug->partOffset() + k); },
            [this, k]() { return plug->selectedPart() == plug->partOffset() + k; }));
        stripButtons[(size_t)k]->textSize = 11;
        auto* name = add(new Painter(
            CRect(x0, T + 122, x1, T + 136),
            [this, k](CDrawContext* c, const CRect& r) {
                int part = plug->partOffset() + k, p = plug->patchOf(part);
                std::string n = p >= 0 && p < FB_PATCH_COUNT ? fb_patch_names[p] : "";
                if (n.size() > 13) n = n.substr(0, 13);
                bool off = !((plug->enabledMask() >> part) & 1u);
                D::text(c, r, off ? "- OFF -" : n, 8.5, off ? D::withAlpha(D::style().dim, 0.6) : D::style().dim);
            },
            [this, k]() {
                int part = plug->partOffset() + k;
                return D::hashOf(plug->patchOf(part) * 64 + plug->partOffset() * 2 + ((plug->enabledMask() >> part) & 1u));
            }));
        name->setMouseEnabled(false);
        // A, R (amp attack / release: slim faders) and the level (its meter alongside)
        for (int f = 0; f < 2; f++) {
            auto* ar = add(new Fader(CRect(x0 + f * 22, T + 138, x0 + 22 + f * 22, T + 312), this,
                                     E(f ? "amp.release" : "amp.attack"), kStrip, k, f ? "R" : "A"));
            ar->ladder = false;
            ar->slim = true;
        }
        auto* fader = add(new Fader(CRect(x0 + 44, T + 138, x1, T + 312), this, E("part.level"), kStrip, k, "LVL"));
        fader->meter = [this, k]() { return std::min(1.0, std::sqrt(level[(size_t)(plug->partOffset() + k)]) * 1.15); };
        auto* labels = add(new Painter(CRect(x0, T + 312, x1, T + 324), [](CDrawContext* c, const CRect& r) {
            static const char* t[3] = {"A", "R", "LVL"};
            static const double xs[3] = {11, 33, 64};
            for (int i = 0; i < 3; i++)
                D::text(c, CRect(r.left + xs[i] - 14, r.top, r.left + xs[i] + 14, r.bottom), t[i], 9.5, D::style().text);
        }));
        labels->setMouseEnabled(false);
        // under the faders, top to bottom: PAN / CUTOFF, NUDGE, [M][S][ARP], [ON]
        // quick access: the part's pan and cutoff
        add(new Knob(CRect(x0, T + 324, x0 + 42, T + 378), this, E("part.pan"), kStrip, k, "PAN", 11, ValueShow::kHover, 9.5));
        add(new Knob(CRect(x0 + 42, T + 324, x1, T + 378), this, E("filter.cutoff"), kStrip, k, "CUTOFF", 11, ValueShow::kHover,
                     9.5));
        // NUDGE: the part's notes up to 50 ms late (far left = on the beat): flams across parts
        add(new HSlider(CRect(x0 + 2, T + 380, x1 - 2, T + 398), this, E("part.nudge"), kStrip, k, "NUDGE", 32))->textSize = 8.5;
        // [M][S][ARP]: whole-button lamps. Cmd-click S: solo only this part; Alt-click: solo safe.
        auto* mute = add(new Toggle(CRect(x0 + 2, T + 404, x0 + 27, T + 426), this, E("part.mute"), kStrip, k, "M"));
        mute->lamp = true;
        mute->litColor = S.accent;
        mute->textSize = 10.5;
        auto* solo = add(new Toggle(CRect(x0 + 29, T + 404, x0 + 54, T + 426), this, E("part.solo"), kStrip, k, "S"));
        solo->lamp = true;
        solo->litColor = kSoloColor;
        solo->textSize = 10.5;
        solo->onCmdClick = [this, k]() { plug->soloExclusive(plug->partOffset() + k); };
        // Alt-click S: solo safe (keeps playing through other parts' solos; a green corner lamp)
        solo->onAltClick = [this, k]() {
            int part = plug->partOffset() + k;
            plug->setMix("part.safe", part, !((plug->mixMask("part.safe") >> part) & 1u));
        };
        solo->mark = [this, k]() { return ((plug->mixMask("part.safe") >> (plug->partOffset() + k)) & 1u) != 0; };
        solo->markColor = S.ledGreen;
        auto* arp = add(new ActionButton(
            CRect(x0 + 56, T + 404, x1 - 2, T + 426), "ARP",
            [this, k]() {
                int part = plug->partOffset() + k, ch = plug->partChannel(part);
                if (ch < GF_PARTS) plug->toggleDest(part, 1, ch);
            },
            [this, k]() {
                int part = plug->partOffset() + k;
                return plug->hasDest(part, 1, plug->partChannel(part));
            }));
        arp->textSize = 10;
        arp->litColor = D::style().ledAmber;
        // [     ON     ]: the part enabled (plays all the time) or off (no voices, no processing)
        auto* on = add(new Toggle(CRect(x0 + 2, T + 432, x1 - 2, T + 454), this, E("part.on"), kStrip, k, "ON"));
        on->lamp = true;
        on->litColor = S.ledGreen;
        on->textSize = 11;
    }
    (void)S;
}

void FbEditor::buildDrawer()
{
    // tabs
    for (int i = 0; i < kNumPages; i++) {
        CRect tr(kDrawer.left + 14 + i * 85, kDrawer.top + 8, kDrawer.left + 95 + i * 85, kDrawer.top + 30);
        add(new ActionButton(tr, kPageNames[i], [this, i]() { showPage(i); }, [this, i]() { return plug->drawerPage == i; }))
            ->textSize = 11;
    }
    CRect area(kDrawer.left + 16, 0, kDrawer.right - 16, 0);
    double top = kDrawer.top + 40, r = 16, ls = 11;
    row(area, top, r,
        {{"osc.octave", "OCTAVE"}, {"osc.tune", "TRANSPOSE"}, {"osc.fine", "FINE"}, {"osc.noise", "NOISE"},
         {"osc.phase", "PHASE"}, {"voice.fold", "FOLD"}, {"amp.vel", "VELOCITY"}, {"drift", "DRIFT"},
         {"vintage", "VINTAGE"}},
        ValueShow::kAlways, ls, &pages[kPageVoice]);
    row(area, top, r,
        {{"voice.mode", "VOICE MODE"}, {"stereo.width", "WIDTH"}, {"stereo.motion", "MOTION"},
         {"stereo.rate", "MOTION RATE"}, {"drift", "DRIFT"}, {"part.pan", "PAN"}},
        ValueShow::kAlways, ls, &pages[kPageStereo]);
    row(area, top, r,
        {{"lfo.shape", "SHAPE"}, {"lfo.rate", "RATE"}, {"lfo.sync", "SYNC"}, {"lfo.division", "DIVISION"},
         {"lfo.delay", "FADE IN"}, {"lfo.pitch", "> PITCH"}, {"lfo.cutoff", "> FILTER"}, {"lfo.amp", "> AMP"},
         {"lfo.detune", "> DETUNE"}},
        ValueShow::kAlways, ls, &pages[kPageLfo]);
    row(area, top, r,
        {{"play.mode", "PLAY MODE"}, {"play.glide", "GLIDE"}, {"mod.bend", "BEND"}, {"mod.wheel", "WHEEL VIB"},
         {"mod.pressure", "PRESSURE"}, {"host:part.channel", "MIDI CH"}, {"part.level", "LEVEL"},
         {"voices", "VOICES"}},
        ValueShow::kAlways, ls, &pages[kPagePlay]);
    row(area, top, r,
        {{"part.chorus", "CHORUS SEND"}, {"part.reverb", "REVERB SEND"}, {"chorus.rate", "CH RATE"},
         {"chorus.depth", "CH DEPTH"}, {"chorus.level", "CH LEVEL"}, {"reverb.size", "RV SIZE"},
         {"reverb.damp", "RV DAMP"}, {"reverb.level", "RV LEVEL"}},
        ValueShow::kAlways, ls, &pages[kPageFx]);
    // audio-reactive modulation: the part's slots, the master's
    modPage(CRect(kDrawer.left + 16, kDrawer.top + 38, kDrawer.right - 16, kDrawer.bottom - 8), pages[kPageMod], 0, "PART", r,
            ValueShow::kAlways, ls);
    // midi-ranger, directly: the selected part's arp / voicing, the chord engine, its own panel
    arpPage(kDrawer, pages[kPageArp]);
    chordsPage(kDrawer, pages[kPageChords]);
    rangerPage(kDrawer, pages[kPageRanger]);
    buildKeys(pages[kPageKeys]);
    showPage(plug->drawerPage);
}

// ---- the key map (S3b): lock patches to keys of the selected part ---------------------------
fb_keymap_t FbEditor::keymap()
{
    fb_keymap_t km;
    const auto& blob = plug->extraBlob();
    if (blob.empty() || !fb_keymap_read(&km, blob.data(), blob.size())) fb_keymap_init(&km);
    return km;
}

void FbEditor::storeKeymap(const fb_keymap_t& km)
{
    std::vector<uint8_t> blob(FB_KEYMAP_MAX_BYTES);
    blob.resize(fb_keymap_write(&km, blob.data(), blob.size()));
    plug->setExtra(blob);
}

void FbEditor::lockKeys(int lo, int hi)
{
    fb_keymap_t km = keymap();
    int part = plug->selectedPart();
    // free locks nobody uses any more
    bool used[FB_LOCKS] = {};
    for (int p = 0; p < GF_PARTS; p++)
        for (int z = 0; z < km.zones[p]; z++)
            if (km.zone[p][z].lock) used[km.zone[p][z].lock - 1] = true;
    for (int i = 0; i < FB_LOCKS; i++)
        if (!used[i]) km.lock[i].kind = FB_LOCK_NONE;
    uint8_t lock = fb_keymap_new_lock(&km, FB_LOCK_PATCH, (uint8_t)keyPatch);
    if (!lock) return;
    // newest first: it wins where zones overlap
    fb_zone_t z = {(uint8_t)lo, (uint8_t)hi, 1, 127, 0, lock, FB_ZONE_ON, 0};
    if (km.zones[part] >= FB_ZONES) return;
    std::memmove(&km.zone[part][1], &km.zone[part][0], sizeof(fb_zone_t) * km.zones[part]);
    km.zone[part][0] = z;
    km.zones[part]++;
    storeKeymap(km);
}

void FbEditor::buildKeys(std::vector<CView*>& page)
{
    CRect lcdR(kDrawer.left + 22, kDrawer.top + 44, kDrawer.left + 420, kDrawer.bottom - 16);
    auto* bezel = add(new Painter(lcdR, [](CDrawContext* c, const CRect& r) { D::lcdScreen(c, r); }));
    bezel->setMouseEnabled(false);
    page.push_back(bezel);
    auto* lcd = add(new Painter(
        lcdR,
        [this](CDrawContext* c, const CRect& r) {
            const D::Style& S = D::style();
            fb_keymap_t km = keymap();
            int part = plug->selectedPart();
            int n = km.zones[part];
            D::lcdText(c, CPoint(r.left + 8, r.top + 7), "KEY LOCKS  PART " + two(part + 1) + "  ZONES " + two(n), 1.9, S.lcdOn);
            for (int i = 0; i < std::min(n, 4); i++) {
                const fb_zone_t& z = km.zone[part][i];
                std::string keys = z.lo == z.hi ? noteName(z.lo) : noteName(z.lo) + "-" + noteName(z.hi);
                std::string what = "PART SOUND";
                if (z.lock && km.lock[z.lock - 1].kind == FB_LOCK_PATCH) what = fb_patch_names[km.lock[z.lock - 1].patch];
                else if (z.lock) what = "EDITS x" + std::to_string(km.lock[z.lock - 1].count);
                D::lcdText(c, CPoint(r.left + 8, r.top + 26 + i * 15), keys + " > " + what, 1.6, S.lcdOn, false);
            }
            if (n > 4) D::lcdText(c, CPoint(r.right - 60, r.bottom - 14), "+" + std::to_string(n - 4), 1.6, S.lcdOn, false);
        },
        [this]() {
            const auto& b = plug->extraBlob();
            return D::hashBytes(b.data(), b.size(), D::hashOf(plug->selectedPart()));
        }));
    lcd->setMouseEnabled(false);
    page.push_back(lcd);
    double x = kDrawer.left + 436;
    uiKnob(CRect(x, kDrawer.top + 40, x + 70, kDrawer.bottom), "KEY", [this]() { return keyNote; },
           [this](int v) { keyNote = v; }, 128, [](int v) { return noteName(v); }, &page);
    uiKnob(CRect(x + 76, kDrawer.top + 40, x + 196, kDrawer.bottom), "PATCH", [this]() { return keyPatch; },
           [this](int v) { keyPatch = v; }, FB_PATCH_COUNT, [](int v) { return std::string(fb_patch_names[v]); }, &page);
    double bx = x + 200;
    page.push_back(add(new ActionButton(CRect(bx, kDrawer.top + 44, bx + 108, kDrawer.top + 68), "LAST KEY", [this]() {
        int n = plug->meters().lastNote.load();
        if (n >= 0) keyNote = n;
    })));
    // Learn: armed, the last key played takes any voice knob you turn (its own lock); the part
    // keeps its sound.
    auto* learnBtn = add(new ActionButton(CRect(bx + 116, kDrawer.top + 44, bx + 222, kDrawer.top + 68), "LEARN",
                                          [this]() {
                                              learn = !learn;
                                              learned.clear();
                                          },
                                          [this]() { return learn; }));
    learnBtn->litColor = D::style().ledAmber;
    page.push_back(learnBtn);
    page.push_back(add(new ActionButton(CRect(bx, kDrawer.top + 74, bx + 108, kDrawer.top + 98), "LOCK KEY",
                                        [this]() { lockKeys(keyNote, keyNote); })));
    page.push_back(add(new ActionButton(CRect(bx, kDrawer.top + 104, bx + 108, kDrawer.top + 128), "CLEAR PART", [this]() {
        fb_keymap_t km = keymap();
        fb_keymap_clear_part(&km, (uint8_t)plug->selectedPart());
        storeKeymap(km);
    })));
    page.push_back(add(new ActionButton(CRect(bx + 116, kDrawer.top + 74, bx + 222, kDrawer.top + 98), "LOCK BELOW",
                                        [this]() { lockKeys(0, keyNote); })));
    page.push_back(add(new ActionButton(CRect(bx + 116, kDrawer.top + 104, bx + 222, kDrawer.top + 128), "LOCK ABOVE",
                                        [this]() { lockKeys(keyNote, 127); })));
}

// Learn: while armed, a voice-level knob edits the last key's lock instead of the part.
bool FbEditor::interceptEdit(CControl* c, int phase)
{
    if (!learn) return false;
    uint8_t inst = 0;
    ParamID tag = (ParamID)c->getTag();
    const gf_param_t* p = plug->gfParam(tag, &inst);
    int note = plug->meters().lastNote.load();
    if (!p || tag >= kHost0 || !(p->flags & GF_PF_VOICE) || p->scope != GF_SCOPE_PART || note < 0) return false;
    if (phase == 1) {
        fb_keymap_t km = keymap();
        float plain = gf_param_to_plain(p, c->getValue());
        if (fb_keymap_learn(&km, inst, (uint8_t)note, p->key, plain)) {
            storeKeymap(km);
            char v[32];
            gf_param_format(p, plain, v, sizeof v);
            learned = std::string(p->short_name) + " " + v;
            for (char& ch : learned) ch = (char)std::toupper((unsigned char)ch);
        }
    }
    return true; // the part's own value stays (the timer puts the knob back after the drag)
}

void FbEditor::showPage(int p)
{
    plug->drawerPage = std::clamp(p, 0, kNumPages - 1);
    for (int i = 0; i < kNumPages; i++)
        for (CView* v : pages[(size_t)i]) v->setVisible(i == plug->drawerPage);
    if (getFrameView()) getFrameView()->invalid();
}

void FbEditor::showEnv(int which)
{
    plug->envPage = which;
    for (int e = 0; e < 2; e++)
        for (CView* v : envViews[(size_t)e]) v->setVisible(e == which);
    if (getFrameView()) getFrameView()->invalid();
}

void FbEditor::tick()
{
    Meters& m = plug->meters();
    for (int p = 0; p < kParts; p++) {
        double pk = m.partPeak[(size_t)p].exchange(0.f);
        level[(size_t)p] = std::max(pk, level[(size_t)p] * 0.82);
    }
    for (int c = 0; c < 2; c++) {
        double pk = m.outPeak[(size_t)c].exchange(0.f);
        outLevel[(size_t)c] = std::max(std::min(1.0, std::sqrt(pk)), outLevel[(size_t)c] * 0.85);
    }
    for (int k = 0; k < 4; k++) {
        std::string t = "PART " + std::to_string(plug->partOffset() + k + 1);
        if (stripButtons[(size_t)k] && stripButtons[(size_t)k]->text != t) {
            stripButtons[(size_t)k]->text = t;
            dirty(stripButtons[(size_t)k]);
        }
    }
    react.update(*plug);
    if (frameCount % 2 == 0) glitchTick();
    // buttons whose light depends on state
    ++frameCount;
    if (getFrameView()) {
        std::vector<ActionButton*> buttons;
        getFrameView()->getChildViewsOfType<ActionButton>(buttons, true);
        for (ActionButton* b : buttons)
            if (b->poll()) dirty(b);
    }
    // the fader meters move (repaint only when a meter crosses a segment)
    for (ParamControl* c : controls) {
        auto* f = dynamic_cast<Fader*>(c);
        if (!f || !f->meter) continue;
        int seg = (int)(f->meter() * 24);
        if (seg != f->shownMeter) {
            f->shownMeter = seg;
            dirty(f);
        }
    }
}

// ---- the logo's static ---------------------------------------------------------------------------
void FbEditor::glitchTick()
{
    CFrame* f = getFrameView();
    if (!f) return;
    lastSlices.swap(slices);
    slices.clear();
    if (!react.quiet()) {
        double lo = react.band[AudioReact::kLow], mid = react.band[AudioReact::kMid], hi = react.band[AudioReact::kHigh];
        double loud = react.level, punch = react.punch, gw = kGlitch.getWidth(), gh = kGlitch.getHeight();
        // a slice h high, at least minW of the width, slipping 1..1 + reach whole points
        auto slip = [&](double h, double minW, double reach) {
            double w = gw * (minW + (1 - minW) * rnd()), x = kGlitch.left + (gw - w) * rnd(), y = kGlitch.top + (gh - h) * rnd();
            double dx = std::round(1 + rnd() * reach) * (rnd() < 0.5 ? -1 : 1);
            slices.push_back({CRect(std::round(x), std::round(y), std::round(x + w), std::round(y + h)), dx});
        };
        int n = (int)(lo * loud * 1.5 + punch * 2.5 + rnd() * 0.6); // the low end: thick
        for (int i = 0; i < n; i++) slip(std::round(6 + rnd() * 14), 0.5, 5 * loud * std::max(lo, punch));
        n = (int)(mid * loud * 2 + rnd() * 0.5); // the mids
        for (int i = 0; i < n; i++) slip(std::round(3 + rnd() * 5), 0.35, 3.5 * loud * mid);
        n = (int)(hi * loud * 3 + rnd() * 0.5); // the treble: hairlines
        for (int i = 0; i < n; i++) slip(1 + std::round(rnd() * 1.5), 0.25, 2.5 * loud * hi);
        if (punch > 0.6 && rnd() < punch * 0.35) slip(std::round(30 + rnd() * 40), 1.0, 2 + 3 * loud); // a kick: a big one
    }
    for (const auto* list : {&lastSlices, &slices}) // the last frame goes, the new one comes
        for (const Slice& sl : *list) getBodyView()->invalidRect(sl.r);
}

// The slices: the background (logo and plate) itself, shifted. It's the cached bitmap, so a blit.
void FbEditor::paintGlitch(CDrawContext* c)
{
    if (!bgCache.bitmap) return;
    for (const Slice& sl : slices) c->drawBitmap(bgCache.bitmap, sl.r, CPoint(sl.r.left - sl.dx, sl.r.top));
}

// ---- the synth ---------------------------------------------------------------------------------
static size_t extraWrite(void* st, uint8_t* buf, size_t cap) { return fb_keymap_write(fb_keymap(st), buf, cap); }
static bool extraRead(void* st, const uint8_t* buf, size_t len) { return fb_keymap_read(fb_keymap(st), buf, len); }
static IPlugView* createEditor(SynthPlugin* p) { return new FbEditor(p); }

// A new instance opens on a sound with character: Part 1 plays CYBER_FUZZ_01.
static void initialValues(SynthPlugin* p)
{
    struct Ctx {
        SynthPlugin* p;
    } c {p};
    fb_patch_values(1,
                    [](void* ctx, const struct gf_param* prm, float plain) {
                        auto* pc = static_cast<Ctx*>(ctx);
                        pc->p->setInitial(kEngine0 + gf_param_edit_id(prm, 0), gf_param_to_norm(prm, plain));
                    },
                    &c);
}

static const SynthInfo kInfo = {
    &fb_engine, "Fuzz Buck", "fuzz-buck.syx", FB_PATCH_COUNT, fb_patch_names, fb_patch_values,
    extraWrite, extraRead, createEditor, initialValues,
    0, nullptr, nullptr, nullptr, nullptr, nullptr, // no sequencer data
    GF_MOD_EX_COUNT, 0, // status_ex: the modulation's meters
};

static FUnknown* createInstance(void*) { return (IAudioProcessor*)new SynthPlugin(&kInfo); }

} // namespace fb

//------------------------------------------------------------------------------
BEGIN_FACTORY_DEF("GoFPSynth", "https://github.com/nathanielBellamy", "mailto:")

DEF_CLASS2(INLINE_UID_FROM_FUID(fb::kUID),
           PClassInfo::kManyInstances,
           kVstAudioEffectClass,
           "Fuzz Buck",
           0, // single-component effects can't be distributed
           Steinberg::Vst::PlugType::kInstrumentSynth,
           FB_VERSION_STR,
           kVstVersionString,
           fb::createInstance)

END_FACTORY
