// gf_editor.cpp - see gf_editor.h.
#include "gf_editor.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace gf {

using namespace VSTGUI;
namespace D = gf::draw;

// ---- ParamControl ------------------------------------------------------------------------
ParamControl::ParamControl(const CRect& r, EditorBase* e, ParamID b, Bind bd, int s, std::string l)
: CControl(r, e, (int32_t)b), base(b), bind(bd), strip(s), label(std::move(l)), ed(e)
{
    uint8_t inst = 0;
    if (const gf_param_t* p = e->plug->gfParam(b, &inst)) {
        steps = (int)gf_param_steps(p);
        bipolar = p->min < 0 && p->max > 0 && p->unit != GF_UNIT_DB;
    } else if (b >= kRanger0 && b < kMidi0) {
        if (const param_desc_t* d = param_find((uint16_t)(b - kRanger0), nullptr)) {
            steps = d->count - 1;
            bipolar = !d->labels && d->lo < 0 && d->lo + d->step * (d->count - 1) > 0;
        }
    }
    setWantsFocus(false);
}

void ParamControl::rebase(ParamID b, Bind bd)
{
    base = b;
    bind = bd;
    uint8_t inst = 0;
    if (const gf_param_t* p = ed->plug->gfParam(b, &inst)) {
        steps = (int)gf_param_steps(p);
        bipolar = p->min < 0 && p->max > 0 && p->unit != GF_UNIT_DB;
    }
    invalid();
}

std::string ParamControl::valueText() const { return ed->text((ParamID)getTag(), getValue()); }

double ParamControl::quantize(double v) const
{
    v = std::clamp(v, 0.0, 1.0);
    if (steps > 0) v = std::round(v * steps) / steps;
    return v;
}

void ParamControl::edit(double v)
{
    v = quantize(v);
    if (std::fabs(v - getValue()) < 1e-9) return;
    setValue((float)v);
    valueChanged();
    invalid();
}

void ParamControl::gesture(double v)
{
    beginEdit();
    edit(v);
    endEdit();
}

void ParamControl::onMouseDownEvent(MouseDownEvent& event)
{
    if (!event.buttonState.isLeft()) return;
    event.consumed = true;
    if (event.clickCount == 2 || event.modifiers.has(ModifierKey::Alt)) {
        gesture(ed->plug->defaultNorm((ParamID)getTag()));
        return;
    }
    beginEdit();
    dragging = true;
    startValue = getValue();
    startY = event.mousePosition.y;
    startX = event.mousePosition.x;
    accum = 0;
    if (clickSets()) edit(valueAt(event.mousePosition));
    invalid();
}

void ParamControl::onMouseMoveEvent(MouseMoveEvent& event)
{
    if (!dragging) return;
    event.consumed = true;
    if (clickSets()) {
        edit(valueAt(event.mousePosition));
        return;
    }
    double dy = horizontal ? event.mousePosition.x - startX : startY - event.mousePosition.y;
    double scale = event.modifiers.has(ModifierKey::Shift) ? 0.1 : 1.0;
    if (steps > 0) {
        // a step every ~14 px (lists), finer for big ranges
        double perStep = steps <= 12 ? 14.0 : std::max(2.0, 160.0 / steps);
        edit(startValue + std::trunc(dy * scale / perStep) / steps);
    } else {
        edit(startValue + dy * dragPerPixel * scale);
    }
}

void ParamControl::onMouseUpEvent(MouseUpEvent& event)
{
    if (!dragging) return;
    dragging = false;
    endEdit();
    invalid();
    event.consumed = true;
}

void ParamControl::onMouseCancelEvent(MouseCancelEvent& event)
{
    if (!dragging) return;
    dragging = false;
    endEdit();
    invalid();
    event.consumed = true;
}

void ParamControl::onMouseWheelEvent(MouseWheelEvent& event)
{
    if (event.deltaY == 0) return;
    double dy = (event.flags & MouseWheelEvent::DirectionInvertedFromDevice) ? -event.deltaY : event.deltaY;
    double step = steps > 0 ? 1.0 / steps : (event.modifiers.has(ModifierKey::Shift) ? 0.002 : 0.01);
    gesture(getValue() + (dy > 0 ? step : -step));
    event.consumed = true;
}

void ParamControl::onMouseEnterEvent(MouseEnterEvent& event)
{
    hover = true;
    invalid();
    event.consumed = true;
}

