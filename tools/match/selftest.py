r"""Story 19.4 - selftest of the sound matcher without a running JASS.

    python -I tools/match/selftest.py

Checks the metric on synthesised signals, the run.json parser and the CLI's refusals, and drives
the whole loop (CMA-ES, enumeration, budget, plateau, Ctrl+C, report) against FakeJass: an
in-process stand-in for the control channel with a tiny numpy synth (OSC WAVE, CUTOFF / RESO /
SLOPE, ADSR, unison DETUNE, a 1/16 STEP SEQ with GATE). It never connects to JASS.
Story 19.5a: blueprint.py's measurements on synthetic notes (octaves, odd partials, beating, a
swept filter, pseudo-stereo combs), check / show, and audition against the same fake channel.
Story 19.5b: rebuild.py's plan refusals, state, steps, failures and load against it.
"""
import csv
import json
import math
import os
import shutil
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

try:
    import numpy as np   # noqa: E402
except ImportError:
    sys.exit("tools/match needs numpy and cma: python -m pip install -r tools/match/requirements.txt")

import features      # noqa: E402
import jass_match    # noqa: E402
import blueprint     # noqa: E402
import rebuild       # noqa: E402

SR = 48000
PASSED = 0
FAILED = []


def check(name, cond, detail=""):
    global PASSED
    if cond:
        PASSED += 1
    else:
        FAILED.append(f"{name} {detail}")
        print(f"FAIL {name} {detail}")


# ---- a tiny synth for the fake channel ------------------------------------------------------

WAVES = ["Sine", "Sawtooth", "Square", "Triangle", "SuperSaw"]
PARAMS = {   # id: (kind, lo, hi, default, choices)
    "osc1Wave":      ("choice", 0, 4, 1, WAVES),
    "filterSlope":   ("choice", 0, 1, 0, ["12", "24"]),
    "filterType":    ("choice", 0, 1, 0, ["Lowpass", "Highpass"]),
    "filterCutoff":  ("float", 20.0, 20000.0, 550.0, None),
    "filterReso":    ("float", 0.1, 10.0, 0.707, None),
    "attack":        ("float", 0.001, 5.0, 0.01, None),
    "decay":         ("float", 0.001, 5.0, 0.3, None),
    "sustain":       ("float", 0.0, 1.0, 0.7, None),
    "release":       ("float", 0.001, 5.0, 0.25, None),
    "osc1UniDetune": ("float", 0.0, 1.0, 0.2, None),
    "seqGate":       ("float", 0.05, 1.0, 1.0, None),
    "syncTempo":     ("float", 40.0, 250.0, 130.0, None),
    "seqOn":         ("bool", 0, 1, 0, None),
    "noiseAmp":      ("float", 0.0, 1.0, 0.5, None),   # does nothing in the fake: the plateau test
    "osc1UniVoices": ("int", 1, 7, 1, None),
    "layerALevel":   ("float", 0.0, 1.0, 1.0, None),
    "layerMode":     ("choice", 0, 2, 0, ["Single", "Dual", "Split"]),
    "bitcrushBits":  ("int", 1, 16, 8, None),          # does nothing in the fake: whole numbers
    "subLevel":      ("float", 0.0, 1.0, 0.5, None),   # sounds while subOn: a sine an octave below
}
for _pid in blueprint.MODULE_ENABLE.values():   # every module switch answers; only subOn and seqOn do something here
    PARAMS.setdefault(_pid, ("bool", 0, 1, 1 if _pid in ("osc1On", "filterOn", "adsrOn") else 0, None))


def wave(name, ph):
    f = ph % 1.0
    if name == "Sine":
        return np.sin(2 * np.pi * ph)
    if name == "Square":
        return np.where(f < 0.5, 1.0, -1.0)
    if name == "Triangle":
        return 4.0 * np.abs(f - 0.5) - 1.0
    return 2.0 * f - 1.0


def voice(p, note, t_on, t_off, total, sr=SR):
    n = total - t_on
    t = np.arange(n) / sr
    freq = 440.0 * 2 ** ((note - 69) / 12)
    name = WAVES[int(p["osc1Wave"])]
    det = p["osc1UniDetune"] * 0.03
    if name == "SuperSaw":
        x = sum(wave("Sawtooth", freq * (1 + det * k) * t) for k in (-1, -0.5, 0, 0.5, 1)) / 3
    elif int(p["osc1UniVoices"]) <= 1:   # like the real oscillator: DETUNE needs VOICES > 1
        x = wave(name, freq * t)
    else:
        x = 0.6 * wave(name, freq * t) + 0.4 * wave(name, freq * (1 + det) * t)
    # filter in the frequency domain (static): order 2 / 4, a resonance bump at the cutoff
    spec = np.fft.rfft(x)
    f = np.fft.rfftfreq(n, 1 / sr)
    fc = p["filterCutoff"]
    order = 2 if int(p["filterSlope"]) == 0 else 4
    h = 1.0 / np.sqrt(1.0 + (f / fc) ** (2 * order))
    h *= 1.0 + (p["filterReso"] - 0.707) * 0.6 * np.exp(-0.5 * ((f - fc) / (0.15 * fc)) ** 2)
    x = np.fft.irfft(spec * h, n=n)
    # ADSR
    a, d, s, r = p["attack"], p["decay"], p["sustain"], p["release"]
    env = np.where(t < a, t / a, s + (1 - s) * np.exp(-(t - a) / max(d / 4, 1e-4)))
    gate = (t_off - t_on) / sr
    level_at_off = np.interp(gate, t, env) if gate < t[-1] else env[-1]
    env = np.where(t < gate, env, level_at_off * np.exp(-(t - gate) / max(r / 4, 1e-4)))
    if p["subOn"]:
        x = x + p["subLevel"] * 3.0 * np.sin(np.pi * freq * t)
    return x * env * 0.3


class FakeJass:
    """The control channel's commands the matcher uses, answered like JASS answers them."""

    def __init__(self, interrupt_at=None, sr=SR, start_step=0, presets=(), init=None):
        self.init = {**{k: v[3] for k, v in PARAMS.items()}, **(init or {})}   # what app.reset leaves
        self.values = dict(self.init)
        self.layer_focus = 0
        self.session = False
        self.renders = 0
        self.calls = []
        self.sets = []        # (param id, renders before the set)
        self.pattern = None
        self.interrupt_at = interrupt_at
        self.sr = sr
        self.saved = {n: {} for n in presets}
        self.start_step = start_step   # a running STEP SEQ: the figure starts at this step

    def close(self):
        pass

    def reply(self, result=None, error=None):
        return {"ok": error is None, "result": result} if error is None else {"ok": False, "error": error}

    def info(self, pid):
        kind, lo, hi, _, choices = PARAMS[pid]
        v = self.values[pid]
        text = choices[int(v)] if choices else (f"{v:g}" if kind != "bool" else ("On" if v else "Off"))
        out = {"id": pid, "value": v, "text": text, "kind": kind, "min": lo, "max": hi}
        if choices:
            out["choices"] = choices
        return out

    def call(self, cmd, args):
        self.calls.append(cmd)
        if cmd == "app.info":
            return self.reply({"sampleRate": self.sr, "session": self.session, "layerFocus": self.layer_focus})
        if cmd == "session.begin":
            started = not self.session
            self.session = True
            return self.reply({"started": started})
        if cmd == "session.status":
            return self.reply({"active": self.session})
        if cmd == "preset.list":
            return self.reply({"presets": sorted(self.saved)})
        if cmd == "preset.load":
            if not args.get("name"):
                return self.reply(error="missing name")
            if not self.session:
                return self.reply(error="needs a session")
            live = {k: self.values[k] for k in ("layerALevel", "layerMode")}
            self.values = {k: v[3] for k, v in PARAMS.items()}
            self.values["filterCutoff"] = 3000.0
            self.values.update(live)   # like JASS: a single-layer preset keeps the live LAYERS
            return self.reply({"preset": args["name"], "pending": ["samplerSet"]})
        if cmd == "session.end":
            if not self.session:
                return self.reply(error="no session running")
            self.session = False
            return self.reply({})
        if cmd in ("app.reset", "param.set", "pattern.set", "module.enable") and not self.session:
            return self.reply(error="needs a session")
        if cmd == "app.reset":
            self.values = dict(self.init)
            self.pattern = None
            return self.reply({"preset": "INIT"})
        if cmd == "module.enable":
            pid = blueprint._module_param(args.get("id"))
            if pid is None:
                return self.reply(error=f"unknown module '{args.get('id')}' (or one without an on/off switch)")
            self.values[pid] = 1 if args.get("on") else 0
            return self.reply({"param": pid, "on": bool(args.get("on"))})
        if cmd == "param.get":
            if args.get("id") not in PARAMS:
                return self.reply(error=f"unknown parameter '{args.get('id')}'")
            return self.reply(self.info(args["id"]))
        if cmd == "param.set":
            pid, v = args.get("id"), args.get("value")
            if pid not in PARAMS:
                return self.reply(error=f"unknown parameter '{pid}'")
            self.sets.append((pid, self.renders))
            kind, lo, hi, _, choices = PARAMS[pid]
            if choices:
                idx = next((i for i, c in enumerate(choices) if str(v).lower() == c.lower()), None)
                if idx is None and isinstance(v, (int, float)) and 0 <= v < len(choices):
                    idx = int(v)
                if idx is None:
                    return self.reply(error=f"'{v}' is not a choice of {pid}")
                self.values[pid] = idx
            else:
                if isinstance(v, bool):
                    v = 1 if v else 0
                self.values[pid] = min(max(float(v), lo), hi) if kind != "int" else int(round(min(max(v, lo), hi)))
            return self.reply(self.info(pid))
        if cmd == "pattern.set":
            self.pattern = args
            return self.reply({"lane": args.get("lane"), "attrs": args.get("attrs")})
        if cmd == "preset.save":
            if args["name"] in self.saved:
                return self.reply(error="exists")
            self.saved[args["name"]] = dict(self.values)
            return self.reply({"file": "C:/fake/" + args["name"] + ".jass"})
        if cmd == "sampler.wait":
            return self.reply({"ready": True})
        if cmd == "render":
            self.renders += 1
            if self.interrupt_at is not None and self.renders >= self.interrupt_at:
                raise KeyboardInterrupt
            t = time.time()
            x = self.render(args["seconds"], args.get("events") or [])
            features.write_wav(args["path"], self.sr, np.stack([x, x], axis=1))
            return self.reply({"path": args["path"], "sampleRate": self.sr,
                               "renderMs": (time.time() - t) * 1000.0})
        return self.reply(error=f"unknown command '{cmd}'")

    def render(self, seconds, events):
        SRr = self.sr
        total = int(round(seconds * SRr))
        out = np.zeros(total)
        ons = {}
        notes = []
        for e in sorted(events, key=lambda e: e["at"]):
            s = min(total - 1, int(round(e["at"] * SRr)))
            if e.get("off"):
                if e["note"] in ons:
                    notes.append((e["note"], ons.pop(e["note"]), s))
            else:
                ons[e["note"]] = s
        for n, s in ons.items():
            notes.append((n, s, total))
        p = self.values
        if p["seqOn"] and self.pattern:   # a held key plays the figure from step 1 (1/16)
            attrs = self.pattern["attrs"]
            on = attrs.get("on", "")
            gates = [int(g) for g in str(attrs.get("gate", "")).split()] if attrs.get("gate") else []
            pitches = [int(g) for g in str(attrs.get("pitch", "")).split()] if attrs.get("pitch") else []
            step = int(round(60.0 / p["syncTempo"] / 4 * SRr))
            seq = []
            for root, s, e in notes:
                k = self.start_step
                for pos in range(s, e, step):
                    i = k % len(on)
                    if on[i] == "X":
                        g = gates[i] if i < len(gates) else 100
                        pitch = pitches[i] if i < len(pitches) else 0
                        seq.append((root + pitch, pos, min(total, pos + max(1, int(step * g / 100 * p["seqGate"])))))
                    k += 1
            notes = seq
        for n, s, e in notes:
            out[s:] += voice(p, n, s, e, total, SRr)
        return out * p["layerALevel"]


def connect_to(fake):
    return lambda: fake


def tmpdir():
    return tempfile.mkdtemp(prefix="jass_match_selftest_")


# ---- metric -------------------------------------------------------------------------------

def tone(freq, seconds, kind="saw", sr=SR, attack=0.005, amp=0.3):
    t = np.arange(int(seconds * sr)) / sr
    x = np.sin(2 * np.pi * freq * t) if kind == "sine" else 2 * ((freq * t) % 1.0) - 1
    env = np.minimum(1.0, t / attack)
    return amp * x * env


def _figure_signal(gate, shift=0):
    """8 notes on the 1/8 grid of a 2 s figure (metric_checks and the golden pairs)."""
    step = int(0.125 * SR)
    x = np.zeros(step * 16)
    for k in range(16):
        if k % 2 == 0:
            seg = tone(110 * (1 + (k % 4 == 0)), gate * 0.125)
            x[k * step: k * step + len(seg)] += seg
    return np.roll(x, shift)


def golden_pairs():
    """Every signal pair metric_checks compares: (name, ref, cand, mode, segments)."""
    a = features.Signal(tone(220, 1.5), SR)
    x44 = tone(220, 1.5, sr=44100)
    r = features.Signal(features.resample(x44[:, None], 44100, SR), SR)
    rng = np.random.default_rng(1)
    n1, n2 = rng.standard_normal(SR), rng.standard_normal(SR)
    fig = features.Signal(_figure_signal(0.5), SR)
    on = features.ref_onsets(fig)
    return [
        ("identical", a, a, "note", None),
        ("level", a, features.Signal(tone(220, 1.5) * 0.1, SR), "note", None),
        ("saw-sine", a, features.Signal(tone(220, 1.5, "sine"), SR), "note", None),
        ("slow-attack", a, features.Signal(tone(220, 1.5, attack=0.5), SR), "note", None),
        ("near-attack", a, features.Signal(tone(220, 1.5, attack=0.05), SR), "note", None),
        ("resampled", a, features.Signal(features.fit_audio(r.x / r.gain, len(a.x)), SR), "note", None),
        ("width", features.Signal(np.stack([n1, n2], 1), SR), features.Signal(np.stack([n1, n1], 1), SR), "note", None),
        ("mono-ref", features.Signal(tone(220, 1.0), SR), features.Signal(tone(220, 1.0), SR), "note", None),
        ("figure-same", fig, features.Signal(_figure_signal(0.5), SR), "figure", on),
        ("figure-long", fig, features.Signal(_figure_signal(0.9), SR), "figure", on),
    ]


# Stage-1 part values of golden_pairs(), captured at a9d73bb before stage 2 touched features.py:
# the stage-1 parts must stay identical so old runs' numbers remain comparable.
GOLDEN_STAGE1 = {
    'identical': {'timbreMean': 0.0, 'timbreSeq': 0.0, 'envelope': 0.0},
    'level': {'timbreMean': 6.661338147750939e-16, 'timbreSeq': 1.2735132996464517e-15, 'envelope': 5.327647155348668e-16},
    'saw-sine': {'timbreMean': 50.10866138589998, 'timbreSeq': 50.29996995559244, 'envelope': 0.3783810643192015},
    'slow-attack': {'timbreMean': 0.02951647835916746, 'timbreSeq': 2.935734161215937, 'envelope': 6.565985876631181},
    'near-attack': {'timbreMean': 0.035343476561122744, 'timbreSeq': 0.17255045621616644, 'envelope': 0.8244689202111801},
    'resampled': {'timbreMean': 0.2128676718459333, 'timbreSeq': 0.27164516100914177, 'envelope': 0.0008162863289570177},
    'width': {'timbreMean': 0.2302356658279805, 'timbreSeq': 1.5197881426678819, 'envelope': 0.23810832309276875, 'width': 0.9997440264640036},
    'mono-ref': {'timbreMean': 0.0, 'timbreSeq': 0.0, 'envelope': 0.0},
    'figure-same': {'timbreMean': 0.0, 'segTimbre': 0.0, 'segEnvelope': 0.0, 'articulation': 0.0, 'segments': 8},
    'figure-long': {'timbreMean': 0.11987075104019501, 'segTimbre': 0.5373063984646904, 'segEnvelope': 16.907800419763937, 'articulation': 0.19326923076923075, 'segments': 8},
}


def golden_checks():
    """AC 1d: the stage-1 parts of every metric pair match the numbers captured at a9d73bb."""
    for name, ref, cand, mode, seg in golden_pairs():
        _, parts = features.compare(ref, cand, mode, segments=seg)
        want = GOLDEN_STAGE1[name]
        diff = max(abs(parts.get(k, math.inf) - v) for k, v in want.items())
        check(f"golden stage-1 parts '{name}'", diff <= 1e-9, (diff, {k: parts.get(k) for k in want}))


