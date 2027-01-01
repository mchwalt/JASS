# Changelog

All notable changes to JASS are documented here.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/).
JASS uses **CalVer** versioning: `YYYY.MM.MICRO` (e.g. `2026.07.0`), where `MICRO`
increments for additional releases within the same month. This is the app/release
version and is independent of the preset **`FormatVersion`** (an integer schema
contract — currently `12`; see [`docs/JASS_Preset_Format.md`](docs/JASS_Preset_Format.md)).

## [Unreleased]

### Added

- **VOCODER LIVE:** with LIVE lit in the module's title bar your voice shapes the layer's sound
  while you play - the microphone in the JASS app, the new **Sidechain** input of the plug-in in a
  DAW.
- **VOCODER bars and FREEZE:** a bar per band shows what the voice does, and dragging a bar sets
  that band's gain (- 24 to + 6 dB). FREEZE holds the bands as they are - speak a vowel, freeze,
  play on. The module is a full row wide now; on a controller MIX moved from knob 6 to 7.
- **Orchestra sets for the SAMPLER:** `JASS-VSCO-Orchestra.zip` (strings, violas, brass, horn; CC0)
  as a download, and a script that builds brass, horn and chorus sets from the Sonatina Symphonic
  Orchestra. See the README, "Optional orchestra sets".

## [2026.12.9] – 2026-12-31

### Changed

- **RANDOM turns only the modules its roll switches on,** and the rack then shows those and hides
  the rest. A module the roll leaves off keeps its values.

### Fixed

- **RANDOM left hidden modules switched on:** routings rolled into a hidden MOD MATRIX switched
  SUB, REVERB, CHAOS and others on behind the rack. A MOD MATRIX that is off now switches nothing on.

## [2026.12.8] – 2026-12-31

### Added

- **SAMPLER MODE Sustain (Story 12.9):** a set with loops holds a note while the key is down and
  fades with REL; picking such a set sets it. The .sfz reader follows `#include` / `#define`, the
  three header levels, loop, attack and `transpose` opcodes; `JASS_Render --check-set` lists what
  of a file is not played. In a DAW, an automation lane on MODE lands one position off for Reverse
  and Rev-Loop.
- **A long list is searched by typing:** lists of more than 12 entries (SET, KIT, MOD MATRIX
  sources) and the MODULES panel narrow to what contains the typed letters.
- **CHORUS TYPE: Chorus or Ensemble (Story 21.18).** Ensemble is the string-machine effect and the
  default for a new sound; older presets keep playing Chorus, bit for bit. Each TYPE keeps its own
  RATE, DEPTH and MIX.
- **Demo preset String Machine (Story 21.18).**
- **The sample library holds 128 entries, up from 32 (Story 12.8).** SET and KIT are no longer
  offered for automation in a DAW.
- **VOCODER (Story 21.19, steps A and B, on trial):** REC records a take from the microphone into
  `Samples\Vocoder`; SET picks the word and the layer speaks it on the notes played. BANDS, SPEED,
  SMOOTH, LOOP, MIX. REC is in the JASS app only.
- **The sample library has groups (Story 12.12):** a folder in the Samples folder is a group, SET
  and KIT list each group under a heading. A second set of the same name is listed as 'Name (2)'.
  The shipped sets are written once per installation.

### Changed

- **SAMPLER MODE offers Sustain only for a set that brings loops;** picking a set without loops
  while MODE says Sustain puts MODE on One-Shot.
- **GRAIN shown in MODULES brings a missing SAMPLER along,** switched off.
- **The factory rack lists each zone's modules A to Z,** in MODULES and on screen. A layout saved
  with 'Save as default' (`RackLayout.json`) wins as before.
- **SAMPLER is louder (Story 12.14):** a set is levelled to -1 dBFS when it is loaded, AMP reaches 2.
  Presets with a set below full level get louder (orchestral sets about 5 dB); above AMP 1 the
  loudest notes can distort. GRAIN plays a set at the same level; RANDOM rolls AMP inside 0..1.5.
- **An .sfz set plays the `volume=` its file writes:** the limit of -60..+12 dB is gone. A set that
  asks for more than +12 dB in a zone ('VSCO Strings') gets louder there.
- **SAMPLER Loop with STRETCH on a set of several recordings:** every key now loops in the same
  length (that of the recording C4 plays), so the keys end and start together.
- **CHORUS is one unit wider and TYPE is its first control:** on a controller RATE, DEPTH and MIX
  moved from knobs 1-3 to 2-4.
- **Lists are by name, A to Z (Story 7.11):** SET, KIT, OSC / LFO WAVE, SAMPLER MODE, DISTORTION
  TYPE, CROSS MOD MODE, MOD MATRIX SRC and PARAM, WAVETABLE BANK. Lists whose order is their
  meaning stay (SYNC, RATIO, SLOPE, STEREO MODE, FILTER TYPE, ARP MODE, NOISE TYPE, PHASER TYPE).
  Presets and projects are untouched; a controller knob steps in the new order.
- **MOD MATRIX: picking another MOD keeps the PARAM of the same name** when the new module has one.

### Fixed

- **A click at the end of a recording played once (SAMPLER One-Shot, PERC).** A file that does not
  end at zero now fades out over its last 6 ms.
- **A click at the start of a SAMPLER note after a pause,** with ENVELOPE on and its REL shorter
  than the set's own fade: the note before it was blended into the new attack.
- **SAMPLER Loop with STRETCH played a note's start twice** at its first repeat and ran 60 ms late
  after it.
- **SAMPLER Loop: a note ringing out started again** when the last key was released.
- **Switching SAMPLER STRETCH on or off under a sounding note clicked** and left a short gap.
- **PERC with KIT on '(no kit)' played the library's first entry.**
- **RANDOM rolled SAMPLER's SET beyond the library.**
- **A sample set that is not there is named, not replaced (Story 12.8):** SET / KIT show the name
  with '(missing)' and stay silent instead of playing a neighbour; the patch keeps the name.

## [2026.12.7] – 2026-12-28

### Added
- **A zone folds to its header (Story 7.8).** A click on a zone's title folds the zone to its band,
  a second click opens it. A folded zone keeps playing; a module that newly appears opens it. INPUT
  folds only while a MIDI keyboard is connected. The folds are kept across restarts.
- **A double-click on MODULES hides every module that is switched off.** MASTER BUS, KEYBOARD and
  the displays stay. The MODULES panel now opens 0.3 s later after a single click.

### Changed
- **PERC's VEL switch is spelled out: VELOCITY.** The parameter, presets and the controller keep
  their names.
