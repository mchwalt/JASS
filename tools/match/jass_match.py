r"""Story 19.4 - sound matching: move a small, named set of JASS parameters until a render
sounds like a reference clip.

Talks to the running standalone over the control channel (tools/control/jass_ctl.py, one
connection, no MCP), renders every candidate through `render`, scores it with features.py
(numpy) and lets CMA-ES (the `cma` package) move the parameters - continuous knobs and
discrete choices (WAVE, FILTER TYPE / SLOPE, ...). numpy + cma are the one exception to the
standard-library rule (DEVELOPER_GUIDE 3.4): `python -m pip install cma`. Run with `python -I`.

    python -I tools/match/jass_match.py --ref C:/clips/pad.wav --window 1.0 4.0 --mode note \
        --spec tools/match/examples/note-selftest.json --budget 400
    python -I tools/match/jass_match.py --make-ref C:/clips/selftest-ref.wav --spec run.json
    python -I tools/match/jass_match.py --ref ... --spec ... --budget 1      # score the start only

Options:
  --ref WAV            the reference (a stem or a held note); stays local, never in the repo
  --window T0 T1       the part of the reference to match (seconds); default the whole file
  --mode note|figure   default: run.json "mode", else note
  --spec RUN.json      search space, start, stimulus, weights (tools/match/README.md)
  --budget N           renders at most (default run.json "budget", else DEFAULT_BUDGET); the
                       start point is render 1
  --out DIR            run folder (default %AppData%\JASS\Match\runs\<spec>-<time>); refused
                       inside the repo
  --save NAME          also store the best patch with preset.save NAME (never overwrites)
  --end-session        end the session after the run (session.end restores the player's
                       sound); default: the session stays open with the best patch loaded,
                       for the A/B
  --make-ref WAV       render run.json "target" (on top of the start) as a reference and stop
  --seed N             CMA-ES seed (default run.json "seed", else 1)
  --port N             overrides control.json

Stops at the budget, at a plateau (run.json "plateau" generations without gain) or on Ctrl+C;
the report (<out>/report.md, curve.csv, best.json, best.wav) is written in every case.
Exit code 0 when the run finished (any stop reason but an error), 1 on a channel / render error
during the run, 2 on usage errors.
"""
import datetime
import itertools
import json
import math
import os
import re
import shutil
import sys
import time
import warnings

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)
REPO = os.path.dirname(TOOLS)
for _p in (HERE, os.path.join(TOOLS, "control")):
    if _p not in sys.path:
        sys.path.insert(0, _p)   # python -I does not put the script's folder on sys.path

import jass_ctl      # noqa: E402  - port rules, line protocol: one source
import jass_play     # noqa: E402  - note names

MISSING = []          # numpy / cma: checked by main() before anything connects
try:
    import numpy as np   # noqa: E402
    import features      # noqa: E402
except ImportError:
    np = features = None
    MISSING.append("numpy")
with warnings.catch_warnings():
    warnings.simplefilter("ignore")   # cma warns about a missing matplotlib on import
    try:
        import cma   # noqa: E402
    except ImportError:
        cma = None
        MISSING.append("cma")
INSTALL_HINT = "python -m pip install cma numpy"
BUSY_HINT = ("JASS answered busy: another client holds its only control slot - most likely the MCP "
             "'jass' server of a Claude Code session. Free it (restart or disconnect that server from "
             "/mcp, or close that session) and run again.")

DEFAULT_BUDGET = 1500     # measured live 2026-12-13: note 0.06 s, 4-bar figure 0.19 s per candidate -> 1.5 / 5 min
DEFAULT_PLATEAU = 8       # generations without a gain of PLATEAU_REL
PLATEAU_REL = 1e-3
DEFAULT_RESTARTS = 3      # IPOP restarts after a plateau / convergence while budget is left
DEFAULT_SIGMA = 0.3
MAX_PARAMS = 12           # "a small, named subset"
MAX_SECONDS = 600         # render's own limit
# Parameters the matcher never moves: they change the voice count (spec: Never).
DENIED_SUFFIXES = ("UniVoices",)
DENIED_IDS = ("glideMode",)
SPEC_KEYS = {"mode", "space", "start", "stimulus", "weights", "segments", "align", "plateau",
             "sigma", "popsize", "seed", "budget", "target", "comment", "restarts", "hold"}
# A preset load keeps the live LAYERS settings (a single-layer preset; maintainer decision
# 2026-11-18): after start.preset these are pinned unless run.json fixes or searches the id.
LAYER_PINS = (("layerALevel", 1.0), ("layerMode", "Single"))
NOTE_MATCH_S = 0.050      # a stimulus note-on this close to a note window's start is that note


class UsageError(ValueError):
    pass


class ChannelError(RuntimeError):
    pass


# ---- run.json ------------------------------------------------------------------------------

class Coord:
    """One searched parameter: continuous (lo, hi, scale) or discrete (choices)."""

    def __init__(self, pid, entry):
        self.id = pid
        self.choices = None
        self.lo = self.hi = None
        self.log = False
        if isinstance(entry, dict):
            if "choices" in entry:
                self._choices(entry["choices"])
            else:
                self._range(entry.get("lo"), entry.get("hi"), entry.get("scale", "lin"))
        elif isinstance(entry, list) and len(entry) in (2, 3) and all(_num(v) for v in entry[:2]) \
                and (len(entry) == 2 or isinstance(entry[2], str)):
            self._range(entry[0], entry[1], entry[2] if len(entry) == 3 else "lin")   # 'LOG' is refused there
        elif isinstance(entry, list):
            self._choices(entry)
        else:
            raise UsageError(f"space.{pid}: [lo, hi], [lo, hi, \"log\"], a list of choices, "
                             "{\"lo\",\"hi\",\"scale\"} or {\"choices\": [...]}")

    def _range(self, lo, hi, scale):
        if not (_num(lo) and _num(hi)) or not lo < hi:
            raise UsageError(f"space.{self.id}: lo < hi, both numbers (got {lo!r}, {hi!r})")
        if scale not in ("lin", "log"):
            raise UsageError(f"space.{self.id}: scale is \"lin\" or \"log\"")
        if scale == "log" and lo <= 0:
            raise UsageError(f"space.{self.id}: a log range needs lo > 0")
        self.lo, self.hi, self.log = float(lo), float(hi), scale == "log"

    def _choices(self, choices):
        if not isinstance(choices, list) or len(choices) < 2 \
                or not all(isinstance(c, (str, int, float)) and not isinstance(c, bool) for c in choices):
            raise UsageError(f"space.{self.id}: at least two choices (texts or numbers)")
        if len({str(c).strip().lower() for c in choices}) != len(choices):
            raise UsageError(f"space.{self.id}: a choice is listed twice")
        self.choices = list(choices)

    @property
    def discrete(self):
        return self.choices is not None

    def value(self, x):
        """Coordinate (0..1, or a choice index) -> what param.set gets."""
        if self.discrete:
            return self.choices[int(min(max(round(x), 0), len(self.choices) - 1))]
        u = min(max(float(x), 0.0), 1.0)
        return self.lo * (self.hi / self.lo) ** u if self.log else self.lo + u * (self.hi - self.lo)

    def coord(self, info):
        """param.get reply -> coordinate (start point), and whether it lay outside the space."""
        if self.discrete:
            texts = [str(info.get("text", "")).strip().lower()]
            names, v = info.get("choices"), info.get("value")
            if isinstance(names, list) and _num(v) and 0 <= v < len(names):
                texts.append(str(names[int(round(v))]).strip().lower())   # by the reply's index
            for i, c in enumerate(self.choices):
                for text in texts:
                    if str(c).strip().lower() == text:
                        return float(i), False
                    try:   # a number choice (FILTER SLOPE 24) against the text "24" / "24.0"
                        if _num(c) and float(text) == float(c):
                            return float(i), False
                    except ValueError:
                        pass
            return 0.0, True
        v = info.get("value")
        if not _num(v):
            return 0.5, True
        outside = not (self.lo <= v <= self.hi)
        v = min(max(float(v), self.lo), self.hi)
        u = math.log(v / self.lo) / math.log(self.hi / self.lo) if self.log else (v - self.lo) / (self.hi - self.lo)
        return u, outside

    def describe(self):
        if self.discrete:
            return " | ".join(str(c) for c in self.choices)
        return f"{_fmt(self.lo)} .. {_fmt(self.hi)}" + (" (log)" if self.log else "")


