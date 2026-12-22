r"""Story 19.5b - rebuild a sound step by step: a step renders a few different variants, the ear picks.

Works inside a run folder of blueprint.py (blueprint.json, measurements.json, reference.wav); numpy
(the tools/match exception to the standard-library rule, DEVELOPER_GUIDE 3.4); run with `python -I`.

    python -I tools/match/rebuild.py start RUN --build envelope-alt1 [--note TEXT]
    python -I tools/match/rebuild.py step RUN --plan step.json [--budget N] [--seed N] [--redo] [--port N]
    python -I tools/match/rebuild.py pick RUN K [--note TEXT] [--accept-must]
    python -I tools/match/rebuild.py pick RUN none --note TEXT
    python -I tools/match/rebuild.py back RUN
    python -I tools/match/rebuild.py load RUN [--save NAME] [--port N]
    python -I tools/match/rebuild.py load RUN --end [--port N]

start   (no JASS) writes RUN\steps\state.json from one of the blueprint's builds: its modules and
        params in full, and the maintainer's words. state.json alone reproduces the sound.
step    (live, silences the speakers during renders - announce it) renders the state, then the
        same number of spread points per option of the plan, and writes up to `variants` different
        ones beside the state (variant-0.wav) and the reference into RUN\steps\step-<n>-<name>\,
        with compare-<k>.wav / compare-all.wav (reference and variants in one file),
        with step.md (what to listen to) and step-details.md (what each one is - not to be quoted
        before the pick). Refused while a session is open and while the last step has no pick
        (--redo: its folder moves to ...-old<K>). The score only pre-sorts.
pick    (no JASS) the maintainer's choice: variant K becomes the state (0 keeps the current one);
        `none` keeps the state and records what is missing. A variant outside a must line's limit
        needs --accept-must --note.
back    (no JASS) undoes the last pick or none; its step can be picked again or redone.
load    (live) sets the state in JASS and leaves the session open to play it; --save stores a
        preset under a new name; --end closes the session (the player's sound comes back).

Exit codes: 0 done, 1 a channel / render error or Ctrl+C, 2 usage or something refused.
"""
import csv
import datetime
import itertools
import json
import math
import os
import re
import shutil
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)   # python -I does not put the script's folder on sys.path

import blueprint     # noqa: E402  - builds, analyse, the reference's note, sessions: one source
import jass_match    # noqa: E402  - channel, Coord, weights, repo refusal: one source

np = blueprint.np
features = blueprint.features
ChannelError = jass_match.ChannelError

DEFAULT_BUDGET = 240          # renders per step, the state included (about a minute live)
MAX_KNOBS = 4                 # searched knobs per option
MAX_VARIANTS = 5              # beside the current state (maintainer 2026-12-23)
DEFAULT_VARIANTS = 3          # five were too many to keep apart (maintainer 2026-12-23)
# Percent of loudness (features.ear_distance), set by ear on Warm Bite Bass 2026-12-23: variants 4.6 to 17
# apart could not be told apart reliably, builds 23 and more apart got different verdicts.
MIN_DISTANCE = 20.0
GAP_S = 0.4                   # silence between the sounds of a compare file
BAND_LOW = 0.75               # loudness: the band above this x f0 (the sine at f0 / 2 is not in it) ...
BAND_RAMP = 0.65              # ... the high-pass rises from here
PEAK_MAX = 0.99
COMMON_MIN = 10.0 ** (-12.0 / 20.0)   # the common gain goes down to -12 dB at most
MAX_NAME = 40                 # a plan name's length in a folder name (Windows path limit)
SAME = 1e-6                   # distances / score differences below this: the same sound
PLAN_KEYS = {"name", "line", "options", "space", "limits", "weights", "variants", "minDistance", "comment"}
OPTION_KEYS = {"label", "modules", "params", "space", "comment"}
STEP_DIR_RE = re.compile(r"^step-(\d+)-(.+)$")
OLD_RE = re.compile(r"-old\d+$")


class UsageError(blueprint.UsageError):
    pass


def _now():
    return datetime.datetime.now().isoformat(timespec="seconds")


# ---- state.json ----------------------------------------------------------------------------

def steps_dir(run):
    return os.path.join(run, "steps")


def state_path(run):
    return os.path.join(steps_dir(run), "state.json")


def write_json(path, data):
    """Atomic: a temp file in the same folder, then a rename."""
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(data, f, indent=1, ensure_ascii=False)
        f.flush()
        os.fsync(f.fileno())
    os.replace(tmp, path)


def load_state(run):
    path = state_path(run)
    if not os.path.isfile(path):
        raise UsageError(f"no {path} - begin with: rebuild.py start RUN --build NAME")
    st = blueprint._read_json(path, "the state")
    hist = st.get("history") if isinstance(st, dict) else None
    if not (isinstance(hist, list) and hist and all(isinstance(e, dict) and isinstance(e.get("state"), dict) for e in hist)
            and isinstance(st.get("modules"), dict) and isinstance(st.get("params"), dict)):
        raise UsageError(f"{path} is damaged: modules, params and history are needed")
    return st


def answers(st):
    """The picks and nones that count (not undone), oldest first."""
    return [e for e in st["history"] if e["kind"] != "start" and not e.get("undone")]


def sound(obj):
    return {"modules": dict(obj["modules"]), "params": dict(obj["params"])}


def merged(base, modules, params):
    """base with an option's modules and params on top. A module switch the option sets replaces
    base's, however either names it (module id, its alias, or the switch's param id)."""
    sw = set(blueprint._switches(modules, params))
    mods = {k: v for k, v in base["modules"].items() if blueprint._module_param(k) not in sw}
    pars = {k: v for k, v in base["params"].items() if k not in sw}
    mods.update(modules)
    pars.update(params)
    return {"modules": mods, "params": pars}


