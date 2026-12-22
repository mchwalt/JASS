Couples a source and an oscillator for metallic / FM (frequency modulation) timbres (tone colors). Disable the module to just add the oscillators normally.

- **MODE** — coupling type: *RingMod* multiplies the two signals (bell-like, clangorous sidebands — extra overtone frequencies); *FM* makes one modulate the other's pitch (harmonically rich, can turn aggressive).
- **SRC** — the modulator: OSC 1-3 or the **WAVETABLE**.
- **DEST** — the oscillator it acts on (always kept different from SRC).

FM is clearest on a **sine** DEST. A saw already has every overtone, so FM at the same pitch only recolours it: detune the SRC's FREQ off the key, or use RingMod.

SRC **WAVETABLE**: it is not heard dry and its PAN has no effect.

- Its **AMP** sets the depth, its **FREQ** the FM ratio, its **BANK** and **POS** the timbre — move POS by hand, LFO or MOD MATRIX.
- RingMod with the wavetable silent (AMP 0, or the module off) silences DEST.
- Choosing it switches the WAVETABLE on; switching the WAVETABLE off switches CROSS MOD off — also when removing the last MOD MATRIX routing that had switched it on. Way out: switch the WAVETABLE on by hand first.
