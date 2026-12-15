r"""Write STEP SEQ figures and PERC beats in JASS's pattern text form - and check them (Story 19.3).

The agent composes; this helper converts readable steps into the attributes `pattern.set` takes
(DEVELOPER_GUIDE section 7.4), checks them against a key and the -24..+24 latch window, and
builds variations. It never guesses around a mistake: every problem is an error with the step
number and the note name. Standard library only; run with python -I.

    python -I tools/patterns/jass_pattern.py figure --root G2 --key G --mode minor "G2 . G2 Bb2~ C3/ . . D3>"
    python -I tools/patterns/jass_pattern.py beat kick=X...X...X...X... "hh closed=..X...X...X...X." snare=....9.......5..3
    python -I tools/patterns/jass_pattern.py beat --lanes 36,38,42,46,39,37,45,49 kick=X...
    python -I tools/patterns/jass_pattern.py check --root G2 --key G --mode minor < figure.json
    python -I tools/patterns/jass_pattern.py vary --how "transpose 5" --every 2 --bars 4 < figure.json
    python -I tools/patterns/jass_pattern.py show --root G2 --key G --mode minor < figure.json
    python -I tools/patterns/jass_pattern.py --selftest

Figure steps (one token per step; `|` = bar line, also a separator: `G2|A2` is two steps):
    .        rest
    G2       a note (C4 = MIDI 60 as everywhere in JASS; sharps #, flats b: F#3, Bb2)
    G2>      accented            G2~   TIE into the next step (no retrigger, gate 101)
    G2/      SLIDE into the next step (gate 102)       G2@60  gate 60 % (5..100)
Modifiers combine (`Bb2>~`, `D3>@50`); tie, slide and @gate exclude each other.
Keys / modes for --key / --mode: major, minor, harmonic minor, dorian, phrygian, mixolydian,
lydian, locrian, pentatonic minor / major, blues (--mode needs --key; the check output names both).

Beat rows (one character per step, `|` and spaces ignored):
    X        hit, full strength (127)      .  rest
    1..9     hit with a velocity: 9 = 127 ... 1 = 14 (heard only with PERC VEL on)
Rows are keyed by instrument: a GM name (Kick, Snare, HH Closed, Clap, ...), a short alias
(kick, bd, snare, sd, hat, hh, ohh, clap, rim, crash, ride, tom, ...), a lane (lane3) or a MIDI
note number (42). An instrument no lane of the kit plays is an error naming the kit's lanes.
Pass the loaded kit as --lanes (percNote1..8, exactly eight notes); without it the GM default kit
is assumed and the result says "kit": "default". vary / show reuse a beat's laneNotes.

The commands print JSON: {kind, attrs, length, ...}. `attrs` is exactly what `pattern.set` takes
and what `pattern.get` gives back after a save and load (rows trimmed to the last used step, as
JASS writes them); `length` is the value for LEN (`seqLength` / `bseqLength` / `percLength`),
which counts trailing rests too. Pattern JSON for check / vary / show comes on stdin or as a
file path (`--in file.json`); a bare `{"attrs": ...}` or a `pattern.get` reply works as well -
such a reply has lost its trailing rests, so give vary / show the LEN value as `--length N`.
vary takes --how, --every, --bars, --bar-steps (16), --steps-per-beat (4), --lanes, --fill-with,
--length, --in; thin / fill assume a 1/16 grid unless --bar-steps / --steps-per-beat say otherwise.
show takes --root (needed for a figure), --key / --mode (spelling), --lanes, --bar-steps, --length.
Exit code 0 = ok, 1 = check found problems, 2 = usage, pattern or any other error.
"""
import json
import re
import sys

# ---- JASS limits (Source/DSP/StepSequencer.h, PercSequencer.h, Audio/PatternStore.h) -------
MAX_STEPS = 768
PITCH_MIN, PITCH_MAX = -24, 24
GATE_MIN, GATE_DEFAULT, GATE_TIE, GATE_SLIDE = 5, 100, 101, 102
PERC_LANES = 8
VEL_FULL = 127
DEFAULT_KIT = [36, 38, 42, 46, 39, 37, 45, 49]   # PercSequencer::kDefaultNotes (percNote1..8)


class PatternError(ValueError):
    """A request the helper will not turn into a pattern. The message says what and where."""


# ---- notes -------------------------------------------------------------------------------
PITCH_CLASS = {"C": 0, "D": 2, "E": 4, "F": 5, "G": 7, "A": 9, "B": 11}
NOTE_RE = re.compile(r"^([A-Ga-g])([#b]*)(-?\d+)$")
SHARP_NAMES = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"]
FLAT_NAMES = ["C", "Db", "D", "Eb", "E", "F", "Gb", "G", "Ab", "A", "Bb", "B"]


def parse_note(text):
    """'G2' -> 43, 'Bb2' -> 46, 'F#3' -> 54; a MIDI number (int or digits) passes through."""
    if isinstance(text, bool):
        raise PatternError(f"not a note: {text!r}")
    if isinstance(text, int):
        n = text
    else:
        t = str(text).strip()
        if t.isdigit():
            n = int(t)
        else:
            m = NOTE_RE.match(t)
            if not m:
                raise PatternError(f"not a note: {text!r} (examples: G2, Bb2, F#3; C4 = 60)")
            letter, acc, octave = m.groups()
            n = (int(octave) + 1) * 12 + PITCH_CLASS[letter.upper()] + acc.count("#") - acc.count("b")
    if not 0 <= n <= 127:
        raise PatternError(f"{text!r} is MIDI {n}, outside 0..127")
    return n


def note_name(n, flats=False):
    names = FLAT_NAMES if flats else SHARP_NAMES
    return f"{names[n % 12]}{n // 12 - 1}"


# ---- keys and scales ---------------------------------------------------------------------
SCALES = {
    "major":            [0, 2, 4, 5, 7, 9, 11],
    "minor":            [0, 2, 3, 5, 7, 8, 10],   # natural minor
    "harmonic minor":   [0, 2, 3, 5, 7, 8, 11],
    "dorian":           [0, 2, 3, 5, 7, 9, 10],
    "phrygian":         [0, 1, 3, 5, 7, 8, 10],
    "mixolydian":       [0, 2, 4, 5, 7, 9, 10],
    "lydian":           [0, 2, 4, 6, 7, 9, 11],
    "locrian":          [0, 1, 3, 5, 6, 8, 10],
    "pentatonic minor": [0, 3, 5, 7, 10],
    "pentatonic major": [0, 2, 4, 7, 9],
    "blues":            [0, 3, 5, 6, 7, 10],
}
MODE_ALIASES = {
    "ionian": "major", "maj": "major",
    "aeolian": "minor", "natural minor": "minor", "min": "minor", "natural": "minor",
    "harmonic": "harmonic minor", "minor harmonic": "harmonic minor",
    "minor pentatonic": "pentatonic minor", "major pentatonic": "pentatonic major",
}
# Semitones from the mode's tonic to its relative major - decides flat / sharp spelling.
RELATIVE_MAJOR = {"major": 0, "pentatonic major": 0, "minor": 3, "harmonic minor": 3,
                  "pentatonic minor": 3, "blues": 3, "dorian": 10, "phrygian": 8,
                  "mixolydian": 5, "lydian": 7, "locrian": 1}