def _num(v):
    return isinstance(v, (int, float)) and not isinstance(v, bool) and math.isfinite(v)


def _fmt(v):
    if isinstance(v, str):
        return v
    if isinstance(v, float):
        return f"{v:.4g}"
    return str(v)


def search_coords(space):
    """The searched parameters of a space; a knob that changes the voice count is refused."""
    coords = []
    for pid, entry in space.items():
        base = pid[1:] if pid.startswith("b") and pid[1:2].islower() else pid
        if pid in DENIED_IDS or base in DENIED_IDS or pid.endswith(DENIED_SUFFIXES):
            raise UsageError(f"space.{pid}: changes the voice count - the matcher never moves it")
        coords.append(Coord(pid, entry))
    return coords


def check_weights(weights):
    if not isinstance(weights, dict) or not all(_num(v) and v >= 0 for v in weights.values()):
        raise UsageError("weights: {part: number >= 0}")
    allowed = set().union(*(features.DEFAULT_WEIGHTS[m] for m in features.MODES))
    bad = sorted(set(weights) - allowed)
    if bad:
        raise UsageError(f"weights: unknown part(s) {', '.join(bad)} - parts: {', '.join(sorted(allowed))}")


def load_spec(path_or_dict):
    if isinstance(path_or_dict, dict):
        spec = path_or_dict
    else:
        try:
            with open(path_or_dict, encoding="utf-8-sig") as f:
                spec = json.load(f)
        except OSError as e:
            raise UsageError(f"cannot read {path_or_dict}: {e.strerror or e}") from None
        except ValueError as e:
            raise UsageError(f"{path_or_dict}: not JSON ({e})") from None
    if not isinstance(spec, dict):
        raise UsageError("run.json must be an object")
    unknown = sorted(set(spec) - SPEC_KEYS)
    if unknown:
        raise UsageError(f"run.json: unknown key(s) {', '.join(unknown)} - known: {', '.join(sorted(SPEC_KEYS))}")
    space = spec.get("space")
    if not isinstance(space, dict) or not space:
        raise UsageError("run.json needs \"space\": {param id: [lo, hi] or [choice, ...]}")
    if len(space) > MAX_PARAMS:
        raise UsageError(f"space names {len(space)} parameters - search a small subset (at most {MAX_PARAMS})")
    coords = search_coords(space)
    mode = spec.get("mode", "note")
    if mode not in features.MODES:
        raise UsageError(f"mode is one of {', '.join(features.MODES)}")
    weights = spec.get("weights", {})
    check_weights(weights)
    start = spec.get("start", {})
    if not isinstance(start, dict):
        raise UsageError("start must be an object")
    bad = sorted(set(start) - {"reset", "preset", "modules", "params", "pattern"})
    if bad:
        raise UsageError(f"start: unknown key(s) {', '.join(bad)} - reset, preset, modules, params, pattern")
    if not isinstance(start.get("reset", True), bool):
        raise UsageError("start.reset is true or false")
    if start.get("preset") is not None and not (isinstance(start["preset"], str) and start["preset"].strip()):
        raise UsageError("start.preset is a preset name")
    for key in ("modules", "params"):
        if start.get(key) is not None and not isinstance(start[key], dict):
            raise UsageError(f"start.{key} is an object: {{id: value}}")
    pats = start.get("pattern")
    if pats is not None and not (isinstance(pats, dict) or (isinstance(pats, list) and all(isinstance(x, dict) for x in pats))):
        raise UsageError("start.pattern is one pattern.set object {lane, attrs} or a list of them")
    overlap = sorted(set(start.get("params", {}) or {}) & set(space))
    if overlap:
        raise UsageError(f"start.params fixes {', '.join(overlap)}, which the space searches - drop one")
    restarts = spec.get("restarts")
    if restarts is not None and not (isinstance(restarts, int) and not isinstance(restarts, bool) and 0 <= restarts <= 20):
        raise UsageError("restarts is a whole number 0..20")
    for key in ("plateau", "popsize", "seed", "budget"):
        v = spec.get(key)
        if v is not None and not (isinstance(v, int) and not isinstance(v, bool) and v >= 1):
            raise UsageError(f"{key} is a whole number >= 1")
    sigma = spec.get("sigma", DEFAULT_SIGMA)
    if not (_num(sigma) and 0 < sigma <= 1):
        raise UsageError("sigma is a number in (0, 1]")
    align = spec.get("align", "circular" if mode == "figure" else "none")
    if align not in ("none", "circular"):
        raise UsageError("align is \"none\" or \"circular\"")
    segments = spec.get("segments")
    if segments is not None and not (isinstance(segments, list) and all(_num(t) and t >= 0 for t in segments)):
        raise UsageError("segments: a list of start times in seconds")
    target = spec.get("target")
    if target is not None and not isinstance(target, dict):
        raise UsageError("target: {param id: value}")
    hold = spec.get("hold")
    if hold is not None and not (isinstance(hold, list) and len(hold) == 2 and all(_num(t) for t in hold)
                                 and 0 <= hold[0] < hold[1]):
        raise UsageError("hold: [start, end] in seconds, 0 <= start < end (note mode)")
    stimulus_events(spec.get("stimulus", {}), 1.0, check_only=True)
    check_mode_stimulus(mode, spec.get("stimulus", {}), hold)
    extra = sorted(set(target or {}) - set(space))
    return {"target_extra": extra, "raw": spec, "coords": coords, "mode": mode, "weights": weights, "start": start,
            "sigma": float(sigma), "align": align, "segments": segments, "target": target,
            "plateau": spec.get("plateau", DEFAULT_PLATEAU), "popsize": spec.get("popsize"),
            "restarts": spec.get("restarts", DEFAULT_RESTARTS),
            "seed": spec.get("seed", 1), "budget": spec.get("budget"),
            "stimulus": spec.get("stimulus", {}), "hold": hold}


