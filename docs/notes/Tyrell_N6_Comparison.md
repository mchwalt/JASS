# u-he Tyrell N6 against JASS — what it has that JASS has not

Written 2026-12-24, corrected the same day after a Fable story review (§6); a first listening round is in §7. A feature comparison, not a plan: it feeds
[`Feature_Ideas.md`](Feature_Ideas.md) and is meant to be handed to a story reviewer together
with the Tyrell user guide.

**Sources**

- Tyrell N6 3.0.0: a screenshot of the panel and the *Tyrell N6 User Guide, 2025 beta* (dated
  13 March 2025, 21 pages). The guide is u-he's and is not in this repository; page numbers
  below refer to it.
- JASS: the module specs in `Source/Modules/*Specs.h`, the target list in
  `Source/DSP/ModTargets.h`, `PatchEngine.cpp` (glide) and the in-app help in `Resources/EN`,
  at `develop` 84e01db.

**What was not done.** Nothing was listened to: Tyrell was not installed or played, and no JASS
patch was built to try a workaround. Every "reachable today" below is read from the specs, not
heard. Where the guide is vague (the filter's exact topology, the envelope curves) this note
does not guess.

---

## 1. Panel by panel

### Control bar (guide p. 6-7)

| Tyrell N6 | What it does | JASS |
|---|---|---|
| DETUNE | Fine-tunes the preset ±50 cents; with VOICES ≥ 2 it detunes the unison voices instead. | No master tune. Unison detune is per oscillator (DETUNE on OSC 1-3, WAVETABLE). |
| TRANSPOSE | ±24 semitones for the whole preset. | None. Each generator has its own FREQ; KEYBOARD shifts octaves for the on-screen keys only. |
| VCA: ADSR1 / Gate | Gate makes the level an organ-style on / off and frees ENV 1 for other targets. | Switching ENVELOPE off gives the flat level, but then there is no envelope left to route. |
| MODE: poly / mono / legato / duo | mono retriggers, legato does not; duo gives OSC 1 the lowest and OSC 2 the highest held note. | GLIDE's MODE Mono / Poly: Mono is last-note priority with retrigger; it needs the GLIDE module on, but TIME 0 makes it a plain mono mode without a slide. No legato from the keys (STEP SEQ TIE / SLIDE has it), no duo. |
| VOICES | Unison count for the whole voice; polyphony is fixed at 8, so 2 voices leave 4 notes. | Unison per oscillator (VOICES 1-7), which does not cost polyphony. |
| DRIFT | Slow wavering of the oscillator tuning. | Declined (Story 14.1, P-SCOPE-2). Listed for completeness only. |

### OSC MOD and OSCILLATORS (p. 8-10)

| Tyrell N6 | What it does | JASS |
|---|---|---|
| VIBR | Vibrato depth, hardwired to LFO 1, for both oscillators and the sub. | A MOD MATRIX row LFO → Alle OSC · FREQ. Same result, one row used. |
| PW + PWSRC | Pulse width of both oscillators, 50 % down to almost 100 %, with a selectable modulation source (PWM). | None: Square is fixed at 50 %. The WAVETABLE has a PWM bank. Already an open idea. |
| PITCHB. (two values) | Two selectors on the panel, one for up and one for down, 0-24 each (the guide's wording alone is ambiguous). | BEND A / BEND B: one value per layer, up and down alike. |
| SOFTSYNC | A knob: at maximum it is hard sync; lower values give "unstable" sounds. The guide does not say how. | CROSS MOD MODE SYNC is hard sync, on or off. |
| GLIDE / GLIDE OFST | Constant-time glide; the offset makes OSC 2 glide faster or slower than OSC 1. | GLIDE TIME for all generators alike. |
| SHAPE 1 | A continuous blend sine → triangle → saw → pulse. | Fixed WAVE choices plus ROUND; a blend exists only on the WAVETABLE (POS). |
| SHAPE 2 | Blend saw ↔ pulse. | As above. |
| TUNE 2 / FINE | OSC 2 0…+24 semitones and ±50 cents. | FREQ per oscillator in Hz; CROSS MOD RATIO for locked ratios. |
| T-MOD 1 / T-MOD 2 + SOURCE | A pitch-modulation depth per oscillator with its own source. | Matrix rows OSC n · FREQ. |

### MIXER (p. 10-11)

| Tyrell N6 | What it does | JASS |
|---|---|---|
| OSC1 / OSC2 / SUB / NOISE levels | Scale is −100…+25 dB; from about 8 on the scale the mixer overdrives the filter. | AMP per generator, clean; the saturation is a separate knob, FILTER DRIVE. |
| RING | Level of the ring modulator as a third signal beside the two oscillators. | CROSS MOD RingMod emits only the product (and the third oscillator): neither operand is heard dry. Tyrell has the ring beside both dry oscillators. |
| FEEDB. | Feeds the filter's output back into the mixer ("yet more distortion" is all the guide says). | None. FB on the oscillators is self-FM, FB in COMB is the comb's own loop. |

### FILTER (p. 11-12)

| Tyrell N6 | What it does | JASS |
|---|---|---|
| VCF MODE LP/HP + MIXSPR | Low-pass and high-pass in parallel; MIXSPR blends from 100 % LP over 50 / 50 to 100 % HP. | TYPE Lowpass or Highpass, one at a time. |
| VCF MODE BP + MIXSPR | Band-pass; at 24 dB MIXSPR moves a second band-pass up, at 36 dB a third one down — vowel-like with resonance. | No band-pass in FILTER. FORMANT covers vowels as a module of its own. |
| VCF POLES 12 / 24 / 36 | Slope. | SLOPE 12 / 24. |
| MOD 1 / MOD 2 + SOURCE | Two bipolar cutoff modulations with their own source, on the filter panel. | Matrix rows FILTER · CUTOFF. |
| KEYFOLLOW | Cutoff follows the key, pivot at MIDI note 72. | TRACK 0-100 %. |
| Self-oscillation | From RES about 80 without input. | SLOPE 24 whistles at the top of RESO. |

### MISC (p. 12)

| Tyrell N6 | What it does | JASS |
|---|---|---|
| NOISE colour | A continuous blend white → pink → red. | TYPE White / Pink / Brown / Blue, stepped. |
| RING MOD / INPUT SRC | The two ring-modulator inputs: Osc1, Osc2, SubOsc, Osc1+2, Osc1+Sub, **VCF** against Osc1, Osc2, SubOsc. | SRC OSC 1-3 or WAVETABLE, DEST OSC 1-3. No SUB, no filter output. |

### LFO 1 / LFO 2 (p. 13-14)

| Tyrell N6 | What it does | JASS |
|---|---|---|
| Waveform | sine, triangle, saw up, saw down, square hi-lo, square lo-hi, rand hold, **rand glide**. | Sine, Triangle, Square, Sawtooth, S&H, One-Shot. No smooth random, one saw direction (AMT's sign gives the other). |
| SYNC + RATE | A base (0.1 s, 1 s, 10 s or a note division) and a ±5 shift on it. | SYNC division or free RATE up to 20 Hz. The guide gives no unit for the shift, so the ranges were not compared. |
| DELAY | Fades the LFO in, up to about 2 s. | None. |
| PHASE | Start position 0-360° at note-on. | None. |
| RESTART | sync (all voices on the host's phase), single (one LFO for all, restarts after all keys are up), gate (per voice at PHASE), random (per voice at a random phase). | GLOBAL off = per note from phase 0, GLOBAL on = one free-running LFO; with SYNC in a DAW it is pinned to the song position (Tyrell's sync). No random phase, no restart of the shared LFO. |
| RATE MOD + SOURCE | A source changes the LFO's speed. | LFO parameters are not matrix targets (`ModTargets.h` has none). |
| DEPTH MOD + SOURCE | A source scales the LFO's output — the usual "mod wheel brings in the vibrato". | None; see VIA below. |

### MATRIX (p. 14-15)

| Tyrell N6 | What it does | JASS |
|---|---|---|
| XS-MOD OSC 1 → Osc2 FM | Audio-rate FM. | CROSS MOD FM. |
| XS-MOD OSC 1 → Osc2 PWM | Audio-rate pulse-width modulation. | None (no pulse width). |
| XS-MOD OSC 1 → FilterFM | OSC 1 modulates the cutoff at audio rate. | None: no audio signal is a matrix source. (The per-voice matrix itself runs per sample; only the master-bus targets are block-rate.) |
| VIA | A second source that scales a routing's depth, on the XS-MOD and on both matrix slots. | Rows are SRC · MOD · PARAM · QUANT · AMT. No VIA: stacked rows add, they never multiply. For FM alone the depth is the SRC's AMP, which is a target. |
| 2 slots | — | 8 rows. |
| Targets | Almost every knob, including the envelopes' and LFOs' own parameters (Attack, Decay, Rate, Phase, Delay…) and the chorus. | 73 targets: most continuous knobs of generators and effects (not SAMPLER START / END / SPEED / REL, GRAIN SPRAY / DENS, FILTER TRACK, SuperSaw MIX, CHAOS RATE), and no envelope, LFO or GLIDE parameter. |

### Envelopes (p. 16-17)

| Tyrell N6 | What it does | JASS |
|---|---|---|
| ENV 1 - VCA and **ENV 2** | Two ADSRs; ENV 1 is the level, ENV 2 is free. | One ENVELOPE. The matrix source "Envelope" is that same contour, and it is 0 while ENVELOPE is off. A One-Shot LFO on FILTER · CUTOFF is a decay-only filter envelope that ends at the CUTOFF knob; an attack, a move in the release and a curve are missing. PITCH ENV is fixed to pitch. |
| VELO | Velocity scales the envelope's output. | Velocity is a matrix source, but by default it does not change the level at all, and Velocity → Alle OSC · AMP spans only about 6 dB. A full velocity-to-level response is not reachable. |
| KEYTRK | Meant to scale the times by key; since 2.0 it scales them by velocity (the guide calls it an unreported bug left as it is). | None. |
| FALL RISE | The sustain stage falls to zero or rises to maximum while the key is held; the amount sets the speed. | SUS is flat. |
| Trigger: Gate | Normal; with MODE mono and overlapping notes the new envelope starts where the last one stood. | Normal per note. |
| Trigger: Single (ENV 2) | Legato notes share one envelope. | None. |
| Trigger: **Loop** | The envelope runs round its stages while the key is held. | None. |
| Trigger: LFO1 / LFO2 | Each LFO cycle fires the envelope again. | None. |

### CHORUS and modulation sources (p. 18)

| Tyrell N6 | What it does | JASS |
|---|---|---|
| TYPE Classic / Dramatic / Ensemble | Two strengths of one algorithm and a string-machine ensemble. | One chorus: RATE, DEPTH, MIX. |
| Pressure | Channel or poly aftertouch as a source. | Only the pads' pressure is read, for PERC rolls. |
| PitchW | The bend wheel as a source for anything. | Bend moves pitch only. |
| Control A / B | Two freely chosen CCs as sources (defaults CC 2 and CC 11). | Mod Wheel (CC 1) is the only controller source; other CCs reach knobs through controller profiles, as fixed assignments. |
| KeyFollow, KeyFollow 2 | The key (plus glide) as a source for anything. | Only FILTER TRACK. |
| Alternate | Flips between the extremes with each note. | None. |
| Random | A new random value for each note. | No source of that name, but reachable: an S&H LFO draws a new level at every note-on, so at the slowest RATE (200 s cycle), GLOBAL off, it is one random value per note. Costs an LFO. |
| StackVoice | The index of the unison voice — spreads a modulation over the stack (the guide uses it for stereo spread). | None. DUAL + WIDTH spreads two copies. |
| Gate | An on / off envelope as a source. | None. |

### Handling (p. 5, 20-21)

| Tyrell N6 | What it does | JASS |
|---|---|---|
| Lock | A parameter keeps its value when the preset changes. | None. LOAD B keeps beat, tempo and MASTER, as a fixed rule. |
| MidiLearn | Assign a hardware control to a knob. | Open idea (Story 22.4, deferred). |
| MIDI Control Slew | Smooths bend, mod wheel, Control A/B and pressure in three strengths; the slow one skips big jumps. | A fixed 20 ms ramp for bend and mod wheel; no setting. |

Tyrell reaches Lock and MidiLearn through a right-click menu. JASS has no context menus by the
maintainer's rule, so neither would be taken over in that form.

---

## 2. The gaps, sorted by what they would change

**A. One envelope for everything.** Still the largest gap, but smaller than first written. The
classic sweep — bright attack that closes while the note holds at full level — is reachable: a
One-Shot LFO on FILTER · CUTOFF falls in a straight line (in octaves) and then rests at the CUTOFF
knob; layer B's Init bass does exactly that. What a second envelope adds: an attack stage, a move
in the release, a curve, a source that works while ENVELOPE is off, and no LFO spent on it. With
Loop and LFO triggering it would also be a shapeable, note-synced LFO.

**B. Modulation that depends on how you play.** Nothing in JASS scales a routing by a second
source. Vibrato that the mod wheel brings in, an LFO that fades in on held notes (DELAY),
a level that follows the velocity fully, aftertouch: these are the Tyrell features a player notices at the keys.
VIA and DEPTH MOD are two ways to the same end; one is enough.

**C. Oscillator colour.** Pulse width and PWM (already on the ideas list), a soft-sync amount,
audio-rate modulation of the cutoff.

**D. Filter and mixer as one stage.** Mixer levels that drive the filter, feedback from behind
the filter, LP / HP blend, band-pass. JASS has DRIVE and a separate DISTORTION; what it has no
equivalent for is the feedback loop and the band-pass.

**E. Voice handling.** Legato from the keys (the voice can already be retuned without retrigger —
STEP SEQ TIE / SLIDE uses it), duo, a mono switch that is not hidden in GLIDE, separate bend ranges, a glide offset between oscillators, master tune and transpose.

**F. Small things.** Smooth random LFO wave, LFO start phase and random phase, chorus types,
continuous noise colour, parameter lock.

## 3. What speaks against taking things over one to one

- **DRIFT is declined** and stays so — and the decline of 2026-12-20 names the timbre / level
  variant too. A per-note Random source routed to timbre or level is that variant in generic
  form, and the S&H patch above already gives it. Under P-SCOPE-2 it needs new facts, not a story.
- **Audio-rate formant FM was declined** after a listening test (2026-12-20). FilterFM has the same
  listening history against it, but not the same cost: the cutoff is already applied per sample,
  so an oscillator's last sample as a source is a small prototype. Open risks are the 12 dB
  biquad recomputing its coefficients every sample, and aliasing. An offline listening test
  comes before any story.
- **Tyrell is one fixed voice; JASS is a rack.** Tyrell wires sources locally (PWSRC, SOURCE 1,
  MOD 1) because its matrix has two slots. JASS has eight rows and one rule: every routing lives
  in the MOD MATRIX. Local source selectors on modules would break that rule; the JASS form of
  these features is a new source or a new target, not a selector on the module.
- **Unison costs polyphony in Tyrell, not in JASS.** StackVoice and the global VOICES do not map.
- **KEYTRK is a known bug** in Tyrell. If envelope key tracking is wanted, it is specified from
  scratch, not copied.
- **AMP · PAN stay last** on every module; new knobs go in front of them.

## 4. Side finding in JASS

GLIDE has a **MODE** combo (Mono / Poly) that neither help file mentioned; fixed in the same
pass (`Resources/EN/glide.md`, `Resources/DE/glide.md`). Mono is the default and applies only
while the GLIDE module is on; with TIME at 0 it is a mono mode without a slide.

## 5. Questions for the reviewer

Asked before the review; its answers are in §6.

1. Second envelope: a second ENVELOPE module (ENV 2 as a new matrix source), or one ENVELOPE
   module with a second contour? What does layer B get, and how does a preset without it load?
2. VIA: a sixth control in every matrix row, or LFO DEPTH as a matrix target? The second is the
   smaller change but covers LFOs only.
3. Per-note Random and Alternate: are they worth a source each, given that renders must stay
   repeatable (seeded)?
4. Which of the gaps in §2 can a patch already reach — and was that tried by ear? Nothing here
   was.
5. Is anything in §2 a duplicate of an idea already declined or deferred that this note missed?
## 6. Story review, 2026-12-24

A Fable reviewer checked this note and the idea rows against the guide's text and the code
(read-only; it heard nothing either, and saw neither the PDF's figures nor the screenshot). Its
corrections are worked into the tables above; the main ones were spot-checked in the code before
they went in. What it added beyond corrections:

**Reachable today — recipes, none of them heard**

- Closing filter sweep: One-Shot LFO → FILTER · CUTOFF, AMT positive.
- One random value per note: LFO on S&H, RATE at minimum, GLOBAL off.
- Mono without a slide: GLIDE on, MODE Mono, TIME 0.
- PWM: WAVETABLE bank PWM with POS modulated.
- FM depth from the wheel or the envelope: source → the SRC oscillator's AMP.
- Decay to silence on a held note: SUS 0 with a long DEC.

**Not reachable by any patch:** scaling a routing by a second source, an LFO fade-in, the key as
a source, band-pass, feedback around the filter, soft sync, Alternate, an attack on the filter
sweep, a full velocity-to-level response.

**Answers to §5**

1. Second envelope: a second module, built like the LFOs from an indexed spec, hidden by default,
   with a new source appended. Layer B gets its copy from the layered spec; an older preset has
   no such object, so it loads with the module off and sounds as before. A second contour inside
   ENVELOPE would give one enable switch two meanings. To settle in the story: a voice ends when
   the level envelope is done, which cuts the second envelope's release. Before the story: the
   maintainer hears the One-Shot patch and says what is missing.
2. VIA rather than LFO DEPTH as a target: one multiply in the matrix, for every source and
   target. Its price is a sixth control in a row that is already at its width limit — a mock for
   the maintainer's eye comes first. LFO DEPTH as a target is the fallback, and less small than
   it looks (GLOBAL LFOs reach the voice already scaled by their depth).
3. Random: no story (reachable, and the declined variant). Alternate: sound, but its main use,
   PAN, does nothing in the default Pseudo-Stereo output — park it.
4. See the recipes above.
5. Missed overlaps: Random against the declined humanize; two free controllers against the
   deferred macro knobs and MIDI learn (22.4); filter feedback against the open filter-character
   and gain-staging ideas; the unison index against 'Unison spread around the head'; LFO DELAY
   against VIA (VIA with a rising source covers it).

**The reviewer's shortlist** — a recommendation; the maintainer has not decided (but see §7 for its first pick)

1. Second envelope as a module.
2. VIA, with the velocity-to-level finding discussed in the same story.
3. Pulse width / PWM — the only idea with evidence from JASS's own work (the 19.5a blueprint met
   a patch of two pulses with PWM). The reviewer puts its effort at ★★, not ★.

Next: legato from the keys, then FALL RISE and the smooth random wave as small riders.
Listening items only: filter FM, soft sync, filter feedback, chorus ensemble, band-pass.
Drop or park: per-note Random, unison index, parameter lock, duo, two free controllers (fold into
22.4), LFO DELAY as its own knob, the 'single' LFO restart, glide offset.

**Found on the way, outside this note:** the Declined entry for audio-rate formant FM in
`Feature_Ideas.md` gives 'the matrix runs at block rate' as its reason. The verdict rested on a
listening test and stands; the reason was wrong and is corrected there.
## 7. Listening round, 2026-12-24

The test the review asked for before a second-envelope story. Five offline renders (the pre-2.6
`JASS_Render`, the tool's fixed note script, 9 s) of one bare patch: one saw, FILTER Lowpass 24,
CUTOFF 300 Hz, RESO 1.6, TRACK 50, one matrix row onto CUTOFF at AMT 0.7. Brightness (spectral
centroid) and level measured over the first held note, C4:

| Render | Source on CUTOFF | Measured |
|---|---|---|
| 1 | One-Shot LFO, RATE 2 | 615 → 285 Hz, level steady at −24 dB |
| 2 | One-Shot LFO, RATE 6.5 | closed after 0.1 s, level steady |
| 3 | Envelope, SUS 0.85 | stays open, 680 → 600 Hz |
| 4 | Envelope, DEC 0.5, SUS 0.15 | closes, and the level falls 15 dB with it |
| 5 | One-Shot LFO, level ATK 0.25 s | the note fades in while the filter already closes |

The numbers confirm the review: the One-Shot gives the closing sweep at full level (1, 2), the
level envelope as a source only stays open (3) or gets quieter (4).

**The maintainer's ear:** 3 and 4 are the more interesting sounds, 1 and 2 less so, 5 'somewhat
overdone'. So the sounds JASS makes with its one envelope pleased more than the case a second
envelope exists for. Read with care - one bare saw, and a sweep that ends on little more than the
fundamental - but from this round the second envelope earns no priority. Render 4, brightness
and level dying together, is the patch the low-pass-gate idea in `Feature_Ideas.md` asks to be
tried first.

## 8. Low-pass-gate round: bongo and marimba, 2026-12-24 to 2026-12-26

The patch the low-pass-gate idea asks to be tried first, as offline renders of presets built from
the Init patch - nothing in JASS was changed for it. The marimba: OSC 1 a sine, OSC 2 a sine at
four times its pitch, ADSR A 0.001 / S 0, FILTER Lowpass 12 at CUTOFF 330, RESO 0.9, TRACK 100,
Envelope → FILTER · CUTOFF 0.6.

| Render | What changed | The maintainer's ear |
|---|---|---|
| Bongo A / B | filter follows the envelope / stays open | no verdict |
| Marimba A / B | the same pair | 'sounds like a marimba already'; the ring must stay open longer |
| Marimba C / D | DEC 1.2, REL 1.0; D keeps the filter open longer | 'better - but the woody part is missing completely' |
| Marimba F | a mallet strike: a fast One-Shot LFO → FILTER · CUTOFF for 60 ms, a third, inharmonic partial at 9.2 times the pitch | - |
| Marimba G | F plus a soft burst of pink noise (the same LFO → NOISE · AMP) | **'sounds really good'** |
| Marimba H | a harder mallet: 100 ms, white noise | 'nicely warm, but somewhat overdone' |

What the round says:

- **The low-pass gate is a patch, not a feature.** Envelope → CUTOFF with a short ADSR carries the
  body of the sound; what made it a marimba was the strike in front of it - a short, bright,
  noisy onset - not a vactrol's lag.
- **The strike is a second, fast contour beside the slow one**, and JASS has it today: a One-Shot
  LFO on CUTOFF and NOISE · AMP. That is the case a second envelope would serve, reached with an
  LFO spent on it.
- The soft strike (60 ms, pink) is the one to keep; longer and whiter tips over. Marimba G is the
  candidate for a demo preset.

**Decision (maintainer, 2026-12-26): no second-envelope story for now.** §7 and this round were
the listening test the review asked for. In the first the one envelope pleased more than the
sweeps a second one exists for; in the second the one sound that needs a second, fast contour got
it from a One-Shot LFO and was found really good. What only a second envelope adds - an attack of
its own, a move in the release, Loop, no LFO spent - no sound has asked for yet. The idea stays in
`Feature_Ideas.md` and comes back when a sound fails at exactly such a point. The renders were
measured, not heard, by the one who made them: the decision rests on the maintainer's ear.
