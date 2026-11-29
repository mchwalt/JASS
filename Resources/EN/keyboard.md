The on-screen keyboard for playing notes with the mouse or the computer keyboard.

**88 keys, A0–C8** — the full piano range, the same layout as a grand or an 88-key digital piano. MIDI input is not limited by it: notes outside the visible range still sound.

Hide this module (via the **MODULES** menu or the customization panel) when you play through an external MIDI keyboard — hiding keeps every setting, including BEND A / BEND B, but those two can only be turned while the module is shown.

**Computer keyboard**

Play across the full width of the letter keys: the **home row** (`a s d f g h j k l ö ä #`) are the white keys, and the **top row** above them (`w e t z u o p +`) are the black keys — about 2½ octaves.

- **↑ / ↓ arrow** — shift the whole range one octave up / down
- **Space** — re-pluck the Karplus string

The keyboard must have focus for the letter keys to sound (it grabs focus on launch; click it once if the keys stop responding).

**Chords**

Ordinary keyboards drop some three-key combinations — the third note never arrives. Shift the octave, or play chords over MIDI; the letter keys also send one fixed velocity.

**Pitch bend and mod wheel**

The two wheels left of the keys show where the pitch and mod strips (or wheels) of a MIDI keyboard stand, and you can drag them with the mouse. Hardware strips reach JASS only in the standalone app; the on-screen wheels work in a DAW too.

- **PITCH** — drag up / down to bend; springs back to the centre on release; bends the held and the sequenced notes (ARP, STEP SEQ) alike
- **MOD** — drag to set the Mod Wheel; it stays where you leave it
- **BEND A / BEND B** — each layer's bend range in semitones, up and down alike: 0–24, default 2; 0 = no bend; each knob moves only its own layer, also in A+B
- **Not bent** — PERC, KARPLUS (its pitch is set when the string is plucked), the auto-play drone and the step preview
- **Mod strip** — the MOD MATRIX source **Mod Wheel**: route it to what the patch needs, e.g. Mod Wheel → FILTER · CUTOFF

**MIDI controller (knobs and faders)**

Knobs and faders of a MIDI controller move JASS in the standalone app (in a DAW, map them there).

- **Header combo** — **Auto** picks the profile from the MIDI input name (MiniLab 3, otherwise Generic (GM)); or pick one by hand
- **MiniLab 3 knobs 1–7** — the controls of the marked module, left to right: knobs, combos (turning steps through their items) and switches (a clear turn right is on, left is off); SET, BANK and KIT switch immediately; step cells are skipped
- **SET by knob** — a mapped piano set also switches MODE, STRETCH, REL, ENVELOPE and OUTPUT like a mouse pick, once the knob rests
- **BANK, SET** — knob 1 in WAVETABLE and SAMPLER; the other knobs follow one place right (WAVETABLE's last knob is on bank 2)
- **LEN** — on the MiniLab's endless knobs: a short turn is the next multiple of 8 (1, 8, 16 …), a fast turn skips further; hold Shift for single steps
- **Nothing marked** — knobs 1–7: Cutoff, Resonance, LFO 1 Rate, LFO 1 Depth, Chorus, Delay, Reverb
- **Mark a module** — with the MiniLab 3 profile: click its title bar or one of its controls, or turn knob 8 right / left for the next / previous module; the marked module has a white frame and its controls carry the number of their knob; a greyed-out control has none and is not moved
- **On / off** — press the main encoder: switches the marked module on or off
- **Unmark** — click the marked module's title bar again; loading a preset or RESET unmarks too
- **Banks** — a module with more than 7 controls: hold Shift and turn knob 8 right / left for the next / previous bank; the title bar shows it, e.g. 2/3; MOD MATRIX: one bank per slot
- **Programs** — same in the ARTURIA and the DAW program (Shift + Pad 3)
- **MiniLab 3 faders** — MASTER VOL, TEMPO, A LVL, B LVL, whatever layer you edit
- **Fine tempo** — Shift + main encoder moves TEMPO by 1 BPM per click
- **Stop** — Shift + Pad 5: stops STEP SEQ (both layers) and PERC, like SPACE plus PERC's STOP; also ends a step recording and PERC's live recording
- **Play** — Shift + Pad 6: PERC starts on step 1, each STEP SEQ that is on starts again on its last root; a STEP SEQ that never had one waits for a key
- **Record, PERC marked** — Shift + Pad 7: live recording from the pads (see PERC); press again to end it, PERC keeps running
- **Record, otherwise** — Shift + Pad 7: step recording in the marked STEP SEQ's layer, or with any other module or none marked in the layer you edit (A+B: A)
- **Step recording** — starts on step 1 and stops the playback like Stop; press again or Stop to end it, Play to hear it; nothing happens while that STEP SEQ is off
- **Tap** — Shift + Pad 8, DAW program only: tap a few times, TEMPO follows; after a 2 s pause tapping starts over
- **Pad programs** — Stop, Play and Record work in the ARTURIA and the DAW program, Tap in the DAW program only
- **Pads, bank A** — play PERC's tracks 1-8 (channel 10); see PERC's help
- **Pads, bank B** — function pads, lit by state: B1 STEP SEQ A, B2 STEP SEQ B, B3 PERC; B4-B8 stay dark and do nothing; the MiniLab returns to bank A after Shift + Pad 3 - switch to bank B again (Shift + Pad 2), the colours are back within a second
- **Each press** — stopped (dim white) → recording (red) → playing (blue) → stopped; a module that is off stays dark, a press does nothing
- **STEP SEQ pad** — step recording from step 1 in that layer, the rest keeps playing; next press plays the figure on its last root (or the one you wrote against); next press stops that layer
- **PERC pad** — live recording, the pattern runs; next press ends it, PERC runs on; next press stops PERC
- **One recording at a time** — starting a recording elsewhere ends the running one: a STEP SEQ then stands stopped, PERC runs on; a click on a STEP SEQ step also starts step recording, so its pad turns red
- **Colours** — standalone only; closing JASS gives the pads their own colours back
- **Pads play the synth, bank B drums, or Shift + Pad does nothing?** — you edited your `MiniLab 3.json` or `Generic (GM).json`, so JASS does not update it: delete it to get the new entries
- **No colours?** — besides an edited `MiniLab 3.json`: another program (MIDI Control Center, a DAW) holds the MiniLab's output; close it, the pads light up within a few seconds
- **Generic (GM)** — CC 74 Cutoff, 71 Resonance, 73 Attack, 72 Release, 91 Reverb, 93 Chorus
- **No jumps** — a knob moves the value from where it is, by as much as you turn it; a fader moves it in its own direction, and both reach the top and the bottom together
- **Knob at its end** — keep turning: the value keeps moving
- **Layer** — a control moves the layer you edit: A, B, or both in A+B
- **Files** — one `.json` per controller in `%AppData%\JASS\Controllers`; edit `cc` and `param` there (MiniLab 3 knobs 1–7: `fallback`), delete a file to get the factory version back on the next start; a factory file you never edited updates itself with a new JASS, an edited one stays as it is
- **`"takeover"`** — per control in the file: `"encoder"` for an endless knob, `"scale"` for a fader (the default), `"jump"` sets the position at once; an edited `MiniLab 3` file from before this version has none, so its knobs behave like faders until you delete it
