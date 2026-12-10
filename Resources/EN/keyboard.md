The on-screen keyboard for playing notes with the mouse or the computer keyboard.

**88 keys, A0–C8** — the full piano range, the same layout as a grand or an 88-key digital piano. MIDI input is not limited by it: notes outside the visible range still sound.

- **HOLD** (title-bar switch, standalone) — holds the last played note or chord (C4 before any) on the edited layer's sound while a generator is on there; keys pressed while another is still down join the chord (up to 8), a key after letting go of all starts a new one; **Enter** switches it on and off, Space (with STRING on) switches it on; a step preview or a starting STEP SEQ figure switches it off
- **HOLD B / HOLD A** (on the keys, with SPLIT on) — one HOLD per side: **HOLD B** (left, **Enter**) holds the keys below the split on layer B, **HOLD A** (right, **Shift+Enter**, the same as the title-bar HOLD) the keys from the split up on layer A; each side holds its own chord (before any: HOLD B an octave below the split, HOLD A C4), so a chord can stay held on the left while you play freely on the right; SPLIT off ends HOLD B

Hide this module (via the **MODULES** menu or the customization panel) when you play through an external MIDI keyboard — hiding keeps every setting, including BEND A / BEND B, but those two can only be turned while the module is shown.

**Computer keyboard**

Play across the full width of the letter keys: the **home row** (`a s d f g h j k l ö ä #`) are the white keys, and the **top row** above them (`w e t z u o p +`) are the black keys — about 2½ octaves.

- **↑ / ↓ arrow** — shift the whole range one octave up / down
- **Space** — re-pluck the Karplus string
- **Enter** — HOLD on / off (with SPLIT: HOLD B, left); **Shift+Enter** — with SPLIT: HOLD A (right)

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
