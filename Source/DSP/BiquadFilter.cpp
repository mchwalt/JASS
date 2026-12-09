#include "BiquadFilter.h"

float BiquadFilter::process(float input)
{
    if (type == FilterType::Off)
        return input;

    // SLOPE 12, DRIVE 0: today's biquad, untouched (old presets bit-identical).
    // DRIVE 0 (also a route clamped to 0): the follower restarts, so DRIVE coming back starts at 1/g.
    if (drive <= 0.0)
        msIn = msOut = 0.0;

    if (! slope24 && drive <= 0.0)
        return static_cast<float>(processBiquad(input));

    const double x = drive > 0.0 ? saturate(input) : static_cast<double>(input);
    return static_cast<float>(slope24 ? processSlope24(x) : processBiquad(x));
}

double BiquadFilter::processBiquad(double input)
{
    if (type != lastType || std::abs(cutoff - lastCutoff) > 0.01 || std::abs(resonance - lastQ) > 0.001)
        calculateCoefficients();

    double output = a0 * input + a1 * x1 + a2 * x2 - b1 * y1 - b2 * y2;

    x2 = x1; x1 = input;
    y2 = y1; y1 = output;

    if (std::isnan(output) || std::isinf(output))
    {
        output = 0;
        y1 = y2 = x1 = x2 = 0;
    }

    return output;
}

void BiquadFilter::calculateCoefficients()
{
    lastType = type;
    lastCutoff = cutoff;
    lastQ = resonance;

    double w0 = 2.0 * M_PI * std::clamp(cutoff, 20.0, sampleRate * 0.45) / sampleRate;
    double alpha = std::sin(w0) / (2.0 * std::max(resonance, 0.1));
    double cosW0 = std::cos(w0);

    double normA0;

    switch (type)
    {
        case FilterType::Lowpass:
            a0 = (1.0 - cosW0) / 2.0;
            a1 = 1.0 - cosW0;
            a2 = (1.0 - cosW0) / 2.0;
            b1 = -2.0 * cosW0;
            b2 = 1.0 - alpha;
            normA0 = 1.0 + alpha;
            break;

        case FilterType::Highpass:
            a0 = (1.0 + cosW0) / 2.0;
            a1 = -(1.0 + cosW0);
            a2 = (1.0 + cosW0) / 2.0;
            b1 = -2.0 * cosW0;
            b2 = 1.0 - alpha;
            normA0 = 1.0 + alpha;
            break;

        default: return;
    }

    a0 /= normA0; a1 /= normA0; a2 /= normA0;
    b1 /= normA0; b2 /= normA0;
}

namespace
{
    // tanh for the saturators: the Pade (3,2) form, clipped at |x| = 3 where it reaches exactly 1.
    // Smooth, odd, monotonic and within ~2 % of std::tanh - about four times cheaper, which counts
    // at 16 voices x 2 channels per sample.
    inline double fastTanh(double x)
    {
        if (x >= 3.0) return 1.0;
        if (x <= -3.0) return -1.0;
        const double x2 = x * x;
        return x * (27.0 + x2) / (27.0 + 9.0 * x2);
    }
}

// --- Story 21.1: DRIVE ------------------------------------------------------------------------
// tanh(g*x) with g = 1 + 15*drive^2. The make-up follows the level: the mean squares before and
// after the saturator are smoothed (~30 ms) and their ratio scales the output back, so the RMS
// stays where it was and only the colour changes. The filter sits before the envelope in the voice,
// so the ADSR does not reach the follower; the 'Alle OSC' AMP tremolo is applied before the filter,
// though, and the follower partly evens it out (~30 ms). For a quiet signal
// the ratio is exactly 1/g from the first sample on (tanh is linear there), so no attack bump.
double BiquadFilter::saturate(double input)
{
    const double g   = 1.0 + 15.0 * drive * drive;
    const double sat = fastTanh(g * input);
    if (sampleRate != satRate) { satRate = sampleRate; satA = 1.0 - std::exp(-1.0 / (0.03 * sampleRate)); }
    const double a   = satA;
    msIn  += a * (input * input - msIn);
    msOut += a * (sat * sat - msOut);
    double makeup = 1.0 / g;
    if (msOut > 1.0e-12)
        makeup = std::clamp(std::sqrt(msIn / msOut), 1.0 / g, 1.0);
    if (! std::isfinite(msIn) || ! std::isfinite(msOut))
    {
        msIn = msOut = 0.0;
        makeup = 1.0 / g;
    }
    return sat * makeup;
}

// --- Story 21.1: SLOPE 24 ---------------------------------------------------------------------

double BiquadFilter::ladderFeedback(double q)
{
    if (! (q > 0.7071)) return 0.0;
    const double r = std::log(q / 0.7071) / std::log(10.0 / 0.7071);
    return 4.2 * std::clamp(r, 0.0, 1.0);
}