def metric_checks():
    a = features.Signal(tone(220, 1.5), SR)
    score, parts = features.compare(a, a, "note")
    check("identical scores 0", score < 1e-9, score)
    b = features.Signal(tone(220, 1.5) * 0.1, SR)
    score, _ = features.compare(a, b, "note")
    check("level does not count (RMS-normalised)", score < 1e-6, score)
    sine = features.Signal(tone(220, 1.5, "sine"), SR)
    s_sine, p_sine = features.compare(a, sine, "note")
    check("saw vs sine: timbre differs", p_sine["timbreMean"] > 5.0, p_sine)
    slow = features.Signal(tone(220, 1.5, attack=0.5), SR)
    s_slow, p_slow = features.compare(a, slow, "note")
    check("slow attack: envelope part grows", p_slow["envelope"] > 1.0, p_slow)
    near = features.Signal(tone(220, 1.5, attack=0.05), SR)
    s_near, _ = features.compare(a, near, "note")
    check("closer attack scores lower", s_near < s_slow, (s_near, s_slow))
    # resampling: the same tone at 44.1 kHz against 48 kHz
    x44 = tone(220, 1.5, sr=44100)
    r = features.Signal(features.resample(x44[:, None], 44100, SR), SR)
    score, _ = features.compare(a, features.Signal(features.fit_audio(r.x / r.gain, len(a.x)), SR), "note")
    check("44.1 kHz resampled matches 48 kHz", score < 1.5, score)
    # width: mono vs decorrelated stereo against a stereo reference
    rng = np.random.default_rng(1)
    n1, n2 = rng.standard_normal(SR), rng.standard_normal(SR)
    wide = features.Signal(np.stack([n1, n2], 1), SR)
    mono = features.Signal(np.stack([n1, n1], 1), SR)
    check("decorrelated width ~0", abs(wide.width) < 0.1, wide.width)
    check("mono width 1", abs(mono.width - 1) < 1e-9, mono.width)
    _, pw = features.compare(wide, mono, "note")
    check("width part for a stereo reference", pw.get("width", 0) > 0.8, pw)
    _, pm = features.compare(features.Signal(tone(220, 1.0), SR), features.Signal(tone(220, 1.0), SR), "note")
    check("no width part for a mono reference", "width" not in pm, pm)
    # silent candidate
    score, parts = features.compare(a, features.Signal(np.zeros(len(a.x)), SR), "note")
    check("silent candidate is penalised", score >= 1e3 and parts.get("silent"), score)
    # figure: onsets, articulation, circular alignment
    step = int(0.125 * SR)
    def figure(gate, shift=0):
        x = np.zeros(step * 16)
        for k in range(16):
            if k % 2 == 0:
                seg = tone(110 * (1 + (k % 4 == 0)), gate * 0.125)
                x[k * step: k * step + len(seg)] += seg
        return np.roll(x, shift)
    ref = features.Signal(figure(0.5), SR)
    on = features.ref_onsets(ref)
    check("figure onsets found (8 notes)", len(on) == 8, on)
    check("onsets on the 1/8 grid", all(abs(t - 0.25 * i) < 0.002 for i, t in enumerate(on)), on)
    s_same, p_same = features.compare(ref, features.Signal(figure(0.5), SR), "figure", segments=on)
    s_long, p_long = features.compare(ref, features.Signal(figure(0.9), SR), "figure", segments=on)
    check("figure identical ~0", s_same < 1e-6, s_same)
    check("figure gate difference shows in articulation", p_long["articulation"] > 0.15, p_long)
    shifted = features.Signal(figure(0.5, shift=step), SR)   # notes now on the odd steps
    lag = features.circular_lag(ref, shifted)
    check("circular lag finds the rotation", min((lag + step) % (2 * step), (-lag - step) % (2 * step)) <= 0.011 * SR, lag)
    # signed lag on an asymmetric figure: notes on steps 0, 1, 5 of 16, rendered 3 steps late
    asym = np.zeros(step * 16)
    for k in (0, 1, 5):
        seg = tone(110, 0.06)
        asym[k * step: k * step + len(seg)] += seg
    lag = features.circular_lag(features.Signal(asym, SR), features.Signal(np.roll(asym, 3 * step), SR))
    check("signed circular lag (-3 steps)", abs(lag + 3 * step) <= 0.011 * SR, lag / step)
    check("fit_audio pads silence", features.fit_audio(np.ones((3, 2)), 5)[3:].sum() == 0.0)
    try:
        features.resample(np.zeros((1, 1)), 48000, 8000)
        check("too short to resample refused", False)
    except features.FeatureError:
        check("too short to resample refused", True)
    # window
    try:
        features.clip(np.zeros((SR, 1)), SR, (0.5, 2.0))
        check("window outside the file refused", False)
    except features.FeatureError:
        check("window outside the file refused", True)
    # WAV round trip through jass_measure's reader
    d = tmpdir()
    try:
        p = os.path.join(d, "t.wav")
        features.write_wav(p, SR, np.stack([tone(220, 0.2), -tone(220, 0.2)], 1))
        sr, x = features.load_wav(p)
        check("wav round trip", sr == SR and x.shape == (int(0.2 * SR), 2) and abs(x[100, 0] + x[100, 1]) < 1e-6, x.shape)
    finally:
        shutil.rmtree(d, ignore_errors=True)


# ---- stage 2: attack, motion, width motion (AC 1 a-c as ranking flips) ---------------------

def swept_saw(f0, seconds, cutoff, sr=SR):
    """A saw through a 2-pole low-pass whose cutoff (Hz, one value per sample) moves over time."""
    t = np.arange(int(seconds * sr)) / sr
    x = 2 * ((f0 * t) % 1.0) - 1
    a = 1.0 - np.exp(-2 * np.pi * np.asarray(cutoff, dtype=float) / sr)
    y1 = y2 = 0.0
    out = np.empty_like(x)
    for i in range(len(x)):
        y1 += a[i] * (x[i] - y1)
        y2 += a[i] * (y1 - y2)
        out[i] = y2
    return 0.3 * out * np.minimum(1.0, t / 0.002)


def falling_cutoff(seconds, scale=1.0, sr=SR, hi=3000.0, lo=300.0, fall=0.040):
    t = np.arange(int(seconds * sr)) / sr
    return scale * np.where(t < fall, hi * (lo / hi) ** (t / fall), lo)


def saws(freqs, amps, seconds, sr=SR):
    t = np.arange(int(seconds * sr)) / sr
    return 0.3 * sum(a * (2 * ((f * t) % 1.0) - 1) for f, a in zip(freqs, amps)) * np.minimum(1.0, t / 0.005)


def _scores(ref, cand, notes, weights=None):
    s, p = features.compare(ref, cand, "note", weights, [0.0], notes)
    return s, features.stage1_score(p, "note", weights), p


def stage2_checks():
    # (a) attack brightness: a cutoff falling 3 kHz -> 300 Hz in 40 ms, a 2 s note
    sec = 2.0
    notes = [(0.0, sec)]
    ref = features.Signal(swept_saw(110, sec, falling_cutoff(sec)), SR)
    x = features.Signal(swept_saw(110, sec, falling_cutoff(sec, 0.9)), SR)
    sx, s1x, px = _scores(ref, x, notes)
    ys = []
    for c in range(280, 420, 10):   # no sweep: the constant cutoff closest in mean spectrum
        y = features.Signal(swept_saw(110, sec, np.full(int(sec * SR), float(c))), SR)
        ys.append((_scores(ref, y, notes), c))
    (sy, s1y, py), cy = min(ys, key=lambda v: v[0][2]["timbreMean"])
    check("1a: Y's mean spectrum is closer than X's", py["timbreMean"] < px["timbreMean"], (cy, py["timbreMean"], px["timbreMean"]))
    check("1a: stage 1 prefers Y (no sweep)", s1y < s1x, (s1y, s1x))
    check("1a: stage 2 prefers X (the sweep, 10 % lower)", sx < sy, (sx, sy, px["timbreAttack"], py["timbreAttack"]))
    sec = 3.0
    notes = [(0.0, sec)]
    # attack brightness units: an octave up reads 12 semitones; one silent side reads the cap
    lo, hi = features.Signal(tone(220, 0.5, "sine"), SR), features.Signal(tone(440, 0.5, "sine"), SR)
    check("timbreAttack: an octave reads ~12 semitones", abs(features.timbre_attack(lo, hi, [(0.0, 0.5)]) - 12) < 1.0,
          features.timbre_attack(lo, hi, [(0.0, 0.5)]))
    late = np.concatenate([np.zeros(int(0.2 * SR)), saws([220], [1.0], 0.3)])
    check("timbreAttack: a silent candidate attack counts the cap",
          abs(features.timbre_attack(lo, features.Signal(late, SR), [(0.0, 0.5)]) - features.ATTACK_CAP_ST) < 1e-9)
    check("timbreAttack: silent in both is skipped", features.timbre_attack(features.Signal(late, SR), features.Signal(late, SR),
                                                                           [(0.0, 0.5)]) is None)
    # (b) motion: two saws beating, against the same beat 0.1 / 0.2 Hz off and an in-tune pair
    for rate, xr in ((1.5, 1.6), (3.0, 3.2)):
        ref = features.Signal(saws([220, 220 + rate], [0.5, 0.5], sec), SR)
        x = features.Signal(saws([220, 220 + xr], [0.55, 0.45], sec), SR)
        y = features.Signal(saws([220 + rate / 2], [1.0], sec), SR)
        sx, s1x, px = _scores(ref, x, notes)
        sy, s1y, py = _scores(ref, y, notes)
        check(f"1b {rate} Hz: stage 1 prefers the in-tune pair (or ties within 1 %)", s1y <= 1.01 * s1x, (s1y, s1x))
        check(f"1b {rate} Hz: stage 2 prefers the beating one", sx < sy, (sx, sy, px.get("motion"), py.get("motion")))
        d = features.describe(ref, x, notes)
        band = [b for b in features.MOTION_BANDS if b[0] <= rate < b[1]][0]
        check(f"1b {rate} Hz: strongest motion band holds the beat rate", d["motion"]["ref"][0] == f"{band[0]:g}-{band[1]:g} Hz",
              d["motion"])
    # (c) width motion: hard-panned saws 1.5 Hz apart vs a static decorrelated pair of equal mean correlation
    t = np.arange(int(sec * SR)) / SR
    env = np.minimum(1.0, t / 0.005)
    saw = lambda f, ph=0.0: 0.3 * (2 * ((f * t + ph) % 1.0) - 1) * env   # noqa: E731
    ref = features.Signal(np.stack([saw(220), saw(221.5)], 1), SR)
    x = features.Signal(np.stack([saw(220), saw(221.7)], 1), SR)
    rng = np.random.default_rng(7)
    n1, n2 = (rng.standard_normal(len(t)) * 0.02 * env for _ in range(2))
    y = min((features.Signal(np.stack([saw(220) + n1, saw(220, ph) + n2], 1), SR) for ph in np.linspace(0.15, 0.3, 61)),
            key=lambda s: abs(s.width - ref.width))   # a saw against itself 0.21 periods later: correlation ~0
    check("1c: Y's mean correlation within 0.05 of the reference's", abs(y.width - ref.width) < 0.05, (y.width, ref.width))
    sx, _, px = _scores(ref, x, notes)
    sy, _, py = _scores(ref, y, notes)
    check("1c: stage 1's width cannot tell X from Y (< 0.05)", abs(px["width"] - py["width"]) < 0.05, (px["width"], py["width"]))
    check("1c: widthMotion prefers X", px["widthMotion"] < py["widthMotion"], (px["widthMotion"], py["widthMotion"]))
    check("1c: stage 2 prefers X", sx < sy, (sx, sy))
    # units and skip rules
    am = saws([220], [1.0], sec) * 10 ** (3.0 * np.sin(2 * np.pi * 3.0 * t) / 20)   # 3 dB sine at 3 Hz
    d = features.describe(features.Signal(am, SR), None, notes)
    check("motion unit: a 3 dB sine reads ~3 / sqrt 2 dB at 2.4-3.4 Hz",
          d["motion"]["ref"][0] == "2.4-3.4 Hz" and abs(d["motion"]["ref"][1] - 3 / math.sqrt(2)) < 0.5, d["motion"])
    info = {}
    _, p = features.compare(ref, ref, "note", None, [0.0], [(0.0, 1.0)], info=info)
    check("motion skipped below 1 s held", "motion" not in p and any("motion: skipped" in m for m in info["skipped"]), info)
    _, p = features.compare(ref, ref, "note", None, [0.0], notes, info=info)
    check("motion: 0.6 Hz band skipped in 2.85 s held", any("0.6-0.85 Hz" in m for m in info["skipped"]), info)
    long_ = features.Signal(saws([220, 221.5], [0.5, 0.5], 3.6), SR)   # 3.4 s held: no bin in 0.6-0.85 Hz
    info = {}
    features.compare(long_, long_, "note", None, [0.0], [(0.0, 3.55)], info=info)
    check("motion: a band without a spectrum bin is skipped", any("no spectrum bin" in m and "0.6-0.85 Hz" in m
                                                                   for m in info["skipped"]), info)
    # figure mode, notes 100 ms apart: the next onset is not this note's attack
    tt = np.arange(int(0.3 * SR)) / SR
    first = np.where(tt < 0.1, np.sin(2 * np.pi * 220 * tt), 0.0)
    ra = features.Signal(first + np.where(tt >= 0.1, np.sin(2 * np.pi * 1760 * tt), 0.0), SR)
    ca = features.Signal(first + np.where(tt >= 0.1, np.sin(2 * np.pi * 440 * tt), 0.0), SR)
    _, pf = features.compare(ra, ca, "figure", None, [0.0], [(0.0, 0.1)])
    check("timbreAttack: windows end at the hold end (next onset 100 ms later ignored)", pf["timbreAttack"] < 1e-9, pf)
    check("note windows: a note-off before the start is ignored",
          jass_match.stimulus_note_windows([0.04], {"notes": [{"at": 0.0, "note": 48, "len": 0.02}]}, 1.0) == [(0.04, 1.0)],
          jass_match.stimulus_note_windows([0.04], {"notes": [{"at": 0.0, "note": 48, "len": 0.02}]}, 1.0))
    check("identical: stage-2 parts 0", p["timbreAttack"] < 1e-9 and p["motion"] < 1e-9 and p["widthMotion"] < 1e-9, p)
    c = features.centroid(saws([1000], [1.0], 0.1) * 0 + np.sin(2 * np.pi * 1000 * np.arange(4800) / SR), SR, 0.0, 0.1)
    check("centroid of a 1 kHz sine", abs(c - 1000) < 20, c)
    # note windows from the stimulus
    stim = {"notes": [{"at": 0.0, "note": 48, "len": 0.8}, {"at": 0.0, "note": 52, "len": 1.2}, {"at": 2.0, "note": 48, "len": 0.5}]}
    check("note windows: chord off, next start, clip end",
          jass_match.stimulus_note_windows([0.0, 2.0], stim, 3.0) == [(0.0, 1.2), (2.0, 2.5)], jass_match.stimulus_note_windows([0.0, 2.0], stim, 3.0))
    check("note windows: never past the next start", jass_match.stimulus_note_windows([0.0, 0.5], stim, 3.0)[0] == (0.0, 0.5))
    check("note windows: held to the end", jass_match.stimulus_note_windows([0.0], {"note": 48}, 2.0) == [(0.0, 2.0)])
    check("note windows: no stimulus note -> next start", jass_match.stimulus_note_windows([0.0, 1.0], {"note": 48, "length": 0.3}, 2.0)
          == [(0.0, 0.3), (1.0, 2.0)])
    check("note windows: hold wins", jass_match.stimulus_note_windows([0.0], {"note": 48}, 2.0, [0.1, 5.0]) == [(0.1, 2.0)])


# ---- Story 19.5a: the blueprint (measure, check, show, audition) -----------------------------

C2 = 440.0 * 2 ** ((36 - 69) / 12)


def bl_saw(f0, seconds, amp=0.3, sr=SR):
    """A band-limited saw (additive, harmonics below 20 kHz) of amplitude amp: harmonic h has
    amplitude 2 amp / (pi h), sign (-1)^(h+1)."""
    t = np.arange(int(seconds * sr)) / sr
    x = np.zeros_like(t)
    h = 1
    while h * f0 < 20000.0:
        x += (-1) ** (h + 1) * np.sin(2 * np.pi * h * f0 * t) / h
        h += 1
    return amp * 2.0 / np.pi * x


def lowpass_tv(x, cutoff, q=None, sr=SR):
    """The stage-2 time-varying low-pass (two one-pole stages, cutoff per sample, as swept_saw);
    with q a resonant one: a state-variable low-pass of that Q."""
    cutoff = np.asarray(cutoff, dtype=float)
    out = np.empty_like(x)
    if q is None:
        a = 1.0 - np.exp(-2 * np.pi * cutoff / sr)
        y1 = y2 = 0.0
        for i in range(len(x)):
            y1 += a[i] * (x[i] - y1)
            y2 += a[i] * (y1 - y2)
            out[i] = y2
        return out
    f = 2.0 * np.sin(np.pi * cutoff / sr)
    low = band = 0.0
    for i in range(len(x)):
        low += f[i] * band
        band += f[i] * (x[i] - low - band / q)
        out[i] = low
    return out