def check_mode_stimulus(mode, stim, hold=None):
    """Note mode matches one played note: the stimulus must play it. hold is note mode only."""
    if mode == "note" and isinstance(stim, dict) and not any(k in stim for k in ("note", "notes", "events")):
        raise UsageError("note mode needs stimulus.note (or notes / events): the note to match")
    if mode != "note" and hold is not None:
        raise UsageError("hold is for note mode (figure mode takes the hold ends from the stimulus' "
                         "note-offs, else the next segment)")


def apply_mode(run, mode):
    """--mode overrides run.json's mode; align follows it unless run.json sets align."""
    run["mode"] = mode
    if "align" not in run["raw"]:
        run["align"] = "circular" if mode == "figure" else "none"
    check_mode_stimulus(mode, run["stimulus"], run.get("hold"))


def _note(v, where):
    if isinstance(v, int) and not isinstance(v, bool) and 0 <= v <= 127:
        return v
    if isinstance(v, str):
        try:
            return jass_play.parse_note(v.strip())
        except ValueError as e:
            raise UsageError(f"{where}: {e}") from None
    raise UsageError(f"{where}: a note name (C3, F#2) or a MIDI number 0..127")


def stimulus_events(stim, seconds, check_only=False):
    """render events from run.json "stimulus": note + length, notes [{at, note, len, velocity}],
    or events (render's own form)."""
    if not isinstance(stim, dict):
        raise UsageError("stimulus must be an object")
    bad = sorted(set(stim) - {"note", "length", "velocity", "notes", "events", "seconds", "bpm"})
    if bad:
        raise UsageError(f"stimulus: unknown key(s) {', '.join(bad)} - note, length, velocity, notes, events, seconds, bpm")
    given = [k for k in ("note", "notes", "events") if k in stim]
    if len(given) > 1:
        raise UsageError("stimulus: one of note / notes / events")
    if "seconds" in stim and not (_num(stim["seconds"]) and 0 < stim["seconds"] <= MAX_SECONDS):
        raise UsageError(f"stimulus.seconds: 0 < s <= {MAX_SECONDS}")
    if "bpm" in stim and not (_num(stim["bpm"]) and 40 <= stim["bpm"] <= 250):
        raise UsageError("stimulus.bpm: 40..250 (syncTempo)")
    vel_default = stim.get("velocity", 100)
    if not (isinstance(vel_default, int) and 1 <= vel_default <= 127):
        raise UsageError("stimulus.velocity: 1..127")
    events = []
    if "note" in stim:
        n = _note(stim["note"], "stimulus.note")
        length = stim.get("length")
        if length is not None and not (_num(length) and length > 0):
            raise UsageError("stimulus.length: seconds > 0")
        events.append({"at": 0.0, "note": n, "velocity": vel_default})
        if length is not None and length < seconds:
            events.append({"at": float(length), "note": n, "off": True})
    elif "notes" in stim:
        if not isinstance(stim["notes"], list) or not stim["notes"]:
            raise UsageError("stimulus.notes: a non-empty list of {at, note, len, velocity?}")
        for i, nt in enumerate(stim["notes"]):
            if not isinstance(nt, dict) or not _num(nt.get("at")) or nt["at"] < 0 or not _num(nt.get("len")) or nt["len"] <= 0:
                raise UsageError(f"stimulus.notes[{i}]: {{at >= 0, note, len > 0, velocity?}}")
            n = _note(nt.get("note"), f"stimulus.notes[{i}].note")
            v = nt.get("velocity", vel_default)
            if not (isinstance(v, int) and 1 <= v <= 127):
                raise UsageError(f"stimulus.notes[{i}].velocity: 1..127")
            if nt["at"] < seconds:
                events.append({"at": float(nt["at"]), "note": n, "velocity": v})
                if nt["at"] + nt["len"] < seconds:
                    events.append({"at": float(nt["at"] + nt["len"]), "note": n, "off": True})
    elif "events" in stim:
        if not isinstance(stim["events"], list):
            raise UsageError("stimulus.events: render's event list")
        events = [e for e in stim["events"] if not isinstance(e, dict) or not _num(e.get("at")) or e["at"] < seconds]
    elif not check_only:
        pass   # no notes: the render plays whatever runs (a PERC beat, a latched figure)
    events.sort(key=lambda e: (e["at"], 0 if e.get("off") else 1) if isinstance(e, dict) and _num(e.get("at")) else (0, 0))
    return events


def note_times(stim, seconds):
    """Note-on times of the stimulus (the segment fallback in figure mode)."""
    return sorted({e["at"] for e in stimulus_events(stim, seconds) if isinstance(e, dict) and not e.get("off")})


def stimulus_notes(stim, seconds):
    """[(on, off or None)] of the stimulus: each note-on paired with its note's next note-off."""
    out, sounding = [], {}
    for e in stimulus_events(stim, seconds):
        if not isinstance(e, dict) or not _num(e.get("at")) or not isinstance(e.get("note"), int):
            continue
        if e.get("off"):
            if sounding.get(e["note"]):
                i = sounding[e["note"]].pop(0)
                out[i] = (out[i][0], float(e["at"]))
        else:
            sounding.setdefault(e["note"], []).append(len(out))
            out.append((float(e["at"]), None))
    return out


def stimulus_note_windows(starts, stim, seconds, hold=None):
    """The note windows [(start, hold end)] for the stage-2 parts, identical for reference and
    candidate: run.json "hold" (note mode) wins; else each start's hold end is the stimulus'
    note-off of the note(s) starting there (within NOTE_MATCH_S), else the next start, else the clip
    end - never past the next start."""
    if hold is not None:
        if hold[0] >= seconds:
            raise UsageError(f"hold starts at {hold[0]} s, after the clip's end ({seconds:.3f} s)")
        return [(float(hold[0]), float(min(hold[1], seconds)))]
    notes = stimulus_notes(stim, seconds)
    starts = sorted(set(float(t) for t in starts if 0 <= t < seconds)) or [0.0]
    out = []
    for i, t0 in enumerate(starts):
        nxt = starts[i + 1] if i + 1 < len(starts) else float(seconds)
        offs = [off for on, off in notes if abs(on - t0) <= NOTE_MATCH_S and (off is None or off > t0)]
        t1 = max((nxt if off is None else off) for off in offs) if offs else nxt
        out.append((t0, float(min(t1, nxt))))
    return out


# ---- the channel ---------------------------------------------------------------------------

class Engine:
    """The loop's only interface to JASS: one connection, every reply checked."""

    def __init__(self, channel):
        self.ch = channel

    def call(self, cmd, args=None):
        try:
            reply = self.ch.call(cmd, args or {})
        except (OSError, ValueError, ConnectionError) as e:
            raise ChannelError(f"{cmd}: {e}") from None
        if not reply.get("ok"):
            err = str(reply.get("error", reply))
            if err.startswith("busy"):
                raise ChannelError(BUSY_HINT)
            raise ChannelError(f"{cmd}: {err}")
        return reply.get("result") or {}

    def close(self):
        try:
            self.ch.close()
        except Exception:   # noqa: BLE001 - closing a half-used socket
            pass


