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
    updateDetune();

    for (int i = 0; i < unisonCount; ++i)
    {
        double freq = frequency * detuneMul[(size_t) i];
        // Read at the feedback-modulated phase, wrapped to [0,1) so the non-sine
        // waveforms (which assume that range) stay valid.
        const double readPhase = wrapPhase(phases[i] + fbOffset);
        sum += generateSample(readPhase);

        phases[i] += (freq + fmOffset) / stepRate;
        if (phases[i] >= 1.0)
            phases[i] -= 1.0;
        if (phases[i] < 0.0)
            phases[i] += 1.0;
    }

    sum /= unisonCount;
    prevRaw = lastRaw;
    lastRaw = sum;   // pre-gain average, feeds next sample's self-FM (unrounded: FB keeps its character)
    return static_cast<float>(applyRound(sum) * amplitude);
}

// The level of the SuperSaw's sum: MIX 0.75 (centre as loud as each side saw) has a single saw's RMS
// BEFORE the high-pass (incoherent saws: 1 / sqrt(c^2 + 6 s^2) at MIX 0.75); the high-pass at the
// fundamental then takes about 1.5 dB off.
static constexpr double superSawLevel = 0.6394065;

// One-pole high-pass, cutoff tracking the fundamental: y = a·(y1 + x − x1), a = 1 / (1 + 2π·fc/fs).
double Oscillator::superSawHighPass(double x)
{
    const double a = 1.0 / (1.0 + 2.0 * M_PI * std::max(frequency, 0.0) / stepRate);
    const double y = a * (hpOut + x - hpIn);
    hpIn = x;
    hpOut = y;
    return y;
}

void Oscillator::updateLanes()
{
    const bool superSaw = waveform == WaveformType::SuperSaw;
    if (frequency == lanesForFreq && stepRate == lanesForRate && detuneCents == lanesForCents && unisonCount == lanesForCount
        && waveform == lanesForWave && superSawCentre == lanesForCentre)
        return;
    lanesForFreq = frequency; lanesForRate = stepRate; lanesForCents = detuneCents; lanesForCount = unisonCount;
    lanesForWave = waveform; lanesForCentre = superSawCentre;   // MIX sets centre and side together
    if (superSaw)
    {
        const double x = std::clamp(detuneCents / 100.0, 0.0, 1.0);
        if (x != superSawX)
        {
            superSawX = x;
            superSawD = superSawDetune(x);
        }
    }
    else
        updateDetune();
    lanes = superSaw ? superSawVoices : unisonCount;
    for (int i = 0; i < lanes; ++i)
    {
        const auto k = (size_t) i;
        laneInc[k]  = frequency * (superSaw ? 1.0 + superSawOffsets[i] * superSawD : detuneMul[k]) / stepRate;
        laneGain[k] = superSaw ? superSawLevel * (i == 3 ? superSawCentre : superSawSide) : 1.0 / unisonCount;
    }
}

