Couples a source and an oscillator for metallic / FM (frequency modulation) timbres (tone colors). Disable the module to just add the oscillators normally.

- **MODE** — coupling type: *RingMod* multiplies the two signals (bell-like, clangorous sidebands — extra overtone frequencies); *FM* makes one modulate the other's pitch (harmonically rich, can turn aggressive).
- **SRC** — the modulator: OSC 1-3 or the **WAVETABLE**.
- **DEST** — the oscillator it acts on (always kept different from SRC).
- **RATIO** — locks the SRC to DEST's pitch times this number: the same sound on every key (high ratios can turn rough on the top keys), and it follows DEST's FREQ. The SRC's own FREQ is greyed. *FREE* = the SRC plays its own FREQ: crooked ratios for bells, and at very high FREQ wild tones that differ from note to note.

FM is clearest on a **sine** DEST. A saw already has every overtone, so FM at the same pitch only recolours it: set a RATIO of 2 or more, detune the SRC's FREQ off the key (RATIO FREE), or use RingMod.

With **OSC 1** as SRC and a RATIO set, SUB still follows OSC 1's greyed FREQ. To tune SUB: RATIO to FREE, set OSC 1's FREQ, set RATIO again.

SRC **WAVETABLE**: it is not heard dry and its PAN has no effect.

- Its **AMP** sets the depth, its **FREQ** the FM ratio (with RATIO on FREE), its **BANK** and **POS** the timbre — move POS by hand, LFO or MOD MATRIX.
- RingMod with the wavetable silent (AMP 0, or the module off) silences DEST.
- Choosing it switches the WAVETABLE on; switching the WAVETABLE off switches CROSS MOD off — also when removing the last MOD MATRIX routing that had switched it on. Way out: switch the WAVETABLE on by hand first.
