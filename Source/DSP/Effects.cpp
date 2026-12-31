#include "Effects.h"

// --- Distortion ---

static double distortionFoldback(double x)
{
    // Fold the signal back into [-1,1]. The old iterative `while (x>1||x<-1)` had no cap: a ±Inf
    // input looped forever and a very large finite input was O(n). This is the same triangle fold
    // in closed form (period 4), so it is O(1) and hang-proof; non-finite input maps to silence.
    if (! std::isfinite(x)) return 0.0;
    double y = std::fmod(x - 1.0, 4.0);
    if (y < 0.0) y += 4.0;              // y in [0,4)
    return std::fabs(y - 2.0) - 1.0;   // triangle wave in [-1,1]
}

float DistortionEffect::process(float input)
{
    if (type == DistortionType::Off) return input;

    double gain = 1.0 + drive * 19.0; // 1x to 20x
    double driven = input * gain;

    double distorted;
    switch (type)
    {
        case DistortionType::SoftClip: distorted = std::tanh(driven); break;
        case DistortionType::HardClip: distorted = std::clamp(driven, -1.0, 1.0); break;
        case DistortionType::Foldback: distorted = distortionFoldback(driven); break;
        default:                       distorted = driven; break;
    }

    // Clamp only the WET path; do NOT clamp the crossfade output, or the DRY signal (input) gets
    // hard-clipped whenever |input|>1 — audible at mix<1 (esp. mix==0). The voice applies the final
    // ±1 clamp after the whole chain (matches Delay/Chorus/Reverb, which never clamp their mix).
    const double wet = std::clamp(distorted, -1.0, 1.0);
    return static_cast<float>(input * (1.0 - mix) + wet * mix);
}

// --- Wavefolder ---

float WavefolderEffect::process(float input)
{
    if (!enabled) return input;

    constexpr double PI = 3.14159265358979323846;

    double g = 1.0 + drive * 7.0;  // 1x..8x fold gain — more gain = more folds
    // Asymmetric gain per half-cycle adds even harmonics while keeping f(0)=0
    // (so no DC offset is introduced).
    double asym = (input >= 0.0f) ? (1.0 + symmetry) : (1.0 - symmetry);
    double folded = std::sin(static_cast<double>(input) * g * asym * PI * 0.5);   // already in [-1,1]

    // Clamp only the wet path (folded is bounded); leave the dry (input) unclipped — the voice
    // applies the final ±1 clamp for the whole chain.
    return static_cast<float>(input * (1.0 - mix) + folded * mix);
}

// --- Bitcrusher ---

float BitcrusherEffect::process(float input)
{
    if (!enabled) return input;

    // Sample-rate reduction: hold one value for 'rate' samples (sample & hold).
    int hold = std::max(1, (int) rate);
    if (counter == 0)
        held = input;
    counter = (counter + 1) % hold;
    double s = held;

    // Bit-depth reduction: quantise to 2^bits steps across the -1..1 range.
    double levels = std::pow(2.0, std::clamp(bits, 1.0, 16.0));
    double step = 2.0 / levels;
    s = step * std::floor(s / step + 0.5);

    // Clamp only the wet path; leave the dry unclipped (the voice applies the final ±1 clamp).
    const double wet = std::clamp(s, -1.0, 1.0);
    return static_cast<float>(input * (1.0 - mix) + wet * mix);
}

// --- Delay ---

void DelayEffect::prepare(double sampleRate)
{
    sr = sampleRate;
    // 6.5 s covers the longest tempo-synced division (1/1 down to 40 BPM = 6.0 s) plus the
    // 2 s free-knob range; process() clamps the read offset to the buffer, so it never overruns.
    buffer.assign(static_cast<int>(6.5 * sr), 0.0f);
    writePos = 0;
}

