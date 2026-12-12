#!/usr/bin/env python3
"""
gen_uidesc.py - writes midi-ranger.uidesc, the VSTGUI layout of the plug-in editor.

The VST3 build runs it (src/platform/vst3/CMakeLists.txt) with the parameter
table dumped by mr_params_json, so the layout can't drift from the parameters:

    python3 gen_uidesc.py --params params.json --out midi-ranger.uidesc

Layout: one part at a time, like the hardware panel (and Elektron-style track
selection). From the top:

  - GLOBAL: chord detection, the ensemble arp, its step list (always shown)
  - PART: the "edit.part" selector, Parts 1..16 (plan/04), and the part mixer under it
  - the selected part's page: every per-part setting, in groups
  - RECORD (acts on the selected output) and its step grid

A second template, "panel", is the hardware control panel (M16, src/ui/panel.c):
the "Panel" / "Editor" buttons swap between the two (VST3Editor::exchangeView).

Per-part controls are bound here to the Part 1 instance (`id + 0`). The editor
(mr_vst3.cpp, Plugin::retarget) re-binds every per-part control to
`id + edit.part` whenever the selection changes, so one set of controls edits
any output. VST3Editor fills the menus from the parameters' own value strings,
so this file only places controls and names their parameter IDs, which it looks
up by key (src/core/params.c).

A new per-part setting = one cell in PAGE (and nothing in the editor code).
"""
import argparse
import json

ap = argparse.ArgumentParser()
ap.add_argument("--params", required=True, help="JSON from mr_params_json")
ap.add_argument("--out", required=True)
args = ap.parse_args()
with open(args.params) as f:
    PARAMS = {p["key"]: p for p in json.load(f)}


def P(key):
    """First ID of a parameter (per-out / per-step instances follow it)."""
    return PARAMS[key]["id"]


NUM_PARTS = PARAMS["edit.part"]["count"]
NUM_STEPS = PARAMS["step.part"]["instances"]
assert PARAMS["part.plays"]["instances"] == NUM_PARTS

W = 1360
MARGIN = 20

# The selected output's page: rows of groups; each group is (title, [(label, width, key)]).
PAGE = [
    [
        ("VOICING: which notes", [("Plays", 120, "part.plays"),
                                  ("Inversion", 98, "part.inversion"), ("Reach", 60, "part.reach"),
                                  ("Octave", 45, "part.octave"), ("Voices", 45, "part.voices"),
                                  ("Harmony", 55, "part.harmony"), ("Harm mode", 80, "part.harmony_mode")]),
        ("RHYTHM: when they play", [("Rhythm", 105, "part.rhythm"), ("Rate", 55, "part.rate"),
                                    ("Gate", 55, "part.gate"), ("Span", 60, "part.span"),
                                    ("Swing", 55, "part.swing")]),
        ("ECHO: replays another part", [("Follows", 65, "part.follow"), ("Delay", 60, "part.delay"),
                                       ("Shift", 55, "part.shift"), ("Level", 55, "part.level")]),
        ("NUDGE", [("Nudge", 55, "part.nudge")]),
    ],
    [
        ("FEEL: how they're played", [("Strum", 60, "part.strum"), ("Strum dir", 80, "part.strum_dir"),
                                      ("Velocity", 85, "part.velocity"), ("Balance", 125, "part.balance"),
                                      ("Humanize", 60, "part.humanize")]),
        ("CHANCE: whether they play", [("Chance", 60, "part.chance"), ("Condition", 75, "part.cond"),
                                       ("Neighbour", 75, "part.neighbor")]),
        ("VINTAGE: pitch drift", [("Vintage", 60, "part.vintage"), ("Drift", 70, "part.drift"),
                                  ("Bend range", 75, "part.bend_range")]),
    ],
    [
        ("RANDOM: variation (every stepped rhythm, sequences too)", [
            ("Rnd octave", 75, "part.rand_oct"), ("Rnd note", 75, "part.rand_note"),
            ("Ratchet", 60, "part.ratchet"), ("Ratchet max", 80, "part.ratchet_max"),
            ("Lock", 70, "part.lock"), ("Seed", 50, "part.seed")]),
        ("PATTERN (arps: Clock = Pattern; or Rhythm = Sequence)", [
            ("Clock", 80, "part.clock"), ("Length", 55, "part.pat_length"),
            ("Quantize", 70, "part.quantize"), ("Transpose", 85, "part.seq_mode"),
            ("Seq shift", 65, "part.seq_shift"), ("Gating", 60, "part.seq_gate")]),
    ],
]
COL_GAP, GROUP_GAP = 8, 28
# Each section's hue (Theme::sec, 0..9): neighbours differ, so you can find your way by colour.
HUE = {"GLOBAL": 0, "ENSEMBLE": 1, "PART": 2, "VOICING": 3, "RHYTHM": 4, "ECHO": 5, "NUDGE": 6, "FEEL": 7,
       "CHANCE": 8, "VINTAGE": 9, "RANDOM": 1, "PATTERN": 0, "DEST": 3, "RECORD": 6}
