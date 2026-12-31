#include "SynthVoice.h"
#include "PatchEngine.h"   // 21.4: refreshVoice for a voice the block push skipped
#include "../DSP/OscWaveView.h"   // 21.12: OscMod, the per-OSC modulation scaling shared with the wave view

bool SynthVoice::canPlaySound(juce::SynthesiserSound* sound)
{
    return dynamic_cast<SynthSound*>(sound) != nullptr;
}

void SynthVoice::prepareToPlay(double sampleRate, int /*samplesPerBlock*/)
{
    currentSampleRate = sampleRate;
    glideRatio.reset(sampleRate, 0.0);
    glideRatio.setCurrentAndTargetValue(1.0);
    bendSemis.reset(sampleRate, kBendRampSeconds);   // 22.2
    bendSemis.setCurrentAndTargetValue(0.0);
    bendMul = 1.0;
    modWheel.reset(sampleRate, kBendRampSeconds);
    modWheel.setCurrentAndTargetValue(0.0f);
    for (auto& osc : oscillators)
        osc.setSampleRate(sampleRate);
    for (auto& d : dual)   // 21.2: the pairs' second instances
        d.setSampleRate(sampleRate);
    subOsc.setSampleRate(sampleRate);
    envelope.setSampleRate(sampleRate);
    bypassGate.reset(sampleRate, 0.010);   // 10 ms anti-click gate for the ADSR-bypass path
    pitchEnv.setSampleRate(sampleRate);
    for (auto& l : lfos) l.setSampleRate(sampleRate);
    karplus.setSampleRate(sampleRate);
    wavetable.setSampleRate(sampleRate);
    sampler.setSampleRate(sampleRate);   // Story 12.1
    grain.setSampleRate(sampleRate);     // Story 17.1
    // Prepare EVERY channel strip's effects (not just strip 0) so a later Stereo-Pan channel is ready
    // (its delay/reverb buffers preallocated) — no allocation ever happens on the audio thread.
    for (auto& s : strips)
    {
        s.filter.setSampleRate(sampleRate);
        s.comb.prepare(sampleRate);   // 21.17
        s.formant.prepare(sampleRate);
        s.phaser.prepare(sampleRate);
        s.delay.prepare(sampleRate);
        s.chorus.prepare(sampleRate);
        s.reverb.prepare(sampleRate);
    }
    combTuneCoeff = 1.0 - std::exp(-1.0 / (0.01 * sampleRate));   // 21.17
    for (auto& b : binaural) b.prepare(sampleRate);   // 10.3: size the per-generator ITD delay lines once
    for (auto& h : hrtf)     h.prepare(sampleRate);   // 10.3: init HRIR panners (clear history, center kernel)
}

void SynthVoice::startNote(int midiNoteNumber, float velocity,
                           juce::SynthesiserSound*, int)
{
    // 21.4: a voice the block push skipped (it was idle) takes this block's parameters FIRST —
    // everything below reads them (envelope times, sampler set and mode, grain, LFO shapes).
    if (paramsStale && engine != nullptr)
        engine->refreshVoice(*this);

    releasing = false;         // 22.24: a fresh note is not in its release
    noteVelocity = velocity;   // Velocity mod source (Story 8.1): 0..1, constant across the note.

    // All generators transpose relative to C4 (note 60); the FREQ knobs define
    // the sound AT C4. Note 60 (the HOLD drone) gives ratio 1.0 = no shift.
    transposeRatio = juce::MidiMessage::getMidiNoteInHertz(midiNoteNumber)
                   / juce::MidiMessage::getMidiNoteInHertz(60);

    // Poly-glide: start this note's pitch at the assigned predecessor ratio and glide to
    // its own ratio. startRatio < 0 (no predecessor / glide off) => start on pitch instantly.
    float glideFrom = -1.0f;
    if (glideInfo != nullptr && glideInfo->enabled && midiNoteNumber >= 0 && midiNoteNumber < 128)
        glideFrom = glideInfo->startRatio[(size_t) midiNoteNumber];
    if (glideFrom > 0.0f && glideInfo->timeSec > 0.001)
    {
        glideRatio.reset(currentSampleRate, glideInfo->timeSec);
        glideRatio.setCurrentAndTargetValue((double) glideFrom);
        glideRatio.setTargetValue(transposeRatio);
    }
    else
    {
        glideRatio.reset(currentSampleRate, 0.0);
        glideRatio.setCurrentAndTargetValue(transposeRatio);
    }

    // Pitch bend (22.2): a new note starts AT the layer's bend, no ramp from the last note's.
    // The drone and the step previews play unbent — the channel is known here (the synthesiser
    // sets it before startNote).
    bendable = true;
    for (int ch = 1; ch <= 16; ++ch)
        if (((unbentChannels >> ch) & 1u) != 0 && isPlayingChannel(ch))
            bendable = false;
    const double bendNow = bendable ? bendTarget : 0.0;
    bendSemis.setCurrentAndTargetValue(bendNow);
    bendMul = bendNow != 0.0 ? std::pow(2.0, bendNow / 12.0) : 1.0;
    sampler.setPitchBend(bendMul);   // before trigger: the stretch engine takes its factor there
    modWheel.setCurrentAndTargetValue(modWheelTarget);   // the wheel too: no sweep in from the last note's

    for (auto& osc : oscillators)
        osc.reset();
    subOsc.reset();
    syncClock = 0.0;            // 21.16
    resetPairOversampling();
    for (auto& l : lfos) l.reset();
    noise.reset();
    wavetable.reset();
    for (auto& b : binaural) b.reset();   // 10.3: clear ITD tails so a new note doesn't click
    for (auto& h : hrtf)     h.reset();   // 10.3: clear HRIR history so a new note doesn't click
    for (auto& s : strips)   s.filter.resetDriveFollower();   // 21.1: make-up starts at 1/g, not the last note's
    for (auto& s : strips)   s.comb.reset();   // 21.17: the line holds the last note's ring at full level
    for (auto& s : strips)   s.vocoder.reset();   // 21.19: the bank holds the last note's carrier
    for (auto& s : strips)   s.chorus.noteStart(engine != nullptr ? engine->ensemblePhaseNow() : 0.0);   // 21.18
    combTuneNow = comb.tune;
    // OSC DUAL (21.2): a pair that runs starts with the note - its second instance (and its panners,
    // cleared above with the rest) at the fixed start offset, no fade-in on every note.
    for (int i = 0; i < 3; ++i)
    {
        pairOn[i]   = pairWanted(i);
        pairFade[i] = pairOn[i] ? 1.0f : 0.0f;
        pairHoldCents[i] = dualBaseCents[i];
        if (pairOn[i])
        {
            mirrorDual(i);
            resetPairPhases(i);
        }
    }
    if (pluckEnabled)
        pluckKarplus();   // pluck at the transposed pitch (skipped for the drone)

    sampler.trigger(transposeRatio, midiNoteNumber,    // Story 12.1: (re)start the recording at the
                    (int) std::lround(velocity * 127.0f));   // note's rate; note picks the zone (12.2),
                                                             // velocity picks the layer (12.5)
    // GRAIN (Story 17.1) plays the zone the sampler just picked — whether or not the SAMPLER itself
    // is audible (trigger runs regardless of samplerOn). Raw channel pointers are safe to keep: the
    // store never frees. Pitch factor = the sampler's tape transposition, so PITCH 0 is the same note.
    // The note-independent part (zone root + tune) is kept; the note's ratio is applied per sample
    // in renderNextBlock from the glided ratio, so GLIDE and the STEP SEQ's SLIDE move the cloud
    // like they move the oscillators — in both modes (review 2026-09-24: pitch was frozen at note-on,
    // and KEY took A440 while the cloud took the sampler's factor).
    if (const auto* z = sampler.currentZone(); z != nullptr)
    {
        grain.setMaterial(z->getData(0), z->isStereo() ? z->getData(1) : nullptr,
                          z->getLength(), z->fileSampleRate);
        grain.setMaterialGain(sampler.setLevelGain());   // 12.14
        grainZoneFactor = sampler.pitchFactorForZone() / transposeRatio;   // f(C4)/f(zone root) · tune
        grain.setPitchFactor(grainZoneFactor * transposeRatio * bendMul);
        grain.setNoteHz(transposeRatio * kC4Hz * bendMul);   // 17.2 KEY: rate = note
        grain.trigger();
    }
    else
        grain.setMaterial(nullptr, nullptr, 0, 44100.0);   // no set / no zone: the cloud stays silent
    // Choke groups (Story 12.7): if the zone that just started declares off_by=N, every OTHER voice
    // sounding a zone with group=N is faded out — the closed hi-hat silencing the open one. Done
    // HERE, at the sample-accurate note-on hook, rather than per block in the processor: quantising
    // a choke to the block size is precisely the wrong place to be sloppy. A flat loop over the
    // voice roster, no allocation, no lock. Never touches this voice, so a hat cannot choke itself.
    if (voicePeers != nullptr)
        if (const auto* z = sampler.currentZone(); z != nullptr && z->offBy != 0)
            for (auto* peer : *voicePeers)
                if (peer != this && peer != nullptr)
                    peer->chokeSamplerInGroup (z->offBy);

    pitchEnv.trigger();   // (re)start the one-shot pitch sweep at note-on
    envelope.gateOn();
    samplerTailHold = false;   // 12.4: a retrigger ends any held tail state
    bypassGate.setCurrentAndTargetValue(0.0f);
    bypassGate.setTargetValue(1.0f);   // fast fade-in (used only when the ADSR module is off)
    noteOn = true;
}

// ── OSC DUAL (Story 21.2) ────────────────────────────────────────────────────────────────────────
// A routing counts like every other OSC routing (renderNextBlock's flags): matrix on, amount != 0.
bool SynthVoice::dualRouted(int i) const noexcept
{
    if (! modMatrixOn)
        return false;
    for (const auto& s : modSlots)
        if (s.target == (int) LFOTarget::OscDual && s.amount != 0.0f
            && (s.oscIndex == i || s.oscIndex < 0 || s.oscIndex > 2))   // OSC i > DUAL, or "Alle OSC" > DUAL
            return true;
    return false;
}

