#pragma once
#include <JuceHeader.h>
#include <bitset>
#include <bit>
#include "Audio/SynthVoice.h"
#include "Audio/SynthSound.h"
#include "Audio/Parameters.h"
#include "Audio/PatchEngine.h"   // Story 21.4: the patch's engine (AD-16: one per layer)
#include "Audio/LayerRouter.h"   // Story 21.5: LAYER / SPLIT in front of the two engines
#include "DSP/WaveformCapture.h"
#include "DSP/StereoWidth.h"
#include "DSP/BinauralRoom.h"
#include "DSP/Compressor.h"
#include "DSP/Arpeggiator.h"
#include "DSP/StepSequencer.h"   // Story 15.1
#include "Audio/PatternLane.h"    // Story 21.8: one STEP SEQ + ARP lane per layer
#include "DSP/PercSequencer.h"   // Story 16.1 — layer B: eight percussion tracks (16.4) on the master bus
#include "Audio/PatternStore.h"  // AD-14 (18.5): the sequencer patterns — content, not parameters
#include "Audio/ControllerProfiles.h"   // Story 22.1: hardware knobs / faders -> parameters

// DIAGNOSTIC BUILD SWITCH (2026-10-20, not for release): log the first blocks after each host PLAY
// to %AppData%\JASS\hostsync.log — host position, play flag, the STEP SEQ clock before and after
// syncToHost, and the step that fired. Set to 0 (or delete the blocks) once the start-up bug is found.
#ifndef JASS_HOSTSYNC_DIAG
 #define JASS_HOSTSYNC_DIAG 0
#endif
#include "DSP/VocoderLive.h"     // Story 21.20: VOCODER LIVE - the feed from the microphone, the voice's level
#include "Audio/LiveMic.h"       // ... and the microphone itself (standalone only)
#include "DSP/ChaosLorenz.h"     // LFO expansion — global Lorenz mod source (Chaos X/Y)
#include <vector>
#include <map>
#include <set>
#include <unordered_map>

class ControlChannel;   // Story 19.1 (Source/Control/ControlChannel.h)

