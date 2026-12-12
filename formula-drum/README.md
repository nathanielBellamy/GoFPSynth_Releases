# Formula Drum

A 32-track **synthesized drum machine (zero samples)** and 64-step **Elektron-style parameter-lock sequencer** built on the shared GoFPSynth C11 core—covering boomy 808 kicks, physically modeled wood/metal/skin percussion, 2-op FM zaps, industrial grit, punch-in performance FX, external MIDI sequencing, and Octatrack-style continuous Scene morphing.

- **Download VST3 (`v1.0.1`, macOS Universal `arm64` + `x86_64`):** [`formula-drum-v1.0.1-macos-universal-vst3.zip`](https://github.com/nathanielBellamy/GoFPSynth_Releases/releases/download/v1.0.1/formula-drum-v1.0.1-macos-universal-vst3.zip)
- **MIDI, Drum Map, Mixer, Scenes & SysEx Reference:** [../docs/midi.md](../docs/midi.md)
- **License:** [GNU GPL v3 or later](../LICENSE)

![Formula Drum Editor](../screenshots/formula-drum-editor.jpg)

---

## Features

### 32 Tracks & 9 Synthesized Drum Engines (No Samples)
- **16 internal drum tracks (`Tracks 1–16`):** Each track layers up to **4 independent synth voices** with click-free retrigger crossfading, choke groups, per-voice timing **Nudge** (including early micro-offsets when sequenced), and velocity/step accent scaling.
- **9 selectable drum models (`fd_voice`):**
  1. **BOOM** — 808-style kick/tom: exponentially swept sine, click transient, resonant tail shaping, and tanh saturation.
  2. **SNAP** — Analog snare: dual tuned body modes + band-passed noise.
  3. **CLAP** — Multi-burst band-passed noise clap with controllable spread and tail.
  4. **METAL** — Classic 6-oscillator detuned square metallic network into BP/HP filters for hats and cymbals.
  5. **MODAL** — 6-resonator physical modeling engine morphing continuously across wood, skin, metal, and glass.
  6. **TUBE** — Karplus-Strong waveguide synthesis for plucks, rims, cowbells, and pitch-bent congas.
  7. **FM** — 2-operator FM percussion with dedicated modulator decay and feedback for bells, toms, and zaps.
  8. **GRIT** — Industrial digital engine with ring modulation, decimation, bitcrush, wavefolding, and grain glitching.
  9. **SUB** — Tuned sine/triangle sub-bass voice with harmonic shaping for 808 basslines.
- **16 external MIDI tracks (`Tracks 17–32`):** Sequence external hardware or DAW synths across **8 MIDI outputs (`MIDI Out 1–8`)** with per-step notes, gate lengths, and parameter-locked MIDI CCs.

### Per-Voice, Per-Track, Master & Performance FX
- **Per-voice (`×64`) & per-track (`×16`) processing:** 3-band EQ, SVF filter (LP/BP/HP), pan, vintage per-hit drift & saturation, and delay + reverb drawn dynamically from an allocation-free **FX slot pool** (`FD_FX_SLOTS`). Tracks add a glue compressor and transient punch.
- **Master Bus:** 4-band EQ, glue compressor, drive, and peak limiter.
- **Live Performance FX (`PERFORM` mode):** Punch-in / latchable performance effects—stutter / beat repeat, tape stop, filter sweeps, bitcrush, reverse grain, echo throw, reverb freeze, and gate.

### 64-Step Elektron-Style + Generative Sequencer (`gf_seq`)
- **64 steps per track** (4 pages of 16) with independent per-track length & time-scale divisions, **parameter locks** (hold any step and turn knobs—or record live automation), trig conditions (*Always, %, A:B, Fill / Not Fill, Pre / Not Pre, Nei / Not Nei, First / Last*), ratchets/retrigs, micro-timing nudge, slide, and lock trigs.
- **Generative tools:** Per-track Euclidean pulses & rotation, density thinning/ghost fills, seeded/locked variation, generated fills, and live pattern chaining.
- **Live & Step Recording:** Play pads or external MIDI in **Drum Map** (General MIDI layout) or **Chromatic** mode, quantize 0–100%, overdub, and undo.
- **32 factory sounds & 8 complete kits with patterns:** `SUZUKA_90`, `MONZA_GP`, `SPA_RAIN`, `IMOLA_DUSK`, `NURBURG_IND`, `MONACO_GLAM`, `SILVER_808`, `INTERLAGOS`.

### Octatrack-Style Scene Morphing & Audio-Reactive Modulation
- **16 Global Scene Slots + Crossfader (`MORPH` mode):** Load **Scene A** and **Scene B** and sweep the **Scene Crossfader** (or MIDI CC 48) for continuous smooth morphing across all float parameters, while discrete switches and sequencer patterns snap cleanly at the 50% midpoint.
- **Audio-Reactive Mod Matrix (`MOD` page) & Copy Out:** 4 modulation slots per track + 4 master slots, triggered by **Sidechain 1–4**, any track pre-fader, or dedicated **Hit 1–16** impulse triggers. Route pre-fader track copies to **Out 2–8** (e.g., send Track 1 Kick on `Out 2` directly into Fuzz Buck's or Gnomerheim's `Sidechain 1`!).

---

## Source Layout

```text
formula-drum/
├── core/       # Portable C11 engine (fd_engine, fd_voice, fd_fx, fd_params, fd_kits)
├── vst3/       # VST3 instrument factory, custom Motorsport-inspired editor UI, logo & speed stripes
├── test/       # Frozen parameter ID tests and engine/sequencer/host tests
└── tools/      # Logo and stripe generator script
```

---

## Build & Offline Rendering

From the repository root:

```sh
# Build & run unit tests (no external SDK required)
cmake --preset host && cmake --build --preset host && ctest --preset host

# Render a factory kit offline to WAV
./build/host/fb_render --synth formula-drum monza.wav --kit MONZA_GP --bars 4
```

See [**../BUILDING.md**](../BUILDING.md) for VST3 build instructions.
