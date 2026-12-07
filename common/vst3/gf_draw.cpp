// gf_draw.cpp - see gf_draw.h.
#include "gf_draw.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <string>

#include "vstgui/lib/cgradient.h"
#include "vstgui/lib/cgraphicspath.h"
#include "vstgui/lib/cgraphicstransform.h"
#include "vstgui/lib/coffscreencontext.h"
#include "vstgui/lib/platform/iplatformbitmap.h"

namespace gf::draw {

using namespace VSTGUI;

static Style g_style;

const Style& style() { return g_style; }
void setStyle(const Style& s) { g_style = s; }

SharedPointer<CFontDesc> font(double size, bool bold)
{
    return makeOwned<CFontDesc>(g_style.font ? g_style.font : "Avenir Next Condensed", size,
                                bold ? kBoldFace : kNormalFace);
}

SharedPointer<CFontDesc> titleFont(double size)
{
    return makeOwned<CFontDesc>(g_style.titleFont ? g_style.titleFont : "Avenir Next Condensed", size, kBoldFace);
}

CColor withAlpha(CColor c, double a)
{
    c.alpha = (uint8_t)std::clamp(a * 255.0, 0.0, 255.0);
    return c;
}

CColor mix(CColor a, CColor b, double t)
{
    auto m = [t](uint8_t x, uint8_t y) { return (uint8_t)std::lround(x + (y - x) * t); };
    return CColor(m(a.red, b.red), m(a.green, b.green), m(a.blue, b.blue), m(a.alpha, b.alpha));
}

static uint32_t rng(uint32_t& s)
{
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
}
static double rnd(uint32_t& s) { return (rng(s) >> 8) / 16777216.0; }

SharedPointer<CGraphicsPath> roundPath(CDrawContext* ctx, const CRect& r, double radius)
{
    auto p = owned(ctx->createGraphicsPath());
    if (p) p->addRoundRect(r, radius);
    return p;
}

void fillRound(CDrawContext* ctx, const CRect& r, double radius, CColor c)
{
    if (auto p = roundPath(ctx, r, radius)) {
        ctx->setFillColor(c);
        ctx->drawGraphicsPath(p, CDrawContext::kPathFilled);
    }
}

void strokeRound(CDrawContext* ctx, const CRect& r, double radius, CColor c, double width)
{
    if (auto p = roundPath(ctx, r, radius)) {
        ctx->setFrameColor(c);
        ctx->setLineWidth(width);
        ctx->setLineStyle(kLineSolid);
        ctx->drawGraphicsPath(p, CDrawContext::kPathStroked);
    }
}

void gradientRound(CDrawContext* ctx, const CRect& r, double radius, CColor top, CColor bottom)
{
    auto p = roundPath(ctx, r, radius);
    auto g = owned(CGradient::create(0, 1, top, bottom));
    if (p && g) ctx->fillLinearGradient(p, *g, r.getTopLeft(), r.getBottomLeft());
}

void fillCircle(CDrawContext* ctx, CPoint c, double r, CColor col)
{
    auto p = owned(ctx->createGraphicsPath());
    if (!p) return;
    p->addEllipse(CRect(c.x - r, c.y - r, c.x + r, c.y + r));
    ctx->setFillColor(col);
    ctx->drawGraphicsPath(p, CDrawContext::kPathFilled);
}

void radialGlow(CDrawContext* ctx, CPoint c, double r, CColor col)
{
    auto p = owned(ctx->createGraphicsPath());
    if (!p) return;
    p->addEllipse(CRect(c.x - r, c.y - r, c.x + r, c.y + r));
    auto g = owned(CGradient::create(0, 1, col, withAlpha(col, 0)));
    if (g) ctx->fillRadialGradient(p, *g, c, r);
}

void text(CDrawContext* ctx, const CRect& r, const std::string& s, double size, CColor c, int align, bool bold)
{
    ctx->setFont(font(size, bold));
    ctx->setFontColor(c);
    ctx->drawString(s.c_str(), r, align == 0 ? kLeftText : align == 2 ? kRightText : kCenterText, true);
}

void titleText(CDrawContext* ctx, const CRect& r, const std::string& s, double size)
{
    ctx->setFont(titleFont(size));
    ctx->setFontColor(withAlpha(CColor(0, 0, 0), 0.7)); // engraved: dark shadow below
    CRect sh = r;
    sh.offset(0, 1.5);
    ctx->drawString(s.c_str(), sh, kCenterText, true);
    ctx->setFontColor(g_style.title);
    ctx->drawString(s.c_str(), r, kCenterText, true);
}

// ---- texture -------------------------------------------------------------------------------
static SharedPointer<CBitmap> grainBitmap()
{
    static SharedPointer<CBitmap> b;
    if (b) return b;
    const int N = 512; // drawn as 256 pt at 2x
    b = makeOwned<CBitmap>(CPoint(N, N));
    auto acc = owned(CBitmapPixelAccess::create(b));
    if (!acc) return b;
    uint32_t s = 0x1234567;
    // value noise at a few scales, tileable (wraps), for blotches; plus fine speckle
    auto lattice = [](int x, int y, int period, uint32_t seed) {
        x = ((x % period) + period) % period;
        y = ((y % period) + period) % period;
        uint32_t h = (uint32_t)(x * 374761393 + y * 668265263) ^ seed;
        h = (h ^ (h >> 13)) * 1274126177u;
        return ((h ^ (h >> 16)) & 0xFFFF) / 65535.0;
    };
    auto value = [&](double x, double y, int period, uint32_t seed) {
        int x0 = (int)std::floor(x), y0 = (int)std::floor(y);
        double fx = x - x0, fy = y - y0;
        fx = fx * fx * (3 - 2 * fx), fy = fy * fy * (3 - 2 * fy);
        double a = lattice(x0, y0, period, seed), bb = lattice(x0 + 1, y0, period, seed),
               c = lattice(x0, y0 + 1, period, seed), d = lattice(x0 + 1, y0 + 1, period, seed);
        return (a + (bb - a) * fx) * (1 - fy) + (c + (d - c) * fx) * fy;
    };
    for (int y = 0; y < N; y++) {
        for (int x = 0; x < N; x++) {
            double v = 0.35 * value(x / 64.0, y / 64.0, N / 64, 11) + 0.25 * value(x / 16.0, y / 16.0, N / 16, 23) +
                       0.4 * value(x / 3.0, y / 3.0, N / 4, 37);
            double speck = rnd(s);
            double l = (v - 0.5) * 1.1 + (speck - 0.5) * 1.1;
            // light and dark both: alpha carries the strength
            bool light = l > 0;
            double a = std::min(1.0, std::fabs(l));
            if (speck > 0.995) light = true, a = 1; // rare bright flecks
            uint8_t c = light ? 255 : 0;
            acc->setPosition((uint32_t)x, (uint32_t)y);
            acc->setColor(CColor(c, c, c, (uint8_t)(a * 255)));
        }
    }
    acc = nullptr;
    if (auto pb = b->getPlatformBitmap()) pb->setScaleFactor(2.0);
    return b;
}

void grain(CDrawContext* ctx, const CRect& r, double alpha)
{
    auto b = grainBitmap();
    if (!b) return;
    double tw = b->getWidth(), th = b->getHeight();
    ctx->saveGlobalState();
    CRect clip = r;
    ctx->setClipRect(clip);
    for (double y = std::floor(r.top / th) * th; y < r.bottom; y += th) {
        for (double x = std::floor(r.left / tw) * tw; x < r.right; x += tw)
            ctx->drawBitmap(b, CRect(x, y, x + tw, y + th), CPoint(0, 0), (float)alpha);
    }
    ctx->restoreGlobalState();
}

void chassis(CDrawContext* ctx, const CRect& r)
{
    auto g = owned(CGradient::create(0, 1, g_style.chassisHi, g_style.chassis));
    auto p = owned(ctx->createGraphicsPath());
    if (p && g) {
        p->addRect(r);
        ctx->fillLinearGradient(p, *g, r.getTopLeft(), r.getBottomLeft());
    }
    grain(ctx, r, 0.10);
}

void screw(CDrawContext* ctx, CPoint c, double r, double angle)
{
    fillCircle(ctx, CPoint(c.x, c.y + 1), r + 1, withAlpha(CColor(0, 0, 0), 0.55)); // shadow
    auto p = owned(ctx->createGraphicsPath());
    if (p) {
        p->addEllipse(CRect(c.x - r, c.y - r, c.x + r, c.y + r));
        auto g = owned(CGradient::create(0, 1, mix(g_style.plateHi, CColor(255, 255, 255), 0.15),
                                         mix(g_style.plateLo, CColor(0, 0, 0), 0.3)));
        if (g) ctx->fillLinearGradient(p, *g, CPoint(c.x, c.y - r), CPoint(c.x, c.y + r));
    }
    ctx->setLineWidth(std::max(1.2, r * 0.28));
    ctx->setFrameColor(withAlpha(CColor(10, 4, 12), 0.85));
    for (int k = 0; k < 2; k++) {
        double a = angle + k * M_PI / 2;
        ctx->drawLine(CPoint(c.x - std::cos(a) * r * 0.65, c.y - std::sin(a) * r * 0.65),
                      CPoint(c.x + std::cos(a) * r * 0.65, c.y + std::sin(a) * r * 0.65));
    }
}

void cracks(CDrawContext* ctx, const CRect& r, uint32_t seed, int count)
{
    uint32_t s = seed * 2654435761u + 1;
    ctx->saveGlobalState();
    CRect clip = r;
    ctx->setClipRect(clip);
    for (int c = 0; c < count; c++) {
        // start on an edge, head inwards
        int edge = (int)(rng(s) % 4);
        CPoint p = edge == 0 ? CPoint(r.left + rnd(s) * r.getWidth(), r.top)
                 : edge == 1 ? CPoint(r.right, r.top + rnd(s) * r.getHeight())
                 : edge == 2 ? CPoint(r.left + rnd(s) * r.getWidth(), r.bottom)
                             : CPoint(r.left, r.top + rnd(s) * r.getHeight());
        double dir = edge == 0 ? M_PI / 2 : edge == 1 ? M_PI : edge == 2 ? -M_PI / 2 : 0;
        dir += (rnd(s) - 0.5) * 1.2;
        double len = std::min(r.getWidth(), r.getHeight()) * (0.25 + rnd(s) * 0.5);
        struct Seg {
            CPoint a, b;
            double w;
        };
        std::vector<Seg> segs;
        std::function<void(CPoint, double, double, double, int)> walk = [&](CPoint at, double d, double left, double w,
                                                                             int depth) {
            while (left > 0) {
                double step = 5 + rnd(s) * 12;
                d += (rnd(s) - 0.5) * 0.9;
                CPoint nx(at.x + std::cos(d) * step, at.y + std::sin(d) * step);
                segs.push_back({at, nx, w});
                at = nx;
                left -= step;
                w = std::max(0.6, w * 0.96);
                if (depth < 2 && rnd(s) < 0.12) walk(at, d + (rnd(s) < 0.5 ? -1 : 1) * (0.5 + rnd(s) * 0.7), left * 0.5,
                                                    w * 0.7, depth + 1);
            }
        };
        walk(p, dir, len, 1.8, 0);
        ctx->setLineStyle(CLineStyle(CLineStyle::kLineCapRound, CLineStyle::kLineJoinRound));
        for (const Seg& sg : segs) { // light edge (the broken paint catches light), then the dark crack
            ctx->setLineWidth(sg.w + 0.8);
            ctx->setFrameColor(withAlpha(g_style.plateHi, 0.22));
            ctx->drawLine(CPoint(sg.a.x + 0.8, sg.a.y + 0.8), CPoint(sg.b.x + 0.8, sg.b.y + 0.8));
        }
        for (const Seg& sg : segs) {
            ctx->setLineWidth(sg.w);
            ctx->setFrameColor(g_style.crack);
            ctx->drawLine(sg.a, sg.b);
        }
    }
    ctx->restoreGlobalState();
}

void plate(CDrawContext* ctx, const CRect& r, uint32_t seed, bool screws, int crackCount)
{
    const double rad = 8;
    CRect shadow = r;
    shadow.offset(0, 3);
    fillRound(ctx, CRect(shadow).inset(-2, -2), rad + 2, withAlpha(CColor(0, 0, 0), 0.5));
    gradientRound(ctx, r, rad, mix(g_style.plate, g_style.plateHi, 0.22), mix(g_style.plate, g_style.plateLo, 0.35));
    ctx->saveGlobalState();
    CRect clip = CRect(r).inset(2, 2);
    ctx->setClipRect(clip);
    grain(ctx, r, 0.11);
    ctx->restoreGlobalState();
    if (crackCount > 0) cracks(ctx, CRect(r).inset(3, 3), seed, crackCount);
    strokeRound(ctx, CRect(r).inset(0.5, 0.5), rad, withAlpha(g_style.plateHi, 0.75), 1);
    strokeRound(ctx, CRect(r).inset(1.5, 1.5), rad - 1, withAlpha(CColor(0, 0, 0), 0.4), 1);
    if (screws) {
        uint32_t s = seed + 77;
        double in = 13;
        CPoint at[4] = {CPoint(r.left + in, r.top + in), CPoint(r.right - in, r.top + in),
                        CPoint(r.left + in, r.bottom - in), CPoint(r.right - in, r.bottom - in)};
        for (CPoint c : at) screw(ctx, c, 5.5, rnd(s) * M_PI);
    }
}

void well(CDrawContext* ctx, const CRect& r, double radius)
{
    gradientRound(ctx, r, radius, mix(g_style.well, CColor(0, 0, 0), 0.45), g_style.well);
    strokeRound(ctx, CRect(r).inset(0.5, 0.5), radius, withAlpha(g_style.plateHi, 0.35));
    if (auto p = roundPath(ctx, CRect(r.left + 1, r.top + 1, r.right - 1, r.top + 8), radius - 1)) {
        auto g = owned(CGradient::create(0, 1, withAlpha(CColor(0, 0, 0), 0.55), withAlpha(CColor(0, 0, 0), 0)));
        ctx->fillLinearGradient(p, *g, CPoint(r.left, r.top + 1), CPoint(r.left, r.top + 8));
    }
}

void hazard(CDrawContext* ctx, const CRect& r)
{
    ctx->saveGlobalState();
    CRect clip = r;
    ctx->setClipRect(clip);
    fillRound(ctx, r, 2, g_style.hazardB);
    auto p = owned(ctx->createGraphicsPath());
    if (p) {
        double w = r.getHeight() * 0.9;
        for (double x = r.left - r.getHeight(); x < r.right + r.getHeight(); x += w * 2) {
            p->beginSubpath(CPoint(x, r.bottom));
            p->addLine(CPoint(x + w, r.bottom));
            p->addLine(CPoint(x + w + r.getHeight(), r.top));
            p->addLine(CPoint(x + r.getHeight(), r.top));
            p->closeSubpath();
        }
        ctx->setFillColor(g_style.hazardA);
        ctx->drawGraphicsPath(p, CDrawContext::kPathFilled);
    }
    grain(ctx, r, 0.45); // worn paint
    ctx->restoreGlobalState();
    strokeRound(ctx, r, 2, withAlpha(CColor(0, 0, 0), 0.6));
}

void grille(CDrawContext* ctx, const CRect& r)
{
    well(ctx, r, 6);
    ctx->saveGlobalState();
    CRect clip = CRect(r).inset(3, 3);
    ctx->setClipRect(clip);
    double s = 13;
    ctx->setLineStyle(kLineSolid);
    for (int pass = 0; pass < 2; pass++) {
        ctx->setLineWidth(pass ? 1.6 : 3.2);
        ctx->setFrameColor(pass ? mix(g_style.plateHi, g_style.plate, 0.35) : withAlpha(CColor(0, 0, 0), 0.7));
        for (double x = r.left - r.getHeight(); x < r.right + r.getHeight(); x += s) {
            ctx->drawLine(CPoint(x, r.top), CPoint(x + r.getHeight(), r.bottom));
            ctx->drawLine(CPoint(x, r.bottom), CPoint(x + r.getHeight(), r.top));
        }
    }
    ctx->restoreGlobalState();
}

void separator(CDrawContext* ctx, CPoint a, CPoint b)
{
    ctx->setLineWidth(1);
    ctx->setFrameColor(withAlpha(CColor(0, 0, 0), 0.6));
    ctx->drawLine(a, b);
    ctx->setFrameColor(withAlpha(g_style.plateHi, 0.4));
    ctx->drawLine(CPoint(a.x, a.y + 1), CPoint(b.x, b.y + 1));
}

// ---- controls ------------------------------------------------------------------------------
void led(CDrawContext* ctx, CPoint c, double r, CColor col, double level)
{
    level = std::clamp(level, 0.0, 1.0);
    fillCircle(ctx, c, r + 1.5, withAlpha(CColor(0, 0, 0), 0.6)); // bezel
    if (level > 0.02) radialGlow(ctx, c, r * 3.2, withAlpha(col, 0.45 * level));
    CColor body = mix(mix(col, CColor(0, 0, 0), 0.78), col, level);
    fillCircle(ctx, c, r, body);
    fillCircle(ctx, CPoint(c.x - r * 0.3, c.y - r * 0.3), r * 0.38,
               withAlpha(CColor(255, 255, 255), 0.18 + 0.5 * level)); // lens highlight
}

void glowLine(CDrawContext* ctx, CPoint a, CPoint b, CColor c, double width)
{
    ctx->setLineStyle(CLineStyle(CLineStyle::kLineCapRound));
    const double w[] = {width * 3.4, width * 2.0, width};
    const double al[] = {0.12, 0.28, 1.0};
    for (int i = 0; i < 3; i++) {
        ctx->setFrameColor(withAlpha(c, al[i] * c.alpha / 255.0));
        ctx->setLineWidth(w[i]);
        ctx->drawLine(a, b);
    }
}

static SharedPointer<CGraphicsPath> arcPath(CDrawContext* ctx, CPoint c, double r, double from, double to)
{
    auto p = owned(ctx->createGraphicsPath());
    if (!p) return p;
    if (to < from) std::swap(from, to);
    if (to - from < 0.01) to = from + 0.01;
    p->addArc(CRect(c.x - r, c.y - r, c.x + r, c.y + r), from, to, true);
    return p;
}

static void strokeArc(CDrawContext* ctx, CPoint c, double r, double from, double to, CColor col, double w)
{
    if (auto p = arcPath(ctx, c, r, from, to)) {
        ctx->setLineStyle(CLineStyle(CLineStyle::kLineCapRound));
        ctx->setLineWidth(w);
        ctx->setFrameColor(col);
        ctx->drawGraphicsPath(p, CDrawContext::kPathStroked);
    }
}

void knob(CDrawContext* ctx, CPoint c, double r, double value, bool bipolar, int steps, bool hot)
{
    if (g_style.knobArt) return g_style.knobArt(ctx, c, r, value, bipolar, steps, hot);
    const Style& S = g_style;
    value = std::clamp(value, 0.0, 1.0);
    double a0 = 135, a1 = 405, av = a0 + 270 * value;
    double ringR = r * 0.94, capR = r * 0.70;
    if (hot) radialGlow(ctx, c, r * 1.5, withAlpha(S.accent, 0.22));
    // tick dots around
    int ticks = steps > 0 && steps <= 16 ? steps + 1 : 21;
    for (int i = 0; i < ticks; i++) {
        double a = (a0 + 270.0 * i / (ticks - 1)) * M_PI / 180;
        CPoint p(c.x + std::cos(a) * (r * 1.13), c.y + std::sin(a) * (r * 1.13));
        bool on = bipolar ? ((i / (double)(ticks - 1) - 0.5) * (value - 0.5) > 0 &&
                             std::fabs(i / (double)(ticks - 1) - 0.5) <= std::fabs(value - 0.5) + 1e-6)
                          : i / (double)(ticks - 1) <= value + 1e-6;
        fillCircle(ctx, p, steps > 0 ? 1.5 : 1.1, on ? withAlpha(S.accent, 0.95) : withAlpha(S.accentDim, 0.9));
    }
    // track, then the lit arc with glow
    strokeArc(ctx, c, ringR, a0, a1, withAlpha(CColor(0, 0, 0), 0.75), r * 0.2);
    strokeArc(ctx, c, ringR, a0, a1, withAlpha(S.accentDim, 0.85), r * 0.1);
    double from = bipolar ? 270 : a0;
    if (std::fabs(av - from) > 0.5) {
        strokeArc(ctx, c, ringR, from, av, withAlpha(S.accent, 0.18), r * 0.36);
        strokeArc(ctx, c, ringR, from, av, withAlpha(S.accent, 0.35), r * 0.22);
        strokeArc(ctx, c, ringR, from, av, S.accent, r * 0.11);
        strokeArc(ctx, c, ringR, from, av, withAlpha(S.accentHot, 0.8), r * 0.04);
    }
    // the cap
    fillCircle(ctx, CPoint(c.x, c.y + 2), capR + 1, withAlpha(CColor(0, 0, 0), 0.6));
    auto p = owned(ctx->createGraphicsPath());
    if (p) {
        p->addEllipse(CRect(c.x - capR, c.y - capR, c.x + capR, c.y + capR));
        auto g = owned(CGradient::create(0, 1, S.capTop, S.capBottom));
        if (g) ctx->fillLinearGradient(p, *g, CPoint(c.x, c.y - capR), CPoint(c.x, c.y + capR));
        ctx->setLineWidth(1);
        ctx->setFrameColor(withAlpha(CColor(255, 255, 255), 0.12));
        ctx->drawGraphicsPath(p, CDrawContext::kPathStroked);
    }
    // knurled rim highlight (top) and a soft top sheen
    strokeArc(ctx, c, capR - 1.5, 200, 340, withAlpha(CColor(255, 255, 255), 0.10), 2);
    radialGlow(ctx, CPoint(c.x - capR * 0.25, c.y - capR * 0.35), capR * 0.7, withAlpha(CColor(255, 255, 255), 0.06));
    // the pointer
    double ar = av * M_PI / 180;
    CPoint p0(c.x + std::cos(ar) * capR * 0.25, c.y + std::sin(ar) * capR * 0.25);
    CPoint p1(c.x + std::cos(ar) * capR * 0.92, c.y + std::sin(ar) * capR * 0.92);
    glowLine(ctx, p0, p1, withAlpha(S.accent, 0.9), std::max(1.6, r * 0.08));
    ctx->setLineWidth(std::max(1.0, r * 0.035));
    ctx->setFrameColor(S.accentHot);
    ctx->drawLine(p0, p1);
}

void faderTrack(CDrawContext* ctx, const CRect& slot)
{
    if (g_style.faderTrackArt) return g_style.faderTrackArt(ctx, slot);
    fillRound(ctx, CRect(slot).inset(-3, -3), 5, withAlpha(CColor(0, 0, 0), 0.35));
    gradientRound(ctx, slot, slot.getWidth() / 2, CColor(4, 2, 6), CColor(20, 12, 24));
    strokeRound(ctx, CRect(slot).inset(0.5, 0.5), slot.getWidth() / 2, withAlpha(g_style.plateHi, 0.35));
}

void faderCap(CDrawContext* ctx, const CRect& cap, bool hot)
{
    if (g_style.faderCapArt) return g_style.faderCapArt(ctx, cap, hot);
    const Style& S = g_style;
    CRect sh = cap;
    sh.offset(0, 3);
    fillRound(ctx, sh, 4, withAlpha(CColor(0, 0, 0), 0.65));
    gradientRound(ctx, cap, 4, mix(S.capTop, CColor(255, 255, 255), 0.18), S.capBottom);
    strokeRound(ctx, CRect(cap).inset(0.5, 0.5), 4, withAlpha(CColor(0, 0, 0), 0.8));
    // grooves
    ctx->setLineWidth(1);
    for (int i = 1; i <= 4; i++) {
        double y = cap.top + cap.getHeight() * i / 5.0;
        if (i == 2 || i == 3) continue;
        ctx->setFrameColor(withAlpha(CColor(0, 0, 0), 0.6));
        ctx->drawLine(CPoint(cap.left + 3, y), CPoint(cap.right - 3, y));
        ctx->setFrameColor(withAlpha(CColor(255, 255, 255), 0.12));
        ctx->drawLine(CPoint(cap.left + 3, y + 1), CPoint(cap.right - 3, y + 1));
    }
    double y = cap.getCenter().y;
    glowLine(ctx, CPoint(cap.left + 4, y), CPoint(cap.right - 4, y), hot ? S.accentHot : S.accent, 2);
}

void ledLadder(CDrawContext* ctx, const CRect& r, int segments, double lit, bool scaleHot)
{
    const Style& S = g_style;
    double gap = 2, h = (r.getHeight() - gap * (segments - 1)) / segments;
    int on = (int)std::lround(std::clamp(lit, 0.0, 1.0) * segments);
    for (int i = 0; i < segments; i++) {
        double y1 = r.bottom - i * (h + gap), y0 = y1 - h;
        CRect seg(r.left, y0, r.right, y1);
        bool isOn = i < on;
        CColor c = scaleHot && i >= segments - 2 ? S.accentHot : S.accent;
        if (isOn) {
            fillRound(ctx, CRect(seg).inset(-1.5, -1.5), 2.5, withAlpha(c, 0.25));
            fillRound(ctx, seg, 1.5, c);
        } else {
            fillRound(ctx, seg, 1.5, withAlpha(S.accentDim, 0.55));
        }
    }
}

void button(CDrawContext* ctx, const CRect& r, bool down, bool lit, CColor litColor)
{
    if (g_style.buttonArt) return g_style.buttonArt(ctx, r, down, lit, litColor);
    const Style& S = g_style;
    CRect sh = r;
    sh.offset(0, down ? 1 : 3);
    fillRound(ctx, CRect(sh).inset(-1, -1), 5, withAlpha(CColor(0, 0, 0), 0.65));
    CRect body = r;
    if (down) body.offset(0, 1.5);
    if (lit) {
        fillRound(ctx, CRect(body).inset(-4, -4), 8, withAlpha(litColor, 0.22));
        gradientRound(ctx, body, 4, mix(litColor, CColor(255, 255, 255), 0.25), mix(litColor, CColor(0, 0, 0), 0.25));
    } else {
        gradientRound(ctx, body, 4, mix(S.capTop, S.plateHi, 0.25), S.capBottom);
    }
    strokeRound(ctx, CRect(body).inset(0.5, 0.5), 4, withAlpha(CColor(0, 0, 0), 0.85));
    ctx->setLineWidth(1);
    ctx->setFrameColor(withAlpha(CColor(255, 255, 255), lit ? 0.35 : 0.12));
    ctx->drawLine(CPoint(body.left + 4, body.top + 1.5), CPoint(body.right - 4, body.top + 1.5));
}

// ---- the LCD -----------------------------------------------------------------------------
struct Glyph {
    char c;
    uint8_t rows[7];
};
static const Glyph k_font[] = {
    {' ', {0, 0, 0, 0, 0, 0, 0}},
    {'0', {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}}, {'1', {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {'2', {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}}, {'3', {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E}},
    {'4', {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}}, {'5', {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}},
    {'6', {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}}, {'7', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},
    {'8', {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}}, {'9', {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}},
    {'A', {0x0E, 0x11, 0x11, 0x11, 0x1F, 0x11, 0x11}}, {'B', {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}},
    {'C', {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}}, {'D', {0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C}},
    {'E', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}}, {'F', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}},
    {'G', {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}}, {'H', {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
    {'I', {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}}, {'J', {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C}},
    {'K', {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}}, {'L', {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}},
    {'M', {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}}, {'N', {0x11, 0x11, 0x19, 0x15, 0x13, 0x11, 0x11}},
    {'O', {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}}, {'P', {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}},
    {'Q', {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}}, {'R', {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}},
    {'S', {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}}, {'T', {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
    {'U', {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}}, {'V', {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}},
    {'W', {0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A}}, {'X', {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}},
    {'Y', {0x11, 0x11, 0x11, 0x0A, 0x04, 0x04, 0x04}}, {'Z', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}},
    {'a', {0, 0, 0x0E, 0x01, 0x0F, 0x11, 0x0F}},       {'b', {0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x1E}},
    {'c', {0, 0, 0x0E, 0x10, 0x10, 0x11, 0x0E}},       {'d', {0x01, 0x01, 0x0D, 0x13, 0x11, 0x11, 0x0F}},
    {'e', {0, 0, 0x0E, 0x11, 0x1F, 0x10, 0x0E}},       {'f', {0x06, 0x09, 0x08, 0x1C, 0x08, 0x08, 0x08}},
    {'g', {0, 0x0F, 0x11, 0x11, 0x0F, 0x01, 0x0E}},    {'h', {0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x11}},
    {'i', {0x04, 0, 0x0C, 0x04, 0x04, 0x04, 0x0E}},    {'j', {0x02, 0, 0x06, 0x02, 0x02, 0x12, 0x0C}},
    {'k', {0x10, 0x10, 0x12, 0x14, 0x18, 0x14, 0x12}}, {'l', {0x0C, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {'m', {0, 0, 0x1A, 0x15, 0x15, 0x11, 0x11}},       {'n', {0, 0, 0x16, 0x19, 0x11, 0x11, 0x11}},
    {'o', {0, 0, 0x0E, 0x11, 0x11, 0x11, 0x0E}},       {'p', {0, 0, 0x1E, 0x11, 0x1E, 0x10, 0x10}},
    {'q', {0, 0, 0x0D, 0x13, 0x0F, 0x01, 0x01}},       {'r', {0, 0, 0x16, 0x19, 0x10, 0x10, 0x10}},
    {'s', {0, 0, 0x0E, 0x10, 0x0E, 0x01, 0x1E}},       {'t', {0x08, 0x08, 0x1C, 0x08, 0x08, 0x09, 0x06}},
    {'u', {0, 0, 0x11, 0x11, 0x11, 0x13, 0x0D}},       {'v', {0, 0, 0x11, 0x11, 0x11, 0x0A, 0x04}},
    {'w', {0, 0, 0x11, 0x11, 0x15, 0x15, 0x0A}},       {'x', {0, 0, 0x11, 0x0A, 0x04, 0x0A, 0x11}},
    {'y', {0, 0, 0x11, 0x11, 0x0F, 0x01, 0x0E}},       {'z', {0, 0, 0x1F, 0x02, 0x04, 0x08, 0x1F}},
    {'_', {0, 0, 0, 0, 0, 0, 0x1F}},                   {'-', {0, 0, 0, 0x1F, 0, 0, 0}},
    {':', {0, 0x0C, 0x0C, 0, 0x0C, 0x0C, 0}},          {'/', {0, 0x01, 0x02, 0x04, 0x08, 0x10, 0}},
    {'.', {0, 0, 0, 0, 0, 0x0C, 0x0C}},                {'+', {0, 0x04, 0x04, 0x1F, 0x04, 0x04, 0}},
    {'#', {0x0A, 0x0A, 0x1F, 0x0A, 0x1F, 0x0A, 0x0A}}, {'%', {0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03}},
    {'<', {0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02}}, {'>', {0x08, 0x04, 0x02, 0x01, 0x02, 0x04, 0x08}},
    {'(', {0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02}}, {')', {0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08}},
    {'[', {0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E}}, {']', {0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E}},
    {'=', {0, 0, 0x1F, 0, 0x1F, 0, 0}},                {'!', {0x04, 0x04, 0x04, 0x04, 0x04, 0, 0x04}},
    {'?', {0x0E, 0x11, 0x01, 0x02, 0x04, 0, 0x04}},    {'*', {0, 0x04, 0x15, 0x0E, 0x15, 0x04, 0}},
    {',', {0, 0, 0, 0, 0x0C, 0x04, 0x08}},             {'&', {0x0C, 0x12, 0x14, 0x08, 0x15, 0x12, 0x0D}},
    {'\'', {0x0C, 0x04, 0x08, 0, 0, 0, 0}},            {'|', {0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
    {'^', {0x04, 0x0E, 0x15, 0x04, 0x04, 0x04, 0x04}}, {'~', {0, 0, 0x08, 0x15, 0x02, 0, 0}},
};

static const uint8_t* glyph(char c)
{
    static std::map<char, const uint8_t*> m;
    if (m.empty())
        for (const Glyph& g : k_font) m[g.c] = g.rows;
    auto it = m.find(c);
    if (it != m.end()) return it->second;
    it = m.find((char)std::toupper((unsigned char)c));
    return it != m.end() ? it->second : m['?'];
}

double lcdCharWidth(double dot) { return dot * 6; }

// Characters of a UTF-8 string, with a few symbols mapped to the font ("↑" -> '^').
static std::string lcdChars(const std::string& s)
{
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80) out += (char)c;
        else if (c == 0xE2 && i + 2 < s.size() && (unsigned char)s[i + 1] == 0x86 && (unsigned char)s[i + 2] == 0x91) {
            out += '^';
            i += 2;
        } else if ((c & 0xE0) == 0xC0) {
            out += '?';
            i += 1;
        } else if ((c & 0xF0) == 0xE0) {
            out += '?';
            i += 2;
        }
    }
    return out;
}

void lcdText(CDrawContext* ctx, CPoint at, const std::string& str, double dot, CColor on, bool offDots)
{
    std::string s = lcdChars(str);
    double d = dot * 0.82;
    auto lit = owned(ctx->createGraphicsPath()), glow = owned(ctx->createGraphicsPath()),
         off = owned(ctx->createGraphicsPath());
    if (!lit || !glow || !off) return;
    for (size_t i = 0; i < s.size(); i++) {
        const uint8_t* g = glyph(s[i]);
        double x0 = at.x + i * lcdCharWidth(dot);
        for (int row = 0; row < 7; row++) {
            for (int col = 0; col < 5; col++) {
                CRect r(x0 + col * dot, at.y + row * dot, x0 + col * dot + d, at.y + row * dot + d);
                if (g[row] & (0x10 >> col)) {
                    lit->addRect(r);
                    glow->addRect(CRect(r).inset(-dot * 0.35, -dot * 0.35));
                } else if (offDots) {
                    off->addRect(r);
                }
            }
        }
    }
    if (offDots) {
        ctx->setFillColor(g_style.lcdOff);
        ctx->drawGraphicsPath(off, CDrawContext::kPathFilled);
    }
    ctx->setFillColor(withAlpha(on, 0.22));
    ctx->drawGraphicsPath(glow, CDrawContext::kPathFilled);
    ctx->setFillColor(on);
    ctx->drawGraphicsPath(lit, CDrawContext::kPathFilled);
}

void lcdScreen(CDrawContext* ctx, const CRect& r)
{
    CRect bezel = CRect(r).inset(-5, -5);
    fillRound(ctx, CRect(bezel).offset(0, 2), 7, withAlpha(CColor(0, 0, 0), 0.6));
    gradientRound(ctx, bezel, 7, mix(g_style.plateLo, CColor(0, 0, 0), 0.5), mix(g_style.plateHi, CColor(0, 0, 0), 0.3));
    gradientRound(ctx, r, 4, mix(g_style.lcdBack, CColor(0, 0, 0), 0.35), g_style.lcdBack);
    strokeRound(ctx, CRect(r).inset(0.5, 0.5), 4, withAlpha(CColor(0, 0, 0), 0.9));
    // glass sheen
    CRect sheen(r.left + 2, r.top + 2, r.right - 2, r.top + r.getHeight() * 0.4);
    if (auto p = roundPath(ctx, sheen, 3)) {
        auto g = owned(CGradient::create(0, 1, withAlpha(CColor(255, 255, 255), 0.05), withAlpha(CColor(255, 255, 255), 0)));
        ctx->fillLinearGradient(p, *g, sheen.getTopLeft(), sheen.getBottomLeft());
    }
}

// ---- caching and bitmaps ---------------------------------------------------------------------
void cached(CDrawContext* ctx, const CRect& r, Cache& cache, uint64_t key, const std::function<void(CDrawContext*)>& paint)
{
    double scale = ctx->getScaleFactor();
    key = hashOf(scale, hashOf(r, key));
    if (!cache.bitmap || cache.key != key) {
        cache.bitmap = nullptr;
        if (auto off = COffscreenContext::create(r.getSize(), scale)) {
            off->beginDraw();
            off->setDrawMode(kAntiAliasing | kNonIntegralMode);
            {
                CDrawContext::Transform tr(*off, CGraphicsTransform().translate(-r.left, -r.top));
                paint(off);
            }
            off->endDraw();
            cache.bitmap = off->getBitmap();
            cache.key = key;
        }
    }
    if (cache.bitmap) ctx->drawBitmap(cache.bitmap, r);
    else paint(ctx);
}

void bitmapFit(CDrawContext* ctx, const CRect& r, const char* resource, double alpha)
{
    static std::map<std::string, SharedPointer<CBitmap>> bitmaps;
    auto& b = bitmaps[resource];
    if (!b) b = makeOwned<CBitmap>(CResourceDescription(resource));
    if (!b || b->getWidth() <= 0 || b->getHeight() <= 0) return;
    double s = std::min(r.getWidth() / b->getWidth(), r.getHeight() / b->getHeight());
    double w = b->getWidth() * s, h = b->getHeight() * s;
    CPoint at(r.getCenter().x - w / 2, r.getCenter().y - h / 2);
    ctx->setBitmapInterpolationQuality(BitmapInterpolationQuality::kHigh);
    CDrawContext::Transform tr(*ctx, CGraphicsTransform(s, 0, 0, s, at.x, at.y));
    ctx->drawBitmap(b, CRect(0, 0, b->getWidth(), b->getHeight()), CPoint(0, 0), (float)alpha);
}

} // namespace gf::draw
