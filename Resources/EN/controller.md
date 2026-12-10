Knobs, faders and pads of a MIDI controller play JASS in the standalone app; in a DAW map knobs and faders there, notes on channel 10 still drum PERC. Written for the Arturia MiniLab 3; other keyboards see the end.

- **Switch on first** — switch the MiniLab on before starting JASS: the standalone opens MIDI inputs only at start

**Profile**

- **Header combo** — **Auto** picks the profile from the MIDI input name (MiniLab 3, otherwise Generic (GM)); or pick one by hand
- **Layer** — a control moves the layer you edit: A, B, or both in A+B
- **Display** — DAW program, standalone: the marked module (and its bank); while you turn a knob or move a fader its name and value, with a bar for a knob or fader (a list or switch shows its text); back to the module 1.5 s later

**Knobs and main encoder**

- **Knobs 1–7** — the controls of the marked module, left to right: knobs, combos (turning steps through their items) and switches (a clear turn right is on, left is off); SET, BANK and KIT switch immediately; step cells are skipped
- **SET by knob** — a mapped piano set also switches MODE, STRETCH, REL, ENVELOPE and OUTPUT like a mouse pick, once the knob rests
- **BANK, SET** — knob 1 in WAVETABLE and SAMPLER; the other knobs follow one place right (WAVETABLE's last knob is on bank 2)
- **LEN** — on the MiniLab's endless knobs: a short turn is the next multiple of 8 (1, 8, 16 …), a fast turn skips further; hold Shift for single steps
- **Nothing marked** — knobs 1–7: Cutoff, Resonance, LFO 1 Rate, LFO 1 Depth, Chorus, Delay, Reverb
- **Mark a module** — with the MiniLab 3 profile: click its title bar or one of its controls, or turn knob 8 right / left for the next / previous module; the marked module has a white frame and its controls carry the number of their knob; a greyed-out control has none and is not moved
- **Unmark** — click the marked module's title bar again; loading a preset or RESET unmarks too
- **Banks** — a module with more than 7 controls: hold Shift and turn knob 8 right / left for the next / previous bank; the title bar shows it, e.g. 2/3; MOD MATRIX: one bank per slot
- **On / off** — press the main encoder: switches the marked module on or off
- **Fine tempo** — Shift + main encoder moves TEMPO by 1 BPM per click
- **No jumps** — a knob moves the value from where it is, by as much as you turn it
- **Knob at its end** — keep turning: the value keeps moving
- **Programs** — knobs, faders and encoder work the same in the ARTURIA and the DAW program (Shift + Pad 3)

**Faders**

- **Faders 1–4** — MASTER VOL, TEMPO, A LVL, B LVL, whatever layer you edit
- **No jumps** — a fader moves the value in its own direction, and value and fader reach the top and the bottom together
- **Pitch and mod strip** — bend and the Mod Wheel; see KEYBOARD's help

**Pads, bank A**

- **Drums** — pads 1–8 play PERC's tracks 1–8 (channel 10); a hit selects its track; see PERC's help
- **Velocity** — how hard you hit is how loud the hit is
- **Velocity curve, pad sensitivity** — set them in Arturia's MIDI Control Center; close JASS first, or it cannot reach the MiniLab
- **Roll** — press a held pad harder: the hit repeats at the step length, louder the harder you press; let go or ease off to stop
- **Live recording** — Shift + Pad 7 with PERC marked, or PERC's REC: every hit lands on its nearest step, pass after pass

**Pads, bank B**

- **Function pads** — lit by state: B1 STEP SEQ A, B2 STEP SEQ B, B3 PERC; B4–B8 stay dark and do nothing
- **Each press** — stopped (dim white) → recording (red) → playing (blue) → stopped; a module that is off stays dark, a press does nothing
- **STEP SEQ pad** — step recording from step 1 in that layer, the rest keeps playing; next press plays the figure on its last root (or the one you wrote against); next press stops that layer
- **PERC pad** — live recording, the pattern runs; next press ends it, PERC runs on; next press stops PERC
- **One recording at a time** — starting a recording elsewhere ends the running one: a STEP SEQ then stands stopped, PERC runs on; a click on a STEP SEQ step also starts step recording, so its pad turns red
- **Back on bank A** — the MiniLab returns to bank A after a program change (Shift + Pad 3); switch to bank B again (Shift + Pad 2), the colours are back within a second
- **Colours** — standalone only; closing JASS gives the pads their own colours back
- **No colours?** — another program (MIDI Control Center, a DAW) holds the MiniLab's output; close it, the pads light up within a few seconds

**Shift + pads**

- **Stop** — Shift + Pad 5: stops STEP SEQ (both layers) and PERC, like SPACE plus PERC's STOP; also ends a step recording and PERC's live recording
- **Play** — Shift + Pad 6: PERC starts on step 1, each STEP SEQ that is on starts again on its last root; a STEP SEQ that never had one waits for a key
- **Record, PERC marked** — Shift + Pad 7: live recording from the pads (see PERC); press again to end it, PERC keeps running
- **Record, otherwise** — Shift + Pad 7: step recording in the marked STEP SEQ's layer, or with any other module or none marked in the layer you edit (A+B: A)
- **Step recording** — starts on step 1 and stops the playback like Stop; press again or Stop to end it, Play to hear it; nothing happens while that STEP SEQ is off
- **Tap** — Shift + Pad 8, DAW program only: tap a few times, TEMPO follows; after a 2 s pause tapping starts over
- **Programs** — Stop, Play and Record work in the ARTURIA and the DAW program, Tap in the DAW program only

**Second keyboard (B CH)**

- **B CH** — the combo beside the controller selector: notes on that MIDI channel always play layer B, like a second manual; Off = every channel follows A / B and SPLIT
- **Set up** — set the second keyboard to that channel and enable both MIDI inputs (Options > Audio/MIDI Settings)
- **Main keyboard** — channel 1 plays as before: A, B, A+B or SPLIT
- **Channels** — 2–9 or 11; the pads keep their channel: a profile whose pads sit on B CH's channel wins, B gets nothing there
- **Knobs** — the second keyboard's knobs work only where the profile's entry takes any channel; they move the layer you edit, not B
- **B CH set** — layer B always runs; set Off when no second keyboard is connected
- **Bend, mod** — the second keyboard's strips move layer B only
- **HOLD B** — holds the second keyboard's keys (Enter), with or without SPLIT; see KEYBOARD's help

**Other keyboards**

- **Generic (GM)** — CC 74 Cutoff, 71 Resonance, 73 Attack, 72 Release, 91 Reverb, 93 Chorus
- **Both pad banks** — notes 36-51 on channel 10 drum PERC from either bank; function pads on bank B exist only on the MiniLab 3
- **Drum pads** — notes on channel 10 play the PERC track whose NOTE they are (`"padMap": "note"`): a GM snare pad (38) plays the snare track

**Files**

- **Where** — one `.json` per controller in `%AppData%\JASS\Controllers`; edit `cc` and `param` there (MiniLab 3 knobs 1–7: `fallback`)
- **Updates** — a factory file you never edited updates itself with a new JASS; an edited one stays as it is; delete a file to get the factory version back on the next start
- **Keep your edits and get updates** — save your copy under another file name with another `"name"` inside; the factory file comes back and updates itself
- **`"takeover"`** — per control in the file: `"encoder"` for an endless knob, `"scale"` for a fader (the default), `"jump"` sets the position at once; an edited `MiniLab 3` file from before this version has none, so its knobs behave like faders until you delete it
- **Pads play the synth, bank B drums, or Shift + Pad does nothing?** — you edited your `MiniLab 3.json` or `Generic (GM).json`, so JASS does not update it: delete it to get the new entries; an edited `MiniLab 3.json` can also leave the pads unlit