MIXER_H = 40       # the part mixer's height
THEME_W = 128      # the theme switch (ThemeSwitchView)
GROUP_H = 64       # group title + rule + label + menu
ROW_PITCH = 74
GRID_HEADER = 22   # StepGridView::kHeader (bar numbers, recording state)
GRID_CELLS_H = 64  # one tall row: room for a sequence's notes

tags = {}


def tag(name, pid):
    tags[name] = pid
    return name


def attrs(**kw):
    return " ".join('%s="%s"' % (k.replace("_", "-"), v) for k, v in kw.items())


Y_OFF = 0  # everything under the header + scene bar + song bar moves down by HEADER_EXTRA
HEADER_EXTRA = 136
SCENE_BAR_Y = 88
SCENE_BAR_H = 42
SONG_BAR_Y = 134
SONG_BAR_H = 36


def view(cls, x, y, w, h, **kw):
    y += Y_OFF
    kw = dict({"class": cls, "origin": "%d, %d" % (x, y), "size": "%d, %d" % (w, h)}, **kw)
    return "<view %s/>" % attrs(**kw)


def label(x, y, w, h, text, font="Body", color="Text", align="left", **kw):
    return view("CTextLabel", x, y, w, h, title=text, font=font, font_color=color,
                transparent="true", style_no_frame="true", text_alignment=align, **kw)


def menu(x, y, w, h, name):
    return view("COptionMenu", x, y, w, h, control_tag=name, font="Body",
                font_color="Text", back_color="Field", frame_color="Frame",
                style_round_rect="true", round_rect_radius="4", text_alignment="center",
                menu_popup_style="true", menu_check_style="true")


def button(x, y, w, h, title, name):
    """A momentary button: 1 while held (HoldButton in mr_vst3.cpp)."""
    return view("CTextButton", x, y, w, h, title=title, control_tag=name, custom_view_name="HoldButton",
                font="Body", text_color="Text", text_color_highlighted="SelectText",
                frame_color="Frame", gradient="Button", gradient_highlighted="ButtonDown",
                round_radius="4")


def checkbox(x, y, w, h, title, name):
    return view("CCheckBox", x, y, w, h, title=title, control_tag=name, font="Body",
                font_color="Text", boxframe_color="Frame", boxfill_color="Field",
                checkmark_color="Accent")


def rule(x, y, w, hue=None):
    return view("CViewContainer", x, y, w, 1, background_color="Frame" if hue is None else "SecRule%d" % hue,
                transparent="false")


def section(y, title, hue):
    """A section heading across the editor: title, then a rule, in the section's hue."""
    views.append(label(MARGIN, y, 200, 18, title, font="Small", color="Sec%d" % hue))
    views.append(rule(MARGIN, y + 19, W - 2 * MARGIN, hue))


def tint(x, y, w, h, hue):
    """A section's faint tint and edge bar in its hue (TintView: ChassisView paints it)."""
    views.append(view("CView", x, y, w, h, custom_view_name="Tint%d" % hue))


class Row:
    """Places label / control pairs left to right."""

    def __init__(self, x, y, h=22, gap=12):
        self.x, self.y, self.h, self.gap = x, y, h, gap

    def text(self, s, w=None, **kw):
        w = w if w is not None else 8 * len(s) + 6
        views.append(label(self.x, self.y, w, self.h, s, **kw))
        self.x += w
        return self

    def add(self, make, w):
        views.append(make(self.x, self.y, w, self.h))
        self.x += w + self.gap
        return self


views = []