// The one rule, for note-on and for every block: the pair runs while DUAL is up (knob or routing)
// and the oscillator is on - the SuperSaw included since 2026-12-18 (maintainer: a wide SuperSaw in
// Stereo-Pan instead of Pseudo-Stereo). WIDTH alone starts nothing: two equal-pitch instances would
// be a static comb per note.
bool SynthVoice::pairWanted(int i) const noexcept
{
    return oscillators[i].isEnabled()
        && (dualBaseCents[i] > 0.0 || dualRouted(i));
}

// Instance 2's start phases: the fixed offset for every wave; on the SuperSaw instance 1's seven
// random phases shifted by that offset (all seven at one phase would start coherent).
void SynthVoice::resetPairPhases(int i) noexcept
{
    if (oscillators[i].getWaveform() == WaveformType::SuperSaw)
        dual[i].resetToPhasesOf(oscillators[i], kPairStartPhase);
    else
        dual[i].resetToPhase(kPairStartPhase);
}

// A pair that starts during a held note: instance 2 from its fixed offset, its panners without
// the stale ITD / HRIR history of an earlier run.
void SynthVoice::startPair(int i) noexcept
{
    resetPairPhases(i);
    binaural[(size_t) (PanOsc1B + i)].reset();
    hrtf[(size_t) (PanOsc1B + i)].reset();
}

// Instance 1's settings (as the block push or a per-sample apply left them) onto instance 2. Into
// the SuperSaw instance 2 takes instance 1's phases (shifted), never a random seed step of its own.
void SynthVoice::mirrorDual(int i) noexcept
{
    const auto& s = oscillators[i];
    auto& d = dual[i];
    d.setEnabled(s.isEnabled());
    const bool intoSuperSaw = s.getWaveform() == WaveformType::SuperSaw && d.getWaveform() != WaveformType::SuperSaw;
    d.setWaveformForPair(s.getWaveform());
    if (intoSuperSaw)
        d.copyPhasesFrom(s, kPairStartPhase);
    d.copySuperSawMixFrom(s);
    d.setAmplitude(s.getAmplitude());
    d.setUnisonCount(s.getUnisonCount());
    d.setDetuneAmount(s.getDetuneAmount());
    d.setFeedback(s.getFeedback());
    d.setRound(s.getRound());
}

void SynthVoice::pluckKarplus()
{
    // The string's pitch is fixed at pluck time by its delay-line length, so
    // apply the transposition here (then restore the knob value to avoid
    // compounding on the next pluck).
    double knob = karplus.getFrequency();
    karplus.setFrequency(knob * transposeRatio);
    karplus.pluck();
    karplus.setFrequency(knob);
}

void SynthVoice::stopNote(float /*velocity*/, bool allowTailOff)
{
    // 22.24: the sustain pedal's lift skips a voice already in its release (PedalSynth) - a second
    // tail-off would restart the release at full length from the current level.
    if (allowTailOff && skipTailStop)
        return;
    if (allowTailOff)
    {
        releasing = true;
        envelope.gateOff();
        sampler.gateOff();   // Story 12.4: start the sampler's own release fade (zone/REL);
                             // the sustain pedal (CC64) delays this call until the pedal lifts
        // 12.4: with the ADSR module OFF the 10 ms bypass gate would cut that fade right off
        // (user report 2026-08-04) — hold the gate open while the sampler rings out; it fades
        // once the ramp is spent (checked per block in renderNextBlock). Other generators in
        // an ADSR-off preset sustain under the tail — the documented trade-off; a sampled
        // instrument is normally the ONLY generator when this matters.
        if (! adsrOn && sampler.isRingingOut())
        {
            samplerTailHold = true;
            // 17.1 (review 2026-09-24): nothing shapes the cloud's tail here — without this it kept
            // spawning at full LEVEL under the sampler's fade and ended on the 10 ms gate as a hard
            // cut. Stop starting grains; the sounding ones finish their windows.
            grain.stopScheduling();
        }
        else
            bypassGate.setTargetValue(0.0f);   // fast fade-out (ADSR-bypass path); frees the voice in ~10 ms
    }
    else
    {
        envelope.reset();
        sampler.reset();   // Story 12.1: hard stop ends the recording too
        grain.reset();     // Story 17.1: and empties the grain pool
        samplerTailHold = false;
        bypassGate.setCurrentAndTargetValue(0.0f);
        clearCurrentNote();
        noteOn = false;
        releasing = false;
    }
}

