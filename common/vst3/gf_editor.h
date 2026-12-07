//------------------------------------------------------------------------------
// gf_editor.h - The family's editor base and widgets (VSTGUI, no .uidesc: layouts are code).
//
// EditorBase owns the frame, a 30 Hz timer, and every parameter control. A control is bound to
// a parameter's first instance (`base`) and a binding:
//   kFixed     that ID
//   kSelected  per-part settings follow the selected part ("edit.part")
//   kStrip     per-part settings of mixer strip k: part = the plug-in's bank start + k
// retarget() moves every control to its current ID (setTag) when the part or bank changes.
// Edits go to the host as gestures (beginEdit / performEdit / endEdit); the timer brings
// host-side changes (automation, presets) back into the controls.
//------------------------------------------------------------------------------
#pragma once

#include "gf_plugin.h" // first: the SDK's single-component header

#include <functional>
#include <string>
#include <vector>

#include "public.sdk/source/vst/vstguieditor.h"
#include "vstgui/lib/controls/ccontrol.h"
#include "vstgui/lib/cframe.h"
#include "vstgui/lib/cview.h"
#include "vstgui/lib/cvstguitimer.h"
#include "vstgui/lib/events.h"

#include "gf_draw.h"

namespace gf {

class EditorBase;

enum Bind { kFixed, kSelected, kStrip };

// The mixer's solo lights yellow (console convention; mute uses the style's accent).
inline const VSTGUI::CColor kSoloColor(240, 214, 60);

// A control bound to a parameter (see above). Vertical drag (Shift: fine), wheel, double-click
// (or Alt-click) = default. Stepped parameters move a whole step at a time.
class ParamControl : public VSTGUI::CControl
{
public:
    ParamControl(const VSTGUI::CRect& r, EditorBase* ed, ParamID base, Bind bind, int strip, std::string label);
    ParamID base;
    Bind bind;
    int strip;
    std::string label;
    int steps = 0;        // 0 = continuous
    bool bipolar = false; // arc from the middle
    bool dragging = false, hover = false;
    bool horizontal = false; // drag sideways (a horizontal slider) instead of up / down
    double dragPerPixel = 1.0 / 180.0;