float DelayEffect::process(float input)
{
    if (!enabled || buffer.empty()) return input;

    int bufSize = static_cast<int>(buffer.size());
    // Clamp in DOUBLE before the int cast: at a degenerate/near-zero host tempo `time*sr` can exceed
    // INT_MAX, and casting an out-of-range double to int is undefined behaviour.
    int delaySamples = static_cast<int>(std::clamp(time * sr, 1.0, static_cast<double>(bufSize - 1)));
    int readPos = (writePos - delaySamples + bufSize) % bufSize;

    float delayed = buffer[readPos];
    buffer[writePos] = input + delayed * static_cast<float>(feedback);
    writePos = (writePos + 1) % bufSize;

    return input * (1.0f - static_cast<float>(mix)) + delayed * static_cast<float>(mix);
}

void DelayEffect::reset()
{
    std::fill(buffer.begin(), buffer.end(), 0.0f);
    writePos = 0;
}

// --- Phaser / Flanger ---

void PhaserEffect::prepare(double sampleRate)
{
    sr = sampleRate;
    buffer.assign(static_cast<int>(0.02 * sr), 0.0f);   // up to 20 ms for the flanger delay line
    reset();
}

float PhaserEffect::process(float input)
{
    if (!enabled) return input;

    // Shared bipolar LFO, mapped to 0..1.
    const double lfo = std::sin(2.0 * M_PI * lfoPhase);
    lfoPhase += rate / sr;
    if (lfoPhase >= 1.0) lfoPhase -= 1.0;
    const double mod = lfo * 0.5 + 0.5;   // 0..1

    if (type == PhaserType::Phaser)
    {
        // Sweep the all-pass corner frequency (logarithmically) over the depth range;
        // deeper depth = wider sweep. fb feeds the chain output back into its input.
        const double fc  = 200.0 * std::pow(2.0, mod * (1.0 + depth * 4.0));   // ~200 Hz .. a few kHz
        const double t   = std::tan(M_PI * std::clamp(fc, 20.0, sr * 0.45) / sr);
        const double g   = (t - 1.0) / (t + 1.0);                              // first-order all-pass coeff (-1..1)

        float x = input + static_cast<float>(feedback) * lastPhaser;
        for (int s = 0; s < kStages; ++s)
        {
            const float y = static_cast<float>(-g) * x + apState[s];
            apState[s]    = x + static_cast<float>(g) * y;
            x = y;
        }
        lastPhaser = x;
        return input * (1.0f - static_cast<float>(mix)) + x * static_cast<float>(mix);
    }

    // Flanger: short swept delay (1..7 ms) with feedback → moving comb filter.
    if (buffer.empty()) return input;
    const int bufSize = static_cast<int>(buffer.size());

    const double delaySec     = 0.001 + depth * 0.006 * mod;   // 1 ms .. up to 7 ms
    const double delaySamples = delaySec * sr;
    const int    r1   = (static_cast<int>(writePos - delaySamples) % bufSize + bufSize) % bufSize;
    const int    r2   = (r1 + 1) % bufSize;
    const double frac = delaySamples - std::floor(delaySamples);
    const float  delayed = static_cast<float>(buffer[r1] * (1.0 - frac) + buffer[r2] * frac);

    buffer[writePos] = input + static_cast<float>(feedback) * delayed;
    writePos = (writePos + 1) % bufSize;
    lastFlanger = delayed;
    return input * (1.0f - static_cast<float>(mix)) + delayed * static_cast<float>(mix);
}

void PhaserEffect::reset()
{
    std::fill(buffer.begin(), buffer.end(), 0.0f);
    for (auto& s : apState) s = 0.0f;
    writePos = 0;
    lfoPhase = 0.0;
    lastPhaser = 0.0f;
    lastFlanger = 0.0f;
}

// --- Formant / vowel filter ---

