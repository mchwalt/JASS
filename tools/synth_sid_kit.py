# Generates the SIDDrums kit: drums the way C-64 players made them, computed from a model of the
# SID chip's oscillator. No recordings.
#
#   - One voice, its waveform and pitch rewritten once per video frame (PAL, 50 Hz): a noise burst,
#     then pulse or triangle falling in steps. The hard steps are the sound.
#   - Phase accumulator 24 bit at 985248 Hz; noise = 23-bit shift register clocked by accumulator
#     bit 19, eight of its bits as the output; pulse and triangle 12 bit.
#   - Volume in 8-bit envelope steps, exponential decay. No filter.
#   - The chip-rate signal is cut at 20 kHz (FFT) and written at 48 kHz.
#
# Where the kit leaves the chip, on purpose: hats and crash run at 9.5 to 15.6 kHz, the chip's
# frequency register ends at 3849 Hz; the crash starts on a pulse; the clap's gaps are a 90 Hz saw.
# A corrected version (and a noise that never repeats) lost the A/B by ear: "alt ist besser"
# (maintainer, 2026-12-23). Do not "fix" these without a listening test.
#
# Usage:  python tools/synth_sid_kit.py Samples SIDDrums__      (the shipped, flat layout)
#         python tools/synth_sid_kit.py %AppData%\JASS\Samples\SIDDrums   (hear it without a rebuild)
import os, sys, wave
import numpy as np

CLOCK, SR, FRAME = 985248, 48000, 0.02
N, P, T, S = "noise", "pulse", "triangle", "saw"


def lfsr(n):
    reg, out = 0x7FFFFF, np.empty(n)
    for i in range(n):
        out[i] = sum(((reg >> b) & 1) << (7 - k) for k, b in enumerate((20, 18, 14, 11, 9, 5, 2, 0)))
        reg = ((reg << 1) | (((reg >> 22) ^ (reg >> 17)) & 1)) & 0x7FFFFF
    return out / 127.5 - 1.0


NOISE = lfsr(40000)


def voice(frames, decay, hold=0.0, length=None, pw=0.5):
    """frames: (waveform, Hz) per video frame, the last one stays. decay: seconds to -60 dB after hold."""
    dur = np.ceil((length or hold + decay) * 32) / 32          # whole number of samples at both rates (985248 / 32, 48000 / 32)
    n = int(round(dur * CLOCK))
    t = np.arange(n) / CLOCK
    f = np.minimum((t / FRAME).astype(int), len(frames) - 1)
    hz = np.array([x[1] for x in frames], float)[f]
    acc = np.cumsum(np.round(hz * 2 ** 24 / CLOCK))            # the 16-bit frequency register's resolution
    ph = (acc % 2 ** 24) / 2 ** 24
    out = {P: np.where(ph >= pw, 1.0, -1.0), S: np.floor(ph * 4096) / 2047.5 - 1,
           T: np.floor(np.where(ph < 0.5, 2 * ph, 2 - 2 * ph) * 4095) / 2047.5 - 1,
           N: NOISE[(np.floor((acc + 2 ** 19) / 2 ** 20)).astype(int) % len(NOISE)]}
    kind = np.array([x[0] for x in frames])[f]
    y = np.select([kind == k for k in out], list(out.values()))
    env = np.where(t < hold, 1.0, 10 ** (-3 * np.maximum(t - hold, 0) / decay))
    y = y * np.floor(env * 255) / 255
    m = int(round(dur * SR))
    Y = np.fft.rfft(y)[: m // 2 + 1]
    q = np.arange(len(Y)) / dur
    return np.fft.irfft(Y * np.clip((22000 - q) / 2000, 0, 1), m) * m / n


def drums():
    return {
        # key: (name, level, audio)
        36: ("Kick", 1.00, voice([(N, 2400), (P, 220), (P, 147), (T, 110), (T, 82), (T, 62), (T, 49), (T, 41)], 0.24, 0.06)),
        38: ("Snare", 0.90, voice([(P, 330), (N, 3200), (P, 185), (N, 2700), (N, 3600), (N, 3600), (N, 3000)], 0.22, 0.05)),
        39: ("Clap", 0.80, voice([(N, 1500), (S, 90), (N, 1700), (S, 90), (N, 1600), (N, 1500)], 0.20, 0.09)),
        37: ("Rim", 0.65, voice([(P, 1244), (P, 622)], 0.05, 0.015, pw=0.25)),
        42: ("HatClosed", 0.50, voice([(N, 15600)], 0.06, 0.01)),
        46: ("HatOpen", 0.50, voice([(N, 15600), (N, 13000)], 0.32, 0.03)),
        45: ("Tom", 0.85, voice([(N, 2000), (P, 294), (P, 247), (P, 208), (P, 175), (P, 147), (P, 131), (P, 117), (P, 104)], 0.28, 0.08)),
        49: ("Crash", 0.60, voice([(P, 440), (N, 9500), (N, 12500), (N, 10500)], 1.10, 0.04)),
    }


def main():
    out, prefix = sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else ""
    os.makedirs(out, exist_ok=True)
    lines = ["// SIDDrums - C-64 style drums, computed from a model of the SID chip by tools/synth_sid_kit.py",
             "// (no recordings): one voice per drum, waveform and pitch rewritten every 20 ms.", ""]
    for key, (name, level, y) in drums().items():
        y = y - y.mean() * np.linspace(1, 0, len(y))
        y = y / np.abs(y).max() * 0.89 * level
        k = int(0.003 * SR); y[-k:] *= np.linspace(1, 0, k)
        with wave.open(os.path.join(out, prefix + name + ".wav"), "wb") as w:
            w.setnchannels(1); w.setsampwidth(2); w.setframerate(SR)
            w.writeframes((y * 32767).astype("<i2").tobytes())
        choke = " group=1 off_by=1" if name.startswith("Hat") else ""
        lines.append(f"<region> key={key} sample={name}.wav{choke}")
        print(key, name, f"{len(y) / SR:.2f} s")
    with open(os.path.join(out, prefix + "SIDDrums.sfz"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")


if __name__ == "__main__":
    main()