def mode_name(mode):
    m = " ".join(str(mode).lower().replace("_", " ").replace("-", " ").split())
    m = MODE_ALIASES.get(m, m)
    if m not in SCALES:
        raise PatternError(f"unknown mode {mode!r} - known: {', '.join(SCALES)}")
    return m


def key_pc(key):
    """'G' -> 7, 'Bb' -> 10, 'f#' -> 6 (pitch class of the tonic)."""
    m = re.match(r"^([A-Ga-g])([#b]?)$", str(key).strip())
    if not m:
        raise PatternError(f"not a key: {key!r} (examples: G, Bb, F#)")
    letter, acc = m.groups()
    return (PITCH_CLASS[letter.upper()] + (1 if acc == "#" else -1 if acc == "b" else 0)) % 12


def uses_flats(key, mode):
    k = str(key).strip()
    if k.endswith("b") and len(k) == 2:
        return True
    if k.endswith("#"):
        return False
    rel = (key_pc(k) + RELATIVE_MAJOR[mode_name(mode)]) % 12
    return rel in (5, 10, 3, 8, 1)   # F, Bb, Eb, Ab, Db major


def scale(key, mode):
    """Allowed semitone offsets from the key's tonic (0..11), e.g. scale('G', 'minor') ->
    [0, 2, 3, 5, 7, 8, 10]. The tonic's pitch class is key_pc(key)."""
    key_pc(key)
    return list(SCALES[mode_name(mode)])


# ---- STEP SEQ figure ---------------------------------------------------------------------
STEP_RE = re.compile(r"^([A-Ga-g][#b]*-?\d+)((?:[>~/]|@\d+)*)$")


def _empty_step():
    return {"on": False, "accent": False, "pitch": 0, "gate": GATE_DEFAULT}


def _encode_figure(steps):
    """Steps -> attrs exactly as StepPattern::writeXml writes them (trimmed to the last step
    that differs from the factory default: off, pitch 0, plain, gate 100)."""
    used = 0
    for i, s in enumerate(steps):
        if s != _empty_step():
            used = i + 1
    st = steps[:used]
    return {
        "on": "".join("X" if s["on"] else "." for s in st),
        "accent": "".join("X" if s["accent"] else "." for s in st),
        "pitch": " ".join(str(s["pitch"]) for s in st),
        "gate": " ".join(str(s["gate"]) for s in st),
    }


def _row(attrs, key):
    v = attrs.get(key, "")
    return v if isinstance(v, str) else ""


def _ints(attrs, key):
    v = attrs.get(key, "")
    if isinstance(v, list):
        toks = v
    else:
        toks = str(v).split()
    out = []
    for t in toks:
        try:
            out.append(int(t))
        except (TypeError, ValueError):
            raise PatternError(f"attribute '{key}': {t!r} is not a whole number") from None
    return out


def _decode_figure(attrs, length=None):
    on, acc = _row(attrs, "on"), _row(attrs, "accent")
    pitch, gate = _ints(attrs, "pitch"), _ints(attrs, "gate")
    n = max(len(on), len(acc), len(pitch), len(gate), length or 0)
    steps = []
    for i in range(n):
        steps.append({
            "on": i < len(on) and on[i] in "Xx",
            "accent": i < len(acc) and acc[i] in "Xx",
            "pitch": pitch[i] if i < len(pitch) else 0,
            "gate": gate[i] if i < len(gate) else GATE_DEFAULT,
        })
    return steps


def figure(notes, root, gate=GATE_DEFAULT):
    """Readable steps -> {kind: 'figure', attrs, length, root, warnings}.

    notes: "G2 . G2 Bb2~ C3/ . . D3>" (or a list of tokens); root: the latch root the figure is
    played from (note name or MIDI) - every pitch is stored as an offset from it and must lie in
    -24..+24; gate: the % of a plain note without @ (5..100)."""
    root_n = parse_note(root)
    if not GATE_MIN <= int(gate) <= GATE_DEFAULT:
        raise PatternError(f"gate {gate} outside {GATE_MIN}..{GATE_DEFAULT} %")
    text = notes if isinstance(notes, str) else " ".join(str(t) for t in notes)
    tokens = text.replace("|", " ").split()   # a bar line separates steps, with or without spaces
    if not tokens:
        raise PatternError("no steps")
    if len(tokens) > MAX_STEPS:
        raise PatternError(f"{len(tokens)} steps - a STEP SEQ figure holds at most {MAX_STEPS}")
    steps = []
    for i, tok in enumerate(tokens, 1):
        if tok == ".":
            steps.append(_empty_step())
            continue
        m = STEP_RE.match(tok)
        if not m:
            raise PatternError(f"step {i}: {tok!r} is not a step (a note such as G2 / Bb2> / C3~ / D3/ / F3@60, or . for a rest)")
        n = parse_note(m.group(1))
        mods = m.group(2)
        off = n - root_n
        if not PITCH_MIN <= off <= PITCH_MAX:
            raise PatternError(f"step {i}: {note_name(n, 'b' in m.group(1)[1:])} is {off:+d} semitones from the root "
                               f"{note_name(root_n)} - outside {PITCH_MIN}..+{PITCH_MAX} (JASS would clamp it; "
                               f"pick a root nearer the figure)")
        tie, slide = "~" in mods, "/" in mods
        gates = re.findall(r"@(\d+)", mods)
        if (tie + slide + bool(gates)) > 1 or len(gates) > 1:
            raise PatternError(f"step {i}: {tok!r} - tie (~), slide (/) and @gate exclude each other")
        g = int(gate)
        if gates:
            g = int(gates[0])
            if not GATE_MIN <= g <= GATE_DEFAULT:
                raise PatternError(f"step {i}: gate @{g} outside {GATE_MIN}..{GATE_DEFAULT} %")
        if tie:
            g = GATE_TIE
        if slide:
            g = GATE_SLIDE
        steps.append({"on": True, "accent": ">" in mods, "pitch": off, "gate": g})
    return {"kind": "figure", "attrs": _encode_figure(steps), "length": len(steps),
            "root": root_n, "rootName": note_name(root_n), "warnings": _tie_warnings(steps)}


def _tie_warnings(steps):
    """A TIE / SLIDE step followed by a rest (the figure loops, so the last step looks at step 1)."""
    warnings = []
    for i, s in enumerate(steps):
        if s["on"] and s["gate"] in (GATE_TIE, GATE_SLIDE):
            nxt = steps[(i + 1) % len(steps)]
            if not nxt["on"]:
                kind = "tie" if s["gate"] == GATE_TIE else "slide"
                warnings.append(f"step {i + 1}: {kind} into a rest (step {(i + 1) % len(steps) + 1}) - the rest ends the note, so it plays like gate 100")
    return warnings


