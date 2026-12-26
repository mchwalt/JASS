Knobs, faders and pads of a MIDI controller play JASS in the standalone app; in a DAW map knobs and faders there, notes on channel 10 still drum PERC. Written for the Arturia MiniLab 3; the MPK Mini IV and other keyboards: see the end.

- **Plug in any time** — a keyboard (MiniLab, MPK) can be connected while JASS runs: tick its port in Options > Audio/MIDI Settings

**Profile**

- **KEYS** (title bar, beside Options; right of it the connected keyboards and their layer) — one row per MIDI input: its profile and its layer; a new input gets the profile whose name matches (MiniLab 3, MPK Mini IV), otherwise Generic (GM)
- **Layer** — a following keyboard's controls move the layer you edit: A, B, or both in A+B; a keyboard set to Always A / B moves its own layer
- **Display** — DAW program, standalone: the marked module (and its bank); while you turn a knob or move a fader its name and value, with a bar for a knob or fader (a list or switch shows its text); back to the module 1.5 s later

**Knobs and main encoder**

- **Knobs 1–7** — the controls of the marked module, left to right: knobs, combos (turning steps through their items) and switches (a clear turn right is on, left is off); SET, BANK and KIT switch immediately; step cells are skipped
- **SET by knob** — a mapped piano set also switches MODE, STRETCH, REL, ENVELOPE and OUTPUT like a mouse pick, once the knob rests
- **BANK, SET** — knob 1 in WAVETABLE and SAMPLER; the other knobs follow one place right (WAVETABLE's last knob is on bank 2)
- **LEN** — on the MiniLab's endless knobs: a short turn is the next multiple of 8 (1, 8, 16 …), a fast turn skips further; hold Shift for single steps
- **Nothing marked** — knobs 1–7: Cutoff, Resonance, LFO 1 Rate, LFO 1 Depth, Chorus, Delay, Reverb; the same while the marked module is hidden in its own layer (a B module the view A merely hides stays marked); the marks are kept across a restart
- **Mark a module** — with the MiniLab 3 profile: click its title bar or one of its controls, or turn knob 8 right / left for the next / previous module; the marked module has a frame in its layer's colour (A cyan, B violet) and its controls carry the number of their knob; a greyed-out control has none and is not moved
- **Unmark** — click the marked module's title bar again (that layer's mark only); loading a preset or RESET unmarks both layers
- **Banks** — a module with more than 7 controls: hold Shift and turn knob 8 right / left for the next / previous bank; the title bar shows it, e.g. A 2/3; MOD MATRIX: one bank per slot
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

- **Function pads** — one function each: B1 STEP SEQ A REC, B2 STEP SEQ B REC, B3 PERC REC, B4 PERC STOP, B5 PERC PLAY; B6–B8 stay dark and do nothing
- **Lights, B1 / B2** — what the figure does: dark = off, dim white = stands, red = recording, blue = plays
- **Lights, B3–B5** — one is lit, the one PERC is in: B3 red = recording, B4 white = stopped, B5 blue = plays; PERC off: all three dark
- **STEP SEQ REC (B1 / B2)** — step recording from step 1 in that layer, the rest keeps playing; the view changes to that layer, a STEP SEQ that is hidden or off is shown and switched on
- **STEP SEQ REC again** — the recording ends and the figure plays on its last root (or the one you wrote against); a press while it plays stops it and records
- **Stopping a figure** — no pad does: Stop of a keyboard on Always A / B stops its layer's figure; any other Stop, and SPACE, stop both
- **PERC REC (B3)** — live recording, the pattern runs; a PERC that is hidden or off is shown and switched on; press again: the recording ends, PERC runs on
- **PERC STOP (B4)** — stops the pattern and ends a recording; a PERC that is off stays off
- **PERC PLAY (B5)** — the pattern plays from step 1; a PERC that is hidden or off is shown and switched on; a recording ends and PERC runs on; while it plays: nothing
- **PERC started while a figure runs** — the drums come in on the figure's next step, and the figure starts over there with them
- **Pad 5 with and without Shift** — bank B's pad 5 is PERC PLAY; Shift + Pad 5 is Stop for everything (below)
- **One recording at a time** — starting a recording elsewhere ends the running one: a STEP SEQ then stands stopped, PERC runs on; a click on a STEP SEQ step also starts step recording, so its pad turns red
- **Back on bank A** — the MiniLab returns to bank A after a program change (Shift + Pad 3); switch to bank B again (Shift + Pad 2), the colours are back within a second
- **Colours** — standalone only; closing JASS gives the pads their own colours back
- **No colours?** — another program (MIDI Control Center, a DAW) holds the MiniLab's output; close it, the pads light up within a few seconds

