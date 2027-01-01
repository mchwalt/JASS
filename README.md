# JASS – Just Another Simple Synthesizer

A polyphonic software synthesizer with an interface styled as a **19″ rack** —
sound sources, modulation, effects, a step sequencer, drums and a bass line on
one screen, played from the computer keyboard or a hardware controller. Written in **C++20 / [JUCE 9](https://juce.com/)**; runs as a
**standalone** app and as a **VST3 instrument**, on Windows and Linux.

![JASS Rack](docs/screenshots/rack.png)

**[⬇ Download the latest release](https://github.com/mchwalt/JASS/releases/latest)** ·
**[🎧 Hear the demo (MP3, ~1 min)](https://raw.githubusercontent.com/mchwalt/JASS/main/docs/Demo.mp3)** ·
**[JASS in a DAW](#jass-in-a-daw)**

Releases carry Windows and Linux builds (Standalone + VST3), produced by the CI
pipeline on every merge to `main`. The demo was recorded straight out of JASS;
depending on your browser it plays right away or lands in your downloads.

## Why this project

JASS is about building a **simple synthesizer with an intuitive interface** — one
where you get **quick first wins with good-sounding results** instead of getting
lost in menus. The goal is a **playful way into synthesis and sound processing**:
tweak a few knobs, hear something musical right away, and from there explore how
the pieces fit together — and invent your own solutions and signal paths, also
**off the beaten track**, beyond the usual textbook layouts.

Everything you need is on one screen: sources, modulation, and processing laid
out as a rack you can rearrange, with per-module and per-zone **enable / reset /
info** so nothing is hidden and every control explains itself.

## What makes it different

- **Write a figure by playing it.** Arm the STEP SEQ, press keys, and each one
  lands on the next step — SPACE leaves a rest. Up to 768 steps with accents,
  **TIE** and the 303's **SLIDE**; a `.mid` transcription loads as a playing
  figure and saves back out for the DAW.
- **Two sounds from one keyboard.** Every patch exists twice, layer **A** and
  layer **B**, like a bitimbral hardware synth: **A** / **B** switch between them
  live, **A+B** stacks them, **SPLIT** puts B under the left hand. A sequenced
  bass in B under the left hand while the right hand plays A — from one instance.
- **One JASS plays a whole piece.** The patch under your hands, a sequenced bass
  in layer B and **PERC** drums — the drums run beside the patch, dry into the
  master bus, so they never get dragged through your filter.
- **Kunstkopf output.** Every generator is placed in 3-D by convolving it with a
  measured **MIT KEMAR** head response, and a binaural early-reflection stage
  pushes the image **out of the head** on headphones.
- **GRAIN is two instruments.** A granular cloud over any recording — and, with
  **KEY** on, a formant synth: one grain per period of the played note, so the
  sample's timbre stays put while the pitch moves.
- **A matrix that speaks the rack's language.** Pick a module, then one of its
  knobs by name. Route **CHAOS** (a Lorenz orbit) to a pitch, snap it to a scale
  with **QUANT**, and the modulation writes melodies.
- **Hardware that follows the rack.** Mark a module and the controller's knobs
  are its knobs — no value jumps when they take over. Each keyboard gets its own
  layer, so two keyboards play like two manuals; the MiniLab 3's screen names
  what a knob moves.
- **An agent can turn the knobs.** A local control channel and an MCP bridge let
  Claude Code design a patch from a description, write a figure or a beat, render
  and measure it — the ear decides what is kept.
- **Sample-exact in a DAW.** As a VST3 the sequencers lock to the host clock and
  hold its grid to the sample — measured headless, not just heard.
- **Presets measured off records.** Several demos are transcribed from recordings
  and checked against spectral measurements: tempo, figure, drum pattern, filter.

## Features

**Sound sources**
- **3 oscillators** — sine / sawtooth / square / triangle / **SuperSaw** (the
  JP-8000's centre saw and three detuned pairs, with a MIX knob), each with
  **unison** (1–7 voices, detune), **self-FM** (feedback) and **ROUND**, which
  softens that oscillator's own wave before cross-mod; the module draws its wave
  on request (WAVE in its title bar). **DUAL** turns one oscillator into a
  detuned left / right pair and **WIDTH** spreads it - width from one OSC
  instead of two panned ones, on every wave including the SuperSaw
- **Cross-mod / mix modes** — additive, ring modulation, FM and hard **SYNC**
  between selectable sources, with an **HQ** switch (8x oversampling)
- **Sub oscillator** — sine/square, −1/−2 octave, tracks OSC 1
- **Wavetable oscillator** — 6 built-in banks (Basic, Digital, Harmonic, Vocal,
  PWM, Spectral), position morph, **WAV import**, own unison
- **Noise** — white / pink / brown / blue
- **Karplus-Strong** — plucked string
- **SAMPLER** — your own recordings (WAV/AIFF/FLAC/MP3, ≤60 s) through the whole
  chain: One-Shot / Loop / Reverse / **Sustain** (a set with loops holds the note
  while the key is down), SPEED 0.25×–4×, beat-locked crossfaded loops.
  **Multisampling** from a folder of `Name_C3.wav` files or an `.sfz`, with
  velocity layers. **STRETCH** decouples pitch from tempo (Signalsmith Stretch).
  The library holds 128 sets; a folder in the Samples folder is a group, and SET
  lists each group under its heading. A set is levelled when it is loaded. Sets
  load in the background.
  - 🎹 Two multisampled grand pianos are free downloads — see
    **[Optional piano multisample sets](#optional-piano-multisample-sets)**.
- **GRAIN** — granular synthesis on the SAMPLER's set: POS/SPRAY, SIZE (5–300 ms),
  DENS, a per-grain PITCH spread that **QUANT** snaps to a scale, and **KEY** for
  the formant mode. Position, size, pitch, amp and pan are matrix targets.

**Sequencers & the two boxes**
- **STEP SEQ** — a figure of up to **768 steps** (48 per page, FOLLOW flips the
  page with the playhead), transposed by the key you play. Per step: note,
  on / accent / rest, and a gate length from staccato through **TIE** to **SLIDE**.
  The first key starts it and it keeps running; a new key moves it, SPACE stops
  it. Tempo-synced or free. **LOAD MIDI / SAVE MIDI** in the title bar.
- **PERC** — eight percussion tracks (four shown at a time) on a grid of up to
  768 steps with their own kit and a level and pan per track, edited one track at
  a time — with the mouse, or from the keyboard with a writing ring (Shift+click
  or double-click a cell, then ENTER / SPACE). Runs without a key and is the clock: a
  figure started from silence enters on the next start of the drum pattern.
  **COPY** stamps a step column, **x2** doubles the pattern, **LOAD MIDI / SAVE MIDI**
  swap the beat as a drum MIDI file (the kit stays). SFZ choke groups are
  honoured (a closed hi-hat silences the open one).
- **Arpeggiator** — up / down / up-down / random, free or on the tempo (SYNC).
  Takes the same place as its layer's STEP SEQ, so only one of the two runs per
  layer — A's ARP and B's STEP SEQ play together.

**Envelopes & modulation**
- **ADSR**, **pitch envelope**, **poly glide** (mono / legato / poly)
- **4 LFOs** — sine / triangle / square / saw / S&H / one-shot, tempo sync, rates
  down to a 200 s period, and a **GLOBAL** switch: one phase for all voices that
  no key restarts, so a filter sweep can run across a whole piece
- **CHAOS** — a Lorenz attractor as a modulation source: never repeating, never
  random. X and Y ride the same orbit, so two routings drift together but not alike
- **Modulation matrix** — **8 slots**, two-step **MODULE → PARAM** routing with a
  bipolar amount and a live modulation ring on the target knob. Sources: LFO 1–4,
  envelope, velocity, Chaos X/Y, mod wheel. Targets: nearly every continuous knob, a single
  oscillator or all of them at once. **QUANT** per row snaps a pitch routing to a
  scale. A routing switches on the modules it needs.

**Processing & effects**
- **Filter** (lowpass / highpass, **12 or 24 dB** slope, **DRIVE** in front,
  resonance, keytracking) + **formant filter**
- **Comb filter** tuned to the played note: noise becomes a blown tone, a sweep
  bites
- **VOCODER** (on trial) — a recording, "the word", shapes the layer's sound: the
  layer speaks it on the notes you play. **REC** takes the word from the microphone
  (JASS app only); with **LIVE** your voice speaks while you play (the microphone in
  the app, the plug-in's Sidechain input in a DAW); 8 / 16 / 24 bands, each with a bar
  that shows its level and sets its gain; FREEZE holds the colour; SPEED, SMOOTH, LOOP,
  MIX
- **Distortion** (soft / hard clip, foldback), **wavefolding**, **bitcrusher**
- **Compressor**, **phaser / flanger**, **chorus / ensemble** (the string machine), **delay** (tempo sync), **reverb**
- **STEREO output stage** with a **PAN** per generator and five modes: Mono,
  **Pseudo-stereo** (Haas widener), **Stereo-Pan**, **Binaural** and
  **Kunstkopf (HRTF)**. PAN is a matrix target, so any source can move a
  generator around the head. **ROOM** adds the binaural early reflections.

**Two layers (bitimbral)**
- **Layer A and B** — two complete patches, 8 voices each. The **LAYERS** module
  (MASTER BUS) picks the layer you edit and hear (keys **1** / **2**: a press adds the layer,
  a double press keeps only it; the one you leave rings out; both lit = both
  play, linked editing). Level and balance per layer.
- **SPLIT** button on the on-screen keyboard (key **3**): split on / off — below
  the split key B, from it up A. Double-click, play a key — that is the split key.
  The keyboard shows both ranges in the layers' colours.
- **A STEP SEQ and an ARP per layer**: each plays its own layer, and both
  layers' patterns run at once — a bass figure in B, a second figure or an
  arpeggio in A. In a Split each hand feeds its own layer's pattern; an
  arpeggio crossing the split stays in its layer.
- **Presets** carry both layers; loading follows the A / B selection, and an older
  single-layer preset keeps your layer B. **RESET** gives B its own Init sound — a
  punchy saw bass — so a Split sounds right away.

**Playing & workflow**
- **On-screen keyboard** (mouse and computer keys) and **MIDI** input with velocity,
  **pitch bend** and **mod wheel** (a MOD MATRIX source)
- **HOLD** (KEYBOARD title bar or Enter) holds the notes you played — with SPLIT on,
  per side of the keyboard
- **19″ rack** with zones; every module and zone has **enable / reset / info**
  (context help in English and German)
- **MODULES** panel — show or hide modules per zone, reorder them by drag & drop,
  align them left or right within a row. The layout is saved; "Reset layout"
  restores the factory arrangement. A **double-click on MODULES** hides every
  module that is switched off.
- **Lists by name** — selection lists read A to Z, and a list of more than 12
  entries (SET, KIT, the matrix lists) and the MODULES panel narrow to what you type
- **One fixed size** — `<<` / `>>` at the top right step the whole window through
  0.6 … 1.0; it never shrinks because more modules are shown. A rack taller than
  the screen **scrolls**, and a click on a **zone's title** folds the zone to its
  header while it keeps playing.
- **Stereo oscilloscope + spectrum analyzer**, tapped at the final output
- **Presets** in the `.jass` format plus an auto-saved live state; demo presets
  and example wavetables ship embedded and seed on first run
- **Quick-access bank F1–F12** — one press loads, a double press assigns. **F8** is
  a plain grand piano, **F9** a grain cloud, **F11** `DAF Beat`: a bass figure
  measured off a 1981 record with the record's drum pattern underneath (needs the
  free SamsSonor kit, see below). Not on a key: **SID Reminiscence, 2 and 3**, C-64 style
  hard sync sounds, the third with a beat on the shipped **SIDDrums** kit, and
  **Comb Flute**, **Comb Bite Bass** and **Comb Slow Ride** for the comb filter, and
  **String Machine** for the ensemble chorus.
- **Randomize** the whole rack, **reset** a module, a zone or everything — a
  module's ↺ returns to the loaded preset, Shift + ↺ to the factory values

<img src="docs/screenshots/Modules.png" alt="MODULES panel" width="360">

## Hardware controllers

In the standalone app a MIDI controller does more than play notes:

- **Profiles as files** — a JSON file in `%AppData%\JASS\Controllers` maps a
  device's knobs, faders, pads and buttons. Factory profiles for the **Arturia
  MiniLab 3** and the **Akai MPK Mini IV** ship and update themselves unless you
  edited them; `Generic (GM)` covers any other keyboard.
- **KEYS** (title bar) — set up once per MIDI input: its profile and its layer —
  following the A / B / SPLIT selection, or always A, or always B.
- **Knobs follow the marked module** — click a module or step through the rack
  with one knob, and the others move its controls left to right; Shift picks the
  bank of a large module. Soft takeover: a knob moves the value it finds.
- **Pads play PERC's eight tracks**, and PERC records them live the way drum
  machines do — the pattern loops and every pass adds to the last. A second pad
  bank switches STEP SEQ A / B and PERC; the MiniLab's pads light up with their state.
- **Transport and tap tempo** from the controller, and on the MiniLab 3 a
  display showing the marked module and the value a knob moves.

A controller can be plugged in while JASS runs: tick its port in Options > Audio/MIDI
Settings. The in-app help has a controller page (the **?** in the header, left of
the help language). In a DAW the host maps knobs and faders; notes on channel 10
still drum PERC.

## Agents at the knobs (experimental)

The standalone opens a local control channel when `%AppData%\JASS\control.json`
exists (127.0.0.1 only; nothing listens without the file).
[`tools/mcp/jass_mcp.py`](tools/mcp/jass_mcp.py) bridges it to MCP, so Claude Code
or another MCP client can set knobs, load and save presets, write STEP SEQ figures
and PERC beats, render and measure. Built on it:

- **Sound from words** — start from INIT, read the module help, set the knobs,
  render, measure against a word table; a sound is saved only under a name you
  approve. The demos *Warm Bite Bass*, *Glass Wave Pad* and *Bite Saw Lead* came
  out of these sessions.
- **Patterns from a description** — "a DAF-style bass figure in G minor" turns into
  a checked figure ([`tools/patterns/jass_pattern.py`](tools/patterns/jass_pattern.py)).
- **Sound matching** — measure a reference note and work towards it
  ([`tools/match/`](tools/match/README.md)).

The protocol is documented in
[`docs/DEVELOPER_GUIDE.md`](docs/DEVELOPER_GUIDE.md).

## JASS in a DAW

The same build runs as a **VST3 instrument**. In a host, JASS

- follows the **host clock** — STEP SEQ and PERC lock to tempo, song position and
  transport. PLAY starts the figure at step 1, STOP stands it still, PLAY again
  continues; a note from the track sets its root.
- exposes **one parameter per knob, grouped by module**,
- keeps its **patterns in the plugin state**, so they travel with the project,
- plays at its **standalone level**.

The rack is two layers plus the PERC drums by design — more voices
of music are more JASS instances on more tracks, and two instances stay in phase.

**Tested in:** Bitwig Studio 6.1, Cubase Elements 15 and Waveform Free 14
(Windows and Linux), by ear — and cross-checked headless in
[SoundCraft](https://github.com/storytold/soundcraft), a scriptable Rust host,
where the sequencer clock holds the host grid **to the sample** over four bars at
two tempi. Host-by-host record:
[`docs/notes/DAW_Candidates.md`](docs/notes/DAW_Candidates.md). #SoundCraft

## Build & run

**Prerequisites:** Visual Studio 2022 (C++ Desktop workload), CMake, Git.
JUCE is a **Git submodule** (only the commit pointer lives in this repo).

**CPU:** builds target **AVX** (`/arch:AVX`, `-mavx`), so a processor older than
Sandy Bridge / Bulldozer (both 2011) will not run JASS. That is deliberate: the
DSP is measurably ~3× faster than the SSE2 default, and AVX2 was measured to add
nothing on top, so the lower of the two equally fast baselines was chosen.

```powershell
# 1. Clone with the JUCE submodule
git clone --recurse-submodules <repo-url> JASS
cd JASS
#   (if already cloned without --recurse-submodules:)
git submodule update --init --recursive

# 2. Configure (generates build/ via CMake)
cmake -B build -G "Visual Studio 17 2022"

# 3. Build the standalone (Release)
& 'C:\Program Files\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\MSBuild.exe' `
    build\JASS_Standalone.vcxproj /p:Configuration=Release /m
```

**Output:**
- Standalone: `build\JASS_artefacts\Release\Standalone\JASS.exe`
- VST3: `build\JASS_artefacts\Release\VST3\JASS.vst3` (target `JASS_VST3.vcxproj`)

> Note: MSBuild slash arguments (`/m`) get mangled in Git Bash — run the build
> from **PowerShell**.

### Testing

The selftest (`JASS_Render --selftest` and the Python selftests) checks the
logic and runs on GitHub for every PR; sound and
look are still accepted **by ear and eye**, against measured references (see
the CHANGELOG for the reasoning per change).

The **plugin build** has one scripted check on top of that:
[`tools/rig/clocktest.py`](tools/rig/clocktest.py) drives `JASS.vst3` headless in
[SoundCraft](https://github.com/storytold/soundcraft) (fork `mchwalt/soundcraft`),
loads a sequencer figure as plugin state, bounces four bars and measures every
onset against the host's 1/16 grid — at 120 and 90 BPM, with a note entering
mid-bar, with two instances on two tracks, and with a bounce that starts off the
grid. The same rig found the two host-only bugs fixed in 2026.11.0 (a fresh
instance silent, the Init patch 6 dB hot) before any DAW session did. Recipe and
results: [`docs/notes/DAW_Candidates.md`](docs/notes/DAW_Candidates.md).

## Project layout

```
Source/
├─ PluginProcessor.*      Audio processor, APVTS, live state, app-data setup
├─ Modules/               Declarative module specs (one module = one place):
│                         <Name>Specs.h generate APVTS params + rack descriptor
├─ Audio/
│  ├─ Parameters.h        parameter IDs + applyToVoice()
│  ├─ PresetIO.h          .jass import/export, version migration
│  ├─ PatternStore.h      STEP SEQ figure + PERC grid (content, not parameters)
│  └─ SynthVoice.*        one voice (oscillators, generators, effects)
├─ DSP/                   Oscillator, Noise, KarplusStrong, WavetableBank,
│                         BiquadFilter, LFO, ADSR, Effects, ModMatrix …
└─ UI/                    rack editor + knob/display components
```

## Docs

**For developers:**

- **[`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md)** — system architecture: layers,
  audio signal flow, threading & RT-safety, state/persistence, UI architecture
- **[`docs/MODULE_SYSTEM.md`](docs/MODULE_SYSTEM.md)** — the declarative module-spec
  system ("one module = one place") + recipes for adding parameters & modules
- **[`docs/DEVELOPER_GUIDE.md`](docs/DEVELOPER_GUIDE.md)** — build, dependencies,
  versioning/CI, all configuration surfaces, compile-time tunables, build gotchas

**Reference:**

- **[`docs/JASS_Preset_Format.md`](docs/JASS_Preset_Format.md)** — the `.jass` preset format
- **[`docs/Glossary.md`](docs/Glossary.md)** — glossary (German)
- **[`tools/README.md`](tools/README.md)** — helper scripts (HRTF table, piano packs,
  host-clock rig, MIDI monitor)
- `docs/notes/` — internal ideas, research & cheat-sheet notes (not official docs)

## Versioning

JASS uses **CalVer** — `YYYY.MM.MICRO` (e.g. `2026.11.0`) — shown in the header
subtitle and the right-click title info menu. Changes land on `main` only via pull
requests, and each merge bumps the version. See **[`CHANGELOG.md`](CHANGELOG.md)**.

The app version is independent of the preset **`FormatVersion`** (an integer schema
contract — see [`docs/JASS_Preset_Format.md`](docs/JASS_Preset_Format.md)).

**Releases / CI.** A GitHub Actions pipeline (`.github/workflows/release.yml`) runs on
every merge to `main`: it derives the next CalVer, builds Windows + Linux artifacts
(Standalone + VST3), and publishes them to a GitHub release.

**Contributing.** Don't push to `main` directly — use a branch + PR. Enable the
local guard hook once per clone:

```sh
git config core.hooksPath .githooks
```

## License

JASS is released under the **[GNU AGPL v3](LICENSE)**.

JASS embeds **JUCE 9** as a submodule. JUCE is dual-licensed (**AGPLv3 or a
commercial JUCE licence**); JASS's AGPLv3 matches JUCE's free tier exactly.
Distributing JASS under other terms requires an appropriate JUCE licence.
(For a desktop instrument the AGPL behaves like the GPL — the network clause
only matters for hosted services.)

### Third-party data & code

The **Kunstkopf (HRTF)** output mode uses the **MIT KEMAR** HRTF measurements
(Bill Gardner & Keith Martin, MIT Media Lab, 1994), embedded as
[`Source/DSP/KemarHrir.h`](Source/DSP/KemarHrir.h). The data is provided free with
no restrictions on use, provided the authors are cited — see
<https://sound.media.mit.edu/resources/KEMAR.html>. The embedded header is
regenerated from the original set by [`tools/gen_kemar_hrir.py`](tools/gen_kemar_hrir.py)
(see [`tools/README.md`](tools/README.md)).

The SAMPLER's **STRETCH** mode (pitch/time decoupling) uses **Signalsmith Stretch**
by Geraint Luff / Signalsmith Audio Ltd. (MIT license), vendored under
[`Source/ThirdParty/signalsmith-stretch/`](Source/ThirdParty/signalsmith-stretch/)
together with its `signalsmith-linear` FFT dependency — see
<https://github.com/Signalsmith-Audio/signalsmith-stretch> and the license files
in that folder.

### Optional piano multisample sets

Two real grand pianos play beautifully through the SAMPLER. They are not part
of the repository (≈65 MB of samples don't belong in git history) — download
them as ready-made zips from the
[**piano-pack-v2 release**](https://github.com/mchwalt/JASS/releases/tag/piano-pack-v2)
and unzip into `%AppData%\JASS\Samples\`:

- **JASS-SplendidPiano.zip** — AKAI's Steinway recordings (samples Public
  Domain), four velocity layers (PP/MP/MF/FF), 242 regions. Ships a
  `NOTICE.txt` crediting the upstream SFZ mapping at
  [sfzinstruments/SplendidGrandPiano](https://github.com/sfzinstruments/SplendidGrandPiano).
- **JASS-SalamanderPiano.zip** — Alexander Holm's Yamaha C5
  ([sfzinstruments/SalamanderGrandPiano](https://github.com/sfzinstruments/SalamanderGrandPiano),
  **CC BY 3.0**), four velocity layers (v4/v8/v12/v16) with the natural
  stretch tuning; `ATTRIBUTION.txt` inside carries the license details and
  the change list. (Builds without velocity layers use
  [piano-pack-v1](https://github.com/mchwalt/JASS/releases/tag/piano-pack-v1).)

Picking either set in the SAMPLER auto-configures the module as an instrument
(One-Shot, no STRETCH, its own release; ENVELOPE off and Stereo-Pan output when
the sampler is the sole generator).

Both zips are reproducible from source: `python tools/build_piano_zips.py`
fetches the upstream repos (shallow) and assembles them around the curated
`.sfz` files in [`tools/piano-packs/`](tools/piano-packs/).

### Optional orchestra sets

Strings and brass for the SAMPLER, from two free orchestra libraries. Neither is
part of the repository.

**VSCO 2 Community Edition** (Versilian Studios; recorded by Sam Gossner and
Simon Dalzell, **CC0** / public domain) - download **JASS-VSCO-Orchestra.zip**
(≈225 MB) from the
[**orchestra-pack-v1 release**](https://github.com/mchwalt/JASS/releases/tag/orchestra-pack-v1)
and unzip into `%AppData%\JASS\Samples\`. It brings four sets, listed under
their groups `String` and `Brass`:

- **VSCO Strings** - cello section below G3, violin section from G3 up.
- **VSCO Violas** - viola section.
- **VSCO Brass** - tuba, tenor trombone and trumpet, each on its stretch of the keyboard.
- **VSCO Horn** - french horn.

The recordings are unchanged; the `.sfz` beside them is written for JASS (key
ranges, velocity layers, a level per zone). They carry no loop points, so a note
ends with its recording. Each set has a `NOTICE.txt` naming the source. The zip
is reproducible: `python tools/build_orchestra_zip.py`.

**Sonatina Symphonic Orchestra** (Mattias Westlund, continued by Peter Eastman,
**Creative Commons Sampling Plus 1.0**) - nothing is redistributed here. Download
version 4.0 from [peastman/sso](https://github.com/peastman/sso/releases), unzip
it and let the script build six sets from it (looped brass sections, horns with
two velocity layers, a mixed chorus):

```
python tools/orchestra-packs/sso_sets.py "<...>/Sonatina Symphonic Orchestra" <output folder>
```

Move the `SSO ...` folders from the output folder into `%AppData%\JASS\Samples\`,
into a subfolder such as `Brass` or `Choir` if you want them grouped. The script
needs Python with numpy.

### Optional drum kit

The `DAF Beat` demo (F11) plays its drums through **PERC**, which needs a mapped
drum kit. It expects
[**SamsSonor**](https://github.com/sfzinstruments/SamsSonor) — Sam Greene's kit,
mapped to SFZ by kinwie, **CC BY-SA 4.0**, ~35 MB. Nothing is redistributed here:
download the repository yourself and drop it into `%AppData%\JASS\Samples\` as
its own folder, so that `SamsSonor.sfz` sits next to its `Samples/` directory.
JASS loads it straight from the upstream `.sfz` — no curated copy in between.

Any other mapped `.sfz` kit works too — Alexander Holm's
[**Salamander Drumkit**](https://archive.org/details/SalamanderDrumkit) (CC BY-SA
3.0, ~370 MB) for instance. Note that its hi-hat choke is wired around a CC64
pedal, which JASS's SFZ loader does not read: as shipped, its closed hat silences
nothing. Adding `off_by=1` to the closed-hat groups and `group=1` to the open ones
in your copy of the `.sfz` is enough to get the usual behaviour.