- **One fixed scale: the rack no longer shrinks with what it shows (Story 7.9).** `<<` and `>>` (in
  the standalone's title bar, in a DAW in the header) step the scale through 0.6 - 1.0; it is kept
  in Settings.json (`UiScale`). Racks that used to shrink now scroll.
- **A zone is as high as what it shows.** Zones no longer keep empty room for the other views and
  for unfolded displays; the window is as high as the rack and follows a display's fold and a
  switch of the view.
- **A rack taller than the screen scrolls (Story 7.7).** The window stops at the display's height
  and the rack rolls under the top row. The wheel turns a knob and rolls the rack everywhere else;
  it no longer moves the controller's mark or turns a disabled knob.
- **Function pads have one function each (Story 22.26).** Bank B on the MiniLab 3 and the MPK Mini
  IV: pad 1 / 2 Record for STEP SEQ A / B, pad 3 Record for PERC, pad 4 PERC STOP/PLAY. No pad
  stops a figure any more. An edited profile gets the STOP/PLAY pad by adding `@percPlayStop`.
- **Every demo preset is saved in the current format.** Nothing sounds different; a fresh
  installation no longer converts and backs up its demos at the first start.

### Fixed
- **A local build no longer announces a version months old.** It takes the latest release tag at
  configure time.
- **The computer's keys work while the screen keyboard is hidden or switched off.** Keys 1 / 2 / 3,
  Space and Up / Down; note keys still need KEYBOARD switched on.
- **German dialog texts show their umlauts and quotation marks.**
- **Unfolding a display no longer pushes the lowest row out of the window.** The window follows
  the rack.
- **LOAD MIDI / SAVE MIDI open in their own folder.** Each module's pair opens where it last loaded
  or saved a file, the first time in `%AppData%\JASS\MIDI`. STEP SEQ and PERC remember separately.
- **The way back to a file dialog's default folder.** Shift + click on LOAD, FOLDER, LOAD WAV,
  LOAD MIDI or SAVE MIDI opens the dialog in its default folder once; Shift + reset of the module
  also forgets what its dialogs remembered.
- **SAMPLER's FOLDER button shows its whole word.** The module is two columns wider (14); the
  neighbour to its right moves on by two columns.
- **Words that were drawn squeezed or cut have their room (Story 9.6).** FOLDER and LOAD WAV are
  two cells wide, captions use the whole cell, and BITCRUSH, PITCH ENV, WAVEFOLD, CHORUS, FORMANT,
  REVERB and ENVELOPE - ADSR are one column wider - a row that was full may wrap.

## [2026.12.6] – 2026-12-26

### Added
- **Demo preset Marimba.** A struck bar from three sines, one filter and a One-Shot LFO as the
  mallet. Loads from the list, on no F-key.
- **COMB FILTER: a comb filter tuned to the played note (Story 21.17).** A module in front of
  FILTER with TUNE, FB, DAMP and MIX, all MOD MATRIX targets. Hidden and off by default, no format
  change; RANDOM may switch it on.
- **Demo presets Comb Flute, Comb Bite Bass and Comb Slow Ride (Story 21.17).**

### Fixed
- **A figure started just after the drums' downbeat no longer waits a whole bar.** An entry up to
  100 ms after the downbeat starts at once and sits on the drums' grid.
- **Help and README no longer say a MIDI keyboard must be on before JASS starts.** It can be
  plugged in at any time: tick its port in Options > Audio/MIDI Settings.
- **PERC's beat and STEP SEQ's figures survive quitting the standalone.** Presets were never
  affected, only the state the standalone keeps between two starts.
- **After a start, the figure is on the drums' beat.** The figure may wait up to one bar for the
  drums' downbeat, as after a preset load.
- **STEP SEQ's write ring ends when nobody sees it** (Story 15.10). It ends with a change of the
  view or when the module is hidden; Record for the layer that is not shown does nothing.
- **The ring stays inside the figure.** Turning LEN below the ring ends writing; a click on a step
  right of LEN sounds it and no longer moves the ring there.
- **GLIDE's help explains MODE.**
- **STRING - KARPLUS: DAMP, STR and AMP show their modulation ring (Story 2.5).** Nothing sounds
  different.

### Changed
- **A figure brought back by Play, STOP/PLAY or a function pad comes in at once.** It enters on
  the drums' grid instead of waiting for their next downbeat, so it does not begin with its first
  step. A figure started with a key or a loaded preset still begins on its first step.
- **Stop, Play and Record of a keyboard set to Always A or B act on that layer (Story 22.25).** The
  other layer and PERC run on; a keyboard that follows the view keeps the old transport. With both
  keyboards pinned, PERC is stopped and started by its function pad or its STOP button.
- **Record brings its STEP SEQ on screen (Story 15.12).** Record on a keyboard set to Always A or B
  and the function pads of bank B switch the view to that layer, show and switch on its STEP SEQ
  (which switches that layer's ARPEGGIATOR off) and start the recording.
- **STEP SEQ: a figure grows while you play it in (Story 15.11).** Behind the last step the next
  note, SPACE or ENTER makes the figure one step longer and LEN follows; ESC ends the writing.
- **F10 on a fresh install is `SuperSawDemo DUAL`.** An existing installation keeps its own F-key
  file; `SuperSawDemo` still loads from the list.
- **Demo presets SID Reminiscence, SID Reminiscence 3 and SuperSawDemo DUAL carry their sound on
  both layers.** SID Reminiscence's figure on layer A sits an octave higher (from C4); SID
  Reminiscence 3 opens on the layer B view.
- **Every module is built from its own files - one rule, no exceptions (Story 2.5).** Nothing a
  player sees or hears changes.
- **STEP SEQ and PERC follow - the editor assembles no module any more (Story 2.6).** Nothing a
  player sees or hears is meant to change.

## [2026.12.5] – 2026-12-23

### Added
- **CROSS MOD has a third MODE, SYNC: hard sync (Story 21.16).** SRC sets the pitch, DEST's FREQ
  the timbre; RATIO is greyed. No format change; an older JASS plays RingMod instead. A host
  automation lane on MODE that held FM points at SYNC now.
- **CROSS MOD has an HQ switch: SRC and DEST at 8 times the sample rate (Story 21.16).** Less
  roughness in all three modes, at a cost in CPU. Off by default, per layer, saved with the
  preset; no automation lane. The module is one unit wider.
- **Demo preset SID Reminiscence: a C-64 style bass on hard sync (Story 21.16).** The STEP SEQ
  carries the figure; the key played is its root.
- **Demo preset SID Reminiscence 2: the slow sync sweep (Story 21.16).**
- **PERC kit SIDDrums: C-64 style drums.** Kick, snare, clap, rim, two hats, tom and crash,
  computed, no recordings.
- **Demo preset SID Reminiscence 3: the sync bass with a C-64 beat.** The beat runs at once, A1
  brings in the bass.
- **Rebuilding a sound step by step, the ear decides: `tools/match/rebuild.py` (Story 19.5b).** Each
  step renders a few variants that really differ, beside the current state and the reference; the
  one picked by ear is where the next step starts. Python outside the app.

## [2026.12.4] – 2026-12-22

### Added
- **GitHub runs the selftests on every push to `develop` and every pull request** (new workflow
  `ci.yml`, check `selftest`). It checks the logic, not the sound.
- **Pull requests from outside are checked against the project's written principles** (new
  workflow `pr-guard.yml`, check `guard`; rules in `docs/PRINCIPLES.md`). Information, not a gate.
- **Sustain pedal from the keyboards (Story 22.24).** A pedal on the MiniLab 3 or the MPK Mini IV
  holds the notes you let go of, each keyboard's pedal only that keyboard's notes. The ARP keeps
  playing the pedalled keys. A panic, a preset load or a keyboard that goes puts the pedal up.
- **CROSS MOD can take the WAVETABLE as its SRC (Story 21.14).** The wavetable is then no longer
  heard dry - it drives DEST; choosing it switches the WAVETABLE on. No format change. A host
  automation lane on SRC points at different steps now.
- **CROSS MOD has a RATIO: the SRC locked to DEST (Story 21.15).** `FREE, 1/2, 1 ... 8`; with a
  number the SRC runs at DEST's frequency times that number and its own FREQ knob is greyed. FREE
  is the default and plays as before; no format change. The module is one column wider.

### Fixed
- **The MCP bridge selftest knows the `voices` command.** The command list now lives in one file
  that both selftests check in CI.
- **The first PLUCK (SPACE) with HOLD off sounds.**
- **Layer B's ModWheel rings show layer B's wheel.** Display only.
- **PERC stays on the figure's bar when its SYNC changes while it runs.** At the figure's next step
  both start again from step 0 together.
- **Release zips no longer carry `JASS.exp` and `JASS.lib`** next to the VST3 binary - linker
  leftovers of the Windows build, not part of JASS.
- **The mouse wheel scrolls the help window.** It now scrolls anywhere on the window, not only on
  the scrollbar.

## [2026.12.3] – 2026-12-19

### Changed
- **DUAL shows a plain number, without "ct".** The help now says what the number is: cents.

### Fixed
- **The Windows download carries the VST3 plug-in again.** The Windows zips (at least since
  2026.11.0) held only JASS.exe. Linux was not affected.

## [2026.12.2] – 2026-12-18

### Added
- **Demo preset SuperSawDemo DUAL.** The SuperSawDemo made wide by OSC DUAL instead of
  Pseudo-Stereo. Kept beside the original; no F key.
- **OSC DUAL + WIDTH: one oscillator as a detuned left / right pair (Story 21.2).** Two new knobs
  on OSC 1-3, both MOD MATRIX targets; old presets sound the same. Controller knob numbers in bank
  2 shift, and DAW automation of a MOD MATRIX slot's PARAM lands on a different entry.

## [2026.12.0] – 2026-12-15

### Added
- **LOAD says when it loads into B, and what it left out (Story 21.13).** With B alone lit the
  button reads LOAD B; after a load into B a short notice in the header names the PERC beat or tempo
  that was not taken.
- **One marked module per layer (Story 22.23).** Two keyboards on two layers each keep their own
  marked module and bank; the frames are drawn in the layer colours and the bank pill carries the
  letter ('A 2/3'). `Settings.json` gains `MarkedModuleB`.
- **The marked module survives a restart.** The standalone keeps it with its layer and bank in
  `Settings.json` (`MarkedModule`).
- **A factory controller profile for the Akai MPK Mini IV (Story 22.21).** Mapped like the MiniLab 3
  where the hardware allows. New in profiles: `"device"` (ports of one device share Shift),
  `"takeover": "jump"` on `@select`, the target `@playStop`.
- **The MPK Mini IV's display shows the knob and its value; the MPK now runs in DAW mode (Story
  22.22).** JASS switches it to DAW mode itself while its DAW Port is enabled (enable both ports).
  An `MPK Mini IV.json` edited before stays as it is.
