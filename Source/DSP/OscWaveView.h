#pragma once
#include <array>
#include <cmath>
#include <vector>
#include <algorithm>
#include "Oscillator.h"

// OSC wave view (Story 21.12): what an OSC module's picture is drawn from. Two pure pieces, no UI
// and no audio thread, so the selftest can check them headless:
//   * OscMod - how a modulation offset moves FB, ROUND, DETUNE and VOICES. The voice
//     (SynthVoice::renderNextBlock) calls exactly these, so the picture and the sound share one
//     scaling: base + GLOBAL ("Alle OSC") offset + this OSC's OWN offset, each x its range, clamped.
//   * renderWavePeriod - a few periods through a private Oscillator (the same code that sounds),
//     the last two returned, normalised to +-1 (the view shows shape, not level - AMP stays out).
namespace OscMod
{
    // FB and ROUND: 0..1, an offset of 1 moves half the range (the 0.5 scale of every FB target).
    inline double feedback (double base, double global, double own) { return std::clamp (base + global * 0.5 + own * 0.5, 0.0, 1.0); }
    inline double round    (double base, double global, double own) { return std::clamp (base + global * 0.5 + own * 0.5, 0.0, 1.0); }
    // DETUNE in the oscillator's cents (param x 100): an offset of 1 moves 50 cents, clamped 0..100.
    inline double detuneCents (double baseCents, double global, double own) { return std::clamp (baseCents + global * 50.0 + own * 50.0, 0.0, 100.0); }
    // VOICES 1..7: an offset of 1 moves three voices, rounded to the nearest count (ties to even).
    inline int voices (double base, double global, double own)
    {
        return (int) std::nearbyint (std::clamp (base + global * 3.0 + own * 3.0, 1.0, 7.0));
    }
    // DUAL (Story 21.2) in cents 0..50: an offset of 1 moves 25 cents. WIDTH 0..1: an offset of 1
    // moves half the range. The wave view draws instance 1 only, so it does not read them.
    inline double dualCents (double baseCents, double global, double own) { return std::clamp (baseCents + global * 25.0 + own * 25.0, 0.0, 50.0); }
    inline double width     (double base, double global, double own)      { return std::clamp (base + global * 0.5 + own * 0.5, 0.0, 1.0); }
}

// What one picture depends on, in the oscillator's own units (DETUNE in cents, as Parameters.h
// hands it to the oscillator). Compared field by field to decide whether to render again.
// WAVE and MIX are not MOD MATRIX targets (MIX as a target is deferred), so the view takes their
// knob values as they are; ROUND, FB, DETUNE and VOICES arrive modulated through OscMod.
struct OscViewParams
{
    WaveformType wave = WaveformType::Sine;
    double round = 0.0, feedback = 0.0, detuneCents = 0.0, ssMix = 0.75;
    int voices = 1;

    bool operator== (const OscViewParams& o) const
    {
        return wave == o.wave && round == o.round && feedback == o.feedback
            && detuneCents == o.detuneCents && ssMix == o.ssMix && voices == o.voices;
    }
    bool operator!= (const OscViewParams& o) const { return ! (*this == o); }
};

// Two periods of the wave as 2n points (n per period), normalised so the largest |sample| is 1;
// all zeros only when the signal truly is 0. The oscillator runs as a real note does - at a real
// sample rate and pitch (default 48 kHz, 220 Hz) - so ROUND's Nyquist clamp and the per-sample
// self-FM behave as they sound; the two periods after four settling ones (FB, the SuperSaw
// high-pass, ROUND) are then read off by linear interpolation at the n points per period.
// Deterministic: the same parameters give the same points every time - a SuperSaw, or a detuned
// unison stack, starts at fixed, spread phases instead of random ones (no shared random seed is
// touched), so the view never flickers; everything else starts at phase 0, as reset() does.
inline std::vector<float> renderWavePeriod (const OscViewParams& p, int n,
                                            double sampleRate = 48000.0, double f0 = 220.0)
{
    n = std::max (n, 8);
    Oscillator o;
    o.setSampleRate (sampleRate);
    o.setFrequency (f0);
    o.setAmplitude (1.0);
    o.setEnabled (true);
    o.setUnisonCount (p.voices);
    o.setDetuneAmount (p.detuneCents);
    o.setFeedback (p.feedback);
    o.setSuperSawMix (p.ssMix);
    o.setRound (p.round);

    // Spread, irregular start phases (a stack of saws seen mid-note). An undetuned unison stack
    // stays coherent in the sound (all voices start at 0), so it does here too.
    static constexpr std::array<double, Oscillator::maxUnison> spread { 0.0, 0.61, 0.27, 0.83, 0.12, 0.49, 0.71 };
    std::array<double, Oscillator::maxUnison> start {};
    if (p.wave == WaveformType::SuperSaw || (p.voices > 1 && p.detuneCents > 0.0))
        start = spread;
    o.resetForView (p.wave, start);

    // Samples run from t = 0; the window is [4 P, 6 P) with P = fs / f0 samples per period.
    static constexpr int settle = 4;
    const double period = sampleRate / f0;
    std::vector<float> raw ((size_t) std::ceil ((settle + 2) * period) + 2);
    for (auto& s : raw)
        s = o.nextSample();

    std::vector<float> out ((size_t) (2 * n));
    float peak = 0.0f;
    for (size_t k = 0; k < out.size(); ++k)
    {
        const double t = settle * period + (double) k * period / n;
        const auto i0 = (size_t) t;
        const float frac = (float) (t - (double) i0);
        out[k] = raw[i0] + frac * (raw[i0 + 1] - raw[i0]);
        peak = std::max (peak, std::abs (out[k]));
    }
    if (peak > 1.0e-9f)
        for (auto& s : out) s /= peak;
    else
        std::fill (out.begin(), out.end(), 0.0f);
    return out;
}
