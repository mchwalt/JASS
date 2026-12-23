# JASS — Feature Ideas

Last groomed: 2026-08-18; a Gemini review of the README sorted in 2026-12-23. Legend: effort ★ (small) … ★★★★★ (large) · coolness ★ … ★★★★★

This file carries **open ideas only**. Everything shipped lives in
[`CHANGELOG.md`](../../CHANGELOG.md); the roadmap thread is in
[`JASS_Ideen_Merge.md`](JASS_Ideen_Merge.md). Ideas that were tried or evaluated
and dropped are recorded at the bottom — with the reason — so they don't come back
by accident.

---

## Sound generation

| Idea | What it does | Effort | Coolness |
|---|---|---|---|
| **Granular synthesis** — **→ in work: Story 17.1 `GRAIN` (design decided 2026-09-21: own generator module on the SAMPLER's set, POS/SPRAY/SIZE/DENS/PITCH/QUANT/LEVEL, matrix targets position/size/pitch/level, a texture generator — not a repitcher, see Story 12.3)** | Split a sample into grains, scatter/pitch them → clouds and textures. The Epic-12 sampler already holds the raw material (zones, samples in RAM). Design notes worth keeping: model it as **three separate dimensions** — grain *position* (where in the sample), *length* (5 ms reads as metallic crush, 300 ms as a psychedelic echo), *pitch* (how far transposed) — each a matrix target, with the matrix as the control layer on top (ChatGPT, 2026-08). **Per-grain pitch quantized to a scale** relative to the played note turns randomness into music instead of dirt (Gemini, 2026-08) — the QUANT mask shipped 2026-08 is the very mechanism. First patch to try: **Chaos X → grain position** — not a random cloud but a deterministic-chaotic journey through the sample. | ★★★★ | ★★★★★ |
| **DUAL — detuned L/R pair per oscillator (Story 21.2)** — **→ built 2026-12-16** as two knobs DUAL (0-50 ct) + WIDTH on OSC 1-3 (SuperSaw first greyed, opened 2026-12-18), no bass option (a split bass keeps WIDTH 0); WAVETABLE DUAL is a possible follow-up | Each of OSC 1-3 renders a second instance DUAL cents apart (0 = off), the two spread left/right around PAN by WIDTH; both are matrix targets (a GLOBAL LFO breathes the image, S&H jumps it) — the UDO Super 6 "binaural" width without spending OSC 1 and OSC 2 on one stereo sound (Light Pad today). Measured 2026-11-11 on the maintainer's favourite demo: correlation 0.23-0.36 in the wide passages, balance jumps of 60+ dB, the bass mono. No automatic bass centring (a split bass keeps WIDTH 0); on the SuperSaw too since 2026-12-18. Not the Binaural output mode (10.3). | ★★★ | ★★★★★ |
| **Super-Saw waveform** — **→ built: Story 21.10 (2026-12-04)**, detune curve and offsets from Szabo's JP-8000 measurement; the Gemini demo measurement asked for below was not done (optional follow-up: an ear check against it) | A WAVE choice "SuperSaw" on OSC 1–3: seven detuned saws in one oscillator (the Roland JP-8000 recipe — a centre saw plus three pairs, DETUNE spreading them, a MIX between centre and sides), as the UDO Super 6 / Super Gemini oscillators offer it (maintainer 2026-11-16, read about it). Today's UNISON gets near it but spends its voices evenly and has no centre/side mix; with DUAL (21.2) the pairs could go left/right. Belongs to Epic 21 (the Gemini line). Measure a Gemini super-saw demo first (spectrum spread, the side level against the centre) before choosing the detune curve. | ★★ | ★★★★ |
| **Modal synthesis** | Resonator banks for bells and mallets — the Karplus-Strong extension. | ★★★ | ★★★★ |
| **Sympathetic string resonance** | A bank of tuned waveguide resonators on the master bus (where PERC already sits), keyed by the held notes, fed a little of the piano's output — the strings of a real piano ringing along. The effect shines with a sustain pedal — Story 22.24 (2026-12-20) brings one back; without it only currently held notes would resonate. | ★★★ | ★★ |
| **Wavetable morphing A→B→C** | Morph across up to three banks instead of one bank's position axis. Roadmap candidate. | ★★★ | ★★★★ |
| **SFZ `#include` / `#define`** | Parser support for the two preprocessor opcodes larger SFZ libraries use. | ★★ | ★★ |
| **Hard sync** | OSC 1's cycle resets OSC 2's phase; sweeping OSC 2's FREQ with the envelope or an LFO gives the screaming sync lead (Gemini, 2026-12-23). No existing block does this. The reset itself is small; the catch is aliasing: JASS's saws are naive, and a hard reset adds a step at an arbitrary point of the cycle, so listen offline first and decide whether the reset needs band-limiting. Open: how it sits with CROSS MOD, UNISON, DUAL and SuperSaw. | ★★ | ★★★★ |
| **Low-pass gate (LPG)** | The Buchla / vactrol idea: one struck, sluggish element is filter and VCA at once, so brightness and level die away together and the tail lingers - bongos, marimbas, woody basses (Gemini, 2026-12-23). Envelope → FILTER · CUTOFF plus a short ADSR gets near it today; what is missing is the vactrol's lag and its level-dependent decay. Try that patch first: only if it falls short is this a feature. | ★★★ | ★★★ |

## Engine

| Idea | What it does | Effort | Coolness |
|---|---|---|---|
| **Gain-staging concept per module** | One deliberate **input → processing → output gain** rule for every module, instead of each new sound stage solving its own level problem ad hoc (ChatGPT, 2026-08). Self-FM, the wavefolder, cross-mod and a future granular engine all move the level massively; today the only guards are hard-coded scalars and the final clamp. Not glamorous, but it decides whether the engine stays controllable as it grows. | ★★★ | ★★ |
| **FILTER SLOPE 24 dB + DRIVE (Story 21.1)** | A 24 dB/oct ladder low-pass (ZDF/TPT, saturation inside) beside today's single 12 dB biquad, plus a DRIVE knob that interacts with the resonance and a matrix target for it; SLOPE 12 / DRIVE 0 keep every old preset as it is. Measured 2026-11-11 on the Minimoog 1973 demo: a 4-pole fits, the fall above the cutoff (21-22 dB/oct total) is out of reach for a saw behind any 12 dB filter. The maintainer's listening round: Nord Lead (virtual analog like JASS) "zu harmlos", the Virus's bite and the PPG's warmth come from slope and drive. First step of Epic 21 (the Gemini line). **Built 2026-12-09** (see CHANGELOG): SLOPE 24 = ZDF/TPT ladder low-pass with tanh in its feedback / biquad-cascade high-pass; DRIVE is a tanh saturator ahead of the filter (both slopes) with level-following make-up, separate from the ladder's feedback saturation; FILTER › DRIVE in the matrix; the maintainer's ear test against the Minimoog and Virus demos is open. | ★★★ | ★★★★★ |
| **Second layer — JASS bitimbral (Story 21.3)** | Two complete sounds at once, layered or split, in one JASS — the UDO Super Gemini's "Klangteppich" (maintainer 2026-11-11: "wir bauen JASS zu einem UDO Gemini aus"). Blocked on AD-16, which revisits AD-13 (parts inside one JASS were rejected) and AD-15 (two boxes, list closed); options and open questions in the story. Last step of Epic 21. | ★★★★★ | ★★★★★ |
| **Filter keytracking** | The cutoff follows the played pitch (a TRACK knob, 0–100 %), so the timbre stays the same across the keyboard — without it, low notes read dull and high notes get choked by a fixed cutoff. Standard on the classics (Minimoog & Co.). Surfaced by the Los Niños work, 2026-08: a resonant lowpass bassline only speaks evenly over two octaves with tracking. | ★★ | ★★★ |
| **Comb filter / tuned resonator** | A short feedback delay tuned to the played note, fed by any generator: tubes, bells, sitar-like ringing out of noise or a wavetable (Gemini, 2026-12-23). KARPLUS is the same structure but only rings its own noise burst, and PHASER/FLANGER is not key-tracked. Open: a third FILTER TYPE (CUTOFF = pitch, RESO = feedback, TRACK = 100 %) or a module of its own. Related: modal synthesis above. | ★★★ | ★★★★ |
| **12 dB filter with character (Sallen-Key, diode feedback)** | A second 12 dB model that screeches at high resonance, beside today's clean biquad (Gemini, 2026-12-23). The other half of that proposal, the ZDF ladder with saturation, is built (Story 21.1), as is DRIVE. Fits the maintainer's taste for bite; first compare offline against SLOPE 12 + DRIVE to see whether a third character is really audible. | ★★★ | ★★★ |

## Sequencer

| Idea | What it does | Effort | Coolness |
|---|---|---|---|
| **Per-step accent row (story 15.2)** | A second row in the STEP SEQ: each step plays plain or accented, and the accent drives level, note length and/or a filter bump — the Korg SQ-10 / TB-303 mechanism. The Los Niños MIDI transcription (2026-08) proved the original plays **all 24 steps in two accent classes** (long/loud vs. short/quiet); our rests are the approximation. The missing feature for this whole preset class — it is also what parked the Kraftwerk "Roboter" attempt. | ★★★ | ★★★★★ |
| **STEP SEQ ⇄ MIDI import/export** | Standard MIDI files are the lingua franca for patterns: load a figure straight from a `.mid` (velocity maps naturally onto the accent row), export a figure to the DAW or MuseScore. Pairs with a preset-format rework that stores each step as its own object — MIDI note number plus the spelled name (`"C#2"`) for readability. Import/export conventions are worked out in [`Sequencer_Market_Analysis.md`](Sequencer_Market_Analysis.md). | ★★★ | ★★★★ |
| **Euclid fill for PERC** | Three parameters — steps, pulses, rotate — spread hits Euclidean-evenly over a track's grid (E(3,8) = tresillo, E(4,16) = four-on-the-floor) as a starting point the player then edits per step; the Torso T-1's entry model. The maintainer places this on **PERC**, not the melodic STEP SEQ (2026-08-23): density-first entry shines for hi-hat and percussion lanes, while a bass figure lives on *which note where*. Proposed again by Gemini 2026-12-23, for STEP SEQ too; the placement on PERC stands. | ★★ | ★★★ |
| **Probability and ratchets per step** | Per step: how often it fires (e.g. 75 %) and whether it fires as a 2x / 3x / 4x roll (Gemini, 2026-12-23; the machines that do it are in [`Sequencer_Market_Analysis.md`](Sequencer_Market_Analysis.md)). PERC pads already roll by pressure, but only at the step length, so a ratchet inside one step is new. Two extra per-step values in the pattern store and the preset (append-only). Open: how a cell shows them, what SAVE MIDI writes, and that probability makes renders non-repeatable unless seeded. PERC first, hi-hats gain most. | ★★★ | ★★★★ |

## Effects

| Idea | What it does | Effort | Coolness |
|---|---|---|---|
| **Shimmer reverb** | Pitch-shifted feedback path in the reverb → octave-up halo. Roadmap candidate. | ★★★ | ★★★★ |
| **Convolution reverb** | Load real impulse responses (cathedral, plate). The Kunstkopf mode already does HRIR convolution, so part of the machinery exists. | ★★★★ | ★★★★ |
| **EQ (3-band)** | Bass/Mid/Treble on the master bus. | ★★ | ★★★ |
| **Unison spread around the head** | In Kunstkopf / Binaural, place an oscillator's UNISON voices at different angles instead of one point (Gemini, 2026-12-23). DUAL + WIDTH already does this with two: each twin has its own HRTF position. Beyond that, every extra position costs one more HRIR convolution per oscillator and voice, so measure the CPU first; a cheaper variant gives each played *note* its own angle. | ★★★ | ★★★ |
| **Doppler on fast PAN moves** | A small speed-dependent pitch shift when an LFO or CHAOS swings PAN, so the sound seems to pass by (Gemini, 2026-12-23). PAN is an angle at constant distance, and pure circling has no Doppler of its own; a real pass-by needs a distance value, with level and delay following it. An effect to test by ear, low priority. | ★★★ | ★★ |

## Workflow & UX

| Idea | What it does | Effort | Coolness |
|---|---|---|---|
| **Sound-design pass with the existing blocks** | Before building the next engine feature, deliberately author 10–20 "impossible" sounds from what is already there — wavetable + wavefolder + cross-FM + self-FM + chaos + S&H + QUANT (ChatGPT, 2026-08). Where the attempts hit a wall tells reliably which feature JASS actually needs next; the keepers become demo presets. | ★★ | ★★★ |
| **Preset: GRAIN × CHAOS × QUANT × WAVEFOLD** | The combination two external reviewers called out after story 17.1 (2026-09-21): a GRAIN cloud on a sampled instrument, CHAOS X → POS wandering through the recording, per-grain pitches on a QUANT scale, and the WAVEFOLD folding the summed cloud into something no sample library sounds like. A candidate for the sound-design pass above, not a feature — every block exists. | ★ | ★★★★ |
| **WAV export / recording** | Record what you play. | ★★ | ★★★ |
| **Control channel + MCP bridge (Story 19.1)** | A local line-JSON control channel in the standalone (off by default, `%AppData%\JASS\control.json`, localhost only): params, presets, patterns, notes, state, an offline render to WAV — and a Python MCP server in `tools/mcp/` in front of it, so an agent can set up, play and measure the standalone the way the SoundCraft rig does for the plugin (`tools/rig/clocktest.py`). Not MCP in C++. Maintainer's ask 2026-11-05. **Stage 1 landed 2026-12-04:** the channel and its commands (params, modules, presets, patterns, notes, state, resets, agent sessions; `tools/control/jass_ctl.py`, DEVELOPER_GUIDE §7.4). **Stage 2 landed 2026-12-04:** `render` (offline render of the running engine to a 32-bit float WAV, timed notes, engine suspended meanwhile) and `window.capture` (PNG of the editor). **Stage 3 landed 2026-12-04:** the MCP bridge `tools/mcp/jass_mcp.py` (one tool per command, one persistent connection) and `measure` (onsets on the grid, level, f0; `tools/mcp/jass_measure.py`) - all three stages of 19.1 are in; 19.2-19.4 build on it. "WAV export" above can share the render path (suspend + callback lock + block loop + writer). | ★★★ | ★★★★ |
| **MIDI learn** | Bind knobs to a hardware controller. | ★★★ | ★★★★ |
| **Poly aftertouch / MPE** | Pressure (later pitch and timbre) per finger as matrix sources (Gemini, 2026-12-23; MPE is also in the roadmap, [`JASS_Ideen_Merge.md`](JASS_Ideen_Merge.md) §3). Story 22.2 kept both out of its scope; so far only the pads' pressure is read, for PERC rolls. Waits for a keyboard whose keys send it. | ★★★★ | ★★★ |
| **MiniLab display pictograms** | The display's rest view (Story 22.13) has three pictogram slots the firmware does draw (play / record / arm; which code draws which was not pinned down at the device, 2026-12-04): play while a STEP SEQ or PERC runs, record while a step or live recording runs, arm while a recording waits. Mostly a summary of what pads B1-B3 already show per module in colour — worth it only if playing on pad bank A leaves the player without that overview. Maintainer 2026-12-04: note it, no story. | ★ | ★★ |
| **Pulse width / rounded pulse** | OSC 1-3 offer only a 50 % square; there is no pulse width. FL Studio's 3x Osc 'rounded' shape, recorded 2026-12-04 (C4, single osc), measured as a narrow pulse (~1/6 low, 5/6 high) with a rounded rising edge: H2/H3 nearly as loud as H1, a gap at H5/H6, a hollow, nasal sound. A PW parameter (modulatable, PWM) would cover it and more. The 'Rounded Saw' wave was dropped (the name came from FL's shape list, the sound unspectacular); the soft-saw idea was built as Story 21.11, the pitch-tracked ROUND knob on OSC 1-3 (see CHANGELOG; a schematic wave view of the rounding is Story 21.12). Pulse width itself is still open. Gemini (2026-12-23) asks for it on SUB too, whose square is just as fixed; its other SUB wish, a +7 fifth mode, is reachable today by tuning OSC 2 or 3 a fifth up. | ★ | ★★ |
| **LFO FREE mode + slow rates (Story 20.1)** | A per-LFO FREE latch makes that LFO global: one phase for all voices, not restarted by note-on (the CHAOS pattern applied to LFOs), and the RATE floor drops from 0.1 Hz to 0.005 Hz, so a filter sweep of a minute or more survives chord changes. Trigger: the reference pad "Light in transit" (2026-11-07) opens its low-pass over ~80 s while the chords change every 8 s; today every LFO lives per voice and restarts with the key. Decided over a separate sweep module. Story drafted 2026-11-07. | ★★ | ★★★★ |
| **BASS module — second fixed voice, the PERC way (Story 20.2)** | A small monophonic bass box (WAVE, SUB, CUTOFF, RESO, ENV, GLIDE, LEVEL, PAN) summed dry into the master like PERC, driven by the STEP SEQ via a new TARGET = PATCH / BASS choice, so a pad on the keyboard and a figure play from one JASS without a DAW. Needs an architecture decision first (AD-15: where the "fixed box beside the patch" rule ends, so the part system AD-13 rejected does not creep back). Same engine as Epic 18's sequenced-bass family cut. Maintainer 2026-11-07: "wir haben ja auch PERC als zweite Stimme hineingebracht". Story drafted. | ★★★★ | ★★★★ |
| **Rack drag & drop** | Move modules between zones, reorder within a zone. Show/hide shipped long ago (MODULES panel), and the redesign delivered the enablers (stable module ids, explicit zone per `ModuleSpec`) — what's left is the layout-as-data model and the drag UI. | ★★★★ | ★★★ |
| **Macro knobs + preset morph** | One knob drives many parameters; blend A/B. **Deferred by the maintainer (2026-08)** — don't re-pitch unprompted. | ★★★ | ★★★★★ |
| **Evolution module** | Slowly mutating patches. Only worth pursuing if it targets **timbre**, not pitch (the story-14.1 lesson). | ★★★★ | ★★★ |

