The movement layer: route modulation SOURCES to a destination. Each row is one routing — **SRC · MOD · PARAM · AMT** — up to 8 rows. Several rows may STACK on the same destination; their amounts add up.

The destination is picked in two steps: **MOD** = which module, then **PARAM** = which parameter inside it. So a row reads like "OSC 2 · FREQ" instead of an abstract global name. The SRC, MOD and PARAM lists are sorted A→Z; the PARAM list follows the module you pick, and each PARAM is named exactly like the knob it drives. Picking another MOD keeps the PARAM of the same name if the new module has one, else it takes the module's first.

The LFOs have no built-in target of their own — they are *purely* matrix sources, so this is the ONE place any LFO is routed.

## Sources — each needs its module on

- **Chaos X / Chaos Y** — the CHAOS module's Lorenz orbit: never repeating, never random. X and Y ride the same orbit, so two routings drift together but not alike. Needs **CHAOS** on; free-running, so its rings move even at idle.
- **Envelope** — the ADSR contour. Needs the **ENVELOPE** module on and a sounding note. Great as a filter envelope: Envelope → FILTER · CUTOFF.
- **LFO 1–4** — cyclic movement (vibrato / wah). Each needs its own **LFO** module on (LFO 2–4 are hidden by default — show them via MODULES).
- **Mod Wheel** — the mod wheel or mod strip of a MIDI keyboard (CC 1): 0 at the bottom, full at the top, the same for every note. It pushes one way only: AMT right opens / raises, AMT left closes / lowers. Belongs to no module; a preset load leaves it where it stands. The hardware strip reaches JASS only standalone; the MOD wheel in KEYBOARD works in a DAW too.
- **Velocity** — how hard you play (constant per note). Belongs to no module — just play with varying strength.

## Destination — MOD then PARAM

Essentially every continuous knob on every module is a target. Highlights:

- **OSC 1 / OSC 2 / OSC 3** — modulate a SINGLE oscillator: FREQ · AMP · DETUNE · FB · VOICES · PAN · ROUND · DUAL · WIDTH. A routing here moves only that one oscillator.
- **Alle OSC** — the same params applied to ALL oscillators at once (classic global vibrato / tremolo).
- **WAVETABLE** (POS · FREQ · AMP · VOICES · DETUNE), **SUB** (AMP), **NOISE** (AMP), **KARPLUS** (AMP · DAMP · STR), **PITCH ENV** (AMOUNT), **COMB** (TUNE · FB · DAMP · MIX), **FILTER** (CUTOFF · RESO · DRIVE), **FORMANT** (VOWEL · RESO · MIX), **WAVEFOLD** (DRIVE · SYM · MIX), **DISTORTION** (DRIVE · MIX), **BITCRUSH** (BITS · RATE · MIX), **CHORUS** (RATE · DEPTH · MIX), **PHASER** (RATE · DEPTH · FB · MIX), **DELAY** (TIME · FB · MIX), **REVERB** (ROOM · DAMP · MIX).
- **KARPLUS** offers AMP · DAMP · STR only — the string's pitch is baked in the moment it is plucked, so FREQ can't be modulated while it rings.

### Master-bus targets (LFO, Chaos and Mod Wheel only)

**STEREO** (WIDTH · TIME), **MASTER** (VOL · TEMPO) and **COMPRESSOR** (THRESH · RATIO · ATK · REL · GAIN) run once on the finished stereo mix, not per voice. They can only be driven by **LFO**, **Chaos** and **Mod Wheel** sources — Velocity and Envelope are per-note and have no single value at the master bus, so they do nothing here. **MASTER · VOL** = master tremolo, **STEREO · WIDTH** = a moving stereo image, and **MASTER · TEMPO** wobbles the Tempo-Sync BPM (drifting synced delays/LFOs — "swinging beats").

Choosing a MODULE (other than "Alle OSC") auto-enables it — and a per-OSC routing switches that oscillator on — so the routing is actually heard; clearing the row (MOD = Off) undoes an enable JASS made itself. Only while the MOD MATRIX is on: switched off it routes nothing and switches nothing on.

- **AMT** — amount, bipolar: right adds, left inverts, centre (0) does nothing.
- **QUANT** — snaps this row's pitch push to a scale (Chrom / Major / Minor / Penta). Off = smooth octaves (vibrato, drift). With S&H or Chaos on a FREQ target it turns steps into melodies. Acts only when the row targets FREQ, GRAIN PITCH or COMB TUNE; per row, so a smooth vibrato can run next to a quantized melody.

Note: stepped parameters (VOICES, BITCRUSH BITS/RATE) modulate in whole steps, so they change audibly in stages rather than gliding.

Tip: route *LFO 1 → OSC 2 · FREQ* for a vibrato on just the second oscillator, while OSC 1 stays rock-steady underneath.