# ---- header: logo, theme, performance buttons ----------------------------------------
views.append(view("CView", 0, 0, W, 0, custom_view_name="Chassis"))  # sized at the end (H)
HY = 36  # the header's buttons, centred beside the logo
views.append(view("CView", 14, 4, 76, 84, custom_view_name="Logo"))
views.append(label(100, HY - 2, 400, 26, "one keyboard, many parts", font="Big", color="Text"))
EXPORT_X = W - MARGIN - 64 - 8 - 64 - 24 - 160
views.append(view("CView", EXPORT_X - 8 - 80 - 24 - THEME_W, HY, THEME_W, 22, custom_view_name="ThemeSwitch"))
views.append(view("CTextButton", EXPORT_X - 8 - 80, HY, 80, 22, title="Panel", custom_view_name="PanelButton",
                  font="Body", text_color="Text", text_color_highlighted="SelectText",
                  frame_color="Frame", gradient="Button", gradient_highlighted="ButtonDown",
                  round_radius="4"))  # swaps to the "panel" template (mr_vst3.cpp)
views.append(view("CTextButton", EXPORT_X, HY, 160, 22, title="Export for board...",
                  custom_view_name="ExportButton", font="Body", text_color="Text",
                  text_color_highlighted="SelectText", frame_color="Frame", gradient="Button",
                  gradient_highlighted="ButtonDown", round_radius="4"))  # writes a .syx (mr_vst3.cpp)
views.append(button(W - MARGIN - 64 - 8 - 64, HY, 64, 22, "Fill", tag("Fill", P("fill"))))
views.append(button(W - MARGIN - 64, HY, 64, 22, "Panic", tag("Panic", P("panic"))))
# ---- top-level Scenes crossfader bar + Song bar (always visible) ---------------------
views.append(view("CView", MARGIN - 10, SCENE_BAR_Y, W - 2 * (MARGIN - 10), SCENE_BAR_H, custom_view_name="Well"))
views.append(view("CView", MARGIN - 10, SCENE_BAR_Y, W - 2 * (MARGIN - 10), SCENE_BAR_H, custom_view_name="SceneBar"))
views.append(view("CView", MARGIN - 10, SONG_BAR_Y, W - 2 * (MARGIN - 10), SONG_BAR_H, custom_view_name="Well"))
views.append(view("CView", MARGIN - 10, SONG_BAR_Y, W - 2 * (MARGIN - 10), SONG_BAR_H, custom_view_name="SongBar"))
Y_OFF = HEADER_EXTRA


def well(y0, y1):
    """A recessed panel behind a section (WellView, mr_vst3.cpp): drawn before its controls."""
    views.append(view("CView", MARGIN - 10, y0, W - 2 * (MARGIN - 10), y1 - y0, custom_view_name="Well"))


well(42, 180)
tint(MARGIN - 6, 46, W - 2 * MARGIN + 12, 54, HUE["GLOBAL"])
tint(MARGIN - 6, 102, W - 2 * MARGIN + 12, 74, HUE["ENSEMBLE"])
# ---- GLOBAL -------------------------------------------------------------------------------
section(48, "GLOBAL", HUE["GLOBAL"])
r = Row(MARGIN, 74)
r.add(lambda x, y, w, h: checkbox(x, y, w, h, "Chords", tag("Chords", P("chords"))), 80)
r.text("Settle", 50)
r.add(lambda x, y, w, h: view("CSlider", x, y + 4, w, 14, control_tag=tag("Settle", P("settle")),
                              orientation="horizontal", mode="free click", draw_back="true",
                              draw_back_color="Field", draw_frame="true", draw_frame_color="Frame",
                              draw_value="true", draw_value_color="Accent"), 110)
r.x -= r.gap - 4
r.add(lambda x, y, w, h: label(x, y, w, h, "", control_tag="Settle"), 50)  # shows "15 ms"
for title, name, key, w in [("Mode", "Chord::Mode", "detect.mode", 95),
                            ("Key", "Chord::Key", "detect.key", 50), ("Scale", "Chord::Scale", "detect.scale", 125),
                            ("Reach", "Chord::Reach", "detect.reach", 95)]:
    r.text(title)
    r.add(lambda x, y, w, h, n=name, k=key: menu(x, y, w, h, tag(n, P(k))), w)
r.add(lambda x, y, w, h: checkbox(x, y, w, h, "Hold", tag("Hold", P("latch"))), 70)

