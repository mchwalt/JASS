#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

// COMB (Story 21.17): a feedback comb filter tuned to the played note, one per channel strip.
//   y[n] = x[n] + FB * lowpass (y[n - D]),   D = one period of the comb's pitch
// The loop's one-pole low-pass (DAMP) is late by its own phase delay; CombTuning takes that off D,
// so the comb stays in tune at every DAMP.
//
// Level: teeth on the harmonics of a saw make it up to 35 dB louder, teeth between them change
// nothing, so no fixed gain fits. The make-up only ever turns DOWN: it holds the wet signal near
// the level the dry one had recently, and leaves a ring that outlives its input alone.
//
// The comb has a tooth at 0 Hz too: at FB 0.99 it would make a DC offset (a narrow pulse, an
// asymmetric fold) 100 times larger. So the loop is fed through a DC blocker; the dry path is not.

// Delay and low-pass for one pitch and DAMP: computed once per voice, shared by its strips.
struct CombTuning
{
    static constexpr double kMinHz = 16.0, kMaxHz = 8000.0;
    // The comb's C4: what the FREQ knobs show for it (1 Hz steps), not 261.63. The 2.5 cents between
    // them would put a high FB's narrow teeth beside every oscillator's upper harmonics (-10 dB at the 4th).
    static constexpr double kReferenceHz = 262.0;

    int   whole = 8;                              // D = whole + t
    float c0 = 1.0f, c1 = 0.0f, c2 = 0.0f, c3 = 0.0f;   // 4-point Hermite weights at t
    float lp = 1.0f;                              // one-pole coefficient

    static double cutoffHz (double damp) noexcept { return 20000.0 * std::pow (40.0, -std::clamp (damp, 0.0, 1.0)); }

    void set (double hz, double damp, double sampleRate) noexcept
    {
        if (hz == lastHz && damp == lastDamp && sampleRate == lastRate) return;
        constexpr double kTwoPi = 6.283185307179586;
        if (damp != lastDamp || sampleRate != lastRate)
            pole = std::exp (-kTwoPi * std::min (cutoffHz (damp), 0.45 * sampleRate) / sampleRate);
        lastHz = hz; lastDamp = damp; lastRate = sampleRate;

        const double f = std::clamp (hz, kMinHz, kMaxHz);
        const double w = kTwoPi * f / sampleRate;
        const double late = std::atan2 (pole * std::sin (w), 1.0 - pole * std::cos (w)) / w;
        const double d = std::max (2.0, sampleRate / f - late);
        whole = (int) d;
        const float t = (float) (d - whole), t2 = t * t, t3 = t2 * t;
        c0 = -0.5f * t + t2 - 0.5f * t3;          // one sample newer than `whole`
        c1 = 1.0f - 2.5f * t2 + 1.5f * t3;
        c2 = 0.5f * t + 2.0f * t2 - 1.5f * t3;
        c3 = -0.5f * t2 + 0.5f * t3;
        lp = (float) (1.0 - pole);
    }

private:
    double lastHz = -1.0, lastDamp = -1.0, lastRate = 0.0, pole = 0.0;
};

class CombFilter
{
public:
    static constexpr double kMaxFeedback = 0.99;

    double tune = 0.0;        // semitones above the played note (read by the voice, not here)
    double feedback = 0.85;   // 0..kMaxFeedback
    double damping = 0.25;    // 0 bright .. 1 dull (read by the voice, not here)
    double mix = 1.0;

    bool isEnabled() const noexcept { return enabled; }
    // Switched on during a note: from an empty line, never from the ring of an earlier use.
    void setEnabled (bool on) noexcept
    {
        if (on && ! enabled) reset();
        enabled = on;
    }

    // Message thread. The one allocation: a period of the lowest pitch.
    void prepare (double sampleRate)
    {
        int size = 16;
        while (size < (int) std::ceil (sampleRate / CombTuning::kMinHz) + 4) size *= 2;
        line.assign ((size_t) size, 0.0f);
        mask = size - 1;
        auto coeff = [sampleRate] (double seconds) { return (float) (1.0 - std::exp (-1.0 / (seconds * sampleRate))); };
        attack = coeff (0.005); refRelease = coeff (1.5); dcPole = (float) std::exp (-6.283185307179586 * 5.0 / sampleRate); wetRelease = coeff (0.1);
        used = true;
        reset();
    }

    void reset() noexcept
    {
        if (used) std::fill (line.begin(), line.end(), 0.0f);
        used = false;
        pos = 0;
        low = ref = level = 0.0f;
        lastIn = in = 0.0f;
    }

    float process (float x, const CombTuning& t) noexcept
    {
        if (line.empty()) return x;
        used = true;
        const int at = pos - t.whole;
        const float late = t.c0 * line[(size_t) ((at + 1) & mask)] + t.c1 * line[(size_t) (at & mask)]
                         + t.c2 * line[(size_t) ((at - 1) & mask)] + t.c3 * line[(size_t) ((at - 2) & mask)];
        low += t.lp * (late - low);
        const float fb = (float) std::clamp (feedback, 0.0, kMaxFeedback);
        in = x - lastIn + dcPole * in;
        lastIn = x;
        const float wet = in + fb * low;
        if (! std::isfinite (wet)) { reset(); return 0.0f; }
        line[(size_t) pos] = wet;
        pos = (pos + 1) & mask;

        const float x2 = in * in, w2 = wet * wet;
        ref   += (x2 > ref   ? attack : refRelease) * (x2 - ref);
        level += (w2 > level ? attack : wetRelease) * (w2 - level);
        const float target = 0.5f * ref;
        const float gain = level <= target ? 1.0f : std::max (1.0f - fb, std::sqrt (target / level));

        const float m = (float) mix;
        return x * (1.0f - m) + wet * gain * m;
    }

private:
    bool enabled = false, used = false;
    std::vector<float> line;
    int mask = 0, pos = 0;
    float low = 0.0f;                    // the loop's low-pass
    float ref = 0.0f, level = 0.0f;      // mean squares, dry and wet
    float lastIn = 0.0f, in = 0.0f, dcPole = 0.0f;   // DC blocker, 5 Hz
    float attack = 0.0f, refRelease = 0.0f, wetRelease = 0.0f;
};