---

## Declined — tried or evaluated, and dropped

- **Per-voice humanize/drift (story 14.1).** Built, heard, rejected: the audible window is
  narrow (±8 ct inaudible, ±25 ct dirty), and detune between voices only sounds "analog"
  on the *same* note — which is what UNISON DETUNE is for. Across chord notes it reads as
  dirt. The code is preserved in the tag `parked/voice-humanize-drift`. If ever revisited:
  per-voice timbre/level variation, never pitch. Confirmed declined 2026-12-20 (P-SCOPE-2
  review), the timbre/level variant included. Proposed again by Gemini 2026-12-23 (a DRIFT knob
  for pitch, cutoff and envelope times) without new facts: stays declined.
- ~~**Sustain pedal (CC64).**~~ **Reopened 2026-12-20:** dropped while no pedal was on the desk;
  both keyboards in use now (MiniLab 3, MPK Mini IV) take one — Story 22.24.
- **"Wave-scraping" — the SAMPLER as a CROSS MOD source.** Declined 2026-08 as
  uncontrollable; reopened 2026-12-20 (P-SCOPE-2 review), then three offline listening rounds
  2026-12-21/22 (a drum loop on a saw at depth 2/4/8; Brass and Bass on a sine at 0.25-1;
  one round through a 12 dB low-pass + ADSR): soft was inaudible, hard was harsh noise - the
  sample's own rhythm, pitch and level decide the sound, not the player. Declined again; the
  maintainer's intention was always the WAVETABLE as the source (Story 21.14, on `develop`, accepted by ear 2026-12-22).