- **PERC's grid from the keyboard: a writing ring (Story 16.6).** Shift + click or a double-click on
  a step sets the ring. ENTER sets a hit, Shift + ENTER a soft one, SPACE clears, BACKSPACE steps
  back, ← / → move along the steps, ↑ / ↓ change the lane, ESC ends it.
- **PERC loads and saves its beat as a drum MIDI file: LOAD MIDI / SAVE MIDI (Story 16.5).** LOAD
  replaces the cells, LEN and SYNC; kit, lane settings, VOL and tempo stay. A note no lane plays is
  skipped and named; a file longer than 768 steps loads its first whole bars.
- **ENTER switches a step on while writing a STEP SEQ figure (Story 15.9).** The step plays again
  with its stored note; Shift + ENTER adds the accent. While the ring shows, ENTER does not toggle
  HOLD.
- **A sound's blueprint before any search: `tools/match/blueprint.py` (Story 19.5a).** Measures one
  held note of a reference; `show`, `check` and `audition` handle the blueprint an agent writes from
  it. Python outside the app.
- **Sound matching hears the attack and the motion (Story 19.4, stage 2).** New score parts
  `timbreAttack`, `motion` and `widthMotion` and a new run.json key `hold`; totals of old run.json
  files change. Runs from a single-layer preset pin LAYERS (A LVL 1, mode Single).
- **Sound matching: from a reference clip to a preset (Story 19.4).** `tools/match/jass_match.py`
  renders candidates through the control channel, compares them with a reference clip and searches a
  named set of parameters. Needs numpy and the `cma` package. No change to the app.
- **A second keyboard plays layer B: B CH (Story 22.19).** The new header combo B CH (Off, 2-9, 11;
  standalone) names the MIDI channel whose notes always play layer B; HOLD B then exists without
  SPLIT. Kept in `Settings.json` (`LayerBChannel`), not in presets.
- **Three demo presets from words.** `Warm Bite Bass`, `Glass Wave Pad` and `Bite Saw Lead`.
- **FILTER SLOPE 24 dB and DRIVE (Story 21.1).** SLOPE 24 is a 4-pole ladder low-pass; DRIVE
  saturates the signal into the filter and is a new MOD MATRIX target. Old presets sound as before.
  Controller knobs move: CUTOFF 2 → 3, RESO 3 → 4, TRACK 4 → 6.
- **Two bass samples for the SAMPLER: `Bass_E2` and `Bass_120BPM`.** Seeded into
  `%AppData%\JASS\Samples` on first run.
- **Sound from words: an agent designs a patch from a description (Story 19.2).** The MCP bridge's
  `measure` also returns timbre numbers, and a new `help` tool serves the in-app help. No C++
  changed.
- **Patterns from a description: STEP SEQ figures and PERC beats (Story 19.3).** The new helper
  `tools/patterns/jass_pattern.py` turns readable steps into the form JASS loads, checks key and
  offsets and builds variations. No C++ changed.
- **SuperSaw on OSC 1-3 (Story 21.10).** WAVE offers SuperSaw (seven saws, mono): DETUNE sets the
  spread, the new MIX knob centre against sides, VOICES is greyed. Old presets sound as before. New
  demo preset SuperSawDemo (F10 on a fresh install or after RESET).
- **ROUND on OSC 1-3 (Story 21.11): a softer, warmer wave per oscillator.** Also a MOD MATRIX
  target; 0 = off, old presets sound as before. ROUND sits after WAVE and MIX moved in front of AMP
  · PAN: controller bank 1 is WAVE .. MIX, AMP and PAN sit on bank 2.
- **OSC 1-3 show their wave, in layer A and B (Story 21.12).** A WAVE latch in the OSC header
  unfolds a second row with two periods of the wave, following the live modulation. No sound change.
- **The standalone can be driven from outside (control channel, Story 19.1).** A file
  `%AppData%\JASS\control.json` opens a local socket that sets parameters, loads presets, plays
  notes and renders to a WAV. Clients: `tools/control/jass_ctl.py`, `tools/mcp/jass_mcp.py`.
- **The MiniLab 3's display shows what the knobs do (Story 22.13).** In the DAW program: at rest the
  marked module with its layer and bank, while a knob or fader moves its caption and value.
- **The controller has its own help page (Story 22.11).** Opened by a small ? beside the controller
  selector in the header (standalone), in EN and DE.
- **Factory controller profiles update themselves (Story 22.12).** At startup a shipped profile
  replaces its AppData copy when that copy is still an unedited factory version; an edited copy is
  never touched. Standalone only.
- **The MiniLab's pad bank B runs the sequencers, and its pads light up with their state (Story
  22.7).** B1 STEP SEQ A, B2 STEP SEQ B, B3 PERC; each press moves on stopped → recording → playing
  → stopped. An edited `MiniLab 3.json` keeps bank B drumming until you delete it.
- **PERC records the pads live (Story 22.10).** The new REC latch in PERC's title bar: the pattern
  loops, every hit lands on the nearest step, each pass adds to the last. Steps store their
  strength, heard only with the new VEL switch on (default off). Standalone only.
- **The pads play the drums (Story 22.3).** Notes on the profile's new `"drumChannel"` (10) fire
  PERC's tracks, velocity sets the level, pressing a held pad harder rolls it. In a DAW channel-10
  notes now play PERC, not the synth.
- **LEN in eights, and BANK / SET / KIT from a hardware knob (Story 22.9).** An endless knob moves
  LEN to multiples of eight, with Shift by one. BANK and SET are now knob 1 in WAVETABLE and
  SAMPLER, so the other knobs move one place right.
- **PERC has eight tracks (Story 16.4).** One NOTE / AMP / PAN group for the track the new LANE knob
  selects; the grid shows four tracks at a time, two arrows switch between 1-4 and 5-8. The kit's
  level, captioned AMP until now, is called VOL. A preset with four tracks sounds as before.
- **Transport and tap tempo from the MiniLab 3's pads (Story 22.6).** Shift + Pad 5 stops
  everything, Pad 6 starts it, Pad 7 starts step recording, Pad 8 is tap tempo (DAW program only).
  Standalone only; delete an edited `MiniLab 3.json` to get the pad entries.
- **Pitch bend and mod wheel (Story 22.2).** Pitch bend bends every pitched source of a layer, range
  per layer with BEND A / BEND B in KEYBOARD; Mod Wheel is a ninth MOD MATRIX source. Both wheels
  are on screen in KEYBOARD; the hardware strips reach JASS in the standalone only.
- **Controller profiles - hardware knobs and faders move JASS (Stories 22.1 and 22.5).** A profile
  is an editable JSON file in `%AppData%\JASS\Controllers` that maps CC numbers to parameters;
  `MiniLab 3` and `Generic (GM)` ship. Standalone only.
- **The controller's knobs follow the marked module (Story 22.5).** Mark a module by a click on its
  title bar, by touching one of its controls or with knob 8: knobs 1-7 move its controls, Shift +
  knob 8 changes the bank, a press on the main encoder switches it on or off.
- **Soft takeover - a controller knob or fader never makes a value jump (Story 22.8).** New profile
  field `"takeover"`: `"encoder"`, `"scale"` (default) or `"jump"`. In an edited `MiniLab 3.json`
  from before, add `"takeover": "encoder"` to the knobs or delete the file.