def step_folder(run, n):
    """The folder of step n (not one that --redo moved away), or None."""
    d = steps_dir(run)
    for name in sorted(os.listdir(d)) if os.path.isdir(d) else ():
        mt = STEP_DIR_RE.match(name)
        if mt and int(mt.group(1)) == n and not OLD_RE.search(name) and os.path.isdir(os.path.join(d, name)):
            return name
    return None


def start(run, build, note):
    bp, m = blueprint.load_run(run)
    P, _ = blueprint.check_blueprint(bp, m)
    if P:
        raise UsageError("the blueprint does not pass check:\n  " + "\n  ".join(P))
    if os.path.exists(state_path(run)):
        raise UsageError(f"{state_path(run)} exists - `back` undoes picks; to begin anew move the steps folder away")
    found = {name: (mods, pars) for name, _, mods, pars in blueprint.builds(bp)}
    if build not in found:
        raise UsageError(f"no build '{build}' - builds: {', '.join(found)}")
    snd = {"modules": dict(found[build][0]), "params": dict(found[build][1])}
    os.makedirs(steps_dir(run), exist_ok=True)
    write_json(state_path(run), {"version": 1, **snd, "history": [
        {"kind": "start", "build": build, "note": note or "", "at": _now(), "state": snd}]})
    return snd


def pick(run, choice, note, accept_must):
    st = load_state(run)
    n = len(answers(st)) + 1
    folder = step_folder(run, n)
    if folder is None:
        raise UsageError(f"no step {n} to pick from - run `step` first (`back` undoes the last pick)")
    vpath = os.path.join(steps_dir(run), folder, "variants.json")
    v = blueprint._read_json(vpath, "the variants") if os.path.isfile(vpath) else None
    if v is None or not all(os.path.isfile(os.path.join(steps_dir(run), folder, r["file"])) for r in v["variants"]):
        raise UsageError(f"{folder} has no variants (the step was interrupted) - run it again with step --redo")
    if v["base"] != sound(st):
        raise UsageError(f"{folder} was rendered from another state than the current one - run it again with step --redo")
    entry = {"kind": "none" if choice == "none" else "pick", "step": n, "folder": folder, "note": note or "", "at": _now(),
             "name": v["name"], "plan": v["plan"], "budget": v["budget"], "seed": v["seed"]}
    if choice == "none":
        if not (note or "").strip():
            raise UsageError("pick none needs --note TEXT: what is missing")
        entry["state"] = sound(st)
    else:
        row = next((r for r in v["variants"] if r["number"] == choice), None)
        if row is None:
            raise UsageError(f"no variant {choice} in {folder} - 0 .. {len(v['variants']) - 1}, or none")
        must = [x["key"] for x in row["missed"] if x["must"]] if choice else []   # 0 keeps the state: nothing is dropped
        if must and not (accept_must and (note or "").strip()):
            raise UsageError(f"variant {choice} misses the limit of a must line ({', '.join(must)}) - to take it anyway: "
                             "--accept-must --note TEXT")
        entry.update(pick=choice, candidate=row["candidate"], option=row["option"], values=row["values"],
                     state={"modules": row["modules"], "params": row["params"]})
        if must:
            entry["acceptedMust"] = must
    st["history"].append(entry)
    st.update(sound(entry["state"]))
    write_json(state_path(run), st)
    return entry


def back(run):
    st = load_state(run)
    done = answers(st)
    if not done:
        raise UsageError("nothing to undo - the state is the starting build")
    done[-1]["undone"] = _now()
    prev = done[-2] if len(done) > 1 else st["history"][0]
    st.update(sound(prev["state"]))
    write_json(state_path(run), st)
    return done[-1]


# ---- the plan ------------------------------------------------------------------------------

def is_must_key(key, bp, m):
    return any(ln.get("must") and any(key in blueprint.matching_keys(r, m) for r in ln["measurements"]) for ln in bp["lines"])