- **Audio-rate formant FM** (Gemini, 2026-08). The formant filter itself shipped 2026-07;
  modulating the formant frequencies at audio rate would need a direct engine path (the
  matrix runs at block rate) — engine surgery for a niche growl sound. Offline listening
  test 2026-12-20 (ratio 1 at three depths, ratio 1.41): none kept — only today's
  block-rate LFO vowel sweep sounded interesting. Stays declined.
- **"Vektor-Mischkreuz" as a stereo stepping stone** (Gemini, 2026-08). Recommended
  building a vector-mixing crossfade that JASS never had planned, to solve a stereo
  problem Epic 10 already solved differently (per-generator PAN, five output modes,
  Kunstkopf HRTF).

## Shipped since the last groom (removed above)

- **WAVETABLE as the CROSS MOD source (Story 21.14, 2026-12-22)** — on `develop`,
  accepted by ear 2026-12-22: `WAVETABLE` appended to CROSS MOD's SRC;
  consumed as the modulator while CROSS MOD is on, its AMP is the FM depth (the OSC rule), POS
  moves the timbre.
- **CROSS MOD RATIO (Story 21.15, 2026-12-22)** — released in 2026.12.4: SRC locked to DEST × 1/2, 1–8; FREE = its own FREQ.

- **LFO shapes S&H + One-Shot**, **Chaos mod source (Lorenz)** and the **QUANT scale
  mask** — the "LFO expansion" story, merged 2026-08-18 (PR #48).
- **Feedback-FM / Self-FM** — turned out to be already shipped (per-OSC FB knob since
  July); the gap was WAVETABLE/SUB coverage and taming the chaos region, closed 2026-08-18
  (PR #49: FB on both generators, DX-style two-sample damping in every self-FM path).