void SynthVoice::renderNextBlock(juce::AudioBuffer<float>& outputBuffer,
                                  int startSample, int numSamples)
{
    // Voice is inactive when the note is off AND its amplitude source has fully decayed: the ADSR
    // (release => Idle) when the envelope module is on, else the fast bypass gate (reached 0).
    if (!noteOn && (adsrOn ? envelope.getStage() == AdsrEnvelope::Stage::Idle
                           : bypassGate.getCurrentValue() <= 0.0f))
        return;

    // 12.4: ADSR-off sampler tail — the gate was held open in stopNote; once the fade is spent,
    // close it so the voice frees normally. Per-block granularity is fine: the ramp floor is
    // −80 dB, one block of slack is inaudible.
    if (samplerTailHold && ! sampler.isRingingOut())
    {
        samplerTailHold = false;
        bypassGate.setTargetValue(0.0f);
    }

    // Capture the knob frequencies; everything plays transposed by the note.
    for (int i = 0; i < 3; ++i)
        baseFrequencies[i] = oscillators[i].getFrequency();
    double baseWtFreq = wavetable.getFrequency();
    baseCutoff = filter.getCutoff();
    // Base values for the additional LFO targets (captured once; the LFO modulates around them).
    const double baseReso  = filter.getResonance();
    const double baseFilterDrive = filter.getDrive();   // 21.1
    const double baseCombTune = comb.tune;   // 21.17
    const double baseCombFb   = comb.feedback;
    const double baseCombDamp = comb.damping;
    const double baseCombMix  = comb.mix;
    const double basePos   = wavetable.getPosition();
    const double baseVowel = formant.vowel;
    const double baseFold  = wavefolder.drive;
    // Base values for the appended per-voice FX/generator targets (captured once; modulated around).
    const double baseDelayTime = delay.time;
    const double baseDelayMix  = delay.mix;
    const double baseReverbMix = reverb.mix;
    const double baseChorusDep = chorus.depth;
    const double baseDistDrive = distortion.drive;
    const double baseCrushMix  = bitcrusher.mix;
    const double baseSubLevel  = subOsc.getAmplitude();
    const std::array<double, 3> baseDetune { oscillators[0].getDetuneAmount(),
                                             oscillators[1].getDetuneAmount(),
                                             oscillators[2].getDetuneAmount() };
    const std::array<double, 3> baseFeedback { oscillators[0].getFeedback(),
                                               oscillators[1].getFeedback(),
                                               oscillators[2].getFeedback() };
    const std::array<double, 3> baseRound { oscillators[0].getRound(),   // 21.11
                                            oscillators[1].getRound(),
                                            oscillators[2].getRound() };
    const std::array<double, 3> baseVoices { (double) oscillators[0].getUnisonCount(),
                                             (double) oscillators[1].getUnisonCount(),
                                             (double) oscillators[2].getUnisonCount() };
    // Epic 8.3 — base values for the full per-module target coverage (captured once, modulated around).
    const double baseWtAmp        = wavetable.getAmplitude();
    const double baseSamplerLevel = sampler.getLevel();   // Story 12.1
    const double baseGrainPos     = grain.getPosition();  // Story 17.1: the three dimensions + amp
    const double baseGrainSize    = grain.getSizeMs();
    const double baseGrainLevel   = grain.getLevel();
    grain.setPitchCenter(0.0);   // centre is matrix-only: zero unless a routing moves it below
    const double baseWtVoices     = (double) wavetable.getUnisonCount();
    const double baseWtDetune     = wavetable.getDetuneAmount();
    // Feedback-FM completion: self-FM depth on WAVETABLE/SUB (same 0.5 scale as OscFeedback).
    const double baseWtFb         = wavetable.getFeedback();
    const double baseSubFb        = subOsc.getFeedback();
    const double baseFormantReso  = formant.resonance;
    const double baseFormantMix   = formant.mix;
    const double baseWavefoldSym  = wavefolder.symmetry;
    const double baseWavefoldMix  = wavefolder.mix;
    const double baseDistMix      = distortion.mix;
    const double baseBits         = bitcrusher.bits;
    const double baseRate         = bitcrusher.rate;
    const double baseChorusRate   = chorus.rate;
    const double baseChorusMix    = chorus.mix;
    const double baseDelayFb      = delay.feedback;
    const double baseReverbRoom   = reverb.roomSize;
    const double baseReverbDamp   = reverb.damping;
    const double basePhaserRate   = phaser.rate;
    const double basePhaserDepth  = phaser.depth;
    const double basePhaserFb     = phaser.feedback;
    const double basePhaserMix    = phaser.mix;
    // Per-voice generator/modulator targets appended 2026-07-26 (NOISE/KARPLUS/PITCH ENV). Karplus
    // FREQ is deliberately not modulatable — its pitch is baked into the delay line at pluck time.
    const double baseNoiseAmp     = noise.getAmplitude();
    const double baseKarplusAmp   = karplus.getAmplitude();
    const double baseKarplusDamp  = karplus.getDamping();
    const double baseKarplusStr   = karplus.getStretch();
    const double basePitchEnvAmt  = pitchEnvAmount;

    // Sub-oscillator octave multiplier (constant across the block).
    const double subMul = std::pow(2.0, subOctave);

    // --- Modulation matrix (Story 8.1) ---------------------------------------
    // Which targets receive ANY routing this block: the LFO's own (implicit) target plus
    // every active slot's target. Only these get their per-sample offset applied, so an
    // untouched target is left exactly as applyToVoice set it — byte-identical to the old
    // single-target behaviour when nothing (or only the legacy LFO) is routed.
    // ModSource index for each LFO (append-only order): LFO 1 -> ModSource::LFO1, LFO 2 -> LFO2, …
    // LFOs no longer have a built-in TARGET (removed 2026-07-19) — they route ONLY via matrix slots.
    static constexpr int kLfoSourceIdx[kNumLFOs] = { (int) ModSource::LFO1, (int) ModSource::LFO2,
                                                     (int) ModSource::LFO3, (int) ModSource::LFO4 };

    // tActive gates the GLOBAL per-target apply. A per-oscillator slot (oscIndex 0..2) is handled
    // separately below, so it must NOT set tActive for FREQ/AMP/DETUNE — otherwise the global apply
    // would fire too and double-modulate. "Alle OSC" (oscIndex -1) stays global, as before.
    std::array<bool, ModMatrixConfig::kNumTargets> tActive {};
    bool oscAmpActive[3] = { false, false, false };   // a per-oscillator AMP routing exists on this OSC
    bool anyOscDetune    = false;                      // any per-oscillator DETUNE routing exists
    bool anyOscFeedback  = false;                      // any per-oscillator FEEDBACK routing exists
    bool anyOscVoices    = false;                      // any per-oscillator VOICES routing exists
    bool anyOscPan       = false;                      // any per-oscillator PAN routing exists (Epic 10)
    bool anyOscRound     = false;                      // any per-oscillator ROUND routing exists (21.11)
    bool anyOscDual      = false;                      // any per-oscillator DUAL routing exists (21.2)
    bool anyOscWidth     = false;                      // any per-oscillator WIDTH routing exists (21.2)
    if (modMatrixOn)
        for (const auto& s : modSlots)
            if (s.target > 0 && s.target < ModMatrixConfig::kNumTargets && s.amount != 0.0f)
            {
                if (s.oscIndex >= 0 && s.oscIndex < 3)   // per-oscillator routing (FREQ/AMP/DETUNE/FB/VOICES)
                {
                    if (s.target == (int) LFOTarget::Amplitude)   oscAmpActive[s.oscIndex] = true;
                    if (s.target == (int) LFOTarget::OscDetune)   anyOscDetune = true;
                    if (s.target == (int) LFOTarget::OscFeedback) anyOscFeedback = true;
                    if (s.target == (int) LFOTarget::OscVoices)   anyOscVoices = true;
                    if (s.target == (int) LFOTarget::OscPan)      anyOscPan    = true;
                    if (s.target == (int) LFOTarget::OscRound)    anyOscRound  = true;
                    if (s.target == (int) LFOTarget::OscDual)     anyOscDual   = true;
                    if (s.target == (int) LFOTarget::OscWidth)    anyOscWidth  = true;
                    continue;   // pitch is always applied (harmless at 0); the rest use the flags
                }
                tActive[(size_t) s.target] = true;
            }

    // ── OSC DUAL (21.2): which pairs sound this block ────────────────────────────────────────────
    // pairOn follows pairWanted; a change during a held note fades the pair in / out (pairFade, ~10 ms).
    // A pair sounds (pairAct) while it is on or still fading out. Only then is instance 2 configured.
    bool pairAct[3] { false, false, false };
    bool anyPair = false;
    for (int i = 0; i < 3; ++i)
    {
        const bool want = pairWanted(i);
        if (want && ! pairOn[i] && pairFade[i] <= 0.0f)
            startPair(i);
        pairOn[i]  = want;
        pairAct[i] = pairOn[i] || pairFade[i] > 0.0f;
        if (pairAct[i])
        {
            mirrorDual(i);
            anyPair = true;
        }
    }
    // ── CROSS MOD operands ───────────────────────────────────────────────────────────────────────
    // 21.14: SRC may also be the WAVETABLE (a == 3); DEST stays an OSC (0..2). With a == 3 no
    // OSC-indexed array is ever read with a. The WAVETABLE as SRC is consumed (not heard dry) only
    // while CROSS MOD is on, and not in SYNC (21.16), where the SRC is heard at its own AMP and PAN;
    // consumed, it emits a zero at its own pan entry further down.
    const int a = juce::jlimit(0, 3, mixSrcA);
    const int b = juce::jlimit(0, 2, mixSrcB);
    const bool wtConsumed = mixModeOn && a == 3 && mixMode != MixMode::Sync;
    // SYNC (21.16): each cycle of the SRC restarts DEST. A switched-off SRC restarts nothing.
    const bool syncOn = mixModeOn && a != b && mixMode == MixMode::Sync
                     && (a == 3 ? wavetable.isEnabled() : oscillators[a].isEnabled());
    // HQ (21.16): SRC, DEST and their DUAL twins take 8 steps per host sample. Every rate is derived
    // here each block, so an oscillator that leaves the pair is back at the host rate at once.
    const bool pairOversampled = mixOversample && mixModeOn && a != b;
    if (const int route = pairOversampled ? (int) mixMode * 16 + a * 4 + b : -1; route != pairRoute)
    {
        pairRoute = route;
        resetPairOversampling();
    }
    if (a == 3 || ! pairAct[a]) srcDecimator[1].reset();   // a DUAL twin that starts mid-note finds no old tail
    if (! pairAct[b])           destDecimator[1].reset();
    for (int i = 0; i < 3; ++i)
    {
        const int steps = pairOversampled && (i == a || i == b) ? PairOversampling::kFactor : 1;
        oscillators[i].setOversampling(steps);
        dual[i].setOversampling(steps);
    }
    wavetable.setOversampling(pairOversampled && wtConsumed ? PairOversampling::kFactor : 1);
    const double syncRate = currentSampleRate * (pairOversampled ? PairOversampling::kFactor : 1);
    // The clock is a phase of its own at the SRC's undetuned pitch: its wave, unison, DUAL and FB do
    // not matter. Returns true when it wrapped in the step just taken; the wrap then lies `alpha` of a
    // step back, and DEST restarts there, not on the sample grid. A pair's instance 2 restarts at its
    // own start offset.
    auto clockWrapped = [&] (double srcHz, double& alpha)
    {
        const double inc = srcHz / syncRate;
        syncClock += inc;
        if (syncClock < 1.0)
            return false;
        syncClock -= std::floor(syncClock);
        alpha = syncClock / inc;
        return true;
    };

    const bool dualModOn  = tActive[(size_t) LFOTarget::OscDual]  || anyOscDual;
    const bool widthModOn = tActive[(size_t) LFOTarget::OscWidth] || anyOscWidth;
    const float pairFadeStep = (float) (1.0 / (kPairFadeSeconds * currentSampleRate));
    constexpr double kInvSqrt2 = 0.70710678118654752;
    constexpr double kDualRampCents = 1.0;   // the blend x rises from 0 at DUAL 0 to 1 at 1 ct (no comb near 0)
    double pairCents[3] { 0.0, 0.0, 0.0 };   // this sample's DUAL per OSC (cents)
    double pairX[3]     { 0.0, 0.0, 0.0 };   // the blend x: fade x the DUAL ramp
    bool   pairFading[3] { false, false, false };
    double pairMul[3]   { 1.0, 1.0, 1.0 };   // 2^(DUAL x / 2400): instance 1 at f / mul, instance 2 at f x mul
    double pairF0[3]    { 0.0, 0.0, 0.0 };   // the undetuned frequency (the FM offset reads it)
    float  pairG1[3]    { 1.0f, 1.0f, 1.0f }; // instance 1's gain, lerp(1, 1/sqrt2, x)
    float  pairG2[3]    { 0.0f, 0.0f, 0.0f }; // instance 2's gain, x / sqrt2
    for (int i = 0; i < 3; ++i)
        if (pairAct[i])
        {
            // A pair fading out keeps the DUAL it last ran with: DUAL snapped to 0 would otherwise
            // drop x (the DUAL ramp) at once and the fade could not soften the stop.
            pairCents[i] = pairOn[i] ? dualBaseCents[i] : pairHoldCents[i];
            pairX[i]     = (double) pairFade[i] * std::min(1.0, pairCents[i] / kDualRampCents);
            pairMul[i]   = std::pow(2.0, pairCents[i] * pairX[i] / 2400.0);   // the pitch offset follows x too
        }

    // ── Accent (15.2) ─────────────────────────────────────────────────────────────────────────
    // A note hotter than the sequencer's plain velocity (100) opens the filter and gains up;
    // a softer one closes and quietens. ACCENT (STEP SEQ) scales the effect; at 0 velocity
    // changes nothing — the pre-15.2 behaviour, and the sound of every preset saved before it.
    // Per-block factors: the cutoff bump is baked into baseCutoff and pushed through the strips'
    // EXISTING cutoff apply (tActive), so matrix modulation stacks on top of the accented base;
    // the gain scales the final output samples. baseCutoff is restored/rewritten per block by
    // applyToVoice, so nothing compounds.
    float accentGain = 1.0f;
    if (accentDepth > 0.0f)
    {
        constexpr double velRef = 100.0 / 127.0;   // the sequencer's plain velocity
        const double f = juce::jlimit (-1.0, 1.0, ((double) noteVelocity - velRef) / (1.0 - velRef))
                       * (double) accentDepth;
        if (f != 0.0)
        {
            baseCutoff = juce::jlimit (20.0, 20000.0, baseCutoff * std::pow (2.0, f));   // ±1 octave at full
            tActive[(size_t) LFOTarget::FilterCutoff] = true;   // push the accented base to the strips
            accentGain = (float) std::pow (10.0, f * 4.0 / 20.0);                        // ±4 dB at full
        }
    }

    // ── Filter keytracking ──────────────────────────────────────────────────────────────────────
    // Fold the played pitch into the cutoff so the timbre stays even across the keyboard. Same
    // push mechanism as accent above: bake it into baseCutoff and set tActive so applyFxMods writes
    // it to the strips even with no LFO/matrix on the cutoff. transposeRatio is f(note)/f(C4), so
    // ratio^amount tracks in octaves — amount 1 = one-for-one, referenced to C4 (ratio 1 there, and
    // for the note-60 drone, so nothing shifts). It stacks on the accented base (both multiply).
    if (filterKeytrack > 0.0)
    {
        baseCutoff = juce::jlimit (20.0, 20000.0, baseCutoff * std::pow (transposeRatio, filterKeytrack));
        tActive[(size_t) LFOTarget::FilterCutoff] = true;
    }

    std::array<double, ModMatrixConfig::kNumTargets> modOffset {};   // per-sample summed offsets
    OscModOffsets oscOffset {};                                      // per-sample per-OSC offsets

    // ── Spatialization (Epic 10) ────────────────────────────────────────────────────────────
    // Channel count for this block: 1 (Mono / Pseudo-Stereo — byte-identical mono path) or 2
    // (Stereo-Pan). Per-generator equal-power pan gains, computed once per block (no trig per sample).
    const bool binauralMode = (outputMode == (int) OutputMode::Binaural);
    const bool hrtfMode     = (outputMode == (int) OutputMode::Kunstkopf);   // 10.3: HRIR convolution (2-ch)
    const int nCh = (outputMode == (int) OutputMode::StereoPan || binauralMode || hrtfMode) ? kMaxOutChannels : 1;
    for (int c = combChannels; c < nCh; ++c)   // 21.17: back to two channels mid-note: no old ring
    {
        strips[(size_t) c].comb.reset();
        strips[(size_t) c].chorus.joinFrom(strips[0].chorus);   // 21.18: the running strip's phase, an empty line
    }
    combChannels = nCh;
    // VOCODER (21.19): the layer's word for this block, or none (off, MIX 0, no set, an engine-less voice).
    const Vocoder::Block* word = engine != nullptr ? &engine->vocoderBlock() : nullptr;
    const bool vocoderOn = word != nullptr && word->running() && strips[0].vocoder.enabled && strips[0].vocoder.mix > 0.0f;
    if (vocoderOn)
    {
        const bool fresh = ! vocoderRan || word->choice != vocoderChoice;
        for (int c = 0; c < nCh; ++c)
            if (fresh || c >= vocoderChannels)
                strips[(size_t) c].vocoder.reset();
        vocoderChoice = word->choice;
        vocoderChannels = nCh;
    }
    vocoderRan = vocoderOn;
    for (int c = 0; c < kMaxOutChannels; ++c)   // 21.18: the ensemble's lines per channel
    {
        strips[(size_t) c].chorus.channel  = c;
        strips[(size_t) c].chorus.channels = nCh;
    }
    // The DUAL B entries (21.2) are left out here: they are placed with their pair below, only while it runs.
    for (int g = 0; g < kNumBasePanGenerators; ++g)
        positionToGains(generatorPan[(size_t) g], nCh, panGains[g]);
    // Effective per-generator pan value (base + modulation) — the binaural renderer needs the pan
    // VALUE (curGains carries only the equal-power amplitude/ILD gains). Static per block unless a PAN
    // mod routing is active (then refreshed per sample alongside curGains, below).
    float effPan[kNumPanGenerators];
    for (int g = 0; g < kNumPanGenerators; ++g) effPan[g] = generatorPan[g];

    // PAN as a mod target (Epic 10): auto-panning. Only meaningful in Stereo-Pan (nCh>1). When active,
    // the per-generator pan gains are re-derived PER SAMPLE from the base pan + the modulation; else the
    // per-block panGains stand. curGains holds whichever is current; the mix reads it.
    // A DUAL WIDTH routing (21.2) moves a pair's placement, so it runs the per-sample pan block too.
    const bool panMod = (nCh > 1) && (anyOscPan
                        || tActive[(size_t) LFOTarget::OscPan]      || tActive[(size_t) LFOTarget::SubPan]
                        || tActive[(size_t) LFOTarget::NoisePan]    || tActive[(size_t) LFOTarget::KarplusPan]
                        || tActive[(size_t) LFOTarget::WavetablePan]
                        || tActive[(size_t) LFOTarget::SamplerPan]  || tActive[(size_t) LFOTarget::GrainPan]
                        || (widthModOn && anyPair));
                        // SamplerPan was missing here since 12.1 — its branch below only ran when
                        // ANOTHER pan target was active. Fixed alongside GrainPan (17.1).
    float curGains[kNumPanGenerators][kMaxOutChannels];
    for (int g = 0; g < kNumPanGenerators; ++g)
        for (int c = 0; c < kMaxOutChannels; ++c) curGains[g][c] = panGains[g][c];

    // OSC DUAL placement (21.2): instance 1 at clamp(centre - WIDTH x), instance 2 (the B entry) at
    // clamp(centre + WIDTH x). Set here for the block; re-derived per sample while the pair fades or
    // a PAN / DUAL / WIDTH routing moves it.
    auto placePair = [&] (int i, double centre, double applied)
    {
        const int ga = PanOsc1 + i, gb = PanOsc1B + i;
        effPan[ga] = (float) std::clamp(centre - applied, -1.0, 1.0);
        effPan[gb] = (float) std::clamp(centre + applied, -1.0, 1.0);
        positionToGains(effPan[ga], nCh, curGains[ga]);
        positionToGains(effPan[gb], nCh, curGains[gb]);
    };
    for (int i = 0; i < 3; ++i)
        if (pairAct[i])
        {
            generatorPan[(size_t) (PanOsc1B + i)] = generatorPan[(size_t) (PanOsc1 + i)];
            placePair(i, generatorPan[(size_t) (PanOsc1 + i)], dualBaseWidth[i] * pairX[i]);
        }

    // HRTF (Kunstkopf) selects each generator's HRIR kernel ONCE PER BLOCK (anti-zipper granularity);
    // under an active PAN mod it is refreshed a few times per block inside the sample loop (throttled).
    auto setHrtfPans = [&]
    {
        for (int g = 0; g < kNumBasePanGenerators; ++g) hrtf[(size_t) g].setPanForBlock(effPan[g]);
        for (int i = 0; i < 3; ++i)
            if (pairAct[i]) hrtf[(size_t) (PanOsc1B + i)].setPanForBlock(effPan[PanOsc1B + i]);
    };
    if (hrtfMode)
        setHrtfPans();

    // The per-sample effect-parameter MODULATION, applied to ONE channel strip. Runs per active
    // strip (nCh==1 → strip 0 only = today). Only FX targets here; generator targets (wavetable/sub/
    // noise/karplus/pitch-env) stay pre-pan and are applied to the shared generators inline below.
    auto applyFxMods = [&] (ChannelStrip& s)
    {
        if (tActive[(size_t) LFOTarget::FilterCutoff])
            s.filter.setCutoff(std::clamp(baseCutoff * std::pow(2.0, modOffset[(size_t) LFOTarget::FilterCutoff] * 3.0), 20.0, 20000.0));
        if (tActive[(size_t) LFOTarget::FormantVowel])
            s.formant.vowel = std::clamp(baseVowel + modOffset[(size_t) LFOTarget::FormantVowel] * 0.5, 0.0, 1.0);
        if (tActive[(size_t) LFOTarget::FilterResonance])
            s.filter.setResonance(std::clamp(baseReso * std::pow(2.0, modOffset[(size_t) LFOTarget::FilterResonance] * 1.5), 0.1, 10.0));
        if (tActive[(size_t) LFOTarget::FilterDrive])   // 21.1
            s.filter.setDrive(std::clamp(baseFilterDrive + modOffset[(size_t) LFOTarget::FilterDrive] * 0.5, 0.0, 1.0));
        if (tActive[(size_t) LFOTarget::CombFeedback])   // 21.17 (TUNE and DAMP: once per voice, below)
            s.comb.feedback = std::clamp(baseCombFb + modOffset[(size_t) LFOTarget::CombFeedback] * 0.4, 0.0, CombFilter::kMaxFeedback);
        if (tActive[(size_t) LFOTarget::CombMix])
            s.comb.mix = std::clamp(baseCombMix + modOffset[(size_t) LFOTarget::CombMix] * 0.5, 0.0, 1.0);
        if (tActive[(size_t) LFOTarget::WavefolderDrive])
            s.wavefolder.drive = std::clamp(baseFold + modOffset[(size_t) LFOTarget::WavefolderDrive] * 0.5, 0.0, 1.0);
        if (tActive[(size_t) LFOTarget::DelayTime])
            s.delay.time = std::clamp(baseDelayTime + modOffset[(size_t) LFOTarget::DelayTime] * 0.2, 0.01, 2.0);
        if (tActive[(size_t) LFOTarget::DelayMix])
            s.delay.mix = std::clamp(baseDelayMix + modOffset[(size_t) LFOTarget::DelayMix] * 0.5, 0.0, 1.0);
        if (tActive[(size_t) LFOTarget::ReverbMix])
            s.reverb.mix = std::clamp(baseReverbMix + modOffset[(size_t) LFOTarget::ReverbMix] * 0.5, 0.0, 1.0);
        if (tActive[(size_t) LFOTarget::ChorusDepth])
            s.chorus.depth = std::clamp(baseChorusDep + modOffset[(size_t) LFOTarget::ChorusDepth] * 0.01, 0.001, 0.02);
        if (tActive[(size_t) LFOTarget::DistortionDrive])
            s.distortion.drive = std::clamp(baseDistDrive + modOffset[(size_t) LFOTarget::DistortionDrive] * 0.5, 0.0, 1.0);
        if (tActive[(size_t) LFOTarget::BitcrushMix])
            s.bitcrusher.mix = std::clamp(baseCrushMix + modOffset[(size_t) LFOTarget::BitcrushMix] * 0.5, 0.0, 1.0);
        if (tActive[(size_t) LFOTarget::FormantReso])
            s.formant.resonance = std::clamp(baseFormantReso + modOffset[(size_t) LFOTarget::FormantReso] * 0.5, 0.0, 1.0);
        if (tActive[(size_t) LFOTarget::FormantMix])
            s.formant.mix = std::clamp(baseFormantMix + modOffset[(size_t) LFOTarget::FormantMix] * 0.5, 0.0, 1.0);
        if (tActive[(size_t) LFOTarget::WavefolderSym])
            s.wavefolder.symmetry = std::clamp(baseWavefoldSym + modOffset[(size_t) LFOTarget::WavefolderSym] * 0.5, -1.0, 1.0);
        if (tActive[(size_t) LFOTarget::WavefolderMix])
            s.wavefolder.mix = std::clamp(baseWavefoldMix + modOffset[(size_t) LFOTarget::WavefolderMix] * 0.5, 0.0, 1.0);
        if (tActive[(size_t) LFOTarget::DistortionMix])
            s.distortion.mix = std::clamp(baseDistMix + modOffset[(size_t) LFOTarget::DistortionMix] * 0.5, 0.0, 1.0);
        if (tActive[(size_t) LFOTarget::BitcrushBits])
            s.bitcrusher.bits = (double) juce::roundToInt(std::clamp(baseBits + modOffset[(size_t) LFOTarget::BitcrushBits] * 8.0, 1.0, 16.0));
        if (tActive[(size_t) LFOTarget::BitcrushRate])
            s.bitcrusher.rate = (double) juce::roundToInt(std::clamp(baseRate + modOffset[(size_t) LFOTarget::BitcrushRate] * 25.0, 1.0, 50.0));
        if (tActive[(size_t) LFOTarget::ChorusRate])
            s.chorus.rate = std::clamp(baseChorusRate + modOffset[(size_t) LFOTarget::ChorusRate] * 2.0, 0.1, 5.0);
        if (tActive[(size_t) LFOTarget::ChorusMix])
            s.chorus.mix = std::clamp(baseChorusMix + modOffset[(size_t) LFOTarget::ChorusMix] * 0.5, 0.0, 1.0);
        if (tActive[(size_t) LFOTarget::DelayFeedback])
            s.delay.feedback = std::clamp(baseDelayFb + modOffset[(size_t) LFOTarget::DelayFeedback] * 0.4, 0.0, 0.95);
        if (tActive[(size_t) LFOTarget::ReverbRoom])
            s.reverb.roomSize = std::clamp(baseReverbRoom + modOffset[(size_t) LFOTarget::ReverbRoom] * 0.5, 0.0, 1.0);
        if (tActive[(size_t) LFOTarget::ReverbDamp])
            s.reverb.damping = std::clamp(baseReverbDamp + modOffset[(size_t) LFOTarget::ReverbDamp] * 0.5, 0.0, 1.0);
        if (tActive[(size_t) LFOTarget::PhaserRate])
            s.phaser.rate = std::clamp(basePhaserRate + modOffset[(size_t) LFOTarget::PhaserRate] * 2.0, 0.05, 5.0);
        if (tActive[(size_t) LFOTarget::PhaserDepth])
            s.phaser.depth = std::clamp(basePhaserDepth + modOffset[(size_t) LFOTarget::PhaserDepth] * 0.5, 0.0, 1.0);
        if (tActive[(size_t) LFOTarget::PhaserFeedback])
            s.phaser.feedback = std::clamp(basePhaserFb + modOffset[(size_t) LFOTarget::PhaserFeedback] * 0.4, 0.0, 0.95);
        if (tActive[(size_t) LFOTarget::PhaserMix])
            s.phaser.mix = std::clamp(basePhaserMix + modOffset[(size_t) LFOTarget::PhaserMix] * 0.5, 0.0, 1.0);
    };

    for (int sample = 0; sample < numSamples; ++sample)
    {
        // Poly-glide: the pitch ratio glides toward the target (== target once finished /
        // when glide is off). Oscillator frequencies are (re)applied every sample so both
        // the glide and the frequency modulation take effect.
        const double ratio = glideRatio.getNextValue();
        // Pitch bend (22.2): the smoothed semitones become a factor only while the ramp runs; at
        // rest bendMul stands (exactly 1 in the centre). The SAMPLER's rate follows it here too.
        if (bendSemis.isSmoothing())
        {
            bendMul = std::pow(2.0, bendSemis.getNextValue() / 12.0);
            sampler.setPitchBend(bendMul);
        }
        // GRAIN follows the same glided ratio (both modes; a new grain reads it at spawn time).
        grain.setPitchFactor(grainZoneFactor * ratio * bendMul);
        grain.setNoteHz(ratio * kC4Hz * bendMul);

        // Modulation sources this sample. lfo.process() advances the shared LFO ONCE (its
        // value feeds both the implicit LFO routing and any slot whose source is LFO 1).
        // envelope.process() advances the ADSR ONCE here and is REUSED for the amplitude
        // gain below — it must NOT be advanced again this sample. Velocity is constant.
        float lfoVals[kNumLFOs];
        const float gFrac = (float) (sample + 1) / (float) numSamples;   // 20.1: a GLOBAL LFO's value is
        for (int i = 0; i < kNumLFOs; ++i)                                  // ramped across the block
            lfoVals[i] = globalLfo[i] ? globalLfoPrev[i] + (globalLfoVal[i] - globalLfoPrev[i]) * gFrac
                                      : lfos[i].process();
        const float envValue = envelope.process();
        const float gateG    = bypassGate.getNextValue();   // advanced every sample (ADSR-bypass gain + voice-free)
        // Envelope as a mod SOURCE is gated by the ENVELOPE module enable, so a source is
        // only active when its module is on — the same rule as the LFOs (silent when off).
        // (envValue itself still drives the amplitude gain below regardless, per Story 2.4.)
        const float envSource = adsrOn ? envValue : 0.0f;
        // Fill by ModSource index: Envelope + Velocity fixed, each LFO into its mapped source.
        std::array<float, ModMatrixConfig::kNumSources> srcVals {};
        srcVals[(size_t) ModSource::Envelope] = envSource;
        srcVals[(size_t) ModSource::Velocity] = noteVelocity;
        for (int i = 0; i < kNumLFOs; ++i) srcVals[(size_t) kLfoSourceIdx[i]] = lfoVals[i];
        srcVals[(size_t) ModSource::ChaosX] = chaosSrc[0];   // global attractor, block-constant
        srcVals[(size_t) ModSource::ChaosY] = chaosSrc[1];   // (0 when CHAOS is off)
        srcVals[(size_t) ModSource::ModWheel] = modWheel.getNextValue();   // 22.2: exactly the target at rest

        // Sum the explicit matrix slots into the per-target offset + the per-OSC offsets
        // (LFOs are just sources now).
        modMatrixAccumulate(modSlots, modMatrixOn, srcVals, modOffset, oscOffset);

        // Pitch: 2^offset octaves (offset 0 => ×1 = unchanged). The GLOBAL ("Alle OSC") FREQ routing
        // and each oscillator's OWN per-OSC FREQ offset SUM in octave space; the total is CLAMPED to
        // ±kMaxPitchOct so many stacked slots can't drive the pitch into absurd, aliased territory
        // (every other FREQ-like target already clamps to its range). Small/single routings unaffected.
        constexpr double kMaxPitchOct = 4.0;   // ±4 octaves ceiling on summed FREQ modulation
        const double gPitch = modOffset[(size_t) LFOTarget::Frequency];   // global "Alle OSC" octaves
        // Pitch envelope: one-shot 1→0 sweep, applied as a pitch multiplier to all
        // pitched generators (osc/wavetable/sub; the plucked Karplus string is excluded).
        const double pitchEnvMul = pitchEnvOn
                                       ? std::pow(2.0, (pitchEnvAmount / 12.0) * pitchEnv.process())
                                       : 1.0;
        double oscF[3];   // this sample's undetuned OSC frequencies (21.15: RATIO reads DEST's)
        // The GLOBAL octaves modulate EVERY pitched generator (osc + wavetable + sub); each oscillator
        // adds its own per-OSC offset, the wavetable its own WT-Freq offset, both clamped after summing.
        for (int i = 0; i < 3; ++i)
        {
            const double oct = std::clamp(gPitch + oscOffset.pitch[i], -kMaxPitchOct, kMaxPitchOct);
            const double f = baseFrequencies[i] * ratio * std::pow(2.0, oct) * pitchEnvMul * bendMul;
            oscF[i] = f;
            if (! pairAct[i])
            {
                oscillators[i].setFrequency(f);
                continue;
            }
            // 21.2: the pair sits DUAL x x apart, half below and half above the played pitch - the fade
            // moves pitch and level together (x = 0: instance 1 exactly at f).
            float& fd = pairFade[i];
            pairFading[i] = pairOn[i] ? fd < 1.0f : fd > 0.0f;
            if (pairFading[i])
                fd = pairOn[i] ? std::min(1.0f, fd + pairFadeStep) : std::max(0.0f, fd - pairFadeStep);
            if (dualModOn && pairOn[i])
            {
                const double gDual = tActive[(size_t) LFOTarget::OscDual] ? modOffset[(size_t) LFOTarget::OscDual] : 0.0;
                pairCents[i] = OscMod::dualCents(dualBaseCents[i], gDual, oscOffset.dual[i]);
            }
            if (pairOn[i])
                pairHoldCents[i] = pairCents[i];
            if (pairFading[i] || dualModOn)
            {
                pairX[i]   = (double) fd * std::min(1.0, pairCents[i] / kDualRampCents);
                pairMul[i] = std::pow(2.0, pairCents[i] * pairX[i] / 2400.0);
            }
            pairF0[i] = f;
            oscillators[i].setFrequency(f / pairMul[i]);
            dual[i].setFrequency(f * pairMul[i]);
        }
        const double wtOct = std::clamp(gPitch + modOffset[(size_t) LFOTarget::WavetableFreq], -kMaxPitchOct, kMaxPitchOct);
        wavetable.setFrequency(baseWtFreq * ratio * std::pow(2.0, wtOct) * pitchEnvMul * bendMul);
        // 21.15 CROSS MOD RATIO: the consumed SRC runs at DEST x ratio instead of its own FREQ. DEST's
        // frequency already holds glide, bend, pitch env and the global pitch, so none is applied again;
        // only the SRC's OWN matrix pitch rides on top (a ratio sweep). After the loop, as DEST may have
        // the higher index; the pair's fade has run there and must not run twice.
        if (mixRatioDrivesSrc(mixModeOn, mixMode, a, b, mixRatio))
        {
            const double ownOct = a == 3 ? modOffset[(size_t) LFOTarget::WavetableFreq] : oscOffset.pitch[a];
            const double fs = oscF[b] * mixRatioFactor(mixRatio) * std::pow(2.0, std::clamp(ownOct, -kMaxPitchOct, kMaxPitchOct));
            if (a == 3)
                wavetable.setFrequency(fs);
            else if (! pairAct[a])
                oscillators[a].setFrequency(fs);
            else
            {
                pairF0[a] = fs;
                oscillators[a].setFrequency(fs / pairMul[a]);
                dual[a].setFrequency(fs * pairMul[a]);
            }
        }
        subOsc.setFrequency(baseFrequencies[0] * ratio * subMul
                            * std::pow(2.0, std::clamp(gPitch, -kMaxPitchOct, kMaxPitchOct)) * pitchEnvMul * bendMul);

        // GENERATOR-target modulation (pre-pan, applied to the shared generators ONCE). The FX-target
        // modulation moved into applyFxMods() above and runs per channel strip in the chain loop below.
        if (tActive[(size_t) LFOTarget::WavetablePosition])
            wavetable.setPosition(std::clamp(basePos + modOffset[(size_t) LFOTarget::WavetablePosition] * 0.5, 0.0, 1.0));
        if (tActive[(size_t) LFOTarget::SubLevel])
            subOsc.setAmplitude(std::clamp(baseSubLevel + modOffset[(size_t) LFOTarget::SubLevel] * 0.5, 0.0, 1.0));
        if (tActive[(size_t) LFOTarget::NoiseLevel])
            noise.setAmplitude(std::clamp(baseNoiseAmp + modOffset[(size_t) LFOTarget::NoiseLevel] * 0.5, 0.0, 1.0));
        if (tActive[(size_t) LFOTarget::SamplerLevel])
            sampler.setLevel(std::clamp(baseSamplerLevel + modOffset[(size_t) LFOTarget::SamplerLevel] * 0.5, 0.0, 2.0));   // 12.14: AMP reaches 2
        // GRAIN (17.1): a new grain reads these at spawn time; grains in flight keep theirs.
        // POS additive (±half the zone), SIZE exponential (±2 octaves of length), PITCH centre
        // ±24 semitones (quantised with the spread inside the engine), AMP additive like the others.
        if (tActive[(size_t) LFOTarget::GrainPosition])
            grain.setPosition(std::clamp(baseGrainPos + modOffset[(size_t) LFOTarget::GrainPosition] * 0.5, 0.0, 1.0));
        if (tActive[(size_t) LFOTarget::GrainSize])
            grain.setSizeMs(std::clamp(baseGrainSize * std::exp2(modOffset[(size_t) LFOTarget::GrainSize] * 2.0), 5.0, 300.0));
        if (tActive[(size_t) LFOTarget::GrainPitch])
            grain.setPitchCenter(modOffset[(size_t) LFOTarget::GrainPitch] * 24.0);
        if (tActive[(size_t) LFOTarget::GrainAmp])
            grain.setLevel(std::clamp(baseGrainLevel + modOffset[(size_t) LFOTarget::GrainAmp] * 0.5, 0.0, 1.0));
        if (tActive[(size_t) LFOTarget::KarplusAmp])
            karplus.setAmplitude(std::clamp(baseKarplusAmp + modOffset[(size_t) LFOTarget::KarplusAmp] * 0.5, 0.0, 1.0));
        if (tActive[(size_t) LFOTarget::KarplusDamping])
            karplus.setDamping(std::clamp(baseKarplusDamp + modOffset[(size_t) LFOTarget::KarplusDamping] * 0.5, 0.0, 1.0));
        if (tActive[(size_t) LFOTarget::KarplusStretch])
            karplus.setStretch(std::clamp(baseKarplusStr + modOffset[(size_t) LFOTarget::KarplusStretch] * 0.5, 0.0, 1.0));
        if (tActive[(size_t) LFOTarget::PitchEnvAmount])
            pitchEnvAmount = std::clamp(basePitchEnvAmt + modOffset[(size_t) LFOTarget::PitchEnvAmount] * 24.0, -48.0, 48.0);
        if (tActive[(size_t) LFOTarget::WavetableAmp])
            wavetable.setAmplitude(std::clamp(baseWtAmp + modOffset[(size_t) LFOTarget::WavetableAmp] * 0.5, 0.0, 1.0));
        if (tActive[(size_t) LFOTarget::WavetableVoices])
            wavetable.setUnisonCount(juce::roundToInt(std::clamp(baseWtVoices + modOffset[(size_t) LFOTarget::WavetableVoices] * 3.0, 1.0, 7.0)));
        if (tActive[(size_t) LFOTarget::WavetableDetune])
            wavetable.setDetuneAmount(std::clamp(baseWtDetune + modOffset[(size_t) LFOTarget::WavetableDetune] * 50.0, 0.0, 100.0));
        if (tActive[(size_t) LFOTarget::WavetableFeedback])
            wavetable.setFeedback(std::clamp(baseWtFb + modOffset[(size_t) LFOTarget::WavetableFeedback] * 0.5, 0.0, 1.0));
        if (tActive[(size_t) LFOTarget::SubFeedback])
            subOsc.setFeedback(std::clamp(baseSubFb + modOffset[(size_t) LFOTarget::SubFeedback] * 0.5, 0.0, 1.0));

        // Detune: base + GLOBAL ("Alle OSC") offset + this OSC's OWN offset. Only re-applied when a
        // detune routing exists (else the base set by applyToVoice stands — no per-sample writes).
        if (tActive[(size_t) LFOTarget::OscDetune] || anyOscDetune)
        {
            const double gDetune = tActive[(size_t) LFOTarget::OscDetune]
                                       ? modOffset[(size_t) LFOTarget::OscDetune] : 0.0;
            for (int i = 0; i < 3; ++i)   // 21.12: OscMod is the scaling the OSC wave view draws with
            {
                const double c = OscMod::detuneCents(baseDetune[(size_t) i], gDetune, oscOffset.detune[i]);
                oscillators[i].setDetuneAmount(c);
                if (pairAct[i]) dual[i].setDetuneAmount(c);   // 21.2
            }
        }
        // Self-FM feedback: base + GLOBAL ("Alle OSC") offset + this OSC's OWN offset (per-OSC + global).
        if (tActive[(size_t) LFOTarget::OscFeedback] || anyOscFeedback)
        {
            const double gFb = tActive[(size_t) LFOTarget::OscFeedback]
                                   ? modOffset[(size_t) LFOTarget::OscFeedback] : 0.0;
            for (int i = 0; i < 3; ++i)
            {
                const double fb = OscMod::feedback(baseFeedback[(size_t) i], gFb, oscOffset.feedback[i]);
                oscillators[i].setFeedback(fb);
                if (pairAct[i]) dual[i].setFeedback(fb);   // 21.2
            }
        }
        // ROUND (21.11): base + GLOBAL ("Alle OSC") offset + this OSC's OWN offset, like FB.
        if (tActive[(size_t) LFOTarget::OscRound] || anyOscRound)
        {
            const double gRound = tActive[(size_t) LFOTarget::OscRound]
                                      ? modOffset[(size_t) LFOTarget::OscRound] : 0.0;
            for (int i = 0; i < 3; ++i)
            {
                const double rd = OscMod::round(baseRound[(size_t) i], gRound, oscOffset.round[i]);
                oscillators[i].setRound(rd);
                if (pairAct[i]) dual[i].setRound(rd);   // 21.2
            }
        }
        // Unison voice count: base + GLOBAL ("Alle OSC") + per-OSC offset (stepped 1..7, rounded).
        if (tActive[(size_t) LFOTarget::OscVoices] || anyOscVoices)
        {
            const double gVoices = tActive[(size_t) LFOTarget::OscVoices]
                                       ? modOffset[(size_t) LFOTarget::OscVoices] : 0.0;
            for (int i = 0; i < 3; ++i)
            {
                const int n = OscMod::voices(baseVoices[(size_t) i], gVoices, oscOffset.voices[i]);
                oscillators[i].setUnisonCount(n);
                if (pairAct[i]) dual[i].setUnisonCount(n);   // 21.2
            }
        }

        // Mix oscillators according to the mix mode. When Mix-Mode is disabled (Story 2.4)
        // the OSCs are summed plainly, regardless of the selected mode.
        // Epic 5: A/B are user-selectable operands (0..2 => OSC 1/2/3); the third OSC
        // (o = 3-a-b) is summed plainly. 21.14: A = 3 => WAVETABLE - its own branch (wtConsumed)
        // emits all three OSCs with DEST modulated, so there is no "third OSC" there. Defaults A=0,B=1,o=2 == the prior fixed OSC1<->OSC2.
        // EVERY oscillator is advanced exactly once per sample in every branch (no phase drift);
        // a==b falls back to plain additive so no oscillator is advanced twice.
        // Per-oscillator AMP (tremolo) gain: 1.0 unless a per-OSC AMP slot is routed to this OSC,
        // in which case the same (1+v)*0.5 map used by the global "Alle OSC" amplitude applies to
        // THIS oscillator's sample before it enters the mix. (Global "Alle OSC" stays post-mix.)
        float oscGain[3];
        for (int i = 0; i < 3; ++i)
            oscGain[i] = oscAmpActive[i] ? std::clamp((1.0f + (float) oscOffset.amp[i]) * 0.5f, 0.0f, 1.0f)
                                         : 1.0f;   // clamp: stacked AMP slots must not boost >1 or invert phase

        // The WAVETABLE as SRC is pulled ONCE here, before the mix (oversampled: per step, further down).
        const float wtMod = wtConsumed && ! pairOversampled ? wavetable.nextSample() : 0.0f;

        // Mix the generators into the per-channel bus via each generator's PAN (Epic 10). Every
        // generator is still advanced EXACTLY once per sample (no phase drift). For nCh==1 every pan
        // gain is 1.0, so channel[0] == the old mono mixedSample (byte-identical).
        // Auto-pan: re-derive the per-generator pan gains from base pan + modulation this sample.
        // OSC pan = base + GLOBAL ("Alle OSC", modOffset[OscPan]) + this OSC's own offset (oscOffset.pan).
        if (panMod)
        {
            const double gPan = modOffset[(size_t) LFOTarget::OscPan];   // "Alle OSC" global pan
            for (int g = 0; g < kNumBasePanGenerators; ++g)
            {
                double p = generatorPan[(size_t) g];
                if      (g <= PanOsc3)        p += gPan + oscOffset.pan[(size_t) g];
                else if (g == PanSub)         p += modOffset[(size_t) LFOTarget::SubPan];
                else if (g == PanNoise)       p += modOffset[(size_t) LFOTarget::NoisePan];
                else if (g == PanKarplus)     p += modOffset[(size_t) LFOTarget::KarplusPan];
                else if (g == PanWavetable)   p += modOffset[(size_t) LFOTarget::WavetablePan];
                else if (g == PanSamplerL || g == PanSamplerR)
                                              p += modOffset[(size_t) LFOTarget::SamplerPan];   // both sub-sources move together
                else if (g == PanGrainL || g == PanGrainR)
                                              p += modOffset[(size_t) LFOTarget::GrainPan];     // 17.1: same, for the cloud's pair
                effPan[g] = (float) std::clamp(p, -1.0, 1.0);
                positionToGains(effPan[g], nCh, curGains[g]);
            }
        }

        // OSC DUAL (21.2): the fade, the blend factor x (fade x the DUAL ramp over 0..1 ct), the two
        // gains and - while it fades or a routing moves it - the placement, all per sample.
        bool pairPlaced = false;
        if (anyPair)
        {
            const double gWidth = tActive[(size_t) LFOTarget::OscWidth] ? modOffset[(size_t) LFOTarget::OscWidth] : 0.0;
            const double gPan   = modOffset[(size_t) LFOTarget::OscPan];
            for (int i = 0; i < 3; ++i)
            {
                if (! pairAct[i])
                    continue;
                const bool fading = pairFading[i];   // the fade advanced with the frequency above
                const double x = pairX[i];
                pairG1[i] = (float) (1.0 + x * (kInvSqrt2 - 1.0));
                pairG2[i] = (float) (x * kInvSqrt2);
                if (nCh > 1 && (fading || panMod || dualModOn))
                {
                    const double w = widthModOn ? OscMod::width(dualBaseWidth[i], gWidth, oscOffset.width[i]) : dualBaseWidth[i];
                    const double base = generatorPan[(size_t) (PanOsc1 + i)];
                    const double centre = panMod ? std::clamp(base + gPan + oscOffset.pan[i], -1.0, 1.0) : base;
                    placePair(i, centre, w * x);
                    pairPlaced = true;
                }
            }
        }
        // HRTF auto-pan: refresh each generator's HRIR kernel a few times per block (every 64
        // samples) — cheap enough, smooth enough, and far below per-sample cost (128-tap reselect).
        if (hrtfMode && (panMod || pairPlaced) && (sample & 63) == 0)
            setHrtfPans();

        float channel[kMaxOutChannels] = {};
        float rest[kMaxOutChannels] = {};   // 21.16: what waits for the oversampled pair's filter
        float* bus = channel;
        auto addPanned = [&] (float s, int gen)
        {
            if (binauralMode)   // 10.3: per-generator ITD/ILD/head-shadow render to L/R (headphones 3D)
            {
                const auto o = binaural[(size_t) gen].process(s, effPan[gen]);
                bus[0] += o.l; bus[1] += o.r;
            }
            else if (hrtfMode)  // 10.3: per-generator HRIR convolution → measured L/R (Kunstkopf 3D)
            {
                const auto o = hrtf[(size_t) gen].process(s, effPan[gen]);
                bus[0] += o.l; bus[1] += o.r;
            }
            else
                for (int c = 0; c < nCh; ++c) bus[c] += s * curGains[gen][c];
        };

        // OSC DUAL (21.2): an oscillator whose pair sounds emits two sources - instance 1 on its own
        // entry, instance 2 on the B entry, each with its blend gain. Without a pair: exactly as before.
        auto addOsc = [&] (int i)
        {
            if (! pairAct[i])
            {
                addPanned(oscillators[i].nextSample() * oscGain[i], PanOsc1 + i);
                return;
            }
            const float s1 = oscillators[i].nextSample(), s2 = dual[i].nextSample();
            addPanned(s1 * pairG1[i] * oscGain[i], PanOsc1 + i);
            addPanned(s2 * pairG2[i] * oscGain[i], PanOsc1B + i);
        };
        // A modulator's pair is summed (centred, each 1/sqrt2 at full blend): the summed pair beats, so the
        // FM / ring depth swings at the DUAL rate - but it does not jump when the pair starts.
        auto modulatorOf = [&] (int i)
        {
            if (! pairAct[i])
                return oscillators[i].nextSample() * oscGain[i];
            const float s1 = oscillators[i].nextSample(), s2 = dual[i].nextSample();
            return (s1 * pairG1[i] + s2 * pairG2[i]) * oscGain[i];
        };

        if (pairOversampled)
        {
            // 21.16: the pair in 8 steps, with this sample's frequencies and gains held. FM and
            // RingMod couple on every step and only what is emitted is filtered - never the modulator.
            // Gain and pan follow the filter.
            const bool fm = mixMode == MixMode::FM, sync = mixMode == MixMode::Sync;
            const bool srcTwin = a != 3 && pairAct[a], destTwin = pairAct[b];
            const double srcHz = a == 3 ? wavetable.getFrequency() : srcTwin ? pairF0[a] : oscillators[a].getFrequency();
            constexpr int n = PairOversampling::kFactor;
            Oscillator::Steps s1 {}, s2 {};
            const PairOversampling::StepTiming free;
            PairOversampling::StepTiming synced;
            double fmOffsets[n];
            float ring[n];
            if (a == 3)
            {
                if (! sync) wavetable.renderSteps(s1);   // in SYNC it is heard, at the host rate (further down)
            }
            else
            {
                oscillators[a].renderSteps(free, 0.0, nullptr, s1);
                if (srcTwin) dual[a].renderSteps(free, 0.0, nullptr, s2);
            }
            for (int j = 0; j < n; ++j)
            {
                const auto k = (size_t) j;
                fmOffsets[j] = 0.0;
                ring[j] = 1.0f;
                if (sync)
                {
                    srcDecimator[0].push(j, s1[k]);
                    srcDecimator[1].push(j, s2[k]);
                    double alpha = 0.0;
                    if (syncOn && clockWrapped(srcHz, alpha))
                        synced.restartAfter(j, alpha);
                    continue;
                }
                const float mod = a == 3 ? s1[k]   // as modulatorOf
                                         : (srcTwin ? s1[k] * pairG1[a] + s2[k] * pairG2[a] : s1[k]) * oscGain[a];
                if (fm) fmOffsets[j] = mod * srcHz * 2.0;
                else    ring[j] = mod * 2.0f;
            }
            oscillators[b].renderSteps(synced, 0.0, fm ? fmOffsets : nullptr, s1);
            if (destTwin) dual[b].renderSteps(synced, kPairStartPhase, fm ? fmOffsets : nullptr, s2);
            for (int j = 0; j < n; ++j)
            {
                destDecimator[0].push(j, ring[j] * s1[(size_t) j]);
                destDecimator[1].push(j, ring[j] * s2[(size_t) j]);
            }
            auto emit = [&] (PairOversampling::Decimator* d, int i)
            {
                const float s1 = d[0].pull();
                if (! pairAct[i])
                {
                    addPanned(s1 * oscGain[i], PanOsc1 + i);
                    return;
                }
                addPanned(s1 * pairG1[i] * oscGain[i], PanOsc1 + i);
                addPanned(d[1].pull() * pairG2[i] * oscGain[i], PanOsc1B + i);
            };
            if (sync && a != 3) emit(srcDecimator, a);
            emit(destDecimator, b);
            bus = rest;   // everything from here on is delayed to match
            for (int i = 0; i < 3; ++i)
                if (i != a && i != b)
                    addOsc(i);
        }
        else if (wtConsumed)
        {
            // 21.14: the WAVETABLE modulates DEST. Its LEVEL is the depth (the OSC rule: offset =
            // sample x its own frequency x 2), no per-OSC AMP gain and no DUAL on the modulator. All
            // three OSCs are emitted in ascending order with DEST in place, so FM at LEVEL 0 is the
            // additive sum bit for bit. A DEST pair takes the same offset / product as above.
            const bool fm = mixMode == MixMode::FM;
            const double fmOffset = fm ? wtMod * wavetable.getFrequency() * 2.0 : 0.0;
            for (int i = 0; i < 3; ++i)
            {
                if (i != b)
                    addOsc(i);
                else if (fm && ! pairAct[b])
                    addPanned(oscillators[b].nextSample(fmOffset) * oscGain[b], PanOsc1 + b);
                else if (fm)
                {
                    const float s1 = oscillators[b].nextSample(fmOffset), s2 = dual[b].nextSample(fmOffset);
                    addPanned(s1 * pairG1[b] * oscGain[b], PanOsc1 + b);
                    addPanned(s2 * pairG2[b] * oscGain[b], PanOsc1B + b);
                }
                else if (! pairAct[b])   // RingMod: WAVETABLE x DEST, panned by DEST
                    addPanned(wtMod * (oscillators[b].nextSample() * oscGain[b]) * 2.0f, PanOsc1 + b);
                else
                {
                    const float s1 = oscillators[b].nextSample(), s2 = dual[b].nextSample();
                    addPanned(wtMod * (s1 * pairG1[b] * oscGain[b]) * 2.0f, PanOsc1 + b);
                    addPanned(wtMod * (s2 * pairG2[b] * oscGain[b]) * 2.0f, PanOsc1B + b);
                }
            }
        }
        else if (mixModeOn && a != b && mixMode == MixMode::FM)
        {
            // FM: OSC A modulates OSC B's frequency; the third OSC is additive. The modulator (OSC A) is
            // consumed, not emitted → no pan; the carrier is panned by OSC B, the third OSC by its own pan.
            // 21.2: the FM offset uses OSC A's undetuned frequency; a carrier pair takes the same offset.
            const int o = 3 - a - b;
            float modulator = modulatorOf(a);
            double fmOffset = modulator * (pairAct[a] ? pairF0[a] : oscillators[a].getFrequency()) * 2.0;
            if (! pairAct[b])
                addPanned(oscillators[b].nextSample(fmOffset) * oscGain[b], PanOsc1 + b);
            else
            {
                const float s1 = oscillators[b].nextSample(fmOffset), s2 = dual[b].nextSample(fmOffset);
                addPanned(s1 * pairG1[b] * oscGain[b], PanOsc1 + b);
                addPanned(s2 * pairG2[b] * oscGain[b], PanOsc1B + b);
            }
            addOsc(o);
        }
        else if (mixModeOn && a != b && mixMode == MixMode::RingMod)
        {
            // Ring: OSC A × OSC B (product panned by OSC B), + the third OSC (own pan).
            // 21.2: a carrier pair multiplies each instance by the modulator, placed by its WIDTH.
            const int o = 3 - a - b;
            float sa = modulatorOf(a);
            if (! pairAct[b])
            {
                float sb = oscillators[b].nextSample() * oscGain[b];
                addPanned(sa * sb * 2.0f, PanOsc1 + b);
            }
            else
            {
                const float s1 = oscillators[b].nextSample(), s2 = dual[b].nextSample();
                addPanned(sa * (s1 * pairG1[b] * oscGain[b]) * 2.0f, PanOsc1 + b);
                addPanned(sa * (s2 * pairG2[b] * oscGain[b]) * 2.0f, PanOsc1B + b);
            }
            addOsc(o);
        }
        else
        {
            for (int i = 0; i < 3; ++i)   // no coupling - and SYNC: SRC and DEST both sound
                addOsc(i);
            double alpha = 0.0;
            if (syncOn && clockWrapped(a == 3 ? wavetable.getFrequency() : oscF[a], alpha))
            {
                oscillators[b].hardSync(alpha, 0.0);
                if (pairAct[b])
                    dual[b].hardSync(alpha, kPairStartPhase);
            }
        }

        // Noise + Karplus + wavetable + sub, each panned by its own generator pan.
        addPanned(noise.nextSample(),     PanNoise);
        addPanned(karplus.nextSample(),   PanKarplus);
        // 21.14: consumed as the CROSS MOD SRC -> a zero keeps its binaural / HRTF lines advancing.
        addPanned(wtConsumed ? 0.0f : wavetable.nextSample(), PanWavetable);
        addPanned(subOsc.nextSample(),    PanSub);
        {
            // SAMPLER (12.1): a stereo set renders as TWO panned sub-sources (own placement each);
            // in the single-channel modes it collapses to a level-true (L+R)/2 downmix instead.
            const auto sm = sampler.nextSample();
            if (nCh == 1)
                addPanned(0.5f * (sm.l + sm.r), PanSamplerL);
            else if (sampler.sourceIsStereo())
            {
                addPanned(sm.l, PanSamplerL);
                addPanned(sm.r, PanSamplerR);
            }
            else
                addPanned(sm.l, PanSamplerL);
        }
        {
            // GRAIN (17.1): the cloud on the same zone, same stereo rule, its own pan pair.
            const auto gr = grain.nextSample();
            if (nCh == 1)
                addPanned(0.5f * (gr.l + gr.r), PanGrainL);
            else if (sampler.sourceIsStereo())
            {
                addPanned(gr.l, PanGrainL);
                addPanned(gr.r, PanGrainR);
            }
            else
                addPanned(gr.l, PanGrainL);
        }

        if (pairOversampled)   // 21.16
            for (int c = 0; c < kMaxOutChannels; ++c)   // all of them: an output mode change finds no old tail
                channel[c] += restDelay[c].process(rest[c]);

        // Global "Alle OSC" amplitude (tremolo) — post-mix, same factor on every channel; and the
        // envelope gain (ADSR advanced once above; reused here, not re-advanced — bypass gate when off).
        const float ampGain = tActive[(size_t) LFOTarget::Amplitude]
                                  ? std::clamp((1.0f + (float) modOffset[(size_t) LFOTarget::Amplitude]) * 0.5f, 0.0f, 1.0f)
                                  : 1.0f;
        const float envGain = (adsrOn ? envValue : gateG);

        // COMB (21.17): one pitch and one DAMP per voice. It follows the note like the oscillators do -
        // GLIDE, bend, PITCH ENV and the "Alle OSC" FREQ modulation - so its teeth stay on the harmonics.
        if (comb.isEnabled())
        {
            if (combTuneNow != baseCombTune)
            {
                combTuneNow += combTuneCoeff * (baseCombTune - combTuneNow);
                if (std::abs(combTuneNow - baseCombTune) < 1.0e-4) combTuneNow = baseCombTune;
            }
            const double oct = std::clamp(gPitch, -kMaxPitchOct, kMaxPitchOct) + combTuneNow / 12.0 + modOffset[(size_t) LFOTarget::CombTune] * 4.0;
            const double damp = tActive[(size_t) LFOTarget::CombDamp]
                                    ? std::clamp(baseCombDamp + modOffset[(size_t) LFOTarget::CombDamp] * 0.5, 0.0, 1.0)
                                    : baseCombDamp;
            combTuning.set(ratio * CombTuning::kReferenceHz * bendMul * pitchEnvMul * std::pow(2.0, oct), damp, currentSampleRate);
        }
        else
            combTuneNow = baseCombTune;   // switched on later: at the knob, no slide from an old value

        // VOCODER (21.19): the word's band levels and its sibilance at this sample - one read for all strips.
        const float* wordLevels = vocoderOn ? word->levelsAt (startSample + sample) : nullptr;
        const float  wordHiss   = vocoderOn ? word->sibilanceAt (startSample + sample) : 0.0f;

        // Per-channel effect chain: each panned channel runs its OWN strip. nCh==1 → strip 0 only, the
        // exact chain + order as before. Wavefold → amp → comb (21.17) → filter → formant → vocoder (21.19) → envelope
        // → dist → bitcrush → phaser → chorus → delay → reverb → clamp. FX modulation (applyFxMods) is applied per strip.
        for (int ch = 0; ch < nCh; ++ch)
        {
            applyFxMods(strips[(size_t) ch]);
            auto& st = strips[(size_t) ch];
            float x = channel[ch];
            x = st.wavefolder.process(x);
            x *= ampGain;
            if (st.comb.isEnabled())
                x = st.comb.process(x, combTuning);
            x = st.filter.process(x);
            x = st.formant.process(x);
            if (vocoderOn)
                x = st.vocoder.process(x, *word->coeffs, wordLevels, wordHiss);
            x *= envGain;
            x = st.distortion.process(x);
            x = st.bitcrusher.process(x);
            x = st.phaser.process(x);
            x = st.chorus.process(x);
            x = st.delay.process(x);
            x = st.reverb.process(x);
            channel[ch] = std::clamp(x, -1.0f, 1.0f);
        }

        // Output write: mono → both channels (today); stereo-pan → L/R (channels beyond nCh reuse the last).
        // accentGain scales the whole note here (15.2) — one multiply, every output mode covered.
        const int nOut = outputBuffer.getNumChannels();
        if (nCh == 1)
            for (int c = 0; c < nOut; ++c)
                outputBuffer.addSample(c, startSample + sample, accentGain * channel[0]);
        else
            for (int c = 0; c < nOut; ++c)
                outputBuffer.addSample(c, startSample + sample, accentGain * channel[std::min(c, nCh - 1)]);

        // Free the voice when its amplitude source has fully decayed: ADSR reaching Idle (envelope
        // on), else the fast bypass gate reaching 0 (envelope off) — so a released note stops in
        // ~10 ms instead of hanging for the envelope's release time at full gain.
        const bool voiceIdle = adsrOn ? (envelope.getStage() == AdsrEnvelope::Stage::Idle)
                                      : (gateG <= 0.0f && ! bypassGate.isSmoothing());
        if (voiceIdle)
        {
            grain.reset();   // 17.1: the envelope is at zero — drop the pool silently, so a later
                             // note on this voice does not resume stale grains of the old material
            sampler.silence();   // and the recording ends with it, leaving nothing for the next attack
            clearCurrentNote();
            noteOn = false;
            break;
        }
    }

    // Restore the knob values (applyToVoice resets them next block anyway)
    for (int i = 0; i < 3; ++i)
        oscillators[i].setFrequency(baseFrequencies[i]);
    wavetable.setFrequency(baseWtFreq);
    wavetable.setPosition(basePos);
    sampler.setLevel(baseSamplerLevel);   // Story 12.1
    grain.setPosition(baseGrainPos);      // Story 17.1
    grain.setSizeMs(baseGrainSize);
    grain.setLevel(baseGrainLevel);
    grain.setPitchCenter(0.0);
    filter.setCutoff(baseCutoff);
    filter.setResonance(baseReso);
    filter.setDrive(baseFilterDrive);   // 21.1
    comb.feedback = baseCombFb;         // 21.17
    comb.mix = baseCombMix;
    formant.vowel = baseVowel;
    wavefolder.drive = baseFold;
    delay.time = baseDelayTime;
    delay.mix = baseDelayMix;
    reverb.mix = baseReverbMix;
    chorus.depth = baseChorusDep;
    distortion.drive = baseDistDrive;
    bitcrusher.mix = baseCrushMix;
    subOsc.setAmplitude(baseSubLevel);
    for (int i = 0; i < 3; ++i) oscillators[i].setDetuneAmount(baseDetune[(size_t) i]);
    for (int i = 0; i < 3; ++i) oscillators[i].setRound(baseRound[(size_t) i]);   // 21.11
    for (int i = 0; i < 3; ++i)   // 21.2: the pairs that sounded this block, likewise
        if (pairAct[i])
        {
            dual[i].setFrequency(baseFrequencies[i]);
            dual[i].setDetuneAmount(baseDetune[(size_t) i]);
            dual[i].setRound(baseRound[(size_t) i]);
        }
}
