Eight percussion tracks on a step grid of up to 768 steps, played dry into the master bus. It runs as soon as the module is switched on — no key needed.

- **The grid** — **left click sets a step and sounds it**, right click clears one; dragging keeps going, so a row of hats is one gesture. Each row is named after the instrument it plays. Every fourth step is shaded; steps past LEN are dimmed and stay silent.
- **Arrows (above the names)** — the grid shows four tracks at a time: switch between 1-4 and 5-8. The hidden four keep playing.
- **Track name** — click it to select the track (and hear it); the selected track's name is highlighted. The bar left of the name is its AMP, the dot its PAN.
- **KIT** — the sample set the tracks fire from, its own and independent of the SAMPLER's.
- **KIT** lists the kits under their group - the folder of your Samples folder they lie in (`Samples\Drums`); see SAMPLER.
- **KIT** shows a name with **(missing)** when the preset's kit is not in your Samples folder: PERC stays silent and the preset keeps the name. Put the kit back, or pick another.
- **LANE** — which track the three knobs beside it edit. Turning it to a hidden track switches the grid to that half.
- **NOTE** — which instrument the selected track plays. The read-out names it (Kick, Snare, HH Closed).
- **AMP** — the selected track's balance against the others. **PAN** places it.
- **SYNC / RATE / LEN** — step length as a note division (or free), and how many steps before the pattern repeats. LEN 16 on 1/8 is two bars. SYNC changed under a running STEP SEQ figure: both start again on step 1 at the figure's next step.
- **VOL** — how loud the whole kit sits against the rest. Centre is the kit as recorded, right of centre boosts it (a drum kit is mastered with headroom, oscillators are not).
- **VELOCITY** — on: each step plays at the strength it was recorded with; off: every step at full level. A clicked step is always full.

**From the keyboard.** **Shift + click** or **double-click** a step: a ring marks it; the clicked track is selected, the hit stays as it is (Shift + click plays nothing, the double-click sounds the hit once). With COPY latched, both copy instead. The keys then write the grid:

- **Enter** — hit on, full, and sounds it; **Shift+Enter** — a soft hit (heard softer only with VELOCITY on); the ring moves on
- **Space** — hit off, the ring moves on; past LEN it jumps back to step 1
- **Backspace** — one step back, that hit off
- **← / →** — along the steps
- **↑ / ↓** — select the track above / below (the knobs below follow); only while the ring shows, otherwise they shift the octave
- **The ring sits on the selected track** — turning LANE or clicking a name moves it too
- **Esc** — ring off; so do PERC off / on, PERC hidden, LEN shortened to the ring's step, a preset, LOAD MIDI, ↺ and a touched STEP SEQ step
- The keys only arrive while KEYBOARD is on.

**Pads (MIDI controller, channel 10).** Notes 36-43 and 44-51 (pads 1-8, either bank; on the MiniLab 3 bank A only, bank B are function pads, see the controller help (**?** beside the controller selector, standalone)) play tracks 1-8; other notes on channel 10 are swallowed. The synth stays silent.

- **Other keyboards** (Generic profile) — a note plays the track whose NOTE it is: a GM snare pad (38) plays the snare track; notes no track has are swallowed.
- **Velocity** — how hard you hit is how loud the hit is.
- **Select** — in the standalone app a hit selects its track (LANE), the grid follows.
- **Roll** — press a held pad harder: the hit repeats at the step length, louder the harder you press; let go or ease off to stop.
- **When** — while PERC is on, also under STOP; with PERC off the pads are silent.
- **In a DAW** — notes on channel 10 play the pads.
- **Recording** — see REC below.

The drums are the clock: with PERC running, a STEP SEQ figure started from silence enters on the next start of the drum pattern instead of wherever you pressed the key.

PERC never passes through the filter or the effects — those live in the voices, and the beat is not one. A preset whose kit is still loading stays silent rather than play the wrong one.

**In a DAW** the pattern follows the host: it runs with the transport, its step is the song position, and STOP in the host stops it. Two JASS tracks stay in step with each other.

**REC (title bar, standalone).** Records the pads live into the running pattern — also pad B3 (PERC REC), or Shift + Pad 7 on the MiniLab with PERC marked.

- **Start** — the pattern runs (from step 1 if it stood); the grid is framed and shows REC.
- **Timing** — each hit lands on the nearest step; it sounds when you hit it, not twice.
- **Overdub** — every pass adds to the last; a hit only sets its own track's step. A new hit on a recorded step replaces its strength.
- **Rolls** — each repeat is written on its step, at the pressure's strength.
- **End** — REC again: recording stops, the pattern keeps running. STOP ends both.
- **Undo** — PERC's ↺ brings the grid back as loaded or last saved (every take since then goes).
- **Strength** — each hit's strength is stored, but heard only with VELOCITY on; then softer hits also show fainter.

**STOP / COPY / x2 (title bar).** **STOP** holds the pattern for editing: grid clicks still sound their hit, the playhead goes out; STOP again starts on step 1 (so does loading a preset), and a running STEP SEQ figure re-enters on that downbeat. **COPY** latches a copy mode: click a source step — the whole column, all eight tracks — then every further click stamps it onto that step. Right-click picks a new source; click COPY again to finish. **x2** appends the pattern behind itself and doubles LEN (up to 768): the same bar again, then vary the copy.

**LOAD MIDI / SAVE MIDI (title bar).** The beat as a drum MIDI file, for a DAW or a beat library. Only the grid travels; the kit and the rest of the sound stay. The dialogs open where you last loaded or saved, the first time in `%AppData%\JASS\MIDI`; **Shift + click** on the button opens there again, **Shift + Reset** of the module forgets the remembered folder.

- **LOAD** — replaces the grid, LEN and SYNC; PERC switches on and plays at once (in a DAW when the transport runs), at the current tempo. Nothing else stops.
- **Which notes** — each track takes the notes of its NOTE; with notes on channel 10 in the file, only those.
- **Skipped notes** — notes no track plays are skipped and named. To load them, set a track's NOTE to that drum and load again.
- **Grid** — a beat saved by JASS comes back at its own SYNC; other files get 1/16 or 1/8T (shuffle, triplets), whichever fits. A freely played file is refused: quantise it in the DAW first.
- **Length** — whole bars, from the file's first bar with a hit; over 768 steps the first bars that fit come in.
- **SAVE** — channel 10, each hit at its strength, at PERC's SYNC (Free saves as 1/16) and the current tempo, LEN long. An empty beat cannot be saved.
- **Undo** — PERC's ↺ brings back the grid as loaded with the preset.

**Pages (< 1/16 >, title bar).** The grid shows one page of 48 steps; **< / >** step through sixteen pages (the step numbers say where you are). The read-out says shown page / pages, and a dot marks the page that is playing. With **FOLLOW** latched the view flips with the beat; stepping a page by hand pauses FOLLOW — latch it again to jump back and resume. COPY works across pages: pick the source, flip the page, stamp.
