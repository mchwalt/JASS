#pragma once
#include <JuceHeader.h>
#include <array>
#include <cstdint>
#include "../DSP/Oscillator.h"
#include "../DSP/AdsrEnvelope.h"
#include "../DSP/PitchEnvelope.h"
#include "../DSP/BiquadFilter.h"
#include "../DSP/Effects.h"
#include "../DSP/LFO.h"
#include "../DSP/NoiseGenerator.h"
#include "../DSP/KarplusStrong.h"
#include "../DSP/WavetableOscillator.h"
#include "../DSP/SamplePlayer.h"   // Story 12.1: SAMPLER generator
#include "../DSP/GrainEngine.h"    // Story 17.1: GRAIN generator (cloud on the sampler's zone)
#include "../DSP/ModMatrix.h"
#include "../DSP/ChannelStrip.h"   // Epic 10: ChannelStrip, kMaxOutChannels, OutputMode, positionToGains
#include "../DSP/BinauralPanner.h" // Epic 10 (10.3): parametric binaural per-generator renderer
#include "../DSP/HrtfPanner.h"     // Epic 10 (10.3): HRIR "Kunstkopf" per-generator renderer
#include "SynthSound.h"

// Poly-glide (portamento): the processor computes, per block, the transpose ratio each
// newly-started note should glide FROM (pitch-sorted assignment against the previous
// chord). Voices read it in startNote via a shared pointer. startRatio[note] < 0 => that
// note starts instantly (no predecessor / glide off).
struct GlideInfo
{
    bool   enabled = false;
    double timeSec = 0.0;
    std::array<float, 128> startRatio;   // transpose ratio to glide from; < 0 = instant
    GlideInfo() { startRatio.fill(-1.0f); }
};

class PatchEngine;   // 21.4: refreshes a stale voice at note-on (PatchEngine.h includes this file)

class SynthVoice : public juce::SynthesiserVoice
{
public:
    bool canPlaySound(juce::SynthesiserSound* sound) override;
    void startNote(int midiNoteNumber, float velocity, juce::SynthesiserSound*, int) override;
    void stopNote(float velocity, bool allowTailOff) override;
    void pitchWheelMoved(int) override {}
    void controllerMoved(int, int) override {}
    void prepareToPlay(double sampleRate, int samplesPerBlock);
    void renderNextBlock(juce::AudioBuffer<float>&, int startSample, int numSamples) override;

    Oscillator* getOscillators() { return oscillators; }
    AdsrEnvelope& getEnvelope() { return envelope; }
    BiquadFilter& getFilter() { return filter; }
    DistortionEffect& getDistortion() { return distortion; }
    WavefolderEffect& getWavefolder() { return wavefolder; }
    BitcrusherEffect& getBitcrusher() { return bitcrusher; }
    PhaserEffect& getPhaser() { return phaser; }
    DelayEffect& getDelay() { return delay; }
    ChorusEffect& getChorus() { return chorus; }
    ReverbEffect& getReverb() { return reverb; }
    FormantFilter& getFormant() { return formant; }
    LFO* getLFOs() { return lfos; }
    NoiseGenerator& getNoise() { return noise; }
    KarplusStrong& getKarplus() { return karplus; }
    MixMode& getMixMode() { return mixMode; }
    WavetableOscillator& getWavetable() { return wavetable; }
    SamplePlayer& getSampler() { return sampler; }   // Story 12.1
    GrainEngine&  getGrain()   { return grain; }     // Story 17.1

