#include "PatchEngine.h"
#include "../DSP/SyncDivision.h"

PatchEngine::PatchEngine (juce::AudioProcessorValueTreeState& apvts, const juce::String& idPrefix)
{
    p.resolve (apvts, idPrefix);

    for (int i = 0; i < 8; ++i)
        synth.addVoice (new SynthVoice());
    synth.addSound (new SynthSound());

    // Choke groups (Story 12.7) need sibling access: a voice knows only its own note, so a closed
    // hi-hat could never reach the open one ringing in another voice. Build the roster ONCE here —
    // the voice list never changes afterwards — and hand every voice a pointer to it. The roster is
    // read-only on the audio thread; the synthesiser stays the sole owner of the voices.
    voiceRoster.reserve ((size_t) synth.getNumVoices());
    for (int i = 0; i < synth.getNumVoices(); ++i)
        if (auto* v = dynamic_cast<SynthVoice*> (synth.getVoice (i)))
            voiceRoster.push_back (v);
    for (auto* v : voiceRoster)
    {
        v->setVoicePeers (&voiceRoster);
        v->setEngine (this);   // 21.4: a skipped (idle) voice pulls the block push at note-on
    }
    // GRAIN (17.1): one random stream per voice — golden-ratio multiples spread the xorshift seeds
    // apart, so a chord is several different clouds, not one cloud summed coherently (+6 dB).
    for (size_t i = 0; i < voiceRoster.size(); ++i)
        voiceRoster[i]->getGrain().seed (0x9E3779B9u * (uint32_t) (i + 1));
}

void PatchEngine::prepare (double sampleRate, int samplesPerBlock)
{
    synth.setCurrentPlaybackSampleRate (sampleRate);
    for (int i = 0; i < synth.getNumVoices(); ++i)
        if (auto* voice = static_cast<SynthVoice*> (synth.getVoice (i)))
        {
            voice->prepareToPlay (sampleRate, samplesPerBlock);
            voice->setGlideInfo (&glideInfo);   // poly-glide: shared per-block source ratios
        }

    // Pre-size the glide note lists so the audio thread never reallocates.
    glideHeld.reserve (128); glideLastChord.reserve (128);
    glideNewNotes.reserve (128); glideOffNotes.reserve (128); glideSrcScratch.reserve (128);
    glideRebuiltScratch.ensureSize (2048);   // RT: no per-block MidiBuffer growth

    for (auto& l : uiLfos) l.setSampleRate (sampleRate);
    vocoder.prepare (sampleRate, samplesPerBlock);   // 21.19
    vocoderRate = sampleRate > 0.0 ? sampleRate : 44100.0;
}