def write_run(d, bp, measurements):
    os.makedirs(d, exist_ok=True)
    with open(os.path.join(d, "blueprint.json"), "w", encoding="utf-8") as f:
        json.dump(bp, f)
    with open(os.path.join(d, "measurements.json"), "w", encoding="utf-8") as f:
        json.dump(measurements, f)


def quiet(fn, *args, **kw):
    """fn's return value; its stderr / stdout lines collected instead of printed."""
    lines = []
    old = sys.stderr, sys.stdout
    sys.stderr = sys.stdout = type("W", (), {"write": lambda self, t: lines.append(t), "flush": lambda self: None,
                                             "reconfigure": lambda self, **k: None})()
    try:
        return fn(*args, **kw), "".join(lines)
    finally:
        sys.stderr, sys.stdout = old


EXAMPLE_RUN = os.path.join(HERE, "examples", "blueprint-example")


def blueprint_measure_checks():
    t = np.arange(int(1.5 * SR)) / SR
    saw = bl_saw(C2, 1.5)
    sub = 0.3 * np.sin(np.pi * C2 * t)
    # (a) the octave below, odd multiples of f0 / 2, the octave above
    V, _ = blueprint.analyse(saw + sub, SR, "C2")
    want = 20 * math.log10(0.3 / (2 / math.pi * 0.3))
    for w in ("early", "late"):
        check(f"19.5a 1a: M3.subOctave.{w} within 1 dB of the mixed-in sine", abs(V[f"M3.subOctave.{w}"] - want) < 1.0,
              (V[f"M3.subOctave.{w}"], want))
        check(f"19.5a 1a: M4.oddEnergy.{w} below -50 dB (saw + sine)", V[f"M4.oddEnergy.{w}"] < -50.0, V[f"M4.oddEnergy.{w}"])
    V, _ = blueprint.analyse(np.tanh(2 * (saw + sub)), SR, "C2")
    for w in ("early", "late"):
        check(f"19.5a 1a: M4.oddEnergy.{w} above -35 dB after tanh(2x)", V[f"M4.oddEnergy.{w}"] > -35.0, V[f"M4.oddEnergy.{w}"])
    amp_b = 0.1   # a sine at 2 f0 in phase with the saw's 2nd harmonic (-(0.3 / pi) sin)
    V, _ = blueprint.analyse(saw - amp_b * np.sin(2 * np.pi * 2 * C2 * t), SR, "C2")
    lift = 20 * math.log10((0.3 / math.pi + amp_b) / (0.3 / math.pi))
    V0, _ = blueprint.analyse(saw, SR, "C2")
    check("19.5a 1a: a saw alone reads M3.octaveUp -6 dB", abs(V0["M3.octaveUp.early"] + 6.02) < 0.3, V0["M3.octaveUp.early"])
    for w in ("early", "late"):
        check(f"19.5a 1a: M3.octaveUp.{w} above -6 dB by the mixed-in amount +-1 dB",
              abs(V[f"M3.octaveUp.{w}"] - (-6.02 + lift)) < 1.0, (V[f"M3.octaveUp.{w}"], -6.02 + lift))
    # (b) two saws 3 Hz apart: the beat at 3 k Hz on partial k of the f0 series (grid 2 k)
    V, _ = blueprint.analyse(bl_saw(C2, 2.5) + bl_saw(C2 + 3.0, 2.5), SR, "C2", hold=2.5)
    for k in (1, 2):
        r = V.get(f"M2.motion.k{2 * k}.rateHz")
        check(f"19.5a 1b: AM rate of partial {k} within 0.3 Hz of {3 * k} Hz", r is not None and abs(r - 3 * k) <= 0.3, r)
    d = tmpdir()
    try:
        ref = os.path.join(d, "short.wav")
        features.write_wav(ref, SR, bl_saw(C2, 0.8) + bl_saw(C2 + 3.0, 0.8))
        m = blueprint.measure_to_files(ref, "C2", os.path.join(d, "run"), hold=0.8)
        md = open(os.path.join(d, "run", "measurements.md"), encoding="utf-8").read()
        check("19.5a 1b: a 0.8 s note: rates not measurable below 2.5 Hz",
              abs(m["M2.motion.minRateHz"] - 2.5) < 0.01 and "not measurable below 2.50 Hz" in md, m["M2.motion.minRateHz"])
        check("19.5a measure: --hold and its source recorded", m["M6.envelope.holdEndS"] == 0.8 and m["meta.holdSource"] == "--hold")
        try:
            blueprint.measure_to_files(ref, "C2", os.path.join(d, "run"), hold=0.8)
            check("19.5a measure: an existing measurements.json refused without --force", False)
        except blueprint.UsageError as e:
            check("19.5a measure: an existing measurements.json refused without --force", "--force" in str(e), str(e))
        run_ref = os.path.join(d, "run", "reference.wav")
        code, txt = quiet(blueprint.main, ["measure", "--ref", run_ref, "--note", "C2", "--hold", "0.8",
                                           "--out", os.path.join(d, "run"), "--force"])
        check("19.5a measure: RUN/reference.wav measured again into RUN (--force)", code == 0, txt[:300])
        # a note-off with a release: the hold end is detected at the note-off
        tt = np.arange(int(1.5 * SR)) / SR
        rel = np.where(tt < 0.8, 1.0, np.exp(-(tt - 0.8) / 0.015))
        V, info = blueprint.analyse(bl_saw(C2, 1.5) * rel, SR, "C2")
        check("19.5a measure: hold end detected at the note-off (+-30 ms)", abs(V["M6.envelope.holdEndS"] - 0.8) <= 0.03
              and info["holdSource"] == "detected", V["M6.envelope.holdEndS"])
        # refusals: a silent window, a note above the grid; a short low note marks its late window
        blip = np.zeros(SR)
        blip[: int(0.02 * SR)] = bl_saw(C2, 0.02)
        for name, fn in (("a silent window", lambda: blueprint.analyse(blip, SR, "C2", hold=0.9)),
                         ("a note above the grid", lambda: blueprint.analyse(bl_saw(C2, 1.0), SR, "C9"))):
            try:
                fn()
                check(f"19.5a measure: {name} refused", False)
            except blueprint.UsageError as e:
                check(f"19.5a measure: {name} refused", True, str(e))
        short = os.path.join(d, "low.wav")
        features.write_wav(short, SR, bl_saw(C2 / 2, 1.2))
        ml = blueprint.measure_to_files(short, "C1", os.path.join(d, "low"), hold=0.3)
        mdl = open(os.path.join(d, "low", "measurements.md"), encoding="utf-8").read()
        check("19.5a measure: a late window past the hold end is marked", ml["M1.late.pastHold"] == 1
              and "reaches past" in mdl, ml.get("M1.late.pastHold"))
        check("19.5a measure: a late window inside the hold is not", m["M1.late.pastHold"] == 0)
    finally:
        shutil.rmtree(d, ignore_errors=True)
    # (c) a saw at 220 Hz through the stage-2 time-varying low-pass, 3 kHz -> 300 Hz in 0.3 s
    sec = 1.0
    x = bl_saw(220.0, sec)
    cut = falling_cutoff(sec, fall=0.3)
    V, _ = blueprint.analyse(lowpass_tv(x, cut), SR, "A3")
    for mult in (8, 12, 16, 24, 32):
        k = f"M5.filterSweep.x{mult}"
        check(f"19.5a 1c: {mult} x f0 falls 20 dB within 0.35 s", V.get(k + ".fall20S") is not None and V[k + ".fall20S"] <= 0.35,
              V.get(k + ".fall20S"))
        check(f"19.5a 1c: {mult} x f0: RMS changes less than 6 dB meanwhile", abs(V[k + ".rmsChangeDb"]) < 6.0, V[k + ".rmsChangeDb"])
    Vs, _ = blueprint.analyse(bl_saw(220.0, sec), SR, "A3")
    check("19.5a M5: a static tone has no peaks and no sweep", Vs["M5.peakSweep.detected"] == 0
          and not any(k.startswith("M5.peakSweep.t") for k in Vs)
          and all(Vs[f"M5.filterSweep.x{mm}.hasPeak"] == 0 for mm in (1, 2, 4, 8)), {k: v for k, v in Vs.items() if "hasPeak" in k})
    V, _ = blueprint.analyse(lowpass_tv(x, cut, q=5.0), SR, "A3")
    pts = [V[f"M5.filterSweep.x{mult}.peakS"] for mult in (12, 8, 4, 2, 1)]
    check("19.5a 1c: resonant sweep - peak times increase toward lower partials", all(b > a for a, b in zip(pts, pts[1:])), pts)
    check("19.5a 1c: resonant sweep detected", V["M5.peakSweep.detected"] == 1)
    # (d) pseudo-stereo combs, mono does not
    x = bl_saw(C2, 1.5)
    dly = np.concatenate([np.zeros(int(0.012 * SR)), x])[: len(x)]
    V, _ = blueprint.analyse(np.stack([x + dly, x - dly], 1), SR, "C2")
    Vm, _ = blueprint.analyse(np.stack([x, x], 1), SR, "C2")
    for w in ("early", "late"):
        check(f"19.5a 1d: pseudo-stereo comb spread ({w}) above 4 dB", V[f"M7.stereo.combStd.{w}"] > 4.0, V[f"M7.stereo.combStd.{w}"])
        check(f"19.5a 1d: mono comb spread ({w}) below 1 dB", Vm[f"M7.stereo.combStd.{w}"] < 1.0, Vm[f"M7.stereo.combStd.{w}"])


def blueprint_cli_checks():
    # (f) measure takes no preset and reads no file but --ref, writing only into --out
    for argv in (["measure", "--ref", "x.wav", "--note", "C2", "--preset", "Warm Bite Bass"],
                 ["measure", "--ref", "x.wav", "--note", "C2", "Warm Bite Bass"]):
        try:
            blueprint.parse_args(argv)
            check("19.5a 1f: measure refuses a preset", False, argv)
        except blueprint.UsageError:
            check("19.5a 1f: measure refuses a preset", True)
    check("19.5a 1f: no preset option", not any("preset" in o for o in blueprint.MEASURE_OPTS))
    d = tmpdir()
    try:
        ref = os.path.join(d, "ref.wav")
        t = np.arange(int(1.2 * SR)) / SR
        features.write_wav(ref, SR, np.stack([bl_saw(C2, 1.2) + 0.3 * np.sin(np.pi * C2 * t)] * 2, 1))
        out = os.path.join(d, "run")
        import builtins
        real_open, seen = builtins.open, []

        def spy(path, mode="r", *a, **k):
            seen.append((os.path.abspath(str(path)), mode))
            return real_open(path, mode, *a, **k)
        builtins.open = spy
        try:
            code, _ = quiet(blueprint.main, ["measure", "--ref", ref, "--note", "C2", "--out", out])
        finally:
            builtins.open = real_open
        reads = {p for p, mo in seen if "r" in mo and "+" not in mo}
        writes = {p for p, mo in seen if any(c in mo for c in "wax+")}
        check("19.5a 1f: measure exit 0", code == 0, code)
        check("19.5a 1f: measure reads only --ref", reads == {os.path.abspath(ref)}, reads)
        check("19.5a 1f: measure writes only into --out", writes and all(p.startswith(os.path.abspath(out) + os.sep) for p in writes), writes)
        check("19.5a measure: run folder files", all(os.path.isfile(os.path.join(out, f))
                                                     for f in ("reference.wav", "measurements.json", "measurements.md")))
        code, _ = quiet(blueprint.main, ["measure", "--ref", ref, "--note", "C2", "--out", os.path.join(jass_match.REPO, "tools", "x")])
        check("19.5a measure: --out inside the repo refused", code == 2)
        code, _ = quiet(blueprint.main, ["measure", "--ref", ref, "--note", "H2", "--out", out + "2"])
        check("19.5a measure: a bad note refused", code == 2)
        m = json.load(open(os.path.join(out, "measurements.json"), encoding="utf-8"))
        # (e) check refuses each case of Design 3
        good = {"reference": "reference.wav", "note": "C2",
                "frame": {"modules": {"stereo": True}, "params": {"outputMode": "Pseudo-Stereo"}},
                "lines": [{"id": "low-sine", "claim": "a sine an octave below", "measurements": ["M3.subOctave"],
                           "confidence": "high", "must": True, "modules": {"sub": True},
                           "params": {"subWave": "Sine", "subOctave": "-1 Oct", "subLevel": 0.6},
                           "alternatives": [{"label": "OSC 3", "modules": {"osc3": True},
                                             "params": {"osc3Wave": "Sine", "osc3Freq": 130.81, "osc3Amp": 0.6}}]},
                          {"id": "saw", "claim": "a full series", "measurements": ["M1.late"], "confidence": "medium",
                           "modules": {"osc1": True}, "params": {"osc1Wave": "Sawtooth"},
                           "alternatives": [{"label": "SuperSaw", "params": {"osc1Wave": "SuperSaw"}}]}]}

        def variant(fn):
            bp = json.loads(json.dumps(good))
            fn(bp)
            return bp
        rd = os.path.join(d, "bp")
        write_run(rd, good, m)
        code, txt = quiet(blueprint.main, ["check", rd])
        check("19.5a 1e: a good blueprint passes", code == 0, txt)
        cases = [
            ("no measurements", lambda b: b["lines"][1].pop("measurements"), "no measurements"),
            ("empty measurements", lambda b: b["lines"][1].update(measurements=[]), "no measurements"),
            ("unknown measurement key", lambda b: b["lines"][0].update(measurements=["M3.subOctav"]), "not in measurements.json"),
            ("bad confidence", lambda b: b["lines"][0].update(confidence="certain"), "confidence"),
            ("must alternative enables nothing", lambda b: b["lines"][0]["alternatives"].append(
                {"label": "none", "modules": {}, "params": {"subLevel": 0.3}}), "switch a module on"),
            ("must alternative all off", lambda b: b["lines"][0]["alternatives"].append(
                {"label": "off", "modules": {"osc3": False}, "params": {"osc3Amp": 0.1}}), "switch a module on"),
            ("must default switches no module on", lambda b: b["lines"][0].update(modules={}), "line's default has to switch"),
            ("line module vs later line param", lambda b: b["lines"][1]["params"].update(subOn=True), "name it one way"),
            ("frame param vs line module", lambda b: (b["frame"]["params"].update(osc1On=True)), "name it one way"),
            ("unknown frame key", lambda b: b["frame"].update(modulez={}), "frame: unknown key"),
            ("blueprint note differs", lambda b: b.update(note="C3"), "not the measured one"),
            ("file names collide", lambda b: b["lines"][1].update(id="low sine"), "audition file name"),
            ("duplicate ids", lambda b: b["lines"][1].update(id="low-sine"), "duplicate id"),
            ("alternative identical", lambda b: b["lines"][1]["alternatives"].append(
                {"label": "same", "modules": {"osc1": True}, "params": {"osc1Wave": "Sawtooth"}}), "identical"),
            ("two lines, one param", lambda b: b["lines"][1]["params"].update(subLevel=0.2), "subLevel"),
            ("line and frame, one param", lambda b: b["lines"][1]["params"].update(outputMode="Mono"), "the frame"),
            ("alternative against another line", lambda b: b["lines"][1]["alternatives"][0]["params"].update(subWave="Square"),
             "subWave"),
            ("module switched both ways", lambda b: b["lines"][1]["modules"].update(sub=False), "switches"),
            ("unknown module", lambda b: b["lines"][1]["modules"].update(oscx=True), "unknown module"),
        ]
        for name, fn, needle in cases:
            write_run(rd, variant(fn), m)
            code, txt = quiet(blueprint.main, ["check", rd])
            check(f"19.5a 1e: check refuses - {name}", code == 2 and needle in txt, (code, txt[:300]))
        write_run(rd, variant(lambda b: b["lines"][1]["modules"].update(stereo=True)), m)
        code, txt = quiet(blueprint.main, ["check", rd])
        check("19.5a check: a module two lines switch the same way is shared", code == 0, txt)
        write_run(rd, variant(lambda b: b["lines"][0]["alternatives"].append(
            {"label": "OSC 3 by its switch", "params": {"osc3On": True, "osc3Wave": "Sine"}})), m)
        code, txt = quiet(blueprint.main, ["check", rd])
        check("19.5a check: a must alternative switching its module on by param passes", code == 0, txt)
        mm = dict(m)
        del mm["M6.envelope.holdEndS"]
        write_run(rd, good, mm)
        code, txt = quiet(blueprint.main, ["check", rd])
        check("19.5a check: measurements.json without the hold end refused", code == 2 and "lacks" in txt, txt[:200])
        # the M5 note: printed for a swept measurement without an M5 line, absent with one
        ms = dict(m, **{"M5.peakSweep.detected": 1})
        _, W = blueprint.check_blueprint(good, ms)
        check("19.5a check: M5 sweep without an M5 line -> note", any("peak sweep" in w for w in W), W)
        _, W = blueprint.check_blueprint(variant(lambda b: b["lines"][1]["measurements"].append("M5.peakSweep")), ms)
        check("19.5a check: M5 sweep with an M5 line -> no note", not W, W)
        code, txt = quiet(blueprint.main, ["check", EXAMPLE_RUN])
        check("19.5a 1e: examples/blueprint-example passes check", code == 0, txt)
        ebp, em = blueprint.load_run(EXAMPLE_RUN)
        check("19.5a example: blueprint.md is the current show output",
              open(os.path.join(EXAMPLE_RUN, "blueprint.md"), encoding="utf-8").read() == blueprint.blueprint_md(ebp, em))
        check("19.5a example: a static tone reports no sweep", em["M5.peakSweep.detected"] == 0)
        # show: json -> md round trip
        write_run(rd, good, m)
        code, _ = quiet(blueprint.main, ["show", rd])
        md = open(os.path.join(rd, "blueprint.md"), encoding="utf-8").read()
        check("19.5a show: exit 0", code == 0)
        for needle in ("low-sine (must)", "a sine an octave below", "**Confidence:** high", "OSC 3", "SuperSaw",
                       f"`M3.subOctave.early` {blueprint._fmtv(m['M3.subOctave.early'])}", "`subWave` Sine",
                       "## Open alternatives", "edit the JSON"):
            check(f"19.5a show: blueprint.md names {needle!r}", needle in md)
        write_run(rd, variant(lambda b: b["lines"][0].update(confidence="sure")), m)
        code, _ = quiet(blueprint.main, ["show", rd])
        check("19.5a show: refuses a blueprint check refuses", code == 2)
        # --live against a fake channel: param ids, choice texts, ranges
        live = {"lines": [{"id": "a", "claim": "x", "measurements": ["M3.subOctave"], "confidence": "low",
                           "params": {"osc1Wave": "Square", "filterSlope": 24, "filterCutoff": 900},
                           "alternatives": [{"label": "bad", "params": {"osc1Wave": "Saw", "filterSlope": "36",
                                                                          "filterCutoff": 99999, "nope": 1}}]}]}
        write_run(rd, live, m)
        fake = FakeJass()
        code, txt = quiet(blueprint.main, ["check", rd, "--live"], connect=lambda: fake)
        check("19.5a check --live: bad choice / range / id refused", code == 2 and "'Saw' is not a choice" in txt
              and "'36' is not a choice" in txt and "outside" in txt and "'nope'" in txt, txt[:400])
        check("19.5a check --live: read-only, no session", not fake.session and "param.set" not in fake.calls
              and "session.begin" not in fake.calls, fake.calls)
        live["lines"][0]["alternatives"][0]["params"] = {"osc1Wave": "Sine"}
        write_run(rd, live, m)
        code, txt = quiet(blueprint.main, ["check", rd, "--live"], connect=lambda: FakeJass())
        check("19.5a check --live: a good blueprint passes", code == 0, txt)

        class Dropped(FakeJass):
            def call(self, cmd, args):
                if cmd == "param.get":
                    raise ConnectionResetError("connection reset by peer")
                return super().call(cmd, args)
        code, txt = quiet(blueprint.main, ["check", rd, "--live"], connect=lambda: Dropped())
        check("19.5a check --live: a dropped connection -> exit 1, not bad params", code == 1, (code, txt[:200]))

        def no_port():
            raise jass_match.UsageError("no port: pass --port N or create control.json")
        code, txt = quiet(blueprint.main, ["check", rd, "--live"], connect=no_port)
        check("19.5a check --live: no port -> exit 2, no traceback", code == 2 and "no port" in txt, (code, txt[:200]))
    finally:
        shutil.rmtree(d, ignore_errors=True)