def connect_factory(port):
    def connect():
        p = port or jass_ctl.config_port()
        if not p:
            raise UsageError("no port: pass --port N or create %AppData%\\JASS\\control.json")
        try:
            return jass_ctl.Channel(p)
        except OSError as e:
            raise ChannelError(f"cannot connect to 127.0.0.1:{p} - is JASS running with control.json? ({e})") from None
    return connect


def begin_session(eng, owner):
    """session.begin; owner.started_session is True from before the call when no session ran, so
    a Ctrl+C during it still counts as ours (ending a session that never started is harmless)."""
    status = eng.call("session.status")
    if status.get("active"):
        owner.started_session = False
        eng.call("session.begin")
        return
    owner.started_session = True
    eng.call("session.begin")


def presets_dir():
    return os.path.join(os.environ.get("APPDATA", ""), "JASS", "Presets")


def preset_has_layer_b(name):
    """True when the preset file (JSON) carries a "LayerB" object (a two-layer preset), False when
    it does not, None when the file cannot be read."""
    try:
        with open(os.path.join(presets_dir(), name + ".jass"), encoding="utf-8-sig") as f:
            data = json.load(f)
    except (OSError, ValueError):
        return None
    return isinstance(data, dict) and isinstance(data.get("LayerB"), dict)


def apply_start(eng, run, notes=None):
    """The start: reset, preset (+ LAYERS pin), modules, fixed params, patterns. Returns the ids
    pinned after the preset load; reasons go to notes."""
    start, stim = run["start"], run["stimulus"]
    pinned = []
    if start.get("reset", True):
        eng.call("app.reset")
    if start.get("preset"):
        res = eng.call("preset.load", {"name": start["preset"]})
        if res and res.get("pending"):
            eng.call("sampler.wait", {"timeout_ms": 60000})
        # a single-layer preset load keeps the live LAYERS (an A LVL fader at 0 made a baseline
        # silent): pin them before render 1 unless run.json fixes or searches the id. A two-layer
        # preset brings its own LAYERS: never pinned.
        two_layer = preset_has_layer_b(start["preset"])
        if two_layer is None and notes is not None:
            notes.append(f"start.preset: the file of '{start['preset']}' could not be read in {presets_dir()} - "
                         "LAYERS pinned as for a single-layer preset")
        if two_layer and notes is not None:
            notes.append(f"start.preset: '{start['preset']}' is a two-layer preset - LAYERS loaded as saved, not pinned")
        taken = set(start.get("params") or {}) | {c.id for c in run.get("coords", [])}
        for pid, v in LAYER_PINS:
            if not two_layer and pid not in taken:
                eng.call("param.set", {"id": pid, "value": v})
                pinned.append(pid)
    for mod, on in (start.get("modules") or {}).items():
        eng.call("module.enable", {"id": mod, "on": on})
    params = dict(start.get("params") or {})
    if "bpm" in stim:
        params.setdefault("syncTempo", stim["bpm"])
    for pid, v in params.items():
        eng.call("param.set", {"id": pid, "value": v})
    pats = start.get("pattern")
    for pat in ([pats] if isinstance(pats, dict) else (pats or [])):
        eng.call("pattern.set", pat)
    return pinned


# Output modes in which every generator PAN and OSC WIDTH does nothing (the rack greys them there).
PAN_DEAD_MODES = ("Mono", "Pseudo-Stereo")
PAN_RE = re.compile(r"^(?!b?layer[AB]Pan$)b?[A-Za-z0-9]*Pan[LR]?$")   # LAYERS balance acts in every mode
DUAL_RE = re.compile(r"^(b?)osc([123])(Dual|Width)$")


def space_notes(eng, coords):
    """Searched knobs that cannot be heard where the run starts - the search would spend budget on
    a flat dimension. Read at the start (after apply_start); information only, never refused."""
    ids = {c.id: c for c in coords}
    out = []
    stereo = sorted(pid for pid in ids if PAN_RE.match(pid) or (DUAL_RE.match(pid) and pid.endswith("Width")))
    if stereo and "outputMode" not in ids:
        mode = str(eng.call("param.get", {"id": "outputMode"}).get("text", ""))
        if mode in PAN_DEAD_MODES:
            out.append(f"{', '.join(stereo)}: MODE is {mode} (STEREO), where generator PAN and OSC WIDTH do "
                       "nothing - set start.params.outputMode to Stereo-Pan")
    done = set()
    for pid in ids:
        m = DUAL_RE.match(pid)
        if not m or (m.group(1), m.group(2)) in done:
            continue
        pre, n = m.group(1), m.group(2)
        done.add((pre, n))
        dual, width = f"{pre}osc{n}Dual", f"{pre}osc{n}Width"
        if width in ids and dual not in ids and (eng.call("param.get", {"id": dual}).get("value") or 0) == 0:
            out.append(f"{width} is searched while {dual} stays 0 - WIDTH only spreads the DUAL pair; "
                       f"search {dual} too or fix it above 0 in start.params (unless a MOD MATRIX routing drives DUAL)")
    return out


# ---- the loop ------------------------------------------------------------------------------