// VOCODER (21.19): one block of the layer's word. It speaks from its start when a key arrives
// while no key of the layer is held (release tails do not count - the SAMPLER clock's rule), at
// that key's sample; further keys join it mid-word. Off, MIX at 0, no set, or nothing that
// sounds: no analysis, and the voices pass their sound on untouched.
void PatchEngine::analyseVocoder (const juce::MidiBuffer& midi, int numSamples)
{
    const bool on = *p.vocoderOn > 0.5f && *p.vocoderMix > 0.0f;
    const bool live = on && *p.vocoderLive > 0.5f;   // 21.20: the voice at the input in place of the word
    const SampleSet* word = ! on || live ? nullptr : vocoderWordForTest != nullptr ? vocoderWordForTest : p.vocoderSource();
    const SampleZone* zone = word != nullptr ? word->zoneFor (60) : nullptr;

    // The bars' gains (21.20): a factor per band of the BANDS that run, made anew only when a gain
    // or BANDS moved.
    const int choice = std::clamp ((int) *p.vocoderBands, 0, Vocoder::kNumBandChoices - 1);
    {
        bool moved = choice != vocoderGainChoice;
        float db[Vocoder::kMaxBands];
        for (int j = 0; j < Vocoder::kMaxBands; ++j)
        {
            db[j] = p.vocoderGain[(size_t) j]->load();
            moved = moved || db[j] != vocoderGainSeen[j];
        }
        if (moved)
        {
            float factor[Vocoder::kMaxBands];
            for (int b = 0; b < Vocoder::kMaxBands; ++b)
            {
                const float bar = Vocoder::barGainDb (choice, b, db);
                factor[b] = bar == 0.0f ? 1.0f : std::pow (10.0f, bar / 20.0f);
            }
            vocoder.setBandGains (factor);
            std::copy (db, db + Vocoder::kMaxBands, vocoderGainSeen);
            vocoderGainChoice = choice;
        }
    }
    // FREEZE (21.20): a colour that was loaded is adopted; else the click takes what the bands
    // hold now. Followed also while the module is off, so off and on again keeps the colour.
    const bool freezeLit = *p.vocoderFreeze > 0.5f;
    if (const auto serial = heldSerial.load(); serial != heldAdopted.load())
    {
        float loaded[Vocoder::kMaxBands];
        for (int k = 0; k < Vocoder::kMaxBands; ++k) loaded[k] = heldLoaded[(size_t) k].load();
        const int loadedChoice = heldLoadedChoice.load();
        if (loadedChoice >= 0) vocoder.setHeld (loaded, loadedChoice);
        else if (freezeLit)    vocoder.hold();   // a file that is lit and brings no colour: what stands now (nothing, after a load)
        for (int k = 0; k < Vocoder::kMaxBands; ++k) heldCaptured[(size_t) k].store (vocoder.heldLevels()[k]);
        heldCapturedChoice.store (vocoder.heldBands());
        heldAdopted.store (serial);
    }
    else if (freezeLit && ! vocoderWasFrozen)
    {
        vocoder.hold();
        for (int k = 0; k < Vocoder::kMaxBands; ++k) heldCaptured[(size_t) k].store (vocoder.heldLevels()[k]);
        heldCapturedChoice.store (vocoder.heldBands());
    }
    vocoderWasFrozen = freezeLit;

    // Which keys are held: a list of the clock's own, kept from the notes as they pass (key down,
    // or up and held by the pedal) - also while VOCODER is off, so it is right when it comes on.
    // The voices correct it as each block starts: what they hold is on the list, and when none of
    // them holds anything the list is empty (a panic, a preset, a note-off that never came). A
    // key whose voice was stolen stays on it - the key is still down. The HOLD drone's key is
    // down for good and holds nothing open; a lane's note keeps its lane 'running'.
    auto channelOf = [] (const SynthVoice& v)
    {
        for (int ch = 1; ch <= 16; ++ch) if (v.isPlayingChannel (ch)) return ch;
        return 0;
    };
    auto isLane = [this] (int ch) { return ch >= 1 && ch <= 16 && ((vocoderPatternMask >> ch) & 1u) != 0; };
    int sounding = 0, voicesHeld = 0;
    bool laneSounds = false;
    for (auto* v : voiceRoster)
        if (v->isVoiceActive())
        {
            ++sounding;
            if (! (v->isKeyDown() || v->isSustainPedalDown())) continue;
            const int ch = channelOf (*v), note = v->getCurrentlyPlayingNote();
            if (ch == 0 || note < 0 || note > 127) continue;
            if (ch != vocoderDroneChannel) ++voicesHeld;
            if (isLane (ch)) laneSounds = true;
        }
    if (voicesHeld == 0)
        for (auto& c : vocoderKeys) { c.down.reset(); c.pedalled.reset(); }
    else
        for (auto* v : voiceRoster)
            if (v->isVoiceActive() && (v->isKeyDown() || v->isSustainPedalDown()))
            {
                const int ch = channelOf (*v), note = v->getCurrentlyPlayingNote();
                if (ch == 0 || note < 0 || note > 127) continue;
                auto& c = vocoderKeys[(size_t) ch];
                if (v->isKeyDown()) c.down.set ((size_t) note);
                else                c.pedalled.set ((size_t) note);
                if (v->isSustainPedalDown()) c.pedal = true;
            }
    auto heldKeys = [this]
    {
        int n = 0;
        for (int ch = 1; ch <= 16; ++ch)
            if (ch != vocoderDroneChannel)
                n += (int) (vocoderKeys[(size_t) ch].down | vocoderKeys[(size_t) ch].pedalled).count();
        return n;
    };
    if (laneSounds) vocoderLaneQuiet = 0.0;
    // ... and from there through the block's events, in order: a key that arrives while none is
    // held starts the word at its sample. A lane (ARP, STEP SEQ) plays with gaps between its
    // notes - only a note after kLaneGapSeconds of quiet is its first.
    constexpr double kLaneGapSeconds = 1.0;
    // A word that has ended starts with ANY key, held ones or not: a key that makes no sound is
    // a key that hangs (maintainer at the instrument, 2026-12-30). 'Ended' includes the block it
    // ends in: a key behind the end is a key after it.
    const int endsAt = zone != nullptr ? vocoder.samplesToEnd (zone, *p.vocoderLoop > 0.5f, (double) *p.vocoderSpeed) : 0;
    int restartAt = -1, noteOns = 0;
    for (const auto meta : midi)
    {
        const auto m = meta.getMessage();
        const int ch = m.getChannel();
        if (ch < 1 || ch > 16) continue;
        auto& c = vocoderKeys[(size_t) ch];
        const bool lane = isLane (ch);
        if (m.isNoteOn())
        {
            ++noteOns;
            const double quiet = vocoderLaneQuiet + (double) meta.samplePosition / vocoderRate;
            const bool over = restartAt < 0 && meta.samplePosition >= endsAt;
            if (over || (heldKeys() == 0 && (! lane || quiet >= kLaneGapSeconds)))
                restartAt = meta.samplePosition;
            c.down.set ((size_t) m.getNoteNumber());
            c.pedalled.reset ((size_t) m.getNoteNumber());
            if (lane) { vocoderLaneQuiet = -(double) numSamples / vocoderRate; laneSounds = true; }   // 0 after this block
        }
        else if (m.isNoteOff())
        {   // a note-off for a key that is not down takes nothing away
            const auto n = (size_t) m.getNoteNumber();
            if (c.down.test (n)) { c.down.reset (n); if (c.pedal) c.pedalled.set (n); }
        }
        else if (m.isSustainPedalOn())  c.pedal = true;
        else if (m.isSustainPedalOff()) { c.pedal = false; c.pedalled.reset(); }
        else if (m.isAllNotesOff() || m.isAllSoundOff()) { c.down.reset(); c.pedalled.reset(); }
    }
    vocoderLaneQuiet = juce::jmin (10.0, vocoderLaneQuiet + (double) numSamples / vocoderRate);   // runs on while VOCODER is off, too
    if (on && freezeLit)
    {   // The held colour, whatever the word, the voice or the microphone do - before every path
        // that would let the analysis rest (no set, no input, no key): frozen is never dry.
        vocoder.processHeld (choice, numSamples);
        if (vocoder.heldBands() != heldCapturedChoice.load())
        {   // BANDS moved the colour to other bars: that is what a save must write
            for (int k = 0; k < Vocoder::kMaxBands; ++k) heldCaptured[(size_t) k].store (vocoder.heldLevels()[k]);
            heldCapturedChoice.store (vocoder.heldBands());
        }
        return;
    }
    if (live)
    {   // LIVE has no clock: the voice speaks while it is there. It is analysed in every block,
        // keys or not, so a key from silence meets the voice as it is now. No input = dry.
        if (vocoderLiveVoice == nullptr) vocoder.idle();
        else vocoder.processLive (vocoderLiveVoice, (int) *p.vocoderBands, *p.vocoderSmooth, numSamples,
                                  juce::jlimit (1, (int) voiceRoster.size(), sounding + noteOns));
        return;
    }
    if (zone == nullptr || (sounding == 0 && noteOns == 0))
    {
        vocoder.idle();
        return;
    }
    vocoder.process (zone, (int) *p.vocoderBands, *p.vocoderSmooth, *p.vocoderLoop > 0.5f, numSamples,
                     restartAt, juce::jlimit (1, (int) voiceRoster.size(), sounding + noteOns), (double) *p.vocoderSpeed);
}