**Shift + pads**

- **Stop** — Shift + Pad 5: stops STEP SEQ (both layers) and PERC, like SPACE plus PERC's STOP; also ends a step recording and PERC's live recording
- **Play** — Shift + Pad 6: PERC starts on step 1, each STEP SEQ that is on starts again on its last root; a STEP SEQ that never had one waits for a key
- **Stop / Play, keyboard on Always A or B** — only that layer's STEP SEQ: Stop stops its figure and ends its step recording, Play starts it on its last root (a figure that never ran: on the note it was written against); the other layer and PERC run on
- **Drums with two keyboards on Always A / B** — no transport button reaches PERC then: use pads B4 / B5 (PERC STOP / PLAY) or PERC's STOP
- **Record, PERC marked (on this keyboard's layer)** — Shift + Pad 7: live recording from the pads (see PERC); press again to end it, PERC keeps running
- **Record, otherwise** — Shift + Pad 7: step recording in the STEP SEQ of the keyboard's layer (Always A / B, else the layer you edit; A+B: A); the view changes to that layer
- **Step recording** — starts on step 1 and stops the playback like Stop (keyboard on Always A or B: only that layer's figure, PERC runs on); press again or Stop to end it, Play to hear it (a first figure, keyboard not on Always A / B: play a key); a STEP SEQ that is hidden or off is shown and switched on (its ARPEGGIATOR goes off)
- **Tap** — Shift + Pad 8, DAW program only: tap a few times, TEMPO follows; after a 2 s pause tapping starts over
- **Back in at once** — a figure brought back by Play, STOP/PLAY or its pad while PERC runs comes in within one step, on the step the drums are on, not on its first; a figure started with a key begins on its first step, on the drums' next one
- **Programs** — Stop, Play and Record work in the ARTURIA and the DAW program, Tap in the DAW program only

**Several keyboards (KEYS)**

- **Set up once** — KEYS in the title bar: per input a profile (or No profile) and a layer; changes apply at once and are kept
- **Enable the main port** — in Options > Audio/MIDI Settings switch on each keyboard's main MIDI port, not its DAW or plug-in ports; MPK Mini IV: its MIDI port and its DAW port (see below)
- **Follows A / B / SPLIT** — the keyboard plays like the main keyboard
- **Always A / Always B** — its keys play that layer at any position, SPLIT or not, like a second manual; that layer then always runs
- **Bend, mod** — move only the layers that keyboard plays
- **Sustain pedal** — plugged into a keyboard, it holds that keyboard's notes and the arpeggio's until you lift it; after a panic or a preset load press it again; holds while up instead of down: invert its polarity on the keyboard — MiniLab 3 in the MIDI Control Center (Device Settings → Pedal → Polarity), MPK Mini IV in its global menu (Sust: Norm / Inv)
- **Knobs** — a keyboard set to a layer moves that layer, also the marked module's twin there; a module without twin (LAYERS, MASTER, PERC) is the same for every keyboard and moves itself
- **One mark per layer** — A and B each keep their own marked module; a keyboard's knobs, knob 8, Shift + knob 8, encoder press, Record and display use the mark of its layer (Always A / B, else the layer you edit; A+B: A)
- **Two frames** — view A+B shows both marks; view A or B shows the other layer's mark only while a keyboard with a profile is set to that layer; both on one module: two frames, A outside; the colour is the mark's layer, also on a B module in A+B
- **First switch** — a layer whose mark was never set takes the other layer's module the first time it is needed; after that each layer keeps its own
- **Click** — marks for the layer you edit (A+B: A); in A+B a click on a B module marks B while a keyboard with a profile is set to Always B; only its keyboard changes a B mark shown in view A
- **HOLD** — with a keyboard set to a layer HOLD has two sides: B left (Enter), A right (Shift+Enter); see KEYBOARD's help
- **Pads, transport, Shift** — pads and Tap from any keyboard act on the same PERC and STEP SEQ, Stop / Play / Record of a keyboard on Always A or B on its layer's STEP SEQ; Shift belongs to its keyboard (the MPK Mini IV's two ports share one)
- **No profile** — its channel-10 notes are keys, its knobs do nothing
- **Not connected** — the row stays greyed; Remove deletes it
- **Recognised by port name** — another USB socket can give the keyboard a new name and so a new row: set that one up and Remove the old one
- **More than 8 inputs** — the others follow A / B / SPLIT without profile and without sustain pedal

**Akai MPK Mini IV**

- **Setup** — in Audio/MIDI Settings switch on 'MPK mini IV MIDI Port' and 'MPK mini IV DAW Port'; leave the Plugin and Software Control ports off: they repeat pads and knobs
- **DAW mode** — while its DAW Port is on, JASS switches the MPK to DAW mode and keeps it there; it stays in DAW mode after you quit JASS
- **Only the MIDI Port on** — JASS leaves the mode alone and the knobs do not work or jump: switch on both ports
- **Akai's driver needed** — the ports must be named '… MIDI Port' / '… DAW Port' (Akai's Windows driver); without it (MIDIIN2 …) no display, no DAW mode, pads twice
- **KEYS** — both ports get the MPK Mini IV profile; set both rows to the same layer: the keys play the MIDI port's row, knobs and display follow the DAW port's; a row you had before keeps its profile: pick MPK Mini IV there once
- **Display** — the marked module of its layer and its bank; while you turn a knob the module, the knob's name and its value, back 1.5 s later; long text scrolls
- **Knobs 1–7** — the marked module, nothing marked: as on the MiniLab; endless, the value moves by as much as you turn
- **Knob 8** — as on the MiniLab: a short turn right / left marks the next / previous module, it stops at the last / first
- **Shift + knob 8** — the next / previous bank of the marked module; after the last comes the first
- **Pads** — bank A plays PERC's tracks 1–8; bank B pads 1–5: STEP SEQ A REC, STEP SEQ B REC, PERC REC, PERC STOP, PERC PLAY as on the MiniLab (no colours); the DAW Port's copies of the pads are ignored
- **Buttons** (DAW port) — SHIFT for Shift + knob 8; STOP/PLAY stops whatever runs (PERC switched on counts, also a recording), otherwise plays - with the DAW port's row on Always A or B it stops and plays that layer's STEP SEQ only; RECORD as Record above; TAP TEMPO: tap a few times, TEMPO follows; PLUS switches the marked module on or off
- **Edited MPK Mini IV.json** — one you edited before this version stays as it is (PLUGIN mode, no display): delete it to get the new one