# Ensemble: one pattern dealt across the outs whose Rhythm is "Ensemble"
r = Row(MARGIN, 106)
r.text("ENSEMBLE", 80, color="Sec%d" % HUE["ENSEMBLE"])
for title, name, key, w in [("Pattern", "Ens::Pattern", "ens.pattern", 95), ("Deal", "Ens::Deal", "ens.deal", 115),
                            ("Rate", "Ens::Rate", "ens.rate", 65), ("Gate", "Ens::Gate", "ens.gate", 65),
                            ("Span", "Ens::Span", "ens.span", 70), ("Density", "Ens::Density", "ens.density", 50),
                            ("Swing", "Ens::Swing", "ens.swing", 60)]:
    r.text(title)
    r.add(lambda x, y, w, h, n=name, k=key: menu(x, y, w, h, tag(n, P(k))), w)

# Step list (deal "Steps"): Length, then N x (who, which tone)
y = 138
r = Row(MARGIN, y)
r.text("STEPS", 80, color="Sec%d" % HUE["ENSEMBLE"]).text("Length", 56)
r.add(lambda x, y, w, h: menu(x, y, w, h, tag("Steps::Length", P("steps.length"))), 45)
x = r.x + 6
for k in range(NUM_STEPS):
    views.append(label(x, y, 16, 22, str(k + 1), color="Dim"))
    views.append(menu(x + 16, y, 54, 22, tag("Step%d::Part" % (k + 1), P("step.part") + k)))
    views.append(menu(x + 72, y, 42, 22, tag("Step%d::Tone" % (k + 1), P("step.tone") + k)))
    x += 114 + 8
assert x - 8 <= W - MARGIN, "steps row too wide"
views.append(label(MARGIN, y + 24, W - 2 * MARGIN, 16,
                   "Ensemble parts (Rhythm = Ensemble) share this pattern. Steps: used when Deal = Steps; "
                   "each step names the part that plays and the chord tone (↑ = an octave up). "
                   "'-' rests; a 7th on a triad rests.",
                   font="Small", color="Dim"))

# ---- PART selector (plan/04: 16 parts; where each plays is its destinations) -------------------
y = 188
well(y - 2, y + 76 + MIXER_H + 2)
tint(MARGIN - 6, y + 2, W - 2 * MARGIN + 12, 72 + MIXER_H, HUE["PART"])
section(y, "PART", HUE["PART"])
sel_w = 58 * NUM_PARTS
views.append(view("CSegmentButton", MARGIN, y + 28, sel_w, 30, control_tag=tag("Edit::Part", P("edit.part")),
                  style="horizontal", selection_mode="Single",
                  segment_names=",".join("%d" % (i + 1) for i in range(NUM_PARTS)),
                  font="Body", text_color="Text", text_color_highlighted="SelectText",
                  frame_color="Frame", frame_width="1", round_radius="4",
                  gradient="Button", gradient_highlighted="Selected"))
views.append(label(MARGIN + sel_w + 20, y + 26, W - 2 * MARGIN - sel_w - 20, 16,
                   "Below: the selected part. Rec records it.",
                   font="Small", color="Dim"))
views.append(label(MARGIN + sel_w + 20, y + 42, W - 2 * MARGIN - sel_w - 20, 16,
                   "Where it plays: its destinations.",
                   font="Small", color="Dim"))
# The part mixer (MixerView, mr_vst3.cpp): mute / solo / gain per part, under its segment.
views.append(view("CView", MARGIN, y + 62, sel_w, MIXER_H, custom_view_name="Mixer"))
# UNSOLO / UNMUTE (MixClearView): clear every solo / mute, a second click brings them back
views.append(view("CView", MARGIN + sel_w + 20, y + 62, 200, 20, custom_view_name="MixClear"))
views.append(label(MARGIN + sel_w + 20, y + 84, W - 2 * MARGIN - sel_w - 20, 16,
                   "M mute, S solo (Option: only it), gain = velocity.", font="Small", color="Dim"))

