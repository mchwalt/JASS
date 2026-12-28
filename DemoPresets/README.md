# DemoPresets

Version-controlled example presets that showcase JASS features. Unlike the user's
working presets (which live in `%AppData%\Roaming\JASS\Presets`), these ship with
the repository so they can be shared and re-seeded.

To try one now, copy the `.jass` file into `%AppData%\Roaming\JASS\Presets\` and
pick it from the preset menu in the app. They are also pre-assigned to the PRESETS
quick-access bank on **F1–F6** (in the order listed below).

- **Matrix Demo.jass** (F1) — shows the modulation matrix (Story 8.1): the LFO, the
  Envelope and Velocity all drive the filter Cutoff at once (stacking). Play the
  keyboard with varying strength to hear Velocity and the filter envelope; a held
  note (or KEYBOARD's HOLD) shows the LFO wah.
- **Matrix Demo 2.jass** (F2) — a multi-LFO evolving pad: LFO 1 → Cutoff (slow wah),
  LFO 2 → Resonance (very slow breathing peak) and LFO 3 → Pitch (fast, subtle
  vibrato) all run at once, plus Envelope → Cutoff for a per-note filter attack.
  Three independent LFOs move three different targets — hold a chord to hear them
  drift against each other.
- **FX Motion.jass** (F3) — an FX-heavy evolving pad where four LFOs each breathe a
  different effect: LFO 1 → Delay Mix, LFO 2 → Reverb Mix, LFO 3 → Chorus Depth,
  LFO 4 → Detune, plus LFO 1 → Cutoff. Hold a chord and let the wet effects drift.
- **Helikopter.jass** (F4) — LFO 1 → Amplitude at a fast rate: the classic chopping
  "rotor" tremolo. A one-routing demo of amplitude modulation.
- **Matrix Showcase.jass** (F5) — the full tour of the reworked matrix in one patch
  (8 slots, all source types): **per-oscillator** vibrato on OSC 2 only (LFO 4 →
  OSC 2 · FREQ) while OSC 1 stays steady, self-FM movement (LFO 1 → OSC 1 · FB),
  **global** slow detune drift (LFO 1 → Alle OSC · DETUNE), a **stacked** filter
  opening (Envelope + Velocity → FILTER · CUTOFF), and evolving space via the new FX
  targets (LFO 2 → REVERB · ROOM, LFO 3 → CHORUS · RATE, LFO 2 → DELAY · MIX). A lush
  pad that keeps moving on a held chord.
- **Kopfkino.jass** (F6) — the **Kunstkopf (HRTF) + ROOM** showcase (Story 10.4).
  **Headphones required.** A Karplus pluck arpeggio slowly circles the head
  (LFO 1 → KARPLUS · PAN, auto-pan through the measured KEMAR ears) over a soft
  triangle/sine pad whose two halves counter-sweep (LFO 2 → OSC 1/OSC 2 · PAN, ±),
  Envelope → FILTER · CUTOFF opens each pluck. Reverb is deliberately OFF — the space
  comes from the ROOM early reflections alone. Hold one key: the arp makes the
  transients, ROOM puts them outside your head.
- **Sampler Demo.jass** (F7) — the **SAMPLER** module (Story 12.1) in action, built on the shipped
  example recordings (user-authored patch).
- **Grain Cloud.jass** (F9) — the **GRAIN** module (Story 17.1): a granular cloud on the shipped
  **EPiano** set; the SAMPLER plays the dry note quietly underneath as the root the ear needs.
  Deliberately sparse (SIZE 250 ms, DENS 8, SPRAY 8 %) so single grains are audible as notes.
  **LFO 1 → GRAIN · PITCH** (a 20 s triangle, ±1 octave) slides the pitch centre of the cloud up
  and down; with **QUANT Major** that is a staircase through the major scale of the played note,
  with QUANT Off the same movement is a glissando — the one A/B that makes QUANT unmistakable.
  Major vs Minor differ on three of the seven steps (third, sixth, seventh) — listen against the
  dry root when the staircase passes the third; Major vs Penta (7 vs 5 steps) is the bigger
  contrast. **CHAOS X → GRAIN · POS** wanders slowly through the
  recording, a 3 s ADSR release lets the cloud keep spawning after the key lifts, REVERB adds
  room. Hold one note; then raise PITCH for a spread around the centre, DENS for a pad, SPRAY 0
  for the stutter, or swap the SET for one of the grand pianos.

- **SuperSawDemo.jass** — the **SuperSaw** WAVE (Story 21.10, user-authored): OSC 1 and
  OSC 2 play a SuperSaw an octave apart, OSC 3 a sine an octave below as the sub, through
  **STEREO · Pseudo-Stereo** for width (the SuperSaw itself is mono). Play chords; turn DETUNE
  (about 0.5 is the classic JP-8000 trance sound) and MIX (centre against sides).

- **SuperSawDemo DUAL.jass** (F10) — the same patch made wide by **OSC DUAL** instead (Story 21.2):
  **STEREO · Stereo-Pan**, OSC 1 DUAL 15 ct / WIDTH 0.8, OSC 2 DUAL 10 ct / WIDTH 0.9 (two beat
  rates, so the pairs do not pump together), the sine sub stays centred; OSC AMP 0.797 instead of
  0.5 matches SuperSawDemo's loudness (Stereo-Pan sets a centred source 3 dB lower than
  Pseudo-Stereo). Softer than the original: the twins drift against each other where
  Pseudo-Stereo's short delay is a fixed comb. A/B the two; turn WIDTH to 0 and the width is gone,
  DUAL still beats.

- **SID Reminiscence.jass** — **hard sync** (CROSS MOD MODE SYNC, Story 21.16) as a dry C-64 style
  bass: OSC 1 (AMP 0) sets the pitch, OSC 2 is restarted by it and falls about two octaves on every
  note through two One-Shot LFOs. Play A1 for the original figure (STEP SEQ, 1/8 at 120 BPM); switch
  the STEP SEQ off to play it by hand. Turn OSC 2 FREQ or the LFO rates for the bite, HQ on for a
  cleaner top.

- **SID Reminiscence 2.jass** — the same sync pair as a slow sweep: hold A2 for four seconds or
  longer. LFO 1 (0.25 Hz) and LFO 2 (0.75 Hz) move OSC 2 FREQ together; keep their rates at 1 : 3.

- **SID Reminiscence 3.jass** — SID Reminiscence with a beat: **PERC** on the **SIDDrums** kit (1/16,
  two bars). The beat starts with the preset; press A1 to bring in the bass on its next downbeat.

- **Comb Flute.jass** — **COMB FILTER** (Story 21.17) on plain NOISE: the filter alone makes the
  notes. Play A3 for the original melody (STEP SEQ, 1/8). FB sets how airy it is, DAMP how bright.

- **Comb Bite Bass.jass** — one dry saw through COMB FILTER; two One-Shot LFOs pull its TUNE down
  from four octaves above the note at every step. Play A1 for the original figure.

- **Comb Slow Ride.jass** — a held saw while LFO 1 (Sine, 0.25 Hz) moves TUNE over three octaves
  and back. Hold A2 for four seconds or longer.

- **String Machine.jass** — two saws an octave apart through **CHORUS** on TYPE *Ensemble* at full
  MIX (Story 21.18), OUTPUT on Stereo-Pan: the string sound without a string module. Play chords;
  MIX down brings the dry saws back.

- **Marimba.jass** — a struck bar from three sines and one filter, no effects: OSC 1 the fundamental,
  OSC 2 two octaves above it, OSC 3 an inharmonic partial at 9.2 times the pitch. The level envelope
  (DEC 1.2, SUS 0) also closes the FILTER (Envelope → CUTOFF), so brightness and level die away
  together. The mallet is **LFO 1 as a One-Shot** at RATE 16 - a second, fast contour beside the slow
  one: it opens the filter for about 60 ms and lets a soft burst of pink NOISE through (LFO 1 →
  FILTER · CUTOFF and NOISE · AMP). Play single notes around the middle of the keyboard. Raise the
  NOISE row's AMT or switch NOISE to White for a harder mallet; it tips over quickly.

These ship embedded in the binary and are seeded into the user's Presets folder on
first run if missing (`PresetIO::seedDemoPresets`), so every user gets them.
