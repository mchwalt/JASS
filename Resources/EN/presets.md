Twelve quick-access slots (**F1–F12**) for switching presets on the fly — ideal for live playing.

Each slot maps to the matching function key on your keyboard.

**Load a preset**

- **Tap** a function key **F1–F12** — the assigned preset loads instantly, even while notes are sounding.
- Or **click** a button. An empty slot does nothing.
- The loaded preset's name appears in the header, as usual.
- With **B alone** lit in LAYERS a key or button loads only the sound into B (see the LAYERS help).
- The rack shows what the preset uses: modules it leaves switched off are hidden. MASTER BUS, KEYBOARD and the displays stay. **MODULES** in the header brings any module back; a **double-click** on it hides every module that is switched off and folds the zones left empty.
- In the **MODULES** panel, typing narrows the rows to the modules whose name contains the text; **Esc** brings all back. Each zone lists its modules A to Z; the order in the rack is not changed there.
- A rack taller than the screen scrolls: turn the wheel over a title, a zone header or free rack, or drag the bar at the right edge. Over a knob the wheel turns the knob.
- **<<** / **>>** at the top right of the window (in a DAW: in the header) make everything one step smaller or larger (0.6 to 1.0). The size no longer depends on how many modules are shown.

**Assign / change a slot**

- **Double-press** a function key (twice in quick succession), or
- **Double-click** a button.

A file dialog opens in your Presets folder — pick the `.jass` preset to put on that key.

**On the button**

- The assigned preset name is shown; a **blue dot** marks a filled slot.
- **Hover** a button and the full name scrolls across it if it is too long to fit.

The assignments are a **global** setting (stored in `PresetBanks.json`), independent of the loaded preset — they stay put when you switch patches and survive a restart.

If a slot's preset file was renamed or deleted on disk, pressing the key says so once and clears the slot. The header **DELETE** button removes a preset file entirely (to the recycle bin) and clears its key with it.

Out of the box, **F1–F4 come pre-assigned with the four demo presets** (Matrix Demo, Matrix Demo 2, FX Motion, Helikopter). This module's **Shift + ↺** restores the factory bank — so does the header **RESET**, which resets every module at once.

**MIDI lives at the STEP SEQ.** These dialogs handle whole presets (`.jass`) only. To load or save just the sequencer's figure as a MIDI file, use **LOAD MIDI / SAVE MIDI** in the STEP SEQ module's title bar.