def blueprint_audition_checks():
    """audition against FakeJass: every build from reset, LAYERS pinned, loudness-matched WAVs, report."""
    d = tmpdir()
    try:
        fake = FakeJass()
        fake.values["osc1Wave"] = 2   # Square
        fake.values["filterCutoff"] = 1500.0
        x = fake.render(1.5, [{"at": 0.0, "note": 48, "velocity": 100}, {"at": 1.0, "note": 48, "off": True}])
        ref = os.path.join(d, "ref.wav")
        features.write_wav(ref, SR, np.stack([x, x], 1) * 0.5)
        run = os.path.join(d, "run")
        m = blueprint.measure_to_files(ref, "C3", run, hold=1.0)
        bp = {"lines": [{"id": "wave", "claim": "a square", "measurements": ["M1.late"], "confidence": "medium",
                         "params": {"osc1Wave": "Sawtooth"}, "alternatives": [{"label": "square", "params": {"osc1Wave": "Square"}}]},
                        {"id": "cut", "claim": "a low-pass", "measurements": ["M5.rolloff"], "confidence": "low",
                         "params": {"filterCutoff": 800}, "alternatives": [{"label": "brighter", "params": {"filterCutoff": 1500}}]}]}
        write_run(run, bp, m)

        class Recording(FakeJass):
            def call(self, cmd, args):
                if cmd == "render":
                    self.at_render = getattr(self, "at_render", []) + [dict(self.values)]
                return super().call(cmd, args)
        fake = Recording()
        fake.values["layerALevel"] = 0.0
        code, txt = quiet(blueprint.main, ["audition", run], connect=lambda: fake)
        names = ("default", "wave-alt1", "cut-alt1")
        check("19.5a audition: exit 0, one WAV per build", code == 0 and all(
            os.path.isfile(os.path.join(run, "audition", n + ".wav")) for n in names), (code, txt[:300]))
        check("19.5a audition: no raw render left", not any(f.endswith(".render.wav") for f in os.listdir(os.path.join(run, "audition"))))
        check("19.5a audition: one app.reset per build, session ended", fake.calls.count("app.reset") == 3 and not fake.session
              and fake.calls[-1] == "session.end", fake.calls[-3:])
        got = [(v["osc1Wave"], v["filterCutoff"], v["layerALevel"]) for v in fake.at_render]
        check("19.5a audition: each build's params after its reset (default, wave-alt1, cut-alt1)",
              got == [(1, 800.0, 1.0), (2, 800.0, 1.0), (1, 1500.0, 1.0)], got)
        resets = [i for i, c in enumerate(fake.calls) if c == "app.reset"]
        check("19.5a audition: LAYERS pinned after every reset", all(
            fake.calls[i + 1: i + 3] == ["param.set", "param.set"] for i in resets))
        sr, r = features.load_wav(ref)
        rr = blueprint._rms(r, sr, m["M6.envelope.onsetS"], 1.0)
        for n in names:
            sr2, y = features.load_wav(os.path.join(run, "audition", n + ".wav"))
            yr = blueprint._rms(y, sr2, m["M6.envelope.onsetS"], 1.0)
            check(f"19.5a audition: {n} loudness-matched", abs(20 * math.log10(yr / rr)) < 0.1, (yr, rr))
        md = open(os.path.join(run, "audition.md"), encoding="utf-8").read()
        noisy = FakeJass(init={"subOn": 1})
        code, txt = quiet(blueprint.main, ["audition", run], connect=lambda: noisy)
        md2 = open(os.path.join(run, "audition.md"), encoding="utf-8").read()
        check("19.5a audition: a module INIT leaves on is warned about, on screen and in audition.md", code == 0
              and "'sub' is on" in txt and "'sub' is on" in md2 and "'sub' is on" not in md, (code, txt[:300]))
        shutil.rmtree(os.path.join(run, "audition-1"))
        os.remove(os.path.join(run, "audition-1.md"))
        for needle in ("`wave-alt1.wav`", "line cut: brighter", "## Attack centroids", "subOctave.early", "Filter sweep",
                       "timbreAttack", "remind of the original"):
            check(f"19.5a audition.md names {needle!r}", needle in md)
        # a silent build gets no gain and is marked; a loud one is capped at peak 1.0
        y, g, note = blueprint.loudness_match(np.zeros((100, 2)), SR, 0.1, 0.0, 0.001)
        check("19.5a audition: a silent build gets no gain", g == 1.0 and note.startswith("silent"))
        y, g, note = blueprint.loudness_match(np.full((480, 1), 0.5), SR, 2.0, 0.0, 0.01)
        check("19.5a audition: gain capped at peak 1.0", abs(np.abs(y).max() - 1.0) < 1e-9 and "capped" in note, note)
        with open(os.path.join(run, "audition.md"), "a", encoding="utf-8") as f:
            f.write("maintainer: the default reminds of it\n")
        code, txt = quiet(blueprint.main, ["audition", run], connect=lambda: FakeJass())
        check("19.5a audition: a rerun keeps the previous one (audition-1.md, audition-1/)", code == 0
              and "maintainer: the default" in open(os.path.join(run, "audition-1.md"), encoding="utf-8").read()
              and os.path.isfile(os.path.join(run, "audition-1", "default.wav"))
              and os.path.isfile(os.path.join(run, "audition", "default.wav")), (code, txt[:200]))
        pre = FakeJass()
        write_run(run, dict(bp, lines=bp["lines"] + [{"id": "x", "claim": "x", "measurements": ["M1.late"],
                                                      "confidence": "low", "params": {"nope": 1}}]), m)
        code, txt = quiet(blueprint.main, ["audition", run], connect=lambda: pre)
        check("19.5a audition: live preflight refuses before any session or render", code == 2 and "'nope'" in txt
              and not pre.session and "session.begin" not in pre.calls and pre.renders == 0, (code, pre.calls[-3:]))
        write_run(run, bp, m)

        class Broken(FakeJass):
            def call(self, cmd, args):
                if cmd == "render" and self.renders >= 1:
                    return self.reply(error="the audio device changed during the render")
                return super().call(cmd, args)
        broken = Broken()
        code, txt = quiet(blueprint.main, ["audition", run], connect=lambda: broken)
        check("19.5a audition: a render error -> exit 1, session ended", code == 1 and not broken.session
              and "audio device" in txt, (code, broken.session, txt[:200]))
        os.remove(os.path.join(run, "reference.wav"))
        had = sorted(os.listdir(run))
        code, txt = quiet(blueprint.main, ["audition", run], connect=lambda: FakeJass())
        check("19.5a audition: a missing reference.wav moves nothing", code == 2 and "audition" in had
              and sorted(os.listdir(run)) == had, (code, had, sorted(os.listdir(run))))
        code, txt = quiet(blueprint.main, ["audition", EXAMPLE_RUN], connect=lambda: FakeJass())
        check("19.5a audition: refused for a folder inside the repo", code == 2, txt[:200])
    finally:
        shutil.rmtree(d, ignore_errors=True)


def blueprint_checks():
    blueprint_measure_checks()
    blueprint_cli_checks()
    blueprint_audition_checks()


# ---- rebuild (Story 19.5b) ------------------------------------------------------------------

REBUILD_BP = {"lines": [
    {"id": "low-sine", "claim": "a sine an octave below", "measurements": ["M3.subOctave"], "confidence": "high", "must": True,
     "modules": {"sub": True}, "params": {"subLevel": 0.15},
     "alternatives": [{"label": "stronger", "modules": {"sub": True}, "params": {"subLevel": 0.9}}]},
    {"id": "tone", "claim": "a saw through a low-pass", "measurements": ["M5.rolloff"], "confidence": "medium",
     "modules": {"osc1": True, "filter": True}, "params": {"filterCutoff": 500, "filterSlope": "12"},
     "alternatives": [{"label": "24", "modules": {"osc1": True, "filter": True},
                       "params": {"filterCutoff": 500, "filterSlope": "24"}}]},
    {"id": "nothing", "claim": "a knob the fake ignores", "measurements": ["M2.motion"], "confidence": "low",
     "params": {"noiseAmp": 0.2}},
    {"id": "envelope", "claim": "a held note", "measurements": ["M6.envelope"], "confidence": "medium",
     "modules": {"envelopeadsr": True}, "params": {"sustain": 0.7}}]}
REBUILD_PLAN = {"name": "low-sine", "line": ["low-sine", "tone"],
                "options": [{"label": "SLOPE 12", "modules": {"sub": True}, "params": {"filterSlope": "12"}},
                            {"label": "SLOPE 24", "modules": {"sub": True}, "params": {"filterSlope": "24"}}],
                "space": {"subLevel": [0.1, 0.9], "filterCutoff": [300, 4000, "log"]},
                "limits": {"M3.subOctave.early": 8}, "variants": 4, "minDistance": 4}   # the fake's sounds lie closer than real ones


class RecordingJass(FakeJass):
    """The parameter values at every render."""

    def __init__(self, *a, **k):
        super().__init__(*a, **k)
        self.at_render = []

    def call(self, cmd, args):
        if cmd == "render":
            self.at_render.append(dict(self.values))
        return super().call(cmd, args)


def rebuild_run(d, name="run"):
    """A measured run folder: the fake's own note with SUB 0.5, CUTOFF 1500, SLOPE 24."""
    ref = os.path.join(d, name + "-ref.wav")
    fake = FakeJass()
    fake.values.update(subOn=1, subLevel=0.5, filterCutoff=1500.0, filterSlope=1)
    x = fake.render(0.9, [{"at": 0.0, "note": 48, "velocity": 100}, {"at": 0.7, "note": 48, "off": True}])
    features.write_wav(ref, SR, np.stack([x, x], 1) * 0.5)
    run = os.path.join(d, name)
    m = blueprint.measure_to_files(ref, "C3", run, hold=0.7)
    write_run(run, REBUILD_BP, m)
    return run, m


def rb(run, cmd, *args, fake=None):
    """(exit code, output) of rebuild.py; connecting without a fake is a failure."""
    def connect():
        if fake is None:
            raise AssertionError("connected")
        return fake
    return quiet(rebuild.main, [cmd, run, *[str(a) for a in args]], connect=connect)


def rb_step(run, plan, fake, *args):
    path = os.path.join(run, "plan-in.json")
    with open(path, "w", encoding="utf-8") as f:
        json.dump(plan, f)
    return rb(run, "step", "--plan", path, *args, fake=fake)


def read_text(*parts):
    with open(os.path.join(*parts), encoding="utf-8") as f:
        return f.read()


