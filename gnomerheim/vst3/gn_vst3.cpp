//------------------------------------------------------------------------------
// gn_vst3.cpp - Gnomerheim as a VST3 instrument (plan S7): its SynthInfo, factory and editor.
//
// Everything generic (parameters, MIDI, state, presets, midi-ranger, its drawer pages) is the
// family shell (common/vst3). This file is the look, after gnomerheim/images/
// gnomerheim_vst3_gui_reference.JPG: warm dark wood-brown, cream type, brass frames, amber glow,
// and the logo's Christmas-light colours on the mixer's ball faders.
//
//   ┌ LOGO (the gnome) ┐┌ CRT SCOPE ┐┌ LCD: preset / part │ VU ┐
//   │                  ││           │├ MOD / MASTER ───────────┤
//   ├ PARTS: 4 strips ─┤├ VCO 1 / VCO 2 ─────┬ MIX / X-MOD ────┤
//   │ (bank 1..4)      │├ SEM FILTER ─┬ GLIDE ┬ ENVELOPE ──────┤
//   ├ drawer: OSC LFO PLAY STEREO ARP CHORDS RANGER ────────────┤
// Per-part controls follow the selected part (a strip's PART button heads it).
// The gnome's lights flicker with the sound: the amber bulbs with the low end, the yellow and
// green ones and two hat dots with the mids, the pink one and the other hat dots with the treble.
//------------------------------------------------------------------------------
#include "gf_editor.h" // first: the SDK's single-component header
#include "gf_react.h"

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
#include "gn_engine.h"
}

#define GN_VERSION_STR "0.2.0"