void PatchEngine::beginBlock (const BlockContext& ctx)
{
    // Per-LFO effective rate (Tempo-Sync resolved once per block; Free => raw RATE knob).
    for (int i = 0; i < kNumLFOs; ++i)
    {
        const int div = (int) *p.lfoSyncDiv[i];
        lfoRateHz[i] = SyncDivision::isSynced(div)
                           ? SyncDivision::lfoRateHz(ctx.syncBpm, div)
                           : (double) *p.lfoRate[i];
        lfoGlobalActive[i] = *p.lfoOn[i] > 0.5f
                          && *p.lfoGlobal[i] > 0.5f;
    }

    const int delayDiv = (int) *p.delaySyncDiv;
    blockDelayTimeSec = SyncDivision::isSynced(delayDiv)
                                    ? SyncDivision::delaySeconds(ctx.syncBpm, delayDiv)
                                    : (double) *p.delayTime;

    // Story 12.1: shared SAMPLER loop clock — ONE master phase advancing at the ROOT rate × SPEED
    // through the START..END region. Loop-mode notes START at this phase (SamplePlayer::trigger),
    // so simultaneous/late notes stay in step instead of each restarting the loop at START.
    {
        const auto* set = p.samplerSource();
        const bool on = *p.samplerOn > 0.5f;
        // 12.2 (user request, tightened 2026-08-04): the clock runs only while at least one KEY
        // is held (sustain pedal counts) — release TAILS no longer hold the round open, so the
        // first note after letting go always hits the sample's attack without waiting for the
        // previous tone to fully fade. Notes added while a key is still held keep joining the
        // running round (beat-lock preserved). The HOLD drone holds its key permanently,
        // so while KEYBOARD's HOLD is on the clock free-runs.
        bool anyVoiceSounding = false;
        for (int vi = 0; vi < synth.getNumVoices() && ! anyVoiceSounding; ++vi)
            if (auto* v = synth.getVoice(vi))
                anyVoiceSounding = v->isVoiceActive() && (v->isKeyDown() || v->isSustainPedalDown());
        // The clock's reference is the zone C4 would play — for a single sample that is THE zone
        // (12.1 unchanged); for a mapped set it anchors the round on the centre zone (its own
        // root, since the ROOT knob is inert for mapped sets).
        const auto* zone = (set != nullptr) ? set->zoneFor(60) : nullptr;
        // The round's length at SPEED 1, for STRETCH + Loop notes on OTHER recordings of the set
        // (SamplePlayer::setLoopSyncPhase). Known whether or not a key is held.
        samplerRoundSeconds = (zone != nullptr && zone->getLength() > 4 && zone->fileSampleRate > 0.0)
                                  ? (double) (zone->getLength() - 1) / zone->fileSampleRate : 0.0;
        samplerClockRuns = zone != nullptr && on && anyVoiceSounding && zone->getLength() > 4;
        if (samplerClockRuns)
        {
            const double root  = set->isMapped() ? (double) zone->rootKey
                                                 : (double) *p.samplerRoot;
            const double speed = *p.samplerSpeed;
            const double s0 = *p.samplerStart;
            const double s1 = *p.samplerEnd;
            const double lenFile = std::abs(s1 - s0) * (double) (zone->getLength() - 1);
            if (lenFile > 4.0)
            {
                // 12.3 STRETCH mode: the round advances on the TIME axis only (speed, no pitch
                // factor) — voices walk it identically, so the clock must too. Tape mode keeps
                // the root-rate round of 12.1.
                const bool stretchOn = *p.samplerStretch > 0.5f;
                const double pitchPart = stretchOn ? 1.0 : std::pow(2.0, (60.0 - root) / 12.0);
                const double rate = pitchPart * zone->fileSampleRate / ctx.sampleRate * speed;
                samplerMasterFrac += (double) ctx.numSamples * rate / lenFile;
                samplerMasterFrac -= std::floor(samplerMasterFrac);
            }
        }
        else
            samplerMasterFrac = 0.0;   // off/empty/silent: clock parks at START
    }

    // 21.18: the ensemble's clock runs always, at the RATE knob (a voice's own RATE modulation
    // lets that voice drift - the price of a per-voice chain).
    ensemblePhase += (double) ctx.numSamples * (double) *p.chorusRate * ChorusEffect::kEnsembleRate / ctx.sampleRate;
    ensemblePhase -= std::floor(ensemblePhase);

    blockChaosX = ctx.chaosX;
    blockChaosY = ctx.chaosY;
    blockAccent = ctx.accentDepth;
    // 22.2: each layer bends by its own range, so A and B may move apart on purpose. Centre × any
    // range is exactly 0 — the voices then keep a pitch factor of exactly 1.
    blockBendSemis = (double) ctx.bend * (double) juce::roundToInt (p.bendRange->load());
    blockModWheel = ctx.modWheel;
    for (int li = 0; li < kNumLFOs; ++li)   // 20.1: a GLOBAL LFO's value — the engine's instance,
    {                                       // one block behind, like the rings
        globalLfoPushedBefore[li] = globalLfoPushed[li];
        globalLfoPushed[li]       = lfoDisplayValues[li].load();
    }

    // Update the voice parameters — only where a note plays (21.4). An idle voice renders nothing,
    // so its parameters matter only once a note starts on it: it is marked stale and pulls the
    // push in startNote (refreshVoice), inside this block, with this block's values.
    for (auto* voice : voiceRoster)
    {
        if (voice->isVoiceActive())
        {
            pushToVoice(*voice);
            voice->clearParamsStale();
        }
        else
            voice->markParamsStale();
    }
}