void ParamControl::onMouseExitEvent(MouseExitEvent& event)
{
    hover = false;
    invalid();
    event.consumed = true;
}

// ---- Knob --------------------------------------------------------------------------------
Knob::Knob(const CRect& r, EditorBase* e, ParamID b, Bind bd, int s, std::string l, double rad, ValueShow sh,
           double ls)
: ParamControl(r, e, b, bd, s, std::move(l)), radius(rad), labelSize(ls), show(sh)
{
}

void Knob::draw(CDrawContext* ctx)
{
    const D::Style& S = D::style();
    ctx->setDrawMode(kAntiAliasing | kNonIntegralMode);
    CRect r = getViewSize();
    CPoint c(r.getCenter().x, r.top + radius * 1.25 + 2);
    D::knob(ctx, c, radius, getValue(), bipolar, steps, hover || dragging);
    double ty = c.y + radius * 1.3 + 2;
    bool showValue = show == ValueShow::kAlways || (show == ValueShow::kHover && (hover || dragging));
    CRect lr(r.left - 6, ty, r.right + 6, ty + labelSize + 4);
    if (showValue && show == ValueShow::kHover) {
        D::text(ctx, lr, valueText(), labelSize, S.accentHot);
    } else {
        D::text(ctx, lr, label, labelSize, S.text);
        if (show == ValueShow::kAlways)
            D::text(ctx, CRect(lr).offset(0, labelSize + 2), valueText(), labelSize - 2,
                    dragging || hover ? S.accentHot : D::withAlpha(S.accent, 0.95));
    }
    setDirty(false);
}

// ---- Fader -------------------------------------------------------------------------------
Fader::Fader(const CRect& r, EditorBase* e, ParamID b, Bind bd, int s, std::string l)
: ParamControl(r, e, b, bd, s, std::move(l))
{
    dragPerPixel = 1.0 / std::max(40.0, r.getHeight() - 30);
}

void Fader::onMouseDownEvent(MouseDownEvent& event) { ParamControl::onMouseDownEvent(event); }

static int ladderSegments(const CRect& r) { return std::max(8, (int)((r.getHeight() - 24) / 9)); } // slot: 12 off each end

bool Fader::pollMeter()
{
    if (!meter || !ladder) return false;
    int segs = ladderSegments(getViewSize());
    int lit = (int)std::lround(std::clamp(meter(), 0.0, 1.0) * segs);
    if (lit == shownMeter) return false;
    shownMeter = lit;
    return true;
}

void Fader::draw(CDrawContext* ctx)
{
    ctx->setDrawMode(kAntiAliasing | kNonIntegralMode);
    CRect r = getViewSize();
    double cx = r.getCenter().x;
    double sw = slim ? 2.5 : 4, cw = slim ? 9 : 13, ch = slim ? 8 : 11;
    CRect slot(cx - sw, r.top + 12, cx + sw, r.bottom - 12);
    if (ladder) {
        double lw = 7, gap = 9;
        int segs = ladderSegments(r);
        // a metered fader: the ladder on the right is the level meter (the cap shows the value);
        // otherwise the ladder on the left follows the value
        if (meter) D::ledLadder(ctx, CRect(cx + gap + 4, slot.top, cx + gap + 4 + lw, slot.bottom), segs, meter(), true);
        else D::ledLadder(ctx, CRect(cx - gap - 4 - lw, slot.top, cx - gap - 4, slot.bottom), segs, getValue(), false);
    }
    D::faderTrack(ctx, slot);
    double y = slot.bottom - getValue() * slot.getHeight();
    // the lit part of the slot
    D::glowLine(ctx, CPoint(cx, slot.bottom - 2), CPoint(cx, y), D::withAlpha(D::style().accent, 0.85), slim ? 1.8 : 2.5);
    CRect cap(cx - cw, y - ch, cx + cw, y + ch);
    D::faderCap(ctx, cap, hover || dragging);
    if (hover || dragging) {
        CRect tr(r.left - 20, r.top - 16, r.right + 20, r.top);
        D::text(ctx, tr, valueText(), 11, D::style().accentHot);
    }
    setDirty(false);
}

