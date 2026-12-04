#include "Oscillator.h"
#include <atomic>
#include <cstdint>

double Oscillator::generateSample(double ph) const
{
    switch (waveform)
    {
        case WaveformType::Sine:
            return std::sin(2.0 * M_PI * ph);
        case WaveformType::Sawtooth:
        case WaveformType::SuperSaw:   // one of its seven saws (nextSuperSaw sums them)
            return 2.0 * ph - 1.0;
        case WaveformType::Square:
            return ph < 0.5 ? 1.0 : -1.0;
        case WaveformType::Triangle:
            return 4.0 * std::abs(ph - 0.5) - 1.0;
    }
    return 0.0;
}

float Oscillator::nextSample(double fmOffset)
{
    // Only bail when the oscillator is OFF. Do NOT early-out on a tiny amplitude: that skipped the
    // phase increment below, so amplitude modulated to ~0 (tremolo trough) froze the phase and the
    // pitch drifted when it came back. The output is naturally ~0 here anyway (sum * amplitude).
    if (!enabled)
        return 0.0f;

    // Self-FM: offset the read phase by the previous (pre-gain) output. Using the
    // pre-gain value keeps the feedback character independent of the AMP knob. Scaled
    // to ±0.5 cycles at full depth — enough to reach the sine→saw morph and beyond.
    // The two-sample average is the classic DX-style damping: a raw one-sample loop
    // flips sign at the loop's Nyquist and explodes into broadband chaos early; the
    // average zeroes that alternating component, so high FB stays a playable growl.
    const double fbOffset = feedbackAmount * 0.5 * (lastRaw + prevRaw) * 0.5;

    if (waveform == WaveformType::SuperSaw)
        return nextSuperSaw(fbOffset, fmOffset);

    double sum = 0.0;

    for (int i = 0; i < unisonCount; ++i)
    {
        // Symmetric detune: voice 0 = center, others spread ± evenly
        double detuneOffset = 0.0;
        if (unisonCount > 1)
        {
            // Map voice index to range -1..+1
            double spread = (2.0 * i / (unisonCount - 1)) - 1.0;
            detuneOffset = spread * detuneCents;
        }

        double freq = frequency * std::pow(2.0, detuneOffset / 1200.0);
        // Read at the feedback-modulated phase, wrapped to [0,1) so the non-sine
        // waveforms (which assume that range) stay valid.
        double readPhase = phases[i] + fbOffset;
        readPhase -= std::floor(readPhase);
        sum += generateSample(readPhase);

        phases[i] += (freq + fmOffset) / sampleRate;
        if (phases[i] >= 1.0)
            phases[i] -= 1.0;
        if (phases[i] < 0.0)
            phases[i] += 1.0;
    }

    sum /= unisonCount;
    prevRaw = lastRaw;
    lastRaw = sum;   // pre-gain average, feeds next sample's self-FM
    return static_cast<float>(sum * amplitude);
}

// SuperSaw (Story 21.10): a centre saw and three detuned pairs at Szabo's measured JP-8000 offsets,
// f·(1 + offset·D(x)) with x = UNISON DETUNE 0..1 (incl. its modulation); centre / side gains from
// MIX; one first-order high-pass at the fundamental on the sum. Naive saws like every JASS wave;
// mono — width comes from CHORUS / STEREO. UNISON VOICES does not apply (always seven saws).
float Oscillator::nextSuperSaw(double fbOffset, double fmOffset)
{
    // Level: the sum is scaled so MIX 0.75 (centre as loud as each side saw) has a single saw's RMS
    // BEFORE the high-pass (incoherent saws: 1 / sqrt(c^2 + 6 s^2) at MIX 0.75); the high-pass at
    // the fundamental then takes about 1.5 dB off.
    static constexpr double level = 0.6394065;

    const double x = std::clamp(detuneCents / 100.0, 0.0, 1.0);   // the oscillator gets DETUNE as cents (×100)
    if (x != superSawX)
    {
        superSawX = x;
        superSawD = superSawDetune(x);
    }

    double sum = 0.0;
    for (int k = 0; k < superSawVoices; ++k)
    {
        double readPhase = phases[(size_t) k] + fbOffset;
        readPhase -= std::floor(readPhase);
        sum += (k == 3 ? superSawCentre : superSawSide) * (2.0 * readPhase - 1.0);

        const double freq = frequency * (1.0 + superSawOffsets[k] * superSawD);
        auto& ph = phases[(size_t) k];
        ph += (freq + fmOffset) / sampleRate;
        if (ph >= 1.0)
            ph -= 1.0;
        if (ph < 0.0)
            ph += 1.0;
    }
    sum *= level;

    // One-pole high-pass, cutoff tracking the fundamental: y = a·(y1 + x − x1), a = 1 / (1 + 2π·fc/fs).
    const double a = 1.0 / (1.0 + 2.0 * M_PI * std::max(frequency, 0.0) / sampleRate);
    const double y = a * (hpOut + sum - hpIn);
    hpIn = sum;
    hpOut = y;

    prevRaw = lastRaw;
    lastRaw = y;   // pre-gain output, feeds next sample's self-FM
    return static_cast<float>(y * amplitude);
}

// Fresh random start phases for the seven saws. Lock-free: one shared atomic seed stepped per call
// (golden-ratio increment), then a xorshift per saw — RT-safe on the audio thread.
void Oscillator::randomisePhases()
{
    static std::atomic<std::uint32_t> seed { 0x2545F491u };
    std::uint32_t s = seed.fetch_add(0x9E3779B9u, std::memory_order_relaxed) | 1u;
    for (int k = 0; k < superSawVoices; ++k)
    {
        s ^= s << 13; s ^= s >> 17; s ^= s << 5;
        phases[(size_t) k] = (s >> 8) * (1.0 / 16777216.0);   // 24 bits → [0, 1)
    }
}
