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

Stage 2 (the attack and the motion - parts the averages above miss; both modes):

  timbreAttack attack brightness: spectral centroid (one Hann FFT, 20 Hz - 20 kHz) of each
               signal in 0-30 / 30-100 / 100-150 ms after each note start, |12 log2 ratio| in
               semitones (at most 24; only one side silent = 24), mean over windows and notes
  motion       the slow movement of the held part (beating, tremolo, a sweeping LFO): 8 groups of
               8 mel bands, dB curves detrended (2nd order) and resampled to 100 frames/s, their
               RMS swing in dB per half-octave band 0.6 .. 19.2 Hz; mean |difference| over the
               groups x bands. Needs a held part (note start + 150 ms .. hold end) of >= 1 s,
               else skipped (weight counts 0); a band needs 2 periods of its lower edge
  widthMotion  stereo reference: |difference of the standard deviation| of the L/R correlation
               per 100 ms frame over the held part, 0..1 (moving width vs static width)

The note windows (start, hold end) come from compare(notes=...); without them each segment
start runs to the next one (or the clip end).

Floors keep silence from dominating: spectra below (reference maximum - 80 dB) and envelopes
below (reference peak - 60 dB) read as the floor. The score is the weighted sum of the parts;
lower is better, 0 = identical. Weights (DEFAULT_WEIGHTS) are overridden by run.json "weights".
The stage-1 parts (STAGE1_PARTS) are computed exactly as before stage 2, so stage1_score() keeps
old totals comparable.
"""
import os
import sys

try:
    import numpy as np
except ImportError:   # tools/match/ only: the one exception to the standard-library rule
    raise ImportError("tools/match needs numpy and cma: python -m pip install -r tools/match/requirements.txt") from None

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
EAR_EXPONENT = 0.3        # loudness over power (Stevens); ear_pattern only, never the score

# stage 2 - the short-hop spectrogram and the parts built on it
SHORT_HOP = 256
ATTACK_WINDOWS = ((0.000, 0.030), (0.030, 0.100), (0.100, 0.150))   # s after a note start
ATTACK_CAP_ST = 24.0              # timbreAttack: semitones at most per window
MOTION_GROUPS = 8                 # 64 mel bands -> 8 groups of 8
MOTION_FLOOR_MARGIN_DB = 6.0      # a group whose reference mean lies this close to the floor is dropped
MOTION_RATE = 100.0               # frames/s the detrended curves are resampled to
MOTION_MIN_HELD_S = 1.0
MOTION_MIN_PERIODS = 2.0          # a band needs this many periods of its lower edge in the held part
MOTION_BANDS = ((0.6, 0.85), (0.85, 1.2), (1.2, 1.7), (1.7, 2.4), (2.4, 3.4),
                (3.4, 4.8), (4.8, 6.8), (6.8, 9.6), (9.6, 13.6), (13.6, 19.2))   # Hz, half-octave
MOTION_REPORT_MIN_DB = 0.5        # the report names no motion band below this swing
WIDTH_FRAME_S = 0.100
WIDTH_GATE_DB = 40.0              # widthMotion frames below the reference's loudest frame - this are skipped
CENTROID_WINDOWS = ((0.000, 0.030), (0.030, 0.100), (0.100, 0.200), (0.200, 0.400))   # report

STAGE1_PARTS = ("timbreMean", "timbreSeq", "envelope", "segTimbre", "segEnvelope", "articulation", "width")
STAGE2_PARTS = ("timbreAttack", "motion", "widthMotion")

# Stage-2 weights, frozen by an offline procedure (no JASS): timbreAttack 0.25 = the smallest of
# {0.25, 0.5, 1, 2} with which the bright Warm Bite Bass match (the maintainer: clearly closer) beats
# the dull one by >= 15 % (25.4 %); motion 3 = the smallest of {0.5, 1, 2, 3, 4} with which a beating
# candidate beats an in-tune one by >= 15 % (the 3 Hz pair: 2 -> 14.8 %, 3 -> 18.2 %); widthMotion
# 10 like width.
DEFAULT_WEIGHTS = {
    "note":   {"timbreMean": 1.0, "timbreSeq": 0.5, "envelope": 0.5, "width": 10.0,
               "timbreAttack": 0.25, "motion": 3.0, "widthMotion": 10.0},
    "figure": {"timbreMean": 1.0, "segTimbre": 0.5, "segEnvelope": 0.5, "articulation": 10.0, "width": 10.0,
               "timbreAttack": 0.25, "motion": 3.0, "widthMotion": 10.0},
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


def mel_power(mono, sr, weight=None):
    """Mel power per frame, shape (frames, 64); weight: a power factor per FFT bin."""
    n = len(mono)
    frames = max(1, 1 + int(np.ceil(max(0, n - N_FFT) / HOP)))
    padded = np.zeros((frames - 1) * HOP + N_FFT)
    padded[:n] = mono
    idx = np.arange(N_FFT)[None, :] + HOP * np.arange(frames)[:, None]
    win = np.hanning(N_FFT)
    power = np.abs(np.fft.rfft(padded[idx] * win, axis=1)) ** 2
    if weight is not None:
        power = power * weight
    return power @ mel_bank(sr).T


def mel_power_short(mono, sr):
    """Stage 2: mel power per short-hop frame, shape (frames, 64). FFT 2048 (so the mel bank and its
    cache are shared with mel_power), hop 256, Hann; frame k is centred on sample k * 256 (the signal
    is zero-padded by N_FFT / 2 in front), so its time is k * 256 / sr."""
    n = len(mono)
    frames = max(1, -(-n // SHORT_HOP))
    half = N_FFT // 2
    padded = np.zeros((frames - 1) * SHORT_HOP + N_FFT)
    take = min(n, len(padded) - half)
    padded[half: half + take] = mono[:take]
    win = np.hanning(N_FFT)
    bank = mel_bank(sr).T
    out = np.empty((frames, N_MELS))
    chunk = 512   # frames per FFT batch: bounded memory for long clips
    for k0 in range(0, frames, chunk):
        k1 = min(frames, k0 + chunk)
        idx = np.arange(N_FFT)[None, :] + SHORT_HOP * np.arange(k0, k1)[:, None]
        out[k0:k1] = (np.abs(np.fft.rfft(padded[idx] * win, axis=1)) ** 2) @ bank
    return out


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
        self._mel_short = None

    @property
    def mel_short(self):
        """Short-hop mel power (stage 2), computed on first use."""
        if self._mel_short is None:
            self._mel_short = mel_power_short(self.mono, self.sr)
        return self._mel_short

    def shifted(self, samples):
        """The same clip rotated by `samples` (a looping figure that started at another step)."""
        return Signal(np.roll(self.x, samples, axis=0) / self.gain, self.sr) if samples else self


def a_weight(freqs):
    """The A curve (IEC 61672) as a power factor: how much less the ear hears of a frequency."""
    f2 = np.asarray(freqs, dtype=float) ** 2
    a = 12194.0 ** 2 * f2 ** 2 / ((f2 + 20.6 ** 2) * np.sqrt((f2 + 107.7 ** 2) * (f2 + 737.9 ** 2)) * (f2 + 12194.0 ** 2))
    return (1.2589 * a) ** 2


def ear_pattern(x, sr):
    """Roughly what the ear gets of a clip: per channel, frame and mel band the A-weighted power, at
    equal total, to the power 0.3 (loudness). A band 40 dB down counts 6 % of the loudest one."""
    x = x[:, None] if x.ndim == 1 else x
    w = a_weight(np.fft.rfftfreq(N_FFT, 1.0 / sr))
    p = np.stack([mel_power(x[:, c], sr, w) for c in range(x.shape[1])])
    return (p / max(float(p.sum()), EPS)) ** EAR_EXPONENT


def ear_distance(a, b):
    """How different two ear_patterns of one shape are, in percent of their loudness (0 .. 200)."""
    return float(200.0 * np.abs(a - b).sum() / max(float(a.sum() + b.sum()), EPS))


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


def compare(ref, cand, mode="note", weights=None, segments=None, notes=None, info=None):
    """(score, parts) - lower is better. segments: start times (s) of the reference's notes - the
    figure's segments, and in both modes where the envelope weighs the attack (note mode without
    segments: t = 0). notes: the note windows [(start, hold end)] in seconds for the stage-2 parts
    (identical for reference and candidate); default: note_windows(ref, segments). info: a dict
    that receives "skipped" - stage-2 parts / bands left out and why (the report)."""
    if mode not in MODES:
        raise FeatureError(f"mode is one of {', '.join(MODES)}")
    w = dict(DEFAULT_WEIGHTS[mode])
    w.update(weights or {})
    if cand.silent:
        return 1.0e3, {"silent": True}
    parts = _stage1_parts(ref, cand, mode, segments)
    windows = note_windows(ref, mode, segments, notes)
    skipped = []
    ta = timbre_attack(ref, cand, windows)
    if ta is not None:
        parts["timbreAttack"] = ta
    else:
        skipped.append("timbreAttack: every attack window silent in both signals")
    mo = motion_distance(ref, cand, windows, mode, skipped)
    if mo is not None:
        parts["motion"] = mo
    if ref.stereo:
        wm = width_motion(ref, cand, windows)
        if wm is not None:
            parts["widthMotion"] = wm
        else:
            skipped.append("widthMotion: fewer than 2 loud 100 ms frames in the held parts")
    if info is not None:
        info["skipped"] = skipped
        info["windows"] = windows
    score = sum(w.get(k, 0.0) * v for k, v in parts.items() if k in w)
    return float(score), parts


def stage1_score(parts, mode, weights=None):
    """The weighted sum of the stage-1 parts only: old totals stay comparable."""
    w = dict(DEFAULT_WEIGHTS[mode])
    w.update(weights or {})
    return float(sum(w.get(k, 0.0) * v for k, v in parts.items() if k in STAGE1_PARTS))


def _stage1_parts(ref, cand, mode, segments):
    """The stage-1 parts, unchanged since a9d73bb (selftest's golden numbers)."""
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
    return parts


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


# ---- stage 2: attack, motion, width motion ------------------------------------------------

def note_windows(ref, mode, segments=None, notes=None):
    """[(start, hold end)] in seconds, inside the clip. notes (given by the caller from the
    stimulus' note-offs or run.json "hold") win; else each segment start runs to the next start
    (note mode without segments: one note from t = 0) or the clip end."""
    dur = len(ref.mono) / ref.sr
    if notes:
        out = [(float(t0), float(min(t1, dur))) for t0, t1 in notes if 0.0 <= t0 < dur and t1 > t0]
        if out:
            return out
    starts = sorted(t for t in (segments if segments else [0.0]) if 0.0 <= t < dur) or [0.0]
    if mode == "note" and not segments:
        starts = [0.0]
    return list(zip(starts, starts[1:] + [dur]))


def _frame_slice(a, b, sr, n_frames):
    """Short-hop frames whose centres lie in [a, b) seconds (half-open)."""
    k0 = max(0, int(np.ceil(a * sr / SHORT_HOP - 1e-9)))
    k1 = min(n_frames, int(np.ceil(b * sr / SHORT_HOP - 1e-9)))
    return slice(k0, max(k0, k1))


def _short_floor(ref):
    """The short-hop spectrogram's own floor: its reference maximum - SPEC_RANGE_DB."""
    return 10.0 * np.log10(max(float(ref.mel_short.max()), EPS)) - SPEC_RANGE_DB


def timbre_attack(ref, cand, windows):
    """Attack brightness: per note, |12 log2(candidate centroid / reference centroid)| in semitones
    (capped at ATTACK_CAP_ST) in each of ATTACK_WINDOWS after the start; a window where only one
    signal is silent (RMS below the reference's loudest 10 ms frame - ENV_RANGE_DB) counts the cap,
    one where both are is skipped. Mean over the windows, then over the notes; None when nothing
    was measured. Level-free (a ratio). (A band-shape version - per-band dB with the level
    removed - ranked a dull render above a bright one: the ear hears how bright the bite is, not
    where exactly a resonance peak sits.)"""
    gate = max(float(ref.env.max()), EPS) * 10.0 ** (-ENV_RANGE_DB / 20.0)
    sr = ref.sr
    per_note = []
    for t0, t1 in windows:
        ds = []
        for a, b in ATTACK_WINDOWS:
            if a >= t1 - t0:   # past the note's hold end: the next onset is not this attack
                continue
            b = min(b, t1 - t0)
            i0, i1 = int(round((t0 + a) * sr)), int(round((t0 + b) * sr))
            r, c = ref.mono[i0:i1], cand.mono[i0:i1]
            if len(r) < 2:
                continue
            r_silent = not np.sqrt(np.mean(r ** 2)) >= gate
            c_silent = len(c) < 2 or not np.sqrt(np.mean(c ** 2)) >= gate
            if r_silent and c_silent:
                continue
            if r_silent or c_silent:
                ds.append(ATTACK_CAP_ST)
                continue
            cr, cc = centroid(ref.mono, sr, t0 + a, t0 + b), centroid(cand.mono, sr, t0 + a, t0 + b)
            if cr is None or cc is None:
                ds.append(ATTACK_CAP_ST)
                continue
            ds.append(min(ATTACK_CAP_ST, abs(12.0 * np.log2(cc / cr))))
        if ds:
            per_note.append(float(np.mean(ds)))
    return float(np.mean(per_note)) if per_note else None


def _group_db(p, floor):
    """Mel power (frames, 64) -> dB per group of 8 bands (frames, 8), clamped to the floor."""
    g = p.reshape(len(p), MOTION_GROUPS, N_MELS // MOTION_GROUPS).sum(axis=2)
    return _db(g, floor)


def band_label(i):
    lo, hi = MOTION_BANDS[i]
    return f"{lo:g}-{hi:g} Hz"


def _swing(times, y):
    """RMS swing in dB per MOTION_BANDS band of each column of y (frames, groups): detrended with a
    2nd-order polynomial, resampled to MOTION_RATE, Hann spectrum normalised by Parseval (a sine of
    amplitude A dB inside a band yields A / sqrt(2)). Returns (len(MOTION_BANDS), groups)."""
    tt = times - times.mean()
    coef = np.polyfit(tt, y, 2)
    y = y - np.vander(tt, 3) @ coef
    grid = np.arange(times[0], times[-1] + 1e-9, 1.0 / MOTION_RATE)
    yr = np.stack([np.interp(grid, times, y[:, g]) for g in range(y.shape[1])], axis=1)
    n = len(grid)
    w = np.hanning(n)
    spec = np.fft.rfft(yr * w[:, None], axis=0)
    p = 2.0 * np.abs(spec) ** 2 / (n * np.sum(w * w))
    p[0] /= 2.0
    if n % 2 == 0:
        p[-1] /= 2.0
    f = np.fft.rfftfreq(n, 1.0 / MOTION_RATE)
    return np.stack([np.sqrt(p[(f >= lo) & (f < hi)].sum(axis=0)) for lo, hi in MOTION_BANDS], axis=0)


def motion_profiles(ref, cand, windows, mode="note", skipped=None):
    """Per qualifying note: (start, ref swings, cand swings, kept bands) - swings of shape
    (bands, kept groups), dB. A note qualifies with a held part (start + ATTACK_S .. hold end) of at
    least MOTION_MIN_HELD_S; in figure mode only such segments count. Reasons go to skipped."""
    rp = ref.mel_short
    cp = _fit(cand.mel_short, len(rp)) if cand is not None else None
    floor = _short_floor(ref)
    rg = _group_db(rp, floor)
    cg = _group_db(cp, floor) if cp is not None else None
    out = []
    short = []
    for t0, t1 in windows:
        hs = t0 + ATTACK_S
        held = t1 - hs
        if held < MOTION_MIN_HELD_S:
            short.append(f"{t0:.2f} s ({max(held, 0.0):.2f} s held)")
            continue
        s = _frame_slice(hs, t1, ref.sr, len(rp))
        if s.stop - s.start < 8:
            short.append(f"{t0:.2f} s (too few frames)")
            continue
        keep = rg[s].mean(axis=0) > floor + MOTION_FLOOR_MARGIN_DB
        if not keep.any():
            if skipped is not None:
                skipped.append(f"motion: every band group within {MOTION_FLOOR_MARGIN_DB:g} dB of the floor at {t0:.2f} s")
            continue
        times = np.arange(s.start, s.stop) * SHORT_HOP / ref.sr
        f = np.fft.rfftfreq(len(np.arange(times[0], times[-1] + 1e-9, 1.0 / MOTION_RATE)), 1.0 / MOTION_RATE)
        no_bin = [i for i, (lo, hi) in enumerate(MOTION_BANDS)
                  if held >= MOTION_MIN_PERIODS / lo and not ((f >= lo) & (f < hi)).any()]
        bands = [i for i, (lo, _) in enumerate(MOTION_BANDS)
                 if held >= MOTION_MIN_PERIODS / lo and i not in no_bin]
        rv = _swing(times, rg[s][:, keep])[bands]
        cv = _swing(times, cg[s][:, keep])[bands] if cg is not None else None
        dropped_bands = [band_label(i) for i, (lo, _) in enumerate(MOTION_BANDS) if held < MOTION_MIN_PERIODS / lo]
        if skipped is not None and no_bin and not out:
            skipped.append(f"motion: band(s) {', '.join(band_label(i) for i in no_bin)} skipped - no spectrum "
                           f"bin inside at {held:.2f} s held")
        if skipped is not None and dropped_bands and not out:
            skipped.append(f"motion: band(s) {', '.join(dropped_bands)} skipped - fewer than "
                           f"{MOTION_MIN_PERIODS:g} periods in {held:.2f} s held")
        if skipped is not None and not keep.all() and not out:
            skipped.append(f"motion: {int((~keep).sum())} of {MOTION_GROUPS} band groups dropped "
                           f"(reference within {MOTION_FLOOR_MARGIN_DB:g} dB of the floor)")
        out.append((t0, rv, cv, bands))
    if skipped is not None and short and not out:
        skipped.append(f"motion: skipped - no note held >= {MOTION_MIN_HELD_S:g} s after its "
                       f"{ATTACK_S * 1000:.0f} ms attack ({'; '.join(short[:4])}{' ...' if len(short) > 4 else ''})")
    return out


def motion_distance(ref, cand, windows, mode="note", skipped=None):
    """Mean |swing difference| in dB over kept groups x bands, averaged over the qualifying notes;
    None (skipped) without one."""
    prof = motion_profiles(ref, cand, windows, mode, skipped)
    if not prof:
        return None
    return float(np.mean([np.mean(np.abs(rv - cv)) for _, rv, cv, _ in prof]))


def strongest_motion(swings, bands):
    """(band label, swing dB) of the largest swing over groups x bands, or None below
    MOTION_REPORT_MIN_DB."""
    per_band = swings.max(axis=1)
    i = int(np.argmax(per_band))
    if per_band[i] < MOTION_REPORT_MIN_DB:
        return None
    return band_label(bands[i]), float(per_band[i])


def _frame_corr(x):
    if x.shape[1] < 2:
        return 1.0
    return correlation(x)


def width_motion(ref, cand, windows):
    """|std of the per-100-ms L/R correlation, reference - candidate| over the held parts; frames
    whose reference mono RMS lies below the loudest such frame - WIDTH_GATE_DB are skipped for
    both. None with fewer than 2 frames."""
    hop = int(round(WIDTH_FRAME_S * ref.sr))
    starts = []
    n = len(ref.mono)
    for t0, t1 in windows:
        a, b = int(round((t0 + ATTACK_S) * ref.sr)), min(n, int(round(t1 * ref.sr)))
        starts.extend(range(a, b - hop + 1, hop))
    if len(starts) < 2:
        return None
    rms = np.array([np.sqrt(np.mean(ref.mono[s: s + hop] ** 2)) for s in starts])
    db = 20.0 * np.log10(np.maximum(rms, EPS))
    kept = [s for s, d in zip(starts, db) if d >= db.max() - WIDTH_GATE_DB]
    if len(kept) < 2:
        return None
    cx = fit_audio(cand.x, n)
    rc = [_frame_corr(ref.x[s: s + hop]) for s in kept]
    cc = [_frame_corr(cx[s: s + hop]) for s in kept]
    return float(abs(np.std(rc) - np.std(cc)))


def centroid(mono, sr, t0, t1):
    """Spectral centroid (Hz) of mono in [t0, t1) s: one Hann-windowed FFT over the window, the
    power-weighted mean frequency over 20 Hz - 20 kHz. None for an empty or silent window."""
    seg = mono[max(0, int(round(t0 * sr))): max(0, int(round(t1 * sr)))]
    if len(seg) < 2:
        return None
    p = np.abs(np.fft.rfft(seg * np.hanning(len(seg)))) ** 2
    f = np.fft.rfftfreq(len(seg), 1.0 / sr)
    m = (f >= MEL_FMIN) & (f <= MEL_FMAX)
    tot = float(p[m].sum())
    return float(np.sum(f[m] * p[m]) / tot) if tot > 0.0 else None


def describe(ref, cand, windows, mode="note"):
    """The report's "Attack and motion" numbers: centroids after the first note start, the
    strongest motion band of each signal, and what was skipped."""
    t0 = windows[0][0] if windows else 0.0
    cents = [(a, b, centroid(ref.mono, ref.sr, t0 + a, t0 + b),
              centroid(cand.mono, cand.sr, t0 + a, t0 + b) if cand is not None else None)
             for a, b in CENTROID_WINDOWS]
    skipped = []
    prof = motion_profiles(ref, cand, windows, mode, skipped)
    motion = None
    if prof:
        _, rv, cv, bands = prof[0]
        motion = {"ref": strongest_motion(rv, bands),
                  "cand": strongest_motion(cv, bands) if cv is not None else None,
                  "start": prof[0][0]}
    return {"start": t0, "centroids": cents, "motion": motion, "skipped": skipped}