class SynthyProcessor : public juce::AudioProcessor,
                        private juce::MidiInputCallback,    // 22.20: the standalone's MIDI inputs, by device
                        private juce::ChangeListener,       // 22.20: the device manager's inputs changed
                        private juce::Timer,
                        private juce::ValueTree::Listener,
                        private juce::AudioProcessorValueTreeState::Listener,
                        private juce::MidiKeyboardState::Listener
{
public:
    SynthyProcessor();
    ~SynthyProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    // 19.1 stage 2: under the callback lock, like prepareToPlay - a device restart calls both under
    // the player's own lock only, and the control channel's render may be inside processBlock.
    void releaseResources() override { const juce::ScopedLock sl (getCallbackLock()); }
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    // Story 21.20: the plug-in has an input now (the voice for VOCODER LIVE), and JUCE's default
    // bypass would pass it on to the output. The input is never heard: a bypassed JASS is silent.
    void processBlockBypassed (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override { buffer.clear(); }
    // The voice input is off, mono or stereo; the output is as free as it always was.
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override { return layouts.getMainInputChannels() <= 2; }
    // VST3: the input is a side-chain (kAux), not an effect's main input.
    juce::VST3ClientExtensions* getVST3ClientExtensions() override { return &vst3Extensions; }

    // ── Story 21.20: VOCODER LIVE ────────────────────────────────────────────────────────────
    // What the module's meter shows: the input's peak (0..1), and a line when LIVE hears nothing
    // (empty: it hears a voice, or LIVE is off). Any thread / message thread.
    float liveInputPeak() const noexcept { return liveLevel.peak(); }
    juce::String liveInputStatus() const;
    // The player clicked LIVE on (standalone): the microphone opens now, with a box if it cannot.
    void liveClicked() { if (liveMic != nullptr) liveMic->clicked(); }
    void setLiveMicSay (std::function<void (const char*, const juce::String&)> say) { if (liveMic != nullptr) liveMic->say = std::move (say); }
    Takes::LiveMic* liveMicForTest() noexcept { return liveMic.get(); }
    // The app's one microphone, for REC (the editor's take service): a tap of it, or nothing in a host.
    std::unique_ptr<Takes::Source> microphoneTap() { return sharedMic != nullptr ? sharedMic->tap() : nullptr; }
    Takes::SharedMic* sharedMicForTest() noexcept { return sharedMic.get(); }
    Vocoder::LiveFeed& liveFeedForTest() noexcept { return liveFeed; }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "JASS"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    // Infinite: JASS is never idle in a host. STEP SEQ and PERC play from the transport alone, with
    // no note coming in, and a host that "trusts the plug-in" (Bitwig's default Suspend mode)
    // stops calling a plug-in that reports no tail once its input and output are silent - the
    // PERC track then stayed mute until its window was opened (maintainer 2026-10-25, Bitwig:
    // "spielt erst, wenn ich die Spur anklicke"; the plug-in logged no blocks while the host
    // played). An infinite tail (VST3 kInfiniteTail) keeps the process call coming.
    double getTailLengthSeconds() const override { return std::numeric_limits<double>::infinity(); }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock&) override;
    void setStateInformation(const void*, int) override;

    juce::AudioProcessorValueTreeState& getAPVTS() { return apvts; }
    juce::MidiKeyboardState& getKeyboardState() { return keyboardState; }
    WaveformCapture& getWaveformCapture() { return waveformCapture; }

    // Channel the editor previews a STEP SEQ step on (Story 15.3). It cannot be channel 1: while
    // the sequencer (or the ARP) runs, every channel-1 note in the buffer is dropped so that only
    // the pattern sounds — which is exactly when the preview is wanted. 15 passes through
    // untouched, the same trick the HOLD drone plays on 16.
    static constexpr int kAuditionChannel = 15;
    // ...and layer B's STEP SEQ previews on 12 (Story 21.8): the router sends 15 to the edited layer
    // and 12 always to B, so a step of B's figure is heard through B whatever the selection.
    static constexpr int kAuditionChannelB = 12;
    static constexpr int auditionChannelOf (int lane) { return lane == 0 ? kAuditionChannel : kAuditionChannelB; }
    // The HOLD drone's own channel (see holdSides). Public because the editor has to
    // recognise it: a drone note is not a played key, so it must not be written into a STEP SEQ
    // step while a figure is being recorded (Story 15.4).
    static constexpr int kDroneChannel = 16;
    // The pattern channels (AD-16 S3, Story 21.7; one per lane since 21.8): layer A's STEP SEQ / ARP
    // play channel 14, layer B's channel 13, and the router sends each to its own layer, whatever
    // the pitch, while channel 1 stays the live keys. Note-ons sound alike on every channel
    // (SynthSound applies to all), but note-offs are matched BY channel: mono glide releases on
    // the sounding note's own channel, and a host panic on any other channel releases these too
    // (review 2026-11-18).
    static constexpr int kPatternChannel  = 14;   // lane 0 = layer A
    static constexpr int kPatternChannelB = 13;   // lane 1 = layer B
    static constexpr int kNumLanes = PatternStore::kStepLanes;
    static constexpr int patternChannelOf (int lane) { return lane == 0 ? kPatternChannel : kPatternChannelB; }

    // While the editor is recording a figure into STEP SEQ (Story 15.4), a played key WRITES a step
    // instead of playing the pattern: the sequencer must not take it as its root, or every entered
    // note would restart and transpose the figure under the writer's hands. Set from the message
    // thread, read once per block — the editor clears it when it stops recording and in its
    // destructor, so a closed window can never leave the sequencer rootless.
    void setSeqRecordArmed (int lane, bool armed) { lanes[(size_t) lane].recordArmed.store (armed); }

    // The whole state was replaced behind an editor that already exists — it was built against
    // a state that is now gone and must apply the stored rack layout again. Two callers:
    // (1) standalone: the shared LiveState is re-loaded ONCE asynchronously after construction,
    // because the wrapper restores its own saved state in between (see the constructor);
    // `fromScratch` = no LiveState existed and Init was run instead, the rack then starts from
    // the player's default layout. (2) host: setStateInformation — a DAW that reopens plugin
    // windows BEFORE it hands the project state over (Bitwig does) had the editor show the
    // stock rack, STEP SEQ and PERC hidden, while both played (maintainer 2026-10-19).
    // Message thread; the editor clears it on close.
    std::function<void (bool fromScratch)> onStateReloaded;

    // Re-pluck the Karplus string on every voice (PLUCK button / spacebar). The flag
    // is consumed on the audio thread in processBlock — RT-safe (no direct voice touch
    // from the message thread).
    void pluckString()
    {
        pluckRequested = true;
        // A pluck only re-excites ACTIVE voices; with no key held and HOLD off no voice renders,
        // so the pluck would be silent. If nothing is held, switch HOLD on so the drone gives the
        // pluck a voice (Story 22.14 - the switch shows it). Only with STRING on in the edited
        // layer (SPACE in a patch without the string must not start a drone from nowhere), never
        // under a latched figure (a C4 under it, the 2026-08-24 bug class) and never in a DAW
        // (no switch there to end it).
        if (! anyKeyDown()
            && *focusedEngine().params().karplusOn > 0.5f
            && ! isSeqLatched() && (! isHostedByDaw() || droneForTest))
        {
            auto& h = holdSides[hasTwoHoldSides() && isFocusB() ? kHoldLeft : kHoldMain];   // 22.18: the edited layer's side
            h.cut.store (false);   // 22.24: as setHold
            h.on.store (true);
        }
    }

    // Story 22.14 / 22.15 - KEYBOARD's HOLD switch: while on, the standalone holds a note on the
    // edited layer's sound - a key played with HOLD on (kept past its release, the next key takes
    // over), else the drone on kDroneChannel at the last key played (C4 before any). Off at every
    // start, never saved, not a DAW parameter; nothing turns it on but the switch and PLUCK. A
    // step preview or a started STEP SEQ figure ends it (the instrument is playing then). Any
    // thread; the audio thread reads it once per block.
    // 22.24: switching on clears a cut no block consumed yet - the player's next HOLD off hands to the pedal.
    void setHold (bool on) noexcept { if (on) holdSides[kHoldMain].cut.store (false); holdSides[kHoldMain].on.store (on); }
    // Story 22.18 - with SPLIT on, HOLD has a side each: setHold / isHoldOn is the one HOLD and,
    // with SPLIT, the right side's (layer A); the left side's (layer B) exists only with SPLIT on -
    // or, 22.20, while a keyboard is pinned to a layer (pinned B's keys are the left side's, pinned
    // A's the right side's, whatever their note).
    void setHoldLeft (bool on) noexcept
    {
        const bool v = on && hasTwoHoldSides();
        if (v) holdSides[kHoldLeft].cut.store (false);   // 22.24: as setHold
        holdSides[kHoldLeft].on.store (v);
    }
    bool isHoldLeftOn() const noexcept  { return holdSides[kHoldLeft].on.load(); }
    bool isSplitOn() const              { return juce::roundToInt (apvts.getRawParameterValue (Parameters::ID::layerMode)->load()) == 2; }
    bool hasTwoHoldSides() const        { return isSplitOn() || anyPinnedA.load() || anyPinnedB.load(); }

    // Story 22.20 - keyboards by MIDI input DEVICE (standalone only). Each enabled input gets a slot
    // (up to kMaxDevices) and a row in a one-time configuration (Settings.json "Keyboards"): its
    // controller profile (or none) and its layer - follows the selection (today's rule: A / B / A+B
    // and SPLIT), or pinned to A or B (ignores the selection and SPLIT; its keys, bend, mod wheel and
    // knobs reach that layer only). Inside the processor a device's notes travel on an internal
    // carrier channel, kFirstCarrierChannel + slot (2..9); channel 1 stays the no-device path
    // (screen keys, computer keys, agent notes, a DAW track), exactly as before. Not a parameter:
    // no preset, LiveState or DAW state carries the rows; RESET, RANDOM and a load leave them.
    static constexpr int kMaxDevices = 8;
    static constexpr int kFirstCarrierChannel = 2;
    static constexpr int kKeyKinds = kMaxDevices + 1;    // key kind 0 = no device, 1 + slot = a device
    enum KeyboardLayer { kFollow = 0, kPinA = 1, kPinB = 2 };
    static constexpr const char* kNoProfile = "none";    // a row without controller profile
    struct KeyboardRow
    {
        juce::String name;        // the MIDI input's name (two inputs of one name share the row)
        juce::String profile;     // a profile's name, kNoProfile, or "" = first-seen default (match, else Generic)
        int layer = kFollow;
    };
    // Settings.json's "Keyboards" text -> rows. A bad entry is dropped (its device then comes back
    // with the first-seen default); an unknown layer = follows; a profile not in `knownProfiles`
    // (if given) = "" (the first-seen default). Pure - JASS_Render --selftest checks it.
    static std::vector<KeyboardRow> parseKeyboardRows (const juce::String& json, const juce::StringArray* knownProfiles = nullptr);
    static juce::String keyboardRowsToJson (const std::vector<KeyboardRow>& rows);
    // What the KEYS dialog shows (message thread): every known row, whether its device is enabled
    // now, the slot it plays through (-1 = none) and the profile that acts for it.
    struct KeyboardInfo
    {
        juce::String name, profile, activeProfile;
        int layer = kFollow;
        bool enabled = false;
        int slot = -1;
    };
    std::vector<KeyboardInfo> getKeyboards() const;
    // Story 7.8: a keyboard device plays through a slot now (message thread) - INPUT may fold.
    bool anyKeyboardDevice() const
    {
        for (int s = 0; s < kMaxDevices; ++s)
            if (! deviceSlots[(size_t) s].freeing && slotActive[(size_t) s].load())
                return true;
        return false;
    }
    void setKeyboardRow (const juce::String& name, const juce::String& profile, int layer);   // message thread; applies at once, persists
    void removeKeyboardRow (const juce::String& name);                                        // an absent device's row only
    bool keyboardsOverflow() const noexcept { return deviceOverflowCount > 0; }               // more than kMaxDevices inputs on
    int  getKeyboardsRevision() const noexcept { return keyboardsRevision; }                  // bumps when the dialog's content changed
    // The layer a live key on `channel` is pinned to this block: kFollow for channel 1 and every
    // channel that is no device's carrier (any thread; the editor's STEP SEQ record asks).
    int  pinOfChannel (int channel) const noexcept
    {
        if (channel < 2 || channel > 16) return kFollow;
        if ((blockPinMaskA.load() >> channel) & 1u) return kPinA;
        if ((blockPinMaskB.load() >> channel) & 1u) return kPinB;
        return kFollow;
    }
    // JASS_Render --selftest seams (no hosted gate, nothing persisted). setDeviceRowForTest makes
    // `slot` a device: `profile` (nullptr = none) is appended to the profile list and acts for it.
    // injectDeviceMidiForTest queues a message as if that device had sent it (next processBlock).
    // 22.22: `name` = the device's port name ("" = "test device <slot>"), for padPort / displayPort.
    void setDeviceRowForTest (int slot, const ControllerProfiles::Profile* profile, int layer, const juce::String& name = {});
    void injectDeviceMidiForTest (int slot, const juce::MidiMessage& m, int offset);
    void releaseDeviceForTest (int slot);     // as if the device were unplugged (its slot stays free)
    // 22.20: one controller poll tick, as the timer would run it (no folder rescan).
    void pollControllersForTest() { controllerTicks = 0; pollControllers(); }
    // JASS_Render --selftest: the bend / mod wheel a layer played the last block with (22.19).
    float layerBendForTest (bool layerB) const noexcept  { return layerB ? pitchBendB : pitchBend; }
    float layerWheelForTest (bool layerB) const noexcept { return layerB ? modWheelB : modWheel.load(); }
    // HOLD ends to make room for something else (step preview, a figure starting, KEYBOARD off, an
    // agent render): the held chord is CUT, sustain pedal or not (22.24). The flag goes first, so a
    // block that sees HOLD off sees the cut too; latchHeldKey consumes it. HOLD's own switch
    // (setHold / setHoldLeft) hands the notes to the pedal instead.
    void endHold() noexcept             { for (auto& h : holdSides) { h.cut.store (true); h.on.store (false); } }
    // 22.24 --selftest seams: an overflow input's message (a ninth keyboard: the no-device path),
    // the voices that render / that the pedal holds, the channels a new note would be held on, the
    // keyboards whose pedal is down (bit = carrier channel) and their pedalled keys.
    void injectOverflowMidiForTest (const juce::MidiMessage& m, int offset);
    static constexpr int kPickSettleTicksForTest = 9;   // == kPickSettleTicks (static_assert below it)
    int  activeVoicesForTest (bool layerB) const             { return (layerB ? engineB : engineA).activeVoices(); }
    // 21.19: a word for VOCODER that is not in the store, and the word's clock
    void setVocoderWordForTest (bool layerB, const SampleSet* word) noexcept { (layerB ? engineB : engineA).setVocoderWordForTest (word); }
    const Vocoder::Analysis& vocoderForTest (bool layerB) const noexcept { return (layerB ? engineB : engineA).vocoderForTest(); }
    // 21.20: the bars - a band's level as the layer's voices read it. Any thread.
    float vocoderBandLevel (bool layerB, int band) const noexcept { return (layerB ? engineB : engineA).vocoderShownLevel (band); }
    const Parameters::PatchParams& params (bool layerB) const noexcept   { return (layerB ? engineB : engineA).params(); }
    void setVocoderSetPendingForTest (const juce::String& id, bool pending) { setVocoderSetPending (id, pending); }
    std::vector<double> ensemblePhasesForTest (bool layerB) const { return (layerB ? engineB : engineA).ensemblePhasesForTest(); }   // 21.18
    int  pedalHeldVoicesForTest (bool layerB) const          { return (layerB ? engineB : engineA).pedalHeldVoices(); }
    std::uint32_t sustainedChannelsForTest (bool layerB)     { return (layerB ? engineB : engineA).sustainedChannelsForTest(); }
    std::uint32_t carrierPedalsForTest() const noexcept      { return carrierPedalMask.load(); }
    bool pedalledKeyForTest (int slot, int note) const noexcept { return isPedalled (kFirstCarrierChannel + slot, note); }
    // 22.15: a control-channel note (agent / MCP note.on) - HOLD never keeps it and it never becomes
    // HOLD's note, so note.off / notes.off / a dropped connection still silence it.
    void setAgentNote (int n, bool down) noexcept
    {
        if (n < 0 || n > 127) return;
        auto& bits = n < 64 ? agentNotesLo : agentNotesHi;
        if (down) bits.fetch_or (1ULL << (n & 63)); else bits.fetch_and (~(1ULL << (n & 63)));
    }

    bool isHoldOn() const noexcept  { return holdSides[kHoldMain].on.load(); }
    // Selftest seam: the drone is standalone-only, and the render rig is no standalone (a
    // standalone-type processor would read and write the player's AppData). Lifts the gate.
    void allowDroneForTest() noexcept { droneForTest = true; }
    // Selftest seam, same reason: the standalone's clock rules - drums and figures negotiate their
    // starts among themselves, no host lock (processBlock's `hosted` = false).
    void standaloneClockForTest() noexcept { standaloneClockForTestOn = true; }

    // RANDOM: the roll picks among ALL modules which ones play, and turns only those - a module
    // the roll leaves switched off keeps its knobs (maintainer 2026-12-31). Guards keep the
    // result audible. The editor then shows the modules that are on and hides the others.
    void randomize();

    // Reset everything to defaults, then apply the Init patch (initPatchOverrides, both layers).
    void resetToDefault();
    // The Init patch where it differs from the parameters' declared defaults (plain values), for
    // both layers: A = OSC 1..3 on, MATRIX off; B (21.6) = a punchy saw bass (filter swept by LFO 1
    // One-Shot), so a Split sounds two clearly different sounds at once. The declared defaults stay untouched (old presets
    // read missing => default). RESET applies it, Shift+reset and zone resets go back to it.
    static const std::vector<std::pair<juce::String, float>>& initPatchOverrides();

    // Pitch ratio of the note a layer is playing (relative to C4 = note 60); 1.0 when nothing
    // sounds there. Used by the editor so the OSC FREQ knobs show the actually-played frequency.
    // Per layer (2026-12-10): with SPLIT a key on B's side moved A's FREQ knobs too, and A's OSCs
    // looked as if they were playing.
    float getNoteRatio (bool layerB) const { return noteRatio[layerB ? 1 : 0].load(); }

    // Which step PERC is on, for the grid's playhead (Story 16.1). Plain atomic read.
    int getPercStep() const { return percStepDisplay.load(); }
    // The sequencer patterns (AD-14): the grid writes cells here from the message thread, the
    // audio thread reads them per block. Not parameters — a DAW never sees them as such.
    PatternStore&       getPatterns()       noexcept { return patterns; }
    const PatternStore& getPatterns() const noexcept { return patterns; }
    // Per lane (Story 21.8; lane = layer, 0 = A, 1 = B):
    // MIDI note the lane's STEP SEQ is sounding, or -1. For the on-screen keyboard only.
    int getSeqNote (int lane) const { return lanes[(size_t) lane].noteDisplay.load(); }
    // Step the lane's STEP SEQ is on (0-based), or -1. Drives the module's playhead, like PERC's grid.
    int getSeqStep (int lane) const { return lanes[(size_t) lane].stepDisplay.load(); }
    // One step's length in seconds as last resolved (SYNC against the tempo, or RATE). The GATE
    // preview plays a step for gate% of this, so what you hear while turning is what the figure
    // will play (maintainer 2026-10-10: the preview held every note the same length).
    double getSeqStepSeconds (int lane) const { return lanes[(size_t) lane].stepSecondsDisplay.load(); }

    // Move every LATCHED sequencer root. The pattern keeps running after the key is released, so
    // an octave shift has no held note left to move — the editor sends the ±12 here instead, and
    // each figure follows the octave keys exactly as a held key would have moved it.
    // Only the layer being edited moves (maintainer 2026-11-24, review E1): A, B, or both with A+B
    // — in a Split the other hand's figure stays where it is.
    void transposeSeqLatch (int semitones)
    {
        const int focus = getLayerFocus();
        for (auto& l : lanes)
            if (focus == 2 || focus == l.index)
            {
                if (const int r = l.latchedRoot.load(); r >= 0)
                    l.latchedRoot.store (juce::jlimit (0, 127, r + semitones));
                else if (const int s = l.resumeRoot.load(); s >= 0)   // 22.6: stopped - Play comes back shifted
                    l.resumeRoot.store (juce::jlimit (0, 127, s + semitones));
            }
    }
    // Is any latched figure running? (SPACE stops them — the editor needs to know whether there is
    // anything to stop before it falls through to the Karplus pluck.)
    bool isSeqLatched() const
    {
        for (const auto& l : lanes)
            if (l.latchedRoot.load() >= 0) return true;
        return false;
    }
    bool isSeqLatched (int lane) const { return lanes[(size_t) lane].latchedRoot.load() >= 0; }
    // Control 'voices' (diagnosis): what renders now, per layer, and what could be playing it.
    juce::var describeVoices() const
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("a", engineA.describeVoices());
        o->setProperty ("b", engineB.describeVoices());
        o->setProperty ("latchA", lanes[0].latchedRoot.load());
        o->setProperty ("latchB", lanes[1].latchedRoot.load());
        o->setProperty ("hold", holdSides[kHoldMain].on.load());
        o->setProperty ("holdLeft", holdSides[kHoldLeft].on.load());
        o->setProperty ("drone", holdSides[0].droneOn || holdSides[1].droneOn);
        o->setProperty ("droneLeft", holdSides[kHoldLeft].droneOn);
        o->setProperty ("heldKeys", anyKeyDown());
        o->setProperty ("devices", describeDevices());   // 22.20: the keyboards (rows, slots, profiles)
        return juce::var (o);
    }
    // 22.20: [{name, profile, layer, enabled, slot}] - state.get and voices (message thread).
    juce::var describeDevices() const;

    // True when a DAW hosts us (VST3). The host then owns mute, level and tempo, and the MASTER
    // module is shown locked + dimmed in the rack (AD-13, Story 18.1): masterOn/masterVol are
    // ignored, the tempo is the host's, and the MasterVol/MasterTempo mod targets are dead.
    bool isHostedByDaw() const noexcept { return wrapperType != wrapperType_Standalone; }
    int  getSeqLatchRoot (int lane) const { return lanes[(size_t) lane].latchedRoot.load(); }   // -1 when not latched
    // Stop every latched figure. Clearing the root is enough: the next block sees nothing playing,
    // releases the sounding note and re-arms the pattern at step 0, exactly as letting go of the
    // key did before the latch existed. 22.6: the root is remembered, so a transport Play can
    // start the figure again where it was (PatternLane::resumeRoot).
    void stopSeqLatch()
    {
        for (const auto& l : lanes)
            stopSeqLatch (l.index);
    }
    // 22.7: one lane only (a Record pad and a pinned keyboard's Stop stop their layer; the other one keeps running).
    void stopSeqLatch (int lane)
    {
        auto& l = lanes[(size_t) lane];
        if (const int r = l.latchedRoot.load(); r >= 0)
            l.resumeRoot.store (r);
        l.latchedRoot.store (-1);
        l.resumeEntry.store (false);
        l.anchorPpq.store (-1.0);
    }
    int  getSeqResumeRoot (int lane) const { return lanes[(size_t) lane].resumeRoot.load(); }   // -1 = none
    bool isSeqRecordArmed (int lane) const { return lanes[(size_t) lane].recordArmed.load(); }  // 15.4 cursor in this lane
    // Start a lane's latched figure without a key — used when a preset whose STEP SEQ is ON is
    // loaded, so the patch plays itself the moment it arrives instead of waiting to be touched. It
    // also ends HOLD (22.14): the instrument IS playing now, and hearing a held C4 under a
    // bass figure is exactly the confusion this is meant to remove.
    // 19.1 render: HOLD sounds (the drone or a held key; audio thread / under the callback lock),
    // stepping it aside switches HOLD off for the render (it comes back when the render ends),
    // and whether any voice of either layer still plays.
    bool isDroneSounding() const noexcept
    {
        for (const auto& h : holdSides)
            if (h.droneOn || ! h.latched.empty()) return true;
        return false;
    }
    void stepDroneAside() noexcept          { endHold(); }
    bool anyVoiceSounding() const           { return engineA.isSounding() || engineB.isSounding(); }

    void startSeqLatch (int lane, int midiNote)
    {
        lanes[(size_t) lane].latchedRoot.store (juce::jlimit (0, 127, midiNote));
        endHold();
    }
    // The same for a figure that is brought BACK - Play, STOP/PLAY, a function pad: it does not wait
    // for the drums' downbeat but enters at once, on the step it would be on (StepSequencer::enterAt).
    // A key and a loaded preset keep startSeqLatch: they start the figure on its first step.
    void resumeSeqLatch (int lane, int midiNote)
    {
        lanes[(size_t) lane].resumeEntry.store (true);   // before the root: the block that sees the root sees the flag
        startSeqLatch (lane, midiNote);
    }

    // Sound one PERC lane once — the grid plays a step as it is placed. Message thread → audio
    // thread through one atomic; the block consumes it.
    // `velocity` (16.6): the strength the step will play at - the PERC ring's soft hit (Shift + ENTER)
    // is heard softer with VEL on. One atomic carries both: lane in the low byte, velocity above.
    void auditionPercLane (int lane, int velocity = 127)
    {
        percAuditionLane.store (lane < 0 ? -1 : (lane & 0xff) | (juce::jlimit (1, 127, velocity) << 8));
    }
    // STOP latch in the PERC header (maintainer 2026-10-10: a way to pause the drums while
    // editing the grid). Held = the pattern stands still and the playhead goes out; the module
    // stays on, the kit stays loaded, and a grid click still sounds its lane. Releasing it
    // starts the pattern on step 1 (the falling-edge reset in processBlock does that). Runtime
    // state like COPY, not a parameter: it is a hand on the transport, not part of the patch.
    // Holding the pattern also ends a live recording (22.10: recording needs the pattern running).
    void holdPerc (bool hold) { if (hold) percRecording.store (false); percHeld.store (hold); }
    bool isPercHeld() const   { return percHeld.load(); }

    // Story 22.10 — PERC live recording (message thread). On: the STOP latch is released (a standing
    // pattern starts on step 1, a running one keeps running) and every pad hit is quantised into
    // the grid. Refused (false) in a DAW - the controller paths are standalone only - and while PERC
    // is switched off. Off: recording ends, the pattern keeps running. Stop (STOP latch, transport
    // Stop) and switching PERC off end it too.
    bool setPercRecording (bool on)
    {
        if (! on) { percRecording.store (false); return true; }
        if ((isHostedByDaw() && ! percRecordingForTestOn) || *apvts.getRawParameterValue (Parameters::ID::percOn) < 0.5f)
            return false;
        holdPerc (false);
        percRecording.store (true);
        return true;
    }
    bool isPercRecording() const { return percRecording.load(); }
    // 15.11: a figure that is being written grows by one step - LEN of that layer's STEP SEQ plus
    // one, false at the maximum. Not an edit of both layers: the A+B link does not carry it to B.
    bool growSeqLength (int lane);
    // Story 16.5: the base tempo of the last block (the host's in a DAW, MASTER standalone), before
    // any LFO modulation of the MASTER tempo. PERC's SAVE MIDI writes it; before the first block, MASTER.
    double getRunningBpm() const
    {
        const double b = runningBpm.load();
        return b > 0.0 ? b : (double) apvts.getRawParameterValue (Parameters::ID::syncTempo)->load();
    }
    // JASS_Render --selftest only: the Rig is the DAW path, where setPercRecording refuses.
    void setPercRecordingForTest (bool on) { holdPerc (false); percRecording.store (on); }
    // ...and for the paths that must go through setPercRecording itself (Record on a marked PERC,
    // PERC's function pad - the editor's routing): the hosted gate alone is lifted, PERC off still refuses.
    void allowPercRecordingForTest() noexcept { percRecordingForTestOn = true; }

    // Story 22.6 — the controller's transport (message thread; standalone, like every controller
    // path). Stop = SPACE (stopSeqLatch) plus PERC's STOP latch; Play = the latch released (PERC
    // starts on step 1) plus every STEP SEQ that is switched on and stands still restarted on the
    // root it had, entering on the drums' downbeat (the quantised entry from silence). Play never switches a
    // module on and changes nothing that runs; a lane with no root to go back to stays silent
    // until a key is played. ARP is not driven: it plays held keys.
    void transportStop();
    void transportPlay();
    // Story 22.21 ("@playStop", one STOP/PLAY button): anything runs - PERC on and not held, a
    // figure sounding, or a STEP SEQ step recording armed. Message thread.
    bool transportRunning() const;
    // "@record" / "@stop" presses for the editor, which owns the write cursor (15.4): it compares
    // these counters with the values it last saw (odd record difference = toggle, any stop = off).
    // 22.23: one Record counter per mark layer - a press counts for its device's mark layer.
    int getTransportRecordRequests (int markLayer) const noexcept { return transportRecordRequests[(size_t) (markLayer & 1)].load(); }
    int getTransportStops() const noexcept          { return transportStops.load(); }
    // Story 22.25: the transport of a keyboard PINNED to a layer (Always A / B) is that layer's STEP
    // SEQ alone - PERC and the other figure run on. Its Stop stops the lane here and counts, so the
    // editor ends a write ring in THAT lane only; its Play only counts - the root a figure that never
    // ran plays on is the editor's (the reference it was written against); its Record has its own
    // counter, because the editor then stops that lane alone instead of the whole transport.
    // A keyboard that follows the view keeps the transport of 22.6: everything.
    bool transportRunning (int lane) const;   // that lane's figure sounds or is being written
    int getLaneStops (int lane) const noexcept          { return transportLaneStops[(size_t) (lane & 1)].load(); }
    int getLanePlays (int lane) const noexcept          { return transportLanePlays[(size_t) (lane & 1)].load(); }
    int getPinnedRecordRequests (int lane) const noexcept { return transportRecordPinned[(size_t) (lane & 1)].load(); }

    // Story 22.7 / 22.26 — function pads (standalone; the active profile's "pads"). The state of a
    // pad's module, which its light shows and its press is decided from (message thread): Off =
    // module switched off, Recording = STEP SEQ write cursor in that lane / PERC live recording,
    // Playing = the figure latched / PERC not held. PERC's two pads answer the same state.
    ControllerProfiles::PadState getFunctionPadState (ControllerProfiles::PadTarget target) const;
    // Presses per target (ControllerProfiles::PadTarget as int), counted on the audio thread and
    // added up by the poll; the editor compares with what it last saw and acts (stepFunctionPad).
    int getFunctionPadRequests (int target) const noexcept { return fnPadRequests[(size_t) target]; }

    // Current LFO oscillation value (-1..+1, already scaled by depth) for the
    // editor's live modulation rings. Driven by a dedicated display LFO that
    // mirrors the patch's LFO params and runs even when no note sounds.
    // Per-LFO (for the rings) — of the layer the rack edits (AD-16: A unless the focus is B).
    float getLfoDisplayValue(int i) const
    {
        return (isFocusB() ? engineB : engineA).getLfoDisplayValue(i);
    }
    // ...of a given layer: the A+B view shows frames of both layers at once (2026-11-23).
    float getLfoDisplayValueOf(bool layerB, int i) const
    {
        return (layerB ? engineB : engineA).getLfoDisplayValue(i);
    }
    // 20.1: a preset / DAW-state load restarts every GLOBAL LFO (a global One-Shot then sweeps once
    // from "now"). Message thread sets, the audio thread consumes it once. Both layers.
    void requestGlobalLfoRearm() noexcept { engineA.requestGlobalLfoRearm(); engineB.requestGlobalLfoRearm(); }
    // Voices whose key is down in layer A / B (JASS_Render --selftest: hanging notes, mono glide).
    int layerKeysDown (bool layerB) const { return (layerB ? engineB : engineA).keysDown(); }
    float getChaosDisplayValue(int i) const { return chaosDisplay[i & 1].load(); } // 0=X, 1=Y (for the rings)
    float getModWheelValue() const { return modWheel.load(); }                     // 22.2: CC 1, 0..1 (rings, selftest)
    // The wheel layer B plays (its own while a keyboard is pinned, else A's) - for B's rings.
    float getModWheelValue (bool layerB) const { return layerB ? modWheelBShown.load() : modWheel.load(); }
    // 22.2 addendum: the on-screen wheels in KEYBOARD (message thread). Not MIDI, so they also
    // work in a DAW; the last mover - mouse or hardware - wins.
    float getPitchBendShown() const { return pitchBendShown.load(); }              // -1..1
    void setScreenPitchBend (float v) { screenBend.store (juce::jlimit (-1.0f, 1.0f, v)); screenBendPending.store (true); }
    void setScreenModWheel (float v)  { modWheel.store (juce::jlimit (0.0f, 1.0f, v)); }

    // Name of the currently loaded/active preset (shown in the header). It is
    // persisted into the LiveState file so it survives a restart. Touched only
    // on the message thread (editor + LiveState save).
    juce::String getCurrentPresetName() const { return currentPresetName; }
    void setCurrentPresetName(const juce::String& n) { currentPresetName = n; }

    // "Modified since last load/save?" → the header shows "Current State" instead
    // of the (now stale) preset name. Determined by comparing the live parameter
    // values against a snapshot taken at the last clean point (load/save/random/
    // reset). Done by value-compare rather than a change-listener because APVTS
    // delivers value-tree change callbacks asynchronously, which would race the
    // "clear after load" and leave the flag permanently set.
    bool isPresetModified() const;
    void markPresetClean();                       // snapshot current values as the clean baseline
    void markLayerBClean();                       // ...for layer B only, after a load into B (keeps A's)
    void restoreModifiedState(bool modified);     // on LiveState load: clean baseline, or force "modified"

    // Story 22.1 — controller profiles (standalone only; in a DAW the host maps controllers itself).
    // Message thread. 22.20: a profile acts per device (the KEYS dialog picks it); these list the
    // profiles the Controllers folder holds.
    juce::StringArray getControllerProfileNames() const;
    int  getControllerProfilesRevision() const noexcept { return controllerRevision; }   // bumps on a reload
    // JASS_Render --selftest only: device 0 becomes a following keyboard with `profiles[0]` (none if
    // empty), then the CC path (captureControllers + pollControllers) runs on `midi` as that device's
    // - whatever the wrapper type.
    void runControllersForTest (std::vector<ControllerProfiles::Profile> profiles, const juce::MidiBuffer& midi);
    bool anyControllerCapturedForTest() const noexcept
    {
        for (const auto& c : devCap)
            for (const auto& d : c.ccDirty) if (d.load() != 0) return true;
        return false;
    }

    // Story 22.5 — knobs follow the module. Message thread. The processor owns the selection and
    // its bank; the editor pushes what the rack shows (only on change) and reads the selection back
    // to draw the marker. A frame is keyed by the rack's layout-entry id (the layer-A id) plus the
    // layer of the frame on screen — never by an index.
    struct ControllerFrame
    {
        juce::String entryId;                                    // layout-entry id (layer-A id)
        bool layerB = false;                                     // the frame on screen is B's
        std::vector<ControllerProfiles::ModuleControl> controls; // countable controls, all banks, display order
        juce::String enableParam;                                // the frame's on/off parameter as it uses it (B frame: the "b" id); "" = none
        juce::String title;                                      // 22.13: module title + layer ("FILTER A", "FILTER A+B"), built by the editor
    };
    // Story 22.13: the editor's readout of a parameter as the rack shows it - caption, value text
    // and, for a knob, its 0..1 position (bar01 < 0 = no bar). False = not on screen. Set and
    // cleared by the editor; called on the message thread only.
    std::function<bool (const juce::String& paramId, juce::String& caption, juce::String& text, float& bar01)> controllerReadout;
    // Story 22.23 - ONE MARK PER LAYER (0 = A, 1 = B): entry id + raw bank each. A device slot uses
    // the mark of the layer it plays (markLayerFor). A mark resolves to the on-screen frame of its
    // entry - its own layer's frame if shown, else the entry's other-layer frame; none = inactive
    // (remembered, its keyboard's knobs fall to their fallbacks).
    struct ControllerSelection
    {
        bool valid = false;                                      // the mark is set (it may be inactive)
        bool active = false;                                     // ...and resolves to a frame on screen
        juce::String entryId;
        bool frameLayerB = false;                                // the frame it resolves to is B's
        int bank = 0, bankCount = 0;                             // 0-based, clamped to the frame; the marker shows bank + 1 "/" bankCount
    };
    // The selectable frames on screen in reading order (frames without a countable control are
    // dropped). 22.23: never drops or rewrites a mark - a mark whose entry is gone turns inactive.
    void setControllerFrames (std::vector<ControllerFrame> frames);
    // 22.23: the frames the view hides although their own layer shows them (view A: B's modules).
    // A mark whose module is on no shown frame resolves to these last (knobs and display keep it;
    // knob 8 never walks them). Call before setControllerFrames.
    void setControllerFramesOffView (std::vector<ControllerFrame> frames) { controllerFramesOffView = std::move (frames); }
    // A click / touch on a frame (`layerB` = the frame's layer): marks the entry for the click's
    // mark layer (clickMarkLayer). False = refused: the active profile has no "@module" / "@select"
    // entry, or the entry is on no frame in the list. Selecting the marked module again keeps its bank.
    bool selectControllerModule (const juce::String& entryId, bool layerB);
    // 22.23: what a press on a frame does - its title bar on a frame carrying a drawn mark unmarks
    // that mark (the click's layer's first), anything else selects (selectControllerModule).
    void controllerModuleTouched (const juce::String& entryId, bool layerB, bool titleBar);
    void clearControllerSelection();                             // BOTH marks; the editor calls it on a preset load
    ControllerSelection getControllerSelection (int markLayer) const;
    ControllerSelection getControllerSelection() const { return getControllerSelection (0); }   // mark A (one-follower selftests)
    int  getMarkRevision (int markLayer) const noexcept { return markRevision[(size_t) (markLayer & 1)]; }   // R8: that mark or its frame changed
    int  getControllerSelectionRevision() const noexcept { return controllerSelRevision; }   // bumps when a drawn mark or its frame changes
    bool controllerProfileSelectsModules() const;                // a device's profile has "@module" / "@select"
    // 22.23: the mark layer of a device slot - pinned A / B, else the focus (A+B -> A); -1 / no
    // device = the focus's. clickMarkLayer: a click on a frame (M1) - the focus (A+B -> A), in A+B
    // a B frame marks B while a keyboard pinned to B is connected.
    int  markLayerFor (int slot) const;
    int  focusMarkLayer() const { return getLayerFocus() == 1 ? 1 : 0; }
    int  clickMarkLayer (bool frameB) const;
    // 22.23: a mark is drawn - the focused layer's always (A+B: both), the other layer's in view A /
    // B only while a keyboard pinned to that layer is connected. (Valid and active still apply.)
    bool controllerMarkShown (int markLayer) const;
    // JASS_Render --selftest only (device 0, see runControllersForTest).
    bool controllerShiftHeldForTest() const noexcept { return devCap[0].shiftHeld.load(); }
    // 22.21, selftest only: the Shift a slot's controls see (its own or a peer's), and its peer mask.
    bool shiftHeldForTest (int slot) const noexcept         { return shiftHeldFor (slot); }
    std::uint32_t shiftPeersForTest (int slot) const noexcept { return shiftPeers[(size_t) slot].load(); }
    // The marked module across a restart: what the standalone reads from / writes to Settings.json.
    // 22.23: one value = an old file (only "MarkedModule": it seeds both marks); two = both keys.
    void setMarkedRestoreForTest (const juce::String& s) { markedRestore = { s, s }; markedRestorePending = s.isNotEmpty(); }
    void setMarkedRestoreForTest (const juce::String& a, const juce::String& b)
    { markedRestore = { a, b }; markedRestorePending = a.isNotEmpty() || b.isNotEmpty(); }
    juce::String markedModuleSettingForTest (int markLayer = 0) const { return markedModuleSetting (markLayer); }
    void controllerInputsChangedForTest() { controllerInputsChanged (0); }
    // Story 22.3, selftest only: hand PERC a kit directly (nullptr = the store again), read a
    // lane's roll, and the channel the pads are read on.
    void setPercKitForTest (const SampleSet* kit) { percKitForTest = kit; }
    bool isPercLaneRollingForTest (int lane) const { return perc.isRolling (lane); }
    // 22.20: device 0's pads channel while it is a device (the selftest's), else the no-device
    // path's (GM's 10 - a DAW track, the selftest rig).
    int  getDrumChannel() const noexcept { return (slotActive[0].load() ? devicePads[1] : devicePads[0]).drumChannel.load(); }
    // Story 22.13, selftest only: one tick of the display's view (no port needed).
    void displayViewForTest (juce::String& line1, juce::String& line2) { DisplayRows v; displayView (v); line1 = v.line1; line2 = v.line2; }
    // Story 22.22, selftest only: one tick of the view as the MPK's three rows; the relative sums a
    // device's capture holds (channel 1..11); the MPK reports capture saw; the feed slot; whether
    // an update would open the MPK's output (never in JASS_Render).
    ControllerProfiles::MpkRowsText mpkRowsForTest() { DisplayRows v; displayView (v); return v.mpk; }
    int ccTwosForTest (int slot, int channel, int cc, bool held) const noexcept
    { return devCap[(size_t) slot].ccTwos[(held ? kCcSlots : 0) + (size_t) ((channel - 1) * 128 + cc)].load(); }
    int  mpkModeForTest (int slot) const noexcept   { return devCap[(size_t) slot].mpkMode.load(); }
    bool mpkResendForTest (int slot) const noexcept { return devCap[(size_t) slot].mpkResend.load(); }
    bool mpkQueryForTest (int slot) const noexcept  { return devCap[(size_t) slot].mpkQuery.load(); }
    bool padsDroppedForTest (int slot) const noexcept { return devCap[(size_t) slot].padsDropped.load(); }
    int  mpkFeedSlotForTest() const { return mpkSlot(); }
    bool mpkFeedOpensForTest() { updateMpkPort(); return mpkOut != nullptr; }
    // Story 9.6 - the standalone rig of JASS_Render --selftest. JASS_Render sets the switch before
    // any processor exists: no selftest, render or dump ever opens a MIDI output, also not as a
    // standalone (the pad lights' and the MPK screen's ports are real devices on the player's desk;
    // until 9.6 only the wrapper type kept JASS_Render out).
    static bool& midiOutForbiddenForTest() noexcept { static bool forbidden = false; return forbidden; }
    bool padLedPortOpenForTest() const noexcept { return padLedOut != nullptr; }
    bool pluckRequestedForTest() const noexcept { return pluckRequested.load(); }   // PLUCK pressed, not yet taken by a block
    void stopLiveStateTimerForTest() { stopTimer(); }                // ...which is why the real timer is stopped: a pumped loop would let it fire in the middle of a check
    void liveStateTimerForTest()     { timerCallback(); }            // the 1.5 s timer's tick: nothing pumps a loop in a selftest
    void stopControllerPollForTest() { controllerPoll.stopTimer(); } // the checks poll by pollControllersForTest
    static constexpr int kDisplayTurnTicksForTest = 45;   // 22.13: the turn view's ticks (~1.5 s); kDisplayTurnTicks below

    // Story 19.1 - the control channel (standalone only; %AppData%\JASS\control.json names the port).
    // The editor-bound commands reach the editor's own handlers through these, so a preset loaded
    // from outside gets the name label, rack layout, clean flag and controller selection exactly as
    // a LOAD click does. The editor fills them in its constructor and clears them in its
    // destructor; empty = no editor (the command then answers "no editor"). Message thread only.
    struct EditorHooks
    {
        // scope: -1 = what the header's LOAD would do (the layer selection decides), else
        // PresetIO::LoadScope as int (0 KeepLayerB, 1 IntoLayerB, 2 Whole). Returns "" on success
        // or the error; `migrated` = the file was upgraded in place; `info` (21.13) = a note that is
        // no error (a load into B left the beat / tempo behind). Never opens a dialog.
        std::function<juce::String (const juce::File& file, int scope, bool& migrated, juce::String& info)> loadPreset;
        // SAVE: file, clean flag, name label. Returns "" or the error (the file could not be written).
        std::function<juce::String (const juce::File& file)> savePreset;
        std::function<void()> resetContent;                       // the header's RESET
        std::function<void()> resetLayout;                        // MODULES > Reset layout
        std::function<void()> revealEnabled;                      // "on => visible" after a module switch
        // session.end put the player's state back: rack layout, name label, picks and controller
        // selection follow as after a load (the clean flag is restored by the processor after it).
        std::function<void()> stateRestored;
        // Story 19.1 stage 2 - window.capture: a PNG of the editor as on screen (scale 1 or 2).
        // Returns "" or the error (the file could not be written).
        std::function<juce::String (const juce::File& file, float scale)> captureWindow;
    };
    EditorHooks editorHooks;
    int  getControlPort() const noexcept;          // 0 = channel off
    // 19.1 stage 2: render refuses while a preset's PERC kit is still being fetched (any thread).
    bool isPercKitPending() const noexcept { return percKitPending.load(); }
    bool isPercKitMissing() const noexcept { return percKitMissing.load(); }   // 12.8
    // 12.8: a selector whose set was called missing gets it when the store has it after all. Message thread.
    void retryMissingSets();
    // 19.1 stage 2: bumped by every prepareToPlay - render aborts when it changes mid-render.
    int getPrepareGeneration() const noexcept { return prepareGeneration.load(); }
    // The title strip's tag: " [control :7788]" (+ " · session"), " [control :7788 failed]",
    // " [control.json invalid]" or "" (no control.json). The editor polls it.
    juce::String controlTitleSuffix() const;

    // Agent sessions (19.1, maintainer 2026-12-04, option b). begin: snapshot the state the LiveState
    // would hold (+ name, modified flag) and pause LiveState saving (the 1.5 s save and the one on
    // quit). end: put the snapshot back on screen as a load would, resume saving. Commands that
    // change the sound are refused outside a session (ControlCommands). Message thread.
    bool beginControlSession();                     // false = one is running already
    bool endControlSession();                       // false = none was running
    bool isControlSession() const noexcept { return controlSession; }
    juce::String getControlSessionPresetName() const { return sessionPresetName; }

