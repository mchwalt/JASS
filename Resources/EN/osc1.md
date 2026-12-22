Core oscillator (defaults to the played pitch).

- **WAVE** (the basic tone shape) — timbre: sine = pure, sawtooth = bright/buzzy, square = hollow, triangle = soft, SuperSaw = seven detuned saws (JP-8000 trance lead / pad).
- **ROUND** (softer corners, warmer) — rounds the wave: 0 = off, higher = warmer; 1 is still a saw, just soft. Follows the pitch, so it sounds the same on every key; also softens what this OSC feeds into CROSS MOD; FB is not softened. Greyed for Sine.
- **FREQ** (how high or low) — pitch; greyed while CROSS MOD's RATIO sets it.
- **VOICES** (stacked detuned copies, fatter) — stacks detuned unison copies for a fatter sound. Greyed for SuperSaw: it is always seven saws.
- **DETUNE** (slight pitch offset) — spreads the voices apart (wider, chorus-like). For SuperSaw: how far the six side saws drift from the centre; classic around 0.5; the top spreads up to about two semitones.
- **MIX** (SuperSaw only) — centre saw against the six side saws; 0.75 = centre as loud as each side saw, higher = thicker.
- **FB** (self-FM: oscillator fed into itself) — self-FM feedback; higher morphs sine → sawtooth → gritty inharmonic tones.
- **DUAL** (a detuned twin, wider) — adds a second copy of this OSC, DUAL cents apart (1 cent = a hundredth of a semitone; 50 = a quarter tone): 0 = off; around 20 = a slow 3 Hz beat at middle C. Works on every wave, SuperSaw too.
- **WIDTH** (how far apart the twins sit) — spreads the two copies left and right of PAN: 0 = both at PAN, 1 = hard left / hard right. Needs DUAL above 0. Greyed in Mono / Pseudo-Stereo (the copies are summed there). Not STEREO's WIDTH.
- **AMP** (loudness) — level in the mix.

**WAVE (title bar)** unfolds the wave picture — two periods drawn from WAVE, ROUND, FB, VOICES, DETUNE and MIX, shape only, not level; LFO, CHAOS and mod wheel move it, envelopes and velocity do not.

The SuperSaw alone is mono, like the JP-8000's. **DUAL** + **WIDTH** in STEREO Stereo-Pan make any OSC wide, the SuperSaw included; LFOs on them (MOD MATRIX, OSC › DUAL / WIDTH) make the image breathe or jump.
