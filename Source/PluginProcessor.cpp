#include "PluginProcessor.h"
#include "UI/PluginEditor.h"
#include "Audio/PresetIO.h"
#include "Control/ControlChannel.h"    // Story 19.1
#include "Control/ControlCommands.h"
#include <set>
#include <bit>
#if JucePlugin_Build_Standalone
 // Story 22.1: the standalone's device manager names the enabled MIDI inputs (profile matching).
 // getInstance() is nullptr in the VST3 and in JASS_Render.
 #include <juce_audio_plugin_client/Standalone/juce_StandaloneFilterWindow.h>
#endif

namespace { const std::array<juce::String, 14>& crossModIdTable(); }   // defined below

// Story 21.20: the voice for VOCODER LIVE comes in through an input of the plug-in, 'Sidechain',
// off until a host switches it on. The JASS app has no such input: JUCE's standalone would offer
// it in the Audio / MIDI dialog and keep a ticked input open for good - there the microphone is
// LiveMic's, open only while LIVE is lit.
auto SynthyProcessor::jassBuses() -> BusesProperties
{
    auto buses = BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true);
    if (juce::PluginHostType::jucePlugInClientCurrentWrapperType != juce::AudioProcessor::wrapperType_Standalone)
        buses = buses.withInput ("Sidechain", juce::AudioChannelSet::stereo(), false);
    return buses;
}

SynthyProcessor::SynthyProcessor()
    : AudioProcessor(jassBuses()),
      apvts(*this, nullptr, "Parameters", Parameters::createLayout())
{
    // Voices, choke-group roster and GRAIN seeds: PatchEngine's constructor (Story 21.4).
    // Story 22.2: the drone and the step previews are never bent — they audition the patch.
    {
        const std::uint32_t unbent = (1u << kDroneChannel) | (1u << kAuditionChannel) | (1u << kAuditionChannelB);
        engineA.setUnbentChannels (unbent);
        engineB.setUnbentChannels (unbent);
        // 21.19: VOCODER's clock knows the drone and the lanes' channels (see PatchEngine::analyseVocoder)
        const std::uint32_t laneMask = (1u << kPatternChannel) | (1u << kPatternChannelB);
        engineA.setVocoderClockChannels (kDroneChannel, laneMask);
        engineB.setVocoderClockChannels (kDroneChannel, laneMask);
    }
    for (auto& in : devicePads)
    {
        in.noteLane.fill (-1);                        // 22.3: no pad note held
        for (auto& t : in.fnPadOfNote) t.store (-1);  // 22.7: no function pads until a profile declares them
    }
    devicePads[0].drumChannel.store (10);             // 22.20: the no-device path - GM's 10, by position
    for (auto& c : devCap)
        for (size_t i = 0; i < kShiftCcs; ++i) { c.shiftCc[i].store (-1); c.tapCc[i].store (-1); }
    padLedShown.fill (-1);

    // One-time rebrand of the app-data folder (%AppData%\Synthy -> JASS, *.synthy -> *.jass).
    // MUST run before anything touches jassFolder() (which would create JASS and suppress it).
    PresetIO::migrateLegacyAppData();

    // Ship the demo presets + example wavetables into the user's folders on first run (idempotent).
    PresetIO::seedDemoPresets();
    PresetIO::seedWavetables();
    PresetIO::seedSamples();     // Story 12.1: SAMPLER example recordings
    if (wrapperType == wrapperType_Standalone)   // profiles are standalone-only; DAW instances would race on the files
        ControllerProfiles::seedFactoryProfiles();   // Story 22.1 / 22.12: MiniLab 3 + Generic (GM), missing or unedited
    // ... and pre-load them so the SET combo fills up — on a background thread (12.6), because
    // decoding every installed set (grand pianos: ~1.2 GB) held up the start of the app. The
    // hook lets a preset ask for ITS set: that one is pulled to the front of the queue and
    // selected once loaded, so restoring a piano patch no longer blocks the window either.
    PresetIO::hooks(apvts).requestSamplerSet = [this] (const juce::String& setName, const juce::String& target)
    {
        if (target == Parameters::ID::percKit)
            percKitPending.store (true);   // PERC stays silent until its kit is really here
        setVocoderSetPending (target, true);   // 21.19: ... and VOCODER does not speak another set's word meanwhile
        samplePreload.request (setName, target);
        samplePreload.notify();   // wake it if it is idling
    };
    PresetIO::hooks(apvts).cancelSamplerSet = [this] (const juce::String& target)
    {
        samplePreload.cancel (target);
        // A withdrawn request will never land, so nothing is pending for PERC any more: the caller
        // resolves the kit right here (it is already loaded). Without this the flag stayed set and
        // PERC silent for good — hit on the first start after 21.8, when the v12 conversion loads
        // every preset in turn and each one asks for its kit (maintainer 2026-11-23: "PERC stumm").
        if (target == Parameters::ID::percKit)
            percKitPending.store (false);
        setVocoderSetPending (target, false);
    };
    PresetIO::hooks(apvts).missingChanged = [this] (const juce::String& target, bool missing)
    {
        // Every selector by its name: an id this does not know must not land on a SAMPLER (21.19).
        if (target == Parameters::ID::percKit)                  percKitMissing.store (missing);
        else if (target == Parameters::ID::samplerSet)          engineA.setSamplerSetMissing (missing);
        else if (target == PresetIO::vocoderSetId (false))      engineA.setVocoderSetMissing (missing);
        else if (target == PresetIO::vocoderSetId (true))       engineB.setVocoderSetMissing (missing);
        else if (target == juce::String (Modules::kLayerBPrefix) + Parameters::ID::samplerSet) engineB.setSamplerSetMissing (missing);
        else                                                    jassertfalse;
    };
    samplePreload.startThread (juce::Thread::Priority::background);

    // STEP SEQ latch (15.5): saving a patch stores the note a running figure is latched to, loading
    // one puts it back — so a sequencer patch plays itself the moment it is loaded. -1 on load means
    // "no latch" and stops whatever the previous patch left running. Starting the latch also ends
    // HOLD (22.14), since the instrument is now playing.
    // A preset is a post-coupling snapshot: while one is applied, the parameter couplings stay
    // silent and their auto-enable memories are dropped (see setPresetLoading in the header).
    PresetIO::hooks(apvts).setPresetLoading  = [this] (bool loading) { setPresetLoading (loading); };
    PresetIO::hooks(apvts).setLoadKeepsLayerB = [this] (bool keep) { setLoadKeepsLayerB (keep); };
    PresetIO::hooks(apvts).patterns          = &patterns;   // AD-14: the PERC grid is read/written through here

    // Story 21.8: one STEP SEQ + ARP lane per layer — lane i plays layer i on its own channel.
    for (int i = 0; i < kNumLanes; ++i)
        lanes[(size_t) i].bind (apvts, i, i == 0 ? juce::String() : juce::String (Modules::kLayerBPrefix), patternChannelOf (i));

    PresetIO::hooks(apvts).seqLatchRoot      = [this] (int lane) { return lanes[(size_t) juce::jlimit (0, kNumLanes - 1, lane)].latchedRoot.load(); };
    PresetIO::hooks(apvts).applySeqLatchRoot = [this] (int lane, int note)
    {
        auto& l = lanes[(size_t) juce::jlimit (0, kNumLanes - 1, lane)];
        // 22.6: the preset's root is also what a transport Play goes back to; a preset without a
        // latch leaves nothing to go back to (that lane waits for a key).
        l.resumeRoot.store (note >= 0 ? juce::jlimit (0, 127, note) : -1);
        if (note >= 0)
        {
            startSeqLatch (l.index, note);
            l.requantize.store (true);   // a loaded latch always re-enters on the drums' downbeat
        }
        else
        {
            l.latchedRoot.store (-1);
            l.anchorPpq.store (-1.0);
        }
    };

    // Double-click-on-a-knob's baseline: the value the loaded preset gave that parameter.
    // cleanSnapshot is indexed like getParameters(), which is what getParameterIndex() names.
    // 21.20: FREEZE's held colour travels with the preset as the layer's own state.
    PresetIO::hooks(apvts).vocoderHeldForSave = [this] (bool layerB, float* levels24, int& bands)
    {
        bands = Vocoder::kBandChoices[(layerB ? engineB : engineA).vocoderHeld (levels24)];
        return true;
    };
    PresetIO::hooks(apvts).vocoderHeldLoaded = [this] (bool layerB, const float* levels24, int bands)
    {
        int choice = -1;
        for (int c = 0; c < Vocoder::kNumBandChoices; ++c) if (Vocoder::kBandChoices[c] == bands) choice = c;
        (layerB ? engineB : engineA).setVocoderHeld (levels24, choice);
    };
    PresetIO::hooks(apvts).presetBaseline01  = [this] (const juce::String& id) -> float
    {
        if (auto* p = apvts.getParameter (id))
            if (const auto i = (size_t) p->getParameterIndex(); i < cleanSnapshot.size())
                return cleanSnapshot[i];
        return -1.0f;
    };

    // Shift+reset's target (21.6): the Init patch, which differs from the declared defaults
    // where initPatchOverrides() says so — layer B's bass above all.
    PresetIO::hooks(apvts).factoryValue01 = [this] (const juce::String& id) -> float
    {
        for (const auto& [oid, plain] : initPatchOverrides())
            if (oid == id)
                if (auto* p = apvts.getParameter (id))
                    return p->convertTo0to1 (plain);
        return -1.0f;
    };

    // Listen for keypresses: a played key ends HOLD (22.14).
    keyboardState.addListener(this);
    keyboardOnParam = apvts.getRawParameterValue (Parameters::ID::keyboardOn);
    holdSides[kHoldMain].chordLo.store (1ULL << kDroneNote);   // HOLD before any key: C4

    crossModIdTable();   // build the CROSS MOD id table here, on the message thread, never on the audio thread (review)

    // Parameter couplings (MIX SRC distinctness, CROSS MOD and MOD MATRIX auto-enable) for BOTH
    // layers, and linked editing (21.6): every layer-A patch parameter — see listenedParamIds().
    // The A+B snapshot starts at the current values; parameterChanged keeps it current.
    {
        const auto& ids = Modules::layeredParamIds();
        linkLastA = std::vector<std::atomic<float>>(ids.size());   // atomics: written from any thread (review)
        for (size_t i = 0; i < ids.size(); ++i)
        {
            linkIndex[ids[i]] = (int) i;
            linkLastA[i].store(apvts.getRawParameterValue(ids[i])->load());
        }
    }
    for (const auto& id : listenedParamIds())
        apvts.addParameterListener(id, this);

    // The shared LiveState bridges the two standalone apps (C# <-> C++). In a
    // plugin host (e.g. REAPER) the host owns project state, so leave it alone.
    if (wrapperType == wrapperType_Standalone)
    {
        // One-time: bring old presets + LiveState up to the current format (flat=>nested, and fold
        // LFO built-in targets into matrix slots). Uses apvts as scratch; the LiveState load below
        // overwrites it. See PresetIO::convertOldPresets.
        PresetIO::convertOldPresets(apvts);

        // No LiveState (first start, or AppData cleared) means nothing loads and every parameter
        // sits at its RAW default — which is not the Init patch: OSC 1..3 off, MOD MATRIX on and
        // therefore revealed (its param default stays 1 for old presets, see resetToDefault). Run
        // the same reset the header button runs, so a first start looks and sounds like RESET
        // (maintainer 2026-10-19).
        auto loadLiveState = [this]() -> bool   // true = no LiveState, Init was run instead
        {
            const auto file = PresetIO::liveStateFile();
            if (! file.existsAsFile()) { resetToDefault(); return true; }
            PresetIO::loadFromFile(apvts, file);
            if (auto n = PresetIO::nameFromFile(file); n.isNotEmpty())
                currentPresetName = n;
            restoreModifiedState(PresetIO::modifiedFromFile(file));
            return false;
        };
        loadLiveState();
        apvts.state.addListener(this);
        startTimer(1500);
        // 21.20: the microphone of VOCODER LIVE, opened and closed as LIVE is lit.
        // It is a tap of the app's one microphone, which REC shares (microphoneTap).
        sharedMic = std::make_unique<Takes::SharedMic>();
        liveMic = std::make_unique<Takes::LiveMic> (liveFeed);
        liveMic->makeSource = [this] { return sharedMic->tap(); };
        liveMic->wanted = [this] { return liveWanted(); };
        liveMic->begin();

        // Story 22.1: controller profiles act here only (a DAW maps controllers itself). Own 30 Hz
        // timer: a knob must follow the hand, the LiveState period (1.5 s) is far too slow.
        // Story 22.20: the keyboards (one row per MIDI input device seen), an installation setting.
        // A bad entry is dropped: its device comes back with the first-seen default. 22.19's
        // "LayerBChannel" and 22.1's "ControllerProfile" are no longer read (saveKeyboardRows drops them).
        keyboardRows = parseKeyboardRows (PresetIO::getSetting ("Keyboards"));
        {
            // 22.23: no "MarkedModuleB" (an older build's file): "MarkedModule" seeds both marks.
            const auto a = PresetIO::getSetting ("MarkedModule");
            const bool hasB = PresetIO::hasSetting ("MarkedModuleB");
            const auto b = hasB ? PresetIO::getSetting ("MarkedModuleB") : a;
            markedRestore = { a, b };
            markedSaved = { a, hasB ? b : juce::String() };
            markedRestorePending = a.isNotEmpty() || b.isNotEmpty();
        }
        rescanControllers (true);
        // The standalone holder opens the MIDI inputs only after the processor exists (its own
        // 500 ms timer), so the rescan above sees none: the first periodic rescan comes after ~1 s
        // (30 of 60 ticks), then every ~2 s.
        controllerTicks = 30;
        controllerPoll.tick = [this] { pollControllers(); };
        controllerPoll.startTimerHz (30);
        // 22.20: the MIDI inputs come in by device - the callback swap happens on the first poll
        // tick, after the holder has registered its own player (swapMidiIntake).

        // The standalone wrapper restores its OWN saved state right after construction (the
        // "filterState" in JASS.settings, written at shutdown); re-load the shared LiveState
        // afterwards so it wins. The editor has been built against the wrapper's state by then —
        // tell it, so the rack layout follows the LiveState too (onStateReloaded).
        juce::WeakReference<SynthyProcessor> weak (this);
        juce::MessageManager::callAsync([this, weak, loadLiveState]
        {
            if (weak == nullptr) return;   // processor destroyed before this async ran
            const bool fromScratch = loadLiveState();
            if (onStateReloaded) onStateReloaded(fromScratch);
            // Story 19.1: the control channel opens only now - after the wrapper's own state
            // restore and this reload - so no command ever acts on a state about to be replaced.
            startControlChannel();
        });
    }
    else
    {
        // A fresh instance in a host is the Init patch too. Without this the instance sat at the
        // RAW defaults - OSC 1..3 off - and a track with a new JASS was silent until a preset was
        // loaded or RESET pressed (found 2026-11-04 by a headless bounce in SoundCraft: -144 dBFS
        // while another instrument on the same session played). A host that restores a project
        // calls setStateInformation right after construction and replaces all of this.
        resetToDefault();
    }
}

void SynthyProcessor::SamplePreloadThread::request (const juce::String& setName,
                                                    const juce::String& targetParamId)
{
    const juce::ScopedLock sl (requestLock);
    int& gen = generations[targetParamId];   // one counter per selector (A/B SAMPLER, PERC KIT)
    ++gen;   // anything still in flight for THIS selector is now stale
    for (auto& r : queue)
        if (r.target == targetParamId)     // one pending set per selector: replace, never queue up
        {
            r.name = setName; r.gen = gen;
            return;
        }
    queue.push_back ({ setName, targetParamId, gen });
}

void SynthyProcessor::SamplePreloadThread::cancel (const juce::String& targetParamId)
{
    const juce::ScopedLock sl (requestLock);
    ++generations[targetParamId];   // a fetch already running lands stale and is dropped
    queue.erase (std::remove_if (queue.begin(), queue.end(),
                                 [&] (const Request& r) { return r.target == targetParamId; }), queue.end());
}

int SynthyProcessor::SamplePreloadThread::currentGeneration (const juce::String& targetParamId) const
{
    const juce::ScopedLock sl (requestLock);
    const auto it = generations.find (targetParamId);
    return it != generations.end() ? it->second : 0;
}

// Load the set a preset asked for and select it — the ONE set the patch actually needs, so it
// goes first. Selecting happens back on the message thread; the generation check drops the
// result if another preset has been loaded since (its own request wins).
void SynthyProcessor::SamplePreloadThread::loadRequested (const Request& req)
{
    const juce::String setName = req.name;
    const int gen = req.gen;
    int idx = SampleBankStore::instance().indexOf (setName);
    if (idx < 0)
    {
        if (PresetIO::LibraryEntry e; PresetIO::locateSet (setName, e))   // 12.12: wherever the library has it
            idx = PresetIO::loadLibraryEntry (e, nullptr, [this] { return threadShouldExit(); });
    }
    const juce::String target = req.target;
    if (idx < 0)
    {   // Not there (renamed, removed, rejected, the list or the RAM budget full). 12.8: the name
        // stays with the selector as MISSING - the patch keeps it on disk, the module is silent
        // and its box shows it. Before, the wait just ended: the neighbour the stale index points
        // at played, and the next save wrote the neighbour's name into the patch.
        if (threadShouldExit())
            return;
        juce::WeakReference<SynthyProcessor> gone (&owner);
        juce::MessageManager::callAsync ([target, gone, setName, gen]
        {
            auto* p = gone.get();
            if (p == nullptr || gen != p->samplePreload.currentGeneration (target))
                return;   // a newer load or a pick has answered this selector since
            auto& h = PresetIO::hooks (p->apvts);
            h.pendingFor (target).clear();
            PresetIO::setMissingSet (p->apvts, target, setName);
            if (target == Parameters::ID::percKit)
                p->percKitPending.store (false);   // no longer waiting: missing says why it is silent
            p->setVocoderSetPending (target, false);
        });
        return;
    }
    if (threadShouldExit())
        return;

    // Weak: the callback may still sit in the message queue when the processor goes away.
    juce::WeakReference<SynthyProcessor> weak (&owner);
    juce::MessageManager::callAsync ([weak, idx, gen, target]
    {
        if (auto* p = weak.get())
            p->selectSamplerSet (idx, gen, target);
    });
}

// Runs off the message thread (12.6). Everything it touches is thread-safe: PresetIO only reads
// the Samples folder, and the store serialises PUBLISHING a set (decoding stays parallel), so a
// preset request arriving mid-preload is fine. `threadShouldExit` is polled per zone, so closing
// the app cannot leave us decoding a gigabyte for nothing.
void SynthyProcessor::SamplePreloadThread::run()
{
    bool bulkDone = false;
    while (! threadShouldExit())
    {
        // 1. A preset is waiting for a set — always first: the patch is silent until it lands.
        if (auto wanted = takeRequest(); wanted.name.isNotEmpty())
        {
            loadRequested (wanted);
            continue;
        }
        // 2. Nothing urgent: fill the SET combo with everything else that is installed.
        if (! bulkDone)
        {
            PresetIO::preloadSamples ([this] { return threadShouldExit(); });
            bulkDone = true;
            // 12.8: a set asked for by name before the scan reached it may have been called
            // missing though it is installed - its FOLDER carries another name than its .sfz
            // (maintainer 2026-12-29: 'SSO Horns' renamed to 'SSO Horny'), so the request did not
            // find it and the scan did. Ask again now that the whole library is in.
            juce::WeakReference<SynthyProcessor> weak (&owner);
            juce::MessageManager::callAsync ([weak] { if (auto* p = weak.get()) p->retryMissingSets(); });
            continue;
        }
        // 3. Idle — stay alive for presets loaded later (an F-key can name a set that is not in
        //    the folder scan yet, e.g. one imported during this session). stopThread() wakes us.
        wait (500);
    }
}

SynthyProcessor::SamplePreloadThread::Request SynthyProcessor::SamplePreloadThread::takeRequest()
{
    const juce::ScopedLock sl (requestLock);
    if (queue.empty())
        return {};
    auto wanted = queue.front();
    queue.erase (queue.begin());
    return wanted;
}

void SynthyProcessor::retryMissingSets()
{
    auto& h = PresetIO::hooks (apvts);
    for (const juce::String& id : PresetIO::setSelectorIds())   // 21.19: VOCODER's words too
    {
        const juce::String name = h.missingFor (id);
        if (name.isEmpty()) continue;
        const int idx = SampleBankStore::instance().indexOf (name);
        if (idx < 0) continue;
        if (auto* p = apvts.getParameter (id))
            p->setValueNotifyingHost (p->convertTo0to1 ((float) (idx + PresetIO::setValueOffset (id))));
        PresetIO::setMissingSet (apvts, id, {});
    }
}

void SynthyProcessor::selectSamplerSet (int index, int generation, const juce::String& targetParamId)
{
    if (generation != samplePreload.currentGeneration (targetParamId))
        return;   // a newer preset load has since asked for a different set in this selector
    // PERC's KIT and VOCODER's word count from 1 (0 = none), the SAMPLER's SET from 0.
    const int value = index + PresetIO::setValueOffset (targetParamId);
    if (auto* p = apvts.getParameter (targetParamId))
        p->setValueNotifyingHost (p->convertTo0to1 ((float) value));
    PresetIO::hooks(apvts).pendingFor (targetParamId).clear();
    PresetIO::setMissingSet (apvts, targetParamId, {});
    if (targetParamId == Parameters::ID::percKit)
        percKitPending.store (false);   // the kit is real now — PERC may sound
    setVocoderSetPending (targetParamId, false);
}

void SynthyProcessor::setVocoderSetPending (const juce::String& targetParamId, bool pending)
{
    if (targetParamId == PresetIO::vocoderSetId (false))      engineA.setVocoderSetPending (pending);
    else if (targetParamId == PresetIO::vocoderSetId (true))  engineB.setVocoderSetPending (pending);
}

SynthyProcessor::~SynthyProcessor()
{
    // Story 19.1: the control channel goes first - its thread is joined, the notes a client left
    // down are released, and nothing it posted can run against what follows.
    if (controlChannel != nullptr)
    {
        controlChannel->stop();
        controlChannel.reset();
    }
    liveMic.reset();   // 21.20: the microphone closes before anything it feeds goes

    // The closing save comes BEFORE the hooks go: the writer reads the PERC grid, the STEP SEQ
    // figures and their latch roots through them, and without them it writes empty patterns - the
    // LiveState of a regular quit then came back silent (found 2026-12-25).
    // Quit during an agent session: the LiveState stays as it was before the session (19.1).
    if (wrapperType == wrapperType_Standalone && ! controlSession)
        saveLiveState();

    // Stop the loader before anything else goes away, and drop the hook first so a late preset
    // load cannot queue work into a dying thread. The abort is polled per zone, so this returns
    // in milliseconds even mid-piano.
    PresetIO::unregisterHooks (apvts);   // they capture `this` — gone before it dies; the other
                                         // instances in this process keep theirs (2026-10-20)
    samplePreload.stopThread (4000);

    keyboardState.removeListener(this);
    for (const auto& id : listenedParamIds())
        apvts.removeParameterListener(id, this);
    if (wrapperType == wrapperType_Standalone)
    {
        controllerPoll.stopTimer();
       #if JucePlugin_Build_Standalone
        // 22.20: our MIDI callback goes before the collectors do (the device manager's lock waits
        // for a message being delivered). The player is not put back: the processor is going.
        if (intakeRegistered)
            if (auto* holder = juce::StandalonePluginHolder::getInstance())
            {
                holder->deviceManager.removeMidiInputDeviceCallback ({}, this);
                holder->deviceManager.removeChangeListener (this);
            }
       #endif
        closePadLeds();   // 22.7: the MiniLab shows its own pad colours again
        closeMpk();       // 22.22: the MPK shows its own screen again (it stays in DAW mode)
        stopTimer();
        apvts.state.removeListener(this);
    }
}

void SynthyProcessor::handleNoteOn(juce::MidiKeyboardState*, int midiChannel, int midiNote, float)
{
    if (midiChannel == kDroneChannel)
    {
        // The HOLD drone: its layer's FREQ display is set where it starts (showDrone).
        return;
    }
    if (midiChannel == kAuditionChannel || midiChannel == kAuditionChannelB)
    {
        // A previewed STEP SEQ step (15.3) is not a played key: it must not enter the held-note
        // set (the sequencer would take it as its root) and it must not move the FREQ display.
        // It does end HOLD, though (22.14) — auditioning against a droning C4 is
        // exactly what one does not want to hear.
        endHold();
        return;
    }

    // 22.19 / 22.20: a key of a keyboard is a key of its own - the same note held on two keyboards
    // is two keys (HOLD, FREQ display). Kind 0: the no-device path (and any non-carrier channel).
    const int kind = juce::jmax (0, keyKindOf (midiChannel));

    // 21.6 LAYERS · LEARN: the next played key becomes the split point. Runs on the audio thread
    // for MIDI, so only the note is handed over; the editor's timer writes the parameter. The split
    // is the following keys': a pinned keyboard's key never becomes it (22.19 / 22.20).
    if (pinOfChannel (midiChannel) == kFollow && splitLearnArmed.exchange(false))
        learnedSplitNote.store(midiNote);

    // A real keypress no longer ends HOLD (22.15): latchHeldKey keeps it sounding and records the
    // chord HOLD comes back with. While held it drives the FREQ-knob display to the played
    // frequency (it reverts to base on release, or to a key HOLD still keeps).
    if (midiNote >= 0 && midiNote < 128)
    {
        const int id = kind * 128 + midiNote;
        keyDownBits[(size_t) (id >> 6)].fetch_or (1ULL << (id & 63));
        pedalledBits[(size_t) (id >> 6)].fetch_and (~(1ULL << (id & 63)));   // 22.24: a held key again
        // The FREQ display moves on the layers the key plays only (SPLIT: its side; 2026-12-10).
        const int layers = keyLayers (midiChannel, midiNote);
        const int before = keyLayersOf[id].fetch_or ((std::uint8_t) layers);
        for (int l = 0; l < 2; ++l)
            if ((layers >> l) & 1)
            {
                if (((before >> l) & 1) == 0) keysOnLayer[l].fetch_add (1);
                noteRatio[l].store (ratioToC4 (midiNote));
            }
    }
}

void SynthyProcessor::handleNoteOff(juce::MidiKeyboardState*, int midiChannel, int midiNote, float)
{
    if (midiChannel == kDroneChannel)
        return;   // the drone's FREQ display goes back to base where it ends (droneOff / the kill)
    if (midiChannel == kAuditionChannel || midiChannel == kAuditionChannelB)
        return;                          // neither one ever entered the held-note set
    if (midiNote < 0 || midiNote > 127)
        return;
    // 22.20: a device's key by its carrier (a slot keeps its carrier while its keys are down).
    const int id = juce::jmax (0, keyKindOf (midiChannel)) * 128 + midiNote;
    keyDownBits[(size_t) (id >> 6)].fetch_and (~(1ULL << (id & 63)));
    // 22.24: let go under its keyboard's pedal - the ARP keeps playing it until the lift.
    if (id >= 128 && ((carrierPedalMask.load() >> midiChannel) & 1u) != 0)
        pedalledBits[(size_t) (id >> 6)].fetch_or (1ULL << (id & 63));
    // Its layers settle: back to a kept key, a drone or base once no key is down there.
    const int layers = keyLayersOf[id].exchange (0);
    for (int l = 0; l < 2; ++l)
        if ((layers >> l) & 1)
        {
            if (keysOnLayer[l].fetch_sub (1) <= 0) keysOnLayer[l].store (0);
            settleNoteRatio (l);
        }
}

// Stories 22.15 - 22.20 - HOLD holds the played keys. Always: the player's keys - channel 1's (no
// agent notes) and, 22.20, every keyboard's (its carrier channel) - are tracked per HOLD side (a
// pinned keyboard's by its layer: B left, A right; the following keys with SPLIT on by the split
// note, else the main side), and the keys of a side down together are recorded as the chord that
// side comes back with. While a side's `hold`: its keys sound and are kept past their release
// (their note-offs are dropped); a key while none of the side is down starts a new chord and
// releases the old one. HOLD off - switch, step preview, a started figure, KEYBOARD off, a render,
// the left side gone - or the side's layer changing releases the kept keys; so does a device that
// goes or whose row changes (its kind only). Audio thread, once per block, after the keyboard
// state merged the on-screen keys. Keys are KeySet ids (kind * 128 + note); a held key's note-off
// goes out on its own channel.
void SynthyProcessor::latchHeldKey (juce::MidiBuffer& midi, const bool (&hold)[2])
{
    auto& kept = latchScratch;   // RT: reused, sized in prepareToPlay
    kept.clear();
    bool changed = false;
    auto offFor = [] (int k) { return juce::MidiMessage::noteOff (channelOfKind (k >> 7), k & 127); };
    // kinds: a mask of key kinds (bit kind), kAllKinds every key.
    static constexpr std::uint32_t kAllKinds = (1u << kKeyKinds) - 1;
    auto inKinds = [] (int k, std::uint32_t kinds) { return ((kinds >> (k >> 7)) & 1u) != 0; };
    // 22.24: a cut key's voice goes into its release now, whatever the sustain pedal says; its
    // note-off still goes out (router memory, keyboard state).
    auto cutKey = [this] (int k)
    {
        engineA.cutNote (channelOfKind (k >> 7), k & 127);
        engineB.cutNote (channelOfKind (k >> 7), k & 127);
    };
    auto releaseKeys = [&] (HoldSide& h, int pos, bool skipDown, std::uint32_t kinds, bool cut = false)
    {
        h.latched.forEach ([&] (int k)
        {
            if (! inKinds (k, kinds)) return;
            if (! (skipDown && h.playerDown.has (k)))
            {
                kept.addEvent (offFor (k), pos);
                if (cut) cutKey (k);
            }
            h.latched.remove (k);
        });
        changed = true;
    };
    auto forgetDown = [] (HoldSide& h, std::uint32_t kinds)
    {
        for (int kind = 0; kind < kKeyKinds; ++kind)
            if ((kinds >> kind) & 1u)
                for (int n = 0; n < 128; ++n) h.playerDown.remove (kind * 128 + n);
    };
    for (auto& h : holdSides)
        if (! h.pendingRelease.empty())   // a preset load dropped the latch; voices may have survived (B kept)
        {
            h.pendingRelease.forEach ([&] (int k) { kept.addEvent (offFor (k), 0); });
            h.pendingRelease = {};
            changed = true;
        }
    // 22.20: a device went or its row changed - the keys HOLD kept for it go (on its carrier); its
    // keys still pressed end with the note-offs the block start put into the buffer for them.
    if (blockReleaseKinds != 0)
        for (auto& h : holdSides)
        {
            if (! h.latched.empty()) releaseKeys (h, 0, true, blockReleaseKinds);
            forgetDown (h, blockReleaseKinds);
        }
    // HOLD off: keys still pressed end with their own note-offs, released ones need ours. 22.24:
    // by HOLD's switch (or a new chord, a layer change) they go to the sustain pedal - with it down
    // they ring until the lift; ended to make room (endHold, the left side gone, a figure) they are
    // cut. The cut flag is consumed by every pass that sees HOLD off, so a stale one never turns a
    // later switch-off into a cut.
    for (int s = 0; s < 2; ++s)
        if (! hold[s])
        {
            const bool cut = holdSides[(size_t) s].cut.exchange (false);
            if (! holdSides[(size_t) s].latched.empty())
                releaseKeys (holdSides[(size_t) s], 0, true, kAllKinds, cut);
        }
    for (const auto meta : midi)
    {
        const auto m = meta.getMessage();
        const int n = m.getNoteNumber();
        const int ch = m.getChannel();
        const int kind = keyKindOf (ch);   // -1: not a live key channel
        const bool playerKey = (m.isNoteOn() || m.isNoteOff()) && kind >= 0 && ! (kind == 0 && (ch != 1 || isAgentNote (n)));
        const int key = juce::jmax (0, kind) * 128 + n;
        if (kind >= 0 && (m.isAllNotesOff() || m.isAllSoundOff()))
        {
            // A channel-1 panic ends every held key (as before 22.19), a device's only its own.
            const std::uint32_t kinds = kind == 0 ? kAllKinds : (1u << kind);
            for (auto& h : holdSides)
            {
                forgetDown (h, kinds);
                if (! h.latched.empty())
                    releaseKeys (h, meta.samplePosition, false, kinds);   // a panic ends the held keys too, explicitly
            }
        }
        else if (playerKey && m.isNoteOn())
        {
            // 22.16: ONE rule for the held chord and the chord HOLD comes back with - the player's
            // keys (no agent notes) of this side down together. A key while none of the side is
            // down starts a new chord; a key while others are down joins it.
            const int side = holdSideOf (ch, n);
            auto& h = holdSides[(size_t) side];
            if (auto& o = holdSides[(size_t) (1 - side)]; o.latched.has (key))   // the split moved: one key, one side
            {
                kept.addEvent (offFor (key), meta.samplePosition);
                cutKey (key);   // 22.24: the HOLD it was kept by no longer holds it - cut, pedal or not
                o.latched.remove (key);
                changed = true;
            }
            const bool newChord = h.playerDown.empty();
            h.playerDown.add (key);
            if (newChord) h.chordBuild = {};
            if (h.chordBuild.count() < kMaxHoldNotes) h.chordBuild.add (n);   // a layer has 8 voices
            h.chordLo.store (h.chordBuild.lo); h.chordHi.store (h.chordBuild.hi);
            if (hold[side])
            {
                if (newChord && ! h.latched.empty())
                    releaseKeys (h, meta.samplePosition, false, kAllKinds);   // the old chord goes, the new one starts
                else if (h.latched.has (key))
                    kept.addEvent (offFor (key), meta.samplePosition);   // restart on one voice
                h.latched.add (key);
                h.latchB = holdKeysAreB (side);
                // 22.20: a pinned-A key sounds on A; a following / no-device key by today's rule.
                const int keyLayers = pinOfChannel (ch) == kPinA ? 1
                                    : side == kHoldLeft ? 2 : holdSplit ? 1 : (getLayerFocus() == 2 ? 3 : h.latchB ? 2 : 1);
                h.latchLayers = (h.latched.count() == 1 ? 0 : h.latchLayers) | keyLayers;
                for (int l = 0; l < 2; ++l)
                    if ((h.latchLayers >> l) & 1) latchedShown[l].store (n);
                changed = true;
            }
        }
        else if (playerKey && m.isNoteOff())
        {
            bool keptByHold = false;
            for (int s = 0; s < 2; ++s)   // both sides: the split may have moved since the key went down
            {
                auto& h = holdSides[(size_t) s];
                const bool wasDown = h.playerDown.has (key);   // the side the key went down on
                h.playerDown.remove (key);
                keptByHold = keptByHold || (wasDown && hold[s] && h.latched.has (key));
            }
            if (keptByHold)
            {
                changed = true;
                continue;   // a held key: its release is HOLD's to give
            }
        }
        kept.addEvent (m, meta.samplePosition);
    }
    if (changed)
        midi.swapWith (kept);
    for (int l = 0; l < 2; ++l)   // a layer no side keeps a key on shows none
    {
        bool any = false;
        for (const auto& h : holdSides)
            any = any || (! h.latched.empty() && ((h.latchLayers >> l) & 1));
        // A kept key let go (HOLD off, a new chord, a panic): its FREQ display must not stay on it.
        if (! any && latchedShown[l].exchange (-1) >= 0)
            settleNoteRatio (l);
    }
}

void SynthyProcessor::timerCallback()
{
#if JASS_HOSTSYNC_DIAG
    if (isHostedByDaw()) { flushDiag(); return; }
#endif
    // Story 19.1: not during an agent session - the player's sound survives it. session.end
    // restores the snapshot and sets the flag, so the next tick saves that.
    if (! markedRestorePending)
        for (int l = 0; l < 2; ++l)
            if (const auto marked = markedModuleSetting (l); marked != markedSaved[(size_t) l])
            {
                PresetIO::setSetting (l == 0 ? "MarkedModule" : "MarkedModuleB", marked);
                markedSaved[(size_t) l] = marked;
            }
    if (controlSession)
        return;
    if (liveDirty.exchange(false))
        saveLiveState();
}

