// mr_theme.h - the VST3 editor's look: two color themes (Vintage Amber, Ice Blue) and the
// drawing pieces every view shares (plates, wells, knobs, glowing bars, odometer drums).
//
// The theme is a user preference, global to every instance (saved in
// ~/Library/Application Support/midi-ranger/theme), not part of a project. The .uidesc's
// named colors and gradients are overwritten from it when an editor opens or the theme
// changes (applyTheme), and the custom views read theme() when they draw.
#pragma once

#include <cstdint>
#include <functional>

#include "vstgui/lib/cbitmap.h"
#include "vstgui/lib/ccolor.h"
#include "vstgui/lib/cdrawcontext.h"
#include "vstgui/lib/cfont.h"
#include "vstgui/lib/crect.h"

namespace VSTGUI {
class UIDescription;
}

namespace MidiRangerTheme {

using VSTGUI::CColor;

enum ThemeId { kAmber = 0, kIce = 1, kNumThemes };

struct Theme {
    const char* name;      // "Amber" / "Ice" (the switch's labels)
    const char* logo;      // bitmap resource
    CColor back, backHi;   // window: bottom / top of its gradient
    CColor plate, plateHi; // raised panels and their top edge
    CColor well, wellEdge; // recessed areas and their lit lower edge
    CColor screen, screenEdge;
    CColor field, fieldHi; // menus, buttons, tiles (bottom / top)
    CColor frame;          // their outline
    CColor text, dim;
    CColor accent, accentHi; // lit things, and their hot centre
    CColor select, selectText; // the selected part
    CColor knobArc;          // a knob's value ring
    CColor rec, play, mute, solo;
    // The editor's sections, each its own hue within the theme (headings, rules, a faint tint
    // behind each section): easier to find your way than one colour everywhere.
    CColor sec[10];
};
enum { kSections = 10 };

const Theme& theme();
ThemeId themeId();
// Changes the preference (saves it unless `save` is false). Editors notice through
// themeSerial() and rebuild.
void setTheme(ThemeId id, bool save = true);
unsigned themeSerial();
// Writes the theme into an editor's description (named colors and gradients).
void applyTheme(VSTGUI::UIDescription* desc);

// The UI font (Avenir Next Condensed).
VSTGUI::SharedPointer<VSTGUI::CFontDesc> font(double size, bool bold = false);

// ---- drawing pieces -------------------------------------------------------------------
CColor withAlpha(CColor c, double a);
CColor mix(CColor a, CColor b, double t); // a..b
void fillRound(VSTGUI::CDrawContext* ctx, const VSTGUI::CRect& r, double radius, CColor c);
void strokeRound(VSTGUI::CDrawContext* ctx, const VSTGUI::CRect& r, double radius, CColor c, double width = 1);
void gradientRound(VSTGUI::CDrawContext* ctx, const VSTGUI::CRect& r, double radius, CColor top, CColor bottom);
// A raised plate (bevelled) and a recessed well.
void plate(VSTGUI::CDrawContext* ctx, const VSTGUI::CRect& r, double radius = 12);
void well(VSTGUI::CDrawContext* ctx, const VSTGUI::CRect& r, double radius = 8);
// A screen: dark glass in a bezel.
void screen(VSTGUI::CDrawContext* ctx, const VSTGUI::CRect& r);
// A tile / button: lit = accent (or `litColor`).
void tile(VSTGUI::CDrawContext* ctx, const VSTGUI::CRect& r, bool lit, CColor litColor, double radius = 3);
// A bar meter: f in 0..1, lit = glowing.
void meter(VSTGUI::CDrawContext* ctx, const VSTGUI::CRect& r, double f, bool hot);
// A glowing line (several strokes, wide and faint to thin and bright).
void glowLine(VSTGUI::CDrawContext* ctx, VSTGUI::CPoint a, VSTGUI::CPoint b, CColor c, double width);
// A knob, centre c, radius r, value f (0..1); `live` = it edits something.
void knob(VSTGUI::CDrawContext* ctx, VSTGUI::CPoint c, double r, double f, bool live, bool hot);
// Odometer drums: one drum per character of `text` (at least `minDrums`), centred in r.
void drums(VSTGUI::CDrawContext* ctx, const VSTGUI::CRect& r, const char* text, int minDrums);
// The logo, fitted (aspect kept) and centred in r.
void logo(VSTGUI::CDrawContext* ctx, const VSTGUI::CRect& r);

// Static artwork (plates, wells, bezels, the logo) is costly to draw (gradients, glows):
// paint it once into a bitmap, then blit it. `paint` draws in r's coordinates; the
// bitmap is made again when `key` (with the theme and the display's scale) changes.
struct Cache {
    VSTGUI::SharedPointer<VSTGUI::CBitmap> bitmap;
    uint64_t key = 0;
};
void cached(VSTGUI::CDrawContext* ctx, const VSTGUI::CRect& r, Cache& cache, uint64_t key,
            const std::function<void(VSTGUI::CDrawContext*)>& paint);

// FNV-1a, for "what a view shows" signatures: views repaint only when theirs changes.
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

} // namespace MidiRangerTheme
