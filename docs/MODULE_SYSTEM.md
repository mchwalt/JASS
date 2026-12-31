# JASS — Module System ("one module = one place")

This document is the developer reference for the declarative module-spec
architecture: the data model, the generation pipeline, the persistence
contract, and the **recipes** for adding parameters, modules, matrix
destinations and languages.

Companion docs: [`ARCHITECTURE.md`](ARCHITECTURE.md) (layers, signal flow,
threading) · [`DEVELOPER_GUIDE.md`](DEVELOPER_GUIDE.md) (build, dependencies,
gotchas) · [`JASS_Preset_Format.md`](JASS_Preset_Format.md) (preset format) ·
[`Glossary.md`](Glossary.md) (abbreviations & domain terms — special terms
below link there).

---

## 1. Concept

A synth module (FILTER, LFO 2, SAMPLER, …) is declared **once**, in a
`Source/Modules/<Name>Specs.h` header, as a
[`ModuleSpec`](Glossary.md#modulespec). From that single declaration the
system *generates*:

1. the **[APVTS](Glossary.md#apvts) parameter layout** — `Parameters::createLayout()` is one call:
   `Modules::createParameterLayout()`, one parameter *group* per module (the
   VST3 wrapper exports a group as a unit, so a DAW that honours units shows
   the rack's modules as folders);
2. the **rack UI descriptor** — `Modules::buildModuleDescriptor(spec, host)`
   builds the module's body from its parameters and lets the module's own
   `bind` hook add what data cannot say ([§6](#6-host-bind-and-ports));
3. the **nested [`.jass`](Glossary.md#jass-format) persistence** — `Modules::writeState/readState` walk
   the specs, one JSON object per module.

**Hand-written remains** (deliberately): the [DSP](Glossary.md#dsp) `process()` of each module
(`Source/DSP/`) and the param → DSP wiring in `Parameters::applyToVoice`. No
module's UI body is hand-written in the editor ([§6](#6-host-bind-and-ports)).

The core compatibility contract everywhere in this system is
**[append-only](Glossary.md#append-only)**:

- `Modules::all()` is the order the specs are walked (preset read / write) — new
  modules are appended at the end, never inserted. The host-facing parameter
  order is sorted by zone and title since Story 18.5; VST3 ids are hashes of
  the id strings, so neither order is an index contract.
- Within a spec, new parameters are appended at the end of `params`.
- A Choice parameter's `choices` are in the parameter's enum order and never move: the index is
  the value that is persisted and played.
- The ROW order of a list is a different matter (Story 7.11): a list shows its entries by name,
  A to Z, unless the spec says the order is the meaning - `keepsOrder ({ ... })` for sizes and
  series (SYNC, RATIO, SLOPE) and for the lists the maintainer keeps (STEREO MODE, FILTER TYPE,
  ARP MODE, NOISE TYPE, PHASER TYPE); `leads ({ ... })` keeps a leading 'Off' on top. One pass over
  every built descriptor does it (`rack::listsByName`, `UI/rack/ListOrder.h`): a sorted list
  carries `itemValues` (row -> value) and leaves the
  [`ComboBoxAttachment`](Glossary.md#attachment), which can only map a row to its own index. A
  Combo that brings its own `itemValues` has declared its order (MOD MATRIX MOD, SAMPLER SET,
  VOCODER SET, PERC KIT, WAVETABLE BANK). A new list that says nothing is sorted.
- Mod-target enums and the matrix catalog are append-only (indices are
  persisted).
- Preset fields are never renamed; missing ⇒ factory default.

---

## 2. `ParamSpec` (audio-safe half — `Source/Modules/ParamSpec.h`)

`ParamSpec` fields in **aggregate-initialization order** (all specs use brace
init, so the order matters):

| # | Field | Meaning |
|---|---|---|
| 1 | `juce::String id` | APVTS parameter ID. Never renamed. |
| 2 | `juce::String persistKey` | Key inside the module's JSON object in `.jass` (e.g. `"Cutoff"`). |
| 3 | `juce::String uiLabel` | Knob/combo caption (`"CUTOFF"`); empty ⇒ no caption. Also the APVTS display-name suffix. |
| 4 | `Kind kind` | `Float` (default), `Int`, `Bool`, `Choice`. |
| 5 | `juce::NormalisableRange<float> range` | Float/Int range (+ interval + skew). Int uses `start/end` as min/max. |
| 6 | `float defaultValue` | Float/Int raw value · Bool 0/1 · Choice **index**. |
| 7 | `juce::StringArray choices` | Choice items — **canonical** (APVTS *and* persistence strings). |
| 8 | `juce::StringArray displayChoices` | Optional UI-only labels (e.g. `"SoftClip"` → `"Soft Clip"`); empty ⇒ use `choices`. |
| 9 | `LFOTarget modTarget` | `Off` ⇒ no live [mod ring](Glossary.md#mod-ring) on this knob. |
| 10 | `bool freqDisplay` | Knob shows the *played* frequency (base × note ratio) with write-back through the inverse. |
| 11 | `bool showInBody` | `false` ⇒ APVTS param exists but no rack control (hidden LFO `Target`, SUB `Octave`, SAMPLER `Set`). |
| 12 | `juce::String legacyPersistKey` | Renamed key: the old name is still *read* as a fallback, writes use `persistKey`. Set by name after the brace init. |
| 13 | `juce::String hostName` | Name in the DAW's parameter list; empty ⇒ `uiLabel`, else `persistKey`. For captions that only mean something inside the rack: a step knob captioned `"17"` becomes `"Step 17 Pitch"`, a matrix row's `"SRC"` becomes `"Slot 3 SRC"`. Set by name. |
| 14 | `bool automatable` | `false` ⇒ exported **without** `kCanAutomate`. The value still travels in the plugin state; the DAW just offers no automation lane. Used for the internal LFO `Target`. Set by name. |
| 15 | `std::function<juce::String (double)> textFromValue` | Optional value-box read-out instead of the plain number (LFO `RATE` shows seconds per cycle below 0.1 Hz). Set by name. |
| 16 | `std::function<double (const juce::String&)> valueFromText` | Its inverse for the editable value box (LFO `RATE`: "167 s" typed back becomes 1/167 Hz). Unset ⇒ the text parses as a plain number in the parameter's unit. Set by name. |
| - | `float absentInFile` | What a file means that carries the module but not this key, when that is not the default (CHORUS `Type`: default Ensemble, absent ⇒ Chorus). `< 0` ⇒ the default. Set by name. |
| - | `bool keepOrder`, `int lead` | Story 7.11 row order, set through `keepsOrder()` / `leads()` (§1). |

**Pattern cells (AD-14).** The STEP SEQ figure and the PERC grid are *content*, not
parameters: they live in `Source/Audio/PatternStore.h` (`StepPattern`, `PercPattern` —
arrays of atomics the audio thread reads per block, a `revision` counter the UI polls).
A `bodyOrder` entry `"step:<n>"` emits a `rack::Knob` with `patternStep = n-1` and no
`paramId`; `ModuleFrame` binds that knob (pitch), its three-state corner switch (on /
accent) and — with `altRowTitle` set — its alt slider (gate) to
`ModuleDescriptor::stepPattern`, which the editor points at the processor's store. The
PERC grid is a custom `Display` that paints and writes `PercPattern` directly. Presets
carry the patterns as the `Steps` array and the `Lanes[].Steps` rows (unchanged shape),
the DAW state as one `<StepPattern>` / `<PercPattern>` element each.

Generators:

- `makeParameter(spec, namePrefix)` maps `Kind` →
  `AudioParameterBool/Choice/Int/Float`. Every ID gets
  `juce::ParameterID(id, 1)`. The display name is
  `"<module title> <hostName|uiLabel|persistKey>"` (`hostParameterName`) —
  cosmetic only; state matches by ID. The title prefix stays even though the
  module is also the VST3 unit: a host that flattens the list (Bitwig) must
  still tell `FILTER Resonance` from `FORMANT Resonance`.
- `makeModuleParameterGroup(groupId, title, params)` — one
  `AudioProcessorParameterGroup` per module (id = module id, name = title),
  children in registration order; the registry adds one per module to the
  layout. The flat `getParameters()` order is therefore unchanged.

Notes:

- `legacyPersistKey` is **not** the `legacyKey` the concept doc proposed: it
  only covers a *renamed* key inside the nested format. Legacy flat presets
  are handled by a one-time conversion in `PresetIO::applyVarFlatLegacy`, not
  by a permanent fallback.
- `indexIsValue` is **not** a `ParamSpec` field — it lives on `rack::Combo`
  ([§5](#5-descriptor--rendering-pipeline)), so a purely spec-driven module
  cannot have an index-is-value combo; those are editor-built.

## 3. `ModuleSpec` (UI half — `Source/Modules/ModuleSpec.h`)

| Field | Meaning |
|---|---|
| `id` | Stable slug (`"filter"`, `"osc1"`, `"mixmode"`) — rack-layout key and help-ID fallback. |
| `helpId` | Help slug override; empty ⇒ `id`. Used for sharing: LFO 1–4 → `"lfo"`, OSC 1–3 → `"osc1"`. |
| `title` | Display title (`"FILTER"`); also the APVTS name prefix. |
| `persistObject` | `.jass` object key (`"Filter"`, `"Osc1"`, `"ModMatrix"`). |
| `enableParamId` | Bool param that becomes the header on/off toggle; `""` ⇒ always on. |
| `type` | `Generator` / `Modulator` / `Processor` — identity/colour tag only. |
| `zone` | Default rack zone. |
| `size` | Grid footprint (`SizeClass`). |
| `defaultVisible` | Factory visibility — only the SEED for `%AppData%\JASS\RackLayout.json`, written on first run; from then on that file is the default layout (2026-10-03). The seed is the Init set: only the modules the header RESET switches on (OSC 1–3, ENVELOPE, the displays, MASTER BUS, KEYBOARD) ship visible. |
| `alignRight` | Pack right within the zone row (MASTER BUS modules). |
| `params` | The `ParamSpec` list. |
| `lockedWhenHosted` | The host owns this module in a DAW (MASTER, AD-13): the rack locks its frame when it is told it is hosted. |
| `showsWith` | Modules put on screen with this one in MODULES when they are missing (GRAIN names SAMPLER, which holds its SET); they arrive switched off. |

`makeModuleDescriptor(spec)` copies the identity fields and builds the body:
the enable param becomes the header toggle (never a body cell), `showInBody ==
false` params are skipped, `Choice` → `Combo`, `Bool` → `Toggle`, everything
else → `Knob` (with mod ring and, when `freqDisplay`, the guarded
display-transform pair). What data cannot say — a derived enable, extra reset
work, further body elements — is the module's bind hook (section 6); a spec has
no hooks of its own (`enabledWhen` / `onReset` / `extraBody` were removed with
Story 2.6, unused by every spec).

**The display order is also the hardware knob order (Story 22.5).** A
controller's knobs 1–7 take the selected module's knobs, combos and toggles in
the order the body shows them (`rack::countableControls`), so `params` /
`bodyOrder` decide what lies under which knob. Pattern cells and combos
flagged `noController` (none since 22.9) are not reachable from a controller;
an `indexIsValue` / `itemValues` combo (SET, BANK, KIT, the MOD MATRIX's lists)
is stepped through its own value list and runs its `onUserSelect` like a mouse
pick; a knob's `coarseStep` (LEN) snaps a controller turn as it snaps the wheel;
a control whose `activeWhen` is false keeps its knob number but is not moved
while inactive; more than seven controls means banks of seven, and a module
with `slotActivity.groupSize` gets one bank per group. Details:
[ARCHITECTURE §3.6](ARCHITECTURE.md#36-controller-input-story-221).

## 4. Registry (`ModuleRegistry`, `AllModules.h`)

- `Modules::all()` (`AllModules.h`) returns the ordered list of **41 module
  specs** (several thousand APVTS parameters — the STEP SEQ and PERC step
  arrays dominate), built fresh on each call:
  17 simple modules (filter … pitchEnv), `osc(1..3)`, `crossmod`,
  `lfo(1..4)`, `modMatrix`, `string`, `wavetable`, `adsr`, the three displays,
  then `presetBank`, `sampler`, `stepSeq`, `perc`, `chaos`, `grain`, `layers`, `comb`,
  `vocoder` — every later module *appended* after everything else
  (append-only keeps old presets valid).
- `ModuleRegistry.h` declares the three audio-safe entry points
  (`createParameterLayout`, `writeState`, `readState`); `ModuleRegistry.cpp` is
  the **single TU** that includes `AllModules.h` (and thereby the UI headers).
  `Parameters.h`/`PresetIO.h` include only the registry header — this is what
  keeps the audio layer UI-free.
- Indexed modules are **spec factories**: `Modules::osc(int i)` (per-index
  default frequencies C4/C5/C3, OSC 1 defaults to Sawtooth) and
  `Modules::lfo(int i)` (LFO 1 keeps the stable ID `"lfo"`; the hidden
  `lfo{i}Target` Choice exists only to gate the LFO and to migrate old
  presets). MOD MATRIX generates its 8 slot rows in a loop
  (`modSlot{n}Source|Module|Param|Amount`).

---

## 5. Descriptor & rendering pipeline

```
ModuleSpec ──makeModuleDescriptor()──► rack::ModuleDescriptor ──Rack::addModule()──► rack::ModuleFrame
                (+ editor injection: enabledWhen / activeWhen / Display / Action /
                   comboDependencies / slotActivity for the hand-built modules)
```

### Body-element vocabulary (`UI/rack/ModuleDescriptor.h`)

`BodyElement = std::variant<Knob, Combo, Toggle, Action, FileAction, Caption, Display>`

| Element | Fields / behaviour |
|---|---|
| `Knob` | `paramId, label, toDisplay/fromDisplay` (all-or-nothing guarded pair; `ratio ≤ 0` ⇒ identity + no write-back), `modTarget`, `activeWhen` (per-knob relevance predicate → dimmed at α 0.35, e.g. PAN knobs in Mono/Pseudo-Stereo). |
| `Combo` | `paramId, label, items` = static `StringArray` **or** provider `function<StringArray()>` (dynamic), `indexIsValue` — writes the item index straight to the param, bypassing `ComboBoxParameterAttachment` (whose `index/(numItems−1)` mapping breaks for a varying item count); such combos are re-synced param→combo by the frame timer. From 13 items up the list opens as a search list (`SearchList.h`); `missingText` shows a name the library does not hold. Spans 2 layout slots. |
| `Toggle` | `paramId, label`. |
| `Action` | button; `label, onClick, refreshes` (list of combo param-IDs to re-poll afterwards). |
| `FileAction` | file-dialog button (asked through `UI/Dialogs.h`); `label, onChoose(File), refreshes, startFolder, wildcard, pickDirectory, rememberKey, slots` — `slots` (default 1) is the number of grid cells the button spans: a word that does not fit a one-cell button on one line takes two (`LOAD WAV`, `FOLDER`); the selftest's layout check fails a squeezed or two-line word. |
| `Caption` | static text (named to avoid the `juce::Label` clash). |
| `Display` | `component*` (**non-owning** — the editor owns lifetime, AD-5) + `slots` span. |

Auxiliary descriptor data: `ComboDependency {watchParamId, refreshParamId,
onWatchChanged}` (MOD MATRIX: the PARAM combo re-lists when its slot's MODULE
changes) and `SlotActivity {groupSize, isActive(slot)}` (MOD MATRIX slot
dimming + green activity dots).

### ModuleFrame behaviour worth knowing

- Owns every widget **and** its APVTS attachment (AD-6).
- Enable = `enableParam` AND `enabledWhen` (absent signals count as on);
  header toggle only when `enableParam` exists; disabled modules dim the body
  only (header stays lit); every module has a status LED (filled green =
  enabled).
- Reset ↺ resets **every body paramId except the enable param** (the body is
  the source of truth — no hand-maintained reset list), then calls
  `onReset`, then re-polls all dynamic combos. (`ModuleDescriptor::resetParams`
  is effectively dead.)
- A 20 Hz timer runs only when the module has dynamic state (enable, derived
  enable, combo dependencies, conditional knobs, slot activity).
- `updateLiveFeed` drives the mod rings; for `osc1/2/3` the per-OSC feed is
  addressed by the module ID.
- **Selected-lane knobs** (`ModuleDescriptor::laneKnobs`, Story 16.4 — PERC):
  one knob stands for a family of per-lane params (`percNote1..8`). The body
  carries the lane-1 id; the frame **binds** the knob to the lane `lane()`
  names, and its timer **rebinds** it when the lane changes — only the
  attachment and the double-click baseline are swapped, the knob's read-out is
  kept, no value is written, and never during a drag of that knob. The module
  reset (↺) **resets every lane** of the family. `countableControls` hands a
  controller the **selected lane's id** (`rack::laneKnobId`); the editor
  re-pushes the controller frames when the lane changes.

### Size classes

`SizeClass` is named by grid footprint on the 30-column grid:
`W{cols}H{rows}` (`W2H1 … W30H2`, 21 entries). One data table
(`sizeClassSpec` → `{cols, units, slotCapacity, knobDiameter}`) defines them
all; `slotCapacity` is only a debug guard (`assertFitsClass`). Adding a width
= one new enum entry + one table row. All knobs are `KnobSize::Small` (46 px).

The counts are **absolute columns**, which is why widening the grid from 24 to
30 (Story 7.3) left every module untouched: they keep their physical size and
simply pack more per row. Only "full width" is relative — those modules moved
`W24 → W30`.

---

## 6. Host, bind and ports

**The rule (P-MOD-4): a module is complete in its own files, and every frame
reaches the rack down one path.** There is no "editor-bound" kind of module.

```
<Name>Specs.h   the data: params, labels, order, rings, size, zone, visibility, fold, pin
<Name>Bind.h    what data cannot say: predicates, list providers, actions, own components
ModuleBuild.cpp Modules::buildModuleDescriptor (spec, host)
                = spec with the layer's ids -> spec.bind -> shared rules (PAN) -> layer B id / help
```

- **`ModuleHost`** (`Source/Modules/ModuleHost.h`) is what a `bind` hook may ask:
  the APVTS, the layer (`id()`, `raw()`, `otherId()`), `hostedByDaw()`,
  `own()` for a component the module built, and `port<T>()` for a service the
  module declared itself. It is generic: adding a module never edits it. Two
  hosts exist - the editor's (one per layer) and the headless one in
  `JASS_Render --selftest`.
- **`bind`** is declared in `<Name>Specs.h` (`void bindStereo (...)`), set on the
  spec (`m.bind = &bindStereo;`) and defined in `<Name>Bind.h`, which only
  `ModuleBuild.cpp` includes - the audio side never compiles bind code. A bind
  addresses a control by its **parameter id** (`BindTools.h`: `knob`, `combo`,
  `replace`), never by its position.
- **The walk** is `Modules::buildRack (hostA, hostB, sink)`: layer A's modules in
  `Modules::rackOrder()`, then layer B's patch modules. The editor's
  `buildRack()` creates the rack and the two hosts and hands on what the walk
  built - it assembles nothing and includes no spec or bind header (the PR
  guard checks that, P-MOD-4). The selftest checks the order, A and B.
- **The selftest** (`genericPathChecks`) builds every module with the headless
  host (`HeadlessRack`) and compares it field for field with what the editor
  hands the rack; every frame must carry the path's stamp. The older checks
  (spec ids, greying rules, PERC's body) ask the same bound descriptors.

- **Ports** are small structs a module declares in its own `<Name>Port.h`. The
  instrument fills its side and offers it with `host.serve (&port)`; the module
  asks with `host.port<T>()`. A port goes both ways: `KarplusPort` (the module
  asks for the pluck), `LayersPort` and `PresetBankPort` (the module registers
  its component so the keys 1 / 2 and F1-F12 reach it), `CapturePort` (the
  output capture for OSCILLOSCOPE and SPECTRUM), `KeyboardPort` (the on-screen
  keys and wheels - the only components a host provides - and HOLD),
  `StepSeqPort` and `PercPort`. The instrument's side of all of them is filled
  in one place, `SynthyEditor::serveModulePorts()`.
- **View state belongs to the module.** STEP SEQ's write cursor, pages and step
  preview and PERC's writing ring live in `StepSeqView` / `PercView`, members
  of their ports. The editor routes keys (`view.enter()`, `view.key()`), MIDI
  notes (`noteParked()`) and its timer (`tick()`) to them and knows none of
  the state; a view reports `writingStarted` so the instrument can end the
  other module's writing (one writing surface in the rack).
- **What the rack does for a module is asked in the descriptor**, not by an
  outside reach for the module's id: `lockedWhenHosted` (MASTER in a DAW),
  `Combo::providerVersion` (a list that follows a store: SAMPLER SET, PERC
  KIT - the frame polls the number and re-lists on a change),
  `onShownChanged` (the frame's own visibility, told once when it is built
  and on every change of the layout: STEP SEQ keeps no write cursor in a
  frame that is not on screen).
- **Foreign parameters (P-MOD-5):** `ModuleSpec::foreign` lists what a module
  shows, reads or writes of another module (KEYBOARD shows the bend range of
  both layers, GRAIN reads the SAMPLER's set, the SAMPLER's pick rule writes
  `adsrOn` and `outputMode`, OSC and WAVETABLE read CROSS MOD's routing). The
  selftest rejects a control on a parameter the module neither owns nor declares.

**Gotchas here:**

- A module's id is `ModuleSpec::id` - the `RackLayout.json` key. Its body order
  is the controller knob numbering (22.5): change `bodyOrder` knowingly.
- The editor registers factory-enable overrides:
  `setFactoryEnableDefault(oscOn(i), 1.0)` for OSC 1-3 (their spec default is
  0 for preset compatibility, but the Init patch ships with them on).
- `Modules::applySharedRules` greys every knob whose `paramId` ends in `"Pan"`
  in Mono / Pseudo-Stereo, unless the module's bind already gave it an
  `activeWhen` (LAYERS' balances, which are no generator PAN).
- The rules that depend on a layer prefix or an operand index (OSC 1-3:
  SuperSaw VOICES / MIX, sine ROUND, WIDTH, CROSS MOD RATIO's FREQ; WAVETABLE
  FREQ; RATIO in SYNC) are free functions in `Source/UI/rack/ActiveRules.h`,
  called by the binds and asked by `activeRuleChecks`.
- A new `*Bind.h` is included in `ModuleBuild.cpp` - and nowhere else.

---

## 7. Mod-matrix integration

Three data tables cooperate (all dependency-free headers under `Source/DSP/`):

1. **`ModTargets.h`** — the flat target vocabulary. One X-macro row
   `X(Enum, "PersistName", "Label", "enableParamId")` generates the
   `LFOTarget` enum, `kCount`, persist names, labels and enable IDs.
   **Append-only** (indices persisted).
2. **`ModMatrixCatalog.h` (`ModDest`)** — the two-step MODULE → PARAM UI
   catalog: `modules[]` with per-module `{label, enableId, oscIndex,
   params[kMaxParams], numParams}`. `oscIndex 0..2` = per-oscillator target,
   `-1` = global ("Alle OSC"). **Append-only**: the module list is persisted
   as a *string*, the param as an *int index* — new modules/params go at the
   end, existing ones never move (which is why the list is only A→Z up to
   WAVETABLE; later modules were appended). Reordering params requires a real
   preset migration (v6 did exactly that — `v5ParamRemap`).
3. **`ModMatrix.h`** — sources, slots and the accumulate function
   (`kNumSlots = 8`, `kNumSources = 9`).

**How a parameter becomes a matrix destination:**

- *Per-voice target*: append an `LFOTarget` row → add a `Param` entry to the
  owning module's catalog row (bump `numParams`) → add the apply block in
  `SynthVoice::renderNextBlock` (capture base per block, apply with
  scale + clamp behind the `tActive[]` guard, restore in the epilogue).
- *Global (master-bus) target*: same two table entries, but the apply site is
  the block-rate `gMod[]` path in `SynthyProcessor::processBlock` (LFO sources
  only).
- If the target module should auto-enable, its enable ID must be in the
  processor's `managed[]` list.

**Sizing constants and their coupling** (grow together, and see the
clean-rebuild rule below):

| Constant | Couples to |
|---|---|
| `ModDest::kMaxParams` (9, `ModMatrixCatalog.h`) | `Param params[kMaxParams]` **and** the MOD MATRIX `PARAM` param range |
| `kOscRingSlots` (9) | `rack::LiveModFeed::osc[3][9]` and `ModDest::oscParamSlot` numbering (FREQ=0, AMP=1, DETUNE=2, FB=3, VOICES=4, PAN=5, ROUND=6, DUAL=7, WIDTH=8) |
| `ModTargets::kCount` | `LiveModFeed::byTarget`, `ModMatrixConfig::kNumTargets`, `gMod[]`, per-voice offset arrays |
| `kNumPanGenerators` (14, `ChannelStrip.h`) | per-voice panner arrays — OSC 1–3, SUB, NOISE, KARPLUS, WAVETABLE, SAMPLER L/R, GRAIN L/R, OSC 1B–3B (DUAL, 21.2) |

> ⚠️ **[Clean-rebuild](Glossary.md#clean-rebuild) rule ([ODR](Glossary.md#odr) trap).**
> These constants size structs that voices embed **by value** in headers.
> Growing them changes struct sizes; an *incremental* MSBuild then mixes
> [TUs](Glossary.md#tu) with old and new layouts →
> heap corruption / `0xC0000005` at startup. After changing any header-struct
> size: build with **`/t:Rebuild`**. (Bitten repeatedly: `ModSlot` growth,
> `kNumPanGenerators` 7→9, 9→11 (GRAIN) and 11→14 (DUAL), stereo `WaveformCapture`.)

---

## 8. Persistence contract

Written by `PresetIO::toVar` / read by `PresetIO::applyVar`
(`Source/Audio/PresetIO.h`); the per-module work is spec-driven
(`Modules::writeState/readState`). Shape of one module object ([FormatVersion](Glossary.md#formatversion) **12**:
the file groups the objects below under `Instrument` / `LayerA` / `LayerB` - the grouping and the
field-by-field contract live in [`JASS_Preset_Format.md`](JASS_Preset_Format.md)):

```jsonc
{
  "FormatVersion": 12, "Name": "…", "Modified": false,
  "Filter":  { "Enabled": true, "Type": "Lowpass", "Cutoff": 500.0, "Resonance": 2.5 },
  "Osc1":    { "Enabled": true, "Wave": "Sawtooth", "Freq": 261.63, … },   // numbered objects, not arrays
  "Lfo1":    { … }, … "Lfo4": { … },
  "ModMatrix": { "On": true,
                 "Slots": [ { "Source": "LFO 1", "Module": "FILTER", "Param": 0,
                              "ParamName": "CUTOFF", "Amount": 0.5, "Quant": "Off" }, … ] },
                                                   // v9+: array of slot objects, Off slots omitted,
                                                   // ParamName is for the reader (ignored on load)
  "Sampler": { "Enabled": false, …, "File": "CH_01" },                     // File injected by PresetIO (by NAME)
  "StepSeq": { …, "Steps": [ { "Step": 1, … }, … ] },                     // v10: only the used steps
  "Grain":   { "Enabled": false, …, "Quant": "Off", "Key": false },
  "RackLayout": { "GENERATORS": [ { "id": "osc1", "vis": true, "alignR": false }, … ], … }   // only when non-default; by zone
}
```

Rules:

- **Choice → canonical string** (from `ParamSpec::choices`), matched back by
  name; unknown string ⇒ keep default. Bool → JSON bool; Int/Float → number.
- **Missing field / missing module object ⇒ factory default** — `applyVar`
  factory-resets *everything* first, then layers the file on top.
- The enable key name is per-module (`"Enabled"` mostly; `Master`, `CrossMod`
  and `ModMatrix` use `"On"`) — it is just a `persistKey`.
- Adding fields never bumps `kFormatVersion`; only *value/meaning* changes do
  (then write a migration — see the chain in `PresetIO.h` and
  [`JASS_Preset_Format.md`](JASS_Preset_Format.md)).
- Non-spec side channels handled directly by `PresetIO`:
  [`RackLayout`](Glossary.md#racklayout) (mirrored from the `apvts.state`
  string property), `Sampler.File`, `Perc.File` and `Vocoder.File` (re-resolved
  by name from `%AppData%\JASS\Samples` on load), [`PresetBanks.json`](Glossary.md#preset-bank)
  (global app file, not part of presets).

---

## 9. Help & localization

- One markdown file per help topic: `Resources/EN/<id>.md` +
  `Resources/DE/<id>.md` (module IDs + `zone-*` IDs). The **filename stem is
  the help ID**.
- `controller` is a header-owned page, not a module: opened by the "?" beside the controller selector (`showControllerHelp`), with its own branch in the language switch.
- Embedded via **one [`juce_add_binary_data`](Glossary.md#binary-data) target per language**
  (`JASS_HelpEN`/`JASS_HelpDE` with distinct `NAMESPACE` + `HEADER_NAME` —
  JUCE derives symbols from basenames only, so EN/DE files would collide in a
  single target).
- `HelpTextStore` registers languages explicitly; `has(id)` checks EN (the
  base language) and decides whether an info icon exists at all; `get`
  falls back DE → EN → empty.
- `helpId` aliasing lets instances share one text (LFO 1–4 → `lfo.md`) while
  the panel title stays instance-specific.
- The renderer (`UI/MarkdownRenderer.h`) supports paragraphs, `#`/`##`/`###`
  headings, `-`/`*` bullets, `**bold**`, `*italic*`, `` `code` `` — no tables,
  links or nested lists.
- **Adding a language** = new `Resources/<LANG>/` folder + one
  `juce_add_binary_data` target in `CMakeLists.txt` + one `registerLanguage`
  line in `HelpTextStore`.

---

## 10. Recipes

### 10.1 Add a parameter to an existing module

1. **Spec** — append one `ParamSpec` at the **end** of `m.params` in
   `Source/Modules/<Name>Specs.h` (append-only!).
2. **ID + wiring** — add the ID constant in `Parameters.h` (`namespace ID`)
   and the DSP wiring line in `applyToVoice`. Indexed IDs go through
   `JASS_INDEXED_ID` and must be added to `warmIndexedIds()`.
3. **If modulatable** — follow [§7](#7-mod-matrix-integration): `ModTargets`
   row (end), catalog `Param` entry (end), apply block (per-voice or global),
   `managed[]` if it should auto-enable.
4. **Persistence** — nothing: the spec drives it; old files simply lack the
   field ⇒ default. No `kFormatVersion` bump for additive fields.
5. **Help** — update `Resources/{EN,DE}/<helpId>.md` (embedded ⇒ rebuild).
6. **UI** — nothing for spec-driven modules; one body element in
   `buildRack()` for the hand-built ones (maybe a wider `SizeClass`).
7. `CHANGELOG.md` entry.

### 10.2 Add a new module

1. Write `Source/Modules/<Name>Specs.h` (`inline ModuleSpec <name>()`);
   header-only ⇒ no CMake change.
2. Register in `AllModules.h`: `#include` + append `<name>()` at the **very
   end** of `Modules::all()`.
3. `Parameters.h`: ID constants + `applyToVoice` wiring.
4. DSP class in `Source/DSP/<Name>.h` (convention: header-only,
   `setSampleRate(double)` + per-sample `process()`), embedded in
   `SynthVoice`, prepared in `prepareToPlay`. A new **`.cpp`** must be added
   to `target_sources` in `CMakeLists.txt`.
5. `ModuleBuild.cpp`: add the id to `Modules::rackOrder()` at its place. What
   data cannot say (a greying rule, a list provider, an action, a display of
   its own) goes into `<Name>Bind.h` (declared in the Specs header, included in
   `ModuleBuild.cpp`), an instrument service into a `<Name>Port.h` - see §6.
   The editor is not touched: `Modules::buildRack` walks the order list.
6. Help texts `Resources/EN/<id>.md` + `Resources/DE/<id>.md` (CMake
   re-globs; build the help targets with `/t:Rebuild /nodeReuse:false`).
   A help page that belongs to no module (like `controller`, opened by the header's "?" via
   `showControllerHelp`) needs its own opener and its own branch in the language switch.
7. Matrix exposure, PAN slot, zone placement as needed (see §7 and
   ARCHITECTURE.md §8). A new module ships `defaultVisible = false` unless the
   Init patch switches it on — the stock rack is the Init set (2026-10-03). An
   existing `RackLayout.json` does not know the new module, so it keeps this
   descriptor default there until the player saves a new default.
8. `CHANGELOG.md`.

### 10.3 Checklists for the other seams

- **New LFO**: `kNumLFOs`++ (`DSP/LFO.h`) + append `ModSource` + one
  `kLfoSourceIdx` entry (the spec factory, editor loop and persistence follow
  the constant).
- **New matrix slot count**: `ModMatrixConfig::kNumSlots` (spec loop follows).
- **New size class**: one `SizeClass` enum entry + one `sizeClassSpec` row.
- **New wavetable/sample assets**: drop files into `Wavetables/`/`Samples/`
  (globbed by CMake, embedded, [seeded](Glossary.md#seeding) on first run —
  idempotent, existing user files never overwritten).
- **New demo preset**: file in `DemoPresets/` + CMake reconfigure +
  optionally a `defaultPresetBank()` slot + README. Seeding is idempotent —
  replace the AppData copy manually when re-tuning an existing preset.

---

## 11. Known limitations / current quirks

- `ModuleDescriptor::resetParams` is dead; reset derives from the body.
- The editor's timer still reads `percLane` itself, to tell the controller which lane PERC's
  lane knobs show (`controllerPercLane`) - a parameter read, not a reach into the frame.
- `_bmad-output/project-context.md` predates the AppData rebrand and the
  format evolution (it still says `%AppData%\Synthy` and `kFormatVersion = 1`)
  — where it conflicts with this document, this document wins.