# ---- the selected output's page ------------------------------------------------------------
y0 = y + 76 + MIXER_H + 10
well(y0 - 6, y0 + len(PAGE) * ROW_PITCH - 2)
row_end = []
for row_i, groups in enumerate(PAGE):
    gy = y0 + row_i * ROW_PITCH
    x = MARGIN
    for gtitle, cells in groups:
        gw = sum(w for _, w, _ in cells) + COL_GAP * (len(cells) - 1)
        hue = HUE[gtitle.split(":")[0].split(" ")[0]]
        tint(x - 8, gy - 4, gw + 16, GROUP_H + 6, hue)
        views.append(label(x, gy, gw, 16, gtitle, font="Small", color="Sec%d" % hue))
        views.append(rule(x, gy + 18, gw, hue))
        cx = x
        for title, w, key in cells:
            assert PARAMS[key]["instances"] == NUM_PARTS, key + " isn't per-part"
            views.append(label(cx, gy + 22, w, 16, title, font="Small", color="Dim",
                               align="center"))
            # bound to Part 1; the editor re-binds it to the selected part
            views.append(menu(cx, gy + 40, w, 22, tag("Part::" + title.replace(" ", ""), P(key))))
            cx += w + COL_GAP
        x += gw + GROUP_GAP
    assert x - GROUP_GAP <= W - MARGIN, "page row %d too wide" % row_i
    row_end.append(x)

# Where the selected part plays (plan/04): DestGridView (mr_vst3.cpp), right of rows 2-3.
dest_x = max(row_end[1], row_end[2])
dest_w = W - MARGIN - dest_x
assert dest_w >= 220, "no room for the destination grid (%d px)" % dest_w
tint(dest_x - 8, y0 + ROW_PITCH - 4, dest_w + 14, 2 * ROW_PITCH - 6, HUE["DEST"])
views.append(view("CView", dest_x, y0 + ROW_PITCH, dest_w, 2 * ROW_PITCH - 12, custom_view_name="DestGrid"))

# ---- RECORD + the step grid ----------------------------------------------------------------
y = y0 + len(PAGE) * ROW_PITCH + 6
REC_Y = y
REC_WELL_AT = len(views)  # the record well goes here (under its controls), once H is known
section(y, "RECORD", HUE["RECORD"])
r = Row(MARGIN, y + 28, gap=10)
for title, key in [("Rec", "rec"), ("Undo", "rec.undo"), ("Clear", "rec.clear")]:
    r.add(lambda x, y, w, h, t=title, k=key: button(x, y, w, h, t, tag("Rec::" + t, P(k))), 70)
r.x += 10
for title, name, key, w in [("Source", "Rec::Source", "rec.source", 110), ("Split", "Rec::Split", "rec.split", 60),
                            ("Length", "Rec::Auto", "rec.auto", 70)]:
    r.text(title)
    r.add(lambda x, y, w, h, n=name, k=key: menu(x, y, w, h, tag(n, P(k))), w)
r.x += 10
r.text("All patterns restart every", 180, color="Dim")
r.add(lambda x, y, w, h: menu(x, y, w, h, tag("Pat::Reset", P("pat.reset"))), 80)
assert r.x <= W - MARGIN, "record row too wide"
views.append(label(MARGIN + 260, y + 2, W - 2 * MARGIN - 260, 16,
                   "Rec, play, Rec again: overdub. Source: Keys (the chord holds) / Above split (left hand plays "
                   "chords) / Part output (freeze what the out plays). Length Auto: Rec again ends the take.",
                   font="Small", color="Dim"))
grid_y = y + 60
views.append(view("CView", MARGIN, grid_y, W - 2 * MARGIN, GRID_HEADER + GRID_CELLS_H,
                  custom_view_name="StepGrid"))
# the selected step's fields (M13f): StepEditView, drawn and edited in mr_vst3.cpp
edit_y = grid_y + GRID_HEADER + GRID_CELLS_H + 8
views.append(view("CView", MARGIN, edit_y, W - 2 * MARGIN, 38, custom_view_name="StepEdit"))
H = edit_y + 38 + MARGIN + Y_OFF
views[0] = view("CView", 0, -Y_OFF, W, H, custom_view_name="Chassis")
rec_well = len(views)
well(REC_Y - 4, edit_y + 38 + 10)
views.insert(REC_WELL_AT, views.pop(rec_well))
tint(MARGIN - 6, REC_Y, W - 2 * MARGIN + 12, edit_y + 38 + 6 - REC_Y, HUE["RECORD"])
# In-frame modal Song Builder overlay (last child so it covers controls while open)
views.append(view("CView", 0, -Y_OFF, W, H, custom_view_name="SongOverlay", visible="false"))