private:
    // Story 12.6: the startup preload of the Samples folder runs here instead of blocking the
    // constructor. Four-layer piano sets are ~1.2 GB decoded, which used to be dead time before
    // the window even appeared. Sets appear in the SET combo as they arrive; anything a preset
    // actually needs is still resolved by name on demand (PresetIO), so sound is never missed.
    struct SamplePreloadThread : juce::Thread
    {
        SamplePreloadThread (SynthyProcessor& p) : juce::Thread ("JASS sample preload"), owner (p) {}
        void run() override;

        // "A preset wants this set." Jumps the queue: the loader finishes its current set, then
        // loads this one and selects it, before carrying on with the rest of the folder. Called
        // from the message thread (preset load), read by the loader — hence the lock.
        // `targetParamId` is the selector the set belongs in once it arrives (the SAMPLER's SET or
        // PERC's KIT) — a patch can be waiting for one of each, so the request carries its own
        // destination instead of the loader assuming the sampler.
        void request (const juce::String& setName, const juce::String& targetParamId);
        // Generation of the newest request for THAT selector. Per-selector, not global: a patch
        // asking for an instrument and a kit issues two requests, and a single counter would let
        // the second declare the first one stale.
        int  currentGeneration (const juce::String& targetParamId) const;
        // Withdraw the pending request for that selector (queued or already loading).
        void cancel (const juce::String& targetParamId);

    private:
        struct Request { juce::String name, target; int gen = 0; };
        Request takeRequest();
        void loadRequested (const Request& r);
        SynthyProcessor& owner;
        juce::CriticalSection requestLock;
        std::vector<Request> queue;             // at most one entry per selector
        // Generation per selector (samplerSet, bsamplerSet, percKit — AD-16 added the third).
        std::map<juce::String, int> generations;   // guarded by requestLock
    };
    SamplePreloadThread samplePreload { *this };

    // Select a sample set by index (message thread). Used by the loader once a requested set
    // has arrived; `generation` guards against a preset that was loaded in the meantime.
    void selectSamplerSet (int index, int generation, const juce::String& targetParamId);
    // 21.19: VOCODER's word is being fetched for this selector (no other id does anything).
    void setVocoderSetPending (const juce::String& targetParamId, bool pending);

    juce::AudioProcessorValueTreeState apvts;
    // The two patches (AD-16; Story 21.4 made the engine, 21.5 the second one): voices, glide,
    // GLOBAL/display LFOs, the SAMPLER clock and the per-voice parameter push. Layer A = today's ids
    // (no prefix), layer B = the same ids prefixed "b". Declared right after apvts (they resolve their
    // parameter pointers in their constructors) and A FIRST: every LFO draws its random seed from a
    // process-wide counter, so A must keep the seeds it had before layer B existed.
    PatchEngine engineA { apvts, {} };
    PatchEngine engineB { apvts, Modules::kLayerBPrefix };
    LayerRouter layerRouter;                       // 21.5: LAYER / SPLIT, note-offs follow their note-on
    juce::MidiBuffer layerMidiA, layerMidiB;       // the router's two outputs (pre-sized, audio thread)
    juce::AudioBuffer<float> layerBRender;         // B renders here, then joins the mix (pre-sized)
    float layerGainPrev[2][2] { { 1.0f, 1.0f }, { 1.0f, 1.0f } };   // [layer][L/R] last block's level×balance
    PatchEngine& focusedEngine() noexcept;         // the layer the rack edits (layerFocus)
