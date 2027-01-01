#pragma once
#include <bitset>
#include <array>
#include <JuceHeader.h>
#include "SynthVoice.h"
#include "SynthSound.h"
#include "Parameters.h"

// One patch's sound engine (Story 21.4 = S0 of AD-16): everything per-patch that used to live in
// SynthyProcessor — the juce::Synthesiser with its 8 voices, poly/mono glide, the GLOBAL / display
// LFOs (20.1), the SAMPLER loop clock (12.1), the block-level LFO rates and delay time, and the
// per-voice parameter push. The processor keeps the instrument: MIDI pre-processing (drone, ARP,
// STEP SEQ, BASS routing, host anchors), PERC, BASS, CHAOS, compressor, master, stereo stages.
//
// Two of them since AD-16 S1: layer A (today's parameter ids) and layer B (prefix "b").
// The processor calls the block methods in the order the code ran when it lived in processBlock;
// the cut was verified bit-exact with tools/rig/nulltest.py.
class PatchEngine
{
public:
    // Story 22.24 - the sustain pedal (CC 64). juce::Synthesiser handles it natively per MIDI channel
    // (a note-off while the pedal is down waits for the lift). Its lift stops every voice of the
    // channel whose key is up - also one already in its release, which would restart that release
    // at full length. This override skips those, on the pedal path only: a note-on / note-off that
    // stops a ringing voice again stays exactly as before (the null test).
    class PedalSynth : public juce::Synthesiser
    {
    public:
        void handleSustainPedal (int midiChannel, bool isDown) override
        {
            if (isDown)
            {
                juce::Synthesiser::handleSustainPedal (midiChannel, true);
                return;
            }
            const juce::ScopedLock sl (lock);
            for (auto* v : voices)
                if (auto* sv = static_cast<SynthVoice*> (v); sv->isReleasing() && sv->isPlayingChannel (midiChannel))
                    sv->setSkipTailStop (true);
            juce::Synthesiser::handleSustainPedal (midiChannel, false);
            for (auto* v : voices)
                static_cast<SynthVoice*> (v)->setSkipTailStop (false);
        }
        // Would a note started on `midiChannel` now be held by the pedal? (JASS_Render --selftest:
        // the synthesiser's pedal bits are private - a probe note on a free voice copies its bit,
        // as startVoice does, and is stopped hard at once.) Offline only, never while rendering.
        bool probeSustainForTest (int midiChannel)
        {
            const juce::ScopedLock sl (lock);
            for (auto* v : voices)
                if (! v->isVoiceActive())
                {
                    startVoice (v, sounds.getFirst(), midiChannel, 0, 0.5f);
                    const bool held = v->isSustainPedalDown();
                    v->stopNote (0.0f, false);
                    return held;
                }
            return false;
        }
    };

    // What the instrument hands the patch for one block.
    struct BlockContext
    {
        int    numSamples   = 0;
        double sampleRate   = 44100.0;
        double syncBpm      = 120.0;       // resolved tempo (host, MASTER knob, MASTER · TEMPO mod)
        float  chaosX       = 0.0f;        // the one global attractor's snapshot (0 when CHAOS is off)
        float  chaosY       = 0.0f;
        float  accentDepth  = 0.0f;        // STEP SEQ ACCENT (15.2)
        float  bend         = 0.0f;        // 22.2: pitch strip / wheel, -1..1 (0 = centre); × the layer's BEND range
        float  modWheel     = 0.0f;        // 22.2: CC 1, 0..1 — the ModWheel matrix source
        bool   hosted       = false;
        bool   hostPlaying  = true;
        juce::Optional<double> hostPpq;
    };

    PatchEngine (juce::AudioProcessorValueTreeState& apvts, const juce::String& idPrefix);

    void prepare (double sampleRate, int samplesPerBlock);

    // Story 22.2: MIDI channels whose notes are never bent (bit n = channel n) — the instrument's
    // drone and step previews. Set once by the processor; an engine on its own bends every channel.
    void setUnbentChannels (std::uint32_t mask)
    {
        for (auto* v : voiceRoster) v->setUnbentChannels (mask);
    }

    // Story 21.19: the channels VOCODER's clock treats apart - the HOLD drone (it starts the word
    // but holds no key open) and the ARP / STEP SEQ lanes (only a lane's first note starts it).
    void setVocoderClockChannels (int drone, std::uint32_t patternMask) noexcept { vocoderDroneChannel = drone; vocoderPatternMask = patternMask; }
    void setVocoderSetPending (bool pending) noexcept { p.vocoderSetPending.store (pending); }   // message thread