- **ARP SYNC - the arpeggio on the tempo grid (Story 21.9).** The same note values as STEP SEQ; Free
  is the default, so every existing preset plays as before.
- **A STEP SEQ and an ARP in each layer - two figures at once (Story 21.8).** TARGET is gone: each
  layer's STEP SEQ and ARP play their own layer. FormatVersion 12; presets sound as before, except
  Light Duo, which played the removed BASS box.
- **LAYERS — layer B in the rack, played like a bitimbral hardware synth (Story 21.6).** Buttons A
  and B (keys 1 and 2) pick the layer you edit and hear, both lit plays and edits both; SPLIT (key
  3) puts B below the split key. A preset loads into the selected layer(s).
- **A running pattern and a Split work together (Story 21.7).** A pattern takes only the keys of its
  own layer, the other hand plays its layer live. With it the fixes from the code review of the
  layer rebuild (hanging keys, preset loads into B, resets in A+B).
- **Init has a layer B that sounds — a punchy saw bass under A's bright saw stack.** Existing
  presets load exactly as before.
- **A preset without a layer B keeps your B, also with A and B lit.**
- **Layer B — JASS becomes bitimbral.** A second complete patch with 8 more voices, layered or split
  (split point C3 by default). Presets add `Layers` and `LayerB`; existing presets and DAW projects
  load as before. The DAW parameter list grows from 254 to 456 entries, B's after all of A's.
- **A GLOBAL switch on every LFO, and rates down to a 200 s period (Story 20.1).** GLOBAL: one phase
  for all voices, never retriggered; RATE goes down to 0.005 Hz. Old presets are untouched. A DAW
  automation lane on RATE shifts: 50 % used to mean 10 Hz and now means 2 Hz.

### Changed
- **STEP SEQ's writing ring jumps back to step 1 after LEN instead of ending.** It runs on until
  ESC.
- **Keyboards are told apart by their MIDI input, set up once: KEYS (Story 22.20).** The header's
  profile and B CH combos are gone; KEYS in the standalone title bar gives each MIDI input a profile
  and a layer. A hand-picked profile or a B CH keyboard must be set once again in KEYS.
- **HOLD replaces the auto-play drone (Story 22.14).** The standalone no longer plays a C4 by
  itself; HOLD in the KEYBOARD title bar holds a note while it is on. Off at every start, not saved
  in presets, standalone only.
- **HOLD per side of a split keyboard (Story 22.18).** With SPLIT on, HOLD B sits at the left end of
  the keys and HOLD A at the right; Enter switches HOLD B, Shift+Enter HOLD A.
- **Enter switches HOLD (Story 22.17).** Standalone, while KEYBOARD is shown and on.
- **HOLD holds the notes you played (Stories 22.15, 22.16).** Chords too; switched on without a key
  it plays the last chord or key played, C4 only before any.
- **Presets are grouped by layer (FormatVersion 11).** `Instrument`, `LayerA` and `LayerB`. Older
  files are converted on first use, with a copy in `PresetsBackup`; an older JASS opening a v11 file
  falls back to Init.
- **A module's ↺ goes back to the loaded preset; Shift + ↺ to the factory values (Story 7.6).** The
  OSC FREQ knobs now return to the preset's value on a double-click too.
- **The patch runs in its own engine, and idle voices no longer cost a parameter update (Story
  21.4).** No sound change.
- **The app icon wears JASS's own colours.**

### Fixed
- **A held SPACE no longer runs past the end of writing.** It no longer stops the latched figure or
  plucks the KARPLUS string once the ring has ended.
- **The arrow keys keep working after a click on a module's title-bar button.**
- **An OSC's FREQ knob moves only when its layer plays.**
- **No more minute of low rumble after a preset load or an agent session.** A kit change now stops
  PERC's ringing hits first. The control channel gained `voices`.
- **Title-bar switches show when they are on.** HOLD in KEYBOARD, STOP / REC in PERC.
- **JUCE 9.0.5 → 9.0.7.** Mostly hardening against malformed audio and image files and invalid input
  from VST3 hosts.
- **The controller knob numbers no longer hide the control names.**
- **The MCP bridge takes 1.0 as a number.**
- **The title strip says when an agent is connected.** `· agent` while a client is connected to the
  control channel, `· agent · session` while it has taken over the sound.
- **MOD MATRIX PARAM no longer shows '-' on a live routing.**
- **The MCP bridge sets a choice by the number it shows.** `param_set filterSlope 24` now means the
  choice "24".
- **A `render` holds only its own notes.** The HOLD drone steps aside (reported as `droneFadedS`)
  and comes back when the render ends.
- **`module.enable` knows `lfo1`.**
- **The DISTORTION help warns about the level.**
- **Loading a preset releases PERC's STOP.** The loaded pattern starts on step 1.
- **A figure running in layer B runs on when a single-layer preset loads.**
- **Octave keys move the figure of the layer you edit.** Both figures only with A+B lit.
- **RANDOM leaves both STEP SEQ switches alone.**
- **A two-layer preset brings what it needs.** Unless B alone is lit, it loads whole - both layers,
  its split and its A / B selection. A single-layer preset still loads into A and keeps your B.
- **Switching STEP SEQ off and on again leaves step entry for sure.**
- **A+B shows the module that plays.** The frame of the layer the module is on in (A when both are).
- **Zone on/off across views, and the master-bus rings.** A zone switched off in one view and on in
  another restores each layer's own modules; the master-bus rings show both layers' modulation.
- **The MOD MATRIX ring follows a per-key One-Shot LFO.**
- **PERC no longer stays silent after loading several presets quickly.**
- **JUCE 9.0.2 → 9.0.5.** Windows MIDI fixes for devices that are unplugged and plugged back,
  Direct2D drawing fixes, hardening against malformed WAV, AIFF, XML, JSON and ValueTree data.
- **The MOD MATRIX's MOD list is sorted again.** Off, then the modules A to Z; nothing stored
  changes.
- **The in-app help says what the app does again.** The MOD MATRIX page is back to clean UTF-8; the
  STEP SEQ and PERC pages now say 768 steps on sixteen pages of 48.

## [2026.11.0] – 2026-11-04

### Fixed
- **A new JASS on a DAW track sounds right away.** A fresh instance in a host now starts with the
  Init patch instead of the raw parameter defaults (OSC 1..3 off).
- **In a DAW, JASS plays at its standalone level.** The host gain is now a fixed pad of 0.5, VOL's
  default. Existing DAW projects play 6 dB quieter than before; VOL itself stays dead in a host.

## [2026.10.4] – 2026-10-25

### Fixed
- **A JASS track no longer falls asleep in Bitwig.** JASS reports an infinite tail, so a PERC track
  that gets no notes is not suspended.
- **In a DAW, SPACE reaches the host and the editor keeps its hands off the engine.** SPACE is
  passed through, except while a figure is being written, where it stays a rest. The editor no
  longer writes enable parameters in a host: "hidden means silent" is now standalone-only.
- **Two JASS instances in one DAW no longer cross wires.** Kits, patterns, the latched root and
  preset loads stay with the instance they belong to.
- **A plugin window opened by the host shows the restored rack.**
- **A short note latches the figure too.** A note whose note-off falls into the same block as its
  note-on now starts the STEP SEQ.
- **A DAW project finds its drum kit and sample set by name.** Projects saved before this carry no
  names and keep the old behaviour until re-saved.

### Changed
- **In a DAW the sequencers follow the host's clock (Story 18.6, AD-13).** STEP SEQ and PERC follow
  the host's position and tempo; STOP pauses, PLAY continues, a clip note entering from silence
  starts the figure at step 0. The standalone is unchanged.

## [2026.10.3] – 2026-10-19

### Fixed
- **A first start is the Init patch.** Without a LiveState the standalone runs the header RESET and
  starts from the default rack.
- **STEP SEQ's reset arms recording only while the module is on.** An off module's reset just
  empties the figure, so the first key after the header RESET sounds the Init patch.
- **No auto-play drone in a DAW.** The standalone keeps the drone.

## [2026.10.2] – 2026-10-11

### Added
- **JASS carries an icon and its identity.** The standalone and the VST3 embed an icon and the usual
  file properties (vendor, licence, URL, version). The vendor string a host groups by changes from
  "JASSProject"; the plugin codes are unchanged, so projects keep recognising JASS.