public:
    // layerFocus: 0 = A, 1 = B, 2 = A+B (linked editing — the rack shows A, edits mirror to B).
    int  getLayerFocus() const { return juce::roundToInt (apvts.getRawParameterValue(Parameters::ID::layerFocus)->load()); }
    bool isFocusB() const      { return getLayerFocus() == 1; }
    // Which layers take live notes (21.6): the selection (A, B, or both), and in a Split both.
    struct LayersPlaying { bool a = true, b = false; };
    // Which keys reach which layer this block (Story 21.8): a lane takes the keys that reach its
    // layer — the selection outside a Split, its key range inside one.
    PatternLane::KeyScope keyScope (const LayersPlaying& playing) const
    {
        PatternLane::KeyScope k;
        k.pinAMask    = blockPinMaskA.load();   // 22.20: this block's pinned keyboards (router, lanes and chord filter agree)
        k.pinBMask    = blockPinMaskB.load();
        k.carrierMask = blockDeviceMask.load();
        k.playA = playing.a;
        k.playB = playing.b;
        k.split = juce::roundToInt (apvts.getRawParameterValue(Parameters::ID::layerMode)->load()) == 2;
        k.splitNote = juce::roundToInt (apvts.getRawParameterValue(Parameters::ID::splitNote)->load());
        return k;
    }
    LayersPlaying layersPlaying() const
    {
        const int mode = juce::roundToInt (apvts.getRawParameterValue(Parameters::ID::layerMode)->load());
        // Split plays both; otherwise the selection decides (A+B = both). The MODE knob is gone
        // (maintainer 2026-11-23): a stored "Dual" (1) from before plays like the selection.
        if (mode == 2) return { true, true };
        const int f = getLayerFocus();
        return { f != 1, f != 0 };
    }
    // LAYERS · LEARN (21.6): arm, then the next played key is reported once (-1 = none yet).
    void armSplitLearn (bool armed)  { learnedSplitNote.store (-1); splitLearnArmed.store (armed); }
    bool isSplitLearnArmed() const   { return splitLearnArmed.load(); }
    int  takeLearnedSplitNote()      { return learnedSplitNote.exchange (-1); }
    std::atomic<bool> splitLearnArmed { false };
    std::atomic<int>  learnedSplitNote { -1 };
