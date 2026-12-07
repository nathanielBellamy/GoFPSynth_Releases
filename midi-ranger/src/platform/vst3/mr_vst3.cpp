//------------------------------------------------------------------------------
// mr_vst3.cpp - midi-ranger as a VST3 MIDI effect.
//
// Thin on purpose: converts VST3 events <-> mr_plugin_event_t, and builds its
// parameters from the core's table (src/core/params.h) -> mr_plugin_set_param().
// All behaviour lives in src/platform/plugin/ (C,
// host-tested) and src/core/. See plan/02_vst3_plugin_testbed.md.
//
// Threading: every mr_plugin_* call happens on the audio thread inside
// process(). setState() (UI thread) only stores values; process() applies them.
//------------------------------------------------------------------------------
// Must come first: it renames IEditController::setState/getState with a macro
// while declaring its classes, which breaks if those headers were seen before.
#include "public.sdk/source/vst/vstsinglecomponenteffect.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bitset>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "base/source/fstreamer.h"
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivstmidicontrollers.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "public.sdk/source/main/pluginfactory.h"
#include "public.sdk/source/vst/vsteventshelper.h"
#include "public.sdk/source/vst/vstparameters.h"
#include "vstgui/plugin-bindings/vst3editor.h"
#include "vstgui/lib/cdrawcontext.h"
#include "vstgui/lib/cfileselector.h"
#include "vstgui/lib/cgradient.h"
#include "vstgui/lib/cgraphicspath.h"
#include "vstgui/lib/controls/cbuttons.h"
#include "vstgui/lib/controls/ccontrol.h"
#include "vstgui/lib/cframe.h"
#include "vstgui/lib/cvstguitimer.h"
#include "vstgui/lib/events.h"
#include "vstgui/uidescription/uiattributes.h"
#include "vstgui/uidescription/uidescription.h"

#include "mr_theme.h"

extern "C" {
#include "mr_scene_plugin.h"
#include "panel.h"
#include "settings.h"
}

#define MR_VERSION_STR "0.2.0"

namespace Steinberg::Vst::MidiRanger {

static const FUID kClassUID(0x8A1038ED, 0xEFA24AA8, 0x855A4BD2, 0x902FA8A4);

// Parameters come from the core's table (src/core/params.h): IDs, names, value
// counts and text. Only the ones this shell handles itself are named here, looked up by
// key (IDs get renumbered: plan/04 did, and a hard-coded panic ID went stale).
static const ParamID kBypass = param_by_key("bypass")->id;
static const ParamID kPanic = param_by_key("panic")->id;
static const ParamID kSceneXfade = param_by_key("scene.xfade")->id;
static const ParamID kSceneA = param_by_key("scene.a")->id;
static const ParamID kSceneB = param_by_key("scene.b")->id;
static const ParamID kSceneEdit = param_by_key("scene.edit")->id;
constexpr int32 kNumParams = PARAM_ID_END;

// A table parameter. Its plain value is the value *index* (0..count-1), as the SDK's
// RangeParameter and VSTGUI's menus both assume plain values move by 1 per step;
// the text ("50%", "1/16", "+7 st") comes from the table.
class TableParameter : public RangeParameter
{
public:
    TableParameter(const TChar* title, ParamID tag, const param_desc_t* d, int32 flags)
    : RangeParameter(title, tag, nullptr, 0, d->count - 1, 0, d->count - 1, flags), desc(d)
    {
    }
    void toString(ParamValue normalized, String128 string) const SMTG_OVERRIDE
    {
        char buf[64];
        param_format(desc, (uint8_t)std::lround(toPlain(normalized)), buf, sizeof buf);
        utf8ToTChar(string, buf);
    }
    bool fromString(const TChar* string, ParamValue& normalized) const SMTG_OVERRIDE
    {
        for (int k = 0; k < desc->count; k++) { // exact match on one of the value texts
            char buf[64];
            String128 t;
            param_format(desc, (uint8_t)k, buf, sizeof buf);
            utf8ToTChar(t, buf);
            if (std::char_traits<TChar>::compare(t, string, std::char_traits<TChar>::length(t) + 1) == 0) {
                normalized = toNormalized(k);
                return true;
            }
        }
        return false;
    }

    // UTF-8 -> UTF-16 (BMP only; enough for labels like "R \u2191")
    static void utf8ToTChar(String128 dst, const char* src)
    {
        size_t k = 0;
        for (const unsigned char* c = (const unsigned char*)src; *c && k < 127; k++) {
            if (*c < 0x80) {
                dst[k] = (TChar)*c++;
            } else if ((*c & 0xE0) == 0xC0 && c[1]) {
                dst[k] = (TChar)(((c[0] & 0x1F) << 6) | (c[1] & 0x3F));
                c += 2;
            } else if ((*c & 0xF0) == 0xE0 && c[1] && c[2]) {
                dst[k] = (TChar)(((c[0] & 0x0F) << 12) | ((c[1] & 0x3F) << 6) | (c[2] & 0x3F));
                c += 3;
            } else {
                dst[k] = (TChar)'?';
                c++;
            }
        }
        dst[k] = 0;
    }

private:
    const param_desc_t* desc;
};

// Saved-state format. During development, breaking changes are fine: older states
// load by parameter ID, but list values (stored normalized) may land on other entries.
// 6: chord memory follows the parameter values.
// 7: then the outs' patterns (M13): count, then per out { int32 bytes, settings_write_pattern }.
// 8: Rhythm gained "Sequence" (a list: older rhythm values may land elsewhere).
// 9: 8 outs: per-out parameter IDs renumbered (8 per setting), 8 patterns. Older states
//    load, but their per-out values land on other settings.
// 10: Transpose gained "Chord" (a list: older values may land elsewhere).
// 11: Rate (outs and ensemble) gained 1/2 ... 16 bars, at the front: rate values move.
// 12: 16 parts, destinations (plan/04).
constexpr int32 kStateVersion = 14; // 14: 16-slot global Scenes bank (A/B crossfader)
constexpr int kParts = PARAM_PARTS; // 16 parts (plan/04)
// MIDI controllers in (step 7): VST3 delivers CCs, pitch bend, channel pressure and program
// change as parameter changes. IMidiMapping maps each (channel, controller) to a hidden
// parameter; process() turns their changes back into MIDI at the exact sample.
constexpr ParamID kMidiMap0 = 1000;
constexpr int kMidiCtrls = kCtrlProgramChange + 1; // CC 0-127, aftertouch, pitch bend, program
constexpr ParamID kMidiMapEnd = kMidiMap0 + 16 * kMidiCtrls;
static_assert(kNumParams <= (int)kMidiMap0, "settings and MIDI-map parameter IDs overlap");

constexpr uint32 kMaxEventsIn = 1024;
constexpr uint32 kMaxEventsOut = 2048;

// The outs' patterns as the UI side sees them. Written by the audio thread after a
// pattern changes (and by setState), read by getState and the editor: a seqlock
// (readers retry if `seq` moved), writers take `lock` (the audio thread only tries).
struct PatternSnapshot {
    std::array<chord_pattern_t, kParts> pats {};
    std::atomic<uint32_t> seq {0};
    std::atomic_flag lock = ATOMIC_FLAG_INIT;

    bool tryWrite(const chord_pattern_t* const* src, bool wait)
    {
        while (lock.test_and_set(std::memory_order_acquire)) {
            if (!wait) return false;
        }
        seq.fetch_add(1, std::memory_order_acq_rel); // odd: writing
        for (int i = 0; i < kParts; i++) pats[i] = *src[i];
        seq.fetch_add(1, std::memory_order_release); // even: stable
        lock.clear(std::memory_order_release);
        return true;
    }
    void read(std::array<chord_pattern_t, kParts>& out) const
    {
        for (;;) {
            uint32_t a = seq.load(std::memory_order_acquire);
            if (a & 1u) continue;
            out = pats;
            std::atomic_thread_fence(std::memory_order_acquire);
            if (seq.load(std::memory_order_relaxed) == a) return;
        }
    }
};

class Plugin;
namespace th = MidiRangerTheme;

// The editor, themed: the .uidesc's colors and gradients come from the user's theme
// (mr_theme.h), written in before any view is built and again when the theme changes
// (then the open view is rebuilt).
class ThemedEditor : public VSTGUI::VST3Editor
{
public:
    ThemedEditor(EditController* c, VSTGUI::UTF8StringPtr view, VSTGUI::UTF8StringPtr xml)
    : VST3Editor(c, view, xml), shown(th::themeSerial())
    {
        th::applyTheme(getUIDescription());
    }
    // Rebuilds the view if the theme changed since (here or in another instance's editor).
    // Deferred when called from a mouse event; never call it from a view's own timer.
    void syncTheme()
    {
        if (shown == th::themeSerial()) return;
        shown = th::themeSerial();
        th::applyTheme(getUIDescription());
        requestRecreateView();
    }

private:
    unsigned shown;
};

// The backdrop of both templates (first view): the window's gradient and the outer plate.
// When a template is (re)built it re-binds the per-part controls (Plugin::retarget):
// VST3Editor builds them bound to Part 1, after a view swap or a theme change too.
class ChassisView : public VSTGUI::CView
{
public:
    ChassisView(const VSTGUI::CRect& r, Plugin* p) : CView(r), plug(p) {}
    void draw(VSTGUI::CDrawContext* ctx) override;
    bool attached(VSTGUI::CView* parent) override;

private:
    Plugin* plug;
    th::Cache cache; // the backdrop and every WellView's well: drawn once, then blitted
};

// A recessed panel behind a section of the editor: only marks the place. ChassisView
// paints the wells into its cached backdrop (a well of its own would repaint whenever a
// control on it changes).
class WellView : public VSTGUI::CView
{
public:
    explicit WellView(const VSTGUI::CRect& r) : CView(r) { setMouseEnabled(false); }
    void draw(VSTGUI::CDrawContext*) override { setDirty(false); }
};

// A section's colour (Theme::sec[hue]): a faint tint and a bar down its left edge. Like a
// well, it only marks the place: ChassisView paints it into the cached backdrop.
class TintView : public VSTGUI::CView
{
public:
    TintView(const VSTGUI::CRect& r, int h) : CView(r), hue(h) { setMouseEnabled(false); }
    void draw(VSTGUI::CDrawContext*) override { setDirty(false); }
    int hue;
};

// The logo (the theme's bitmap), fitted into the view.
class LogoView : public VSTGUI::CView
{
public:
    using CView::CView;
    void draw(VSTGUI::CDrawContext* ctx) override
    {
        th::logo(ctx, getViewSize());
        setDirty(false);
    }
};

// Top-level Scenes crossfader bar (16 slots, Edit A/B, A/B crossfader, Copy A>B / B>A, Load .syx).
class SceneBarView : public VSTGUI::CView
{
public:
    SceneBarView(const VSTGUI::CRect& r, Plugin* p) : CView(r), plug(p) {}
    void draw(VSTGUI::CDrawContext* ctx) override;
    uint64_t signature() const;
    void poll()
    {
        uint64_t sig = signature();
        if (sig == shown) return;
        shown = sig;
        invalid();
    }
    void onMouseDownEvent(VSTGUI::MouseDownEvent& event) override;
    void onMouseMoveEvent(VSTGUI::MouseMoveEvent& event) override;
    void onMouseUpEvent(VSTGUI::MouseUpEvent& event) override;
    void onMouseCancelEvent(VSTGUI::MouseCancelEvent& event) override;
    void onMouseWheelEvent(VSTGUI::MouseWheelEvent& event) override;
    bool attached(VSTGUI::CView* parent) override
    {
        timer = VSTGUI::makeOwned<VSTGUI::CVSTGUITimer>([this](VSTGUI::CVSTGUITimer*) { poll(); }, 50);
        return CView::attached(parent);
    }
    bool removed(VSTGUI::CView* parent) override
    {
        if (timer) timer->stop();
        timer = nullptr;
        return CView::removed(parent);
    }

private:
    enum Hit { kNone, kEditA, kPrevA, kSlotA, kNextA, kFader, kPrevB, kSlotB, kNextB, kEditB, kCopyAB, kCopyBA, kLoad };
    struct Layout {
        VSTGUI::CRect title, editA, prevA, slotA, nextA, fader, prevB, slotB, nextB, editB, copyAB, copyBA, load;
    };
    Layout layout() const;
    Hit hitAt(VSTGUI::CPoint p) const;
    double xfadeAt(double x) const;
    Plugin* plug;
    VSTGUI::SharedPointer<VSTGUI::CVSTGUITimer> timer;
    uint64_t shown = 0;
    bool dragging = false;
};

// The color theme switch: "Amber | Ice". A user preference for every instance, not a
// parameter (mr_theme.h).
class ThemeSwitchView : public VSTGUI::CView
{
public:
    ThemeSwitchView(const VSTGUI::CRect& r, Plugin* p) : CView(r), plug(p) {}
    void draw(VSTGUI::CDrawContext* ctx) override;
    void onMouseDownEvent(VSTGUI::MouseDownEvent& event) override;

private:
    VSTGUI::CRect half(int i) const;
    Plugin* plug;
};

// A momentary button (Rec, Undo, Clear, Fill, Panic): 1 while the mouse is down, 0 when
// it's released. (VSTGUI's kick-style CTextButton sends both at mouse-up, so the plug-in
// could see them in one block and miss the press; and Fill couldn't be held.)
class HoldButton : public VSTGUI::CTextButton
{
public:
    using CTextButton::CTextButton;
    VSTGUI::CMouseEventResult onMouseDown(VSTGUI::CPoint&, const VSTGUI::CButtonState& buttons) override
    {
        if (!(buttons & VSTGUI::kLButton)) return VSTGUI::kMouseEventNotHandled;
        beginEdit();
        value = getMax();
        valueChanged();
        invalid();
        return VSTGUI::kMouseEventHandled;
    }
    VSTGUI::CMouseEventResult onMouseUp(VSTGUI::CPoint&, const VSTGUI::CButtonState&) override
    {
        release();
        return VSTGUI::kMouseEventHandled;
    }
    VSTGUI::CMouseEventResult onMouseCancel() override
    {
        release();
        return VSTGUI::kMouseEventHandled;
    }
    VSTGUI::CMouseEventResult onMouseMoved(VSTGUI::CPoint&, const VSTGUI::CButtonState&) override
    {
        return VSTGUI::kMouseEventHandled; // held until released, wherever the mouse goes
    }

private:
    void release()
    {
        if (!isEditing()) return;
        value = getMin();
        valueChanged();
        invalid();
        endEdit();
    }
};

// "Export for board..." (not a parameter): the editor's button -> Plugin::exportForBoard.
struct ExportButtonListener : VSTGUI::IControlListener {
    explicit ExportButtonListener(Plugin* p) : plug(p) {}
    void valueChanged(VSTGUI::CControl* c) override;
    Plugin* plug;
};

// "Panel" / "Editor" (not parameters): swap the editor between its two templates.
struct SwapViewListener : VSTGUI::IControlListener {
    SwapViewListener(Plugin* p, const char* to) : plug(p), view(to) {}
    void valueChanged(VSTGUI::CControl* c) override;
    Plugin* plug;
    const char* view;
};

// The hardware panel (M16, src/ui/panel.c), on screen: the M-VAVE FM-1's controls, which
// the STM32 box copies. A screen (page, part, chord, 5 values) above 7 encoders: Part,
// the page's 5 knobs, Page. Drag a knob up/down or scroll over it; click a part or a page
// tab to jump there. Edits go through the host parameters, like the editor's own menus.
class PanelView : public VSTGUI::CView
{
public:
    PanelView(const VSTGUI::CRect& r, Plugin* p);
    void draw(VSTGUI::CDrawContext* ctx) override;
    // What it shows, hashed: the timer repaints only when it changes.
    uint64_t signature() const;
    void poll()
    {
        uint64_t sig = signature();
        if (sig == shown) return;
        shown = sig;
        invalid();
    }
    uint64_t shown = 0;
    void onMouseDownEvent(VSTGUI::MouseDownEvent& event) override;
    void onMouseMoveEvent(VSTGUI::MouseMoveEvent& event) override;
    void onMouseUpEvent(VSTGUI::MouseUpEvent& event) override;
    void onMouseCancelEvent(VSTGUI::MouseCancelEvent& event) override;
    void onMouseWheelEvent(VSTGUI::MouseWheelEvent& event) override;
    bool attached(VSTGUI::CView* parent) override
    {
        timer = VSTGUI::makeOwned<VSTGUI::CVSTGUITimer>([this](VSTGUI::CVSTGUITimer*) { poll(); }, 50);
        return CView::attached(parent);
    }
    bool removed(VSTGUI::CView* parent) override;
    static constexpr double kKnobR = 44, kPxPerStep = 12;

private:
    VSTGUI::CRect logoRect() const;
    // The top-level performance buttons under the logo: SOLO, MUTE (the selected part's) and
    // HOLD (global latch) on row 0, over UNSOLO ALL, UNMUTE ALL on row 1.
    enum { kMixSolo, kMixMute, kMixHold, kMixUnsolo, kMixUnmute, kMixButtons };
    VSTGUI::CRect mixRect(int b) const;
    void mixPress(int b);
    VSTGUI::CRect screenRect() const;
    VSTGUI::CRect trayRect() const;
    VSTGUI::CPoint knobCentre(int enc) const;
    VSTGUI::CRect partRect(int part) const;
    // A part's mute (k 0) / solo (k 1) light under its number: a button (Option-click: only this part)
    VSTGUI::CRect lightRect(int part, int k) const;
    VSTGUI::CRect tabRect(int page) const;
    int knobAt(VSTGUI::CPoint where) const;
    void turn(int enc, int delta);
    static uint8_t hostGet(void* ctx, uint16_t id);
    static void hostSet(void* ctx, uint16_t id, uint8_t index);
    static size_t hostStatus(void* ctx, char* buf, size_t cap);
    static const app_dest_t* hostDests(void* ctx, uint8_t* count);
    static void hostDestToggle(void* ctx, uint8_t part, uint8_t port, uint8_t ch);
    static void hostDestOctave(void* ctx, uint8_t part, uint8_t port, uint8_t ch, int delta);
    static size_t hostPortName(void* ctx, uint8_t port, char* buf, size_t cap);
    Plugin* plug;
    mr_panel_t panel;
    int dragKnob = -1;
    double dragY = 0;
    th::Cache backdrop; // the logo, the screen's bezel and glass, the tray
    VSTGUI::SharedPointer<VSTGUI::CVSTGUITimer> timer;
};

// Destinations (plan/04): where the selected part plays, as an Out 1-8 x channel 1-16 grid.
// Click a cell: on / off. Scroll over a lit one: its octave (-3..+3, shown in the cell).
// A bar along a cell's bottom: another part plays there too (allowed: their notes are
// counted, nothing hangs).
class DestGridView : public VSTGUI::CView
{
public:
    DestGridView(const VSTGUI::CRect& r, Plugin* p) : CView(r), plug(p) {}
    void draw(VSTGUI::CDrawContext* ctx) override;
    // What it shows, hashed: the timer repaints only when it changes.
    uint64_t signature() const;
    void poll()
    {
        uint64_t sig = signature();
        if (sig == shown) return;
        shown = sig;
        invalid();
    }
    uint64_t shown = 0;
    void onMouseDownEvent(VSTGUI::MouseDownEvent& event) override;
    void onMouseWheelEvent(VSTGUI::MouseWheelEvent& event) override;
    bool attached(VSTGUI::CView* parent) override
    {
        timer = VSTGUI::makeOwned<VSTGUI::CVSTGUITimer>([this](VSTGUI::CVSTGUITimer*) { poll(); }, 100);
        return CView::attached(parent);
    }
    bool removed(VSTGUI::CView* parent) override
    {
        if (timer) timer->stop();
        timer = nullptr;
        return CView::removed(parent);
    }
    static constexpr double kTitleH = 22, kHeaderH = 12, kLabelW = 26;

private:
    VSTGUI::CRect cellRect(int out, int ch) const;
    bool cellAt(VSTGUI::CPoint where, int& out, int& ch) const;
    Plugin* plug;
    VSTGUI::SharedPointer<VSTGUI::CVSTGUITimer> timer;
};

// The step grid (M13): the selected out's pattern (edit.out), a cell per step (bars of
// 16). Click a cell to add / remove a trig. Trigs are lit by accent, nudged by their
// micro-timing; the playhead and the recording state come from the audio thread.
class StepGridView : public VSTGUI::CView
{
public:
    StepGridView(const VSTGUI::CRect& r, Plugin* p) : CView(r), plug(p) {}
    void draw(VSTGUI::CDrawContext* ctx) override;
    // What it shows, hashed: the timer repaints only when it changes.
    uint64_t signature() const;
    void poll()
    {
        uint64_t sig = signature();
        if (sig == shown) return;
        shown = sig;
        invalid();
    }
    uint64_t shown = 0;
    void onMouseDownEvent(VSTGUI::MouseDownEvent& event) override;
    bool attached(VSTGUI::CView* parent) override
    {
        timer = VSTGUI::makeOwned<VSTGUI::CVSTGUITimer>([this](VSTGUI::CVSTGUITimer*) { poll(); }, 33);
        return CView::attached(parent);
    }
    bool removed(VSTGUI::CView* parent) override
    {
        if (timer) timer->stop();
        timer = nullptr;
        return CView::removed(parent);
    }
    static constexpr double kHeader = 22, kBarGap = 10;

private:
    // The step under a point in the view, or false.
    bool cellAt(VSTGUI::CPoint where, int& step) const;
    double cellW() const { return (getViewSize().getWidth() - 3 * kBarGap) / CHORD_PAT_MAX_STEPS; }
    double cellX(int step) const { return getViewSize().left + step * cellW() + (step / 16) * kBarGap; }
    Plugin* plug;
    VSTGUI::SharedPointer<VSTGUI::CVSTGUITimer> timer;
};

// UNSOLO / UNMUTE, beside the part mixer (like Fuzz Buck's): a click clears every solo / mute
// and remembers them; the next click, with none set (RESOLO / REMUTE, a lamp), brings them
// back. Ordinary part.solo / part.mute edits (mr_panel_mix_toggle); the memory is the
// plug-in's, shared with the panel's Mixer page.
class MixClearView : public VSTGUI::CView
{
public:
    MixClearView(const VSTGUI::CRect& r, Plugin* p) : CView(r), plug(p) {}
    void draw(VSTGUI::CDrawContext* ctx) override;
    uint64_t signature() const;
    void onMouseDownEvent(VSTGUI::MouseDownEvent& event) override;
    bool attached(VSTGUI::CView* parent) override
    {
        timer = VSTGUI::makeOwned<VSTGUI::CVSTGUITimer>(
            [this](VSTGUI::CVSTGUITimer*) {
                uint64_t sig = signature();
                if (sig != shown) shown = sig, invalid();
            },
            100);
        return CView::attached(parent);
    }
    bool removed(VSTGUI::CView* parent) override
    {
        if (timer) timer->stop();
        timer = nullptr;
        return CView::removed(parent);
    }

private:
    VSTGUI::CRect button(int k) const
    {
        const VSTGUI::CRect& r = getViewSize();
        double w = (r.getWidth() - 8) / 2;
        return VSTGUI::CRect(r.left + k * (w + 8), r.top, r.left + k * (w + 8) + w, r.bottom);
    }
    Plugin* plug;
    VSTGUI::SharedPointer<VSTGUI::CVSTGUITimer> timer;
    uint64_t shown = 0;
};

// The part mixer, under the Part selector (one strip per part, lined up with its segment):
// M(ute), S(olo), and a gain bar (0-150 %; drag, wheel, double-click = 100 %). Option-click
// M or S: only this part muted / soloed. It edits the part.mute / solo / gain parameters, so
// automation and MIDI learn work; parts silenced by someone's solo are drawn dim.
class MixerView : public VSTGUI::CView
{
public:
    MixerView(const VSTGUI::CRect& r, Plugin* p) : CView(r), plug(p) {}
    void draw(VSTGUI::CDrawContext* ctx) override;
    // What it shows, hashed: the timer repaints only when it changes.
    uint64_t signature() const;
    void poll()
    {
        uint64_t sig = signature();
        if (sig == shown) return;
        shown = sig;
        invalid();
    }
    uint64_t shown = 0;
    void onMouseDownEvent(VSTGUI::MouseDownEvent& event) override;
    void onMouseMoveEvent(VSTGUI::MouseMoveEvent& event) override;
    void onMouseUpEvent(VSTGUI::MouseUpEvent& event) override;
    void onMouseWheelEvent(VSTGUI::MouseWheelEvent& event) override;
    bool attached(VSTGUI::CView* parent) override
    {
        timer = VSTGUI::makeOwned<VSTGUI::CVSTGUITimer>([this](VSTGUI::CVSTGUITimer*) { poll(); }, 100);
        return CView::attached(parent);
    }
    bool removed(VSTGUI::CView* parent) override
    {
        if (timer) timer->stop();
        timer = nullptr;
        return CView::removed(parent);
    }
    static constexpr double kButtonH = 18, kGap = 4;

private:
    enum Hit { kNone, kMute, kSolo, kGain };
    double stripW() const { return getViewSize().getWidth() / CHORD_MAX_PARTS; }
    VSTGUI::CRect rect(int part, Hit what) const;
    Hit hitAt(VSTGUI::CPoint where, int& part) const;
    int gainAt(VSTGUI::CPoint where, int part) const; // the gain index under x
    Plugin* plug;
    VSTGUI::SharedPointer<VSTGUI::CVSTGUITimer> timer;
    int dragPart = -1; // dragging this part's gain bar
};

// Step editing (M13f): the selected step's fields (the core's step-field table) under the
// grid. Click a field for its menu; the mouse wheel steps it like a knob.
class StepEditView : public VSTGUI::CView
{
public:
    StepEditView(const VSTGUI::CRect& r, Plugin* p) : CView(r), plug(p) {}
    void draw(VSTGUI::CDrawContext* ctx) override;
    // What it shows, hashed: the timer repaints only when it changes.
    uint64_t signature() const;
    void poll()
    {
        uint64_t sig = signature();
        if (sig == shown) return;
        shown = sig;
        invalid();
    }
    uint64_t shown = 0;
    void onMouseDownEvent(VSTGUI::MouseDownEvent& event) override;
    void onMouseWheelEvent(VSTGUI::MouseWheelEvent& event) override;
    bool attached(VSTGUI::CView* parent) override
    {
        timer = VSTGUI::makeOwned<VSTGUI::CVSTGUITimer>([this](VSTGUI::CVSTGUITimer*) { poll(); }, 50);
        return CView::attached(parent);
    }
    bool removed(VSTGUI::CView* parent) override
    {
        if (timer) timer->stop();
        timer = nullptr;
        return CView::removed(parent);
    }
    static constexpr double kLabelW = 90, kGap = 8, kNameH = 15;

private:
    double fieldW(int f) const;
    VSTGUI::CRect fieldRect(int f) const;
    int fieldAt(VSTGUI::CPoint where) const;
    // The selected step's value of field f (false: no step selected).
    bool value(int f, uint8_t& index) const;
    Plugin* plug;
    VSTGUI::SharedPointer<VSTGUI::CVSTGUITimer> timer;
};

class Plugin : public SingleComponentEffect, public IMidiMapping, public VSTGUI::VST3EditorDelegate
{
public:
    OBJ_METHODS(Plugin, SingleComponentEffect)
    REFCOUNT_METHODS(SingleComponentEffect)
    tresult PLUGIN_API queryInterface(const TUID _iid, void** obj) SMTG_OVERRIDE // DEF_INTERFACE wants "_iid"
    {
        DEF_INTERFACE(IMidiMapping)
        return SingleComponentEffect::queryInterface(_iid, obj);
    }