juce::String SynthyProcessor::markedModuleSetting (int markLayer) const
{
    const auto& m = controllerSel[(size_t) (markLayer & 1)];
    if (! m.valid)
        return markUnmarked[(size_t) (markLayer & 1)] ? "-" : juce::String();   // 22.23: "-" = cleared (an old build reads nothing)
    return m.entryId + (markLayer == 1 ? "|B|" : "|A|") + juce::String (m.bank);
}

// Once: the frames are there and a keyboard's profile selects modules (the MIDI inputs open about a
// second after start). 22.23: each mark by its own value (the letter is not read: an old "id|B|n"
// seeds both); a module no longer on screen (hidden since) is restored inactive, as remembered.
void SynthyProcessor::restoreMarkedModule()
{
    if (! markedRestorePending || controllerFrames.empty() || ! controllerProfileSelectsModules())
        return;
    markedRestorePending = false;
    for (int l = 0; l < 2; ++l)
    {
        if (controllerSel[(size_t) l].valid || markUnmarked[(size_t) l])
            continue;   // the player marked or unmarked one first
        if (markedRestore[(size_t) l] == "-")
        {
            markUnmarked[(size_t) l] = true;   // cleared before the restart: stays unmarked, not seeded
            continue;
        }
        const auto parts = juce::StringArray::fromTokens (markedRestore[(size_t) l], "|", {});
        if (parts.size() == 3 && parts[0].isNotEmpty())
            setControllerSelection (l, parts[0], juce::jmax (0, parts[2].getIntValue()));
    }
}

int SynthyProcessor::getControlPort() const noexcept
{
    return controlChannel != nullptr && controlChannel->isRunning() ? controlChannel->getPort() : 0;
}

void SynthyProcessor::startControlChannel()
{
    // Only when %AppData%\JASS\control.json names a port: no file, no socket, no thread. A port
    // that cannot be bound, or a file that is rejected, leaves it off - the title says which.
    controlPortWanted = ControlChannel::portFromConfig (PresetIO::jassFolder().getChildFile ("control.json"));
    if (controlPortWanted <= 0)
        return;
    controlChannel = std::make_unique<ControlChannel>();
    ControlCommands::registerAll (*controlChannel, *this);
    if (! controlChannel->start (controlPortWanted))
        controlChannel.reset();
}

juce::String SynthyProcessor::controlTitleSuffix() const
{
    if (const int port = getControlPort(); port > 0)
        // "agent": a client is connected - it can play notes and render without a session, so
        // "session" alone did not say that an agent was at the instrument (maintainer 2026-12-10).
        return " [control :" + juce::String (port) + "]"
               + (controlChannel != nullptr && controlChannel->hasClient() ? juce::String::fromUTF8 (" \xc2\xb7 agent") : juce::String())
               + (controlSession ? juce::String::fromUTF8 (" \xc2\xb7 session") : juce::String());
    if (controlPortWanted > 0)
        return " [control :" + juce::String (controlPortWanted) + " failed]";   // the port is taken
    if (controlPortWanted < 0)
        return " [control.json invalid]";
    return {};
}

bool SynthyProcessor::beginControlSession()
{
    if (controlSession)
        return false;
    // Whatever was waiting for the 1.5 s save is the player's: on disk before the pause.
    if (wrapperType == wrapperType_Standalone && liveDirty.exchange(false))
        saveLiveState();
    sessionPresetName = currentPresetName;
    sessionModified = isPresetModified();
    // Through the JSON text, exactly as the LiveState file would hold it (same reader on restore).
    sessionSnapshot = juce::JSON::parse(juce::JSON::toString(PresetIO::toVar(apvts, sessionPresetName, sessionModified), false, 12));
    controlSession = true;
    return true;
}

bool SynthyProcessor::endControlSession()
{
    if (! controlSession)
        return false;
    // The LiveState path (startup reload): the whole state, then name and clean flag. The editor
    // follows in between (layout, label, picks), as after a load.
    PresetIO::applyVar(apvts, sessionSnapshot);
    currentPresetName = sessionPresetName;
    if (editorHooks.stateRestored)
        editorHooks.stateRestored();
    restoreModifiedState(sessionModified);
    controlSession = false;
    sessionSnapshot = juce::var();
    liveDirty = true;   // the restored state is the LiveState again
    return true;
}

#if JASS_HOSTSYNC_DIAG
void SynthyProcessor::diagNote (const char* what)
{
    PresetIO::jassFolder().getChildFile ("hostsync.log").appendText (
        juce::String::toHexString ((juce::pointer_sized_int) this) + " t=" + juce::String (juce::Time::getMillisecondCounterHiRes() / 1000.0, 2)
        + "  NOTE " + what + "\n");
}

void SynthyProcessor::flushDiag()
{
    const int w = diagWrite.load();
    if (w == diagRead) return;
    juce::String out;
    for (; diagRead < w; ++diagRead)
    {
        const auto& r = diag[(size_t) (diagRead % 256)];
        out << juce::String::toHexString ((juce::pointer_sized_int) this) << " t=" << juce::String (r.t / 1000.0, 2) << "  ppq=" << juce::String (r.ppq, 5)
            << " stepsPos=" << juce::String (r.stepsPos, 4) << " anchor=" << juce::String (r.anchor, 4)
            << " percAnchor=" << juce::String (r.percAnchor, 4) << " playing=" << r.playing
            << " seqOn=" << r.seqOn << " latch=" << r.latch << " percOn=" << r.percOn << " kitPending=" << r.kitPending
            << " kitIdx=" << r.kitIdx << " percStep=" << r.percStep
            << " pre(idx=" << r.preIdx << ",cnt=" << r.preCnt << ")"
            << " post(idx=" << r.postIdx << ",cnt=" << r.postCnt << ",delay=" << r.postDelay << ")"
            << " fired=" << r.fired << " n=" << r.n << "\n";
    }
    PresetIO::jassFolder().getChildFile ("hostsync.log").appendText (out);
}
#endif

void SynthyProcessor::saveLiveState()
{
    // Persist the active preset name + modified flag so the patch (and whether it
    // was an unsaved working state) come back on restart.
    PresetIO::saveToFile(apvts, PresetIO::liveStateFile(), currentPresetName, isPresetModified());
}

namespace
{
    // Enable-param of the module behind a matrix SOURCE (item order == ModSource in
    // ModMatrixSpecs). Velocity has no module → empty (nothing to enable).
    juce::String matrixSourceEnableParam (int sourceIdx)
    {
        using namespace Parameters;
        switch ((ModSource) sourceIdx)
        {
            case ModSource::LFO1:     return ID::lfoOn (1);
            case ModSource::Envelope: return ID::adsrOn;
            case ModSource::Velocity: return {};
            case ModSource::LFO2:     return ID::lfoOn (2);
            case ModSource::LFO3:     return ID::lfoOn (3);
            case ModSource::LFO4:     return ID::lfoOn (4);
            case ModSource::ChaosX:
            case ModSource::ChaosY:   return ID::chaosOn;
            case ModSource::ModWheel: return {};   // 22.2: the hardware's wheel — no module
        }
        return {};
    }

    // Enable-param of the MODULE a matrix slot drives — from the single source (ModMatrixCatalog.h).
    // "" means no module to auto-toggle: "Alle OSC" (global voice params) has no single enable.
    // A per-OSC module (OSC 1/2/3) returns its own oscNOn, so a per-OSC routing enables just that OSC.
    juce::String matrixModuleEnableParam (int moduleIdx)
    {
        return juce::String (ModDest::enableIdOf (moduleIdx));
    }
}

void SynthyProcessor::updateMatrixModuleEnables()
{
    using namespace Parameters;

    // Which modules does the matrix currently CLAIM? For every active slot (DEST != Off): its
    // SOURCE module (LFO/Envelope) AND its TARGET module (FILTER/FORMANT/WAVETABLE/WAVEFOLD).
    // AD-16 (21.6): both layers' matrices. A layer's patch modules are its own ("b"-prefixed for B)
    // and B's claims on them count ALWAYS - switching Single to A must not edit B's patch (review
    // 2026-11-18). An instrument module (COMPRESSOR, STEREO, MASTER, CHAOS) is shared: B's claim on
    // it counts while B sounds (live keys or a pattern aimed at it); a claim from either keeps it on.
    const auto playingNow = layersPlaying();
    const bool bOn = playingNow.b || lanes[1].sounding()    // 21.8: B's own running figure makes it sound
                  || anyPinnedB.load();                     // 22.19 / 22.20: ...and a keyboard pinned to B
    std::set<juce::String> claimed;
    for (const juce::String pre : { juce::String(), juce::String(Modules::kLayerBPrefix) })
    {
        auto claim = [&] (const juce::String& id)
        {
            if (Modules::isLayeredParamId(id)) claimed.insert(pre + id);
            else if (pre.isEmpty() || bOn)     claimed.insert(id);
        };
        auto L = [&pre] (const juce::String& id) { return Modules::isLayeredParamId(id) ? pre + id : id; };
        // A MOD MATRIX that is switched off routes nothing, so it claims nothing (2026-12-31: RANDOM
        // rolled routings into a hidden matrix, the rack switched it off, and its routings switched
        // SUB, REVERB and CHAOS back on behind the rack).
        if (*apvts.getRawParameterValue(L(ID::modMatrixOn)) < 0.5f)
            continue;
        for (int n = 1; n <= ModMatrixConfig::kNumSlots; ++n)
        {
            const int mod = (int) *apvts.getRawParameterValue(L(ID::modSlotModule(n)));
            if (mod <= 0)   // 0 == "Off"
                continue;
            if (const auto s = matrixSourceEnableParam((int) *apvts.getRawParameterValue(L(ID::modSlotSource(n)))); s.isNotEmpty())
                claim(s);
            if (const auto t = matrixModuleEnableParam(mod); t.isNotEmpty())   // per-OSC -> oscNOn; "Alle OSC" -> none
                claim(t);
        }
    }

    // Every module a slot can auto-drive: sources (LFO 1..4 + ADSR) and target modules — now incl.
    // OSC 1..3 (a per-OSC FREQ/AMP/DETUNE routing enables just that oscillator). "Alle OSC",
    // Velocity and Envelope-less globals have no single enable, so they are never toggled here.
    const juce::String managed[] = { ID::lfoOn(1), ID::lfoOn(2), ID::lfoOn(3), ID::lfoOn(4), ID::adsrOn,
                                     ID::oscOn(1), ID::oscOn(2), ID::oscOn(3),
                                     ID::filterOn, ID::formantOn, ID::wavetableOn, ID::wavefoldOn,
                                     ID::delayOn, ID::reverbOn, ID::chorusOn, ID::distortionOn,
                                     ID::bitcrushOn, ID::phaserOn, ID::subOn,
                                     // appended 2026-07-26 target modules (per-voice + global master-bus).
                                     // MASTER/STEREO default ON, so routing never actually toggles them
                                     // (auto-disable only undoes an enable WE made) — safe to list.
                                     ID::noiseOn, ID::karplusOn, ID::pitchEnvOn,
                                     ID::compOn, ID::stereoOn, ID::masterOn,
                                     ID::chaosOn,     // LFO expansion: Chaos X/Y source
                                     ID::grainOn,     // Story 17.1: GRAIN targets
                                     ID::combOn };    // Story 21.17: COMB targets
    // ...for layer A as written, and layer B's copies of the patch ones (21.6).
    juce::StringArray managedAll;
    for (const auto& id : managed)
    {
        managedAll.addIfNotAlreadyThere(id);
        if (Modules::isLayeredParamId(id))
            managedAll.add(juce::String(Modules::kLayerBPrefix) + id);
    }
    for (const auto& id : managedAll)
    {
        auto* p = apvts.getParameter(id);
        if (p == nullptr) continue;
        const bool isOn      = *apvts.getRawParameterValue(id) >= 0.5f;
        const bool isClaimed = claimed.count(id) > 0;

        if (isClaimed && ! isOn)
        {
            p->setValueNotifyingHost(1.0f);      // a route needs it → turn on…
            matrixAutoEnabled[id] = true;        // …and remember WE did (it was off before)
        }
        else if (! isClaimed && matrixAutoEnabled[id])
        {
            p->setValueNotifyingHost(0.0f);      // no route uses it any more → undo our auto-enable
            matrixAutoEnabled[id] = false;
        }
        // A source that is on for any OTHER reason (user toggle, ADSR default) keeps its state:
        // matrixAutoEnabled stays false for it, so it is never auto-disabled here.
    }
}

void SynthyProcessor::syncCrossModEnables(const juce::String& changed, const juce::String& pre)
{
    using namespace Parameters;
    auto isOn = [this](const juce::String& id) { return *apvts.getRawParameterValue(id) >= 0.5f; };
    auto setP = [this](const juce::String& id, float v)
                { if (auto* p = apvts.getParameter(id)) p->setValueNotifyingHost(v); };
    auto L = [&pre] (const juce::String& id) { return pre + id; };   // 21.6: the layer's own CROSS MOD

    // 21.14: SRC may be the WAVETABLE (a == 3) - its operand enable is wavetableOn, never an OSC's.
    const int a = juce::jlimit(0, 3, (int) *apvts.getRawParameterValue(L(ID::mixSrcA)));
    const int b = juce::jlimit(0, 2, (int) *apvts.getRawParameterValue(L(ID::mixSrcB)));
    const juce::String oscA = (a == 3) ? L(ID::wavetableOn) : L(ID::oscOn(a + 1));
    const juce::String oscB = L(ID::oscOn(b + 1));
    const bool mixOn = isOn(L(ID::mixModeOn));

    // An operand's enable moved: one of the OSCs, or the WAVETABLE while it is the SRC (a
    // wavetableOn toggle with an OSC as SRC is none of CROSS MOD's business).
    const bool oscChanged = (changed == L(ID::oscOn(1)) || changed == L(ID::oscOn(2)) || changed == L(ID::oscOn(3)))
                         || (a == 3 && changed == L(ID::wavetableOn));

    // A used operand OSC was switched OFF → CROSS MOD can no longer work, so switch it off too
    // (previously it was only shown dimmed while mixModeOn stayed set). Then undo the operands we
    // auto-enabled ourselves (an OSC that was on for its own sake keeps its state — see below).
    // The auto-enable memory is keyed by full id, so A's and B's entries never mix; a layer only
    // ever undoes its own (the prefix test below).
    auto ownLayer = [&pre] (const juce::String& id)
    {
        const bool isB = id.startsWith(Modules::kLayerBPrefix)
                      && Modules::isLayeredParamId(id.substring((int) std::strlen(Modules::kLayerBPrefix)));
        return isB == pre.isNotEmpty();
    };
    if (mixOn && oscChanged && (changed == oscA || changed == oscB) && (! isOn(oscA) || ! isOn(oscB)))
    {
        setP(L(ID::mixModeOn), 0.0f);
        for (auto& kv : crossModAutoEnabled)
            if (ownLayer(kv.first) && kv.second && isOn(kv.first))
                { setP(kv.first, 0.0f); kv.second = false; }
        return;
    }

    // CROSS MOD toggled or an operand re-selected: while on, keep BOTH operand OSCs enabled
    // (remember the ones we switch on); when off, undo exactly those again. An OSC that was
    // already on (its own voice) is not remembered, so it is never auto-disabled.
    const bool routeChanged = (changed == L(ID::mixModeOn) || changed == L(ID::mixSrcA) || changed == L(ID::mixSrcB));
    if (routeChanged)
    {
        if (mixOn)
        {
            for (const auto& osc : { oscA, oscB })
                if (! isOn(osc)) { setP(osc, 1.0f); crossModAutoEnabled[osc] = true; }
            // an operand we auto-enabled earlier but no longer use (operand switched) → undo it
            for (auto& kv : crossModAutoEnabled)
                if (ownLayer(kv.first) && kv.second && kv.first != oscA && kv.first != oscB && isOn(kv.first))
                    { setP(kv.first, 0.0f); kv.second = false; }
        }
        else
        {
            for (auto& kv : crossModAutoEnabled)
                if (ownLayer(kv.first) && kv.second)
                {
                    if (isOn(kv.first)) setP(kv.first, 0.0f);
                    kv.second = false;
                }
        }
    }
}

namespace
{
    // Encode a CROSS-MOD-relevant param id as a small int WITHOUT constructing a juce::String
    // (audio-thread safe). -1 = not a CROSS-MOD param. Reverse map below (message thread only).
    // Codes 0..6 = layer A's seven CROSS-MOD params, 7..13 = layer B's (21.6; wavetableOn is the
    // 7th since 21.14 - the WAVETABLE can be the SRC). The table is built once (warmed in the
    // constructor, on the message thread), so the audio thread only compares.
    const std::array<juce::String, 14>& crossModIdTable()
    {
        static const std::array<juce::String, 14> t = []
        {
            using namespace Parameters;
            std::array<juce::String, 14> a;
            const juce::String base[7] = { ID::mixModeOn, ID::mixSrcA, ID::mixSrcB, ID::oscOn(1), ID::oscOn(2), ID::oscOn(3),
                                           ID::wavetableOn };
            for (int i = 0; i < 7; ++i)
            {
                a[(size_t) i]     = base[i];
                a[(size_t) i + 7] = juce::String(Modules::kLayerBPrefix) + base[i];
            }
            return a;
        }();
        return t;
    }
    int crossModCode(const juce::String& id)
    {
        const auto& t = crossModIdTable();
        for (int i = 0; i < 14; ++i)
            if (id == t[(size_t) i]) return i;
        return -1;
    }
    juce::String crossModIdFromCode(int c)   // message thread (juce::String construction OK)
    {
        return juce::isPositiveAndBelow(c, 14) ? crossModIdTable()[(size_t) c] : juce::String();
    }
}

void SynthyProcessor::parameterChanged(const juce::String& paramId, float newValue)
{
    // APVTS calls this synchronously on the changing thread — the AUDIO thread under host automation.
    // Off the message thread we do NO allocation / setValueNotifyingHost: just flag the needed
    // reconciliation (atomic) and let reconcileParamCouplingsIfDirty() run it on the message thread.
    const bool onMsgThread = juce::MessageManager::existsAndIsCurrentThread();

    // Linked editing (21.6, focus A+B): an edit of a layer-A patch parameter is mirrored to B —
    // relative for knobs (B keeps its offset), absolute for switches and choices. The snapshot of
    // A's last values is kept current on EVERY change (any thread, alloc-free), so the delta is
    // always against what A was a moment ago. Mirroring itself is a message-thread gesture only:
    // not under host automation, not while a preset lands, not during RANDOM.
    if (auto it = linkIndex.find(paramId); it != linkIndex.end())
    {
        const float before = linkLastA[(size_t) it->second].exchange(newValue);
        // A module's on/off switch is not mirrored (maintainer 2026-11-23): in the A+B overall
        // view it acts on the layer whose frame is on screen, like the rest of that frame.
        if (onMsgThread && ! presetLoading.load() && ! linkSuspended && getLayerFocus() == 2
            && ! Modules::isLayeredEnableParamId(paramId)
            // BEND A and BEND B are two knobs side by side in KEYBOARD (22.2 addendum): each
            // moves its own layer, also with focus A+B.
            && paramId != Parameters::ID::bendRange
            // CHORUS TYPE carries a pick rule with a memory per layer: the rule switches B itself
            // (ChorusBind.h) - a mirrored TYPE would arrive at B without B's knobs.
            && paramId != Parameters::ID::chorusType)
            mirrorToLayerB(paramId, newValue - before);
    }

    // A preset being applied is a post-coupling snapshot — apply it verbatim, run no couplings
    // (see setPresetLoading). Without this guard the load itself triggered them against
    // half-applied states, and the auto-enable memories made the outcome depend on the patch
    // loaded BEFORE — presets sometimes needed two or three loads to arrive intact.
    if (presetLoading.load())
        return;

    // Either layer's slots (21.6: "bmodSlot…"), and B switching on or off (its claims count only
    // while it plays).
    if (paramId.startsWith("modSlot") || paramId.startsWith("bmodSlot") || paramId.endsWith(Parameters::ID::modMatrixOn)
        || paramId == Parameters::ID::layerMode || paramId == Parameters::ID::layerFocus)
    {
        if (onMsgThread) updateMatrixModuleEnables();
        else             matrixEnablesDirty.store(true);
        return;
    }

    // ARP and STEP SEQ both REPLACE the keys of their layer, so only one of a layer's pair can run
    // (21.8: per layer — A's ARP and B's STEP SEQ run together). Switching one ON switches the other
    // OFF, which keeps the rack honest: no lit module sitting there doing nothing. Writing a
    // parameter is a message-thread job (setValueNotifyingHost allocates and notifies), so under
    // host automation this only raises the flag. A pattern in B also makes B sound, which the
    // matrix's shared-module claims depend on — so the switch reconciles those as well.
    for (const auto& l : lanes)
        if (paramId == l.seqOnId || paramId == l.arpOnId)   // cached ids: no String built here (review)
        {
            if (l.index != 0)
            {
                if (onMsgThread) updateMatrixModuleEnables();
                else             matrixEnablesDirty.store(true);
            }
            if (newValue <= 0.5f)          // switching OFF frees the other one; nothing to reconcile
                return;
            pendingExclusive.fetch_or(1u << (l.index * 2 + (paramId == l.seqOnId ? 1 : 0)));
            if (onMsgThread) applySeqArpExclusion();
            else             seqArpDirty.store(true);
            return;
        }

    const int cc = crossModCode(paramId);
    if (cc < 0)
        return;
    if (! onMsgThread)
    {
        pendingCrossModCode.store(cc);
        crossModDirty.store(true);
        return;
    }
    applyCrossModCoupling(paramId);
}

// Message-thread poll (editor timer): run any reconciliation deferred from the audio thread.
void SynthyProcessor::reconcileParamCouplingsIfDirty()
{
    if (matrixEnablesDirty.exchange(false))
        updateMatrixModuleEnables();
    if (crossModDirty.exchange(false))
        applyCrossModCoupling(crossModIdFromCode(pendingCrossModCode.load()));
    if (seqArpDirty.exchange(false))
        applySeqArpExclusion();
}

// Message thread only: the module that was just switched on wins, the other one OF THE SAME
// LAYER is switched off (21.8).
void SynthyProcessor::applySeqArpExclusion()
{
    using namespace Parameters;
    const std::uint32_t mask = pendingExclusive.exchange(0);
    for (const auto& l : lanes)
    {
        const bool seqWon = (mask >> (l.index * 2 + 1)) & 1u;
        const bool arpWon = (mask >> (l.index * 2)) & 1u;
        if (! seqWon && ! arpWon)
            continue;
        // Both switched on before this ran: STEP SEQ wins, as it does inside the block (arpActive).
        const juce::String& loser = seqWon ? l.arpOnId : l.seqOnId;
        if (auto* p = apvts.getParameter(loser))
            if (*apvts.getRawParameterValue(loser) > 0.5f)
                p->setValueNotifyingHost(0.0f);
    }
}

// The CROSS-MOD coupling body (message thread only): operand distinctness + enable coupling.
void SynthyProcessor::applyCrossModCoupling(const juce::String& paramId)
{
    using namespace Parameters;
    if (paramId.isEmpty())
        return;
    if (fixingMixSrc.exchange(true))   // shared reentrancy guard: ignore our own write-backs
        return;

    // 21.6: which layer's CROSS MOD — B's ids carry the prefix.
    const juce::String pre = (crossModCode(paramId) >= 7) ? juce::String(Modules::kLayerBPrefix) : juce::String();
    const juce::String srcA = pre + ID::mixSrcA, srcB = pre + ID::mixSrcB;

    // Keep the two operands distinct (Epic 5): a==b would be a no-op, so bump the OTHER to a free OSC.
    if (paramId == srcA || paramId == srcB)
    {
        const int a = (int) *apvts.getRawParameterValue(srcA);
        const int b = (int) *apvts.getRawParameterValue(srcB);
        if (a == b)
        {
            const juce::String& other = (paramId == srcA) ? srcB : srcA;
            if (auto* p = apvts.getParameter(other))
                p->setValueNotifyingHost(p->convertTo0to1((float) (a == 0 ? 1 : 0)));   // first OSC != a
        }
    }

    // Enable coupling: auto on/off of the operand OSCs; drop CROSS MOD when an operand goes off.
    syncCrossModEnables(paramId, pre);

    fixingMixSrc = false;
}

// RANDOM rolls the layer being edited (21.6): A, B, or with A+B both, independently. Layer A's
// roll is the long-standing one below (with all its guards); B's is that same roll, carried over
// to B's parameters, with A and the instrument put back — one set of dice rules, not two.
void SynthyProcessor::randomize()
{
    const juce::ScopedValueSetter<bool> noLink (linkSuspended, true);   // the rolls are not edits to mirror
    const int focus = getLayerFocus();
    // 12.8: a set that is missing stays missing where the roll does not reach (a B roll keeps A and PERC).
    const juce::String missingA = PresetIO::hooks(apvts).missingFor (Parameters::ID::samplerSet),
                       missingKit = PresetIO::hooks(apvts).missingFor (Parameters::ID::percKit);
    if (focus != 0)
    {
        std::vector<float> keep;
        for (auto* p : getParameters()) keep.push_back(p->getValue());
        const auto memMatrix = matrixAutoEnabled;    // layer A's auto-enable memories before the roll
        const auto memCross  = crossModAutoEnabled;
        const auto left = randomizeLayerA();   // couplings run here, as for an A roll - the roll is post-coupling after
        const juce::String bp (Modules::kLayerBPrefix);
        {
            // The copy to B and the restore of A are snapshots, not gestures: no coupling may fire
            // against the half-restored state (review 2026-11-18) - like a preset load, but the
            // auto-enable memories are handed over by hand below instead of cleared.
            presetLoading.store(true);
            for (const auto& id : Modules::layeredParamIds())
            {
                // 21.8: B's STEP SEQ / ARP switches are performance, like A's (the A roll keeps both).
                if (id == Parameters::ID::seqOn || id == Parameters::ID::arpOn) continue;
                if (id.startsWith ("vocoder")) continue;   // 21.19: RANDOM leaves VOCODER alone, on B too
                if (id == Parameters::ID::mixOversample) continue;   // 21.16: CROSS MOD HQ is a quality setting
                if (id == Parameters::ID::bendRange) continue;   // 22.2: B's own BEND range is how B is played, too
                if (left.count (id) > 0) continue;               // a module the roll has off: B keeps its knobs
                if (auto* a = apvts.getParameter(id))
                    if (auto* b = apvts.getParameter(bp + id))
                        b->setValueNotifyingHost(a->getValue());
            }
            auto& params = getParameters();
            for (int i = 0; i < params.size(); ++i)
                if (auto* rp = dynamic_cast<juce::RangedAudioParameter*>(params[i]))
                    if (! (rp->paramID.startsWith(bp) && Modules::isLayeredParamId(rp->paramID.substring(bp.length()))))
                        rp->setValueNotifyingHost(keep[(size_t) i]);
            presetLoading.store(false);
            if (left.count (Parameters::ID::samplerSet) == 0)
                PresetIO::clearMissingSets (apvts, false, true, false, false);         // B took the roll's set (VOCODER is not rolled)
            PresetIO::setMissingSet (apvts, Parameters::ID::samplerSet, missingA);     // A and PERC are as before
            PresetIO::setMissingSet (apvts, Parameters::ID::percKit, missingKit);
        }
        // B inherits the roll's memories, A gets its own back.
        for (auto* mem : { &matrixAutoEnabled, &crossModAutoEnabled })
        {
            const auto& before = (mem == &matrixAutoEnabled) ? memMatrix : memCross;
            std::map<juce::String, bool> merged;
            for (const auto& [id, on] : before)
                if (! (id.startsWith(bp) && Modules::isLayeredParamId(id.substring(bp.length()))))
                    merged[id] = on;                                     // A's (and shared) as before
            for (const auto& [id, on] : *mem)
                if (Modules::isLayeredParamId(id)) merged[bp + id] = on; // the roll's A memory -> B
            *mem = std::move(merged);
        }
    }
    if (focus != 1)
        randomizeLayerA();
    currentPresetName = "Random";
    markPresetClean();   // a fresh random patch is its own "clean" state
}

std::set<juce::String> SynthyProcessor::randomizeLayerA()
{
    using namespace Parameters;
    auto& rng = juce::Random::getSystemRandom();

    // What every module's knobs read before the roll: a module the roll leaves off gets them back.
    const auto modules = Modules::moduleParams();
    std::map<juce::String, float> before;
    for (const auto& m : modules)
        for (const auto& id : m.paramIds)
            if (auto* p = apvts.getParameter (id)) before[id] = p->getValue();
    const juce::String missingSetBefore = PresetIO::hooks(apvts).missingFor (ID::samplerSet),
                       missingKitBefore = PresetIO::hooks(apvts).missingFor (ID::percKit);

    // The whole MASTER BUS zone (MASTER + STEREO + COMPRESSOR) is mastering/output, not sound
    // design → RANDOM must leave it untouched. A random masterOn=off would MUTE the patch and a
    // random syncTempo would reharmonise every tempo-synced LFO/delay. Snapshot the zone in full,
    // restore it verbatim after the dice roll.
    static const char* const masterBusIds[] = {
        ID::masterOn, ID::masterVol, ID::syncTempo,
        ID::stereoOn, ID::stereoWidth, ID::stereoTime, ID::outputMode, ID::hrtfRoom,
        ID::compOn, ID::compThreshold, ID::compRatio, ID::compAttack, ID::compRelease, ID::compMakeup };
    const int numMasterBus = (int) (sizeof (masterBusIds) / sizeof (masterBusIds[0]));
    float keepMasterBus[sizeof (masterBusIds) / sizeof (masterBusIds[0])];
    for (int i = 0; i < numMasterBus; ++i)
        keepMasterBus[i] = *apvts.getRawParameterValue (masterBusIds[i]);

    const float keepArpOn       = *apvts.getRawParameterValue(ID::arpOn);   // arp = performance, not sound design
    const float keepSeqOn       = *apvts.getRawParameterValue(ID::seqOn);   // so is the STEP SEQ (review E2, 2026-11-24)
    const float keepGlideOn     = *apvts.getRawParameterValue(ID::glideOn); // glide = performance, not sound design
    const float keepBendRange   = *apvts.getRawParameterValue(ID::bendRange); // 22.2: so is the bend range (a random 0..24 would surprise the left hand)
    const float keepOversample  = *apvts.getRawParameterValue(ID::mixOversample); // 21.16: quality, not sound design
    const float keepKeyboardOn  = *apvts.getRawParameterValue(ID::keyboardOn); // keyboard = input surface, not sound design

    // Random value for every parameter... (the MOD MATRIX is re-rolled CONTROLLED below —
    // it is the synth's central movement layer, so RANDOM must vary it, not leave it alone.)

    // The roll of layer A's parameters: layer B and the LAYERS switches stay as they are here —
    // randomize() carries this roll over to B when B is being edited (21.6).
    auto isLayerBOrLayers = [] (const juce::String& id)
    {
        if (id.startsWith ("layer") || id == ID::splitNote) return true;
        return id.startsWith (Modules::kLayerBPrefix)
            && Modules::isLayeredParamId (id.substring ((int) std::strlen (Modules::kLayerBPrefix)));
    };
    // 21.19: VOCODER is not rolled - a word that speaks once and then leaves the layer silent is no
    // random sound, and its SET is a pick. What it is set to stays.
    for (auto* p : getParameters())
        if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (p);
            rp == nullptr || ! (isLayerBOrLayers (rp->paramID) || rp->paramID.startsWith ("vocoder")))
            p->setValueNotifyingHost(rng.nextFloat());

    auto set = [this](const juce::String& id, float raw)
    {
        if (auto* p = apvts.getParameter(id))
            p->setValueNotifyingHost(p->convertTo0to1(raw));
    };

    // 12.14: SAMPLER's AMP reaches 2 since sets are levelled - the roll stops at 1.5 (maintainer
    // 2026-12-30; first built as the old 0..1), short of the voice's limit at the knob's end.
    set (ID::samplerLevel, 0.75f * apvts.getRawParameterValue (ID::samplerLevel)->load());

    // SET and KIT range over the store's 128 places (12.8), the library rarely fills them: a roll
    // beyond it would play the last entry with the box showing another. Roll inside what is there.
    {
        const int sets = SampleBankStore::instance().getNumSets();
        set (ID::samplerSet, (float) rng.nextInt (juce::jmax (1, sets)));
        set (ID::percKit,    (float) rng.nextInt (sets + 1));   // 0 = no kit
        PresetIO::clearMissingSets (apvts, true, false, true, false);  // the roll is the new answer (VOCODER is not rolled)
    }

    // ...then guards so the patch is actually audible & playable.
    bool anySource = *apvts.getRawParameterValue(ID::oscOn(1)) > 0.5f
                   || *apvts.getRawParameterValue(ID::oscOn(2)) > 0.5f
                   || *apvts.getRawParameterValue(ID::oscOn(3)) > 0.5f
                   || *apvts.getRawParameterValue(ID::wavetableOn) > 0.5f;
    if (! anySource)
        set(ID::oscOn(1), 1.0f);

    if (*apvts.getRawParameterValue(ID::oscAmp(1)) < 0.2f)
        set(ID::oscAmp(1), 0.3f + rng.nextFloat() * 0.5f);

    // Keep a sane sustain (drone is heard) and a not-too-slow attack.
    set(ID::sustain,   0.6f + rng.nextFloat() * 0.4f);
    set(ID::attack,    rng.nextFloat() * 0.5f);

    // Pick a valid built-in wavetable bank (0..5), not an empty WAV slot.
    set(ID::wavetableBank, (float) rng.nextInt(juce::Range<int>(0, 6)));

    // Keep the newer effects/sources tasteful so random patches stay musical
    // (their On/Off stays random; only the extreme ranges are reined in).
    set(ID::wavefoldDrive, rng.nextFloat() * 0.6f);
    set(ID::bitcrushBits, (float) rng.nextInt(juce::Range<int>(4, 13)));  // 4..12 bit
    set(ID::bitcrushRate, (float) rng.nextInt(juce::Range<int>(1, 9)));   // 1..8x
    set(ID::subLevel,     0.3f + rng.nextFloat() * 0.4f);                 // 0.3..0.7
    set(ID::subOctave,    (float) rng.nextInt(juce::Range<int>(0, 2)));   // -1/-2 only

    // Pitch envelope: keep the On/Off random but rein in the amount so random patches
    // don't warble wildly on every note (a subtle ±6-semitone sweep at most).
    set(ID::pitchEnvAmount, -6.0f + rng.nextFloat() * 12.0f);             // -6..+6 semitones
    set(ID::pitchEnvTime,   0.05f + rng.nextFloat() * 0.35f);             // 0.05..0.4 s

    // Keep the tone AUDIBLE. Unconstrained oscillator/filter dice made silent patches often: a high
    // oscillator (up to 10 kHz) behind a low low-pass, or a low tone behind a high high-pass, cuts
    // the fundamental completely. Pin the oscillator/wavetable base pitch to a musical range, then
    // put the filter cutoff on the RIGHT side of it for the rolled filter type so the tone passes.
    for (int i = 1; i <= 3; ++i)
        set(ID::oscFreq(i), 40.0f + rng.nextFloat() * 620.0f);           // ~40..660 Hz
    set(ID::wavetableFreq,  40.0f + rng.nextFloat() * 620.0f);
    const bool highpass = *apvts.getRawParameterValue(ID::filterType) > 0.5f;   // 0=Lowpass, 1=Highpass
    set(ID::filterCutoff, highpass ? 20.0f   + rng.nextFloat() * 130.0f          // 20..150 Hz => lows pass
                                   : 1500.0f + rng.nextFloat() * 13000.0f);      // 1.5..14.5 kHz => tone passes
    // 21.1: DRIVE tasteful, and no self-oscillating whistle from SLOPE 24 (it starts near RESO 8.8).
    set(ID::filterDrive, rng.nextFloat() * 0.5f);                         // 0..0.5
    if (*apvts.getRawParameterValue(ID::filterSlope) > 0.5f && *apvts.getRawParameterValue(ID::filterReso) > 6.0f)
        set(ID::filterReso, 6.0f);

    // 21.17: COMB rings without whistling for ever, at an interval that fits the key (0, 12, 19, 24 st).
    static constexpr float kCombTunes[] = { 0.0f, 12.0f, 19.0f, 24.0f };
    set(ID::combFb,   0.3f + rng.nextFloat() * 0.6f);                     // 0.3..0.9
    set(ID::combTune, kCombTunes[rng.nextInt(4)]);

    // Restore the whole MASTER BUS zone + the performance/input surfaces the dice roll overwrote.
    for (int i = 0; i < numMasterBus; ++i)
        set(masterBusIds[i], keepMasterBus[i]);
    set(ID::arpOn,       keepArpOn);
    set(ID::seqOn,       keepSeqOn);
    set(ID::glideOn,     keepGlideOn);
    set(ID::bendRange,   keepBendRange);
    set(ID::keyboardOn,  keepKeyboardOn);
    set(ID::mixOversample, keepOversample);

    // Modulation matrix: RANDOM VARIES it too (it is the central movement layer). The blanket
    // dice above already wrote random slots; redo them CONTROLLED so patches move without blowing
    // up. Matrix ON; a few slots get UNIQUE targets (no stacking on one target — the old blow-up
    // risk that made v1 exclude the matrix) and reined-in bipolar amounts. Any LFO/ENV chosen as a
    // source is enabled so the routing is actually audible.
    set(ID::modMatrixOn, 1.0f);
    // A diverse pool across modules (Epic 8.3 full coverage). fromLegacyTarget maps each to its
    // (module, param); OSC-scoped ones may then be re-pointed to a single oscillator below.
    int rndTargets[] = { (int) LFOTarget::Frequency,        (int) LFOTarget::Amplitude,
                         (int) LFOTarget::OscDetune,        (int) LFOTarget::FilterCutoff,
                         (int) LFOTarget::FilterResonance,  (int) LFOTarget::WavetablePosition,
                         (int) LFOTarget::FormantVowel,     (int) LFOTarget::WavefolderDrive,
                         (int) LFOTarget::ChorusDepth,      (int) LFOTarget::DelayMix,
                         (int) LFOTarget::ReverbMix,        (int) LFOTarget::BitcrushMix,
                         (int) LFOTarget::DistortionDrive,  (int) LFOTarget::SubLevel };
    const int numRndTargets = (int) (sizeof(rndTargets) / sizeof(rndTargets[0]));
    for (int i = numRndTargets - 1; i > 0; --i)             // Fisher–Yates: pick distinct targets
    {
        const int j = rng.nextInt(i + 1);
        const int t = rndTargets[i]; rndTargets[i] = rndTargets[j]; rndTargets[j] = t;
    }

    const int activeSlots = rng.nextInt(juce::Range<int>(2, 5));   // 2..4 routings (rest = Off)
    for (int n = 0; n < ModMatrixConfig::kNumSlots; ++n)
    {
        if (n >= activeSlots)
        {
            set(ID::modSlotModule(n + 1), 0.0f);   // 0 == "Off" (inactive slot)
            continue;
        }
        // Any source but Mod Wheel (22.2): a random patch must not depend on where the strip
        // happens to stand. Excluded by name, so a source appended later is rolled like the rest.
        int src = rng.nextInt(ModMatrixConfig::kNumSources - 1);
        if (src >= (int) ModSource::ModWheel) ++src;
        const float mag = 0.3f + rng.nextFloat() * 0.6f;              // 0.3..0.9 (audible, tame)
        auto        mp  = ModDest::fromLegacyTarget(rndTargets[n]);   // LFOTarget → (module, param)
        // Showcase per-OSC: FREQ/AMP/DETUNE sometimes target a SINGLE oscillator, not just "Alle OSC".
        if (ModDest::oscParamSlot(ModDest::targetOf(mp.module, mp.param)) >= 0)
        {
            static const char* const oscMods[4] = { "OSC 1", "OSC 2", "OSC 3", "Alle OSC" };
            if (const int m = ModDest::moduleIndexForLabel(oscMods[rng.nextInt(4)]); m >= 0)
                mp.module = m;
        }
        set(ID::modSlotSource(n + 1), (float) src);
        set(ID::modSlotModule(n + 1), (float) mp.module);
        set(ID::modSlotParam (n + 1), (float) mp.param);
        set(ID::modSlotAmount(n + 1), rng.nextBool() ? mag : -mag);   // bipolar

        switch ((ModSource) src)   // enable the picked source so the slot is heard
        {
            case ModSource::LFO1: set(ID::lfoOn(1), 1.0f); break;
            case ModSource::LFO2: set(ID::lfoOn(2), 1.0f); break;
            case ModSource::LFO3: set(ID::lfoOn(3), 1.0f); break;
            case ModSource::LFO4: set(ID::lfoOn(4), 1.0f); break;
            case ModSource::Envelope: set(ID::adsrOn, 1.0f); break;
            case ModSource::Velocity: break;
            case ModSource::ChaosX:
            case ModSource::ChaosY: set(ID::chaosOn, 1.0f); break;
            case ModSource::ModWheel: break;   // not rolled (see above); no module to enable
        }
    }

    // 21.14: the WAVETABLE as CROSS MOD SRC is consumed - its LEVEL is the depth. A near-silent
    // wavetable would leave a RingMod patch silent on DEST, so give it a real level (after the
    // matrix roll, which can still switch the WAVETABLE and with it CROSS MOD off).
    if (*apvts.getRawParameterValue(ID::mixModeOn) > 0.5f
        && (int) *apvts.getRawParameterValue(ID::mixSrcA) == 3
        && *apvts.getRawParameterValue(ID::wavetableAmp) < 0.3f)
        set(ID::wavetableAmp, 0.3f + rng.nextFloat() * 0.5f);

    // 21.15: with CROSS MOD on, RATIO is one of the numbers, never FREE - a random SRC FREQ against a
    // random DEST FREQ is a crooked ratio; a number starts in tune (a matrix slot on the SRC's FREQ still bends it).
    if (*apvts.getRawParameterValue(ID::mixModeOn) > 0.5f)
        set(ID::mixRatio, (float) rng.nextInt(juce::Range<int>(1, 10)));   // 1/2, 1..8

    // The roll is done and every coupling has run: what is off now does not play. Its knobs go
    // back to where they stood - a snapshot, not a gesture, so no coupling runs on it.
    std::set<juce::String> left;
    const bool wasLoading = presetLoading.exchange (true);
    for (const auto& m : modules)
    {
        if (m.enableId.isEmpty() || *apvts.getRawParameterValue (m.enableId) > 0.5f) continue;
        for (const auto& id : m.paramIds)
        {
            if (id == m.enableId) continue;
            const auto was = before.find (id);
            auto* p = apvts.getParameter (id);
            if (was == before.end() || p == nullptr) continue;
            p->setValueNotifyingHost (was->second);
            left.insert (id);
        }
    }
    presetLoading.store (wasLoading);
    if (left.count (ID::samplerSet) > 0) PresetIO::setMissingSet (apvts, ID::samplerSet, missingSetBefore);
    if (left.count (ID::percKit) > 0)    PresetIO::setMissingSet (apvts, ID::percKit, missingKitBefore);
    return left;
}