def check_figure(attrs, key, mode, root, steps_per_bar=16):
    """Every on-step outside the key and every offset outside -24..+24, as a list of
    {step, bar, beatStep, note, offset, problem} (step / bar 1-based). Empty list = pass."""
    if kind_of(attrs) != "figure":
        raise PatternError("check takes a STEP SEQ figure (on / accent / pitch / gate), not a PERC beat")
    attrs = _attrs_of(attrs)
    root_n = parse_note(root)
    m = mode_name(mode)
    tonic = key_pc(key)
    allowed = set(SCALES[m])
    flats = uses_flats(key, m)
    problems = []
    for i, s in enumerate(_decode_figure(attrs)):
        n = root_n + s["pitch"]
        where = {"step": i + 1, "bar": i // steps_per_bar + 1, "beatStep": i % steps_per_bar + 1,
                 "offset": s["pitch"], "note": note_name(n, flats) if 0 <= n <= 127 else f"MIDI {n}"}
        if not PITCH_MIN <= s["pitch"] <= PITCH_MAX:
            problems.append(dict(where, problem=f"offset {s['pitch']:+d} outside {PITCH_MIN}..+{PITCH_MAX} (JASS clamps it - a different note sounds)"))
        elif s["on"] and (n - tonic) % 12 not in allowed:
            problems.append(dict(where, problem=f"{where['note']} is outside {key} {m}"))
        if s["gate"] < GATE_MIN or s["gate"] > GATE_SLIDE:
            problems.append(dict(where, problem=f"gate {s['gate']} outside {GATE_MIN}..{GATE_SLIDE}"))
    return problems


# ---- PERC beat ---------------------------------------------------------------------------
GM_DRUMS = {   # Source/UI/PercGrid.h PercNames::gmDrum - the names the NOTE knob reads out
    35: "Kick 2", 36: "Kick", 37: "Rimshot", 38: "Snare", 39: "Clap", 40: "Snare 2",
    41: "Tom Lo 2", 42: "HH Closed", 43: "Tom Lo", 44: "HH Pedal", 45: "Tom Mid 2", 46: "HH Open",
    47: "Tom Mid", 48: "Tom Hi 2", 49: "Crash", 50: "Tom Hi", 51: "Ride", 52: "China",
    53: "Ride Bell", 54: "Tambourine", 55: "Splash", 56: "Cowbell", 57: "Crash 2", 59: "Ride 2",
    60: "Bongo Hi", 61: "Bongo Lo", 62: "Conga Mute", 63: "Conga Hi", 64: "Conga Lo",
    69: "Cabasa", 70: "Maracas", 75: "Claves",
}
# Short words -> candidate notes, best first (the first one a lane plays wins).
ALIASES = {
    "kick": [36, 35], "bd": [36, 35], "bassdrum": [36, 35],
    "snare": [38, 40], "sd": [38, 40],
    "hat": [42, 44], "hh": [42, 44], "hihat": [42, 44], "closedhat": [42], "chh": [42], "ch": [42],
    "openhat": [46], "ohh": [46], "oh": [46], "pedalhat": [44], "phh": [44],
    "clap": [39], "cp": [39], "handclap": [39],
    "rim": [37], "rimshot": [37], "sidestick": [37], "rs": [37],
    "tom": [45, 47, 43, 48, 50, 41], "lowtom": [43, 41], "midtom": [47, 45], "hitom": [50, 48], "hightom": [50, 48],
    "crash": [49, 57], "cy": [49, 57], "ride": [51, 59], "bell": [53], "china": [52], "splash": [55],
    "cowbell": [56], "cb": [56], "tambourine": [54], "tamb": [54], "shaker": [70, 69], "maracas": [70],
    "cabasa": [69], "claves": [75], "conga": [63, 64, 62], "bongo": [60, 61],
}


def _norm(name):
    return re.sub(r"[\s_\-]+", "", str(name).lower())


GM_BY_NAME = {_norm(v): k for k, v in GM_DRUMS.items()}


def drum_name(note):
    return GM_DRUMS.get(note, note_name(note))


def kit_lanes(lane_notes):
    return ", ".join(f"{i + 1} {drum_name(n)} ({n})" for i, n in enumerate(lane_notes))


def _lane_for(instrument, lane_notes):
    key = _norm(instrument)
    m = re.match(r"^lane([1-8])$", key)
    if m:
        return int(m.group(1)) - 1
    if key.isdigit():
        candidates = [int(key)]
    elif key in GM_BY_NAME or key in ALIASES:
        # A word that is both (kick, snare, clap ...): its GM note first, then the alias fallbacks.
        candidates = ([GM_BY_NAME[key]] if key in GM_BY_NAME else []) + \
                     [c for c in ALIASES.get(key, []) if c != GM_BY_NAME.get(key)]
    else:
        raise PatternError(f"unknown instrument {instrument!r} - use a GM name ({', '.join(sorted(set(GM_DRUMS.values()))[:8])} ...), "
                           f"a short word (kick, snare, hat, ohh, clap, rim, crash, ride, tom ...), laneN or a note number. "
                           f"The kit's lanes: {kit_lanes(lane_notes)}")
    for c in candidates:
        if c in lane_notes:
            return lane_notes.index(c)
    wanted = " / ".join(f"{drum_name(c)} ({c})" for c in candidates)
    raise PatternError(f"no lane of the kit plays {instrument!r} = {wanted}. The kit's lanes: {kit_lanes(lane_notes)} "
                       f"- drop the row, use another instrument, or set a lane's NOTE (percNoteN) first")


def _vel_of(ch, where):
    if ch in "Xx":
        return VEL_FULL
    if ch == ".":
        return 0
    if ch in "123456789":
        return round(int(ch) * VEL_FULL / 9)
    raise PatternError(f"{where}: {ch!r} - a beat row takes X (hit), . (rest) or 1..9 (velocity)")


def _encode_beat(grid):
    """grid[lane][step] = velocity 0..127 -> attrs as PercPattern::writeXml writes them: every
    lane trimmed to the last hit of ANY lane; vel<n> only for a lane with a softer hit."""
    used = 0
    for lane in grid:
        for i, v in enumerate(lane):
            if v:
                used = max(used, i + 1)
    attrs = {}
    for l in range(PERC_LANES):
        row = (grid[l] + [0] * used)[:used]
        attrs[f"lane{l + 1}"] = "".join("X" if v else "." for v in row)
        if any(0 < v < VEL_FULL for v in row):
            attrs[f"vel{l + 1}"] = "".join(f"{v:02X}" for v in row)
    return attrs


def _decode_beat(attrs, length=None):
    rows = [_row(attrs, f"lane{l + 1}") for l in range(PERC_LANES)]
    n = max([len(r) for r in rows] + [length or 0])
    grid = []
    for l, r in enumerate(rows):
        vel = _row(attrs, f"vel{l + 1}")
        lane = []
        for i in range(n):
            v = 0
            if i < len(r) and r[i] in "Xx":
                v = VEL_FULL
                pair = vel[2 * i:2 * i + 2]
                if len(pair) == 2 and re.match(r"^[0-9A-Fa-f]{2}$", pair) and int(pair, 16) > 0:
                    v = min(int(pair, 16), VEL_FULL)
            lane.append(v)
        grid.append(lane)
    return grid


