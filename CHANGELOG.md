# Changelog

All notable changes to JASS are documented here.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/).
JASS uses **CalVer** versioning: `YYYY.MM.MICRO` (e.g. `2026.07.0`), where `MICRO`
increments for additional releases within the same month. This is the app/release
version and is independent of the preset **`FormatVersion`** (an integer schema
contract — currently `12`; see [`docs/JASS_Preset_Format.md`](docs/JASS_Preset_Format.md)).

## [Unreleased]

### Added

- **SAMPLER holds a note: MODE Sustain, and the .sfz files libraries really write (Story 12.9).**
  MODE has a fifth entry, **Sustain**: the recording plays from its beginning, then its own loop
  repeats for as long as the key is down, and the note fades with REL. Picking a set that brings
  loops sets it; START and END are dimmed there. The reader now follows `#include`, takes `#define`
  in order, keeps `<global>` / `<master>` / `<group>` apart as three levels, and reads
  `loop_start` / `loop_end` / `loop_mode` (or the loop inside the WAV when the .sfz says nothing),
  `ampeg_attack` / `ampeg_vel2attack` and `transpose`. LOAD of a
  file that is not self-contained installs a resolved copy with its samples beside it.
  *Why:* a sampled instrument holds a tone by repeating a short stretch from the middle of a
  five-second recording - without it every brass, string and choir note simply ended. And the free
  orchestra libraries are written as small files that include others and point at a shared sample
  folder; JASS read such a file as 'no mappable samples', so each instrument had to be converted by
  a script first. *Why a MODE of its own:* 'One-Shot' means 'once', and 'Loop' already means
  something else - START..END repeated in step with the other notes. A holding sound under either
  name would have lied. Loop, Reverse and Rev-Loop play a set with loops exactly as before, PERC
  never loops, and a single file or a folder set never loops by itself.
  *Not played, and `JASS_Render --check-set` now says so per file:* the set's own filter (soft notes
  stay bright), vibrato / tremolo, controller blends, release and legato samples, alternating takes
  (the first always sounds), layers on one key (the first wins), the file's balance between its
  groups (`group_volume` - applying it would rebalance the installed drum kit, a decision for the ear). Notes a library marks to ring out to
  their end still stop at note-off with REL - that and the alternating takes are the next story.
  *For DAW users:* MODE now has five positions, so an automation lane drawn on MODE lands one
  position off for Reverse and Rev-Loop; presets and projects store the entry itself and load as before.

- **A long list is searched by typing.** A list of more than 12 entries (SAMPLER **SET**, PERC **KIT**,
  the MOD MATRIX sources ...) opens with a text line on top: letters narrow it to the entries that
  *contain* them, anywhere in the name; **Up / Down** and **Enter** pick; **Esc** clears the text and a
  second **Esc** closes without a change. The **MODULES** panel filters its rows the same way.
  *Why:* the sample library now holds up to 128 sets, and a menu of that length is a scroll hunt -
  the name is known, so it is typed. While the list is open the computer keys neither play notes nor
  switch layers or presets. The rule is the item count, not the module: short lists open as before.
  In the MODULES panel rows are dragged in the whole list only - the order of a narrowed list is not
  the rack's. The list opens with its rows full also when the last entry is the chosen one: it
  placed that entry in the top row before it knew its own height, so the last set of the library
  stood there alone and read like a filter that would not clear.

- **CHORUS has a TYPE: Chorus or Ensemble (Story 21.18).** The Ensemble is the effect of the string
  machines: three short delay lines, each moved by a slow and a fast sine, a third of a cycle apart;
  with two channels running the left plays lines 1 + 2 and the right lines 2 + 3. It was picked by
  ear from seven listening files before a line was written - a plain saw chord through it is the
  string sound, which is why strings need no module of their own. All notes of a layer move through
  ONE ensemble (the effect runs per voice, so the voices take the layer's phase at note-on): a chord
  swirls together instead of each note at its own point of the cycle.
  - **Each TYPE keeps its own RATE, DEPTH and MIX.** The two do not sound alike at the same
    settings - an Ensemble's settings can make a cruel Chorus - so picking a type puts the other
    one's three values away and brings back what the picked type had last (the factory setting the
    first time, and after a preset load). A pick by hand or controller only; a preset, a DAW's
    automation and RESET are snapshots. A preset stores the playing type's values.
  - **TYPE Chorus is bit for bit the chorus as it was**: every shipped and local preset renders
    sample-identical before and after (null test, 38 presets).
  - **The Ensemble is the default** for a new sound (RESET, INIT) - at the instrument it was judged
    classes better than the chorus. A preset or a DAW project from before TYPE existed says nothing
    about it and keeps playing the Chorus; saved again, it says so.
  - The Ensemble wants OUTPUT on Stereo-Pan; in Pseudo-Stereo one channel runs, the three lines are
    mono and STEREO makes the width. At full MIX it sits about 3 dB under the dry sound.
- **Demo preset String Machine (Story 21.18).** Two saws an octave apart through the Ensemble at
  full MIX, OUTPUT on Stereo-Pan - the sound the Ensemble was built for, ready to play chords on.
- **The sample library holds 128 entries, up from 32 (Story 12.8).** The cap dated from the time a
  set was one WAV. A library of 40 entries lost its last folders at start-up without a word - a
  piano among them - and a preset that named one of them played whatever its stored index pointed
  at. SAMPLER's SET and PERC's KIT follow the store's size. A full list is now noticed before a
  set is decoded, not after.
  - **SET and KIT are no longer offered for automation in a DAW.** A lane stored a list position,
    and which set sits at a position depends on the Samples folder that day; with the longer list
    an old lane would land on another set. Picking by hand, by controller and by preset is as it
    was, and a project still stores the choice - by name.

### Changed

- **SAMPLER is louder: a set is levelled when it is loaded, and AMP reaches 2 (Story 12.14).** One
  gain per set brings its loudest recording as played (the file's peak times the .sfz `volume=`)
  to -1 dBFS - only upwards, at most +40 dB, and one figure for the whole set, so the balance
  between keys and velocity layers stays the set's own. AMP's range is 0..2; 0.5 and every saved
  value mean what they meant. **Presets with a set that was below full level get louder** (the
  orchestral sets by about 5 dB, a quiet single recording by whatever it lacked).
  *Why:* measured through the instrument, an orchestral set at full AMP stood about 11 dB under ONE
  oscillator at its default AMP. Half of that was unused peak room, the rest is the material - a
  recorded section has some 13 dB between peak and average, a saw 5 - and only more gain than
  'full level' answers that. *The price:* above AMP 1 the loudest notes of a levelled set reach the
  voice's limit and distort; the help says so. PERC plays a kit as it is recorded (its beats keep
  their mix); GRAIN plays a set at the same level as SAMPLER, so the two stay in balance on one
  set; VOCODER levels its word by its own measure and is unchanged.
  RANDOM rolls AMP inside the old 0..1 - a random patch is not 6 dB louder for it.

- **CHORUS is one unit wider (W5) and TYPE is its first control**: with TYPE in front, a controller's
  knobs on CHORUS are TYPE, RATE, DEPTH, MIX - RATE, DEPTH and MIX moved from knobs 1-3 to 2-4.

- **SAMPLER SET and PERC KIT list the library by name, A to Z** (case ignored, numbers by their
  value). *Why:* the lists showed the order the sets were loaded in - loose files first, folders
  after, a set loaded later at the end - so a name had to be hunted for even in a list that can be
  typed into. Presets and DAW projects are untouched: they hold the set by name and by its place in
  the library, not by its row. A controller knob on SET or KIT now steps through the names in this
  order.

- **A list is by name (Story 7.11).** Every selection list shows its entries A to Z unless its
  order is its meaning. Newly by name: OSC **WAVE** (Sawtooth, Sine, Square, SuperSaw, Triangle),
  LFO **WAVE**, SAMPLER **MODE**, DISTORTION **TYPE**, CROSS MOD **MODE**, and in the MOD MATRIX
  **SRC** and **PARAM**. WAVETABLE **BANK** lists the shipped banks A to Z and under them the
  loaded ones A to Z. Unchanged: the series (every **SYNC**, CROSS MOD **RATIO**, FILTER
  **SLOPE**) and, by the maintainer's choice, STEREO **MODE**, FILTER **TYPE**, ARP **MODE**,
  NOISE **TYPE** and PHASER **TYPE**; a leading *Off* stays on top.
  *Why:* a name is looked for by its letters; a list in the order its entries were once written
  has to be read from top to bottom. The rule is the default - a new list that says nothing is
  sorted, a list whose order means something says so in its module's data.
  Only the row moves: presets, projects and the sound are untouched. A controller knob on one of
  these lists steps through it in the new order (OSC WAVE: Sawtooth first).
- **VOCODER: a recording shapes the layer's sound (Story 21.19, steps A and B).** A new module
  VOCODER (zone Processing, hidden by default, on both layers). **REC** in its title bar records a
  take from the microphone, 60 s at most, with time and level shown in the module; the take is
  saved as `Take 001`, `Take 002`, ... in `Samples\Vocoder` and is in the library at once - in
  VOCODER's **SET**, and in SAMPLER under the group *Vocoder* to play it on the keys.
  **SET** picks the word, and the layer speaks it on the notes played: the word is split into
  **BANDS** (8 / 16 / 24), each band's level sets the level of the same band of every voice, right
  after FORMANT. **SPEED** is the word's tempo (as in SAMPLER; the pitch stays the layer's),
  **SMOOTH** how fast a band falls, **LOOP** repeats the word under a held key,
  **MIX** blends against the layer's own sound. The word runs at its own speed whatever the key and
  starts with a key played while none is held (the pedal holds; ARP and STEP SEQ start it with
  their first note only); once it has ended, any key starts it again - a key that makes no sound
  reads as a key that hangs (maintainer at the instrument). The word is stored by name in presets
  and DAW projects, per layer.
  *Why:* the maintainer's picture of a vocoder starts at the microphone - record, and the voice is
  an instrument. *Why these figures:* four listening rounds with a real take. 16 bands with steep
  band-passes, followers of 5 / 40 ms and the word's hiss let through softly were 'the robot', on
  ONE held note; shifted formants, stepped levels and a reference track's colour were heard and
  not wanted, so the module has no knobs for them. *Why the word is 6 dB under the dry sound:* a
  voice is limited to +/- 1 after its effects and speech has peaks - at the level first planned one
  oscillator at its default AMP would have clipped. *Why RANDOM leaves VOCODER alone:* a word
  that is spoken once and then leaves the layer silent is not a random sound. LIVE (the microphone
  while one plays) is the next step. **Kept on trial:** the maintainer judges at the instrument
  whether the module stays.
  - The microphone is Windows' default recording device and is open only while REC is lit. JASS
    declares no audio input of its own: the app would hold the microphone open all the time, and
    the plug-in would show every host an instrument with an input.
  - Silence before the first sound is cut and the take is brought to -3 dB, so a key speaks at
    once and a laptop microphone does not give a set far quieter than the others.
  - Take numbers are never used twice, also after a take was deleted - the library stays loaded
    for the session and would answer a reused name with the old recording.
  - REC is in the JASS app only; in a DAW the module has no REC and the takes come from the same
    library.
- **The sample library has groups (Story 12.12).** A folder in the Samples folder is a group:
  `Samples\Brass\SSO Horns`, `Samples\FX\Dog_Bark.wav`. SAMPLER **SET** and PERC **KIT** list
  the sets without a group first, then each group under a heading, A to Z, its sets A to Z under
  it. A heading is not an entry: it cannot be picked, the keys and a controller knob step over it,
  and typing a group's name in the search list shows the whole group.
  *Why:* with 128 places one list from A to Z puts 'SSO Horns' beside 'SplendidPiano'; an
  instrument is looked for by its kind first. JASS brings no list of groups and moves nothing -
  the library is sorted in the file manager, the folder's name is the group's name.
  - **Set or group** is read from the folder alone: an .sfz inside, or at least two files that
    all end in a note NAME on different keys (`EP_C2.wav`), make it ONE instrument; any other
    folder is a group whose recordings are single samples. A numbered take (`Sequence_1.wav`) is
    not a key here.
  - **Presets are untouched:** a set is found by its name wherever it lies, also before the
    library scan has reached it.
  - **Two sets of one name:** the second is listed as 'Name (2)'. The number is a position -
    moving or deleting the first shifts it; renaming the folder is the way to pin a preset.
  - **The shipped sets are written once per installation** and then left alone, so a set moved
    into a group or deleted stays that way (they used to come back at every start). An
    installation that already has a library counts as seeded: nothing is written into it.
  - **LOAD / FOLDER** on something that already lies in the library loads it where it is instead
    of copying it into the root; FOLDER on a group says that a group is not an instrument.
- **MOD MATRIX: picking another MOD keeps the PARAM of the same name** when the new module has
  one (OSC 1 · FREQ to WAVETABLE · FREQ), else PARAM takes the module's first parameter. *Why:*
  the stored number used to stay; with PARAM by name that number would point at an unrelated row.
  A preset loads as it was saved - the rule acts on a pick only. A controller knob on MOD follows
  the rule too: it goes by the module and parameter the turn started from, however many modules
  the knob passes on its way.

### Fixed

- **PERC with KIT on '(no kit)' played the library's first entry.** The kit index was clamped into
  the list instead of meaning 'nothing' (found by the review of Story 12.8).
  A preset saved with '(no kit)' named that first entry as its kit, too, and loading it picked it;
  no name is written now.
- **RANDOM rolled SAMPLER's SET beyond the library.** SET and KIT range over the store's 128 places,
  and a roll past the loaded sets played the last one while the box showed another. RANDOM now rolls
  inside what is loaded.
- **A sample set that is not there is named, not replaced (Story 12.8).** A preset or DAW project
  that asks for a set which is not in the Samples folder (or was rejected, or found the list or the
  memory budget full) used to play the neighbour its stored index pointed at - and the next save
  wrote that neighbour's name into the patch. Now SET / KIT show the asked name with '(missing)',
  the SAMPLER (per layer) and PERC stay silent, and the patch keeps the name on disk, so it plays
  again once the set is back. A pick, RESET or another preset ends it. What the start-up scan of
  the library could not take is listed on stderr (JASS_Render).

## [2026.12.7] – 2026-12-28

### Added
- **A zone folds to its header (Story 7.8).** A click on a zone's title - it carries a small
  triangle now - folds the whole zone to its band, a second click opens it. Scrolling (7.7) makes
  every row reachable, but a player who works in two zones still rolled past the ones between
  every time, and hiding their modules is no answer: a hidden module is switched off. A folded
  zone keeps playing - no parameter, no layout and no preset changes; the band names how many
  modules it holds and keeps its enable, reset and info buttons.
  What the instrument ties to a module being on screen rests while its zone is folded: the
  controller's mark is not drawn and knob 8 walks past the zone, a STEP SEQ cursor ends. A module
  that newly appears in a folded zone opens it - made visible in MODULES, dragged in, switched on
  by a preset load, by RESET or by a Record pad - because 'on means visible' is the rack's first
  rule; a preset that brings nothing new leaves the folds alone. The fold changes the rack's
  height, never the window's scale.
  INPUT folds too, but only while a MIDI keyboard is connected (in a DAW always: the track is the
  keyboard) - otherwise nothing would be left to play on; without one its triangle is dimmed.
  Folding INPUT ends HOLD, as hiding KEYBOARD does. A keyboard that is unplugged opens INPUT.
  The folds are kept across restarts (Settings.json, the installation's - not in a preset or a
  DAW project); Reset layout and a zone's reset open them.
  Selftest-verified; whether the triangle is found without being told and a folded band reads
  as folded, not empty, is still to be judged at the instrument.

- **A double-click on MODULES hides every module that is switched off.** A preset load has always
  tidied the rack this way; after switching modules off by hand, or showing everything to look
  around, there was no way back but hiding them one by one in the panel. The same exemptions as on
  a load: MASTER BUS, KEYBOARD and the displays stay. Nothing sounds different - off is off - and
  MODULES brings any module back. The maintainer's choice over a button that folds idle zones: a
  zone in which only some modules play is tidied too, and unfolding modules that are off serves
  nobody. No button of its own, by the maintainer's word; the button's tooltip names the gesture.
  No panel opens for a double-click: a click on MODULES waits 0.3 s for a second one, so the
  panel now opens that much later than it did. A zone that is then empty in the view being
  looked at - its band stays because the other layer still has a module there, with that
  module's room - is folded to its band, so the rack and the window are as high as what is left.
  Selftest-verified (two clicks on the button); the feel of the 0.3 s is the maintainer's to judge.

### Changed
- **PERC's VEL switch is spelled out: VELOCITY.** The maintainer read the three letters right and
  still had to ask whether they meant it (2026-12-28) - a caption that needs confirming is too
  short. Nothing else changes: the parameter, presets and the controller keep their names.
- **One fixed scale: the rack no longer shrinks with what it shows (Story 7.9).** The window was
  scaled so that the rack fitted the display's height, from the height of every module that may
  appear: each module made visible shrank every knob and caption and the window's width with
  them, down to 0.667 on a 150 % display, and hiding modules blew it all up again. With every
  module shown the captions were hardly readable (maintainer, 2026-12-28) - and the mechanism has
  lost its reason since a rack taller than the screen scrolls (Story 7.7). The scale is now the
  installation's and depends on nothing the rack shows. Two buttons, `<<` and `>>` with the value between them - in the
  standalone's title bar, left of minimise and close (the maintainer's place, after a first try in
  the header row; a DAW has no title bar of ours, there they stay in the header) - step it through 0.6 - 0.7 - 0.8 - 0.9 - 1.0; it is applied at
  once and kept in Settings.json (`UiScale`). In the standalone the window is moved so that the
  clicked button stays under the pointer (the window grows from its top left; the button would
  run away with every step); in a DAW the host owns the window. Without a setting the start
  value keeps the physical size the same on every display, up to the design size: 0.8 at 150 %,
  1.0 at 100 % - a plain 0.8 would have been smaller on a 100 % display than the 0.975 physical
  once found to be the limit of readability. Once settled the scale stays when the window is
  dragged to another display; only a display too narrow for the window caps it.
  The price: a display gives less rack at a fixed scale - 1531 px at 0.8 on 2560 x 1392, where
  shrinking to the old floor gave 1857 - so racks in between scroll where they shrank. `<<` is the
  way out.
  With it: the window's floor goes from 1015 to 640 design px (1015 was the canvas of the first
  layout and left black room under a tidy rack; 640 is what the help panel needs); the MODULES
  panel's budget line sets the rack as shown against the display's room at the scale in force;
  and a Settings.json that does not parse is no longer replaced by a fresh one at the next write
  - one slip of a hand in that file used to cost every other setting, the keyboards among them.
  Selftest-verified; the size on the real screen, the window's place at start-up on a desk with
  displays of different scale, and the VST3 in a host are to be judged at the instrument.
- **A zone is as high as what it shows.** Every zone kept the room of the tallest of the views
  A, B and A+B (since 2026-11-19, so that switching the view never moved the window) and of
  every display unfolded (since 2026-12-27, so that a fold click never did). That room stood
  empty in the rack: with only ADSR shown in layer A, MODULATION was as high as layer B's MOD
  MATRIX, and GENERATORS carried a blank strip under its oscillators - seen by the maintainer
  after tidying the rack with the new double-click on MODULES, which could not help it. The
  zones are packed for the view and the displays as they are now, and the window is as high as
  the rack: it follows a display's fold and a switch of the view both ways. A first version let
  the window only grow for those and shrink on a layout change - that left black room under
  KEYBOARD after a display was folded again, which the maintainer judged worse than a window
  that moves with the click (2026-12-28, at the instrument). The zone headers below a zone now
  move when the view is switched. Selftest-verified.
- **A rack taller than the screen scrolls (Story 7.7).** The editor is scaled down to fit the
  display, but never below 1 : 1 in physical pixels - below that the rack stops being readable. A
  rack that needs more than that hung out of the screen at the bottom, and nothing brought the
  lowest rows back: with every module shown, VISUALIZATION and KEYBOARD were out of reach
  (maintainer at the instrument, 2026-12-28). The window now stops at the display's height and the
  rack rolls under the top row, which stays; a rack that fits looks and behaves as before.
  The wheel keeps its meaning over a knob - it turns the knob - and rolls the rack over everything
  that takes no wheel: free rack, a zone header, a title, a caption, a button, a combo. One gesture
  has one meaning: a roll that slides a knob under the pointer does not turn it, the wheel belongs
  to the rack for 350 ms after each roll, and to the knobs for as long after a knob was turned.
  The rack follows what the instrument brings on screen: a module just made visible in MODULES, a
  STEP SEQ or PERC whose Record pad was pressed, the controller's mark when knob 8 moves it. The bar
  lies in the window's right margin, so no module moves or shrinks when it appears. Deliberately
  not done by scaling further down and not by a stock viewport,
  which would have taken the Up / Down keys from the octave shift and PERC's ring.
  The MODULES panel's budget line says 'scrolls' where it said 'over budget - hide a module'.
  Two things change beside it: a rolling wheel no longer moves the controller's mark, and a
  disabled knob (MASTER locked in a DAW) no longer turns under the wheel.
  Selftest-verified (the selftest gives the editor a display and a wheel); the feel of the wheel
  on the real device and the look of the bar are still to be judged at the instrument.