private:
    void applyLayerGain (int layer, juce::AudioBuffer<float>& b, int numSamples);
    juce::MidiKeyboardState keyboardState;
    // Snapshot length = the LONGEST scope window (100 ms) at the highest sample rate we
    // expect (96 kHz): 0.100 s × 96000 = 9600. The scope shows only the first N samples of
    // this for the selected window, so a too-small buffer would clamp the long windows to
    // identical traces. Sized once here (never reallocated) so the GUI's updateSnapshot never
    // races a resize. (Spectrum reads at most fftSize=1024 of it, zero-padding when shorter.)
    WaveformCapture waveformCapture { 9600 };
    StereoWidth stereoWidth;   // final pseudo-stereo stage (mono engine -> stereo)
    BinauralRoom binauralRoom; // Kunstkopf externalization: shared early-reflection stage (Story 10.4)
    bool wasKunstkopf = false; // mode-transition edge -> reset the reflection ring (no stale audio)
    Compressor  compressor;    // master-bus compressor (runs on the summed mix, before width)
    // CHAOS: ONE global Lorenz attractor (all voices move together — correlated, musical, cheap).
    // Advanced once per block; voices, master-bus targets and rings all read the same snapshot,
    // so display == audio by construction. Free-running: never reset (see DSP/ChaosLorenz.h).
    ChaosLorenz chaos;
    std::atomic<float> chaosDisplay[2] {};   // [0]=X, [1]=Y — published each block (0 when off)
    // Story 22.2: the keyboard's left-hand controls, read from the MIDI buffer in processBlock
    // (channels 1..11). Where the hardware stands, not patch state: nothing resets them.
    float pitchBend = 0.0f;                  // -1..1, 0 = centre; audio thread only
    std::atomic<float> modWheel { 0.0f };    // CC 1, 0..1 — the ModWheel matrix source (voices, master bus, rings)
    float modWheelBus = 0.0f;                // its one-pole copy for the block-rate master-bus targets; audio thread only
    // 22.19 / 22.20: while a keyboard is pinned, layer B has its own bend and wheel - a pinned B
    // keyboard's, a following one's while it plays B, and the no-device path's (channel 1, the
    // screen wheels) while B plays. No pinned keyboard: B uses A's (as before).
    float pitchBendB = 0.0f, modWheelB = 0.0f, modWheelBusB = 0.0f;   // audio thread only
    std::atomic<float> modWheelBShown { 0.0f };   // modWheelB as of the last block, for the editor's rings
    float modWheelSeen = 0.0f;               // modWheel at the end of the last block (an on-screen move shows as a change)
    // 22.20: the last mover of each layer's bend and wheel (-1 = no device, else the slot) - a
    // device that goes recentres a layer only if it moved it last. Audio thread only.
    int bendMover[2] { -1, -1 }, wheelMover[2] { -1, -1 };
    // 22.2 addendum: the KEYBOARD module's on-screen wheels. The mouse writes the bend here and
    // processBlock takes it before the MIDI buffer; what the block ends with is published back
    // for the pitch wheel's display. The mod wheel is written straight into modWheel.
    std::atomic<float> screenBend { 0.0f };
    std::atomic<bool> screenBendPending { false };
    std::atomic<float> pitchBendShown { 0.0f };   // -1..1, the bend the last block played
    // Host gain (AD-13): a fixed pad equal to VOL's default, so a patch has the level in a DAW that
    // it has in the standalone at VOL 0.5 (see processBlock, master stage).
    static constexpr float kHostPad = 0.5f;
    float prevMasterGain = 0.0f;   // last block's applied master gain — ramp target so LFO-modulated
                                   // MASTER · VOL doesn't zipper (block-rate global modulation)
    // Story 21.8: each layer's STEP SEQ + ARP (one lane per layer, see PatternLane). Bound in the
    // constructor: lane 0 = layer A (unprefixed ids, channel 14), lane 1 = layer B ("b", 13).
    std::array<PatternLane, PatternStore::kStepLanes> lanes;
    // One lane's sequencer block, in two halves around the chord filter (processBlock): laneInput
    // reads the RAW keys that reach its layer (root, latch, host anchor, quantised entry); laneOutput
    // writes its figure or arpeggio on the lane's channel and handles the switch-off release.
    void laneInput  (PatternLane& lane, const juce::MidiBuffer& rawMidi, const PatternLane::KeyScope& keys,
                     double syncBpm, bool hosted, bool hostPlaying, const juce::Optional<double>& hostPpq);
    void laneOutput (PatternLane& lane, juce::MidiBuffer& midi, const PatternLane::KeyScope& keys, int numSamples,
                     double syncBpm, bool hosted, bool hostPlaying, const juce::Optional<double>& hostPpq, bool hostRunning);
    // Story 16.1: PERC is the one sound source that is NOT a voice. It renders into the summed mix
    // (after the synth, before the compressor) because as MIDI its hits would be dragged through a
    // layer's filter and effects. See PercSequencer.h.
    PercSequencer perc;
    PatternStore patterns;   // AD-14 (18.5): the PERC grid and the STEP SEQ figures (one per layer, 21.8)
#if JASS_HOSTSYNC_DIAG
    struct DiagRec { double t; double ppq; double stepsPos; double anchor, percAnchor; int playing, seqOn, latch, percOn, kitPending, kitIdx, percStep; int preIdx, preCnt, postIdx, postCnt, postDelay, fired, n; };
    double diagLastAnchor = -2.0;
    int    diagLastState = -1;      // percOn | kitPending | playing | seqOn bits, a change starts a burst
    void   diagNote (const char* what);   // one free-text line (message thread events)
    std::array<DiagRec, 256> diag {};
    std::atomic<int> diagWrite { 0 };
    int  diagRead = 0;
    int  diagBlocksLeft = 0;
    bool diagWasPlaying = false;
    int  diagSeqPre[2]  = { -1, -1 };       // lane A's clock before / after the host sync (laneOutput)
    int  diagSeqPost[3] = { -1, -1, -1 };
    void flushDiag();
#endif
    std::atomic<int> percStepDisplay { 0 };   // playhead for the grid (message thread reads it)
    std::atomic<double> runningBpm { 0.0 };   // 16.5: the base tempo of the last block (getRunningBpm), 0 = none yet
    // 18.6: the host position (beats) each sequencer's step 0 is anchored to, -1 = none yet (the
    // STEP SEQs keep theirs in their lane). PLAY sets it so that the phase CONTINUES where STOP left
    // it (hostLastPpq remembers the last playing position); a channel-1 note entering from silence
    // while the host plays moves the figure's anchor to the note. Session state, not project state:
    // a reopened project starts at step 0 on its first PLAY. See processBlock.
    std::atomic<double> percAnchorPpq { -1.0 };
    double hostLastPpq = -1.0;                    // last position seen while the host played (audio thread)
    bool hostWasPlaying = false;                  // the PLAY edge (audio thread)
    std::atomic<int> percAuditionLane { -1 }; // grid click => sound this lane once (consumed per block)
    // Story 22.3 — the pads. Notes on an input's drum channel (1..16, 0 = none) play PERC instead
    // of the synth. 22.20: per input - [0] is the no-device path (GM's 10, mapped by position: a
    // DAW track's channel-10 notes are the pads; the selftest rig), [1 + slot] a device's, published
    // from its profile (publishDevice). "padMap": "note" (Generic profile): a note fires the lane
    // whose NOTE it is; `noteLane` remembers the lane a note-on picked, so its pressure and release
    // reach that lane even if NOTE is turned meanwhile. 22.7: per drum-channel note the function-pad
    // target it presses (PadTarget as int, -1 = none) and whether only bank A plays PERC. `holds`:
    // the pads this input holds per lane, so a device that goes releases its own rolls only.
    struct InputPads
    {
        std::atomic<int>  drumChannel { 0 };
        std::atomic<bool> byNote { false }, oneBank { false };
        std::atomic<bool> rollsReset { false };              // its config changed: release what it holds
        std::array<std::atomic<std::int8_t>, 128> fnPadOfNote {};   // filled with -1 in the ctor
        std::array<int8_t, 128> noteLane {};                 // audio thread only; -1 = none
        std::array<std::uint8_t, 8> holds {};                // audio thread only; PercSequencer::kLanes
    };
    std::array<InputPads, kKeyKinds> devicePads;
    std::atomic<int> padLaneShown { -1 };     // last pad hit's lane (0-based), audio thread -> poll (LANE)
    // One input's pads leave `midi` into PERC (audio thread).
    void takePads (juce::MidiBuffer& midi, int kind) noexcept;
    void releaseInputPads (int kind) noexcept;   // its held pads let go (a device went, its config changed)
    std::array<std::atomic<int>, ControllerProfiles::kPadTargets> fnPadHits {};
    std::array<int, ControllerProfiles::kPadTargets> fnPadRequests {};
    // The MiniLab 3's pad lights ("padLeds": "minilab3"; standalone only): the one MIDI output JASS
    // opens. Message thread only, except padLedRepaint (set at capture: the device reported a
    // program change). padLedShown = the colour last sent per bank-B pad, -1 = unknown.
    std::unique_ptr<juce::MidiOutput> padLedOut;
    juce::String padLedOutId;
    std::array<int, ControllerProfiles::kPadsPerBank> padLedShown {};
    std::atomic<bool> padLedRepaint { false };
    int padLedRepaintTicks = 0;               // a second repaint shortly after a program change
    // The device's mode as its reply to the ~1 s mode query says: 1 DAW (colours shown), 0 ARTURIA
    // (colours ignored), -1 unknown. Set at capture, read by the poll; padLedModeSeen = last read.
    std::atomic<int> padLedMode { -1 };
    int padLedModeSeen = -1, padLedQueryTicks = 0;
    std::atomic<int> padLedSlotRT { -1 };     // 22.20: the device whose profile paints (its SysEx reports count)
    int  padLedSlot() const;                  // the first enabled device whose profile carries "padLeds" (-1 none)
    void updatePadLedPort();                  // open / close as the painting device's profile and the outputs need
    bool padLedsWanted() const;               // standalone, a device's profile has padLeds and a match (22.13: the display uses the port too)
    bool padLightsWanted() const;             // ...and function pads on a drum channel: the pads are painted
    void sendPadLedConnect();                 // the DAW connect SysEx (padLedOut must be open)
    // 22.22: one view per tick for both displays - the MiniLab's two lines, the MPK's three rows.
    struct DisplayRows
    {
        juce::String line1, line2;
        ControllerProfiles::MpkRowsText mpk;
    };
    void paintPadLeds (const DisplayRows& view);   // from the poll: send what changed (pads and display)
    void closePadLeds();                      // blank the display, disconnect: the device shows its own colours and screen again
    // Story 22.13 — the MiniLab's display, on the same port and mode. Message thread only.
    // DisplayTurn::turnedId = the parameter a controller wrote this tick (applyControllerValue); the
    // next tick reads its text, when the widgets show the new value. The turn view stays
    // kDisplayTurnTicks (~1.5 s) after the last move, then the rest view (the marked module).
    static constexpr int kDisplayTurnTicks = kDisplayTurnTicksForTest;
    // 22.22: one turn state per display - each shows only what its own device turned.
    struct DisplayTurn { juce::String turnedId, param; bool turnedPinned = false, pinned = false; int ticks = 0; };
    DisplayTurn turnMini, turnMpk;
    int pollingSlot = -1;                     // the device pollDevice is running for (-1 outside it)
    // 22.23: each display's slot's mark layer and that layer's revision last tick - a turn view is cut
    // only when ITS mark changes, not by the other keyboard's knob 8.
    std::array<int, 2> displayMarkMini { -1, -1 }, displayMarkMpk { -1, -1 };   // { mark layer, its revision }
    juce::String displayShown1, displayShown2;
    bool displayKnown = false;                // false = send the next view whatever it is
    void displayView (DisplayRows& view);     // the view this tick (turn or rest)
    // 22.22: the MPK's row 0 during a turn; 22.23: `slot` = the display's device (its mark first).
    juce::String turnedModuleTitle (const juce::String& paramId, bool pinned, int slot) const;
    // Story 22.22 — the MPK Mini IV's display (standalone only), beside the MiniLab's. Message thread
    // only; capture sets the per-slot report atomics (DeviceCapture::mpk*). The feed belongs to the
    // first enabled slot whose profile has "display": "mpkmini4" and whose name holds "displayPort";
    // its output holds "match" and "displayPort". JASS keeps the device in DAW mode while it feeds.
    std::unique_ptr<juce::MidiOutput> mpkOut;
    juce::String mpkOutId, mpkFeedName;
    int mpkFeedSlot = -1;
    ControllerProfiles::MpkId mpkId {};       // random per run (bytes 0..127), set at the first open
    bool mpkIdMade = false;
    ControllerProfiles::MpkScreen mpkScreen;
    bool mpkReassert = false;                 // next paint: mode + owner + the whole screen
    int  mpkSlot() const;                     // the feed slot (-1 none)
    void updateMpkPort();                     // open / close / re-assert as the slots and outputs need
    void paintMpk (const DisplayRows& view);  // from the poll: what mpkFrame says
    void closeMpk();                          // owner 00 (the device's own screen again) if the port is still there; it stays in DAW mode
    const SampleSet* percKitForTest = nullptr; // JASS_Render --selftest only: PERC's kit without the store
    std::atomic<bool> percHeld { false };     // STOP latch: pattern paused, see holdPerc
    std::atomic<bool> percRecording { false }; // 22.10: live recording armed, see setPercRecording
    // True while a preset's kit is still being fetched. PERC stays SILENT until it lands: the KIT
    // index still points at whatever set sits there, and playing a random one — a drum loop, a
    // piano — is worse than playing nothing (maintainer heard exactly that, 2026-08-11).
    std::atomic<bool> percKitPending { false };
    std::atomic<bool> percKitMissing { false };   // 12.8: the kit asked for is not there - PERC plays nothing
    std::atomic<int> prepareGeneration { 0 };   // 19.1 stage 2, see getPrepareGeneration
    juce::MidiBuffer arpKeptScratch;       // RT-safety (11.1): reused per block instead of a fresh
                                           // MidiBuffer (the chord filter); glide's lives in the engine
    std::atomic<bool> pluckRequested { false };   // set by pluckString(), consumed in processBlock

    // The drone plays only while KEYBOARD's HOLD is on (Story 22.14; it used to start by itself
    // on every preset load, RESET and generator switch-on). UI state, off at start, never saved.
    // The drone lives on its own MIDI channel so it never collides with played notes
    // (kDroneChannel is declared public above — the editor has to recognise it too).
    static constexpr int kDroneNote = 60;        // C4 → transpose ratio 1.0