// ---- HSlider -----------------------------------------------------------------------------
HSlider::HSlider(const CRect& r, EditorBase* e, ParamID b, Bind bd, int s, std::string l, double lw)
: ParamControl(r, e, b, bd, s, std::move(l)), labelWidth(lw)
{
    horizontal = true;
    dragPerPixel = 1.0 / std::max(30.0, slot().getWidth());
}

CRect HSlider::slot() const
{
    CRect r = getViewSize();
    double cy = r.getCenter().y;
    return CRect(r.left + labelWidth + 6, cy - 2.5, r.right - 6, cy + 2.5);
}

void HSlider::draw(CDrawContext* ctx)
{
    const D::Style& S = D::style();
    ctx->setDrawMode(kAntiAliasing | kNonIntegralMode);
    CRect r = getViewSize();
    bool hot = hover || dragging;
    D::text(ctx, CRect(r.left, r.top, r.left + labelWidth + 4, r.bottom), hot ? valueText() : label, textSize,
            hot ? S.accentHot : S.text, 0);
    CRect sl = slot();
    D::fillRound(ctx, CRect(sl).inset(-2.5, -2.5), 4, D::withAlpha(CColor(0, 0, 0), 0.35));
    D::gradientRound(ctx, sl, sl.getHeight() / 2, CColor(4, 2, 6), CColor(20, 12, 24));
    D::strokeRound(ctx, CRect(sl).inset(0.5, 0.5), sl.getHeight() / 2, D::withAlpha(S.plateHi, 0.35));
    double x = sl.left + getValue() * sl.getWidth(), cy = sl.getCenter().y;
    if (x > sl.left + 2) D::glowLine(ctx, CPoint(sl.left + 2, cy), CPoint(x, cy), D::withAlpha(S.accent, 0.85), 2);
    CRect cap(x - 5, cy - 7, x + 5, cy + 7);
    D::fillRound(ctx, CRect(cap).offset(0, 2), 3, D::withAlpha(CColor(0, 0, 0), 0.6));
    D::gradientRound(ctx, cap, 3, D::mix(S.capTop, CColor(255, 255, 255), 0.18), S.capBottom);
    D::strokeRound(ctx, CRect(cap).inset(0.5, 0.5), 3, D::withAlpha(CColor(0, 0, 0), 0.8));
    D::glowLine(ctx, CPoint(x, cap.top + 3), CPoint(x, cap.bottom - 3), hot ? S.accentHot : S.accent, 1.6);
    setDirty(false);
}

// ---- Toggle ------------------------------------------------------------------------------
Toggle::Toggle(const CRect& r, EditorBase* e, ParamID b, Bind bd, int s, std::string l, bool lo)
: ParamControl(r, e, b, bd, s, std::move(l)), ledOnly(lo), litColor(D::style().accent)
{
}

void Toggle::onMouseDownEvent(MouseDownEvent& event)
{
    if (!event.buttonState.isLeft()) return;
    event.consumed = true;
    if (onCmdClick && event.modifiers.has(ModifierKey::Control)) {
        onCmdClick();
        return;
    }
    if (onAltClick && event.modifiers.has(ModifierKey::Alt)) {
        onAltClick();
        return;
    }
    if (steps <= 1) gesture(getValue() >= 0.5 ? 0.0 : 1.0);
    else {
        double v = getValue() + 1.0 / steps;
        gesture(v > 1.0 + 1e-6 ? 0.0 : v);
    }
}

// Text on a lit button: light, or dark on a bright lamp (solo yellow).
static CColor litText(CColor lamp)
{
    double luma = 0.3 * lamp.red + 0.59 * lamp.green + 0.11 * lamp.blue;
    return luma > 195 ? CColor(34, 22, 12) : CColor(255, 240, 235);
}