- **Function pads have one function each (Story 22.26).** Bank B on the MiniLab 3 and the MPK Mini
  IV: pad 1 / 2 Record for STEP SEQ A / B, pad 3 Record for PERC, pad 4 PERC STOP/PLAY.
  Until now each of three pads stepped its module through a cycle - stopped, recording, playing,
  stopped - and a PERC that was off stayed off: its pad did nothing, while the STEP SEQ pads
  switch their module on since 15.12. Making PERC follow could not be answered inside a cycle: a
  PERC switched on by its pad would have to wake up stopped, playing or recording, and its recording
  is live - the pattern runs and every hit is written. With one function per pad the pad that was
  pressed says it. PERC's Record pad, and its STOP/PLAY pad, switch a PERC that is off on and bring
  a hidden one on screen. A Record pad toggles: a second press ends the recording and the module
  plays - the figure on its root, PERC runs on. STOP/PLAY is one button, as on the MPK Mini IV: it
  stops a pattern that runs (and ends a recording) and starts one that stands - two pads for that
  were one too many. It also closes a gap: with one keyboard per layer (Always A / B) no transport
  button reached the drums.
  The price: no pad stops a figure any more. A keyboard on Always A / B stops its layer's figure
  with its own Stop; a single keyboard that follows the view stops both figures and the drums with
  Stop, both figures with SPACE. PERC started while a figure runs comes in on the figure's next
  step, and the figure starts over there with it (the existing rule of PERC's STOP). Lights on the
  MiniLab: pads 1 / 2 show their figure's state as before; pad 3 is red while PERC records, pad 4
  blue while the pattern runs and dim white while it stands, both dark while PERC is off. A profile
  you edited keeps its three pads as Record pads and has no STOP/PLAY pad until you add
  `@percPlayStop` or delete the file. Standalone only, as all controller functions.
- **Every demo preset is saved in the current format.** Los Ninos came first (2026-12-26, with the
  remark that it was the last one still in format 10 - it was not: eleven others were, found on
  2026-12-27 when the selftest's own folder showed them being converted at the first start).
  Chaos Melody, DAF Beat, FX Motion, Grain Cloud, GrandPiano, Helikopter, Kopfkino, Matrix Demo,
  Matrix Demo 2, Matrix Showcase and Sampler Demo follow. Nothing sounds different: a render of
  each file before and after is bit-identical. The files now carry the fields added since (all at
  their defaults) and keep the rack layout they were saved with; Los Ninos opens in the A+B view.
  A fresh installation no longer converts and backs up half of its demos at the first start.

### Fixed
- **A local build no longer announces a version months old.** The release pipeline stamps the
  version into the builds it publishes and commits nothing back, so the default in CMakeLists
  stood at 2026.8.4 since August (and a stale cache entry made it 2026.10.1 on the maintainer's
  machine): the title line of a self-built JASS and the VST3 it installs told the host that
  number. A local build now takes the latest release tag at configure time; it names the release
  it is based on, being ahead of it. Seen when the SoundCraft rig listed JASS as 2026.10.1.
- **The computer's keys work while the screen keyboard is hidden or switched off.** Keys 1 / 2 / 3,
  Space and Up / Down reached the editor only through the focused screen keyboard; with KEYBOARD
  hidden in MODULES or switched off the window itself held the focus and they did nothing (only
  the F-keys, which are polled, went on working). Found while INPUT learned to fold: the editor
  now holds the key focus whenever the screen keyboard cannot. Note keys still need KEYBOARD
  switched on. Selftest-verified for the folded INPUT.
- **German dialog texts show their umlauts and quotation marks.** With the language set to DE,
  the title and question of DELETE read 'Preset lÃ¶schen' and the preset's name stood between
  garbled marks; the same in the boxes for a preset that cannot be loaded or deleted, a MIDI file
  that cannot be imported or exported, a preset outside the Presets folder and an F-key whose
  preset is gone - the English texts of two of them had a garbled dash. Seventeen texts were
  handed over as raw bytes and read as Latin-1; they are read as UTF-8 now, as every other text of
  the editor already was. Seen by the maintainer at the instrument (2026-12-28): the selftest
  answers these boxes in English and does not read their wording.
- **Unfolding a display no longer pushes the lowest row out of the window.** With a full rack,
  WAVE on an oscillator or CURVE on the envelope grew the rack by up to 75 px inside a window
  that kept its height, and the keyboard hung out at the bottom. The window now follows the
  rack: it grows when a display unfolds and comes back when it folds (see 'A zone is as high as
  what it shows' above; the first fix kept the room for every display unfolded inside each
  zone, which stood empty).
  Found by the selftest's layout check (Story 9.6).
- **LOAD MIDI / SAVE MIDI open in their own folder.** The four dialogs of STEP SEQ and PERC named
  no start folder and left the choice to Windows, which keeps one last-used folder per
  application: after a wavetable or a sample had been loaded, the MIDI dialog opened among the
  wavetables. Each module's pair now opens where that pair last loaded or saved a file, as the
  sample and wavetable dialogs do since 2026-10; the first time that is `%AppData%\JASS\MIDI`,
  the folder beside Presets, Samples and Wavetables (created when missing). STEP SEQ and
  PERC remember separately - figures and beats rarely share a folder.
- **The way back to a file dialog's default folder.** A dialog that reopens where it last picked
  had no way back: once the SAMPLER had loaded from `D:\Samples`, the Samples folder in AppData
  was a walk through the dialog every time. **Shift + click** on LOAD, FOLDER, LOAD WAV, LOAD MIDI
  or SAVE MIDI opens the dialog in its default folder once (the remembered folder stays until
  something is picked there), and **Shift + reset** of the module also forgets what its dialogs
  remembered. The instrument's RESET leaves the folders alone - it resets a sound, not a habit.
  The rule lives in the module frame, so every file button has it; the tooltips name it.
- **SAMPLER's FOLDER button shows its whole word.** It read 'FOLD..': SET, LOAD, FOLDER and nine
  controls shared twelve columns, and a button one slot wide could not hold six letters. The
  module is two columns wider (14); a smaller font was not an option - a rack that shrinks its
  lettering where it gets tight stops being readable at a glance. A saved layout keeps its order;
  the neighbour to the right of a SAMPLER moves on by two columns.
- **Words that were drawn squeezed or cut have their room (Story 9.6).** The selftest now measures
  every module frame in the views A, B and A+B, and its first run found what no acceptance list had
  asked for. What changed, each by the rule 'more room, never a smaller font':
  - **FOLDER and LOAD WAV are two cells wide.** At 14 columns SAMPLER's FOLDER was no longer cut,
    but still squeezed to four fifths of its width; WAVETABLE's LOAD WAV stood on two lines. A
    file button can now span two cells of its module, as a combo does. The other cells of the row
    give up a few pixels each; neither module is wider.
  - **Captions use the whole cell.** CUTOFF, GLOBAL (LFO 1-4), DETUNE, ROUND, VOICES and WIDTH
    (OSC 1-3) and STRETCH were squeezed by 2 to 8 px although their cell had the room: a caption
    kept 5 px of empty border left and right. The border is gone, for every module.
  - **BITCRUSH, PITCH ENV, WAVEFOLD, CHORUS, FORMANT, REVERB and ENVELOPE - ADSR are one column
    wider.** In A+B a module both layers use shows the A | B pair in its title bar, and at three
    columns that cut BITCRUSH, PITCH ENV and WAVEFOLD and squeezed the others; ENVELOPE - ADSR
    was squeezed in every view. A saved layout keeps its order; a row that was full may wrap.
  - **The A of the A | B pair** was two pixels narrower than the B (a slot that was too small by
    two) and drawn squeezed; both are 19 px now.
  Left as it is, on the check's allow-list with the reason: the combos MOD and SRC of MOD MATRIX,
  SRC of CROSS MOD and MODE of STEREO show a long chosen item squeezed or shortened in the box -
  the open list shows every item at full width, and wider modules were not worth the columns.

## [2026.12.6] – 2026-12-26

### Added
- **Demo preset Marimba.** A struck bar from three sines, one filter and no effects, the result of a
  listening round on the low-pass-gate idea: the envelope on the filter carries the body, but what
  made it a marimba was the mallet in front of it - a One-Shot LFO that opens the filter for about
  60 ms and lets a soft burst of pink noise through. Picked by ear from eight renders; the harder,
  whiter mallet was 'somewhat overdone'. It also shows what a One-Shot LFO is for beside the
  envelope: a second, fast contour. Loads from the list, on no F-key.
- **COMB FILTER: a comb filter tuned to the played note (Story 21.17).** A short feedback delay, one period
  of the note long, so any sound put through it rings at the pitch you play: NOISE becomes a blown
  tone, a sweep of TUNE gives a bass a bite the FILTER cannot make. KARPLUS has the same structure
  but only rings its own noise burst, and the Flanger does not follow the keys. A module of its own
  in front of FILTER, not a third FILTER type, because the two are wanted together. TUNE (semitones
  above the note), FB, DAMP and MIX, all MOD MATRIX targets; TUNE at full amount moves four octaves.
  It follows GLIDE, bend, PITCH ENV and an 'Alle OSC' FREQ modulation, because a tooth is only a few
  cents wide and would lose the harmonics otherwise - for the same reason its C4 is the 262 Hz of the
  FREQ knobs. QUANT snaps a TUNE row to a scale (S&H on noise plays a melody). Teeth on the harmonics
  of a saw make it up to 35 dB louder, teeth between them change nothing, so no fixed gain fits: an automatic make-up holds the level near the
  dry sound, only ever turns down, and leaves a ring that outlives its input alone. Hidden and off
  by default, no format change: older presets render bit for bit as before. RANDOM may switch it on,
  with FB and TUNE kept in a musical range.
- **Demo presets Comb Flute, Comb Bite Bass and Comb Slow Ride (Story 21.17).** The three sounds the
  module was built for, picked by ear before it existed: played noise, the falling bite and the slow
  sweep. Dry on purpose, no FILTER and no effects, so what you hear is the comb.

### Fixed
- **A figure started just after the drums' downbeat no longer waits a whole bar.** A figure entering
  while PERC runs waits for the pattern's next start, so both share the one. But a press aimed at the
  one always lands a little behind it - and from a controller it reaches the engine up to 70 ms after
  the finger - so the restart came a bar late, 'often, not always'. Now an entry up to 100 ms after
  the downbeat starts at once and its first step is shortened by what it came late: from the second
  step on the figure sits on the drums' grid exactly as if it had entered on the one. This is the
  entry of a figure started with a key; Play and the pads come back in at once (see Changed). Found
  at the acceptance of 22.25.
- **Help and README no longer say a MIDI keyboard must be on before JASS starts.** It can be plugged in
  at any time: tick its port in Options > Audio/MIDI Settings. The old advice was wrong (maintainer,
  2026-12-26).
- **PERC's beat and STEP SEQ's figures survive quitting the standalone.** After a regular quit the next
  start named the same preset and brought back every knob, but PERC and STEP SEQ were silent: the grid
  was empty, every step off, the latch root gone. The patterns are no parameters - the writer of the
  state file reaches them through the instance's hooks, and the destructor dropped those hooks before
  it wrote the file one last time. The save now comes first. The same hole made that last save write
  an untouched layer B in full, as if it were in use; a single-layer sound stays a single-layer state
  again. Presets were never affected, only the state the standalone keeps between two starts.
- **After a start, the figure is on the drums' beat.** A state with a running figure and a beat came back
  with the two a step apart - measured on the playheads, four starts of four, mostly one step, once half
  a one. While PERC's kit is still being read from the disk, PERC is silent, and its clock stood still:
  it said 'the bar starts now' for as long as the fetch took, the figure started at once, and the drums
  began their bar whenever the kit landed. The clock now runs on in silence while a kit is being
  fetched, so the figure enters on a bar that is really there. Loading the preset in the running app
  was never off - its kit is already in memory. This start came into use again with the fix above: a
  state without its latch root had no figure to start. Depending on where the bar is when the state
  is reloaded, the figure may wait up to one bar for the drums' downbeat, as after a preset load.
- **STEP SEQ's write ring ends when nobody sees it** (Story 15.10). With the ring in layer B's figure, a
  change of the view to layer A left it armed: SPACE, ENTER, the arrows and every played key kept going
  into a figure that was not on screen - SPACE switched a step off instead of plucking or stopping the
  pattern. The same after hiding the module while it was switched off, and Record or a pad of a keyboard
  could start writing in the layer that was not shown at all. PERC's ring has always ended when unseen;
  STEP SEQ never got the rule. Now a ring exists only in the STEP SEQ on screen: it ends with the view
  change or MODULES, Record for the other layer does nothing, and that layer's pad goes straight from
  stopped to playing - leaving the recording step out, or it could never start its figure.
- **The ring stays inside the figure.** Turning LEN below the ring ends writing (the ring on step 8 stays
  at LEN 8 and ends at LEN 7); before, the next key landed in a step that does not play and the ring
  jumped to step 1. A click on a step right of LEN sounds it and no longer moves the ring there - such a
  click also ended a running PERC recording for a ring that had nowhere to go.
- **GLIDE's help explains MODE.** The Mono / Poly switch has been on the module all along, but neither help
  file named it - and Mono is the default, so a chord played with GLIDE on collapsed to its last note
  without a word of explanation. Found while comparing JASS against another synth's manual.
- **STRING - KARPLUS: DAMP, STR and AMP show their modulation ring (Story 2.5).** The MOD MATRIX has
  routed all three for a long time, but only PAN showed a ring, so a modulated DAMP moved the sound
  and nothing on the knob. Found while checking every module against its own description: the
  description had the rings, the rack did not draw them. Nothing sounds different.

### Changed
- **A figure brought back by Play, STOP/PLAY or a function pad comes in at once.** It no longer waits
  for the drums' next downbeat: it enters on the step it would be on had it started on their last one,
  so it is back within one step and exactly on the grid. Stopping and starting a figure in quick
  succession felt like a latency of the button - it was that wait, up to a whole bar. Mute-like
  behaviour is what the gesture asks for; the price is that the figure does not begin with its first
  step. A figure started with a key (and a loaded preset) still begins on its first step, on the one,
  with the 100 ms grace. A figure longer than the drum pattern re-enters in its first bar.
- **Stop, Play and Record of a keyboard set to Always A or B act on that layer (Story 22.25).** With one
  keyboard per layer there was no way to stop or start one figure from the transport buttons: Stop
  stopped both figures and the drums, Play started everything, and Record stood the whole transport
  still. Now a keyboard pinned to a layer has that layer's STEP SEQ as its transport: Stop stops its
  figure and ends its step recording, Play starts it again - a figure that never ran plays on the
  note it was written against, as the function pad does - and Record stops only the figure it is
  about to write. The other layer and PERC run on. The MPK Mini IV's STOP/PLAY follows the row of its
  DAW port. A keyboard that follows the view keeps the old transport, so one keyboard alone loses
  nothing. The price: with both keyboards pinned no transport button reaches the drums - PERC is
  stopped and started by its function pad (bank B, pad 3) or its STOP button. Standalone only.
- **Record brings its STEP SEQ on screen (Story 15.12).** Since the write ring exists only in a STEP SEQ
  you can see, Record on a keyboard whose layer was not shown did nothing - correct, and in the way:
  the player at the keyboard pressed Record and could not see why nothing happened. Now the view
  follows the press. Record on a keyboard set to Always A or B, and the function pads of bank B,
  change the layer view to that layer (in the A+B view only STEP SEQ's own A | B) and start the
  recording; a STEP SEQ that is hidden or switched off is shown and switched on, which switches that
  layer's ARPEGGIATOR off. The pads have their full cycle again - record, play, stop - and the pad of
  a STEP SEQ that is off now starts it instead of doing nothing. The rule itself stands: no ring out
  of sight. Mind that the layer view is also what the computer keys play outside a Split, and that
  view and switches are saved with the state. Standalone only, as all controller functions.
- **STEP SEQ: a figure grows while you play it in (Story 15.11).** Until now the write ring jumped back
  to step 1 behind LEN, so a figure longer than LEN had to be planned: set LEN first, then play. Now
  the ring waits one step behind the red line after the last step, and the next note - or SPACE, or
  ENTER - makes the figure one step longer; LEN follows. It grows with the *next* note, not with the
  one that fills the last step: sixteen notes at LEN 16 are still a bar. ESC ends the writing and the
  figure is as long as what was played; a note too many is turned back at LEN. A held SPACE or ENTER
  stops at the end of the figure instead of running on. In the A+B view only the figure you write
  into grows. At LEN 768 the ring still goes back to step 1, and PERC's ring wraps at its LEN as
  before - a beat is a fixed bar, a figure is not. A click right of LEN still sets no ring.
- **F10 on a fresh install is `SuperSawDemo DUAL`.** The DUAL version is the wider and softer of the two
  SuperSaw demos - its twins drift against each other, where the first one's Pseudo-Stereo is a fixed
  comb - and the better first impression of the wave. `SuperSawDemo` still ships and loads from the
  list. An existing installation keeps its own F-key file; only a fresh one and RESET get the new key.
- **Demo presets SID Reminiscence, SID Reminiscence 3 and SuperSawDemo DUAL carry their sound on both
  layers.** They held layer A only, so a second keyboard set to Always B played an empty layer after
  loading one of them. Now layer B has the same sound and, in the two SID presets, a figure of its
  own (from C2 and from F2), so with one keyboard per layer both are playable at once. With a single
  keyboard nothing is added: the presets still load as Single. SID Reminiscence's figure on layer A
  now sits an octave higher (from C4), and SID Reminiscence 3 opens on the layer B view.
- **Every module is built from its own files - one rule, no exceptions (Story 2.5).** Nothing a
  player sees or hears changes. Until now twelve modules had their controls assembled by hand in the
  editor, where the rules of the module system did not reach them: a spec could say one size and the
  rack show another, and the selftest could not see those controls at all. Now a module declares
  everything itself (controls, order, rings, size, its greying rules, its own display), asks a generic
  host for what a declaration cannot hold, and every frame reaches the rack down one path. The
  selftest builds each module without the editor and compares it field for field with what the rack
  gets.
- **STEP SEQ and PERC follow - the editor assembles no module any more (Story 2.6).** Nothing a
  player sees or hears is meant to change. The two sequencers were the last modules built by hand,
  and the hardest: the write cursor, the writing ring, the pages and the step preview lived in the
  editor, so the modules could not be built or tested without it. That state now belongs to the
  modules (`StepSeqPort.h`, `PercPort.h`); the editor only routes keys, notes and its timer to
  them. The last reaches for a module by its name are gone as well: MASTER says itself that a DAW
  locks it, the SET and KIT lists say themselves that they follow the sample store, Space presses
  the PLUCK button the module registered. The selftest now checks the real STEP SEQ and PERC
  bodies, and the PR guard rejects a module assembled outside `Source/Modules/`.
  A code review of the move found no change in behaviour but eight seams no check held - each one
  line a later change could drop unnoticed (the SET / KIT lists following the store, the standalone's
  REC and HOLD, the rule that only one thing in the rack takes written notes, the DAW name `PERC
  AMP`). Each has its selftest now, seven of them proven by breaking the line once; Record, Stop and the function
  pads are checked on an editor without a window, and the guard also rejects a module reached by a
  literal id.

## [2026.12.5] – 2026-12-23

### Added
- **CROSS MOD has a third MODE, SYNC: hard sync (Story 21.16).** Every cycle of SRC restarts DEST, so
  the pitch is SRC's and DEST's FREQ becomes the timbre: swept by the envelope or an LFO it gives the
  screaming sync lead and the biting, C-64 style bass. No other block does that - FM and RingMod do
  not hold the pitch while the timbre moves. SRC is heard at its own AMP and PAN (0 = DEST alone),
  the WAVETABLE as SRC too; RATIO is greyed and ignored, because it ties SRC to DEST and a sweep
  would drag the pitch along. The restart falls on the exact time inside the sample, not on the
  sample grid. UNISON, DUAL and the SuperSaw on DEST are lined up by every restart - that is what
  hard sync does, so the movement has to come from the sweep or from SRC. Presets store the mode by
  label (`Mode = "SYNC"`), no format change; an older JASS does not know the label and plays its
  default, RingMod. A third MODE moves `mixMode`'s normalised values: a host automation lane that
  held FM points at SYNC now. RANDOM may roll it.
- **CROSS MOD has an HQ switch: SRC and DEST at 8 times the sample rate (Story 21.16).** The waves in
  JASS are raw, and what lies above half the sample rate folds back as roughness that differs from
  note to note - audible with high FM and with sync. Smoothing only the sync restarts was measured
  and dropped (1 dB at most: DEST's own jumps are just as raw). Eight-fold oversampling takes 18 to
  19 dB off that roughness in SYNC and FM, with the level and the pitch unchanged. It works in all
  three modes, covers SRC, DEST and their DUAL twins only while CROSS MOD is on, and delays the whole
  voice by 15 samples (0.3 ms) so OSC 3, SUB and the rest stay in step. Off by default: every older
  preset renders bit for bit as before, and the raw sound has its own charm. It costs CPU: 2 x 8
  voices of plain saws go from 16 to 27 % of real time on the maintainer's machine, UNISON 7 + DUAL +
  FB + ROUND on both from 23 to 46 % (one core). RANDOM leaves the switch alone and it has no
  automation lane - it is a quality setting. Per layer, saved with the preset (`Oversample`). The
  CROSS MOD module is one unit wider for it.
- **Demo preset SID Reminiscence: a C-64 style bass on hard sync (Story 21.16).** Two saws, SYNC, no
  filter and no effects - the bite is the sync alone. OSC 1 is the SRC at AMP 0 and only sets the
  pitch; OSC 2 falls about two octaves on every note, driven by two One-Shot LFOs of different speed.
  Two, because the envelope is linear and the sound the maintainer picked by ear falls fast first and
  slowly after: the envelope alone missed that curve by 0.28 octave (rms), the pair by 0.04. HQ is
  off - the raw edge belongs to the sound. The STEP SEQ carries the figure; the key played is its root.
- **Demo preset SID Reminiscence 2: the slow sync sweep (Story 21.16).** The same two saws, held
  instead of played as a figure: OSC 2 glides 2.5 octaves up and down in four seconds while the pitch
  stays. Two Triangle LFOs at 1 : 3 stand in for one sine, because a Sine LFO starts in the middle of
  its travel and the sweep has to start at the bottom on every note.
- **PERC kit SIDDrums: C-64 style drums.** Kick, snare, clap, rim, two hats, tom and crash, made the
  way C-64 players made them: one voice whose waveform and pitch jump every 20 ms, a noise burst and
  then a tone falling in hard steps. Computed from a model of the SID chip's oscillator, no
  recordings (`tools/synth_sid_kit.py`). Hats and crash run above the real chip's range on purpose:
  the corrected version was built, compared by ear and lost.
- **Demo preset SID Reminiscence 3: the sync bass with a C-64 beat.** The figure of SID Reminiscence
  over a two-bar pattern on the SIDDrums kit; the beat runs at once, A1 brings in the bass.
- **Rebuilding a sound step by step, the ear decides: `tools/match/rebuild.py` (Story 19.5b).** The
  blueprint (19.5a) showed that the parts of Warm Bite Bass can be read from the audio: untuned, one
  of its builds already sounded "very similar to the reference" (maintainer 2026-12-23). What was
  missing is the tuning - and the old search is the wrong tool for it, because it follows one score
  to one optimum. The score and the ear agreed on the best build, but the score ranked another
  praised build near the bottom. So it may pre-sort, not decide: a step searches at most four
  knobs per option, only of the blueprint lines it names, renders a spread of candidates and offers a few variants that
  really differ - the best of each open alternative (SUB or OSC 3 for the low sine), then the ones
  farthest apart - beside the current state and the reference. The maintainer names one, the next
  step starts there; `none` and `back` are possible at any time. The numbers are shuffled and what a
  variant is stands in a separate file, so nothing suggests an answer. A sound's must-have (the low
  sine) is guarded in every step by a limit on its measured level, and a variant that misses it can only be taken
  on purpose. Loudness is matched without the low sine: by plain RMS, a step that varies the sine
  would mostly make everything else louder or quieter. `state.json` alone reproduces the sound, every
  live command starts from INIT plus that file, and a step ends its session also after an error, so
  the player's sound always comes back. Python outside the app, no new dependency.
  The first live step (Warm Bite Bass, 2026-12-23) changed three things, because its five variants were
  "really hard to tell apart": (1) variants are now kept apart by an ear-weighted distance instead of
  the score's metric, which counted inaudible treble as much as the tone itself; (2) three variants
  instead of five, and files that play reference and variant in turn; (3) `step` and `audition` warn
  about every sounding module INIT leaves on and the sound does not set - OSC 2 and OSC 3 had been part
  of every build unnoticed.

## [2026.12.4] – 2026-12-22

### Added
- **GitHub runs the selftests on every push to `develop` and every pull request** (new workflow
  `ci.yml`, check `selftest`). Day-to-day work goes straight to `develop`, and until now nothing
  checked it before the release workflow built `main` - which only builds and runs no test. The
  same evening that fixed 2026.12.3 showed what slips through: release zips without the VST3 for
  weeks, and a selftest check that failed once on a random draw. The job builds `JASS_Render` on
  Windows (cold, no build cache: an incremental build on old objects can give a false result) and
  runs `JASS_Render --selftest` plus the three Python selftests; a failure turns the commit or PR
  red, lists the failed checks on the run page and sends GitHub's usual mail. It checks the logic,
  not the sound - that is still accepted by ear. Not covered: the Standalone / VST3 wrappers and
  the packaging, which the release workflow checks itself, and the null test (sound of the
  shipped presets) and the VST3 host clock test, which need presets or a host. `tools/match/requirements.txt` pins
  numpy and cma exactly, because the matcher's seeded optimiser checks can shift with new versions.
- **Pull requests from outside are checked against the project's written principles** (new
  workflow `pr-guard.yml`, check `guard`; rules in `docs/PRINCIPLES.md`). The repo is public, and
  a PR that wants to change something fundamental - the rack structure, the preset format, the
  module system, the scope - should be flagged with the reason before anyone spends an evening
  on it; until now those rules lived mostly in the maintainer's head, and a reviewer, human or
  machine, can only check what is written down. The check is mechanical, with no AI and no
  secrets: a fork PR that touches a fundamental file, has no Conventional Commits title, changes
  shipped files (`Source/`, `Resources/`, demo presets, samples, wavetables) without a CHANGELOG
  entry or a line `not user-visible` in its description, carries an AI attribution line, adds a
  popup menu, bumps the preset format without a gated migration, or adds a help page in one
  language only turns red with the rule id and the file. It is information, not a gate - no
  comment, no label, no auto-close, not a required check; the maintainer decides. Release PRs
  `develop` -> `main` skip it, because that work is already accepted. It runs the script from
  the target branch, never the PR's code; since a fork PR could still edit the workflow itself,
  the maintainer's local `/pr-check <n>` runs the same script from `develop` and adds a read of
  the diff plus an English reply draft, without posting anything. `CONTRIBUTING.md` and a new PR
  template point to the principles. A paid classifier (Claude Approvals) would fit the same
  yardstick later but is not used for now. The guard's own self-check runs in `ci.yml` with the
  other selftests.

- **Sustain pedal from the keyboards (Story 22.24).** A pedal plugged into the MiniLab 3 or the
  MPK Mini IV now holds the notes you let go of, as on a piano, until you lift it. CC 64 was
  struck because no pedal was on the desk; both keyboards in use now have a pedal jack, and the
  piano sets and chord pads miss it most. Since 22.20 the standalone filtered CC 64 out of the
  keyboards; it now travels with the keys on the keyboard's own internal channel, so each
  keyboard's pedal holds only that keyboard's notes - two keyboards on two layers do not hold
  each other's. The ARP keeps playing the pedalled keys until the lift (a new key after letting
  go replaces them, per keyboard and per SPLIT side), because a pedal that stops the arpeggio the
  moment the hand leaves would be useless with it; the STEP SEQ is untouched. HOLD and the pedal
  are independent: switching HOLD off or a new HOLD chord hands the old notes to the pedal, but
  when JASS ends HOLD to make room - a step preview, a figure starting, KEYBOARD off, an agent
  render - the chord is cut, pedal or not, so nothing rings under what comes next. Mono GLIDE
  stays mono: only the last note is held. Lifting the pedal no longer restarts a release that
  is already running (the old tail used to start over at full length). A panic, a preset load
  or a keyboard that goes (unplugged, profile or layer changed) puts the pedal up on both
  layers - press it again afterwards; a layer that starts later is told the pedal's state, so it
  neither misses a held pedal nor keeps a stale one. A ninth keyboard (beyond the 8 slots)
  gets no pedal: its CC 64 / 66 would hold every channel-1 note and nothing ended them when it
  went. Built for the standard polarity (pressed = 127); the MPK Mini IV can invert its own in
  its global menu (`Sust`). Checked by the selftest with injected CC 64 and a null test of the
  shipped presets (bit-identical); not yet at the instrument - no pedal is on the desk yet. In a
  DAW CC 64 on the track's channel already reached the engine; the panic, load and layer-B
  fixes apply there too.
- **CROSS MOD can take the WAVETABLE as its SRC (Story 21.14).** SRC lists `WAVETABLE` after
  OSC 1-3; DEST stays an oscillator. With CROSS MOD on, the wavetable is no longer heard dry -
  it drives DEST: in FM its AMP sets the depth by the same rule as an OSC modulator (no new
  knob), its FREQ the ratio, and POS (by hand, LFO or MOD MATRIX) moves the timbre while the
  note sounds; RingMod multiplies it with DEST (AMP 0 = DEST silent). Choosing it switches the
  WAVETABLE on, switching the WAVETABLE off switches CROSS MOD off - as with the OSCs. The story
  started as "the SAMPLER as a CROSS MOD source" (wave scraping): three offline listening rounds
  on drum loops, brass and bass found nothing usable - soft was inaudible, hard was harsh noise -
  and it turned out the maintainer had meant the wavetable all along. The difference is
  control: a sample brings its own rhythm, pitch and level that change with every file and key,
  while a wavetable is a pitched, key-tracked, peak-normalised cycle whose movement is a knob -
  a modulator you can play and that a preset reproduces. The SAMPLER idea is declined again.
  Presets store the choice by label (`SrcA = "WAVETABLE"`), no format change; an older JASS
  does not know the label and keeps SRC at its default OSC 1 - if the preset's DEST is OSC 1
  too, it plays plain additive with the wavetable heard dry. RANDOM may roll it, with a
  WAVETABLE AMP of at least 0.3 so a RingMod patch is not silent. A fourth SRC choice moves
  `mixSrcA`'s normalised values: a host automation lane, or anything else that sends SRC as a
  normalised value, points at different steps now (no shipped controller profile maps SRC). Checked
  by the selftest and a null test of the shipped presets, and accepted by ear at the instrument.
- **CROSS MOD has a RATIO: the SRC locked to DEST (Story 21.15).** `FREE, 1/2, 1 ... 8`; with a
  number the SRC runs at DEST's frequency times that number, and its own FREQ knob is greyed. It
  comes from the ear test of 21.14: an FM patch with the WAVETABLE at 7169 Hz sounded different on
  every note. The two pitches were not drifting apart - both FREQ knobs are key-tracked - but at a
  ratio of about 1:27 the FM reaches past half the sample rate and folds back differently on each
  key. At 262, 523 or 785 Hz every note was alike, only FREQ moves in whole Hz, so an exact ratio
  could not be dialled, was not readable as one, and was lost as soon as DEST's FREQ moved. RATIO
  gives all three. FREE stays the default and plays as before: crooked ratios for bells are made
  there, and so are the wild fold-back tones, on purpose. There is no automatic guard against
  fold-back: the usual bandwidth rule holds only for a sine on a sine, JASS's saws and squares
  alias a little either way. A sine on a sine at ratio 8 starts to fold around A5 with DEST at
  262 Hz and around A4 at 523 Hz; lower ratios reach higher.
  The SRC's own MOD MATRIX FREQ routing still acts, as a sweep of the ratio, and a vibrato on
  DEST's FREQ moves the SRC along with it. With OSC 1 as SRC the SUB keeps following OSC 1's
  greyed FREQ. RANDOM picks a number whenever CROSS MOD is on. RATIO is the last control in the
  module, so the controller numbers of MODE, SRC and DEST stay; the module is one column wider to
  keep `WAVETABLE` readable. Presets store it by label (`Ratio = "2"`), no format change - a
  preset without it loads as FREE. Hosts see two new stepped parameters (layer A and B); changing
  RATIO while a note sounds jumps the SRC's pitch. Checked by the selftest and null tests (the
  shipped presets, and a set of CROSS MOD patches at FREE), and accepted at the instrument.

### Fixed
- **The MCP bridge selftest knows the `voices` command.** It was added to the bridge with the
  2026-12-10 kit-change fix, but the selftest's command list was not, so the selftest had failed
  since then without anyone running it; the first local run for the new CI found it.
  The command list now lives in one file, `tools/mcp/channel_commands.txt`, and both selftests
  check it in CI - `JASS_Render --selftest` against the commands JASS registers, the Python
  selftest against the bridge's tools - so a command added on one side only fails CI instead
  of going missing quietly again. A command the bridge leaves out on purpose has to say so there.
- **The first PLUCK (SPACE) with HOLD off sounds.** With nothing playing, PLUCK switches HOLD on
  so its drone gives the string a voice - but the pluck ran before that voice existed, and the
  drone's own start skips the pluck by design, so the first press was silent and only the second
  one plucked (measured: peak 0 in the first 100 ms with STRING alone). The drone that a PLUCK
  starts now plucks the string itself. A drone started by the HOLD switch still does not.
- **Layer B's ModWheel rings show layer B's wheel.** Since a keyboard can be pinned to B
  (22.19 / 22.20) B has its own wheel, but the rings on B's knobs still moved with A's wheel -
  the sound was right, the display was not. Display only.
- **PERC stays on the figure's bar when its SYNC changes while it runs.** Turning PERC's SYNC
  (or a PERC LOAD that switches between 1/16 and 1/8T) under a running STEP SEQ figure kept the
  drums' step count from the old division, so their step 0 no longer fell on the figure's step 0
  until PERC was stopped and started again. A SYNC change now re-anchors the drums the way
  switching PERC on does: at the figure's next step both start again from step 0 together - the
  figure jumps back to its step 0 there too, as it does when PERC starts. Without a running
  figure nothing changes (there is no bar to rejoin), and in a DAW the host's position already
  keeps the drums on the bar.
- **Release zips no longer carry `JASS.exp` and `JASS.lib`** next to the VST3 binary - linker
  leftovers of the Windows build, not part of JASS.
- **The mouse wheel scrolls the help window.** A long help text showed a scrollbar, but the wheel
  only worked with the pointer on the narrow bar itself: over the text the turn passed through to
  the panel, which did nothing with it. It now scrolls anywhere on the window.

## [2026.12.3] – 2026-12-19

### Changed
- **DUAL shows a plain number, without "ct".** The value box read "15.0 ct"; every other knob
  shows its bare number (FREQ in Hz, ATTACK in seconds), and the lone unit looked out of place
  (maintainer 2026-12-19). The help now says what the number is: cents, a hundredth of a
  semitone each, 50 = a quarter tone.

### Fixed
- **The Windows download carries the VST3 plug-in again.** The release workflow looked for the
  VST3 folder with a plain search that, on the Windows build machine, found an empty Debug folder
  first; the Windows zips (at least since 2026.11.0) held only JASS.exe and a bare
  JASS.vst3/desktop.ini. It now takes the Release folder only and refuses to publish a zip whose
  plug-in bundle holds no binary. Linux was not affected.

## [2026.12.2] – 2026-12-18

### Added
- **Demo preset SuperSawDemo DUAL.** The SuperSawDemo made wide by OSC DUAL instead of
  Pseudo-Stereo: STEREO Stereo-Pan, OSC 1 DUAL 15 ct / WIDTH 0.8, OSC 2 DUAL 10 ct / WIDTH 0.9, the
  sine sub centred, OSC AMP raised to 0.797 so it plays as loud as the original (Stereo-Pan sets a
  centred source 3 dB lower). The maintainer kept it beside the original rather than replacing it
  (2026-12-18): at equal loudness it still sounds different - softer, because the twins drift
  against each other where Pseudo-Stereo's short delay is a fixed comb. Seeded into the Presets
  folder like every demo; no F key (all twelve are taken).
- **OSC DUAL + WIDTH: one oscillator as a detuned left / right pair (Story 21.2).** The width the
  maintainer liked best in the 2026-11-11 listening round - the UDO Super 6 / Super Gemini demos,
  measured there at an L/R correlation of 0.23-0.36 - cost two of the three oscillators until now:
  Light Pad puts OSC 1 hard left and OSC 2 hard right, 3 Hz apart, and UNISON does not spread
  across the sides. OSC 1-3 now have two more knobs. **DUAL** (0-50 cents) adds a second copy of
  the oscillator, half the value below and half above the played pitch - 20 cents at middle C is
  a 3 Hz beat, Light Pad's. **WIDTH** spreads the two copies around the oscillator's PAN, from both
  at PAN (0) to hard left / hard right (1). Both are MOD MATRIX targets per OSC and on Alle OSC, so
  a slow LFO makes the image breathe and a square or S&H LFO makes it jump. Measured on a saw at
  C4, DUAL 20: L/R correlation 0.00 at WIDTH 1, 0.71 at WIDTH 0.5, 1 at WIDTH 0, the level equal
  to the single oscillator. Decisions behind it (maintainer 2026-12-16): two knobs and no switch -
  DUAL 0 without a DUAL routing means no second copy is computed at all, so old presets render bit-identically (null
  test) and cost nothing extra; WIDTH acts only with DUAL, because two copies at the same pitch
  would comb-filter each note; DUAL works on every wave, the SuperSaw included (first greyed there,
  opened 2026-12-18 by the maintainer: a wide SuperSaw from DUAL + WIDTH in Stereo-Pan instead of
  Pseudo-Stereo's delay trick; the twin takes the first copy's seven random start phases, shifted,
  so its saws do not start in step); no automatic 'bass stays mono' rule - a split bass on layer B
  simply keeps WIDTH 0. Turning DUAL up from or back to 0 during a held note fades the pair in or
  out over 10 ms - level, placement and pitch offset together - instead of clicking. In Mono and
  Pseudo-Stereo the pair is summed (DUAL beats, WIDTH does nothing); in Binaural and Kunstkopf each
  copy gets its own 3D placement. With CROSS MOD a DUAL modulator is summed (it stays centred), a
  DUAL carrier is placed by its WIDTH; the summed modulator beats, so the FM index or ring depth
  swings at the DUAL rate. OSC modules grow by two knobs (W10 instead of W8): three OSCs
  now fill the GENERATORS row, the other generators wrap to the next one, and controller knob
  numbers in bank 2 shift (DUAL, WIDTH, AMP, PAN). CPU, measured once (selftest, not a guarded
  limit): DUAL on all three OSCs of 16 voices at unison 4 took 1.6 x the time without in
  Stereo-Pan (about half a core), 1.7 x in Kunstkopf - there that worst case came close to a full
  core. One thing moves for DAW users: the MOD MATRIX
  PARAM selector now has nine entries instead of seven, so an automation lane recorded on a slot's
  PARAM lands on a different entry; presets and saved DAW state keep their routings.
  Ear test (maintainer, 2026-12-18): Light Pad rebuilt with ONE dual oscillator (DUAL 19.7 ct =
  its 3 Hz beat, WIDTH 0.8 = its old pans of -0.8 / +0.8, AMP 0.64 so each copy keeps the old
  0.45) sounds very close to the two-oscillator original and was liked a touch better, so it
  replaced the original - OSC 2 is free again. In the app the CPU load stayed around 4 %. On
  speakers Kunstkopf sounds weaker than Stereo-Pan here; it is computed for headphones.

## [2026.12.0] – 2026-12-15