void FormantFilter::BandPass::set(double freq, double q, double sr)
{
    // RBJ band-pass (constant 0 dB peak gain).
    const double w0    = 2.0 * M_PI * std::clamp(freq, 20.0, sr * 0.45) / sr;
    const double cw    = std::cos(w0);
    const double alpha = std::sin(w0) / (2.0 * std::max(0.5, q));
    const double a0    = 1.0 + alpha;
    b0 =  alpha / a0;
    b1 =  0.0;
    b2 = -alpha / a0;
    a1 = (-2.0 * cw) / a0;
    a2 = (1.0 - alpha) / a0;
}

float FormantFilter::BandPass::process(float x)
{
    // Transposed Direct Form II.
    const double y = b0 * x + z1;
    z1 = b1 * x - a1 * y + z2;
    z2 = b2 * x - a2 * y;
    return static_cast<float>(y);
}

void FormantFilter::prepare(double sampleRate)
{
    sr = sampleRate;
    reset();
    lastVowel = lastReso = -1.0;   // force a coefficient recompute on the first process()
}

void FormantFilter::updateCoeffs()
{
    // Vowel formant centre frequencies (Hz): F1, F2, F3 for A, E, I, O, U.
    static const double F[5][3] = {
        { 800.0, 1150.0, 2900.0 },  // A
        { 400.0, 1600.0, 2700.0 },  // E
        { 350.0, 1700.0, 2700.0 },  // I
        { 450.0,  800.0, 2830.0 },  // O
        { 325.0,  700.0, 2530.0 },  // U
    };
    const double pos = std::clamp(vowel, 0.0, 1.0) * 4.0;   // 0..4 across the five vowels
    const int    i0  = std::min(3, (int) pos);
    const int    i1  = i0 + 1;
    const double fr  = pos - i0;
    const double q   = 2.0 + std::clamp(resonance, 0.0, 1.0) * 18.0;   // Q 2..20
    for (int b = 0; b < 3; ++b)
        bands[b].set(F[i0][b] * (1.0 - fr) + F[i1][b] * fr, q, sr);
}

float FormantFilter::process(float input)
{
    if (!enabled) return input;
    if (vowel != lastVowel || resonance != lastReso)
    {
        updateCoeffs();
        lastVowel = vowel;
        lastReso  = resonance;
    }
    // F1 loudest, F2/F3 progressively quieter (rough formant amplitudes).
    const float wet = bands[0].process(input) * 1.0f
                    + bands[1].process(input) * 0.6f
                    + bands[2].process(input) * 0.35f;
    return input * (1.0f - static_cast<float>(mix)) + wet * static_cast<float>(mix);
}

void FormantFilter::reset()
{
    for (auto& b : bands) b.reset();
}

// --- Chorus ---

void ChorusEffect::prepare(double sampleRate)
{
    sr = sampleRate;
    buffer.assign(static_cast<int>(0.05 * sr), 0.0f);
    writePos = 0;
    lfoPhase = 0.0;
    ensPhase = 0.0;
    depthSmooth = -1.0;
    snap = true;
}

float ChorusEffect::process(float input)
{
    if (!enabled || buffer.empty())
    {
        // Off: the ensemble's clock still runs, so a CHORUS switched on under held notes finds every
        // voice where the layer is - and its line empty, not with the sound from before it went off.
        ensPhase += rate * kEnsembleRate / sr;
        if (ensPhase >= 1.0) ensPhase -= 1.0;
        wasOff = true;
        return input;
    }
    if (wasOff)
    {
        std::fill(buffer.begin(), buffer.end(), 0.0f);
        snap = true;
        wasOff = false;
    }

    int bufSize = static_cast<int>(buffer.size());
    buffer[writePos] = input;

    const double target = type == ChorusType::Ensemble ? 1.0 : 0.0;
    if (snap) typeFade = target;
    else if (typeFade != target)                       // TYPE switched under a note: 10 ms, no click
    {
        const double step = 1.0 / (0.010 * sr);
        typeFade = target > typeFade ? std::min(target, typeFade + step) : std::max(target, typeFade - step);
    }

    // The ensemble's clock runs under either type, so a voice switched to Ensemble mid-note is
    // where the layer's other voices are.
    ensPhaseNow = ensPhase;
    ensPhase += rate * kEnsembleRate / sr;
    if (ensPhase >= 1.0) ensPhase -= 1.0;

    float out;
    if (typeFade <= 0.0)      { out = chorusOut(input, bufSize); ensFresh = true; }
    else if (typeFade >= 1.0) out = ensembleOut(input, bufSize);
    else
    {
        const float a = chorusOut(input, bufSize), b = ensembleOut(input, bufSize);
        out = a + (b - a) * static_cast<float>(typeFade);
    }
    snap = false;
    writePos = (writePos + 1) % bufSize;
    return out;
}