- **STOP latch in the PERC title bar.** Held, the drum pattern stands still while a grid click still
  sounds its lane; releasing it starts the pattern on step 1, and a running STEP SEQ figure
  re-enters with it. Not saved with the patch.
- **The GATE row previews the length.** Releasing a step's gate knob sounds the step once for
  exactly that gate. The gate row has no double-click reset, and TIE and SLIDE are now bands of five
  knob positions each above 100 %, reachable without Shift. Stored values are unchanged.

### Changed
- **In a DAW the MASTER module is off and locked (VST3).** Mute, level and tempo belong to the host;
  the MasterVol/MasterTempo modulation targets do nothing there. Stored values are untouched and the
  standalone is unchanged. A quiet patch arrives at full level in the host.
- **The DAW's parameter list is grouped by module, readable, and no longer offers a lane for every
  sequencer cell (VST3).** Names read `FILTER Cutoff` or `MOD MATRIX Slot 3 SRC`. Parameter ids are
  unchanged, so earlier projects keep loading.
- **No more "MIDI CC" parameters in the DAW (VST3).** Nothing JASS reacts to has changed.
- **The PERC grid is no longer a set of parameters (AD-14, Story 18.5 stage 1).** Presets, the
  LiveState and earlier DAW projects keep their grid. RANDOM leaves the drum pattern alone, and the
  PERC module's own reset now empties the grid as well as its knobs.
- **The STEP SEQ figure is no longer a set of parameters either (AD-14, Story 18.5 stage 2).** A DAW
  now sees about 150 parameters instead of some 4000. Presets and earlier DAW projects keep their
  figure; RANDOM leaves it alone, the module reset empties it.
- **The DAW's module folders are sorted like the rack.** Rack-zone order, alphabetically within a
  zone; projects keep loading. The order of the parameters inside a folder is the host's.

## [2026.10.1] – 2026-10-03

### Changed
- **`RackLayout.json` is grouped by zone, one module per line.** A preset's `RackLayout` field has
  the same shape. The old flat list still loads; a file in the old shape is rewritten grouped on the
  next start.

### Fixed
- **STEP SEQ help no longer says it "replaces" the ARPEGGIATOR.** Only one of the two can run;
  switching one on switches the other off.

## [2026.10.0] – 2026-10-02

### Added
- **GRAIN — granular synthesis on the SAMPLER's material (story 17.1).** A new generator plays the
  SAMPLER's SET as a cloud of grains (POS / SPRAY, SIZE, DENS, PITCH, QUANT). Hidden by default; old
  presets load bit-identical. Ships as the `Grain Cloud` preset on F9.
- **GRAIN · KEY — pitch-synchronous mode (story 17.2).** With KEY on, one grain fires per period of
  the played note, so the sample's own formants stay where they are; DENS is ignored, PITCH and
  QUANT shift the formant. Off by default. GRAIN's header names the SET it plays.
- **SAMPLER loads MP3.** LOAD, FOLDER sets and `.sfz` regions accept `.mp3`. An MP3 loop point is
  not seamless; keep loops on WAV, AIFF or FLAC.

### Changed
- **Loading a preset shows exactly the patch.** Modules the preset leaves switched off are hidden on
  load; MASTER BUS, the KEYBOARD and the displays stay as they are, and the MODULES menu brings any
  module back. Start-up is untouched.
- **RESET in the header is every module's own ↺ pressed at once — and nothing else.** It resets
  content and no longer the rack layout; Init now also switches the MOD MATRIX off. The MODULES
  menu's reset and the zone ↺ own the layout.
- **The default rack is a file, not code: `%AppData%\JASS\RackLayout.json`.** "Reset layout" and the
  zone ↺ restore it; the new **Save as default** button in the MODULES panel rewrites it. The
  shipped default shows only the modules the header RESET switches on.
- **JUCE 9.0.0 → 9.0.2.** WAV files with a missing final pad byte load again.

### Fixed
- **A module the preset does not know stayed on screen.** A preset's layout now starts from the
  factory layout, so such a module falls back to its default.
- **The SAMPLER's LOAD / FOLDER and WAVETABLE's LOAD WAV dialogs reopen where they last picked.**
  The folder is remembered in a new `Settings.json`; preset dialogs are unchanged.
- **Sampler PAN as a matrix target only worked while another PAN target was active.**
- **GRAIN, after the code review of the GRAIN line (2026-09-24).** Each voice has its own random
  stream, grains in flight finish instead of being cut, the cloud follows GLIDE and SLIDE, KEY is in
  tune over the full keyboard, and turning DENS up acts at once.

## [2026.09.1] – 2026-09-21

### Added
- **Filter keytracking (TRACK, 0–100 %).** The cutoff follows the played pitch, referenced to C4. 0
  = off, so old presets and the default patch are unchanged.

## [2026.09.0] – 2026-09-02

### Added
- **STEP SEQ and PERC hold up to 768 steps, shown as sixteen 48-step pages (story 16.3).** **< / >**
  page through the pattern, **FOLLOW** flips the view with the playhead. Old presets load
  bit-identically; VST3 automation of LEN from older sessions remaps.
- **Long figures stay navigable, in the file and in the rack.** Every saved step leads with its
  running index (`"Step": 137`), and the STEP SEQ header shows a live "137/384" read-out while the
  figure runs.

### Changed
- **A fresh STEP SEQ figure is an empty grid, not 48 cells on the root.** A step now defaults to a
  rest; existing presets are unaffected.
- **The LEN knobs move in steps of 8; Shift keeps single steps.**
- **Presets store only the steps a figure uses.** MOD MATRIX slots on "Off" stay out of the file too
  (the active routings compact upward on reload). No format change; old and new files load alike.

## [2026.08.13] – 2026-08-31

### Changed
- **JASS is licensed under the AGPLv3 now** (was GPLv3), as JUCE 9's free tier is.

## [2026.08.12] – 2026-08-31

### Added
- **STEP SEQ shows where the figure ends.** A red line after step LEN; it moves live with the LEN
  knob.
- **PERC carries 48 steps now too (story 16.2).** The module takes W24; old presets load
  bit-identically.
- **STEP SEQ carries 48 steps now (story 16.2).** The module grows from 20 to 28 rack columns, two
  rows of 24 step knobs; old presets load bit-identically.
- **The ADSR curve folds away — and starts folded (story 16.2).** A CURVE latch in the module's
  title bar shows or hides the envelope display. The fold is view state, never part of a preset.

## [2026.08.11] – 2026-08-30

### Added
- **PERC steps copy with one click.** **COPY** stamps a source step (all four rows) onto every
  further step clicked; **x2** appends the pattern behind itself and doubles LEN.

## [2026.08.10] – 2026-08-30

### Added
- **STEP SEQ loads and saves MIDI now (story 15.8).** **LOAD MIDI / SAVE MIDI** in the module's
  title bar: a `.mid` becomes the figure, with accents and gate lengths up to TIE and SLIDE; SAVE
  MIDI writes one cycle. A pitch-changing TIE reimports as SLIDE.

## [2026.08.9] – 2026-08-29

### Added
- **Presets store the drum pattern and the mod routings as structures now (FormatVersion 9).** PERC
  writes `"Lanes"`, MOD MATRIX writes `"Slots"`. Values are untouched and every older file still
  loads.
- **Preset files write every field now, defaults included (FormatVersion 10).** Loading still
  accepts omissions.
- **Los Niños has its drums now — and a kit of its own.** Kick and backbeat are synthesized and ship
  in a new seeded kit, **LosNinosDrums**. A kit can now seed FLAC.
- **Every step has a length now — up to TIE and SLIDE (story 15.7).** The new GATE button in STEP
  SEQ's header flips the step knobs to the step's gate: 5–100 %, then **TIE** and **SLIDE**. Default
  100 %, so existing presets sound bit-identical.
- **STEP SEQ has an accent row (story 15.2).** The corner switch of every step cycles off → on →
  **accented**; the new ACCENT knob sets how much louder and brighter an accented step plays. A MIDI
  keyboard plays touch-sensitively as far as ACCENT is turned up.
- **Presets store the figure as music now (FormatVersion 7).** Steps are written as note objects
  with the absolute MIDI note. Older presets keep loading and are auto-migrated with a backup.