    std::string valueText() const;
    // Bind to another parameter (steps and bipolar follow it); the editor's retarget() moves it there.
    void rebase(ParamID b, Bind bd);
    void onMouseDownEvent(VSTGUI::MouseDownEvent& event) override;
    void onMouseMoveEvent(VSTGUI::MouseMoveEvent& event) override;
    void onMouseUpEvent(VSTGUI::MouseUpEvent& event) override;
    void onMouseCancelEvent(VSTGUI::MouseCancelEvent& event) override;
    void onMouseWheelEvent(VSTGUI::MouseWheelEvent& event) override;
    void onMouseEnterEvent(VSTGUI::MouseEnterEvent& event) override;
    void onMouseExitEvent(VSTGUI::MouseExitEvent& event) override;
    CLASS_METHODS_NOCOPY(ParamControl, CControl)

protected:
    EditorBase* ed;
    void edit(double v); // during a gesture
    void gesture(double v); // a whole one
    virtual bool clickSets() const { return false; } // a click (not a drag) sets the value
    virtual double valueAt(VSTGUI::CPoint) const { return getValue(); }
    double quantize(double v) const;
    double startValue = 0, startY = 0, startX = 0, accum = 0;
};

enum class ValueShow { kHover, kAlways, kNever };

class Knob : public ParamControl
{
public:
    Knob(const VSTGUI::CRect& r, EditorBase* ed, ParamID base, Bind bind, int strip, std::string label, double radius,
         ValueShow show = ValueShow::kHover, double labelSize = 13);
    void draw(VSTGUI::CDrawContext* ctx) override;
    double radius, labelSize;
    ValueShow show;
};

// Vertical fader with an LED ladder lit up to its value.
class Fader : public ParamControl
{
public:
    Fader(const VSTGUI::CRect& r, EditorBase* ed, ParamID base, Bind bind, int strip, std::string label);
    void draw(VSTGUI::CDrawContext* ctx) override;
    void onMouseDownEvent(VSTGUI::MouseDownEvent& event) override;
    bool ladder = true;
    bool slim = false;              // a thin slot and a small cap (narrow strips: a mixer's A / R)
    std::function<double()> meter; // optional: the ladder shows this level (a meter) instead of the value
    int shownMeter = -1;
    bool pollMeter(); // the editor's timer: true if the meter's lit segments changed (then it needs a repaint)
};

// Horizontal slider: the label on the left (the value while hovered / dragged), a slot lit from
// its left end up to the cap. Drag sideways (Shift: fine), wheel, double-click = default.
class HSlider : public ParamControl
{
public:
    HSlider(const VSTGUI::CRect& r, EditorBase* ed, ParamID base, Bind bind, int strip, std::string label,
            double labelWidth = 34);
    void draw(VSTGUI::CDrawContext* ctx) override;
    double labelWidth, textSize = 9.5;
    VSTGUI::CRect slot() const; // the slot (the cap travels its length)
};

// Dedicated Octatrack-style horizontal Scene crossfader (0% A .. 100% B): click-to-jump + drag,
// center detent at 50/50, double-click = 50%, Alt-click = nearest endpoint, wheel.
class SceneFader : public ParamControl
{
public:
    SceneFader(const VSTGUI::CRect& r, EditorBase* ed, ParamID id);
    void draw(VSTGUI::CDrawContext* ctx) override;
    void onMouseDownEvent(VSTGUI::MouseDownEvent& event) override;
    void onMouseMoveEvent(VSTGUI::MouseMoveEvent& event) override;

protected:
    bool clickSets() const override { return true; }
    double valueAt(VSTGUI::CPoint p) const override;
};

// A hardware button: a toggle (0/1), or a list it steps through. LED + text.
class Toggle : public ParamControl
{
public:
    Toggle(const VSTGUI::CRect& r, EditorBase* ed, ParamID base, Bind bind, int strip, std::string label,
           bool ledOnly = false);
    void draw(VSTGUI::CDrawContext* ctx) override;
    void onMouseDownEvent(VSTGUI::MouseDownEvent& event) override;
    bool ledOnly;
    std::string onText; // shown when on (else the label)
    // lamp: no LED, the whole button lights in litColor when on (narrow buttons: M / S)
    bool lamp = false;
    VSTGUI::CColor litColor;
    double textSize = 11.5;
    std::function<void()> onCmdClick; // optional: Cmd-click (Ctrl on Windows) does this instead
    std::function<void()> onAltClick; // optional: Alt-click does this (instead of the default)
    // optional: a small light in the top-right corner for another state (solo safe)
    std::function<bool()> mark;
    VSTGUI::CColor markColor;
    bool shownMark = false;
    bool poll(); // the editor's timer: true if the mark changed
};

// A row of options (a list parameter), each with an LED.
class Segmented : public ParamControl
{
public:
    Segmented(const VSTGUI::CRect& r, EditorBase* ed, ParamID base, Bind bind, int strip,
              std::vector<std::string> names);
    void draw(VSTGUI::CDrawContext* ctx) override;
    void onMouseDownEvent(VSTGUI::MouseDownEvent& event) override;
    std::vector<std::string> names;
    bool vertical = false;
    int columns = 0; // > 0: a grid this many wide
    int cellAt(VSTGUI::CPoint p) const;
    VSTGUI::CRect cellRect(int k) const;
};

// A button that does something (not a parameter).
class ActionButton : public VSTGUI::CView
{
public:
    ActionButton(const VSTGUI::CRect& r, std::string text, std::function<void()> onClick,
                 std::function<bool()> lit = nullptr);
    void draw(VSTGUI::CDrawContext* ctx) override;
    void onMouseDownEvent(VSTGUI::MouseDownEvent& event) override;
    void onMouseUpEvent(VSTGUI::MouseUpEvent& event) override;
    void onMouseCancelEvent(VSTGUI::MouseCancelEvent& event) override;
    std::string text;
    std::function<void()> onClick;
    std::function<bool()> lit;
    std::function<void()> onRepeat; // held: called again and again (optional)
    VSTGUI::CColor litColor;
    double textSize = 12;
    bool down = false;
    bool shownLit = false;
    // optional: a small lamp in the top-right corner (a bank holding a soloed part)
    std::function<bool()> flag;
    VSTGUI::CColor flagColor;
    bool shownFlag = false;
    std::function<std::string()> label; // optional: the text, polled (UNSOLO / RESOLO)
    bool poll(); // the editor's timer: true if lit / flag / label changed (then it needs a repaint)
};

// Draws with a function; repaints when its signature changes (polled by the editor's timer).
// Optional mouse handling through `onMouse` (down: true; return true if it took the click).
class Painter : public VSTGUI::CView
{
public:
    using Paint = std::function<void(VSTGUI::CDrawContext*, const VSTGUI::CRect&)>;
    Painter(const VSTGUI::CRect& r, Paint paint, std::function<uint64_t()> signature = nullptr);
    void draw(VSTGUI::CDrawContext* ctx) override;
    bool poll(); // true: it needs a repaint
    void onMouseDownEvent(VSTGUI::MouseDownEvent& event) override;
    void onMouseMoveEvent(VSTGUI::MouseMoveEvent& event) override;
    void onMouseUpEvent(VSTGUI::MouseUpEvent& event) override;
    void onMouseWheelEvent(VSTGUI::MouseWheelEvent& event) override;
    Paint paint;
    std::function<uint64_t()> signature;
    std::function<bool(VSTGUI::CPoint, int clicks, bool shift)> onDown;
    std::function<void(VSTGUI::CPoint)> onDrag;
    std::function<void()> onUp;
    std::function<void(VSTGUI::CPoint, double dy)> onWheel;
    bool always = false; // repaint every tick (scopes)
    bool alt = false;    // Alt (Option) was down at the last mouse-down (read it in onDown)
    uint64_t shown = 0;
    bool dragging = false;
};

class EditorBase : public Steinberg::Vst::VSTGUIEditor, public VSTGUI::IControlListener
{
public:
    EditorBase(SynthPlugin* plugin, int width, int height);
    ~EditorBase() override;
    bool PLUGIN_API open(void* parent, const VSTGUI::PlatformType& platformType) override;
    void PLUGIN_API close() override;

