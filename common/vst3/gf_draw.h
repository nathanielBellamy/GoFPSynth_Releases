//------------------------------------------------------------------------------
// gf_draw.h - Drawing pieces for the family's editors: plates, knobs, faders, LEDs, a 5x7
// dot-matrix LCD font, scope glow. All procedural (no bitmaps but the logo), styled by a Style
// each synth sets once (Fuzz Buck: dark aubergine metal, red glow).
//
// Static artwork is costly (gradients, noise, cracks): paint it once into a bitmap with
// cached(), then blit. Live views repaint only when what they show changes.
//------------------------------------------------------------------------------
#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "vstgui/lib/cbitmap.h"
#include "vstgui/lib/ccolor.h"
#include "vstgui/lib/cdrawcontext.h"
#include "vstgui/lib/cfont.h"
#include "vstgui/lib/crect.h"

namespace gf::draw {

using VSTGUI::CColor;
using VSTGUI::CDrawContext;
using VSTGUI::CPoint;
using VSTGUI::CRect;

struct Style {
    CColor chassis, chassisHi;     // window background (bottom, top)
    CColor plate, plateHi, plateLo; // panels: body, lit edge, shadow edge
    CColor well;                   // recessed areas
    CColor text, title, dim;       // labels, section titles, quiet text
    CColor accent, accentHot, accentDim; // the glow (knob rings, LEDs, faders)
    CColor alt;                    // second trace colour (scope right channel)
    CColor ledGreen, ledAmber;
    CColor lcdBack, lcdOn, lcdOff;
    CColor hazardA, hazardB;
    CColor capTop, capBottom;      // knob caps
    CColor crack;
    const char* font;      // labels
    const char* titleFont; // section titles
    // Optional: a synth's own hardware for the shared widgets (nullptr: the family's default
    // drawing below). Gnomerheim's ribbed knobs, square keys and chrome fader caps.
    void (*knobArt)(CDrawContext*, CPoint c, double r, double value, bool bipolar, int steps, bool hot) = nullptr;
    void (*buttonArt)(CDrawContext*, const CRect& r, bool down, bool lit, CColor litColor) = nullptr;
    void (*faderTrackArt)(CDrawContext*, const CRect& slot) = nullptr;
    void (*faderCapArt)(CDrawContext*, const CRect& cap, bool hot) = nullptr;
};

const Style& style();
void setStyle(const Style& s);

VSTGUI::SharedPointer<VSTGUI::CFontDesc> font(double size, bool bold = true);
VSTGUI::SharedPointer<VSTGUI::CFontDesc> titleFont(double size);

CColor withAlpha(CColor c, double a);
CColor mix(CColor a, CColor b, double t);

VSTGUI::SharedPointer<VSTGUI::CGraphicsPath> roundPath(CDrawContext* ctx, const CRect& r, double radius);
void fillRound(CDrawContext* ctx, const CRect& r, double radius, CColor c);
void strokeRound(CDrawContext* ctx, const CRect& r, double radius, CColor c, double width = 1);
void gradientRound(CDrawContext* ctx, const CRect& r, double radius, CColor top, CColor bottom);
void fillCircle(CDrawContext* ctx, CPoint c, double r, CColor col);
void radialGlow(CDrawContext* ctx, CPoint c, double r, CColor col);

// Text, centred / aligned in r (VSTGUI's alignment), optional soft glow.
void text(CDrawContext* ctx, const CRect& r, const std::string& s, double size, CColor c, int align = 1 /*centre*/,
          bool bold = true);
void titleText(CDrawContext* ctx, const CRect& r, const std::string& s, double size);

// The window: dark metal with grain. Plates: bevelled grungy panels with screws.
void chassis(CDrawContext* ctx, const CRect& r);
void plate(CDrawContext* ctx, const CRect& r, uint32_t seed, bool screws = true, int cracks = 2);
void well(CDrawContext* ctx, const CRect& r, double radius = 6);
void screw(CDrawContext* ctx, CPoint c, double r, double angle);
void cracks(CDrawContext* ctx, const CRect& r, uint32_t seed, int count);
void grain(CDrawContext* ctx, const CRect& r, double alpha); // tiled noise texture
void hazard(CDrawContext* ctx, const CRect& r);
void grille(CDrawContext* ctx, const CRect& r);
void separator(CDrawContext* ctx, CPoint a, CPoint b);

// Controls.
void led(CDrawContext* ctx, CPoint c, double r, CColor col, double level /*0..1*/);
// value 0..1; bipolar: the arc starts at 12 o'clock; steps > 0: tick dots at the steps.
void knob(CDrawContext* ctx, CPoint c, double r, double value, bool bipolar, int steps, bool hot);
void faderTrack(CDrawContext* ctx, const CRect& slot);
void faderCap(CDrawContext* ctx, const CRect& cap, bool hot);
// A ladder of LED segments, bottom up; lit = 0..1 of them. `red` lights the top ones hotter.
void ledLadder(CDrawContext* ctx, const CRect& r, int segments, double lit, bool scaleHot = true);
void button(CDrawContext* ctx, const CRect& r, bool down, bool lit, CColor litColor);
void glowLine(CDrawContext* ctx, CPoint a, CPoint b, CColor c, double width);

// The LCD: 5x7 dot-matrix characters, `dot` px a dot (plus a gap). Unlit dots show faintly.
double lcdCharWidth(double dot);
void lcdText(CDrawContext* ctx, CPoint at, const std::string& s, double dot, CColor on, bool offDots = true);
void lcdScreen(CDrawContext* ctx, const CRect& r);

// Paint once into a bitmap; repaint when `key` (or the display scale) changes.
struct Cache {
    VSTGUI::SharedPointer<VSTGUI::CBitmap> bitmap;
    uint64_t key = 0;
};
void cached(CDrawContext* ctx, const CRect& r, Cache& cache, uint64_t key, const std::function<void(CDrawContext*)>& paint);

inline uint64_t hashBytes(const void* data, size_t n, uint64_t h = 1469598103934665603ull)
{
    const unsigned char* p = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}
template <typename T> uint64_t hashOf(const T& v, uint64_t h = 1469598103934665603ull)
{
    return hashBytes(&v, sizeof v, h);
}

// A bundled PNG (resource), drawn fitted into r (aspect kept). 2x artwork for Retina.
void bitmapFit(CDrawContext* ctx, const CRect& r, const char* resource, double alpha = 1.0);

} // namespace gf::draw