# Placeholders: the editor overwrites every color and gradient from the user's theme
# (src/platform/vst3/mr_theme.cpp, applyTheme) before it builds a view.
colors = {
    "Background": "#0f0c0aff",
    "Field": "#2a231dff",
    "Frame": "#51432fff",
    "Text": "#f4e3c8ff",
    "Dim": "#a58d72ff",
    "Accent": "#f59a38ff",
    "Select": "#f59a38ff",
    "SelectText": "#1a120bff",
    "Dark": "#0b0806ff",
}
for k in range(10):  # the sections' hues (Theme::sec) and their rules
    colors["Sec%d" % k] = "#f59a38ff"
    colors["SecRule%d" % k] = "#51432fff"
FONT = "Avenir Next Condensed"  # macOS; mr_theme.cpp's font() uses the same
fonts = [("Body", 15, False), ("Small", 13, False), ("Big", 19, False)]

out = ['<?xml version="1.0" encoding="UTF-8"?>',
       '<vstgui-ui-description version="1">',
       '\t<fonts>']
out += ['\t\t<font name="%s" font-name="%s" size="%d"%s/>' % (n, FONT, sz, ' bold="true"' if b else "")
        for n, sz, b in fonts]
out += ['\t</fonts>', '\t<colors>']
out += ['\t\t<color name="%s" rgba="%s"/>' % (n, v) for n, v in colors.items()]
out += ['\t</colors>',
        '\t<gradients>']
for g in ("Button", "ButtonDown", "Selected"):
    out.append('\t\t<gradient name="%s"><color-stop rgba="#3a3129ff" start="0"/>'
               '<color-stop rgba="#2a231dff" start="1"/></gradient>' % g)
out += ['\t</gradients>',
        '\t<control-tags>']
out += ['\t\t<control-tag name="%s" tag="%d"/>' % (n, t)
        for n, t in sorted(tags.items(), key=lambda kv: kv[1])]
template = attrs(**{"class": "CViewContainer", "name": "view", "origin": "0, 0",
                    "size": "%d, %d" % (W, H), "minSize": "%d, %d" % (W, H),
                    "maxSize": "%d, %d" % (W, H), "background-color": "Background",
                    "background-color-draw-style": "filled", "transparent": "false",
                    "mouse-enabled": "true"})
out += ['\t</control-tags>', '\t<template %s>' % template]
out += ['\t\t' + v for v in views]
out += ['\t</template>']

# ---- "panel": the hardware's controls (PanelView, mr_vst3.cpp), same size ---------------
Y_OFF = 0
PANEL_SCENE_Y = 40
PANEL_TOP = PANEL_SCENE_Y + SCENE_BAR_H + 4
panel = [
    view("CView", 0, 0, W, H, custom_view_name="Chassis"),
    view("CView", MARGIN - 10, PANEL_SCENE_Y, W - 2 * (MARGIN - 10), SCENE_BAR_H, custom_view_name="Well"),
    view("CView", MARGIN - 10, PANEL_SCENE_Y, W - 2 * (MARGIN - 10), SCENE_BAR_H, custom_view_name="SceneBar"),
    # the logo, screen, encoders and page tabs: all drawn by PanelView
    view("CView", 0, PANEL_TOP, W, H - PANEL_TOP, custom_view_name="Panel"),
    view("CView", W - MARGIN - 80 - 16 - THEME_W, 12, THEME_W, 22, custom_view_name="ThemeSwitch"),
    view("CTextButton", W - MARGIN - 80, 12, 80, 22, title="Editor", custom_view_name="EditorButton",
         font="Body", text_color="Text", text_color_highlighted="SelectText", frame_color="Frame",
         gradient="Button", gradient_highlighted="ButtonDown", round_radius="4"),
    view("CView", 0, 0, W, H, custom_view_name="SongOverlay", visible="false"),
]
out += ['\t<template %s>' % template.replace('name="view"', 'name="panel"')]
out += ['\t\t' + v for v in panel]
out += ['\t</template>', '</vstgui-ui-description>', '']

with open(args.out, "w") as f:
    f.write("\n".join(out))
print("wrote %s (%d control tags, %dx%d)" % (args.out, len(tags), W, H))
