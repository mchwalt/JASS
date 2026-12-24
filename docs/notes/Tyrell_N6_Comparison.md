# u-he Tyrell N6 against JASS — what it has that JASS has not

Written 2026-12-24. A feature comparison, not a plan: it feeds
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
| MODE: poly / mono / legato / duo | mono retriggers, legato does not; duo gives OSC 1 the lowest and OSC 2 the highest held note. | GLIDE's MODE Mono / Poly: Mono is last-note priority with retrigger, and only while GLIDE is on. No legato without retrigger, no duo. |
| VOICES | Unison count for the whole voice; polyphony is fixed at 8, so 2 voices leave 4 notes. | Unison per oscillator (VOICES 1-7), which does not cost polyphony. |
| DRIFT | Slow wavering of the oscillator tuning. | Declined (Story 14.1, P-SCOPE-2). Listed for completeness only. |

### OSC MOD and OSCILLATORS (p. 8-10)

| Tyrell N6 | What it does | JASS |
|---|---|---|
| VIBR | Vibrato depth, hardwired to LFO 1, for both oscillators and the sub. | A MOD MATRIX row LFO → Alle OSC · FREQ. Same result, one row used. |
| PW + PWSRC | Pulse width of both oscillators, 50 % down to almost 100 %, with a selectable modulation source (PWM). | None: Square is fixed at 50 %. The WAVETABLE has a PWM bank. Already an open idea. |
| PITCHB. (two values) | Bend range up and down set separately, 0-24 each. | BEND A / BEND B: one value per layer, up and down alike. |
| SOFTSYNC | A knob: at maximum it is hard sync, below it the reset is partial ("unstable" sounds). | CROSS MOD MODE SYNC is hard sync, on or off. |
| GLIDE / GLIDE OFST | Constant-time glide; the offset makes OSC 2 glide faster or slower than OSC 1. | GLIDE TIME for all generators alike. |
| SHAPE 1 | A continuous blend sine → triangle → saw → pulse. | Fixed WAVE choices plus ROUND; a blend exists only on the WAVETABLE (POS). |
| SHAPE 2 | Blend saw ↔ pulse. | As above. |
| TUNE 2 / FINE | OSC 2 0…+24 semitones and ±50 cents. | FREQ per oscillator in Hz; CROSS MOD RATIO for locked ratios. |
| T-MOD 1 / T-MOD 2 + SOURCE | A pitch-modulation depth per oscillator with its own source. | Matrix rows OSC n · FREQ. |

### MIXER (p. 10-11)