**Other keyboards**

- **Generic (GM)** — CC 74 Cutoff, 71 Resonance, 73 Attack, 72 Release, 91 Reverb, 93 Chorus
- **Both pad banks** — notes 36-51 on channel 10 drum PERC from either bank; function pads on bank B exist only on the MiniLab 3 and the MPK Mini IV
- **Drum pads** — notes on channel 10 play the PERC track whose NOTE they are (`"padMap": "note"`): a GM snare pad (38) plays the snare track

**Files**

- **Where** — one `.json` per controller in `%AppData%\JASS\Controllers`; edit `cc` and `param` there (MiniLab 3 knobs 1–7: `fallback`)
- **Updates** — a factory file you never edited updates itself with a new JASS; an edited one stays as it is; delete a file to get the factory version back on the next start
- **Keep your edits and get updates** — save your copy under another file name with another `"name"` inside; the factory file comes back and updates itself
- **`"takeover"`** — per control in the file: `"encoder"` for an endless knob, `"scale"` for a fader (the default), `"jump"` sets the position at once (on an `@select` entry: steps, the knob's end marks the last / first module - no factory profile uses it), `"relative"` for a knob that sends steps (MPK Mini IV); an edited `MiniLab 3` file from before this version has none, so its knobs behave like faders until you delete it
- **Pads play the synth, bank B drums, or Shift + Pad does nothing?** — you edited your `MiniLab 3.json` or `Generic (GM).json`, so JASS does not update it: delete it to get the new entries; an edited `MiniLab 3.json` can also leave the pads unlit
- **Pads B4 / B5 do nothing?** — your edited profile is from before they existed: its three pads are REC pads now (B3 lit only while recording), PERC STOP / PLAY are missing; delete the file, or add `@percStop` / `@percPlay` on notes 47 / 48
