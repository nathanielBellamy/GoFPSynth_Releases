//------------------------------------------------------------------------------
// gf_pages.cpp - Editor pieces every family synth shares (gf_editor.h, "shared pieces"): knob
// rows, UI-state knobs, and midi-ranger's drawer pages. Drawn through gf_draw, so they take the
// synth's Style (and its knob / button art).
//------------------------------------------------------------------------------
#include "gf_editor.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>

namespace gf {

using namespace VSTGUI;
namespace D = gf::draw;

Knob* EditorBase::knobAt(const CRect& cell, ParamID id, const char* label, double r, ValueShow show, double labelSize,
                         Bind bind, CViewContainer* into)
{
    double h = r * 2.5 + 6 + labelSize + (show == ValueShow::kAlways ? labelSize + 2 : 0);
    CRect kr(cell.left, cell.top, cell.right, cell.top + h);
    return add(new Knob(kr, this, id, bind, 0, label, r, show, labelSize), into);
}

void EditorBase::knobRow(const CRect& area, double top, double r, std::vector<std::pair<const char*, const char*>> keys,
                         ValueShow show, double labelSize, std::vector<CView*>* page)
{
    double w = area.getWidth() / keys.size();
    for (size_t i = 0; i < keys.size(); i++) {
        const char* key = keys[i].first;
        ParamID id = std::strncmp(key, "host:", 5) == 0     ? plug->hostId(key + 5)
                     : std::strncmp(key, "ranger:", 7) == 0 ? plug->rangerId(key + 7)
                                                             : plug->engineId(key, 0);
        CRect cell(area.left + i * w, top, area.left + (i + 1) * w, top);
        Knob* k = knobAt(cell, id, keys[i].second, r, show, labelSize);
        if (page) page->push_back(k);
    }
}

Painter* EditorBase::uiKnob(const CRect& r, const char* label, std::function<int()> get, std::function<void(int)> set,
                            int count, std::function<std::string(int)> fmt, std::vector<CView*>* page)
{
    struct Drag {
        double y0 = 0;
        int v0 = 0;
    };
    auto drag = std::make_shared<Drag>();
    auto* p = add(new Painter(
        r,
        [=](CDrawContext* c, const CRect& rr) {
            double rad = 17;
            CPoint ctr(rr.getCenter().x, rr.top + rad * 1.25 + 2);
            int v = get();
            D::knob(c, ctr, rad, count > 1 ? (double)v / (count - 1) : 0, false, 0, false);
            double ty = ctr.y + rad * 1.3 + 2;
            D::text(c, CRect(rr.left - 6, ty, rr.right + 6, ty + 15), label, 11, D::style().text);
            D::text(c, CRect(rr.left - 10, ty + 13, rr.right + 10, ty + 28), fmt(v), 11, D::style().accent);
        },
        [=]() { return (uint64_t)get(); }));
    p->onDown = [=](CPoint at, int, bool) {
        drag->y0 = at.y;
        drag->v0 = get();
        return true;
    };
    p->onDrag = [=](CPoint at) {
        int v = drag->v0 + (int)((drag->y0 - at.y) / 6);
        set(std::clamp(v, 0, count - 1));
    };
    p->onWheel = [=](CPoint, double dy) { set(std::clamp(get() + (dy > 0 ? 1 : -1), 0, count - 1)); };
    if (page) page->push_back(p);
    return p;
}

// ---- midi-ranger's pages ---------------------------------------------------------------------
// The selected part's arp / voicing, directly; TO SYNTH routes the part to the synth (port 1).
void EditorBase::arpPage(const CRect& kDrawer, std::vector<CView*>& page)
{
    double top = kDrawer.top + 40, r = 16, ls = 11;
    CRect arpArea(kDrawer.left + 16, 0, kDrawer.right - 120, 0);
    knobRow(arpArea, top, r,
            {{"ranger:part.plays", "PLAYS"}, {"ranger:part.rhythm", "RHYTHM"}, {"ranger:part.rate", "RATE"},
             {"ranger:part.gate", "GATE"}, {"ranger:part.strum", "STRUM"}, {"ranger:part.octave", "OCTAVE"},
             {"ranger:part.span", "SPAN"}, {"ranger:part.swing", "SWING"}, {"ranger:part.vintage", "VINTAGE"},
             {"ranger:part.drift", "DRIFT SPD"}},
            ValueShow::kAlways, ls, &page);
    auto* toSynth = add(new ActionButton(
        CRect(kDrawer.right - 112, kDrawer.top + 46, kDrawer.right - 18, kDrawer.top + 72), "TO SYNTH",
        [this]() {
            int part = plug->selectedPart(), ch = plug->partChannel(part);
            if (ch < GF_PARTS) plug->toggleDest(part, 1, ch);
        },
        [this]() {
            int part = plug->selectedPart();
            return plug->hasDest(part, 1, plug->partChannel(part));
        }));
    toSynth->textSize = 11;
    page.push_back(toSynth);
    auto* on = add(new Toggle(CRect(kDrawer.right - 112, kDrawer.top + 80, kDrawer.right - 18, kDrawer.top + 106), this,
                              plug->hostId("ranger.on"), kFixed, 0, "ARP OFF"));
    on->onText = "ARP ON";
    page.push_back(on);
    auto* hint = add(new Painter(CRect(kDrawer.right - 118, kDrawer.top + 110, kDrawer.right - 12, kDrawer.bottom - 10),
                                 [](CDrawContext* c, const CRect& rr) { D::text(c, rr, "PART -> SYNTH", 9, D::style().dim); }));
    hint->setMouseEnabled(false);
    page.push_back(hint);
}

void EditorBase::chordsPage(const CRect& kDrawer, std::vector<CView*>& page)
{
    CRect area(kDrawer.left + 16, 0, kDrawer.right - 16, 0);
    knobRow(area, kDrawer.top + 40, 16,
            {{"ranger:detect.mode", "MODE"}, {"ranger:detect.key", "KEY"}, {"ranger:detect.scale", "SCALE"},
             {"ranger:detect.reach", "REACH"}, {"ranger:part.inversion", "INVERSION"}, {"ranger:part.voices", "VOICES"},
             {"ranger:part.harmony", "HARMONY"}, {"ranger:part.harmony_mode", "HARM MODE"}, {"ranger:settle", "SETTLE"},
             {"ranger:latch", "HOLD"}, {"ranger:part.velocity", "VELOCITY"}},
            ValueShow::kAlways, 11, &page);
}

// midi-ranger's own panel (src/ui/panel.c), drawn on our LCD: page, part, chord, 5 settings.
void EditorBase::rangerPage(const CRect& kDrawer, std::vector<CView*>& page)
{
    mr_panel_host_t h = plug->panelHost();
    mr_panel_init(&panel, &h);
    mr_panel_set_page(&panel, (uint8_t)plug->rangerPage);
    // LCD | 5 encoders | PG < / PG > / ARP: the encoders end by the page buttons in a narrow drawer
    // (Formula Drum's), the LCD takes what's left
    const double bx = kDrawer.right - 66, encW = kDrawer.getWidth() < 800 ? 56 : 64;
    const double encX = std::min(kDrawer.left + 512, bx + 8 - MR_PANEL_KNOBS * encW);
    CRect lcdR(kDrawer.left + 22, kDrawer.top + 44, encX - 12, kDrawer.bottom - 16);
    auto* bezel = add(new Painter(lcdR, [](CDrawContext* c, const CRect& r) { D::lcdScreen(c, r); }));
    bezel->setMouseEnabled(false);
    page.push_back(bezel);
    auto* lcd = add(new Painter(
        lcdR,
        [this](CDrawContext* c, const CRect& r) {
            const D::Style& S = D::style();
            mr_panel_view_t v;
            mr_panel_view(&panel, &v);
            double d = 1.9;
            std::string head = std::string(v.title) + " " + std::to_string(v.page + 1) + "/" + std::to_string(v.pages);
            for (char& ch : head) ch = (char)std::toupper((unsigned char)ch);
            D::lcdText(c, CPoint(r.left + 8, r.top + 7), head, d, S.lcdOn);
            std::string part = v.part_page ? std::string(v.part) : std::string("ALL PARTS");
            for (char& ch : part) ch = (char)std::toupper((unsigned char)ch);
            std::string right = part + "  " + (v.status[0] ? v.status : "-"); // the chord keeps its case (Dm7)
            D::lcdText(c, CPoint(r.right - 8 - right.size() * D::lcdCharWidth(d), r.top + 7), right, d, S.lcdOn);
            double cw = (r.getWidth() - 16) / MR_PANEL_KNOBS;
            for (int k = 0; k < MR_PANEL_KNOBS; k++) {
                const mr_panel_cell_t& cell = v.cell[k];
                if (!cell.used) continue;
                double x = r.left + 8 + k * cw;
                auto upper = [](std::string t, size_t n) {
                    for (char& ch : t) ch = (char)std::toupper((unsigned char)ch);
                    return t.size() > n ? t.substr(0, n) : t;
                };
                size_t fitN = (size_t)std::max(3.0, (cw - 2) / D::lcdCharWidth(1.4)), fitV = (size_t)std::max(3.0, (cw - 2) / D::lcdCharWidth(1.6));
                std::string nm = upper(cell.name, std::min<size_t>(10, fitN)), val = upper(cell.value, std::min<size_t>(9, fitV));
                CColor col = k == v.touched ? S.accentHot : S.lcdOn;
                D::lcdText(c, CPoint(x, r.top + 36), nm, 1.4, D::withAlpha(col, 0.7), false);
                D::lcdText(c, CPoint(x, r.top + 56), val, 1.6, col, false);
            }
        },
        [this]() {
            mr_panel_view_t v;
            mr_panel_view(&panel, &v);
            return D::hashBytes(&v, sizeof v);
        }));
    lcd->setMouseEnabled(false);
    page.push_back(lcd);
    // 5 encoders (K2..K6)
    for (int k = 0; k < MR_PANEL_KNOBS; k++) {
        CRect er(encX + k * encW, kDrawer.top + 40, encX + (k + 1) * encW - 4, kDrawer.bottom - 8);
        struct Drag {
            double y = 0;
        };
        auto drag = std::make_shared<Drag>();
        auto* enc = add(new Painter(
            er,
            [this, k](CDrawContext* c, const CRect& r) {
                mr_panel_view_t v;
                mr_panel_view(&panel, &v);
                const mr_panel_cell_t& cell = v.cell[k];
                double rad = 17;
                CPoint ctr(r.getCenter().x, r.top + rad * 1.25 + 2);
                double val = cell.used && cell.count > 1 ? (double)cell.index / (cell.count - 1) : 0;
                D::knob(c, ctr, rad, val, false, cell.used && cell.count <= 16 ? cell.count - 1 : 0, k == v.touched);
                std::string nm = cell.used ? cell.name : "";
                D::text(c, CRect(r.left - 4, ctr.y + rad * 1.3 + 2, r.right + 4, ctr.y + rad * 1.3 + 16), nm, 10,
                        cell.used ? D::style().text : D::style().dim);
            },
            [this, k]() {
                mr_panel_view_t v;
                mr_panel_view(&panel, &v);
                return D::hashOf(v.cell[k]) ^ (uint64_t)(v.touched == k);
            }));
        enc->onDown = [drag](CPoint at, int, bool) {
            drag->y = at.y;
            return true;
        };
        enc->onDrag = [this, drag, k](CPoint at) {
            double dy = drag->y - at.y;
            int steps = (int)(dy / 10);
            if (steps) {
                mr_panel_encoder(&panel, (uint8_t)(k + 1), steps);
                drag->y -= steps * 10;
            }
        };
        enc->onWheel = [this, k](CPoint, double dy) { mr_panel_encoder(&panel, (uint8_t)(k + 1), dy > 0 ? 1 : -1); };
        page.push_back(enc);
    }
    auto pageStep = [this](int d) {
        mr_panel_encoder(&panel, MR_PANEL_ENC_PAGE, d);
        plug->rangerPage = panel.page;
    };
    page.push_back(add(new ActionButton(CRect(bx, kDrawer.top + 44, bx + 48, kDrawer.top + 70), "PG <", [=]() { pageStep(-1); })));
    page.push_back(add(new ActionButton(CRect(bx, kDrawer.top + 76, bx + 48, kDrawer.top + 102), "PG >", [=]() { pageStep(1); })));
    auto* on = add(new Toggle(CRect(bx - 4, kDrawer.top + 108, bx + 52, kDrawer.top + 130), this, plug->hostId("ranger.on"),
                              kFixed, 0, "ARP"));
    on->onText = "ON";
    page.push_back(on);
}

// ---- MOD: audio-reactive modulation (gf_mod.h) -------------------------------------------------
void EditorBase::modPage(const CRect& area, std::vector<CView*>& page, int exBase, const char* noun, double r,
                         ValueShow show, double labelSize)
{
    static const char* const kRows[GF_MOD_ROWS] = {"source", "band", "dest", "amount", "attack", "release", "thresh"};
    static const char* const kLabels[GF_MOD_ROWS] = {"SOURCE", "BAND", "DEST", "AMOUNT", "ATTACK", "RELEASE", "THRESH"};
    auto id = [this](int slot, int row) {
        char key[40];
        std::snprintf(key, sizeof key, "%smod%d.%s", slot >= GF_MOD_SLOTS ? "master." : "", slot % GF_MOD_SLOTS + 1, kRows[row]);
        return plug->engineId(key);
    };
    plug->modSlot = std::clamp(plug->modSlot, 0, 2 * GF_MOD_SLOTS - 1);
    // the slot's envelope (0..1), from the engine's meters
    auto env = [this, exBase](int slot) {
        int part = slot < GF_MOD_SLOTS ? std::clamp(plug->selectedPart(), 0, GF_PARTS - 1) : GF_MOD_MASTER;
        return plug->ex(exBase + GF_MOD_EX_ENV + part * GF_MOD_SLOTS + slot % GF_MOD_SLOTS);
    };

    // the slot's knobs (rebased when another slot is picked)
    auto knobs = std::make_shared<std::vector<Knob*>>();
    double kl = area.left + 4 * 40 + 14, kr = area.right - 132, w = (kr - kl) / (GF_MOD_ROWS + 1);
    for (int row = 0; row < GF_MOD_ROWS; row++) {
        CRect cell(kl + row * w, area.top + 4, kl + (row + 1) * w, area.top + 4);
        Knob* k = knobAt(cell, id(plug->modSlot, row), kLabels[row], r, show, labelSize,
                         plug->modSlot < GF_MOD_SLOTS ? kSelected : kFixed);
        knobs->push_back(k);
        page.push_back(k);
    }

    // the selected part's pre-fader copy to Out 2..8 (a sidechain key for another instance)
    if (const gf_param_t* outp = gf_param_by_key(plug->info().engine->params, "part.output")) {
        (void)outp;
        CRect cell(kl + GF_MOD_ROWS * w, area.top + 4, kl + (GF_MOD_ROWS + 1) * w, area.top + 4);
        page.push_back(knobAt(cell, plug->engineId("part.output"), "COPY OUT", r, show, labelSize, kSelected));
    }

    // slot buttons: 1..4 (the part's), M1..M4 (the master's)
    for (int s = 0; s < 2 * GF_MOD_SLOTS; s++) {
        CRect br(area.left + (s % GF_MOD_SLOTS) * 40, area.top + 6 + (s / GF_MOD_SLOTS) * 28,
                 area.left + (s % GF_MOD_SLOTS) * 40 + 36, area.top + 28 + (s / GF_MOD_SLOTS) * 28);
        std::string name = s < GF_MOD_SLOTS ? std::to_string(s + 1) : "M" + std::to_string(s - GF_MOD_SLOTS + 1);
        auto* b = add(new ActionButton(
            br, name,
            [this, s, knobs, id]() {
                plug->modSlot = s;
                for (int row = 0; row < GF_MOD_ROWS; row++)
                    (*knobs)[(size_t)row]->rebase(id(s, row), s < GF_MOD_SLOTS ? kSelected : kFixed);
                retarget();
                if (getFrameView()) getFrameView()->invalid();
            },
            [this, s]() { return plug->modSlot == s; }));
        b->textSize = 11;
        b->flag = [env, s]() { return env(s) > 0.002f; };
        b->flagColor = D::style().ledGreen;
        page.push_back(b);
    }
    // whose slots
    auto* who = add(new Painter(
        CRect(area.left, area.top + 64, area.left + 4 * 40 - 4, area.top + 80),
        [this, noun](CDrawContext* c, const CRect& rr) {
            std::string t = plug->modSlot >= GF_MOD_SLOTS ? "MASTER"
                                                          : std::string(noun) + " " + std::to_string(plug->selectedPart() + 1);
            D::text(c, rr, t, 11, D::style().accent);
        },
        [this]() { return (uint64_t)plug->modSlot << 8 | (uint64_t)(plug->selectedPart() & 0xFF); }));
    who->setMouseEnabled(false);
    page.push_back(who);
    auto* hint = add(new Painter(CRect(area.left, area.top + 80, area.left + 4 * 40 - 4, area.top + 94),
                                 [](CDrawContext* c, const CRect& rr) { D::text(c, rr, "IN 1-4: SIDECHAIN", 9, D::style().dim); }));
    hint->setMouseEnabled(false);
    page.push_back(hint);

    // meters: Sidechain 1..4 (dB), the slot's envelope
    auto* meters = add(new Painter(
        CRect(area.right - 126, area.top + 2, area.right, area.bottom),
        [this, exBase, env](CDrawContext* c, const CRect& rr) {
            static const char* const kNames[5] = {"IN1", "IN2", "IN3", "IN4", "ENV"};
            double cw = rr.getWidth() / 5, lh = 12;
            for (int i = 0; i < 5; i++) {
                double lit;
                if (i < GF_MOD_INS) {
                    float x = plug->ex(exBase + GF_MOD_EX_IN + i);
                    lit = x > 1e-5f ? std::clamp((20.0 * std::log10((double)x) + 48.0) / 48.0, 0.0, 1.0) : 0.0;
                } else {
                    lit = std::clamp((double)env(plug->modSlot), 0.0, 1.0);
                }
                CRect bar(rr.left + i * cw + cw * 0.25, rr.top + 2, rr.left + (i + 1) * cw - cw * 0.25, rr.bottom - lh - 2);
                D::ledLadder(c, bar, 8, lit, i < GF_MOD_INS);
                D::text(c, CRect(rr.left + i * cw - 2, rr.bottom - lh, rr.left + (i + 1) * cw + 2, rr.bottom), kNames[i], 9,
                        i < GF_MOD_INS ? D::style().text : D::style().accent);
            }
        },
        [this, exBase, env]() {
            uint64_t h = 0;
            for (int i = 0; i < GF_MOD_INS; i++) {
                float x = plug->ex(exBase + GF_MOD_EX_IN + i);
                int seg = x > 1e-5f ? (int)std::clamp((20.0 * std::log10((double)x) + 48.0) / 6.0, 0.0, 8.0) : 0;
                h = h * 16 + (uint64_t)seg;
            }
            return h * 16 + (uint64_t)std::clamp((int)(env(plug->modSlot) * 8.f + 0.5f), 0, 8);
        }));
    meters->setMouseEnabled(false);
    page.push_back(meters);
}

// ---- top-level Scenes crossfader bar ---------------------------------------------------------
void EditorBase::sceneBar(const CRect& bar, CViewContainer* into)
{
    const D::Style& S = D::style();
    const ParamID idA = plug->hostId("scene.a");
    const ParamID idB = plug->hostId("scene.b");
    const ParamID idEdit = plug->hostId("scene.edit");
    const ParamID idXfade = plug->hostId("scene.xfade");

    // Full-width top strip backdrop + plate housing matching the active synth's Style.
    add(new Painter(
            CRect(0, 0, width, kSceneBarH),
            [bar](CDrawContext* c, const CRect& r) {
                D::chassis(c, r);
                D::plate(c, bar, 91, false, 0);
            }),
        into);

    const double y0 = bar.top + 5, y1 = bar.bottom - 5;
    double x = bar.left + 10;
    auto take = [&](double w, double gap = 5) {
        CRect rc(x, y0, x + w, y1);
        x += w + gap;
        return rc;
    };

    // Title
    CRect rTitle = take(58, 6);
    add(new Painter(rTitle, [](CDrawContext* c, const CRect& r) {
            D::titleText(c, r, "SCENES", 12.5);
        }),
        into);

    // EDIT A button
    auto* edA = add(new ActionButton(
                        take(56, 5), "EDIT A",
                        [this, idEdit]() { plug->uiEdit(idEdit, 0.0); },
                        [this]() { return plug->sceneEditSide() == 0; }),
                    into);
    edA->litColor = S.accent;
    edA->textSize = 10.5;

    // Scene A slot stepper: < [A 01] >
    auto stepSlot = [this](ParamID id, int cur, int delta) {
        int next = (cur + GF_SCENE_COUNT + delta) % GF_SCENE_COUNT;
        plug->uiEdit(id, (double)next / (GF_SCENE_COUNT - 1));
    };
    add(new ActionButton(take(22, 2), "<", [this, idA, stepSlot]() { stepSlot(idA, plug->sceneSlotA(), -1); }), into)
        ->textSize = 11;
    auto* slotA = add(
        new Painter(
            take(52, 2),
            [this](CDrawContext* c, const CRect& r) {
                const D::Style& st = D::style();
                bool active = plug->sceneEditSide() == 0;
                D::fillRound(c, r, 4, st.well);
                D::strokeRound(c, CRect(r).inset(0.5, 0.5), 4, active ? st.accent : D::withAlpha(st.plateHi, 0.45));
                char buf[16];
                std::snprintf(buf, sizeof buf, "A %02d", plug->sceneSlotA() + 1);
                D::text(c, r, buf, 12.5, active ? st.accentHot : st.text);
            },
            [this]() { return (uint64_t)(plug->sceneSlotA() * 4 + plug->sceneEditSide()); }),
        into);
    slotA->onDown = [this, idEdit](CPoint, int, bool) {
        plug->uiEdit(idEdit, 0.0);
        return true;
    };
    slotA->onWheel = [this, idA, stepSlot](CPoint, double dy) { stepSlot(idA, plug->sceneSlotA(), dy > 0 ? 1 : -1); };
    add(new ActionButton(take(22, 12), ">", [this, idA, stepSlot]() { stepSlot(idA, plug->sceneSlotA(), 1); }), into)
        ->textSize = 11;

    // Right side packed right-to-left so the center SceneFader fills all remaining width.
    double rx = bar.right - 10;
    auto rtake = [&](double w, double gap = 5) {
        CRect rc(rx - w, y0, rx, y1);
        rx -= w + gap;
        return rc;
    };

    const char* modeTxt = plug->info().sceneMorph ? "MORPH" : "VOICE";
    CRect rMode = rtake(46, 6);
    add(new Painter(rMode, [modeTxt](CDrawContext* c, const CRect& r) {
            const D::Style& st = D::style();
            D::fillRound(c, r, 3, st.well);
            D::text(c, r, modeTxt, 9.5, st.dim);
        }),
        into);

    add(new ActionButton(rtake(36, 4), "B>A", [this]() { plug->copyScene(1, 0); }), into)->textSize = 10;
    add(new ActionButton(rtake(36, 8), "A>B", [this]() { plug->copyScene(0, 1); }), into)->textSize = 10;

    auto* edB = add(new ActionButton(
                        rtake(56, 5), "EDIT B",
                        [this, idEdit]() { plug->uiEdit(idEdit, 1.0); },
                        [this]() { return plug->sceneEditSide() == 1; }),
                    into);
    edB->litColor = S.alt;
    edB->textSize = 10.5;

    add(new ActionButton(rtake(22, 2), ">", [this, idB, stepSlot]() { stepSlot(idB, plug->sceneSlotB(), 1); }), into)
        ->textSize = 11;
    auto* slotB = add(
        new Painter(
            rtake(52, 2),
            [this](CDrawContext* c, const CRect& r) {
                const D::Style& st = D::style();
                bool active = plug->sceneEditSide() == 1;
                D::fillRound(c, r, 4, st.well);
                D::strokeRound(c, CRect(r).inset(0.5, 0.5), 4, active ? st.alt : D::withAlpha(st.plateHi, 0.45));
                char buf[16];
                std::snprintf(buf, sizeof buf, "B %02d", plug->sceneSlotB() + 1);
                D::text(c, r, buf, 12.5, active ? st.alt : st.text);
            },
            [this]() { return (uint64_t)(plug->sceneSlotB() * 4 + plug->sceneEditSide()); }),
        into);
    slotB->onDown = [this, idEdit](CPoint, int, bool) {
        plug->uiEdit(idEdit, 1.0);
        return true;
    };
    slotB->onWheel = [this, idB, stepSlot](CPoint, double dy) { stepSlot(idB, plug->sceneSlotB(), dy > 0 ? 1 : -1); };
    add(new ActionButton(rtake(22, 12), "<", [this, idB, stepSlot]() { stepSlot(idB, plug->sceneSlotB(), -1); }), into)
        ->textSize = 11;

    // Large horizontal crossfader filling the center span
    CRect rFader(x, y0, std::max(x + 120.0, rx), y1);
    add(new SceneFader(rFader, this, idXfade), into);
}

} // namespace gf