def _kit(lane_notes, pattern=None):
    """(notes, is_default): the kit's percNote1..8 - given, else the pattern's own laneNotes,
    else JASS's GM default kit. Exactly eight whole numbers 0..127."""
    if lane_notes is None and isinstance(pattern, dict) and pattern.get("laneNotes") is not None:
        lane_notes = pattern["laneNotes"]
    if lane_notes is None:
        return list(DEFAULT_KIT), True
    notes = list(lane_notes)
    if len(notes) != PERC_LANES or not all(isinstance(n, int) and not isinstance(n, bool) and 0 <= n <= 127 for n in notes):
        raise PatternError(f"the kit needs exactly {PERC_LANES} note numbers 0..127 (percNote1..8), got {notes}")
    return notes, False


def _mark_kit(result, notes, is_default):
    result["laneNotes"] = notes
    if is_default:
        result["kit"] = "default"   # built on JASS's GM default kit, not on a kit read from JASS
    else:
        result.pop("kit", None)
    return result


def beat(rows, lane_notes=None):
    """Rows keyed by instrument -> {kind: 'beat', attrs, length, lanes}.

    rows: {"kick": "X...X...", "hh closed": "..X...X.", "snare": "....9..5"} (dict or list of
    (instrument, row) pairs); lane_notes: the kit's percNote1..8 (default: JASS's GM default kit,
    then the result says "kit": "default"). Every row must have the same number of steps; that is
    the beat's length. The result carries laneNotes, which vary / show use."""
    lane_notes, is_default = _kit(lane_notes)
    items = list(rows.items()) if isinstance(rows, dict) else list(rows)
    if not items:
        raise PatternError("no rows")
    grid = [[] for _ in range(PERC_LANES)]
    taken, length = {}, None
    for instrument, row in items:
        lane = _lane_for(instrument, lane_notes)
        if lane in taken:
            raise PatternError(f"{instrument!r} and {taken[lane]!r} both land on lane {lane + 1} ({drum_name(lane_notes[lane])}) - merge them into one row")
        taken[lane] = instrument
        cells = re.sub(r"[\s|]", "", row)
        if length is None:
            length = len(cells)
        elif len(cells) != length:
            raise PatternError(f"row {instrument!r} has {len(cells)} steps, the first row {length} - all rows need the same length")
        grid[lane] = [_vel_of(ch, f"row {instrument!r} step {i + 1}") for i, ch in enumerate(cells)]
    if not length:
        raise PatternError("empty rows")
    if length > MAX_STEPS:
        raise PatternError(f"{length} steps - PERC holds at most {MAX_STEPS}")
    for l in range(PERC_LANES):
        grid[l] = (grid[l] + [0] * length)[:length]
    lanes = {inst: {"lane": l + 1, "note": lane_notes[l], "name": drum_name(lane_notes[l])} for l, inst in taken.items()}
    return _mark_kit({"kind": "beat", "attrs": _encode_beat(grid), "length": length, "lanes": lanes},
                     lane_notes, is_default)


# ---- variations --------------------------------------------------------------------------
def _attrs_of(p):
    if isinstance(p, dict) and isinstance(p.get("attrs"), dict):
        return p["attrs"]
    if isinstance(p, dict) and isinstance(p.get("result"), dict) and isinstance(p["result"].get("attrs"), dict):
        return p["result"]["attrs"]   # a raw channel reply
    if isinstance(p, dict):
        return p
    raise PatternError("a pattern is a JSON object with 'attrs' (or the attrs themselves)")


def kind_of(p):
    if isinstance(p, dict) and p.get("kind") in ("figure", "beat"):
        return p["kind"]
    a = _attrs_of(p)
    if any(k.startswith("lane") for k in a):
        return "beat"
    if any(k in a for k in ("on", "accent", "pitch", "gate")):
        return "figure"
    raise PatternError("cannot tell a figure (on / accent / pitch / gate) from a beat (lane1..8)")


def _length_of(p, n_decoded, length=None):
    """The pattern's step count: `length` when given (the LEN value - a pattern_get reply is
    trimmed to the last used step and loses trailing rests), else the pattern's own `length`,
    else what the rows hold."""
    if length is None and isinstance(p, dict) and isinstance(p.get("length"), int):
        length = p["length"]
    if length is None:
        return n_decoded
    if not isinstance(length, int) or isinstance(length, bool) or not 1 <= length <= MAX_STEPS:
        raise PatternError(f"length {length!r} must be a whole number 1..{MAX_STEPS}")
    if length < n_decoded:
        raise PatternError(f"length {length} is shorter than the {n_decoded} steps the rows hold")
    return length


def _vary_figure_bar(bar, how, arg, steps_per_beat, index):
    out = [dict(s) for s in bar]
    if how == "copy":
        return out
    if how == "transpose":
        for i, s in enumerate(out):
            if s["on"]:
                s["pitch"] += arg
                if not PITCH_MIN <= s["pitch"] <= PITCH_MAX:
                    raise PatternError(f"transpose {arg:+d}: step {index + i + 1} lands on offset {s['pitch']:+d}, outside {PITCH_MIN}..+{PITCH_MAX}")
        return out
    if how == "thin":   # drop the notes on the off-beat sixteenths (odd steps)
        for i, s in enumerate(out):
            if i % 2 == 1 and s["on"]:
                out[i] = _empty_step()
                if i > 0 and out[i - 1]["on"] and out[i - 1]["gate"] in (GATE_TIE, GATE_SLIDE):
                    out[i - 1]["gate"] = GATE_DEFAULT   # nothing left to tie into
        return out
    if how == "fill":   # the last beat: every rest plays the last sounding pitch, short
        last = next((s["pitch"] for s in reversed(out[:len(out) - steps_per_beat]) if s["on"]), 0)
        for i in range(max(0, len(out) - steps_per_beat), len(out)):
            if out[i]["on"]:
                last = out[i]["pitch"]
            else:
                out[i] = {"on": True, "accent": False, "pitch": last, "gate": 50}
        return out
    raise AssertionError(how)


def _vary_beat_bar(bar, how, arg, steps_per_beat, fill_lane):
    out = [list(l) for l in bar]
    n = len(out[0]) if out else 0
    if how == "copy":
        return out
    if how == "transpose":
        raise PatternError("transpose applies to figures, not to beats")
    if how == "thin":
        for lane in out:
            for i in range(1, n, 2):
                lane[i] = 0
        return out
    if how == "fill":
        start = max(0, n - steps_per_beat)
        span = n - start
        for k, i in enumerate(range(start, n)):
            if not out[fill_lane][i]:
                out[fill_lane][i] = round(64 + (VEL_FULL - 64) * k / max(1, span - 1))   # rising roll
        return out
    raise AssertionError(how)


