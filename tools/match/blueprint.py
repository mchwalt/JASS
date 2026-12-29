r"""Story 19.5a - sound blueprint: measure what a sound is made of, before anything is searched.

Four commands; numpy (the tools/match exception to the standard-library rule, DEVELOPER_GUIDE
3.4); run with `python -I`.

    python -I tools/match/blueprint.py measure --ref WAV --note C2 [--hold S] [--velocity V] [--out DIR] [--force]
    python -I tools/match/blueprint.py show RUN
    python -I tools/match/blueprint.py check RUN [--live] [--port N]
    python -I tools/match/blueprint.py audition RUN [--port N]

measure   (no JASS) reads one held note of a reference - only the WAV, never a preset - and
          writes reference.wav (a copy), measurements.json (flat keys) and measurements.md into
          the run folder (default %AppData%\JASS\Match\rebuild\<name>-<time>\; refused inside the
          repo; a folder that already holds measurements.json only with --force). The note is
          known (--note), so partials are read on a grid of k * f0 / 2.
show      writes RUN\blueprint.md from RUN\blueprint.json + measurements.json (never edit the .md).
check     refuses a blueprint (exit 2, one line per problem): a line without measurements, a
          measurement key not in measurements.json, a confidence outside high / medium / low, a
          must line with an alternative that enables no module, duplicate ids, an alternative
          identical to its default, two lines (or a line and the frame) setting the same param.
          --live also asks the running JASS (param.get, read-only, no session) for every param id,
          every choice text and every module's switch.
audition  (live, silences the speakers during renders - announce it): renders the blueprint's
          default build and one build per alternative, each from app.reset, loudness-matched to
          the reference, into RUN\audition\ and writes RUN\audition.md.

Exit codes: 0 done, 1 a channel / render error, 2 usage or a refused blueprint.
"""
import datetime
import json
import math
import os
import shutil
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)   # python -I does not put the script's folder on sys.path

try:
    import numpy as np   # noqa: E402
except ImportError:
    np = None
import jass_match    # noqa: E402  - channel, LAYERS pin, apply_start, note names, repo refusal: one source
import jass_play     # noqa: E402
if np is not None:
    import features   # noqa: E402  - WAV I/O, envelope, centroid
else:
    features = type("features", (), {"FeatureError": type("FeatureError", (ValueError,), {})})

GRID_MAX_HZ = 8000.0          # partials are read up to here
BIN_HZ = 0.25                 # zero-padded bin spacing at most
GRID_CENTS = 30.0             # a partial is read within max(+-30 cents, +-1 raw bin) of its grid point
GRID_MIN_PERIODS = 8          # spectrum windows hold at least this many periods of f0 / 2
EARLY = (0.030, 0.280)        # s after the onset
LATE_SHARE = 0.40             # the late window: the last 40 % of the hold
OFFGRID_DB = -40.0            # off-grid peaks above this (re the strongest grid partial)
OFFGRID_SIDELOBE_BINS = 3     # ... and further than this many raw bins from a grid point (Hann side lobes)
OFFGRID_LIST = 5              # the loudest off-grid peaks listed
HOLD_BAND_DB = 3.0            # hold end: the last 10 ms frame within this of the middle half's median
SOUNDING_DB = 40.0            # the sounding part: frames within this of the loudest
ONSET_DB = 40.0               # onset: first sample above the peak sample - this
TRACK_HOP = 0.010             # per-partial tracks (M2, M5)
TRACK_FLOOR_DB = 60.0         # a track is clamped this far below its own maximum
MOTION_PARTIALS = 6
MOTION_MAX_HZ = 25.0
SWEEP_MULTIPLES = (1, 2, 4, 8, 12, 16, 24, 32)   # x f0 (M5)
SWEEP_FALL_DB = 20.0
SWEEP_PROMINENCE_DB = 3.0     # a track's peak counts when it lies this far above its level at the onset or the hold end
SWEEP_STEP_S = 0.050          # M5.peakSweep sampled every 50 ms ...
SWEEP_SPAN_S = 1.0            # ... over the first second of the hold
SWEEP_TRACK_DB = 60.0         # tracks quieter than the loudest track - this take no part in the sweep
SWEEP_MIN_STEP_S = 0.020      # a sweep: peak times rising by more than this toward lower partials
COMB_RANGE_DB = 50.0          # M7 comb spread over grid partials within this of the strongest
WIDTH_FRAME_S = 0.100
CONFIDENCES = ("high", "medium", "low")
DEFAULT_VELOCITY = 100

# Modules that neither sound nor change the sound by themselves (modulation sources, the envelope).
QUIET_MODULES = {"envelopeadsr", "lfo", "lfo1", "lfo2", "lfo3", "lfo4", "chaos", "modmatrix", "glide"}
# Module id -> its enable parameter (the specs' enableParamId; not <id>On throughout).
MODULE_ENABLE = {
    "osc1": "osc1On", "osc2": "osc2On", "osc3": "osc3On", "sub": "subOn", "noise": "noiseOn",
    "wavetable": "wavetableOn", "sampler": "samplerOn", "stringkarplus": "karplusOn", "grain": "grainOn",
    "mixmode": "mixModeOn", "filter": "filterOn", "comb": "combOn", "formant": "formantOn", "vocoder": "vocoderOn", "distortion": "distortionOn",
    "wavefold": "wavefoldOn", "bitcrush": "bitcrushOn", "chorus": "chorusOn", "phaser": "phaserOn",
    "delay": "delayOn", "reverb": "reverbOn", "compressor": "compOn", "stereo": "stereoOn",
    "envelopeadsr": "adsrOn", "pitchenv": "pitchEnvOn", "lfo": "lfo1On", "lfo1": "lfo1On", "lfo2": "lfo2On",
    "lfo3": "lfo3On", "lfo4": "lfo4On", "chaos": "chaosOn", "modmatrix": "modMatrixOn", "glide": "glideOn",
    "arpeggiator": "arpOn", "stepseq": "seqOn", "perc": "percOn",
}


class UsageError(ValueError):
    pass


def _need_numpy():
    if np is None:
        raise UsageError("numpy missing - tools/match needs it: python -m pip install numpy")


def note_f0(note):
    try:
        n = jass_play.parse_note(str(note).strip())
    except ValueError as e:
        raise UsageError(f"--note: {e}") from None
    return n, 440.0 * 2.0 ** ((n - 69) / 12.0)


def _db(p, floor=-200.0):
    return float(max(10.0 * math.log10(p), floor)) if p > 0 else floor


# ---- measure: the analysis -----------------------------------------------------------------

def find_onset(mono, sr):
    peak = float(np.max(np.abs(mono))) if len(mono) else 0.0
    if peak <= 0.0:
        return 0.0
    above = np.nonzero(np.abs(mono) >= peak * 10.0 ** (-ONSET_DB / 20.0))[0]
    return float(above[0] / sr) if len(above) else 0.0


def env_db(mono, sr):
    env, hop = features.envelope(mono, sr)
    return 20.0 * np.log10(np.maximum(env, 1e-12)), hop / sr


