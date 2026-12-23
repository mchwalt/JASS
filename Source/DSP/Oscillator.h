#pragma once
#include <cmath>
#include <array>
#include <algorithm>
#include <cstdint>
#include "PairDecimator.h"

enum class WaveformType { Sine, Sawtooth, Square, Triangle, SuperSaw };   // append-only (index == the WAVE choice)
enum class MixMode { RingMod, FM, Sync };   // append-only (index == the MODE choice). "Additive" (no coupling) = CROSS MOD module disabled (mixModeOn=false)

// CROSS MOD RATIO (Story 21.15): the choice index -> SRC frequency / DEST frequency. 0 = FREE (the
// SRC plays its own FREQ), 1 = 1/2, 2..9 = 1..8 (CrossModSpecs.h lists the labels in this order).
inline double mixRatioFactor(int choice) { return choice == 1 ? 0.5 : (double) (choice - 1); }
// Does RATIO set the SRC's frequency? The voice and the editor (greyed FREQ) ask the same question.
// Never in SYNC (21.16): there the SRC is the pitch, tying it to DEST would drag it along with a sweep.
inline bool mixRatioDrivesSrc(bool mixOn, MixMode mode, int src, int dest, int choice)
{
    return mixOn && mode != MixMode::Sync && src != dest && choice > 0;
}

// A phase into [0, 1): x - floor(x), without the library call for the usual case of being there already.
inline double wrapPhase(double x) { return x >= 0.0 && x < 1.0 ? x : x - std::floor(x); }

class Oscillator
{
public:
    static constexpr int maxUnison = 7;