namespace
{
    // RBJ biquad coefficients (normalised) for one stage of the 24 dB high-pass cascade.
    void rbjHighpass(double w0, double q, double& c0, double& c1, double& c2, double& d1, double& d2)
    {
        const double cosW0 = std::cos(w0);
        const double alpha = std::sin(w0) / (2.0 * q);
        const double n = 1.0 + alpha;
        c0 = (1.0 + cosW0) / 2.0 / n;
        c1 = -(1.0 + cosW0) / n;
        c2 = (1.0 + cosW0) / 2.0 / n;
        d1 = -2.0 * cosW0 / n;
        d2 = (1.0 - alpha) / n;
    }

    // Soft level limit: linear below 0.8, then bends towards 0.99 - the whistle of a
    // self-oscillating ladder (and a loud resonant cascade) never reaches 0 dBFS.
    inline double softLimit(double y)
    {
        const double ay = std::abs(y);
        if (ay <= 0.8) return y;
        const double l = 0.8 + 0.19 * std::tanh((ay - 0.8) / 0.19);
        return y < 0.0 ? -l : l;
    }
}

void BiquadFilter::calculateSlope24()
{
    // LP <-> HP: the other path's frozen state must not come back as a burst at high RESO.
    if (type != last24Type)
    {
        s1 = s2 = s3 = s4 = 0.0;
        hx1 = hx2 = hy1 = hy2 = kx1 = kx2 = ky1 = ky2 = 0.0;
    }
    last24Type = type;
    last24Cutoff = cutoff;
    last24Q = resonance;
    last24Rate = sampleRate;

    const double fc = std::clamp(cutoff, 20.0, sampleRate * 0.45);
    if (type == FilterType::Lowpass)
    {
        const double g = std::tan(M_PI * fc / sampleRate);   // TPT prewarp
        ladG = g / (1.0 + g);
        ladB = 1.0 / (1.0 + g);
        ladK = ladderFeedback(resonance);
    }
    else if (type == FilterType::Highpass)
    {
        // Fourth-order Butterworth = Q 0.5412 and 1.3066; RESO lifts the second stage (at the
        // default 0.707 the pair is exactly Butterworth).
        const double w0 = 2.0 * M_PI * fc / sampleRate;
        rbjHighpass(w0, 0.5412, ha0, ha1, ha2, hb1, hb2);
        rbjHighpass(w0, std::max(resonance, 0.1) + (1.3066 - 0.7071), ka0, ka1, ka2, kb1, kb2);
    }
}

double BiquadFilter::processSlope24(double x)
{
    if (type != last24Type || sampleRate != last24Rate
        || std::abs(cutoff - last24Cutoff) > 0.01 || std::abs(resonance - last24Q) > 0.001)
        calculateSlope24();

    double out = 0.0;
    if (type == FilterType::Lowpass)
    {
        // Zavalishin TPT ladder. Each stage: v = (in - s)*G; y = v + s; s = y + v, so a stage's
        // output is G*in + B*s. The zero-delay loop is solved linearly for an estimate of the
        // fourth stage, the feedback then runs through tanh (Moog-like compression, keeps the
        // self-oscillation bounded). Bass compensation: half of k times the input is added back,
        // so a resonant 24 dB keeps some low end (DC gain (1 + k/2)/(1 + k) instead of 1/(1 + k)).
        const double G = ladG, B = ladB, k = ladK;
        const double G2 = G * G, G3 = G2 * G, G4 = G3 * G;
        const double S = G3 * B * s1 + G2 * B * s2 + G * B * s3 + B * s4;
        const double xin = x * (1.0 + 0.5 * k);
        const double uLin = (xin - k * S) / (1.0 + k * G4);
        const double y4est = G4 * uLin + S;
        const double u = xin - k * fastTanh(y4est);

        double v = (u - s1) * G;  const double y1s = v + s1; s1 = y1s + v;
        v = (y1s - s2) * G;       const double y2s = v + s2; s2 = y2s + v;
        v = (y2s - s3) * G;       const double y3s = v + s3; s3 = y3s + v;
        v = (y3s - s4) * G;       const double y4s = v + s4; s4 = y4s + v;
        out = y4s;

        if (! std::isfinite(out) || ! std::isfinite(s1) || ! std::isfinite(s2)
            || ! std::isfinite(s3) || ! std::isfinite(s4))
        {
            s1 = s2 = s3 = s4 = 0.0;
            return 0.0;
        }
    }
    else if (type == FilterType::Highpass)
    {
        const double h = ha0 * x + ha1 * hx1 + ha2 * hx2 - hb1 * hy1 - hb2 * hy2;
        hx2 = hx1; hx1 = x; hy2 = hy1; hy1 = h;
        const double o = ka0 * h + ka1 * kx1 + ka2 * kx2 - kb1 * ky1 - kb2 * ky2;
        kx2 = kx1; kx1 = h; ky2 = ky1; ky1 = o;
        out = o;

        if (! std::isfinite(out) || ! std::isfinite(h))
        {
            hx1 = hx2 = hy1 = hy2 = kx1 = kx2 = ky1 = ky2 = 0.0;
            return 0.0;
        }
    }
    return softLimit(out);
}

void BiquadFilter::reset()
{
    x1 = x2 = y1 = y2 = 0;
    s1 = s2 = s3 = s4 = 0;
    hx1 = hx2 = hy1 = hy2 = kx1 = kx2 = ky1 = ky2 = 0;
    msIn = msOut = 0;
}