    // IMidiMapping: CC 48 controls the Octatrack-style Scene Crossfader directly; every other
    // controller on every channel of our MIDI input -> a hidden parameter.
    tresult PLUGIN_API getMidiControllerAssignment(int32 busIndex, int16 channel,
                                                   CtrlNumber ctrl, ParamID& id) SMTG_OVERRIDE
    {
        if (busIndex != 0 || channel < 0 || channel > 15 || ctrl < 0 || ctrl >= kMidiCtrls) {
            return kResultFalse;
        }
        if (ctrl == (CtrlNumber)MR_SCENE_CC_XFADE) {
            id = kSceneXfade;
            return kResultTrue;
        }
        id = kMidiMap0 + (ParamID)(channel * kMidiCtrls + ctrl);
        return kResultTrue;
    }

    static FUnknown* createInstance(void*) { return (IAudioProcessor*)new Plugin; }

    Plugin()
    {
        mr_scene_plugin_init(&sp, audioSlots.data(), 44100);
        uiSlots = audioSlots;
        mirrorSlots = audioSlots;
        destCount = 0;
        const app_dest_t* d = mr_plugin_dests(mr_scene_plugin_active(&sp), &destCount); // the defaults
        std::copy(d, d + destCount, dests.begin());
        for (auto& v : pending) v.store(-1.0);
        for (auto& h : playheads) h.store(-1); // not playing until process() says so
    }

    tresult PLUGIN_API initialize(FUnknown* context) SMTG_OVERRIDE
    {
        tresult r = SingleComponentEffect::initialize(context);
        if (r != kResultOk) return r;

        addEventInput(STR16("MIDI In"), 16);
        // As many MIDI outputs as the STM32 box has DIN outs (plan/04): Out n = core port n.
        static const char16* const kOutNames[MR_PLUGIN_OUTS] = {
            STR16("MIDI Out 1"), STR16("MIDI Out 2"), STR16("MIDI Out 3"), STR16("MIDI Out 4"),
            STR16("MIDI Out 5"), STR16("MIDI Out 6"), STR16("MIDI Out 7"), STR16("MIDI Out 8")};
        for (const char16* name : kOutNames) addEventOutput(name, 16);
        // Audio passes through untouched, so midi-ranger can sit on any track.
        addAudioInput(STR16("Stereo In"), SpeakerArr::kStereo);
        addAudioOutput(STR16("Stereo Out"), SpeakerArr::kStereo);

        // Every setting, from the core's table: one VST3 parameter per instance.
        String128 title;
        for (size_t i = 0; i < param_count(); i++) {
            const param_desc_t* d = param_at(i);
            for (uint8_t inst = 0; inst < param_instances(d); inst++) {
                char name[64];
                param_title(d, inst, name, sizeof name);
                TableParameter::utf8ToTChar(title, name);
                // Panel state (which out the editor shows) is saved but not automated.
                int32 flags = (d->flags & PARAM_FLAG_PANEL) ? 0 : ParameterInfo::kCanAutomate;
                if (d->flags & PARAM_FLAG_BYPASS) flags |= ParameterInfo::kIsBypass;
                if (d->labels && !(d->flags & PARAM_FLAG_TOGGLE)) flags |= ParameterInfo::kIsList;
                auto* p = new TableParameter(title, (ParamID)(d->id + inst), d, flags);
                p->setNormalized(p->toNormalized(param_default(d, inst)));
                p->getInfo().defaultNormalizedValue = p->getNormalized();
                parameters.addParameter(p);
            }
        }
        for (int32 i = 0; i < kNumParams; i++) current[i].store(getParamNormalized((ParamID)i));
        // Hidden targets for MIDI controllers (never saved, never shown).
        for (int ch = 0; ch < 16; ch++) {
            for (int c = 0; c < kMidiCtrls; c++) {
                const char* what = c == kAfterTouch ? "Aftertouch" : c == kPitchBend ? "Pitch bend"
                                   : c == kCtrlProgramChange ? "Program" : nullptr;
                if (what) toTChar(title, "MIDI ch %d %s", ch + 1, what);
                else toTChar(title, "MIDI ch %d CC %d", ch + 1, c);
                parameters.addParameter(title, nullptr, c == kPitchBend ? 16383 : 127,
                                        c == kPitchBend ? 0.5 : 0.0,
                                        ParameterInfo::kIsHidden | ParameterInfo::kIsReadOnly,
                                        kMidiMap0 + (ParamID)(ch * kMidiCtrls + c));
            }
        }
        return kResultOk;
    }

    IPlugView* PLUGIN_API createView(FIDString name) SMTG_OVERRIDE
    {
        if (FIDStringsEqual(name, ViewType::kEditor)) {
            // Layout: resource/midi-ranger.uidesc (generated by gen_uidesc.py). Menus fill
            // themselves from the parameters' value strings.
            return new ThemedEditor(this, "view", "midi-ranger.uidesc");
        }
        return nullptr;
    }

    // One output at a time (like the hardware panel): every per-out control in the
    // .uidesc is bound to Out 1's instance; when "edit.out" changes, re-bind each to the
    // selected out's (param_edit_id). CControl::setTag makes VST3Editor move the
    // control to that parameter's listener, which refreshes its value.
    void didOpen(VSTGUI::VST3Editor* editor) SMTG_OVERRIDE
    {
        openEditor = editor;
        retarget();
        // Another instance's editor may change the theme: follow it (from a timer of ours,
        // not a view's, as the rebuild removes every view).
        themeTimer = VSTGUI::makeOwned<VSTGUI::CVSTGUITimer>([this](VSTGUI::CVSTGUITimer*) { themeChanged(); }, 250);
        // Test hooks (ctest vst3_editor): a selected step (as a right-click would), and what
        // "Export for board" would write, without the dialog.
        if (const char* step = std::getenv("MR_VST3_SELECT_STEP")) selStep = std::atoi(step);
        if (const char* list = std::getenv("MR_VST3_DESTS")) { // "part:port:channel:octave,..." (0-based part, ch)
            std::array<app_dest_t, APP_MAX_DESTS> d {};
            uint8_t n = 0;
            int part, port, ch, oct, used = 0;
            while (n < APP_MAX_DESTS && std::sscanf(list, "%d:%d:%d:%d%n", &part, &port, &ch, &oct, &used) == 4) {
                d[n++] = {(uint8_t)part, (uint8_t)port, (uint8_t)ch, (int8_t)oct};
                list += used;
                if (*list == ',') list++;
            }
            setDests(d.data(), n);
        }
        // ctest vst3_theme_switch: the theme changes while the editor is open (as another
        // instance's switch would do; not saved): the poll above rebuilds the view.
        if (const char* to = std::getenv("MR_VST3_SWITCH_THEME"))
            th::setTheme(std::strcmp(to, "ice") == 0 ? th::kIce : th::kAmber, false);
        if (const char* page = std::getenv("MR_VST3_PANEL_PAGE")) panelPage = std::atoi(page);
        if (std::getenv("MR_VST3_OPEN_PANEL")) showView("panel");
        if (const char* path = std::getenv("MR_VST3_EXPORT_PATH")) {
            std::vector<uint8_t> dump = boardDump();
            if (FILE* f = std::fopen(path, "wb")) {
                std::fwrite(dump.data(), 1, dump.size(), f);
                std::fclose(f);
            }
        }
    }
    void willClose(VSTGUI::VST3Editor*) SMTG_OVERRIDE
    {
        if (themeTimer) themeTimer->stop();
        themeTimer = nullptr;
        openEditor = nullptr;
    }
    // The theme changed (the switch, or another instance): rebuild the open view in it.
    void themeChanged()
    {
        if (openEditor) static_cast<ThemedEditor*>(openEditor)->syncTheme();
    }

    // Every way the selection changes on the controller side goes through here: the
    // selector (performEdit), the host, setState.
    tresult PLUGIN_API setParamNormalized(ParamID tag, ParamValue value) SMTG_OVERRIDE
    {
        tresult r = SingleComponentEffect::setParamNormalized(tag, value);
        if (loadingScene || inSetState) return r;
        if (tag == kEditPart) {
            retarget();
        } else if (tag == kSceneEdit || tag == kSceneA || tag == kSceneB) {
            onSceneFocusChange();
        } else if (tag < (ParamID)kNumParams && !isSceneParam(tag)) {
            uint8_t inst = 0;
            if (const param_desc_t* d = param_find((uint16_t)tag, &inst)) {
                if (d->apply != PARAM_APPLY_PLATFORM && d->count > 1) {
                    uint8_t slot = activeUiSlot();
                    param_set(d, &uiSlots[slot].cfg, inst, (uint8_t)std::lround(value * (d->count - 1)));
                    uiSlots[slot].used = 1;
                }
            }
        }
        return r;
    }

    static bool isSceneParam(ParamID id)
    {
        return id == kSceneXfade || id == kSceneA || id == kSceneB || id == kSceneEdit;
    }
    uint8_t activeUiSlot() const { return uiEditSide == 0 ? uiSceneA : uiSceneB; }
    uint8_t sceneSlotA() const { return uiSceneA; }
    uint8_t sceneSlotB() const { return uiSceneB; }
    uint8_t sceneEditSide() const { return uiEditSide; }
    double sceneXfade() const { return const_cast<Plugin*>(this)->getParamNormalized(kSceneXfade); }
    bool sceneSlotUsed(uint8_t s) const { return s < MR_SCENE_COUNT && uiSlots[s].used != 0; }

    void copyScene(uint8_t fromSide, uint8_t toSide)
    {
        fromSide = fromSide ? 1u : 0u;
        toSide = toSide ? 1u : 0u;
        pullMirrorSlots();
        captureUiIntoSlot(activeUiSlot());
        uint8_t src = fromSide == 0 ? uiSceneA : uiSceneB;
        uint8_t dst = toSide == 0 ? uiSceneA : uiSceneB;
        uiSlots[dst] = uiSlots[src];
        uiSlots[dst].used = 1;
        pushPendingSlot(dst);
        if (dst == activeUiSlot()) loadSlotIntoUi(dst);
        setDirty(true);
    }

    void importSceneSysex(VSTGUI::CFrame* frame)
    {
        if (!frame) return;
        auto* sel = VSTGUI::CNewFileSelector::create(frame, VSTGUI::CNewFileSelector::kSelectFile);
        if (!sel) return;
        sel->setTitle("Load Scene (.syx)");
        sel->addFileExtension(VSTGUI::CFileExtension("SysEx", "syx"));
        sel->run([this](VSTGUI::CNewFileSelector* s) {
            if (s->getNumSelectedFiles() == 0) return;
            FILE* f = std::fopen(s->getSelectedFile(0), "rb");
            if (!f) return;
            std::vector<uint8_t> buf(SETTINGS_DUMP_MAX);
            buf.resize(std::fread(buf.data(), 1, buf.size(), f));
            std::fclose(f);
            mr_scene_t loaded {};
            param_default_config(&loaded.cfg);
            mr_plugin_default_dests(&loaded.cfg);
            if (!mr_scene_from_sysex(&loaded, buf.data(), buf.size())) return;
            uint8_t slot = activeUiSlot();
            uiSlots[slot] = loaded;
            uiSlots[slot].used = 1;
            pushPendingSlot(slot);
            loadSlotIntoUi(slot);
            setDirty(true);
        });
        sel->forget();
    }

    void uiPerformNorm(ParamID id, double v)
    {
        v = std::clamp(v, 0.0, 1.0);
        setParamNormalized(id, v);
        performEdit(id, v);
    }

