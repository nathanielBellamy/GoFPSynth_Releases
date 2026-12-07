# Building From Source

This repository contains the complete, standalone source code for **GoFPSynth** (Fuzz Buck, Gnomerheim, Formula Drum) and **Midi Ranger**, without third-party SDKs vendored inside Git.

Below are the exact steps to run unit tests immediately, and to fetch upstream third-party dependencies when building desktop VST3 plug-ins or hardware firmware.

---

## Prerequisites

- **CMake 3.20+** and **Ninja**
- A **C11 / C++17** toolchain:
  - **macOS:** Xcode 15+ (AppleClang)
  - **Linux:** Clang or GCC + X11/XCB/Cairo/Fontconfig dev packages (for VSTGUI)
  - **Windows:** Visual Studio 2022 (MSVC)
- **Python 3** (used at VST3 build time by `midi-ranger/src/platform/vst3/resource/gen_uidesc.py`)

---

## 1. Core Unit Tests & Offline Tools (No External Dependencies)

Both test suites build with AddressSanitizer and UndefinedBehaviorSanitizer enabled by default.

### GoFPSynth (Fuzz Buck, Gnomerheim, Formula Drum + shared core)
```sh
cmake --preset host
cmake --build --preset host
ctest --preset host
```

This also builds offline CLI tools in `build/host/`:
- `fb_render`: offline WAV renderer for all three synth engines
  ```sh
  ./build/host/fb_render demo.wav
  ./build/host/fb_render hoover.wav --patch HOOVER_DREAM --notes 48,55,63 --hold 2
  ./build/host/fb_render --synth gnomerheim gnome.wav --patch NIGHT_GLOW_01 --notes 48,55,60 --hold 3
  ./build/host/fb_render --synth formula-drum drums.wav --kit MONZA_GP --bars 4
  ```
- `fb_bench`: voice-chain throughput benchmark (build with `-DGF_SANITIZE=OFF -DCMAKE_BUILD_TYPE=Release` for realistic numbers)
- `fb_params_json`: exports the parameter tables as JSON

### Midi Ranger
```sh
cd midi-ranger
cmake --preset host
cmake --build --preset host
ctest --preset host
```

---

## 2. Building the VST3 Plug-Ins

All four VST3 plug-ins use Steinberg's **VST3 SDK** (MIT/GPLv3 dual-licensed), placed at `midi-ranger/third_party/vst3sdk`.

### Fetch Steinberg VST3 SDK (exact tested pin)
```sh
mkdir -p midi-ranger/third_party
git clone https://github.com/steinbergmedia/vst3sdk.git midi-ranger/third_party/vst3sdk
cd midi-ranger/third_party/vst3sdk
git checkout 3cdf9ca5d1f5b1b21e0a86832aa4abe55607bd96
git submodule update --init base cmake pluginterfaces public.sdk vstgui4
cd ../../..
```

### Build Midi Ranger VST3
```sh
cd midi-ranger
cmake --preset vst3-release
cmake --build --preset vst3-release
ctest --preset vst3-debug   # or: ctest --test-dir build/vst3-release --output-on-failure
```
Built bundle: `midi-ranger/build/vst3-release/VST3/Release/midi-ranger.vst3`

### Build Fuzz Buck, Gnomerheim, and Formula Drum VST3s
```sh
cmake --preset vst3-release
cmake --build --preset vst3-release
ctest --preset vst3-release
```
Built bundles:
- `build/vst3-release/VST3/Release/fuzz-buck.vst3`
- `build/vst3-release/VST3/Release/gnomerheim.vst3`
- `build/vst3-release/VST3/Release/formula-drum.vst3`

### Building Universal macOS Binaries (`arm64` + `x86_64`)
To build macOS Universal binaries targeting macOS 11.0+ without modifying `~/Library/Audio/Plug-Ins/VST3`:
```sh
cmake -S . -B build/vst3-universal -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DGF_BUILD_VST3=ON \
  -DGF_SANITIZE=OFF \
  -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64" \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=11.0
cmake --build build/vst3-universal
```
(Run the same flags with `-S midi-ranger -DMR_BUILD_VST3=ON -DMR_SANITIZE=OFF` for `midi-ranger.vst3`.)