void Toggle::draw(CDrawContext* ctx)
{
    const D::Style& S = D::style();
    ctx->setDrawMode(kAntiAliasing | kNonIntegralMode);
    CRect r = getViewSize();
    bool on = steps <= 1 ? getValue() >= 0.5 : true;
    if (lamp) {
        bool lit = on && steps <= 1;
        D::button(ctx, r, false, lit, litColor);
        std::string t = steps > 1 ? valueText() : (on && !onText.empty() ? onText : label);
        D::text(ctx, r, t, textSize, lit ? litText(litColor) : S.dim);
        shownMark = mark && mark();
        if (shownMark) D::led(ctx, CPoint(r.right - 5, r.top + 5), 2.2, markColor, 1.0);
    } else if (ledOnly) {
        D::led(ctx, CPoint(r.left + 7, r.getCenter().y), 4.5, S.accent, on ? 1.0 : 0.0);
        D::text(ctx, CRect(r.left + 16, r.top, r.right, r.bottom), label, 12, on ? S.text : S.dim, 0);
    } else {
        D::button(ctx, r, false, false, S.accent);
        D::led(ctx, CPoint(r.left + 10, r.getCenter().y), 3.5, S.accent, on && steps <= 1 ? 1.0 : 0.0);
        std::string t = steps > 1 ? valueText() : (on && !onText.empty() ? onText : label);
        D::text(ctx, CRect(r.left + 16, r.top, r.right - 4, r.bottom), t, 11.5, on ? S.text : S.dim);
    }
    setDirty(false);
}

// ---- Segmented ---------------------------------------------------------------------------
Segmented::Segmented(const CRect& r, EditorBase* e, ParamID b, Bind bd, int s, std::vector<std::string> n)
: ParamControl(r, e, b, bd, s, ""), names(std::move(n))
{
}

VSTGUI::CRect Segmented::cellRect(int k) const
{
    CRect r = getViewSize();
    int n = (int)names.size();
    if (columns > 0) {
        int rows = (n + columns - 1) / columns, col = k % columns, row = k / columns;
        double w = r.getWidth() / columns, h = r.getHeight() / rows;
        return CRect(r.left + col * w, r.top + row * h, r.left + (col + 1) * w, r.top + (row + 1) * h);
    }
    if (vertical) return CRect(r.left, r.top + k * r.getHeight() / n, r.right, r.top + (k + 1) * r.getHeight() / n);
    return CRect(r.left + k * r.getWidth() / n, r.top, r.left + (k + 1) * r.getWidth() / n, r.bottom);
}

int Segmented::cellAt(CPoint p) const
{
    for (int k = 0; k < (int)names.size(); k++)
        if (cellRect(k).pointInside(p)) return k;
    return -1;
}

void Segmented::onMouseDownEvent(MouseDownEvent& event)
{
    if (!event.buttonState.isLeft() || names.empty()) return;
    event.consumed = true;
    int k = cellAt(event.mousePosition);
    if (k < 0) return;
    int n = (int)names.size();
    gesture(steps > 0 ? (double)k / steps : (n > 1 ? (double)k / (n - 1) : 0));
}

void Segmented::draw(CDrawContext* ctx)
{
    const D::Style& S = D::style();
    ctx->setDrawMode(kAntiAliasing | kNonIntegralMode);
    int n = (int)names.size();
    int sel = (int)std::lround(getValue() * (steps > 0 ? steps : n - 1));
    for (int k = 0; k < n; k++) {
        CRect c = cellRect(k);
        c.inset(2.5, 2.5);
        bool on = k == sel;
        D::button(ctx, c, on, false, S.accent);
        D::led(ctx, CPoint(c.left + 9, c.getCenter().y), 3, S.accent, on ? 1.0 : 0.0);
        D::text(ctx, CRect(c.left + 15, c.top, c.right - 3, c.bottom), names[(size_t)k], 11, on ? S.accentHot : S.dim);
    }
    setDirty(false);
}

// ---- ActionButton ------------------------------------------------------------------------
ActionButton::ActionButton(const CRect& r, std::string t, std::function<void()> click, std::function<bool()> l)
: CView(r), text(std::move(t)), onClick(std::move(click)), lit(std::move(l)), litColor(D::style().accent)
{
}

void ActionButton::draw(CDrawContext* ctx)
{
    const D::Style& S = D::style();
    ctx->setDrawMode(kAntiAliasing | kNonIntegralMode);
    bool on = lit && lit();
    CRect r = getViewSize();
    D::button(ctx, r, down, on, litColor);
    CRect tr = r;
    if (down) tr.offset(0, 1.5);
    D::text(ctx, tr, text, textSize, on ? litText(litColor) : (down ? S.accentHot : S.text));
    if (flag && flag()) D::led(ctx, CPoint(tr.right - 6, tr.top + 6), 2.5, flagColor, 1.0);
    setDirty(false);
}

