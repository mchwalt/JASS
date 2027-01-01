# JASS — Architecture

This document describes the system architecture of JASS: layers and dependency
rules, the audio signal flow, the threading / real-time-safety model, state &
persistence, and the UI architecture. It complements:

- [`MODULE_SYSTEM.md`](MODULE_SYSTEM.md) — the declarative module-spec system
  ("one module = one place") and the recipes for extending it
- [`DEVELOPER_GUIDE.md`](DEVELOPER_GUIDE.md) — build, dependencies, versioning,
  configuration surfaces, known gotchas
- [`JASS_Preset_Format.md`](JASS_Preset_Format.md) — the `.jass` preset format
- [`Glossary.md`](Glossary.md) — abbreviations & domain terms (APVTS, HRTF,
  CalVer, …); special terms below link to their glossary entries

The formal design record (architecture decisions **AD-1…AD-12**, PRD, epics,
per-story implementation notes) lives in `_bmad-output/` — see
[§9](#9-design-decision-record).

> Conventions in this doc: code references name **files and symbols**, not line
> numbers. All paths are relative to the repo root.

---

## 1. Overview

JASS is a polyphonic software synthesizer written in **C++20** on
**[JUCE 9](Glossary.md#juce)** (vendored as a Git
[submodule](Glossary.md#submodule)). It builds as a
**[Standalone](Glossary.md#standalone)** app (primary target) and a
**[VST3](Glossary.md#vst3)** plugin (validated in a DAW host 2026-10-05, Story 3.4;
see AD-13) from a single CMake project.

Key characteristics:

- **8 [voices](Glossary.md#voice)**, each carrying its own complete generator + effect chain
  (instantiated per output channel — see [§4](#4-audio-signal-flow)).
- **Declarative module system**: a synth module (FILTER, LFO, SAMPLER, …) is
  declared once in a spec header; APVTS parameters, the rack UI descriptor and
  the nested preset persistence are all *generated* from that spec.
- **19″-rack UI**: one generic `ModuleFrame` renders every module from data
  (`ModuleDescriptor`); a grid engine (`Rack`) owns all placement.
- **`juce::AudioProcessorValueTreeState` ([APVTS](Glossary.md#apvts)) is the
  single source of truth** for all parameter state. Cross-module coupling
  happens only through APVTS ([AD](Glossary.md#ad)-9) — no module holds a
  reference to another.
- **[Append-only](Glossary.md#append-only) compatibility contract**: parameter IDs, choice orders, enum
  indices and preset fields are never renamed, reordered or removed. New things
  are appended; missing fields load as factory defaults.

---

## 2. Layer model

```
Source/
├─ PluginProcessor.{h,cpp}   Plugin core: SynthyProcessor (AudioProcessor, Timer,
│                            ValueTree::Listener, APVTS::Listener, MidiKeyboardState::Listener)
├─ Audio/
│  ├─ Parameters.h           Param ID namespace + createLayout() + applyToVoice()
│  ├─ PresetIO.h             .jass persistence, AppData folders, seeding, migrations
│  ├─ SynthVoice.{h,cpp}     One voice: generators + per-channel effect chain
│  └─ SynthSound.{h,cpp}     Trivial SynthesiserSound (applies to all notes/channels)
├─ DSP/                      Leaf DSP classes (mostly header-only), ModMatrix,
│                            ModTargets/ModMatrixCatalog, spatial panners, stores
├─ Modules/                  Declarative module specs (see MODULE_SYSTEM.md)
└─ UI/                       Editor, displays, help system
   └─ rack/                  Generic rack framework: Rack, ModuleFrame,
                             ModuleDescriptor, SynthyLookAndFeel, IconButton
```

### 2.1 Dependency direction

```mermaid
graph TD
    UI["Source/UI (Editor, rack framework)"] --> Core["PluginProcessor"]
    Core --> Audio["Source/Audio (Parameters, PresetIO, SynthVoice)"]
    Audio --> DSP["Source/DSP (leaf DSP, ModMatrix, stores)"]
    Audio --> RegH["Modules/ModuleRegistry.h (audio-safe decl)"]
    RegCpp["Modules/ModuleRegistry.cpp (one TU)"] --> All["Modules/AllModules.h → all *Specs.h"]
    All --> SpecUI["Modules/ModuleSpec.h (UI half)"]
    All --> SpecAudio["Modules/ParamSpec.h (audio half)"]
    SpecUI --> Rack["UI/rack/ModuleDescriptor.h"]
    UI --> All
```

Dependencies point **downward only**: UI → core → audio → DSP, never back up.
The rules that keep this true:

- **`Modules/ParamSpec.h` is the audio-safe half** of the spec model — it has
  no UI includes, so `Parameters.h` stays UI-free.
- **`Modules/ModuleSpec.h` is the UI half** — the only spec header that pulls
  in `UI/rack/ModuleDescriptor.h`.
- **`Modules/ModuleRegistry.h`** exposes audio-safe declarations only
  (`createParameterLayout`, `writeState`, `readState`). Its definition in
  `ModuleRegistry.cpp` is the *single* translation unit that includes
  `AllModules.h` (and therefore the UI headers). `Parameters.h` and
  `PresetIO.h` include only the registry header.
- **`DSP/ModTargets.h`** and **`DSP/ModMatrixCatalog.h`** are deliberately
  dependency-free (no JUCE) so the audio, UI and persistence layers can share
  one target vocabulary. `rack::ModTarget` is a type alias for `LFOTarget`.
- `PluginProcessor.h` includes Audio/ + DSP/ only; the editor include lives in
  `PluginProcessor.cpp`.

### 2.2 What is generated vs. hand-written

| Generated from module specs | Hand-written |
|---|---|
| APVTS parameter layout (`createLayout()` is one call: `Modules::createParameterLayout`, one parameter group per module) | DSP `process()` of every module (`Source/DSP/`) |
| Rack UI descriptors (`Modules::buildModuleDescriptor`: spec + the module's `bind` hook, every module - MODULE_SYSTEM.md §6) | Param → DSP wiring (`Parameters::applyToVoice`) |
| Nested `.jass` persistence (`Modules::writeState/readState`) | the instrument's side of the module ports (`SynthyEditor::serveModulePorts`) |

---

## 3. Threading & real-time-safety model

Two threads matter: the **[audio thread](Glossary.md#audio-thread)** (all of
[`processBlock`](Glossary.md#processblock) and everything it calls, including
`applyToVoice` and `SynthVoice::renderNextBlock`) and the **message thread**
(UI, timers, preset load/save). In the standalone a third one delivers
hardware MIDI: the **MIDI thread** runs `handleIncomingMidiMessage` (Story
22.20) - it looks the device name up in `slotNameRT` under `slotNameLock` (a
spin lock the message thread holds only while it rewrites the table) and queues
the message into that slot's `MidiMessageCollector` (or the overflow one); it
stays within the collector's reserved storage and touches no engine. Rules, all enforced in code
([RT-safety](Glossary.md#rt)):

### 3.1 No allocation / locking / logging on the audio thread

- **Parameter reads** use cached raw atomics — `*apvts.getRawParameterValue(id)`.
- **Indexed parameter IDs** (`oscOn(i)`, `lfoRate(i)`, `modSlotSource(n)`, …)
  would each construct a `juce::String` per call (~550 heap allocations per
  block before the fix). The `JASS_INDEXED_ID` macro in `Parameters.h` replaces
  them with references into `static std::array<juce::String, N>` caches;
  `warmIndexedIds()` (called from `prepareToPlay`) pre-builds every cache on
  the message thread so no static-init guard lock can fire on the audio thread.
- **MIDI/scratch buffers are members**, pre-sized in `prepareToPlay`
  (`arpKeptScratch`, `glideRebuiltScratch`, glide note vectors with
  `reserve(128)`), and reused every block.
- **All channel strips of every voice are prepared up-front** in
  `SynthVoice::prepareToPlay`, so switching to a stereo output mode later never
  allocates.
- **Store contract (never-free)**: `WavetableBankStore` (`MaxBanks = 64`) and
  `SampleBankStore` (`MaxSets = 128`) are append-only slot arrays with an
  atomic `count` (release/acquire). A voice caches a raw
  `WavetableBank*`/`SampleSet*` (and since Story 12.2 a `SampleZone*` picked at
  note-on) for a whole render block or longer, so entries are **never freed** —
  "reset" merely lowers `count` (deferred reclamation). The sample store is
  bounded by three caps (60 s per file, 3600 s per set, 4 GiB global byte
  budget — raised in Story 12.5 for velocity-layered pianos), so never-free
  stays a bounded policy, not a leak.
- **Sample loading is off the message thread** (Story 12.6): a background
  thread in the processor scans the Samples folder (since Story 12.12 through
  `PresetIO::listLibrary`: set or group, the group and the name are read from the
  directory listing before anything is decoded), and a preset asks for the
  set it needs by NAME through `PresetIO::requestSamplerSet` instead of
  decoding it inline — the loader pulls that set to the front of its queue and
  selects it when it lands. `SampleBankStore::writerLock` serialises only
  `append()`, **never a decode**: holding it across a set would block the
  message thread for as long as a grand piano takes to decode. The audio
  thread's read path is untouched (`count`/`sets` via release/acquire).
  `pendingSamplerSetName` keeps the 1.5 s LiveState autosave from persisting
  the name behind an index that has not been resolved yet.
- Spatial DSP (`HrtfPanner`, `BinauralRoom`) is fully static-sized.

### 3.2 `parameterChanged` deferral

APVTS calls `AudioProcessorValueTreeState::Listener::parameterChanged`
*synchronously on the changing thread* — under host automation that is the
audio thread. `SynthyProcessor::parameterChanged` therefore does **no work**
off the message thread: it only sets atomic dirty flags
(`matrixEnablesDirty`, `crossModDirty`, `pendingCrossModCode` — the latter
encodes the parameter as a small int precisely to avoid constructing a
`juce::String`). The editor's 30 Hz timer drains them via
`reconcileParamCouplingsIfDirty()`, which runs the auto-enable couplings
([§5.4](#54-auto-enable-coupling)) on the message thread.

### 3.3 UI ↔ audio handoff (atomics inventory)

| Atomic | Purpose |
|---|---|
| `WaveformCapture::writePos` | scope ring index; audio writes release, GUI reads acquire |
| `lfoDisplayValues[kNumLFOs]` | last uiLFO values → mod rings + global mod path |
| `noteRatio[2]`, `keysOnLayer[2]`, `keyLayersOf[kKeyIds]`, `keyDownBits[18]`, `latchedShown[2]`, `droneShown[2]`, `liveBlockLayers` | the FREQ knob display per layer (2026-12-10): each layer's played-note ratio; written where a key goes down / up (the keyboard state's listeners: audio or message thread), where HOLD keeps or lets go a key and where a drone starts or ends (audio thread); a key moves only the layers it reaches. 22.20: a key id is kind * 128 + note - kind 0 the no-device path (channel 1), 1 + slot a keyboard (its carrier channel 2 + slot) - 1152 ids; `keyDownBits` = every key down |
| `slotActive[8]`, `slotPin[8]`, `slotRelease[8]`, `anyPinnedA/B`, `blockDeviceMask`, `blockPinMaskA/B`, `padLedSlotRT` | keyboards by device (Story 22.20): the message thread fills a slot (name, profile, layer: `deviceSlots`, `rowFor`, `assignDeviceSlots`) and publishes it; a changed or vanished keyboard sets `slotRelease` before its new pin, the audio thread ends its keys / pads / bend and clears the flag (the acknowledgement frees the slot). The MIDI thread queues each message into its slot's `MidiMessageCollector` by device name (`slotNameRT` under a spin lock); the block masks are the audio thread's reading, for the keyboard listeners |
| `carrierPedalMask`, `pedalledBits[18]`, `holdSides[].cut` | the sustain pedal (Story 22.24): bit `channel` = that keyboard's CC 64 is down (end of the intake); the keys let go under it (KeySet ids, set in `handleNoteOff` on the audio or message thread) - the ARP keeps playing them, the lift / a release / a panic clears them; `cut` = HOLD was ended to make room (`endHold`, the left side gone, a figure), so `latchHeldKey` cuts the chord (`PatchEngine::cutNote`) instead of handing it to the pedal. The engines' `PedalSynth` skips voices already releasing on the lift; `pedalsUp()` runs before every panic (also before the panic's release of the pattern channels) and every preset-load kill |
| `pluckRequested` | PLUCK button → `exchange(false)` on the audio thread |
| `holdSides[2]` | KEYBOARD's HOLD (Stories 22.14-22.18): the main side (the one HOLD; with SPLIT the keys from the split up, on A) and the left side (SPLIT or a pinned keyboard only: the keys below the split and those of keyboards pinned to B, on B). 22.20: a key of a keyboard pinned to A goes to the main side and sounds on A; the main side's drone is A's then (`holdPinnedA`), its following keys keep the old rule (`holdKeysAreB`). Each `on` (atomic) is written from the message thread (switches, Enter, PLUCK, preset latch, hidden KEYBOARD), the control thread (render step-aside and restore) and the audio thread (a step preview, KEYBOARD off, SPLIT off for the left side, a running figure on the side's layer); `chordLo/Hi` (atomics, the side's last chord) are written by the audio thread and restored by the render while processing is suspended. Not atomic, audio thread only: per side `droneOn` / `droneB` / `droneNotes`, `latched` / `playerDown` / `chordBuild` / `latchB` / `latchLayers` / `pendingRelease` (the keys HOLD keeps, the side's keys down - `KeySet`s over the 1152 key ids (22.20; a held key's note-off goes out on its kind's channel) - the chord being played, their layer, keys a preset load may have spared; `latched` is also read by the render under the callback lock); `holdSplit` / `holdSplitNote` (read once per block, shared with the router), `holdDroneBThisBlock`; the router sends each drone note to its side's layer (`droneBLo/Hi`). `droneForTest` is the selftest's standalone gate, set before any block runs |
| `liveDirty`, `fixingMixSrc`, `matrixEnablesDirty`, `crossModDirty`, `pendingCrossModCode` | flags described above |
| `devicePads[9]` (`InputPads`: `drumChannel`, `byNote`, `oneBank`, `rollsReset`, `fnPadOfNote[128]`), `fnPadHits[4]`, `padLedRepaint`, `padLedMode` | per input (Story 22.20: [0] the no-device path, fixed GM channel 10 by position; [1 + slot] a keyboard, published from its profile by `publishDevice` on the message thread): the pads' channel and map, the function pads' notes and the bank split; the function-pad presses since the last poll (shared) and the painting keyboard's program-change report (audio thread counts / sets; Stories 22.3 / 22.7, [§3.6](#36-controller-input-story-221)) |
| `padLaneShown` | the last pad hit's PERC lane, from any input, for the poll to select (Story 22.3, [§3.6](#36-controller-input-story-221)) |
| `devCap[8]` (`DeviceCapture`: `ccValue[11 × 128]`, `ccSlotValue[2 × 11 × 128]`, `ccDirty[2 × 11 × 2]`, `ccRelative`, `ccPresses`, `shiftCc[4]`, `shiftHeld`, `tapCc[4]`, `forgetPositions`; 22.22: `ccTwos[2 × 11 × 128]`, `mpkDisplay`, `padsDropped`, `mpkMode`, `mpkResend`, `mpkQuery`), `tapTimes[16]` / `tapWritten` | per keyboard slot (Story 22.20): the latest MIDI CC value per channel 1..11, the same per Shift state (not held / held) with a dirty bit per CC, the summed relative steps, the button presses since the last poll and that keyboard's Shift; the stamped tap-tempo presses are one shared ring (Stories 22.1 / 22.5 / 22.6, [§3.6](#36-controller-input-story-221)); 22.21: `shiftPeers[8]` - per slot the slots whose profiles name the same `device` (written by `publishShiftPeers` on the message thread, read at capture); the held / not-held CC slot follows `shiftHeldFor` (own or a peer's Shift) |

### 3.4 Timers

| Timer | Rate | Job |
|---|---|---|
| `SynthyProcessor` (Standalone only) | 1.5 s debounce | LiveState auto-save when `liveDirty` (paused during a control-channel session, 19.1) |
| `SynthyProcessor::controllerPoll` (Standalone only) | 30 Hz | first tick: take the MIDI inputs over (`swapMidiIntake`, 22.20); each keyboard slot's CCs → parameters through its own profile (`pollDevice`); every ~2 s re-read enabled MIDI inputs + the Controllers folder and reassign slots (Stories 22.1 / 22.20) |
| `SynthyEditor` | 30 Hz | mod rings, FREQ displays, zone-header sync, coupling drain, F-key poll, keyboard enable gate, HOLD sides / keyboard key display (22.20), controller selection marker (22.5), standalone title tag (19.1) |
| `ModuleFrame` | 20 Hz (only if the module has dynamic state) | dim state, conditional knobs, combo dependencies, slot LEDs |
| Displays (`WaveformDisplay`, `SpectrumDisplay`, `SpinningTitle3D`) | 30 Hz | repaint |
| `EnvelopeDisplay` | 20 Hz | ADSR curve |

### 3.5 Keyboard focus model

The on-screen keyboard is the **only** focusable component: after `buildRack()`
a recursive walk clears `wantsKeyboardFocus` on every other child, and the
editor itself refuses focus. Computer-key playing therefore works regardless of
which control was clicked last. Global shortcuts must not rely on focus:
they are event-driven via `keyStateChanged`/bubbling (F1–F12 preset bank,
arrow-key octave switch, Space = PLUCK), with a polled physical-key fallback
for the F-keys while a modal call-out or combo popup owns the focus (guarded by
`juce::Process::isForegroundProcess()`).

### 3.6 Controller input (Story 22.1)

Hardware knobs and faders reach parameters through **controller profiles**:
JSON files in `%AppData%\JASS\Controllers\` (`name`, `match`, `controls[]` of
`name`, `cc`, `channel` (0 = any), `param` = layer-A id, optional
`layer: "A" | "B"`; Story 22.21: an optional top-level `device`). `MiniLab 3.json`,
`MPK Mini IV.json` (22.21) and `Generic (GM).json` ship as binary
data (`JASS_ControllerProfiles`) and are copied in when missing or **unedited**
(Story 22.12), standalone only: at startup `seedFactoryProfiles` replaces a copy
whose content (FNV-1a 64; a leading UTF-8 BOM, trailing whitespace and CR bytes
skipped) is unedited. With a record in the sidecar `.factory`
(`<hash hex><TAB><file name>` per line; missing or garbage = no record) only the
recorded version — what this JASS last wrote — counts as unedited, so an older
factory layout the player put back is kept; without a record, any hash listed in
`isHistoricalFactoryHash` counts. **Rule:** whenever a factory JSON changes, append
the contentHash of its new content to that list — `JASS_Render --selftest` fails
while an embedded file's hash is missing. An edited copy is kept (DBG line), a
profile with no shipped file of its name is never looked at; no dialog, no backup.
Parsing,
matching and resolution live in `Source/Audio/ControllerProfiles.h` — pure,
message-thread, checked by `JASS_Render --selftest`.

- **Standalone only.** In a DAW the host maps controllers to parameters itself;
  reading CCs as well would move a parameter twice. `processBlock` does not
  even capture them when `isHostedByDaw()`.
- **The CC path is queued, not direct.** The audio thread only stores the latest
  value per (channel, CC) into its keyboard's `ccValue` and sets a bit in `ccDirty` (one
  `DeviceCapture` per device slot, Story 22.20) — raw
  bytes, no `MidiMessage`, no `String`, no profile lookup, no parameter write.
  A 30 Hz message-thread timer (`controllerPoll`) drains the bits, resolves
  them through that keyboard's profile (`pollDevice`) and calls `begin/setValueNotifyingHost/
  endChangeGesture`. Chosen over a direct write so the profile table needs no
  lock-free swap and linked editing (`mirrorToLayerB`, a message-thread
  gesture) works unchanged; the cost is up to ~33 ms of latency on a knob,
  and intermediate values inside one tick collapse to the last one.
- **Special targets (Story 22.5, processor side).** `param` may be `@module:1..7`
  (the n-th control of the selected module's current bank, with an optional
  `fallback` id used while nothing is selected), `@select` (relative, Story
  22.8: the first message only sets a reference, every `kBankStep` CC units of
  travel is one step, clamped, a repeated 127 / 0 at the knob's end counts as
  travel, a turn back starts counting afresh — a step is the next / previous
  module in reading order from the selected one (nothing selected: exactly the
  first going right, the last going left), or with Shift held the next /
  previous bank; the knob's position never names a module or a bank, pass 1
  owns its reference and takes the position reached under Shift as the
  reference of the plain branch; Story 22.21: with `"takeover": "jump"` the
  module steps by `kJumpModuleStep` of travel (`touch.travel`), and reaching
  127 / 0 picks the last / first frame (the knob sends its ends once and nothing
  beyond); with Shift held the bank steps by `kBankStep` (`bankTravel`), wrapping
  round past the last / first bank; reference `touch.last` = the knob's newest
  value, the first message only sets it; a
  tick with plain and held values while Shift is held takes the held one; any
  other `"takeover"` keeps the relative selector), `@shift`,
  `@tempoFine` (relative encoder,
  TEMPO ±1 BPM per message), or `@power` (a button: each press toggles the
  selected frame's enable parameter, pushed as `ControllerFrame::enableParam`;
  presses are counted per CC in `ccPresses`, so press and release inside one
  tick are not lost and two presses cancel). Story 22.6 adds the transport
  presses: `@stop` (`transportStop`: what SPACE does, `stopSeqLatch`, plus
  PERC's STOP latch `holdPerc (true)`), `@play` (`transportPlay`: the latch
  released, and every STEP SEQ lane whose `seqOn` is on and that stands still
  re-latched on `PatternLane::resumeRoot` through `resumeSeqLatch`, which sets
  `PatternLane::resumeEntry`: while the drums run, laneInput enters it at once
  on the step it would be on (`StepSequencer::resumeEntryFor` / `enterAt`,
  2026-12-26) instead of the quantised entry (16.1) a key gets; when Play
  starts the drums too it enters with their downbeat — no
  `requantize`, which set after the root could restart it a pattern late; it
  never switches a module on, and a lane with no root stays silent until a
  key), `@playStop` (22.21, one STOP/PLAY button: `transportRunning()` - PERC
  on and not held, a lane `sounding()`, or a lane `recordArmed` - picks
  `transportStop`, else `transportPlay`). `PatternLane::resumeRoot` is written on the message thread
  (`stopSeqLatch`, a preset's latch via `applySeqLatchRoot`, `setStateInformation`,
  `transposeSeqLatch` while stopped) and on the audio thread when `seqOn`
  goes off with a root latched; `transportPlay` reads it. `@record` (the
  processor only counts it in `transportRecordRequests`; the editor owns the
  15.4 write cursor and puts it on step 1 of the pressing keyboard's layer's
  STEP SEQ, handing it over from the other layer, not when that STEP SEQ is
  off or not on screen (15.10: the press does nothing then); a second press in the same lane or `transportStops` takes it away),
  and `@tap` (its CCs are published like Shift's in the keyboard's `tapCc`; capture
  stamps each press with the block's clock plus the message's offset into
  the `tapTimes` ring, and the poll averages the last taps through
  `ControllerProfiles::tapTempo` into MASTER TEMPO — a pause over
  `kTapGapMs` starts a new count; a change of a keyboard's tap CCs drops the count). PERC's STOP header button polls
  `isPercHeld` (`HeaderAction::isOn`), so it shows what a pad set.
  Capture tracks Shift on the audio thread — its CCs
  (every `@shift` entry is the same Shift: the MiniLab 3 uses CC 27 in its DAW
  program and CC 9 in the ARTURIA one) are published by the message thread on
  every profile re-pick — and files each
  value under the Shift state it was sent with, so a short Shift press inside
  one tick cannot turn a bank move into a module jump. Story 22.21: slots whose
  profiles name the same `device` share Shift - `publishShiftPeers` writes a
  per-slot atomic peer mask from scratch (called from `publishDevice`,
  `publishPins` (which also covers a freed slot) and the selftest's
  `releaseDeviceForTest`), `shiftHeldFor (slot)` is own-or-peer,
  read per message at capture and once per poll tick; the MiniLab's
  program-change SysEx and a change of the MIDI inputs release Shift. A
  relative encoder counts one step per message, by its direction only (turned
  fast, the MiniLab accelerates to ±2 / ±3 per message), summed per CC so no
  step is lost between ticks. The poll runs two passes: `@select` first, then everything else
  (dirty CCs drain in CC order, and the selector's CC may come last). The
  processor owns the selection, keyed by the rack's layout-entry id plus the
  layer of the frame on screen; it exists only while the active profile has
  `@module` / `@select` entries. Without a frame list (no editor) nothing can
  be selected and the knobs run on their fallback.
- **Pads play PERC (Story 22.3).** A profile's top-level `drumChannel` (1..11,
  0 / missing = none; every factory profile: 10) names the pads' note channel.
  `publishDevice` publishes it as that keyboard's atomic `drumChannel` (22.20:
  per device, `devicePads[1 + slot]`; a keyboard without profile has none); the
  no-device path (a DAW track, agent renders) keeps GM's 10 by position, so a
  track's channel-10 notes are pads there too. `processBlock` takes every note-on, note-off and poly
  pressure on that channel out of the buffer *before* `keyboardState` sees it
  (so no voice, router, 15.4 record cursor, split LEARN or drone switch-off),
  maps the note to a lane by position (`ControllerProfiles::padLane`: 36-43
  and 44-51 are lanes 1-8, other notes are swallowed; a profile with
  `"padMap": "note"` - Generic (GM) - takes the first lane whose `percNote` is
  the note instead, `padLaneByNote`, remembered per note in the input's `noteLane` so
  pressure and release reach the lane the hit picked) and queues it into
  `PercSequencer::addPadEvent` at its sample offset — a fixed queue of
  `kMaxPadEvents`, so several hits in one block all sound, sample-accurately,
  in the same block. `PercSequencer::padsLive` is `percOn` alone: the STOP
  latch and a host's STOP hold the pattern, not the pads. A hit fires its lane
  at `level × velocity / 127` (the sample itself still at velocity 127, the
  same drum, quieter), with chokes as for a step. Pad pressure rolls: from
  `kRollOn` (20) until release or below `kRollOff` (10), each repeat at
  `pressure / 127`, on the step grid while the pattern runs (a lane whose own
  step fires is not hit twice), else every step length from the roll's start.
  The hit's lane goes to `padLaneShown`; the 30 Hz poll writes it to `percLane`
  (view state; standalone only, the poll does not run in a DAW).
- **Keyboards by device (Story 22.20; replaces 22.19's B CH and 22.1's one
  active profile).** Standalone only: on its first poll tick the processor takes
  the MIDI inputs over from the holder's player (`swapMidiIntake`: the player's
  callback out, the processor's own `MidiInputCallback` in, plus a change
  listener on the device manager; the destructor removes both - JUCE is not
  patched). Each enabled input gets one of 8 slots (`deviceSlots`, keyed by the
  device name) and a row in `Settings.json` `Keyboards` (a JSON array of
  `{name, profile, layer}`; `profile` "none" = no profile, "" = the first-seen
  default: `match`, else Generic (GM); `layer` "A" / "B" / "follow"). The MIDI
  thread queues a message into its slot's `MidiMessageCollector`; more than 8
  inputs share an overflow collector merged into the block as the no-device
  path (channel 1, no profile). Per block each slot is handled on its own:
  `captureControllers (midi, slot)` (its own `DeviceCapture`: CC values, dirty
  bits, Shift, touch state; the tap ring is shared), `takePads` (its own
  `InputPads`: drum channel, by-note map, function pads; PERC rolls count their
  holders, so the same pad held on two keyboards ends at the last release), its
  bend / wheel into the layers it plays (pinned: its layer; following: what the
  selection plays, or both while nothing is pinned - the old rule, bit-exact),
  then its note on / off, CC 120 / 123 and (22.24) CC 64 join the block on its **carrier
  channel** 2 + slot. The router (`LayerRouter::Settings::liveMask / pinAMask /
  pinBMask`) and `PatternLane::KeyScope` read the carriers; the no-device path
  (DAW, agent renders, screen and computer keys) stays channel 1 with the old
  pads (GM channel 10 by position) and no CC capture. `pollDevice (slot)` maps a
  slot's CCs through its own profile; a pinned slot moves its layer (unpinned
  entries never mirror to B; `@module` knobs move the marked module's twin on
  its layer, nothing without one). Pad lights / display / mode SysEx belong to
  `padLedSlot()`, the first enabled slot whose profile has `padLeds`. A row
  change or an unplug sets `slotRelease`: the audio thread releases that slot's
  keys (HOLD-latched included) and pads and recentres the bend / wheel it moved
  last (`bendMover` / `wheelMover`), then acknowledges. With no pinned slot B
  takes A's bend and wheel, bit-exact as before.
- **Function pads and pad lights (Stories 22.7, 22.26).** A profile's top-level
  `"pads": [{name, note, target}]` (targets `@seqA`, `@seqB`, `@perc` - the
  three Record pads - and `@percPlayStop`; a bad
  entry is skipped) makes those drum-channel notes function pads, and a profile
  with any (and a `drumChannel`; without one there are neither function pads nor
  lights) plays PERC from bank A only (`padLane (note, oneBank)`: 44-51 are
  swallowed; with `"padMap": "note"` no note from 44 up gets a lane). `publishDevice` publishes note → target in
  `fnPadOfNote[128]` and the bank split in `padOneBank`; the drum-channel
  filter swallows a function pad's notes before the lane lookup and counts its
  note-ons in `fnPadHits` (audio thread). The poll adds them into
  `fnPadRequests`, which the editor compares with what it last saw
  (`applyTransportRequests` → `stepFunctionPad`), because the STEP SEQ write
  cursor is editor state. Each pad has ONE function (22.26, maintainer
  2026-12-26; 22.7's cycle stopped → recording → playing → stopped is gone - it
  could not say in which state a PERC switched on by its pad should wake up).
  A press reads the module's actual state
  (`getFunctionPadState`: off / recording = `recordArmed` or `percRecording` /
  playing = `PatternLane::sounding()` or PERC not held / stopped; PERC's two
  pads read the one PERC) and the pure
  `ControllerProfiles::padAction (target, state)` decides. A Record pad
  toggles: recording → it ends and the module plays (STEP SEQ: the lane latched
  on `seqPlayRoot` - its running root, else `resumeRoot`, else the editor's
  pitch reference; PERC: `setPercRecording (false)`, the pattern runs on);
  anything else → record (STEP SEQ: `stopSeqLatch (lane)` and
  `StepSeqView::record`, 15.12; PERC: `PercView::record`). `@percPlayStop` is
  one STOP/PLAY button, as the MPK Mini IV's (two pads, Stop and Play, were
  built first and withdrawn the same evening): the pattern runs →
  `holdPerc (true)`; it stands or PERC is off → `PercView::play`. No pad stops
  a figure. `PercView::switchOn` sets `percOn` and calls the port's
  `bringOnScreen` (`Rack::revealAfterLayerLoad`) in the same call: a module
  that is on but hidden is switched off by the next `enforceHiddenDisabled`,
  and the engine then ends the recording; `Rack::setModuleVisible` would
  restore the switch's default, which is off. Presses of one tick act in the
  targets' order, not the order pressed. The lights: `padColour (target,
  state)` - a STEP SEQ pad its figure's state, PERC's Record pad red while it
  records, its STOP/PLAY pad blue while the pattern runs (also while it
  records) and dim white while it stands. `"padLeds": "minilab3"` opens the one MIDI output
  JASS has (`padLedOut`, standalone only): on every re-pick
  `updatePadLedPort` looks for the output whose name holds the profile's
  `match` (preferring the one named like an enabled input; which port and why
  is logged), sends the MiniLab's DAW connect SysEx, and the poll
  (`paintPadLeds`, 30 Hz) sends a pad-colour SysEx for each bank-B pad whose
  colour changed (pure: `ledColours` maps the pads' states onto pads 1-8,
  `ledsToSend` picks the changed ones) — so the lights follow whatever
  changed the state. A pad outside notes 44-51 acts but is never lit (DBG at
  parse). A port that was missing or busy is tried again on every ~2 s rescan
  while lights are wanted. The device's program-change report sets
  `padLedRepaint` in capture: connect is sent again and everything repainted
  at once and ~0.3 s later. That report is unreliable for the DAW program
  (measured 2026-11-27: seen once, missing once), so while the port is open the
  poll also sends the mode query (`minilab3ModeQuery`) about once a second;
  capture parses the reply (`minilab3ModeReply`: 1 = DAW, colours shown; 0 =
  ARTURIA, colours ignored) into the atomic `padLedMode`. Mode 0: nothing is
  sent and the shown colours are marked unknown; mode 1 newly, or with colours
  unknown: connect again and repaint all eight. Mode unknown (no reply yet):
  paint as usual. In the ARTURIA program connect does not switch the device. The destructor sends the disconnect
  SysEx, which gives the pads back to the device. No output port: nothing is
  painted, the pads still act. The SysEx is undocumented by Arturia (taken
  from the Bitwig extension and the Ableton script, checked at the device).
  The same port carries the MiniLab's display (Story 22.13, a profile with
  `"padLeds"` and a `match` opens it even without function pads; the pads are
  then not painted). Text only: screen `1F 07`
  (`ControllerProfiles::minilab3Screen`, two zero-terminated lines, 7-bit
  ASCII through `displayText`, at most 16 / 19 characters) is the only screen
  firmware 1.20 shows - the knob / fader graphic screens are ignored (measured
  2026-12-04), and the Ableton connect drops the host screen, so it is never
  sent. `applyControllerValue`, the one write path of every controller move,
  notes the parameter id; on the next poll tick (when the widget shows the new
  value) `displayView` asks the editor's `controllerReadout` hook for the
  caption and value text as the rack shows them (`ModuleFrame::readoutFor`;
  not on screen: the parameter's name and `getCurrentValueAsText`), a knob
  adding an 8-character bar (`valueBar`). ~1.5 s (45 ticks) after the last
  move, or at once on a module / bank change, the rest view returns: the
  marked frame's `title` (module + layer, built by the editor) and its bank,
  or `JASS` / `Knob 8: module`. Sent only on a text change, never in the
  ARTURIA program, again after every reconnect; `closePadLeds` blanks the
  screen before the disconnect, so the device takes its own screen back.
- **Controller feedback, two painters (Story 22.22).** The MiniLab 3's lights /
  display (`padLedOut`, above) and the Akai MPK Mini IV's display (`mpkOut`)
  are fed at the same time, from ONE view per tick: `pollControllers` calls
  `displayView (DisplayRows&)` where `paintPadLeds` ran before (after the last
  tick's `pollDevice`, before this one's - a write is read on the next tick)
  when either output is open, then `paintPadLeds (view)` and `paintMpk (view)`;
  the view carries the MiniLab's two lines and the MPK's three rows (rest:
  module / bank / empty; turning: module - its layer letter from the turned
  parameter, `turnedModuleTitle` - / caption / value). The MPK's display takes
  text only in DAW mode and only over its DAW Port (measured 2026-12-14), so a
  profile with `"display": "mpkmini4"` names `"displayPort"`: the feed slot
  (`mpkSlot`) is the first enabled slot with that profile whose name holds it,
  the output (`updateMpkPort`, beside `updatePadLedPort`, standalone only)
  the one holding `match` and `displayPort`. Opening sends `PluginDAWMode 00`
  and takes the screen (`SetScreenOwner 02` + a random 16-byte id per run);
  capture reads the MPK's SysEx on every slot whose profile has the display
  (`DeviceCapture::mpkDisplay`, published by `publishDevice`) into
  `mpkMode` / `mpkResend` / `mpkQuery`; the pure `ControllerProfiles::mpkFrame`
  decides each tick what goes out (changed rows as owner + string + format,
  the whole screen on a device report, the answer to an empty `ScreenStatus`,
  `PluginDAWMode 00` again at most once a second while the device reports
  PLUGIN). `closeMpk` gives the screen back (owner 00) to a port still there;
  the device stays in DAW mode. In DAW mode the knobs send two's-complement
  steps: `"takeover": "relative"` - capture sums `twosDelta` per CC and Shift
  slot into `DeviceCapture::ccTwos` (for every CC, it cannot know the
  takeover), the poll drains both slots of every dirty CC each tick and drops
  them while the device's last report is PLUGIN (`mpkPluginModeFor`). The
  takeover functions read the summed delta in place of the position under
  `Relative` (`takenOver`, `steppedIndex`, `applyModuleControl`, the fixed
  path; no first message to lose); on `@select` kRelModuleStep per module
  (clamped), with Shift kBankStep per bank (wrapping). DAW mode also repeats
  the pads on the DAW Port: `"padPort"` - a slot whose name lacks it drops its
  drum-channel pads (`DeviceCapture::padsDropped`, computed in
  `publishShiftPeers`) while a slot of the same `device` holds it.
- **Selection UI (Story 22.5).** One owner, three roles. The *processor* owns
  the selection and its bank. The *rack* only reports: a mouse press on a frame
  or a wheel turn over one of its controls (`ModuleFrame::onTouched` →
  `Rack::onModuleTouched` — every child through a nested `MouseListener`
  member, except the A | B switch and the help icon), and at the end of every
  applied `layout()` that the frames on screen may have changed
  (`onShownFramesChanged`). The *editor* turns that into
  `selectControllerModule` (since 22.23 `controllerModuleTouched`) and `setControllerFrames` — the visible frames in
  reading order (`Rack::shownFramesInReadingOrder`, by top-left corner), each
  with its countable controls — and reads the selection back on its timer
  (`getControllerSelectionRevision`) to draw the marker
  (`Rack::setControllerMark`, since 22.23 `setControllerMarks`: an outline, the bank as "A 2/3" in the
  title bar when there is more than one, and the knob's number 1–7 on each
  control of the current bank — found through `CountableControl::bodyIndex`). Until 22.23 (below) `setControllerFrames` reconciled:
  the selection stayed while its layout entry was still in the list — on the
  other layer's frame too (focus switch, A | B swap; the layer flag flips, the
  bank is kept and clamped) — and was dropped when it was gone. The touch
  carries whether it was on the title bar: there, on the module already
  selected, the editor called `clearControllerSelection` instead (the way to
  unselect; since 22.23 `controllerModuleTouched` clears only the click's mark,
  see below); a control, the power switch, ↺ or the wheel keeps the selection.
  A preset load and the header RESET call `clearControllerSelection` too; the
  editor's destructor pushes an empty list. None of it is wired in a DAW.
- **One mark per layer (Story 22.23).** `controllerSel[2]` (0 = A, 1 = B), each
  an entry id plus a raw bank (clamped at use, never written back) in one of
  three states: never set, set, cleared (unmarked by a title-bar click). A slot
  uses the mark of `markLayerFor (slot)`: its KEYS pin, else the focus (A+B ->
  A) - knob 8, Shift + knob 8, knobs 1-7, `@power` (a pinned slot switches
  `layerTwinOf (enableParam)`, a module without twins itself; knobs 1-7 the
  same: a control without twin moves itself for every keyboard), Record
  (`transportRecordRequests[2]`; the editor takes A first, the lane is the mark
  layer, PERC only while it is that layer's *active* mark) and the display of
  that slot (`displayView`, `turnedModuleTitle (..., slot)`). A mark resolves to
  the on-screen frame of its entry - its own layer's if shown, else the other
  layer's (entry ids are shared); none = *inactive*: remembered, the slot's
  knobs fall to `fixedTarget`, knob 8 starts at the first / last frame.
  `setControllerFrames` no longer swaps or drops marks. Seeding replaces the old
  swap rule: a never-set mark takes the other mark's entry and bank, only in
  `pollControllers` (after `restoreMarkedModule`, not while it is pending) for
  every active slot whose profile selects modules, and for the focus layer in
  `setControllerFrames`; const readers never seed. Clicks
  (`controllerModuleTouched`, `clickMarkLayer`): the focus's mark (A+B -> A; a
  B frame in A+B marks B while a keyboard is pinned to B); a title bar on the
  frame that mark resolves to clears it. `controllerSelRevision` bumps when a
  mark, its resolved frame or its drawn flag changes (`noteControllerMarks`,
  also from `publishPins` and every poll tick); `markRevision[2]` per layer cuts
  a display's turn view only for its own slot's mark layer. Drawn
  (`controllerMarkShown`): the focus's mark always, A+B both, the other layer's
  in view A / B only while a keyboard is pinned to it. `Rack::setControllerMarks`
  takes both marks with their resolved frame; `ModuleFrame` draws A in
  `kLayerAColour` and B in `kLayerBColour`, 2 px each, the outer one at the frame's edge and
  the second outline (B when both) inset 4 px, a pill
  each ("A 2/3", "B 1/2", side by side), knob badges by the frame's own layer's
  mark if it is there, else the one that is. Settings.json: `MarkedModule` =
  "id|A|bank" (read by older builds), `MarkedModuleB` = "id|B|bank"; no
  `MarkedModuleB` key = an older file, its value seeds both; a mark is restored
  even when its entry is on no frame (inactive); a cleared mark is saved as "-"
  and restored cleared. Drawing and click routing count only pinned slots whose
  profile selects modules (`markPinA / markPinB`, set in `publishPins`; a
  keys-only pinned keyboard has no mark), not `anyPinnedA / B`.
- **Countable controls are derived, not written.**
  `rack::countableControls (ModuleDescriptor)` (`ModuleDescriptor.h`) lists a
  module's knobs, combos and toggles in display order, from the descriptor the
  frame was built with (so the editor's adjustments after
  `makeModuleDescriptor` are in it). Skipped: captions, displays, actions,
  pattern cells and paged step knobs, combos flagged `noController` (none
  since 22.9: SET, BANK and KIT were, but their lists hold only what is
  already in memory, so a step loads nothing) and plain combos without items; a cell's
  corner switch and alt row are not controls of their own. An `indexIsValue` /
  `itemValues` combo is a *list* control: it carries its item count and value
  list as providers, asked when a value arrives (a dependent list such as MOD
  MATRIX PARAM is current), and the parameter gets the item's own value. Each
  control carries its bank: one bank per group where the descriptor has
  `slotActivity.groupSize` (the MOD MATRIX's slots), banks of seven otherwise;
  in every bank the knobs start at 1. A control dimmed by `activeWhen` keeps its slot (the knob
  numbers of the others must not shift when a module's state changes) but is
  not moved while inactive: the predicate travels with the pushed control
  (`ModuleControl::active`), `applyModuleControl` asks it when a value arrives,
  and the frame leaves out its number badge. Pure — the selftest runs it
  on real specs with and without `bodyOrder` and on layer-B ids.
- **Channels 12..16 are never captured** (drone 16, previews 15 / 12, pattern
  channels 14 / 13).
- **Layer:** an unpinned entry follows the focus — A sets the id, B the `b` id,
  A+B sets A and linked editing moves B by the same knob distance. A pinned
  entry sets its layer only (in A+B with `linkSuspended`, so it is not
  mirrored). A non-layered id is set as it is.
- **Which profile (Story 22.20):** per keyboard - its row in KEYS
  (`Settings.json` key `Keyboards`): the named profile, "none", or "" / a name
  no longer loaded = the first profile whose `match` occurs in that input's name
  (case and spaces ignored), else `Generic (GM)`. Every keyboard has its own
  profile at the same time: the processor receives each input with its device
  (its own `MidiInputCallback`, see the keyboards-by-device bullet below).
- **Values — soft takeover (Story 22.8).** A control never writes its
  position; it moves the value the parameter has at that moment (so a mouse
  edit, a preset load, RESET, a module / bank change or a layer switch in
  between needs no special case). The entry's `"takeover"` says how:
  `"encoder"` adds the knob's turn (`now - last`, 127 CC units = the full
  normalised range; a repeated 127 / 0 at its end counts as
  `kEncoderEndTravel` per poll tick, so the value stays reachable);
  `"scale"` (the default, safe for unknown hardware) moves the value by the
  same share of its remaining way as the control moved of its own, so both
  meet at the ends; `"jump"` is the 22.1 absolute `v / 127`. The message
  thread keeps, per (channel, CC), `ControllerTouch`: the last value seen
  (`-1` = unknown — after a start or a change of the MIDI inputs the first
  message only sets it), a travel accumulator, and what the control last asked
  of a parameter that snapped. A parameter with 2..128 steps (a choice, an
  integer, a switch, a float with a coarse interval) would snap back on every
  CC unit, so it is stepped by travel (`steppedIndex`: the full travel covers
  all items, at most one item per CC unit; anything with exactly two steps is
  a switch and flips after `kBankStep`, on either path); combos and lists of a
  module go the same way by their item index. A `scale` fader on a switch
  switches it on at its top and off at its bottom, and in between once it has
  gone two thirds of its remaining way towards that end. The travel belongs to
  one target in one state (`stepParam` / `stepIndex`): another module, bank,
  layer or an index changed elsewhere starts it afresh. A list whose parameter
  holds a value it does not show counts as on its first item and is written
  by the first real move. `scale` has a hysteresis of one CC unit
  (`scaleReference`): scaling up and down are not inverse, so a resting fader
  that flickers would otherwise drag the value towards its own position.
  The MiniLab's program-change SysEx forgets all positions like an input
  change does - each program has its own CCs. A finer-snapping parameter continues
  from the unsnapped value the control asked for, as long as nobody else moved
  it. The math is pure (`encoderDelta`, `scaledValue`, `takeSteps`,
  `takenOver`, `steppedIndex` in `ControllerProfiles.h`) and selftest-covered;
  `applyControllerValue` stays the single write (gesture, `linkSuspended`).
  No pickup dead zone, no smoothing, no feedback to the device. Not part of
  presets.
- **Coarse knobs and list picks (Story 22.9).** A knob with
  `Knob::coarseStep` (LEN: 8) carries it into `ModuleControl::coarseStep`;
  under `"encoder"` the turn (`encoderDelta`, end repeat = `kEncoderEndTravel`
  per tick) is gathered in the control's travel and every `kCoarseUnits` (4)
  CC units (`takeSteps`) goes to the next / previous multiple, like
  `SynthySlider::mouseWheelMove` (`coarseStepped`, pure, selftest-covered);
  with the device's Shift held (the message's Shift slot, passed through
  pass 2) one interval per unit. Other knobs ignore Shift; `scale` / `jump`
  on a coarse knob are unchanged. A list combo carries the descriptor's
  `onUserSelect` as `ModuleControl::onPick`, so SAMPLER SET's mapped-set
  switches follow a knob as they follow the mouse. The write is immediate,
  the hook is not: `notePick` keeps per parameter the value the sweep started
  from and the latest pick, `settlePicks` (every poll tick) runs the hook once
  after `kPickSettleTicks` (~0.3 s) without a new pick, and only if the final
  value differs from the start — a sweep past a piano set must not leave a
  loop set in One-Shot, and `jump` repeats fire nothing. The hook may capture
  the editor: the editor's destructor pushes an empty frame list, which also
  drops pending picks.

### 3.7 Control channel thread (Story 19.1)

A third thread exists only in the standalone with `%AppData%\JASS\control.json`:
the **control channel** (Story 19.1, `Source/Control/`). It accepts, frames and
parses request lines and then *waits*; every command runs on the message thread
(`callAsync` + a shared request + `WaitableEvent`, 10 s limit, a timed-out
command is abandoned and never runs late). It never touches the engine or the
processor directly - with one exception, `render` (stage 2): it suspends the
processor (`suspendProcessing(true)`, the audio callback then plays silence and
skips `processBlock`) and calls `processBlock` itself, each block under the
processor's callback lock, so the two threads never overlap; the engine is not
re-prepared and plays on from the rendered state. Nothing is added to
`processBlock`. The processor stops
it first in its destructor; a command posted after that finds a cleared "alive"
flag and does nothing ([DEVELOPER_GUIDE](DEVELOPER_GUIDE.md) §7.4).

---

## 4. Audio signal flow

### 4.1 Voice management

- `SynthyProcessor` owns a `juce::Synthesiser` with **8 × `SynthVoice`** and one
  `SynthSound` (applies to all notes/channels).
- **Pitch model**: all FREQ knobs describe the sound at **C4 (MIDI 60)**; the
  played note transposes every generator via
  `transposeRatio = f(note)/f(60)`.
- **[HOLD drone](Glossary.md#drone)** (Story 22.14): while KEYBOARD's **HOLD** switch is on
  (standalone only, UI state in the processor: `holdSides`, off at start, never saved) and a
  generator of the edited layer is on, held notes play (Stories 22.15/22.16): keys played on
  channel 1 with HOLD on sound and are kept past their release - `latchHeldKey` drops their
  note-offs; keys down together are one chord, the next key after all were let go replaces it; a
  layer switch hands them to the drone - and otherwise the drone, the last chord or key played
  (C4 before any), on **MIDI channel 16** (`kDroneChannel`) so it never collides
  with played notes. A step preview, a started STEP SEQ latch (also the one a preset load starts) or KEYBOARD switched off
  or hidden switches HOLD off; a render steps the drone aside and puts HOLD back when it ends.
  PLUCK with STRING on, nothing held and no latched figure switches it on. Nothing else starts
  it: a preset load without a latch, RESET, RANDOM, generator switch-on and layer switch leave
  HOLD as it is (until 22.14 the drone started by itself on each of them; the latch exception
  is the maintainer's rule of 2026-12-10). A layer switch restarts a sounding drone on the new layer. The drone
  deliberately does not pluck the Karplus string.
- The **[arpeggiator](Glossary.md#arp)** works by *MIDI rewriting* in `processBlock`: raw channel-1
  note on/offs are filtered out of the block's MIDI buffer and replaced by the
  arp's sample-accurate step sequence (the drone on channel 16 passes through).
- **[Glide](Glossary.md#glide)** runs on the **final** MIDI buffer (after the arp) so it also glides
  arp steps. Poly mode maps new chord notes onto the previous chord
  position-wise (pitch-sorted); Mono/Legato mode rebuilds the buffer with
  explicit note-offs for the previously sounding note. Voices consume the
  shared `GlideInfo` in `startNote` via a multiplicative `SmoothedValue`.
- **Pitch bend** (Story 22.2) is held per layer in the engine, not left to JUCE's per-channel
  `pitchWheelMoved` (which stays empty): `processBlock` reads the last 14-bit bend of the block
  (channels 1–11) into −1..1, each `PatchEngine` multiplies it by its layer's `bendRange`
  (0–24 semitones, default 2, read whether GLIDE is on or off) and pushes the
  semitones into its voices with the block push. So held and sequenced notes (pattern channels
  13 / 14) bend alike, and A and B may bend by different amounts. The voice ramps there over
  20 ms (`bendSemis`) and applies `bendMul` as one more factor beside `pitchEnvMul` on OSC 1–3,
  WAVETABLE, SUB and GRAIN, and hands it to the SAMPLER as a rate factor (tape: on the step;
  STRETCH: in the transpose factor). It never enters `transposeRatio`, which SLIDE and the filter
  keytracking read. At rest in the centre `bendMul` is exactly 1 — the null test stays
  bit-identical. Not bent: PERC, KARPLUS (pitch fixed at pluck time), and notes on the drone and
  step-preview channels (decided per note in `startNote`). A note starts at the standing bend,
  without a ramp. Standalone in practice: with `JUCE_VST3_EMULATE_MIDI_CC_WITH_PARAMETERS=0` a
  DAW delivers neither bend nor CC 1.
  **On screen** (22.2 addendum): `bendRange` stays a parameter of the layered GLIDE spec
  (persisted as `Glide.BendRange`, B's copy, layer presets, RANDOM's keep-rule) but is hidden
  from GLIDE's body (`showInBody = false`); the non-layered KEYBOARD module shows it as two fixed
  knobs, BEND A (`bendRange`) and BEND B (`bbendRange`), exempt from A+B linked editing. Left of
  them `PitchModWheels` (editor-owned Display) shows `getPitchBendShown()` (the bend each block
  ends with) and `getModWheelValue()` at 30 Hz. Its mouse path is no MIDI: the pitch wheel writes
  `setScreenPitchBend` (an atomic inlet `processBlock` takes before reading the MIDI buffer, so
  hardware in the same block wins), the mod wheel `setScreenModWheel` straight into `modWheel`.
  So the on-screen wheels work in a DAW too, and nothing reaches the STEP SEQ recorder.
- **[ADSR](Glossary.md#adsr)-off behaviour**: when the ADSR module is disabled, a 10 ms
  `SmoothedValue` gate (`bypassGate`) replaces the envelope both as gain and as
  the voice-free trigger — no clicks, no stuck voices.

### 4.2 Per-voice rendering (`SynthVoice::renderNextBlock`)

Per block: capture the "base" value of every modulatable parameter, derive the
active mod-slot masks, compute the channel count and per-generator pan gains,
and (in Kunstkopf mode) select each generator's HRIR kernel **once per block**
(refreshed every 64 samples only while PAN is actively modulated).

Per sample:

1. Advance glide, all LFOs (each exactly once), the ADSR (once — reused as
   both gain and mod source; the envelope *source* is zero when the ADSR
   module is off), and the bypass gate.
2. `modMatrixAccumulate(...)` — sum all active slots into a per-target offset
   array plus per-OSC offsets. Pure accumulation; curves/clamps are applied
   per target afterwards.
3. **Pitch**: global `Frequency` offset (octaves) + per-OSC pitch offsets,
   clamped to ±4 octaves (`kMaxPitchOct`); the pitch envelope multiplies
   osc + wavetable + sub (not Karplus — its string length is fixed at pluck
   time). With a CROSS MOD RATIO set (21.15, not in SYNC) the consumed SRC then
   runs at DEST's frequency × the ratio × its own matrix pitch instead of its own.
4. Apply generator-target mods (wavetable pos/amp/…, sub/noise/sampler level,
   Karplus amp/damp/stretch, per-OSC detune/feedback/voices/amp).
5. **Mix the generators into the per-channel bus via equal-power panning**
   (`addPanned`), in this order: [cross-mod](Glossary.md#crossmod) branch
   (FM: OSC A modulates OSC B's phase, only the carrier is emitted; RingMod:
   `a·b·2`; otherwise all three OSCs additive — SYNC (21.16) too, where a
   clock phase at SRC's undetuned pitch restarts DEST's phases at the exact
   time inside the sample, `Oscillator::hardSync`) → noise →
   [Karplus](Glossary.md#karplus) → [wavetable](Glossary.md#wavetable) → sub →
   [sampler](Glossary.md#sampler) (stereo sample sets render as two placed
   sub-sources `PanSamplerL/R`; a multisample set's zone — key range + own
   root — is picked per voice at note-on, Story 12.2; the optional STRETCH
   mode decouples pitch from time via a per-voice vendored Signalsmith
   Stretch instance — configured in `prepareToPlay`, allocation-free in
   `process` — Story 12.3) → **GRAIN** (`DSP/GrainEngine.h`, Story 17.1: a
   per-voice pool of 32 Hann grains on the zone the sampler picked at note-on,
   own pan pair `PanGrainL/R`; grains per second scheduling, pool-full drops
   the new grain, per-grain pitch drawn uniformly over `ScaleMask.h` degrees;
   scheduling runs through the release — the voice ADSR shapes the cloud.
   KEY, Story 17.2: the grain rate is the played note's frequency and the
   content is not transposed — pitch-synchronous granular / FOF, the sample's
   formants stay put; the rate follows the glided ratio per sample like the
   oscillators do).
   With **HQ** (21.16, `mixOversample`) the SRC / DEST pair is computed in eight
   inner steps per sample (`Oscillator::renderSteps`, `DSP/PairDecimator.h`) and
   each emitted source goes through its own 255-tap decimator. That filter is late
   by exactly 15 samples, so all other generators are panned into a second bus that
   is delayed by the same 15 before the strips. FB still reads one and two *host*
   samples back. The pair and its rates are derived every block; a change of SRC,
   DEST, MODE or the switch clears the filters.
6. Global amplitude tremolo, then the envelope/gate gain.
7. **Per-channel effect chain** — each output channel owns a full
   `ChannelStrip`, so a left-panned generator also reverberates left:

   ```
   applyFxMods → wavefolder → ×ampGain → comb → filter → formant → vocoder → ×envGain
   → distortion → bitcrusher → phaser → chorus → delay → reverb → clamp(±1)
   ```

   VOCODER (Story 21.19, `DSP/VocoderBank.h`) has two halves. The word's side - the recording
   through the band-pass bank into one level follower per band - runs once per layer and block in
   `PatchEngine::analyseVocoder`, before the voices render; it also owns the word's clock (a key
   that arrives while none is held starts the word; the HOLD drone starts it but holds nothing
   open; a pattern lane starts it with its first note only). Each strip runs the same bank over
   the voice's sound and sums the bands at the word's levels. Off, at MIX 0, with no set and with
   a set that is missing or still being fetched the strip is not touched.

   REC (standalone only) takes the word from the microphone outside the engine. In the app the
   instrument has no input bus, so the app's own audio device never delivers an input sample;
   `Takes::MicInput` (`Audio/MicInput.h`) opens a device manager of its own with one input -
   Windows' default recording device - for the length of a take and closes it again. That
   device's callback thread does one thing: `Takes::Recorder::process` copies the block into
   memory reserved before the take (no allocation, no file; two atomics carry the write position
   and the block's peak to the readout). Everything else is the message thread
   (`Takes::Service`, `Audio/TakeService.h`, reached through `VocoderPort`): opening, a 10 Hz
   timer that ends the take at 60 s or when the device goes away, and - after `close()` has
   returned, so no callback is running - trim, level to -3 dBFS, the 24-bit WAV into
   `Samples\Vocoder` and the load into the sample store. One take at a time for the instrument.

   LIVE (Story 21.20, `vocoderLive` per layer) puts a voice that arrives now in the word's
   place: `Vocoder::Analysis::processLive` runs the same bank and followers over one mono block
   of it, in every block while LIVE and the module are on (keys or not), with no clock. Where
   the voice comes from depends on the wrapper:
   - **Plug-in:** the processor has an input bus, 'Sidechain' (stereo, off by default, `kAux`
     for VST3 through `getVST3ClientExtensions`). `processBlock` takes the input's channels as a
     mono mean BEFORE `buffer.clear()` - they are the channels the output is written to - and
     never passes them on (`processBlockBypassed` clears too). Bus off = no voice = the layer
     plays dry.
   - **JASS app:** no input bus (`jassBuses()`): JUCE's standalone would offer it in the Audio /
     MIDI dialog and keep a ticked input open. `Takes::LiveMic` (`Audio/LiveMic.h`, owned by the
     processor, message thread, 5 Hz) holds a tap of the app's one microphone exactly while a
     layer has VOCODER on with LIVE lit. That microphone is `Takes::SharedMic`
     (`Audio/SharedMic.h`, owned by the processor): REC's service in the editor takes a tap of
     it too, the device opens with the first tap and closes with the last, and its callback
     hands each block to both sinks under one lock - which is never held while the device is
     opened or closed (`MicInput::close` waits for the callback). Its callback thread only pushes into `Vocoder::LiveFeed`
     (`DSP/VocoderLive.h`): a ring allocated once, one writer, one reader (the audio thread),
     linear resampling from the microphone's rate to the instrument's, the read speed trimmed by
     up to 0.5 % to hold two microphone blocks plus one instrument block between the two clocks.
     Until the microphone is open the voice is silence (a key waits, it does not sound raw); a
     microphone that does not open leaves the layer dry; nothing is written to a parameter.
     While the processor is suspended (an agent's offline render) the feed is not read and the
     voice is silence, whatever the microphone does.

   The bars (Story 21.20, `UI/VocoderBars.h`) show and shape what the voices read. The analysis
   multiplies each band's level by that bar's gain as it writes the block (the follower itself
   stays the voice's) and publishes the block's last levels in 24 atomics for the display. The
   gains are 24 hidden parameters per layer on the 24-band grid (`Vocoder::gainOwner` is the
   table that gives each stored value to one bar at 8 and 16); `analyseVocoder` turns them into
   factors only when one moved. The module's RESET reaches them through the bind's `onReset` /
   `onPresetReset`, because the frame's own reset walks the body's knobs.

   FREEZE (`vocoderFreeze`) makes `Analysis::processHeld` write the held levels into every
   sample of the block, with no sibilance - before every path that would let the analysis rest,
   so a frozen layer is never dry. The held colour is state of the layer, not a parameter: the
   audio thread takes it on the parameter's rising edge (`Analysis::hold`; nothing, if the
   analysis stood still) and publishes it in atomics of its own; a loaded one comes in through
   other atomics and a serial (`PatchEngine::setVocoderHeld`), so neither thread writes what
   the other writes. It is saved while FREEZE is lit (`Vocoder.Held` / `HeldBands`,
   `VocoderHeld` in the plug-in state).

   LIVE's voice, from a host and from the app alike, passes `Vocoder::LiveLevel` first, which brings it to the level a word has (the loudest it
   has been, held; frozen in silence; limited to +/- 8), once for both layers.

   CHORUS (Story 21.18) has two types: Chorus (one modulated copy) and Ensemble (three delay
   lines, the string machine). The Ensemble's phase is one clock per layer
   (`PatchEngine::ensemblePhase`), running always at RATE; a voice takes it at note-on.

**[`DSP/ChannelStrip.h`](Glossary.md#channelstrip)** is the channel-agnostic voice bus:
`kMaxOutChannels = 2` (a later surround phase raises it),
`kNumPanGenerators = 14` (OSC 1–3, SUB, NOISE, KARPLUS, WAVETABLE, SAMPLER L/R, GRAIN L/R, and
the OSC DUAL second instances OSC 1B–3B, placed by the voice only while a pair runs, Story 21.2),
`positionToGains()` returns 1.0 for mono (byte-identical legacy path) or
equal-power cos/sin for stereo. The voice's legacy single-channel FX members
are reference aliases onto `strips[0]`, so all pre-stereo code paths still
compile against channel 0. Delay and reverb are **per voice**, not bus sends.

### 4.3 Bus processing (`SynthyProcessor::processBlock`)

Stage order after the housekeeping (HOLD drone, tempo resolve from host
BPM or the MASTER TEMPO knob, arp MIDI rewrite, glide):

1. `synth.renderNextBlock(...)` — all voices mix into the buffer. Then the **box**
   (AD-15) renders dry into the same buffer: `perc.processBlock` (the drums). It
   does not pass through a voice or its effects. (The BASS box, the second one,
   was removed 2026-11-23 — layer B plays the bass.)
2. Advance the four `uiLfos` → `lfoDisplayValues[]` (these feed the mod rings
   and the global mod path — "ring == audio"). Since Story 20.1 a `uiLfos[i]`
   is also THE instance of LFO i when its GLOBAL latch is on: every voice reads
   its value (handed over before step 1, so one block behind, and ramped across
   the block inside the voice) instead of its own per-voice LFO.
3. **Compressor** (feed-forward, stereo-linked peak detector) on the summed mix.
4. **StereoWidth** (Lauridsen complementary comb, mono-compatible) — only in
   **Pseudo-Stereo** mode.
5. **BinauralRoom** (ROOM early reflections) — only in **Kunstkopf** mode,
   reset on mode entry.
6. **Master volume** via `applyGainRamp` (zipper-free under modulation).
7. **WaveformCapture tap — the very last stage**: the oscilloscope and
   spectrum show the true final output, after everything including master
   volume.

### 4.4 Spatialization (STEREO output stage)

[`OutputMode`](Glossary.md#outputmode) (must match the STEREO module's choice
order): `Mono = 0`, `PseudoStereo = 1` *(default)*, `StereoPan = 2`,
`Binaural = 3`, `Kunstkopf = 4`.

- **Mono / [Pseudo-Stereo](Glossary.md#pseudo-stereo)** reproduce the historic
  engine byte-identically (voices render one channel; the Haas widener runs on
  the bus).
- **Stereo-Pan**: true amplitude panning per generator (equal-power).
- **[Binaural](Glossary.md#binaural)** (`DSP/BinauralPanner.h`): parametric
  headphone 3-D per generator per voice — fractional-delay
  [ITD](Glossary.md#itd) (≤ 0.9 ms), [ILD](Glossary.md#ild) (far ear
  ≈ −16 dB), 700 Hz head-shadow lowpass, 1 ms slew.
- **[Kunstkopf (HRTF)](Glossary.md#kunstkopf)** (`DSP/HrtfPanner.h`): real
  out-of-head placement by convolving each generator with a measured
  **[MIT KEMAR](Glossary.md#kemar)** head impulse response
  ([HRIR](Glossary.md#hrir), 128 taps, 19 azimuths × 5°, embedded in
  `DSP/KemarHrir.h`; static-sized, two dot products per sample, kernel chosen
  once per block).
- **[ROOM](Glossary.md#room)** (`DSP/BinauralRoom.h`): a shared binaural early-reflection stage on
  the bus (6 non-harmonic prime-delay taps, 8–24 ms, rendered through lateral
  KEMAR ears) that externalizes the headphone image. The knob is a 5-detent
  macro (wet −3…+6 dB × damping 5→10 kHz), level-neutral via per-detent
  measured constants; the **centre detent is the ear-tested optimum**.

Both per-voice spatial renderers exist as one instance **per generator per
voice** (`binaural[kNumPanGenerators]`, `hrtf[kNumPanGenerators]`).

---

## 5. Modulation architecture

### 5.1 Sources, slots, targets

- **Sources** (`DSP/ModMatrix.h`, append-only):
  `ModSource { LFO1, Envelope, Velocity, LFO2, LFO3, LFO4, ChaosX, ChaosY, ModWheel }` —
  `kNumSources = 9`. The envelope source is gated by the ADSR module enable;
  [velocity](Glossary.md#velocity) is captured in `startNote`. `ChaosX` / `ChaosY` are the one
  global Lorenz attractor; `ModWheel` (Story 22.2) is MIDI CC 1 as 0..1, read from the block's
  buffer in `processBlock` (channels 1–11), global like Chaos, smoothed by time inside the
  voice (20 ms, not per render call — the wheel's own CCs split the block into several) and by
  one pole for the master-bus targets, not reset by a preset load and tied to no module. RANDOM
  never rolls it. CC 121 zeroes it and recentres the bend; a change of the enabled MIDI inputs
  recentres the bend.
  [LFOs](Glossary.md#lfo) have **no built-in target** anymore — they modulate
  exclusively through [matrix](Glossary.md#modmatrix) slots (`kNumLFOs = 4`,
  `DSP/LFO.h`).
- **Slots**: `ModMatrixConfig::kNumSlots = 8`. A slot is
  `{source, target, oscIndex, amount}` (bipolar amount); slots **stack** —
  multiple sources on one target sum.
- **Targets**: the X-macro table `JASS_MOD_TARGETS` in `DSP/ModTargets.h` is
  the single flat vocabulary (~59 entries) generating the
  [`LFOTarget`](Glossary.md#lfotarget) enum, persist names, labels and
  enable-param IDs. **Append-only** — indices are persisted in presets and
  [DAW](Glossary.md#daw) state.
- **Catalog**: `DSP/ModMatrixCatalog.h` (`ModDest`) provides the two-step UI
  vocabulary **MODULE → PARAM** (max 9 params per module, `kMaxParams`).
  Per-OSC modules carry `oscIndex 0..2` (only that oscillator moves); "Alle
  OSC" carries `-1` (classic global behaviour).

### 5.2 Per-voice application

`applyToVoice` resolves each slot's `(module, param)` to an `LFOTarget` +
`oscIndex` per block; the voice accumulates per sample
(`modMatrixAccumulate`) and applies each active target **once** with its own
scale + clamp — generator targets on the shared generators, FX targets per
channel strip. A guard mask (`tActive[]`) guarantees the default state is
byte-identical: inactive targets are never touched.

### 5.3 Global (block-rate) application

STEREO / MASTER / COMPRESSOR run on the summed bus, so their routings cannot
be applied per voice. `processBlock` accumulates them into a `gMod[]` array
from the previous block's `lfoDisplayValues` (one-block latency, deliberately
matching the ring feed). **Only global sources** drive global targets — the LFOs, Chaos X / Y
and Mod Wheel; velocity and envelope have no single global value. Consumers: master volume (ramped),
master tempo (±90 BPM), compressor parameters, stereo width/time.

### 5.4 Auto-enable coupling

An active slot auto-enables its **source module** (LFO n / ADSR) and its
**target module** (via `ModDest::enableIdOf`). The `matrixAutoEnabled` map
records which modules *we* switched on, so auto-disable never turns off
something the user enabled manually. The CROSS MOD sibling
(`syncCrossModEnables`) keeps both operands on while cross-mod is active
and switches CROSS MOD off when a used operand is disabled. Since 21.14 SRC can
be the WAVETABLE: its operand enable is `wavetableOn` (the 7th coupled id per
layer). The two memories (`crossModAutoEnabled`, `matrixAutoEnabled`) stay
separate, but the parameter is shared — removing the last matrix WAVETABLE
routing switches it, and with it CROSS MOD, off; CROSS MOD off undoes a
`wavetableOn` it enabled even while the matrix uses it (as for `oscOn`). Both
run on the message thread only (see [§3.2](#32-parameterchanged-deferral)).

### 5.5 Live [mod rings](Glossary.md#mod-ring)

`rack::LiveModFeed` carries one value per target (`byTarget[kCount]`) plus a
per-OSC matrix (`osc[3][kOscRingSlots]`). The editor's 30 Hz timer builds the
feed from `lfoDisplayValues`, the Chaos snapshot and the Mod Wheel value (Env/Vel need a
sounding note and light no idle ring) and fans it out through `Rack::updateLiveFeed` →
`ModuleFrame::updateLiveFeed` → `SynthySlider::setModAmount`. Per-OSC routings
light only the targeted oscillator's knob.

---

## 6. State & persistence

**APVTS is the hub.** Everything else hangs off it:

- **[LiveState](Glossary.md#livestate) (Standalone only)**: the processor is a `ValueTree::Listener`;
  any change sets `liveDirty`, a 1.5 s timer debounces
  `PresetIO::saveToFile(liveStateFile())`. On startup:
  `migrateLegacyAppData()` → seeding → `convertOldPresets` → LiveState load →
  an async re-load so LiveState wins over the JUCE standalone wrapper's own
  restored state (`JASS.settings`). In a plugin host all of this is skipped —
  the host owns project state.
- **"Current State" detection** is a value-compare against a snapshot
  (`markPresetClean` / `isPresetModified`), deliberately **not** a change
  listener (APVTS tree callbacks are asynchronous and would race the
  clear-after-load).
- **[Rack layout](Glossary.md#racklayout)** is one JSON string property `"rackLayout"` on `apvts.state`
  (written only when non-default) — so `getStateInformation` carries it in the
  DAW state for free, and `PresetIO` mirrors it into the preset as a nested
  `"RackLayout"` field.
- **VST3 state**: `getStateInformation` = `copyState → XML → binary`;
  `setStateInformation` first runs the idempotent XML migration for pre-v5
  matrix parameters, then `replaceState` + `markPresetClean`.
- **VST3 parameter view** (2026-10-10): one unit per rack module
  (`AudioProcessorParameterGroup`, id = module id, name = module title), the
  units ordered by rack zone and then title (`Modules::createParameterLayout`;
  the specs' registration order in `all()` is unaffected — and since Cubase
  orders units by their numeric id, which JUCE hashes from the group id, each
  group id carries a `#<n>` suffix chosen so the hashes ascend in that order);
  parameter names are `"<title> <hostName|uiLabel|persistKey>"`; the internal
  LFO `Target` is registered **not automatable**. The sequencer patterns are no
  parameters at all since 18.5 (AD-14): the STEP SEQ figure and the PERC grid
  live in `PatternStore` and ride in the DAW state as one `<StepPattern>` /
  `<PercPattern>` element each; `setStateInformation` folds a pre-18.5
  project's cell parameters into the store once. A host sees ~150 parameters. VST3 parameter ids are hashes of the APVTS ids and
  unchanged, so edits saved with earlier builds keep loading. Whether a host
  hides non-automatable parameters or shows units as folders is the host's
  call (Cubase does both; Bitwig flattens the list).
- **Preset format**: nested JSON per module,
  [`PresetIO::kFormatVersion = 12`](Glossary.md#formatversion),
  load = *factory-reset everything first, then layer the file on top* —
  missing fields land on factory defaults. [Migration](Glossary.md#migration) chain v<3 (flat) → v3
  (nested) → v4 (LFO target folded into slots) → v5 (DEST split
  MODULE + PARAM) → v6 (catalog A→Z param remap), with backups to
  `%AppData%\JASS\PresetsBackup`; v7–v10 changed the *spelling* of the
  step, lane and slot arrays and write every field, and need no value
  migration; v11 grouped the file by Instrument / LayerA / LayerB, v12 moved
  STEP SEQ and ARP into the layers. Details: [`JASS_Preset_Format.md`](JASS_Preset_Format.md).

Side channels the module specs deliberately do not cover: `RackLayout`
(above), `Sampler.File` (sample set referenced **by name**, re-resolved on
load — since Story 12.2 the name may also resolve to a multisample subfolder
`Samples\<SetName>\`; since 12.6 the resolution is handed to the background
loader instead of decoding inline), `Perc.File` and `Vocoder.File` (PERC's
kit and VOCODER's word, by name the same way; a name that is not in the
library is kept and shown as '(missing)', the module stays silent - Story
12.8), and `PresetBanks.json` (F1–F12 assignments — a global app setting,
not part of any preset).

One preset-authoring trap worth naming: picking a mapped set BY HAND in the
SET combo runs `oneShotForMappedSet`, which sets MODE, STRETCH, ENVELOPE,
output mode and — if REL is still 0 — a release time. **A preset load
deliberately does not run it**, so a sampler preset must carry `Release`
itself where its `.sfz` does not supply `ampeg_release` on every region
(Splendid has it on its six lowest regions per layer only; Salamander on all
of them). Without it the notes cut off at note-off.

**A held note (Story 12.9).** A zone may carry the recording's own sustain
loop (`SampleZone::loopStart / loopEnd`, from the `.sfz` opcodes or - when
the `.sfz` says nothing - from the WAV's `smpl` chunk; never for a single
file or a folder set). Only **MODE Sustain** plays it: the note starts at
frame 0, repeats the loop without a crossfade for as long as the voice
lives, and ignores START / END. Loop and Rev-Loop keep their meaning
(START..END on the shared clock) and ignore zone loops, so PERC - which
plays One-Shot - never hangs on one. The reader (`SampleMapping.h`)
resolves `#include` with sequential `#define`, keeps `<global>` /
`<master>` / `<group>` apart, and returns an `SfzReport` of what it did
not play; `JASS_Render --check-set` prints it. `group_volume` /
`master_volume` are carried in the entry but **not applied** - they would
rebalance the installed drum kit, which is a decision for the ear. LOAD of
an `.sfz` that is not self-contained writes a resolved copy
(`PresetIO::copySfzResolved`). The same pick-rule trap applies: a preset
load does not set MODE Sustain, the preset carries it.

**Level, ends and the loop clock.** A set is levelled once when it is
loaded (Story 12.14): one gain per set brings its loudest zone (peak times
its `volume=`) to -1 dBFS, upwards only and by 40 dB at most
(`SampleSet::getLevelGain`); GRAIN plays the set at the same gain. An
`.sfz` `volume=` is taken as written, without a limit of ours. MODE Sustain
is offered only while the set brings loops. A recording played once fades
over its last `kXfadeSamples` (~6 ms); a voice whose envelope has run out
ends its recording (`SamplePlayer::silence`), so nothing of it is blended
into the next note, and a retrigger blends the old material at the gain it
had. Loop / Rev-Loop follow one clock per layer (`PatchEngine`, anchored on
the zone C4 plays). With STRETCH every zone walks its recording in that
zone's time (`loopFit`), so all keys of a set end and repeat together; tape
cannot (length and pitch are one thing there) and keeps the resync alone.
The resync at a wrap aims at the engine's feed - the heard place plus the
engine's ~60 ms lead - and a clock parked because no key is held is not a
wrap. Switching STRETCH under a sounding note pre-rolls the engine and
carries the step between the two regimes on as a remnant of ~5 ms.

---

## 7. UI architecture

### 7.1 Editor & rack

`SynthyEditor` = header band (SAVE/LOAD/RANDOM/RESET, preset name, spinning
3-D title, language combo, MODULES button) + the `rack::Rack` body. Fixed
design width **1920 px** (`kDesignW`); the height follows the visible rack
(`refitHeight()`); the whole editor carries one fixed scale as a transform
(AD-12, Story 7.9).

Where that scale has reached its floor and the rack is still too high, the
editor stops at what the display gives and the rack rolls inside its clip
(`UI/RackScroller.h`, Story 7.7): a clip, one scroll bar in the editor's right
margin and a y offset - deliberately no `juce::Viewport`, which takes Up /
Down while its bar shows. The rack keeps its width and its full height;
`refitHeight()` sets that height on every call. `WheelClaim` (same header)
gives one wheel gesture one meaning: the event that rolled the rack claims the
wheel for the rack for 350 ms, the event that turned a knob claims it for
knobs (`SynthySlider::mouseWheelMove`, `ModuleFrame::touched`). What the
instrument brings on screen is rolled into sight by
`SynthyEditor::scrollModuleIntoView` (`Rack::onModuleRevealed`, the Record
hooks of STEP SEQ and PERC, the controller's mark).

A zone folds to its header (Story 7.8): the zone's title is a button
(`Rack::zoneFoldButton`), and `Rack::layout` lays out no frame of a folded
zone. The fold is the player's *wish* per zone (`foldWish`); it shows while the
zone has a band and - INPUT only - while a keyboard device is there
(`setInputFoldable`, polled by the editor's tick from
`SynthyProcessor::anyKeyboardDevice`; hosted: always). It is not layout: the
model, the state and the presets do not know it, and it is persisted by the editor in
Settings.json (`FoldedZones`) whenever `Rack::onFoldChanged` fires. Every path
that can show a module measures 'newly shown in a folded zone' against a
snapshot (`shownKeys` / `unfoldNewlyShown`) and drops the wish - except the
start-up restore and a host's state hand-over (`reloadLayoutFromState (false)`).
A folded frame is not visible, so everything that reads 'the frame shows'
rests by itself (the controller's frame list, HOLD, a STEP SEQ cursor); it is
kept out of 22.23's view-hidden list, which means 'the other layer's view
hides it'. The keys' focus has a home: the screen keyboard while it shows and
plays, else the editor itself (`keyboardHome` in the tick).

**One fixed scale (Story 7.9).** The scale is the installation's: Settings.json
`UiScale` (0.5 .. 1.0; written by the `<<` / `>>` buttons in steps of 0.6 .. 1.0 -
they sit in the standalone's title bar beside KEYS' counterpart at the right
end, in a DAW in the header row) or, without one, the start value `1.2 / display scale`, clamped -
the same physical size on every display up to the design size (0.8 at 150 %,
1.0 at 100 %). The scale in force is `min (wish, display width / 1920)`.
Nothing of the rack enters. It is settled at the first refit with a window on
a display and then stands: a move to another display changes the height the
display gives and the width cap, not the wish; a click on a scale button is
the one thing that moves it (and, in the standalone, moves the window so the
button stays under the pointer). Until 7.9 the scale was derived from the
height of every module that may appear (`Rack::maxHeight`, gone), with a floor
of 1 : 1 physical pixels - every module made visible shrank the type. A rack
too high for the display at the fixed scale scrolls (7.7). The editor's floor
is 640 design px, what the help panel needs.

The MODULES panel shows what the current selection costs against what the
display gives at that scale (`Rack 1608 / 1531 px · scale 0.80 — scrolls`).

The **[Rack](Glossary.md#rack)** owns all placement (AD-2): a proportional
**30-column** grid (`kDefaultCols`) × rack-unit rows (`kHu = 114 px`). The
grid went 24 → 30 with Story 7.3, hand in hand with the design width
1520 → 1920: that keeps a column at ~53 px, so **no module changed physical
size** — size classes are absolute column counts — while six more columns per
row pack the rack two rows shorter (measured: 1980 → 1608 px). Height was the scarce dimension; width was idle. Only the full-width
modules had to follow, `W24 → W30` (MOD MATRIX, KEYBOARD).
[Zones](Glossary.md#zone) (append-only enum, persisted by name):
`Generators, Modulation, Processing, Visualization,
MasterBus, Input`. Zone headers are *derived* — a zone renders iff it has a
visible module — and carry enable (group bypass "with memory"), reset and info
controls. The layout model (`RackLayoutEntry {id, zone, position, visible,
alignRight}`) is the single source of placement truth; `layout(width, apply)`
is the one packing path, also used for `preferredHeight()`.

Two invariants keep audio and visibility consistent:
`enforceHiddenDisabled()` (a hidden module must never be audible) and
`revealEnabledModules()` (a module a loaded preset left enabled must be
visible). On an explicit preset load — not the start-up LiveState restore —
`hideUnusedModules()` adds the converse: a module the preset leaves switched
off is hidden, so the rack shows exactly the patch. Exempt are the MASTER BUS
and INPUT zones and the visual-only displays, whose visibility stays the
player's choice. A stored `RackLayout` therefore decides zone, order and
alignment; for the patch modules visibility follows the enable.

Resets live on two separate axes (maintainer's model, 2026-10-03). *Content*:
a module's ↺ (`ModuleFrame::doReset`) and the header's RESET, which is every
module's ↺ at once (`Rack::resetAllModules` after `resetToDefault`) and does
not touch the layout beyond revealing what Init switches on. *Arrangement*:
the MODULES menu's reset (`resetLayout`) and the zone ↺ (`resetZone`), which
restore the *default layout* (the zone ↺ also the factory enable state) —
never knob values. The default layout is data, not code:
`%AppData%\JASS\RackLayout.json`, grouped by zone — `{"GENERATORS":
[{id, vis, alignR}, …], …}` in rack order, one module per line, the list order
being the position (the flat `{id, zone, pos, vis, alignR}` list from before
2026-10-03 still loads). The descriptor `defaultVisible` flags only seed that file on first run
(`Rack::defaultLayoutToVar`); afterwards the editor merges the file over the
seed by id (`Rack::setDefaultLayout`), so a module the file predates keeps its
descriptor default, and "Save as default" in the MODULES panel adopts the
current rack (`Rack::adoptCurrentAsDefault` → `onDefaultLayoutChanged` →
file). Which modules the stock rack shows is therefore editable without a
compiler (maintainer's rule, 2026-10-03).

### 7.2 ModuleFrame & descriptors

[`ModuleFrame`](Glossary.md#moduleframe) renders one
[`ModuleDescriptor`](Glossary.md#moduledescriptor): header (status LED, title,
optional enable toggle, reset ↺, info ⓘ) over a slot-flowed body. The frame
**owns all APVTS [attachments](Glossary.md#attachment)** (AD-6) — the editor
declares no per-control attachment members. A module's enable state comes from
up to two sources combined by AND: a real enable parameter and/or a derived
[`enabledWhen`](Glossary.md#enableparam) predicate (which may only read APVTS,
AD-9). [Size classes](Glossary.md#sizeclass) are named by grid footprint
(`W{cols}H{rows}`); one data table (`sizeClassSpec`) defines them all, and
every knob is the single standard 46 px size.

The full descriptor vocabulary and rendering pipeline are documented in
[`MODULE_SYSTEM.md`](MODULE_SYSTEM.md).

### 7.3 Help & localization

Per-module and per-zone help: markdown files `Resources/{EN,DE}/<id>.md`,
embedded via one `juce_add_binary_data` target per language,
`HelpTextStore` maps filename stem → id, EN is the base/fallback language.
One shared movable `HelpPanel` (not a CallOutBox — it must survive outside
clicks and be draggable); a small `MarkdownRenderer` supports paragraphs,
headings, bullets, bold/italic/code. The UI language is a global app setting
(`ui-language.txt`).

The panel **opts out of the editor's scale** so its text keeps its
true size (at 0.65 the 14 pt body type rendered at ~9 pt). Two things follow
from that, both easy to get wrong: JUCE transforms a component's *whole*
bounds — position included — so the wanted position must be fed in as its
pre-image (`placeHelpPanel`, the same trick JUCE's own `setCentrePosition`
uses); and a magnified panel no longer fits everywhere, so a long text first
gets a **wider** panel (340 → 760 px, fewer wrapped lines) and scrolls inside
its viewport only if it is still taller than the window.

### 7.4 Customization & preset bank

- **MODULES panel** (`RackCustomizePanel` in a CallOutBox): show/hide modules
  and zones (visibility ↔ enable coupled on the transition: hiding disables,
  revealing restores the *factory default* enable; a module's `showsWith`
  brings the modules it names along), drag to reorder (the list's order is
  the rack's; the seed is A to Z per zone, `Rack::seedOrderByName`), drag
  across a zone header to move zones, L/R alignment tags, "Reset layout".
- **Long lists** (Story 7.10, `UI/rack/SearchList.h`): a combo with 13 or
  more items opens as a modal search list, a child of the editor - typing
  narrows it to the items that contain the text, group headings (Story
  12.12) stay as rows that cannot be picked. The MODULES panel uses the same
  filter.
- **[PRESETS bank](Glossary.md#preset-bank)** (`PresetBankPanel`, 12 slots): F1–F12 — single press loads,
  double press assigns; stored globally in `PresetBanks.json`, F1–F12
  pre-assigned to shipped demo presets.

---

## 8. Extension seams (where to grow the engine)

| You want to… | Seam |
|---|---|
| Add a module / parameter | Spec system — recipes in [`MODULE_SYSTEM.md`](MODULE_SYSTEM.md) §10 |
| Add a mod-matrix destination | `ModTargets.h` + `ModMatrixCatalog.h` (append-only) + one apply site |
| Add an LFO | `kNumLFOs`++ (`DSP/LFO.h`) + append a `ModSource` + one `kLfoSourceIdx` entry |
| Add a matrix slot | `ModMatrixConfig::kNumSlots` (specs generate the params) |
| Surround output | `kMaxOutChannels` 2→N, `positionToGains` N-channel branches, `isBusesLayoutSupported`, extend `OutputMode` (documented Phase-B seam from Story 10.1) |
| Add a pannable generator | `kNumPanGenerators` + `PanGen` entry (**struct size grows → clean rebuild**, see DEVELOPER_GUIDE.md §10) |
| Add a UI language | `Resources/<LANG>/` + one CMake target + one `registerLanguage` line |

---

## 9. Design decision record

The formal architecture spine lives at
`_bmad-output/planning-artifacts/architecture/architecture-JASS-2026-06-28/ARCHITECTURE-SPINE.md`
(AD-1…AD-16). The rules that follow from these decisions — what a change,
and above all a pull request from outside, must keep — are collected with ids
in [`PRINCIPLES.md`](PRINCIPLES.md). One-line summaries:

| AD | Decision |
|---|---|
| AD-1 | One generic `ModuleFrame` + declarative descriptor — a module is data, adding one is a data change |
| AD-2 | The Rack owns all placement on a fixed proportional grid × rack units; a module declares only its size class. The vertical unit is a **quarter** row (21 px) since Story 7.4, and a size class states its grid height (`heightUnits`) separately from its content rows (`units`) |
| AD-3 | **One knob size for the whole rack** — `KnobSize::Standard` = 40 px, capped by its cell exactly as `kComboW` caps a combo; module row heights are derived FROM it (79 px per knob row), not the reverse (Stories 7.5, 7.4) |
| AD-4 | Fixed descriptor/control vocabulary (`Knob/Combo/Toggle/Action/FileAction/Caption/Display`), guarded display transforms, declarative combo refresh |
| AD-5 | Graphic displays are ordinary `Display` body elements; disabled modules dim the whole body via a frame overlay |
| AD-6 | The frame owns parameter binding — all APVTS attachments live in `ModuleFrame` |
| AD-7 | One shared `SynthyLookAndFeel`; `SynthySlider` is the only knob |
| AD-8 | Mod rings are declarative (`modTarget` on a Knob); one editor timer reads processor atomics |
| AD-9 | Cross-module coupling **only** through shared APVTS |
| AD-10 | `RackLayout` model (id/zone/position/visible) is the single source of placement truth; customization is a reorderable list panel |
| AD-11 | Layout persistence is append-only, default-on-missing, no format bump |
| AD-12 | Width fixed (1920 px), height follows the visible rack; one fixed scale - the installation's `UiScale` or the display's start value, capped by the display's width, never derived from the rack (7.9); a rack too high at that scale scrolls (7.7) |
| AD-13 | **Multitimbral = DAW + plugins, not a host inside JASS.** JASS plays one instrument on the keyboard — two layers since AD-16, plus the PERC box of AD-15; further voices of music are several plugin instances on several DAW tracks. The DAW is Waveform 14 (Tracktion Engine + JUCE, the same stack). In a host the MASTER module is off: mute, level and tempo belong to the DAW. The plugin line is to become a family of single-purpose sound modules (rough plan, not scheduled), named so they show their JASS origin; today **JASS** names the standalone and the VST3 plug-in (maintainer 2026-12-20) |

| AD-14 | **Sequencer patterns are content, not parameters.** The STEP SEQ figure (768 × pitch/on/accent/gate) and the PERC grid (8 × 768 since Story 16.4) leave the APVTS and live in a `PatternStore` the engine reads lock-free; a host sees ~150 parameters, not ~4000. Presets, DAW state and LiveState carry the patterns as data blocks; the rack binds step knobs and grid cells to the store, not to parameters |
| AD-15 | **Partly superseded 2026-11-23:** the BASS box is removed — layer B, played by its own STEP SEQ, is the bass (AD-16); PERC stays the one box and the rule below still describes it. **A fixed box may play beside the patch — PERC's rule, generalised (decided 2026-11-08, Story 20.2).** The keyboard plays the patch (two layers since AD-16). Besides it, a *box* may sound if it has its own small engine at processor level, no part selector, sums dry into the master bus at PERC's point, and runs from its own sequencer (or, since Story 22.3, the controller's pads), never from the keyboard. ~~Two boxes are the limit: PERC and BASS~~ — since 2026-11-23 PERC (drums) is the one box. A further box or matrix targets into a box stay out, and so does a third layer (AD-16) — that music is DAW tracks |
| AD-16 | **JASS is bitimbral (decided 2026-11-11, Story 21.3): two identical layers, one rack.** Every patch module exists twice, layer A (today's ids, untouched) and layer B (the same specs, ids prefixed `b`), each with its own voice pool; the A / B / A+B selection (LAYERS) decides which layer the rack shows, edits and hears; A+B shows every module either layer uses. STEP SEQ and ARP are patch modules too — each layer its own, playing that layer (Story 21.8). Instrument modules (MASTER bus, PERC, CHAOS, displays, keyboard, preset bank) stay single and serve both. SPLIT (on/off at the keyboard) from one keyboard. A preset is instrument + layer A + an optional `LayerB` object; old presets are layer A with B off. Supersedes AD-13 (a) for two layers; songs with more voices stay DAW tracks |

### AD-13 in more detail (decided 2026-10-05)

- **What was rejected.** (a) Parts inside one JASS (*superseded for exactly two identical layers by
  AD-16, 2026-11-11*): N engines behind one APVTS, prefixed
  parameter ids, a part selector in a 1920 px rack, a global ARP/SEQ/PERC/GLIDE made per-part.
  (b) JASS as a plugin host: a small DAW of our own (scanning, editor windows, latency, routing).
  Both buy with the simplicity of JASS what a DAW already has.
- **What was chosen.** JASS renders as a VST3 instrument; a DAW owns tracks, mixer, song, tempo
  and transport. Validated in the Tracktion Engine DemoRunner and in Waveform 14 (two instances on
  two tracks, host tempo, edit round-trip, host-side mute). Waveform runs on Windows and, since
  September 2026, Linux, where its Pro features are free. Fallback if Waveform ever blocks: the
  engine is GPL and a thin JUCE front end of our own loads the same `.tracktionedit` files.
- **MASTER in a host.** Rendered as a disabled, locked module. The engine ignores `masterOn`
  (always on) and `masterVol`, the tempo is the host tempo, and the `MasterVol` /
  `MasterTempo` mod targets are dead. The host gain is a **fixed pad of 0.5 (-6 dB)**, VOL's
  default, not unity (2026-11-04): every preset so far sits at VOL 0.5, so unity put each one
  6 dB hotter in a DAW than in the standalone and the Init stack peaked at +7 dBFS. With the pad
  a patch has the same level in both (Init still peaks about +1 dBFS at velocity 100, in both). The stored parameters are untouched, so the same patch
  keeps its mute, level and tempo in the standalone. Consequences accepted: the track fader is
  the one level (a patch with VOL other than 0.5 comes in at the pad, not at its VOL); VOL
  tremolo is a standalone-only effect (route the LFO to the generator amplitudes instead).
- **The plugin family.** *Revised 2026-12-20 (maintainer): the split stays the rough plan below,
  not scheduled; `JASS.vst3` (the whole rack) carries the JASS name for now, and split plug-ins
  would carry names that show their JASS origin. Since 2026-11-23 there is no BASS box, so a bass
  cut would be layer B with its own STEP SEQ (AD-16).* The plan as recorded in 2026-10: the
  present `JASS.vst3` is a transitional build. The target is a set of small, single-purpose instruments cut from the same sources, each its own
  CMake plugin target with its own plugin id, name and module set, so a track reads like a
  hardware rack: one box, one job. The append-only contract applies per plugin id. Two candidate
  first cuts: a **drum machine** from PERC + its kit store + the PERC grid (PERC already runs
  beside the voice straight onto the bus; nothing in it touches the voice, so it is the cheapest
  clean cut); and a **sequenced bass** from OSC 1 + SUB + FILTER + ADSR + GLIDE + DISTORTION +
  STEP SEQ (the DAF line). Names are open; **JASS** is reserved for the standalone.
- **Which DAW.** Waveform 14 was the first host; the purchase decision between Bitwig,
  Cubase and Waveform is still open (2026-11). The running list of candidates, tested and
  rejected, with the reason and date for each, is
  [`notes/DAW_Candidates.md`](notes/DAW_Candidates.md).
- **Sequencers stay in the instrument** for now (STEP SEQ, PERC, ARP): their feel, accent,
  slide, the DAF bass, is the instrument. Exporting them as MIDI-effect plugins is a later
  option, not a plan.
- **The clock is the host's (Story 18.6, 2026-10-19).** In a host, STEP SEQ and PERC derive
  their step from the playhead's position in beats (`syncToHost`: host position in steps modulo
  LEN) instead of their own sample counters, and stand while the host stands. Two instances on
  two tracks therefore agree without talking to each other, and the standalone's quantised entry
  / re-sync between the two modules is simply not needed there (it stays standalone-only). A
  free RATE has no beat to lock to and runs free in the host as well. The zero is not the
  song's start but a per-module anchor in host beats (`percAnchorPpq` / `seqAnchorPpq`,
  2026-10-25): a three-bar figure counted from bar 1 sits at step 0 only every third bar, and
  PLAY at bar 51 began it at its last note. STOP freezes, PLAY continues - the edge moves the
  anchor by the playhead's jump (Bitwig's STOP rewinds to where PLAY started), so the phase
  STOP left behind carries on; the first PLAY of a session starts at step 0; a channel-1
  note-on from silence while the host plays moves the figure's anchor to the note, a note added
  over a held one only changes the root. Session state, not project state. A step the playhead
  lands inside of is chased in its first half, skipped in its second. And the plug-in reports
  an infinite tail: Bitwig's default Suspend mode stops calling a "no tail" plug-in whose input
  and output are silent, which put a PERC track to sleep (it gets no notes) until its window
  was opened.

### AD-14 in more detail (decided 2026-10-10, Story 18.5)

- **The problem.** Every cell of the two sequencer grids is an APVTS parameter: 768 × 4 for
  STEP SEQ, 4 × 192 for PERC — 3840 of JASS's ~4000 parameters. In the standalone that is
  invisible; in a DAW it is the parameter list. Story 18.4 named the cells and flagged them
  not automatable; Bitwig then hides them, Cubase does not (it honours only the VST3 `hidden`
  flag, which JUCE 9 never sets). The maintainer's verdict on the list: the cells are not
  parameters of an instrument at all — a pattern is what you *write into* the instrument, the
  way a 303 keeps its pattern in memory and its knobs on the panel.
- **What was chosen.** A `PatternStore` owned by the processor: fixed-size arrays of
  `std::atomic<int8_t>` / `std::atomic<uint8_t>` per cell, so the audio thread reads exactly
  what it reads today (one atomic load per used cell per block, no lock, no allocation), and
  the message thread writes cells directly. The grids are no longer parameters: the host sees
  the ~150 knobs, switches and combos, grouped by module (18.4), and nothing else.
- **What was rejected.** (a) Keeping the cells as parameters and patching the JUCE VST3
  wrapper to set `kIsHidden`: a patch against a submodule, re-applied on every JUCE bump, and
  the cells would still be parameters in every other format and in the family cuts. (b) A
  second, private APVTS on a dummy `AudioProcessor` that hosts the cells (keeps every
  attachment and spec untouched): two value trees with one id space, a processor that is not
  one, and the "content, not parameter" idea only true at the host boundary. (c) Leaving it:
  Cubase lists 3840 cells inside two folders, and every family cut (AD-13) inherits them.
- **Persistence.** Presets already carry the figure as data (`StepSeq.Steps` array since v7,
  `Perc.Lanes` strings since v9); `PresetIO` reads and writes the store instead of parameters,
  and the flat pre-v7/pre-v9 keys get a small legacy reader of their own. The DAW state and the
  LiveState hold the patterns as two properties on `apvts.state` (the `rackLayout` precedent:
  a property on the tree travels through `copyState`/`replaceState` and through the LiveState
  file for free). A project saved by an earlier build still carries the cells as `<PARAM>`
  elements; `setStateInformation` folds them into the store once, gated on their presence,
  idempotent — the AD-11 migration pattern. No `FormatVersion` bump: the preset file does not
  change shape.
- **Rack binding.** AD-6 said all bindings live in `ModuleFrame`; it still holds. The frame
  gains a second binding kind next to the APVTS attachments: a `PatternCell` source (get, set,
  change-notify) for the step knob, its corner switch (on → accented), its GATE alt row and the
  PERC grid cells. Paging (16.3) becomes index arithmetic on the store instead of string
  arithmetic on parameter ids. The editor hooks (audition, cursor, playhead, note read-out)
  already work on absolute step indices and keep their shape.
- **Behaviour that changes with it.** RANDOM no longer scrambles the figure — it randomised
  every parameter, cells included, which nobody asked for; it now leaves the pattern alone.
  Module ↺ and the header RESET clear the pattern explicitly (an `onReset` on both modules)
  instead of through the parameter loop. The preset-modified flag compares the store too.
  MIDI import/export (`SeqMidiIO`) and the latch read the store; since Story 16.5 that covers
  PERC too (`importPerc` / `exportPerc`, drum MIDI, lane by NOTE, written without the preset-loading bracket).
- **One audio-thread writer (Story 22.10, 2026-11-28).** PERC live recording quantises pad hits
  inside `PercSequencer` (audio thread) and queues them (lane, step, velocity, fixed 256 per
  block); the processor drains the queue right after PERC's block straight into
  `PatternStore::perc` - the same relaxed `exchange` plus `revision` bump a grid click uses, so
  the grid's 30 Hz repaint and the preset-modified check see the hits without a notification
  path. A message-thread write to the same cell at the same moment simply wins or loses, as two
  clicks would; no lock, no allocation. Since then a PERC cell holds the hit's velocity (0 =
  rest, 127 = a click), not a bool.
- **Why now.** AD-13's family cuts start from PERC (a drum machine) and from STEP SEQ (a
  sequenced bass); a cut inherits whatever the pattern is. Cutting with the pattern as content
  gives every cut the same small, honest parameter list from day one.

### AD-15 in more detail (decided 2026-11-08, Story 20.2; BASS removed 2026-11-23)

> **Note 2026-11-23:** the BASS box described below no longer exists (maintainer: replace it with
> layer B). Its code, help and ids are gone; the ids `bass*` and `seqToBass` stay retired so an old
> DAW project can never hit a new parameter. The text is kept as the record of the decision.

- **The problem.** JASS is monotimbral (AD-13): the STEP SEQ takes over the held chord, so a
  pad on the keyboard and a sequenced figure from the same instance are mutually exclusive.
  The DAW route works (two instances on two tracks) but the sound-design focus of 2026-11 is
  the standalone, and the reference piece ("Light in transit", 2026-11-07) is exactly that: a
  pad under the hands and a straight-8ths bass line underneath. PERC already breaks the
  monotimbral rule once, by construction: its own engine, dry into the bus, its own clock,
  nothing of it in the voice. The maintainer's question (2026-11-07): the bass line is the
  same kind of thing — can the two be connected?
- **The rule.** A *box* may play beside the patch if, and only if, all of this holds:
  1. **Own engine at processor level**, rendered after `synth.renderNextBlock` and summed into
     the buffer where PERC is summed — before the compressor, width, room and master gain, so
     the bus stages and the one master fader cover it as they cover the drums.
  2. **No part selector, no second voice pool.** A box is a handful of its own module
     parameters (`<Box>Specs.h`, one place), not a second JASS: no OSC trio, no FX chain of its
     own, no routing into the patch. Dry is the construction, as in PERC.
  3. **Driven by a sequencer or the pads, never by the keyboard** (the pads since Story 22.3,
     2026-11-28: notes on the controller profile's `drumChannel` fire PERC lanes, see §3.6). The keyboard is the patch's. A box gets
     its notes from an existing sequencer through a switch on that sequencer (STEP SEQ: the Bool
     `seqToBass`, captioned BASS, default off, append-only — one cell, and since this AD closes
     the list of boxes a PATCH|BASS combo would never grow a third entry). Off: nothing changes
     anywhere.
  4. **Two boxes, named.** PERC (drums) and BASS (one monophonic sequenced bass). The list is
     closed: a third box, a second BASS or a polyphonic box stays out (since AD-16 the patch itself
     has two layers; a third layer is out as well),
     and the answer to "I need more" stays the DAW.
  5. **No matrix targets into a box at first.** The MOD MATRIX modulates the patch. A box's
     knobs are knobs; if a routing into the bass ever proves musically necessary it is a
     separate decision, not a drift.
- **BASS, concretely.** An SH-101-sized module: `bassOn`, WAVE (Saw | Square), SUB (level,
  one octave down), CUTOFF, RESO, ENV (the filter envelope's decay — the amplitude is a gate
  shaped by the step's GATE, 2 ms in, 30 ms out), ENV>CUT (filter envelope amount), GLIDE (seconds; a SLIDE step glides, a plain step does not), LEVEL, PAN.
  One rack unit in the GENERATORS zone with the other sound sources (the first cut sat beside
  the sequencer and read as a modulation of OSC 1; moved 2026-11-08), hidden by default (the
  stock rack is the Init set), help in both languages. About ten host parameters in one unit.
- **How the notes get there.** `StepSequencer::processBlock` already writes its note-ons and
  note-offs into a MIDI buffer and records TIE/SLIDE as legato events that the processor applies
  to the sounding voice (`slideTo`). With the BASS switch on the sequencer writes into a scratch
  buffer the bass voice consumes (note-on with velocity → accent, note-off → release, legato
  event → slide or retune), and the keyboard's own MIDI reaches the synth untouched. Root,
  latch, the PERC-quantised entry from silence and the 18.6 host clock are the sequencer's and
  stay exactly as they are; only the consumer of its output changes. ACCENT's cutoff share is
  the bass's own filter envelope depth, not the patch's.
- **State.** Ordinary APVTS parameters, generic persistence (`Bass` object in the preset, missing
  ⇒ off). Nothing new in the PatternStore: the figure is still the STEP SEQ's, so LOAD MIDI /
  SAVE MIDI, paging and the GATE row are untouched. The preset-modified flag sees the new
  parameters through the normal path.
- **What was rejected.** (a) A second `SynthVoice` pool with prefixed parameter ids and a part
  switch: that is AD-13's rejected design in miniature, and it would drag the whole FX chain and
  matrix along. (b) Routing the figure out as MIDI to a DAW track: already possible by hand
  (SAVE MIDI) and the DAW route stays the answer for anything beyond two boxes, but it does not
  give the standalone a bass under a pad. (c) A "BASS" preset mode that re-purposes OSC 3 +
  a second filter inside the voice: the bass would still live per voice, be retriggered by the
  chord and pass through the patch's effects — the very thing PERC was built to avoid.
- **What it costs.** One always-on mono voice while enabled (two oscillators, one biquad, a
  one-pole filter envelope and an ADSR gate): negligible next to 16 voices. Rack width: one unit. Documentation: the
  README's "monotimbral" sentence becomes "one patch plus two fixed boxes"; this section; help.
- **Relation to AD-13's family cuts.** The sequenced-bass cut named there is this engine with
  the STEP SEQ in front of it; building BASS inside JASS first means the cut inherits a voice
  that has been played, not designed on paper.

### AD-16 in more detail (decided 2026-11-11, Story 21.3)

- **The problem.** AD-13 sent every second voice of music to the DAW, and AD-15 allowed two
  fixed boxes beside the patch and closed the list. On 2026-11-11 the maintainer listened
  through 40 hardware demos and named the UDO Super 6 / Super Gemini his target ("wir bauen
  JASS zu einem UDO Gemini aus" — "21.3 ist ab heute ganz klar, wir müssen JASS bitimbral neu
  aufsetzen"). The Super Gemini is a *dual-layer* instrument: "two identical synthesis strands
  with direct access", 20 voices, layer or split, one arpeggiator/step sequencer, one keyboard.
  Neither the DAW (two instances are two instruments, not one) nor a box (small, fixed, no
  keyboard) gives that.
- **The rule.**
  1. **Two identical layers, A and B.** Every *patch module* exists twice; layer B is not a
     reduced copy. Patch modules (31 specs since 21.19): OSC 1–3, SUB, NOISE, STRING,
     WAVETABLE, SAMPLER, GRAIN, CROSS MOD, COMB FILTER, FILTER, FORMANT, VOCODER, ADSR, PITCH ENV, GLIDE, LFO 1–4,
     MOD MATRIX, DISTORTION, WAVEFOLD, BITCRUSH, PHASER, CHORUS, DELAY, REVERB, STEP SEQ, ARP.
  2. **Instrument modules stay single** and serve both layers: MASTER, COMPRESSOR,
     STEREO (output mode, width, room), PERC, CHAOS, OSCILLOSCOPE, SPECTRUM, KEYBOARD,
     PRESET BANK, LAYERS (STEP SEQ and ARP became patch modules in 21.8, the BASS box went). CHAOS is one attractor both matrices can read; the master bus sums
     both layers before the compressor, as it already sums PERC.
  3. **Ids: layer A keeps today's ids, layer B prefixes them.** The parameter layout is built
     from the same `ModuleSpec` list twice: once as is, once with every id prefixed `b`
     (`filterCutoff` → `bfilterCutoff`; group and host names prefixed `B `). Old presets, DAW
     projects, automation and the 450-odd `ID::` call sites keep meaning layer A; the B ids
     come out of the spec walk, not out of hand-written constants (the `JASS_INDEXED_ID`
     pattern already proves the cached-string approach for OSC/LFO/slot ids). New layer-level
     parameters (all append-only, defaults = today): `layerMode` (Single | Dual | Split; since
     2026-11-23 only no-split / Split is used, a stored Dual reads as no split), `splitNote` (C3),
     `layerFocus` (A | B | A+B, not automatable — what the rack shows and, outside a Split, what
     plays), level/pan balance per layer. (`layerBOn` of S1 became MODE in 21.6, then went.)
  4. **One engine class per layer.** Everything per-patch that lives in the processor today
     moves into a `PatchEngine` (working name): the `juce::Synthesiser` with its voices, the
     `GlideInfo` and mono-glide state, the GLOBAL LFOs (20.1), the sampler loop clock, the
     block-level values (LFO rates, delay time, generator mask) and `applyToVoice`. The
     processor owns `PatchEngine a, b` plus the instrument stages. **Prerequisite, no sound
     change:** `applyToVoice` stops looking parameters up by string — each engine resolves its
     ~220 `std::atomic<float>*` once (A's ids or B's) and reads through them; idle voices are
     skipped. Today that is ~1,700 string-map lookups per block for 8 voices; doubled it would
     be ~3,400 (agent count 2026-11-11).
     **S0 done 2026-11-16 (Story 21.4):** `Source/Audio/PatchEngine.{h,cpp}` owns synth, voice
     roster, glide, display/GLOBAL LFOs, SAMPLER clock and the push; `Parameters::PatchParams`
     holds the resolved atomics (`resolve(apvts, prefix)`, 103 scalar + 20 indexed families);
     the processor has one `PatchEngine engine` (prefix empty) and calls `killAllVoices →
     beginBlock → slideVoice/pluck → processGlide → render → endBlock` where the code used to
     run. The generator mask stayed in the processor (it drives the drone, an instrument
     concern). Idle voices are marked stale and pull the push in `startNote` (`refreshVoice`,
     which replays the previous block's GLOBAL LFO value first — `setGlobalLfo` ramps from
     it). Verified bit-exact on 24 presets with `JASS_Render` + `tools/rig/nulltest.py`.
     **S1 done 2026-11-16 (Story 21.5):** `ModuleSpec::layered` marks the 27 patch modules;
     `createParameterLayout` walks them a second time with prefix `b` (194 params per layer, 456
     in all, B's groups after A's). `PatchParams::resolve` leaves instrument ids unprefixed
     (`outputMode`). The processor owns `engineA`, `engineB` (A declared first — LFO seeds);
     B is not called while `layerBOn` is off. `LayerRouter` (per channel × note memory) splits
     the final MIDI buffer; B renders into its own buffer and joins the mix before PERC.
     Decisions taken with the maintainer: **D1** no UI in S1 (ear test by rendered WAVs);
     **D2** per-layer LEVEL *and* PAN, the pan being a balance (centre = unity both sides);
     **D3** the master-bus modulation sums both layers' matrices; **D4** ARP and STEP SEQ play
     layer A until S3. Preset: `Layers` + optional `LayerB` (see `JASS_Preset_Format.md`).
     Verified: B off bit-identical on 24 presets; preset and DAW-state round trips with B;
     B = A bit-exact with the same preset (except where ARP/SEQ play A only, D4).
  5. **Voices.** Each layer has its own pool of **8** voices (today's count), stock JUCE
     allocation and stealing inside the pool; B's pool renders only while `layerBOn`. Raising
     the count (the Gemini has 20 shared) is a later measurement, not part of this decision.
  6. **MIDI router in front of the engines.** Outside a Split a key goes to the selected
     layer(s) (A+B: both). SPLIT: below `splitNote` → B, from it up → A (bass/pad under the left
     hand, the classic split). The drone (ch 16) goes to the focused layer; the step previews
     (ch 15 A, ch 12 B) and the pattern channels (14 A, 13 B) go to their own layer (item 7).
     **Keyboards by device (Story 22.20, standalone; it replaced 22.19's B CH):** a keyboard
     pinned to B or A in KEYS (an installation setting, `Keyboards` in `Settings.json`, not a
     parameter) always plays that layer — ahead of the selection and split rule, still minus
     `liveBlock`; a following keyboard and the no-device path keep the rule above. A pinned layer
     always renders and claims its shared modules; each layer's bend and wheel come from the
     keyboards playing it. HOLD has two sides while SPLIT is on or any keyboard is pinned: B
     left, A right; a pinned key goes to its layer's side. Keys are ids per device, so the same
     note on two keyboards is two keys. Hosted nothing is pinned.
  7. **Sequencers are patch modules — the layer is the target** (Story 21.8, 2026-11-23; it
     replaced S3's "a target, not a copy"). STEP SEQ and ARP are `layered`: each layer has its own
     pair, playing that layer. At run time a pair is a `PatternLane` (`Source/Audio/PatternLane.h`:
     StepSequencer + Arpeggiator + latch, host anchor, held-keys edge, displays), one per layer in
     an array the processor runs the same code over; lane i plays channel 14 / 13 and the router
     sends each pattern channel to its layer. A lane takes the keys that reach its layer (the
     selection outside a Split, its hand inside one); a layer whose lane runs takes no live keys
     (`LayerRouter::Settings::liveBlock`). The figures live in `PatternStore::steps[lane]`; presets
     carry them inside their layer object (FormatVersion 12). More STEP SEQs per layer would be
     more lanes. PERC stays the one box (AD-15); the BASS box is gone (2026-11-23).
     **Reserved MIDI channels** (review 2026-11-24): 16 the HOLD drone, 15 A's step preview,
     14 A's pattern, 13 B's pattern, 12 B's step preview — each routed to its layer whatever is
     selected. Live keys are channel 1 and the keyboards' carrier channels 2–9 (item 6); a host
     sending notes on 12–16 reaches those paths, not the live-key routing (split, selection). A
     lane takes a pinned keyboard's keys only when it is that layer's
     (`PatternLane::KeyScope::pinAMask / pinBMask`).
  8. **One rack, a focus switch.** As built (21.6, revised 2026-11-23): the LAYERS module's
     **A** / **B** buttons (keys 1 / 2; a press adds a layer, a quick double press keeps only it)
     and the keyboard's **SPLIT** button (key 3; double press = LEARN the split key). **A+B is the
     overall view**: every module either layer uses (`Rack::shown`); a module only B uses shows
     B's frame; a module both use shows the frame of the layer it is on in, or the player's
     **A | B** header pick (`viewFrameIsB`, `bothPick`, cleared on a preset load and on leaving
     A+B); a module switched on or off re-picks (re-pack on a change of the pick set). Every
     zone is as tall as what the current view shows (2026-12-28; until then as the tallest of
     the three views, which stood empty in the rack) - a switch reports `onHeightChanged`, and
     the window follows the rack (`refitHeight`); the same holds for a display's fold. In
     A+B a knob on an A frame moves B too, a module's on/off acts on the layer on screen; the
     rings of instrument modules sum both layers. (The original plan:) The header gets **A | B**
     (lit, B tinted so it is always visible which layer is edited), B ON, LAYER/SPLIT and the
     split note. The rack shows the
     focused layer's patch modules; instrument modules look the same whichever layer is in
     focus. Implementation preference: **two frame sets** for the patch modules (B's frames are
     built against B's ids) swapped on focus — no rebinding of `ModuleFrame` attachments, of
     its cached atomics or of the editor's captured lambdas (PAN gating, CROSS MOD
     `enabledWhen`, the hand-built MOD MATRIX body). One rack layout for both layers (zone and
     position are the module id's, AD-10/11); **visibility is per layer** (revised 2026-11-19,
     code review: a module shows in the layer where it is on — `visible` / `visibleB` per layout
     entry, persisted as `vis` / `visB`; hide ⇒ silent in that layer only). Mod rings, scope and spectrum follow the
     focus. RANDOM and the LOAD-into-layer act on the focused layer; RESET and preset LOAD act
     on the instrument.
  9. **Preset = instrument + layer A + optional layer B.** The file keeps its root as today
     (instrument modules + layer A's modules, unchanged keys) and gains one object
     `"LayerB": { <patch module objects> }` plus the layer-level fields. Missing `LayerB` ⇒ B
     off, defaults — every existing preset loads exactly as before; no version bump for
     reading (append-only, AD-11 / preset rule). Two new actions: **LOAD INTO B** (any existing
     single-layer preset becomes layer B — the whole preset library turns into layer
     material) and **COPY A → B**. PatternStore, sample-set names and the latch root stay
     instrument-level. DAW state needs nothing new: B's parameters ride in the APVTS XML.
  10. **Hosted.** The VST3 gets both layers (same code); MASTER's host rules (AD-13) apply to
      the sum. The host list grows by layer B's parameters (the patch part, the larger share of
      today's list — count it in S1), still far below the ~4000 AD-14 removed; B's groups sort
      after A's.
- **What it supersedes.** AD-13 (a) — "parts inside one JASS" — for exactly two identical
  layers; the rest of AD-13 stands (the DAW owns songs, tracks and mixing; more voices of music
  = more instances; the plugin family of single-purpose cuts, which simply use layer A). AD-15
  stays, with rule 4 reworded from "the part system AD-13 rejected" to "a third layer or a
  third box". README: "two layers plus two fixed boxes".
- **What was rejected.**
  (a) **Layer B as a read-only preset** (played, edited only by loading): saves the UI work but
  not the engine work, and the Gemini's point is direct access to both.
  (b) **A polyphonic third box**: a crippled second sound, and AD-15 rule 4.
  (c) **One shared voice pool with a layer tag per voice**: better voice economy (the Gemini
  shares 20), but every voice would switch parameter sets per note and stealing would cross
  layers; two pools are simpler and testable. Revisit only if 2 × 8 is measured too tight.
  (d) **Rebinding one frame set on focus** (`rebuildPagedBody` generalised): fewer widgets, but
  it touches every place that caches an atomic or captures one in a lambda; two frame sets
  cost memory, not correctness.
  (e) **Prefixing both layers** (`a…`/`b…`): symmetric, but it breaks every old preset key,
  DAW project and automation lane — layer A must stay today's ids.
- **What it costs.** CPU: up to 2 × 8 voices × channel strips — measure on the maintainer's
  machine before raising anything (the prerequisite of rule 4 pays part of it back). Memory:
  per voice ~2.5 MB of delay buffers at 48 kHz (6.5 s × 2 strips) — 16 voices ≈ 40 MB, plus a
  second set of stretch engines. UI: one more header row of controls and ~27 more frames.
  Format: one new root object. Docs/help: header controls, LAYER/SPLIT, the `bass.md` line
  "beside the patch", README.
- **How it is built (stages, each its own story, each audibly a no-op until the last):**
  - **S0 — `PatchEngine` extraction + cached parameter pointers + idle-voice skip.** Rig null
    test: output identical to before (below −90 dBFS). Pays for itself even without layer B.
  - **S1 — Layer B in the engine:** prefixed spec walk, second engine, MIDI router
    (LAYER/SPLIT), `LayerB` in presets/LiveState, LOAD INTO B / COPY A → B; temporary minimal
    header controls. Ear test: two old presets layered.
  - **S2 — Focus switch and the second frame set,** B tint, mod rings/scope by focus, help
    EN/DE.
  - **S3 — Sequencer targets** (ARP/STEP SEQ A | B | A+B), balance per layer, CPU measured and
    noted, README.
  - Stories 21.1 (FILTER SLOPE + DRIVE) and 21.2 (DUAL) live inside the voice and therefore
    apply to both layers without extra work; they can come before or after S0–S3.
- **Open after S3: does the BASS box stay?** *(Decided 2026-11-23: no — removed, layer B with its
  own STEP SEQ plays the bass; `Light Duo` converted by hand.)* Once STEP SEQ can target layer B, a mono bass patch
  on B covers most of what BASS does. BASS still differs: dry past the patch FX, one cheap mono
  voice, and a third simultaneous part (pad on A, a second sound on B, the figure on BASS).
  Decided by ear after S3 against `Light Duo`; if it goes, it is hidden and its parameters stay
  readable (append-only), never deleted.
- **Out of scope here (Gemini features for later stories):** poly aftertouch, ribbon and
  portamento fader, more voices, a per-layer MIDI
  channel mode, a shared voice pool. (Pitch bend, listed here until 2026-11-28, came with
  Story 22.2 — see §4.1.)

Per-story implementation notes (with the *why* behind most non-obvious code)
are in `_bmad-output/implementation-artifacts/<epic>-<story>-*.md`.
