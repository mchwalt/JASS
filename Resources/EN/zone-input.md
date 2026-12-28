Playing input — how notes get into the synth.

- Holds the on-screen KEYBOARD. Play with the mouse or the computer keys (a, w, s, e, … ; ↑ / ↓ shift the octave).
- A MIDI keyboard is the better instrument: real velocity, every chord. Standalone: tick the device in the audio/MIDI settings (also while JASS runs) — you can then hide the on-screen KEYBOARD.

**Group header controls**
- **Title** (triangle) — folds the group to this bar, a second click opens it. INPUT folds only while a MIDI keyboard is connected; folding ends HOLD, the computer keys keep playing.
- **Enable** — dims/enables every visible module in this group at once.
- **Reset** (circular arrow) — puts this group back to your **default layout** (`RackLayout.json` in the JASS folder — **Save as default** in the MODULES panel writes it). It does not change any knob values.
- **Module ↺** (circular arrow in a module's title bar) — the module back to the loaded preset; **Shift + ↺** — factory values (the icon turns amber with a dot while Shift is held). **Double-click** a knob — that knob back to the loaded preset.
- **Info** (circled i) — this help.
