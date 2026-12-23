#pragma once
#include "WavetableBank.h"
#include "PairDecimator.h"
#include <array>
#include <algorithm>
#include <cmath>

// Wavetable oscillator: plays a WavetableBank, morphing through frames via
// the Position parameter. Supports unison/detune like the main oscillator.
// Ported from the C# Synthy WavetableOscillator.
class WavetableOscillator
{
public:
    static constexpr int maxUnison = 7;

    void setEnabled(bool on) { enabled = on; }
    void setFrequency(double f) { frequency = f; }
    void setAmplitude(double a) { amplitude = a; }
    void setPosition(double p) { position = p; }
    void setSampleRate(double sr) { sampleRate = sr; stepRate = sampleRate * oversampling; }
    // CROSS MOD oversampling (Story 21.16), as Oscillator::setOversampling.
    void setOversampling(int factor)
    {
        if (factor == oversampling)
            return;
        if (oversampling == 1)
        {
            stepLast.fill(lastRaw);
            stepPrev.fill(prevRaw);
        }
        else
        {
            lastRaw = stepLast[0];
            prevRaw = stepPrev[0];
        }
        oversampling = factor;
        stepRate = sampleRate * factor;
    }
    bool isEnabled() const { return enabled; }
    void setUnisonCount(int c) { unisonCount = std::clamp(c, 1, maxUnison); }
    void setDetuneAmount(double cents) { detuneCents = cents; }
    void setBank(const WavetableBank* b) { bank = b; }
    // Self-FM (feedback), same design as Oscillator: the previous pre-gain output offsets the
    // read phase, damped DX-style by averaging the last two samples. On a wavetable the result
    // depends on the frame's own spectrum, so the same knob reads differently per bank/position.
    void setFeedback(double fb) { feedbackAmount = std::clamp(fb, 0.0, 1.0); }
    double getFrequency() const { return frequency; }
    double getAmplitude() const { return amplitude; }
    double getPosition() const { return position; }
    int getUnisonCount() const { return unisonCount; }
    double getDetuneAmount() const { return detuneCents; }
    double getFeedback() const { return feedbackAmount; }

    void reset() { phases.fill(0.0); lastRaw = 0.0; prevRaw = 0.0; stepLast.fill(0.0); stepPrev.fill(0.0); }

    float nextSample()
    {
        // Bail only when OFF or unusable. NOT on a tiny amplitude — that froze the phase (see the
        // Oscillator fix), so a tremolo'd wavetable drifted in pitch. Output is ~0 here anyway.
        if (!enabled || bank == nullptr)
            return 0.0f;

        // Self-FM read-phase offset (see Oscillator::nextSample for the scaling/damping notes).
        const double fbOffset = feedbackAmount * 0.5 * (lastRaw + prevRaw) * 0.5;

        updateDetune();

        double sum = 0.0;
        for (int i = 0; i < unisonCount; ++i)
        {
            double freq = frequency * detuneMul[(size_t) i];

            double readPhase = phases[(size_t) i] + fbOffset;
            readPhase -= std::floor(readPhase);   // getSample expects [0,1)
            sum += bank->getSample(readPhase, position);

            phases[(size_t) i] += freq / stepRate;
            if (phases[(size_t) i] >= 1.0)
                phases[(size_t) i] -= 1.0;
        }

        sum /= unisonCount;
        prevRaw = lastRaw;
        lastRaw = sum;   // pre-gain average, feeds next sample's self-FM
        return static_cast<float>(sum * amplitude);
    }

    // One host sample as kFactor inner steps (21.16), as Oscillator::renderSteps - the WAVETABLE is only
    // ever the CROSS MOD SRC there, so it takes no FM and no sync.
    void renderSteps(std::array<float, PairOversampling::kFactor>& out)
    {
        constexpr int n = PairOversampling::kFactor;
        out.fill(0.0f);
        if (!enabled || bank == nullptr)
            return;
        updateDetune();
        double sum[n] {}, read[n];
        for (int i = 0; i < unisonCount; ++i)
        {
            const double start = phases[(size_t) i], inc = frequency * detuneMul[(size_t) i] / stepRate;
            for (int j = 0; j < n; ++j)
            {
                const double p = start + j * inc + feedbackAmount * 0.5 * (stepLast[(size_t) j] + stepPrev[(size_t) j]) * 0.5;
                read[j] = p - std::floor(p);
                if (read[j] >= 1.0) read[j] = 0.0;   // a tiny negative p rounds up to 1: past the table
            }
            bank->addSamples(read, n, position, sum);
            const double end = start + n * inc;
            phases[(size_t) i] = end - std::floor(end);
        }
        stepPrev = stepLast;
        for (int j = 0; j < n; ++j)
        {
            stepLast[(size_t) j] = sum[j] / unisonCount;
            out[(size_t) j] = static_cast<float>(stepLast[(size_t) j] * amplitude);
        }
    }

private:
    void updateDetune()
    {
        // The detune factors, recomputed only when VOICES or DETUNE changed (21.16).
        if (unisonCount != detuneForCount || detuneCents != detuneForCents)
        {
            detuneForCount = unisonCount; detuneForCents = detuneCents;
            for (int i = 0; i < unisonCount; ++i)
            {
                double detuneOffset = 0.0;
                if (unisonCount > 1)
                {
                    double spread = (2.0 * i / (unisonCount - 1)) - 1.0;
                    detuneOffset = spread * detuneCents;
                }
                detuneMul[(size_t) i] = std::pow(2.0, detuneOffset / 1200.0);
            }
        }
    }

    std::array<double, maxUnison> phases{};
    const WavetableBank* bank = nullptr;
    bool enabled = false;
    double frequency = 261.63;
    double amplitude = 0.5;
    double position = 0.0;
    double sampleRate = 44100.0;
    double detuneCents = 25.0;
    int unisonCount = 1;
    double feedbackAmount = 0.0;   // Self-FM depth (0..1); 0 = off
    double lastRaw = 0.0;          // previous pre-gain output, fed back into the phase
    double prevRaw = 0.0;          // output before that — averaged with lastRaw (DX-style damping)
    int    oversampling = 1;       // 21.16: steps per host sample
    double stepRate = 44100.0;     // sampleRate x oversampling
    std::array<double, PairOversampling::kFactor> stepLast{}, stepPrev{};   // FB history while oversampled: one and two host samples back
    std::array<double, maxUnison> detuneMul{};   // cached detune factors
    int    detuneForCount = 0;     // what they belong to (0 = none yet)
    double detuneForCents = 0.0;
};
