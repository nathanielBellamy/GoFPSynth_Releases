# Changelog

All notable public releases of **GoFPSynth** (Fuzz Buck, Gnomerheim, Formula Drum) and **Midi Ranger** are documented here.

## [v1.0.0] — 2026-12-06

First public release of the complete **GoFPSynth** and **Midi Ranger** instrument suite, including prebuilt macOS Universal VST3 plug-ins, M-VAVE FM-1 firmware, and clean standalone source code under GPLv3+.

### Highlights

- **Midi Ranger (`midi-ranger.vst3` + M-VAVE FM-1 firmware)**
  - 16-part MIDI conductor with Casio, Fingered, Diatonic (with Reach inversion/slash-bass), and Memory chord detection modes, plus **Hold** mode.
  - Per-part chord voicing (Plays, Chord Colors, Inversion, Octave, Voices, **Multi-note Harmony & Leapfrog** legato arps), rhythms (Hold, Arp Up/Down/Up-Down/As-Played/Random, Chord+Strum, Ensemble, Echo, Pattern/Sequence), Feel/Humanize, Elektron-style Chance & trig conditions, Vintage pitch drift, Per-part Nudge, and 16-part × 8-port destination routing.
  - **16 global Scene slots** with dual-engine A/B voice/probability crossfading and ref-counted note-off tracking (VST3 & STM32H753).
  - Dual VST3 views (**Editor** + hardware-matched **Panel** view), Vintage Amber and Ice Blue themes, and SysEx export for hardware boards.
  - **M-VAVE FM-1 firmware** (`midi-ranger-fm1-v1.0.0-workbench.html` + `.fwsc` + GPLv3 source tarball): 7-voice conducted multitimbral synth ensemble (`DX7`, `303`, `PSG`, `Pluck`) + dedicated Track 8 11-voice `808` drum machine and 64-step sequencer, with a 4-menu hardware UI (`MIDI-RANGER → VOICE → DRUM → MIX`) and full LED feedback.

- **Fuzz Buck (`fuzz-buck.vst3`)**
  - 16-part multitimbral supersaw synthesizer (up to 256 chains / 128 binaural voices on desktop): 7 PolyBLEP saws on a JP-8000 detune curve, sub, noise, drive, wavefolder, LP24 ladder + 12 dB SVF filters, per-part fuzz/crush/glitch, stereo chorus, FDN reverb, limiter, 25 factory patches, and per-key locks/splits.
  - Embedded **Midi Ranger** arpeggiator/conductor with 8 MIDI outputs, 16-slot dual-engine **Scenes** with active held-note crossfade migration, 4-slot per-part + master **audio-reactive modulation (MOD)**, pre-fader **Copy Out (Out 2–8)**, per-part **Nudge**, and **UNSOLO / UNMUTE** recall.

- **Gnomerheim (`gnomerheim.vst3`)**
  - 16-part Oberheim SEM-style binaural polysynth (up to 256 chains / 128 binaural voices): dual band-limited VCOs with PWM, hard sync, and X-MOD, continuously morphing LP → Notch → HP (or BP) SEM filter, per-voice slop & Vintage aging, per-part BBD chorus (`Off / I / II / I+II`), Poly/Unison modes, and 24 factory patches.
  - Embedded **Midi Ranger**, 16-slot dual-engine **Scenes** with active held-note crossfade migration, audio-reactive **MOD** matrix, pre-fader **Copy Out (Out 2–8)**, per-part **Nudge**, and **UNSOLO / UNMUTE** recall.

- **Formula Drum (`formula-drum.vst3`)**
  - 32-track synthesized drum machine (zero samples): 16 internal tracks (each layering up to 4 voices across 9 models: `BOOM`, `SNAP`, `CLAP`, `METAL`, `MODAL`, `TUBE`, `FM`, `GRIT`, `SUB`) + 16 external MIDI sequencer tracks across 8 MIDI outputs.
  - Per-voice & per-track EQ, filter, pan, vintage, pooled delay/reverb FX slots, per-track compressor & punch, 4-band master bus + live performance FX (stutter, tape stop, sweeps, crush, reverse, echo throw).
  - 64-step Elektron-style sequencer (`gf_seq`) with parameter locks, trig conditions, chance, ratchets, micro-timing/voice nudge, live recording, Euclidean/density/variation generators, fills, live pattern chaining, 32 sounds, and 8 factory kits.
  - **16 global Scene slots** with Octatrack-style continuous float parameter morphing across A ↔ B, audio-reactive **MOD** matrix (with Hit 1–16 trigger sources), and pre-fader **Copy Out (Out 2–8)**.

### Verification
- All four Universal macOS (`arm64` + `x86_64`, macOS 11.0+) Release VST3 bundles passed **47/47 Steinberg VST3 Validator** checks.
- All **35/35 GoFPSynth** and **9/9 Midi Ranger** automated unit, conformance, smoke-host, and editor-render tests passed.
- `SHA256SUMS.txt` published for all release artifacts.