def rebuild_plan_checks(d):
    run, m = rebuild_run(d, "plans")
    # the story's example plan against a blueprint with its lines
    sine = {"subWave": "Sine", "subOctave": "-1 Oct"}
    osc3 = {"osc3Wave": "Sine", "osc3Freq": 130.81}
    bp = {"lines": [
        {"id": "low-sine", "measurements": ["M3.subOctave"], "must": True, "modules": {"sub": True}, "params": {**sine, "subLevel": 0.8},
         "alternatives": [{"label": "OSC 3", "modules": {"osc3": True}, "params": {**osc3, "osc3Amp": 0.8}}]},
        {"id": "saw", "measurements": ["M1.early"], "modules": {"osc1": True}, "params": {"osc1Amp": 0.5, "osc1UniVoices": 1}},
        {"id": "saturation", "measurements": ["M4.oddEnergy"], "modules": {"distortion": True}, "params": {"distortionDrive": 0.5}},
        {"id": "other", "measurements": ["M5.rolloff"], "modules": {"filter": True}, "params": {"filterReso": 1, "filterDrive": 0}}]}
    good = {"name": "low-sine", "line": ["low-sine", "saw", "saturation"],
            "options": [{"label": "SUB", "modules": {"sub": True, "osc3": False}, "params": dict(sine), "space": {"subLevel": [0.2, 1.0]}},
                        {"label": "OSC 3", "modules": {"sub": False, "osc3": True}, "params": dict(osc3), "space": {"osc3Amp": [0.2, 1.0]}},
                        {"label": "SUB + OSC 3", "modules": {"sub": True, "osc3": True}, "params": {**sine, **osc3},
                         "space": {"subLevel": [0.1, 0.6], "osc3Amp": [0.1, 0.6]}}],
            "space": {"osc1Amp": [0.2, 1.0], "distortionDrive": [0.2, 0.9]},
            "limits": {"M3.subOctave.early": 6, "M3.subOctave.late": 4}, "weights": {"timbreAttack": 0.5}, "variants": 5}
    try:
        p = rebuild.check_plan(good, bp, m)
        check("19.5b plan: the story's example passes, 3 options, 4 knobs in the last", len(p["options"]) == 3
              and [len(o["coords"]) for o in p["options"]] == [3, 3, 4], p)
        p = rebuild.check_plan({k: x for k, x in good.items() if k != "variants"}, bp, m)
        check("19.5b plan: 3 variants and MIN_DISTANCE unless the plan says otherwise", p["variants"] == 3
              and p["minDistance"] == rebuild.MIN_DISTANCE, p)
    except rebuild.UsageError as e:
        check("19.5b plan: the story's example passes", False, str(e))
    cases = [
        ("an id outside the plan's lines (searched)", lambda x: x["space"].update(filterReso=[1, 4]), "'filterReso' is not named"),
        ("an id outside the plan's lines (fixed)", lambda x: x["options"][0]["params"].update(filterDrive=1), "'filterDrive' is not named"),
        ("a module outside the plan's lines", lambda x: [o["modules"].update(filter=True) for o in x["options"]], "'filterOn' is not named"),
        ("an unknown line", lambda x: x["line"].append("nope"), "line 'nope'"),
        ("more than 4 knobs", lambda x: (x["line"].append("other"), x["space"].update(filterReso=[1, 4])), "at most 4"),
        ("a must line the plan does not name, without a limit",
         lambda x: x.update(line=["other"], options=None, space={"filterReso": [1, 4]}, limits={"M8.attack.0_30ms.hz": 50}), "must line"),
        ("a name that ends like an old folder", lambda x: x.update(name="old1"), "moved away"),
        ("a name too long for a folder", lambda x: x.update(name="x" * 41), "at most 40"),
        ("a must line without a limit", lambda x: x.update(limits={}), "must line"),
        ("a must line with only another key's limit", lambda x: x.update(limits={"M8.attack.0_30ms.hz": 50}), "must line"),
        ("an unknown measurement key", lambda x: x["limits"].update({"M3.subOctav.early": 3}), "'M3.subOctav.early' is not a measured"),
        ("a key group as a limit", lambda x: x["limits"].update({"M3.subOctave": 3}), "'M3.subOctave' is not a measured"),
        ("a limit of 0", lambda x: x["limits"].update({"M3.subOctave.late": 0}), "number > 0"),
        ("an option leaving the other's module undefined", lambda x: x["options"][0]["modules"].pop("osc3"), "whether osc3On is on or off"),
        ("the voice count searched", lambda x: x["space"].update(osc1UniVoices=[1, 4]), "voice count"),
        ("a knob fixed and searched", lambda x: x["options"][0]["params"].update(subLevel=0.5), "both fixed and searched"),
        ("a knob in both spaces", lambda x: x["options"][0]["space"].update(osc1Amp=[0, 1]), "by the plan's space too"),
        ("a module switch searched", lambda x: x["space"].update(subOn=[0, 1]), "module switch"),
        ("a bad range", lambda x: x["space"].update(osc1Amp=[1, 0]), "lo < hi"),
        ("more options than variants", lambda x: x.update(variants=2), "needs a place"),
        ("six variants", lambda x: x.update(variants=6), "1 .. 5"),
        ("an unknown weight", lambda x: x.update(weights={"loud": 1}), "unknown part"),
        ("an unknown key", lambda x: x.update(reopen=[]), "unknown key(s) reopen"),
        ("two options of one name", lambda x: x["options"][1].update(label="sub"), "this label"),
        ("nothing to search", lambda x: (x.pop("options"), x.pop("space")), "nothing to search"),
    ]
    for name, fn, needle in cases:
        bad = json.loads(json.dumps(good))
        fn(bad)
        bad = {k: v for k, v in bad.items() if v is not None}
        try:
            rebuild.check_plan(bad, bp, m)
            check(f"19.5b plan refused: {name}", False, "accepted")
        except rebuild.UsageError as e:
            check(f"19.5b plan refused: {name}", needle in str(e), str(e))
    got = rebuild.merged({"modules": {"lfo": True}, "params": {"subOn": False, "x": 1}}, {"sub": True}, {"lfo1On": False})
    check("19.5b merge: an option's switch replaces the state's, however it is named",
          got == {"modules": {"sub": True}, "params": {"x": 1, "lfo1On": False}}, got)
    # a refused plan never connects (rb without a fake); live refusals come before any session
    rb(run, "start", "--build", "default")
    code, txt = rb_step(run, dict(REBUILD_PLAN, limits={}), None)
    check("19.5b step: a refused plan -> exit 2, no connection, no folder", code == 2 and "must line" in txt
          and os.listdir(rebuild.steps_dir(run)) == ["state.json"], (code, txt[:300]))
    flat = {k: v for k, v in REBUILD_PLAN.items() if k != "options"}
    for name, plan, needle in (("a range outside the parameter's", {**flat, "space": {"filterCutoff": [10, 4000]}}, "outside"),
                               ("a range on a choice", {**flat, "space": {"filterSlope": [0, 1]}}, '{"choices": [0, 1]}'),
                               ("an unknown choice", {**flat, "space": {"filterSlope": ["12", "36"]}}, "'36' is not a choice")):
        fake = FakeJass()
        code, txt = rb_step(run, plan, fake, "--budget", 5)
        check(f"19.5b step: {name} refused before the session", code == 2 and needle in txt and "session.begin" not in fake.calls
              and fake.renders == 0 and os.listdir(rebuild.steps_dir(run)) == ["state.json"], (code, txt[:300]))
    # the form that message names works; an int parameter gets whole numbers inside the plan's range
    eng = jass_match.Engine(FakeJass())

    def live(space):
        p = {"options": [{"label": "x", "modules": {}, "params": {}, "coords": jass_match.search_coords(space)}]}
        return rebuild.live_plan_problems(p, {"modules": {}, "params": {}}, eng), p["options"][0]["coords"]
    P, _ = live({"filterSlope": {"choices": [0, 1]}})
    check("19.5b step: two numbers as {\"choices\": [0, 1]} accepted", P == [], P)
    rng = lambda: np.random.default_rng(1)   # noqa: E731
    for lo, hi, want in ((1.3, 3.7, [2, 3]), (1, 4, [1, 2, 3, 4])):
        P, coords = live({"bitcrushBits": [lo, hi]})
        got = [x["bitcrushBits"] for x in rebuild.points(coords, 60, rng())]
        check(f"19.5b points: an int in {lo} .. {hi} is whole, distinct and in range", P == [] and sorted(got) == want
              and all(isinstance(x, int) for x in got), got)
    P, _ = live({"bitcrushBits": [2.2, 2.8]})
    check("19.5b step: an int range without a whole number refused", len(P) == 1 and "no whole number" in P[0], P)