    void setEnabled(bool on) { enabled = on; }
    void setFrequency(double freq) { frequency = freq; }
    void setAmplitude(double amp) { amplitude = amp; }
    // Into SuperSaw mid-note: fresh random phases (the unused unison phases would start coherent)
    // and a cleared high-pass. Every other transition is a plain assignment, as before.
    void setWaveform(WaveformType type)
    {
        if (type == WaveformType::SuperSaw && waveform != WaveformType::SuperSaw)
        {
            randomisePhases();
            hpIn = 0.0; hpOut = 0.0;
        }
        waveform = type;
    }
    void setSampleRate(double sr) { sampleRate = sr; stepRate = sampleRate * oversampling; }
    // CROSS MOD oversampling (Story 21.16): with factor PairOversampling::kFactor the oscillator is
    // driven by renderSteps, with 1 by nextSample (bit-identical to before). FB keeps reading one and
    // two HOST samples back in both, so it keeps its character.
    void setOversampling(int factor)
    {
        if (factor == oversampling)
            return;
        if (oversampling == 1)
        {
            stepLast.fill(lastRaw);
            stepPrev.fill(prevRaw);
            for (auto& p : phases)   // extreme FM can leave one outside [0, 1); renderSteps counts on it
                p = wrapPhase(p);
        }
        else
        {
            lastRaw = stepLast[0];
            prevRaw = stepPrev[0];
        }
        oversampling = factor;
        stepRate = sampleRate * factor;
    }
    using Steps = std::array<float, PairOversampling::kFactor>;
    // One host sample as kFactor inner steps. `timing` places them (hard sync restarts included, at
    // `restartPhase`); `fmOffsets` (Hz, one per step) or nullptr. Frequency and settings are held.
    void renderSteps(const PairOversampling::StepTiming& timing, double restartPhase, const double* fmOffsets, Steps& out);
    // Hard sync (Story 21.16): the SRC's cycle restarted alpha of a step ago (0..1) - every phase
    // starts again at `offset`, advanced by its own increment for that part of the step. Phases only:
    // FB history, ROUND and the SuperSaw's high-pass keep their state.
    void hardSync(double alpha, double offset);
    void setUnisonCount(int count) { unisonCount = std::clamp(count, 1, maxUnison); }
    void setDetuneAmount(double cents) { detuneCents = cents; }
    // Self-FM (feedback): the oscillator's own previous output offsets its phase.
    // 0 = pure waveform; rising values morph a sine toward a saw and, near the top,
    // into inharmonic/chaotic timbres. See Oscillator::nextSample.
    void setFeedback(double fb) { feedbackAmount = std::clamp(fb, 0.0, 1.0); }
    // SuperSaw MIX (Story 21.10): 0..1 → centre / side gains (Szabo's JP-8000 curves).
    void setSuperSawMix(double mix)
    {
        superSawCentre = superSawCentreGain(mix);
        superSawSide   = superSawSideGain(mix);
    }
    // ROUND (Story 21.11): 0..1 softens the oscillator's own output - a pitch-tracked one-pole
    // low-pass (cutoff roundCutoffRatio(round) x the frequency, clamped below Nyquist) with the
    // fundamental's level held. 0 = bypass, bit-identical to the sound before 21.11.
    void setRound(double r) { roundAmount = std::clamp(r, 0.0, 1.0); }
    double getRound() const { return roundAmount; }
    // fc / f0 for a ROUND value: 64 just above 0 (the top harmonics only), sqrt 2 at 1 (still a
    // saw, rounded and warm - upper harmonics about 10 dB per octave instead of 6).
    static double roundCutoffRatio(double r) { return std::exp2(0.5 + 5.5 * (1.0 - std::clamp(r, 0.0, 1.0))); }
    // Note-on. The SuperSaw starts its seven saws at fresh random phases (the JP-8000's free-running
    // oscillators); every other wave keeps starting at phase 0.
    // Reads the current wave: the voice applies its parameters before startNote calls this.
    void reset()
    {
        phases.fill(0.0);
        clearState();
        if (waveform == WaveformType::SuperSaw)
            randomisePhases();
    }
    // DUAL (Story 21.2): the note-on of an oscillator pair's second instance - every unison phase at
    // the same fixed offset (cycles), the state cleared. Deterministic: no random seed is stepped.
    // Not for the SuperSaw: its seven saws would start coherent (resetToPhasesOf there).
    void resetToPhase(double offset)
    {
        phases.fill(offset - std::floor(offset));
        clearState();
    }
    // DUAL on the SuperSaw (21.2 follow-up, 2026-12-18): instance 2 takes instance 1's seven random
    // phases, each shifted by offset - its own free-running start without stepping the shared seed.
    void copyPhasesFrom(const Oscillator& src, double offset)
    {
        for (size_t k = 0; k < phases.size(); ++k)
        {
            const double p = src.phases[k] + offset;
            phases[k] = p - std::floor(p);
        }
    }
    void resetToPhasesOf(const Oscillator& src, double offset)
    {
        copyPhasesFrom(src, offset);
        clearState();
    }
    // A pair's instance 2 following instance 1's WAVE: setWaveform without the random phases on the
    // way into the SuperSaw (the voice copies them from instance 1 instead, never stepping the seed).
    void setWaveformForPair(WaveformType type)
    {
        if (type == WaveformType::SuperSaw && waveform != WaveformType::SuperSaw)
        {
            hpIn = 0.0; hpOut = 0.0;
        }
        waveform = type;
    }
    // The SuperSaw MIX gains of another oscillator (the pair's instance 1).
    void copySuperSawMixFrom(const Oscillator& o)
    {
        superSawCentre = o.superSawCentre;
        superSawSide   = o.superSawSide;
    }
    // The SuperSaw's shared phase seed as it stands (selftest only: proves DUAL never steps it).
    static std::uint32_t phaseSeedForTest();
    // One unison / SuperSaw phase (selftest only: proves the pair's phase copy).
    double phaseForTest(int k) const { return phases[(size_t) k]; }
    // OSC wave view (Story 21.12): the wave and a note-on with the GIVEN start phases instead of
    // random ones, so a picture is the same every time and no shared random seed is stepped.
    // UI / selftest only - never called on the audio path.
    void resetForView(WaveformType type, const std::array<double, maxUnison>& startPhases)
    {
        waveform = type;
        phases = startPhases;
        clearState();
    }

    // SuperSaw curves (Szabo, 'How to Emulate the Super Saw', 2010). DETUNE x 0..1 → the scale D of
    // the seven fixed offsets (11th-order fit); MIX 0..1 → the centre saw's and each side saw's gain.
    static constexpr int superSawVoices = 7;
    static_assert(superSawVoices <= maxUnison, "the SuperSaw runs on the unison phases");
    static constexpr double superSawOffsets[superSawVoices] = {
        -0.11002313, -0.06288439, -0.01952356, 0.0, 0.01991221, 0.06216538, 0.10745242 };
    static double superSawDetune(double x)
    {
        static constexpr double c[] = {
            10028.7312891634, -50818.8652045924, 111363.4808729368, -138150.6761080548,
            106649.6679158292, -53046.9642751875, 17019.9518580080, -3425.0836591318,
            404.2703938388, -24.1878824391, 0.6717417634, 0.0030115596 };
        x = std::clamp(x, 0.0, 1.0);
        double d = 0.0;
        for (double k : c) d = d * x + k;   // Horner
        return d;
    }
    static double superSawCentreGain(double mix) { mix = std::clamp(mix, 0.0, 1.0); return -0.55366 * mix + 0.99785; }
    static double superSawSideGain(double mix)
    {
        mix = std::clamp(mix, 0.0, 1.0);
        return -0.73764 * mix * mix + 1.2841 * mix + 0.044372;
    }