class Run:
    def __init__(self, run, ref_path, window, out, budget, seed, save=None, end_session=False):
        self.run, self.ref_path, self.window, self.out = run, ref_path, window, out
        self.budget, self.seed, self.save, self.end_session = budget, seed, save, end_session
        self.coords = run["coords"]
        self.mode = run["mode"]
        self.renders = 0
        self.history = []        # one row per render
        self.curve = []          # one row per generation
        self.best = None         # (score, x, values, parts)
        self.start_row = None
        self.stop_reason = None
        self.started_session = False
        self.t0 = time.time()
        self.notes = ["target names parameters outside the space (fixed by --make-ref only): "
                      + ", ".join(run["target_extra"])] if run.get("target_extra") else []
        self.lag = 0
        self.best_signal = None
        self.best_info = {}
        self.best_as_loaded = False
        self.outside = False

    # one candidate
    def evaluate(self, eng, x, as_loaded=False):
        """as_loaded: render the start as it is loaded, without param.set (render 1)."""
        if self.renders >= self.budget:
            raise _Budget()
        values = {}
        if as_loaded:
            values = dict(self.start_values)
        else:
            for c, xi in zip(self.coords, x):
                res = eng.call("param.set", {"id": c.id, "value": c.value(xi)})
                values[c.id] = res.get("text") if c.discrete else res.get("value", c.value(xi))
        path = os.path.join(self.out, "renders", "candidate.wav")
        t = time.time()
        res = eng.call("render", {"seconds": self.seconds, "path": path, "overwrite": True,
                                  "events": self.events})
        self.renders += 1
        sr, audio = features.load_wav(path)
        if sr != self.sr:
            audio = features.resample(audio, sr, self.sr)
        cand = features.Signal(features.fit_audio(audio, len(self.ref.x)), self.sr)
        lag = 0
        if self.run["align"] == "circular":
            lag = features.circular_lag(self.ref, cand)
            cand = cand.shifted(lag)
        info = {}
        score, parts = features.compare(self.ref, cand, self.mode, self.run["weights"], self.segments,
                                        notes=self.windows, info=info)
        row = {"render": self.renders, "score": score, "parts": parts, "values": values,
               "renderMs": res.get("renderMs"), "wallS": time.time() - t, "lagS": lag / self.sr}
        self.history.append(row)
        if self.best is None or score < self.best[0]:
            self.best = (score, list(x)[:len(self.coords)], values, parts)
            self.best_as_loaded = as_loaded
            self.best_signal = cand
            self.best_info = info
            self.lag = lag
            shutil.copyfile(path, os.path.join(self.out, "best.wav"))
            if self.run["align"] == "circular":   # what was scored: the render rotated onto the reference
                features.write_wav(os.path.join(self.out, "best-aligned.wav"), self.sr, cand.x / cand.gain)
        return score

    def execute(self, connect):
        os.makedirs(os.path.join(self.out, "renders"), exist_ok=True)
        eng = None
        code = None
        try:
            eng = Engine(connect())
            info = eng.call("app.info")
            self.sr = int(info.get("sampleRate") or 48000)
            try:   # a reference that cannot be read, a window outside it, a clip too short: usage errors
                ref_sr, ref_audio = features.load_wav(self.ref_path)
                clip = features.clip(ref_audio, ref_sr, self.window)
                if ref_sr != self.sr:
                    clip = features.resample(clip, ref_sr, self.sr)
            except features.FeatureError as e:
                raise UsageError(str(e)) from None
            self.seconds = float(self.run["stimulus"].get("seconds", len(clip) / self.sr))
            if not 0 < self.seconds <= MAX_SECONDS:
                raise UsageError(f"the clip is {self.seconds:.2f} s - render takes 0 < s <= {MAX_SECONDS}")
            n = int(round(self.seconds * self.sr))
            clip = features.fit_audio(clip, n)
            self.ref = features.Signal(clip, self.sr)
            if self.ref.silent:
                raise UsageError("the reference clip is silent")
            features.write_wav(os.path.join(self.out, "reference-clip.wav"), self.sr, self.ref.x / self.ref.gain)
            self.events = stimulus_events(self.run["stimulus"], self.seconds)
            self.segments = self._segments()
            self.windows = self._note_windows()
            if self.save:   # a taken name would fail only after the whole run
                taken = {str(n).lower() for n in eng.call("preset.list").get("presets", [])}
                if self.save.strip().lower() in taken:
                    raise UsageError(f"preset '{self.save}' exists - --save never overwrites; pick another name")
            begin_session(eng, self)
            pinned = apply_start(eng, self.run, self.notes)
            if pinned:
                self.notes.append("start.preset: LAYERS pinned after the load (" + ", ".join(
                    f"{pid} {_fmt(v)}" for pid, v in LAYER_PINS if pid in pinned)
                    + ") - a preset load keeps the live LAYERS settings; fix or search the id in run.json to keep it")
            focus = eng.call("app.info").get("layerFocus", 0)
            if focus not in (0, None):
                note = (f"layer focus is {'B' if focus == 1 else 'A+B'}, not A: changes to layer A's knobs may be "
                        "inaudible and a saved preset carries layer B too")
                self.notes.append(note)
                print(f"jass_match: note - {note}", file=sys.stderr)
            x0, self.start_values = [], {}
            for c in self.coords:
                infop = eng.call("param.get", {"id": c.id})
                if c.discrete and infop.get("kind") not in (None, "choice", "bool"):
                    self.notes.append(f"{c.id} is a {infop.get('kind')} parameter searched as choices")
                if not c.discrete and infop.get("kind") in ("choice", "bool"):
                    raise UsageError(f"space.{c.id}: a {infop.get('kind')} parameter - give its choices as a list, not [lo, hi]")
                xi, outside = c.coord(infop)
                self.outside = self.outside or outside
                if outside:
                    self.notes.append(f"start value of {c.id} ({infop.get('text')}) lies outside the space; "
                                      f"the search starts at {_fmt(c.value(xi))}")
                x0.append(xi)
                self.start_values[c.id] = infop.get("text") if c.discrete else infop.get("value")
            for note in space_notes(eng, self.coords):
                self.notes.append(note)
                print(f"jass_match: note - {note}", file=sys.stderr)
            self.search(eng, x0)
        except KeyboardInterrupt:
            self.stop_reason = self.stop_reason or "interrupted (Ctrl+C)"
            if eng is not None:   # a reply may be in flight on that connection: the cleanup reconnects
                eng.close()
            eng = None
        except UsageError as e:
            self.stop_reason = f"error: {e}"
            code = 2
        except (ChannelError, features.FeatureError, OSError) as e:
            self.stop_reason = f"error: {e}"
            if eng is not None:   # the connection may hold a stale reply: the cleanup reconnects
                eng.close()
            eng = None
        finally:
            self.finish(eng, connect)
        if code is not None:
            return code
        return 1 if (self.stop_reason or "").startswith("error") else 0

    def _note_windows(self):
        """Note windows for the stage-2 parts: note mode starts at 0 (or run.json segments), figure
        mode at each segment; hold ends from the stimulus (or run.json hold)."""
        if self.mode == "note":
            starts = list(self.run["segments"]) if self.run["segments"] else [0.0]
        else:
            starts = list(self.segments)
        return stimulus_note_windows(starts, self.run["stimulus"], self.seconds, self.run.get("hold"))

    def _segments(self):
        if self.mode != "figure":   # note mode: where the envelope weighs the attack
            if self.run["segments"]:
                self.segment_source = "run.json segments"
                return list(self.run["segments"])
            found = features.ref_onsets(self.ref)
            self.segment_source = "reference onsets" if found else "t = 0"
            return found[:1] or [0.0]
        if self.run["segments"]:
            self.segment_source = "run.json segments"
            return list(self.run["segments"])
        found = features.ref_onsets(self.ref)
        if len(found) >= 2:
            self.segment_source = "reference onsets (jass_measure detector)"
            return found
        times = note_times(self.run["stimulus"], self.seconds)
        if len(times) >= 2:
            self.segment_source = "stimulus note times (the detector found < 2 onsets)"
            return times
        self.segment_source = "one segment (no onsets found, no note list)"
        return [0.0]

    def search(self, eng, x0):
        try:
            # Render 1 is the start as loaded (the hand-made preset of a --budget 1 baseline); a start
            # value outside the space is set to its clamped coordinate first.
            start_score = self.evaluate(eng, x0, as_loaded=not self.outside)
            self.start_row = self.history[-1]
            self.curve.append({"generation": 0, "renders": self.renders, "genBest": start_score,
                               "best": start_score, "sigma": None, "elapsedS": time.time() - self.t0})
            if all(c.discrete for c in self.coords):
                combos = list(itertools.product(*(range(len(c.choices)) for c in self.coords)))
                if len(combos) <= self.budget:
                    self.enumerate(eng, combos, x0)
                    return
            self.cmaes(eng, x0)
        except _Budget:
            k = max(0, len(getattr(self, "popsizes", [])) - 1)   # restarts begun before the budget ran out
            self.stop_reason = f"budget ({self.budget} renders)" + (f", {k} restart(s) before" if k else "")

    def enumerate(self, eng, combos, x0):
        self.method = f"every combination ({len(combos)})"
        gen_best = math.inf
        for combo in combos:
            if list(map(float, combo)) == list(map(float, x0)):
                continue   # the start point, already rendered
            gen_best = min(gen_best, self.evaluate(eng, list(combo)))
        self.curve.append({"generation": 1, "renders": self.renders, "genBest": gen_best,
                           "best": self.best[0], "sigma": None, "elapsedS": time.time() - self.t0})
        self.stop_reason = "all combinations tried"

    def cmaes(self, eng, x0):
        if cma is None:
            raise ChannelError("the cma package is missing: python -m pip install cma")
        lower, upper, stds, ints = [], [], [], []
        for i, c in enumerate(self.coords):
            if c.discrete:
                lower.append(-0.49)
                upper.append(len(c.choices) - 0.51)
                stds.append(max(1.0, len(c.choices) / 2.0) / self.run["sigma"] * DEFAULT_SIGMA)
                ints.append(i)
            else:
                lower.append(0.0)
                upper.append(1.0)
                stds.append(1.0)
        if len(x0) == 1:   # cma is fragile in one dimension: a dummy coordinate the evaluation ignores
            x0 = list(x0) + [0.5]
            lower.append(0.0)
            upper.append(1.0)
            stds.append(1.0)
        base = {"bounds": [lower, upper], "CMA_stds": stds, "verbose": -9, "tolfun": 1e-9, "tolx": 1e-6}
        if ints:
            base["integer_variables"] = ints
        restarts = self.run["restarts"]
        self.method = "CMA-ES" + (" (integer coordinates for the choices)" if ints else "") \
            + (f", up to {restarts} restarts (IPOP: random start, population doubled)" if restarts else "")
        rng = np.random.default_rng(self.seed)
        popsize = self.run["popsize"] or max(8, 2 * len(lower) + 4)   # above cma's 4 + 3 ln n: these spaces are rugged
        gen = 0
        self.restarts_done = 0
        self.popsizes = []
        with warnings.catch_warnings():
            warnings.simplefilter("ignore")
            for k in range(restarts + 1):
                opts = dict(base, seed=self.seed + k, maxfevals=max(1, self.budget - self.renders))
                opts["popsize"] = popsize
                start = list(x0) if k == 0 else [float(rng.uniform(lo, hi)) for lo, hi in zip(lower, upper)]
                es = cma.CMAEvolutionStrategy(start, self.run["sigma"], opts)
                self.popsizes.append(es.popsize)
                popsize = 2 * es.popsize   # the next restart's population
                stale, last_best = 0, self.best[0]
                why = None
                while not es.stop():
                    xs = es.ask()
                    scores = []
                    for x in xs:
                        try:
                            scores.append(self.evaluate(eng, list(x)))
                        except _Budget:
                            self._gen_row(gen + 1, scores, es)
                            raise
                    es.tell(xs, scores)
                    gen += 1
                    self._gen_row(gen, scores, es)
                    if self.best[0] < last_best - PLATEAU_REL * max(abs(last_best), 1e-9):
                        stale, last_best = 0, self.best[0]
                    else:
                        stale += 1
                    if stale >= self.run["plateau"]:
                        why = f"plateau ({self.run['plateau']} generations without gain)"
                        break
                stop = es.stop()
                if why is None:
                    if "maxfevals" in stop:
                        raise _Budget()
                    why = "CMA-ES converged (" + ", ".join(stop) + ")"
                self.restarts_done = k
                self.stop_reason = why + (f" after {k} restart(s)" if k else "")
                if self.budget - self.renders < 2:
                    return   # no room for another restart: the real reason stays

    def _gen_row(self, gen, scores, es):
        if scores:
            self.curve.append({"generation": gen, "renders": self.renders, "genBest": min(scores),
                               "best": self.best[0], "sigma": float(es.sigma), "elapsedS": time.time() - self.t0})

    def finish(self, eng, connect):
        """Best patch loaded, optional save / session end, report - whatever happened before."""
        self.cleanup = []
        try:
            if self.best is not None:
                if eng is None:
                    eng = reconnect(connect)
                if self.best_as_loaded:
                    self.cleanup.append("the start was best: left as loaded")
                else:
                    for c, xi in zip(self.coords, self.best[1]):
                        eng.call("param.set", {"id": c.id, "value": c.value(xi)})
                    self.cleanup.append("best patch set (left loaded)")
                if self.save:
                    res = eng.call("preset.save", {"name": self.save})
                    self.cleanup.append(f"saved as preset '{self.save}' ({res.get('file')})")
            if self.end_session and self.started_session:
                if eng is None:
                    eng = reconnect(connect)
                eng.call("session.end")
                self.cleanup.append("session ended (the player's sound is back)")
            elif self.started_session:
                self.cleanup.append("session left open: session.end restores the player's sound")
        except KeyboardInterrupt:
            self.cleanup.append("cleanup interrupted (Ctrl+C) - check the session with session.status")
        except (ChannelError, UsageError, OSError) as e:
            self.cleanup.append(f"cleanup failed: {e}")
        finally:
            write_report(self)


