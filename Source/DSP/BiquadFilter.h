#pragma once
#include <cmath>
#include <algorithm>

enum class FilterType { Off, Lowpass, Highpass };

// The FILTER module's DSP, one per channel strip. The class keeps its historic name: SLOPE 12 is the
// RBJ biquad it always was. Story 21.1 adds:
//  - SLOPE 24: the low-pass is a ZDF/TPT 4-pole ladder (Zavalishin, four one-pole stages, feedback k
//    from RESO, tanh on the feedback, self-oscillating at the top of RESO, output soft-limited below
//    0 dBFS); the high-pass is two cascaded biquads (Butterworth split, resonance on the second).
//  - DRIVE: tanh saturation ahead of the filter (both slopes) with an automatic, level-following
//    make-up gain, so a DRIVE sweep changes the colour rather than the level.
// SLOPE 12 with DRIVE 0 takes the original biquad code unchanged (old presets bit-identical).
class BiquadFilter
{
public:
    void setType(FilterType t) { type = t; }
    void setCutoff(double c) { cutoff = c; }
    void setResonance(double q) { resonance = q; }
    void setSampleRate(double sr) { sampleRate = sr; }
    // 12 or 24 (dB/oct). Anything but 24 is 12. A change calls reset(): every filter state (biquad,
    // ladder, high-pass cascade) and the DRIVE follower start from zero.
    void setSlope(int dbPerOct)
    {
        const bool s24 = dbPerOct == 24;
        if (s24 != slope24) { slope24 = s24; reset(); }
    }
    void setDrive(double d) { drive = std::clamp(d, 0.0, 1.0); }

    FilterType getType() const { return type; }
    double getCutoff() const { return cutoff; }
    double getResonance() const { return resonance; }
    int getSlope() const { return slope24 ? 24 : 12; }
    double getDrive() const { return drive; }

    float process(float input);
    void reset();
    // Clears only the DRIVE make-up follower (a new note), never the filter state - the SLOPE 12 /
    // DRIVE 0 output stays bit-identical.
    void resetDriveFollower() { msIn = msOut = 0.0; }

    // The ladder's feedback amount for a RESO value (Q): Q <= 0.707 -> 0; log-linear up to 4.2 at
    // Q 10 (self-oscillation starts at k = 4, i.e. Q ~ 8.8). Public for the selftest.
    static double ladderFeedback(double q);

private:
    void calculateCoefficients();
    double processBiquad(double input);   // the SLOPE 12 biquad step (today's code)
    double processSlope24(double input);
    double saturate(double input);        // DRIVE stage with make-up
    void calculateSlope24();

    FilterType type = FilterType::Off;
    double cutoff = 5000.0;
    double resonance = 0.707;
    double sampleRate = 44100.0;

    double a0 = 0, a1 = 0, a2 = 0, b1 = 0, b2 = 0;
    double x1 = 0, x2 = 0, y1 = 0, y2 = 0;

    FilterType lastType = FilterType::Off;
    double lastCutoff = 0, lastQ = 0;

    // --- Story 21.1 -------------------------------------------------------------------------
    bool   slope24 = false;
    double drive   = 0.0;

    // DRIVE make-up: smoothed mean squares before / after the saturator.
    double msIn = 0.0, msOut = 0.0;
    double satA = 0.0, satRate = 0.0;   // follower coefficient, cached per sample rate

    // SLOPE 24 coefficient cache (own, so the SLOPE 12 cache above is never disturbed).
    FilterType last24Type = FilterType::Off;
    double last24Cutoff = -1.0, last24Q = -1.0, last24Rate = 0.0;

    // Ladder (low-pass): one-pole gain G = g/(1+g), its powers, feedback k, four stage states.
    double ladG = 0.0, ladB = 1.0, ladK = 0.0;
    double s1 = 0, s2 = 0, s3 = 0, s4 = 0;

    // High-pass cascade: two biquad stages, own coefficients and state.
    double ha0 = 0, ha1 = 0, ha2 = 0, hb1 = 0, hb2 = 0;
    double ka0 = 0, ka1 = 0, ka2 = 0, kb1 = 0, kb2 = 0;
    double hx1 = 0, hx2 = 0, hy1 = 0, hy2 = 0;
    double kx1 = 0, kx2 = 0, ky1 = 0, ky2 = 0;
};
