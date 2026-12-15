#pragma once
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

    const Parameters::PatchParams& params() const noexcept { return p; }

    // ── block, in call order ─────────────────────────────────────────────────────────────────
    void killAllVoices()                     { synth.allNotesOff (0, false); }
    // Release every voice playing on `channel` (21.7 review: a host All-Notes-Off on channel 1 must
    // also stop the ARP / STEP SEQ voices, which play on the pattern channel).
    void releaseChannel (int channel)        { synth.allNotesOff (channel, true); }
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
        synth.renderNextBlock (buffer, midi, 0, buffer.getNumSamples());
    }
    // Advance the display / GLOBAL LFOs (20.1) — after the render, as before.
    void endBlock (const BlockContext& ctx);

    // A voice the block push skipped starts a note inside the block: give it the push now.
    // Called from SynthVoice::startNote on the audio thread (inside render).
    void refreshVoice (SynthVoice& voice);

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

    juce::Synthesiser synth;
    // Flat list of the synth's voices, built once in the constructor and handed to every voice so a
    // note-on can reach its siblings (Story 12.7 choke groups). Non-owning — the synthesiser owns
    // them — and never mutated afterwards, so reading it on the audio thread needs no lock.
    std::vector<SynthVoice*> voiceRoster;

    double samplerMasterFrac = 0.0;   // Story 12.1: shared SAMPLER loop phase (see beginBlock)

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
    juce::MidiBuffer glideRebuiltScratch;            // mono-glide rebuild (no per-block alloc)
    int monoSounding = -1;             // Mono glide: the note currently sounding (last-note priority)
    int monoSoundingChannel = 1;       // ...and its channel: live keys play 1, ARP / STEP SEQ the pattern channel

    JUCE_DECLARE_NON_COPYABLE (PatchEngine)
};