- **Los Niños plays the real figure now.** All 24 sixteenths sound, the loud class accented. Los
  Niños and DAF Beat are re-saved in the v7 format; DAF Beat's figure is unchanged.
- **The write cursor can move backwards now: ← / → navigate, BACKSPACE takes back the last note.**
  BACKSPACE switches the step off but keeps its pitch. The keys are only claimed while the ring is
  showing.

### Fixed
- **Format upgrades no longer rotate the MOD MATRIX targets.** The seeded demo presets in AppData
  were restored (DAF Beat, Chaos Melody, Matrix Showcase, Helikopter).
- **A rest's pitch knob is editable again.** The knob only dims: a rest's note can be dialled in and
  auditioned while the step stays silent.
- **The step switch is easier to hit.** Its clickable area is roughly doubled.
- **Double-clicking a knob now returns it to the loaded preset's value** instead of the factory
  default. On an unsaved working state a double-click does nothing.
- **Step preview, entry and the note boxes follow the root that actually sounds.** The latched root
  while a figure runs, otherwise the keyboard's current C as before.
- **Loading a preset now lands it exactly as saved — every time, on the first try.**
- **Loading a preset silences the previous patch's voices.** The auto-play drone only re-arms when
  the instrument is otherwise silent.

## [2026.08.8] – 2026-08-23

### Added
- **New demo preset "Los Ninos" (F12).** Liaisons Dangereuses' "Los Niños del Parque": a 24-step
  bass figure running polymetrically over the 4/4 drums, 114 BPM.
- **The KEYBOARD help names the range.** 88 keys, A0–C8; MIDI input is not limited by the visible
  range.
- **QUANT — a per-row scale mask in the MOD MATRIX.** Snaps a row's pitch contribution to a scale
  (Chromatic / Major / Minor / Pentatonic). Off by default; existing presets are untouched. The
  MOD MATRIX takes the full rack width.
- **CHAOS — a Lorenz attractor as a modulation source.** Two matrix sources, **Chaos X** and
  **Chaos Y**, ride the same orbit; one free-running attractor drives all voices, RATE sets how
  fast it turns.
- **Two new LFO shapes: S&H and One-Shot.** S&H holds a new random level each cycle (per voice,
  in time with SYNC); One-Shot runs a single sweep per note and then holds. A One-Shot's
  modulation ring stays dark at idle.
- **DELETE — presets can finally be deleted from the app.** The button next to SAVE and LOAD asks
  once and moves the file to the recycle bin; an F-key pointing at the preset is cleared.
- **Self-FM (FB) reaches the WAVETABLE and SUB generators.** Both knobs are mod-matrix targets
  (`WT FB`, `Sub FB`) and default to 0; existing presets are untouched.

### Fixed
- **Saved presets write clean numbers again.** A knob set to 0.6 is saved as "0.6", not
  0.599999964237213; every value stays bit-identical.
- **Figure-writing mode now has real exits: ESC ends it, and loading a preset clears it.**
- **Loading a preset no longer arms the STEP SEQ write cursor.**
- **The WAVETABLE BANK picker actually picks the bank now.** Choosing any built-in except Basic
  played *Spectral*. Also: an F-key whose preset file was renamed or deleted now says what
  happened and removes the assignment.
- **A loaded sequencer patch now always enters on the drums' downbeat.** A loaded latch restarts
  the figure at step 0, quantised to the pattern's next bar.

### Added
- **The keyboard names the key under the mouse.** A fixed readout in the keyboard's top-right
  corner shows the hovered key as name and MIDI number ("A3 · 57").
- **PERC's NOTE knob shows the MIDI number beside the instrument** ("Kick · 36"). The stored value
  is unchanged.
- **Hovering a named read-out shows its full text — and tooltips work at all now.** STEP SEQ boxes
  add the MIDI number to their note name ("E1 · 40"), and the module ↺/ⓘ button hints appear.
- **SAMPLER ROOT reads as a key, not a number.** "C4" instead of "60", the hover adds the MIDI
  number. The stored value is unchanged; typing a number still works.

### Changed
- **AMP and PAN sit together now, at the end of every generator.** Layout only: no parameter,
  preset or routing changes.
- **Every level knob is called AMP now — on the knob, in the matrix, and in the preset.** SUB and
  SAMPLER said LEVEL; the preset fields follow (`Sub.Amp`, `Sampler.Amp`, `Perc.Amp1..4`). Old
  presets keep loading, and mod-matrix routings keep their slots.
- **STEP SEQ shows notes, not offsets.** A step's value box shows the pitch by name (E1, C3 …)
  over the keyboard's current C; the stored value is still the offset.
- **RANDOM draws from the new material too.** S&H/One-Shot waves, Chaos X/Y routings (which
  auto-enable CHAOS) and QUANT scales; random patches will feel different than before.
- **Self-FM is damped DX-style (all oscillators).** High FB values stay a playable growl instead
  of a hiss; low and mid settings are essentially unchanged.

## [2026.08.7] – 2026-08-12

### Added
- **Choke groups: a closed hi-hat now silences the open one.** The SFZ opcodes `group=` and
  `off_by=` are read; the choke fades over a few milliseconds and acts across voices and PERC's
  four tracks. A kit that uses neither opcode behaves as before.
- **The STEP SEQ latches: the first key starts it, and it keeps running.** A new key moves the
  figure to that root, the Up / Down octave keys shift it, SPACE or switching the module off
  stops it. The on-screen keyboard shows the note the pattern is playing.
- **STEP SEQ shows the step it is playing**: a lit dot on the step's own number, apart from the
  write cursor's ring.
- **A patch can be saved while its figure is running, and comes back running.** New preset field
  `StepSeq.LatchRoot`; a preset without it loads silent, as before.
- **Write a STEP SEQ figure by playing it.** The module's **Reset** button empties the pattern and
  starts writing at step 1: every key you play is written to the ringed step, **SPACE** leaves a
  rest, a click on a step knob puts the ring there. Writing stops after LEN steps.
- **PERC — four percussion tracks on a 32-step grid**, with their own kit, their own clock and an
  AMP and PAN per track, played dry into the master bus. Left click sets and sounds a step, right
  click clears one; KIT offers only mapped sets. A STEP SEQ figure enters on the drum pattern's start.
- **Demo preset `DAF Beat`** on F11 — the `DAF Bass` patch with the drums underneath it. Needs the
  free SamsSonor kit in `%AppData%\JASS\Samples`; the preset restores it by name.
- **A STEP SEQ step sounds while you edit it.** Turning or clicking a step's knob plays it, and so
  does switching a rest back on; the reference pitch is the computer keyboard's current C.
- **STEP SEQ — a 32-step note sequencer** (two rows of sixteen). Hold a key and the figure plays,
  transposed by that key: per step a semitone offset and a switch, one GATE for the pattern, step
  length as a note division or a free rate. It and the ARPEGGIATOR exclude each other; hidden by default.
- **SFZ `#define` macros are understood.** Kits like SamsSonor now load straight from their own
  `.sfz`.
- **Generated SFZ sources no longer break a load.** Regions with `*silence` or a built-in waveform
  as their sample are skipped.
- **Free-running knobs grey out while tempo-synced.** With SYNC on a note division the
  DSP ignores the LFO/STEP SEQ RATE and the DELAY TIME entirely, so those knobs now dim
  the way any other inactive control does instead of sitting there looking live.
- **Demo preset `Drum Pattern`** on F10 — the sequencer driving a drum map: the step offsets pick
  the instrument. Needs the free SamsSonor kit in `%AppData%\JASS\Samples`.
- **Demo preset `DAF Bass`** on F9 for fresh installs — a 16-step figure on a sawtooth through a
  resonant lowpass swept by a tempo-synced LFO. Hold a low B and it plays.

### Changed
- **`DAF Bass` (F9) and `Drum Pattern` (F10) are retired.** `DAF Beat` on F11 replaces both; F9 and
  F10 are free for your own patches, existing bank assignments are untouched. `DAF Beat` also
  drives its kit at **full AMP**.
- **One knob size for the whole rack, and modules built around it.** Every rotary is 40 px.
  **MOD MATRIX, STEP SEQ, PERC and ADSR are 207 px high instead of 238**, and MOD MATRIX shows
  narrow bands between its four routing slots.