void PatchEngine::refreshVoice (SynthVoice& voice)
{
    // The previous block's GLOBAL LFO values first: a voice pushed every block would hold them as
    // its ramp start (setGlobalLfo shifts current → previous).
    for (int li = 0; li < kNumLFOs; ++li)
        voice.setGlobalLfo(li, lfoGlobalActive[li], globalLfoPushedBefore[li]);
    pushToVoice(voice);
    voice.clearParamsStale();
}

void PatchEngine::pushToVoice (SynthVoice& v)
{
    auto* voice = &v;
    voice->setChaosValues(blockChaosX, blockChaosY);   // one orbit, all voices
    for (int li = 0; li < kNumLFOs; ++li)
        voice->setGlobalLfo(li, lfoGlobalActive[li], globalLfoPushed[li]);
    voice->setAccentDepth(blockAccent);   // 15.2
    voice->setBend(blockBendSemis);       // 22.2: the voice ramps there; a new note starts at it
    voice->setModWheel(blockModWheel);
    Parameters::applyToVoice(p, voice->getOscillators(),
                             voice->getEnvelope(), voice->getStrips(),   // Epic 10: per-channel FX strips
                             voice->getLFOs(), voice->getNoise(),
                             voice->getKarplus(), voice->getWavetable(),
                             voice->getSampler(), samplerMasterFrac,   // Story 12.1 (+ loop clock)
                             samplerRoundSeconds, samplerClockRuns,
                             voice->getGrain(),                         // Story 17.1
                             voice->getMixMode(),
                             voice->getSubOsc(), voice->getSubOctaveRef(),
                             voice->getAdsrOnRef(), voice->getMixModeOnRef(),
                             voice->getMixSrcARef(), voice->getMixSrcBRef(), voice->getMixRatioRef(),
                             voice->getMixOversampleRef(),
                             voice->getPitchEnv(), voice->getPitchEnvAmountRef(),
                             voice->getPitchEnvOnRef(),
                             voice->getModSlots(), voice->getModMatrixOnRef(),
                             voice->getOutputModeRef(), voice->getGeneratorPan(),   // Epic 10
                             lfoRateHz, blockDelayTimeSec,
                             voice->getFilterKeytrackRef());
    for (int o = 0; o < 3; ++o)   // 21.2: DUAL / WIDTH are the voice's own (it configures the pair)
        voice->setDual(o, *p.oscDual[(size_t) o], *p.oscWidth[(size_t) o]);
}

