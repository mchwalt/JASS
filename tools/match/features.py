r"""Story 19.4 - the sound-matching metric: how far a candidate render is from a reference clip.

numpy (the one exception to the standard-library rule for tools/match/, DEVELOPER_GUIDE 3.4);
the WAV reader and the onset detector come from tools/mcp/jass_measure.py (standard library).

Both signals are brought to the same rate (the reference is resampled to the render's rate) and
the same loudness (RMS over the clip -> 1), so the score judges timbre and shape, not level:

  timbreMean   log-mel spectrum (64 bands, FFT 2048, hop 512) averaged over the clip:
               mean |difference| in dB over the bands
  timbreSeq    the same per frame (the spectrum's movement over time), dB
  envelope     RMS envelope in 10 ms frames, dB (attack, decay, release show here); frames in
               the first 150 ms of a note weigh 4x
  width        |L/R correlation difference| - only for a stereo reference
  figure mode, per note segment (segments start at the reference's onsets):
  segTimbre    mean-spectrum distance per segment, dB, averaged over the segments
  segEnvelope  envelope distance per segment, dB, averaged
  articulation |sounding fraction difference| per segment (the share of a segment within
               20 dB of its own peak: the gate), averaged, 0..1

Floors keep silence from dominating: spectra below (reference maximum - 80 dB) and envelopes
below (reference peak - 60 dB) read as the floor. The score is the weighted sum of the parts;
lower is better, 0 = identical. Weights (DEFAULT_WEIGHTS) are overridden by run.json "weights".
"""
import os
import sys

try:
    import numpy as np
except ImportError:   # tools/match/ only: the one exception to the standard-library rule
    raise ImportError("tools/match needs numpy and cma: python -m pip install cma numpy") from None

_MCP = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "mcp")
if _MCP not in sys.path:
    sys.path.insert(0, _MCP)   # python -I does not put the script's folder on sys.path
import jass_measure   # noqa: E402  - WAV reader, onset detector: one source

N_FFT = 2048
HOP = 512
N_MELS = 64
MEL_FMIN = 20.0
MEL_FMAX = 20000.0
ENV_S = 0.010
SPEC_RANGE_DB = 80.0
ENV_RANGE_DB = 60.0
ARTIC_DB = 20.0
ATTACK_S = 0.150          # envelope frames this long after a note start ...
ATTACK_FRAMES = int(round(ATTACK_S / ENV_S))
ATTACK_WEIGHT = 4.0       # ... weigh this much more (the ear hears the attack first)
ONSET_MIN_GAP_S = 0.030
ONSET_LEVEL_DB = -20.0   # the reference's mono mix is put at this RMS before the onset detector (-40 dBFS)
EPS = 1e-20

DEFAULT_WEIGHTS = {
    "note":   {"timbreMean": 1.0, "timbreSeq": 0.5, "envelope": 0.5, "width": 10.0},
    "figure": {"timbreMean": 1.0, "segTimbre": 0.5, "segEnvelope": 0.5, "articulation": 10.0, "width": 10.0},
}
MODES = tuple(DEFAULT_WEIGHTS)


class FeatureError(ValueError):
    pass


# ---- audio in / out -----------------------------------------------------------------------

def load_wav(path):
    """(sample rate, float64 array of shape (frames, channels))."""
    try:
        sr, ch, samples, _ = jass_measure.read_wav(path)
    except jass_measure.MeasureError as e:
        raise FeatureError(str(e)) from None
    x = np.frombuffer(samples, dtype=np.float64).copy() if samples.typecode == "d" else np.asarray(samples, dtype=np.float64)
    x = x[: len(x) - len(x) % ch].reshape(-1, ch)
    x[~np.isfinite(x)] = 0.0
    return sr, x


def write_wav(path, sr, x):
    """32-bit float WAV (like a JASS render); x of shape (frames,) or (frames, channels)."""
    x = np.asarray(x, dtype=np.float32)
    if x.ndim == 1:
        x = x[:, None]
    ch = x.shape[1]
    data = x.astype("<f4").tobytes()
    import struct
    head = b"RIFF" + struct.pack("<I", 4 + 24 + 8 + len(data)) + b"WAVE"
    fmt = b"fmt " + struct.pack("<IHHIIHH", 16, 3, ch, int(sr), int(sr) * ch * 4, ch * 4, 32)
    with open(path, "wb") as f:
        f.write(head + fmt + b"data" + struct.pack("<I", len(data)) + data)


def resample(x, sr_from, sr_to):
    """Band-limited resampling by FFT along axis 0 (clips of seconds to minutes)."""
    if sr_from == sr_to:
        return x
    n_out = int(round(len(x) * sr_to / sr_from))
    if n_out < 2:
        raise FeatureError(f"{len(x)} samples at {sr_from} Hz are too short to resample")
    spec = np.fft.rfft(x, axis=0)
    n_bins = n_out // 2 + 1
    if n_bins <= spec.shape[0]:
        spec = spec[:n_bins]
    else:
        pad = np.zeros((n_bins - spec.shape[0],) + spec.shape[1:], dtype=spec.dtype)
        spec = np.concatenate([spec, pad], axis=0)
    return np.fft.irfft(spec, n=n_out, axis=0) * (n_out / len(x))