    // The out the editor shows (0-based): the controller's value, like the controls.
    int editPart() const
    {
        const param_desc_t* d = param_by_key("edit.part");
        return (int)std::lround(const_cast<Plugin*>(this)->getParamNormalized(kEditPart) * (d->count - 1));
    }

    void retarget()
    {
        if (!openEditor || !openEditor->getFrame()) return;
        uint8_t sel = (uint8_t)editPart();
        std::vector<VSTGUI::CControl*> controls;
        openEditor->getFrame()->getChildViewsOfType<VSTGUI::CControl>(controls, true);
        for (VSTGUI::CControl* c : controls) {
            int32 tag = c->getTag();
            if (tag < 0 || tag >= kNumParams) continue;
            const param_desc_t* d = param_find((uint16_t)tag, nullptr);
            if (!d || d->scope != PARAM_SCOPE_PART) continue;
            int32 want = param_edit_id(d, sel);
            if (want == tag) continue;
            c->setTag(want);
            if (Parameter* p = getParameterObject((ParamID)want)) p->changed(); // refresh now, not next idle
        }
    }

    // VST3EditorDelegate: the .uidesc names a "StepGrid" custom view.
    VSTGUI::CView* createCustomView(VSTGUI::UTF8StringPtr name, const VSTGUI::UIAttributes& attributes,
                                    const VSTGUI::IUIDescription*, VSTGUI::VST3Editor*) SMTG_OVERRIDE
    {
        if (!name) return nullptr;
        VSTGUI::CPoint origin, size;
        attributes.getPointAttribute("origin", origin);
        attributes.getPointAttribute("size", size);
        if (std::strcmp(name, "StepGrid") == 0) return new StepGridView(VSTGUI::CRect(origin, size), this);
        if (std::strcmp(name, "StepEdit") == 0) return new StepEditView(VSTGUI::CRect(origin, size), this);
        if (std::strcmp(name, "HoldButton") == 0) {
            // title, look and control-tag (its parameter) come from the .uidesc
            return new HoldButton(VSTGUI::CRect(origin, size), nullptr, -1, "");
        }
        if (std::strcmp(name, "Panel") == 0) return new PanelView(VSTGUI::CRect(origin, size), this);
        if (std::strcmp(name, "DestGrid") == 0) return new DestGridView(VSTGUI::CRect(origin, size), this);
        if (std::strcmp(name, "Mixer") == 0) return new MixerView(VSTGUI::CRect(origin, size), this);
        if (std::strcmp(name, "MixClear") == 0) return new MixClearView(VSTGUI::CRect(origin, size), this);
        if (std::strcmp(name, "Chassis") == 0) return new ChassisView(VSTGUI::CRect(origin, size), this);
        if (std::strcmp(name, "Well") == 0) return new WellView(VSTGUI::CRect(origin, size));
        if (std::strncmp(name, "Tint", 4) == 0)
            return new TintView(VSTGUI::CRect(origin, size), std::clamp(std::atoi(name + 4), 0, th::kSections - 1));
        if (std::strcmp(name, "Logo") == 0) return new LogoView(VSTGUI::CRect(origin, size));
        if (std::strcmp(name, "SceneBar") == 0) return new SceneBarView(VSTGUI::CRect(origin, size), this);
        if (std::strcmp(name, "ThemeSwitch") == 0) return new ThemeSwitchView(VSTGUI::CRect(origin, size), this);
        if (std::strcmp(name, "PanelButton") == 0)
            return new VSTGUI::CTextButton(VSTGUI::CRect(origin, size), &toPanel, -1, "Panel");
        if (std::strcmp(name, "EditorButton") == 0)
            return new VSTGUI::CTextButton(VSTGUI::CRect(origin, size), &toEditor, -1, "Editor");
        if (std::strcmp(name, "ExportButton") == 0) {
            // styled by the .uidesc; the click comes to us, not to a parameter
            return new VSTGUI::CTextButton(VSTGUI::CRect(origin, size), &exportListener, -1, "Export for board...");
        }
        return nullptr;
    }

    // "Export for board" (UI thread): this setup, as the STM32 box should run it, plus every
    // out's pattern, as a .syx file any SysEx tool (or tools/midi_term.py --send) can send.
    std::vector<uint8_t> boardDump() const
    {
        std::array<uint8_t, kNumParams> values {};
        for (size_t i = 0; i < param_count(); i++) {
            const param_desc_t* d = param_at(i);
            for (uint8_t inst = 0; inst < param_instances(d); inst++) { // what the editor shows
                ParamValue v = const_cast<Plugin*>(this)->getParamNormalized((ParamID)(d->id + inst));
                values[d->id + inst] = (uint8_t)std::lround(v * (d->count - 1));
            }
        }
        app_config_t cfg;
        mr_plugin_board_config(&cfg, values.data(), values.size(), dests.data(), destCount);
        std::array<chord_pattern_t, kParts> pats;
        snapshot.read(pats);
        std::vector<uint8_t> dump(SETTINGS_DUMP_MAX);
        dump.resize(settings_dump_sysex(&cfg, pats.data(), (app_mask_t)((1u << kParts) - 1u), dump.data(),
                                        dump.size()));
        return dump;
    }

    void exportForBoard(VSTGUI::CFrame* frame)
    {
        std::vector<uint8_t> dump = boardDump();
        if (dump.empty() || !frame) return;
        auto* sel = VSTGUI::CNewFileSelector::create(frame, VSTGUI::CNewFileSelector::kSelectSaveFile);
        if (!sel) return;
        sel->setTitle("Export for board (SysEx)");
        sel->setDefaultSaveName("midi-ranger.syx");
        sel->addFileExtension(VSTGUI::CFileExtension("SysEx", "syx"));
        sel->run([dump](VSTGUI::CNewFileSelector* s) {
            if (s->getNumSelectedFiles() == 0) return;
            if (FILE* f = std::fopen(s->getSelectedFile(0), "wb")) {
                std::fwrite(dump.data(), 1, dump.size(), f);
                std::fclose(f);
            }
        });
        sel->forget();
    }

    // ---- destinations, for the grid (UI thread) ----------------------------
    const app_dest_t* destList(uint8_t& n) const
    {
        n = destCount;
        return dests.data();
    }
    // `out` 0-based (Out 1 = port 1); `part` -1 = the part being edited.
    void toggleDest(int out, int ch, int part = -1)
    {
        std::array<app_dest_t, APP_MAX_DESTS> d = dests;
        uint8_t n = destCount;
        app_dest_toggle(d.data(), &n, (uint8_t)(part < 0 ? editPart() : part), (uint8_t)(out + 1), (uint8_t)ch);
        setDests(d.data(), n);
        setDirty(true); // not a parameter: tell the host the project changed
    }
    void shiftDestOctave(int out, int ch, int delta, int part = -1)
    {
        std::array<app_dest_t, APP_MAX_DESTS> d = dests;
        if (!app_dest_octave(d.data(), destCount, (uint8_t)(part < 0 ? editPart() : part), (uint8_t)(out + 1),
                             (uint8_t)ch, delta))
            return;
        setDests(d.data(), destCount);
        setDirty(true);
    }

    // ---- for the panel (UI thread) ----------------------------------------
    // The editor's two templates: "view" (every setting) and "panel" (the hardware's controls).
    void showView(const char* name)
    {
        if (openEditor) openEditor->exchangeView(name);
    }
    // A parameter's index as the editor shows it (the controller's value).
    uint8_t uiParam(uint16_t id)
    {
        const param_desc_t* d = param_find(id, nullptr);
        if (!d || d->count < 2) return 0;
        return (uint8_t)std::lround(getParamNormalized(id) * (d->count - 1));
    }
    // An edit from the panel, the way a control makes one: the host hears it (automation,
    // undo) and the controls bound to it follow.
    void uiEdit(uint16_t id, uint8_t index)
    {
        const param_desc_t* d = param_find(id, nullptr);
        if (!d || d->count < 2) return;
        ParamValue v = (double)index / (d->count - 1);
        beginEdit(id);
        setParamNormalized(id, v);
        performEdit(id, v);
        endEdit(id);
    }
    // A drag (the mixer's gain bar): one gesture for the host, many values.
    void uiBegin(uint16_t id) { beginEdit(id); }
    void uiPerform(uint16_t id, uint8_t index)
    {
        const param_desc_t* d = param_find(id, nullptr);
        if (!d || d->count < 2) return;
        ParamValue v = (double)index / (d->count - 1);
        setParamNormalized(id, v);
        performEdit(id, v);
    }
    void uiEnd(uint16_t id) { endEdit(id); }
    // The chord being played, from the audio thread (publishPatterns).
    size_t chordName(char* buf, size_t cap) const
    {
        uint64_t h = harmonyNow.load(std::memory_order_relaxed);
        chord_harmony_t hm {};
        hm.count = (uint8_t)(h & 0xFF);
        hm.root = (uint8_t)(h >> 8);
        hm.inversion = (int8_t)(uint8_t)(h >> 16);
        for (int i = 0; i < CHORD_MAX_VOICES; i++) hm.intervals[i] = (uint8_t)(h >> (24 + 8 * i));
        return mr_panel_chord_name(&hm, buf, cap);
    }
    int panelPage = 0; // UI state: the panel's page survives swapping views
    // What UNSOLO [0] / UNMUTE [1] cleared (the editor's buttons and the panel's share it)
    uint16_t mixMemory[2] = {0, 0};
    // The panel's host functions on this plug-in's UI values (the editor's own mixer buttons)
    mr_panel_host_t mixHost()
    {
        mr_panel_host_t h {};
        h.ctx = this;
        h.get = [](void* c, uint16_t id) { return static_cast<Plugin*>(c)->uiParam(id); };
        h.set = [](void* c, uint16_t id, uint8_t i) { static_cast<Plugin*>(c)->uiEdit(id, i); };
        return h;
    }

    // ---- for the step grid (UI thread) -----------------------------------
    void readPatterns(std::array<chord_pattern_t, kParts>& out) const { snapshot.read(out); }
    uint32_t patternSeq() const { return snapshot.seq.load(std::memory_order_acquire); } // moves on every change
    int patternLength(int out) const { return 1 + paramIndex(param_by_key("part.pat_length"), out); }
    bool onPatternClock(int out) const
    {
        return paramIndex(param_by_key("part.clock"), out) == CHORD_CLOCK_PATTERN ||
               paramIndex(param_by_key("part.rhythm"), out) == CHORD_RHYTHM_SEQ;
    }
    int selectedOut() const { return editPart(); } // the part being edited
    int playhead(int out) const { return playheads[out].load(); }
    int recState(int& armedOut) const
    {
        armedOut = recArmed.load();
        return recStateNow.load();
    }
    void toggleStep(int out, int step) { queueEdit(out, step, kToggle, 0); }
    void setStepField(int out, int step, int field, int index) { queueEdit(out, step, field, index); }
    // The step being edited (UI state; -1 = none) and the selected out's step length.
    int selectedStep() const { return selStep; }
    void selectStep(int step) { selStep = step; }
    uint32_t stepTicks(int out) const
    {
        int r = paramIndex(param_by_key("part.rate"), out);
        return chord_rate_ticks[r >= 0 && r < CHORD_NUM_RATES ? r : CHORD_RATE_DEFAULT];
    }
    bool playsSequence(int out) const { return paramIndex(param_by_key("part.rhythm"), out) == CHORD_RHYTHM_SEQ; }

    tresult PLUGIN_API setupProcessing(ProcessSetup& setup) SMTG_OVERRIDE
    {
        // Not processing now, so touching `sp` here is safe.
        mr_scene_plugin_set_sample_rate(&sp, (uint32_t)std::lround(setup.sampleRate));
        return SingleComponentEffect::setupProcessing(setup);
    }

    tresult PLUGIN_API setActive(TBool state) SMTG_OVERRIDE
    {
        if (!state) {
            // Note-offs for everything sounding go out on the next process call.
            mr_scene_plugin_panic(&sp);
        }
        return SingleComponentEffect::setActive(state);
    }

    tresult PLUGIN_API canProcessSampleSize(int32 size) SMTG_OVERRIDE
    {
        return (size == kSample32 || size == kSample64) ? kResultTrue : kResultFalse;
    }

    tresult PLUGIN_API setBusArrangements(SpeakerArrangement* ins, int32 numIns,
                                          SpeakerArrangement* outs, int32 numOuts) SMTG_OVERRIDE
    {
        if (numIns == 1 && numOuts == 1 && ins[0] == outs[0]) {
            return SingleComponentEffect::setBusArrangements(ins, numIns, outs, numOuts);
        }
        return kResultFalse;
    }

    tresult PLUGIN_API process(ProcessData& data) SMTG_OVERRIDE
    {
        applyPendingState();
        applyEdits();
        readParameterChanges(data.inputParameterChanges);

        readTransport(data.processContext);

        IEventList* outList = data.outputEvents;
        // Controllers first (collected by readParameterChanges), then notes; sorted together.
        std::copy(ctrlEvents.begin(), ctrlEvents.begin() + nCtrl, inEvents.begin());
        uint32 nIn = readEvents(data.inputEvents, nCtrl);

        if (bypassed) {
            // Bypass = as if we weren't there: input events straight through.
            if (outList) {
                forwardRaw(data.inputEvents, outList);
                writeEvents(outList, ctrlEvents.data(), nCtrl);
            }
        } else {
            if (leftBypass) {
                releaseBypassNotes(outList);
                leftBypass = false;
            }
            uint32 n = mr_scene_plugin_process(&sp, inEvents.data(), nIn, (uint32)data.numSamples,
                                               outEvents.data(), kMaxEventsOut);
            mr_plugin_t* act = mr_scene_plugin_active(&sp);
            currentMemory.store(packMemory(*mr_plugin_memory(act))); // for getState
            if (outList) writeEvents(outList, outEvents.data(), n);
            if (act->params_changed) {
                reportCoreChanges(data.outputParameterChanges);
                audioMirrorMask |= (uint16_t)(1u << mr_scene_plugin_active_slot(&sp));
            }
            if (audioMirrorMask && !sceneLock.test_and_set(std::memory_order_acquire)) {
                for (uint8_t s = 0; s < MR_SCENE_COUNT; s++) {
                    if ((audioMirrorMask >> s) & 1u) {
                        mr_scene_plugin_save_slot(&sp, s, &mirrorSlots[s]);
                    }
                }
                mirrorSlotMask.fetch_or(audioMirrorMask, std::memory_order_release);
                audioMirrorMask = 0;
                sceneLock.clear(std::memory_order_release);
            }
        }
        publishPatterns();

        passAudio(data);
        return kResultOk;
    }

    tresult PLUGIN_API setState(IBStream* state) SMTG_OVERRIDE
    {
        IBStreamer s(state, kLittleEndian);
        int32 version = 0;
        if (!s.readInt32(version) || version < 1) return kResultFalse;
        int32 count = 0;
        if (!s.readInt32(count)) return kResultFalse;
        inSetState = true;
        for (int32 i = 0; i < count; i++) {
            double v = 0;
            if (!s.readDouble(v)) {
                inSetState = false;
                return kResultFalse;
            }
            if (i < kNumParams && i != kPanic) {
                pending[i].store(v);
                current[i].store(v);
                SingleComponentEffect::setParamNormalized((ParamID)i, v); // keep the host's view in sync
            }
        }
        chord_shape_t loadedMem {};
        if (version >= 6) {
            int32 n = 0;
            if (s.readInt32(n) && n >= 0 && n <= CHORD_MAX_VOICES) {
                loadedMem.count = (uint8_t)n;
                for (int32 i = 0; i < CHORD_MAX_VOICES; i++) {
                    int8 iv = 0;
                    s.readInt8(iv);
                    loadedMem.intervals[i] = (uint8_t)iv;
                }
                pendingMemory.store(packMemory(loadedMem));
                currentMemory.store(packMemory(loadedMem));
                memoryDirty.store(true);
            }
        }
        std::array<chord_pattern_t, kParts> loadedPats {};
        if (version >= 7) {
            int32 outs = 0;
            if (s.readInt32(outs) && outs >= 0) {
                for (int32 i = 0; i < outs; i++) {
                    int32 n = 0;
                    if (!s.readInt32(n) || n < 0 || n > (int32)SETTINGS_PATTERN_MAX_BYTES) break;
                    std::array<uint8_t, SETTINGS_PATTERN_MAX_BYTES> buf;
                    if (s.readRaw(buf.data(), n) != n) break;
                    if (i < kParts && !settings_read_pattern(&loadedPats[i], buf.data(), (size_t)n)) loadedPats[i] = {};
                }
                setPendingPatterns(loadedPats);
            }
        } else {
            setPendingPatterns({}); // an older project: no patterns
        }
        std::array<app_dest_t, APP_MAX_DESTS> d {};
        int32 n = -1;
        if (version >= 12 && s.readInt32(n) && n >= 0 && n <= APP_MAX_DESTS) {
            for (int32 i = 0; i < n; i++) {
                int8 part = 0, port = 0, ch = 0, oct = 0;
                if (!s.readInt8(part) || !s.readInt8(port) || !s.readInt8(ch) || !s.readInt8(oct)) {
                    n = i;
                    break;
                }
                d[i] = {(uint8_t)part, (uint8_t)port, (uint8_t)ch, oct};
            }
        } else { // older projects: the defaults
            app_config_t c {};
            mr_plugin_default_dests(&c);
            n = c.dest_count;
            std::copy(c.dest, c.dest + n, d.begin());
        }
        setDests(d.data(), (uint8_t)n);

        // Rebuild UI scene bank defaults, apply v14 bank if present, and mirror active v13 state.
        uiSceneA = (uint8_t)std::clamp((int)std::lround(getParamNormalized(kSceneA) * (MR_SCENE_COUNT - 1)), 0,
                                       (int)MR_SCENE_COUNT - 1);
        uiSceneB = (uint8_t)std::clamp((int)std::lround(getParamNormalized(kSceneB) * (MR_SCENE_COUNT - 1)), 0,
                                       (int)MR_SCENE_COUNT - 1);
        uiEditSide = getParamNormalized(kSceneEdit) >= 0.5 ? 1u : 0u;
        mr_scene_t defScene {};
        param_default_config(&defScene.cfg);
        mr_plugin_default_dests(&defScene.cfg);
        for (uint8_t i = 0; i < MR_SCENE_COUNT; i++) {
            uiSlots[i] = defScene;
            uiSlots[i].used = (i == 0);
        }
        if (version >= 14) {
            int32 nScenes = 0;
            if (s.readInt32(nScenes) && nScenes > 0 && nScenes <= (int32)MR_SCENE_COUNT) {
                for (int32 i = 0; i < nScenes; i++) {
                    int8 used = 0, mc = 0;
                    if (!s.readInt8(used) || !s.readInt8(mc)) break;
                    chord_shape_t mem {};
                    mem.count = (uint8_t)std::clamp((int)mc, 0, CHORD_MAX_VOICES);
                    for (int k = 0; k < CHORD_MAX_VOICES; k++) {
                        int8 iv = 0;
                        s.readInt8(iv);
                        mem.intervals[k] = (uint8_t)iv;
                    }
                    int32 slen = 0;
                    if (!s.readInt32(slen) || slen < 0 || slen > (int32)SETTINGS_DUMP_MAX) break;
                    if (slen > 0) {
                        std::vector<uint8_t> syx((size_t)slen);
                        if (s.readRaw(syx.data(), slen) != slen) break;
                        mr_scene_t sc = defScene;
                        if (mr_scene_from_sysex(&sc, syx.data(), syx.size())) {
                            sc.memory = mem;
                            sc.used = (uint8_t)(used != 0);
                            uiSlots[i] = sc;
                        }
                    } else {
                        uiSlots[i] = defScene;
                        uiSlots[i].memory = mem;
                        uiSlots[i].used = (uint8_t)(used != 0);
                    }
                }
            }
        }
        // Always sync the active slot from the top-level v13 parameters/memory/patterns/dests
        // (supports v1..v13 projects and tests that patch the top-level state section).
        captureUiIntoSlot(activeUiSlot());
        pushAllPendingSlots();
        inSetState = false;
        retarget();
        stateDirty.store(true);
        return kResultOk;
    }

