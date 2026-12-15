r"""Story 19.1 stage 3 / 19.2 - measure a WAV (a JASS render, or any other): level, beats, onsets,
f0, timbre.

Standard library only (no numpy - DEVELOPER_GUIDE §3.4); run it with `python -I`. Used by the
MCP bridge's `measure` tool and on its own from the command line:

    python -I tools/mcp/jass_measure.py render.wav
    python -I tools/mcp/jass_measure.py render.wav --bpm 120 --grid 16
    python -I tools/mcp/jass_measure.py render.wav --window 1.0 1.5
    python -I tools/mcp/jass_measure.py render.wav --note-off 4.0

Reads RIFF WAV: 32 / 64-bit float, 8 / 16 / 24 / 32-bit PCM, plain or WAVE_FORMAT_EXTENSIBLE.
Reports duration, peak and RMS in dBFS over every channel (non-finite samples left out and
counted, as `render` does), and on the mono mix:
  - onsets - the method of tools/rig/clocktest.py: the first sample above -40 dBFS after at
    least 5 ms below a quarter of that threshold;
  - with bpm: RMS per beat and each onset's offset to the nearest 1/grid step counted from
    t = 0 (where a render starts), with the max |offset| and the mean offset;
  - with window [t0, t1]: an f0 estimate by autocorrelation (own FFT) over at most 16384
    samples from the middle of the window, 40..2000 Hz;
  - timbre (Story 19.2), over the window when given, else the whole file (`timbreSpan`):
    centroidHz (spectral centroid), hfRatioDb (energy >= 3 kHz against the total), lowRatioDb
    (energy < 150 Hz against the total) from Hann frames of 4096 samples summed as power (stereo:
    L and R power spectra summed, so wide content does not cancel);
    widthCorr (L/R correlation: 1 mono, ~0 wide); decayS (from the loudest 10 ms frame - at or
    after --note-off when given, which must lie inside the span - to 20 dB below it; null when it
    never gets there).
At most 10 min of audio (the longest render). Pure Python: a few seconds of audio take
well under a second; minutes take tens of seconds.
"""
import array
import bisect
import cmath
import json
import math
import os
import struct
import sys

ONSET_THRESHOLD_DB = -40.0
ONSET_QUIET_S = 0.005
ONSET_LIST_MAX = 2000
F0_MAX_SAMPLES = 16384
F0_MIN_HZ = 40.0
F0_MAX_HZ = 2000.0
SILENCE_DB = -200.0
MAX_SECONDS = 600   # 10 min of audio - the longest render
TIMBRE_FRAME = 4096        # Hann frame for the spectra (Story 19.2)
TIMBRE_MAX_FRAMES = 96     # spread evenly over a longer span: keeps a minute fast in pure Python
TIMBRE_HF_HZ = 3000.0      # hfRatioDb: energy at and above this against the total
TIMBRE_LOW_HZ = 150.0      # lowRatioDb: energy below this against the total
TIMBRE_ENV_S = 0.010       # decay envelope: RMS in 10 ms frames
TIMBRE_DECAY_DB = 20.0     # decayS: time to fall this far below the peak

_FMT_PCM, _FMT_FLOAT, _FMT_EXTENSIBLE = 1, 3, 0xFFFE
_NOTE_NAMES = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"]


class MeasureError(ValueError):
    pass