def check_plan(plan, bp, m):
    """The plan with its options resolved: {..., "options": [{label, modules, params, coords}]}.
    Refused with every problem in one message."""
    P = []
    if not isinstance(plan, dict):
        raise UsageError("the plan must be an object")
    bad = sorted(set(plan) - PLAN_KEYS)
    if bad:
        P.append(f"unknown key(s) {', '.join(bad)} - known: {', '.join(sorted(PLAN_KEYS))}")
    name = plan.get("name")
    if not isinstance(name, str) or not name.strip():
        P.append("no name")
    elif OLD_RE.search(f"step-1-{blueprint._safe_name(name)}"):
        P.append(f"the name '{name}' ends like a folder --redo moved away")
    elif len(name) > MAX_NAME:
        P.append(f"the name is {len(name)} characters long - at most {MAX_NAME} (it becomes a folder name)")
    # the lines the step belongs to, and the ids they name (default or alternative)
    by_id = {ln["id"]: ln for ln in bp["lines"]}
    lines = plan.get("line")
    if not isinstance(lines, list) or not lines or not all(isinstance(x, str) for x in lines):
        P.append("line: a list of blueprint line ids")
        lines = []
    for lid in lines:
        if lid not in by_id:
            P.append(f"line '{lid}' is not in the blueprint ({', '.join(by_id)})")
    lines = [by_id[lid] for lid in lines if lid in by_id]
    allowed = set()
    for ln in lines:
        for obj in [ln] + list(ln.get("alternatives") or []):
            allowed.update(obj.get("params") or {})
            allowed.update(blueprint._module_param(k) for k in obj.get("modules") or {})

    def space_of(obj, where):
        space = obj.get("space")
        if space is None:
            return {}
        if not isinstance(space, dict):
            P.append(f"{where}: space must be an object {{param id: [lo, hi] or choices}}")
            return {}
        return space

    def ids(where, names):
        for pid in names:
            if pid not in allowed:
                P.append(f"{where}: '{pid}' is not named by the step's lines ({', '.join(ln['id'] for ln in lines) or '-'})"
                         " - name its line too, or leave it out")

    common = space_of(plan, "the plan")
    options = plan.get("options")
    if options is None:
        if not common:
            P.append("nothing to search: give space or options")
        options = [{"label": blueprint._safe_name(name)}]
    elif not isinstance(options, list) or not options:
        P.append("options: a non-empty list")
        options = []
    out, switched, seen = [], [], set()
    for i, o in enumerate(options, start=1):
        where = f"option {i}"
        if not isinstance(o, dict):
            P.append(f"{where}: an object {{label, modules, params, space}}")
            continue
        label = o.get("label")
        if not isinstance(label, str) or not label.strip():
            P.append(f"{where}: no label")
        else:
            where = f"option '{label}'"
            if label.strip().lower() in seen:
                P.append(f"{where}: two options with this label")
            seen.add(label.strip().lower())
        bad = sorted(set(o) - OPTION_KEYS)
        if bad:
            P.append(f"{where}: unknown key(s) {', '.join(bad)}")
        if not blueprint.check_shape(o, where, P):
            continue
        mods, pars = blueprint._realisation(o)
        sw = blueprint._switches(mods, pars)
        switched.append((where, sw))
        own = space_of(o, where)
        both = sorted(set(own) & set(common))
        if both:
            P.append(f"{where}: {', '.join(both)} searched by the plan's space too")
        space = {**common, **own}
        fixed = sorted(set(space) & set(pars))
        if fixed:
            P.append(f"{where}: {', '.join(fixed)} both fixed and searched - drop one")
        ids(where, sorted(set(pars) | set(sw) | set(space)))
        for pid in sorted(set(space) & set(blueprint.MODULE_ENABLE.values())):
            P.append(f"{where}: {pid} is a module switch - make it two options, not a searched knob")
        if len(space) > MAX_KNOBS:
            P.append(f"{where}: {len(space)} searched knobs - at most {MAX_KNOBS} per step")
        coords = []
        for pid, entry in space.items():
            try:
                coords += jass_match.search_coords({pid: entry})
            except jass_match.UsageError as e:
                P.append(f"{where}: {e}")
        out.append({"label": label, "modules": mods, "params": pars, "coords": coords})
    every = set().union(*(sw for _, sw in switched)) if switched else set()
    for where, sw in switched:
        for pid in sorted(every - set(sw)):
            P.append(f"{where}: does not say whether {pid} is on or off, another option switches it - set it in every option")
    limits = plan.get("limits", {})
    if not isinstance(limits, dict):
        P.append("limits: {measurement key: largest distance from the reference}")
        limits = {}
    for key, lim in limits.items():
        if key.startswith("meta.") or not jass_match._num(m.get(key)):
            P.append(f"limits: '{key}' is not a measured number in measurements.json")
        if not jass_match._num(lim) or not lim > 0:
            P.append(f"limits: '{key}' needs a number > 0")
    for ln in bp["lines"]:   # also a step on other lines can bury it
        if ln.get("must") and not any(key in blueprint.matching_keys(r, m) for r in ln["measurements"] for key in limits):
            P.append(f"line '{ln['id']}' is a must line: limits needs at least one of its keys ({', '.join(ln['measurements'])})")
    weights = plan.get("weights", {})
    try:
        jass_match.check_weights(weights)
    except jass_match.UsageError as e:
        P.append(str(e))
    variants = plan.get("variants", min(MAX_VARIANTS, max(DEFAULT_VARIANTS, len(out))))
    if isinstance(variants, bool) or not isinstance(variants, int) or not 1 <= variants <= MAX_VARIANTS:
        P.append(f"variants: a whole number 1 .. {MAX_VARIANTS}")
    elif len(out) > variants:
        P.append(f"{len(out)} options but {variants} variant(s): every option needs a place")
    dist = plan.get("minDistance", MIN_DISTANCE)
    if not jass_match._num(dist) or not dist > 0:
        P.append("minDistance: a number > 0")
    if P:
        raise UsageError("the plan is refused:\n  " + "\n  ".join(dict.fromkeys(P)))
    return {"name": name, "lines": lines, "options": out, "limits": limits, "weights": weights, "variants": variants,
            "minDistance": float(dist)}


def live_plan_problems(plan, state, eng):
    """What this JASS says to the state and the plan (param.get only, no session): unknown ids,
    choices, ranges. Sets coord.whole for int parameters."""
    objs = [{"id": "the state", **state}]
    P = []
    for o in plan["options"]:
        ends = []
        for c in o["coords"]:
            ends += [{"params": {c.id: v}} for v in (c.choices if c.discrete else (c.lo, c.hi))]
        objs.append({"id": f"option {o['label']}", "modules": o["modules"], "params": o["params"], "alternatives": ends})
    P += blueprint.live_problems({"lines": objs}, eng)
    if P:
        return P
    for o in plan["options"]:
        for c in o["coords"]:
            kind = eng.call("param.get", {"id": c.id}).get("kind")
            c.whole = kind == "int"
            if not c.discrete and kind in ("choice", "bool"):
                P.append(f"space.{c.id}: a {kind} parameter, not a range - write {{\"choices\": [0, 1]}} (choice numbers or texts)")
            if not c.discrete and c.whole and math.ceil(c.lo) > math.floor(c.hi):
                P.append(f"space.{c.id}: no whole number between {c.lo:g} and {c.hi:g}")
    return list(dict.fromkeys(P))


# ---- the search ----------------------------------------------------------------------------

def spread(n, dims, rng):
    """n points in [0, 1)^dims, evenly spread: the additive recurrence on the generalised golden
    ratio (low discrepancy), shifted by the seed."""
    g = 2.0
    for _ in range(64):
        g = (1.0 + g) ** (1.0 / (dims + 1))
    step = np.array([g ** -(k + 1) for k in range(dims)])
    return (rng.random(dims) + np.outer(np.arange(1, n + 1), step)) % 1.0