public:
    // 22.16: a set of MIDI notes in two words (no allocation, copyable, audio-thread safe).
    struct NoteSet
    {
        std::uint64_t lo = 0, hi = 0;
        bool empty() const noexcept            { return (lo | hi) == 0; }
        bool has (int n) const noexcept        { return n >= 0 && n < 128 && (((n < 64 ? lo : hi) >> (n & 63)) & 1u) != 0; }
        void add (int n) noexcept              { if (n >= 0 && n < 128) (n < 64 ? lo : hi) |= (1ULL << (n & 63)); }
        void remove (int n) noexcept           { if (n >= 0 && n < 128) (n < 64 ? lo : hi) &= ~(1ULL << (n & 63)); }
        int  count() const noexcept            { int c = 0; for (int n = 0; n < 128; ++n) c += has (n) ? 1 : 0; return c; }
        template <typename F> void forEach (F&& f) const { for (int n = 0; n < 128; ++n) if (has (n)) f (n); }
    };
    // 22.19 / 22.20: a set of keys - id = kind * 128 + note, kind 0 the no-device path (channel 1),
    // 1 + slot a device's: the same note held on two keyboards is two keys.
    static constexpr int kKeyIds = kKeyKinds * 128;
    static constexpr int kKeyWords = kKeyIds / 64;
    struct KeySet
    {
        std::uint64_t w[kKeyWords] {};
        int  count() const noexcept            { int c = 0; for (auto x : w) c += std::popcount (x); return c; }
        bool empty() const noexcept            { for (auto x : w) if (x != 0) return false; return true; }
        bool has (int k) const noexcept        { return k >= 0 && k < kKeyIds && ((w[k >> 6] >> (k & 63)) & 1u) != 0; }
        void add (int k) noexcept              { if (k >= 0 && k < kKeyIds) w[k >> 6] |= (1ULL << (k & 63)); }
        void remove (int k) noexcept           { if (k >= 0 && k < kKeyIds) w[k >> 6] &= ~(1ULL << (k & 63)); }
        template <typename F> void forEach (F&& f) const
        {
            for (int i = 0; i < kKeyWords; ++i)
                for (auto bits = w[i]; bits != 0; bits &= bits - 1)
                    f (i * 64 + std::countr_zero (bits));
        }
    };
    // HOLD's sides (22.18): the one HOLD / with SPLIT the right side (A), and the left side (B).
    static constexpr int kHoldMain = 0, kHoldLeft = 1;
    // The chord a side's HOLD comes back with (the render keeps the player's; 22.16).
    NoteSet getHoldChord (int side = kHoldMain) const noexcept
    { const auto& h = holdSides[(size_t) side]; return { h.chordLo.load(), h.chordHi.load() }; }
    void setHoldChord (NoteSet s, int side = kHoldMain) noexcept
    { auto& h = holdSides[(size_t) side]; h.chordLo.store (s.lo); h.chordHi.store (s.hi); }
private:
    // One side of HOLD (Stories 22.14-22.18). Without SPLIT only the main side plays, on the edited
    // layer; with SPLIT on the main side holds the keys from the split note up (layer A) and the
    // left side the keys below it (layer B), each on its own and on its own layer.
    struct HoldSide
    {
        std::atomic<bool> on { false };          // the switch (any thread)
        std::atomic<bool> cut { false };         // 22.24: HOLD was ended to make room - cut the chord, do not hand it to the pedal
        // The last chord played on this side (the keys down together; one key is a chord of one) -
        // the drone's notes. Written by the audio thread (latchHeldKey); the render's guard
        // reads / restores it while processing is suspended. Main side: C4 before any.
        std::atomic<std::uint64_t> chordLo { 0 }, chordHi { 0 };
        NoteSet droneNotes;                      // the notes the sounding drone was started on (audio thread)
        // 22.19 / 22.20: keys, not notes (KeySet ids): the same note held on two keyboards is two keys.
        KeySet latched;                          // the keys HOLD keeps past their release (audio thread)
        KeySet playerDown;                       // the player's keys of this side physically down
        NoteSet chordBuild;                      // the chord being played (notes) - published as chordLo/Hi
        KeySet pendingRelease;                   // latched keys a preset load may have spared (B): note-offs next block
        bool droneOn = false;                    // the drone sounds
        bool droneB  = false;                    // ...on layer B
        bool latchB  = false;                    // the latched keys were played into layer B
        int  latchLayers = 0;                    // ...the layers they sound on (A+B: both; FREQ display)
    };
    std::array<HoldSide, 2> holdSides;
    NoteSet holdDroneBThisBlock;                 // B drone notes started this block (the router's note-on target)
    bool holdSplit = false;                      // this block's SPLIT and split note, for latchHeldKey and the router (audio thread)
    int  holdSplitNote = 48;
    bool holdPinnedA = false;                    // this block: a keyboard is pinned to A (the right side is then A's)
    // 22.20: this block's devices (audio thread writes at the block start; any thread reads): bit
    // `channel` of the carrier channels that are a device's, and of those pinned to A / to B.
    std::atomic<std::uint32_t> blockDeviceMask { 0 }, blockPinMaskA { 0 }, blockPinMaskB { 0 };
    // The key kind of a note on `channel`: 0 the no-device path (channel 1, and every channel that
    // is no carrier), 1 + slot a device's carrier; -1 = not a live key channel (HOLD, lanes).
    int  keyKindOf (int channel) const noexcept
    {
        if (channel == 1) return 0;
        if (channel >= kFirstCarrierChannel && channel < kFirstCarrierChannel + kMaxDevices && ((blockDeviceMask.load() >> channel) & 1u))
            return channel - kFirstCarrierChannel + 1;
        return -1;
    }
    static int channelOfKind (int kind) noexcept { return kind <= 0 ? 1 : kFirstCarrierChannel + kind - 1; }
    // The side a key belongs to: a pinned keyboard's by its layer (B left, A right), else below a
    // split the left side, everything else the main (right) side.
    int  holdSideOf (int channel, int note) const noexcept
    {
        if (const int pin = pinOfChannel (channel); pin != kFollow) return pin == kPinB ? kHoldLeft : kHoldMain;
        return holdSplit && note < holdSplitNote ? kHoldLeft : kHoldMain;
    }
    // The layer a HOLD side's drone plays: left = B; main = A with SPLIT or a pinned-A keyboard,
    // else the edited layer (as before).
    bool holdSideIsB (int side) const { return side == kHoldLeft || (! holdSplit && ! holdPinnedA && isFocusB()); }
    // The layer a side's following / no-device keys play (today's rule: left = B, main = A with
    // SPLIT, else the edited layer); a pinned-A key on the main side sounds on A whatever this says.
    bool holdKeysAreB (int side) const { return side == kHoldLeft || (! holdSplit && isFocusB()); }
    static constexpr int kMaxHoldNotes = 8;      // a layer's voices: more notes would steal each other
    // The FREQ display per layer (2026-12-10). Each live key remembers the layers it reached and
    // each layer counts its keys down, so a release settles only those layers; a layer with no key
    // down shows its kept (HOLD) key, else its drone, else base (1.0). Any thread that runs the
    // keyboard state's listeners (audio, message) - hence atomics.
    std::atomic<int>   latchedShown[2] { -1, -1 };   // per layer (A, B): the last key HOLD keeps there, -1 = none
    std::atomic<float> droneShown[2] { 0.0f, 0.0f }; // per layer: the drone's ratio (its highest note), 0 = no drone
    std::atomic<int>   keysOnLayer[2] { 0, 0 };      // per layer: live keys down that reached it
    // Per key (KeySet id): the layers its key-down reached (bit 0 A, bit 1 B).
    std::atomic<std::uint8_t> keyLayersOf[kKeyIds] {};
    std::atomic<int>   liveBlockLayers { 0 };        // layers whose figure takes the live keys (router's liveBlock), per block
    static float ratioToC4 (int note) { return (float) (juce::MidiMessage::getMidiNoteInHertz (note) / juce::MidiMessage::getMidiNoteInHertz (60)); }
    // The layers a live key reaches - the router's rule (pinned: its layer; SPLIT: its side; else
    // the selection), without the layers whose running figure takes the keys instead.
    int keyLayers (int channel, int note) const
    {
        int layers;
        if (const int pin = pinOfChannel (channel); pin != kFollow) layers = pin == kPinA ? 1 : 2;
        else if (isSplitOn()) layers = note < (int) *apvts.getRawParameterValue (Parameters::ID::splitNote) ? 2 : 1;
        else { const int f = getLayerFocus(); layers = f == 0 ? 1 : f == 1 ? 2 : 3; }
        return layers & ~liveBlockLayers.load();
    }
    // A layer with no key down: back to its kept key, its drone or base.
    void settleNoteRatio (int l) noexcept
    {
        if (keysOnLayer[l].load() > 0) return;
        const int kept = latchedShown[l].load();
        const float drone = droneShown[l].load();
        noteRatio[l].store (kept >= 0 ? ratioToC4 (kept) : drone > 0.0f ? drone : 1.0f);
    }
    // The drone starts / ends on a layer (audio thread).
    void showDrone (bool layerB, const NoteSet& notes) noexcept
    {
        int top = -1;
        notes.forEach ([&top] (int n) { top = n; });
        const int l = layerB ? 1 : 0;
        droneShown[l].store (top >= 0 ? ratioToC4 (top) : 0.0f);
        settleNoteRatio (l);
    }
    void endDroneShown (bool layerB) noexcept { droneShown[layerB ? 1 : 0].store (0.0f); settleNoteRatio (layerB ? 1 : 0); }
    std::atomic<std::uint64_t> agentNotesLo { 0 }, agentNotesHi { 0 };   // control-channel notes: never latched
    juce::MidiBuffer latchScratch;               // RT: latchHeldKey's reused buffer (sized in prepareToPlay)
    int percSyncSeen = -1;                       // PERC's SYNC in the last block (-1 = none yet): a change re-anchors running drums; audio thread
    void latchHeldKey (juce::MidiBuffer& midi, const bool (&hold)[2]);
    bool isAgentNote (int n) const noexcept
    { return n >= 0 && n < 128 && (((n < 64 ? agentNotesLo : agentNotesHi).load() >> (n & 63)) & 1u) != 0; }
    bool droneForTest = false;                   // allowDroneForTest: the selftest's standalone gate
    bool standaloneClockForTestOn = false;       // standaloneClockForTest: the selftest's standalone clock
    bool percRecordingForTestOn = false;         // allowPercRecordingForTest: the selftest's live recording on the DAW path
    std::atomic<float>* keyboardOnParam = nullptr;   // KEYBOARD off ends HOLD (its switch is gone)

    std::atomic<float> noteRatio[2] { 1.0f, 1.0f };         // per layer (A, B): played note vs C4 (FREQ display); 1.0 = base
    // The keys down now (KeySet ids, any thread): the HOLD sides and PLUCK read them.
    std::array<std::atomic<std::uint64_t>, kKeyWords> keyDownBits {};
    bool anyKeyDown() const noexcept { for (const auto& w : keyDownBits) if (w.load() != 0) return true; return false; }
    // Story 22.24 - the sustain pedal of each keyboard (CC 64 on its carrier). Bit `channel`: that
    // carrier's pedal is down (end of the intake, block-granular). The pedalled keys (KeySet ids,
    // like keyDownBits): a key that went up while its keyboard's pedal was down - the ARP keeps
    // playing them; the lift, a release or a panic clears them, a key pressed again leaves them.
    // Any thread that runs the keyboard state's listeners - hence atomics.
    std::atomic<std::uint32_t> carrierPedalMask { 0 };
    std::array<std::atomic<std::uint64_t>, kKeyWords> pedalledBits {};
    bool isPedalled (int carrier, int note) const noexcept
    {
        const int kind = carrier - kFirstCarrierChannel + 1;
        if (kind < 1 || kind >= kKeyKinds || note < 0 || note > 127) return false;
        const int id = kind * 128 + note;
        return ((pedalledBits[(size_t) (id >> 6)].load() >> (id & 63)) & 1u) != 0;
    }
    void clearPedalled (int carrier, int note) noexcept
    {
        const int id = (carrier - kFirstCarrierChannel + 1) * 128 + note;
        pedalledBits[(size_t) (id >> 6)].fetch_and (~(1ULL << (id & 63)));
    }
    void setCarrierPedal (int carrier, bool down) noexcept
    {
        if (down) { carrierPedalMask.fetch_or (1u << carrier); return; }
        carrierPedalMask.fetch_and (~(1u << carrier));
        const int kind = carrier - kFirstCarrierChannel + 1;   // its 128 keys are two words
        pedalledBits[(size_t) (kind * 2)].store (0);
        pedalledBits[(size_t) (kind * 2 + 1)].store (0);
    }
    void clearAllPedalState() noexcept
    {
        carrierPedalMask.store (0);
        for (auto& w : pedalledBits) w.store (0);
    }
    // Audio thread: CC 64 per channel 1..9 as the engines last got it (bit = channel), so layer B,
    // which gets no MIDI while it is silent, is told the pedal's state when it starts again.
    std::uint32_t enginePedalMask = 0;
    bool layerBWasOn = false;
    KeySet keysDownNow() const noexcept { KeySet k; for (int i = 0; i < kKeyWords; ++i) k.w[i] = keyDownBits[(size_t) i].load(); return k; }

    void handleNoteOn(juce::MidiKeyboardState*, int midiChannel, int midiNote, float) override;
    void handleNoteOff(juce::MidiKeyboardState*, int midiChannel, int midiNote, float) override;

    // Shared live-state persistence (see PresetIO::liveStateFile)
    juce::String currentPresetName { "Init" };   // restored from LiveState on start
    std::atomic<bool> liveDirty { false };
    std::vector<float> cleanSnapshot;             // param values at last load/save (empty = "modified")
    uint32_t cleanPercRevision = 0;               // PatternStore::perc revision at the same moment (AD-14)
    std::array<uint32_t, PatternStore::kStepLanes> cleanStepRevision {};   // ...and each STEP SEQ figure's
    void timerCallback() override;
    void valueTreePropertyChanged(juce::ValueTree&, const juce::Identifier&) override { liveDirty = true; }
    void saveLiveState();

    // Epic 5: keep the two MIX MODE source selectors distinct (a==b would be a no-op / needs
    // self-FM which is a separate future feature). When one is set equal to the other, bump the
    // other to a free OSC. The CROSS MOD couplings react to mixModeOn, mixSrcA/mixSrcB, oscOn(1..3)
    // and wavetableOn (21.14: the WAVETABLE as SRC), per layer.
    void parameterChanged(const juce::String& paramId, float newValue) override;
    std::atomic<bool> fixingMixSrc { false };   // reentrancy guard (shared by the CROSS-MOD couplings)

    // RT-safety (11.1): APVTS calls parameterChanged SYNCHRONOUSLY on whatever thread changes the
    // param — the AUDIO thread under host automation. The auto-enable couplings below allocate
    // (std::set/map/String) and call setValueNotifyingHost re-entrantly, which must NOT happen on the
    // audio thread. So on the audio thread we only set an atomic dirty flag (alloc/lock-free) and
    // defer the work to the message thread via reconcileParamCouplingsIfDirty() (driven by the
    // editor timer). UI edits stay on the message thread and run synchronously as before, so the
    // maps are only ever touched on the message thread (no data race).