def read_wav(path):
    """Returns (sample_rate, channels, interleaved samples as array('d'), description)."""
    try:
        with open(path, "rb") as f:
            file_size = os.fstat(f.fileno()).st_size
            head = f.read(12)
            if len(head) < 12 or head[0:4] != b"RIFF" or head[8:12] != b"WAVE":
                raise MeasureError(f"{path} is not a RIFF WAVE file")
            fmt, raw = None, None
            while True:
                hdr = f.read(8)
                if len(hdr) < 8:
                    break
                cid, size = hdr[0:4], struct.unpack("<I", hdr[4:8])[0]
                if cid == b"fmt ":
                    body = f.read(size + (size & 1))
                    if len(body) < 16:
                        raise MeasureError(f"{path}: fmt chunk too short")
                    tag, ch, sr, _, _, bits = struct.unpack_from("<HHIIHH", body, 0)
                    if tag == _FMT_EXTENSIBLE and len(body) >= 26:
                        tag = struct.unpack_from("<H", body, 24)[0]   # the sub-format GUID's first two bytes
                    fmt = (tag, ch, sr, bits)
                elif cid == b"data":
                    if fmt is None:
                        break
                    tag, ch, sr, bits = fmt
                    if ch < 1 or sr < 1 or bits < 8:
                        raise MeasureError(f"{path}: {ch} channels at {sr} Hz, {bits} bit")
                    # a truncated data chunk (writer died) is read as far as it goes
                    avail = min(size, file_size - f.tell())
                    seconds = avail / (ch * (bits // 8)) / sr
                    if seconds > MAX_SECONDS:
                        raise MeasureError(f"{path}: {seconds:.0f} s of audio - measure reads at most "
                                           f"{MAX_SECONDS // 60} min; render a shorter piece")
                    raw = f.read(avail)
                    break
                else:
                    f.seek(size + (size & 1), 1)
    except OSError as e:
        raise MeasureError(f"cannot read {path}: {e.strerror or e}") from None
    if fmt is None or raw is None:
        raise MeasureError(f"{path}: no fmt or data chunk")
    tag, ch, sr, bits = fmt
    width = bits // 8
    raw = raw[:len(raw) - len(raw) % (width * ch)]

    if tag == _FMT_FLOAT and bits in (32, 64):
        a = array.array("f" if bits == 32 else "d")
        a.frombytes(raw)
        if sys.byteorder == "big":
            a.byteswap()
        samples = a if bits == 64 else array.array("d", a)
        kind = f"{bits}-bit float"
    elif tag == _FMT_PCM and bits in (8, 16, 24, 32):
        if bits == 8:
            samples = array.array("d", ((b - 128) / 128.0 for b in raw))
        else:
            if bits == 24:   # widen to 32 bit: the three bytes go to the top, scale as 32 bit
                wide = bytearray(len(raw) // 3 * 4)
                wide[1::4], wide[2::4], wide[3::4] = raw[0::3], raw[1::3], raw[2::3]
                raw, bits_eff = bytes(wide), 32
            else:
                bits_eff = bits
            code = "h" if bits_eff == 16 else ("i" if array.array("i").itemsize == 4 else "l")
            a = array.array(code)
            a.frombytes(raw)
            if sys.byteorder == "big":
                a.byteswap()
            scale = 1.0 / (1 << (bits_eff - 1))
            samples = array.array("d", (v * scale for v in a))
        kind = f"{bits}-bit PCM"
    else:
        raise MeasureError(f"{path}: unsupported WAV format (tag {tag}, {bits} bit) - "
                           "float 32/64 or PCM 8/16/24/32 only")
    return sr, ch, samples, kind


def to_db(v, power=False):
    if v <= 0.0:
        return SILENCE_DB
    return max(SILENCE_DB, (10.0 if power else 20.0) * math.log10(v))


def _r(v, digits=3):
    return round(v, digits)


def onsets(sr, mono, thr_db=ONSET_THRESHOLD_DB):
    """Sample-exact onsets (clocktest.py): first sample above thr after >= 5 ms below thr/4."""
    thr = 10.0 ** (thr_db / 20.0)
    low = thr / 4.0
    minq = int(sr * ONSET_QUIET_S)
    quiet = minq
    res = []
    for i, v in enumerate(mono):
        if v < 0.0:
            v = -v
        if v > thr:
            if quiet >= minq:
                res.append(i)
            quiet = 0
        elif v < low:
            quiet += 1
    return res


def fft(a, inverse=False):
    """In-place iterative radix-2 FFT of a list of complex numbers (length a power of two)."""
    n = len(a)
    j = 0
    for i in range(1, n):
        bit = n >> 1
        while j & bit:
            j ^= bit
            bit >>= 1
        j |= bit
        if i < j:
            a[i], a[j] = a[j], a[i]
    sign = 2j if inverse else -2j
    length = 2
    while length <= n:
        half = length // 2
        tw = [cmath.exp(sign * math.pi * k / length) for k in range(half)]
        for start in range(0, n, length):
            for k in range(half):
                u = a[start + k]
                v = a[start + k + half] * tw[k]
                a[start + k] = u + v
                a[start + k + half] = u - v
        length <<= 1
    if inverse:
        for i in range(n):
            a[i] /= n
    return a


def autocorrelation(x):
    """Biased autocorrelation r[0..len(x)-1] via FFT (zero-padded, no wrap-around)."""
    n = len(x)
    size = 1
    while size < 2 * n:
        size <<= 1
    buf = [complex(v, 0.0) for v in x] + [0j] * (size - n)
    fft(buf)
    buf = [complex(c.real * c.real + c.imag * c.imag, 0.0) for c in buf]
    fft(buf, inverse=True)
    return [c.real for c in buf[:n]]


def estimate_f0(sr, seg):
    """f0 by autocorrelation: the first peak reaching 90 % of the highest one (guards against
    octave errors), refined by a parabola. Returns a dict, f0Hz None when nothing periodic."""
    if len(seg) > F0_MAX_SAMPLES:
        start = (len(seg) - F0_MAX_SAMPLES) // 2
        seg = seg[start:start + F0_MAX_SAMPLES]
    n = len(seg)
    min_lag = max(2, int(sr / F0_MAX_HZ))
    max_lag = min(int(sr / F0_MIN_HZ) + 1, n // 2)
    out = {"analysedSeconds": _r(n / sr, 4), "f0Hz": None}
    if max_lag <= min_lag + 2:
        out["reason"] = f"window too short: at least {2.0 / F0_MIN_HZ:.3f} s"
        return out
    mean = sum(seg) / n
    r = autocorrelation([v - mean for v in seg])
    if r[0] <= 1e-12:
        out["reason"] = "silence"
        return out
    nr = [v / r[0] for v in r[:max_lag + 2]]
    peaks = [k for k in range(min_lag, max_lag + 1) if nr[k] > nr[k - 1] and nr[k] >= nr[k + 1] and nr[k] > 0]
    if not peaks:
        out["reason"] = "no periodicity in 40..2000 Hz"
        return out
    best = max(nr[k] for k in peaks)
    k = next(k for k in peaks if nr[k] >= 0.9 * best)
    a, b, c = nr[k - 1], nr[k], nr[k + 1]
    den = a - 2.0 * b + c
    delta = 0.5 * (a - c) / den if den != 0 else 0.0
    f0 = sr / (k + delta)
    midi = 69.0 + 12.0 * math.log2(f0 / 440.0)
    near = int(round(midi))
    out.update({"f0Hz": _r(f0, 2), "clarity": _r(b, 3),
                "note": f"{_NOTE_NAMES[near % 12]}{near // 12 - 1}",   # 60 = C4 (setOctaveForMiddleC(4))
                "cents": _r((midi - near) * 100.0, 1)})
    return out


def _hann(n):
    if n < 2:
        return [1.0] * n
    return [0.5 - 0.5 * math.cos(2.0 * math.pi * i / (n - 1)) for i in range(n)]


def _ratio_db(part, total):
    """part / total in dB; None when there is no energy at all."""
    if total <= 0.0:
        return None
    return _r(to_db(part / total, power=True), 2)


def timbre(sr, ch, samples, mono, i0, i1, note_off=None):
    """Story 19.2 - the numbers behind words like warm, biting, dry, wide, full, over frames
    i0..i1 (whole file or window):
      centroidHz  - spectral centroid of the summed power spectrum (brightness); a stereo file
                    sums the L and R power spectra (wide or anti-phase content does not cancel),
                    other files use the mono mix,
      hfRatioDb   - energy above 3 kHz against the total (warm = low, biting / glassy = high),
      lowRatioDb  - energy below 150 Hz against the total (bass weight),
      widthCorr   - L/R correlation (1 = mono, near 0 = wide, < 0 = phase-opposed),
      decayS      - from the loudest 10 ms frame (at or after note_off when given) to the first
                    frame 20 dB below it; None when the level never falls that far.
    Spectra: Hann frames of 4096 samples back to back plus one last frame ending at i1 for a
    remainder, summed as power (silent frames add nothing, loud ones weigh most); at most
    TIMBRE_MAX_FRAMES spread evenly over a longer span."""
    out = {"centroidHz": None, "hfRatioDb": None, "lowRatioDb": None, "widthCorr": None, "decayS": None}
    n = i1 - i0
    if n <= 0:
        return out

    # spectra: stereo = L power + R power (no cancellation of wide / anti-phase content),
    # otherwise the mono mix
    size = TIMBRE_FRAME
    flen = min(size, n)
    win = _hann(flen)
    count = max(1, n // flen)
    if count > TIMBRE_MAX_FRAMES:
        starts = [i0 + int(round(k * (n - flen) / (TIMBRE_MAX_FRAMES - 1))) for k in range(TIMBRE_MAX_FRAMES)]
    else:
        starts = [i0 + k * flen for k in range(count)]
        if n > flen and n % flen:
            starts.append(i1 - flen)   # the remainder: one last frame ending at i1
    half = size // 2
    power = [0.0] * (half + 1)
    for s in starts:
        if ch == 2:
            # L as real, R as imaginary part in one FFT: |L[k]|^2 + |R[k]|^2 = (|Z[k]|^2 + |Z[N-k]|^2) / 2
            segl, segr = samples[2 * s:2 * (s + flen):2], samples[2 * s + 1:2 * (s + flen):2]
            ml, mr = sum(segl) / flen, sum(segr) / flen
            buf = [complex((a - ml) * w, (b - mr) * w) for a, b, w in zip(segl, segr, win)]
        else:
            seg = mono[s:s + flen]
            mean = sum(seg) / flen
            buf = [complex((v - mean) * w, 0.0) for v, w in zip(seg, win)]
        if not any(buf):
            continue   # silent frame: skip the FFT, it adds nothing
        buf += [0j] * (size - flen)
        fft(buf)
        for k in range(1, half + 1):
            c = buf[k]
            p = c.real * c.real + c.imag * c.imag
            if ch == 2:
                d = buf[size - k]
                p = 0.5 * (p + d.real * d.real + d.imag * d.imag)
            power[k] += p
    bin_hz = sr / size
    total = math.fsum(power[1:])
    if total > 0.0:
        out["centroidHz"] = _r(math.fsum(k * bin_hz * power[k] for k in range(1, half + 1)) / total, 1)
        k_hf = int(math.ceil(TIMBRE_HF_HZ / bin_hz))
        k_low = int(math.ceil(TIMBRE_LOW_HZ / bin_hz))
        out["hfRatioDb"] = _ratio_db(math.fsum(power[k_hf:]), total)
        out["lowRatioDb"] = _ratio_db(math.fsum(power[1:k_low]), total)

    # width: L/R correlation (a one-channel file is mono by definition)
    if ch == 1:
        out["widthCorr"] = 1.0 if total > 0.0 else None
    elif ch == 2:
        left, right = samples[2 * i0:2 * i1:2], samples[2 * i0 + 1:2 * i1:2]
        ll = math.fsum(v * v for v in left)
        rr = math.fsum(v * v for v in right)
        if ll > 0.0 and rr > 0.0:
            out["widthCorr"] = _r(math.fsum(a * b for a, b in zip(left, right)) / math.sqrt(ll * rr), 3)

    # decay: RMS envelope in 10 ms frames
    hop = max(1, int(sr * TIMBRE_ENV_S))
    env = []
    for s in range(i0, i1, hop):
        seg = mono[s:min(i1, s + hop)]
        env.append(math.fsum(v * v for v in seg) / len(seg))
    first = 0
    if note_off is not None:
        first = min(len(env), max(0, int((note_off * sr - i0) // hop)))
    if first < len(env):
        peak_i = max(range(first, len(env)), key=env.__getitem__)
        peak = env[peak_i]
        if peak > 0.0:
            limit = peak * 10.0 ** (-TIMBRE_DECAY_DB / 10.0)
            for k in range(peak_i + 1, len(env)):
                if env[k] <= limit:
                    out["decayS"] = _r((k - peak_i) * hop / sr, 3)
                    break
    return out


def _number(name, v):
    if isinstance(v, bool) or not isinstance(v, (int, float)) or not math.isfinite(v):
        raise MeasureError(f"{name} must be a finite number")
    return float(v)


def measure(path, bpm=None, grid=16, window=None, note_off=None):
    if not isinstance(path, str) or not path:
        raise MeasureError("path must be a file path")
    if bpm is not None:
        bpm = _number("bpm", bpm)
        if not 1.0 <= bpm <= 999.0:
            raise MeasureError("bpm must be 1..999")
    if grid is None:
        grid = 16
    grid = _number("grid", grid)
    if not grid.is_integer() or not 1 <= grid <= 192:
        raise MeasureError("grid must be a whole number 1..192 (16 = 1/16 notes)")
    grid = int(grid)
    if window is not None:
        if not isinstance(window, (list, tuple)) or len(window) != 2:
            raise MeasureError("window must be [t0, t1] in seconds")
        window = (_number("window[0]", window[0]), _number("window[1]", window[1]))
        if not 0.0 <= window[0] < window[1]:
            raise MeasureError("window needs 0 <= t0 < t1 (seconds)")
    if note_off is not None:
        note_off = _number("noteOff", note_off)   # checked against the span once its length is known

    sr, ch, samples, kind = read_wav(path)
    frames = len(samples) // ch
    duration = frames / sr

    bad = []   # indices of non-finite samples: left out of every level figure, as render does
    if not all(map(math.isfinite, samples)):
        bad = [i for i, v in enumerate(samples) if not math.isfinite(v)]
        for i in bad:
            samples[i] = 0.0
    non_finite = len(bad)
    finite_count = len(samples) - non_finite
    peak = max(map(abs, samples)) if samples else 0.0
    sum_sq = math.fsum(v * v for v in samples)

    res = {"path": path, "format": kind, "sampleRate": sr, "channels": ch, "frames": frames,
           "seconds": _r(duration, 4), "peakDb": _r(to_db(peak), 2),
           "rmsDb": _r(to_db(sum_sq / finite_count, power=True) if finite_count else SILENCE_DB, 2)}
    if non_finite:
        res["nonFinite"] = non_finite

    if ch == 1:
        mono = samples
    elif ch == 2:
        mono = array.array("d", ((l + r) * 0.5 for l, r in zip(samples[0::2], samples[1::2])))
    else:
        mono = array.array("d", (sum(fr) / ch for fr in zip(*(samples[c::ch] for c in range(ch)))))

    ons = onsets(sr, mono)
    res["onsetThresholdDb"] = ONSET_THRESHOLD_DB
    res["onsetCount"] = len(ons)

    if bpm is not None:
        beat = 60.0 / bpm
        step = beat * 4.0 / grid
        res["bpm"] = bpm
        res["grid"] = grid
        res["stepMs"] = _r(step * 1000.0)
        per_beat = []
        beat_frames = beat * sr
        nbeats = int(math.ceil(frames / beat_frames - 1e-9)) if frames else 0
        for b in range(nbeats):
            f0, f1 = int(round(b * beat_frames)), min(frames, int(round((b + 1) * beat_frames)))
            chunk = samples[f0 * ch:f1 * ch]
            n_fin = len(chunk) - (bisect.bisect_left(bad, f1 * ch) - bisect.bisect_left(bad, f0 * ch))
            ms = math.fsum(v * v for v in chunk) / n_fin if n_fin > 0 else 0.0
            per_beat.append(_r(to_db(ms, power=True), 2))
        res["rmsPerBeatDb"] = per_beat
        listed, devs = [], []
        for s in ons:
            t = s / sr
            k = int(round(t / step))
            dev = (t - k * step) * 1000.0
            devs.append(dev)
            listed.append({"t": _r(t, 5), "step": k, "devMs": _r(dev)})
        res["onsets"] = listed[:ONSET_LIST_MAX]
        if devs:
            res["maxAbsDevMs"] = _r(max(abs(d) for d in devs))
            res["meanDevMs"] = _r(sum(devs) / len(devs))
            res["meanAbsDevMs"] = _r(sum(abs(d) for d in devs) / len(devs))
    else:
        res["onsets"] = [_r(s / sr, 5) for s in ons[:ONSET_LIST_MAX]]
    if len(ons) > ONSET_LIST_MAX:
        res["onsetsListed"] = ONSET_LIST_MAX

    if window is not None:
        t0, t1 = window[0], min(window[1], duration)   # clamped before any index is computed
        if t0 >= duration:
            raise MeasureError(f"window starts after the end ({duration:.3f} s)")
        i0, i1 = int(round(t0 * sr)), min(frames, int(round(t1 * sr)))
        f0 = estimate_f0(sr, list(mono[i0:i1]))
        f0["window"] = [t0, t1]
        res["f0"] = f0
    else:
        t0, t1, i0, i1 = 0.0, duration, 0, frames
    if note_off is not None and not t0 <= note_off < t1:
        raise MeasureError(f"noteOff must lie inside the span [{t0:.3f}, {t1:.3f}) s "
                           f"({'the window' if window is not None else 'the whole file'})")

    # Story 19.2: timbre over the same span (the window when given, else the whole file)
    res.update(timbre(sr, ch, samples, mono, i0, i1, note_off))
    res["timbreSpan"] = [_r(t0, 4), _r(t1, 4)]
    if note_off is not None:
        res["noteOff"] = note_off
    return res


def main(argv):
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8")
    if not argv or argv[0] in ("-h", "--help"):
        print(__doc__)
        return 2
    path, bpm, grid, window, note_off = argv[0], None, 16, None, None
    i = 1
    try:
        while i < len(argv):
            a = argv[i]
            if a == "--bpm":
                bpm = float(argv[i + 1]); i += 2
            elif a == "--grid":
                grid = int(argv[i + 1]); i += 2
            elif a == "--note-off":
                note_off = float(argv[i + 1]); i += 2
            elif a == "--window":
                window = [float(argv[i + 1]), float(argv[i + 2])]; i += 3
            else:
                raise ValueError(f"unknown argument {a!r}")
    except (IndexError, ValueError) as e:
        print(f"jass_measure: {e or 'missing value'}\n\n{__doc__}", file=sys.stderr)
        return 2
    try:
        res = measure(path, bpm, grid, window, note_off)
    except MeasureError as e:
        print(f"jass_measure: {e}", file=sys.stderr)
        return 1
    print(json.dumps(res, indent=1, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