    bool isEnabled() const { return enabled; }
    double getFrequency() const { return frequency; }
    double getAmplitude() const { return amplitude; }
    double getDetuneAmount() const { return detuneCents; }
    double getFeedback() const { return feedbackAmount; }
    int getUnisonCount() const { return unisonCount; }
    WaveformType getWaveform() const { return waveform; }

    float nextSample(double fmOffset = 0.0);

private:
    double generateSample(double ph) const;
    float nextSuperSaw(double fbOffset, double fmOffset);
    double superSawHighPass(double x);
    void updateLanes();
    void randomisePhases();
    double applyRound(double x);
    void updateRound();
    // The unison detune factors, recomputed only when VOICES or DETUNE changed (21.16).
    void updateDetune()
    {
        if (unisonCount == detuneForCount && detuneCents == detuneForCents)
            return;
        detuneForCount = unisonCount; detuneForCents = detuneCents;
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
            detuneMul[(size_t) i] = std::pow(2.0, detuneOffset / 1200.0);
        }
    }
    // The note-on state both resets clear (everything but the phases): FB history, the SuperSaw
    // high-pass, ROUND's low-pass. A new state member belongs here.
    void clearState()
    {
        lastRaw = 0.0; prevRaw = 0.0;
        stepLast.fill(0.0); stepPrev.fill(0.0);
        hpIn = 0.0; hpOut = 0.0;
        roundY = 0.0;
    }

    std::array<double, maxUnison> phases{};
    bool enabled = false;
    double frequency = 440.0;
    double amplitude = 0.5;
    double sampleRate = 44100.0;
    double detuneCents = 25.0;
    int unisonCount = 1;
    WaveformType waveform = WaveformType::Sine;
    double feedbackAmount = 0.0;   // Self-FM depth (0..1); 0 = off
    double lastRaw = 0.0;          // previous pre-gain output, fed back into the phase
    double prevRaw = 0.0;          // output before that — averaged with lastRaw (DX-style damping)
    // SuperSaw (Story 21.10). New members only — the other waves never read them.
    double superSawCentre = superSawCentreGain(0.75);
    double superSawSide   = superSawSideGain(0.75);
    double superSawX = -1.0;       // DETUNE x the cached D belongs to (-1 = none yet)
    double superSawD = 0.0;
    double hpIn = 0.0, hpOut = 0.0;   // one-pole high-pass at the fundamental, on the sum
    // ROUND (Story 21.11). New members only; at roundAmount == 0 nothing but roundY is touched.
    double roundAmount = 0.0;      // ROUND 0..1
    double roundY = 0.0;           // one-pole low-pass state (follows the input while bypassed)
    double roundForR = -1.0, roundForF = -1.0, roundForSr = -1.0;   // what the cached coefficients belong to
    double roundG = 1.0, roundComp = 1.0;   // y += g·(x − y); output × comp (H1 held)
    // CROSS MOD oversampling (Story 21.16).
    int    oversampling = 1;       // steps per host sample
    double stepRate = 44100.0;     // sampleRate x oversampling: what the phases advance by
    std::array<double, PairOversampling::kFactor> stepLast{}, stepPrev{};   // the raw outputs one and two host samples back
    std::array<double, maxUnison> detuneMul{};   // cached factors of updateDetune
    int    detuneForCount = 0;     // what they belong to (0 = none yet)
    double detuneForCents = 0.0;
    // Per sounding voice, for renderSteps: its phase step without FM (cycles) and its weight in the sum.
    std::array<double, maxUnison> laneInc{}, laneGain{};
    int lanes = 0;
    double lanesForFreq = -1.0, lanesForRate = 0.0, lanesForCents = 0.0, lanesForCentre = 0.0;
    int    lanesForCount = 0;
    WaveformType lanesForWave = WaveformType::Sine;
};