    // ── Story 12.7: choke groups act ACROSS voices ───────────────────────────────────────────
    // A voice knows only its own note (that is what keeps it RT-safe and simple, Story 11.1), so a
    // closed hi-hat cannot reach the open one without help. The narrowest help that works: the
    // processor hands every voice the same flat roster of its siblings — no synthesiser, no casts,
    // no ownership. Set once after the voices are built; nullptr means "no siblings", which is
    // simply the pre-12.7 behaviour.
    void setVoicePeers (const std::vector<SynthVoice*>* peers) noexcept { voicePeers = peers; }
    // Silence this voice's sampler if it is sounding a zone that belongs to `group`. Called by a
    // SIBLING from its startNote, so it runs on the audio thread: no allocation, no lock.
    void chokeSamplerInGroup (int group) noexcept
    {
        if (const auto* z = sampler.currentZone(); z != nullptr && group != 0 && z->group == group)
            sampler.chokeOff();
    }
    Oscillator& getSubOsc() { return subOsc; }
    int& getSubOctaveRef() { return subOctave; }
    double& getFilterKeytrackRef() { return filterKeytrack; }   // 0..1, applied to baseCutoff with the note
    bool& getAdsrOnRef() { return adsrOn; }
    bool& getMixModeOnRef() { return mixModeOn; }
    int& getMixSrcARef() { return mixSrcA; }   // Epic 5: RingMod/FM operands
    int& getMixSrcBRef() { return mixSrcB; }
    int& getMixRatioRef() { return mixRatio; }   // 21.15
    bool& getMixOversampleRef() { return mixOversample; }   // 21.16
    PitchEnvelope& getPitchEnv() { return pitchEnv; }
    double& getPitchEnvAmountRef() { return pitchEnvAmount; }
    bool& getPitchEnvOnRef() { return pitchEnvOn; }
    // Modulation matrix (Story 8.1): the processor fills these per block from the params.
    ModSlot* getModSlots() { return modSlots; }
    bool& getModMatrixOnRef() { return modMatrixOn; }
    // CHAOS (LFO expansion): block-rate snapshot of the ONE global Lorenz attractor — the
    // processor advances it and hands every voice the same X/Y pair (correlated by design).
    // Not reset on note-on: the source free-runs. Block-constant per sample is fine for a
    // slow chaotic source (~94 Hz update at 512-sample blocks).
    void setChaosValues (float x, float y) noexcept { chaosSrc[0] = x; chaosSrc[1] = y; }

    // GLOBAL LFO (Story 20.1): when LFO i is GLOBAL, the processor's single instance owns the phase
    // (never retriggered by a key) and hands every voice the same block-rate value — the CHAOS rule
    // applied to an LFO. The voice's own LFO of that index is then not consulted.
    void setGlobalLfo (int i, bool on, float v) noexcept
    {
        globalLfo[i] = on;
        globalLfoPrev[i] = globalLfoVal[i];   // the voice ramps prev → v across the block (no block-rate steps)
        globalLfoVal[i]  = v;
    }

    // Pitch bend (Story 22.2): the engine pushes its layer's bend in semitones (strip position ×
    // the layer's BEND range) once per block. The voice ramps there (no block-rate stepping) and
    // applies it as one more pitch factor beside the pitch envelope — never through
    // transposeRatio, which SLIDE and the filter keytracking read. A voice playing one of the
    // unbent channels (the drone, the step previews) ignores it; which it is, is decided at note-on.
    void setBend (double semitones) noexcept
    {
        bendTarget = semitones;
        if (bendable)
            bendSemis.setTargetValue (semitones);
    }
    void setUnbentChannels (std::uint32_t mask) noexcept { unbentChannels = mask; }   // bit n = MIDI channel n

    // Mod wheel (Story 22.2): CC 1 as a matrix source, 0..1, global like Chaos. Smoothed by TIME
    // (the bend's ramp), not across a render call: the synthesiser renders a voice once per
    // stretch between MIDI events, and the wheel's own CCs are such events — a per-call ramp
    // snapped back at each of them, exactly while the wheel moved (review 2026-11-28).
    void setModWheel (float v) noexcept
    {
        modWheelTarget = v;
        modWheel.setTargetValue (v);
    }

    // ACCENT depth (15.2), pushed per block by the processor from STEP SEQ's knob: how much a
    // note's velocity above/below the sequencer's plain 100 moves the note's gain and cutoff.
    // 0 = velocity changes nothing — the pre-15.2 behaviour and the sound of every old preset.
    void setAccentDepth (float d) noexcept { accentDepth = d; }

    // Spatialization (Epic 10): the processor writes the output mode + the per-generator pans each
    // block (applyToVoice); the voice turns them into per-channel gains at the top of renderNextBlock.
    int& getOutputModeRef() { return outputMode; }
    float* getGeneratorPan() { return generatorPan; }   // [kNumPanGenerators], indexed by PanGen
    std::array<ChannelStrip, kMaxOutChannels>& getStrips() { return strips; }   // applyToVoice configures all

    // OSC DUAL (Story 21.2): the pair's detune (cents 0..50) and width (0..1) of oscillator o,
    // pushed per block by the engine. The voice configures its second instances itself.
    void setDual (int o, double cents, double width) noexcept
    {
        dualBaseCents[o] = cents;
        dualBaseWidth[o] = width;
    }