    const Parameters::PatchParams& params() const noexcept { return p; }
    void setSamplerSetMissing (bool missing) noexcept { p.samplerSetMissing.store (missing); }   // 12.8, message thread
    void setVocoderSetMissing (bool missing) noexcept { p.vocoderSetMissing.store (missing); }   // 21.19, message thread
    // VOCODER (21.19): the layer's word for this block - what its voices read while they render.
    const Vocoder::Block& vocoderBlock() const noexcept { return vocoder.current(); }
    const Vocoder::Analysis& vocoderForTest() const noexcept { return vocoder; }
    // JASS_Render --selftest: a word without the store (as PERC's kit). Not while rendering.
    void setVocoderWordForTest (const SampleSet* word) noexcept { vocoderWordForTest = word; }
    // LIVE (21.20): this block's voice at the input - mono, at a word's level, as long as the block
    // (the processor's buffer) - or nullptr when there is no input. Audio thread, before render().
    void setVocoderLiveVoice (const float* voice) noexcept { vocoderLiveVoice = voice; }
    // The bars (21.20): a band's level as the voices read it. Any thread.
    float vocoderShownLevel (int band) const noexcept { return vocoder.shownLevel (band); }
    // FREEZE's held colour (21.20) is state of the layer, not a parameter. A loaded one comes in
    // here (message thread): the audio thread adopts it with its next block. `choice` < 0 = none.
    void setVocoderHeld (const float* levels24, int choice) noexcept
    {
        for (int k = 0; k < Vocoder::kMaxBands; ++k) heldLoaded[(size_t) k].store (levels24 != nullptr ? levels24[k] : 0.0f);
        heldLoadedChoice.store (choice);
        heldSerial.fetch_add (1);
    }
    // ... and what is held now, for saving (message thread). Returns the band choice.
    int vocoderHeld (float* levels24) const noexcept
    {
        const bool fresh = heldAdopted.load() != heldSerial.load();   // loaded, the audio thread has not run since
        const auto& from = fresh ? heldLoaded : heldCaptured;
        for (int k = 0; k < Vocoder::kMaxBands; ++k) levels24[k] = from[(size_t) k].load();
        return std::clamp ((fresh ? heldLoadedChoice : heldCapturedChoice).load(), 0, Vocoder::kNumBandChoices - 1);
    }