def points(coords, n, rng):
    """Up to n different value sets {param id: value} (fewer when choices repeat)."""
    if not coords:
        return [{}]
    if all(c.discrete for c in coords) and math.prod(len(c.choices) for c in coords) <= n:
        return [dict(zip((c.id for c in coords), combo)) for combo in itertools.product(*(c.choices for c in coords))]
    out, seen = [], set()
    for u in spread(n, len(coords), rng):
        vals = {}
        for c, x in zip(coords, u):
            if c.discrete:
                vals[c.id] = c.choices[int(x * len(c.choices))]
            else:   # six digits: readable in state.json, and exactly what JASS gets
                v = min(c.hi, max(c.lo, float(f"{c.value(x):.6g}")))
                vals[c.id] = min(math.floor(c.hi), max(math.ceil(c.lo), round(v))) if getattr(c, "whole", False) else v
        key = tuple(vals.values())
        if key not in seen:
            seen.add(key)
            out.append(vals)
    return out


def misses(V, limits, m, bp):
    """The limits a candidate's measurements V are outside of; a key it does not have counts."""
    out = []
    for key, lim in limits.items():
        v = V.get(key)
        if v is None or not abs(v - m[key]) <= lim:
            out.append({"key": key, "value": v, "reference": m[key], "limit": lim, "must": is_must_key(key, bp, m)})
    return out


def excess(missed):
    """How far outside its limits a candidate lies, in limits; not measurable: further than any."""
    return sum(1e6 if x["value"] is None else abs(x["value"] - x["reference"]) / x["limit"] - 1.0 for x in missed)


class Distances:
    """features.ear_distance between candidates, not the score's metric: that one counts every band down
    to -80 dB alike and called sounds far apart that the ear could not tell apart.
    Candidates come from their renders on disk; `keep` holds the chosen ones in memory."""

    def __init__(self, ref, rows):
        self.ref, self.rows, self.kept, self.cache = ref, rows, {}, {}

    def signal(self, i):
        return self.kept[i] if i in self.kept else features.ear_pattern(self.ref.load(self.rows[i]["path"]), self.ref.sr)

    def keep(self, i):
        self.kept[i] = self.signal(i)

    def to(self, i, others):
        """The distances of candidate i to the kept ones in others."""
        need = [j for j in others if (min(i, j), max(i, j)) not in self.cache]
        if need:
            a = self.signal(i)
            for j in need:
                b = self.kept[j]
                self.cache[(min(i, j), max(i, j))] = features.ear_distance(a, b)
        return [self.cache[(min(i, j), max(i, j))] for j in others]


