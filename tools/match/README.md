# tools/match - sound matching (Story 19.4)

Moves a small, named set of JASS parameters until a render sounds like a reference clip:
render a candidate through the control channel, compare it with the reference, let CMA-ES
choose the next candidates. The maintainer's ear has the last word; the run only reports
numbers and leaves the best patch loaded for the A/B.

- `jass_match.py` - the loop (CLI). Talks to the running standalone through
  `tools/control/jass_ctl.py` (one connection, no MCP).
- `features.py` - the metric (numpy).
- `blueprint.py` - the blueprint (Story 19.5a): measure what one held note is made of, write it
  down in JASS modules, check it, listen to it ([below](#the-blueprint-story-195a)).
- `rebuild.py` - the rebuild (Story 19.5b): dial the blueprint in step by step, the ear picks among
  a few variants ([below](#the-rebuild-story-195b)).
- `selftest.py` - metric, run.json parser, CLI refusals and the whole loop against a fake
  channel with a tiny synth; the blueprint's measurements on synthetic notes, check / show and
  audition, and the rebuild's steps, against the same fake. Never connects to JASS.
- `examples/` - run.json files for the self-tests (note, figure, beating), the Light in transit
  pad and Warm Bite Bass from INIT; `blueprint-example/` - the blueprint schema example.

Needs numpy and the `cma` package - the one exception to the standard-library rule
(DEVELOPER_GUIDE 3.4):

    python -m pip install cma
    python -I tools/match/selftest.py

## A run

    python -I tools/match/jass_match.py --ref <wav> [--window T0 T1] [--mode note|figure]
        --spec <run.json> [--budget N] [--out DIR] [--save NAME] [--end-session] [--seed N]

1. `session.begin`, then the start: `app.reset` (INIT) plus the fixed settings of run.json.
   After a `start.preset` load the run sets `layerALevel` 1 and `layerMode` Single before
   render 1 (a single-layer preset keeps the live LAYERS, so an A LVL fader at 0 would make the
   baseline silent) - unless run.json fixes or searches that id. The report notes the pin.
2. The start values of the searched parameters are read (`param.get`); render 1 is the start
   as loaded (no `param.set` before it, unless a start value lies outside the space). The report
   (and stderr) notes searched knobs the start cannot play: a generator PAN or OSC WIDTH while
   STEREO MODE is Mono / Pseudo-Stereo (`app.reset` leaves Pseudo-Stereo - set `outputMode`
   Stereo-Pan in `start.params`; the LAYERS balance `layerAPan` / `layerBPan` acts in every mode
   and is not named), and `osc<n>Width` searched while `osc<n>Dual` stays 0. Notes only, the run
   goes on.
3. Every candidate: `param.set` for each searched parameter, `render` of the stimulus at the
   reference clip's length, score. The best render so far is kept as `best.wav`.
4. Stops at `--budget` renders, at a plateau (`plateau` generations without a 0.1 % gain,
   then up to `restarts` IPOP restarts while budget is left), or on Ctrl+C.
5. Afterwards: the best values are set again (the patch stays loaded), `--save NAME` stores it
   with `preset.save`, and the session **stays open** so the maintainer can listen -
   `session.end` (or `--end-session`) brings the player's sound back. A `--save` name that
   already exists is refused before the run starts; `--save` needs `start.reset` true.
6. The report is written in every case (also after Ctrl+C or a channel error).

Reference audio stays local: `--ref`, `--out` and `--make-ref` are refused inside the repo.
The default run folder is `%AppData%\JASS\Match\runs\<spec>-<time>\`.

Output in the run folder:

| File | Contents |
|---|---|
| `report.md` | reference, window, mode, stimulus, start, search space, start / end (/ target) per parameter, score parts start vs best, curve per generation, renders, wall time, speed, a line for the A/B verdict |
| `curve.csv` | generation, renders, best of the generation, best so far, sigma, elapsed seconds |
| `best.json` | best score, its stage-1 subtotal (`best.stage1`, null for a silent render), its parts, values and coordinates; start score and values |
| `best.wav` | the best candidate's render |
| `best-aligned.wav` | figure mode (align circular): that render rotated onto the reference - what was scored and what to A/B |
| `reference-clip.wav` | the reference as compared (window, render rate; level-normalised only inside the metric) |
| `renders/candidate.wav` | the last candidate (overwritten each render) |

Exit codes: 0 the run finished (budget, plateau, Ctrl+C), 1 a channel / render error, 2 usage.

## run.json

```json
{
  "mode": "note",
  "start": {"reset": true, "preset": null, "modules": {"filter": true},
            "params": {"syncTempo": 120}, "pattern": {"lane": "A", "attrs": {"on": "X.X."}}},
  "stimulus": {"note": "C3", "velocity": 100, "length": 1.5, "seconds": 2.0},
  "space": {
    "osc1Wave":     ["Sine", "Sawtooth", "Square"],
    "filterSlope":  {"choices": [12, 24]},
    "filterCutoff": [100, 10000, "log"],
    "sustain":      [0.0, 1.0]
  },
  "weights": {"envelope": 0.5},
  "budget": 600, "plateau": 8, "restarts": 3, "sigma": 0.3, "popsize": null, "seed": 1,
  "target": {"osc1Wave": "Square", "filterCutoff": 1400}
}
```

- **space** (required, at most 12): `[lo, hi]` in the parameter's own units, mapped to 0..1;
  `[lo, hi, "log"]` for frequencies and times; a list of choices (the texts `param.list` shows,
  or numbers such as SLOPE's 12 / 24) for a discrete parameter; `{"choices": [...]}` forces a
  two-number list to be choices. Choices ride in CMA-ES as integer coordinates; a space of
  choices only tries every combination when they fit the budget. Never searched: unison
  VOICES and GLIDE's Mono / Poly (they change the voice count). A parameter can be fixed in
  `start.params` or searched, not both.
- **start**: `reset` (default true = `app.reset`, the INIT patch - 19.2's rule), `preset` (a
  preset name: only when the maintainer names one), `modules` (`module.enable`), `params`
  (`param.set`, fixed for the run), `pattern` (one `pattern.set` object or a list of them).
- **stimulus**: `note` + `length` (seconds, omitted = held to the end) + `velocity`; or `notes`
  `[{"at", "note", "len", "velocity"?}]`; or `events` (render's own form); `seconds` (default:
  the clip's length - give it for `--make-ref`); `bpm` sets `syncTempo`. Note names as in
  `jass_play` (C4 = 60). The reference window and the render both start at the stimulus' t = 0.
- **mode**: `note` matches **one** played note (timbre and envelope; only its attack gets the
  4x envelope weight) and needs `stimulus.note` / `notes` / `events`; `figure` matches a figure
  (per-note segments, articulation). `--mode` overrides (and re-derives `align` unless run.json
  sets it).
- **segments** (figure): start times of the notes in the clip. Default: the reference's onsets
  (`jass_measure`'s detector); with fewer than two found, the stimulus' note times.
- **hold** (note mode): `[start, end]` in seconds - the note window the attack and motion parts
  use. Default: the note starts at 0 (or at run.json `segments`) and is held until the
  stimulus' note-off (`length`, a note's `len`), else the next start, else the clip end. Give it
  when the reference's note is released earlier or later than the stimulus'.
- **align**: `circular` (default in figure mode) rotates each render to line up with the
  reference - a render continues the running STEP SEQ, so a figure may start at another step;
  `none` (default in note mode).
- **weights**: the score parts (see below); defaults in `features.DEFAULT_WEIGHTS`.
- **budget / plateau / restarts / sigma / popsize / seed**: the search (popsize default
  `2 n + 4`, at least 8).
- **target**: values `--make-ref` renders as the reference; the report then shows a Target
  column next to start and end (the self-tests).

## The score (features.py)

Reference and candidate at the render's rate, each normalised to RMS 1 over the clip (level
does not count), mono mix; lower is better, 0 = identical.

| Part | Mode | Default weight | What |
|---|---|---|---|
| `timbreMean` | both | 1.0 | log-mel spectrum (64 bands, FFT 2048, hop 512) averaged over the clip, mean dB difference |
| `timbreSeq` | note | 0.5 | the same frame by frame (the spectrum's movement) |
| `envelope` | note | 0.5 | RMS envelope (10 ms), dB difference; the first 150 ms after the note starts weigh 4x |
| `segTimbre` | figure | 0.5 | mean-spectrum distance per note segment |
| `segEnvelope` | figure | 0.5 | envelope distance per segment (its first 150 ms weigh 4x) |
| `articulation` | figure | 10.0 | difference of the share of each segment within 20 dB of its peak (the gate), 0..1 |
| `width` | stereo reference | 10.0 | difference of the L/R correlation |
| `timbreAttack` | both | 0.25 | attack brightness: spectral centroid in 0-30 / 30-100 / 100-150 ms after each note start, difference in semitones (at most 24; a window silent on one side only counts 24), mean over windows and notes |
| `motion` | both | 3.0 | the held part's movement: RMS swing in dB per half-octave band 0.6-19.2 Hz, for 8 groups of mel bands; mean dB difference. Needs >= 1 s held after the 150 ms attack (else skipped, weight counts 0); a band needs two periods of its lower edge; in figure mode only notes held that long |
| `widthMotion` | stereo reference | 10.0 | difference of the standard deviation of the L/R correlation per 100 ms of the held part, 0..1 |

**What the metric hears.** The stage-1 parts judge what is averaged over the clip: the base
timbre (`timbreMean`, `timbreSeq`), the level over time (`envelope`) and the stereo width
(`width`). The stage-2 parts add what an average misses: the **attack's** brightness
(`timbreAttack` - how bright the attack is: a filter that rings brighter at the start), the **motion** of a held sound
(`motion` - two detuned oscillators or one DUAL pair beating, a tremolo, a slow LFO) and the **width motion**
(`widthMotion` - a stereo image that moves rather than one that is just wide). The report
shows the total with the stage-1 subtotal beside it (totals of runs before stage 2 compare with
the subtotal), the attack's spectral centroid of reference and best render in 0-30 / 30-100 /
100-200 / 200-400 ms, the strongest motion band of each, and the parts or bands it skipped.

**Two limits no metric lifts.** A routing the sound needs must be in the start: to let the
search find an envelope-swept filter, fix the MOD MATRIX slot in `start.params` and search only
its amount:

```json
"start": {"params": {"modMatrixOn": true, "modSlot1Source": "Envelope",
                     "modSlot1Module": "FILTER", "modSlot1Param": 0}},
"space": {"modSlot1Amount": [0.0, 1.0]}
```

And a space without the modules a sound is made of cannot reach it, however good the metric:
a bass built from three oscillators and DISTORTION stays thinner when OSC 2 / 3 and DISTORTION
are left out (`examples/wbb-match-env.json` shows the case; `examples/wbb-ref.json` makes its
reference: `--make-ref %APPDATA%\JASS\Match\wbb-C2.wav`).

## Live recipe

Announce a run to whoever listens first: every render briefly silences the live audio, and
the session changes the sound until `session.end`.

JASS serves one control client at a time. If the run stops with "JASS answered busy", another
client holds the slot - usually the MCP `jass` server of a Claude Code session: restart or
disconnect it from `/mcp` (or close that session), then run again.

The examples in the repo are templates: copy one to `%AppData%\JASS\Match\` before you
change it for a clip.

1. **Speed:** a run on `examples/note-selftest.json` with `--budget 20`, then one on
   `examples/figure-selftest.json`; the report's **Speed** line gives `renderMs`, seconds per
   candidate and the candidates that fit in 15 min. Pick the default budget from it
   (`DEFAULT_BUDGET` in `jass_match.py`).
2. **Self-test, note:**

       python -I tools/match/jass_match.py --spec tools/match/examples/note-selftest.json --make-ref %APPDATA%\JASS\Match\selftest-note.wav --end-session
       python -I tools/match/jass_match.py --spec tools/match/examples/note-selftest.json --ref %APPDATA%\JASS\Match\selftest-note.wav

   The report's Target column shows whether WAVE is right and how close the knobs are; A/B
   `best.wav` against `reference-clip.wav` (or play the loaded patch), then `session.end`.
3. **Self-test, figure:** the same with `examples/figure-selftest.json`; `seqGate` against its
   target is the articulation check; A/B `best-aligned.wav`.
4. **A real reference (the Light in transit pad):** cut a held note or chord of the pad from
   the stem into `%AppData%\JASS\Match\`, copy `examples/light-pad.json` and
   `examples/light-pad-score.json` there and set `stimulus.note` / `length` (or `notes` for a
   chord) to what plays in the clip, then

       python -I tools/match/jass_match.py --spec %APPDATA%\JASS\Match\light-pad-score.json --ref <clip> --budget 1 --end-session
       python -I tools/match/jass_match.py --spec %APPDATA%\JASS\Match\light-pad.json --ref <clip>

   The first scores the hand-made Light Pad on the same clip (render 1 is the preset as saved);
   the second should end lower by the metric and better by ear - or its report says why not.
   Since 2026-12-18 both build the width from ONE OSC: `light-pad.json` starts in Stereo-Pan and
   searches `osc1Dual` / `osc1Width` instead of a second oscillator, and 'Light Pad' itself is the
   one-dual-OSC version (the two-OSC original is in `%AppData%\JASS\PresetsBackup`) - scores of
   runs before that date measured the two-OSC preset and do not compare.
5. Ctrl+C during a run: the report is written, the best patch set through a fresh connection.
6. **Self-test, beating:** `examples/beat-selftest.json` (two saws, OSC 2 searched between 262
   and 270 Hz, the target 265 Hz beats at 3 Hz):

       python -I tools/match/jass_match.py --spec tools/match/examples/beat-selftest.json --make-ref %APPDATA%\JASS\Match\selftest-beat.wav --end-session
       python -I tools/match/jass_match.py --spec tools/match/examples/beat-selftest.json --ref %APPDATA%\JASS\Match\selftest-beat.wav

   then a control run with `"weights": {"motion": 0, "timbreAttack": 0}` in a copy. The default
   run should end at 265 Hz with the same strongest motion band as the reference. If the control
   run finds 265 Hz too, it is because both oscillators start in phase, so the right render is
   sample for sample the reference.

7. **Self-test, DUAL / WIDTH:** `examples/dual-selftest.json` (one saw in Stereo-Pan, `osc1Dual`
   and `osc1Width` searched; the target DUAL 20 / WIDTH 0.8 beats at 3 Hz and sits at -0.8 / +0.8):

       python -I tools/match/jass_match.py --spec tools/match/examples/dual-selftest.json --make-ref %APPDATA%\JASS\Match\selftest-dual.wav --end-session
       python -I tools/match/jass_match.py --spec tools/match/examples/dual-selftest.json --ref %APPDATA%\JASS\Match\selftest-dual.wav

   `motion` has to find DUAL, `width` / `widthMotion` WIDTH. Not yet run live (2026-12-18).

## The blueprint (Story 19.5a)

The search above builds *something* that fits a few numbers; on real sounds it came out "only
remotely reminiscent", because it searched with the wrong parts. Before any search,
`blueprint.py` finds out **what the sound is made of**: one held note is measured, the agent
writes the result down as a blueprint in JASS modules, and the maintainer listens to it before
anything is tuned ([the rebuild](#the-rebuild-story-195b)).

    python -I tools/match/blueprint.py measure --ref <wav> --note C2 [--hold S] [--velocity V] [--out DIR]
    python -I tools/match/blueprint.py show <run>
    python -I tools/match/blueprint.py check <run> [--live] [--port N]
    python -I tools/match/blueprint.py audition <run> [--port N]

**measure** (no JASS) reads only the WAV and the played note - never a preset, so a JASS preset
used as the reference proves the method. One held note, no chords, no mix. The run folder
(default `%AppData%\JASS\Match\rebuild\<name>-<time>\`, refused inside the repo) gets
`reference.wav` (a copy), `measurements.json` (flat keys, numbers; `meta.*` describe the file)
and `measurements.md` (the same as tables). A folder that already holds `measurements.json` (a
blueprint may cite it) is refused unless `--force`. The hold end is `--hold` (the note-off) or
detected: the last 10 ms frame within 3 dB of the median level of the middle half of the sounding
part; its source is recorded. The detection assumes a **sustained** note - for a pluck or any
decaying sound pass `--hold`. Partials are read on a grid from the known note, `k * f0 / 2` up to
8 kHz (so the octave below and its odd multiples are included), on the L² + R² power spectrum
(stereo combs cancel), Hann over at least 8 periods of f0 / 2, zero-padded to 0.25 Hz; a
partial's level is the peak within max(±30 cents, ±1 raw bin) of its grid point, at most half
the grid spacing, in dB re the strongest partial. Two windows: **early** 30-280 ms after the
onset (the attack still shows the saw) and **late**, the last 40 % of the hold. Both stretch to
at least 8 periods of f0 / 2 (16 / f0 seconds) for low notes, so with a short hold they can
overlap; a late window that reaches past the hold end is marked `M1.late.pastHold` 1 (and said in
`measurements.md`) - its spectrum then includes the release.

| Key group | What |
|---|---|
| `M1.early` / `M1.late` | per grid partial `k<N>.dB` and `k<N>.cents` (cents only above -60 dB), the strongest partial, the window |
| `M1.offgrid` | peaks above -40 dB farther than ±30 cents (and 3 raw bins, the Hann side lobes) from every grid point |
| `M2.motion` | AM rate and depth (dB, the swing's amplitude) of the 6 strongest partials, from narrow-band level tracks (window 4 / grid spacing = 8 / f0, hop 10 ms, 2nd-order detrend); `minRateHz` = 2 / held seconds - slower is **not measurable**; `atEdge` 1 = no peak above that limit. The window smooths fast movement: AM is resolved up to about f0 / 8 (8 Hz at C2, searched to 25 Hz) - faster beating at low notes reads too shallow |
| `M3.subOctave` / `M3.octaveUp` | f0 / 2 re f0, and 2 x f0 re f0 (a saw alone: -6 dB), per window |
| `M4.oddEnergy` | odd multiples of f0 / 2 above f0 / 2 (all; `_357` only 3, 5, 7) re the f0 series: nonlinearity, or a square / saw an octave down - the blueprint names both when it cannot tell |
| `M5.filterSweep` | tracks at 1, 2, 4, 8, 12, 16, 24, 32 x f0: `hasPeak` 1 when the track's maximum lies 3 dB above its level at the start or the end of the hold (on a flat track the maximum is noise - then no `peakS`), and then `peakS`, `fall20S` (20 dB below the peak), `rmsChangeDb` over the same time; `dropDb` to the hold end always |
| `M5.peakSweep` | per 50 ms, the frequency of the latest-peaking partial so far (real peaks only); `detected` 1 when peak times rise toward lower partials (a resonance sweeping down) |
| `M5.rolloff` | late window: mean level of the f0 series per octave band and the step between bands |
| `M6.envelope` | onset, attack 10-90 %, level drop over the hold, release to -40 dB after the hold end |
| `M7.stereo` | L/R correlation, side / mid, comb spread (std and range of the per-partial L - R dB within 50 dB of the strongest), `widthMotion` |
| `M8.attack` | spectral centroids 0-30 / 30-100 / 100-200 / 200-400 ms after the onset |

**The blueprint** is written by the agent into `blueprint.json`; `show` generates `blueprint.md`
from it (never edit the .md - corrections go into the JSON, e.g. into `notes`):

```json
{"reference": "reference.wav", "note": "C2",
 "frame": {"modules": {"stereo": true}, "params": {"outputMode": "Pseudo-Stereo"}},
 "lines": [{"id": "low-sine", "claim": "a sine one octave below the played note, strongest partial",
            "measurements": ["M3.subOctave"], "confidence": "high", "must": true,
            "modules": {"sub": true}, "params": {"subWave": "Sine", "subOctave": "-1 Oct", "subLevel": 0.6},
            "alternatives": [{"label": "OSC 3 sine at -1 oct", "modules": {"osc3": true},
                              "params": {"osc3Wave": "Sine", "osc3Freq": 130.81, "osc3Amp": 0.6}}]}],
 "notes": ["maintainer 2026-12-14: ..."]}
```

- `frame`: what every build needs fixed first (the stereo mode).
- A line's `modules` / `params` are its **default** build; each **alternative** replaces them
  (whatever one note cannot decide is written as alternatives, never guessed). MOD MATRIX
  routings are ordinary params (`modMatrixOn`, `modSlot1Source`, ...).
- `measurements` names keys or key groups (`M3.subOctave` matches every key under it);
  `confidence` is high / medium / low; `must` marks a line whose energy has to be there (every
  alternative of it must enable a module).
- Module ids are the rack's (`osc1`, `sub`, `filter`, `distortion`, `envelopeadsr`, `stereo`,
  `modmatrix`, `lfo1` ...); `blueprint.py` maps them to their switches (`envelopeadsr` ->
  `adsrOn`) in `MODULE_ENABLE` - that table has to follow the specs' `enableParamId`
  (`Source/Modules/*Specs.h`) whenever a module is added or its switch renamed.
- **Tuning is relative:** `osc*Freq` is in Hz **at C4** - 261.63 plays the note itself, 130.81
  an octave below, 523.25 an octave above, whatever key is played. A blueprint writes the
  interval, not the measured note's pitch (an octave below C2 is `osc3Freq` 130.81, not 32.7).

**check** refuses (exit 2, one line per problem): a line without measurements, a measurement
key not in `measurements.json`, a confidence outside high / medium / low, a must line with an
alternative that enables no module, duplicate ids, an alternative identical to its default, two
lines (or a line and the frame) setting the same param - also an alternative against another
line's default, since it is built with them - or switching a module both ways, or once as a
module and once as its switch param (`filterOn`); two lines may both switch the FILTER on as a
module. Also refused: a must line whose default or alternative switches no module on (by module
or by its switch param), two line ids that give the same audition file name, unknown frame keys,
a `measurements.json` without `meta.note` / `meta.reference` / the onset and hold end, and a
blueprint `note` / `reference` other than the measured one. It notes when M5 shows a peak sweep but no line names M5,
and - only once nothing is refused - per build (the default and each alternative, from reset) a
generator PAN or OSC WIDTH set while MODE is Mono / Pseudo-Stereo (no `outputMode` in the frame =
Pseudo-Stereo), an `outputMode` that is no MODE choice, and `osc<n>Width` set while `osc<n>Dual`
is 0. A wide, beating stereo line is one OSC with `osc<n>Dual` + `osc<n>Width` in Stereo-Pan, not
two oscillators panned apart. `--live`
also asks the running JASS for every param id, choice text, range and module switch
(`param.get`, read-only, no session). `show` and `check` take any folder holding
`blueprint.json` + `measurements.json`, also `examples/blueprint-example/`.

**audition** (live; every render silences the speakers briefly - announce it; the control slot
must be free, like a match run) first runs the `--live` check and refuses on a problem, before
any session; a previous `audition.md` / `audition/` (with the maintainer's answers) moves to
`audition-<N>.md` / `audition-<N>/`, never overwritten. Then `session.begin`, then per build `app.reset`, the LAYERS pin
(A LVL 1, Single), the frame and every line's default (`default`), and per alternative the same
from reset with that one line replaced (`<line>-alt<N>`); each renders the reference's note
(onset, note-off at the hold end, `--velocity` from measure) at its length into
`audition/<build>.wav`, loudness-matched to the reference (RMS over the held part; gain capped at
peak 1.0 and noted; a silent build gets no gain and is marked). `audition.md` lists the builds,
attack centroids, the octave / odd-partial levels beside the reference's (the must-line energy
check), the filter-sweep peak times and the stage-2 score parts - information only; the
maintainer writes what reminds of the original at its end. `session.end` closes. Listen in any
player, `reference.wav` beside the builds.

## The rebuild (Story 19.5b)

From the blueprint's best build to the sound, one small step at a time: a step searches at most four
knobs per option, only of the blueprint lines it names, renders a few **different** variants, and the maintainer
picks one by ear. The score only pre-sorts - on Warm Bite Bass it agreed with the ear on the best
build, but ranked a praised one near the bottom.

    python -I tools/match/rebuild.py start <run> --build envelope-alt1 [--note TEXT]
    python -I tools/match/rebuild.py step <run> --plan step.json [--budget N] [--seed N] [--redo] [--port N]
    python -I tools/match/rebuild.py pick <run> <K> [--note TEXT] [--accept-must]
    python -I tools/match/rebuild.py pick <run> none --note TEXT
    python -I tools/match/rebuild.py back <run>
    python -I tools/match/rebuild.py load <run> [--save NAME] [--port N]
    python -I tools/match/rebuild.py load <run> --end [--port N]

`<run>` is a blueprint run folder (refused inside the repo). `start`, `pick` and `back` need no
JASS; `step` and `load` are live - announce them, the control slot must be free.

**start** writes `steps/state.json`: that build's modules and params in full. The file alone
reproduces the sound - every live command starts from `app.reset`, the LAYERS pin and the state,
never from what JASS happens to hold. Its history keeps every pick with plan, values and note.

**step** runs one plan (default 240 renders, about a minute). The agent writes the plan and says in
one or two sentences what it does before it runs:

```json
{"name": "low-sine", "line": ["low-sine", "saw", "saturation"],
 "options": [{"label": "SUB", "modules": {"sub": true, "osc3": false},
              "params": {"subWave": "Sine", "subOctave": "-1 Oct"}, "space": {"subLevel": [0.2, 1.0]}},
             {"label": "OSC 3", "modules": {"sub": false, "osc3": true},
              "params": {"osc3Wave": "Sine", "osc3Freq": 130.81}, "space": {"osc3Amp": [0.2, 1.0]}}],
 "space": {"osc1Amp": [0.2, 1.0], "distortionDrive": [0.2, 0.9]},
 "limits": {"M3.subOctave.early": 6, "M3.subOctave.late": 4},
 "weights": {"timbreAttack": 0.5}, "variants": 3, "minDistance": 20}
```

- `name`: at most 40 characters (it becomes a folder name).
- `line`: the blueprint lines the step belongs to. Only ids those lines name (default or an
  alternative) may be moved; to touch an earlier knob again, name its line too.
- `options`: the step's open alternatives, each on top of the state; none = one option. A module
  one option switches has to be switched in every option.
- `space` (the plan's, plus each option's own): as in run.json, at most 4 knobs per option. Unison
  VOICES and GLIDE's Mono / Poly are never searched; a module switch is an option, not a knob.
- `limits`: how far a measurement (a full key of `measurements.json`) may lie from the reference's,
  in the key's unit. Every `must` line of the
  blueprint needs one on at least one of its keys, in every plan - a step on other lines can bury
  the low sine too. A key a candidate does not have counts as outside.
- `weights` as in run.json; `variants` 1-5 beside the current state (default 3, at least one per
  option); `minDistance` (default 20, provisional): variants nearer than this would sound alike.

The state is rendered first, then the same number of spread points per option (fewer when a space
of choices has fewer combinations). Variants: per option, the best-scoring candidate inside the
limits that keeps `minDistance` to the current state and the variants already chosen, then
whichever candidate from the better half of its own option is farthest from those already chosen.
An option is left out, and named with the reason, only when none of its candidates keeps that
distance - then move its range away from the state or lower `minDistance`. An option with nothing
inside its limits offers its nearest candidate, marked. The distance is not the score's metric but
`features.ear_distance`: A-weighted mel bands per channel and frame, to the power 0.3, the
difference in percent of the loudness. The score counts every band down to -80 dB alike and put
variants far apart (up to 12) that the maintainer could hardly tell apart. In the new unit those he
wavered between lie 4.5 to 17 apart, two builds he judged differently 24 - hence 20, set on one bass
note only. `step-details.md` also gives each variant's ear distance to the reference, for information:
the pre-sorting still uses the score.

`steps/step-<n>-<name>/` then holds `variant-0.wav` (the current state), `variant-1.wav` ... in
shuffled order, `reference.wav`, `compare-<k>.wav` (reference - variant k, twice) and
`compare-all.wav` (reference, every variant, reference) for listening without switching files, `step.md` (what to listen to, options left out, warnings, the
modules that are on), `step-details.md` (what each variant is - not quoted before the pick),
`candidates.csv` (every render), `plan.json` and `variants.json` (what `pick` reads). All WAVs
have the same RMS **above 0.75 x f0** over the held part, so a step that varies a sine an octave
below does not just make the rest louder or quieter; one common gain (down to -12 dB) keeps the
peaks below 1. A file that would still clip gets its own smaller gain, one with nothing in that
band keeps its level; `step.md` marks both as not loudness-matched.

`step` refuses while a session is open (it may hold an unsaved sound) and always ends its own,
also after an error or Ctrl+C - then `candidates.csv` stays, there are no variants and the state
is untouched. It also refuses while the last step has no pick; `--redo` runs that step again and
moves the old folder to `...-old<K>`. The same plan and seed render the same candidates again -
change `--seed` or the plan for others. It stops at once when the current state renders silence or
JASS's layer focus is not A; a step that stopped before its second render leaves no folder. It
warns about a sounding or effect module that INIT leaves on and the state does not set - also one a
blueprint line only names in an alternative: OSC 1-3 are on after `app.reset`, so a blueprint has to
switch the unused ones off (`"osc2": false`, in its `frame`). `audition` gives the same warning.

**pick** makes variant K the state (0 keeps the current one and never needs `--accept-must`);
`none` keeps the state and records what is missing. Both refuse a step that was interrupted or
rendered from another state. A variant outside a must line's limit needs `--accept-must --note`.
**back** undoes the last pick or `none`; the step's folder stays, so another variant can be picked
without rendering. **load** sets the state in JASS and leaves the session open to play it;
`--save` stores a preset under a name the maintainer gave (an existing one is refused); `load
<run> --end` brings the player's sound back.

Exit codes: 0 done, 1 a channel / render error or Ctrl+C, 2 usage or something refused.