    // ── block, in call order ─────────────────────────────────────────────────────────────────
    void killAllVoices()                     { synth.allNotesOff (0, false); }
    // Release every voice playing on `channel` (21.7 review: a host All-Notes-Off on channel 1 must
    // also stop the ARP / STEP SEQ voices, which play on the pattern channel).
    void releaseChannel (int channel)        { synth.allNotesOff (channel, true); }
    // 22.24: the pedal up on every channel - before a panic or a preset-load kill (allNotesOff clears
    // the synthesiser's pedal bits but not the voices' flags) and when a keyboard goes. Voices the
    // pedal held release with their normal tail.
    void pedalsUp()                          { for (int ch = 1; ch <= 16; ++ch) synth.handleSustainPedal (ch, false); }
    // 22.24: a HOLD chord cut despite the pedal (step preview, a figure starting, KEYBOARD off...):
    // the voice playing `note` on `channel` goes into its normal release now; the note-off the
    // caller still emits finds it releasing.
    void cutNote (int channel, int note)
    {
        for (auto* v : voiceRoster)
            if (v->isVoiceActive() && ! v->isReleasing() && v->getCurrentlyPlayingNote() == note && v->isPlayingChannel (channel))
                v->stopNote (1.0f, true);
    }
    // JASS_Render --selftest: bit `channel` (1..16) set where a new note would be held by the pedal.
    std::uint32_t sustainedChannelsForTest()
    {
        std::uint32_t mask = 0;
        for (int ch = 1; ch <= 16; ++ch)
            if (synth.probeSustainForTest (ch)) mask |= 1u << ch;
        return mask;
    }
    // 22.24 --selftest: voices that render, and those held by the pedal (key up, not releasing).
    int activeVoices() const
    {
        int n = 0;
        for (auto* v : voiceRoster)
            if (v->isVoiceActive()) ++n;
        return n;
    }
    int pedalHeldVoices() const
    {
        int n = 0;
        for (auto* v : voiceRoster)
            if (v->isVoiceActive() && ! v->isKeyDown() && v->isSustainPedalDown() && ! v->isReleasing()) ++n;
        return n;
    }
    // Voices whose key is still down (not in their release) — the --selftest's hang / mono check.
    int keysDown() const
    {
        int n = 0;
        for (auto* v : voiceRoster)
            if (v->isVoiceActive() && v->isKeyDown()) ++n;
        return n;
    }
    // Control 'voices' (diagnosis): every voice that renders now - its note, the MIDI channel it
    // plays on (0 = none found) and whether its key is still down. Message thread, racy read: a
    // snapshot for a person, not for logic.
    juce::Array<juce::var> describeVoices() const
    {
        juce::Array<juce::var> out;
        for (auto* v : voiceRoster)
        {
            if (! v->isVoiceActive()) continue;
            int channel = 0;
            for (int c = 1; c <= 16 && channel == 0; ++c)
                if (v->isPlayingChannel (c)) channel = c;
            auto* o = new juce::DynamicObject();
            o->setProperty ("note", v->getCurrentlyPlayingNote());
            o->setProperty ("channel", channel);
            o->setProperty ("keyDown", v->isKeyDown());
            o->setProperty ("sustain", v->isSustainPedalDown());   // 22.24: held by the pedal
            out.add (juce::var (o));
        }
        return out;
    }
    // A voice still plays (a held note or a release tail) — a layer that stopped taking notes
    // (SINGLE switched to the other one) keeps rendering until this is false.
    bool isSounding() const
    {
        for (auto* v : voiceRoster)
            if (v->isVoiceActive()) return true;
        return false;
    }
    // LFO rates, delay time, SAMPLER loop clock, and the parameter push into the voices.
    void beginBlock (const BlockContext& ctx);
    // STEP SEQ legato/slide: move the voice holding `note` without retriggering it.
    void slideVoice (int note, double semitones, double seconds);
    void setPluckEnabled (bool enabled);      // the drone must not pluck the Karplus string
    void pluck();                             // PLUCK button / spacebar
    // Poly-glide sources + mono-glide note-off rebuild, on the FINAL midi buffer (after the ARP).
    void processGlide (juce::MidiBuffer& midi, int droneChannel);
    void render (juce::AudioBuffer<float>& buffer, const juce::MidiBuffer& midi)
    {
        analyseVocoder (midi, buffer.getNumSamples());   // 21.19: the word's levels, before the voices read them
        synth.renderNextBlock (buffer, midi, 0, buffer.getNumSamples());
    }
    // Advance the display / GLOBAL LFOs (20.1) — after the render, as before.
    void endBlock (const BlockContext& ctx);

    // A voice the block push skipped starts a note inside the block: give it the push now.
    // Called from SynthVoice::startNote on the audio thread (inside render).
    void refreshVoice (SynthVoice& voice);
    double ensemblePhaseNow() const noexcept { return ensemblePhase; }   // 21.18
    std::vector<double> ensemblePhasesForTest() const   // of the sounding voices, strip 0
    {
        std::vector<double> v;
        for (auto* voice : voiceRoster)
            if (voice->isVoiceActive()) v.push_back (voice->getStrips()[0].chorus.ensemblePhaseForTest());
        return v;
    }

    // ── editor / instrument reads ───────────────────────────────────────────────────────────
    float getLfoDisplayValue (int i) const   { return lfoDisplayValues[i].load(); }
    void  requestGlobalLfoRearm() noexcept   { rearmGlobalLfos.store (true); }

private:
    Parameters::PatchParams p;

    // Construction order matters for the null test: every LFO draws its random seed from a
    // process-wide counter (LFO.h), and these display LFOs were built before the voices' LFOs
    // when they lived in the processor. Keep uiLfos above the voices being created (constructor).
    LFO uiLfos[kNumLFOs];      // display-only LFOs mirroring each patch LFO (for the rings)
    std::atomic<float> lfoDisplayValues[kNumLFOs] {};
    // GLOBAL LFOs (Story 20.1): uiLfos double as the ONE instance of a global LFO — what the rings
    // show is what every voice hears. Rising edge of (on && GLOBAL) rearms it, so a global One-Shot
    // starts when the LFO is switched on; a preset or DAW-state load rearms as well.
    bool lfoGlobalWasOn[kNumLFOs] {};            // audio thread only
    std::atomic<bool> rearmGlobalLfos { false };
    bool noteOnThisBlock = false;                // a key reached this layer (processGlide) — rearms the rings' One-Shot