def rebuild_step_checks(d):
    run, m = rebuild_run(d)
    sdir = rebuild.steps_dir(run)
    state = lambda: json.loads(read_text(sdir, "state.json"))   # noqa: E731
    code, txt = rb_step(run, REBUILD_PLAN, None)
    check("19.5b step: before start refused", code == 2 and "start RUN" in txt, txt[:200])
    code, txt = rb(run, "start", "--build", "nope")
    check("19.5b start: an unknown build refused, the builds named", code == 2 and "low-sine-alt1" in txt, txt[:200])
    code, txt = rb(run, "start", "--build", "default", "--note", "close")
    st0 = state()
    _, _, mods, pars = blueprint.builds(REBUILD_BP)[0]
    check("19.5b start: the build's modules and params in full, the note kept", code == 0 and st0["modules"] == mods
          and st0["params"] == pars and st0["history"][0]["note"] == "close", st0)
    check("19.5b start: a second start refused", rb(run, "start", "--build", "default")[0] == 2)
    check("19.5b back: nothing to undo refused", rb(run, "back")[0] == 2)
    check("19.5b pick: without a step refused", rb(run, "pick", 1)[0] == 2)
    fake = FakeJass()
    fake.session = True
    code, txt = rb_step(run, REBUILD_PLAN, fake)
    check("19.5b step: refused while a session is open, which stays open", code == 2 and "session is open" in txt and fake.session
          and fake.renders == 0 and os.listdir(sdir) == ["state.json"], (code, txt[:200]))

    # step 1: two options; INIT leaves REVERB (named by no line) and OSC 1 (named) on
    fake = RecordingJass(init={"reverbOn": 1})
    fake.values["layerALevel"] = 0.0
    picked, real_choose = [], rebuild.choose

    def spy(*a):
        out = real_choose(*a)
        picked.append(out[0])
        return out
    rebuild.choose = spy
    try:
        code, txt = rb_step(run, REBUILD_PLAN, fake, "--budget", 41, "--seed", 3)
    finally:
        rebuild.choose = real_choose
    f1 = os.path.join(sdir, "step-1-low-sine")
    check("19.5b step: exit 0, the budget kept, session ended", code == 0 and fake.renders == 41 and not fake.session
          and fake.calls[-1] == "session.end", (code, fake.renders, txt[:400]))
    v = json.loads(read_text(f1, "variants.json"))
    vs = v["variants"]
    files = set(os.listdir(f1))
    check("19.5b step: its files, no render left", files == {"candidates.csv", "plan.json", "step.md", "step-details.md", "variants.json",
                                                             "reference.wav", "compare-all.wav"}
          | {f"{x}-{k}.wav" for k in range(len(vs)) for x in ("variant", "compare")}, files)
    rows = list(csv.DictReader(read_text(f1, "candidates.csv").splitlines()))
    check("19.5b step: candidates.csv has every render, the state first", len(rows) == 41 and rows[0]["option"] == "current state"
          and all(r["M3.subOctave.early"] and r["score"] for r in rows), rows[:1])
    check("19.5b step: the same number of points per option", [sum(r["option"] == o for r in rows) for o in ("SLOPE 12", "SLOPE 24")]
          == [20, 20])
    best = min(float(r["score"]) for r in rows[1:])
    check("19.5b step: the best candidate is closer than the state", best < 0.5 * float(rows[0]["score"]), (rows[0]["score"], best))
    check("19.5b step: LAYERS pinned, every render from reset + state", all(x["layerALevel"] == 1.0 and x["noiseAmp"] == 0.2
                                                                           for x in fake.at_render))
    options = {x["option"] for x in vs[1:]} | {x["option"] for x in v["leftOut"]}
    check("19.5b step: every option is a variant or named as left out", options == {"SLOPE 12", "SLOPE 24"} and len(vs) >= 3,
          (options, v["leftOut"], len(vs)))
    dd = v["distances"]
    check("19.5b step: every pairwise distance >= minDistance, variant-0 included", len(dd) == len(vs) and all(
        dd[a][b] >= REBUILD_PLAN["minDistance"] for a in range(len(vs)) for b in range(len(vs)) if a != b), dd)
    check("19.5b step: the variants lie inside the limits", all(not x["missed"] for x in vs[1:]), vs)
    half = {}
    for o in ("SLOPE 12", "SLOPE 24"):
        inside = sorted(float(r["score"]) for r in rows if r["option"] == o and r["inside"] == "yes")
        half[o] = inside[(len(inside) + 1) // 2 - 1] if inside else 0.0
    check("19.5b step: each from the better half of its own option", all(x["score"] <= half[x["option"]] * (1 + 1e-5) for x in vs[1:]), half)
    md, det = read_text(f1, "step.md"), read_text(f1, "step-details.md")
    check("19.5b step.md: files, lowest partial, choice; nothing of what a variant is", all(
        x in md for x in ("variant-1.wav", "reference.wav", "carry 65 Hz", "Choice (a number")) and not any(
        x in md for x in ("subLevel", "score", "filterCutoff")), md)
    check("19.5b step-details.md: knobs, limits, centroids, distances", all(
        x in det for x in ("`subLevel` 0.15 ->", "`M3.subOctave.early` | +-8", "M8.attack.0_30ms.hz", "## Distances")), det)
    check("19.5b step: a module INIT leaves on and no line names is warned about", "'reverb' is on" in txt and "'reverb' is on" in md
          and "reverb (left on by INIT" in md and "'osc1'" not in md, md)
    check("19.5b step: state.json untouched", state() == st0)
    ref = blueprint.RefNote(run, m, SR)
    order = [x["candidate"] for x in vs]
    check("19.5b step: the numbers are shuffled, not the selection order", sorted(order) == sorted(picked[0]) and order != picked[0]
          and order[0] == 0, (order, picked))
    for x in vs:   # the file holds what variants.json says
        again = FakeJass()
        again.values = dict(fake.at_render[x["candidate"]])
        y = again.render(ref.seconds, ref.events) * x["gain"]
        got = features.load_wav(os.path.join(f1, x["file"]))[1]
        check(f"19.5b step: {x['file']} is its candidate's render times its gain", got.shape == (len(y), 2)
              and np.abs(got - y[:, None]).max() < 1e-5, x["candidate"])
    wavs = [features.load_wav(os.path.join(f1, x))[1] for x in ["reference.wav"] + [x["file"] for x in vs]]
    gap = np.zeros((int(rebuild.GAP_S * SR), 2))
    got = features.load_wav(os.path.join(f1, "compare-1.wav"))[1]
    want = np.concatenate([wavs[0], gap, wavs[2], gap, wavs[0], gap, wavs[2]])
    check("19.5b step: compare-1.wav is reference, variant 1, twice", got.shape == want.shape and np.abs(got - want).max() < 1e-6)
    got = features.load_wav(os.path.join(f1, "compare-all.wav"))[1]
    want = np.concatenate([y for x in wavs for y in (x, gap)] + [wavs[0]])
    check("19.5b step: compare-all.wav is reference, every variant, reference", got.shape == want.shape and np.abs(got - want).max() < 1e-6)
    lev = []
    for name in ["reference.wav"] + [x["file"] for x in vs]:
        x = features.load_wav(os.path.join(f1, name))[1]
        lev.append(20 * math.log10(rebuild.band_rms(x, SR, ref.f0, ref.onset, ref.hold)))
        check(f"19.5b step: {name} does not clip", np.abs(x).max() < 1.0)
    check("19.5b step: every file at the same level above 0.75 x f0", max(lev) - min(lev) < 0.05, lev)

    code, txt = rb_step(run, REBUILD_PLAN, None)
    check("19.5b step: without a pick refused", code == 2 and "no pick yet" in txt, txt[:200])
    check("19.5b pick: an unknown number refused", rb(run, "pick", 9)[0] == 2)
    check("19.5b pick none: needs a note", rb(run, "pick", "none")[0] == 2)
    check("19.5b step.md: the current state misses the must limit but asks for no --accept-must", vs[0]["missed"][0]["must"]
          and "misses a limit" in md and "--accept-must" not in md, md)
    check("19.5b pick 0: keeps the state without --accept-must", rb(run, "pick", 0)[0] == 0 and rebuild.sound(state()) == rebuild.sound(st0))
    rb(run, "back")
    # pick, replayed with load
    code, txt = rb(run, "pick", 2, "--note", "warmer")
    st1 = state()
    e = st1["history"][-1]
    check("19.5b pick: the variant is the state, the history says what and why", code == 0
          and st1["params"] == {**st0["params"], **vs[2]["values"], "filterSlope": vs[2]["option"][-2:]}
          and e["note"] == "warmer" and e["pick"] == 2 and e["values"] == vs[2]["values"] and e["plan"] == REBUILD_PLAN, st1)
    live = FakeJass(init={"reverbOn": 1}, presets=("Taken",))
    live.values.update(filterReso=9.0, layerMode=2)
    code, txt = rb(run, "load", "--save", "taken.jass", fake=live)
    check("19.5b load: an existing preset name refused before the session", code == 2 and "session.begin" not in live.calls, txt[:200])
    code, txt = rb(run, "load", "--save", "My Bass", fake=live)
    check("19.5b load: state.json sets the params the variant was rendered with, session open, saved", code == 0 and live.session
          and live.values == fake.at_render[vs[2]["candidate"]] and "My Bass" in live.saved, (code, txt[:200]))
    check("19.5b load: refused while a session is open", rb(run, "load", fake=live)[0] == 2 and live.session)
    code, txt = rb(run, "load", "--end", fake=live)
    check("19.5b load --end closes it", code == 0 and not live.session, txt)
    check("19.5b step --redo: nothing to redo after a pick", rb_step(run, REBUILD_PLAN, None, "--redo")[0] == 2)

    class NoSave(FakeJass):
        def call(self, cmd, args):
            return self.reply(error="disk full") if cmd == "preset.save" else super().call(cmd, args)
    live = NoSave()
    check("19.5b load: a failed save ends the session", rb(run, "load", "--save", "x", fake=live)[0] == 1 and not live.session)

    # back, another variant of the same step
    check("19.5b back: the starting build again, the pick stays in the history", rb(run, "back")[0] == 0
          and rebuild.sound(state()) == rebuild.sound(st0) and state()["history"][-1].get("undone"))
    check("19.5b pick: another variant after back, without rendering", rb(run, "pick", 1)[0] == 0
          and state()["params"]["subLevel"] == vs[1]["values"]["subLevel"])

    # step 2: nothing changes the sound -> variant-0 and the reason; then none
    dull = {"name": "nothing", "line": ["nothing"], "space": {"noiseAmp": [0, 1]}, "limits": {"M3.subOctave.early": 8}}
    code, txt = rb_step(run, dull, FakeJass(), "--budget", 6)
    f2 = os.path.join(sdir, "step-2-nothing")
    v2 = json.loads(read_text(f2, "variants.json"))
    check("19.5b step: a space that changes nothing gives variant-0 and says why", code == 0 and len(v2["variants"]) == 1
          and os.path.isfile(os.path.join(f2, "variant-0.wav")) and "changes the sound" in read_text(f2, "step.md")
          and "changes the sound" in txt, (code, txt[:300]))
    before = rebuild.sound(state())
    code, _ = rb(run, "pick", "none", "--note", "still dull")
    check("19.5b pick none: the state stays, the note is kept", code == 0 and rebuild.sound(state()) == before
          and state()["history"][-1]["kind"] == "none" and state()["history"][-1]["note"] == "still dull")
    rb(run, "back")
    check("19.5b back: undoes a none, its step is open again", len(rebuild.answers(state())) == 1 and rb_step(run, dull, None)[0] == 2)
    rb(run, "back")
    rb(run, "pick", 2)   # step 1 answered differently: step 2 was rendered from another state
    for k in (("0",), ("none", "--note", "x")):
        code, txt = rb(run, "pick", *k)
        check(f"19.5b pick {k[0]}: a step rendered from another state refused", code == 2 and "another state" in txt, txt[:200])
    code, txt = rb_step(run, dull, FakeJass(), "--budget", 3, "--redo")
    names = sorted(os.listdir(sdir))
    check("19.5b step --redo: the old folder moves to -old1, the history follows", code == 0 and "step-2-nothing-old1" in names
          and "step-2-nothing" in names and any(x.get("folder") == "step-2-nothing-old1" for x in state()["history"]), names)
    check("19.5b step --redo again: -old2", rb_step(run, dull, FakeJass(), "--budget", 3, "--redo")[0] == 0
          and "step-2-nothing-old2" in os.listdir(sdir))

    # the same seed gives the same variants
    run2 = rebuild_run(d, "same")[0]
    rb(run2, "start", "--build", "default")
    rb_step(run2, REBUILD_PLAN, FakeJass(init={"reverbOn": 1}), "--budget", 41, "--seed", 3)
    w = json.loads(read_text(run2, "steps", "step-1-low-sine", "variants.json"))
    check("19.5b step: the same seed gives the same variants", [(x["number"], x["candidate"], x["values"]) for x in w["variants"]]
          == [(x["number"], x["candidate"], x["values"]) for x in vs])


def rebuild_small_steps(d):
    """Small steps on one run folder: weights, numbering, a failing session.end, early stops, open files."""
    run, m = rebuild_run(d, "small")
    sdir = rebuild.steps_dir(run)
    f1 = os.path.join(sdir, "step-1-low-sine")
    rb(run, "start", "--build", "default")
    keep = read_text(sdir, "state.json")

    def variants():
        return json.loads(read_text(f1, "variants.json"))["variants"]

    class NoEnd(FakeJass):
        def call(self, cmd, args):
            return self.reply(error="the editor is gone") if cmd == "session.end" else super().call(cmd, args)
    code, txt = rb_step(run, REBUILD_PLAN, NoEnd(), "--budget", 7)
    check("19.5b step: a failing session.end -> exit 1, said so, the variants are there", code == 1 and "send it by hand" in txt
          and len(variants()) >= 2, (code, txt[:300]))
    plain = variants()
    code, _ = rb_step(run, dict(REBUILD_PLAN, weights={"timbreAttack": 5}), FakeJass(), "--budget", 7, "--redo")
    ref = blueprint.RefNote(run, m, SR)
    state0 = features.Signal(features.load_wav(os.path.join(f1, "variant-0.wav"))[1], SR)
    want = ref.compare(ref.signal, state0, {"timbreAttack": 5})[0]
    check("19.5b step: the plan's weights are in the score", code == 0 and abs(variants()[0]["score"] - want) < 0.01
          and abs(want - plain[0]["score"]) > 0.1, (variants()[0]["score"], want, plain[0]["score"]))
    seats = set()
    for text in "abcdef":
        rb_step(run, dict(REBUILD_PLAN, comment=text), FakeJass(), "--budget", 7, "--redo")
        seats.add(min(variants()[1:], key=lambda x: x["score"])["number"])
        if len(seats) > 1:
            break
    check("19.5b step: the best-scoring variant's number differs from plan to plan", len(seats) > 1, seats)
    a = [rebuild.numbering(5, *x) for x in ((1, 1, {"n": 1}, {}), (2, 1, {"n": 1}, {}), (1, 2, {"n": 1}, {}), (1, 1, {"n": 2}, {}),
                                            (1, 1, {"n": 1}, {"x": 1}), (1, 1, {"n": 1}, {}))]
    check("19.5b numbering: seed, step, plan and state all count, the same inputs repeat", a[0] == a[5]
          and all(x != a[0] for x in a[1:5]), a)

    # a silent state, a wrong layer focus: stopped at once, the step as if not run (the old folder is back)
    class Mute(FakeJass):
        def render(self, seconds, events):
            return super().render(seconds, events) * 0.0
    wrong = FakeJass()
    wrong.layer_focus = 1
    had = sorted(os.listdir(sdir))
    for name, fake, needle, n in (("a silent current state", Mute(), "renders silence", 1), ("layer focus B", wrong, "layer focus is B", 0)):
        code, txt = rb_step(run, REBUILD_PLAN, fake, "--budget", 7, "--redo")
        check(f"19.5b step: {name} stops at once, exit 2, session ended", code == 2 and needle in txt and fake.renders == n
              and not fake.session and "session.end" in fake.calls, (code, txt[:300], fake.renders))
        check(f"19.5b step: {name} leaves no folder, the old one is back", sorted(os.listdir(sdir)) == had
              and read_text(sdir, "state.json") == keep, os.listdir(sdir))
    check("19.5b pick: the step --redo put back can still be picked", rb(run, "pick", 0)[0] == 0 and rb(run, "back")[0] == 0)

    # a WAV open in a player: the rename and the clean-up
    def locked(*a, **k):
        raise PermissionError(13, "in use")
    real = os.rename
    os.rename = locked
    try:
        fake = FakeJass()
        code, txt = rb_step(run, REBUILD_PLAN, fake, "--budget", 7, "--redo")
    finally:
        os.rename = real
    check("19.5b step --redo: a folder in use names the player, no session", code == 2
          and "close the player that holds a file of step-1-low-sine" in txt and "session.begin" not in fake.calls, (code, txt[:300]))
    real_details, real_remove, tried = rebuild.details_md, os.remove, []

    def broken(*a):
        raise OSError("disk full")

    def remove(path, *a, **k):
        tried.append(os.path.basename(path))
        if os.path.basename(path) == "variant-0.wav":
            locked()
        return real_remove(path, *a, **k)
    rebuild.details_md, os.remove = broken, remove
    try:
        code, txt = rb_step(run, REBUILD_PLAN, FakeJass(), "--budget", 7, "--redo")
    finally:
        rebuild.details_md, os.remove = real_details, real_remove
    left = sorted(os.listdir(f1))
    check("19.5b step: the clean-up goes on past an open file and keeps the original error", code == 1 and "disk full" in txt
          and "variant-0.wav" in left and "variant-1.wav" not in left and "candidates.csv" in left, (code, txt[:300], left))
    check("19.5b pick: that torn step refused", rb(run, "pick", 0)[0] == 2 and rb(run, "pick", "none", "--note", "x")[0] == 2)
    # the device at another rate than the reference: the reference's own settings score near zero
    fake = FakeJass(sr=44100)
    fake.values.update(subOn=1, subLevel=0.5, filterCutoff=1500.0, filterSlope=1)
    ref = blueprint.RefNote(run, m, 44100)
    x = ref.render(jass_match.Engine(fake), os.path.join(d, "r44.wav"))
    score = ref.compare(ref.signal, features.Signal(x, 44100))[0]
    check("19.5b: a 44.1 kHz device against a 48 kHz reference, the same sound scores near zero", len(x) == len(ref.x) == round(0.9 * 44100)
          and score < 0.5, score)


def rebuild_failure_checks(d):
    # a space outside a must line's limit: offered, marked, picked only with --accept-must --note
    run, _ = rebuild_run(d, "must")
    sdir = rebuild.steps_dir(run)
    rb(run, "start", "--build", "default")
    far = {"name": "far", "line": ["low-sine"], "space": {"subLevel": [0.0, 0.05]}, "limits": {"M3.subOctave.late": 2}, "minDistance": 0.1}
    code, txt = rb_step(run, far, FakeJass(), "--budget", 5)
    f1 = os.path.join(sdir, "step-1-far")
    v = json.loads(read_text(f1, "variants.json"))["variants"]
    check("19.5b step: no candidate inside the limits -> the nearest offered and marked", code == 0 and len(v) == 2
          and v[1]["missed"][0]["must"] and v[1]["values"]["subLevel"] > 0.03
          and "variant-1.wav` - **misses a limit**" in read_text(f1, "step.md"), (code, txt[:300], v[1:]))
    keep = read_text(sdir, "state.json")
    code, txt = rb(run, "pick", 1)
    check("19.5b pick: a missed must limit refused", code == 2 and "--accept-must" in txt and read_text(sdir, "state.json") == keep, txt[:200])
    check("19.5b pick: --accept-must without a note refused", rb(run, "pick", 1, "--accept-must")[0] == 2)
    check("19.5b pick: --accept-must with a note taken and recorded", rb(run, "pick", 1, "--accept-must", "--note", "less bass")[0] == 0
          and rebuild.load_state(run)["history"][-1]["acceptedMust"] == ["M3.subOctave.late"])
    rows = [{"option": o, "score": s, "silent": False, "missed": []} for o, s in
            [("s", 9), ("a", 1), ("a", 2), ("a", 3), ("a", 4), ("b", 10), ("b", 11), ("c", 5)]]

    class Line:   # candidates on a line: the distance is |difference|
        at = [0, 4, 8, 6, 99, 20, 30, 0.5]

        def keep(self, i):
            pass

        def to(self, i, others):
            return [abs(self.at[i] - self.at[j]) for j in others]
    plan = {"options": [{"label": x} for x in "abc"], "variants": 5, "minDistance": 1.5}
    chosen, left = rebuild.choose(rows, plan, Line())
    near = Line()
    near.at = [0, 0.5, 1.0, 1.2, 7, 20, 30, 0.5]   # option a: its best three are too near, the fourth is not
    c2, l2 = rebuild.choose(rows, plan, near)
    check("19.5b choose: an option's seat goes to its best candidate that keeps the distance", 4 in c2 and not {1, 2, 3} & set(c2)
          and [x[0] for x in l2] == ["c"], (c2, l2))
    quiet_rows = [dict(r, silent=r["option"] == "b" or i == 1) for i, r in enumerate(rows)]
    c3, l3 = rebuild.choose(quiet_rows, plan, Line())
    check("19.5b choose: silent candidates never chosen, an all-silent option named", 2 in c3 and not {1, 5, 6} & set(c3)
          and ("b", "every candidate was silent", "") in l3, (c3, l3))
    check("19.5b choose: every option's best, then farthest-point in the better half of its own option", chosen == [0, 1, 5, 2], chosen)
    check("19.5b choose: an option too near the state is left out with the reason", [x[0] for x in left] == ["c"]
          and "current state" in left[0][1], left)
    v = rebuild.misses({}, {"M3.subOctave.late": 2}, {"M3.subOctave.late": 1.0}, REBUILD_BP)
    check("19.5b limits: a key the candidate does not have counts as outside", len(v) == 1 and v[0]["value"] is None and v[0]["must"])

    # a render error, Ctrl+C: session ended, state and candidates.csv kept, exit 1, --redo afterwards
    class Broken(FakeJass):
        def call(self, cmd, args):
            if cmd == "render" and self.renders >= 3:
                return self.reply(error="the audio device changed during the render")
            return super().call(cmd, args)
    run = rebuild_run(d, "fail")[0]
    sdir = rebuild.steps_dir(run)
    rb(run, "start", "--build", "default")
    keep = read_text(sdir, "state.json")
    f1 = os.path.join(sdir, "step-1-low-sine")
    for name, fake, extra in (("a render error", Broken(), ()), ("Ctrl+C", FakeJass(interrupt_at=4), ("--redo",))):
        code, txt = rb_step(run, REBUILD_PLAN, fake, "--budget", 9, *extra)
        lines = read_text(f1, "candidates.csv").strip().splitlines()
        check(f"19.5b step: {name} -> exit 1, session ended", code == 1 and not fake.session and "session.end" in fake.calls, (code, txt[:200]))
        check(f"19.5b step: {name} keeps state.json and candidates.csv, writes no variants", read_text(sdir, "state.json") == keep
              and len(lines) == 4 and sorted(os.listdir(f1)) == ["candidates.csv", "plan.json"], (lines, os.listdir(f1)))
        for k in (("0",), ("none", "--note", "x")):
            code, txt = rb(run, "pick", *k)
            check(f"19.5b pick {k[0]}: after {name} refused", code == 2 and "interrupted" in txt, txt[:200])
        check(f"19.5b step: after {name} only with --redo", rb_step(run, REBUILD_PLAN, None)[0] == 2)

    # the ear distance: loud parts count, quiet ones hardly, the level not at all
    t = np.arange(SR) / SR
    tones = lambda *a: sum(g * np.sin(2 * np.pi * f * t) for f, g in a)   # noqa: E731
    pat = lambda x: features.ear_pattern(np.stack([x, x], 1), SR)   # noqa: E731
    base = pat(tones((200, 0.3), (1000, 0.1)))
    loud = features.ear_distance(base, pat(tones((200, 0.3), (1000, 0.4))))
    faint = features.ear_distance(base, pat(tones((200, 0.3), (1000, 0.1), (5000, 0.0001))))
    check("19.5b ear distance: a faint extra partial (-60 dB) counts far less than a loud change", faint < 0.25 * loud, (faint, loud))
    check("19.5b ear distance: symmetric, zero for the same sound at another level", features.ear_distance(
        base, pat(2 * tones((200, 0.3), (1000, 0.1)))) < 1e-6 and loud == features.ear_distance(
        pat(tones((200, 0.3), (1000, 0.4))), base))
    # a module the blueprint only names in an alternative, but INIT leaves on: heard, so warned about
    eng = jass_match.Engine(FakeJass(init={"osc1On": 1, "subOn": 1}))
    eng.call("session.begin")
    blueprint.set_build(eng, {"filter": True}, {})
    on, warn = blueprint.modules_on(eng, {"filter": True}, {})
    check("19.5b modules: what INIT leaves on and the sound does not set is warned about, a set one is not",
          any("'sub'" in w for w in warn) and any("'osc1'" in w for w in warn) and not any("'filter'" in w for w in warn), (on, warn))
    blueprint.set_build(eng, {"osc1": True, "sub": False}, {})
    check("19.5b modules: switched on or off by the sound - no warning", not any(
        "'sub'" in w or "'osc1'" in w for w in blueprint.modules_on(eng, {"osc1": True, "sub": False}, {})[1]))

    # loudness: two sounds that differ only in the low sine
    ref = blueprint.RefNote(run, blueprint.load_run(run)[1], SR)
    out = []
    for level in (0.1, 1.0):
        fake = FakeJass()
        fake.values.update(subOn=1, subLevel=level)
        x = fake.render(0.9, ref.events)
        out.append(np.stack([x, x], 1))
    _, gains, ok = rebuild.match_loudness(out, ref)
    check("19.5b loudness: only the low sine differs -> the same gain (0.1 dB)", abs(20 * math.log10(gains[1] / gains[2])) < 0.1, gains)
    check("19.5b loudness: the held RMS alone would have moved it by > 3 dB", abs(20 * math.log10(
        blueprint._rms(out[0], SR, ref.onset, ref.hold) / blueprint._rms(out[1], SR, ref.onset, ref.hold))) > 3.0)
    check("19.5b loudness: both matched", ok == [True] * 3, ok)
    # almost nothing above 0.75 x f0: its own gain, the others keep at least -12 dB; nothing at all: gain 1
    t = np.arange(len(ref.x)) / SR
    low = 0.3 * np.sin(np.pi * ref.f0 * t)[:, None] * [[1.0, 1.0]]
    fade = np.sin(np.pi * t / t[-1])[:, None] ** 2
    audio, gains, ok = rebuild.match_loudness([out[0], low + 1e-4 * out[0], low * fade], ref)
    check("19.5b loudness: a near-empty band costs the others at most 12 dB and is flagged", abs(20 * math.log10(gains[0]) + 12) < 0.01
          and ok[:3] == [True, True, False] and all(np.abs(x).max() < 1.0 for x in audio), (gains, ok))
    audio, gains, ok = rebuild.match_loudness([out[0], low * 0.0], ref)
    check("19.5b loudness: a file whose band is silent keeps gain 1, flagged", abs(gains[2] / gains[0] - 1.0) < 1e-9 and ok == [True, True, False],
          (gains, ok))
    res = {"step": 1, "name": "x", "variants": [{"number": k, "file": f"variant-{k}.wav", "missed": [], "matched": k == 0} for k in (0, 1)],
           "referenceMatched": True, "leftOut": [], "warnings": [], "modulesOn": []}
    check("19.5b step.md: a file that is not loudness-matched is marked", [("not loudness-matched" in x) for x in rebuild.step_md(
        res, blueprint.load_run(run)[1]).splitlines() if x.startswith("- `")] == [False, False, True])
    ref.x = ref.x * 4
    audio, gains, ok = rebuild.match_loudness(out, ref)
    check("19.5b loudness: no file clips, the reference shares the common gain", all(np.abs(x).max() < 1.0 for x in audio) and gains[0] < 1.0, gains)

    inside = os.path.join(HERE, "examples", "blueprint-example")
    for argv in (("start", "--build", "default"), ("pick", 1), ("back",), ("load",), ("step", "--plan", "x.json")):
        code, txt = rb(inside, argv[0], *argv[1:])
        check(f"19.5b {argv[0]}: a run folder inside the repo refused", code == 2 and "outside the repo" in txt, txt[:200])
    for argv in ([], ["go", run], ["pick", run], ["pick", run, "x"], ["step", run], ["start", run], ["back", run, "--note", "x"],
                 ["step", run, "--plan", "x", "--budget", "0"], ["load", run, "--end", "--save", "x"]):
        check(f"19.5b CLI refuses {argv[:1] + argv[2:]}", quiet(rebuild.main, argv)[0] == 2)


def rebuild_checks():
    t = time.time()
    d = tmpdir()
    try:
        rebuild_plan_checks(d)
        rebuild_step_checks(d)
        rebuild_small_steps(d)
        rebuild_failure_checks(d)
    finally:
        shutil.rmtree(d, ignore_errors=True)
    print(f"  rebuild checks: {time.time() - t:.1f} s")


# ---- run.json -----------------------------------------------------------------------------

def spec_refused(name, spec, needle):
    try:
        jass_match.load_spec(spec)
        check(name, False, "accepted")
    except jass_match.UsageError as e:
        check(name, needle in str(e), str(e))


def spec_checks():
    run = jass_match.load_spec({"space": {"filterCutoff": [200, 8000, "log"], "osc1Wave": ["Sine", "Square"],
                                          "filterSlope": {"choices": [12, 24]}, "sustain": {"lo": 0, "hi": 1}},
                                "stimulus": {"note": "C3", "length": 1.0}})
    c = {x.id: x for x in run["coords"]}
    check("log range", c["filterCutoff"].log and abs(c["filterCutoff"].value(0.5) - math.sqrt(200 * 8000)) < 1e-6)
    check("choices", c["osc1Wave"].discrete and c["osc1Wave"].value(1.2) == "Square")
    check("dict choices", c["filterSlope"].value(1) == 24)
    check("dict range", not c["sustain"].discrete and c["sustain"].value(0.25) == 0.25)
    check("start coord of a number choice", c["filterSlope"].coord({"text": "24"}) == (1.0, False))
    check("start coord outside", c["filterCutoff"].coord({"value": 50.0}) == (0.0, True))
    check("align default note", run["align"] == "none")
    check("stimulus events", jass_match.stimulus_events(run["stimulus"], 2.0)
          == [{"at": 0.0, "note": 48, "velocity": 100}, {"at": 1.0, "note": 48, "off": True}])
    check("notes list", jass_match.stimulus_events({"notes": [{"at": 0.5, "note": 50, "len": 0.25}, {"at": 0, "note": "D3", "len": 0.25}]}, 2.0)[0]
          == {"at": 0.0, "note": 50, "velocity": 100})
    check("note times", jass_match.note_times({"notes": [{"at": 0.5, "note": 50, "len": 0.25}, {"at": 0, "note": 50, "len": 0.25}]}, 2.0) == [0.0, 0.5])
    fig = jass_match.load_spec({"mode": "figure", "space": {"seqGate": [0.05, 1]}})
    check("align default figure", fig["align"] == "circular")
    spec_refused("empty space", {"space": {}}, "space")
    spec_refused("too many", {"space": {f"p{i}": [0, 1] for i in range(13)}}, "small subset")
    spec_refused("lo >= hi", {"space": {"x": [1, 1]}}, "lo < hi")
    spec_refused("log lo <= 0", {"space": {"x": [0, 1, "log"]}}, "lo > 0")
    spec_refused("one choice", {"space": {"x": ["Sine"]}}, "two choices")
    spec_refused("duplicate choice", {"space": {"x": ["Sine", "sine"]}}, "twice")
    spec_refused("voice count", {"space": {"osc1UniVoices": [1, 7]}}, "voice count")
    spec_refused("voice count B", {"space": {"bglideMode": ["Mono", "Poly"]}}, "voice count")
    spec_refused("unknown key", {"space": {"x": [0, 1]}, "spaces": 1}, "unknown key")
    spec_refused("unknown weight", {"space": {"x": [0, 1]}, "weights": {"loud": 1}}, "unknown part")
    spec_refused("bad mode", {"space": {"x": [0, 1]}, "mode": "song"}, "mode")
    spec_refused("fixed and searched", {"space": {"x": [0, 1]}, "start": {"params": {"x": 0.5}}}, "drop one")
    spec_refused("two stimuli", {"space": {"x": [0, 1]}, "stimulus": {"note": 48, "events": []}}, "one of")
    spec_refused("bad note", {"space": {"x": [0, 1]}, "stimulus": {"note": "H2"}}, "not a note")
    spec_refused("bad seconds", {"space": {"x": [0, 1]}, "stimulus": {"seconds": 700}}, "seconds")
    spec_refused("bad sigma", {"space": {"x": [0, 1]}, "sigma": 2}, "sigma")
    spec_refused("scale typo", {"space": {"x": [1, 10, "LOG"]}, "stimulus": {"note": 48}}, "scale")
    spec_refused("note mode without a note", {"space": {"x": [0, 1]}}, "note mode needs")
    spec_refused("params not an object", {"space": {"x": [0, 1]}, "stimulus": {"note": 48}, "start": {"params": [1]}}, "start.params")
    spec_refused("modules not an object", {"space": {"x": [0, 1]}, "stimulus": {"note": 48}, "start": {"modules": "filter"}}, "start.modules")
    spec_refused("pattern list of non-objects", {"space": {"x": [0, 1]}, "stimulus": {"note": 48}, "start": {"pattern": ["X"]}}, "start.pattern")
    spec_refused("hold one number", {"space": {"x": [0, 1]}, "stimulus": {"note": 48}, "hold": [1]}, "hold")
    spec_refused("hold end before start", {"space": {"x": [0, 1]}, "stimulus": {"note": 48}, "hold": [0.5, 0.2]}, "hold")
    spec_refused("hold negative", {"space": {"x": [0, 1]}, "stimulus": {"note": 48}, "hold": [-1, 1]}, "hold")
    spec_refused("hold in figure mode", {"space": {"x": [0, 1]}, "mode": "figure", "hold": [0, 1]}, "hold is for note mode")
    try:
        jass_match.apply_mode(jass_match.load_spec({"space": {"x": [0, 1]}, "stimulus": {"note": 48}, "hold": [0, 1]}), "figure")
        check("--mode figure with hold refused", False)
    except jass_match.UsageError as e:
        check("--mode figure with hold refused", "hold" in str(e), str(e))
    spec_refused("preset not a string", {"space": {"x": [0, 1]}, "stimulus": {"note": 48}, "start": {"preset": 3}}, "start.preset")
    r2 = jass_match.load_spec({"space": {"x": [0, 1]}, "stimulus": {"note": 48}, "target": {"x": 0.5, "y": 1}})
    check("target outside the space noted", r2["target_extra"] == ["y"], r2["target_extra"])
    jass_match.apply_mode(r2, "figure")
    check("--mode figure re-derives align", r2["mode"] == "figure" and r2["align"] == "circular")
    r3 = jass_match.load_spec({"space": {"x": [0, 1]}, "mode": "figure", "align": "none"})
    jass_match.apply_mode(r3, "figure")
    check("--mode keeps an explicit align", r3["align"] == "none")
    try:
        jass_match.apply_mode(jass_match.load_spec({"space": {"x": [0, 1]}, "mode": "figure"}), "note")
        check("--mode note without a note refused", False)
    except jass_match.UsageError:
        check("--mode note without a note refused", True)
    c = jass_match.Coord("filterSlope", {"choices": [12, 24]})
    check("number choice by the reply's index", c.coord({"text": "24 dB", "value": 1, "choices": ["12", "24"]}) == (1.0, False))


def cli_checks():
    def code(argv):
        old = sys.stderr
        sys.stderr = open(os.devnull, "w")
        try:
            return jass_match.main(argv, connect=lambda: (_ for _ in ()).throw(AssertionError("connected")))
        finally:
            sys.stderr.close()
            sys.stderr = old
    check("no spec -> 2", code(["--ref", "x.wav"]) == 2)
    check("no ref -> 2", code(["--spec", "x.json"]) == 2)
    check("bad budget -> 2", code(["--spec", "x.json", "--ref", "x.wav", "--budget", "0"]) == 2)
    check("option without value -> 2", code(["--spec", "--ref", "x.wav"]) == 2)
    d = tmpdir()
    try:
        spec = os.path.join(d, "run.json")
        with open(spec, "w") as f:
            json.dump({"space": {"sustain": [0, 1]}, "stimulus": {"note": 48, "seconds": 1}, "target": {"sustain": 0.5}}, f)
        ref = os.path.join(d, "ref.wav")
        features.write_wav(ref, SR, tone(220, 1.0))
        check("out inside the repo refused", code(["--spec", spec, "--ref", ref, "--out", os.path.join(jass_match.REPO, "tools", "x")]) == 2)
        fake = FakeJass()
        ref2 = os.path.join(d, "made.wav")
        check("CLI make-ref", jass_match.main(["--spec", spec, "--make-ref", ref2, "--end-session"], connect=lambda: fake) == 0
              and os.path.isfile(ref2) and not fake.session)
        out = os.path.join(d, "run")
        check("CLI run", jass_match.main(["--spec", spec, "--ref", ref2, "--out", out, "--budget", "12", "--seed", "3"],
                                         connect=lambda: fake) == 0 and fake.renders == 13
              and os.path.isfile(os.path.join(out, "report.md")), fake.renders)
        check("CLI window beyond the file -> 2", jass_match.main(["--spec", spec, "--ref", ref2, "--out", out + "2",
                                                                  "--window", "0.5", "3"], connect=lambda: fake) == 2)
        fake = FakeJass(presets=("Taken",))
        check("--save of a taken name -> 2 before the run", jass_match.main(["--spec", spec, "--ref", ref2, "--out", out + "3",
                                                                              "--save", "taken"], connect=lambda: fake) == 2
              and fake.renders == 0 and not fake.session, (fake.renders, fake.session))
        class Busy(FakeJass):
            def call(self, cmd, args):
                return self.reply(error="busy: another client is connected")
        err = []
        old = sys.stderr
        sys.stderr = type("W", (), {"write": lambda self, t: err.append(t), "flush": lambda self: None})()
        try:
            busy_code = jass_match.main(["--spec", spec, "--ref", ref2, "--out", out + "4"], connect=lambda: Busy())
        finally:
            sys.stderr = old
        check("busy names the MCP server", busy_code == 1 and "MCP" in "".join(err), "".join(err)[:200])
        check("make-ref inside the repo refused", code(["--spec", spec, "--make-ref", os.path.join(jass_match.REPO, "r.wav")]) == 2)
    finally:
        shutil.rmtree(d, ignore_errors=True)


# ---- the loop against FakeJass ------------------------------------------------------------

def make_reference(spec, d, sr=SR):
    fake = FakeJass(sr=sr)
    ref = os.path.join(d, "ref.wav")
    run = jass_match.load_spec(spec)
    jass_match.make_ref(run, ref, connect_to(fake), end_session=True)
    check("make-ref ends the session", not fake.session)
    return ref


def do_run(spec, ref, d, budget, interrupt_at=None, window=None, save=None, end=False, sr=SR, start_step=0,
           live_layers=None):
    fake = FakeJass(interrupt_at=interrupt_at, sr=sr, start_step=start_step)
    fake.values.update(live_layers or {})
    run = jass_match.load_spec(spec)
    r = jass_match.Run(run, ref, window, os.path.join(d, "out"), budget, run["seed"], save=save, end_session=end)
    code = r.execute(connect_to(fake))
    return r, fake, code


NOTE_SPEC = {
    "mode": "note",
    "stimulus": {"note": "C3", "length": 1.2, "seconds": 1.6},
    "space": {"osc1Wave": ["Sine", "Sawtooth", "Square", "Triangle"],
              "filterCutoff": [200, 8000, "log"], "filterReso": [0.5, 4.0],
              "attack": [0.001, 0.3, "log"], "decay": [0.05, 1.5, "log"],
              "sustain": [0.0, 1.0], "release": [0.05, 1.0, "log"]},
    "target": {"osc1Wave": "Square", "filterCutoff": 1500, "filterReso": 2.0, "attack": 0.05,
               "decay": 0.4, "sustain": 0.4, "release": 0.3},
    "plateau": 10,
}


def loop_note_checks():
    d = tmpdir()
    try:
        ref = make_reference(NOTE_SPEC, d)
        r, fake, code = do_run(NOTE_SPEC, ref, d, budget=600, save="match test", end=True)
        check("note run exit 0", code == 0, r.stop_reason)
        check("budget respected", r.renders <= 600 and fake.renders == r.renders, (r.renders, fake.renders))
        best = r.best[2]
        check("discrete choice found (Square)", best["osc1Wave"] == "Square", best)
        rel = lambda k: abs(math.log(best[k] / NOTE_SPEC["target"][k]))   # noqa: E731
        check("cutoff within 15 %", rel("filterCutoff") < 0.15, best["filterCutoff"])
        # attack / decay / sustain trade against each other in this fake (RMS-normalised); within
        # 600 renders CMA-ES does not always untangle them - the machinery is what is checked here
        check("sustain within 0.2", abs(best["sustain"] - 0.4) < 0.2, best["sustain"])
        check("release within 30 %", rel("release") < 0.3, best["release"])
        check("score improved a lot", r.best[0] < 0.2 * r.start_row["score"], (r.start_row["score"], r.best[0]))
        out = r.out
        for name in ("report.md", "curve.csv", "best.json", "best.wav", "reference-clip.wav"):
            check(f"note run wrote {name}", os.path.isfile(os.path.join(out, name)))
        rep = open(os.path.join(out, "report.md"), encoding="utf-8").read()
        for needle in ("Reference:", "Target |", "Start ", "Renders:", "**Speed:**", "Maintainer A/B", "osc1Wave", "Square",
                       "saved as preset 'match test'", "session ended"):
            check(f"report names {needle!r}", needle in rep)
        check("saved best values", fake.saved.get("match test", {}).get("osc1Wave") == 2)
        check("session ended", not fake.session and fake.calls[-1] == "session.end")
        with open(os.path.join(out, "best.json"), encoding="utf-8") as f:
            bj = json.load(f)
        check("best.json values", bj["best"]["values"]["osc1Wave"] == "Square" and bj["renders"] == r.renders)
        lines = open(os.path.join(out, "curve.csv"), encoding="utf-8").read().strip().splitlines()
        check("curve has generations", len(lines) > 5 and lines[0].startswith("generation"), len(lines))
        print(f"  note run: {r.renders} renders, {r.stop_reason}, start {r.start_row['score']:.2f} -> {r.best[0]:.3f}; "
              f"best {json.dumps({k: (round(v, 3) if isinstance(v, float) else v) for k, v in best.items()})}")
    finally:
        shutil.rmtree(d, ignore_errors=True)


FIGURE_SPEC = {
    "mode": "figure",
    "start": {"modules": {"stepseq": True}, "params": {"osc1Wave": "Sawtooth", "filterCutoff": 2500},
              "pattern": {"lane": "A", "attrs": {"on": "X.X.X.XXX.X.X.XX", "pitch": "0 0 12 0 7 0 0 12 0 0 3 0 5 0 0 7",
                                                 "gate": "100 100 100 100 100 100 50 100 100 100 100 100 100 100 100 100"}}},
    "stimulus": {"note": "A2", "seconds": 2.0, "bpm": 120},
    "space": {"seqGate": [0.05, 1.0], "attack": [0.001, 0.1, "log"], "decay": [0.02, 1.0, "log"],
              "sustain": [0.0, 1.0], "release": [0.01, 0.5, "log"]},
    "target": {"seqGate": 0.35, "attack": 0.003, "decay": 0.15, "sustain": 0.3, "release": 0.05},
    "plateau": 12,
}


def loop_figure_checks():
    d = tmpdir()
    try:
        ref = make_reference(FIGURE_SPEC, d)
        # the render's STEP SEQ starts 5 steps in (a running sequencer): align must undo it
        r, fake, code = do_run(FIGURE_SPEC, ref, d, budget=300, start_step=5)
        best = r.best[2]
        check("figure run exit 0", code == 0, r.stop_reason)
        check("figure segments from onsets", "onsets" in r.segment_source and len(r.segments) >= 8,
              (r.segment_source, len(r.segments or [])))
        check("gate recovered within 0.08", abs(best["seqGate"] - 0.35) < 0.08, best["seqGate"])
        check("figure score improved", r.best[0] < 0.3 * r.start_row["score"], (r.start_row["score"], r.best[0]))
        check("session left open by default", fake.session)
        check("figure lag found (5 steps of 1/16 at 120)", abs(abs(r.lag / SR) - 5 * 0.125) < 0.02
              or abs(abs(r.lag / SR) - (16 - 5) * 0.125) < 0.02, r.lag / SR)
        check("best-aligned.wav written", os.path.isfile(os.path.join(r.out, "best-aligned.wav")))
        rep = open(os.path.join(r.out, "report.md"), encoding="utf-8").read()
        check("figure report: articulation part", "articulation" in rep and "session left open" in rep
              and "best-aligned.wav" in rep)
        print(f"  figure run: {r.renders} renders, {r.stop_reason}, start {r.start_row['score']:.2f} -> {r.best[0]:.3f}; "
              f"gate {best['seqGate']:.3f}")
    finally:
        shutil.rmtree(d, ignore_errors=True)


def loop_misc_checks():
    d = tmpdir()
    try:
        # discrete only: every combination, the right one found
        spec = {"stimulus": {"note": 48, "length": 0.5, "seconds": 0.8},
                "space": {"osc1Wave": ["Sine", "Sawtooth", "Square", "Triangle"], "filterSlope": ["12", "24"]},
                "start": {"params": {"filterCutoff": 900}},
                "target": {"osc1Wave": "Triangle", "filterSlope": "24"}}
        ref = make_reference(spec, d)
        r, fake, code = do_run(spec, ref, d, budget=50)
        check("enumeration tries every combination", r.renders == 8 and "combination" in r.stop_reason, (r.renders, r.stop_reason))
        check("enumeration finds the pair", r.best[2] == {"osc1Wave": "Triangle", "filterSlope": "24"}, r.best[2])
        shutil.rmtree(os.path.join(d, "out"), ignore_errors=True)
        # discrete only beyond the budget -> CMA-ES on integer coordinates, budget exact
        r, fake, code = do_run(spec, ref, d, budget=5)
        check("small budget stops at the budget", r.renders == 5 and "budget" in r.stop_reason, (r.renders, r.stop_reason))
        shutil.rmtree(os.path.join(d, "out"), ignore_errors=True)
        # plateau: knobs that do nothing
        spec2 = {"stimulus": {"note": 48, "length": 0.5, "seconds": 0.8}, "space": {"noiseAmp": [0, 1]},
                 "target": {"noiseAmp": 0.3}, "plateau": 3}
        ref2 = make_reference(spec2, d)
        r, fake, code = do_run(spec2, ref2, d, budget=200)
        check("plateau stops early (with restarts)", r.renders < 200 and ("plateau" in r.stop_reason or "converged" in r.stop_reason),
              (r.renders, r.stop_reason))
        shutil.rmtree(os.path.join(d, "out"), ignore_errors=True)
        # IPOP: knobs that do nothing plateau at once - the restarts must run with doubled populations
        spec4 = dict(spec2, restarts=2)
        r, fake, code = do_run(spec4, ref2, d, budget=400)
        check("IPOP restarts ran", r.restarts_done >= 1 and "restart" in r.stop_reason, (r.restarts_done, r.stop_reason))
        check("IPOP population doubled", len(r.popsizes) >= 2 and r.popsizes[1] == 2 * r.popsizes[0], r.popsizes)
        shutil.rmtree(os.path.join(d, "out"), ignore_errors=True)
        # start from a named preset: preset.load with the name, pending set -> sampler.wait
        spec5 = {"stimulus": {"note": 48, "length": 0.5, "seconds": 0.8}, "start": {"reset": False, "preset": "Bass"},
                 "space": {"sustain": [0, 1]}}
        r, fake, code = do_run(spec5, ref2, d, budget=3, live_layers={"layerALevel": 0.0, "layerMode": 2})
        check("start.preset loads and waits", code == 0 and "preset.load" in fake.calls and "sampler.wait" in fake.calls
              and "app.reset" not in fake.calls, fake.calls[:8])
        check("render 1 is the preset as loaded (no searched param.set before it)",
              all(n > 0 for pid, n in fake.sets if pid in spec5["space"]), fake.sets[:6])
        # Design 6: a preset load keeps the live LAYERS (A LVL fader at 0) - pinned before render 1
        check("LAYERS pinned before render 1 after a preset", ("layerALevel", 0) in fake.sets
              and ("layerMode", 0) in fake.sets and fake.values["layerALevel"] == 1.0 and fake.values["layerMode"] == 0,
              (fake.sets[:4], fake.values["layerALevel"]))
        check("pinned baseline is not silent", r.start_row and not r.start_row["parts"].get("silent"), r.start_row)
        rep = open(os.path.join(r.out, "report.md"), encoding="utf-8").read()
        check("report notes the LAYERS pin", "LAYERS pinned" in rep)
        shutil.rmtree(os.path.join(d, "out"), ignore_errors=True)
        spec6 = dict(spec5, start={"reset": False, "preset": "Bass", "params": {"layerALevel": 0.5}})
        r, fake, code = do_run(spec6, ref2, d, budget=2, live_layers={"layerALevel": 0.0, "layerMode": 2})
        check("a fixed layerALevel is not pinned", fake.values["layerALevel"] == 0.5 and ("layerALevel", 0) in fake.sets
              and fake.sets.count(("layerALevel", 0)) == 1 and ("layerMode", 0) in fake.sets, fake.sets[:4])
        shutil.rmtree(os.path.join(d, "out"), ignore_errors=True)
        spec7 = dict(spec5, space={"layerALevel": [0.0, 1.0]})
        r, fake, code = do_run(spec7, ref2, d, budget=2, live_layers={"layerALevel": 0.0, "layerMode": 2})
        check("a searched layerALevel is not pinned", not any(pid == "layerALevel" and n == 0 for pid, n in fake.sets)
              and ("layerMode", 0) in fake.sets, fake.sets[:4])
        shutil.rmtree(os.path.join(d, "out"), ignore_errors=True)
        # a two-layer preset (its file carries "LayerB") brings its own LAYERS: never pinned
        pdir = os.path.join(d, "presets")
        os.makedirs(pdir)
        with open(os.path.join(pdir, "Duo.jass"), "w", encoding="utf-8") as f:
            json.dump({"FormatVersion": 11, "LayerA": {}, "LayerB": {}}, f)
        old_dir = jass_match.presets_dir
        jass_match.presets_dir = lambda: pdir
        try:
            r, fake, code = do_run(dict(spec5, start={"reset": False, "preset": "Duo"}), ref2, d, budget=2,
                                   live_layers={"layerALevel": 0.0, "layerMode": 2})
        finally:
            jass_match.presets_dir = old_dir
        check("a two-layer preset is not pinned", code == 0 and not any(pid.startswith("layer") for pid, _ in fake.sets)
              and any("two-layer" in n for n in r.notes), (fake.sets[:4], r.notes))
        shutil.rmtree(os.path.join(d, "out"), ignore_errors=True)
        r, fake, code = do_run(dict(spec5, start={"reset": True}), ref2, d, budget=2, live_layers={"layerALevel": 0.0})
        check("no pin without a preset", not any(pid.startswith("layer") for pid, _ in fake.sets), fake.sets[:4])
        shutil.rmtree(os.path.join(d, "out"), ignore_errors=True)
        # Ctrl+C on render 7: report written, best patch set through a fresh connection
        r, fake, code = do_run(NOTE_SPEC, make_reference(NOTE_SPEC, d), d, budget=100, interrupt_at=7)
        check("Ctrl+C stops cleanly", code == 0 and "interrupted" in r.stop_reason, r.stop_reason)
        check("Ctrl+C report", os.path.isfile(os.path.join(r.out, "report.md"))
              and "interrupted" in open(os.path.join(r.out, "report.md"), encoding="utf-8").read())
        check("Ctrl+C: best set afterwards", "best patch set" in " ".join(r.cleanup), r.cleanup)
        check("Ctrl+C: renders counted", r.renders == 6, r.renders)
        shutil.rmtree(os.path.join(d, "out"), ignore_errors=True)
        # reference at 44.1 kHz with a window; JASS at 48 kHz
        fake = FakeJass(sr=44100)
        ref3 = os.path.join(d, "ref44.wav")
        x = fake.render(2.0, [{"at": 0.5, "note": 48, "velocity": 100}, {"at": 1.5, "note": 48, "off": True}])
        features.write_wav(ref3, 44100, x)
        spec3 = {"stimulus": {"note": 48, "length": 1.0}, "space": {"sustain": [0, 1], "osc1Wave": ["Sine", "Sawtooth"]}}
        r, fake, code = do_run(spec3, ref3, d, budget=40, window=(0.5, 1.9))
        check("window sets the render length", abs(r.seconds - 1.4) < 1e-3, r.seconds)
        check("Run note windows end at the stimulus' note-off", r.windows == [(0.0, 1.0)], r.windows)
        check("report names the note windows", "Note windows (start .. hold end, s): 0.000 .. 1.000"
              in open(os.path.join(r.out, "report.md"), encoding="utf-8").read())
        check("resampled reference matched", r.best[2]["osc1Wave"] == "Sawtooth" and abs(r.best[2]["sustain"] - 0.7) < 0.15,
              r.best[2])
        shutil.rmtree(os.path.join(d, "out"), ignore_errors=True)
        # a channel error mid-run: exit 1, report still written
        class Broken(FakeJass):
            def call(self, cmd, args):
                if cmd == "render" and self.renders >= 3:
                    return self.reply(error="the audio device changed during the render")
                return super().call(cmd, args)
        b = Broken()
        run = jass_match.load_spec(spec3)
        r = jass_match.Run(run, ref3, (0.5, 1.9), os.path.join(d, "out"), 40, 1)
        code = r.execute(connect_to(b))
        check("channel error -> exit 1 + report", code == 1 and "error" in r.stop_reason
              and os.path.isfile(os.path.join(r.out, "report.md")), (code, r.stop_reason))
        # hold starting after the clip's end: usage error
        r, fake, code = do_run(dict(spec3, hold=[5.0, 6.0]), ref3, d, budget=5, window=(0.5, 1.9))
        check("hold after the clip end -> exit 2", code == 2 and "hold" in r.stop_reason, (code, r.stop_reason))
        shutil.rmtree(os.path.join(d, "out"), ignore_errors=True)
        # silent reference refused with a report
        silent = os.path.join(d, "silent.wav")
        features.write_wav(silent, SR, np.zeros(SR))
        r, fake, code = do_run(spec3, silent, d, budget=5)
        check("silent reference -> exit 2", code == 2 and "silent" in r.stop_reason, (code, r.stop_reason))
    finally:
        shutil.rmtree(d, ignore_errors=True)


DETUNE_SPEC = {   # AC 1e: two voices, DETUNE found through motion alone
    "mode": "note",
    "start": {"params": {"osc1UniVoices": 2, "osc1Wave": "Sawtooth", "filterCutoff": 4000}},
    "stimulus": {"note": "C3", "length": 3.5, "seconds": 3.8},
    "space": {"osc1UniDetune": [0.0, 1.0]},
    "weights": {"timbreMean": 0, "timbreSeq": 0, "envelope": 0, "timbreAttack": 0, "width": 0, "widthMotion": 0},
    "target": {"osc1UniDetune": 0.3},
    "plateau": 6,
}


def loop_detune_checks():
    d = tmpdir()
    try:
        ref = make_reference(DETUNE_SPEC, d)
        r, fake, code = do_run(DETUNE_SPEC, ref, d, budget=80)
        best = r.best[2]["osc1UniDetune"]
        check("1e: two-voice detune recovered through motion", code == 0 and abs(best - 0.3) < 0.05,
              (best, r.stop_reason, r.best[3]))
        rep = open(os.path.join(r.out, "report.md"), encoding="utf-8").read()
        for needle in ("Metric:** stage 2", "(stage 1:", "## Attack and motion", "Strongest motion band", "| 0-30 ms |"):
            check(f"report names {needle!r}", needle in rep)
        print(f"  detune run: {r.renders} renders, {r.stop_reason}, detune {best:.3f} (target 0.3)")
    finally:
        shutil.rmtree(d, ignore_errors=True)


def dual_checks():
    """21.2: DUAL / WIDTH / PAN knobs the start cannot play are named before the search (match)
    and per build (blueprint check); every example spec still loads."""
    class Live:
        def __init__(self, vals):
            self.vals = vals

        def call(self, cmd, args):
            v = self.vals.get(args["id"], 0)
            return {"value": v, "text": v} if isinstance(v, str) else {"value": v, "text": str(v)}

    def coords(space):
        return jass_match.load_spec({"mode": "note", "stimulus": {"note": "C4", "length": 1.0, "seconds": 1.5},
                                     "space": space})["coords"]
    wide = {"osc1Dual": [0, 50], "osc1Width": [0, 1]}
    n = jass_match.space_notes(Live({"outputMode": "Pseudo-Stereo", "osc1Wave": "Sawtooth"}), coords(wide))
    check("21.2 match: WIDTH in Pseudo-Stereo noted", len(n) == 1 and "Stereo-Pan" in n[0] and "osc1Width" in n[0], n)
    n = jass_match.space_notes(Live({"outputMode": "Stereo-Pan", "osc1Wave": "Sawtooth"}), coords(wide))
    check("21.2 match: DUAL + WIDTH in Stereo-Pan pass", n == [], n)
    n = jass_match.space_notes(Live({"outputMode": "Mono", "osc2Wave": "Sawtooth"}), coords({"osc2Pan": [-1, 1]}))
    check("21.2 match: a generator PAN in Mono noted", len(n) == 1 and "osc2Pan" in n[0], n)
    n = jass_match.space_notes(Live({"outputMode": "Mono"}), coords({"layerBPan": [-1, 1], "blayerAPan": [-1, 1]}))
    check("21.2 match: the LAYERS balance acts in every mode - no note", n == [], n)
    n = jass_match.space_notes(Live({"outputMode": "Stereo-Pan", "osc1Wave": "Sawtooth", "osc1Dual": 0}),
                               coords({"osc1Width": [0, 1]}))
    check("21.2 match: WIDTH with DUAL 0 noted", len(n) == 1 and "osc1Dual" in n[0], n)
    n = jass_match.space_notes(Live({"outputMode": "Stereo-Pan", "osc1Wave": "SuperSaw"}), coords(wide))
    check("21.2 match: DUAL on a SuperSaw passes (it takes DUAL since 2026-12-18)", n == [], n)
    n = jass_match.space_notes(Live({"outputMode": "Pseudo-Stereo", "bosc1Wave": "Sawtooth"}),
                               coords({"bosc1Dual": [0, 50], "bosc1Width": [0, 1], "outputMode": ["Mono", "Stereo-Pan"]}))
    check("21.2 match: layer B ids, MODE searched -> no note", n == [], n)

    def bp(frame_params, line_params, alt=None):
        ln = {"id": "pad", "claim": "x", "measurements": ["M7.stereo"], "confidence": "high",
              "modules": {"osc1": True}, "params": line_params}
        if alt:
            ln["alternatives"] = [{"label": "a", "modules": {"osc1": True}, "params": alt}]
        return {"frame": {"modules": {"stereo": True}, "params": frame_params}, "lines": [ln]}
    w = blueprint.stereo_warnings(bp({}, {"osc1Dual": 20, "osc1Width": 0.8}))
    check("21.2 blueprint: WIDTH without a frame MODE (reset = Pseudo-Stereo) warned",
          len(w) == 1 and "build default" in w[0] and "Stereo-Pan" in w[0], w)
    w = blueprint.stereo_warnings(bp({"outputMode": "Stereo-Pan"}, {"osc1Dual": 20, "osc1Width": 0.8}))
    check("21.2 blueprint: DUAL + WIDTH in Stereo-Pan pass", w == [], w)
    w = blueprint.stereo_warnings(bp({"outputMode": 2}, {"osc1Width": 0.8}))
    check("21.2 blueprint: WIDTH without DUAL warned (MODE as index)", len(w) == 1 and "osc1Dual" in w[0], w)
    w = blueprint.stereo_warnings(bp({"outputMode": "2"}, {"osc1Dual": "20", "osc1Width": "0.8"}))
    check("21.2 blueprint: numbers given as text count", w == [], w)
    w = blueprint.stereo_warnings(bp({"outputMode": "StereoPan"}, {"osc1Dual": 20, "osc1Width": 0.8}))
    check("21.2 blueprint: an unknown MODE text is named", len(w) == 1 and "StereoPan" in w[0], w)
    w = blueprint.stereo_warnings(bp({"outputMode": "Mono"}, {"layerBPan": 0.5}))
    check("21.2 blueprint: LAYERS balance in Mono not warned", w == [], w)
    w = blueprint.stereo_warnings(bp({"outputMode": "Stereo-Pan"}, {"osc1Dual": 20},
                                     alt={"osc1Dual": 20, "osc1Width": 0.5, "outputMode": "Mono"}))
    check("21.2 blueprint: a warning names the alternative's build only",
          len(w) == 1 and w[0].startswith("build pad-alt1"), w)
    for name in sorted(os.listdir(os.path.join(HERE, "examples"))):
        if name.endswith(".json"):
            try:
                jass_match.load_spec(os.path.join(HERE, "examples", name))
                ok = True
            except Exception as e:   # noqa: BLE001 - any failure is the finding
                ok = e
            check(f"example {name} loads", ok is True, ok)


def main():
    t = time.time()
    golden_checks()
    metric_checks()
    stage2_checks()
    blueprint_checks()
    rebuild_checks()
    spec_checks()
    cli_checks()
    loop_note_checks()
    loop_figure_checks()
    loop_misc_checks()
    loop_detune_checks()
    dual_checks()
    print(f"{PASSED} passed, {len(FAILED)} failed ({time.time() - t:.1f} s)")
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main())
