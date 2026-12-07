# midi-ranger on the M-VAVE FM-1: install, use, go back

midi-ranger turns the FM-1 into a **7-voice multitimbral synth ensemble + dedicated 11-voice 808
drum machine**. You play chords on its keys (or from any MIDI keyboard), and 7 synth voices play
their own parts (two bass, two pad, two lead, and pluck arp) while Track 8 runs the 808 drum
sequencer independently. It's built on M-VAVE's official open firmware, **FM1 Open V14**, with a
dedicated 4-menu hardware UI tailored to the FM-1's physical panel.

> **No warranty (GPLv3).** Flashing firmware is at your own risk. A failed flash can leave the
> FM-1 unable to start; recovering it then needs extra tools (see *If it goes wrong*).
> **Back up first.**
>
> Status: not yet tested on a real FM-1. Steps marked *(unverified)* come from FM1 Open's
> documentation and its updater page, not from our own testing.

## What you need

- An FM-1 and a **USB data cable** (some cables only charge).
- **Desktop Chrome or Edge** (the updater uses Web MIDI with SysEx; Safari and Firefox won't work).
- A charged battery or USB power for the whole update.
- Nothing else connected over MIDI, and no other MIDI apps or updater tabs open.

## 1. Get the firmware

From the [**`v1.0.0` Release page**](https://github.com/nathanielBellamy/releases/releases/tag/v1.0.0):
- Download [**`midi-ranger-fm1-v1.0.0-workbench.html`**](https://github.com/nathanielBellamy/releases/releases/download/v1.0.0/midi-ranger-fm1-v1.0.0-workbench.html) — the browser updater page with the firmware built in.
- [**`midi-ranger-fm1-v1.0.0.fwsc`**](https://github.com/nathanielBellamy/releases/releases/download/v1.0.0/midi-ranger-fm1-v1.0.0.fwsc) is the same firmware on its own.
- [**`midi-ranger-fm1-v1.0.0-source.tar.gz`**](https://github.com/nathanielBellamy/releases/releases/download/v1.0.0/midi-ranger-fm1-v1.0.0-source.tar.gz) is the complete GPLv3 corresponding source tree used to build this firmware.

[`SHA256SUMS.txt`](https://github.com/nathanielBellamy/releases/releases/download/v1.0.0/SHA256SUMS.txt) lists every file's checksum. To verify on macOS/Linux: `shasum -a 256 <file>`.

## 2. Back up your FM-1

Switching firmware **doesn't carry projects or samples over**: the formats differ, and the
update can erase them.

1. Open M-VAVE's official workbench (<https://open.m-vave.com/fm1-workbench>) in Chrome and connect
   the FM-1. Export what you want to keep:
   - projects (`.fm1` files)
   - the sample bank (`.fm1s`; project files don't contain the audio)
   - the DX7 voice library, **groups A–D separately**
2. *(Optional, the safest)* A full flash backup:
   [MvaveFM1Unbricker](https://github.com/Quixotic7/MvaveFM1Unbricker) or
   [M-Flasher](https://github.com/jvitkauskas/m-flasher) (Windows, macOS and Linux) copy the whole
   flash chip. You can then always put the FM-1 back exactly as it was.

## 3. Install

1. Save `midi-ranger-fm1-v1.0.0-workbench.html` and open it in desktop Chrome or Edge. Open the
   file itself, not a preview inside another site.
2. Open **Device update**. Connect the FM-1 with the USB cable and switch it on.
3. Tick *"I have backed up the sounds, projects and samples I want to keep"*, click
   **Connect device**, and allow MIDI / SysEx access when the browser asks.
4. Click **Start update**. **Keep USB and power connected** until the page says the update is
   complete. The FM-1 restarts and the page checks the version.
5. If the page says the FM-1 runs **different firmware** (stock V15/V16 or a community firmware),
   it offers **Enable force flash**. Turn it on, reconnect, read the warning, and click
   **Force flash**. *(unverified: which stock versions need this)* If force flash doesn't connect,
   install stock V15 with M-VAVE's own updater first (M-UPGRADE, see below), then try again.
6. If the page asks about the **sample bank**, you can skip it: this firmware doesn't use samples.

The `.fwsc` on its own can also go in with **M-UPGRADE**, M-VAVE's updater for macOS and Windows
(<https://www.m-vave.com/download>). *(unverified for this firmware)*

## 4. Play

midi-ranger replaces the FM-1's screen UI with a clean **4-menu system** matched to the physical
encoder silkscreen (`SELECT`, `ALGO`, `K1–K4`, `PRESETS`, `MASTER`) and full button/key LED
backlights. FM1 Open's sound engine, DX7/303/PSG/Pluck/808 voices, 64-step drum sequencer,
recording, projects and Bluetooth stay. Samples are not part of this firmware: Tracks 1–7 are
always synth voices (`DX7`, `303`, `PSG`, `Pluck`) and Track 8 (Ch 10) is always the 11-voice `808`
drum machine.

1. On a freshly flashed unit (empty user slot), the **MIDI RANGER** factory project loads
   automatically at boot (or press **SAVE**, turn **SELECT/PRESETS** to **F MIDI RANGER**, turn
   **K1** to *LOAD* and press **SAVE**). That sets the 7 synth voices (DX7 sub bass, 303 bass,
   warm pad, strings, soft lead, bell, pluck arp) plus a 16-step 808 beat on Track 8.
2. In **MIDI-RANGER** (the start menu), hold keys to conduct chords across Parts 1–7. One key =
   major, two = minor, three = dominant 7th, four or more = minor 7th (lowest key = root).
3. Press **PLAY** to start/stop the 808 drum sequencer. **HOME + SEQ** taps the tempo.
4. Press **FX + GLO** simultaneously at any time to cycle through the **4 top-level menus**:
   **MIDI-RANGER → VOICE → DRUM → MIX**.

**Shared hardware layout across all 4 menus**

| Control | Function |
|---|---|
| **FX + GLO** | Cycle top-level menu: **MIDI-RANGER → VOICE → DRUM → MIX** |
| **SELECT** *(top-left)* | Active Part (1–7, or 1–16 on Dest) / Synth Voice (1–7) / Drum Voice (1–11) / Mix Channel (1–18) |
| **ALGO** | Sub-page within the current menu |
| **K1–K4** | The 4 parameters shown at the bottom of the screen |
| **PRESETS** *(top-right)* | FM-1 Preset (Ranger / Voice), Step Cursor (Drum), Bank / FX page (Mix) |
| **MASTER** | Global output volume |
| **GLO** tap | Toggle temporary **Edit-Solo** in Ranger / Voice (solos among synths; drums keep playing) or Drum (solos among the 11 drums; synths keep playing). In Mix, toggles channel Solo. Auto-clears on menu switch |
| **PLAY** | Start / Stop sequencer & transport (**HOME + SEQ** = tap tempo, **HOME + PLAY** = panic) |
| **ARP** hold | Toggle Midi-Ranger bypass on / off |
| **OCT− / OCT+** | Keyboard octave down / up (or 16-step page in Drum step mode) |
| **SAVE** | Open **PROJECT** modal (`SELECT`/`PRESETS` = slot `F` or `1–16`, `K1` = `LOAD`/`SAVE`, `SAVE` = confirm) |
| **HOME + GLO** | Open **BLUETOOTH** modal (`K1` radio, `K2` host/dev role, `K3` MIDI/INT clock, `K4` device, `SAVE` scan/connect/disconnect) |

**The 4 menus**

1. **MIDI-RANGER (`MR:`):** Conduct chords on the 27 keys. The `PART` home page (`HOME`) shows
   Parts 1–7 with `K1 Enable`, `K2 Engine` (`DX7/303/PSG/PLK`), `K3 Preset`, `K4 Gain` (`ARP` tap
   also toggles part enable). Turn `ALGO` (or jump with `EDIT` = Voice, `SCL` = Rhythm, `ENV` =
   Feel, `LFO` = Chance, `SEQ` = Pattern, `FX` = Dest) to edit every voicing, rhythm, feel, chance,
   echo, vintage, pattern, detection, and ensemble setting 4 parameters at a time.
2. **VOICE (`VC:`):** Standard FM-1 synth editor for Synth Voices 1–7 (`DX7`, `303`, `PSG`,
   `Pluck`). Keys play the selected synth voice directly (raw, bypassing Midi-Ranger). Turn `ALGO`
   or press `HOME`, `EDIT`, `SCL`, `ENV`, `LFO`, `FX` for DX7 operator tuning/mode/rates/levels/
   scale/curve, pitch envelope, ADSR overlay, LFO, tone parameters, and sends/pan/cutoff. Hold
   `EDIT` + black keys on DX7 to select/hold-mute operators 1–6 or toggle Mono/Poly; `ARP` tap
   toggles per-voice arp.
3. **DRUM (`DR:`):** Dedicated Track 8 (Ch 10) 11-voice `808` drum machine (`BD, SD, LT, MT, HT,
   RS, CP, CB, CY, OH, CH` + `KIT` tone) and 64-step sequencer. `SEQ` toggles between **16-white-key
   step toggling** (`STEPS`, key LEDs show active steps + playhead) and **live pad playing**
   (`PADS`). `HOME` = Seq view (`ALGO` pages: Level/Tune/Length/Tempo, StepVel/Prob/Swing/Click,
   Kit/Conduct), `EDIT`/`ENV` = Sound view (all per-drum parameters), `FX` = per-drum & kit sends,
   `REC` = live/step drum recording, `EDIT + REC` = clear selected drum lane (press again to clear
   all drums).
4. **MIX (`MIX`):** 18-voice mixer across 3 banks (`PRESETS` jumps banks, `SELECT` scrolls 1–18):
   **Synth Voices 1–7**, **Drums 1–8**, and **Drums 9–11**. Lower 8 white keys toggle **Mute**,
   upper 8 white keys toggle **Solo** (on Synth 1–7 bank, white keys 8/16 mute/solo the whole drum
   kit), and `HOME` clears/restores all mutes & solos. `K1 Gain`, `K2 Pan` (stereo CC 10 on synths,
   per-drum Pan on 808), `K3 Cutoff` (scales modulator levels on DX7 for live FM brightness, native
   filter cutoff on 303/PSG/Pluck/BD/SD), `K4 RevSend/DlySend` (`ALGO` flips Rev/Dly). Press `FX`
   for **Master FX** (`RevTime`, `DlyTime`, `Feedbk`, `Return`, `DlySync`, channel sends, `Tempo`).

**Where the parts play (Dest page).** midi-ranger has 16 parts; by default Parts 1–7 play internal
Synth Voices 1–7 (Ch 1–7) and Parts 8–16 are free for external USB/BLE synths. In **MIDI-RANGER**,
press `FX` (or turn `ALGO` to `DEST`), pick a part 1–16 with `SELECT`, and set `K1 Port`
(*Internal* Ch 1–7, *USB* Ch 1–16, *BLE* Ch 1–16), `K2 Chan`, `K3 Plays` (`ON`/`OFF`), and `K4
Octave` (`−3..+3`). A part can route to multiple internal and external destinations simultaneously.

**Changing the parts from a computer.** Set them up in the midi-ranger VST3 plug-in and
click **Export for board…**. Send the `.syx` to the FM-1 over USB with any SysEx tool (for
example SysEx Librarian on macOS). For now, settings changed on the FM-1 or sent to it are **lost
at power-off**, and very large setups (over 1024 bytes of SysEx) aren't accepted yet. Both are
planned.

## Going back to stock

Open the workbench page (ours or M-VAVE's) → **Restore original V15** → connect, confirm your
backup, and install. This puts back stock V15 and the 128 factory voices. Then restore your
backups. M-UPGRADE works too.

## If it goes wrong

- **The update stopped half-way** (USB came out, the battery ran down): keep the page open,
  reconnect the same FM-1, and retry **with the same page**.
- **"Device did not respond":** close other MIDI apps and updater tabs, switch the FM-1 off and
  on, reconnect USB, and try again.
- **Black screen, the updater can't find the FM-1:** the chip's ROM download mode still works.
  [MvaveFM1Unbricker](https://github.com/Quixotic7/MvaveFM1Unbricker) (a plain USB cable, for a
  soft brick), [M-Flasher](https://github.com/jvitkauskas/m-flasher), or the
  [FM-1 Firmware Hub rescue](https://thefirmwarehub.com/tools/rescue/) can restore your full
  backup or stock firmware. A unit that's silent on USB needs an RP2040 or Flipper Zero to
  enter download mode. See the recovery section of
  [awesome-fm-1](https://github.com/cicloid/awesome-fm-1).
- FM-1s sold since autumn 2026 have a different flash chip (UC25HQ80). Community firmwares that
  don't know it lose saves and can lock out updates. We build on M-VAVE's own FM1 Open, but
  haven't yet confirmed that it supports the new chip *(unverified)*.

Please report what happened (FM-1 version and flash chip, browser, the page's message) in a GitHub
issue.