class _Budget(Exception):
    pass


def reconnect(connect, tries=30, pause=0.5):
    """A fresh connection after Ctrl+C: JASS may still finish the interrupted render (and answer
    "busy" meanwhile), so try for a while."""
    last = None
    for _ in range(tries):
        try:
            eng = Engine(connect())
            eng.call("app.info")
            return eng
        except ChannelError as e:
            last = e
            time.sleep(pause)
    raise last


# ---- report --------------------------------------------------------------------------------

def write_report(r):
    os.makedirs(r.out, exist_ok=True)
    wall = time.time() - r.t0
    with open(os.path.join(r.out, "curve.csv"), "w", encoding="utf-8", newline="") as f:
        f.write("generation,renders,gen_best,best,sigma,elapsed_s\n")
        for c in r.curve:
            f.write(f"{c['generation']},{c['renders']},{c['genBest']:.6g},{c['best']:.6g},"
                    f"{'' if c['sigma'] is None else format(c['sigma'], '.4g')},{c['elapsedS']:.2f}\n")
    best = None
    if r.best is not None:
        best = {"score": r.best[0], "stage1": None if r.best[3].get("silent") else
                features.stage1_score(r.best[3], r.mode, r.run["weights"]),
                "parts": r.best[3], "values": r.best[2],
                "coordinates": [float(v) for v in r.best[1]]}
    with open(os.path.join(r.out, "best.json"), "w", encoding="utf-8") as f:
        json.dump({"reference": r.ref_path, "window": r.window, "mode": r.mode,
                   "renders": r.renders, "stop": r.stop_reason, "best": best,
                   "start": r.start_row and {"score": r.start_row["score"], "values": r.start_row["values"]}},
                  f, indent=2, ensure_ascii=False, default=float)

    L = []
    name = os.path.basename(os.path.normpath(r.out))
    L.append(f"# Match run {name}")
    L.append("")
    L.append(f"- **Reference:** `{r.ref_path}`" + (f", window {r.window[0]} .. {r.window[1]} s" if r.window else ", whole file"))
    L.append(f"- **Mode:** {r.mode}" + (f"; segments from {getattr(r, 'segment_source', '-')}"
                                        f" ({len(getattr(r, 'segments', None) or [])})" if r.mode == "figure" else ""))
    L.append(f"- **Stimulus:** `{json.dumps(r.run['stimulus'], ensure_ascii=False)}`, rendered "
             f"{getattr(r, 'seconds', 0):.3f} s at {getattr(r, 'sr', 0)} Hz")
    st = r.run["start"]
    L.append(f"- **Start:** {'INIT (app.reset)' if st.get('reset', True) else 'the loaded sound'}"
             + (f", preset '{st['preset']}'" if st.get("preset") else "")
             + (f", modules {json.dumps(st['modules'])}" if st.get("modules") else "")
             + (f", fixed {json.dumps(st['params'])}" if st.get("params") else "")
             + (", pattern set" if st.get("pattern") else ""))
    L.append(f"- **Search:** {getattr(r, 'method', '-')}, budget {r.budget} renders, seed {r.seed}")
    L.append("- **Metric:** stage 2 (stage-1 parts plus " + ", ".join(features.STAGE2_PARTS)
             + "; the stage-1 subtotal keeps totals comparable with runs before stage 2)")
    L.append(f"- **Stopped by:** {r.stop_reason or 'finished'}")
    L.append(f"- **Renders:** {r.renders}; wall time {wall:.1f} s")
    timed = [h for h in r.history if _num(h.get("renderMs"))]
    if timed:
        ms = sum(h["renderMs"] for h in timed) / len(timed)
        per = sum(h["wallS"] for h in r.history) / len(r.history)
        L.append(f"- **Speed:** render {ms:.0f} ms on average (JASS `renderMs`), {per:.2f} s per candidate "
                 f"incl. param.set + analysis -> about {int(900 / per) if per > 0 else 0} candidates in 15 min")
    for line in r.cleanup if hasattr(r, "cleanup") else []:
        L.append(f"- **After the run:** {line}")
    for line in r.notes:
        L.append(f"- **Note:** {line}")
    L.append("")
    L.append("## Parameters")
    L.append("")
    target = r.run.get("target") or {}
    head = "| Parameter | Space | Start | End |" + (" Target |" if target else "")
    L.append(head)
    L.append("|---|---|---|---|" + ("---|" if target else ""))
    for c in r.coords:
        s = r.start_values.get(c.id) if hasattr(r, "start_values") else None
        e = r.best[2].get(c.id) if r.best else None
        row = f"| `{c.id}` | {c.describe()} | {_fmt(s) if s is not None else '-'} | {_fmt(e) if e is not None else '-'} |"
        if target:
            row += f" {_fmt(target[c.id]) if c.id in target else '-'} |"
        L.append(row)
    L.append("")
    L.append("## Score (lower is better)")
    L.append("")
    if r.start_row and r.best:
        s1 = lambda parts: "-" if parts.get("silent") else format(   # noqa: E731
            features.stage1_score(parts, r.mode, r.run["weights"]), ".3f")
        L.append(f"Start {r.start_row['score']:.3f} (stage 1: {s1(r.start_row['parts'])}) -> best "
                 f"{r.best[0]:.3f} (stage 1: {s1(r.best[3])})"
                 + (f" (render {_best_render(r)})" if _best_render(r) else ""))
        L.append("")
        keys = [k for k in r.best[3] if k not in ("segments", "silent")]
        keys += [k for k in r.start_row["parts"] if k not in keys and k not in ("segments", "silent")]
        L.append("| Part | Weight | Start | Best |")
        L.append("|---|---|---|---|")
        w = dict(features.DEFAULT_WEIGHTS[r.mode])
        w.update(r.run["weights"])
        for k in keys:
            sv, bv = r.start_row["parts"].get(k), r.best[3].get(k)
            L.append(f"| {k} | {w.get(k, 0):g} | {'-' if sv is None else format(sv, '.3f')} | "
                     f"{'-' if bv is None else format(bv, '.3f')} |")
        if r.run["align"] == "circular":
            L.append("")
            L.append(f"The best render was rotated by {r.lag / getattr(r, 'sr', 1):.3f} s to line up with the "
                     "reference (align: circular - a looping figure that started at another step).")
    else:
        L.append("No candidate was scored.")
    L.append("")
    L.extend(_attack_motion_section(r))
    L.append("## Curve (per generation)")
    L.append("")
    L.append("| Generation | Renders | Generation best | Best so far |")
    L.append("|---|---|---|---|")
    rows = r.curve if len(r.curve) <= 40 else r.curve[:5] + [None] + r.curve[-30:]
    for c in rows:
        if c is None:
            L.append("| ... | | | |")
            continue
        L.append(f"| {c['generation']} | {c['renders']} | {c['genBest']:.3f} | {c['best']:.3f} |")
    L.append("")
    L.append("Full curve: `curve.csv`; best values: `best.json`; best render: `best.wav`; the reference "
             "as compared (window, rate, level-normalised in the metric): `reference-clip.wav`.")
    L.append("")
    L.append("## Maintainer A/B")
    L.append("")
    if r.run["align"] == "circular":
        L.append("- Verdict (by ear, best-aligned.wav - the scored render, rotated onto the reference - against "
                 "reference-clip.wav; best.wav is the render as it came): ")
    else:
        L.append("- Verdict (by ear, best.wav against reference-clip.wav): ")
    L.append("")
    with open(os.path.join(r.out, "report.md"), "w", encoding="utf-8") as f:
        f.write("\n".join(L))