// The Chorus type. These lines are the effect as it was before Story 21.18, kept verbatim: the
// two interpolation weights are the wrong way round (readPos1 is the OLDER sample and gets
// 1 - frac), which makes the delay step by a sample at every integer crossing - mending it would
// change every preset with CHORUS on (deferred-work).
float ChorusEffect::chorusOut(float input, int bufSize)
{
    double lfo = std::sin(2.0 * M_PI * lfoPhase);
    lfoPhase += rate / sr;
    if (lfoPhase >= 1.0) lfoPhase -= 1.0;

    double delaySec = depth * (1.0 + lfo) * 0.5 + 0.001;
    double delaySamples = delaySec * sr;

    int readPos1 = static_cast<int>(writePos - delaySamples + bufSize * 2) % bufSize;
    int readPos2 = (readPos1 + 1) % bufSize;
    double frac = delaySamples - static_cast<int>(delaySamples);

    float delayed = static_cast<float>(buffer[readPos1] * (1.0 - frac) + buffer[readPos2] * frac);

    return input * (1.0f - static_cast<float>(mix)) + delayed * static_cast<float>(mix);
}

float ChorusEffect::ensembleOut(float input, int bufSize)
{
    // DEPTH's detent is 1 ms - a jump of 0.2 ms per line; a few ms of smoothing take it out.
    const bool fresh = snap || ensFresh;   // the first sample of the Ensemble: no glide from stale values
    ensFresh = false;
    if (fresh || depthSmooth < 0.0) depthSmooth = depth;
    else depthSmooth += (depth - depthSmooth) * (1.0 - std::exp(-1.0 / (0.005 * sr)));

    // Which lines this channel plays; a change of the channel count under a note glides.
    const double want[3] = { channels >= 2 ? (channel == 0 ? 0.5 : 0.0) : 1.0 / 3.0,
                             channels >= 2 ? 0.5                        : 1.0 / 3.0,
                             channels >= 2 ? (channel == 0 ? 0.0 : 0.5) : 1.0 / 3.0 };
    const double glide = 1.0 - std::exp(-1.0 / (0.010 * sr));
    for (int k = 0; k < 3; ++k)
        lineGain[k] = fresh ? want[k] : lineGain[k] + (want[k] - lineGain[k]) * glide;

    // Two sines and two cosines; the three lines are rotations by a third of a cycle. The fast
    // LFO's angle is the slow one's times ten, so modulating RATE cannot unlock the pair.
    const double slowAngle = 2.0 * M_PI * ensPhaseNow, fastAngle = slowAngle * kEnsembleFast;
    const double ss = std::sin(slowAngle), sc = std::cos(slowAngle);
    const double fs = std::sin(fastAngle), fc = std::cos(fastAngle);

    static const double rotCos[3] = { 1.0, -0.5, -0.5 };
    static const double rotSin[3] = { 0.0, 0.86602540378443865, -0.86602540378443865 };
    const double slowDepth = depthSmooth * kEnsembleDepth, fastDepth = slowDepth * kEnsembleFastDepth;

    double wet = 0.0;
    for (int k = 0; k < 3; ++k)
    {
        if (lineGain[k] < 1.0e-9) continue;
        const double slow = ss * rotCos[k] + sc * rotSin[k];   // sin (slowAngle + k * 120 deg)
        const double fast = fs * rotCos[k] + fc * rotSin[k];
        const double d = (kEnsembleBase + slowDepth * slow + fastDepth * fast) * sr;   // 0.4 .. 9.6 ms at DEPTH's top
        const int whole = static_cast<int>(d);
        const double frac = d - whole;
        const int newer = (writePos - whole + bufSize * 2) % bufSize;
        const int older = (newer - 1 + bufSize) % bufSize;
        wet += lineGain[k] * (buffer[newer] * (1.0 - frac) + buffer[older] * frac);
    }
    return input * (1.0f - static_cast<float>(mix)) + static_cast<float>(wet) * static_cast<float>(mix);
}