---

## 3. Building STM32H753 Firmware (NUCLEO-H753ZI)

Requires the **Arm GNU Toolchain** (`arm-none-eabi-gcc`) and **OpenOCD** (optional, for flashing via ST-LINK).

### Fetch ST CMSIS headers (exact tested pins)
```sh
mkdir -p midi-ranger/third_party
git clone https://github.com/STMicroelectronics/cmsis_core.git midi-ranger/third_party/cmsis_core
git -C midi-ranger/third_party/cmsis_core checkout 01d18147527e30ed69ace1cb03b818de78bc7062

git clone https://github.com/STMicroelectronics/cmsis_device_h7.git midi-ranger/third_party/cmsis_device_h7
git -C midi-ranger/third_party/cmsis_device_h7 checkout 81db1ec63cdc191fae1565b772da3ea5aa29a683
```

### Build & Flash
```sh
# Fuzz Buck + Midi Ranger on NUCLEO-H753ZI (PCM5102 I2S DAC on SAI1; see fuzz-buck/stm32/audio.h)
cmake --preset stm32-release
cmake --build --preset stm32-release
cmake --build --preset stm32-release --target flash

# Standalone Midi Ranger on NUCLEO-H753ZI
cd midi-ranger
cmake --preset stm32-release
cmake --build --preset stm32-release
cmake --build --preset stm32-release --target flash
```

---

## 4. Building M-VAVE FM-1 Firmware

Midi Ranger's FM-1 firmware builds on M-VAVE's official **FM1 Open V14** (`4c7496daac04a95ff10d1afdcc8f9ead2dbabc41`, GPLv3 + FM1 SDK linking exception).

The complete, self-contained source tree used to produce the published `v1.0.0` FM-1 `.fwsc` binary and browser workbench is also distributed directly as [`midi-ranger-fm1-v1.0.0-source.tar.gz`](https://github.com/nathanielBellamy/releases/releases/download/v1.0.0/midi-ranger-fm1-v1.0.0-source.tar.gz).

### Staging and Native Host Testing (macOS / Linux)
```sh
mkdir -p midi-ranger/third_party
git clone https://github.com/m-vave/fm1_open.git midi-ranger/third_party/fm1_open
git -C midi-ranger/third_party/fm1_open checkout 4c7496daac04a95ff10d1afdcc8f9ead2dbabc41

cd midi-ranger
# Host unit tests including FM-1 4-menu UI tests
cmake --preset host && cmake --build --preset host && ctest --preset host

# Stage patched FM1 Open + Midi Ranger tree and run native end-to-end audio test
src/platform/fm1/stage.sh third_party/fm1_open build/fm1/staged
CC=clang src/platform/fm1/e2e/run_e2e.sh build/fm1/staged build/fm1/e2e
```

### Compiling the `.fwsc` Image (Windows + JieLi PI32 Toolchain 2.5.3)
FM1 Open compiles with JieLi's Windows PI32 toolchain (`2.5.3`). Inside the staged tree (or an unpacked `midi-ranger-fm1-v1.0.0-source.tar.gz`):
```powershell
./sdk/Build.ps1 -Package -Toolchain C:\JL\pi32 -SourceUrl "https://github.com/nathanielBellamy/releases/releases/download/v1.0.0/midi-ranger-fm1-v1.0.0-source.tar.gz"
```
This produces `build/dx7/generated/FM1_OFFICIAL_OPEN.fwsc` and the self-contained Web MIDI flasher `build/official-web/FM1-Official-Open-Source.html`.

> **Flash-budget note:** The FM-1 application image is capped at 453,921 bytes. The prebuilt `v1.0.0` FM-1 firmware is built from the exact `v1.0.0` core prior to the multi-note Harmony arp addition (which adds ~1.3 KB past the FM-1 flash ceiling); the corresponding buildable source tree is published in `midi-ranger-fm1-v1.0.0-source.tar.gz`.