public:
    void reconcileParamCouplingsIfDirty();   // message thread only (editor timer)

    // Preset load in progress (PresetIO::setPresetLoading hook). A saved preset is a snapshot of
    // the state AFTER every coupling already ran, so it must be applied VERBATIM: while this is
    // set, parameterChanged runs none of the couplings below — applyVar's factory-reset plus the
    // file's values would otherwise fire them ~700 times against half-applied intermediate states.
    // Entering a load also clears the two auto-enable memories: they belong to the OUTGOING patch,
    // and carrying them across made the result of a load depend on what was loaded before (the
    // "load it two or three times until it fits" report, 2026-08-23). Message thread only.
    void setPresetLoading (bool loading)
    {
        presetLoading.store (loading);
        if (loading)
        {
            percRecording.store (false);   // 22.10: a take must not overdub into the loaded pattern
            matrixAutoEnabled.clear();
            crossModAutoEnabled.clear();
            matrixEnablesDirty.store (false);   // nothing deferred may fire into the new patch
            crossModDirty.store (false);
            seqArpDirty.store (false);
        }
        // No voice survives a load — kill on BOTH edges. On entry: the outgoing patch's voices,
        // whose note-off may never arrive (the chord filter drops channel 1 while a sequencer
        // runs) — a held voice through new parameters was the "something dirty runs along"
        // report (2026-08-24). On exit: anything that started DURING the load — audio blocks run
        // concurrently with the ~700 parameter writes (a HOLD drone restarts on the new patch in
        // the next block, see processBlock). A latched figure is safe either way: its first
        // note enters quantised to the drums' next bar, after this flag is consumed.
        // 1 = every voice; 2 = every voice but layer B's (a single-layer LOAD keeps B and its running
        // figure, review 2026-11-24). A pending "all" is never weakened to "all but B".
        const int want = loadKeepsLayerB ? 2 : 1;
        int expected = 0;
        if (! killVoicesRequested.compare_exchange_strong (expected, want) && want == 1)
            killVoicesRequested.store (1);
    }
    // PresetIO hook (loadPreset): the load in progress keeps layer B. Message thread.
    void setLoadKeepsLayerB (bool keep) { loadKeepsLayerB = keep; }