const std::vector<std::pair<juce::String, float>>& SynthyProcessor::initPatchOverrides()
{
    static const std::vector<std::pair<juce::String, float>> table = []
    {
        namespace ID = Parameters::ID;
        const juce::String b (Modules::kLayerBPrefix);
        std::vector<std::pair<juce::String, float>> t;
        // MOD MATRIX off in layer A's Init (maintainer 2026-10-03): with every slot empty it does
        // nothing to the sound, and a module that is on must be visible — so an on-but-unused
        // matrix would sit in every Init rack. Its PARAM default stays 1 on purpose: presets from
        // before the enable existed carry no "ModMatrixOn" and must keep routing (missing ⇒
        // default, AD-11 pattern). Layer B's Init USES its matrix (below).
        t.push_back({ ID::modMatrixOn, 0.0f });
        // Layer A: the octave stack OSC 1..3 (saw C4, sine C5, sine C3), all on.
        for (int i = 1; i <= 3; ++i)
            t.push_back({ ID::oscOn(i), 1.0f });
        // Layer B (maintainer 2026-11-18: both layers sound at once in a Split, clearly different,
        // and the bass "satt" like the maintainer's reference bass.wav). B sits below the split,
        // under the left hand. Fitted on the render rig against that reference (E2, harmonics in
        // four time windows, level): one sawtooth (its attack spectrum is a plain 1/n series, no
        // sub), a lowpass that a SEPARATE envelope sweeps from ~3 octaves open down to the
        // fundamental within ~0.3 s — the punch — while the amp envelope holds the note. The
        // shared ADSR cannot do both (closing the filter fast enough dropped the level 10 dB by
        // 200 ms), so the filter sweep is LFO 1 in One-Shot mode through MOD MATRIX slot 1.
        // TRACK 100 % keeps the sweep the same across the keys (a fixed 80 Hz choked the upper
        // notes, -9 dB against A); 250 Hz at C4 = ~80 Hz at E2.
        t.push_back({ b + ID::oscOn(1),   1.0f });
        t.push_back({ b + ID::oscWave(1), 1.0f });      // Sawtooth
        t.push_back({ b + ID::oscFreq(1), 261.63f });   // at the key (C4)
        t.push_back({ b + ID::oscAmp(1),  1.0f });      // one oscillator against A's three
        t.push_back({ b + ID::oscOn(2),   0.0f });
        t.push_back({ b + ID::oscOn(3),   0.0f });
        t.push_back({ b + ID::filterOn,     1.0f });
        t.push_back({ b + ID::filterType,   0.0f });    // Lowpass
        t.push_back({ b + ID::filterCutoff, 250.0f });
        t.push_back({ b + ID::filterReso,   0.9f });
        t.push_back({ b + ID::filterTrack,  100.0f });
        t.push_back({ b + ID::attack,  0.003f });
        t.push_back({ b + ID::decay,   0.4f });
        t.push_back({ b + ID::sustain, 0.6f });
        t.push_back({ b + ID::release, 0.12f });
        t.push_back({ b + ID::lfoOn(1),    1.0f });
        t.push_back({ b + ID::lfoWave(1),  5.0f });     // One-Shot: 1 -> 0 once per note
        t.push_back({ b + ID::lfoRate(1),  3.5f });     // ~0.29 s sweep
        t.push_back({ b + ID::lfoDepth(1), 1.0f });
        t.push_back({ b + ID::modMatrixOn, 1.0f });
        t.push_back({ b + ID::modSlotSource(1), 0.0f });   // LFO 1
        t.push_back({ b + ID::modSlotModule(1), (float) ModDest::moduleIndexForLabel ("FILTER") });
        t.push_back({ b + ID::modSlotParam(1),  0.0f });   // CUTOFF
        t.push_back({ b + ID::modSlotAmount(1), 1.0f });   // +3 octaves at the attack
        return t;
    }();
    return table;
}

void SynthyProcessor::resetToDefault()
{
    // Reset every parameter to its default, then enable all three oscillators
    // so the octave-stack default tuning (C3/C4/C5) sounds full immediately.
    // HOLD stays as it is (22.14): RESET never starts the drone.
    for (auto* p : getParameters())
        p->setValueNotifyingHost(p->getDefaultValue());
    PresetIO::forgetChorusMemory (apvts, {});                      // 21.18: what CHORUS put away belonged to the old sound
    PresetIO::forgetChorusMemory (apvts, Modules::kLayerBPrefix);
    PresetIO::clearMissingSets (apvts);                            // 12.8: Init asks for no set
    PresetIO::resolveWordByName (apvts, {}, {});                   // 21.19: ... and waits for no word
    PresetIO::resolveWordByName (apvts, {}, Modules::kLayerBPrefix);
    patterns.perc.clear();   // AD-14: the patterns are no parameters, so the loop above cannot reach them
    for (auto& fig : patterns.steps) fig.clear();

    for (const auto& [id, plain] : initPatchOverrides())
        if (auto* p = apvts.getParameter(id))
            p->setValueNotifyingHost(p->convertTo0to1(plain));

    currentPresetName = "Init";
    markPresetClean();
}

// --- Preset "modified" tracking (value-compare against a clean snapshot) ---

void SynthyProcessor::markPresetClean()
{
    cleanSnapshot.clear();
    for (auto* p : getParameters())
        cleanSnapshot.push_back(p->getValue());
    cleanPercRevision = patterns.perc.revision.load();   // AD-14: a changed cell is a change too
    patterns.perc.markClean();                            // 7.6: the grid as loaded, for PERC's ↺
    for (size_t i = 0; i < patterns.steps.size(); ++i)    // ...and each figure's double-click / ↺ baseline
    {
        patterns.steps[i].markClean();
        cleanStepRevision[i] = patterns.steps[i].revision.load();
    }
}

void SynthyProcessor::markLayerBClean()
{
    // A load into B (21.6): B's module resets and double-clicks go back to the sound just loaded,
    // A's stay on A's preset. Without a baseline (a modified LiveState) there is nothing to anchor.
    auto& params = getParameters();
    if (cleanSnapshot.size() != (size_t) params.size())
        return;
    const juce::String bp (Modules::kLayerBPrefix);
    for (int i = 0; i < params.size(); ++i)
        if (auto* rp = dynamic_cast<juce::RangedAudioParameter*>(params[i]))
            if (rp->paramID.startsWith(bp) && Modules::isLayeredParamId(rp->paramID.substring(bp.length())))
                cleanSnapshot[(size_t) i] = rp->getValue();
    patterns.steps[1].markClean();   // 21.8: B's figure is part of the sound just loaded
    cleanStepRevision[1] = patterns.steps[1].revision.load();
}

bool SynthyProcessor::isPresetModified() const
{
    auto& params = getParameters();
    if (cleanSnapshot.size() != (size_t) params.size())
        return true;   // no baseline (e.g. restored as a modified working state)
    if (patterns.perc.revision.load() != cleanPercRevision)
        return true;   // a pattern cell changed since the baseline (AD-14)
    for (size_t i = 0; i < patterns.steps.size(); ++i)
        if (patterns.steps[i].revision.load() != cleanStepRevision[i])
            return true;
    const auto* lane = apvts.getParameter(Parameters::ID::percLane);   // 16.4: selecting a PERC lane is looking, not editing
    for (int i = 0; i < params.size(); ++i)
        if (params[i] != lane && std::abs(params[i]->getValue() - cleanSnapshot[(size_t) i]) > 1.0e-6f)
            return true;
    return false;
}

void SynthyProcessor::restoreModifiedState(bool modified)
{
    // On LiveState load: a clean state gets a matching baseline; a modified
    // working state leaves the baseline empty so isPresetModified() stays true.
    if (modified)
    {
        cleanSnapshot.clear();
        patterns.perc.invalidateBaseline();   // 7.6: no "as loaded" state ⇒ the ↺ falls back to factory
        for (auto& fig : patterns.steps) fig.invalidateBaseline();
    }
    else
        markPresetClean();
}

void SynthyProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    // 19.1 stage 2: the player re-prepares under ITS lock only (device restart); the control
    // channel's render calls processBlock under the callback lock - so prepare takes it too
    // (order as on the audio thread: player lock -> callback lock).
    const juce::ScopedLock callbackSl(getCallbackLock());
    ++prepareGeneration;
#if JASS_HOSTSYNC_DIAG
    if (isHostedByDaw()) diagNote ("prepareToPlay");
#endif
    Parameters::ID::warmIndexedIds();   // RT-safety: build the indexed-ID caches on the message thread
    engineA.prepare(sampleRate, samplesPerBlock);   // 21.4: voices, glide lists, display LFOs
    engineB.prepare(sampleRate, samplesPerBlock);   // 21.5: layer B, ready whether or not it is on
    layerMidiA.ensureSize(2048); layerMidiB.ensureSize(2048);   // RT: the router never grows them
    layerBRender.setSize(2, juce::jmax(1, samplesPerBlock));   // B's render, summed into the mix
    layerRouter.reset();
    arpKeptScratch.ensureSize(2048);
    latchScratch.ensureSize(2048);   // 22.15: latchHeldKey reuses it   // RT: no per-block MidiBuffer growth
    // 22.20: the devices' collectors (the MIDI thread queues into them) and their block buffers.
    collectorsReady.store (false);   // the MIDI thread queues nothing while they are reset
    for (auto& c : slotCollector) { c.reset (sampleRate); c.ensureStorageAllocated (2048); }
    overflowCollector.reset (sampleRate);
    overflowCollector.ensureStorageAllocated (2048);
    for (auto& b : slotMidi) b.ensureSize (2048);
    overflowMidi.ensureSize (2048);
    collectorsReady.store (true);

    liveBlock.assign ((size_t) juce::jmax (samplesPerBlock, 8192), 0.0f);   // 21.20: as long as the analysis' buffers
    liveLevel.prepare (sampleRate);
    liveWasWanted = false;
    stereoWidth.prepare(sampleRate);
    binauralRoom.prepare(sampleRate);
    wasKunstkopf = false;
    compressor.prepare(sampleRate);
    prevMasterGain = 0.0f;   // ramp start for the (possibly modulated) master gain
    chaos.setSampleRate(sampleRate);
    for (auto& l : lanes) l.prepare(sampleRate);   // 21.8: each layer's STEP SEQ + ARP
    perc.prepare(sampleRate);   // 16.1: four SamplePlayers, configured once (their stretch engine allocates)

    // Feed the real sample rate to the scope/spectrum displays (ms-window + bin→Hz).
    waveformCapture.setSampleRate(sampleRate);
}

// ── Story 21.20: VOCODER LIVE ──────────────────────────────────────────────────────────────────
bool SynthyProcessor::liveWanted() const noexcept
{
    for (const auto* e : { &engineA, &engineB })
    {
        const auto& p = e->params();
        if (*p.vocoderOn > 0.5f && *p.vocoderLive > 0.5f) return true;
    }
    return false;
}

// This block's voice: mono, at a word's level, in liveBlock - or nullptr when there is none to
// listen to (LIVE off; in a host the input is not switched on; in the app the microphone has
// failed - while it is still opening the voice is silence). In a host it is the mean of the
// input's channels, sample-exact with the notes. In the app it comes from the microphone's feed;
// an offline render (the processor is suspended while an agent renders) hears silence whatever
// the microphone does - the same on every machine - and leaves the feed alone.
const float* SynthyProcessor::takeLiveVoice (const juce::AudioBuffer<float>& buffer)
{
    const bool wanted = liveWanted();
    if (! wanted || liveBlock.empty())
    {
        if (liveWasWanted) { liveLevel.reset(); liveWasWanted = false; }   // LIVE on again takes the level anew
        liveInput.store (0, std::memory_order_relaxed);
        return nullptr;
    }
    liveWasWanted = true;
    const int n = juce::jmin (buffer.getNumSamples(), (int) liveBlock.size());
    float* voice = liveBlock.data();
    bool there = false;
    if (isHostedByDaw())
    {
        const int channels = juce::jmin (getTotalNumInputChannels(), buffer.getNumChannels());
        if (channels > 0)
        {
            juce::FloatVectorOperations::copy (voice, buffer.getReadPointer (0), n);
            for (int ch = 1; ch < channels; ++ch)
                juce::FloatVectorOperations::add (voice, buffer.getReadPointer (ch), n);
            if (channels > 1)
                juce::FloatVectorOperations::multiply (voice, 1.0f / (float) channels, n);
            there = true;
        }
    }
    else if (isSuspended())
    {
        liveLevel.clearPeak();
        juce::FloatVectorOperations::clear (voice, n);
        return voice;
    }
    else
        there = liveFeed.read (voice, n, getSampleRate());
    liveInput.store (there ? 2 : 1, std::memory_order_relaxed);
    if (! there)
    {
        liveLevel.clearPeak();
        // The app's microphone is still opening: the voice is silence, not 'no input' - a key
        // played now waits for the voice and does not sound raw first. Dry only once it failed.
        if (liveMic != nullptr && ! liveMic->hasFailed())
        {
            juce::FloatVectorOperations::clear (voice, n);
            return voice;
        }
        return nullptr;
    }
    liveLevel.process (voice, n);
    return voice;
}

juce::String SynthyProcessor::liveInputStatus() const
{
    const int state = liveInput.load (std::memory_order_relaxed);
    if (state == 0) return {};
    if (isHostedByDaw())
        return state == 1 ? juce::String ("LIVE: no input - route a track to JASS's Sidechain")
             : liveLevel.peak() < 1.0e-4f ? juce::String ("LIVE: the input is silent") : juce::String();
    if (liveMic != nullptr && liveMic->failure().isNotEmpty())
        return "LIVE: no microphone (" + liveMic->failure() + ") - the layer plays without VOCODER";
    if (state == 1) return "LIVE: opening the microphone";
    return liveLevel.peak() < 1.0e-4f ? juce::String ("LIVE: the microphone is silent") : juce::String();
}

void SynthyProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;
    // 21.20: the voice for VOCODER LIVE is taken out of the buffer first - a host delivers it in
    // the channels the output is written to.
    const float* liveVoice = takeLiveVoice (buffer);
    engineA.setVocoderLiveVoice (liveVoice);
    engineB.setVocoderLiveVoice (liveVoice);
    buffer.clear();

    // A preset load kills every sounding voice (flag set by setPresetLoading). Nothing else does:
    // a note held across the switch kept its voice ringing with the NEW patch's parameters — and
    // once the new patch runs STEP SEQ, the chord filter below drops the key's channel-1 note-off,
    // so the voice hung FOREVER (GrandPiano → DAF Beat left a saw drone under the beat,
    // maintainer 2026-08-24). Hard stop, no tail: the old patch's tail through the new patch's
    // processing is the very sound being removed. allNotesOff walks the voices directly —
    // RT-safe, and immune to the chord filter since no buffer event is involved.
    if (const int kill = killVoicesRequested.exchange (0); kill != 0)
    {
        // 22.24: the pedal goes up on both layers first (kill 2 too: B keeps playing, but the pedal
        // must be pressed again after a load) - voice flags and the synthesiser's bits stay in step.
        engineA.pedalsUp();
        engineB.pedalsUp();
        clearAllPedalState();
        enginePedalMask = 0;
        engineA.killAllVoices();
        if (kill == 1)   // 2: a single-layer load keeps layer B playing (its figure runs on)
            engineB.killAllVoices();
        // The drone's voice just died with the rest — reset its bookkeeping too, or a patch that
        // WANTS the drone (no latch, nothing held) would stay silent: droneOn would still say
        // "sounding" and nothing would ever re-trigger it. The noteOff clears the keyboard state;
        // the drone logic below then re-triggers it within this very block if it is wanted.
        for (auto& h : holdSides)
        {
            h.droneNotes.forEach ([this] (int n) { keyboardState.noteOff (kDroneChannel, n, 0.0f); });
            h.droneNotes = {};
            if (h.droneOn) endDroneShown (h.droneB);
            h.droneOn = false;
            // 22.15: the latched keys' voices died too (or, kill 2, survive on B: released next
            // block). With HOLD still on (a load without a STEP SEQ latch) the drone takes over.
            h.latched.forEach ([&h] (int n) { h.pendingRelease.add (n); });
            h.latched = {};
        }
    }

    // ── Story 22.20: this block's devices ─────────────────────────────────────────────────────────
    // Which slots play (their carrier channels), their pins, and which went or changed (their
    // keys, pads and bend are released below). A pin is read BEFORE the release flag: the message
    // thread writes the release first, so a new pin always comes with its release.
    std::uint32_t devMask = 0, pinMaskA = 0, pinMaskB = 0;
    blockReleaseKinds = 0;
    for (int s = 0; s < kMaxDevices; ++s)
    {
        const int pin = slotPin[(size_t) s].load();
        if (! slotActive[(size_t) s].load())
            continue;
        const std::uint32_t bit = 1u << (kFirstCarrierChannel + s);
        devMask |= bit;
        if (pin == kPinA) pinMaskA |= bit;
        else if (pin == kPinB) pinMaskB |= bit;
        if (slotRelease[(size_t) s].load())
            blockReleaseKinds |= 1u << (s + 1);
    }
    blockDeviceMask.store (devMask);
    blockPinMaskA.store (pinMaskA);
    blockPinMaskB.store (pinMaskB);
    const bool anyPin = (pinMaskA | pinMaskB) != 0;
    // The standalone's own buffer carries no hardware once our callback has replaced the player's
    // (swapMidiIntake); until then its hardware content is dropped - only screen keys, computer keys
    // and agent notes play (they come through the keyboard state / the render).
    if (! isHostedByDaw() && ! deviceIntakeLive.load())
        midiMessages.clear();
    {
        const int n = buffer.getNumSamples();
        const bool ready = collectorsReady.load() && n > 0;
        const bool testPending = testMidiPending.exchange (false);
        for (int s = 0; s < kMaxDevices; ++s)
        {
            auto& dm = slotMidi[(size_t) s];
            dm.clear();
            if (ready)
                slotCollector[(size_t) s].removeNextBlockOfMessages (dm, n);
            if (testPending)
            {
                const juce::ScopedLock sl (testMidiLock);   // JASS_Render --selftest only
                dm.addEvents (slotTestMidi[(size_t) s], 0, -1, 0);
                slotTestMidi[(size_t) s].clear();
            }
            // A slot without a device, or one being released, plays nothing this block.
            if (! ((devMask >> (kFirstCarrierChannel + s)) & 1u) || ((blockReleaseKinds >> (s + 1)) & 1u))
                dm.clear();
        }
        // Devices beyond kMaxDevices: the no-device path on channel 1 (no pads, no capture).
        overflowMidi.clear();
        if (ready)
            overflowCollector.removeNextBlockOfMessages (overflowMidi, n);
        if (testPending)
        {
            const juce::ScopedLock sl (testMidiLock);   // JASS_Render --selftest only (22.24)
            overflowMidi.addEvents (overflowTestMidi, 0, -1, 0);
            overflowTestMidi.clear();
        }
        // An overflow input left (unplugged, or it got a slot): what the overflow holds ends - its
        // notes on channel 1, its bend and wheel back to the centre (they were all merged, so all go).
        if (overflowRelease.exchange (false))
        {
            for (int note = 0; note < 128; ++note)
                if ((overflowNotes[(size_t) (note >> 6)] >> (note & 63)) & 1u)
                    midiMessages.addEvent (juce::MidiMessage::noteOff (1, note), 0);
            overflowNotes = {};
            if (overflowBent)  midiMessages.addEvent (juce::MidiMessage::pitchWheel (1, 8192), 0);
            if (overflowWheel) midiMessages.addEvent (juce::MidiMessage::controllerEvent (1, 1, 0), 0);
            overflowBent = overflowWheel = false;
        }
        for (const auto meta : overflowMidi)
            if (meta.numBytes >= 2 && (meta.data[0] & 0xF0) >= 0x80 && (meta.data[0] & 0xF0) <= 0xE0 && (meta.data[0] & 0x0F) < kCcChannels)
            {
                const int status = meta.data[0] & 0xF0, d1 = meta.data[1] & 0x7F, d2 = meta.numBytes >= 3 ? (meta.data[2] & 0x7F) : 0;
                if (status == 0xB0 && (d1 == 120 || d1 == 123))
                    continue;   // its panic would end every key on channel 1, not just its own
                if (status == 0xB0 && (d1 == 64 || d1 == 66))
                    continue;   // 22.24: no pedal for a ninth keyboard - it would hold every channel-1 note, and nothing ends it when it goes
                auto& word = overflowNotes[(size_t) (d1 >> 6)];
                const std::uint64_t bit = std::uint64_t (1) << (d1 & 63);
                if (status == 0x90 && d2 > 0) word |= bit;
                else if (status == 0x80 || status == 0x90) word &= ~bit;
                else if (status == 0xE0) overflowBent = true;
                else if (status == 0xB0 && d1 == 1) overflowWheel = true;
                juce::uint8 b[3] = { (juce::uint8) status, meta.data[1], meta.numBytes >= 3 ? meta.data[2] : (juce::uint8) 0 };
                midiMessages.addEvent (b, juce::jmin (3, meta.numBytes), meta.samplePosition);
            }
        // A device that went or changed: its keys still down end now (on its carrier), its pads let
        // go; its bend / wheel recentre below. Then the release is acknowledged.
        for (int s = 0; s < kMaxDevices; ++s)
            if ((blockReleaseKinds >> (s + 1)) & 1u)
            {
                const int ch = kFirstCarrierChannel + s;
                for (int note = 0; note < 128; ++note)
                    if (keyboardState.isNoteOn (ch, note))
                        midiMessages.addEvent (juce::MidiMessage::noteOff (ch, note), 0);
                // 22.24: its pedal goes up too - a pedal held while it went would hang its notes.
                // A foot still down afterwards holds nothing until it is pressed again.
                midiMessages.addEvent (juce::MidiMessage::controllerEvent (ch, 64, 0), 0);
                setCarrierPedal (ch, false);
                releaseInputPads (s + 1);
                slotRelease[(size_t) s].store (false);
            }
    }

    // Which sound generators a layer has on (one bit each) - the drone needs one to sound.
    auto generatorMask = [] (PatchEngine& e)
    {
        unsigned mask = 0;
        for (int i = 1; i <= 3; ++i)
            if (*e.params().oscOn[(size_t) i - 1] > 0.5f) mask |= (1u << i);
        if (*e.params().karplusOn   > 0.5f) mask |= (1u << 4);
        if (*e.params().noiseOn     > 0.5f) mask |= (1u << 5);
        if (*e.params().wavetableOn > 0.5f) mask |= (1u << 6);
        if (*e.params().subOn       > 0.5f) mask |= (1u << 7);
        return mask;
    };

    // Story 22.14: the drone (its own channel, the edited layer's sound) sounds while KEYBOARD's
    // HOLD is on and a generator is on — nothing else starts it. Until 22.14 it started by itself
    // on every preset load, RESET and generator switch-on, and its edge cases kept producing bugs
    // (a C4 hung under a beat 2026-08-24, the layer-switch drone 2026-12-10).
    // 22.15/16: the drone plays the last played chord or key (C4 before any), and only while no
    // key is latched - keys played with HOLD on sound themselves and are kept past their release
    // (latchHeldKey below), so the drone steps aside for them.
    // 22.18: with SPLIT on, HOLD has two sides, each on its own layer - the main side holds the
    // keys from the split note up on A, the left side the keys below it on B (maintainer
    // 2026-12-10: a chord held left, played freely right). Without SPLIT the main side follows
    // the edited layer, as before; the left side is off. 22.20: a pinned keyboard gives HOLD its
    // two sides too - pinned B's keys the left (B), pinned A's the main side, which is then A's.
    // NEVER in a DAW (AD-13, 2026-10-11): an instrument on a track sounds when the track sends
    // notes, not by itself — and the drone kept one voice with its whole per-voice effect chain
    // rendering in every idle instance (maintainer in Waveform: "ein laufender JASS beansprucht
    // 100% CPU"). The editor shows HOLD only standalone.
    // KEYBOARD switched off takes HOLD's switch with it - nothing visible could end the drone.
    if (keyboardOnParam != nullptr && keyboardOnParam->load() < 0.5f)
        endHold();
    holdSplit     = isSplitOn();
    holdSplitNote = (int) *apvts.getRawParameterValue (Parameters::ID::splitNote);
    holdPinnedA   = pinMaskA != 0;           // 22.20: the main side is A's then
    if (! holdSplit && ! anyPin && holdSides[kHoldLeft].on.load())
    {
        holdSides[kHoldLeft].cut.store (true);   // 22.24: the HOLD the player set is gone - cut
        holdSides[kHoldLeft].on.store (false);
    }
    const bool holdAllowed = ! isHostedByDaw() || droneForTest;
    const KeySet keysDown = keysDownNow();
    auto droneOff = [this] (HoldSide& h)
    {
        h.droneNotes.forEach ([this] (int n) { keyboardState.noteOff (kDroneChannel, n, 0.0f); });
        h.droneNotes = {};
        h.droneOn = false;
        endDroneShown (h.droneB);
    };
    bool holdHere[2] {};
    bool droneJustTriggered = false;
    holdDroneBThisBlock = {};   // B drone notes started here: routed to B even if keys end them in this block
    for (int s = 0; s < 2; ++s)
    {
        auto& h = holdSides[(size_t) s];
        auto& other = holdSides[(size_t) (1 - s)];
        const bool layerB = holdSideIsB (s);
        // Never under this layer's running figure (the 2026-08-24 bug class: a C4 under a beat) -
        // a figure starting ends HOLD; switching HOLD on over one does nothing (22.18 review).
        if (h.on.load() && lanes[layerB ? 1u : 0u].latchedRoot.load() >= 0)
        {
            h.cut.store (true);   // 22.24: a figure takes over - cut
            h.on.store (false);
        }
        bool keyOnSide = false;   // a key down on this side sounds itself
        keysDown.forEach ([&] (int k) { keyOnSide = keyOnSide || holdSideOf (channelOfKind (k >> 7), k & 127) == s; });
        // Keys latched into another layer than this side's now (a layer switch, SPLIT on or off)
        // stay where they were played: released, the drone takes over on the new layer.
        const bool keysB = holdKeysAreB (s);   // 22.20: != layerB only on the main side with a pinned-A keyboard
        holdHere[s] = holdAllowed && h.on.load() && ! (! h.latched.empty() && h.latchB != keysB);
        const bool wantDrone = holdAllowed && h.on.load() && generatorMask (layerB ? engineB : engineA) != 0
                            && (h.latched.empty() || h.latchB != keysB) && ! keyOnSide;
        // HOLD stays on across a layer switch, and the drone follows: released on the layer it
        // started on (the router sends its note-off there) and started again below on the new one,
        // in this very block.
        if (h.droneOn && h.droneB != layerB)
            droneOff (h);
        if (wantDrone && ! h.droneOn)
        {
            h.droneNotes = getHoldChord (s);
            if (h.droneNotes.empty())   // nothing played on this side yet: C4, an octave below the split, or C3 (pinned keyboards, no SPLIT)
            {
                int n = s == kHoldMain ? kDroneNote : holdSplit ? juce::jlimit (0, 127, holdSplitNote - 12) : kDroneNote - 12;
                if (other.droneNotes.has (n) && n >= 12) n -= 12;
                h.droneNotes.add (n);
            }
            other.droneNotes.forEach ([&h] (int n) { h.droneNotes.remove (n); });   // one channel: never one note twice
            if (! h.droneNotes.empty())   // all taken by the other side: try again when it ends (review)
            {
                h.droneNotes.forEach ([this] (int n) { keyboardState.noteOn (kDroneChannel, n, 0.8f); });
                h.droneOn = true;
                h.droneB  = layerB;
                showDrone (layerB, h.droneNotes);   // its layer's FREQ display
                if (layerB) { holdDroneBThisBlock.lo |= h.droneNotes.lo; holdDroneBThisBlock.hi |= h.droneNotes.hi; }
                droneJustTriggered = true;
            }
        }
        else if (! wantDrone && h.droneOn)
            droneOff (h);
    }

    // Story 22.2: pitch bend and the mod wheel (CC 1) — the last value in the block is the block's
    // value; the engines push it into their voices (bend × the layer's BEND range, smoothed there;
    // the wheel as a matrix source). Channels 1..11 only: 12..16 are JASS's own. Both are the
    // hardware's standing, not part of a patch: no preset load resets them.
    // The no-device path is NOT gated on isHostedByDaw(), unlike the controller capture, and on
    // purpose: that gate keeps JASS from moving a parameter the host maps as well; bend and wheel
    // are no parameters. Hosted, nothing arrives here anyway while CMakeLists.txt keeps
    // JUCE_VST3_EMULATE_MIDI_CC_WITH_PARAMETERS=0 (VST3 has no bend or CC events of its own).
    // Switching that flag on would switch both on in a DAW — which is then what is wanted.
    // What clears a standing value without the hardware: CC 121 (Reset All Controllers) recentres
    // the bend and zeroes the wheel; a device that goes (unplugged mid-bend, it never sends its
    // 8192) recentres the layers it moved last.
    // 22.19 / 22.20: while a keyboard is pinned, each layer has its own bend and wheel - a pinned
    // keyboard moves its layer only, a following one the layers it plays now, the no-device path
    // (channel 1, the on-screen wheels) A, and B too while B plays. No pinned keyboard: B takes A's
    // values, exactly as before.
    const auto playing = layersPlaying();
    const bool bFollowsA = ! anyPin || playing.b;
    const float wheelNow = modWheel.load();   // read once: an on-screen move between two reads would be lost to B
    float wheelSeen = wheelNow;            // what A's wheel is after this block's own MIDI (not a screen move)
    if (wheelNow != modWheelSeen)          // the on-screen mod wheel moved (message thread)
    {
        // 22.20: while a keyboard is pinned the screen wheel moves the selection's layers only.
        if (anyPin && playing.b) { modWheelB = wheelNow; wheelMover[1] = -1; }
        if (anyPin && ! playing.a) { modWheel.store (modWheelSeen); wheelSeen = modWheelSeen; }   // A keeps its value
        else wheelMover[0] = -1;
    }
    for (int s = 0; s < kMaxDevices; ++s)  // a device that went recentres the layers it moved last - only those
        if ((blockReleaseKinds >> (s + 1)) & 1u)
        {
            if (bendMover[0] == s)  { pitchBend = 0.0f; bendMover[0] = -1; }
            if (bendMover[1] == s)  { pitchBendB = 0.0f; bendMover[1] = -1; }
            if (wheelMover[0] == s) { modWheel.store (0.0f); wheelSeen = 0.0f; wheelMover[0] = -1; }
            if (wheelMover[1] == s) { modWheelB = 0.0f; wheelMover[1] = -1; }
        }
    // The KEYBOARD module's on-screen wheels (22.2 addendum): a mouse move is no MIDI, so it works
    // in a DAW as well. It lands before the buffer is read: hardware in the same block wins, and
    // otherwise the last mover wins either way (the wheel is a position, not an offset).
    if (screenBendPending.exchange (false))
    {
        // 22.20: while a keyboard is pinned the screen bend moves the selection's layers only;
        // otherwise A, and B with it (as before).
        const float sb = screenBend.load();
        if (! anyPin || playing.a) { pitchBend = sb; bendMover[0] = -1; }
        if (bFollowsA) { pitchBendB = sb; bendMover[1] = -1; }
    }
    // One input's bend / wheel / CC 121 into the layers in `layers` (bit 0 A, bit 1 B).
    auto bendAndWheel = [&] (const juce::MidiBuffer& in, int device, int layers)
    {
        const bool toA = (layers & 1) != 0, toB = (layers & 2) != 0;
        for (const auto meta : in)
        {
            if (meta.numBytes < 3) continue;
            const int status = meta.data[0] & 0xF0;
            if ((meta.data[0] & 0x0F) >= kCcChannels) continue;
            if (status == 0xB0 && (meta.data[1] & 0x7F) == 121)
            {
                if (toA) { pitchBend = 0.0f; modWheel.store (0.0f); wheelSeen = 0.0f; bendMover[0] = wheelMover[0] = device; }
                if (toB) { pitchBendB = 0.0f; modWheelB = 0.0f; bendMover[1] = wheelMover[1] = device; }
                continue;
            }
            if (status == 0xE0)
            {
                const int v = (meta.data[1] & 0x7F) | ((meta.data[2] & 0x7F) << 7);   // 0..16383, centre 8192
                // Full up is exactly +1 and full down exactly -1 (the two halves differ by one step).
                const float b = v >= 8192 ? (float) (v - 8192) / 8191.0f : (float) (v - 8192) / 8192.0f;
                if (toA) { pitchBend = b; bendMover[0] = device; }
                if (toB) { pitchBendB = b; bendMover[1] = device; }
            }
            else if (status == 0xB0 && (meta.data[1] & 0x7F) == 1)
            {
                const float w = (float) (meta.data[2] & 0x7F) / 127.0f;
                if (toA) { modWheel.store (w); wheelSeen = w; wheelMover[0] = device; }
                if (toB) { modWheelB = w; wheelMover[1] = device; }
            }
        }
    };
    // The no-device path: the block buffer (a DAW track, an agent's render, the selftest rig).
    bendAndWheel (midiMessages, -1, 1 | (bFollowsA ? 2 : 0));
    // Story 22.3: the pads play PERC. Notes (on, off, poly pressure) on an input's drum channel leave
    // its buffer HERE, before the keyboard state sees them: no voice, no layer router, no STEP SEQ
    // record cursor, no split LEARN, no drone switch-off. They are queued into PERC at their sample
    // offset (rendered further down, same block). The no-device path's pads are GM's 10 by position
    // (a DAW track's channel-10 notes are the pads too); 22.20: a device's follow its profile.
    // Every input's pad releases first (a changed drum channel / pad map), then the hits in offset
    // order (PercSequencer keeps its queue sorted).
    for (int k = 0; k < kKeyKinds; ++k)
        if (devicePads[(size_t) k].rollsReset.exchange (false))
            releaseInputPads (k);   // its drum channel or pad map changed: a held pad's release would go astray
    takePads (midiMessages, 0);

    // ── 22.20: each device, on its own: its knobs / faders are recorded (the message thread maps
    // them through ITS profile, pollControllers), its pads leave, its bend / wheel move the layers
    // it plays, then its keys (note on / off, CC 120 / 123, 22.24 CC 64 - nothing else) join the block buffer on
    // its carrier channel. A device exists only in the standalone (or by a selftest seam).
    // 22.24: a panic ends every keyboard's sustain pedal (after a panic it must be pressed again).
    // The no-device path's here, a keyboard's in its intake below; the engines' pedals go up once
    // the intake is done, before the panic reaches them.
    bool pedalPanic = false;
    for (const auto meta : midiMessages)
        if (const auto m = meta.getMessage(); m.isAllNotesOff() || m.isAllSoundOff())
        {
            pedalPanic = true;
            clearAllPedalState();
            break;
        }
    for (int s = 0; s < kMaxDevices; ++s)
    {
        auto& dm = slotMidi[(size_t) s];
        if (dm.isEmpty())
            continue;
        captureControllers (dm, s);
        takePads (dm, s + 1);
        const int pin = (pinMaskA >> (kFirstCarrierChannel + s)) & 1u ? kPinA : (pinMaskB >> (kFirstCarrierChannel + s)) & 1u ? kPinB : kFollow;
        bendAndWheel (dm, s, pin == kPinA ? 1 : pin == kPinB ? 2 : ! anyPin ? 3 : ((playing.a ? 1 : 0) | (playing.b ? 2 : 0)));
        const int carrier = kFirstCarrierChannel + s;
        for (const auto meta : dm)
        {
            if (meta.numBytes < 3 || (meta.data[0] & 0x0F) >= kCcChannels)
                continue;   // channels 12..16 are never read
            const int status = meta.data[0] & 0xF0;
            const int cc = meta.data[1] & 0x7F;
            // 22.24: the sustain pedal (CC 64, >= 64 = down) joins its keys on the carrier - it holds
            // this keyboard's notes only.
            if (status == 0x80 || status == 0x90 || (status == 0xB0 && (cc == 120 || cc == 123 || cc == 64)))
            {
                if (status == 0xB0 && cc == 64)
                    setCarrierPedal (carrier, (meta.data[2] & 0x7F) >= 64);
                else if (status == 0xB0)
                {
                    pedalPanic = true;
                    clearAllPedalState();
                }
                const juce::uint8 b[3] = { (juce::uint8) (status | (carrier - 1)), meta.data[1], meta.data[2] };
                midiMessages.addEvent (b, 3, meta.samplePosition);
            }
        }
    }
    if (pedalPanic)
    {
        engineA.pedalsUp();
        engineB.pedalsUp();
    }
    if (! anyPin)   // no pinned keyboard: one bend for both layers, as before (the wheel: where it is read below)
    {
        pitchBendB = pitchBend;
        bendMover[1] = bendMover[0];
    }
    modWheelSeen = wheelSeen;              // a screen move after the read above still differs next block
    pitchBendShown.store (pitchBend);   // the on-screen pitch wheel follows the hardware strip

    keyboardState.processNextMidiBuffer(midiMessages, 0, buffer.getNumSamples(), true);
    latchHeldKey (midiMessages, holdHere);
    for (auto& h : holdSides)
        if (! h.latched.empty() && h.droneOn)   // keys just took over: the drone ends in this block, not the next
        {
            h.droneNotes.forEach ([&midiMessages] (int n) { midiMessages.addEvent (juce::MidiMessage::noteOff (kDroneChannel, n), 0); });
            h.droneNotes.forEach ([this] (int n) { keyboardState.noteOff (kDroneChannel, n, 0.0f); });
            h.droneNotes = {};
            h.droneOn = false;
            endDroneShown (h.droneB);
        }

    // Tempo-Sync (Feature): resolve the effective LFO rate + delay time ONCE per block.
    // BPM = the host's tempo when hosted (VST3/DAW), else the internal Sync Tempo knob
    // (Standalone). A division of "Free" (0) keeps the module's own free-running knob.
    double syncBpm = *apvts.getRawParameterValue(Parameters::ID::syncTempo);
    // 18.6: in a DAW the host owns the CLOCK, not just the tempo (AD-13). Transport state and the
    // position in beats are read once per block: the sequencers lock their step to the position
    // (StepSequencer::syncToHost / PercSequencer::syncToHost - two instances on two tracks then
    // agree by construction) and stand while the host stands. A host without position info, and
    // the standalone, keep the free clocks exactly as before.
    const bool hosted = isHostedByDaw() && ! standaloneClockForTestOn;
    bool hostPlaying = true;
    juce::Optional<double> hostPpq;   // JUCE's own Optional (what getPpqPosition returns)
    if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
        {
            if (auto hostBpm = pos->getBpm())
                syncBpm = *hostBpm;
            if (hosted)
            {
                hostPlaying = pos->getIsPlaying();
                hostPpq     = pos->getPpqPosition();
            }
        }
    runningBpm.store(syncBpm);   // 16.5: PERC's SAVE MIDI writes this base tempo (the host's in a DAW, MASTER standalone)
    const bool hostRunning = ! hosted || hostPlaying;
    // 18.6: STOP freezes the sequencers, PLAY continues them - wherever the host's playhead is
    // by then. The first cut counted both from the song's start, and a figure of three bars then
    // sat at step 0 only every third bar: PLAY at bar 51 began it at its last note. The second
    // cut anchored step 0 at PLAY's position, but Bitwig's STOP returns the playhead to where
    // PLAY started, so every PLAY was "the same spot" and began the figure afresh (maintainer
    // 2026-10-25: "nach Stopp beginnt es wieder von vorne"). So the anchor is moved on the PLAY
    // edge by the playhead's jump, which keeps the phase STOP left behind: the drum machine's
    // pause/continue, in host beats. Two instances on two tracks see the same edge and keep
    // their relative phase. A clip note still moves the figure's anchor to the note (below);
    // the first PLAY of a session starts at step 0. Loops and locates WHILE playing are not
    // edges: the clock then follows the host's position against the anchor, as before.
    if (hosted && hostPlaying && hostPpq.hasValue())
    {
        if (! hostWasPlaying)
        {
            auto continueAnchor = [&] (std::atomic<double>& a)
            {
                const double cur = a.load();
                a.store (cur >= 0.0 && hostLastPpq >= 0.0 ? *hostPpq - (hostLastPpq - cur)   // continue
                                                            : *hostPpq);                       // first PLAY: step 0
            };
            continueAnchor (percAnchorPpq);
            for (auto& l : lanes) continueAnchor (l.anchorPpq);
        }
        hostLastPpq = *hostPpq + buffer.getNumSamples() * syncBpm / (60.0 * juce::jmax (1.0, getSampleRate()));
    }
    hostWasPlaying = hosted && hostPlaying;