void PatchEngine::slideVoice (int note, double semitones, double seconds)
{
    for (int v = 0; v < synth.getNumVoices(); ++v)
        if (auto* voice = static_cast<SynthVoice*>(synth.getVoice(v)))
            if (voice->isVoiceActive() && voice->getCurrentlyPlayingNote() == note)
            {
                voice->slideTo(semitones, seconds);
                break;
            }
}

void PatchEngine::setPluckEnabled (bool enabled)
{
    for (int i = 0; i < synth.getNumVoices(); ++i)
        if (auto* v = static_cast<SynthVoice*>(synth.getVoice(i)))
            v->setPluckEnabled(enabled);
}

void PatchEngine::pluck()
{
    for (int i = 0; i < synth.getNumVoices(); ++i)
        if (auto* v = static_cast<SynthVoice*>(synth.getVoice(i)))
            v->pluckKarplus();
}

void PatchEngine::processGlide (juce::MidiBuffer& midiMessages, int droneChannel)
{
    glideInfo.enabled = *p.glideOn > 0.5f;
    glideInfo.timeSec = *p.glideTime;
    glideInfo.startRatio.fill(-1.0f);

    glideNewNotes.clear();
    glideOffNotes.clear();
    for (const auto meta : midiMessages)
    {
        const auto m = meta.getMessage();
        if (m.isNoteOn()) noteOnThisBlock = true;   // the rings' per-voice One-Shot restarts too (endBlock)
        if (m.getChannel() == droneChannel) continue;   // never glide the HOLD drone
        if (m.isNoteOn())       glideNewNotes.push_back(m.getNoteNumber());
        else if (m.isNoteOff()) glideOffNotes.push_back(m.getNoteNumber());
    }

    if (glideInfo.enabled && ! glideNewNotes.empty())
    {
        // Source = chord held before this block; if nothing is held (a gap), glide from
        // the last chord that WAS held. Pitch-sort both and map position-wise (i-th new
        // glides from i-th old); surplus new notes glide from the highest old note.
        const std::vector<int>& src0 = ! glideHeld.empty() ? glideHeld : glideLastChord;
        if (! src0.empty())
        {
            auto& src = glideSrcScratch;   // reused member: assign within the reserved 128 (notes are unique)
            src.assign(src0.begin(), src0.end());
            std::sort(src.begin(), src.end());
            std::sort(glideNewNotes.begin(), glideNewNotes.end());
            const double c4 = juce::MidiMessage::getMidiNoteInHertz(60);
            for (int i = 0; i < (int) glideNewNotes.size(); ++i)
            {
                const int from = src[(size_t) juce::jmin(i, (int) src.size() - 1)];
                const int note = glideNewNotes[(size_t) i];
                if (from != note && note >= 0 && note < 128)
                    glideInfo.startRatio[(size_t) note] =
                        (float) (juce::MidiMessage::getMidiNoteInHertz(from) / c4);
            }
        }
    }

    // Maintain the held-note set for the next block (always, so it is correct the moment
    // glide is toggled on): drop note-offs, add note-ons (no duplicates).
    for (int off : glideOffNotes)
        glideHeld.erase(std::remove(glideHeld.begin(), glideHeld.end(), off), glideHeld.end());
    for (int n : glideNewNotes)
        if (std::find(glideHeld.begin(), glideHeld.end(), n) == glideHeld.end())
            glideHeld.push_back(n);
    if (! glideHeld.empty())
        glideLastChord = glideHeld;

    // Mono glide (default): monophonic last-note priority. When a new note starts, emit a
    // REGULAR note-off for the previously sounding note, so the synth releases that voice
    // itself (its normal envelope release — no click, no stuck notes, no fighting the voice
    // manager). The new note still glides from the previous pitch (startRatio set above).
    // Best for sequential playing; simultaneous chords in Mono collapse to last-note.
    const bool glideMono = (int) *p.glideMode == 0;
    if (glideInfo.enabled && glideMono)
    {
        auto& rebuilt = glideRebuiltScratch; rebuilt.clear();   // reused member (no per-block alloc)
        int offNote = -1, offChannel = 0;   // 22.24: the sounding note let go earlier in this block
        for (const auto meta : midiMessages)
        {
            const auto m = meta.getMessage();
            const int  sp = meta.samplePosition;
            if (m.isNoteOn() && m.getChannel() != droneChannel)
            {
                // 22.24: mono stays mono under the sustain pedal - only the last note is held. The
                // voices the pedal keeps (key up) go into their release, and so does the sounding
                // note's in legato (its key is still down, so the note-off below would wait for the
                // lift). Block-granular: at the block start, not at the note-on's sample. Without a
                // pedal no voice is flagged, and nothing changes.
                for (auto* v : voiceRoster)
                    if (v->isVoiceActive() && ! v->isReleasing() && v->isSustainPedalDown() && ! v->isPlayingChannel (droneChannel)
                        && (! v->isKeyDown()
                            || (v->getCurrentlyPlayingNote() == monoSounding && v->isPlayingChannel (monoSoundingChannel)
                                && (monoSounding != m.getNoteNumber() || monoSoundingChannel != m.getChannel()))
                            // its key went up in this block: still down before the render, and its
                            // note-off would wait for the lift
                            || (v->getCurrentlyPlayingNote() == offNote && v->isPlayingChannel (offChannel)
                                && (offNote != m.getNoteNumber() || offChannel != m.getChannel()))))
                        v->stopNote (1.0f, true);
                offNote = -1;
                // On the channel the sounding note STARTED on — the synth matches note-offs by
                // channel, and ARP / STEP SEQ notes play on the pattern channel (21.7 review).
                if (monoSounding >= 0 && (monoSounding != m.getNoteNumber() || monoSoundingChannel != m.getChannel()))
                    rebuilt.addEvent (juce::MidiMessage::noteOff (monoSoundingChannel, monoSounding), sp);
                monoSounding = m.getNoteNumber();
                monoSoundingChannel = m.getChannel();
                rebuilt.addEvent (m, sp);
            }
            else if (m.isNoteOff() && m.getChannel() != droneChannel)
            {
                if (m.getNoteNumber() == monoSounding && m.getChannel() == monoSoundingChannel)
                {
                    offNote = monoSounding;
                    offChannel = monoSoundingChannel;
                    monoSounding = -1;
                }
                rebuilt.addEvent (m, sp);
            }
            else
                rebuilt.addEvent (m, sp);
        }
        midiMessages.swapWith (rebuilt);
    }
    else
        monoSounding = -1;   // keep state clean while in Poly
}