    tresult PLUGIN_API getState(IBStream* state) SMTG_OVERRIDE
    {
        pullMirrorSlots();
        // Read active scene slot from processor atomics (host automation may have moved them
        // without calling setParamNormalized on the UI thread).
        uint8_t sA = (uint8_t)std::clamp((int)std::lround(current[kSceneA].load() * (MR_SCENE_COUNT - 1)), 0,
                                         (int)MR_SCENE_COUNT - 1);
        uint8_t sB = (uint8_t)std::clamp((int)std::lround(current[kSceneB].load() * (MR_SCENE_COUNT - 1)), 0,
                                         (int)MR_SCENE_COUNT - 1);
        uint8_t ed = current[kSceneEdit].load() >= 0.5 ? 1u : 0u;
        uint8_t actSlot = ed == 0 ? sA : sB;
        captureUiIntoSlot(actSlot, true);
        IBStreamer s(state, kLittleEndian);
        s.writeInt32(kStateVersion);
        s.writeInt32(kNumParams);
        for (int32 i = 0; i < kNumParams; i++) {
            const param_desc_t* d = param_find((uint16_t)i, nullptr);
            bool momentary = d && (d->flags & PARAM_FLAG_MOMENTARY); // panic, fill: never saved
            s.writeDouble(momentary ? 0.0 : current[i].load());
        }
        chord_shape_t mem = unpackMemory(currentMemory.load());
        s.writeInt32(mem.count);
        for (int32 i = 0; i < CHORD_MAX_VOICES; i++) s.writeInt8((int8)mem.intervals[i]);
        std::array<chord_pattern_t, kParts> pats;
        snapshot.read(pats);
        s.writeInt32(kParts);
        for (const chord_pattern_t& pat : pats) {
            std::array<uint8_t, SETTINGS_PATTERN_MAX_BYTES> buf;
            size_t n = settings_write_pattern(&pat, buf.data(), buf.size());
            s.writeInt32((int32)n);
            s.writeRaw(buf.data(), (int32)n);
        }
        // v12: destinations (plan/04): count, then (part, port, channel, octave) each
        s.writeInt32(destCount);
        for (int i = 0; i < destCount; i++) {
            s.writeInt8((int8)dests[i].part);
            s.writeInt8((int8)dests[i].port);
            s.writeInt8((int8)dests[i].channel);
            s.writeInt8(dests[i].octave);
        }
        // v14: 16-slot global Scene bank (each used slot encoded in standard .syx format)
        s.writeInt32((int32)MR_SCENE_COUNT);
        std::vector<uint8_t> syx(SETTINGS_DUMP_MAX);
        for (uint8_t i = 0; i < MR_SCENE_COUNT; i++) {
            const mr_scene_t& sc = uiSlots[i];
            s.writeInt8((int8)sc.used);
            s.writeInt8((int8)sc.memory.count);
            for (int k = 0; k < CHORD_MAX_VOICES; k++) s.writeInt8((int8)sc.memory.intervals[k]);
            if (sc.used) {
                size_t sn = mr_scene_to_sysex(&sc, syx.data(), syx.size());
                s.writeInt32((int32)sn);
                if (sn > 0) s.writeRaw(syx.data(), (int32)sn);
            } else {
                s.writeInt32(0);
            }
        }
        return kResultOk;
    }

private:
    // ---- scenes across threads -------------------------------------------

    void pullMirrorSlots()
    {
        uint16_t mask = mirrorSlotMask.load(std::memory_order_acquire);
        if (!mask) return;
        while (sceneLock.test_and_set(std::memory_order_acquire)) {}
        mask = mirrorSlotMask.exchange(0, std::memory_order_acq_rel);
        for (uint8_t s = 0; s < MR_SCENE_COUNT; s++) {
            if ((mask >> s) & 1u) uiSlots[s] = mirrorSlots[s];
        }
        sceneLock.clear(std::memory_order_release);
    }

    void pushPendingSlot(uint8_t slot)
    {
        if (slot >= MR_SCENE_COUNT) return;
        while (sceneLock.test_and_set(std::memory_order_acquire)) {}
        pendingSlots[slot] = uiSlots[slot];
        pendingSlotMask |= (uint16_t)(1u << slot);
        sceneLock.clear(std::memory_order_release);
    }

    void pushAllPendingSlots()
    {
        while (sceneLock.test_and_set(std::memory_order_acquire)) {}
        pendingSlots = uiSlots;
        pendingSlotMask = 0xFFFFu;
        sceneLock.clear(std::memory_order_release);
    }

    // Capture current UI or processor-atomic values into uiSlots[slot].
    void captureUiIntoSlot(uint8_t slot, bool fromCurrent = false)
    {
        if (slot >= MR_SCENE_COUNT) return;
        mr_scene_t& dst = uiSlots[slot];
        for (size_t i = 0; i < param_count(); i++) {
            const param_desc_t* d = param_at(i);
            if (d->apply == PARAM_APPLY_PLATFORM || d->count < 2) continue;
            for (uint8_t inst = 0; inst < param_instances(d); inst++) {
                ParamID id = (ParamID)(d->id + inst);
                double v = fromCurrent ? current[id].load() : getParamNormalized(id);
                param_set(d, &dst.cfg, inst, (uint8_t)std::lround(v * (d->count - 1)));
            }
        }
        dst.cfg.dest_count = destCount;
        std::copy(dests.begin(), dests.begin() + destCount, dst.cfg.dest);
        dst.memory = unpackMemory(currentMemory.load());
        std::array<chord_pattern_t, kParts> pats;
        snapshot.read(pats);
        std::copy(pats.begin(), pats.end(), dst.patterns);
        dst.used = 1;
    }

    // Refresh UI controls from uiSlots[slot] without emitting host edits or pushing edits back.
    void loadSlotIntoUi(uint8_t slot)
    {
        if (slot >= MR_SCENE_COUNT) return;
        loadingScene = true;
        const mr_scene_t& src = uiSlots[slot];
        for (size_t i = 0; i < param_count(); i++) {
            const param_desc_t* d = param_at(i);
            if (d->apply == PARAM_APPLY_PLATFORM || d->count < 2) continue;
            for (uint8_t inst = 0; inst < param_instances(d); inst++) {
                ParamID id = (ParamID)(d->id + inst);
                uint8_t idx = param_get(d, &src.cfg, inst);
                ParamValue norm = (double)idx / (d->count - 1);
                SingleComponentEffect::setParamNormalized(id, norm);
                current[id].store(norm);
                if (Parameter* p = getParameterObject(id)) p->changed();
            }
        }
        destCount = src.cfg.dest_count > APP_MAX_DESTS ? APP_MAX_DESTS : src.cfg.dest_count;
        std::copy(src.cfg.dest, src.cfg.dest + destCount, dests.begin());
        const chord_pattern_t* ps[kParts];
        for (int i = 0; i < kParts; i++) ps[i] = &src.patterns[i];
        snapshot.tryWrite(ps, true);
        currentMemory.store(packMemory(src.memory));
        loadingScene = false;
        retarget();
    }

    void onSceneFocusChange()
    {
        pullMirrorSlots();
        uint8_t prevSlot = activeUiSlot();
        captureUiIntoSlot(prevSlot);
        uiSceneA = (uint8_t)std::clamp((int)std::lround(getParamNormalized(kSceneA) * (MR_SCENE_COUNT - 1)), 0,
                                       (int)MR_SCENE_COUNT - 1);
        uiSceneB = (uint8_t)std::clamp((int)std::lround(getParamNormalized(kSceneB) * (MR_SCENE_COUNT - 1)), 0,
                                       (int)MR_SCENE_COUNT - 1);
        uiEditSide = getParamNormalized(kSceneEdit) >= 0.5 ? 1u : 0u;
        uint8_t nextSlot = activeUiSlot();
        if (nextSlot != prevSlot) {
            loadSlotIntoUi(nextSlot);
        }
    }

    // Audio thread: keep current[] atomics aligned with active edit side after scene selection.
    void syncCurrentFromActive()
    {
        const mr_plugin_t* act = mr_scene_plugin_active_c(&sp);
        for (size_t i = 0; i < param_count(); i++) {
            const param_desc_t* d = param_at(i);
            if (d->apply == PARAM_APPLY_PLATFORM || d->count < 2) continue;
            for (uint8_t inst = 0; inst < param_instances(d); inst++) {
                ParamID id = (ParamID)(d->id + inst);
                uint8_t idx = mr_plugin_get_param(act, (uint16_t)id);
                current[id].store((double)idx / (d->count - 1));
            }
        }
        currentMemory.store(packMemory(*mr_plugin_memory(act)));
        publishedRev = ~mr_plugin_pattern_rev(act); // force pattern snapshot republish
    }

    // ---- patterns across threads (M13) -----------------------------------

    // A parameter's value index, as the processor uses it (UI thread is fine: atomics).
    int paramIndex(const param_desc_t* d, int inst) const
    {
        if (!d) return 0;
        return (int)std::lround(current[d->id + inst].load() * (d->count - 1));
    }

    // Destinations (plan/04): the UI side's copy (saved, exported, edited) -> the audio thread.
    void setDests(const app_dest_t* d, uint8_t n)
    {
        destCount = n > APP_MAX_DESTS ? APP_MAX_DESTS : n;
        std::copy(d, d + destCount, dests.begin());
        uint8_t slot = activeUiSlot();
        uiSlots[slot].cfg.dest_count = destCount;
        std::copy(d, d + destCount, uiSlots[slot].cfg.dest);
        uiSlots[slot].used = 1;
        while (pendingLock.test_and_set(std::memory_order_acquire)) {}
        pendingDests = dests;
        pendingDestCount = destCount;
        destsDirty.store(true, std::memory_order_release);
        pendingLock.clear(std::memory_order_release);
    }

    // setState -> the audio thread, and straight into the snapshot (so getState and the
    // editor see it before the next process call).
    void setPendingPatterns(const std::array<chord_pattern_t, kParts>& pats)
    {
        while (pendingLock.test_and_set(std::memory_order_acquire)) {}
        pendingPatterns = pats;
        patternsDirty.store(true, std::memory_order_release);
        pendingLock.clear(std::memory_order_release);
        const chord_pattern_t* src[kParts];
        for (int i = 0; i < kParts; i++) src[i] = &pats[i];
        snapshot.tryWrite(src, true);
    }

    // Audio thread, block start: patterns from setState, then clicks from the grid.
    void applyEdits()
    {
        if (patternsDirty.load(std::memory_order_acquire) && !pendingLock.test_and_set(std::memory_order_acquire)) {
            for (int i = 0; i < kParts; i++) mr_scene_plugin_set_pattern(&sp, (uint8_t)i, &pendingPatterns[i]);
            patternsDirty.store(false);
            pendingLock.clear(std::memory_order_release);
            audioMirrorMask |= (uint16_t)(1u << mr_scene_plugin_active_slot(&sp));
        }
        if (destsDirty.load(std::memory_order_acquire) && !pendingLock.test_and_set(std::memory_order_acquire)) {
            mr_scene_plugin_set_dests(&sp, pendingDests.data(), pendingDestCount);
            destsDirty.store(false);
            pendingLock.clear(std::memory_order_release);
            audioMirrorMask |= (uint16_t)(1u << mr_scene_plugin_active_slot(&sp));
        }
        uint32_t t = editTail.load(std::memory_order_relaxed);
        uint32_t h = editHead.load(std::memory_order_acquire);
        bool touched = (t != h);
        for (; t != h; t++) {
            uint32_t e = edits[t % edits.size()];
            uint8_t out = (uint8_t)(e >> 24), step = (uint8_t)(e >> 16), field = (uint8_t)(e >> 8);
            if (field == kToggle) mr_scene_plugin_toggle_step(&sp, out, step);
            else mr_scene_plugin_set_step_field(&sp, out, step, field, (uint8_t)e);
        }
        editTail.store(t, std::memory_order_release);
        if (touched) audioMirrorMask |= (uint16_t)(1u << mr_scene_plugin_active_slot(&sp));
    }

    // Audio thread, block end: a changed pattern goes to the snapshot (if the UI isn't
    // writing it right now: then next block); playheads + recording state every block.
    void publishPatterns()
    {
        const mr_plugin_t* act = mr_scene_plugin_active_c(&sp);
        uint32_t rev = mr_plugin_pattern_rev(act);
        if (rev != publishedRev) {
            const chord_pattern_t* src[kParts];
            for (int i = 0; i < kParts; i++) src[i] = mr_plugin_pattern(act, (uint8_t)i);
            if (snapshot.tryWrite(src, false)) publishedRev = rev;
            audioMirrorMask |= (uint16_t)(1u << mr_scene_plugin_active_slot(&sp));
        }
        for (int i = 0; i < kParts; i++) {
            uint8_t step = 0;
            playheads[i].store(mr_plugin_pattern_pos(act, (uint8_t)i, &step) ? step : -1);
        }
        const chord_harmony_t* h = app_harmony(&act->app);
        uint64_t packed = (uint64_t)h->count | (uint64_t)h->root << 8 | (uint64_t)(uint8_t)h->inversion << 16;
        for (int i = 0; i < CHORD_MAX_VOICES; i++) packed |= (uint64_t)h->intervals[i] << (24 + 8 * i);
        harmonyNow.store(h->count ? packed : 0, std::memory_order_relaxed);
        int armed = -1;
        recStateNow.store((int)mr_plugin_rec_state(act, &armed));
        recArmed.store(armed);
    }

    const ParamID kEditPart = param_by_key("edit.part")->id;
    ExportButtonListener exportListener {this};
    SwapViewListener toPanel {this, "panel"}, toEditor {this, "view"};
    std::atomic<uint64_t> harmonyNow {0}; // count | root << 8 | inversion << 16 | intervals << 24..
    VSTGUI::VST3Editor* openEditor = nullptr; // UI thread only
    VSTGUI::SharedPointer<VSTGUI::CVSTGUITimer> themeTimer; // follows theme changes

    PatternSnapshot snapshot;
    uint32_t publishedRev = 0;
    std::array<chord_pattern_t, kParts> pendingPatterns {};
    std::array<app_dest_t, APP_MAX_DESTS> dests {}, pendingDests {}; // UI side; for the audio thread
    uint8_t destCount = 0, pendingDestCount = 0;
    std::atomic<bool> destsDirty {false};
    std::atomic<bool> patternsDirty {false};
    std::atomic_flag pendingLock = ATOMIC_FLAG_INIT;
    // Grid clicks and step edits, UI -> audio (SPSC): out << 24 | step << 16 | field << 8 | value.
    static constexpr int kToggle = 0xFF;
    std::array<uint32_t, 256> edits {};
    void queueEdit(int out, int step, int field, int value)
    {
        uint32_t h = editHead.load(std::memory_order_relaxed);
        if (h - editTail.load(std::memory_order_acquire) >= edits.size()) return; // full: drop it
        edits[h % edits.size()] = (uint32_t)out << 24 | (uint32_t)(step & 0xFF) << 16 | (uint32_t)(field & 0xFF) << 8 |
                                  (uint32_t)(value & 0xFF);
        editHead.store(h + 1, std::memory_order_release);
    }
    int selStep = -1; // UI thread
    std::atomic<uint32_t> editHead {0}, editTail {0};
    std::array<std::atomic<int>, kParts> playheads {};
    std::atomic<int> recStateNow {0}, recArmed {-1};

    mr_scene_plugin_t sp;
    std::array<mr_scene_t, MR_SCENE_COUNT> audioSlots {};
    std::array<mr_scene_t, MR_SCENE_COUNT> uiSlots {};
    std::array<mr_scene_t, MR_SCENE_COUNT> pendingSlots {};
    std::array<mr_scene_t, MR_SCENE_COUNT> mirrorSlots {};
    uint16_t pendingSlotMask = 0;
    uint16_t audioMirrorMask = 0;
    std::atomic<uint16_t> mirrorSlotMask {0};
    std::atomic_flag sceneLock = ATOMIC_FLAG_INIT;
    uint8_t uiSceneA = 0, uiSceneB = 1, uiEditSide = 0;
    bool loadingScene = false;
    bool inSetState = false;
    std::array<mr_plugin_event_t, kMaxEventsIn> inEvents {};
    std::array<mr_plugin_event_t, kMaxEventsOut> outEvents {};
    std::array<mr_plugin_event_t, kMaxEventsIn / 2> ctrlEvents {}; // this block's controller MIDI
    uint32 nCtrl = 0;
    std::array<std::atomic<double>, kNumParams> pending; // from setState, -1 = unset
    // What the processor actually uses (saved by getState). Hosts don't always mirror
    // automation into the controller, so the controller's copy can be stale.
    std::array<std::atomic<double>, kNumParams> current;
    // Chord memory crosses threads packed in 64 bits: count + 4 intervals.
    std::atomic<uint64_t> currentMemory {0}, pendingMemory {0};
    std::atomic<bool> memoryDirty {false};
    static uint64_t packMemory(const chord_shape_t& m)
    {
        uint64_t x = m.count;
        for (int i = 0; i < CHORD_MAX_VOICES; i++) x |= (uint64_t)m.intervals[i] << (8 * (i + 1));
        return x;
    }
    static chord_shape_t unpackMemory(uint64_t x)
    {
        chord_shape_t m {};
        m.count = (uint8_t)(x & 0xFF);
        for (int i = 0; i < CHORD_MAX_VOICES; i++) m.intervals[i] = (uint8_t)(x >> (8 * (i + 1)));
        return m;
    }
    std::atomic<bool> stateDirty {false};
    bool bypassed = false;
    bool leftBypass = false;
    bool panicHeld = false;
    std::bitset<16 * 128> bypassSounding; // notes forwarded while bypassed

    static void toTChar(String128 dst, const char* fmt, ...)
    {
        char buf[128];
        va_list args;
        va_start(args, fmt);
        std::vsnprintf(buf, sizeof buf, fmt, args);
        va_end(args);
        // UTF-8 -> UTF-16 (BMP only; enough for labels like "R \u2191")
        size_t k = 0;
        for (const unsigned char* c = (const unsigned char*)buf; *c && k < 127; k++) {
            if (*c < 0x80) {
                dst[k] = (TChar)*c++;
            } else if ((*c & 0xE0) == 0xC0 && c[1]) {
                dst[k] = (TChar)(((c[0] & 0x1F) << 6) | (c[1] & 0x3F));
                c += 2;
            } else if ((*c & 0xF0) == 0xE0 && c[1] && c[2]) {
                dst[k] = (TChar)(((c[0] & 0x0F) << 12) | ((c[1] & 0x3F) << 6) | (c[2] & 0x3F));
                c += 3;
            } else {
                dst[k] = (TChar)'?';
                c++;
            }
        }
        dst[k] = 0;
    }

    // ---- parameters ------------------------------------------------------