### Added
- **LOAD says when it loads into B, and what it left out (Story 21.13).** The maintainer loaded
  'DAF Beat' and 'Los Niños' with layer B alone selected and heard them play wrong: a load into B
  takes only the preset's sound, so the beat ran with the old pattern and tempo - and nothing on
  screen said the load had gone to B. Loading into B stays as it is (it is how a combination is
  built), but with B alone lit the button now reads **LOAD B** in B's violet with a tooltip, and
  after a load into B (LOAD, F-key / bank click, control channel) of a preset whose PERC beat
  (PERC on with a hit) or tempo (used by its beat, STEP SEQ or ARP, and different from the current
  one) was not taken, a one-line notice across the header's lower edge names what was left out and
  says to select A for the whole preset. It fades after about six seconds; a click, a new load or
  a focus change clears it. No dialog: the load itself did nothing wrong. The control channel's
  `preset.load` reply carries the same note as `info` (not an error).
- **One marked module per layer (Story 22.23).** With two keyboards on two layers (KEYS: the
  MiniLab following A, the MPK pinned to B) both moved the ONE mark: knob 8 on the MPK re-marked
  the module the MiniLab's knobs were working on, and back. Two keyboards on two layers now each
  keep their own mark - layer A and layer B have one marked module and bank each, and a keyboard's
  knobs 1-8, Shift + knob 8, encoder press (a pinned keyboard switches its layer's twin; a module without twin - LAYERS, MASTER, PERC - is the same for every keyboard and now moves for a pinned one too, where its knobs did nothing), Record
  (STEP SEQ of its layer; PERC only while PERC is that mark) and display use the mark of the layer
  it plays (its KEYS pin, else the focus; A+B: A). The frames are drawn in the layer colours
  (cyan A, violet B - in A+B both marks are on screen at once, so white could not tell them
  apart), two outlines with A outside when both sit on one module, the bank pill carries the
  letter ("A 2/3"); view A / B shows the other layer's mark only while a keyboard is pinned to
  it. A mark whose module is hidden is no longer dropped but kept inactive (knobs on their
  fallbacks until it is shown again); a layer's never-set mark takes the other's module the first
  time it is needed, so one keyboard switching focus keeps its module. `Settings.json` gains
  `MarkedModuleB`; a file without it seeds both marks from `MarkedModule`; a mark you unmarked is
  saved as `-` and stays unmarked after a restart. A keyboard pinned to a layer without a profile
  that marks modules (keys only) draws no mark and does not steer clicks. A mark stays active on a
  module the VIEW hides while its own layer shows it (FILTER hidden in A, the MPK on B's FILTER,
  view A: its display kept saying 'JASS / Knob 8: module'); hidden in its own layer it is inactive.
  The A / B buttons in LAYERS mark nothing (a double-click on A had marked LAYERS for both layers).
- **The marked module survives a restart.** After a restart nothing was marked, so the
  controller's knobs 1-7 fell back to their fixed mapping (Cutoff, Resonance, ...) and moved a
  FILTER that was hidden - turning a knob changed something nobody could see (maintainer at the
  MiniLab, 2026-12-14). The standalone now keeps the marked module, its layer and bank in
  `Settings.json` (`MarkedModule`) and marks it again once the rack is up and a keyboard whose
  profile follows modules is connected. A module hidden by then is restored inactive (marked again once shown); one you mark
  before the restore wins.
- **A factory controller profile for the Akai MPK Mini IV (Story 22.21).** Since 22.20 every
  keyboard has its own profile, but the MPK only got Generic (GM). Measured at the device (firmware
  1.41, re-checked under 1.43 with Akai's Windows driver), it is played in **PLUGIN mode**: its MIDI
  port then carries keys, wheels, pads and the eight knobs as absolute CCs, and its DAW port the
  buttons only. One profile, `MPK Mini IV`, matches every MPK port name (with or without Akai's
  driver; since 22.22 the display, the DAW mode and the pad drop need the driver's port names), so both ports get it. Mapped like the MiniLab 3 where the hardware allows: knobs 1-7 the
  marked module (nothing marked: Cutoff, Resonance, LFO 1 Rate / Depth, Chorus, Delay, Reverb), pads
  bank A PERC's tracks, bank B pads 1-3 STEP SEQ A / B and PERC; on the DAW port STOP/PLAY, RECORD,
  TAP TEMPO, SHIFT and PLUS (module on / off). DAW mode was not supported here - it moves the knobs
  to the DAW port as relative values and repeats the pads there; Story 22.22 below switches to it.
  - **Knob 8 steps the module, and its ends jump to the first / last** (`"takeover": "jump"` on an
    `@select` entry, new). The MPK's knobs are endless but in PLUGIN mode they send 0 / 127 only
    once at their ends and nothing while turned further, so the relative selector of the MiniLab
    runs dry with modules left over. Now a short turn (8 units) is one module, and reaching the end
    marks the last module, the start the first - from there it steps back, so every module stays in
    reach however many there are. With Shift it steps the marked module's bank, wrapping round past
    the last. First built as "the position picks": with 20 modules about 6 units each, and the
    knob's acceleration skipped one now and then; the bank by position depended on where the module
    pick had left the knob (both at the device, maintainer 2026-12-14). The MiniLab stays relative. An
    edited profile that already carried `"takeover": "jump"` on `@select` (ignored until now)
    changes behaviour with it.
  - **Shift shared by one device's inputs** (new top-level `"device"`): the MPK sends SHIFT on its
    DAW port but knob 8 on its MIDI port; ports whose profiles name the same device share Shift.
    Profiles without the key keep their own Shift; two MPKs connected at once share one. KEYS rows
    seen before this version keep their profile - pick MPK Mini IV once for each port.
  - **`@playStop`** (new target): the MPK has one STOP/PLAY button with one message per press. It
    stops while anything runs - PERC on and not stopped, a figure sounding, a recording armed (which
    it ends, as Stop does on the MiniLab) - and plays otherwise; Akai's own DAW scripts treat the
    button the same way.
- **The MPK Mini IV's display shows the knob and its value, as the MiniLab's does - so the MPK now
  runs in DAW mode (Story 22.22).** The maintainer wanted the MiniLab's display on the MPK too.
  Measured at the device (firmware 1.43, 2026-12-14, `tools/mpk_display_probe.py`): the display
  takes text from outside **only in DAW mode and only over its DAW Port** - in PLUGIN mode nothing
  shows on any port. DAW mode changes what arrives, so the 22.21 profile above is a DAW-mode one now:
  - **JASS switches the MPK to DAW mode itself** (Akai's `PluginDAWMode` SysEx, as their FL Studio
    script sends it) while its DAW Port is enabled, and switches it back if it reports PLUGIN (at
    most once a second). It stays in DAW mode after JASS exits (the maintainer's choice, as the
    MiniLab stays in its DAW program); closing only gives the screen back. With only the MIDI Port
    enabled nothing is sent - the help says to enable both.
  - **Knobs relative** (new `"takeover": "relative"`): in DAW mode the knobs send two's-complement
    steps on the DAW Port (1, 2, 3 right, 127, 126 left) with no ends - read as steps from the very
    first message. Knob 8 is a plain relative selector as on the MiniLab, but 8 units per module
    (stopping at the last / first), Shift + knob 8 steps the bank and wraps round; the jump select
    of 22.21 stays a profile option no factory profile uses.
  - **Pad copies dropped** (new `"padPort"`): DAW mode repeats every pad on the DAW Port; an input
    whose name lacks `MIDI Port` drops its pads while the MIDI Port is there, so a hit plays once.
  - **Display** (new `"display": "mpkmini4"`, `"displayPort"`): at rest the marked module and its
    bank; while a knob moves the module (its layer letter from the parameter turned - an MPK on
    Always B shows B), the knob's name and its value, back 1.5 s later. Long text scrolls on the
    device. MiniLab and MPK show their displays at the same time, from one view.
  - An `MPK Mini IV.json` edited before this version stays as it is: no `"display"`, so no mode
    switch and no feed. Not done: the MPK's button lights; a second MPK gets no display.
- **PERC's grid from the keyboard: a writing ring (Story 16.6).** PERC was mouse-only - STEP SEQ
  has had a ring the keys drive since 15.4 / 15.6 / 15.9, PERC had no keyboard path at all beyond
  recording the pads (maintainer 2026-12-14: "bei PERC haben wir gar keine Auswahl per Pfeiltasten
  bzw. Tastatur - alles ist Maus gesteuert"). **Shift + click** or a **double-click** on a step
  sets a ring there (the hit stays as it is, the lane is selected; Shift + click is silent, the
  double-click's first click sounds the hit once and the cell then gets back what it had); no new
  button, and a plain left / right click still sets / clears. The double-click came from the
  maintainer's first test - it is the gesture a hand tries first, while Shift + click stays for
  arming without a sound. While the ring shows: **ENTER** sets the hit at full strength
  and sounds it, **Shift + ENTER** a soft one (64 - heard and shown softer only with VEL on, so its
  preview plays as the step will), **SPACE** clears it; all three move the ring one step on, so a
  lane is typed in one pass, and past LEN the ring jumps back to step 1 - a beat is a loop, the
  second pass adds the hats or accents (maintainer test: ending there felt like a mistake). **BACKSPACE** steps back
  and clears, **← / →** move along the steps, **ESC** ends it. **↑ / ↓** move it to the lane above /
  below and select that lane (the knobs below follow, the grid switches to 1-4 / 5-8) - the one
  exception to the maintainer's rule that ↑ / ↓ shift the octave globally and always: only while
  PERC's ring shows, because a drum grid has a second axis. STEP SEQ's ring keeps ↑ / ↓ = octave,
  which writing notes across octaves needs. One ring in the rack: arming either ends the other.
  The ring also ends with PERC switched off or on, a preset load, LOAD MIDI, ↺, LEN falling to its
  step or a touched STEP SEQ step; REC and the ring coexist (both write the same cells). While it
  shows, the page stays with it (FOLLOW resumes after); hiding PERC ends it, so an unseen ring
  never takes the arrows, ENTER or SPACE.
- **PERC loads and saves its beat as a drum MIDI file: LOAD MIDI / SAVE MIDI (Story 16.5).** A
  beat lived only inside a preset: putting another beat under the same sound meant loading another
  preset (and losing the sound) or clicking the grid anew. STEP SEQ has had LOAD MIDI / SAVE MIDI
  since 15.8; PERC never had them, and the maintainer looked for them there (2026-12-13: "haben
  wir die vergessen?"). Now PERC's title bar carries the same two buttons, and the file is a plain
  drum MIDI file every DAW opens as a drum track - a beat library independent of the sound,
  measured drums (stem -> MIDI) loadable without an agent, two sequencers that work alike. Only
  the grid travels: LOAD replaces the cells (with their velocities), LEN and SYNC; the kit, the
  lanes' NOTE / AMP / PAN, VOL and the tempo stay - writing MASTER would retune every synced LFO,
  DELAY and STEP SEQ. Each lane takes the notes of its NOTE; a note no lane plays is skipped and
  named (lanes are never re-pointed, a kit without that drum would leave the lane silent with no
  clue why), and if a file has notes on channel 10, only those count - a song file would otherwise
  put the bass's note 36 on the kick lane. The grid is measured, not assumed: 1/16 or 1/8T,
  whichever the hits sit closer to (a tie goes to 1/16), so a shuffle lands on 1/8T instead of
  being straightened; free-time material is refused with the way out named. A beat saved by JASS
  names its SYNC in the file and comes back at it (the DAF beat at 1/8 first returned as 1/16 with
  LEN doubled and every other step empty, maintainer 2026-12-14). Step 1 is the file's
  downbeat (empty bars before the first hit are dropped), LEN runs to the end of the file in whole
  bars, and a file longer than 768 steps loads its first whole bars and says how many. LOAD swaps
  the beat under a playing sound: no voice is cut, a running PERC goes on at its position, PERC
  switches on, STOP is released, REC ends, and the beat plays at once (in a DAW when the host
  transport runs); ↺ brings back the preset's grid. SAVE writes channel 10, one step per hit at its
  stored velocity, ticks per step from PERC's SYNC (Free saves as 1/16), the base tempo (the
  host's in a DAW, MASTER standalone) and an end-of-track at LEN; a LEN that is not whole 4/4 bars
  gets a time signature that makes it one bar, so the loop keeps its length on the way back. An
  empty beat cannot be saved.
- **ENTER switches a step on while writing a STEP SEQ figure (Story 15.9).** While the ring
  shows, SPACE and BACKSPACE could switch a step off from the keyboard, but the only way back on
  was to play the note again, which overwrote the pitch the rest had kept; keeping that pitch, or
  setting an accent, took the mouse (maintainer 2026-12-14: "das wieder einschalten ohne Maus haben wir
  vergessen"). **ENTER** is SPACE's counterpart: the step plays again with its stored note,
  plain, and the ring moves on; **Shift + ENTER** does the same with the accent. Pitch and GATE
  are left alone, and the step sounds at its own length (accented ones hot), so a figure can be
  edited from the keyboard alone: ← / → to a step, then ENTER, Shift + ENTER, SPACE or a played
  note. While the ring shows, writing wins over HOLD - ENTER does not toggle HOLD then, also not
  when held past the figure's end; like every step preview, the sounding step ends a running
  HOLD. Works for both layers' figures and in a DAW, like SPACE's rest.
- **A sound's blueprint before any search: `tools/match/blueprint.py` (Story 19.5a).** Sound
  matching (19.4) searched knob values until a render scored close to a reference. That works
  when the answer lies inside the searched space, and failed on real sounds: Warm Bite Bass and
  the Light in transit chord came out "only remotely reminiscent" after two metric stages - the
  search built something from the wrong parts that fit a few numbers, and no metric repairs a
  wrong structure (maintainer 2026-12-14: not yet the right approach). So the order is turned
  round: first find out what the sound is made of. `blueprint.py measure` reads one held note of
  a reference - the WAV and the played note only, never a preset file, so a JASS preset as the
  reference really tests the method - and writes plain numbers: partials on a grid from the
  known note (k x f0 / 2, so a sine an octave below and its odd multiples show), the octave
  below and above, odd-partial energy (soft clipping), per-partial level tracks for beating and
  for a filter sweep (a resonance sweeping down peaks later at lower partials - the spectral
  centroid hid this under Warm Bite Bass's strong low sine), envelope, stereo combs (pseudo-stereo)
  and attack centroids. The agent turns them into a blueprint in JASS modules - each line with
  the measurements behind it and a confidence, whatever one note cannot decide written as open
  alternatives for the maintainer's ear, never guessed; `show` renders it readable, `check`
  refuses a malformed one (and `--live` checks every parameter and choice against the running
  app, read-only). `audition` renders the blueprint's default build and one build per
  alternative, loudness-matched, so the maintainer hears the blueprint before anything is tuned.
  Python outside the app, as for every AI tool; the reference audio stays local. This is the gate
  of the new approach - the step-by-step rebuild (19.5b) follows only if the structure can be read
  from the audio.
- **Sound matching hears the attack and the motion (Story 19.4, stage 2).** The first live runs
  (2026-12-13) showed that the metric found what is averaged over a clip - base tone, note
  length, envelope, stereo width - and missed what happens in a short time or as slow movement.
  On Warm Bite Bass (a JASS preset as the reference) the envelope came out almost exactly, but
  the filter slope and resonance did not: the attack was "completely off", the original "rings
  brighter at the start" (spectral centroid in the first 30 ms: 99 Hz in the match against
  190 Hz in the reference); only a hand-raised timbre weight found the bright attack ("clearly
  closer"). On the Light in transit chord the base tone matched, yet the result was "far too
  dull - you cannot hear the oscillators swinging at all": the beating of two detuned saws is
  invisible to an averaged spectrum. The score therefore gets three new parts - `timbreAttack`
  (how bright the first 150 ms of each note are: the spectral centroid, compared in semitones),
  `motion` (how much the held part swings, per half-octave band from 0.6 to 19 Hz, in dB) and
  `widthMotion` (whether the stereo image moves) - and the report a stage-1 subtotal (old totals
  stay comparable; the old parts are computed exactly as before), the attack's spectral centroid
  against the reference's and the strongest motion band of both. A new run.json key `hold`
  (`[start, end]` in seconds, note mode) sets the note window these parts use when the
  reference's note is released at another time than the stimulus'; `--help` lists every score
  part with its default weight. Runs that start from a single-layer preset now pin LAYERS (A LVL
  1, mode Single) before the first render, unless run.json fixes or searches them: such a load
  keeps the live LAYERS, and an A LVL fader at 0 had made a baseline silent. A two-layer preset
  is loaded as saved. Old run.json files run unchanged apart from that pin; their totals change
  with the new parts.
- **Sound matching: from a reference clip to a preset (Story 19.4).** Rebuilding a sound from a
  record (Light in transit, Der Mussolini, Los Niños) meant measuring it with audio-measure and
  then turning knobs by hand until it came close - the measuring was automated, the matching was
  not. `tools/match/jass_match.py` closes the loop outside the app, as decided for every AI tool
  (2026-12-04): it renders candidates through the control channel's `render`, compares each with
  the reference clip (log-mel timbre, RMS envelope, per-note articulation for a figure, width; both
  at the same rate and loudness, so level does not count) and lets CMA-ES move a small, named set
  of parameters - continuous knobs and discrete choices such as WAVE or SLOPE together, because a
  wrong waveform cannot be fixed with a filter knob. It starts from INIT like sound design from
  words (19.2), stops at a render budget, a plateau or Ctrl+C, and always writes a report (start
  and end values, score curve, renders) next to the best render; the best patch stays loaded for
  the maintainer's A/B, whose ear has the last word, and is saved only with `--save`. numpy and
  the `cma` package are allowed for `tools/match/` only (`python -m pip install cma`) - the one
  exception to the standard-library rule, since scoring hundreds of renders needs real spectra
  and a real optimiser. Reference audio never enters the repo; the tool refuses paths inside it.
  No change to the app.
- **A second keyboard plays layer B: B CH (Story 22.19).** Two keyboards on JASS played the same
  thing - every live key followed the A / B / A+B selection and SPLIT, whatever channel it came on;
  the maintainer wanted one keyboard for B and one for A, like two manuals (2026-12-10). The new
  header combo **B CH** (Off, 2-9, 11; standalone) names the second keyboard's MIDI channel: its
  notes always play layer B, every other channel keeps the old rule, so the main keyboard still
  plays A, B, A+B or SPLIT. Channel 1 is the main keyboard, 10 the pads, 12-16 are JASS's own -
  those are not offered; a profile whose pads sit on the chosen channel keeps them (pads leave
  the buffer first). B then always plays (renders and holds its shared-module claims). The second
  keyboard's bend and mod strip move B only; channel 1's move A, and B too while the selection
  or SPLIT has B playing from channel 1. HOLD B exists with B CH set even without SPLIT (Enter;
  Shift+Enter = HOLD A) and holds the second keyboard's keys (with SPLIT also the keys below the
  split; before any chord a C3 without SPLIT); a held key's note-off goes out on its own channel,
  and the same note held on both keyboards stays two keys (HOLD, FREQ display). B's STEP SEQ root
  and ARP chord take the second keyboard's keys; split LEARN ignores them, and STEP SEQ recording
  writes them only into B's figure. It is an installation setting (`LayerBChannel` in
  `Settings.json`), not a parameter: presets, the LiveState and a DAW project do not carry it,
  RESET and RANDOM leave it alone. In a DAW it is always off - the host routes its tracks itself.
  With B CH off nothing changes.
- **Three demo presets from words.** `Warm Bite Bass`, `Glass Wave Pad` and
  `Bite Saw Lead` came out of the first sound-from-words sessions (Story 19.2, 2026-12-09): each
  was designed through the control channel from a description, measured against the word table
  and accepted by ear, so they now ship as demos. `Bite Saw Lead` was then rebuilt on the new
  SLOPE 24 with DRIVE 0.5: the 12 dB version had to trade its bite against a bright sustain, the
  ladder gives a +12 dB brighter attack than sustain (12 dB: +5) at the same loudness, and the
  maintainer preferred it by ear. `Warm Bite Bass` moved to SLOPE 24 with DRIVE 0.3 as well (CUTOFF
  and the rest as accepted): a darker sustain under the same bite (+19 dB brighter attack than
  sustain, 12 dB: +17), accepted by ear.
- **FILTER SLOPE 24 dB and DRIVE (Story 21.1): dark and full, and bite when pushed.** The FILTER
  was one 12 dB/oct biquad. It could not be dark and full and still bite: in the Virus-lead ear
  test (2026-12-09) a fast filter sweep gave the bite but darkened the sustain, and the listening
  round through 40 hardware demos (2026-11-11) called virtual analog like JASS 'zu harmlos'. The
  Minimoog 1973 demo, measured the same day, fits a 4-pole filter and falls 21-22 dB/oct above
  its cutoff - more than any 12 dB filter behind a saw can reach (-18). Two new knobs: **SLOPE**
  (12 | 24) and **DRIVE**. SLOPE 24 turns the low-pass into a 4-pole ladder (Zavalishin's
  zero-delay topology, saturation in the feedback, a little bass kept at high resonance); measured
  on a C3 saw it falls about 28 dB/oct one to two octaves above the cutoff. At the top of RESO it
  self-oscillates - a sine at the cutoff, playable, held below 0 dBFS. The 24 dB high-pass is two
  cascaded biquads (the character lives in the low-pass). DRIVE saturates the signal into the
  filter in both slopes and follows its own level back, so a sweep changes the colour, not the
  loudness (within 2 dB on quiet to loud chords). FILTER › DRIVE is a new MOD MATRIX target, after
  CUTOFF and RESO. Old presets sound exactly as before (SLOPE 12 and DRIVE 0 take the old biquad
  unchanged; rig null test bit-identical). In the rack the order is TYPE, SLOPE, CUTOFF, RESO,
  DRIVE, TRACK (maintainer 2026-12-09), so the controller knobs move: CUTOFF 2 → 3, RESO 3 → 4,
  TRACK 4 → 6. Cost: 16 voices in Stereo-Pan with SLOPE 24 and DRIVE render about a third slower
  than with the plain biquad.
- **Two bass samples for the SAMPLER: `Bass_E2` and `Bass_120BPM`.** A bass recording sat in the
  repo as one 14.6 s phrase - too long to play from the keyboard and too varied to loop. It is now
  two files: `Bass_E2`, the cleanest held note of the phrase (1.25 s, natural decay), retuned by
  +18 cents so its attack measures E2 exactly and maps in tune; and `Bass_120BPM`, the phrase's
  riff (G#1 E2 D2 E2) cut to exactly two bars at 120 BPM so it loops on the beat. Both seed into
  `%AppData%\JASS\Samples` on first run like the other examples.
- **Sound from words: an agent designs a patch from a description (Story 19.2).** A sound was
  built knob by knob - a long evening per preset to turn 'warm, biting, dry bass' into some forty
  settings. Now Claude Code (or any MCP client) does the knob work through the control channel:
  it starts from INIT, reads the in-app help of every module it touches, sets the knobs, renders a
  few seconds, measures, and reports what it set and why; the maintainer's ear decides, and a
  sound is saved only under a name the maintainer approves. To make the words checkable, the MCP
  bridge's `measure` now also returns timbre numbers - spectral centroid, the share of energy
  above 3 kHz and below 150 Hz, the L/R correlation and the decay after the last note-off - and a
  new `help` tool serves the in-app help, so what a knob does has one source rather than a second
  sound-design document that drifts. The recipe and its word table live in a Claude Code skill
  outside the repo. JASS itself gains no AI code, no API key and no network access (maintainer
  decision 2026-12-04) and no C++ changed.
- **Patterns from a description: STEP SEQ figures and PERC beats (Story 19.3).** A figure or a
  beat was typed step by step or extracted from a song; there was no way to say 'a DAF-style bass
  figure in G minor, 2 bars' or 'four on the floor with an off-beat open hat' and get something to
  start from. An agent now writes them live through the control channel, renders and measures
  them, and saves on the maintainer's OK. The new helper `tools/patterns/jass_pattern.py` does the
  part a language model gets wrong: it turns readable steps (`G2 . Bb2~ C3/ D3>`) into the text
  form JASS already loads, checks every note against the key and every offset against the ±24
  window around the latch root - the Roboter medley once played D where C was written because an
  offset of -26 was clamped without a sound of complaint - maps a beat's instruments onto the
  loaded kit's lanes and names the lanes when the kit lacks one, and builds variations (bar copies,
  transposed or thinned bars, fills every n bars). Its output is exactly what JASS stores, so a
  saved and reloaded pattern reads back identical. Patterns are content: no C++ changed, the
  format is untouched, and the recipe lives in the same skill as sound from words.
- **SuperSaw on OSC 1-3 (Story 21.10).** The trance lead / pad of the Roland JP-8000 was out of
  reach: UNISON stacks evenly spread copies, which beat in a regular pattern instead of the
  JP-8000's shimmer. WAVE now offers **SuperSaw** - a centre saw and three detuned pairs at the
  JP-8000's measured, asymmetric offsets (Adam Szabo, 'How to Emulate the Super Saw', 2010), with
  random start phases per note and a high-pass at the played pitch, as in the original. DETUNE sets
  the spread along Szabo's curve; the new **MIX** knob (live only for SuperSaw) sets centre against
  sides, 0.75 = equal. VOICES is greyed: the SuperSaw is always seven saws. It stays mono like the
  JP-8000's oscillator - width comes from CHORUS or STEREO (maintainer 2026-12-04). A new wave and
  a new knob only: old presets sound as before. A demo preset, **SuperSawDemo** (F10 on a fresh
  install or after RESET), plays two SuperSaws an octave apart over a sine sub through Pseudo-Stereo.
- **ROUND on OSC 1-3 (Story 21.11): a softer, warmer wave per oscillator.** A soft, 'analog' saw
  was only reachable through the shared FILTER, which sits after CROSS MOD and treats every
  oscillator alike - one oscillator could not be soft while another stayed bright, and an FM /
  ring-mod modulator could not be softened before it modulates. The new **ROUND** knob, next to
  WAVE, rounds the corners of the oscillator's own wave (saw, square, triangle, SuperSaw) inside
  the oscillator, so CROSS MOD gets the softened signal. The rounding follows the played pitch:
  one setting sounds equally soft across the keyboard. Small values take off only the top
  harmonics; ROUND 1 is still a saw, rounded and warm - not a triangle; the fundamental keeps its
  level throughout (maintainer 2026-12-04). Greyed for Sine, which has no corners. ROUND is a
  MOD MATRIX target per oscillator and on 'Alle OSC', like FB. Appended knob, 0 = off: old presets
  sound exactly as before. In the rack it sits right after WAVE, and MIX moved in front of AMP ·
  PAN, which close every module (rack-wide rule). Controller knobs follow the display order: bank 1
  is WAVE .. MIX, and AMP and PAN now sit together on bank 2.
- **OSC 1-3 show their wave, in layer A and B (Story 21.12).** The OSC modules named their wave in a combo box but
  never showed it, so ROUND's rounded corners, FB's sine-to-saw morph and the SuperSaw's stack
  stayed invisible (maintainer 2026-12-04). A **WAVE** latch in the OSC header, like ADSR's CURVE,
  unfolds a second row with two periods of the wave. The picture is rendered by the same
  oscillator code that sounds, from the module's WAVE, ROUND, FB, VOICES, DETUNE and MIX, and it
  follows the live modulation the knob rings show (LFOs, CHAOS, mod wheel - not envelope or
  velocity, which need a sounding note), so an LFO on ROUND makes it breathe. It is a schematic,
  not a scope: normalised to the view (AMP is not shown), with fixed start phases for the
  SuperSaw and detuned unison stacks so the same knobs always give the same picture. It renders
  at a real sample rate and pitch, so ROUND and FB look as they sound. The modules start folded,
  at today's size, because six OSC frames (A and B) unfolded would cost a rack row each, and
  folded nothing is rendered. No sound change: the voice now takes its
  FB / ROUND / DETUNE / VOICES modulation scaling from the same helper the picture uses, with
  identical arithmetic.
- **The standalone can be driven from outside (control channel, Story 19.1 stage 1).** JASS
  answered only to mouse, keys and MIDI, so no script or agent could set up a sound in the
  standalone - the plug-in has a headless rig, the standalone had none. A file
  `%AppData%\JASS\control.json` with `{"port": 7788}` now opens a local line-JSON socket
  (127.0.0.1 only, off without the file; the title strip reads `JUCE [control :7788]`). It sets
  parameters, switches modules, loads and saves presets, writes STEP SEQ figures and PERC grids,
  plays notes and reads / writes the state, each through the path the UI takes. Clients connect
  per command, so a connection cannot guard the player's sound: commands that change it need a
  session - `session.begin` remembers the sound and pauses the LiveState, `session.end` brings it
  back. A browser's HTTP request is closed unanswered. Client: `tools/control/jass_ctl.py`;
  protocol in `docs/DEVELOPER_GUIDE.md` §7.4.
  Stage 2 lets the agent hear and see the result, so a sound check no longer needs the
  maintainer's ears and the standalone's sample-counted sequencer and PERC timing can be
  measured (no playhead, faster than real time - not the device callback's timing): `render`
  plays the running engine offline for up to 600 s, with timed notes, into a 32-bit float WAV
  (peaks above 0 dBFS stay measurable) and answers with peak and RMS; `window.capture` writes a
  PNG of the editor (the window must be open; no title bar, popups or tooltips). The render
  uses the live engine itself rather than a copy - a copy would not have the sequencer phase,
  the loaded samples or the player's state - so the speakers are silent while it runs (an 8 s
  render of DAF Beat takes about half a second), the meters show the render, and the engine
  plays on from where the render left it. Its notes move the latch and root like `note.on`, so
  like `note.on` it needs no session. Keys pressed on screen during a render go into it;
  hardware MIDI played meanwhile is lost (a key released then may hang - press it again or send
  `notes.off`). A render occupies the channel until it ends. It is refused while a sample set
  or kit is still loading, and an aborted render (quit, device change, write error) keeps the
  old file.
  Stage 3 puts an MCP server in front of the channel (`tools/mcp/jass_mcp.py`, registered in
  Claude Code with `claude mcp add --scope local jass -- python -I <repo>/tools/mcp/jass_mcp.py`): an
  agent had to shell out to `jass_ctl.py` once per command, and since every call was a new
  connection a played note stopped as soon as it started, and a rendered WAV still needed a
  separate analysis by hand. The bridge offers every command as a tool and keeps one
  connection open, so a note sounds until it is released; when JASS is restarted the next call
  reconnects once before sending and says so (a command is never sent twice), and when JASS
  is not running the call says how to switch the channel on - the bridge starts nothing itself. Its `measure` tool turns a render into
  numbers inside the session: level, RMS per beat, onsets and how far each lies from the 1/16
  grid, and an f0 estimate. Standard library only, like every tool in the repository.
  `tools/control/jass_play.py` plays a note, a chord or a short phrase by name (`C4 E4 G4:2`,
  `C3+E3+G3:4`, `--bpm`) to listen to a sound: with `jass_ctl.py` each call was its own
  connection, so a note stopped as soon as it started, and a phrase needed a script by hand.
  It wraps its own session around the phrase, so the player's sound is back afterwards.
- **The MiniLab 3's display shows what the knobs do.** Connected to JASS the MiniLab's screen
  showed nothing useful, so the player had to look at the computer to know which module was
  marked and what a knob was moving (maintainer 2026-11-29). In the DAW program JASS now writes
  two lines to it over the pad-light port: at rest the marked module with its layer and bank
  (`FILTER A`, `Bank 1/2`); while a knob or fader moves a parameter its caption and value as the
  rack shows them, with a text bar for a knob (`1.20 kHz  ######--`), back to the module 1.5 s
  after the last move. Text only: firmware 1.20 ignores every knob / fader graphic screen we
  tried, so a bar of characters stands in for them. Closing JASS blanks the screen and hands it
  back to the device; the ARTURIA program gets nothing (Story 22.13).
- **The controller has its own help page.** Everything about the MiniLab 3 - profiles, knobs and
  main encoder, faders, both pad banks, Shift + pads, other keyboards, the profile files - had
  grown story by story into some 40 lines at the end of KEYBOARD's help, where nobody looks for a
  controller (maintainer 2026-11-29: "haben wir eigentlich schon eine Hilfe für die
  Kontroller?"). It now has a page of its own, ordered by the device's controls, opened by a
  small **?** beside the controller selector in the header (standalone, like the selector).
  KEYBOARD's help keeps one line pointing there; the content was moved, regrouped by control and
  brought up to date, in EN and DE (Story 22.11).
- **Factory controller profiles update themselves.** The factory files were copied to
  `%AppData%\JASS\Controllers` only when missing, so every change to `MiniLab 3.json` (pads,
  transport, function pads) reached the player only after he deleted his copy by hand - the
  maintainer hit it with each story, every user would. At startup a shipped profile now replaces
  its AppData copy when that copy is still exactly a factory version: one this JASS wrote (noted
  in a small `.factory` file beside the profiles) or any version shipped before. Line endings do
  not count, so a copy saved with CRLF is still unedited; neither do a leading BOM or a trailing
  newline. A copy you edited is never touched - delete it to get the new entries, or keep your
  edits and still get updates by saving your copy under another file name with another `"name"`
  inside: the factory file then comes back and updates itself. A profile you added yourself is
  never looked at; once JASS has recorded a version, an older factory layout you put back on
  purpose is kept too. Standalone only - DAW instances leave the folder alone. No dialog, no
  backup copies (Story 22.12).
- **The MiniLab's pad bank B runs the sequencers, and its pads light up with their state.**
  Recording and playing a figure from the MiniLab needed Shift + transport pads acting on the
  marked module, and the device showed nothing of what JASS was doing. The maintainer wanted pads
  as function buttons whose colour tells the state ("Pad 1 einmal drücken: Aufnahmestart STEP SEQ
  A; nochmal: Aufnahme Stopp und Abspielstart", Story 22.7). Pad bank A keeps drumming PERC;
  bank B are function pads: **B1** STEP SEQ A, **B2** STEP SEQ B, **B3** PERC, B4-B8 free.
  - **Each press moves on from the module's actual state** - also when the mouse, the keys or
    Shift + pads changed it: stopped → recording → playing → stopped. A STEP SEQ pad step-records
    its layer from step 1 while the other layer and PERC keep running; the next press plays the
    figure on its last root (or, if it never had one, on the root the keys were written
    against, so it plays what was entered); the next one stops that layer only. The PERC pad
    starts live recording (Story 22.10), then ends it with the pattern running, then sets STOP. A
    module that is switched off stays dark and its pad does nothing. One recording at a time, as
    before.
  - **Colours:** dark = off or unassigned, dim white = stopped, red = recording, blue = playing
    (chosen at the device: all four are easy to tell apart). They follow the state within a
    tenth of a second, are painted again when the MiniLab changes its program (JASS asks the
    device its program about once a second, because its own report on returning to the DAW
    program does not always come - the pads stayed white without it), and closing JASS
    gives the pads their own colours back. This is the first MIDI JASS sends: the MiniLab's DAW
    SysEx (from the Bitwig and Ableton scripts - Arturia does not document it), standalone
    only. Without the MiniLab's output port - missing, or held by another program such as MIDI
    Control Center or a DAW - everything works, nothing is lit; JASS tries the port again every
    few seconds, so closing the other program is enough.
  - **Profiles:** the new `"pads"` and `"padLeds"` fields in `MiniLab 3.json`. A profile that
    declares function pads plays PERC from bank A only. An AppData copy of `MiniLab 3.json` you
    edited keeps bank B drumming until you delete it (an unedited one updates itself, see above).
    The Generic (GM) profile and the DAW are unchanged: there both banks still drum.
- **PERC records the pads live.** Since the pads play PERC, nothing they played stayed: a beat
  could only be entered by clicking the grid (maintainer 2026-11-28: "es wird kein PERC
  recorded"). Step recording as the STEP SEQ has it does not suit drums - most drum steps are
  empty, and the cursor would need a rest for each of them - so PERC records the way drum
  machines do (TR-8S, MPC, Elektron, BeatStep Pro): the pattern loops, you drum along, every hit
  lands on the nearest step, and each pass adds to the last (Story 22.10).
  - **Starting it:** the new **REC** latch in PERC's title bar, or Shift + Pad 7 (Record) on the
    MiniLab while PERC is the marked module. A standing pattern starts on step 1; REC again ends
    the recording and PERC keeps running; STOP (or Shift + Pad 5) ends both. Record now acts on
    the marked module only: PERC marked records PERC, STEP SEQ marked step-records that layer,
    any other module or none marked step-records the layer you edit, as before - never both at
    once. Stop ends a live recording too, and so does a preset load.
  - **Quantisation:** a hit in the first half of a step lands on it, in the second half on the
    next (wrapping at LEN). It sounds when you hit it and is not played again on its step in that
    pass. A held roll is recorded too, each repeat on its step at the pressure's strength.
  - **Overdub:** a hit sets only its own track's step; other tracks and earlier passes stay; a new
    hit on a recorded step replaces its strength. PERC's ↺ undoes the recording by bringing the
    grid back as loaded or last saved - every take since then goes, not just the last one.
  - **Velocity and VEL:** each step now stores the strength it was hit with (grid clicks and every
    existing pattern are full strength). The strength is heard only with the new **VEL** switch on
    (then a softer step is also drawn fainter); it defaults to off, so every preset and pattern
    sounds exactly as before. Presets write a lane's strengths (`"Vel"`, two hex digits per step) only
    when the lane holds a softer hit, so older files and patterns without one are unchanged.
  - **Standalone only,** like every controller path; in a DAW there is no REC button. Grid
    clicks with PERC stopped work exactly as before.
- **The pads play the drums.** The MiniLab 3's pads send notes on MIDI channel 10, and JASS
  played them as synth notes like keys - PERC's drums could only come from its own sequencer,
  never by hand (maintainer 2026-11-28, Story 22.3). Notes on the controller profile's new
  `"drumChannel"` (both factory profiles: 10, the GM drum channel) now never reach the synth:
  notes 36-43 and 44-51 (pads 1-8, either bank) fire PERC tracks 1-8 by position, so whatever a
  track is set to play, its pad plays it; other notes on that channel are swallowed. They play
  while PERC is switched on - also under its STOP latch, so you can play over a held pattern -
  and with PERC off they play nothing. Several hits in one audio block all sound, closed hats
  still choke open ones. (Recording them into the grid came with Story 22.10, above.)
  - **Velocity:** how hard you hit sets how loud the hit is; the sequencer keeps firing at full
    level. The drum's sample stays the same, only quieter. In the standalone app a hit selects
    its track, as on an MPC or Elektron, so NOTE, AMP and PAN are then the pad's.
  - **Roll:** pressing a held pad harder rolls it - from a pressure of 20 of 127 until release or
    below 10 (the gap keeps it from fluttering at the edge). The hit repeats at PERC's step
    length, on its steps while the pattern runs (none closer than half a step to the last hit, so
    no flam), counted from the roll's start while it stands; the harder the press, the louder
    each repeat. A first guess of 40 needed a very hard press on the MiniLab 3, so the
    thresholds were halved at the instrument.
  - **Other keyboards map by sound:** the Generic (GM) profile carries the new `"padMap": "note"` -
    a note fires the track whose NOTE it is, so a GM drum pad's snare (38) plays the snare track
    and not track 3 as the MiniLab's position rule would make it. Another keyboard's pads should
    play PERC much like the MiniLab's (maintainer 2026-11-28). The lane is taken at the hit, so a
    NOTE turned while a pad is held still lets its release end the roll. In a DAW the pads map by
    position, as on the MiniLab.
  - **In a DAW, channel 10 changes meaning:** there is no profile there, so channel 10 is assumed.
    An existing project whose track sends channel-10 notes to JASS now hears PERC's drums (or
    nothing, with PERC off) instead of the synth.
  - **Old profiles:** a `MiniLab 3.json` or `Generic (GM).json` in AppData that you edited is
    not overwritten and has no drum channel - its pads keep playing the synth until you delete the
    file (an unedited one updates itself).
  - **AD-15:** PERC's rule now reads 'driven by a sequencer or the pads, never by the keyboard' -
    the pads are a drum controller, not a second keyboard.
- **LEN in eights, and BANK / SET / KIT from a hardware knob.** Three gaps found at the MiniLab 3
  (maintainer 2026-11-28, Story 22.9):
  - **LEN** (STEP SEQ and PERC, up to 768 steps) moved by single steps under a knob, while the
    mouse moves it in eights. On an endless knob (`"takeover": "encoder"`, the MiniLab's knobs) a
    turn now does what the mouse wheel does: every few units of turn (four CC units) go to the next
    or previous multiple of eight (1, 8, 16, 24 ... and back down to 1), so a fast turn skips
    further; with Shift held the same turn moves it by one. One multiple per CC unit was tried
    first and was too sensitive at the MiniLab (maintainer 2026-11-28). Faders and `scale` / `jump` controls move LEN as before, and other
    knobs ignore Shift as before.
  - **WAVETABLE BANK, SAMPLER SET and PERC KIT** are reachable from the knobs again and switch
    immediately. Story 22.5 had left them out because 'each step loads one' - that was wrong: the
    three lists hold only what is already in memory, so stepping through them loads nothing from
    disk, and the sound needs no delay. They step through their lists like the MOD MATRIX's
    combos, "(no kit)" included. A SET picked by knob does what a mouse pick does - for a mapped
    piano set MODE goes to One-Shot, STRETCH off, REL goes to 2.16 s if it was 0, and the ENVELOPE
    / OUTPUT switches follow as before - but only once the knob rests on a set (about 0.3 s): a
    sweep past a piano must not leave a loop set in One-Shot. A KIT picked by hand (mouse or knob)
    ends a preset's kit that is still being fetched, so it cannot land on top later and PERC does
    not stay muted.
  - **BANK and SET are now knob 1** in WAVETABLE and SAMPLER, so the other knobs of those modules
    move one place right; WAVETABLE's last knob moves to bank 2.
  - **PERC's knob banks** follow the row as it is drawn: bank 1 is KIT LANE NOTE AMP PAN SYNC
    RATE, bank 2 LEN VOL.
- **PERC has eight tracks.** Four tracks left half of a pad bank unused - the MiniLab 3 has eight
  pads per bank, and PERC should be able to take all of them (maintainer 2026-11-28, Story 16.4).
  The new tracks 5-8 start on clap, side stick, low tom and crash (GM 39, 37, 45, 49; a kit without
  them plays its nearest key). Eight tracks with a NOTE / AMP / PAN each would have been 24 knobs,
  so the module shows one NOTE / AMP / PAN group for the selected track and a **LANE** knob that
  selects it; a click on a track's name selects it too and plays it once. The module keeps its
  size and row height: the grid shows four tracks at a time, and two arrows above the names switch
  between 1-4 and 5-8 - turning LANE to a track of the hidden half switches with it, and the hidden
  tracks keep playing. Each shown track carries its AMP as a small bar and its PAN as a dot beside
  its name, so the balance stays visible without 24 knobs. The knob row reads KIT, LANE NOTE AMP
  PAN, SYNC RATE LEN, VOL: the kit's overall level, captioned AMP until now, is called VOL, so the
  row no longer has two AMP knobs (maintainer 2026-11-28). COPY copies the column of all eight
  tracks, x2 doubles all eight. The per-track settings stay parameters of their own (presets, DAW
  state and automation keep working, no format change): a preset with four tracks loads with
  tracks 5-8 at their defaults and empty, and sounds as before. On a MiniLab the first bank of PERC
  knobs is KIT LANE NOTE AMP PAN SYNC RATE, LEN and VOL are on bank 2 (Story 22.9).
  LANE is where you look, not part of the sound: a
  preset neither stores nor changes it, selecting a track does not mark the preset modified, and a
  DAW offers no automation lane for it.
  Playing and selecting tracks from the pads: see 'The pads play the drums' (Story 22.3).
- **Transport and tap tempo from the MiniLab 3's pads.** STEP SEQ and PERC could only be started
  and stopped with the mouse or SPACE, and the MiniLab's transport pads did nothing (maintainer
  2026-11-28). Shift + Pad 5 stops everything - every latched figure, as SPACE does, plus PERC's
  STOP latch - and Shift + Pad 6 starts it again: PERC on step 1, and every STEP SEQ that is
  switched on on the root it had when it was stopped or switched off (or the one its preset
  brought), entering on the drums' downbeat like any figure started from silence. Play acts on both layers whatever the A | B focus,
  because the transport is one hand on the whole instrument; it never switches a module on, and a
  STEP SEQ that never had a root waits for a key as before. Shift + Pad 7 starts step recording
  (Story 15.4) on step 1 of the edited layer's STEP SEQ (A+B: A) if that STEP SEQ is on, and
  stops everything as Stop does - a figure that keeps playing while its steps are written is hard
  to follow (maintainer at the MiniLab); a second press or Stop ends it, Play starts it again.
  Shift + Pad 8 is tap tempo - the MiniLab sends it only in its DAW program: the average of the
  last taps sets MASTER TEMPO in whole BPM, a pause of 2 s starts a new count. The taps are
  timed on the audio thread, because the 30 Hz poll alone would put up to 33 ms of error on each.
  Loop (Shift + Pad 4) stays unassigned, ARP is not driven (it plays held keys). The new profile
  targets are `@stop`, `@play`, `@record` and `@tap`; standalone only - in a DAW the host owns
  transport and tempo. PERC's STOP button now shows the latch whoever set it. An edited
  `MiniLab 3.json` in AppData is not overwritten: delete it to get the pad entries (Story 22.6).
- **Pitch bend and mod wheel.** The pitch strip bends the notes, the mod strip is a new MOD
  MATRIX source. The hardware strips reach JASS in the standalone app only: a DAW does not pass
  pitch bend or CC 1 on to JASS (the VST3 build keeps `JUCE_VST3_EMULATE_MIDI_CC_WITH_PARAMETERS=0`,
  which would otherwise add some 2080 host parameters). Until now JASS ignored both strips: only
  GLIDE and SLIDE moved a pitch, and nothing the left hand did reached the sound (maintainer
  2026-11-27, Story 22.2).
  - **Pitch bend** bends every pitched source of a layer - OSC 1-3, WAVETABLE, SUB, GRAIN and
    the SAMPLER (its playback rate; in STRETCH its pitch). It is kept per layer in the engine
    instead of per MIDI channel, so notes the ARP and the STEP SEQ play bend like held ones. The
    movement is smoothed inside the voice, so the strip does not step, and a note started while
    the strip is held starts bent.
  - **Pitch wheel and mod wheel on screen**, left of the keys in the KEYBOARD module, as on a
    hardware synth. With the strip working but nothing on screen showing it, a bend could only
    be heard, never seen (maintainer 2026-11-28). The wheels follow the hardware strips and can
    be dragged with the mouse - the pitch wheel springs back on release, the mod wheel stays;
    whichever moved last wins. The mouse is no MIDI, so the on-screen wheels also work in a DAW,
    and a wheel drag is never recorded into the STEP SEQ. A drag leaves the computer keys playing.
  - **BEND A / BEND B** in KEYBOARD, beside the wheels, set the range per layer: 0-24 semitones,
    default 2. In LAYER and SPLIT, A and B may bend by different amounts on purpose, so each
    knob moves only its own layer - also with A+B focused, where other knobs move both. The
    range first sat in GLIDE, which is hidden by default and has nothing else to do with bend;
    the maintainer chose one knob per layer in KEYBOARD over a new module. The parameter itself
    stayed in GLIDE's layered spec (only its knob moved), so presets, layer presets and RANDOM
    are untouched: a preset's `Glide.BendRange` is what BEND A shows. KEYBOARD's reset now resets
    BEND A / BEND B; GLIDE's no longer does.
  - **Mod Wheel** (MIDI CC 1) is a ninth MOD MATRIX source rather than a fixed vibrato: the
    player routes it to what the patch needs. It is global like Chaos, needs no module switched
    on, and also drives the master-bus targets (a source that worked on some targets only would
    need explaining). A preset load leaves it where the strip stands.
  - **Not bent:** PERC, the HOLD drone and the step preview (they audition the patch as it
    is), and KARPLUS, whose pitch is fixed the moment the string is plucked.
  - **RANDOM** never picks Mod Wheel as a source - a random patch must not depend on where the
    strip happens to be - and keeps each layer's BEND range, which is how you play, not sound
    design.
  - **A value that stands without its hardware** can be cleared: MIDI CC 121 (Reset All
    Controllers) recentres the bend and zeroes the wheel, and a change of the enabled MIDI
    inputs recentres the bend - a device unplugged mid-bend never sends its release.
  - **Known limitations:** a bent SAMPLER note in LOOP mode is pulled back to the shared loop
    clock at each pass; KARPLUS is not bent; filter keytracking follows the played key, not the
    bend.
  - No format change: BEND is an appended parameter (a preset without it reads 2), the source
    list grew at its end, and with the strip at rest every preset renders bit-identically (24
    of 24). Covered by `JASS_Render --selftest` with a frequency estimator; the feel at the
    MiniLab 3 is the maintainer's to confirm.
- **Controller profiles - hardware knobs and faders move JASS.** JASS ignored every MIDI
  controller message, so a MiniLab 3's knobs did nothing and the sound could only be shaped with
  the mouse (maintainer 2026-11-24). A profile is an editable JSON file in
  `%AppData%\JASS\Controllers` that maps CC numbers to parameters - configuration as a file, not
  code. `MiniLab 3`: knobs 1-7 follow the marked module (next entry) and, with nothing marked,
  move FILTER Cutoff / Resonance, LFO 1 Rate / Depth in the panel order, CHORUS, DELAY, REVERB;
  the four faders move what belongs to no single module - MASTER
  VOL, TEMPO, LAYERS A LVL and B LVL, a two-channel mixer for Dual / Split - whatever layer is
  being edited; Shift + main encoder sets TEMPO in 1 BPM steps, because a fader's travel over
  40-250 BPM is too coarse to hit a tempo (the encoder sends one message per click, and every
  message counts as one BPM - turned fast the MiniLab sends accelerated steps, which a fine
  control must not follow; Shift and encoder numbers of both programs measured at the device,
  2026-11-27). The first layout had ADSR on the
  faders and GLIDE on knob 8; the click test (2026-11-24) showed that a fixed set of knobs has to
  be hand-matched to the rack and fits no patch type well, so knob 8 now picks the module the
  knobs follow and ADSR is reached through its own module. For that the file format gained
  special targets: `param` may be `@module:1`..`7` (the n-th control of the selected module)
  with an optional `fallback` parameter, `@select`, `@shift` or `@tempoFine`. The DAW program's
  CCs (86-117 / 14-31, from Arturia's manual and the Bitwig and Live scripts) map to the same
  controls, so the knobs work whichever program the
  MiniLab is in. No control jumps to its own position on first touch (soft takeover, below).
  `Generic (GM)` uses the GM2 sound
  controller numbers most synths use (74 cutoff, 71 resonance, 73 attack, 72 release, 91 reverb,
  93 chorus), so a keyboard behind the UM-ONE does something sensible too. Both are copied in when
  missing: an edited file is never overwritten, a deleted one comes back (an unedited one updates
  itself, Story 22.12). The
  profile is picked from the MIDI input name, or by hand in the new header combo (remembered, not
  part of presets). A control moves the layer you edit - A, B, or both in A+B - unless its entry
  pins `"layer"`. Standalone only: in a DAW the host maps controllers itself, reading them as well
  would move a parameter twice. The audio thread only records values; a message-thread timer
  applies them (Stories 22.1 and 22.5).
- **The controller's knobs follow the marked module.** A fixed knob layout fits no patch type:
  in a GRAIN or SAMPLER patch half the MiniLab's knobs moved modules that were off, and the order
  had to be hand-matched to the rack (maintainer 2026-11-24, after the 22.1 click test). Now a
  module is marked - by a click on its title bar, by touching one of its controls, its power
  switch or its reset, or by turning knob 8 through the modules on screen (top to bottom, left to
  right) - and knobs 1-7 move its controls left to right. The order is derived from the rack as
  it is drawn, not written per module, so every module is reachable and a new one needs nothing.
  Knobs, combos (stepped through over the knob's travel) and switches (a clear turn right is on,
  left is off) count;
  spacers, displays, buttons and the step cells of STEP SEQ / PERC do not, nor do the three
  combos that load samples when stepped (SAMPLER SET, WAVETABLE BANK, PERC KIT) - a knob
  sweeping through them would load every set on the way. The other list combos (the MOD
  MATRIX's MOD and PARAM) are stepped through their own lists, in the order shown. A module
  with more than seven controls has banks, called a bank because 'page' already means the step
  pages: with Shift held, turning knob 8 right is the next bank, left the previous one. At
  first the knob's position picked the bank - but that position was left by picking the module,
  so the first nudge under Shift jumped to whatever bank it named (click test, 2026-11-28); now
  nothing moves until the knob does, and never further than the neighbouring bank per step. A
  module built from equal slots (the MOD MATRIX) has one bank per slot instead of sevens that
  cut through the slots, and in every bank the knobs start at knob 1. Each control
  under a knob carries that knob's number (1-7) in its corner: after a bank change the bank
  alone did not say which seven controls the knobs now reach (click test, 2026-11-27).
  A control that is greyed out because it does not apply right now (RATE while SYNC is on a
  note value, STEREO's WIDTH outside Pseudo-Stereo) keeps its knob but is not moved and shows
  no number - at first the knobs turned those too, which changed values nobody could see acting
  (click test, 2026-11-27); the other numbers stay where they are. The mark is a white frame,
  and the
  bank stands in the title bar ('2/3'; since 22.23 in the layer colours, pill 'A 2/3') - a fixed mark, no tooltip. One rule decides what happens
  when the rack changes: the module stays marked as long as it is still on screen, on whichever
  layer's frame is now shown (a switch between A, B and A+B, or the A | B switch of a module in
  A+B - the knobs then move that frame's values), and the mark is dropped only when the module is
  gone. The A | B switch and the help icon do not mark a module: one swaps the frame, the other
  opens a text. A second click on the marked module's title bar unmarks it - there was no way
  back to the fixed knobs short of loading a preset; a click on one of its controls keeps the
  mark, so editing never loses it. Nothing is marked after a start, a preset load or the header
  RESET - a new sound starts from the same place - and then the knobs do what the
  entry above lists - so a patch can be played before anything is clicked. Marking exists only
  while the active profile has such knobs (`@module` / `@select`); with `Generic (GM)` the rack
  looks and behaves as before, and in a DAW nothing is marked at all. Knob 8 is
  relative like the bank: right is the next module, left the previous one (next entry). A press
  on the main encoder switches the marked
  module on or off: a module that is visible but off could be marked and adjusted, but not
  switched on without the mouse (maintainer 2026-11-27). In the profile it is the target
  `@power`; presses are counted, so a quick press that begins and ends between two reads is not
  lost. Nothing marked, or a module without a power switch: the press does nothing
  (Story 22.5, step b).
- **Soft takeover - a controller knob or fader never makes a value jump.** A control set its own
  position the moment it was touched, so the value on screen jumped to wherever the hardware
  happened to stand: after every module or bank change all seven knobs were 'wrong', and a fader
  threw MASTER VOL or TEMPO to its own position (maintainer 2026-11-28: the faders and knobs must
  take over the values they find, without jumping back). This reverses the earlier decision to
  leave takeover out. Now a control moves the value it finds, and the value is read at the moment
  the control moves - so a mouse edit, a preset load, RESET or another module in between needs
  no special case. How a control does it is a new field of its profile entry, `"takeover"`:
  `"encoder"` for an endless knob (the MiniLab 3's knobs) adds what the knob was turned by, its
  full travel being the parameter's full range; on a combo or list the same travel steps through
  all items, on a switch a clear turn right is on and left is off. Such a knob keeps sending its
  end value while turned further at its end - that keeps moving the value, so a value is never
  out of reach. `"scale"` for anything with two physical ends (a fader) moves the value by the
  same share of its remaining way as the fader moved of its own, so both arrive at the top and
  the bottom together; it is the default, because it is safe for hardware JASS does not know.
  `"jump"` is the old behaviour for whoever wants it. A fader at rest may flicker by one step;
  that is not taken as a move, or the value would creep towards the fader. A 'pickup' that
  ignores a control until it crosses the value was not built: it leaves a knob dead for a
  moment, which is the other half of the same annoyance. The first message of a control after
  a start only tells JASS where it stands and moves nothing. Knob 8 follows the same rule: it
  no longer names a module by its position but steps to the next or previous one from the
  marked module (with nothing marked: the first going right, the last going left). A program
  change at the MiniLab makes JASS forget where the controls stand, because each program sends
  its own numbers. The factory `MiniLab 3` profile marks its knobs 1-7 as encoders - an edited
  `MiniLab 3.json` from before has no such field, so its knobs behave like faders until
  `"takeover": "encoder"` is added or the file is deleted (Story 22.8).
- **ARP SYNC - the arpeggio on the tempo grid.** The ARPEGGIATOR ran on RATE in steps per second
  only; it predates tempo sync and was never brought along when the LFOs, DELAY, STEP SEQ and PERC
  got it (maintainer 2026-11-23). SYNC offers the same note values as STEP SEQ against the MASTER
  tempo, or the host's in a DAW; Free keeps RATE, and Free is the default, so every existing preset
  plays as before (Story 21.9).
- **A STEP SEQ and an ARP in each layer - two figures at once, the layer is the target.** With
  the BASS box gone (layer B is the bass now) the bass figure needed a sequencer of its own that
  runs beside the first one. STEP SEQ and ARP are now patch modules like OSC or FILTER: layer A
  and layer B each have their own, each plays its own layer, and both run at the same time on the
  shared clock (and on PERC's downbeat). The rack shows them like every other module - B's with
  the violet header, and with A+B a module both layers use gets A | B in its header. A pattern
  takes the keys that reach its layer: outside a Split the selected layer(s), in a Split its own
  hand; a layer whose pattern runs takes no live keys, so one key never plays a layer live and
  feeds its pattern at once. The ARP / STEP SEQ exclusion holds per layer (A's ARP and B's STEP
  SEQ run together). TARGET is gone - the maintainer first asked for instances with a target
  each, then settled it: "die Zuordnung erfolgt automatisch ueber den gerade angewaehlten Layer
  ... wie es auch bei den anderen Modulen der Fall ist". Each layer's figure plays on its own MIDI
  channel and its step preview sounds through its own layer; LOAD MIDI / SAVE MIDI act on the
  module clicked; the keyboard shows both running notes in the layers' colours. **FormatVersion
  12**: the figure and its latch travel with the layer (`LayerA.StepSeq`, `LayerB.StepSeq`); a v11
  file's STEP SEQ and ARP land in the layer(s) their old TARGET named (Auto / A: layer A), so every
  preset sounds as before - 23 of 24 presets bit-identical, the 24th is Light Duo, which played
  the removed BASS box (Story 21.8).
- **LAYERS — layer B in the rack, played like a bitimbral hardware synth.** A module in the
  MASTER BUS zone. Buttons **A** and **B** (keys 1 and 2) pick the layer you edit and hear - B's
  modules carry a violet header, keys 1 and 2 switch between two sounds live (a layer you leave
  rings out instead of being cut); both lit plays both and is **linked editing**: the rack shows
  every module either layer uses (maintainer 2026-11-23: B's modules used to vanish from the
  view for both layers) - a module only B uses with B's values and violet header, changing only
  B; a module both layers use carries a small A | B in its header that picks whose values are on
  screen, its header cyan for A and violet for B (on B, edits reach B only); hiding, showing or a zone's on/off acting on both; a module A uses shows A and every
  change goes to B as well except the module's on/off, which acts on the layer on screen (so
  switching on a module in A+B does not slip it into the other layer), knobs by the same distance on the knob so B keeps its offset
  (an octave on A's cutoff is about an octave on B's, not the same number of Hz), a sample set or
  wavetable bank as the same pick. A press on an unlit layer adds it, a quick double press (or
  double-click) keeps only the pressed layer - so B, B quickly goes from A to B and A, A back;
  pressed slowly, the second press changes nothing (maintainer 2026-11-23: a second press on B
  used to drop B again, and B alone took a press on A, the layer being left). **SPLIT** at the top left of the on-screen keyboard (key **3**) switches the split
  on and off - below the split key B, from it up A, whatever A / B shows, and the keyboard shows
  the two ranges in the layers' colours with a big A and B. Double-click it (3, 3 quickly) and play a key to
  make it the split key (the button reads LEARN while it waits), or move it one semitone at a time
  with the SPLIT knob. There is no MODE knob (maintainer 2026-11-23): Single with both lit already
  was Dual, so the selection says what plays and the button where the split is shown says whether
  it is split; a file that stored Dual loads without a split. Level and balance per layer. **Loading a preset follows
  the selection** (maintainer's proposal): A only loads the preset and keeps layer B - a
  single-layer preset no longer wipes a B you built; B only puts just the preset's sound into B;
  A and B load the whole file. One rack layout serves both layers (zones and order), but each
  layer shows the modules that are on in IT - switching A/B swaps the visible set (maintainer
  2026-11-19, once B's Init bass used LFO 1 and the MOD MATRIX: greyed-out B modules in A's rack
  only confused; showing or hiding a module acts on the layer you edit); LAYERS itself is back on screen after
  every reset. RANDOM rolls the layer being edited; the auto-enable couplings (MOD MATRIX, CROSS
  MOD) work in layer B as in A (Story 21.6).
- **A running pattern and a Split work together - a sequenced bass under the left hand, the right
  hand live.** Until now a running pattern took every key: in a Split both hands fed the figure and
  nothing played live, and the pattern always went to layer A. Now a pattern takes only the keys
  of its own layer (each layer has its own STEP SEQ and ARP, above) and the other hand plays its
  layer live - the Gemini setup. The pattern plays on its own MIDI channel and is routed by layer,
  not by pitch, so an arpeggio
  over four octaves stays in its layer when it crosses the split; the figure's TIE/SLIDE follows
  it. With B off nothing changes (24 of 24 presets render bit-identical). A code review of the
  whole layer rebuild then caught what the null test cannot see: a live key tapped in a Split
  while a pattern runs hung, mono GLIDE no longer cut the previous pattern note, a host's
  All-Notes-Off missed the pattern notes, a DAW project loaded with A and B lit shifted layer B,
  switching Single to A edited B, RANDOM on B could nudge A. All fixed;
  `JASS_Render --selftest` now checks the router, the Split key filter and the pattern channel,
  and each check was shown to fail with its bug put back. The second part of the review, presets:
  an A-only load or a load into B no longer lets a sample set that was still loading land on B
  afterwards; a sound saved after RESET stays a single-layer file (B's Init bass is "untouched",
  and comes back as Init when a file has no B), so loading it with A and B lit keeps your B; the
  2026-11-16 develop files with B switched off load as Single. The third part, the rack: a module
  reset in linked A+B puts B on its own preset or factory value (not A's change mirrored), a load
  into B makes B's resets return to that sound, group reset and group bypass act on the layer
  shown, B's SAMPLER set list fills while sets load, picking a set in B no longer switches the
  instrument's output mode while A plays, OSCILLOSCOPE / SPECTRUM reset works again with a plain
  click, the German load-into-B message is readable, and Shift in another program no longer
  turns JASS's reset icons amber. Measured with 2 x 8 voices, every
  voice 3 oscillators x 7 unison: about a third of one core at the busiest point, so the voice
  count stays 8 per layer with no VOICES knob (Story 21.7).
- **Init has a layer B that sounds — a punchy saw bass under A's bright saw stack.** RESET left B
  without oscillators (only A's were switched on), so a Split after RESET played nothing below the
  split key. B's Init is now its own sound for the left hand, fitted on the render rig to a
  reference bass the maintainer picked as "satt" (a first static square bass sounded flat - hollow
  odd harmonics that never moved). The reference is one sawtooth whose lowpass snaps from wide
  open to the fundamental within ~0.3 s while the note holds; JASS's one ADSR cannot do both
  (closing the filter that fast dropped the level 10 dB by 200 ms), so the sweep is LFO 1 in
  One-Shot mode through MOD MATRIX slot 1, the ADSR keeps the level, and TRACK 100 % keeps the
  sweep alike across the keys. Result on E2: harmonics within 2.3 dB of the reference over the
  first 250 ms, same level. Shift+reset on a B module and a group reset return to the same
  values; the parameters' declared defaults are untouched, so existing presets load exactly as
  before (24 of 24 renders bit-identical).
- **A preset without a layer B keeps your B, also with A and B lit.** Loading the whole file reset
  layer B to the bare defaults when the file had no B part - every preset from before the layers -
  which left B without oscillators: a Split after loading an older sound was silent below the
  split key. A file without B says nothing about B, so it now loads like A only: layer B and the
  LAYERS settings stay. A file that carries a B still loads both layers (maintainer 2026-11-18).
- **Layer B — JASS becomes bitimbral (engine, routing and state; the controls follow).** The
  target of this season is the UDO Super Gemini: two complete sounds from one keyboard, layered
  or split. A DAW with two instances is two instruments, not a second playable patch
  in one instance (AD-16). JASS now carries a second, complete patch: every
  sound module exists twice, layer B's parameters are layer A's with a `b` in front, and its own
  engine renders 8 more voices. Both layers can play every key, SPLIT sends the keys below the
  split point (C3 by default) to B; a released key always reaches the layer its note went to, so
  moving the split while holding a chord cannot hang a voice. Each layer has a level and a
  balance. Master bus and PERC stay single (STEP SEQ and ARP became per-layer modules, above). Presets keep their root as it was (layer A plus the
  instrument) and add `Layers` and, when B is in use, `LayerB`; every existing preset and DAW
  project loads exactly as before, with B off (verified bit-identical on all presets). It is played and edited through the LAYERS module
  (above). The DAW parameter list grows from 254 to
  456 entries; B's sit after all of A's.
- **A GLOBAL switch on every LFO, and rates down to a 200 s period.** Every LFO used to live
  inside the voice: one per note, restarted by the key. Fine for vibrato, useless for the sound
  that started this (a pad measured off a UDO Super Gemini demo, 2026-11-07: the low-pass opens
  over ~80 s while the chords change every 8 s) - a sweep routed to the filter began again with
  every chord, and the RATE knob stopped at 0.1 Hz anyway. GLOBAL hands the LFO to the processor:
  one phase for all voices, never retriggered, the same rule CHAOS already follows; the ring on
  the module shows exactly what the voices hear. A global One-Shot sweeps once when the LFO is
  switched on or a preset loads. In a DAW a synced global LFO is pinned to the song position
  (bar-locked, so STOP/PLAY and locates land on the bar) and stands while the host stands; an
  unsynced one keeps running. RATE goes down to 0.005 Hz with the knob skewed so 2 Hz stays at
  mid-travel, and below 0.1 Hz the box reads seconds per cycle. Decided over a separate sweep
  module, which would have duplicated the LFO for one trigger button (Story 20.1). Old presets
  are untouched: GLOBAL defaults to off and stored rates are absolute. The voice ramps a global
  value across each block, so a fast GLOBAL vibrato does not step with the host's buffer size;
  a global One-Shot is never pinned to the song position (it would restart every bar), it sweeps
  once from its rearm. Known break for DAW projects: an automation lane on RATE keeps its
  normalised points, and the knob's mapping changed - a lane at 50 % used to mean 10 Hz and now
  means 2 Hz, a lane at 0 % used to mean 0.1 Hz and now means a 200 s period. Static values are
  unaffected.

### Changed

- **STEP SEQ's writing ring jumps back to step 1 after LEN instead of ending.** Since 15.4 the
  ring stopped writing once it passed the pattern's end, so a second pass over a figure meant
  arming it again. A figure is a loop, and PERC's new ring (16.6) showed in the maintainer's test
  that ending there reads as a mistake (2026-12-14); both rings now wrap and run on until **ESC**
  (or the other usual ends: module off / on, a PERC ring, controller Stop or Record).

- **Keyboards are told apart by their MIDI input, set up once: KEYS (Story 22.20).** With two or
  three keyboards on JASS (MiniLab 3, an MPK mini, a UM-ONE interface) both 22.1 and 22.19 went by
  the MIDI channel: one controller profile for all inputs, and the B CH keyboard had to be
  re-channelled by hand. Most keyboards send on channel 1 out of the box, so the maintainer wanted
  them recognised by the device itself (2026-12-13). The header's profile combo and B CH combo
  are gone; a small **KEYS** button in the standalone title bar, beside Options (set up once, like the audio / MIDI settings next to it; right of it the title bar lists the keyboards connected now with their layer, so a missing cable shows at a glance), opens one row per MIDI input: its controller
  profile (or none) and its layer - follows A / B / SPLIT, always A or always B. Changes apply at
  once (the keyboard's keys are released first) and are kept in `Settings.json` (`Keyboards`);
  `LayerBChannel` and `ControllerProfile` are no longer read and leave the file on the next write -
  after the update, set a hand-picked profile or a B CH keyboard once again in KEYS.
  A keyboard seen for the first time gets the profile whose `match` is in its name, otherwise
  **Generic (GM)** - now per device, so a MiniLab and an MPK each get their own. A pinned keyboard
  plays its layer at any key, SPLIT or not; its bend and wheel move only that layer, its knobs that
  layer's parameters (the marked module's twin there; since 22.23 a module without one moves itself), and HOLD
  holds its keys on its layer's side (B left, A right) - two HOLD sides exist while SPLIT is on or
  any keyboard is pinned. A following keyboard's bend and wheel move only the layers it plays now.
  Pads, Stop / Play / Record / Tap from any keyboard act on the one PERC and STEP SEQ; Shift and
  knob positions are per keyboard, the same pad held on two keyboards rolls until both let go. A
  keyboard without profile has no pads (its channel-10 notes are keys) and no knobs. The pad
  lights, display and mode messages belong to the first enabled keyboard whose profile has
  `padLeds`. Unplugging a keyboard ends its keys (also HOLD-latched ones) and recentres only its
  own bend and wheel. The on-screen keyboard lights the keys of every keyboard. Up to 8 inputs get
  a slot; more follow the selection without a profile, the dialog says so. From a keyboard only
  notes, pitch bend, CC 1 (mod wheel), CC 120 / 123 (all off) and CC 121 (reset) reach the sound;
  every other CC goes to its profile only - before, a hardware CC such as CC 64 also reached the
  engines unmapped (the sustain pedal was a struck feature then; since Story 22.24 CC 64 reaches
  the sound again, on the keyboard's own channel - see 22.24 under Unreleased). In a
  DAW, for agent renders and for the screen and computer keys nothing changes - a null test of all
  30 shipped presets is bit-identical. The
  control channel's `state.get` and `voices` report `devices` instead of `bChannel`.

- **HOLD replaces the auto-play drone (Story 22.14).** The standalone no longer plays a C4 by
  itself after a preset load, RESET or a generator switched on. To the player it was sound from
  nowhere, and its edge cases kept producing bugs: a C4 hung under a beat (2026-08-24), a
  full-CPU voice in a DAW (2026-10-11), a louder first render that read as a filter overshoot and
  the drone on a layer switch (both 2026-12-10). With the MiniLab and the on-screen keyboard there
  is always a key at hand, so the drone is now a visible choice: **HOLD** in the KEYBOARD title
  bar holds a note on the edited layer's sound while it is on (22.15: the one you played) (maintainer 2026-12-10). It is off
  at every start and not saved in presets; a step preview ends it, and so does a starting STEP
  SEQ figure - also a preset whose STEP SEQ latches
  a figure on load, which plays the patch already (no C4 under the figure). Switching KEYBOARD
  off or hiding it ends HOLD too, since its switch goes with it. SPACE / PLUCK with STRING on,
  nothing held and no figure running switches it on so the pluck is heard. Any other preset load,
  RESET, RANDOM and a layer switch leave it as it is - a held C4 moves to the newly edited layer.
  This also replaces the earlier fix of the drone that a plain A / B click started (2026-12-10):
  a layer switch can no longer start it at all. Standalone only: in a DAW the switch is not
  shown. The MiniLab's own Hold button needs nothing from JASS - it holds the played keys in the
  device.
- **HOLD per side of a split keyboard (Story 22.18).** With SPLIT on, one HOLD held keys on both
  sides alike, and on the edited layer - a chord could not stay held on the left while the right
  hand played freely (maintainer 2026-12-10 asked for a HOLD switch at each end of the keys). Now SPLIT shows HOLD B at the left end of the keys and HOLD A at the right end:
  each holds the keys of its side on its layer (B left, A right) with its own chord and its own
  drone (before anything was played there: HOLD B an octave below the split, HOLD A C4). The
  title-bar HOLD is HOLD A, so with SPLIT it no longer holds the left hand. Enter switches HOLD B
  and Shift+Enter HOLD A - the left hand gets the bare key because holding a chord left and
  playing right is the case this is for. SPLIT off ends HOLD B; without SPLIT HOLD works as
  before. Neither side sounds under its layer's running STEP SEQ figure.
- **Enter switches HOLD (Story 22.17).** HOLD only had its title-bar switch, so holding a chord
  meant reaching for the mouse between playing (maintainer 2026-12-10). Enter now switches it on
  and off - standalone, while KEYBOARD is shown and on; holding Enter does not flicker it. Not a
  MiniLab pad: the MiniLab has its own Hold.
- **HOLD holds the notes you played (Stories 22.15, 22.16).** In 22.14 HOLD always held a C4
  and a played key switched it off - but a hold on a synth (the MiniLab's included) holds what
  you play, chords too, and a C4 was not the note the maintainer was listening for (2026-12-10).
  Now keys played with HOLD on sound on past their release: keys down together are held as one
  chord, the next key after all were let go replaces it, and switching HOLD on without a key
  plays the last chord or key played - C4 only before any. A layer switch hands the held notes
  to the newly edited layer. An agent's notes are never held (its note_off still silences them),
  and a render neither keeps its own keys nor changes what HOLD comes back with.
- **Presets are grouped by layer (FormatVersion 11).** A file now reads as three parts:
  `Instrument` (master bus, sequencers, PERC, LAYERS), `LayerA` and `LayerB` - the same
  module objects as before, only no longer mixed on one level with layer A on the root and B as an
  extra (maintainer: "das .jass-Format um eine Gruppierung nach Layer aufbohren"). Older files load
  as before and are converted on first use, with a copy in `PresetsBackup`; an older JASS opening a
  v11 file finds no modules on the root and falls back to Init.
- **A module's ↺ goes back to the loaded preset; Shift + ↺ to the factory values.** The ↺ used to
  jump to factory values nobody had chosen: load *Matrix Demo*, reset OSC 2, and it no longer
  sounded like the preset (maintainer 2026-11-16). It now does what the knob double-click already
  did, for the whole module - every knob, combo and switch back to the loaded (or last saved)
  state; STEP SEQ and PERC bring back the loaded figure and grid. **Shift + ↺** is the old
  factory reset, the same for every module (STEP SEQ: empty the figure and start writing at step
  1; PRESETS: the factory F-key bank). While Shift is held every ↺ turns amber with a dot, so the
  meaning is visible before the click. Without a loaded state (the app started on unsaved
  changes) the ↺ falls back to factory values. The OSC **FREQ** knobs, which had no double-click,
  now return to the preset's value too, whatever note is playing (Story 7.6).
- **The patch runs in its own engine, and idle voices no longer cost a parameter update.** First
  step towards a second, bitimbral layer (AD-16, Story 21.4): everything that belongs to the patch -
  voices, glide, the GLOBAL LFOs, the SAMPLER loop clock - moved out of the processor into one
  class that layer B will simply instantiate a second time. Its parameters are now resolved once
  instead of looked up by name for every voice in every audio block (about 1,700 lookups per block
  before, idle voices included), and only voices that play a note get the per-block update; a
  voice that starts a note picks it up at that moment. Nothing is meant to sound different, and
  every factory and user preset rendered bit-identical before and after (new offline renderer
  `JASS_Render` + `tools/rig/nulltest.py`).
- **The app icon wears JASS's own colours.** The name on the icon was plain white, while the app
  shows it in blue in the header - the icon on the taskbar and in a DAW's plug-in list did not
  look like the window it opens (maintainer 2026-11-23). It now uses the header wordmark's
  colours: the bright blue face over a short extrusion in the two darker blues. The three module
  tiles below were already in the rack's group colours and stay as they are.

### Fixed

- **A held SPACE no longer runs past the end of writing.** Holding SPACE to type rests let the
  writing ring stop after LEN (since 16.6 it wraps instead, but ESC or a touched step can still end
  it under a held SPACE), and the very next auto-repeat then found no ring and stopped the
  latched STEP SEQ figure or plucked the KARPLUS string (in a DAW: reached the host transport).
  SPACE taken by a writing ring (STEP SEQ's or, since 16.6, PERC's) is now ignored on repeat
  until the key is let go.
- **The arrow keys keep working after a click on a module's title-bar button.** A click on GATE
  in STEP SEQ (or on a page A-D, FOLLOW, the collapse arrow, LOAD / SAVE MIDI, COPY, x2) handed
  the keyboard focus to the first value box in the module; from then on ← / → no longer moved the
  writing ring but nudged that knob, while ENTER still worked (maintainer 2026-12-14). The
  title-bar buttons now leave the focus where it is, like every knob and switch in the rack - and
  since the focus also lands on a value box when a file dialog closes or the window comes back,
  no knob takes keys any more: the arrows always reach the ring and the octave shift.

- **An OSC's FREQ knob moves only when its layer plays.** The FREQ knobs show the frequency
  being played, but from one value for both layers: with SPLIT on and layer A on screen, a key
  on B's side turned A's FREQ knobs too, and A's oscillators looked as if they were playing
  (maintainer 2026-12-10, playing B's bass). Each layer now shows its own note - a key shows
  on the layers it reaches (SPLIT: its side; A+B: both; not a layer whose running figure takes
  the keys), and a release settles only those layers, so a key held on one side no longer
  freezes the other side's knobs. The HOLD drone shows on the layer it plays (in A+B that is
  A). A key HOLD kept no longer leaves the FREQ knobs on its note after HOLD releases it.
- **No more minute of low rumble after a preset load or an agent session.** A PERC hit still
  ringing when the kit changed went on in the new kit's sample at the hit's rate: after a
  session end put the player's sound back (kit `bass`) under a running DAF beat (kit SamsSonor),
  the kick played the bass sample two octaves down - about a minute of slow, uneven tones at
  10-40 Hz, peaks above 0 dBFS, the same sequence every time (maintainer 2026-12-10, heard after
  every session; captured with `render` right after `session.end`, no voice of either layer was
  sounding). A kit change now stops the ringing hits first. The SAMPLER keeps its behaviour: a
  held note there still moves into a newly picked set. The control channel also gained `voices`,
  which lists what renders now - the check that ruled the synth voices out.
- **Title-bar switches show when they are on.** HOLD in KEYBOARD, and STOP / REC in PERC, looked
  the same on and off (maintainer 2026-12-10, testing HOLD): a switched-on latch is now lit in
  the colour SPLIT and the layer buttons use.
- **JUCE 9.0.5 → 9.0.7.** Mostly hardening: protection against malformed FLAC, MP3, Vorbis, Opus
  and CAF files (the SAMPLER's LOAD and FOLDER sets read them), malformed GIF / SVG images and
  invalid input from VST3 hosts (JASS in a DAW), plus overflow fixes for very large strings and
  buffers and Direct2D device-removal fixes on Windows. Neither breaking change (YesNo message
  boxes, the single-window DropShadower) touches JASS's code; the selftest passes unchanged.

- **The controller knob numbers no longer hide the control names.** The number badge sat on the
  caption line and covered the start of the name wherever a cell is narrow - FILTER since its
  SLOPE and DRIVE, the OSCs since ROUND, SUB and the LFO (maintainer at the MiniLab, 2026-12-09).
  On a knob it now sits below the name at the top-left of the rotary, on a checkbox left of the
  box; combos keep the corner, where there was room.
- **The MCP bridge takes 1.0 as a number.** In the first live sound-from-words session
  (2026-12-09) `param_set` refused 1.0 and 4.0 for float knobs while 0.99 went through: the value
  had no type in the tool schema, and the client passed decimals that do not survive a number
  round trip as text. The schema now names the types, and the bridge turns decimal text into a
  number - a bare "8" stays text, because a choice may be called that.
- **The title strip says when an agent is connected.** `· session` appeared only while an agent
  session ran, but notes and renders need no session - an agent could play on the speakers with
  nothing on screen to say so (maintainer 2026-12-10, after a background test run sounded for
  minutes). The strip now reads `· agent` while a client is connected to the control channel, and
  `· agent · session` while it has taken over the sound.
- **MOD MATRIX PARAM no longer shows '-' on a live routing.** After a reset followed quickly by a
  preset load (maintainer 2026-12-10, Bite Saw Lead after several MCP sessions), the PARAM list
  could stay the one of the module picked in between - '-' on a slot that routed FILTER > CUTOFF
  and sounded right. The list was re-filled only when the timer saw MOD change, and a MOD that
  went away and came back between two ticks looked unchanged. The rack now notes which module a
  list was filled for and re-fills it whenever that is not the one MOD shows.
- **The MCP bridge sets a choice by the number it shows.** FILTER SLOPE lists "12" and "24", and
  `param_set filterSlope 24` was read as index 24 and refused (live session 2026-12-09): a number
  that is one of a choice's texts now means that choice, a number no choice spells is still an
  index - also as text ("1").
- **A `render` holds only its own notes.** A render that began on a sounding drone C4 landed its
  first note on the drone's fade - about 5 dB above every later render, which then were
  bit-identical (live session 2026-12-10, first read as an overshoot of the new FILTER SLOPE /
  DRIVE). With KEYBOARD's HOLD on, the drone now steps aside as for a keypress and fades
  unrecorded before the first sample; the reply reports it as `droneFadedS`, and HOLD comes back
  when the render ends, so the drone plays on.
- **`module.enable` knows `lfo1`.** LFO 1 keeps the layout id `lfo` while LFO 2-4 are `lfo2` to
  `lfo4`, so the obvious `lfo1` was an unknown module (second sound-from-words session,
  2026-12-09); it now switches LFO 1 like `lfo` and `lfo1On`.
- **The DISTORTION help warns about the level.** DRIVE amplifies up to 20× before the clipper, so
  a quiet patch comes out near full scale - in the same session a bass jumped from -3 to +2 dBFS
  with nothing in the help to say why. The page now says so and names the way out (MIX or the
  oscillator AMPs).
- **Loading a preset releases PERC's STOP.** A STOP set for the previous patch stayed on, so the
  loaded pattern stood silent until STOP was pressed again (maintainer at the MiniLab). STOP is a
  hand on the transport of the patch you were editing, like the STEP SEQ write cursor, which a
  load already ended; the loaded pattern now starts on step 1.
- **A figure running in layer B runs on when a single-layer preset loads.** Loading a preset
  without a layer B keeps your B - but its running figure was stopped and re-started from step 1
  and its sounding note cut. Layer B is now left untouched by such a load: its figure keeps its
  place in the bar and its voices keep sounding (code review 2026-11-24).
- **Octave keys move the figure of the layer you edit.** With a figure running in A and one in B,
  Up / Down shifted both latched figures at once - also in a Split, where the hands are meant to be
  independent. Now they shift A's, B's, or both with A+B lit (maintainer 2026-11-24, code review).
- **RANDOM leaves both STEP SEQ switches alone.** It kept A's ARP and B's sequencer switches but
  rolled A's STEP SEQ on or off, so a random patch could start or stop a figure. The sequencer
  switches are playing, not sound design (maintainer 2026-11-24, code review).
- **A two-layer preset brings what it needs.** Unless B alone is lit (then a preset's sound still
  goes into B only), a preset with two layers loads whole - both layers, its split and the A / B
  selection it was saved with - instead of loading only A while A alone was lit (maintainer
  2026-11-23: "das muss das Preset doch mitbringen"). A single-layer preset still loads into A and
  keeps your B.
- **Switching STEP SEQ off and on again leaves step entry for sure.** Entry ended only when the
  module was switched off; a step clicked to listen while it was off re-armed the ring, switching
  on kept it, and the next key overwrote that step (maintainer 2026-11-23). Any switch now ends it.
- **A+B shows the module that plays.** A module both layers show used to show layer A's frame even
  where A had it off and B played it - greyed, without rings (maintainer 2026-11-23). A+B now shows
  the frame of the layer the module is on in (A when both are), re-picks when it is switched, and
  an A | B choice in its header wins until a preset loads or A+B is left (code review 2026-11-24).
- **Zone on/off across views, and the master-bus rings.** A zone switched off in one view and on in
  another now restores each layer's own modules (it had forced the other layer's off, or never
  brought them back); the rings of the master-bus modules show both layers' modulation, as the
  master bus sums both (code review 2026-11-24).
- **The MOD MATRIX ring follows a per-key One-Shot LFO.** The display copy of such an LFO swept once
  at a load and then sat at zero, so a One-Shot routed to CUTOFF (layer B's Init bass) showed no
  movement; it now restarts with every key, as the voices do.
- **PERC no longer stays silent after loading several presets quickly.** A preset asks the
  background loader for its drum kit and PERC waits for it; when the next load found the kit
  already loaded, the request was withdrawn but PERC kept waiting - silent, grid clicks too, until
  a restart. Loading every preset in a row (the v12 conversion on the first start) made it certain.
- **JUCE 9.0.2 → 9.0.5.** The framework's Windows MIDI fixes reach JASS: devices that are
  unplugged and plugged back (9.0.4: device disconnection handling, 9.0.5: WinMM fixes - the
  maintainer plays through a USB MIDI interface), Direct2D drawing fixes on Windows, and hardening
  against malformed WAV, AIFF, XML, JSON and ValueTree data - the paths a SAMPLER recording, a
  preset and a DAW project come in through. None of the breaking changes touches JASS's code;
  every preset renders bit-identical before and after (24 of 24, the 12 shipped demos 12 of 12).
- **The MOD MATRIX's MOD list is sorted again.** The destination catalog is append-only (its
  index is what a DAW project stores), so every module added since the matrix shipped -
  COMPRESSOR, KARPLUS, MASTER, NOISE, PITCH ENV, STEREO, SAMPLER, GRAIN - had piled up behind
  WAVETABLE (maintainer 2026-11-08). The combo now shows Off, then the modules A to Z, and maps
  each position back to its catalog index, the way PERC's KIT list already does. Nothing stored
  changes.
- **The in-app help says what the app does again.** The MOD MATRIX page had been saved
  double-encoded since 2026-08-18, so its dashes, arrows and German umlauts showed as
  `â€”`-style garbage in both languages; it is back to clean UTF-8 and now says the MOD list is
  sorted A to Z. The STEP SEQ and PERC pages still described the 16.2-era limits (192 steps, four
  pages); since 2026.09.0 both run up to 768 steps on sixteen pages of 48.

## [2026.11.0] – 2026-11-04

### Fixed
- **A new JASS on a DAW track sounds right away.** A fresh instance in a host sat at the raw
  parameter defaults, which are not the Init patch: OSC 1..3 off. Nothing came out until a preset
  was loaded or RESET pressed - easy to miss, because a preset is usually the first thing one
  loads, but it made a headless render silent (found 2026-11-04 with SoundCraft driven from the
  command line: a JASS track bounced at -144 dBFS while another instrument on the same session
  played). The standalone has run the Init reset on a first start since 2026.10.3; a hosted
  instance now does the same, and a host that restores a project replaces it a moment later.
- **In a DAW, JASS plays at its standalone level.** The host gain was unity (AD-13: MASTER is
  off in a host, the track fader is the one level). But every preset so far sits at VOL 0.5, so
  each one came in 6 dB hotter in a DAW than in the standalone, and the Init stack - three
  oscillators at 0.5 - peaked at +7 dBFS in a headless render (2026-11-04). The host gain is now
  a fixed pad of 0.5, VOL's default: a patch has the same level on a DAW track that it has in
  the standalone (the Init stack then renders at about +1 dBFS peak at velocity 100, as it does
  in the standalone - the fader still has to come down a touch for it). Existing DAW projects
  play 6 dB quieter than before; the track fader makes up the difference. VOL itself stays dead
  in a host.

## [2026.10.4] – 2026-10-25

### Fixed
- **A JASS track no longer falls asleep in Bitwig.** The plug-in told the host it has no tail,
  and Bitwig's default Suspend mode ("Trust plug-in") stops calling a plug-in that reports
  none once nothing goes in or out of it. A PERC track gets no notes - the drums run from the
  transport alone - so it was suspended at the first silence and stayed mute until its window
  was opened, which wakes it (maintainer 2026-10-25, Bitwig: PERC played only after clicking
  the track; the diagnostic log showed the instance processing no blocks at all while the host
  played). JASS now reports an infinite tail: a self-playing instrument is never idle.
- **In a DAW, SPACE reaches the host and the editor keeps its hands off the engine.** SPACE is
  the host's transport; a JASS window holding the focus swallowed it and stopped the latched
  figure while the host played on (maintainer 2026-10-20, Bitwig: the bass track stopped now
  and then and had to be restarted by clicking the track). In a host the key is now passed
  through, except while a figure is being written, where it stays a rest. And the editor no
  longer writes enable parameters when it is built or re-laid-out in a host: a window the host
  opens before it hands the project state over switched the restored modules off, and every
  such write reached Bitwig as an edit ("Plugin misbehaving ... invalid parameter ID"). "On
  means visible" still holds; "hidden means silent" is now standalone-only.
- **Two JASS instances in one DAW no longer cross wires.** The hooks between the preset code and
  the engine - the background kit loader, the figure's latched root, the pattern store, the
  preset-load bracket, the double-click baseline - were process-global, i.e. built for exactly
  one instance, the standalone. With two plugin instances the last one built owned them all: a
  kit requested by the first landed in the second's loader and the first's PERC waited forever
  for it (maintainer 2026-10-20, Bitwig: both tracks silent after reopening the project), a
  preset loaded in one instance wrote its patterns into the other, and closing one instance took
  every hook from the survivor. Each instance now registers its own set, keyed by its parameter
  tree.
- **A plugin window opened by the host shows the restored rack.** Bitwig reopens the plugin
  windows it had open before it hands the project state to the plugin, so the editor was built
  against the empty default state and showed the stock rack - STEP SEQ and PERC hidden - while
  both were playing from the restored state (maintainer 2026-10-19). The processor now tells an
  existing editor when its state has been replaced, and the editor applies the stored layout.
- **A short note latches the figure too.** The STEP SEQ took its root from the keys held at the
  end of the block, so a note whose note-off fell into the same block as its note-on was never
  seen - in a DAW a short clip note started the figure only when the two happened to straddle a
  block boundary (maintainer 2026-10-19, Bitwig: the bass track played "nur manchmal" after
  reopening the project, and the latch is not part of the host state by design - the clip is the
  trigger). The lowest channel-1 note-on of the block now latches as well.
- **A DAW project finds its drum kit and sample set by name.** The host state carried the KIT
  and SET selectors only as indices into the sample store, which fills in the background when
  the plugin starts and whose order depends on what is installed - so a reopened project pointed
  at nothing, or at another kit, until the list was complete (maintainer 2026-10-19, Bitwig:
  "Roboter Perc startet erst nachdem ich die Spur explizit nochmal angeklickt habe"). The names
  now travel with the project, exactly as a preset carries them, and are re-resolved on load
  through the same background loader; PERC stays silent until the right kit is really there.
  Projects saved before this carry no names and keep the old behaviour until re-saved.

### Changed
- **In a DAW the sequencers follow the host's clock (Story 18.6, AD-13).** JASS took only the
  tempo from the host; STEP SEQ and PERC ran on their own sample clocks - the drums started
  counting when the preset loaded, the figure when the clip's first note arrived, and two
  instances on two tracks had no common reference (maintainer 2026-10-19, Bitwig: "laeuft,
  beide - aber nicht synchron"). Now the step is derived from the host's position in beats:
  pattern step = song position in steps modulo LEN, so bass and drums on separate tracks line
  up by construction, whatever their lengths, and so does the DAW's grid. The clock is nudged
  by a sample or two against the host's exact tempo without firing a step twice or skipping
  one; a locate or loop wrap sets it outright. STOP in the host stands both still; PLAY runs
  them again from the host's position. The figure's latched root is part of the project state
  (as it is of a preset), so a sequencer track comes back running on its note and needs no note
  from the clip to start - a clip note changes the root. While the host stands, a key that is
  actually held runs the figure on the free clock, for sound design. The standalone is
  unchanged: there the module switch is the transport, as before. Patterns on a free RATE have
  no beat to lock to and keep running free in the host too.
  **STOP pauses, PLAY continues; a clip note starts the figure** (2026-10-25). The first cut
  counted both sequencers from the song's start, and a 48-step figure is three bars: it sat at
  step 0 only every third bar, so PLAY pressed at bar 51 began it at its last note (maintainer,
  Bitwig: "der erste gespielte Ton ist der letzte der Sequenz"). A second cut began both at
  PLAY's position, but Bitwig's STOP returns the playhead to where PLAY started, so every PLAY
  began the figure afresh ("nach Stopp beginnt es wieder von vorne"). Now each sequencer keeps
  its own zero in host beats and PLAY moves it by the playhead's jump, so the phase STOP left
  behind continues - the drum machine's pause/continue - while the clock still follows the
  host's position and tempo between the edges, and two instances on two tracks keep their
  relative phase because they see the same edges. The first PLAY of a session starts at step
  0. A channel-1 note that enters from silence while the host plays starts the figure at step
  0 on the note; a note added while another is still down changes the root without
  restarting, as a second key does in the standalone; a clip boundary - note-off and note-on
  at the same sample - is a fresh entry, so a looping or relaunched clip starts the figure
  over. And a step the playhead lands inside of is chased: fired late within its first half,
  skipped in its second, so a locate no longer swallows the step it lands in.

## [2026.10.3] – 2026-10-19

### Fixed
- **A first start is the Init patch.** Without a LiveState (fresh install, or AppData cleared)
  nothing was loaded and every parameter sat at its raw default, which is not Init: no oscillator
  on, and the MOD MATRIX on and therefore shown - its parameter default stays "on" so presets
  from before the enable existed keep routing. The standalone now runs the header RESET when the
  LiveState is missing, so a first start looks and sounds like RESET; from the first auto-save on
  the LiveState takes over as before. The rack layout follows suit: the standalone wrapper hands
  the editor its own state saved at the last shutdown before the LiveState is re-loaded, and the
  layout stayed with that older copy (a MOD MATRIX it had visible stayed visible after Init had
  switched it off). The editor now applies the re-loaded layout as well, and starts from the
  player's default rack when no LiveState existed.
- **STEP SEQ's reset arms recording only while the module is on.** The module's reset button
  empties the figure and puts the write cursor on step 1 on purpose (15.4): the button that clears
  a figure is the moment one wants to record a new one. The header RESET is "every module's reset
  at once" and so fired that arming too, while Init leaves STEP SEQ off - the first key played
  after RESET was written into step 1 of a silent sequencer instead of sounding the Init patch.
  An off module's reset now just empties the figure; the active sequencer's reset keeps arming,
  and the header RESET keeps firing every module's reset (maintainer 2026-10-19: "nur, wenn ein
  Modul disabelt ist, darf ich nicht automatisch in den Programmiermodus gelangen").
- **No auto-play drone in a DAW.** The C4 that the standalone sounds while nothing is played
  also ran inside every plugin instance, keeping a voice with its whole per-voice effect chain
  rendering in idle instances. An instrument on a track sounds when the track sends notes
  (AD-13); the standalone keeps the drone, where it is how a patch is auditioned. Found while
  looking into Waveform's CPU read-out for an idle JASS (maintainer 2026-10-11).

## [2026.10.2] – 2026-10-11

### Added
- **JASS carries an icon and its identity.** The standalone and the VST3 now embed an icon (the
  rack's ground with the name and three small modules in the zone colours) and the usual file
  properties: vendor Michael Walter, copyright with the AGPL-3.0 licence, the project URL and
  the CalVer version. A DAW's plug-in manager shows the same vendor, URL and version from the
  VST3 module info. The plugin's manufacturer and plugin codes are unchanged, so projects keep
  recognising JASS; only the vendor string a host groups by changes from "JASSProject". The icon
  is rendered by `tools/make_icon.ps1`, so it can be regenerated from source (maintainer
  2026-10-11: "JASS sollte als VST3 Plugin auch ein Icon und die üblichen Informationen
  mitbringen").
- **STOP latch in the PERC title bar.** Held, the drum pattern stands still and the playhead
  goes out; a grid click still sounds its lane, so a beat can be written in silence and checked
  hit by hit. Releasing it starts the pattern on step 1, and the STEP SEQ does not wait for a
  drum downbeat while it is held. The drums (re)starting — STOP released, or PERC switched on —
  is a downbeat: a running STEP SEQ figure re-enters on it, so bass and beat are back in step
  without touching a key (maintainer 2026-10-11: "wie schaffe ich es PERC und STEP SEQ wieder
  zu synchronisieren"). The re-entry waits for the figure's next step boundary: the running bass
  step finishes, then figure and drums start on step 1 on the same sample, and the note that is
  sounding is carried into step 1 the way a TIE carries it, retuned if the pitch differs. So the
  bass neither dips nor stumbles while it falls back into step (a first cut released and
  re-struck it — "eine kleine Tonunterbrechung" — and a second jumped mid-step — "ein
  rhythmischer Ruck"). Also fixed on the way: the drum clock kept counting while PERC was off
  or held, so a restart fired its first step up to one step late and the drums sat a fraction
  of a step behind the bass until the next preset load ("um einen halben Takt verschoben"). Why: PERC runs the moment it is switched on, while STEP SEQ
  waits for the first key, so editing a beat meant editing against the beat (maintainer
  2026-10-10: "gibt es eine intelligente Art, PERC zum Editieren zeitweise stoppen zu koennen?").
  A hand on the transport, not a parameter: it is not saved with the patch.
- **The GATE row previews the length.** Releasing a step's gate knob (after a turn, or a plain
  click) sounds the step once for exactly that gate — percent of the current step length, TIE
  and SLIDE as one full step. Before, the GATE row borrowed the pitch row's preview, a held note
  of always the same length, which said nothing about the value (maintainer 2026-10-10: "der Ton
  ist immer gleich lang gehalten"); a first cut re-sounded it on every tick of a drag, which only
  machine-gunned the note. The gate row has no double-click-to-loaded-value: clicking to hear is
  its main gesture, and two such clicks counted as a double-click reset the gate to the preset's
  value. TIE and SLIDE are now bands of five knob positions each above 100 %, so a plain turn
  lands on them (TIE used to be a single tick between 100 % and SLIDE, reachable only with Shift
  — maintainer 2026-10-11: "ohne Shift … wäre natürlich geiler"). Stored values are unchanged.

### Changed
- **In a DAW the MASTER module is off and locked (VST3).** It renders dimmed with its enable,
  reset, VOL and TEMPO inert, and the engine runs at unity level with mute ignored and the tempo
  taken from the host; the MasterVol/MasterTempo modulation targets do nothing there. Why: in a
  host, mute, level and tempo belong to the track and the project (maintainer 2026-10-05: "ein
  Mute mache ich ja auch über die DAW"), and a knob that looks live but does nothing is a trap.
  The stored values are untouched, so the same patch keeps its mute, level and tempo in the
  standalone; the standalone itself is unchanged. Two consequences by design: a quiet patch
  arrives at full level in the host (the track fader is the one level, so all instances are
  level-matched), and VOL tremolo is a standalone-only effect (route the LFO to the generator
  amplitudes instead). Part of AD-13: multitimbral JASS is several plugin instances on several
  DAW tracks, not a host inside JASS.
- **The DAW's parameter list is grouped by module, readable, and no longer offers a lane for
  every sequencer cell (VST3).** Each rack module is now a VST3 unit (a folder in hosts that show
  units), and the names read `FILTER Cutoff`, `STEP SEQ Step 17 Pitch`, `PERC Lane 2 Step 17`
  and `MOD MATRIX Slot 3 SRC` where they used to read `STEP SEQ 17`, `PERC Step2_17` and eight
  identical `MOD MATRIX SRC`. The 3072 STEP SEQ and 768 PERC grid cells are registered as not
  automatable: they still travel in the plugin state, the DAW just gets no automation lane for
  them. Why: Bitwig showed one flat list of several thousand entries, most of them unnamed grid
  cells, with the sixty knobs worth automating buried in between (maintainer 2026-10-10:
  "unbrauchbar und auch falsch"). Parameter ids are unchanged, so edits saved with earlier builds
  keep loading. Whether a host hides non-automatable parameters or shows units as folders is the
  host's call: Bitwig 6.1 hides the cells but keeps the list flat (checked 2026-10-10), which is
  why the module title stays as a prefix in every name.
- **No more "MIDI CC" parameters in the DAW (VST3).** VST3 has no MIDI CC events, so JUCE
  emulates them with 16 x 130 parameters named `MIDI CC 0|1` and so on; Cubase lists all 2080 of
  them next to the rack modules. JASS reads no controller, no pitch wheel and no aftertouch, so
  the emulation is now switched off and the entries are gone (maintainer 2026-10-10 in Cubase:
  "hunderte von Midi Noteneintraegen"). Nothing JASS reacts to has changed.
- **The PERC grid is no longer a set of parameters (AD-14, Story 18.5 stage 1).** Its 4 x 768
  cells live in the instrument's pattern memory, not in the parameter tree, so a DAW's list
  shows PERC's knobs and nothing else. Presets keep their shape (the `Lanes[].Steps` rows),
  the LiveState too, and a DAW project saved by an earlier build opens with its grid intact
  (the old cell parameters are folded in once). Two consequences by design: RANDOM leaves the
  drum pattern alone (it used to scramble it along with every other parameter), and the PERC
  module's own reset now empties the grid as well as its knobs. Why: a pattern is content you
  write into the instrument, not a control the DAW automates; the flag of 18.4 hid the cells in
  Bitwig but not in Cubase, and the coming single-purpose instruments cut from JASS inherit
  whatever the pattern is (maintainer 2026-10-10: "das Thema muessen wir ordentlich loesen").
- **The STEP SEQ figure is no longer a set of parameters either (AD-14, Story 18.5 stage 2).**
  Its 768 steps — pitch, on/off, accent and gate, 3072 cells — live in the same pattern memory
  as the drum grid, so a DAW now sees JASS's knobs, switches and combos and nothing else: about
  150 parameters, grouped by module, instead of some 4000. In the rack nothing moves: the step
  knobs, the corner switch (off, on, accented), the GATE row, the pages, the LEN line, the write
  cursor, keyboard recording, audition and the playhead all work as before, and double-click on
  a step still restores it as the preset loaded it. Presets keep their shape (the `Steps`
  array), the LiveState and MIDI import/export too, and a DAW project saved by an earlier build
  opens with its figure intact (the old cell parameters are folded in once). As for the drum
  grid: RANDOM leaves the figure alone, and the module reset empties it on every page.
- **The DAW's module folders are sorted like the rack.** Parameter groups now come in rack-zone
  order (GENERATORS, MODULATION, PROCESSING, VISUALIZATION, MASTER BUS, INPUT) and
  alphabetically within a zone, instead of the order the modules happened to be added to the
  project over time (maintainer in Cubase 2026-10-10: "warum sind die Parameter unsortiert?").
  Cubase in particular orders the folders by their numeric unit id, which JUCE hashes from the
  group's id string — so each group now gets an id whose hash falls into its slot of the
  sorted order, and the folders come out in rack order there too (maintainer 2026-10-11: "OSC 1,
  SUB, OSC 2, OSC 3"). Safe to change: VST3 parameter ids are hashes of the parameter id
  strings, untouched, so projects keep loading. The order of the parameters INSIDE a folder is
  the host's: Cubase sorts them by parameter id, and those ids cannot change without breaking
  every saved project.

## [2026.10.1] – 2026-10-03

### Changed
- **`RackLayout.json` is grouped by zone, one module per line.** The file now reads
  `"GENERATORS": [ { "id": "osc1", "vis": true, "alignR": false }, … ]`, zone by zone in rack
  order, with every zone present; a module's position is its place in the zone's list, so
  moving a line moves the module, and cutting a line from one zone and pasting it into another
  moves it there. Why: the flat list — thirty-eight records of five lines each, with the zone
  and a position number repeated in every one — was hard to read, let alone edit (maintainer
  2026-10-03: "sehr unübersichtlich"). A preset's `RackLayout` field has the same shape. The old
  flat `{id, zone, pos, vis, alignR}` list still loads, from presets and from the file; a file in
  the old shape is rewritten grouped on the next start.

### Fixed
- **STEP SEQ help no longer says it "replaces" the ARPEGGIATOR.** It does not make the arpeggiator
  obsolete; the two take the same place as the note source, so only one can run and switching
  one on switches the other off. The sentence now says that (maintainer 2026-10-03: "das
  verstehe ich nicht").

## [2026.10.0] – 2026-10-02

### Added
- **GRAIN — granular synthesis on the SAMPLER's material (story 17.1).** A new generator module
  plays whatever SET the SAMPLER holds as a cloud of short grains: **POS / SPRAY** place the grains
  in the recording and scatter them, **SIZE** (5–300 ms) and **DENS** (grains per second) shape the
  cloud, **PITCH** transposes each grain at random and **QUANT** snaps that spread to a scale
  relative to the played note, so the spray becomes a chord instead of a smear. POS, SIZE, PITCH,
  AMP and PAN are MOD MATRIX targets; the patch it was built for is CHAOS X → POS, a deterministic
  wander through a recording. The SAMPLER may stay off — its SET is the material, one loader for
  both. Hidden by default (the rack is full); old presets load bit-identical. It is a texture
  generator, not a pitch-shifter: story 12.3 measured granular repitching at negative SNR and gave
  that job to STRETCH — here the artefacts are the sound. Three contracts that came out of
  measurement: the cloud runs on through the ADSR release, a full grain pool drops the new grain
  rather than cutting an old one (no clicks — DENS simply saturates), and the level is normalised
  to stay within ±3 dB over the whole DENS × SIZE range. Ships as the `Grain Cloud` preset on F9.
- **GRAIN · KEY — pitch-synchronous mode (story 17.2).** With KEY on, one grain fires per period of
  the played note, so the repetition rate *is* the pitch (FOF / VOSIM) and the grain content is no
  longer transposed — the sample's own formants stay where they are: a vocal, a bowed string, a
  bell played chromatically with its timbre intact. DENS is ignored (greyed); SIZE sets the
  formant width and is capped at two periods of the note, where the measured level stays flat
  across the keyboard. PITCH and QUANT shift the formant, not the pitch. Off by default; 17.1
  presets unchanged. GRAIN's header names the SET it plays — the module has no set selector of
  its own, and the first question at the instrument was "which sample is this?".
- **SAMPLER loads MP3.** JUCE 9.0.2 enables its MP3 decoder, so LOAD, FOLDER sets and `.sfz`
  regions accept `.mp3` next to WAV / AIFF / FLAC — a drum kit cut from a recording goes straight
  in instead of through a converter first. Two limits of the format: encoder padding at the start
  means a loop point is not seamless the way a PCM loop is, and a variable-bitrate file without a
  length header may end in a short silent tail. Use MP3 for one-shots, pads and GRAIN material;
  keep loops on WAV, AIFF or FLAC.

### Changed
- **Loading a preset shows exactly the patch.** Modules the preset leaves switched off are hidden
  on load; MASTER BUS, the KEYBOARD and the displays stay as they are, and the header's MODULES
  menu brings any module back. The rack already had one half of this rule — a module a preset
  left *on* is revealed, a hidden module is forced silent — and the missing half left every
  preset reading as twenty modules of which fourteen were off (maintainer's call, 2026-10-02).
  Start-up is untouched: the LiveState restores the bench as you left it. A stored layout now
  decides zone, order and alignment; for the patch modules, visibility follows the switch.
- **RESET in the header is every module's own ↺ pressed at once — and nothing else.** Two kinds
  of reset used to overlap: the header's RESET set the sound to Init *and* restored the factory
  rack layout, the zone and MODULES-menu resets restored layouts too. Now the axes are separate.
  RESET resets content: the Init sound, the STEP SEQ emptied (a bare parameter reset left every
  step on at the root), WAVETABLE back to its built-ins, the F-key bank back to the demos — the
  last one now also from the PRESETS module's own ↺. Init now also switches the MOD MATRIX *off*:
  with every slot empty it does nothing to the sound, and since a module that is on must be
  visible, an on-but-unused matrix would sit in every Init rack (its parameter default stays on,
  so presets from before the switch existed keep routing). Which modules stand where is
  untouched, except that what Init switches on is shown again. The MODULES menu's reset and the zone ↺
  own the layout, as their help always said.
- **The default rack is a file, not code: `%AppData%\JASS\RackLayout.json`.** One line per
  module — zone, position, visible, right-aligned — the same shape a preset's `RackLayout`
  field has had since 4.3, now complete and on its own. "Reset layout" and the zone ↺ restore
  *this*; a preset's own layout overrides it while that preset is loaded. The file is written on
  first run from the shipped defaults and rewritten by the new **Save as default** button in the
  MODULES panel, or by hand. Why: wanting NOISE on the stock rack must never mean recompiling
  JASS (maintainer, 2026-10-03) — until now the only place that knowledge lived was a flag per
  module in the source. The shipped seed is the Init set: only the modules the header RESET
  switches on (OSC 1–3, ENVELOPE, the displays, MASTER BUS, KEYBOARD) start visible;
  the fourteen that used to stand there switched off (NOISE, WAVETABLE, STRING, SAMPLER, STEP SEQ,
  PERC, LFO 1–3, ARPEGGIATOR, FILTER, DISTORTION, WAVEFOLD, CHORUS, DELAY, REVERB) are one
  MODULES click or one line in the file away. A module added in a later version is not in an
  older file and simply keeps its shipped default there.
- **JUCE 9.0.0 → 9.0.2.** No API JASS uses changed. What it brings here: WAV files with a missing
  final pad byte load again, malformed audio files are rejected by the library before our own
  guards, the MP3 decoder above, VST3 hosting fixes.

### Fixed
- **A module the preset does not know stayed on screen.** Loading a preset applied its stored
  rack layout on top of whatever was showing, so a module added after that preset was saved kept
  the previous patch's visibility: once `Grain Cloud` had shown GRAIN, `Sampler Demo` and every
  other older preset showed it too. A preset's layout now starts from the factory layout, so a
  module it has no entry for falls back to its default — hidden for GRAIN — exactly as a preset
  with no layout field at all always did.
- **The SAMPLER's LOAD / FOLDER and WAVETABLE's LOAD WAV dialogs reopen where they last picked.**
  They opened in their AppData folder every time — JUCE hands the native dialog an explicit start
  folder, which overrides Windows' own recent-folder memory — so loading three files from a sample
  library meant navigating there three times. Each chooser now remembers the folder of its last
  pick in a new `Settings.json` beside the preset banks; the SAMPLER's two buttons share one
  memory, and a folder that has since vanished falls back to the AppData default. Preset dialogs
  are unchanged — they belong in the Presets folder on purpose.
- **Sampler PAN as a matrix target only worked while another PAN target was active.** The
  auto-pan predicate in the voice never listed `SamplerPan` (since 12.1); a routing to SAMPLER PAN
  alone changed nothing. Found while adding GRAIN's pan to the same line.
- **GRAIN, after the code review of the GRAIN line (2026-09-24).** Six behaviours the review
  turned up before the release — none audible on the demo preset, all of them on a real patch
  sooner or later:
  - Every voice drew the *same* random sequence, so a chord was identical clouds summing
    coherently (+6 dB, no thickening). Each voice now has its own stream.
  - Switching GRAIN off cut every sounding grain on one sample. Grains in flight now finish.
  - The cloud's pitch was frozen at note-on; GLIDE and the STEP SEQ's SLIDE passed it by. Both
    modes now follow the voice's glided pitch like the oscillators.
  - KEY was out of tune above MIDI 119 (an 8 kHz cap). The cap now covers the full keyboard.
  - Turning DENS *up* took effect only after the old period had run out — up to a full second.
  - With the ENVELOPE module off, note-off ended the cloud on the 10 ms gate as a hard cut. It now
    stops spawning and lets the sounding grains finish.
  Also: a MOD MATRIX slot's QUANT now works on a GRAIN → PITCH routing (it snapped FREQ routings
  only), and the shipped `Grain Cloud` preset carries the KEY field a v10 file is meant to write.

## [2026.09.1] – 2026-09-21

### Added
- **Filter keytracking (TRACK, 0–100 %).** The cutoff follows the played pitch, so a resonant
  filter keeps the same timbre across the keyboard instead of reading dull low and choked high —
  standard on the classic monosynths, and the missing piece a resonant bassline needs to speak
  evenly over two octaves (surfaced by the Los Niños and Roboter sequencer work). 0 = off (a
  fixed cutoff, exactly as before — old presets and the default patch are byte-identical); 100 =
  the cutoff tracks note-for-note in octaves, referenced to C4. It rides underneath everything
  else: accent, LFO and matrix modulation all stack on the tracked cutoff.

## [2026.09.0] – 2026-09-02

### Added
- **STEP SEQ and PERC hold up to 768 steps, shown as sixteen 48-step pages (story 16.3).** Two
  songs in a row had hit the same wall: pop music phrases in 2/4/8 bars — 32/64/128
  sixteenths — and the old 48-step maximum (a UI-geometry number, not a musical one) could
  not hold a 4-bar figure. The grids stay exactly as they were; **< / >** in the module
  headers page through the pattern (the read-out says shown page / pages — prev/next rather
  than one button per page, so raising the cap never widens the header), a dot marks the
  page that is playing, and a
  **FOLLOW** latch flips the view with the playhead (stepping a page by hand pauses it — the
  display must never flip away under an editing cursor; latching again jumps back). Writing
  a figure crosses pages by itself, PERC's COPY stamps across pages, and MIDI import/export
  carries the full length. 768 = 16×48 is a deliberately generous ceiling: the parameter list
  of a plugin is fixed at construction, so "as many as the song needs" has to be "more than
  any song will ask for" — and the Roboter full-melody test showed a whole song line wants
  ~400 steps, so the story's original 4 pages became 16 (the arrays cost kilobytes; the real
  price is parameter count, accepted). Old presets load and sound bit-identically (steps
  beyond their saved length default to silence — LEN rules, as always). Known trade-off,
  same as 16.2: the LEN ranges changed, so normalized VST3 automation of LEN from older
  sessions remaps; the standalone is unaffected.
- **Long figures stay navigable, in the file and in the rack.** Every step object in a saved
  preset now leads with its running index (`"Step": 137`) — pure orientation while paging
  through the file; the loader keeps reading by position and ignores it, exactly as it
  ignores the spelled note "Name". And the STEP SEQ header shows a live "137/384" read-out
  beside the pager while the figure runs: with up to 16 pages, the playing-page dot alone
  no longer says where in the figure the playhead is.

### Changed
- **A fresh STEP SEQ figure is an empty grid, not 48 cells on the root.** The step default was
  "on", so a reset — or a new patch — lit every cell playing the root note, and the reset
  button that promised to "empty the pattern" did the opposite. Now a step defaults to a rest,
  the way every hardware sequencer and JASS's own PERC grid already behave: you fill the figure
  in. Existing presets are unaffected — each stores its playing steps explicitly, so a step it
  never mentioned never sounded — and they trim their empty tails away on the next save.
- **The LEN knobs move in steps of 8; Shift keeps single steps.** With 768 positions on one
  knob, a bare wheel notch used to jump ~31 steps and a drag landed on arbitrary values —
  LEN is aimed at musical lengths, and those are multiples of 8 in practice. Shift is the
  fine control it always was, and the right-click value box still takes any exact number.
- **Presets store only the steps a figure uses.** Saving used to write every step slot the
  build supports — tolerable at 48, but at 768 every patch would carry ~750 lines of
  "Off C3" and four 768-dot drum rows, and these files are meant to be read by eye. The
  writer now stops at LEN, extended to the last step/hit that differs from the default so
  material parked beyond the LEN line still round-trips. MOD MATRIX slots on "Off" stay out
  of the file for the same reason (the active routings compact upward on reload — slot
  order carries no meaning). No format change: the reader has always treated a missing
  step or slot as the default, so old (longer) and new (shorter) files load alike.

## [2026.08.13] – 2026-08-31

### Changed
- **JASS is licensed under the AGPLv3 now** (was GPLv3). JUCE 9's free tier is AGPLv3 — the
  README had still described the old GPLv3 dual licence — and relicensing the app itself keeps
  the combination clean. For a desktop instrument the AGPL behaves exactly like the GPL; the
  network clause only matters for hosted services. The README also states the verification
  model plainly (no test rig — by eye and ear against measured references), and the internal
  planning artifacts left the repository for its public life.

## [2026.08.12] – 2026-08-31

### Added
- **STEP SEQ shows where the figure ends.** A red line after step LEN — the knob-row
  counterpart of PERC's dimmed beyond-LEN cells (dimming was no option here: a grey knob
  already means a rest, and two grey reasons cannot be told apart). It moves live with the
  LEN knob.
- **PERC carries 48 steps now too (story 16.2).** The grid grows to 3 bars of sixteenths —
  matching the sequencer, and two Los Niños cycles line up against a 48-step drum pattern.
  The module takes W24, four columns less than STEP SEQ: boxes pack denser than knobs, and
  the lane-name column gave up the air it kept between the names and the module edge
  (maintainer, by eye, 2026-08-31). Steps 33–48 register after every existing parameter (the same
  append-only discipline as the sequencer's); old presets load bit-identically, COPY/x2 and
  the lane strings in preset files simply span 48 now.
- **STEP SEQ carries 48 steps now (story 16.2).** The module grows from 20 to 28 rack
  columns: two rows of 24 step knobs — 3 bars of sixteenths, or exactly two Los Niños
  cycles — with the knobs their usual size and the spacing a hair tighter than before
  (maintainer's pick over a full-width variant whose spacer cell read as wasted air). Steps 33–48 are
  REGISTERED after every existing parameter — the append-only contract, old DAW state keeps
  its indices — but DISPLAYED in musical order via the new `ModuleSpec::bodyOrder`, which
  exists precisely to decouple those two orders. Old presets load bit-identically (new steps
  default to rests); the accent row, the GATE/TIE/SLIDE row, MIDI import/export and the write
  cursor all extend across the new steps.
- **The ADSR curve folds away — and starts folded (story 16.2).** A CURVE latch in the
  module's title bar shows or hides the envelope display; folded, the module is just its
  knob row, and the rack re-packs live — the modules below shift up, and back down when the
  curve returns. Since the sequencers took the width, ADSR lives among the flat modulators
  and ships folded (the curve is a look-up, not a thing to stare at). The fold is view
  state, never part of a preset, and the window's height budget always counts the expanded
  size, so unfolding can never overflow it.

## [2026.08.11] – 2026-08-30

### Added
- **PERC steps copy with one click.** Two new buttons in the module's title bar, both visible
  — no context menu, the house rule. **COPY** latches a stamp mode: click the source step (the
  whole column, all four rows) and every further click plants it on another step; right-click
  re-picks the source, a second COPY ends the mode. **x2** appends the pattern behind itself
  and doubles LEN (capped at the 32-step grid) — the classic drum-machine "same bar again,
  then vary the copy". Both write plain parameters, so presets, LiveState and the grid's own
  painting see the result exactly like hand edits.

## [2026.08.10] – 2026-08-30

### Added
- **STEP SEQ loads and saves MIDI now (story 15.8).** Two buttons in the module's own title
  bar — **LOAD MIDI / SAVE MIDI**. LOAD MIDI opens a `.mid` transcription as the figure: the
  grid is 1/16 anchored on the first note, velocities become the accent row by clustering
  (never read continuously: a transcription's wobble is noise, its two classes are signal),
  note lengths become per-step gate up to TIE and SLIDE with the 303's overlap convention,
  and a looped transcription is folded to its detected cycle, so a 240-note Los Niños rip
  comes in as its 24-step figure with velocities and lengths averaged across the passes. The
  figure latches to its most frequent note and simply starts playing, like a loaded sequencer
  patch. SAVE MIDI writes the figure back out (480 PPQ, one cycle, engine velocities 127/100,
  TIE chains merged into one note) for the DAW. One documented asymmetry: a pitch-changing
  TIE exports as the 303 overlap and reimports as SLIDE — MIDI cannot carry the difference.
  Errors are as loud as the preset path's. The design's first pick — teaching the preset
  LOAD/SAVE dialogs `.mid` — fell to a platform fact: the native chooser shows one combined
  filter entry, so the dialog could not separate "whole patch or just the figure?" up front;
  the module's own buttons answer that before any dialog opens (maintainer, 2026-08-30).

## [2026.08.9] – 2026-08-29

### Added
- **Presets store the drum pattern and the mod routings as structures now (FormatVersion 9).**
  The same cure v7 applied to the STEP SEQ figure, extended to the two remaining knob dumps:
  PERC's 140 flat keys become `"Lanes"` — one object per lane with `Note`, the generated GM
  drum `Name`, `Amp`, `Pan` (omitted when centred) and the step row as one readable string
  (`"Steps": "X...X...X...X..."` — exactly what the grid shows) — and MOD MATRIX's flat
  `Slot1Source`/… keys become `"Slots"`, one object per routing with `Source`, `Module`, the
  canonical `Param` index plus its generated `ParamName`, `Amount`, and `Quant` (omitted at
  Off). Values are untouched — this is structure only, so a re-saved preset sounds
  bit-identical — and every older file still loads: the flat keys remain readable forever,
  and the loader feeds the new arrays through the same spec-driven mapping as before, so the
  choice-label and legacy-key logic keeps living in one place.
- **Preset files write every field now, defaults included (FormatVersion 10).** v7–v9 kept
  the common case terse — a plain step omitted `Accent`, a full-length step its `Gate`, a
  centred lane its `Pan`, an unquantized slot its `Quant`. Terse is only a virtue for the
  writer: whoever *reads* the file has to know every default by heart (maintainer,
  2026-08-29). Loading still accepts omissions (missing ⇒ default, unchanged since v3) —
  only the writer stopped producing them.
- **Los Niños has its drums now — and a kit of its own.** The demo preset's percussion
  used to be the acoustic SamsSonor kick and snare stamped on every beat; against the
  record that read as one undifferentiated thump. A percussion stem of the original
  (separated with lalal.ai, measured with the audio-measure workflow) showed why no
  amount of level-tweaking could fix it: the record's kick is a *Synare-style electronic
  boom* — a sine that starts at ~105 Hz, holds, and glides to ~45 Hz over 300 ms — and the
  backbeat "Tschak" is not a hi-hat at all but a gated noise burst centred at 200–550 Hz
  ("more a car door slamming than a hi-hat", and the measurement agreed: nothing above
  9 kHz). Both sounds are now **synthesized from the measured curves**
  (`tools/synth_losninos_kit.py`) and ship in a new seeded kit, **LosNinosDrums**,
  alongside the top velocity layers of SamsSonor (CC BY-SA 4.0) for snare, toms and hats.
  The preset plays the classic alternation the ear expects — kick on the downbeats, slam
  plus snare on the backbeats, a quiet low tom keeping the record's continuous low pulse —
  which the stem justifies: the two beat classes differ almost only above 900 Hz, so the
  alternation is written into the *sounds*, not faked by dropping the low end.
  (`Samples/*.flac` now embeds alongside `*.wav`/`*.sfz` so a kit can seed FLAC.)
- **Every step has a length now — up to TIE and SLIDE (story 15.7).** The new GATE button in
  STEP SEQ's header flips the 32 step knobs to their second meaning: the step's gate, one
  continuum from 5–100 % of the step up to two values past the top — **TIE** (the note holds
  through the boundary and the next step takes over *without a new attack*) and **SLIDE** (the
  same, but the pitch glides — the 303's slide, the last mechanism every classic acid box has
  that JASS lacked). The BeatStep Pro's model, chosen in the 15.6 market survey: staccato →
  legato → glide on one knob. The global GATE still scales all plain steps, a step's default
  is 100 % — so every existing preset sounds bit-identical. Preset files store the value in
  each v8 step object as `"Gate": 36` / `"Gate": "TIE"` / `"Gate": "SLIDE"`, omitted at 100.
  Per-step gate knobs were tried and thrown out in 15.1 ("they were all sitting at 1") — what
  changed is a measured preset that needs them: the Los Niños original separates its two
  accent classes by *length* as much as by level (87 % vs 36 % of a step), which no accent
  flag can express. **Los Niños now carries exactly those measured lengths.**
- **STEP SEQ has an accent row (story 15.2).** The corner switch of every step now cycles
  off → on → **accented** — the TR-909's "press the same button again" gesture, so 32 accents
  cost no rack space — and the new ACCENT knob sets what an accent does: the step plays louder
  and the filter opens for it (the TB-303/SQ-10 recipe; at 0, accents change nothing). Under the
  hood an accented step is simply emitted **hot** (MIDI velocity 127 against the plain 100), and
  the voice maps velocity onto gain and cutoff — which means a MIDI keyboard now also plays
  touch-sensitively exactly as far as ACCENT is turned up, and a future MIDI export carries the
  accents for free (the Los Niños reference MIDI encodes its accent row as exactly two velocity
  classes). The market survey behind story 15.6 showed this per-step second class is the one
  mechanism every classic sequencer has and JASS lacked — it is what the Los Niños preset
  fakes with rests, and what parked the Kraftwerk attempt.
- **Presets store the figure as music now (FormatVersion 7).** The STEP SEQ block writes its
  steps as an array of note objects — `{ "On": true, "Note": 46, "Name": "Bb1", "Accent": true }`
  — instead of 64 flat knob fields. The absolute MIDI note is canonical (resolved against the
  latched root; the figure still transposes with the played key), the spelled name is generated
  for the reader's eyes and ignored on load, so the two can never diverge. Older presets keep
  loading unchanged, and are auto-migrated with a backup, as always.
- **Los Niños plays the real figure now.** The MIDI transcription of the original shows all
  24 sixteenths sounding, in two classes — long/loud versus short/quiet, the Korg SQ-10's
  accent row. Until 15.2 the preset could only fake that by leaving the quiet class out; now
  the rests are gone and the loud class carries the accent flag (the three high fills sit
  *between* the two classes in the original and stay plain). The two shipped sequencer
  presets (Los Niños, DAF Beat) are re-saved in the new v7 step-object format; DAF Beat's
  figure itself is unchanged — whether it wants accents is an ear decision, not a data one.
- **The write cursor can move backwards now: ← / → navigate, BACKSPACE takes back the last
  note.** Writing a figure by playing it (15.4) only ever ran forward — one slip meant reaching
  for the mouse, clicking the step knob and re-aiming. The arrow keys move the ring without
  touching the figure, BACKSPACE steps back *and* switches that step off — the pitch survives
  (the SPACE rule), so re-writing or re-enabling the step restores it. All three keys are only
  claimed while the ring is showing; outside of writing they keep their meaning (the market
  survey for story 15.6 showed this is the one gesture every step-entry grammar has and ours
  lacked — the 303's BACK button, Ableton's Left arrow). The help pages now also name ESC as
  the way out of writing, which shipped in 2026.08.8 but was nowhere to read.

### Fixed
- **Format upgrades no longer rotate the MOD MATRIX targets.** The v5→v6 param-order remap
  guarded itself only by "does the file carry `SlotNModule`?" — true for every v6+ file too, so
  each FormatVersion bump since v7 re-applied the permutation to already-sorted indices and
  quietly moved routings one step (Alle OSC: FREQ→FB→DETUNE→AMP). Found during the v9 bump when
  a converted preset's drift slot came back pointing at feedback. Both migration passes are now
  gated on the file's actual version (`< 5` / `< 6`), and the seeded demo presets in AppData were
  restored from their repo originals (the drift slot of DAF Beat, Chaos Melody, Matrix Showcase
  and Helikopter had been rotated by the v7/v8 upgrades).
- **A rest's pitch knob is editable again.** Switching a step off — with the corner switch,
  SPACE while writing, or BACKSPACE — greyed its knob *and* took away the mouse, so re-pitching
  a rest meant switching it back on first (and hearing it) just to turn the knob. But a rest
  deliberately keeps its pitch (that is why SPACE and BACKSPACE don't clear it), so the knob now
  only dims: a rest's note can be dialled in and auditioned while the step stays silent in the
  figure. Mode-irrelevant knobs (say, STEREO's WIDTH outside Pseudo-Stereo) still lock the mouse
  out — there the value genuinely does not apply.
- **The step switch is easier to hit.** Cycling a step (off → on → accented) demanded pixel
  aim at the little box. Its clickable area now extends into the cell corner's empty air —
  roughly double the target — while the drawn box stays exactly where and what it was.
- **Double-clicking a knob now returns it to the loaded preset's value** — instead of wiping
  it to the factory default, which is what silently happened before: a JUCE automatism, never
  a JASS decision, and with click-to-audition a trap (two quick clicks on a step knob reset
  its pitch to 0). The preset baseline is the safe version of the same idea: an untouched knob
  already sits on it, so the gesture cannot fire by accident — it only ever un-does your own
  twisting, the one-gesture way back after comparing. On an unsaved working state (no clean
  baseline) a double-click does nothing. Typing an exact value stays on right-click.
- **Step preview, entry and the note boxes follow the root that actually sounds.** The figure
  transposes with the latched key, but clicking a step previewed it over the keyboard's C — with
  Los Niños latched on Bb, the click sounded a different note than the loop played at that very
  step, so a melody could not be assembled by ear (maintainer, 2026-08-23). Preview, write-by-
  playing and the boxes' note names now all resolve over one reference: the latched root while a
  figure runs, otherwise the keyboard's current C as before. That also makes playing a figure in
  over a running latch WYSIWYG — the keys played are the notes the figure then plays.
- **Loading a preset now lands it exactly as saved — every time, on the first try.** Presets
  sometimes arrived scrambled and had to be loaded two or three times "until everything fits".
  The cause was structural: applying a preset writes ~700 parameters (factory reset + the file's
  values), and every single write fired the parameter couplings meant for hand gestures — the
  MOD-MATRIX auto-enable re-evaluated on each of its ~24 slot fields, the ARP/STEP-SEQ exclusion,
  the CROSS-MOD operand coupling — all reacting to half-applied intermediate states. Worse, the
  couplings' auto-enable memories ("*we* switched this module on, so we may switch it off again")
  survived the preset change, so the result of a load depended on which patch was loaded BEFORE —
  repeated loading merely converged on the right state. A saved preset is a snapshot taken after
  every coupling already ran, so it is now applied verbatim: the couplings stay silent during the
  load and their memories are cleared with the outgoing patch. Hand gestures behave exactly as
  before.
- **Loading a preset silences the previous patch's voices.** Nothing ever did: a note held (or
  still ringing) across the switch kept its voice alive and playing through the NEW patch's
  parameters — and when the new patch runs the STEP SEQ, the sequencer's chord filter swallows
  the key's later note-off, so the leftover voice hung forever. Switching from GrandPiano to
  DAF Beat left a saw drone running under the beat; the rack looked exactly like the preset,
  because it *was* the preset — the dirt was a voice from the patch before. Every load now
  requests a hard all-voices stop, executed at the top of the next audio block, before the new
  patch plays a note. The last piece was intermittent — sometimes a saw C4 still hung until the
  next keypress chased it away: every load also fires the "generator newly enabled" edge that
  re-arms the auto-play drone, racing the latch start by a few audio blocks. That edge now yields
  to a latched figure and to held keys — the drone only re-arms when the instrument is otherwise
  silent, which is the only time it was ever wanted.

## [2026.08.8] – 2026-08-23

### Added
- **New demo preset "Los Ninos" (F12).** Liaisons Dangereuses' "Los Niños del Parque" (1981,
  MS-20 + SQ-10) as a sibling to DAF Beat — same school, different trick: where Mussolini
  hammers straight 8ths, this figure is a **24-step (6-beat) loop running polymetrically over
  the 4/4 drums**, so bass and beat realign only every three bars. Measured from the record
  (54 folded cycles): 114 BPM, Bb1 pedal with the beat-3 note displaced onto the 16th after
  the beat, Db3/Ab2 accents, and the Db3→Eb3 pickup into the cycle's downbeat; saw through a
  dark resonant lowpass (≈330-420 Hz, Q 2.6 — the MS-20 squelch), swept per 8th by the same
  LFO→cutoff trick DAF Beat uses. Figure refined against two ear-played covers and the
  maintainer's ear — the analysis alone misread one position (Gb1's 3rd harmonic sits exactly
  on Db3's fundamental; the ear broke the tie).
- **The KEYBOARD help names the range.** 88 keys, A0–C8 — the full piano layout, matching a
  grand or an 88-key digital piano — and the note that MIDI input is not limited by the
  visible range. It was nowhere to read; now it is where a player would look, on the
  module's own help page.
- **QUANT — a per-row scale mask in the MOD MATRIX.** Pitch modulation had one failure mode this
  synth already paid to learn (story 14.1): continuous detune across notes reads as *out of tune*,
  not as analog. Quantized jumps are a different animal — they are not detune, they are **notes**.
  QUANT snaps a row's pitch contribution to a scale (Chromatic / Major / Minor / Pentatonic), so
  S&H or Chaos on FREQ stops being random wobble and becomes a random-but-in-key melody over the
  held note — the modular classic S&H → quantizer → VCO. It sits on the ROW, not on the target,
  and snaps each row *before* the rows sum: a smooth vibrato row keeps gliding right next to a
  quantized melody row. Off by default; existing presets are untouched. The MOD MATRIX takes the
  full rack width for the extra combo — the whitespace the 30-column grid once "only gained" is
  exactly what the fifth control now spends.
- **CHAOS — a Lorenz attractor as a modulation source.** Deterministic chaos instead of
  randomness: the orbit never repeats, but it is not noise — it wanders with intent, which is
  exactly what a periodic LFO cannot do and a random generator overdoes. The module exposes
  **two** matrix sources, **Chaos X** and **Chaos Y**, and that is the point: both ride the same
  orbit, so two routings (say X → FILTER CUTOFF, Y → WT POS) drift *together but not alike* —
  one gesture in two colours, something two independent random sources can never produce. One
  global attractor drives all voices (correlated movement reads as intent; per-voice chaos would
  just read as blur), it free-runs — notes do not restart it — and the rings show the very same
  values the voices modulate with. RATE sets how fast the orbit turns.
- **Two new LFO shapes: S&H and One-Shot.** Until now every LFO wave was smooth and periodic —
  fine for vibrato and wah, useless for two other kinds of movement. **S&H** (sample & hold)
  draws a new random level each cycle and holds it: stepped motion, the classic modular
  step-randomizer, and with SYNC it steps in time. Every voice draws its own sequence — eight
  voices stepping in lockstep would read as one mono effect, not as life. **One-Shot** runs a
  single full-to-zero sweep per note and then holds, which makes modulation *event-based*
  instead of cyclic: a per-note gesture (a pluck-style cutoff drop, a pitch fall-in) without
  burning the pitch envelope. One honest limit: the little modulation rings — and master-bus
  routings — are fed by a free-running display LFO that never sees a note-on, so a One-Shot
  ring parks dark at idle. One-Shot is a per-note concept; the master bus has no notes.

- **DELETE — presets can finally be deleted from the app.** SAVE and LOAD existed; removing a
  preset meant leaving the app for the file explorer. The new DELETE button next to them opens
  the same chooser, asks once, and moves the file to the **recycle bin** — never a hard delete.
  Any F-key still pointing at the deleted preset is cleared along with it.
- **Self-FM (FB) reaches the WAVETABLE and SUB generators.** The FB knob has lived on OSC 1–3
  since July, but the two generators where it pays off most went without: on a wavetable the
  same feedback depth sounds different on every table and POS (the feedback works on the frame's
  own spectrum), and on the SUB it morphs the clean sine toward a brighter, saw-like bass without
  needing a second oscillator. Both knobs are mod-matrix targets (`WT FB`, `Sub FB`), so an
  S&H or envelope can now drive the growl. Existing presets are untouched — the new knobs
  default to 0.

### Fixed
- **Saved presets write clean numbers again.** Parameters live as 32-bit floats; casting one
  straight to double dragged its binary error into the JSON — a knob set to 0.6 was saved as
  0.599999964237213, which made presets unreadable and diffs noisy. The writer now emits the
  SHORTEST decimal that parses back to the very same float ("0.6"), so the file is cosmetic-
  clean while every value stays bit-identical. Deliberately NOT blanket rounding: two fixed
  decimal places would have silently doubled a 5 ms attack to 0.01.
- **Figure-writing mode now has real exits: ESC ends it, and loading a preset clears it.**
  Entry into writing mode is deliberately cheap (15.4: touching any step knob moves the write
  cursor there), but the only exits were writing past the pattern's end or switching the module
  off — so tuning one step by ear left the sequencer armed indefinitely, with every played key
  overwriting the figure, and a freshly loaded preset inherited that armed cursor from the
  previous patch. ESC now stops writing (matching its "stop editing" meaning everywhere), and
  the shared preset-load path drops the cursor — a loaded figure is exactly what the next
  played key would have overwritten.
- **Loading a preset no longer arms the STEP SEQ write cursor.** Every preset with an active
  step left the sequencer in figure-writing mode (ring on a step, keys overwriting the
  pattern instead of playing it). The step ON/OFF switch previews its step on click — but the
  preset loader replays every switch through the same notification path, so "the preset
  switched a step on" was indistinguishable from "the player clicked it", and previewing is
  what arms the cursor. The knob had learned this lesson in 15.3 (only a gesture with the
  mouse on the control may sound); the switch now carries the same guard.
- **The WAVETABLE BANK picker actually picks the bank now.** Choosing any built-in except
  Basic played *Spectral*: the combo's stock attachment spreads its six items across the
  parameter's full 0–63 range ("Digital" wrote 13, "Vocal" 38 …), and the bank lookup
  clamped every one of those onto the last bank. The display mirrored the same error
  backwards, so it *looked* right while sounding wrong. The SET combo had this exact bug
  and its fix (item index == value) — BANK was simply missed; found by ear when the
  new FB knob was auditioned per bank and every bank growled identically. Renaming or deleting a preset file on disk left
  its F-key erroring on every press, forever. The error message now says what happened — and then
  removes the assignment, so the second press does nothing instead of failing again.
- **A loaded sequencer patch now always enters on the drums' downbeat.** Loading a preset with a
  stored STEP SEQ latch sometimes played the bass permanently off the PERC beat. Two causes, one
  fix: the quantised entry read the drum transport state *before* that block had refreshed it
  (first block after a load saw the previous patch's drums), and a latch loaded over a
  still-running one produced no silence-to-figure edge at all, so nothing re-quantised. The drum
  clock is now resolved before the sequencer block, and a loaded latch explicitly restarts the
  figure at step 0, quantised to the pattern's next bar — the drums are the clock; the bass joins
  them, not the other way round.

### Added
- **The keyboard names the key under the mouse.** A fixed readout in the keyboard's top-right
  corner shows the hovered key as name and MIDI number ("A3 · 57") — a fixed place to look,
  deliberately not a tooltip chasing the cursor. It exists for transcribing: sheet music names
  notes, GM drum tables and SAMPLER ROOT count numbers, and until now only the C keys carried
  a label, so everything in between was counted off by eye.
- **PERC's NOTE knob shows the MIDI number beside the instrument** ("Kick · 36"). Drum
  transcriptions and the GM map speak in numbers; the knob said only "Kick", so transferring
  a template meant guessing which name was which number. The stored value is unchanged —
  the number was always there, now it is visible.
- **Hovering a named read-out shows its full text — and tooltips work at all now.** The rack
  had `setTooltip` calls for years, but no `TooltipWindow`; JUCE shows nothing without one, so
  every tooltip was silent. With the window in place: a value box narrower than its name
  (PERC NOTE "HH Closed · 42") shows the full text on hover, STEP SEQ boxes add the MIDI
  number to their note name ("E1 · 40"), and the module ↺/ⓘ button hints finally appear.
- **SAMPLER ROOT reads as a key, not a number.** The box says "C4" instead of "60" — a root
  is a key, and everything else in JASS already names keys — and the hover adds the MIDI
  number ("C4 · 60"). The stored value is unchanged; typing a number still works.

### Changed
- **AMP and PAN sit together now, at the end of every generator.** OSC 1–3, WAVETABLE, SUB
  and KARPLUS scattered the two across the row (OSC read WAVE·FREQ·AMP·…·PAN); SAMPLER,
  NOISE and PERC already kept them paired. Level and placement are one decision — where the
  generator sits in the mix — so the knobs stand side by side as the module's output stage,
  after the sound-shaping controls. Layout only: no parameter, preset or routing changes.
- **Every level knob is called AMP now — on the knob, in the matrix, and in the preset.**
  Most generators already said AMP (OSC 1–3, WAVETABLE, NOISE, KARPLUS, PERC's own knobs),
  but SUB and SAMPLER said LEVEL, so the rack taught two words for one thing. Both knobs
  and their MOD-MATRIX param labels read AMP now, and the preset fields follow (`Sub.Amp`,
  `Sampler.Amp`, `Perc.Amp1..4` — PERC's knobs were renamed on the panel back in August but
  the file still said Level), because a format that says one thing while the knob says
  another is the same confusion moved into a file. Old presets keep loading: the reader
  falls back to the old key (a new `legacyPersistKey` mechanism, available for any future
  rename), and the shipped demo presets are rewritten. Mod-matrix routings keep their
  slots — nothing saved changes its meaning.
- **STEP SEQ shows notes, not offsets.** A step's value box used to read "+7" — a number you had
  to resolve in your head while the preview already played the actual pitch. The box now shows
  that pitch by name (E1, C3 …), resolved over the same reference the preview sounds: the
  keyboard's current C, following the Up/Down octave keys live. Nothing about the figure changed —
  the stored value is still the offset, and the pattern still transposes with the key you play.
  The knob stays a knob (maintainer's condition), only its read-out grew up.
- **RANDOM draws from the new material too.** A random patch can now pick the S&H/One-Shot
  waves, route Chaos X/Y (which auto-enables CHAOS, so the routing is actually heard), and land
  on a QUANT scale — S&H → FREQ → Major is exactly the kind of happy accident the button is for.
  Random patches will *feel* different than before; that is the feature working, not a bug.
- **Self-FM is damped DX-style (all oscillators).** The feedback loop now averages the last two
  samples instead of feeding back the raw previous one. The raw one-sample loop flips sign at the
  loop's own Nyquist and erupts into broadband noise well before the knob's end — the classic FM
  synths average two samples precisely to cancel that alternating component. High FB values now
  stay a playable growl instead of a hiss; low and mid settings are essentially unchanged.

## [2026.08.7] – 2026-08-12

### Added
- **Choke groups: a closed hi-hat now silences the open one.** On a real kit an open hat cannot keep
  ringing once the pedal closes, and every drum kit says so in its `.sfz`: a region declares
  `group=N` ("I belong to group N") and another `off_by=N` ("when I sound, silence group N"). JASS
  read neither, so the two hats sounded over each other — it did not read as a groove, it read as a
  mistake. Both opcodes are parsed now and the choke acts **across voices** and across PERC's four
  tracks. It **fades** over a few milliseconds rather than cutting: through the very same release
  ramp a note-off uses, because a hard stop clicks and that lesson was already paid for. A kit that
  uses neither opcode — both grand pianos, every set shipped with JASS — behaves exactly as before.

- **The STEP SEQ latches: the first key starts it, and it keeps running.** Holding a key down for a
  whole piece is not playing, it is standing still. A new key moves the figure to that root, the
  Up / Down octave keys shift it (there is no held key left for them to retune, so the latched root
  takes the octave instead), **SPACE stops it**, and so does switching the module off — its switch
  is still the transport. The on-screen keyboard **shows the note the pattern is playing**, in the
  MODULATION colour so it reads apart from the key you are holding. Those notes deliberately never
  enter the keyboard state: the sequencer looks there for its root, and it would have kept
  re-rooting itself on its own output.
- **STEP SEQ shows the step it is playing**, the way PERC's grid does: a lit dot on the step's own
  number, beside its on/off box. It reads apart from the write cursor's ring on purpose — the two are
  visible at once and mean opposite things, what is sounding versus what your next key will overwrite.
- **A patch can be saved while its figure is running, and comes back running.** The new
  `StepSeq.LatchRoot` field carries the note the pattern is latched to, so a sequencer preset plays
  itself the moment you load it instead of waiting to be touched — `DAF Beat` starts on C3. A preset
  without the field loads silent, exactly as every preset written before it, and clears whatever the
  previous patch left playing.
- **Write a STEP SEQ figure by playing it.** A step's value is a number of semitones, so authoring a
  figure meant knowing the interval and then converting it into a number — the conversion is exactly
  what a sequencer is supposed to do for you. The module's **Reset** button now empties the pattern
  and starts writing at step 1: a ring marks the step waiting for a note, and every key you play —
  computer keyboard, on-screen keyboard or a MIDI keyboard — is written there, switched on, sounded
  once for confirmation, and the ring moves on. **SPACE** leaves a step silent, which is how a rest
  is written, since every key already means a note. Writing stops by itself after LEN steps. A
  **click on any step knob** puts the ring there, so a wrong note is corrected by clicking it and
  playing again — and the correction runs on into its neighbours. While the ring shows, the keyboard
  writes instead of starting the pattern: otherwise every note entered would restart and transpose
  the figure under your hands. The reference pitch is the keyboard's current C, the same one the
  step preview plays, so what you hear when turning a knob and what you get when playing a key agree.
- **PERC — four percussion tracks on a 32-step grid**, with their own kit, their own clock and a
  level per track, played **dry into the master bus**. It runs the moment you switch it on: no key,
  no root, because it never becomes a note. **Left click sets a step and sounds it**, right click
  clears one, and dragging carries on — a row of hi-hats is one gesture, and you hear what you
  place. Each row of the grid is named after the instrument it plays; the NOTE knob names it too
  (Kick, Snare, HH Closed) instead of showing a number, from the General MIDI drum map or the kit's
  own sample names. Per track an AMP and a PAN, plus one AMP for the whole kit — balance and level
  are different jobs, and the module's own AMP reaches +12 dB because a drum kit is mastered with
  headroom while three oscillators with unison are not. While a preset's kit is still loading in
  the background, PERC stays **silent** rather than play whatever set the stale index points at,
  and its KIT list offers **only mapped sets** — a single recording would put the same file on all
  four tracks at four pitches. Nothing is selected until you choose something. LEN 16 on 1/16 is the
  classic one-bar drum grid, 32 leaves room for the fill in bar two. And the drums are the clock:
  with PERC running, a STEP SEQ figure started from silence enters on the **next start of the drum
  pattern** rather than wherever the key happened to fall.
  It is deliberately **not** a second note sequencer. JASS is monotimbral — a voice starts every
  enabled generator, and filter, distortion, delay and reverb all live inside the voice — so drums
  sent as MIDI would come out through the bass's resonant lowpass. PERC renders after the synth and
  before the compressor instead, which makes "dry" the construction rather than a setting. Under
  the hood it is a second SAMPLER at processor level: sets, SFZ parsing, velocity layers and
  background loading all come from the existing sampler, so what is a drum machine today can carry
  any sampled instrument later.
- **Demo preset `DAF Beat`** on F11 — the `DAF Bass` patch with the drums underneath it, and the
  first preset that plays a whole piece by itself. The pattern is the one the record's drum
  transcription shows, on the grid the measurement supports: SYNC 1/8, so a step is an eighth and
  the 16-step loop is two bars, exactly as long as the bass figure. Kick on 1/5/9/13, snare on
  3/7/11/15 plus a pickup at 16, hi-hat on every step. Needs the free SamsSonor kit in
  `%AppData%\JASS\Samples`; the preset restores it **by name**, so it finds the right kit on any
  machine rather than whatever set happens to sit at that index.
- **A STEP SEQ step sounds while you edit it.** A step's value is a number of semitones, not a
  note, so writing a figure meant guessing an interval and then holding a key to find out what you
  had written. Turning a step's knob now plays it — re-triggered on every semitone, so a drag
  scrubs the scale — and so does simply clicking one, which is the quickest way to ask what a step
  holds without changing it. Switching a rest back on sounds it once, too. The reference pitch is the
  computer keyboard's current C (C3 by default), so it moves with the Up / Down octave keys and the
  preview is in the octave you are playing in. It rides its own MIDI channel: while the sequencer
  runs, every played note on channel 1 is deliberately swallowed so that only the pattern sounds —
  which is exactly when the preview is wanted.
- **STEP SEQ — a 32-step note sequencer** (two rows of sixteen). Hold a key and an authored figure plays,
  transposed by that key (the lowest held note is the root). Each step carries its own
  semitone offset and a switch — off is a rest — while note length is one GATE for the whole
  pattern, 1.0 holding each note into the next step;
  step length is a note division on the same clock the LFOs and DELAY ride on, or a free
  rate in steps per second. This is the thing the ARPEGGIATOR could never do: it can only
  re-order the notes you are already holding, and it runs free in Hz rather than in time.
  Both replace the held chord, so only one of the two can run — switching one on switches
  the other off. Hidden by default (rack height is a budget); a preset that enables it
  reveals it. Legato is the point of the gate design: at 1.0 the previous step's note-off
  is emitted after the next note-on, so the notes overlap instead of leaving a hole.
- **SFZ `#define` macros are understood.** A library that names its drum map once
  (`#define $KEY_KICK 36` … `key=$KEY_KICK`) used to load as *nothing*: an unresolved
  macro made every key unparsable, and an unparsable key drops its region. Kits like
  SamsSonor now load straight from their own `.sfz`, with no curated copy in between.
- **Generated SFZ sources no longer break a load.** SFZ reserves sample values starting
  with `*` — `*silence` and the built-in waveforms — for sources it synthesises rather
  than reads from disk. JASS looked them up as filenames, so one `*silence` region was
  enough to fail an entire kit with “*silence is missing”. Those regions are skipped now.
- **Free-running knobs grey out while tempo-synced.** With SYNC on a note division the
  DSP ignores the LFO/STEP SEQ RATE and the DELAY TIME entirely, so those knobs now dim
  the way any other inactive control does instead of sitting there looking live.
- **Demo preset `Drum Pattern`** on F10 — the sequencer driving a drum map instead of a
  melody: the step offsets pick the instrument (kick, snare, hats) rather than a pitch, and
  two steps are switched off so the pattern has real gaps. Needs the free SamsSonor kit in
  `%AppData%\JASS\Samples`; without it the SAMPLER simply finds no set.
- **Demo preset `DAF Bass`** on F9 for fresh installs — the sequencer showing what it is for,
  with the 16-step figure and the tone measured off the record it was built against: a
  sawtooth through a resonant lowpass whose cutoff is swept once per step by a tempo-synced
  LFO, plus a slow, shared pitch drift of about ±14 cents. Hold a low B and it plays.

### Changed
- **`DAF Bass` (F9) and `Drum Pattern` (F10) are retired.** They introduced the STEP SEQ: a bass
  figure measured off a 1981 record, and a drum map driven step by step because there was nothing
  else to play drums with. `DAF Beat` on F11 does both better — the same bass with PERC underneath
  it — and PERC replaced the drum-map workaround outright. F9 and F10 are free for your own patches
  now; existing bank assignments are untouched. `DAF Beat` also drives its kit at **full AMP**.
- **One knob size for the whole rack, and modules built around it.** The rack drew six different
  rotary sizes — 34, 40, 44, 45, 46 and 53 px — none of them chosen: a knob simply took what its
  cell happened to leave. Every rotary is now **40 px**, capped by its cell the way every combo box
  is capped to one width. 40 is the measured ceiling, not a preference: SAMPLER packs its row
  tightest and offers a 48 px cell, which holds exactly 40 once the rotary's own margin is taken —
  anything larger would have meant widening a module. Module heights now follow **from** the knob
  instead of the other way round. That needed a finer raster: a rack row was a whole 114 px, sized
  for one content row *plus the header*, so a two-row module paid for the header twice and 238 px
  was the only height it could have. The vertical unit is now a **quarter** of that (21 px), which
  reproduces 114 and 238 exactly — every existing module stands where it stood — and makes the
  steps between them sayable. **MOD MATRIX, STEP SEQ, PERC and ADSR are 207 px instead of 238**, all
  captions and value boxes intact. And the dead strip along MOD MATRIX's right edge — the 16 px that
  32 cells of 54 px leave over — is now spent as three narrow bands **between** its four routing
  slots, in the same dim tone the inactive slots use, so the grouping reads as grouping.
- **STEP SEQ and PERC start visible.** They were hidden until switched on, on the argument that rack
  height is a budget. The budget got cheaper, and a sequencer you have to go looking for is a
  sequencer you forget you have.
- **A knob now fills the cell it sits in.** Its block was a constant 81 px — caption, a 46 px rotary
  and a value box — which fits a one-row module exactly and leaves a two-row module's cell a fifth
  empty. In MOD MATRIX that showed as a band of nothing between the two routing rows. The cause was
  derived from the layout code twice and guessed wrong twice, so it was finally **measured**: the
  cell there is 104 px tall but only 62 px wide, and since the rotary is capped by the narrower
  side, the row's height simply went to waste. The diameter is therefore taken from the cell now —
  bounded by the height left after caption and value box, by the cell width, and clamped so the old
  46 px stays the **floor** and nothing in the rack gets smaller. MOD MATRIX's AMT additionally
  claims a second body slot, which is what makes its cell wide enough: **46 → 65 px**, and the gap
  between the rows falls from 26 px to 4. STEP SEQ and PERC reach 53 px, where the cell width is the
  limit. No module changes its footprint, so the window, the height budget and the fit scale are
  untouched.
- **The mouse wheel counts in single steps on a discrete knob.** A knob whose interval is one
  whole unit was only treated as discrete up to 24 positions; wider ones fell through to the
  proportional feel, which on a STEP SEQ step (±24 semitones) meant **two semitones per notch** —
  an interval you cannot aim at, and reachable only by holding Shift. Up to 48 positions the wheel
  now moves exactly one unit, whatever the modifiers. Genuinely long integer ranges (SAMPLER ROOT,
  24…96) keep the proportional feel, or crossing them would take a hundred notches.
- **Builds target AVX** (`/arch:AVX`, `-mavx`) instead of the SSE2 default. Measured on
  the HRIR convolution: 303 ns per sample at SSE2, 94 ns at AVX — and 94 ns at AVX2, which
  buys nothing here, so the lower of two equally fast baselines was taken. It does raise
  the floor: a CPU older than 2011 (Sandy Bridge / Bulldozer) will no longer run JASS.
- **`Drum Pattern` plays at a sensible level.** The sequencer sends velocity 100 and an SFZ
  without `amp_veltrack` tracks velocity per the spec default, which alone costs 4.2 dB; the
  preset's SAMPLER level now compensates.

### Fixed
- **PERC's playhead marked the wrong step.** It showed the sequencer's step counter, which is
  advanced to the *next* step the instant one fires — so the marker ran a whole cell ahead of the
  beat you hear (125 ms on a 1/16 grid at 120 BPM). Both sequencers now remember which step is
  actually sounding, and both mark that one.
- **Hiding the scope or the spectrum actually gives their height back.** The panel's own advice
  when the rack is over budget is "hide a module" — and for almost every module it did nothing:
  the worst-case measurement counts a hidden module anyway if it is factory-visible, because a
  preset enabling it would reveal it again and resize the window. Measured on the maintainer's
  machine, hiding both VISUALIZATION modules moved the number by zero. They are now marked as
  visual-only — the two modules in the rack that nothing can be heard from — so hiding them is
  taken at face value and no preset reveals them behind your back. Measured again afterwards:
  1732 px → **1446 px**, so the two of them were holding **286 px** of a 1929 px budget.
  Deliberately narrow: applying the same rule to a module that makes sound would let a preset
  load without part of its patch.
- **The MODULES panel no longer disappears when you leave JASS.** `CallOutBox::launchAsynchronously`
  runs a timer that dismisses the box as soon as the app is not the foreground process. That is
  right for a menu and wrong for this panel: it carries the rack height budget, a number one reads
  while doing something else in another window. It now closes on a click outside, on ESC, or on the
  MODULES button — not on losing focus.
- **The window fits the screen it is actually on.** The display-fit scale and the budget line both
  asked for the *primary* display, which is the same thing only on a single-monitor desk. Both now
  measure the display under the window, and dragging JASS onto a monitor of a different size or
  scaling re-fits it instead of keeping the old one's scale.
- **The budget line names the display it measured**, on a second row — usable area and scaling — so
  a number that disagrees with what you see can be diagnosed instead of guessed at. The
  over-budget warning moved there too — the panel is 300 px wide and the old one-line form ran off
  the edge unseen.
- **No more mojibake in the English budget line.** `juce::String(const char*)` takes plain ASCII, so
  the raw `·` and `—` in the English literals came out as garbage while the German ones — already
  declared UTF-8 — were fine.
- **Kunstkopf stopped stumbling on busy patches.** Every voice pans all nine generators
  every sample, whether or not their modules are on — a disabled generator just returns 0.
  In Kunstkopf that zero still went through the full 128-tap HRIR convolution, which is not
  free: one render costs ~1.3 % of a core, so nine generators across eight voices spent
  ~94 % of a core filtering silence, and the audio callback started missing its deadline.
  A single held note stayed clean, which is why it only showed up on the drum pattern. The
  panner now skips a render once its history holds nothing but zeros — exact, not
  approximate: measured 303 ns → 1.3 ns per silent sample with bit-identical output.

## [2026.08.6] – 2026-08-10

### Changed
- **The rack got wider instead of smaller, and only pays for the modules it
  shows.** The display-fit scale had run out of headroom: it sat at 0.65, which
  is exactly where the rack stops being readable, and it was derived from *every
  module that exists* — so hiding a module bought nothing while the type kept
  shrinking. Three things changed together. The floor is now derived rather than
  guessed (`1.0 / display->scale`, i.e. never render smaller than 1:1 in physical
  pixels — 0.667 on a 150 % desktop). The worst case now counts only the modules
  that **may appear**; revealing one can only add to that set, so switching
  presets still never moves the window, but hiding one gives its height back. And
  the grid went from 24 columns at 1520 px to **30 columns at 1920 px**: a column
  stays ~53 px, so no module changed physical size, but six more per row pack the
  rack two rows shorter. Height was the scarce dimension while more than half the
  screen width sat unused. Measured on a 3413×1440 desktop: 1980 px of rack at
  scale 0.65 → 1484 px at 0.85.
- **Seven modules start hidden**: SUB, CROSS MOD, GLIDE, PITCH ENV, BITCRUSH,
  FORMANT and PHASER are enabled in none of the presets we ship or keep locally,
  and rack height is now a budget worth spending on what is actually used.
  Nothing is lost — "hidden ⇒ silent" was already the invariant, and a preset that
  switches one of them on reveals it automatically. Show any of them at any time
  via the MODULES panel, which now also states what the current selection costs
  (`Rack 1484 / 1929 px · scale 0.85`) so the trade is visible instead of silent.
- **One width for every combo box.** A combo used to fill its cell, and a cell is
  module width divided by content — so the same control came out 106 px wide in MOD
  MATRIX and 120 px in FILTER, ragged across the rack for no reason. Combos are now
  capped and centred exactly the way every knob is capped at 62 px.
- **Three modules resized to fit their contents.** The LFOs went one column
  narrower, which is what packs MODULATION into three rows instead of four and buys
  most of the rack height above. MOD MATRIX went the other way: its cells were
  53 px, and a knob is capped to its cell, so its AMT knobs were visibly undersized —
  it now spans the 28 columns at which a cell reaches the standard 62 px. The
  SAMPLER's SET combo gave up the extra width it claimed for long set names; the full
  name still shows in the drop-down, and the freed slot makes the module's own knobs
  a little larger.

## [2026.08.5] – 2026-08-09

### Fixed
- **Shifting the computer-keyboard octave no longer interrupts playing.** Up/Down
  used to release every held note first, and worse, notes went permanently dead:
  the release ran through `MidiKeyboardState::allNotesOff()`, which silences the
  state but leaves `MidiKeyboardComponent`'s own `keysPressed` bitmask set for the
  old note numbers. Once the octave moved nothing mapped to those notes again, so
  the bits were never cleared — and returning to that octave found the bit already
  set and skipped the note-on. Every visited octave left dead keys behind.
  Computer-key playing is now handled by JASS instead of JUCE (whose implementation
  keys its state by note number and therefore cannot survive an octave shift): the
  note each PHYSICAL key started is remembered, so held keys FOLLOW the shift —
  their note moves with the octave and keeps playing, and the later release still
  lands on whatever note is actually sounding. Dead keys are structurally impossible
  now, however often you switch. Only notes JASS itself started are ever released,
  so external MIDI hardware and the auto-play drone are untouched.

### Changed
- **MOD MATRIX AMT steps in 0.001 instead of 0.01.** One AMT unit means
  something different per target: FILTER CUTOFF spans ±3 octaves, but FREQ spans
  ±1 octave — so a 0.01 step was 12 cents, and the entire useful range for an
  analog-style pitch drift (±10..25 cents) fell on two knob positions. Stored
  values are unaffected (no migration); the read-out gains a decimal.
- **Documentation caught up with epic 12** — `ARCHITECTURE.md` now describes
  background sample loading (why the store lock guards publication only, and
  what shields the LiveState while a set is in flight), the help panel opting
  out of the display-fit scale, and the sampler-preset trap that a preset load
  deliberately does not run the set-pick automation, so a sampler preset has to
  carry its own `Release`. Store caps in `DEVELOPER_GUIDE.md` corrected to the
  values story 12.5 raised them to; README mentions background loading and the
  GrandPiano slot.

## [2026.08.4] – 2026-08-08

### Added
- **Preset `GrandPiano` on F8** — the plain instrument: SAMPLER with the
  SplendidPiano set and nothing else in the signal path (no envelope, no
  effects, no modulation), output in Stereo-Pan so the stereo recording stays
  stereo. REL is carried in the preset (2.16 s), because a preset load
  deliberately does not trigger the set-pick automation that would otherwise
  set it — without it the notes would cut off.

### Changed
- **Samples load in the background** (Story 12.6). The app used to decode every
  installed set before showing its window — with both four-layer grand pianos
  that is ~1.2 GB, and a restored piano patch pushed the start to ten seconds.
  A loader thread now fills the SET combo while the app runs, and the set a
  preset asks for jumps the queue and is selected as soon as it is there.
  Startup with a piano patch: 10 s → 0.6 s. For a few seconds after launch the
  sampler is silent while its set loads.
- **The SAMPLER's REL knob dims for instruments that govern their own release**
  and then shows the release time actually being played instead of its own
  (inert) value — the same treatment ROOT already gets for multisample sets.
  Salamander carries `ampeg_release` on all 120 zones, so REL cannot do
  anything there; Splendid has it on its lowest regions only, so REL still
  matters for most of its keyboard.

## [2026.08.3] – 2026-08-07

Collects everything released as v2026.08.0 – v2026.08.3 (the automated
per-merge releases; the CHANGELOG is promoted in the release PR, not along
the way).

### Changed
- **Help text for the on-screen KEYBOARD** now explains why some three-note
  chords do not sound on the computer keyboard: ordinary keyboards scan their
  keys in a matrix without per-key diodes, so certain triples are ambiguous
  and the controller reports nothing at all — the third note never reaches any
  application. Shifting the octave moves the notes onto different physical
  keys; chords (and anything velocity-layered) want a MIDI keyboard.
- **JUCE 8.0.14 → 9.0.0.** JASS uses none of the APIs the major version breaks
  (no Drawable/SVG, no typeface-metrics calls, no multi-touch, no OpenGL), so
  the upgrade is a clean submodule bump — full rebuild passes with zero
  warnings. JUCE 9 brings a faster software renderer, which is exactly what
  the rack UI draws with.

### Fixed
- **Help text was too small to read, and long texts were cut off.** The panel
  is a child of the editor and inherited its display-fit down-scale, which
  rendered 14 pt body type at about 9 pt. It now cancels that transform and
  draws at true pixel size. Placement had to be corrected along with it: JUCE
  transforms a component's *whole* bounds, position included, so the magnified
  panel was pushed off the bottom right by the same factor and lost its last
  lines. A long text (MOD MATRIX, KEYBOARD) now gets a wider panel — up to
  760 px, fewer wrapped lines — and scrolls if it still exceeds the window.
- **The window changed size on every preset change.** Loading a preset reveals
  the modules it enables, and the display-fit down-scale was derived from the
  rack that happened to be visible — so a preset with more modules made the
  rack taller, the scale smaller and the whole window (width included) shrink,
  then grow back on the next preset. The scale is now computed once from the
  worst-case rack (`Rack::maxHeight()`, i.e. every module visible) and kept for
  the session: window width and module size are constant, only the height still
  follows the visible content.
- **Stereo samples comb-filtered in the Stereo-Pan output mode** ("metallic" tone on
  some piano keys): the sampler's L/R sub-sources sat at pan ±0.5, so equal-power
  panning mixed 38% of the opposite microphone channel into each ear — a coherent
  partial sum that cancels/boosts partials key-dependently (measured up to ±6 dB on
  the loudest partials of the Splendid Grand's A3). In gain-based stereo mode a
  stereo recording now renders like a stereo track (hard L/R, PAN acts as balance);
  the Binaural and Kunstkopf modes keep the ±0.5 placement — their sub-sources are
  decorrelated by ITD/HRIR, no coherent comb.

### Added
- **SAMPLER velocity layers** (Story 12.5) — `lovel`/`hivel` regions in an imported
  `.sfz` are real zones now: the key velocity picks the layer (soft hit → soft
  recording, with its timbre), and inside a layer the gain follows the touch
  (`amp_veltrack`, SFZ-spec default for .sfz sets; folder/single sets stay
  velocity-neutral as before). New opcodes `volume=` (layer balancing) and
  `tune=` (piano stretch tuning). Bounds raised for layered instruments: 60 min
  of audio per set, 4 GiB global sample budget.
- **Downloadable grand-piano packs** — `JASS-SplendidPiano.zip` (AKAI Steinway,
  samples Public Domain) and `JASS-SalamanderPiano.zip` (Alexander Holm's
  Yamaha C5, CC BY 3.0 with attribution file) as assets of the dedicated
  `piano-pack-v1` release; unzip into `%AppData%\JASS\Samples\`. The curated
  `.sfz` files live in `tools/piano-packs/`, and `tools/build_piano_zips.py`
  reproduces the zips from the upstream repos (nothing heavy enters git).
- **SAMPLER SET menu shows long set names in full** — the SET combo is wider now
  (rack combos can declare their layout width; everything else is unchanged), so
  user-named multisample sets like "SalamanderPiano" no longer truncate.
- **Picking a multisample set sets the SAMPLER up as an instrument** (user gesture
  only — preset loads keep their saved values): MODE → One-Shot (Loop would start
  notes at the shared loop phase, mid-sample), STRETCH → off (buys nothing at a
  couple semitones per zone), REL lifted off 0 to ~2 s (zones without their own
  `ampeg_release` get a fade), and — only when the SAMPLER is the sole active
  generator — ENVELOPE off (nothing cuts the sampler's own tail) and output mode
  → Stereo-Pan (the one mode that renders a stereo recording untouched).
- **SAMPLER release envelope** (Story 12.4) — the sampler fades released notes with
  its OWN release time instead of cutting them: an imported `.sfz` sets it per zone
  (`ampeg_release`, now read), the new **REL** knob covers zones without a value
  (0 = off, the previous behaviour and the default — old presets are unaffected).
  The ring keeps sounding under the fade, so fast playing, same-note retriggers and
  voice steals hit already-decaying material instead of a hard cut. Works with the
  ENVELOPE module off (simplest setup — the sampler governs its whole tail itself);
  with ENVELOPE on the ADSR shapes the voice on top (A 0 / D 0 / S max / R ≥ the
  longest fade). Sustain pedal (CC64) holds notes as before; the fade starts when
  the pedal lifts.
- **SAMPLER multisampling** (Story 12.2) — load a whole folder as ONE sample set:
  files named `<anything>_<note>` (`Piano_C3.wav`, `Pad_A#4.wav`, note names with
  C4 = middle C or MIDI numbers) are spread across the keyboard, each zone covering
  the range halfway to its neighbours. LOAD also imports a minimal **`.sfz`** subset
  (`<group>`/`<region>`, `sample`/`key`/`lokey`/`hikey`/`pitch_keycenter`). ROOT is
  inert (dimmed) for multisample sets — each zone brings its own root. New caps:
  60 s per file (unchanged), 5 min of audio per set, 32 sets, and a global RAM
  budget equal to the previous worst case. Presets reference multisample sets by
  name like single samples; sets live in `%AppData%\JASS\Samples\<SetName>\`.
- **SAMPLER load errors now name the file and the reason** (e.g. which file of a
  set is unreadable) instead of a generic limits message.
- **SAMPLER reads FLAC** (everywhere: LOAD, folders, .sfz references, preload) —
  the big free .sfz libraries (Salamander, Splendid Grand, …) ship FLAC and now
  load without conversion. Per-set audio cap raised 5 → 15 minutes so real
  single-layer chromatic pianos fit (the global memory budget stays the hard
  limit); overlapping velocity layers in an .sfz now keep the LOUDEST layer
  (`hivel` ranking) instead of whichever came first.
- **Two shipped multisample example sets** (seeded to `%AppData%\JASS\Samples`):
  **EPiano** (5 FM e-piano recordings C2–C6, mapped by the `Name_C3.wav` folder
  convention) and **Organ** (3 drawbar recordings mapped by the commented example
  `Organ.sfz` — a template for writing your own).
- **`tools/get_iowa_piano.py`** — builds an optional real-piano multisample set
  (University of Iowa Steinway recordings, free without restrictions) with one
  command; README documents it plus the manual route to the Splendid Grand.
- **SAMPLER STRETCH mode** (Story 12.3) — pitch/time decoupling: the key sets only
  the pitch, SPEED only the tempo, so loops keep their rhythm on every key and all
  loop voices stay beat-locked regardless of pitch (the tape-mode hard resync
  becomes unnecessary by construction). Engine: **Signalsmith Stretch** (MIT,
  vendored under `Source/ThirdParty/signalsmith-stretch/`), chosen by a measured
  bake-off (~35–40 dB spectral SNR at ±7/±12 st vs. negative SNR for a naive
  granular; ~19 % of one core for 16 stereo voices). The engine's ~60 ms
  warm-up is pre-computed at note-on (`outputSeek`, measured 0.57 ms/voice),
  so attacks stay immediate even when playing fast. Off by default — existing
  presets and the classic tape behaviour are unchanged.

- **Developer documentation** — three new docs linked from the README:
  `docs/ARCHITECTURE.md` (layers, signal flow, threading/RT-safety, state, UI),
  `docs/MODULE_SYSTEM.md` (declarative module-spec system + extension recipes)
  and `docs/DEVELOPER_GUIDE.md` (build, dependencies, versioning/CI, all
  configuration surfaces, compile-time tunables, build gotchas).

### Changed
- **SAMPLER STRETCH toggle** moved next to MODE and now renders like every other
  control (name caption above, checkbox below) — the button-side label was
  unreadable between the knobs.
- **SAMPLER shared loop clock runs only while voices are sounding** — during
  silence it parks at the region start, so the first note after a pause always
  plays the sample's attack; simultaneous/overlapping loop notes still join the
  running round (beat-lock preserved).
- `docs/JASS_Preset_Format.md` updated to the current FormatVersion 6 (was
  stale at v4) with the full v3→v6 version history.

### Fixed
- **`Samples/Talkbox.wav` was MS-ADPCM-compressed** — JUCE cannot decode that,
  so the shipped sample had never actually loaded (silently skipped since its
  introduction). Re-encoded as 16-bit PCM; it now appears in the SET list.
- **Rejected folder/`.sfz` imports no longer leave a dead copy** in
  `%AppData%\JASS\Samples` (imports now validate before copying — a leftover
  folder would have silently failed at every startup preload).

### Removed
- `docs/Modul_Architektur_Konzept.md` — the 2026-07-18 design draft is
  superseded by `docs/MODULE_SYSTEM.md`, which documents the *implemented*
  state (the draft's `legacyKey`/array-persistence proposals were never built).

## [2026.07.15] – 2026-07-30

Collects everything released as v2026.07.1 – v2026.07.15 (the automated per-merge
releases since 2026.07.0; the CHANGELOG had not been promoted along the way).

### Changed
- **README** — SAMPLER moved under *Sound sources*; new *Input devices* section
  (on-screen keyboard + MIDI keyboard/controller).
- **Local dev builds** now default to CalVer `2026.7.15` (header display); release
  builds keep getting their exact per-merge CalVer from CI.

### Added
- **SAMPLER module** (Story 12.1) — play your own recordings (WAV/AIFF, ≤60 s, up to 32
  loaded) as a sound source through the whole JASS chain (filter, wavefolder, mod matrix,
  arp, PAN, binaural modes). ROOT/START/END, modes One-Shot / Loop (crossfaded) / Reverse /
  Rev-Loop, 4-point Hermite interpolation (measured: +10 dB SNR over linear). **Stereo
  files stay stereo** — L/R render as two placed sub-sources around PAN (own binaural/HRTF
  placement each); mono downmix only in the mono output modes. LOAD copies files into
  `%AppData%\JASS\Samples`; presets re-resolve the sample **by name** across sessions.
  Ships with an example catalog (`Samples/`, embedded + seeded + pre-loaded into the SET
  combo at startup). A **SPEED** knob (0.25×–4×) multiplies the playback rate tape-style
  on top of the key. LEVEL and PAN are mod-matrix targets. Append-only, FormatVersion
  stays 6.
- **MOD MATRIX: slot LEDs moved** — each routing strand's green activity dot now sits
  directly before its AMT knob (was at the strand's left edge).
- **Stereo displays, final-output tap** — OSCILLOSCOPE and SPECTRUM now show the **true
  final output** (after compressor, stereo/binaural modes, ROOM and master volume) instead
  of the old dry pre-bus mono mix. The scope draws **L and R side by side** (blue /
  orange, a colorblind-safe pair), the spectrum overlays **two coloured curves** in one
  diagram (violet / orange). Effectively-mono signals collapse to a single plot/curve
  automatically — so the spatial stages are literally visible.
- **Kunstkopf externalization: ROOM knob** (STEREO module, Story 10.4) — a shared binaural
  **early-reflection** stage on the bus, active only in Kunstkopf mode. Six non-harmonic
  taps (8–24 ms) rendered through lateral KEMAR ears push the image **out of the head** —
  the cue dry binaural cannot deliver, and the axis on which Kunstkopf is now audibly
  different from the parametric Binaural mode. The knob is a **5-detent room macro**
  (wet level −3…+6 dB **plus** a damping morph 5→10 kHz per step) — deliberately coarse
  and ear-calibrated: the ear's direct-to-room JND is ~5–6 dB (Zahorik 2002), so a fine
  or wide-range knob feels dead. The **centre detent (= the default) is the ear-tested
  optimum**; the upper half goes beyond it (at the stop the room carries twice the direct
  power). Level-neutral by constant-power normalisation with per-detent measured
  constants (±0.35 dB); the other four output modes stay bit-exact (FormatVersion stays
  6, append-only). RANDOM now leaves the output MODE and ROOM untouched (master-bus rule;
  MODE had been missed in 10.1).
- **Spatialization / STEREO output modes** — a per-generator **PAN** feeds a new STEREO
  output stage with five modes: **Mono**, **Pseudo-Stereo** (the existing Haas widener,
  still default), **Stereo-Pan** (true amplitude L/R), **Binaural** (parametric headphone
  3-D: ITD + head-shadow) and **Kunstkopf (HRTF)** — real out-of-head placement by
  convolving each generator with the measured **MIT KEMAR** head impulse response for its
  PAN azimuth (embedded, no external assets; headphones only). PAN is also a mod-matrix
  target, so any source can **auto-pan** a voice in 3-D. Append-only — old presets load
  unchanged (FormatVersion stays 6). See the STEREO module's info for mode details, and
  the [License](README.md#third-party-data) for the KEMAR attribution.
- **MOD MATRIX destination = MODULE → PARAM** — the DEST is now chosen in two steps
  (a **MOD** combo, then a **PARAM** combo whose items follow the picked module). Both lists
  are sorted A→Z. PARAM labels match the target module's own knobs (FREQ, CUTOFF, DRIVE, …),
  removing the old abstract names (e.g. "Pitch" → OSC · **FREQ**).
- **Per-oscillator modulation** — FREQ / AMP / DETUNE / FB / VOICES can target a SINGLE
  oscillator (OSC 1/2/3) instead of all at once; "Alle OSC" keeps the classic global
  behaviour. A per-OSC routing auto-enables just that oscillator and lights only its ring.
- **Full per-module target coverage** — essentially every continuous knob is now a matrix
  destination: WAVETABLE FREQ/AMP/VOICES/DETUNE, FILTER RESO, FORMANT RESO/MIX, WAVEFOLD
  SYM/MIX, DISTORTION MIX, BITCRUSH BITS/RATE, CHORUS RATE/MIX, DELAY FB, REVERB ROOM/DAMP,
  OSC FB/VOICES — each with its own live ring.
- **MOD MATRIX grown to 8 routing slots** (was 6), full-width layout.
- **PHASER added as a matrix destination** (RATE · DEPTH · FB · MIX) — the last effect
  module that was missing from full coverage; auto-enables + rings like the others.
- **FREQ modulation clamped** to ±4 octaves (OSC/Alle-OSC/WAVETABLE) so stacked slots
  can't drive the pitch into absurd, aliased territory.
- Preset **FormatVersion 6** with automatic migration (`.jass` files): the legacy single
  "Target" per slot converts to MODULE + PARAM (global Pitch/Amp/Detune → "Alle OSC"), and
  the A→Z reorder remaps the persisted PARAM index. Older presets are backed up before upgrade.
- **Modulation-matrix target expansion** — 8 new per-voice destinations: Delay Time,
  Delay Mix, Reverb Mix, Chorus Depth, Dist Drive, Bitcrush, Sub Level, Detune. Each
  shows a live modulation ring and (except Detune) auto-enables its module when routed.
- **Single-source target catalog** (`Source/DSP/ModTargets.h`, X-macro) — the enum,
  persist strings, DEST labels and enable-map are generated from one table.
- **Demo preset "FX Motion"** — 4 LFOs breathing delay/reverb/chorus/detune.

### Changed
- **Kunstkopf (HRTF) no longer colours the sound.** The raw MIT KEMAR kernels turned out to be
  unusable as-is: the *frontal* response — the one playing at pan centre, where no spatial effect is
  wanted at all — is a 21.6 dB bandpass (no bass, because the 1994 measurement speaker had none, plus
  average pinna resonances that the listener's own ears then apply a second time over headphones).
  The kernels are now post-processed offline in `tools/gen_kemar_hrir.py`, so the runtime cost is
  unchanged: the frontal response is equalised out (pan centre becomes transparent — 4.2 dB
  peak-to-peak, from 21.6), the low end is replaced by a flat correctly-delayed synthetic one, and
  every azimuth pair is level-normalised. Verified: the localisation cues survive intact (worst ITD
  error 23 µs, worst per-frequency ILD error 1.9 dB).
- **All five output modes are now level-matched**, so switching modes changes the image and not the
  loudness. Kunstkopf was 4.6 dB quiet (pink-weighted) and **Binaural** was 3 dB hot — it drove both
  ears at unity at centre instead of 0.707, which flattered it in any A/B for no reason but level.
- **STEREO WIDTH/TIME are greyed out outside Pseudo-Stereo**, and the seven per-generator **PAN**
  knobs are greyed out in Mono and Pseudo-Stereo — the modes in which the voice renders
  single-channel and the pan value is never read. Previously these knobs looked live while doing
  nothing. (New per-knob `Knob::activeWhen` predicate in the rack descriptor.)
- STEREO help (EN+DE) now states what actually distinguishes the modes — Binaural is deliberately
  exaggerated (everything pans, bass included), Kunstkopf is physically faithful (bass stays centred)
  — and warns that with every generator centred those modes are *identical by construction*, since
  there is no direction to render.
- **DELAY** and **LFO** control order aligned to the module-wide convention
  (selector combos first, then knobs): DELAY = SYNC·TIME·FB·MIX, LFO = WAVE·SYNC·RATE·DEPTH.
- Zone help (EN+DE) explains the Modulation-vs-Processing distinction (audio vs. control).

- **CI release pipeline** (`.github/workflows/release.yml`): on every merge to `main`,
  derive the next CalVer, build **Windows + Linux** artifacts (Standalone + VST3), and
  publish them to a GitHub release. Prominent **Download** link in the README →
  `releases/latest`.
- **Versioned no-direct-push hook** (`.githooks/pre-push`) with `git config core.hooksPath .githooks`.

## [2026.07.0] – 2026-07-20

First versioned release. Summarises the project's notable state up to this point.

### Added
- **19″ rack UI** — every module (sources, modulation, processing, visualization,
  keyboard) rendered from declarative descriptors in zones, with per-module and
  per-zone **enable / reset / info** (context help, EN/DE).
- **Rack customization** — show/hide and reorder modules by drag & drop; the layout
  is persisted in the preset and resettable to the factory arrangement.
- **Modulation matrix** — 6 slots, free source→target routing with amount; routing
  auto-enables the source and the target module.
- **4 LFOs** with tempo sync; **cross-mod** (additive / ring / FM between selectable
  sources); **self-FM** feedback per oscillator; **pitch envelope**; **poly glide**;
  **arpeggiator**.
- **Effects & processing** — biquad filter, formant filter, distortion, wavefolder,
  bitcrusher, compressor, phaser/flanger, delay (tempo-synced), chorus, reverb,
  pseudo-stereo master stage.
- **Wavetable oscillator** — 6 built-in banks plus example WAVs (embedded, seeded on
  first run), position morph, WAV import.
- **3D spinning JASS logo** in the header (toggle via right-click).
- **App version (CalVer)** shown in the header subtitle and in the right-click title
  info menu (alongside the loaded preset's format version).
- **CHANGELOG.md** (this file).

### Changed
- **Module-spec architecture** — "one module = one place": each module declares its
  parameters and rack layout in `Source/Modules/<Name>Specs.h`; APVTS params and rack
  descriptors are generated from those specs.
- **Preset format** moved to a **nested, per-module JSON** layout (`FormatVersion 4`),
  extension `.jass`, under `%AppData%\JASS`. A one-time migration copies an existing
  legacy `%AppData%\Synthy` folder on first run.
- **RANDOM** now includes the modulation matrix (unique targets, tamed frequency/filter
  ranges) and leaves the whole Master Bus untouched.

### Fixed
- Preset migration bugs from the format rework (a migrated modulation slot left muted;
  a cross-mod auto-enable turning a patch into noise).
- Preset **migration is now dependable**: loading an older-format preset via the LOAD
  dialog backs up the original to `PresetsBackup/`, upgrades it in place, and a corrupt
  or non-JASS file now **fails with a visible message** instead of silently resetting to
  defaults.
- Various UI/audio fixes: hung notes on octave switch and with the envelope off,
  proportional mouse-wheel steps, oscilloscope time-base range, formant defaults.

## Releasing

Work reaches `main` **only via pull requests** — no direct pushes (enforced locally by
`.githooks/pre-push`). **Each PR merged to `main` bumps the CalVer**, and the CI pipeline
(`.github/workflows/release.yml`) does the rest **automatically**:

1. Move any `Unreleased` notes into a new `## [YYYY.MM.MICRO] – YYYY-MM-DD` section as part
   of the PR.
2. On merge, the pipeline derives `YYYY.MM.MICRO` (current year/month; `MICRO` = existing
   `vYYYY.MM.*` tag count), builds Windows + Linux artifacts, and creates the tag +
   GitHub release with them attached. No manual tagging needed.

Manual fallback (if the pipeline is unavailable), from `main` after merge:
```powershell
git tag vYYYY.MM.MICRO
git push origin vYYYY.MM.MICRO
gh release create vYYYY.MM.MICRO --title "vYYYY.MM.MICRO" --notes-from-tag
```
The repository is **private**, so releases are visible only to collaborators.