private:
    std::atomic<bool> presetLoading { false };
    std::atomic<int>  killVoicesRequested { 0 };       // 0 / 1 all / 2 all but B — consumed at the top of processBlock
    bool              loadKeepsLayerB = false;         // message thread: the running load keeps layer B
    std::atomic<bool> matrixEnablesDirty { false };
    std::atomic<bool> crossModDirty      { false };
    std::atomic<bool> seqArpDirty        { false };   // Story 15.1: ARP/STEP SEQ exclusion
    // 21.8: what was just switched on, one bit per lane and module (bit lane*2 + 1 = STEP SEQ, + 0 =
    // ARP) — a mask, so two layers switched before the deferred reconcile both get their exclusion.
    std::atomic<std::uint32_t> pendingExclusive { 0 };
    bool laneBSoundingLast = false;   // audio thread: B's figure started / stopped => matrix claims change
    std::atomic<int>  pendingCrossModCode { -1 };   // encodes which CROSS-MOD param changed (alloc-free)
    void applyCrossModCoupling(const juce::String& paramId);   // the message-thread coupling body
    void applySeqArpExclusion();   // Story 15.1: ARP and STEP SEQ cannot both replace the chord

    // CROSS MOD enable coupling: keep the two operand OSCs enabled while CROSS MOD is on (auto-on
    // with memory), and switch CROSS MOD off when a used operand OSC is turned off. Mirrors the
    // MOD-MATRIX auto-enable. matrixAutoEnabled's sibling for the two OSC operands.
    void syncCrossModEnables(const juce::String& changedParamId, const juce::String& layerPrefix);
    std::map<juce::String, bool> crossModAutoEnabled;   // oscOn / wavetableOn (21.14) id -> true if CROSS MOD switched it on

    // Keep the matrix's SOURCE and TARGET modules in step with the routing: an active slot
    // (DEST != Off) needs both its source module (LFO/Envelope) AND its target module (e.g. the
    // FILTER for Cutoff/Resonance, FORMANT for Vowel, …) enabled, else the modulation is
    // inaudible. Turn each claimed module ON, and turn it back OFF when the LAST slot using it
    // drops — but only if WE auto-enabled it (it was off before and isn't wired elsewhere). A
    // module on for any other reason (user toggle, ADSR default) is never auto-disabled.
    // Targets Pitch/Amplitude are global (no module). Re-evaluated on every slot SRC/DEST change.
    void updateMatrixModuleEnables();
    std::map<juce::String, bool> matrixAutoEnabled;   // enable-param id -> true if auto-enable turned it on

    // AD-16 / Story 21.6 — couplings for both layers, linked editing (focus A+B), RANDOM by focus.
    juce::StringArray listenedParamIds() const;
    void mirrorToLayerB (const juce::String& idA, float deltaRaw);
    std::set<juce::String> randomizeLayerA();   // returns the ids it left alone (modules the roll has off)
    std::unordered_map<juce::String, int> linkIndex;   // layer-A patch param id -> slot in linkLastA (built once)
    std::vector<std::atomic<float>> linkLastA;         // A's last value per patch param (raw units; any thread)
    bool linkSuspended = false;                        // RANDOM / bulk writes: nothing to mirror

    // Story 22.1 — the CC path. Audio thread: captureControllers stores the latest value per
    // (channel, CC) and sets a dirty bit — no allocation, lock, String or parameter write. Message
    // thread: controllerPoll (30 Hz) drains the dirty bits, resolves them through the active
    // profile and sets the parameters; every ~2 s it re-reads the enabled MIDI inputs and the
    // Controllers folder. Channels 12..16 are JASS's own and are never captured.
    //
    // Story 22.5: capture also tracks the controller's Shift (its CC is published by the message
    // thread) and keeps, for every (channel, CC), one value slot + dirty bit for "Shift held" and
    // one for "not held" — so a short Shift press inside one poll tick cannot turn a bank move
    // into a module jump, and capture need not know which CC is the selector. A relative encoder
    // sends one message per detent: `ccRelative` sums one step per message (its direction) so none is lost between
    // two ticks. The MiniLab's program-change SysEx releases Shift, in buffer order.
    // 22.20: all of it per device - each device has its own profile, Shift, positions and dirty bits.
    static constexpr int kCcChannels = ControllerProfiles::kFirstReservedChannel - 1;   // 1..11
    static constexpr size_t kCcSlots = (size_t) kCcChannels * 128;                      // per Shift slot
    static constexpr size_t kCcWords = (size_t) kCcChannels * 2;                        // 128 dirty bits per channel
    static constexpr size_t kShiftCcs = 4;
    struct ControllerTouch
    {
        int last = -1;
        float travel = 0.0f;
        const juce::RangedAudioParameter* param = nullptr;
        float wanted = 0.0f, written = 0.0f;
        const juce::RangedAudioParameter* stepParam = nullptr;
        int stepIndex = -1;
        int scaleRef = -1, scaleDir = 0;
    };
    struct DeviceCapture
    {
        std::array<std::atomic<std::uint8_t>, kCcSlots> ccValue {};                     // the latest value, either slot
        std::array<std::atomic<std::uint8_t>, kCcSlots * 2> ccSlotValue {};             // [not held | Shift held]
        std::array<std::atomic<std::uint64_t>, kCcWords * 2> ccDirty {};                // [not held | Shift held]
        std::array<std::atomic<std::int32_t>, kCcSlots> ccRelative {};                  // summed steps (+1 / -1 per message)
        // 22.22: summed two's-complement deltas (ControllerProfiles::twosDelta) per Shift slot, for
        // every CC (capture cannot know the takeover); drained by the poll for every dirty CC.
        std::array<std::atomic<std::int32_t>, kCcSlots * 2> ccTwos {};                  // [not held | Shift held]
        // 22.22, published by the message thread: its profile has the MPK display (capture reads the
        // MPK's SysEx), its drum-channel pads are copies of another input's (swallowed). Set at
        // capture, taken by the poll: the device's last PluginDAWMode report (1 PLUGIN, 0 DAW, -1
        // none), a ScreenStatus / mode message (resend the screen), an empty ScreenStatus (answer).
        std::atomic<bool> mpkDisplay { false }, padsDropped { false };
        std::atomic<int>  mpkMode { -1 };
        std::atomic<bool> mpkResend { false }, mpkQuery { false };
        // Button presses (messages with value >= 64) per CC since the last poll: press and release
        // inside one tick leave the latest value at 0, the count still says "pressed once" ("@power").
        std::array<std::atomic<std::int32_t>, kCcSlots> ccPresses {};
        // (channel << 8) | cc of each "@shift" / "@tap" entry of its profile, channel 0 = any; -1 = unused.
        std::array<std::atomic<int>, kShiftCcs> shiftCc {}, tapCc {};                   // filled with -1 in the ctor
        std::atomic<bool> shiftHeld { false };       // audio thread (the CC, the SysEx) and message thread (resets)
        // The device changed its program: the positions noted for the other one may be stale. Set at
        // capture (audio thread), taken by the poll.
        std::atomic<bool> forgetPositions { false };
        std::array<ControllerTouch, kCcSlots> touch {};   // message thread only (22.8)
        int bankRef = -1;                                 // the selector's last value seen under Shift; -1 = none yet
        float bankTravel = 0.0f;                          // its travel since the last bank step, in CC units
    };
    std::array<DeviceCapture, kMaxDevices> devCap;
    // Story 22.21: per slot the other slots whose profiles name the same "device" (bit s = slot s) -
    // they share Shift. Written by publishShiftPeers (message thread), read at capture (audio thread).
    std::array<std::atomic<std::uint32_t>, kMaxDevices> shiftPeers {};
    void publishShiftPeers();                                     // all masks from scratch
    // The Shift a slot's controls see: its own or a peer's (audio thread at capture, message thread).
    bool shiftHeldFor (int slot) const noexcept
    {
        if (devCap[(size_t) slot].shiftHeld.load())
            return true;
        const auto peers = shiftPeers[(size_t) slot].load();
        for (int s = 0; s < kMaxDevices; ++s)
            if (((peers >> s) & 1u) != 0 && devCap[(size_t) s].shiftHeld.load())
                return true;
        return false;
    }
    // Story 22.22: the device of `slot` (it or a Shift peer = the same "device") last reported PLUGIN
    // mode - its relative deltas are absolute values then, drained and dropped.
    bool mpkPluginModeFor (int slot) const noexcept
    {
        if (devCap[(size_t) slot].mpkMode.load() == 1)
            return true;
        const auto peers = shiftPeers[(size_t) slot].load();
        for (int s = 0; s < kMaxDevices; ++s)
            if (((peers >> s) & 1u) != 0 && devCap[(size_t) s].mpkMode.load() == 1)
                return true;
        return false;
    }
    // Story 22.6: tap tempo wants the press time, not the poll's — up to 33 ms of jitter per tap
    // would be a wrong tempo. Capture stamps each "@tap" press (value >= 64, any device) into one
    // small ring, the poll averages them (ControllerProfiles::tapTempo).
    static constexpr std::uint32_t kTapRing = 16;
    std::array<std::atomic<double>, kTapRing> tapTimes {};                             // ms
    std::atomic<std::uint32_t> tapWritten { 0 };                                       // audio thread writes
    std::uint32_t tapRead = 0;                                                         // message thread
    std::vector<double> tapCount;                                                      // message thread: the taps of the current count
    std::array<std::atomic<int>, 2> transportRecordRequests {};                        // 22.23: per mark layer
    std::atomic<int> transportStops { 0 };                                             // 22.6, see getTransportStops
    std::array<std::atomic<int>, 2> transportLaneStops {}, transportLanePlays {}, transportRecordPinned {};   // 22.25: a pinned keyboard's, per lane
    void captureControllers (const juce::MidiBuffer& midi, int slot) noexcept;         // audio thread, one device's messages
    // Story 21.20 (see processBlock's first lines and takeLiveVoice).
    static BusesProperties jassBuses();          // stereo out; outside the app also the voice input
    struct SidechainIsAux : juce::VST3ClientExtensions { bool getPluginHasMainInput() const override { return false; } };
    SidechainIsAux vst3Extensions;
    Vocoder::LiveFeed  liveFeed;                 // the microphone's samples on their way here (standalone)
    Vocoder::LiveLevel liveLevel;                // the voice at a word's level
    std::vector<float> liveBlock;                // this block's voice, mono (prepareToPlay sizes it)
    bool liveWasWanted = false;                  // audio thread
    std::atomic<int> liveInput { 0 };            // what the last block had: 0 LIVE off, 1 no input, 2 an input
    std::unique_ptr<Takes::SharedMic> sharedMic; // standalone only: the one microphone of LIVE and REC. Declared BEFORE liveMic - it goes after it
    std::unique_ptr<Takes::LiveMic> liveMic;     // standalone only
    bool liveWanted() const noexcept;            // a layer's VOCODER is on with LIVE lit
    const float* takeLiveVoice (const juce::AudioBuffer<float>& buffer);
    struct ControllerPoll : juce::Timer
    {
        std::function<void()> tick;
        void timerCallback() override { if (tick) tick(); }
    };
    ControllerPoll controllerPoll;
    std::vector<ControllerProfiles::Profile> controllerProfiles;   // message thread only
    juce::String controllerFolderSig;
    juce::StringArray controllerInputs;                           // enabled MIDI inputs last seen (names, no duplicates)
    int controllerTicks = 0, controllerRevision = 0;
    void pollControllers();                                       // message thread, 30 Hz
    void pollDevice (int slot);                                   // one device's CCs through its profile
    void rescanControllers (bool force);                          // inputs + folder, slots, profiles
    // Story 22.20 — devices (message thread). A slot is a device's while it is enabled; a slot whose
    // device went is reused only after the audio thread released its keys (slotRelease cleared).
    struct DeviceSlot
    {
        juce::String name;                                        // "" = free
        int profile = -1;                                         // index into controllerProfiles, -1 = none
        int layer = kFollow;
        bool freeing = false;                                     // its device went: waiting for the audio thread
    };
    std::array<DeviceSlot, kMaxDevices> deviceSlots;
    std::vector<KeyboardRow> keyboardRows;                        // every device seen (Settings.json "Keyboards")
    // The marked module across a restart (Settings.json "MarkedModule" = "id|A|bank", empty = none;
    // maintainer 2026-12-14: after a restart nothing was marked and knobs 1-7 moved the hidden
    // FILTER). 22.23: "MarkedModuleB" = "id|B|bank" holds mark B; a file without it (an older
    // build's) seeds both marks from "MarkedModule", whatever its letter. Standalone only. Restored
    // once the rack has frames and a keyboard's profile selects modules (a mark the player set
    // first is kept); saved by the 1.5 s timer when it changed - not before the restore was tried.
    std::array<juce::String, 2> markedRestore, markedSaved;
    bool markedRestorePending = false;
    void restoreMarkedModule();
    juce::String markedModuleSetting (int markLayer) const;
    int deviceOverflowCount = 0, keyboardsRevision = 0;
    bool devicesForTest = false;                                  // a selftest seam made a device: no rescan touches the slots
    void assignDeviceSlots();                                     // enabled inputs -> slots (rows created first-seen)
    void publishDevice (int slot);                                // its profile's pads / Shift / tap and its pin to the audio thread
    void publishPins();                                           // anyPinnedA / B, the slots' pins
    void saveKeyboardRows();
    int  resolveRowProfile (const KeyboardRow& row) const;        // the profile index acting for a row (-1 none)
    KeyboardRow& rowFor (const juce::String& name);               // created first-seen if missing
    const ControllerProfiles::Profile* deviceProfile (int slot) const;
    void controllerInputsChanged (int slot);                      // a lost Shift release must not stick; positions unknown again
    // Audio-visible per slot: active (a device plays through it), pin, release request (the audio
    // thread releases its keys / pads / bend and clears it = the acknowledgement).
    std::array<std::atomic<bool>, kMaxDevices> slotActive {};
    std::array<std::atomic<int>,  kMaxDevices> slotPin {};
    std::array<std::atomic<bool>, kMaxDevices> slotRelease {};
    std::atomic<bool> anyPinnedA { false }, anyPinnedB { false };
    // 22.23: a pinned slot whose profile selects modules ("@module" / "@select") - only such a
    // keyboard has a mark of its own to draw or click for (a keys-only one does not). Message thread.
    bool markPinA = false, markPinB = false;
    // The MIDI thread's view: slot names (compared there, written under the lock), one collector per
    // slot and one for the devices beyond kMaxDevices (merged as the no-device path, channel 1).
    juce::SpinLock slotNameLock;
    std::array<juce::String, kMaxDevices> slotNameRT;
    juce::StringArray overflowNamesRT;
    std::array<juce::MidiMessageCollector, kMaxDevices> slotCollector;
    juce::MidiMessageCollector overflowCollector;
    std::atomic<bool> collectorsReady { false };                  // prepared: the MIDI thread may queue
    std::atomic<bool> deviceIntakeLive { false };                 // the callback swap is done (standalone)
    bool intakeRegistered = false;                                // message thread
    void swapMidiIntake();                                        // the first poll tick: the player's callback -> ours
    void handleIncomingMidiMessage (juce::MidiInput* source, const juce::MidiMessage& message) override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override { rescanControllers (false); }
    // Audio thread: each block's device messages (pre-sized), the selftest's injected ones.
    std::array<juce::MidiBuffer, kMaxDevices> slotMidi, slotTestMidi;
    juce::MidiBuffer overflowMidi, overflowTestMidi;   // 22.24: overflowTestMidi = injectOverflowMidiForTest's
    juce::CriticalSection testMidiLock;
    std::atomic<bool> testMidiPending { false };
    std::atomic<bool> overflowRelease { false };                 // an overflow input left (message -> audio thread)
    std::array<std::uint64_t, 2> overflowNotes {};               // audio thread: channel-1 notes the overflow holds
    bool overflowBent = false, overflowWheel = false;            // audio thread: the overflow moved bend / wheel                 // the selftest queued device messages
    std::uint32_t blockReleaseKinds = 0;                          // audio thread: key kinds released this block (bit 1 + slot)
    // Story 22.5 (message thread only).
    void applyControllerValue (juce::RangedAudioParameter& p, float v01, bool pinned);
    // Story 22.8 — soft takeover (DeviceCapture::touch). Per (device, channel, CC), message thread
    // only: where the control stood at its last message (-1 = not known yet: its first message moves
    // nothing), its travel towards the next step of a stepped target (CC units), and what it last
    // asked of a parameter that snapped (`wanted` vs. the value `written`), so small moves are not
    // lost to the snapping. The travel belongs to one stepped target in one state (`stepParam` on
    // item `stepIndex`): a new target, or an index somebody else changed, starts it afresh.
    // `scaleRef` / `scaleDir`: where a control with ends last really stood and which way it went
    // (ControllerProfiles::scaleReference).
    // A stepped target: item `index` of `count` -> the item the control moves it to (-1: none).
    int stepControllerParam (ControllerTouch& touch, const juce::RangedAudioParameter& p, ControllerProfiles::Takeover mode,
                             int index, int count, int last, int now);
    // One hardware control moves one parameter by its takeover mode (`last` / `now`: CC values).
    void moveControllerParam (juce::RangedAudioParameter& p, ControllerProfiles::Takeover mode, ControllerTouch& touch, int last, int now, bool pinned);
    // 22.9: a list pick's hook (ModuleControl::onPick) runs once the knob rests on an item — a
    // sweep through SAMPLER SET must not fire the mapped-set switches at every set it passes. The
    // write itself is immediate. Per parameter: the value the sweep started from, the latest pick,
    // and the poll ticks since; after kPickSettleTicks (~0.3 s) the hook runs once with the latest
    // value, and only if it differs from the start. Message thread only.
    struct PendingPick
    {
        juce::String paramId;
        std::function<void (int)> hook;
        int origin = 0, value = 0, quietTicks = 0;
    };
    static constexpr int kPickSettleTicks = 9;
    static_assert (kPickSettleTicks == kPickSettleTicksForTest);
    std::vector<PendingPick> pendingPicks;
    void notePick (const juce::String& paramId, const std::function<void (int)>& hook, int origin, int value);
    void settlePicks();
    // `shifted`: the message came with the device's Shift held (22.9: a coarse knob moves in ones).
    void applyModuleControl (const ControllerProfiles::ModuleControl& mc, ControllerProfiles::Takeover mode, ControllerTouch& touch, int last, int now,
                             bool shifted = false, bool pinned = false);
    // 22.23: per mark layer. The frame a mark resolves to (nullptr = unset or inactive), its bank
    // clamped to that frame, a write (raw bank, never clamped back), seeding (an unset mark takes
    // the other one's entry and bank - not one the player unmarked by its title bar).
    const ControllerFrame* selectedControllerFrame (int markLayer) const;
    int shownFrameIndex (int markLayer) const;                    // 22.23: index in controllerFrames, -1 = none / off view
    int  selectedControllerBank (int markLayer, const ControllerFrame& f) const;
    void setControllerSelection (int markLayer, const juce::String& entryId, int bank);
    void seedControllerMark (int markLayer);
    juce::String markSignature (int markLayer) const;            // set / entry / bank / resolved frame
    void noteControllerMarks();                                   // bumps the revision when a signature changed
    std::vector<ControllerFrame> controllerFrames;                // selectable frames on screen, reading order
    std::vector<ControllerFrame> controllerFramesOffView;         // 22.23: hidden by the view only
    std::array<ControllerSelection, 2> controllerSel;             // valid, entryId, raw bank (the rest filled by the getter)
    // R2: three states per mark - never (not valid, not unmarked: may be seeded), set (valid),
    // cleared (unmarked by a title-bar click: not seeded until marked again).
    std::array<bool, 2> markUnmarked { false, false };
    juce::String controllerMarksSeen;                             // both signatures (and drawn flags) as of the last revision
    std::array<juce::String, 2> markSeen;                         // each layer's signature as of its markRevision
    std::array<int, 2> markRevision { 0, 0 };
    int controllerSelRevision = 0;
    static int controllerBankCount (const ControllerFrame& f);    // highest bank of its controls + 1

    // Story 19.1: started in the deferred LiveState reload (standalone + control.json), stopped
    // first in the destructor.
    std::unique_ptr<ControlChannel> controlChannel;
    int  controlPortWanted = 0;          // control.json: > 0 port, 0 no file, -1 rejected
    void startControlChannel();
    bool controlSession = false;         // an agent session is running: LiveState is not saved
    juce::var sessionSnapshot;           // PresetIO::toVar of the state before the session
    juce::String sessionPresetName;
    bool sessionModified = false;

    JUCE_DECLARE_WEAK_REFERENCEABLE(SynthyProcessor)   // for lifetime-guarding async (callAsync) callbacks
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SynthyProcessor)
};