def _fill_lane(grid, lane_notes, fill_with):
    if fill_with is not None:
        return _lane_for(fill_with, lane_notes)
    for note in (38, 40, 39):           # a snare, else a clap
        if note in lane_notes and any(grid[lane_notes.index(note)]):
            return lane_notes.index(note)
    busiest = max(range(PERC_LANES), key=lambda l: (sum(1 for v in grid[l] if v) if lane_notes[l] not in (35, 36) else -1))
    return busiest


def vary(pattern, how, every=2, bars=None, bar_steps=16, steps_per_beat=4, lane_notes=None, fill_with=None, length=None):
    """Repeat bars with a variation: every `every`-th bar (1-based: bar every, 2*every, ...) gets
    `how`, the others are plain copies. The source is tiled to max(its bars, `bars` or `every`)
    bars, so a 1-bar figure with every=4 becomes 4 bars, and a call on a longer pattern varies it
    in place - calls chain ("bar 2 transposed, fill every 4th bar" = transpose every 2, bars 4,
    then fill every 4).

    how: 'copy' | 'transpose N' (figures; semitones) | 'thin' (drop the off-beat sixteenths =
    odd steps) | 'fill' (last beat busier: a figure's rests play the last pitch at gate 50, a
    beat's snare - or `fill_with`, an instrument - rolls up in velocity). thin / fill assume a
    1/16 grid (bar_steps 16, steps_per_beat 4) unless those are passed.
    length: the pattern's LEN when it holds trailing rests the rows do not show (pattern_get).
    lane_notes: the kit (default: the pattern's laneNotes, else the GM default kit).
    Returns the same shape as figure() / beat(); length <= 768 or an error."""
    kind = kind_of(pattern)
    parts = str(how).split()
    if not parts or parts[0] not in ("copy", "transpose", "thin", "fill"):
        raise PatternError(f"unknown variation {how!r} - copy, transpose N, thin, fill")
    name, arg = parts[0], 0
    if name == "transpose":
        if len(parts) != 2 or not re.match(r"^[+-]?\d+$", parts[1]):
            raise PatternError("transpose needs a whole number of semitones: 'transpose 5' / 'transpose -2'")
        arg = int(parts[1])
    elif len(parts) != 1:
        raise PatternError(f"{name} takes no argument")
    if int(every) < 1 or int(bar_steps) < 1 or int(steps_per_beat) < 1:
        raise PatternError("every, bar_steps and steps_per_beat must be 1 or more")
    attrs = _attrs_of(pattern)
    if kind == "figure":
        steps = _decode_figure(attrs)
        length = _length_of(pattern, len(steps), length)
        steps = (steps + [_empty_step()] * length)[:length]
    else:
        grid = _decode_beat(attrs)
        length = _length_of(pattern, len(grid[0]), length)
        grid = [(l + [0] * length)[:length] for l in grid]
    if length == 0 or length % bar_steps:
        raise PatternError(f"pattern length {length} is not a whole number of {bar_steps}-step bars - "
                           f"a pattern_get reply is trimmed to its last used step: pass the LEN value as "
                           f"length (--length), or bar_steps (--bar-steps)")
    src_bars = length // bar_steps
    total = max(src_bars, int(bars) if bars else int(every))
    if total * bar_steps > MAX_STEPS:
        raise PatternError(f"{total} bars of {bar_steps} = {total * bar_steps} steps - at most {MAX_STEPS}")
    if int(every) > total:
        raise PatternError(f"every {every} on {total} bar(s): no bar gets the variation - pass bars >= {every}")
    result = dict(pattern) if isinstance(pattern, dict) and "attrs" in pattern else {"kind": kind}
    result["kind"] = kind
    result.pop("check", None)   # it was the source's; check the varied figure again
    if kind == "figure":
        out = []
        for b in range(total):
            src = steps[(b % src_bars) * bar_steps:(b % src_bars + 1) * bar_steps]
            out += _vary_figure_bar(src, name, arg, steps_per_beat, b * bar_steps) if (b + 1) % every == 0 else [dict(s) for s in src]
        result["attrs"] = _encode_figure(out)
        result["warnings"] = _tie_warnings(out)
    else:
        notes, is_default = _kit(lane_notes, pattern)
        _mark_kit(result, notes, is_default)
        fl = _fill_lane(grid, notes, fill_with) if name == "fill" else 0
        out = [[] for _ in range(PERC_LANES)]
        for b in range(total):
            src = [l[(b % src_bars) * bar_steps:(b % src_bars + 1) * bar_steps] for l in grid]
            bar = _vary_beat_bar(src, name, arg, steps_per_beat, fl) if (b + 1) % every == 0 else src
            for l in range(PERC_LANES):
                out[l] += bar[l]
        result["attrs"] = _encode_beat(out)
    result["length"] = total * bar_steps
    return result


# ---- reading back ------------------------------------------------------------------------
def show(pattern, root=None, lane_notes=None, flats=False, bar_steps=16, length=None):
    """A pattern as readable text (for reports and for reading style examples from
    pattern.get): a figure as step tokens (needs the root), a beat as one row per used lane
    (lane names from lane_notes, else the pattern's laneNotes, else the GM default kit).
    length: the LEN value, to show trailing rests a pattern_get reply has trimmed."""
    kind = kind_of(pattern)
    attrs = _attrs_of(pattern)
    if kind == "figure":
        if root is None:
            raise PatternError("show needs the root (the latch note) for a figure")
        r = parse_note(root)
        steps = _decode_figure(attrs)
        steps = _decode_figure(attrs, _length_of(pattern, len(steps), length))
        toks = []
        for i, s in enumerate(steps):
            if i and i % bar_steps == 0:
                toks.append("|")
            if not s["on"]:
                toks.append(".")
                continue
            t = note_name(r + s["pitch"], flats)
            if s["accent"]:
                t += ">"
            if s["gate"] == GATE_TIE:
                t += "~"
            elif s["gate"] == GATE_SLIDE:
                t += "/"
            elif s["gate"] != GATE_DEFAULT:
                t += f"@{s['gate']}"
            toks.append(t)
        return " ".join(toks)
    notes, _ = _kit(lane_notes, pattern)
    grid = _decode_beat(attrs)
    grid = _decode_beat(attrs, _length_of(pattern, len(grid[0]), length))
    lines = []
    for l, lane in enumerate(grid):
        if not any(lane):
            continue
        cells = "".join("." if not v else "X" if v == VEL_FULL else str(max(1, min(9, round(v * 9 / VEL_FULL)))) for v in lane)
        cells = "|".join(cells[i:i + bar_steps] for i in range(0, len(cells), bar_steps))
        lines.append(f"lane{l + 1} {drum_name(notes[l]):<10} {cells}")
    return "\n".join(lines)


def len_param(lane):
    """The LEN parameter id for a pattern.set lane: A -> seqLength, B -> bseqLength, perc -> percLength."""
    return {"A": "seqLength", "B": "bseqLength", "perc": "percLength"}[lane]