void ChorusEffect::noteStart(double layerPhase)
{
    ensPhase = layerPhase - std::floor(layerPhase);
    snap = true;
    if (type == ChorusType::Ensemble)
        std::fill(buffer.begin(), buffer.end(), 0.0f);
}

void ChorusEffect::joinFrom(const ChorusEffect& running)
{
    ensPhase = running.ensPhase;
    depthSmooth = running.depthSmooth;
    typeFade = running.typeFade;
    snap = true;
    std::fill(buffer.begin(), buffer.end(), 0.0f);
}

void ChorusEffect::reset()
{
    std::fill(buffer.begin(), buffer.end(), 0.0f);
    writePos = 0;
    lfoPhase = 0.0;
    ensPhase = 0.0;
    depthSmooth = -1.0;
    snap = true;
}

// --- Reverb ---

float ReverbEffect::CombFilter::process(float input, float fb, float damp)
{
    if (buffer.empty()) return 0.0f;   // degenerate size guard (never index an empty buffer)
    float output = buffer[pos];
    filterStore = output * (1.0f - damp) + filterStore * damp;
    buffer[pos] = input + filterStore * fb;
    pos = (pos + 1) % static_cast<int>(buffer.size());
    return output;
}

float ReverbEffect::AllpassFilter::process(float input)
{
    if (buffer.empty()) return input;   // degenerate size guard
    float delayed = buffer[pos];
    float output = -input + delayed;
    buffer[pos] = input + delayed * 0.5f;
    pos = (pos + 1) % static_cast<int>(buffer.size());
    return output;
}

void ReverbEffect::prepare(double sampleRate)
{
    double scale = sampleRate / 44100.0;
    // std::max(1,…): a degenerate sample rate must never produce a zero-length delay line.
    combs[0].init(std::max(1, static_cast<int>(1116 * scale)));
    combs[1].init(std::max(1, static_cast<int>(1188 * scale)));
    combs[2].init(std::max(1, static_cast<int>(1277 * scale)));
    combs[3].init(std::max(1, static_cast<int>(1356 * scale)));
    allpasses[0].init(std::max(1, static_cast<int>(556 * scale)));
    allpasses[1].init(std::max(1, static_cast<int>(441 * scale)));
    initialized = true;
}

float ReverbEffect::process(float input)
{
    if (!enabled || !initialized) return input;

    float fb = static_cast<float>(roomSize * 0.9 + 0.1);
    float damp = static_cast<float>(damping);

    float combOut = 0.0f;
    for (auto& comb : combs)
        combOut += comb.process(input, fb, damp);
    combOut *= 0.25f;

    float output = combOut;
    for (auto& ap : allpasses)
        output = ap.process(output);

    return input * (1.0f - static_cast<float>(mix)) + output * static_cast<float>(mix);
}

void ReverbEffect::reset()
{
    // Clear the tail WITHOUT tearing down the filters: setting initialized=false here left the reverb
    // permanently bypassed (process() returns dry until prepare() runs again). Keep the prepared
    // buffers, just zero their state.
    for (auto& c : combs)     c.clear();
    for (auto& a : allpasses) a.clear();
}
