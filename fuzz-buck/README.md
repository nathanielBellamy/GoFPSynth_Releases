# Fuzz Buck

A 16-part **multitimbral binaural supersaw synthesizer** built for dense detuned walls of sawtooths, fuzz, bitcrush, glitch, and animated stereo width—with [**Midi Ranger**](../midi-ranger/README.md) built right in as its arpeggiator and chord conductor.

Runs on a portable, allocation-free **C11** core (`fb_core`) shared between the desktop **VST3 plug-in** (up to **256 chains / 128 binaural voices**) and bare-metal **STM32H753 (`NUCLEO-H753ZI`)** hardware (16 chains / 2 parts × 4 binaural voices with an automatic CPU governor).

- **Download VST3 (`v1.0.1`, macOS Universal `arm64` + `x86_64`):** [`fuzz-buck-v1.0.1-macos-universal-vst3.zip`](https://github.com/nathanielBellamy/GoFPSynth_Releases/releases/download/v1.0.1/fuzz-buck-v1.0.1-macos-universal-vst3.zip)
- **MIDI, Mixer, Scenes & SysEx Reference:** [../docs/midi.md](../docs/midi.md)
- **License:** [GNU GPL v3 or later](../LICENSE)

![Fuzz Buck Editor](../screenshots/fuzz-buck-editor.jpg)

---

## Features

### Supersaw Voice & Binaural Stereo Engine
- **7 band-limited PolyBLEP saws** on the classic JP-8000 detune curve, plus center/side mix, sub oscillator, noise, selectable start phase (*Random*, *Free*, *Reset*), drive, and wavefolder.
- **Binaural ("stereo") voices:** Switch any part to Stereo and every voice becomes two complete supersaw chains (left and right) that drift independently in pitch, filter cutoff, pan, drive, detune, saw phase, and envelope timing (`Width`, `Motion`, `MRate`). Mix mono and binaural parts freely inside one dynamic voice pool (up to 256 chains on desktop) with click-free fade voice stealing.
- **Filter & Modulation:** Switchable **LP24** resonant ladder or **12 dB SVF** (*LP12 / BP12 / HP12*) filter, dedicated Amp & Filter ADSR envelopes, per-part LFO (Free, Key, or Beat-synced with 15 divisions and fade-in), glide, Mono/Legato/Poly modes, pitch bend, mod wheel, aftertouch, and CC 74 brightness.

### Buzz, Fuzz, Glitch & Master FX
- **Per-part Dirt & Buzz:** Two-stage asymmetric clip **Fuzz**, sample/bit **Crush**, **Tone**, **Wet** mix, and a per-voice **Glitch** processor, plus **Drift** and **Vintage** aging.
- **Master bus:** Stereo chorus and FDN reverb on per-part sends, followed by a master limiter.

### 16-Part Multitimbral Mixer, Key Locks & Embedded Midi Ranger
- **16 independent parts** in 4 banks (`1–4`, `5–8`, `9–12`, `13–16`), playable layered across all enabled parts (`KEYS: LAYER`) or per MIDI channel (`KEYS: CH`), with per-part **Nudge** (0–50 ms), **Mute**, **Solo**, **Solo Safe**, and **UNSOLO / UNMUTE** recall.
- **25 factory patches:** `INIT_SAW`, `CYBER_FUZZ_01`, `HOOVER_DREAM`, `BUZZ_BUCK`, `SUPERSAW_LEAD`, `BINAURAL_PAD`, `WALL_OF_FUZZ`, `SUB_GROWL`, `ACID_SAW`, `GLITCH_STAB`, `CRUSHED_CHOIR`, `FOLD_BRASS`, `DRIFT_STRINGS`, `MONO_SCREAMER`, `PORTA_BASS`, `WARM_ANALOG`, `DARK_DRONE`, `SHIMMER_SWELL`, `8BIT_STAB`, `HYPER_PLUCK`, `MOTION_WALL`, `ANTLER_LEAD`, `VELVET_HAZE`, `RAVE_STACK`, `BIT_RAIN`.
- **Key Locks (`KEYS` page):** Lock factory patches to individual keys or below/above a split, or arm **LEARN**, hit a key, and twist any voice knob to give that key its own overrides (with velocity layers and round-robin support in `fb_keymap`).
- **Embedded Midi Ranger (`ARP`, `CHORDS`, `RANGER` pages):** Toggle **ARP** and route any mixer strip's **ARP** button to Midi Ranger's chord engine, arpeggiator, Harmony/Leapfrog voicings, and rhythms—plus 8 live MIDI outputs (`MIDI Out 1–8`).

### 16-Slot Dual-Engine Scenes & Audio-Reactive Modulation
- **Scenes & Crossfader:** Hold **16 global Scene slots** and run **Scene A** and **Scene B** simultaneously (including parallel embedded Midi Ranger engines). Moving the **Scene Crossfader** (or MIDI CC 48) splits new notes proportionally and actively migrates currently-held voices across A ↔ B.
- **Audio-Reactive Mod Matrix (`MOD` page) & Copy Out:** 4 modulation slots per part (25 destinations) + 4 master slots (7 destinations), driven by external **Sidechain 1–4** inputs or any internal part (pre-fader, so muted ghost parts still duck). Copy any part pre-fader to **Out 2–8** to sidechain other instruments.
- **Portable SysEx Presets:** `SAVE` / `LOAD` write and read complete `.syx` files (synth settings, key maps, and embedded Midi Ranger patterns) compatible with the STM32 hardware build.

---

## Source Layout

```text
fuzz-buck/
├── core/       # Portable C11 DSP engine (fb_engine, fb_params, fb_patches, fb_keymap)
├── vst3/       # VST3 instrument factory, custom editor UI, and logo asset
├── stm32/      # NUCLEO-H753ZI bare-metal firmware (SAI1 I2S PCM5102 audio, CPU governor, Scenes)
├── test/       # Unit, voice-stealing, keymap, sound, host, and STM32 board tests
└── tools/      # Offline WAV renderer (fb_render), CPU benchmark (fb_bench), JSON param exporter
```

---

## Build & Offline Rendering

From the repository root:

```sh
# Build & run tests + offline tools (no external SDK required)
cmake --preset host && cmake --build --preset host && ctest --preset host

# Render audio offline to WAV
./build/host/fb_render demo.wav
./build/host/fb_render hoover.wav --patch HOOVER_DREAM --notes 48,55,63 --hold 2
./build/host/fb_render arp.wav --ranger --notes 60
```

See [**../BUILDING.md**](../BUILDING.md) for VST3 and STM32H753 build instructions.