- **STEP SEQ and PERC start visible.**
- **A knob now fills the cell it sits in.** MOD MATRIX's AMT grows from 46 to 65 px, STEP SEQ and
  PERC knobs reach 53 px; no module changes its footprint.
- **The mouse wheel counts in single steps on a discrete knob.** Up to 48 positions (a STEP SEQ
  step) one notch moves one unit; longer integer ranges (SAMPLER ROOT) keep the proportional feel.
- **Builds target AVX** (`/arch:AVX`, `-mavx`) instead of the SSE2 default. A CPU older than 2011
  (Sandy Bridge / Bulldozer) will no longer run JASS.
- **`Drum Pattern` plays at a sensible level.**

### Fixed
- **PERC's playhead marked the wrong step.** It ran a whole cell ahead of the beat; both
  sequencers now mark the step that is actually sounding.
- **Hiding the scope or the spectrum actually gives their height back.** The two VISUALIZATION
  modules are visual-only now, and no preset reveals them again.
- **The MODULES panel no longer disappears when you leave JASS.** It closes on a click outside, on
  ESC, or on the MODULES button.
- **The window fits the screen it is actually on.** Fit scale and budget line measure the display
  under the window; dragging JASS onto another monitor re-fits it.
- **The budget line names the display it measured**, on a second row — usable area and scaling.
  The over-budget warning moved there too.
- **No more mojibake in the English budget line.**
- **Kunstkopf stopped stumbling on busy patches.** Silent generators are no longer convolved; the
  output is bit-identical.

## [2026.08.6] – 2026-08-10

### Changed
- **The rack got wider instead of smaller, and only pays for the modules it shows.** The grid is
  30 columns at 1920 px (was 24 at 1520), the fit scale never renders smaller than 1:1 physical
  pixels, and hiding a module gives its height back. Switching presets still never moves the window.
- **Seven modules start hidden**: SUB, CROSS MOD, GLIDE, PITCH ENV, BITCRUSH, FORMANT and PHASER.
  A preset that switches one on reveals it; the MODULES panel shows them and now states what the
  current selection costs in rack height.
- **One width for every combo box.** Combos are capped and centred the way every knob is.
- **Three modules resized to fit their contents.** The LFOs are one column narrower, MOD MATRIX
  spans 28 columns, and the SAMPLER's SET combo gave up its extra width (the full name still shows
  in the drop-down).

## [2026.08.5] – 2026-08-09

### Fixed
- **Shifting the computer-keyboard octave no longer interrupts playing.** Held keys follow the
  shift and keep playing, and no octave leaves dead keys behind.

### Changed
- **MOD MATRIX AMT steps in 0.001 instead of 0.01.** Stored values are unaffected; the read-out
  gains a decimal.
- **Documentation caught up with epic 12** — `ARCHITECTURE.md`, `DEVELOPER_GUIDE.md` and README
  (background sample loading, store caps, a sampler preset has to carry its own `Release`).

## [2026.08.4] – 2026-08-08

### Added
- **Preset `GrandPiano` on F8** — SAMPLER with the SplendidPiano set and nothing else in the
  signal path, output in Stereo-Pan.

### Changed
- **Samples load in the background** (Story 12.6). Startup with a piano patch: 10 s → 0.6 s. For a
  few seconds after launch the sampler is silent while its set loads.
- **The SAMPLER's REL knob dims for instruments that govern their own release** and then shows the
  release time actually being played.

## [2026.08.3] – 2026-08-07

Collects everything released as v2026.08.0 – v2026.08.3 (the automated
per-merge releases; the CHANGELOG is promoted in the release PR, not along
the way).

### Changed
- **Help text for the on-screen KEYBOARD** now explains why some three-note chords do not sound on
  the computer keyboard (key matrix); shifting the octave or a MIDI keyboard helps.
- **JUCE 8.0.14 → 9.0.0.**

### Fixed
- **Help text was too small to read, and long texts were cut off.** The panel draws at true pixel
  size, gets up to 760 px wide for a long text and scrolls if it still exceeds the window.
- **The window changed size on every preset change.** Window width and module size are constant
  for the session now; only the height follows the visible content.
- **Stereo samples comb-filtered in the Stereo-Pan output mode** ("metallic" tone on some piano
  keys). A stereo recording now renders hard L/R there and PAN acts as balance; Binaural and
  Kunstkopf are unchanged.

### Added
- **SAMPLER velocity layers** (Story 12.5) — `lovel`/`hivel` regions of an `.sfz` pick the layer by
  key velocity, gain follows `amp_veltrack`; new opcodes `volume=` and `tune=`. Bounds raised to
  60 min of audio per set and a 4 GiB global sample budget.
