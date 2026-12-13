# tools/match - sound matching (Story 19.4)

Moves a small, named set of JASS parameters until a render sounds like a reference clip:
render a candidate through the control channel, compare it with the reference, let CMA-ES
choose the next candidates. The maintainer's ear has the last word; the run only reports
numbers and leaves the best patch loaded for the A/B.

- `jass_match.py` - the loop (CLI). Talks to the running standalone through
  `tools/control/jass_ctl.py` (one connection, no MCP).
- `features.py` - the metric (numpy).
- `selftest.py` - metric, run.json parser, CLI refusals and the whole loop against a fake
  channel with a tiny synth. Never connects to JASS.
- `examples/` - run.json files for the self-tests and the Light in transit pad.

Needs numpy and the `cma` package - the one exception to the standard-library rule
(DEVELOPER_GUIDE 3.4):

    python -m pip install cma
    python -I tools/match/selftest.py

## A run

    python -I tools/match/jass_match.py --ref <wav> [--window T0 T1] [--mode note|figure]
        --spec <run.json> [--budget N] [--out DIR] [--save NAME] [--end-session] [--seed N]

1. `session.begin`, then the start: `app.reset` (INIT) plus the fixed settings of run.json.
2. The start values of the searched parameters are read (`param.get`); render 1 is the start
   as loaded (no `param.set` before it, unless a start value lies outside the space).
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
| `best.json` | best score, its parts, values and coordinates; start score and values |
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
5. Ctrl+C during a run: the report is written, the best patch set through a fresh connection.