bool ActionButton::poll()
{
    bool on = lit && lit(), f = flag && flag(), changed = on != shownLit || f != shownFlag;
    shownLit = on;
    shownFlag = f;
    if (label) {
        std::string t = label();
        if (t != text) text = std::move(t), changed = true;
    }
    return changed;
}

bool Toggle::poll() { return mark && mark() != shownMark; }

void ActionButton::onMouseDownEvent(MouseDownEvent& event)
{
    if (!event.buttonState.isLeft()) return;
    down = true;
    invalid();
    event.consumed = true;
}

void ActionButton::onMouseUpEvent(MouseUpEvent& event)
{
    if (!down) return;
    down = false;
    invalid();
    event.consumed = true;
    if (getViewSize().pointInside(event.mousePosition) && onClick) onClick();
}

void ActionButton::onMouseCancelEvent(MouseCancelEvent& event)
{
    down = false;
    invalid();
    event.consumed = true;
}

// ---- Painter -----------------------------------------------------------------------------
Painter::Painter(const CRect& r, Paint p, std::function<uint64_t()> sig) : CView(r), paint(std::move(p)), signature(std::move(sig))
{
}

void Painter::draw(CDrawContext* ctx)
{
    static const bool profile = std::getenv("GF_PROFILE") != nullptr;
    auto t0 = std::chrono::steady_clock::now();
    ctx->setDrawMode(kAntiAliasing | kNonIntegralMode);
    if (paint) paint(ctx, getViewSize());
    setDirty(false);
    if (profile) {
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        CRect r = getViewSize();
        if (ms > 2) std::fprintf(stderr, "paint %4.0f,%4.0f %4.0fx%4.0f: %.1f ms\n", r.left, r.top, r.getWidth(), r.getHeight(), ms);
    }
}

bool Painter::poll()
{
    if (!isVisible()) return false;
    if (always) return true;
    if (!signature) return false;
    uint64_t s = signature();
    if (s == shown) return false;
    shown = s;
    return true;
}

void Painter::onMouseDownEvent(MouseDownEvent& event)
{
    if (!onDown || !event.buttonState.isLeft()) return;
    alt = event.modifiers.has(ModifierKey::Alt);
    if (onDown(event.mousePosition, (int)event.clickCount, event.modifiers.has(ModifierKey::Shift))) {
        event.consumed = true;
        dragging = true;
        invalid();
    }
}

void Painter::onMouseMoveEvent(MouseMoveEvent& event)
{
    if (!dragging || !onDrag) return;
    onDrag(event.mousePosition);
    event.consumed = true;
    invalid();
}

void Painter::onMouseUpEvent(MouseUpEvent& event)
{
    if (!dragging) return;
    dragging = false;
    if (onUp) onUp();
    event.consumed = true;
    invalid();
}

void Painter::onMouseWheelEvent(MouseWheelEvent& event)
{
    if (!onWheel || event.deltaY == 0) return;
    double dy = (event.flags & MouseWheelEvent::DirectionInvertedFromDevice) ? -event.deltaY : event.deltaY;
    onWheel(event.mousePosition, dy);
    event.consumed = true;
    invalid();
}

// ---- SceneFader --------------------------------------------------------------------------
static constexpr double kSceneFaderPad = 64.0;

SceneFader::SceneFader(const CRect& r, EditorBase* e, ParamID id)
: ParamControl(r, e, id, kFixed, 0, "XFADE")
{
    horizontal = true;
}

double SceneFader::valueAt(CPoint p) const
{
    CRect r = getViewSize();
    double span = std::max(1.0, r.getWidth() - 2.0 * kSceneFaderPad);
    return std::clamp((p.x - (r.left + kSceneFaderPad)) / span, 0.0, 1.0);
}

void SceneFader::onMouseDownEvent(MouseDownEvent& event)
{
    if (!event.buttonState.isLeft()) return;
    event.consumed = true;
    if (event.clickCount >= 2) {
        gesture(0.5);
        return;
    }
    if (event.modifiers.has(ModifierKey::Alt)) {
        gesture(valueAt(event.mousePosition) < 0.5 ? 0.0 : 1.0);
        return;
    }
    beginEdit();
    dragging = true;
    startValue = getValue();
    startX = event.mousePosition.x;
    startY = event.mousePosition.y;
    double v = valueAt(event.mousePosition);
    if (!event.modifiers.has(ModifierKey::Shift) && std::fabs(v - 0.5) < 0.015) v = 0.5;
    edit(v);
    invalid();
}