def clip(x, sr, window=None):
    """The [t0, t1] window of x (seconds), checked."""
    if window is None:
        return x
    t0, t1 = window
    dur = len(x) / sr
    if not (0.0 <= t0 < t1 <= dur + 1e-9):
        raise FeatureError(f"window {t0}..{t1} s is not inside the file (0..{dur:.3f} s)")
    return x[int(round(t0 * sr)): int(round(t1 * sr))]


# ---- analysis -----------------------------------------------------------------------------

_MEL_CACHE = {}


def mel_bank(sr):
    if sr in _MEL_CACHE:
        return _MEL_CACHE[sr]
    fmax = min(MEL_FMAX, sr / 2.0)
    mel = lambda f: 2595.0 * np.log10(1.0 + f / 700.0)       # noqa: E731
    hz = lambda m: 700.0 * (10.0 ** (m / 2595.0) - 1.0)        # noqa: E731
    edges = hz(np.linspace(mel(MEL_FMIN), mel(fmax), N_MELS + 2))
    freqs = np.fft.rfftfreq(N_FFT, 1.0 / sr)
    bank = np.zeros((N_MELS, len(freqs)))
    for m in range(N_MELS):
        lo, mid, hi = edges[m], edges[m + 1], edges[m + 2]
        up = (freqs - lo) / max(mid - lo, 1e-9)
        down = (hi - freqs) / max(hi - mid, 1e-9)
        bank[m] = np.clip(np.minimum(up, down), 0.0, None)
        if bank[m].sum() == 0.0:   # a band narrower than one bin at low rates: take the nearest bin
            bank[m, int(np.argmin(np.abs(freqs - mid)))] = 1.0
    _MEL_CACHE[sr] = bank
    return bank


def mel_power(mono, sr):
    """Mel power per frame, shape (frames, 64)."""
    n = len(mono)
    frames = max(1, 1 + int(np.ceil(max(0, n - N_FFT) / HOP)))
    padded = np.zeros((frames - 1) * HOP + N_FFT)
    padded[:n] = mono
    idx = np.arange(N_FFT)[None, :] + HOP * np.arange(frames)[:, None]
    win = np.hanning(N_FFT)
    power = np.abs(np.fft.rfft(padded[idx] * win, axis=1)) ** 2
    return power @ mel_bank(sr).T


def envelope(mono, sr):
    """RMS per 10 ms frame (linear)."""
    hop = max(1, int(round(ENV_S * sr)))
    frames = max(1, int(np.ceil(len(mono) / hop)))
    padded = np.zeros(frames * hop)
    padded[: len(mono)] = mono
    return np.sqrt(np.mean(padded.reshape(frames, hop) ** 2, axis=1)), hop


def correlation(x):
    if x.shape[1] < 2:
        return 1.0
    l, r = x[:, 0], x[:, 1]
    den = np.sqrt(np.sum(l * l) * np.sum(r * r))
    return float(np.sum(l * r) / den) if den > 0.0 else 1.0


class Signal:
    """A clip at the analysis rate, loudness-normalised, with its features."""

    def __init__(self, x, sr):
        if x.ndim == 1:
            x = x[:, None]
        mono = x.mean(axis=1)
        rms = float(np.sqrt(np.mean(mono ** 2))) if len(mono) else 0.0
        self.silent = not (rms > 1e-9)
        self.gain = 1.0 / rms if not self.silent else 1.0
        self.sr = sr
        self.x = x * self.gain
        self.mono = mono * self.gain
        self.stereo = x.shape[1] >= 2
        self.width = correlation(self.x)
        self.mel = mel_power(self.mono, sr)
        self.env, self.env_hop = envelope(self.mono, sr)

    def shifted(self, samples):
        """The same clip rotated by `samples` (a looping figure that started at another step)."""
        return Signal(np.roll(self.x, samples, axis=0) / self.gain, self.sr) if samples else self


def _db(p, floor_db):
    return np.maximum(10.0 * np.log10(np.maximum(p, EPS)), floor_db)


def _env_db(e, floor_db):
    return np.maximum(20.0 * np.log10(np.maximum(e, EPS)), floor_db)


def fit_audio(x, n):
    """Audio cut or zero-padded (silence, never a DC block) to n frames along axis 0."""
    if len(x) >= n:
        return x[:n]
    return np.concatenate([x, np.zeros((n - len(x),) + x.shape[1:])], axis=0)


def _fit(a, n):
    """A feature array (power / dB per frame) cut or padded with its floor value to length n."""
    if len(a) >= n:
        return a[:n]
    pad = np.full((n - len(a),) + a.shape[1:], a.min() if a.size else 0.0)
    return np.concatenate([a, pad], axis=0)


def ref_onsets(ref):
    """Onset times (s) of the reference: jass_measure's detector on the mono mix put at -20 dBFS RMS."""
    level = 10.0 ** (ONSET_LEVEL_DB / 20.0)
    found = jass_measure.onsets(ref.sr, (ref.mono * level).tolist())
    out = []
    for i in found:
        t = i / ref.sr
        if not out or t - out[-1] >= ONSET_MIN_GAP_S:
            out.append(t)
    return out