#if JASS_HOSTSYNC_DIAG
    if (hosted && ! isTimerRunning()) startTimer (500);
    diagSeqPre[0] = diagSeqPre[1] = -1;   // lane A's clock around its host sync, filled in laneOutput
    diagSeqPost[0] = diagSeqPost[1] = diagSeqPost[2] = -1;
    const bool diagPlayEdge = hosted && hostPlaying && ! diagWasPlaying;
    diagWasPlaying = hostPlaying;
#endif
    // The host's STOP stands the figure still but KEEPS its latched root (it is part of the
    // project state too, see getStateInformation): PLAY from anywhere runs it again at the
    // host's position, with or without a note from the clip. A first version cleared the latch
    // on STOP and relied on the clip re-sending its note; Bitwig does not chase a note the
    // playhead starts inside of, and a reopened project had no root at all until a note-on
    // arrived - the bass track fell silent (maintainer 2026-10-19/20).

    // CHAOS: advance the one global attractor and publish this block's snapshot. Published as 0
    // when the module is off (a routed-but-silent source, same rule as the LFOs). Advanced BEFORE
    // the global offsets below so bus targets read the current block, not the previous one.
    {
        using namespace Parameters;
        if (*apvts.getRawParameterValue(ID::chaosOn) > 0.5f)
        {
            chaos.setRate(*apvts.getRawParameterValue(ID::chaosRate));
            chaos.advance(buffer.getNumSamples());
            chaosDisplay[0].store(chaos.outX());
            chaosDisplay[1].store(chaos.outY());
        }
        else
        {
            chaosDisplay[0].store(0.0f);
            chaosDisplay[1].store(0.0f);
        }
    }

    // ── Global (master-bus) modulation offsets ──────────────────────────────────────────────
    // STEREO / MASTER / COMPRESSOR run on the SUMMED mix (further below), not per voice, so their
    // MOD MATRIX routings are applied HERE at block rate. Source values are the GLOBAL uiLfo values
    // from the PREVIOUS block (the engines display LFOs, advanced after the render) — a one-block lag that is
    // inaudible. LFO, Chaos and Mod Wheel sources drive global targets (Velocity/Envelope have no
    // single global value), which matches the editor's ring feed exactly, so ring == audio.
    // Which layers SOUND this block (21.6/21.7): live keys, a pattern aimed at them, or a release
    // tail still fading. One predicate for the render and the master-bus modulation (review).
    const auto keys = keyScope(playing);   // 21.8: which keys reach which layer (and its lane)
    std::uint8_t activeLanes = 0;          // bit i = lane i's STEP SEQ or ARP replaces its keys
    for (auto& l : lanes)
    {
        l.snapshot();                      // one read of the switches for the whole block (review)
        if (l.blockActive()) activeLanes |= (std::uint8_t) (1u << l.index);
    liveBlockLayers.store (activeLanes & 3);   // the FREQ display follows the router's liveBlock (lane 0 = A, 1 = B)
    }
    const bool layerAOn = playing.a || pinMaskA != 0 || engineA.isSounding() || (activeLanes & 1u) != 0;   // 22.20: a pinned-A keyboard plays A
    bool previewB = false;   // 21.8: a step of B's STEP SEQ being previewed makes B sound
    for (const auto meta : midiMessages)
        if (const auto m = meta.getMessage(); m.isNoteOn() && m.getChannel() == kAuditionChannelB) { previewB = true; break; }
    // A figure of B's that can play (switched on AND latched) — a switch alone renders nothing (review).
    const bool bFigure  = lanes[1].blockSeq && lanes[1].latchedRoot.load() >= 0;
    // 22.19 / 22.20: with a keyboard pinned to B, B is a manual of its own - it plays (renders,
    // claims its shared modules) whatever the selection.
    const bool layerBOn = playing.b || pinMaskB != 0 || engineB.isSounding() || bFigure || previewB;
    if (bFigure != laneBSoundingLast)      // B's shared-module claims follow its figure (message thread)
    {
        laneBSoundingLast = bFigure;
        matrixEnablesDirty.store(true);
    }

    // 22.2: the master bus's copy of the wheel — one pole, ~20 ms, because a CC that jumps several
    // steps within a block would step these block-rate targets. Stays exactly 0 while the wheel
    // is and has been at 0 (0 + c·0), and lands exactly on the wheel once it is close.
    {
        const float c = 1.0f - std::exp (-(float) buffer.getNumSamples() / (0.02f * (float) juce::jmax (1.0, getSampleRate())));
        auto follow = [c] (float& bus, float w)
        {
            bus += c * (w - bus);
            if (std::abs (w - bus) < 1.0e-4f) bus = w;
        };
        const float wA = modWheel.load();
        if (! anyPin) modWheelB = wA;   // no pinned keyboard: one wheel for both layers, as before
        follow (modWheelBus, wA);
        follow (modWheelBusB, modWheelB);   // 22.19: B's own (= A's with no pinned keyboard)
        modWheelBShown.store (modWheelB);   // B's rings show B's wheel
    }
    std::array<double, ModMatrixConfig::kNumTargets> gMod {};
    {
        using namespace Parameters;
        static constexpr int kLfoSrc[kNumLFOs] = { (int) ModSource::LFO1, (int) ModSource::LFO2,
                                                   (int) ModSource::LFO3, (int) ModSource::LFO4 };
        // AD-16 D3: both layers' matrices drive the master bus (each while it sounds); the
        // offsets add. Layer A alone is the pre-AD-16 sum, in the same order.
        for (const PatchEngine* layer : { &engineA, &engineB })
        {
            if (layer == &engineA && ! layerAOn) continue;
            if (layer == &engineB && ! layerBOn) break;
            const auto& pp = layer->params();
            if (*pp.modMatrixOn > 0.5f)
                for (int n = 1; n <= ModMatrixConfig::kNumSlots; ++n)
                {
                    const int mod = (int) *pp.modSlotModule[(size_t) n - 1];
                    if (mod <= 0) continue;   // Off
                    const int   src = (int) *pp.modSlotSource[(size_t) n - 1];
                    const int   par = (int) *pp.modSlotParam [(size_t) n - 1];
                    const float amt = *pp.modSlotAmount[(size_t) n - 1];
                    float sv = 0.0f;
                    for (int i = 0; i < kNumLFOs; ++i) if (src == kLfoSrc[i]) sv = layer->getLfoDisplayValue(i);
                    if (src == (int) ModSource::ChaosX) sv = chaosDisplay[0].load();   // global attractor —
                    if (src == (int) ModSource::ChaosY) sv = chaosDisplay[1].load();   // same values the voices get
                    if (src == (int) ModSource::ModWheel) sv = layer == &engineB ? modWheelBusB : modWheelBus;   // 22.2: global too (smoothed above)
                    const int tgt = (int) ModDest::targetOf(mod, par);
                    if (tgt > 0 && tgt < (int) gMod.size()) gMod[(size_t) tgt] += (double) amt * sv;
                }
        }   // layers
    }
    // MASTER · TEMPO — wobble the Tempo-Sync BPM so synced LFOs/delay drift around the beat (applied
    // to the resolved tempo, ±40 BPM at full modulation). Standalone only: in a DAW the MASTER
    // module is off (AD-13, Story 18.1) — the host's tempo is the tempo, its mod target is dead.
    if (! isHostedByDaw())
        syncBpm = juce::jlimit(40.0, 250.0, syncBpm + gMod[(size_t) LFOTarget::MasterTempo] * 90.0);

    // The patch's block start (Story 21.4): LFO rates, delay time, SAMPLER loop clock, and the
    // parameter push into the voices — see PatchEngine::beginBlock.
    PatchEngine::BlockContext patchCtx;
    patchCtx.numSamples  = buffer.getNumSamples();
    patchCtx.sampleRate  = getSampleRate();
    patchCtx.syncBpm     = syncBpm;
    patchCtx.chaosX      = chaosDisplay[0].load();
    patchCtx.chaosY      = chaosDisplay[1].load();
    patchCtx.accentDepth = lanes[0].seqAccent->load();   // 15.2 — layer A's STEP SEQ ACCENT (B's: ctxB below)
    patchCtx.bend        = pitchBend;                    // 22.2 — each engine applies its own range
    patchCtx.modWheel    = modWheel.load();
    patchCtx.hosted      = hosted;
    patchCtx.hostPlaying = hostPlaying;
    patchCtx.hostPpq     = hostPpq;
    SamplePlayer::resetSeekBudget();   // 12.3: per-block cap on note-on stretch pre-rolls — ONE budget per block for both layers (review)
    engineA.beginBlock(patchCtx);
    // Layer B (AD-16): not called at all while it is silent — no push, no render, no LFO advance —
    // so the instrument with B silent is the pre-AD-16 one, bit for bit. (Resolved above, before
    // the master-bus modulation.) B renders while it takes notes, and on after that until its last
    // release tail has faded — switching SINGLE from B to A lets B's notes ring out, not cut.
    if (layerBOn)
    {
        PatchEngine::BlockContext ctxB = patchCtx;
        ctxB.accentDepth = lanes[1].seqAccent->load();
        ctxB.bend        = pitchBendB;           // 22.19: B's own bend and wheel (A's with no pinned keyboard)
        ctxB.modWheel    = ! anyPin ? patchCtx.modWheel : modWheelB;   // no pin: the very value A got
        engineB.beginBlock(ctxB);
    }

    // Arpeggiator: replace the raw held chord with an automatic note sequence.
    {
        using namespace Parameters;
        // STEP SEQ (15.1) and the ARP both REPLACE the held chord, so they cannot both run. The
        // sequencer wins: it is the more specific instrument. The editor also switches the other
        // module off when one is enabled, so the rack never shows a lit module doing nothing.
        // PERC transport, resolved BEFORE the STEP SEQ block: the quantised entry below reads
        // perc.enabled and perc.samplesToPatternStart(), and both used to be refreshed only in
        // the render section further down — so the first block after a preset load saw the
        // PREVIOUS patch's drum state and skipped the quantisation (bass permanently off the
        // beat). Kit, levels and rendering stay below; only the clock moves up here.
        {
            // STOP (header latch) counts as "not running" here on purpose: the clock stands, the
            // playhead goes out, and the STEP SEQ does not wait for a drum downbeat that will not
            // come. Rendering below still runs, so a grid click can sound its lane while held.
            const bool percOn = *apvts.getRawParameterValue(ID::percOn) > 0.5f && ! percHeld.load()
                                && hostRunning;   // 18.6: in a DAW the host's STOP stops the drums too
            if (! percOn && perc.enabled)
                perc.reset();      // switched off or held ⇒ the next start is a downbeat, not where it stopped
            // The drums (re)starting IS a downbeat (maintainer 2026-10-11: after STOP, or after
            // switching PERC on, the bass ran on out of step). With a figure RUNNING, both wait
            // for the figure's next step boundary: the running bass step finishes, then figure
            // (legato, step 0 takes the voice over like a TIE) and drums start on the same sample.
            // An immediate jump cut the running step short — the "rhythmischer Ruck". With no
            // figure running the drums start now, and a figure entered later quantises to them.
            // A SYNC change under running drums (by hand, or a LOAD that switches 1/16 <-> 1/8T)
            // re-anchors them like a (re)start when a figure runs: the step index carried over
            // from the old division put the drums' downbeat off the figure's bar until restarted
            // (code review 2026-12-14). Standalone only - in a DAW the host lock below follows the
            // new division by itself; with no figure running there is no bar to rejoin.
            const int percSyncNow = (int) *apvts.getRawParameterValue(ID::percSync);
            const bool percSyncMoved = percSyncSeen >= 0 && percSyncNow != percSyncSeen;
            percSyncSeen = percSyncNow;
            bool figureRunning = false;
            for (auto& l : lanes)
                figureRunning = figureRunning || (l.seq.enabled && l.seq.playingStep() >= 0);
            if (percOn && (! perc.enabled || (percSyncMoved && ! hosted && figureRunning)))
            {
                // Reset on the RISING edge as well: PercSequencer advances its sample counter even
                // while disabled (the lanes keep rendering), so the falling-edge reset above had
                // drifted by the length of the hold — step 0 then fired up to one step late, and
                // the drums came in a fraction of a step behind the bass (maintainer 2026-10-11:
                // "um einen halben Takt (einen Step?) verschoben"; found with a sample simulation).
                perc.reset();
                // Standalone only: in a DAW both clocks follow the host's position (below), so
                // there is nothing to negotiate between them.
                // 21.8: with figures in both layers, the first running one sets the moment and
                // every running figure restarts on it, so they stay together with the drums.
                if (! hosted)
                    for (auto& ref : lanes)
                        if (ref.seq.enabled && ref.seq.playingStep() >= 0)
                        {
                            const int wait = ref.seq.samplesToNextStep();
                            perc.setStartDelay(wait);
                            for (auto& l : lanes)
                                if (l.seq.enabled && l.seq.playingStep() >= 0)
                                    l.seq.restartLegatoIn(wait);
                            break;
                        }
            }
            perc.enabled = percOn;
            perc.length  = (int) *apvts.getRawParameterValue(ID::percLength);
            const int pdiv = (int) *apvts.getRawParameterValue(ID::percSync);
            perc.stepSeconds = SyncDivision::isSynced(pdiv)
                                   ? SyncDivision::delaySeconds(syncBpm, pdiv)
                                   : 1.0 / juce::jmax(0.5, (double) *apvts.getRawParameterValue(ID::percRate));
            // 18.6: lock the drum clock to the host's bar position (a free RATE has no beat to lock to).
            if (hosted && hostPlaying && percOn && hostPpq.hasValue() && SyncDivision::isSynced(pdiv))
            {
                const double anchor = percAnchorPpq.load();   // PLAY's position = step 0 (see above)
                perc.syncToHost((*hostPpq - (anchor >= 0.0 ? anchor : 0.0)) / SyncDivision::beatsPerCycle(pdiv));
            }
        }

        // Story 21.8: each layer's STEP SEQ / ARP — one lane per layer, the same code for each.
        // Stage 1 (raw keys): every lane reads its root / held chord and anchors from the keys that
        // reach its layer. Stage 2: the keys a running lane takes leave the buffer (a key that also
        // reaches a layer whose lane is idle stays — the router keeps it from the busy one). Stage
        // 3: each lane writes its pattern on its own channel.
        for (auto& l : lanes)
            laneInput(l, midiMessages, keys, syncBpm, hosted, hostPlaying, hostPpq);
        if (activeLanes != 0)
        {
            auto& kept = arpKeptScratch; kept.clear();
            std::bitset<kKeyIds> liveThisBlock;   // live note-ons let through in THIS block (review); 22.20: per key kind
            for (const auto meta : midiMessages)
            {
                auto m = meta.getMessage();
                const int ch = m.getChannel();
                const int kind = keyKindOf (ch);   // 22.20: channel 1 or a keyboard's carrier
                if (kind >= 0)
                {
                    // A key reaching only busy layers is the pattern's; one reaching an idle layer
                    // plays live there. A note-off follows its note-on — also when both land in this
                    // block (a tap, a short DAW clip note): the router learns of this block's
                    // note-ons only later, so they are remembered here.
                    const int nn = m.getNoteNumber() & 127;
                    const size_t id = (size_t) (kind * 128 + nn);
                    if (m.isNoteOn())
                    {
                        std::uint8_t reach = 0;
                        for (const auto& l : lanes)
                            if (keys.reaches(l.index, ch, nn)) reach |= (std::uint8_t) (1u << l.index);
                        if (reach != 0 && (reach & ~activeLanes) == 0) continue;
                        liveThisBlock.set(id);
                    }
                    if (m.isNoteOff() && ! layerRouter.isRouted(ch, nn) && ! liveThisBlock[id])
                        continue;
                }
                kept.addEvent(m, meta.samplePosition);
            }
            midiMessages.swapWith(kept);
        }
        for (auto& l : lanes)
            laneOutput(l, midiMessages, keys, buffer.getNumSamples(), syncBpm, hosted, hostPlaying, hostPpq, hostRunning);

#if JASS_HOSTSYNC_DIAG
        // Per-block record after a PLAY edge, an anchor move or a state change (Bitwig diagnosis,
        // 2026-10-19): layer A's figure and the drums, as before 21.8 (ported, review).
        if (hosted)
        {
            const auto& la = lanes[0];
            const double anchorNow = la.anchorPpq.load();
            const int stateNow = (perc.enabled ? 1 : 0) | (percKitPending.load() ? 2 : 0) | (hostPlaying ? 4 : 0) | (la.seq.enabled ? 8 : 0);
            if (diagPlayEdge || anchorNow != diagLastAnchor || stateNow != diagLastState) diagBlocksLeft = 24;
            diagLastAnchor = anchorNow; diagLastState = stateNow;
            if (diagBlocksLeft > 0)
            {
                --diagBlocksLeft;
                const int sdivD = (int) la.seqSync->load();
                auto& r = diag[(size_t) (diagWrite.load() % 256)];
                r.t = juce::Time::getMillisecondCounterHiRes();
                r.ppq = hostPpq.hasValue() ? *hostPpq : -999.0;
                r.stepsPos = hostPpq.hasValue() ? *hostPpq / juce::jmax (1e-9, SyncDivision::beatsPerCycle(sdivD)) : -999.0;
                r.anchor = anchorNow; r.percAnchor = percAnchorPpq.load();
                r.playing = hostPlaying ? 1 : 0; r.seqOn = la.seq.enabled ? 1 : 0; r.latch = la.latchedRoot.load();
                r.percOn = perc.enabled ? 1 : 0; r.kitPending = percKitPending.load() ? 1 : 0;
                r.kitIdx = (int) *apvts.getRawParameterValue(Parameters::ID::percKit); r.percStep = perc.playingStep();
                r.preIdx = diagSeqPre[0]; r.preCnt = diagSeqPre[1];
                r.postIdx = diagSeqPost[0]; r.postCnt = diagSeqPost[1]; r.postDelay = diagSeqPost[2];
                r.fired = la.seq.enabled ? la.seq.playingStep() : -1; r.n = buffer.getNumSamples();
                diagWrite.fetch_add (1);
            }
        }
#endif
    }

    // Don't let the HOLD drone pluck the Karplus string (it's played via
    // the keyboard). Suppress the pluck only for the drone's own note-on.
    // Manual PLUCK (button / spacebar): re-excite the Karplus string on every voice.
    // RT-safe — the atomic flag is set on the message thread and consumed here.
    const bool pluckNow = pluckRequested.exchange(false);
    if (droneJustTriggered)
    {
        engineA.setPluckEnabled(false);
        engineB.setPluckEnabled(false);
        // A PLUCK with nothing sounding switched HOLD on, and its drone starts in this very block:
        // the voice does not exist yet when pluck() runs below, so the drone's own onset plucks
        // the edited layer's string - else the first SPACE was silent (22.14 review).
        if (pluckNow)
            focusedEngine().setPluckEnabled(true);
    }
    if (pluckNow)
        focusedEngine().pluck();   // AD-16: the layer being edited

    // A host's All-Notes-Off / All-Sound-Off (any channel but the pattern's own) also releases the
    // ARP / STEP SEQ voices: before 21.7 they played channel 1 and a channel-1 panic reached them;
    // on the pattern channel it would not (review 2026-11-18). Block-granular, alloc-free.
    // 22.20: a keyboard's panic (its carrier) reaches the figures of the layers it plays only.
    {
        unsigned laneMask = 0;
        for (const auto meta : midiMessages)
            if (const auto m = meta.getMessage(); (m.isAllNotesOff() || m.isAllSoundOff())
                                                  && m.getChannel() != kPatternChannel && m.getChannel() != kPatternChannelB)
            {
                const int ch = m.getChannel();
                if (keyKindOf (ch) > 0)
                {
                    const int pin = pinOfChannel (ch);
                    laneMask |= pin == kPinA ? 1u : pin == kPinB ? 2u : (playing.a ? 1u : 0u) | (playing.b ? 2u : 0u);
                }
                else
                    laneMask = 3u;
                if (laneMask == 3u)
                    break;
            }
        if (laneMask != 0)
        {
            engineA.pedalsUp();   // 22.24: allNotesOff clears the pedal bits, not the voices' flags
            engineB.pedalsUp();
        }
        for (const auto& l : lanes)
            if ((laneMask >> l.index) & 1u)
            {
                engineA.releaseChannel(l.channel);
                engineB.releaseChannel(l.channel);
            }
    }

    // Poly-glide (portamento) and mono glide: on the FINAL midi buffer (after the arpeggiator) so
    // it glides arp steps too — see PatchEngine::processGlide.
    // AD-16: B off — layer A gets the buffer untouched (the router only keeps its note memory).
    // B on — the router splits the buffer into one per layer (LAYER: both, SPLIT: below → B).
    // 22.24: the pedal state the engines get (channels 1..9), for layer B's start below. A panic
    // clears every channel's, as the synthesiser does.
    for (const auto meta : midiMessages)
    {
        const auto m = meta.getMessage();
        if (m.isAllNotesOff() || m.isAllSoundOff())
            enginePedalMask = 0;
        else if (m.isController() && m.getControllerNumber() == 64 && m.getChannel() <= kFirstCarrierChannel + kMaxDevices - 1)
        {
            if (m.getControllerValue() >= 64) enginePedalMask |= 1u << m.getChannel();
            else                              enginePedalMask &= ~(1u << m.getChannel());
        }
    }
    if (! layerBOn)
    {
        layerRouter.track(midiMessages);
        engineA.processGlide(midiMessages, kDroneChannel);
        engineA.render(buffer, midiMessages);
        applyLayerGain(0, buffer, buffer.getNumSamples());
    }
    else
    {
        LayerRouter::Settings rs;
        rs.playA           = playing.a;
        rs.playB           = playing.b;
        rs.split           = holdSplit;       // read once per block: HOLD's sides and the router agree (22.18)
        rs.splitNote       = holdSplitNote;
        rs.focusB          = isFocusB();   // A+B edits through A: drone and preview stay on A
        rs.patternChannelA = kPatternChannel;    // 21.8: each lane's channel goes to its layer
        rs.patternChannelB = kPatternChannelB;
        rs.liveBlock       = activeLanes;        // ...and a busy lane's layer takes no live keys
        rs.droneChannel    = kDroneChannel;
        rs.droneBLo = holdDroneBThisBlock.lo; rs.droneBHi = holdDroneBThisBlock.hi;
        for (const auto& h : holdSides)   // 22.18: each HOLD side's drone to its own layer
            if (h.droneOn && h.droneB) { rs.droneBLo |= h.droneNotes.lo; rs.droneBHi |= h.droneNotes.hi; }
        rs.auditionChannel = kAuditionChannel;
        rs.auditionChannelB = kAuditionChannelB;   // 21.8: B's STEP SEQ preview
        rs.liveMask        = (1u << 1) | devMask;  // 22.20: channel 1 and every keyboard's carrier are live keys
        rs.pinAMask        = pinMaskA;             // ...a pinned keyboard's to its layer
        rs.pinBMask        = pinMaskB;
        layerRouter.route(midiMessages, layerMidiA, layerMidiB, rs);
        // 22.24: B got no MIDI while it was silent - it may have missed a pedal going down or up.
        // On its start it is told every channel's state (down and up), so it neither misses a held
        // pedal nor keeps a stale one.
        if (! layerBWasOn)
            for (int ch = 1; ch < kFirstCarrierChannel + kMaxDevices; ++ch)
                layerMidiB.addEvent (juce::MidiMessage::controllerEvent (ch, 64, ((enginePedalMask >> ch) & 1u) != 0 ? 127 : 0), 0);

        engineA.processGlide(layerMidiA, kDroneChannel);
        engineA.render(buffer, layerMidiA);
        applyLayerGain(0, buffer, buffer.getNumSamples());

        const int n = buffer.getNumSamples();
        layerBRender.setSize(buffer.getNumChannels(), n, false, false, true);   // no realloc within capacity
        layerBRender.clear();
        engineB.processGlide(layerMidiB, kDroneChannel);
        engineB.render(layerBRender, layerMidiB);
        applyLayerGain(1, layerBRender, n);
        for (int c = 0; c < buffer.getNumChannels(); ++c)
            buffer.addFrom(c, 0, layerBRender, c, 0, n);
    }
    layerBWasOn = layerBOn;

    // ---- PERC (Story 16.1): layer B, straight into the summed mix -----------------------------
    // Here and not inside a voice, which is the whole point: a voice would drag the kit through
    // the patch's filter and effect chain. After the synth so it mixes with it, before the
    // compressor so the master glue and the MASTER level still apply — and nothing else does.
    {
        using namespace Parameters;
        // Transport (enabled + falling-edge reset + length + stepSeconds) is resolved ABOVE the
        // STEP SEQ block, where the quantised entry needs it fresh — see the comment there.
        const bool percOn = perc.enabled;

        // Its OWN kit, independent of the SAMPLER's set — a sampled instrument and a drum kit have
        // to coexist, which is the case this module exists for. While a preset's kit is still being
        // fetched, hand in NOTHING rather than the set the stale index points at.
        // KIT is the store index PLUS ONE; 0 means no kit at all - asked for here, because getSet
        // clamps its index (12.8: '(no kit)' played the store's first set).
        const int kitIdx = (int) *apvts.getRawParameterValue(ID::percKit) - 1;
        perc.setSource(percKitForTest != nullptr ? percKitForTest
                       : percKitPending.load()   ? nullptr
                       : percKitMissing.load()   ? nullptr   // 12.8: asked for, not there
                       : kitIdx < 0              ? nullptr
                                                 : SampleBankStore::instance().getSet(kitIdx));
        perc.kitPending = percKitForTest == nullptr && percKitPending.load();   // silent, but in time
        // 22.3: the pads play while the module is on - also under its STOP latch or a host's STOP.
        perc.padsLive = *apvts.getRawParameterValue(ID::percOn) > 0.5f;
        // 22.10: live recording ends with the module (nothing to record into a switched-off PERC);
        // the REC latch then goes out. The VEL switch plays the stored strengths.
        if (! perc.padsLive && percRecording.load())
            percRecording.store(false);
        perc.recording   = percRecording.load();
        perc.useVelocity = *apvts.getRawParameterValue(ID::percVel) > 0.5f;
        perc.amp    = *apvts.getRawParameterValue(ID::percAmp);
        for (int l = 0; l < PercSequencer::kLanes; ++l)
        {
            perc.note [(size_t) l] = (int) *apvts.getRawParameterValue(ID::percNote (l + 1));
            perc.level[(size_t) l] =       *apvts.getRawParameterValue(ID::percLevel(l + 1));
            perc.pan  [(size_t) l] =       *apvts.getRawParameterValue(ID::percPan  (l + 1));
            // Same bound playback uses (see PercSequencer::processBlock) — cells past LENGTH are
            // never read, so they are not copied either (16 pages would be ~3000 loads per block).
            if (percOn)
                for (int s = 0, n = juce::jlimit(1, (int) PercSequencer::kMaxSteps, perc.length); s < n; ++s)
                    perc.on[(size_t) l][(size_t) s] = (std::uint8_t) patterns.perc.velocity(l, s);   // AD-14: one relaxed load per cell
        }
        // A step just placed in the grid sounds once, whether or not the pattern is running.
        if (const int req = percAuditionLane.exchange(-1); req >= 0)
            perc.triggerLane(req & 0xff, (double) (req >> 8) / 127.0);   // 16.6: at the step's strength
        // Rendered even when the module is off: the preview above, and the tail of a hit still
        // ringing when it was switched off, both have to come out.
        perc.processBlock(buffer, buffer.getNumSamples());
        // 22.10: the hits recorded in this block go into the grid - the one audio-thread writer of
        // the PatternStore (AD-14 exception): the same relaxed cell exchange + revision bump a grid
        // click uses, so the grid's repaint and the preset-modified check see them.
        for (int i = 0; i < perc.recordedCount(); ++i)
        {
            const auto& h = perc.recordedAt(i);
            patterns.perc.setVelocity(h.lane, h.step, h.velocity);
        }
        percStepDisplay.store(percOn ? perc.playingStep() : -1);
    }

    // Mirror the note the STEP SEQ is holding, so the on-screen keyboard can show what the pattern
    // is playing (maintainer 2026-08-11). Display only: the sequencer's notes go straight into the
    // MIDI buffer and must stay out of the keyboard STATE, or they would come back as held keys and
    // the pattern would keep re-rooting itself.
    for (auto& l : lanes)
    {
        l.noteDisplay.store(l.seq.enabled ? l.seq.currentNote() : -1);
        // …and the step it is on, so STEP SEQ can mark the running step the way PERC's grid does.
        l.stepDisplay.store(l.seq.enabled ? l.seq.playingStep() : -1);
    }

    if (droneJustTriggered)
    {
        engineA.setPluckEnabled(true);
        engineB.setPluckEnabled(true);
    }

    // Advance the display / GLOBAL LFOs (20.1) — after the render, as before; see
    // PatchEngine::endBlock.
    engineA.endBlock(patchCtx);
    if (layerBOn)
        engineB.endBlock(patchCtx);

    // Master-bus compressor: glue the summed mono mix before it is widened.
    {
        using namespace Parameters;
        compressor.enabled   = *apvts.getRawParameterValue(ID::compOn) > 0.5f;
        // Base + MOD MATRIX offset (gMod), each clamped to the param's own range.
        compressor.threshold = juce::jlimit(-60.0f, 0.0f,   (float) (*apvts.getRawParameterValue(ID::compThreshold) + gMod[(size_t) LFOTarget::CompThreshold] * 12.0));
        compressor.ratio     = juce::jlimit(1.0f, 20.0f,    (float) (*apvts.getRawParameterValue(ID::compRatio)     + gMod[(size_t) LFOTarget::CompRatio]     * 4.0));
        compressor.attackMs  = juce::jlimit(0.1f, 100.0f,   (float) (*apvts.getRawParameterValue(ID::compAttack)    + gMod[(size_t) LFOTarget::CompAttack]    * 20.0));
        compressor.releaseMs = juce::jlimit(10.0f, 1000.0f, (float) (*apvts.getRawParameterValue(ID::compRelease)   + gMod[(size_t) LFOTarget::CompRelease]   * 100.0));
        compressor.makeupDb  = juce::jlimit(0.0f, 24.0f,    (float) (*apvts.getRawParameterValue(ID::compMakeup)    + gMod[(size_t) LFOTarget::CompMakeup]    * 6.0));
        compressor.process(buffer);
    }

    // Final pseudo-stereo stage: turns the mono mix into a wide stereo image. Only in Pseudo-Stereo
    // mode (Epic 10) — Mono needs no widening, and Stereo-Pan already produces a true stereo image (the
    // voices pan into L/R), so widening it would double-image. The width/time knobs still feed it.
    const int outMode = (int) *apvts.getRawParameterValue(Parameters::ID::outputMode);
    stereoWidth.enabled = (outMode == (int) OutputMode::PseudoStereo)
                          && *apvts.getRawParameterValue(Parameters::ID::stereoOn) > 0.5f;
    stereoWidth.width   = juce::jlimit(0.0f, 1.0f,  (float) (*apvts.getRawParameterValue(Parameters::ID::stereoWidth) + gMod[(size_t) LFOTarget::StereoWidth] * 1.0));
    stereoWidth.timeMs  = juce::jlimit(1.0f, 15.0f, (float) (*apvts.getRawParameterValue(Parameters::ID::stereoTime)  + gMod[(size_t) LFOTarget::StereoTime]  * 7.0));
    stereoWidth.process(buffer);

    // Kunstkopf externalization (Story 10.4): shared binaural early-reflection stage, bus-level and
    // ONLY in Kunstkopf mode — the other four modes are byte-identical to before (regression oracle).
    // Runs once on the stereo mix (not per voice): reflections need no per-source accuracy to move
    // the image out of the head, so the shared pattern gets the effect at a fixed, tiny cost.
    {
        const bool kunstkopf = (outMode == (int) OutputMode::Kunstkopf) && buffer.getNumChannels() >= 2;
        if (kunstkopf && !wasKunstkopf)
            binauralRoom.reset();   // entering the mode: clear stale ring content
        wasKunstkopf = kunstkopf;
        if (kunstkopf)
            binauralRoom.process(buffer.getWritePointer(0), buffer.getWritePointer(1),
                                 buffer.getNumSamples(),
                                 *apvts.getRawParameterValue(Parameters::ID::hrtfRoom));
    }

    // Master volume — gated by masterOn (Story 2.4): off => silent output. Base + MOD MATRIX offset,
    // applied as a per-block RAMP (prev→cur) so LFO-modulated VOL doesn't zipper.
    // In a DAW the MASTER module is off (AD-13, Story 18.1): mute ignored, VOL mod dead — the
    // track fader is the one level and the host's mute is the mute. The stored params stay
    // untouched so the same patch keeps its VOL/mute in the standalone. The host gain is a FIXED
    // pad equal to VOL's default (0.5, -6 dB), not unity: every preset so far sits at that VOL,
    // so unity put each one 6 dB hotter in a DAW than in the standalone, and the Init stack
    // (three oscillators at 0.5) peaked at +7 dBFS (headless bounce, maintainer 2026-11-04).
    // With the pad a patch lands in the DAW at the level it has in the standalone.
    const bool  masterOn   = *apvts.getRawParameterValue(Parameters::ID::masterOn) > 0.5f;
    const float masterVol  = juce::jlimit(0.0f, 1.0f, (float) (apvts.getRawParameterValue(Parameters::ID::masterVol)->load() + gMod[(size_t) LFOTarget::MasterVol] * 1.0));
    const float masterGain = isHostedByDaw() ? kHostPad : (masterOn ? masterVol : 0.0f);
    buffer.applyGainRamp(0, buffer.getNumSamples(), prevMasterGain, masterGain);
    prevMasterGain = masterGain;

    // Capture the STEREO output for OSCILLOSCOPE + SPECTRUM (Story 10.6) — the VERY LAST stage:
    // the displays show exactly what leaves the plugin ("was hinten rauskommt"), including the
    // whole master section (compressor, widener, Binaural/Kunstkopf, ROOM) and master volume.
    // (Supersedes the Story-2.3 pre-bus mono tap, deliberately: the engine output is genuinely
    // stereo since Epic 10 and the user wants to SEE the spatial stages.)
    {
        const float* capL = buffer.getReadPointer(0);
        const float* capR = buffer.getNumChannels() > 1 ? buffer.getReadPointer(1) : capL;
        for (int i = 0; i < buffer.getNumSamples(); ++i)
            waveformCapture.writeSample(capL[i], capR[i]);
    }
}