- **Downloadable grand-piano packs** — `JASS-SplendidPiano.zip` (Public Domain) and
  `JASS-SalamanderPiano.zip` (CC BY 3.0) as assets of the `piano-pack-v1` release; unzip into
  `%AppData%\JASS\Samples\`.
- **SAMPLER SET menu shows long set names in full** — the SET combo is wider now.
- **Picking a multisample set sets the SAMPLER up as an instrument** (user gesture only, not on a
  preset load): MODE One-Shot, STRETCH off, REL ~2 s; when the SAMPLER is the sole active
  generator also ENVELOPE off and output mode Stereo-Pan.
- **SAMPLER release envelope** (Story 12.4) — released notes fade with the zone's `ampeg_release`
  or the new **REL** knob (0 = off, the default; old presets are unaffected). Works with the
  ENVELOPE module off.
- **SAMPLER multisampling** (Story 12.2) — a folder of files named `<anything>_<note>` loads as ONE
  set spread across the keyboard; LOAD also imports a minimal **`.sfz`** subset. ROOT is dimmed
  for multisample sets; sets live in `%AppData%\JASS\Samples\<SetName>\`.
- **SAMPLER load errors now name the file and the reason** (e.g. which file of a
  set is unreadable) instead of a generic limits message.
- **SAMPLER reads FLAC** (LOAD, folders, .sfz references, preload). Per-set audio cap raised
  5 → 15 minutes; overlapping velocity layers in an .sfz keep the LOUDEST layer.
- **Two shipped multisample example sets** (seeded to `%AppData%\JASS\Samples`): **EPiano** and
  **Organ** (mapped by the commented example `Organ.sfz`).
- **`tools/get_iowa_piano.py`** — builds an optional real-piano multisample set
  (University of Iowa Steinway recordings, free without restrictions) with one
  command; README documents it plus the manual route to the Splendid Grand.
- **SAMPLER STRETCH mode** (Story 12.3) — the key sets only the pitch, SPEED only the tempo, so
  loops keep their rhythm on every key. Off by default; existing presets are unchanged.
- **Developer documentation** — `docs/ARCHITECTURE.md`, `docs/MODULE_SYSTEM.md` and
  `docs/DEVELOPER_GUIDE.md`, linked from the README.

### Changed
- **SAMPLER STRETCH toggle** moved next to MODE and now renders like every other
  control (name caption above, checkbox below) — the button-side label was
  unreadable between the knobs.
- **SAMPLER shared loop clock runs only while voices are sounding** — the first note after a pause
  always plays the sample's attack; overlapping loop notes stay beat-locked.
- `docs/JASS_Preset_Format.md` updated to the current FormatVersion 6 (was
  stale at v4) with the full v3→v6 version history.

### Fixed
- **`Samples/Talkbox.wav` was MS-ADPCM-compressed** — JUCE cannot decode that,
  so the shipped sample had never actually loaded (silently skipped since its
  introduction). Re-encoded as 16-bit PCM; it now appears in the SET list.
- **Rejected folder/`.sfz` imports no longer leave a dead copy** in
  `%AppData%\JASS\Samples` (imports now validate before copying — a leftover
  folder would have silently failed at every startup preload).

### Removed
- `docs/Modul_Architektur_Konzept.md` — the 2026-07-18 design draft is
  superseded by `docs/MODULE_SYSTEM.md`, which documents the *implemented*
  state (the draft's `legacyKey`/array-persistence proposals were never built).

## [2026.07.15] – 2026-07-30

Collects everything released as v2026.07.1 – v2026.07.15 (the automated per-merge
releases since 2026.07.0; the CHANGELOG had not been promoted along the way).

### Changed
- **README** — SAMPLER moved under *Sound sources*; new *Input devices* section
  (on-screen keyboard + MIDI keyboard/controller).
- **Local dev builds** now default to CalVer `2026.7.15` (header display); release
  builds keep getting their exact per-merge CalVer from CI.

### Added
- **SAMPLER module** (Story 12.1) — play your own recordings (WAV/AIFF, ≤60 s, up to 32 loaded)
  through the whole JASS chain: ROOT/START/END, modes One-Shot / Loop / Reverse / Rev-Loop, SPEED
  0.25×–4×, stereo files stay stereo. Presets find the sample **by name**; FormatVersion stays 6.
- **MOD MATRIX: slot LEDs moved** — each routing strand's green activity dot now sits
  directly before its AMT knob (was at the strand's left edge).
- **Stereo displays, final-output tap** — OSCILLOSCOPE and SPECTRUM show the **true final
  output**; the scope draws **L and R side by side**, the spectrum overlays **two coloured
  curves**. Effectively-mono signals collapse to a single plot/curve.
- **Kunstkopf externalization: ROOM knob** (STEREO module, Story 10.4) — an early-reflection stage
  on the bus, active only in Kunstkopf mode, as a **5-detent room macro**. RANDOM now leaves the
  output MODE and ROOM untouched; FormatVersion stays 6.
- **Spatialization / STEREO output modes** — a per-generator **PAN** feeds five output modes:
  **Mono**, **Pseudo-Stereo** (still default), **Stereo-Pan**, **Binaural** and **Kunstkopf
  (HRTF)** (headphones only). PAN is a mod-matrix target; old presets load unchanged.
- **MOD MATRIX destination = MODULE → PARAM** — the DEST is chosen in two steps (a **MOD** combo,
  then a **PARAM** combo), both sorted A→Z. PARAM labels match the target module's own knobs
  (e.g. "Pitch" → OSC · **FREQ**).
- **Per-oscillator modulation** — FREQ / AMP / DETUNE / FB / VOICES can target a SINGLE
  oscillator (OSC 1/2/3) instead of all at once; "Alle OSC" keeps the classic global
  behaviour. A per-OSC routing auto-enables just that oscillator and lights only its ring.
- **Full per-module target coverage** — essentially every continuous knob is now a matrix
  destination, each with its own live ring.
- **MOD MATRIX grown to 8 routing slots** (was 6), full-width layout.
- **PHASER added as a matrix destination** (RATE · DEPTH · FB · MIX) — the last effect
  module that was missing from full coverage; auto-enables + rings like the others.
- **FREQ modulation clamped** to ±4 octaves (OSC/Alle-OSC/WAVETABLE) so stacked slots
  can't drive the pitch into absurd, aliased territory.
- Preset **FormatVersion 6** with automatic migration (`.jass` files): the legacy single
  "Target" per slot converts to MODULE + PARAM (global Pitch/Amp/Detune → "Alle OSC"), and
  the A→Z reorder remaps the persisted PARAM index. Older presets are backed up before upgrade.
- **Modulation-matrix target expansion** — 8 new per-voice destinations: Delay Time,
  Delay Mix, Reverb Mix, Chorus Depth, Dist Drive, Bitcrush, Sub Level, Detune. Each
  shows a live modulation ring and (except Detune) auto-enables its module when routed.
- **Single-source target catalog** (`Source/DSP/ModTargets.h`, X-macro) — the enum,
  persist strings, DEST labels and enable-map are generated from one table.
- **Demo preset "FX Motion"** — 4 LFOs breathing delay/reverb/chorus/detune.

### Changed
- **Kunstkopf (HRTF) no longer colours the sound.** Pan centre is transparent now; the
  localisation cues are kept.
- **All five output modes are now level-matched**, so switching modes changes the image and not the
  loudness (Kunstkopf was 4.6 dB quiet, Binaural 3 dB hot).
- **STEREO WIDTH/TIME are greyed out outside Pseudo-Stereo**, and the seven per-generator **PAN**
  knobs are greyed out in Mono and Pseudo-Stereo.
- STEREO help (EN+DE) now states what distinguishes the modes, and that with every generator
  centred Binaural and Kunstkopf are identical.
- **DELAY** and **LFO** control order aligned to the module-wide convention
  (selector combos first, then knobs): DELAY = SYNC·TIME·FB·MIX, LFO = WAVE·SYNC·RATE·DEPTH.
- Zone help (EN+DE) explains the Modulation-vs-Processing distinction (audio vs. control).
- **CI release pipeline** (`.github/workflows/release.yml`): every merge to `main` builds
  **Windows + Linux** artifacts (Standalone + VST3) and publishes them to a GitHub release;
  **Download** link in the README.
- **Versioned no-direct-push hook** (`.githooks/pre-push`) with `git config core.hooksPath .githooks`.

## [2026.07.0] – 2026-07-20

First versioned release. Summarises the project's notable state up to this point.

### Added
- **19″ rack UI** — every module (sources, modulation, processing, visualization,
  keyboard) rendered from declarative descriptors in zones, with per-module and
  per-zone **enable / reset / info** (context help, EN/DE).
- **Rack customization** — show/hide and reorder modules by drag & drop; the layout
  is persisted in the preset and resettable to the factory arrangement.
- **Modulation matrix** — 6 slots, free source→target routing with amount; routing
  auto-enables the source and the target module.
- **4 LFOs** with tempo sync; **cross-mod** (additive / ring / FM between selectable
  sources); **self-FM** feedback per oscillator; **pitch envelope**; **poly glide**;
  **arpeggiator**.
- **Effects & processing** — biquad filter, formant filter, distortion, wavefolder,
  bitcrusher, compressor, phaser/flanger, delay (tempo-synced), chorus, reverb,
  pseudo-stereo master stage.
- **Wavetable oscillator** — 6 built-in banks plus example WAVs (embedded, seeded on
  first run), position morph, WAV import.
- **3D spinning JASS logo** in the header (toggle via right-click).
- **App version (CalVer)** shown in the header subtitle and in the right-click title
  info menu (alongside the loaded preset's format version).
- **CHANGELOG.md** (this file).

### Changed
- **Module-spec architecture** — "one module = one place": each module declares its
  parameters and rack layout in `Source/Modules/<Name>Specs.h`; APVTS params and rack
  descriptors are generated from those specs.
- **Preset format** moved to a **nested, per-module JSON** layout (`FormatVersion 4`),
  extension `.jass`, under `%AppData%\JASS`. A one-time migration copies an existing
  legacy `%AppData%\Synthy` folder on first run.
- **RANDOM** now includes the modulation matrix (unique targets, tamed frequency/filter
  ranges) and leaves the whole Master Bus untouched.

### Fixed
- Preset migration bugs from the format rework (a migrated modulation slot left muted;
  a cross-mod auto-enable turning a patch into noise).
- Preset **migration is now dependable**: loading an older-format preset via the LOAD
  dialog backs up the original to `PresetsBackup/` and upgrades it in place; a corrupt
  or non-JASS file now **fails with a visible message** instead of resetting to defaults.
- Various UI/audio fixes: hung notes on octave switch and with the envelope off,
  proportional mouse-wheel steps, oscilloscope time-base range, formant defaults.

## Releasing

Work reaches `main` **only via pull requests** — no direct pushes (enforced locally by
`.githooks/pre-push`). **Each PR merged to `main` bumps the CalVer**, and the CI pipeline
(`.github/workflows/release.yml`) does the rest **automatically**:

1. Move any `Unreleased` notes into a new `## [YYYY.MM.MICRO] – YYYY-MM-DD` section as part
   of the PR.
2. On merge, the pipeline derives `YYYY.MM.MICRO` (current year/month; `MICRO` = existing
   `vYYYY.MM.*` tag count), builds Windows + Linux artifacts, and creates the tag +
   GitHub release with them attached. No manual tagging needed.

Manual fallback (if the pipeline is unavailable), from `main` after merge:
```powershell
git tag vYYYY.MM.MICRO
git push origin vYYYY.MM.MICRO
gh release create vYYYY.MM.MICRO --title "vYYYY.MM.MICRO" --notes-from-tag
```
The repository is **private**, so releases are visible only to collaborators.