def same(a, b):
    """True when two attr maps describe the same pattern as JASS stores it (compares the
    canonical encodings, so a pattern.get reply and a helper result compare directly)."""
    ka, kb = kind_of(a), kind_of(b)
    if ka != kb:
        return False
    if ka == "figure":
        return _encode_figure(_decode_figure(_attrs_of(a))) == _encode_figure(_decode_figure(_attrs_of(b)))
    return _encode_beat(_decode_beat(_attrs_of(a))) == _encode_beat(_decode_beat(_attrs_of(b)))


# ---- selftest ----------------------------------------------------------------------------
def selftest():
    fails, count = [], [0]

    def expect(cond, what):
        count[0] += 1
        if not cond:
            fails.append(what)

    def raises(fn, needle, what):
        count[0] += 1
        try:
            fn()
        except PatternError as e:
            if needle not in str(e):
                fails.append(f"{what}: message {str(e)!r} lacks {needle!r}")
            return
        fails.append(f"{what}: no error")

    # notes and scales
    expect(parse_note("C4") == 60 and parse_note("G2") == 43 and parse_note("Bb2") == 46 and parse_note("F#3") == 54, "note names")
    expect(note_name(46, True) == "Bb2" and note_name(46) == "A#2", "note spelling")
    expect(scale("G", "minor") == [0, 2, 3, 5, 7, 8, 10], "G minor")
    expect(scale("A", "pentatonic minor") == [0, 3, 5, 7, 10] and scale("E", "blues") == [0, 3, 5, 6, 7, 10], "pentatonic / blues")
    expect(scale("D", "harmonic") == [0, 2, 3, 5, 7, 8, 11] and scale("D", "dorian")[5] == 9, "aliases / dorian")
    raises(lambda: scale("H", "minor"), "not a key", "bad key")
    raises(lambda: scale("G", "lydian dominant"), "unknown mode", "bad mode")
    expect(uses_flats("G", "minor") and not uses_flats("E", "minor") and uses_flats("Bb", "major"), "flat keys")

    # figure: encoding, tie / slide / gate / accent
    f = figure("G2 . G2 Bb2~ C3/ . . D3>", "G2")
    expect(f["length"] == 8, "figure length")
    expect(f["attrs"] == {"on": "X.XXX..X", "accent": ".......X", "pitch": "0 0 0 3 5 0 0 7",
                          "gate": "100 100 100 101 102 100 100 100"}, f"figure attrs {f['attrs']}")
    expect(any("slide into a rest" in w for w in f["warnings"]), "slide-into-rest warning")
    f2 = figure("G2@60 | Bb2> . .", "G2")
    expect(f2["length"] == 4 and f2["attrs"]["on"] == "XX" and f2["attrs"]["gate"] == "60 100", "trailing rests trimmed, bar line, @gate")
    raises(lambda: figure("G2~/", "G2"), "exclude", "tie+slide")
    raises(lambda: figure("G2@3", "G2"), "outside 5..100", "gate range")
    raises(lambda: figure("G2 H2", "G2"), "step 2", "bad token names its step")
    # the +-24 clamp (the Roboter lesson)
    raises(lambda: figure("C4 . C2", "D4"), "step 3: C2 is -26", "offset beyond -24 caught at build (LatchRoot 62 vs C2)")
    raises(lambda: figure("G2 G4 G5", "G2"), "+36", "offset beyond +24")
    expect(figure("C2 C6", "C4")["attrs"]["pitch"] == "-24 24", "the window edges pass")
    raises(lambda: figure(" ".join(["G2"] * 769), "G2"), "at most 768", "769 steps")
    expect(figure(" ".join(["G2"] * 768), "G2")["length"] == 768, "768 steps")

    # check_figure
    expect(check_figure(f, "G", "minor", "G2") == [], "in-key figure passes")
    bad = figure("G2 A2 B2 C3", "G2")   # B2 is not in G minor (Bb is)
    p = check_figure(bad, "G", "minor", "G2")
    expect(len(p) == 1 and p[0]["step"] == 3 and p[0]["note"] == "B2" and "outside G minor" in p[0]["problem"], f"out-of-key {p}")
    p = check_figure({"on": "X.X", "pitch": "0 0 26", "gate": ""}, "G", "minor", "G2")
    expect(len(p) == 1 and p[0]["step"] == 3 and p[0]["note"] == "A4" and "+26" in p[0]["problem"], f"offset +26 {p}")
    p = check_figure({"on": "XX", "pitch": [0, -25]}, "C", "major", "C3")
    expect(len(p) == 1 and p[0]["note"] == "B0" and "-25" in p[0]["problem"], f"offset -25 as array {p}")
    expect(check_figure(figure("C4 Eb4 F4 F#4 G4 Bb4", "C4"), "C", "blues", "C4") == [], "blues in key")
    expect(check_figure({"on": "X.", "pitch": "0 1"}, "C", "major", "C4") == [], "rests ignored for the key")

    # beat on the default GM kit
    b = beat({"kick": "X...X...X...X...", "HH Closed": "..X...X...X...X.", "snare": "....9.......5..3"})
    expect(b["length"] == 16 and b["lanes"]["kick"]["lane"] == 1 and b["lanes"]["HH Closed"]["lane"] == 3
           and b["lanes"]["snare"]["lane"] == 2, f"lane mapping {b['lanes']}")
    a = b["attrs"]
    expect(a["lane1"] == "X...X...X...X..." and a["lane3"] == "..X...X...X...X." and a["lane5"] == "." * 16, "rows padded to the last hit")
    expect("vel1" not in a and "vel3" not in a and a["vel2"] == "00000000" + "7F" + "00" * 7 + "47" + "0000" + "2A", f"vel row {a.get('vel2')}")
    expect(len([k for k in a if k.startswith("lane")]) == 8, "eight lanes written")
    b2 = beat({"kick": "X...", "hat": "..X."})
    expect(b2["length"] == 4 and b2["attrs"]["lane1"] == "X..", "trimmed to the last hit of any lane")
    expect(b2["attrs"]["lane3"] == "..X", "hat row trimmed")
    raises(lambda: beat({"cowbell": "X..."}), "1 Kick (36)", "missing instrument names the kit's lanes")
    raises(lambda: beat({"gong": "X..."}), "unknown instrument", "unknown word")
    raises(lambda: beat({"kick": "X...", "snare": "X......."}), "same length", "row lengths")
    raises(lambda: beat({"kick": "X..o"}), "step 4", "bad cell")
    raises(lambda: beat({"kick": "X...", "bd": "..X."}), "both land on lane 1", "two rows one lane")
    kit = [36, 38, 42, 46, 39, 37, 45, 56]   # a kit with a cowbell on lane 8
    expect(beat({"cowbell": "X...", "lane2": "..X."}, kit)["attrs"]["lane8"] == "X..", "custom kit / laneN key")
    expect(beat({"42": "X"}, kit)["lanes"]["42"]["lane"] == 3, "note-number key")

    # vary
    one = figure("G2 . Bb2 . C3 . D3 .  G2 . F2 . G2 . . .", "G2")
    v = vary(one, "copy", every=2)
    expect(v["length"] == 32 and v["attrs"]["on"] == "X.X.X.X.X.X.X..." + "X.X.X.X.X.X.X", f"copy doubles {v['attrs']['on']}")
    v = vary(one, "transpose 5", every=2, bars=4)
    pitches = v["attrs"]["pitch"].split()
    expect(v["length"] == 64 and pitches[0] == "0" and pitches[16] == "5" and pitches[32] == "0" and pitches[48] == "5", "transpose bars 2 and 4")
    v4 = vary(v, "fill", every=4)
    expect(v4["length"] == 64 and v4["attrs"]["on"][60:64] == "XXXX" and v4["attrs"]["on"][44:48] == "X...", "fill only bar 4, chained")
    expect(vary(one, "thin", every=1)["attrs"]["on"] == one["attrs"]["on"], "thin keeps an on-beat figure")
    th = vary(figure("G2 G2 G2 G2", "G2"), "thin", every=1, bar_steps=4)
    expect(th["attrs"]["on"] == "X.X" and th["length"] == 4, "thin drops odd steps")
    raises(lambda: vary(one, "transpose 30", every=1), "outside", "transpose beyond the window")
    raises(lambda: vary(one, "copy", every=2, bars=49), "at most 768", "768 cap")
    expect(vary(one, "copy", every=2, bars=48)["length"] == 768, "48 bars fit")
    raises(lambda: vary(figure("G2 G2 G2", "G2"), "copy"), "whole number", "partial bar")
    raises(lambda: vary(one, "swing"), "unknown variation", "unknown how")
    bv = vary(b, "fill", every=4)
    expect(bv["length"] == 64 and bv["attrs"]["lane2"][60:64] == "XXXX" and bv["attrs"]["lane2"][44:48] == "X..X", f"beat fill on the snare {bv['attrs']['lane2'][44:64]}")
    expect(bv["attrs"]["vel2"][120:128] == "47556A2A", f"fill rises, own hits kept {bv['attrs']['vel2'][120:128]}")
    raises(lambda: vary(b, "transpose 2"), "figures", "transpose a beat")
    expect(vary(b, "thin", every=1)["attrs"]["lane3"] == "..X...X...X...X", "thin keeps even-step hats")

    # review pass 1 (2026-12-10)
    expect(figure("G2|A2 | Bb2", "G2")["attrs"]["pitch"] == "0 2 3", "bar line without spaces separates steps")
    expect(scale("G", "mixolydian") == [0, 2, 4, 5, 7, 9, 10] and scale("F", "lydian")[3] == 6
           and scale("B", "locrian")[4] == 6, "mixolydian / lydian / locrian")
    expect(uses_flats("F", "mixolydian") and not uses_flats("G", "mixolydian") and uses_flats("C", "locrian"), "new modes spell")
    raises(lambda: check_figure(b, "G", "minor", "G2"), "not a PERC beat", "check refuses a beat")
    kick2 = [35, 38, 42, 46, 39, 37, 45, 49]
    expect(beat({"kick": "X..."}, kick2)["lanes"]["kick"]["note"] == 35, "kick falls back to Kick 2")
    expect(beat({"Kick": "X..."})["lanes"]["Kick"]["note"] == 36, "GM name first")
    raises(lambda: beat({"kick": "X"}, [36, 38]), "exactly 8", "short kit")
    raises(lambda: beat({"kick": "X"}, [36, 38, 42, 46, 39, 37, 45, 200]), "0..127", "kit note range")
    expect(b["kit"] == "default" and b["laneNotes"] == DEFAULT_KIT and "kit" not in beat({"kick": "X"}, kit), "kit marked")
    cb = beat({"cowbell": "X...X...X...X...", "snare": "....X.......X..."}, kit)
    cbf = vary(cb, "fill", every=2)
    expect(cbf["laneNotes"] == kit and "kit" not in cbf and "lane8 Cowbell" in show(cbf), "vary / show use the pattern's kit")
    got = {"lane": "A", "attrs": dict(one["attrs"])}   # a pattern_get reply: no length, trailing rests gone
    raises(lambda: vary(got, "copy"), "--length", "trimmed reply names the length option")
    expect(vary(got, "copy", length=16)["length"] == 32, "length argument")
    expect(show(got, root="G2", length=16).count(".") == 9, "show pads to the length")
    raises(lambda: vary(one, "fill", every=4, bars=2), "no bar gets", "every beyond the bars")
    fc = dict(figure("G2~ G2 . .", "G2"), check=[])
    vc = vary(fc, "thin", every=1, bar_steps=4)
    expect("check" not in vc and vc["warnings"] == [] and vc["attrs"]["gate"] == "100", "vary drops check, recomputes warnings")
    vt = vary(figure("G2~ A2 . .", "G2"), "copy", every=1, bar_steps=4)
    expect(len(vt["warnings"]) == 0, "tie into a note: no warning")
    vs = vary(figure("G2 A2/ . .", "G2"), "copy", every=2, bar_steps=4)
    expect([w[:7] for w in vs["warnings"]] == ["step 2:", "step 6:"], f"warnings for every copy {vs['warnings']}")

    # CLI exit codes (in-process; stderr / stdout swallowed)
    import io, os, tempfile, contextlib

    def cli(argv, stdin=""):
        old_in = sys.stdin
        sys.stdin = io.StringIO(stdin)
        try:
            with contextlib.redirect_stdout(io.StringIO()) as out, contextlib.redirect_stderr(io.StringIO()) as err:
                code = main(argv)
        finally:
            sys.stdin = old_in
        return code, out.getvalue(), err.getvalue()

    beat_json = json.dumps(b)
    code, _, err = cli(["check", "--root", "G2", "--key", "G"], beat_json)
    expect(code == 2 and "not a PERC beat" in err, f"CLI check on a beat -> 2 ({code} {err!r})")
    code, _, err = cli(["show", "--lanes", "36,38"], beat_json)
    expect(code == 2 and "exactly 8" in err, f"CLI short --lanes -> 2 ({code} {err!r})")
    code, _, err = cli(["vary", "--how", "fill", "--lanes", "36,38,42"], beat_json)
    expect(code == 2 and "exactly 8" in err, f"CLI vary short --lanes -> 2 ({code})")
    missing = os.path.join(tempfile.gettempdir(), "jass_pattern_selftest_missing.json")
    code, _, err = cli(["show", "--in", missing])
    expect(code == 2 and "cannot read --in" in err, f"CLI missing --in -> 2 ({code} {err!r})")
    code, _, err = cli(["figure", "--root", "G2", "--mode", "minor", "G2"])
    expect(code == 2 and "--mode without --key" in err, f"CLI --mode alone -> 2 ({code})")
    code, _, err = cli(["figure", "--root", "--key", "G2"])
    expect(code == 2 and "needs a value" in err, f"CLI option without value -> 2 ({code} {err!r})")
    code, out, _ = cli(["figure", "--root", "G2", "--key", "G", "--mode", "minor", "G2 B2"])
    rep_ = json.loads(out)["check"] if code == 1 else {}
    expect(code == 1 and rep_.get("key") == "G" and rep_.get("mode") == "minor" and not rep_.get("pass"), f"CLI check found problems -> 1 ({code})")
    code, out, _ = cli(["check", "--root", "G2", "--key", "G", "--mode", "minor"], json.dumps(f))
    expect(code == 0 and json.loads(out)["pass"] and json.loads(out)["mode"] == "minor", f"CLI check pass -> 0 ({code})")
    code, _, _ = cli(["vary", "--how", "copy", "--length", "16"], json.dumps(got))
    expect(code == 0, f"CLI vary --length -> 0 ({code})")
    code, _, err = cli(["vary", "--how", "copy"], "not json")
    expect(code == 2 and "unreadable" in err, "CLI bad JSON -> 2")

    # show / same: the round trip a pattern.get reply makes
    expect(show(f, root="G2", flats=True) == "G2 . G2 Bb2~ C3/ . . D3>", "show figure")
    expect(same(f, {"attrs": dict(f["attrs"])}) and not same(f, one), "same")
    expect(same(f["attrs"], {"on": "X.XXX..X", "accent": ".......X", "pitch": [0, 0, 0, 3, 5, 0, 0, 7],
                            "gate": "100 100 100 101 102"}), "same ignores default tails / array form")
    expect("lane2 Snare" in show(b) and "9" not in show(b).splitlines()[0], "show beat")
    expect(len_param("B") == "bseqLength", "len param")

    print(f"jass_pattern selftest: {count[0] - len(fails)}/{count[0]} passed")
    for f_ in fails:
        print("  FAIL:", f_)
    return 0 if not fails else 1