| Tyrell N6 | What it does | JASS |
|---|---|---|
| OSC1 / OSC2 / SUB / NOISE levels | Scale is −100…+25 dB; from about 8 on the scale the mixer overdrives the filter. | AMP per generator, clean; the saturation is a separate knob, FILTER DRIVE. |
| RING | Level of the ring modulator as a third signal beside the two oscillators. | CROSS MOD RingMod replaces DEST with the product; SRC is still heard at its own AMP. |
| FEEDB. | Feeds the filter's output back into the mixer. | None. FB on the oscillators is self-FM, FB in COMB is the comb's own loop. |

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
| SYNC + RATE | A base (0.1 s, 1 s, 10 s or a note division) and a ±5 shift on it. | SYNC division or free RATE. Equivalent. |
| DELAY | Fades the LFO in, up to about 2 s. | None. |
| PHASE | Start position 0-360° at note-on. | None. |
| RESTART | sync (all voices on the host's phase), single (one LFO for all, restarts after all keys are up), gate (per voice at PHASE), random (per voice at a random phase). | GLOBAL off = per note, GLOBAL on = one free-running LFO. No random phase, no restart of the shared LFO. |
| RATE MOD + SOURCE | A source changes the LFO's speed. | LFO parameters are not matrix targets (`ModTargets.h` has none). |
| DEPTH MOD + SOURCE | A source scales the LFO's output — the usual "mod wheel brings in the vibrato". | None; see VIA below. |

### MATRIX (p. 14-15)

| Tyrell N6 | What it does | JASS |
|---|---|---|
| XS-MOD OSC 1 → Osc2 FM | Audio-rate FM. | CROSS MOD FM. |
| XS-MOD OSC 1 → Osc2 PWM | Audio-rate pulse-width modulation. | None (no pulse width). |
| XS-MOD OSC 1 → FilterFM | OSC 1 modulates the cutoff at audio rate. | None. The matrix runs at block rate. |
| VIA | A second source that scales a routing's depth, on the XS-MOD and on both matrix slots. | Rows are SRC · MOD · PARAM · AMT. No VIA. |
| 2 slots | — | 8 rows. |
| Targets | Almost every knob, including the envelopes' and LFOs' own parameters (Attack, Decay, Rate, Phase, Delay…) and the chorus. | Every continuous knob of generators and effects (74 targets), but no envelope, LFO or GLIDE parameter. |

### Envelopes (p. 16-17)

| Tyrell N6 | What it does | JASS |
|---|---|---|
| ENV 1 - VCA and **ENV 2** | Two ADSRs; ENV 1 is the level, ENV 2 is free. | One ENVELOPE. The matrix source "Envelope" is that same contour, so a filter sweep cannot differ from the level. PITCH ENV is fixed to pitch. |
| VELO | Velocity scales the envelope's output. | Velocity is a matrix source of its own. |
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
| Random | A new random value for each note. | None. S&H steps per LFO cycle, not per note. |
| StackVoice | The index of the unison voice — spreads a modulation over the stack (the guide uses it for stereo spread). | None. DUAL + WIDTH spreads two copies. |
| Gate | An on / off envelope as a source. | None. |

### Handling (p. 5, 20-21)

| Tyrell N6 | What it does | JASS |
|---|---|---|
| Lock | A parameter keeps its value when the preset changes. | None. LOAD B keeps beat, tempo and MASTER, as a fixed rule. |
| MidiLearn | Assign a hardware control to a knob. | Open idea (Story 22.4, deferred). |
| MIDI Control Slew | Smooths bend, mod wheel, Control A/B and pressure in three strengths; the slow one skips big jumps. | Not checked for this note. |

Tyrell reaches Lock and MidiLearn through a right-click menu. JASS has no context menus by the
maintainer's rule, so neither would be taken over in that form.

---

## 2. The gaps, sorted by what they would change

**A. One envelope for everything.** The largest gap. A classic filter sweep — bright attack that
closes while the note holds at full level — needs a contour the level does not follow. Today the
nearest thing is a One-Shot LFO on FILTER · CUTOFF (a falling ramp with one time, no sustain).
A second envelope with Loop and LFO triggering would also be a shapeable, note-synced LFO.

**B. Modulation that depends on how you play.** Nothing in JASS scales a routing by a second
source. Vibrato that the mod wheel brings in, an LFO that fades in on held notes (DELAY), a
random value per note, aftertouch: these are the Tyrell features a player notices at the keys.
VIA and DEPTH MOD are two ways to the same end; one is enough.

**C. Oscillator colour.** Pulse width and PWM (already on the ideas list), a soft-sync amount,
audio-rate modulation of the cutoff.

**D. Filter and mixer as one stage.** Mixer levels that drive the filter, feedback from behind
the filter, LP / HP blend, band-pass. JASS has DRIVE and a separate DISTORTION; what it has no
equivalent for is the feedback loop and the band-pass.

**E. Voice handling.** Legato without retrigger, duo, a mono mode that does not depend on GLIDE
being on, separate bend ranges, a glide offset between oscillators, master tune and transpose.

**F. Small things.** Smooth random LFO wave, LFO start phase and random phase, chorus types,
continuous noise colour, parameter lock.

## 3. What speaks against taking things over one to one

- **DRIFT is declined** and stays so. The per-note Random source is a different thing — a value
  the player routes, to timbre or level if wanted — but it must not come back as pitch drift
  through the back door.
- **Audio-rate formant FM was declined** after a listening test (2026-12-20). FilterFM is the same
  kind of engine surgery — a path past the block-rate matrix — on a different module. It needs
  an offline listening test before it is a story.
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
while GLIDE is on, so "JASS has a mono mode" is true only with a glide time.

## 5. Questions for the reviewer

1. Second envelope: a second ENVELOPE module (ENV 2 as a new matrix source), or one ENVELOPE
   module with a second contour? What does layer B get, and how does a preset without it load?
2. VIA: a fifth column in every matrix row, or LFO DEPTH as a matrix target? The second is the
   smaller change but covers LFOs only.
3. Per-note Random and Alternate: are they worth a source each, given that renders must stay
   repeatable (seeded)?
4. Which of the gaps in §2 can a patch already reach — and was that tried by ear? Nothing here
   was.
5. Is anything in §2 a duplicate of an idea already declined or deferred that this note missed?