// ── Story 21.8: one layer's STEP SEQ / ARP (a PatternLane) ─────────────────────────────────────
// The code below is the pre-21.8 sequencer block, per lane: every id is the lane's own (prefixed
// for B), its keys are the keys that reach its layer, its notes go out on its own channel, and a
// TIE/SLIDE retunes a voice of its own layer. Nothing here names a particular lane.
void SynthyProcessor::laneInput (PatternLane& lane, const juce::MidiBuffer& rawMidi, const PatternLane::KeyScope& keys,
                                 double syncBpm, bool hosted, bool hostPlaying, const juce::Optional<double>& hostPpq)
{
    if (! lane.blockSeq)
        return;
    auto& seq = lane.seq;
    auto feeds = [&] (int ch, int n) { return keys.reaches (lane.index, ch, n); };
    // 22.20: the live key channels - channel 1 and every keyboard's carrier (a pinned one feeds its
    // layer's lane only, a following one by the selection / split).
    auto anyLiveKeyOn = [&] (int n)
    {
        for (int ch = 1; ch < kFirstCarrierChannel + kMaxDevices; ++ch)
            if (keys.isLiveChannel (ch) && keyboardState.isNoteOn (ch, n) && feeds (ch, n))
                return true;
        return false;
    };

    seq.enabled = true;
    seq.length  = (int) lane.seqLength->load();
    // Step length: the musical division against the resolved tempo (host BPM when hosted, else the
    // MASTER knob), or the free-running RATE in steps/s. Same clock the LFOs and DELAY ride on, so a
    // synced pattern cannot drift against a synced delay.
    const int sdiv = (int) lane.seqSync->load();
    seq.stepSeconds = SyncDivision::isSynced(sdiv)
                          ? SyncDivision::delaySeconds(syncBpm, sdiv)
                          : 1.0 / juce::jmax(0.5, (double) lane.seqRate->load());
    seq.gate = lane.seqGate->load();
    lane.stepSecondsDisplay.store(seq.stepSeconds);   // the GATE preview's time base (editor)
    // Only the playable range is copied: playback clamps to `length` with the same bound, so steps
    // beyond it are never read — and at kMaxSteps 768 (16 pages) copying the full arrays would be
    // ~3000 atomic loads per block for a 16-step figure.
    const auto& fig = patterns.steps[(size_t) lane.index];
    const int seqUsed = juce::jlimit(1, (int) StepSequencer::kMaxSteps, seq.length);
    for (int s = 0; s < seqUsed; ++s)   // AD-14: from the PatternStore, one relaxed load per cell
    {
        seq.pitch [(size_t) s] = fig.pitch (s);
        seq.on    [(size_t) s] = fig.on    (s);
        seq.accent[(size_t) s] = fig.accent(s);   // 15.2
        seq.sgate [(size_t) s] = fig.gate  (s);   // 15.7
    }

    // The LOWEST held live note that reaches this layer is the root the step offsets are added
    // to; the ch.16 HOLD drone is excluded, exactly as for the arp. While the editor is
    // RECORDING this lane's figure (15.4) the search is skipped outright: those keys are being
    // written into the steps, and taking one as the root would restart and transpose the pattern on
    // every note entered.
    int root = -1;
    if (! lane.recordArmed.load())
    {
        for (int n = 0; n < 128 && root < 0; ++n)
            if (anyLiveKeyOn (n))
                root = n;
        // A note whose note-off lands in the SAME block is already up by now and the search above
        // never sees it — a short clip note in a DAW, or a tapped key. It still latches: take the
        // lowest channel-1 note-on of this block (maintainer 2026-10-19, Bitwig: the figure started
        // "nur manchmal" — a block-alignment lottery).
        if (root < 0)
            for (const auto meta : rawMidi)
                if (const auto m = meta.getMessage(); m.isNoteOn() && keys.isLiveChannel (m.getChannel())
                                                      && feeds(m.getChannel(), m.getNoteNumber()))
                    if (root < 0 || m.getNoteNumber() < root)
                        root = m.getNoteNumber();
    }
    lane.blockRoot = root;

    // 18.6 ANCHOR: in a host the figure's step 0 is where its note ENTERED, not the song's start.
    // The host position is taken modulo LEN (syncToHost), and a 48-step figure is three bars:
    // counted from bar 1 it sits at step 0 only every third bar, so a clip launched or a PLAY
    // pressed anywhere else began the figure in its middle (maintainer 2026-10-25, Bitwig: "der
    // erste gespielte Ton ist der letzte der Sequenz"). The edge is taken event by event, not from
    // the keys held at the block's end: a clip boundary in a DAW is a note-off and a note-on at the
    // SAME sample, and that is a fresh entry - only a key added while another is really still down
    // changes the root without restarting, exactly the standalone's rule. The note's exact position,
    // not a grid: the user placed it. A key pressed while the host stands anchors nothing.
    {
        const bool anchorArmed = hosted && hostPlaying && hostPpq.hasValue()
                              && SyncDivision::isSynced(sdiv) && ! lane.recordArmed.load();
        for (const auto meta : rawMidi)
        {
            const auto m = meta.getMessage();
            if (m.getChannel() != 1) continue;
            // A release always clears its key, whichever layer it reaches NOW: the split or the
            // selection may have moved since its note-on, and a bit left set would keep the
            // "from silence" edge from ever arming the anchor again (review).
            if (m.isNoteOff() || (m.isNoteOn() && m.getVelocity() == 0))
            {
                lane.hostKeysDown.reset ((size_t) m.getNoteNumber());
                continue;
            }
            if (m.isNoteOn() && ! feeds(1, m.getNoteNumber()))
                continue;   // a key of another layer does not anchor this figure (hosted: no devices, 22.20)
            if (m.isNoteOn())
            {
                // A note-off at this very sample that the buffer orders AFTER the note-on still
                // belongs before it (a clip boundary): apply those first.
                for (const auto later : rawMidi)
                    if (later.samplePosition == meta.samplePosition)
                        if (const auto l = later.getMessage(); l.isNoteOff() && l.getChannel() == 1)
                            lane.hostKeysDown.reset ((size_t) l.getNoteNumber());
                if (lane.hostKeysDown.none() && anchorArmed)
                    lane.anchorPpq.store (*hostPpq + meta.samplePosition * syncBpm / (60.0 * juce::jmax (1.0, getSampleRate())));
                lane.hostKeysDown.set ((size_t) m.getNoteNumber());
            }
            else if (m.isAllNotesOff() || m.isAllSoundOff())
                lane.hostKeysDown.reset();
        }
    }

    // LATCH (maintainer 2026-08-11): the first key takes the pattern over and it keeps running after
    // the key is released — holding one down for a whole piece is not playing, it is standing
    // still. What changes the root afterwards is a NEW key, or an octave shift, which the editor
    // applies to this latched value (there is no held key left for it to move). Switching the
    // module off clears the latch, so the transport is still the module's own switch.
    if (root >= 0)
        lane.latchedRoot.store(root);
    const int playRoot = lane.latchedRoot.load();
    if (playRoot >= 0)
        seq.setRoot(playRoot);

    // Preset-load latch (15.5): a stored latch must ALWAYS enter on the drums' downbeat. The
    // rising-edge logic below cannot see this case — a latch loaded over a still-running one keeps
    // playRoot high, so there is no edge. applySeqLatchRoot sets the flag; the restart itself
    // happens in laneOutput, AFTER the chord filter, because its note-off must land in the buffer
    // that is kept: everything channel-1 in the RAW buffer may be dropped there, and a swallowed
    // note-off is a bass note that hangs forever (maintainer found it in minutes: "irgendwas wird
    // nicht richtig abgeschaltet").
    lane.blockRequantize = lane.requantize.exchange(false) && playRoot >= 0;
    if (lane.blockRequantize)
        lane.seqKeyWasHeld = true;   // edge consumed — the check below must not fire again

    // Quantised entry (16.1): a figure started from silence while PERC runs waits for the drum
    // pattern's next step 0. Only on the rising edge — a key ADDED to an already running figure
    // must not restart or delay anything, exactly as in 15.1. 21.8: without PERC, a figure entering
    // while another layer's figure runs waits for that one's next step, so the two share the grid.
    const bool rising = playRoot >= 0 && ! lane.seqKeyWasHeld;
    const bool resume = rising && lane.resumeEntry.exchange (false);
    if (! hosted && rising)   // 18.6: a DAW's grid rules
    {
        const int sincePerc = perc.enabled ? perc.samplesSincePatternStart() : -1;
        if (resume && sincePerc >= 0)
            // Brought back while the drums run: no wait for the downbeat - the step it would be on.
            seq.enterAt (StepSequencer::resumeEntryFor (sincePerc, seq.stepIntervalSamples(),
                                                        juce::jlimit (1, StepSequencer::kMaxSteps, seq.length),
                                                        (int) (getSampleRate() * StepSequencer::kEntryGraceSeconds)));
        else if (perc.enabled)
        {
            // Just after the downbeat (the grace): enter now, the first step shortened - not a
            // whole pattern later. A press aimed at the one always lands a little behind it.
            const int wait = perc.samplesToPatternStart();
            const int late = StepSequencer::lateEntryFor (wait, perc.samplesSincePatternStart(),
                                                          (int) (getSampleRate() * StepSequencer::kEntryGraceSeconds),
                                                          seq.stepIntervalSamples());
            seq.setStartDelay (late >= 0 ? 0 : wait);
            seq.setLateEntry (late >= 0 ? late : 0);
        }
        else
            for (const auto& other : lanes)
                if (&other != &lane && other.seq.enabled && other.seq.playingStep() >= 0)
                {
                    seq.setStartDelay(other.seq.samplesToNextStep());
                    break;
                }
    }
    // A figure starting (rising edge, also from a played key) ends HOLD - the instrument plays
    // now; before 22.15 the key itself did that (22.15 review).
    if (playRoot >= 0 && ! lane.seqKeyWasHeld && seq.enabled)
        endHold();
    lane.seqKeyWasHeld = (playRoot >= 0);
}

void SynthyProcessor::laneOutput (PatternLane& lane, juce::MidiBuffer& midi, const PatternLane::KeyScope& keys, int numSamples,
                                  double syncBpm, bool hosted, bool hostPlaying, const juce::Optional<double>& hostPpq, bool hostRunning)
{
    PatchEngine& engine = lane.index == 0 ? engineA : engineB;
    auto& seq = lane.seq;
    if (lane.blockSeq)
    {
        const int playRoot = lane.latchedRoot.load();
        const int sdiv = (int) lane.seqSync->load();
        if (lane.blockRequantize)
        {
            // Restart at step 0, quantised to the drum clock — LEGATO: the note that is sounding is
            // kept and step 0 takes it over like a TIE boundary, so the bass does not dip while it
            // falls back in step with the drums (maintainer 2026-10-11). A preset load (the other
            // caller) has no voice sounding, so the takeover finds nothing and the entry is a plain
            // note-on, as before.
            seq.restartLegato();
            if (! hosted && perc.enabled)
                seq.setStartDelay(perc.samplesToPatternStart());
            else if (! hosted)   // no drums: on the other running figure's grid, as laneInput's entry (review)
                for (const auto& other : lanes)
                    if (&other != &lane && other.seq.enabled && other.seq.playingStep() >= 0)
                    {
                        seq.setStartDelay(other.seq.samplesToNextStep());
                        break;
                    }
        }
        // 18.6: in a DAW the figure's step is the host's bar position, whatever key started it and
        // whenever - so it lines up with a PERC on another track, and with the DAW's grid. Only
        // while the host PLAYS: a stopped host's position would pull a free-running clock back to
        // the same step every block. While it stands, the figure runs only under a key that is
        // actually held (sound design with the transport off), on the free clock.
#if JASS_HOSTSYNC_DIAG
        const int diagPreIdx = seq.currentStep(), diagPreCnt = seq.clockSampleCounter();
#endif
        if (hosted && hostPlaying && hostPpq.hasValue() && playRoot >= 0 && SyncDivision::isSynced(sdiv))
        {
            const double anchor = lane.anchorPpq.load();   // step 0 = the note's entry
            seq.syncToHost((*hostPpq - (anchor >= 0.0 ? anchor : 0.0)) / SyncDivision::beatsPerCycle(sdiv));
        }
#if JASS_HOSTSYNC_DIAG
        if (lane.index == 0)   // the diagnostic records follow layer A's figure, as before 21.8
        {
            diagSeqPre[0] = diagPreIdx; diagSeqPre[1] = diagPreCnt;
            diagSeqPost[0] = seq.currentStep(); diagSeqPost[1] = seq.clockSampleCounter(); diagSeqPost[2] = seq.clockStartDelay();
        }
#endif
        const bool seqRuns = hostRunning ? (playRoot >= 0) : (lane.blockRoot >= 0 && playRoot >= 0);
        seq.processBlock(numSamples, midi, lane.channel, seqRuns);   // the lane's own channel

        // 15.7 TIE/SLIDE: a takeover boundary retunes the sounding voice instead of retriggering
        // it — MIDI cannot say that, so the sequencer recorded it and the voice of this lane's
        // layer is moved here (SynthVoice::slideTo: envelope untouched). Block-granular start
        // (≤ one buffer early against a ≥ tens-of-ms step — inaudible). The chain's note-on is at
        // least one full step old, so its voice always exists by now.
        for (int e = 0; e < seq.numLegatoEvents(); ++e)
        {
            const auto& ev = seq.legatoEvent(e);
            engine.slideVoice(ev.note, (double) ev.semitones, ev.slide ? StepSequencer::kSlideSeconds : 0.0);
        }
    }
    else if (seq.enabled)
    {
        seq.enabled = false;       // just switched off => release its note
        seq.releaseAll(midi, lane.channel);
        seq.reset();
        if (const int r = lane.latchedRoot.load(); r >= 0)
            lane.resumeRoot.store(r);    // 22.6: a transport Play after switching on goes back to it
        lane.latchedRoot.store(-1);      // the switch is the transport: off forgets the root
        lane.seqKeyWasHeld = false;
        lane.requantize.store(false);    // a stray flag must not fire on a later re-enable
    }

    // 22.24: the sustain pedal's replace rule, per keyboard and lane - the first new key of a
    // keyboard on this lane while none of its keys here was down replaces its pedalled keys here
    // (with SPLIT a right-hand key leaves the left side's chord; another keyboard's key joins).
    {
        std::uint32_t down = 0;
        for (int ch = kFirstCarrierChannel; ch < kFirstCarrierChannel + kMaxDevices; ++ch)
            if (keys.isLiveChannel (ch))
                for (int n = 0; n < 128; ++n)
                    if (keyboardState.isNoteOn (ch, n) && keys.reaches (lane.index, ch, n)) { down |= 1u << ch; break; }
        const std::uint32_t fresh = down & ~lane.pedalKeysLast;
        lane.pedalKeysLast = down;
        if (fresh != 0)
            for (int ch = kFirstCarrierChannel; ch < kFirstCarrierChannel + kMaxDevices; ++ch)
                if ((fresh >> ch) & 1u)
                    for (int n = 0; n < 128; ++n)
                        if (isPedalled (ch, n) && keys.reaches (lane.index, ch, n))
                            clearPedalled (ch, n);
    }
    auto& arp = lane.arp;
    if (lane.blockArp)
    {
        arp.enabled = true;
        // 21.9: SYNC = the step as a note value against the resolved tempo (host BPM when hosted,
        // else MASTER), the same clock as STEP SEQ and PERC; Free = RATE in steps/s.
        const int adiv = (int) lane.arpSync->load();
        arp.rateHz  = SyncDivision::isSynced(adiv) ? 1.0 / juce::jmax(1.0e-3, SyncDivision::delaySeconds(syncBpm, adiv))
                                                   : (double) lane.arpRate->load();
        arp.mode    = (Arpeggiator::Mode)(int) lane.arpMode->load();
        arp.octaves = (int) lane.arpOctaves->load();
        arp.gate    = lane.arpGate->load();
        // Held chord = the live notes currently down that reach this layer (keyboardState was just
        // updated): channel 1's and, 22.20, every keyboard's that plays this layer. The drone lives
        // on channel 16, so it's excluded. 22.24: a keyboard's keys its sustain pedal holds count
        // as down - the arpeggio goes on until the lift.
        lane.arpHeld.clear();
        for (int n = 0; n < 128; ++n)
            for (int ch = 1; ch < kFirstCarrierChannel + kMaxDevices; ++ch)
                if (keys.isLiveChannel (ch) && (keyboardState.isNoteOn (ch, n) || isPedalled (ch, n)) && keys.reaches (lane.index, ch, n))
                {
                    lane.arpHeld.push_back(n);
                    break;
                }
        arp.setHeldNotes(lane.arpHeld);
        arp.processBlock(numSamples, midi, lane.channel);
    }
    else if (arp.enabled)
    {
        arp.enabled = false;           // just switched off → release its note
        arp.releaseAll(midi, lane.channel);
        arp.reset();
    }
}

void SynthyProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    std::unique_ptr<juce::XmlElement> xml(state.createXml());
    patterns.perc.writeXml(*xml);   // AD-14: the patterns ride along as ONE element each, not thousands of PARAMs
    for (size_t i = 0; i < patterns.steps.size(); ++i)   // 21.8: one figure per layer; A keeps the old tag
        patterns.steps[i].writeXml(*xml, StepPattern::xmlTagFor((int) i));
    // The sample-set NAMES beside the indices, for the same reason a preset carries them
    // (PresetIO::toVar): a DAW project must find its drum kit again whatever the store's order
    // is when the project opens (maintainer 2026-10-19, Bitwig: PERC came in late / not at all).
    xml->setAttribute("SamplerSetFile", PresetIO::currentSetName(apvts, Parameters::ID::samplerSet));
    xml->setAttribute("PercKitFile",    PresetIO::currentSetName(apvts, Parameters::ID::percKit));
    // AD-16: layer B's SAMPLER set, by name for the same reason. Written only when it names one.
    {
        const juce::String bSet (juce::String (Modules::kLayerBPrefix) + Parameters::ID::samplerSet);
        if (const auto n = PresetIO::currentSetName(apvts, bSet.toRawUTF8()); n.isNotEmpty())
            xml->setAttribute("BSamplerSetFile", n);
    }
    // 21.19: VOCODER's word per layer, by name for the same reason. Written only when it names one.
    if (const auto n = PresetIO::currentSetName(apvts, PresetIO::vocoderSetId (false).toRawUTF8()); n.isNotEmpty())
        xml->setAttribute("VocoderSetFile", n);
    if (const auto n = PresetIO::currentSetName(apvts, PresetIO::vocoderSetId (true).toRawUTF8()); n.isNotEmpty())
        xml->setAttribute("BVocoderSetFile", n);
    // 21.20: the colour FREEZE holds, per layer, written while FREEZE is lit: the band count, then the levels.
    for (const bool layerB : { false, true })
    {
        const auto* lit = apvts.getRawParameterValue ((layerB ? juce::String (Modules::kLayerBPrefix) : juce::String()) + Parameters::ID::vocoderFreeze);
        if (lit == nullptr || lit->load() <= 0.5f) continue;
        float levels[Vocoder::kMaxBands] {};
        const int bands = Vocoder::kBandChoices[(layerB ? engineB : engineA).vocoderHeld (levels)];
        juce::StringArray text { juce::String (bands) };
        for (int k = 0; k < bands; ++k) text.add (juce::String (levels[k], 9));
        xml->setAttribute (layerB ? "BVocoderHeld" : "VocoderHeld", text.joinIntoString (" "));
    }
    // The figure's latched root (15.5 for presets): a sequencer track comes back running on the
    // note it was running on, exactly as a preset does - without it a reopened project waited for
    // a note-on that Bitwig does not send for a note the playhead starts inside of.
    // One per layer since 21.8: "SeqLatchRoot" (A, the old name) and "SeqLatchRootB".
    for (const auto& l : lanes)
        xml->setAttribute(l.index == 0 ? juce::String("SeqLatchRoot") : "SeqLatchRoot" + juce::String::charToString((juce::juce_wchar) ('A' + l.index)),
                          l.latchedRoot.load());
    copyXmlToBinary(*xml, destData);
}

namespace
{
    // v4→v5 DAW-state migration: a host project saved before the MOD MATRIX DEST split still stores
    // <PARAM id="modSlotNTarget" value="<LFOTarget index>">. Translate each present slot into the new
    // modSlotNModule + modSlotNParam params so an old session keeps its routing (global
    // Pitch/Amp/Detune → "Alle OSC"). APVTS stores DENORMALISED values in the tree, so the legacy
    // "value" attribute is the LFOTarget index directly. Idempotent: skips an already-migrated slot.
    void migrateLegacyMatrixXml (juce::XmlElement& state)
    {
        using namespace Parameters;
        for (int n = 1; n <= ModMatrixConfig::kNumSlots; ++n)
        {
            auto* tgt = state.getChildByAttribute ("id", ID::modSlotTargetLegacy (n));
            if (tgt == nullptr) continue;                                          // not an old project
            if (state.getChildByAttribute ("id", ID::modSlotModule (n)) != nullptr) continue;   // done
            const int  legacy = (int) tgt->getDoubleAttribute ("value");          // LFOTarget index
            const auto mp = ModDest::fromLegacyTarget (legacy);
            auto* mEl = state.createNewChildElement ("PARAM");
            mEl->setAttribute ("id", ID::modSlotModule (n)); mEl->setAttribute ("value", (double) mp.module);
            auto* pEl = state.createNewChildElement ("PARAM");
            pEl->setAttribute ("id", ID::modSlotParam  (n)); pEl->setAttribute ("value", (double) mp.param);
        }
    }

    // 18.4→18.5 DAW-state migration (AD-14): a host project saved while the PERC grid cells were
    // parameters carries them as <PARAM id="percStep<lane>_<step>" value="0|1">. Fold every one
    // into the PatternStore and drop the element, so the tree handed to replaceState holds
    // parameters that still exist. Gated on their presence — a state saved by this build has
    // none (it carries a <PercPattern> element instead, read after this) — and idempotent.
    // Returns true when anything was folded, so the caller knows the grid is already set.
    // (The STEP SEQ twin below does the same for seqPitch<n> / seqStep<n> / seqAcc<n> / seqSGate<n>.)
    bool migrateLegacyPercXml (juce::XmlElement& state, PercPattern& grid)
    {
        bool found = false;
        for (auto* el = state.getFirstChildElement(); el != nullptr;)
        {
            auto* next = el->getNextElement();
            if (el->hasTagName ("PARAM"))
            {
                const juce::String id = el->getStringAttribute ("id");
                if (id.startsWith (Parameters::ID::percStepLegacyPrefix))
                {
                    const int us = id.indexOfChar ('_');
                    if (us > 0)
                    {
                        if (! found) { grid.clear(); found = true; }   // the old state is complete
                        const int lane = id.substring ((int) std::strlen (Parameters::ID::percStepLegacyPrefix), us).getIntValue();
                        const int step = id.substring (us + 1).getIntValue();
                        grid.set (lane - 1, step - 1, el->getDoubleAttribute ("value") > 0.5);
                    }
                    state.removeChildElement (el, true);
                }
            }
            el = next;
        }
        return found;
    }

    bool migrateLegacyStepXml (juce::XmlElement& state, StepPattern& fig)
    {
        using namespace Parameters;
        bool found = false;
        auto numberAfter = [] (const juce::String& id, const char* prefix) -> int
        {
            if (! id.startsWith (prefix)) return -1;
            const juce::String tail = id.substring ((int) std::strlen (prefix));
            return tail.isNotEmpty() && tail.containsOnly ("0123456789") ? tail.getIntValue() : -1;
        };
        for (auto* el = state.getFirstChildElement(); el != nullptr;)
        {
            auto* next = el->getNextElement();
            if (el->hasTagName ("PARAM"))
            {
                const juce::String id = el->getStringAttribute ("id");
                const double value = el->getDoubleAttribute ("value");
                int n = -1;
                enum { None, Pitch, On, Acc, Gate } kind = None;
                if      ((n = numberAfter (id, ID::seqSGateLegacyPrefix)) > 0) kind = Gate;    // before seqStep: "seqS…" vs "seqStep"
                else if ((n = numberAfter (id, ID::seqPitchLegacyPrefix)) > 0) kind = Pitch;
                else if ((n = numberAfter (id, ID::seqStepLegacyPrefix))  > 0) kind = On;
                else if ((n = numberAfter (id, ID::seqAccLegacyPrefix))   > 0) kind = Acc;
                if (kind != None)
                {
                    if (! found) { fig.clear(); found = true; }   // the old state is complete
                    switch (kind)
                    {
                        case Pitch: fig.setPitch  (n - 1, (int) value);  break;
                        case On:    fig.setOn     (n - 1, value > 0.5);  break;
                        case Acc:   fig.setAccent (n - 1, value > 0.5);  break;
                        case Gate:  fig.setGate   (n - 1, (int) value);  break;
                        default: break;
                    }
                    state.removeChildElement (el, true);
                }
            }
            el = next;
        }
        return found;
    }
}

void SynthyProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    percRecording.store(false);   // 22.10: a take must not overdub into the restored pattern
    std::unique_ptr<juce::XmlElement> xml(getXmlFromBinary(data, sizeInBytes));
    if (xml && xml->hasTagName(apvts.state.getType()))
    {
        migrateLegacyMatrixXml(*xml);   // v4→v5: SlotNTarget → SlotNModule + SlotNParam
        // 21.18: CHORUS TYPE defaults to the Ensemble; a project saved before the parameter existed
        // played the Chorus and keeps it.
        for (const juce::String id : { juce::String (Parameters::ID::chorusType), juce::String (Modules::kLayerBPrefix) + Parameters::ID::chorusType })
            if (xml->getChildByAttribute ("id", id) == nullptr)
            {
                auto* el = xml->createNewChildElement ("PARAM");
                el->setAttribute ("id", id); el->setAttribute ("value", 0.0);
            }
        // AD-14: the patterns. A pre-18.5 project carries them as parameters (folded in here), a
        // current one as <PercPattern> / <StepPattern> elements; a state with neither is an empty
        // pattern — a DAW state is a complete snapshot, exactly like a preset.
        const bool foldedPerc = migrateLegacyPercXml(*xml, patterns.perc);
        if (! patterns.perc.readXml(*xml) && ! foldedPerc)
            patterns.perc.clear();
        const bool foldedStep = migrateLegacyStepXml(*xml, patterns.steps[0]);
        if (! patterns.steps[0].readXml(*xml) && ! foldedStep)
            patterns.steps[0].clear();
        for (size_t i = 1; i < patterns.steps.size(); ++i)   // 21.8: B's figure (absent before = empty)
            if (! patterns.steps[i].readXml(*xml, StepPattern::xmlTagFor((int) i)))
                patterns.steps[i].clear();
        // The set names (written by getStateInformation since 2026-10-19; a project saved before
        // carries none and keeps the index behaviour). Taken off the tree before it becomes the
        // state, then re-resolved AFTER replaceState so the selection lands on top of the indices:
        // the store fills in the background at start-up, so the restored index alone pointed at
        // nothing — or at another kit — until the list was complete.
        const juce::String samplerName = xml->getStringAttribute("SamplerSetFile");
        const juce::String kitName     = xml->getStringAttribute("PercKitFile");
        const juce::String bSamplerName = xml->getStringAttribute("BSamplerSetFile");   // AD-16
        const juce::String wordName  = xml->getStringAttribute("VocoderSetFile");       // 21.19
        const juce::String bWordName = xml->getStringAttribute("BVocoderSetFile");
        const juce::String heldText[2] = { xml->getStringAttribute("VocoderHeld"), xml->getStringAttribute("BVocoderHeld") };   // 21.20
        xml->removeAttribute("VocoderHeld");
        xml->removeAttribute("BVocoderHeld");
        int laneLatch[kNumLanes];   // absent (older project) = -1 = none; one per layer since 21.8
        for (int i = 0; i < kNumLanes; ++i)
        {
            const juce::String attr = i == 0 ? juce::String("SeqLatchRoot") : "SeqLatchRoot" + juce::String::charToString((juce::juce_wchar) ('A' + i));
            laneLatch[i] = xml->getIntAttribute(attr, -1);
            xml->removeAttribute(attr);
        }
        xml->removeAttribute("SamplerSetFile");
        xml->removeAttribute("PercKitFile");
        xml->removeAttribute("BSamplerSetFile");
        xml->removeAttribute("VocoderSetFile");
        xml->removeAttribute("BVocoderSetFile");
        for (int i = 0; i < kNumLanes; ++i)
        {
            lanes[(size_t) i].latchedRoot.store(laneLatch[i] >= 0 ? juce::jlimit(0, 127, laneLatch[i]) : -1);
            lanes[(size_t) i].resumeRoot.store(lanes[(size_t) i].latchedRoot.load());   // 22.6: not the previous session's
        }
#if JASS_HOSTSYNC_DIAG
        diagNote ("setStateInformation");
#endif
        {
            // JUCE restores parameters in id order (alphabetical), so B's "b..." ids land before most
            // of A's - mirroring A's restored values onto B would shift B off its saved state (review).
            const juce::ScopedValueSetter<bool> noLink (linkSuspended, true);
            apvts.replaceState(juce::ValueTree::fromXml(*xml));
        }
        requestGlobalLfoRearm();        // 20.1: a restored project starts its global One-Shots afresh —
                                        // AFTER the replace, or a block in between spends it on the old state
        PresetIO::resolveSetByName(apvts, samplerName, Parameters::ID::samplerSet, PresetIO::hooks(apvts).pendingSamplerSetName, 0);
        PresetIO::resolveSetByName(apvts, kitName,     Parameters::ID::percKit,    PresetIO::hooks(apvts).pendingPercKitName,    1);
        {
            const juce::String bSet (juce::String (Modules::kLayerBPrefix) + Parameters::ID::samplerSet);
            PresetIO::resolveSetByName(apvts, bSamplerName, bSet.toRawUTF8(), PresetIO::hooks(apvts).pendingBSamplerSetName, 0);
        }
        for (int layer = 0; layer < 2; ++layer)
        {   // 21.20: FREEZE's colour, after the parameters (the audio thread adopts it with its next block)
            const auto parts = juce::StringArray::fromTokens (heldText[layer], " ", "");
            float levels[Vocoder::kMaxBands] {};
            int bands = -1;
            if (parts.size() > 1)
            {
                bands = parts[0].getIntValue();
                for (int k = 0; k < Vocoder::kMaxBands && k + 1 < parts.size(); ++k)
                    levels[k] = juce::jlimit (0.0f, 64.0f, parts[k + 1].getFloatValue());
            }
            if (PresetIO::hooks(apvts).vocoderHeldLoaded) PresetIO::hooks(apvts).vocoderHeldLoaded (layer == 1, levels, bands);
        }
        PresetIO::resolveWordByName(apvts, wordName, {});                       // 21.19: none named = none waited for
        PresetIO::resolveWordByName(apvts, bWordName, Modules::kLayerBPrefix);
        // An editor that already exists was built against the state this one replaces — tell it
        // to apply the restored rack layout (see onStateReloaded, case 2). Posted, because a host
        // may hand the state over off the message thread.
        juce::WeakReference<SynthyProcessor> weak(this);
        juce::MessageManager::callAsync([weak]
        {
            if (auto* p = weak.get(); p != nullptr && p->onStateReloaded)
                p->onStateReloaded(false);
        });
        // The just-restored state IS the clean baseline: snapshot it so a freshly loaded host
        // project does not spuriously report "modified" (isPresetModified compares to this).
        markPresetClean();
    }
}

juce::AudioProcessorEditor* SynthyProcessor::createEditor()
{
#if JASS_HOSTSYNC_DIAG
    diagNote ("createEditor");
#endif
    return new SynthyEditor(*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new SynthyProcessor();
}

// AD-16 (Story 21.5): the layer the rack edits — the drone, PLUCK and the rings follow it.
PatchEngine& SynthyProcessor::focusedEngine() noexcept
{
    return isFocusB() ? engineB : engineA;   // A+B (linked editing) shows and plays A
}

// Level × balance of one layer (AD-16 D2). Balance, not pan: a layer is already stereo, so the
// centre leaves both channels at unity and a side only turns the OTHER channel down. Ramped from
// the previous block. Layer A at its defaults (level 1, centre) is skipped entirely — the
// pre-AD-16 signal, bit for bit.
void SynthyProcessor::applyLayerGain (int layer, juce::AudioBuffer<float>& b, int numSamples)
{
    using namespace Parameters;
    const float level = *apvts.getRawParameterValue(layer == 0 ? ID::layerALevel : ID::layerBLevel);
    const float pan   = *apvts.getRawParameterValue(layer == 0 ? ID::layerAPan   : ID::layerBPan);
    const float g[2]  = { level * (pan > 0.0f ? 1.0f - pan : 1.0f),     // left: down when panned right
                          level * (pan < 0.0f ? 1.0f + pan : 1.0f) };   // right: down when panned left
    auto& prev = layerGainPrev[layer];
    if (g[0] == 1.0f && g[1] == 1.0f && prev[0] == 1.0f && prev[1] == 1.0f)
        return;
    for (int c = 0; c < b.getNumChannels(); ++c)
    {
        const int k = juce::jmin(c, 1);
        b.applyGainRamp(c, 0, numSamples, prev[k], g[k]);
    }
    prev[0] = g[0];
    prev[1] = g[1];
}

// Every parameter the processor listens to (constructor adds, destructor removes the same list):
// layer A's patch parameters (linked editing, and A's couplings among them), layer B's coupling
// params (MIX SRC / CROSS MOD / OSC on / matrix SRC + MOD), and what decides which layers sound
// (MODE, selection, the ARP / STEP SEQ TARGET).
juce::StringArray SynthyProcessor::listenedParamIds() const
{
    using namespace Parameters;
    juce::StringArray ids (Modules::layeredParamIds());
    const juce::String bp (Modules::kLayerBPrefix);
    for (const juce::String id : { juce::String(ID::mixSrcA), juce::String(ID::mixSrcB), juce::String(ID::mixModeOn),
                                   ID::oscOn(1), ID::oscOn(2), ID::oscOn(3), juce::String(ID::wavetableOn) })   // 21.14: WAVETABLE as SRC
        ids.add(bp + id);
    for (int n = 1; n <= ModMatrixConfig::kNumSlots; ++n)
    {
        ids.add(bp + ID::modSlotSource(n));
        ids.add(bp + ID::modSlotModule(n));
    }
    ids.add(bp + ID::modMatrixOn);   // a matrix that is off claims nothing
    ids.add(ID::layerMode);    // which layers play (Split: both) …
    ids.add(ID::layerFocus);   // … and outside a Split the selection
    ids.add(bp + ID::seqOn);   // 21.8: B's own STEP SEQ / ARP — exclusion, and B sounds (matrix claims)
    ids.add(bp + ID::arpOn);
    return ids;
}

// Linked editing (21.6): A's parameter `idA` moved by `deltaRaw` (in its own units); B follows.
// Knobs move by the same distance on the knob's travel, clamped — B keeps its offset; switches,
// choices and content selectors take A's value. Message thread only (parameterChanged checks).
bool SynthyProcessor::growSeqLength (int lane)
{
    const juce::String id = (lane == 1 ? juce::String (Modules::kLayerBPrefix) : juce::String()) + Parameters::ID::seqLength;
    auto* param = apvts.getParameter (id);
    const auto* raw = apvts.getRawParameterValue (id);
    if (param == nullptr || raw == nullptr)
        return false;
    const int len = (int) raw->load();
    if (len >= StepSequencer::kMaxSteps)
        return false;
    // Writing one figure is not an edit of both layers: in the A+B view B's LEN stays (15.11).
    const juce::ScopedValueSetter<bool> noLink (linkSuspended, true);
    param->beginChangeGesture();   // a one-shot edit a DAW can record
    param->setValueNotifyingHost (param->convertTo0to1 ((float) (len + 1)));
    param->endChangeGesture();
    return (int) raw->load() == len + 1;
}

void SynthyProcessor::mirrorToLayerB (const juce::String& idA, float deltaRaw)
{
    auto* a = apvts.getParameter(idA);
    auto* b = apvts.getParameter(juce::String(Modules::kLayerBPrefix) + idA);
    if (a == nullptr || b == nullptr)
        return;
    // A content selector (which sample set, which wavetable bank) is a choice in a number's clothes:
    // B takes the same pick, not "two sets further" (review 2026-11-18).
    const bool selector = idA == Parameters::ID::samplerSet || idA == Parameters::ID::wavetableBank
                       || idA == Parameters::ID::vocoderSet;   // 21.19
    const bool continuous = ! selector
                         && (dynamic_cast<juce::AudioParameterFloat*>(a) != nullptr
                             || dynamic_cast<juce::AudioParameterInt*>(a) != nullptr);
    if (continuous)
    {
        // The same distance on the KNOB's travel (maintainer 2026-11-18): an octave on A's cutoff
        // is about an octave on B's too, not the same number of Hz (skewed ranges).
        const float nowA01    = a->getValue();
        const float beforeA01 = a->convertTo0to1(a->convertFrom0to1(nowA01) - deltaRaw);
        b->setValueNotifyingHost(juce::jlimit(0.0f, 1.0f, b->getValue() + (nowA01 - beforeA01)));
    }
    else
        b->setValueNotifyingHost(a->getValue());
}

//==================================================================================================
// Story 22.1 / 22.5 — controller profiles (see ControllerProfiles.h and ARCHITECTURE.md, "Controller input").

// Audio thread: the latest value per (channel, CC) and a dirty bit. Raw bytes, no MidiMessage, no
// allocation. Channels 12..16 are JASS's own (drone, previews, pattern channels) and are skipped.
// 22.5: Shift is tracked here, in buffer order, so every value lands in the slot of the Shift state
// it was sent under; the program-change SysEx releases Shift; a relative delta is summed per CC.
// 22.20: one device's messages into that device's arrays - its Shift, its positions.
void SynthyProcessor::captureControllers (const juce::MidiBuffer& midi, int slot) noexcept
{
    if (! juce::isPositiveAndBelow (slot, kMaxDevices))
        return;
    auto& dc = devCap[(size_t) slot];
    const bool painter = slot == padLedSlotRT.load();   // the device whose lights / display JASS paints
    const bool mpkDisplay = dc.mpkDisplay.load();       // 22.22: its profile has the MPK's display
    // 22.6: one clock reading per block; a tap's time is that plus its offset in the block.
    double blockStartMs = -1.0;
    const double msPerSample = 1000.0 / juce::jmax (1.0, getSampleRate());
    for (const auto meta : midi)
    {
        // Before the CC filter: the device changed its program, a held Shift's release is lost.
        if (ControllerProfiles::isProgramChangeSysEx (meta.data, meta.numBytes))
        {
            dc.shiftHeld.store (false);
            dc.forgetPositions.store (true);  // 22.8: the other program's CCs may stand elsewhere now
            if (painter)
            {
                padLedRepaint.store (true);   // 22.7: the device painted its own pad colours
                // 22.13: the report names the program - in ARTURIA nothing may follow it (a reconnect
                // and the display would make ARTURIA look like DAW until the next mode query).
                if (const int m = ControllerProfiles::programReportMode (meta.data, meta.numBytes); m >= 0)
                    padLedMode.store (m);
            }
            continue;
        }
        if (const int mode = ControllerProfiles::minilab3ModeReply (meta.data, meta.numBytes); mode >= 0)
        {
            if (painter)
                padLedMode.store (mode);      // 22.7: the answer to paintPadLeds' mode query
            continue;
        }
        // 22.22: the MPK's mode reports and screen queries, on every slot whose profile has its display.
        if (mpkDisplay)
            if (ControllerProfiles::MpkReport report; ControllerProfiles::mpkReport (meta.data, meta.numBytes, report))
            {
                if (report.mode >= 0 && dc.mpkMode.exchange (report.mode) != report.mode)
                    dc.mpkResend.store (true);   // the mode really changed: the screen again
                if (report.resend)
                    dc.mpkResend.store (true);
                if (report.query)
                    dc.mpkQuery.store (true);
                continue;
            }
        if (meta.numBytes < 3 || (meta.data[0] & 0xF0) != 0xB0)
            continue;
        const int ch = meta.data[0] & 0x0F;   // 0-based: 0..10 = channels 1..11
        if (ch >= kCcChannels)
            continue;
        const int cc = meta.data[1] & 0x7F;
        const int value = meta.data[2] & 0x7F;
        // A device may send its Shift on a different CC per program (the MiniLab 3: CC 27 in the
        // DAW program, CC 9 in the ARTURIA one) — any of them is the one Shift.
        for (const auto& published : dc.shiftCc)
            if (const int shift = published.load(); shift >= 0 && (shift & 0x7F) == cc
                                                    && ((shift >> 8) == 0 || (shift >> 8) == ch + 1))
                dc.shiftHeld.store (ControllerProfiles::toggleOn (value));
        const size_t held = shiftHeldFor (slot) ? 1 : 0;   // 22.21: a peer input's Shift counts too
        const size_t at = (size_t) (ch * 128 + cc);
        dc.ccValue[at].store ((std::uint8_t) value);
        dc.ccSlotValue[held * kCcSlots + at].store ((std::uint8_t) value);
        dc.ccRelative[at].fetch_add (ControllerProfiles::relativeStep (value));
        dc.ccTwos[held * kCcSlots + at].fetch_add (ControllerProfiles::twosDelta (value));   // 22.22
        if (ControllerProfiles::toggleOn (value))
        {
            dc.ccPresses[at].fetch_add (1);
            // 22.6: an "@tap" press is stamped here — the poll's own clock would be up to a tick late.
            for (const auto& published : dc.tapCc)
                if (const int tap = published.load(); tap >= 0 && (tap & 0x7F) == cc
                                                      && ((tap >> 8) == 0 || (tap >> 8) == ch + 1))
                {
                    if (blockStartMs < 0.0)
                        blockStartMs = juce::Time::getMillisecondCounterHiRes();
                    const auto w = tapWritten.load();
                    tapTimes[w % kTapRing].store (blockStartMs + meta.samplePosition * msPerSample);
                    tapWritten.store (w + 1);
                    break;
                }
        }
        dc.ccDirty[held * kCcWords + (size_t) (ch * 2 + (cc >> 6))].fetch_or (std::uint64_t (1) << (cc & 63));
    }
}

// Story 22.3 / 22.20 — one input's pads into PERC (audio thread). Notes (on, off, poly pressure) and
// channel pressure on its drum channel leave `midi`; kind 0 is the no-device path, 1 + slot a device.
void SynthyProcessor::takePads (juce::MidiBuffer& midi, int kind) noexcept
{
    auto& in = devicePads[(size_t) kind];
    const int dch = in.drumChannel.load();
    if (dch < 1 || dch > 16)
        return;
    const bool byNote = in.byNote.load();
    const bool oneBank = in.oneBank.load();
    // Channel pressure (0xD0, two bytes) on the drum channel is swallowed too: it rolls nothing.
    auto isPad = [dch] (const juce::MidiMessageMetadata& meta)
    {
        if (meta.numBytes < 2 || (meta.data[0] & 0x0F) != dch - 1) return false;
        const int status = meta.data[0] & 0xF0;
        return status == 0xD0 || (meta.numBytes >= 3 && (status == 0x80 || status == 0x90 || status == 0xA0));
    };
    bool anyPad = false;
    for (const auto meta : midi)
        if (isPad (meta)) { anyPad = true; break; }
    if (! anyPad)
        return;
    // 22.22: this input's pads are copies (the MPK's DAW Port repeats its MIDI Port's pads in DAW
    // mode): swallowed, while the input holding the profile's "padPort" is there.
    const bool dropped = kind >= 1 && devCap[(size_t) (kind - 1)].padsDropped.load();
    auto& kept = arpKeptScratch;   // cleared again before the chord filter uses it
    kept.clear();
    for (const auto meta : midi)
    {
        if (! isPad (meta))
        {
            kept.addEvent (meta.data, meta.numBytes, meta.samplePosition);
            continue;
        }
        if (dropped || (meta.data[0] & 0xF0) == 0xD0)
            continue;   // a copy, or channel pressure: swallowed
        const int status = meta.data[0] & 0xF0;
        const int value = meta.data[2] & 0x7F;
        const int noteNo = meta.data[1] & 0x7F;
        // 22.7: a function pad never reaches PERC - its note-on is a press for the poll,
        // its pressure and release are swallowed.
        if (const int target = in.fnPadOfNote[(size_t) noteNo].load(); target >= 0)
        {
            if (status == 0x90 && value > 0)
                fnPadHits[(size_t) target].fetch_add (1);
            continue;
        }
        int lane = -1;
        if (! byNote)
            lane = ControllerProfiles::padLane (noteNo, oneBank);
        else if (status == 0x90 && value > 0)   // the lane is picked at the hit, kept until release
            in.noteLane[(size_t) noteNo] = (int8_t) (lane = (oneBank && noteNo >= ControllerProfiles::kLedPadFirstNote)
                ? -1   // 22.7: with function pads, bank B and above never drum
                : ControllerProfiles::padLaneByNote (noteNo, PercSequencer::kLanes,
                    [this] (int l) { return (int) *apvts.getRawParameterValue (Parameters::ID::percNote (l + 1)); }));
        else
        {
            lane = in.noteLane[(size_t) noteNo];
            if (status != 0xA0)
                in.noteLane[(size_t) noteNo] = -1;   // released
        }
        if (lane < 0)
            continue;   // swallowed: a drum-channel note outside the pads plays nothing
        using PE = PercSequencer::PadEvent;
        auto& holds = in.holds[(size_t) lane];
        if (status == 0x90 && value > 0)
        {
            perc.addPadEvent (meta.samplePosition, PE::Hit, lane, value, kind);
            if (holds < 255) ++holds;   // 22.20: this input holds the lane (its release, or its going, lets go)
            if (*apvts.getRawParameterValue (Parameters::ID::percOn) > 0.5f)
                padLaneShown.store (lane);   // the poll selects it (LANE); PERC off: LANE stays
        }
        else if (status == 0xA0)
            perc.addPadEvent (meta.samplePosition, PE::Pressure, lane, value, kind);
        else
        {
            perc.addPadEvent (meta.samplePosition, PE::Release, lane, 0, kind);
            if (holds > 0) --holds;
        }
    }
    midi.swapWith (kept);
}

// The pads an input still holds let go (audio thread): a device went or its pad config changed. The
// rolls of the other inputs go on (PercSequencer counts a lane's holders).
void SynthyProcessor::releaseInputPads (int kind) noexcept
{
    auto& in = devicePads[(size_t) kind];
    for (int lane = 0; lane < (int) in.holds.size(); ++lane)
    {
        for (int i = 0; i < in.holds[(size_t) lane]; ++i)
            perc.addPadEvent (0, PercSequencer::PadEvent::Release, lane, 0, kind);
        in.holds[(size_t) lane] = 0;
    }
    in.noteLane.fill (-1);
}

namespace
{
    // The MIDI inputs switched on in the standalone's audio/MIDI settings (each name once: two
    // inputs of one name share a keyboard row). Empty elsewhere.
    juce::StringArray enabledMidiInputNames()
    {
        juce::StringArray names;
       #if JucePlugin_Build_Standalone
        if (auto* holder = juce::StandalonePluginHolder::getInstance())
            for (const auto& d : juce::MidiInput::getAvailableDevices())
                if (holder->deviceManager.isMidiInputDeviceEnabled (d.identifier))
                    names.addIfNotAlreadyThere (d.name);
       #endif
        return names;
    }
}

//==================================================================================================
// Story 22.20 — keyboards by device (standalone; the selftest's seams elsewhere).

// The MIDI thread: a device's message into its slot's collector. The name compares under a spin
// lock the message thread holds only while it rewrites the table - no allocation here.
void SynthyProcessor::handleIncomingMidiMessage (juce::MidiInput* source, const juce::MidiMessage& message)
{
    if (source == nullptr || ! collectorsReady.load())
        return;
    const auto name = source->getName();
    int slot = -1;
    bool overflow = false;
    {
        const juce::SpinLock::ScopedLockType sl (slotNameLock);
        for (int s = 0; s < kMaxDevices && slot < 0; ++s)
            if (slotNameRT[(size_t) s].isNotEmpty() && slotNameRT[(size_t) s] == name)
                slot = s;
        if (slot < 0)
            overflow = overflowNamesRT.contains (name);
    }
    if (slot >= 0)
        slotCollector[(size_t) slot].addMessageToQueue (message);
    else if (overflow)
        overflowCollector.addMessageToQueue (message);
    // Neither: an input enabled since the last rescan - dropped until it has a slot (the device
    // manager's change message triggers that rescan).
}

// The first poll tick (and every one after, idempotent): the holder registered its player as the
// MIDI callback once at start-up (input toggles in Audio/MIDI Settings do not re-register it); it is
// taken out and ours goes in, so every message arrives with its device. resetToDefaultState makes a
// new processor, which does the same on its own first tick; our destructor removes ours.
void SynthyProcessor::swapMidiIntake()
{
   #if JucePlugin_Build_Standalone
    auto* holder = juce::StandalonePluginHolder::getInstance();
    if (intakeRegistered || holder == nullptr || holder->processor.get() != this)
        return;
    holder->deviceManager.removeMidiInputDeviceCallback ({}, &holder->player);
    holder->deviceManager.addMidiInputDeviceCallback ({}, this);
    holder->deviceManager.addChangeListener (this);
    intakeRegistered = true;
    deviceIntakeLive.store (true);
    keyboardState.allNotesOff (0);   // the swap releases every key once
    rescanControllers (false);
   #endif
}

void SynthyProcessor::rescanControllers (bool force)
{
    const auto inputs = enabledMidiInputNames();
    const auto sig = ControllerProfiles::folderSignature();
    if (! force && inputs == controllerInputs && sig == controllerFolderSig)
        return;
    const bool reload = force || sig != controllerFolderSig;
    controllerInputs = inputs;
    controllerFolderSig = sig;
    if (reload)
    {
        controllerProfiles = ControllerProfiles::loadFolder ([this] (const juce::String& id) { return apvts.getParameter (id) != nullptr; });
        ++controllerRevision;
        // The profile indices may have moved: every device resolves its row again.
        for (int s = 0; s < kMaxDevices; ++s)
            if (auto& ds = deviceSlots[(size_t) s]; ds.name.isNotEmpty() && ! ds.freeing)
            {
                const int p = resolveRowProfile (rowFor (ds.name));
                if (p != ds.profile)
                {
                    slotRelease[(size_t) s].store (true);   // another profile: its pads / keys start afresh
                    controllerInputsChanged (s);             // ...and its Shift / positions too
                }
                ds.profile = p;
                publishDevice (s);
            }
    }
    if (! devicesForTest)
        assignDeviceSlots();
    ++keyboardsRevision;
}

// Enabled inputs -> slots. A device keeps its slot while it is enabled; one that went has its keys
// released by the audio thread first (slotRelease), and its slot is reused only after that.
void SynthyProcessor::assignDeviceSlots()
{
    for (int s = 0; s < kMaxDevices; ++s)   // acknowledged: free again
        if (auto& ds = deviceSlots[(size_t) s]; ds.freeing && ! slotRelease[(size_t) s].load())
        {
            slotActive[(size_t) s].store (false);
            ds = {};
        }
    for (int s = 0; s < kMaxDevices; ++s)   // gone: release, free after the acknowledgement
        if (auto& ds = deviceSlots[(size_t) s]; ds.name.isNotEmpty() && ! ds.freeing && ! controllerInputs.contains (ds.name))
        {
            ds.freeing = true;
            slotRelease[(size_t) s].store (true);
            controllerInputsChanged (s);
        }
    juce::StringArray overflow;
    for (const auto& name : controllerInputs)
    {
        const auto& row = rowFor (name);   // a new device: its first-seen row
        bool placed = false;
        for (const auto& ds : deviceSlots)
            placed = placed || (ds.name == name && ! ds.freeing);
        if (placed)
            continue;
        int free = -1;
        for (int s = 0; s < kMaxDevices && free < 0; ++s)
            if (deviceSlots[(size_t) s].name.isEmpty() && ! deviceSlots[(size_t) s].freeing && ! slotActive[(size_t) s].load())
                free = s;
        if (free < 0)
        {
            overflow.add (name);   // beyond kMaxDevices: follows the selection, without profile
            continue;
        }
        auto& ds = deviceSlots[(size_t) free];
        ds.name = name;
        ds.layer = row.layer;
        ds.profile = resolveRowProfile (row);
        controllerInputsChanged (free);
        publishDevice (free);
        slotPin[(size_t) free].store (ds.layer);   // the pin before the slot goes active: no release, no unpinned block
        slotActive[(size_t) free].store (true);
    }
    deviceOverflowCount = overflow.size();
    {
        bool lost = false;   // an input left the overflow: the audio thread ends what it holds
        for (const auto& name : overflowNamesRT)
            lost = lost || ! overflow.contains (name);
        if (lost)
            overflowRelease.store (true);
        const juce::SpinLock::ScopedLockType sl (slotNameLock);
        for (int s = 0; s < kMaxDevices; ++s)
            slotNameRT[(size_t) s] = deviceSlots[(size_t) s].freeing ? juce::String() : deviceSlots[(size_t) s].name;
        overflowNamesRT = overflow;
    }
    publishPins();
    updatePadLedPort();
    updateMpkPort();     // 22.22
    if (! controllerProfileSelectsModules())
        clearControllerSelection();
}

// The slots' pins and anyPinnedA / B. A changed pin is preceded by its release (the audio thread
// reads the pin first): the keys played under the old pin end before the new one applies.
void SynthyProcessor::publishPins()
{
    bool a = false, b = false, ma = false, mb = false;
    for (int s = 0; s < kMaxDevices; ++s)
    {
        const auto& ds = deviceSlots[(size_t) s];
        const int pin = ds.name.isNotEmpty() ? ds.layer : kFollow;
        if (slotPin[(size_t) s].load() != pin)
        {
            if (slotActive[(size_t) s].load())
                slotRelease[(size_t) s].store (true);
            slotPin[(size_t) s].store (pin);
        }
        if (ds.name.isNotEmpty() && ! ds.freeing)
        {
            a = a || pin == kPinA;
            b = b || pin == kPinB;
            if (const auto* profile = deviceProfile (s); profile != nullptr && profile->hasModuleTargets())
            {
                ma = ma || pin == kPinA;
                mb = mb || pin == kPinB;
            }
        }
    }
    markPinA = ma;
    markPinB = mb;
    anyPinnedA.store (a);
    if (anyPinnedB.exchange (b) != b)
        matrixEnablesDirty.store (true);   // B's shared-module claims follow (updateMatrixModuleEnables)
    if (! a && ! b && ! isSplitOn() && holdSides[kHoldLeft].on.load())
    {
        holdSides[kHoldLeft].cut.store (true);   // 22.24: the left side is gone - its chord is cut
        holdSides[kHoldLeft].on.store (false);
    }
    publishShiftPeers();   // 22.21: a slot freed or taken changes who shares Shift
    noteControllerMarks(); // 22.23: a pin changed which marks are drawn and which frame a mark sits on
}

// Story 22.21: slots whose profiles name the same "device" share Shift. Every mask from scratch, so a
// freed or reused slot is never a stale peer (a MiniLab taking an MPK's old slot shifts nothing).
void SynthyProcessor::publishShiftPeers()
{
    std::array<juce::String, kMaxDevices> key;
    for (int s = 0; s < kMaxDevices; ++s)
        if (const auto& ds = deviceSlots[(size_t) s]; ds.name.isNotEmpty() && ! ds.freeing)
            if (const auto* p = deviceProfile (s))
                key[(size_t) s] = p->device;
    for (int s = 0; s < kMaxDevices; ++s)
    {
        std::uint32_t mask = 0;
        if (key[(size_t) s].isNotEmpty())
            for (int o = 0; o < kMaxDevices; ++o)
                if (o != s && key[(size_t) o] == key[(size_t) s])
                    mask |= 1u << o;
        shiftPeers[(size_t) s].store (mask);
    }
    // 22.22: a slot's drum-channel pads are copies when its name lacks its profile's "padPort" and
    // a slot of the same device holds it - then only that one plays them. Without that slot the pads
    // play as before. Names compared squashed, case ignored (as the output pick).
    auto squash = [] (const juce::String& n) { return n.removeCharacters (" ").toLowerCase(); };
    for (int s = 0; s < kMaxDevices; ++s)
    {
        bool dropped = false;
        if (const auto* p = key[(size_t) s].isNotEmpty() ? deviceProfile (s) : nullptr; p != nullptr && p->padPort.isNotEmpty())
        {
            const auto port = squash (p->padPort);
            if (! squash (deviceSlots[(size_t) s].name).contains (port))
                for (int o = 0; o < kMaxDevices && ! dropped; ++o)
                    dropped = o != s && key[(size_t) o] == key[(size_t) s] && squash (deviceSlots[(size_t) o].name).contains (port);
        }
        devCap[(size_t) s].padsDropped.store (dropped);
    }
}

const ControllerProfiles::Profile* SynthyProcessor::deviceProfile (int slot) const
{
    if (! juce::isPositiveAndBelow (slot, kMaxDevices))
        return nullptr;
    const int i = deviceSlots[(size_t) slot].profile;
    return juce::isPositiveAndBelow (i, (int) controllerProfiles.size()) ? &controllerProfiles[(size_t) i] : nullptr;
}

// A device's profile to the audio thread: its Shift and tap CCs, its pads (drum channel, map,
// function pads). No profile: no pads (its channel-10 notes are keys), no Shift.
void SynthyProcessor::publishDevice (int slot)
{
    const auto* profile = deviceProfile (slot);
    auto& dc = devCap[(size_t) slot];
    // Every "@shift" entry is the one Shift (one CC per device program); more than kShiftCcs are ignored.
    std::array<int, kShiftCcs> shifts;
    shifts.fill (-1);
    size_t n = 0;
    if (profile != nullptr)
        for (const auto& c : profile->controls)
            if (c.kind == ControllerProfiles::Kind::Shift && n < shifts.size())
                shifts[n++] = (c.channel << 8) | c.cc;
    bool changed = false;
    for (size_t i = 0; i < shifts.size(); ++i)
        changed = (dc.shiftCc[i].exchange (shifts[i]) != shifts[i]) || changed;
    if (changed)
        dc.shiftHeld.store (false);
    // 22.6: the "@tap" CCs, published the same way (capture stamps their presses).
    std::array<int, kShiftCcs> taps;
    taps.fill (-1);
    n = 0;
    if (profile != nullptr)
        for (const auto& c : profile->controls)
            if (c.kind == ControllerProfiles::Kind::Tap && n < taps.size())
                taps[n++] = (c.channel << 8) | c.cc;
    bool tapsChanged = false;
    for (size_t i = 0; i < taps.size(); ++i)
        tapsChanged = (dc.tapCc[i].exchange (taps[i]) != taps[i]) || tapsChanged;
    if (tapsChanged)
    {
        tapCount.clear();               // a count never spans two profiles
        tapRead = tapWritten.load();
    }
    // 22.3: the pads' channel; 0 = this profile has none (an AppData copy from before 22.3) or no
    // profile at all. A change under a held pad never sees its release on the old channel: this
    // device's rolls end.
    auto& in = devicePads[(size_t) slot + 1];
    if (const int dch = profile != nullptr ? profile->drumChannel : 0; in.drumChannel.exchange (dch) != dch)
        in.rollsReset.store (true);
    if (const bool byNote = profile != nullptr && profile->padByNote; in.byNote.exchange (byNote) != byNote)
        in.rollsReset.store (true);   // a release would be looked up the other way
    // 22.7: the function pads' notes; with any declared, only bank A plays PERC (bank split).
    std::array<int, 128> of;
    of.fill (-1);
    if (profile != nullptr && profile->drumChannel > 0)
        for (const auto& pad : profile->pads)
            of[(size_t) pad.note] = (int) pad.target;
    bool padsChanged = false;
    for (size_t i = 0; i < of.size(); ++i)
        padsChanged = (in.fnPadOfNote[i].exchange ((std::int8_t) of[i]) != of[i]) || padsChanged;
    const bool oneBank = profile != nullptr && profile->drumChannel > 0 && ! profile->pads.empty();
    padsChanged = (in.oneBank.exchange (oneBank) != oneBank) || padsChanged;
    if (padsChanged)
        in.rollsReset.store (true);   // a held pad's release may now be looked up elsewhere
    // 22.22: capture reads the MPK's SysEx on this slot; a profile without the display forgets its reports.
    const bool mpk = profile != nullptr && profile->mpkDisplay;
    if (dc.mpkDisplay.exchange (mpk) != mpk && ! mpk)
        dc.mpkMode.store (-1);
    publishShiftPeers();   // 22.21: its "device" may have come, gone or changed (22.22: and its pad copies)
}

// A device came, went or changed: a Shift that was held never sends its release — do not stay in
// bank mode. And nobody knows where its controls stand (22.8): the next message of each only says
// so, it moves nothing.
void SynthyProcessor::controllerInputsChanged (int slot)
{
    if (! juce::isPositiveAndBelow (slot, kMaxDevices))
        return;
    auto& dc = devCap[(size_t) slot];
    dc.shiftHeld.store (false);
    dc.touch.fill ({});
    dc.bankRef = -1;
    dc.bankTravel = 0.0f;
    for (auto& t : dc.ccTwos)   // 22.22: no old relative turn reaches a new device or profile
        t.store (0);
}

bool SynthyProcessor::controllerProfileSelectsModules() const
{
    for (int s = 0; s < kMaxDevices; ++s)
        if (! deviceSlots[(size_t) s].freeing && slotActive[(size_t) s].load())
            if (const auto* profile = deviceProfile (s); profile != nullptr && profile->hasModuleTargets())
                return true;
    return false;
}

// The profile acting for a row: none, the named one, or - "" or a name that is not (or no longer)
// in the folder - the first-seen default: the first profile whose "match" is in the device's name,
// else Generic (GM).
int SynthyProcessor::resolveRowProfile (const KeyboardRow& row) const
{
    if (row.profile == kNoProfile)
        return -1;
    for (size_t i = 0; i < controllerProfiles.size(); ++i)
        if (row.profile.isNotEmpty() && controllerProfiles[i].name == row.profile)
            return (int) i;
    return ControllerProfiles::pick (controllerProfiles, juce::StringArray (row.name), {});
}

SynthyProcessor::KeyboardRow& SynthyProcessor::rowFor (const juce::String& name)
{
    for (auto& r : keyboardRows)
        if (r.name == name)
            return r;
    KeyboardRow row;
    row.name = name;
    if (const int p = ControllerProfiles::pick (controllerProfiles, juce::StringArray (name), {}); p >= 0)
        row.profile = controllerProfiles[(size_t) p].name;   // first seen: the match, else Generic (GM)
    keyboardRows.push_back (row);
    saveKeyboardRows();
    ++keyboardsRevision;
    return keyboardRows.back();
}

void SynthyProcessor::saveKeyboardRows()
{
    if (wrapperType != wrapperType_Standalone || devicesForTest)
        return;
    PresetIO::setSetting ("Keyboards", keyboardRowsToJson (keyboardRows));
    PresetIO::removeSetting ("LayerBChannel");       // 22.19's B CH and 22.1's hand pick: gone
    PresetIO::removeSetting ("ControllerProfile");
}

std::vector<SynthyProcessor::KeyboardRow> SynthyProcessor::parseKeyboardRows (const juce::String& json, const juce::StringArray* knownProfiles)
{
    std::vector<KeyboardRow> rows;
    const auto v = juce::JSON::parse (json);
    const auto* arr = v.getArray();
    if (arr == nullptr)
        return rows;
    for (const auto& e : *arr)
    {
        auto* o = e.getDynamicObject();
        if (o == nullptr)
            continue;
        const auto& nameVar = o->getProperty ("name");
        if (! nameVar.isString() || nameVar.toString().trim().isEmpty())
            continue;   // a row without a device name says nothing
        KeyboardRow row;
        row.name = nameVar.toString();
        bool dup = false;
        for (const auto& r : rows) dup = dup || r.name == row.name;
        if (dup)
            continue;   // one row per name: the first wins
        const auto& prof = o->getProperty ("profile");
        row.profile = prof.isString() ? prof.toString() : juce::String();
        if (row.profile != kNoProfile && knownProfiles != nullptr && ! knownProfiles->contains (row.profile))
            row.profile = {};   // unknown: the first-seen default
        const auto layer = o->getProperty ("layer").toString().trim().toUpperCase();
        row.layer = layer == "A" ? kPinA : layer == "B" ? kPinB : kFollow;
        rows.push_back (row);
    }
    return rows;
}

juce::String SynthyProcessor::keyboardRowsToJson (const std::vector<KeyboardRow>& rows)
{
    juce::Array<juce::var> arr;
    for (const auto& r : rows)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("name", r.name);
        o->setProperty ("profile", r.profile);
        o->setProperty ("layer", r.layer == kPinA ? "A" : r.layer == kPinB ? "B" : "follow");
        arr.add (juce::var (o));
    }
    return juce::JSON::toString (juce::var (arr), true);
}