    void applyParam(ParamID id, ParamValue v)
    {
        if (id < (ParamID)kNumParams) current[id].store(v);
        if (id == kBypass) {
            bool b = v >= 0.5;
            if (b && !bypassed) mr_scene_plugin_panic(&sp);  // release our notes...
            if (!b && bypassed) leftBypass = true;           // ...and the ones bypass let through
            bypassed = b;
        } else if (id == kPanic) {
            bool down = v >= 0.5;
            if (down && !panicHeld) mr_scene_plugin_panic(&sp);
            panicHeld = down;
        } else if (id == kSceneXfade) {
            mr_scene_plugin_set_xfade(&sp, (uint16_t)std::lround(std::clamp(v, 0.0, 1.0) * MR_SCENE_XFADE_MAX));
        } else if (id == kSceneA) {
            uint8_t slot = (uint8_t)std::clamp((int)std::lround(v * (MR_SCENE_COUNT - 1)), 0, (int)MR_SCENE_COUNT - 1);
            mr_scene_plugin_select(&sp, 0, slot);
            if (sp.edit_side == 0) syncCurrentFromActive();
        } else if (id == kSceneB) {
            uint8_t slot = (uint8_t)std::clamp((int)std::lround(v * (MR_SCENE_COUNT - 1)), 0, (int)MR_SCENE_COUNT - 1);
            mr_scene_plugin_select(&sp, 1, slot);
            if (sp.edit_side == 1) syncCurrentFromActive();
        } else if (id == kSceneEdit) {
            uint8_t side = v >= 0.5 ? 1u : 0u;
            mr_scene_plugin_set_edit(&sp, side);
            syncCurrentFromActive();
        } else if (const param_desc_t* d = param_find((uint16_t)id, nullptr)) {
            mr_scene_plugin_set_param(&sp, (uint16_t)id, (uint8_t)std::lround(v * (d->count - 1)));
            audioMirrorMask |= (uint16_t)(1u << mr_scene_plugin_active_slot(&sp));
        }
    }

    // The core changed settings itself (auto length, freeze, M13e): tell the host (and so
    // the editor) through the output parameter changes, and keep current[] in step.
    void reportCoreChanges(IParameterChanges* out)
    {
        mr_plugin_t* act = mr_scene_plugin_active(&sp);
        act->params_changed = false;
        for (size_t i = 0; i < param_count(); i++) {
            const param_desc_t* d = param_at(i);
            if (d->apply == PARAM_APPLY_PLATFORM) continue;
            for (uint8_t inst = 0; inst < param_instances(d); inst++) {
                ParamID id = (ParamID)(d->id + inst);
                uint8_t idx = mr_plugin_get_param(act, (uint16_t)id);
                if (idx == paramIndex(d, inst)) continue;
                ParamValue v = (ParamValue)idx / (d->count - 1);
                current[id].store(v);
                int32 qi = 0, pi = 0;
                if (IParamValueQueue* q = out ? out->addParameterData(id, qi) : nullptr) q->addPoint(0, v, pi);
            }
        }
    }

    void applyPendingState()
    {
        if (!sceneLock.test_and_set(std::memory_order_acquire)) {
            if (pendingSlotMask) {
                for (uint8_t s = 0; s < MR_SCENE_COUNT; s++) {
                    if ((pendingSlotMask >> s) & 1u) {
                        mr_scene_plugin_load_slot(&sp, s, &pendingSlots[s]);
                    }
                }
                pendingSlotMask = 0;
            }
            sceneLock.clear(std::memory_order_release);
        }
        if (stateDirty.exchange(false)) {
            // Apply Scene selectors + crossfader first so active scene edits land in the right slot.
            for (ParamID sid : {kSceneA, kSceneB, kSceneEdit, kSceneXfade, kBypass}) {
                double v = pending[sid].exchange(-1.0);
                if (v >= 0) applyParam(sid, v);
            }
            for (ParamID i = 0; i < kNumParams; i++) {
                double v = pending[i].exchange(-1.0);
                if (v >= 0) applyParam(i, v);
            }
        }
        if (memoryDirty.exchange(false)) {
            chord_shape_t mem = unpackMemory(pendingMemory.load());
            mr_scene_plugin_set_memory(&sp, &mem);
            audioMirrorMask |= (uint16_t)(1u << mr_scene_plugin_active_slot(&sp));
        }
    }

    // A MIDI-mapped controller value -> the MIDI message it stands for.
    static mr_plugin_event_t ctrlToMidi(ParamID id, int32 offset, ParamValue v)
    {
        int ch = (int)(id - kMidiMap0) / kMidiCtrls, c = (int)(id - kMidiMap0) % kMidiCtrls;
        mr_plugin_event_t m {};
        m.offset = (uint32_t)(offset > 0 ? offset : 0);
        int v7 = (int)std::lround(v * 127.0);
        if (c == kPitchBend) {
            int v14 = (int)std::lround(v * 16383.0);
            m = {m.offset, 3, {(uint8_t)(0xE0 | ch), (uint8_t)(v14 & 0x7F), (uint8_t)(v14 >> 7)}};
        } else if (c == kAfterTouch) {
            m = {m.offset, 2, {(uint8_t)(0xD0 | ch), (uint8_t)v7, 0}};
        } else if (c == kCtrlProgramChange) {
            m = {m.offset, 2, {(uint8_t)(0xC0 | ch), (uint8_t)v7, 0}};
        } else {
            m = {m.offset, 3, {(uint8_t)(0xB0 | ch), (uint8_t)c, (uint8_t)v7}};
        }
        return m;
    }

    void readParameterChanges(IParameterChanges* changes)
    {
        nCtrl = 0;
        if (!changes) return;
        int32 n = changes->getParameterCount();
        for (int32 i = 0; i < n; i++) {
            IParamValueQueue* q = changes->getParameterData(i);
            if (!q || q->getPointCount() <= 0) continue;
            int32 offset;
            ParamValue v;
            ParamID id = q->getParameterId();
            if (id >= kMidiMap0 && id < kMidiMapEnd) {
                // Controllers are sample-accurate: every point is a MIDI message (smooth bends).
                for (int32 k = 0; k < q->getPointCount() && nCtrl < kMaxEventsIn / 2; k++) {
                    if (q->getPoint(k, offset, v) == kResultTrue) ctrlEvents[nCtrl++] = ctrlToMidi(id, offset, v);
                }
                continue;
            }
            // Settings aren't sample-accurate, but every change in the block is applied in
            // order: a button pressed and released within one block is still a press.
            for (int32 k = 0; k < q->getPointCount(); k++) {
                if (q->getPoint(k, offset, v) == kResultTrue) applyParam(id, v);
            }
        }
    }

    // ---- transport -------------------------------------------------------

    // Host tempo + timeline -> the core's transport (TRANSPORT_PPQ ticks).
    void readTransport(const ProcessContext* ctx)
    {
        if (!ctx) return;
        uint32_t usPerQuarter = TRANSPORT_DEFAULT_US_PER_QUARTER;
        if ((ctx->state & ProcessContext::kTempoValid) && ctx->tempo > 0.0) {
            usPerQuarter = (uint32_t)std::llround(60000000.0 / ctx->tempo);
        }
        bool hasPosition = (ctx->state & ProcessContext::kProjectTimeMusicValid) != 0;
        double quarters = hasPosition ? ctx->projectTimeMusic : 0.0;
        if (quarters < 0.0) quarters = 0.0; // pre-roll / count-in
        double exact = quarters * TRANSPORT_PPQ;
        double whole = std::floor(exact);
        uint32_t ticks = (uint32_t)(uint64_t)whole;
        uint16_t frac16 = (uint16_t)std::min(65535.0, std::floor((exact - whole) * 65536.0));
        bool playing = (ctx->state & ProcessContext::kPlaying) != 0;
        mr_scene_plugin_set_transport(&sp, usPerQuarter, hasPosition, ticks, frac16, playing);
    }

    // ---- events ----------------------------------------------------------

    static uint8 toVelocity(float v, bool noteOn)
    {
        int vel = (int)std::lround(v * 127.0f);
        if (vel > 127) vel = 127;
        if (vel < (noteOn ? 1 : 0)) vel = noteOn ? 1 : 0; // a note-on is never velocity 0
        return (uint8)vel;
    }

    // Appends the host's note events after inEvents[0..first), then time-sorts them all.
    uint32 readEvents(IEventList* list, uint32 first)
    {
        uint32 n = first;
        int32 count = list ? list->getEventCount() : 0;
        for (int32 i = 0; i < count && n < kMaxEventsIn; i++) {
            Event e {};
            if (list->getEvent(i, e) != kResultOk) continue;
            mr_plugin_event_t& m = inEvents[n];
            m.offset = (uint32_t)(e.sampleOffset > 0 ? e.sampleOffset : 0);
            m.len = 3;
            if (e.type == Event::kNoteOnEvent && e.noteOn.pitch >= 0 && e.noteOn.pitch < 128) {
                m.data[0] = (uint8)(0x90 | (e.noteOn.channel & 0x0F));
                m.data[1] = (uint8)e.noteOn.pitch;
                m.data[2] = toVelocity(e.noteOn.velocity, true);
            } else if (e.type == Event::kNoteOffEvent && e.noteOff.pitch >= 0 && e.noteOff.pitch < 128) {
                m.data[0] = (uint8)(0x80 | (e.noteOff.channel & 0x0F));
                m.data[1] = (uint8)e.noteOff.pitch;
                m.data[2] = toVelocity(e.noteOff.velocity, false);
            } else if (e.type == Event::kPolyPressureEvent && e.polyPressure.pitch >= 0 &&
                       e.polyPressure.pitch < 128) {
                m.data[0] = (uint8)(0xA0 | (e.polyPressure.channel & 0x0F));
                m.data[1] = (uint8)e.polyPressure.pitch;
                m.data[2] = toVelocity(e.polyPressure.pressure, false);
            } else {
                continue; // CCs/bend arrive as parameters (IMidiMapping, above); SysEx not yet
            }
            n++;
        }
        // The core needs them in time order; hosts usually comply, but make sure
        // (insertion sort: stable, no allocation, n is small).
        for (uint32 i = 1; i < n; i++) {
            mr_plugin_event_t e = inEvents[i];
            uint32 j = i;
            for (; j > 0 && inEvents[j - 1].offset > e.offset; j--) inEvents[j] = inEvents[j - 1];
            inEvents[j] = e;
        }
        return n;
    }

    void writeEvents(IEventList* list, const mr_plugin_event_t* events, uint32 n)
    {
        for (uint32 i = 0; i < n; i++) {
            const mr_plugin_event_t& m = events[i];
            Event e {};
            e.busIndex = m.port; // which of the 8 outputs
            e.sampleOffset = (int32)m.offset;
            e.flags = Event::kIsLive;
            uint8 type = m.data[0] & 0xF0, ch = m.data[0] & 0x0F;
            switch (type) {
            case 0x90:
            case 0x80:
                if (type == 0x90 && m.data[2] > 0) {
                    e.type = Event::kNoteOnEvent;
                    e.noteOn.channel = ch;
                    e.noteOn.pitch = m.data[1];
                    e.noteOn.velocity = m.data[2] / 127.0f;
                    e.noteOn.noteId = -1;
                } else {
                    e.type = Event::kNoteOffEvent;
                    e.noteOff.channel = ch;
                    e.noteOff.pitch = m.data[1];
                    e.noteOff.velocity = m.data[2] / 127.0f;
                    e.noteOff.noteId = -1;
                }
                break;
            case 0xA0:
                e.type = Event::kPolyPressureEvent;
                e.polyPressure.channel = ch;
                e.polyPressure.pitch = m.data[1];
                e.polyPressure.pressure = m.data[2] / 127.0f;
                e.polyPressure.noteId = -1;
                break;
            case 0xB0:
                Helpers::initLegacyMIDICCOutEvent(e, m.data[1], ch, (int8)m.data[2]);
                break;
            case 0xC0:
                Helpers::initLegacyMIDICCOutEvent(e, kCtrlProgramChange, ch, (int8)m.data[1]);
                break;
            case 0xD0:
                Helpers::initLegacyMIDICCOutEvent(e, kAfterTouch, ch, (int8)m.data[1]);
                break;
            case 0xE0:
                Helpers::initLegacyMIDICCOutEvent(e, kPitchBend, ch, (int8)m.data[1], (int8)m.data[2]);
                break;
            default:
                continue;
            }
            e.sampleOffset = (int32)m.offset; // the helper resets the header fields
            e.busIndex = m.port;
            list->addEvent(e);
        }
    }

    void forwardRaw(IEventList* in, IEventList* out)
    {
        if (!in) return;
        int32 count = in->getEventCount();
        for (int32 i = 0; i < count; i++) {
            Event e {};
            if (in->getEvent(i, e) != kResultOk) continue;
            if (e.type == Event::kNoteOnEvent && e.noteOn.pitch >= 0 && e.noteOn.pitch < 128) {
                bypassSounding.set((size_t)((e.noteOn.channel & 0x0F) * 128 + e.noteOn.pitch));
            } else if (e.type == Event::kNoteOffEvent && e.noteOff.pitch >= 0 && e.noteOff.pitch < 128) {
                bypassSounding.reset((size_t)((e.noteOff.channel & 0x0F) * 128 + e.noteOff.pitch));
            }
            out->addEvent(e);
        }
    }

    void releaseBypassNotes(IEventList* out)
    {
        if (out) {
            for (size_t k = 0; k < bypassSounding.size(); k++) {
                if (!bypassSounding.test(k)) continue;
                Event e {};
                e.type = Event::kNoteOffEvent;
                e.flags = Event::kIsLive;
                e.noteOff.channel = (int16)(k / 128);
                e.noteOff.pitch = (int16)(k % 128);
                e.noteOff.noteId = -1;
                out->addEvent(e);
            }
        }
        bypassSounding.reset();
    }

    // ---- audio -----------------------------------------------------------