    // Re-pluck the Karplus string at the voice's current (transposed) pitch.
    void pluckKarplus();

    // When false, startNote does NOT pluck the string (used so the HOLD
    // drone doesn't auto-pluck STRING — it's played via the keyboard).
    void setPluckEnabled(bool b) { pluckEnabled = b; }

    // Poly-glide: shared read-only info filled by the processor each block (see GlideInfo).
    void setGlideInfo(const GlideInfo* g) { glideInfo = g; }

    // Idle-voice skip (Story 21.4): the engine pushes the block's parameters only into voices that
    // play a note. A skipped voice is marked stale and, when a note starts on it inside the block,
    // pulls the push first (startNote → PatchEngine::refreshVoice) — so it starts with exactly
    // what a push every block would have left behind.
    // Story 22.24 - the sustain pedal. `releasing`: a tail-off stopNote started this voice's release
    // (cleared by startNote and the hard stop). While `skipTailStop` is set a tail-off stopNote does
    // nothing: PedalSynth sets it around the pedal lift on the voices already releasing, so the lift
    // never restarts a running release (no double release). Audio thread.
    bool isReleasing() const noexcept           { return releasing; }
    void setSkipTailStop (bool skip) noexcept   { skipTailStop = skip; }
    void setEngine(PatchEngine* e) noexcept { engine = e; }
    void markParamsStale() noexcept         { paramsStale = true; }
    void clearParamsStale() noexcept        { paramsStale = false; }

    // 15.7 (STEP SEQ TIE/SLIDE): retune the sounding note WITHOUT retriggering — the 303's
    // slide. The pitch target moves by `semitones`; seconds > 0 glides there through the same
    // smoothed ratio the GLIDE module uses, ~0 steps instantly (a tie taking over a new pitch).
    // The envelope is untouched: no new attack, which is the whole point.
    void slideTo(double semitones, double seconds)
    {
        transposeRatio *= std::pow(2.0, semitones / 12.0);
        if (seconds > 0.001)
        {
            const double now = glideRatio.getCurrentValue();
            glideRatio.reset(currentSampleRate, seconds);
            glideRatio.setCurrentAndTargetValue(now);
            glideRatio.setTargetValue(transposeRatio);
        }
        else
        {
            glideRatio.reset(currentSampleRate, 0.0);
            glideRatio.setCurrentAndTargetValue(transposeRatio);
        }
    }

private:
    Oscillator oscillators[3];
    // OSC DUAL (Story 21.2). dual[i] is oscillator i's second instance, configured (mirrored from
    // oscillators[i]) and reset only while its pair runs (on the SuperSaw with instance 1's phases,
    // shifted - it never steps the shared seed). pairOn is
    // whether the pair should sound (pairWanted); pairFade ramps it in / out over kPairFadeSeconds
    // when that changes during a held note (at note-on it is set to its end state).
    Oscillator dual[3];
    double dualBaseCents[3] {};   // DUAL knob, cents
    double dualBaseWidth[3] {};   // WIDTH knob, 0..1
    bool   pairOn[3] {};
    float  pairFade[3] {};
    double pairHoldCents[3] {};   // DUAL while the pair last ran: a fade-out keeps it, so only the fade moves x
    static constexpr double kPairFadeSeconds = 0.010;
    static constexpr double kPairStartPhase  = 0.25;   // instance 2's fixed start offset, cycles
    bool dualRouted (int i) const noexcept;   // a live MOD MATRIX routing to OSC i > DUAL or Alle OSC > DUAL
    bool pairWanted (int i) const noexcept;   // the one rule: does oscillator i's pair run?
    void startPair (int i) noexcept;          // reset instance 2 and its panners
    void resetPairPhases (int i) noexcept;    // instance 2's start phases (SuperSaw: instance 1's, shifted)
    void mirrorDual (int i) noexcept;         // instance 1's settings onto instance 2
    Oscillator subOsc;            // sub-oscillator: tracks OSC1 pitch, octave(s) down
    AdsrEnvelope envelope;
    PitchEnvelope pitchEnv;   // one-shot pitch sweep (kicks/lasers/zaps)
    // Effect chain instanced per output channel (Epic 10). The old individual FX members are now
    // reference ALIASES onto strip 0, so all existing render/applyToVoice code (which uses `filter`,
    // `delay`, … directly) keeps working unchanged and operates on channel 0 — byte-identical while
    // only strip 0 is active (Mono / Pseudo-Stereo). Stereo-Pan iterates strips[0..nCh) directly.
    std::array<ChannelStrip, kMaxOutChannels> strips;
    BiquadFilter&     filter     = strips[0].filter;
    DistortionEffect& distortion = strips[0].distortion;
    WavefolderEffect& wavefolder = strips[0].wavefolder;
    BitcrusherEffect& bitcrusher = strips[0].bitcrusher;
    PhaserEffect&     phaser     = strips[0].phaser;
    DelayEffect&      delay      = strips[0].delay;
    ChorusEffect&     chorus     = strips[0].chorus;
    ReverbEffect&     reverb     = strips[0].reverb;
    FormantFilter&    formant    = strips[0].formant;   // vowel filter, applied right after the main filter
    CombFilter&       comb       = strips[0].comb;      // 21.17: tuned comb, applied right before the main filter
    CombTuning combTuning;            // this sample's delay, shared by the strips
    double     combTuneNow = 0.0;     // the TUNE knob, smoothed: a stepped delay would click
    double     combTuneCoeff = 1.0;
    int        combChannels = 1;      // strips that ran last block (a strip joining mid-note starts empty)
    // VOCODER (21.19): the strips' banks hold the carrier's memory. It is cleared when they did not
    // run in the block before (a stale ring would speak), when BANDS changed (other filters) and
    // for a strip that joins mid-note.
    bool       vocoderRan = false;
    int        vocoderChoice = -1;
    int        vocoderChannels = 1;
    LFO lfos[kNumLFOs];   // indexed LFOs (each: own module + target + a matrix source)
    NoiseGenerator noise;
    KarplusStrong karplus;
    WavetableOscillator wavetable;
    SamplePlayer sampler;   // Story 12.1: recordings as a generator (stereo via PanSamplerL/R)
    GrainEngine  grain;     // Story 17.1: granular cloud on the sampler's zone (PanGrainL/R)
    double grainZoneFactor = 1.0;   // f(C4)/f(zone root) · tune, captured at note-on; × glided ratio per sample
    static constexpr double kC4Hz = 261.6255653005986;   // MIDI 60 — transposeRatio is f(note)/f(C4)
    const std::vector<SynthVoice*>* voicePeers = nullptr;   // 12.7 (see setVoicePeers)