void PatchEngine::endBlock (const BlockContext& ctx)
{
    // Advance the display LFOs so the editor can draw live modulation rings — and, since 20.1,
    // because a GLOBAL LFO IS this instance: what the ring shows is what every voice hears.
    // Mirrors the patch LFO params; runs regardless of whether a note sounds.
    const bool rearm = rearmGlobalLfos.exchange(false);   // preset / DAW-state load (20.1)
    for (int li = 0; li < kNumLFOs; ++li)
    {
        uiLfos[li].setRate(lfoRateHz[li]);   // mirror the effective (synced or free) rate
        uiLfos[li].setDepth(*p.lfoDepth[li]);
        uiLfos[li].setWaveform((LFOWaveform)(int) *p.lfoWave[li]);
        const bool on = *p.lfoOn[li] > 0.5f;
        uiLfos[li].setTarget(on ? (LFOTarget)((int) *p.lfoTarget[li] + 1)
                                : LFOTarget::Off);
        // 20.1 GLOBAL: rearm on the rising edge of (on && GLOBAL) and on a load, so a global
        // One-Shot sweeps once from "now" (a per-voice One-Shot is rearmed by the key instead).
        // In a DAW with SYNC on the phase is pinned to the song position every block — bar-locked,
        // so a locate or STOP/PLAY lands on the bar by construction — and it stands while the
        // host stands. A global LFO with SYNC = Free keeps running: it is a movement, not a clock.
        const bool global = lfoGlobalActive[li];
        if (global && (rearm || ! lfoGlobalWasOn[li]))
            uiLfos[li].reset();
        // A per-voice One-Shot sweeps once from every key, so its ring must too (2026-11-23: the
        // MOD MATRIX ring on B's CUTOFF stood still — B's Init bass sweeps it with such an LFO; the
        // display instance had swept once at the load and then sat at 0).
        if (! global && noteOnThisBlock && uiLfos[li].getWaveform() == LFOWaveform::OneShot)
            uiLfos[li].reset();
        lfoGlobalWasOn[li] = global;
        const int  div    = (int) *p.lfoSyncDiv[li];
        // A One-Shot is never pinned: pinning would restart it every cycle, and its point is to
        // sweep ONCE from the rearm (review 2026-11-08, maintainer's call). It still takes its
        // sweep time from the synced rate.
        const bool pinned = global && ctx.hosted && ctx.hostPpq.hasValue() && SyncDivision::isSynced(div)
                         && uiLfos[li].getWaveform() != LFOWaveform::OneShot;
        if (pinned)
        {
            double ph = std::fmod(*ctx.hostPpq / SyncDivision::beatsPerCycle(div), 1.0);
            if (ph < 0.0) ph += 1.0;
            uiLfos[li].setPhase(ph);
        }
        float v = lfoDisplayValues[li].load();   // held while a pinned LFO's host stands
        if (! (pinned && ! ctx.hostPlaying))
            for (int i = 0, n = ctx.numSamples; i < n; ++i)
                v = uiLfos[li].process();
        lfoDisplayValues[li].store(v);
    }
    noteOnThisBlock = false;
}