std::vector<SynthyProcessor::KeyboardInfo> SynthyProcessor::getKeyboards() const
{
    std::vector<KeyboardInfo> out;
    for (const auto& r : keyboardRows)
    {
        KeyboardInfo k;
        k.name = r.name;
        k.profile = r.profile;
        k.layer = r.layer;
        k.enabled = controllerInputs.contains (r.name);
        for (int s = 0; s < kMaxDevices; ++s)
            if (deviceSlots[(size_t) s].name == r.name && ! deviceSlots[(size_t) s].freeing)
                k.slot = s;
        if (const int p = resolveRowProfile (r); p >= 0)
            k.activeProfile = controllerProfiles[(size_t) p].name;
        out.push_back (k);
    }
    return out;
}

juce::var SynthyProcessor::describeDevices() const
{
    juce::Array<juce::var> arr;
    for (const auto& k : getKeyboards())
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("name", k.name);
        o->setProperty ("profile", k.activeProfile.isNotEmpty() ? k.activeProfile : juce::String (kNoProfile));
        o->setProperty ("layer", k.layer == kPinA ? "A" : k.layer == kPinB ? "B" : "follow");
        o->setProperty ("enabled", k.enabled);
        o->setProperty ("slot", k.slot);
        arr.add (juce::var (o));
    }
    if (devicesForTest)   // the selftest's seam devices have no row
        for (int s = 0; s < kMaxDevices; ++s)
            if (const auto& ds = deviceSlots[(size_t) s]; ds.name.isNotEmpty() && ! ds.freeing)
            {
                auto* o = new juce::DynamicObject();
                o->setProperty ("name", ds.name);
                const auto* p = deviceProfile (s);
                o->setProperty ("profile", p != nullptr ? p->name : juce::String (kNoProfile));
                o->setProperty ("layer", ds.layer == kPinA ? "A" : ds.layer == kPinB ? "B" : "follow");
                o->setProperty ("enabled", true);
                o->setProperty ("slot", s);
                arr.add (juce::var (o));
            }
    return juce::var (arr);
}

// The KEYS dialog changed a row (message thread): it applies at once - a device playing through a
// slot has its keys, pads and bend released first, then plays under the new profile / layer.
void SynthyProcessor::setKeyboardRow (const juce::String& name, const juce::String& profile, int layer)
{
    if (isHostedByDaw())
        return;
    auto& row = rowFor (name);
    row.profile = profile;
    row.layer = juce::jlimit ((int) kFollow, (int) kPinB, layer);
    saveKeyboardRows();
    for (int s = 0; s < kMaxDevices; ++s)
        if (auto& ds = deviceSlots[(size_t) s]; ds.name == name && ! ds.freeing)
        {
            const int p = resolveRowProfile (row);
            if (p != ds.profile || row.layer != ds.layer)
            {
                slotRelease[(size_t) s].store (true);   // before the new pin (publishPins)
                ds.profile = p;
                ds.layer = row.layer;
                controllerInputsChanged (s);
                publishDevice (s);
            }
        }
    publishPins();
    updatePadLedPort();
    updateMpkPort();     // 22.22
    if (! controllerProfileSelectsModules())
        clearControllerSelection();
    ++keyboardsRevision;
}

void SynthyProcessor::removeKeyboardRow (const juce::String& name)
{
    if (controllerInputs.contains (name))
        return;   // an enabled device keeps its row
    keyboardRows.erase (std::remove_if (keyboardRows.begin(), keyboardRows.end(), [&] (const KeyboardRow& r) { return r.name == name; }),
                        keyboardRows.end());
    saveKeyboardRows();
    ++keyboardsRevision;
}

// JASS_Render --selftest seams (see the header).
void SynthyProcessor::setDeviceRowForTest (int slot, const ControllerProfiles::Profile* profile, int layer, const juce::String& name)
{
    if (! juce::isPositiveAndBelow (slot, kMaxDevices))
        return;
    devicesForTest = true;
    auto& ds = deviceSlots[(size_t) slot];
    int p = -1;
    if (profile != nullptr)
    {
        controllerProfiles.push_back (*profile);
        p = (int) controllerProfiles.size() - 1;
    }
    const bool wasActive = slotActive[(size_t) slot].load() && ! ds.freeing;
    layer = juce::jlimit ((int) kFollow, (int) kPinB, layer);
    if (wasActive && (layer != ds.layer || p != ds.profile))
        slotRelease[(size_t) slot].store (true);   // as setKeyboardRow: a changed row releases its keys
    ds.name = name.isNotEmpty() ? name : "test device " + juce::String (slot);
    ds.freeing = false;
    ds.profile = p;
    ds.layer = layer;
    if (! wasActive)
    {
        controllerInputsChanged (slot);
        slotPin[(size_t) slot].store (layer);   // as assignDeviceSlots: the pin before the slot goes active
    }
    publishDevice (slot);
    slotActive[(size_t) slot].store (true);
    publishPins();
    if (! controllerProfileSelectsModules())
        clearControllerSelection();
}

void SynthyProcessor::injectDeviceMidiForTest (int slot, const juce::MidiMessage& m, int offset)
{
    if (! juce::isPositiveAndBelow (slot, kMaxDevices))
        return;
    const juce::ScopedLock sl (testMidiLock);
    slotTestMidi[(size_t) slot].addEvent (m, offset);
    testMidiPending.store (true);
}

void SynthyProcessor::injectOverflowMidiForTest (const juce::MidiMessage& m, int offset)
{
    const juce::ScopedLock sl (testMidiLock);
    overflowTestMidi.addEvent (m, offset);
    testMidiPending.store (true);
}

// As if the device were unplugged: the next block releases its keys, pads and bend; slot < 0 frees
// every slot whose release was acknowledged (call it after that block).
void SynthyProcessor::releaseDeviceForTest (int slot)
{
    if (slot < 0)
    {
        for (int s = 0; s < kMaxDevices; ++s)
            if (auto& ds = deviceSlots[(size_t) s]; ds.freeing && ! slotRelease[(size_t) s].load())
            {
                slotActive[(size_t) s].store (false);
                ds = {};
            }
        publishPins();
        return;
    }
    if (! juce::isPositiveAndBelow (slot, kMaxDevices) || deviceSlots[(size_t) slot].name.isEmpty())
        return;
    deviceSlots[(size_t) slot].freeing = true;
    slotRelease[(size_t) slot].store (true);
    controllerInputsChanged (slot);
    publishShiftPeers();   // 22.21: a freeing slot is nobody's peer
}

// Story 22.23 - one mark per layer (see the header).
int SynthyProcessor::markLayerFor (int slot) const
{
    if (juce::isPositiveAndBelow (slot, kMaxDevices) && deviceSlots[(size_t) slot].name.isNotEmpty())
    {
        if (const int pin = deviceSlots[(size_t) slot].layer; pin == kPinA) return 0;
        else if (pin == kPinB)                                               return 1;
    }
    return focusMarkLayer();
}

int SynthyProcessor::clickMarkLayer (bool frameB) const
{
    const int focus = getLayerFocus();
    if (focus == 2)
        return frameB && markPinB ? 1 : 0;
    return focus == 1 ? 1 : 0;
}

bool SynthyProcessor::controllerMarkShown (int markLayer) const
{
    const int focus = getLayerFocus();
    if (focus == 2 || focus == markLayer)
        return true;
    return markLayer == 1 ? markPinB : markPinA;
}

// Its own layer's frame of the entry if shown, else the entry's other-layer frame (A+B: the one
// frame there is). Entry ids are shared by both layers.
// 22.23: the mark's frame as an index into the frames on screen (knob 8 walks those); -1 = none,
// also for a frame the view hides (controllerFramesOffView): knob 8 then starts at first / last.
int SynthyProcessor::shownFrameIndex (int markLayer) const
{
    if (const auto* f = selectedControllerFrame (markLayer); f != nullptr && ! controllerFrames.empty()
            && f >= controllerFrames.data() && f < controllerFrames.data() + controllerFrames.size())
        return (int) (f - controllerFrames.data());
    return -1;
}

const SynthyProcessor::ControllerFrame* SynthyProcessor::selectedControllerFrame (int markLayer) const
{
    const auto& m = controllerSel[(size_t) (markLayer & 1)];
    if (! m.valid)
        return nullptr;
    const ControllerFrame* other = nullptr;
    for (const auto& f : controllerFrames)
        if (f.entryId == m.entryId)
        {
            if (f.layerB == (markLayer == 1))
                return &f;
            if (other == nullptr)
                other = &f;
        }
    if (other == nullptr)   // not on screen: its own layer's frame the view hides (maintainer 2026-12-15:
        for (const auto& f : controllerFramesOffView)   // FILTER hidden in A, MPK on B's FILTER, view A)
            if (f.entryId == m.entryId && f.layerB == (markLayer == 1))
                return &f;
    return other;
}

int SynthyProcessor::selectedControllerBank (int markLayer, const ControllerFrame& f) const
{
    return juce::jlimit (0, juce::jmax (0, controllerBankCount (f) - 1), controllerSel[(size_t) (markLayer & 1)].bank);
}

void SynthyProcessor::setControllerSelection (int markLayer, const juce::String& entryId, int bank)
{
    auto& m = controllerSel[(size_t) (markLayer & 1)];
    markUnmarked[(size_t) (markLayer & 1)] = false;
    if (m.valid && m.entryId == entryId && m.bank == bank)
        return;
    m.valid = true;
    m.entryId = entryId;
    m.bank = bank;
    noteControllerMarks();
}

void SynthyProcessor::clearControllerSelection()
{
    markUnmarked = { false, false };
    if (! controllerSel[0].valid && ! controllerSel[1].valid)
        return;
    controllerSel = {};
    noteControllerMarks();
}

// A never-set mark takes the other one's entry and bank: one keyboard's first focus switch A -> B
// keeps its module (R2: not a mark the player unmarked, not while the restore is pending).
void SynthyProcessor::seedControllerMark (int markLayer)
{
    const auto l = (size_t) (markLayer & 1);
    if (markedRestorePending || controllerSel[l].valid || markUnmarked[l] || ! controllerSel[1 - l].valid)
        return;
    setControllerSelection ((int) l, controllerSel[1 - l].entryId, controllerSel[1 - l].bank);
}

juce::String SynthyProcessor::markSignature (int markLayer) const
{
    const auto& m = controllerSel[(size_t) (markLayer & 1)];
    if (! m.valid)
        return "-";
    juce::String s = m.entryId + "|" + juce::String (m.bank);
    if (const auto* f = selectedControllerFrame (markLayer))
        s << (f->layerB ? "|B|" : "|A|") << controllerBankCount (*f);
    return s;
}

// One revision for everything the marker shows: a mark changed, or a drawn mark's frame did (focus
// change, frames pushed, a pin changed, a device came or went). Per layer (R8): the mark and its
// frame only - a display's turn view is cut by its own mark layer's revision.
void SynthyProcessor::noteControllerMarks()
{
    juce::String now;
    for (int l = 0; l < 2; ++l)
    {
        const auto sig = markSignature (l);
        if (sig != markSeen[(size_t) l])
        {
            markSeen[(size_t) l] = sig;
            ++markRevision[(size_t) l];
        }
        now << sig << (controllerMarkShown (l) ? "|s#" : "|h#");
    }
    if (now == controllerMarksSeen)
        return;
    controllerMarksSeen = now;
    ++controllerSelRevision;
}

SynthyProcessor::ControllerSelection SynthyProcessor::getControllerSelection (int markLayer) const
{
    auto s = controllerSel[(size_t) (markLayer & 1)];
    s.active = false;
    s.frameLayerB = false;
    s.bankCount = 0;
    if (const auto* f = selectedControllerFrame (markLayer))
    {
        s.active = true;
        s.frameLayerB = f->layerB;
        s.bankCount = controllerBankCount (*f);
        s.bank = selectedControllerBank (markLayer, *f);
    }
    return s;
}

int SynthyProcessor::controllerBankCount (const ControllerFrame& f)
{
    int banks = 0;
    for (const auto& c : f.controls)
        banks = juce::jmax (banks, c.bank + 1);
    return banks;
}

bool SynthyProcessor::selectControllerModule (const juce::String& entryId, bool layerB)
{
    if (! controllerProfileSelectsModules())
        return false;
    // 22.23: the entry anywhere on screen (a mark is an entry, its frame resolved per layer).
    for (const auto& f : controllerFrames)
        if (f.entryId == entryId)
        {
            const int l = clickMarkLayer (layerB);
            if (! (controllerSel[(size_t) l].valid && controllerSel[(size_t) l].entryId == entryId))
                setControllerSelection (l, entryId, 0);   // a new selection starts at bank 1
            markUnmarked[(size_t) l] = false;
            return true;
        }
    return false;
}

void SynthyProcessor::controllerModuleTouched (const juce::String& entryId, bool layerB, bool titleBar)
{
    // The title bar of the module the click's mark sits on unmarks that mark (R10: a B mark drawn in
    // view A only from its device); one of its controls keeps it (maintainer 2026-11-27).
    if (titleBar)
    {
        const int l = clickMarkLayer (layerB);
        if (const auto* f = selectedControllerFrame (l); f != nullptr && f->entryId == entryId && f->layerB == layerB)
        {
            controllerSel[(size_t) l] = {};
            markUnmarked[(size_t) l] = true;   // cleared: not seeded again until marked
            noteControllerMarks();
            return;
        }
    }
    selectControllerModule (entryId, layerB);
}

void SynthyProcessor::setControllerFrames (std::vector<ControllerFrame> frames)
{
    // A module without a countable control is not selectable.
    frames.erase (std::remove_if (frames.begin(), frames.end(), [] (const ControllerFrame& f) { return f.controls.empty(); }),
                  frames.end());
    controllerFrames = std::move (frames);
    if (controllerFrames.empty())
        pendingPicks.clear();   // 22.9: the hooks may capture the editor, which pushes {} as it goes
    // 22.23: the marks stay as they are - each resolves to the frames now shown (a module gone:
    // inactive, remembered); the revision says when what the marker shows changed. The focus
    // layer's never-set mark takes the other one (one keyboard's first focus switch).
    seedControllerMark (focusMarkLayer());
    noteControllerMarks();
}

void SynthyProcessor::applyControllerValue (juce::RangedAudioParameter& p, float v01, bool pinned)
{
    // A pinned entry wants its one layer — in A+B, linked editing must not carry it to B.
    // Unpinned in A+B: A is set and mirrorToLayerB moves B.
    const juce::ScopedValueSetter<bool> pin (linkSuspended, linkSuspended || pinned);
    p.beginChangeGesture();
    p.setValueNotifyingHost (juce::jlimit (0.0f, 1.0f, v01));
    p.endChangeGesture();
    // 22.13: the display shows it - read on the next tick, when the widget has the new value.
    // 22.22: on the display of the device that turned it (an MPK slot: the MPK's, else the MiniLab's).
    const auto* polling = deviceProfile (pollingSlot);
    auto& turn = polling != nullptr && polling->mpkDisplay ? turnMpk : turnMini;
    turn.turnedId = p.getParameterID();
    turn.turnedPinned = pinned;   // the MPK's row 0 names the layer it was written for
}

// Story 22.8 — soft takeover: one hardware control (`at`) moves one parameter from the value the
// parameter has NOW (so a mouse edit, a preset load, a module or bank change in between needs no
// special case), by `mode`. "jump" is the 22.1 behaviour: the position is the value.
//
// A parameter with few steps (a choice, an integer, a switch) cannot follow one CC unit at a time —
// it would snap back on every message. It is stepped by the control's travel instead. A parameter
// that snaps finer than that keeps what the control asked for next to what it became.
void SynthyProcessor::moveControllerParam (juce::RangedAudioParameter& p, ControllerProfiles::Takeover mode,
                                           ControllerTouch& touch, int last, int now, bool pinned)
{
    using CP = ControllerProfiles;
    if (mode == CP::Takeover::Jump)
    {
        applyControllerValue (p, (float) now / 127.0f, pinned);
        return;
    }
    const float current = p.getValue();
    if (const int steps = p.getNumSteps(); steps >= 2 && steps <= 128)
    {
        const auto& range = p.getNormalisableRange();
        const float interval = range.interval > 0.0f ? range.interval : 1.0f;
        const int index = juce::jlimit (0, steps - 1, juce::roundToInt ((p.convertFrom0to1 (current) - range.start) / interval));
        if (const int item = stepControllerParam (touch, p, mode, index, steps, last, now); item >= 0 && item != index)
            applyControllerValue (p, p.convertTo0to1 (range.start + (float) item * interval), pinned);
        return;
    }
    // Nobody moved it since this control's last write: go on from what the control asked for.
    const float base = (touch.param == &p && current == touch.written) ? touch.wanted : current;
    const float target = CP::takenOver (mode, base, last, now);
    if (target == base)
        return;
    applyControllerValue (p, target, pinned);
    touch.param = &p;
    touch.wanted = target;
    touch.written = p.getValue();
}

// A stepped target under control `at`. The control's travel belongs to this parameter on this item:
// another target under the same control (a new module, bank, layer, the fallback) or an index that
// was changed elsewhere (mouse, preset) starts it afresh, so a nudge never finishes a step that was
// begun somewhere else.
int SynthyProcessor::stepControllerParam (ControllerTouch& touch, const juce::RangedAudioParameter& p, ControllerProfiles::Takeover mode,
                                          int index, int count, int last, int now)
{
    if (touch.stepParam != &p || touch.stepIndex != index)
        touch.travel = 0.0f;
    const int item = ControllerProfiles::steppedIndex (mode, index, count, last, now, touch.travel);
    touch.stepParam = &p;
    touch.stepIndex = item >= 0 ? item : index;
    return item;
}

// One control of the selected module. Its id is used as it is: a B frame carries the "b" id, an A
// frame in A+B keeps linked editing. A combo or list steps through its items over the knob's
// travel, a switch goes on by a clear turn right and off by one left (22.8; with "jump": the
// position picks the item, a switch is on from half way).
// 22.9: a list pick under a knob; its hook runs in settlePicks once the knob rests (see the header).
void SynthyProcessor::notePick (const juce::String& paramId, const std::function<void (int)>& hook, int origin, int value)
{
    for (auto& pp : pendingPicks)
        if (pp.paramId == paramId)
        {
            pp.hook = hook;
            pp.value = value;
            pp.quietTicks = 0;
            return;
        }
    pendingPicks.push_back ({ paramId, hook, origin, value, 0 });
}

void SynthyProcessor::settlePicks()
{
    for (size_t i = 0; i < pendingPicks.size();)
    {
        if (++pendingPicks[i].quietTicks < kPickSettleTicks)
        {
            ++i;
            continue;
        }
        auto pp = std::move (pendingPicks[i]);   // out first: the hook may write and relayout
        pendingPicks.erase (pendingPicks.begin() + (std::ptrdiff_t) i);
        if (pp.hook && pp.value != pp.origin)
            pp.hook (pp.value);
    }
}

// 22.9: a coarse knob (LEN) under an encoder snaps like the mouse wheel — every kCoarseUnits CC
// units of turn is the next / previous multiple of its step, with Shift one interval; a list pick runs the combo's
// mouse-pick hook (SAMPLER SET: MODE, STRETCH, REL … for a mapped set).
void SynthyProcessor::applyModuleControl (const ControllerProfiles::ModuleControl& mc, ControllerProfiles::Takeover mode,
                                          ControllerTouch& touch, int last, int now, bool shifted, bool pinned)
{
    using CP = ControllerProfiles;
    auto* p = apvts.getParameter (mc.paramId);
    if (p == nullptr)
        return;
    if (mc.active && ! mc.active())   // dimmed on screen: the knob is idle, its slot stays
        return;
    const bool jump = mode == CP::Takeover::Jump;
    const bool relative = mode == CP::Takeover::Relative;   // 22.22: `now` is the summed delta, no first message
    // The control really moved (not its first message, not a repeat away from an end).
    const bool moved = relative ? now != 0
                     : last >= 0 && (mode == CP::Takeover::Encoder ? CP::encoderDelta (last, now, 1) != 0 : now != last);
    switch (mc.kind)
    {
        case CP::ControlKind::Knob:
            if (mc.coarseStep > 0 && (mode == CP::Takeover::Encoder || relative))
            {
                // The knob's turn in CC units (0 on its first message; a repeated end value counts
                // kEncoderEndTravel per tick), gathered in the control's travel: every kCoarseUnits
                // is one step - one multiple, or one interval with Shift. Like a stepped target, the
                // travel belongs to this parameter at this value: another target or a value changed
                // elsewhere starts it afresh.
                touch.param = nullptr;   // no continuation of an earlier scaled move
                const auto& range = p->getNormalisableRange();
                const double iv = range.interval > 0.0f ? (double) range.interval : 1.0;
                const double v  = p->convertFrom0to1 (p->getValue());
                const int here = juce::roundToInt (v / iv);
                if (touch.stepParam != p || touch.stepIndex != here)
                    touch.travel = 0.0f;
                touch.stepParam = p;
                touch.stepIndex = here;
                const int steps = CP::takeSteps (touch.travel, (float) (relative ? now : CP::encoderDelta (last, now, CP::kEncoderEndTravel)),
                                                 (float) CP::kCoarseUnits);
                if (steps == 0)
                    break;
                const double nv = CP::coarseStepped (v, steps, (double) mc.coarseStep * iv, iv, range.start, range.end, shifted);
                touch.stepIndex = juce::roundToInt (nv / iv);
                if (std::abs (nv - v) > iv * 1e-3)
                    applyControllerValue (*p, p->convertTo0to1 ((float) nv), pinned);
                break;
            }
            moveControllerParam (*p, mode, touch, last, now, pinned);
            break;
        case CP::ControlKind::Combo:
        {
            // Item <-> the parameter's own value: its range need not start at 0 or step by 1.
            const auto& range = p->getNormalisableRange();
            const float interval = juce::jmax (1.0f, range.interval);
            const int found = juce::roundToInt ((p->convertFrom0to1 (p->getValue()) - range.start) / interval);
            const int index = juce::jlimit (0, juce::jmax (0, mc.items - 1), found);
            // A value the combo does not show counts as the nearest end - and is written when the
            // control moves, or that item could never be picked.
            if (const int item = stepControllerParam (touch, *p, mode, index, mc.items, last, now);
                item >= 0 && (jump || item != index || (found != index && moved)))
                applyControllerValue (*p, p->convertTo0to1 (range.start + (float) item * interval), pinned);
            break;
        }
        case CP::ControlKind::List:
            // A list combo: the knob steps through the items as shown, the parameter gets the
            // item's own value (its position where the list has no values). Empty list: nothing.
            if (mc.listCount)
            {
                const int count = mc.listCount();
                const auto values = mc.listValues ? mc.listValues() : juce::Array<int>();
                const int value = juce::roundToInt (p->convertFrom0to1 (p->getValue()));
                // Where the list stands now; a value it does not hold counts as its first item (the
                // nearest end without a value list) - and is written when the control moves, or
                // that item could never be picked.
                const int found = mc.listValues ? values.indexOf (value) : value;
                const int index = juce::jlimit (0, juce::jmax (0, count - 1), found);
                if (const int item = stepControllerParam (touch, *p, mode, index, count, last, now);
                    item >= 0 && (jump || item != index || (found != index && moved)))
                {
                    if (mc.listValues && item >= values.size())
                        break;
                    const int picked = mc.listValues ? values[item] : item;
                    applyControllerValue (*p, p->convertTo0to1 ((float) picked), pinned);
                    if (mc.onPick)   // 22.9: what a mouse pick does besides the write - once the knob rests
                        notePick (mc.paramId, mc.onPick, value, picked);
                }
            }
            break;
        case CP::ControlKind::Toggle:
        {
            const int index = p->getValue() >= 0.5f ? 1 : 0;
            if (const int item = stepControllerParam (touch, *p, mode, index, 2, last, now); jump || item != index)
                applyControllerValue (*p, item > 0 ? 1.0f : 0.0f, pinned);
            break;
        }
    }
}

namespace
{
    // 22.20: a module control's twin on layer B (`wantB`) or A - "" when the module has none (an
    // instrument module: COMPRESSOR, MASTER ...). `frameB`: the id is a B frame's ("b" prefix).
    juce::String layerTwinOf (const juce::String& id, bool frameB, bool wantB)
    {
        const juce::String bp (Modules::kLayerBPrefix);
        juce::String base = id;
        if (frameB)
        {
            if (! id.startsWith (bp)) return {};
            base = id.substring (bp.length());
        }
        if (! Modules::isLayeredParamId (base)) return {};
        return wantB ? bp + base : base;
    }
}

