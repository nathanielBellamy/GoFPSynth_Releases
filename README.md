# GoFPSynth & Midi Ranger — Public Releases

**Garden of Forking Paths Synths (`GoFPSynth`)** and **Midi Ranger**: a family of four open-source musical instruments sharing one portable, allocation-free **C11** core—built for desktop **VST3** (macOS Universal, plus buildable on Windows/Linux), **STM32H753** bare-metal hardware, and the **M-VAVE FM-1** pocket synthesizer.

Every file in this repository is published as clean, readable source code alongside prebuilt **v1.0.1** release binaries so anyone can download, play, inspect, modify, and learn from the entire stack.

> **Latest Release: [`v1.0.1`](https://github.com/nathanielBellamy/GoFPSynth_Releases/releases/tag/v1.0.1)** — Universal macOS VST3 plug-ins (`arm64` + `x86_64`, macOS 11+) plus NUCLEO-H753ZI and M-VAVE FM-1 firmware.

---

## The Instruments

| Project | What it is | Docs | Direct Download (`v1.0.1`) |
|---|---|---|---|
| **Midi Ranger** | 16-part MIDI conductor, chord engine, polyphonic arpeggiator, song arranger, pattern recorder & dual-scene crossfader | [midi-ranger/README.md](midi-ranger/README.md) | [macOS VST3 (Universal)](https://github.com/nathanielBellamy/GoFPSynth_Releases/releases/download/v1.0.1/midi-ranger-v1.0.1-macos-universal-vst3.zip) |
| **Midi Ranger (M-VAVE FM-1)** | Unofficial open firmware turning the M-VAVE FM-1 into a song arranger with six conducted voices, a live solo voice and an 808 drum machine | [FM-1 Install & Play Guide](midi-ranger/docs/fm1-install.md) | [Browser Workbench (.html)](https://github.com/nathanielBellamy/GoFPSynth_Releases/releases/download/v1.0.1/midi-ranger-fm1-v1.0.1-workbench.html) · [Firmware (.fwsc)](https://github.com/nathanielBellamy/GoFPSynth_Releases/releases/download/v1.0.1/midi-ranger-fm1-v1.0.1.fwsc) |
| **Fuzz Buck** | 16-part multitimbral binaural supersaw synth with fuzz, bitcrush, glitch, key-locks & built-in Midi Ranger | [fuzz-buck/README.md](fuzz-buck/README.md) | [macOS VST3 (Universal)](https://github.com/nathanielBellamy/GoFPSynth_Releases/releases/download/v1.0.1/fuzz-buck-v1.0.1-macos-universal-vst3.zip) |
| **Gnomerheim** | 16-part Oberheim SEM-style binaural polysynth with morphing filter, hard sync, X-MOD, chorus & built-in Midi Ranger | [gnomerheim/README.md](gnomerheim/README.md) | [macOS VST3 (Universal)](https://github.com/nathanielBellamy/GoFPSynth_Releases/releases/download/v1.0.1/gnomerheim-v1.0.1-macos-universal-vst3.zip) |
| **Formula Drum** | 32-track synthesized drum machine (9 drum engines, zero samples), 64-step p-lock sequencer & Octatrack-style scene morphing | [formula-drum/README.md](formula-drum/README.md) | [macOS VST3 (Universal)](https://github.com/nathanielBellamy/GoFPSynth_Releases/releases/download/v1.0.1/formula-drum-v1.0.1-macos-universal-vst3.zip) |

The [release assets](https://github.com/nathanielBellamy/GoFPSynth_Releases/releases/tag/v1.0.1) also include NUCLEO-H753ZI binaries for Midi Ranger and Fuzz Buck. Hardware builds have not been tested on devices for this release. See [BUILDING.md](BUILDING.md) for board details.

Want all four desktop plug-ins in a single download? Grab the [**All-in-One macOS VST3 Suite (`gofpsynth-suite-v1.0.1-macos-universal-vst3.zip`)**](https://github.com/nathanielBellamy/GoFPSynth_Releases/releases/download/v1.0.1/gofpsynth-suite-v1.0.1-macos-universal-vst3.zip) and verify downloads against [`SHA256SUMS.txt`](https://github.com/nathanielBellamy/GoFPSynth_Releases/releases/download/v1.0.1/SHA256SUMS.txt).

---

## Gallery

### Midi Ranger
*One keyboard, many parts — 16-part MIDI conductor with Vintage Amber & Ice Blue themes plus a hardware-matched Panel view.*

![Midi Ranger Editor](screenshots/midi-ranger-editor.jpg)

### Fuzz Buck
*16-part multitimbral binaural supersaw synthesizer with fuzz, crush, glitch, per-key locks, and 16-slot dual-engine Scenes.*

![Fuzz Buck Editor](screenshots/fuzz-buck-editor.jpg)

### Gnomerheim
*16-part Oberheim SEM-style binaural polysynth with morphing LP/Notch/HP/BP filter, band-limited hard sync, X-MOD, and per-part BBD chorus.*

![Gnomerheim Editor](screenshots/gnomerheim-editor.jpg)

### Formula Drum
*16 internal synthesized drum tracks (4 layered voices × 9 engines, no samples) + 16 external MIDI tracks, 64-step Elektron-style p-lock sequencer, performance FX, and continuous Scene morphing.*

![Formula Drum Editor](screenshots/formula-drum-editor.jpg)

---

## Installing the macOS VST3 Plug-Ins

All four VST3 bundles are compiled as **Universal macOS binaries (`arm64` Apple Silicon + `x86_64` Intel, macOS 11.0+)**, statically linked against system frameworks only, and validated against Steinberg's VST3 Validator (47/47 tests passed).

1. Download either the [all-in-one suite](https://github.com/nathanielBellamy/GoFPSynth_Releases/releases/download/v1.0.1/gofpsynth-suite-v1.0.1-macos-universal-vst3.zip) or individual `.zip` files from the [`v1.0.1` release](https://github.com/nathanielBellamy/GoFPSynth_Releases/releases/tag/v1.0.1).
2. Unzip and move the `.vst3` bundle(s) to your macOS VST3 folder:
   ```sh
   mkdir -p ~/Library/Audio/Plug-Ins/VST3
   cp -R midi-ranger.vst3 fuzz-buck.vst3 gnomerheim.vst3 formula-drum.vst3 ~/Library/Audio/Plug-Ins/VST3/
   ```
3. **Clear macOS Gatekeeper quarantine** (these open-source builds are ad-hoc signed, not notarized with a paid Apple Developer ID):
   ```sh
   xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/VST3/{midi-ranger,fuzz-buck,gnomerheim,formula-drum}.vst3
   ```
4. Rescan VST3 plug-ins in your DAW (tested extensively in REAPER; compatible with any VST3 host supporting MIDI/instrument plug-ins).

To verify checksums before installing:
```sh
shasum -a 256 -c SHA256SUMS.txt
```

---

## Shared Architecture

Every instrument in this collection is built around the same design principles:

- **Portable C11 core, zero `malloc`, zero hardware lock-in:** All DSP, MIDI parsing, chord detection, voicing, step sequencing, modulation, and scene logic run in deterministic, statically-sized C11 structs (`common/core/` and `midi-ranger/src/core/`). Compile-time size knobs (`FB_CHAINS`, `GN_CHAINS`, `FD_FX_SLOTS`, `MR_NO_SCENES`, etc.) scale the exact same engine from a 256-chain desktop plug-in down to an STM32H753 microcontroller or JieLi AC791N pocket synth.
- **Swappable synth engine interface (`synth_engine_t`):** `common/core/gf_engine.h` and `common/host/gf_host.c` decouple sound generation from VST3, hardware I/O, preset serialization, and Midi Ranger embedding—a new family synth costs one engine and one parameter table.
- **16-Slot Global Scenes & Performance Crossfader:** Every desktop instrument holds 16 complete Scene snapshots with live A/B crossfading:
  - *Fuzz Buck & Gnomerheim:* Dual-engine voice stealing and live held-note migration across A ↔ B (with parallel Midi Ranger instances).
  - *Midi Ranger:* Dual-engine probability/voice split with ref-counted note tracking so shared pitches never double-trigger or stick.
  - *Formula Drum:* Octatrack-style continuous parameter morphing on float parameters with clean midpoint snapping for discrete switches and patterns.
- **Audio-Reactive Modulation & Multi-Out Sidechaining:** All three synth/drum plug-ins expose 4 stereo sidechain inputs (`Sidechain 1–4`), 8 stereo outputs (`Stereo Out` + `Out 2–8` pre-fader part copies), and 4 audio-reactive modulation slots per part plus 4 on the master.
- **Portable SysEx Presets & Unified MIDI Implementation:** Full instrument states (including embedded Midi Ranger setups, key maps, and drum patterns) serialize to chunked SysEx files (`docs/midi.md`) that transfer cleanly between desktop DAW plug-ins and hardware boards.

---

## Repository Layout

```text
.
├── CMakeLists.txt           # Top-level CMake build for GoFPSynth (core, tests, offline tools, VST3, STM32)
├── CMakePresets.json        # Presets: host, vst3-debug, vst3-release, stm32-*
├── BUILDING.md              # Step-by-step instructions to run tests and build VST3 / STM32 / FM-1 from source
├── CHANGELOG.md             # Release history
├── LICENSE                  # GNU General Public License v3.0 (or later)
├── common/                  # Shared portable C11 core (gf_*), host adapter, scene host, VST3 shell, tests
├── docs/
│   └── midi.md              # Complete MIDI, mixer, Scenes, and SysEx implementation reference
├── fuzz-buck/               # Fuzz Buck supersaw engine, STM32 firmware, tests, tools, VST3 UI + README
├── gnomerheim/              # Gnomerheim SEM-style polysynth engine, tests, tools, VST3 UI + README
├── formula-drum/            # Formula Drum synth drum engines, kits, tests, tools, VST3 UI + README
├── midi-ranger/             # Midi Ranger conductor core, panel UI, VST3, STM32H7, M-VAVE FM-1 firmware + README
└── screenshots/             # Release UI screenshots
```

---

## Building From Source

The entire core test suite compiles and runs out of the box with only a C11 compiler, CMake 3.20+, and Ninja (no external SDK downloads required):

```sh
# GoFPSynth core + all three synth engines + sequencer + modulation + scenes tests (ASan/UBSan)
cmake --preset host && cmake --build --preset host && ctest --preset host

# Midi Ranger core + panel UI tests (ASan/UBSan)
cd midi-ranger
cmake --preset host && cmake --build --preset host && ctest --preset host
```

For building the **VST3 plug-ins** (macOS, Windows, Linux), **STM32H753 firmware**, or **M-VAVE FM-1 firmware**—including exact upstream commits for Steinberg's VST3 SDK, ST CMSIS, and M-VAVE FM1 Open—see [**BUILDING.md**](BUILDING.md).

---

## License & Warranty

Released under the [**GNU General Public License v3.0 or later (GPLv3+)**](LICENSE).

Free for everyone to download, use, study, modify, and share—**with no warranty**. In particular, flashing unofficial firmware onto hardware such as the M-VAVE FM-1 is strictly at your own risk; always back up your device first (see [midi-ranger/docs/fm1-install.md](midi-ranger/docs/fm1-install.md)).
