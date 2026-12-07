// mr_theme.cpp - the editor's two looks and the drawing pieces (see mr_theme.h).
#include "mr_theme.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>

#include "vstgui/lib/coffscreencontext.h"
#include "vstgui/lib/cgradient.h"
#include "vstgui/lib/cgraphicspath.h"
#include "vstgui/lib/cgraphicstransform.h"
#include "vstgui/lib/cresourcedescription.h"
#include "vstgui/uidescription/uidescription.h"

namespace MidiRangerTheme {

using namespace VSTGUI;

namespace {

constexpr CColor rgb(uint32_t v, uint8_t a = 255)
{
    return CColor((uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v, a);
}

const Theme kThemes[kNumThemes] = {
    {
        "Amber", "logo-amber.png",
        rgb(0x0f0c0a), rgb(0x1d1814),  // back
        rgb(0x221c17), rgb(0x3d332b),  // plate
        rgb(0x130f0c), rgb(0x3a3027),  // well
        rgb(0x0b0806), rgb(0x4a3b2d),  // screen
        rgb(0x2a231d), rgb(0x3a3129),  // field
        rgb(0x51432f),                 // frame
        rgb(0xf4e3c8), rgb(0xa58d72),  // text, dim
        rgb(0xf59a38), rgb(0xffc879),  // accent
        rgb(0xf59a38), rgb(0x1a120b),  // select
        rgb(0xf7923a),                 // knob arc
        rgb(0xe5483a), rgb(0xfff0c8), rgb(0xd9573f), rgb(0xf2c94c),
        // sections: amber, gold, olive, sage, rust, rose, copper, heather, wheat, verdigris
        {rgb(0xf59a38), rgb(0xe6c25a), rgb(0xb9c264), rgb(0x8fbf8f), rgb(0xe2735a), rgb(0xe895a6), rgb(0xd9a066),
         rgb(0xc6a0d0), rgb(0xf2d08a), rgb(0x8fc2b0)},
    },
    {
        "Ice", "logo-ice.png",
        rgb(0x060d13), rgb(0x0d1a24),  // back
        rgb(0x0d1820), rgb(0x24404f),  // plate
        rgb(0x07111a), rgb(0x1f3a4a),  // well
        rgb(0x040b10), rgb(0x2e6680),  // screen
        rgb(0x0f212c), rgb(0x173140),  // field
        rgb(0x2a4c5e),                 // frame
        rgb(0xdcf3ff), rgb(0x7fa3b6),  // text, dim
        rgb(0x4cc8ee), rgb(0xa8ecff),  // accent
        rgb(0xf2a03a), rgb(0x1a120b),  // select: orange, like the reference
        rgb(0x5ff0b6),                 // knob arc: mint
        rgb(0xff5a5a), rgb(0xffb347), rgb(0xe0604c), rgb(0xf2c94c),
        // sections: cyan, mint, periwinkle, violet, aqua, lime, sky, lilac, pale sky, sea green
        {rgb(0x4cc8ee), rgb(0x5ff0b6), rgb(0x86a8ff), rgb(0xa892ff), rgb(0x52e0d8), rgb(0xaee070), rgb(0x6fb4ff),
         rgb(0xc8a0f5), rgb(0x9fe4ff), rgb(0x4fd8a0)},
    },
};

std::atomic<int> gTheme {-1};
std::atomic<unsigned> gSerial {0};

std::string prefDir()
{
    const char* home = std::getenv("HOME");
    return std::string(home ? home : "/tmp") + "/Library/Application Support/midi-ranger";
}

int loadTheme()
{
    if (const char* env = std::getenv("MR_VST3_THEME")) // tests: never written back
        return std::strcmp(env, "ice") == 0 ? kIce : kAmber;
    int id = kAmber;
    if (FILE* f = std::fopen((prefDir() + "/theme").c_str(), "r")) {
        char buf[16] = {};
        if (std::fgets(buf, sizeof buf, f) && std::strncmp(buf, "ice", 3) == 0) id = kIce;
        std::fclose(f);
    }
    return id;
}

SharedPointer<CGraphicsPath> roundPath(CDrawContext* ctx, const CRect& r, double radius)
{
    return owned(ctx->createRoundRectGraphicsPath(r, radius));
}

} // namespace

ThemeId themeId()
{
    int id = gTheme.load();
    if (id < 0) {
        id = loadTheme();
        gTheme.store(id);
    }
    return (ThemeId)id;
}

const Theme& theme() { return kThemes[themeId()]; }
unsigned themeSerial() { return gSerial.load(); }

void setTheme(ThemeId id, bool save)
{
    if (id == themeId()) return;
    gTheme.store(id);
    gSerial.fetch_add(1);
    if (!save) return;
    std::string dir = prefDir();
    mkdir(dir.c_str(), 0755);
    if (FILE* f = std::fopen((dir + "/theme").c_str(), "w")) {
        std::fputs(id == kIce ? "ice\n" : "amber\n", f);
        std::fclose(f);
    }
}

void applyTheme(UIDescription* desc)
{
    const Theme& t = theme();
    desc->changeColor("Background", t.back);
    desc->changeColor("Field", t.field);
    desc->changeColor("Frame", t.frame);
    desc->changeColor("Text", t.text);
    desc->changeColor("Dim", t.dim);
    desc->changeColor("Accent", t.accent);
    desc->changeColor("Select", t.select);
    desc->changeColor("SelectText", t.selectText);
    desc->changeColor("Dark", t.screen);
    for (int k = 0; k < kSections; k++) { // a section's heading, and its rule (dimmer)
        desc->changeColor(("Sec" + std::to_string(k)).c_str(), t.sec[k]);
        desc->changeColor(("SecRule" + std::to_string(k)).c_str(), mix(t.sec[k], t.well, 0.55));
    }
    desc->changeGradient("Button", owned(CGradient::create(0, 1, t.fieldHi, t.field)));
    desc->changeGradient("ButtonDown", owned(CGradient::create(0, 1, t.accentHi, t.accent)));
    desc->changeGradient("Selected", owned(CGradient::create(0, 1, mix(t.select, CColor(255, 255, 255), 0.25), t.select)));
}

SharedPointer<CFontDesc> font(double size, bool bold)
{
    return makeOwned<CFontDesc>("Avenir Next Condensed", size, bold ? kBoldFace : kNormalFace);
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

void plate(CDrawContext* ctx, const CRect& r, double radius)
{
    const Theme& t = theme();
    CRect shadow = r;
    shadow.offset(0, 3);
    fillRound(ctx, shadow, radius, withAlpha(CColor(0, 0, 0), 0.45));
    gradientRound(ctx, r, radius, mix(t.plate, t.plateHi, 0.35), t.plate);
    strokeRound(ctx, CRect(r).inset(0.5, 0.5), radius, withAlpha(t.plateHi, 0.9));
    strokeRound(ctx, CRect(r).inset(1.5, 1.5), radius - 1, withAlpha(CColor(0, 0, 0), 0.35));
}

void well(CDrawContext* ctx, const CRect& r, double radius)
{
    const Theme& t = theme();
    gradientRound(ctx, r, radius, mix(t.well, CColor(0, 0, 0), 0.4), t.well);
    strokeRound(ctx, CRect(r).inset(0.5, 0.5), radius, withAlpha(t.wellEdge, 0.8));
    // inner shadow along the top
    if (auto p = roundPath(ctx, CRect(r.left + 1, r.top + 1, r.right - 1, r.top + 10), radius - 1)) {
        auto g = owned(CGradient::create(0, 1, withAlpha(CColor(0, 0, 0), 0.5), withAlpha(CColor(0, 0, 0), 0)));
        ctx->fillLinearGradient(p, *g, CPoint(r.left, r.top + 1), CPoint(r.left, r.top + 10));
    }
}

void screen(CDrawContext* ctx, const CRect& r)
{
    const Theme& t = theme();
    CRect bezel = CRect(r).inset(-6, -6);
    gradientRound(ctx, bezel, 14, mix(t.plateHi, CColor(0, 0, 0), 0.2), mix(t.plate, CColor(0, 0, 0), 0.4));
    strokeRound(ctx, CRect(bezel).inset(0.5, 0.5), 14, withAlpha(CColor(0, 0, 0), 0.6));
    gradientRound(ctx, r, 10, mix(t.screen, t.screenEdge, 0.12), t.screen);
    strokeRound(ctx, CRect(r).inset(0.5, 0.5), 10, withAlpha(t.screenEdge, 0.9));
    // glass: a faint sheen across the top third
    auto g = owned(CGradient::create(0, 1, withAlpha(CColor(255, 255, 255), 0.045), withAlpha(CColor(255, 255, 255), 0)));
    CRect sheen(r.left + 2, r.top + 2, r.right - 2, r.top + r.getHeight() * 0.35);
    if (auto p = roundPath(ctx, sheen, 9)) ctx->fillLinearGradient(p, *g, sheen.getTopLeft(), sheen.getBottomLeft());
}

void tile(CDrawContext* ctx, const CRect& r, bool lit, CColor litColor, double radius)
{
    const Theme& t = theme();
    if (lit) {
        fillRound(ctx, CRect(r).inset(-3, -3), radius + 3, withAlpha(litColor, 0.18)); // glow
        gradientRound(ctx, r, radius, mix(litColor, CColor(255, 255, 255), 0.22), litColor);
        strokeRound(ctx, CRect(r).inset(0.5, 0.5), radius, mix(litColor, CColor(0, 0, 0), 0.25));
    } else {
        gradientRound(ctx, r, radius, t.fieldHi, t.field);
        strokeRound(ctx, CRect(r).inset(0.5, 0.5), radius, withAlpha(CColor(0, 0, 0), 0.55));
        ctx->setFrameColor(withAlpha(t.plateHi, 0.55)); // top highlight
        ctx->setLineWidth(1);
        ctx->drawLine(CPoint(r.left + radius, r.top + 1.5), CPoint(r.right - radius, r.top + 1.5));
    }
}

void meter(CDrawContext* ctx, const CRect& r, double f, bool hot)
{
    const Theme& t = theme();
    double h = r.getHeight() / 2;
    fillRound(ctx, r, h, mix(t.screen, t.field, 0.7));
    strokeRound(ctx, CRect(r).inset(0.5, 0.5), h, withAlpha(CColor(0, 0, 0), 0.6));
    CRect fill = r;
    fill.right = r.left + std::max(r.getHeight(), std::clamp(f, 0.0, 1.0) * r.getWidth());
    CColor c = hot ? t.accentHi : t.accent;
    fillRound(ctx, CRect(fill).inset(-2, -2), h + 2, withAlpha(c, hot ? 0.3 : 0.16));
    gradientRound(ctx, fill, h, mix(c, CColor(255, 255, 255), 0.25), mix(c, CColor(0, 0, 0), 0.15));
}

void glowLine(CDrawContext* ctx, CPoint a, CPoint b, CColor c, double width)
{
    ctx->setLineStyle(kLineSolid);
    const double w[] = {width * 3.2, width * 2.0, width};
    const double al[] = {0.12, 0.25, 1.0};
    for (int i = 0; i < 3; i++) {
        ctx->setFrameColor(withAlpha(c, al[i] * c.alpha / 255.0));
        ctx->setLineWidth(w[i]);
        ctx->drawLine(a, b);
    }
    ctx->setFrameColor(withAlpha(mix(c, CColor(255, 255, 255), 0.5), c.alpha / 255.0)); // hot core
    ctx->setLineWidth(std::max(1.0, width * 0.35));
    ctx->drawLine(a, b);
}

void knob(CDrawContext* ctx, CPoint c, double r, double f, bool live, bool hot)
{
    const Theme& t = theme();
    f = std::clamp(f, 0.0, 1.0);
    const double kPi = 3.14159265358979;
    // ticks around the ring: 11 marks over 270 degrees
    for (int i = 0; i <= 10; i++) {
        double a = (-135.0 + 27.0 * i) * kPi / 180.0;
        double r0 = r + 13, r1 = r + (i % 5 == 0 ? 19 : 16);
        ctx->setFrameColor(withAlpha(t.dim, 0.7));
        ctx->setLineWidth(i % 5 == 0 ? 1.6 : 1.1);
        ctx->drawLine(CPoint(c.x + std::sin(a) * r0, c.y - std::cos(a) * r0),
                      CPoint(c.x + std::sin(a) * r1, c.y - std::cos(a) * r1));
    }
    // value ring: dark track, lit arc (polylines from the same angles as the pointer)
    const double ringR = r + 7;
    auto arcPath = [&](double f0, double f1) {
        auto p = owned(ctx->createGraphicsPath());
        if (!p) return p;
        int n = std::max(2, (int)std::ceil((f1 - f0) * 90));
        for (int i = 0; i <= n; i++) {
            double a = (-135.0 + 270.0 * (f0 + (f1 - f0) * i / n)) * kPi / 180.0;
            CPoint q(c.x + std::sin(a) * ringR, c.y - std::cos(a) * ringR);
            if (i == 0) p->beginSubpath(q);
            else p->addLine(q);
        }
        return p;
    };
    ctx->setLineStyle(CLineStyle(CLineStyle::kLineCapRound, CLineStyle::kLineJoinRound));
    if (auto p = arcPath(0, 1)) {
        ctx->setFrameColor(mix(t.well, CColor(0, 0, 0), 0.3));
        ctx->setLineWidth(5);
        ctx->drawGraphicsPath(p, CDrawContext::kPathStroked);
    }
    if (live && f > 0.004) {
        CColor arc = t.knobArc;
        const double w[] = {11, 7, 3.5};
        const double al[] = {0.12, 0.28, 1.0};
        for (int i = 0; i < 3; i++) {
            if (auto p = arcPath(0, f)) {
                ctx->setFrameColor(withAlpha(arc, al[i] * (hot ? 1.0 : 0.85)));
                ctx->setLineWidth(w[i]);
                ctx->drawGraphicsPath(p, CDrawContext::kPathStroked);
            }
        }
    }
    // body: shadow, skirt, cap
    CRect shadow(c.x - r, c.y - r + 4, c.x + r, c.y + r + 4);
    ctx->setFillColor(withAlpha(CColor(0, 0, 0), 0.55));
    ctx->drawEllipse(CRect(shadow).inset(-2, -2), kDrawFilled);
    CRect body(c.x - r, c.y - r, c.x + r, c.y + r);
    if (auto p = owned(ctx->createGraphicsPath())) {
        p->addEllipse(body);
        auto g = owned(CGradient::create(0, 1, mix(t.plateHi, CColor(0, 0, 0), 0.15), mix(t.well, CColor(0, 0, 0), 0.5)));
        ctx->fillLinearGradient(p, *g, body.getTopLeft(), body.getBottomLeft());
    }
    CRect cap = CRect(body).inset(r * 0.14, r * 0.14);
    if (auto p = owned(ctx->createGraphicsPath())) {
        p->addEllipse(cap);
        auto g = owned(CGradient::create(0, 1, mix(t.plate, CColor(255, 255, 255), 0.10), mix(t.well, CColor(0, 0, 0), 0.3)));
        ctx->fillRadialGradient(p, *g, CPoint(c.x - r * 0.25, c.y - r * 0.35), r * 1.1);
    }
    ctx->setFrameColor(withAlpha(t.plateHi, hot ? 1.0 : 0.6));
    ctx->setLineWidth(1);
    ctx->drawEllipse(cap, kDrawStroked);
    // pointer
    double a = (-135.0 + 270.0 * f) * kPi / 180.0;
    CPoint p0(c.x + std::sin(a) * r * 0.30, c.y - std::cos(a) * r * 0.30);
    CPoint p1(c.x + std::sin(a) * r * 0.78, c.y - std::cos(a) * r * 0.78);
    glowLine(ctx, p0, p1, live ? (hot ? t.accentHi : t.accent) : withAlpha(t.dim, 0.6), 3.5);
    ctx->setLineStyle(kLineSolid);
}

void drums(CDrawContext* ctx, const CRect& r, const char* text, int minDrums)
{
    const Theme& t = theme();
    // split into characters (UTF-8 aware: "♭", "°")
    std::string chars[16];
    int n = 0;
    for (const unsigned char* s = (const unsigned char*)text; *s && n < 16;) {
        int len = *s < 0x80 ? 1 : (*s & 0xE0) == 0xC0 ? 2 : (*s & 0xF0) == 0xE0 ? 3 : 4;
        chars[n++].assign((const char*)s, strnlen((const char*)s, len));
        s += chars[n - 1].size();
    }
    int drumsN = std::max(n, minDrums), pad = (drumsN - n) / 2;
    double dh = r.getHeight(), dw = dh * 0.62, gap = 4;
    double total = drumsN * dw + (drumsN - 1) * gap;
    CRect housing(r.getCenter().x - total / 2 - 8, r.top - 6, r.getCenter().x + total / 2 + 8, r.bottom + 6);
    fillRound(ctx, housing, 6, mix(t.screen, CColor(0, 0, 0), 0.5));
    strokeRound(ctx, CRect(housing).inset(0.5, 0.5), 6, withAlpha(t.screenEdge, 0.9), 1.5);
    auto f = font(dh * 0.72, true);
    ctx->setFont(f);
    for (int i = 0; i < drumsN; i++) {
        double x = housing.left + 8 + i * (dw + gap);
        CRect d(x, r.top, x + dw, r.bottom);
        // a cylinder: dark at the top and bottom, lit in the middle
        GradientColorStopMap stops;
        CColor mid = mix(mix(t.fieldHi, t.text, 0.22), t.accent, 0.08), edge = mix(t.screen, CColor(0, 0, 0), 0.4);
        stops.emplace(0.0, edge);
        stops.emplace(0.45, mid);
        stops.emplace(0.55, mid);
        stops.emplace(1.0, edge);
        if (auto p = owned(ctx->createRoundRectGraphicsPath(d, 3))) {
            auto g = owned(CGradient::create(stops));
            ctx->fillLinearGradient(p, *g, d.getTopLeft(), d.getBottomLeft());
        }
        strokeRound(ctx, CRect(d).inset(0.5, 0.5), 3, withAlpha(CColor(0, 0, 0), 0.7));
        int k = i - pad;
        if (k >= 0 && k < n) {
            ctx->setFontColor(withAlpha(t.accent, 0.25)); // glow behind the figure
            ctx->drawString(chars[k].c_str(), CRect(d).offset(0, 1).inset(-1, -1), kCenterText);
            ctx->setFontColor(t.text);
            ctx->drawString(chars[k].c_str(), d, kCenterText);
        }
        // the seam across the middle
        ctx->setFrameColor(withAlpha(CColor(0, 0, 0), 0.35));
        ctx->setLineWidth(1);
        ctx->drawLine(CPoint(d.left + 2, d.getCenter().y + dh * 0.18), CPoint(d.right - 2, d.getCenter().y + dh * 0.18));
    }
}

void cached(CDrawContext* ctx, const CRect& r, Cache& cache, uint64_t key,
            const std::function<void(CDrawContext*)>& paint)
{
    double scale = ctx->getScaleFactor();
    key = hashOf(scale, hashOf(r, hashOf((int)themeId(), key)));
    if (!cache.bitmap || cache.key != key) {
        cache.bitmap = nullptr;
        if (auto off = COffscreenContext::create(r.getSize(), scale)) {
            off->beginDraw();
            off->setDrawMode(kAntiAliasing);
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

void logo(CDrawContext* ctx, const CRect& r)
{
    static SharedPointer<CBitmap> bitmaps[kNumThemes];
    ThemeId id = themeId();
    if (!bitmaps[id]) bitmaps[id] = makeOwned<CBitmap>(CResourceDescription(kThemes[id].logo));
    CBitmap* b = bitmaps[id];
    if (!b || b->getWidth() <= 0 || b->getHeight() <= 0) return;
    double s = std::min(r.getWidth() / b->getWidth(), r.getHeight() / b->getHeight());
    double w = b->getWidth() * s, h = b->getHeight() * s;
    CPoint at(r.getCenter().x - w / 2, r.getCenter().y - h / 2);
    ctx->setBitmapInterpolationQuality(BitmapInterpolationQuality::kHigh);
    CDrawContext::Transform tr(*ctx, CGraphicsTransform(s, 0, 0, s, at.x, at.y)); // scale, then move
    ctx->drawBitmap(b, CRect(0, 0, b->getWidth(), b->getHeight()));
}

} // namespace MidiRangerTheme