    // The synth's layout, into the frame.
    virtual void build(VSTGUI::CFrame* frame) = 0;
    virtual void tick() {} // 30 Hz, after the controls are synced

    static constexpr int kSceneBarH = 48; // top-level Scenes crossfader bar height
    SynthPlugin* plug;
    VSTGUI::CFrame* getFrameView() const { return frame; }
    VSTGUI::CViewContainer* getBodyView() const { return body ? body : (VSTGUI::CViewContainer*)frame; }

    // Add views (they're owned by the body container by default, or `into` when specified).
    template <typename T> T* add(T* v, VSTGUI::CViewContainer* into = nullptr)
    {
        (into ? into : getBodyView())->addView(v);
        if (auto* c = dynamic_cast<ParamControl*>(static_cast<VSTGUI::CView*>(v))) registerControl(c);
        if (auto* p = dynamic_cast<Painter*>(static_cast<VSTGUI::CView*>(v))) painters.push_back(p);
        return v;
    }
    void registerControl(ParamControl* c);
    ParamID currentTag(const ParamControl* c);
    void retarget();
    void forget(VSTGUI::CView* v); // a view is going away

    // From the plug-in (UI thread).
    void paramChanged(ParamID tag);
    void stateLoaded() { needSync = true; }

    // An edit can be taken over before it reaches the host (key-map learn): phase 0 begin,
    // 1 value, 2 end. Return true to keep it from the host.
    virtual bool interceptEdit(VSTGUI::CControl*, int /*phase*/) { return false; }

    // IControlListener
    void valueChanged(VSTGUI::CControl* c) override;
    void controlBeginEdit(VSTGUI::CControl* c) override;
    void controlEndEdit(VSTGUI::CControl* c) override;

    std::string text(ParamID tag, double norm) { return plug->paramText(tag, norm); }

    // ---- shared pieces (gf_pages.cpp), drawn in the synth's Style ---------------------------
    // A knob whose top-left is `cell`'s, sized for its radius and labels.
    Knob* knobAt(const VSTGUI::CRect& cell, ParamID id, const char* label, double r, ValueShow show = ValueShow::kHover,
                 double labelSize = 13, Bind bind = kSelected, VSTGUI::CViewContainer* into = nullptr);
    // Knobs spread evenly across `area` (key, label). Keys: the engine's, "host:..." or "ranger:...".
    void knobRow(const VSTGUI::CRect& area, double top, double r, std::vector<std::pair<const char*, const char*>> keys,
                 ValueShow show, double labelSize, std::vector<VSTGUI::CView*>* page = nullptr);
    // A knob for UI state (not a parameter): drag / wheel steps through 0..count-1.
    Painter* uiKnob(const VSTGUI::CRect& r, const char* label, std::function<int()> get, std::function<void(int)> set,
                    int count, std::function<std::string(int)> fmt, std::vector<VSTGUI::CView*>* page);
    // midi-ranger's drawer pages, laid out in `drawer` (a drawer: tabs on top, ~142 px high):
    // ARP (the selected part's arp, TO SYNTH), CHORDS (the chord engine), RANGER (its own panel
    // on an LCD with 5 encoders).
    void arpPage(const VSTGUI::CRect& drawer, std::vector<VSTGUI::CView*>& page);
    void chordsPage(const VSTGUI::CRect& drawer, std::vector<VSTGUI::CView*>& page);
    void rangerPage(const VSTGUI::CRect& drawer, std::vector<VSTGUI::CView*>& page);
    // MOD: audio-reactive modulation (gf_mod.h), laid out in `area` (a drawer page's content):
    // slot buttons (1..4 the selected part's, M1..M4 the master's; a lamp while a slot moves its
    // destination), the slot's seven knobs, meters (Sidechain 1..4 and the slot's envelope).
    // exBase: where the engine's status_ex has its GF_MOD_EX block. `noun`: "PART" / "TRACK".
    void modPage(const VSTGUI::CRect& area, std::vector<VSTGUI::CView*>& page, int exBase, const char* noun, double r,
                 ValueShow show, double labelSize);
    // Top-level 16-slot Scenes + horizontal A/B crossfader bar (always visible at top of editor).
    void sceneBar(const VSTGUI::CRect& bar, VSTGUI::CViewContainer* into);

    // A view needs a repaint this tick.
    void dirty(VSTGUI::CView* v);

protected:
    int width, height;
    VSTGUI::CViewContainer* body = nullptr; // synth layout sits under the top SceneBar
    std::vector<ParamControl*> controls;
    std::vector<Painter*> painters;
    VSTGUI::SharedPointer<VSTGUI::CVSTGUITimer> timer;
    bool needRetarget = false, needSync = false;
    int shownPart = -1, shownBank = -1;
    mr_panel_t panel {}; // midi-ranger's panel (rangerPage)
    void onTimer();
};

} // namespace gf