// One host sample in kFactor steps (Story 21.16): what kFactor calls of nextSample / nextSuperSaw at
// the inner rate do, reordered. FB reads whole host samples back, so every read phase of the eight
// steps is known at the start; each voice is then one straight loop over the steps, which the
// compiler vectorises - UNISON 7 at 8 steps per sample is what the HQ switch costs.
void Oscillator::renderSteps(const PairOversampling::StepTiming& timing, double restartPhase, const double* fmOffsets, Steps& out)
{
    constexpr int n = PairOversampling::kFactor;
    if (!enabled)
    {
        out.fill(0.0f);
        return;
    }
    updateLanes();

    // The part of the read phase every voice shares: FB, FM so far, a restart's start phase. Kept in
    // [0, 1), so all phases below are >= 0 and the truncation to int is a floor. The reading is done in
    // float (eight to a register, its rounding sits near -140 dB); the phases themselves stay double.
    float keep[n], steps[n], shared[n], sum[n] {}, v[n];
    double fm = 0.0;
    for (int j = 0; j < n; ++j)
    {
        const auto k = (size_t) j;
        keep[j] = (float) timing.keep[k]; steps[j] = (float) timing.steps[k];
        shared[j] = (float) wrapPhase(feedbackAmount * 0.5 * (stepLast[k] + stepPrev[k]) * 0.5 + fm + (1.0 - timing.keep[k]) * restartPhase);
        if (fmOffsets != nullptr)
            fm += fmOffsets[j] / stepRate;
    }
    const double endKeep = timing.keep[n], endSteps = timing.steps[n], endShared = wrapPhase(fm + (1.0 - endKeep) * restartPhase);

    for (int i = 0; i < lanes; ++i)
    {
        const double phase = phases[(size_t) i], step = laneInc[(size_t) i];
        const float p0 = (float) phase, inc = (float) step, gain = (float) laneGain[(size_t) i];
        for (int j = 0; j < n; ++j)
        {
            const float p = keep[j] * p0 + steps[j] * inc + shared[j];
            v[j] = p - (float) (int) p;
        }
        switch (waveform)
        {
            case WaveformType::Sine:     for (int j = 0; j < n; ++j) sum[j] += gain * std::sin((float) (2.0 * M_PI) * v[j]); break;
            case WaveformType::Square:   for (int j = 0; j < n; ++j) sum[j] += gain * (v[j] < 0.5f ? 1.0f : -1.0f); break;
            case WaveformType::Triangle: for (int j = 0; j < n; ++j) sum[j] += gain * (4.0f * std::abs(v[j] - 0.5f) - 1.0f); break;
            case WaveformType::Sawtooth:
            case WaveformType::SuperSaw: for (int j = 0; j < n; ++j) sum[j] += gain * (2.0f * v[j] - 1.0f); break;
        }
        phases[(size_t) i] = wrapPhase(endKeep * phase + endSteps * step + endShared);
    }
    if (endKeep == 0.0)   // restarted: a voice that is not sounding starts with the others if VOICES rises
        for (int i = lanes; i < maxUnison; ++i)
            phases[(size_t) i] = wrapPhase(endSteps * frequency / stepRate + endShared);

    stepPrev = stepLast;
    for (int j = 0; j < n; ++j)
        stepLast[(size_t) j] = waveform == WaveformType::SuperSaw ? superSawHighPass(sum[j]) : (double) sum[j];

    if (roundAmount <= 0.0 || waveform == WaveformType::Sine)   // applyRound, with its coefficients looked up once
    {
        for (int j = 0; j < n; ++j)
            out[(size_t) j] = static_cast<float>(stepLast[(size_t) j] * amplitude);
        roundY = stepLast[n - 1];
        return;
    }
    updateRound();
    const double fade = std::min(1.0, roundAmount / 0.1);
    double y = roundY;
    for (int j = 0; j < n; ++j)
    {
        const double x = stepLast[(size_t) j];
        y += roundG * (x - y);
        out[(size_t) j] = static_cast<float>((x + fade * (y * roundComp - x)) * amplitude);
    }
    roundY = y;
}

// SuperSaw (Story 21.10): a centre saw and three detuned pairs at Szabo's measured JP-8000 offsets,
// f·(1 + offset·D(x)) with x = UNISON DETUNE 0..1 (incl. its modulation); centre / side gains from
// MIX; one first-order high-pass at the fundamental on the sum. Naive saws like every JASS wave;
// mono — width comes from CHORUS / STEREO. UNISON VOICES does not apply (always seven saws).
float Oscillator::nextSuperSaw(double fbOffset, double fmOffset)
{
    const double x = std::clamp(detuneCents / 100.0, 0.0, 1.0);   // the oscillator gets DETUNE as cents (×100)
    if (x != superSawX)
    {
        superSawX = x;
        superSawD = superSawDetune(x);
    }

    double sum = 0.0;
    for (int k = 0; k < superSawVoices; ++k)
    {
        const double readPhase = wrapPhase(phases[(size_t) k] + fbOffset);
        sum += (k == 3 ? superSawCentre : superSawSide) * (2.0 * readPhase - 1.0);

        const double freq = frequency * (1.0 + superSawOffsets[k] * superSawD);
        auto& ph = phases[(size_t) k];
        ph += (freq + fmOffset) / stepRate;
        if (ph >= 1.0)
            ph -= 1.0;
        if (ph < 0.0)
            ph += 1.0;
    }
    sum *= superSawLevel;
    const double y = superSawHighPass(sum);

    prevRaw = lastRaw;
    lastRaw = y;   // pre-gain output, feeds next sample's self-FM (unrounded)
    return static_cast<float>(applyRound(y) * amplitude);
}