namespace gn {

using namespace gf;
using namespace VSTGUI;
namespace D = gf::draw;

static const FUID kUID(0x2B7C9E41, 0x5D6A4F83, 0x9C1E7A20, 0x4F8B3D16);

// ---- the hardware: knobs, keys, faders (gf_draw's Style hooks) ------------------------------
static const CColor kCream(240, 228, 205), kBrass(176, 140, 82), kLedRed(255, 58, 44);
// The logo's lights: a colour per part (part % 4) on the mixer's ball faders.
static const CColor kLights[4] = {CColor(255, 176, 52), CColor(118, 232, 84), CColor(255, 64, 150), CColor(96, 176, 255)};

static void fillGradientCircle(CDrawContext* c, CPoint ctr, double r, CColor top, CColor bottom)
{
    auto p = VSTGUI::owned(c->createGraphicsPath());
    auto g = VSTGUI::owned(CGradient::create(0, 1, top, bottom));
    if (!p || !g) return;
    p->addEllipse(CRect(ctr.x - r, ctr.y - r, ctr.x + r, ctr.y + r));
    c->fillLinearGradient(p, *g, CPoint(ctr.x, ctr.y - r), CPoint(ctr.x, ctr.y + r));
}

// A ribbed black knob with a cream pointer, in a ring of amber dots lit up to its value.
static void knobArt(CDrawContext* c, CPoint ctr, double r, double value, bool bipolar, int steps, bool hot)
{
    const D::Style& S = D::style();
    value = std::clamp(value, 0.0, 1.0);
    double a0 = 135, av = a0 + 270 * value;
    if (hot) D::radialGlow(c, ctr, r * 1.6, D::withAlpha(S.accent, 0.18));
    int ticks = steps > 0 && steps <= 16 ? steps + 1 : 21;
    for (int i = 0; i < ticks; i++) {
        double t = i / (double)(ticks - 1), a = (a0 + 270.0 * t) * M_PI / 180;
        CPoint p(ctr.x + std::cos(a) * r * 1.24, ctr.y + std::sin(a) * r * 1.24);
        bool on = bipolar ? ((t - 0.5) * (value - 0.5) > 0 && std::fabs(t - 0.5) <= std::fabs(value - 0.5) + 1e-6) ||
                                std::fabs(t - 0.5) < 1e-6
                          : t <= value + 1e-6;
        double dr = std::max(1.2, r * (steps > 0 ? 0.075 : 0.058));
        if (on) D::fillCircle(c, p, dr * 2.2, D::withAlpha(S.accent, 0.16));
        D::fillCircle(c, p, dr, on ? S.accentHot : D::withAlpha(S.accentDim, 0.95));
    }
    D::fillCircle(c, CPoint(ctr.x, ctr.y + r * 0.14), r * 0.98, D::withAlpha(CColor(0, 0, 0), 0.6)); // shadow
    fillGradientCircle(c, ctr, r * 0.95, CColor(58, 50, 46), CColor(10, 8, 8));                       // skirt
    c->setLineWidth(std::max(1.0, r * 0.05));
    c->setFrameColor(D::withAlpha(CColor(0, 0, 0), 0.55));
    for (int i = 0; i < 40; i++) { // knurling
        double a = i * M_PI / 20;
        c->drawLine(CPoint(ctr.x + std::cos(a) * r * 0.80, ctr.y + std::sin(a) * r * 0.80),
                    CPoint(ctr.x + std::cos(a) * r * 0.94, ctr.y + std::sin(a) * r * 0.94));
    }
    fillGradientCircle(c, ctr, r * 0.74, CColor(74, 64, 58), CColor(22, 18, 17)); // cap
    D::strokeRound(c, CRect(ctr.x - r * 0.74, ctr.y - r * 0.74, ctr.x + r * 0.74, ctr.y + r * 0.74), r * 0.74,
                   D::withAlpha(CColor(255, 240, 220), 0.13), 1);
    double a = av * M_PI / 180;
    CPoint p0(ctr.x + std::cos(a) * r * 0.18, ctr.y + std::sin(a) * r * 0.18);
    CPoint p1(ctr.x + std::cos(a) * r * 0.70, ctr.y + std::sin(a) * r * 0.70);
    c->setLineStyle(kLineSolid);
    c->setLineWidth(std::max(1.8, r * 0.11));
    c->setFrameColor(hot ? S.accentHot : kCream);
    c->drawLine(p0, p1);
}

// A square black key; lit, it glows in its colour.
static void buttonArt(CDrawContext* c, const CRect& r, bool down, bool lit, CColor litColor)
{
    CRect sh = r;
    sh.offset(0, down ? 1 : 2.5);
    D::fillRound(c, CRect(sh).inset(-1, -1), 4, D::withAlpha(CColor(0, 0, 0), 0.7));
    CRect body = r;
    if (down) body.offset(0, 1.5);
    if (lit) {
        D::fillRound(c, CRect(body).inset(-3, -3), 6, D::withAlpha(litColor, 0.2));
        D::gradientRound(c, body, 3, D::mix(litColor, CColor(255, 255, 255), 0.2), D::mix(litColor, CColor(0, 0, 0), 0.35));
    } else {
        D::gradientRound(c, body, 3, CColor(54, 46, 44), CColor(18, 14, 14));
    }
    D::strokeRound(c, CRect(body).inset(0.5, 0.5), 3, D::withAlpha(CColor(0, 0, 0), 0.9));
    c->setLineWidth(1);
    c->setFrameColor(D::withAlpha(CColor(255, 236, 210), lit ? 0.35 : 0.1));
    c->drawLine(CPoint(body.left + 3, body.top + 1.5), CPoint(body.right - 3, body.top + 1.5));
}

static void faderTrackArt(CDrawContext* c, const CRect& slot)
{
    c->setLineWidth(1);
    c->setFrameColor(D::withAlpha(kBrass, 0.45));
    for (int i = 0; i <= 10; i++) { // scale ticks either side
        double y = slot.top + slot.getHeight() * i / 10, w = i % 5 == 0 ? 7 : 4;
        c->drawLine(CPoint(slot.left - 5 - w, y), CPoint(slot.left - 5, y));
        c->drawLine(CPoint(slot.right + 5, y), CPoint(slot.right + 5 + w, y));
    }
    D::gradientRound(c, CRect(slot).inset(1, 0), 2, CColor(4, 3, 3), CColor(26, 20, 20));
    D::strokeRound(c, CRect(slot).inset(0.5, 0), 2, D::withAlpha(kBrass, 0.3));
}

// Chrome slider caps (the envelope).
static void faderCapArt(CDrawContext* c, const CRect& cap, bool hot)
{
    CRect r(cap.left + 2, cap.top + 3, cap.right - 2, cap.bottom - 3);
    CRect sh = r;
    sh.offset(0, 3);
    D::fillRound(c, sh, 3, D::withAlpha(CColor(0, 0, 0), 0.65));
    D::gradientRound(c, r, 3, CColor(226, 220, 210), CColor(96, 90, 86));
    D::strokeRound(c, CRect(r).inset(0.5, 0.5), 3, D::withAlpha(CColor(0, 0, 0), 0.85));
    c->setLineWidth(1.5);
    c->setFrameColor(hot ? D::style().accent : CColor(30, 24, 22));
    double y = r.getCenter().y;
    c->drawLine(CPoint(r.left + 2, y), CPoint(r.right - 2, y));
}

static const D::Style kStyle = [] {
    D::Style s = {
        CColor(22, 15, 18),    CColor(44, 31, 34),                       // chassis
        CColor(36, 26, 30),    kBrass,               CColor(10, 7, 8),   // plate (brass edge)
        CColor(14, 10, 11),                                              // well
        CColor(232, 218, 192), CColor(240, 226, 198), CColor(150, 128, 108), // text, title, dim
        CColor(255, 172, 58),  CColor(255, 216, 146), CColor(88, 54, 22), // accent: amber
        CColor(255, 120, 70),                                            // alt
        CColor(118, 232, 84),  CColor(255, 176, 52),                     // LEDs
        CColor(34, 18, 6),     CColor(255, 178, 66), CColor(78, 44, 12, 110), // LCD
        kBrass,                CColor(30, 20, 14),                       // hazard (unused)
        CColor(58, 50, 46),    CColor(12, 10, 10),                       // knob caps
        CColor(0, 0, 0, 0),                                              // no cracks
        "DIN Alternate",       "DIN Alternate",
    };
    s.knobArt = knobArt;
    s.buttonArt = buttonArt;
    s.faderTrackArt = faderTrackArt;
    s.faderCapArt = faderCapArt;
    return s;
}();

// ---- widgets of its own ------------------------------------------------------------------------
// A square key with a red LED and its label below (the reference's MOD / MASTER and SYNC keys).
// A list steps through its values: lit past the first, the value on the key.
class LedKey : public Toggle
{
public:
    LedKey(const CRect& r, EditorBase* ed, ParamID id, std::string label, double keyH = 30)
    : Toggle(r, ed, id, kSelected, 0, std::move(label)), keyH(keyH)
    {
    }
    double keyH;
    void draw(CDrawContext* c) override
    {
        const D::Style& S = D::style();
        c->setDrawMode(kAntiAliasing | kNonIntegralMode);
        CRect r = getViewSize();
        bool on = getValue() >= (steps > 1 ? 0.5 / steps : 0.5);
        double w = std::min(r.getWidth() - 4, keyH * 1.2), cx = r.getCenter().x;
        CRect key(cx - w / 2, r.top + 2, cx + w / 2, r.top + 2 + keyH);
        D::button(c, key, false, false, S.accent);
        D::led(c, CPoint(cx, key.top + (steps > 1 ? 8 : keyH * 0.42)), 3.2, kLedRed, on ? 1.0 : 0.0);
        if (steps > 1 && on) D::text(c, CRect(key.left, key.top + 13, key.right, key.bottom - 1), valueText(), 9.5, S.accent);
        D::text(c, CRect(r.left - 6, key.bottom + 3, r.right + 6, r.bottom), label, 9.5, on ? S.text : S.dim);
        setDirty(false);
    }
};

// A thin fader with a glowing glass ball for a cap, in a part's light colour.
class BallFader : public Fader
{
public:
    BallFader(const CRect& r, EditorBase* ed, ParamID id, int strip, std::string label)
    : Fader(r, ed, id, kStrip, strip, std::move(label))
    {
        ladder = false;
    }
    std::function<CColor()> color;
    void draw(CDrawContext* c) override
    {
        c->setDrawMode(kAntiAliasing | kNonIntegralMode);
        CRect r = getViewSize();
        double cx = r.getCenter().x;
        CRect slot(cx - 2, r.top + 22, cx + 2, r.bottom - 12);
        c->setLineWidth(1);
        c->setFrameColor(D::withAlpha(kBrass, 0.4));
        for (int i = 0; i <= 8; i++) {
            double y = slot.top + slot.getHeight() * i / 8;
            c->drawLine(CPoint(slot.left - 8, y), CPoint(slot.left - 4, y));
        }
        D::gradientRound(c, slot, 2, CColor(4, 3, 3), CColor(24, 18, 18));
        CColor col = color ? color() : D::style().accent;
        double y = slot.bottom - getValue() * slot.getHeight();
        D::glowLine(c, CPoint(cx, slot.bottom - 1), CPoint(cx, y), D::withAlpha(col, 0.55), 1.5);
        CPoint b(cx, y);
        D::radialGlow(c, b, 20, D::withAlpha(col, hover || dragging ? 0.5 : 0.36));
        D::fillCircle(c, CPoint(b.x, b.y + 2), 8.5, D::withAlpha(CColor(0, 0, 0), 0.55));
        fillGradientCircle(c, b, 8, D::mix(col, CColor(255, 255, 255), 0.35), D::mix(col, CColor(0, 0, 0), 0.45));
        D::fillCircle(c, CPoint(b.x - 2.4, b.y - 2.6), 2.6, D::withAlpha(CColor(255, 255, 255), 0.7));
        if (hover || dragging) D::text(c, CRect(r.left - 14, r.top, r.right + 14, r.top + 13), valueText(), 10, D::style().accentHot);
        setDirty(false);
    }
};

// A sideways BallFader (the mixer's NUDGE): a thin slot, the ball in the part's light colour.
class BallSlider : public HSlider
{
public:
    BallSlider(const CRect& r, EditorBase* ed, ParamID id, int strip, std::string label, double labelWidth)
    : HSlider(r, ed, id, kStrip, strip, std::move(label), labelWidth)
    {
    }
    std::function<CColor()> color;
    void draw(CDrawContext* c) override
    {
        const D::Style& S = D::style();
        c->setDrawMode(kAntiAliasing | kNonIntegralMode);
        CRect r = getViewSize();
        bool hot = hover || dragging;
        D::text(c, CRect(r.left, r.top, r.left + labelWidth + 4, r.bottom), hot ? valueText() : label, textSize,
                hot ? S.accentHot : S.text, 0);
        CRect sl = slot();
        double cy = sl.getCenter().y;
        sl = CRect(sl.left, cy - 2, sl.right, cy + 2);
        c->setLineWidth(1);
        c->setFrameColor(D::withAlpha(kBrass, 0.4));
        for (int i = 0; i <= 5; i++) { // a tick every 10 ms
            double x = sl.left + sl.getWidth() * i / 5;
            c->drawLine(CPoint(x, sl.top - 6), CPoint(x, sl.top - 3));
        }
        D::gradientRound(c, sl, 2, CColor(4, 3, 3), CColor(24, 18, 18));
        CColor col = color ? color() : S.accent;
        double x = sl.left + getValue() * sl.getWidth();
        if (x > sl.left + 1) D::glowLine(c, CPoint(sl.left + 1, cy), CPoint(x, cy), D::withAlpha(col, 0.55), 1.5);
        CPoint b(x, cy);
        D::radialGlow(c, b, 14, D::withAlpha(col, hot ? 0.5 : 0.32));
        D::fillCircle(c, CPoint(b.x, b.y + 1.5), 6.5, D::withAlpha(CColor(0, 0, 0), 0.55));
        fillGradientCircle(c, b, 6, D::mix(col, CColor(255, 255, 255), 0.35), D::mix(col, CColor(0, 0, 0), 0.45));
        D::fillCircle(c, CPoint(b.x - 1.8, b.y - 2), 2, D::withAlpha(CColor(255, 255, 255), 0.7));
        setDirty(false);
    }
};

// The SEM's band-pass switch: a bat-handle lever, LP / HP (the mode knob) or BP.
class Lever : public Toggle
{
public:
    Lever(const CRect& r, EditorBase* ed, ParamID id) : Toggle(r, ed, id, kSelected, 0, "") {}
    void draw(CDrawContext* c) override
    {
        const D::Style& S = D::style();
        c->setDrawMode(kAntiAliasing | kNonIntegralMode);
        CRect r = getViewSize();
        bool bp = getValue() >= 0.5;
        CPoint ctr(r.getCenter().x, r.top + 26);
        D::fillRound(c, CRect(ctr.x - 9, ctr.y - 17, ctr.x + 9, ctr.y + 17), 5, CColor(10, 8, 8));
        D::strokeRound(c, CRect(ctr.x - 9, ctr.y - 17, ctr.x + 9, ctr.y + 17), 5, D::withAlpha(kBrass, 0.5));
        double dx = bp ? 1 : -1;
        CPoint tip(ctr.x + dx * 7, ctr.y - 13);
        c->setLineWidth(5);
        c->setFrameColor(CColor(150, 144, 138));
        c->drawLine(ctr, tip);
        fillGradientCircle(c, tip, 4.5, CColor(236, 230, 220), CColor(110, 104, 100));
        D::text(c, CRect(r.left, r.top + 2, ctr.x - 10, r.top + 14), "LP", 9, bp ? S.dim : S.accent);
        D::text(c, CRect(r.left, r.top + 36, ctr.x - 10, r.top + 48), "HP", 9, bp ? S.dim : S.accent);
        D::text(c, CRect(ctr.x + 10, r.top + 2, r.right, r.top + 14), "BP", 9, bp ? S.accent : S.dim);
        D::text(c, CRect(r.left, r.bottom - 14, r.right, r.bottom), "MODE", 10.5, S.text);
        setDirty(false);
    }
};

// ---- layout ----------------------------------------------------------------------------------
constexpr int W = 1280, H = 840;
// The logo, and its lights (in the PNG's 640 px, found by their colour; band: AudioReact's)
static const CRect kLogo(86, -6, 378, 286);
struct Bulb {
    double x, y, r; // PNG px, glow radius in points
    CColor color;
    int band;
};
static const Bulb kBulbs[] = {
    {400, 384, 5.5, kLights[0], AudioReact::kLow},  {247, 398, 6, kLights[0], AudioReact::kLow},
    {368, 441, 5.5, kLights[0], AudioReact::kLow},  {389, 411, 5.5, CColor(255, 222, 70), AudioReact::kMid},
    {265, 427, 5, kLights[1], AudioReact::kMid},    {299, 445, 5, kLights[2], AudioReact::kHigh},
    {307, 240, 4.5, CColor(255, 238, 206), AudioReact::kHigh}, {330, 283, 5, CColor(255, 238, 206), AudioReact::kMid},
    {304, 329, 5.5, CColor(255, 238, 206), AudioReact::kHigh}, {359, 338, 5, CColor(255, 238, 206), AudioReact::kMid},
};
constexpr int kNumBulbs = (int)(sizeof kBulbs / sizeof kBulbs[0]);
static const CRect kScope(412, 12, 800, 270), kScreen(434, 32, 778, 250), kLcd(812, 12, 1270, 158),
    kLcdScreen(826, 24, 1124, 100), kVu(1134, 24, 1256, 100), kMod(812, 166, 1270, 270), kMix(10, 280, 640, 680),
    kVco(648, 280, 1270, 448), kFilt(648, 456, 1270, 680), kDrawer(10, 688, 1270, 830);
enum { kPageOsc, kPageLfo, kPagePlay, kPageStereo, kPageMod, kPageArp, kPageChords, kPageRanger, kNumPages };
static const char* const kPageNames[kNumPages] = {"OSC", "LFO", "PLAY", "STEREO", "MOD", "ARP", "CHORDS", "RANGER"};

static std::string two(int n)
{
    char b[8];
    std::snprintf(b, sizeof b, "%02d", n);
    return b;
}

class GnEditor : public EditorBase
{
public:
    explicit GnEditor(SynthPlugin* p) : EditorBase(p, W, H) { D::setStyle(kStyle); }
    void build(CFrame* f) override;
    void tick() override;

private:
    ParamID E(const char* k) const { return plug->engineId(k, 0); }
    void paintBackground(CDrawContext* c, const CRect& r);
    void paintScope(CDrawContext* c, const CRect& r);
    void paintLcd(CDrawContext* c, const CRect& r);
    void paintVu(CDrawContext* c, const CRect& r);
    void buildTop();
    void buildMixer();
    void buildVoice();
    void buildDrawer();
    void showPage(int page);
    void showEnv(int which);

