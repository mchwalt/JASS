The effects chain — shapes and colours the mixed signal.

> **Processing vs. Modulation:** audio flows *through* this group (audio in → audio out);
> it shapes the sound itself. MODULATION carries no audio — it only *moves* these knobs
> (via the MOD MATRIX). An internal LFO inside a Phaser/Chorus is part of the effect, not
> a modulation source.

- Holds COMB FILTER, FILTER, FORMANT, VOCODER, DISTORTION, WAVEFOLD, BITCRUSH, PHASER, CHORUS, DELAY and REVERB.
- Processed in top-to-bottom order; reorder modules (drag in the MODULES panel) to change the chain.

**Group header controls**
- **Title** (triangle) — folds the group to this bar, a second click opens it. Its modules keep playing; a module that newly appears in it opens it.
- **Enable** — bypasses/enables every visible module in this group at once (a fast A/B of the whole effects chain).
- **Reset** (circular arrow) — puts this group back to your **default layout** (`RackLayout.json` in the JASS folder — **Save as default** in the MODULES panel writes it). It does not change any knob values.
- **Module ↺** (circular arrow in a module's title bar) — the module back to the loaded preset; **Shift + ↺** — factory values (the icon turns amber with a dot while Shift is held). **Double-click** a knob — that knob back to the loaded preset.
- **Info** (circled i) — this help.
