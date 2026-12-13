r"""Story 19.4 - selftest of the sound matcher without a running JASS.

    python -I tools/match/selftest.py

Checks the metric on synthesised signals, the run.json parser and the CLI's refusals, and drives
the whole loop (CMA-ES, enumeration, budget, plateau, Ctrl+C, report) against FakeJass: an
in-process stand-in for the control channel with a tiny numpy synth (OSC WAVE, CUTOFF / RESO /
SLOPE, ADSR, unison DETUNE, a 1/16 STEP SEQ with GATE). It never connects to JASS.
"""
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
    sys.exit("tools/match needs numpy and cma: python -m pip install cma numpy")

import features      # noqa: E402
import jass_match    # noqa: E402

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
}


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
    return x * env * 0.3


class FakeJass:
    """The control channel's commands the matcher uses, answered like JASS answers them."""

    def __init__(self, interrupt_at=None, sr=SR, start_step=0, presets=()):
        self.values = {k: v[3] for k, v in PARAMS.items()}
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
            return self.reply({"sampleRate": self.sr, "session": self.session})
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
            self.values = {k: v[3] for k, v in PARAMS.items()}
            self.pattern = None
            return self.reply({"preset": "INIT"})
        if cmd == "module.enable":
            pid = {"stepseq": "seqOn"}.get(args["id"], args["id"] + "On")
            if pid in PARAMS:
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


def main():
    t = time.time()
    golden_checks()
    metric_checks()
    stage2_checks()
    spec_checks()
    cli_checks()
    loop_note_checks()
    loop_figure_checks()
    loop_misc_checks()
    loop_detune_checks()
    print(f"{PASSED} passed, {len(FAILED)} failed ({time.time() - t:.1f} s)")
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main())
