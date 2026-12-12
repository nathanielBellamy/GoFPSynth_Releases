# Gnomerheim

A 16-part **Oberheim SEM-style binaural polysynth** built on the shared GoFPSynth C11 core—combining dual band-limited VCOs, hard sync, cross-modulation, a continuously morphing SEM state-variable filter, per-voice analog slop, per-part Juno-style BBD chorus, binaural stereo voices, and an embedded [**Midi Ranger**](../midi-ranger/README.md) chord conductor.

- **Download VST3 (`v1.0.1`, macOS Universal `arm64` + `x86_64`):** [`gnomerheim-v1.0.1-macos-universal-vst3.zip`](https://github.com/nathanielBellamy/GoFPSynth_Releases/releases/download/v1.0.1/gnomerheim-v1.0.1-macos-universal-vst3.zip)
- **MIDI, Mixer, Scenes & SysEx Reference:** [../docs/midi.md](../docs/midi.md)
- **License:** [GNU GPL v3 or later](../LICENSE)

![Gnomerheim Editor](../screenshots/gnomerheim-editor.jpg)

---

## Features

### Dual VCOs, SEM Filter & Analog Character
- **Two band-limited VCOs per chain:** Saw, Pulse (with independent pulse-width modulation), and Triangle waveforms; VCO 2 transpose & detune, **band-limited hard sync**, **VCO 2 → VCO 1 cross-modulation (`X-MOD`)**, oscillator mix, and noise.
- **SEM-style 12 dB State-Variable Filter:** Continuously morphs **Low-Pass → Notch → High-Pass**, or switches directly to **Band-Pass**, with resonance, envelope amount, keyboard tracking, and velocity sensitivity.
- **Slop, Spread & Vintage:** Every voice carries independent fixed tuning, cutoff, and stereo pan offsets (*Slop* and *Spread*, evoking a rack of discrete SEM cards), while *Vintage* adds analog drift, wow/flutter, gentle noise floor, and high-frequency softening.
- **Poly / Unison & Binaural Stereo:** Play in Poly or 4-voice Unison (with detune spread). In **Stereo (binaural)** mode, every note allocates two full SEM voice chains (left and right) that drift apart independently in pitch, VCO 2 detune, pulse width, cutoff, pan, and envelope times—up to **256 chains (128 binaural voices)** on desktop.

### LFO, Per-Part Chorus & 24 Factory Patches
- **Beat-Synced LFO:** Six shapes (*Triangle, Square, S&H, Sine, Saw, Drift*), Free / Key / Beat sync (15 rhythmic divisions), fade-in delay, and switchable routing to pitch, cutoff, and PWM.
- **Per-Part BBD Chorus:** Classic Juno-style stereo chorus modes (`Off`, `I`, `II`, `I+II`) per part, followed by a master limiter.
- **24 factory patches:** `INIT_POLY`, `BIG_BRASS`, `SEM_STRINGS`, `SYNC_LEAD`, `PULSE_BASS`, `NOTCH_SWEEP`, `HOLLOW_KEYS`, `UNISON_BASS`, `SEM_PLUCK`, `WARM_PAD`, `NIGHT_GLOW_01`, `GNOME_CHOIR`, `TOADSTOOL_BASS`, `LANTERN_KEYS`, `FROST_BELLS`, `MOSS_PAD`, `CHIMNEY_BRASS`, `XMOD_GROWL`, `SNOWFALL_ARP`, `WOOLLY_LEAD`, `TWINKLE_PLUCK`, `HEARTH_STRINGS`, `MIDNIGHT_SYNC`, `ELF_CLAV`.

### 16-Part Multitimbral Workflow, Scenes & Audio Modulation
- **16 parts** with glass-ball mixer faders, real-time CRT oscilloscope, amber LCD & VU meter, per-part **Nudge** (0–50 ms), `KEYS: LAYER` / `KEYS: CH`, **Mute**, **Solo**, **Solo Safe**, and **UNSOLO / UNMUTE** recall.
- **Embedded Midi Ranger (`ARP`, `CHORDS`, `RANGER` drawer pages):** Conduct chords, arpeggios, Harmony/Leapfrog voicings, and patterns across any subset of parts, plus 8 MIDI outputs (`MIDI Out 1–8`).
- **16-Slot Dual-Engine Scenes:** Run **Scene A** and **Scene B** simultaneously and sweep the **Scene Crossfader** (or MIDI CC 48) to split new notes and live-migrate held voices between two complete multitimbral setups.
- **Audio-Reactive Mod Matrix (`MOD` page) & Copy Out:** 4 modulation slots per part (22 destinations) + 4 master slots (*Volume*, *All Cutoff*), driven by **Sidechain 1–4** or any internal part pre-fader, plus pre-fader **Copy Out** to **Out 2–8**.
- **SysEx Presets:** Save and recall complete multitimbral patches, mixer settings, and embedded Midi Ranger patterns via `.syx` files.

---

## Source Layout

```text
gnomerheim/
├── core/       # Portable C11 DSP engine (gn_engine, gn_params + 24 factory patches)
├── vst3/       # VST3 instrument factory, custom retro-hardware editor UI, and logo asset
├── test/       # Frozen parameter ID tests and engine/DSP tests
└── tools/      # Logo artwork script
```

---

## Build & Offline Rendering

From the repository root:

```sh
# Build & run unit tests (no external SDK required)
cmake --preset host && cmake --build --preset host && ctest --preset host

# Render Gnomerheim offline to WAV
./build/host/fb_render --synth gnomerheim gnome.wav --patch NIGHT_GLOW_01 --notes 48,55,60 --hold 3
```

See [**../BUILDING.md**](../BUILDING.md) for VST3 build instructions.