    std::array<std::vector<CView*>, kNumPages> pages;
    std::array<std::vector<CView*>, 2> envViews;
    std::array<ActionButton*, 4> stripButtons {};
    D::Cache bgCache, scopeGlass, vuFace;
    std::vector<CPoint> trace, lastTrace;
    double scopeGain = 1, vu = 0;
    std::array<double, kParts> level {};
    std::array<double, 2> outLevel {};
    AudioReact react;
    std::array<double, kNumBulbs> flicker {}, flickerTo {};
    uint32_t rng = 0x9E3779B9u;
    double bulb(int i) const { return react.band[kBulbs[i].band] * (0.5 + 0.5 * flicker[(size_t)i]); }
    uint32_t frameCount = 0, lastMidi = 0, lastClip = 0;
    int midiHold = 0, clipHold = 0;
};

// A section's title on a brass rule: ──── TITLE ────
static void sectionTitle(CDrawContext* c, const CRect& r, const std::string& t, double size = 17)
{
    double tw = t.size() * size * 0.62 + 18, cx = r.getCenter().x, y = r.top + size * 0.62;
    c->setLineWidth(1.2);
    c->setFrameColor(D::withAlpha(kBrass, 0.75));
    if (cx - tw / 2 > r.left + 4) c->drawLine(CPoint(r.left + 4, y), CPoint(cx - tw / 2, y));
    if (cx + tw / 2 < r.right - 4) c->drawLine(CPoint(cx + tw / 2, y), CPoint(r.right - 4, y));
    D::titleText(c, CRect(r.left, r.top, r.right, r.top + size * 1.3), t, size);
}

// A panel: dark, a brass edge and a fine inner line.
static void panelArt(CDrawContext* c, const CRect& r, uint32_t seed, bool screws)
{
    D::plate(c, r, seed, screws, 0);
    D::strokeRound(c, CRect(r).inset(4.5, 4.5), 6, D::withAlpha(kBrass, 0.35), 1);
}

static void vline(CDrawContext* c, double x, double y0, double y1)
{
    c->setLineWidth(1);
    c->setFrameColor(D::withAlpha(CColor(0, 0, 0), 0.6));
    c->drawLine(CPoint(x, y0), CPoint(x, y1));
    c->setFrameColor(D::withAlpha(kBrass, 0.35));
    c->drawLine(CPoint(x + 1, y0), CPoint(x + 1, y1));
}

void GnEditor::paintBackground(CDrawContext* c, const CRect& r)
{
    const D::Style& S = D::style();
    D::chassis(c, r);
    // the gnome, glowing on the bare chassis
    D::radialGlow(c, CPoint(232, 150), 190, D::withAlpha(CColor(255, 170, 70), 0.10));
    D::bitmapFit(c, kLogo, "gnomerheim-logo.png");
    D::well(c, CRect(24, 44, 64, 236), 6); // the LED bay
    // the CRT: a heavy bezel with screws
    D::plate(c, kScope, 3, true, 0);
    CRect bez = CRect(kScreen).inset(-8, -8);
    D::gradientRound(c, bez, 18, CColor(10, 8, 8), CColor(48, 38, 36));
    D::strokeRound(c, CRect(bez).inset(0.5, 0.5), 18, D::withAlpha(kBrass, 0.4));
    // LCD + VU
    panelArt(c, kLcd, 6, true);
    D::lcdScreen(c, kLcdScreen);
    D::text(c, CRect(826, 136, 918, 150), "PRESET", 9.5, S.dim);
    D::text(c, CRect(934, 136, 1062, 150), "MIDI-RANGER", 9.5, S.dim);
    D::text(c, CRect(1078, 136, 1256, 150), "SYSEX", 9.5, S.dim);
    // MOD / MASTER: a tan header strip
    panelArt(c, kMod, 7, false);
    CRect bar(kMod.left + 6, kMod.top + 6, kMod.right - 6, kMod.top + 26);
    D::gradientRound(c, bar, 3, CColor(206, 172, 112), CColor(148, 114, 66));
    D::text(c, CRect(bar.left, bar.top, bar.right - 12, bar.bottom), "MOD / MASTER", 14, CColor(40, 26, 18), 2);
    // the mixer
    panelArt(c, kMix, 2, false);
    for (int k = 1; k < 4; k++) vline(c, kMix.left + 8 + k * 156, 348, 670);
    // VCO 1 / VCO 2 | MIX / X-MOD
    panelArt(c, kVco, 4, false);
    sectionTitle(c, CRect(658, 290, 1002, 312), "VCO 1 / VCO 2");
    sectionTitle(c, CRect(1012, 290, 1262, 312), "MIX / X-MOD");
    vline(c, 1006, 296, 440);
    // SEM FILTER | GLIDE | ENVELOPE
    panelArt(c, kFilt, 5, false);
    sectionTitle(c, CRect(658, 466, 950, 488), "SEM FILTER");
    sectionTitle(c, CRect(958, 466, 1060, 488), "GLIDE");
    sectionTitle(c, CRect(1068, 466, 1262, 488), "ENVELOPE");
    vline(c, 954, 472, 672);
    vline(c, 1064, 472, 672);
    D::text(c, CRect(958, 590, 1060, 604), "ENV", 10.5, S.text);
    for (int i = 0; i < 4; i++) {
        double x = 1080 + i * 45;
        D::titleText(c, CRect(x, 652, x + 45, 672), std::string(1, "ADSR"[i]), 15);
    }
    // the drawer
    panelArt(c, kDrawer, 10, false);
    D::well(c, CRect(kDrawer.left + 10, kDrawer.top + 34, kDrawer.right - 10, kDrawer.bottom - 8), 6);
    D::text(c, CRect(kVco.left, kVco.bottom - 18, kVco.right - 12, kVco.bottom - 6), "MULTITIMBRAL SEM-STYLE POLYSYNTH", 9,
            D::withAlpha(S.dim, 0.8), 2);
}

// ---- the CRT ----------------------------------------------------------------------------------
void GnEditor::paintScope(CDrawContext* c, const CRect& r)
{
    const D::Style& S = D::style();
    D::cached(c, r, scopeGlass, 1, [&](CDrawContext* g) {
        auto p = D::roundPath(g, r, 14);
        auto grad = VSTGUI::owned(CGradient::create(0, 1, CColor(52, 30, 12), CColor(8, 4, 2)));
        if (p && grad) g->fillRadialGradient(p, *grad, r.getCenter(), r.getWidth() * 0.62);
        g->setLineWidth(1);
        g->setFrameColor(D::withAlpha(S.accent, 0.13));
        for (int i = 1; i < 10; i++) {
            double x = r.left + r.getWidth() * i / 10;
            g->drawLine(CPoint(x, r.top + 6), CPoint(x, r.bottom - 6));
        }
        for (int i = 1; i < 8; i++) {
            double y = r.top + r.getHeight() * i / 8;
            g->drawLine(CPoint(r.left + 6, y), CPoint(r.right - 6, y));
        }
        auto vg = VSTGUI::owned(CGradient::create(0, 1, D::withAlpha(CColor(0, 0, 0), 0), D::withAlpha(CColor(0, 0, 0), 0.6)));
        if (p && vg) g->fillRadialGradient(p, *vg, r.getCenter(), r.getWidth() * 0.6);
        CRect sheen(r.left + 16, r.top + 6, r.right - 16, r.top + r.getHeight() * 0.4);
        if (auto sp = D::roundPath(g, sheen, 40)) {
            auto gr = VSTGUI::owned(CGradient::create(0, 1, D::withAlpha(CColor(255, 240, 220), 0.06),
                                                      D::withAlpha(CColor(255, 240, 220), 0)));
            g->fillLinearGradient(sp, *gr, sheen.getTopLeft(), sheen.getBottomLeft());
        }
        D::strokeRound(g, r, 14, D::withAlpha(CColor(0, 0, 0), 0.9), 2);
    });
    // one beam, L + R, triggered on a rising zero crossing so the wave stands still
    static float l[2048], rr[2048];
    plug->scopeRead(l, rr, 2048);
    for (int i = 0; i < 2048; i++) l[i] = 0.5f * (l[i] + rr[i]);
    int trig = 0;
    for (int i = 1; i < 1100; i++)
        if (l[i - 1] < 0 && l[i] >= 0) {
            trig = i;
            break;
        }
    const int n = 900, pts = 200;
    double peak = 0.02;
    for (int i = trig; i < trig + n; i++) peak = std::max(peak, (double)std::fabs(l[i]));
    scopeGain = scopeGain * 0.85 + 0.15 * std::min(1.0 / peak, 6.0);
    double half = r.getHeight() * 0.42, cy = r.getCenter().y;
    lastTrace = trace;
    trace.clear();
    for (int k = 0; k < pts; k++) {
        int i = trig + k * n / pts;
        double x = r.left + 12 + (r.getWidth() - 24) * k / (pts - 1);
        trace.emplace_back(x, cy - std::tanh(l[i] * scopeGain * 0.9) * half);
    }
    // thin strokes only (translucent fills into the window are slow on this Mac: CLAUDE.md)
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
    if (!lastTrace.empty()) stroke(lastTrace, 2.6, D::withAlpha(S.accent, 0.25));
    stroke(trace, 4.5, D::withAlpha(S.accent, 0.3));
    stroke(trace, 2.0, D::mix(S.accent, CColor(255, 240, 200), 0.3));
    c->restoreGlobalState();
}

// ---- LCD and VU -------------------------------------------------------------------------------
void GnEditor::paintLcd(CDrawContext* c, const CRect& r)
{
    const D::Style& S = D::style();
    int part = plug->selectedPart(), patch = plug->patchOf(part);
    const Meters& m = plug->meters();
    std::string name = patch >= 0 && patch < GN_PATCH_COUNT ? gn_patch_names[patch] : "?";
    double small = 1.9, big = 3.1, x = r.left + 9;
    D::lcdText(c, CPoint(x, r.top + 7), "PRESET " + two(patch + 1) + "/" + two(GN_PATCH_COUNT), small, S.lcdOn);
    std::string pt = "PART " + two(part + 1);
    D::lcdText(c, CPoint(r.right - 9 - pt.size() * D::lcdCharWidth(small), r.top + 7), pt, small, S.lcdOn);
    D::lcdText(c, CPoint(x, r.top + 26), name.substr(0, 15), big, S.lcdOn, false);
    int ch = plug->partChannel(part);
    bool channels = plug->uiNorm(plug->hostId("input.mode")) >= 0.5;
    std::string l3 = (!channels ? std::string("LAYER ") + two(__builtin_popcount(plug->enabledMask()))
                      : ch >= GF_PARTS ? std::string("CH --")
                                       : "CH " + two(ch + 1)) +
                     " VOX " + two(m.chainsUsed.load()) + "/" + std::to_string(m.chainsTotal.load());
    if (plug->uiNorm(plug->hostId("ranger.on")) >= 0.5) {
        char chord[24];
        plug->chordName(chord, sizeof chord);
        l3 += std::string(" ") + chord;
    }
    D::lcdText(c, CPoint(x, r.bottom - 19), l3.substr(0, 26), small, S.lcdOn);
}

// An analog VU on the master out: cream face (cached), the needle live.
void GnEditor::paintVu(CDrawContext* c, const CRect& r)
{
    CPoint pivot(r.getCenter().x, r.bottom + 22);
    double len = r.getHeight() + 6, a0 = -2.25, a1 = -0.89; // radians: -20 dB .. +3 dB
    D::cached(c, r, vuFace, 2, [&](CDrawContext* g) {
        D::fillRound(g, r, 4, CColor(12, 8, 6));
        CRect face = CRect(r).inset(3, 3);
        D::gradientRound(g, face, 3, CColor(246, 226, 172), CColor(204, 170, 104));
        D::radialGlow(g, CPoint(face.getCenter().x, face.top + 10), face.getWidth() * 0.6, D::withAlpha(CColor(255, 250, 220), 0.5));
        g->setLineWidth(1);
        for (int i = 0; i <= 23; i++) {
            double t = i / 23.0, a = a0 + (a1 - a0) * t, l0 = len * 0.80, l1 = len * (i % 5 == 0 || i == 20 ? 0.92 : 0.87);
            g->setFrameColor(i >= 20 ? CColor(196, 30, 24) : CColor(40, 28, 20));
            g->drawLine(CPoint(pivot.x + std::cos(a) * l0, pivot.y + std::sin(a) * l0),
                        CPoint(pivot.x + std::cos(a) * l1, pivot.y + std::sin(a) * l1));
        }
        D::text(g, CRect(face.left, face.bottom - 22, face.right, face.bottom - 8), "VU", 11, CColor(40, 28, 20));
        D::strokeRound(g, CRect(r).inset(0.5, 0.5), 4, D::withAlpha(kBrass, 0.6));
    });
    double a = a0 + (a1 - a0) * std::clamp(vu, 0.0, 1.0);
    CPoint tip(pivot.x + std::cos(a) * len * 0.9, pivot.y + std::sin(a) * len * 0.9);
    CPoint base(pivot.x + std::cos(a) * len * 0.35, pivot.y + std::sin(a) * len * 0.35);
    c->saveGlobalState();
    CRect clip = CRect(r).inset(3, 3);
    c->setClipRect(clip);
    c->setLineWidth(1.4);
    c->setFrameColor(CColor(30, 20, 16));
    c->drawLine(base, tip);
    c->restoreGlobalState();
}

// ---- build ------------------------------------------------------------------------------------
void GnEditor::build(CFrame*)
{
    if (const char* page = std::getenv("GF_DRAWER_PAGE")) plug->drawerPage = std::atoi(page); // test hook
    auto* bg = add(new Painter(CRect(0, 0, W, H), [this](CDrawContext* c, const CRect& r) {
        D::cached(c, r, bgCache, 3, [&](CDrawContext* cc) { paintBackground(cc, r); });
    }));
    bg->setMouseEnabled(false);
    buildTop();
    buildMixer();
    buildVoice();
    buildDrawer();
}

void GnEditor::buildTop()
{
    const D::Style& S = D::style();
    // the gnome's lights: a glow over each bulb, only while there's sound (small views: each
    // repaints alone, when its brightness steps)
    for (int i = 0; i < kNumBulbs; i++) {
        const Bulb& b = kBulbs[i];
        double sc = kLogo.getWidth() / 640.0, x = kLogo.left + b.x * sc, y = kLogo.top + b.y * sc, h = b.r * 3.6;
        auto* light = add(new Painter(
            CRect(x - h, y - h, x + h, y + h),
            [this, i](CDrawContext* c, const CRect& r) {
                double v = bulb(i);
                if (v < 0.03) return;
                const Bulb& bb = kBulbs[i];
                CPoint ctr = r.getCenter();
                D::radialGlow(c, ctr, bb.r * (2.0 + 1.6 * v), D::withAlpha(bb.color, 0.65 * v));
                D::fillCircle(c, ctr, bb.r * 0.7, D::withAlpha(D::mix(bb.color, CColor(255, 255, 255), 0.6), 0.6 * v));
            },
            [this, i]() { return (uint64_t)std::lround(bulb(i) * 20); }));
        light->setMouseEnabled(false);
    }
    // LED bay: MIDI in, ranger on, voices, clip
    auto* leds = add(new Painter(
        CRect(24, 44, 64, 236),
        [this](CDrawContext* c, const CRect& r) {
            const D::Style& St = D::style();
            Meters& m = plug->meters();
            bool ranger = plug->uiNorm(plug->hostId("ranger.on")) >= 0.5;
            double x = r.getCenter().x;
            D::led(c, CPoint(x, r.top + 20), 6, St.ledGreen, midiHold > 0 ? 1.0 : 0.0);
            D::led(c, CPoint(x, r.top + 66), 6, St.ledAmber, ranger ? 1.0 : 0.0);
            D::led(c, CPoint(x, r.top + 112), 6, kLights[2], m.chainsUsed.load() > 0 ? 0.4 + 0.6 * outLevel[0] : 0.0);
            D::led(c, CPoint(x, r.top + 158), 6, kLedRed, clipHold > 0 ? 1.0 : 0.0);
            static const char* names[4] = {"IN", "ARP", "VOX", "CLIP"};
            for (int i = 0; i < 4; i++)
                D::text(c, CRect(r.left, r.top + 30 + i * 46, r.right, r.top + 42 + i * 46), names[i], 8.5, St.dim);
        },
        [this]() {
            Meters& m = plug->meters();
            return D::hashOf(midiHold > 0, D::hashOf(clipHold > 0, D::hashOf((int)(outLevel[0] * 8) +
                   100 * (plug->uiNorm(plug->hostId("ranger.on")) >= 0.5) + 1000 * (m.chainsUsed.load() > 0))));
        }));
    leds->setMouseEnabled(false);

    auto* scope = add(new Painter(kScreen, [this](CDrawContext* c, const CRect& r) { paintScope(c, r); },
                                  [this]() { return (uint64_t)(frameCount / 2); })); // 15 fps
    scope->setMouseEnabled(false);

    auto* lcd = add(new Painter(
        kLcdScreen, [this](CDrawContext* c, const CRect& r) { paintLcd(c, r); },
        [this]() {
            int part = plug->selectedPart();
            char chord[24];
            plug->chordName(chord, sizeof chord);
            uint64_t h = D::hashOf(part);
            h = D::hashOf(plug->patchOf(part), h);
            h = D::hashOf(plug->meters().chainsUsed.load() * 1000 + plug->meters().chainsTotal.load(), h);
            h = D::hashOf(plug->uiNorm(plug->hostId("part.channel", part)), h);
            h = D::hashOf(plug->uiNorm(plug->hostId("ranger.on")), h);
            h = D::hashOf(plug->uiNorm(plug->hostId("input.mode")), h);
            h = D::hashOf(plug->enabledMask(), h);
            return D::hashBytes(chord, std::strlen(chord), h);
        }));
    lcd->setMouseEnabled(false);
    auto* vuView = add(new Painter(kVu, [this](CDrawContext* c, const CRect& r) { paintVu(c, r); },
                                   [this]() { return (uint64_t)(vu * 300); }));
    vuView->setMouseEnabled(false);

    auto patchStep = [this](int d) {
        int part = plug->selectedPart(), p = plug->patchOf(part) + d;
        plug->loadPatch(part, (p + GN_PATCH_COUNT) % GN_PATCH_COUNT);
    };
    // (no PART < > here: the mixer strips' PART buttons select the part)
    add(new ActionButton(CRect(826, 110, 868, 132), "<", [=]() { patchStep(-1); }))->textSize = 13;
    add(new ActionButton(CRect(876, 110, 918, 132), ">", [=]() { patchStep(1); }))->textSize = 13;
    add(new Toggle(CRect(934, 110, 995, 132), this, plug->hostId("ranger.on"), kFixed, 0, "ARP"));
    add(new Toggle(CRect(1001, 110, 1062, 132), this, plug->rangerId("latch"), kFixed, 0, "HOLD"));
    add(new ActionButton(CRect(1078, 110, 1164, 132), "SAVE", [this]() { plug->exportDialog(getFrameView()); }))->textSize = 11;
    add(new ActionButton(CRect(1170, 110, 1256, 132), "LOAD", [this]() { plug->importDialog(getFrameView()); }))->textSize = 11;

    // MOD / MASTER: LFO destinations, chorus, unison, stereo (binaural) voices; LFO rate, master
    static const std::pair<const char*, const char*> keys[5] = {{"lfo.dest.pitch", "LFO PITCH"}, {"lfo.dest.cutoff", "LFO FILT"},
                                                                {"chorus.mode", "CHORUS"}, {"play.mode", "UNISON"},
                                                                {"voice.mode", "STEREO"}};
    for (int i = 0; i < 5; i++) add(new LedKey(CRect(820 + i * 58, 200, 876 + i * 58, 260), this, E(keys[i].first), keys[i].second));
    knobAt(CRect(1112, 196, 1188, 0), E("lfo.rate"), "LFO RATE", 17, ValueShow::kHover, 10);
    knobAt(CRect(1188, 196, 1264, 0), E("master.volume"), "MASTER", 17, ValueShow::kHover, 10);
    (void)S;
}

void GnEditor::buildMixer()
{
    const D::Style& S = D::style();
    // UNSOLO / UNMUTE (each remembers what it cleared: RESOLO / REMUTE), what the keyboard plays,
    // banks of 4 parts
    auto* unsolo = add(new ActionButton(CRect(24, 290, 104, 312), "UNSOLO", [this]() { plug->toggleUnsolo(); },
                                        [this]() { return plug->soloMask() != 0; }));
    unsolo->textSize = 10.5;
    unsolo->litColor = kSoloColor;
    unsolo->label = [this]() { return plug->soloMask() == 0 && plug->soloMemory() ? "RESOLO" : "UNSOLO"; };
    unsolo->flag = [this]() { return plug->soloMask() == 0 && plug->soloMemory() != 0; };
    unsolo->flagColor = kSoloColor;
    auto* unmute = add(new ActionButton(CRect(110, 290, 190, 312), "UNMUTE", [this]() { plug->toggleUnmute(); },
                                        [this]() { return plug->mixMask("part.mute") != 0; }));
    unmute->textSize = 10.5;
    unmute->litColor = kLedRed;
    unmute->label = [this]() { return plug->mixMask("part.mute") == 0 && plug->muteMemory() ? "REMUTE" : "UNMUTE"; };
    unmute->flag = [this]() { return plug->mixMask("part.mute") == 0 && plug->muteMemory() != 0; };
    unmute->flagColor = kLedRed;
    auto* kbd = add(new Toggle(CRect(196, 290, 306, 312), this, plug->hostId("input.mode"), kFixed, 0, "KEYS: LAYER"));
    kbd->onText = "KEYS: CH";
    for (int b = 0; b < 4; b++) {
        char t[16];
        std::snprintf(t, sizeof t, "%d-%d", b * 4 + 1, b * 4 + 4);
        auto* bank = add(new ActionButton(CRect(320 + b * 78, 290, 392 + b * 78, 312), t, [this, b]() { plug->setPartOffset(b * 4); },
                                          [this, b]() { return plug->partOffset() == b * 4; }));
        bank->textSize = 10.5;
        bank->flag = [this, b]() { return ((plug->soloMask() >> (b * 4)) & 0xFu) != 0; };
        bank->flagColor = kSoloColor;
    }
    // 16 lights, one per part (the selected one ringed; soloed yellow; silenced hollow; off: a dot)
    auto* act = add(new Painter(
        CRect(24, 318, 626, 336),
        [this](CDrawContext* c, const CRect& r) {
            const D::Style& St = D::style();
            int sel = plug->selectedPart();
            uint16_t solo = plug->soloMask(), heard = plug->audibleMask(), on = plug->enabledMask();
            for (int p = 0; p < kParts; p++) {
                double x = r.left + 10 + p * (r.getWidth() - 20) / 15.0;
                CPoint ctr(x, r.getCenter().y);
                if (p == sel) D::strokeRound(c, CRect(x - 7, ctr.y - 7, x + 7, ctr.y + 7), 7, St.accentHot, 1.2);
                if (!((on >> p) & 1u)) {
                    D::fillCircle(c, ctr, 1.5, D::withAlpha(St.dim, 0.45));
                } else if ((heard >> p) & 1u) {
                    D::led(c, ctr, 3.5, (solo >> p) & 1u ? kSoloColor : kLights[p % 4], std::min(1.0, 0.25 + level[(size_t)p] * 2.5));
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
        double x0 = 18 + k * 156;
        auto partOf = [this, k]() { return plug->partOffset() + k; };
        // the strip's header: PART n, a button that selects the part (lit when selected)
        stripButtons[(size_t)k] = add(new ActionButton(CRect(x0 + 6, 340, x0 + 144, 362), "PART",
                                                       [this, partOf]() { plug->selectPart(partOf()); },
                                                       [this, partOf]() { return plug->selectedPart() == partOf(); }));
        stripButtons[(size_t)k]->textSize = 12;
        // A, R (amp attack / release) and the level, on glass-ball faders in the part's colour
        static const std::pair<const char*, const char*> faders[3] = {{"amp.attack", "A"}, {"amp.release", "R"}, {"part.level", "LVL"}};
        for (int f = 0; f < 3; f++) {
            auto* bf = add(new BallFader(CRect(x0 + 6 + f * 30, 362, x0 + 36 + f * 30, 500), this, E(faders[f].first), k, faders[f].second));
            bf->color = [partOf]() { return kLights[partOf() % 4]; };
        }
        // the part's peak (two LED columns) and its voices
        auto* meter = add(new Painter(
            CRect(x0 + 100, 384, x0 + 140, 490),
            [this, partOf](CDrawContext* c, const CRect& r) {
                double v = std::min(1.0, std::sqrt(level[(size_t)partOf()]) * 1.15);
                D::well(c, r, 3);
                CRect in = CRect(r).inset(5, 4);
                double w = (in.getWidth() - 3) / 2;
                D::ledLadder(c, CRect(in.left, in.top, in.left + w, in.bottom), 12, v);
                D::ledLadder(c, CRect(in.right - w, in.top, in.right, in.bottom), 12, v);
            },
            [this, partOf]() { return D::hashOf(partOf() * 100 + (int)(std::min(1.0, std::sqrt(level[(size_t)partOf()]) * 1.15) * 24)); }));
        meter->setMouseEnabled(false);
        auto* labels = add(new Painter(CRect(x0, 500, x0 + 150, 514), [](CDrawContext* c, const CRect& r) {
            static const char* t[4] = {"A", "R", "LVL", "PEAK"};
            static const double xs[4] = {21, 51, 81, 120};
            for (int i = 0; i < 4; i++) D::text(c, CRect(r.left + xs[i] - 20, r.top, r.left + xs[i] + 20, r.bottom), t[i], 9.5, D::style().text);
        }));
        labels->setMouseEnabled(false);
        // under the faders, top to bottom: PAN / CUTOFF, the patch, NUDGE, [M][S][ARP], [ON]; VOX beside
        add(new Knob(CRect(x0 + 4, 516, x0 + 74, 574), this, E("part.pan"), kStrip, k, "PAN", 15, ValueShow::kHover, 10));
        add(new Knob(CRect(x0 + 76, 516, x0 + 146, 574), this, E("filter.cutoff"), kStrip, k, "CUTOFF", 15, ValueShow::kHover, 10));
        auto* name = add(new Painter(
            CRect(x0 + 2, 574, x0 + 148, 588),
            [this, partOf](CDrawContext* c, const CRect& r) {
                int part = partOf(), p = plug->patchOf(part);
                bool off = !((plug->enabledMask() >> part) & 1u);
                std::string n = off ? "- OFF -" : p >= 0 && p < GN_PATCH_COUNT ? gn_patch_names[p] : "";
                D::text(c, r, n.substr(0, 16), 8.5, off ? D::withAlpha(D::style().dim, 0.6) : D::style().accent);
            },
            [this, partOf]() { return D::hashOf(partOf() * 64 + plug->patchOf(partOf()) * 2 + ((plug->enabledMask() >> partOf()) & 1u)); }));
        name->setMouseEnabled(false);
        // NUDGE: the part's notes up to 50 ms late (far left = on the beat): flams across parts
        auto* nudge = add(new BallSlider(CRect(x0 + 6, 592, x0 + 112, 610), this, E("part.nudge"), k, "NUDGE", 30));
        nudge->textSize = 8.5;
        nudge->color = [partOf]() { return kLights[partOf() % 4]; };
        auto* mute = add(new Toggle(CRect(x0 + 6, 614, x0 + 38, 636), this, E("part.mute"), kStrip, k, "M"));
        mute->lamp = true, mute->litColor = kLedRed, mute->textSize = 10;
        auto* solo = add(new Toggle(CRect(x0 + 42, 614, x0 + 74, 636), this, E("part.solo"), kStrip, k, "S"));
        solo->lamp = true, solo->litColor = kSoloColor, solo->textSize = 10;
        solo->onCmdClick = [this, partOf]() { plug->soloExclusive(partOf()); }; // Cmd-click: only this part
        solo->onAltClick = [this, partOf]() {                                     // Alt-click: solo safe
            plug->setMix("part.safe", partOf(), !((plug->mixMask("part.safe") >> partOf()) & 1u));
        };
        solo->mark = [this, partOf]() { return ((plug->mixMask("part.safe") >> partOf()) & 1u) != 0; };
        solo->markColor = S.ledGreen;
        auto* arp = add(new ActionButton(
            CRect(x0 + 78, 614, x0 + 110, 636), "ARP",
            [this, partOf]() {
                int ch = plug->partChannel(partOf());
                if (ch < GF_PARTS) plug->toggleDest(partOf(), 1, ch);
            },
            [this, partOf]() { return plug->hasDest(partOf(), 1, plug->partChannel(partOf())); }));
        arp->textSize = 9.5;
        arp->litColor = S.ledAmber;
        auto* on = add(new Toggle(CRect(x0 + 6, 642, x0 + 110, 664), this, E("part.on"), kStrip, k, "ON"));
        on->lamp = true, on->litColor = S.ledGreen, on->textSize = 10.5;
        auto* vox = add(new Painter(
            CRect(x0 + 118, 596, x0 + 142, 666),
            [this, partOf](CDrawContext* c, const CRect& r) {
                D::well(c, CRect(r.left, r.top, r.right, r.bottom - 14), 3);
                int n = plug->meters().partVoices[(size_t)partOf()].load();
                D::ledLadder(c, CRect(r.left + 6, r.top + 4, r.right - 6, r.bottom - 18), 8, std::min(1.0, n / 16.0), false);
                D::text(c, CRect(r.left - 6, r.bottom - 13, r.right + 6, r.bottom), "VOX", 9, D::style().dim);
            },
            [this, partOf]() { return D::hashOf(partOf() * 1000 + std::min(16, plug->meters().partVoices[(size_t)partOf()].load())); }));
        vox->setMouseEnabled(false);
    }
}

void GnEditor::buildVoice()
{
    // VCO 1 / VCO 2: the waves (stepped: Saw, Pulse, Triangle), osc 2's interval and detune
    knobRow(CRect(660, 0, 1000, 0), 318, 22,
            {{"osc1.wave", "VCO 1"}, {"osc2.wave", "VCO 2"}, {"osc2.semi", "SEMI"}, {"osc2.detune", "DETUNE"}},
            ValueShow::kAlways, 12);
    // MIX / X-MOD: sync, the mix, noise, cross mod
    add(new LedKey(CRect(1012, 324, 1068, 384), this, E("osc2.sync"), "SYNC", 32));
    knobRow(CRect(1068, 0, 1262, 0), 318, 19, {{"osc.mix", "MIX"}, {"osc.noise", "NOISE"}, {"osc.xmod", "X-MOD"}},
            ValueShow::kHover, 12);
    // SEM FILTER: cutoff, resonance, env amount; the LP-notch-HP morph, the BP switch, key track
    knobRow(CRect(660, 0, 950, 0), 494, 22, {{"filter.cutoff", "CUTOFF"}, {"filter.reso", "RESONANCE"}, {"filter.env", "ENV AMT"}},
            ValueShow::kHover, 11.5);
    knobAt(CRect(664, 584, 760, 0), E("filter.mode"), "NOTCH", 17, ValueShow::kHover, 11);
    add(new Lever(CRect(774, 586, 836, 652), this, E("filter.bp")));
    knobAt(CRect(850, 584, 946, 0), E("filter.key"), "KBD", 17, ValueShow::kHover, 11);
    // GLIDE, and which envelope the faders show
    knobAt(CRect(962, 494, 1060, 0), E("play.glide"), "GLIDE", 21, ValueShow::kHover, 11.5);
    add(new ActionButton(CRect(966, 608, 1010, 632), "FILT", [this]() { showEnv(1); }, [this]() { return plug->envPage == 1; }))
        ->textSize = 10;
    add(new ActionButton(CRect(1014, 608, 1058, 632), "AMP", [this]() { showEnv(0); }, [this]() { return plug->envPage == 0; }))
        ->textSize = 10;
    auto* which = add(new Painter(CRect(958, 636, 1062, 650), [this](CDrawContext* c, const CRect& r) {
        D::text(c, r, plug->envPage ? "FILTER ENV" : "AMP ENV", 9, D::style().accent);
    }, [this]() { return (uint64_t)plug->envPage; }));
    which->setMouseEnabled(false);
    // ENVELOPE: four chrome faders (amp or filter)
    static const char* ampKeys[4] = {"amp.attack", "amp.decay", "amp.sustain", "amp.release"};
    static const char* fltKeys[4] = {"fenv.attack", "fenv.decay", "fenv.sustain", "fenv.release"};
    for (int e = 0; e < 2; e++)
        for (int i = 0; i < 4; i++) {
            double x = 1080 + i * 45;
            auto* f = add(new Fader(CRect(x, 492, x + 45, 652), this, E(e ? fltKeys[i] : ampKeys[i]), kSelected, 0,
                                    std::string(1, "ADSR"[i])));
            f->ladder = false;
            envViews[(size_t)e].push_back(f);
        }
    showEnv(plug->envPage);
}

void GnEditor::buildDrawer()
{
    for (int i = 0; i < kNumPages; i++) {
        CRect tr(kDrawer.left + 14 + i * 104, kDrawer.top + 8, kDrawer.left + 110 + i * 104, kDrawer.top + 30);
        add(new ActionButton(tr, kPageNames[i], [this, i]() { showPage(i); }, [this, i]() { return plug->drawerPage == i; }))
            ->textSize = 11;
    }
    CRect area(kDrawer.left + 16, 0, kDrawer.right - 16, 0);
    double top = kDrawer.top + 40, r = 16, ls = 11;
    knobRow(area, top, r,
            {{"osc1.wave", "WAVE 1"}, {"osc1.pw", "PW 1"}, {"osc2.wave", "WAVE 2"}, {"osc2.pw", "PW 2"},
             {"osc2.semi", "SEMI 2"}, {"osc2.detune", "DETUNE"}, {"osc2.sync", "SYNC"}, {"osc.mix", "MIX 1/2"},
             {"osc.noise", "NOISE"}, {"osc.xmod", "X-MOD"}},
            ValueShow::kAlways, ls, &pages[kPageOsc]);
    knobRow(area, top, r,
            {{"lfo.shape", "SHAPE"}, {"lfo.rate", "RATE"}, {"lfo.sync", "SYNC"}, {"lfo.division", "DIVISION"},
             {"lfo.delay", "FADE IN"}, {"lfo.pitch", "> PITCH"}, {"lfo.dest.pitch", "PITCH ON"}, {"lfo.cutoff", "> FILTER"},
             {"lfo.dest.cutoff", "FILTER ON"}, {"lfo.pwm", "> PWM"}},
            ValueShow::kAlways, ls, &pages[kPageLfo]);
    knobRow(area, top, r,
            {{"play.mode", "PLAY MODE"}, {"unison.detune", "UNI DETUNE"}, {"play.glide", "GLIDE"}, {"mod.bend", "BEND"},
             {"mod.wheel", "WHEEL VIB"}, {"mod.pressure", "PRESSURE"}, {"amp.vel", "VELOCITY"}, {"filter.vel", "FILT VEL"},
             {"host:part.channel", "MIDI CH"}, {"voices", "VOICES"}},
            ValueShow::kAlways, ls, &pages[kPagePlay]);
    knobRow(area, top, r,
            {{"voice.mode", "VOICE MODE"}, {"stereo.width", "WIDTH"}, {"stereo.motion", "MOTION"},
             {"stereo.rate", "MOTION RATE"}, {"voice.spread", "SPREAD"}, {"voice.slop", "SLOP"}, {"vintage", "VINTAGE"},
             {"chorus.mode", "CHORUS"}, {"part.pan", "PAN"}, {"part.level", "LEVEL"}},
            ValueShow::kAlways, ls, &pages[kPageStereo]);
    modPage(CRect(kDrawer.left + 16, kDrawer.top + 38, kDrawer.right - 16, kDrawer.bottom - 8), pages[kPageMod], 0, "PART", r,
            ValueShow::kAlways, ls);
    arpPage(kDrawer, pages[kPageArp]);
    chordsPage(kDrawer, pages[kPageChords]);
    rangerPage(kDrawer, pages[kPageRanger]);
    showPage(plug->drawerPage);
}

void GnEditor::showPage(int p)
{
    plug->drawerPage = std::clamp(p, 0, kNumPages - 1);
    for (int i = 0; i < kNumPages; i++)
        for (CView* v : pages[(size_t)i]) v->setVisible(i == plug->drawerPage);
    if (getFrameView()) getFrameView()->invalid();
}

void GnEditor::showEnv(int which)
{
    plug->envPage = which;
    for (int e = 0; e < 2; e++)
        for (CView* v : envViews[(size_t)e]) v->setVisible(e == which);
    if (getFrameView()) getFrameView()->invalid();
}

void GnEditor::tick()
{
    Meters& m = plug->meters();
    for (int p = 0; p < kParts; p++) {
        double pk = m.partPeak[(size_t)p].exchange(0.f);
        level[(size_t)p] = std::max(pk, level[(size_t)p] * 0.82);
    }
    double peak = 0;
    for (int c = 0; c < 2; c++) {
        double pk = m.outPeak[(size_t)c].exchange(0.f);
        peak = std::max(peak, pk);
        outLevel[(size_t)c] = std::max(std::min(1.0, std::sqrt(pk)), outLevel[(size_t)c] * 0.85);
    }
    // VU ballistics: -20 dB .. +3 dB (0 dB at 87 %), ~300 ms
    double target = peak > 1e-5 ? std::clamp((20 * std::log10(peak) + 20) / 23, 0.0, 1.0) : 0.0;
    vu += (target - vu) * 0.25;
    uint32_t mi = m.midiIn.load(), cl = m.clips.load();
    if (mi != lastMidi) midiHold = 4, lastMidi = mi;
    if (cl != lastClip) clipHold = 15, lastClip = cl;
    if (midiHold > 0) midiHold--;
    if (clipHold > 0) clipHold--;
    // the lights: each wanders toward its own random brightness, faster the louder its band
    react.update(*plug);
    for (int i = 0; i < kNumBulbs; i++) {
        rng ^= rng << 13, rng ^= rng >> 17, rng ^= rng << 5;
        double band = react.band[kBulbs[i].band];
        if ((rng & 0xFF) < 40 + 120 * band) flickerTo[(size_t)i] = ((rng >> 8) & 0xFFFF) / 65535.0;
        flicker[(size_t)i] += (flickerTo[(size_t)i] - flicker[(size_t)i]) * (0.25 + 0.35 * band);
    }
    for (int k = 0; k < 4; k++) {
        std::string t = "PART " + std::to_string(plug->partOffset() + k + 1);
        if (stripButtons[(size_t)k] && stripButtons[(size_t)k]->text != t) {
            stripButtons[(size_t)k]->text = t;
            dirty(stripButtons[(size_t)k]);
        }
    }
    ++frameCount;
    if (getFrameView()) {
        std::vector<ActionButton*> buttons;
        getFrameView()->getChildViewsOfType<ActionButton>(buttons, true);
        for (ActionButton* b : buttons)
            if (b->poll()) dirty(b);
    }
}

// ---- the synth -------------------------------------------------------------------------------
static IPlugView* createEditor(SynthPlugin* p) { return new GnEditor(p); }

// A new instance opens on NIGHT_GLOW_01 on Part 1 (the reference's preset).
static void initialValues(SynthPlugin* p)
{
    int index = 1;
    for (int i = 0; i < GN_PATCH_COUNT; i++)
        if (std::strcmp(gn_patch_names[i], "NIGHT_GLOW_01") == 0) index = i;
    struct Ctx {
        SynthPlugin* p;
    } c {p};
    gn_patch_values((uint8_t)index,
                    [](void* ctx, const struct gf_param* prm, float plain) {
                        auto* pc = static_cast<Ctx*>(ctx);
                        pc->p->setInitial(kEngine0 + gf_param_edit_id(prm, 0), gf_param_to_norm(prm, plain));
                    },
                    &c);
}

static const SynthInfo kInfo = {
    &gn_engine, "Gnomerheim", "gnomerheim.syx", GN_PATCH_COUNT, gn_patch_names, gn_patch_values, nullptr, nullptr,
    createEditor, initialValues,
    0, nullptr, nullptr, nullptr, nullptr, nullptr, // no sequencer data
    GF_MOD_EX_COUNT, 0, // status_ex: the modulation's meters
};

static FUnknown* createInstance(void*) { return (IAudioProcessor*)new SynthPlugin(&kInfo); }

} // namespace gn

BEGIN_FACTORY_DEF("GoFPSynth", "https://github.com/nathanielBellamy", "mailto:")

DEF_CLASS2(INLINE_UID_FROM_FUID(gn::kUID), PClassInfo::kManyInstances, kVstAudioEffectClass, "Gnomerheim (GoFP)", 0,
           Steinberg::Vst::PlugType::kInstrumentSynth, GN_VERSION_STR, kVstVersionString, gn::createInstance)

END_FACTORY