void Oscillator::hardSync(double alpha, double offset)
{
    updateDetune();
    const bool superSaw = waveform == WaveformType::SuperSaw;
    for (int i = 0; i < maxUnison; ++i)
    {
        const double mul = superSaw ? 1.0 + superSawOffsets[i] * superSawD
                                    : i < unisonCount ? detuneMul[(size_t) i] : 1.0;   // an unused voice: ready if VOICES rises
        const double p = offset + alpha * frequency * mul / stepRate;
        phases[(size_t) i] = p - std::floor(p);   // a step can be longer than a cycle
    }
}

// ROUND (Story 21.11): one-pole low-pass y += g·(x − y) at fc = roundCutoffRatio(ROUND) · f0, clamped
// to 0.45·fs - the cutoff moves with the pitch, so one ROUND value gives the same harmonic slope on
// every key. The output is scaled by 1 / |H(f0)| (the digital filter's own response at the
// fundamental), so H1 keeps its level and only the harmonics above it soften. On a saw the one-pole
// gives the exponential, rounded corners of an analog saw. ROUND 0 returns the input untouched
// (bit-identical to the build before 21.11); the state follows the input there, so turning ROUND up
// mid-note starts without a step. Over ROUND 0..0.1 the rounded signal is faded in against the raw
// one, so ROUND -> 0 (a knob or a modulation crossing 0) approaches the raw signal continuously
// instead of jumping from a cutoff at 64·f0 to none. A sine has no corners: it is never filtered
// (ROUND is greyed there), also not with FB or FM on it.
double Oscillator::applyRound(double x)
{
    if (roundAmount <= 0.0 || waveform == WaveformType::Sine)
    {
        roundY = x;
        return x;
    }
    updateRound();
    roundY += roundG * (x - roundY);
    const double rounded = roundY * roundComp;
    const double fade = std::min(1.0, roundAmount / 0.1);
    return x + fade * (rounded - x);
}

void Oscillator::updateRound()
{
    const double f0 = std::max(frequency, 0.0);
    // Coefficients only when something moved noticeably: pitch motion (glide, bend, vibrato) and a
    // ROUND route would otherwise cost exp/cos/sqrt every sample.
    if (std::abs(roundAmount - roundForR) > 1.0e-4 || std::abs(f0 - roundForF) > 1.0e-4 * f0
        || stepRate != roundForSr)
    {
        roundForR = roundAmount; roundForF = f0; roundForSr = stepRate;
        // The clamp stays on the host rate, so ROUND sounds the same oversampled; the filter runs per step.
        const double fc = std::clamp(roundCutoffRatio(roundAmount) * f0, 1.0, 0.45 * sampleRate);
        roundG = 1.0 - std::exp(-2.0 * M_PI * fc / stepRate);
        const double p = 1.0 - roundG, w0 = 2.0 * M_PI * f0 / stepRate;
        roundComp = std::sqrt(std::max(1.0 - 2.0 * p * std::cos(w0) + p * p, 0.0)) / roundG;   // 1 / |H(f0)|
    }
}

// Fresh random start phases for the seven saws. Lock-free: one shared atomic seed stepped per call
// (golden-ratio increment), then a xorshift per saw — RT-safe on the audio thread.
namespace { std::atomic<std::uint32_t> phaseSeed { 0x2545F491u }; }

std::uint32_t Oscillator::phaseSeedForTest() { return phaseSeed.load (std::memory_order_relaxed); }

void Oscillator::randomisePhases()
{
    auto& seed = phaseSeed;
    std::uint32_t s = seed.fetch_add(0x9E3779B9u, std::memory_order_relaxed) | 1u;
    for (int k = 0; k < superSawVoices; ++k)
    {
        s ^= s << 13; s ^= s >> 17; s ^= s << 5;
        phases[(size_t) k] = (s >> 8) * (1.0 / 16777216.0);   // 24 bits → [0, 1)
    }
}
