# MIDI implementation (the family: Fuzz Buck, Gnomerheim, Formula Drum, ...)

What a family synth does with MIDI, in the plug-ins (VST3) and on the boards (STM32H753, FM-1).
midi-ranger's own MIDI (its SysEx, its controls) is in `midi-ranger/`'s docs.

## Parts and channels

A synth has 16 parts. A part plays only when it's **enabled** (`part.on`; Parts 1 and 2 by
default). A disabled part is fully off: it starts no voices and uses no CPU.

Where notes go depends on **KEYS** (`input.mode`, plug-ins):

| KEYS | the keyboard plays |
|---|---|
| **LAYER** (default) | every enabled part, whatever the channel: a layered, multitimbral synth |
| **CH** (Channels) | each enabled part on its own MIDI channel (`part.channel`, default Part n = channel n) |

With **ARP** on (midi-ranger), the parts whose strip **ARP** button is lit play midi-ranger's
arpeggio. Every other enabled part keeps playing the keys directly, so an arpeggio can run over
a held pad.

**Boards** always work like **CH**: each enabled part listens on its channel.

## Channel messages (every engine)

| message | effect (on the part) |
|---|---|
| Note on / off | notes; velocity 0 = note off |
| Pitch bend | bend, range `mod.bend` (semitones) |
| Channel pressure | pressure to cutoff (`mod.pressure`; Fuzz Buck, Gnomerheim) |
| CC 1 Mod wheel | vibrato depth (`mod.wheel`) |
| CC 64 Sustain | sustain pedal (>= 64 down) |
| CC 74 Brightness | Fuzz Buck: cutoff offset, +-24 semitones around 64 |
| CC 120 All sound off | the part's voices stop now |
| CC 121 Reset controllers | wheel, bend, pressure, brightness, pedal back to rest |
| CC 123 All notes off | the part's voices release |

### Part nudge