void SceneFader::onMouseMoveEvent(MouseMoveEvent& event)
{
    if (!dragging) return;
    event.consumed = true;
    double v = valueAt(event.mousePosition);
    if (!event.modifiers.has(ModifierKey::Shift) && std::fabs(v - 0.5) < 0.015) v = 0.5;
    edit(v);
    invalid();
}

void SceneFader::draw(CDrawContext* c)
{
    const D::Style& S = D::style();
    c->setDrawMode(kAntiAliasing | kNonIntegralMode);
    CRect r = getViewSize();
    double xf = std::clamp((double)getValue(), 0.0, 1.0);
    bool hot = hover || dragging;
    CColor colA = S.accent;
    CColor colB = S.alt;

    // Recessed housing
    D::fillRound(c, r, 5, S.well);
    D::strokeRound(c, CRect(r).inset(0.5, 0.5), 5, hot ? D::mix(colA, colB, xf) : D::withAlpha(S.plateHi, 0.45), 1);

    const double trL = r.left + kSceneFaderPad;
    const double trR = r.right - kSceneFaderPad;
    const double cy = r.getCenter().y;
    const double thumbX = trL + xf * (trR - trL);

    // Groove
    CRect groove(trL, cy - 3.5, trR, cy + 3.5);
    D::fillRound(c, groove, 3.5, CColor(6, 5, 8));

    // Dual-side glowing fills
    if (thumbX > trL + 1) {
        CRect fa(trL, cy - 2.5, thumbX, cy + 2.5);
        D::fillRound(c, fa, 2.5, D::withAlpha(colA, 0.25 + 0.55 * (1.0 - xf)));
    }
    if (trR > thumbX + 1) {
        CRect fb(thumbX, cy - 2.5, trR, cy + 2.5);
        D::fillRound(c, fb, 2.5, D::withAlpha(colB, 0.25 + 0.55 * xf));
    }

    // Detent tick marks (0%, 25%, 50%, 75%, 100%)
    c->setLineWidth(1.0);
    for (int k = 0; k <= 4; k++) {
        double tx = trL + (trR - trL) * (k * 0.25);
        double hh = (k == 2) ? 9.0 : 5.0;
        c->setFrameColor(k == 2 ? D::withAlpha(S.text, 0.6) : D::withAlpha(S.dim, 0.4));
        c->drawLine(CPoint(tx, cy - hh), CPoint(tx, cy + hh));
    }

    // A / B live ratio readouts outside thumb travel
    int pctB = (int)std::lround(xf * 100.0);
    int pctA = 100 - pctB;
    char buf[16];
    std::snprintf(buf, sizeof buf, "A %d%%", pctA);
    D::text(c, CRect(r.left + 6, r.top, r.left + kSceneFaderPad - 12, r.bottom), buf, 10.5,
            D::mix(S.dim, colA, 1.0 - xf), 0);
    std::snprintf(buf, sizeof buf, "%d%% B", pctB);
    D::text(c, CRect(r.right - kSceneFaderPad + 12, r.top, r.right - 6, r.bottom), buf, 10.5,
            D::mix(S.dim, colB, xf), 2);

    // Machined crossfader thumb handle
    CRect thumb(thumbX - 11, r.top + 3, thumbX + 11, r.bottom - 3);
    D::gradientRound(c, thumb, 3.5, S.capTop, S.capBottom);
    D::strokeRound(c, CRect(thumb).inset(0.5, 0.5), 3.5, D::mix(colA, colB, xf), hot ? 1.4 : 1.0);
    c->setFrameColor(S.text);
    c->setLineWidth(2.0);
    c->drawLine(CPoint(thumbX, thumb.top + 4), CPoint(thumbX, thumb.bottom - 4));
    setDirty(false);
}

// ---- EditorBase --------------------------------------------------------------------------
EditorBase::EditorBase(SynthPlugin* p, int w, int h) : VSTGUIEditor(p), plug(p), width(w), height(h)
{
    ViewRect vr(0, 0, w, h + kSceneBarH);
    setRect(vr);
}

EditorBase::~EditorBase() = default;