    MixMode mixMode = MixMode::RingMod;   // only meaningful when mixModeOn; off => additive
    bool adsrOn = true;      // false => envelope bypassed (constant gain) — Story 2.4
    bool mixModeOn = false;  // false => oscillators summed additively (the "Additive" default)
    int mixSrcA = 0;         // Epic 5: RingMod/FM operand A = SRC (0..2 => OSC 1/2/3, 3 => WAVETABLE, 21.14); default OSC1
    int mixSrcB = 1;         // operand B; default OSC2 (== prior fixed OSC1<->OSC2 coupling)
    int mixRatio = 0;        // 21.15: 0 = FREE, else SRC = DEST x mixRatioFactor(mixRatio)
    double syncClock = 0.0;  // 21.16: SYNC's reset clock, cycles of the SRC's undetuned pitch since note-on
    // 21.16: the CROSS MOD pair at 8 x the host rate (the HQ switch). pairRoute is what the state
    // below belongs to (-1 = not oversampled): it is cleared when SRC, DEST, MODE or the switch moves.
    bool mixOversample = false;
    int  pairRoute = -1;
    PairOversampling::Decimator srcDecimator[2], destDecimator[2];   // [1] = the DUAL twin
    PairOversampling::DelayLine restDelay[kMaxOutChannels];          // every generator outside the pair
    void resetPairOversampling() noexcept
    {
        for (int i = 0; i < 2; ++i) { srcDecimator[i].reset(); destDecimator[i].reset(); }
        for (auto& d : restDelay) d.reset();
    }
    double pitchEnvAmount = 0.0;  // semitones at full envelope (bipolar); 0 => no pitch sweep
    bool   pitchEnvOn = false;    // false => pitch envelope bypassed