// Story 22.20: one device's CCs, through its own profile (22.1 / 22.5 / 22.8 / 22.9 logic).
void SynthyProcessor::pollDevice (int slot)
{
    using CP = ControllerProfiles;
    const juce::ScopedValueSetter<int> polling (pollingSlot, slot);   // 22.22: whose display a turn shows
    auto& dc = devCap[(size_t) slot];
    std::array<std::uint64_t, kCcWords * 2> dirty;
    bool any = false;
    for (size_t i = 0; i < dirty.size(); ++i)
    {
        dirty[i] = dc.ccDirty[i].exchange (0);
        any = any || dirty[i] != 0;
    }
    // 22.21: the Shift this device's controls see - its own or a peer input's - read once per tick.
    const bool shiftNow = shiftHeldFor (slot);
    // Shift not held: the bank selector has no reference — its next message under Shift only
    // sets one. (Before the early return: a release by SysEx or an input change dirties nothing.)
    if (! shiftNow)
    {
        dc.bankRef = -1;
        dc.bankTravel = 0.0f;
    }
    // The device changed its program: nobody knows where the controls of the program now active
    // stand - the next message of each only says so. (Like a change of the MIDI inputs.)
    if (dc.forgetPositions.exchange (false))
    {
        dc.touch.fill ({});
        for (auto& t : dc.ccTwos)   // 22.22: and no relative turn of the other program
            t.store (0);
    }
    if (! any)
        return;
    // 22.22: the device last reported PLUGIN mode - its knobs send absolute values, which read as
    // relative deltas would be nonsense: drained and dropped.
    const bool dropRelative = mpkPluginModeFor (slot);
    // 22.20: a pinned keyboard's knobs act as its layer: its unpinned entries move that layer's
    // parameters (never mirrored to B by linked editing), its "@module" knobs the marked module's
    // twin on its layer. A following keyboard: the focus, as before.
    const int pin = deviceSlots[(size_t) slot].layer;
    const bool pinnedDevice = pin != kFollow;
    const int focus = pin == kPinA ? 0 : pin == kPinB ? 1 : getLayerFocus();
    // 22.23: knob 8, Shift + knob 8, knobs 1-7, "@power" and Record use the mark of this slot's layer.
    const int ml = markLayerFor (slot);
    auto& mark = controllerSel[(size_t) ml];

    // fn (channel 1..11, cc, at, dirty in the not-held slot, dirty in the Shift-held slot), in
    // channel / CC order.
    auto forEachDirty = [&] (auto&& fn)
    {
        for (int ch = 0; ch < kCcChannels; ++ch)
            for (int w = 0; w < 2; ++w)
            {
                const auto plain = dirty[(size_t) (ch * 2 + w)], held = dirty[kCcWords + (size_t) (ch * 2 + w)];
                auto bits = plain | held;
                while (bits != 0)
                {
                    const int b = std::countr_zero (bits);
                    bits &= bits - 1;
                    fn (ch + 1, w * 64 + b, (size_t) (ch * 128 + w * 64 + b), ((plain >> b) & 1) != 0, ((held >> b) & 1) != 0);
                }
            }
    };

    // Pass 1 — the selector, before any other control: in the DAW program knob 8 (CC 117) drains
    // after knobs 1..7, and they must already act on the module it picked. (Shift itself is
    // tracked at capture.) Shift held: the bank of the selected module; not held: the module.
    // Both relative, by the same mechanics: a first message only sets the reference, every
    // kBankStep CC units of travel is one step, a repeated 127 / 0 at the knob's end counts as
    // travel, a turn back starts counting afresh.
    // Pass 1 owns the selector's reference (`touch.last`): each Shift slot is read once, here.
    std::bitset<kCcSlots> selectorOwned;
    if (const auto* profile = deviceProfile (slot); profile != nullptr && profile->hasModuleTargets())
        forEachDirty ([&] (int channel, int cc, size_t at, bool plain, bool held)
        {
            for (size_t i = 0; i < profile->controls.size(); ++i)
            {
                const auto& c = profile->controls[i];
                if (c.kind != CP::Kind::Select || ! CP::matches (c, channel, cc))
                    continue;
                if (c.takeover == CP::Takeover::Relative)
                {
                    // Story 22.22: a two's-complement knob (the MPK Mini IV in DAW mode) - endless,
                    // no position, no end. The deltas summed under Shift step the bank (kBankStep
                    // each, wrapping round as in 22.21), those without the module (kRelModuleStep
                    // each, clamped; nothing selected: the first / last) - both in one tick.
                    auto& touch = dc.touch[at];
                    int heldSum = dc.ccTwos[kCcSlots + at].exchange (0);
                    int plainSum = dc.ccTwos[at].exchange (0);
                    if (dropRelative)
                        heldSum = plainSum = 0;
                    touch.last = dc.ccValue[at].load();
                    selectorOwned.set (at);
                    // The module first, then the bank of the module it picked: a tick that holds both
                    // was a turn, then Shift + a turn.
                    if (plainSum != 0)
                    {
                        const int steps = CP::takeSteps (touch.travel, (float) plainSum, (float) CP::kRelModuleStep);
                        const int count = (int) controllerFrames.size();
                        if (steps != 0 && count > 0)
                        {
                            int index = steps > 0 ? 0 : count - 1;
                            if (const int at = shownFrameIndex (ml); at >= 0)
                                index = at + steps;
                            const auto& f = controllerFrames[(size_t) juce::jlimit (0, count - 1, index)];
                            if (! (mark.valid && mark.entryId == f.entryId))
                                setControllerSelection (ml, f.entryId, 0);
                        }
                    }
                    if (heldSum != 0)
                    {
                        touch.travel = 0.0f;   // module travel does not carry across a bank turn
                        const int steps = CP::takeSteps (dc.bankTravel, (float) heldSum, (float) CP::kBankStep);
                        if (const auto* f = selectedControllerFrame (ml); f != nullptr && steps != 0)
                            if (const int banks = controllerBankCount (*f); banks > 1)
                                setControllerSelection (ml, f->entryId, ((selectedControllerBank (ml, *f) + steps) % banks + banks) % banks);
                    }
                    continue;
                }
                if (c.takeover == CP::Takeover::Jump)
                {
                    // Story 22.21: a knob whose ends send 0 / 127 only once (the MPK Mini IV) - as a
                    // plain relative selector it would run dry at its end with modules left over.
                    // So: relative steps (kJumpModuleStep of travel = one module), and reaching an
                    // end jumps to the first / last module, from where it steps back. (First built
                    // as "the position picks" - at the device too fine with 20 modules, it skipped
                    // one now and then, maintainer 2026-12-14.) The reference is the knob's newest
                    // position (`touch.last`); its first message only sets it. A tick with a plain
                    // and a held value while Shift is held takes the held one; the plain is dropped.
                    auto& touch = dc.touch[at];
                    const bool useHeld = held && (! plain || shiftNow);
                    const int v = useHeld ? dc.ccSlotValue[kCcSlots + at].load() : dc.ccSlotValue[at].load();
                    const int last = touch.last;
                    touch.last = dc.ccValue[at].load();   // the knob's newest position, whichever slot it went to
                    selectorOwned.set (at);
                    if (last < 0)
                        continue;
                    if (useHeld)
                    {
                        touch.travel = 0.0f;   // module travel does not carry across a bank turn
                        // The bank steps relatively, wrapping round (maintainer at the MPK
                        // 2026-12-14; first built by position, which depended on where the module
                        // pick had left the knob). Every kBankStep of travel is one bank, either
                        // way; past the last comes the first, so at an end the other way reaches all.
                        const int steps = CP::takeSteps (dc.bankTravel, (float) (v - last), (float) CP::kBankStep);
                        if (const auto* f = selectedControllerFrame (ml); f != nullptr && steps != 0)
                            if (const int banks = controllerBankCount (*f); banks > 1)
                                setControllerSelection (ml, f->entryId, ((selectedControllerBank (ml, *f) + steps) % banks + banks) % banks);
                    }
                    else
                    {
                        const int count = (int) controllerFrames.size();
                        const int steps = CP::takeSteps (touch.travel, (float) (v - last), (float) CP::kJumpModuleStep);
                        int to = -1;
                        if (count > 0)
                        {
                            if (v >= 127 && last < 127)      { to = count - 1; touch.travel = 0.0f; }   // the end: the last module
                            else if (v <= 0 && last > 0)     { to = 0;         touch.travel = 0.0f; }   // ...the first
                            else if (steps != 0)
                            {
                                // Nothing selected: exactly the first / last module, however fast the turn.
                                to = steps > 0 ? 0 : count - 1;
                                if (const int at = shownFrameIndex (ml); at >= 0)
                                    to = juce::jlimit (0, count - 1, at + steps);
                            }
                        }
                        if (to >= 0)
                        {
                            const auto& f = controllerFrames[(size_t) to];
                            if (! (mark.valid && mark.entryId == f.entryId))
                                setControllerSelection (ml, f.entryId, 0);
                        }
                    }
                    continue;
                }
                if (held)
                {
                    // Relative (click test b, 2026-11-28): the knob's position never picks a bank
                    // — it was left by the module selection, and the first nudge under Shift
                    // jumped to whatever bank it named. The first message under Shift only sets
                    // the reference; every kBankStep of travel is one bank up / down from the
                    // current one, clamped. At an end the knob repeats 127 / 0 while turned on.
                    const int v = dc.ccSlotValue[kCcSlots + at].load();
                    const int steps = CP::takeSteps (dc.bankTravel, (float) CP::encoderDelta (dc.bankRef, v, CP::kBankEndTravel),
                                                     (float) CP::kBankStep);
                    dc.bankRef = v;
                    if (const auto* f = selectedControllerFrame (ml); f != nullptr && steps != 0)   // ignored with nothing selected
                        setControllerSelection (ml, f->entryId,
                                                juce::jlimit (0, juce::jmax (0, controllerBankCount (*f) - 1), selectedControllerBank (ml, *f) + steps));
                    // The knob stands somewhere else now: that position is the module selector's
                    // reference too, so neither the first message after Shift is released nor a
                    // plain value of this same tick counts the travel made under Shift.
                    dc.touch[at].last = v;
                    dc.touch[at].travel = 0.0f;
                    selectorOwned.set (at);
                }
                if (plain)
                {
                    // Relative as well (22.8, replacing the absolute selector of 22.5): the
                    // position never names a module. From the selected module one step right is
                    // the next on screen in reading order, left the previous one, clamped; with
                    // nothing selected, the first going right, the last going left.
                    auto& touch = dc.touch[at];
                    const int v = dc.ccSlotValue[at].load();
                    const int steps = CP::takeSteps (touch.travel, (float) CP::encoderDelta (touch.last, v, CP::kBankEndTravel),
                                                     (float) CP::kBankStep);
                    touch.last = v;
                    selectorOwned.set (at);
                    const int count = (int) controllerFrames.size();
                    if (steps != 0 && count > 0)
                    {
                        // Nothing selected: exactly the first / last module, however fast the turn.
                        int index = steps > 0 ? 0 : count - 1;
                        if (const int at = shownFrameIndex (ml); at >= 0)
                            index = at + steps;
                        const auto& f = controllerFrames[(size_t) juce::jlimit (0, count - 1, index)];
                        if (! (mark.valid && mark.entryId == f.entryId))
                            setControllerSelection (ml, f.entryId, 0);
                    }
                }
            }
        });

    // Pass 2 — everything else. The relative sum and the press count are drained for every dirty
    // CC, mapped or not, so a later profile never inherits old detents or presses.
    forEachDirty ([&] (int channel, int cc, size_t at, bool plain, bool held)
    {
        // 22.9: sent with Shift held (a tick with messages of both kinds: as Shift stands now).
        const bool shifted = held && (! plain || shiftNow);
        const int detents = dc.ccRelative[at].exchange (0);
        const int presses = dc.ccPresses[at].exchange (0);
        // 22.22: both Shift slots' two's-complement sums, drained for every dirty CC whatever its
        // takeover; a knob is not split by Shift (plain + held). Dropped while in PLUGIN mode.
        // The selector's sums are pass 1's: a message landing between the two passes stays for the
        // next tick (its dirty bit is set again) instead of being drained here and lost.
        const int twos = selectorOwned.test (at) ? 0 : dc.ccTwos[at].exchange (0) + dc.ccTwos[kCcSlots + at].exchange (0);
        const int relDelta = dropRelative ? 0 : twos;
        // 22.8: where the control stood before this message (-1 = its first one: it moves nothing)
        // and where it stands now — noted for every CC, mapped or not, it is the hardware's.
        const int value = dc.ccValue[at].load();
        auto& touch = dc.touch[at];
        const int last = touch.last;
        if (! selectorOwned[at])
            touch.last = value;
        // A control with ends scales from where it last really stood (one unit of flicker is no move).
        const int scaleFrom = CP::scaleReference (touch.scaleRef, value, touch.scaleDir);
        const auto from = [&] (CP::Takeover mode) { return mode == CP::Takeover::Scale ? scaleFrom : mode == CP::Takeover::Relative ? 0 : last; };
        // 22.22: under "relative" the takeover reads the summed delta where the others read the position.
        const auto nowFor = [&] (CP::Takeover mode) { return mode == CP::Takeover::Relative ? relDelta : value; };
        const auto* profile = deviceProfile (slot);
        if (profile == nullptr)
            return;
        for (size_t i = 0; i < profile->controls.size(); ++i)
        {
            const auto& c = profile->controls[i];
            if (! CP::matches (c, channel, cc))
                continue;
            if (c.kind == CP::Kind::TempoFine)
            {
                if (auto* p = apvts.getParameter (Parameters::ID::syncTempo); p != nullptr && detents != 0)
                {
                    const auto& range = p->getNormalisableRange();
                    const double bpm = CP::tempoAfterDetents (p->convertFrom0to1 (p->getValue()), detents,
                                                              juce::jmax (40.0, (double) range.start), juce::jmin (250.0, (double) range.end));
                    applyControllerValue (*p, p->convertTo0to1 ((float) bpm), false);
                }
                continue;
            }
            // 22.6: the transport. Several presses inside one tick are one Play / one Stop.
            // 22.25: a pinned keyboard's transport is its layer's STEP SEQ alone (PERC runs on).
            const int tl = pinnedDevice ? (pin == kPinB ? 1 : 0) : -1;
            const auto stopNow = [&] { if (tl < 0) transportStop(); else { stopSeqLatch (tl); transportLaneStops[(size_t) tl].fetch_add (1); } };
            const auto playNow = [&] { if (tl < 0) transportPlay(); else transportLanePlays[(size_t) tl].fetch_add (1); };   // the editor has the root
            if (c.kind == CP::Kind::Stop)
            {
                if (presses > 0) stopNow();
                continue;
            }
            if (c.kind == CP::Kind::Play)
            {
                if (presses > 0) playNow();
                continue;
            }
            if (c.kind == CP::Kind::PlayStop)   // 22.21: one STOP/PLAY button
            {
                if (presses > 0) { if (tl < 0 ? transportRunning() : transportRunning (tl)) stopNow(); else playNow(); }
                continue;
            }
            if (c.kind == CP::Kind::Record)
            {
                // The write cursor is the editor's (15.4): it takes the count and toggles.
                // 22.23: counted for this slot's mark layer (its STEP SEQ lane, its marked PERC).
                // 22.25: a pinned keyboard's presses are counted apart - they stop its lane only.
                if (presses > 0) (tl < 0 ? transportRecordRequests[(size_t) ml] : transportRecordPinned[(size_t) tl]).fetch_add (presses);
                continue;
            }
            if (c.kind == CP::Kind::Tap)
                continue;   // stamped at capture, averaged below
            if (c.kind == CP::Kind::Power)
            {
                // Each press switches the selected module on or off; two presses inside one tick
                // cancel out. Nothing selected, or a module without an enable switch: nothing.
                // 22.23: a pinned keyboard switches its layer's twin, as its knobs move (a module
                // without twins - an instrument module - itself, as before).
                if ((presses & 1) != 0)
                    if (const auto* f = selectedControllerFrame (ml); f != nullptr && f->enableParam.isNotEmpty())
                    {
                        auto id = f->enableParam;
                        if (pinnedDevice)
                            if (const auto twin = layerTwinOf (id, f->layerB, pin == kPinB); twin.isNotEmpty())
                                id = twin;
                        if (auto* p = apvts.getParameter (id))
                            applyControllerValue (*p, p->getValue() >= 0.5f ? 0.0f : 1.0f, pinnedDevice);
                    }
                continue;
            }
            if (c.kind == CP::Kind::Module)
                if (const auto* f = selectedControllerFrame (ml))
                {
                    // The n-th control of the current bank; a knob beyond the bank moves nothing.
                    int inBank = 0;
                    const int bank = selectedControllerBank (ml, *f);
                    for (const auto& control : f->controls)
                        if (control.bank == bank && ++inBank == c.moduleSlot)
                        {
                            auto mc = control;   // a copy: a parameter write may relayout the rack
                            // 22.20: a pinned keyboard moves the twin on its layer. 22.23: a control
                            // without one (an instrument module: LAYERS, MASTER, PERC) is the same for
                            // every keyboard - it moves itself (maintainer 2026-12-15: a MiniLab pinned
                            // to A turned nothing on LAYERS).
                            if (const auto twin = pinnedDevice ? layerTwinOf (control.paramId, f->layerB, pin == kPinB) : juce::String();
                                twin.isNotEmpty())
                            {
                                mc.paramId = twin;
                                if ((pin == kPinB) != f->layerB)
                                {
                                    // The twin's own control - its pick hook (SAMPLER SET: MODE, STRETCH,
                                    // REL), dimming and lists - when its frame is on screen too (A+B);
                                    // otherwise none: the frame's hooks act on the frame's layer.
                                    mc.active = nullptr;
                                    mc.onPick = nullptr;
                                    for (const auto& tf : controllerFrames)
                                        if (tf.entryId == f->entryId && tf.layerB == (pin == kPinB))
                                            for (const auto& tc : tf.controls)
                                                if (tc.paramId == mc.paramId)
                                                {
                                                    mc.active = tc.active;
                                                    mc.onPick = tc.onPick;
                                                    mc.listCount = tc.listCount;
                                                    mc.listValues = tc.listValues;
                                                }
                                }
                            }
                            applyModuleControl (mc, c.takeover, touch, from (c.takeover), nowFor (c.takeover), shifted, pinnedDevice);
                            break;
                        }
                    continue;
                }
            // The fixed path: a plain entry, or an "@module:n" entry's fallback while nothing is selected.
            CP::Target t;
            if (CP::fixedTarget (c, focus, t))
            {
                if (pinnedDevice && Modules::isLayeredParamId (c.param))
                    t.pinned = true;   // its one layer: no linked editing to B
                if (auto* p = apvts.getParameter (t.paramId))
                    moveControllerParam (*p, c.takeover, touch, from (c.takeover), nowFor (c.takeover), t.pinned);
            }
        }
    });
}

void SynthyProcessor::pollControllers()
{
    if (wrapperType == wrapperType_Standalone)
        swapMidiIntake();   // 22.20: the first tick takes the MIDI inputs over, by device
    restoreMarkedModule();
    // 22.23 (R2): a never-set mark a keyboard plays takes the other one's module - the one place
    // that seeds besides setControllerFrames (focus layer); not while the restore is pending.
    for (int s = 0; s < kMaxDevices; ++s)
        if (! deviceSlots[(size_t) s].freeing && slotActive[(size_t) s].load())
            if (const auto* profile = deviceProfile (s); profile != nullptr && profile->hasModuleTargets())
                seedControllerMark (markLayerFor (s));
    noteControllerMarks();   // a focus change moves which marks are drawn and where
    if (! devicesForTest)
    {
        // 22.20: a device whose keys the audio thread released frees its slot - a waiting one may take it.
        bool freed = false;
        for (int s = 0; s < kMaxDevices; ++s)
            freed = freed || (deviceSlots[(size_t) s].freeing && ! slotRelease[(size_t) s].load());
        if (freed)
            assignDeviceSlots();
    }
    if (++controllerTicks >= 60)   // ~2 s: a newly enabled input, an edited / added / deleted file
    {
        controllerTicks = 0;
        rescanControllers (false);
        if (padLedOut == nullptr && padLedsWanted())
            updatePadLedPort();   // 22.7: the port was missing or busy at the pick - try again
        if (mpkOut == nullptr && wrapperType == wrapperType_Standalone && mpkSlot() >= 0)
            updateMpkPort();      // 22.22: the same for the MPK's display
    }
    settlePicks();   // 22.9: every tick, also one without a message
    // 22.3: a pad hit selects its PERC lane (the grid and NOTE / AMP / PAN follow LANE). View
    // state, not automatable, not in presets; the sound never waited for this.
    if (const int lane = padLaneShown.exchange (-1); lane >= 0)
        if (auto* p = apvts.getParameter (Parameters::ID::percLane))
            if (juce::roundToInt (apvts.getRawParameterValue (Parameters::ID::percLane)->load()) != lane + 1)
            {
                p->beginChangeGesture();
                p->setValueNotifyingHost (p->convertTo0to1 ((float) (lane + 1)));
                p->endChangeGesture();
            }
    // 22.7: function-pad presses for the editor (it owns the STEP SEQ write cursor), and the pad
    // lights - every tick, whatever changed the state (mouse, keys, Shift + pads, a pad).
    for (size_t t = 0; t < fnPadHits.size(); ++t)
        fnPadRequests[t] += fnPadHits[t].exchange (0);
    // 22.13 / 22.22: ONE view per tick for both displays (here, after the last tick's devices and
    // before this tick's: a parameter written by a control is read on the next tick). No display
    // open: a move is no turn view when one opens.
    DisplayRows view;
    if (padLedOut != nullptr || mpkOut != nullptr)
        displayView (view);
    else
        turnMini.turnedId.clear(), turnMpk.turnedId.clear();
    paintPadLeds (view);
    paintMpk (view);
    // 22.20: every device through its own profile (one without profile: its bits are drained).
    for (int s = 0; s < kMaxDevices; ++s)
        if (deviceSlots[(size_t) s].name.isNotEmpty() && ! deviceSlots[(size_t) s].freeing)
            pollDevice (s);
    using CP = ControllerProfiles;
    // 22.6: tap tempo — every tap stamped since the last tick, in order; the last complete count
    // sets MASTER TEMPO. A ring the poll fell behind on keeps its newest kTapRing taps.
    if (const auto written = tapWritten.load(); written != tapRead)
    {
        if (written - tapRead > kTapRing)
            tapRead = written - kTapRing;
        double bpm = -1.0;
        auto* p = apvts.getParameter (Parameters::ID::syncTempo);
        const auto& range = p->getNormalisableRange();
        for (; tapRead != written; ++tapRead)
            if (const double b = CP::tapTempo (tapCount, tapTimes[tapRead % kTapRing].load(),
                                               juce::jmax (40.0, (double) range.start), juce::jmin (250.0, (double) range.end)); b > 0.0)
                bpm = b;
        if (bpm > 0.0 && std::abs (p->convertFrom0to1 (p->getValue()) - bpm) > 0.01)
            applyControllerValue (*p, p->convertTo0to1 ((float) bpm), false);
    }
}

// Story 22.6 — see the header. Message thread.
void SynthyProcessor::transportStop()
{
    stopSeqLatch();       // what SPACE does — the roots are remembered for Play
    holdPerc (true);      // PERC's STOP latch (the header button shows it)
    transportStops.fetch_add (1);   // the editor ends a step recording
}

void SynthyProcessor::transportPlay()
{
    holdPerc (false);     // released: PERC starts on step 1 (processBlock's rising edge), the figures with it
    for (auto& l : lanes)
    {
        if (! l.seqActive() || l.latchedRoot.load() >= 0)   // off, or already running
            continue;
        // A lane that stood still comes back in: on the drums' grid at once when they run (the
        // resume entry in laneInput), with them on their downbeat when they start here. No requantize flag - set after the root, a block in between
        // would take the entry and the flag would then restart the figure a pattern late.
        if (const int r = l.resumeRoot.load(); r >= 0)
            resumeSeqLatch (l.index, r);
    }
}

// Story 22.25 — see the header. sounding() is 'latched', so a figure waiting for its entry counts.
bool SynthyProcessor::transportRunning (int lane) const
{
    const auto& l = lanes[(size_t) (lane & 1)];
    return l.sounding() || l.recordArmed.load();
}

// Story 22.21 — see the header. The function pads' "Playing" (getFunctionPadState) plus an armed
// recording: STOP/PLAY then stops and ends it, as the MiniLab's STOP does. PERC live recording
// implies PERC on and not held (setPercRecording), so it needs no term of its own.
bool SynthyProcessor::transportRunning() const
{
    if (*apvts.getRawParameterValue (Parameters::ID::percOn) > 0.5f && ! percHeld.load())
        return true;
    for (const auto& l : lanes)
        if (l.sounding() || l.recordArmed.load())
            return true;
    return false;
}

// Story 22.7 — see the header. Message thread.
ControllerProfiles::PadState SynthyProcessor::getFunctionPadState (ControllerProfiles::PadTarget target) const
{
    using CP = ControllerProfiles;
    // 22.26: PERC's two pads read the one PERC; a target is never guessed onto a lane.
    const int lane = CP::padSeqLane (target);
    if (lane < 0)
        return CP::padState (*apvts.getRawParameterValue (Parameters::ID::percOn) > 0.5f, percRecording.load(), ! percHeld.load());
    const auto& l = lanes[(size_t) lane];
    return CP::padState (l.seqActive(), l.recordArmed.load(), l.sounding());
}

// The pad lights' port: the output whose name holds the active profile's "match" (the port named
// like an enabled input first), only while that profile has "padLeds" and function pads. Runs on
// every re-pick (an input came or went, the folder changed, a hand pick). No port: nothing is
// painted, the pads still act.
// 22.20: the lights, the display and the mode SysEx belong to ONE device - the first enabled one
// whose profile carries "padLeds".
int SynthyProcessor::padLedSlot() const
{
    for (int s = 0; s < kMaxDevices; ++s)
        if (! deviceSlots[(size_t) s].freeing && slotActive[(size_t) s].load())
            if (const auto* profile = deviceProfile (s); profile != nullptr && profile->minilab3Leds && profile->match.isNotEmpty())
                return s;
    return -1;
}

bool SynthyProcessor::padLedsWanted() const
{
    // 22.13: the display needs the port as well - pads are not required.
    return wrapperType == wrapperType_Standalone && padLedSlot() >= 0;
}

bool SynthyProcessor::padLightsWanted() const
{
    const auto* profile = deviceProfile (padLedSlot());
    return padLedsWanted() && profile != nullptr && profile->drumChannel > 0 && ! profile->pads.empty();
}

void SynthyProcessor::updatePadLedPort()
{
    if (wrapperType != wrapperType_Standalone || midiOutForbiddenForTest())
        return;   // never MIDI out in a DAW, and never from JASS_Render (9.6: also not from its standalone rig)
    const int painter = padLedSlot();
    padLedSlotRT.store (painter);
    const auto* profile = deviceProfile (painter);
    const auto outputs = juce::MidiOutput::getAvailableDevices();
    juce::String want, wantName;
    bool namedLikeInput = false;
    if (padLedsWanted())
    {
        auto squash = [] (const juce::String& s) { return s.removeCharacters (" ").toLowerCase(); };
        const auto m = squash (profile->match);
        for (const auto& d : outputs)
            if (squash (d.name).contains (m))
            {
                if (want.isEmpty())
                {
                    want = d.identifier;
                    wantName = d.name;
                }
                if (d.name == deviceSlots[(size_t) painter].name)   // 22.20: the port named like the painting device
                {
                    want = d.identifier;
                    wantName = d.name;
                    namedLikeInput = true;
                    break;
                }
            }
        if (want.isEmpty())
        { DBG ("Pad lights: no MIDI output holds '" << profile->match << "', nothing painted"); }
    }
    if (padLedOut != nullptr && want == padLedOutId)
        return;
    if (padLedOut == nullptr && want.isEmpty())
        return;
    bool stillThere = false;
    for (const auto& d : outputs)
        stillThere = stillThere || d.identifier == padLedOutId;
    if (! stillThere)
        padLedOut.reset();   // unplugged: nobody to say goodbye to
    closePadLeds();
    if (want.isEmpty())
        return;
    padLedOut = juce::MidiOutput::openDevice (want);
    if (padLedOut == nullptr)
    {
        DBG ("Pad lights: output '" << wantName << "' did not open (another program may hold it), nothing painted");
        return;
    }
    DBG ("Pad lights: output '" << wantName << "' opened ("
         << (namedLikeInput ? "named like an enabled input" : "the first output holding the profile's match") << ")");
    padLedOutId = want;
    sendPadLedConnect();
    padLedShown.fill (-1);   // paint everything on the next poll
    displayKnown = false;    // 22.13: and write the display
    padLedMode.store (-1);   // not known for this port yet: paint, and ask on the next poll
    padLedModeSeen = -1;
    padLedQueryTicks = 29;
}

void SynthyProcessor::sendPadLedConnect()
{
    const auto hello = ControllerProfiles::minilab3Connect (true);
    padLedOut->sendMessageNow (juce::MidiMessage (hello.data(), (int) hello.size()));
}

void SynthyProcessor::paintPadLeds (const DisplayRows& view)
{
    using CP = ControllerProfiles;
    // A program change on the device repaints its own colours (and may leave DAW-connect mode):
    // connect again and paint ours at once, and once more shortly after (~0.3 s), in case the
    // device finished after its report.
    bool reconnect = false;
    if (padLedRepaint.exchange (false))
    {
        reconnect = true;
        padLedRepaintTicks = 10;
    }
    else if (padLedRepaintTicks > 0 && --padLedRepaintTicks == 0)
        reconnect = true;
    if (padLedOut == nullptr)
        return;
    // 22.13: the display's view this tick (pollControllers made it) - also in the ARTURIA program,
    // so a turn view times out there too and the DAW program comes back on the current view.
    juce::String line1 = view.line1, line2 = view.line2;
    // The DAW program's own report is unreliable: ask the device its mode about once a second.
    // ARTURIA (0): colours are ignored - send none, repaint when it is back. DAW (1) newly, or
    // with colours not shown yet: connect again and repaint all eight.
    if (++padLedQueryTicks >= 30)
    {
        padLedQueryTicks = 0;
        const auto ask = ControllerProfiles::minilab3ModeQuery();
        padLedOut->sendMessageNow (juce::MidiMessage (ask.data(), (int) ask.size()));
    }
    const int mode = padLedMode.load();
    const bool modeChanged = mode != padLedModeSeen;
    padLedModeSeen = mode;
    if (mode == 0)
    {
        padLedShown.fill (-1);
        displayKnown = false;   // 22.13: nothing is sent in ARTURIA; back in DAW the view goes out again
        return;
    }
    const bool lights = padLightsWanted();
    if (mode == 1 && (modeChanged || (lights && std::find (padLedShown.begin(), padLedShown.end(), -1) != padLedShown.end())))
        reconnect = true;
    if (reconnect)
    {
        sendPadLedConnect();
        padLedShown.fill (-1);
        displayKnown = false;
    }
    if (lights)
    {
        const auto* profile = deviceProfile (padLedSlot());
        const auto colours = CP::ledColours (profile->pads, [this] (CP::PadTarget t) { return getFunctionPadState (t); });
        for (const int i : CP::ledsToSend (colours, padLedShown))
        {
            const auto bytes = CP::minilab3PadColour (CP::kLedFirstId + i, colours[(size_t) i]);
            padLedOut->sendMessageNow (juce::MidiMessage (bytes.data(), (int) bytes.size()));
        }
    }
    // 22.13: the display, only when its text changed (or nothing is known about the screen).
    line1 = CP::displayText (line1, CP::kDisplayLine1Max);
    line2 = CP::displayText (line2, CP::kDisplayLine2Max);
    if (! displayKnown || line1 != displayShown1 || line2 != displayShown2)
    {
        const auto bytes = CP::minilab3Screen (line1, line2);
        padLedOut->sendMessageNow (juce::MidiMessage (bytes.data(), (int) bytes.size()));
        displayShown1 = line1;
        displayShown2 = line2;
        displayKnown = true;
    }
}

// Story 22.13 — the display's view: while a control moves a parameter (and ~1.5 s after its last
// move) that parameter's caption and value as the rack shows them, else the marked module.
// 22.22: the same view as the MPK's three rows - turn: module / caption / value (no bar); rest:
// module / bank / empty.
void SynthyProcessor::displayView (DisplayRows& view)
{
    using CP = ControllerProfiles;
    const int miniSlot = padLedSlot(), mpkS = mpkSlot();
    // 22.23: a module or bank change of a display's OWN mark (its slot's mark layer, R8) shows the
    // new rest view at once; the other keyboard's knob 8 does not cut its turn view.
    auto markChanged = [this] (std::array<int, 2>& seen, int slot)
    {
        const int l = markLayerFor (slot);
        const std::array<int, 2> now { l, markRevision[(size_t) l] };
        const bool changed = now != seen;
        seen = now;
        return changed;
    };
    if (markChanged (displayMarkMini, miniSlot)) turnMini.ticks = 0;
    if (markChanged (displayMarkMpk, mpkS))      turnMpk.ticks = 0;
    // Rest: the marked module, its layer letter the one the display's OWN knobs move (a keyboard
    // pinned to B moves B's twin - maintainer 2026-12-14: "OSC 1 A" at rest, "OSC 1 B" once turned).
    auto restTitle = [this] (juce::String title, int slot)
    {
        if (juce::isPositiveAndBelow (slot, kMaxDevices))
            if (const int pin = deviceSlots[(size_t) slot].layer; pin == kPinA || pin == kPinB)
                for (const char* s : { " A+B", " A", " B" })
                    if (title.endsWith (s))
                        return title.dropLastCharacters ((int) std::strlen (s)) + (pin == kPinB ? " B" : " A");
        return title;
    };
    // 22.23: each display at rest shows ITS slot's mark (inactive / unset: the hint).
    auto rest = [&] (int slot, juce::String& line1, juce::String& line2)
    {
        const int ml = markLayerFor (slot);
        if (const auto* f = selectedControllerFrame (ml))
        {
            const int banks = controllerBankCount (*f);
            line1 = restTitle (f->title.isNotEmpty() ? f->title : f->entryId, slot);
            line2 = banks > 1 ? "Bank " + juce::String (selectedControllerBank (ml, *f) + 1) + "/" + juce::String (banks) : juce::String();
        }
        else
        {
            line1 = "JASS";
            line2 = "Knob 8: module";
        }
    };
    rest (miniSlot, view.line1, view.line2);
    {
        juce::String r0, r1;
        rest (mpkS, r0, r1);
        view.mpk = { r0, r1, {} };
    }
    // Turn: each display shows only what ITS device turned (maintainer 2026-12-14: the MiniLab's
    // display followed the MPK's knobs). ~1.5 s after the last move, then the rest view.
    auto turned = [this] (DisplayTurn& t, juce::String& caption, juce::String& text, float& bar01)
    {
        if (t.turnedId.isNotEmpty())
        {
            t.param = t.turnedId;
            t.pinned = t.turnedPinned;
            t.turnedId.clear();
            t.ticks = kDisplayTurnTicks;
        }
        if (t.ticks <= 0)
            return false;
        --t.ticks;
        bool found = controllerReadout != nullptr && controllerReadout (t.param, caption, text, bar01);
        if (! found)
            if (auto* p = apvts.getParameter (t.param))
            {
                // Not on screen: the parameter's own name and text.
                caption = p->getName (CP::kDisplayLine1Max);
                text = p->getCurrentValueAsText();
                bar01 = (! p->isDiscrete() && ! p->isBoolean()) ? p->getValue() : -1.0f;
                found = true;
            }
        if (! found)
        {
            t.ticks = 0;
            return false;
        }
        if (caption.trim().isEmpty())
            if (auto* p = apvts.getParameter (t.param))
                caption = p->getName (CP::kDisplayLine1Max);
        return true;
    };
    {
        juce::String caption, text;
        float bar01 = -1.0f;
        if (turned (turnMini, caption, text, bar01))
        {
            view.line1 = caption;
            view.line2 = CP::displayValueLine (text, bar01);
        }
    }
    {
        juce::String caption, text;
        float bar01 = -1.0f;
        if (turned (turnMpk, caption, text, bar01))
        {
            const auto module = turnedModuleTitle (turnMpk.param, turnMpk.pinned, mpkS);
            view.mpk = { module.isNotEmpty() ? module : juce::String ("JASS"), caption, text };
        }
    }
}

// Story 22.22: the module a turned parameter belongs to, as the MPK's row 0 shows it - the marked
// module's title (else the first frame on screen holding it, by its layer twin too), its layer
// letter taken from the parameter: a B id = " B"; an A id written for its one layer = " A", else
// the frame's own suffix (" A", " A+B"; " A" on a B frame). "" = no module holds it (TEMPO).
juce::String SynthyProcessor::turnedModuleTitle (const juce::String& paramId, bool pinned, int slot) const
{
    const juce::String bp (Modules::kLayerBPrefix);
    const bool isB = paramId.startsWith (bp) && Modules::isLayeredParamId (paramId.substring (bp.length()));
    const auto base = [&bp] (const juce::String& id)
    { return id.startsWith (bp) && Modules::isLayeredParamId (id.substring (bp.length())) ? id.substring (bp.length()) : id; };
    const auto wanted = base (paramId);
    const auto holds = [&] (const ControllerFrame& f)
    {
        if (f.enableParam.isNotEmpty() && base (f.enableParam) == wanted)
            return true;
        for (const auto& c : f.controls)
            if (base (c.paramId) == wanted)
                return true;
        return false;
    };
    const ControllerFrame* hit = nullptr;
    if (const auto* sel = selectedControllerFrame (markLayerFor (slot)); sel != nullptr && holds (*sel))
        hit = sel;
    for (size_t i = 0; hit == nullptr && i < controllerFrames.size(); ++i)
        if (holds (controllerFrames[i]))
            hit = &controllerFrames[i];
    if (hit == nullptr)
        return {};
    auto title = hit->title.isNotEmpty() ? hit->title : hit->entryId;
    const bool layered = isB || Modules::isLayeredParamId (paramId);
    if (! layered)
        return title;
    juce::String suffix;
    for (const char* s : { " A+B", " A", " B" })
        if (title.endsWith (s)) { suffix = s; break; }
    if (suffix.isEmpty())
        return title;
    title = title.dropLastCharacters (suffix.length());
    if (isB)                                       return title + " B";
    if (pinned || suffix == " B")                return title + " A";
    return title + suffix;
}

//==================================================================================================
// Story 22.22 — the MPK Mini IV's display (standalone only).

int SynthyProcessor::mpkSlot() const
{
    auto squash = [] (const juce::String& s) { return s.removeCharacters (" ").toLowerCase(); };
    for (int s = 0; s < kMaxDevices; ++s)
        if (! deviceSlots[(size_t) s].freeing && slotActive[(size_t) s].load())
            if (const auto* profile = deviceProfile (s); profile != nullptr && profile->mpkDisplay && profile->match.isNotEmpty()
                                                         && profile->displayPort.isNotEmpty()
                                                         && squash (deviceSlots[(size_t) s].name).contains (squash (profile->displayPort)))
                return s;
    return -1;
}

// Open / close as the feed slot and the outputs need; runs beside updatePadLedPort. The output is the
// one whose name holds the profile's "match" and "displayPort" (the one named like the feed slot's
// input first). Opening switches the device to DAW mode and takes its screen (next paint).
void SynthyProcessor::updateMpkPort()
{
    if (wrapperType != wrapperType_Standalone || midiOutForbiddenForTest())
        return;   // never MIDI out in a DAW, and never from JASS_Render (9.6: also not from its standalone rig)
    const int slot = mpkSlot();
    const auto* profile = deviceProfile (slot);
    const auto outputs = juce::MidiOutput::getAvailableDevices();
    juce::String want, wantName;
    if (profile != nullptr)
    {
        auto squash = [] (const juce::String& s) { return s.removeCharacters (" ").toLowerCase(); };
        const auto m = squash (profile->match), port = squash (profile->displayPort);
        for (const auto& d : outputs)
            if (const auto n = squash (d.name); n.contains (m) && n.contains (port))
            {
                if (want.isEmpty() || d.name == deviceSlots[(size_t) slot].name)
                {
                    want = d.identifier;
                    wantName = d.name;
                }
                if (d.name == deviceSlots[(size_t) slot].name)
                    break;
            }
        if (want.isEmpty())
        { DBG ("MPK display: no MIDI output holds '" << profile->match << "' and '" << profile->displayPort << "'"); }
    }
    // The feed slot's input changed (a re-plug, another port): mode, owner and screen again.
    const auto feedName = slot >= 0 ? deviceSlots[(size_t) slot].name : juce::String();
    const bool feedChanged = slot != mpkFeedSlot || feedName != mpkFeedName;
    mpkFeedSlot = slot;
    mpkFeedName = feedName;
    if (mpkOut != nullptr && want == mpkOutId)
    {
        if (feedChanged)
            mpkReassert = true;
        return;
    }
    if (mpkOut == nullptr && want.isEmpty())
        return;
    closeMpk();
    if (want.isEmpty())
        return;
    mpkOut = juce::MidiOutput::openDevice (want);
    if (mpkOut == nullptr)
    {
        DBG ("MPK display: output '" << wantName << "' did not open (another program may hold it)");
        return;
    }
    DBG ("MPK display: output '" << wantName << "' opened");
    mpkOutId = want;
    if (! mpkIdMade)
    {
        auto& rnd = juce::Random::getSystemRandom();
        for (auto& b : mpkId)
            b = (juce::uint8) rnd.nextInt (128);
        mpkIdMade = true;
    }
    mpkScreen = {};
    mpkReassert = true;
}

// One tick: the reports capture saw on any slot with the display, then what mpkFrame says.
void SynthyProcessor::paintMpk (const DisplayRows& view)
{
    if (mpkOut == nullptr)
        return;
    ControllerProfiles::MpkTick tick;
    tick.assertAll = std::exchange (mpkReassert, false);
    for (auto& dc : devCap)
        if (dc.mpkDisplay.load())
        {
            tick.full = dc.mpkResend.exchange (false) || tick.full;
            tick.query = dc.mpkQuery.exchange (false) || tick.query;
            tick.pluginMode = tick.pluginMode || dc.mpkMode.load() == 1;
        }
    for (const auto& bytes : ControllerProfiles::mpkFrame (view.mpk, mpkScreen, tick, mpkId))
        mpkOut->sendMessageNow (juce::MidiMessage (bytes.data(), (int) bytes.size()));
}

// The screen back to the device (owner 00) if its port is still there; nothing to a vanished port.
// The device stays in DAW mode (maintainer 2026-12-14).
void SynthyProcessor::closeMpk()
{
    if (mpkOut != nullptr)
    {
        bool stillThere = false;
        for (const auto& d : juce::MidiOutput::getAvailableDevices())
            stillThere = stillThere || d.identifier == mpkOutId;
        if (stillThere)
        {
            const auto bye = ControllerProfiles::mpkScreenOwner (false, mpkId);
            mpkOut->sendMessageNow (juce::MidiMessage (bye.data(), (int) bye.size()));
        }
    }
    mpkOut.reset();
    mpkOutId.clear();
    mpkScreen = {};
}

void SynthyProcessor::closePadLeds()
{
    if (padLedOut != nullptr)
    {
        // 22.13: a blank screen first - after the disconnect the device takes its own screen back.
        // The ARTURIA program gets nothing.
        if (padLedMode.load() != 0)
        {
            const auto blank = ControllerProfiles::minilab3Screen ({}, {});
            padLedOut->sendMessageNow (juce::MidiMessage (blank.data(), (int) blank.size()));
        }
        const auto bye = ControllerProfiles::minilab3Connect (false);
        padLedOut->sendMessageNow (juce::MidiMessage (bye.data(), (int) bye.size()));
    }
    padLedOut.reset();
    padLedOutId.clear();
    padLedShown.fill (-1);
    displayKnown = false;
}

void SynthyProcessor::runControllersForTest (std::vector<ControllerProfiles::Profile> profiles, const juce::MidiBuffer& midi)
{
    // 22.20: device 0, following, with profiles[0] (none if empty); its positions and Shift stay
    // from one call to the next, as a connected device's would.
    controllerProfiles = std::move (profiles);
    devicesForTest = true;
    for (auto& ds : deviceSlots)   // indices into the old list are gone
        if (! juce::isPositiveAndBelow (ds.profile, (int) controllerProfiles.size()))
            ds.profile = -1;
    auto& ds = deviceSlots[0];
    const bool wasActive = slotActive[0].load() && ! ds.freeing;
    ds.name = "test device 0";
    ds.freeing = false;
    ds.profile = controllerProfiles.empty() ? -1 : 0;
    if (! wasActive)
        controllerInputsChanged (0);
    publishDevice (0);
    slotActive[0].store (true);
    publishPins();
    if (! controllerProfileSelectsModules())
        clearControllerSelection();
    captureControllers (midi, 0);
    controllerTicks = 0;   // no folder rescan inside the test
    pollControllers();
}

juce::StringArray SynthyProcessor::getControllerProfileNames() const
{
    juce::StringArray names;
    for (const auto& p : controllerProfiles)
        names.add (p.name);
    return names;
}