bool PLUGIN_API EditorBase::open(void* parent, const PlatformType& platformType)
{
    if (frame) return false;
    frame = new CFrame(CRect(0, 0, width, height + kSceneBarH), this);
    frame->open(parent, platformType);
    // Top-level SceneBar header strip (styled with the active synth's D::Style).
    sceneBar(CRect(10, 6, width - 10, kSceneBarH - 2), frame);
    // All synth views live inside `body` shifted cleanly below the SceneBar.
    body = new CViewContainer(CRect(0, kSceneBarH, width, height + kSceneBarH));
    body->setTransparency(true);
    frame->addView(body);
    build(frame);
    plug->editorOpened(this);
    retarget();
    timer = makeOwned<CVSTGUITimer>([this](CVSTGUITimer*) { onTimer(); }, 33);
    return true;
}

void PLUGIN_API EditorBase::close()
{
    if (timer) timer->stop();
    timer = nullptr;
    plug->editorClosed(this);
    controls.clear();
    painters.clear();
    body = nullptr;
    if (frame) {
        frame->close();
        frame = nullptr;
    }
}

void EditorBase::registerControl(ParamControl* c) { controls.push_back(c); }

ParamID EditorBase::currentTag(const ParamControl* c)
{
    uint8_t inst = 0;
    const gf_param_t* p = plug->gfParam(c->base, &inst);
    bool perPart = p && p->scope == GF_SCOPE_PART;
    if (!p && c->base >= kRanger0 && c->base < kMidi0) { // midi-ranger's per-part settings: its Part n = ours
        const param_desc_t* d = param_find((uint16_t)(c->base - kRanger0), nullptr);
        perPart = d && d->scope == PARAM_SCOPE_PART;
    }
    if (!perPart) return c->base;
    int part = c->bind == kSelected ? plug->selectedPart() : c->bind == kStrip ? plug->partOffset() + c->strip : 0;
    return c->base + (ParamID)std::clamp(part, 0, kParts - 1);
}

void EditorBase::retarget()
{
    for (ParamControl* c : controls) {
        ParamID want = currentTag(c);
        if ((ParamID)c->getTag() != want) c->setTag((int32_t)want);
        if (!c->dragging) {
            c->setValue((float)plug->uiNorm(want));
            c->invalid();
        }
    }
    shownPart = plug->selectedPart();
    shownBank = plug->partOffset();
}

void EditorBase::forget(CView* v)
{
    controls.erase(std::remove(controls.begin(), controls.end(), v), controls.end());
    painters.erase(std::remove(painters.begin(), painters.end(), v), painters.end());
}

void EditorBase::paramChanged(ParamID tag)
{
    if (tag == plug->hostId("edit.part")) needRetarget = true;
}

void EditorBase::onTimer()
{
    if (!frame) return;
    plug->syncTimeline(); // the playheads as heard
    if (needRetarget || shownPart != plug->selectedPart() || shownBank != plug->partOffset()) {
        needRetarget = false;
        retarget();
    }
    for (ParamControl* c : controls) {
        if (c->dragging) continue;
        double v = plug->uiNorm((ParamID)c->getTag());
        if (std::fabs(v - c->getValue()) > 1e-7) {
            c->setValue((float)v);
            dirty(c);
        } else if (auto* t = dynamic_cast<Toggle*>(c); t && t->poll()) {
            dirty(t);
        } else if (auto* f = dynamic_cast<Fader*>(c); f && f->pollMeter()) {
            dirty(f); // a metered fader: its level moves without the value
        }
    }
    if (needSync) {
        needSync = false;
        if (frame) frame->invalid();
    }
    tick();
    for (Painter* p : painters)
        if (p->poll()) dirty(p);
}

// (Tried: coalescing a tick's dirty views into one bounding rect. Slower: CoreGraphics cost grows
// with the area redrawn, so each view invalidates just itself.)
void EditorBase::dirty(CView* v)
{
    if (v->isVisible()) v->invalid();
}

void EditorBase::valueChanged(CControl* c)
{
    if (!interceptEdit(c, 1)) plug->uiPerform((ParamID)c->getTag(), c->getValue());
}
void EditorBase::controlBeginEdit(CControl* c)
{
    if (!interceptEdit(c, 0)) plug->uiBegin((ParamID)c->getTag());
}
void EditorBase::controlEndEdit(CControl* c)
{
    if (!interceptEdit(c, 2)) plug->uiEnd((ParamID)c->getTag());
}

} // namespace gf