    // Spatialization (Epic 10). outputMode/generatorPan are filled per block by applyToVoice;
    // panGains is derived once per block at the top of renderNextBlock via positionToGains().
    int   outputMode = (int) OutputMode::PseudoStereo;
    float generatorPan[kNumPanGenerators] = {};                 // -1..1 per generator (PanGen order)
    float panGains[kNumPanGenerators][kMaxOutChannels] = {};    // per-generator per-channel gains
    BinauralPanner binaural[kNumPanGenerators];                 // 10.3: per-generator binaural renderer (Binaural mode)
    HrtfPanner     hrtf[kNumPanGenerators];                     // 10.3: per-generator HRIR renderer (Kunstkopf HRTF mode)

    // Modulation matrix (Story 8.1): N routing slots + master enable, filled per block by
    // the processor (Parameters::applyToVoice). noteVelocity is the Velocity source (0..1),
    // captured once at note-on and constant across the note.
    ModSlot modSlots[ModMatrixConfig::kNumSlots];
    bool    modMatrixOn = true;    // false => explicit slots ignored (implicit LFO routing still applies)
    float   noteVelocity = 1.0f;   // MIDI velocity 0..1 (Velocity mod source)
    float   chaosSrc[2] {};        // ChaosX/Y sources — global attractor snapshot (setChaosValues)
    bool    globalLfo[kNumLFOs] {};     // 20.1: LFO i is GLOBAL => use globalLfoVal[i], not lfos[i]
    float   globalLfoVal[kNumLFOs] {};  // the processor's value for it at the END of this block
    float   globalLfoPrev[kNumLFOs] {}; // ...and at the end of the previous one: ramped per sample (review 2026-11-08)
    float   accentDepth = 0.0f;    // 15.2: velocity → gain/cutoff amount (STEP SEQ's ACCENT knob)
    juce::SmoothedValue<float> modWheel;   // 22.2: the ModWheel source, ramped by time (setModWheel)
    float   modWheelTarget = 0.0f;         // ...and where the wheel stands: a new note starts there

    // Pitch bend (22.2). bendSemis is the smoothed bend of THIS note in semitones; bendMul its
    // pitch factor, recomputed only while the ramp runs (exactly 1 at rest in the centre, so a
    // patch without bend renders bit-identically).
    static constexpr double kBendRampSeconds = 0.02;   // about two blocks: the block values join into one line
    juce::SmoothedValue<double> bendSemis;
    double        bendTarget = 0.0;      // the layer's bend as last pushed, bendable or not
    double        bendMul = 1.0;
    bool          bendable = true;       // false: this note plays an unbent channel
    std::uint32_t unbentChannels = 0;    // bit n = MIDI channel n is never bent

    // Store base values for LFO modulation
    double baseFrequencies[3] = {};
    double baseCutoff = 5000.0;
    double filterKeytrack = 0.0;   // 0..1: how far the cutoff follows the played note (set per block)

    // Pitch transposition: played note relative to C4 (note 60). 1.0 = no shift.
    // transposeRatio is the TARGET; glideRatio is the smoothed value actually used for
    // pitch (equals the target instantly when glide is off / no predecessor).
    double transposeRatio = 1.0;
    const GlideInfo* glideInfo = nullptr;   // poly-glide info (owned by the PatchEngine)
    PatchEngine* engine = nullptr;          // 21.4: who refreshes a stale voice at note-on
    bool paramsStale = false;               // 21.4: skipped by the last block push
    juce::SmoothedValue<double, juce::ValueSmoothingTypes::Multiplicative> glideRatio;
    int subOctave = -1;           // sub-oscillator octave offset (-1 or -2)

    // When the ENVELOPE module is OFF (adsrOn=false) the amplitude isn't ADSR-shaped — but the
    // note must still gate on/off cleanly and the voice must free PROMPTLY on release (not hang for
    // the envelope's release time at full gain). This short smoothed gate does that (anti-click).
    juce::SmoothedValue<float> bypassGate;   // 0..1, ~10 ms ramp; gain + voice-free path when ADSR off

    double currentSampleRate = 44100.0;
    bool noteOn = false;
    bool pluckEnabled = true;   // false → startNote skips the Karplus pluck (drone)
    // 12.4: with the ADSR module OFF, the bypass gate is held open while the SAMPLER plays its
    // own release fade (isRingingOut) — released when the fade is spent (see renderNextBlock).
    bool samplerTailHold = false;
    bool releasing = false;      // 22.24: in the release a tail-off stopNote started
    bool skipTailStop = false;   // 22.24: the pedal lift skips this voice (it is already releasing)
};
