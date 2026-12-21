The on-screen keyboard for playing notes with the mouse or the computer keyboard. It lights the keys of every connected keyboard; the mouse and the computer keys play like a keyboard that follows A / B / SPLIT.

**88 keys, A0–C8** — the full piano range, the same layout as a grand or an 88-key digital piano. MIDI input is not limited by it: notes outside the visible range still sound.

- **HOLD** (title-bar switch, standalone) — holds the last played note or chord (C4 before any) on the edited layer's sound while a generator is on there; keys pressed while another is still down join the chord (up to 8), a key after letting go of all starts a new one; **Enter** switches it on and off, Space (with STRING on) switches it on; a step preview or a starting STEP SEQ figure switches it off
- **HOLD B** (on the keys, left, with SPLIT on or a keyboard set to a layer in KEYS; **Enter**) — holds the keys below the split and those of a keyboard set to Always B on layer B; it ends when neither is left
- **HOLD A** (on the keys, right; **Shift+Enter**; the title-bar HOLD) — the main keyboard's HOLD: with SPLIT the keys from the split up and those of a keyboard set to Always A on layer A, otherwise on the edited layer
- **Two chords** — each side holds its own: a chord stays held left while you play freely right
- **Before any chord** — HOLD B an octave below the split, C3 without SPLIT; HOLD A C4
- **Sustain pedal** (standalone) — plug it into a MIDI keyboard: it holds that keyboard's notes and the arpeggio's until you lift it; never the screen or computer keys; HOLD off hands its chord to the pedal; a step preview, a starting figure or KEYBOARD off end it anyway; after a panic or a preset load press it again

Hide this module (via the **MODULES** menu or the customization panel) when you play through an external MIDI keyboard — hiding keeps every setting, including BEND A / BEND B, but those two can only be turned while the module is shown.

**Computer keyboard**

Play across the full width of the letter keys: the **home row** (`a s d f g h j k l ö ä #`) are the white keys, and the **top row** above them (`w e t z u o p +`) are the black keys — about 2½ octaves.

- **↑ / ↓ arrow** — shift the whole range one octave up / down; the one exception: while PERC's ring shows they move it between the tracks
- **Space** — re-pluck the Karplus string; while a STEP SEQ or PERC ring shows: a rest
- **Enter** — HOLD on / off (with two HOLD sides: HOLD B, left); **Shift+Enter** — then HOLD A (right); while the STEP SEQ ring shows: Enter / Shift+Enter switch the step on (plain / accented) and its preview ends HOLD; while PERC's ring shows: a hit (Shift: soft)

The keyboard must have focus for the letter keys to sound (it grabs focus on launch; click it once if the keys stop responding).

**Chords**

Ordinary keyboards drop some three-key combinations — the third note never arrives. Shift the octave, or play chords over MIDI; the letter keys also send one fixed velocity.

**Pitch bend and mod wheel**

The two wheels left of the keys show where the pitch and mod strips (or wheels) of a MIDI keyboard stand, and you can drag them with the mouse. Hardware strips reach JASS only in the standalone app; the on-screen wheels work in a DAW too.

- **PITCH** — drag up / down to bend; springs back to the centre on release; bends the held and the sequenced notes (ARP, STEP SEQ) alike
- **MOD** — drag to set the Mod Wheel; it stays where you leave it
- **BEND A / BEND B** — each layer's bend range in semitones, up and down alike: 0–24, default 2; 0 = no bend; each knob moves only its own layer, also in A+B
- **Not bent** — PERC, KARPLUS (its pitch is set when the string is plucked), the HOLD note and the step preview
- **Mod strip** — the MOD MATRIX source **Mod Wheel**: route it to what the patch needs, e.g. Mod Wheel → FILTER · CUTOFF

**MIDI controller** — knobs, faders and pads of a MIDI controller (MiniLab 3) have their own help: the **?** beside the controller selector in the header (standalone).