    PedalSynth synth;   // 22.24: a juce::Synthesiser whose pedal lift skips voices already releasing
    // Flat list of the synth's voices, built once in the constructor and handed to every voice so a
    // note-on can reach its siblings (Story 12.7 choke groups). Non-owning — the synthesiser owns
    // them — and never mutated afterwards, so reading it on the audio thread needs no lock.
    std::vector<SynthVoice*> voiceRoster;

    double samplerMasterFrac = 0.0;   // Story 12.1: shared SAMPLER loop phase (see beginBlock)
    double samplerRoundSeconds = 0.0; // that round's length at SPEED 1 (the recording C4 plays); 0 = no set
    bool   samplerClockRuns = false;  // false: no key held, the clock is parked at START (not a wrap)
    // Story 21.18: the layer's ONE ensemble phase (cycles of CHORUS Ensemble's slow LFO). A string
    // machine has one ensemble for all notes; here the effect runs per voice, so every voice takes
    // this phase at note-on and runs on at the same rate - the chord moves together.
    double ensemblePhase = 0.0;
    // Story 21.19: the layer's ONE word. VOCODER's bank runs per voice, but the word it speaks is
    // analysed here once per block - every voice of the layer reads the same levels.
    Vocoder::Analysis vocoder;
    const SampleSet* vocoderWordForTest = nullptr;
    const float* vocoderLiveVoice = nullptr;   // 21.20, see setVocoderLiveVoice
    // FREEZE (21.20): two one-way hand-overs, so neither thread writes what the other writes.
    std::array<std::atomic<float>, Vocoder::kMaxBands> heldLoaded {}, heldCaptured {};
    std::atomic<int> heldLoadedChoice { 1 }, heldCapturedChoice { 1 };
    std::atomic<std::uint32_t> heldSerial { 0 }, heldAdopted { 0 };
    bool vocoderWasFrozen = false;             // audio thread
    float vocoderGainSeen[Vocoder::kMaxBands] {};   // the gains (dB) and the choice the factors were made from
    int vocoderGainChoice = -1;
    int vocoderDroneChannel = 0;
    std::uint32_t vocoderPatternMask = 0;
    double vocoderRate = 44100.0;
    double vocoderLaneQuiet = 1.0e9;   // seconds since a lane's note last sounded
    // The clock's list of held keys per MIDI channel (index 1..16): down, or up and held by the pedal.
    struct VocoderKeys { std::bitset<128> down, pedalled; bool pedal = false; };
    std::array<VocoderKeys, 17> vocoderKeys;
    void analyseVocoder (const juce::MidiBuffer& midi, int numSamples);

    // Block-level values resolved in beginBlock, read again in endBlock and by refreshVoice.
    double lfoRateHz[kNumLFOs] {};
    bool   lfoGlobalActive[kNumLFOs] {};   // 20.1: on && GLOBAL => the engine's instance is the LFO
    double blockDelayTimeSec = 0.0;
    float  blockChaosX = 0.0f, blockChaosY = 0.0f, blockAccent = 0.0f;
    double blockBendSemis = 0.0;           // 22.2: this layer's bend = strip position × its BEND range
    float  blockModWheel = 0.0f;           // 22.2: the ModWheel source; the voice smooths it by time
    // The GLOBAL LFO values pushed this block and the block before. setGlobalLfo keeps the previous
    // value (the voice ramps prev → current across the block), so a stale voice gets both, in order.
    float  globalLfoPushed[kNumLFOs] {}, globalLfoPushedBefore[kNumLFOs] {};

    void pushToVoice (SynthVoice& voice);

    // Poly-glide (portamento): each newly-started note gets a predecessor pitch to glide FROM
    // (pitch-sorted against the previous chord), shared with all voices via glideInfo. Held-note
    // tracking excludes the HOLD drone.
    GlideInfo glideInfo;
    std::vector<int> glideHeld;        // notes currently held down
    std::vector<int> glideLastChord;   // last non-empty held set (glide source after a gap)
    std::vector<int> glideNewNotes, glideOffNotes;   // per-block scratch (no RT realloc)
    std::vector<int> glideSrcScratch;  // sorted glide source (no per-block copy alloc)
    juce::MidiBuffer glideRebuiltScratch;            // mono-glide rebuild (no per-block alloc)
    int monoSounding = -1;             // Mono glide: the note currently sounding (last-note priority)
    int monoSoundingChannel = 1;       // ...and its channel: live keys play 1, ARP / STEP SEQ the pattern channel

    JUCE_DECLARE_NON_COPYABLE (PatchEngine)
};