# ---- CLI ---------------------------------------------------------------------------------
def _read_pattern(opts):
    src = opts.get("in")
    if src:
        try:
            with open(src, encoding="utf-8-sig") as f:
                text = f.read()
        except OSError as e:
            raise PatternError(f"cannot read --in {src}: {e.strerror or e}") from None
    else:
        text = sys.stdin.read()
    try:
        return json.loads(text)
    except json.JSONDecodeError as e:
        raise PatternError(f"pattern JSON unreadable: {e}") from None


def _parse(argv, known):
    opts, rest = {}, []
    i = 0
    while i < len(argv):
        a = argv[i]
        if a.startswith("--"):
            k = a[2:].replace("-", "_")
            if k not in known:
                raise PatternError(f"unknown option {a} - this command takes: " + ", ".join("--" + o.replace("_", "-") for o in sorted(known)))
            if i + 1 >= len(argv) or argv[i + 1].startswith("--"):
                raise PatternError(f"{a} needs a value")
            opts[k] = argv[i + 1]
            i += 2
        else:
            rest.append(a)
            i += 1
    return opts, rest


def _int_opt(opts, key, default=None):
    if key not in opts:
        return default
    try:
        return int(opts[key])
    except ValueError:
        raise PatternError(f"--{key.replace('_', '-')} {opts[key]!r}: not a whole number") from None