def choose(rows, plan, dist):
    """(candidate indices of the variants, [(option label, reason, detail)] left out). Row 0 is the
    current state. First, per option, its best inside the limits that keeps minDistance to those already
    chosen (nothing inside: its nearest, which stays marked), then farthest-point over the better half, by score, of each option still in."""
    chosen, left = [0], []
    dmin = plan["minDistance"]
    dist.keep(0)
    seats, halves = [], {}
    for o in plan["options"]:
        own = [i for i, r in enumerate(rows) if i > 0 and r["option"] == o["label"] and not r["silent"]]
        if not own:
            left.append((o["label"], "every candidate was silent", ""))
            continue
        inside = sorted((i for i in own if not rows[i]["missed"]), key=lambda i: (rows[i]["score"], i))
        if inside:
            seats.append((0, rows[inside[0]]["score"], inside, o["label"]))
            halves[o["label"]] = inside[:(len(inside) + 1) // 2]
        else:
            i = min(own, key=lambda k: (excess(rows[k]["missed"]), rows[k]["score"], k))
            seats.append((1, rows[i]["score"], [i], o["label"]))
    for _, _, own, label in sorted(seats):   # inside the limits first, then by score
        i = next((k for k in own if min(dist.to(k, chosen)) >= dmin), None)
        if i is None:
            halves.pop(label, None)
            i = own[0]
            ds = dist.to(i, chosen)
            near = min(range(len(ds)), key=lambda k: ds[k])
            if all(dist.to(k, [0])[0] < SAME for k in own):
                why = "nothing in its space changes the sound"
            else:
                why = "its candidates sound too much like the current state or another variant"
            left.append((label, why, f"its best, candidate {i}, is {ds[near]:.1f} from candidate {chosen[near]}, minDistance {dmin:g}"))
            continue
        dist.keep(i)
        chosen.append(i)
    # farthest-point: a candidate's distance to the chosen ones only shrinks, so only the front
    # runner is brought up to date
    pool = {i: (math.inf, 0) for half in halves.values() for i in half if i not in chosen}
    while pool and len(chosen) <= plan["variants"]:
        i = min(pool, key=lambda k: (-pool[k][0], k))
        d, seen = pool[i]
        if seen < len(chosen):
            d = min([d] + dist.to(i, chosen[seen:]))
            if d < dmin:
                del pool[i]
            else:
                pool[i] = (d, len(chosen))
            continue
        dist.keep(i)
        chosen.append(i)
        del pool[i]
    return chosen, left


# ---- loudness ------------------------------------------------------------------------------

def band_rms(x, sr, f0, t0, t1):
    """RMS over [t0, t1) of the band above BAND_LOW x f0: a sine at f0 / 2 does not count. Zero-phase
    high-pass over the whole file, so the window's edges leak nothing of the sine into the band."""
    n = len(x)
    spec = np.fft.rfft(x, n=2 * n, axis=0)
    f = np.fft.rfftfreq(2 * n, 1.0 / sr)
    u = np.clip((f - BAND_RAMP * f0) / ((BAND_LOW - BAND_RAMP) * f0), 0.0, 1.0)
    y = np.fft.irfft(spec * (0.5 - 0.5 * np.cos(np.pi * u))[:, None], n=2 * n, axis=0)[:n]
    return blueprint._rms(y, sr, t0, t1)


def match_loudness(xs, ref):
    """([reference, *xs] at equal level above BAND_LOW x f0, [their gains], [level matched?]): one
    common gain on top keeps the peaks below 1, down to COMMON_MIN - a file that would still clip gets
    its own smaller gain, so one near-empty band does not pull everything down."""
    sounds = [ref.x] + list(xs)
    levels = [band_rms(x, ref.sr, ref.f0, ref.onset, ref.hold) for x in sounds]
    matched = [levels[0] > 1e-6 and v > 1e-6 for v in levels]
    gains = [levels[0] / v if ok else 1.0 for v, ok in zip(levels, matched)]
    peaks = [float(np.max(np.abs(x))) for x in sounds]
    top = max(p * g for p, g in zip(peaks, gains))
    common = max(COMMON_MIN, min(1.0, PEAK_MAX / top)) if top > 0 else 1.0
    for k, p in enumerate(peaks):
        gains[k] *= common
        if p * gains[k] > PEAK_MAX * (1.0 + 1e-9):
            gains[k], matched[k] = PEAK_MAX / p, False
    return [x * g for x, g in zip(sounds, gains)], gains, matched


# ---- step ----------------------------------------------------------------------------------

def step(run, plan_path, budget, seed, redo, connect, out_stream=None):
    out_stream = out_stream or sys.stdout
    bp, m = blueprint.load_run(run)
    P, _ = blueprint.check_blueprint(bp, m)
    if P:
        raise UsageError("the blueprint does not pass check:\n  " + "\n  ".join(P))
    st = load_state(run)
    base = sound(st)
    raw_plan = blueprint._read_json(plan_path, "the plan")
    plan = check_plan(raw_plan, bp, m)
    if budget < 1 + len(plan["options"]):
        raise UsageError(f"--budget {budget}: the state and {len(plan['options'])} option(s) need at least "
                         f"{1 + len(plan['options'])} renders")
    n = len(answers(st)) + 1
    old = step_folder(run, n)
    if old and not redo:
        raise UsageError(f"{old} has no pick yet - pick a variant (or none), or run it again with --redo")
    if redo and not old:
        raise UsageError(f"nothing to redo: step {n} was not run yet (`back` undoes the last pick first)")
    folder = f"step-{n}-{blueprint._safe_name(plan['name'])}"
    sdir = os.path.join(steps_dir(run), folder)
    renders = os.path.join(sdir, "renders")
    eng = jass_match.Engine(connect())
    owner = type("Owner", (), {"started_session": False})()
    rows = []
    ended = True
    made, moved = False, None
    try:
        try:
            if eng.call("session.status").get("active"):
                raise UsageError("a session is open in JASS - it may hold an unsaved sound. End it first "
                                 "(rebuild.py load RUN --end, or session.end)")
            P = live_plan_problems(plan, base, eng)
            if P:
                raise UsageError("this JASS refuses the plan:\n  " + "\n  ".join(P))
            ref = blueprint.RefNote(run, m, int(eng.call("app.info").get("sampleRate") or 48000))
            if ref.signal.silent:
                raise UsageError("the reference is silent")
            if old:
                moved = retire(run, st, old)
            os.makedirs(renders)
            made = True
            write_json(os.path.join(sdir, "plan.json"), raw_plan)
            jass_match.begin_session(eng, owner)
            on, warnings = search(eng, ref, plan, base, bp, m, budget, seed, sdir, rows)
        except (KeyboardInterrupt, ChannelError):
            eng.close()   # a reply may be in flight on that connection: session.end goes over a fresh one
            eng = None
            raise
        finally:   # before the variants are chosen: the player's sound is back as early as possible
            ended = blueprint.close_session(eng, connect, owner, "rebuild")
        for w in warnings:
            print(f"rebuild: warning - {w}", file=sys.stderr)
        res = write_variants(rows, plan, raw_plan, base, ref, m, budget, seed, n, sdir, on, warnings)
    except BaseException:
        if len(rows) <= 1:   # nothing to keep: as if the step had not been run
            if made:
                shutil.rmtree(sdir, ignore_errors=True)
            if moved and not os.path.exists(os.path.join(steps_dir(run), old)):
                try:
                    move_folder(run, st, moved, old)
                except UsageError as e:
                    print(f"rebuild: {e}", file=sys.stderr)
        else:   # candidates.csv stays; no variants - variants.json first: without it pick refuses the step
            for name in sorted(os.listdir(sdir), key=lambda x: not x.startswith("variants.json")):
                if name.endswith((".wav", ".md")) or name.startswith("variants.json"):
                    try:
                        os.remove(os.path.join(sdir, name))
                    except OSError:   # open in a player: never hide the original error
                        pass
        raise
    finally:
        shutil.rmtree(renders, ignore_errors=True)
    print(f"step {n} '{plan['name']}': {len(rows)} renders, {len(res['variants']) - 1} variant(s) beside the current state; "
          f"listen to {sdir}, then read {os.path.join(sdir, 'step.md')}", file=out_stream)
    for x in res["leftOut"]:
        print(f"left out - {x['option']}: {x['why']}", file=out_stream)
    return res, ended


def move_folder(run, st, a, b):
    """Renames a step's folder; the history follows it."""
    try:
        os.rename(os.path.join(steps_dir(run), a), os.path.join(steps_dir(run), b))
    except OSError as e:
        raise UsageError(f"cannot move {a}: close the player that holds a file of {a} ({e.strerror or e})") from None
    hit = [e for e in st["history"] if e.get("folder") == a]
    for e in hit:
        e["folder"] = b
    if hit:
        write_json(state_path(run), st)


def retire(run, st, old):
    """--redo: the old folder moves to the first free ...-old<K>; returns that name."""
    k = 1
    while os.path.exists(os.path.join(steps_dir(run), f"{old}-old{k}")):
        k += 1
    move_folder(run, st, old, f"{old}-old{k}")
    return f"{old}-old{k}"


def search(eng, ref, plan, base, bp, m, budget, seed, sdir, rows):
    """Renders the state (candidate 0) and every option's points; rows gets one entry per render,
    candidates.csv a line at once. Returns modules_on()."""
    knobs = list(dict.fromkeys(c.id for o in plan["options"] for c in o["coords"]))
    per = (budget - 1) // len(plan["options"])
    with open(os.path.join(sdir, "candidates.csv"), "w", encoding="utf-8", newline="") as f:
        table = csv.writer(f)
        table.writerow(["candidate", "option", *knobs, "score", "inside", *plan["limits"]])

        def evaluate(option, values, snd):
            i = len(rows)
            path = os.path.join(sdir, "renders", f"c{i:04d}.wav")
            x = ref.render(eng, path)
            sig = features.Signal(x, ref.sr)
            score = ref.compare(ref.signal, sig, plan["weights"])[0]
            V = {}
            if plan["limits"] and not sig.silent:
                try:
                    V = ref.analyse(x)
                except blueprint.UsageError:   # a window without sound: nothing measurable
                    pass
            missed = misses(V, plan["limits"], m, bp)
            rows.append({"option": option, "values": values, "sound": snd, "path": path, "score": score,
                         "silent": sig.silent, "missed": missed})
            table.writerow([i, option, *(values.get(k, "") for k in knobs), f"{score:.6g}",
                            "silent" if sig.silent else "no" if missed else "yes",
                            *("not measurable" if V.get(k) is None else f"{V[k]:.6g}" for k in plan["limits"])])
            f.flush()
        blueprint.set_build(eng, base["modules"], base["params"])
        on, warnings = blueprint.modules_on(eng, base["modules"], base["params"])
        focus = eng.call("app.info").get("layerFocus", 0)
        if focus not in (0, None):
            raise UsageError(f"layer focus is {'B' if focus == 1 else 'A+B'}, not A: changes to layer A may be inaudible - "
                             "select layer A in JASS")
        evaluate("current state", {}, base)
        if rows[0]["silent"]:
            raise UsageError("the current state renders silence")
        for k, o in enumerate(plan["options"]):
            fixed = merged(base, o["modules"], o["params"])
            blueprint.set_build(eng, fixed["modules"], fixed["params"])   # nothing left of the option before
            for values in points(o["coords"], per, np.random.default_rng([seed, k])):
                for pid, v in values.items():
                    eng.call("param.set", {"id": pid, "value": v})
                evaluate(o["label"], values, {"modules": fixed["modules"], "params": {**fixed["params"], **values}})
    return on, warnings


def numbering(count, seed, n, raw_plan, base):
    """The shuffle behind the variant numbers: the same for the same step, but not from step to step."""
    text = json.dumps([raw_plan, base], sort_keys=True)
    return [int(k) for k in np.random.default_rng([seed, n, zlib.crc32(text.encode())]).permutation(count)]


def write_variants(rows, plan, raw_plan, base, ref, m, budget, seed, n, sdir, on, warnings):
    dist = Distances(ref, rows)
    chosen, left = choose(rows, plan, dist)
    order = [0] + [chosen[1 + k] for k in numbering(len(chosen) - 1, seed, n, raw_plan, base)]
    table = [dist.to(i, order) for i in order]
    ear_ref = features.ear_pattern(ref.x, ref.sr)
    audio, gains, matched = match_loudness([ref.load(rows[i]["path"]) for i in order], ref)
    features.write_wav(os.path.join(sdir, "reference.wav"), ref.sr, audio[0])
    variants = []
    for k, i in enumerate(order):
        r = rows[i]
        name = f"variant-{k}.wav"
        features.write_wav(os.path.join(sdir, name), ref.sr, audio[k + 1])
        try:
            V = ref.analyse(audio[k + 1])
        except blueprint.UsageError:
            V = {}
        variants.append({"number": k, "file": name, "candidate": i, "option": r["option"], "values": r["values"],
                         "score": r["score"], "earDistance": features.ear_distance(ear_ref, dist.signal(i)), "missed": r["missed"],
                         "gain": gains[k + 1], "matched": matched[k + 1],
                         "measured": {key: V.get(key) for key in [*plan["limits"], *centroid_keys()]}, **r["sound"]})
    write_compare(sdir, audio, ref.sr)
    res = {"step": n, "name": plan["name"], "budget": budget, "seed": seed, "plan": raw_plan, "base": base,
           "referenceMatched": matched[0], "minDistance": plan["minDistance"], "variants": variants, "distances": table,
           "leftOut": [{"option": a, "why": b, "detail": c} for a, b, c in left], "modulesOn": on, "warnings": warnings}
    with open(os.path.join(sdir, "step-details.md"), "w", encoding="utf-8") as f:
        f.write(details_md(res, rows, plan, m, gains[0]))
    with open(os.path.join(sdir, "step.md"), "w", encoding="utf-8") as f:
        f.write(step_md(res, m))
    write_json(os.path.join(sdir, "variants.json"), res)   # last: pick needs it, so a torn step has none
    return res


def write_compare(sdir, audio, sr):
    """Files to listen to in one go: compare-<k>.wav = reference, variant k, twice; compare-all.wav =
    reference, every variant in order, reference. audio: [reference, variant 0, ...]."""
    gap = np.zeros((int(GAP_S * sr), audio[0].shape[1]))

    def write(name, order):
        parts = [p for k in order for p in (audio[k], gap)][:-1]
        features.write_wav(os.path.join(sdir, name), sr, np.concatenate(parts))
    for k in range(1, len(audio)):
        write(f"compare-{k - 1}.wav", [0, k, 0, k])
    write("compare-all.wav", [*range(len(audio)), 0])


def centroid_keys():
    return [f"M8.attack.{int(a * 1000)}_{int(b * 1000)}ms.hz" for a, b in features.CENTROID_WINDOWS]


def lowest_partial_hz(m):
    """The lowest grid partial within 40 dB of the strongest, in either window."""
    k = 1
    while f"M1.early.k{k}.dB" in m or f"M1.late.k{k}.dB" in m:
        if max(m.get(f"M1.early.k{k}.dB", -200.0), m.get(f"M1.late.k{k}.dB", -200.0)) > -40.0:
            return k * m["meta.f0Hz"] / 2.0
        k += 1
    return m["meta.f0Hz"]


NOT_MATCHED = " - **not loudness-matched**: judge its tone, not its level"


def step_md(res, m):
    """What the maintainer reads before the pick: no score, no knob, no option of a variant."""
    L = [f"# Step {res['step']} - {res['name']}", ""]
    L.append(f"Compare each with `reference.wav`. Listen on headphones or speakers that carry {lowest_partial_hz(m):.0f} Hz, "
             "the lowest partial. The numbers are shuffled: 1 is no recommendation.")
    L += ["", "- `reference.wav` - the original" + ("" if res["referenceMatched"] else NOT_MATCHED)]
    for v in res["variants"]:
        text = f"- `{v['file']}`" + (" - the current state" if v["number"] == 0 else "")
        for x in v["missed"]:
            text += f" - **misses a limit**: `{x['key']}`" + (" (a must line: picking it needs --accept-must)" if x["must"] and v["number"] else "")
        text += "" if v["matched"] else NOT_MATCHED
        L.append(text)
    L += ["", "To listen without switching files: `compare-<k>.wav` plays reference - variant k, twice; `compare-all.wav` plays "
          "the reference, " + ", ".join(str(v["number"]) for v in res["variants"]) + ", the reference."]
    L.append("")
    if len(res["variants"]) == 1:
        L += ["**No variant beside the current state** - the reason is below.", ""]
    if res["leftOut"]:
        L += ["## Options left out", ""] + [f"- {x['option']}: {x['why']}" for x in res["leftOut"]] + [""]
    if res["warnings"]:
        L += ["## Warnings", ""] + [f"- {w}" for w in res["warnings"]] + [""]
    L += ["## Modules on in the current state", "", ", ".join(res["modulesOn"]) or "none", ""]
    L += ["## Maintainer", "", "- Choice (a number, or none and what is missing): ", ""]
    return "\n".join(L)


def details_md(res, rows, plan, m, ref_gain):
    def num(v):
        return "not measurable" if v is None else blueprint._fmtv(v)
    L = [f"# Step {res['step']} - {res['name']}: what the variants are", "",
         "**Not to be quoted to the maintainer before the pick** (only the mark for a missed limit).", ""]
    L.append(f"{len(rows)} renders (budget {res['budget']}, seed {res['seed']}); every value in `candidates.csv`. Scores against "
             "the reference with the plan's weights, lower is closer - they pre-sort, the ear decides.")
    L += ["", "## Variants", "", "| Variant | Candidate | Option | Changed against the current state | Score | Ear distance to the reference | Gain |",
          "|---|---|---|---|---|---|---|"]
    base = {**res["base"]["modules"], **res["base"]["params"]}
    for v in res["variants"]:
        new = {**v["modules"], **v["params"]}
        changed = ", ".join(f"`{k}` {base.get(k, 'INIT')} -> {x}" for k, x in new.items() if base.get(k) != x) or "-"
        L.append(f"| {v['number']} | {v['candidate']} | {v['option']} | {changed} | {v['score']:.3f} | {v['earDistance']:.1f} | "
                 f"{20 * math.log10(v['gain']):+.1f} dB |")
    L += ["", f"Loudness: equal RMS above {BAND_LOW:g} x f0 over the held part, then one common gain for all files "
          f"(reference.wav {20 * math.log10(ref_gain):+.1f} dB).", ""]
    keys = list(dict.fromkeys([*plan["limits"], *centroid_keys()]))
    L += ["## Limits and attack centroids", "", "| Key | Limit | Reference | " +
          " | ".join(str(v["number"]) for v in res["variants"]) + " |", "|---|---|---|" + "---|" * len(res["variants"])]
    for key in keys:
        lim = plan["limits"].get(key)
        cells = [num(v["measured"].get(key)) + (" (outside)" if any(x["key"] == key for x in v["missed"]) else "")
                 for v in res["variants"]]
        L.append(f"| `{key}` | {'-' if lim is None else '+-' + format(lim, 'g')} | {num(m.get(key))} | " + " | ".join(cells) + " |")
    L += ["", f"## Distances (percent of loudness, features.ear_distance; minDistance {res['minDistance']:g})", "",
          "| | " + " | ".join(str(v["number"]) for v in res["variants"]) + " |", "|---|" + "---|" * len(res["variants"])]
    for v, row in zip(res["variants"], res["distances"]):
        L.append(f"| {v['number']} | " + " | ".join(f"{d:.1f}" for d in row) + " |")
    L += ["", "## Options", ""]
    for o in plan["options"]:
        own = [r for r in rows[1:] if r["option"] == o["label"]]
        L.append(f"- {o['label']}: {len(own)} candidates, {sum(not r['missed'] and not r['silent'] for r in own)} inside the limits, "
                 f"best score {min((r['score'] for r in own), default=math.inf):.3f}")
    for x in res["leftOut"]:
        L.append(f"- left out - {x['option']}: {x['why']}" + (f" ({x['detail']})" if x["detail"] else ""))
    L.append("")
    return "\n".join(L)


# ---- load ----------------------------------------------------------------------------------

def load(run, save, end, connect, out_stream=None):
    out_stream = out_stream or sys.stdout
    st = None if end else load_state(run)
    eng = jass_match.Engine(connect())
    owner = type("Owner", (), {"started_session": False})()
    done = False
    try:
        active = eng.call("session.status").get("active")
        if end:
            if active:
                eng.call("session.end")
            print("session ended - the player's sound is back" if active else "no session was open", file=out_stream)
            return
        if active:
            raise UsageError("a session is open in JASS - it may hold an unsaved sound. End it first (load RUN --end)")
        if save:
            name = re.sub(r"\.jass$", "", save.strip(), flags=re.IGNORECASE).strip().lower()
            if name in {str(p).lower() for p in eng.call("preset.list").get("presets", [])}:
                raise UsageError(f"preset '{save}' exists - --save never overwrites; ask for another name")
        jass_match.begin_session(eng, owner)
        blueprint.set_build(eng, st["modules"], st["params"])
        if save:
            print(f"saved: {eng.call('preset.save', {'name': save.strip()}).get('file')}", file=out_stream)
        print("the state is loaded; the session stays open - close it with: rebuild.py load RUN --end", file=out_stream)
        done = True
    except (KeyboardInterrupt, ChannelError):
        eng.close()
        eng = None
        raise
    finally:
        if done:
            eng.close()   # the session stays open on purpose
        else:
            blueprint.close_session(eng, connect, owner, "rebuild")


# ---- CLI -----------------------------------------------------------------------------------

VALUE_OPTS = {"start": ("--build", "--note"), "step": ("--plan", "--budget", "--seed", "--port"), "pick": ("--note",),
              "back": (), "load": ("--save", "--port")}
FLAG_OPTS = {"step": ("--redo",), "pick": ("--accept-must",), "load": ("--end",)}


def parse_args(argv):
    if not argv or argv[0] in ("-h", "--help"):
        raise UsageError("help")
    cmd, rest = argv[0], argv[1:]
    if cmd not in VALUE_OPTS:
        raise UsageError(f"unknown command {cmd!r} - {', '.join(VALUE_OPTS)}")
    o = {"cmd": cmd, "build": None, "note": None, "plan": None, "budget": DEFAULT_BUDGET, "seed": 1, "port": None,
         "save": None, "redo": False, "accept-must": False, "end": False}
    pos = []
    i = 0
    while i < len(rest):
        a = rest[i]
        i += 1
        if not a.startswith("--"):
            pos.append(a)
        elif a in FLAG_OPTS.get(cmd, ()):
            o[a[2:]] = True
        elif a in VALUE_OPTS[cmd]:
            if i >= len(rest) or rest[i].startswith("--"):
                raise UsageError(f"{a} needs a value")
            v = rest[i]
            i += 1
            if a in ("--budget", "--seed", "--port"):
                if not v.isascii() or not v.isdigit() or int(v) < 1 or (a == "--port" and int(v) > 65535):
                    raise UsageError(f"{a}: a whole number >= 1")
                v = int(v)
            o[a[2:]] = v
        else:
            known = VALUE_OPTS[cmd] + FLAG_OPTS.get(cmd, ())
            raise UsageError(f"{cmd}: unknown option {a!r}" + (f" - options: {', '.join(known)}" if known else ""))
    if len(pos) != (2 if cmd == "pick" else 1):
        raise UsageError("pick needs the run folder and a variant number or none" if cmd == "pick"
                         else f"{cmd} needs the run folder (and nothing else without an option)")
    o["run"] = os.path.abspath(pos[0])
    if cmd == "pick":
        c = pos[1].strip().lower()
        if c != "none" and not (c.isascii() and c.isdigit()):
            raise UsageError("pick: a variant number or none")
        o["choice"] = c if c == "none" else int(c)
    if cmd == "start" and not o["build"]:
        raise UsageError("start needs --build NAME (a build of the audition)")
    if cmd == "step" and not o["plan"]:
        raise UsageError("step needs --plan step.json")
    if o["end"] and o["save"]:
        raise UsageError("load: --save or --end, not both")
    if o["save"] is not None and not o["save"].strip():
        raise UsageError("--save needs a preset name")
    return o


def main(argv, connect=None):
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8")
    try:
        o = parse_args(argv)
        blueprint._need_numpy()
        run, cmd = o["run"], o["cmd"]
        if jass_match.inside_repo(run):
            raise UsageError("a rebuild's run folder holds reference audio - it stays outside the repo")
        if not os.path.isdir(run):
            raise UsageError(f"no folder {run}")
        if cmd == "start":
            start(run, o["build"], o["note"])
            print(f"state: build {o['build']}; {state_path(run)}")
        elif cmd == "pick":
            e = pick(run, o["choice"], o["note"], o["accept-must"])
            print(f"step {e['step']}: " + ("none - the state stays" if e["kind"] == "none"
                                           else f"variant {e['pick']} is the state now ({e['option']})"))
        elif cmd == "back":
            e = back(run)
            print(f"undone: step {e['step']} ({e['kind']}); pick again from {e['folder']}, or step --redo")
        else:
            connect = connect or jass_match.connect_factory(o["port"])
            if cmd == "load":
                load(run, o["save"], o["end"], connect)
            else:
                print("step: every render briefly silences the live audio", file=sys.stderr)
                _, ended = step(run, o["plan"], o["budget"], o["seed"], o["redo"], connect)
                return 0 if ended else 1
        return 0
    except (blueprint.UsageError, jass_match.UsageError, features.FeatureError) as e:
        if str(e) == "help":
            print(__doc__)
            return 2
        print(f"rebuild: {e}", file=sys.stderr)
        return 2
    except (ChannelError, OSError) as e:
        print(f"rebuild: {e}", file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        print("rebuild: interrupted (Ctrl+C)", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
