# Midi Ranger

*One keyboard, many parts.*

A 16-part **MIDI conductor**: play one keyboard, and Midi Ranger decides which instrument plays which part of the harmony, in which voicing, and when—bass on one synth, a leapfrog-harmonized arpeggio on another, a strummed chord on a third, all locked to one sample-accurate clock.

The same portable, allocation-free **C11** core runs as a **VST3 plug-in** (standalone, and embedded inside Fuzz Buck & Gnomerheim), bare-metal firmware for the **STM32H753 (`NUCLEO-H753ZI`)**, and unofficial open firmware for the **M-VAVE FM-1** pocket synthesizer.

- **Download VST3 (`v1.0.1`, macOS Universal `arm64` + `x86_64`):** [`midi-ranger-v1.0.1-macos-universal-vst3.zip`](https://github.com/nathanielBellamy/GoFPSynth_Releases/releases/download/v1.0.1/midi-ranger-v1.0.1-macos-universal-vst3.zip)
- **Download M-VAVE FM-1 Firmware (`v1.0.1`):** [Browser Workbench (`.html`)](https://github.com/nathanielBellamy/GoFPSynth_Releases/releases/download/v1.0.1/midi-ranger-fm1-v1.0.1-workbench.html) · [Firmware (`.fwsc`)](https://github.com/nathanielBellamy/GoFPSynth_Releases/releases/download/v1.0.1/midi-ranger-fm1-v1.0.1.fwsc) · [FM-1 Install & Play Guide](docs/fm1-install.md)
- **License:** [GNU GPL v3 or later](LICENSE) — free to use, study, modify, and share, **with no warranty**.

![Midi Ranger Editor — Vintage Amber](../screenshots/midi-ranger-editor.jpg)

---

## Features

### Chord Detection & Hold
- **Casio mode:** The number of keys held picks the chord quality and the lowest key is the root: 1 key = major, 2 = minor, 3 = dominant 7th, 4+ = minor 7th. A 15 ms settle window lets a multi-key chord land cleanly as one chord.
- **Fingered mode:** Recognizes the chord you actually play in any inversion (maj, min, dim, aug, sus, 6ths, 7ths…).
- **Diatonic mode + Reach:** Pick a Key and Scale; 1 key plays its diatonic triad, 2+ keys its 7th chord. With **Reach = Inversion**, the first key pressed sets the root and a second key above or below walks every part's inversion smoothly (shared tones keep sounding); each part chooses how to follow (*Shift*, *Off*, or *Bass* slash-chord note).
- **Memory mode:** Capture any chord shape (2+ keys) and replay it transposed from any single key.
- **Hold:** Latches detected chords hands-free (and automatically releases when transport stops while keeping Hold armed).

### 16 Parts, Voicing, Colors & Multi-Note Harmony
Every one of the **16 parts** voices the detected harmony independently:
- **Plays & Chord Colors:** Full chord, Bass (root), Upper (no root), Shell (R 3 7), Guide tones (3 7), Power (R 5), plus harmonic color rebuilds (6th, Sus2, Sus4, 7sus4, Add9, 6/9, 7th, rootless 9th, 11th, 13th, Maj7#11, Altered, Quartal, Dim7, Aug).
- **Voicing controls:** Inversion, Octave, Voices (1–4), and Note Range folding.
- **Harmony & Leapfrog (VST3 / STM32):** Play 1–4 concurrent voices per arpeggio step in either *Retrigger* mode or *Leapfrog* legato mode (common tones stay smoothly tied across moving harmonic steps).

### Rhythms, Ensemble, Echo & Pattern Recorder
- **Per-part rhythms:** *Hold*, *Arp Up / Down / Up-Down / As-Played / Random*, *Chord* (with *Strum* & direction), *Ensemble* (shared multi-part step distribution across parts), *Echo* (follows another part with tempo-synced delay, pitch shift, and level), and *Sequence*.
- **Rate, Gate, Span, Swing & Nudge:** Rates from 16 bars down to 1/32T, step gate 5–100%, octave span, swing, and per-part **Nudge** (0–50 ms delay for flams across synths).
- **Step Sequencer & Live Recorder:** Record live keys, split-keyboard lines, or freeze a part's generated output into per-part patterns with per-step trig, accent, length, micro-timing, conditions, tie, and up to 4 notes.

### Song editor
Record a chord progression, chain patterns into a song and capture knob movements as parameter locks. The plug-in stores up to 16 patterns. The FM-1 has its own bank of eight patterns.

### Elektron-Style Chance, Variation & Vintage Drift
- **Chance & Trig Conditions:** Per-part probability % plus *Always*, *1st / Not 1st*, *Fill / Not Fill*, *Pre / Not Pre*, *Nei / Not Nei* (answer another part's roll), and *A:B* bar ratios (1:2 … 8:8).
- **Random variation:** Per-part *Rnd octave*, *Rnd note*, and *Ratchet* (2–4×), each backed by its own isolated RNG with deterministic *Seed* and 1/2/4/8-bar *Lock*.
- **Vintage pitch drift:** Per-output pitch drift that freezes during silence and blends cleanly with player pitch bend.

### 16-Slot Global Scenes & Crossfader (VST3 & STM32H753)
- Store up to **16 complete Scene snapshots** (all 16 parts, destinations, chord memory, and patterns).
- Load **Scene A** and **Scene B** simultaneously locked to one clock and sweep the **Scene Crossfader** (UI or MIDI CC 48) for real-time dual-engine voice/probability blending with ref-counted note-off tracking—shared pitches never double-trigger or stick. See [../docs/midi.md](../docs/midi.md) for Scene CCs and SysEx slot targeting.

### 8 MIDI Outputs, Panel View & Dual Themes
- Route any of the 16 parts to any combination of **8 MIDI output buses × 16 channels** with per-destination octave offsets (`WHERE PART PLAYS` matrix), plus **Solo / Mute / UNSOLO / UNMUTE** with recall.
- Switch between the full **Editor** view and the hardware-matched **Panel** view, toggle **Vintage Amber** and **Ice Blue** themes, or click **Export for board…** to send a `.syx` setup to STM32 or M-VAVE FM-1 hardware.

![Midi Ranger Panel View](../screenshots/midi-ranger-panel.jpg)

![Midi Ranger Editor — Ice Blue](../screenshots/midi-ranger-editor-ice.jpg)

---

## M-VAVE FM-1 Firmware

The unofficial FM1 Open V14 firmware adds a SONG menu alongside MIDI-RANGER, VOICE, DRUM and MIX. Record and chain chord patterns, play Voice 7 over six conducted voices and run the 808 sequencer independently on Track 8. The FM-1 automatically saves your live setup and has 16 project slots. A plug-in settings import leaves the FM-1 song intact.

Read the complete backup, flashing, controls, and recovery guide in [**docs/fm1-install.md**](docs/fm1-install.md).

---

## Source Layout

```text
midi-ranger/
├── CMakeLists.txt           # Standalone build: core tests, FM-1 UI tests, VST3, STM32H753
├── CMakePresets.json        # Presets: host, vst3-debug, vst3-release, stm32-*
├── LICENSE                  # GNU GPL v3
├── cmake/                   # ARM Cortex-M7 toolchain file
├── docs/
│   └── fm1-install.md       # M-VAVE FM-1 install, controls, and recovery guide
├── src/
│   ├── core/                # Portable C11 core (no malloc, no hardware):
│   │                          midi*, chord, transport, settings, params, app, mr_scenes
│   ├── ui/                  # Shared hardware/VST3 Panel view model (panel.[ch])
│   └── platform/
│       ├── plugin/          # Sample-accurate host-block C adapter + scene plugin
│       ├── vst3/            # VST3 shell, themed VSTGUI editor, smoke & snapshot hosts
│       ├── stm32h7/         # NUCLEO-H753ZI clocks, UARTs, linker script, main superloop
│       └── fm1/             # M-VAVE FM-1 adapter, FM1 Open patch, five-menu UI, stage.sh, e2e
├── test/                    # Host unit test suite (ASan/UBSan)
└── tools/                   # midi_term.py, params_json.c, OpenOCD config, FM-1 helpers
```

---

## Build & Test

```sh
# Core unit tests (ASan/UBSan — works out of the box, no external SDKs needed)
cmake --preset host && cmake --build --preset host && ctest --preset host
```

For VST3, STM32H753, and M-VAVE FM-1 build instructions (including upstream SDK commits), see [**../BUILDING.md**](../BUILDING.md).

*Note naming convention: C4 = MIDI note 60 (C3 = 48).*