def _lanes_opt(opts):
    if "lanes" not in opts:
        return None
    try:
        notes = [int(x) for x in opts["lanes"].split(",")]
    except ValueError:
        notes = None
    if notes is None or len(notes) != PERC_LANES or not all(0 <= n <= 127 for n in notes):
        raise PatternError(f"--lanes takes exactly {PERC_LANES} note numbers 0..127, comma-separated "
                           f"(the kit's percNote1..8), got {opts['lanes']!r}")
    return notes


def _check_report(pattern, key, mode, root):
    problems = check_figure(pattern, key, mode, root)
    return {"key": key, "mode": mode_name(mode), "root": note_name(parse_note(root)),
            "pass": not problems, "problems": problems}


def _run(cmd, args):
    if cmd == "figure":
        opts, rest = _parse(args, {"root", "key", "mode", "gate"})
        if "root" not in opts or not rest:
            raise PatternError("figure needs --root NOTE and the steps")
        if "mode" in opts and "key" not in opts:
            raise PatternError("--mode without --key: the key check needs both (--key G --mode minor)")
        out = figure(" ".join(rest), opts["root"], _int_opt(opts, "gate", GATE_DEFAULT))
        if "key" in opts:
            out["check"] = _check_report(out, opts["key"], opts.get("mode", "major"), opts["root"])
        print(json.dumps(out, indent=1))
        return 1 if "check" in out and not out["check"]["pass"] else 0
    if cmd == "beat":
        opts, rest = _parse(args, {"lanes"})
        rows = []
        for r in rest:
            name, sep, cells = r.partition("=")
            if not sep:
                raise PatternError(f"{r!r}: a row is instrument=cells (kick=X...X...)")
            rows.append((name, cells))
        print(json.dumps(beat(rows, _lanes_opt(opts)), indent=1))
        return 0
    if cmd == "check":
        opts, _ = _parse(args, {"root", "key", "mode", "in"})
        if "root" not in opts or "key" not in opts:
            raise PatternError("check needs --root NOTE --key KEY [--mode MODE]")
        report = _check_report(_read_pattern(opts), opts["key"], opts.get("mode", "major"), opts["root"])
        print(json.dumps(report, indent=1))
        return 0 if report["pass"] else 1
    if cmd == "vary":
        opts, _ = _parse(args, {"how", "every", "bars", "bar_steps", "steps_per_beat", "lanes", "fill_with", "in", "length"})
        if "how" not in opts:
            raise PatternError("vary needs --how (copy | 'transpose N' | thin | fill)")
        out = vary(_read_pattern(opts), opts["how"], _int_opt(opts, "every", 2), _int_opt(opts, "bars"),
                   _int_opt(opts, "bar_steps", 16), _int_opt(opts, "steps_per_beat", 4), _lanes_opt(opts),
                   opts.get("fill_with"), _int_opt(opts, "length"))
        print(json.dumps(out, indent=1))
        return 0
    if cmd == "show":
        opts, _ = _parse(args, {"root", "lanes", "in", "bar_steps", "key", "mode", "length"})
        p = _read_pattern(opts)
        root = opts.get("root")
        flats = uses_flats(opts["key"], opts.get("mode", "major")) if "key" in opts else "b" in (root or "")[1:]
        print(show(p, root, _lanes_opt(opts), flats=flats, bar_steps=_int_opt(opts, "bar_steps", 16),
                   length=_int_opt(opts, "length")))
        return 0
    raise PatternError(f"unknown command {cmd!r} - figure, beat, check, vary, show, --selftest")


def main(argv):
    """Exit 0 = ok, 1 = check found problems (or a selftest failed), 2 = any error."""
    for stream in (sys.stdout, sys.stderr):
        try:
            stream.reconfigure(encoding="utf-8")
        except (AttributeError, ValueError):
            pass
    if not argv or argv[0] in ("-h", "--help"):
        print(__doc__)
        return 2
    if argv[0] == "--selftest":
        return selftest()
    try:
        return _run(argv[0], argv[1:])
    except PatternError as e:
        print(f"jass_pattern: {e}", file=sys.stderr)
    except OSError as e:
        print(f"jass_pattern: {e}", file=sys.stderr)
    except Exception as e:   # never a traceback with exit 1, which means "check found problems"
        print(f"jass_pattern: internal error: {type(e).__name__}: {e}", file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
