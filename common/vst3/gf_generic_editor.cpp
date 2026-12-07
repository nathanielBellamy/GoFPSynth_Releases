// gf_generic_editor.cpp - see gf_generic_editor.h.
#include "gf_generic_editor.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

namespace gf {

using namespace VSTGUI;
namespace D = gf::draw;

static constexpr int kW = 1240;
static constexpr int kHeader = 150;
static constexpr int kKnobW = 84, kPlateH = 136, kGap = 8, kMargin = 10;
static constexpr int kRangerH = 136;

const D::Style& GenericEditor::defaultStyle()
{
    static const D::Style s = {
        CColor(20, 20, 22),    CColor(40, 40, 44),                        // chassis
        CColor(58, 58, 62),    CColor(120, 120, 128), CColor(26, 26, 30), // plate
        CColor(16, 16, 18),                                               // well
        CColor(230, 226, 218), CColor(236, 226, 206), CColor(140, 136, 130), // text
        CColor(255, 168, 48),  CColor(255, 214, 150), CColor(90, 56, 20), // accent: amber
        CColor(120, 200, 255),                                            // alt
        CColor(130, 235, 96),  CColor(255, 172, 52),                      // LEDs
        CColor(30, 20, 8),     CColor(255, 176, 64), CColor(80, 56, 20, 110), // LCD
        CColor(206, 160, 62),  CColor(26, 24, 20),                        // hazard
        CColor(60, 60, 64),    CColor(14, 14, 16),                        // caps
        CColor(5, 5, 6, 200),                                             // crack
        "DIN Alternate",       "DIN Alternate",
    };
    return s;
}

static std::string upper(std::string s)
{
    for (char& c : s) c = (char)std::toupper((unsigned char)c);
    return s;
}

static std::string two(int n)
{
    char b[8];
    std::snprintf(b, sizeof b, "%02d", n);
    return b;
}

GenericEditor::GenericEditor(SynthPlugin* p) : EditorBase(p, kW, 600)
{
    D::setStyle(defaultStyle());
    height = layoutHeight();
    ViewRect vr(0, 0, kW, height + kSceneBarH);
    setRect(vr);
}

// The table's settings in groups: per-part ones by key prefix, in table order; globals last.
std::vector<GenericEditor::Group> GenericEditor::groups() const
{
    std::vector<Group> g;
    Group master {"MASTER", {}};
    const gf_param_table_t* t = plug->engineTable();
    for (size_t i = 0; i < t->count; i++) {
        const gf_param_t* p = &t->params[i];
        if (p->flags & GF_PF_HIDDEN || std::strcmp(p->key, "part.patch") == 0) continue;
        if (p->scope != GF_SCOPE_PART) {
            master.params.push_back(p);
            continue;
        }
        std::string prefix(p->key, std::strcspn(p->key, "."));
        // osc1 / osc2 / osc stay apart; lfo, fenv, amp... each a plate
        std::string title = upper(prefix);
        if (title == "FENV") title = "FILTER ENV";
        if (title == "PART") title = "PART";
        if (g.empty() || g.back().title != title) g.push_back({title, {}});
        g.back().params.push_back(p);
    }
    // a plate holds at most 8: split big groups
    std::vector<Group> out;
    for (auto& grp : g) {
        for (size_t i = 0; i < grp.params.size(); i += 8) {
            Group part {grp.title, {}};
            for (size_t k = i; k < std::min(grp.params.size(), i + 8); k++) part.params.push_back(grp.params[k]);
            out.push_back(part);
        }
    }
    if (!master.params.empty()) out.push_back(master);
    return out;
}

int GenericEditor::layoutHeight()
{
    plates.clear();
    titles.clear();
    int x = kMargin, y = kHeader + kGap;
    for (const Group& g : groups()) {
        int w = (int)g.params.size() * kKnobW + 20;
        if (x + w > kW - kMargin) {
            x = kMargin;
            y += kPlateH + kGap;
        }
        plates.emplace_back(x, y, x + w, y + kPlateH);
        titles.push_back(g.title);
        x += w + kGap;
    }
    y += kPlateH + kGap;
    plates.emplace_back(kMargin, y, kW - kMargin, y + kRangerH); // midi-ranger
    titles.push_back("MIDI-RANGER");
    return y + kRangerH + kMargin;
}

void GenericEditor::build(CFrame*)
{
    const D::Style& S = D::style();
    std::vector<Group> gs = groups();
    auto* bgv = add(new Painter(CRect(0, 0, kW, height), [this, &S](CDrawContext* c, const CRect& r) {
        D::cached(c, r, bg, 3, [&](CDrawContext* cc) {
            D::chassis(cc, r);
            D::plate(cc, CRect(kMargin, kMargin, kW - kMargin, kHeader), 101, true, 0);
            D::titleText(cc, CRect(kMargin + 20, kMargin + 14, kMargin + 330, kMargin + 46), upper(plug->info().name), 26);
            D::text(cc, CRect(kMargin + 20, kMargin + 46, kMargin + 330, kMargin + 62), "GARDEN OF FORKING PATHS", 10, S.dim);
            D::lcdScreen(cc, CRect(360, 24, 820, 100));
            for (size_t i = 0; i < plates.size(); i++) {
                D::plate(cc, plates[i], (uint32_t)(200 + i), true, 0);
                D::titleText(cc, CRect(plates[i].left, plates[i].top + 6, plates[i].right, plates[i].top + 26), titles[i], 15);
            }
        });
    }));
    bgv->setMouseEnabled(false);

    // header: LCD and buttons
    auto* lcd = add(new Painter(
        CRect(360, 24, 820, 100),
        [this](CDrawContext* c, const CRect& r) {
            const D::Style& St = D::style();
            int part = plug->selectedPart(), patch = plug->patchOf(part);
            const Meters& m = plug->meters();
            std::string name = patch >= 0 && patch < plug->info().patchCount ? plug->info().patchNames[patch] : "-";
            D::lcdText(c, CPoint(r.left + 10, r.top + 8), "PATCH " + two(patch + 1) + "/" + two(plug->info().patchCount), 1.9,
                       St.lcdOn);
            std::string pt = "PART " + two(part + 1);
            D::lcdText(c, CPoint(r.right - 10 - pt.size() * D::lcdCharWidth(1.9), r.top + 8), pt, 1.9, St.lcdOn);
            D::lcdText(c, CPoint(r.left + 10, r.top + 26), name.substr(0, 20), 3.0, St.lcdOn, false);
            bool channels = plug->uiNorm(plug->hostId("input.mode")) >= 0.5;
            std::string l3 = (channels ? "CH " + two(plug->partChannel(part) + 1)
                                       : "LAYER " + two(__builtin_popcount(plug->enabledMask()))) +
                             "  VOX " +
                             two(m.chainsUsed.load()) + "/" + two(m.chainsTotal.load());
            if (plug->uiNorm(plug->hostId("ranger.on")) >= 0.5) {
                char chord[24];
                plug->chordName(chord, sizeof chord);
                l3 += std::string("  ARP ") + chord;
            }
            D::lcdText(c, CPoint(r.left + 10, r.bottom - 20), l3, 1.9, St.lcdOn);
        },
        [this]() {
            int part = plug->selectedPart();
            char chord[24];
            plug->chordName(chord, sizeof chord);
            uint64_t h = D::hashOf(part * 1000 + plug->patchOf(part));
            h = D::hashOf(plug->meters().chainsUsed.load(), h);
            h = D::hashOf(plug->uiNorm(plug->hostId("input.mode")) + 2 * plug->uiNorm(plug->hostId("ranger.on")), h);
            h = D::hashOf(plug->enabledMask(), h);
            return D::hashBytes(chord, std::strlen(chord), h);
        }));
    lcd->setMouseEnabled(false);
    auto patchStep = [this](int d) {
        int part = plug->selectedPart(), n = plug->info().patchCount;
        if (n > 0) plug->loadPatch(part, (plug->patchOf(part) + d + n) % n);
    };
    double bx = 840, by = 30;
    add(new ActionButton(CRect(bx, by, bx + 40, by + 26), "<", [=]() { patchStep(-1); }));
    add(new ActionButton(CRect(bx + 44, by, bx + 84, by + 26), ">", [=]() { patchStep(1); }));
    add(new ActionButton(CRect(bx + 100, by, bx + 140, by + 26), "<",
                         [this]() { plug->selectPart((plug->selectedPart() + kParts - 1) % kParts); }));
    add(new ActionButton(CRect(bx + 144, by, bx + 184, by + 26), ">",
                         [this]() { plug->selectPart((plug->selectedPart() + 1) % kParts); }));
    add(new ActionButton(CRect(bx + 200, by, bx + 270, by + 26), "SAVE", [this]() { plug->exportDialog(getFrameView()); }))
        ->textSize = 11;
    add(new ActionButton(CRect(bx + 274, by, bx + 344, by + 26), "LOAD", [this]() { plug->importDialog(getFrameView()); }))
        ->textSize = 11;
    auto lab = [&](CRect r, const char* t) {
        auto* p = add(new Painter(r, [t](CDrawContext* c, const CRect& rr) { D::text(c, rr, t, 9.5, D::style().dim); }));
        p->setMouseEnabled(false);
    };
    lab(CRect(bx, by + 28, bx + 84, by + 42), "PATCH");
    lab(CRect(bx + 100, by + 28, bx + 184, by + 42), "PART");
    lab(CRect(bx + 200, by + 28, bx + 344, by + 42), "SYSEX");
    auto* arp = add(new Toggle(CRect(bx, by + 56, bx + 96, by + 82), this, plug->hostId("ranger.on"), kFixed, 0, "ARP OFF"));
    arp->onText = "ARP ON";
    auto* kbd = add(new Toggle(CRect(bx + 102, by + 56, bx + 214, by + 82), this, plug->hostId("input.mode"), kFixed, 0,
                               "KEYS: LAYER"));
    kbd->onText = "KEYS: CH";
    auto* unsolo = add(new ActionButton(CRect(bx + 220, by + 56, bx + 298, by + 82), "UNSOLO",
                                        [this]() { plug->toggleUnsolo(); }, [this]() { return plug->soloMask() != 0; }));
    unsolo->textSize = 11;
    unsolo->litColor = kSoloColor;
    unsolo->label = [this]() { return plug->soloMask() == 0 && plug->soloMemory() ? "RESOLO" : "UNSOLO"; };
    unsolo->flag = [this]() { return plug->soloMask() == 0 && plug->soloMemory() != 0; };
    unsolo->flagColor = kSoloColor;
    // UNMUTE: the same for mutes (REMUTE brings them back)
    auto* unmute = add(new ActionButton(CRect(bx + 304, by + 56, bx + 382, by + 82), "UNMUTE",
                                        [this]() { plug->toggleUnmute(); },
                                        [this]() { return plug->mixMask("part.mute") != 0; }));
    unmute->textSize = 11;
    unmute->litColor = D::style().accent;
    unmute->label = [this]() { return plug->mixMask("part.mute") == 0 && plug->muteMemory() ? "REMUTE" : "UNMUTE"; };
    unmute->flag = [this]() { return plug->mixMask("part.mute") == 0 && plug->muteMemory() != 0; };
    unmute->flagColor = D::style().accent;

    // the engine's settings
    for (size_t i = 0; i < gs.size(); i++) {
        const CRect& pr = plates[i];
        for (size_t k = 0; k < gs[i].params.size(); k++) {
            const gf_param_t* p = gs[i].params[k];
            double x = pr.left + 10 + k * kKnobW;
            ParamID id = kEngine0 + p->id;
            std::string label = upper(p->short_name);
            if (p->kind == GF_KIND_TOGGLE) {
                auto* t = add(new Toggle(CRect(x + 6, pr.top + 50, x + kKnobW - 6, pr.top + 74), this, id, kSelected, 0, label));
                if (std::strcmp(p->key, "part.solo") == 0) // Cmd-click: solo only this part
                    t->onCmdClick = [this]() { plug->soloExclusive(plug->selectedPart()); };
            } else {
                add(new Knob(CRect(x, pr.top + 30, x + kKnobW, pr.bottom - 4), this, id, kSelected, 0, label, 17,
                             ValueShow::kAlways, 11));
            }
        }
    }

    // midi-ranger
    const CRect& rr = plates.back();
    static const std::pair<const char*, const char*> keys[] = {
        {"part.plays", "PLAYS"}, {"part.rhythm", "RHYTHM"}, {"part.rate", "RATE"},   {"part.gate", "GATE"},
        {"part.strum", "STRUM"}, {"part.octave", "OCTAVE"}, {"part.span", "SPAN"},   {"part.swing", "SWING"},
        {"detect.mode", "MODE"}, {"detect.key", "KEY"},     {"detect.scale", "SCALE"}};
    double w = (rr.getWidth() - 130) / 11.0;
    for (int k = 0; k < 11; k++) {
        double x = rr.left + 10 + k * w;
        add(new Knob(CRect(x, rr.top + 30, x + w, rr.bottom - 4), this, plug->rangerId(keys[k].first), kSelected, 0,
                     keys[k].second, 16, ValueShow::kAlways, 10.5));
    }
    auto* to = add(new ActionButton(
        CRect(rr.right - 116, rr.top + 44, rr.right - 14, rr.top + 70), "TO SYNTH",
        [this]() {
            int part = plug->selectedPart(), ch = plug->partChannel(part);
            if (ch < GF_PARTS) plug->toggleDest(part, 1, ch);
        },
        [this]() {
            int part = plug->selectedPart();
            return plug->hasDest(part, 1, plug->partChannel(part));
        }));
    to->textSize = 11;
}

void GenericEditor::tick()
{
    std::vector<ActionButton*> buttons;
    if (!getFrameView()) return;
    getFrameView()->getChildViewsOfType<ActionButton>(buttons, true);
    for (ActionButton* b : buttons)
        if (b->poll()) dirty(b);
}

} // namespace gf