    static void passAudio(ProcessData& data)
    {
        if (data.numInputs < 1 || data.numOutputs < 1 || data.numSamples <= 0) return;
        AudioBusBuffers& in = data.inputs[0];
        AudioBusBuffers& out = data.outputs[0];
        int32 chans = in.numChannels < out.numChannels ? in.numChannels : out.numChannels;
        size_t bytes = (size_t)data.numSamples *
                       (data.symbolicSampleSize == kSample64 ? sizeof(double) : sizeof(float));
        for (int32 c = 0; c < chans; c++) {
            void* src = data.symbolicSampleSize == kSample64 ? (void*)in.channelBuffers64[c]
                                                             : (void*)in.channelBuffers32[c];
            void* dst = data.symbolicSampleSize == kSample64 ? (void*)out.channelBuffers64[c]
                                                             : (void*)out.channelBuffers32[c];
            if (src && dst && src != dst) std::memcpy(dst, src, bytes);
        }
        out.silenceFlags = in.silenceFlags;
    }
};

void ExportButtonListener::valueChanged(VSTGUI::CControl* c)
{
    if (c->getValue() >= 0.5f) plug->exportForBoard(c->getFrame()); // on press
}

void SwapViewListener::valueChanged(VSTGUI::CControl* c)
{
    if (c->getValue() >= 0.5f) plug->showView(view); // on press; VST3Editor swaps on the next idle
}

// ---- the backdrop, the theme switch ---------------------------------------------------

void ChassisView::draw(VSTGUI::CDrawContext* ctx)
{
    using namespace VSTGUI;
    const CRect& r = getViewSize();
    std::vector<CRect> wells;
    std::vector<std::pair<CRect, int>> tints;
    if (auto* parent = getParentView() ? getParentView()->asViewContainer() : nullptr) {
        parent->forEachChild([&](CView* v) {
            if (dynamic_cast<WellView*>(v)) wells.push_back(v->getViewSize());
            if (auto* t = dynamic_cast<TintView*>(v)) tints.emplace_back(t->getViewSize(), t->hue);
        });
    }
    uint64_t key = th::hashBytes(wells.data(), wells.size() * sizeof(CRect));
    for (auto& [tr, hue] : tints) key = th::hashOf(hue, th::hashOf(tr, key));
    th::cached(ctx, r, cache, key, [&](CDrawContext* c) {
        const th::Theme& t = th::theme();
        if (auto p = VSTGUI::owned(c->createGraphicsPath())) {
            p->addRect(r);
            auto g = VSTGUI::owned(CGradient::create(0, 1, t.backHi, t.back));
            c->fillLinearGradient(p, *g, r.getTopLeft(), r.getBottomLeft());
        }
        th::plate(c, CRect(r).inset(4, 4), 16);
        for (const CRect& w : wells) th::well(c, w);
        for (auto& [tr, hue] : tints) { // each section in its hue
            th::fillRound(c, tr, 6, th::withAlpha(t.sec[hue], 0.07));
            th::fillRound(c, CRect(tr.left, tr.top + 4, tr.left + 3, tr.bottom - 4), 1.5, th::withAlpha(t.sec[hue], 0.75));
        }
    });
    setDirty(false);
}

bool ChassisView::attached(VSTGUI::CView* parent)
{
    bool ok = CView::attached(parent);
    plug->retarget(); // the template's controls exist (and are bound to Part 1) by now
    return ok;
}

VSTGUI::CRect ThemeSwitchView::half(int i) const
{
    const VSTGUI::CRect& r = getViewSize();
    double w = r.getWidth() / 2;
    return VSTGUI::CRect(r.left + i * w, r.top, r.left + (i + 1) * w, r.bottom);
}

void ThemeSwitchView::draw(VSTGUI::CDrawContext* ctx)
{
    using namespace VSTGUI;
    const th::Theme& t = th::theme();
    ctx->setDrawMode(kAntiAliasing);
    const CRect& r = getViewSize();
    th::fillRound(ctx, r, r.getHeight() / 2, t.well);
    th::strokeRound(ctx, CRect(r).inset(0.5, 0.5), r.getHeight() / 2, t.frame);
    // each half wears its own theme's color: a preview of what a click gives
    static const CColor kSwatch[th::kNumThemes] = {CColor(245, 154, 56), CColor(76, 200, 238)};
    static const char* const kNames[th::kNumThemes] = {"Amber", "Ice"};
    auto f = th::font(13, true);
    ctx->setFont(f);
    for (int i = 0; i < th::kNumThemes; i++) {
        CRect h = half(i).inset(2, 2);
        bool on = i == th::themeId();
        if (on) {
            th::fillRound(ctx, h, h.getHeight() / 2, th::withAlpha(kSwatch[i], 0.22));
            th::strokeRound(ctx, CRect(h).inset(0.5, 0.5), h.getHeight() / 2, kSwatch[i]);
        }
        CRect dot(h.left + 9, h.getCenter().y - 3.5, h.left + 16, h.getCenter().y + 3.5);
        ctx->setFillColor(on ? kSwatch[i] : th::withAlpha(kSwatch[i], 0.45));
        ctx->drawEllipse(dot, kDrawFilled);
        ctx->setFontColor(on ? t.text : t.dim);
        ctx->drawString(kNames[i], CRect(dot.right + 2, h.top, h.right - 4, h.bottom), kCenterText);
    }
    setDirty(false);
}

void ThemeSwitchView::onMouseDownEvent(VSTGUI::MouseDownEvent& event)
{
    if (!event.buttonState.isLeft()) return;
    for (int i = 0; i < th::kNumThemes; i++) {
        if (half(i).pointInside(event.mousePosition)) {
            th::setTheme((th::ThemeId)i);
            plug->themeChanged(); // in a mouse event: the rebuild waits until it's over
            event.consumed = true;
            return;
        }
    }
}

// ---- SceneBarView ------------------------------------------------------------------

SceneBarView::Layout SceneBarView::layout() const
{
    using VSTGUI::CRect;
    const CRect& r = getViewSize();
    const double y0 = r.top + 6, y1 = r.bottom - 6;
    double x = r.left + 12;
    auto take = [&](double w, double gap = 6) {
        CRect out(x, y0, x + w, y1);
        x += w + gap;
        return out;
    };
    Layout L {};
    L.title = take(58, 8);
    L.editA = take(60, 6);
    L.prevA = take(24, 2);
    L.slotA = take(56, 2);
    L.nextA = take(24, 14);

    // Right side packed from r.right - 12 leftward so the center fader fills all remaining space.
    double rx = r.right - 12;
    auto rtake = [&](double w, double gap = 6) {
        CRect out(rx - w, y0, rx, y1);
        rx -= w + gap;
        return out;
    };
    L.load = rtake(68, 8);
    L.copyBA = rtake(42, 4);
    L.copyAB = rtake(42, 10);
    L.editB = rtake(60, 6);
    L.nextB = rtake(24, 2);
    L.slotB = rtake(56, 2);
    L.prevB = rtake(24, 14);

    L.fader = CRect(x, y0, std::max(x + 80.0, rx), y1);
    return L;
}

SceneBarView::Hit SceneBarView::hitAt(VSTGUI::CPoint p) const
{
    Layout L = layout();
    if (L.editA.pointInside(p)) return kEditA;
    if (L.prevA.pointInside(p)) return kPrevA;
    if (L.slotA.pointInside(p)) return kSlotA;
    if (L.nextA.pointInside(p)) return kNextA;
    if (L.fader.pointInside(p)) return kFader;
    if (L.prevB.pointInside(p)) return kPrevB;
    if (L.slotB.pointInside(p)) return kSlotB;
    if (L.nextB.pointInside(p)) return kNextB;
    if (L.editB.pointInside(p)) return kEditB;
    if (L.copyAB.pointInside(p)) return kCopyAB;
    if (L.copyBA.pointInside(p)) return kCopyBA;
    if (L.load.pointInside(p)) return kLoad;
    return kNone;
}

double SceneBarView::xfadeAt(double x) const
{
    Layout L = layout();
    const double pad = 64.0;
    double span = std::max(1.0, L.fader.getWidth() - 2.0 * pad);
    return std::clamp((x - (L.fader.left + pad)) / span, 0.0, 1.0);
}

uint64_t SceneBarView::signature() const
{
    int v[] = {(int)plug->sceneSlotA(), (int)plug->sceneSlotB(), (int)plug->sceneEditSide(),
               (int)std::lround(plug->sceneXfade() * 1000.0), (int)dragging,
               (int)plug->sceneSlotUsed(plug->sceneSlotA()), (int)plug->sceneSlotUsed(plug->sceneSlotB())};
    return th::hashOf(v);
}

void SceneBarView::draw(VSTGUI::CDrawContext* ctx)
{
    using namespace VSTGUI;
    const th::Theme& t = th::theme();
    ctx->setDrawMode(kAntiAliasing);
    Layout L = layout();

    const uint8_t sA = plug->sceneSlotA();
    const uint8_t sB = plug->sceneSlotB();
    const uint8_t ed = plug->sceneEditSide();
    const double xf = std::clamp(plug->sceneXfade(), 0.0, 1.0);
    const CColor colA = t.accent;
    const CColor colB = t.sec[4]; // distinct contrasting hue for Scene B

    auto fBold = th::font(13, true);
    auto fSmall = th::font(12, true);
    auto fNum = th::font(15, true);

    // Title
    ctx->setFont(fBold);
    ctx->setFontColor(t.accent);
    ctx->drawString("SCENES", L.title, kLeftText);

    // Helper for small machined buttons
    auto drawBtn = [&](const CRect& br, const char* txt, bool lit, CColor col) {
        th::tile(ctx, br, lit, col, 4);
        ctx->setFont(fSmall);
        ctx->setFontColor(lit ? t.selectText : t.text);
        ctx->drawString(txt, br, kCenterText);
    };

    drawBtn(L.editA, "EDIT A", ed == 0, colA);
    drawBtn(L.prevA, "<", false, colA);
    // Scene A slot display
    th::fillRound(ctx, L.slotA, 4, t.screen);
    th::strokeRound(ctx, CRect(L.slotA).inset(0.5, 0.5), 4, ed == 0 ? colA : t.frame);
    char buf[32];
    std::snprintf(buf, sizeof buf, "A %02d", (int)sA + 1);
    ctx->setFont(fNum);
    ctx->setFontColor(ed == 0 ? colA : t.text);
    ctx->drawString(buf, L.slotA, kCenterText);
    drawBtn(L.nextA, ">", false, colA);

    // Horizontal Octatrack-style Scene Crossfader
    CRect fr = L.fader;
    th::fillRound(ctx, fr, 5, t.screen);
    th::strokeRound(ctx, CRect(fr).inset(0.5, 0.5), 5, dragging ? t.accent : t.frame);

    const double pad = 64.0;
    const double trL = fr.left + pad, trR = fr.right - pad;
    const double trY = fr.getCenter().y;
    const double thumbX = trL + xf * (trR - trL);

    // Track groove
    CRect groove(trL, trY - 4, trR, trY + 4);
    th::fillRound(ctx, groove, 4, t.well);

    // Dual-side glowing fill: left (A weight) & right (B weight)
    if (thumbX > trL + 1) {
        CRect fillA(trL, trY - 3, thumbX, trY + 3);
        th::fillRound(ctx, fillA, 3, th::withAlpha(colA, 0.25 + 0.55 * (1.0 - xf)));
    }
    if (trR > thumbX + 1) {
        CRect fillB(thumbX, trY - 3, trR, trY + 3);
        th::fillRound(ctx, fillB, 3, th::withAlpha(colB, 0.25 + 0.55 * xf));
    }

    // Detent tick marks at 0%, 25%, 50%, 75%, 100%
    ctx->setLineWidth(1.0);
    for (int k = 0; k <= 4; k++) {
        double tx = trL + (trR - trL) * (k * 0.25);
        double hh = (k == 2) ? 9.0 : 5.0;
        ctx->setFrameColor(k == 2 ? th::withAlpha(t.text, 0.55) : th::withAlpha(t.dim, 0.35));
        ctx->drawLine(CPoint(tx, trY - hh), CPoint(tx, trY + hh));
    }

    // A / B end readouts safely outside the thumb travel range
    int pctB = (int)std::lround(xf * 100.0);
    int pctA = 100 - pctB;
    ctx->setFont(fSmall);
    ctx->setFontColor(th::mix(t.dim, colA, 1.0 - xf));
    std::snprintf(buf, sizeof buf, "A %d%%", pctA);
    ctx->drawString(buf, CRect(fr.left + 6, fr.top, fr.left + pad - 14, fr.bottom), kLeftText);
    ctx->setFontColor(th::mix(t.dim, colB, xf));
    std::snprintf(buf, sizeof buf, "%d%% B", pctB);
    ctx->drawString(buf, CRect(fr.right - pad + 14, fr.top, fr.right - 6, fr.bottom), kRightText);

    // Machined crossfader thumb handle
    CRect thumb(thumbX - 11, fr.top + 3, thumbX + 11, fr.bottom - 3);
    th::gradientRound(ctx, thumb, 4, t.plateHi, t.field);
    th::strokeRound(ctx, CRect(thumb).inset(0.5, 0.5), 4, th::mix(colA, colB, xf));
    ctx->setFrameColor(t.text);
    ctx->setLineWidth(2.0);
    ctx->drawLine(CPoint(thumbX, thumb.top + 4), CPoint(thumbX, thumb.bottom - 4));

    // Scene B controls + Copy + Load .syx
    drawBtn(L.prevB, "<", false, colB);
    th::fillRound(ctx, L.slotB, 4, t.screen);
    th::strokeRound(ctx, CRect(L.slotB).inset(0.5, 0.5), 4, ed == 1 ? colB : t.frame);
    std::snprintf(buf, sizeof buf, "B %02d", (int)sB + 1);
    ctx->setFont(fNum);
    ctx->setFontColor(ed == 1 ? colB : t.text);
    ctx->drawString(buf, L.slotB, kCenterText);
    drawBtn(L.nextB, ">", false, colB);
    drawBtn(L.editB, "EDIT B", ed == 1, colB);

    drawBtn(L.copyAB, "A>B", false, t.accent);
    drawBtn(L.copyBA, "B>A", false, t.accent);
    drawBtn(L.load, "Load .syx", false, t.accent);

    setDirty(false);
}

void SceneBarView::onMouseDownEvent(VSTGUI::MouseDownEvent& event)
{
    if (!event.buttonState.isLeft()) return;
    Hit h = hitAt(event.mousePosition);
    if (h == kNone) return;
    event.consumed = true;
    switch (h) {
    case kEditA: plug->uiEdit((uint16_t)kSceneEdit, 0); break;
    case kEditB: plug->uiEdit((uint16_t)kSceneEdit, 1); break;
    case kPrevA: plug->uiEdit((uint16_t)kSceneA, (uint8_t)((plug->sceneSlotA() + MR_SCENE_COUNT - 1) % MR_SCENE_COUNT)); break;
    case kNextA: plug->uiEdit((uint16_t)kSceneA, (uint8_t)((plug->sceneSlotA() + 1) % MR_SCENE_COUNT)); break;
    case kPrevB: plug->uiEdit((uint16_t)kSceneB, (uint8_t)((plug->sceneSlotB() + MR_SCENE_COUNT - 1) % MR_SCENE_COUNT)); break;
    case kNextB: plug->uiEdit((uint16_t)kSceneB, (uint8_t)((plug->sceneSlotB() + 1) % MR_SCENE_COUNT)); break;
    case kSlotA: plug->uiEdit((uint16_t)kSceneEdit, 0); break;
    case kSlotB: plug->uiEdit((uint16_t)kSceneEdit, 1); break;
    case kCopyAB: plug->copyScene(0, 1); break;
    case kCopyBA: plug->copyScene(1, 0); break;
    case kLoad: plug->importSceneSysex(getFrame()); break;
    case kFader: {
        plug->uiBegin((uint16_t)kSceneXfade);
        double v = xfadeAt(event.mousePosition.x);
        if (event.clickCount >= 2) v = 0.5;
        else if (event.modifiers.has(VSTGUI::ModifierKey::Alt)) v = v < 0.5 ? 0.0 : 1.0;
        plug->uiPerformNorm(kSceneXfade, v);
        dragging = true;
        break;
    }
    default: break;
    }
    invalid();
}

void SceneBarView::onMouseMoveEvent(VSTGUI::MouseMoveEvent& event)
{
    if (!dragging) return;
    double v = xfadeAt(event.mousePosition.x);
    if (std::abs(v - 0.5) < 0.012 && !event.modifiers.has(VSTGUI::ModifierKey::Shift)) v = 0.5;
    plug->uiPerformNorm(kSceneXfade, v);
    event.consumed = true;
    invalid();
}

void SceneBarView::onMouseUpEvent(VSTGUI::MouseUpEvent& event)
{
    if (!dragging) return;
    dragging = false;
    plug->uiEnd((uint16_t)kSceneXfade);
    event.consumed = true;
    invalid();
}

void SceneBarView::onMouseCancelEvent(VSTGUI::MouseCancelEvent& event)
{
    if (!dragging) return;
    dragging = false;
    plug->uiEnd((uint16_t)kSceneXfade);
    event.consumed = true;
    invalid();
}

void SceneBarView::onMouseWheelEvent(VSTGUI::MouseWheelEvent& event)
{
    double dy = event.deltaY != 0 ? event.deltaY : -event.deltaX;
    if (dy == 0) return;
    int step = dy > 0 ? 1 : -1;
    Hit h = hitAt(event.mousePosition);
    if (h == kSlotA || h == kPrevA || h == kNextA || h == kEditA) {
        plug->uiEdit((uint16_t)kSceneA, (uint8_t)((plug->sceneSlotA() + MR_SCENE_COUNT + step) % MR_SCENE_COUNT));
        event.consumed = true;
        invalid();
    } else if (h == kSlotB || h == kPrevB || h == kNextB || h == kEditB) {
        plug->uiEdit((uint16_t)kSceneB, (uint8_t)((plug->sceneSlotB() + MR_SCENE_COUNT + step) % MR_SCENE_COUNT));
        event.consumed = true;
        invalid();
    } else if (h == kFader) {
        double v = std::clamp(plug->sceneXfade() + step * 0.02, 0.0, 1.0);
        plug->uiBegin((uint16_t)kSceneXfade);
        plug->uiPerformNorm(kSceneXfade, v);
        plug->uiEnd((uint16_t)kSceneXfade);
        event.consumed = true;
        invalid();
    }
}

// ---- PanelView ---------------------------------------------------------------------

PanelView::PanelView(const VSTGUI::CRect& r, Plugin* p) : CView(r), plug(p)
{
    mr_panel_host_t h {this, hostGet, hostSet, hostStatus, hostDests, hostDestToggle, hostDestOctave, hostPortName, nullptr};
    mr_panel_init(&panel, &h);
    mr_panel_set_page(&panel, (uint8_t)std::clamp(plug->panelPage, 0, (int)mr_panel_page_count() - 1));
}

bool PanelView::removed(VSTGUI::CView* parent)
{
    if (timer) timer->stop();
    timer = nullptr;
    plug->panelPage = panel.page;
    return CView::removed(parent);
}

uint8_t PanelView::hostGet(void* ctx, uint16_t id) { return static_cast<PanelView*>(ctx)->plug->uiParam(id); }
void PanelView::hostSet(void* ctx, uint16_t id, uint8_t index) { static_cast<PanelView*>(ctx)->plug->uiEdit(id, index); }
const app_dest_t* PanelView::hostDests(void* ctx, uint8_t* count)
{
    return static_cast<PanelView*>(ctx)->plug->destList(*count);
}
void PanelView::hostDestToggle(void* ctx, uint8_t part, uint8_t port, uint8_t ch)
{
    static_cast<PanelView*>(ctx)->plug->toggleDest(port - 1, ch, part);
}
void PanelView::hostDestOctave(void* ctx, uint8_t part, uint8_t port, uint8_t ch, int delta)
{
    static_cast<PanelView*>(ctx)->plug->shiftDestOctave(port - 1, ch, delta, part);
}
// Out 1..8 (ports 1..8, the plug-in's 8 MIDI outputs).
size_t PanelView::hostPortName(void*, uint8_t port, char* buf, size_t cap)
{
    if (port < 1 || port > MR_PLUGIN_OUTS || !cap) return 0;
    std::snprintf(buf, cap, "Out %d", port);
    return std::strlen(buf);
}
size_t PanelView::hostStatus(void* ctx, char* buf, size_t cap)
{
    return static_cast<PanelView*>(ctx)->plug->chordName(buf, cap);
}

// Layout (the whole template): the logo top left with the mixer buttons under it, the screen
// beside them; under them a tray with the 7 encoders and the page tabs.
VSTGUI::CRect PanelView::logoRect() const
{
    const VSTGUI::CRect& r = getViewSize();
    return VSTGUI::CRect(r.left + 30, r.top + 8, r.left + 330, r.top + 208);
}

VSTGUI::CRect PanelView::mixRect(int b) const
{
    const double w = 92, h = 58, gap = 12;
    VSTGUI::CRect l = logoRect();
    int col = b < kMixUnsolo ? b : b - kMixUnsolo;
    int row = b < kMixUnsolo ? 0 : 1;
    double x = l.left + col * (w + gap), y = screenRect().bottom - 2 * h - gap + row * (h + gap);
    return VSTGUI::CRect(x, y, x + w, y + h);
}

void PanelView::mixPress(int b)
{
    if (b == kMixHold) {
        mr_panel_host_t h = plug->mixHost();
        mr_panel_hold_toggle(&h);
        invalid();
        return;
    }
    bool solo = b == kMixSolo || b == kMixUnsolo;
    if (b == kMixSolo || b == kMixMute) { // the selected part's
        uint16_t id = (uint16_t)(param_by_key(solo ? "part.solo" : "part.mute")->id + mr_panel_part(&panel));
        plug->uiEdit(id, plug->uiParam(id) ? 0 : 1);
    } else {
        mr_panel_host_t h = plug->mixHost();
        mr_panel_mix_toggle(&h, &plug->mixMemory[solo ? 0 : 1], solo);
    }
    invalid();
}

VSTGUI::CRect PanelView::screenRect() const
{
    const VSTGUI::CRect& r = getViewSize();
    return VSTGUI::CRect(r.left + 362, r.top + 18, r.right - 34, r.top + 346);
}

VSTGUI::CRect PanelView::trayRect() const
{
    const VSTGUI::CRect& r = getViewSize();
    return VSTGUI::CRect(r.left + 20, screenRect().bottom + 24, r.right - 20, r.bottom - 20);
}

VSTGUI::CPoint PanelView::knobCentre(int enc) const
{
    const VSTGUI::CRect& r = getViewSize();
    double pitch = 162, x0 = r.left + r.getWidth() / 2 - 3 * pitch;
    // centred between the tray's top and the tabs (K label above the knob, name below)
    double top = trayRect().top, bottom = tabRect(0).top;
    return VSTGUI::CPoint(x0 + enc * pitch, (top + bottom) / 2 + 2);
}

VSTGUI::CRect PanelView::partRect(int part) const
{
    VSTGUI::CRect s = screenRect();
    double w = (s.getWidth() - 40) / PARAM_PARTS;
    double x = s.left + 20 + part * w;
    return VSTGUI::CRect(x + 3, s.top + 46, x + w - 3, s.top + 74);
}

VSTGUI::CRect PanelView::lightRect(int part, int k) const
{
    VSTGUI::CRect pr = partRect(part);
    double w = (pr.getWidth() - 4) / 2;
    return VSTGUI::CRect(pr.left + k * (w + 4), pr.bottom + 5, pr.left + k * (w + 4) + w, pr.bottom + 19);
}

VSTGUI::CRect PanelView::tabRect(int page) const
{
    VSTGUI::CRect t = trayRect();
    int n = (int)mr_panel_page_count();
    double w = (t.getWidth() - 36) / n, y = t.bottom - 20 - 32;
    double x = t.left + 18 + page * w;
    return VSTGUI::CRect(x + 3, y, x + w - 3, y + 32);
}

int PanelView::knobAt(VSTGUI::CPoint where) const
{
    for (int e = 0; e < MR_PANEL_ENCODERS; e++) {
        VSTGUI::CPoint c = knobCentre(e);
        double dx = where.x - c.x, dy = where.y - c.y;
        if (dx * dx + dy * dy <= (kKnobR + 10) * (kKnobR + 10)) return e;
    }
    return -1;
}

void PanelView::turn(int enc, int delta)
{
    mr_panel_encoder(&panel, (uint8_t)enc, delta);
    plug->panelPage = panel.page;
    invalid();
}

void PanelView::draw(VSTGUI::CDrawContext* ctx)
{
    using namespace VSTGUI;
    const th::Theme& t = th::theme();
    mr_panel_view_t v;
    mr_panel_view(&panel, &v);
    ctx->setDrawMode(kAntiAliasing);
    auto small = th::font(13), body = th::font(16), bold = th::font(17, true), name = th::font(18, true),
         value = th::font(30, true), tabFont = th::font(15, true);

    // the still parts, from a bitmap
    CRect s = screenRect();
    th::cached(ctx, getViewSize(), backdrop, 0, [&](CDrawContext* c) {
        th::logo(c, logoRect());
        th::screen(c, s);
        th::well(c, trayRect(), 12);
    });
    ctx->setFont(bold);
    ctx->setFontColor(v.part_page ? t.select : t.dim);
    ctx->drawString(v.part_page ? v.part : "All parts", CRect(s.left + 22, s.top + 10, s.left + 260, s.top + 38), kLeftText);
    std::string title = v.title;
    for (char& ch : title) ch = (char)std::toupper((unsigned char)ch);
    ctx->setFontColor(t.text);
    ctx->drawString(title.c_str(), CRect(s.left, s.top + 10, s.right, s.top + 38), kCenterText);
    ctx->setFont(body);
    ctx->setFontColor(t.dim);
    ctx->drawString((std::to_string(v.page + 1) + "/" + std::to_string(v.pages)).c_str(),
                    CRect(s.right - 120, s.top + 10, s.right - 22, s.top + 38), kRightText);
    // the parts: the selected one lit, unused ones dark
    ctx->setFont(small);
    for (int i = 0; i < PARAM_PARTS; i++) {
        CRect pr = partRect(i);
        bool sel = i == v.part_index, used = i < v.parts;
        th::tile(ctx, pr, sel, t.select);
        ctx->setFont(small);
        ctx->setFontColor(sel ? t.selectText : used ? t.text : t.frame);
        ctx->drawString(std::to_string(i + 1).c_str(), pr, kCenterText);
    }
    // under each part: its mute (M) and solo (S) lights, buttons too
    {
        mr_panel_host_t h = plug->mixHost();
        uint16_t solo = mr_panel_mix_mask(&h, true), mute = mr_panel_mix_mask(&h, false);
        auto tiny = th::font(11, true);
        ctx->setFont(tiny);
        for (int i = 0; i < PARAM_PARTS; i++) {
            for (int k = 0; k < 2; k++) { // M, S
                bool on = k == 0 ? (mute >> i) & 1u : (solo >> i) & 1u;
                CColor col = k == 0 ? t.mute : t.solo;
                CRect lr = lightRect(i, k);
                if (on) th::fillRound(ctx, lr, 3, col);
                else th::strokeRound(ctx, CRect(lr).inset(0.5, 0.5), 3, th::withAlpha(t.frame, 0.9));
                ctx->setFontColor(on ? t.selectText : th::withAlpha(t.dim, 0.7));
                ctx->drawString(k == 0 ? "M" : "S", lr, kCenterText);
            }
        }
    }
    // the chord being played, on odometer drums
    bool idle = !v.status[0] || std::strcmp(v.status, "-") == 0; // no chord: a dash on every drum
    th::drums(ctx, CRect(s.left, s.top + 108, s.right, s.top + 168), idle ? "----" : v.status, 4);
    // the top-level buttons: SOLO / MUTE / HOLD on row 0; UNSOLO ALL / UNMUTE ALL on row 1
    // (RESOLO / REMUTE and a lamp when there's something to bring back)
    {
        mr_panel_host_t h = plug->mixHost();
        uint16_t masks[2] = {mr_panel_mix_mask(&h, true), mr_panel_mix_mask(&h, false)};
        for (int b = 0; b < kMixButtons; b++) {
            CRect br = mixRect(b);
            if (b == kMixHold) {
                bool lit = mr_panel_hold_get(&h);
                th::tile(ctx, br, lit, t.accent, 6);
                ctx->setFontColor(lit ? t.selectText : t.dim);
                ctx->setFont(bold);
                ctx->drawString("HOLD", br, kCenterText);
                continue;
            }
            bool solo = b == kMixSolo || b == kMixUnsolo, all = b >= kMixUnsolo;
            uint16_t m = masks[solo ? 0 : 1];
            bool lit = all ? m != 0 : ((m >> v.part_index) & 1u) != 0;
            bool recall = all && !m && plug->mixMemory[solo ? 0 : 1];
            CColor col = solo ? t.solo : t.mute;
            th::tile(ctx, br, lit, col, 6);
            ctx->setFontColor(lit ? t.selectText : recall ? t.text : t.dim);
            ctx->setFont(bold);
            const char* word = !all ? (solo ? "SOLO" : "MUTE") : solo ? (recall ? "RESOLO" : "UNSOLO") : (recall ? "REMUTE" : "UNMUTE");
            if (all) {
                ctx->drawString(word, CRect(br.left, br.top + 8, br.right, br.top + 30), kCenterText);
                ctx->setFont(small);
                ctx->drawString("ALL", CRect(br.left, br.top + 30, br.right, br.bottom - 8), kCenterText);
            } else {
                ctx->drawString(word, br, kCenterText);
            }
            if (recall) th::fillRound(ctx, CRect(br.right - 11, br.top + 6, br.right - 5, br.top + 12), 3, col);
        }
    }
    // the 5 knobs' values
    double cw = (s.getWidth() - 40) / MR_PANEL_KNOBS;
    for (int k = 0; k < MR_PANEL_KNOBS; k++) {
        const mr_panel_cell_t& c = v.cell[k];
        CRect cr(s.left + 20 + k * cw, s.top + 186, s.left + 20 + (k + 1) * cw, s.bottom - 14);
        if (!c.used) continue;
        bool hot = k == v.touched;
        if (hot) th::fillRound(ctx, CRect(cr.left + 6, cr.top, cr.right - 6, cr.bottom), 8, th::withAlpha(t.accent, 0.08));
        ctx->setFont(body);
        ctx->setFontColor(t.dim);
        ctx->drawString(c.name, CRect(cr.left, cr.top + 6, cr.right, cr.top + 28), kCenterText);
        ctx->setFont(value);
        if (hot) { // a soft glow behind the hot value
            ctx->setFontColor(th::withAlpha(t.accent, 0.3));
            ctx->drawString(c.value, CRect(cr.left, cr.top + 33, cr.right, cr.top + 73), kCenterText);
        }
        ctx->setFontColor(hot ? t.accentHi : t.text);
        ctx->drawString(c.value, CRect(cr.left, cr.top + 32, cr.right, cr.top + 72), kCenterText);
        // where the value sits in its range
        double f = c.count > 1 ? (double)c.index / (c.count - 1) : 0;
        th::meter(ctx, CRect(cr.left + 18, cr.bottom - 24, cr.right - 18, cr.bottom - 16), f, hot);
    }

    // The tray: encoders (Part, the 5 knobs, Page) and the page tabs
    for (int e = 0; e < MR_PANEL_ENCODERS; e++) {
        CPoint c = knobCentre(e);
        bool knob = e >= 1 && e <= MR_PANEL_KNOBS;
        const mr_panel_cell_t* cell = knob ? &v.cell[e - 1] : nullptr;
        bool live = !knob || cell->used, hot = knob && e - 1 == v.touched;
        double f = e == MR_PANEL_ENC_PART ? (v.parts > 1 ? (double)v.part_index / (v.parts - 1) : 0)
                 : e == MR_PANEL_ENC_PAGE ? (double)v.page / (v.pages - 1)
                 : cell->used && cell->count > 1 ? (double)cell->index / (cell->count - 1) : 0;
        th::knob(ctx, c, kKnobR, f, live, hot);
        ctx->setFont(name);
        ctx->setFontColor(live ? t.text : t.frame);
        const char* label = e == MR_PANEL_ENC_PART ? "Part" : e == MR_PANEL_ENC_PAGE ? "Page" : cell->used ? cell->name : "-";
        ctx->drawString(label, CRect(c.x - 75, c.y + kKnobR + 22, c.x + 75, c.y + kKnobR + 46), kCenterText);
        ctx->setFont(small);
        ctx->setFontColor(hot ? t.accent : t.dim);
        static const char* const kNames[MR_PANEL_ENCODERS] = {"K1", "K2", "K3", "K4", "K5", "K6", "PRESETS"};
        ctx->drawString(kNames[e], CRect(c.x - 75, c.y - kKnobR - 44, c.x + 75, c.y - kKnobR - 26), kCenterText);
    }
    for (int i = 0; i < v.pages; i++) {
        CRect tr = tabRect(i);
        bool sel = i == v.page;
        th::tile(ctx, tr, sel, t.accent, 4);
        ctx->setFont(tabFont);
        ctx->setFontColor(sel ? t.selectText : t.text);
        ctx->drawString(mr_panel_page_at((size_t)i)->title, tr, kCenterText);
    }
    setDirty(false);
}

void PanelView::onMouseDownEvent(VSTGUI::MouseDownEvent& event)
{
    if (!event.buttonState.isLeft()) return;
    int k = knobAt(event.mousePosition);
    if (k >= 0) {
        dragKnob = k;
        dragY = event.mousePosition.y;
        event.consumed = true;
        return;
    }
    for (int b = 0; b < kMixButtons; b++) {
        if (mixRect(b).pointInside(event.mousePosition)) {
            mixPress(b);
            event.consumed = true;
            return;
        }
    }
    for (int i = 0; i < PARAM_PARTS; i++) {
        for (int m = 0; m < 2; m++) {
            if (!lightRect(i, m).pointInside(event.mousePosition)) continue;
            const param_desc_t* d = param_by_key(m == 0 ? "part.mute" : "part.solo");
            if (event.modifiers.has(VSTGUI::ModifierKey::Alt)) { // only this part, like the Editor's mixer
                for (int q = 0; q < PARAM_PARTS; q++) {
                    uint16_t id = (uint16_t)(d->id + q);
                    uint8_t want = q == i;
                    if (plug->uiParam(id) != want) plug->uiEdit(id, want);
                }
            } else {
                uint16_t id = (uint16_t)(d->id + i);
                plug->uiEdit(id, plug->uiParam(id) ? 0 : 1);
            }
            invalid();
            event.consumed = true;
            return;
        }
    }
    for (int i = 0; i < PARAM_PARTS; i++) {
        if (partRect(i).pointInside(event.mousePosition)) {
            mr_panel_select_part(&panel, (uint8_t)i);
            invalid();
            event.consumed = true;
            return;
        }
    }
    for (int i = 0; i < (int)mr_panel_page_count(); i++) {
        if (tabRect(i).pointInside(event.mousePosition)) {
            mr_panel_set_page(&panel, (uint8_t)i);
            plug->panelPage = panel.page;
            invalid();
            event.consumed = true;
            return;
        }
    }
}

void PanelView::onMouseMoveEvent(VSTGUI::MouseMoveEvent& event)
{
    if (dragKnob < 0) return;
    int steps = (int)((dragY - event.mousePosition.y) / kPxPerStep); // up = more
    if (steps != 0) {
        turn(dragKnob, steps);
        dragY -= steps * kPxPerStep;
    }
    event.consumed = true;
}

void PanelView::onMouseUpEvent(VSTGUI::MouseUpEvent& event)
{
    if (dragKnob < 0) return;
    dragKnob = -1;
    event.consumed = true;
}

void PanelView::onMouseCancelEvent(VSTGUI::MouseCancelEvent& event)
{
    dragKnob = -1;
    event.consumed = true;
}

void PanelView::onMouseWheelEvent(VSTGUI::MouseWheelEvent& event)
{
    int k = knobAt(event.mousePosition);
    if (k < 0 || event.deltaY == 0) return;
    double dy = (event.flags & VSTGUI::MouseWheelEvent::DirectionInvertedFromDevice) ? -event.deltaY : event.deltaY;
    turn(k, dy > 0 ? 1 : -1);
    event.consumed = true;
}

// ---- DestGridView ------------------------------------------------------------------

VSTGUI::CRect DestGridView::cellRect(int out, int ch) const
{
    const VSTGUI::CRect& r = getViewSize();
    double w = (r.getWidth() - kLabelW) / 16, h = (r.getHeight() - kTitleH - kHeaderH) / MR_PLUGIN_OUTS;
    double x = r.left + kLabelW + ch * w, y = r.top + kTitleH + kHeaderH + out * h;
    return VSTGUI::CRect(x + 1, y + 1, x + w - 1, y + h - 1);
}

bool DestGridView::cellAt(VSTGUI::CPoint where, int& out, int& ch) const
{
    for (out = 0; out < MR_PLUGIN_OUTS; out++)
        for (ch = 0; ch < 16; ch++)
            if (cellRect(out, ch).pointInside(where)) return true;
    return false;
}

void DestGridView::draw(VSTGUI::CDrawContext* ctx)
{
    using namespace VSTGUI;
    const th::Theme& t = th::theme();
    const CColor kDim = t.dim, kAccent = t.select, kDark = t.selectText;
    const CRect& r = getViewSize();
    const int part = plug->selectedOut();
    uint8_t n = 0;
    const app_dest_t* d = plug->destList(n);
    int mine = 0;
    for (uint8_t i = 0; i < n; i++) mine += d[i].part == part;

    ctx->setDrawMode(kAntiAliasing);
    ctx->setFont(th::font(13));
    ctx->setFontColor(t.sec[3]); // the DEST section's hue (gen_uidesc.py HUE)
    std::string title = "WHERE PART " + std::to_string(part + 1) + " PLAYS";
    ctx->drawString(title.c_str(), CRect(r.left, r.top, r.right, r.top + 16), kLeftText);
    ctx->setFontColor(kDim);
    std::string count = mine == 1 ? "1 destination" : std::to_string(mine) + " destinations";
    ctx->drawString(count.c_str(), CRect(r.left, r.top, r.right, r.top + 16), kRightText);
    ctx->setFillColor(th::mix(t.sec[3], t.well, 0.55));
    ctx->drawRect(CRect(r.left, r.top + 18, r.right, r.top + 19), kDrawFilled);

    auto tiny = th::font(10);
    ctx->setFont(tiny);
    ctx->setFontColor(kDim);
    ctx->drawString("Out", CRect(r.left, r.top + kTitleH, r.left + kLabelW, r.top + kTitleH + kHeaderH), kLeftText);
    for (int ch = 0; ch < 16; ch++) {
        CRect c = cellRect(0, ch);
        ctx->drawString(std::to_string(ch + 1).c_str(), CRect(c.left - 2, r.top + kTitleH, c.right + 2, c.top - 1),
                        kCenterText);
    }
    for (int out = 0; out < MR_PLUGIN_OUTS; out++) {
        CRect lr = cellRect(out, 0);
        ctx->setFontColor(kDim);
        ctx->drawString(std::to_string(out + 1).c_str(), CRect(r.left, lr.top, r.left + kLabelW - 6, lr.bottom),
                        kRightText);
        for (int ch = 0; ch < 16; ch++) {
            CRect c = cellRect(out, ch);
            int here = app_dest_find(d, n, (uint8_t)part, (uint8_t)(out + 1), (uint8_t)ch);
            bool others = false;
            for (uint8_t i = 0; i < n && !others; i++)
                others = d[i].part != part && d[i].port == out + 1 && d[i].channel == ch;
            if (here >= 0) th::tile(ctx, c, true, kAccent, 2);
            else th::gradientRound(ctx, c, 2, t.fieldHi, t.field);
            if (here >= 0 && d[here].octave != 0) {
                ctx->setFontColor(kDark);
                std::string o = (d[here].octave > 0 ? "+" : "") + std::to_string(d[here].octave);
                ctx->drawString(o.c_str(), CRect(c.left, c.top - 1, c.right, c.bottom - 3), kCenterText);
            }
            if (others) { // a bar along the bottom: clear of the octave text
                ctx->setFillColor(here >= 0 ? kDark : kDim);
                ctx->drawRect(CRect(c.left + 2, c.bottom - 3, c.right - 2, c.bottom - 1), kDrawFilled);
            }
        }
    }
    setDirty(false);
}

void DestGridView::onMouseDownEvent(VSTGUI::MouseDownEvent& event)
{
    int out = 0, ch = 0;
    if (!event.buttonState.isLeft() || !cellAt(event.mousePosition, out, ch)) return;
    plug->toggleDest(out, ch);
    invalid();
    event.consumed = true;
}

void DestGridView::onMouseWheelEvent(VSTGUI::MouseWheelEvent& event)
{
    int out = 0, ch = 0;
    if (event.deltaY == 0 || !cellAt(event.mousePosition, out, ch)) return;
    double dy = (event.flags & VSTGUI::MouseWheelEvent::DirectionInvertedFromDevice) ? -event.deltaY : event.deltaY;
    plug->shiftDestOctave(out, ch, dy > 0 ? 1 : -1);
    invalid();
    event.consumed = true;
}

// ---- MixClearView ----------------------------------------------------------------

void MixClearView::draw(VSTGUI::CDrawContext* ctx)
{
    using namespace VSTGUI;
    const th::Theme& t = th::theme();
    mr_panel_host_t h = plug->mixHost();
    ctx->setDrawMode(kAntiAliasing);
    ctx->setFont(th::font(11, true));
    for (int k = 0; k < 2; k++) {
        bool solo = k == 0, any = mr_panel_mix_mask(&h, solo) != 0, recall = !any && plug->mixMemory[k];
        CRect b = button(k);
        th::tile(ctx, b, any, solo ? t.solo : t.mute, 3);
        ctx->setFontColor(any ? t.selectText : recall ? t.text : t.dim);
        ctx->drawString(solo ? (recall ? "RESOLO" : "UNSOLO") : (recall ? "REMUTE" : "UNMUTE"), b, kCenterText);
        if (recall) { // a lamp: something to bring back
            th::fillRound(ctx, CRect(b.right - 8, b.top + 3, b.right - 4, b.top + 7), 2, solo ? t.solo : t.mute);
        }
    }
    setDirty(false);
}

uint64_t MixClearView::signature() const
{
    mr_panel_host_t h = plug->mixHost();
    uint64_t s = (uint64_t)mr_panel_mix_mask(&h, true) << 48 | (uint64_t)mr_panel_mix_mask(&h, false) << 32;
    return s | (uint64_t)(plug->mixMemory[0] != 0) << 1 | (uint64_t)(plug->mixMemory[1] != 0);
}

void MixClearView::onMouseDownEvent(VSTGUI::MouseDownEvent& event)
{
    if (!event.buttonState.isLeft()) return;
    for (int k = 0; k < 2; k++) {
        if (!button(k).pointInside(event.mousePosition)) continue;
        mr_panel_host_t h = plug->mixHost();
        mr_panel_mix_toggle(&h, &plug->mixMemory[k], k == 0);
        event.consumed = true;
        invalid();
        return;
    }
}

// ---- MixerView ------------------------------------------------------------------

namespace {
uint16_t mixId(const char* key, int part) { return (uint16_t)(param_by_key(key)->id + part); }
} // namespace

VSTGUI::CRect MixerView::rect(int part, Hit what) const
{
    const VSTGUI::CRect& r = getViewSize();
    double x = r.left + part * stripW() + 3, w = stripW() - 6, half = (w - kGap) / 2;
    switch (what) {
    case kMute: return VSTGUI::CRect(x, r.top, x + half, r.top + kButtonH);
    case kSolo: return VSTGUI::CRect(x + half + kGap, r.top, x + w, r.top + kButtonH);
    default: return VSTGUI::CRect(x, r.top + kButtonH + kGap, x + w, r.bottom);
    }
}

MixerView::Hit MixerView::hitAt(VSTGUI::CPoint where, int& part) const
{
    for (part = 0; part < CHORD_MAX_PARTS; part++)
        for (Hit h : {kMute, kSolo, kGain})
            if (rect(part, h).pointInside(where)) return h;
    return kNone;
}

int MixerView::gainAt(VSTGUI::CPoint where, int part) const
{
    VSTGUI::CRect g = rect(part, kGain);
    int last = param_by_key("part.gain")->count - 1;
    double f = (where.x - g.left) / g.getWidth();
    int i = (int)std::lround(f * last);
    return i < 0 ? 0 : i > last ? last : i;
}

void MixerView::draw(VSTGUI::CDrawContext* ctx)
{
    using namespace VSTGUI;
    const th::Theme& t = th::theme();
    const CColor kDim = t.dim, kText = t.text, kDark = t.selectText, kMuteOn = t.mute, kSoloOn = t.solo,
                 kGainCol = t.accent, kGainDim = th::mix(t.accent, t.field, 0.65);
    const param_desc_t* gd = param_by_key("part.gain");
    app_config_t cfg {}; // only the mixer fields: enough for app_audible_parts
    for (int p = 0; p < CHORD_MAX_PARTS; p++) {
        cfg.chord.parts[p].mute = plug->uiParam(mixId("part.mute", p));
        cfg.chord.parts[p].solo = plug->uiParam(mixId("part.solo", p));
    }
    uint16_t audible = app_audible_parts(&cfg);
    ctx->setDrawMode(kAntiAliasing);
    auto tiny = th::font(11, true);
    ctx->setFont(tiny);
    for (int p = 0; p < CHORD_MAX_PARTS; p++) {
        bool on = (audible >> p) & 1u;
        for (Hit h : {kMute, kSolo}) {
            bool lit = h == kMute ? cfg.chord.parts[p].mute : cfg.chord.parts[p].solo;
            CRect b = rect(p, h);
            th::tile(ctx, b, lit, h == kMute ? kMuteOn : kSoloOn, 3);
            ctx->setFontColor(lit ? kDark : kDim);
            ctx->drawString(h == kMute ? "M" : "S", b, kCenterText);
        }
        CRect g = rect(p, kGain);
        int gi = plug->uiParam(mixId("part.gain", p));
        th::fillRound(ctx, g, 3, th::mix(t.screen, t.field, 0.6));
        th::strokeRound(ctx, CRect(g).inset(0.5, 0.5), 3, th::withAlpha(CColor(0, 0, 0), 0.6));
        CRect fill = g;
        fill.right = g.left + g.getWidth() * gi / (gd->count - 1);
        if (fill.getWidth() > 1)
            th::gradientRound(ctx, fill, 3, th::mix(on ? kGainCol : kGainDim, CColor(255, 255, 255), 0.2),
                              on ? kGainCol : kGainDim);
        double unity = g.left + g.getWidth() * 100.0 / 150.0; // the 100 % mark
        ctx->setFillColor(kText);
        ctx->drawRect(CRect(unity, g.top, unity + 1, g.bottom), kDrawFilled);
        // dark on the fill once it covers the number (centred), else light on the field
        ctx->setFontColor(!on ? kDim : gi * gd->step + gd->lo >= 95 ? kDark : kText);
        ctx->drawString(std::to_string(gi * gd->step + gd->lo).c_str(), g, kCenterText);
    }
    setDirty(false);
}

void MixerView::onMouseDownEvent(VSTGUI::MouseDownEvent& event)
{
    int part = 0;
    Hit h = hitAt(event.mousePosition, part);
    if (!event.buttonState.isLeft() || h == kNone) return;
    event.consumed = true;
    if (h == kGain) {
        uint16_t id = mixId("part.gain", part);
        if (event.clickCount == 2) {
            plug->uiEdit(id, (uint8_t)((100 - param_by_key("part.gain")->lo) / param_by_key("part.gain")->step));
        } else {
            dragPart = part;
            plug->uiBegin(id);
            plug->uiPerform(id, (uint8_t)gainAt(event.mousePosition, part));
        }
        invalid();
        return;
    }
    const char* key = h == kMute ? "part.mute" : "part.solo";
    if (event.modifiers.has(VSTGUI::ModifierKey::Alt)) { // only this one
        for (int p = 0; p < CHORD_MAX_PARTS; p++) {
            uint8_t want = p == part;
            if (plug->uiParam(mixId(key, p)) != want) plug->uiEdit(mixId(key, p), want);
        }
    } else {
        uint16_t id = mixId(key, part);
        plug->uiEdit(id, plug->uiParam(id) ? 0 : 1);
    }
    invalid();
}

void MixerView::onMouseMoveEvent(VSTGUI::MouseMoveEvent& event)
{
    if (dragPart < 0 || !event.buttonState.isLeft()) return;
    plug->uiPerform(mixId("part.gain", dragPart), (uint8_t)gainAt(event.mousePosition, dragPart));
    invalid();
    event.consumed = true;
}

void MixerView::onMouseUpEvent(VSTGUI::MouseUpEvent& event)
{
    if (dragPart < 0) return;
    plug->uiEnd(mixId("part.gain", dragPart));
    dragPart = -1;
    event.consumed = true;
}

void MixerView::onMouseWheelEvent(VSTGUI::MouseWheelEvent& event)
{
    int part = 0;
    if (event.deltaY == 0 || hitAt(event.mousePosition, part) != kGain) return;
    double dy = (event.flags & VSTGUI::MouseWheelEvent::DirectionInvertedFromDevice) ? -event.deltaY : event.deltaY;
    uint16_t id = mixId("part.gain", part);
    int i = plug->uiParam(id) + (dy > 0 ? 1 : -1), last = param_by_key("part.gain")->count - 1;
    plug->uiEdit(id, (uint8_t)(i < 0 ? 0 : i > last ? last : i));
    invalid();
    event.consumed = true;
}

// ---- StepGridView --------------------------------------------------------------

bool StepGridView::cellAt(VSTGUI::CPoint where, int& step) const
{
    const VSTGUI::CRect& r = getViewSize();
    if (where.y < r.top + kHeader || where.y >= r.bottom) return false;
    for (int i = 0; i < CHORD_PAT_MAX_STEPS; i++) {
        double x0 = cellX(i);
        if (where.x >= x0 && where.x < x0 + cellW() - 2) {
            step = i;
            return true;
        }
    }
    return false;
}

void StepGridView::onMouseDownEvent(VSTGUI::MouseDownEvent& event)
{
    int step;
    if (!cellAt(event.mousePosition, step)) return;
    using VSTGUI::ModifierKey;
    bool select = event.buttonState.isRight() || event.modifiers.has(ModifierKey::Control) ||
                  event.modifiers.has(ModifierKey::Super);
    if (select) {
        plug->selectStep(plug->selectedStep() == step ? -1 : step); // right-click / Cmd-click: edit it
        invalid();
        event.consumed = true;
    } else if (event.buttonState.isLeft()) {
        plug->toggleStep(plug->selectedOut(), step);
        event.consumed = true;
    }
}

void StepGridView::draw(VSTGUI::CDrawContext* ctx)
{
    using namespace VSTGUI;
    const th::Theme& tm = th::theme();
    const CColor kDim = tm.dim, kText = tm.text, kAccent = tm.accent, kRec = tm.rec, kPlay = tm.play;
    std::array<chord_pattern_t, kParts> pats;
    plug->readPatterns(pats);
    const CRect& r = getViewSize();
    ctx->setDrawMode(kAntiAliasing);
    auto smallFont = th::font(13), bigFont = th::font(16, true);
    ctx->setFont(smallFont);

    const int o = std::clamp(plug->selectedOut(), 0, kParts - 1);
    const bool active = true, clocked = plug->onPatternClock(o);
    const int len = plug->patternLength(o);
    const chord_pattern_t& pat = pats[o];

    // Header: bar numbers; on the right, which out and its recording state.
    ctx->setFontColor(kDim);
    for (int bar = 0; bar < CHORD_PAT_MAX_STEPS / 16; bar++) {
        CRect t(cellX(bar * 16), r.top, cellX(bar * 16) + 60, r.top + 16);
        ctx->drawString(("bar " + std::to_string(bar + 1)).c_str(), t, kLeftText);
    }
    int armed = -1;
    int st = plug->recState(armed);
    std::string text = "Part " + std::to_string(o + 1) + ": ";
    {
        static const char* const k_states[] = {"Rec ready", "waiting (next bar / first key)", "RECORDING", "OVERDUB"};
        text += k_states[st & 3];
        if (!clocked) text += "  \xC2\xB7  plays at its Rate (Clock = Pattern or Rhythm = Sequence to play this)";
    }
    bool live = active && armed == o && st != APP_REC_IDLE;
    if (live) {
        // recording (or cued for it): big and red, so it can't be missed
        static const char* const k_live[] = {"", "\xE2\x97\x8F REC: waiting for the next bar / first key",
                                             "\xE2\x97\x8F RECORDING", "\xE2\x97\x8F OVERDUB"};
        text = std::string(k_live[st & 3]) + "  (Part " + std::to_string(o + 1) + ")";
        ctx->setFont(bigFont);
    }
    ctx->setFontColor(live ? kRec : kDim);
    ctx->drawString(text.c_str(), CRect(r.left + 280, r.top, r.right, r.top + 18), kRightText);
    ctx->setFont(smallFont);

    // the note span (sequences), for the piano roll
    int lo = 127, hi = 0;
    for (const chord_pat_step_t& s : pat.steps)
        for (int k = 0; k < s.count && k < CHORD_MAX_VOICES; k++) {
            lo = std::min(lo, (int)s.notes[k].note);
            hi = std::max(hi, (int)s.notes[k].note);
        }
    const double w = cellW(), y0 = r.top + kHeader, cellH = r.bottom - y0;
    const int head = active ? plug->playhead(o) : -1;
    const bool recording = active && armed == o && st != APP_REC_IDLE;
    for (int i = 0; i < CHORD_PAT_MAX_STEPS; i++) {
        CRect c(cellX(i), y0, cellX(i) + w - 2, y0 + cellH);
        bool inLoop = i < len;
        const chord_pat_step_t& s = pat.steps[i];
        // a key: lit from above; beats a shade lighter, steps past the length dark
        CColor top = tm.fieldHi, bottom = tm.field;
        if (inLoop && i % 4 == 0) {
            top = th::mix(top, tm.text, 0.10);
            bottom = th::mix(bottom, tm.text, 0.06);
        }
        if (!inLoop) {
            top = th::mix(tm.field, tm.well, 0.6);
            bottom = tm.well;
        }
        th::gradientRound(ctx, c, 3, top, bottom);
        th::strokeRound(ctx, CRect(c).inset(0.5, 0.5), 3,
                        recording ? th::withAlpha(kRec, 0.8) : th::withAlpha(CColor(0, 0, 0), 0.7));
        if (i == head) { // the playhead
            th::fillRound(ctx, c, 3, th::withAlpha(kPlay, 0.14));
            th::strokeRound(ctx, CRect(c).inset(1, 1), 3, kPlay, 2);
        }
        if (i == plug->selectedStep()) // the step the strip below edits
            th::strokeRound(ctx, CRect(c).inset(-1.5, -1.5), 4, kText, 2);
        if (!(s.flags & CHORD_PAT_TRIG)) continue;
        double nudge = (w - 2) * s.micro / 256.0; // +-half a cell at +-64
        if (s.count) {
            // a sequence step: its notes as short bars at their pitch (a mini piano roll)
            CColor on = kAccent;
            if (!inLoop || !active) on.alpha /= 3;
            ctx->setFillColor(on);
            for (int k = 0; k < s.count && k < CHORD_MAX_VOICES; k++) {
                double y = c.bottom - 5 - (cellH - 11) * (s.notes[k].note - lo) / std::max(1, hi - lo);
                CRect t(c.left + 3 + nudge, y - 2, c.right - 3 + nudge, y + 2);
                t.left = std::max(t.left, c.left + 1);
                t.right = std::min(t.right, c.right - 1);
                th::fillRound(ctx, t, 1.5, on);
            }
        } else {
            // a rhythm trig: height = accent
            CColor on = clocked ? kAccent : kText; // white: recorded, but the out plays on Rate
            if (!inLoop || !active) on.alpha /= 3;
            double vel = (s.vel > 127 ? 127 : s.vel) / 127.0;
            CRect t(c.left + 3 + nudge, c.bottom - 4 - (cellH - 8) * (0.25 + 0.75 * vel), c.right - 3 + nudge, c.bottom - 4);
            t.left = std::max(t.left, c.left + 1);
            t.right = std::min(t.right, c.right - 1);
            th::fillRound(ctx, CRect(t).inset(-2, -2), 4, th::withAlpha(on, on.alpha / 255.0 * 0.25)); // glow
            th::gradientRound(ctx, t, 2, th::mix(on, CColor(255, 255, 255), 0.3), on);
        }
    }
    setDirty(false);
}

// ---- StepEditView ----------------------------------------------------------------

double StepEditView::fieldW(int f) const
{
    switch (f) {
    case STEP_F_TRIG: case STEP_F_TIE: return 52;
    case STEP_F_COND: return 84;
    case STEP_F_LENGTH: return 72;
    default: return 62;
    }
}

VSTGUI::CRect StepEditView::fieldRect(int f) const
{
    const VSTGUI::CRect& r = getViewSize();
    double x = r.left + kLabelW;
    for (int i = 0; i < f; i++) x += fieldW(i) + kGap;
    return VSTGUI::CRect(x, r.top, x + fieldW(f), r.bottom);
}

int StepEditView::fieldAt(VSTGUI::CPoint where) const
{
    for (int f = 0; f < STEP_NUM_FIELDS; f++) {
        if (fieldRect(f).pointInside(where)) return f;
    }
    return -1;
}

bool StepEditView::value(int f, uint8_t& index) const
{
    int step = plug->selectedStep(), out = plug->selectedOut();
    if (step < 0 || step >= CHORD_PAT_MAX_STEPS || out < 0 || out >= kParts) return false;
    std::array<chord_pattern_t, kParts> pats;
    plug->readPatterns(pats);
    index = step_field_get(&pats[out].steps[step], (uint8_t)f, plug->stepTicks(out));
    return true;
}

void StepEditView::draw(VSTGUI::CDrawContext* ctx)
{
    using namespace VSTGUI;
    const th::Theme& t = th::theme();
    const CColor kDim = t.dim, kText = t.text, kAccent = t.accent;
    auto smallFont = th::font(13), bodyFont = th::font(15), headFont = th::font(16, true);
    const CRect& r = getViewSize();
    ctx->setDrawMode(kAntiAliasing);
    int step = plug->selectedStep();
    if (step < 0) {
        ctx->setFont(smallFont);
        ctx->setFontColor(kDim);
        ctx->drawString("Right-click (or Cmd-click) a step to edit it: accent, length, micro-timing, condition, "
                        "tie, and a Sequence's notes. Click a field for its menu, or scroll over it.",
                        CRect(r.left, r.top + kNameH, r.right, r.bottom), kLeftText);
        setDirty(false);
        return;
    }
    ctx->setFont(headFont);
    ctx->setFontColor(kAccent);
    ctx->drawString(("STEP " + std::to_string(step + 1)).c_str(), CRect(r.left, r.top + kNameH, r.left + kLabelW, r.bottom),
                    kLeftText);
    bool seq = plug->playsSequence(plug->selectedOut());
    for (int f = 0; f < STEP_NUM_FIELDS; f++) {
        CRect fr = fieldRect(f);
        uint8_t idx = 0;
        value(f, idx);
        char text[32];
        step_field_format((uint8_t)f, idx, text, sizeof text);
        bool dim = f >= STEP_F_NOTE1 && !seq; // notes only play on a Sequence out
        ctx->setFont(smallFont);
        ctx->setFontColor(kDim);
        ctx->drawString(step_field_name((uint8_t)f), CRect(fr.left, fr.top, fr.right, fr.top + kNameH), kCenterText);
        CRect box(fr.left, fr.top + kNameH + 1, fr.right, fr.bottom);
        th::tile(ctx, box, false, kAccent, 4);
        ctx->setFont(bodyFont);
        ctx->setFontColor(dim ? kDim : kText);
        ctx->drawString(text, box, kCenterText);
    }
    setDirty(false);
}

void StepEditView::onMouseDownEvent(VSTGUI::MouseDownEvent& event)
{
    using namespace VSTGUI;
    int f = fieldAt(event.mousePosition);
    uint8_t current = 0;
    if (f < 0 || !event.buttonState.isLeft() || !value(f, current)) return;
    int out = plug->selectedOut(), step = plug->selectedStep();
    auto menu = makeOwned<COptionMenu>(fieldRect(f), nullptr, -1);
    menu->setStyle(COptionMenu::kPopupStyle | COptionMenu::kCheckStyle);
    for (int i = 0; i < step_field_count((uint8_t)f); i++) {
        char text[32];
        step_field_format((uint8_t)f, (uint8_t)i, text, sizeof text);
        menu->addEntry(text);
    }
    menu->setCurrent(current);
    CPoint where = fieldRect(f).getTopLeft();
    localToFrame(where);
    Plugin* p = plug;
    menu->popup(getFrame(), where, [p, out, step, f](COptionMenu* m) {
        int32_t v = m->getLastResult();
        if (v >= 0) p->setStepField(out, step, f, v);
    });
    event.consumed = true;
}

void StepEditView::onMouseWheelEvent(VSTGUI::MouseWheelEvent& event)
{
    int f = fieldAt(event.mousePosition);
    uint8_t current = 0;
    if (f < 0 || event.deltaY == 0 || !value(f, current)) return;
    double dy = (event.flags & VSTGUI::MouseWheelEvent::DirectionInvertedFromDevice) ? -event.deltaY : event.deltaY;
    int next = current + (dy > 0 ? 1 : -1);
    if (next < 0 || next >= step_field_count((uint8_t)f)) return;
    plug->setStepField(plug->selectedOut(), plug->selectedStep(), f, next);
    event.consumed = true;
}

// ---- what each view shows (signatures: the timers repaint on change only) -----------------

uint64_t PanelView::signature() const
{
    mr_panel_view_t v;
    std::memset(&v, 0, sizeof v); // padding too: the hash reads every byte
    mr_panel_view(&panel, &v);
    mr_panel_host_t h = plug->mixHost();
    uint16_t mix[5] = {mr_panel_mix_mask(&h, true), mr_panel_mix_mask(&h, false), plug->mixMemory[0], plug->mixMemory[1],
                       (uint16_t)mr_panel_hold_get(&h)};
    return th::hashOf(mix, th::hashOf(dragKnob, th::hashOf(v)));
}

uint64_t DestGridView::signature() const
{
    uint8_t n = 0;
    const app_dest_t* d = plug->destList(n);
    return th::hashOf(plug->selectedOut(), th::hashBytes(d, n * sizeof *d));
}

uint64_t MixerView::signature() const
{
    uint64_t h = th::hashOf(0);
    for (int p = 0; p < CHORD_MAX_PARTS; p++) {
        uint8_t v[3] = {plug->uiParam(mixId("part.mute", p)), plug->uiParam(mixId("part.solo", p)),
                        plug->uiParam(mixId("part.gain", p))};
        h = th::hashOf(v, h);
    }
    return h;
}

uint64_t StepGridView::signature() const
{
    const int o = std::clamp(plug->selectedOut(), 0, kParts - 1);
    int armed = -1;
    int st = plug->recState(armed);
    int v[] = {o, (int)plug->patternSeq(), plug->playhead(o), st, armed, plug->selectedStep(),
               plug->patternLength(o), plug->onPatternClock(o)};
    return th::hashOf(v);
}

uint64_t StepEditView::signature() const
{
    const int o = plug->selectedOut();
    bool ok = o >= 0 && o < kParts;
    int v[] = {o, plug->selectedStep(), (int)plug->patternSeq(), ok && plug->playsSequence(o),
               ok ? (int)plug->stepTicks(o) : 0};
    return th::hashOf(v);
}

} // namespace Steinberg::Vst::MidiRanger

//------------------------------------------------------------------------------
BEGIN_FACTORY_DEF("midi-ranger", "https://github.com/", "mailto:")

DEF_CLASS2(INLINE_UID_FROM_FUID(Steinberg::Vst::MidiRanger::kClassUID),
           PClassInfo::kManyInstances,
           kVstAudioEffectClass,
           "midi-ranger",
           0, // single-component effects can't be distributed
           "Fx",
           MR_VERSION_STR,
           kVstVersionString,
           Steinberg::Vst::MidiRanger::Plugin::createInstance)

END_FACTORY