def circular_lag(ref, cand):
    """Samples to rotate cand by so its envelope lines up with ref's (circular cross-correlation)."""
    fl = 20.0 * np.log10(max(float(ref.env.max()), EPS)) - ENV_RANGE_DB
    a = _env_db(ref.env, fl) - fl
    b = _fit(_env_db(cand.env, fl) - fl, len(a))
    a = a - a.mean()
    b = b - b.mean()
    xc = np.fft.irfft(np.fft.rfft(a) * np.conj(np.fft.rfft(b)), n=len(a))
    lag = int(np.argmax(xc))
    if lag > len(a) // 2:
        lag -= len(a)
    return lag * ref.env_hop


def compare(ref, cand, mode="note", weights=None, segments=None):
    """(score, parts) - lower is better. segments: start times (s) of the reference's notes - the
    figure's segments, and in both modes where the envelope weighs the attack (note mode without
    segments: t = 0)."""
    if mode not in MODES:
        raise FeatureError(f"mode is one of {', '.join(MODES)}")
    w = dict(DEFAULT_WEIGHTS[mode])
    w.update(weights or {})
    if cand.silent:
        return 1.0e3, {"silent": True}
    parts = {}
    spec_floor = 10.0 * np.log10(max(float(ref.mel.max()), EPS)) - SPEC_RANGE_DB
    env_floor = 20.0 * np.log10(max(float(ref.env.max()), EPS)) - ENV_RANGE_DB
    rm, cm = ref.mel, _fit(cand.mel, len(ref.mel))
    rdb, cdb = _db(rm, spec_floor), _db(cm, spec_floor)
    re_db, ce_db = _env_db(ref.env, env_floor), _env_db(_fit(cand.env, len(ref.env)), env_floor)
    parts["timbreMean"] = float(np.mean(np.abs(_db(rm.mean(axis=0), spec_floor) - _db(cm.mean(axis=0), spec_floor))))
    if mode == "note":
        parts["timbreSeq"] = float(np.mean(np.abs(rdb - cdb)))
        emph = np.zeros(len(re_db), dtype=bool)
        for t in (segments if segments is not None else [0.0]):
            e0 = int(t / ENV_S)
            emph[e0: e0 + ATTACK_FRAMES] = True
        parts["envelope"] = _env_distance(re_db, ce_db, emph)
    else:
        starts = sorted(t for t in (segments or [0.0]) if 0.0 <= t < len(ref.mono) / ref.sr) or [0.0]
        dur = len(ref.mono) / ref.sr
        bounds = list(zip(starts, starts[1:] + [dur]))
        st, se, sa = [], [], []
        for t0, t1 in bounds:
            f0, f1 = int(t0 * ref.sr / HOP), max(int(t0 * ref.sr / HOP) + 1, int(np.ceil(t1 * ref.sr / HOP)))
            e0, e1 = int(t0 / ENV_S), max(int(t0 / ENV_S) + 1, int(np.ceil(t1 / ENV_S)))
            rs, cs = rm[f0:f1], cm[f0:f1]
            if len(rs) == 0:
                continue
            st.append(float(np.mean(np.abs(_db(rs.mean(axis=0), spec_floor) - _db(cs.mean(axis=0), spec_floor)))))
            r_env, c_env = re_db[e0:e1], ce_db[e0:e1]
            emph = np.zeros(len(r_env), dtype=bool)
            emph[:ATTACK_FRAMES] = True
            se.append(_env_distance(r_env, c_env, emph))
            sa.append(abs(_sounding(r_env) - _sounding(c_env)))
        parts["segTimbre"] = float(np.mean(st)) if st else 0.0
        parts["segEnvelope"] = float(np.mean(se)) if se else 0.0
        parts["articulation"] = float(np.mean(sa)) if sa else 0.0
        parts["segments"] = len(st)
    if ref.stereo:
        parts["width"] = abs(ref.width - cand.width)
    score = sum(w.get(k, 0.0) * v for k, v in parts.items() if k in w)
    return float(score), parts


def _env_distance(r, c, emph=None):
    """Mean |dB difference| of two envelopes; frames in the first ATTACK_S after a note start
    (emph) weigh ATTACK_WEIGHT times: the attack is heard first, and its few frames would vanish
    against a long sustain. (Weighting by how fast the envelope moves was tried and dropped: it
    made the score spiky - a slightly shifted slope reads as a big difference.)"""
    if len(r) == 0:
        return 0.0
    w = np.ones(len(r))
    if emph is not None:
        w = np.where(emph[: len(w)], ATTACK_WEIGHT, 1.0)
    return float(np.sum(w * np.abs(r - c)) / np.sum(w))


def _sounding(env_db):
    """Share of a segment within ARTIC_DB of its own peak - the note's gate."""
    if len(env_db) == 0:
        return 0.0
    return float(np.mean(env_db >= env_db.max() - ARTIC_DB))
