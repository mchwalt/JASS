# JASS — Feature Ideas

Last groomed: 2026-12-23 (shipped ideas moved out, a Gemini review of the README sorted in); 2026-12-24 the ideas from the [Tyrell N6 comparison](Tyrell_N6_Comparison.md) were added and corrected after a Fable story review (its shortlist is in §6 there) - the maintainer has not judged them yet. Legend: effort ★ (small) … ★★★★★ (large) · coolness ★ … ★★★★★

This file carries **open ideas only**. Everything shipped lives in
[`CHANGELOG.md`](../../CHANGELOG.md). (The July 2026 roadmap merge with
ChatGPT's idea brief was folded in here and deleted 2026-12-23; git has it.) Ideas that were tried or evaluated
and dropped are recorded at the bottom — with the reason — so they don't come back
by accident.

---

## Sound generation

| Idea | What it does | Effort | Coolness |
|---|---|---|---|
| **Modal synthesis** | Resonator banks for bells and mallets — the Karplus-Strong extension. | ★★★ | ★★★★ |
| **Sympathetic string resonance** | A bank of tuned waveguide resonators on the master bus (where PERC already sits), keyed by the held notes, fed a little of the piano's output — the strings of a real piano ringing along. The effect shines with a sustain pedal — Story 22.24 built it 2026-12-21; without one only currently held notes would resonate. | ★★★ | ★★ |
| **Choir, guitar, saxophone, brass section** | The maintainer's wish (2026-12-28): a choir, a guitar, a saxophone and a brass section (added the same day) - as modules of their own, or better through the SAMPLER? Open, to be answered before any story. The choir means a real mixed choir of singers (maintainer, 2026-12-28), not a chorus effect and not a vowel pad - so recordings, which points to the SAMPLER. Strings were split off: Story 21.18, an Ensemble type for the CHORUS. A first reading, not yet judged: all three are sounds whose realism lives in the attack and in how one note leads into the next, which is what multisamples carry and a small synthesis module does not. **Choir:** a sample set for 'a choir', and for the synthetic choir pad what is there already - OSC / WAVETABLE through FORMANT with slow vowel movement; a module would only pay off as a vowel sequencer or a formant bank with more than the present vowels. **Guitar:** STRING - KARPLUS is the plucked string; missing are a body resonance, a pick position and the strum - the body overlaps the modal-synthesis idea above, the strum is a player (ARP) matter. **Saxophone:** a physical model (reed + bore waveguide) is the largest of the three and worth little without breath control; a sample set first. Next step: try each as a patch and as a free SFZ set (licence checked) in an offline listening round - what falls short there names the module, if any. | ★★ (sets) … ★★★★★ (models) | ★★★★ |
| **Wavetable morphing A→B→C** | Morph across up to three banks instead of one bank's position axis. Roadmap candidate. | ★★★ | ★★★★ |
| **SFZ `#include`** | Parser support for libraries split over several files; needs path resolution and a cycle guard. `#define` shipped 2026-08. | ★★ | ★★ |
| **WAVETABLE DUAL** | The detuned left / right pair of OSC 1-3 (DUAL + WIDTH, Story 21.2) for the WAVETABLE too. | ★★ | ★★★ |
| **Wavetable library** | A curated set of free single-cycle waves (AKWF, stated as CC0 in the July brief - check the licence before shipping), tagged by measured brightness / harmonics / noisiness so the list can be searched (ChatGPT, 2026-07). | ★★★ | ★★★ |
| **Wavetable generator** | A few knobs (base shape, brightness, metallic, formant, symmetry) make a new wave that can be saved and morphed (ChatGPT, 2026-07). | ★★★★ | ★★★★★ |
| **Spectral / FFT sounds** | Shift formants, morph spectra (ChatGPT, 2026-07). Demanding, long-term. | ★★★★★ | ★★★★★ |
| **Low-pass gate (LPG)** | The Buchla / vactrol idea: one struck, sluggish element is filter and VCA at once, so brightness and level die away together and the tail lingers - bongos, marimbas, woody basses (Gemini, 2026-12-23). Envelope → FILTER · CUTOFF plus a short ADSR gets near it today; what is missing is the vactrol's lag and its level-dependent decay. Try that patch first: only if it falls short is this a feature. A first render of it (Envelope → CUTOFF, DEC 0.5, SUS 0.15; comparison §7, render 4) was among the two the maintainer liked best on 2026-12-24. Heard as a marimba on 2026-12-26 (comparison §8): the patch carries the body, and with a short mallet strike in front of it - a fast One-Shot LFO → CUTOFF and NOISE · AMP - the maintainer found it 'really good'. No lag was missed: a patch, not a feature, unless a later sound shows otherwise. | ★★★ | ★★★ |
| **Soft sync amount** | CROSS MOD's SYNC is hard sync, on or off. Tyrell's SOFTSYNC is a knob: full = hard sync, lower values sound 'unstable' ([Tyrell N6 comparison](Tyrell_N6_Comparison.md), 2026-12-24). The guide does not say how it works, so the partial reset has to be defined here - and that definition decides the sound: listen offline first. One more knob on CROSS MOD, greyed outside SYNC. | ★★ | ★★★ |
| **Feedback from behind the filter** | Tyrell's FEEDB. feeds the filter's output back into the mixer: 'yet more distortion' is all its guide says ([Tyrell N6 comparison](Tyrell_N6_Comparison.md), 2026-12-24). JASS has FB only as self-FM on the oscillators and inside COMB. Needs one sample of state per strip around FILTER and a level guard. Overlaps the filter-character and gain-staging ideas below; compare offline against DRIVE + RESO first. | ★★★ | ★★★ |
| **Audio-rate cutoff modulation (filter FM)** | An oscillator moves FILTER CUTOFF at audio rate - Tyrell's XS-MOD destination FilterFM ([Tyrell N6 comparison](Tyrell_N6_Comparison.md), 2026-12-24). The cutoff is already applied per sample; what is missing is an audio signal as a matrix source, e.g. an oscillator's last sample - a small prototype. Risks: the 12 dB biquad recomputes its coefficients every sample, and aliasing. The declined audio-rate formant FM failed by ear, so an offline listening test decides whether this becomes a story. | ★★ | ★★★ |

## Engine

| Idea | What it does | Effort | Coolness |
|---|---|---|---|
| **Gain-staging concept per module** | One deliberate **input → processing → output gain** rule for every module, instead of each new sound stage solving its own level problem ad hoc (ChatGPT, 2026-08). Self-FM, the wavefolder, cross-mod and a future granular engine all move the level massively; today the only guards are hard-coded scalars and the final clamp. Not glamorous, but it decides whether the engine stays controllable as it grows. | ★★★ | ★★ |
| **Oversampling for the rest** | The CROSS MOD pair has it since Story 21.16 (HQ switch: 18-19 dB less aliasing, measured). Still raw: an OSC outside the pair, SUB and DISTORTION (ChatGPT, 2026-07). `DSP/PairDecimator.h` and `Oscillator::renderSteps` can be reused. | ★★★ | ★★ |
| **Microtonal scales** | 19 / 31-TET, Arabic and Indian scales, Scala `.scl` import (ChatGPT, 2026-07). | ★★★ | ★★★★ |
| **12 dB filter with character (Sallen-Key, diode feedback)** | A second 12 dB model that screeches at high resonance, beside today's clean biquad (Gemini, 2026-12-23). The other half of that proposal, the ZDF ladder with saturation, is built (Story 21.1), as is DRIVE. Fits the maintainer's taste for bite; first compare offline against SLOPE 12 + DRIVE to see whether a third character is really audible. | ★★★ | ★★★ |
| **Voice modes: legato from the keys, duo** | Mono exists: GLIDE on, MODE Mono, TIME 0 - last-note priority with retrigger, hidden in a module named for something else. Tyrell adds legato (a tied note does not restart the envelope) and duo (OSC 1 plays the lowest, OSC 2 the highest held key) ([Tyrell N6 comparison](Tyrell_N6_Comparison.md), 2026-12-24). Legato is the cheap one: the voice can already be retuned without retrigger (`SynthVoice::slideTo`, used by STEP SEQ TIE / SLIDE). Duo alone is ★★★★ - per-oscillator pitch inside one voice. | ★★ | ★★★ |
| **FILTER: band-pass and LP / HP blend** | Tyrell's filter runs low-pass and high-pass in parallel with one knob blending them (MIXSPR), and has a band-pass whose 24 / 36 dB settings add a second and third band for vowel-like sounds ([Tyrell N6 comparison](Tyrell_N6_Comparison.md), 2026-12-24). JASS has Lowpass or Highpass; FORMANT covers vowels. A band-pass TYPE is the plain part of it. | ★★★ | ★★★ |
| **Glide offset, separate bend ranges, master tune** | Three small ones from Tyrell's panel ([Tyrell N6 comparison](Tyrell_N6_Comparison.md), 2026-12-24): OSC 2 glides faster or slower than OSC 1 (GLIDE OFST); bend range up and down set separately (dive-bomb down, a whole tone up); TRANSPOSE ±24 and a ±50 cent fine tune for the whole patch. | ★★ | ★★ |

## Modulation

All from the [Tyrell N6 comparison](Tyrell_N6_Comparison.md), 2026-12-24 - collected, not yet judged by the maintainer. JASS's rule holds for every one of them: a routing lives in the MOD MATRIX, so these arrive as new sources, new targets or new knobs, not as source selectors on modules.

| Idea | What it does | Effort | Coolness |
|---|---|---|---|
| **Second envelope (ENV 2)** | The matrix source Envelope is the level's own ADSR. A closing filter sweep is reachable without it (One-Shot LFO → FILTER · CUTOFF, as layer B's Init bass does); what a second, free contour adds is an attack stage, a move in the release, a curve, a source that works while ENVELOPE is off, and no LFO spent. The largest gap the comparison found, and the review's first pick - as a second module built like the LFOs, off and hidden by default so older presets are untouched. Heard 2026-12-24 (comparison §7): the maintainer found the two renders made with the one envelope more interesting than the One-Shot sweeps at full level - one bare saw patch, but no priority from that round. The marimba round (comparison §8, 2026-12-26) is the first sound that used a second, fast contour - the mallet strike - and got it from a One-Shot LFO: reachable today, at the price of that LFO. **Decided 2026-12-26 (maintainer): no story for now.** Neither round had a sound that asked for what only a second envelope gives (its own attack, a move in the release, Loop, no LFO spent); the idea comes back when a sound fails at exactly such a point. | ★★★ | ★★★ |
| **Envelope trigger modes: Loop, by LFO** | Loop runs the envelope round its stages while the key is held - a shapeable, note-synced LFO; 'by LFO' fires it on each LFO cycle, for rhythmic figures. Makes most sense on a second envelope - and waits with it (no story for now, 2026-12-26). | ★★ | ★★★★ |
| **Sustain that falls or rises (FALL RISE)** | While the key is held, the sustain level does not stay flat: it sinks to zero or climbs to full, at a set speed. Piano-like decay on held notes, or pads that keep swelling. One bipolar knob on the envelope. | ★★ | ★★★ |
| **VIA: a second source scales a routing** | Mod wheel brings in the vibrato, velocity sets how far the envelope opens the filter. Tyrell has it per matrix slot (VIA) and per LFO (DEPTH MOD). Not reachable today: stacked rows add, they never multiply. In JASS a sixth control per matrix row (SRC · MOD · PARAM · QUANT · AMT are five, and the row is at its width limit - mock it first), or as the fallback LFO DEPTH as a matrix target, which covers LFOs only. The review's second pick. Belongs to the same discussion: velocity cannot set the level fully today (Velocity → Alle OSC · AMP spans about 6 dB). | ★★★ | ★★★★ |
| **LFO DELAY (fade-in)** | The LFO comes in only after the note has been held a while, up to about 2 s: vibrato on long notes, none on short ones. One knob per LFO; meaningless with GLOBAL on. The LFO body is full at its width, and VIA with a rising source (a second envelope's attack) would cover it - probably not a knob of its own. | ★★ | ★★★ |
| **LFO start phase and restart rule** | PHASE: where in the wave a note's LFO starts. RESTART: random phase per note (every note moves differently), or one shared LFO that restarts when a new phrase begins. Today: per note from a fixed phase, or GLOBAL free-running. | ★★ | ★★ |
| **Smooth random LFO wave** | S&H jumps; 'rand glide' wanders between random values. CHAOS covers some of this ground already - compare by ear before building. | ★ | ★★ |
| **Per-note sources: Random, Alternate** | Random: each note gets one new value for its whole length. **Reachable today:** LFO on S&H, RATE at minimum, GLOBAL off - a new level at every note-on. And routed to timbre or level it is the variant of voice humanize that was declined 2026-12-20 (below), so no story without new facts; a help line or demo preset if the patch pleases the ear. Alternate: flips between the two extremes from note to note (left / right, bright / dark); not reachable, deterministic, but its main use, PAN, does nothing in the default Pseudo-Stereo output. Parked. | ★★ | ★★ |
| **Key as a matrix source (KeyFollow)** | The played key as a source for anything - less resonance up the keyboard, PAN by key (not shorter decay: envelope times are no matrix targets). Today only FILTER TRACK follows the key. | ★★ | ★★★ |
| **Unison voice index as a source** | Each copy of a unison stack gets a different amount of a modulation - Tyrell's StackVoice, used there for stereo spread. In JASS unison is per oscillator, so it would mean per-copy modulation inside OSC and WAVETABLE; DUAL + WIDTH already spreads two copies. Probably not worth its cost. | ★★★★ | ★★ |
| **Two free controllers as sources** | Tyrell's Control A / B: any two CCs (breath, expression, a spare knob) become matrix sources. JASS has Mod Wheel only; other CCs move fixed knobs through controller profiles. In effect the deferred macro knobs under another name, and tied to the deferred MIDI learn (22.4): fold it in when those reopen, don't pitch it alone. | ★★★★ | ★★★ |

## Sequencer

| Idea | What it does | Effort | Coolness |
|---|---|---|---|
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
| **Chorus types** | Tyrell's chorus has three: Classic, Dramatic (same algorithm, stronger detune) and Ensemble, the string-machine sound ([Tyrell N6 comparison](Tyrell_N6_Comparison.md), 2026-12-24). JASS has one chorus. An Ensemble type is the one with a sound of its own. | ★★ | ★★★ |
| **Vocoder / a voice as the instrument's sound** | A recording (or the microphone) shapes a synth sound: the voice is split into bands, each band's level drives the same band of the carrier, so the instrument 'speaks' (maintainer, 2026-12-29, with [this article](https://www.lazi-akademie.de/wiki/audio-podcast/audio-technik/vocoder/) - not yet read for this note). JASS has no audio input; a live microphone needs one first (standalone device input, a side-chain bus in the plugin). Nearer: a voice recording in SAMPLER or GRAIN as the modulator, the layer's oscillators as the carrier. FORMANT already does fixed vowels. **Built on trial as Story 21.19** (module VOCODER: REC and the bank; LIVE open). | ★★★★ | ★★★★ |
| **Doubler** | A second 'take' instead of a wobble: one copy about 20-40 ms late, with no LFO or only a slow, irregular drift of time and pitch, usually one copy per side. Where a chorus is heard as an effect - a lead, a bass, a voice-like sample - the doubler only makes the part wider and thicker, and at that delay the comb is too fine to be heard as moving notches (maintainer, 2026-12-29, from the [chorus / flanger / phaser note](Chorus_Flanger_Phaser_Reference.md)). Would be a third CHORUS TYPE. Close already: DELAY at its shortest TIME (10 ms) with FB 0 gives the fixed copy, but with no drift and on both sides alike; OSC DUAL doubles one oscillator, not the whole sound. Listen first with those two. | ★★ | ★★★ |

## Workflow & UX

| Idea | What it does | Effort | Coolness |
|---|---|---|---|
| **Sound-design pass with the existing blocks** | Before building the next engine feature, deliberately author 10–20 "impossible" sounds from what is already there — wavetable + wavefolder + cross-FM + self-FM + chaos + S&H + QUANT (ChatGPT, 2026-08). Where the attempts hit a wall tells reliably which feature JASS actually needs next; the keepers become demo presets. | ★★ | ★★★ |
| **Preset: GRAIN × CHAOS × QUANT × WAVEFOLD** | The combination two external reviewers called out after story 17.1 (2026-09-21): a GRAIN cloud on a sampled instrument, CHAOS X → POS wandering through the recording, per-grain pitches on a QUANT scale, and the WAVEFOLD folding the summed cloud into something no sample library sounds like. A candidate for the sound-design pass above, not a feature — every block exists. | ★ | ★★★★ |
| **RANDOM with musical rules** | Instead of pure dice, roll towards a described kind of sound, e.g. a warm bass or a bright metallic pad (ChatGPT, 2026-07). Overlaps with sound from words (Story 19.2), but works without an agent. | ★★★ | ★★★★ |
| **Sound blueprint: tell a pulse from a saw** | The blueprint (Story 19.5a) read a foreign note as two saws; its true patch had two pulses, one with a slowly moving pulse width (PWM, 0.4 Hz). Number of voices, beating and vibrato were right. Idea: measure the even harmonics over time - a slow rise and fall points to PWM. Offline tool work, no app change. | ★★ | ★★ |
| **WAV export / recording** | Record what you play, from the UI. The control channel's `render` (Story 19.1) already writes an offline WAV; an export button can share that path. | ★★ | ★★★ |
| **MIDI learn (Story 22.4)** | A visible LEARN button: click a JASS knob, move the hardware control, done. Knobs and faders already work through controller profiles (Story 22.1), but a mapping of your own means editing the profile's JSON by hand. Deferred by the maintainer 2026-11-28. | ★★★ | ★★★★ |
| **Poly aftertouch / MPE** | Pressure (later pitch and timbre) per finger as matrix sources (Gemini, 2026-12-23). Story 22.2 kept both out of its scope; so far only the pads' pressure is read, for PERC rolls. Waits for a keyboard whose keys send it. The small step first: **channel pressure** as one matrix source, as Tyrell N6 has it ([Tyrell N6 comparison](Tyrell_N6_Comparison.md), 2026-12-24) - whether the MiniLab 3 or the MPK Mini IV keys send it has to be measured. | ★★★★ | ★★★ |
| **MiniLab display pictograms** | The display's rest view (Story 22.13) has three pictogram slots the firmware does draw (play / record / arm; which code draws which was not pinned down at the device, 2026-12-04): play while a STEP SEQ or PERC runs, record while a step or live recording runs, arm while a recording waits. Mostly a summary of what pads B1-B3 already show per module in colour — worth it only if playing on pad bank A leaves the player without that overview. Maintainer 2026-12-04: note it, no story. | ★ | ★★ |
| **Pulse width / rounded pulse** | OSC 1-3 offer only a 50 % square; there is no pulse width. FL Studio's 3x Osc 'rounded' shape, recorded 2026-12-04 (C4, single osc), measured as a narrow pulse (~1/6 low, 5/6 high) with a rounded rising edge: H2/H3 nearly as loud as H1, a gap at H5/H6, a hollow, nasal sound. A PW parameter (modulatable, PWM) would cover it and more. The 'Rounded Saw' wave was dropped (the name came from FL's shape list, the sound unspectacular); the soft-saw idea was built as Story 21.11, the pitch-tracked ROUND knob on OSC 1-3 (see CHANGELOG; a schematic wave view of the rounding is Story 21.12). Pulse width itself is still open. Gemini (2026-12-23) asks for it on SUB too, whose square is just as fixed; its other SUB wish, a +7 fifth mode, is reachable today by tuning OSC 2 or 3 a fifth up. Tyrell N6 has it as PW (50 % to almost 100 %, both oscillators) with a selectable source, and as an audio-rate target of its cross modulation ([Tyrell N6 comparison](Tyrell_N6_Comparison.md), 2026-12-24). | ★ | ★★ |
| **Move modules between zones** | Reordering within a zone, show/hide and the saved layout shipped long ago (MODULES panel); what is left is dragging a module into another zone. | ★★★★ | ★★★ |
| **Macro knobs + preset morph** | One knob drives many parameters; blend A/B. **Deferred by the maintainer (2026-08)** — don't re-pitch unprompted. | ★★★ | ★★★★★ |
| **Evolution module** | Slowly mutating patches. Only worth pursuing if it targets **timbre**, not pitch (the story-14.1 lesson). | ★★★★ | ★★★ |
| **Parameter lock across preset changes** | Mark a knob so that loading a preset leaves it alone - keep your filter setting or tempo while stepping through sounds ([Tyrell N6 comparison](Tyrell_N6_Comparison.md), 2026-12-24; a right-click entry there, which JASS would need a visible form for). LOAD B already keeps beat, tempo and MASTER by a fixed rule. | ★★★ | ★★ |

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
  maintainer's intention was always the WAVETABLE as the source (Story 21.14, released in 2026.12.4).
- **Audio-rate formant FM** (Gemini, 2026-08). The formant filter itself shipped 2026-07;
  modulating the formant frequencies at audio rate needs an audio signal as a modulation
  source, which the matrix does not have (corrected 2026-12-24: the per-voice matrix runs per
  sample, not per block) — a niche growl sound. Offline listening
  test 2026-12-20 (ratio 1 at three depths, ratio 1.41): none kept — only today's
  block-rate LFO vowel sweep sounded interesting. Stays declined.
- **"Vektor-Mischkreuz" as a stereo stepping stone** (Gemini, 2026-08). Recommended
  building a vector-mixing crossfade that JASS never had planned, to solve a stereo
  problem Epic 10 already solved differently (per-generator PAN, five output modes,
  Kunstkopf HRTF).

## Shipped since the last groom (removed above)

- **Comb filter** (Story 21.17, 2026-12-23): module COMB FILTER, tuned to the note, before FILTER. Not
  done: negative feedback (the hollow sound) - not picked in the listening round.
- **Hard sync** and **oversampling for the CROSS MOD pair** (Story 21.16, 2026-12-23) — released
  in 2026.12.5: MODE SYNC and the HQ switch, demo presets SID Reminiscence, 2 and 3.
- **GRAIN** (Stories 17.1 / 17.2) — released in 2026.10.0. The reviewers' patch idea lives on
  under Workflow (GRAIN × CHAOS × QUANT × WAVEFOLD).
- **OSC DUAL + WIDTH** (Story 21.2, 2026.12.2) and **SuperSaw** (Story 21.10, 2026.12.0). Not done,
  optional: an ear check of the SuperSaw against a Super Gemini demo.
- **FILTER SLOPE 24 + DRIVE** (Story 21.1, 2026.12.0) and **filter keytracking**, the TRACK knob
  (2026.09.1).
- **Second layer — JASS bitimbral** (Story 21.3, built as 21.4–21.8, AD-16; 2026.12.0).
- **BASS module** (Story 20.2) — built 2026-11-08, removed again 2026-11-23: layer B with its own
  STEP SEQ is the bass now (AD-15 / AD-16).
- **STEP SEQ accent row** (Story 15.2) and **MIDI load / save** (Story 15.8) — 2026-08; PERC got its
  own MIDI load / save in 2026.12.0 (Story 16.5).
- **LFO GLOBAL + slow rates** (Story 20.1, 2026.12.0; planned as FREE).
- **Control channel + MCP bridge** (Story 19.1, 2026.12.0).
- **WAVETABLE as the CROSS MOD source (Story 21.14, 2026-12-22)** — released in 2026.12.4,
  accepted by ear 2026-12-22: `WAVETABLE` appended to CROSS MOD's SRC;
  consumed as the modulator while CROSS MOD is on, its AMP is the FM depth (the OSC rule), POS
  moves the timbre.
- **CROSS MOD RATIO (Story 21.15, 2026-12-22)** — released in 2026.12.4: SRC locked to DEST × 1/2, 1–8; FREE = its own FREQ.
- **LFO shapes S&H + One-Shot**, **Chaos mod source (Lorenz)** and the **QUANT scale
  mask** — the "LFO expansion" story, merged 2026-08-18 (PR #48).
- **Feedback-FM / Self-FM** — turned out to be already shipped (per-OSC FB knob since
  July); the gap was WAVETABLE/SUB coverage and taming the chaos region, closed 2026-08-18
  (PR #49: FB on both generators, DX-style two-sample damping in every self-FM path).
