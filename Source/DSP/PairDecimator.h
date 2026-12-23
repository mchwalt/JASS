#pragma once
#include <array>
#include <cmath>

// CROSS MOD oversampling (Story 21.16): the SRC / DEST pair runs at kFactor x the host rate and each
// emitted source is brought back by one linear-phase low-pass. The inner steps of host sample n sit at
// the times n .. n + 7/8, so with 16 D + 15 taps ending at the last inner step the filter is late by
// exactly D whole host samples - everything outside the pair is delayed by the same D.
namespace PairOversampling
{
    inline constexpr int kFactor = 8;
    inline constexpr int kDelay  = 15;                                  // host samples
    inline constexpr int kTaps   = 2 * kFactor * kDelay + 2 * kFactor - 1;   // 255
    inline constexpr int kPhases = kDelay * 2 + 2;                      // host samples one input reaches: 32

    // coeff[j][k]: what inner step j (0 .. 7) of host sample n adds to host sample n + k.
    using Table = std::array<std::array<float, kPhases>, kFactor>;

    inline Table makeTable()
    {
        // Kaiser-windowed sinc (beta 8), cutoff 21.5 / 24 of the host's Nyquist: flat at 16 kHz,
        // -1.2 dB at 20 kHz, below -80 dB from 28 kHz up (at 48 kHz).
        auto bessel0 = [] (double x)
        {
            double sum = 1.0, term = 1.0;
            for (int i = 1; i < 40; ++i) { const double q = x / (2.0 * i); term *= q * q; sum += term; }
            return sum;
        };
        constexpr double pi = 3.14159265358979323846;
        const double fc = 0.5 / kFactor * (21500.0 / 24000.0), mid = 0.5 * (kTaps - 1);
        std::array<double, kTaps> h {};
        double sum = 0.0;
        for (int i = 0; i < kTaps; ++i)
        {
            const double t = i - mid, r = t / mid, x = 2.0 * pi * fc * t;
            h[(size_t) i] = (t == 0.0 ? 1.0 : std::sin (x) / x) * bessel0 (8.0 * std::sqrt (std::fmax (0.0, 1.0 - r * r)));
            sum += h[(size_t) i];
        }
        Table t {};
        for (int j = 0; j < kFactor; ++j)
            for (int k = 0; k < kPhases; ++k)
                if (const int m = kFactor * k + kFactor - 1 - j; m < kTaps)
                    t[(size_t) j][(size_t) k] = (float) (h[(size_t) m] / sum);
        return t;
    }
    inline const Table table = makeTable();   // built at start-up, never on the audio thread

    // Where the kFactor inner steps of one host sample stand, shared by every voice of an oscillator:
    // the phase before step j is keep[j] x (phase at the start) + steps[j] x (its own increment). A hard
    // sync restart after a step sets keep to 0 and steps to the part of a step since the restart.
    // Index kFactor is the start of the next host sample.
    struct StepTiming
    {
        std::array<double, kFactor + 1> keep, steps;
        StepTiming() noexcept
        {
            keep.fill (1.0);
            for (int j = 0; j <= kFactor; ++j) steps[(size_t) j] = j;
        }
        void restartAfter (int step, double alpha) noexcept
        {
            for (int j = step + 1; j <= kFactor; ++j) { keep[(size_t) j] = 0.0; steps[(size_t) j] = alpha + (j - step - 1); }
        }
    };

    // One per emitted source. Fixed size, no allocation: push() collects the kFactor inner steps, pull()
    // adds them to the host samples they reach (plain loops over k, so the compiler vectorises them)
    // and takes the finished one. All kFactor steps must be pushed before each pull().
    class Decimator
    {
    public:
        void reset() noexcept { acc.fill (0.0f); }
        void push (int innerStep, float x) noexcept { in[(size_t) innerStep] = x; }
        float pull() noexcept
        {
            float a[kPhases + 1];   // a local copy: nothing here can alias the table
            for (int k = 0; k < kPhases; ++k)
                a[k] = acc[(size_t) k];
            a[kPhases] = 0.0f;
            for (int j = 0; j < kFactor; j += 4)
            {
                const float* c0 = table[(size_t) j].data();
                const float* c1 = table[(size_t) j + 1].data();
                const float* c2 = table[(size_t) j + 2].data();
                const float* c3 = table[(size_t) j + 3].data();
                const float x0 = in[(size_t) j], x1 = in[(size_t) j + 1], x2 = in[(size_t) j + 2], x3 = in[(size_t) j + 3];
                for (int k = 0; k < kPhases; ++k)
                    a[k] += (c0[k] * x0 + c1[k] * x1) + (c2[k] * x2 + c3[k] * x3);
            }
            for (int k = 0; k < kPhases; ++k)
                acc[(size_t) k] = a[k + 1];
            return a[0];
        }
    private:
        std::array<float, kPhases> acc {};
        std::array<float, kFactor> in {};
    };

    // The rest of the voice, kDelay host samples later.
    class DelayLine
    {
    public:
        void reset() noexcept { line.fill (0.0f); pos = 0; }
        float process (float x) noexcept
        {
            const float y = line[(size_t) pos];
            line[(size_t) pos] = x;
            pos = (pos + 1) % kDelay;
            return y;
        }
    private:
        std::array<float, kDelay> line {};
        int pos = 0;
    };
}
