# JASS `.jass` Preset Format (nested, v12)

JASS stores patches as **JSON** files with the extension `.jass`. The format is
**nested** (one object per module) and versioned; the current version is
**`FormatVersion: 12`** (defined as `PresetIO::kFormatVersion`).

- **Format:** JSON, UTF‑8. File extension `.jass`.
- **Canonical source:** each module declares its own parameters and JSON shape in
  `Source/Modules/<Name>Specs.h`; the serializer walks those specs
  (`Modules::writeState` / `readState`), so the spec files — not this document —
  are the single source of truth for field names. This doc describes the
  *structure*.
- **Serializer:** `Source/Audio/PresetIO.h`.
- **Terms & abbreviations:** see the [Glossary](Glossary.md) (e.g.
  [APVTS](Glossary.md#apvts), [LiveState](Glossary.md#livestate),
  [FormatVersion](Glossary.md#formatversion), [Seeding](Glossary.md#seeding)).

## Locations (`%AppData%\Roaming\JASS\`)

| Purpose | Path |
|---|---|
| Root | `%AppData%\Roaming\JASS\` |
| Named presets | `%AppData%\Roaming\JASS\Presets\*.jass` |
| **Live state** | `%AppData%\Roaming\JASS\LiveState.jass` |
| Loaded WAV wavetables | `%AppData%\Roaming\JASS\Wavetables\*.wav` |
| Default rack layout | `%AppData%\Roaming\JASS\RackLayout.json` — grouped by zone, `{"GENERATORS": [{id, vis, alignR}, …], …}` in rack order, one module per line; the list order is the position. The same shape as a preset's `RackLayout` field (the flat `{id, zone, pos, vis, alignR}` list from before 2026-10-03 still loads); what "Reset layout" and the zone ↺ restore. Seeded on first run, rewritten by "Save as default", hand-editable. |
| F-key bank | `%AppData%\Roaming\JASS\PresetBanks.json` — twelve preset names |
| UI settings | `%AppData%\Roaming\JASS\Settings.json` — flat string map (e.g. the last folder per file chooser, and `Keyboards`, Story 22.20: a JSON array string, one `{"name": <MIDI input name>, "profile": <profile name> | "none" | "", "layer": "follow" | "A" | "B"}` per device; `""` or an unknown profile = the first-seen default (the profile whose `match` is in the name, else Generic (GM)), a bad layer = follow, a row without a name is dropped. The older `ControllerProfile` (22.1) and `LayerBChannel` (22.19) are no longer read and are removed on the next write of `Keyboards`) |

### LiveState
The standalone app **auto‑loads** `LiveState.jass` on startup and **auto‑saves**
it on every change (debounced ~1.5 s) and on exit, so you resume exactly where
you left off. As a **VST3** in a host (e.g. REAPER) the host owns project state
and LiveState is left untouched.

### Auto‑migration (one‑time)
On first launch JASS checks for the legacy `%AppData%\Synthy` folder and, if the
new `%AppData%\JASS` folder does not yet exist, copies presets/LiveState across
(`migrateLegacyAppData`). Old flat `.synthy` files are converted to the current
nested format on load.

## Structure

```jsonc
{
  "FormatVersion": 12,
  "Name": "Matrix Demo",
  "Modified": false,        // LiveState only: true = unsaved working state (header shows "Current State")

  // v11: grouped by what a module belongs to (AD-16). One nested object per module inside each
  // group (spec-driven; field names come from Source/Modules/*Specs.h, `layered` decides the group).
  "Instrument": {           // exists once: master bus, sequencers, boxes, displays, keyboard, LAYERS
    "Master":     { "On": true, "Volume": 0.5, "Tempo": 130.0 },
    "Stereo":     { "Enabled": true, "Width": 0.5, "Time": 12.0 },
    "Compressor": { "Enabled": false, "Threshold": -18.0, … },
    "Perc":       { …, "File": "RoboterDrums", "Lanes": [ … ] },
    "Layers":     { "Mode": "Single", "Split": 48, "Focus": "A",
                    "ALevel": 1.0, "BLevel": 1.0, "APan": 0.0, "BPan": 0.0 }
    // … Chaos, Scope, Spectrum, Keyboard, PresetBank
  },
  "LayerA": {               // layer A's patch: the 31 patch modules (incl. StepSeq, Arp, Vocoder)
    "Filter":  { "Enabled": true, "Type": "Lowpass", "Cutoff": 500.0, "Resonance": 2.5, "Track": 0.0, "Slope": "12", "Drive": 0.0 },
    "Osc1":    { … },
    "Sampler": { …, "File": "Splendid" },
    "Vocoder": { "Enabled": true, "Bands": "16", "Speed": 1.0, "Smooth": 40.0, "Loop": false, "Mix": 1.0, "Live": false, "File": "Take 001" },   // File = the word, by name; absent = no set
    "ModMatrix": { "Enabled": true, "Slots": [ … ] },
    "StepSeq": { …, "LatchRoot": 46, "Steps": [ … ] }   // v12: the layer's own STEP SEQ (figure + latch)
    // … Osc2/3, Sub, Noise, Karplus, Wavetable, Grain, CrossMod, Adsr, PitchEnv, Glide,
    //   Lfo1..4, Arp, Comb, Formant, Distortion, Wavefold, Bitcrush, Phaser, Chorus, Delay, Reverb
  },
  // Optional. Layer B's patch, same object and field names as LayerA. Written when B is on or
  // differs from a fresh layer; absent ⇒ B at defaults, off.
  "LayerB": { … },

  // Optional. Only present when the rack layout differs from the factory default.
  "RackLayout": { "GENERATORS": [ { "id": "osc1", "vis": true, "alignR": false }, … ], … }   // by zone, in rack order
}
```

**Layers (AD-16).** v11 groups the file: `Instrument`, `LayerA`, `LayerB`. Up to v10 the
instrument modules and layer A's modules sat together on the root (B, when present, in `LayerB`);
readers take both shapes — a v10 file is a valid single-layer preset. Which module is a patch
module is the spec's `layered` flag; in the APVTS layer B's parameters are layer A's ids with the
prefix `b`. **Loading (revised 2026-11-23):** a file **with** `LayerB` loads whole whatever is lit —
both layers, the instrument and its `Layers` settings including `Focus` (the A / B selection it
was saved with); a file **without** `LayerB` (every preset from before the layers) says nothing
about B, so it loads the instrument + `LayerA` and B, the selection and the LAYERS settings stay
as they are; with **B alone** lit the file's `LayerA` goes into layer B only. `LayerB` is written only when B differs from its Init sound or a mode other
than Single is set, so a single-layer sound stays a single-layer file; read without the header's
LOAD (LiveState, a fresh load), a missing `LayerB` puts B at its Init sound. `Layers.Mode` is Single (no split) or Split; outside a Split the A / B selection decides what
plays. `Dual` (written until 2026-11-23, when the MODE knob went) reads as Single. Develop files of
2026-11-16 carried a `BOn` switch instead (B on + `Split` = Split, anything else = Single).

Field renames never break old files: a `ParamSpec` may carry a `legacyPersistKey`, and the
reader falls back to it when the current key is missing. Writes always use the current key.
So far (all 2026-08): `Sub.Level` → `Sub.Amp`, `Sampler.Level` → `Sampler.Amp`,
`Perc.Level1..4` → `Perc.Amp1..4` (lanes 5–8 never had a `Level` key).

Fields appended without a version bump (missing ⇒ default, so older files load unchanged):

| Field | Since | Meaning |
|---|---|---|
| `Vocoder` (object) | 2026-12-30 (Story 21.19) | `Enabled`, `Set`, `Bands` (`"8"` / `"16"` / `"24"`), `Speed`, `Smooth`, `Loop`, `Mix`, and `File` (below). Absent ⇒ off. Per layer. |
| `Vocoder.Gain1` .. `Gain24` | 2027-01-01 (Story 21.20) | The bars' gains in dB (- 24 .. + 6), on the 24-band grid whatever `Bands` is: at 8 and 16 bands each value belongs to the bar nearest in pitch, a bar is the mean of its values. Absent ⇒ 0 dB. Per layer. |
| `Vocoder.Freeze`, `Held`, `HeldBands` | 2027-01-01 (Story 21.20) | FREEZE, and the colour it holds: `Held` = one level per band, `HeldBands` = 8 / 16 / 24, the bars they belong to. `Held` is written only while `Freeze` is true; a file that is lit without it holds nothing (silent at MIX 1). Absent ⇒ off. Per layer. |
| `Vocoder.Live` | 2027-01-01 (Story 21.20) | LIVE: the voice at the input shapes the sound in place of the word. Absent ⇒ off. Per layer. |
| `Sampler.Amp` above 1 | 2026-12-30 (Story 12.14) | The range is 0..2 (was 0..1). What a value sounds like moved without a version bump: a set is levelled to -1 dBFS when it is loaded, so a file with a set below full level plays louder than before. |
| `Sampler.Mode` = `"Sustain"` | 2026-12-29 (Story 12.9) | A fifth label beside `"One-Shot"`, `"Loop"`, `"Reverse"`, `"Rev-Loop"`: the set's own loop holds the note. An older JASS does not know it and plays its default. |
| `Chorus.Type` | 2026-12-28 (Story 21.18) | `"Chorus"` or `"Ensemble"` (three delay lines, the string machine). **Absent ⇒ `"Chorus"`**, the sound of every older file - although the parameter's default is `"Ensemble"` (the one key where absent is not the default: `ParamSpec::absentInFile`). An older JASS ignores the key and plays the chorus. Per layer. |
| `CrossMod.Mode` = `"SYNC"` | 2026-12-23 (Story 21.16) | A third label beside `"RingMod"` and `"FM"`: hard sync. An older JASS does not know it and plays its default, `"RingMod"`. |
| `CrossMod.Oversample` | 2026-12-23 (Story 21.16) | CROSS MOD's HQ switch: `true` runs SRC and DEST at 8 times the sample rate. **Absent ⇒ `false`**, the sound of every older file. Per layer. |
| `CrossMod.Ratio` | 2026-12-22 (Story 21.15) | CROSS MOD's RATIO, by label: `"FREE"`, `"1/2"`, `"1"` … `"8"` (always a string). A number runs the SRC at DEST's frequency × that number instead of its own `Frequency`; **absent ⇒ `"FREE"`**. Per layer. |
| `Perc.Lanes` lanes 5–8 | 2026-11-28 (Story 16.4) | PERC has **eight** lanes: the `Lanes` array carries eight lane objects (lanes 1–8, in order). A file with four loads lanes 5–8 at their defaults (Note 39, 37, 45, 49; Amp 0.8; Pan 0) and empty. The lane the NOTE / AMP / PAN knobs edit (`percLane`) is view state and is **not** written; a load leaves it where it is. |
| `Glide.BendRange` | 2026-11-28 (Story 22.2) | The layer's pitch-bend range in semitones, integer **0–24**, up and down alike; **absent ⇒ 2**. Per layer (`LayerA.Glide`, `LayerB.Glide`) and independent of `Glide.Enabled`. The bend itself and the mod wheel's position are where the hardware stands and are never stored. |
| `Perc.Lanes[].Vel` | 2026-11-28 (Story 22.10) | The lane's step velocities from live recording: two hex digits per step (`"7F00..40"`, `00` = rest), as long as `Steps` (two characters per step). Written **only** when the lane holds a hit softer than 127; **absent ⇒ every hit of `Steps` at full strength (127)**. `Steps` still decides which steps are hits; a `Vel` pair of `00` or garbage on a hit reads as 127. |
| `Perc.Velocity` | 2026-11-28 (Story 22.10) | PERC's **VELOCITY** switch: `true` = each step fires at its stored velocity / 127 of the lane's Amp, `false` = every step at full level. **Absent ⇒ false**, so every older file plays as before. |

### Fields that are not parameters

These fields sit next to the spec-driven ones because what they carry has no knob:

| Field | Meaning |
|---|---|
| `Sampler.File` | Name of the selected sample **set**. `Sampler.Set` is a session-local index into whatever is installed, so the name is what actually survives a move to another machine; it is re-resolved on load, and fetched in the background if the set is not loaded yet. A set is found by its name in any group. A name the library does not hold is kept: the list shows it with '(missing)', the module is silent, and saving writes the name back (Story 12.8). |
| `Perc.File` | The same for PERC's drum **kit** (`Perc.Kit` is the index; 0 means "no kit"). A preset carrying only the index would point at whatever set happens to sit there — for a drum pattern, usually a piano. |
| `Vocoder.File` | The same for VOCODER's word (`Vocoder.Set` is the index; 0 means "no set"). Absent = no set. |
| `StepSeq.LatchRoot` | MIDI note the STEP SEQ figure is **latched** to, or the field is absent. Since the latch outlives the key that started it, a patch can be saved while a figure is running — and this is what makes it come back running, on the same note. **Absent ⇒ the patch loads silent** *and* clears whatever the previous patch left running. |
| `StepSeq.Steps` | **v7 (story 15.2):** the 32 steps as an **array of note objects** — `{ "On": true, "Note": 46, "Name": "Bb1", "Accent": true }` — replacing the flat `Pitch1`/`Step1`/… keys (still read from older files). `Note` is the **absolute MIDI note and canonical**; `Name` is generated for the reader's eyes and ignored on load, so the two can never diverge; `Accent` is omitted when plain in v7–v9 files (since v10 every field is always written). Absolute pitch is resolved against `LatchRoot` (or C3 = 48 when absent), and the engine keeps root-relative offsets internally — the figure still transposes with the played key. **v8 (story 15.7)** adds `"Gate"` to the step object: an integer **5–100** (percent of the step, scaled by the module's global GATE) or the string **`"TIE"`** (held through the boundary; the next step takes over without a retrigger) or **`"SLIDE"`** (the same, gliding — the 303). **Omitted ⇒ 100** (v8/v9 files omit it at 100; since v10 it is always written), which is exactly the pre-v8 behaviour, so every v7 file loads bit-identically. |
| `Perc.Lanes` | **v9:** the drum lanes (four; eight since Story 16.4) as an **array of lane objects** — `{ "Note": 36, "Name": "Bass Drum 1", "Amp": 0.8, "Pan": 0.15, "Steps": "X...X...X...X..." }` — replacing the flat `Note1`/`Amp1`/`Pan1`/`Step1_1`… keys (still read from older files). `Note` is the kit key and canonical; `Name` is the GM drum name, generated for the reader and ignored on load; `Pan` was omitted when centred in v9 files (always written since v10); `Steps` is the lane's step row as one string, `X` = hit, `.` = rest — exactly the row the PERC grid shows. |
| `ModMatrix.Slots` | **v9:** the routing slots as an **array of slot objects** — `{ "Source": "LFO 1", "Module": "FILTER", "Param": 0, "ParamName": "CUTOFF", "Amount": -0.15, "Quant": "Major" }` — replacing the flat `Slot1Source`/… keys (still read from older files). `Source` and `Module` keep their label form (the append-only combo contract is unchanged) — the sources are `LFO 1`, `Envelope`, `Velocity`, `LFO 2`, `LFO 3`, `LFO 4`, `Chaos X`, `Chaos Y` and, since 2026-11-28 (Story 22.2), `Mod Wheel` (MIDI CC 1; the pre-v3 flat keys spell them `LFO1` … `ChaosY`, `ModWheel`); `Param` stays the persisted **integer index** into the module's param list and is canonical — `ParamName` spells it out for the reader and is ignored on load; `Quant` was omitted at `"Off"` in v9 files (always written since v10). |

None of them is automatable, and none appears in the modulation matrix. (The steps' underlying
on/off/accent/pitch values ARE parameters and do take part in RANDOM.)

## Load semantics

- **A preset is a complete snapshot.** On load, JASS first **factory‑resets every
  parameter to its default** (and clears the rack layout), then layers the file's
  values on top.
- **Missing fields ⇒ factory default.** A field the file omits (e.g. a feature
  added after the preset was saved) lands on its default — it does *not* inherit
  the previously loaded patch's value. LiveState always contains all current
  fields, so its round‑trip is unaffected.
- **`FormatVersion`** is reserved for *value* migrations (a field whose meaning
  changed). Merely adding new fields needs no version bump — the missing⇒default
  rule handles that. Version history: `v3` = nested per module (flat before);
  `v4` folded the LFO's built‑in target into modulation‑matrix slots; `v5` split
  the matrix DEST into MODULE + PARAM combos; `v6` sorted the matrix
  module/param catalog A→Z (the persisted PARAM index was remapped); `v7` moved
  the STEP SEQ steps into the `StepSeq.Steps` array of note objects (see above);
  `v8` added the step objects' `Gate` field (percent / `"TIE"` / `"SLIDE"`);
  `v9` moved the PERC lanes and the MOD MATRIX routings into the `Perc.Lanes`
  and `ModMatrix.Slots` arrays (structure only — every value is unchanged);
  `v10` writes **every field, defaults included** — a reader should not need
  to know the defaults by heart. Loading still accepts omissions (missing ⇒
  default), only the writer stopped producing them.
  `v11` groups the modules into `Instrument`, `LayerA`, `LayerB` (AD-16;
  structure only — every value is unchanged).
  `v12` (Story 21.8) makes STEP SEQ and ARP patch modules: `StepSeq` (with its
  `Steps` and `LatchRoot`) and `Arp` move from `Instrument` into `LayerA` /
  `LayerB`, and their `LayerTarget` field is gone. A v11 file's
  `Instrument.StepSeq` / `.Arp` is read into the layer(s) its `LayerTarget`
  named — `Auto` / `A`: layer A, `B`: layer B, `A+B`: both.
  This integer contract is independent of the app's CalVer version.
- **Migration & backups.** Presets older than the current `FormatVersion` are
  upgraded to the current format — both by the startup batch pass (`convertOldPresets`)
  and when you open an older file via the LOAD dialog. **Before rewriting, the original
  is copied to `%AppData%\JASS\PresetsBackup\`.** The direct LOAD path also **fails
  loudly** (a visible message) on a corrupt / non‑JASS file instead of silently
  resetting to defaults, and it tells you when a file was migrated (from which version).
- **Quantization:** values snap to each parameter's step, so a round‑trip may
  differ by less than one step.
- **Enum fields** are stored as the choice string (e.g. `"Lowpass"`,
  `"SoftClip"`), matched by name back to the parameter's choice list.

## Notes

- **Built‑in wavetable banks** ship embedded and seed into
  `%AppData%\JASS\Wavetables\` on first run. `WavetableBankIndex` 0..5 are the
  built‑ins; higher indices reference user‑loaded WAVs.
- **Demo presets** (`DemoPresets/*.jass`) are embedded and auto‑seed into the
  Presets folder on first run.