def _attack_motion_section(r):
    """Report: centroids after the first note start, the strongest motion band of each signal,
    what the stage-2 parts skipped."""
    if getattr(r, "ref", None) is None or not getattr(r, "windows", None):
        return []
    L = ["## Attack and motion", ""]
    try:
        d = features.describe(r.ref, r.best_signal, r.windows, r.mode)
    except Exception as e:   # noqa: BLE001 - the report must be written whatever the analysis does
        return L + [f"Not available: {e}", ""]
    L.append(f"Note windows (start .. hold end, s): "
             + ", ".join(f"{a:.3f} .. {b:.3f}" for a, b in r.windows[:8]) + (" ..." if len(r.windows) > 8 else "")
             + (" (run.json hold)" if r.run.get("hold") else ""))
    L.append("")
    L.append(f"Spectral centroid after the first note start ({d['start']:.3f} s), Hz:")
    L.append("")
    L.append("| Window | Reference | Best |")
    L.append("|---|---|---|")
    for a, b, cr, cb in d["centroids"]:
        L.append(f"| {a * 1000:.0f}-{b * 1000:.0f} ms | {'-' if cr is None else format(cr, '.0f')} | "
                 f"{'-' if cb is None else format(cb, '.0f')} |")
    L.append("")
    fmt = lambda m: "none above {:g} dB".format(features.MOTION_REPORT_MIN_DB) if m is None else f"{m[0]}, {m[1]:.1f} dB"   # noqa: E731
    if d["motion"]:
        L.append(f"- **Strongest motion band** (held part of the note at {d['motion']['start']:.2f} s, RMS swing): "
                 f"reference {fmt(d['motion']['ref'])}; best {fmt(d['motion']['cand'])}")
    else:
        L.append("- **Strongest motion band:** not measured (see skipped)")
    skipped = list(dict.fromkeys((r.best_info or {}).get("skipped", []) + d["skipped"]))
    for line in skipped:
        L.append(f"- **Skipped:** {line}")
    L.append("")
    return L