Fuzz Buck and Gnomerheim delay everything a part receives (notes, controllers, bend, pressure) by
its `part.nudge`, 0 to 50 ms (the mixer strip's NUDGE slider; far left = 0). The delay is exact to
the sample and keeps the messages in order, including when the nudge changes while some are
queued. Nudge only delays. The synths can't see recorded notes before they arrive and report no
latency, so a part can't play early: nudge the other parts late instead. All-off and disabling a
part drop what's queued for it (`common/core/gf_nudge.h`).

midi-ranger has its own `part.nudge` (0 to 50 ms, 1 ms steps, the panel's Mix page): a ranger
part's note-ons and note-offs go out that much later to all of its destinations, so an arp or chord
part can flam against the others across synths. The two add up: a ranger part nudged 10 ms into a
synth part nudged 5 ms plays 15 ms late.

## Mixer controllers (boards)

The boards have no mixer panel, so the mixer is on CCs 102 to 107. These numbers are undefined in
the MIDI spec (CC 88 isn't used because it's the high-resolution velocity prefix). Defined in
`common/core/gf_midi.h` (`GF_CC_*`), handled by `gf_midi_mixer()`, used by `fb_board.c`.

| CC | channel | value | effect |
|---|---|---|---|
| **102** Part on | the part's | >= 64 on, < 64 off | enable / disable every part on that channel |
| **103** Solo | the part's | >= 64 on, < 64 off | solo |
| **104** Solo safe | the part's | >= 64 on, < 64 off | keeps the part playing through other parts' solos |
| **105** UNSOLO / recall | any | >= 64 = a press | press: clear every solo (remembered); press again with nothing soloed: the remembered solos come back. Releases (< 64) do nothing, so a momentary button works |
| **106** Mute | the part's | >= 64 on, < 64 off | mute |
| **107** UNMUTE / recall | any | >= 64 = a press | like UNSOLO, for mutes: clear every mute (remembered); press again with nothing muted: they come back |

These CCs don't reach the engine (they aren't notes or sound controllers). The board's settings
change just as if a preset had set them.

In the **plug-ins** these CCs do nothing. There the host owns the settings: use the mixer buttons
or automate `Part n Enabled`, `Part n Mute`, `Part n Solo`, `Part n Solo safe`. (Any other CC in a plug-in comes
in as a hidden MIDI-controller parameter and goes to the engine as above.)

## The mixer rules (`common/core/gf_mix.h`)

- A disabled part is off.
- A soloed part is heard, even when it's muted (Solo wins over Mute).
- A muted part that isn't soloed is silent.
- While any part is soloed, only soloed parts and (unmuted) solo-safe parts are heard. Any number
  of parts can be soloed.
- Muted and soloed-out parts keep playing silently, so held notes come straight back.

Plug-in mixer strip: **ON** (enable) | **PART n** (select for editing) ... **M** **S** **ARP**.
- Cmd-click **S**: solo only this part.
- Alt-click **S**: solo safe (a green light in its corner).
- **UNSOLO** (top of the PARTS panel): clears the solos, then reads **RESOLO** and brings them
  back on the next click.
- **UNMUTE** (next to it): the same for mutes; it then reads **REMUTE**.
- The bank buttons (1-4 ...) show a yellow light when they hold a soloed part.

## Scenes (VST3 & STM32H753; not FM-1)

All four instruments (**Midi Ranger**, **Gnomerheim**, **Fuzz Buck**, **Formula Drum**) hold **16 global Scene slots** (`1..16`, 0-based `0..15` on MIDI) with two simultaneously loaded sides (**Scene A** and **Scene B**) blended by a horizontal **Scene Crossfader**:

- **Fuzz Buck & Gnomerheim**: dual-engine voice stealing — new notes split proportionally across A and B, held notes actively migrate A ↔ B as the slider moves, and each Scene's embedded midi-ranger runs in parallel (splitting arp notes across A and B). On STM32H753, the two Fuzz Buck engines share one governed 16-chain hardware voice pool.
- **Midi Ranger**: dual-engine note/voice split across A and B with ref-counted note-offs so shared `(port, ch, note)` pitches never double-trigger or stick.
- **Formula Drum**: Octatrack-style continuous parameter morphing on all float parameters; discrete parameters and sequencer patterns snap cleanly at the 50% midpoint.

| CC | value | VST3 | STM32H753 | effect |
|---|---|---|---|---|
| **48** Scene Crossfader | 0..127 | yes (`IMidiMapping` → `scene.xfade`) | yes | 0 = 100% Scene A, 64 = 50/50, 127 = 100% Scene B |
| **108** Scene A | 0..15 | automate `scene.a` | yes | select Scene A slot (`0..15` = Scene 1..16) |
| **109** Scene B | 0..15 | automate `scene.b` | yes | select Scene B slot (`0..15` = Scene 1..16) |
| **110** Copy A → B | >= 64 | UI button `A>B` | yes | copy Scene A into Scene B |

## SysEx

- Presets / whole-instrument Scenes: `F0 7D 'G' 'F' 03 ... F7` (`common/core/gf_preset.h`). They carry every setting, including the mixer (enable, mute, solo, solo safe), embedded midi-ranger settings, key maps, and Formula Drum sequencer patterns.
- Scene slot selector (STM32H753): `F0 7D 'G' 'F' 04 <slot 0..15> F7` (family synths) or `F0 7D 'M' 'R' 04 <slot 0..15> F7` (Midi Ranger standalone). Targets subsequent `.syx` dumps to `slot` — applying live if `slot` is loaded on A or B, or updating the inactive slot in the background without interrupting playback.
- midi-ranger's own patterns are `F0 7D 'M' 'R' 02 ... F7`.

## Formula Drum

**Input** (`input.map`, the MIX page's IN button):

| IN | a note plays |
|---|---|
| **DRUM MAP** (the plug-in's default) | the tracks whose `track.note` it is, whatever the channel or part. Defaults are General MIDI: 36 kick, 38 snare, 42 closed hat, 46 open hat, 39 clap, 41 / 45 / 48 toms, 49 crash, 51 ride, 37 rim, 56 cowbell, 54 tambourine, 63 / 64 congas, 70 maracas (tracks 1..16). A note reaching several parts (KEYS: LAYER) plays once |
| **CHROMATIC** (the engine's default) | the part's track, transposed by (note - 60) semitones |

Note-offs do nothing (hits are one-shots). CC 120 / 123 stop / release the track's voices.
While recording (REC, the sequencer running), played notes go into the playing pattern at the
nearest step (`rec.quantize`: 100 % on the step, less keeps some of the timing).

**External tracks** (tracks 17..32) send MIDI on the plug-in's outputs: `ext.port` 1..8 = MIDI
output 1..8 (the plug-in's "MIDI Out 1..8"; Formula Drum has no midi-ranger arp), channel `ext.channel` (default track 17 = channel 1
...), note `ext.note` + the step's note, velocity = the step's x `ext.level`, a note-off after the
step's length (half a step by default). A step's CC locks go out first (CC n, value 0..127). A
muted or soloed-out external track sends nothing.

**Tempo:** while the host plays, the sequencer follows its tempo and position (step 1 on the bar
the host starts in); stopped, PLAY runs it at its own BPM (`seq.bpm`).