def detect_hold(mono, sr, onset):
    """The hold end (s): the last 10 ms frame within HOLD_BAND_DB of the median level of the middle
    half of the sounding part (frames within SOUNDING_DB of the loudest, first .. last)."""
    db, step = env_db(mono, sr)
    loud = np.nonzero(db >= db.max() - SOUNDING_DB)[0]
    first = max(int(loud[0]), int(onset / step))
    last = int(loud[-1])
    n = last - first + 1
    mid = db[first + n // 4: first + max(n // 4 + 1, (3 * n) // 4)]
    med = float(np.median(mid))
    near = np.nonzero(np.abs(db[first: last + 1] - med) <= HOLD_BAND_DB)[0]
    end_frame = first + int(near[-1]) if len(near) else last
    return min(len(mono) / sr, (end_frame + 1) * step)


def spectrum(x, sr, t0, t1):
    """Per-channel power spectra of x[t0:t1] (Hann), zero-padded to <= BIN_HZ spacing.
    Returns (freqs, power per channel (ch, bins), raw bin width in Hz)."""
    seg = x[int(round(t0 * sr)): int(round(t1 * sr))]
    n = len(seg)
    nfft = 1 << int(math.ceil(math.log2(max(n, sr / BIN_HZ))))
    w = np.hanning(n)
    p = np.abs(np.fft.rfft(seg * w[:, None], n=nfft, axis=0)) ** 2
    return np.fft.rfftfreq(nfft, 1.0 / sr), p.T, sr / n


def windows_for(onset, hold, f0, dur):
    """(early, late) windows in seconds; each holds >= GRID_MIN_PERIODS periods of f0 / 2."""
    need = GRID_MIN_PERIODS / (f0 / 2.0)
    e0 = onset + EARLY[0]
    e1 = min(dur, max(onset + EARLY[1], e0 + need))
    l1 = min(dur, max(hold, e0 + need))
    l0 = max(e0, min(onset + (1.0 - LATE_SHARE) * (hold - onset), l1 - need))
    return (e0, e1), (l0, l1)


def read_grid(freqs, power, raw_bin, f0):
    """Grid partials k * f0 / 2 (k = 1 .. up to GRID_MAX_HZ): per k (Hz, power summed over the
    channels, power per channel, cents off the grid point). The peak within max(+-GRID_CENTS,
    +-1 raw bin) of the grid point, never past half the grid spacing."""
    tot = power.sum(axis=0)
    df = freqs[1] - freqs[0]
    spacing = f0 / 2.0
    out = []
    k = 1
    while k * spacing <= min(GRID_MAX_HZ, freqs[-1]):
        fk = k * spacing
        half = min(max(fk * (2.0 ** (GRID_CENTS / 1200.0) - 1.0), raw_bin), 0.5 * spacing)
        i0, i1 = int(math.ceil((fk - half) / df)), int(math.floor((fk + half) / df))
        i0, i1 = max(i0, 1), max(min(i1, len(tot) - 1), max(i0, 1))
        i = i0 + int(np.argmax(tot[i0: i1 + 1]))
        fp = freqs[i]
        if i0 < i < i1 and tot[i] > 0:   # a true peak: parabolic interpolation on dB for the frequency
            a, b, c = (10.0 * math.log10(max(float(tot[j]), 1e-300)) for j in (i - 1, i, i + 1))
            den = a - 2 * b + c
            if den < 0:
                fp = freqs[i] + max(-0.5, min(0.5, 0.5 * (a - c) / den)) * df
        out.append((fk, float(tot[i]), [float(c[i]) for c in power], 1200.0 * math.log2(fp / fk)))
        k += 1
    return out


def offgrid_peaks(freqs, power, raw_bin, f0, ref_p):
    """Local maxima above OFFGRID_DB (re ref_p) farther than max(GRID_CENTS, OFFGRID_SIDELOBE_BINS raw
    bins) from every grid point (the Hann side lobes of a strong partial are not peaks of their own)."""
    tot = power.sum(axis=0)
    df = freqs[1] - freqs[0]
    lim = ref_p * 10.0 ** (OFFGRID_DB / 10.0)
    span = max(1, int(round(raw_bin / df)))
    m = (freqs > 10.0) & (freqs <= GRID_MAX_HZ) & (tot > lim)
    cand = np.nonzero(m)[0]
    peaks = []
    spacing = f0 / 2.0
    for i in cand:
        lo, hi = max(0, i - span), min(len(tot), i + span + 1)
        if tot[i] < tot[lo:hi].max():
            continue
        f = freqs[i]
        k = max(1, int(round(f / spacing)))
        fk = k * spacing
        if abs(1200.0 * math.log2(f / fk)) <= GRID_CENTS or abs(f - fk) <= OFFGRID_SIDELOBE_BINS * raw_bin:
            continue
        peaks.append((float(f), _db(tot[i] / ref_p)))
    peaks.sort(key=lambda p: -p[1])
    return peaks


def track_partials(x, sr, freqs, t0, t1, spacing):
    """Narrow-band level tracks (dB, power summed over the channels) of the given frequencies:
    a Hann window of 4 / grid spacing seconds, centred every TRACK_HOP from t0 to t1.
    Returns (times, dB array (frames, partials))."""
    n = max(16, int(round(4.0 / spacing * sr)))
    half = n // 2
    times = np.arange(t0, t1 + 1e-9, TRACK_HOP)
    xp = np.concatenate([np.zeros((half, x.shape[1])), x, np.zeros((n, x.shape[1]))], axis=0)
    starts = np.round(times * sr).astype(int)
    w = np.hanning(n)
    tn = np.arange(n) / sr
    basis = np.exp(-2j * np.pi * np.outer(tn, np.asarray(freqs, dtype=float))) * w[:, None]
    p = np.zeros((len(times), len(freqs)))
    idx = starts[:, None] + np.arange(n)[None, :]
    for c in range(x.shape[1]):
        frames = xp[:, c][idx]
        p += np.abs(frames @ basis) ** 2
    amp2 = p * (2.0 / w.sum()) ** 2
    return times, 10.0 * np.log10(np.maximum(amp2, 1e-24))


def am_rate(times, db, min_rate):
    """(rate Hz, depth dB, at edge) of the strongest periodic swing of a level track in min_rate ..
    MOTION_MAX_HZ: the track clamped TRACK_FLOOR_DB below its maximum, 2nd-order detrended, Hann
    spectrum (zero-padded), interpolated peak; depth = the swing's amplitude in dB. "at edge": the
    largest value sits on the band's edge, not on a peak (movement slower than measurable)."""
    y = np.maximum(db, db.max() - TRACK_FLOOR_DB)
    tt = times - times.mean()
    y = y - np.vander(tt, 3) @ np.polyfit(tt, y, 2)
    w = np.hanning(len(y))
    nfft = 1 << int(math.ceil(math.log2(len(y) * 16)))
    spec = np.abs(np.fft.rfft(y * w, n=nfft))
    f = np.fft.rfftfreq(nfft, TRACK_HOP)
    band = np.nonzero((f >= min_rate) & (f <= MOTION_MAX_HZ))[0]
    if len(band) == 0:
        return None, None, True
    i = band[int(np.argmax(spec[band]))]
    rate = float(f[i])
    a, b, c = spec[i - 1], spec[i], spec[min(i + 1, len(spec) - 1)]
    edge = not (b >= a and b >= c)   # the band's edge, not a peak: slower (or faster) movement dominates
    if not edge:
        d = a - 2 * b + c
        if d < 0:
            rate = float(f[i] + min(0.5, max(-0.5, 0.5 * (a - c) / d)) * (f[1] - f[0]))
    return rate, float(2.0 * spec[i] / w.sum()), edge


def analyse(x, sr, note, hold=None, onset=None):
    """The measurements of one held note: (values {flat key: number}, info {onset, hold, windows}).
    hold / onset given (audition: the reference's) make the windows identical."""
    _need_numpy()
    if x.ndim == 1:
        x = x[:, None]
    midi, f0 = note_f0(note)
    mono = x.mean(axis=1)
    dur = len(mono) / sr
    if not np.any(mono):
        raise UsageError("the file is silent")
    on = find_onset(mono, sr) if onset is None else float(onset)
    hold_src = "--hold" if hold is not None else "detected"
    he = detect_hold(mono, sr, on) if hold is None else float(hold)
    if not on < he <= dur + 1e-9:
        raise UsageError(f"hold end {he:.3f} s is not after the onset ({on:.3f} s) inside the file ({dur:.3f} s)")
    if f0 > min(GRID_MAX_HZ, sr / 2.0):
        raise UsageError(f"note {note} ({f0:.0f} Hz) lies above the partial grid's limit "
                         f"({min(GRID_MAX_HZ, sr / 2.0):.0f} Hz)")
    need = GRID_MIN_PERIODS / (f0 / 2.0)
    if dur - on < EARLY[0] + need:
        raise UsageError(f"the note is too short: the spectra need {EARLY[0] + need:.3f} s after the onset "
                         f"({GRID_MIN_PERIODS} periods of f0 / 2)")
    V = {}
    early, late = windows_for(on, he, f0, dur)
    grids = {}
    for name, (t0, t1) in (("early", early), ("late", late)):
        freqs, power, raw_bin = spectrum(x, sr, t0, t1)
        g = read_grid(freqs, power, raw_bin, f0)
        grids[name] = g
        ref_p = max(p for _, p, _, _ in g)
        if not ref_p > 0.0:
            raise UsageError(f"the {name} window ({t0:.3f} .. {t1:.3f} s) is silent - check the onset / --hold")
        V[f"M1.{name}.startS"], V[f"M1.{name}.endS"] = round(t0, 4), round(t1, 4)
        V[f"M1.{name}.rawBinHz"] = raw_bin
        if name == "late":   # a short hold at a low pitch: the late window reaches past the note-off
            V["M1.late.pastHold"] = 1 if t1 > he + 1e-6 else 0
        strongest = max(range(len(g)), key=lambda i: g[i][1])
        V[f"M1.{name}.strongestK"] = strongest + 1
        V[f"M1.{name}.strongestHz"] = g[strongest][0]
        for k, (fk, p, _, cents) in enumerate(g, start=1):
            lvl = _db(p / ref_p)
            V[f"M1.{name}.k{k}.dB"] = lvl
            if lvl > -60.0:
                V[f"M1.{name}.k{k}.cents"] = cents
        off = offgrid_peaks(freqs, power, raw_bin, f0, ref_p)
        V[f"M1.offgrid.{name}.count"] = len(off)
        for i, (f, lvl) in enumerate(off[:OFFGRID_LIST], start=1):
            V[f"M1.offgrid.{name}.{i}.hz"] = f
            V[f"M1.offgrid.{name}.{i}.dB"] = lvl
        # M3 / M4: the octave below, the octave above, odd multiples of f0 / 2
        lv = [p for _, p, _, _ in g]
        V[f"M3.subOctave.{name}"] = _db(lv[0] / lv[1]) if len(lv) > 1 and lv[1] > 0 else -200.0
        V[f"M3.octaveUp.{name}"] = _db(lv[3] / lv[1]) if len(lv) > 3 and lv[1] > 0 else -200.0
        even = sum(lv[k - 1] for k in range(2, len(lv) + 1, 2))
        odd = sum(lv[k - 1] for k in range(3, len(lv) + 1, 2))
        odd3 = sum(lv[k - 1] for k in (3, 5, 7) if k <= len(lv))
        V[f"M4.oddEnergy.{name}"] = _db(odd / even) if even > 0 else -200.0
        V[f"M4.oddEnergy.{name}_357"] = _db(odd3 / even) if even > 0 else -200.0
        # M7: comb spread, the per-partial L - R level over the grid partials near the top
        if x.shape[1] >= 2:
            diffs = [10.0 * math.log10(max(c[0], 1e-30) / max(c[1], 1e-30))
                     for _, p, c, _ in g if p >= ref_p * 10.0 ** (-COMB_RANGE_DB / 10.0)]
        else:
            diffs = [0.0]
        V[f"M7.stereo.combStd.{name}"] = float(np.std(diffs))
        V[f"M7.stereo.combRange.{name}"] = float(max(diffs) - min(diffs))
        # M5.rolloff: mean level of the f0 series per octave band, and the step between bands
        if name == "late":
            levels = [(fk, _db(p / ref_p)) for k, (fk, p, _, _) in enumerate(g, start=1) if k % 2 == 0]
            bands = []
            j = 0
            while f0 * 2 ** j <= GRID_MAX_HZ:
                lo, hi = f0 * 2 ** j, f0 * 2 ** (j + 1)
                inb = [lvl for fk, lvl in levels if lo - 1e-6 <= fk < hi - 1e-6]
                if not inb:
                    break
                bands.append(float(np.mean(inb)))
                V[f"M5.rolloff.late.oct{j}.dB"] = bands[-1]
                if j > 0:
                    V[f"M5.rolloff.late.oct{j}.slopeDbPerOct"] = bands[-1] - bands[-2]
                j += 1
    # M2: AM rate / depth of the 6 strongest partials (late window), own tracker over the hold
    spacing = f0 / 2.0
    held = he - on
    min_rate = 2.0 / held
    V["M2.motion.heldS"] = held
    V["M2.motion.minRateHz"] = min_rate
    order = sorted(range(len(grids["late"])), key=lambda i: -grids["late"][i][1])[:MOTION_PARTIALS]
    ks = sorted(i + 1 for i in order)
    times, db = track_partials(x, sr, [k * spacing for k in ks], on, he, spacing)
    for j, k in enumerate(ks):
        rate, depth, edge = am_rate(times, db[:, j], min_rate) if len(times) >= 8 else (None, None, True)
        V[f"M2.motion.k{k}.hz"] = k * spacing
        if rate is not None:
            V[f"M2.motion.k{k}.rateHz"] = rate
            V[f"M2.motion.k{k}.depthDb"] = depth
            V[f"M2.motion.k{k}.atEdge"] = 1 if edge else 0   # 1: no peak inside min rate .. 25 Hz
    # M5: per-partial tracks at m x f0 - peak time, fall by 20 dB, RMS change over the same time
    mults = [m for m in SWEEP_MULTIPLES if m * f0 <= min(GRID_MAX_HZ, sr / 2.0)]
    times, db = track_partials(x, sr, [m * f0 for m in mults], on, he, spacing)
    edb, estep = env_db(mono, sr)

    def rms_at(t):
        return float(edb[min(len(edb) - 1, max(0, int(t / estep)))])
    top = float(db.max())
    half_frames = int(math.ceil((2.0 / spacing) / TRACK_HOP))   # half a tracker window, in frames
    i_full = min(len(times) - 1, half_frames)                     # the first frame whose window lies in the note
    i_last = max(i_full, len(times) - 1 - half_frames)            # the last one before the note-off reaches it
    peaks = {}
    for j, m in enumerate(mults):
        tr = db[:, j]
        ip = int(np.argmax(tr))
        tp = float(times[ip])
        key = f"M5.filterSweep.x{m}"
        V[f"{key}.hz"] = m * f0
        V[f"{key}.peakDb"] = float(tr[ip] - top)
        V[f"{key}.dropDb"] = float(tr[-1] - tr[ip])
        # a peak only where the track rises or falls by SWEEP_PROMINENCE_DB around it: on a flat
        # track argmax is noise
        real = tr[ip] - min(tr[i_full], tr[i_last]) >= SWEEP_PROMINENCE_DB
        V[f"{key}.hasPeak"] = 1 if real else 0
        if not real:
            continue
        V[f"{key}.peakS"] = tp - on
        below = np.nonzero(tr[ip:] <= tr[ip] - SWEEP_FALL_DB)[0]
        t_end = float(times[ip + below[0]]) if len(below) else float(times[-1])
        if len(below):
            V[f"{key}.fall20S"] = t_end - tp
        V[f"{key}.rmsChangeDb"] = rms_at(t_end) - rms_at(tp)
        if tr[ip] >= top - SWEEP_TRACK_DB:
            peaks[m] = tp
    # M5.peakSweep: per time, the frequency of the latest-peaking partial so far
    t = 0.0
    while t <= min(held, SWEEP_SPAN_S) + 1e-9:
        done = [(tp, m) for m, tp in peaks.items() if tp - on <= t + 1e-9]
        if done:
            V[f"M5.peakSweep.t{int(round(t * 1000))}ms.hz"] = max(done)[1] * f0
        t += SWEEP_STEP_S
    seq = [peaks[m] for m in sorted(peaks, reverse=True)]   # high -> low partials
    rises = [b - a for a, b in zip(seq, seq[1:])]
    run = best = 0
    for r in rises:
        run = run + 1 if r > SWEEP_MIN_STEP_S else 0
        best = max(best, run)
    V["M5.peakSweep.detected"] = 1 if best >= 2 else 0   # peak times later at >= 3 successively lower partials
    # M6: envelope
    lin = 10.0 ** (edb / 20.0)
    pk = float(lin.max())
    i_pk = int(np.argmax(lin))

    def cross(level):
        i = int(np.nonzero(lin[: i_pk + 1] >= level)[0][0])
        if i == 0:
            return 0.0
        a, b = lin[i - 1], lin[i]
        return (i - 1 + (level - a) / (b - a)) * estep
    V["M6.envelope.onsetS"] = on
    V["M6.envelope.attackS"] = cross(0.9 * pk) - cross(0.1 * pk)
    V["M6.envelope.peakS"] = i_pk * estep - on
    V["M6.envelope.holdEndS"] = he
    hold_frame = max(0, min(len(edb) - 1, int(round(he / estep)) - 1))
    V["M6.envelope.holdDropDb"] = float(edb[hold_frame] - edb[i_pk])
    after = np.nonzero(edb[hold_frame:] <= edb[hold_frame] - 40.0)[0]
    if len(after):
        V["M6.envelope.releaseS"] = (hold_frame + int(after[0])) * estep - he
    V["M6.envelope.releaseReached"] = 1 if len(after) else 0
    # M7: correlation, side / mid, width motion over the hold
    seg = x[int(round(on * sr)): int(round(he * sr))]
    if x.shape[1] >= 2:
        l, r = seg[:, 0], seg[:, 1]
        V["M7.stereo.correlation"] = features.correlation(seg)
        mid, side = (l + r) / 2.0, (l - r) / 2.0
        V["M7.stereo.sideMidDb"] = _db(float(np.sum(side ** 2)) / max(float(np.sum(mid ** 2)), 1e-30))
        hop = int(round(WIDTH_FRAME_S * sr))
        cs = []
        for s in range(0, len(seg) - hop + 1, hop):
            fr = seg[s: s + hop]
            if np.any(fr):
                cs.append(features.correlation(fr))
        V["M7.stereo.widthMotion"] = float(np.std(cs)) if len(cs) >= 2 else 0.0
    else:
        V["M7.stereo.correlation"] = 1.0
        V["M7.stereo.sideMidDb"] = -200.0
        V["M7.stereo.widthMotion"] = 0.0
    # M8: attack centroids
    for a, b in features.CENTROID_WINDOWS:
        c = features.centroid(mono, sr, on + a, on + b)
        if c is not None:
            V[f"M8.attack.{int(a * 1000)}_{int(b * 1000)}ms.hz"] = c
    info = {"onset": on, "hold": he, "holdSource": hold_src, "early": early, "late": late,
            "f0": f0, "midi": midi, "duration": dur}
    return V, info


# ---- measure: files ------------------------------------------------------------------------

def meta_keys(m):
    return {k: v for k, v in m.items() if k.startswith("meta.")}


def measure_to_files(ref, note, out, hold=None, velocity=DEFAULT_VELOCITY, force=False):
    """measure: reads only `ref`, writes only into `out`. An existing measurements.json (a blueprint
    may cite it) is refused unless force."""
    _need_numpy()
    if os.path.exists(os.path.join(out, "measurements.json")) and not force:
        raise UsageError(f"{out} already holds measurements.json (a blueprint may cite it) - another --out, or --force")
    try:
        sr, x = features.load_wav(ref)
    except features.FeatureError as e:
        raise UsageError(str(e)) from None
    V, info = analyse(x, sr, note, hold=hold)
    os.makedirs(out, exist_ok=True)
    dest = os.path.join(out, "reference.wav")
    if not (os.path.exists(dest) and os.path.samefile(ref, dest)):   # measuring RUN\reference.wav again
        shutil.copyfile(ref, dest)
    m = {"meta.reference": "reference.wav", "meta.source": os.path.basename(ref), "meta.note": str(note),
         "meta.midi": info["midi"], "meta.f0Hz": info["f0"], "meta.velocity": velocity,
         "meta.sampleRate": sr, "meta.channels": int(x.shape[1]), "meta.durationS": info["duration"],
         "meta.holdSource": info["holdSource"]}
    m.update({k: (float(v) if isinstance(v, float) else v) for k, v in V.items()})
    with open(os.path.join(out, "measurements.json"), "w", encoding="utf-8") as f:
        json.dump(m, f, indent=1, ensure_ascii=False)
    with open(os.path.join(out, "measurements.md"), "w", encoding="utf-8") as f:
        f.write(measurements_md(m))
    return m


def _fmtv(v):
    if isinstance(v, bool) or isinstance(v, str):
        return str(v)
    if isinstance(v, int):
        return str(v)
    if isinstance(v, float):
        return f"{v:.4g}" if abs(v) < 1e5 else f"{v:.6g}"
    return json.dumps(v, ensure_ascii=False)


def measurements_md(m):
    L = [f"# Measurements - {m.get('meta.source', m.get('meta.reference'))}, note {m.get('meta.note')} "
         f"({_fmtv(m.get('meta.f0Hz'))} Hz)", ""]
    L.append(f"Hold end {_fmtv(m.get('M6.envelope.holdEndS'))} s ({m.get('meta.holdSource')}), onset "
             f"{_fmtv(m.get('M6.envelope.onsetS'))} s; velocity {m.get('meta.velocity')} (for the audition). "
             f"Partials on the grid k x f0 / 2; levels in dB re the strongest grid partial of each window.")
    L.append("")
    if m.get("M1.late.pastHold") == 1:
        L.append(f"**The late window ({_fmtv(m.get('M1.late.startS'))} .. {_fmtv(m.get('M1.late.endS'))} s) reaches past "
                 f"the hold end**: the hold is shorter than {GRID_MIN_PERIODS} periods of f0 / 2 need, so the late "
                 f"spectrum includes the release (`M1.late.pastHold` 1).")
        L.append("")
    L.append(f"M2 motion rates: not measurable below {m.get('M2.motion.minRateHz', 0):.2f} Hz (2 / held "
             f"seconds); a rate with `atEdge` 1 found no peak above that limit.")
    L.append("")
    L.append("## M1 - partials (early | late)")
    L.append("")
    L.append("| k | Hz | early dB | early cents | late dB | late cents |")
    L.append("|---|---|---|---|---|---|")
    k = 1
    while f"M1.early.k{k}.dB" in m or f"M1.late.k{k}.dB" in m:
        e, l_ = m.get(f"M1.early.k{k}.dB"), m.get(f"M1.late.k{k}.dB")
        if max(e if e is not None else -999, l_ if l_ is not None else -999) > -80.0:
            hz = k * m["meta.f0Hz"] / 2.0
            L.append(f"| {k} | {hz:.1f} | {_fmtv(e) if e is not None else '-'} | "
                     f"{_fmtv(m.get(f'M1.early.k{k}.cents', '-'))} | {_fmtv(l_) if l_ is not None else '-'} | "
                     f"{_fmtv(m.get(f'M1.late.k{k}.cents', '-'))} |")
        k += 1
    L.append("")
    L.append("Partials below -80 dB in both windows are left out of this table (they are in measurements.json).")
    L.append("")
    groups = {}
    for key, v in m.items():
        if key.startswith("meta.") or (key.startswith("M1.") and ".k" in key and not key.startswith("M1.offgrid")
                                       and (key.endswith(".dB") or key.endswith(".cents")) and ".strongest" not in key):
            continue
        groups.setdefault(".".join(key.split(".")[:2]), []).append((key, v))
    for g in sorted(groups):
        L.append(f"## {g}")
        L.append("")
        L.append("| Key | Value |")
        L.append("|---|---|")
        for key, v in groups[g]:
            L.append(f"| `{key}` | {_fmtv(v)} |")
        L.append("")
    return "\n".join(L)


# ---- the blueprint: load, check, show --------------------------------------------------------

def _read_json(path, what):
    try:
        with open(path, encoding="utf-8-sig") as f:
            return json.load(f)
    except OSError as e:
        raise UsageError(f"cannot read {what} {path}: {e.strerror or e}") from None
    except ValueError as e:
        raise UsageError(f"{path}: not JSON ({e})") from None


def load_run(run):
    if not os.path.isdir(run):
        raise UsageError(f"no folder {run}")
    bp = _read_json(os.path.join(run, "blueprint.json"), "the blueprint")
    m = _read_json(os.path.join(run, "measurements.json"), "the measurements")
    if not isinstance(m, dict):
        raise UsageError("measurements.json must be an object of flat keys")
    return bp, m


def matching_keys(ref, m):
    """A measurement reference names a key or a key group: every flat key equal to it or under it."""
    return [k for k in m if not k.startswith("meta.") and (k == ref or k.startswith(ref + "."))]


def _module_param(mod):
    if mod in MODULE_ENABLE:
        return MODULE_ENABLE[mod]
    if mod in MODULE_ENABLE.values():
        return mod
    return None


REQUIRED_KEYS = ("meta.note", "meta.reference", "M6.envelope.onsetS", "M6.envelope.holdEndS")


def _safe_name(lid):
    return "".join(ch if ch.isalnum() or ch in "-_" else "-" for ch in str(lid))


def _realisation(obj):
    return (obj.get("modules") or {}), (obj.get("params") or {})


def check_shape(obj, where, P):
    """modules / params of a frame, line, alternative or a rebuild step's option; problems go to P."""
    ok = True
    for key in ("modules", "params"):
        v = obj.get(key)
        if v is not None and not isinstance(v, dict):
            P.append(f"{where}: {key} must be an object")
            ok = False
    for mod, on in (obj.get("modules") or {}).items() if isinstance(obj.get("modules"), dict) else ():
        if _module_param(mod) is None:
            P.append(f"{where}: unknown module '{mod}' (known: {', '.join(sorted(MODULE_ENABLE))})")
        if not isinstance(on, bool):
            P.append(f"{where}: module '{mod}' is true or false")
    for pid, v in (obj.get("params") or {}).items() if isinstance(obj.get("params"), dict) else ():
        if not (isinstance(v, (str, bool)) or (isinstance(v, (int, float)) and math.isfinite(v))):
            P.append(f"{where}: param '{pid}' needs a number, a text or true / false")
    return ok


def check_blueprint(bp, m):
    """Problems (list of one-line texts) and warnings."""
    P, W = [], []
    if not isinstance(bp, dict):
        return ["blueprint.json must be an object"], W
    unknown = sorted(set(bp) - {"reference", "note", "frame", "lines", "comment", "notes"})
    if unknown:
        P.append(f"unknown top-level key(s): {', '.join(unknown)}")
    missing = [k for k in REQUIRED_KEYS if k not in m]
    if missing:
        P.append(f"measurements.json lacks {', '.join(missing)} - measure it again with blueprint.py measure")
    for key, mk in (("note", "meta.note"), ("reference", "meta.reference")):
        if key in bp and mk in m and str(bp[key]) != str(m[mk]):
            P.append(f"blueprint {key} '{bp[key]}' is not the measured one ('{m[mk]}')")
    frame = bp.get("frame", {})
    if not isinstance(frame, dict):
        P.append("frame must be an object {modules, params}")
        frame = {}
    lines = bp.get("lines")
    if not isinstance(lines, list) or not lines:
        P.append("lines: a non-empty list")
        return P, W

    bad = sorted(set(frame) - {"modules", "params", "comment"})
    if bad:
        P.append(f"frame: unknown key(s) {', '.join(bad)}")
    check_shape(frame, "frame", P)
    seen = set()
    safe_names = {}
    good = []
    for i, ln in enumerate(lines):
        if not isinstance(ln, dict):
            P.append(f"lines[{i}]: an object")
            continue
        lid = ln.get("id")
        where = f"line '{lid}'" if isinstance(lid, str) and lid else f"lines[{i}]"
        if not isinstance(lid, str) or not lid.strip():
            P.append(f"{where}: no id")
        elif lid in seen:
            P.append(f"{where}: duplicate id")
        else:
            seen.add(lid)
        bad = sorted(set(ln) - {"id", "claim", "measurements", "confidence", "must", "modules", "params",
                                "alternatives", "comment"})
        if bad:
            P.append(f"{where}: unknown key(s) {', '.join(bad)}")
        if not isinstance(ln.get("claim"), str) or not ln["claim"].strip():
            P.append(f"{where}: no claim")
        meas = ln.get("measurements")
        if not isinstance(meas, list) or not meas:
            P.append(f"{where}: no measurements")
        else:
            for ref in meas:
                if not isinstance(ref, str) or not matching_keys(ref, m):
                    P.append(f"{where}: measurement '{ref}' is not in measurements.json")
        if ln.get("confidence") not in CONFIDENCES:
            P.append(f"{where}: confidence '{ln.get('confidence')}' - one of {' / '.join(CONFIDENCES)}")
        if "must" in ln and not isinstance(ln["must"], bool):
            P.append(f"{where}: must is true or false")
        if not check_shape(ln, where, P):
            continue
        alts = ln.get("alternatives", [])
        if not isinstance(alts, list):
            P.append(f"{where}: alternatives must be a list")
            alts = []
        d_mod, d_par = _realisation(ln)
        if ln.get("must") and not any(_switches(d_mod, d_par).values()):
            P.append(f"{where}: a must line's default has to switch a module on (none is)")
        safe = _safe_name(lid)
        if isinstance(lid, str) and lid.strip() and safe in safe_names and safe_names[safe] != lid:
            P.append(f"{where}: its audition file name '{safe}' is the same as line '{safe_names[safe]}''s - rename one")
        safe_names.setdefault(safe, lid)
        ok_alts = []
        for j, a in enumerate(alts, start=1):
            aw = f"{where} alternative {j}"
            if not isinstance(a, dict):
                P.append(f"{aw}: an object {{label, modules, params}}")
                continue
            if not isinstance(a.get("label"), str) or not a["label"].strip():
                P.append(f"{aw}: no label")
            bad = sorted(set(a) - {"label", "modules", "params", "comment"})
            if bad:
                P.append(f"{aw}: unknown key(s) {', '.join(bad)}")
            if not check_shape(a, aw, P):
                continue
            a_mod, a_par = _realisation(a)
            if ln.get("must") and not any(_switches(a_mod, a_par).values()):
                P.append(f"{aw}: a must line's alternative has to switch a module on (none is)")
            if a_mod == d_mod and a_par == d_par:
                P.append(f"{aw}: identical to the line's default")
            ok_alts.append(a)
        good.append((where, ln, ok_alts))
    P.extend(conflicts(frame, good))
    P = list(dict.fromkeys(P))
    if m.get("M5.peakSweep.detected") == 1 and not any(
            any(isinstance(r, str) and r.startswith("M5") for r in (ln.get("measurements") or []))
            for _, ln, _ in good):
        W.append("M5 shows a peak sweep (peak times later at lower partials) but no line names an M5 "
                 "measurement - a resonant, swept filter line is expected")
    if not P:
        W.extend(stereo_warnings(bp))
    return P, W


OUTPUT_MODES = ("Mono", "Pseudo-Stereo", "Stereo-Pan", "Binaural", "Kunstkopf (HRTF)")   # StereoSpecs.h order


def stereo_warnings(bp):
    """Builds that set knobs their output mode cannot play: generator PAN / OSC WIDTH in Mono or
    Pseudo-Stereo (app.reset leaves Pseudo-Stereo), and WIDTH without DUAL."""
    W = []
    for name, _, _, pars in builds(bp):
        mode = pars.get("outputMode", "Pseudo-Stereo")
        if isinstance(mode, str) and mode.strip().lstrip("-").replace(".", "", 1).isdigit():
            mode = float(mode)
        if isinstance(mode, (int, float)) and not isinstance(mode, bool) and 0 <= int(mode) < len(OUTPUT_MODES):
            mode = OUTPUT_MODES[int(mode)]
        elif str(mode) not in OUTPUT_MODES:
            W.append(f"build {name}: outputMode '{mode}' is none of {', '.join(OUTPUT_MODES)} - the PAN / WIDTH check is skipped")

        def on(pid):
            v = pars.get(pid, 0)
            if isinstance(v, str):
                try:
                    v = float(v)
                except ValueError:
                    return False
            return isinstance(v, (int, float)) and not isinstance(v, bool) and v != 0
        moved = sorted(pid for pid in pars if (jass_match.PAN_RE.match(pid) or
                       (jass_match.DUAL_RE.match(pid) and pid.endswith("Width"))) and on(pid))
        if moved and str(mode) in jass_match.PAN_DEAD_MODES:
            W.append(f"build {name}: {', '.join(moved)} set, but MODE is {mode} - generator PAN and OSC WIDTH "
                     "do nothing there; put outputMode Stereo-Pan into the frame")
        for pid in pars:
            m = jass_match.DUAL_RE.match(pid)
            if not m or m.group(3) != "Width" or not on(pid):
                continue
            dual = f"{m.group(1)}osc{m.group(2)}Dual"
            if not on(dual):
                W.append(f"build {name}: {pid} set while {dual} is 0 - WIDTH only spreads the DUAL pair "
                         "(unless a MOD MATRIX routing drives DUAL)")
    return list(dict.fromkeys(W))


def _switches(mods, pars):
    """{switch param id: on} of a realisation: its modules plus params that are a module's switch."""
    out = {_module_param(mod): bool(on) for mod, on in mods.items() if _module_param(mod)}
    for pid, v in pars.items():
        if pid in MODULE_ENABLE.values():
            out[pid] = v if isinstance(v, bool) else str(v).lower() in ("1", "on", "true")
    return out


def conflicts(frame, good):
    """Two lines (or a line and the frame) setting the same param: a line's default against the
    frame and the other lines' defaults (each pair once), and each alternative against them too
    (an alternative replaces only its own line's default in a build). A module switch counts
    whether it is set as a module or as its param (filterOn): two places may both switch it the
    same way as modules (two lines need the FILTER on); switched both ways, or set as a param in
    one place and as a module in another, they conflict."""
    P = []
    f_mod, f_par = _realisation(frame)
    defaults = [(where, *_realisation(ln)) for where, ln, _ in good]
    for idx, (where, ln, alts) in enumerate(good):
        variants = [("", *_realisation(ln))] + [(f" alternative {k}", *_realisation(a))
                                                for k, a in enumerate(alts, start=1)]
        for label, mods, pars in variants:
            # a default meets the frame and the later defaults (the earlier ones met it already);
            # an alternative meets the frame and every other default
            others = [("the frame", f_mod, f_par)] + [
                (w2, m2, p2) for j, (w2, m2, p2) in enumerate(defaults) if j != idx and (label or j > idx)]
            sw = _switches(mods, pars)
            for w2, m2, p2 in others:
                sw2 = _switches(m2, p2)
                for pid in sorted(set(pars) & set(p2)):
                    P.append(f"{where}{label}: sets param '{pid}', which {w2} sets too")
                for pid in sorted(set(sw) & set(sw2)):
                    if pid in pars and pid in p2:
                        continue   # already named as a param conflict
                    if sw[pid] != sw2[pid]:
                        P.append(f"{where}{label}: switches '{pid}' {'on' if sw[pid] else 'off'}, "
                                 f"{w2} switches it {'on' if sw2[pid] else 'off'}")
                    elif (pid in pars) != (pid in p2):
                        P.append(f"{where}{label}: sets '{pid}' as {'a param' if pid in pars else 'a module'}, "
                                 f"{w2} as {'a param' if pid in p2 else 'a module'} - name it one way")
    return P


def live_problems(bp, eng):
    """--live: every module's switch, every param id and choice text, asked with param.get."""
    P = []
    cache = {}

    def get(pid):
        if pid not in cache:
            try:
                cache[pid] = eng.call("param.get", {"id": pid})
            except jass_match.ChannelError as e:
                if "unknown param" not in str(e).lower() and pid not in str(e):
                    raise   # the connection, not the param (dropped, timed out, busy): exit 1
                cache[pid] = str(e)
        return cache[pid]

    objs = [("frame", bp.get("frame") or {})]
    for ln in bp.get("lines") or []:
        objs.append((f"line '{ln.get('id')}'", ln))
        for j, a in enumerate(ln.get("alternatives") or [], start=1):
            objs.append((f"line '{ln.get('id')}' alternative {j}", a))
    for where, obj in objs:
        for mod in (obj.get("modules") or {}):
            pid = _module_param(mod)
            r = get(pid) if pid else "unknown module"
            if isinstance(r, str):
                P.append(f"{where}: module '{mod}' ({pid}): {r}")
        for pid, v in (obj.get("params") or {}).items():
            r = get(pid)
            if isinstance(r, str):
                P.append(f"{where}: param '{pid}': {r}")
                continue
            kind = r.get("kind")
            if kind == "choice":
                names = [str(c).strip().lower() for c in r.get("choices") or []]
                ok = (isinstance(v, str) and v.strip().lower() in names) or \
                     (isinstance(v, (int, float)) and not isinstance(v, bool) and
                      (str(v).lower() in names or any(_same_number(v, c) for c in names) or
                       (float(v).is_integer() and 0 <= v < len(names))))
                if not ok:
                    P.append(f"{where}: '{v}' is not a choice of {pid} ({' | '.join(r.get('choices') or [])})")
            elif kind == "bool":
                if not (isinstance(v, bool) or v in (0, 1) or str(v).lower() in ("on", "off", "true", "false")):
                    P.append(f"{where}: {pid} is a switch: true / false")
            else:
                if isinstance(v, (bool, str)) or not isinstance(v, (int, float)):
                    P.append(f"{where}: {pid} takes a number (got {v!r})")
                else:
                    lo, hi = r.get("min"), r.get("max")
                    if isinstance(lo, (int, float)) and isinstance(hi, (int, float)) and not lo <= v <= hi:
                        P.append(f"{where}: {pid} = {v} lies outside {lo} .. {hi}")
    return list(dict.fromkeys(P))


def _same_number(v, text):
    try:
        return float(text) == float(v)
    except ValueError:
        return False


def _realisation_text(mods, pars):
    parts = []
    if mods:
        parts.append("modules " + ", ".join(f"{k} {'on' if v else 'off'}" for k, v in mods.items()))
    if pars:
        parts.append("params " + ", ".join(f"`{k}` {v if isinstance(v, str) else json.dumps(v)}" for k, v in pars.items()))
    return "; ".join(parts) if parts else "(nothing set)"


SHOW_KEYS = 8


def blueprint_md(bp, m):
    L = [f"# Blueprint - {bp.get('reference', m.get('meta.reference'))}, note {bp.get('note', m.get('meta.note'))}", ""]
    L.append("Generated from `blueprint.json` by `blueprint.py show` - edit the JSON, not this file.")
    L.append("")
    if bp.get("comment"):
        L += [str(bp["comment"]), ""]
    f_mod, f_par = _realisation(bp.get("frame") or {})
    L += ["## Frame", "", f"- {_realisation_text(f_mod, f_par)}", ""]
    L += ["## Lines", ""]
    opens = []
    for i, ln in enumerate(bp.get("lines") or [], start=1):
        must = " (must)" if ln.get("must") else ""
        L.append(f"### {i}. {ln.get('id')}{must}")
        L.append("")
        L.append(f"{ln.get('claim')}")
        L.append("")
        L.append(f"- **Confidence:** {ln.get('confidence')}")
        L.append("- **Measurements:**")
        for ref in ln.get("measurements") or []:
            keys = matching_keys(ref, m)
            shown = ", ".join(f"`{k}` {_fmtv(m[k])}" for k in keys[:SHOW_KEYS])
            more = f" (+{len(keys) - SHOW_KEYS} more in measurements.md)" if len(keys) > SHOW_KEYS else ""
            L.append(f"  - `{ref}`: {shown or 'not in measurements.json'}{more}")
        mods, pars = _realisation(ln)
        L.append(f"- **Default:** {_realisation_text(mods, pars)}")
        alts = ln.get("alternatives") or []
        if alts:
            L.append("- **Alternatives:**")
            for j, a in enumerate(alts, start=1):
                L.append(f"  {j}. {a.get('label')} - {_realisation_text(*_realisation(a))}")
            opens.append((ln.get("id"), [a.get("label") for a in alts]))
        if ln.get("comment"):
            L.append(f"- **Comment:** {ln['comment']}")
        L.append("")
    L += ["## Open alternatives", ""]
    if opens:
        L += ["| Line | Default or ... |", "|---|---|"]
        for lid, labels in opens:
            L.append(f"| {lid} | {' / '.join(str(x) for x in labels)} |")
    else:
        L.append("None.")
    L.append("")
    if bp.get("notes"):
        L += ["## Notes and corrections", ""]
        for n in bp["notes"] if isinstance(bp["notes"], list) else [bp["notes"]]:
            L.append(f"- {n}")
        L.append("")
    return "\n".join(L)


# ---- audition ------------------------------------------------------------------------------

def builds(bp):
    """[(name, what differs, modules, params)]: the default, then one per alternative - each from
    reset: frame + every line's default, the one line replaced by its alternative."""
    f_mod, f_par = _realisation(bp.get("frame") or {})
    lines = bp.get("lines") or []

    def compose(swap=None):
        mods, pars = dict(f_mod), dict(f_par)
        for i, ln in enumerate(lines):
            src = swap[1] if swap is not None and swap[0] == i else ln
            m_, p_ = _realisation(src)
            mods.update(m_)
            pars.update(p_)
        return mods, pars
    out = [("default", "every line's default", *compose())]
    for i, ln in enumerate(lines):
        safe = _safe_name(ln.get("id"))
        for j, a in enumerate(ln.get("alternatives") or [], start=1):
            out.append((f"{safe}-alt{j}", f"line {ln.get('id')}: {a.get('label')}", *compose((i, a))))
    return out


def _rms(x, sr, t0, t1):
    seg = x[int(round(t0 * sr)): int(round(t1 * sr))]
    return float(np.sqrt(np.mean(seg ** 2))) if len(seg) else 0.0


def loudness_match(x, sr, ref_rms, t0, t1):
    """(scaled audio, gain, note): RMS over [t0, t1) put at ref_rms, the gain capped at peak 1.0; a
    silent build gets no gain."""
    r = _rms(x, sr, t0, t1)
    if not r > 1e-9:
        return x, 1.0, "silent - no gain"
    g = ref_rms / r
    peak = float(np.max(np.abs(x))) if x.size else 0.0
    note = ""
    if peak * g > 1.0:
        g = 1.0 / peak
        note = f"gain capped at peak 1.0 ({20 * math.log10(g * r / ref_rms):+.1f} dB re the reference's level)"
    return x * g, g, note


def rotate_audition(run):
    """A previous audition (audition.md with the maintainer's answers, audition/) moves to the first
    free audition-<N>.md / audition-<N>/ - never overwritten."""
    md, adir = os.path.join(run, "audition.md"), os.path.join(run, "audition")
    if not (os.path.exists(md) or os.path.exists(adir)):
        return None
    n = 1
    while os.path.exists(os.path.join(run, f"audition-{n}.md")) or os.path.exists(os.path.join(run, f"audition-{n}")):
        n += 1
    if os.path.exists(md):
        os.rename(md, os.path.join(run, f"audition-{n}.md"))
    if os.path.exists(adir):
        os.rename(adir, os.path.join(run, f"audition-{n}"))
    return n


class RefNote:
    """The reference's held note as every build renders it: the audio at the render's rate and length,
    the note window, the events."""

    def __init__(self, run, m, sr):
        ref_sr, x = features.load_wav(os.path.join(run, m.get("meta.reference", "reference.wav")))
        self.sr = sr
        self.note = m["meta.note"]
        self.onset, self.hold = float(m["M6.envelope.onsetS"]), float(m["M6.envelope.holdEndS"])
        self.seconds = len(x) / ref_sr
        midi, self.f0 = note_f0(self.note)
        self.events = [{"at": self.onset, "note": midi, "velocity": int(m.get("meta.velocity", DEFAULT_VELOCITY))}]
        if self.hold < self.seconds:
            self.events.append({"at": self.hold, "note": midi, "off": True})
        self.x = self.fit(x, ref_sr)
        self.signal = features.Signal(self.x, sr)

    def fit(self, x, x_sr):
        """Audio at this rate and length."""
        x = features.resample(x, x_sr, self.sr) if x_sr != self.sr else x
        return features.fit_audio(x, int(round(self.seconds * self.sr)))

    def load(self, path):
        x_sr, x = features.load_wav(path)
        return self.fit(x, x_sr)

    def render(self, eng, path):
        """The note through the sound JASS holds now, as a WAV at path; returns the audio."""
        path = os.path.abspath(path)
        eng.call("render", {"seconds": self.seconds, "path": path, "overwrite": True, "events": self.events})
        return self.load(path)

    def analyse(self, x):
        return analyse(x, self.sr, self.note, hold=self.hold, onset=self.onset)[0]

    def compare(self, a, b, weights=None):
        """features.compare in the note's window: (score, parts) of b against a."""
        return features.compare(a, b, "note", weights, [self.onset], [(self.onset, self.hold)])


def modules_on(eng, modules, params):
    """(what is on after set_build, one text per module; warnings) - app.reset leaves modules on (OSC 1-3)
    that sound in every render without being part of the build."""
    ours = _switches(modules, params)
    on, warn, seen = [], [], set()
    for mod, pid in MODULE_ENABLE.items():
        if pid in seen:   # lfo / lfo1
            continue
        seen.add(pid)
        try:
            info = eng.call("param.get", {"id": pid})
        except jass_match.ChannelError as e:
            if "unknown param" not in str(e).lower():
                raise
            warn.append(f"module '{mod}': this JASS has no switch {pid} (MODULE_ENABLE in blueprint.py is out of date)")
            continue
        if not info.get("value"):
            continue
        on.append(mod + ("" if pid in ours else " (left on by INIT, not set by the state)"))
        if pid not in ours and mod not in QUIET_MODULES:
            warn.append(f"module '{mod}' is on although the sound does not set it: INIT leaves it on, so it may be heard in "
                        "the renders - switch it on or off in the blueprint (its frame, or a step's options)")
    return on, warn


def set_build(eng, modules, params):
    """A build from scratch: app.reset, the LAYERS pin, then its modules and params - never from
    what JASS happens to hold."""
    eng.call("app.reset")
    for pid, v in jass_match.LAYER_PINS:
        eng.call("param.set", {"id": pid, "value": v})
    jass_match.apply_start(eng, {"start": {"reset": False, "modules": modules, "params": params}, "stimulus": {}})


def close_session(eng, connect, owner, tool="blueprint"):
    """Ends the session if this run began it, then closes eng. eng None: a reply may be in flight on
    the old connection - session.end goes over a fresh one. False when it could not be ended."""
    ended, fresh = True, None
    if owner.started_session:
        try:
            if eng is None:
                fresh = jass_match.reconnect(connect)
            (eng or fresh).call("session.end")
            owner.started_session = False
        except (jass_match.ChannelError, jass_match.UsageError, KeyboardInterrupt) as e:
            ended = False
            print(f"{tool}: session.end failed ({e or 'Ctrl+C'}) - send it by hand", file=sys.stderr)
        finally:
            if fresh is not None:
                fresh.close()
    if eng is not None:
        eng.close()
    return ended


def audition(run, connect, out_stream=None):
    _need_numpy()
    out_stream = out_stream or sys.stdout
    bp, m = load_run(run)
    P, _ = check_blueprint(bp, m)
    if P:
        raise UsageError("the blueprint does not pass check:\n  " + "\n  ".join(P))
    if jass_match.inside_repo(run):
        raise UsageError("audition renders audio - the run folder stays outside the repo")
    adir = os.path.join(run, "audition")
    eng = jass_match.Engine(connect())
    owner = type("Owner", (), {"started_session": False})()
    rows = []
    try:
        P = live_problems(bp, eng)   # preflight: every param and module exists in this JASS
        if P:
            raise UsageError("the blueprint does not pass check --live:\n  " + "\n  ".join(P))
        sr = int(eng.call("app.info").get("sampleRate") or 48000)
        ref = RefNote(run, m, sr)
        ref_rms = _rms(ref.x, sr, ref.onset, ref.hold)
        ref_V = ref.analyse(ref.x)
        rotate_audition(run)   # nothing moves before the reference was read
        os.makedirs(adir, exist_ok=True)
        jass_match.begin_session(eng, owner)
        for name, differs, mods, pars in builds(bp):
            set_build(eng, mods, pars)
            if not rows:   # the first build: the default
                warnings = modules_on(eng, mods, pars)[1]
                for w in warnings:
                    print(f"blueprint: warning - {w}", file=sys.stderr)
            raw = os.path.join(adir, f"{name}.render.wav")
            x = ref.render(eng, raw)
            os.remove(raw)
            y, gain, gnote = loudness_match(x, sr, ref_rms, ref.onset, ref.hold)
            features.write_wav(os.path.join(adir, f"{name}.wav"), sr, y)
            row = {"build": name, "differs": differs, "gain": gain, "note": gnote}
            if gnote.startswith("silent"):
                row["silent"] = True
            else:
                row["V"] = ref.analyse(y)
                _, row["parts"] = ref.compare(ref.signal, features.Signal(y, sr))
            rows.append(row)
            print(f"audition: {name} rendered", file=out_stream)
    except (KeyboardInterrupt, jass_match.ChannelError):
        eng.close()   # a reply may be in flight on that connection: session.end goes over a fresh one
        eng = None
        raise
    finally:
        close_session(eng, connect, owner)
    with open(os.path.join(run, "audition.md"), "w", encoding="utf-8") as f:
        f.write(audition_md(bp, m, ref_V, rows, warnings))
    return rows


def audition_md(bp, m, ref_V, rows, warnings=()):
    L = [f"# Audition - {m.get('meta.source', m.get('meta.reference'))}, note {m.get('meta.note')}", ""]
    L.append(f"Every build from `app.reset` (LAYERS pinned: A LVL 1, Single), the frame plus every line's "
             f"default; an alternative build replaces only its line's default. The note as in the "
             f"reference (onset {m['M6.envelope.onsetS']:.3f} s, note-off {m['M6.envelope.holdEndS']:.3f} s, "
             f"velocity {m.get('meta.velocity')}); each WAV loudness-matched to the reference (RMS over the "
             f"held part). Numbers are information only - the ear decides.")
    L.append("")
    if warnings:
        L += ["## Warnings (default build)", ""] + [f"- {w}" for w in warnings] + [""]
    L += ["## Builds", "", "| Build | What differs | Gain | Note |", "|---|---|---|---|"]
    for r in rows:
        L.append(f"| `{r['build']}.wav` | {r['differs']} | {20 * math.log10(r['gain']):+.1f} dB | {r['note'] or '-'} |")
    L.append("")

    def g(V, k):
        return "-" if V is None or k not in V else _fmtv(V[k])
    cw = [f"M8.attack.{int(a * 1000)}_{int(b * 1000)}ms.hz" for a, b in features.CENTROID_WINDOWS]
    L += ["## Attack centroids (Hz)", "",
          "| Build | " + " | ".join(f"{int(a * 1000)}-{int(b * 1000)} ms" for a, b in features.CENTROID_WINDOWS) + " |",
          "|---|" + "---|" * len(cw)]
    L.append("| reference | " + " | ".join(g(ref_V, k) for k in cw) + " |")
    for r in rows:
        L.append(f"| {r['build']} | " + " | ".join(g(r.get("V"), k) for k in cw) + " |")
    L.append("")
    m3 = ["M3.subOctave.early", "M3.subOctave.late", "M3.octaveUp.early", "M3.octaveUp.late",
          "M4.oddEnergy.early", "M4.oddEnergy.late"]
    L += ["## Octaves and odd partials (dB) - the must-line energy check", "",
          "| Build | " + " | ".join(k.split(".", 1)[1] for k in m3) + " |", "|---|" + "---|" * len(m3)]
    L.append("| reference | " + " | ".join(g(ref_V, k) for k in m3) + " |")
    for r in rows:
        L.append(f"| {r['build']} | " + " | ".join(g(r.get("V"), k) for k in m3) + " |")
    L.append("")
    mults = [mm for mm in SWEEP_MULTIPLES if f"M5.filterSweep.x{mm}.peakS" in ref_V]
    L += ["## Filter sweep: peak time (s) per partial", "",
          "| Build | " + " | ".join(f"{mm} x f0" for mm in mults) + " |", "|---|" + "---|" * len(mults)]
    L.append("| reference | " + " | ".join(g(ref_V, f"M5.filterSweep.x{mm}.peakS") for mm in mults) + " |")
    for r in rows:
        L.append(f"| {r['build']} | " + " | ".join(g(r.get("V"), f"M5.filterSweep.x{mm}.peakS") for mm in mults) + " |")
    L.append("")
    L += ["## Stage-2 score parts against the reference (information only, lower = closer)", "",
          "| Build | stage-1 subtotal | timbreAttack | motion | widthMotion |", "|---|---|---|---|---|"]
    for r in rows:
        p = r.get("parts")
        if p is None:
            L.append(f"| {r['build']} | silent | | | |")
            continue
        s1 = features.stage1_score(p, "note")
        L.append(f"| {r['build']} | {s1:.3f} | " + " | ".join(
            "-" if k not in p else f"{p[k]:.3f}" for k in ("timbreAttack", "motion", "widthMotion")) + " |")
    L.append("")
    L += ["## Maintainer", "",
          "- Does the untuned `default.wav` already remind of the original (`../reference.wav`)? ",
          "- Which alternatives sound closer than the default? ", ""]
    return "\n".join(L)


# ---- CLI -----------------------------------------------------------------------------------

def default_out(ref):
    appdata = os.environ.get("APPDATA")
    if not appdata:
        raise UsageError("no APPDATA: pass --out DIR")
    stem = os.path.splitext(os.path.basename(ref))[0]
    base = os.path.join(appdata, "JASS", "Match", "rebuild", f"{stem}-{datetime.datetime.now():%Y%m%d-%H%M%S}")
    out, k = base, 1
    while os.path.exists(out):
        k += 1
        out = f"{base}-{k}"
    return out


MEASURE_OPTS = ("--ref", "--note", "--hold", "--velocity", "--out", "--force")


def parse_args(argv):
    if not argv or argv[0] in ("-h", "--help"):
        raise UsageError("help")
    cmd, rest = argv[0], argv[1:]
    if cmd not in ("measure", "show", "check", "audition"):
        raise UsageError(f"unknown command {cmd!r} - measure, show, check or audition")
    opts = {"cmd": cmd, "run": None, "live": False, "force": False, "port": None, "ref": None, "note": None, "hold": None,
            "velocity": DEFAULT_VELOCITY, "out": None}
    allowed = {"measure": MEASURE_OPTS, "show": (), "check": ("--live", "--port"), "audition": ("--port",)}[cmd]
    i = 0
    while i < len(rest):
        a = rest[i]
        if not a.startswith("--"):
            if cmd == "measure" or opts["run"] is not None:
                raise UsageError(f"unexpected argument {a!r}")
            opts["run"] = a
            i += 1
            continue
        if a not in allowed:
            raise UsageError(f"{cmd}: unknown option {a!r}" + (f" - options: {', '.join(allowed)}" if allowed else ""))
        if a in ("--live", "--force"):
            opts[a[2:]] = True
            i += 1
            continue
        if i + 1 >= len(rest) or rest[i + 1].startswith("--"):
            raise UsageError(f"{a} needs a value")
        v = rest[i + 1]
        i += 2
        if a in ("--hold",):
            try:
                opts["hold"] = float(v)
            except ValueError:
                raise UsageError("--hold: seconds (the note-off)") from None
            if not opts["hold"] > 0:
                raise UsageError("--hold: seconds > 0")
        elif a in ("--velocity", "--port"):
            try:
                n = int(v)
            except ValueError:
                raise UsageError(f"{a}: a whole number") from None
            if (a == "--velocity" and not 1 <= n <= 127) or (a == "--port" and not 1 <= n <= 65535):
                raise UsageError(f"{a}: out of range")
            opts[a[2:]] = n
        else:
            opts[a[2:]] = v
    if cmd == "measure":
        if not opts["ref"] or not opts["note"]:
            raise UsageError("measure needs --ref WAV and --note NOTE")
        note_f0(opts["note"])
    elif not opts["run"]:
        raise UsageError(f"{cmd} needs the run folder")
    return opts


def main(argv, connect=None):
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8")
    try:
        opts = parse_args(argv)
        _need_numpy()
        cmd = opts["cmd"]
        if cmd == "measure":
            if not os.path.isfile(opts["ref"]):
                raise UsageError(f"no file {opts['ref']}")
            out = opts["out"] or default_out(opts["ref"])
            if jass_match.inside_repo(out) or jass_match.inside_repo(opts["ref"]):
                raise UsageError("reference audio and run folders stay outside the repo (%AppData%\\JASS\\Match\\ or any other path)")
            m = measure_to_files(opts["ref"], opts["note"], os.path.abspath(out), opts["hold"], opts["velocity"],
                                 opts["force"])
            print(f"measured {m['meta.source']} ({m['meta.note']}): hold end {m['M6.envelope.holdEndS']:.3f} s "
                  f"({m['meta.holdSource']}); {os.path.join(os.path.abspath(out), 'measurements.md')}")
            return 0
        if cmd in ("show", "check"):
            bp, m = load_run(opts["run"])
            P, W = check_blueprint(bp, m)
            if cmd == "check" and opts["live"] and not P:
                connect = connect or jass_match.connect_factory(opts["port"])
                eng = jass_match.Engine(connect())
                try:
                    P = live_problems(bp, eng)
                finally:
                    eng.close()
            for w in W:
                print(f"note: {w}", file=sys.stderr)
            if P:
                for p in P:
                    print(p, file=sys.stderr)
                return 2
            if cmd == "show":
                path = os.path.join(opts["run"], "blueprint.md")
                with open(path, "w", encoding="utf-8") as f:
                    f.write(blueprint_md(bp, m))
                print(path)
            else:
                print("blueprint ok" + (" (live)" if opts["live"] else ""))
            return 0
        connect = connect or jass_match.connect_factory(opts["port"])
        print("audition: every render briefly silences the live audio", file=sys.stderr)
        rows = audition(opts["run"], connect)
        print(f"{len(rows)} builds; {os.path.join(opts['run'], 'audition.md')}")
        return 0
    except (UsageError, jass_match.UsageError) as e:
        if str(e) == "help":
            print(__doc__)
            return 2
        print(f"blueprint: {e}", file=sys.stderr)
        return 2
    except jass_match.ChannelError as e:
        print(f"blueprint: {e}", file=sys.stderr)
        return 1
    except features.FeatureError as e:
        print(f"blueprint: {e}", file=sys.stderr)
        return 2
    except KeyboardInterrupt:
        print("blueprint: interrupted (Ctrl+C)", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