def _best_render(r):
    for h in r.history:
        if r.best and h["score"] == r.best[0]:
            return h["render"]
    return None


# ---- make-ref ------------------------------------------------------------------------------

def make_ref(run, path, connect, end_session):
    if not run["target"]:
        raise UsageError("--make-ref needs run.json \"target\": {param id: value}")
    seconds = run["stimulus"].get("seconds")
    if seconds is None:
        raise UsageError("--make-ref needs stimulus.seconds")
    eng = Engine(connect())
    owner = type("Owner", (), {"started_session": False})()
    interrupted = False
    try:
        begin_session(eng, owner)
        apply_start(eng, run)
        for pid, v in run["target"].items():
            eng.call("param.set", {"id": pid, "value": v})
        res = eng.call("render", {"seconds": seconds, "path": os.path.abspath(path), "overwrite": True,
                                  "events": stimulus_events(run["stimulus"], seconds)})
    except KeyboardInterrupt:
        interrupted = True
        eng.close()
        raise
    finally:
        if end_session and owner.started_session:
            try:   # never mask the original error
                (reconnect(connect) if interrupted else eng).call("session.end")
            except (ChannelError, UsageError, KeyboardInterrupt) as e:
                print(f"jass_match: session.end failed ({e or 'Ctrl+C'}) - send it by hand", file=sys.stderr)
    return res


# ---- CLI -----------------------------------------------------------------------------------

def inside_repo(path):
    a, b = os.path.normcase(os.path.realpath(path)), os.path.normcase(os.path.realpath(REPO))
    return a == b or a.startswith(b + os.sep)


def default_out(spec_path):
    appdata = os.environ.get("APPDATA")
    if not appdata:
        raise UsageError("no APPDATA: pass --out DIR")
    stem = os.path.splitext(os.path.basename(spec_path))[0]
    base = os.path.join(appdata, "JASS", "Match", "runs", f"{stem}-{datetime.datetime.now():%Y%m%d-%H%M%S}")
    out, k = base, 1
    while os.path.exists(out):   # two runs in the same second
        k += 1
        out = f"{base}-{k}"
    return out


def parse_cli(argv):
    opts = {"window": None, "mode": None, "budget": None, "out": None, "save": None, "end": False,
            "make_ref": None, "seed": None, "port": None, "ref": None, "spec": None}
    i = 0

    def val():
        nonlocal i
        if i + 1 >= len(argv) or argv[i + 1].startswith("--"):
            raise UsageError(f"{argv[i]} needs a value")
        i += 1
        return argv[i]

    while i < len(argv):
        a = argv[i]
        if a == "--ref":
            opts["ref"] = val()
        elif a == "--spec":
            opts["spec"] = val()
        elif a == "--window":
            t0 = val()
            t1 = val()
            try:
                opts["window"] = (float(t0), float(t1))
            except ValueError:
                raise UsageError("--window T0 T1: two numbers in seconds") from None
            if not 0 <= opts["window"][0] < opts["window"][1]:
                raise UsageError("--window: 0 <= T0 < T1")
        elif a == "--mode":
            opts["mode"] = val()
            if opts["mode"] not in features.MODES:
                raise UsageError(f"--mode is one of {', '.join(features.MODES)}")
        elif a in ("--budget", "--seed", "--port"):
            v = val()
            try:
                n = int(v)
            except ValueError:
                raise UsageError(f"{a}: a whole number") from None
            if n < 1 or (a == "--port" and n > 65535):
                raise UsageError(f"{a}: out of range")
            opts[a[2:]] = n
        elif a == "--out":
            opts["out"] = val()
        elif a == "--save":
            opts["save"] = val()
        elif a == "--make-ref":
            opts["make_ref"] = val()
        elif a == "--end-session":
            opts["end"] = True
        elif a in ("-h", "--help"):
            raise UsageError("help")
        else:
            raise UsageError(f"unknown option {a!r}")
        i += 1
    if not opts["spec"]:
        raise UsageError("--spec RUN.json is needed")
    if not opts["make_ref"] and not opts["ref"]:
        raise UsageError("--ref WAV is needed (or --make-ref WAV)")
    return opts


def weights_help():
    lines = ["Score parts and default weights (run.json \"weights\" overrides; features.py explains them):"]
    for mode in features.MODES if features else ():
        lines.append(f"  {mode:7s}" + ", ".join(f"{k} {v:g}" for k, v in features.DEFAULT_WEIGHTS[mode].items()))
    return "\n".join(lines)


def main(argv, connect=None):
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8")
    try:
        if MISSING:   # before anything else - parse_cli and load_spec use features already
            raise UsageError(f"{' and '.join(MISSING)} missing - tools/match needs numpy and cma: {INSTALL_HINT}")
        opts = parse_cli(argv)
        run = load_spec(opts["spec"])
        if opts["mode"]:
            apply_mode(run, opts["mode"])
        if run["target_extra"]:
            print("jass_match: note - target names parameters outside the space: "
                  + ", ".join(run["target_extra"]), file=sys.stderr)
        if opts["save"] and not run["start"].get("reset", True):
            raise UsageError("--save needs start.reset true: from the player's sound a saved preset would carry "
                             "whatever else is loaded (layer B too)")
        connect = connect or connect_factory(opts["port"])
        if opts["make_ref"]:
            if inside_repo(opts["make_ref"]):
                raise UsageError("a reference never goes into the repo - write it to %AppData%\\JASS\\Match\\ or elsewhere")
            res = make_ref(run, opts["make_ref"], connect, opts["end"])
            print(json.dumps(res, indent=2, ensure_ascii=False))
            return 0
        if not os.path.isfile(opts["ref"]):
            raise UsageError(f"no file {opts['ref']}")
        out = opts["out"] or default_out(opts["spec"])
        if inside_repo(out) or inside_repo(opts["ref"]):
            raise UsageError("reference audio and run folders stay outside the repo (%AppData%\\JASS\\Match\\ or any other path)")
        budget = opts["budget"] or run["budget"] or DEFAULT_BUDGET
        seed = opts["seed"] or run["seed"]
        r = Run(run, os.path.abspath(opts["ref"]), opts["window"], os.path.abspath(out), budget, seed,
                save=opts["save"], end_session=opts["end"])
        code = r.execute(connect)
        print(f"{r.stop_reason or 'finished'}: {r.renders} renders, "
              + (f"start {r.start_row['score']:.3f} -> best {r.best[0]:.3f}" if r.best and r.start_row else "no score")
              + f"\nreport: {os.path.join(r.out, 'report.md')}", file=sys.stderr if code else sys.stdout)
        return code
    except UsageError as e:
        if str(e) == "help":
            print(__doc__)
            print(weights_help())
            return 2
        print(f"jass_match: {e}", file=sys.stderr)
        return 2
    except KeyboardInterrupt:
        print("jass_match: interrupted (Ctrl+C)", file=sys.stderr)
        return 1
    except ChannelError as e:
        print(f"jass_match: {e}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
