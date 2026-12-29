// JASS_Render — headless offline renderer for null tests (Story 21.4, S0 of AD-16).
//
//   JASS_Render.exe <preset.jass> <out.wav> [seconds] [options]
//   (preset "init" = the Init patch, as RESET leaves it — both layers)
//
//   --b <preset.jass>   AD-16 (21.5): load that preset's patch into layer B and turn B on (LAYER)
//   --split <note>      SPLIT at <note> instead of LAYER (below → B)
//   --solo a|b          mute the other layer (its LEVEL to 0) — compare one engine alone
//   --roundtrip         after loading: preset (toVar → applyVar) and DAW state (get/setState) into a
//                       fresh processor; every parameter must come back identical (exit 3 if not)
//   --note <n>          play only note n (held 0.35 s, three times) instead of the fixed script
//   JASS_Render.exe --selftest   router / Split filter / pattern channel / layer-B preset checks,
//                                control channel commands (19.1), SuperSaw curves + lines (21.10)
//                                OSC wave view render + modulation mapping (21.12), OSC DUAL (21.2)
//                                (run from the repo root: it reads DemoPresets), exit 4 on a failure
//   --over-init         start from Init, then load as the app does with A+B lit (the whole file)
//   --save <file.jass>  write the loaded state back as a preset (round-trip a file byte for byte)
//
// Loads ONE preset through the normal PresetIO path into a fresh processor, waits for the sample
// sets the preset asks for, renders a fixed MIDI script at 48 kHz in 512-sample blocks and writes
// a 32-bit float stereo WAV. One preset per process on purpose: random sources seed from
// process-wide instance counters (LFO.h), so a fresh process per file is what makes two builds
// comparable sample for sample. Compare two output folders with tools/rig/nulltest.py.
//
// The processor runs with an undefined wrapper type, i.e. the host path: it never reads or writes
// the standalone LiveState, never runs the startup preset conversion, and starts from Init before
// the preset lands. A preset older than the current format is migrated IN PLACE by PresetIO (with
// a backup) — the driver therefore hands in copies, never the user's files.

#include <JuceHeader.h>
#include <set>
#include <tuple>
#include <thread>
#include "../PluginProcessor.h"
#include "../Audio/PresetIO.h"
#include "../Audio/SeqMidiIO.h"   // review group 2: MIDI import / export per lane
#include "../Audio/ControllerProfiles.h"   // Story 22.1: controllerChecks
#include "../Modules/AllModules.h"         // Story 22.5: countable controls of real module descriptors
#include "../UI/rack/ModuleFrame.h"        // Story 16.4: the selected-lane knob rebinds
#include "../UI/rack/ActiveRules.h"        // activeRuleChecks: the editor's greying rules
#include "../UI/rack/SearchList.h"         // Story 7.10: the search list
#include "../Modules/ModuleBuild.h"        // Story 2.5: the generic path, asked without an editor
#include "../Modules/KarplusPort.h"
#include "../Modules/LayersPort.h"
#include "../Modules/PresetBankPort.h"
#include "../Modules/CapturePort.h"
#include "../Modules/KeyboardPort.h"
#include "../UI/rack/DescriptorDump.h"     // Story 2.5: --dump-rack
#include <complex>
#include "../Control/ControlChannel.h"      // Story 19.1: controlChecks
#include "../Control/ControlCommands.h"
#include "../UI/PluginEditor.h"          // Story 21.12: OscWaveDisplay (the wave view's feed mapping)
#include "EditorDriver.h"                // Story 9.6: the selftest plays the editor

namespace
{
    constexpr double kSampleRate = 48000.0;
    constexpr int    kBlock      = 512;

    struct Ev { double t; int note; float vel; bool on; };

    // The fixed MIDI script. Covers: a single note, a chord starting mid-block, more notes than
    // voices (stealing), a long silence (voices go idle, then a voice is re-used), legato steps
    // (glide), and velocity spread. Times in seconds; channel 1.
    std::vector<Ev> midiScript (int singleNote = -1)
    {
        std::vector<Ev> e;
        auto note = [&e] (double on, double off, int n, float v) { e.push_back ({ on, n, v, true }); e.push_back ({ off, n, 0.0f, false }); };
        if (singleNote >= 0)   // --note: one note, held 0.35 s, three times (a bass hit to measure)
        {
            for (int i = 0; i < 3; ++i)
                note (0.10 + i * 1.0, 0.45 + i * 1.0, singleNote, 0.80f);
            return e;
        }
        note (0.10, 0.90, 60, 0.80f);                                   // single note
        note (1.0047, 2.20, 48, 0.60f); note (1.0047, 2.20, 52, 0.70f); // chord, mid-block start
        note (1.0047, 2.20, 55, 0.90f);
        for (int i = 0; i < 11; ++i)                                    // 11 staggered notes > 8 voices
            note (2.50 + i * 0.05, 4.20, 50 + i * 3, 0.30f + 0.06f * (float) i);
        note (6.50, 7.30, 69, 1.00f);                                   // re-used after a long idle
        for (int i = 0; i < 8; ++i)                                     // legato line (glide)
            note (7.80 + i * 0.12, 7.80 + i * 0.12 + 0.14, 57 + ((i * 5) % 12), 0.75f);
        std::stable_sort (e.begin(), e.end(), [] (const Ev& a, const Ev& b) { return a.t < b.t; });
        return e;
    }

    struct Options
    {
        double     seconds = 10.0;
        juce::File layerB;           // empty = B stays as the preset left it
        int        split   = -1;     // -1 = LAYER
        int        solo    = 0;      // 0 = both, 1 = A only, 2 = B only
        bool       roundtrip = false;
        juce::File saveTo;
        bool       overInit = false; // load like the app with A+B lit, on top of Init (LoadScope::Whole)
        int        note     = -1;    // --note: play only this note instead of the fixed script
        juce::File notes;            // --notes: a text file, one note per line: <on s> <off s> <note> <velocity 0..1>
    };

    void setParam (SynthyProcessor& p, const juce::String& id, float raw)
    {
        if (auto* prm = p.getAPVTS().getParameter (id))
            prm->setValueNotifyingHost (prm->convertTo0to1 (raw));
    }

    // A MOD MATRIX slot whose MODULE is Off is factory state: the preset leaves it out on purpose
    // and the survivors compact upward on reload (PresetIO), so its other fields do not round-trip.
    bool isUnusedMatrixSlotParam (SynthyProcessor& p, const juce::String& id)
    {
        const juce::String bp (Modules::kLayerBPrefix);
        const juce::String prefix = id.startsWith (bp + "modSlot") ? bp : juce::String();
        const auto rest = id.substring (prefix.length());
        if (! rest.startsWith ("modSlot")) return false;
        const int n = rest.substring (7).getIntValue();
        if (n < 1) return false;
        auto* module = p.getAPVTS().getRawParameterValue (prefix + "modSlot" + juce::String (n) + "Module");
        return module != nullptr && *module < 0.5f;
    }

    // Every parameter of `b` equals `a`'s (by id). Returns the number of mismatches, prints a few.
    int compareParams (SynthyProcessor& a, SynthyProcessor& b, const char* what)
    {
        int bad = 0;
        for (auto* p : a.getParameters())
            if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (p); rp != nullptr && ! isUnusedMatrixSlotParam (a, rp->paramID))
                if (auto* q = b.getAPVTS().getParameter (rp->paramID); q == nullptr || q->getValue() != rp->getValue())
                {
                    if (bad++ < 5)
                        std::cerr << "  " << what << " mismatch: " << rp->paramID << " " << rp->getValue()
                                  << " vs " << (q != nullptr ? q->getValue() : -1.0f) << std::endl;
                }
        return bad;
    }

    class Job : private juce::Timer
    {
    public:
        Job (juce::File presetIn, juce::File wavOut, Options o)
            : preset (std::move (presetIn)), out (std::move (wavOut)), opt (std::move (o)), seconds (opt.seconds)
        {
            juce::PluginHostType::jucePlugInClientCurrentWrapperType = juce::AudioProcessor::wrapperType_Undefined;
            proc = std::make_unique<SynthyProcessor>();
            proc->setRateAndBufferSizeDetails (kSampleRate, kBlock);
            proc->prepareToPlay (kSampleRate, kBlock);

            if (preset.getFileName() == "init")   // the Init patch itself (RESET), no file
                proc->resetToDefault();
            else if (opt.overInit)
            {
                proc->resetToDefault();
                if (! PresetIO::loadPreset (proc->getAPVTS(), preset, PresetIO::LoadScope::Whole).ok)
                { fail ("cannot load preset " + preset.getFullPathName()); return; }
            }
            else if (const auto res = PresetIO::loadFromFile (proc->getAPVTS(), preset); ! res.ok)
            { fail ("cannot load preset " + preset.getFullPathName()); return; }
            if (opt.layerB != juce::File())
            {
                if (! PresetIO::loadIntoLayerB (proc->getAPVTS(), opt.layerB).ok)
                { fail ("cannot load into layer B (format older than current?) " + opt.layerB.getFullPathName()); return; }
                setParam (*proc, Parameters::ID::layerFocus, 2.0f);   // A+B: both play
            }
            if (opt.split >= 0)
            {
                setParam (*proc, Parameters::ID::layerMode, 2.0f);   // SPLIT
                setParam (*proc, Parameters::ID::splitNote, (float) opt.split);
            }
            if (opt.solo == 1) setParam (*proc, Parameters::ID::layerBLevel, 0.0f);
            if (opt.solo == 2) setParam (*proc, Parameters::ID::layerALevel, 0.0f);
            proc->requestGlobalLfoRearm();          // what the editor does after a load (20.1)
            started = juce::Time::getMillisecondCounterHiRes();
            startTimer (50);
        }

        int exitCode = 0;

    private:
        void fail (const juce::String& msg)
        {
            std::cerr << "JASS_Render: " << msg << std::endl;
            exitCode = 1;
            juce::MessageManager::getInstance()->stopDispatchLoop();
        }

        void timerCallback() override
        {
            auto& h = PresetIO::hooks (proc->getAPVTS());
            const bool pending = h.pendingSamplerSetName.isNotEmpty() || h.pendingPercKitName.isNotEmpty()
                              || h.pendingBSamplerSetName.isNotEmpty();
            if (pending && juce::Time::getMillisecondCounterHiRes() - started < 180000.0)
                return;                              // sample sets still arriving
            stopTimer();
            if (pending)
                std::cerr << "JASS_Render: warning, sample set still pending after 180 s" << std::endl;
            if (opt.saveTo != juce::File())
                PresetIO::saveToFile (proc->getAPVTS(), opt.saveTo, PresetIO::nameFromFile (preset));
            if (opt.roundtrip)
                roundtrip();
            render();
            juce::MessageManager::getInstance()->stopDispatchLoop();
        }

        // AC 2 of Story 21.5: the state survives a preset and a DAW-state round trip, layer B included.
        void roundtrip()
        {
            auto& a = proc->getAPVTS();
            int bad = 0;
            {
                auto fresh = std::make_unique<SynthyProcessor>();
                const auto json = juce::JSON::toString (PresetIO::toVar (a, "rt"), false, 12);
                PresetIO::applyVar (fresh->getAPVTS(), juce::JSON::parse (json));
                bad += compareParams (*proc, *fresh, "preset");
            }
            {
                auto fresh = std::make_unique<SynthyProcessor>();
                juce::MemoryBlock state;
                proc->getStateInformation (state);
                fresh->setStateInformation (state.getData(), (int) state.getSize());
                bad += compareParams (*proc, *fresh, "daw-state");
            }
            std::cout << "roundtrip " << (bad == 0 ? "ok" : "FAILED") << " (" << bad << " mismatches)" << std::endl;
            if (bad != 0) exitCode = 3;
        }

        void render()
        {
            auto script = midiScript (opt.note);
            if (opt.notes != juce::File())   // a listening example's own notes ('#' starts a comment)
            {
                script.clear();
                for (const auto& line : juce::StringArray::fromLines (opt.notes.loadFileAsString()))
                {
                    juce::StringArray t;
                    t.addTokens (line.upToFirstOccurrenceOf ("#", false, false), " \t", "");
                    t.removeEmptyStrings();
                    if (t.size() < 4) continue;
                    script.push_back ({ t[0].getDoubleValue(), t[2].getIntValue(), t[3].getFloatValue(), true });
                    script.push_back ({ t[1].getDoubleValue(), t[2].getIntValue(), 0.0f, false });
                }
                std::stable_sort (script.begin(), script.end(), [] (const Ev& a, const Ev& b) { return a.t < b.t; });
            }
            const int total = (int) std::ceil (seconds * kSampleRate);
            juce::AudioBuffer<float> all (2, total);
            all.clear();
            juce::AudioBuffer<float> block (2, kBlock);
            juce::MidiBuffer midi;
            size_t next = 0;
            const double t0 = juce::Time::getMillisecondCounterHiRes();
            for (int pos = 0; pos < total; pos += kBlock)
            {
                const int n = std::min (kBlock, total - pos);
                block.setSize (2, n, false, false, true);
                block.clear();
                midi.clear();
                while (next < script.size())
                {
                    const auto s = (int) std::llround (script[next].t * kSampleRate);
                    if (s >= pos + n) break;
                    const auto& ev = script[next++];
                    midi.addEvent (ev.on ? juce::MidiMessage::noteOn (1, ev.note, ev.vel)
                                         : juce::MidiMessage::noteOff (1, ev.note), juce::jmax (0, s - pos));
                }
                proc->processBlock (block, midi);
                for (int c = 0; c < 2; ++c)
                    all.copyFrom (c, pos, block, c, 0, n);
            }
            const double renderMs = juce::Time::getMillisecondCounterHiRes() - t0;   // CPU hint, not part of the null

            out.deleteFile();
            std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (out);
            juce::WavAudioFormat wav;
            auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions{}
                                                           .withSampleRate (kSampleRate)
                                                           .withNumChannels (2)
                                                           .withBitsPerSample (32)
                                                           .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
            if (writer == nullptr) { fail ("cannot write " + out.getFullPathName()); return; }
            writer->writeFromAudioSampleBuffer (all, 0, total);
            std::cout << out.getFileName() << "  peak " << juce::Decibels::gainToDecibels (all.getMagnitude (0, total), -200.0f)
                      << " dBFS  render " << juce::String (renderMs, 0) << " ms" << std::endl;
        }

        juce::File preset, out;
        Options opt;
        double seconds;
        double started = 0.0;
        std::unique_ptr<SynthyProcessor> proc;
    };
}

namespace
{
    // --selftest (code review 2026-11-18): the routing the null test cannot see — all 24 presets
    // are Single / layer A, so the router, the Split key filter and the pattern channel never run
    // there. Asserts destinations and "no key left down"; every check runs, exit 4 if any failed.
    int fails = 0;
    void expect (bool ok, const char* what)
    {
        std::cout << (ok ? "  ok    " : "  FAIL  ") << what << std::endl;
        if (! ok) ++fails;
    }

    // "1011": which parts of a combined check held - printed behind its text, so a FAIL names its part.
    juce::String bits (std::initializer_list<bool> parts)
    {
        juce::String out;
        for (const bool b : parts) out << (b ? "1" : "0");
        return out;
    }

    void routerChecks()
    {
        std::cout << "LayerRouter" << std::endl;
        LayerRouter r;
        LayerRouter::Settings s;
        s.playA = s.playB = true; s.split = true; s.splitNote = 60;
        s.patternChannelA = SynthyProcessor::kPatternChannel;
        s.patternChannelB = SynthyProcessor::kPatternChannelB;
        s.droneChannel = SynthyProcessor::kDroneChannel; s.auditionChannel = SynthyProcessor::kAuditionChannel;
        juce::MidiBuffer in, a, b;
        auto one = [&] (const juce::MidiMessage& m) { in.clear(); in.addEvent (m, 0); r.route (in, a, b, s); };
        one (juce::MidiMessage::noteOn (1, 59, 0.8f));  expect (b.getNumEvents() == 1 && a.getNumEvents() == 0, "split 60: key 59 -> B only");
        one (juce::MidiMessage::noteOn (1, 60, 0.8f));  expect (a.getNumEvents() == 1 && b.getNumEvents() == 0, "split 60: key 60 -> A only");
        s.splitNote = 40;   // the split moves while both keys are held
        one (juce::MidiMessage::noteOff (1, 59));       expect (b.getNumEvents() == 1 && a.getNumEvents() == 0, "split moved: 59's note-off still -> B");
        one (juce::MidiMessage::noteOff (1, 60));       expect (a.getNumEvents() == 1 && b.getNumEvents() == 0, "split moved: 60's note-off still -> A");
        s.splitNote = 60;
        one (juce::MidiMessage::noteOn (SynthyProcessor::kPatternChannelB, 84, 0.8f));
        expect (b.getNumEvents() == 1 && a.getNumEvents() == 0, "B's pattern note 84 (above the split) -> B only");
        one (juce::MidiMessage::noteOn (SynthyProcessor::kPatternChannel, 36, 0.8f));
        expect (a.getNumEvents() == 1 && b.getNumEvents() == 0, "A's pattern note 36 (below the split) -> A only");
        s.split = false;   // no split, both layers selected; then SPLIT while the key is held
        one (juce::MidiMessage::noteOn (1, 70, 0.8f));  expect (a.getNumEvents() == 1 && b.getNumEvents() == 1, "A+B, no split: key -> both");
        s.split = true;
        one (juce::MidiMessage::noteOff (1, 70));       expect (a.getNumEvents() == 1 && b.getNumEvents() == 1, "split switched on while held: note-off -> both");
        // 21.8: a layer whose pattern runs takes no live keys; the key still plays the other one.
        s.split = false; s.liveBlock = LayerRouter::kA;
        one (juce::MidiMessage::noteOn (1, 72, 0.8f));  expect (b.getNumEvents() == 1 && a.getNumEvents() == 0, "A+B, A's pattern running: key -> B only");
        s.liveBlock = LayerRouter::kNone;   // A's pattern stops while the key is held
        one (juce::MidiMessage::noteOff (1, 72));       expect (b.getNumEvents() == 1 && a.getNumEvents() == 0, "its note-off still -> B only");
        // Review 2026-11-24: B's step preview (channel 12) reaches B whatever is selected.
        s.playA = true; s.playB = false; s.split = false;
        s.auditionChannelB = SynthyProcessor::kAuditionChannelB;
        one (juce::MidiMessage::noteOn (SynthyProcessor::kAuditionChannelB, 60, 0.8f));
        expect (b.getNumEvents() == 1 && a.getNumEvents() == 0, "selection A: B's step preview (ch 12) -> B only");
        one (juce::MidiMessage::noteOff (SynthyProcessor::kAuditionChannelB, 60));
        // 22.20 (ported from 22.19's B CH): a keyboard pinned to B (its carrier, here channel 2)
        // plays B, ahead of the selection and the split; pinned to A, A.
        s.playA = true; s.playB = false; s.split = false; s.liveBlock = LayerRouter::kNone;
        s.liveMask = (1u << 1) | (1u << 2) | (1u << 3); s.pinBMask = 1u << 2; s.pinAMask = 0;
        one (juce::MidiMessage::noteOn (2, 50, 0.8f));  expect (b.getNumEvents() == 1 && a.getNumEvents() == 0, "22.20 pinned B (ch 2), selection A: its key -> B only");
        one (juce::MidiMessage::noteOn (1, 50, 0.8f));  expect (a.getNumEvents() == 1 && b.getNumEvents() == 0, "...the same note on ch 1 -> A only");
        one (juce::MidiMessage::noteOff (1, 50));       expect (a.getNumEvents() == 1 && b.getNumEvents() == 0, "...ch 1's note-off -> A, the pinned key stays");
        s.pinBMask = 0;   // the pin changes while the key is held: its note-off follows its note-on
        one (juce::MidiMessage::noteOff (2, 50));       expect (b.getNumEvents() == 1 && a.getNumEvents() == 0, "pin changed while held: its note-off still -> B");
        s.pinBMask = 1u << 2; s.playB = true;   // A+B
        one (juce::MidiMessage::noteOn (1, 60, 0.8f));  expect (a.getNumEvents() == 1 && b.getNumEvents() == 1, "pinned B, A+B: a ch 1 key -> both");
        one (juce::MidiMessage::noteOff (1, 60));
        one (juce::MidiMessage::noteOn (3, 61, 0.8f));  expect (a.getNumEvents() == 1 && b.getNumEvents() == 1, "...a following keyboard (ch 3) -> both too");
        one (juce::MidiMessage::noteOff (3, 61));
        s.split = true;   // SPLIT 60: the pinned key above the split is still B's
        one (juce::MidiMessage::noteOn (2, 72, 0.8f));  expect (b.getNumEvents() == 1 && a.getNumEvents() == 0, "pinned B, SPLIT: its key above the split -> B only");
        one (juce::MidiMessage::noteOff (2, 72));
        s.pinAMask = 1u << 3;   // pinned A: its key below the split is A's
        one (juce::MidiMessage::noteOn (3, 40, 0.8f));  expect (a.getNumEvents() == 1 && b.getNumEvents() == 0, "pinned A (ch 3), SPLIT: its key below the split -> A only");
        one (juce::MidiMessage::noteOff (3, 40));
        s.pinAMask = 0;
        s.liveBlock = LayerRouter::kB;   // B's figure runs: it takes the pinned keyboard's keys
        one (juce::MidiMessage::noteOn (2, 40, 0.8f));  expect (a.getNumEvents() == 0 && b.getNumEvents() == 0, "pinned B, B's figure running: its key plays no layer live");
        one (juce::MidiMessage::noteOff (2, 40));
        s.liveBlock = LayerRouter::kA; s.split = false; s.playB = false;   // A's figure: a following carrier key is the figure's
        one (juce::MidiMessage::noteOn (3, 44, 0.8f));  expect (a.getNumEvents() == 0 && b.getNumEvents() == 0, "selection A, A's figure running: a following keyboard's key plays no layer live");
        one (juce::MidiMessage::noteOff (3, 44));
        s.split = false; s.playB = false; s.liveBlock = LayerRouter::kNone; s.pinBMask = 0; s.liveMask = 1u << 1;
        one (juce::MidiMessage::noteOn (2, 50, 0.8f));  expect (a.getNumEvents() == 1 && b.getNumEvents() == 0, "no device, selection A: a ch 2 key -> A (as before)");
        one (juce::MidiMessage::noteOff (2, 50));
        {   // 22.20 Settings "Keyboards": bad rows dropped, unknown layer = follows, unknown profile = first-seen default
            using SP = SynthyProcessor;
            const juce::StringArray known { "MiniLab 3", "Generic (GM)" };
            const auto rows = SP::parseKeyboardRows (R"([{"name":"Minilab3 MIDI","profile":"MiniLab 3","layer":"follow"},)"
                                                     R"({"name":"MPK mini IV","profile":"Gone","layer":"B"},)"
                                                     R"({"name":"UM-ONE","profile":"none","layer":"A"},)"
                                                     R"({"name":"X","layer":"Z"},{"profile":"MiniLab 3"},7,)"
                                                     R"({"name":"UM-ONE","layer":"B"}])", &known);
            expect (rows.size() == 4 && rows[0].profile == "MiniLab 3" && rows[0].layer == SP::kFollow
                        && rows[1].profile.isEmpty() && rows[1].layer == SP::kPinB
                        && rows[2].profile == SP::kNoProfile && rows[2].layer == SP::kPinA
                        && rows[3].name == "X" && rows[3].layer == SP::kFollow && rows[3].profile.isEmpty(),
                    "22.20 Keyboards: rows kept, unknown profile -> default, bad layer -> follows, nameless / non-object / duplicate dropped");
            expect (SP::parseKeyboardRows ("").empty() && SP::parseKeyboardRows ("abc").empty() && SP::parseKeyboardRows ("{}").empty(),
                    "22.20 Keyboards: missing / corrupt -> no rows (every device first-seen)");
            const auto back = SP::parseKeyboardRows (SP::keyboardRowsToJson (rows), &known);
            expect (back.size() == rows.size() && back[1].layer == SP::kPinB && back[2].profile == SP::kNoProfile && back[0].profile == "MiniLab 3",
                    "22.20 Keyboards: written and read back unchanged");
        }
    }

    struct Rig
    {
        std::unique_ptr<SynthyProcessor> p;
        juce::AudioBuffer<float> buf { 2, kBlock };
        Rig()
        {
            juce::PluginHostType::jucePlugInClientCurrentWrapperType = juce::AudioProcessor::wrapperType_Undefined;
            p = std::make_unique<SynthyProcessor>();
            p->setRateAndBufferSizeDetails (kSampleRate, kBlock);
            p->prepareToPlay (kSampleRate, kBlock);
            p->resetToDefault();
        }
        void set (const char* id, float raw) { setParam (*p, id, raw); }
        // 22.20: >= 0 - block()'s events come from that keyboard (a device slot, see
        // runControllersForTest), not the no-device path.
        int device = -1;
        // One block with the given events (sample offsets), returns nothing; buffer discarded.
        void block (std::initializer_list<std::pair<int, juce::MidiMessage>> ev = {})
        {
            juce::MidiBuffer m;
            for (const auto& [pos, msg] : ev)
            {
                if (device >= 0) p->injectDeviceMidiForTest (device, msg, pos);
                else             m.addEvent (msg, pos);
            }
            buf.clear();
            p->processBlock (buf, m);
        }
        void run (double seconds) { for (int i = 0; i < (int) (seconds * kSampleRate / kBlock); ++i) block(); }
    };

    // Hann-windowed Goertzel magnitude of `x` at `hz` (SuperSaw and ROUND spectra).
    double hannGoertzel (const std::vector<double>& x, double hz)
    {
        const double w = 2.0 * juce::MathConstants<double>::pi * hz / kSampleRate, c = 2.0 * std::cos (w);
        const size_t n = x.size();
        double s1 = 0.0, s2 = 0.0;
        for (size_t i = 0; i < n; ++i)
        {
            const double win = 0.5 - 0.5 * std::cos (2.0 * juce::MathConstants<double>::pi * (double) i / (double) (n - 1));
            const double s0 = x[i] * win + c * s1 - s2; s2 = s1; s1 = s0;
        }
        return std::sqrt (s1 * s1 + s2 * s2 - c * s1 * s2);
    }

    // SuperSaw (Story 21.10): Szabo's curves, the choice order, the seven lines in the spectrum, and
    // WAVE / MIX through a preset save -> load.
    void superSawChecks()
    {
        using namespace Parameters;
        std::cout << "SuperSaw" << std::endl;
        auto about = [] (double v, double want, double tol) { return std::abs (v - want) <= tol; };
        expect (about (Oscillator::superSawDetune (0.0), 0.0030115596, 1.0e-9), "detune curve: x 0 -> D 0.0030");
        expect (about (Oscillator::superSawDetune (0.5), 0.098, 0.001),         "detune curve: x 0.5 -> D 0.098");
        expect (about (Oscillator::superSawDetune (1.0), 1.0, 0.001),           "detune curve: x 1 -> D 1.0");
        expect (about (Oscillator::superSawCentreGain (0.0), 0.99785, 1.0e-6) && about (Oscillator::superSawSideGain (0.0), 0.044372, 1.0e-6),
                "mix 0: centre 0.998, sides 0.044");
        expect (about (Oscillator::superSawCentreGain (0.75), Oscillator::superSawSideGain (0.75), 0.02),
                "mix 0.75: centre == sides");
        expect (about (Oscillator::superSawCentreGain (1.0), 0.44419, 1.0e-6) && about (Oscillator::superSawSideGain (1.0), 0.590832, 1.0e-6),
                "mix 1: centre 0.444, sides 0.591");

        juce::StringArray specChoices;
        for (const auto& ps : Modules::osc (1).params)
            if (ps.id == ID::oscWave (1)) specChoices = ps.choices;
        const juce::StringArray want { "Sine", "Sawtooth", "Square", "Triangle", "SuperSaw" };
        expect (specChoices == want && PresetIO::kWaveform == want
                    && want.indexOf ("SuperSaw") == (int) WaveformType::SuperSaw
                    && want.indexOf ("Triangle") == (int) WaveformType::Triangle,
                "WAVE choices (spec + preset labels) == WaveformType order");

        auto goertzel = hannGoertzel;
        auto makeOsc = [] (Oscillator& o, WaveformType w, double hz)
        {
            o.setSampleRate (kSampleRate); o.setEnabled (true); o.setAmplitude (1.0);
            o.setFrequency (hz); o.setWaveform (w);
            o.setUnisonCount (7); o.setDetuneAmount (50.0); o.setSuperSawMix (0.75);
        };

        {   // (a) random start phases per note-on; a plain saw still restarts at phase 0
            Oscillator ss, saw;
            makeOsc (ss, WaveformType::SuperSaw, 1000.0);
            makeOsc (saw, WaveformType::Sawtooth, 1000.0);
            ss.reset();  const float ss1 = ss.nextSample();
            ss.reset();  const float ss2 = ss.nextSample();
            saw.reset(); const float sw1 = saw.nextSample(); saw.nextSample();
            saw.reset(); const float sw2 = saw.nextSample();
            expect (ss1 != ss2, "SuperSaw: two note-ons start at different phases");
            expect (sw1 == sw2, "Sawtooth: a note-on still starts at the same phase");
        }
        {   // (b) the high-pass at the fundamental leaves no DC on a low note
            Oscillator o;
            makeOsc (o, WaveformType::SuperSaw, 55.0);
            o.reset();
            const int n = (int) (3.0 * kSampleRate);
            double sum = 0.0, sumSq = 0.0;
            for (int i = 0; i < n; ++i)
            {
                const double v = o.nextSample();
                if (i >= n - (int) kSampleRate) { sum += v; sumSq += v * v; }
            }
            const double mean = sum / kSampleRate, rms = std::sqrt (sumSq / kSampleRate);
            std::cout << "        55 Hz, last second: mean " << mean << ", RMS " << rms << std::endl;
            expect (std::abs (mean) < 0.01 * rms, "SuperSaw at 55 Hz: mean ~0 over the last second (high-pass acts)");
        }

        // Spectrum: 1 kHz, DETUNE 0.5 (cents 50), MIX 0.75, VOICES at 7 (ignored). Hann-windowed
        // Goertzel over 8 s (0.125 Hz bins): each of the seven lines stands well above the gaps.
        {
            Oscillator o;
            makeOsc (o, WaveformType::SuperSaw, 1000.0);
            o.reset();
            const int n = (int) (8.0 * kSampleRate);
            std::vector<double> x ((size_t) n);
            for (int i = 0; i < n; ++i)
                x[(size_t) i] = o.nextSample();
            auto mag = [&x, &goertzel] (double hz) { return goertzel (x, hz); };
            const double d = Oscillator::superSawDetune (0.5);
            double line[Oscillator::superSawVoices];
            for (int k = 0; k < Oscillator::superSawVoices; ++k)
                line[k] = 1000.0 * (1.0 + Oscillator::superSawOffsets[k] * d);
            double weakestLine = 1.0e30, loudestGap = 0.0;
            for (int k = 0; k < Oscillator::superSawVoices; ++k)
                weakestLine = std::min (weakestLine, mag (line[k]));
            for (int k = 0; k + 1 < Oscillator::superSawVoices; ++k)
                loudestGap = std::max (loudestGap, mag (0.5 * (line[k] + line[k + 1])));
            loudestGap = std::max ({ loudestGap, mag (line[0] - 2.0), mag (line[6] + 2.0) });
            std::cout << "        weakest line / loudest gap: " << juce::Decibels::gainToDecibels (weakestLine / loudestGap) << " dB" << std::endl;
            expect (weakestLine > 10.0 * loudestGap, "DETUNE 0.5: seven lines at Szabo's offsets, VOICES ignored (>20 dB over the gaps)");
        }

        {   // (c) MIX through the engine (Parameters.h apply path): C4 held, DETUNE 1; the centre line
            // against the nearest side line. MIX 0 = the centre dominates, MIX 1 = the sides catch up.
            auto centreOverSide = [&goertzel] (float mix)
            {
                Rig r;
                setParam (*r.p, ID::oscOn (1), 1.0f);  setParam (*r.p, ID::oscWave (1), (float) WaveformType::SuperSaw);
                setParam (*r.p, ID::oscFreq (1), 261.63f);
                setParam (*r.p, ID::oscOn (2), 0.0f);  setParam (*r.p, ID::oscOn (3), 0.0f);
                setParam (*r.p, ID::filterOn, 0.0f);   setParam (*r.p, ID::lfoOn (1), 0.0f);
                setParam (*r.p, ID::modMatrixOn, 0.0f);
                setParam (*r.p, ID::sustain, 1.0f);
                setParam (*r.p, ID::oscUniDetune (1), 1.0f);
                setParam (*r.p, ID::oscSsMix (1), mix);
                r.block ({ { 0, juce::MidiMessage::noteOn (1, 60, 0.8f) } });
                r.run (0.2);
                std::vector<double> x;
                for (int b = 0; b < (int) (2.0 * kSampleRate / kBlock); ++b)
                {
                    r.block();
                    const float* d = r.buf.getReadPointer (0);
                    x.insert (x.end(), d, d + kBlock);
                }
                const double f0 = 261.63, side = f0 * (1.0 + Oscillator::superSawOffsets[4] * Oscillator::superSawDetune (1.0));
                return goertzel (x, f0) / std::max (goertzel (x, side), 1.0e-12);
            };
            const double r0 = centreOverSide (0.0f), r1 = centreOverSide (1.0f);
            std::cout << "        centre / side line: MIX 0 " << r0 << ", MIX 1 " << r1 << std::endl;
            expect (r0 > 5.0 && r1 < 1.5 && r0 > 4.0 * r1, "engine MIX: 0 = centre dominant, 1 = sides as loud as the centre");
        }

        {
            Rig built;
            setParam (*built.p, ID::oscWave (1), (float) WaveformType::SuperSaw);
            setParam (*built.p, ID::oscSsMix (1), 0.3f);
            const auto json = juce::JSON::toString (PresetIO::toVar (built.p->getAPVTS(), "ss"), false, 12);
            Rig fresh;
            PresetIO::applyVar (fresh.p->getAPVTS(), juce::JSON::parse (json));
            auto raw = [&fresh] (const juce::String& id) { return fresh.p->getAPVTS().getRawParameterValue (id)->load(); };
            expect (json.contains ("\"SuperSaw\"") && juce::roundToInt (raw (ID::oscWave (1))) == (int) WaveformType::SuperSaw
                        && std::abs (raw (ID::oscSsMix (1)) - 0.3f) < 1.0e-4f,
                    "preset save -> load: WAVE SuperSaw and MIX come back");
        }
    }

    // OSC ROUND (Story 21.11): bypass at 0, the softening of a saw's upper harmonics with H1 held,
    // the pitch tracking, the Nyquist clamp, the rack order, the MOD MATRIX route and a preset
    // save -> load.
    void roundChecks()
    {
        using namespace Parameters;
        std::cout << "OSC ROUND" << std::endl;
        auto db = [] (double v) { return 20.0 * std::log10 (std::max (v, 1.0e-30)); };
        auto makeOsc = [] (Oscillator& o, WaveformType w, double hz)
        {
            o.setSampleRate (kSampleRate); o.setEnabled (true); o.setAmplitude (0.7);
            o.setFrequency (hz); o.setWaveform (w);
            o.setUnisonCount (3); o.setDetuneAmount (20.0); o.setFeedback (0.3);
        };

        {   // ROUND 0 == an oscillator that never heard of ROUND, sample for sample, every wave. Copies
            // taken after reset() share the SuperSaw's random phases. `upDown` renders 0.5 s at ROUND
            // 0.6, then goes to 0 WITHOUT a reset: from there on it is the raw signal again.
            // A sine is never rounded: ROUND 1 on a sine with FB and FM is the raw sine too.
            bool same = true, back = true, sine = true;
            for (auto w : { WaveformType::Sine, WaveformType::Sawtooth, WaveformType::Square, WaveformType::Triangle, WaveformType::SuperSaw })
            {
                Oscillator plain;
                makeOsc (plain, w, 220.0);
                plain.reset();
                Oscillator zero = plain, upDown = plain, one = plain;
                zero.setRound (0.0);
                one.setRound (1.0);
                for (int i = 0; i < 48000; ++i)
                {
                    const double fm = i % 7 == 0 ? 3.0 : 0.0;
                    const float raw = plain.nextSample (fm);
                    same = same && raw == zero.nextSample (fm);
                    upDown.setRound (i < 24000 ? 0.6 : 0.0);
                    const float ud = upDown.nextSample (fm);
                    if (i >= 24000) back = back && ud == raw;
                    const float o1 = one.nextSample (fm);
                    if (w == WaveformType::Sine) sine = sine && o1 == raw;
                }
            }
            expect (same, "ROUND 0: every wave incl. SuperSaw sample-identical to an unrounded oscillator (FB, unison, FM input)");
            expect (back, "ROUND 0.6 for 0.5 s, then 0 without a reset: the raw signal again, every wave");
            expect (sine, "Sine + FB + FM: ROUND 1 == ROUND 0 (a sine is never rounded)");
        }

        // A plain saw's H1 and H8 at ROUND r (2 s, after 0.25 s to settle).
        struct H { double h1, h8; };
        auto saw = [] (double hz, double r)
        {
            Oscillator o;
            o.setSampleRate (kSampleRate); o.setEnabled (true); o.setAmplitude (1.0);
            o.setFrequency (hz); o.setWaveform (WaveformType::Sawtooth); o.setUnisonCount (1);
            o.setRound (r);
            o.reset();
            for (int i = 0; i < (int) (0.25 * kSampleRate); ++i) o.nextSample();
            std::vector<double> x ((size_t) (2.0 * kSampleRate));
            for (auto& v : x) v = o.nextSample();
            return H { hannGoertzel (x, hz), hannGoertzel (x, 8.0 * hz) };
        };
        const H lo0 = saw (65.0, 0.0), lo1 = saw (65.0, 1.0), hi0 = saw (1000.0, 0.0), hi1 = saw (1000.0, 1.0);
        const double drop   = db (lo1.h8 / lo1.h1) - db (lo0.h8 / lo0.h1);
        const double h1Move = db (lo1.h1 / lo0.h1);
        const double slopeLo = db (lo1.h8 / lo1.h1), slopeHi = db (hi1.h8 / hi1.h1);
        const double dropHi  = db (hi1.h8 / hi1.h1) - db (hi0.h8 / hi0.h1);
        std::cout << "        65 Hz saw, ROUND 0 -> 1: H8/H1 " << db (lo0.h8 / lo0.h1) << " -> " << slopeLo
                  << " dB, H1 moves " << h1Move << " dB" << std::endl;
        std::cout << "        ROUND 1, H8/H1: 65 Hz " << slopeLo << " dB, 1 kHz " << slopeHi << " dB (drop vs ROUND 0: "
                  << drop << " / " << dropHi << " dB)" << std::endl;
        expect (drop <= -12.0 && std::abs (h1Move) <= 0.5, "saw, ROUND 1: H8/H1 at least 12 dB below ROUND 0, H1 within 0.5 dB");
        expect (std::abs (slopeLo - slopeHi) <= 1.0, "pitch tracking: ROUND 1 gives the same H8/H1 (1 dB) at 65 Hz and 1 kHz");
        {
            const H mid = saw (65.0, 0.5);
            expect (db (mid.h8 / mid.h1) < db (lo0.h8 / lo0.h1) && db (mid.h8 / mid.h1) > slopeLo, "ROUND 0.5 sits between 0 and 1");
        }

        {   // SuperSaw: the centre saw's lines (DETUNE 1 keeps the side lines >= 4 Hz away), 4 s Hann
            Oscillator base;
            base.setSampleRate (kSampleRate); base.setEnabled (true); base.setAmplitude (1.0);
            base.setFrequency (220.0); base.setWaveform (WaveformType::SuperSaw);
            base.setDetuneAmount (100.0); base.setSuperSawMix (0.75);
            base.reset();
            auto lines = [] (Oscillator o, double r)   // a copy: both runs share the random phases
            {
                o.setRound (r);
                for (int i = 0; i < (int) (0.25 * kSampleRate); ++i) o.nextSample();
                std::vector<double> x ((size_t) (4.0 * kSampleRate));
                for (auto& v : x) v = o.nextSample();
                return H { hannGoertzel (x, 220.0), hannGoertzel (x, 8.0 * 220.0) };
            };
            const H s0 = lines (base, 0.0), s1 = lines (base, 1.0);
            const double ssDrop = db (s1.h8 / s1.h1) - db (s0.h8 / s0.h1), ssH1 = db (s1.h1 / s0.h1);
            std::cout << "        SuperSaw 220 Hz, ROUND 0 -> 1: centre H8/H1 drops " << ssDrop << " dB, H1 moves " << ssH1 << " dB" << std::endl;
            expect (ssDrop <= -10.0 && std::abs (ssH1) <= 0.5, "SuperSaw, ROUND 1: centre H8/H1 at least 10 dB below ROUND 0, H1 within 0.5 dB");
        }

        {   // cutoff above Nyquist: a top note, small ROUND (fc clamped to 0.45 fs) and a big one, both stable
            bool sane = true;
            for (double r : { 0.02, 1.0 })
            {
                Oscillator o;
                makeOsc (o, WaveformType::Square, 10000.0);
                o.setRound (r);
                o.reset();
                for (int i = 0; i < 48000; ++i)
                {
                    const float v = o.nextSample (i % 3 == 0 ? 9000.0 : 0.0);
                    sane = sane && std::isfinite (v) && std::abs (v) < 4.0f;
                }
            }
            expect (sane, "10 kHz square + FM, ROUND 0.02 and 1: finite and bounded (cutoff clamp)");
        }

        {   // rack: ROUND right after WAVE; the params vector keeps ROUND appended
            const auto ids = rack::countableParamIds (makeModuleDescriptor (Modules::osc (1)));
            const auto& params = Modules::osc (1).params;
            expect (ids.joinIntoString (",") == "osc1Wave,osc1Round,osc1Freq,osc1UniVoices,osc1UniDetune,osc1Feedback,osc1SsMix,osc1Dual,osc1Width,osc1Amp,osc1Pan"
                        && params[params.size() - 3].id == ID::oscRound (1),
                    "OSC rack order: WAVE, ROUND, FREQ .. FB, MIX, DUAL, WIDTH, then AMP, PAN; ROUND registered before DUAL, WIDTH");
        }

        // The MOD MATRIX route: Velocity -> OSC 1 . ROUND, amount 1 (velocity 0.8 = ROUND +0.4, like FB's 0.5 scale).
        const int osc1Module = ModDest::moduleIndexForLabel ("OSC 1");
        int roundParam = -1;
        for (int k = 0; k < ModDest::numParams (osc1Module); ++k)
            if (ModDest::targetOf (osc1Module, k) == LFOTarget::OscRound) roundParam = k;
        expect (roundParam == 6 && ModDest::targetOf (ModDest::moduleIndexForLabel ("Alle OSC"), 6) == LFOTarget::OscRound
                    && ModDest::oscParamSlot (LFOTarget::OscRound) == 6,
                "MOD MATRIX: ROUND is param 7 on OSC 1-3 and Alle OSC, with its own ring slot");
        auto route = [osc1Module, roundParam] (SynthyProcessor& p, int module = -1)
        {
            setParam (p, ID::modMatrixOn, 1.0f);
            setParam (p, ID::modSlotSource (1), (float) (int) ModSource::Velocity);
            setParam (p, ID::modSlotModule (1), (float) (module >= 0 ? module : osc1Module));
            setParam (p, ID::modSlotParam (1),  (float) roundParam);
            setParam (p, ID::modSlotAmount (1), 1.0f);
        };
        {
            auto h8OverH1 = [&route] (bool routed, int module = -1)
            {
                Rig r;
                setParam (*r.p, ID::oscOn (1), 1.0f);  setParam (*r.p, ID::oscWave (1), (float) WaveformType::Sawtooth);
                setParam (*r.p, ID::oscFreq (1), 262.0f); setParam (*r.p, ID::oscUniVoices (1), 1.0f);   // FREQ snaps to whole Hz
                setParam (*r.p, ID::oscOn (2), 0.0f);  setParam (*r.p, ID::oscOn (3), 0.0f);
                setParam (*r.p, ID::filterOn, 0.0f);   setParam (*r.p, ID::lfoOn (1), 0.0f);
                setParam (*r.p, ID::modMatrixOn, 0.0f);
                setParam (*r.p, ID::sustain, 1.0f);
                setParam (*r.p, ID::oscRound (1), 0.6f);   // base 0.6; the route adds 0.4 -> ROUND 1
                if (routed) route (*r.p, module);
                r.block ({ { 0, juce::MidiMessage::noteOn (1, 60, 0.8f) } });
                r.run (0.2);
                std::vector<double> x;
                for (int b = 0; b < (int) (2.0 * kSampleRate / kBlock); ++b)
                {
                    r.block();
                    const float* d = r.buf.getReadPointer (0);
                    x.insert (x.end(), d, d + kBlock);
                }
                return hannGoertzel (x, 8.0 * 262.0) / std::max (hannGoertzel (x, 262.0), 1.0e-12);
            };
            const double plain = h8OverH1 (false), routed = h8OverH1 (true);
            const double all = h8OverH1 (true, ModDest::moduleIndexForLabel ("Alle OSC"));
            std::cout << "        engine C4 saw at ROUND 0.6, H8/H1: no route " << db (plain) << " dB, Velocity -> OSC 1 ROUND " << db (routed)
                      << " dB, -> Alle OSC ROUND " << db (all) << " dB" << std::endl;
            expect (db (routed) < db (plain) - 3.0, "engine: a MOD MATRIX route to OSC 1 . ROUND softens OSC 1");
            expect (db (all) < db (plain) - 3.0 && std::abs (db (all) - db (routed)) < 0.5, "engine: the same route on Alle OSC . ROUND gives the same drop");
        }

        {
            Rig built;
            setParam (*built.p, ID::oscRound (1), 0.4f);
            route (*built.p);
            const auto json = juce::JSON::toString (PresetIO::toVar (built.p->getAPVTS(), "round"), false, 12);
            Rig fresh;
            PresetIO::applyVar (fresh.p->getAPVTS(), juce::JSON::parse (json));
            auto raw = [&fresh] (const juce::String& id) { return fresh.p->getAPVTS().getRawParameterValue (id)->load(); };
            expect (std::abs (raw (ID::oscRound (1)) - 0.4f) < 1.0e-4f
                        && juce::roundToInt (raw (ID::modSlotModule (1))) == osc1Module
                        && juce::roundToInt (raw (ID::modSlotParam (1))) == roundParam,
                    "preset save -> load: ROUND and the OSC 1 . ROUND route come back");
        }
    }

    // FILTER SLOPE + DRIVE (Story 21.1): SLOPE 12 / DRIVE 0 is the old biquad sample for sample;
    // the 24 dB ladder's fall above the cutoff; a torture sweep stays finite and below 0 dBFS; the
    // top of RESO self-oscillates at the cutoff; DRIVE changes the colour, not the level; the rack
    // order; the MOD MATRIX target; a preset save -> load.
    void filterChecks()
    {
        using namespace Parameters;
        std::cout << "FILTER SLOPE + DRIVE" << std::endl;
        auto db = [] (double v) { return 20.0 * std::log10 (std::max (v, 1.0e-30)); };
        const double twoPi = 2.0 * juce::MathConstants<double>::pi;
        auto rmsOf = [] (const std::vector<double>& x, size_t from = 0)
        {
            double s = 0.0;
            for (size_t i = from; i < x.size(); ++i) s += x[i] * x[i];
            return std::sqrt (s / (double) std::max<size_t> (1, x.size() - from));
        };
        // A band-limited saw by additive synthesis (every harmonic below 20 kHz), clean for Goertzel.
        auto additiveSaw = [twoPi] (double hz, double amp, double seconds)
        {
            std::vector<double> x ((size_t) (seconds * kSampleRate), 0.0);
            for (int n = 1; n * hz < 20000.0; ++n)
                for (size_t i = 0; i < x.size(); ++i)
                    x[i] += amp * (2.0 / juce::MathConstants<double>::pi) * std::sin (twoPi * n * hz * (double) i / kSampleRate) / n;
            return x;
        };

        {   // SLOPE 12, DRIVE 0 == the pre-21.1 biquad, restated verbatim, sample for sample.
            struct OldBiquad
            {
                FilterType type = FilterType::Off; double cutoff = 5000.0, resonance = 0.707, sampleRate = 44100.0;
                double a0 = 0, a1 = 0, a2 = 0, b1 = 0, b2 = 0, x1 = 0, x2 = 0, y1 = 0, y2 = 0;
                FilterType lastType = FilterType::Off; double lastCutoff = 0, lastQ = 0;
                void calc()
                {
                    lastType = type; lastCutoff = cutoff; lastQ = resonance;
                    double w0 = 2.0 * M_PI * std::clamp (cutoff, 20.0, sampleRate * 0.45) / sampleRate;
                    double alpha = std::sin (w0) / (2.0 * std::max (resonance, 0.1));
                    double cosW0 = std::cos (w0);
                    double normA0;
                    switch (type)
                    {
                        case FilterType::Lowpass:  a0 = (1.0 - cosW0) / 2.0; a1 = 1.0 - cosW0;    a2 = (1.0 - cosW0) / 2.0; b1 = -2.0 * cosW0; b2 = 1.0 - alpha; normA0 = 1.0 + alpha; break;
                        case FilterType::Highpass: a0 = (1.0 + cosW0) / 2.0; a1 = -(1.0 + cosW0); a2 = (1.0 + cosW0) / 2.0; b1 = -2.0 * cosW0; b2 = 1.0 - alpha; normA0 = 1.0 + alpha; break;
                        default: return;
                    }
                    a0 /= normA0; a1 /= normA0; a2 /= normA0; b1 /= normA0; b2 /= normA0;
                }
                float process (float input)
                {
                    if (type == FilterType::Off) return input;
                    if (type != lastType || std::abs (cutoff - lastCutoff) > 0.01 || std::abs (resonance - lastQ) > 0.001) calc();
                    double output = a0 * input + a1 * x1 + a2 * x2 - b1 * y1 - b2 * y2;
                    x2 = x1; x1 = input; y2 = y1; y1 = output;
                    if (std::isnan (output) || std::isinf (output)) { output = 0; y1 = y2 = x1 = x2 = 0; }
                    return static_cast<float> (output);
                }
            };
            bool same = true;
            juce::Random rnd (2101);
            for (auto t : { FilterType::Lowpass, FilterType::Highpass })
            {
                OldBiquad o; BiquadFilter f;
                o.sampleRate = kSampleRate; f.setSampleRate (kSampleRate);
                f.setSlope (12); f.setDrive (0.0);
                o.type = t; f.setType (t);
                for (int i = 0; i < (int) kSampleRate; ++i)
                {
                    const double c = 20.0 * std::pow (1000.0, 0.5 + 0.5 * std::sin (twoPi * 3.0 * i / kSampleRate));   // 20 Hz .. 20 kHz
                    const double q = 0.1 + 9.9 * (0.5 + 0.5 * std::sin (twoPi * 0.7 * i / kSampleRate));
                    o.cutoff = c; f.setCutoff (c); o.resonance = q; f.setResonance (q);
                    const float x = 0.8f * (2.0f * rnd.nextFloat() - 1.0f);
                    if (o.process (x) != f.process (x)) same = false;
                }
            }
            expect (same, "SLOPE 12, DRIVE 0: LP and HP sample-identical to the old biquad (cutoff and RESO swept)");
        }

        {   // The ladder's feedback from RESO.
            expect (BiquadFilter::ladderFeedback (0.1) == 0.0 && BiquadFilter::ladderFeedback (0.707) == 0.0
                        && BiquadFilter::ladderFeedback (10.0) > 4.0 && BiquadFilter::ladderFeedback (10.0) < 4.3
                        && BiquadFilter::ladderFeedback (2.0) > 1.0 && BiquadFilter::ladderFeedback (2.0) < 2.5,
                    "ladder k: 0 up to Q 0.707, between 1 and 2.5 at Q 2, just above 4 at Q 10 (self-oscillation)");
        }

        {   // Steep fall: a C3 saw, cutoff 1 kHz, moderate RESO; harmonics 15 (1.96 kHz) and 31 (4.06 kHz).
            const double f0 = 130.81;
            const auto saw = additiveSaw (f0, 0.5, 2.0);
            auto fall = [&] (int slope)
            {
                BiquadFilter f; f.setSampleRate (kSampleRate); f.setType (FilterType::Lowpass);
                f.setCutoff (1000.0); f.setResonance (1.5); f.setSlope (slope); f.setDrive (0.0);
                std::vector<double> y;
                for (size_t i = 0; i < saw.size(); ++i) { const float o = f.process ((float) saw[i]); if (i >= 12000) y.push_back (o); }
                return db (hannGoertzel (y, 31.0 * f0) / hannGoertzel (y, 15.0 * f0)) / std::log2 (31.0 / 15.0);
            };
            const double f24 = fall (24), f12 = fall (12);
            std::cout << "        C3 saw, cutoff 1 kHz, RESO 1.5, H15 -> H31: SLOPE 12 " << f12 << " dB/oct, SLOPE 24 " << f24 << " dB/oct" << std::endl;
            expect (f24 <= -22.0, "SLOPE 24: the harmonic fall 1-2 octaves above the cutoff is at least 22 dB/oct total");
            expect (f12 > -22.0, "SLOPE 12 stays shallower (a 12 dB filter cannot reach it)");
        }

        {   // High-pass mirror: cutoff 4 kHz, harmonics 8 (1.05 kHz) and 15 (1.96 kHz), 1-2 octaves below.
            // The filter's own rise: the saw's 1/n is taken out (x n per harmonic).
            const double f0 = 130.81;
            const auto saw = additiveSaw (f0, 0.5, 2.0);
            auto rise = [&] (int slope)
            {
                BiquadFilter f; f.setSampleRate (kSampleRate); f.setType (FilterType::Highpass);
                f.setCutoff (4000.0); f.setResonance (0.707); f.setSlope (slope); f.setDrive (0.0);
                std::vector<double> y;
                for (size_t i = 0; i < saw.size(); ++i) { const float o = f.process ((float) saw[i]); if (i >= 12000) y.push_back (o); }
                return db ((15.0 * hannGoertzel (y, 15.0 * f0)) / (8.0 * hannGoertzel (y, 8.0 * f0))) / std::log2 (15.0 / 8.0);
            };
            const double r24 = rise (24), r12 = rise (12);
            std::cout << "        HP, cutoff 4 kHz, H8 -> H15, filter's own rise: SLOPE 12 " << r12 << " dB/oct, SLOPE 24 " << r24 << " dB/oct" << std::endl;
            expect (r24 >= 22.0 && r12 < 22.0, "SLOPE 24 high-pass: at least 22 dB/oct below the cutoff, SLOPE 12 shallower");
        }

        {   // SLOPE 24 through the engine (the knob reaches the voice): a C3 saw note, LP, cutoff 1 kHz;
            // layer A, then layer B alone (b ids, focus B).
            auto engineFall = [] (bool layerB, float slope)
            {
                const juce::String pre = layerB ? juce::String (Modules::kLayerBPrefix) : juce::String();
                Rig r;
                if (layerB) { setParam (*r.p, ID::layerFocus, 1.0f); setParam (*r.p, ID::layerALevel, 0.0f); }   // B alone
                setParam (*r.p, pre + ID::oscOn (1), 1.0f);  setParam (*r.p, pre + ID::oscWave (1), (float) WaveformType::Sawtooth);
                setParam (*r.p, pre + ID::oscFreq (1), 262.0f); setParam (*r.p, pre + ID::oscUniVoices (1), 1.0f);
                setParam (*r.p, pre + ID::oscOn (2), 0.0f);  setParam (*r.p, pre + ID::oscOn (3), 0.0f);
                setParam (*r.p, pre + ID::filterOn, 1.0f);   setParam (*r.p, pre + ID::filterType, 0.0f);
                setParam (*r.p, pre + ID::filterCutoff, 1000.0f); setParam (*r.p, pre + ID::filterReso, 1.5f);
                setParam (*r.p, pre + ID::filterSlope, slope);
                setParam (*r.p, pre + ID::filterTrack, 0.0f); setParam (*r.p, pre + ID::oscAmp (1), 0.5f);   // B's Init: TRACK 100, AMP 1
                setParam (*r.p, pre + ID::lfoOn (1), 0.0f);  setParam (*r.p, pre + ID::modMatrixOn, 0.0f);
                setParam (*r.p, pre + ID::sustain, 1.0f);
                r.block ({ { 0, juce::MidiMessage::noteOn (1, 48, 0.8f) } });
                r.run (0.2);
                std::vector<double> x;
                for (int b = 0; b < (int) (2.0 * kSampleRate / kBlock); ++b)
                {
                    r.block();
                    const float* d = r.buf.getReadPointer (0);
                    x.insert (x.end(), d, d + kBlock);
                }
                const double f0 = 131.0;   // 262 Hz at C4, an octave down
                return 20.0 * std::log10 (hannGoertzel (x, 31.0 * f0) / std::max (hannGoertzel (x, 15.0 * f0), 1.0e-30)) / std::log2 (31.0 / 15.0);
            };
            for (bool b : { false, true })
            {
                const double e24 = engineFall (b, 1.0f), e12 = engineFall (b, 0.0f);
                std::cout << "        engine layer " << (b ? "B" : "A") << ", C3 saw, H15 -> H31: SLOPE 12 " << e12 << " dB/oct, SLOPE 24 " << e24 << " dB/oct" << std::endl;
                expect (e24 <= -22.0 && e12 > -22.0, b ? "engine, layer B: bfilterSlope 24 falls at least 22 dB/oct, 12 does not"
                                                        : "engine, layer A: filterSlope 24 falls at least 22 dB/oct, 12 does not");
            }
        }

        {   // Torture: RESO 10, DRIVE 1, a loud saw chord plus noise, the cutoff swept 20 Hz <-> 20 kHz
            // at 40 Hz and thrown about in jumps; LP and HP. Finite and below 0 dBFS throughout.
            juce::Random rnd (2111);
            const auto a = additiveSaw (110.0, 0.7, 3.0), b = additiveSaw (164.8, 0.7, 3.0);
            bool finite = true; double peak = 0.0;
            for (auto t : { FilterType::Lowpass, FilterType::Highpass })
            {
                BiquadFilter f; f.setSampleRate (kSampleRate); f.setType (t);
                f.setSlope (24); f.setResonance (10.0); f.setDrive (1.0);
                for (size_t i = 0; i < a.size(); ++i)
                {
                    double c = 20.0 * std::pow (1000.0, 0.5 + 0.5 * std::sin (twoPi * 40.0 * (double) i / kSampleRate));
                    if (i > a.size() / 2) c = (i / 997) % 2 == 0 ? 20.0 : 20000.0;   // hard jumps every ~20 ms
                    f.setCutoff (c);
                    const double x = a[i] + b[i] + 0.3 * (2.0 * rnd.nextDouble() - 1.0);
                    const float y = f.process ((float) x);
                    if (! std::isfinite (y)) finite = false;
                    peak = std::max (peak, (double) std::abs (y));
                }
            }
            std::cout << "        torture peak " << db (peak) << " dBFS" << std::endl;
            expect (finite && peak < 1.0, "SLOPE 24, RESO 10, DRIVE 1, cutoff swept and jumped 20 Hz <-> 20 kHz: finite, peak below 0 dBFS (LP and HP)");
        }

        {   // Self-oscillation: one click, then silence; at RESO 10 the ladder keeps a sine at the cutoff.
            BiquadFilter f; f.setSampleRate (kSampleRate); f.setType (FilterType::Lowpass);
            f.setSlope (24); f.setResonance (10.0); f.setCutoff (1000.0);
            std::vector<double> y;
            for (int i = 0; i < (int) (2.0 * kSampleRate); ++i)
            {
                const float o = f.process (i == 0 ? 0.5f : 0.0f);
                if (i >= (int) kSampleRate) y.push_back (o);
            }
            int crossings = 0;
            for (size_t i = 1; i < y.size(); ++i) if (y[i - 1] < 0.0 && y[i] >= 0.0) ++crossings;
            double peak = 0.0; for (double v : y) peak = std::max (peak, std::abs (v));
            std::cout << "        RESO 10, cutoff 1 kHz, 1 s after a click: " << crossings << " Hz, peak " << db (peak) << " dBFS" << std::endl;
            expect (std::abs (crossings - 1000) <= 60 && peak > 0.05 && peak < 1.0,
                    "SLOPE 24 at the top of RESO self-oscillates: a sine at the cutoff (within 6 %), below 0 dBFS");
            BiquadFilter q; q.setSampleRate (kSampleRate); q.setType (FilterType::Lowpass);
            q.setSlope (24); q.setResonance (5.0); q.setCutoff (1000.0);
            double tail = 0.0;
            for (int i = 0; i < (int) (2.0 * kSampleRate); ++i)
            {
                const float o = q.process (i == 0 ? 0.5f : 0.0f);
                if (i >= (int) kSampleRate) tail = std::max (tail, (double) std::abs (o));
            }
            expect (tail < 1.0e-4, "SLOPE 24 at RESO 5 rings out (no self-oscillation below the top)");
        }

        {   // DRIVE sweep: the level stays within 3 dB while the colour changes. A chord of saws at
            // the oscillator mix's usual level, and a quiet and a loud one, through both slopes.
            const auto chord = [&] (double amp)
            {
                auto x = additiveSaw (130.81, amp, 1.5);
                const auto e = additiveSaw (164.81, amp, 1.5), g = additiveSaw (196.0, amp, 1.5);
                for (size_t i = 0; i < x.size(); ++i) x[i] += e[i] + g[i];
                return x;
            };
            double worst = 0.0;
            for (double amp : { 0.15, 0.5, 1.0 })
            {
                const auto x = chord (amp);
                for (int slope : { 12, 24 })
                {
                    double ref = 0.0;
                    for (double d : { 0.0, 0.25, 0.5, 0.75, 1.0 })
                    {
                        BiquadFilter f; f.setSampleRate (kSampleRate); f.setType (FilterType::Lowpass);
                        f.setSlope (slope); f.setCutoff (2000.0); f.setResonance (0.707); f.setDrive (d);
                        std::vector<double> y;
                        for (double v : x) y.push_back (f.process ((float) v));
                        const double r = rmsOf (y, (size_t) (0.25 * kSampleRate));
                        if (d == 0.0) ref = r;
                        worst = std::max (worst, std::abs (db (r / ref)));
                    }
                }
            }
            std::cout << "        DRIVE 0 -> 1, chords at 0.15 / 0.5 / 1.0 per saw, SLOPE 12 and 24: worst level change " << worst << " dB" << std::endl;
            expect (worst <= 2.0, "DRIVE 0 -> 1: the level stays within 2 dB (both slopes, quiet to loud chords)");

            // Colour: a 220 Hz sine, its 3rd harmonic.
            auto h3 = [&] (double d)
            {
                BiquadFilter f; f.setSampleRate (kSampleRate); f.setType (FilterType::Lowpass);
                f.setSlope (12); f.setCutoff (8000.0); f.setResonance (0.707); f.setDrive (d);
                std::vector<double> y;
                for (int i = 0; i < (int) kSampleRate; ++i)
                {
                    const float o = f.process ((float) (0.5 * std::sin (twoPi * 220.0 * i / kSampleRate)));
                    if (i >= 12000) y.push_back (o);
                }
                return db (hannGoertzel (y, 660.0) / hannGoertzel (y, 220.0));
            };
            const double c0 = h3 (0.0), c1 = h3 (1.0);
            std::cout << "        220 Hz sine, H3/H1: DRIVE 0 " << c0 << " dB, DRIVE 1 " << c1 << " dB" << std::endl;
            expect (c0 < -80.0 && c1 > -30.0, "DRIVE changes the colour: a sine grows a 3rd harmonic");
        }

        {   // Rack: TYPE, SLOPE, CUTOFF, RESO, DRIVE, TRACK; SLOPE and DRIVE registered last.
            const auto ids = rack::countableParamIds (makeModuleDescriptor (Modules::filter()));
            const auto& params = Modules::filter().params;
            expect (ids.joinIntoString (",") == "filterType,filterSlope,filterCutoff,filterReso,filterDrive,filterTrack"
                        && params[params.size() - 2].id == ID::filterSlope && params.back().id == ID::filterDrive,
                    "FILTER rack order: TYPE, SLOPE, CUTOFF, RESO, DRIVE, TRACK; SLOPE and DRIVE registered last");
            Rig r;
            auto raw = [&r] (const juce::String& id) { return r.p->getAPVTS().getRawParameterValue (id)->load(); };
            expect (raw (ID::filterSlope) == 0.0f && raw (ID::filterDrive) == 0.0f
                        && raw (juce::String (Modules::kLayerBPrefix) + ID::filterSlope) == 0.0f
                        && raw (juce::String (Modules::kLayerBPrefix) + ID::filterDrive) == 0.0f,
                    "defaults: SLOPE 12, DRIVE 0, in layer A and layer B");
        }

        // MOD MATRIX: FILTER keeps CUTOFF 0, RESO 1; DRIVE is param 2.
        const int filterModule = ModDest::moduleIndexForLabel ("FILTER");
        expect (ModDest::numParams (filterModule) == 3
                    && ModDest::targetOf (filterModule, 0) == LFOTarget::FilterCutoff
                    && ModDest::targetOf (filterModule, 1) == LFOTarget::FilterResonance
                    && ModDest::targetOf (filterModule, 2) == LFOTarget::FilterDrive,
                "MOD MATRIX: FILTER keeps CUTOFF (0) and RESO (1), DRIVE appended as param 2");
        {
            // Engine: a C4 sine through the filter (12 dB, open). H3/H1 with DRIVE from the knob,
            // from Velocity -> FILTER . DRIVE (velocity 0.8 x 0.5 = DRIVE 0.4, like the knob at 0.4),
            // and from LFO 1 -> FILTER . DRIVE.
            auto h3 = [filterModule] (float knob, int source)   // source -1 = no route
            {
                Rig r;
                setParam (*r.p, ID::oscOn (1), 1.0f);  setParam (*r.p, ID::oscWave (1), (float) WaveformType::Sine);
                setParam (*r.p, ID::oscFreq (1), 262.0f); setParam (*r.p, ID::oscUniVoices (1), 1.0f);
                setParam (*r.p, ID::oscOn (2), 0.0f);  setParam (*r.p, ID::oscOn (3), 0.0f);
                setParam (*r.p, ID::filterOn, 1.0f);   setParam (*r.p, ID::filterType, 0.0f);
                setParam (*r.p, ID::filterCutoff, 12000.0f);
                setParam (*r.p, ID::filterDrive, knob);
                setParam (*r.p, ID::lfoOn (1), source == (int) ModSource::LFO1 ? 1.0f : 0.0f);
                setParam (*r.p, ID::lfoDepth (1), 1.0f);
                setParam (*r.p, ID::modMatrixOn, 0.0f);
                setParam (*r.p, ID::sustain, 1.0f);
                if (source >= 0)
                {
                    setParam (*r.p, ID::modMatrixOn, 1.0f);
                    setParam (*r.p, ID::modSlotSource (1), (float) source);
                    setParam (*r.p, ID::modSlotModule (1), (float) filterModule);
                    setParam (*r.p, ID::modSlotParam (1),  2.0f);
                    setParam (*r.p, ID::modSlotAmount (1), 1.0f);
                }
                r.block ({ { 0, juce::MidiMessage::noteOn (1, 60, 0.8f) } });
                r.run (0.2);
                std::vector<double> x;
                for (int b = 0; b < (int) (2.0 * kSampleRate / kBlock); ++b)
                {
                    r.block();
                    const float* d = r.buf.getReadPointer (0);
                    x.insert (x.end(), d, d + kBlock);
                }
                return hannGoertzel (x, 3.0 * 262.0) / std::max (hannGoertzel (x, 262.0), 1.0e-12);
            };
            const double plain = db (h3 (0.0f, -1)), knob = db (h3 (0.4f, -1));
            const double vel = db (h3 (0.0f, (int) ModSource::Velocity)), lfo = db (h3 (0.0f, (int) ModSource::LFO1));
            std::cout << "        engine C4 sine, H3/H1: DRIVE 0 " << plain << " dB, knob 0.4 " << knob << " dB, Velocity -> DRIVE "
                      << vel << " dB, LFO 1 -> DRIVE " << lfo << " dB" << std::endl;
            expect (knob > plain + 20.0, "engine: the DRIVE knob saturates (H3 up by more than 20 dB)");
            expect (std::abs (vel - knob) < 1.0, "engine: Velocity -> FILTER . DRIVE (0.8 x 0.5) sounds like the knob at 0.4");
            expect (lfo > plain + 20.0, "engine: LFO 1 -> FILTER . DRIVE moves the drive");
        }

        {   // Preset: SLOPE and DRIVE come back; a file without them loads as SLOPE 12, DRIVE 0.
            Rig built;
            setParam (*built.p, ID::filterSlope, 1.0f);
            setParam (*built.p, ID::filterDrive, 0.6f);
            const auto v = PresetIO::toVar (built.p->getAPVTS(), "slope");
            Rig fresh;
            PresetIO::applyVar (fresh.p->getAPVTS(), v);
            auto raw = [&fresh] (const juce::String& id) { return fresh.p->getAPVTS().getRawParameterValue (id)->load(); };
            const bool back = raw (ID::filterSlope) == 1.0f && std::abs (raw (ID::filterDrive) - 0.6f) < 1.0e-4f;
            if (auto* filt = v.getProperty ("LayerA", {}).getProperty ("Filter", {}).getDynamicObject())   // the patch lives in LayerA (FormatVersion 11+)
            {
                filt->removeProperty ("Slope");
                filt->removeProperty ("Drive");
            }
            PresetIO::applyVar (fresh.p->getAPVTS(), v);
            std::cout << "        save -> load: SLOPE " << (back ? "and DRIVE back" : "or DRIVE LOST") << std::endl;
            expect (back && raw (ID::filterSlope) == 0.0f && raw (ID::filterDrive) == 0.0f,
                    "preset save -> load: SLOPE 24 and DRIVE 0.6 come back; without the keys (old file): SLOPE 12, DRIVE 0");
        }

        {   // CPU (AC 6, a note, no assert): 16 voices (A+B, 8 keys), Stereo-Pan, 5 s.
            auto timeIt = [] (bool heavy)
            {
                Rig r;
                setParam (*r.p, ID::layerFocus, 2.0f);
                setParam (*r.p, ID::outputMode, 2.0f);   // Stereo-Pan
                for (const juce::String pre : { juce::String(), juce::String (Modules::kLayerBPrefix) })
                {
                    setParam (*r.p, pre + ID::filterOn, 1.0f);
                    setParam (*r.p, pre + ID::filterSlope, heavy ? 1.0f : 0.0f);
                    setParam (*r.p, pre + ID::filterDrive, heavy ? 0.5f : 0.0f);
                    setParam (*r.p, pre + ID::filterReso, 3.0f);
                    setParam (*r.p, pre + ID::sustain, 1.0f);
                }
                juce::MidiBuffer m;
                for (int k = 0; k < 8; ++k) m.addEvent (juce::MidiMessage::noteOn (1, 48 + 3 * k, 0.8f), 0);
                r.buf.clear(); r.p->processBlock (r.buf, m);
                const double t0 = juce::Time::getMillisecondCounterHiRes();
                r.run (5.0);
                return juce::Time::getMillisecondCounterHiRes() - t0;
            };
            const double light = timeIt (false), heavy = timeIt (true);
            std::cout << "        CPU, 16 voices (A+B), Stereo-Pan, 5 s: SLOPE 12 / DRIVE 0 " << light << " ms, SLOPE 24 / DRIVE 0.5 "
                      << heavy << " ms (" << (100.0 * heavy / 5000.0) << " % of real time)" << std::endl;
        }
    }

    // OSC wave view (Story 21.12): the pure render helper and the modulation mapping the picture is
    // drawn with. ROUND visibly rounds a saw, the result is normalised to +-1 (AMP plays no part),
    // a SuperSaw renders the same samples twice (no flicker from random phases), and a fed offset
    // lands on the effective value the voice computes (the pre-21.12 voice formulas, restated).
    void waveViewChecks()
    {
        using namespace Parameters;
        std::cout << "OSC wave view" << std::endl;
        auto maxStep = [] (const std::vector<float>& w)
        {
            float m = 0.0f;
            for (size_t k = 1; k < w.size(); ++k) m = std::max (m, std::abs (w[k] - w[k - 1]));
            return m;
        };
        auto peakOf = [] (const std::vector<float>& w)
        {
            float m = 0.0f;
            for (float v : w) m = std::max (m, std::abs (v));
            return m;
        };
        OscViewParams saw;
        saw.wave = WaveformType::Sawtooth;
        OscViewParams sawRound = saw;
        sawRound.round = 1.0;
        const auto w0 = renderWavePeriod (saw, 128), w1 = renderWavePeriod (sawRound, 128);
        std::cout << "        saw max step per sample: ROUND 0 " << maxStep (w0) << ", ROUND 1 " << maxStep (w1) << std::endl;
        expect (w0.size() == 256 && w1.size() == 256, "two periods of n samples each");
        expect (maxStep (w1) < 0.5f * maxStep (w0), "saw: ROUND 1 has a far smaller max slope than ROUND 0 (rounded corners)");

        bool normalised = true;
        for (auto w : { WaveformType::Sine, WaveformType::Sawtooth, WaveformType::Square, WaveformType::Triangle, WaveformType::SuperSaw })
            for (double r : { 0.0, 0.5, 1.0 })
                for (double fb : { 0.0, 0.6 })
                {
                    OscViewParams v; v.wave = w; v.round = r; v.feedback = fb; v.voices = 3; v.detuneCents = 20.0;
                    normalised = normalised && std::abs (peakOf (renderWavePeriod (v, 128)) - 1.0f) < 1.0e-6f;
                }
        expect (normalised, "every wave x ROUND x FB (3 unison voices): peak exactly 1 (shape, not level)");

        OscViewParams ss; ss.wave = WaveformType::SuperSaw; ss.detuneCents = 60.0; ss.ssMix = 0.4;
        expect (renderWavePeriod (ss, 128) == renderWavePeriod (ss, 128), "SuperSaw: the same values render the same samples twice");
        OscViewParams ss2 = ss; ss2.detuneCents = 90.0;
        expect (renderWavePeriod (ss, 128) != renderWavePeriod (ss2, 128), "SuperSaw: DETUNE changes the picture");

        OscViewParams sine; sine.wave = WaveformType::Sine;
        OscViewParams sineFb = sine; sineFb.feedback = 0.6;
        expect (renderWavePeriod (sine, 128) != renderWavePeriod (sineFb, 128), "Sine: FB 0.6 changes the shape");

        // The mapping: OscMod against the voice's formulas as they stood before 21.12 moved them.
        bool same = true;
        for (double base : { 0.0, 0.3, 0.9 })
            for (float g : { -1.0f, 0.0f, 0.35f, 1.0f })
                for (float o : { -0.5f, 0.0f, 0.7f })
                {
                    same = same && OscMod::feedback (base, g, o) == std::clamp (base + g * 0.5 + o * 0.5, 0.0, 1.0);
                    same = same && OscMod::round (base, g, o) == std::clamp (base + g * 0.5 + o * 0.5, 0.0, 1.0);
                    same = same && OscMod::detuneCents (base * 100.0, g, o) == std::clamp (base * 100.0 + g * 50.0 + o * 50.0, 0.0, 100.0);
                    for (double vb : { 1.0, 4.0, 7.0 })
                        same = same && OscMod::voices (vb, g, o) == juce::roundToInt (std::clamp (vb + g * 3.0 + o * 3.0, 1.0, 7.0));
                }
        expect (same, "OscMod: FB, ROUND, DETUNE, VOICES == the voice's scaling and clamps");

        // The view itself, on layer B's OSC 2: knob values from the APVTS plus a fed offset.
        {
            Rig r;
            const juce::String b (Modules::kLayerBPrefix);
            setParam (*r.p, b + ID::oscWave (2), (float) WaveformType::Sawtooth);
            setParam (*r.p, b + ID::oscRound (2), 0.2f);
            setParam (*r.p, b + ID::oscFeedback (2), 0.1f);
            setParam (*r.p, b + ID::oscUniDetune (2), 0.3f);
            setParam (*r.p, b + ID::oscUniVoices (2), 2.0f);
            OscWaveDisplay view (r.p->getAPVTS(), juce::Colours::white, 2, b);
            rack::LiveModFeed feed {};
            feed.osc[1][ModDest::oscParamSlot (LFOTarget::OscRound)] = 0.4f;        // own: OSC 2
            feed.byTarget[(size_t) LFOTarget::OscRound]               = 0.2f;        // "Alle OSC"
            feed.osc[0][ModDest::oscParamSlot (LFOTarget::OscFeedback)] = 1.0f;     // OSC 1's: not ours
            feed.osc[1][ModDest::oscParamSlot (LFOTarget::OscDetune)] = 0.5f;
            feed.byTarget[(size_t) LFOTarget::OscVoices]              = 0.5f;
            view.setLiveFeed (feed);
            const auto v = view.currentParams();
            std::cout << "        B OSC 2 view: ROUND " << v.round << ", FB " << v.feedback << ", DETUNE " << v.detuneCents
                      << " ct, VOICES " << v.voices << std::endl;
            const float rnd = r.p->getAPVTS().getRawParameterValue (b + ID::oscRound (2))->load();
            const float fbk = r.p->getAPVTS().getRawParameterValue (b + ID::oscFeedback (2))->load();
            const float det = r.p->getAPVTS().getRawParameterValue (b + ID::oscUniDetune (2))->load();
            expect (v.wave == WaveformType::Sawtooth
                        && v.round == std::clamp ((double) rnd + 0.2f * 0.5 + 0.4f * 0.5, 0.0, 1.0)
                        && v.feedback == (double) fbk
                        && v.detuneCents == std::clamp (det * 100.0 + 0.5f * 50.0, 0.0, 100.0)
                        && v.voices == juce::roundToInt (std::clamp (2.0 + 0.5f * 3.0, 1.0, 7.0)),
                    "view: knobs + this OSC's own and the Alle OSC offsets, another OSC's ignored, layer B's params");
        }

        // The hand-off ModuleFrame -> LiveFeedReceiver: a headless OSC 1 frame with the view as its
        // Display cell. The frame's feed moves the picture; with the module off it falls back to the knob.
        {
            Rig r;
            auto& a = r.p->getAPVTS();
            setParam (*r.p, ID::oscOn (1), 1.0f);
            setParam (*r.p, ID::oscWave (1), (float) WaveformType::Sawtooth);
            setParam (*r.p, ID::oscRound (1), 0.2f);
            OscWaveDisplay view (a, juce::Colours::white, 1);
            auto d = makeModuleDescriptor (Modules::osc (1));
            d.body.push_back (rack::Display { &view, 12 });   // 21.2: as the editor builds it
            d.collapseTitle = "WAVE"; d.collapsedSize = rack::SizeClass::W10H1; d.startCollapsed = true;
            rack::ModuleFrame frame (a, d);
            rack::LiveModFeed feed {};
            feed.osc[0][ModDest::oscParamSlot (LFOTarget::OscRound)] = 0.4f;
            frame.updateLiveFeed (feed, 1.0);
            const double knob = a.getRawParameterValue (ID::oscRound (1))->load();
            const double fed = view.currentParams().round;
            setParam (*r.p, ID::oscOn (1), 0.0f);
            frame.updateLiveFeed (feed, 1.0);
            const double off = view.currentParams().round;
            std::cout << "        frame feed: knob ROUND " << knob << ", fed " << fed << ", module off " << off << std::endl;
            expect (fed == OscMod::round (knob, 0.0, 0.4f) && fed > knob + 0.1,
                    "frame: updateLiveFeed hands the feed to the wave view (ROUND moves)");
            expect (off == knob, "frame: module off -> the view falls back to the knob value");
        }

        // The voice's FB / DETUNE / VOICES / ROUND routes now go through OscMod: Velocity (127 = 1.0)
        // -> OSC 1 . X and -> Alle OSC . X must sound like the knob set to base + offset x scale,
        // and unlike the knob at base. Renders compared as relative RMS of the difference.
        {
            const int osc1Module = ModDest::moduleIndexForLabel ("OSC 1");
            const int allModule  = ModDest::moduleIndexForLabel ("Alle OSC");
            auto paramOf = [osc1Module] (LFOTarget t)
            {
                for (int k = 0; k < ModDest::numParams (osc1Module); ++k)
                    if (ModDest::targetOf (osc1Module, k) == t) return k;
                return -1;
            };
            struct Case { const char* name; LFOTarget target; juce::String id; float base, routedKnob; WaveformType wave; };
            const Case cases[] = {
                { "FB",     LFOTarget::OscFeedback, ID::oscFeedback (1),  0.2f, 0.7f, WaveformType::Sine },       // +1 x 0.5
                { "DETUNE", LFOTarget::OscDetune,   ID::oscUniDetune (1), 0.1f, 0.6f, WaveformType::Sawtooth },   // +1 x 50 ct
                { "VOICES", LFOTarget::OscVoices,   ID::oscUniVoices (1), 2.0f, 5.0f, WaveformType::Sawtooth },   // +1 x 3
                { "ROUND",  LFOTarget::OscRound,    ID::oscRound (1),     0.3f, 0.8f, WaveformType::Sawtooth },   // +1 x 0.5
            };
            auto render = [] (const Case& c, float knob, int module, int param)
            {
                Rig r;
                setParam (*r.p, ID::oscOn (1), 1.0f);  setParam (*r.p, ID::oscWave (1), (float) c.wave);
                setParam (*r.p, ID::oscFreq (1), 262.0f);
                setParam (*r.p, ID::oscUniVoices (1), c.target == LFOTarget::OscVoices ? 1.0f : 3.0f);
                setParam (*r.p, ID::oscUniDetune (1), 0.2f);
                setParam (*r.p, ID::oscOn (2), 0.0f);  setParam (*r.p, ID::oscOn (3), 0.0f);
                setParam (*r.p, ID::filterOn, 0.0f);   setParam (*r.p, ID::lfoOn (1), 0.0f);
                setParam (*r.p, ID::modMatrixOn, 0.0f);
                setParam (*r.p, ID::sustain, 1.0f);
                setParam (*r.p, c.id, knob);
                if (module >= 0)
                {
                    setParam (*r.p, ID::modMatrixOn, 1.0f);
                    setParam (*r.p, ID::modSlotSource (1), (float) (int) ModSource::Velocity);
                    setParam (*r.p, ID::modSlotModule (1), (float) module);
                    setParam (*r.p, ID::modSlotParam (1),  (float) param);
                    setParam (*r.p, ID::modSlotAmount (1), 1.0f);
                }
                r.block ({ { 0, juce::MidiMessage::noteOn (1, 60, (juce::uint8) 127) } });
                std::vector<double> x;
                for (int b = 0; b < (int) (0.5 * kSampleRate / kBlock); ++b)
                {
                    r.block();
                    const float* d = r.buf.getReadPointer (0);
                    x.insert (x.end(), d, d + kBlock);
                }
                return x;
            };
            auto relDiff = [] (const std::vector<double>& u, const std::vector<double>& v)
            {
                double e = 0.0, ref = 0.0;
                for (size_t k = 0; k < std::min (u.size(), v.size()); ++k) { e += (u[k] - v[k]) * (u[k] - v[k]); ref += v[k] * v[k]; }
                return std::sqrt (e / std::max (ref, 1.0e-30));
            };
            for (const auto& c : cases)
            {
                const int param = paramOf (c.target);
                const auto knobAt   = render (c, c.routedKnob, -1, -1);
                const auto atBase   = render (c, c.base, -1, -1);
                const auto viaOsc1  = render (c, c.base, osc1Module, param);
                const auto viaAll   = render (c, c.base, allModule, param);
                const double dOsc = relDiff (viaOsc1, knobAt), dAll = relDiff (viaAll, knobAt), dBase = relDiff (atBase, knobAt);
                std::cout << "        " << c.name << ": route OSC 1 vs knob " << dOsc << ", Alle OSC vs knob " << dAll
                          << ", knob at base vs knob " << dBase << std::endl;
                const juce::String what = juce::String ("engine: Velocity -> OSC 1 / Alle OSC . ") + c.name
                                        + " == the knob at base + offset x scale (OscMod in the voice)";
                expect (param >= 0 && dOsc < 1.0e-3 && dAll < 1.0e-3 && dBase > 1.0e-2, what.toRawUTF8());
            }
        }

        // A real rate, not a toy one: the same parameters at two (fs, f0) pairs give nearly the same
        // normalised picture. A sine (also with FB) matches closely; a naive saw / square / SuperSaw
        // only up to where its edges fall on the sample grid (a point or two per edge). FB on those
        // corner waves is left out on purpose: self-FM on a naive edge depends on the samples per
        // period, so the SOUND differs between pitches, and the picture rightly shows the 220 Hz one.
        {
            double worstSine = 0.0, worstEdges = 0.0;
            auto rms = [] (const OscViewParams& v)
            {
                const auto x = renderWavePeriod (v, 128, 48000.0, 220.0), y = renderWavePeriod (v, 128, 44100.0, 180.0);
                double e = 0.0;
                for (size_t k = 0; k < x.size(); ++k) e += (x[k] - y[k]) * (x[k] - y[k]);
                return std::sqrt (e / (double) x.size());
            };
            for (auto w : { WaveformType::Sine, WaveformType::Sawtooth, WaveformType::Square, WaveformType::Triangle, WaveformType::SuperSaw })
                for (double r : { 0.0, 0.05, 0.6 })
                    for (double fb : { 0.0, 0.6 })
                    {
                        if (w != WaveformType::Sine && fb > 0.0) continue;
                        OscViewParams v; v.wave = w; v.round = r; v.feedback = fb; v.voices = 3; v.detuneCents = 20.0;
                        auto& worst = (w == WaveformType::Sine) ? worstSine : worstEdges;
                        worst = std::max (worst, rms (v));
                    }
            std::cout << "        48 kHz / 220 Hz vs 44.1 kHz / 180 Hz, worst RMS difference: sine (FB 0 / 0.6) " << worstSine
                      << ", saw / square / triangle / SuperSaw (FB 0) " << worstEdges << std::endl;
            expect (worstSine < 0.01 && worstEdges < 0.2, "the picture is nearly the same at two real (fs, f0) pairs");
        }
    }

    // Layer B in presets (review group 2): a B that differs from Init survives a save/load, an
    // untouched B is not written, and the LOAD scopes keep or replace B as documented.
    void presetChecks()
    {
        using namespace Parameters;
        const juce::String b (Modules::kLayerBPrefix);
        std::cout << "Presets with layer B" << std::endl;
        auto rawOf = [] (SynthyProcessor& p, const juce::String& id) { return p.getAPVTS().getRawParameterValue (id)->load(); };

        Rig built;   // a layer B of its own: cutoff, a matrix routing, Split
        setParam (*built.p, b + ID::filterCutoff, 1234.0f);
        setParam (*built.p, b + ID::modSlotModule (2), 1.0f);   // a routing in slot 2
        setParam (*built.p, ID::layerMode, 2.0f);
        setParam (*built.p, ID::layerFocus, 2.0f);              // saved with A+B lit
        const auto json = juce::JSON::toString (PresetIO::toVar (built.p->getAPVTS(), "st"), false, 12);
        expect (juce::JSON::parse (json)["LayerB"].isObject(), "a B of its own is written as LayerB");
        // Every parameter but PERC's KIT: a fresh processor may still be fetching its kit in the
        // background, and the file then carries the pending name - a load-timing matter, not B's.
        auto sameState = [] (SynthyProcessor& x, SynthyProcessor& y)
        {
            int bad = 0;
            for (auto* p : x.getParameters())
                if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (p); rp != nullptr && rp->paramID != Parameters::ID::percKit)
                    if (auto* q = y.getAPVTS().getParameter (rp->paramID); q == nullptr || std::abs (q->getValue() - rp->getValue()) > 1.0e-6f)
                        if (bad++ < 5) std::cerr << "        differs: " << rp->paramID << std::endl;
            return bad;
        };
        {
            Rig fresh;
            PresetIO::applyVar (fresh.p->getAPVTS(), juce::JSON::parse (json));
            expect (sameState (*built.p, *fresh.p) == 0, "save -> load: every parameter back, B included");
        }
        {
            Rig init;   // RESET: B carries its Init bass, untouched
            const auto v = PresetIO::toVar (init.p->getAPVTS(), "init");
            expect (! v["LayerB"].isObject(), "B at its Init sound is not written (single-layer file)");
            Rig other;
            setParam (*other.p, b + ID::filterCutoff, 555.0f);   // a different B before the load
            PresetIO::applyVar (other.p->getAPVTS(), juce::JSON::parse (juce::JSON::toString (v, false, 12)));
            expect (sameState (*init.p, *other.p) == 0, "a file without LayerB loads B as its Init sound (LiveState after a restart)");
        }

        // LOAD scopes on a copy of a shipped v10 demo (no LayerB) and on the file written above.
        const auto demo = juce::File::getCurrentWorkingDirectory().getChildFile ("DemoPresets/Matrix Demo.jass");
        if (! demo.existsAsFile()) { expect (false, "DemoPresets/Matrix Demo.jass found (run from the repo root)"); return; }
        const auto tmpOld = juce::File::createTempFile (".jass");
        const auto tmpB   = juce::File::createTempFile (".jass");
        demo.copyFileTo (tmpOld);
        tmpB.replaceWithText (json);
        {
            Rig r;   // the player's B: cutoff 777, Split
            setParam (*r.p, b + ID::filterCutoff, 777.0f);
            setParam (*r.p, ID::layerMode, 2.0f);
            PresetIO::loadPreset (r.p->getAPVTS(), tmpOld, PresetIO::LoadScope::Whole);
            expect (std::abs (rawOf (*r.p, b + ID::filterCutoff) - 777.0f) < 0.5f && juce::roundToInt (rawOf (*r.p, ID::layerMode)) == 2,
                    "A+B load of a file without LayerB keeps B and the mode");
            setParam (*r.p, b + ID::filterCutoff, 777.0f);
            setParam (*r.p, ID::layerFocus, 0.0f);
            PresetIO::loadPreset (r.p->getAPVTS(), tmpB, PresetIO::LoadScope::KeepLayerB);
            expect (std::abs (rawOf (*r.p, b + ID::filterCutoff) - 1234.0f) < 0.5f,
                    "A-only load of a file WITH LayerB loads it whole (2026-11-23)");
            expect (juce::roundToInt (rawOf (*r.p, ID::layerFocus)) == 2 && juce::roundToInt (rawOf (*r.p, ID::layerMode)) == 2,
                    "a two-layer file brings its A / B selection and its split");
            PresetIO::loadPreset (r.p->getAPVTS(), tmpB, PresetIO::LoadScope::Whole);
            expect (std::abs (rawOf (*r.p, b + ID::filterCutoff) - 1234.0f) < 0.5f, "A+B load of a file with LayerB replaces B");
        }
        {
            // LOAD with B selected: the file's sound lands on B's ids; A and the instrument stay.
            Rig ref;   // what the file's layer A looks like, loaded the ordinary way
            PresetIO::loadPreset (ref.p->getAPVTS(), tmpOld, PresetIO::LoadScope::KeepLayerB);
            Rig r;
            setParam (*r.p, ID::filterCutoff, 777.0f);
            setParam (*r.p, ID::layerMode, 2.0f);
            PresetIO::loadPreset (r.p->getAPVTS(), tmpOld, PresetIO::LoadScope::IntoLayerB);
            int bad = 0;
            for (const auto& id : Modules::layeredParamIds())
                if (id != ID::samplerSet)   // a set index is session-local; resolved by name, maybe still loading
                    if (std::abs (rawOf (*r.p, b + id) - rawOf (*ref.p, id)) > 1.0e-4f)
                        if (bad++ < 5) std::cerr << "        B differs from the file: " << id << std::endl;
            expect (bad == 0, "load into B: the file's sound is on layer B");
            expect (std::abs (rawOf (*r.p, ID::filterCutoff) - 777.0f) < 0.5f && juce::roundToInt (rawOf (*r.p, ID::layerMode)) == 2,
                    "load into B: layer A and the mode untouched");
        }
        tmpOld.deleteFile();
        tmpB.deleteFile();

        // ---- Story 21.8: the figure travels with its layer ---------------------------------------
        std::cout << "STEP SEQ per layer in presets (FormatVersion 12)" << std::endl;
        auto figureIs = [] (const StepPattern& f, int pitch0) { return f.on (0) && f.pitch (0) == pitch0 && f.lastUsed() == 0; };
        {
            Rig src;   // B's own figure + B's STEP SEQ on, A without one
            auto& fb = src.p->getPatterns().steps[1];
            fb.setOn (0, true); fb.setPitch (0, 7);
            setParam (*src.p, b + ID::seqOn, 1.0f);
            const auto v = PresetIO::toVar (src.p->getAPVTS(), "fig");
            expect (v["LayerB"]["StepSeq"]["Steps"].isArray(), "B's figure is written inside LayerB.StepSeq");
            expect (! v["Instrument"]["StepSeq"].isObject(), "no StepSeq left in Instrument");
            Rig dst;
            PresetIO::applyVar (dst.p->getAPVTS(), juce::JSON::parse (juce::JSON::toString (v, false, 12)));
            expect (figureIs (dst.p->getPatterns().steps[1], 7) && dst.p->getPatterns().steps[0].lastUsed() < 0,
                    "save -> load: B's figure back in B, A's stays empty");
            expect (rawOf (*dst.p, b + ID::seqOn) > 0.5f, "...and B's STEP SEQ switch with it");
        }
        // A v11 file: STEP SEQ (with a TARGET) and ARP lived in "Instrument". Built from a v12 file by
        // moving the objects back, as a v11 writer had them.
        auto asV11 = [] (juce::var v, const juce::String& target)
        {
            v.getDynamicObject()->setProperty ("FormatVersion", 11);
            auto* inst = v["Instrument"].getDynamicObject();
            auto* la   = v["LayerA"].getDynamicObject();
            auto seq = la->getProperty ("StepSeq");
            seq.getDynamicObject()->setProperty ("LayerTarget", target);
            inst->setProperty ("StepSeq", seq);
            inst->setProperty ("Arp", la->getProperty ("Arp"));
            la->removeProperty ("StepSeq");
            la->removeProperty ("Arp");
            return v;
        };
        {
            Rig src;   // A's figure, A's STEP SEQ on
            auto& fa = src.p->getPatterns().steps[0];
            fa.setOn (0, true); fa.setPitch (0, 5);
            setParam (*src.p, ID::seqOn, 1.0f);
            setParam (*src.p, ID::seqLength, 12.0f);
            const auto text = juce::JSON::toString (PresetIO::toVar (src.p->getAPVTS(), "v11"), false, 12);
            {
                Rig dst;
                PresetIO::applyVar (dst.p->getAPVTS(), asV11 (juce::JSON::parse (text), "B"));
                const auto& pt = dst.p->getPatterns();
                expect (figureIs (pt.steps[1], 5) && pt.steps[0].lastUsed() < 0, "v11 TARGET B: the figure lands in B, A stays empty");
                expect (rawOf (*dst.p, b + ID::seqOn) > 0.5f && rawOf (*dst.p, ID::seqOn) < 0.5f
                        && std::abs (rawOf (*dst.p, b + ID::seqLength) - 12.0f) < 0.5f, "v11 TARGET B: B's STEP SEQ on with the file's LEN, A's off");
            }
            {
                Rig dst;
                PresetIO::applyVar (dst.p->getAPVTS(), asV11 (juce::JSON::parse (text), "A+B"));
                const auto& pt = dst.p->getPatterns();
                expect (figureIs (pt.steps[0], 5) && figureIs (pt.steps[1], 5), "v11 TARGET A+B: the figure in both layers");
            }
            {
                Rig dst;
                PresetIO::applyVar (dst.p->getAPVTS(), asV11 (juce::JSON::parse (text), "Auto"));
                const auto& pt = dst.p->getPatterns();
                expect (figureIs (pt.steps[0], 5) && pt.steps[1].lastUsed() < 0 && rawOf (*dst.p, ID::seqOn) > 0.5f,
                        "v11 TARGET Auto: the figure in A, as before");
            }
        }
        {
            // A single-layer file keeps the player's B — its figure included; a two-layer file
            // brings its own B figure whatever is lit (2026-11-23).
            const auto tmpF = juce::File::createTempFile (".jass");   // with a LayerB of its own
            const auto tmp1 = juce::File::createTempFile (".jass");   // layer A only
            {
                Rig one;   // untouched B: no LayerB in the file
                one.p->getPatterns().steps[0].setOn (0, true);
                tmp1.replaceWithText (juce::JSON::toString (PresetIO::toVar (one.p->getAPVTS(), "one"), false, 12));
                Rig src;   // a different B figure and sound
                auto& fb = src.p->getPatterns().steps[1];
                fb.setOn (0, true); fb.setPitch (0, 3);
                setParam (*src.p, b + ID::filterCutoff, 1234.0f);
                tmpF.replaceWithText (juce::JSON::toString (PresetIO::toVar (src.p->getAPVTS(), "f"), false, 12));
            }
            expect (! juce::JSON::parse (tmp1)["LayerB"].isObject(), "an untouched B stays out of the file");
            Rig r;
            auto& fb = r.p->getPatterns().steps[1];
            fb.setOn (0, true); fb.setPitch (0, 9);
            PresetIO::loadPreset (r.p->getAPVTS(), tmp1, PresetIO::LoadScope::KeepLayerB);
            expect (figureIs (r.p->getPatterns().steps[1], 9), "a single-layer load keeps B's figure");
            PresetIO::loadPreset (r.p->getAPVTS(), tmpF, PresetIO::LoadScope::KeepLayerB);
            expect (figureIs (r.p->getPatterns().steps[1], 3), "a two-layer load brings its B figure, A alone lit");
            fb.setPitch (0, 9);
            PresetIO::loadPreset (r.p->getAPVTS(), tmpF, PresetIO::LoadScope::Whole);
            expect (figureIs (r.p->getPatterns().steps[1], 3), "A+B load brings the file's B figure");
            tmpF.deleteFile();
            tmp1.deleteFile();
        }

        // ---- code review 2026-11-24, group 2 ----------------------------------------------------
        std::cout << "Latch root per lane through presets" << std::endl;
        {
            Rig src;
            src.p->getPatterns().steps[0].setOn (0, true);
            src.p->getPatterns().steps[1].setOn (0, true);
            PresetIO::hooks (src.p->getAPVTS()).applySeqLatchRoot (0, 60);
            PresetIO::hooks (src.p->getAPVTS()).applySeqLatchRoot (1, 50);
            const auto v = PresetIO::toVar (src.p->getAPVTS(), "latch");
            Rig dst;
            PresetIO::applyVar (dst.p->getAPVTS(), juce::JSON::parse (juce::JSON::toString (v, false, 12)));
            expect (dst.p->getSeqLatchRoot (0) == 60 && dst.p->getSeqLatchRoot (1) == 50, "save -> load: A latched on 60, B on 50");
        }
        std::cout << "A B figure or a B latch alone makes the file two-layer" << std::endl;
        {
            Rig fig;   // B's figure only: no B parameter changed, B's STEP SEQ off
            fig.p->getPatterns().steps[1].setOn (2, true);
            expect (PresetIO::toVar (fig.p->getAPVTS(), "f")["LayerB"].isObject(), "a B figure alone is written (LayerB)");
            Rig lat;   // B latched only, empty figure
            PresetIO::hooks (lat.p->getAPVTS()).applySeqLatchRoot (1, 50);
            expect (PresetIO::toVar (lat.p->getAPVTS(), "l")["LayerB"].isObject(), "a B latch alone is written (LayerB)");
        }
        std::cout << "Load into B carries the figure into B and leaves A's" << std::endl;
        {
            const auto tmpS = juce::File::createTempFile (".jass");
            {
                Rig src;   // a single-layer file whose layer A has a figure
                auto& fa = src.p->getPatterns().steps[0];
                fa.setOn (0, true); fa.setPitch (0, 4);
                setParam (*src.p, ID::seqOn, 1.0f);
                tmpS.replaceWithText (juce::JSON::toString (PresetIO::toVar (src.p->getAPVTS(), "s"), false, 12));
            }
            Rig r;
            auto& fa = r.p->getPatterns().steps[0];
            fa.setOn (0, true); fa.setPitch (0, 9);   // the player's A figure
            PresetIO::loadPreset (r.p->getAPVTS(), tmpS, PresetIO::LoadScope::IntoLayerB);
            expect (figureIs (r.p->getPatterns().steps[1], 4), "load into B: the file's figure is B's");
            expect (figureIs (r.p->getPatterns().steps[0], 9), "load into B: A's figure untouched");
            expect (rawOf (*r.p, b + ID::seqOn) > 0.5f, "load into B: B's STEP SEQ on, as in the file");
            tmpS.deleteFile();
        }
        std::cout << "21.13: what a load into B leaves out (beat / tempo)" << std::endl;
        {
            auto left = [] (const char* json, double tempo) { return PresetIO::leftOutByLayerLoad (juce::JSON::parse (juce::String (json)), tempo); };
            const char* v10 = R"({"FormatVersion":10,"Master":{"Tempo":156},"Perc":{"Enabled":true,"Lanes":[{"Steps":"...."},{"Steps":"X...X..."}]}})";
            auto l = left (v10, 130.0);
            expect (l.beat && l.tempo, "21.13 v10 root file: beat and tempo left out");
            l = left (v10, 156.0);
            expect (l.beat && ! l.tempo, "21.13 v10 root file at its own tempo: beat only");
            const char* v12 = R"({"FormatVersion":12,"Instrument":{"Master":{"Tempo":156},"Perc":{"Enabled":true,"Lanes":[{"Steps":"..X."}]}},"LayerA":{"StepSeq":{"Enabled":true}}})";
            l = left (v12, 130.0);
            expect (l.beat && l.tempo, "21.13 v12 Instrument file: beat and tempo left out");
            l = left (R"({"FormatVersion":12,"Instrument":{"Master":{"Tempo":156},"Perc":{"Enabled":true,"Lanes":[{"Steps":"...."}]}},"LayerA":{}})", 130.0);
            expect (! l.any(), "21.13 PERC on without hits: nothing left out");
            l = left (R"({"FormatVersion":12,"Instrument":{"Master":{"Tempo":156},"Perc":{"Enabled":false,"Lanes":[{"Steps":"X..."}]}},"LayerA":{}})", 130.0);
            expect (! l.any(), "21.13 PERC off with hits: nothing left out");
            const char* arp = R"({"FormatVersion":12,"Instrument":{"Master":{"Tempo":156}},"LayerA":{"Arp":{"Enabled":true}}})";
            l = left (arp, 130.0);
            expect (! l.beat && l.tempo, "21.13 ARP only: tempo only");
            l = left (arp, 156.04);
            expect (! l.any(), "21.13 ARP at an equal tempo: nothing left out");
            l = left (R"({"FormatVersion":11,"Instrument":{"Master":{"Tempo":156},"StepSeq":{"Enabled":true}},"LayerA":{}})", 130.0);
            expect (! l.beat && l.tempo, "21.13 v11 STEP SEQ in Instrument: tempo");
            l = left (R"({"FormatVersion":12,"Instrument":{"Master":{"Tempo":156}},"LayerA":{"StepSeq":{"Enabled":false}}})", 130.0);
            expect (! l.any(), "21.13 a plain sound at another tempo: nothing left out");
        }
        std::cout << "A stored Dual and a develop B ON file read as no split" << std::endl;
        {
            Rig base;
            const auto text = juce::JSON::toString (PresetIO::toVar (base.p->getAPVTS(), "d"), false, 12);
            auto withLayers = [&text] (int version, juce::DynamicObject* lay)
            {
                auto v = juce::JSON::parse (text);
                v.getDynamicObject()->setProperty ("FormatVersion", version);
                v["Instrument"].getDynamicObject()->setProperty ("Layers", juce::var (lay));
                return v;
            };
            {
                auto* lay = new juce::DynamicObject(); lay->setProperty ("Mode", "Dual");
                Rig r; r.set (ID::layerMode, 2.0f);
                PresetIO::applyVar (r.p->getAPVTS(), withLayers (12, lay));
                expect (juce::roundToInt (rawOf (*r.p, ID::layerMode)) == 0, "Mode Dual reads as no split");
            }
            {
                auto* lay = new juce::DynamicObject(); lay->setProperty ("BOn", true); lay->setProperty ("Mode", "Layer");
                Rig r; r.set (ID::layerMode, 2.0f);
                PresetIO::applyVar (r.p->getAPVTS(), withLayers (11, lay));
                expect (juce::roundToInt (rawOf (*r.p, ID::layerMode)) == 0, "develop B ON + Layer reads as no split");
            }
            {
                auto* lay = new juce::DynamicObject(); lay->setProperty ("BOn", true); lay->setProperty ("Mode", "Split");
                Rig r;
                PresetIO::applyVar (r.p->getAPVTS(), withLayers (11, lay));
                expect (juce::roundToInt (rawOf (*r.p, ID::layerMode)) == 2, "develop B ON + Split reads as Split");
            }
            {
                auto* lay = new juce::DynamicObject(); lay->setProperty ("BOn", false); lay->setProperty ("Mode", "Split");
                Rig r;
                PresetIO::applyVar (r.p->getAPVTS(), withLayers (11, lay));
                expect (juce::roundToInt (rawOf (*r.p, ID::layerMode)) == 0, "develop B off + Split reads as no split (only the BOn pass knows)");
            }
        }
        std::cout << "MIDI export / import on B's STEP SEQ leaves A's alone" << std::endl;
        {
            const auto mid = juce::File::createTempFile (".mid");
            Rig src;
            auto& fb = src.p->getPatterns().steps[1];
            const int pitches[4] = { 0, 7, 12, 5 };
            for (int i = 0; i < 16; ++i) { fb.setOn (i, (i % 4) == 0); fb.setPitch (i, pitches[i / 4]); }
            setParam (*src.p, b + ID::seqLength, 16.0f);
            setParam (*src.p, b + ID::seqOn, 1.0f);
            PresetIO::hooks (src.p->getAPVTS()).applySeqLatchRoot (1, 48);
            expect (SeqMidiIO::exportFigure (src.p->getAPVTS(), mid, 1), "B's figure exported");
            Rig dst;
            setParam (*dst.p, ID::seqLength, 7.0f);   // A's own settings, to be left alone
            const auto res = SeqMidiIO::importFigure (dst.p->getAPVTS(), mid, 1);
            expect (res.error == SeqMidiIO::Error::none, "B's figure imported into B");
            const auto& got = dst.p->getPatterns().steps[1];
            // The import re-grids the file (its own step division and gate reading), so compare the
            // melody: the pitches of the sounding steps in order, repeats folded, relative to the first.
            std::vector<int> mel;
            for (int i = 0; i < StepPattern::kMaxSteps; ++i)
                if (got.on (i) && (mel.empty() || mel.back() != got.pitch (i))) mel.push_back (got.pitch (i));
            const bool shape = mel.size() == 4 && mel[1] - mel[0] == 7 && mel[2] - mel[0] == 12 && mel[3] - mel[0] == 5;
            expect (shape, "round trip: B's figure keeps its intervals");
            expect (rawOf (*dst.p, b + ID::seqOn) > 0.5f, "import into B switches B's STEP SEQ on");
            expect (rawOf (*dst.p, ID::seqOn) < 0.5f && std::abs (rawOf (*dst.p, ID::seqLength) - 7.0f) < 0.5f
                    && dst.p->getPatterns().steps[0].lastUsed() < 0, "A's STEP SEQ, LEN and figure untouched");
            // 16.5 moved the quantise gate into a shared helper: STEP SEQ still refuses a raw dump.
            {
                juce::MidiMessageSequence raw;
                juce::Random rnd (1605);
                for (int i = 0; i < 40; ++i)
                {
                    const int t = i * 137 + rnd.nextInt (90);
                    raw.addEvent (juce::MidiMessage::noteOn (1, 40 + i % 5, (juce::uint8) 80), t);
                    raw.addEvent (juce::MidiMessage::noteOff (1, 40 + i % 5), t + 60);
                }
                raw.updateMatchedPairs();
                juce::MidiFile mf;
                mf.setTicksPerQuarterNote (480);
                mf.addTrack (raw);
                mid.deleteFile();
                { juce::FileOutputStream out (mid); mf.writeTo (out); }
                const auto rev = dst.p->getPatterns().steps[1].revision.load();
                const auto bad = SeqMidiIO::importFigure (dst.p->getAPVTS(), mid, 1);
                expect (bad.error == SeqMidiIO::Error::notQuantized && dst.p->getPatterns().steps[1].revision.load() == rev,
                        "STEP SEQ import still rejects an unquantised dump and leaves the figure alone");
            }
            mid.deleteFile();
        }
    }

    void processorChecks()
    {
        using namespace Parameters;
        const juce::String bp (Modules::kLayerBPrefix);
        std::cout << "Split + B's ARP: a live tap above the split" << std::endl;
        {
            Rig r;
            r.set (ID::layerMode, 2.0f); r.set (ID::splitNote, 60.0f); setParam (*r.p, bp + ID::arpOn, 1.0f);
            r.run (0.1);
            r.block ({ { 10, juce::MidiMessage::noteOn (1, 72, 0.8f) }, { 200, juce::MidiMessage::noteOff (1, 72) } });
            r.run (0.5);
            expect (r.p->layerKeysDown (false) == 0, "tap (on + off in one block) leaves no key down in A");
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 48, 0.8f) } });   // the left hand feeds the ARP in B
            r.run (0.5);
            const int bDown = r.p->layerKeysDown (true), aDown = r.p->layerKeysDown (false);
            expect (bDown >= 1 && aDown == 0, "left-hand key: the ARP plays in B, nothing in A");
            r.block ({ { 0, juce::MidiMessage::noteOff (1, 48) } });
            r.run (1.0);
            expect (r.p->layerKeysDown (true) == 0 && r.p->layerKeysDown (false) == 0, "key released: no key left down");
        }
        std::cout << "Mono GLIDE: the forced note-off goes to the sounding note's channel" << std::endl;
        {
            // Directly at an engine: two overlapping pattern-channel notes, GLIDE Mono on. The
            // rebuilt buffer must release the first one ON the pattern channel (the synth matches
            // note-offs by channel; a channel-1 note-off would leave it sounding).
            Rig r;
            r.set (ID::glideOn, 1.0f); r.set (ID::glideMode, 0.0f);
            PatchEngine e (r.p->getAPVTS(), {});
            const int pc = SynthyProcessor::kPatternChannel;
            juce::MidiBuffer m;
            m.addEvent (juce::MidiMessage::noteOn (pc, 60, 0.8f), 0);
            e.processGlide (m, SynthyProcessor::kDroneChannel);
            m.clear();
            m.addEvent (juce::MidiMessage::noteOn (pc, 64, 0.8f), 0);
            e.processGlide (m, SynthyProcessor::kDroneChannel);
            bool offOnPattern = false;
            for (const auto meta : m)
                if (const auto msg = meta.getMessage(); msg.isNoteOff() && msg.getNoteNumber() == 60)
                    offOnPattern = msg.getChannel() == pc;
            expect (offOnPattern, "note 60 released on the pattern channel when 64 starts");
        }
        std::cout << "Host panic on channel 1 stops a latched STEP SEQ note" << std::endl;
        {
            // One long step (free rate 0.5 steps/s = 2 s, gate 1): the figure latches and keeps its
            // note down; only the panic can release it inside the step.
            Rig r;
            auto& st = r.p->getPatterns().steps[0];
            st.setOn (0, true); st.setPitch (0, 0);
            r.set (ID::seqLength, 1.0f); r.set (ID::seqSync, 0.0f); r.set (ID::seqRate, 0.5f); r.set (ID::seqGate, 1.0f);
            r.set (ID::seqOn, 1.0f);
            r.run (0.1);
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 60, 0.8f) } });
            r.block ({ { 0, juce::MidiMessage::noteOff (1, 60) } });   // released: the figure is latched
            r.run (0.3);
            expect (r.p->layerKeysDown (false) >= 1, "figure note sounding (latched) before the panic");
            r.block ({ { 0, juce::MidiMessage::allNotesOff (1) } });
            r.run (0.6);   // allNotesOff tails off (the voice keeps its key flag until it ends) - past the 0.25 s release
            expect (r.p->layerKeysDown (false) == 0, "All-Notes-Off on channel 1: the pattern note has ended (step is 2 s long)");
        }

        // ---- Story 21.8: a STEP SEQ per layer --------------------------------------------------
        // A one-step figure with a long step (2 s, gate 1): a latched lane keeps exactly one key down
        // in ITS layer, which is what these checks count.
        auto longFigure = [&] (Rig& r, int lane)
        {
            const juce::String pre = lane == 0 ? juce::String() : bp;
            auto& st = r.p->getPatterns().steps[(size_t) lane];
            st.setOn (0, true); st.setPitch (0, 0);
            setParam (*r.p, pre + ID::seqLength, 1.0f); setParam (*r.p, pre + ID::seqSync, 0.0f);
            setParam (*r.p, pre + ID::seqRate, 0.5f);   setParam (*r.p, pre + ID::seqGate, 1.0f);
            setParam (*r.p, pre + ID::seqOn, 1.0f);
        };
        std::cout << "Two STEP SEQs at once (Split: left hand B's, right hand A's)" << std::endl;
        {
            Rig r;
            r.set (ID::layerMode, 2.0f); r.set (ID::splitNote, 60.0f);
            longFigure (r, 0); longFigure (r, 1);
            r.run (0.1);
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 72, 0.8f) }, { 0, juce::MidiMessage::noteOn (1, 48, 0.8f) } });
            r.block ({ { 0, juce::MidiMessage::noteOff (1, 72) }, { 0, juce::MidiMessage::noteOff (1, 48) } });
            r.run (0.3);
            expect (r.p->isSeqLatched (0) && r.p->isSeqLatched (1), "each lane latched from its own hand");
            expect (r.p->getSeqLatchRoot (0) == 72 && r.p->getSeqLatchRoot (1) == 48, "lane A's root is the right hand's key, lane B's the left hand's");
            expect (r.p->layerKeysDown (false) == 1 && r.p->layerKeysDown (true) == 1, "both figures sound, one note in each layer");
            setParam (*r.p, bp + ID::seqOn, 0.0f);   // B's STEP SEQ off while A's runs on
            r.run (0.6);
            expect (r.p->layerKeysDown (true) == 0, "B's STEP SEQ switched off: B's note ends (no hang)");
            expect (r.p->layerKeysDown (false) == 1, "...and A's figure keeps running");
        }
        std::cout << "A lane plays only its own layer" << std::endl;
        {
            Rig r;   // selection A, B's figure latched without a key (as a loaded preset starts it)
            longFigure (r, 1);
            PresetIO::hooks (r.p->getAPVTS()).applySeqLatchRoot (1, 48);
            r.run (0.4);
            expect (r.p->layerKeysDown (true) == 1 && r.p->layerKeysDown (false) == 0, "B's latched figure sounds in B, nothing in A");
        }
        std::cout << "A+B: A's ARP takes the key, B plays it live; selection change while held" << std::endl;
        {
            Rig r;
            r.set (ID::layerFocus, 2.0f); r.set (ID::arpOn, 1.0f);
            r.run (0.1);
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 60, 0.8f) } });
            r.run (0.3);
            expect (r.p->layerKeysDown (true) == 1, "B plays the held key live");
            expect (r.p->layerKeysDown (false) >= 1, "A plays the arpeggio of it");
            r.set (ID::layerFocus, 1.0f);   // to B only while the key is held
            r.run (0.1);
            r.block ({ { 0, juce::MidiMessage::noteOff (1, 60) } });
            r.run (1.5);
            expect (r.p->layerKeysDown (true) == 0 && r.p->layerKeysDown (false) == 0, "key released after the switch: nothing left down in A or B");
        }
        std::cout << "ARP / STEP SEQ exclusion is per layer" << std::endl;
        {
            Rig r;
            r.set (ID::arpOn, 1.0f);
            setParam (*r.p, bp + ID::arpOn, 1.0f);
            setParam (*r.p, bp + ID::seqOn, 1.0f);   // B's STEP SEQ on: B's ARP goes off ...
            auto raw = [&] (const juce::String& id) { return r.p->getAPVTS().getRawParameterValue (id)->load(); };
            expect (raw (bp + ID::arpOn) < 0.5f, "B's STEP SEQ on switches B's ARP off");
            expect (raw (ID::arpOn) > 0.5f, "...and leaves A's ARP on");
        }

        // ---- code review 2026-11-24, group 1 --------------------------------------------------
        std::cout << "B's step preview sounds in B with A selected" << std::endl;
        {
            Rig r;   // selection A, nothing else playing
            r.run (0.1);
            r.block ({ { 0, juce::MidiMessage::noteOn (SynthyProcessor::kAuditionChannelB, 60, 0.8f) } });
            r.run (0.1);
            expect (r.p->layerKeysDown (true) == 1 && r.p->layerKeysDown (false) == 0, "preview on ch 12: one key down in B, none in A");
            r.block ({ { 0, juce::MidiMessage::noteOff (SynthyProcessor::kAuditionChannelB, 60) } });
        }
        std::cout << "Host panic on channel 1 stops B's latched figure note too" << std::endl;
        {
            Rig r;
            longFigure (r, 1);
            PresetIO::hooks (r.p->getAPVTS()).applySeqLatchRoot (1, 48);
            r.run (0.3);
            expect (r.p->layerKeysDown (true) >= 1, "B's figure note sounding (latched) before the panic");
            r.block ({ { 0, juce::MidiMessage::allNotesOff (1) } });
            r.run (0.6);
            expect (r.p->layerKeysDown (true) == 0, "All-Notes-Off on channel 1: B's pattern note has ended too");
        }
        std::cout << "Editing B's figure marks the preset modified" << std::endl;
        {
            Rig r;
            r.p->markPresetClean();
            expect (! r.p->isPresetModified(), "clean after markPresetClean");
            r.p->getPatterns().steps[1].setOn (3, true);
            expect (r.p->isPresetModified(), "a step switched in B's figure: modified");
        }
        std::cout << "DAW state carries B's figure and latch" << std::endl;
        {
            Rig src;
            auto& fb = src.p->getPatterns().steps[1];
            fb.setOn (0, true); fb.setPitch (0, 5);
            setParam (*src.p, bp + ID::seqOn, 1.0f);
            PresetIO::hooks (src.p->getAPVTS()).applySeqLatchRoot (1, 50);
            juce::MemoryBlock mb;
            src.p->getStateInformation (mb);
            Rig dst;
            dst.p->setStateInformation (mb.getData(), (int) mb.getSize());
            const auto& pt = dst.p->getPatterns();
            expect (pt.steps[1].on (0) && pt.steps[1].pitch (0) == 5, "B's figure back in B");
            expect (pt.steps[0].lastUsed() < 0, "A's figure stays empty");
            expect (dst.p->getSeqLatchRoot (1) == 50, "B's latch back (SeqLatchRootB)");
        }

        // ---- code review 2026-11-24, group 2 ----------------------------------------------------
        std::cout << "A single-layer load keeps B's running figure running" << std::endl;
        {
            const auto tmp1 = juce::File::createTempFile (".jass");
            {
                Rig one;   // no LayerB in the file
                tmp1.replaceWithText (juce::JSON::toString (PresetIO::toVar (one.p->getAPVTS(), "one"), false, 12));
            }
            Rig r;   // B's 8-step figure at 4 steps/s, latched, selection A
            auto& st = r.p->getPatterns().steps[1];
            for (int i = 0; i < 8; ++i) { st.setOn (i, true); st.setPitch (i, i); }
            setParam (*r.p, bp + ID::seqLength, 8.0f); setParam (*r.p, bp + ID::seqSync, 0.0f);
            setParam (*r.p, bp + ID::seqRate, 4.0f);   setParam (*r.p, bp + ID::seqGate, 1.0f);
            setParam (*r.p, bp + ID::seqOn, 1.0f);
            PresetIO::hooks (r.p->getAPVTS()).applySeqLatchRoot (1, 48);
            r.run (0.6);
            const int before = r.p->getSeqStep (1);
            PresetIO::loadPreset (r.p->getAPVTS(), tmp1, PresetIO::LoadScope::KeepLayerB);
            r.block();
            expect (r.p->getSeqLatchRoot (1) == 48, "B's latch kept");
            expect (before > 0 && r.p->getSeqStep (1) == before, "B's figure runs on (no restart at step 1)");
            expect (r.p->layerKeysDown (true) == 1, "B's note still sounding through the load");
            tmp1.deleteFile();
        }
        std::cout << "A+B linked editing mirrors a knob, not a module switch" << std::endl;
        {
            Rig r;
            r.set (ID::layerFocus, 2.0f);
            auto raw = [&] (const juce::String& id) { return r.p->getAPVTS().getRawParameterValue (id)->load(); };
            const float bCut = raw (bp + ID::filterCutoff);
            setParam (*r.p, ID::filterCutoff, raw (ID::filterCutoff) * 2.0f);
            expect (std::abs (raw (bp + ID::filterCutoff) - bCut) > 1.0f, "A's CUTOFF moved: B's CUTOFF follows");
            const float bOn = raw (bp + ID::filterOn);
            setParam (*r.p, ID::filterOn, bOn);                         // A matches B first ...
            setParam (*r.p, ID::filterOn, bOn > 0.5f ? 0.0f : 1.0f);   // ... then flips: a mirror would carry it to B
            expect (std::abs (raw (bp + ID::filterOn) - bOn) < 0.5f, "A's FILTER switched: B's stays as it was");
            const float bBend = raw (bp + ID::bendRange);
            setParam (*r.p, ID::bendRange, 7.0f);   // 22.2 addendum: BEND A and BEND B sit side by side
            expect (juce::roundToInt (raw (ID::bendRange)) == 7 && raw (bp + ID::bendRange) == bBend,
                    "BEND A turned with A+B focused: BEND B stays as it was");
        }
        std::cout << "Step entry per lane: B's armed lane takes no root, A still latches" << std::endl;
        {
            Rig r;
            r.set (ID::layerMode, 2.0f); r.set (ID::splitNote, 60.0f);
            longFigure (r, 0); longFigure (r, 1);
            r.p->setSeqRecordArmed (1, true);   // writing B's figure by playing (review group 3)
            r.run (0.1);
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 48, 0.8f) }, { 0, juce::MidiMessage::noteOn (1, 72, 0.8f) } });
            r.block ({ { 0, juce::MidiMessage::noteOff (1, 48) }, { 0, juce::MidiMessage::noteOff (1, 72) } });
            r.run (0.2);
            expect (! r.p->isSeqLatched (1), "an armed lane B takes the left hand's key as an entry, not as a root");
            expect (r.p->isSeqLatched (0) && r.p->getSeqLatchRoot (0) == 72, "lane A still latches from the right hand");
            r.p->setSeqRecordArmed (1, false);
        }
        std::cout << "A per-key One-Shot LFO's ring restarts on a key (A and B)" << std::endl;
        for (const bool layerB : { false, true })
        {
            Rig r;
            const juce::String pre = layerB ? bp : juce::String();
            r.set (ID::layerFocus, layerB ? 1.0f : 0.0f);   // the key reaches the layer under test
            setParam (*r.p, pre + ID::lfoOn (1), 1.0f);
            setParam (*r.p, pre + ID::lfoWave (1), 5.0f);    // One-Shot
            setParam (*r.p, pre + ID::lfoRate (1), 3.5f);
            setParam (*r.p, pre + ID::lfoDepth (1), 1.0f);
            setParam (*r.p, pre + ID::lfoGlobal (1), 0.0f);  // per voice
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 60, 0.8f) } });
            r.run (1.0);                                     // the sweep is over: the ring sits at rest
            const float rest = r.p->getLfoDisplayValueOf (layerB, 0);
            r.block ({ { 0, juce::MidiMessage::noteOff (1, 60) } });
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 62, 0.8f) } });
            r.run (0.02);
            expect (std::abs (r.p->getLfoDisplayValueOf (layerB, 0) - rest) > 0.2f,
                    layerB ? "B: the One-Shot ring sweeps again on the next key" : "A: the One-Shot ring sweeps again on the next key");
        }
        std::cout << "ARP SYNC: 1/16 at 120 BPM is 8 steps a second; Free follows RATE (A and B)" << std::endl;
        for (const bool layerB : { false, true })
        {
            const juce::String pre = layerB ? bp : juce::String();
            auto stepsPerSecond = [&] (int syncIndex, float rate)
            {
                Rig r;
                r.set (ID::layerFocus, layerB ? 1.0f : 0.0f);
                r.set (ID::syncTempo, 120.0f);
                setParam (*r.p, pre + ID::arpOctaves, 1.0f);
                setParam (*r.p, pre + ID::arpGate, 0.5f);
                setParam (*r.p, pre + ID::arpRate, rate);
                setParam (*r.p, pre + ID::arpSync, (float) syncIndex);
                setParam (*r.p, pre + ID::arpOn, 1.0f);
                r.block ({ { 0, juce::MidiMessage::noteOn (1, 60, 0.8f) } });   // held for the whole count
                int starts = 0, was = 0;
                for (int i = 0; i < (int) (2.0 * kSampleRate / kBlock); ++i)
                {
                    r.block();
                    const int now = r.p->layerKeysDown (layerB);
                    if (now > 0 && was == 0) ++starts;
                    was = now;
                }
                return starts / 2.0;
            };
            const int sixteenth = SyncDivision::kNames.indexOf ("1/16");
            expect (sixteenth > 0, "SyncDivision has a 1/16");
            const double synced = stepsPerSecond (sixteenth, 3.0f);   // RATE 3 must not matter
            const double free   = stepsPerSecond (0, 3.0f);
            expect (std::abs (synced - 8.0) <= 1.0, layerB ? "B: ARP SYNC 1/16 at 120 BPM ~ 8 steps/s" : "A: ARP SYNC 1/16 at 120 BPM ~ 8 steps/s");
            expect (std::abs (free - 3.0) <= 1.0,   layerB ? "B: ARP Free follows RATE 3"               : "A: ARP Free follows RATE 3");
        }
    }

    // ---- Story 22.2: pitch bend and mod wheel ---------------------------------------------------
    // The left channel of `seconds` of rendering.
    std::vector<float> renderLeft (Rig& r, double seconds)
    {
        std::vector<float> x;
        const int blocks = (int) (seconds * kSampleRate / kBlock);
        x.reserve ((size_t) (blocks * kBlock));
        for (int i = 0; i < blocks; ++i)
        {
            r.block();
            const float* d = r.buf.getReadPointer (0);
            x.insert (x.end(), d, d + kBlock);
        }
        return x;
    }

    // The frequency estimator the rig lacked: rising zero crossings, each placed between its two
    // samples by linear interpolation, first to last. On a sine (what the checks below play) a
    // 0.3 s window is good to a fraction of a cent. 0 = fewer than two crossings (silence).
    double hzOf (const std::vector<float>& x)
    {
        double first = -1.0, last = -1.0;
        int crossings = 0;
        for (size_t i = 1; i < x.size(); ++i)
            if (x[i - 1] < 0.0f && x[i] >= 0.0f)
            {
                const double t = (double) (i - 1) + (double) -x[i - 1] / ((double) x[i] - (double) x[i - 1]);
                if (crossings++ == 0) first = t;
                last = t;
            }
        return crossings >= 2 ? (double) (crossings - 1) / (last - first) * kSampleRate : 0.0;
    }
    double measureHz (Rig& r, double seconds) { return hzOf (renderLeft (r, seconds)); }

    // The left channel of ONE block that carries `ev`, followed by `seconds` more — for what
    // must hold from the very first sample after an event.
    std::vector<float> renderLeftFrom (Rig& r, std::initializer_list<std::pair<int, juce::MidiMessage>> ev, double seconds)
    {
        r.block (ev);
        const float* d = r.buf.getReadPointer (0);
        std::vector<float> x (d, d + kBlock);
        const auto rest = renderLeft (r, seconds);
        x.insert (x.end(), rest.begin(), rest.end());
        return x;
    }

    double measureRms (Rig& r, double seconds)
    {
        const auto x = renderLeft (r, seconds);
        double sum = 0.0;
        for (const float v : x) sum += (double) v * (double) v;
        return x.empty() ? 0.0 : std::sqrt (sum / (double) x.size());
    }

    double cents (double f, double ref) { return f > 0.0 && ref > 0.0 ? 1200.0 * std::log2 (f / ref) : 1.0e9; }

    // ---- Story 21.2: OSC DUAL - every oscillator as a detuned left / right pair -----------------
    struct LR { std::vector<float> l, r; };
    // Both channels of `seconds` of rendering.
    LR renderLR (Rig& r, double seconds)
    {
        LR x;
        const int blocks = (int) (seconds * kSampleRate / kBlock);
        for (int i = 0; i < blocks; ++i)
        {
            r.block();
            const float* l = r.buf.getReadPointer (0);
            const float* rr = r.buf.getReadPointer (1);
            x.l.insert (x.l.end(), l, l + kBlock);
            x.r.insert (x.r.end(), rr, rr + kBlock);
        }
        return x;
    }
    double correlationOf (const LR& x)
    {
        double lr = 0.0, ll = 0.0, rr = 0.0;
        for (size_t i = 0; i < x.l.size(); ++i)
        {
            lr += (double) x.l[i] * x.r[i]; ll += (double) x.l[i] * x.l[i]; rr += (double) x.r[i] * x.r[i];
        }
        return ll > 0.0 && rr > 0.0 ? lr / std::sqrt (ll * rr) : 0.0;
    }
    double powerOf (const LR& x)   // mean L^2 + R^2
    {
        double s = 0.0;
        for (size_t i = 0; i < x.l.size(); ++i) s += (double) x.l[i] * x.l[i] + (double) x.r[i] * x.r[i];
        return x.l.empty() ? 0.0 : s / (double) x.l.size();
    }
    float maxStepOf (const std::vector<float>& x, size_t from = 1)
    {
        float m = 0.0f;
        for (size_t i = std::max<size_t> (from, 1); i < x.size(); ++i) m = std::max (m, std::abs (x[i] - x[i - 1]));
        return m;
    }
    bool allFinite (const LR& x)
    {
        for (size_t i = 0; i < x.l.size(); ++i)
            if (! std::isfinite (x.l[i]) || ! std::isfinite (x.r[i])) return false;
        return true;
    }

    void dualChecks()
    {
        using namespace Parameters;
        std::cout << "OSC DUAL (Story 21.2)" << std::endl;
        auto db = [] (double v) { return 10.0 * std::log10 (std::max (v, 1.0e-30)); };   // of a power

        {   // the params: appended after ROUND, both 0 by default, mod targets; the matrix rows
            const auto& ps = Modules::osc (1).params;
            const size_t n = ps.size();
            expect (n >= 3 && ps[n - 3].id == ID::oscRound (1) && ps[n - 2].id == ID::oscDual (1) && ps[n - 1].id == ID::oscWidth (1)
                        && ps[n - 2].defaultValue == 0.0f && ps[n - 1].defaultValue == 0.0f
                        && ps[n - 2].modTarget == LFOTarget::OscDual && ps[n - 1].modTarget == LFOTarget::OscWidth
                        && ps[n - 2].range.end == 50.0f && ps[n - 1].range.end == 1.0f,
                    "params: DUAL (0-50 ct) and WIDTH (0-1) appended after ROUND, default 0, mod targets");
            // The OSC rows as they stood before 21.2 keep their indices (presets store the plain index).
            static const LFOTarget before[7] = { LFOTarget::Amplitude, LFOTarget::OscDetune, LFOTarget::OscFeedback, LFOTarget::Frequency,
                                                 LFOTarget::OscVoices, LFOTarget::OscPan, LFOTarget::OscRound };
            bool same = ModDest::kMaxParams == 9 && ModDest::kOscRingSlots == 9;
            for (const char* m : { "OSC 1", "OSC 2", "OSC 3", "Alle OSC" })
            {
                const int mi = ModDest::moduleIndexForLabel (m);
                same = same && ModDest::numParams (mi) == 9;
                for (int k = 0; k < 7; ++k) same = same && ModDest::targetOf (mi, k) == before[k];
                same = same && ModDest::targetOf (mi, 7) == LFOTarget::OscDual && ModDest::targetOf (mi, 8) == LFOTarget::OscWidth;
            }
            same = same && ModDest::oscParamSlot (LFOTarget::OscDual) == 7 && ModDest::oscParamSlot (LFOTarget::OscWidth) == 8;
            expect (same, "MOD MATRIX: OSC 1-3 / Alle OSC keep params 1-7, DUAL / WIDTH are 8 / 9 with their own ring slots");
        }

        {   // a preset with every pre-21.2 OSC param routed (PARAM 0..6) loads with the same targets
            Rig built;
            const int osc2 = ModDest::moduleIndexForLabel ("OSC 2");
            setParam (*built.p, ID::modMatrixOn, 1.0f);
            for (int k = 0; k < 7; ++k)
            {
                setParam (*built.p, ID::modSlotSource (k + 1), (float) (int) ModSource::LFO1);
                setParam (*built.p, ID::modSlotModule (k + 1), (float) osc2);
                setParam (*built.p, ID::modSlotParam (k + 1),  (float) k);
                setParam (*built.p, ID::modSlotAmount (k + 1), 0.5f);
            }
            setParam (*built.p, ID::oscDual (2), 12.5f);
            setParam (*built.p, ID::oscWidth (2), 0.75f);
            const auto json = juce::JSON::toString (PresetIO::toVar (built.p->getAPVTS(), "dual"), false, 12);
            Rig fresh;
            PresetIO::applyVar (fresh.p->getAPVTS(), juce::JSON::parse (json));
            auto raw = [&fresh] (const juce::String& id) { return fresh.p->getAPVTS().getRawParameterValue (id)->load(); };
            bool same = true;
            for (int k = 0; k < 7; ++k)
                same = same && juce::roundToInt (raw (ID::modSlotModule (k + 1))) == osc2 && juce::roundToInt (raw (ID::modSlotParam (k + 1))) == k;
            expect (same, "preset save -> load: OSC 2 routings PARAM 1-7 come back with the same index (same target)");
            expect (std::abs (raw (ID::oscDual (2)) - 12.5f) < 0.02f && std::abs (raw (ID::oscWidth (2)) - 0.75f) < 1.0e-3f,
                    "preset save -> load: DUAL and WIDTH come back");
            // layer B: its own knobs, saved and loaded with the preset (A+B)
            const juce::String bp (Modules::kLayerBPrefix);
            Rig bBuilt;
            setParam (*bBuilt.p, ID::layerFocus, 2.0f);
            setParam (*bBuilt.p, bp + ID::oscDual (1), 20.0f);
            setParam (*bBuilt.p, bp + ID::oscWidth (1), 0.5f);
            const auto bj = juce::JSON::toString (PresetIO::toVar (bBuilt.p->getAPVTS(), "dualB"), false, 12);
            Rig bFresh;
            PresetIO::applyVar (bFresh.p->getAPVTS(), juce::JSON::parse (bj));
            auto bRaw = [&bFresh] (const juce::String& id) { return bFresh.p->getAPVTS().getRawParameterValue (id)->load(); };
            expect (std::abs (bRaw (bp + ID::oscDual (1)) - 20.0f) < 0.02f && std::abs (bRaw (bp + ID::oscWidth (1)) - 0.5f) < 1.0e-3f
                        && bRaw (ID::oscDual (1)) == 0.0f,
                    "layer B: its DUAL / WIDTH save and load with the preset, A's stay 0");
        }

        // One OSC, a held note, FX and STEREO off, Stereo-Pan unless told otherwise.
        auto patch = [] (Rig& r, const juce::String& pre, WaveformType w, float dual, float width, int mode = (int) OutputMode::StereoPan)
        {
            setParam (*r.p, pre + ID::oscOn (1), 1.0f);  setParam (*r.p, pre + ID::oscWave (1), (float) (int) w);
            setParam (*r.p, pre + ID::oscFreq (1), 262.0f); setParam (*r.p, pre + ID::oscUniVoices (1), 1.0f);
            setParam (*r.p, pre + ID::oscPan (1), 0.0f);
            setParam (*r.p, pre + ID::oscOn (2), 0.0f);  setParam (*r.p, pre + ID::oscOn (3), 0.0f);
            for (const juce::String& off : std::initializer_list<juce::String> { ID::filterOn, ID::distortionOn, ID::formantOn, ID::wavefoldOn,
                                     ID::bitcrushOn, ID::phaserOn, ID::delayOn, ID::chorusOn, ID::reverbOn, ID::lfoOn (1), ID::modMatrixOn })
                setParam (*r.p, pre + off, 0.0f);
            setParam (*r.p, ID::stereoOn, 0.0f); setParam (*r.p, ID::compOn, 0.0f);
            setParam (*r.p, ID::outputMode, (float) mode);
            setParam (*r.p, pre + ID::sustain, 1.0f);
            setParam (*r.p, pre + ID::oscDual (1), dual);
            setParam (*r.p, pre + ID::oscWidth (1), width);
        };
        auto held = [&patch] (WaveformType w, float dual, float width, int mode = (int) OutputMode::StereoPan, double seconds = 5.0, int note = 60)
        {
            Rig r;
            patch (r, {}, w, dual, width, mode);
            r.block ({ { 0, juce::MidiMessage::noteOn (1, note, 0.8f) } });
            r.run (0.2);
            return renderLR (r, seconds);
        };

        {   // WIDTH alone starts nothing: DUAL 0 at any WIDTH is the plain oscillator, sample for sample
            const auto w0 = held (WaveformType::Sawtooth, 0.0f, 0.0f, (int) OutputMode::StereoPan, 1.0);
            const auto w1 = held (WaveformType::Sawtooth, 0.0f, 1.0f, (int) OutputMode::StereoPan, 1.0);
            expect (w0.l == w1.l && w0.r == w1.r, "DUAL 0: WIDTH 1 renders identically to WIDTH 0 (no pair)");
        }

        {   // AC 2: correlation over the whole render, the beat on the fundamental
            const auto w1 = held (WaveformType::Sawtooth, 20.0f, 1.0f);
            const auto wh = held (WaveformType::Sawtooth, 20.0f, 0.5f);
            const auto w0 = held (WaveformType::Sawtooth, 20.0f, 0.0f);
            const double r1 = correlationOf (w1), rh = correlationOf (wh), r0 = correlationOf (w0);
            // beat: the fundamental's level in 50 ms windows (100 per second) of the mono sum at WIDTH 0
            std::vector<float> env;
            for (size_t at = 0; at + 2400 <= w0.l.size(); at += 480)
            {
                std::vector<double> win (2400);
                for (size_t k = 0; k < 2400; ++k) win[k] = (double) w0.l[at + k] + (double) w0.r[at + k];
                env.push_back ((float) hannGoertzel (win, 262.0));
            }
            double mean = 0.0;
            for (float v : env) mean += v;
            mean /= (double) std::max<size_t> (env.size(), 1);
            int ups = 0;
            for (size_t k = 1; k < env.size(); ++k)
                if (env[k - 1] < mean && env[k] >= mean) ++ups;
            const double beat = (double) ups / ((double) env.size() / 100.0);
            std::cout << "        saw C4, DUAL 20 ct, 5 s: L/R correlation WIDTH 1 " << r1 << ", 0.5 " << rh << ", 0 " << r0
                      << "; beat on the fundamental " << beat << " Hz" << std::endl;
            expect (std::abs (r1) < 0.15, "WIDTH 1: |L/R correlation| < 0.15");
            expect (rh > 0.6 && rh < 0.8, "WIDTH 0.5: L/R correlation 0.6-0.8 (theory 0.71)");
            expect (r0 > 0.95, "WIDTH 0: L/R correlation > 0.95");
            expect (std::abs (beat - 3.03) < 0.4, "DUAL 20 ct at 262 Hz: a ~3 Hz beat on the fundamental");
        }

        {   // AC 3: level of the pair at WIDTH 1 against the plain oscillator, three notes
            double on = 0.0, off = 0.0;
            for (int note : { 60, 64, 67 })
            {
                on  += powerOf (held (WaveformType::Sawtooth, 20.0f, 1.0f, (int) OutputMode::StereoPan, 2.0, note));
                off += powerOf (held (WaveformType::Sawtooth, 0.0f,  0.0f, (int) OutputMode::StereoPan, 2.0, note));
            }
            const double diff = db (on / off);
            std::cout << "        level DUAL 20 / WIDTH 1 vs DUAL 0, C4 E4 G4 2 s each: " << diff << " dB" << std::endl;
            expect (std::abs (diff) <= 1.5, "WIDTH 1: level within +-1.5 dB of the plain oscillator");
        }

        {   // AC 4: DUAL 0 -> 10 -> 0 during a held sine, WIDTH 1: no step beyond the steady state
            Rig r;
            patch (r, {}, WaveformType::Sine, 0.0f, 1.0f);
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 60, 0.8f) } });
            r.run (0.2);
            const auto steady = renderLR (r, 0.5);
            setParam (*r.p, ID::oscDual (1), 10.0f);
            const auto up = renderLR (r, 1.0);
            setParam (*r.p, ID::oscDual (1), 0.0f);
            const auto down = renderLR (r, 1.0);
            const float ref = std::max (maxStepOf (steady.l), maxStepOf (steady.r));
            auto stepAcross = [] (const std::vector<float>& a, const std::vector<float>& b)
            {
                std::vector<float> j (a);
                j.insert (j.end(), b.begin(), b.end());
                return maxStepOf (j);
            };
            const float upL = stepAcross (steady.l, up.l), upR = stepAcross (steady.r, up.r);
            const float dnL = stepAcross (up.l, down.l),   dnR = stepAcross (up.r, down.r);
            const float worst = std::max ({ upL, upR, dnL, dnR });
            std::cout << "        sine, WIDTH 1, DUAL 0 -> 10 -> 0: largest step " << worst << " vs steady " << ref
                      << " (" << worst / std::max (ref, 1.0e-9f) << "x)" << std::endl;
            expect (worst <= 1.5f * ref, "DUAL 0 -> 10 -> 0 on a held sine: largest per-sample step within 1.5x the steady state (L and R)");
            expect (correlationOf (up) < 0.5, "...and DUAL 10 at WIDTH 1 is wide while it is up");
            // WAVE into the SuperSaw with DUAL up, and back: finite, the pair keeps running on both
            // (the SuperSaw takes DUAL since 2026-12-18)
            setParam (*r.p, ID::oscDual (1), 20.0f);
            r.run (0.3);
            setParam (*r.p, ID::oscWave (1), (float) (int) WaveformType::SuperSaw);
            const auto ss = renderLR (r, 0.5);
            setParam (*r.p, ID::oscWave (1), (float) (int) WaveformType::Sawtooth);
            const auto back = renderLR (r, 0.5);
            const LR ssTail { { ss.l.begin() + 4800, ss.l.end() }, { ss.r.begin() + 4800, ss.r.end() } };
            expect (allFinite (ss) && allFinite (back) && correlationOf (ssTail) < 0.9 && correlationOf (back) < 0.9,
                    "WAVE -> SuperSaw -> saw with DUAL up: finite, the pair stays wide on both waves");
        }

        {   // The SuperSaw's shared phase seed: WAVE -> SuperSaw -> saw on a held note steps it for instance 1
            // (its own legitimate step); with DUAL up the pair must not add a step (instance 2 copies
            // instance 1's phases instead of drawing its own).
            auto seedSteps = [&patch] (float dual)
            {
                Rig r;
                patch (r, {}, WaveformType::Sawtooth, dual, 1.0f);
                r.block ({ { 0, juce::MidiMessage::noteOn (1, 60, 0.8f) } });
                r.run (0.2);
                const std::uint32_t before = Oscillator::phaseSeedForTest();
                setParam (*r.p, ID::oscWave (1), (float) (int) WaveformType::SuperSaw);
                r.run (0.3);
                setParam (*r.p, ID::oscWave (1), (float) (int) WaveformType::Sawtooth);
                r.run (0.3);
                return (std::uint32_t) (Oscillator::phaseSeedForTest() - before);
            };
            const std::uint32_t withDual = seedSteps (20.0f), without = seedSteps (0.0f);
            expect (without != 0u && withDual == without,
                    "WAVE -> SuperSaw -> saw with DUAL up steps the SuperSaw phase seed exactly as at DUAL 0");
        }

        {   // DUAL / WIDTH as MOD MATRIX targets (Stereo-Pan, both channels): Velocity 127 = 1.0, amount 1
            // = DUAL +25 ct / WIDTH +0.5 - the same render as the knob there.
            auto routed = [&patch] (float dual, float width, const char* module, LFOTarget target)
            {
                Rig r;
                patch (r, {}, WaveformType::Sawtooth, dual, width);
                if (module != nullptr)
                {
                    const int mi = ModDest::moduleIndexForLabel (module);
                    int param = -1;
                    for (int k = 0; k < ModDest::numParams (mi); ++k)
                        if (ModDest::targetOf (mi, k) == target) param = k;
                    setParam (*r.p, ID::modMatrixOn, 1.0f);
                    setParam (*r.p, ID::modSlotSource (1), (float) (int) ModSource::Velocity);
                    setParam (*r.p, ID::modSlotModule (1), (float) mi);
                    setParam (*r.p, ID::modSlotParam (1),  (float) param);
                    setParam (*r.p, ID::modSlotAmount (1), 1.0f);
                }
                r.block ({ { 0, juce::MidiMessage::noteOn (1, 60, 1.0f) } });
                r.run (0.2);
                return renderLR (r, 1.0);
            };
            auto maxDiff = [] (const LR& a, const LR& b)
            {
                float m = a.l.size() == b.l.size() ? 0.0f : 1.0e9f;
                for (size_t i = 0; i < std::min (a.l.size(), b.l.size()); ++i)
                    m = std::max ({ m, std::abs (a.l[i] - b.l[i]), std::abs (a.r[i] - b.r[i]) });
                return m;
            };
            const auto knob = routed (30.0f, 1.0f, nullptr, LFOTarget::Off);
            const float dOsc = maxDiff (routed (5.0f, 1.0f, "OSC 1", LFOTarget::OscDual), knob);
            const float dAll = maxDiff (routed (5.0f, 1.0f, "Alle OSC", LFOTarget::OscDual), knob);
            const auto only = routed (0.0f, 1.0f, "OSC 1", LFOTarget::OscDual);
            const auto wKnob = routed (20.0f, 0.75f, nullptr, LFOTarget::Off);
            const float dW = maxDiff (routed (20.0f, 0.25f, "OSC 1", LFOTarget::OscWidth), wKnob);
            std::cout << "        routes vs knob, max |diff| L/R: OSC 1 > DUAL " << dOsc << ", Alle OSC > DUAL " << dAll
                      << ", OSC 1 > WIDTH " << dW << "; DUAL knob 0 + route: correlation " << correlationOf (only) << std::endl;
            expect (dOsc <= 1.0e-6f, "Velocity -> OSC 1 > DUAL (amount 1) == the DUAL knob at base + 25 ct, L and R");
            expect (dAll <= 1.0e-6f, "Velocity -> Alle OSC > DUAL (amount 1) == the DUAL knob at base + 25 ct, L and R");
            expect (correlationOf (only) < 0.5, "DUAL knob 0 + a DUAL route: the pair sounds (wide at WIDTH 1)");
            expect (dW <= 1.0e-6f, "Velocity -> OSC 1 > WIDTH (amount 1) == the WIDTH knob at base + 0.5, L and R");
        }

        {   // AC 6 (changed 2026-12-18): the SuperSaw takes DUAL / WIDTH like every wave. DUAL 0 stays the
            // centred mono SuperSaw (L == R); DUAL 20 / WIDTH 1 is wide, at the level of DUAL 0, and its
            // instance 2 copies instance 1's random phases - the note-on steps the shared seed exactly
            // as at DUAL 0.
            const std::uint32_t s0 = Oscillator::phaseSeedForTest();
            const auto mono = held (WaveformType::SuperSaw, 0.0f, 1.0f, (int) OutputMode::StereoPan, 1.0);
            const std::uint32_t s1 = Oscillator::phaseSeedForTest();
            const auto wide = held (WaveformType::SuperSaw, 20.0f, 1.0f, (int) OutputMode::StereoPan, 1.0);
            const std::uint32_t s2 = Oscillator::phaseSeedForTest();
            float dmax = 0.0f, peak = 0.0f;
            for (size_t i = 0; i < mono.l.size(); ++i) { dmax = std::max (dmax, std::abs (mono.l[i] - mono.r[i])); peak = std::max (peak, std::abs (mono.l[i])); }
            auto power = [] (const LR& x) { double e = 0.0; for (size_t i = 0; i < x.l.size(); ++i) e += (double) x.l[i] * x.l[i] + (double) x.r[i] * x.r[i]; return e; };
            // Level: one second of one note depends on the random phase draw (slowly beating saws at a
            // small DETUNE; the selftest's seed is also stepped by another thread, so the draw varies
            // run to run - a 1 s compare swung by more than 1.5 dB once, 2026-12-19). Hence DETUNE 0.5
            // (faster beating) and the mean over four notes of 2 s each.
            auto levelOf = [&patch, &power] (float dual)
            {
                double e = 0.0;
                for (int note : { 57, 60, 64, 67 })
                {
                    Rig r;
                    patch (r, {}, WaveformType::SuperSaw, dual, 1.0f);
                    setParam (*r.p, ID::oscUniDetune (1), 0.5f);
                    r.block ({ { 0, juce::MidiMessage::noteOn (1, note, 0.8f) } });
                    r.run (0.2);
                    e += power (renderLR (r, 2.0));
                }
                return e;
            };
            const double levelDb = 10.0 * std::log10 (std::max (levelOf (20.0f), 1.0e-30) / std::max (levelOf (0.0f), 1.0e-30));
            std::cout << "        SuperSaw DUAL 20 / WIDTH 1: correlation " << correlationOf (wide) << ", level vs DUAL 0 "
                      << levelDb << " dB" << std::endl;
            expect (peak > 0.01f && dmax <= 1.0e-6f * std::max (1.0f, peak), "SuperSaw at DUAL 0: no pair, L == R (centred mono)");
            expect (allFinite (wide) && correlationOf (wide) < 0.5, "SuperSaw with DUAL 20 / WIDTH 1: the pair sounds, wide");
            expect (std::abs (levelDb) < 1.0, "SuperSaw with DUAL 20: level within 1 dB of DUAL 0 (DETUNE 0.5, mean of four 2 s notes)");
            expect ((std::uint32_t) (s2 - s1) == (std::uint32_t) (s1 - s0), "SuperSaw with DUAL up: the note-on steps the phase seed exactly as at DUAL 0");
        }

        {   // The twin's phase copy itself (review 2026-12-18): instance 2 = instance 1's seven random
            // phases + 0.25 each, no seed step; setWaveformForPair into the SuperSaw draws no phases.
            Oscillator a, b;
            a.setSampleRate (48000.0); a.setFrequency (262.0); a.setEnabled (true);
            a.setWaveform (WaveformType::SuperSaw);
            a.reset();
            const std::uint32_t before = Oscillator::phaseSeedForTest();
            b.setWaveformForPair (WaveformType::Sine);
            b.resetToPhase (0.0);
            b.setWaveformForPair (WaveformType::SuperSaw);
            const bool untouched = Oscillator::phaseSeedForTest() == before && b.phaseForTest (0) == 0.0 && b.phaseForTest (6) == 0.0;
            b.resetToPhasesOf (a, 0.25);
            double worst = 0.0, spread = 0.0;
            for (int k = 0; k < 7; ++k)
            {
                const double want = a.phaseForTest (k) + 0.25 - std::floor (a.phaseForTest (k) + 0.25);
                worst  = std::max (worst, std::abs (b.phaseForTest (k) - want));
                spread = std::max (spread, std::abs (b.phaseForTest (k) - b.phaseForTest (0)));
            }
            expect (untouched, "setWaveformForPair into the SuperSaw: no seed step, no phases drawn");
            expect (worst < 1.0e-12 && spread > 1.0e-3 && Oscillator::phaseSeedForTest() == before,
                    "resetToPhasesOf: the twin's seven phases = instance 1's + 0.25, not all alike, no seed step");
        }

        {   // WAVE Saw -> SuperSaw on a held note with the pair running (WIDTH 1: L = instance 1, R = instance 2):
            // the twin starts from instance 1's fresh phases, so its first 5 ms peak like instance 1's -
            // seven saws started in step would peak about twice as high.
            Rig r;
            patch (r, {}, WaveformType::Sawtooth, 20.0f, 1.0f);
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 60, 0.8f) } });
            r.run (0.3);
            setParam (*r.p, ID::oscWave (1), (float) (int) WaveformType::SuperSaw);
            const auto sw = renderLR (r, 0.05);
            float pl = 0.0f, pr = 0.0f;
            for (size_t i = 0; i < 240 && i < sw.l.size(); ++i) { pl = std::max (pl, std::abs (sw.l[i])); pr = std::max (pr, std::abs (sw.r[i])); }
            std::cout << "        Saw -> SuperSaw with the pair running, first 5 ms peak R / L: " << pr / std::max (pl, 1.0e-9f) << std::endl;
            expect (pl > 0.01f && pr <= 1.5f * pl, "WAVE -> SuperSaw mid-note: the twin starts from instance 1's phases (R peak within 1.5x of L)");
        }

        {   // MIX reaches the twin: at WIDTH 1 L (instance 1) and R (instance 2) carry the same power at MIX 0 and 1
            bool same = true;
            for (float mix : { 0.0f, 1.0f })
            {
                Rig r;
                patch (r, {}, WaveformType::SuperSaw, 20.0f, 1.0f);
                setParam (*r.p, ID::oscSsMix (1), mix);
                r.block ({ { 0, juce::MidiMessage::noteOn (1, 60, 0.8f) } });
                r.run (0.2);
                const auto x = renderLR (r, 1.0);
                double el = 0.0, er = 0.0;
                for (size_t i = 0; i < x.l.size(); ++i) { el += (double) x.l[i] * x.l[i]; er += (double) x.r[i] * x.r[i]; }
                const double d = 10.0 * std::log10 (std::max (er, 1.0e-30) / std::max (el, 1.0e-30));
                std::cout << "        SuperSaw pair at MIX " << mix << ": R vs L " << d << " dB" << std::endl;
                same = same && el > 1.0e-6 && std::abs (d) < 0.5;
            }
            expect (same, "SuperSaw pair: MIX 0 and 1 reach the twin (L and R power within 0.5 dB)");
        }

        {   // Kunstkopf with a SuperSaw pair: finite, audible
            const auto k = held (WaveformType::SuperSaw, 20.0f, 1.0f, (int) OutputMode::Kunstkopf, 1.0);
            float peak = 0.0f;
            for (size_t i = 0; i < k.l.size(); ++i) peak = std::max ({ peak, std::abs (k.l[i]), std::abs (k.r[i]) });
            expect (allFinite (k) && peak > 0.01f, "SuperSaw pair in Kunstkopf: finite and audible");
        }

        {   // AC 7: CROSS MOD
            auto cross = [&patch] (int mode, bool dualOnModulator, bool dualOnCarrier)
            {
                Rig r;
                patch (r, {}, WaveformType::Sine, dualOnModulator ? 20.0f : 0.0f, 1.0f);
                setParam (*r.p, ID::oscOn (2), 1.0f); setParam (*r.p, ID::oscWave (2), (float) (int) WaveformType::Sawtooth);
                setParam (*r.p, ID::oscFreq (2), 262.0f); setParam (*r.p, ID::oscPan (2), 0.0f);
                setParam (*r.p, ID::oscDual (2), dualOnCarrier ? 20.0f : 0.0f); setParam (*r.p, ID::oscWidth (2), 1.0f);
                setParam (*r.p, ID::mixModeOn, 1.0f); setParam (*r.p, ID::mixMode, (float) mode);
                setParam (*r.p, ID::mixSrcA, 0.0f); setParam (*r.p, ID::mixSrcB, 1.0f);
                r.block ({ { 0, juce::MidiMessage::noteOn (1, 60, 0.8f) } });
                r.run (0.2);
                return renderLR (r, 2.0);
            };
            for (int mode : { (int) MixMode::FM, (int) MixMode::RingMod })
            {
                const char* name = mode == (int) MixMode::FM ? "FM" : "RING";
                const auto m = cross (mode, true, false);
                float dmax = 0.0f, peak = 0.0f;
                for (size_t i = 0; i < m.l.size(); ++i) { dmax = std::max (dmax, std::abs (m.l[i] - m.r[i])); peak = std::max (peak, std::abs (m.l[i])); }
                const auto c = cross (mode, false, true);
                std::cout << "        " << name << ": DUAL on the modulator max |L-R| " << dmax << " (peak " << peak
                          << "); DUAL on the carrier, WIDTH 1: correlation " << correlationOf (c) << std::endl;
                expect (peak > 0.01f && dmax <= 1.0e-6f * std::max (1.0f, peak) && allFinite (m),
                        mode == (int) MixMode::FM ? "FM: DUAL only on the modulator stays centred (L == R)" : "RING: DUAL only on the modulator stays centred (L == R)");
                expect (correlationOf (c) < 0.9 && allFinite (c),
                        mode == (int) MixMode::FM ? "FM: DUAL on the carrier at WIDTH 1 is wide" : "RING: DUAL on the carrier at WIDTH 1 is wide");
            }
        }

        {   // AC 8: Mono / Pseudo-Stereo sum the pair (WIDTH does nothing), Binaural / Kunstkopf place it
            for (int mode : { (int) OutputMode::Mono, (int) OutputMode::PseudoStereo })
            {
                const auto a = held (WaveformType::Sawtooth, 20.0f, 1.0f, mode, 3.0);
                const auto b = held (WaveformType::Sawtooth, 20.0f, 0.0f, mode, 3.0);
                const auto plain = held (WaveformType::Sawtooth, 0.0f, 0.0f, mode, 3.0);
                const double diff = db (powerOf (a) / powerOf (plain));
                std::cout << "        " << (mode == 0 ? "Mono" : "Pseudo-Stereo") << ": DUAL 20 vs plain " << diff << " dB" << std::endl;
                expect (allFinite (a) && a.l == b.l && a.r == b.r && std::abs (diff) <= 1.5,
                        mode == 0 ? "Mono: WIDTH does nothing, the pair's level within 1.5 dB" : "Pseudo-Stereo: WIDTH does nothing, the pair's level within 1.5 dB");
            }
            for (int mode : { (int) OutputMode::Binaural, (int) OutputMode::Kunstkopf })
            {
                const auto a = held (WaveformType::Sawtooth, 20.0f, 1.0f, mode, 2.0);
                const auto c = held (WaveformType::Sawtooth, 20.0f, 0.0f, mode, 2.0);
                std::cout << "        " << (mode == (int) OutputMode::Binaural ? "Binaural" : "Kunstkopf") << ": correlation WIDTH 1 "
                          << correlationOf (a) << ", WIDTH 0 " << correlationOf (c) << std::endl;
                expect (allFinite (a) && powerOf (a) > 1.0e-6 && correlationOf (a) < correlationOf (c) - 0.2,
                        mode == (int) OutputMode::Binaural ? "Binaural: the pair is placed (WIDTH 1 wider than 0)" : "Kunstkopf: the pair is placed (WIDTH 1 wider than 0)");
            }
        }

        {   // AC 5: a slow GLOBAL sine LFO on OSC 1 > WIDTH (and Alle OSC > WIDTH) moves the image smoothly
            const auto still = held (WaveformType::Sine, 10.0f, 0.5f, (int) OutputMode::StereoPan, 2.0);
            const float ref = std::max (maxStepOf (still.l), maxStepOf (still.r));
            for (const char* m : { "OSC 1", "Alle OSC" })
            {
                Rig r;
                patch (r, {}, WaveformType::Sine, 10.0f, 0.5f);
                setParam (*r.p, ID::lfoOn (1), 1.0f); setParam (*r.p, ID::lfoWave (1), 0.0f);   // sine
                setParam (*r.p, ID::lfoRate (1), 2.0f); setParam (*r.p, ID::lfoDepth (1), 1.0f);
                setParam (*r.p, ID::lfoGlobal (1), 1.0f);
                setParam (*r.p, ID::modMatrixOn, 1.0f);
                setParam (*r.p, ID::modSlotSource (1), (float) (int) ModSource::LFO1);
                setParam (*r.p, ID::modSlotModule (1), (float) ModDest::moduleIndexForLabel (m));
                setParam (*r.p, ID::modSlotParam (1),  8.0f);   // WIDTH
                setParam (*r.p, ID::modSlotAmount (1), 1.0f);
                r.block ({ { 0, juce::MidiMessage::noteOn (1, 60, 0.8f) } });
                r.run (0.2);
                const auto x = renderLR (r, 2.0);
                // the image moves: the L/R correlation in 50 ms windows spans a range
                double lo = 1.0e9, hi = -1.0e9;
                for (size_t at = 0; at + 2400 <= x.l.size(); at += 2400)
                {
                    const double c = correlationOf (LR { { x.l.begin() + (long) at, x.l.begin() + (long) (at + 2400) },
                                                         { x.r.begin() + (long) at, x.r.begin() + (long) (at + 2400) } });
                    lo = std::min (lo, c); hi = std::max (hi, c);
                }
                const float step = std::max (maxStepOf (x.l), maxStepOf (x.r));
                std::cout << "        LFO -> " << m << " WIDTH: window correlation " << lo << " .. " << hi << ", largest step " << step
                          << " (static WIDTH " << ref << ")" << std::endl;
                expect (hi - lo > 0.3 && step <= 1.5f * ref,
                        juce::String (juce::String ("LFO -> ") + m + " > WIDTH: the image breathes, no step beyond the static pair's").toRawUTF8());
            }
        }

        {   // AC 9: CPU - 16 voices (A+B, eight keys) x 3 OSC x unison 4, FX off, with and without DUAL
            auto timeIt = [&patch] (float dual, int mode)
            {
                Rig r;
                const juce::String bp (Modules::kLayerBPrefix);
                r.set (ID::layerFocus, 2.0f);
                for (const juce::String& pre : { juce::String(), bp })
                {
                    patch (r, pre, WaveformType::Sawtooth, dual, 0.7f, mode);
                    for (int o = 1; o <= 3; ++o)
                    {
                        setParam (*r.p, pre + ID::oscOn (o), 1.0f); setParam (*r.p, pre + ID::oscWave (o), (float) (int) WaveformType::Sawtooth);
                        setParam (*r.p, pre + ID::oscUniVoices (o), 4.0f);
                        setParam (*r.p, pre + ID::oscDual (o), dual); setParam (*r.p, pre + ID::oscWidth (o), 0.7f);
                    }
                }
                r.block ({ { 0, juce::MidiMessage::noteOn (1, 48, 0.8f) }, { 0, juce::MidiMessage::noteOn (1, 52, 0.8f) },
                           { 0, juce::MidiMessage::noteOn (1, 55, 0.8f) }, { 0, juce::MidiMessage::noteOn (1, 59, 0.8f) },
                           { 0, juce::MidiMessage::noteOn (1, 60, 0.8f) }, { 0, juce::MidiMessage::noteOn (1, 64, 0.8f) },
                           { 0, juce::MidiMessage::noteOn (1, 67, 0.8f) }, { 0, juce::MidiMessage::noteOn (1, 71, 0.8f) } });
                r.run (0.1);
                double best = 1.0e9;
                for (int rep = 0; rep < 3; ++rep)
                {
                    const auto t0 = juce::Time::getMillisecondCounterHiRes();
                    r.run (2.0);
                    best = std::min (best, juce::Time::getMillisecondCounterHiRes() - t0);
                }
                return best;
            };
            const double plain = timeIt (0.0f, (int) OutputMode::StereoPan), withDual = timeIt (20.0f, (int) OutputMode::StereoPan);
            std::cout << "        CPU, 2 s of 16 voices x 3 OSC x unison 4: plain " << plain << " ms, DUAL " << withDual
                      << " ms (" << withDual / std::max (plain, 1.0e-9) << "x)" << std::endl;
            const double kkPlain = timeIt (0.0f, (int) OutputMode::Kunstkopf), kkDual = timeIt (20.0f, (int) OutputMode::Kunstkopf);
            std::cout << "        CPU, the same in Kunstkopf: plain " << kkPlain << " ms, DUAL " << kkDual
                      << " ms (" << kkDual / std::max (kkPlain, 1.0e-9) << "x)" << std::endl;
        }
    }

    // ---- Story 21.14: the WAVETABLE as the CROSS MOD SRC --------------------------------------------
    void wavetableSrcChecks()
    {
        using namespace Parameters;
        std::cout << "CROSS MOD SRC WAVETABLE (Story 21.14)" << std::endl;
        const juce::String bp (Modules::kLayerBPrefix);
        auto raw = [] (Rig& r, const juce::String& id) { return r.p->getAPVTS().getRawParameterValue (id)->load(); };

        {   // the choices: SRC gains WAVETABLE at index 3, DEST stays the three OSCs
            juce::StringArray src, dest;
            for (const auto& ps : Modules::crossmod().params)
            {
                if (ps.id == juce::String (ID::mixSrcA)) src  = ps.choices;
                if (ps.id == juce::String (ID::mixSrcB)) dest = ps.choices;
            }
            expect (src == juce::StringArray { "OSC 1", "OSC 2", "OSC 3", "WAVETABLE" } && dest == juce::StringArray { "OSC 1", "OSC 2", "OSC 3" },
                    "SRC lists OSC 1-3 + WAVETABLE (4), DEST OSC 1-3 (3)");
            Rig built;
            setParam (*built.p, ID::mixSrcA, 3.0f);
            const auto json = juce::JSON::toString (PresetIO::toVar (built.p->getAPVTS(), "wtsrc"), false, 12);
            Rig fresh;
            PresetIO::applyVar (fresh.p->getAPVTS(), juce::JSON::parse (json));
            expect (json.contains ("\"WAVETABLE\"") && juce::roundToInt (raw (fresh, ID::mixSrcA)) == 3,
                    "save -> load: SrcA = 'WAVETABLE' written by label and read back");
        }

        // Three OSCs (sine C4, saw G4, triangle C3), the WAVETABLE at C4; CROSS MOD as asked. The
        // WAVETABLE is switched on BEFORE CROSS MOD (the player's own, not an auto-enable). SRC is set
        // before DEST, so SRC WAVETABLE never collides with DEST.
        struct WtPatch { bool mixOn = true; int mode = (int) MixMode::FM; int src = 3; int dest = 0; float wtAmp = 0.8f;
                         float destAmp = -1.0f; bool othersOn = true; float destDual = 0.0f; };
        auto patch = [] (Rig& r, const juce::String& pre, const WtPatch& w)
        {
            const WaveformType waves[3] = { WaveformType::Sine, WaveformType::Sawtooth, WaveformType::Triangle };
            const float freqs[3] = { 262.0f, 392.0f, 131.0f };
            for (int i = 1; i <= 3; ++i)
            {
                setParam (*r.p, pre + ID::oscOn (i), 1.0f); setParam (*r.p, pre + ID::oscWave (i), (float) (int) waves[i - 1]);
                setParam (*r.p, pre + ID::oscFreq (i), freqs[i - 1]); setParam (*r.p, pre + ID::oscUniVoices (i), 1.0f);
                setParam (*r.p, pre + ID::oscPan (i), 0.0f); setParam (*r.p, pre + ID::oscDual (i), 0.0f);
                setParam (*r.p, pre + ID::oscAmp (i), 0.6f);
            }
            for (const juce::String& off : std::initializer_list<juce::String> { ID::filterOn, ID::distortionOn, ID::formantOn, ID::wavefoldOn,
                                     ID::bitcrushOn, ID::phaserOn, ID::delayOn, ID::chorusOn, ID::reverbOn, ID::lfoOn (1), ID::modMatrixOn })
                setParam (*r.p, pre + off, 0.0f);
            setParam (*r.p, ID::stereoOn, 0.0f); setParam (*r.p, ID::compOn, 0.0f);
            setParam (*r.p, ID::outputMode, (float) (int) OutputMode::StereoPan);
            setParam (*r.p, pre + ID::sustain, 1.0f);
            setParam (*r.p, pre + ID::wavetableOn, 1.0f);
            setParam (*r.p, pre + ID::wavetableFreq, 262.0f);
            setParam (*r.p, pre + ID::wavetableAmp, w.wtAmp);
            setParam (*r.p, pre + ID::wavetablePan, 0.0f);
            setParam (*r.p, pre + ID::mixSrcA, (float) w.src);
            setParam (*r.p, pre + ID::mixSrcB, (float) w.dest);
            setParam (*r.p, pre + ID::mixMode, (float) w.mode);
            setParam (*r.p, pre + ID::mixModeOn, w.mixOn ? 1.0f : 0.0f);
            if (w.destAmp >= 0.0f) setParam (*r.p, pre + ID::oscAmp (w.dest + 1), w.destAmp);
            if (w.destDual > 0.0f) { setParam (*r.p, pre + ID::oscDual (w.dest + 1), w.destDual); setParam (*r.p, pre + ID::oscWidth (w.dest + 1), 1.0f); }
            if (! w.othersOn)
                for (int i = 1; i <= 3; ++i)
                    if (i != w.dest + 1) setParam (*r.p, pre + ID::oscOn (i), 0.0f);
        };
        auto held = [&patch] (const WtPatch& w, bool layerB = false, int note = 60, double seconds = 1.0)
        {
            Rig r;
            if (layerB) { setParam (*r.p, ID::layerFocus, 1.0f); setParam (*r.p, ID::layerALevel, 0.0f); }   // B alone
            patch (r, layerB ? juce::String (Modules::kLayerBPrefix) : juce::String(), w);
            r.block ({ { 0, juce::MidiMessage::noteOn (1, note, 0.8f) } });
            r.run (0.2);
            return renderLR (r, seconds);
        };
        auto same = [] (const LR& x, const LR& y) { return x.l == y.l && x.r == y.r; };
        auto peakOf = [] (const LR& x) { float p = 0.0f; for (size_t i = 0; i < x.l.size(); ++i) p = std::max ({ p, std::abs (x.l[i]), std::abs (x.r[i]) }); return p; };

        {   // FM at LEVEL 0 is the additive sum bit for bit; LEVEL > 0 moves it
            WtPatch fm0;  fm0.wtAmp = 0.0f;
            WtPatch off0 = fm0; off0.mixOn = false;
            WtPatch fm8;  fm8.wtAmp = 0.8f;
            const auto a = held (fm0), b = held (off0), c = held (fm8);
            expect (peakOf (a) > 0.01f && same (a, b), "FM, SRC WAVETABLE -> OSC 1, LEVEL 0: bit-identical to CROSS MOD off at LEVEL 0");
            expect (! same (a, c) && allFinite (c), "FM, SRC WAVETABLE, LEVEL 0.8: the output differs");
        }
        {   // CROSS MOD off: SRC WAVETABLE changes nothing, the wavetable sounds dry
            WtPatch wt;  wt.mixOn = false; wt.dest = 1;
            WtPatch osc = wt; osc.src = 0;
            const auto a = held (wt), b = held (osc);
            expect (peakOf (a) > 0.01f && same (a, b), "CROSS MOD off: SRC WAVETABLE renders bit-identically to SRC OSC 1 (the wavetable sounds dry)");
        }
        {   // RingMod at LEVEL 0: DEST is silenced, the two other OSCs sound as without CROSS MOD
            WtPatch ring; ring.mode = (int) MixMode::RingMod; ring.wtAmp = 0.0f;
            WtPatch ref = ring; ref.mixOn = false; ref.destAmp = 0.0f;
            const auto a = held (ring), b = held (ref);
            float dmax = 0.0f;
            for (size_t i = 0; i < a.l.size(); ++i) dmax = std::max ({ dmax, std::abs (a.l[i] - b.l[i]), std::abs (a.r[i] - b.r[i]) });
            std::cout << "        RingMod LEVEL 0 vs the two other OSCs alone: max diff " << dmax << " (peak " << peakOf (b) << ")" << std::endl;
            expect (peakOf (b) > 0.01f && dmax <= 1.0e-6f, "RingMod, SRC WAVETABLE, LEVEL 0: only the two other OSCs sound");
        }
        {   // consumed = not heard dry: RingMod at LEVEL 0.8, the other OSCs off, DEST AMP 0 -> silence
            WtPatch ring; ring.mode = (int) MixMode::RingMod; ring.wtAmp = 0.8f; ring.othersOn = false; ring.destAmp = 0.0f;
            const auto x = held (ring);
            std::cout << "        RingMod LEVEL 0.8, DEST AMP 0, other OSCs off: peak " << peakOf (x) << std::endl;
            expect (x.l.size() > 0 && peakOf (x) == 0.0f, "SRC WAVETABLE at LEVEL 0.8 with CROSS MOD on is not heard dry (DEST AMP 0 -> silence)");
        }
        {   // DEST with OSC DUAL (WIDTH 1), FM and RingMod: the pair takes the offset / product and stays wide
            for (int mode : { (int) MixMode::FM, (int) MixMode::RingMod })
            {
                WtPatch w; w.mode = mode; w.othersOn = false; w.destDual = 20.0f;
                const auto x = held (w, false, 60, 2.0);
                std::cout << "        " << (mode == (int) MixMode::FM ? "FM" : "RING") << " WAVETABLE -> OSC 1 DUAL 20 / WIDTH 1: correlation "
                          << correlationOf (x) << ", peak " << peakOf (x) << std::endl;
                expect (allFinite (x) && peakOf (x) > 0.01f && correlationOf (x) < 0.9,
                        mode == (int) MixMode::FM ? "FM, SRC WAVETABLE: a DEST pair sounds, wide" : "RING, SRC WAVETABLE: a DEST pair sounds, wide");
            }
        }
        {   // layer B: the same FM, on B alone
            WtPatch fm0; fm0.wtAmp = 0.0f;
            WtPatch off0 = fm0; off0.mixOn = false;
            WtPatch fm8; fm8.wtAmp = 0.8f;
            const auto a = held (fm0, true), b = held (off0, true), c = held (fm8, true);
            expect (peakOf (a) > 0.01f && same (a, b) && ! same (a, c) && allFinite (c),
                    "layer B: FM, SRC WAVETABLE - LEVEL 0 bit-identical to CROSS MOD off, LEVEL 0.8 differs");
        }
        {   // full LEVEL at C7: finite, no blow-up (peak within the dry patch's reach)
            WtPatch fm; fm.wtAmp = 1.0f;
            WtPatch dry = fm; dry.mixOn = false;
            WtPatch flat = fm; flat.wtAmp = 0.0f;
            const auto x = held (fm, false, 96), d = held (dry, false, 96), z = held (flat, false, 96);
            std::cout << "        FM full LEVEL at C7: peak " << peakOf (x) << " (dry " << peakOf (d) << ", LEVEL 0 " << peakOf (z)
                      << "), power " << powerOf (x) << " / " << powerOf (d) << " / " << powerOf (z) << ", differs from LEVEL 0: " << ! same (x, z) << std::endl;
            expect (allFinite (x) && peakOf (x) > 0.01f && peakOf (x) <= 1.5f * peakOf (d),
                    "FM, SRC WAVETABLE at full LEVEL, C7: all samples finite, peak within 1.5 x the dry patch's peak");
        }

        // ---- couplings (message thread: the selftest runs on it) ----
        for (const juce::String pre : { juce::String(), bp })
        {
            const char* lay = pre.isEmpty() ? "A" : "B";
            {
                Rig r;
                setParam (*r.p, pre + ID::wavetableOn, 0.0f); setParam (*r.p, pre + ID::oscOn (3), 0.0f);
                setParam (*r.p, pre + ID::mixSrcA, 3.0f); setParam (*r.p, pre + ID::mixSrcB, 0.0f);
                setParam (*r.p, pre + ID::mixModeOn, 1.0f);
                const bool enabled = raw (r, pre + ID::wavetableOn) > 0.5f && raw (r, pre + ID::oscOn (3)) < 0.5f
                                  && raw (r, pre + ID::oscOn (1)) > 0.5f;
                setParam (*r.p, pre + ID::mixSrcA, 1.0f);   // SRC -> OSC 2 with CROSS MOD on
                const bool undone = raw (r, pre + ID::wavetableOn) < 0.5f && raw (r, pre + ID::mixModeOn) > 0.5f
                                 && raw (r, pre + ID::oscOn (2)) > 0.5f;
                expect (enabled, (juce::String ("layer ") + lay + ": SRC WAVETABLE + CROSS MOD on enables wavetableOn, never OSC 3").toRawUTF8());
                expect (undone, (juce::String ("layer ") + lay + ": SRC WAVETABLE -> OSC 2 with CROSS MOD on undoes the auto-enabled wavetableOn").toRawUTF8());
            }
            {
                Rig r;
                setParam (*r.p, pre + ID::mixSrcA, 3.0f); setParam (*r.p, pre + ID::mixSrcB, 0.0f);
                setParam (*r.p, pre + ID::mixModeOn, 1.0f);
                setParam (*r.p, pre + ID::wavetableOn, 0.0f);
                expect (raw (r, pre + ID::mixModeOn) < 0.5f,
                        (juce::String ("layer ") + lay + ": WAVETABLE off while it is the SRC switches CROSS MOD off").toRawUTF8());
            }
            {
                Rig r;   // an OSC as SRC: the wavetable switch is none of CROSS MOD's business
                setParam (*r.p, pre + ID::mixSrcA, 0.0f); setParam (*r.p, pre + ID::mixSrcB, 1.0f);
                setParam (*r.p, pre + ID::mixModeOn, 1.0f);
                setParam (*r.p, pre + ID::wavetableOn, 1.0f); setParam (*r.p, pre + ID::wavetableOn, 0.0f);
                expect (raw (r, pre + ID::mixModeOn) > 0.5f,
                        (juce::String ("layer ") + lay + ": SRC OSC 1 - a WAVETABLE toggle leaves CROSS MOD on").toRawUTF8());
            }
        }

        {   // SRC back onto DEST: WAVETABLE -> OSC 1 while DEST is OSC 1 bumps DEST and undoes wavetableOn
            Rig r;
            setParam (*r.p, ID::wavetableOn, 0.0f);
            setParam (*r.p, ID::mixSrcA, 3.0f); setParam (*r.p, ID::mixSrcB, 0.0f);
            setParam (*r.p, ID::mixModeOn, 1.0f);
            const bool on = raw (r, ID::wavetableOn) > 0.5f;
            setParam (*r.p, ID::mixSrcA, 0.0f);
            expect (on && juce::roundToInt (raw (r, ID::mixSrcA)) == 0 && juce::roundToInt (raw (r, ID::mixSrcB)) != 0
                        && raw (r, ID::wavetableOn) < 0.5f && raw (r, ID::mixModeOn) > 0.5f,
                    "SRC WAVETABLE -> OSC 1 onto DEST OSC 1: DEST bumped off OSC 1, the auto-enabled wavetableOn undone");
        }
        {   // 3b: the auto-enable memory of wavetableOn is shared with the MOD MATRIX (accepted, as for oscOn)
            const int wtModule = ModDest::moduleIndexForLabel ("WAVETABLE");
            auto route = [&] (Rig& r, bool on)
            {
                setParam (*r.p, ID::modSlotSource (1), (float) (int) ModSource::LFO1);
                setParam (*r.p, ID::modSlotParam (1), 3.0f);   // POS
                setParam (*r.p, ID::modSlotModule (1), on ? (float) wtModule : 0.0f);
            };
            Rig r1;
            setParam (*r1.p, ID::wavetableOn, 0.0f);
            route (r1, true);                                   // the matrix switches the WAVETABLE on ...
            const bool matrixOn = raw (r1, ID::wavetableOn) > 0.5f;
            setParam (*r1.p, ID::mixSrcA, 3.0f); setParam (*r1.p, ID::mixModeOn, 1.0f);
            route (r1, false);                                  // ... and off again - CROSS MOD goes with it
            expect (wtModule >= 0 && matrixOn && raw (r1, ID::wavetableOn) < 0.5f && raw (r1, ID::mixModeOn) < 0.5f,
                    "3b: removing the last MOD MATRIX WAVETABLE routing switches wavetableOn and with it CROSS MOD off");
            Rig r2;
            setParam (*r2.p, ID::wavetableOn, 0.0f);
            setParam (*r2.p, ID::mixSrcA, 3.0f); setParam (*r2.p, ID::mixModeOn, 1.0f);   // CROSS MOD switches it on ...
            route (r2, true);
            setParam (*r2.p, ID::mixModeOn, 0.0f);              // ... and off, though the matrix still routes to it
            expect (raw (r2, ID::wavetableOn) < 0.5f,
                    "3b: CROSS MOD off undoes the wavetableOn it enabled, even while the matrix still uses it");
        }

        {   // RANDOM may roll SRC WAVETABLE - then with a real LEVEL
            Rig r;
            int seen = 0, rolls = 0; bool ok = true;
            for (; rolls < 2000 && seen < 3; ++rolls)   // ~1 roll in 8 lands there: loop until 3 are seen
            {
                r.p->randomize();
                if (raw (r, ID::mixModeOn) > 0.5f && juce::roundToInt (raw (r, ID::mixSrcA)) == 3)
                {
                    ++seen;
                    ok = ok && raw (r, ID::wavetableAmp) >= 0.3f - 1.0e-6f && raw (r, ID::wavetableOn) > 0.5f;
                }
            }
            std::cout << "        RANDOM: CROSS MOD on with SRC WAVETABLE in " << seen << " of " << rolls << " rolls" << std::endl;
            expect (seen > 0 && ok, "RANDOM: rolls SRC WAVETABLE with CROSS MOD on, and then always with the WAVETABLE on at LEVEL >= 0.3");
        }
    }

    // ---- The modules without an editor (Stories 2.5, 2.6) -------------------------------------------------
    // The host a module's bind hook gets when there is no editor: the same interface, nothing behind it
    // but the parameters. What it builds must equal what the editor hands the rack, field for field.
    struct HeadlessModuleHost final : ModuleHost
    {
        HeadlessModuleHost (SynthyProcessor& p, juce::String layer, bool inDaw = true) : processor (p), pre (std::move (layer)), hosted (inDaw) {}
        juce::AudioProcessorValueTreeState& apvts() override { return processor.getAPVTS(); }
        juce::String layerPrefix() const override            { return pre; }
        bool hostedByDaw() const override                    { return hosted; }   // false: the standalone's set (REC, HOLD)
        juce::Component* own (std::unique_ptr<juce::Component> c) override { return owned.add (c.release()); }
        SynthyProcessor& processor;
        juce::String pre;
        bool hosted;
        juce::OwnedArray<juce::Component> owned;
    };

    // Both layer hosts with the instrument's side of every port, without an instrument: recorders and
    // the two components a host provides (the keys and the wheels need the processor; a Rig has one).
    // The checks below build the REAL descriptors with it - spec, bind, shared rules - not a copy.
    // Member order: the hosts last, so they go first - a host owns the components the modules built
    // (PERC's grid runs a timer on its port).
    struct HeadlessRack
    {
        explicit HeadlessRack (SynthyProcessor& p, bool inDaw = true)
            : keys (p.getKeyboardState(), juce::MidiKeyboardComponent::horizontalKeyboard), wheels (p),
              hostA (p, {}, inDaw), hostB (p, juce::String (Modules::kLayerBPrefix), inDaw)
        {
            karplus.pluck = [this] { ++plucks; };
            bank.loadSlot = [] (int) {}; bank.assignSlot = [] (int) {}; bank.resetBank = [] {};
            capture.capture = &p.getWaveformCapture();
            keyboard.keyboard = &keys; keyboard.wheels = &wheels;
            keyboard.setHold = [] (bool) {}; keyboard.isHoldOn = [] { return false; };
            seq.apvts = &p.getAPVTS();
            seq.pattern         = [&p] (int l) -> StepPattern& { return p.getPatterns().steps[(size_t) l]; };
            seq.playingStep     = [] (int) { return -1; };
            seq.stepSeconds     = [] (int) { return 0.2; };
            seq.isLatched       = [] (int) { return false; };
            seq.latchRoot       = [] (int) { return -1; };
            seq.setRecordArmed  = [] (int, bool) {};
            seq.noteOn          = [] (int, int, float) {};
            seq.noteOff         = [] (int, int) {};
            seq.auditionChannel = [] (int l) { return SynthyProcessor::auditionChannelOf (l); };
            seq.baseOctave      = [] { return 4; };   // the editor's start octave: the note boxes read the same
            perc.apvts = &p.getAPVTS();
            perc.pattern      = &p.getPatterns().perc;
            perc.playingStep  = [] { return -1; };
            perc.auditionLane = [] (int, int) {};
            perc.isRecording  = [] { return false; };
            perc.setRecording = [] (bool) { return false; };
            perc.hold         = [] (bool) {};
            perc.isHeld       = [] { return false; };
            for (auto* h : { &hostA, &hostB })
            {
                h->serve (&karplus); h->serve (&layers); h->serve (&bank); h->serve (&capture);
                h->serve (&keyboard); h->serve (&seq); h->serve (&perc);
            }
        }
        ModuleHost& host (bool layerB) { return layerB ? static_cast<ModuleHost&> (hostB) : hostA; }
        // The descriptor of a module by its id, as the rack gets it.
        rack::ModuleDescriptor build (const juce::String& moduleId, bool layerB = false)
        {
            for (const auto& m : Modules::all())
                if (m.id == moduleId) return Modules::buildModuleDescriptor (m, host (layerB));
            jassertfalse;
            return {};
        }
        // The relevance predicate of the control bound to `paramId` (knob or combo), or none.
        static std::function<bool()> activeOf (const rack::ModuleDescriptor& d, const juce::String& paramId)
        {
            for (const auto& el : d.body)
            {
                if (auto* k = std::get_if<rack::Knob> (&el);  k != nullptr && k->paramId == paramId) return k->activeWhen;
                if (auto* c = std::get_if<rack::Combo> (&el); c != nullptr && c->paramId == paramId) return c->activeWhen;
            }
            return {};
        }

        int plucks = 0;
        Modules::KarplusPort karplus;
        Modules::LayersPort layers;
        Modules::PresetBankPort bank;
        Modules::CapturePort capture;
        Modules::KeyboardPort keyboard;
        Modules::StepSeqPort seq;
        Modules::PercPort perc;
        FillWidthKeyboard keys;
        PitchModWheels wheels;
        HeadlessModuleHost hostA, hostB;
    };

    // ---- The greying rules (rack/ActiveRules.h): 21.10 / 21.11 / 21.2 / 21.15 / 21.16 ------------------
    // Asked on the descriptors the modules build (OscBind.h, WavetableBind.h, CrossModBind.h) - the rack's
    // own controls, not a copy of the rules. A greyed control is also not moved by a controller knob.
    void activeRuleChecks()
    {
        using namespace Parameters;
        namespace AR = rack::activeRules;
        std::cout << "Greying rules of OSC 1-3, WAVETABLE FREQ and CROSS MOD RATIO, on the modules' own descriptors" << std::endl;
        const juce::String bp (Modules::kLayerBPrefix);
        Rig r;
        HeadlessRack heads (*r.p);
        // WIDTH follows the generator PAN rule, which reads STEREO's output mode: Stereo-Pan = PAN is live.
        auto setPan = [&r] (bool live) { setParam (*r.p, ID::outputMode, (float) (int) (live ? OutputMode::StereoPan : OutputMode::Mono)); };
        setPan (true);

        struct Layer
        {
            juce::String pre;
            std::array<rack::ModuleDescriptor, 3> osc;
            std::function<bool()> wtFreq, ratio;
        };
        auto build = [&] (const juce::String& pre)
        {
            Layer l; l.pre = pre;
            const bool b = pre.isNotEmpty();
            for (int i = 1; i <= 3; ++i)
                l.osc[(size_t) i - 1] = heads.build ("osc" + juce::String (i), b);
            l.wtFreq = HeadlessRack::activeOf (heads.build ("wavetable", b), AR::layerParamId (pre, ID::wavetableFreq));
            l.ratio  = HeadlessRack::activeOf (heads.build ("mixmode", b),   AR::layerParamId (pre, ID::mixRatio));
            return l;
        };
        Layer layers[2] = { build ({}), build (bp) };

        auto rule = [] (const Layer& l, int i, const juce::String& id) -> std::function<bool()>
        {
            for (const auto& el : l.osc[(size_t) i - 1].body)
                if (auto* k = std::get_if<rack::Knob> (&el))
                    if (k->paramId == AR::layerParamId (l.pre, id)) return k->activeWhen;
            return {};
        };
        auto set = [&] (const Layer& l, const juce::String& id, float raw) { setParam (*r.p, AR::layerParamId (l.pre, id), raw); };

        {   // every rule found its knob - a renamed id would drop the rule silently
            bool ok = true;
            for (const auto& l : layers)
                for (int i = 1; i <= 3; ++i)
                    for (const auto& id : { ID::oscUniVoices (i), ID::oscSsMix (i), ID::oscRound (i), ID::oscWidth (i), ID::oscFreq (i) })
                        ok = ok && rule (l, i, id) != nullptr;
            for (const auto& l : layers) ok = ok && l.wtFreq != nullptr && l.ratio != nullptr;
            expect (ok && AR::layerParamId (bp, ID::oscFreq (1)) == bp + ID::oscFreq (1) && AR::layerParamId (bp, ID::outputMode) == juce::String (ID::outputMode),
                    "OSC 1-3 on A and B: VOICES, MIX, ROUND, WIDTH and FREQ each carry a rule, WAVETABLE FREQ and CROSS MOD RATIO too; a B id is prefixed, an instrument id is not");
        }

        for (int li = 0; li < 2; ++li)
        {
            const Layer& l = layers[li];
            const Layer& other = layers[1 - li];
            const juce::String name = li == 0 ? "A" : "B";

            // WAVE: the SuperSaw greys VOICES and lights MIX, the sine greys ROUND - on that oscillator of that layer only
            for (const auto& x : layers) for (int i = 1; i <= 3; ++i) set (x, ID::oscWave (i), (float) (int) WaveformType::Sawtooth);
            bool saw = true;
            for (int i = 1; i <= 3; ++i)
                saw = saw && rule (l, i, ID::oscUniVoices (i))() && ! rule (l, i, ID::oscSsMix (i))() && rule (l, i, ID::oscRound (i))();
            set (l, ID::oscWave (2), (float) (int) WaveformType::SuperSaw);
            const bool super = ! rule (l, 2, ID::oscUniVoices (2))() && rule (l, 2, ID::oscSsMix (2))() && rule (l, 2, ID::oscRound (2))()
                            && rule (l, 1, ID::oscUniVoices (1))() && ! rule (l, 3, ID::oscSsMix (3))()
                            && rule (other, 2, ID::oscUniVoices (2))() && ! rule (other, 2, ID::oscSsMix (2))();
            set (l, ID::oscWave (2), (float) (int) WaveformType::Sine);
            const bool sine = ! rule (l, 2, ID::oscRound (2))() && rule (l, 2, ID::oscUniVoices (2))() && ! rule (l, 2, ID::oscSsMix (2))()
                           && rule (l, 1, ID::oscRound (1))() && rule (l, 3, ID::oscRound (3))() && rule (other, 2, ID::oscRound (2))();
            set (l, ID::oscWave (2), (float) (int) WaveformType::Sawtooth);
            expect (saw && super && sine, ("layer " + name + ": SuperSaw greys VOICES and lights MIX, sine greys ROUND - on OSC 2 alone, the other layer untouched").toRawUTF8());

            setPan (false);
            const bool widthOff = ! rule (l, 1, ID::oscWidth (1))() && ! rule (l, 3, ID::oscWidth (3))();
            setPan (true);
            expect (widthOff && rule (l, 1, ID::oscWidth (1))(), ("layer " + name + ": WIDTH follows the generator PAN rule").toRawUTF8());

            // CROSS MOD RATIO: the SRC's FREQ is greyed, nobody else's
            auto freq = [&] (const Layer& x) { return std::array<bool, 4> { rule (x, 1, ID::oscFreq (1))(), rule (x, 2, ID::oscFreq (2))(), rule (x, 3, ID::oscFreq (3))(), x.wtFreq() }; };
            const std::array<bool, 4> all { true, true, true, true };
            auto only = [] (int src) { std::array<bool, 4> a { true, true, true, true }; a[(size_t) src] = false; return a; };
            for (const auto& x : layers)
            {
                set (x, ID::mixModeOn, 0.0f); set (x, ID::mixMode, (float) (int) MixMode::FM);
                set (x, ID::mixSrcA, 0.0f); set (x, ID::mixSrcB, 1.0f); set (x, ID::mixRatio, 0.0f);
            }
            bool ok = freq (l) == all;
            set (l, ID::mixModeOn, 1.0f);
            ok = ok && freq (l) == all;                       // RATIO FREE
            set (l, ID::mixRatio, 3.0f);                      // x2
            bool each = true;
            for (int src = 0; src < 4; ++src)
            {
                set (l, ID::mixSrcA, (float) src);
                set (l, ID::mixSrcB, src == 0 ? 1.0f : 0.0f);
                each = each && freq (l) == only (src) && freq (other) == all;
            }
            expect (ok && each, ("layer " + name + ": a RATIO greys the FREQ of its SRC (OSC 1, 2, 3, WAVETABLE in turn) and no other, the other layer untouched").toRawUTF8());

            // (SRC == DEST cannot be set: the processor keeps the operands distinct)
            set (l, ID::mixSrcA, 1.0f); set (l, ID::mixSrcB, 0.0f);
            const bool ratioLit = l.ratio() && freq (l) == only (1);
            set (l, ID::mixMode, (float) (int) MixMode::Sync);
            const bool sync = freq (l) == all && ! l.ratio() && other.ratio();
            set (l, ID::mixMode, (float) (int) MixMode::RingMod);
            const bool ring = freq (l) == only (1) && l.ratio();
            set (l, ID::mixModeOn, 0.0f);
            expect (ratioLit && sync && ring && freq (l) == all,
                    ("layer " + name + ": FREQ is free again in SYNC (RATIO itself greyed there, not the other layer's) and with CROSS MOD off; RingMod greys like FM").toRawUTF8());
        }
    }

    // ---- Every module spec against the parameter list (deferred since Stories 1.1 / 1.2) ---------------
    // ModuleFrame builds its attachments straight from a descriptor's ids: an id that is no parameter
    // crashes when the editor opens, a modulation ring on a target the matrix cannot route stays dead.
    // No editor runs here, so the specs are walked instead - layer A's and, for patch modules, layer B's.
    void moduleSpecChecks()
    {
        namespace AR = rack::activeRules;
        std::cout << "Module specs and the descriptors they are bound to, against the parameter list (all modules, A and B)" << std::endl;
        Rig r;
        HeadlessRack heads (*r.p);
        auto& apvts = r.p->getAPVTS();
        const juce::String bp (Modules::kLayerBPrefix);
        const auto specs = Modules::all();

        juce::StringArray badParam, badEnable, badOrder, badBody, badPair, badCombo, badPersist, badRing, badCatalog, dupId, dupModule;
        juce::StringArray seenIds, seenModules;
        int nParams = 0, nBody = 0, nRings = 0;

        auto kindMatches = [&apvts] (const ParamSpec& p) -> bool
        {
            auto* prm = apvts.getParameter (p.id);
            if (prm == nullptr) return false;
            switch (p.kind)
            {
                case ParamSpec::Kind::Bool:   return dynamic_cast<juce::AudioParameterBool*> (prm) != nullptr;
                case ParamSpec::Kind::Int:    return dynamic_cast<juce::AudioParameterInt*> (prm) != nullptr;
                case ParamSpec::Kind::Float:  return dynamic_cast<juce::AudioParameterFloat*> (prm) != nullptr;
                case ParamSpec::Kind::Choice:
                {
                    auto* c = dynamic_cast<juce::AudioParameterChoice*> (prm);
                    return c != nullptr && c->choices == p.choices && ! p.choices.isEmpty()
                        && (p.displayChoices.isEmpty() || p.displayChoices.size() == p.choices.size());
                }
            }
            return false;
        };
        auto exists = [&apvts] (const juce::String& id) { return apvts.getParameter (id) != nullptr; };

        for (const auto& base : specs)
        {
            if (seenModules.contains (base.id)) dupModule.add (base.id);
            seenModules.add (base.id);

            // the matrix catalog's row for this module (by its on/off id), if it has one
            const ModDest::Module* cat = nullptr;
            for (int m = 0; m < ModDest::kNumModules; ++m)
                if (base.enableParamId.isNotEmpty() && base.enableParamId == ModDest::modules[m].enableId)
                    cat = &ModDest::modules[m];

            for (const juce::String& pre : { juce::String(), bp })
            {
                if (pre.isNotEmpty() && ! base.layered) continue;
                const ModuleSpec m = AR::layerSpec (pre, base);
                const juce::String tag = (pre.isNotEmpty() ? "B " : "") + base.id + ": ";

                // 1. every parameter exists, as the kind the spec says, once in the whole instrument
                juce::StringArray keys;
                for (const auto& p : m.params)
                {
                    ++nParams;
                    if (! kindMatches (p)) badParam.add (tag + p.id);
                    if (seenIds.contains (p.id)) dupId.add (tag + p.id);
                    seenIds.add (p.id);
                    if (p.persistKey.isEmpty() || keys.contains (p.persistKey)) badPersist.add (tag + p.id + " (" + p.persistKey + ")");
                    keys.add (p.persistKey);
                    if (p.legacyPersistKey.isNotEmpty()) { if (keys.contains (p.legacyPersistKey)) badPersist.add (tag + p.id + " (legacy " + p.legacyPersistKey + ")"); keys.add (p.legacyPersistKey); }
                }

                // 2. the header switch is a Bool of this module, and the registry names the same one
                if (m.enableParamId.isNotEmpty())
                {
                    bool own = false;
                    for (const auto& p : m.params) own = own || (p.id == m.enableParamId && p.kind == ParamSpec::Kind::Bool);
                    bool layered = false;
                    if (! own || Modules::moduleEnableParamId (base.id, &layered) != base.enableParamId || layered != base.layered)
                        badEnable.add (tag + m.enableParamId);
                }

                // 3. bodyOrder names shown params of this module, each once
                juce::StringArray ordered;
                for (const auto& id : m.bodyOrder)
                {
                    if (id.isEmpty() || id.startsWith ("step:")) continue;
                    bool shown = false;
                    for (const auto& p : m.params) shown = shown || (p.id == id && p.showInBody && p.id != m.enableParamId);
                    if (! shown || ordered.contains (id)) badOrder.add (tag + id);
                    ordered.add (id);
                }

                // 4. the descriptor the rack gets: every id a control binds to is a parameter
                const auto d = Modules::buildModuleDescriptor (base, heads.host (pre.isNotEmpty()));   // spec + bind + shared rules
                if (d.enableParam.isNotEmpty() && ! exists (d.enableParam)) badBody.add (tag + "enable " + d.enableParam);
                std::vector<LFOTarget> rings;
                for (const auto& el : d.body)
                {
                    if (auto* k = std::get_if<rack::Knob> (&el))
                    {
                        ++nBody;
                        if (k->patternStep < 0 && ! exists (k->paramId)) badBody.add (tag + "knob '" + k->paramId + "'");
                        for (const auto* extra : { &k->toggleParamId, &k->accentParamId, &k->altParamId })
                            if (extra->isNotEmpty() && ! exists (*extra)) badBody.add (tag + "knob " + k->paramId + " -> " + *extra);
                        if ((k->toDisplay != nullptr) != (k->fromDisplay != nullptr)) badPair.add (tag + k->paramId);
                        // 5. a ring's target is one the MOD MATRIX can route to THIS module, and no two knobs share it
                        if (k->modTarget != LFOTarget::Off)
                        {
                            ++nRings;
                            bool routed = false;
                            if (cat != nullptr)
                                for (int i = 0; i < cat->numParams; ++i) routed = routed || cat->params[i].target == k->modTarget;
                            if (! routed || std::find (rings.begin(), rings.end(), k->modTarget) != rings.end())
                                badRing.add (tag + k->paramId);
                            rings.push_back (k->modTarget);
                        }
                    }
                    else if (auto* c = std::get_if<rack::Combo> (&el))
                    {
                        ++nBody;
                        auto* prm = apvts.getParameter (c->paramId);
                        if (prm == nullptr) { badBody.add (tag + "combo '" + c->paramId + "'"); continue; }
                        // a plain combo maps by INDEX: as many items as the parameter has choices
                        if (auto* items = std::get_if<juce::StringArray> (&c->items); items != nullptr && ! c->indexIsValue && ! c->itemValues)
                            if (auto* ch = dynamic_cast<juce::AudioParameterChoice*> (prm); ch == nullptr || ch->choices.size() != items->size())
                                badCombo.add (tag + c->paramId);
                    }
                    else if (auto* t = std::get_if<rack::Toggle> (&el))
                    {
                        ++nBody;
                        if (dynamic_cast<juce::AudioParameterBool*> (apvts.getParameter (t->paramId)) == nullptr) badBody.add (tag + "toggle '" + t->paramId + "'");
                    }
                }
            }
        }

        // 6. the other way round: a module the matrix lists has its switch in the instrument (and in B)
        for (int m = 1; m < ModDest::kNumModules; ++m)
        {
            const juce::String en (ModDest::modules[m].enableId);
            if (en.isEmpty()) continue;
            if (dynamic_cast<juce::AudioParameterBool*> (apvts.getParameter (en)) == nullptr
                || (Modules::isLayeredParamId (en) && ! exists (bp + en)))
                badCatalog.add (juce::String (ModDest::modules[m].label) + " -> " + en);
        }

        auto report = [] (const juce::StringArray& bad, const juce::String& what)
        {
            if (! bad.isEmpty()) std::cout << "        " << bad.joinIntoString (", ") << std::endl;
            expect (bad.isEmpty(), what.toRawUTF8());
        };
        std::cout << "        " << specs.size() << " modules, " << nParams << " parameters, " << nBody << " bound controls, " << nRings << " rings" << std::endl;
        expect (specs.size() > 30 && nParams > 500 && nBody > 300 && nRings > 60, "the walk saw the instrument (modules, parameters, controls, rings)");
        report (dupModule,  "module ids are unique");
        report (badParam,   "every spec parameter exists as the kind the spec says (a Choice with the spec's choices)");
        report (dupId,      "no parameter id is declared twice");
        report (badPersist, "inside a module every parameter has its own preset key (legacy keys included)");
        report (badEnable,  "a module's switch is a Bool of its own, and the registry names the same one");
        report (badOrder,   "bodyOrder names shown parameters of the module, each once");
        report (badBody,    "every knob, combo, toggle and corner switch of a spec-built body binds to a parameter");
        report (badPair,    "a knob's display transform is a pair or absent");
        report (badCombo,   "a plain combo has as many items as its parameter has choices");
        report (badRing,    "a knob's modulation ring names a target the MOD MATRIX routes to that module, once per module");
        report (badCatalog, "every module the MOD MATRIX lists has its switch as a parameter, on B too if it is a patch module");
    }

    // ---- Story 2.5: one path from a module's files to the rack ------------------------------------------
    void genericPathChecks()
    {
        std::cout << "Every module down one path: order, every frame from its own files, headless == editor (Stories 2.5, 2.6)" << std::endl;
        const juce::String bp (Modules::kLayerBPrefix);
        Rig r;
        struct Seen { juce::String id; bool layerB, fromSpec; juce::String dump; };
        std::vector<Seen> seen;
        const bool wasSuspended = PresetIO::writesSuspended();
        PresetIO::writesSuspended() = true;
        std::vector<rack::ModuleDescriptor> editorsOwn;   // copies of the editor's STEP SEQ (A) and PERC: their closures reach the editor's ports while it lives
        rack::descriptorTap() = [&seen, &editorsOwn] (const rack::ModuleDescriptor& d)
        {
            seen.push_back ({ d.id, d.layerB, d.fromSpec, rack::dumpDescriptor (d) });
            if (d.id == "stepseq" || d.id == "perc") editorsOwn.push_back (d);
        };
        auto editor = std::make_unique<SynthyEditor> (*r.p);
        rack::descriptorTap() = nullptr;
        PresetIO::writesSuspended() = wasSuspended;

        const auto specs = Modules::all();
        const auto& order = Modules::rackOrder();

        juce::StringArray allIds, layeredOrder, seenA, seenB, unstamped;
        for (const auto& m : specs) allIds.add (m.id);
        for (const auto& id : order)
            for (const auto& m : specs)
                if (m.id == id && m.layered) layeredOrder.add (id);
        for (const auto& s : seen)
        {
            const juce::String id = s.layerB ? s.id.substring (bp.length()) : s.id;
            (s.layerB ? seenB : seenA).add (id);
            if (! s.fromSpec) unstamped.add (s.id);
        }
        auto sameSet = [] (juce::StringArray a, juce::StringArray b) { a.sort (false); b.sort (false); return a == b; };

        expect (sameSet (order, allIds) && order.size() == allIds.size() && order[0] == "presets", "rackOrder() names every module of all() once, PRESETS first");
        expect (seenA == order,        "layer A's frames reach the rack in rackOrder()");
        expect (seenB == layeredOrder, "layer B's frames: the patch modules, in the same order");
        expect (unstamped.isEmpty() && seen.size() == (size_t) (order.size() + layeredOrder.size()),
                ("every frame of the rack was built by the generic path (" + juce::String ((int) seen.size()) + " frames)"
                 + (unstamped.isEmpty() ? juce::String() : " - built elsewhere: " + unstamped.joinIntoString (" "))).toRawUTF8());

        // The module files alone, no editor: the same descriptor.
        HeadlessRack heads (*r.p);
        auto& hostA = heads.hostA; auto& hostB = heads.hostB;
        auto& layers = heads.layers; auto& bank = heads.bank; auto& perc = heads.perc; int& plucks = heads.plucks;
        juce::StringArray differs;
        int compared = 0;
        for (const auto& m : specs)
        {
            for (int li = 0; li < (m.layered ? 2 : 1); ++li)
            {
                auto d = Modules::buildModuleDescriptor (m, li == 0 ? hostA : hostB);
                d.layerB = li == 1;
                const juce::String mine = rack::dumpDescriptor (d);
                bool found = false;
                for (const auto& s : seen)
                    if (s.id == d.id && s.layerB == d.layerB) { found = true; if (s.dump != mine) differs.add (d.id); }
                if (! found) differs.add (d.id + "(missing)");
                ++compared;
            }
        }
        expect (differs.isEmpty() && compared == (int) seen.size(),
                (juce::String (compared) + " descriptors built without an editor equal the editor's, field for field" + (differs.isEmpty() ? juce::String() : " - differ: " + differs.joinIntoString (" "))).toRawUTF8());

        // A port is the module's: what it registers and what it asks for arrives.
        bool pluckWired = false;
        for (const auto& m : specs)
            if (m.id == "stringkarplus")
            {
                auto d = Modules::buildModuleDescriptor (m, hostA);
                if (auto* a = d.body.empty() ? nullptr : std::get_if<rack::Action> (&d.body.front()); a != nullptr && a->onClick)
                { const int before = plucks; a->onClick(); pluckWired = plucks == before + 1; }
            }
        expect (pluckWired && layers.selector != nullptr && bank.panel != nullptr,
                "ports: PLUCK reaches the host's KarplusPort; LAYERS and PRESETS registered their components");
        expect (perc.moduleId == "perc" && perc.view.grid != nullptr, "ports: PERC told its id and registered its step field");
        // Both layers' KARPLUS were bound above, A then B, on this one port: Space presses A's PLUCK.
        expect (heads.karplus.moduleId == "stringkarplus",
                ("ports: KARPLUS registered its frame's id for Space, layer A's after both layers were bound - got '" + heads.karplus.moduleId + "'").toRawUTF8());

        // The seams of Story 2.6 (code review 2026-12-25): each of these was one line a change could
        // drop without a failing check.
        {
            using namespace Parameters;
            // SET (A, B) and KIT follow the sample store: the real combos say so.
            auto followsStore = [&heads] (const char* moduleId, bool layerB, const juce::String& paramId)
            {
                const auto d = heads.build (moduleId, layerB);
                for (const auto& el : d.body)
                    if (auto* c = std::get_if<rack::Combo> (&el); c != nullptr && c->paramId == paramId)
                        return c->providerVersion != nullptr && c->providerVersion() == SampleBankStore::instance().getNumSets();
                return false;
            };
            expect (followsStore ("sampler", false, ID::samplerSet) && followsStore ("sampler", true, bp + ID::samplerSet) && followsStore ("perc", false, ID::percKit),
                    "SAMPLER SET (A and B) and PERC KIT carry a providerVersion: the sample store's set count");

            // WAVETABLE's BANK (A and B): a list from the bank store, item index == value (22.9's deferral).
            auto bankFollowsStore = [&heads] (bool layerB, const juce::String& paramId)
            {
                const auto d = heads.build ("wavetable", layerB);
                for (const auto& el : d.body)
                    if (auto* c = std::get_if<rack::Combo> (&el); c != nullptr && c->paramId == paramId)
                        if (auto* provider = std::get_if<std::function<juce::StringArray()>> (&c->items); provider != nullptr && *provider)
                            return c->label == "BANK" && c->indexIsValue
                                   && (*provider)() == WavetableBankStore::instance().getNames() && (*provider)().size() > 0;
                return false;
            };
            expect (bankFollowsStore (false, ID::wavetableBank) && bankFollowsStore (true, bp + ID::wavetableBank),
                    "WAVETABLE BANK (A and B): the bank store's names, item index == parameter value");

            // VOL is the knob's caption; a DAW project knows the parameter as PERC AMP.
            auto* amp = r.p->getAPVTS().getParameter (ID::percAmp);
            expect (amp != nullptr && amp->getName (200) == "PERC AMP",
                    ("percAmp is named PERC AMP for the host - got '" + (amp != nullptr ? amp->getName (200) : juce::String()) + "'").toRawUTF8());

            // The standalone's set: PERC has REC, and REC goes through the view (an accepted start is a
            // writing surface); KEYBOARD has HOLD. A hosted editor builds neither.
            {
                HeadlessRack alone (*r.p, false);
                int started = 0; bool asked = false;
                alone.perc.setRecording   = [&asked] (bool on) { asked = on; return true; };
                alone.perc.writingStarted = [&started] { ++started; };
                auto titles = [] (const rack::ModuleDescriptor& d)
                {
                    juce::StringArray t;
                    for (const auto& a : d.headerActions) t.add (a.title);
                    return t.joinIntoString (" ");
                };
                const auto sd = alone.build ("perc");
                const auto hd = heads.build ("perc");
                for (const auto& a : sd.headerActions)
                    if (a.title == "REC" && a.onToggle) a.onToggle (true);
                expect (titles (sd) == "STOP REC COPY x2 LOAD MIDI SAVE MIDI" && titles (hd) == "STOP COPY x2 LOAD MIDI SAVE MIDI" && asked && started == 1,
                        ("PERC's header: REC in the standalone only, and REC starts a recording through the view - got '" + titles (sd) + "' / '" + titles (hd) + "'").toRawUTF8());
                expect (titles (alone.build ("keyboard")).contains ("HOLD") && ! titles (heads.build ("keyboard")).contains ("HOLD"),
                        "KEYBOARD's header: HOLD in the standalone only");
            }

            // PERC's view on its real step field: UP / DOWN move the selected lane, the ring shows its
            // half, a page pick moves the grid's window, and a ring on a field nobody sees ends.
            {
                const auto pd = heads.build ("perc");
                auto& pv = heads.perc.view;
                auto* g = pv.grid.getComponent();
                auto lane = [&r] { return juce::roundToInt (r.p->getAPVTS().getRawParameterValue (ID::percLane)->load()); };
                bool ok = g != nullptr;
                if (ok)
                {
                    setParam (*r.p, ID::percLane, 2.0f);
                    pv.setRing (0);
                    pv.key (juce::KeyPress (juce::KeyPress::upKey));
                    const bool up = lane() == 1;
                    pv.key (juce::KeyPress (juce::KeyPress::downKey)); pv.key (juce::KeyPress (juce::KeyPress::downKey));
                    const bool down = lane() == 3 && g->laneOffset() == 0;
                    g->selectLane (5); pv.ringReveal();
                    const bool half = g->laneOffset() == 4;
                    pv.setPage (2, true);
                    const bool window = g->pageOffsetShown() == 2 * PercSequencer::kPageSteps;
                    const bool still = pv.ring() == 0;
                    pv.tick();   // the headless grid is on no screen
                    ok = up && down && half && window && still && pv.ring() < 0;
                    pv.setPage (0, false); pv.setFollow (true);
                    setParam (*r.p, ID::percLane, 1.0f);
                }
                expect (ok, "PERC's view on its step field: UP / DOWN select the lane, the ring shows its half, a page pick moves the window, an unseen ring ends");
            }

            // COPY on PERC's step field (16.x, 22.10): the header latch arms it, the first click picks
            // the source column, every further click stamps it - all eight lanes, with their strengths.
            {
                const auto pd = heads.build ("perc");
                auto* g = heads.perc.view.grid.getComponent();
                std::function<void (bool)> copy;
                for (const auto& a : pd.headerActions) if (a.title == "COPY") copy = a.onToggle;
                auto& pat = r.p->getPatterns().perc;
                bool ok = g != nullptr && copy != nullptr;
                if (ok)
                {
                    g->setSize (960, 200);
                    g->setPageOffset (0); g->showHalfOf (0);
                    pat.clear();
                    pat.setVelocity (0, 2, 127); pat.setVelocity (5, 2, 64);   // lane 6 sits on the half that is not shown
                    pat.setVelocity (1, 7, 100);                               // a hit the stamp must clear
                    auto click = [g] (int step)   // a left click on lane 1's cell of that step (the grid's own geometry: PercGrid::geometry)
                    {
                        const auto full = g->getLocalBounds().reduced (2).toFloat();
                        const float lw = (float) g->labelWidth();
                        const float cw = (full.getWidth() - lw) / (float) PercSequencer::kPageSteps, ch = full.getHeight() / 5.0f;   // four lanes + the number strip
                        const juce::Point<float> at (full.getX() + lw + ((float) step + 0.5f) * cw, full.getY() + 1.5f * ch);
                        g->mouseDown (juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier),
                                                        juce::MouseInputSource::defaultPressure, juce::MouseInputSource::defaultOrientation,
                                                        juce::MouseInputSource::defaultRotation, juce::MouseInputSource::defaultTiltX, juce::MouseInputSource::defaultTiltY,
                                                        g, g, juce::Time::getCurrentTime(), at, juce::Time::getCurrentTime(), 1, false));
                    };
                    copy (true);
                    click (2); click (7); click (9);
                    copy (false);
                    ok = pat.velocity (0, 7) == 127 && pat.velocity (5, 7) == 64 && pat.velocity (1, 7) == 0
                         && pat.velocity (0, 9) == 127 && pat.velocity (5, 9) == 64
                         && pat.velocity (0, 2) == 127 && pat.velocity (5, 2) == 64 && pat.velocity (0, 3) == 0;
                    pat.clear();
                }
                expect (ok, "PERC's COPY: the first click picks the column, the next ones stamp all eight lanes with their strengths, the source stays");
            }

            // HOLD's end on a hidden KEYBOARD asks the keys' parent: that is the module's frame, and it
            // goes invisible with the module.
            {
                const bool wasSuspendedHere = PresetIO::writesSuspended();
                PresetIO::writesSuspended() = true;
                rack::Rack kbRack (r.p->getAPVTS(), rack::Rack::kDefaultCols, { rack::Rack::Zone::Input });
                kbRack.addModule (heads.build ("keyboard"));
                auto* kf = kbRack.moduleById ("keyboard");
                const bool inFrame = kf != nullptr && heads.keys.getParentComponent() == kf && kf->isVisible();
                kbRack.setModuleVisible ("keyboard", false);
                expect (inFrame && heads.keys.getParentComponent() == kf && ! kf->isVisible(),
                        "the keys sit directly in KEYBOARD's frame, and hiding the module makes that parent invisible (HOLD's end rule)");
                setParam (*r.p, ID::keyboardOn, 1.0f);
                PresetIO::writesSuspended() = wasSuspendedHere;
            }

            // 15.10: the rack tells STEP SEQ whether its frame is on screen (onShownChanged), and the
            // module keeps no write cursor out of sight. A's and B's frame are never shown together.
            {
                const bool wasSuspendedHere = PresetIO::writesSuspended();
                PresetIO::writesSuspended() = true;
                auto& sv = heads.seq.view;
                const juce::String bPre (Modules::kLayerBPrefix);
                const auto dA = heads.build ("stepseq"), dB = heads.build ("stepseq", true);
                const bool declared = dA.onShownChanged != nullptr && dB.onShownChanged != nullptr;
                {
                    juce::Component window;
                    rack::Rack sr (r.p->getAPVTS(), rack::Rack::kDefaultCols, { rack::Rack::Zone::Modulation });
                    window.addAndMakeVisible (sr);
                    sr.addModule (dA);
                    sr.addLayerBModule ("stepseq", dB);
                    sr.setModuleVisible ("stepseq", true);
                    setParam (*r.p, ID::seqOn, 1.0f); setParam (*r.p, bPre + ID::seqOn, 1.0f);
                    setParam (*r.p, ID::seqLength, 16.0f); setParam (*r.p, bPre + ID::seqLength, 16.0f);
                    sv.tick();
                    const bool viewA = sv.canWrite (0) && ! sv.canWrite (1);
                    sv.setCursor (1, 0);
                    const bool bRefused = sv.cursor() < 0;
                    sv.setCursor (0, 3);
                    sr.setLayerView (1);
                    const bool aEnded = sv.cursor() < 0 && ! sv.canWrite (0);   // right after the call, no tick
                    sr.setModuleVisible ("stepseq", true);   // each layer has its own MODULES tick
                    setParam (*r.p, bPre + ID::seqOn, 1.0f); sv.tick();
                    const bool bShown = sv.canWrite (1);
                    sv.setCursor (1, 3);
                    const bool bWrites = sv.cursor() == 3 && sv.cursorLane() == 1;
                    window.setVisible (false);   // a stand-in for the minimised window: the frame's own flag stays
                    const bool minimisedKeeps = sv.cursor() == 3;
                    window.setVisible (true);
                    sr.setLayerView (0);
                    const bool bEnded = sv.cursor() < 0 && sv.canWrite (0);
                    // MODULES: switched on, the switch edge ended it before this story - the hole was the module that is off.
                    setParam (*r.p, ID::seqOn, 0.0f); sv.tick();
                    sv.setCursor (0, 1);
                    const bool offWrites = sv.cursor() == 1;
                    sr.setModuleVisible ("stepseq", false);
                    const bool hiddenEnded = sv.cursor() < 0 && ! sv.canWrite (0);
                    expect (declared && viewA && bRefused && aEnded && bShown && bWrites && bEnded,
                            (juce::String ("STEP SEQ on a rack: the layer view decides which figure takes a cursor") + (viewA && bRefused ? "" : " (FAILED)")
                             + ", changing the view ends the cursor at once, A's" + (aEnded ? "" : " (FAILED)") + " and B's" + (bEnded ? "" : " (FAILED)")).toRawUTF8());
                    expect (minimisedKeeps && offWrites && hiddenEnded,
                            (juce::String ("STEP SEQ on a rack: a hidden window keeps the cursor") + (minimisedKeeps ? "" : " (FAILED)")
                             + ", hiding the module while it is off ends it" + (hiddenEnded ? "" : " (FAILED)")).toRawUTF8());
                }
                sv.setSeen (0, true); sv.setSeen (1, true);   // the rack is gone: the frame-less host is seen again
                setParam (*r.p, ID::seqOn, 0.0f); setParam (*r.p, bPre + ID::seqOn, 0.0f); sv.tick();
                PresetIO::writesSuspended() = wasSuspendedHere;
            }

            // One writing surface in the rack, on the EDITOR's own ports (serveModulePorts): a cursor
            // ends PERC's recording, a ring ends the cursor. Driven through the editor's descriptors.
            {
                const rack::ModuleDescriptor* edSeq = nullptr; const rack::ModuleDescriptor* edPerc = nullptr;
                for (const auto& d : editorsOwn) { if (d.id == "stepseq") edSeq = &d; if (d.id == "perc") edPerc = &d; }
                auto* edGrid = edPerc != nullptr && ! edPerc->body.empty() && std::holds_alternative<rack::Display> (edPerc->body.front())
                                   ? dynamic_cast<PercGrid*> (std::get<rack::Display> (edPerc->body.front()).component) : nullptr;
                bool cursorEndsRecording = false, ringEndsCursor = false;
                if (edSeq != nullptr && edGrid != nullptr && edSeq->onReset && edPerc->onReset)
                {
                    auto cursorSet = [edSeq]
                    {
                        for (const auto& el : edSeq->body)
                            if (auto* k = std::get_if<rack::Knob> (&el); k != nullptr && k->patternStep >= 0 && k->highlightWhen && k->highlightWhen())
                                return true;
                        return false;
                    };
                    {   // 15.10: the cursor needs its STEP SEQ on screen (hidden in the default layout)
                        const bool ws = PresetIO::writesSuspended();
                        PresetIO::writesSuspended() = true;
                        if (auto* er = editor->rackForTest()) { er->setLayerView (0); er->setModuleVisible ("stepseq", true); }
                        PresetIO::writesSuspended() = ws;
                    }
                    setParam (*r.p, ID::percOn, 1.0f); setParam (*r.p, ID::seqOn, 1.0f);
                    r.p->setPercRecordingForTest (true);
                    edSeq->onReset();   // reset arms the cursor at step 1 while STEP SEQ is on
                    const bool armedCursor = cursorSet();
                    cursorEndsRecording = armedCursor && ! r.p->isPercRecording();

                    // Shift + click on a cell of the editor's grid sets the ring. The grid's geometry is
                    // its own: sweep one row until a cell takes the click.
                    edGrid->setSize (960, 200);
                    const auto shift = juce::ModifierKeys (juce::ModifierKeys::shiftModifier | juce::ModifierKeys::leftButtonModifier);
                    for (float x = 2.0f; x < 958.0f && cursorSet(); x += 4.0f)
                    {
                        const juce::Point<float> at (x, 100.0f);
                        edGrid->mouseDown (juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), at, shift,
                                                             juce::MouseInputSource::defaultPressure, juce::MouseInputSource::defaultOrientation,
                                                             juce::MouseInputSource::defaultRotation, juce::MouseInputSource::defaultTiltX, juce::MouseInputSource::defaultTiltY,
                                                             edGrid, edGrid, juce::Time::getCurrentTime(), at, juce::Time::getCurrentTime(), 1, false));
                    }
                    ringEndsCursor = armedCursor && ! cursorSet();
                    edPerc->onReset();   // ends the ring
                    setParam (*r.p, ID::percLane, 1.0f);
                    setParam (*r.p, ID::percOn, 0.0f); setParam (*r.p, ID::seqOn, 0.0f);
                }
                expect (cursorEndsRecording && ringEndsCursor,
                        (juce::String ("one writing surface, as the editor wires its ports: a cursor ends PERC's recording")
                         + (cursorEndsRecording ? "" : " (FAILED)") + ", a ring ends the cursor" + (ringEndsCursor ? "" : " (FAILED)")).toRawUTF8());
            }
        }

        // PERC's and STEP SEQ's bodies as the rack gets them (deferred since 16.4 / 22.9: they were
        // assembled in the editor, out of the selftest's reach). The order is the controller's knob order.
        {
            using namespace Parameters;
            const auto d = heads.build ("perc");
            juce::StringArray ids, labels;
            int spacers = 0, lenCoarse = 0;
            for (const auto& el : d.body)
            {
                if (auto* k = std::get_if<rack::Knob> (&el))       { ids.add (k->paramId); labels.add (k->label); if (k->paramId == ID::percLength) lenCoarse = k->coarseStep; }
                else if (auto* c = std::get_if<rack::Combo> (&el)) { ids.add (c->paramId); labels.add (c->label); }
                else if (auto* t = std::get_if<rack::Toggle> (&el)) { ids.add (t->paramId); labels.add (t->label); }
                else if (std::holds_alternative<rack::Caption> (el)) ++spacers;
            }
            const auto* grid = d.body.empty() ? nullptr : std::get_if<rack::Display> (&d.body.front());
            expect (grid != nullptr && grid->slots == 19 && dynamic_cast<PercGrid*> (grid->component) != nullptr
                    && ids.joinIntoString (" ") == "percKit percLane percNote1 percLevel1 percPan1 percSync percRate percLength percAmp percVel"
                    && labels.joinIntoString (" ") == "KIT LANE NOTE AMP PAN SYNC RATE LEN VOL VELOCITY" && spacers == 7 && lenCoarse == 8,
                    ("PERC's body: the grid over nineteen slots, then KIT LANE NOTE AMP PAN SYNC RATE LEN VOL VELOCITY and the spacers; LEN in eights - got "
                     + ids.joinIntoString (" ") + " / " + juce::String (spacers) + " spacers").toRawUTF8());
            setParam (*r.p, ID::percLane, 6.0f);
            const auto reach = rack::countableParamIds (d).joinIntoString (" ");
            setParam (*r.p, ID::percLane, 1.0f);
            expect (d.laneKnobs.count == PercSequencer::kLanes && d.laneKnobs.lane != nullptr
                    && reach.contains ("percNote6") && reach.contains ("percLevel6") && reach.contains ("percPan6") && ! reach.contains ("percNote1"),
                    ("PERC with LANE 6: the controller reaches lane 6's NOTE, AMP and PAN - got " + reach).toRawUTF8());

            for (const bool b : { false, true })
            {
                const auto sd = heads.build ("stepseq", b);
                int cells = 0, wired = 0, lenStep = 0;
                for (const auto& el : sd.body)
                    if (auto* k = std::get_if<rack::Knob> (&el))
                    {
                        if (k->patternStep >= 0) { ++cells; if (k->audition && k->highlightWhen && k->playingWhen && k->textFromValue && k->altAudition) ++wired; }
                        else if (k->paramId == (b ? bp : juce::String()) + ID::seqLength) lenStep = k->coarseStep;
                    }
                expect (cells == StepSequencer::kPageSteps && wired == cells && lenStep == 8 && sd.stepPattern == &r.p->getPatterns().steps[b ? 1 : 0]
                        && sd.lenMarkerLengthParam == (b ? bp : juce::String()) + ID::seqLength && sd.altRowTitle == "GATE",
                        (juce::String ("STEP SEQ ") + (b ? "B" : "A") + ": 48 step cells, each wired to its layer's figure and the view; LEN in eights; the GATE row").toRawUTF8());
            }

            // Reset arms writing at step 1 only while the module is on (maintainer 2026-10-19).
            auto sd = heads.build ("stepseq");
            auto& view = heads.seq.view;
            setParam (*r.p, ID::seqOn, 0.0f); view.setCursor (0, 5);
            sd.onReset();
            const bool offEnds = view.cursor() < 0;
            setParam (*r.p, ID::seqOn, 1.0f);
            sd.onReset();
            const bool onArms = view.cursor() == 0 && view.cursorLane() == 0;
            view.stopCursor(); setParam (*r.p, ID::seqOn, 0.0f);
            expect (offEnds && onArms, "STEP SEQ's reset arms writing at step 1 while the module is on, and only ends it while off");

            // PERC's reset and preset reset end the ring.
            auto pd = heads.build ("perc");
            heads.perc.view.setRing (3); pd.onReset();
            const bool resetEnds = heads.perc.view.ring() < 0;
            heads.perc.view.setRing (3); pd.onPresetReset();
            expect (resetEnds && heads.perc.view.ring() < 0, "PERC's reset and preset reset end the writing ring");
        }

        // What the rack does for a module because its descriptor asks (Story 2.6) - no reach by id.
        {
            using namespace Parameters;
            // A provider list with a version: the frame re-lists on a change, on its own tick, and the
            // parameter that already pointed at the new entry finds its item in that same tick.
            juce::StringArray names { "(no kit)" };
            juce::Array<int> values { 0 };
            int version = 1, listed = 0;
            rack::ModuleDescriptor d;
            d.id = "versiontest"; d.title = "KIT"; d.sizeClass = rack::SizeClass::W8H1;
            rack::Combo kit { ID::percKit, "KIT", std::function<juce::StringArray()> ([&] { ++listed; return names; }) };
            kit.indexIsValue = true;
            kit.itemValues = [&] { return values; };
            kit.providerVersion = [&] { return version; };
            d.body = { kit };
            setParam (*r.p, ID::percKit, 7.0f);   // the patch plays set 7, which has not arrived yet
            rack::ModuleFrame frame (r.p->getAPVTS(), d);
            juce::ComboBox* box = nullptr;
            for (auto* c : frame.getChildren()) if (auto* b = dynamic_cast<juce::ComboBox*> (c)) box = b;
            auto tick = [&frame] { frame.pollNow(); };
            if (box == nullptr) { expect (false, "version-combo frame builds its box"); return; }
            tick();
            const int afterFirst = listed;
            tick(); tick();
            const bool quiet = listed == afterFirst && box->getNumItems() == 1;
            names.add ("Kit Seven"); values.add (7); ++version;   // the background preload delivered it
            tick();
            expect (quiet && listed == afterFirst + 1 && box->getNumItems() == 2 && box->getText() == "Kit Seven",
                    ("a provider list with a version: no re-list while the number stands, one on a change, and the box shows the set the parameter meant - got '"
                     + box->getText() + "', " + juce::String (listed - afterFirst) + " re-list(s)").toRawUTF8());
            setParam (*r.p, ID::percKit, 0.0f);

            // lockedWhenHosted: the rack locks that frame when it is told it is hosted, and no other.
            rack::Rack hostedRack (r.p->getAPVTS(), rack::Rack::kDefaultCols, { rack::Rack::Zone::MasterBus, rack::Rack::Zone::Generators });
            hostedRack.addModule (heads.build ("master"));
            hostedRack.addModule (heads.build ("osc1"));
            auto* master = hostedRack.moduleById ("master");
            auto* osc    = hostedRack.moduleById ("osc1");
            const bool before = master != nullptr && osc != nullptr && ! master->isHostLocked();
            hostedRack.setHosted (true);
            expect (before && master->isHostLocked() && ! osc->isHostLocked(),
                    "a hosted rack locks MASTER - the module says lockedWhenHosted itself - and no other frame");
        }

        // P-MOD-5: a control on a parameter the module does not own is declared; every declared id exists.
        juce::StringArray undeclared, unknown;
        for (const auto& m : specs)
        {
            for (const auto& f : m.foreign)
                if (r.p->getAPVTS().getParameter (f.paramId) == nullptr) unknown.add (m.id + ":" + f.paramId);
            auto d = Modules::buildModuleDescriptor (m, hostA);
            for (const auto& el : d.body)
            {
                juce::String id;
                std::visit ([&id] (const auto& e) { if constexpr (requires { e.paramId; }) id = e.paramId; }, el);
                if (id.isEmpty()) continue;
                bool own = false, shown = false;
                for (const auto& ps : m.params) own = own || ps.id == id;
                for (const auto& f : m.foreign) shown = shown || (f.paramId == id && f.use == ModuleSpec::Foreign::Use::Shows);
                if (! own && ! shown) undeclared.add (m.id + ":" + id);
            }
        }
        expect (undeclared.isEmpty() && unknown.isEmpty(),
                ("foreign parameters: every control on another module's parameter is declared, every declared id exists"
                 + (undeclared.isEmpty() ? juce::String() : " - undeclared: " + undeclared.joinIntoString (" "))
                 + (unknown.isEmpty() ? juce::String() : " - unknown: " + unknown.joinIntoString (" "))).toRawUTF8());
        editor.reset();
    }

    // ---- The editor's transport and function-pad routing (22.7, 22.10) ----------------------------------
    // applyTransportRequests / stepFunctionPad are editor code: the processor counts the presses, the
    // editor's tick turns them into a cursor, a latch, a STOP. Deferred as "JASS_Render has no editor"
    // until the off-screen editor (2.5) and the views (2.6) made the state readable from outside. The
    // Rig is the DAW path: the tick skips this routing there (hence the editor's ForTest entry), and
    // PERC's live recording is refused (hence allowPercRecordingForTest for the PERC half below).
    // Story 9.6, Stage A: the STANDALONE instrument on the selftest's own folder. The hosted Rig
    // above is the DAW path - HOLD, PLUCK by Space, the controllers' marks and the transport
    // requests exist standalone only. What the standalone constructor does beyond the hosted one,
    // and what this rig makes of it:
    //   seedFactoryProfiles      runs, into the root's Controllers
    //   convertOldPresets        runs, on the root's presets (the seeded demos are current since
    //                            2026-12-27; the check plants a preset of an older format)
    //   LiveState load           runs; the rig deletes LiveState / Settings / RackLayout first, so
    //                            every rig starts as a first start - unless `restart` asks otherwise
    //   1.5 s LiveState timer    stopped right after construction (Stage B pumps the loop); checks tick by liveStateTimerForTest
    //   Keyboards, marks         read from the root's Settings (empty)
    //   rescanControllers        sees no device (no StandalonePluginHolder in JASS_Render)
    //   controllerPoll (30 Hz)   stopped right after construction; checks poll by seam
    //   callAsync: 2nd LiveState load, onStateReloaded, startControlChannel
    //                            drained right after construction, so it cannot fire in the middle
    //                            of a later check; the root has no control.json, the channel stays off
    //   MIDI out (pad lights, MPK screen)   forbidden process-wide, see main()
    //   destructor               the closing LiveState save, into the root
    struct StandaloneRig
    {
        std::unique_ptr<SynthyProcessor> p;
        juce::AudioBuffer<float> buf { 2, kBlock };
        // Everything queued on the message thread up to now runs; returns when the queue is empty.
        // Not MessageManager's stopDispatchLoop / runDispatchLoop: after one stop JUCE posts no
        // message ever again in this process (MessageBase::post gives up once a quit was posted) and
        // the loop returns at once - Stage A's first drain was the only one that ran (found by
        // Stage B's spike: no timer fired).
        static void drain() { EditorDriver::pump(); }
        explicit StandaloneRig (bool restart = false)
        {
            if (! restart)
                for (const char* name : { "LiveState.jass", "Settings.json", "RackLayout.json" })
                    PresetIO::jassFolder().getChildFile (name).deleteFile();
            // A processor takes its wrapper type from JUCE's "type of the next new plugin" (thread-local,
            // copied in the AudioProcessor constructor) - not from PluginHostType's static, which the
            // hosted Rig sets and which only JUCE's own wrapper code reads. Both are set back at once.
            juce::AudioProcessor::setTypeOfNextNewPlugin (juce::AudioProcessor::wrapperType_Standalone);
            juce::PluginHostType::jucePlugInClientCurrentWrapperType = juce::AudioProcessor::wrapperType_Standalone;
            p = std::make_unique<SynthyProcessor>();
            juce::AudioProcessor::setTypeOfNextNewPlugin (juce::AudioProcessor::wrapperType_Undefined);
            juce::PluginHostType::jucePlugInClientCurrentWrapperType = juce::AudioProcessor::wrapperType_Undefined;
            p->stopControllerPollForTest();
            p->stopLiveStateTimerForTest();
            drain();
            p->setRateAndBufferSizeDetails (kSampleRate, kBlock);
            p->prepareToPlay (kSampleRate, kBlock);
        }
        void block()
        {
            juce::MidiBuffer m;
            buf.clear();
            p->processBlock (buf, m);
        }
    };

    void standaloneRigChecks()
    {
        using namespace Parameters;
        using CP = ControllerProfiles;
        std::cout << "The standalone rig on the selftest's own folder (9.6)" << std::endl;
        auto versionOf = [] (const juce::File& f) { return (int) juce::JSON::parse (f.loadFileAsString()).getProperty ("FormatVersion", 1); };
        auto presetFiles = [] { return PresetIO::presetsFolder().findChildFiles (juce::File::findFiles, false, "*.jass"); };
        const auto backupDir = PresetIO::jassFolder().getChildFile ("PresetsBackup");
        auto backups = [&backupDir] { return backupDir.isDirectory() ? backupDir.findChildFiles (juce::File::findFiles, false).size() : 0; };

        // A standalone start converts what is older than the current format. The shipped demos are all
        // current (a fresh installation converts nothing - checked first), so one old preset is planted.
        int oldSeeded = 0;
        for (const auto& f : presetFiles()) oldSeeded += versionOf (f) < PresetIO::kFormatVersion ? 1 : 0;
        expect (! presetFiles().isEmpty() && oldSeeded == 0, "the seeded demo presets are all in the current format");
        const auto planted = PresetIO::presetsFolder().getChildFile ("Selftest Old Format.jass");
        planted.replaceWithText ("{ \"FormatVersion\": 10, \"Name\": \"Selftest Old Format\" }");
        const int backupsBefore = backups();
        {
            StandaloneRig s;
            int oldAfter = 0;
            for (const auto& f : presetFiles()) oldAfter += versionOf (f) < PresetIO::kFormatVersion ? 1 : 0;
            expect (oldAfter == 0 && versionOf (planted) == PresetIO::kFormatVersion && backups() - backupsBefore == 1
                        && backupDir.getChildFile (planted.getFileName()).existsAsFile(),
                    "a standalone start converts a preset of an older format and keeps a backup of it, in the test root");
            planted.deleteFile();
            expect (! s.p->isHostedByDaw() && s.p->getControlPort() == 0,
                    "the rig is a standalone; no control.json in the root, the control channel stays off");

            // No LiveState: the instrument is the Init patch, whatever the conversion loaded on the way.
            Rig hosted;   // also: the wrapper type is the hosted one again for every later Rig
            const auto& a = s.p->getParameters();
            const auto& b = hosted.p->getParameters();
            int differ = 0;
            for (int i = 0; i < a.size() && i < b.size(); ++i)
                differ += std::abs (a[i]->getValue() - b[i]->getValue()) > 1.0e-6f ? 1 : 0;
            expect (a.size() == b.size() && differ == 0 && ! s.p->isSeqLatched() && hosted.p->isHostedByDaw(),
                    "no LiveState: the standalone starts as the Init patch, no figure latched; a Rig built after it is hosted again");

            // The LiveState timer: a changed state is saved by the next tick, into the root.
            const auto live = PresetIO::liveStateFile();
            // A start leaves the state dirty (the constructor's second, posted load), so the first tick
            // saves - the "1.5 s after the start" write the player's folder knows. From then on: nothing
            // while the state is clean, the file after a change.
            // Seen 2026-12-27 and 12-28, about one run in four: the first tick found a clean state and
            // wrote nothing (bits 101). The reading, not proven: what makes the state dirty arrives by
            // a timer (the APVTS carries parameter values into the state tree every 20..500 ms), and
            // nothing here had let that timer fire. So the loop runs first, as it does in the 1.5 s the
            // standalone's own timer waits.
            const bool noneYet = ! live.existsAsFile();
            EditorDriver::pump (600);
            s.p->liveStateTimerForTest();
            const bool startSaves = live.existsAsFile();
            live.deleteFile();
            s.p->liveStateTimerForTest();
            const bool cleanWritesNothing = ! live.existsAsFile();
            s.p->getAPVTS().state.setProperty ("SelftestTouch", 1, nullptr);   // any change of the state tree marks it dirty
            s.p->liveStateTimerForTest();
            expect (noneYet && startSaves && cleanWritesNothing && live.existsAsFile() && live.isAChildOf (PresetIO::appDataRootForTest()),
                    (juce::String ("the LiveState timer: the first tick after a start saves, then nothing while the state is clean, the file in the test root after a change (")
                         + bits ({ noneYet, startSaves, cleanWritesNothing }) + ")").toRawUTF8());

            // No MIDI output, also with a profile that wants one (the pad lights' port, the MPK's screen).
            std::vector<CP::Profile> shipped;
            for (int i = 0; i < ControllerProfileFiles::namedResourceListSize; ++i)
            {
                int size = 0;
                const char* data = ControllerProfileFiles::getNamedResource (ControllerProfileFiles::namedResourceList[i], size);
                CP::Profile pr;
                if (data != nullptr && CP::parseText (juce::String::fromUTF8 (data, size), "?", nullptr, pr))
                    shipped.push_back (pr);
            }
            const CP::Profile* minilab = nullptr; const CP::Profile* mpk = nullptr;
            for (const auto& pr : shipped) { if (pr.name == "MiniLab 3") minilab = &pr; if (pr.name == "MPK Mini IV") mpk = &pr; }
            if (minilab != nullptr && mpk != nullptr)
            {
                s.p->setDeviceRowForTest (0, minilab, SynthyProcessor::kFollow, "Minilab3 MIDI");
                s.p->setDeviceRowForTest (1, mpk, SynthyProcessor::kFollow, "MPK mini IV DAW Port");
                for (int i = 0; i < 61; ++i) s.p->pollControllersForTest();   // 60 ticks = the retry that opens a missing port
                expect (SynthyProcessor::midiOutForbiddenForTest() && ! s.p->padLedPortOpenForTest() && ! s.p->mpkFeedOpensForTest(),
                        "a standalone rig with the MiniLab 3 and the MPK Mini IV on rows opens no MIDI output, after 61 polls");
            }
            else
                expect (false, "standalone rig: the MiniLab 3 and MPK Mini IV profiles are shipped");
        }

        // The closing save carries the patterns (2026-12-25: the hooks were gone before the last save,
        // a regular quit wrote empty grids), and a restart finds them.
        {
            { StandaloneRig s; s.p->getPatterns().perc.set (2, 5, true); s.p->getPatterns().steps[1].clear(); }
            bool fresh = false;
            { StandaloneRig again (true); fresh = again.p->getPatterns().perc.get (2, 5); }
            bool cleared = true;
            { StandaloneRig clean; cleared = ! clean.p->getPatterns().perc.get (2, 5); }
            expect (fresh && cleared,
                    "quit and restart: the PERC hit set before the quit is back from the root's LiveState; a rig that does not restart starts without it");
        }
    }

    // Story 9.6, Stage B: the standalone instrument with its editor in the headless window
    // (EditorDriver.h) - mouse and keys enter at the window's peer, the machine's key state is the
    // rig's (SynthyEditor::KeyState), dialogs and boxes are answered at the door (Dialogs.h).
    struct EditorRig
    {
        struct Keys { std::set<int> down; bool shift = false; bool foreground = true; };
        StandaloneRig s;
        std::shared_ptr<Keys> keys = std::make_shared<Keys>();
        std::unique_ptr<SynthyEditor> editor;
        std::unique_ptr<EditorDriver::HeadlessWindow> window;
        std::unique_ptr<EditorDriver::Hands> hands;

        explicit EditorRig (std::initializer_list<const char*> show = {}, const ControllerProfiles::Profile* controller = nullptr,
                            const char* port = "Minilab3 MIDI")
        {
            if (controller != nullptr)
                s.p->setDeviceRowForTest (0, controller, SynthyProcessor::kFollow, port);
            buildEditor();
            for (auto* id : show) editor->rackForTest()->setModuleVisible (id, true);
            openWindow();
        }
        void buildEditor()
        {
            editor = std::make_unique<SynthyEditor> (*s.p);
            SynthyEditor::KeyState ks;
            ks.isDown     = [k = keys] (int code) { return k->down.count (code) != 0; };
            ks.foreground = [k = keys] { return k->foreground; };
            ks.shift      = [k = keys] { return k->shift; };
            editor->setKeyStateForTest (std::move (ks));
        }
        void openWindow()
        {
            window = std::make_unique<EditorDriver::HeadlessWindow> (*editor);
            hands  = std::make_unique<EditorDriver::Hands> (*editor);
            EditorDriver::pump();
        }
        // Story 7.8: the window closed and opened again on the same instrument - what an editor
        // reads when it is built (Settings.json) is read anew.
        void rebuildEditor()
        {
            hands.reset(); window.reset(); editor.reset();
            EditorDriver::pump();
            buildEditor();
            openWindow();
        }
        ~EditorRig() { hands.reset(); window.reset(); editor.reset(); EditorDriver::pump(); }

        SynthyProcessor& p()                              { return *s.p; }
        rack::Rack& rack()                                { return *editor->rackForTest(); }
        rack::ModuleFrame* frame (const juce::String& id) { return rack().moduleById (id); }
        void tick (int times = 1)                         { for (int i = 0; i < times; ++i) editor->tickForTest(); }

        juce::Button* button (const juce::String& moduleId, const juce::String& text)
        {
            auto* f = frame (moduleId);
            return f != nullptr ? EditorDriver::buttonByText (*f, text) : nullptr;
        }
        // One of the editor's own buttons (SAVE, LOAD, DELETE, RESET ...) - not a module's.
        juce::Button* ownButton (const juce::String& text)
        {
            for (auto* c : editor->getChildren())
                if (auto* b = dynamic_cast<juce::Button*> (c); b != nullptr && b->isShowing() && b->getButtonText() == text)
                    return b;
            return nullptr;
        }
        rack::ModuleFrame::ControlForTest control (const juce::String& moduleId, const juce::String& caption)
        {
            if (auto* f = frame (moduleId))
                for (const auto& c : f->controlsForTest())
                    if (c.caption == caption && c.widget != nullptr && c.widget->isShowing())
                        return c;
            return {};
        }
        // The slider of a cell that is showing now (a step cell holds two: pitch and the GATE row's).
        juce::Slider* slider (const juce::String& moduleId, const juce::String& caption)
        {
            const auto c = control (moduleId, caption);
            return dynamic_cast<juce::Slider*> (c.widget);
        }
        // Story 7.7: what the rack's clip cuts off cannot be clicked - "showing" is not "in sight".
        bool inSight (juce::Component& c, juce::Point<int> local)
        {
            auto* clip = editor->rackScrollerForTest();
            if (clip == nullptr || ! clip->isParentOf (&c)) return true;
            return clip->clip().contains (clip->getLocalPoint (&c, local));
        }
        bool inSight (juce::Component& c) { return inSight (c, c.getLocalBounds().getCentre()); }
        bool click (juce::Component* c, juce::ModifierKeys mods = {})
        {
            if (c == nullptr || ! c->isShowing() || ! inSight (*c)) return false;
            hands->click (*c, mods);
            return true;
        }
        bool click (const juce::String& moduleId, const juce::String& buttonText, juce::ModifierKeys mods = {}) { return click (button (moduleId, buttonText), mods); }

        // A key goes down as on a machine: its state, the window's "a key changed", the key press.
        bool keyDown (int code, juce::juce_wchar text = 0, juce::ModifierKeys mods = {})
        {
            keys->down.insert (code);
            keys->shift = mods.isShiftDown();
            if (auto* peer = hands->peer()) peer->handleKeyUpOrDown (true);
            return hands->key (juce::KeyPress (code, mods, text));
        }
        bool keyRepeat (int code, juce::juce_wchar text = 0, juce::ModifierKeys mods = {}) { return hands->key (juce::KeyPress (code, mods, text)); }
        void keyUp (int code)
        {
            keys->down.erase (code);
            keys->shift = false;
            if (auto* peer = hands->peer()) peer->handleKeyUpOrDown (false);
        }
        bool tap (int code, juce::juce_wchar text = 0, juce::ModifierKeys mods = {}) { const bool used = keyDown (code, text, mods); keyUp (code); return used; }
        // A key that fires no key press of its own (the F-keys are read from the key state).
        void hold (int code)    { keys->down.insert (code); if (auto* peer = hands->peer()) peer->handleKeyUpOrDown (true); }

        int notesHeld()
        {
            int n = 0;
            for (int note = 0; note < 128; ++note) n += s.p->getKeyboardState().isNoteOnForChannels (0xffff, note) ? 1 : 0;
            return n;
        }
    };

    // The door's answers in a check: every request is recorded; `answer` is the next file dialog's
    // pick (none = cancelled), `boxAnswer` the answer to an OK / Cancel box.
    struct DoorRecorder
    {
        Dialogs::TestHook hook;
        Dialogs::TestHook* previous = nullptr;
        std::vector<Dialogs::FileRequest> files;
        std::vector<Dialogs::BoxRequest>  boxes;
        juce::File answer;
        bool boxAnswer = false;
        DoorRecorder()
        {
            hook.file = [this] (const Dialogs::FileRequest& r) { files.push_back (r); const auto a = answer; answer = juce::File(); return a; };
            hook.box  = [this] (const Dialogs::BoxRequest& r)  { boxes.push_back (r); return boxAnswer; };
            previous = Dialogs::hookForTest();
            Dialogs::hookForTest() = &hook;
        }
        ~DoorRecorder() { Dialogs::hookForTest() = previous; }
        juce::String lastKey() const       { return files.empty() ? juce::String() : files.back().key; }
        juce::File   lastStart() const     { return files.empty() ? juce::File() : files.back().start; }
        int          lastFlags() const     { return files.empty() ? 0 : files.back().flags; }
        juce::String lastReason() const    { return boxes.empty() ? juce::String() : boxes.back().reason; }
        juce::String reasons() const       { juce::StringArray r; for (const auto& b : boxes) r.add (b.reason); return r.joinIntoString (","); }
    };
    // What the whole selftest answers when no check stands in the door: nothing opens, the request is counted.
    struct DoorGuard
    {
        Dialogs::TestHook hook;
        juce::StringArray asked;
        DoorGuard()
        {
            hook.file = [this] (const Dialogs::FileRequest& r) { asked.add ("file " + r.key); return juce::File(); };
            hook.box  = [this] (const Dialogs::BoxRequest& r)  { asked.add ("box " + r.reason); return false; };
            Dialogs::hookForTest() = &hook;
        }
        ~DoorGuard() { Dialogs::hookForTest() = nullptr; }
    };

    ControllerProfiles::Profile shippedProfile (const juce::String& name)
    {
        using CP = ControllerProfiles;
        for (int i = 0; i < ControllerProfileFiles::namedResourceListSize; ++i)
        {
            int size = 0;
            const char* data = ControllerProfileFiles::getNamedResource (ControllerProfileFiles::namedResourceList[i], size);
            CP::Profile pr;
            if (data != nullptr && CP::parseText (juce::String::fromUTF8 (data, size), "?", nullptr, pr) && pr.name == name)
                return pr;
        }
        return {};
    }

    // A second of a 220 Hz sine as a 16-bit mono WAV - a sample a SAMPLER or WAVETABLE dialog can pick.
    void writeTestWav (const juce::File& f)
    {
        const int rate = 44100, n = rate / 4;
        juce::MemoryOutputStream o;
        auto u32 = [&o] (juce::uint32 v) { o.writeInt ((int) v); };
        auto u16 = [&o] (int v) { o.writeShort ((short) v); };
        o.write ("RIFF", 4); u32 ((juce::uint32) (36 + n * 2)); o.write ("WAVE", 4);
        o.write ("fmt ", 4); u32 (16); u16 (1); u16 (1); u32 ((juce::uint32) rate); u32 ((juce::uint32) rate * 2); u16 (2); u16 (16);
        o.write ("data", 4); u32 ((juce::uint32) (n * 2));
        for (int i = 0; i < n; ++i)
            u16 (juce::roundToInt (12000.0 * std::sin (juce::MathConstants<double>::twoPi * 220.0 * i / rate)));
        f.getParentDirectory().createDirectory();
        f.replaceWithData (o.getData(), o.getDataSize());
    }

    // Keys (2.5 / 2.6 AC 7): 1 / 2, the F-keys, the computer keys' notes, Space, Enter.
    void editorKeyChecks()
    {
        using namespace Parameters;
        std::cout << "The editor's keys, pressed in a window that is none (9.6)" << std::endl;
        {
            EditorRig e;
            auto focus = [&] { return e.p().getLayerFocus(); };
            const bool startsA = focus() == 0;
            const bool used = e.keyDown ('2', '2');
            const bool adds = focus() == 2;                       // an unlit layer is added: A+B
            e.keyRepeat ('2', '2'); e.keyRepeat ('2', '2');       // held: the auto-repeat is no second press
            const bool held = focus() == 2;
            e.keyUp ('2');
            e.keyDown ('2', '2'); e.keyUp ('2');                  // 2, 2 quickly: B alone
            const bool keepsB = focus() == 1;
            juce::Thread::sleep (juce::MouseEvent::getDoubleClickTimeout() + 60);
            e.tap ('1', '1');
            const bool addsA = focus() == 2;
            e.tap ('1', '1');
            expect (startsA && used && adds && held && keepsB && addsA && focus() == 0,
                    (juce::String ("keys 1 / 2 are LAYERS' A and B: 2 adds B, held it repeats nothing, 2 2 keeps B, 1 adds A, 1 1 keeps A")
                         + " (" + bits ({ startsA, used, adds, held, keepsB, addsA }) + ")").toRawUTF8());

            // Key 3 is KEYBOARD's SPLIT button.
            juce::Thread::sleep (juce::MouseEvent::getDoubleClickTimeout() + 60);
            auto mode = [&] { return juce::roundToInt (e.p().getAPVTS().getRawParameterValue (ID::layerMode)->load()); };
            const int modeBefore = mode();
            e.tap ('3', '3');
            const int modeAfter = mode();
            juce::Thread::sleep (juce::MouseEvent::getDoubleClickTimeout() + 60);   // a quick 3, 3 would be LEARN
            e.tap ('3', '3');
            expect (modeBefore == 0 && modeAfter == 2 && mode() == 0, "key 3 is KEYBOARD's SPLIT button: on, and off again");
        }
        {
            // The F-keys are read from the machine's key state: by the window's key event and, when
            // another window has the keys, by the tick - only while JASS is the foreground program.
            EditorRig e;
            DoorRecorder door;
            // A new installation has the demos on the keys. F3's preset is loaded by a press; two quick
            // presses ask for another one.
            const auto own = PresetIO::presetsFolder().getChildFile ("Selftest Slot.jass");
            PresetIO::presetsFolder().getChildFile ("Kopfkino.jass").copyFileTo (own);
            const int f3 = juce::KeyPress::F1Key + 2;
            e.hold (f3);
            const auto demo = e.p().getCurrentPresetName();
            const bool pressLoads = demo.isNotEmpty() && demo != "Init" && door.files.empty();
            e.p().resetToDefault(); e.p().setCurrentPresetName ("Init");
            e.tick(); e.tick();                                    // held: one load, not one per tick
            const bool heldOnce = e.p().getCurrentPresetName() == "Init";
            e.keyUp (f3);
            juce::Thread::sleep (520);                             // past the double-press window
            door.answer = own;
            e.hold (f3); e.keyUp (f3); e.hold (f3); e.keyUp (f3);  // two presses within half a second: assign
            const bool asks = door.lastKey() == "preset.assign" && door.lastStart() == PresetIO::presetsFolder() && door.boxes.empty();
            e.hold (f3); e.keyUp (f3);                             // the next press loads the new one
            const bool loads = e.p().getCurrentPresetName() == "Selftest Slot";
            e.p().resetToDefault(); e.p().setCurrentPresetName ("Init");
            juce::Thread::sleep (520);
            e.keys->foreground = false;                            // another program is in front: F3 belongs to it
            e.keys->down.insert (f3); e.tick();
            const bool notInBackground = e.p().getCurrentPresetName() == "Init";
            e.keys->down.erase (f3); e.tick();
            e.keys->foreground = true;
            e.keys->down.insert (f3); e.tick();                    // no key event (a call-out has the keys): the tick sees it
            const bool tickSees = e.p().getCurrentPresetName() == "Selftest Slot";
            e.keys->down.erase (f3); e.tick();
            expect (pressLoads && heldOnce && asks && loads && notInBackground && tickSees,
                    (juce::String ("F-keys: a press loads the key's preset, once while held; two quick presses ask which preset (door: preset.assign, the Presets folder) and the next press loads that; not from the background; the tick sees a press no key event told of")
                         + " (" + bits ({ pressLoads, heldOnce, asks, loads, notInBackground, tickSees }) + ")").toRawUTF8());
            const auto kopfkino = PresetIO::presetsFolder().getChildFile ("Kopfkino.jass");
            // A preset picked from another folder is refused with a box, the slot stays as it was.
            juce::Thread::sleep (520);
            const auto elsewhere = PresetIO::jassFolder().getChildFile ("Elsewhere").getChildFile ("Kopfkino.jass");
            elsewhere.getParentDirectory().createDirectory();
            kopfkino.copyFileTo (elsewhere);
            const int f4 = juce::KeyPress::F1Key + 3;
            door.answer = elsewhere;
            e.hold (f4); e.keyUp (f4); e.hold (f4); e.keyUp (f4);
            expect (door.lastReason() == "preset.assign.outside-folder", "F-key assign: a preset from outside the Presets folder gets its box");
        }
        {
            // The computer keys play; Up / Down move the octave; a held key follows.
            EditorRig e;
            const bool silent = e.notesHeld() == 0;
            e.keyDown ('a', 'a');
            int first = -1; for (int n = 0; n < 128; ++n) if (e.p().getKeyboardState().isNoteOnForChannels (0xffff, n)) first = n;
            e.keyDown (juce::KeyPress::upKey); e.keyUp (juce::KeyPress::upKey);
            int moved = -1; for (int n = 0; n < 128; ++n) if (e.p().getKeyboardState().isNoteOnForChannels (0xffff, n)) moved = n;
            const int heldNow = e.notesHeld();
            e.keyUp ('a');
            const bool released = e.notesHeld() == 0;
            e.tap (juce::KeyPress::downKey);
            // A key released while another program was in front: no event - the tick's sweep ends the note.
            e.keyDown ('s', 's');
            const bool sSounds = e.notesHeld() == 1;
            e.keys->down.erase ('s');
            e.tick();
            expect (silent && first >= 0 && first % 12 == 0 && moved == first + 12 && heldNow == 1 && released && sSounds && e.notesHeld() == 0,
                    (juce::String ("computer keys: A plays a C, Up moves the held note an octave, release ends it, and the tick ends a note whose release no event told of")
                         + " (first " + juce::String (first) + ", moved " + juce::String (moved) + ")").toRawUTF8());
        }
        {
            // Space and Enter (2.5 AC 7): PLUCK by Space and by mouse, HOLD by Enter, both gone with KEYBOARD.
            EditorRig e ({ "stringkarplus" });
            setParam (e.p(), ID::karplusOn, 1.0f);
            EditorDriver::pump();
            const bool before = e.p().pluckRequestedForTest();
            const bool used = e.tap (juce::KeyPress::spaceKey, ' ');
            EditorDriver::pump (60);                               // the button's press is posted
            const bool bySpace = e.p().pluckRequestedForTest();
            e.s.block();                                           // a block takes the request
            const bool taken = ! e.p().pluckRequestedForTest();
            const bool clicked = e.click ("stringkarplus", "PLUCK");
            expect (! before && used && bySpace && taken && clicked && e.p().pluckRequestedForTest() && e.p().isHoldOn(),
                    "Space presses PLUCK, and so does a click on the button; with STRING on and no key held the pluck switches HOLD on (22.14)");
        }
        {
            EditorRig e;
            const bool enterUsed = e.tap (juce::KeyPress::returnKey);
            const bool holdOn = e.p().isHoldOn();
            e.keyDown (juce::KeyPress::returnKey); e.keyRepeat (juce::KeyPress::returnKey); e.keyRepeat (juce::KeyPress::returnKey);
            const bool heldEnterOnce = ! e.p().isHoldOn();         // a held Enter toggles once, its repeat nothing
            e.keyUp (juce::KeyPress::returnKey);
            e.tap (juce::KeyPress::returnKey);
            const bool onAgain = e.p().isHoldOn();
            e.rack().setModuleVisible ("keyboard", false);         // the player hides KEYBOARD in MODULES
            EditorDriver::pump();
            e.tick();
            const bool endsWithKeyboard = ! e.p().isHoldOn();
            const bool enterTaken = e.tap (juce::KeyPress::returnKey);
            e.tick();
            expect (enterUsed && holdOn && heldEnterOnce && onAgain && endsWithKeyboard && ! e.p().isHoldOn() && e.notesHeld() == 0,
                    (juce::String ("Enter is HOLD: on, off (a held Enter once), on - hiding KEYBOARD ends it, and Enter with KEYBOARD hidden switches nothing on")
                         + " (" + bits ({ enterUsed, holdOn, heldEnterOnce, onAgain, endsWithKeyboard, enterTaken }) + ")").toRawUTF8());
        }
    }

    // Clicks (2.5 / 2.6 AC 7): the controller's mark, STEP SEQ's steps and keys, PERC's ring and header.
    void editorClickChecks()
    {
        using namespace Parameters;
        std::cout << "Clicks on the rack, through JUCE's own mouse path (9.6)" << std::endl;
        const auto minilab = shippedProfile ("MiniLab 3");
        if (minilab.name.isEmpty()) { expect (false, "editor clicks: the MiniLab 3 profile is shipped"); return; }
        {
            // A press on a module marks it for the controller; its title bar unmarks it; LAYERS' A / B and
            // the module's reset are told apart from that.
            EditorRig e ({}, &minilab);
            auto mark = [&] { return e.p().markedModuleSettingForTest (0); };
            auto* osc = e.frame ("osc1");
            const bool hasOsc = osc != nullptr && osc->isShowing();
            if (hasOsc) e.hands->click (osc->titleForTest());
            const auto byTitle = mark();
            if (hasOsc) e.hands->click (osc->titleForTest());
            const auto unmarked = mark();
            auto* filterKnob = e.control ("osc2", "FREQ").widget;
            const bool filterShown = e.click (filterKnob);
            const auto byControl = mark();
            e.click (filterKnob);
            const auto keptByControl = mark();
            expect (hasOsc && byTitle.startsWith ("osc1|A") && ! unmarked.startsWith ("osc1") && filterShown && byControl.startsWith ("osc2|A") && keptByControl == byControl,
                    (juce::String ("a press on a title bar marks the module and a second one unmarks it; a press on a control marks and keeps it")
                         + " ('" + byTitle + "', '" + unmarked + "', '" + byControl + "')").toRawUTF8());

            const bool aClicked = e.click ("layers", "B");
            const auto afterB = mark();
            e.click ("layers", "A");
            e.tick();
            const bool levelClicked = e.click (e.control ("layers", "A LVL").widget);
            expect (aClicked && afterB == byControl && mark() != afterB && levelClicked && mark().startsWith ("layers|"),
                    (juce::String ("a click on LAYERS' A / B marks no module; a click on one of LAYERS' knobs marks LAYERS")
                         + " ('" + afterB + "', '" + mark() + "')").toRawUTF8());
        }
        {
            // STEP SEQ A: a click on a step arms the ring there and sounds it; the keys write.
            EditorRig e ({ "stepseq" });
            setParam (e.p(), ID::seqOn, 1.0f);
            EditorDriver::pump (80);
            auto& view = e.editor->stepSeqViewForTest();
            auto& fig = e.p().getPatterns().steps[0];
            fig.clear();
            fig.setOn (4, true);
            const bool noRing = view.cursor() < 0;
            const bool clicked = e.click (e.slider ("stepseq", "3"));
            const bool ringAndSound = view.cursor() == 2 && view.cursorLane() == 0 && e.notesHeld() == 1;
            e.tick (26);                                           // a click's preview ends by itself (~0.8 s of ticks)
            const bool previewEnds = e.notesHeld() == 0;
            expect (noRing && clicked && ringAndSound && previewEnds,
                    (juce::String ("STEP SEQ: a click on step 3 sets the ring there and sounds the step, the preview ends by itself")
                         + " (ring " + juce::String (view.cursor()) + ")").toRawUTF8());

            const bool e1 = e.tap (juce::KeyPress::returnKey);                                    // step 3 plays
            const bool plain = fig.on (2) && ! fig.accent (2) && view.cursor() == 3;
            e.tap (juce::KeyPress::returnKey, 0, juce::ModifierKeys::shiftModifier);             // step 4, accented
            const bool accented = fig.on (3) && fig.accent (3) && view.cursor() == 4;
            const bool hadFive = fig.on (4);
            e.tap (juce::KeyPress::spaceKey, ' ');                                               // step 5 a rest
            const bool rest = hadFive && ! fig.on (4) && view.cursor() == 5;
            e.tap (juce::KeyPress::leftKey);
            const bool left = view.cursor() == 4;
            e.tap (juce::KeyPress::rightKey);
            const bool right = view.cursor() == 5;
            e.tap (juce::KeyPress::backspaceKey);
            const bool back = view.cursor() == 4;
            e.tick (40);
            const bool holdStaysOff = ! e.p().isHoldOn();          // Enter wrote, it did not reach HOLD
            e.tap (juce::KeyPress::escapeKey);
            const bool ended = view.cursor() < 0;
            e.tap (juce::KeyPress::returnKey);
            const bool enterIsHoldAgain = e.p().isHoldOn();
            e.tap (juce::KeyPress::returnKey);
            expect (e1 && plain && accented && rest && left && right && back && holdStaysOff && ended && enterIsHoldAgain,
                    (juce::String ("STEP SEQ's writing keys reach it through the editor: Enter, Shift+Enter, Space, Left, Right, Backspace, Esc - and Enter is HOLD again afterwards")
                         + " (" + bits ({ e1, plain, accented, rest, left, right, back, holdStaysOff, ended, enterIsHoldAgain }) + ")").toRawUTF8());

            // The pager, FOLLOW, the GATE row with its preview, the reset, the note names.
            const bool next = e.click ("stepseq", ">");
            const bool pageTwo = view.shownPage (0) == 1 && ! view.follow (0);
            EditorDriver::pump (120);                              // the header follows the page on the frame's own tick
            e.click ("stepseq", "<");
            const bool pageOne = view.shownPage (0) == 0;
            EditorDriver::pump (120);
            e.click ("stepseq", "FOLLOW");
            const bool follows = view.follow (0);
            EditorDriver::pump (120);                              // the frame rebuilds its page on its own tick
            auto* pitch = e.slider ("stepseq", "1");
            const auto nameBefore = pitch != nullptr ? pitch->getTextFromValue (pitch->getValue()) : juce::String();
            e.tap (juce::KeyPress::upKey);
            const auto nameAfter = pitch != nullptr ? pitch->getTextFromValue (pitch->getValue()) : juce::String();
            e.tap (juce::KeyPress::downKey);
            const bool gateClicked = e.click ("stepseq", "GATE");
            EditorDriver::pump (120);
            auto* seq = e.frame ("stepseq");
            const bool gateRow = seq != nullptr && seq->altRowActiveForTest();
            // The GATE row's slider sits in the pitch slider's place (the cell keeps the pitch one as its widget).
            juce::Slider* gate = nullptr;
            if (seq != nullptr && pitch != nullptr)
            {
                std::vector<juce::Component*> all; EditorDriver::collect (*seq, all);
                for (auto* c : all)
                    if (auto* sl = dynamic_cast<juce::Slider*> (c); sl != nullptr && sl != pitch && sl->isShowing() && sl->getBounds() == pitch->getBounds() && sl->getParentComponent() == pitch->getParentComponent())
                        gate = sl;
            }
            e.tick (40);
            const int heldBefore = e.notesHeld();
            const bool gatePreview = gate != nullptr && gate != pitch && e.click (gate) && e.notesHeld() == heldBefore + 1;
            e.tick (40);
            e.click ("stepseq", "GATE");
            EditorDriver::pump (120);
            e.tap (juce::KeyPress::escapeKey);
            const bool noRingNow = view.cursor() < 0;
            if (seq != nullptr) e.hands->click (seq->resetButtonForTest());
            const bool plainResetArmsNothing = view.cursor() < 0;  // back to the preset: no ring (7.6 - the extra is the factory reset's)
            if (seq != nullptr) e.hands->click (seq->resetButtonForTest(), juce::ModifierKeys (juce::ModifierKeys::shiftModifier));
            expect (next && pageTwo && pageOne && follows && nameBefore.isNotEmpty() && nameAfter != nameBefore && gateClicked && gateRow && gatePreview
                        && noRingNow && plainResetArmsNothing && view.cursor() == 0,
                    (juce::String ("STEP SEQ: > and < turn the page and pause FOLLOW, FOLLOW follows again, the note names follow the octave, the GATE row shows and previews, Shift + reset sets the ring on step 1 (a plain reset none)")
                         + " (" + bits ({ next, pageTwo, pageOne, follows }) + " '" + nameBefore + "'->'" + nameAfter + "' "
                         + bits ({ gateClicked, gateRow, gatePreview, noRingNow }) + " ring " + juce::String (view.cursor()) + ")").toRawUTF8());
        }
        {
            // STEP SEQ B: the same click in view B arms B's lane.
            EditorRig e;
            e.tap ('2', '2'); e.tap ('2', '2');                    // B alone
            e.tick();
            e.rack().setModuleVisible ("stepseq", true);
            setParam (e.p(), juce::String (Modules::kLayerBPrefix) + ID::seqOn, 1.0f);
            EditorDriver::pump (120);
            auto& view = e.editor->stepSeqViewForTest();
            const juce::String bId = juce::String (Modules::kLayerBPrefix) + "stepseq";
            const bool clicked = e.click (e.slider (bId, "2"));
            const bool ringOnB = view.cursor() == 1 && view.cursorLane() == 1;
            e.tap (juce::KeyPress::returnKey);
            expect (e.p().getLayerFocus() == 1 && clicked && ringOnB && e.p().getPatterns().steps[1].on (1) && ! e.p().getPatterns().steps[0].on (1),
                    (juce::String ("STEP SEQ B: in view B a click on step 2 sets B's ring and Enter writes B's figure, not A's")
                         + " (focus " + juce::String (e.p().getLayerFocus()) + ", clicked " + juce::String ((int) clicked) + ", ring " + juce::String (view.cursor()) + " lane " + juce::String (view.cursorLane()) + ")").toRawUTF8());
        }
        {
            // PERC: Shift + click sets the ring, the keys write, the header's buttons, LANE.
            EditorRig e ({ "perc" });
            setParam (e.p(), ID::percOn, 1.0f);
            EditorDriver::pump (80);
            auto& view = e.editor->percViewForTest();
            auto& pat = e.p().getPatterns().perc;
            pat.clear();
            auto* perc = e.frame ("perc");
            PercGrid* grid = nullptr;
            if (perc != nullptr) { std::vector<juce::Component*> all; EditorDriver::collect (*perc, all); for (auto* c : all) if (auto* g = dynamic_cast<PercGrid*> (c)) grid = g; }
            if (grid == nullptr || ! grid->isShowing()) { expect (false, "PERC: the grid is on screen"); return; }
            auto cell = [&] (int row, int step, juce::ModifierKeys mods = {}) { e.hands->click (*grid, grid->cellCentreForTest (row, step), mods); };

            cell (0, 1);                                           // a plain click toggles the hit
            const bool plainSets = pat.get (0, 1) && view.ring() < 0;
            cell (1, 2, juce::ModifierKeys::shiftModifier);        // Shift + click: the ring, on lane 2
            const bool ring = view.ring() == 2 && view.ringLane() == 1 && ! pat.get (1, 2);
            e.tap (juce::KeyPress::returnKey);
            const bool hit = pat.get (1, 2) && pat.velocity (1, 2) == 127 && view.ring() == 3;
            e.tap (juce::KeyPress::returnKey, 0, juce::ModifierKeys::shiftModifier);
            const bool soft = pat.velocity (1, 3) == 64 && view.ring() == 4;
            e.tap (juce::KeyPress::leftKey);
            const bool left = view.ring() == 3;
            e.tap (juce::KeyPress::spaceKey, ' ');
            const bool rest = ! pat.get (1, 3) && view.ring() == 4;
            e.tap (juce::KeyPress::downKey);
            const bool laneDown = view.ringLane() == 2;
            e.tap (juce::KeyPress::upKey);
            const bool laneUp = view.ringLane() == 1;
            e.tap (juce::KeyPress::backspaceKey);
            const bool back = view.ring() == 3;
            e.tap (juce::KeyPress::escapeKey);
            expect (plainSets && ring && hit && soft && left && rest && laneDown && laneUp && back && view.ring() < 0,
                    (juce::String ("PERC: a click sets a hit, Shift + click the ring; Enter, Shift+Enter, Left, Space, Down, Up, Backspace and Esc reach the ring through the editor")
                         + " (" + bits ({ plainSets, ring, hit, soft, left, rest, laneDown, laneUp, back }) + ")").toRawUTF8());

            const bool stop = e.click ("perc", "STOP") && e.p().isPercHeld();
            e.click ("perc", "STOP");
            const bool released = ! e.p().isPercHeld();
            const bool rec = e.click ("perc", "REC") && e.p().isPercRecording();
            e.click ("perc", "REC");
            const bool recOff = ! e.p().isPercRecording();
            pat.clear(); pat.set (0, 0, true); pat.set (2, 0, true);
            e.click ("perc", "COPY");
            cell (0, 0);                                           // the source column
            cell (0, 5);                                           // a target
            e.click ("perc", "COPY");
            const bool copied = pat.get (0, 5) && pat.get (2, 5);
            const float lenBefore = e.p().getAPVTS().getRawParameterValue (ID::percLength)->load();
            e.click ("perc", "x2");
            const float lenAfter = e.p().getAPVTS().getRawParameterValue (ID::percLength)->load();
            expect (stop && released && rec && recOff && copied && juce::approximatelyEqual (lenAfter, 2.0f * lenBefore) && pat.get (0, (int) lenBefore),
                    (juce::String ("PERC's header: STOP holds and releases, REC records and ends, COPY copies a column, x2 doubles the pattern")
                         + " (" + bits ({ stop, released, rec, recOff, copied }) + " LEN " + juce::String (lenBefore) + "->" + juce::String (lenAfter) + ")").toRawUTF8());

            // LANE re-points NOTE, AMP and PAN at the chosen lane.
            auto raw = [&] (const juce::String& id) { return e.p().getAPVTS().getRawParameterValue (id)->load(); };
            setParam (e.p(), ID::percLane, 3.0f);
            EditorDriver::pump (150);                              // the frame polls the lane on its own tick
            auto* amp = e.slider ("perc", "AMP");
            const float amp1 = raw ("percLevel1"), amp3 = raw ("percLevel3");
            if (amp != nullptr) amp->setValue (amp->getMinimum() + 0.25 * (amp->getMaximum() - amp->getMinimum()), juce::sendNotificationSync);
            EditorDriver::pump (20);
            expect (amp != nullptr && juce::approximatelyEqual (raw ("percLevel1"), amp1) && ! juce::approximatelyEqual (raw ("percLevel3"), amp3),
                    "PERC: with LANE on 3 the AMP knob moves lane 3's level, not lane 1's");
        }
        {
            // The scope goes blank when its module is switched off (the display's state, not the picture);
            // the MODULES panel's reset brings a hidden LAYERS back (the rack's function - the panel is a window).
            EditorRig e;
            auto* scopeFrame = e.frame ("oscilloscope");
            WaveformDisplay* scope = nullptr;
            if (scopeFrame != nullptr) { std::vector<juce::Component*> all; EditorDriver::collect (*scopeFrame, all); for (auto* c : all) if (auto* w = dynamic_cast<WaveformDisplay*> (c)) scope = w; }
            const bool drawsOn = scope != nullptr && scope->drawsTraceForTest();
            const bool switched = scopeFrame != nullptr && e.click (scopeFrame->enableButtonForTest());
            const bool off = e.p().getAPVTS().getRawParameterValue (ID::scopeOn)->load() < 0.5f;
            const bool blank = scope != nullptr && ! scope->drawsTraceForTest();
            if (scopeFrame != nullptr) e.click (scopeFrame->enableButtonForTest());
            expect (drawsOn && switched && off && blank && scope->drawsTraceForTest(),
                    "OSCILLOSCOPE: a click on its switch turns it off, the display takes and draws no trace while off, and again when on");

            e.rack().setModuleVisible ("layers", false);
            EditorDriver::pump();
            auto* layers = e.frame ("layers");
            const bool hidden = layers != nullptr && ! layers->isVisible();
            e.rack().resetLayout();
            EditorDriver::pump();
            layers = e.frame ("layers");
            expect (hidden && layers != nullptr && layers->isVisible(), "the rack's layout reset (MODULES' RESET) brings a hidden LAYERS back");
        }
    }

    // The one door (2.5 / 2.6 AC 7, the dialog work of 2026-12-27): every file button's folder, the
    // way back to the default, a file's way to its effect, a bad file's box.
    void editorDialogChecks()
    {
        using namespace Parameters;
        std::cout << "File dialogs and boxes, answered at the one door (9.6)" << std::endl;
        const auto elsewhere = PresetIO::jassFolder().getChildFile ("Elsewhere");
        elsewhere.createDirectory();
        const int openFiles = juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles;
        {
            EditorRig e ({ "sampler", "wavetable" });
            DoorRecorder door;
            const auto wav = elsewhere.getChildFile ("Selftest Tone.wav");
            writeTestWav (wav);
            const auto shift = juce::ModifierKeys (juce::ModifierKeys::shiftModifier);

            // SAMPLER's LOAD: the first folder, the pick's way to a set, the folder afterwards.
            const float setBefore = e.p().getAPVTS().getRawParameterValue (ID::samplerSet)->load();
            door.answer = wav;
            const bool clicked = e.click ("sampler", "LOAD");
            const bool first = door.lastKey() == "sampler" && door.lastStart() == PresetIO::samplesFolder() && door.lastFlags() == openFiles;
            const bool loaded = door.boxes.empty() && ! juce::approximatelyEqual (e.p().getAPVTS().getRawParameterValue (ID::samplerSet)->load(), setBefore);
            e.click ("sampler", "LOAD");                           // cancelled
            const bool remembered = door.lastStart() == elsewhere;
            e.click ("sampler", "LOAD", shift);                    // Shift + click: the default, once
            const bool shiftDefault = door.lastStart() == PresetIO::samplesFolder();
            e.click ("sampler", "LOAD");
            const bool notForgotten = door.lastStart() == elsewhere;
            e.click ("sampler", "FOLDER");                         // the same memory, a folder dialog
            const bool folderDialog = door.lastKey() == "sampler" && door.lastStart() == elsewhere
                                   && (door.lastFlags() & juce::FileBrowserComponent::canSelectDirectories) != 0;
            expect (clicked && first && loaded && remembered && shiftDefault && notForgotten && folderDialog,
                    (juce::String ("SAMPLER LOAD opens in Samples, the picked file becomes the set, the next dialog opens where it picked, Shift + click opens the default once without forgetting, FOLDER shares the memory")
                         + " (" + bits ({ clicked, first, loaded, remembered, shiftDefault, notForgotten, folderDialog }) + ")").toRawUTF8());

            // The instrument's RESET leaves the folders alone; Shift + the module's reset forgets them.
            e.click (e.ownButton ("RESET"));
            e.click ("sampler", "LOAD");
            const bool resetKeeps = door.lastStart() == elsewhere;
            auto* sampler = e.frame ("sampler");
            if (sampler != nullptr) e.hands->click (sampler->resetButtonForTest());
            e.click ("sampler", "LOAD");
            const bool plainResetKeeps = door.lastStart() == elsewhere;
            if (sampler != nullptr) e.hands->click (sampler->resetButtonForTest(), shift);
            e.click ("sampler", "LOAD");
            expect (resetKeeps && plainResetKeeps && door.lastStart() == PresetIO::samplesFolder(),
                    (juce::String ("the instrument's RESET and a module's plain reset leave the dialog folders alone; Shift + the module's reset forgets them")
                         + " (" + bits ({ resetKeeps, plainResetKeeps }) + ")").toRawUTF8());

            // A file that is no sample: SAMPLER says so.
            const auto bad = elsewhere.getChildFile ("Not A Sample.wav");
            bad.replaceWithText ("this is not audio");
            door.boxes.clear();
            door.answer = bad;
            e.click ("sampler", "LOAD");
            expect (door.lastReason() == "sampler.import.failed", (juce::String ("SAMPLER LOAD with a file that is no sample gets its box (") + door.reasons() + ")").toRawUTF8());

            // WAVETABLE's LOAD WAV has a memory of its own.
            door.answer = wav;
            const bool wtClicked = e.click ("wavetable", "LOAD WAV");
            const bool wtFirst = door.lastKey() == "wavetable" && door.lastStart() == PresetIO::wavetablesFolder();
            e.click ("wavetable", "LOAD WAV");
            expect (wtClicked && wtFirst && door.lastStart() == elsewhere,
                    (juce::String ("WAVETABLE LOAD WAV opens in Wavetables the first time and where it picked afterwards (key '") + door.lastKey() + "')").toRawUTF8());
        }
        {
            // STEP SEQ and PERC: SAVE MIDI writes the file, LOAD MIDI brings it back; each has its own folder.
            EditorRig e ({ "stepseq", "perc" });
            DoorRecorder door;
            setParam (e.p(), ID::seqOn, 1.0f); setParam (e.p(), ID::percOn, 1.0f);
            EditorDriver::pump (80);
            auto& fig = e.p().getPatterns().steps[0];
            auto& pat = e.p().getPatterns().perc;
            setParam (e.p(), ID::seqSync, 5.0f);                   // 1/16: the grid a MIDI file comes back on (an 1/8 step returns as two tied 16ths)
            fig.clear(); fig.setOn (0, true); fig.setPitch (0, 0); fig.setOn (2, true); fig.setPitch (2, 7);
            const auto seqFile = elsewhere.getChildFile ("Selftest Figure.mid");
            seqFile.deleteFile();
            door.answer = seqFile;
            const bool saveClicked = e.click ("stepseq", "SAVE MIDI");
            const bool saveAsk = door.lastKey() == PresetIO::kStepSeqMidiChooserKey && door.lastStart() == PresetIO::midiFolder()
                              && (door.lastFlags() & juce::FileBrowserComponent::saveMode) != 0;
            const bool written = seqFile.existsAsFile() && door.boxes.empty();
            fig.clear();
            door.answer = seqFile;
            e.click ("stepseq", "LOAD MIDI");
            const bool loadAsk = door.lastStart() == elsewhere && (door.lastFlags() & juce::FileBrowserComponent::saveMode) == 0;
            const bool back = fig.on (0) && fig.on (2) && fig.pitch (2) - fig.pitch (0) == 7 && door.boxes.empty();
            e.p().stopSeqLatch();
            expect (saveClicked && saveAsk && written && loadAsk && back,
                    (juce::String ("STEP SEQ: SAVE MIDI opens in the MIDI folder and writes the figure, LOAD MIDI opens where it was saved and brings it back")
                         + " (" + bits ({ saveClicked, saveAsk, written, loadAsk, back }) + " " + door.reasons() + ")").toRawUTF8());

            pat.clear(); pat.set (0, 0, true); pat.set (1, 4, true);
            const auto percFile = PresetIO::jassFolder().getChildFile ("Elsewhere2").getChildFile ("Selftest Beat.mid");
            percFile.getParentDirectory().createDirectory();
            percFile.deleteFile();
            door.answer = percFile;
            const bool percSave = e.click ("perc", "SAVE MIDI");
            const bool apart = door.lastKey() == PresetIO::kPercMidiChooserKey && door.lastStart() == PresetIO::midiFolder();   // not STEP SEQ's folder
            const bool percWritten = percFile.existsAsFile() && door.boxes.empty();
            pat.clear();
            door.answer = percFile;
            e.click ("perc", "LOAD MIDI");
            const bool percBack = pat.get (0, 0) && pat.get (1, 4);
            e.click ("stepseq", "LOAD MIDI");                      // cancelled: STEP SEQ still opens in its own folder
            const bool seqKeepsItsOwn = door.lastStart() == elsewhere;
            e.click ("perc", "LOAD MIDI", juce::ModifierKeys (juce::ModifierKeys::shiftModifier));
            const bool shiftDefault = door.lastStart() == PresetIO::midiFolder();
            expect (percSave && apart && percWritten && percBack && seqKeepsItsOwn && shiftDefault,
                    (juce::String ("PERC: SAVE MIDI and LOAD MIDI carry the beat, its dialogs have a folder apart from STEP SEQ's, Shift + click opens the MIDI folder")
                         + " (" + bits ({ percSave, apart, percWritten, percBack, seqKeepsItsOwn, shiftDefault }) + " " + door.reasons() + ")").toRawUTF8());

            // Shift + reset forgets a header dialog's folder too (the keys the module names).
            auto* seq = e.frame ("stepseq");
            if (seq != nullptr) e.hands->click (seq->resetButtonForTest(), juce::ModifierKeys (juce::ModifierKeys::shiftModifier));
            e.click ("stepseq", "LOAD MIDI");
            const bool seqForgot = door.lastStart() == PresetIO::midiFolder();
            e.click ("perc", "LOAD MIDI");
            expect (seqForgot && door.lastStart() == percFile.getParentDirectory(),
                    "Shift + STEP SEQ's reset forgets STEP SEQ's MIDI folder and leaves PERC's");

            // Files that are no MIDI: each module's own box, nothing changed.
            const auto bad = elsewhere.getChildFile ("Not MIDI.mid");
            bad.replaceWithText ("this is not a MIDI file");
            door.boxes.clear();
            door.answer = bad; e.click ("stepseq", "LOAD MIDI");
            const auto seqReason = door.lastReason();
            door.answer = bad; e.click ("perc", "LOAD MIDI");
            fig.clear();
            const auto emptyFile = elsewhere.getChildFile ("Empty Figure.mid");
            emptyFile.deleteFile();
            door.answer = emptyFile; e.click ("stepseq", "SAVE MIDI");   // nothing to export
            expect (seqReason == "seq.midi.import.failed" && door.reasons() == "seq.midi.import.failed,perc.midi.import.failed,seq.midi.export.failed",
                    (juce::String ("a file that is no MIDI gets STEP SEQ's box and PERC's box, an empty figure the export's (") + door.reasons() + ")").toRawUTF8());
        }
        {
            // The presets' own buttons: SAVE, LOAD, DELETE.
            EditorRig e;
            DoorRecorder door;
            const auto preset = PresetIO::presetsFolder().getChildFile ("Selftest Door");   // no extension: SAVE adds it
            const auto saved = preset.withFileExtension ("jass");
            saved.deleteFile();
            setParam (e.p(), ID::karplusOn, 1.0f);
            door.answer = preset;
            const bool saveClicked = e.click (e.ownButton ("SAVE"));
            const bool saveAsk = door.lastKey() == "preset.save" && door.lastStart() == PresetIO::presetsFolder();
            const bool written = saved.existsAsFile() && e.p().getCurrentPresetName() == "Selftest Door";
            e.click (e.ownButton ("RESET"));
            const bool isInit = e.p().getAPVTS().getRawParameterValue (ID::karplusOn)->load() < 0.5f;
            door.answer = saved;
            e.click (e.ownButton ("LOAD"));
            const bool loadAsk = door.lastKey() == "preset.load";
            const bool loaded = e.p().getAPVTS().getRawParameterValue (ID::karplusOn)->load() > 0.5f && e.p().getCurrentPresetName() == "Selftest Door";
            expect (saveClicked && saveAsk && written && isInit && loadAsk && loaded && door.boxes.empty(),
                    (juce::String ("SAVE writes the preset (the extension added), RESET clears, LOAD brings it back - both dialogs in the Presets folder")
                         + " (" + bits ({ saveClicked, saveAsk, written, isInit, loadAsk, loaded }) + " " + door.reasons() + ")").toRawUTF8());

            const auto broken = PresetIO::presetsFolder().getChildFile ("Selftest Broken.jass");
            broken.replaceWithText ("{ this is not a preset");
            door.answer = broken;
            e.click (e.ownButton ("LOAD"));
            const auto loadReason = door.lastReason();
            broken.deleteFile();
            door.boxes.clear();
            door.answer = saved; door.boxAnswer = false;           // DELETE asks first; the answer here is Cancel (OK would move a file to the player's recycle bin)
            e.click (e.ownButton ("DELETE"));
            const bool asksFirst = door.lastKey() == "preset.delete" && door.reasons() == "preset.delete.confirm" && door.boxes.back().asksOkCancel && saved.existsAsFile();
            door.boxes.clear();
            const auto outside = elsewhere.getChildFile ("Outside.jass");
            saved.copyFileTo (outside);
            door.answer = outside;
            e.click (e.ownButton ("DELETE"));
            expect (loadReason == "preset.load.failed" && asksFirst && door.reasons() == "preset.delete.outside-folder",
                    (juce::String ("a broken preset gets its box; DELETE asks before it deletes and Cancel keeps the file; a file outside the Presets folder is refused (")
                         + loadReason + "; " + door.reasons() + ")").toRawUTF8());
            saved.deleteFile();
        }
    }

    // ---- Story 9.6, Stage C: the layout is looked at -------------------------------------------------
    // Every module frame in the views A, B and A+B with every module shown, the displays unfolded,
    // and a frame with a row toggle (STEP SEQ's GATE) in both rows. What is measured is written down
    // in EditorDriver.h (JUCE's stock formulas, pinned to JUCE 9.0.7 by a static_assert).
    // The frames are counted against the descriptors the editor hands its rack, a header read-out is
    // measured with the longest text it shows, a part that is shown and has no room is a finding.
    // The bank pills of the controller mark are measured where the mark is set (editorControllerChecks).
    // Not covered: the editor's top bar (no module frame), a list a provider gives (sets, banks,
    // dependent lists - their names are not the descriptor's), a read-out that shows such a name
    // (GRAIN's set), a value box's text, a text over several lines beyond "each word fits a line",
    // a word a button takes on later (only the word it starts with), the picture.
    //
    // The allow-list: a misfit that is accepted, each with its reason. The key is what a finding
    // prints in square brackets. An entry that names no misfit any more fails the check as well -
    // the list cannot outlive its reasons. The remedy for a real finding is a wider module, never a
    // smaller font (maintainer 2026-12-27).
    // An entry accepts what was seen when it was accepted and no more: the longest item of the
    // list and the number of items that do not fit. A longer item, or one more that does not fit,
    // is a finding again.
    struct LayoutAllowed { const char* key; const char* worstItem; int misfits; const char* reason; };
    const std::vector<LayoutAllowed>& layoutAllowed()
    {
        // The four combos: the maintainer's decision of 2026-12-27 after the first run - a wider
        // MOD MATRIX, CROSS MOD or STEREO was not worth the columns.
        static const char* const boxOnly = "the box shows the chosen item squeezed or shortened, the open list shows every item at full width (maintainer 2026-12-27)";
        static const std::vector<LayoutAllowed> list = {
            { "MOD MATRIX|combo|MOD", "COMPRESSOR",        9, boxOnly },   // COMPRESSOR is cut, eight more names squeezed
            { "MOD MATRIX|combo|SRC", "Mod Wheel",         2, boxOnly },   // Mod Wheel and one more squeezed
            { "CROSS MOD|combo|SRC",  "WAVETABLE",         1, boxOnly },   // WAVETABLE squeezed
            { "STEREO|combo|MODE",    "Kunstkopf (HRTF)",  2, boxOnly },   // Kunstkopf (HRTF) is cut, one more squeezed
        };
        return list;
    }

    struct LayoutScan
    {
        enum Kind { Buttons, Labels, Combos, Geometry, Zones, kKinds };
        std::map<juce::String, juce::StringArray> found[kKinds];   // the finding -> the views it was seen in
        std::set<juce::String> allowedSeen;
        int frames = 0, buttons = 0, labels = 0, combos = 0;
        // `worstItem`, `misfits`: a combo's finding - what an allow-list entry is held against.
        void add (Kind kind, const juce::String& key, juce::String detail, const juce::String& view, const juce::String& worstItem = {}, int misfits = 0)
        {
            for (const auto& a : layoutAllowed())
                if (key == a.key)
                {
                    allowedSeen.insert (key);
                    if (worstItem == a.worstItem && misfits == a.misfits)
                        return;
                    detail << " - the allow-list accepted '" << a.worstItem << "' as the longest of " << a.misfits << ", found now: " << misfits;
                }
            found[kind]["[" + key + "] " + detail].addIfNotAlreadyThere (view);
        }
    };

    void scanFrameLayout (rack::ModuleFrame& f, const juce::String& view, LayoutScan& scan)
    {
        const auto title = f.moduleTitle();
        auto how = [] (const EditorDriver::TextFit& fit)
        {
            return "needs " + juce::String (fit.needed, 1) + " px, has " + juce::String (fit.available, 1) + " px - "
                 + (fit.cut() ? "cut or on two lines" : "squeezed");
        };
        const auto controls = f.controlsForTest();

        // Buttons, the header's and the body's: the word on one line, as written.
        std::vector<juce::Component*> all;
        EditorDriver::collect (f, all);
        for (auto* c : all)
            if (auto* b = dynamic_cast<juce::TextButton*> (c); b != nullptr && b->isShowing() && b->getButtonText().isNotEmpty())
            {
                ++scan.buttons;
                if (const auto fit = EditorDriver::buttonTextFit (*b); ! fit.fits())
                    scan.add (LayoutScan::Buttons, title + "|button|" + b->getButtonText(), how (fit), view);
            }

        // The frame's own labels: the title, the captions, the header's read-outs.
        for (auto* c : f.getChildren())
            if (auto* l = dynamic_cast<juce::Label*> (c); l != nullptr && l->isShowing() && l->getText().isNotEmpty())
            {
                ++scan.labels;
                const auto text = l->getText();
                if (EditorDriver::labelLines (*l) > 1)
                {
                    juce::StringArray words;   // a text that fills its cell wraps by design: each word has to fit a line
                    words.addTokens (text, " \n", {});
                    for (const auto& w : words)
                        if (const auto fit = EditorDriver::labelTextFit (*l, w); ! fit.fits())
                            scan.add (LayoutScan::Labels, title + "|text|" + w, how (fit), view);
                }
                else if (const auto fit = EditorDriver::labelTextFit (*l, text); ! fit.fits())
                    scan.add (LayoutScan::Labels, title + (c == &f.titleForTest() ? "|title|" : "|caption|") + text, how (fit), view);
            }
        // The header's read-outs once more, with the longest text each of them ever shows.
        for (const auto& [label, widest] : f.headerWidestTextsForTest())
            if (label->isShowing())
                if (const auto fit = EditorDriver::labelTextFit (*label, widest); ! fit.fits())
                    scan.add (LayoutScan::Labels, title + "|read-out|" + widest, how (fit), view);

        // Combos with a list of their own: every item fits the box.
        for (const auto& ctl : controls)
            if (auto* box = dynamic_cast<juce::ComboBox*> (ctl.widget); box != nullptr && box->isShowing() && ! ctl.listFromProvider)
            {
                ++scan.combos;
                EditorDriver::TextFit worst;
                juce::String worstItem;
                int misfits = 0;
                for (int i = 0; i < box->getNumItems(); ++i)
                    if (const auto fit = EditorDriver::comboItemFit (*box, box->getItemText (i)); ! fit.fits())
                    {
                        ++misfits;
                        if (fit.needed > worst.needed) { worst = fit; worstItem = box->getItemText (i); }
                    }
                if (misfits > 0)
                    scan.add (LayoutScan::Combos, title + "|combo|" + ctl.caption,
                              "item '" + worstItem + "' " + how (worst) + (misfits > 1 ? ", " + juce::String (misfits - 1) + " more too long" : juce::String()), view,
                              worstItem, misfits);
            }

        // Geometry: every part inside the frame, no two on top of each other. A cell's own parts (its
        // caption, its knob, the switch in its corner, the other row's knob) belong together.
        auto cellOf = [&controls] (juce::Component* c)
        {
            for (size_t i = 0; i < controls.size(); ++i)
                if (c == controls[i].widget || c == controls[i].captionLabel || c == controls[i].toggle)
                    return (int) i;
            if (dynamic_cast<juce::Slider*> (c) != nullptr)   // the other row's knob rides on the cell's main knob
                for (size_t i = 0; i < controls.size(); ++i)
                    if (controls[i].widget != nullptr && c->getBounds() == controls[i].widget->getBounds())
                        return (int) i;
            return -1;
        };
        auto nameOf = [&] (juce::Component* c) -> juce::String
        {
            if (c == &f.titleForTest()) return "the title";
            if (auto* l = dynamic_cast<juce::Label*> (c)) return "'" + l->getText() + "'";
            if (auto* b = dynamic_cast<juce::Button*> (c); b != nullptr && b->getButtonText().isNotEmpty()) return "button '" + b->getButtonText() + "'";
            if (const int cell = cellOf (c); cell >= 0)
                return juce::String (c == controls[(size_t) cell].toggle ? "the switch of '" : "the control of '") + controls[(size_t) cell].caption + "'";
            return "a header part at x " + juce::String (c->getX());
        };
        std::vector<juce::Component*> parts;
        for (auto* c : f.getChildren())
            if (c->isVisible())
            {
                if (c->getBounds().isEmpty())   // shown, and squeezed to nothing
                    scan.add (LayoutScan::Geometry, title + "|no room|" + nameOf (c), "is shown and has no room (" + c->getBounds().toString() + ")", view);
                else
                    parts.push_back (c);
            }
        for (auto* c : parts)
            if (! f.getLocalBounds().contains (c->getBounds()))
                scan.add (LayoutScan::Geometry, title + "|outside|" + nameOf (c),
                          "lies at " + c->getBounds().toString() + ", the frame is " + f.getLocalBounds().toString(), view);
        for (size_t i = 0; i < parts.size(); ++i)
            for (size_t j = i + 1; j < parts.size(); ++j)
                if (parts[i]->getBounds().intersects (parts[j]->getBounds()))
                {
                    const int ci = cellOf (parts[i]), cj = cellOf (parts[j]);
                    if (ci >= 0 && ci == cj)
                        continue;
                    scan.add (LayoutScan::Geometry, title + "|overlap|" + nameOf (parts[i]) + " + " + nameOf (parts[j]),
                              parts[i]->getBounds().toString() + " and " + parts[j]->getBounds().toString(), view);
                }
    }

    // Every frame inside its zone (between the zone's header band and the next one), no two frames
    // on top of each other.
    void scanZoneLayout (rack::Rack& theRack, const juce::String& view, LayoutScan& scan)
    {
        const auto bands = theRack.zoneBandsForTest();
        const auto zones = theRack.zones();
        if (bands.size() != zones.size())   // every module is shown, so every zone has its band
        {
            scan.add (LayoutScan::Zones, "RACK|bands", juce::String ((int) bands.size()) + " zone headers for " + juce::String ((int) zones.size()) + " zones", view);
            return;
        }
        const auto shown = theRack.shownFramesInReadingOrder();
        std::vector<juce::Rectangle<int>> at;
        for (const auto& s : shown)
        {
            at.push_back (theRack.getLocalArea (s.frame, s.frame->getLocalBounds()));
            int zi = -1;
            for (size_t z = 0; z < zones.size(); ++z)
                for (const auto& m : theRack.modulesInZone (zones[z]))
                    if (m.id == s.entryId)
                        zi = (int) z;
            if (zi < 0)
            {
                scan.add (LayoutScan::Zones, s.frame->moduleTitle() + "|zone", "is in no zone", view);
                continue;
            }
            const auto& band = bands[(size_t) zi];
            const int bottom = zi + 1 < (int) bands.size() ? bands[(size_t) zi + 1].getY() : theRack.getHeight();
            const juce::Rectangle<int> area (band.getX(), band.getBottom(), band.getWidth(), bottom - band.getBottom());
            if (! area.contains (at.back()))
                scan.add (LayoutScan::Zones, s.frame->moduleTitle() + "|zone", "lies at " + at.back().toString() + ", its zone is " + area.toString(), view);
        }
        for (size_t i = 0; i < shown.size(); ++i)
            for (size_t j = i + 1; j < shown.size(); ++j)
                if (at[i].intersects (at[j]))
                    scan.add (LayoutScan::Zones, shown[i].frame->moduleTitle() + "|on|" + shown[j].frame->moduleTitle(),
                              at[i].toString() + " and " + at[j].toString(), view);
    }

    void editorLayoutChecks()
    {
        using namespace Parameters;
        std::cout << "The layout, measured: words in their buttons, captions in their cells, nothing on top of anything (9.6)" << std::endl;
        LayoutScan scan;
        int perView[3] = { 0, 0, 0 };
        int rackHeight = 0;
        int folds = 0;
        juce::StringArray missing;
        {
            // Every descriptor the editor hands a rack: what has to be on screen is counted against
            // this list, not against a number.
            std::vector<std::pair<juce::String, juce::String>> layerA, layerB;   // id, title
            rack::descriptorTap() = [&layerA, &layerB] (const rack::ModuleDescriptor& d) { (d.layerB ? layerB : layerA).push_back ({ d.id, d.title }); };
            EditorRig e;
            rack::descriptorTap() = nullptr;
            const juce::String bp (Modules::kLayerBPrefix);
            auto hasB = [&layerB, &bp] (const juce::String& idA)
            {
                for (const auto& b : layerB) if (b.first == bp + idA) return true;
                return false;
            };
            const char* viewNames[] = { "A", "B", "A+B" };
            for (int view = 0; view < 3; ++view)
            {
                setParam (e.p(), ID::layerFocus, (float) view);
                e.tick();
                for (auto zone : e.rack().zones())
                    e.rack().setZoneVisible (zone, true);
                EditorDriver::pump (150);
                e.tick();
                // A: every module's own frame. B: layer B's frame of a patch module, an instrument
                // module's only one. A+B: one of the two.
                {
                    std::set<juce::String> onScreen;
                    for (const auto& s : e.rack().shownFramesInReadingOrder())
                        onScreen.insert (s.frame->moduleId());
                    for (const auto& [id, title] : layerA)
                    {
                        const bool a = onScreen.count (id) != 0, b = hasB (id) && onScreen.count (bp + id) != 0;
                        const bool there = view == 0 ? a : view == 1 ? (hasB (id) ? b : a) : (a || b);
                        if (! there)
                            missing.add (title + " (" + id + ") in " + viewNames[view]);
                    }
                }
                // Folded first - the look of a fresh start (in A and A+B; B's frames are folded when
                // their view comes) - and the window's height with it: the window is as high as
                // the rack needs after every unfold (2026-12-28: a zone is as high as what it shows).
                const juce::String foldedView = juce::String (viewNames[view]) + ", displays folded";
                int windowH = e.editor->getHeight();
                bool anyFolded = false;
                for (const auto& s : e.rack().shownFramesInReadingOrder())
                    if (auto* fold = s.frame->collapseButtonForTest(); fold != nullptr && ! fold->getToggleState())
                        anyFolded = true;
                if (anyFolded)
                {
                    scanZoneLayout (e.rack(), foldedView, scan);
                    for (const auto& s : e.rack().shownFramesInReadingOrder())
                        scanFrameLayout (*s.frame, foldedView, scan);
                }
                for (const auto& s : e.rack().shownFramesInReadingOrder())
                    if (auto* fold = s.frame->collapseButtonForTest(); fold != nullptr && ! fold->getToggleState())
                    {
                        ++folds;
                        e.click (fold);
                        EditorDriver::pump (60);
                        e.tick();
                        if (! fold->getToggleState())
                            scan.add (LayoutScan::Geometry, s.frame->moduleTitle() + "|fold", "a click on its fold does not unfold it", viewNames[view]);
                        if (const int h = e.editor->getHeight(); h != juce::jmax (SynthyEditor::kMinDesignH, e.rack().preferredHeight (e.rack().getWidth()) + 96))
                            scan.add (LayoutScan::Zones, s.frame->moduleTitle() + "|window", "unfolding it leaves the window at " + juce::String (h) + " px (it was " + juce::String (windowH)
                                      + ", the rack needs " + juce::String (e.rack().preferredHeight (e.rack().getWidth()) + 96) + ")", viewNames[view]);
                        windowH = e.editor->getHeight();
                        scanZoneLayout (e.rack(), juce::String (viewNames[view]) + ", " + s.frame->moduleTitle() + " unfolded", scan);
                    }
                EditorDriver::pump (150);
                e.tick();

                scanZoneLayout (e.rack(), viewNames[view], scan);
                rackHeight = juce::jmax (rackHeight, e.rack().getHeight());
                for (const auto& s : e.rack().shownFramesInReadingOrder())
                {
                    ++perView[view];
                    ++scan.frames;
                    scanFrameLayout (*s.frame, viewNames[view], scan);
                    if (auto* row = s.frame->altRowButtonForTest(); row != nullptr && row->isShowing())
                    {
                        const bool rowWas = row->getToggleState();
                        e.click (row);
                        EditorDriver::pump (150);
                        if (row->getToggleState() == rowWas)
                            scan.add (LayoutScan::Geometry, s.frame->moduleTitle() + "|row", "a click on " + row->getButtonText() + " does not change the row", viewNames[view]);
                        scanFrameLayout (*s.frame, juce::String (viewNames[view]) + " " + row->getButtonText() + " row", scan);
                        e.click (row);
                        EditorDriver::pump (150);
                    }
                }
            }
        }
        const juce::String looked = " (" + juce::String (perView[0]) + " / " + juce::String (perView[1]) + " / " + juce::String (perView[2])
                                  + " frames in A / B / A+B, the rack " + juce::String (rackHeight) + " px high with every module shown; " + juce::String (folds) + " displays unfolded one by one, the window as high as the rack after each)";
        expect (missing.isEmpty() && perView[0] > 0 && scan.buttons > 0 && scan.labels > 0 && scan.combos > 0 && folds >= 8,
                (juce::String ("layout: every module the editor builds is on screen in each view and has been measured") + looked
                     + (missing.isEmpty() ? juce::String() : " - not on screen: " + missing.joinIntoString (", "))).toRawUTF8());
        auto report = [&scan] (LayoutScan::Kind kind, const juce::String& rule)
        {
            const auto& found = scan.found[kind];
            for (const auto& [what, views] : found)
                std::cout << "        " << what << " (" << views.joinIntoString (", ") << ")" << std::endl;
            expect (found.empty(), (rule + (found.empty() ? juce::String() : " - " + juce::String ((int) found.size()) + " finding(s), listed above")).toRawUTF8());
        };
        report (LayoutScan::Buttons,  "layout: every button's word fits its button on one line, unsqueezed and uncut");
        report (LayoutScan::Labels,   "layout: every title and caption fits its place, unsqueezed and uncut");
        report (LayoutScan::Combos,   "layout: every item of a combo's own list fits its box");
        report (LayoutScan::Geometry, "layout: every part of a frame lies inside it, no two parts on top of each other");
        report (LayoutScan::Zones,    "layout: every frame lies inside its zone, no two frames on top of each other, folded and unfolded; the window follows the rack through every unfold");
        juce::StringArray stale, unreasoned;
        for (const auto& a : layoutAllowed())
        {
            if (scan.allowedSeen.count (a.key) == 0) stale.add (a.key);
            if (juce::String (a.reason).trim().isEmpty()) unreasoned.add (a.key);
        }
        expect (stale.isEmpty() && unreasoned.isEmpty(),
                (juce::String ("layout: every allow-list entry has a reason and still names a misfit (") + juce::String ((int) layoutAllowed().size()) + " entries"
                     + (stale.isEmpty() ? juce::String() : "; no misfit any more: " + stale.joinIntoString (", "))
                     + (unreasoned.isEmpty() ? juce::String() : "; no reason: " + unreasoned.joinIntoString (", ")) + ")").toRawUTF8());
    }

    // ---- Story 9.6, Stage C: the controller's knobs on the marked module, through the editor ---------
    // The processor's side of this is checked with hand-made frames (controllerChecks, mpkChecks).
    // Here the frames are the rack's own, pushed by the editor, the mark is a press on a title bar,
    // and the hands are on a shipped profile's controls: its device sends, a block takes the message,
    // the poll applies it. Every module is walked, also those the default rack hides, in view A and
    // in view B; in A+B the mark and its pill only.
    // Not covered: a turn's effect on what is no parameter (a pattern store, a sample store), and
    // Shift + knob 8 on an absolute knob from where the knob stands (nextBank starts every walk at
    // the same position).
    struct ControllerHands
    {
        using CP = ControllerProfiles;
        EditorRig& e;
        const CP::Profile& profile;
        int slot = 0;

        const CP::Control* find (CP::Kind kind, int moduleSlot = 0) const
        {
            for (const auto& c : profile.controls)
                if (c.kind == kind && (kind != CP::Kind::Module || c.moduleSlot == moduleSlot))
                    return &c;
            return nullptr;
        }
        void send (const CP::Control& c, int value)
        {
            e.p().injectDeviceMidiForTest (slot, juce::MidiMessage::controllerEvent (c.channel > 0 ? c.channel : 1, c.cc, value), 0);
            e.s.block();
            e.p().pollControllersForTest();
        }
        // A knob turned as far as it goes: an endless one in two's-complement steps (the MPK in DAW
        // mode), any other from one end of its travel to the other.
        void turn (const CP::Control& c, bool right)
        {
            if (c.takeover == CP::Takeover::Relative)
                for (int i = 0; i < 3; ++i) send (c, right ? 63 : 65);
            else
            {
                send (c, right ? 0 : 127);
                send (c, right ? 127 : 0);
            }
        }
        // Shift held, knob 8 turned right until the mark's bank moves on.
        bool nextBank (int markLayer)
        {
            const auto* shift = find (CP::Kind::Shift);
            const auto* select = find (CP::Kind::Select);
            if (shift == nullptr || select == nullptr)
                return false;
            const int before = e.p().getControllerSelection (markLayer).bank;
            send (*shift, 127);
            int at = 40;
            for (int i = 0; i < 40 && e.p().getControllerSelection (markLayer).bank == before; ++i)
            {
                at = juce::jmin (127, at + 4);
                send (*select, select->takeover == CP::Takeover::Relative ? 4 : at);
            }
            send (*shift, 0);
            e.tick();
            return e.p().getControllerSelection (markLayer).bank == before + 1;
        }
    };

    // What a turn may move beside its own parameter: the instrument's couplings, each with the rule
    // it follows. Both parameters lie in one layer.
    bool knobCoupling (SynthyProcessor& p, juce::String target, juce::String moved)
    {
        using namespace Parameters;
        const juce::String bp (Modules::kLayerBPrefix);
        auto inB = [&] (const juce::String& id) { return id.startsWith (bp) && p.getAPVTS().getParameter (id.substring (bp.length())) != nullptr; };
        if (inB (target) != inB (moved))
            return false;
        if (inB (target)) { target = target.substring (bp.length()); moved = moved.substring (bp.length()); }
        // CROSS MOD keeps its two operands apart and its operands' modules switched on
        // (SynthyProcessor::applyCrossModCoupling).
        if (target == ID::mixSrcA || target == ID::mixSrcB)
            return moved == ID::mixSrcA || moved == ID::mixSrcB || moved == ID::mixModeOn || moved == ID::wavetableOn
                || moved == ID::oscOn (1) || moved == ID::oscOn (2) || moved == ID::oscOn (3);
        // A MOD MATRIX slot switches its source's and its target's module on, and off again when the
        // last slot lets go of it (updateMatrixModuleEnables); its lists follow one another.
        if (target.startsWith ("modSlot"))
        {
            const auto slot = "modSlot" + target.substring (7).initialSectionContainingOnly ("0123456789");
            return moved.endsWith ("On") || (moved.startsWith (slot) && ! juce::CharacterFunctions::isDigit (moved[slot.length()]));
        }
        // CHORUS: each TYPE has its own RATE, DEPTH and MIX - a pick brings the picked type's (ChorusBind.h).
        if (target == ID::chorusType)
            return moved == ID::chorusRate || moved == ID::chorusDepth || moved == ID::chorusMix;
        return false;
    }

    // Knobs 1..7 on every bank of the marked frame: knob n moves the n-th control of the bank in
    // body order - that one and no other parameter of the whole instrument (a coupling apart, see
    // knobCoupling), at either end of its travel; a dimmed control and a knob beyond the bank's controls move nothing. "" = all as it
    // should be. `unseen` counts the controls that are no parameter (a step of a figure lives in
    // the pattern store): their knob is turned and must move no parameter, the step itself is not
    // looked at here.
    juce::String knobsReachFrame (EditorRig& e, ControllerHands& hands, rack::ModuleFrame& frame, int markLayer, int& knobTurns, int& unseen)
    {
        using CP = ControllerProfiles;
        using Kind = rack::CountableControl::Kind;
        auto& apvts = e.p().getAPVTS();
        const auto& all = e.p().getParameters();
        auto values = [&all]
        {
            std::vector<float> v;
            v.reserve ((size_t) all.size());
            for (auto* p : all) v.push_back (p->getValue());
            return v;
        };
        auto idOf = [&all] (int i)
        {
            if (auto* w = dynamic_cast<juce::AudioProcessorParameterWithID*> (all[i])) return w->paramID;
            return "parameter " + juce::String (i);
        };
        const auto title = frame.moduleTitle();
        int banks = 0;
        for (const auto& c : frame.countableControls())
            banks = juce::jmax (banks, c.bank + 1);
        for (int bank = 0; bank < banks; ++bank)
        {
            if (bank > 0 && ! hands.nextBank (markLayer))
                return title + ": Shift + knob 8 does not reach bank " + juce::String (bank + 1);
            if (frame.controllerBankForTest() != bank)
                return title + ": the frame numbers bank " + juce::String (frame.controllerBankForTest() + 1) + " while the knobs are on bank " + juce::String (bank + 1);
            for (int n = 1; n <= CP::kBankSize; ++n)
            {
                const auto* knob = hands.find (CP::Kind::Module, n);
                if (knob == nullptr)
                    return "the profile has no knob " + juce::String (n);
                std::vector<rack::CountableControl> inBank;   // asked anew: a lane or a list may have moved the ids
                for (const auto& c : frame.countableControls())
                    if (c.bank == bank)
                        inBank.push_back (c);
                const bool hasTarget = n <= (int) inBank.size();
                const auto* c = hasTarget ? &inBank[(size_t) n - 1] : nullptr;
                auto* targetParam = hasTarget ? apvts.getParameter (c->paramId) : nullptr;
                const int target = targetParam != nullptr ? targetParam->getParameterIndex() : -1;
                if (hasTarget && targetParam == nullptr)
                    ++unseen;
                const bool active = hasTarget && (! c->active || c->active());
                const auto before = values();
                hands.turn (*knob, false);
                const auto left = values();
                hands.turn (*knob, true);
                // A list's pick rule runs once the knob rests (22.9); wait for it here, so what it
                // moves is seen on ITS knob (and judged by knobCoupling), not on the next one.
                if (hasTarget && c->kind == Kind::List && c->onPick)
                    for (int i = 0; i < SynthyProcessor::kPickSettleTicksForTest + 1; ++i)
                        e.p().pollControllersForTest();
                const auto right = values();
                ++knobTurns;
                const juce::String where = title + ", bank " + juce::String (bank + 1) + ", knob " + juce::String (n) + ": ";
                juce::String wrong;
                if (target >= 0)
                {
                    const bool moved = left[(size_t) target] != right[(size_t) target];
                    const bool movable = (c->kind != Kind::Combo || c->items >= 2)
                                      && (c->kind != Kind::List || (c->listCount && c->listCount() >= 2));
                    if (active && movable && ! moved)   wrong = where + "does not move '" + c->paramId + "'";
                    else if (! active && moved)         wrong = where + "moves the dimmed '" + c->paramId + "'";
                }
                for (int i = 0; i < all.size() && wrong.isEmpty(); ++i)
                    if (i != target && (left[(size_t) i] != before[(size_t) i] || right[(size_t) i] != before[(size_t) i])
                        && ! (hasTarget && knobCoupling (e.p(), c->paramId, idOf (i))))
                        wrong = where + "moves '" + idOf (i) + "'" + (hasTarget ? " beside '" + c->paramId + "'" : juce::String (" and has no control"));
                for (int pass = 0; pass < 2; ++pass)              // back to where it was, for the next knob (twice: a coupling answers the first)
                    for (int i = 0; i < all.size(); ++i)
                        if (all[i]->getValue() != before[(size_t) i])
                            all[i]->setValueNotifyingHost (before[(size_t) i]);
                e.tick();
                for (int i = 0; i < all.size() && wrong.isEmpty(); ++i)
                    if (all[i]->getValue() != before[(size_t) i])
                        wrong = where + "'" + idOf (i) + "' does not go back to where it was";
                if (wrong.isNotEmpty())
                    return wrong;
            }
        }
        return {};
    }

    // The bank pills ("A 2/3") are painted over the right end of the title: the pill's text fits the
    // pill, and the title ends left of the leftmost pill. "" = it does.
    juce::String bankPillMisfit (rack::ModuleFrame& f)
    {
        const auto pills = f.bankPills();
        auto* titleLabel = dynamic_cast<juce::Label*> (&f.titleForTest());
        if (pills.empty() || titleLabel == nullptr)
            return {};
        int leftmost = titleLabel->getRight();
        for (const auto& pill : pills)
        {
            leftmost = juce::jmin (leftmost, pill.bounds.getX());
            if (const float needs = EditorDriver::textWidth (rack::ModuleFrame::bankPillFont(), pill.text); needs > (float) pill.bounds.getWidth())
                return f.moduleTitle() + ": the pill '" + pill.text + "' needs " + juce::String (needs, 1) + " px, has " + juce::String (pill.bounds.getWidth());
        }
        auto fit = EditorDriver::labelTextFit (*titleLabel, titleLabel->getText());
        fit.available -= (float) (titleLabel->getRight() - leftmost);
        if (! fit.fits())
            return f.moduleTitle() + ": the title needs " + juce::String (fit.needed, 1) + " px, " + juce::String ((int) pills.size())
                 + (pills.size() > 1 ? " pills leave " : " pill leaves ") + juce::String (fit.available, 1);
        return {};
    }

    // Story 7.7: a rack taller than the screen scrolls.
    struct RigDisplay
    {
        static juce::Rectangle<int> roomy() { return { 0, 0, 3840, 3000 }; }   // every module fits at 1 : 1
        RigDisplay (juce::Rectangle<int> area, double scale) { SynthyEditor::setDisplayForTest (area, scale); }
        ~RigDisplay() { SynthyEditor::setDisplayForTest (roomy(), 1.0); }
    };

    void editorScrollChecks()
    {
        std::cout << "A rack taller than the screen scrolls (7.7)" << std::endl;
        using CP = ControllerProfiles;
        const int rackW = 1896;
        auto showAll = [] (EditorRig& e)
        {
            for (auto zone : e.rack().zones()) e.rack().setZoneVisible (zone, true);
            EditorDriver::pump (120);
            e.tick();
        };
        {
            // A rack that fits: nothing of the scroller is seen.
            EditorRig e;
            showAll (e);
            auto* clip = e.editor->rackScrollerForTest();
            const int want = e.rack().preferredHeight (rackW);
            const bool ok = clip != nullptr && ! clip->barShown() && ! clip->scrolls() && clip->offset() == 0
                         && e.editor->getHeight() == juce::jmax (SynthyEditor::kMinDesignH, want + 96)
                         && clip->getBounds() == juce::Rectangle<int> (12, 84, rackW + 12, e.editor->getHeight() - 96)
                         && e.rack().getBounds() == juce::Rectangle<int> (0, 0, rackW, juce::jmax (want, clip->getHeight()));
            expect (ok, (juce::String ("a rack that fits: the editor is as high as its rack (") + juce::String (e.editor->getHeight()) + " for a rack of "
                         + juce::String (want) + "), the rack at 12 / 84 and 1896 wide, no bar, nothing rolled").toRawUTF8());
        }
        {
            // The maintainer's display: 2560 x 1392 usable at 150 % - the start value there is 0.8 (7.9).
            const juce::Rectangle<int> screen { 0, 0, 2560, 1392 };
            RigDisplay small (screen, 1.5);
            const auto minilab = shippedProfile ("MiniLab 3");
            EditorRig e ({}, &minilab);
            showAll (e);
            auto* clip = e.editor->rackScrollerForTest();
            if (clip == nullptr) { expect (false, "7.7: the editor has a clip for its rack"); return; }
            auto params = [&e]
            {
                std::vector<float> v;
                for (auto* p : e.p().getParameters()) v.push_back (p->getValue());
                return v;
            };
            const int want = e.rack().preferredHeight (rackW);
            const double scale = e.editor->fitScaleForTest();
            const double onScreen = e.editor->getHeight() * scale;
            auto* keyboard = e.frame ("keyboard");
            const auto topRow = [&e] { juce::String s; for (auto* c : e.editor->getChildren()) if (c != e.editor->rackScrollerForTest()) s << c->getBounds().toString() << ";"; return s; };
            const auto topBefore = topRow();
            clip->setOffset (1 << 20);
            const bool atEnd = clip->offset() == clip->maxOffset() && keyboard != nullptr && keyboard->isShowing()
                            && keyboard->getBottom() - clip->offset() <= clip->getHeight() && e.inSight (*keyboard);
            const bool capped = std::abs (scale - 0.8) < 0.001 && onScreen <= screen.getHeight() - 90.0 + 0.5
                             && clip->barShown() && clip->maxOffset() == want - clip->getHeight() && e.rack().getHeight() == want
                             && e.rack().getWidth() == rackW;
            expect (capped && atEnd && topBefore == topRow(),
                    (juce::String ("every module shown on 2560 x 1392 at 150 %: the editor stops at the display (") + juce::String (onScreen, 0) + " of "
                     + juce::String (screen.getHeight() - 90) + " px, rack " + juce::String (want) + ", " + juce::String (clip->maxOffset())
                     + " to roll), the bar shows and takes no width, the end of the range shows KEYBOARD whole"
                     + (atEnd ? "" : " (FAILED)") + ", the top row stays").toRawUTF8());

            // Clicks: out of sight is refused, rolled into sight it lands.
            clip->setOffset (0);
            auto* hold = e.button ("keyboard", "HOLD");
            const bool refused = hold != nullptr && ! e.click (hold);
            const bool holdBefore = e.p().isHoldOn();
            clip->setOffset (1 << 20);
            const bool lands = e.click (hold) && e.p().isHoldOn() != holdBefore;
            if (e.p().isHoldOn()) e.click (hold);
            expect (refused && lands, "a control below the fold is out of the hand's reach; rolled into sight it takes the click at its new place");

            // The wheel. A knob high in the rack, a zone header, and a knob the roll brings under the pointer.
            clip->setOffset (0);
            auto* knob = e.slider ("osc1", "AMP");
            const auto bands = e.rack().zoneBandsForTest();
            if (knob == nullptr || bands.size() < 3 || ! e.inSight (*knob)) { expect (false, "7.7: OSC 1's AMP and three zone headers are there"); return; }
            const auto mid = knob->getLocalBounds().getCentre().toFloat();
            const auto band = bands[1].getCentre().toFloat().withX ((float) bands[1].getX() + 60.0f);
            auto p0 = params();
            const double k0 = knob->getValue();
            e.hands->wheel (*knob, mid, -0.23f, 1000);
            const bool knobTurns = knob->getValue() != k0 && clip->offset() == 0;
            const double k1 = knob->getValue();
            e.hands->wheel (e.rack(), band, -0.23f, 100);          // within the knob's claim: nothing
            const bool knobHolds = clip->offset() == 0 && knob->getValue() == k1;
            p0 = params();
            e.hands->wheel (e.rack(), band, -0.23f, 1000);
            const int rolled = clip->offset();
            const bool rolls = rolled > 0 && params() == p0;
            e.hands->wheel (*knob, mid, -0.23f, 50);               // the same roll, now over a knob: it rolls on
            const bool claim = clip->offset() > rolled && knob->getValue() == k1 && params() == p0;
            const int rolled2 = clip->offset();
            e.hands->wheel (*knob, mid, -0.23f, 500);              // a new gesture: the knob's
            const bool knobAgain = knob->getValue() != k1 && clip->offset() == rolled2;
            knob->setEnabled (false);
            const double k2 = knob->getValue();
            e.hands->wheel (*knob, mid, -0.23f, 1000);
            const bool disabledPasses = knob->getValue() == k2 && clip->offset() > rolled2;
            knob->setEnabled (true);
            expect (knobTurns && knobHolds && rolls && claim && knobAgain && disabledPasses,
                    (juce::String ("the wheel: over a knob it turns the knob") + (knobTurns ? "" : " (FAILED)") + ", a header 100 ms later rolls nothing" + (knobHolds ? "" : " (FAILED)")
                     + "; over a zone header it rolls the rack and moves no parameter" + (rolls ? "" : " (FAILED)") + ", 50 ms later over a knob it still rolls" + (claim ? "" : " (FAILED)")
                     + ", 500 ms later the knob turns" + (knobAgain ? "" : " (FAILED)") + "; a disabled knob passes the wheel up" + (disabledPasses ? "" : " (FAILED)")).toRawUTF8());

            // The mark and the wheel: a roll over a caption marks nothing, a wheel on a knob does.
            clip->setOffset (0);
            EditorDriver::pump (50); e.tick();
            auto markOf = [&e] { const auto sel = e.p().getControllerSelection (0); return sel.valid ? sel.entryId : juce::String(); };
            auto* osc1 = e.frame ("osc1"); auto* osc2 = e.frame ("osc2");
            if (osc1 == nullptr || osc2 == nullptr) { expect (false, "7.7: OSC 1 and OSC 2 are there"); return; }
            if (markOf() != "osc1") e.hands->click (osc1->titleForTest());   // a press on a marked title would unmark it
            e.tick();
            const bool marked1 = markOf() == "osc1";
            juce::Component* caption = nullptr;
            {
                std::vector<juce::Component*> all; EditorDriver::collect (*osc2, all);
                for (auto* c : all)
                    if (auto* l = dynamic_cast<juce::Label*> (c); l != nullptr && l->isShowing() && l != &osc2->titleForTest() && l->getText().isNotEmpty()
                                                                  && l->findParentComponentOfClass<juce::Slider>() == nullptr)   // not a knob's own value box
                    { caption = l; break; }
            }
            const int before = clip->offset();
            if (caption != nullptr) e.hands->wheel (*caption, caption->getLocalBounds().getCentre().toFloat(), -0.23f, 1000);
            e.tick();
            // One notch is one roll: a combo listens to its own label and hands the same event up twice.
            const bool rollNoMark = caption != nullptr && clip->offset() == before + juce::roundToInt (0.23f * RackScroller::kWheelStep) && markOf() == "osc1";
            const juce::String rollSaw = juce::String (caption != nullptr ? static_cast<juce::Label*> (caption)->getText() : juce::String ("no caption"))
                                       + ", rolled " + juce::String (clip->offset() - before) + ", mark " + markOf();
            clip->setOffset (0);
            auto* knob2 = e.slider ("osc2", "AMP");
            if (knob2 != nullptr) e.hands->wheel (*knob2, knob2->getLocalBounds().getCentre().toFloat(), -0.23f, 1000);
            e.tick();
            const bool knobMarks = markOf() == "osc2";
            expect (marked1 && rollNoMark && knobMarks,
                    (juce::String ("the controller mark: a roll over a caption of OSC 2 leaves it on OSC 1") + (rollNoMark ? "" : " (FAILED)")
                     + ", a wheel on OSC 2's knob moves it there" + (knobMarks ? "" : " (FAILED)") + " (over '" + rollSaw + "'; mark now at " + markOf() + ")").toRawUTF8());

            // Following: knob 8 moves the mark to a frame out of sight.
            ControllerHands hands { e, minilab, 0 };
            clip->setOffset (1 << 20);
            const auto* select = hands.find (CP::Kind::Select);
            auto markFrame = [&e, &markOf]() -> rack::ModuleFrame*
            {
                for (const auto& s : e.rack().shownFramesInReadingOrder())
                    if (s.entryId == markOf()) return s.frame;
                return nullptr;
            };
            auto whole = [clip] (rack::ModuleFrame* f)
            {
                return f != nullptr && (f->getY() >= clip->offset() || f->getHeight() >= clip->getHeight())
                    && (f->getBottom() <= clip->offset() + clip->getHeight() || f->getHeight() >= clip->getHeight());
            };
            const bool outOfSight = ! whole (markFrame());
            const auto markWas = markOf();
            for (int i = 0, at = 40; select != nullptr && i < 40 && markOf() == markWas; ++i)
            {
                at = juce::jmin (127, at + 4);
                hands.send (*select, select->takeover == CP::Takeover::Relative ? 4 : at);
            }
            e.tick();
            const bool markMoved = markOf() != markWas && markOf().isNotEmpty();
            const bool markFollowed = whole (markFrame());
            expect (outOfSight && markMoved && markFollowed,
                    (juce::String ("knob 8 moves the mark to a module the rack was rolled away from: the rack rolls it into sight (mark at ") + markOf()
                     + (markMoved ? "" : ", not moved") + ")").toRawUTF8());

            // Following: a module just made visible, and STEP SEQ's Record.
            e.rack().setModuleVisible ("spectrum", false);
            EditorDriver::pump (50); e.tick();
            clip->setOffset (0);
            e.rack().setModuleVisible ("spectrum", true);
            EditorDriver::pump (50); e.tick();
            const bool revealed = whole (e.frame ("spectrum")) && clip->offset() > 0;
            expect (revealed, "following: a module made visible below the fold comes into sight");

            // At the cap a row more: the range grows with the rack, KEYBOARD is still reached.
            e.rack().setZoneVisible (rack::Rack::Zone::Visualization, false);
            EditorDriver::pump (50); e.tick();
            const int rangeLess = clip->maxOffset(), heightLess = e.editor->getHeight();
            e.rack().setZoneVisible (rack::Rack::Zone::Visualization, true);
            EditorDriver::pump (50); e.tick();
            clip->setOffset (1 << 20);
            const bool grows = clip->maxOffset() > rangeLess && e.editor->getHeight() == heightLess
                            && e.rack().getHeight() == e.rack().preferredHeight (rackW) && keyboard->getBottom() - clip->offset() <= clip->getHeight();
            expect (grows, (juce::String ("at the cap a module more grows the range (") + juce::String (rangeLess) + " -> " + juce::String (clip->maxOffset())
                            + "), not the editor, and KEYBOARD is still reached").toRawUTF8());

            // Keys: with the bar showing, Up still shifts the octave (a Viewport would take it).
            auto sounding = [&e] { int n = -1; for (int i = 0; i < 128; ++i) if (e.p().getKeyboardState().isNoteOnForChannels (0xffff, i)) n = i; return n; };
            e.keyDown ('a', 'a');
            const int low = sounding();
            e.keyDown (juce::KeyPress::upKey); e.keyUp (juce::KeyPress::upKey);
            const int high = sounding();
            e.keyUp ('a');
            e.tap (juce::KeyPress::downKey);
            expect (clip->barShown() && low >= 0 && high == low + 12,
                    (juce::String ("with the bar showing, Up still moves the octave (") + juce::String (low) + " -> " + juce::String (high) + ")").toRawUTF8());
        }
        {
            // Following, on a low display (everything of the rack is out of sight from one end or the
            // other): Record for a STEP SEQ that is shown but rolled away brings it back.
            RigDisplay low ({ 0, 0, 2560, 800 }, 1.5);
            const auto minilab = shippedProfile ("MiniLab 3");
            EditorRig e ({}, &minilab);
            showAll (e);
            auto* clip = e.editor->rackScrollerForTest();
            auto* seq = e.frame ("stepseq");
            if (clip == nullptr || seq == nullptr) { expect (false, "7.7: STEP SEQ and the clip are there"); return; }
            auto whole = [clip] (rack::ModuleFrame* f)
            { return f->getY() >= clip->offset() && f->getBottom() <= clip->offset() + clip->getHeight(); };
            clip->setOffset (seq->getY() > clip->getHeight() ? 0 : (1 << 20));
            const bool seqAway = ! whole (seq) && seq->isShowing();
            e.p().injectDeviceMidiForTest (0, juce::MidiMessage::noteOn (10, 44, (juce::uint8) 127), 0);
            e.s.block();
            e.p().injectDeviceMidiForTest (0, juce::MidiMessage::noteOff (10, 44), 0);
            e.s.block();
            e.p().pollControllersForTest();
            e.tick();
            const bool recording = e.editor->stepSeqViewForTest().cursor() >= 0;
            const bool seqBack = whole (seq);
            expect (seqAway && recording && seqBack,
                    (juce::String ("following: Record for a STEP SEQ rolled out of sight") + (seqAway ? "" : " (it was in sight)") + " records" + (recording ? "" : " (FAILED)")
                     + " and brings it back" + (seqBack ? "" : " (FAILED)") + " (clip " + juce::String (clip->getHeight()) + " px)").toRawUTF8());
        }
        {
            // The MODULES panel's budget lines, from numbers.
            const juce::Rectangle<int> screen { 0, 0, 2560, 1392 };
            const auto over = SynthyEditor::budgetTextForTest (2572, 0.8, screen, 1.5, false);
            const auto overDE = SynthyEditor::budgetTextForTest (2572, 0.8, screen, 1.5, true);
            const auto fits = SynthyEditor::budgetTextForTest (1500, 0.8, screen, 1.5, false);
            const auto fitsSmaller = SynthyEditor::budgetTextForTest (1700, 0.7, screen, 1.5, false);   // 1764 px of room at 0.7
            expect (over.contains ("scrolls") && ! over.contains ("over budget") && ! over.contains ("hide a module") && overDE.contains ("rollt")
                        && ! fits.contains ("scrolls") && ! fitsSmaller.contains ("scrolls") && over.contains ("Rack 2572 / 1531 px") && over.contains ("0.80"),
                    (juce::String ("the budget line sets the rack as shown against the display's room at the editor's scale, says 'scrolls' / 'rollt' where it is more, and nothing where it fits: ")
                     + over.replace ("\n", " | ")).toRawUTF8());
        }
    }

    // Story 7.9: one fixed scale - the installation's, never the rack's.
    // Story 12.8, part 2: a set that is not there is said, not swallowed.
    void missingSetChecks()
    {
        using namespace Parameters;
        std::cout << "A sample set that is not there is named, not replaced (Story 12.8)" << std::endl;
        EditorRig e ({ "sampler", "perc" });
        auto& a = e.p().getAPVTS();
        auto& h = PresetIO::hooks (a);
        const juce::String bSet = juce::String (Modules::kLayerBPrefix) + ID::samplerSet;
        auto set = [&e] (const juce::String& id, float v) { setParam (e.p(), id, v); };
        auto settle = [&] (bool wantMissing)
        {
            for (int i = 0; i < 600; ++i)
            {
                EditorDriver::pump (10);
                const bool pending = h.pendingSamplerSetName.isNotEmpty() || h.pendingPercKitName.isNotEmpty() || h.pendingBSamplerSetName.isNotEmpty();
                if (! pending && (! wantMissing || (h.missingSamplerSetName.isNotEmpty() && h.missingPercKitName.isNotEmpty()))) break;
            }
            e.tick (2);
        };
        // the sampler alone, loud enough to tell sound from silence
        auto peak = [&e]
        {
            juce::AudioBuffer<float> buf (2, kBlock);
            float top = 0.0f;
            for (int i = 0; i < 40; ++i)
            {
                juce::MidiBuffer m;
                if (i == 0)  e.p().getKeyboardState().noteOn (1, 60, 1.0f);
                if (i == 20) e.p().getKeyboardState().noteOff (1, 60, 0.0f);
                buf.clear();
                e.p().processBlock (buf, m);
                if (i < 20) top = std::max (top, buf.getMagnitude (0, kBlock));
            }
            return top;
        };
        const int sets = SampleBankStore::instance().getNumSets();
        for (int i = 1; i <= 3; ++i) set (ID::oscOn (i), 0.0f);
        set (ID::samplerOn, 1.0f); set (ID::samplerSet, 0.0f); set (ID::percOn, 1.0f); set (ID::percKit, 1.0f);
        e.tick (2);
        const float loud = peak();

        // a preset that names a set and a kit which are not on disk
        juce::var v = PresetIO::toVar (a, "missing set");
        auto moduleOf = [&v] (const char* layer, const char* module) -> juce::DynamicObject*
        {
            if (auto* m = v[layer][module].getDynamicObject()) return m;
            return v[module].getDynamicObject();
        };
        auto* sampler = moduleOf ("LayerA", "Sampler");
        auto* perc = moduleOf ("Instrument", "Perc");
        const juce::String noSet ("No Such Set 12-8"), noKit ("No Such Kit 12-8");
        if (sampler != nullptr) sampler->setProperty ("File", noSet);
        if (perc != nullptr)    perc->setProperty ("File", noKit);
        const auto file = juce::File::createTempFile (".jass");
        file.replaceWithText (juce::JSON::toString (v));
        PresetIO::loadPreset (a, file, PresetIO::LoadScope::Whole);
        settle (true);
        auto boxText = [&e] (const char* module, const char* caption)
        {
            EditorDriver::pump (200);   // the frames poll on their own 20 Hz timer
            e.tick (3);
            auto* box = dynamic_cast<juce::ComboBox*> (e.control (module, caption).widget);
            return box != nullptr ? box->getText() : juce::String ("<no box>");
        };
        const bool named = h.missingSamplerSetName == noSet && h.missingPercKitName == noKit && h.missingBSamplerSetName.isEmpty();
        const juce::String setBox = boxText ("sampler", "SET"), kitBox = boxText ("perc", "KIT");
        const float quiet = peak();
        expect (sets > 0 && sampler != nullptr && perc != nullptr && named && setBox == noSet + " (missing)" && kitBox == noKit + " (missing)",
                ("a preset whose set and kit are not installed: SET shows '" + setBox + "', KIT shows '" + kitBox + "' - no neighbour is selected").toRawUTF8());
        expect (loud > 0.01f && quiet < loud * 0.01f && e.p().isPercKitMissing(),
                ("while the set is missing the SAMPLER plays nothing (peak " + juce::String (quiet, 5) + ", " + juce::String (loud, 3) + " with a set) and PERC gets no kit").toRawUTF8());

        // the patch keeps its instrument: SAVE, LiveState and a DAW project write the asked name
        const juce::var saved = PresetIO::toVar (a, "missing set");
        auto fileOf = [&saved] (const char* layer, const char* module)
        {
            const juce::var m = saved[layer][module].isObject() ? saved[layer][module] : saved[module];
            return m["File"].toString();
        };
        juce::MemoryBlock state;
        e.p().getStateInformation (state);
        const bool inState = state.toString().contains (noSet) || juce::String::createStringFromData (state.getData(), (int) state.getSize()).contains (noSet);
        expect (fileOf ("LayerA", "Sampler") == noSet && fileOf ("Instrument", "Perc") == noKit
                && PresetIO::currentSetName (a, ID::samplerSet) == noSet,
                ("a save while the set is missing keeps the asked names ('" + fileOf ("LayerA", "Sampler") + "', '" + fileOf ("Instrument", "Perc") + "'), not a neighbour's").toRawUTF8());

        // a DAW project naming the missing set takes the same path
        PresetIO::clearMissingSets (a);
        e.p().setStateInformation (state.getData(), (int) state.getSize());
        settle (true);
        const bool viaState = h.missingSamplerSetName == noSet && h.missingPercKitName == noKit;
        juce::ignoreUnused (inState);
        const bool stateBox = boxText ("sampler", "SET") == noSet + " (missing)";   // the frame has polled: the box is where the pick finds it
        expect (viaState && stateBox, "a DAW project that names a set which is not installed: the same - named as missing");

        // a pick ends it: the box shows the item, the sampler plays
        if (auto* box = dynamic_cast<juce::ComboBox*> (e.control ("sampler", "SET").widget))
            box->setSelectedItemIndex (0, juce::sendNotificationSync);
        e.tick (2);
        const float again = peak();
        const bool picked = h.missingSamplerSetName.isEmpty() && boxText ("sampler", "SET") == SampleBankStore::instance().getNames()[0]
                         && h.missingPercKitName == noKit;
        expect (picked && again > 0.01f, ("a pick of SET ends 'missing' for that selector only: the box shows '" + boxText ("sampler", "SET") + "', the SAMPLER plays (peak " + juce::String (again, 3) + "), KIT is still missing").toRawUTF8());

        // RESET asks for no set; a preset with a set that IS there clears it too
        e.p().resetToDefault();
        e.tick (2);
        const bool reset = h.missingPercKitName.isEmpty() && ! e.p().isPercKitMissing() && ! boxText ("perc", "KIT").contains ("missing");
        PresetIO::loadPreset (a, file, PresetIO::LoadScope::Whole);
        settle (true);
        if (sampler != nullptr) sampler->setProperty ("File", SampleBankStore::instance().getNames()[0]);
        if (perc != nullptr)    perc->removeProperty ("File");
        file.replaceWithText (juce::JSON::toString (v));
        PresetIO::loadPreset (a, file, PresetIO::LoadScope::Whole);
        settle (false);
        file.deleteFile();
        {
            // A set called missing that the library scan brings after all (its folder is named
            // differently from its .sfz): asked again, it is selected.
            const auto names = SampleBankStore::instance().getNames();
            const int last = names.size() - 1;
            set (ID::samplerSet, 0.0f);
            PresetIO::setMissingSet (a, ID::samplerSet, names[last]);
            PresetIO::setMissingSet (a, bSet, "No Such Set 12-8");
            e.p().retryMissingSets();
            const bool found = last > 0 && h.missingSamplerSetName.isEmpty() && (int) a.getRawParameterValue (ID::samplerSet)->load() == last
                            && h.missingBSamplerSetName.isNotEmpty();
            PresetIO::clearMissingSets (a);
            expect (found, "a set called missing that is in the library after the scan is selected; one that is not stays missing");
        }
        expect (reset && h.missingSamplerSetName.isEmpty() && h.missingPercKitName.isEmpty(),
                "RESET ends 'missing'; so does a preset whose set is installed");
    }

    // Story 7.10: a long list is searched by typing.
    void searchListChecks()
    {
        using namespace Parameters;
        std::cout << "A long list is searched by typing (Story 7.10)" << std::endl;
        {
            // The filter rule and the text line, by themselves.
            const juce::StringArray names { "Bass_E2", "VSCO Strings", "String Machine", "CH_01", "Organ" };
            const juce::StringArray& utf = names;
            juce::String line;
            bool ok = rack::searchMatches (utf, "str") == juce::Array<int> { 1, 2 } && rack::searchMatches (utf, "").size() == 5
                   && rack::searchMatches (utf, "01") == juce::Array<int> { 3 } && rack::searchMatches (utf, "zzz").isEmpty();
            ok = ok && rack::searchTextKey (line, juce::KeyPress ('s', {}, 's')) && rack::searchTextKey (line, juce::KeyPress ('1', {}, '1')) && line == "s1";
            ok = ok && rack::searchTextKey (line, juce::KeyPress (juce::KeyPress::backspaceKey)) && line == "s";
            ok = ok && rack::searchTextKey (line, juce::KeyPress (juce::KeyPress::backspaceKey)) && ! rack::searchTextKey (line, juce::KeyPress (juce::KeyPress::backspaceKey)) && line.isEmpty();
            ok = ok && ! rack::searchTextKey (line, juce::KeyPress (juce::KeyPress::upKey)) && ! rack::searchTextKey (line, juce::KeyPress ('a', juce::ModifierKeys::ctrlModifier, 1));
            expect (ok, "the filter keeps the items that contain the text, case ignored, anywhere in the name; letters and digits go into the line, Backspace takes one back and stops at the empty line");
        }

        rack::SearchCombo::menusSuppressedForTest() = true;   // a short list would open a desktop menu
        EditorRig e ({ "sampler", "filter" });
        e.tick (3);
        auto comboOf = [&e] (const juce::String& module, const juce::String& caption) -> rack::SearchCombo*
        {
            return dynamic_cast<rack::SearchCombo*> (e.control (module, caption).widget);
        };
        auto* set = comboOf ("sampler", "SET");
        auto* type = comboOf ("filter", "TYPE");
        const int n = set != nullptr ? set->getNumItems() : 0;
        expect (set != nullptr && type != nullptr && n >= rack::SearchCombo::kSearchFrom && type->getNumItems() < rack::SearchCombo::kSearchFrom,
                ("SAMPLER SET lists " + juce::String (n) + " entries and FILTER TYPE " + juce::String (type != nullptr ? type->getNumItems() : 0) + " - one long list and one short one to open").toRawUTF8());
        if (set == nullptr || type == nullptr || n < rack::SearchCombo::kSearchFrom)
        {
            rack::SearchCombo::menusSuppressedForTest() = false;
            return;
        }
        auto raw = [&e] (const char* id) { return juce::roundToInt (e.p().getAPVTS().getRawParameterValue (id)->load()); };
        auto list = [] { return rack::SearchList::current(); };

        type->showPopup();
        const bool shortWentToMenu = type->lastOpened == rack::SearchCombo::Opened::Menu && list() == nullptr;
        set->showPopup();
        EditorDriver::pump();
        const bool longWentToSearch = set->lastOpened == rack::SearchCombo::Opened::Search && list() != nullptr;
        expect (shortWentToMenu && longWentToSearch, "a list of up to 12 items opens the plain menu, a longer one the search list");
        if (list() == nullptr) { rack::SearchCombo::menusSuppressedForTest() = false; return; }

        // Inside the editor, all entries shown, the current one marked.
        const int before = raw (ID::samplerSet);
        expect (e.editor->getLocalBounds().contains (list()->getBounds()) && list()->shownItems().size() == n
                && list()->markedItem() == set->getSelectedItemIndex() && ! list()->keysArrived(),
                "the open list lies inside the editor, shows every entry, marks the current one, and shows no caret before a key arrives");

        // Typing: a text from the middle of a name that is not the current one. Letters play no note, digits switch no layer.
        int target = (set->getSelectedItemIndex() + n / 2) % n;
        juce::String name = set->getItemText (target), needle = name.substring (juce::jmax (0, name.length() / 2 - 2)).substring (0, 3).toLowerCase();
        const float focusBefore = e.p().getAPVTS().getRawParameterValue (ID::layerFocus)->load();
        for (int i = 0; i < needle.length(); ++i)
            e.tap ((int) needle[i], needle[i]);   // the key code the note keys are read by
        e.tap ('2', '2');   // would switch to layer B on the editor
        e.tick (2);
        const int notesWhileTyping = e.notesHeld();
        const bool digitStayed = list() != nullptr && list()->text() == needle + "2"
                              && e.p().getAPVTS().getRawParameterValue (ID::layerFocus)->load() == focusBefore;
        e.tap (juce::KeyPress::backspaceKey);
        bool narrowed = list() != nullptr && list()->text() == needle;
        if (narrowed)
        {
            const auto shown = list()->shownItems();
            narrowed = shown.size() >= 1 && shown.size() < n && shown.contains (name);
            for (const auto& sName : shown) narrowed = narrowed && sName.containsIgnoreCase (needle);
        }
        expect (narrowed && digitStayed && notesWhileTyping == 0,
                ("typing '" + needle + "' leaves only the entries that contain it; the letters play no note (" + juce::String (notesWhileTyping)
                 + " held) and a digit goes into the line instead of switching the layer").toRawUTF8());

        // Esc ends the filter; a second Esc closes without a change, and the box opens again.
        e.tap (juce::KeyPress::escapeKey);
        const bool cleared = list() != nullptr && list()->text().isEmpty() && list()->shownItems().size() == n;
        e.tap (juce::KeyPress::escapeKey);
        EditorDriver::pump();
        const bool closed = list() == nullptr && raw (ID::samplerSet) == before;
        set->showPopup();
        EditorDriver::pump();
        expect (cleared && closed && list() != nullptr,
                "Esc with text clears the line and brings every entry back; Esc again closes without a change; the box opens again");

        // Enter on no match changes nothing; Enter on the marked entry picks it - by its value.
        if (list() != nullptr)
        {
            for (const char ch : { 'q', 'q', 'q', 'x', 'x' }) e.tap ((int) ch, (juce::juce_wchar) ch);
            const bool none = list() != nullptr && list()->shownItems().isEmpty() && list()->markedItem() < 0;
            e.tap (juce::KeyPress::returnKey);
            const bool stillOpen = list() != nullptr && raw (ID::samplerSet) == before;
            e.tap (juce::KeyPress::escapeKey);
            for (int i = 0; i < needle.length(); ++i)
                e.tap ((int) needle[i], needle[i]);   // the key code the note keys are read by
            // down to the wanted entry, then Enter
            for (int i = 0; i < n && list() != nullptr && list()->markedItem() != target; ++i) e.tap (juce::KeyPress::downKey);
            const bool marked = list() != nullptr && list()->markedItem() == target;
            e.tap (juce::KeyPress::returnKey);
            EditorDriver::pump();
            e.tick (2);
            expect (none && stillOpen && marked && list() == nullptr && raw (ID::samplerSet) == target && set->getText() == name,
                    ("Enter on 'no match' changes nothing; Down and Enter pick the marked entry: SET is '" + set->getText() + "' (wanted '" + name + "')").toRawUTF8());
        }

        // After closing a letter key plays its note again.
        e.keyDown ('a', 'a');
        e.tick (2);
        const int held = e.notesHeld();
        e.keyUp ('a');
        e.tick (2);
        set->showPopup();
        EditorDriver::pump();
        const bool third = list() != nullptr;
        if (third) { e.tap (juce::KeyPress::escapeKey); EditorDriver::pump(); }
        expect (held == 1 && e.notesHeld() == 0 && third && list() == nullptr,
                "with the list closed a letter key plays its note again, and the box opens a third time (after a pick)");
        rack::SearchCombo::menusSuppressedForTest() = false;

        // MODULES: the same filter over its rows.
        {
            const auto probe = e.editor->modulesFilterForTest ("cho", "CHORUS");
            bool onlyChorus = probe.narrowed.size() >= 2 && probe.narrowed.size() < probe.allRows;
            int modulesShown = 0;
            for (const auto& t : probe.narrowed)
                if (! t.startsWith ("[")) { ++modulesShown; onlyChorus = onlyChorus && t.containsIgnoreCase ("cho"); }
            expect (onlyChorus && modulesShown >= 1 && probe.narrowed.contains ("CHORUS") && probe.afterEsc == probe.allRows,
                    ("MODULES: 'cho' typed leaves the rows whose title contains it under their zone header (" + probe.narrowed.joinIntoString (", ")
                     + "); Esc brings all " + juce::String (probe.allRows) + " rows back").toRawUTF8());
            expect (probe.toggled && probe.orderKeptWhileFiltered && probe.dragMovesWhenEmpty,
                    "MODULES: a checkbox in the narrowed list shows / hides its module; a drag while filtered leaves the order alone, a drag in the whole list moves the row");
        }
    }

    void editorScaleChecks()
    {
        using namespace Parameters;
        using Zone = rack::Rack::Zone;
        std::cout << "One fixed scale (7.9)" << std::endl;
        const int rackW = 1896;
        const juce::Rectangle<int> lowScreen { 0, 0, 2560, 1392 };
        auto settle = [] (EditorRig& e) { EditorDriver::pump (60); e.tick(); e.tick(); };
        auto is = [] (double a, double b) { return std::abs (a - b) < 0.0005; };
        auto file = [] { return PresetIO::settingsFile(); };
        auto key = [] { return PresetIO::getSetting ("UiScale"); };

        // The key's forms and the start values, from numbers.
        {
            auto rd = [] (const char* t) { return SynthyEditor::readUiScale (t); };
            const bool forms = is (rd ("0.8"), 0.8) && is (rd ("0,8"), 0.8) && is (rd (" 0.65 "), 0.65) && is (rd ("1.0"), 1.0) && is (rd ("0.2"), 0.5) && is (rd ("3"), 1.0)
                            && rd ("") == 0.0 && rd ("big") == 0.0 && rd ("0") == 0.0 && rd ("-1") == 0.0;
            auto st = [] (double d) { return SynthyEditor::startUiScale (d); };
            const bool starts = is (st (1.0), 1.0) && is (st (1.25), 0.96) && is (st (1.5), 0.8) && is (st (2.0), 0.6) && is (st (2.5), 0.5);
            expect (forms && starts, "UiScale reads as 0.8 from '0.8' and '0,8', is clamped to 0.5 .. 1.0, and is missing where it is no number; the start value is 1.0 / 0.96 / 0.8 / 0.6 / 0.5 at 100 / 125 / 150 / 200 / 250 %");
        }

        // The scale and the width do not know what the rack shows.
        {
            RigDisplay low (lowScreen, 1.5);
            EditorRig e;
            settle (e);
            juce::StringArray moved;
            auto same = [&] (const char* what) { if (! is (e.editor->fitScaleForTest(), 0.8) || e.editor->getWidth() != 1920) moved.add (what); };
            same ("the default rack");
            const int defaultRack = e.rack().preferredHeight (rackW);
            auto* clip = e.editor->rackScrollerForTest();
            const int roll0 = clip != nullptr ? clip->maxOffset() : -1;
            for (auto z : e.rack().zones()) e.rack().setZoneVisible (z, true);
            settle (e); same ("every module shown");
            const int fullRack = e.rack().preferredHeight (rackW);
            for (const float focus : { 1.0f, 2.0f, 0.0f }) { setParam (e.p(), ID::layerFocus, focus); settle (e); same ("a view switch"); }
            e.rack().setZoneFolded (Zone::Generators, true); settle (e); same ("a zone folded");
            e.rack().setZoneFolded (Zone::Generators, false); settle (e);
            e.click (e.ownButton ("RESET")); settle (e); same ("RESET");
            e.editor->hideInactiveModules(); settle (e); same ("the double-click on MODULES");
            const int tidyRack = e.rack().preferredHeight (rackW);
            expect (moved.isEmpty() && key().isEmpty() && ! PresetIO::hasSetting ("UiScale"),
                    (juce::String ("on 2560 x 1392 at 150 % the scale is 0.8 and the editor 1920 wide with the default rack (") + juce::String (defaultRack) + " px of 1531, "
                     + (roll0 > 0 ? juce::String (roll0) + " to roll" : juce::String ("fits")) + "), every module shown (" + juce::String (fullRack) + "), in A / B / A+B, a zone folded, after RESET and after the double-click on MODULES ("
                     + juce::String (tidyRack) + ")" + (moved.isEmpty() ? juce::String() : " (FAILED: " + moved.joinIntoString (", ") + ")") + "; JASS writes no UiScale by itself").toRawUTF8());
        }

        // Settings.json: the forms, the key kept, read once; a file that does not parse is left alone.
        {
            EditorRig e;   // roomy display at 100 %: the start value is 1.0
            const bool start = is (e.editor->fitScaleForTest(), 1.0);
            file().replaceWithText ("{\"UiScale\": \"0,8\"}");
            e.rebuildEditor();
            const bool comma = is (e.editor->fitScaleForTest(), 0.8);
            file().replaceWithText ("{\"UiScale\": 0.7}");
            e.rebuildEditor();
            const bool bare = is (e.editor->fitScaleForTest(), 0.7);
            e.rack().setZoneFolded (Zone::Processing, true); settle (e);            // another setting is written
            const bool kept = is (SynthyEditor::readUiScale (key()), 0.7) && PresetIO::getSetting ("FoldedZones").isNotEmpty();
            file().replaceWithText ("{\"UiScale\": \"0.9\"}");
            settle (e);
            const bool once = is (e.editor->fitScaleForTest(), 0.7);
            file().replaceWithText ("{\"UiScale\": \"3\"}");
            e.rebuildEditor();
            const bool clamped = is (e.editor->fitScaleForTest(), 1.0);
            expect (start && comma && bare && kept && once && clamped,
                    (juce::String ("Settings.json: without the key the start value") + (start ? "" : " (FAILED)") + ", '0,8' as a string" + (comma ? "" : " (FAILED)") + " and 0.7 as a number are taken"
                     + (bare ? "" : " (FAILED)") + ", the key survives the write of another setting" + (kept ? "" : " (FAILED)") + ", a change of the file under a running editor is not read"
                     + (once ? "" : " (FAILED)") + ", 3 is clamped to 1.0" + (clamped ? "" : " (FAILED)")).toRawUTF8());

            const juce::String broken = "{\"UiScale\": 0,8, \"Keyboards\": \"mine\"}";
            file().replaceWithText (broken);
            e.rebuildEditor();
            const bool startAgain = is (e.editor->fitScaleForTest(), 1.0);
            e.rack().setZoneFolded (Zone::Modulation, true); settle (e);
            e.click (e.ownButton ("<<")); settle (e);
            const bool applied = is (e.editor->fitScaleForTest(), 0.9);
            e.rebuildEditor();
            expect (startAgain && applied && file().loadFileAsString() == broken,
                    "a Settings.json that does not parse (a bare 0,8) is left as it is by a fold, a click on << and a rebuilt editor; the editor starts with the start value and the click holds for the run");
            file().deleteFile();
        }

        // The display: the width caps the scale; a move leaves the scale and takes the cap along.
        {
            RigDisplay narrow ({ 0, 0, 1500, 3000 }, 1.0);
            EditorRig e;
            const bool capped = is (e.editor->fitScaleForTest(), 1500.0 / 1920.0) && e.editor->scaleReadoutForTest() == "0.78";
            auto* up = e.ownButton (">>");
            const bool upOff = up != nullptr && ! up->isEnabled();
            SynthyEditor::setDisplayForTest (RigDisplay::roomy(), 1.0);
            settle (e);
            const bool back = is (e.editor->fitScaleForTest(), 1.0) && e.editor->scaleReadoutForTest() == "1.0";
            expect (capped && upOff && back, (juce::String ("a display 1500 wide: the scale is the width's (0.78 in the readout)") + (capped ? "" : " (FAILED)") + " and >> is off" + (upOff ? "" : " (FAILED)")
                                              + "; moved to a wide display the wish (1.0) is back" + (back ? "" : " (FAILED)")).toRawUTF8());
        }
        {
            RigDisplay low (lowScreen, 1.5);
            EditorRig e;
            for (auto z : e.rack().zones()) e.rack().setZoneVisible (z, true);
            settle (e);
            const int h0 = e.editor->getHeight();
            SynthyEditor::setDisplayForTest (RigDisplay::roomy(), 1.0);
            settle (e);
            expect (is (e.editor->fitScaleForTest(), 0.8) && e.editor->getHeight() > h0 && ! e.editor->rackScrollerForTest()->scrolls(),
                    (juce::String ("moved from 150 % to a roomy display at 100 %: the scale stands at 0.8 (the start value there would be 1.0), the height the display gives follows (")
                     + juce::String (h0) + " -> " + juce::String (e.editor->getHeight()) + ")").toRawUTF8());
        }

        // The floor: a low rack leaves no room; the help opens inside the lowest editor.
        {
            EditorRig e;
            e.rack().setModuleVisible ("spectrum", false); e.rack().setModuleVisible ("oscilloscope", false);
            settle (e);
            if (e.rack().preferredHeight (rackW) + 96 >= 1015) { e.rack().setZoneFolded (Zone::Processing, true); settle (e); }
            const int lowRack = e.rack().preferredHeight (rackW);
            const bool tight = lowRack + 96 < 1015 && lowRack + 96 > SynthyEditor::kMinDesignH && e.editor->getHeight() == lowRack + 96;
            for (auto z : e.rack().zones()) e.rack().setZoneFolded (z, true);
            settle (e);
            const bool floor = e.editor->getHeight() == SynthyEditor::kMinDesignH;
            juce::StringArray out;
            for (const double sc : { 1.0, 0.5 })
            {
                file().replaceWithText ("{\"UiScale\": \"" + juce::String (sc, 1) + "\", \"FoldedZones\": \"" + PresetIO::getSetting ("FoldedZones") + "\"}");
                e.rebuildEditor(); settle (e);
                const auto help = e.editor->helpBoundsForTest ("keyboard");
                if (! is (e.editor->fitScaleForTest(), sc) || help.isEmpty() || ! e.editor->getLocalBounds().contains (help))
                    out.add (juce::String (sc, 1) + ": " + help.toString() + " in " + e.editor->getLocalBounds().toString());
            }
            expect (tight && floor && out.isEmpty(),
                    (juce::String ("a rack of ") + juce::String (lowRack) + " px: the editor is as high as it needs (" + juce::String (lowRack + 96) + ", the floor was 1015)" + (tight ? "" : " (FAILED)")
                     + "; every zone folded: " + juce::String (SynthyEditor::kMinDesignH) + (floor ? "" : " (FAILED)") + ", and KEYBOARD's help opens inside it at the scales 1.0 and 0.5"
                     + (out.isEmpty() ? juce::String() : " (FAILED: " + out.joinIntoString ("; ") + ")")).toRawUTF8());
            file().deleteFile();
        }

        // The scale buttons.
        {
            RigDisplay low (lowScreen, 1.5);
            EditorRig e;
            settle (e);
            juce::StringArray wrong;
            auto at = [&] (double want, const char* readout, const char* what)
            {
                settle (e);
                const int winW = e.editor->getTopLevelComponent()->getWidth();
                if (! is (e.editor->fitScaleForTest(), want) || e.editor->scaleReadoutForTest() != readout || ! is (SynthyEditor::readUiScale (key()), want)
                    || std::abs (winW - 1920.0 * want) > 1.5)
                    wrong.add (juce::String (what) + ": scale " + juce::String (e.editor->fitScaleForTest(), 3) + ", readout " + e.editor->scaleReadoutForTest() + ", file '" + key() + "', window " + juce::String (winW));
            };
            auto* up = e.ownButton (">>"); auto* down = e.ownButton ("<<");
            if (up == nullptr || down == nullptr) { expect (false, "7.9: the scale buttons are in the header"); return; }
            const bool start = e.editor->scaleReadoutForTest() == "0.8" && key().isEmpty() && up->isEnabled() && down->isEnabled();
            e.click (up); at (0.9, "0.9", ">> from 0.8");
            e.click (up); at (1.0, "1.0", ">> from 0.9");
            const bool upEnds = ! up->isEnabled();
            e.click (up); at (1.0, "1.0", ">> at 1.0");
            for (const auto& [want, text] : std::vector<std::pair<double, const char*>> { { 0.9, "0.9" }, { 0.8, "0.8" }, { 0.7, "0.7" }, { 0.6, "0.6" } })
            { e.click (down); at (want, text, "<<"); }
            const bool downEnds = ! down->isEnabled();
            e.click (down); at (0.6, "0.6", "<< at 0.6");
            e.rebuildEditor();
            at (0.6, "0.6", "an editor built anew");
            // No two of the header's controls on top of each other, all inside the header row.
            juce::StringArray lay;
            const auto controls = e.editor->headerControlsForTest();
            const juce::Rectangle<int> header (12, 12, 1896, 64);
            for (size_t i = 0; i < controls.size(); ++i)
            {
                if (! controls[i]->isVisible()) continue;
                if (! header.contains (controls[i]->getBounds())) lay.add ("outside: " + controls[i]->getBounds().toString());
                for (size_t j = i + 1; j < controls.size(); ++j)
                    if (controls[j]->isVisible() && controls[i]->getBounds().intersects (controls[j]->getBounds()))
                        lay.add (controls[i]->getBounds().toString() + " on " + controls[j]->getBounds().toString());
            }
            const bool tips = e.ownButton ("<<")->getTooltip().isNotEmpty() && e.ownButton (">>")->getTooltip().isNotEmpty() && ! e.ownButton ("<<")->getWantsKeyboardFocus();
            file().deleteFile();
            expect (start && upEnds && downEnds && wrong.isEmpty() && lay.isEmpty() && tips,
                    (juce::String ("the scale buttons: >> goes 0.8 - 0.9 - 1.0 and is then off, << down to 0.6 and is then off; each click moves the scale, the readout, the window's width and Settings.json at once, and an editor built anew comes up with it")
                     + (wrong.isEmpty() ? juce::String() : " (FAILED: " + wrong.joinIntoString ("; ") + ")") + "; the header's controls lie inside the row and none on another"
                     + (lay.isEmpty() ? juce::String() : " (FAILED: " + lay.joinIntoString ("; ") + ")")).toRawUTF8());
        }
        {
            RigDisplay wide ({ 0, 0, 3000, 2400 }, 1.25);   // start value 0.96
            EditorRig e;
            const bool start = is (e.editor->fitScaleForTest(), 0.96) && e.editor->scaleReadoutForTest() == "0.96";
            e.click (e.ownButton ("<<")); settle (e);
            const bool down = is (e.editor->fitScaleForTest(), 0.9);
            file().deleteFile();
            e.rebuildEditor();
            e.click (e.ownButton (">>")); settle (e);
            expect (start && down && is (e.editor->fitScaleForTest(), 1.0), "from a start value of 0.96 (125 %) << gives 0.9 and >> gives 1.0");
            file().deleteFile();
        }
    }

    // Story 7.8: a zone folds to its header.
    void editorFoldChecks()
    {
        using namespace Parameters;
        using CP = ControllerProfiles;
        using SP = SynthyProcessor;
        using Zone = rack::Rack::Zone;
        std::cout << "A zone folds to its header (7.8)" << std::endl;
        const int rackW = 1896;
        const auto minilab = shippedProfile ("MiniLab 3");
        auto settle = [] (EditorRig& e) { EditorDriver::pump (60); e.tick(); e.tick(); };
        auto showAll = [&settle] (EditorRig& e) { for (auto z : e.rack().zones()) e.rack().setZoneVisible (z, true); settle (e); };
        auto setting = [] { return PresetIO::getSetting ("FoldedZones"); };
        auto params = [] (EditorRig& e) { std::vector<float> v; for (auto* p : e.p().getParameters()) v.push_back (p->getValue()); return v; };
        auto layoutProp = [] (EditorRig& e) { return e.p().getAPVTS().state.getProperty (rack::Rack::kLayoutStateProp).toString(); };
        auto frameBounds = [] (EditorRig& e)
        {
            juce::String s;
            for (const auto& f : e.rack().shownFramesInReadingOrder()) s << f.entryId << (f.layerB ? "B" : "A") << f.frame->getBounds().toString() << ";";
            return s;
        };
        auto inZone = [] (EditorRig& e, Zone z, const juce::String& id)
        {
            for (const auto& m : e.rack().modulesInZone (z)) if (m.id == id) return true;
            return false;
        };
        auto anyShowing = [&inZone] (EditorRig& e, Zone z)
        {
            for (const auto& f : e.rack().shownFramesInReadingOrder()) if (inZone (e, z, f.entryId)) return true;
            return false;
        };
        auto zoneOf = [&inZone] (EditorRig& e, const juce::String& id)
        {
            for (auto z : e.rack().zones()) if (inZone (e, z, id)) return z;
            return Zone::Generators;
        };
        auto fold = [&settle] (EditorRig& e, Zone z)
        {
            const bool clicked = e.click (e.rack().zoneFoldButton (z));
            settle (e);
            return clicked;
        };
        auto pad = [] (EditorRig& e, int note)
        {
            e.p().injectDeviceMidiForTest (0, juce::MidiMessage::noteOn (10, note, (juce::uint8) 127), 0);
            e.s.block();
            e.p().injectDeviceMidiForTest (0, juce::MidiMessage::noteOff (10, note), 0);
            e.s.block();
            e.p().pollControllersForTest();
            e.tick();
        };
        // The band's own controls, from the right: enable (where the zone has something to enable), reset, info.
        auto bandButtons = [] (EditorRig& e, juce::Rectangle<int> band)
        {
            std::vector<juce::Button*> v;
            for (auto* c : e.rack().getChildren())
                if (auto* b = dynamic_cast<juce::Button*> (c); b != nullptr && b->isShowing() && b->getButtonText().isEmpty() && band.contains (b->getBounds().getCentre()))
                    v.push_back (b);
            std::sort (v.begin(), v.end(), [] (juce::Button* a, juce::Button* b) { return a->getX() > b->getX(); });
            return v;
        };

        {
            EditorRig e ({}, &minilab);
            showAll (e);
            const auto zones = e.rack().zones();

            // 1, 2, 5: every zone folds and comes back as it was.
            juce::StringArray wrong;
            const auto p0 = params (e);
            const auto l0 = layoutProp (e);
            const double scale0 = e.editor->fitScaleForTest();
            for (size_t i = 0; i < zones.size(); ++i)
            {
                const auto z = zones[i];
                const auto name = rack::Rack::zoneName (z);
                const auto bands0 = e.rack().zoneBandsForTest();
                const auto frames0 = frameBounds (e);
                const int h0 = e.rack().preferredHeight (rackW);
                if (bands0.size() != zones.size() || ! fold (e, z)) { wrong.add (name + ": no button to click"); continue; }
                const auto bands1 = e.rack().zoneBandsForTest();
                const int next = i + 1 < zones.size() ? bands0[i + 1].getY() : h0 - rack::Rack::kPad;
                const int drop = next - bands0[i].getY() - rack::Rack::kZoneHeaderH - rack::Rack::kGutter;
                bool bandsOk = bands1.size() == bands0.size() && drop > 0;
                for (size_t j = 0; bandsOk && j < bands1.size(); ++j)
                    bandsOk = bands1[j].getY() == bands0[j].getY() - (j > i ? drop : 0);
                int shownIn = 0;
                for (const auto& m : e.rack().modulesInZone (z)) shownIn += m.visible ? 1 : 0;
                auto* count = e.rack().zoneCountLabel (z);
                auto* btn = e.rack().zoneFoldButton (z);
                auto countFits = [&] (bool de)
                {
                    e.rack().setGerman (de);
                    const auto want = juce::String (shownIn) + (de ? (shownIn == 1 ? " Modul" : " Module") : (shownIn == 1 ? " module" : " modules"));
                    const bool ok = count != nullptr && count->isShowing() && count->getText() == want
                                 && count->getWidth() >= juce::GlyphArrangement::getStringWidthInt (count->getFont(), want)
                                 && count->getX() >= btn->getRight() && count->getRight() < rackW / 2
                                 && btn->getWidth() >= 18 + juce::GlyphArrangement::getStringWidthInt (juce::Font (juce::FontOptions (15.0f, juce::Font::bold)), name);
                    e.rack().setGerman (false);
                    return ok;
                };
                if (! bandsOk)                                         wrong.add (name + ": the bands below do not move up by the zone's rows (" + juce::String (drop) + ")");
                if (e.rack().preferredHeight (rackW) != h0 - drop)     wrong.add (name + ": the height does not drop by the zone's rows");
                if (anyShowing (e, z) || ! e.rack().isZoneFolded (z))  wrong.add (name + ": a frame of the folded zone shows");
                if (e.editor->fitScaleForTest() != scale0 || e.editor->getWidth() != 1920) wrong.add (name + ": the scale or the width moved");
                if (params (e) != p0 || layoutProp (e) != l0)          wrong.add (name + ": a parameter or the layout changed");
                if (setting() != name)                                 wrong.add (name + ": Settings.json says '" + setting() + "'");
                if (! countFits (false) || ! countFits (true))         wrong.add (name + ": the count on the folded band");
                fold (e, z);
                if (frameBounds (e) != frames0 || e.rack().isZoneFolded (z) || setting().isNotEmpty() || (count != nullptr && count->isShowing())
                    || params (e) != p0 || layoutProp (e) != l0)
                    wrong.add (name + ": the second click does not bring every frame back where it was");
            }
            expect (wrong.isEmpty(), (juce::String ("each of the ") + juce::String ((int) zones.size()) + " zones folds to its band by a click on its title and comes back by a second: "
                                      "no frame of it shows, the bands below move up by its rows, worst case and scale stand, no parameter and no layout change, "
                                      "the band names its modules (EN, DE), Settings.json follows" + (wrong.isEmpty() ? juce::String() : " - " + wrong.joinIntoString ("; "))).toRawUTF8());

            // 4: the band's enable and reset on a folded zone.
            {
                const auto z = Zone::Processing;
                fold (e, z);
                auto onCount = [&e, z]
                {
                    int n = 0;
                    for (const auto& m : e.rack().modulesInZone (z))
                        if (auto* f = e.frame (m.id); f != nullptr && m.visible && f->enableParamId().isNotEmpty())
                            n += e.p().getAPVTS().getRawParameterValue (f->enableParamId())->load() > 0.5f ? 1 : 0;
                    return n;
                };
                size_t at = 0;
                for (size_t i = 0; i < zones.size(); ++i) if (zones[i] == z) at = i;
                const auto band = e.rack().zoneBandsForTest()[at];
                auto buttons = bandButtons (e, band);
                const int on0 = onCount();
                const bool three = buttons.size() == 3;
                if (three) e.click (buttons[0]);
                settle (e);
                const int onOff = onCount();
                if (three) e.click (buttons[0]);
                settle (e);
                const bool enable = (on0 == 0) != (onOff == 0) && onCount() == on0 && e.rack().isZoneFolded (z);
                if (three) e.click (buttons[1]);
                settle (e);
                const bool reset = ! e.rack().isZoneFolded (z) && setting().isEmpty();
                expect (three && enable && reset,
                        (juce::String ("on a folded PROCESSING the band's enable switches its modules and switches them back (") + juce::String (on0) + " -> " + juce::String (onOff)
                         + " -> " + juce::String (onCount()) + ")" + (enable ? "" : " (FAILED)") + ", its reset unfolds" + (reset ? "" : " (FAILED)")).toRawUTF8());
                showAll (e);
            }

            // 6: the fold is the zone's in every view.
            {
                fold (e, Zone::Modulation);
                const auto bandsA = e.rack().zoneBandsForTest();
                bool same = e.rack().isZoneFolded (Zone::Modulation);
                for (const float focus : { 1.0f, 2.0f })
                {
                    setParam (e.p(), ID::layerFocus, focus);
                    settle (e);
                    same = same && e.rack().isZoneFolded (Zone::Modulation) && ! anyShowing (e, Zone::Modulation) && e.rack().zoneBandsForTest().size() == bandsA.size();
                }
                setParam (e.p(), ID::layerFocus, 0.0f);
                settle (e);
                expect (same, "folded in A, MODULATION is folded in B and in A+B, its band there in each");
                fold (e, Zone::Modulation);
            }

            // 7: writing rests, Record unfolds, a module made visible unfolds.
            {
                const auto zs = zoneOf (e, "stepseq");
                pad (e, 44);
                const bool cursor = e.editor->stepSeqViewForTest().cursor() >= 0;
                fold (e, zs);
                const bool ends = e.editor->stepSeqViewForTest().cursor() < 0 && e.rack().isZoneFolded (zs);
                pad (e, 44);
                settle (e);
                const bool back = ! e.rack().isZoneFolded (zs) && e.editor->stepSeqViewForTest().cursor() >= 0 && e.frame ("stepseq")->isShowing() && setting().isEmpty();
                pad (e, 44);   // the recording ends
                const auto zp = zoneOf (e, "perc");
                fold (e, zp);
                const bool percFolded = e.rack().isZoneFolded (zp);
                pad (e, 46);
                settle (e);
                const bool percBack = ! e.rack().isZoneFolded (zp) && e.p().isPercRecording() && e.frame ("perc")->isShowing();
                pad (e, 46);
                pad (e, 47);
                e.rack().setModuleVisible ("chorus", false);
                settle (e);
                fold (e, Zone::Processing);
                const bool stays = e.rack().isZoneFolded (Zone::Processing);
                e.rack().setModuleVisible ("chorus", true);
                settle (e);
                const bool shownUnfolds = ! e.rack().isZoneFolded (Zone::Processing) && e.frame ("chorus")->isShowing();
                expect (cursor && ends && back && percFolded && percBack && stays && shownUnfolds,
                        (juce::String ("a STEP SEQ cursor ends when its zone folds") + (cursor && ends ? "" : " (FAILED)") + "; Record unfolds the zone and records" + (back ? "" : " (FAILED)")
                         + ", PERC's Record too" + (percFolded && percBack ? "" : " (FAILED)") + "; a module made visible in a folded zone unfolds it" + (stays && shownUnfolds ? "" : " (FAILED)")).toRawUTF8());
            }

            // 7: a preset load unfolds where it shows a module that was not shown, and only there.
            {
                DoorRecorder door;
                auto file = [] (const char* n) { return PresetIO::presetsFolder().getChildFile (n); };
                auto save = [&] (const char* n) { door.answer = file (n); e.click (e.ownButton ("SAVE")); settle (e); return file (n).withFileExtension ("jass"); };
                auto load = [&] (const juce::File& f) { door.answer = f; e.click (e.ownButton ("LOAD")); settle (e); };
                e.rack().setModuleVisible ("chorus", true);
                setParam (e.p(), e.frame ("chorus")->enableParamId(), 1.0f);
                settle (e);
                const auto with = save ("Selftest Fold With");
                e.rack().setModuleVisible ("chorus", false);
                settle (e);
                const auto without = save ("Selftest Fold Without");
                load (without);
                fold (e, Zone::Processing);
                fold (e, Zone::Modulation);
                load (without);
                const bool nothingNew = e.rack().isZoneFolded (Zone::Processing) && e.rack().isZoneFolded (Zone::Modulation);
                load (with);
                const bool unfolds = ! e.rack().isZoneFolded (Zone::Processing) && e.rack().isZoneFolded (Zone::Modulation)
                                  && e.frame ("chorus")->isShowing() && setting() == "MODULATION";
                with.deleteFile(); without.deleteFile();
                expect (with != without && nothingNew && unfolds,
                        (juce::String ("a preset load that shows nothing new leaves PROCESSING and MODULATION folded") + (nothingNew ? "" : " (FAILED)")
                         + "; one that brings CHORUS unfolds PROCESSING and leaves MODULATION" + (unfolds ? "" : " (FAILED)") + " (" + setting() + ")").toRawUTF8());
                fold (e, Zone::Modulation);
                showAll (e);
            }

            // 8: the controller.
            {
                ControllerHands hands { e, minilab, 0 };
                auto sel = [&e] { return e.p().getControllerSelection (0); };
                auto* osc1 = e.frame ("osc1");
                if (! (sel().valid && sel().entryId == "osc1")) e.hands->click (osc1->titleForTest());
                e.tick();
                const auto before = sel();
                const bool marked = before.valid && before.active && before.entryId == "osc1";
                fold (e, Zone::Generators);
                const bool markGone = e.rack().isZoneFolded (Zone::Generators) && ! sel().active && sel().entryId == "osc1";   // remembered, not drawn
                // The knobs: nothing of OSC 1 moves.
                auto oscParams = [&e, osc1]
                {
                    std::vector<float> v;
                    for (const auto& c : osc1->countableControls())
                        if (auto* p = e.p().getAPVTS().getParameter (c.paramId)) v.push_back (p->getValue());
                    return v;
                };
                const auto o0 = oscParams();
                for (int k = 0; k < 8; ++k)
                    if (const auto* c = hands.find (CP::Kind::Module, k)) { hands.turn (*c, true); hands.turn (*c, false); }
                const bool knobsRest = oscParams() == o0;
                fold (e, Zone::Generators);   // open: the mark is back where it was
                const bool backOn = sel().valid && sel().active && sel().entryId == "osc1" && sel().bank == before.bank;
                fold (e, Zone::Generators);
                // Knob 8 walks past the folded zone.
                const auto* select = hands.find (CP::Kind::Select);
                juce::StringArray visited;
                bool pastIt = select != nullptr;
                for (int i = 0, at = 0; select != nullptr && i < 60; ++i)
                {
                    at = juce::jmin (127, at + 4);
                    hands.send (*select, select->takeover == CP::Takeover::Relative ? 4 : at);
                    e.tick();
                    if (const auto s = sel(); s.valid && s.active)
                    {
                        visited.addIfNotAlreadyThere (s.entryId);
                        pastIt = pastIt && ! inZone (e, Zone::Generators, s.entryId);
                    }
                }
                fold (e, Zone::Generators);
                expect (marked && markGone && knobsRest && pastIt && visited.size() >= 3 && backOn,
                        (juce::String ("the controller: with GENERATORS folded the mark on OSC 1 is not drawn") + (marked && markGone ? "" : " (FAILED)") + ", the knobs move nothing of OSC 1"
                         + (knobsRest ? "" : " (FAILED)") + ", knob 8 walks past the zone (" + juce::String (visited.size()) + " modules visited)" + (pastIt && visited.size() >= 3 ? "" : " (FAILED)")
                         + "; unfolded, the mark is back on OSC 1 and its bank" + (backOn ? "" : " (FAILED)")).toRawUTF8());
            }

            // 10: an emptied zone, Reset layout, a state that arrives after the editor.
            {
                fold (e, Zone::Modulation);
                setParam (e.p(), ID::layerFocus, 2.0f);   // A+B: the zone is emptied in both layers - its band goes
                settle (e);
                e.rack().setZoneVisible (Zone::Modulation, false);
                settle (e);
                const bool bandGone = e.rack().zoneBandsForTest().size() == zones.size() - 1;
                e.rack().setZoneVisible (Zone::Modulation, true);
                settle (e);
                const bool open = ! e.rack().isZoneFolded (Zone::Modulation) && anyShowing (e, Zone::Modulation);
                setParam (e.p(), ID::layerFocus, 0.0f);
                settle (e);
                fold (e, Zone::Modulation);
                fold (e, Zone::Visualization);
                if (e.p().onStateReloaded) e.p().onStateReloaded (false);
                settle (e);
                const bool reloadKeeps = e.rack().isZoneFolded (Zone::Modulation) && e.rack().isZoneFolded (Zone::Visualization);
                if (e.p().onStateReloaded) e.p().onStateReloaded (true);
                settle (e);
                const bool scratchKeeps = e.rack().isZoneFolded (Zone::Visualization) && setting().contains ("VISUALIZATION");
                e.rack().resetLayout();
                settle (e);
                const bool resetOpens = ! e.rack().isZoneFolded (Zone::Modulation) && ! e.rack().isZoneFolded (Zone::Visualization) && setting().isEmpty();
                expect (bandGone && open && reloadKeeps && scratchKeeps && resetOpens,
                        (juce::String ("a folded zone emptied and filled again comes back open") + (bandGone && open ? "" : " (FAILED)") + "; a state reloaded behind the editor leaves the folds"
                         + (reloadKeeps ? "" : " (FAILED)") + ", the start without a LiveState too" + (scratchKeeps ? "" : " (FAILED)") + "; Reset layout opens every zone" + (resetOpens ? "" : " (FAILED)")).toRawUTF8());
            }
        }

        // A double-click on MODULES hides what is switched off - and nothing that plays or is exempt.
        {
            EditorRig e ({}, &minilab);
            showAll (e);
            const auto p0 = params (e);
            auto isOn = [&e] (const juce::String& id)
            {
                auto* f = e.frame (id);
                return f == nullptr || f->enableParamId().isEmpty() || e.p().getAPVTS().getRawParameterValue (f->enableParamId())->load() > 0.5f;
            };
            std::map<juce::String, bool> on;
            int offBefore = 0;
            for (auto z : e.rack().zones())
                for (const auto& m : e.rack().modulesInZone (z))
                    if (m.visible) { on[m.id] = isOn (m.id); offBefore += on[m.id] ? 0 : 1; }
            const int bandsBefore = (int) e.rack().zoneBandsForTest().size();
            const bool clicked = e.click (e.ownButton ("MODULES")) && e.click (e.ownButton ("MODULES"));   // two clicks, nothing between
            settle (e);
            EditorDriver::pump (SynthyEditor::kModulesDoubleClickMs + 150);
            const bool noPanel = ! e.editor->modulesPanelOpenForTest();
            // A zone left without a module in this view (its band stands for layer B's) is folded.
            juce::StringArray emptyOpen, foldedZones;
            for (auto z : e.rack().zones())
            {
                int shownHere = 0;
                for (const auto& m : e.rack().modulesInZone (z)) shownHere += m.visible ? 1 : 0;
                if (e.rack().isZoneFolded (z)) foldedZones.add (rack::Rack::zoneName (z));
                if (shownHere == 0 && e.rack().zoneFoldButton (z) != nullptr && e.rack().zoneFoldButton (z)->isShowing() && ! e.rack().isZoneFolded (z))
                    emptyOpen.add (rack::Rack::zoneName (z));
            }
            const bool refit = e.editor->getHeight() == juce::jmax (SynthyEditor::kMinDesignH, e.rack().preferredHeight (rackW) + 96);
            juce::StringArray wrong;
            int hidden = 0;
            for (auto z : e.rack().zones())
                for (const auto& m : e.rack().modulesInZone (z))
                {
                    if (on.count (m.id) == 0) continue;
                    const bool exempt = z == Zone::MasterBus || z == Zone::Input || e.rack().isVisualOnly (m.id);
                    if (! m.visible) ++hidden;
                    if (! m.visible && (on[m.id] || exempt)) wrong.add (m.id + " went");
                    if (m.visible && ! on[m.id] && ! exempt) wrong.add (m.id + " stayed");
                }
            expect (clicked && offBefore > 5 && hidden > 5 && wrong.isEmpty() && params (e) == p0 && noPanel && emptyOpen.isEmpty() && foldedZones.contains ("PROCESSING")
                        && (int) e.rack().zoneBandsForTest().size() == bandsBefore && refit && setting() == foldedZones.joinIntoString (","),
                    (juce::String ("a double-click on MODULES hides the modules that are switched off (") + juce::String (hidden) + " of " + juce::String ((int) on.size())
                     + " shown), none that is on, none of MASTER BUS, INPUT or the displays, and moves no parameter"
                     + (wrong.isEmpty() ? juce::String() : " - " + wrong.joinIntoString (", ")) + "; no panel opens" + (noPanel ? "" : " (FAILED)")
                     + "; a zone left empty in this view is folded (" + foldedZones.joinIntoString (", ") + ")" + (emptyOpen.isEmpty() ? juce::String() : " (FAILED: " + emptyOpen.joinIntoString (", ") + ")")
                     + " and the editor is as high as what is left (" + juce::String (e.editor->getHeight()) + ")" + (refit ? "" : " (FAILED)")).toRawUTF8());
        }

        // A zone is as high as what it shows, and the window is as high as the rack - no room under KEYBOARD.
        {
            EditorRig e;
            auto need = [&e, rackW] { return juce::jmax (SynthyEditor::kMinDesignH, e.rack().preferredHeight (rackW) + 96); };
            for (auto z : e.rack().zones()) e.rack().setZoneVisible (z, true);
            settle (e);
            // Tight: every band follows the lowest frame of the zone above it by one gutter.
            juce::StringArray gaps;
            const auto bands = e.rack().zoneBandsForTest();
            for (size_t i = 1; i < bands.size(); ++i)
            {
                int lowest = bands[i - 1].getBottom();
                for (const auto& f : e.rack().shownFramesInReadingOrder())
                    if (f.frame->getY() > bands[i - 1].getY() && f.frame->getY() < bands[i].getY()) lowest = juce::jmax (lowest, f.frame->getBottom());
                if (bands[i].getY() - lowest != rack::Rack::kGutter) gaps.add (juce::String ((int) i) + ": " + juce::String (bands[i].getY() - lowest));
            }
            const int h0 = e.editor->getHeight();
            const bool fits0 = h0 == need();
            // A display unfolded: the window grows with the rack. Folded again: it comes back.
            juce::Button* fold = nullptr;
            for (const auto& f : e.rack().shownFramesInReadingOrder())
                if (auto* b = f.frame->collapseButtonForTest(); b != nullptr && ! b->getToggleState() && fold == nullptr) fold = b;
            if (fold == nullptr) { expect (false, "7.8: a folded display is there"); return; }
            e.click (fold); settle (e);
            const int h1 = e.editor->getHeight();
            const bool grows = h1 == need() && h1 >= h0;
            e.click (fold); settle (e);
            const int h2 = e.editor->getHeight();
            const bool stays = h2 == h0 && h2 == need() && h1 > h0;
            // A view switch: the window is as high as the view needs, there and back.
            e.rack().setModuleVisible ("modmatrix", false); settle (e);   // gone from A, there in B: the views differ
            const int hA = e.editor->getHeight();
            setParam (e.p(), ID::layerFocus, 1.0f); settle (e);
            const int hB = e.editor->getHeight();
            const bool fitsB = hB == need();
            setParam (e.p(), ID::layerFocus, 0.0f); settle (e);
            const bool views = fitsB && hB != hA && e.editor->getHeight() == hA && hA == need();
            // A layout change brings it down to what is left.
            e.rack().setModuleVisible ("spectrum", false); settle (e);
            e.rack().setModuleVisible ("oscilloscope", false); settle (e);
            const bool shrinks = e.editor->getHeight() == need() && e.editor->getHeight() < hA;
            expect (gaps.isEmpty() && fits0 && grows && stays && views && shrinks,
                    (juce::String ("a zone is as high as what it shows - every band one gutter below the zone above") + (gaps.isEmpty() ? juce::String() : " (FAILED: " + gaps.joinIntoString (", ") + ")")
                     + "; the window grows when a display unfolds (" + juce::String (h0) + " -> " + juce::String (h1) + ")" + (fits0 && grows ? "" : " (FAILED)") + ", comes back when it folds (" + juce::String (h2) + ")"
                     + (stays ? "" : " (FAILED)") + ", is as high as each view needs (A " + juce::String (hA) + ", B " + juce::String (hB) + ")" + (views ? "" : " (FAILED)") + ", and follows a layout change ("
                     + juce::String (e.editor->getHeight()) + ")" + (shrinks ? "" : " (FAILED)")).toRawUTF8());
        }

        // 3: the sound does not know the fold.
        {
            auto render = [&] (bool folded)
            {
                EditorRig e ({}, &minilab);
                if (folded) { fold (e, Zone::Generators); fold (e, Zone::Processing); fold (e, Zone::Modulation); }
                e.p().getKeyboardState().noteOn (1, 57, 0.8f);
                double sum = 0.0;
                for (int b = 0; b < 60; ++b)
                {
                    e.s.block();
                    if (b % 10 == 0) e.tick();
                    for (int ch = 0; ch < e.s.buf.getNumChannels(); ++ch)
                        for (int i = 0; i < e.s.buf.getNumSamples(); ++i)
                            sum += std::abs ((double) e.s.buf.getSample (ch, i));
                }
                e.p().getKeyboardState().noteOff (1, 57, 0.0f);
                return std::make_pair (sum, folded ? e.rack().isZoneFolded (Zone::Generators) : true);
            };
            const auto open = render (false);
            const auto shut = render (true);
            expect (open.first > 1.0 && shut.second && std::abs (open.first - shut.first) <= 1.0e-6 * open.first,
                    (juce::String ("a note with GENERATORS, MODULATION and PROCESSING folded sounds as with all open (") + juce::String (open.first, 4) + " / " + juce::String (shut.first, 4) + ")").toRawUTF8());
        }

        // 9: on a low display folding makes the rack fit - 7.7's bar goes, the scale stands.
        {
            RigDisplay small ({ 0, 0, 2560, 1392 }, 1.5);
            EditorRig e ({}, &minilab);
            showAll (e);
            auto* clip = e.editor->rackScrollerForTest();
            const bool bar = clip != nullptr && clip->barShown();
            const double scale = e.editor->fitScaleForTest();
            e.rack().setZoneFolded (Zone::Generators, true);
            e.rack().setZoneFolded (Zone::Modulation, true);
            e.rack().setZoneFolded (Zone::Processing, true);
            settle (e);
            const bool fits = clip != nullptr && ! clip->barShown() && clip->offset() == 0 && e.editor->fitScaleForTest() == scale;
            expect (bar && fits, (juce::String ("every module shown on 2560 x 1392 at 150 %: three zones folded, the rack fits and the bar is gone, the scale stands (")
                                  + juce::String (scale, 3) + ")").toRawUTF8());
        }

        // 1a: INPUT folds only while a keyboard device is there.
        {
            EditorRig e;   // no device
            auto* btn = e.rack().zoneFoldButton (Zone::Input);
            const bool disabled = btn != nullptr && btn->isShowing() && ! btn->isEnabled();
            fold (e, Zone::Input);
            const bool refused = ! e.rack().isZoneFolded (Zone::Input) && setting().isEmpty();
            e.p().setDeviceRowForTest (0, &minilab, SP::kFollow, "Minilab3 MIDI");
            settle (e);
            const bool enabled = btn != nullptr && btn->isEnabled();
            e.tap (juce::KeyPress::returnKey);
            const bool holdOn = e.p().isHoldOn();
            fold (e, Zone::Input);
            auto* kb = e.frame ("keyboard");
            const bool folded = e.rack().isZoneFolded (Zone::Input) && kb != nullptr && ! kb->isShowing() && setting() == "INPUT";
            const bool holdEnds = ! e.p().isHoldOn();
            e.tap (juce::KeyPress::returnKey);
            const bool noHold = ! e.p().isHoldOn();
            // The computer's keys still work: 2 and 1 pick the layer, a note key plays.
            auto focus = [&e] { return juce::roundToInt (e.p().getAPVTS().getRawParameterValue (ID::layerFocus)->load()); };
            e.tap ('2', '2'); settle (e);                           // 2 adds B: A+B
            const int f2 = focus();
            e.tap ('1', '1'); e.tap ('1', '1'); settle (e);         // 1 1: A alone
            const int f1 = focus();
            e.keyDown ('a', 'a');
            const int held = e.notesHeld();
            e.keyUp ('a');
            const bool keys = f2 == 2 && f1 == 0 && held == 1 && e.notesHeld() == 0;
            // The device goes: INPUT opens for good.
            e.p().releaseDeviceForTest (0);
            e.s.block();
            e.p().releaseDeviceForTest (-1);
            settle (e);
            const bool opens = ! e.rack().isZoneFolded (Zone::Input) && ! e.rack().foldWished (Zone::Input) && kb->isShowing() && ! btn->isEnabled() && setting().isEmpty();
            e.keyDown ('a', 'a');
            const int heldOpen = e.notesHeld();
            e.keyUp ('a');
            expect (disabled && refused && enabled && holdOn && folded && holdEnds && noHold && keys && opens && heldOpen == 1,
                    (juce::String ("INPUT: without a keyboard device its fold button is disabled and folds nothing") + (disabled && refused ? "" : " (FAILED)") + "; with one it folds"
                     + (enabled && folded ? "" : " (FAILED)") + ", HOLD ends and Enter switches none on" + (holdOn && holdEnds && noHold ? "" : " (FAILED)")
                     + ", keys 2 / 1 and a note key still work (" + juce::String (f2) + juce::String (f1) + " " + juce::String (held) + ")" + (keys ? "" : " (FAILED)")
                     + "; the device gone, INPUT is open, the wish dropped, and the keys play again (" + juce::String (heldOpen) + ")" + (opens && heldOpen == 1 ? "" : " (FAILED)")).toRawUTF8());
        }

        // 1b: persisted - an editor built anew comes up as left; INPUT's wish waits for its device.
        {
            EditorRig e;
            fold (e, Zone::Processing);
            const bool written = setting() == "PROCESSING";
            PresetIO::setSetting ("FoldedZones", "PROCESSING,INPUT,NO SUCH ZONE");
            e.rebuildEditor();
            settle (e);
            const bool asLeft = e.rack().isZoneFolded (Zone::Processing) && ! e.rack().isZoneFolded (Zone::Generators)
                             && ! e.rack().isZoneFolded (Zone::Input) && e.rack().foldWished (Zone::Input) && e.frame ("keyboard")->isShowing();
            e.p().setDeviceRowForTest (0, &minilab, SP::kFollow, "Minilab3 MIDI");
            settle (e);
            const bool inputFolds = e.rack().isZoneFolded (Zone::Input) && ! e.frame ("keyboard")->isShowing();
            const bool notInState = ! e.p().getAPVTS().state.toXmlString().contains ("FoldedZones") && ! layoutProp (e).contains ("INPUT\":true");
            // The same start with HOLD on when the device comes: INPUT stays open, the wish is dropped.
            e.p().releaseDeviceForTest (0);
            e.s.block();
            e.p().releaseDeviceForTest (-1);
            settle (e);
            PresetIO::setSetting ("FoldedZones", "INPUT");
            e.rebuildEditor();
            settle (e);
            e.tap (juce::KeyPress::returnKey);
            const bool holdOn = e.p().isHoldOn();
            e.p().setDeviceRowForTest (0, &minilab, SP::kFollow, "Minilab3 MIDI");
            settle (e);
            const bool holdStays = e.p().isHoldOn() && ! e.rack().isZoneFolded (Zone::Input) && ! e.rack().foldWished (Zone::Input) && setting().isEmpty();
            e.tap (juce::KeyPress::returnKey);
            expect (written && asLeft && inputFolds && notInState && holdOn && holdStays,
                    (juce::String ("persisted: a fold is in Settings.json") + (written ? "" : " (FAILED)") + ", an editor built anew comes up with PROCESSING folded and INPUT open while no device is there"
                     + (asLeft ? "" : " (FAILED)") + ", the device come, INPUT folds" + (inputFolds ? "" : " (FAILED)") + "; no state carries the fold"
                     + "; a device that comes while HOLD is on folds nothing and the wish is dropped" + (holdOn && holdStays ? "" : " (FAILED)")).toRawUTF8());
        }
    }

    void editorControllerChecks()
    {
        using namespace Parameters;
        using CP = ControllerProfiles;
        using SP = SynthyProcessor;
        std::cout << "The controller's knobs on the marked module, through the editor (9.6)" << std::endl;
        const auto minilab = shippedProfile ("MiniLab 3");
        const auto mpk = shippedProfile ("MPK Mini IV");
        if (minilab.name.isEmpty() || mpk.name.isEmpty()) { expect (false, "controller knobs: the MiniLab 3 and MPK Mini IV profiles are shipped"); return; }

        for (const auto* profile : { &minilab, &mpk })
        {
            EditorRig e ({}, profile, profile == &mpk ? "MPK mini IV DAW Port" : "Minilab3 MIDI");
            ControllerHands hands { e, *profile, 0 };
            juce::StringArray wrong;
            int frames[3] = { 0, 0, 0 }, banked = 0, knobTurns = 0, unseen = 0, pills = 0, twoPills = 0;
            const char* viewNames[] = { "A", "B", "A+B" };
            juce::StringArray instrumentBanked;   // one frame for both layers and more than one bank: both pills can be on it
            auto view = [&e] (int focus)
            {
                setParam (e.p(), ID::layerFocus, (float) focus);
                e.tick();
                for (auto zone : e.rack().zones())                 // every module, also those the default rack hides
                    e.rack().setZoneVisible (zone, true);
                EditorDriver::pump (120);
                e.tick();
            };
            auto banksOf = [] (rack::ModuleFrame& f)
            {
                int banks = 0;
                for (const auto& c : f.countableControls()) banks = juce::jmax (banks, c.bank + 1);
                return banks;
            };
            // A press on the title bar unless the mark is there already (a press on a marked title unmarks).
            auto mark = [&e] (rack::ModuleFrame& f, int wanted)
            {
                if ((f.controllerMarksForTest() & wanted) == 0)
                    e.hands->click (f.titleForTest());
                e.tick();
                return (f.controllerMarksForTest() & wanted) != 0;
            };
            for (int v = 0; v < 3; ++v)                            // A and B: the knobs. A+B: the mark and its pill
            {
                view (v);
                for (const auto& s : e.rack().shownFramesInReadingOrder())
                {
                    if (s.frame->countableControls().empty())
                        continue;
                    const juce::String where = s.frame->moduleTitle() + " in " + viewNames[v];
                    const bool marked = mark (*s.frame, v == 0 ? 1 : v == 1 ? 2 : 3);
                    const auto sel = e.p().getControllerSelection (v == 1 ? 1 : 0);
                    if (! marked || (v < 2 && ! (sel.valid && sel.active && sel.entryId == s.entryId && sel.bank == 0)))
                    {
                        wrong.add (where + ": a press on its title bar does not mark it (the title lies at "
                                       + e.editor->getLocalArea (&s.frame->titleForTest(), s.frame->titleForTest().getLocalBounds()).toString()
                                       + " in an editor of " + e.editor->getLocalBounds().toString() + ", the window is " + e.window->getBounds().toString() + ")");
                        continue;
                    }
                    ++frames[v];
                    const int banks = banksOf (*s.frame);
                    if (banks > 1)
                    {
                        ++pills;
                        if (s.frame->bankPills().empty())
                            wrong.add (where + ": " + juce::String (banks) + " banks and no pill in its title bar");
                        else if (const auto w = bankPillMisfit (*s.frame); w.isNotEmpty())
                            wrong.add (w + " (" + viewNames[v] + ")");
                        if (v == 1 && ! s.layerB)
                            instrumentBanked.add (s.entryId);
                    }
                    if (v < 2)
                    {
                        banked += banks > 1 ? 1 : 0;
                        if (const auto w = knobsReachFrame (e, hands, *s.frame, v, knobTurns, unseen); w.isNotEmpty())
                            wrong.add (w + " (" + viewNames[v] + ")");
                    }
                }
            }
            for (const auto& id : instrumentBanked)                // A's mark and B's on one frame: two pills
            {
                auto* f = e.frame (id);
                if (f == nullptr) continue;
                view (0);
                const bool a = mark (*f, 1);
                view (1);
                const bool b = mark (*f, 2);
                view (2);                                          // both marks are drawn in A+B
                ++twoPills;
                if (! (a && b && f->controllerMarksForTest() == 3 && f->bankPills().size() == 2))
                    wrong.add (f->moduleTitle() + ": marked for A and for B it does not carry both pills");
                else if (const auto w = bankPillMisfit (*f); w.isNotEmpty())
                    wrong.add (w + " (both marks)");
            }
            expect (wrong.isEmpty() && frames[0] > 0 && frames[1] > 0 && frames[2] > 0 && banked >= 2 && twoPills >= 1,
                    (profile->name + ": on every module, shown or hidden in the default rack, in A and in B, marked by a press on its title bar, knob n moves the n-th control of the bank in body order and no other parameter of the instrument; Shift + knob 8 reaches the further banks; the bank pill fits and leaves the title readable in A, B and A+B, also two of them ("
                         + juce::String (frames[0]) + " / " + juce::String (frames[1]) + " / " + juce::String (frames[2]) + " modules in A / B / A+B, " + juce::String (banked) + " walks over more than one bank, "
                         + juce::String (knobTurns) + " knobs turned, " + juce::String (unseen) + " of them on a control that is no parameter; " + juce::String (pills) + " pills measured, " + juce::String (twoPills) + " pairs)"
                         + (wrong.isEmpty() ? juce::String() : " - " + wrong.joinIntoString ("; "))).toRawUTF8());
        }

        {
            // Two keyboards, two marks: the MiniLab follows the selection, the MPK is pinned to B.
            EditorRig e ({}, &minilab);
            e.p().setDeviceRowForTest (1, &mpk, SP::kPinB, "MPK mini IV DAW Port");
            e.s.block();
            e.tick();
            ControllerHands lab { e, minilab, 0 }, pinned { e, mpk, 1 };
            const juce::String bp (Modules::kLayerBPrefix);
            auto view = [&e] (int focus)
            {
                setParam (e.p(), ID::layerFocus, (float) focus);
                e.tick();
                EditorDriver::pump (120);
                e.tick();
            };
            auto markOf = [&e] (int layer) { const auto s = e.p().getControllerSelection (layer); return s.valid && s.active ? s.entryId : juce::String ("-"); };
            // The first control of a frame that is a knob, and the hardware knob that reaches it.
            auto firstKnob = [] (rack::ModuleFrame* f, juce::String& id) -> int
            {
                if (f != nullptr)
                {
                    const auto controls = f->countableControls();
                    for (size_t i = 0; i < controls.size() && i < (size_t) CP::kBankSize; ++i)
                        if (controls[i].kind == rack::CountableControl::Kind::Knob && (! controls[i].active || controls[i].active()))
                        {
                            id = controls[i].paramId;
                            return (int) i + 1;
                        }
                }
                return 0;
            };

            view (1);                                              // the selection on B: a press marks for B
            auto* filterB = e.frame (bp + "filter");
            const bool filterBShown = filterB != nullptr && filterB->isShowing();
            if (filterBShown && markOf (1) != "filter") e.hands->click (filterB->titleForTest());   // a press on a marked title would unmark
            juce::String filterIdB;
            const int filterKnob = firstKnob (filterB, filterIdB);
            view (0);                                              // back on A: a press marks for A
            auto* osc = e.frame ("osc1");
            if (osc != nullptr && markOf (0) != "osc1") e.hands->click (osc->titleForTest());
            e.tick();
            juce::String oscId;
            const int oscKnob = firstKnob (osc, oscId);
            const juce::String filterIdA = filterIdB.startsWith (bp) ? filterIdB.substring (bp.length()) : juce::String();
            const bool twoMarks = filterBShown && markOf (0) == "osc1" && markOf (1) == "filter" && osc != nullptr && (osc->controllerMarksForTest() & 1) != 0;

            auto& apvts = e.p().getAPVTS();
            auto ready = oscKnob > 0 && filterKnob > 0 && filterIdA.isNotEmpty() && apvts.getParameter (oscId) != nullptr
                      && apvts.getParameter (filterIdA) != nullptr && apvts.getParameter (filterIdB) != nullptr;
            // Which of the three parameters a knob's full turn moves: "100" = OSC 1's, "010" = FILTER A's, "001" = FILTER B's.
            auto sweep = [&] (ControllerHands& h, int knobNumber)
            {
                const auto* knob = h.find (CP::Kind::Module, knobNumber);
                if (! ready || knob == nullptr)
                    return juce::String ("?");
                const juce::String ids[] = { oscId, filterIdA, filterIdB };
                float before[3], left[3], right[3];
                for (int i = 0; i < 3; ++i) before[i] = apvts.getParameter (ids[i])->getValue();
                h.turn (*knob, false);
                for (int i = 0; i < 3; ++i) left[i] = apvts.getParameter (ids[i])->getValue();
                h.turn (*knob, true);
                for (int i = 0; i < 3; ++i) right[i] = apvts.getParameter (ids[i])->getValue();
                const int focus = e.p().getLayerFocus();
                setParam (e.p(), ID::layerFocus, 0.0f);            // put back with the selection on A: nothing mirrors
                for (int i = 0; i < 3; ++i) apvts.getParameter (ids[i])->setValueNotifyingHost (before[i]);
                setParam (e.p(), ID::layerFocus, (float) focus);
                return bits ({ left[0] != right[0], left[1] != right[1], left[2] != right[2] });
            };
            const auto labOnA    = sweep (lab, oscKnob);           // the following keyboard: A's mark, OSC 1
            const auto pinnedOnA = sweep (pinned, filterKnob);     // the pinned one: B's mark, FILTER B - while A is selected
            expect (twoMarks && labOnA == "100" && pinnedOnA == "001",
                    (juce::String ("two keyboards, two marks: with A selected the following keyboard's knob moves OSC 1 (A's mark), the pinned-B keyboard's knob FILTER on layer B (B's mark) and nothing of A")
                         + " (marks '" + markOf (0) + "', '" + markOf (1) + "'; moved " + labOnA + ", " + pinnedOnA + ")").toRawUTF8());

            view (2);                                              // A+B: linked editing must not carry the pinned knob to A
            const auto pinnedInBoth = sweep (pinned, filterKnob);
            view (1);                                              // the selection on B: the following keyboard is on B's mark now
            const auto labOnB    = sweep (lab, filterKnob);
            const auto pinnedOnB = sweep (pinned, filterKnob);
            view (0);
            expect (pinnedInBoth == "001" && labOnB == "001" && pinnedOnB == "001",
                    (juce::String ("a pinned keyboard's knobs stay on its layer: in A+B the pinned-B knob moves B only; with B selected the following keyboard's knob is on B's mark too")
                         + " (moved " + pinnedInBoth + ", " + labOnB + ", " + pinnedOnB + ")").toRawUTF8());
        }
    }

    void editorRoutingChecks()
    {
        using namespace Parameters;
        using CP = ControllerProfiles;
        using PS = CP::PadState;
        std::cout << "The editor's routing of Record, Stop and the function pads (22.7, 22.10, 22.26)" << std::endl;
        std::vector<CP::Profile> shipped;
        for (int i = 0; i < ControllerProfileFiles::namedResourceListSize; ++i)
        {
            int size = 0;
            const char* data = ControllerProfileFiles::getNamedResource (ControllerProfileFiles::namedResourceList[i], size);
            CP::Profile p;
            if (data != nullptr && CP::parseText (juce::String::fromUTF8 (data, size), "?", nullptr, p))
                shipped.push_back (p);
        }
        const CP::Profile* minilabP = nullptr;
        for (const auto& p : shipped) if (p.name == "MiniLab 3") minilabP = &p;
        if (minilabP == nullptr) { expect (false, "editor routing: the MiniLab 3 profile is shipped"); return; }
        const auto minilab = *minilabP;

        Rig r;
        const bool wasSuspended = PresetIO::writesSuspended();
        PresetIO::writesSuspended() = true;   // an editor and its ticks must not touch the player's settings files
        {
            auto editor = std::make_unique<SynthyEditor> (*r.p);
            const juce::String bp (Modules::kLayerBPrefix);
            auto tick  = [&] { editor->applyTransportRequestsForTest(); };   // what the standalone's 30 Hz tick does with the counters
            auto state = [&] (CP::PadTarget t) { return r.p->getFunctionPadState (t); };
            auto cc = [&] (int num)   // a transport button: press and release
            {
                juce::MidiBuffer m;
                m.addEvent (juce::MidiMessage::controllerEvent (1, num, 127), 0);
                m.addEvent (juce::MidiMessage::controllerEvent (1, num, 0), 1);
                r.p->runControllersForTest ({ minilab }, m);
                tick();
            };
            auto* edRack = editor->rackForTest();
            if (edRack == nullptr) { expect (false, "editor routing: the editor has a rack"); PresetIO::writesSuspended() = wasSuspended; return; }
            edRack->setLayerView (0);
            edRack->setModuleVisible ("stepseq", true);   // 15.10: a cursor needs its STEP SEQ on screen (hidden in the default layout)
            setParam (*r.p, ID::seqOn, 1.0f); setParam (*r.p, bp + ID::seqOn, 1.0f); setParam (*r.p, ID::percOn, 1.0f);
            r.p->holdPerc (false);
            r.p->runControllersForTest ({ minilab }, {});
            tick();   // the first tick only notes where the counters stand

            // Record (CC 108) with no PERC marked: step recording in STEP SEQ A from step 1, the transport stands.
            cc (108);
            const bool recordArms = state (CP::PadTarget::SeqA) == PS::Recording && state (CP::PadTarget::SeqB) != PS::Recording && r.p->isPercHeld();
            cc (108);
            const bool recordAgainEnds = state (CP::PadTarget::SeqA) == PS::Stopped;
            cc (108);
            const bool armedAgain = state (CP::PadTarget::SeqA) == PS::Recording;
            cc (106);   // Stop
            expect (recordArms && recordAgainEnds && armedAgain && state (CP::PadTarget::SeqA) == PS::Stopped,
                    (juce::String ("Record: the write cursor in STEP SEQ A at a standing transport") + (recordArms ? "" : " (FAILED)")
                     + ", a second press ends it" + (recordAgainEnds ? "" : " (FAILED)") + ", Stop ends it too").toRawUTF8());

            // The function pads (22.26: one function each). Bank B 44 = STEP SEQ A Record, 45 = STEP SEQ B
            // Record: a toggle - record, then the recording ends and the figure plays; a press while it
            // plays stops it and records again. No pad stops a figure.
            r.device = 0;
            r.run (0.05);
            auto pad = [&] (int note)
            {
                r.block ({ { 0, juce::MidiMessage::noteOn (10, note, (juce::uint8) 127) } });
                r.block ({ { 0, juce::MidiMessage::noteOff (10, note) } });
                r.p->runControllersForTest ({ minilab }, {});
                tick();
            };
            tick();
            auto stopLane = [&] (int l) { r.p->stopSeqLatch (l); r.run (0.02); };   // the test's own Stop: no pad stops a figure (22.26)
            const bool from = state (CP::PadTarget::SeqA) == PS::Stopped;
            pad (44); const bool rec  = state (CP::PadTarget::SeqA) == PS::Recording;
            pad (44); const bool play = state (CP::PadTarget::SeqA) == PS::Playing && r.p->isSeqLatched (0);
            pad (44); const bool again = state (CP::PadTarget::SeqA) == PS::Recording && ! r.p->isSeqLatched (0);
            expect (from && rec && play && again,
                    (juce::String ("Record pad of STEP SEQ A: stopped -> recording") + (rec ? "" : " (FAILED)") + " -> the recording ends and the figure plays"
                     + (play ? "" : " (FAILED)") + " -> a press while it plays stops it and records" + (again ? "" : " (FAILED)") + " (22.26)").toRawUTF8());
            // 15.12: Record and the function pads bring their STEP SEQ on screen. The view is the LAYERS
            // selection (the parameter); the editor's tick hands it to the rack - here by hand.
            auto focus = [&] { return r.p->getLayerFocus(); };
            auto paramOn = [&] (const juce::String& id) { return r.p->getAPVTS().getRawParameterValue (id)->load() > 0.5f; };
            auto view = [&] (int v) { setParam (*r.p, ID::layerFocus, (float) v); edRack->setLayerView (v); };
            auto settle = [&] { r.run (0.02); };   // the pad state reads the switch the audio thread last saw
            // The view shows A (a cursor in A from the press above); B's STEP SEQ is on but was never shown.
            // Its pad: the view goes to B, record, play, record.
            pad (45); settle();
            const bool bJumps = focus() == 1 && edRack->layerView() == 1 && state (CP::PadTarget::SeqB) == PS::Recording
                             && state (CP::PadTarget::SeqA) != PS::Recording && editor->stepSeqOnScreenForTest (1);
            pad (45); const bool bPlays = state (CP::PadTarget::SeqB) == PS::Playing && r.p->isSeqLatched (1) && focus() == 1;
            pad (45); settle(); const bool bRecAgain = state (CP::PadTarget::SeqB) == PS::Recording && ! r.p->isSeqLatched (1);
            expect (bJumps && bPlays && bRecAgain,
                    (juce::String ("Record pad of the STEP SEQ that is not on screen: the view goes to its layer and it records") + (bJumps ? "" : " (FAILED)")
                     + " -> playing" + (bPlays ? "" : " (FAILED)") + " -> recording" + (bRecAgain ? "" : " (FAILED)") + " (15.12, 22.26)").toRawUTF8());
            // ...and back: A's pad from view B hands the one cursor over (B's recording ended that way stands).
            pad (44); settle();
            const bool aJumps = focus() == 0 && state (CP::PadTarget::SeqA) == PS::Recording && state (CP::PadTarget::SeqB) == PS::Stopped;
            pad (44); stopLane (0);   // A played, A stopped
            expect (aJumps, "the other layer's pad takes the view and the one cursor back (15.12)");

            // Record (CC 108) on a keyboard pinned to B, from view A, with B's STEP SEQ hidden and off and
            // B's ARP on: shown, switched on, the ARP off, the ring there - and still there after a tick.
            view (1);
            edRack->setModuleVisible ("stepseq", false);   // B's own MODULES tick: hidden and off
            setParam (*r.p, bp + ID::arpOn, 1.0f);
            view (0);
            r.p->setDeviceRowForTest (0, nullptr, SynthyProcessor::kPinB);
            r.p->holdPerc (false);
            settle();
            const bool wasOff = state (CP::PadTarget::SeqB) == PS::Off && ! paramOn (bp + ID::seqOn);
            cc (108); settle();
            const bool recJumps = focus() == 1 && paramOn (bp + ID::seqOn) && ! paramOn (bp + ID::arpOn) && ! r.p->isPercHeld()   // 22.25: PERC runs on
                               && state (CP::PadTarget::SeqB) == PS::Recording && editor->stepSeqOnScreenForTest (1);
            editor->stepSeqTickForTest(); editor->stepSeqTickForTest();
            const bool ringStays = state (CP::PadTarget::SeqB) == PS::Recording;
            cc (108);
            const bool secondEnds = state (CP::PadTarget::SeqB) != PS::Recording && focus() == 1;
            expect (wasOff && recJumps && ringStays && secondEnds,
                    (juce::String ("Record on a keyboard pinned to B, view A, B's STEP SEQ hidden and off: shown, switched on, its ARP off, recording")
                     + (recJumps ? "" : " (FAILED)") + "; the ring survives the tick" + (ringStays ? "" : " (FAILED)")
                     + "; the second press ends it and the view stays" + (secondEnds ? "" : " (FAILED)")).toRawUTF8());

            // The A+B view stays: the module's A | B goes to the recorded layer.
            view (2);
            const bool showsA = editor->stepSeqOnScreenForTest (0) && ! editor->stepSeqOnScreenForTest (1);
            cc (108); settle();
            const bool pickB = focus() == 2 && state (CP::PadTarget::SeqB) == PS::Recording
                            && editor->stepSeqOnScreenForTest (1) && ! editor->stepSeqOnScreenForTest (0);
            cc (108);
            expect (showsA && pickB,
                    (juce::String ("Record for B in the A+B view: the view stays, STEP SEQ shows B's figure and records there") + (pickB ? "" : " (FAILED)")
                     + (showsA ? "" : " (the view did not start on A's frame)")).toRawUTF8());
            // ...also when B's STEP SEQ is not shown at all: B's is switched on, A's switch is untouched.
            view (1);
            edRack->setModuleVisible ("stepseq", false);
            view (2); settle();
            cc (108); settle();
            const bool onlyB = focus() == 2 && paramOn (bp + ID::seqOn) && paramOn (ID::seqOn)
                            && state (CP::PadTarget::SeqB) == PS::Recording && editor->stepSeqOnScreenForTest (1);
            cc (108);
            expect (onlyB, "Record for B in the A+B view with STEP SEQ shown in A only: B's is switched on and shown, A's switch stays");
            // The pad of a STEP SEQ that is switched off starts it, as Record does (maintainer 2026-12-26).
            view (1);
            edRack->setModuleVisible ("stepseq", false);
            view (0); settle();
            const bool padWasOff = state (CP::PadTarget::SeqB) == PS::Off;
            pad (45); settle();
            const bool padStarts = focus() == 1 && paramOn (bp + ID::seqOn) && state (CP::PadTarget::SeqB) == PS::Recording;
            pad (45); stopLane (1);   // played, stopped
            expect (padWasOff && padStarts, "the function pad of a STEP SEQ that is switched off shows it, switches it on and records (15.12)");
            // 22.25: Stop, Play and Record of a keyboard pinned to a layer are that layer's STEP SEQ alone.
            {
                r.p->holdPerc (false);
                pad (44); settle(); pad (44); settle();   // A: recording, then playing
                pad (45); settle(); pad (45); settle();   // B the same
                const bool bothRun = r.p->isSeqLatched (0) && r.p->isSeqLatched (1) && ! r.p->isPercHeld();
                const int stopsBefore = r.p->getTransportStops(), laneStopsBefore = r.p->getLaneStops (1);
                cc (106); settle();   // Stop on the keyboard pinned to B
                const bool stopB = ! r.p->isSeqLatched (1) && r.p->isSeqLatched (0) && ! r.p->isPercHeld()
                                && r.p->getTransportStops() == stopsBefore && r.p->getLaneStops (1) == laneStopsBefore + 1 && r.p->getLaneStops (0) == 0;
                const bool runningPerLane = r.p->transportRunning (0) && ! r.p->transportRunning (1) && r.p->transportRunning();
                cc (107); settle();   // Play on it
                const bool playB = r.p->isSeqLatched (1) && r.p->isSeqLatched (0) && ! r.p->isPercHeld();
                expect (bothRun && stopB && playB && runningPerLane,
                        (juce::String ("Stop on a keyboard pinned to B stops B's figure alone - A's and PERC run on") + (stopB ? "" : " (FAILED)")
                         + "; Play starts it again" + (playB ? "" : " (FAILED)")
                         + "; 'running' is asked per lane" + (runningPerLane ? "" : " (FAILED)") + " (22.25)").toRawUTF8());
                r.p->holdPerc (true);
                cc (106); settle(); cc (107); settle();
                const bool percStaysHeld = r.p->isSeqLatched (1) && r.p->isPercHeld();
                r.p->holdPerc (false);
                expect (percStaysHeld, "Play on a pinned keyboard starts its figure and leaves a held PERC held (22.25)");
                // A write ring in A outlives B's Stop; a ring in B ends with it.
                pad (44); settle();   // A was playing: stopped and recording - the view goes to A
                cc (106); settle();
                const bool ringAStays = state (CP::PadTarget::SeqA) == PS::Recording;
                pad (45); settle();   // B was stopped by that Stop: recording - the one cursor goes to B
                const bool ringInB = state (CP::PadTarget::SeqB) == PS::Recording;
                cc (106); settle();
                const bool ringBEnds = state (CP::PadTarget::SeqB) == PS::Stopped;
                expect (ringAStays && ringInB && ringBEnds,
                        (juce::String ("a pinned Stop leaves a write ring in the other layer") + (ringAStays ? "" : " (FAILED)")
                         + " and ends the one in its own" + (ringBEnds ? "" : " (FAILED)") + " (22.25)").toRawUTF8());
                // Record on it: B's figure stands and is written, A's runs on, and so do the drums.
                pad (44); settle(); pad (44); settle();   // A: recording, playing (the view on A)
                pad (45); settle(); pad (45); settle();   // B: recording, playing (the view on B)
                pad (44); settle(); pad (44); settle();   // A: recording (the view back on A), playing
                const bool bothAgain = r.p->isSeqLatched (0) && r.p->isSeqLatched (1) && focus() == 0;
                cc (108); settle();
                const bool recOwnLane = bothAgain && state (CP::PadTarget::SeqB) == PS::Recording && ! r.p->isSeqLatched (1)
                                     && r.p->isSeqLatched (0) && ! r.p->isPercHeld() && focus() == 1;
                cc (108); settle();
                expect (recOwnLane, "Record on a pinned keyboard stops its own figure only: the other one and PERC run on (22.25)");
                r.p->stopSeqLatch(); settle();
            }
            // A keyboard that follows the view records the layer on screen, as before.
            r.p->setDeviceRowForTest (0, nullptr, SynthyProcessor::kFollow);
            view (0); settle();
            r.p->holdPerc (false);
            cc (108); settle();
            const bool followsView = focus() == 0 && state (CP::PadTarget::SeqA) == PS::Recording && state (CP::PadTarget::SeqB) != PS::Recording;
            cc (108);
            expect (followsView, "Record on a keyboard that follows the view records the layer on screen");
            // ...and switches a STEP SEQ on that is shown there but off (15.12).
            setParam (*r.p, ID::seqOn, 0.0f); settle();
            cc (108); settle();
            const bool shownButOff = paramOn (ID::seqOn) && state (CP::PadTarget::SeqA) == PS::Recording;
            editor->stepSeqTickForTest();
            const bool staysOn = state (CP::PadTarget::SeqA) == PS::Recording;
            cc (108);
            expect (shownButOff && staysOn, "Record for a STEP SEQ that is on screen but off switches it on and records (15.12)");

            // PERC. Live recording is the standalone's; the seam lifts the hosted gate, nothing else.
            const bool refusedHosted = ! r.p->setPercRecording (true) && ! r.p->isPercRecording();
            r.p->allowPercRecordingForTest();
            r.p->holdPerc (false);

            // Record acts on the MARKED module (22.10): with PERC marked it toggles live recording and
            // leaves STEP SEQ alone - and a recording that starts ends a write cursor (one writing surface).
            SynthyProcessor::ControllerFrame seqFrame, percFrame;
            seqFrame.entryId  = "stepseq"; seqFrame.controls  = { CP::ModuleControl { ID::seqLength, CP::ControlKind::Knob, 0 } };
            percFrame.entryId = "perc";    percFrame.controls = { CP::ModuleControl { ID::percAmp,   CP::ControlKind::Knob, 0 } };
            r.p->setControllerFrames ({ seqFrame, percFrame });
            pad (44);   // a cursor in STEP SEQ A
            const bool cursorBefore = state (CP::PadTarget::SeqA) == PS::Recording;
            const bool marked = r.p->selectControllerModule ("perc", false) && r.p->getControllerSelection (0).active;
            cc (108);
            const bool recOnPerc = r.p->isPercRecording() && state (CP::PadTarget::SeqA) != PS::Recording;
            cc (108);
            const bool recOffPerc = ! r.p->isPercRecording() && state (CP::PadTarget::SeqA) != PS::Recording;
            expect (refusedHosted && cursorBefore && marked && recOnPerc && recOffPerc,
                    (juce::String ("Record with PERC marked: live recording starts") + (recOnPerc ? "" : " (FAILED)") + " and ends the write cursor, a second press ends the recording"
                     + (recOffPerc ? "" : " (FAILED)") + "; STEP SEQ gets no cursor" + (marked ? "" : " (PERC not marked)")).toRawUTF8());

            // With STEP SEQ marked instead, Record is step recording again.
            const bool markedSeq = r.p->selectControllerModule ("stepseq", false);
            cc (108);
            const bool backToSeq = markedSeq && state (CP::PadTarget::SeqA) == PS::Recording && ! r.p->isPercRecording();
            cc (108);
            expect (backToSeq && state (CP::PadTarget::SeqA) != PS::Recording, "Record with STEP SEQ marked: the write cursor, no PERC recording");

            // 22.26: PERC's two pads - 46 Record, 47 STOP/PLAY (one button, as the MPK's).
            r.p->holdPerc (false);
            auto perc = [&] { return state (CP::PadTarget::Perc); };
            const bool oneState = perc() == PS::Playing && state (CP::PadTarget::PercPlayStop) == PS::Playing;
            pad (47); const bool percStop  = perc() == PS::Stopped && r.p->isPercHeld();
            pad (47); const bool percPlay  = perc() == PS::Playing && ! r.p->isPercHeld();
            pad (47);   // stopped
            pad (44); const bool cursorA   = state (CP::PadTarget::SeqA) == PS::Recording;
            pad (46); const bool percRec   = perc() == PS::Recording && r.p->isPercRecording() && ! r.p->isPercHeld() && state (CP::PadTarget::SeqA) != PS::Recording;
            pad (47); const bool stopEnds  = perc() == PS::Stopped && ! r.p->isPercRecording() && r.p->isPercHeld();
            pad (46); const bool recAgain  = perc() == PS::Recording;
            for (int i = 0; i < 200 && (r.p->getPercStep() < 2 || r.p->getPercStep() > 8); ++i) r.run (0.01);
            const int stepRec = r.p->getPercStep();
            pad (46); const bool recToggle = perc() == PS::Playing && ! r.p->isPercRecording() && ! r.p->isPercHeld() && r.p->getPercStep() >= stepRec;
            expect (oneState && percStop && percPlay,
                    (juce::String ("PERC STOP/PLAY pad: playing -> stopped") + (percStop ? "" : " (FAILED)") + " -> playing" + (percPlay ? "" : " (FAILED)")
                     + (oneState ? "" : "; the two pads do not read the one PERC (FAILED)") + " (22.26)").toRawUTF8());
            expect (cursorA && percRec && stopEnds && recAgain && recToggle,
                    (juce::String ("PERC Record pad: from Stop it records, the pattern runs and STEP SEQ A's cursor ends") + (percRec ? "" : " (FAILED)")
                     + "; STOP/PLAY stops a recording and ends it" + (stopEnds ? "" : " (FAILED)") + "; a second Record press ends it and PERC runs on, no restart"
                     + (recToggle ? "" : " (FAILED)") + " (22.26)").toRawUTF8());
            // PERC shown but switched off (the maintainer's case, 2026-12-26): Stop leaves it off, Record
            // switches it on and records - and it stays on when the rack next enforces hidden => off.
            edRack->setModuleVisible ("perc", true);
            setParam (*r.p, ID::percOn, 0.0f); settle();
            const bool shownOff = perc() == PS::Off && edRack->isModuleVisible ("perc");
            pad (46); settle();
            const bool recSwitchesOn = paramOn (ID::percOn) && r.p->isPercRecording() && perc() == PS::Recording && edRack->isModuleVisible ("perc");
            edRack->enforceHiddenDisabled(); settle();
            const bool recStays = paramOn (ID::percOn) && r.p->isPercRecording();
            setParam (*r.p, ID::percOn, 0.0f); settle();
            pad (47); settle();
            const bool playSwitchesOn = paramOn (ID::percOn) && perc() == PS::Playing && ! r.p->isPercHeld() && ! r.p->isPercRecording();
            expect (shownOff && recSwitchesOn && recStays && playSwitchesOn,
                    (juce::String ("PERC shown but off: the Record pad switches it on and records") + (recSwitchesOn ? "" : " (FAILED)") + ", and it stays"
                     + (recStays ? "" : " (FAILED)") + "; the STOP/PLAY pad switches it on and it plays" + (playSwitchesOn ? "" : " (FAILED)") + " (22.26)").toRawUTF8());
            // PERC hidden (so off): Record and STOP/PLAY bring it on screen and switch it on.
            edRack->setModuleVisible ("perc", false); settle();
            const bool hiddenOff = ! edRack->isModuleVisible ("perc") && ! paramOn (ID::percOn) && perc() == PS::Off;
            pad (47); settle();
            const bool playShows = edRack->isModuleVisible ("perc") && paramOn (ID::percOn) && perc() == PS::Playing && ! r.p->isPercHeld();
            edRack->enforceHiddenDisabled(); settle();
            const bool playStays = paramOn (ID::percOn) && perc() == PS::Playing;
            edRack->setModuleVisible ("perc", false); settle();
            pad (46); settle();
            const bool recShows = edRack->isModuleVisible ("perc") && paramOn (ID::percOn) && r.p->isPercRecording();
            edRack->enforceHiddenDisabled(); settle();
            const bool recShownStays = paramOn (ID::percOn) && r.p->isPercRecording();
            pad (46);
            expect (hiddenOff && playShows && playStays && recShows && recShownStays,
                    (juce::String ("PERC hidden and off: the STOP/PLAY pad shows it, switches it on and it plays") + (playShows && playStays ? "" : " (FAILED)")
                     + "; the Record pad shows it, switches it on and records" + (recShows && recShownStays ? "" : " (FAILED)")
                     + (hiddenOff ? "" : " (PERC was not hidden and off)") + " (22.26)").toRawUTF8());
            // The free pads B5-B8 (48-51) press nothing.
            const bool percBefore = perc() == PS::Playing;
            const auto aBefore = state (CP::PadTarget::SeqA), bBefore = state (CP::PadTarget::SeqB);
            pad (48); pad (49); pad (50); pad (51);
            expect (percBefore && perc() == PS::Playing && state (CP::PadTarget::SeqA) == aBefore && state (CP::PadTarget::SeqB) == bBefore,
                    "the free pads B5-B8 change nothing (22.26)");
            r.p->setControllerFrames ({});
            editor.reset();

            // An editor created after presses were counted acts on none of them - for every target.
            // PERC stands: a STOP/PLAY or Record press that got through would start it.
            r.p->holdPerc (true);
            for (const int note : { 44, 45, 46, 47 })
            {
                r.block ({ { 0, juce::MidiMessage::noteOn (10, note, (juce::uint8) 127) } });
                r.block ({ { 0, juce::MidiMessage::noteOff (10, note) } });
            }
            r.p->runControllersForTest ({ minilab }, {});
            auto late = std::make_unique<SynthyEditor> (*r.p);
            late->applyTransportRequestsForTest();
            late->applyTransportRequestsForTest();
            expect (r.p->isPercHeld() && ! r.p->isPercRecording() && state (CP::PadTarget::SeqA) != PS::Recording && state (CP::PadTarget::SeqB) != PS::Recording,
                    "an editor created after pad presses were counted acts on none of them (22.26)");
            late.reset();
        }
        PresetIO::writesSuspended() = wasSuspended;
    }

    // ---- Story 2.6: STEP SEQ's and PERC's view state, in the modules' files ----------------------------
    // The write cursor, the writing ring, the pages and the preview were editor privates until 2.6 and
    // had no check but the maintainer's hands. The views need no editor: a port of recorders is enough.
    // Each rule below is a dated decision recorded in StepSeqPort.h / PercPort.h.
    void sequencerViewChecks()
    {
        using namespace Parameters;
        std::cout << "STEP SEQ and PERC view state without an editor: cursor, ring, pages, preview (Story 2.6)" << std::endl;
        Rig r;
        const juce::String bp (Modules::kLayerBPrefix);
        auto& apvts = r.p->getAPVTS();
        auto& store = r.p->getPatterns();
        for (auto& f : store.steps) f.clear();
        store.perc.clear();

        struct Note { bool on; int ch, note; float vel; };
        std::vector<Note> notes;
        std::array<bool, 2> armedLane { false, false };
        std::array<int, 2> playing { -1, -1 }, latch { -1, -1 };
        int octave = 4, refreshes = 0, seqStarted = 0, percStarted = 0, percPlaying = -1;
        double stepSec = 0.2;
        bool percRec = false, percAccepts = true, percShown = true;
        std::vector<std::pair<int, int>> percHits;

        Modules::StepSeqPort sp;
        Modules::PercPort pp;
        sp.apvts           = &apvts;
        sp.pattern         = [&store] (int l) -> StepPattern& { return store.steps[(size_t) l]; };
        sp.playingStep     = [&playing] (int l) { return playing[(size_t) l]; };
        sp.stepSeconds     = [&stepSec] (int) { return stepSec; };
        sp.isLatched       = [&latch] (int l) { return latch[(size_t) l] >= 0; };
        sp.latchRoot       = [&latch] (int l) { return latch[(size_t) l]; };
        sp.setRecordArmed  = [&armedLane] (int l, bool on) { armedLane[(size_t) l] = on; };
        sp.noteOn          = [&notes] (int ch, int n, float v) { notes.push_back ({ true, ch, n, v }); };
        sp.noteOff         = [&notes] (int ch, int n) { notes.push_back ({ false, ch, n, 0.0f }); };
        sp.auditionChannel = [] (int l) { return SynthyProcessor::auditionChannelOf (l); };
        sp.baseOctave      = [&octave] { return octave; };
        sp.refreshReadouts = [&refreshes] { ++refreshes; };
        sp.writingStarted  = [&] { ++seqStarted; percRec = false; pp.view.stopRing(); };   // as the editor wires it
        sp.growLength      = [&r] (int l) { return r.p->growSeqLength (l); };              // ...and this (15.11)
        pp.apvts           = &apvts;
        pp.pattern         = &store.perc;
        pp.playingStep     = [&percPlaying] { return percPlaying; };
        pp.auditionLane    = [&percHits] (int l, int v) { percHits.push_back ({ l, v }); };
        pp.isRecording     = [&percRec] { return percRec; };
        pp.setRecording    = [&] (bool on) { if (on && ! percAccepts) return false; percRec = on; return true; };
        pp.writingStarted  = [&] { ++percStarted; if (sp.view.cursor() >= 0) sp.view.stopCursor(); };
        pp.view.shown      = [&percShown] { return percShown; };
        auto& sv = sp.view;
        auto& pv = pp.view;
        auto K = [] (int code) { return juce::KeyPress (code); };
        auto setB = [&] (const char* id, float v) { setParam (*r.p, bp + id, v); };

        r.set (ID::seqOn, 1.0f); r.set (ID::seqLength, 4.0f);
        setB (ID::seqOn, 1.0f);  setB (ID::seqLength, 16.0f);
        sv.tick();   // the first tick takes the switches as they stand

        // --- the cursor arms its lane; one cursor in the rack
        sv.setCursor (0, 0);
        expect (sv.cursor() == 0 && sv.cursorLane() == 0 && sv.isArmed() && armedLane[0] && ! armedLane[1] && seqStarted == 1,
                "STEP SEQ: a cursor arms its lane and announces a writing surface");
        sv.noteParked (60, -1); sv.tick();
        auto& figA = store.steps[0];
        auto& figB = store.steps[1];
        expect (figA.pitch (0) == 12 && figA.on (0) && sv.cursor() == 1,
                "STEP SEQ: a played note writes its offset from the octave's C (note 60 at octave 4 = +12), switches the step on, moves on");
        expect (! notes.empty() && notes.back().on && notes.back().ch == SynthyProcessor::kAuditionChannel && notes.back().note == 60
                && std::abs (notes.back().vel - 100.0f / 127.0f) < 1.0e-6f,
                "STEP SEQ: the written note is heard on layer A's preview channel at the sequencer's 100");
        latch[0] = 50; sv.noteParked (99, -1); sv.tick();
        expect (figA.pitch (1) == 24, "STEP SEQ: with a latch the reference is the latched root; the offset is clamped to +24");
        latch[0] = -1;
        sv.noteParked (48, -1); sv.tick(); sv.noteParked (48, -1); sv.tick();
        auto lenOf = [&] (bool b) { return (int) apvts.getRawParameterValue ((b ? bp : juce::String()) + ID::seqLength)->load(); };
        expect (sv.cursor() == 4 && sv.isAppending() && figA.on (3) && lenOf (false) == 4,
                "STEP SEQ: after the last step the ring waits one step behind LEN, LEN unchanged (15.11)");

        // --- 15.11: the figure grows with the NEXT note; the append place is advanceCursor's alone
        {
            sv.tick(); sv.tick();
            const bool waits = sv.cursor() == 4 && sv.isAppending();   // the LEN rule does not end it
            const bool rightStays = sv.key (K (juce::KeyPress::rightKey)) && sv.cursor() == 4 && lenOf (false) == 4;
            const bool repeatIdle = sv.key (K (juce::KeyPress::spaceKey), true) && sv.enter (false, true) && sv.cursor() == 4 && lenOf (false) == 4;
            expect (waits && rightStays && repeatIdle,
                    (juce::String ("STEP SEQ: the ring stays on the append place over ticks") + (waits ? "" : " (FAILED)")
                     + ", RIGHT does nothing there" + (rightStays ? "" : " (FAILED)")
                     + ", a held SPACE or ENTER does not write there" + (repeatIdle ? "" : " (FAILED)")).toRawUTF8());
            r.set (ID::layerFocus, 2.0f);   // the A+B view: an edit of A's LEN would be mirrored onto B
            const int lenB = lenOf (true);
            figA.setPitch (4, 9); figA.setOn (4, true);
            sv.noteParked (62, -1); sv.tick();
            expect (lenOf (false) == 5 && figA.on (4) && figA.pitch (4) == 14 && sv.cursor() == 5 && sv.isAppending(),
                    "STEP SEQ: a note on the append place makes the figure one step longer and lands on the new last step");
            expect (lenOf (true) == lenB, "STEP SEQ: in the A+B view the growth of A's figure leaves B's LEN alone");
            r.set (ID::layerFocus, 0.0f);
            figA.setPitch (5, 3); figA.setOn (5, true);
            const bool spaceGrows = sv.key (K (juce::KeyPress::spaceKey)) && lenOf (false) == 6 && ! figA.on (5) && sv.cursor() == 6;
            figA.setPitch (6, 3); figA.setOn (6, false);
            const bool enterGrows = sv.enter (false) && lenOf (false) == 7 && figA.on (6) && figA.pitch (6) == 3 && sv.cursor() == 7;
            expect (spaceGrows && enterGrows,
                    (juce::String ("STEP SEQ: SPACE grows the figure by a rest") + (spaceGrows ? "" : " (FAILED)")
                     + ", ENTER by the step as it is parked there" + (enterGrows ? "" : " (FAILED)")).toRawUTF8());
            const bool leftBack = sv.key (K (juce::KeyPress::leftKey)) && sv.cursor() == 6 && ! sv.isAppending();
            const bool rightNotIn = sv.key (K (juce::KeyPress::rightKey)) && sv.cursor() == 6 && ! sv.isAppending();
            sv.noteParked (60, -1); sv.tick();   // rewrites the last step: no growth, the ring behind it again
            const bool noGrowth = lenOf (false) == 7 && sv.cursor() == 7 && sv.isAppending();
            const bool backspace = sv.key (K (juce::KeyPress::backspaceKey)) && sv.cursor() == 6 && ! figA.on (6) && lenOf (false) == 7 && ! sv.isAppending();
            expect (leftBack && rightNotIn && noGrowth && backspace,
                    (juce::String ("STEP SEQ: LEFT leaves the append place for the last step") + (leftBack ? "" : " (FAILED)")
                     + ", RIGHT does not enter it" + (rightNotIn ? "" : " (FAILED)")
                     + ", a note on the last step does not grow" + (noGrowth ? "" : " (FAILED)")
                     + ", BACKSPACE takes back the last step and leaves LEN" + (backspace ? "" : " (FAILED)")).toRawUTF8());
            // LEN by hand while the ring waits behind it: up - the ring is inside the figure and a note
            // there grows nothing; down onto it afterwards - it ends, as any ring does (15.10).
            sv.noteParked (60, -1); sv.tick();   // ring on the append place again (7)
            r.set (ID::seqLength, 9.0f); sv.tick();
            const bool inside = sv.cursor() == 7 && ! sv.isAppending();
            r.set (ID::seqLength, 7.0f); sv.tick();
            const bool endsThere = sv.cursor() < 0;
            sv.setCursor (0, 6); sv.noteParked (60, -1); sv.tick();   // append place again
            r.set (ID::seqLength, 5.0f); sv.tick();
            const bool belowEndsIt = sv.cursor() < 0 && ! sv.isAppending();
            expect (inside && endsThere && belowEndsIt,
                    (juce::String ("STEP SEQ: LEN turned up puts the waiting ring inside the figure") + (inside ? "" : " (FAILED)")
                     + ", turned back down onto it the ring ends" + (endsThere ? "" : " (FAILED)")
                     + ", LEN turned below the append place ends it" + (belowEndsIt ? "" : " (FAILED)")).toRawUTF8());
            // A click on the append step never sets a ring; a key pinned to the other layer grows nothing.
            sv.setCursor (0, 5);
            const bool clickRefused = sv.cursor() < 0;
            sv.setCursor (0, 4); sv.noteParked (60, -1); sv.tick();   // append place (5)
            sv.setCursor (0, 5);
            const bool clickKeeps = sv.cursor() == 5 && sv.isAppending();
            sv.noteParked (60, 1); sv.tick();
            const bool pinnedIdle = lenOf (false) == 5 && sv.cursor() == 5;
            expect (clickRefused && clickKeeps && pinnedIdle,
                    (juce::String ("STEP SEQ: a touch on the step behind LEN sets no ring") + (clickRefused ? "" : " (FAILED)")
                     + ", and leaves a waiting ring where it is" + (clickKeeps ? "" : " (FAILED)")
                     + "; a key of a keyboard pinned to B does not grow A's figure" + (pinnedIdle ? "" : " (FAILED)")).toRawUTF8());
            // LEN changed under a waiting ring and a key before the next tick: nothing grows.
            sv.setCursor (0, 4); sv.noteParked (60, -1); sv.tick();   // append place (5), LEN 5
            r.set (ID::seqLength, 3.0f);
            const bool staleKey = sv.key (K (juce::KeyPress::spaceKey)) && lenOf (false) == 3;
            sv.tick();
            const bool staleEnds = sv.cursor() == 0 && ! sv.isAppending();   // the ring went on, to step 1
            // A figure that ends on a page boundary: the ring waits on the next page; when it ends, the
            // view is back on the figure's last page.
            r.set (ID::seqLength, (float) StepSequencer::kPageSteps); sv.tick();
            sv.setCursor (0, StepSequencer::kPageSteps - 1); sv.noteParked (60, -1); sv.tick();
            const bool nextPage = sv.cursor() == StepSequencer::kPageSteps && sv.isAppending() && sv.shownPage (0) == 1;
            sv.key (K (juce::KeyPress::escapeKey));
            const bool pageBack = sv.cursor() < 0 && sv.shownPage (0) == 0 && lenOf (false) == StepSequencer::kPageSteps;
            expect (staleKey && staleEnds && nextPage && pageBack,
                    (juce::String ("STEP SEQ: LEN changed under the waiting ring - a key before the tick grows nothing") + (staleKey ? "" : " (FAILED)")
                     + "; at a page boundary the ring waits on the next page" + (nextPage ? "" : " (FAILED)")
                     + " and ESC shows the figure's last page again" + (pageBack ? "" : " (FAILED)")).toRawUTF8());
            r.set (ID::seqLength, 5.0f); sv.tick();
            // The maximum: no append place, back to step 1. A port that cannot grow wraps as well.
            r.set (ID::seqLength, (float) StepSequencer::kMaxSteps); sv.tick();
            sv.setCursor (0, StepSequencer::kMaxSteps - 1); sv.noteParked (60, -1); sv.tick();
            const bool maxWraps = sv.cursor() == 0 && ! sv.isAppending() && lenOf (false) == StepSequencer::kMaxSteps;
            r.set (ID::seqLength, 4.0f); sv.tick();
            const auto keep = sp.growLength; sp.growLength = nullptr;
            sv.setCursor (0, 3); sv.noteParked (60, -1); sv.tick();
            const bool bareWraps = sv.cursor() == 0 && lenOf (false) == 4;
            sp.growLength = keep;
            sv.stopCursor(); sv.setCursor (1, 15); sv.noteParked (60, -1); sv.tick(); sv.noteParked (60, -1); sv.tick();
            const bool laneB = lenOf (true) == 17 && lenOf (false) == 4 && sv.cursor() == 17 && sv.cursorLane() == 1;
            setB (ID::seqLength, 16.0f); sv.tick();
            expect (maxWraps && bareWraps && laneB && sv.cursor() < 0,
                    (juce::String ("STEP SEQ: at LEN 768 the ring goes back to step 1") + (maxWraps ? "" : " (FAILED)")
                     + ", so does a port that cannot grow" + (bareWraps ? "" : " (FAILED)")
                     + "; B's figure grows B's LEN only" + (laneB ? "" : " (FAILED)")).toRawUTF8());
            sv.setCursor (0, 0);
        }

        // --- a note played before the cursor was set is not written
        sv.stopCursor();
        expect (! sv.isArmed() && ! armedLane[0], "STEP SEQ: stopping disarms the lane");
        figA.clear();
        sv.noteParked (72, -1);
        sv.setCursor (0, 0); sv.tick();
        expect (! figA.on (0) && sv.cursor() == 0, "STEP SEQ: a note played before the cursor was set does not land in step 1");

        // --- ENTER, Shift+ENTER, SPACE, BACKSPACE, the arrows, ESC
        figA.setPitch (0, 7); figA.setAccent (0, true); figA.setGate (0, 50);
        notes.clear(); stepSec = 0.2;
        expect (sv.enter (false) && figA.on (0) && ! figA.accent (0) && figA.pitch (0) == 7 && sv.cursor() == 1,
                "STEP SEQ: ENTER switches the step on, plain - an accent goes, the pitch stays (15.9)");
        expect (sv.enter (true) && figA.on (1) && figA.accent (1) && ! notes.empty() && notes.back().vel == 1.0f,
                "STEP SEQ: Shift+ENTER switches it on accented, previewed hot");
        figA.setPitch (2, 5); figA.setOn (2, true);
        expect (sv.key (K (juce::KeyPress::spaceKey)) && ! figA.on (2) && figA.pitch (2) == 5 && sv.cursor() == 3,
                "STEP SEQ: SPACE switches the step off (a rest), keeps its pitch, moves on (2026-08-11)");
        figA.setPitch (2, 5); figA.setOn (2, true);
        expect (sv.key (K (juce::KeyPress::backspaceKey)) && sv.cursor() == 2 && ! figA.on (2) && figA.pitch (2) == 5,
                "STEP SEQ: BACKSPACE steps back and switches that step off, the pitch survives");
        sv.setCursor (0, 0);
        const bool on0 = figA.on (0);
        expect (sv.key (K (juce::KeyPress::backspaceKey)) && sv.cursor() == 0 && figA.on (0) == on0,
                "STEP SEQ: BACKSPACE on step 1 is taken and changes nothing");
        expect (sv.key (K (juce::KeyPress::leftKey)) && sv.cursor() == 0, "STEP SEQ: LEFT stops at step 1");
        sv.setCursor (0, 3);
        expect (sv.key (K (juce::KeyPress::rightKey)) && sv.cursor() == 3, "STEP SEQ: RIGHT stops at LEN");
        expect (! sv.key (K (juce::KeyPress::upKey)) && ! sv.key (K (juce::KeyPress::downKey)),
                "STEP SEQ: UP / DOWN are not the cursor's - the octave keys keep them");
        expect (sv.key (K (juce::KeyPress::escapeKey)) && sv.cursor() < 0, "STEP SEQ: ESC ends the writing");
        expect (! sv.enter (false) && ! sv.key (K (juce::KeyPress::spaceKey)) && ! sv.key (K (juce::KeyPress::escapeKey)),
                "STEP SEQ: without a cursor no key is taken");

        // --- the gate preview (2026-10-10): gate % of the step, TIE / SLIDE one step
        auto ticksUntilOff = [&]
        {
            notes.clear();
            int n = 0;
            for (; n < 400; ++n)
            {
                sv.tick();
                if (! notes.empty() && ! notes.back().on) return n + 1;
            }
            return -1;
        };
        stepSec = 1.0;
        sv.auditionGated (0, 0, false, 50);
        const int half = ticksUntilOff();
        sv.auditionGated (0, 0, false, StepPattern::kGateSlide);
        const int full = ticksUntilOff();
        expect (half == 15 && full == 30, ("STEP SEQ: the gate preview lasts gate % of the step (50 % of 1 s = 15 ticks, SLIDE = 30) - got "
                                           + juce::String (half) + " / " + juce::String (full)).toRawUTF8());
        sv.audition (1, 0, true, false);
        expect (! notes.empty() && notes.back().ch == SynthyProcessor::kAuditionChannelB, "STEP SEQ: layer B's step previews on B's channel (21.8)");
        sv.stopAudition();

        // --- the other lane takes the cursor; a pinned keyboard writes into its own layer only (22.20)
        sv.setCursor (0, 0);
        sv.noteParked (60, -1);
        sv.setCursor (1, 2);
        expect (! armedLane[0] && armedLane[1] && sv.cursorLane() == 1, "STEP SEQ: taking the cursor into B's figure disarms A");
        sv.tick();
        expect (! figB.on (2) && sv.cursor() == 2, "STEP SEQ: a note parked for A's figure does not land in B's");
        sv.noteParked (60, 0); sv.tick();
        expect (! figB.on (2), "STEP SEQ: a key of a keyboard pinned to A does not write into B's figure");
        sv.noteParked (60, 1); sv.tick();
        expect (figB.on (2) && sv.cursor() == 3, "STEP SEQ: a key of a keyboard pinned to B does");

        // --- the switch edge ends the writing, off AND on; being off alone does not (2026-11-23)
        setB (ID::seqOn, 0.0f); sv.tick();
        expect (sv.cursor() < 0, "STEP SEQ: switching the module off ends the writing");
        sv.setCursor (1, 0); sv.tick(); sv.noteParked (50, -1); sv.tick();
        expect (sv.cursor() == 1 && figB.on (0), "STEP SEQ: writing into a module that is off is allowed");
        setB (ID::seqOn, 1.0f); sv.tick();
        expect (sv.cursor() < 0, "STEP SEQ: switching it on ends the writing too");

        // --- 15.10: a cursor only inside the figure and only in a lane that is on screen
        r.set (ID::seqOn, 1.0f); r.set (ID::seqLength, 8.0f); sv.tick();
        const int startedAtLen = seqStarted;
        sv.setCursor (0, 8);   // step 9 of 8: a touch right of LEN
        const bool beyondRefused = sv.cursor() < 0 && ! armedLane[0] && seqStarted == startedAtLen;
        sv.setCursor (0, 7); sv.tick();
        const bool atLenStays = sv.cursor() == 7;   // the ring on step 8, LEN 8
        sv.noteParked (62, -1);
        r.set (ID::seqLength, 7.0f); sv.tick();
        const bool belowEnds = sv.cursor() < 0 && ! armedLane[0] && ! store.steps[0].on (7);   // ...and the parked note is dropped
        expect (beyondRefused && atLenStays && belowEnds,
                (juce::String ("STEP SEQ: no cursor behind LEN - a touch right of LEN sets none") + (beyondRefused ? "" : " (FAILED)")
                 + ", the ring on step 8 stays at LEN 8" + (atLenStays ? "" : " (FAILED)") + " and ends at LEN 7, with the parked note"
                 + (belowEnds ? "" : " (FAILED)")).toRawUTF8());
        setB (ID::seqLength, 16.0f);
        sv.setCursor (0, 2);
        sv.setSeen (1, false);
        const bool otherLaneStays = sv.cursor() == 2 && sv.cursorLane() == 0;
        const int startedSeen = seqStarted;
        sv.setCursor (1, 0);   // Record, a pad, a reset on the lane that is not shown
        const bool unseenRefused = sv.cursor() == 2 && sv.cursorLane() == 0 && armedLane[0] && ! armedLane[1] && seqStarted == startedSeen && ! sv.canWrite (1);
        sv.setSeen (0, false);
        const bool hiddenEnds = sv.cursor() < 0 && ! armedLane[0];
        sv.setSeen (0, true); sv.setSeen (1, true);
        sv.setCursor (1, 0);
        expect (otherLaneStays && unseenRefused && hiddenEnds && sv.cursor() == 0 && sv.cursorLane() == 1,
                (juce::String ("STEP SEQ: no cursor out of sight - an unseen lane refuses one and leaves the other lane's alone") + (unseenRefused ? "" : " (FAILED)")
                 + ", a lane that goes out of sight ends its own" + (hiddenEnds ? "" : " (FAILED)") + ", seen again it writes").toRawUTF8());
        sv.stopCursor();

        // --- pages (16.3)
        r.set (ID::seqLength, 200.0f);
        sv.setCursor (0, 100);
        expect (sv.shownPage (0) == 2 && sv.follow (0), "STEP SEQ: the shown page follows the cursor; FOLLOW stays latched");
        playing[0] = 10; sv.tick();
        expect (sv.shownPage (0) == 2, "STEP SEQ: FOLLOW does not flip the page away under the cursor");
        sv.stopCursor(); sv.tick();
        expect (sv.shownPage (0) == 0, "STEP SEQ: without a cursor FOLLOW shows the playing page");
        sv.setPage (0, 3, true); sv.tick();
        expect (sv.shownPage (0) == 3 && ! sv.follow (0), "STEP SEQ: a page button pauses FOLLOW");
        sv.setFollow (0, true);
        expect (sv.shownPage (0) == 0 && sv.follow (0), "STEP SEQ: re-latching FOLLOW jumps to the playing page");
        playing[0] = -1;

        // --- the note boxes are re-texted when the reference moves
        sv.tick();
        const int before = refreshes;
        sv.tick();
        const bool quiet = refreshes == before;
        octave = 5; sv.tick();
        const bool onOctave = refreshes == before + 1;
        latch[1] = 40; sv.tick();
        expect (quiet && onOctave && refreshes == before + 2 && sv.pitchReference (0) == 60 && sv.pitchReference (1) == 40,
                "STEP SEQ: the note boxes are re-texted when the octave or a latch moves the reference, not otherwise");
        latch[1] = -1; octave = 4;

        // --- shutdown
        sv.setCursor (0, 0); sv.audition (0, 0, true);
        notes.clear(); sv.shutdown();
        expect (! armedLane[0] && ! armedLane[1] && notes.size() == 1 && ! notes[0].on, "STEP SEQ: a closing window leaves no lane armed and no preview sounding");
        sv.stopCursor();

        // ================= PERC =================
        auto& beat = store.perc;
        r.set (ID::percOn, 1.0f); r.set (ID::percLength, 4.0f); r.set (ID::percLane, 2.0f); r.set (ID::percVel, 0.0f);
        pv.tick();
        sv.setCursor (0, 1);
        const int startedBefore = percStarted;
        pv.setRing (1);
        expect (pv.ring() == 1 && sv.cursor() < 0 && percStarted == startedBefore + 1, "PERC: setting the ring ends STEP SEQ's cursor - one writing surface");
        sv.setCursor (0, 0);
        expect (pv.ring() < 0, "PERC: a STEP SEQ cursor ends the ring");
        sv.stopCursor();

        pv.setRing (0);
        percHits.clear();
        expect (pv.enter (false) && beat.velocity (1, 0) == 127 && pv.ring() == 1 && percHits.size() == 1 && percHits[0] == std::make_pair (1, 127),
                "PERC: ENTER writes a full hit into the selected lane's cell, sounds it, moves on");
        expect (pv.enter (true) && beat.velocity (1, 1) == 64 && percHits.back().second == 127,
                "PERC: Shift+ENTER writes a soft hit; with VELOCITY off it is heard at full strength");
        r.set (ID::percVel, 1.0f);
        pv.setRing (1); pv.enter (true);
        expect (percHits.back().second == 64, "PERC: with VELOCITY on the soft hit is heard soft");
        const auto hitsBefore = percHits.size();
        expect (pv.key (K (juce::KeyPress::spaceKey)) && beat.velocity (1, 2) == 0 && percHits.size() == hitsBefore && pv.ring() == 3,
                "PERC: SPACE writes a rest, silently");
        pv.enter (false);
        expect (pv.ring() == 0, "PERC: past LEN the ring is back on step 1");
        pv.setRing (2);
        expect (pv.key (K (juce::KeyPress::backspaceKey)) && pv.ring() == 1 && beat.velocity (1, 1) == 0, "PERC: BACKSPACE steps back and clears that cell");
        expect (pv.key (K (juce::KeyPress::rightKey)) && pv.key (K (juce::KeyPress::rightKey)) && pv.key (K (juce::KeyPress::rightKey)) && pv.ring() == 3,
                "PERC: RIGHT stops at LEN");
        r.set (ID::percLane, 1.0f);
        expect (pv.key (K (juce::KeyPress::upKey)) && pv.ring() == 3, "PERC: UP on lane 1 is taken and goes nowhere (2026-12-14)");
        r.set (ID::percLane, 8.0f);
        expect (pv.key (K (juce::KeyPress::downKey)) && pv.ring() == 3, "PERC: DOWN on lane 8 likewise");
        expect (pv.key (K (juce::KeyPress::escapeKey)) && pv.ring() < 0 && ! pv.key (K (juce::KeyPress::escapeKey)) && ! pv.enter (false),
                "PERC: ESC ends the ring; without a ring no key is taken");

        // --- the ring ends: switched, LEN below it, hidden
        r.set (ID::percOn, 0.0f); pv.tick();
        pv.setRing (1); pv.tick();
        expect (pv.ring() == 1, "PERC: the ring may be set while PERC is off");
        r.set (ID::percOn, 1.0f); pv.tick();
        expect (pv.ring() < 0, "PERC: switching PERC ends the ring");
        pv.setRing (3); r.set (ID::percLength, 3.0f); pv.tick();
        expect (pv.ring() < 0, "PERC: LEN falling to the ring's step ends it");
        pv.setRing (1); percShown = false; pv.tick();
        expect (pv.ring() < 0, "PERC: a hidden PERC ends the ring - an unseen ring takes no keys");
        percShown = true;

        // --- pages
        r.set (ID::percLength, 200.0f);
        pv.setRing (100);
        percPlaying = 10; pv.tick();
        expect (pv.shownPage() == 2 && pv.follow(), "PERC: the page follows the ring and stays with it while the pattern plays elsewhere");
        pv.stopRing(); pv.tick();
        expect (pv.shownPage() == 0, "PERC: without a ring FOLLOW shows the playing page");
        pv.setPage (3, true); pv.tick();
        const bool paused = pv.shownPage() == 3 && ! pv.follow();
        pv.setFollow (true);
        expect (paused && pv.shownPage() == 0, "PERC: a page button pauses FOLLOW; re-latching jumps to the playing page");
        percPlaying = -1;

        // --- live recording: one place, and only an accepted start is a writing surface (22.10)
        sv.setCursor (0, 0);
        percAccepts = false; pv.setRecording (true);
        expect (sv.cursor() == 0 && ! percRec, "PERC: a refused recording leaves STEP SEQ's cursor");
        percAccepts = true; pv.setRecording (true);
        expect (sv.cursor() < 0 && percRec, "PERC: an accepted recording ends it");
        sv.setCursor (0, 0);
        expect (! percRec, "PERC: a STEP SEQ cursor ends the recording");
        pv.setRecording (true); const int s0 = percStarted; pv.setRecording (false);
        expect (! percRec && percStarted == s0, "PERC: ending a recording is no writing surface");
        sv.stopCursor();

        // --- x2 (2026-08-30): the pattern behind itself, strengths kept (22.10), partial at the cap
        beat.clear();
        r.set (ID::percLength, 4.0f);
        beat.setVelocity (0, 0, 127); beat.setVelocity (3, 2, 64);
        pv.doublePattern();
        expect ((int) apvts.getRawParameterValue (ID::percLength)->load() == 8 && beat.velocity (0, 4) == 127 && beat.velocity (3, 6) == 64 && beat.velocity (0, 5) == 0,
                "PERC: x2 repeats the pattern behind itself, strengths kept, LEN doubled");
        beat.clear();
        r.set (ID::percLength, 500.0f);
        beat.setVelocity (0, 0, 127); beat.setVelocity (0, 300, 127);
        pv.doublePattern();
        expect ((int) apvts.getRawParameterValue (ID::percLength)->load() == PercSequencer::kMaxSteps && beat.velocity (0, 500) == 127 && beat.velocity (0, 767) == 0,
                "PERC: x2 short of the cap copies what still fits");
        pv.doublePattern();
        expect ((int) apvts.getRawParameterValue (ID::percLength)->load() == PercSequencer::kMaxSteps, "PERC: x2 at the cap does nothing");
        beat.clear();
        for (auto& f : store.steps) f.clear();
    }

    // ---- Two module rules that live in editor closures today (Story 2.5, Stage 0) ----------------------
    // Written BEFORE the bodies move out of the editor, against the descriptors the editor builds: the
    // SAMPLER's pick rule (a mapped set is an instrument) and the WAVETABLE's reset rule. They touch only
    // the parameters and a store, so they run without a window. After the move the same checks must pass.
    void moduleRuleChecks()
    {
        using namespace Parameters;
        std::cout << "Module rules in descriptor closures: SAMPLER pick, WAVETABLE reset (Story 2.5)" << std::endl;
        const juce::String bp (Modules::kLayerBPrefix);
        Rig r;
        std::map<juce::String, rack::ModuleDescriptor> mods;   // id (B's with the prefix) -> a copy; closures live while the editor does
        const bool wasSuspended = PresetIO::writesSuspended();
        PresetIO::writesSuspended() = true;                    // building the editor must not touch the player's settings files
        rack::descriptorTap() = [&mods] (const rack::ModuleDescriptor& d) { mods[d.id] = d; };
        auto editor = std::make_unique<SynthyEditor> (*r.p);
        rack::descriptorTap() = nullptr;
        PresetIO::writesSuspended() = wasSuspended;

        auto raw = [&r] (const juce::String& id) { return r.p->getAPVTS().getRawParameterValue (id)->load(); };
        auto set = [&r] (const juce::String& id, float v) { setParam (*r.p, id, v); };
        const juce::StringArray gens { ID::oscOn (1), ID::oscOn (2), ID::oscOn (3), ID::subOn, ID::noiseOn, ID::karplusOn, ID::wavetableOn };

        // -- SAMPLER: the pick hook of SET ------------------------------------------------------------
        auto pickOf = [&mods] (const juce::String& moduleId, const juce::String& setId) -> std::function<void (int)>
        {
            for (const auto& el : mods[moduleId].body)
                if (auto* c = std::get_if<rack::Combo> (&el); c != nullptr && c->paramId == setId) return c->onUserSelect;
            return {};
        };
        auto pickA = pickOf ("sampler", ID::samplerSet), pickB = pickOf ("bsampler", bp + ID::samplerSet);
        expect (pickA != nullptr && pickB != nullptr, "SAMPLER A and B: SET carries a pick hook");
        {
            // CHORUS (21.18): each TYPE has its own RATE, DEPTH and MIX; a pick swaps them, per layer.
            auto typeA = pickOf ("chorus", ID::chorusType), typeB = pickOf ("bchorus", bp + ID::chorusType);
            bool ok = typeA != nullptr && typeB != nullptr;
            auto near = [&raw] (const juce::String& id, float v) { return std::abs (raw (id) - v) < 1.0e-4f; };
            if (ok)
            {
                // the Ensemble plays (the default), dialled to 0.8 Hz / 9 ms / MIX 1
                set (ID::chorusRate, 0.8f); set (ID::chorusDepth, 0.009f); set (ID::chorusMix, 1.0f);
                set (ID::chorusType, 0.0f); typeA (0);
                const bool first = near (ID::chorusRate, 1.5f) && near (ID::chorusDepth, 0.005f) && near (ID::chorusMix, 0.5f);   // never used: factory
                set (ID::chorusRate, 3.0f); set (ID::chorusMix, 0.2f);
                set (ID::chorusType, 1.0f); typeA (1);
                const bool back = near (ID::chorusRate, 0.8f) && near (ID::chorusDepth, 0.009f) && near (ID::chorusMix, 1.0f);
                set (ID::chorusType, 0.0f); typeA (0);
                const bool again = near (ID::chorusRate, 3.0f) && near (ID::chorusDepth, 0.005f) && near (ID::chorusMix, 0.2f);
                const bool otherLayer = near (bp + ID::chorusRate, 1.5f) && near (bp + ID::chorusMix, 0.5f);
                // a preset load forgets what was put away: the other type starts at the factory setting
                const auto tmp = juce::File::createTempFile (".jass");
                PresetIO::saveToFile (r.p->getAPVTS(), tmp, "chorus memory");
                PresetIO::loadPreset (r.p->getAPVTS(), tmp, PresetIO::LoadScope::Whole);
                tmp.deleteFile();
                set (ID::chorusType, 1.0f); typeA (1);
                const bool forgotten = near (ID::chorusRate, 1.5f) && near (ID::chorusDepth, 0.005f) && near (ID::chorusMix, 0.5f);
                ok = first && back && again && otherLayer && forgotten;
                if (! ok) std::cout << "        first " << first << " back " << back << " again " << again << " other layer " << otherLayer << " forgotten " << forgotten << std::endl;
                for (const auto& pre : { juce::String(), bp })
                { set (pre + ID::chorusType, 1.0f); set (pre + ID::chorusRate, 1.5f); set (pre + ID::chorusDepth, 0.005f); set (pre + ID::chorusMix, 0.5f); }
                r.p->getAPVTS().state.removeProperty ("chorusOtherType", nullptr);
            }
            expect (ok, "CHORUS: a pick of TYPE puts the left type's RATE, DEPTH and MIX away and brings the picked type's back - the factory setting the first time and after a preset load; layer B untouched");

            // Review 2026-12-29. The A+B view: the pick on A's frame switches B with B's OWN memory;
            // linked editing does not drag B's knobs by A's distance.
            {
                auto& st = r.p->getAPVTS().state;
                bool linked = typeA != nullptr;
                if (linked)
                {
                    set (ID::chorusMix, 1.0f); set (bp + ID::chorusMix, 0.4f);          // both play the Ensemble
                    set (ID::layerFocus, 2.0f);
                    set (ID::chorusType, 0.0f); typeA (0);
                    const bool toChorus = near (ID::chorusMix, 0.5f) && near (bp + ID::chorusMix, 0.5f) && near (bp + ID::chorusType, 0.0f);
                    set (ID::chorusType, 1.0f); typeA (1);
                    const bool backBoth = near (ID::chorusMix, 1.0f) && near (bp + ID::chorusMix, 0.4f) && near (bp + ID::chorusType, 1.0f);
                    // B already plays the picked type: its knobs stay where they are
                    set (ID::layerFocus, 0.0f);
                    set (ID::chorusType, 0.0f); typeA (0);                               // A alone goes to Chorus
                    set (ID::layerFocus, 2.0f);
                    set (ID::chorusType, 1.0f); typeA (1);                               // A joins B's Ensemble
                    const bool bStays = near (bp + ID::chorusMix, 0.4f) && near (bp + ID::chorusRate, 1.5f) && near (ID::chorusMix, 1.0f);
                    set (ID::layerFocus, 0.0f);
                    linked = toChorus && backBoth && bStays;
                    if (! linked) std::cout << "        to chorus " << toChorus << " back " << backBoth << " b stays " << bStays << std::endl;
                    // RESET and a load into one layer forget what was put away, like a preset load
                    const bool kept = st.hasProperty ("chorusOtherType") && st.hasProperty ("chorusOtherTypeb");
                    const auto tmp = juce::File::createTempFile (".jass");
                    PresetIO::saveToFile (r.p->getAPVTS(), tmp, "chorus memory");
                    PresetIO::loadIntoLayerB (r.p->getAPVTS(), tmp);
                    tmp.deleteFile();
                    const bool layerLoad = st.hasProperty ("chorusOtherType") && ! st.hasProperty ("chorusOtherTypeb");
                    r.p->resetToDefault();
                    const bool reset = ! st.hasProperty ("chorusOtherType");
                    linked = linked && kept && layerLoad && reset;
                    if (! (kept && layerLoad && reset)) std::cout << "        kept " << kept << " layer load " << layerLoad << " reset " << reset << std::endl;
                }
                expect (linked, "CHORUS in the A+B view: a pick of TYPE switches B with B's own RATE, DEPTH and MIX, a B that already plays the type keeps its knobs; a load into layer B forgets B's put-away type, RESET both");
            }
            // An older DAW project reads B's TYPE as Chorus: that B is still untouched (no LayerB in a saved preset).
            {
                r.p->resetToDefault();
                const bool fresh = PresetIO::layerBIsDefault (r.p->getAPVTS());
                set (bp + ID::chorusType, 0.0f);
                const bool older = PresetIO::layerBIsDefault (r.p->getAPVTS());
                set (bp + ID::chorusOn, 1.0f);
                const bool used = ! PresetIO::layerBIsDefault (r.p->getAPVTS());
                set (bp + ID::chorusOn, 0.0f); set (bp + ID::chorusType, 1.0f);
                expect (fresh && older && used, "a layer B whose only difference is the TYPE an older project reads as (Chorus) is still an untouched B; with its CHORUS on it is not");
            }
            // A flat legacy file is from before TYPE: the Chorus, on every way in (the batch conversion too).
            {
                auto* flat = new juce::DynamicObject();
                flat->setProperty ("FormatVersion", 2);
                flat->setProperty ("ChorusEnabled", true);
                PresetIO::applyVarFlatLegacy (r.p->getAPVTS(), juce::var (flat));
                const bool chorus = near (ID::chorusType, 0.0f) && raw (ID::chorusOn) > 0.5f;
                r.p->resetToDefault();
                expect (chorus && near (ID::chorusType, 1.0f), "a flat legacy preset with its chorus on plays the Chorus, not the Ensemble");
            }
            // '(no kit)' has no name; RANDOM stays inside the library.
            {
                const int sets = SampleBankStore::instance().getNumSets();
                set (ID::percKit, 0.0f);
                const bool noName = PresetIO::currentSetName (r.p->getAPVTS(), ID::percKit).isEmpty();
                const auto saved = PresetIO::toVar (r.p->getAPVTS(), "no kit");
                const bool noFile = ! saved["LayerA"]["Perc"].hasProperty ("File") && ! saved["Instrument"]["Perc"].hasProperty ("File") && ! saved["Perc"].hasProperty ("File");
                bool inside = true;
                for (int i = 0; i < 24; ++i)
                {
                    r.p->randomize();
                    inside = inside && (int) raw (ID::samplerSet) < juce::jmax (1, sets) && (int) raw (ID::percKit) <= sets;
                }
                r.p->resetToDefault();
                expect (sets > 0 && noName && noFile && inside,
                        ("KIT '(no kit)' has no name and writes none into a preset; 24 RANDOM rolls keep SET and KIT inside the library of " + juce::String (sets)).toRawUTF8());
            }
        }
        if (pickA && pickB)
        {
            auto& store = SampleBankStore::instance();
            // Through the store's own loaders, from a temp folder: one file = a single sample, a folder of
            // "<name>_<note>.wav" files = a mapped set.
            const auto tmp = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("jass-selftest-sets");
            tmp.deleteRecursively();
            auto writeWav = [] (const juce::File& f)
            {
                f.getParentDirectory().createDirectory();
                juce::AudioBuffer<float> buf (1, 2048);
                for (int i = 0; i < 2048; ++i) buf.setSample (0, i, std::sin ((float) i * 0.05f));
                juce::WavAudioFormat fmt;
                if (auto out = std::unique_ptr<juce::FileOutputStream> (f.createOutputStream()))
                    if (auto w = std::unique_ptr<juce::AudioFormatWriter> (fmt.createWriterFor (out.get(), 44100.0, 1, 16, {}, 0)))
                    { out.release(); w->writeFromAudioSampleBuffer (buf, 0, 2048); }
            };
            writeWav (tmp.getChildFile ("selftest-single.wav"));
            writeWav (tmp.getChildFile ("selftest-mapped").getChildFile ("tone_C3.wav"));
            writeWav (tmp.getChildFile ("selftest-mapped").getChildFile ("tone_C4.wav"));
            // The store never unloads and holds 32 sets at most (a player's machine may be full): take a
            // set of each kind that is already there, stage only the kind that is missing.
            int single = -1, mapped = -1;
            for (int i = 0; i < store.getNames().size(); ++i)
                if (const auto* st = store.getSet (i))
                    (st->isMapped() ? mapped : single) = i;
            juce::String err1, err2;
            if (single < 0) single = store.loadFile (tmp.getChildFile ("selftest-single.wav"), &err1);
            if (mapped < 0) mapped = store.loadFolder (tmp.getChildFile ("selftest-mapped"), &err2);
            if (single < 0 || mapped < 0)
                std::cout << "        store holds " << store.getNames().size() << " sets; single: " << err1 << "; mapped: " << err2 << std::endl;
            tmp.deleteRecursively();
            auto arm = [&] (const juce::String& pre)   // a looping, stretched one-sample patch, nothing else sounding anywhere
            {
                for (const juce::String& l : { juce::String(), bp })
                {
                    set (l + ID::mixModeOn, 0.0f);
                    for (const auto& g : gens) set (l + g, 0.0f);
                    set (l + ID::samplerOn, 0.0f);
                    set (l + ID::adsrOn, 1.0f);
                    set (l + ID::samplerMode, 1.0f); set (l + ID::samplerStretch, 1.0f); set (l + ID::samplerRelease, 0.0f);
                }
                set (pre + ID::samplerOn, 1.0f);
                set (ID::outputMode, (float) (int) OutputMode::Kunstkopf);
            };
            auto state = [&] (const juce::String& pre)
            {
                return std::tuple<int, bool, float, bool, int> { (int) raw (pre + ID::samplerMode), raw (pre + ID::samplerStretch) > 0.5f,
                                                                 raw (pre + ID::samplerRelease), raw (pre + ID::adsrOn) > 0.5f, (int) raw (ID::outputMode) };
            };
            const int pan = (int) OutputMode::StereoPan, kk = (int) OutputMode::Kunstkopf;
            auto near = [] (float a, float b) { return std::abs (a - b) < 0.01f; };
            const bool staged = mapped >= 0 && single >= 0 && store.getSet (mapped)->isMapped() && ! store.getSet (single)->isMapped();
            expect (staged, "a mapped and a single-sample set are in the store");
            if (staged)

            for (int li = 0; li < 2; ++li)
            {
                const juce::String pre = li == 0 ? juce::String() : bp, other = li == 0 ? bp : juce::String();
                const auto& pick = li == 0 ? pickA : pickB;
                const juce::String name = li == 0 ? "A" : "B";

                arm (pre); pick (mapped);
                auto [mode, stretch, rel, adsr, out] = state (pre);
                const bool sole = mode == 0 && ! stretch && near (rel, 2.16f) && ! adsr && out == pan;
                const bool otherLayerKept = state (other) == std::tuple<int, bool, float, bool, int> { 1, true, 0.0f, true, pan };
                expect (sole && otherLayerKept, ("SAMPLER " + name + ", mapped set, nothing else sounds: One-Shot, STRETCH off, REL 2.16 s, ENVELOPE off, Stereo-Pan - the other layer's SAMPLER and ENVELOPE untouched").toRawUTF8());

                arm (pre); set (pre + ID::oscOn (2), 1.0f); pick (mapped);
                std::tie (mode, stretch, rel, adsr, out) = state (pre);
                expect (mode == 0 && ! stretch && near (rel, 2.16f) && adsr && out == kk, ("SAMPLER " + name + ", an oscillator of the layer on: the ENVELOPE and the output mode stay").toRawUTF8());

                arm (pre); set (other + ID::noiseOn, 1.0f); pick (mapped);
                std::tie (mode, stretch, rel, adsr, out) = state (pre);
                expect (mode == 0 && ! adsr && out == kk, ("SAMPLER " + name + ", only the other layer sounds: ENVELOPE off, the output mode stays").toRawUTF8());

                arm (pre); set (pre + ID::samplerRelease, 0.5f); pick (mapped);
                expect (near (raw (pre + ID::samplerRelease), 0.5f), ("SAMPLER " + name + ": a REL the player set survives the pick").toRawUTF8());

                arm (pre); pick (single);
                expect (state (pre) == std::tuple<int, bool, float, bool, int> { 1, true, 0.0f, true, kk }, ("SAMPLER " + name + ", single-sample set: nothing changes").toRawUTF8());
            }
        }

        // -- WAVETABLE: reset drops the loaded banks, unless the other layer plays one -------------------
        {
            auto& store = WavetableBankStore::instance();
            const int builtIn = store.getBuiltInCount();
            const auto wav = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("jass-selftest-bank.wav");
            wav.deleteFile();
            {
                juce::AudioBuffer<float> buf (1, 4096);
                for (int i = 0; i < 4096; ++i) buf.setSample (0, i, std::sin ((float) i * 0.01f));
                juce::WavAudioFormat fmt;
                if (auto out = std::unique_ptr<juce::FileOutputStream> (wav.createOutputStream()))
                    if (auto w = std::unique_ptr<juce::AudioFormatWriter> (fmt.createWriterFor (out.get(), 44100.0, 1, 16, {}, 0)))
                    { out.release(); w->writeFromAudioSampleBuffer (buf, 0, 4096); }
            }
            auto resetA = mods["wavetable"].onReset, resetB = mods["bwavetable"].onReset;
            expect (resetA != nullptr && resetB != nullptr && builtIn > 0, "WAVETABLE A and B carry a reset rule");
            if (resetA && resetB)
            {
                auto count = [&store] { return store.getNames().size(); };
                bool ok = true;
                for (int li = 0; li < 2; ++li)
                {
                    const juce::String other = li == 0 ? bp : juce::String();
                    const auto& reset = li == 0 ? resetA : resetB;
                    const int user = store.loadWav (wav);
                    ok = ok && user == builtIn && count() == builtIn + 1;
                    set (other + ID::wavetableBank, (float) user);
                    reset();
                    ok = ok && count() == builtIn + 1;          // the other layer plays the loaded bank: kept
                    set (other + ID::wavetableBank, 0.0f);
                    reset();
                    ok = ok && count() == builtIn;              // nobody else needs it: back to the standard list
                }
                expect (ok, "WAVETABLE reset on A and on B: a loaded bank stays while the other layer plays it, else the list is the built-ins again");
            }
            store.resetToBuiltIns();
            wav.deleteFile();
        }
        // -- MOD MATRIX: PARAM lists the picked module's parameters; a MOD change snaps a PARAM out of range ----
        // (The dump shows these two closures as "present" only - Story 2.5, review 2.)
        for (int li = 0; li < 2; ++li)
        {
            const juce::String pre = li == 0 ? juce::String() : bp, other = li == 0 ? bp : juce::String();
            const auto& d = mods[pre + "modmatrix"];
            int bigModule = 1, smallModule = 1;   // catalog indices: most and fewest parameters
            for (int m = 1; m < ModDest::kNumModules; ++m)
            {
                if (ModDest::numParams (m) > ModDest::numParams (bigModule))   bigModule = m;
                if (ModDest::numParams (m) < ModDest::numParams (smallModule)) smallModule = m;
            }
            bool lists = true, clamps = true, keeps = true, sorted = true, quant = true, active = true;
            lists = lists && (int) d.comboDeps.size() == ModMatrixConfig::kNumSlots && d.slotActivity.groupSize == 5 && d.slotActivity.isActive != nullptr;
            for (int n = 1; n <= ModMatrixConfig::kNumSlots && lists; ++n)
            {
                const juce::String modId = pre + ID::modSlotModule (n), parId = pre + ID::modSlotParam (n);
                const rack::Combo *modCombo = nullptr, *parCombo = nullptr, *quantCombo = nullptr;
                for (const auto& el : d.body)
                    if (auto* c = std::get_if<rack::Combo> (&el))
                    {
                        if (c->paramId == modId) modCombo = c;
                        if (c->paramId == parId) parCombo = c;
                        if (c->paramId == pre + ID::modSlotQuant (n)) quantCombo = c;
                    }
                const auto& dep = d.comboDeps[(size_t) (n - 1)];
                auto* provider = parCombo != nullptr ? std::get_if<std::function<juce::StringArray()>> (&parCombo->items) : nullptr;
                if (modCombo == nullptr || provider == nullptr || quantCombo == nullptr || ! quantCombo->activeWhen || ! modCombo->itemValues
                    || dep.watchParamId != modId || dep.refreshParamId != parId || ! dep.onWatchChanged) { lists = false; break; }

                // MOD: Off first, then by name; every catalog module once
                const auto order = modCombo->itemValues();
                const auto* names = std::get_if<juce::StringArray> (&modCombo->items);
                sorted = sorted && modCombo->indexIsValue && names != nullptr && order.size() == ModDest::kNumModules && names->size() == order.size() && order[0] == 0;
                for (int i = 0; sorted && i < order.size(); ++i)
                    sorted = (*names)[i] == ModDest::moduleLabel (order[i]) && (i < 2 || (*names)[i - 1].compareIgnoreCase ((*names)[i]) <= 0);

                for (int m : { 0, smallModule, bigModule })
                {
                    set (modId, (float) m);
                    const auto items = (*provider)();
                    lists = lists && parCombo->indexIsValue && items.size() == ModDest::numParams (m);
                    for (int q = 0; lists && q < items.size(); ++q) lists = items[q] == ModDest::paramLabel (m, q);
                    active = active && d.slotActivity.isActive (n - 1) == (m != 0);
                }
                set (other + ID::modSlotModule (n), 0.0f);
                active = active && d.slotActivity.isActive (n - 1);              // still this layer's slot

                const int last = ModDest::numParams (bigModule) - 1;
                set (modId, (float) bigModule); set (parId, (float) last);
                set (other + ID::modSlotParam (n), (float) last);
                dep.onWatchChanged (bigModule);
                keeps = keeps && (int) raw (parId) == last;                      // in range: untouched
                dep.onWatchChanged (smallModule);
                clamps = clamps && ((int) raw (parId) == (last < ModDest::numParams (smallModule) ? last : 0))
                                && (int) raw (other + ID::modSlotParam (n)) == last;   // the other layer's slot is not this one's

                // QUANT is live on a FREQ routing only
                for (int m = 1; m < ModDest::kNumModules; ++m)
                    for (int q = 0; q < ModDest::numParams (m); ++q)
                    {
                        set (modId, (float) m); set (parId, (float) q);
                        quant = quant && quantCombo->activeWhen() == (ModDest::targetOf (m, q) == LFOTarget::Frequency);
                    }
                set (modId, 0.0f); set (parId, 0.0f); set (other + ID::modSlotParam (n), 0.0f);
            }
            const juce::String name = li == 0 ? "A" : "B";
            expect (lists,  ("MOD MATRIX " + name + ": every slot's PARAM lists the parameters of the module its MOD shows").toRawUTF8());
            expect (sorted, ("MOD MATRIX " + name + ": MOD shows Off, then every catalog module by name, mapped back to its index").toRawUTF8());
            expect (keeps && clamps, ("MOD MATRIX " + name + ": a MOD change snaps a PARAM beyond the new module's list to 0, leaves one in range and the other layer alone").toRawUTF8());
            expect (quant,  ("MOD MATRIX " + name + ": QUANT is live exactly on a FREQ routing").toRawUTF8());
            expect (active, ("MOD MATRIX " + name + ": a slot counts as active when its MOD is not Off").toRawUTF8());
        }
        mods.clear();     // the copies' closures point into the editor
        editor.reset();
    }

    // ---- Story 21.15: CROSS MOD RATIO - the SRC locked to DEST x a whole number -----------------------
    void mixRatioChecks()
    {
        using namespace Parameters;
        std::cout << "CROSS MOD RATIO (Story 21.15)" << std::endl;
        const juce::String bp (Modules::kLayerBPrefix);
        auto raw = [] (Rig& r, const juce::String& id) { return r.p->getAPVTS().getRawParameterValue (id)->load(); };
        const juce::StringArray labels { "FREE", "1/2", "1", "2", "3", "4", "5", "6", "7", "8" };
        const double factors[10] = { 0.0, 0.5, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0 };
        enum { kFree = 0, kHalf = 1, kOne = 2, kTwo = 3, kThree = 4 };

        {   // the choice: after DEST, FREE by default, labels == factors; when RATIO drives the SRC
            const auto spec = Modules::crossmod();
            const auto& ratio = spec.params[spec.params.size() - 2];   // 21.16: only HQ comes after it
            bool ok = ratio.id == juce::String (ID::mixRatio) && ratio.choices == labels && ratio.defaultValue == 0.0f;
            for (int i = 1; i < 10; ++i) ok = ok && mixRatioFactor (i) == factors[i];
            Rig r;
            expect (ok && raw (r, ID::mixRatio) == 0.0f && raw (r, bp + ID::mixRatio) == 0.0f,
                    "RATIO follows DEST, FREE by default on A and B, label order == factor order");
            const auto fm = MixMode::FM;
            expect (mixRatioDrivesSrc (true, fm, 0, 1, kTwo) && mixRatioDrivesSrc (true, MixMode::RingMod, 3, 0, kHalf)
                        && ! mixRatioDrivesSrc (true, fm, 0, 1, kFree) && ! mixRatioDrivesSrc (false, fm, 0, 1, kTwo)
                        && ! mixRatioDrivesSrc (true, fm, 1, 1, kTwo) && ! mixRatioDrivesSrc (true, MixMode::Sync, 0, 1, kTwo),
                    "RATIO drives the SRC only with CROSS MOD on, SRC != DEST and a number set - and never in SYNC");
        }
        {   // persistence by label, A and B; a preset without the field keeps FREE
            Rig built;
            setParam (*built.p, ID::layerFocus, 2.0f);
            setParam (*built.p, ID::mixRatio, (float) kHalf); setParam (*built.p, bp + ID::mixRatio, (float) kTwo);
            const auto var = PresetIO::toVar (built.p->getAPVTS(), "ratio");
            const auto json = juce::JSON::toString (var, false, 12);
            Rig fresh;
            PresetIO::applyVar (fresh.p->getAPVTS(), juce::JSON::parse (json));
            expect (var["LayerA"]["CrossMod"]["Ratio"].toString() == "1/2" && var["LayerB"]["CrossMod"]["Ratio"].toString() == "2"
                        && juce::roundToInt (raw (fresh, ID::mixRatio)) == kHalf && juce::roundToInt (raw (fresh, bp + ID::mixRatio)) == kTwo,
                    "save -> load: Ratio written as '1/2' (A) and '2' (B) and read back");
            auto old = juce::JSON::parse (json);
            for (const char* lay : { "LayerA", "LayerB" })
                old[juce::Identifier (lay)]["CrossMod"].getDynamicObject()->removeProperty ("Ratio");
            Rig older;
            PresetIO::applyVar (older.p->getAPVTS(), old);
            expect (raw (older, ID::mixRatio) == 0.0f && raw (older, bp + ID::mixRatio) == 0.0f, "a preset without Ratio loads as FREE");
        }

        // Sine SRC (crooked FREQ unless said) onto sine DEST at 262 Hz, nothing else sounding.
        struct P { int ratio = 0; float srcFreq = 300.0f; int src = 1; int dest = 0; int mode = (int) MixMode::FM; bool mixOn = true;
                   const char* slotModule = nullptr; int slotParam = 0; float srcDual = 0.0f, destDual = 0.0f; bool layerB = false;
                   bool bend = false; float pitchEnv = 0.0f; bool fromNoteOn = false; bool sub = false; float destAmp = 0.6f; };
        constexpr float kDestHz = 262.0f;
        auto held = [&] (const P& p, int note = 60, double seconds = 2.0)
        {
            Rig r;
            const juce::String pre = p.layerB ? bp : juce::String();
            if (p.layerB) { setParam (*r.p, ID::layerFocus, 1.0f); setParam (*r.p, ID::layerALevel, 0.0f); }
            for (const juce::String& off : std::initializer_list<juce::String> { ID::filterOn, ID::distortionOn, ID::formantOn, ID::wavefoldOn,
                                     ID::bitcrushOn, ID::phaserOn, ID::delayOn, ID::chorusOn, ID::reverbOn, ID::lfoOn (1), ID::modMatrixOn })
                setParam (*r.p, pre + off, 0.0f);
            setParam (*r.p, ID::stereoOn, 0.0f); setParam (*r.p, ID::compOn, 0.0f);
            setParam (*r.p, ID::outputMode, (float) (int) OutputMode::StereoPan);
            setParam (*r.p, pre + ID::sustain, 1.0f);
            setParam (*r.p, pre + ID::mixSrcA, (float) p.src); setParam (*r.p, pre + ID::mixSrcB, (float) p.dest);
            setParam (*r.p, pre + ID::mixMode, (float) p.mode); setParam (*r.p, pre + ID::mixRatio, (float) p.ratio);
            for (int i = 0; i < 3; ++i)
            {
                const juce::String on = pre + ID::oscOn (i + 1);
                setParam (*r.p, on, i == p.src || i == p.dest ? 1.0f : 0.0f);
                setParam (*r.p, pre + ID::oscWave (i + 1), (float) (int) WaveformType::Sine);
                setParam (*r.p, pre + ID::oscFreq (i + 1), i == p.src ? p.srcFreq : kDestHz);
                setParam (*r.p, pre + ID::oscUniVoices (i + 1), 1.0f); setParam (*r.p, pre + ID::oscUniDetune (i + 1), 0.0f);
                setParam (*r.p, pre + ID::oscFeedback (i + 1), 0.0f);  setParam (*r.p, pre + ID::oscPan (i + 1), 0.0f);
                setParam (*r.p, pre + ID::oscDual (i + 1), i == p.src ? p.srcDual : i == p.dest ? p.destDual : 0.0f);
                setParam (*r.p, pre + ID::oscAmp (i + 1), i == p.dest ? p.destAmp : 0.6f);
            }
            setParam (*r.p, pre + ID::subOn, p.sub ? 1.0f : 0.0f);
            setParam (*r.p, pre + ID::pitchEnvOn, p.pitchEnv != 0.0f ? 1.0f : 0.0f);
            setParam (*r.p, pre + ID::pitchEnvAmount, p.pitchEnv); setParam (*r.p, pre + ID::pitchEnvTime, 0.5f);
            setParam (*r.p, pre + ID::wavetableOn, p.src == 3 ? 1.0f : 0.0f);
            setParam (*r.p, pre + ID::wavetableFreq, p.srcFreq); setParam (*r.p, pre + ID::wavetableAmp, 0.6f);
            setParam (*r.p, pre + ID::wavetablePan, 0.0f);
            if (p.slotModule != nullptr)   // Velocity at 127 = a steady +1 octave on a FREQ
            {
                setParam (*r.p, pre + ID::modMatrixOn, 1.0f);
                setParam (*r.p, pre + ID::modSlotSource (1), (float) (int) ModSource::Velocity);
                setParam (*r.p, pre + ID::modSlotModule (1), (float) ModDest::moduleIndexForLabel (p.slotModule));
                setParam (*r.p, pre + ID::modSlotParam (1),  (float) p.slotParam);
                setParam (*r.p, pre + ID::modSlotAmount (1), 1.0f);
            }
            setParam (*r.p, pre + ID::mixModeOn, p.mixOn ? 1.0f : 0.0f);
            r.block ({ { 0, juce::MidiMessage::noteOn (1, note, 1.0f) } });
            r.block ({ { 0, juce::MidiMessage::pitchWheel (1, p.bend ? 16383 : 8192) } });   // always a block: every render starts at the same time
            if (! p.fromNoteOn) r.run (0.2);
            return renderLR (r, seconds);
        };
        auto same = [] (const LR& x, const LR& y) { return powerOf (x) > 1.0e-4 && x.l == y.l && x.r == y.r; };
        auto keyHz = [] (int note) { return kDestHz * std::pow (2.0, (note - 60) / 12.0); };
        // The share of the (Hann-windowed) power that sits on the lines k x hz, k = 0..60 below Nyquist.
        auto onGrid = [] (const LR& x, double hz)
        {
            const std::vector<double> v (x.l.begin(), x.l.end());
            const double n = (double) v.size();
            double total = 0.0, lines = 0.0;
            for (size_t i = 0; i < v.size(); ++i)
            {
                const double w = 0.5 - 0.5 * std::cos (2.0 * juce::MathConstants<double>::pi * (double) i / (n - 1.0));
                total += v[i] * v[i] * w * w;
            }
            total *= 8.0 / (3.0 * n);   // the Hann window's own power
            for (int k = 0; k <= 60 && k * hz < 0.5 * kSampleRate; ++k)
            {
                const double a = hannGoertzel (v, k * hz) * (k == 0 ? 2.0 : 4.0) / n;
                lines += k == 0 ? a * a : 0.5 * a * a;
            }
            return lines / std::max (total, 1.0e-30);
        };
        // A line's level against the strongest of the first eight grid lines.
        auto line = [] (const LR& x, double hz, double mult)
        {
            const std::vector<double> v (x.l.begin(), x.l.end());
            double top = 0.0;
            for (int k = 1; k <= 16; ++k) top = std::max (top, hannGoertzel (v, 0.5 * k * hz));
            return hannGoertzel (v, mult * hz) / std::max (top, 1.0e-30);
        };
        constexpr double kPresent = 0.05, kAbsent = 0.002;

        for (const int note : { 48, 72 })   // C3, C5
        {
            const double f = keyHz (note);
            const juce::String key = note == 48 ? "C3" : "C5";
            P p;
            const auto free = held (p, note);
            p.ratio = kOne;   const auto one  = held (p, note);
            p.ratio = kTwo;   const auto two  = held (p, note);
            p.ratio = kHalf;  const auto half = held (p, note);
            std::cout << "        " << key << ", FM: power on the grid - FREE (300 Hz) " << onGrid (free, f) << ", 1 " << onGrid (one, f) << ", 2 "
                      << onGrid (two, f) << ", 1/2 " << onGrid (half, 0.5 * f) << "; line 2f / 4f at 2: " << line (two, f, 2.0) << " / "
                      << line (two, f, 4.0) << ", 2f at 1: " << line (one, f, 2.0) << ", 0.5f / 1.5f at 1/2: " << line (half, f, 0.5) << " / "
                      << line (half, f, 1.5) << std::endl;
            expect (onGrid (free, f) < 0.8 && onGrid (free, 0.5 * f) < 0.8, (key + ": FREE with a crooked SRC FREQ is off the grid (negative control)").toRawUTF8());
            expect (onGrid (two, f) > 0.999 && line (two, f, 3.0) > kPresent && line (two, f, 2.0) < kAbsent && line (two, f, 4.0) < kAbsent,
                    (key + ": RATIO 2 - on the grid, odd harmonics only (3f there, 2f and 4f not)").toRawUTF8());
            expect (onGrid (one, f) > 0.999 && line (one, f, 2.0) > kPresent, (key + ": RATIO 1 - on the grid, 2f there").toRawUTF8());
            expect (onGrid (half, 0.5 * f) > 0.999 && line (half, f, 0.5) > kPresent && line (half, f, 1.5) > kPresent,
                    (key + ": RATIO 1/2 - on the grid of the SRC, 0.5f and 1.5f there").toRawUTF8());

            P w; w.src = 3;
            const auto wFree = held (w, note);
            w.ratio = kThree; const auto wThree = held (w, note);
            std::cout << "        " << key << ", SRC WAVETABLE: FREE " << onGrid (wFree, f) << ", 3 " << onGrid (wThree, f)
                      << "; line 2f / 3f / 4f at 3: " << line (wThree, f, 2.0) << " / " << line (wThree, f, 3.0) << " / " << line (wThree, f, 4.0) << std::endl;
            expect (onGrid (wFree, f) < 0.8 && onGrid (wThree, f) > 0.999 && line (wThree, f, 2.0) > kPresent && line (wThree, f, 4.0) > kPresent
                        && line (wThree, f, 3.0) < kAbsent,
                    (key + ": SRC WAVETABLE, RATIO 3 - on the grid with 2f and 4f, not 3f; FREE is off it").toRawUTF8());
        }

        // Exact: a ratio is what FREE plays with the SRC's FREQ dialled there (a factor of 2 is exact in
        // binary) - every SRC / DEST order, both modes, pairs, layer B.
        struct Case { const char* name; P p; };
        std::vector<Case> cases;
        for (const int mode : { (int) MixMode::FM, (int) MixMode::RingMod })
        {
            const bool fm = mode == (int) MixMode::FM;
            P p; p.mode = mode;
            cases.push_back ({ fm ? "FM OSC 2 -> 1" : "RING OSC 2 -> 1", p });
            p.src = 0; p.dest = 2;  cases.push_back ({ fm ? "FM OSC 1 -> 3" : "RING OSC 1 -> 3", p });
            p.src = 3; p.dest = 1;  cases.push_back ({ fm ? "FM WAVETABLE -> 2" : "RING WAVETABLE -> 2", p });
            p.src = 1; p.dest = 0; p.srcDual = 20.0f;  cases.push_back ({ fm ? "FM DUAL SRC" : "RING DUAL SRC", p });
            p.srcDual = 0.0f; p.destDual = 20.0f;      cases.push_back ({ fm ? "FM DUAL DEST" : "RING DUAL DEST", p });
            p.destDual = 0.0f; p.layerB = true;        cases.push_back ({ fm ? "FM, layer B" : "RING, layer B", p });
            p.src = 3;                                 cases.push_back ({ fm ? "FM WAVETABLE, layer B" : "RING WAVETABLE, layer B", p });
        }
        for (const auto& c : cases)
        {
            auto at = [&] (int ratio, float srcFreq) { P p = c.p; p.ratio = ratio; p.srcFreq = srcFreq; return held (p, 67, 0.5); };
            const auto two = at (kTwo, 300.0f);
            expect (same (at (kOne, kDestHz), at (kFree, kDestHz)), (juce::String (c.name) + ": RATIO 1 with SRC FREQ == DEST FREQ == FREE, bit for bit").toRawUTF8());
            expect (same (two, at (kFree, 2.0f * kDestHz)) && same (at (kHalf, 300.0f), at (kFree, 0.5f * kDestHz))
                        && ! same (two, at (kFree, 300.0f)),
                    (juce::String (c.name) + ": RATIO 2 / 1/2 with SRC FREQ 300 == FREE with SRC FREQ at 2 x / 0.5 x DEST, bit for bit").toRawUTF8());
        }

        {   // the matrix: the SRC's own pitch slot rides on the ratio, the global one moves both once
            auto with = [&] (int src, int ratio, const char* module, int param)
            { P p; p.src = src; p.ratio = ratio; p.slotModule = module; p.slotParam = param; return held (p, 60, 0.5); };
            for (const int src : { 1, 3 })
            {
                const bool osc = src == 1;
                const auto plain = with (src, kOne, nullptr, 0);
                const auto own = osc ? with (src, kOne, "OSC 2", 3) : with (src, kOne, "WAVETABLE", 2);
                expect (same (own, with (src, kTwo, nullptr, 0)) && ! same (own, plain),
                        osc ? "MOD MATRIX > OSC 2 (SRC) FREQ +1 octave: RATIO 1 plays as RATIO 2"
                            : "MOD MATRIX > WAVETABLE (SRC) FREQ +1 octave: RATIO 1 plays as RATIO 2");
                const auto dest = with (src, kOne, "OSC 1", 3);
                expect (same (dest, with (src, kOne, "Alle OSC", 3)) && ! same (dest, plain),
                        osc ? "MOD MATRIX > OSC 1 (DEST) FREQ +1 octave at RATIO 1: OSC 2 as SRC follows (== Alle OSC)"
                            : "MOD MATRIX > OSC 1 (DEST) FREQ +1 octave at RATIO 1: the WAVETABLE as SRC follows (== Alle OSC)");
            }
            P pair; pair.ratio = kOne; pair.srcDual = 20.0f;
            P pairSlot = pair; pairSlot.slotModule = "OSC 2"; pairSlot.slotParam = 3;
            P pairTwo = pair; pairTwo.ratio = kTwo;
            const auto slotted = held (pairSlot, 60, 0.5);
            expect (same (slotted, held (pairTwo, 60, 0.5)) && ! same (slotted, held (pair, 60, 0.5)),
                    "MOD MATRIX > a DUAL SRC's FREQ +1 octave: RATIO 1 plays as RATIO 2");
            for (const int src : { 1, 3 })
            {
                P g; g.src = src; g.ratio = kTwo; g.slotModule = "Alle OSC"; g.slotParam = 3;
                P ref = g; ref.ratio = kFree; ref.srcFreq = 2.0f * kDestHz;
                expect (same (held (g, 60, 0.5), held (ref, 60, 0.5)),
                        src == 1 ? "MOD MATRIX > Alle OSC FREQ: moves SRC and DEST together, once" : "MOD MATRIX > Alle OSC FREQ, SRC WAVETABLE: moves both together, once");
            }
        }
        for (const int src : { 1, 3 })   // bend and PITCH ENV reach the SRC through DEST, once
            for (const bool bend : { true, false })
            {
                P p; p.src = src; p.ratio = kTwo; p.fromNoteOn = ! bend;   // PITCH ENV: while it moves
                P moved = p; moved.bend = bend; moved.pitchEnv = bend ? 0.0f : 12.0f;
                P ref = moved; ref.ratio = kFree; ref.srcFreq = 2.0f * kDestHz;
                const auto x = held (moved, 60, 0.4);
                expect (same (x, held (ref, 60, 0.4)) && ! same (x, held (p, 60, 0.4)),
                        (juce::String (bend ? "full pitch bend" : "PITCH ENV +12") + ", SRC " + (src == 1 ? "OSC 2" : "WAVETABLE")
                         + ": RATIO 2 == FREE with SRC FREQ at 2 x DEST, bit for bit").toRawUTF8());
            }
        {   // SUB keeps OSC 1's own (greyed) FREQ while OSC 1 is the SRC; DEST silent, so only SUB sounds
            P p; p.src = 0; p.dest = 1; p.sub = true; p.destAmp = 0.0f; p.ratio = kTwo;
            P free = p; free.ratio = kFree;
            P other = p; other.srcFreq = 400.0f;
            const auto x = held (p, 60, 0.5);
            expect (same (x, held (free, 60, 0.5)) && ! same (x, held (other, 60, 0.5)),
                    "SUB with OSC 1 as SRC: RATIO 2 == FREE bit for bit, OSC 1's FREQ still moves it");
        }
        for (const int src : { 1, 3 })   // CROSS MOD off: the SRC plays its own FREQ
        {
            P off; off.src = src; off.mixOn = false;
            P offTwo = off; offTwo.ratio = kTwo;
            expect (same (held (offTwo, 60, 0.5), held (off, 60, 0.5)),
                    src == 1 ? "CROSS MOD off with RATIO 2: OSC 2 plays its own FREQ (== FREE)" : "CROSS MOD off with RATIO 2: the WAVETABLE plays its own FREQ (== FREE)");
        }
        for (const bool onB : { false, true })   // RANDOM: a number whenever CROSS MOD is on
        {
            Rig r;
            if (onB) setParam (*r.p, ID::layerFocus, 1.0f);
            const juce::String pre = onB ? bp : juce::String();
            int seen = 0, rolls = 0; bool ok = true;
            for (; rolls < 2000 && seen < 60; ++rolls)   // without the rule FREE comes 1 time in 10
            {
                r.p->randomize();
                if (raw (r, pre + ID::mixModeOn) > 0.5f)
                {
                    ++seen;
                    const int ratio = juce::roundToInt (raw (r, pre + ID::mixRatio));
                    ok = ok && ratio >= 1 && ratio <= 9;
                }
            }
            std::cout << "        RANDOM on layer " << (onB ? "B" : "A") << ": CROSS MOD on in " << seen << " of " << rolls << " rolls" << std::endl;
            expect (seen > 0 && ok, onB ? "RANDOM on layer B: CROSS MOD on -> RATIO is a number, never FREE" : "RANDOM: CROSS MOD on -> RATIO is a number, never FREE");
        }
    }

    // ---- Story 21.16: CROSS MOD SYNC (hard sync) and HQ (the pair at 8 x the sample rate) ------------
    // Power below 20 kHz of a 2^16 sample stretch (Blackman-Harris), split into the lines k x hz
    // (+- 6 bins) and everything between them. The metric of the story's off-grid figures.
    struct Grid { double on = 0.0, off = 0.0; double offDb() const { return 10.0 * std::log10 (std::max (off, 1.0e-30) / std::max (on, 1.0e-30)); } };
    std::vector<double> powerSpectrum (const std::vector<float>& x)   // the bins below 20 kHz
    {
        constexpr int n = 1 << 16;
        if ((int) x.size() < n) return {};
        std::vector<std::complex<double>> v ((size_t) n);
        const double pi = juce::MathConstants<double>::pi;
        for (int i = 0, j = 0; i < n; ++i)   // window, bit-reversed order
        {
            const double t = 2.0 * pi * i / n;
            const double w = 0.35875 - 0.48829 * std::cos (t) + 0.14128 * std::cos (2.0 * t) - 0.01168 * std::cos (3.0 * t);
            v[(size_t) j] = w * (double) x[x.size() - (size_t) n + (size_t) i];
            int bit = n >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
        }
        for (int len = 2; len <= n; len <<= 1)
        {
            const auto step = std::polar (1.0, -2.0 * pi / len);
            for (int i = 0; i < n; i += len)
            {
                std::complex<double> w = 1.0;
                for (int k = 0; k < len / 2; ++k, w *= step)
                {
                    const auto a = v[(size_t) (i + k)], c = v[(size_t) (i + k + len / 2)] * w;
                    v[(size_t) (i + k)] = a + c; v[(size_t) (i + k + len / 2)] = a - c;
                }
            }
        }
        std::vector<double> power;
        for (int i = 0; i * kSampleRate / n < 20000.0; ++i) power.push_back (std::norm (v[(size_t) i]));
        return power;
    }
    // Power on the multiples of `gridHz` and on the single `lines` (either may be left out) against the rest.
    Grid splitPower (const std::vector<double>& power, double gridHz, std::initializer_list<double> lines = {})
    {
        Grid g;
        const double bin = kSampleRate / (1 << 16);
        for (size_t i = 8; i < power.size(); ++i)   // from bin 8: DC and its window lobe are no tone
        {
            const double f = (double) i * bin;
            bool on = gridHz > 0.0 && std::abs (f - std::round (f / gridHz) * gridHz) <= 6.0 * bin;
            for (const double l : lines) on = on || std::abs (f - l) <= 6.0 * bin;
            (on ? g.on : g.off) += power[i];
        }
        return g;
    }
    Grid gridPower (const std::vector<float>& x, double hz) { return splitPower (powerSpectrum (x), hz); }

    void syncChecks()
    {
        using namespace Parameters;
        std::cout << "CROSS MOD SYNC + HQ (Story 21.16)" << std::endl;
        const juce::String bp (Modules::kLayerBPrefix);
        auto raw = [] (Rig& r, const juce::String& id) { return r.p->getAPVTS().getRawParameterValue (id)->load(); };

        {   // the spec, and both fields through a preset
            const auto spec = Modules::crossmod();
            const auto& hq = spec.params.back();
            expect (spec.params[1].choices == juce::StringArray { "RingMod", "FM", "SYNC" } && (int) MixMode::Sync == 2
                        && hq.id == juce::String (ID::mixOversample) && hq.defaultValue == 0.0f && ! hq.automatable,
                    "MODE lists SYNC last (== MixMode); HQ is the last control, off by default, not automatable");
            Rig built;
            setParam (*built.p, ID::layerFocus, 2.0f);
            setParam (*built.p, ID::mixMode, 2.0f);       setParam (*built.p, ID::mixOversample, 1.0f);
            setParam (*built.p, bp + ID::mixMode, 1.0f);  setParam (*built.p, bp + ID::mixOversample, 1.0f);
            const auto json = juce::JSON::toString (PresetIO::toVar (built.p->getAPVTS(), "sync"), false, 12);
            auto var = juce::JSON::parse (json);
            Rig fresh;
            PresetIO::applyVar (fresh.p->getAPVTS(), var);
            expect (var["LayerA"]["CrossMod"]["Mode"].toString() == "SYNC" && raw (fresh, ID::mixMode) == 2.0f && raw (fresh, bp + ID::mixMode) == 1.0f
                        && raw (fresh, ID::mixOversample) > 0.5f && raw (fresh, bp + ID::mixOversample) > 0.5f,
                    "save -> load: MODE 'SYNC' by label and HQ, layers A and B");
            for (const char* lay : { "LayerA", "LayerB" })
                var[juce::Identifier (lay)]["CrossMod"].getDynamicObject()->removeProperty ("Oversample");
            PresetIO::applyVar (fresh.p->getAPVTS(), var);
            expect (raw (fresh, ID::mixOversample) < 0.5f && raw (fresh, bp + ID::mixOversample) < 0.5f, "a preset without Oversample loads with HQ off");
        }
        {   // the filter: unity at DC, late by exactly kDelay host samples
            PairOversampling::Decimator d;
            float last = 0.0f;
            for (int n = 0; n < 64; ++n)
            {
                for (int j = 0; j < PairOversampling::kFactor; ++j) d.push (j, 1.0f);
                last = d.pull();
            }
            d.reset();
            double worst = 0.0;
            const double w = 2.0 * juce::MathConstants<double>::pi * 5000.0 / kSampleRate;
            for (int n = 0; n < 400; ++n)
            {
                for (int j = 0; j < PairOversampling::kFactor; ++j) d.push (j, (float) std::sin (w * (n + j / 8.0)));
                const double y = d.pull();
                if (n > 64) worst = std::max (worst, std::abs (y - std::sin (w * (n - PairOversampling::kDelay))));
            }
            std::cout << "        decimator: DC gain " << last << ", 5 kHz sine vs the same sine 15 samples late: max error " << worst << std::endl;
            expect (std::abs (last - 1.0f) < 1.0e-5f && worst < 1.0e-3, "HQ filter: DC gain 1, delay exactly 15 samples");
        }

        // SRC OSC 2 (or the WAVETABLE), DEST OSC 1, everything else off; captured from the block after note-on.
        struct P { int mode = (int) MixMode::Sync; bool mixOn = true, hq = false, layerB = false; int src = 1, ratio = 0;
                   float srcHz = 262.0f, destHz = 707.0f, srcAmp = 0.0f, destAmp = 0.3f; WaveformType destWave = WaveformType::Sawtooth;
                   float voices = 1.0f, detune = 0.0f, dual = 0.0f, fb = 0.0f, round = 0.0f; bool sweep = false;
                   float thirdHz = 0.0f; int out = (int) OutputMode::Mono; float srcDual = 0.0f, srcPan = 0.0f, destPan = 0.0f; };
        auto patch = [&] (Rig& r, const P& p)
        {
            const juce::String pre = p.layerB ? bp : juce::String();
            if (p.layerB) { setParam (*r.p, ID::layerFocus, 1.0f); setParam (*r.p, ID::layerALevel, 0.0f); }
            for (const juce::String& off : std::initializer_list<juce::String> { ID::filterOn, ID::distortionOn, ID::formantOn, ID::wavefoldOn, ID::bitcrushOn,
                                     ID::phaserOn, ID::delayOn, ID::chorusOn, ID::reverbOn, ID::lfoOn (1), ID::modMatrixOn, ID::subOn, ID::pitchEnvOn })
                setParam (*r.p, pre + off, 0.0f);
            setParam (*r.p, ID::stereoOn, 0.0f); setParam (*r.p, ID::compOn, 0.0f);
            setParam (*r.p, ID::outputMode, (float) p.out);
            setParam (*r.p, pre + ID::sustain, 1.0f);
            setParam (*r.p, pre + ID::mixSrcA, (float) p.src); setParam (*r.p, pre + ID::mixSrcB, 0.0f);
            setParam (*r.p, pre + ID::mixMode, (float) p.mode); setParam (*r.p, pre + ID::mixRatio, (float) p.ratio);
            setParam (*r.p, pre + ID::mixOversample, p.hq ? 1.0f : 0.0f);
            for (int i = 1; i <= 3; ++i)
            {
                const bool dest = i == 1, src = i == 2 && p.src == 1, third = i == 3 && p.thirdHz > 0.0f;
                setParam (*r.p, pre + ID::oscOn (i), dest || src || third ? 1.0f : 0.0f);
                setParam (*r.p, pre + ID::oscWave (i), (float) (int) (dest ? p.destWave : WaveformType::Sine));
                setParam (*r.p, pre + ID::oscFreq (i), dest ? p.destHz : i == 2 ? p.srcHz : juce::jmax (20.0f, p.thirdHz));
                setParam (*r.p, pre + ID::oscAmp (i), i == 2 ? p.srcAmp : p.destAmp);
                setParam (*r.p, pre + ID::oscUniVoices (i), dest ? p.voices : 1.0f); setParam (*r.p, pre + ID::oscUniDetune (i), dest ? p.detune : 0.0f);
                setParam (*r.p, pre + ID::oscDual (i), dest ? p.dual : i == 2 ? p.srcDual : 0.0f); setParam (*r.p, pre + ID::oscWidth (i), 1.0f);
                setParam (*r.p, pre + ID::oscFeedback (i), dest ? p.fb : 0.0f);      setParam (*r.p, pre + ID::oscRound (i), dest ? p.round : 0.0f);
                setParam (*r.p, pre + ID::oscPan (i), dest ? p.destPan : i == 2 ? p.srcPan : 0.0f);
            }
            setParam (*r.p, pre + ID::wavetableOn, p.src == 3 ? 1.0f : 0.0f);
            setParam (*r.p, pre + ID::wavetableFreq, p.srcHz); setParam (*r.p, pre + ID::wavetableAmp, p.srcAmp); setParam (*r.p, pre + ID::wavetablePan, p.srcPan);
            if (p.sweep)   // Velocity at 127: DEST a steady octave up
            {
                setParam (*r.p, pre + ID::modMatrixOn, 1.0f);
                setParam (*r.p, pre + ID::modSlotSource (1), (float) (int) ModSource::Velocity);
                setParam (*r.p, pre + ID::modSlotModule (1), (float) ModDest::moduleIndexForLabel ("OSC 1"));
                setParam (*r.p, pre + ID::modSlotParam (1), 3.0f); setParam (*r.p, pre + ID::modSlotAmount (1), 1.0f);
            }
            setParam (*r.p, pre + ID::mixModeOn, p.mixOn ? 1.0f : 0.0f);
        };
        auto held = [&] (const P& p, double seconds = 2.0)
        {
            Rig r;
            patch (r, p);
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 60, 1.0f) } });
            return renderLR (r, seconds);
        };
        auto same = [] (const LR& x, const LR& y) { return powerOf (x) > 1.0e-5 && x.l == y.l && x.r == y.r; };
        auto peakOf = [] (const LR& x)
        {
            float m = 0.0f;
            for (size_t i = 0; i < x.l.size(); ++i) m = std::max ({ m, std::abs (x.l[i]), std::abs (x.r[i]) });
            return m;
        };
        auto share = [] (const Grid& g) { return g.on / std::max (g.on + g.off, 1.0e-30); };

        struct Closed { const char* name; double hz, start; float dual; bool right; };
        const double twin = 1117.0 * std::pow (2.0, 20.0 / 2400.0);   // instance 2 of a DUAL 20 pair: 10 cents up
        for (const Closed& c : { Closed { "DEST 707 Hz", 707.0, 0.0, 0.0f, false }, Closed { "DEST 1117 Hz", 1117.0, 0.0, 0.0f, false },
                                 Closed { "DEST 1117 Hz, DUAL 20, instance 2", twin, 0.25, 20.0f, true } })   // a1: the closed form 2 x frac (start + fD x (t mod TS)) - 1
        {
            P p; p.destHz = c.hz < 1000.0 ? 707.0f : 1117.0f; p.dual = c.dual;
            if (c.right) p.out = (int) OutputMode::StereoPan;   // WIDTH 1: instance 2 alone on the right
            const auto rendered = held (p);
            const auto& x = c.right ? rendered.r : rendered.l;
            const double fs = 262.0;
            auto errorAgainst = [&] (bool rounded)
            {
                double xy = 0.0, yy = 0.0, worst = 0.0, gain = 0.0;
                for (int pass = 0; pass < 2; ++pass)
                    for (size_t i = (size_t) kSampleRate; i < x.size(); ++i)
                    {
                        const double n = (double) (i + kBlock), cycles = n * fs / kSampleRate;
                        double since = (cycles - std::floor (cycles)) / fs;                               // t mod TS
                        if (rounded) since = (n - std::ceil (std::floor (cycles) / fs * kSampleRate)) / kSampleRate;
                        const double ph = c.start + since * c.hz, fr = ph - std::floor (ph), y = 2.0 * fr - 1.0;
                        if (fr < 1.0e-6 || fr > 1.0 - 1.0e-6 || since * fs < 1.0e-6 || since * fs > 1.0 - 1.0e-6) continue;   // on the jump itself
                        if (pass == 0) { xy += x[i] * y; yy += y * y; }
                        else worst = std::max (worst, std::abs (x[i] / gain - y));
                        gain = xy / yy;
                    }
                return worst;
            };
            const double exact = errorAgainst (false), wrong = errorAgainst (true);
            std::cout << "        SYNC 262 Hz / " << c.name << " vs the closed form: max error " << exact << " (reset on whole samples: " << wrong << ")" << std::endl;
            expect (exact < 1.0e-3 && wrong > 1.0e-2, (juce::String ("SYNC: ") + c.name + " restarts at the exact time inside the sample").toRawUTF8());
        }
        {   // the same restart inside HQ's steps: alpha of a step before step 3, with instance 2's start phase
            Oscillator o;
            o.setSampleRate (kSampleRate); o.setEnabled (true); o.setAmplitude (1.0); o.setWaveform (WaveformType::Sawtooth);
            o.setFrequency (5000.0); o.reset(); o.setOversampling (PairOversampling::kFactor);
            PairOversampling::StepTiming t;
            t.restartAfter (2, 0.4);
            Oscillator::Steps first {}, second {};
            o.renderSteps (t, 0.25, nullptr, first);
            o.renderSteps (PairOversampling::StepTiming(), 0.25, nullptr, second);
            const double inc = 5000.0 / (8.0 * kSampleRate);
            double worst = 0.0;
            for (int j = 0; j < 16; ++j)
            {
                const double ph = j < 3 ? j * inc : 0.25 + (0.4 + j - 3) * inc;
                worst = std::max (worst, std::abs ((double) (j < 8 ? first[(size_t) j] : second[(size_t) j - 8]) - (2.0 * (ph - std::floor (ph)) - 1.0)));
            }
            expect (worst < 1.0e-5, "HQ: a restart lands on its exact time between two inner steps and carries into the next sample");
        }
        for (const bool hq : { false, true })   // a2, a3
        {
            const juce::String tag = hq ? " (HQ)" : "";
            P saw; saw.hq = hq; saw.out = (int) OutputMode::StereoPan;
            struct Case { const char* name; P p; };
            std::vector<Case> cases { { "saw", saw }, { "UNISON 5", saw }, { "DUAL 20", saw }, { "SuperSaw", saw }, { "FREQ an octave up by the matrix", saw },
                                      { "SRC WAVETABLE", saw }, { "layer B", saw }, { "DEST below SRC", saw } };
            cases[1].p.voices = 5.0f; cases[1].p.detune = 0.3f; cases[2].p.dual = 20.0f;
            cases[3].p.destWave = WaveformType::SuperSaw; cases[3].p.detune = 0.5f; cases[4].p.sweep = true;
            cases[5].p.src = 3; cases[6].p.layerB = true; cases[7].p.destHz = 180.0f;
            for (const auto& c : cases)
            {
                P off = c.p; off.mixOn = false;
                const auto x = held (c.p);
                const double with = std::min (share (gridPower (x.l, 262.0)), share (gridPower (x.r, 262.0))), without = share (gridPower (held (off).l, 262.0));
                std::cout << "        " << c.name << tag << ": power on SRC's lines " << with << ", CROSS MOD off " << without << std::endl;
                expect (allFinite (x) && peakOf (x) > 0.01f && with > 0.93 && without < 0.6,
                        (juce::String ("SYNC, ") + c.name + tag + ": repeats at SRC's period; without CROSS MOD it does not").toRawUTF8());
            }
            const auto plain = held (saw, 0.5);
            for (const int src : { 1, 3 })   // with the SRC heard: a retuned SRC would show
            {
                P free = saw; free.src = src; free.srcAmp = 0.3f;
                P two = free; two.ratio = 3;
                expect (same (held (two, 0.5), held (free, 0.5)),
                        (juce::String ("SYNC, SRC ") + (src == 1 ? "OSC 2" : "WAVETABLE") + ": RATIO 2 == FREE bit for bit" + tag).toRawUTF8());
                P panned = free; panned.srcPan = -1.0f; panned.destPan = 1.0f; panned.destAmp = 0.0f;
                const auto x = held (panned, 0.5);
                float l = 0.0f, right = 0.0f;
                for (size_t i = 0; i < x.l.size(); ++i) { l = std::max (l, std::abs (x.l[i])); right = std::max (right, std::abs (x.r[i])); }
                expect (l > 0.05f && right < 1.0e-5f, (juce::String ("SYNC, SRC ") + (src == 1 ? "OSC 2" : "WAVETABLE") + ": SRC sounds at its own PAN" + tag).toRawUTF8());
            }
            expect (! same (held (cases[4].p, 0.5), plain), ("SYNC: DEST's FREQ still changes the sound" + tag).toRawUTF8());
            for (const int src : { 1, 3 })   // heard at its AMP, gone at 0
            {
                P loud = saw; loud.src = src; loud.destAmp = 0.0f; loud.srcAmp = 0.6f;
                P silent = loud; silent.srcAmp = 0.0f;
                P dry = loud; dry.mixOn = false;
                const auto x = held (loud, 0.5), y = held (silent, 0.5), z = held (dry, 0.5);
                expect (peakOf (x) > 0.05f && peakOf (y) < 1.0e-6f && std::abs (10.0 * std::log10 (powerOf (x) / powerOf (z))) < 0.2,
                        (juce::String ("SYNC: SRC ") + (src == 1 ? "OSC 2" : "WAVETABLE") + " is heard at its own AMP, silent at 0" + tag).toRawUTF8());
            }
        }

        // e1: less off-grid energy, the same pitch and level
        struct Tone { const char* name; P p; bool clean; };
        std::vector<Tone> tones;
        for (const float hz : { 262.0f, 1047.0f })
        {
            P sync; sync.srcHz = hz; sync.destHz = std::round (hz * 4.3f);
            P fm; fm.mode = (int) MixMode::FM; fm.srcHz = hz; fm.destHz = 2.0f * hz; fm.srcAmp = 0.5f;
            P ring = fm; ring.mode = (int) MixMode::RingMod;
            P wt = fm; wt.src = 3;
            tones.push_back ({ hz < 500.0f ? "SYNC 262" : "SYNC 1047", sync, true });
            tones.push_back ({ hz < 500.0f ? "FM 262" : "FM 1047", fm, true });
            tones.push_back ({ hz < 500.0f ? "RING 262" : "RING 1047", ring, true });
            tones.push_back ({ hz < 500.0f ? "FM WAVETABLE 262" : "FM WAVETABLE 1047", wt, false });
        }
        P shaped = tones[0].p; shaped.fb = 0.5f; shaped.round = 0.5f;
        P shapedFm = tones[1].p; shapedFm.fb = 0.5f; shapedFm.round = 0.5f;
        P superSaw = tones[0].p; superSaw.destWave = WaveformType::SuperSaw; superSaw.detune = 0.4f;
        tones.push_back ({ "SYNC 262, FB + ROUND 0.5", shaped, false });
        tones.push_back ({ "FM 262, FB + ROUND 0.5", shapedFm, false });
        tones.push_back ({ "SYNC 262, SuperSaw", superSaw, false });
        for (auto& t : tones)
        {
            const auto off = gridPower (held (t.p).l, t.p.srcHz);
            t.p.hq = true;
            const auto x = held (t.p);
            const auto on = gridPower (x.l, t.p.srcHz);
            const double level = 10.0 * std::log10 (on.on / off.on);
            std::cout << "        " << t.name << ": off-grid " << off.offDb() << " dB, HQ " << on.offDb() << " dB; level " << level << " dB" << std::endl;
            expect (allFinite (x) && std::abs (level) < 0.5 && on.offDb() < off.offDb() - (t.clean ? 15.0 : 6.0),
                    (juce::String ("HQ, ") + t.name + (t.clean ? ": at least 15 dB less off the grid, level within 0.5 dB" : ": cleaner, level within 0.5 dB")).toRawUTF8());
        }
        for (const int mode : { (int) MixMode::FM, (int) MixMode::RingMod })   // the pair's twins, UNISON and RATIO keep depth and level
        {
            P base; base.mode = mode; base.srcAmp = 0.3f; base.destHz = 524.0f; base.out = (int) OutputMode::StereoPan;
            std::vector<std::pair<const char*, P>> variants { { "DUAL on SRC", base }, { "DUAL on DEST", base }, { "UNISON on DEST", base }, { "RATIO 2", base }, { "RATIO 2 + DUAL on SRC", base } };
            variants[0].second.srcDual = 20.0f; variants[1].second.dual = 20.0f; variants[2].second.voices = 5.0f; variants[2].second.detune = 0.3f;
            variants[3].second.ratio = 3; variants[4].second.ratio = 3; variants[4].second.srcDual = 20.0f;
            for (auto& [name, p] : variants)
            {
                const auto off = held (p);
                p.hq = true;
                const auto on = held (p);
                // Level alone would miss a wrong FM depth, which moves power between the lines: compare the
                // spectra in 100 Hz bands up to 5 kHz, where the raw path is still clean.
                double worst = 0.0;
                for (const bool right : { false, true })
                {
                    const auto a = powerSpectrum (right ? off.r : off.l), b = powerSpectrum (right ? on.r : on.l);
                    const size_t band = (size_t) (100.0 * (1 << 16) / kSampleRate);
                    double sum = 0.0, diff = 0.0;
                    for (size_t k = 0; k * kSampleRate / (1 << 16) < 5000.0; k += band)
                    {
                        double pa = 0.0, pb = 0.0;
                        for (size_t q = k; q < k + band; ++q) { pa += a[q]; pb += b[q]; }
                        sum += pa; diff += std::abs (pa - pb);
                    }
                    worst = std::max (worst, diff / std::max (sum, 1.0e-30));
                }
                const juce::String label = juce::String (mode == (int) MixMode::FM ? "FM" : "RING") + ", " + name;
                std::cout << "        HQ vs off, " << label << ": power moved between the bands " << 100.0 * worst << " %" << std::endl;
                expect (peakOf (on) > 0.01f && worst < 0.05, ("HQ, " + label + ": the same spectrum below 5 kHz as with HQ off").toRawUTF8());
            }
        }
        {   // e2: the rest of the voice waits for the filter
            P p; p.mode = (int) MixMode::FM; p.destWave = WaveformType::Sine; p.destHz = 5000.0f; p.thirdHz = 5000.0f;
            P hq = p; hq.hq = true;
            const double d = 10.0 * std::log10 (powerOf (held (hq)) / powerOf (held (p)));
            std::cout << "        DEST + OSC 3, both 5 kHz: HQ vs off " << d << " dB" << std::endl;
            expect (std::abs (d) < 0.05, "HQ: DEST and a third OSC stay aligned (5 kHz sines add up as with HQ off)");
        }
        {   // e3: changes during a held note leave every pitch where it was. Three heard sines: 900, 1500, 2100 Hz.
            Rig r;
            P p; p.hq = true; p.srcHz = 1500.0f; p.destHz = 900.0f; p.thirdHz = 2100.0f; p.destWave = WaveformType::Sine; p.srcAmp = 0.3f;
            patch (r, p);
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 60, 1.0f) } });
            // In SYNC: DEST on the multiples of SRC's pitch, SRC and the free OSC on their own lines. Every
            // line that must be there is asked for by itself - an OSC at 8 times its pitch may land on the grid.
            bool all = true;
            auto look = [&] (const char* move, double gridHz, std::initializer_list<double> lines)
            {
                r.run (0.1);
                const auto power = powerSpectrum (renderLR (r, 1.5).l);
                const double s = share (splitPower (power, gridHz, lines));
                double least = 1.0;
                for (const double l : lines) least = std::min (least, share (splitPower (power, 0.0, { l })));
                std::cout << "        " << move << ": on the expected lines " << s << ", weakest expected line " << least << std::endl;
                all = all && s > 0.95 && least > 0.1;
            };
            auto set = [&] (const char* id, float v) { setParam (*r.p, id, v); };
            look ("SYNC OSC 2 -> 1, HQ", 1500.0, { 1500.0, 2100.0 });
            set (ID::mixModeOn, 0.0f);     look ("CROSS MOD off", 0.0, { 900.0, 1500.0, 2100.0 });
            set (ID::mixModeOn, 1.0f);     look ("CROSS MOD on", 1500.0, { 1500.0, 2100.0 });
            set (ID::mixSrcA, 2.0f);       look ("SRC OSC 3", 2100.0, { 2100.0, 1500.0 });
            set (ID::mixSrcB, 1.0f);       look ("DEST OSC 2", 2100.0, { 2100.0, 900.0 });
            set (ID::mixOversample, 0.0f); look ("HQ off", 2100.0, { 2100.0, 900.0 });
            set (ID::mixOversample, 1.0f); look ("HQ on", 2100.0, { 2100.0, 900.0 });
            set (ID::mixSrcA, 0.0f);       look ("SRC OSC 1", 900.0, { 900.0, 2100.0 });
            set (ID::mixMode, 1.0f);       look ("MODE FM", 300.0, { 2100.0 });
            set (ID::mixModeOn, 0.0f);     look ("CROSS MOD off", 0.0, { 900.0, 1500.0, 2100.0 });
            expect (all, "HQ, SRC / DEST / MODE / CROSS MOD changed during a note: every pitch stays");
        }
        for (const bool onB : { false, true })   // RANDOM leaves HQ alone, on and off
        {
            Rig r;
            const juce::String pre = onB ? bp : juce::String();
            if (onB) setParam (*r.p, ID::layerFocus, 1.0f);
            bool ok = true, sawSync = false;
            for (int i = 0; i < 60; ++i)
            {
                const float want = (i & 1) ? 1.0f : 0.0f;
                setParam (*r.p, pre + ID::mixOversample, want);
                r.p->randomize();
                ok = ok && raw (r, pre + ID::mixOversample) == want;
                sawSync = sawSync || juce::roundToInt (raw (r, pre + ID::mixMode)) == (int) MixMode::Sync;
            }
            expect (ok && sawSync, onB ? "RANDOM on layer B keeps HQ and rolls SYNC, too" : "RANDOM keeps HQ and rolls SYNC, too");
        }
        // e4: the cost, printed only - a shared CI machine proves nothing about time
        for (const int kind : { 0, 1, 2, 3, 4, 5 })   // 4 / 5: FM from a UNISON 7 WAVETABLE
        {
            Rig r;
            P p; p.srcAmp = 0.3f; p.out = (int) OutputMode::StereoPan; p.hq = kind & 1;
            if (kind >= 4) { p.mode = (int) MixMode::FM; p.src = 3; }
            if (kind >= 2) { p.voices = 7.0f; p.detune = 0.3f; p.dual = 20.0f; p.fb = 0.3f; p.round = 0.5f; }
            P onB = p; onB.layerB = true;
            patch (r, onB); patch (r, p);
            setParam (*r.p, ID::layerFocus, 2.0f); setParam (*r.p, ID::layerALevel, 0.5f);
            if (kind >= 2)
                for (const juce::String& pre : { juce::String(), bp })
                {
                    setParam (*r.p, pre + ID::oscUniVoices (2), 7.0f); setParam (*r.p, pre + ID::oscUniDetune (2), 0.3f); setParam (*r.p, pre + ID::oscDual (2), 20.0f);
                    setParam (*r.p, pre + ID::wavetableUniVoices, 7.0f); setParam (*r.p, pre + ID::wavetableFeedback, 0.3f);
                    setParam (*r.p, pre + ID::oscFeedback (2), 0.3f);  setParam (*r.p, pre + ID::oscWave (2), 1.0f);      setParam (*r.p, pre + ID::oscRound (2), 0.5f);
                }
            for (int n = 0; n < 8; ++n) r.block ({ { 0, juce::MidiMessage::noteOn (1, 48 + 3 * n, 0.8f) } });
            const double t0 = juce::Time::getMillisecondCounterHiRes();
            const auto x = renderLR (r, 2.0);
            const double load = (juce::Time::getMillisecondCounterHiRes() - t0) / 20.0;
            std::cout << "        CPU, " << (kind >= 4 ? "FM WAVETABLE" : "SYNC") << ", 2 x 8 voices, " << (kind >= 2 ? "UNISON 7 + DUAL + FB + ROUND on both" : "plain saw") << (p.hq ? ", HQ" : "")
                      << ": " << load << " % of real time" << std::endl;
            expect (allFinite (x) && peakOf (x) > 0.01f, "2 x 8 voices: finite and audible");
        }
    }

    // COMB (Story 21.17): the filter by itself, then the module in the synth.
    // Story 21.18: CHORUS TYPE Ensemble.
    void ensembleChecks()
    {
        using namespace Parameters;
        std::cout << "CHORUS Ensemble (Story 21.18)" << std::endl;
        {
            // Review 2026-12-29: CHORUS switched on under a held note. Off, the clock still runs and
            // the line does not keep the sound from before.
            ChorusEffect e;
            e.prepare (48000.0);
            e.type = ChorusType::Ensemble; e.rate = 1.5; e.depth = 0.005; e.mix = 1.0;
            e.enabled = true;
            e.noteStart (0.0);
            for (int i = 0; i < 4800; ++i) e.process (std::sin ((float) i * 0.3f));
            const double before = e.ensemblePhaseForTest();
            e.enabled = false;
            for (int i = 0; i < 4800; ++i) e.process (1.0f);
            const double advanced = e.ensemblePhaseForTest() - before;
            const double want = 4800.0 * 1.5 * ChorusEffect::kEnsembleRate / 48000.0;
            e.enabled = true;
            float stale = 0.0f;
            for (int i = 0; i < 2400; ++i) stale = std::max (stale, std::abs (e.process (0.0f)));
            expect (std::abs (advanced - want) < 1.0e-9 && stale == 0.0f,
                    ("CHORUS switched off: the ensemble's clock still runs (" + juce::String (advanced, 6) + " of " + juce::String (want, 6)
                     + " cycles); switched on again its line is empty (loudest sample " + juce::String (stale, 6) + ")").toRawUTF8());
        }
        const double pi = juce::MathConstants<double>::pi, sr = kSampleRate;
        const int n = (int) (2.0 * sr);
        std::vector<float> in ((size_t) n);
        for (int i = 0; i < n; ++i)   // three partials that fit no LFO
            in[(size_t) i] = (float) (0.3 * std::sin (2 * pi * 233.0 * i / sr) + 0.2 * std::sin (2 * pi * 1171.0 * i / sr + 0.4) + 0.1 * std::sin (2 * pi * 3907.0 * i / sr + 1.1));
        auto run = [&] (ChorusEffect& fx)
        {
            std::vector<float> out ((size_t) n);
            for (int i = 0; i < n; ++i) out[(size_t) i] = fx.process (in[(size_t) i]);
            return out;
        };
        auto make = [&] (ChorusType type, int channel, int channels, double mix)
        {
            ChorusEffect fx;
            fx.prepare (sr);
            fx.enabled = true; fx.type = type; fx.channel = channel; fx.channels = channels; fx.mix = mix;
            return fx;
        };
        // The listening model, written out: line k is delayed by 5 ms + 1 ms sin (2 pi (0.6 t + k/3))
        // + 0.15 ms sin (2 pi (6 t + k/3)), read with linear interpolation.
        auto modelLine = [&] (int k)
        {
            std::vector<double> y ((size_t) n);
            for (int i = 0; i < n; ++i)
            {
                const double t = i / sr;
                const double d = (0.005 + 0.001 * std::sin (2 * pi * (0.6 * t + k / 3.0)) + 0.00015 * std::sin (2 * pi * (6.0 * t + k / 3.0))) * sr;
                const double idx = i - d, fl = std::floor (idx), fr = idx - fl;
                const int i0 = (int) fl;
                auto at = [&] (int j) { return j < 0 ? 0.0 : (double) in[(size_t) j]; };
                y[(size_t) i] = at (i0) * (1.0 - fr) + at (i0 + 1) * fr;
            }
            return y;
        };
        const auto l1 = modelLine (0), l2 = modelLine (1), l3 = modelLine (2);
        auto worst = [&] (const std::vector<float>& got, auto&& want)
        {
            double w = 0.0;
            for (int i = 0; i < n; ++i) w = std::max (w, std::abs ((double) got[(size_t) i] - want (i)));
            return w;
        };
        {
            auto left = make (ChorusType::Ensemble, 0, 2, 1.0), right = make (ChorusType::Ensemble, 1, 2, 1.0), mono = make (ChorusType::Ensemble, 0, 1, 1.0);
            const auto L = run (left), R = run (right), M = run (mono);
            const double eL = worst (L, [&] (int i) { return 0.5 * (l1[(size_t) i] + l2[(size_t) i]); });
            const double eR = worst (R, [&] (int i) { return 0.5 * (l2[(size_t) i] + l3[(size_t) i]); });
            const double eM = worst (M, [&] (int i) { return (l1[(size_t) i] + l2[(size_t) i] + l3[(size_t) i]) / 3.0; });
            const double apart = worst (L, [&] (int i) { return (double) R[(size_t) i]; });
            expect (eL < 1.0e-5 && eR < 1.0e-5 && eM < 1.0e-5 && apart > 0.05,
                    (juce::String ("Ensemble at RATE 1.5, DEPTH 5 ms, MIX 1 is the listening model: left = lines 1 + 2, right = lines 2 + 3, one channel = all three (worst difference ")
                     + juce::String (std::max ({ eL, eR, eM }), 8) + "), and left differs from right (" + juce::String (apart, 3) + ")").toRawUTF8());
            auto half = make (ChorusType::Ensemble, 0, 2, 0.5);
            const auto H = run (half);
            expect (worst (H, [&] (int i) { return 0.5 * in[(size_t) i] + 0.25 * (l1[(size_t) i] + l2[(size_t) i]); }) < 1.0e-5, "Ensemble: MIX is dry against wet");
        }
        {
            // TYPE Chorus is the effect as it was - the old lines, written out here once more.
            auto fx = make (ChorusType::Chorus, 0, 2, 0.5);
            const auto got = run (fx);
            std::vector<float> buffer ((size_t) (int) (0.05 * sr), 0.0f);
            const int size = (int) buffer.size();
            int w = 0; double phase = 0.0; bool same = true;
            for (int i = 0; i < n && same; ++i)
            {
                buffer[(size_t) w] = in[(size_t) i];
                const double lfo = std::sin (2.0 * pi * phase);
                phase += 1.5 / sr; if (phase >= 1.0) phase -= 1.0;
                const double ds = (0.005 * (1.0 + lfo) * 0.5 + 0.001) * sr;
                const int r1 = static_cast<int> (w - ds + size * 2) % size, r2 = (r1 + 1) % size;
                const double frac = ds - static_cast<int> (ds);
                const float delayed = static_cast<float> (buffer[(size_t) r1] * (1.0 - frac) + buffer[(size_t) r2] * frac);
                w = (w + 1) % size;
                same = got[(size_t) i] == in[(size_t) i] * (1.0f - 0.5f) + delayed * 0.5f;
            }
            expect (same, "TYPE Chorus renders bit for bit what CHORUS rendered before it had a TYPE");
        }
        {
            // A TYPE switch under a sounding signal: no step larger than either type makes by itself.
            auto step = [&] (const std::vector<float>& x, int from, int to)
            {
                double s = 0.0;
                for (int i = juce::jmax (1, from); i < to; ++i) s = std::max (s, std::abs ((double) x[(size_t) i] - x[(size_t) i - 1]));
                return s;
            };
            auto a = make (ChorusType::Chorus, 0, 2, 1.0), b = make (ChorusType::Ensemble, 0, 2, 1.0), sw = make (ChorusType::Chorus, 0, 2, 1.0);
            const auto A = run (a), B = run (b);
            std::vector<float> S ((size_t) n);
            const int at = n / 2, fade = (int) (0.010 * sr);
            for (int i = 0; i < n; ++i) { if (i == at) sw.type = ChorusType::Ensemble; S[(size_t) i] = sw.process (in[(size_t) i]); }
            const double steady = std::max (step (A, 0, n), step (B, 0, n)), got = step (S, at - 2, at + fade + 2);
            double after = 0.0;
            for (int i = at + fade + 2; i < n; ++i) after = std::max (after, std::abs ((double) S[(size_t) i] - B[(size_t) i]));
            expect (got <= steady + 0.6 / fade + 1.0e-6 && after < 1.0e-5,
                    (juce::String ("TYPE switched under a signal: the largest step in the 10 ms after it (") + juce::String (got, 4) + ") is no larger than a type's own ("
                     + juce::String (steady, 4) + "), and after the fade it is the Ensemble (" + juce::String (after, 8) + ")").toRawUTF8());
        }
        {
            // A note starts: Ensemble on an empty line, Chorus on the buffer it had.
            auto silentAfterStart = [&] (ChorusType type)
            {
                auto fx = make (type, 0, 2, 1.0);
                for (int i = 0; i < 4800; ++i) fx.process (in[(size_t) i]);
                fx.noteStart (0.25);
                float peak = 0.0f;
                for (int i = 0; i < 960; ++i) peak = std::max (peak, std::abs (fx.process (0.0f)));
                return peak;
            };
            expect (silentAfterStart (ChorusType::Ensemble) == 0.0f && silentAfterStart (ChorusType::Chorus) > 0.01f,
                    "a note start empties the Ensemble's line (a stolen voice does not replay the old note); the Chorus keeps its buffer, as before");
        }
        {
            // One ensemble per layer: notes started seconds apart move together; layer B has its own type.
            Rig r;
            r.set (ID::outputMode, (float) (int) OutputMode::StereoPan);
            r.set (ID::chorusOn, 1.0f); r.set (ID::chorusType, 1.0f); r.set (ID::chorusMix, 1.0f);
            r.run (0.37);
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 48, 0.8f) } });
            r.run (1.31);
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 55, 0.8f) } });
            r.run (0.73);
            r.block ({ { 17, juce::MidiMessage::noteOn (1, 60, 0.8f) } });
            r.run (0.2);
            const auto ph = r.p->ensemblePhasesForTest (false);
            double spread = 0.0;
            for (double a : ph) for (double b : ph) { double d = std::abs (a - b); d = std::min (d, 1.0 - d); spread = std::max (spread, d); }
            double side = 0.0, mid = 0.0;
            for (int i = 0; i < r.buf.getNumSamples(); ++i)
            {
                side += std::abs (r.buf.getSample (0, i) - r.buf.getSample (1, i));
                mid  += std::abs (r.buf.getSample (0, i) + r.buf.getSample (1, i));
            }
            expect (ph.size() == 3 && spread < 0.01 && side > 0.02 * mid,
                    (juce::String ("three notes started 1.3 s and 0.7 s apart carry one ensemble phase (") + juce::String ((int) ph.size()) + " voices, spread " + juce::String (spread, 4)
                     + " of a cycle), and in Stereo-Pan left differs from right").toRawUTF8());
            const float typeB = r.p->getAPVTS().getRawParameterValue (juce::String (Modules::kLayerBPrefix) + ID::chorusType)->load();
            r.set (ID::chorusType, 0.0f);
            const float typeBAfter = r.p->getAPVTS().getRawParameterValue (juce::String (Modules::kLayerBPrefix) + ID::chorusType)->load();
            r.set (ID::chorusType, 1.0f);
            expect (typeB == 1.0f && typeBAfter == 1.0f, "CHORUS TYPE is the Ensemble by default, in A and in B, and A's switch leaves B's alone");

            // The type travels in a preset as "Chorus": { "Type": "Ensemble" } and in the DAW state;
            // a preset without the key is a Chorus.
            auto rawOf = [] (SynthyProcessor& p, const juce::String& id) { return p.getAPVTS().getRawParameterValue (id)->load(); };
            const auto tmp = juce::File::createTempFile (".jass");
            r.set (ID::chorusMix, 0.37f);
            PresetIO::saveToFile (r.p->getAPVTS(), tmp, "ensemble");
            const auto json = juce::JSON::parse (tmp.loadFileAsString());
            const auto typeText = json["LayerA"]["Chorus"]["Type"].toString();
            juce::MemoryBlock state;
            r.p->getStateInformation (state);
            Rig back, daw;
            PresetIO::loadPreset (back.p->getAPVTS(), tmp, PresetIO::LoadScope::Whole);
            daw.p->setStateInformation (state.getData(), (int) state.getSize());
            expect (typeText == "Ensemble" && rawOf (*back.p, ID::chorusType) == 1.0f && std::abs (rawOf (*back.p, ID::chorusMix) - 0.37f) < 1.0e-6f
                    && rawOf (*daw.p, ID::chorusType) == 1.0f,
                    ("CHORUS TYPE round trip: the preset writes Chorus.Type = '" + typeText + "', loads it with MIX as stored, and the DAW state carries it").toRawUTF8());
            if (auto* chorusObj = json["LayerA"]["Chorus"].getDynamicObject())
                chorusObj->removeProperty ("Type");
            tmp.replaceWithText (juce::JSON::toString (json));
            PresetIO::loadPreset (back.p->getAPVTS(), tmp, PresetIO::LoadScope::Whole);
            expect (rawOf (*back.p, ID::chorusType) == 0.0f, "a preset from before the key (a Chorus object without Type) loads as Chorus, though the default is the Ensemble");
            {
                // ... and writes it down: saved again, the file says Chorus.
                PresetIO::saveToFile (back.p->getAPVTS(), tmp, "chorus");
                const auto again = juce::JSON::parse (tmp.loadFileAsString());
                // A DAW project from before the parameter: its state has no chorusType.
                Rig old;
                juce::MemoryBlock block;
                old.p->getStateInformation (block);
                auto xml = juce::AudioProcessor::getXmlFromBinary (block.getData(), (int) block.getSize());
                int removed = 0;
                if (xml != nullptr)
                    for (const juce::String id : { juce::String (ID::chorusType), juce::String (Modules::kLayerBPrefix) + ID::chorusType })
                        if (auto* el = xml->getChildByAttribute ("id", id)) { xml->removeChildElement (el, true); ++removed; }
                juce::MemoryBlock stripped;
                if (xml != nullptr) juce::AudioProcessor::copyXmlToBinary (*xml, stripped);
                Rig host;
                host.p->setStateInformation (stripped.getData(), (int) stripped.getSize());
                expect (again["LayerA"]["Chorus"]["Type"].toString() == "Chorus" && removed == 2
                        && rawOf (*host.p, ID::chorusType) == 0.0f && rawOf (*host.p, juce::String (Modules::kLayerBPrefix) + ID::chorusType) == 0.0f,
                        "a Chorus is written as Type = 'Chorus'; a DAW project from before the parameter loads as Chorus in both layers");
            }
            tmp.deleteFile();
        }
    }

    void combChecks()
    {
        using namespace Parameters;
        std::cout << "COMB (Story 21.17)" << std::endl;
        const double pi = juce::MathConstants<double>::pi;
        auto midiHz = [] (double m) { return 440.0 * std::pow (2.0, (m - 69.0) / 12.0); };
        // Strongest frequency within +/- `span` cents of hz, by a fine search on a Hann window.
        auto peakHz = [&] (const std::vector<float>& x, double rate, double hz, double span)
        {
            auto power = [&] (double f)
            {
                const double w = 2.0 * pi * f / rate, c = 2.0 * std::cos (w);
                double s1 = 0.0, s2 = 0.0;
                for (size_t n = 0; n < x.size(); ++n)
                {
                    const double win = 0.5 - 0.5 * std::cos (2.0 * pi * (double) n / (double) x.size());
                    const double s0 = win * x[n] + c * s1 - s2; s2 = s1; s1 = s0;
                }
                return s1 * s1 + s2 * s2 - c * s1 * s2;
            };
            double best = hz, step = span / 20.0;
            for (int pass = 0; pass < 3; ++pass, step /= 10.0)
            {
                const double centre = best; double top = -1.0;
                for (int k = -20; k <= 20; ++k)
                {
                    const double f = centre * std::pow (2.0, k * step / 1200.0), v = power (f);
                    if (v > top) { top = v; best = f; }
                }
            }
            return best;
        };
        auto cents = [] (double a, double b) { return 1200.0 * std::log2 (a / b); };

        {   // (a1) an impulse rings at the set pitch, whatever the rate and DAMP. DAMP 1 cuts at 500 Hz:
            // above A3 nothing rings there, so there is no pitch to measure.
            double worst = 0.0, worst8k = 0.0;
            for (double rate : { 44100.0, 96000.0, 192000.0 })
                for (double damp : { 0.0, 0.25, 1.0 })
                    for (double hz : { midiHz (33), midiHz (57), midiHz (81), 2000.0, 8000.0 })
                    {
                        if (damp == 1.0 && hz > 300.0) continue;
                        CombFilter f; f.prepare (rate); f.setEnabled (true); f.feedback = 0.99;
                        CombTuning t; t.set (hz, damp, rate);
                        // skip the impulse itself; the window covers the ring
                        std::vector<float> ring;
                        const int skip = (int) (4.0 * rate / hz), len = (int) std::min (0.4 * rate, (damp == 1.0 ? 25.0 : 150.0) * rate / hz);
                        for (int n = 0; n < skip + len; ++n)
                        {
                            const float y = f.process (n == 0 ? 1.0f : 0.0f, t);
                            if (n >= skip) ring.push_back (y);
                        }
                        const double off = std::abs (cents (peakHz (ring, rate, hz, 60.0), hz));
                        (hz < 5000.0 ? worst : worst8k) = std::max (hz < 5000.0 ? worst : worst8k, off);
                    }
            std::cout << "        ring against the set pitch: worst " << worst << " cents up to 2 kHz, " << worst8k << " at 8 kHz" << std::endl;
            expect (worst < 2.0 && worst8k < 10.0, "COMB rings in tune at 44.1 / 96 / 192 kHz, DAMP 0, 0.25 and 1");
        }

        // Level, sweep and ring of the filter alone at 48 kHz.
        auto rmsDb = [] (const std::vector<float>& x, size_t from, size_t to)
        {
            double e = 1.0e-20;
            for (size_t n = from; n < to; ++n) e += (double) x[n] * x[n];
            return 10.0 * std::log10 (e / (double) (to - from));
        };
        auto peakOf = [] (const std::vector<float>& x) { float p = 0.0f; for (float v : x) p = std::max (p, std::abs (v)); return p; };
        auto sawOf = [&] (double hz, size_t n) { std::vector<float> x (n); for (size_t k = 0; k < n; ++k) { const double ph = hz * (double) k / kSampleRate; x[k] = (float) (0.5 * (2.0 * (ph - std::floor (ph)) - 1.0)); } return x; };
        auto run = [&] (const std::vector<float>& x, double fb, const std::function<double (double)>& hz, double damp = 0.25)
        {
            CombFilter f; f.prepare (kSampleRate); f.setEnabled (true); f.feedback = fb;
            CombTuning t;
            std::vector<float> y (x.size());
            for (size_t n = 0; n < x.size(); ++n) { t.set (hz ((double) n / kSampleRate), damp, kSampleRate); y[n] = f.process (x[n], t); }
            return y;
        };
        const size_t two = (size_t) (2.0 * kSampleRate);
        juce::Random rng (21);
        std::vector<float> noise (two);
        for (auto& v : noise) v = rng.nextFloat() - 0.5f;
        {   // (b1)
            double lo = 99.0, hi = -99.0, peak = -99.0, noisePeak = -99.0;
            for (double fb : { 0.5, 0.85, 0.99 })
                for (int src = 0; src < 4; ++src)
                {
                    const double hz = midiHz (src == 1 ? 57 : src == 2 ? 81 : src == 3 ? 57 : 33);
                    const auto x = src == 3 ? noise : sawOf (hz, two);
                    const auto y = run (x, fb, [hz] (double) { return hz; });
                    const double d = rmsDb (y, two / 2, two) - rmsDb (x, two / 2, two);
                    lo = std::min (lo, d); hi = std::max (hi, d);
                    // ringing noise has random crests, a flat distribution has none: its own, wider limit
                    double& top = src == 3 ? noisePeak : peak;
                    top = std::max (top, 20.0 * std::log10 ((double) peakOf (y) / peakOf (x)));
                }
            std::cout << "        wet against dry, saws at TUNE 0 and noise, FB 0.5-0.99: " << lo << " .. " << hi << " dB, peak at most " << peak << " dB (noise " << noisePeak << ")" << std::endl;
            expect (lo > -4.0 && hi < 1.0 && peak < 3.0 && noisePeak < 5.0, "make-up: the wet level stays near the dry one, peaks included");
        }
        {   // the tooth at 0 Hz: a narrow pulse carries DC, FB 0.99 would make it 100 times larger
            std::vector<float> pulse (two);
            for (size_t n = 0; n < two; ++n) { const double ph = 110.0 * (double) n / kSampleRate; pulse[n] = ph - std::floor (ph) < 0.1 ? 0.5f : -0.5f; }
            const auto y = run (pulse, 0.99, [] (double) { return 110.0; });
            double mean = 0.0;
            for (size_t n = two / 2; n < two; ++n) mean += y[n];
            mean /= (double) (two / 2);
            const double level = rmsDb (y, two / 2, two);
            std::cout << "        pulse with a DC of -0.4: wet DC " << mean << ", level " << level << " dB" << std::endl;
            expect (std::abs (mean) < 0.02 && level > -20.0, "COMB does not ring on DC: the tone stays, the offset does not");
        }
        {   // (b2) the bite sweep keeps its movement, a ring outlives its input
            const double hz = midiHz (33);
            const auto x = sawOf (hz, two / 2);
            const auto y = run (x, 0.85, [hz] (double s) { return hz * std::pow (2.0, 0.6 + 3.4 * std::exp (-s / 0.12)); });
            double lo = 99.0, hi = -199.0;
            for (size_t at = 960; at + 480 <= (size_t) (0.5 * kSampleRate); at += 480)
            { const double d = rmsDb (y, at, at + 480); lo = std::min (lo, d); hi = std::max (hi, d); }
            std::vector<float> burst (two / 2, 0.0f);
            for (size_t n = 0; n < (size_t) (0.05 * kSampleRate); ++n) burst[n] = noise[n];
            const double a3 = midiHz (57);
            const auto ring = run (burst, 0.99, [a3] (double) { return a3; });
            // the uncompensated filter, written out
            std::vector<float> raw (burst.size(), 0.0f);
            { CombTuning t; t.set (a3, 0.25, kSampleRate); float low = 0.0f; auto at = [&raw] (int k) { return k >= 0 ? raw[(size_t) k] : 0.0f; };
              for (int n = 0; n < (int) raw.size(); ++n)
              { const int i = n - t.whole; low += t.lp * (t.c0 * at (i + 1) + t.c1 * at (i) + t.c2 * at (i - 1) + t.c3 * at (i - 2) - low); raw[(size_t) n] = burst[(size_t) n] + 0.99f * low; } }
            const size_t r0 = (size_t) (0.2 * kSampleRate), r1 = (size_t) (0.3 * kSampleRate);
            const double kept = rmsDb (ring, r0, r1) - rmsDb (raw, r0, r1);
            std::cout << "        bite sweep moves " << hi - lo << " dB; ring after a burst " << kept << " dB re uncompensated" << std::endl;
            expect (hi - lo > 9.0 && kept > -18.0, "make-up: the sweep is not flattened, the ring is not swallowed");
        }
        {   // (e) wild modulation at the top of FB
            const auto y = run (noise, 0.99, [&] (double s) { return 220.0 * std::pow (2.0, 4.0 * std::sin (2.0 * pi * 6.0 * s)); }, 0.0);
            bool fine = true; for (float v : y) fine = fine && std::isfinite (v);
            expect (fine && peakOf (y) < 2.0f, "FB 0.99 under a +/-4 octave LFO stays finite and bounded");
        }

        // --- in the synth: NOISE through COMB, everything else off
        const juce::String bp (Modules::kLayerBPrefix);
        struct P { bool on = true, layerB = false; float tune = 0.0f, fb = 0.98f; int out = (int) OutputMode::Mono; };
        auto patch = [&] (Rig& r, const P& p)
        {
            const juce::String pre = p.layerB ? bp : juce::String();
            if (p.layerB) { setParam (*r.p, ID::layerFocus, 1.0f); setParam (*r.p, ID::layerALevel, 0.0f); }
            for (const juce::String& off : std::initializer_list<juce::String> { ID::filterOn, ID::distortionOn, ID::formantOn, ID::wavefoldOn, ID::bitcrushOn,
                                     ID::phaserOn, ID::delayOn, ID::chorusOn, ID::reverbOn, ID::lfoOn (1), ID::modMatrixOn, ID::subOn, ID::pitchEnvOn,
                                     ID::oscOn (1), ID::oscOn (2), ID::oscOn (3), ID::mixModeOn, ID::glideOn })
                setParam (*r.p, pre + off, 0.0f);
            setParam (*r.p, ID::stereoOn, 0.0f); setParam (*r.p, ID::compOn, 0.0f);
            setParam (*r.p, ID::outputMode, (float) p.out);
            setParam (*r.p, pre + ID::sustain, 1.0f);
            setParam (*r.p, pre + ID::noiseOn, 1.0f); setParam (*r.p, pre + ID::noiseAmp, 0.5f);
            setParam (*r.p, pre + ID::combTune, p.tune); setParam (*r.p, pre + ID::combFb, p.fb);
            setParam (*r.p, pre + ID::combOn, p.on ? 1.0f : 0.0f);
        };
        // Power at the note against the power half way to the next tooth.
        auto toothDb = [&] (const std::vector<float>& x, double hz)
        {
            double on = 1.0e-20, off = 1.0e-20;
            const std::vector<double> d (x.begin(), x.end());
            for (int k = 1; k <= 4; ++k)
            {   const double a = hannGoertzel (d, hz * k), b = hannGoertzel (d, hz * (k + 0.5)); on += a * a; off += b * b; }
            return 10.0 * std::log10 (on / off);
        };
        auto held = [&] (const P& p, int note, double seconds = 2.0, std::function<void (Rig&)> tweak = {})
        {
            Rig r;
            patch (r, p);
            if (tweak) tweak (r);
            r.block ({ { 0, juce::MidiMessage::noteOn (1, note, 0.8f) } });
            r.run (0.3);
            return renderLR (r, seconds).l;
        };
        {   // (a2)
            const double a3 = midiHz (57);
            P off; off.on = false;
            P up;  up.tune = 12.0f;
            P b;   b.layerB = true;
            const double on1 = toothDb (held ({}, 57), a3), on2 = toothDb (held ({}, 69), midiHz (69)), dry = toothDb (held (off, 57), a3),
                         oct = toothDb (held (up, 57), 2.0 * a3), lb = toothDb (held (b, 57), a3);
            std::cout << "        noise, teeth over gaps: A3 " << on1 << ", A4 " << on2 << ", TUNE +12 " << oct << ", layer B " << lb << ", COMB off " << dry << " dB" << std::endl;
            expect (on1 > 15.0 && on2 > 15.0 && oct > 15.0 && lb > 15.0 && dry < 8.0, "noise through COMB plays the note (A and B, TUNE +12); without COMB it does not");
            // a tooth is a few cents wide: long enough to find its middle
            const auto plain = held ({}, 57, 6.0);
            const auto bent  = held ({}, 57, 6.0, [&] (Rig& r) { setParam (*r.p, ID::bendRange, 2.0f); r.block ({ { 0, juce::MidiMessage::pitchWheel (1, 16383) } }); });
            const double knob = a3 * CombTuning::kReferenceHz / midiHz (60);   // the comb's A3: FREQ 262 is C4
            const double p0 = cents (peakHz (plain, kSampleRate, knob, 60.0), knob), p1 = cents (peakHz (bent, kSampleRate, knob * std::pow (2.0, 2.0 / 12.0), 60.0), knob);
            std::cout << "        A3 at " << p0 << " cents, bent up 2 st at " << p1 << " cents" << std::endl;
            expect (std::abs (p0) < 6.0 && std::abs (p1 - 200.0) < 6.0, "COMB is in tune in the synth and follows the bend");
            {   // a saw at the knob's 262 Hz: its upper harmonics sit on the teeth (against MIX 0)
                auto saw = [&] (float mix) { P p; p.fb = 0.99f; return held (p, 45, 2.0, [&] (Rig& r)
                {
                    setParam (*r.p, ID::noiseOn, 0.0f); setParam (*r.p, ID::oscOn (1), 1.0f); setParam (*r.p, ID::oscWave (1), (float) (int) WaveformType::Sawtooth);
                    setParam (*r.p, ID::oscFreq (1), 262.0f); setParam (*r.p, ID::oscAmp (1), 0.3f); setParam (*r.p, ID::oscUniVoices (1), 1.0f);
                    setParam (*r.p, ID::combMix, mix);
                }); };
                const auto w = saw (1.0f), d = saw (0.0f);
                const std::vector<double> wd (w.begin(), w.end()), dd (d.begin(), d.end());
                const double hz = midiHz (45) * 262.0 / midiHz (60);
                auto gain = [&] (int k) { return 20.0 * std::log10 (hannGoertzel (wd, hz * k) / hannGoertzel (dd, hz * k)); };
                const double tilt = gain (4) - gain (1);
                std::cout << "        saw at FREQ 262, FB 0.99: harmonic 4 against 1 changes by " << tilt << " dB" << std::endl;
                expect (std::abs (tilt) < 3.0, "COMB and the oscillators share one C4: high FB keeps the upper harmonics");
            }
            {   // MIX, DAMP and their modulation reach the filter, on both channels; the other pitch movers too
                auto lr = [&] (std::function<void (Rig&)> tweak, bool on = true)
                {
                    Rig r;
                    P p; p.on = on; p.out = (int) OutputMode::StereoPan;
                    patch (r, p);
                    tweak (r);
                    r.block ({ { 0, juce::MidiMessage::noteOn (1, 57, 1.0f) } });
                    r.run (0.3);
                    return renderLR (r, 1.0);
                };
                auto slot = [&] (Rig& r, const char* module, int param, float amount)
                {
                    setParam (*r.p, ID::modMatrixOn, 1.0f); setParam (*r.p, ID::modSlotSource (1), (float) (int) ModSource::Velocity);
                    setParam (*r.p, ID::modSlotModule (1), (float) ModDest::moduleIndexForLabel (module));
                    setParam (*r.p, ID::modSlotParam (1), (float) param); setParam (*r.p, ID::modSlotAmount (1), amount);
                };
                auto tooth = [&] (const std::vector<float>& x, double hz) { const std::vector<double> d (x.begin(), x.end()); double e = 0.0; for (double c = -4.0; c <= 4.0; c += 1.0) e += std::pow (hannGoertzel (d, hz + c), 2.0); return 10.0 * std::log10 (e + 1.0e-20); };
                const auto off  = lr ([] (Rig&) {}, false);
                const auto mix0 = lr ([] (Rig& r) { setParam (*r.p, ID::combMix, 0.0f); });
                expect (off.l == mix0.l && off.r == mix0.r, "MIX 0 is COMB off, sample for sample");
                const auto bright = lr ([] (Rig& r) { setParam (*r.p, ID::combDamp, 0.0f); });
                const auto dull   = lr ([] (Rig& r) { setParam (*r.p, ID::combDamp, 0.7f); });
                auto top = [&] (const std::vector<float>& x) { return tooth (x, knob * 8) - tooth (x, knob); };
                expect (top (dull.l) < top (bright.l) - 10.0, "DAMP takes the upper teeth down");
                const auto dampMod = lr ([&] (Rig& r) { setParam (*r.p, ID::combDamp, 0.2f); slot (r, "COMB", 2, 1.0f); });
                const auto dampSet = lr ([] (Rig& r) { setParam (*r.p, ID::combDamp, 0.7f); });
                expect (std::abs (top (dampMod.l) - top (dampSet.l)) < 1.5 && std::abs (top (dampMod.r) - top (dampSet.r)) < 1.5, "MOD MATRIX > DAMP: amount 1 is +0.5, left and right");
                const auto fbMod  = lr ([&] (Rig& r) { setParam (*r.p, ID::combFb, 0.5f); slot (r, "COMB", 1, 1.0f); });
                const auto fbSet  = lr ([] (Rig& r) { setParam (*r.p, ID::combFb, 0.9f); });
                const auto mixMod = lr ([&] (Rig& r) { setParam (*r.p, ID::combMix, 1.0f); slot (r, "COMB", 3, -1.0f); });
                const auto mixSet = lr ([] (Rig& r) { setParam (*r.p, ID::combMix, 0.5f); });
                auto close = [] (const LR& a, const LR& b)
                {
                    float m = 0.0f;
                    for (size_t n = 0; n < a.l.size(); ++n) m = std::max ({ m, std::abs (a.l[n] - b.l[n]), std::abs (a.r[n] - b.r[n]) });
                    return m < 1.0e-3f;
                };
                expect (close (fbMod, fbSet) && ! close (fbMod, lr ([] (Rig& r) { setParam (*r.p, ID::combFb, 0.5f); })), "MOD MATRIX > FB: amount 1 is +0.4, left and right");
                expect (close (mixMod, mixSet) && ! close (mixSet, bright), "MOD MATRIX > MIX: amount -1 is -0.5, left and right");
                const auto osc = lr ([&] (Rig& r) { slot (r, "Alle OSC", 3, 1.0f); });
                expect (toothDb (osc.l, 2.0 * knob) > 15.0 && tooth (osc.l, knob) < tooth (osc.l, 2.0 * knob) - 10.0, "'Alle OSC' FREQ moves the comb with the oscillators");
                const auto env = lr ([] (Rig& r) { setParam (*r.p, ID::pitchEnvOn, 1.0f); setParam (*r.p, ID::pitchEnvAmount, 12.0f); setParam (*r.p, ID::pitchEnvTime, 2.0f); });
                expect (toothDb (env.l, knob) < 10.0, "PITCH ENV moves the comb");
                const auto quant = lr ([&] (Rig& r) { slot (r, "COMB", 0, 0.255f); setParam (*r.p, ID::modSlotQuant (1), 1.0f); });   // 12.24 st -> 12
                const auto plain12 = lr ([] (Rig& r) { setParam (*r.p, ID::combTune, 12.0f); });
                expect (close (quant, plain12), "QUANT snaps a COMB TUNE row to semitones");
            }
            // MOD MATRIX: velocity on COMB > TUNE at +0.25 = one octave (velocity 1)
            Rig m;
            patch (m, {});
            setParam (*m.p, ID::modMatrixOn, 1.0f);
            setParam (*m.p, ID::modSlotSource (1), (float) (int) ModSource::Velocity);
            setParam (*m.p, ID::modSlotModule (1), (float) ModDest::moduleIndexForLabel ("COMB"));
            setParam (*m.p, ID::modSlotParam (1), 0.0f); setParam (*m.p, ID::modSlotAmount (1), 0.25f);
            setParam (*m.p, ID::combOn, 1.0f);
            m.block ({ { 0, juce::MidiMessage::noteOn (1, 57, 1.0f) } });
            m.run (0.3);
            const auto mod = renderLR (m, 2.0).l;
            const std::vector<double> modD (mod.begin(), mod.end());
            expect (toothDb (mod, 2.0 * a3) > 15.0 && hannGoertzel (modD, a3) < 0.1 * hannGoertzel (modD, 2.0 * a3), "MOD MATRIX > COMB TUNE: amount 0.25 is one octave");
            // GLIDE: a slow slide from A3 to A4 is still on its way after 0.3 s and arrives
            Rig g;
            patch (g, {});
            setParam (*g.p, ID::glideOn, 1.0f); setParam (*g.p, ID::glideTime, 1.0f);
            g.block ({ { 0, juce::MidiMessage::noteOn (1, 57, 0.8f) } });
            g.run (0.3);
            g.block ({ { 0, juce::MidiMessage::noteOff (1, 57) }, { 1, juce::MidiMessage::noteOn (1, 69, 0.8f) } });
            const auto way = renderLR (g, 0.2).l;
            g.run (2.0);
            const auto there = renderLR (g, 2.0).l;
            expect (toothDb (way, midiHz (69)) < 6.0 && toothDb (there, midiHz (69)) > 15.0, "GLIDE slides the comb too");
        }
        {   // (a3) no old ring. NOISE off after the ring: only what the line still holds could sound.
            auto level = [&] (Rig& r, double s) { const auto x = renderLR (r, s); return std::max (peakOf (x.l), peakOf (x.r)); };
            P p; p.fb = 0.99f; p.out = (int) OutputMode::StereoPan;
            Rig r;
            patch (r, p);
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 45, 0.8f) } });
            r.run (1.0);
            setParam (*r.p, ID::combOn, 0.0f); setParam (*r.p, ID::noiseOn, 0.0f);
            r.run (0.1);
            setParam (*r.p, ID::combOn, 1.0f);
            r.block ({});
            const float again = level (r, 0.2);
            // one channel and back: channel 2 joins with an empty line
            Rig q;
            patch (q, p);
            q.block ({ { 0, juce::MidiMessage::noteOn (1, 45, 0.8f) } });
            q.run (1.0);
            setParam (*q.p, ID::outputMode, (float) (int) OutputMode::Mono);
            q.run (0.1);
            setParam (*q.p, ID::noiseOn, 0.0f);
            q.run (3.5);   // channel 1 rings out here, channel 2 keeps what it had
            setParam (*q.p, ID::outputMode, (float) p.out);
            q.block ({});
            const auto back = renderLR (q, 0.2);
            // a new note on the same voice
            Rig n;
            patch (n, p);
            for (int k = 0; k < 24; ++k)   // more notes than voices: every voice has rung
            {
                n.block ({ { 0, juce::MidiMessage::noteOn (1, 45, 0.8f) } }); n.run (0.1);
                n.block ({ { 0, juce::MidiMessage::noteOff (1, 45) } });
            }
            n.run (6.0);
            setParam (*n.p, ID::noiseOn, 0.0f);
            n.run (0.1);
            float stale = 0.0f;
            for (int k = 0; k < 8; ++k) { n.block ({ { 0, juce::MidiMessage::noteOn (1, 48 + k, 0.8f) } }); stale = std::max (stale, level (n, 0.05)); }
            std::cout << "        left over: switched on again " << again << ", second channel back " << peakOf (back.r) << " (first " << peakOf (back.l) << "), new notes " << stale << std::endl;
            expect (again < 1.0e-5f && peakOf (back.r) < 1.0e-3f && stale < 1.0e-5f, "no old ring: COMB back on, output mode back, new note");
        }
        {   // the preset, and RANDOM
            auto raw = [] (Rig& r, const juce::String& id) { return r.p->getAPVTS().getRawParameterValue (id)->load(); };
            Rig built;
            setParam (*built.p, ID::layerFocus, 2.0f);
            const float a[] = { 1.0f, 20.3f, 0.7f, 0.4f, 0.6f }, bb[] = { 1.0f, -7.0f, 0.2f, 0.9f, 0.3f };
            const char* const ids[] = { ID::combOn, ID::combTune, ID::combFb, ID::combDamp, ID::combMix };
            for (int k = 0; k < 5; ++k) { setParam (*built.p, ids[k], a[k]); setParam (*built.p, bp + ids[k], bb[k]); }
            auto var = juce::JSON::parse (juce::JSON::toString (PresetIO::toVar (built.p->getAPVTS(), "comb"), false, 12));
            Rig fresh;
            PresetIO::applyVar (fresh.p->getAPVTS(), var);
            bool same = true;
            for (int k = 0; k < 5; ++k)
                same = same && std::abs (raw (fresh, ids[k]) - a[k]) < 0.006f && std::abs (raw (fresh, bp + ids[k]) - bb[k]) < 0.006f;
            expect (same, "save -> load: COMB comes back, layers A and B");
            for (const char* lay : { "LayerA", "LayerB" })
                var[juce::Identifier (lay)].getDynamicObject()->removeProperty ("Comb");
            PresetIO::applyVar (fresh.p->getAPVTS(), var);
            expect (raw (fresh, ID::combOn) < 0.5f && raw (fresh, bp + ID::combOn) < 0.5f && std::abs (raw (fresh, ID::combFb) - 0.85f) < 1.0e-3f,
                    "a preset without COMB loads with it off, at its defaults");
            bool tame = true;
            for (int k = 0; k < 30; ++k)
            {
                fresh.p->randomize();
                const float fb = raw (fresh, ID::combFb), t = raw (fresh, ID::combTune);
                tame = tame && fb > 0.29f && fb < 0.91f && (std::abs (t) < 0.01f || std::abs (t - 12.0f) < 0.01f || std::abs (t - 19.0f) < 0.01f || std::abs (t - 24.0f) < 0.01f);
            }
            expect (tame, "RANDOM keeps COMB's FB and TUNE in the musical range");
        }
    }

    void bendChecks()
    {
        using namespace Parameters;
        const juce::String bp (Modules::kLayerBPrefix);
        // One sine at the key, nothing that moves it: what the estimator reads cleanly.
        auto sinePatch = [] (Rig& r, const juce::String& pre)
        {
            setParam (*r.p, pre + ID::oscOn (1), 1.0f);  setParam (*r.p, pre + ID::oscWave (1), 0.0f);
            setParam (*r.p, pre + ID::oscFreq (1), 261.63f);
            setParam (*r.p, pre + ID::oscOn (2), 0.0f);  setParam (*r.p, pre + ID::oscOn (3), 0.0f);
            setParam (*r.p, pre + ID::filterOn, 0.0f);   setParam (*r.p, pre + ID::lfoOn (1), 0.0f);
            setParam (*r.p, pre + ID::modMatrixOn, 0.0f);
            setParam (*r.p, pre + ID::sustain, 1.0f);
        };
        auto bend = [] (Rig& r, int value14, int channel = 1)
        {
            r.block ({ { 0, juce::MidiMessage::pitchWheel (channel, value14) } });
            r.run (0.1);   // past the voice's ramp
        };
        auto within = [] (double value, double target, double tol) { return std::abs (value - target) <= tol; };

        std::cout << "Pitch bend: a held note, range 2 / 12 / 0 (Story 22.2)" << std::endl;
        {
            Rig r;
            sinePatch (r, {});
            expect (juce::roundToInt (r.p->getAPVTS().getRawParameterValue (ID::bendRange)->load()) == 2, "BEND defaults to 2 semitones");
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 60, 0.8f) } });
            r.run (0.1);
            const double f0 = measureHz (r, 0.3);
            expect (within (f0, 261.63, 0.5), "the estimator reads C4 as 261.6 Hz");
            bend (r, 16383);
            expect (within (cents (measureHz (r, 0.3), f0), 200.0, 2.0), "range 2, strip fully up: +2 semitones");
            bend (r, 0);
            expect (within (cents (measureHz (r, 0.3), f0), -200.0, 2.0), "range 2, strip fully down: -2 semitones");
            bend (r, 8192);
            expect (within (cents (measureHz (r, 0.3), f0), 0.0, 0.5), "strip released (8192): back on the note");
            r.set (ID::bendRange, 12.0f);
            bend (r, 16383);
            expect (within (cents (measureHz (r, 0.3), f0), 1200.0, 2.0), "range 12, strip fully up: +1 octave");
            r.set (ID::bendRange, 0.0f);
            r.run (0.1);
            expect (within (cents (measureHz (r, 0.3), f0), 0.0, 0.5), "range 0: the strip moves nothing");
            r.set (ID::bendRange, 2.0f);
            bend (r, 8192);
            bend (r, 16383, SynthyProcessor::kPatternChannel);   // JASS's own channels are not read
            expect (within (cents (measureHz (r, 0.3), f0), 0.0, 0.5), "pitch bend on a reserved channel (14) is ignored");
            // A note that starts under a standing bend starts AT it, no ramp from the centre.
            r.block ({ { 0, juce::MidiMessage::noteOff (1, 60) } });
            r.run (1.0);
            bend (r, 16383);
            // Measured from the note-on block itself, 50 ms: a note ramping in from the centre
            // (20 ms) would read some 40 cents flat here.
            const auto start = renderLeftFrom (r, { { 0, juce::MidiMessage::noteOn (1, 60, 0.8f) } }, 0.05);
            expect (within (cents (hzOf (start), f0), 200.0, 5.0), "a note started under a standing bend is bent from its first cycle");
            // What clears a standing bend without the hardware.
            r.block ({ { 0, juce::MidiMessage::controllerEvent (1, 121, 0) } });
            r.run (0.1);
            expect (within (cents (measureHz (r, 0.3), f0), 0.0, 0.5), "CC 121 (Reset All Controllers) recentres the bend");
            // 22.20: a keyboard (device 0) bends, then is unplugged - its bend recentres.
            r.p->setDeviceRowForTest (0, nullptr, SynthyProcessor::kFollow);
            r.p->injectDeviceMidiForTest (0, juce::MidiMessage::pitchWheel (1, 16383), 0);
            r.block();
            r.run (0.1);
            const bool bentByDevice = within (cents (measureHz (r, 0.3), f0), 200.0, 5.0);
            r.p->releaseDeviceForTest (0);
            r.block();
            r.p->releaseDeviceForTest (-1);
            r.run (0.1);
            expect (bentByDevice && within (cents (measureHz (r, 0.3), f0), 0.0, 0.5), "a keyboard unplugged mid-bend: its bend recentres");
        }
        std::cout << "Pitch bend: the on-screen pitch wheel (22.2 addendum)" << std::endl;
        {
            Rig r;
            sinePatch (r, {});
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 60, 0.8f) } });
            r.run (0.1);
            const double f0 = measureHz (r, 0.3);
            r.p->setScreenPitchBend (1.0f);
            r.run (0.1);
            expect (within (cents (measureHz (r, 0.3), f0), 200.0, 2.0), "screen wheel fully up, range 2: +2 semitones");
            expect (within (r.p->getPitchBendShown(), 1.0, 1.0e-6), "the shown bend is the screen wheel's");
            r.p->setScreenPitchBend (1.0f);   // a screen bend pending and the strip in the same block: MIDI wins
            bend (r, 0);
            expect (within (cents (measureHz (r, 0.3), f0), -200.0, 2.0), "screen bend and MIDI bend in one block: the MIDI bend wins");
            expect (within (r.p->getPitchBendShown(), -1.0, 1.0e-6), "...and the wheel shows it");
            r.p->setScreenPitchBend (0.0f);
            r.run (0.1);
            expect (within (cents (measureHz (r, 0.3), f0), 0.0, 0.5), "screen wheel released: back on the note");
        }
        std::cout << "Pitch bend: WAVETABLE and SUB bend like the oscillators" << std::endl;
        for (const bool sub : { false, true })
        {
            Rig r;   // one generator alone; the ratio bent / unbent is what counts, whatever its waveform
            sinePatch (r, {});
            setParam (*r.p, ID::oscOn (1), 0.0f);
            if (sub) { r.set (ID::subOn, 1.0f); r.set (ID::subLevel, 0.8f); }
            else     { r.set (ID::wavetableOn, 1.0f); r.set (ID::wavetableFreq, 261.63f); r.set (ID::wavetableAmp, 0.8f); }
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 60, 0.8f) } });
            r.run (0.1);
            const double f0 = measureHz (r, 0.3);
            bend (r, 16383);
            expect (f0 > 20.0 && within (cents (measureHz (r, 0.3), f0), 200.0, 2.0),
                    sub ? "SUB alone: +2 semitones under the full strip" : "WAVETABLE alone: +2 semitones under the full strip");
        }
        std::cout << "Pitch bend: sequenced notes bend, the step preview does not" << std::endl;
        {
            Rig r;   // a one-step figure, 2 s per step: the pattern channel holds one note
            sinePatch (r, {});
            auto& st = r.p->getPatterns().steps[0];
            st.setOn (0, true); st.setPitch (0, 0);
            r.set (ID::seqLength, 1.0f); r.set (ID::seqSync, 0.0f); r.set (ID::seqRate, 0.5f); r.set (ID::seqGate, 1.0f);
            r.set (ID::seqOn, 1.0f);
            PresetIO::hooks (r.p->getAPVTS()).applySeqLatchRoot (0, 60);
            r.run (0.2);
            const double f0 = measureHz (r, 0.3);
            expect (within (f0, 261.63, 0.5), "the latched figure plays C4");
            bend (r, 16383);
            expect (within (cents (measureHz (r, 0.3), f0), 200.0, 2.0), "STEP SEQ note under the strip: +2 semitones");
        }
        {
            Rig r;
            sinePatch (r, {});
            r.block ({ { 0, juce::MidiMessage::pitchWheel (1, 16383) } });
            r.block ({ { 0, juce::MidiMessage::noteOn (SynthyProcessor::kAuditionChannel, 60, 0.8f) } });
            r.run (0.1);
            expect (within (measureHz (r, 0.3), 261.63, 0.5), "step preview (ch 15) under a full bend stays on C4");
        }
        {
            Rig r;
            sinePatch (r, {});
            r.block ({ { 0, juce::MidiMessage::pitchWheel (1, 16383) } });
            r.block ({ { 0, juce::MidiMessage::noteOn (SynthyProcessor::kDroneChannel, 60, 0.8f) } });
            r.run (0.1);
            expect (within (measureHz (r, 0.3), 261.63, 0.5), "the drone's channel (16) under a full bend stays on C4");
        }
        {
            Rig r;   // layer B's preview: B alone sounds it (selection A, nothing held)
            sinePatch (r, bp);
            setParam (*r.p, bp + ID::filterTrack, 0.0f);
            r.block ({ { 0, juce::MidiMessage::pitchWheel (1, 16383) } });
            r.block ({ { 0, juce::MidiMessage::noteOn (SynthyProcessor::kAuditionChannelB, 60, 0.8f) } });
            r.run (0.1);
            expect (within (measureHz (r, 0.3), 261.63, 0.5), "layer B's step preview (ch 12) under a full bend stays on C4");
        }
        std::cout << "Pitch bend: each layer its own range (A 2, B 12)" << std::endl;
        {
            Rig r;
            sinePatch (r, {}); sinePatch (r, bp);
            setParam (*r.p, bp + ID::filterTrack, 0.0f);
            setParam (*r.p, bp + ID::bendRange, 12.0f);
            r.set (ID::layerFocus, 2.0f);   // A+B: the key plays both
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 60, 0.8f) } });
            bend (r, 16383);
            r.set (ID::layerBLevel, 0.0f); r.run (0.1);
            const double a = measureHz (r, 0.3);
            r.set (ID::layerBLevel, 1.0f); r.set (ID::layerALevel, 0.0f); r.run (0.1);
            const double b = measureHz (r, 0.3);
            expect (within (cents (a, 261.63), 200.0, 3.0), "layer A alone: a whole tone up");
            expect (within (cents (b, 261.63), 1200.0, 3.0), "layer B alone: an octave up");
        }
        std::cout << "Pitch bend: the SAMPLER's rate follows (tape and STRETCH)" << std::endl;
        {
            // Directly at a SamplePlayer: one second of a 262 Hz sine as a looped single sample.
            SampleZone z;
            z.fileSampleRate = kSampleRate;
            z.data[0].resize ((size_t) kSampleRate);
            for (size_t i = 0; i < z.data[0].size(); ++i)
                z.data[0][i] = 0.5f * (float) std::sin (juce::MathConstants<double>::twoPi * 262.0 * (double) i / kSampleRate);
            std::vector<SampleZone> zones;
            zones.push_back (std::move (z));
            const SampleSet set ("sine", std::move (zones), false);
            const double up2 = std::pow (2.0, 2.0 / 12.0);
            for (const bool stretch : { false, true })
            {
                SamplePlayer sp;
                sp.setSampleRate (kSampleRate);
                sp.setEnabled (true);
                sp.setMode (SamplePlayer::Mode::Loop);
                sp.setStretchMode (stretch);
                sp.setSource (&set);
                auto play = [&sp] (double seconds)
                {
                    std::vector<float> x ((size_t) (seconds * kSampleRate));
                    for (auto& v : x) v = sp.nextSample().l;
                    return x;
                };
                sp.trigger (1.0, 60);
                play (0.3);
                const double f0 = hzOf (play (0.5));
                sp.setPitchBend (up2);
                play (0.3);
                const double f1 = hzOf (play (0.5));
                sp.setPitchBend (1.0);
                play (0.3);
                const double f2 = hzOf (play (0.5));
                const double tol = stretch ? 10.0 : 1.0;   // the stretch engine's pitch is not sample-exact
                expect (within (f0, 262.0, 0.5) && within (cents (f1, f0), 200.0, tol) && within (cents (f2, f0), 0.0, tol),
                        stretch ? "STRETCH: bend factor 2 semitones up and back" : "tape: bend factor 2 semitones up and back");
                // A note started under a held strip: the factor is there BEFORE the trigger.
                SamplePlayer held;
                held.setSampleRate (kSampleRate);
                held.setEnabled (true);
                held.setMode (SamplePlayer::Mode::Loop);
                held.setStretchMode (stretch);
                held.setSource (&set);
                held.setPitchBend (up2);
                held.trigger (1.0, 60);
                std::vector<float> y ((size_t) (0.8 * kSampleRate));
                for (auto& v : y) v = held.nextSample().l;
                y.erase (y.begin(), y.begin() + (int) (0.3 * kSampleRate));
                expect (within (cents (hzOf (y), 262.0), 200.0, tol),
                        stretch ? "STRETCH: a note triggered under a set bend plays bent" : "tape: a note triggered under a set bend plays bent");
            }
        }
        std::cout << "Pitch bend: BEND in presets (appended, missing = 2)" << std::endl;
        {
            Rig src;
            src.set (ID::bendRange, 7.0f);
            setParam (*src.p, bp + ID::bendRange, 5.0f);
            auto raw = [] (Rig& r, const juce::String& id) { return juce::roundToInt (r.p->getAPVTS().getRawParameterValue (id)->load()); };
            const auto text = juce::JSON::toString (PresetIO::toVar (src.p->getAPVTS(), "bend"), false, 12);
            {
                Rig dst;
                PresetIO::applyVar (dst.p->getAPVTS(), juce::JSON::parse (text));
                expect (raw (dst, ID::bendRange) == 7 && raw (dst, bp + ID::bendRange) == 5, "save -> load: A's range 7 and B's 5 are back");
            }
            {
                auto v = juce::JSON::parse (text);   // a file from before 22.2: no BendRange
                auto* glide = v["LayerA"]["Glide"].getDynamicObject();
                const bool had = glide != nullptr && glide->hasProperty ("BendRange");
                expect (had, "the range is written as LayerA.Glide.BendRange");
                if (glide != nullptr) glide->removeProperty ("BendRange");
                Rig dst;
                dst.set (ID::bendRange, 9.0f);
                PresetIO::applyVar (dst.p->getAPVTS(), v);
                expect (raw (dst, ID::bendRange) == 2, "a file without BendRange loads range 2");
            }
        }

        std::cout << "Mod Wheel: CC 1 as the ninth matrix source" << std::endl;
        auto wheel = [] (Rig& r, int value, int channel = 1)
        {
            r.block ({ { 0, juce::MidiMessage::controllerEvent (channel, 1, value) } });
            r.run (0.1);
        };
        auto route = [] (Rig& r, int module, int param, float amount)
        {
            r.set (ID::modMatrixOn, 1.0f);
            setParam (*r.p, ID::modSlotSource (1), (float) (int) ModSource::ModWheel);
            setParam (*r.p, ID::modSlotModule (1), (float) module);
            setParam (*r.p, ID::modSlotParam (1),  (float) param);
            setParam (*r.p, ID::modSlotAmount (1), amount);
        };
        {
            Rig r;
            const auto* srcParam = dynamic_cast<juce::AudioParameterChoice*> (r.p->getAPVTS().getParameter (ID::modSlotSource (1)));
            expect (srcParam != nullptr && srcParam->choices.size() == ModMatrixConfig::kNumSources
                    && srcParam->choices[(int) ModSource::ModWheel] == "Mod Wheel" && srcParam->choices[(int) ModSource::ChaosY] == "Chaos Y",
                    "SRC lists Mod Wheel last, after Chaos Y");
            wheel (r, 127);
            expect (within (r.p->getModWheelValue(), 1.0, 1.0e-6), "CC 1 = 127 on channel 1: the wheel is at 1");
            wheel (r, 0, SynthyProcessor::kPatternChannelB);
            expect (within (r.p->getModWheelValue(), 1.0, 1.0e-6), "CC 1 on a reserved channel (13) is ignored");
            r.p->resetToDefault();
            expect (within (r.p->getModWheelValue(), 1.0, 1.0e-6), "RESET leaves the wheel where it stands");
            r.block ({ { 0, juce::MidiMessage::controllerEvent (1, 121, 0) } });
            expect (within (r.p->getModWheelValue(), 0.0, 1.0e-6), "CC 121 (Reset All Controllers) zeroes the wheel");
            r.p->setScreenModWheel (1.0f);
            expect (within (r.p->getModWheelValue(), 1.0, 1.0e-6), "the on-screen mod wheel sets the source to 1");
        }
        {
            Rig r;   // Mod Wheel -> Alle OSC FREQ, AMT 1: the source's value reads as octaves
            sinePatch (r, {});
            const auto mp = ModDest::fromLegacyTarget ((int) LFOTarget::Frequency);
            route (r, mp.module, mp.param, 1.0f);
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 60, 0.8f) } });
            r.run (0.1);
            const double f0 = measureHz (r, 0.3);
            expect (within (f0, 261.63, 0.5), "wheel at 0: the routing moves nothing");
            wheel (r, 127);
            expect (within (cents (measureHz (r, 0.3), f0), 1200.0, 2.0), "wheel at 127, AMT 1 on FREQ: +1 octave");
            wheel (r, 64);
            expect (within (cents (measureHz (r, 0.3), f0), 1200.0 * 64.0 / 127.0, 2.0), "wheel at 64: 64/127 of it");
            // A moving wheel: four CCs inside ONE block split the voice's render into five calls.
            // The pitch must only rise - every cycle at most as long as the one before (a ramp
            // per render call snapped back at each event).
            r.set (ID::stereoOn, 0.0f);   // the widener's delayed copy beats against a moving pitch
            wheel (r, 0);
            const auto sweep = renderLeftFrom (r, { { 0,   juce::MidiMessage::controllerEvent (1, 1, 20) },
                                                    { 128, juce::MidiMessage::controllerEvent (1, 1, 60) },
                                                    { 256, juce::MidiMessage::controllerEvent (1, 1, 100) },
                                                    { 384, juce::MidiMessage::controllerEvent (1, 1, 127) } }, 0.06);
            std::vector<double> crossing;
            for (size_t i = 1; i < sweep.size(); ++i)
                if (sweep[i - 1] < 0.0f && sweep[i] >= 0.0f)
                    crossing.push_back ((double) (i - 1) + (double) -sweep[i - 1] / ((double) sweep[i] - (double) sweep[i - 1]));
            bool monotonic = crossing.size() > 8;
            for (size_t i = 2; i < crossing.size(); ++i)
                if (crossing[i] - crossing[i - 1] > crossing[i - 1] - crossing[i - 2] + 0.5)
                    monotonic = false;
            const double lastPeriod = crossing.size() > 2 ? crossing.back() - crossing[crossing.size() - 2] : 0.0;            expect (monotonic && within (lastPeriod, kSampleRate / (2.0 * f0), 1.0),
                    "four CC 1 events in one block: the pitch rises without stepping back, and arrives");
        }
        {
            Rig r;   // Mod Wheel -> FILTER Cutoff, AMT 0.5: a saw behind a low lowpass opens
            sinePatch (r, {});
            setParam (*r.p, ID::oscWave (1), 1.0f);
            r.set (ID::filterOn, 1.0f); r.set (ID::filterType, 0.0f); r.set (ID::filterCutoff, 200.0f);
            route (r, ModDest::moduleIndexForLabel ("FILTER"), 0, 0.5f);
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 60, 0.8f) } });
            r.run (0.2);
            const double closed = measureRms (r, 0.3);
            wheel (r, 127);
            const double open = measureRms (r, 0.3);
            expect (closed > 0.0 && open > closed * 1.2, "wheel up: FILTER Cutoff opens (the saw gets louder)");
            wheel (r, 0);
            expect (within (measureRms (r, 0.3), closed, closed * 0.02), "wheel back down: the filter closes again");
        }
        {
            Rig r;   // a master-bus target: Mod Wheel -> COMPRESSOR GAIN, AMT 1 = +6 dB make-up
            sinePatch (r, {});
            r.set (ID::compOn, 1.0f); r.set (ID::compThreshold, 0.0f); r.set (ID::compMakeup, 0.0f);
            const auto mp = ModDest::fromLegacyTarget ((int) LFOTarget::CompMakeup);
            route (r, mp.module, mp.param, 1.0f);
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 60, 0.3f) } });
            r.run (0.3);
            const double quiet = measureRms (r, 0.3);
            wheel (r, 127);
            r.run (0.2);
            const double loud = measureRms (r, 0.3);
            expect (quiet > 0.0 && within (20.0 * std::log10 (loud / quiet), 6.0, 0.5), "wheel up on COMPRESSOR GAIN: +6 dB on the master bus");
        }
        std::cout << "Mod Wheel: RANDOM never rolls it as a source" << std::endl;
        {
            Rig r;
            bool rolled = false;
            for (int i = 0; i < 40 && ! rolled; ++i)
            {
                r.p->randomize();
                for (int n = 1; n <= ModMatrixConfig::kNumSlots; ++n)
                    if (juce::roundToInt (r.p->getAPVTS().getRawParameterValue (ID::modSlotSource (n))->load()) == (int) ModSource::ModWheel
                        && r.p->getAPVTS().getRawParameterValue (ID::modSlotModule (n))->load() > 0.5f)
                        rolled = true;
            }
            expect (! rolled, "40 rolls: no routed slot has Mod Wheel as its source");
            r.set (ID::bendRange, 7.0f);
            r.p->randomize();
            expect (juce::roundToInt (r.p->getAPVTS().getRawParameterValue (ID::bendRange)->load()) == 7, "RANDOM keeps the BEND range");
            for (const int focus : { 1, 2 })
            {
                r.set (ID::bendRange, 7.0f);
                setParam (*r.p, bp + ID::bendRange, 5.0f);
                r.set (ID::layerFocus, (float) focus);
                r.p->randomize();
                const bool kept = juce::roundToInt (r.p->getAPVTS().getRawParameterValue (ID::bendRange)->load()) == 7
                               && juce::roundToInt (r.p->getAPVTS().getRawParameterValue (bp + ID::bendRange)->load()) == 5;
                expect (kept, focus == 1 ? "RANDOM with B lit: A's range 7 and B's 5 both kept" : "RANDOM with A+B lit: A's range 7 and B's 5 both kept");
            }
        }
    }
}

namespace
{
    // Story 22.1: controller profiles — parse (shipped files, unknown id, broken JSON), matching and
    // fallback, hand pick, focus A / B / A+B and pinned entries, non-layered ids, reserved channels,
    // and the host path (a DAW: CCs move nothing).
    void controllerChecks()
    {
        std::cout << "Controller profiles" << std::endl;
        using CP = ControllerProfiles;
        Rig r;
        auto exists = [&] (const juce::String& id) { return r.p->getAPVTS().getParameter (id) != nullptr; };

        // The shipped files parse against the real parameter layout, every entry known.
        std::vector<CP::Profile> shipped;
        for (int i = 0; i < ControllerProfileFiles::namedResourceListSize; ++i)
        {
            int size = 0;
            const char* data = ControllerProfileFiles::getNamedResource (ControllerProfileFiles::namedResourceList[i], size);
            CP::Profile p;
            if (data != nullptr && CP::parseText (juce::String::fromUTF8 (data, size), "?", exists, p))
                shipped.push_back (p);
        }
        expect (shipped.size() == 3, "every factory profile parses (MiniLab 3, MPK Mini IV, Generic (GM))");
        for (const auto& p : shipped)
        {
            if (p.name == "MiniLab 3") expect (p.controls.size() == 34, "MiniLab 3: all 34 controls known (ARTURIA + DAW program, each with Shift, Shift + encoder and the encoder click; Stop, Play, Record, Tap)");
            if (p.name == CP::kGenericName) expect (p.controls.size() == 6, "Generic (GM): all 6 controls known");
        }

        CP::Profile test;
        const bool parsed = CP::parseText (R"({ "name": "Test", "match": "Test Box", "controls": [
              { "name": "ok",     "cc": 74, "channel": 0, "param": "filterCutoff", "takeover": "jump" },
              { "name": "nope",   "cc": 75, "channel": 0, "param": "nope" },
              { "name": "badcc",  "cc": 300, "param": "filterReso" },
              { "name": "nocc",   "param": "filterReso" },
              { "name": "hugecc", "cc": 1e300, "param": "filterReso" },
              { "name": "strch",  "cc": 77, "channel": "2", "param": "filterReso" },
              { "name": "resch",  "cc": 78, "channel": 15, "param": "filterReso" },
              { "name": "badpin", "cc": 76, "param": "filterReso", "layer": "C" },
              { "name": "pinB",   "cc": 20, "channel": 2, "param": "filterCutoff", "layer": "B", "takeover": "jump" },
              { "name": "pinA",   "cc": 21, "param": "filterCutoff", "layer": "a", "takeover": "jump" },
              { "name": "tempo",  "cc": 22, "param": "syncTempo", "takeover": "jump" },
              42 ] })", "fallback", exists, test);
        expect (parsed && test.name == "Test", "profile parses");
        expect (test.controls.size() == 4, "unknown id and malformed entries skipped, the rest kept");
        CP::Profile broken;
        expect (! CP::parseText ("{ \"name\": \"Broken\", \"controls\": [ ", "Broken", exists, broken), "broken JSON: not offered");
        expect (! CP::parseText ("{ \"name\": \"NoControls\" }", "NoControls", exists, broken), "no controls array: not offered");

        auto ids = [] (const std::vector<CP::Target>& t) { juce::StringArray a; for (const auto& x : t) a.add (x.paramId + (x.pinned ? "!" : "")); return a.joinIntoString (","); };
        expect (ids (CP::resolve (test, 1, 74, 0)) == "filterCutoff",  "focus A: CC74 -> filterCutoff");
        expect (ids (CP::resolve (test, 1, 74, 1)) == "bfilterCutoff", "focus B: CC74 -> bfilterCutoff");
        expect (ids (CP::resolve (test, 1, 74, 2)) == "filterCutoff",  "focus A+B: CC74 -> A (linked editing moves B)");
        expect (ids (CP::resolve (test, 2, 20, 0)) == "bfilterCutoff!", "pinned B moves B in focus A");
        expect (ids (CP::resolve (test, 1, 20, 0)).isEmpty(),            "a channel-bound entry ignores other channels");
        expect (ids (CP::resolve (test, 1, 21, 2)) == "filterCutoff!",  "pinned A in A+B: A only (no mirror)");
        expect (ids (CP::resolve (test, 1, 22, 1)) == "syncTempo",      "non-layered id set by its own id in focus B");
        expect (ids (CP::resolve (test, 1, 5, 0)).isEmpty(),             "unmapped CC: nothing");
        expect (ids (CP::resolve (test, 15, 74, 0)).isEmpty() && ids (CP::resolve (test, 12, 74, 0)).isEmpty(),
                "reserved channels 12..16 ignored");
        expect (ids (CP::resolve (test, 11, 74, 0)) == "filterCutoff",  "channel 11 still read");

        std::vector<CP::Profile> set = shipped;
        set.push_back (test);
        std::sort (set.begin(), set.end(), [] (const CP::Profile& a, const CP::Profile& b) { return a.name.compareNatural (b.name) < 0; });
        auto pickName = [&] (juce::StringArray in, juce::String hand) { const int i = CP::pick (set, in, hand); return i < 0 ? juce::String ("-") : set[(size_t) i].name; };
        expect (pickName ({ "Minilab3 MIDI" }, {}) == "MiniLab 3",               "port Minilab3 MIDI -> MiniLab 3");
        expect (pickName ({ "UM-ONE" }, {}) == CP::kGenericName,                "no match (UM-ONE) -> Generic (GM)");
        expect (pickName ({}, {}) == CP::kGenericName,                          "no input -> Generic (GM)");
        expect (pickName ({ "UM-ONE" }, "MiniLab 3") == "MiniLab 3",            "hand pick wins over matching");
        expect (pickName ({ "Minilab3 MIDI" }, "Gone") == "MiniLab 3",          "a vanished hand pick falls back to Auto");
        expect (pickName ({ "Minilab3 MIDI" }, "Auto") == "MiniLab 3",          "'Auto' is automatic");
        expect (pickName ({ "UM-ONE", "TESTBOX MIDI" }, {}) == "Test",         "match ignores case and spaces (Test Box -> TESTBOX MIDI)");
        std::vector<CP::Profile> none;
        expect (CP::pick (none, { "UM-ONE" }, {}) == -1,                        "no profiles: none active");

        // In a DAW (the Rig is the host path) a CC reaches no parameter.
        auto* cutoff = r.p->getAPVTS().getParameter (Parameters::ID::filterCutoff);
        auto* cutoffB = r.p->getAPVTS().getParameter (juce::String (Modules::kLayerBPrefix) + Parameters::ID::filterCutoff);
        const float before = cutoff->getValue();
        r.block ({ { 0, juce::MidiMessage::controllerEvent (1, 74, 127) } });
        expect (cutoff->getValue() == before && ! r.p->anyControllerCapturedForTest(), "hosted: CC74 captured nothing, moves nothing");

        // The CC path itself (capture -> dirty bits -> poll -> parameter), through the test seam.
        auto setup = [&] (float a01, float b01, int focus)
        {
            r.set (Parameters::ID::layerFocus, 0.0f);   // focus A while placing: no mirroring
            cutoff->setValueNotifyingHost (a01);
            cutoffB->setValueNotifyingHost (b01);
            r.set (Parameters::ID::layerFocus, (float) focus);
        };
        auto cc = [&] (int ch, int num, int val)
        {
            juce::MidiBuffer m;
            m.addEvent (juce::MidiMessage::controllerEvent (ch, num, val), 0);
            r.p->runControllersForTest ({ test }, m);
        };
        auto near = [] (float x, float y) { return std::abs (x - y) < 0.005f; };
        auto tight = [] (float x, float y) { return std::abs (x - y) < 0.0005f; };
        const float u = 1.0f / 127.0f;   // one CC unit of a control's travel
        // 22.8: these checks are about the path and the layer rules, so the test profile opts out
        // of soft takeover ("takeover": "jump") - the position is the value, as in 22.1.
        setup (0.6f, 0.2f, 2);
        {
            const float a0 = cutoff->getValue(), b0 = cutoffB->getValue();
            cc (1, 74, 127);
            expect (cutoff->getValue() == 1.0f, "A+B: CC74=127 sets A's cutoff to the top");
            expect (near (cutoffB->getValue(), b0 + (1.0f - a0)), "A+B: B follows by the same knob distance");
            expect (! r.p->anyControllerCapturedForTest(), "poll drains every dirty bit");
        }
        setup (0.6f, 0.2f, 2);
        {
            const float b0 = cutoffB->getValue();
            cc (1, 21, 127);
            expect (cutoff->getValue() == 1.0f && cutoffB->getValue() == b0, "A+B: pinned A moves A only");
        }
        setup (0.3f, 0.2f, 0);
        cc (11, 74, 127);
        expect (cutoff->getValue() == 1.0f, "channel 11 CC lands and applies");
        setup (0.3f, 0.2f, 0);
        cc (1, 74, 64);
        expect (near (cutoff->getValue(), 64.0f / 127.0f), "CC 64 -> 64/127 of the travel");
        setup (0.3f, 0.2f, 0);
        cc (15, 74, 127);
        expect (near (cutoff->getValue(), 0.3f), "reserved channel 15: not captured");
        r.set (Parameters::ID::layerFocus, 0.0f);

        //------------------------------------------------------------------------------------------
        // Story 22.5, step a: special targets, the value math, Shift, fine tempo, the faders on the
        // globals, and the selection behind its test hook (no editor pushes a frame list yet).
        std::cout << "Controller profiles: knobs follow the module (22.5, processor side)" << std::endl;

        expect (CP::stepIndex (0.0f, 6) == 0 && CP::stepIndex (1.0f, 6) == 5, "selector: 0 / 127 pick the first / last of 6");
        expect (CP::stepIndex (100.0f / 127.0f, 4) == 3, "combo with 4 items, knob at 100: item 3");
        expect (CP::stepIndex (0.5f, 2) == 1 && CP::stepIndex (0.49f, 2) == 0 && CP::stepIndex (0.5f, 0) == -1, "step index: halves, nothing to pick");
        expect (CP::bankCount (0) == 0 && CP::bankCount (7) == 1 && CP::bankCount (8) == 2 && CP::bankCount (10) == 2 && CP::bankCount (21) == 3,
                "bank count: seven controls per bank");
        expect (! CP::toggleOn (63) && CP::toggleOn (64), "toggle: on from CC 64");
        expect (CP::relativeDelta (65) == 1 && CP::relativeDelta (63) == -1 && CP::relativeDelta (66) == 2, "relative encoder: value - 64");
        expect (CP::relativeStep (65) == 1 && CP::relativeStep (66) == 1 && CP::relativeStep (61) == -1 && CP::relativeStep (64) == 0,
                "relative encoder: one step per message, whatever the acceleration");
        expect (CP::tempoAfterDetents (249.0, 3) == 250.0 && CP::tempoAfterDetents (41.0, -5) == 40.0 && CP::tempoAfterDetents (120.4, 1) == 121.0,
                "fine tempo: whole BPM, clamped 40..250");
        const juce::uint8 pcBody[] = { 0x00, 0x20, 0x6B, 0x7F, 0x42, 0x02, 0x00, 0x40, 0x62, 0x01 };
        const auto programChange = juce::MidiMessage::createSysExMessage (pcBody, (int) sizeof (pcBody));
        const juce::uint8 otherBody[] = { 0x00, 0x20, 0x6B, 0x7F, 0x42, 0x02, 0x00, 0x40, 0x63, 0x01 };
        const auto otherSysEx = juce::MidiMessage::createSysExMessage (otherBody, (int) sizeof (otherBody));
        expect (CP::isProgramChangeSysEx (programChange.getRawData(), programChange.getRawDataSize())
                && ! CP::isProgramChangeSysEx (otherSysEx.getRawData(), otherSysEx.getRawDataSize()),
                "the MiniLab's program-change SysEx is recognised, another one is not");
        {
            const juce::uint8 dawBody[]  = { 0x00, 0x20, 0x6B, 0x7F, 0x42, 0x02, 0x00, 0x40, 0x62, 0x02 };
            const juce::uint8 userBody[] = { 0x00, 0x20, 0x6B, 0x7F, 0x42, 0x02, 0x00, 0x40, 0x62, 0x03 };
            const auto daw  = juce::MidiMessage::createSysExMessage (dawBody, (int) sizeof (dawBody));
            const auto user = juce::MidiMessage::createSysExMessage (userBody, (int) sizeof (userBody));
            expect (CP::programReportMode (programChange.getRawData(), programChange.getRawDataSize()) == 0
                    && CP::programReportMode (daw.getRawData(), daw.getRawDataSize()) == 1
                    && CP::programReportMode (user.getRawData(), user.getRawDataSize()) == -1
                    && CP::programReportMode (otherSysEx.getRawData(), otherSysEx.getRawDataSize()) == -1,
                    "22.13: the program report names ARTURIA (0) / DAW (1); a User program or another SysEx is unknown");
        }

        CP::Profile mod;
        const bool modParsed = CP::parseText (R"({ "name": "Mod", "match": "Mod Box", "controls": [
              { "name": "k1",    "cc": 30, "param": "@module:1", "fallback": "filterCutoff", "takeover": "jump" },
              { "name": "k2",    "cc": 31, "param": "@module:2", "fallback": "nope", "takeover": "jump" },
              { "name": "k3",    "cc": 34, "param": "@module:3", "takeover": "jump" },
              { "name": "k5",    "cc": 35, "param": "@module:5", "takeover": "jump" },
              { "name": "k8",    "cc": 32, "param": "@module:8" },
              { "name": "k0",    "cc": 33, "param": "@module:0" },
              { "name": "what",  "cc": 36, "param": "@whatever" },
              { "name": "sel",   "cc": 40, "param": "@select" },
              { "name": "shift", "cc": 27, "param": "@shift" },
              { "name": "fine",  "cc": 29, "param": "@tempoFine" },
              { "name": "power", "cc": 42, "param": "@power" },
              { "name": "vol",   "cc": 41, "param": "masterVol", "takeover": "jump" } ] })", "fallback", exists, mod);
        expect (modParsed && mod.controls.size() == 9 && mod.controls[7].kind == CP::Kind::Power, "special targets parse without a parameter check; @module:8, @module:0, @whatever skipped");
        expect (mod.hasModuleTargets() && ! test.hasModuleTargets(), "a profile knows whether it has @module / @select entries");
        expect (mod.controls.size() == 9 && mod.controls[1].kind == CP::Kind::Module && mod.controls[1].moduleSlot == 2 && mod.controls[1].param.isEmpty(),
                "an unknown fallback drops only the fallback");
        {
            bool at = false;
            for (int n = 0; n < 128; ++n)
                for (const auto& t : CP::resolve (mod, 1, n, 0))
                    at = at || t.paramId.startsWithChar ('@') || t.paramId.isEmpty();
            expect (! at, "resolve never returns an @ target as a parameter id");
        }
        expect (ids (CP::resolve (mod, 1, 30, 0)) == "filterCutoff" && ids (CP::resolve (mod, 1, 30, 1)) == "bfilterCutoff",
                "nothing selected: @module:1 resolves to its fallback, by the focus");
        expect (ids (CP::resolve (mod, 1, 31, 0)).isEmpty() && ids (CP::resolve (mod, 1, 40, 0)).isEmpty()
                && ids (CP::resolve (mod, 1, 27, 0)).isEmpty() && ids (CP::resolve (mod, 1, 29, 0)).isEmpty()
                && ids (CP::resolve (mod, 1, 42, 0)).isEmpty(),
                "no fallback, @select, @shift, @tempoFine, @power: no fixed parameter");

        const CP::Profile* minilab = nullptr;
        const CP::Profile* generic = nullptr;
        for (const auto& p : shipped)
        {
            if (p.name == "MiniLab 3")      minilab = &p;
            if (p.name == CP::kGenericName) generic = &p;
        }
        expect (minilab != nullptr && generic != nullptr && minilab->hasModuleTargets() && ! generic->hasModuleTargets(),
                "MiniLab 3 has module targets, Generic (GM) has none");

        auto& apvts = r.p->getAPVTS();
        auto prm = [&] (const juce::String& id) { return apvts.getParameter (id); };
        auto raw = [&] (const juce::String& id) { auto* p = prm (id); return p != nullptr ? p->convertFrom0to1 (p->getValue()) : -999.0f; };
        using Ev = std::tuple<int, int, int>;   // channel, cc, value
        auto run = [&] (const CP::Profile& profile, std::initializer_list<Ev> events)
        {
            juce::MidiBuffer m;
            int pos = 0;
            for (const auto& [ch, num, val] : events)
                m.addEvent (juce::MidiMessage::controllerEvent (ch, num, val), pos++);
            r.p->runControllersForTest ({ profile }, m);
        };
        auto runMsg = [&] (const CP::Profile& profile, const juce::MidiMessage& msg)
        {
            juce::MidiBuffer m;
            m.addEvent (msg, 0);
            r.p->runControllersForTest ({ profile }, m);
        };
        auto sel = [&] { return r.p->getControllerSelection(); };
        // 22.8: nobody knows where the controls stand (as after a start) - the next message of each
        // only sets its reference.
        auto forget = [&] { r.p->controllerInputsChangedForTest(); };
        using Frame = SynthyProcessor::ControllerFrame;
        using MC = CP::ModuleControl;
        const juce::String bp (Modules::kLayerBPrefix);
        // FILTER as a frame with ten controls (two banks): knob, combo (4 items), toggle, knobs.
        auto filterFrame = [&] (bool layerB, int count = 10)
        {
            const juce::String pre = layerB ? bp : juce::String();
            Frame f { "filter", layerB, {
                { pre + "filterCutoff", CP::ControlKind::Knob, 0 }, { pre + "noiseType", CP::ControlKind::Combo, 4 },
                { pre + "filterOn", CP::ControlKind::Toggle, 0 },   { pre + "filterReso", CP::ControlKind::Knob, 0 },
                { pre + "attack", CP::ControlKind::Knob, 0 },       { pre + "decay", CP::ControlKind::Knob, 0 },
                { pre + "sustain", CP::ControlKind::Knob, 0 },      { pre + "release", CP::ControlKind::Knob, 0 },
                { pre + "lfo1Rate", CP::ControlKind::Knob, 0 },     { pre + "lfo1Depth", CP::ControlKind::Knob, 0 } } };
            f.controls.resize ((size_t) count);
            for (size_t i = 0; i < f.controls.size(); ++i)
                f.controls[i].bank = (int) i / CP::kBankSize;   // banks of seven, as the rack assigns them
            return f;
        };
        // Shift + knob 8 turned right by one bank step (the first message is only the reference).
        auto nextBank = [&]
        {
            run (mod, { Ev { 1, 27, 127 } });
            run (mod, { Ev { 1, 40, 60 } });
            run (mod, { Ev { 1, 40, 60 + CP::kBankStep } });
            run (mod, { Ev { 1, 27, 0 } });
        };
        auto one = [] (const char* entry, const char* id) { return Frame { entry, false, { MC { id, CP::ControlKind::Knob, 0 } } }; };
        auto sixFrames = [&]
        {
            return std::vector<Frame> { filterFrame (false), one ("amp", "attack"), one ("lfo1", "lfo1Rate"), Frame { "caption", false, {} },
                                        one ("chorus", "chorusMix"), one ("delay", "delayMix"), one ("reverb", "reverbMix") };
        };
        expect (prm ("noiseType") != nullptr && prm ("noiseType")->getNumSteps() == 4 && prm ("filterOn") != nullptr && prm ("release") != nullptr,
                "test parameters exist (noiseType has 4 items)");

        // Profile gating: no selection while the active profile has no @module / @select entry.
        run (test, {});
        r.p->setControllerFrames (sixFrames());
        expect (! r.p->controllerProfileSelectsModules() && ! r.p->selectControllerModule ("filter", false) && ! sel().valid,
                "profile without module targets: a click selects nothing");

        // Nothing selected: the fallback moves, by the focus (22.1 rules).
        run (mod, {});
        setup (0.3f, 0.2f, 0);
        run (mod, { Ev { 1, 30, 127 } });
        expect (! sel().valid && cutoff->getValue() == 1.0f && near (cutoffB->getValue(), 0.2f), "nothing selected, focus A: knob 1 moves its fallback filterCutoff");
        setup (0.3f, 0.2f, 1);
        run (mod, { Ev { 1, 30, 127 } });
        expect (near (cutoff->getValue(), 0.3f) && cutoffB->getValue() == 1.0f, "nothing selected, focus B: the fallback's b id");
        r.set (Parameters::ID::layerFocus, 0.0f);

        // 22.13: the display's view, one call per poll tick. No editor here: a turned parameter
        // reads through the fallback (its name and getCurrentValueAsText, a bar for a float).
        {
            juce::String l1, l2;
            auto view = [&] { r.p->displayViewForTest (l1, l2); };
            for (int i = 0; i <= SynthyProcessor::kDisplayTurnTicksForTest; ++i)
                view();   // earlier moves time out
            expect (l1 == "JASS" && l2 == "Knob 8: module", "display, nothing marked: JASS / Knob 8: module");
            forget();
            setup (0.3f, 0.2f, 0);
            run (mod, { Ev { 1, 30, 0 } });
            run (mod, { Ev { 1, 30, 127 } });
            view();
            const auto turn1 = cutoff->getName (CP::kDisplayLine1Max);
            const auto turn2 = CP::displayValueLine (cutoff->getCurrentValueAsText(), cutoff->getValue());
            const bool turned = l1 == turn1 && l2 == turn2 && l2.endsWith ("########");
            for (int i = 1; i < SynthyProcessor::kDisplayTurnTicksForTest; ++i)
                view();
            const bool held = l1 == turn1 && l2 == turn2;
            view();
            expect (turned && held && l1 == "JASS" && l2 == "Knob 8: module",
                    "display: a fallback knob shows its name + value + bar for 45 ticks, then the rest view");
            auto frames = sixFrames();
            frames[0].title = "FILTER A";
            r.p->setControllerFrames (frames);
            run (mod, { Ev { 1, 30, 0 } });
            view();
            const bool turnedAgain = l1 == turn1;
            r.p->selectControllerModule ("filter", false);
            view();
            expect (turnedAgain && l1 == "FILTER A" && l2 == "Bank 1/2",
                    "display: a module change during a turn shows the rest view at once (title, bank n/m)");
            r.p->clearControllerSelection();
            r.p->setControllerFrames (sixFrames());
        }

        // Knob 8 (22.8) is relative: one module per kBankStep of travel, from the selected module -
        // its position never names one. Six selectable frames (the one without controls is none).
        forget();
        run (mod, { Ev { 1, 40, 0 } });
        expect (! sel().valid, "knob 8, first message (at 0): only the reference - not the first module");
        run (mod, { Ev { 1, 40, CP::kBankStep } });
        expect (sel().valid && sel().entryId == "filter" && ! sel().frameLayerB && sel().bank == 0 && sel().bankCount == 2,
                "nothing selected, knob 8 a step right: the first module, bank 1 of 2");
        run (mod, { Ev { 1, 40, CP::kBankStep + 1 } });
        const bool lessThanAStep = sel().entryId == "filter";
        run (mod, { Ev { 1, 40, 2 * CP::kBankStep } });
        expect (lessThanAStep && sel().entryId == "amp", "FILTER selected: less than a step moves nothing, the full step right is the next module in reading order");
        run (mod, { Ev { 1, 40, 127 } });
        expect (sel().valid && sel().entryId == "reverb" && sel().bankCount == 1, "turned far right: clamped at the last of 6 selectable modules");
        for (int i = 0; i < 3; ++i)
            run (mod, { Ev { 1, 40, 127 } });
        expect (sel().entryId == "reverb", "knob 8 at its end, turned further (127 repeated): stays on the last module, no wrap");
        run (mod, { Ev { 1, 40, 127 - CP::kBankStep } });
        expect (sel().entryId == "delay", "a step left: the previous module");
        r.p->clearControllerSelection();
        run (mod, { Ev { 1, 40, 127 - 2 * CP::kBankStep } });
        expect (sel().valid && sel().entryId == "reverb", "nothing selected, knob 8 a step left: the last module");
        {
            const int rev = r.p->getControllerSelectionRevision();
            expect (r.p->selectControllerModule ("filter", false) && sel().entryId == "filter" && r.p->getControllerSelectionRevision() != rev,
                    "a click selects (profile with module targets)");
            run (mod, { Ev { 1, 40, 127 - 2 * CP::kBankStep + 1 } });
            const bool mouseKept = sel().entryId == "filter";
            run (mod, { Ev { 1, 40, 127 - CP::kBankStep } });
            expect (mouseKept && sel().entryId == "amp",
                    "after a mouse selection knob 8 goes on from that module (FILTER -> AMP), never to the module its position would name");
            // Nothing selected and a fast turn (more than two steps in one tick): exactly the
            // first module going right, the last going left - not the second.
            r.p->clearControllerSelection();
            forget();
            run (mod, { Ev { 1, 40, 40 } });
            run (mod, { Ev { 1, 40, 40 + 2 * CP::kBankStep + 6 } });
            const bool fastRight = sel().valid && sel().entryId == "filter";
            r.p->clearControllerSelection();
            run (mod, { Ev { 1, 40, 40 } });
            expect (fastRight && sel().valid && sel().entryId == "reverb", "nothing selected, knob 8 turned fast: the first module going right, the last going left");
            // Shift -> plain handover with a middle module selected: wherever Shift + knob 8 left
            // the knob (right or left of its last plain position), nothing steps by itself.
            r.p->selectControllerModule ("lfo1", false);
            run (mod, { Ev { 1, 27, 127 }, Ev { 1, 40, 110 }, Ev { 1, 27, 0 } });
            run (mod, { Ev { 1, 40, 110 } });
            const bool handoverRight = sel().entryId == "lfo1";
            run (mod, { Ev { 1, 27, 127 }, Ev { 1, 40, 5 }, Ev { 1, 27, 0 } });
            run (mod, { Ev { 1, 40, 5 } });
            const bool handoverLeft = sel().entryId == "lfo1";
            // Shift released inside the tick: the plain value counts from the Shift position.
            run (mod, { Ev { 1, 27, 127 }, Ev { 1, 40, 90 }, Ev { 1, 27, 0 }, Ev { 1, 40, 91 } });
            expect (handoverRight && handoverLeft && sel().entryId == "lfo1",
                    "LFO 1 selected, Shift + knob 8 far right / far left, then plain: the travel made under Shift is no module travel - in the same tick either");
            // The knob at its end has to go on: 14 modules, more than its travel reaches.
            {
                std::vector<Frame> many;
                for (int i = 0; i < 14; ++i)
                    many.push_back (Frame { "m" + juce::String (i), false, { MC { "attack", CP::ControlKind::Knob, 0 } } });
                r.p->setControllerFrames (many);
                const int ticks = CP::kBankStep / CP::kBankEndTravel;
                forget();
                run (mod, { Ev { 1, 40, 127 - 2 * CP::kBankStep } });
                r.p->selectControllerModule ("m3", false);
                run (mod, { Ev { 1, 40, 127 } });
                const bool twoRight = sel().entryId == "m5";
                for (int i = 0; i < ticks - 1; ++i)
                    run (mod, { Ev { 1, 40, 127 } });
                const bool notYetRight = sel().entryId == "m5";
                run (mod, { Ev { 1, 40, 127 } });
                const bool endRight = sel().entryId == "m6";
                forget();
                run (mod, { Ev { 1, 40, 2 * CP::kBankStep } });
                r.p->selectControllerModule ("m8", false);
                run (mod, { Ev { 1, 40, 0 } });
                const bool twoLeft = sel().entryId == "m6";
                for (int i = 0; i < ticks; ++i)
                    run (mod, { Ev { 1, 40, 0 } });
                expect (twoRight && notYetRight && endRight && twoLeft && sel().entryId == "m5",
                        "knob 8 at its end, turned further (127 / 0 repeated): a bank step of end travel is the next / previous module");
                r.p->setControllerFrames (sixFrames());
                forget();
            }
            r.p->selectControllerModule ("filter", false);
            // 22.23 (R13): an entry is marked wherever it is on screen - a press reported for its B
            // frame while only A's is shown still marks it (a B mark on an A frame is legal).
            expect (! r.p->selectControllerModule ("nowhere", false) && r.p->selectControllerModule ("filter", true) && sel().entryId == "filter",
                    "an entry that is not on screen cannot be selected; one shown on the other layer's frame can");
        }

        // Knobs 1..7 on the selected module: knob, combo, toggle; no fallback while selected.
        setup (0.3f, 0.2f, 0);
        run (mod, { Ev { 1, 30, 127 } });
        expect (cutoff->getValue() == 1.0f, "FILTER selected: knob 1 = 127 -> its 1st control at max");
        r.set ("noiseType", 0.0f);
        run (mod, { Ev { 1, 31, 100 } });
        expect (raw ("noiseType") == 3.0f, "2nd control, a combo with 4 items, knob at 100: item 3");
        run (mod, { Ev { 1, 31, 40 } });
        expect (raw ("noiseType") == 1.0f, "combo, knob at 40: item 1");
        run (mod, { Ev { 1, 34, 63 } });
        const bool toggleOff = raw ("filterOn") < 0.5f;
        run (mod, { Ev { 1, 34, 64 } });
        expect (toggleOff && raw ("filterOn") > 0.5f, "3rd control, a toggle: off at 63, on at 64");

        // Banks: Shift held + knob 8, relative — the knob's position never picks a bank.
        r.set ("release", 0.0f);
        r.set ("attack", 0.0f);
        const float release0 = prm ("release")->getValue(), attack0 = prm ("attack")->getValue();
        run (mod, { Ev { 1, 27, 127 } });
        expect (r.p->controllerShiftHeldForTest(), "Shift CC 127: held");
        run (mod, { Ev { 1, 40, 127 } });
        expect (sel().entryId == "filter" && sel().bank == 0 && sel().bankCount == 2,
                "Shift + knob 8, first message (knob at 127): only the reference - no jump to the last bank");
        run (mod, { Ev { 1, 40, 127 } });
        const int bankAfterOneRepeat = sel().bank;
        run (mod, { Ev { 1, 40, 127 } });
        run (mod, { Ev { 1, 40, 127 } });
        expect (bankAfterOneRepeat == 0 && sel().bank == 1, "knob at its end, turned further (127 repeated): keeps advancing, bank 2 after a step of travel");
        for (int i = 0; i < 6; ++i)
            run (mod, { Ev { 1, 40, 127 } });
        expect (sel().bank == 1, "clamped at the last bank, no wrap");
        run (mod, { Ev { 1, 40, 127 - CP::kBankStep } });
        expect (sel().bank == 0, "a step of travel left: the previous bank");
        run (mod, { Ev { 1, 40, 127 - 3 * CP::kBankStep } });
        expect (sel().bank == 0, "clamped at the first bank");
        run (mod, { Ev { 1, 40, 127 - 3 * CP::kBankStep + CP::kBankStep - 1 } });
        const int bankBeforeStep = sel().bank;
        run (mod, { Ev { 1, 40, 127 - 2 * CP::kBankStep } });
        expect (bankBeforeStep == 0 && sel().bank == 1 && sel().entryId == "filter", "less than a step: no move; the full step right: the next bank, the module stays");
        run (mod, { Ev { 1, 27, 0 } });
        expect (! r.p->controllerShiftHeldForTest(), "Shift CC 0: released");
        setup (0.3f, 0.2f, 0);
        run (mod, { Ev { 1, 30, 127 } });
        expect (prm ("release")->getValue() == 1.0f && release0 < 1.0f && near (cutoff->getValue(), 0.3f), "bank 2: knob 1 moves control 8");
        run (mod, { Ev { 1, 35, 127 } });
        expect (prm ("attack")->getValue() == attack0, "bank 2 has 3 controls: knob 5 moves nothing");
        expect (r.p->selectControllerModule ("filter", false) && sel().bank == 1, "touching the selected module again keeps its bank");
        // A short Shift press inside one tick: the knob-8 value sent under Shift is no module
        // jump — and, being the first under this Shift, no bank move either.
        run (mod, { Ev { 1, 27, 127 }, Ev { 1, 40, 0 }, Ev { 1, 27, 0 } });
        expect (sel().entryId == "filter" && sel().bank == 1 && ! r.p->controllerShiftHeldForTest(), "Shift press + knob 8 + release in one tick: no module jump, the bank stays");
        run (mod, { Ev { 1, 27, 127 }, Ev { 1, 40, 127 }, Ev { 1, 27, 0 } });
        expect (sel().entryId == "filter" && sel().bank == 1, "the same with knob 8 = 127: still FILTER (not the last module), still bank 2 (a new Shift press starts a new reference)");
        run (mod, { Ev { 1, 27, 127 }, Ev { 1, 40, 64 }, Ev { 1, 27, 0 } });
        run (mod, { Ev { 1, 40, 64 } });
        expect (sel().entryId == "filter" && sel().bank == 1, "knob 8 left where Shift + knob 8 put it: its first plain message does not step to another module");
        // In the DAW program the selector's CC comes after the knobs: it is applied first all the same.
        r.p->selectControllerModule ("amp", false);
        r.set ("attack", 0.0f);
        setup (0.3f, 0.2f, 0);
        run (mod, { Ev { 1, 30, 127 }, Ev { 1, 40, 64 - CP::kBankStep } });   // a step left of AMP: FILTER
        expect (sel().entryId == "filter" && sel().bank == 0 && cutoff->getValue() == 1.0f && prm ("attack")->getValue() == attack0,
                "selector and knob 1 in one tick: the module is picked first, the bank starts at 1");

        // A lost Shift release.
        run (mod, { Ev { 1, 27, 127 } });
        runMsg (mod, otherSysEx);
        const bool stillHeld = r.p->controllerShiftHeldForTest();
        runMsg (mod, programChange);
        expect (stillHeld && ! r.p->controllerShiftHeldForTest(), "program-change SysEx releases Shift, another SysEx does not");
        run (mod, { Ev { 1, 40, 127 - 2 * CP::kBankStep } });
        const bool onlyReference = sel().entryId == "filter";
        run (mod, { Ev { 1, 40, 127 } });
        expect (onlyReference && sel().entryId == "lfo1",
                "after the SysEx knob 8 selects modules again - its first message only the reference (22.8: the program's positions are unknown), then two steps right");
        run (mod, { Ev { 1, 27, 127 } });
        r.p->controllerInputsChangedForTest();
        expect (! r.p->controllerShiftHeldForTest(), "MIDI inputs changed: Shift released");
        run (mod, { Ev { 1, 27, 127 } });
        run (test, {});
        expect (! r.p->controllerShiftHeldForTest() && ! sel().valid, "profile without @shift / module targets picked: Shift released, selection dropped");
        {
            // A channel-bound Shift listens on its channel only.
            CP::Profile shiftCh;
            CP::parseText (R"({ "name": "ShiftCh", "controls": [ { "name": "shift", "cc": 27, "channel": 2, "param": "@shift" } ] })",
                           "fallback", exists, shiftCh);
            run (shiftCh, { Ev { 2, 27, 127 } });
            const bool heldOn2 = r.p->controllerShiftHeldForTest();
            run (shiftCh, { Ev { 2, 27, 0 } });
            run (shiftCh, { Ev { 1, 27, 127 } });
            expect (shiftCh.controls.size() == 1 && heldOn2 && ! r.p->controllerShiftHeldForTest(),
                    "@shift bound to channel 2: held by its CC on channel 2, not by the same CC on channel 1");
        }
        run (mod, {});
        r.p->clearControllerSelection();
        run (mod, { Ev { 1, 27, 127 }, Ev { 1, 40, 127 } });
        for (int i = 0; i < 3; ++i)
            run (mod, { Ev { 1, 40, 127 } });   // a bank step of travel at the knob's end
        expect (! sel().valid, "Shift + knob 8 with nothing selected: ignored");
        run (mod, { Ev { 1, 27, 0 } });

        // What the rack shows changes: the selection stays while the module is still on screen.
        r.p->selectControllerModule ("filter", false);
        nextBank();
        {
            auto frames = sixFrames();
            frames[0] = filterFrame (true);
            r.p->setControllerFrames (frames);
            expect (sel().valid && sel().entryId == "filter" && sel().frameLayerB && sel().bank == 1, "frame swap A -> B: FILTER stays selected, bank kept");
            r.set ((bp + "release").toRawUTF8(), 0.0f);
            r.set ("release", 0.0f);
            run (mod, { Ev { 1, 30, 127 } });
            expect (prm (bp + "release")->getValue() == 1.0f && prm ("release")->getValue() < 1.0f, "after the swap knob 1 moves the b id");
            frames[0] = filterFrame (true, 3);
            r.p->setControllerFrames (frames);
            expect (sel().valid && sel().bank == 0 && sel().bankCount == 1, "fewer controls: the bank is clamped");
            frames.erase (frames.begin());
            r.p->setControllerFrames (frames);
            expect (sel().valid && ! sel().active && sel().entryId == "filter",
                    "22.23: module no longer shown: the mark stays remembered, inactive");
            setup (0.3f, 0.2f, 0);
            run (mod, { Ev { 1, 30, 127 } });
            expect (cutoff->getValue() == 1.0f, "mark inactive: knob 1 is back on its fallback");
        }
        r.p->setControllerFrames (sixFrames());
        r.p->selectControllerModule ("filter", false);
        nextBank();
        const int bankBeforeReselect = sel().bank;
        r.p->selectControllerModule ("amp", false);
        r.p->selectControllerModule ("filter", false);
        expect (bankBeforeReselect == 1 && sel().bank == 0, "a new selection starts at bank 1");
        {
            const int rev = r.p->getControllerSelectionRevision();
            auto frames = sixFrames();
            frames[0] = filterFrame (false, 3);
            r.p->setControllerFrames (frames);
            expect (sel().valid && sel().bank == 0 && sel().bankCount == 1 && r.p->getControllerSelectionRevision() != rev,
                    "only the bank count changed: the selection revision bumps all the same");
            r.p->setControllerFrames (sixFrames());
        }
        // An A frame in A+B keeps linked editing.
        setup (0.6f, 0.2f, 2);
        {
            const float a0 = cutoff->getValue(), b0 = cutoffB->getValue();
            run (mod, { Ev { 1, 30, 127 } });
            expect (cutoff->getValue() == 1.0f && near (cutoffB->getValue(), b0 + (1.0f - a0)), "A frame selected in A+B: B follows by linked editing");
        }
        r.set (Parameters::ID::layerFocus, 0.0f);
        r.p->clearControllerSelection();
        expect (! sel().valid, "clearControllerSelection: nothing selected");

        //------------------------------------------------------------------------------------------
        // Story 22.8: soft takeover - a control never writes its position, it moves the value it
        // finds. Every row of the spec's matrix; "soft" has encoder knobs, a fader and the opt-out.
        std::cout << "Controller profiles: soft takeover (22.8)" << std::endl;
        CP::Profile soft;
        {
            using T = CP::Takeover;
            expect (CP::encoderDelta (-1, 101, 2) == 0 && CP::encoderDelta (101, 111, 2) == 10 && CP::encoderDelta (111, 90, 2) == -21,
                    "encoder: the first message is no travel, then the difference");
            expect (CP::encoderDelta (127, 127, 2) == 2 && CP::encoderDelta (0, 0, 2) == -2 && CP::encoderDelta (50, 50, 2) == 0,
                    "encoder: a repeated 127 / 0 is travel at the end, a repeated value elsewhere is none");
            expect (tight (CP::scaledValue (0.5f, 0.2f, 0.6f), 0.75f) && tight (CP::scaledValue (0.5f, 0.6f, 0.3f), 0.25f),
                    "scale: fader 0.2 -> 0.6 (half its way up) takes 0.5 to 0.75; 0.6 -> 0.3 (half its way down) halves it");
            expect (CP::scaledValue (0.5f, 0.2f, 1.0f) == 1.0f && CP::scaledValue (0.5f, 0.2f, 0.0f) == 0.0f && CP::scaledValue (0.5f, 0.4f, 0.4f) == 0.5f
                    && CP::scaledValue (0.3f, 1.0f, 1.0f) == 0.3f && CP::scaledValue (0.3f, 0.0f, 0.0f) == 0.3f,
                    "scale: fader top / bottom = exactly max / min; a fader that did not move moves nothing, at an end either");
            expect (tight (CP::takenOver (T::Encoder, 0.3f, 101, 111), 0.3f + 10.0f * u) && CP::takenOver (T::Encoder, 0.3f, -1, 101) == 0.3f
                    && CP::takenOver (T::Scale, 0.5f, -1, 25) == 0.5f && tight (CP::takenOver (T::Jump, 0.5f, -1, 100), 100.0f * u)
                    && CP::takenOver (T::Encoder, 0.99f, 0, 127) == 1.0f,
                    "takeover: the first message moves nothing (encoder, scale); jump is the position; clamped at the top");
            float travel = 0.0f;
            const int s1 = CP::takeSteps (travel, 11.0f, 12.0f), s2 = CP::takeSteps (travel, 1.0f, 12.0f), s3 = CP::takeSteps (travel, 11.0f, 12.0f);
            const int s4 = CP::takeSteps (travel, -11.0f, 12.0f), s5 = CP::takeSteps (travel, -25.0f, 12.0f);
            expect (s1 == 0 && s2 == 1 && s3 == 0 && s4 == 0 && s5 == -3, "stepped travel: whole steps only, the rest is kept, a turn back counts afresh");
            travel = 0.0f;
            const int q1 = CP::steppedIndex (T::Encoder, 0, 4, 10, 41, travel), q2 = CP::steppedIndex (T::Encoder, 0, 4, 41, 42, travel);
            expect (q1 == 0 && q2 == 1, "encoder on a combo with 4 items: a quarter of the travel (32 of 127) is one item");
            travel = 0.0f;
            const int w1 = CP::steppedIndex (T::Encoder, 0, 2, 60, 71, travel), w2 = CP::steppedIndex (T::Encoder, 0, 2, 71, 72, travel);
            const int w3 = CP::steppedIndex (T::Encoder, 1, 2, 72, 60, travel);
            expect (w1 == 0 && w2 == 1 && w3 == 0, "encoder on anything with two steps (a switch): a clear turn (a bank step) right is on, left is off");
            expect (CP::steppedIndex (T::Jump, 0, 2, -1, 63, travel) == 0 && CP::steppedIndex (T::Jump, 0, 2, -1, 64, travel) == 1, "jump on a switch: on from CC 64, as in 22.5");
            travel = 0.0f;
            expect (CP::steppedIndex (T::Scale, 1, 4, 50, 127, travel) == 3 && CP::steppedIndex (T::Scale, 2, 4, 50, 0, travel) == 0
                    && CP::steppedIndex (T::Scale, 2, 4, 127, 127, travel) == 2 && CP::steppedIndex (T::Encoder, 2, 4, -1, 90, travel) == 2
                    && CP::steppedIndex (T::Jump, 0, 4, -1, 100, travel) == 3 && CP::steppedIndex (T::Encoder, 0, 0, 1, 2, travel) == -1,
                    "stepped: fader top / bottom = last / first item, a repeated message and a first message move nothing, jump is the position, no items: nothing");
            travel = 0.0f;
            const int big1 = CP::steppedIndex (T::Encoder, 10, 300, 50, 51, travel), big2 = CP::steppedIndex (T::Encoder, 11, 300, 51, 49, travel);
            expect (big1 == 11 && big2 == 9, "more than 127 items: one CC unit is one item, never two");
            {
                // A control with ends at rest flickers by one unit: no move. The ends always count.
                int ref = -1, dir = 0;
                const int first = CP::scaleReference (ref, 50, dir), up = CP::scaleReference (ref, 60, dir);
                bool flickerIgnored = true;
                for (int i = 0; i < 20; ++i)
                    flickerIgnored = flickerIgnored && CP::scaleReference (ref, i % 2 == 0 ? 59 : 60, dir) == (i % 2 == 0 ? 59 : 60);
                const int onward = CP::scaleReference (ref, 61, dir), back = CP::scaleReference (ref, 59, dir);
                int endRef = 1, endDir = 1;
                const int bottom = CP::scaleReference (endRef, 0, endDir);
                expect (first == -1 && up == 50 && flickerIgnored && onward == 60 && back == 61 && ref == 59 && dir == -1 && bottom == 1 && endRef == 0,
                        "scale: one unit against the last direction is no move (the reference stays), a unit onward and a real move back are, the bottom always counts");
            }

            const bool softParsed = CP::parseText (R"({ "name": "Soft", "match": "Soft Box", "controls": [
                  { "name": "k1",   "cc": 30, "param": "@module:1", "fallback": "filterCutoff", "takeover": "encoder" },
                  { "name": "k2",   "cc": 31, "param": "@module:2", "takeover": "encoder" },
                  { "name": "k3",   "cc": 34, "param": "@module:3", "takeover": " Encoder " },
                  { "name": "sel",  "cc": 40, "param": "@select" },
                  { "name": "vol",  "cc": 41, "param": "masterVol" },
                  { "name": "f2",   "cc": 46, "param": "@module:2", "takeover": "scale" },
                  { "name": "odd",  "cc": 44, "param": "masterVol", "takeover": "pickup" },
                  { "name": "jump", "cc": 45, "param": "masterVol", "takeover": "jump" },
                  { "name": "pinA", "cc": 47, "param": "filterCutoff", "layer": "A" },
                  { "name": "type", "cc": 48, "param": "filterType", "takeover": "encoder" } ] })", "fallback", exists, soft);
            expect (softParsed && soft.controls.size() == 10 && soft.controls[0].takeover == T::Encoder && soft.controls[2].takeover == T::Encoder
                    && soft.controls[4].takeover == T::Scale && soft.controls[5].takeover == T::Scale && soft.controls[7].takeover == T::Jump,
                    "takeover parses: encoder (case and spaces ignored), scale, jump; a missing field is scale");
            expect (soft.controls.size() == 10 && soft.controls[6].takeover == T::Scale && soft.controls[6].param == "masterVol",
                    "an unknown takeover word keeps the entry, as scale");
            if (minilab != nullptr && generic != nullptr)
            {
                int encoders = 0, scaled = 0;
                bool rightKinds = true;
                for (const auto& c : minilab->controls)
                {
                    if (c.takeover == T::Encoder) { ++encoders; rightKinds = rightKinds && c.kind == CP::Kind::Module; }
                    if (c.kind == CP::Kind::Param)  { ++scaled;   rightKinds = rightKinds && c.takeover == T::Scale; }
                }
                bool genericScale = true;
                for (const auto& c : generic->controls)
                    genericScale = genericScale && c.takeover == T::Scale;
                expect (encoders == 14 && scaled == 8 && rightKinds && genericScale,
                        "MiniLab 3: the 14 entries of knobs 1..7 are encoders (knob 8, the selector, is relative by itself), the 8 fader entries scale; Generic (GM): all scale");
            }

            auto* vol = prm (Parameters::ID::masterVol);
            const float volBefore = vol->getValue();
            run (soft, {});
            r.set (Parameters::ID::layerFocus, 0.0f);
            r.p->setControllerFrames (sixFrames());
            r.p->selectControllerModule ("filter", false);

            // Encoder: first touch, turn, at its end, the mouse in between.
            forget();
            cutoff->setValueNotifyingHost (0.3f);
            const float c0 = cutoff->getValue();
            run (soft, { Ev { 1, 30, 101 } });
            expect (cutoff->getValue() == c0, "encoder, first touch (knob at 101, Cutoff at 0.30): Cutoff stays");
            run (soft, { Ev { 1, 30, 111 } });
            expect (tight (cutoff->getValue(), c0 + 10.0f * u), "encoder, 101 -> 111: Cutoff + 10/127");
            run (soft, { Ev { 1, 30, 127 } });
            const float atEnd = cutoff->getValue();
            run (soft, { Ev { 1, 30, 127 } });
            const float oneTick = cutoff->getValue();
            run (soft, { Ev { 1, 30, 127 } });
            expect (tight (atEnd, c0 + 26.0f * u) && tight (oneTick, atEnd + (float) CP::kEncoderEndTravel * u)
                    && tight (cutoff->getValue(), atEnd + 2.0f * (float) CP::kEncoderEndTravel * u),
                    "encoder at its end (127 repeated): the value keeps rising a little per tick");
            cutoff->setValueNotifyingHost (0.2f);
            const float m0 = cutoff->getValue();
            run (soft, { Ev { 1, 30, 120 } });
            expect (tight (cutoff->getValue(), m0 - 7.0f * u), "value changed by the mouse, then the knob turned: it goes on from the mouse's value");

            // Module change: the knob moves the new module's control from that control's own value.
            r.p->selectControllerModule ("amp", false);
            prm ("attack")->setValueNotifyingHost (0.4f);
            const float a0 = prm ("attack")->getValue(), c1 = cutoff->getValue();
            run (soft, { Ev { 1, 30, 125 } });
            expect (tight (prm ("attack")->getValue(), a0 + 5.0f * u) && cutoff->getValue() == c1,
                    "another module selected, knob 1 + 5: its 1st control rises by 5/127 from its own value, FILTER's stays");

            // Encoder on a combo and on a switch.
            r.p->selectControllerModule ("filter", false);
            r.set ("noiseType", 0.0f);
            forget();
            run (soft, { Ev { 1, 31, 10 } });
            run (soft, { Ev { 1, 31, 41 } });
            const bool notYet = raw ("noiseType") == 0.0f;
            run (soft, { Ev { 1, 31, 42 } });
            const bool nextItem = raw ("noiseType") == 1.0f;
            run (soft, { Ev { 1, 31, 10 } });
            expect (notYet && nextItem && raw ("noiseType") == 0.0f,
                    "encoder on a combo with 4 items: a quarter of the travel right is the next item, the same way back the previous one");
            r.set ("filterOn", 0.0f);
            run (soft, { Ev { 1, 34, 60 } });
            run (soft, { Ev { 1, 34, 60 + CP::kBankStep - 1 } });
            const bool stillOff = raw ("filterOn") < 0.5f;
            run (soft, { Ev { 1, 34, 60 + CP::kBankStep } });
            const bool nowOn = raw ("filterOn") > 0.5f;
            run (soft, { Ev { 1, 34, 90 } });
            const bool staysOn = raw ("filterOn") > 0.5f;
            run (soft, { Ev { 1, 34, 90 - CP::kBankStep } });
            expect (stillOff && nowOn && staysOn && raw ("filterOn") < 0.5f,
                    "encoder on a switch: a clear turn right is on (further right stays on), a clear turn left is off");

            // The travel belongs to its target: begun on one module's switch, it does not finish on
            // the next module's.
            {
                r.p->setControllerFrames ({ Frame { "x", false, { MC { "filterOn", CP::ControlKind::Toggle, 0 } } },
                                            Frame { "y", false, { MC { "bfilterOn", CP::ControlKind::Toggle, 0 } } } });
                r.set ("filterOn", 0.0f);
                r.set ("bfilterOn", 0.0f);
                r.p->selectControllerModule ("x", false);
                forget();
                run (soft, { Ev { 1, 30, 40 } });
                run (soft, { Ev { 1, 30, 40 + CP::kBankStep - 1 } });
                const bool xOff = raw ("filterOn") < 0.5f;
                r.p->selectControllerModule ("y", false);
                run (soft, { Ev { 1, 30, 40 + CP::kBankStep } });
                const bool yOff = raw ("bfilterOn") < 0.5f && raw ("filterOn") < 0.5f;
                run (soft, { Ev { 1, 30, 40 + 2 * CP::kBankStep } });
                expect (xOff && yOff && raw ("bfilterOn") > 0.5f,
                        "11 units on one module's switch, another module selected, 1 more unit: its switch does not flip - a full clear turn does");
                // The same switch, changed by the mouse in between: the travel starts afresh too.
                r.set ("bfilterOn", 0.0f);
                run (soft, { Ev { 1, 30, 40 + 3 * CP::kBankStep - 1 } });
                const bool elevenAgain = raw ("bfilterOn") < 0.5f;
                r.set ("bfilterOn", 1.0f);
                run (soft, { Ev { 1, 30, 40 + 3 * CP::kBankStep - 1 } });
                r.set ("bfilterOn", 0.0f);
                run (soft, { Ev { 1, 30, 40 + 3 * CP::kBankStep } });
                expect (elevenAgain && raw ("bfilterOn") < 0.5f, "a switch changed by the mouse in between: the travel made before does not count");
                r.set ("bfilterOn", 0.0f);
            }
            // A list whose parameter holds a value the list does not show: its first item must be
            // reachable (by any real move), but not by the control's first message.
            {
                MC list;
                list.paramId = "noiseType";
                list.kind = CP::ControlKind::List;
                list.listCount = [] { return 2; };
                list.listValues = [] { return juce::Array<int> { 2, 3 }; };
                r.p->setControllerFrames ({ Frame { "list", false, { list } } });
                r.p->selectControllerModule ("list", false);
                r.set ("noiseType", 0.0f);
                forget();
                run (soft, { Ev { 1, 30, 60 } });
                const bool listFirstTouch = raw ("noiseType") == 0.0f;
                run (soft, { Ev { 1, 30, 59 } });
                expect (listFirstTouch && raw ("noiseType") == 2.0f,
                        "list that does not hold the parameter's value: the first message moves nothing, a turn left picks the first item");
                r.set ("noiseType", 0.0f);
            }
            // A program change of the device (its SysEx): the positions are unknown again.
            {
                r.p->setControllerFrames (sixFrames());
                r.p->selectControllerModule ("filter", false);
                run (soft, { Ev { 1, 30, 50 } });
                cutoff->setValueNotifyingHost (0.3f);
                const float p0 = cutoff->getValue();
                runMsg (soft, programChange);
                run (soft, { Ev { 1, 30, 90 } });
                const bool forgotten = cutoff->getValue() == p0;
                run (soft, { Ev { 1, 30, 95 } });
                expect (forgotten && tight (cutoff->getValue(), p0 + 5.0f * u),
                        "program-change SysEx: a knob's next message only says where it stands in the new program, then it moves the value by its turn");
            }
            // A parameter that snaps: one CC unit per tick must add up, not be lost each time.
            {
                cutoff->setValueNotifyingHost (0.0f);
                forget();
                for (int v = 40; v <= 50; ++v)
                    run (soft, { Ev { 1, 30, v } });
                expect (near (cutoff->getValue(), 10.0f * u), "Cutoff at its range start, knob 1 turned by 10 single units: it has left the start by about 10/127");
            }
            // A fixed entry on a parameter with exactly two steps (a choice): a switch like any other.
            {
                r.set ("filterType", 0.0f);
                forget();
                run (soft, { Ev { 1, 48, 60 } });
                run (soft, { Ev { 1, 48, 60 + CP::kBankStep - 1 } });
                const bool typeStays = raw ("filterType") == 0.0f;
                run (soft, { Ev { 1, 48, 60 + CP::kBankStep } });
                expect (typeStays && raw ("filterType") == 1.0f, "fixed entry on a two-item choice: a clear turn right is its second item, as on a switch of a module");
                r.set ("filterType", 0.0f);
            }

            // A knob on a parameter with few steps (an integer, a choice) steps it - a CC unit at a
            // time would snap back on every message.
            r.p->setControllerFrames ({ Frame { "noise", false, { MC { "noiseType", CP::ControlKind::Knob, 0 } } } });
            r.p->selectControllerModule ("noise", false);
            r.set ("noiseType", 1.0f);
            forget();
            run (soft, { Ev { 1, 30, 60 } });
            run (soft, { Ev { 1, 30, 92 } });
            const bool stepped = raw ("noiseType") == 2.0f;
            run (soft, { Ev { 1, 30, 91 } });
            expect (stepped && raw ("noiseType") == 2.0f, "encoder on a knob whose parameter has 4 steps: a quarter of the travel is one step");

            // A control with ends ("scale") on a combo: it meets the list at its ends.
            r.p->setControllerFrames (sixFrames());
            r.p->selectControllerModule ("filter", false);
            r.set ("noiseType", 1.0f);
            forget();
            run (soft, { Ev { 1, 46, 40 } });
            const bool comboStays = raw ("noiseType") == 1.0f;
            run (soft, { Ev { 1, 46, 127 } });
            const bool comboTop = raw ("noiseType") == 3.0f;
            run (soft, { Ev { 1, 46, 0 } });
            expect (comboStays && comboTop && raw ("noiseType") == 0.0f, "scale on a combo: first touch nothing, top = last item, bottom = first item");

            // Fader (the default, "scale"): first touch, up, down, the ends, a repeated message.
            vol->setValueNotifyingHost (0.5f);
            forget();
            run (soft, { Ev { 1, 41, 27 } });
            const bool volStays = vol->getValue() == 0.5f;
            run (soft, { Ev { 1, 41, 77 } });
            expect (volStays && tight (vol->getValue(), 0.75f), "fader, first touch: MASTER VOL 0.50 stays; then half of its remaining way up: 0.50 -> 0.75");
            vol->setValueNotifyingHost (0.5f);
            forget();
            run (soft, { Ev { 1, 41, 80 } });
            run (soft, { Ev { 1, 41, 40 } });
            expect (tight (vol->getValue(), 0.25f), "fader down by half of its way: MASTER VOL halves");
            run (soft, { Ev { 1, 41, 127 } });
            const bool volTop = vol->getValue() == 1.0f;
            run (soft, { Ev { 1, 41, 0 } });
            expect (volTop && vol->getValue() == 0.0f, "fader to the top / bottom: MASTER VOL exactly max / min");
            vol->setValueNotifyingHost (0.5f);
            run (soft, { Ev { 1, 41, 0 } });
            const bool repeatStays = vol->getValue() == 0.5f;
            run (soft, { Ev { 1, 41, 13 } });
            expect (repeatStays && near (vol->getValue(), 0.5f + 0.5f * 13.0f * u),
                    "fader resting at the bottom, value moved by the mouse: a repeated message moves nothing, a move up goes on from the mouse's value");

            // A fader at rest flickers by one unit: the value must not creep towards the fader.
            vol->setValueNotifyingHost (0.5f);
            forget();
            run (soft, { Ev { 1, 41, 90 } });
            run (soft, { Ev { 1, 41, 100 } });
            const float rested = vol->getValue();
            bool flickerStays = rested > 0.5f;
            for (int i = 0; i < 20; ++i)
            {
                run (soft, { Ev { 1, 41, i % 2 == 0 ? 99 : 100 } });
                flickerStays = flickerStays && vol->getValue() == rested;
            }
            run (soft, { Ev { 1, 41, 97 } });
            expect (flickerStays && vol->getValue() < rested, "fader at rest, 20 flickers of one unit: the value stays where it was; a real move of 3 units down moves it");

            // An unknown word behaves as scale; the opt-out is absolute as in 22.1.
            vol->setValueNotifyingHost (0.5f);
            forget();
            run (soft, { Ev { 1, 44, 100 } });
            const bool oddStays = vol->getValue() == 0.5f;
            run (soft, { Ev { 1, 45, 100 } });
            expect (oddStays && near (vol->getValue(), 100.0f * u), "unknown takeover word: first touch moves nothing (scale); \"takeover\": \"jump\": the position at once");

            // Nothing selected: the fallback, by the focus; in A+B linked editing moves B alike.
            r.p->clearControllerSelection();
            setup (0.3f, 0.2f, 1);
            forget();
            const float fa = cutoff->getValue(), fb = cutoffB->getValue();
            run (soft, { Ev { 1, 30, 50 } });
            run (soft, { Ev { 1, 30, 60 } });
            expect (cutoff->getValue() == fa && tight (cutoffB->getValue(), fb + 10.0f * u), "nothing selected, focus B: the knob moves the fallback's b id from its own value");
            setup (0.6f, 0.2f, 2);
            const float la = cutoff->getValue(), lb = cutoffB->getValue();
            run (soft, { Ev { 1, 30, 70 } });
            expect (tight (cutoff->getValue(), la + 10.0f * u) && tight (cutoffB->getValue(), lb + 10.0f * u), "A+B: A moves by the knob's turn, linked editing moves B by the same");
            setup (0.6f, 0.2f, 2);
            forget();
            const float pa = cutoff->getValue(), pb = cutoffB->getValue();
            run (soft, { Ev { 1, 47, 40 } });
            const bool pinFirst = cutoff->getValue() == pa && cutoffB->getValue() == pb;
            run (soft, { Ev { 1, 47, 127 } });
            expect (pinFirst && cutoff->getValue() == 1.0f && cutoffB->getValue() == pb, "A+B, an entry pinned to A with the default takeover: A only, B is not carried along");
            r.set (Parameters::ID::layerFocus, 0.0f);
            vol->setValueNotifyingHost (volBefore);
            run (mod, {});
        }

        // Fine tempo: one message per detent, none lost inside a tick.
        r.set (Parameters::ID::syncTempo, 120.0f);
        run (mod, { Ev { 1, 29, 65 }, Ev { 1, 29, 65 }, Ev { 1, 29, 65 } });
        expect (raw (Parameters::ID::syncTempo) == 123.0f, "Shift + encoder, 3 detents in one tick: tempo +3 BPM");
        run (mod, { Ev { 1, 29, 63 } });
        expect (raw (Parameters::ID::syncTempo) == 122.0f, "one detent down: -1 BPM");
        r.set (Parameters::ID::syncTempo, 249.0f);
        run (mod, { Ev { 1, 29, 66 } });
        expect (raw (Parameters::ID::syncTempo) == 250.0f, "up at 249: clamped to 250");
        r.set (Parameters::ID::syncTempo, 41.0f);
        run (mod, { Ev { 1, 29, 60 } });
        expect (raw (Parameters::ID::syncTempo) == 40.0f, "down at 41: clamped to 40");
        // Detents turned under a profile that does not map them are not inherited later.
        run (test, { Ev { 1, 29, 70 } });
        run (mod, { Ev { 1, 29, 65 } });
        expect (raw (Parameters::ID::syncTempo) == 41.0f, "unmapped detents are drained, not kept for a later profile");

        // The shipped MiniLab 3 layout: faders on the globals in every focus, both programs; knobs
        // on their fallback while nothing is selected; knob 8 no longer moves GLIDE.
        if (minilab != nullptr)
        {
            // Every knob's fallback id: an unknown one would only drop the fallback, not the entry.
            const std::pair<int, const char*> knobFallbacks[] = {
                { 74, "filterCutoff" }, { 71, "filterReso" }, { 76, "lfo1Rate" }, { 77, "lfo1Depth" },
                { 93, "chorusMix" },    { 18, "delayMix" },   { 19, "reverbMix" },
                { 86, "filterCutoff" }, { 87, "filterReso" }, { 89, "lfo1Rate" }, { 90, "lfo1Depth" },
                { 110, "chorusMix" },   { 111, "delayMix" },  { 116, "reverbMix" } };
            bool fallbacksOk = true;
            for (const auto& [knobCc, id] : knobFallbacks)
                fallbacksOk = fallbacksOk && ids (CP::resolve (*minilab, 1, knobCc, 0)) == id;
            expect (fallbacksOk, "MiniLab 3: knobs 1..7 of both programs fall back to the 22.1 parameters");
            const char* globals[] = { Parameters::ID::masterVol, Parameters::ID::syncTempo, Parameters::ID::layerALevel, Parameters::ID::layerBLevel };
            const int arturia[] = { 82, 83, 85, 17 }, daw[] = { 14, 15, 30, 31 };
            bool fadersOk = true;
            for (int focus = 0; focus < 3; ++focus)
                for (const int* ccs : { arturia, daw })
                    for (int i = 0; i < 4; ++i)
                    {
                        r.set (Parameters::ID::layerFocus, 0.0f);
                        setParam (*r.p, globals[i], prm (globals[i])->getNormalisableRange().start);
                        r.set (Parameters::ID::layerFocus, (float) focus);
                        forget();
                        run (*minilab, { Ev { 1, ccs[i], 64 } });
                        const bool stays = prm (globals[i])->getValue() == 0.0f;   // first touch
                        run (*minilab, { Ev { 1, ccs[i], 127 } });
                        fadersOk = fadersOk && stays && prm (globals[i])->getValue() == 1.0f;
                    }
            expect (fadersOk, "MiniLab 3: faders 1..4 move MASTER VOL, TEMPO, A LVL, B LVL in focus A, B and A+B, both programs - nothing on first touch, the maximum at the top");
            setup (0.3f, 0.2f, 0);
            forget();
            const float k0 = cutoff->getValue();
            run (*minilab, { Ev { 1, 74, 100 } });
            const bool arturiaFirst = cutoff->getValue() == k0;
            run (*minilab, { Ev { 1, 74, 110 } });
            const bool arturiaKnob = arturiaFirst && tight (cutoff->getValue(), k0 + 10.0f * u);
            setup (0.3f, 0.2f, 0);
            run (*minilab, { Ev { 1, 86, 100 } });
            const bool dawFirst = cutoff->getValue() == k0;
            run (*minilab, { Ev { 1, 86, 110 } });
            expect (arturiaKnob && dawFirst && tight (cutoff->getValue(), k0 + 10.0f * u),
                    "MiniLab 3, nothing selected: knob 1 (CC 74 / 86) moves FILTER Cutoff from its value by the knob's turn, nothing on first touch");
            const float glide0 = prm ("glideTime")->getValue();
            r.p->setControllerFrames ({});
            run (*minilab, { Ev { 1, 16, 0 }, Ev { 1, 117, 0 } });
            run (*minilab, { Ev { 1, 16, 127 }, Ev { 1, 117, 127 } });
            expect (prm ("glideTime")->getValue() == glide0 && ! sel().valid, "MiniLab 3: knob 8 no longer moves GLIDE; with no frame list it selects nothing");
            r.set (Parameters::ID::syncTempo, 120.0f);
            run (*minilab, { Ev { 1, 27, 127 }, Ev { 1, 29, 65 }, Ev { 1, 27, 0 } });
            expect (raw (Parameters::ID::syncTempo) == 121.0f, "MiniLab 3, DAW program: Shift + encoder (CC 29) = +1 BPM");
            {
                bool power = false;
                for (const auto& c : minilab->controls)
                    power = power || (c.kind == CP::Kind::Power && c.cc == 118);
                bool powerArturia = false;
                for (const auto& c : minilab->controls)
                    powerArturia = powerArturia || (c.kind == CP::Kind::Power && c.cc == 115);
                expect (powerArturia, "MiniLab 3, ARTURIA program: the encoder click (CC 115, measured 2026-11-28) is @power");
                expect (power, "MiniLab 3, DAW program: the encoder click (CC 118) is @power");
            }
            // Measured at the device 2026-11-27: turned fast it sends 66 / 61 (accelerated) — still one BPM per message.
            run (*minilab, { Ev { 1, 27, 127 }, Ev { 1, 29, 66 }, Ev { 1, 29, 66 }, Ev { 1, 27, 0 } });
            expect (raw (Parameters::ID::syncTempo) == 123.0f, "MiniLab 3: two accelerated messages (66) = +2 BPM, not +4");
            run (*minilab, { Ev { 1, 27, 127 }, Ev { 1, 29, 61 }, Ev { 1, 27, 0 } });
            expect (raw (Parameters::ID::syncTempo) == 122.0f, "MiniLab 3: one accelerated message down (61) = -1 BPM");
            // ARTURIA program: Shift is CC 9, Shift + encoder CC 112 and sends 64 then 65 per click.
            run (*minilab, { Ev { 1, 9, 127 } });
            expect (r.p->controllerShiftHeldForTest(), "MiniLab 3, ARTURIA program: Shift (CC 9) is held");
            run (*minilab, { Ev { 1, 112, 64 }, Ev { 1, 112, 65 }, Ev { 1, 9, 0 } });
            expect (raw (Parameters::ID::syncTempo) == 123.0f && ! r.p->controllerShiftHeldForTest(),
                    "MiniLab 3, ARTURIA program: Shift + encoder (CC 112: 64, 65) = +1 BPM");
            // Shift pressed in one program and released in the other (Shift + Pad 3 switches): the
            // release arrives on the other program's CC and must still release the one Shift.
            run (*minilab, { Ev { 1, 9, 127 } });
            const bool heldAcross = r.p->controllerShiftHeldForTest();
            run (*minilab, { Ev { 1, 27, 0 } });
            expect (heldAcross && ! r.p->controllerShiftHeldForTest(), "Shift pressed as CC 9, released as CC 27: released");
            r.set (Parameters::ID::layerFocus, 0.0f);
        }

        //------------------------------------------------------------------------------------------
        // Story 22.6: transport and tap tempo from the pads.
        std::cout << "Controller profiles: transport and tap tempo (22.6)" << std::endl;
        {
            CP::Profile tp;
            const bool tpParsed = CP::parseText (R"({ "name": "T", "controls": [
                  { "name": "play", "cc": 107, "param": "@play" }, { "name": "stop", "cc": 106, "param": "@stop" },
                  { "name": "rec",  "cc": 108, "param": "@record" }, { "name": "tap", "cc": 109, "param": "@tap" } ] })", "T", exists, tp);
            CP::Target noTarget;
            bool noFixed = true;
            for (const auto& c : tp.controls) noFixed = noFixed && ! CP::fixedTarget (c, 0, noTarget);
            expect (tpParsed && tp.controls.size() == 4 && tp.controls[0].kind == CP::Kind::Play && tp.controls[1].kind == CP::Kind::Stop
                    && tp.controls[2].kind == CP::Kind::Record && tp.controls[3].kind == CP::Kind::Tap && noFixed,
                    "@play, @stop, @record, @tap parse as press targets, none is a parameter");
            bool stop = false, play = false, rec = false, tap = false, loop = false;
            for (const auto& c : minilab->controls)
            {
                stop = stop || (c.kind == CP::Kind::Stop   && c.cc == 106 && c.channel == 1);
                play = play || (c.kind == CP::Kind::Play   && c.cc == 107 && c.channel == 1);
                rec  = rec  || (c.kind == CP::Kind::Record && c.cc == 108 && c.channel == 1);
                tap  = tap  || (c.kind == CP::Kind::Tap    && c.cc == 109 && c.channel == 1);
                loop = loop || c.cc == 105;
            }
            expect (stop && play && rec && tap && ! loop, "MiniLab 3: Shift + Pad 5 / 6 / 7 / 8 = CC 106 stop, 107 play, 108 record, 109 tap; Loop (105) unmapped");

            // The tap math (pure).
            std::vector<double> taps;
            const double t1 = CP::tapTempo (taps, 1000.0);
            CP::tapTempo (taps, 1500.0);
            CP::tapTempo (taps, 2000.0);
            const double t4 = CP::tapTempo (taps, 2500.0);
            expect (t1 < 0.0 && t4 == 120.0, "tap: one tap sets nothing; four taps 500 ms apart = 120 BPM");
            expect (CP::tapTempo (taps, 2500.0 + 2100.0) < 0.0 && taps.size() == 1, "tap: after a pause over 2 s the next tap starts a new count, tempo unchanged");
            std::vector<double> fast { 0.0 };
            std::vector<double> slow { 0.0 };
            expect (CP::tapTempo (fast, 100.0) == 250.0 && CP::tapTempo (slow, 1900.0) == 40.0, "tap: clamped to 40..250 BPM");
            std::vector<double> many;
            double last = -1.0;
            for (int i = 0; i < 8; ++i) last = CP::tapTempo (many, i < 4 ? i * 1000.0 : 3000.0 + (i - 3) * 500.0);
            expect (many.size() == CP::kTapCount && last == 120.0, "tap: only the last taps count (60 BPM then 120 BPM -> 120)");

            // Play / Stop / Record through the CC path (the test seam; in a DAW capture is gated, below).
            auto& pa = r.p->getAPVTS();
            const juce::String seqOnA = Parameters::ID::seqOn, seqOnB = bp + Parameters::ID::seqOn;
            r.set (Parameters::ID::percOn, 1.0f);
            setParam (*r.p, seqOnA, 1.0f);
            setParam (*r.p, seqOnB, 1.0f);
            r.p->holdPerc (false);
            r.p->startSeqLatch (0, 48);
            const int stops0 = r.p->getTransportStops();
            run (*minilab, { Ev { 1, 106, 127 }, Ev { 1, 106, 0 } });
            expect (! r.p->isSeqLatched (0) && r.p->isPercHeld() && r.p->getTransportStops() == stops0 + 1,
                    "Stop (CC 106): STEP SEQ and PERC stop, the editor is told (ends a recording)");
            run (*minilab, { Ev { 1, 107, 0 } });
            expect (! r.p->isSeqLatched (0) && r.p->isPercHeld(), "a release (CC 107 = 0) does nothing");
            run (*minilab, { Ev { 1, 107, 127 }, Ev { 1, 107, 0 } });
            expect (r.p->getSeqLatchRoot (0) == 48 && ! r.p->isPercHeld(), "Play (CC 107): PERC runs, STEP SEQ A again on its root (48)");
            expect (! r.p->isSeqLatched (1), "Play: STEP SEQ B with no root to go back to stays silent until a key");
            r.p->startSeqLatch (0, 50);
            run (*minilab, { Ev { 1, 107, 127 }, Ev { 1, 107, 0 } });
            expect (r.p->getSeqLatchRoot (0) == 50 && ! r.p->isPercHeld(), "Play while running changes nothing");
            run (*minilab, { Ev { 1, 106, 127 } });
            setParam (*r.p, seqOnA, 0.0f);
            run (*minilab, { Ev { 1, 107, 127 } });
            expect (! r.p->isSeqLatched (0) && pa.getRawParameterValue (seqOnA)->load() < 0.5f && ! r.p->isPercHeld(),
                    "Play never switches a STEP SEQ on");
            const int rec0 = r.p->getTransportRecordRequests (0), recB0 = r.p->getTransportRecordRequests (1);
            run (*minilab, { Ev { 1, 108, 127 }, Ev { 1, 108, 0 } });
            expect (r.p->getTransportRecordRequests (0) == rec0 + 1 && r.p->getTransportRecordRequests (1) == recB0,
                    "Record (CC 108): one request for the editor's write cursor, on the follower's mark layer (A)");

            // Where Play goes back to: a preset's root, none after a preset without one, the root a
            // switch-off left; and a press sent under Shift (the MiniLab sends them that way).
            auto& hooks = PresetIO::hooks (pa);
            setParam (*r.p, seqOnA, 1.0f);
            hooks.applySeqLatchRoot (0, 57);
            run (*minilab, { Ev { 1, 106, 127 } });
            run (*minilab, { Ev { 1, 107, 127 } });
            expect (r.p->getSeqLatchRoot (0) == 57, "a preset's root (57), Stop, Play: back on 57");
            hooks.applySeqLatchRoot (0, -1);
            run (*minilab, { Ev { 1, 107, 127 } });
            expect (! r.p->isSeqLatched (0), "a preset without a root, Play: the lane stays silent");
            r.p->startSeqLatch (0, 55);
            r.block();
            setParam (*r.p, seqOnA, 0.0f);
            r.block();
            setParam (*r.p, seqOnA, 1.0f);
            const bool offForgot = ! r.p->isSeqLatched (0);
            run (*minilab, { Ev { 1, 107, 127 } });
            expect (offForgot && r.p->getSeqLatchRoot (0) == 55, "switched off while latched on 55, on again, Play: back on 55");
            run (*minilab, { Ev { 1, 27, 127 }, Ev { 1, 106, 127 }, Ev { 1, 106, 0 }, Ev { 1, 27, 0 } });
            expect (! r.p->isSeqLatched (0) && r.p->isPercHeld(), "Stop sent while Shift is held: stops");
            run (*minilab, { Ev { 1, 27, 127 }, Ev { 1, 107, 127 }, Ev { 1, 107, 0 }, Ev { 1, 27, 0 } });
            expect (r.p->getSeqLatchRoot (0) == 55 && ! r.p->isPercHeld(), "Play sent while Shift is held: plays");

            // Tap through the capture: four presses 500 ms apart in one buffer (the stamp is the
            // block's time plus the message's offset).
            const float tempoBefore = raw (Parameters::ID::syncTempo);
            r.set (Parameters::ID::syncTempo, 100.0f);
            {
                juce::MidiBuffer m;
                for (int i = 0; i < 4; ++i)
                {
                    m.addEvent (juce::MidiMessage::controllerEvent (1, 109, 127), i * 24000);
                    m.addEvent (juce::MidiMessage::controllerEvent (1, 109, 0), i * 24000 + 100);
                }
                r.p->runControllersForTest ({ *minilab }, m);
            }
            expect (raw (Parameters::ID::syncTempo) == 120.0f, "Tap (CC 109): four taps 500 ms apart set MASTER TEMPO to 120");

            // Hosted (the Rig is the DAW path): the transport CCs are not even captured.
            r.p->holdPerc (false);
            r.block ({ { 0, juce::MidiMessage::controllerEvent (1, 106, 127) } });
            expect (! r.p->isPercHeld() && ! r.p->anyControllerCapturedForTest(), "hosted: CC 106 stops nothing");
            setParam (*r.p, seqOnB, 0.0f);
            setParam (*r.p, seqOnA, 0.0f);
            r.set (Parameters::ID::percOn, 0.0f);
            r.set (Parameters::ID::syncTempo, tempoBefore);   // later checks start where they did before 22.6
            hooks.applySeqLatchRoot (0, -1);                   // no latch and nothing to go back to
            hooks.applySeqLatchRoot (1, -1);
            r.p->holdPerc (false);
        }

        //------------------------------------------------------------------------------------------
        // Story 22.5, step b: what the knobs reach in a module is derived from its descriptor
        // (rack::countableControls) — the same function the rack's frames hand to the editor.
        std::cout << "Controller profiles: countable controls of a module (22.5, step b)" << std::endl;
        {
            using CC = rack::CountableControl;
            auto layerB = [&] (ModuleSpec m)   // the editor's LS: a patch module's spec with layer B's ids
            {
                for (auto& p : m.params) p.id = bp + p.id;
                if (m.enableParamId.isNotEmpty()) m.enableParamId = bp + m.enableParamId;
                for (auto& id : m.bodyOrder) if (id.isNotEmpty() && ! id.startsWith ("step:")) id = bp + id;
                return m;
            };
            auto allExist = [&] (const juce::StringArray& list) { bool ok = ! list.isEmpty(); for (const auto& id : list) ok = ok && exists (id); return ok; };

            // Without bodyOrder: the params in registration order, the enable bool is the header's.
            // (FILTER served here until it got a bodyOrder in 21.1; DISTORTION has none.)
            const auto distDesc = makeModuleDescriptor (Modules::distortion());
            const auto distIds = rack::countableParamIds (distDesc);
            expect (distIds.joinIntoString (",") == "distortionType,distortionDrive,distortionMix" && allExist (distIds),
                    "DISTORTION (no bodyOrder): TYPE, DRIVE, MIX in registration order, the enable switch not counted");
            const auto filterDesc = makeModuleDescriptor (Modules::filter());
            const auto filterIds = rack::countableParamIds (filterDesc);
            expect (filterIds.joinIntoString (",") == "filterType,filterSlope,filterCutoff,filterReso,filterDrive,filterTrack" && allExist (filterIds),
                    "FILTER (bodyOrder, 21.1): TYPE, SLOPE, CUTOFF, RESO, DRIVE, TRACK in display order, the enable switch not counted");
            const auto filterControls = rack::countableControls (filterDesc);
            expect (filterControls.size() == 6 && filterControls[0].kind == CC::Kind::Combo && filterControls[0].items == 2
                    && filterControls[1].kind == CC::Kind::Combo && filterControls[1].items == 2
                    && filterControls[2].kind == CC::Kind::Knob,
                    "FILTER: a combo carries its item count, a knob is a knob");

            // With bodyOrder: display order, pattern cells ("step:n") and spacers skipped.
            const auto seqDesc = makeModuleDescriptor (Modules::stepSeq());
            const auto seqIds = rack::countableParamIds (seqDesc);
            expect (seqIds.joinIntoString (",") == "seqSync,seqRate,seqLength,seqGate,seqAccent" && allExist (seqIds),
                    "STEP SEQ (bodyOrder): the five globals in display order, pattern cells and spacers skipped");
            expect (rack::countableControls (seqDesc)[0].kind == CC::Kind::Combo
                    && rack::countableControls (seqDesc)[0].items == prm ("seqSync")->getNumSteps(),
                    "STEP SEQ: SYNC's item count is the parameter's");

            // Layer B: the frame's own ids.
            const auto filterB = rack::countableParamIds (makeModuleDescriptor (layerB (Modules::filter())));
            const auto seqB = rack::countableParamIds (makeModuleDescriptor (layerB (Modules::stepSeq())));
            expect (filterB.joinIntoString (",") == "bfilterType,bfilterSlope,bfilterCutoff,bfilterReso,bfilterDrive,bfilterTrack" && allExist (filterB)
                    && seqB.joinIntoString (",") == "bseqSync,bseqRate,bseqLength,bseqGate,bseqAccent" && allExist (seqB),
                    "layer B descriptors: the b ids, with and without bodyOrder");

            // A SYNTHETIC descriptor with every kind of element the editor adds after building
            // (indexIsValue / itemValues / noController combos, corner switches, alt rows, actions,
            // captions, displays, toggles, paged step knobs). The editor-built descriptors themselves
            // (SAMPLER, WAVETABLE, PERC, MOD MATRIX) are not covered by the selftest.
            rack::ModuleDescriptor d;
            {
                rack::Combo plain { "filterType", "TYPE", juce::StringArray { "a", "b" } };
                rack::Combo byIndex { "noiseType", "SET", juce::StringArray { "x", "y", "z" } };
                byIndex.indexIsValue = true;
                rack::Combo byValues { "noiseType", "KIT", juce::StringArray { "x", "y" } };
                byValues.itemValues = [] { return juce::Array<int> { 3, 5 }; };
                rack::Combo empty { "noiseType", "NONE", juce::StringArray {} };
                rack::Combo loader { "noiseType", "SET", juce::StringArray { "s1", "s2" } };
                loader.indexIsValue = true;
                loader.noController = true;
                rack::Combo dynamic { "noiseType", "DYN", std::function<juce::StringArray()> ([] { return juce::StringArray { "1", "2", "3", "4" }; }) };
                rack::Knob cell { "filterCutoff", "CUT" };
                cell.toggleParamId = "filterOn";
                cell.accentParamId = "filterOn";
                cell.altParamId = "filterReso";
                rack::Knob pattern { {}, "1" };
                pattern.patternStep = 0;
                rack::Knob paged { "seqPitch3", "3" };
                d.paging.pageCount = 4;
                d.paging.stepsPerPage = 48;
                d.paging.pagedPrefixes = { "seqPitch" };
                d.body = { rack::Caption { "x" }, plain, rack::Action { "GO", {}, {} }, byIndex, byValues, empty, cell, pattern, paged,
                           rack::Toggle { "filterOn", "ON" }, rack::Display { nullptr, 2 }, dynamic, rack::Knob { {}, "nothing" }, loader };
            }
            const auto mixed = rack::countableControls (d);
            expect (rack::countableParamIds (d).joinIntoString (",") == "filterType,noiseType,noiseType,filterCutoff,filterOn,noiseType",
                    "counted: combo, two list combos, knob (its main id only), toggle, provider combo; skipped: caption, action, noController combo, combo without items, pattern cell, paged step, display");
            expect (mixed.size() == 6 && mixed[4].kind == CC::Kind::Toggle && mixed[5].kind == CC::Kind::Combo && mixed[5].items == 4,
                    "a toggle is a toggle; a provider combo is asked for its items");
            expect (mixed.size() == 6 && mixed[1].kind == CC::Kind::List && mixed[1].listCount && mixed[1].listCount() == 3 && ! mixed[1].listValues
                    && mixed[2].kind == CC::Kind::List && mixed[2].listValues && mixed[2].listValues()[1] == 5,
                    "an indexIsValue / itemValues combo is a list control: it carries its item count and its value list");
            expect (mixed.size() == 6 && mixed[0].bodyIndex == 1 && mixed[1].bodyIndex == 3 && mixed[2].bodyIndex == 4 && mixed[3].bodyIndex == 6
                    && mixed[4].bodyIndex == 9 && mixed[5].bodyIndex == 11,
                    "each countable control names its body element (the frame puts the knob number on that cell)");
            expect (mixed.size() == 6 && mixed[0].bank == 0 && mixed[5].bank == 0, "no groups, six controls: one bank");
            expect (rack::countableParamIds (makeModuleDescriptor (Modules::filter())) == filterIds
                    && rack::countableParamIds (rack::ModuleDescriptor {}).isEmpty(),
                    "pure: the same descriptor gives the same list; an empty body has no countable control");

            // End to end with real descriptors, as the editor pushes them: FILTER (A) selected.
            auto frameOf = [] (const char* entry, bool isB, const rack::ModuleDescriptor& desc)
            {
                Frame f { entry, isB, {} };
                for (const auto& c : rack::countableControls (desc))
                    f.controls.push_back (CP::moduleControlFrom (c));
                return f;
            };
            run (mod, {});
            r.set (Parameters::ID::layerFocus, 0.0f);
            r.p->setControllerFrames ({ frameOf ("filter", false, filterDesc), frameOf ("stepseq", false, seqDesc) });
            expect (r.p->selectControllerModule ("filter", false) && sel().bankCount == 1, "FILTER's real frame: selectable, one bank");
            r.set ("filterType", 0.0f);
            cutoff->setValueNotifyingHost (0.3f);
            const float cutoffBefore = cutoff->getValue();
            run (mod, { Ev { 1, 30, 127 } });
            expect (raw ("filterType") == 1.0f && cutoff->getValue() == cutoffBefore && cutoffBefore < 1.0f,
                    "FILTER selected, knob 1 = 127: its 1st control (TYPE) at its last item, not the fallback");
            run (mod, { Ev { 1, 30, 0 } });
            expect (raw ("filterType") == 0.0f, "knob 1 = 0: TYPE back on its first item");
            r.p->setControllerFrames ({ frameOf ("filter", true, makeModuleDescriptor (layerB (Modules::filter()))), frameOf ("stepseq", false, seqDesc) });
            r.set ("bfilterType", 0.0f);
            run (mod, { Ev { 1, 30, 127 } });
            expect (sel().valid && sel().frameLayerB && raw ("bfilterType") == 1.0f && raw ("filterType") == 0.0f,
                    "the rack now shows B's FILTER frame: still selected, knob 1 moves the b id");
            r.p->setControllerFrames ({ frameOf ("stepseq", false, seqDesc) });
            expect (sel().valid && ! sel().active, "FILTER no longer shown: the mark stays, inactive (22.23)");
            r.set ("filterType", 0.0f);
            r.set ("bfilterType", 0.0f);

            // Slot banks and list combos: a descriptor of equal groups (the MOD MATRIX's slots) has
            // one bank per group; a list combo is stepped through its own value list.
            {
                rack::Combo modList { "noiseType", "MOD", juce::StringArray { "d", "b", "c", "a" } };
                modList.indexIsValue = true;
                modList.itemValues = [] { return juce::Array<int> { 3, 1, 2, 0 }; };
                int paramItems = 2;
                rack::Combo paramList { "filterType", "PARAM", std::function<juce::StringArray()> ([&paramItems]
                                        { juce::StringArray a; for (int i = 0; i < paramItems; ++i) a.add (juce::String (i)); return a; }) };
                paramList.indexIsValue = true;
                rack::ModuleDescriptor slots;
                slots.slotActivity.groupSize = 5;
                slots.body = { rack::Knob { "filterReso", "SRC" }, modList, paramList, rack::Knob { "attack", "QUANT" }, rack::Knob { "filterCutoff", "AMT" },
                               rack::Knob { "filterReso", "SRC" }, modList, paramList, rack::Knob { "attack", "QUANT" }, rack::Knob { "filterTrack", "AMT" } };
                const auto sc = rack::countableControls (slots);
                bool banksOk = sc.size() == 10;
                for (size_t i = 0; banksOk && i < sc.size(); ++i)
                    banksOk = sc[i].bank == (int) i / 5;
                expect (banksOk, "a descriptor of two groups of five: two banks, one per group (not sevens cutting through a slot)");
                rack::ModuleDescriptor wide;
                wide.slotActivity.groupSize = 9;
                for (int i = 0; i < 9; ++i) wide.body.push_back (rack::Knob { "filterCutoff", "K" });
                const auto wc = rack::countableControls (wide);
                expect (wc.size() == 9 && wc[6].bank == 0 && wc[7].bank == 1 && wc[8].bank == 1, "a group of more than seven is split into chunks of seven");
                const auto grainControls = rack::countableControls (makeModuleDescriptor (Modules::grain()));
                bool sevens = grainControls.size() > 7;
                for (size_t i = 0; i < grainControls.size(); ++i)
                    sevens = sevens && grainControls[i].bank == (int) i / 7;
                expect (sevens, "a module without groups (GRAIN's spec, more than seven controls): banks of seven");

                r.p->setControllerFrames ({ frameOf ("modmatrix", false, slots) });
                expect (r.p->selectControllerModule ("modmatrix", false) && sel().bank == 0 && sel().bankCount == 2, "slot banks: bank count = number of groups");
                r.set ("noiseType", 1.0f);
                run (mod, { Ev { 1, 31, 0 } });
                const float modFirst = raw ("noiseType");
                run (mod, { Ev { 1, 31, 127 } });
                expect (modFirst == 3.0f && raw ("noiseType") == 0.0f, "list combo with itemValues: the first / last item as shown, the parameter gets the item's own value (3 / 0)");
                forget();
                run (soft, { Ev { 1, 31, 100 } });
                const bool listStays = raw ("noiseType") == 0.0f;
                run (soft, { Ev { 1, 31, 68 } });
                expect (listStays && raw ("noiseType") == 2.0f,
                        "22.8, encoder on a list combo (4 items, on the last): a quarter of the travel left is the item shown before it, with its own value (2)");
                run (mod, {});
                r.set ("filterType", 0.0f);
                run (mod, { Ev { 1, 34, 127 } });
                const float paramLast = raw ("filterType");
                paramItems = 0;
                run (mod, { Ev { 1, 34, 0 } });
                expect (paramLast == 1.0f && raw ("filterType") == 1.0f, "list combo without itemValues: the index is the value; an empty list (asked when the value arrives) moves nothing");
                paramItems = 2;
                cutoff->setValueNotifyingHost (0.3f);
                prm ("filterTrack")->setValueNotifyingHost (0.0f);
                run (mod, { Ev { 1, 35, 127 } });
                const bool bank1Knob5 = cutoff->getValue() == 1.0f && prm ("filterTrack")->getValue() == 0.0f;
                nextBank();
                cutoff->setValueNotifyingHost (0.3f);
                run (mod, { Ev { 1, 35, 127 } });
                expect (bank1Knob5 && sel().bank == 1 && prm ("filterTrack")->getValue() == 1.0f && near (cutoff->getValue(), 0.3f),
                        "slot banks: knob 5 is AMT of slot 1, after one bank step AMT of slot 2 - the numbering restarts at 1 in every bank");
                r.set ("filterType", 0.0f);
                prm ("filterTrack")->setValueNotifyingHost (0.0f);
            }

            // "@power": a press on the button switches the selected module on or off.
            {
                auto on = [&] (const char* id) { return raw (id) > 0.5f; };
                auto filterA = frameOf ("filter", false, filterDesc);
                filterA.enableParam = filterDesc.enableParam;
                r.p->setControllerFrames ({ filterA, frameOf ("stepseq", false, seqDesc) });
                r.p->selectControllerModule ("filter", false);
                r.set ("filterOn", 0.0f);
                r.set ("bfilterOn", 0.0f);
                run (mod, { Ev { 1, 42, 127 } });
                const bool onAfterPress = on ("filterOn");
                run (mod, { Ev { 1, 42, 0 } });
                const bool onAfterRelease = on ("filterOn");
                run (mod, { Ev { 1, 42, 127 } });
                expect (filterDesc.enableParam == "filterOn" && onAfterPress && onAfterRelease && ! on ("filterOn"),
                        "@power: selected module off -> press -> on (the release changes nothing) -> press -> off");
                run (mod, { Ev { 1, 42, 127 }, Ev { 1, 42, 0 } });
                expect (on ("filterOn"), "@power: press and release inside one tick still toggle once");
                run (mod, { Ev { 1, 42, 127 }, Ev { 1, 42, 0 }, Ev { 1, 42, 127 }, Ev { 1, 42, 0 } });
                expect (on ("filterOn"), "@power: two presses inside one tick leave it as it was");
                r.p->clearControllerSelection();
                run (mod, { Ev { 1, 42, 127 } });
                expect (on ("filterOn"), "@power with nothing selected: nothing");
                r.p->selectControllerModule ("stepseq", false);   // pushed without an enable id
                run (mod, { Ev { 1, 42, 127 } });
                expect (on ("filterOn") && ! on ("seqOn"), "@power on a frame without an enable id: nothing");
                auto filterBFrame = frameOf ("filter", true, makeModuleDescriptor (layerB (Modules::filter())));
                filterBFrame.enableParam = "bfilterOn";
                r.p->setControllerFrames ({ filterBFrame });
                r.p->selectControllerModule ("filter", true);
                run (mod, { Ev { 1, 42, 127 } });
                expect (on ("bfilterOn") && on ("filterOn"), "@power on a B frame: the b id is switched, A's stays");
                r.set ("filterOn", 0.0f);
                r.set ("bfilterOn", 0.0f);
            }

            // An inactive (dimmed) control keeps its slot but is not moved.
            {
                bool cutoffActive = false;
                Frame f { "filter", false, { MC { "filterCutoff", CP::ControlKind::Knob, 0, [&cutoffActive] { return cutoffActive; } },
                                             MC { "filterReso", CP::ControlKind::Knob, 0 } } };
                r.p->setControllerFrames ({ f });
                r.p->selectControllerModule ("filter", false);
                cutoff->setValueNotifyingHost (0.3f);
                prm ("filterReso")->setValueNotifyingHost (0.0f);
                const float c0 = cutoff->getValue();
                run (mod, { Ev { 1, 30, 127 }, Ev { 1, 31, 127 } });
                expect (cutoff->getValue() == c0 && prm ("filterReso")->getValue() == 1.0f,
                        "inactive control: knob 1 moves nothing (not its fallback either), knob 2 still moves the 2nd control");
                cutoffActive = true;
                run (mod, { Ev { 1, 30, 127 } });
                expect (cutoff->getValue() == 1.0f, "active again: knob 1 moves it without a new push");
                rack::ModuleDescriptor gated;
                rack::Knob gk { "filterCutoff", "CUT" };
                gk.activeWhen = [] { return false; };
                gated.body = { gk, rack::Knob { "filterReso", "RESO" } };
                const auto gc = rack::countableControls (gated);
                expect (gc.size() == 2 && gc[0].active && ! gc[0].active() && ! gc[1].active
                        && CP::moduleControlFrom (gc[0]).active && ! CP::moduleControlFrom (gc[1]).active,
                        "a descriptor's activeWhen travels with the countable control into the pushed control");
            }

            // Story 22.9: LEN in eights under an encoder (Shift: in ones); SET / BANK / KIT are lists
            // like any other, and a controller pick runs the combo's mouse-pick hook.
            {
                const double q = 8.0;
                auto cs = [q] (double v, int steps, bool fine = false) { return CP::coarseStepped (v, steps, q, 1.0, 1.0, 768.0, fine); };
                expect (cs (1, 1) == 8.0 && cs (8, 3) == 32.0 && cs (13, -1) == 8.0 && cs (13, 1, true) == 14.0
                        && cs (768, 1) == 768.0 && cs (8, -1) == 1.0 && cs (16, -2) == 1.0 && cs (13, 1) == 16.0 && cs (12.9999, 1) == 16.0,
                        "coarse snap (pure): 1 -> 8, 8 +3 -> 32, 13 -1 -> 8, Shift 13 +1 -> 14, 768 stays, 8 -1 -> 1, a value off the grid is put on it first");

                // The countable control carries the knob's coarse step and the combo's pick hook.
                int hookValue = -1, hookCalls = 0;
                rack::Knob len { "seqLength", "LEN" };
                len.coarseStep = 8;
                rack::Combo setList { "noiseType", "SET", juce::StringArray { "a", "b", "c", "d" } };
                setList.indexIsValue = true;
                setList.onUserSelect = [&hookValue, &hookCalls] (int v) { hookValue = v; ++hookCalls; };
                rack::ModuleDescriptor coarseDesc;
                coarseDesc.body = { setList, len, rack::Knob { "filterCutoff", "CUT" } };
                const auto coarseCc = rack::countableControls (coarseDesc);
                expect (coarseCc.size() == 3 && coarseCc[0].kind == CC::Kind::List && coarseCc[0].onPick && coarseCc[1].coarseStep == 8 && coarseCc[2].coarseStep == 0
                        && CP::moduleControlFrom (coarseCc[1]).coarseStep == 8 && CP::moduleControlFrom (coarseCc[0]).onPick,
                        "a knob's coarseStep and a list combo's onUserSelect travel into the pushed control");

                CP::Profile coarse;
                const bool coarseParsed = CP::parseText (R"({ "name": "Coarse", "controls": [
                      { "name": "k1", "cc": 30, "param": "@module:1", "takeover": "encoder" },
                      { "name": "k2", "cc": 31, "param": "@module:2", "takeover": "encoder" },
                      { "name": "k3", "cc": 34, "param": "@module:3", "takeover": "encoder" },
                      { "name": "sel", "cc": 40, "param": "@select" },
                      { "name": "shift", "cc": 27, "param": "@shift" } ] })", "fallback", exists, coarse);
                run (coarse, {});
                r.set (Parameters::ID::layerFocus, 0.0f);
                r.p->setControllerFrames ({ frameOf ("coarse", false, coarseDesc) });
                r.p->selectControllerModule ("coarse", false);
                auto len01 = [&] { return raw ("seqLength"); };
                const float lenBefore = len01();

                // LEN: knob 2.
                forget();
                r.set ("seqLength", 1.0f);
                run (coarse, { Ev { 1, 31, 60 } });
                const bool lenFirst = len01() == 1.0f;
                run (coarse, { Ev { 1, 31, 60 + CP::kCoarseUnits - 1 } });
                const bool lenNotYet = len01() == 1.0f;
                run (coarse, { Ev { 1, 31, 60 + CP::kCoarseUnits } });
                const float lenUp = len01();
                run (coarse, { Ev { 1, 31, 60 + CP::kCoarseUnits + 3 } });
                const bool lenPartial = len01() == 8.0f;
                run (coarse, { Ev { 1, 31, 60 + 4 * CP::kCoarseUnits } });
                const float lenOn = len01();
                r.set ("seqLength", 13.0f);
                run (coarse, { Ev { 1, 31, 60 + 3 * CP::kCoarseUnits } });
                const float lenDown = len01();
                r.set ("seqLength", 768.0f);
                run (coarse, { Ev { 1, 31, 60 + 4 * CP::kCoarseUnits } });
                const float lenEnd = len01();
                expect (coarseParsed && lenFirst && lenNotYet && lenUp == 8.0f && lenPartial && lenOn == 32.0f && lenDown == 8.0f && lenEnd == 768.0f,
                        "LEN under an encoder, one step per kCoarseUnits: first touch nothing, 1 + 3 units stays, + 4 -> 8, + 3 more stays, 12 units from 8 -> 32, 13 - 4 -> 8, 768 + 4 stays");
                r.set ("seqLength", 13.0f);
                run (coarse, { Ev { 1, 27, 127 } });
                run (coarse, { Ev { 1, 31, 60 + 5 * CP::kCoarseUnits } });
                const float lenFine = len01();
                run (coarse, { Ev { 1, 31, 60 + 3 * CP::kCoarseUnits } });
                const float lenFineBack = len01();
                run (coarse, { Ev { 1, 27, 0 } });
                run (coarse, { Ev { 1, 31, 60 + 4 * CP::kCoarseUnits } });
                expect (lenFine == 14.0f && lenFineBack == 12.0f && len01() == 16.0f,
                        "Shift + LEN knob: one interval per kCoarseUnits (13 -> 14 -> 12); released: the next eight again (16)");

                // Another knob under Shift: as before 22.9 (an encoder's plain turn).
                cutoff->setValueNotifyingHost (0.3f);
                const float c0 = cutoff->getValue();
                run (coarse, { Ev { 1, 27, 127 } });
                run (coarse, { Ev { 1, 34, 50 } });
                run (coarse, { Ev { 1, 34, 60 } });
                run (coarse, { Ev { 1, 27, 0 } });
                expect (tight (cutoff->getValue(), c0 + 10.0f * u), "Shift + another knob (Cutoff): moves as without Shift, + 10/127");

                // The list (SET's shape) under knob 1: the write is immediate, the hook runs once the
                // knob rests (a sweep through SET must not fire the mapped-set switches on the way).
                auto rest = [&] (int ticks) { for (int i = 0; i < ticks; ++i) run (coarse, {}); };
                r.set ("noiseType", 0.0f);
                hookValue = -1;
                hookCalls = 0;
                run (coarse, { Ev { 1, 30, 40 } });
                const bool listFirst = raw ("noiseType") == 0.0f && hookCalls == 0;
                run (coarse, { Ev { 1, 30, 40 + 32 } });
                const bool sweptOver = raw ("noiseType") == 1.0f && hookCalls == 0;
                run (coarse, { Ev { 1, 30, 40 + 64 } });
                const bool sweptOn = raw ("noiseType") == 2.0f && hookCalls == 0;
                rest (3);
                const bool notYet = hookCalls == 0;
                rest (12);
                expect (listFirst && sweptOver && sweptOn && notYet && hookCalls == 1 && hookValue == 2,
                        "a list combo with onUserSelect: each item is written at once, the hook runs once, after the knob rests, with the final value");
                run (coarse, { Ev { 1, 30, 40 + 65 } });
                rest (15);
                expect (hookCalls == 1, "no new item: no hook call");
                // Back to where the sweep started: nothing to do for the hook.
                run (coarse, { Ev { 1, 30, 72 } });
                const bool sweptBack = raw ("noiseType") == 1.0f;
                run (coarse, { Ev { 1, 30, 105 } });
                rest (15);
                expect (sweptBack && hookCalls == 1 && raw ("noiseType") == 2.0f, "a sweep that ends on the item it started from: no hook call");
                // "jump": every message writes the item, even an unchanged one - the hook still not.
                {
                    CP::Profile jumpy;
                    CP::parseText (R"({ "name": "Jumpy", "controls": [ { "name": "k1", "cc": 30, "param": "@module:1", "takeover": "jump" } ] })",
                                   "fallback", exists, jumpy);
                    run (jumpy, {});
                    r.p->selectControllerModule ("coarse", false);
                    for (int i = 0; i < 4; ++i)
                        run (jumpy, { Ev { 1, 30, 80 } });   // item 2 of 4, where it stands
                    for (int i = 0; i < 15; ++i)
                        run (jumpy, {});
                    expect (raw ("noiseType") == 2.0f && hookCalls == 1, "jump on the item it stands on, repeated: no hook call");
                    run (coarse, {});
                    r.p->selectControllerModule ("coarse", false);
                }
                r.set ("noiseType", 0.0f);
                r.set ("seqLength", lenBefore);
                cutoff->setValueNotifyingHost (0.3f);
            }
            r.p->setControllerFrames ({});
        }

        // Hosted (the Rig's processBlock is the DAW path): nothing is captured, Shift included.
        r.block ({ { 0, juce::MidiMessage::controllerEvent (1, 27, 127) }, { 1, juce::MidiMessage::controllerEvent (1, 29, 65) } });
        expect (! r.p->anyControllerCapturedForTest() && ! r.p->controllerShiftHeldForTest(), "hosted: Shift and encoder are not captured");
    }

    // Story 16.4: PERC with eight lanes. The sequencer fires every lane, the per-lane parameters
    // exist with the GM defaults, a four-lane preset leaves lanes 5-8 at their defaults and empty,
    // an eight-lane pattern survives a save / load and a DAW state, and the selected-lane knob
    // writes only the selected lane's parameter (and changing the lane moves no value).
    // Code review 2026-12-14 (16.5): a SYNC change under running drums re-anchors them on the
    // figure like a (re)start, so the drums' step 0 lands on the figure's step 0 again.
    void percSyncChecks()
    {
        using namespace Parameters;
        std::cout << "PERC SYNC change under a running figure" << std::endl;
        Rig r; r.p->standaloneClockForTest();   // the drums and the figure negotiate their start (no host lock)
        auto& st = r.p->getPatterns().steps[0];
        for (int i = 0; i < 16; ++i) { st.setOn (i, true); st.setPitch (i, 0); }
        r.set (ID::seqLength, 16.0f); r.set (ID::seqSync, (float) SyncDivision::kSixteenth);   // one bar
        r.set (ID::seqOn, 1.0f);
        r.p->startSeqLatch (0, 60);
        r.run (0.3);
        r.set (ID::percLength, 16.0f); r.set (ID::percSync, (float) SyncDivision::kSixteenth);
        r.set (ID::percOn, 1.0f);
        r.set (ID::percKit, 1.0f);   // a kit: with '(no kit)' the clock stands (12.8 - this check ran on the store's first set before)
        // Over `seconds`: the figure's downbeats, and how many of them the drums share.
        auto downbeats = [&r] (double seconds, int& count, int& together)
        {
            count = together = 0;
            int prev = r.p->getSeqStep (0);
            for (int i = 0; i < (int) (seconds * kSampleRate / kBlock); ++i)
            {
                r.block();
                const int s = r.p->getSeqStep (0);
                if (s == 0 && prev != 0) { ++count; if (r.p->getPercStep() == 0) ++together; }
                prev = s;
            }
        };
        int n1 = 0, t1 = 0, n2 = 0, t2 = 0, n3 = 0, t3 = 0;
        downbeats (4.7, n1, t1);   // ends mid-bar (a bar is 2 s at 120 BPM)
        r.set (ID::percLength, 12.0f); r.set (ID::percSync, (float) SyncDivision::kEighthTriplet);   // still one bar
        downbeats (5.3, n2, t2);   // ends mid-bar again
        r.set (ID::percLength, 16.0f); r.set (ID::percSync, (float) SyncDivision::kSixteenth);     // and back
        downbeats (6.0, n3, t3);
        expect (n1 >= 2 && t1 == n1, "PERC started under a figure: its step 0 on the figure's step 0");
        expect (n2 >= 2 && t2 == n2, "PERC SYNC 1/16 -> 1/8T (12 steps) mid-bar: the drums' step 0 back on the figure's");
        expect (n3 >= 2 && t3 == n3, "PERC SYNC 1/8T -> 1/16 mid-bar: the same the other way");
        {
            // Coming back in (2026-12-26): Play / a function pad (resumeSeqLatch) does not wait for the
            // downbeat - the figure enters within one step, on the step the drums are on. A key
            // (startSeqLatch) still starts the figure on its first step, on the drums' downbeat.
            using SS = StepSequencer;
            const auto a = SS::resumeEntryFor (5 * 6000 + 100, 6000, 16, 4800);
            const auto b = SS::resumeEntryFor (5 * 6000 + 5000, 6000, 16, 4800);
            const auto c = SS::resumeEntryFor (5 * 6000 + 100, 6000, 4, 4800);
            const auto d = SS::resumeEntryFor (15 * 6000 + 5000, 6000, 16, 4800);
            expect (a.step == 5 && a.delay == 0 && a.late == 100 && b.step == 6 && b.delay == 1000 && b.late == 0
                    && c.step == 1 && d.step == 0 && d.delay == 1000,
                    "re-entry: within the grace the running step sounds at once, later the next step on its boundary; a shorter figure wraps");
            auto toPercStep = [&r] (int step) { for (int i = 0; i < 4000 && r.p->getPercStep() != step; ++i) r.block(); };
            auto entry = [&r] (int& waited, int& first, bool& together)
            {
                waited = 0; first = -1; together = true;
                for (int i = 0; i < (int) (2.5 * kSampleRate   /* more than a bar: the wait for a downbeat fits */ / kBlock); ++i)
                {
                    r.block();
                    const int s = r.p->getSeqStep (0);
                    if (s < 0) { if (first < 0) ++waited; continue; }
                    if (first < 0) first = s;
                    together = together && s == r.p->getPercStep();
                }
            };
            const int stepBlocks = (int) (0.125 * kSampleRate / kBlock) + 2;   // one 16th at 120 BPM
            int w1 = 0, f1 = -1, w2 = 0, f2 = -1; bool tg1 = false, tg2 = false;
            r.p->stopSeqLatch (0); r.run (0.05); toPercStep (5);
            r.p->resumeSeqLatch (0, 60);
            entry (w1, f1, tg1);
            expect (f1 > 0 && w1 <= stepBlocks && tg1,
                    (juce::String ("a figure brought back mid-bar enters within one step") + (w1 <= stepBlocks ? "" : " (FAILED)")
                     + ", on the step the drums are on" + (f1 > 0 && tg1 ? "" : " (FAILED)")).toRawUTF8());
            r.p->stopSeqLatch (0); r.run (0.05); toPercStep (5);
            r.p->startSeqLatch (0, 60);
            entry (w2, f2, tg2);
            expect (f2 == 0 && w2 > stepBlocks && tg2, "a figure started as by a key still waits for the drums' downbeat and enters on its first step");
            // A stop takes the flag with it: the next start by a key is not a re-entry.
            r.p->stopSeqLatch (0); r.p->resumeSeqLatch (0, 60); r.p->stopSeqLatch (0); r.run (0.05); toPercStep (5);
            r.p->startSeqLatch (0, 60);
            entry (w2, f2, tg2);
            expect (f2 == 0 && tg2, "a re-entry that was stopped before it sounded leaves nothing behind");
        }
        r.set (ID::percOn, 0.0f); r.set (ID::seqOn, 0.0f);
    }

    void percChecks()
    {
        using namespace Parameters;
        std::cout << "PERC with eight lanes (16.4)" << std::endl;
        auto rawOf = [] (SynthyProcessor& p, const juce::String& id) { return p.getAPVTS().getRawParameterValue (id)->load(); };

        // A synthetic kit: one zone per key 35..50, a short constant signal.
        std::vector<SampleZone> zs;
        for (int k = 35; k <= 50; ++k)
        {
            SampleZone z;
            z.data[0].assign (4800, 0.5f);
            z.rootKey = k; z.loKey = k; z.hiKey = k;
            zs.push_back (std::move (z));
        }
        const SampleSet kit ("SelftestKit", std::move (zs), true);
        {
            PercSequencer probe;
            expect (PercSequencer::kLanes == 8 && probe.note[4] == 39 && probe.note[5] == 37 && probe.note[6] == 45 && probe.note[7] == 49,
                    "eight lanes; lanes 5-8 default to clap, side stick, low tom, crash");
        }
        {
            // The clock while there is no kit: it stands without one, and runs on in silence while
            // one is being fetched - so what entered on it is on the beat when the kit lands.
            auto seq = std::make_unique<PercSequencer>();
            seq->prepare (kSampleRate);
            seq->enabled = true; seq->length = 16; seq->stepSeconds = 0.1;
            const int interval = (int) (kSampleRate * 0.1);
            juce::AudioBuffer<float> buf (2, 512);
            buf.clear();
            seq->processBlock (buf, 512);
            expect (seq->samplesToPatternStart() == 0 && seq->playingStep() < 0, "PERC without a kit: the clock stands");
            const bool noDownbeatYet = seq->samplesSincePatternStart() < 0;
            seq->kitPending = true;
            seq->processBlock (buf, 512);
            expect (seq->samplesToPatternStart() == 16 * interval - 512 && seq->playingStep() == 0,
                    "PERC while its kit is fetched: the clock runs (the pattern start is one bar less 512 samples away)");
            expect (noDownbeatYet && seq->samplesSincePatternStart() == 512,
                    "PERC: samples since the pattern start - none before the clock ran, 512 after one block");
            seq->kitPending = false;
            seq->setSource (&kit);
            for (int done = 512; done < interval + 512; done += 512)
                seq->processBlock (buf, 512);
            expect (seq->playingStep() == 1,
                    "PERC when the kit lands: the pattern goes on from where the silent clock is");
        }
        {
            // The grace of the quantised entry (2026-12-26): a figure asked for just after the drums'
            // downbeat enters at once, its first step shortened by what it came late.
            using SS = StepSequencer;
            const int grace = (int) (kSampleRate * SS::kEntryGraceSeconds);
            expect (SS::lateEntryFor (40000, 1000, grace, 4800) == 1000      // a little late: enter now
                    && SS::lateEntryFor (0, 0, grace, 4800) < 0              // on the downbeat: nothing to catch up
                    && SS::lateEntryFor (40000, grace + 1, grace, 100000) < 0   // beyond the grace: wait
                    && SS::lateEntryFor (40000, 1000, grace, 900) < 0        // later than the figure's own step: wait
                    && SS::lateEntryFor (40000, -1, grace, 4800) < 0,        // the drums have not played yet: wait
                    "quantised entry: late within the grace enters now, on the downbeat / beyond the grace / past a step / before the drums ran waits");
            auto fig = std::make_unique<SS>();
            fig->prepare (kSampleRate);
            fig->enabled = true; fig->length = 4; fig->stepSeconds = 0.1; fig->gate = 0.5;
            for (int i = 0; i < 4; ++i) { fig->on[(size_t) i] = true; fig->pitch[(size_t) i] = i; }
            fig->setRoot (60);
            const int interval = fig->stepIntervalSamples();
            fig->setStartDelay (0);
            fig->setLateEntry (1000);
            std::vector<int> ons, offs;
            int at = 0;
            for (int b = 0; b < 3 * interval / 480; ++b, at += 480)
            {
                juce::MidiBuffer m;
                fig->processBlock (480, m, 1, true);
                for (const auto meta : m)
                    (meta.getMessage().isNoteOn() ? ons : offs).push_back (at + meta.samplePosition);
            }
            const bool firstNow   = ons.size() >= 3 && ons[0] == 0;
            const bool onTheGrid  = ons.size() >= 3 && ons[1] == interval - 1000 && ons[2] == 2 * interval - 1000;
            const bool gateShort  = ! offs.empty() && offs[0] == interval / 2 + 1 - 1000;   // a gate of half a step ends one sample after its count
            expect (firstNow && onTheGrid && gateShort,
                    (juce::String ("a late entry: the first step sounds at once") + (firstNow ? "" : " (FAILED)")
                     + ", every later step is on the grid the downbeat set" + (onTheGrid ? "" : " (FAILED)")
                     + ", the first note ends where it would have" + (gateShort ? "" : " (FAILED)")).toRawUTF8());
            // Without it nothing changes: the steps are a full interval apart.
            fig->processBlock (480, *std::make_unique<juce::MidiBuffer>(), 1, false);   // released: re-armed
            ons.clear(); at = 0;
            for (int b = 0; b < 2 * interval / 480 + 1; ++b, at += 480)
            {
                juce::MidiBuffer m;
                fig->processBlock (480, m, 1, true);
                for (const auto meta : m)
                    if (meta.getMessage().isNoteOn()) ons.push_back (at + meta.samplePosition);
            }
            expect (ons.size() >= 2 && ons[0] == 0 && ons[1] == interval, "an entry on time keeps its full first step (the late entry does not stick)");
        }
        bool allFire = true;
        for (int l = 0; l < PercSequencer::kLanes; ++l)
        {
            auto seq = std::make_unique<PercSequencer>();
            seq->prepare (kSampleRate);
            seq->setSource (&kit);
            seq->enabled = true;
            seq->length = 16;
            seq->on[(size_t) l][0] = 127;
            juce::AudioBuffer<float> buf (2, kBlock);
            buf.clear();
            seq->processBlock (buf, kBlock);
            if (buf.getMagnitude (0, kBlock) <= 1.0e-4f) { allFire = false; std::cerr << "        lane " << (l + 1) << " silent" << std::endl; }
        }
        expect (allFire, "every lane 1..8 fires its step");

        // A kit change stops a ringing hit (2026-12-10): it must not go on in the new kit's sample.
        // Before the fix the kick ran on in a long set at the kick's rate - a minute of slowed bass
        // after a session end switched SamsSonor to the default set.
        {
            std::vector<SampleZone> lz;
            SampleZone z;
            z.data[0].assign ((size_t) (10.0 * kSampleRate), 0.5f);   // ten seconds, every key
            z.rootKey = 60; z.loKey = 0; z.hiKey = 127;
            lz.push_back (std::move (z));
            const SampleSet longSet ("SelftestLong", std::move (lz), true);
            auto seq = std::make_unique<PercSequencer>();
            seq->prepare (kSampleRate);
            seq->setSource (&kit);
            seq->enabled = true;
            seq->length = 16;
            seq->on[0][0] = 127;
            juce::AudioBuffer<float> buf (2, kBlock);
            buf.clear();
            seq->processBlock (buf, kBlock);
            const bool hit = buf.getMagnitude (0, kBlock) > 1.0e-4f;
            seq->enabled = false;
            seq->setSource (&longSet);
            float after = 0.0f;
            for (int i = 0; i < 20; ++i)
            {
                buf.clear();
                seq->processBlock (buf, kBlock);
                if (i >= 2) after = std::max (after, buf.getMagnitude (0, kBlock));
            }
            expect (hit && after < 1.0e-4f, "a kit change stops a ringing PERC hit (it does not go on in the new kit)");
        }

        Rig r;
        bool ids = true;
        const float defaults[] = { 36, 38, 42, 46, 39, 37, 45, 49 };
        for (int l = 1; l <= 8; ++l)
            ids = ids && ID::percNote (l) == "percNote" + juce::String (l) && ID::percLevel (l) == "percLevel" + juce::String (l)
                      && ID::percPan (l) == "percPan" + juce::String (l)
                      && r.p->getAPVTS().getParameter (ID::percNote (l)) != nullptr
                      && rawOf (*r.p, ID::percNote (l)) == defaults[l - 1]
                      && std::abs (rawOf (*r.p, ID::percLevel (l)) - 0.8f) < 1.0e-6f && rawOf (*r.p, ID::percPan (l)) == 0.0f;
        expect (ids, "percNote/Level/Pan 1..8 are distinct parameters with their defaults (36 38 42 46 39 37 45 49, AMP 0.8, PAN 0)");
        expect (r.p->getAPVTS().getParameter (ID::percLane) != nullptr && rawOf (*r.p, ID::percLane) == 1.0f, "LANE exists, default 1");

        // A four-lane file (as every file before 16.4): lanes 5-8 come back at their defaults, empty.
        {
            Rig src;
            setParam (*src.p, ID::percNote (2), 40.0f);
            src.p->getPatterns().perc.set (0, 0, true);
            auto v = juce::JSON::parse (juce::JSON::toString (PresetIO::toVar (src.p->getAPVTS(), "four"), false, 12));
            auto* lanes = v["Instrument"]["Perc"]["Lanes"].getArray();
            expect (lanes != nullptr && lanes->size() == 8, "a preset writes eight lanes");
            if (lanes != nullptr) lanes->removeRange (4, lanes->size() - 4);
            Rig dst;
            setParam (*dst.p, ID::percNote (6), 60.0f);
            setParam (*dst.p, ID::percLevel (6), 0.1f);
            dst.p->getPatterns().perc.set (5, 3, true);
            PresetIO::applyVar (dst.p->getAPVTS(), v);
            bool emptyHigh = true;
            for (int l = 4; l < 8; ++l)
                for (int s = 0; s < PercPattern::kMaxSteps; ++s)
                    emptyHigh = emptyHigh && ! dst.p->getPatterns().perc.get (l, s);
            expect (rawOf (*dst.p, ID::percNote (2)) == 40.0f && dst.p->getPatterns().perc.get (0, 0),
                    "four-lane file: lanes 1-4 as saved");
            expect (rawOf (*dst.p, ID::percNote (6)) == 37.0f && std::abs (rawOf (*dst.p, ID::percLevel (6)) - 0.8f) < 1.0e-6f && emptyHigh,
                    "four-lane file: lanes 5-8 at their defaults and empty");
        }

        // Eight lanes saved and loaded: preset and DAW state.
        {
            Rig src;
            setParam (*src.p, ID::percNote (7), 50.0f);
            setParam (*src.p, ID::percLevel (7), 0.3f);
            setParam (*src.p, ID::percPan (7), -0.5f);
            setParam (*src.p, ID::percLane, 7.0f);
            src.p->getPatterns().perc.set (6, 0, true);
            src.p->getPatterns().perc.set (7, 5, true);
            auto same = [&] (SynthyProcessor& p)
            {
                return rawOf (p, ID::percNote (7)) == 50.0f && std::abs (rawOf (p, ID::percLevel (7)) - 0.3f) < 1.0e-6f
                    && std::abs (rawOf (p, ID::percPan (7)) + 0.5f) < 1.0e-6f
                    && p.getPatterns().perc.get (6, 0) && p.getPatterns().perc.get (7, 5) && ! p.getPatterns().perc.get (7, 4);
            };
            const auto eight = PresetIO::toVar (src.p->getAPVTS(), "eight");
            expect (! eight["Instrument"]["Perc"].getDynamicObject()->hasProperty ("Lane"), "LANE is not written into a preset");
            Rig viaPreset;
            setParam (*viaPreset.p, ID::percLane, 3.0f);
            PresetIO::applyVar (viaPreset.p->getAPVTS(), juce::JSON::parse (juce::JSON::toString (eight, false, 12)));
            expect (same (*viaPreset.p), "eight lanes: preset save -> load brings every row and setting back");
            expect (rawOf (*viaPreset.p, ID::percLane) == 3.0f, "a preset load does not move the selected lane");
            viaPreset.p->markPresetClean();
            setParam (*viaPreset.p, ID::percLane, 5.0f);
            expect (! viaPreset.p->isPresetModified(), "selecting a lane does not mark the preset modified");
            expect (! viaPreset.p->getAPVTS().getParameter (ID::percLane)->isAutomatable(), "LANE is not automatable");
            {
                // 12.8: the set selectors are session-local indices - no DAW lane; their range is the store's.
                auto& ap = viaPreset.p->getAPVTS();
                auto* setA = ap.getParameter (ID::samplerSet); auto* setB = ap.getParameter (juce::String (Modules::kLayerBPrefix) + ID::samplerSet);
                auto* kit  = ap.getParameter (ID::percKit);
                expect (setA != nullptr && setB != nullptr && kit != nullptr
                        && ! setA->isAutomatable() && ! setB->isAutomatable() && ! kit->isAutomatable()
                        && juce::roundToInt (setA->convertFrom0to1 (1.0f)) == SampleBankStore::MaxSets - 1
                        && juce::roundToInt (kit->convertFrom0to1 (1.0f)) == SampleBankStore::MaxSets && SampleBankStore::MaxSets == 128,
                        "SAMPLER SET (A and B) and PERC KIT are not automatable; SET reaches entry 128, KIT kit 128 (the store's size)");
            }
            juce::MemoryBlock mb;
            src.p->getStateInformation (mb);
            Rig viaState;
            viaState.p->setStateInformation (mb.getData(), (int) mb.getSize());
            expect (same (*viaState.p), "eight lanes: DAW state get -> set brings every row and setting back");

            // A DAW state from before 16.4: its PercPattern carries lane1..lane4 only.
            if (auto xml = juce::AudioProcessor::getXmlFromBinary (mb.getData(), (int) mb.getSize()))
            {
                if (auto* pat = xml->getChildByName (PercPattern::kXmlTag))
                    for (int l = 5; l <= 8; ++l) pat->removeAttribute ("lane" + juce::String (l));
                juce::MemoryBlock four;
                juce::AudioProcessor::copyXmlToBinary (*xml, four);
                Rig old;
                old.p->getPatterns().perc.set (5, 2, true);
                old.p->getPatterns().perc.set (5, 9, true);
                old.p->setStateInformation (four.getData(), (int) four.getSize());
                bool lane6Empty = true;
                for (int s = 0; s < PercPattern::kMaxSteps; ++s) lane6Empty = lane6Empty && ! old.p->getPatterns().perc.get (5, s);
                expect (lane6Empty && old.p->getPatterns().perc.get (6, 0) == false && ! old.p->getPatterns().perc.get (7, 5),
                        "a four-lane DAW state leaves lanes 5-8 empty (lane 6's hits are gone)");
            }
            else
                expect (false, "DAW state parses as XML");
        }

        // The selected-lane knob (rack::LaneKnobs): a frame with LANE + one AMP knob, as PERC has.
        {
            auto& a = r.p->getAPVTS();
            auto* laneRaw = a.getRawParameterValue (ID::percLane);
            rack::ModuleDescriptor d;
            d.id = "perctest"; d.title = "PERC"; d.sizeClass = rack::SizeClass::W8H1;
            d.laneKnobs.prefixes = { "percNote", "percLevel", "percPan" };
            d.laneKnobs.count = PercSequencer::kLanes;
            d.laneKnobs.lane = [laneRaw] { return juce::roundToInt (laneRaw->load()); };
            rack::Knob ampKnob { ID::percLevel (1), "AMP" };
            ampKnob.textFromValue = [] (double v) { return "amp " + juce::String (v, 2); };
            d.body = { rack::Knob { ID::percLane, "LANE" }, ampKnob };
            setParam (*r.p, ID::percLane, 6.0f);
            expect (rack::countableParamIds (d).joinIntoString (",") == "percLane,percLevel6",
                    "LANE 6: the controller reaches LANE and lane 6's AMP (no per-lane knobs)");
            rack::ModuleFrame frame (a, d);
            std::vector<SynthySlider*> sliders;
            for (auto* c : frame.getChildren())
                if (auto* s = dynamic_cast<SynthySlider*> (c)) sliders.push_back (s);
            if (sliders.size() != 2) { expect (false, "lane-knob frame builds two knobs"); return; }
            auto* amp = sliders[1];
            amp->setValue (0.3, juce::sendNotificationSync);
            bool othersUntouched = true;
            for (int l = 1; l <= 8; ++l)
                if (l != 6) othersUntouched = othersUntouched && std::abs (rawOf (*r.p, ID::percLevel (l)) - 0.8f) < 1.0e-6f;
            expect (std::abs (rawOf (*r.p, ID::percLevel (6)) - 0.3f) < 1.0e-6f && othersUntouched,
                    "LANE 6, turn AMP: only percLevel6 changes");
            setParam (*r.p, ID::percLane, 2.0f);
            frame.syncLaneKnobs();
            expect (std::abs (amp->getValue() - 0.8) < 1.0e-6 && std::abs (rawOf (*r.p, ID::percLevel (6)) - 0.3f) < 1.0e-6f
                    && std::abs (rawOf (*r.p, ID::percLevel (2)) - 0.8f) < 1.0e-6f,
                    "LANE 6 -> 2: the knob shows lane 2's value, no value changes");
            expect (amp->getTextFromValue (amp->getValue()) == "amp 0.80",
                    "the knob's own read-out survives the lane change (NOTE keeps its drum name)");
            amp->setValue (0.5, juce::sendNotificationSync);
            expect (std::abs (rawOf (*r.p, ID::percLevel (2)) - 0.5f) < 1.0e-6f && std::abs (rawOf (*r.p, ID::percLevel (6)) - 0.3f) < 1.0e-6f,
                    "after the swap the knob writes lane 2 only");
            frame.doReset (rack::ModuleFrame::ResetTo::Factory);
            expect (std::abs (rawOf (*r.p, ID::percLevel (2)) - 0.8f) < 1.0e-6f && std::abs (rawOf (*r.p, ID::percLevel (6)) - 0.8f) < 1.0e-6f,
                    "the module reset puts every lane back, not only the selected one");
        }
    }

    // Story 16.5: PERC LOAD / SAVE as drum MIDI - SeqMidiIO::importPerc / exportPerc only. The editor
    // path (buttons, chooser, a running PERC) is checked at the instrument.
    void percMidiChecks()
    {
        using namespace Parameters;
        std::cout << "PERC LOAD / SAVE as drum MIDI (16.5)" << std::endl;
        auto rawOf = [] (SynthyProcessor& p, const juce::String& id) { return p.getAPVTS().getRawParameterValue (id)->load(); };
        struct N { int tick, channel, note, vel; };
        // A drum file: 480 PPQ, one track; optional time signature and end-of-track.
        auto writeMid = [] (const juce::File& f, const std::vector<N>& notes, int eotTick = -1, int tsNum = 0, int tsDen = 4)
        {
            juce::MidiMessageSequence seq;
            if (tsNum > 0) seq.addEvent (juce::MidiMessage::timeSignatureMetaEvent (tsNum, tsDen), 0.0);
            for (const auto& n : notes)
            {
                seq.addEvent (juce::MidiMessage::noteOn  (n.channel, n.note, (juce::uint8) n.vel), n.tick);
                seq.addEvent (juce::MidiMessage::noteOff (n.channel, n.note), n.tick + 60);
            }
            if (eotTick >= 0) seq.addEvent (juce::MidiMessage::endOfTrack(), eotTick);
            seq.updateMatchedPairs();
            juce::MidiFile mf;
            mf.setTicksPerQuarterNote (480);
            mf.addTrack (seq);
            f.deleteFile();
            juce::FileOutputStream out (f);
            mf.writeTo (out);
        };
        const auto mid = juce::File::createTempFile (".mid");

        // Round trip over every SYNC value (Decision 11): a beat saved by JASS comes back at its own
        // SYNC with the same LEN, grid and velocities - also the DAF case, 1/8 at LEN 32. Free saves
        // (and so returns) as 1/16. LENs are whole bars at each SYNC.
        {
            bool exact = true;
            const int lens[] = { 16, 2, 4, 8, 32, 16, 12, 24, 16, 16 };   // Free 1/1 1/2 1/4 1/8 1/16 1/4T 1/8T 1/4. 1/8.
            for (int sync = 0; sync < SyncDivision::kNames.size(); ++sync)
            {
                Rig src;
                const int len = lens[sync];
                auto& g = src.p->getPatterns().perc;
                for (int l = 0; l < PercPattern::kLanes; ++l)
                    for (int s = 0; s < len; ++s)
                        if ((s + l) % 3 == 0)
                            g.setVelocity (l, s, 20 + 10 * l + s % 5);
                setParam (*src.p, ID::percSync, (float) sync);
                setParam (*src.p, ID::percLength, (float) len);
                if (! SeqMidiIO::exportPerc (src.p->getAPVTS(), mid, 120.0)) { exact = false; continue; }
                Rig dst;
                const auto res = SeqMidiIO::importPerc (dst.p->getAPVTS(), mid);
                if (res.error != SeqMidiIO::Error::none) { exact = false; std::cerr << "        sync " << sync << ": import error" << std::endl; continue; }
                const auto& h = dst.p->getPatterns().perc;
                const int dSync = juce::roundToInt (rawOf (*dst.p, ID::percSync)), dLen = juce::roundToInt (rawOf (*dst.p, ID::percLength));
                bool ok = dSync == (sync == 0 ? SyncDivision::kSixteenth : sync) && dLen == len;
                for (int l = 0; l < PercPattern::kLanes; ++l)
                    for (int s = 0; s < PercPattern::kMaxSteps; ++s)
                        ok = ok && h.velocity (l, s) == g.velocity (l, s);
                if (! ok) { exact = false; std::cerr << "        sync " << sync << " not identical: SYNC " << dSync << " LEN " << dLen << std::endl; }
            }
            expect (exact, "round trip at every SYNC (1/8 at LEN 32 too): same SYNC, LEN, grid and velocities");
            bool oddExact = true;
            for (const auto [sync, len] : { std::pair<int, int> { 6, 16 }, std::pair<int, int> { 5, 13 } })
            {
                Rig src;
                src.p->getPatterns().perc.setVelocity (0, 0, 100);
                src.p->getPatterns().perc.setVelocity (2, len - 3, 70);
                setParam (*src.p, ID::percSync, (float) sync);
                setParam (*src.p, ID::percLength, (float) len);
                Rig dst;
                const auto res = SeqMidiIO::exportPerc (src.p->getAPVTS(), mid, 120.0)
                                     ? SeqMidiIO::importPerc (dst.p->getAPVTS(), mid) : SeqMidiIO::PercImport {};
                const bool ok = res.error == SeqMidiIO::Error::none && ! res.cut()
                             && juce::roundToInt (rawOf (*dst.p, ID::percLength)) == len
                             && juce::roundToInt (rawOf (*dst.p, ID::percSync)) == sync
                             && dst.p->getPatterns().perc.velocity (2, len - 3) == 70;
                if (! ok) { oddExact = false; std::cerr << "        LEN " << len << " at sync " << sync << " came back as " << rawOf (*dst.p, ID::percLength) << std::endl; }
            }
            expect (oddExact, "with the marker, LEN comes back exactly: 1/4T at LEN 16, 1/16 at LEN 13");
            {
                // Without the marker (a DAW's file) the detection decides: eighths come in as 1/16.
                std::vector<N> eighths;
                for (int i = 0; i < 8; ++i) eighths.push_back ({ i * 240, 10, 36, 100 });
                writeMid (mid, eighths);
                Rig r;
                const auto res = SeqMidiIO::importPerc (r.p->getAPVTS(), mid);
                const auto& g = r.p->getPatterns().perc;
                expect (res.error == SeqMidiIO::Error::none && res.sync == SyncDivision::kSixteenth && res.steps == 16
                        && g.get (0, 0) && ! g.get (0, 1) && g.get (0, 2) && g.get (0, 14),
                        "a file without the JASS marker: an 1/8-spaced beat lands on 1/16, every other step");
            }
            // A LEN that is not whole 4/4 bars travels as one bar of its own time signature.
            bool oddLen = true;
            for (const auto [sync, len] : { std::pair<int, int> { 5, 24 }, std::pair<int, int> { 7, 9 } })
            {
                Rig src;
                src.p->getPatterns().perc.setVelocity (0, 0, 100);
                src.p->getPatterns().perc.setVelocity (1, len - 2, 80);
                setParam (*src.p, ID::percSync, (float) sync);
                setParam (*src.p, ID::percLength, (float) len);
                Rig dst;
                const bool ok = SeqMidiIO::exportPerc (src.p->getAPVTS(), mid, 120.0)
                             && SeqMidiIO::importPerc (dst.p->getAPVTS(), mid).error == SeqMidiIO::Error::none
                             && juce::roundToInt (rawOf (*dst.p, ID::percLength)) == len
                             && juce::roundToInt (rawOf (*dst.p, ID::percSync)) == sync
                             && dst.p->getPatterns().perc.velocity (1, len - 2) == 80;
                if (! ok) { oddLen = false; std::cerr << "        LEN " << len << " at sync " << sync << " came back as " << rawOf (*dst.p, ID::percLength) << std::endl; }
            }
            expect (oddLen, "round trip of LEN 24 at 1/16 and LEN 9 at 1/8T: LEN unchanged");
        }

        // The export file itself: channel 10, the tempo given, end-of-track at LEN, one step long.
        {
            Rig src;
            src.p->getPatterns().perc.setVelocity (0, 0, 100);
            src.p->getPatterns().perc.setVelocity (2, 5, 64);
            setParam (*src.p, ID::percLength, 32.0f);
            setParam (*src.p, ID::percSync, 5.0f);
            expect (SeqMidiIO::exportPerc (src.p->getAPVTS(), mid, 97.0), "a beat exports");
            juce::FileInputStream in (mid);
            juce::MidiFile mf;
            const bool read = in.openedOk() && mf.readFrom (in);
            bool ch10 = read, eotAt = false, tempo = false, len1 = true;
            if (read)
                for (int t = 0; t < mf.getNumTracks(); ++t)
                {
                    juce::MidiMessageSequence seq (*mf.getTrack (t));
                    seq.updateMatchedPairs();
                    for (int i = 0; i < seq.getNumEvents(); ++i)
                    {
                        const auto& m = seq.getEventPointer (i)->message;
                        if (m.isNoteOn())
                        {
                            ch10 = ch10 && m.getChannel() == 10;
                            len1 = len1 && std::abs (seq.getTimeOfMatchingKeyUp (i) - m.getTimeStamp() - 120.0) < 0.5;
                        }
                        if (m.isEndOfTrackMetaEvent()) eotAt = std::abs (m.getTimeStamp() - 32 * 120.0) < 0.5;
                        if (m.isTempoMetaEvent()) tempo = std::abs (60.0 / m.getTempoSecondsPerQuarterNote() - 97.0) < 0.01;
                    }
                }
            expect (ch10 && len1, "export: channel 10, each hit one step long");
            expect (eotAt && tempo, "export: end-of-track at LEN, the running tempo");
            Rig empty;
            expect (! SeqMidiIO::exportPerc (empty.p->getAPVTS(), mid, 120.0), "an empty beat exports nothing");
        }

        // Grid choice: straight 16ths, swung eighths, a raw dump.
        {
            std::vector<N> straight;
            for (int s = 0; s < 16; ++s) straight.push_back ({ s * 120, 10, 42, 90 });
            writeMid (mid, straight);
            Rig r;
            const auto res = SeqMidiIO::importPerc (r.p->getAPVTS(), mid);
            expect (res.error == SeqMidiIO::Error::none && res.sync == 5 && res.steps == 16 && r.p->getPatterns().perc.get (2, 15),
                    "straight 16ths land on 1/16, LEN 16, on the hat lane");
            expect (rawOf (*r.p, ID::percOn) > 0.5f && juce::roundToInt (rawOf (*r.p, ID::percSync)) == 5, "LOAD switches PERC on and sets SYNC");
        }
        {
            std::vector<N> swung;
            for (int b = 0; b < 4; ++b) { swung.push_back ({ b * 480, 10, 42, 90 }); swung.push_back ({ b * 480 + 320, 10, 42, 60 }); }
            writeMid (mid, swung);
            Rig r;
            const auto res = SeqMidiIO::importPerc (r.p->getAPVTS(), mid);
            const auto& g = r.p->getPatterns().perc;
            expect (res.error == SeqMidiIO::Error::none && res.sync == 7 && res.steps == 12
                    && g.velocity (2, 0) == 90 && g.velocity (2, 2) == 60 && ! g.get (2, 1) && g.velocity (2, 11) == 60,
                    "swung eighths land on 1/8T (LEN 12), not straightened to 1/16");
        }
        {
            std::vector<N> quarters;
            for (int b = 0; b < 4; ++b) quarters.push_back ({ b * 480, 10, 36, 100 });
            writeMid (mid, quarters);
            Rig r;
            expect (SeqMidiIO::importPerc (r.p->getAPVTS(), mid).sync == 5, "quarters only: the tie goes to 1/16");
        }
        {
            std::vector<N> raw;
            juce::Random rnd (1605);
            for (int i = 0; i < 40; ++i) raw.push_back ({ i * 137 + rnd.nextInt (90), 10, 38, 80 });
            writeMid (mid, raw);
            Rig r;
            r.p->getPatterns().perc.setVelocity (0, 3, 127);
            setParam (*r.p, ID::percLength, 7.0f);
            const auto res = SeqMidiIO::importPerc (r.p->getAPVTS(), mid);
            expect (res.error == SeqMidiIO::Error::notQuantized && r.p->getPatterns().perc.get (0, 3)
                    && juce::roundToInt (rawOf (*r.p, ID::percLength)) == 7 && rawOf (*r.p, ID::percOn) < 0.5f,
                    "an unquantised dump is rejected and changes nothing");
        }

        // Which notes count: channel 10 if present, else every channel.
        {
            writeMid (mid, { { 0, 1, 36, 100 }, { 120, 10, 38, 100 } });
            Rig r;
            const auto res = SeqMidiIO::importPerc (r.p->getAPVTS(), mid);
            const auto& g = r.p->getPatterns().perc;
            expect (res.error == SeqMidiIO::Error::none && ! g.get (0, 0) && g.get (1, 1), "a file with channel 10: the bass's 36 on channel 1 stays off the kick lane");
            writeMid (mid, { { 0, 1, 36, 100 }, { 120, 2, 38, 100 } });
            Rig r2;
            SeqMidiIO::importPerc (r2.p->getAPVTS(), mid);
            expect (r2.p->getPatterns().perc.get (0, 0) && r2.p->getPatterns().perc.get (1, 1), "no channel 10: every channel counts");
        }

        // Skipped notes, all skipped, velocity 0, two lanes on one note, louder wins.
        {
            writeMid (mid, { { 0, 10, 36, 100 }, { 120, 10, 54, 100 }, { 240, 10, 56, 100 }, { 360, 10, 54, 90 },
                             { 480, 10, 38, 0 }, { 600, 10, 42, 40 }, { 605, 10, 42, 110 } });
            Rig r;
            setParam (*r.p, ID::percNote (4), 36.0f);   // lane 4 shares the kick's note
            const auto res = SeqMidiIO::importPerc (r.p->getAPVTS(), mid);
            const auto& g = r.p->getPatterns().perc;
            expect (res.error == SeqMidiIO::Error::none && res.skippedNotes.size() == 2 && res.skippedNotes[0] == 54 && res.skippedNotes[1] == 56,
                    "notes without a lane are skipped and named once each (54, 56)");
            expect (SeqMidiIO::drumNoteName (54) == "54 Tambourine" && SeqMidiIO::drumNoteName (90) == "90", "skipped notes read with their GM name, the bare number outside 35..81");
            expect (g.get (0, 0) && ! g.get (3, 0), "two lanes on one note: the first takes the hits");
            expect (! g.get (1, 4), "a note-on with velocity 0 is a note-off");
            expect (g.velocity (2, 5) == 110, "two hits of a lane on one step: the louder wins");
            bool notesKept = rawOf (*r.p, ID::percNote (4)) == 36.0f;
            for (int l = 1; l <= PercPattern::kLanes; ++l)
                if (l != 4) notesKept = notesKept && rawOf (*r.p, ID::percNote (l)) == (float) PercSequencer::kDefaultNotes[(size_t) (l - 1)];
            expect (notesKept, "lane NOTEs are not re-pointed");

            writeMid (mid, { { 0, 10, 54, 100 }, { 120, 10, 56, 100 } });
            Rig r2;
            r2.p->getPatterns().perc.setVelocity (1, 2, 127);
            const auto none = SeqMidiIO::importPerc (r2.p->getAPVTS(), mid);
            expect (none.error == SeqMidiIO::Error::noLaneNotes && none.skippedNotes.size() == 2 && r2.p->getPatterns().perc.get (1, 2),
                    "a file whose notes are all skipped is an error and changes nothing");
        }

        // LEN: empty bars before the first hit dropped, end-of-track counts, 3/4 bars, the 768 cap.
        {
            writeMid (mid, { { 2 * 1920 + 240, 10, 36, 100 } });
            Rig r;
            const auto res = SeqMidiIO::importPerc (r.p->getAPVTS(), mid);
            expect (res.steps == 16 && r.p->getPatterns().perc.get (0, 2), "two empty bars before the first hit are dropped; the hit keeps its place in the bar");
            writeMid (mid, { { 0, 10, 36, 100 } }, 2 * 1920);
            Rig r2;
            expect (SeqMidiIO::importPerc (r2.p->getAPVTS(), mid).steps == 32, "end-of-track at bar 3: LEN two bars (trailing rests kept)");
            writeMid (mid, { { 0, 10, 36, 100 } }, 1920 + 10);
            Rig r4;
            expect (SeqMidiIO::importPerc (r4.p->getAPVTS(), mid).steps == 16, "an end-of-track a few ticks past the bar opens no new bar");
            writeMid (mid, { { 0, 10, 36, 100 }, { 1440, 10, 36, 100 } }, -1, 3, 4);
            Rig r5;
            const auto waltz = SeqMidiIO::importPerc (r5.p->getAPVTS(), mid);
            expect (waltz.barSteps == 12 && waltz.steps == 24, "3/4: bars of 12 steps");
            std::vector<N> longFile;
            for (int bar = 0; bar < 50; ++bar) longFile.push_back ({ bar * 1920, 10, 36, 100 });
            writeMid (mid, longFile);
            Rig r6;
            const auto cut = SeqMidiIO::importPerc (r6.p->getAPVTS(), mid);
            expect (cut.cut() && cut.barsInFile == 50 && cut.barsLoaded == 48 && cut.steps == 768
                    && juce::roundToInt (rawOf (*r6.p, ID::percLength)) == 768 && r6.p->getPatterns().perc.get (0, 752),
                    "over 768 steps: the first 48 whole bars come in and the result says so");
        }

        // A song file: a long non-drum track and a short channel-10 drum track - LEN is the drums'.
        {
            juce::MidiMessageSequence bass, drums;
            for (int bar = 0; bar < 32; ++bar)
            {
                bass.addEvent (juce::MidiMessage::noteOn (1, 36, (juce::uint8) 100), bar * 1920);
                bass.addEvent (juce::MidiMessage::noteOff (1, 36), bar * 1920 + 900);
            }
            bass.addEvent (juce::MidiMessage::endOfTrack(), 32 * 1920);
            for (int bar = 0; bar < 8; ++bar)
            {
                drums.addEvent (juce::MidiMessage::noteOn (10, 38, (juce::uint8) 100), bar * 1920 + 480);
                drums.addEvent (juce::MidiMessage::noteOff (10, 38), bar * 1920 + 540);
            }
            drums.addEvent (juce::MidiMessage::endOfTrack(), 8 * 1920);
            bass.updateMatchedPairs(); drums.updateMatchedPairs();
            juce::MidiFile mf;
            mf.setTicksPerQuarterNote (480);
            mf.addTrack (bass);
            mf.addTrack (drums);
            mid.deleteFile();
            { juce::FileOutputStream out (mid); mf.writeTo (out); }
            Rig r;
            const auto res = SeqMidiIO::importPerc (r.p->getAPVTS(), mid);
            expect (res.error == SeqMidiIO::Error::none && res.steps == 128 && ! res.cut(),
                    "a song file: LEN = the drum track's 8 bars, not the song's 32");
        }

        // The patch stays: kit level, lane AMP / PAN, VOL, tempo.
        {
            Rig r;
            setParam (*r.p, ID::percLevel (2), 0.3f);
            setParam (*r.p, ID::percPan (2), -0.4f);
            setParam (*r.p, ID::percAmp, 0.7f);
            setParam (*r.p, ID::syncTempo, 133.0f);
            writeMid (mid, { { 0, 10, 38, 100 } });
            SeqMidiIO::importPerc (r.p->getAPVTS(), mid);
            expect (std::abs (rawOf (*r.p, ID::percLevel (2)) - 0.3f) < 1.0e-4f && std::abs (rawOf (*r.p, ID::percPan (2)) + 0.4f) < 1.0e-4f
                    && std::abs (rawOf (*r.p, ID::percAmp) - 0.7f) < 1.0e-4f && std::abs (rawOf (*r.p, ID::syncTempo) - 133.0f) < 0.01f,
                    "LOAD leaves lane AMP / PAN, VOL and the tempo alone");
        }
        mid.deleteFile();
    }

    // Story 22.7 / 22.26: function pads. The profile fields, the decision / colour / SysEx helpers
    // (pure), and on the processor: bank B swallowed and counted, bank A still drums, an old profile
    // still drums with bank B, and the state each pad shows. What a press does is editor code
    // (editorRoutingChecks); the lights need a device and are checked at the MiniLab.
    void functionPadChecks (const std::vector<ControllerProfiles::Profile>& shipped, const ControllerProfiles::Profile& minilab,
                            const SampleSet& kit)
    {
        using namespace Parameters;
        using CP = ControllerProfiles;
        using PS = CP::PadState;
        std::cout << "Function pads (22.7, 22.26)" << std::endl;

        // --- profile ---------------------------------------------------------------------------
        const auto& mp = minilab.pads;
        expect (mp.size() == 4 && mp[0].note == 44 && mp[0].target == CP::PadTarget::SeqA
                && mp[1].note == 45 && mp[1].target == CP::PadTarget::SeqB && mp[2].note == 46 && mp[2].target == CP::PadTarget::Perc
                && mp[3].note == 47 && mp[3].target == CP::PadTarget::PercPlayStop
                && minilab.minilab3Leds,
                "MiniLab 3: B1 / B2 = STEP SEQ A / B Record (44, 45), B3 = PERC Record (46), B4 = PERC STOP/PLAY (47), padLeds minilab3");
        {
            CP::Profile p;
            const bool ok = CP::parseText (R"({ "name": "T", "controls": [], "pads": [
                { "name": "s", "note": 47, "target": "@percPlayStop" }, { "name": "p", "note": 48, "target": "@percPlay" },
                { "name": "x", "note": 49, "target": "@percplaystop" } ] })", "T", nullptr, p);
            expect (ok && p.pads.size() == 1 && p.pads[0].note == 47 && p.pads[0].target == CP::PadTarget::PercPlayStop,
                    "pads: @percPlayStop parses (22.26); a wrong spelling and a target that does not exist are skipped");
            expect (CP::kPadTargets == 4 && CP::padSeqLane (CP::PadTarget::SeqA) == 0 && CP::padSeqLane (CP::PadTarget::SeqB) == 1
                    && CP::padSeqLane (CP::PadTarget::Perc) == -1 && CP::padSeqLane (CP::PadTarget::PercPlayStop) == -1
                    && CP::padIsPerc (CP::PadTarget::Perc) && CP::padIsPerc (CP::PadTarget::PercPlayStop)
                    && ! CP::padIsPerc (CP::PadTarget::SeqA) && ! CP::padIsPerc (CP::PadTarget::SeqB),
                    "four targets: two STEP SEQ lanes, two PERC pads - no PERC pad is a lane (22.26)");
        }
        bool genericBare = false;
        for (const auto& p : shipped)
            if (p.name == CP::kGenericName) genericBare = p.pads.empty() && ! p.minilab3Leds;
        expect (genericBare, "Generic (GM): no function pads, no lights");
        {
            CP::Profile p;
            const bool ok = CP::parseText (R"({ "name": "T", "padLeds": "minilab3", "controls": [], "pads": [
                { "name": "a", "note": 44, "target": "@seqA" }, { "name": "b", "note": 45, "target": "@arp" },
                { "name": "c", "note": 200, "target": "@perc" }, { "name": "d", "note": 44, "target": "@perc" },
                { "name": "e", "note": "x", "target": "@perc" }, 7, { "name": "f", "note": 47, "target": "@perc" } ] })", "T", nullptr, p);
            expect (ok && p.pads.size() == 2 && p.pads[0].note == 44 && p.pads[1].note == 47 && p.pads[1].target == CP::PadTarget::Perc
                    && p.minilab3Leds,
                    "pads: an unknown target, a bad note, a taken note, a non-object are skipped, the rest loads");
            CP::Profile q;
            CP::parseText (R"({ "name": "T", "padLeds": "apc", "pads": 3, "controls": [] })", "T", nullptr, q);
            CP::Profile o;
            CP::parseText (R"({ "name": "T", "controls": [] })", "T", nullptr, o);
            expect (q.pads.empty() && ! q.minilab3Leds && o.pads.empty() && ! o.minilab3Leds,
                    "pads / padLeds missing or malformed: none, the profile still loads");
        }
        expect (CP::padLane (36, true) == 0 && CP::padLane (43, true) == 7 && CP::padLane (44, true) == -1
                && CP::padLane (51, true) == -1 && CP::padLane (44, false) == 0,
                "bank split: with function pads only bank A (36-43) plays PERC");

        // --- the decision, the colours, the bytes (pure) --------------------------------------------
        expect (CP::padState (false, true, true) == PS::Off && CP::padState (true, true, true) == PS::Recording
                && CP::padState (true, false, true) == PS::Playing && CP::padState (true, false, false) == PS::Stopped,
                "state: off wins, then recording, then playing, else stopped");
        {
            using T = CP::PadTarget;
            using A = CP::PadAction;
            bool recordPads = true;
            for (const auto t : { T::SeqA, T::SeqB, T::Perc })
                recordPads = recordPads && CP::padAction (t, PS::Off) == A::Record && CP::padAction (t, PS::Stopped) == A::Record
                          && CP::padAction (t, PS::Playing) == A::Record && CP::padAction (t, PS::Recording) == A::Play;
            expect (recordPads, "Record pads (STEP SEQ A / B, PERC): off, stopped, playing -> record; recording -> it ends and the module plays (22.26)");
            expect (CP::padAction (T::PercPlayStop, PS::Playing) == A::Stop && CP::padAction (T::PercPlayStop, PS::Recording) == A::Stop
                    && CP::padAction (T::PercPlayStop, PS::Stopped) == A::Play && CP::padAction (T::PercPlayStop, PS::Off) == A::Play,
                    "PERC STOP/PLAY pad: playing, recording -> stop; stopped -> play; off -> play, it switches PERC on (22.26)");
            const CP::Rgb dark {}, white { 12, 12, 12 }, red { 127, 0, 0 }, blue { 0, 20, 127 };
            bool seqLights = true;
            for (const auto t : { T::SeqA, T::SeqB })
                seqLights = seqLights && CP::padColour (t, PS::Off) == dark && CP::padColour (t, PS::Stopped) == white
                         && CP::padColour (t, PS::Recording) == red && CP::padColour (t, PS::Playing) == blue;
            auto percLights = [&] (PS s, CP::Rgb rec, CP::Rgb playStop)
            { return CP::padColour (T::Perc, s) == rec && CP::padColour (T::PercPlayStop, s) == playStop; };
            expect (seqLights && percLights (PS::Off, dark, dark) && percLights (PS::Stopped, dark, white)
                    && percLights (PS::Recording, red, blue) && percLights (PS::Playing, dark, blue),
                    "lights: a STEP SEQ pad shows its figure's state; PERC's Record pad is red while it records, its STOP/PLAY pad blue while the pattern runs and dim white while it stands; PERC off: both dark (22.26)");
        }
        expect (CP::seqPlayRoot (50, 48, 60) == 50 && CP::seqPlayRoot (-1, 48, 60) == 48 && CP::seqPlayRoot (-1, -1, 60) == 60,
                "recording ends: plays on its running root, else the remembered one, else the one it was written against");
        expect (CP::padColour (PS::Off) == CP::Rgb { 0, 0, 0 } && CP::padColour (PS::Stopped) == CP::Rgb { 12, 12, 12 }
                && CP::padColour (PS::Recording) == CP::Rgb { 127, 0, 0 } && CP::padColour (PS::Playing) == CP::Rgb { 0, 20, 127 },
                "colours: off dark, stopped dim white, recording red, playing blue");
        {
            const std::vector<juce::uint8> hello { 0xF0, 0x00, 0x20, 0x6B, 0x7F, 0x42, 0x02, 0x02, 0x40, 0x6A, 0x21, 0xF7 };
            const std::vector<juce::uint8> bye   { 0xF0, 0x00, 0x20, 0x6B, 0x7F, 0x42, 0x02, 0x02, 0x40, 0x6A, 0x20, 0xF7 };
            const std::vector<juce::uint8> b2red { 0xF0, 0x00, 0x20, 0x6B, 0x7F, 0x42, 0x02, 0x02, 0x16, 0x45, 0x7F, 0x00, 0x00, 0xF7 };
            expect (CP::minilab3Connect (true) == hello && CP::minilab3Connect (false) == bye
                    && CP::minilab3PadColour (CP::kLedFirstId + 1, CP::padColour (PS::Recording)) == b2red,
                    "SysEx: connect, disconnect, pad B2 red");
            expect (CP::kLedPadFirstNote == 44 && CP::kLedFirstId == 0x44, "lights: bank B notes 44-51 are pad ids 0x44-0x4B");
            const std::vector<juce::uint8> ask { 0xF0, 0x00, 0x20, 0x6B, 0x7F, 0x42, 0x01, 0x00, 0x40, 0x01, 0xF7 };
            const juce::uint8 daw[]   { 0xF0, 0x00, 0x20, 0x6B, 0x7F, 0x42, 0x02, 0x00, 0x40, 0x01, 0x01, 0xF7 };
            const juce::uint8 art[]   { 0xF0, 0x00, 0x20, 0x6B, 0x7F, 0x42, 0x02, 0x00, 0x40, 0x01, 0x00, 0xF7 };
            const juce::uint8 other[] { 0xF0, 0x00, 0x20, 0x6B, 0x7F, 0x42, 0x02, 0x00, 0x40, 0x62, 0x01, 0xF7 };   // program report
            expect (CP::minilab3ModeQuery() == ask && CP::minilab3ModeReply (daw, 12) == 1 && CP::minilab3ModeReply (art, 12) == 0
                    && CP::minilab3ModeReply (daw, 11) == -1 && CP::minilab3ModeReply (other, 12) == -1 && CP::minilab3ModeReply (nullptr, 12) == -1,
                    "mode query; reply 01 = DAW, 00 = ARTURIA; wrong length or header = no reply");
            // 22.13: the display.
            const std::vector<juce::uint8> screen { 0xF0, 0x00, 0x20, 0x6B, 0x7F, 0x42, 0x04, 0x02, 0x60, 0x1F, 0x07, 0x01,
                                                    0x00, 0x00, 0x00, 0x00, 0x01, 'C', 'U', 'T', 0x00, 0x02, '1', '-', '?', 0x00, 0xF7 };
            const std::vector<juce::uint8> blank { 0xF0, 0x00, 0x20, 0x6B, 0x7F, 0x42, 0x04, 0x02, 0x60, 0x1F, 0x07, 0x01,
                                                   0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x02, 0x00, 0xF7 };
            expect (CP::minilab3Screen ("CUT", juce::String::fromUTF8 ("1\xc2\xb7\xc3\xa4")) == screen
                    && CP::minilab3Screen ({}, {}) == blank,
                    "display SysEx: screen 1F 07, line 1 and line 2 zero-terminated; blank screen");
            expect (CP::displayText (juce::String::fromUTF8 ("  A\xc2\xb7" "B\xc3\xbc" "C  "), 16) == "A-B?C"
                    && CP::displayText ("ABCDEFGHIJKLMNOPQRST", 16) == "ABCDEFGHIJKLMNOP"
                    && CP::displayText ("ABCDEFGHIJKLMNOPQRST", 19).length() == 19
                    && CP::minilab3Screen ("ABCDEFGHIJKLMNOPQRST", {}).size() == 17 + 16 + 2 + 0 + 2,
                    "display text: 7-bit ASCII ('·' -> '-', others '?'), trimmed, line 1 clipped to 16");
            expect (CP::valueBar (0.0f) == "--------" && CP::valueBar (0.5f) == "####----" && CP::valueBar (1.0f) == "########"
                    && CP::valueBar (-1.0f) == "--------" && CP::valueBar (2.0f) == "########",
                    "display bar: 8 characters, '#' filled by the 0..1 value, clamped");
            expect (CP::displayValueLine ("1.20 kHz", 0.75f) == "1.20 kHz  ######--"
                    && CP::displayValueLine ("Saw", -1.0f) == "Saw"
                    && CP::displayValueLine ("123456789", 0.5f) == "123456789  ####----"
                    && CP::displayValueLine ("1234567890", 0.5f) == "1234567890",
                    "display line 2: value + two spaces + bar for a knob; no bar for a combo or when the value would not fit");
        }
        {
            auto pads = minilab.pads;
            pads.push_back ({ "unlit", 40, CP::PadTarget::PercPlayStop });   // bank A: acts, never lit
            const auto col = CP::ledColours (pads, [] (CP::PadTarget t)
                { return t == CP::PadTarget::SeqA ? PS::Recording : t == CP::PadTarget::SeqB ? PS::Off : PS::Playing; });
            bool restDark = true;
            for (size_t i = 4; i < col.size(); ++i) restDark = restDark && col[i] == CP::Rgb {};
            expect (col[0] == CP::padColour (PS::Recording) && col[1] == CP::Rgb {} && col[2] == CP::Rgb {}
                    && col[3] == CP::padColour (PS::Playing) && restDark,
                    "lights: B1 red, B2 (module off) dark, PERC playing: B3 dark, B4 blue; B5-B8 dark; a pad on bank A paints nothing");
            std::array<int, CP::kPadsPerBank> shown;
            shown.fill (-1);
            const auto first = CP::ledsToSend (col, shown);
            const auto again = CP::ledsToSend (col, shown);
            auto col2 = col;
            col2[0] = CP::padColour (PS::Playing);
            const auto changed = CP::ledsToSend (col2, shown);
            expect (first.size() == 8 && again.empty() && changed == std::vector<int> { 0 },
                    "lights: all eight sent at first, nothing while unchanged, then only the pad that changed");
        }

        // --- the processor path -------------------------------------------------------------------
        Rig r;
        r.p->setPercKitForTest (&kit);
        r.p->getPatterns().perc.clear();
        r.set (ID::percOn, 1.0f);
        r.p->holdPerc (false);
        auto peak = [&] { return r.buf.getMagnitude (0, kBlock); };
        auto noVoice = [&] { return r.p->layerKeysDown (false) == 0 && r.p->layerKeysDown (true) == 0; };
        auto requests = [&] (CP::PadTarget t) { return r.p->getFunctionPadRequests ((int) t); };
        r.p->runControllersForTest ({ minilab }, {});
        r.device = 0;   // 22.20: the pads are device 0's (its profile)
        r.run (0.05);

        const int seqA0 = requests (CP::PadTarget::SeqA);
        r.block ({ { 0, juce::MidiMessage::noteOn (10, 44, (juce::uint8) 127) } });
        const float b1 = peak();
        const bool b1NoVoice = noVoice();
        r.block ({ { 0, juce::MidiMessage::aftertouchChange (10, 44, 90) } });
        r.block ({ { 0, juce::MidiMessage::noteOff (10, 44) } });
        r.p->runControllersForTest ({ minilab }, {});
        expect (b1 < 1.0e-6f && b1NoVoice && requests (CP::PadTarget::SeqA) == seqA0 + 1
                && ! r.p->isPercLaneRollingForTest (0),
                "B1 (44): no drum, no voice, no roll - one press for STEP SEQ A");
        const int seqB0 = requests (CP::PadTarget::SeqB), perc0 = requests (CP::PadTarget::Perc);
        const int playStop0 = requests (CP::PadTarget::PercPlayStop);
        bool freeSilent = true;
        for (const int freeNote : { 48, 49, 50, 51 })   // 22.26: B4 is PERC's STOP/PLAY; B5-B8 stay free
        {
            r.block ({ { 0, juce::MidiMessage::noteOn (10, freeNote, (juce::uint8) 127) } });
            freeSilent = freeSilent && peak() < 1.0e-6f && noVoice();
            r.block ({ { 0, juce::MidiMessage::noteOff (10, freeNote) } });
        }
        r.p->runControllersForTest ({ minilab }, {});
        expect (freeSilent && requests (CP::PadTarget::SeqA) == seqA0 + 1
                && requests (CP::PadTarget::SeqB) == seqB0 && requests (CP::PadTarget::Perc) == perc0
                && requests (CP::PadTarget::PercPlayStop) == playStop0,
                "Free pads B5-B8 (48-51): nothing at all");
        r.block ({ { 0, juce::MidiMessage::noteOn (10, 47, (juce::uint8) 127) } });
        const float b4 = peak();
        const bool b4NoVoice = noVoice();
        r.block ({ { 0, juce::MidiMessage::noteOff (10, 47) } });
        r.p->runControllersForTest ({ minilab }, {});
        expect (b4 < 1.0e-6f && b4NoVoice && requests (CP::PadTarget::PercPlayStop) == playStop0 + 1
                && requests (CP::PadTarget::Perc) == perc0 && requests (CP::PadTarget::SeqA) == seqA0 + 1,
                "B4 (47): no drum, no voice - one press for PERC's STOP/PLAY, none for another target (22.26)");
        r.block ({ { 0, juce::MidiMessage::noteOn (10, 45, (juce::uint8) 127) }, { 64, juce::MidiMessage::noteOn (10, 46, (juce::uint8) 127) },
                   { 128, juce::MidiMessage::noteOn (10, 46, (juce::uint8) 127) } });
        r.block ({ { 0, juce::MidiMessage::noteOff (10, 45) }, { 0, juce::MidiMessage::noteOff (10, 46) } });
        r.p->runControllersForTest ({ minilab }, {});
        expect (requests (CP::PadTarget::SeqB) == seqB0 + 1 && requests (CP::PadTarget::Perc) == perc0 + 2,
                "B2 once, B3 twice in one block: every press counted");
        r.run (0.05);
        r.block ({ { 0, juce::MidiMessage::noteOn (10, 36, (juce::uint8) 127) } });
        const float a1 = peak();
        r.block ({ { 0, juce::MidiMessage::noteOff (10, 36) } });
        expect (a1 > 1.0e-3f, "Bank A: pad A1 (36) drums as before");
        r.run (0.05);
        {
            CP::Profile old = minilab;   // an AppData copy from before 22.7
            old.pads.clear();
            old.minilab3Leds = false;
            r.p->runControllersForTest ({ old }, {});
            r.block ({ { 0, juce::MidiMessage::noteOn (10, 44, (juce::uint8) 127) } });
            const float oldB1 = peak();
            r.block ({ { 0, juce::MidiMessage::noteOff (10, 44) } });
            r.p->runControllersForTest ({ old }, {});
            expect (oldB1 > 1.0e-3f && requests (CP::PadTarget::SeqA) == seqA0 + 1,
                    "Old profile (no pads): bank B drums lanes 1-8 as before");
            r.p->runControllersForTest ({ minilab }, {});
            r.run (0.05);
        }
        {
            // Pads declared but no drum channel: no function pads - the note plays the synth as before.
            CP::Profile noDrum = minilab;
            noDrum.drumChannel = 0;
            r.p->runControllersForTest ({ noDrum }, {});
            r.block ({ { 0, juce::MidiMessage::noteOn (10, 44, (juce::uint8) 127) } });
            const bool synth = r.p->layerKeysDown (false) == 1;
            r.block ({ { 0, juce::MidiMessage::noteOff (10, 44) } });
            r.p->runControllersForTest ({ noDrum }, {});
            expect (synth && requests (CP::PadTarget::SeqA) == seqA0 + 1, "pads with drumChannel 0: bank B as before (the synth), no press");
            r.run (0.3);

            // "padMap": "note" with pads: a lane whose NOTE is 46 is not hit from bank B; 36 still drums.
            CP::Profile byNote = minilab;
            byNote.padByNote = true;
            r.p->runControllersForTest ({ byNote }, {});
            const float note1 = r.p->getAPVTS().getRawParameterValue (ID::percNote (1))->load();
            setParam (*r.p, ID::percNote (1), 47.0f);
            r.block ({ { 0, juce::MidiMessage::noteOn (10, 47, (juce::uint8) 127) } });
            const float b4 = peak();
            const bool b4NoVoice = noVoice();
            r.block ({ { 0, juce::MidiMessage::noteOff (10, 47) } });
            r.run (0.05);
            setParam (*r.p, ID::percNote (1), 36.0f);
            r.block ({ { 0, juce::MidiMessage::noteOn (10, 36, (juce::uint8) 127) } });
            const float a = peak();
            r.block ({ { 0, juce::MidiMessage::noteOff (10, 36) } });
            setParam (*r.p, ID::percNote (1), note1);
            expect (b4 < 1.0e-6f && b4NoVoice && a > 1.0e-3f, "padMap note + pads: bank-B note 47 silent even with a lane on it; 36 drums");
            r.p->runControllersForTest ({ minilab }, {});
            r.run (0.05);
        }

        // The state each pad shows (and steps on from).
        auto stateOf = [&] (CP::PadTarget t) { return r.p->getFunctionPadState (t); };
        const juce::String bp (Modules::kLayerBPrefix);
        setParam (*r.p, ID::seqOn, 1.0f);
        setParam (*r.p, bp + ID::seqOn, 1.0f);
        r.p->stopSeqLatch();
        expect (stateOf (CP::PadTarget::SeqA) == PS::Stopped, "STEP SEQ A on, standing: stopped (dim white)");
        r.p->setSeqRecordArmed (0, true);
        expect (stateOf (CP::PadTarget::SeqA) == PS::Recording, "write cursor in A: recording (red)");
        r.p->setSeqRecordArmed (0, false);
        r.p->startSeqLatch (0, 48);
        r.p->startSeqLatch (1, 52);
        expect (stateOf (CP::PadTarget::SeqA) == PS::Playing && stateOf (CP::PadTarget::SeqB) == PS::Playing,
                "latched: playing (blue)");
        r.p->stopSeqLatch (0);
        expect (stateOf (CP::PadTarget::SeqA) == PS::Stopped && r.p->getSeqResumeRoot (0) == 48
                && r.p->getSeqLatchRoot (1) == 52 && ! r.p->isPercHeld(),
                "per-lane stop: A stops, its root (48) remembered; B and PERC keep running");
        r.p->startSeqLatch (0, 48);
        r.p->stopSeqLatch (1);
        expect (stateOf (CP::PadTarget::SeqB) == PS::Stopped && ! r.p->isSeqLatched (1) && r.p->getSeqResumeRoot (1) == 52
                && r.p->getSeqLatchRoot (0) == 48,
                "per-lane stop of B: B unlatched, its root (52) remembered; A keeps running");
        r.p->startSeqLatch (1, 53);
        r.p->stopSeqLatch();
        expect (! r.p->isSeqLatched (0) && ! r.p->isSeqLatched (1) && r.p->getSeqResumeRoot (0) == 48 && r.p->getSeqResumeRoot (1) == 53,
                "stop all: both lanes unlatched, each keeps its root (48, 53)");
        setParam (*r.p, bp + ID::seqOn, 0.0f);
        expect (stateOf (CP::PadTarget::SeqB) == PS::Off, "STEP SEQ B switched off: off (dark)");
        expect (stateOf (CP::PadTarget::Perc) == PS::Playing, "PERC on, not held: playing");
        r.p->holdPerc (true);
        expect (stateOf (CP::PadTarget::Perc) == PS::Stopped, "PERC STOP latch: stopped");
        r.p->setPercRecordingForTest (true);
        expect (stateOf (CP::PadTarget::Perc) == PS::Recording, "PERC live recording: recording");
        r.p->setPercRecordingForTest (false);
        expect (stateOf (CP::PadTarget::Perc) == PS::Playing, "recording ended: PERC runs on");
        r.set (ID::percOn, 0.0f);
        expect (stateOf (CP::PadTarget::Perc) == PS::Off, "PERC switched off: off");

        r.p->stopSeqLatch();
        setParam (*r.p, ID::seqOn, 0.0f);
        r.p->setPercKitForTest (nullptr);
    }

    // Story 22.3: the pads play PERC. The profile field and the pad -> lane map (pure); the drum
    // channel leaves the synth and fires lanes through the processor (hit, held, off, bank B, two
    // hits in a block, an old profile, LANE follows); velocity and rolls on PercSequencer itself,
    // where levels and onsets can be measured exactly.
    // Story 22.14: HOLD replaces the auto-play drone. The drone is standalone-only and the rig is
    // no standalone (that would touch the player's AppData), so the gate is lifted by the seam.
    void holdChecks()
    {
        using namespace Parameters;
        std::cout << "HOLD (22.14): nothing but the switch starts the drone" << std::endl;
        {
            Rig r;
            r.p->allowDroneForTest();
            r.run (0.1);
            expect (! r.p->isHoldOn() && ! r.p->isDroneSounding(), "after RESET: HOLD off, no drone");
            setParam (*r.p, ID::oscOn (1), 0.0f); setParam (*r.p, ID::oscOn (2), 0.0f); setParam (*r.p, ID::oscOn (3), 0.0f);
            r.run (0.05);
            setParam (*r.p, ID::oscOn (1), 1.0f);
            r.run (0.05);
            expect (! r.p->isHoldOn() && ! r.p->isDroneSounding(), "a generator switched on starts no drone");
            r.set (ID::layerFocus, 1.0f); r.run (0.05);
            r.set (ID::layerFocus, 0.0f); r.run (0.05);
            expect (! r.p->isDroneSounding(), "a layer switch starts no drone");

            r.p->setHold (true);
            r.block();
            expect (r.p->isDroneSounding(), "HOLD on: the drone sounds");
            expect (r.p->layerKeysDown (false) >= 1 && r.p->layerKeysDown (true) == 0, "...on A, the edited layer");
            r.set (ID::layerFocus, 1.0f); r.run (0.05);
            expect (r.p->isHoldOn() && r.p->isDroneSounding(), "layer switch with HOLD on: HOLD stays, the drone sounds");
            expect (r.p->layerKeysDown (true) >= 1 && r.p->layerKeysDown (false) == 0, "...now on B only (released on A)");
            r.set (ID::layerFocus, 0.0f); r.run (0.05);
            expect (r.p->layerKeysDown (false) >= 1 && r.p->layerKeysDown (true) == 0, "switched back: on A only (released on B)");

            // 22.15: HOLD holds the played key. A key with HOLD on keeps HOLD on, sounds, and stays
            // past its release; the next key takes over; HOLD off releases it; the drone then
            // plays the last key instead of C4.
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 64, 0.8f) } });
            expect (r.p->isHoldOn(), "a played key keeps HOLD on (22.15)");
            r.block ({ { 0, juce::MidiMessage::noteOff (1, 64) } });
            r.run (0.05);
            expect (r.p->layerKeysDown (false) == 1 && r.p->isDroneSounding(),
                    "...the key sounds on past its release, the C4 drone stepped aside (one key down)");
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 67, 0.8f) } });
            r.block ({ { 0, juce::MidiMessage::noteOff (1, 67) } });
            r.run (0.05);
            expect (r.p->layerKeysDown (false) == 1, "the next key takes over: still one held note");
            r.p->setHold (false);
            r.run (0.05);
            expect (! r.p->isDroneSounding() && r.p->layerKeysDown (false) == 0, "HOLD off: the held key is released");
            r.p->setHold (true);
            r.run (0.05);
            expect (r.p->isDroneSounding() && r.p->layerKeysDown (false) == 1 && r.p->getNoteRatio (false) > 1.4f,
                    "HOLD on again: the drone plays the last key (G4, not C4)");
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 64, 0.8f) } });
            r.block ({ { 0, juce::MidiMessage::noteOff (1, 64) } });
            r.set (ID::layerFocus, 1.0f); r.run (0.05);
            expect (r.p->layerKeysDown (false) == 0 && r.p->layerKeysDown (true) == 1,
                    "layer switch with a held key: released on A, the drone holds it on B");
            r.set (ID::layerFocus, 0.0f); r.run (0.05);
            r.p->setHold (false);
            r.run (0.05);
            expect (! r.p->isDroneSounding() && r.p->layerKeysDown (false) == 0 && r.p->layerKeysDown (true) == 0,
                    "HOLD off: nothing held on either layer");

            // 22.15 review: a panic on channel 1 ends the held key - the drone takes over again.
            r.p->setHold (true);
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 65, 0.8f) } });
            r.block ({ { 0, juce::MidiMessage::noteOff (1, 65) } });
            r.block ({ { 0, juce::MidiMessage::allNotesOff (1) } });
            r.run (0.05);
            expect (r.p->isHoldOn() && r.p->layerKeysDown (false) == 1, "All-Notes-Off ends the held key; HOLD on, the drone holds F4 again");
            // The same key again restarts on one voice, not two.
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 65, 0.8f) } });
            r.block ({ { 0, juce::MidiMessage::noteOff (1, 65) } });
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 65, 0.8f) } });
            r.block ({ { 0, juce::MidiMessage::noteOff (1, 65) } });
            r.run (0.05);
            expect (r.p->layerKeysDown (false) == 1, "the held key played again: still one voice");
            r.p->setHold (false);
            r.run (0.05);
            expect (r.p->layerKeysDown (false) == 0, "...and HOLD off releases it");

            // 22.16: HOLD holds a chord - the keys down together; a key after all were let go
            // starts a new one; a key added while others are down joins the chord.
            r.p->setHold (true);
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 60, 0.8f) }, { 0, juce::MidiMessage::noteOn (1, 64, 0.8f) }, { 0, juce::MidiMessage::noteOn (1, 67, 0.8f) } });
            r.block ({ { 0, juce::MidiMessage::noteOff (1, 60) }, { 0, juce::MidiMessage::noteOff (1, 64) }, { 0, juce::MidiMessage::noteOff (1, 67) } });
            r.run (0.05);
            expect (r.p->isHoldOn() && r.p->layerKeysDown (false) == 3, "22.16: a played chord is held - three voices past the release");
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 62, 0.8f) } });
            r.block ({ { 0, juce::MidiMessage::noteOff (1, 62) } });
            r.run (0.05);
            expect (r.p->layerKeysDown (false) == 1, "a key after the chord was let go replaces it (one voice)");
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 57, 0.8f) } });
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 60, 0.8f) } });
            r.block ({ { 0, juce::MidiMessage::noteOff (1, 57) } });
            r.block ({ { 0, juce::MidiMessage::noteOff (1, 60) } });
            r.run (0.05);
            expect (r.p->layerKeysDown (false) == 2, "a key added while another is down joins the chord (two voices)");
            r.p->setHold (false);
            r.run (0.05);
            expect (r.p->layerKeysDown (false) == 0, "HOLD off releases the whole chord");
            r.p->setHold (true);
            r.run (0.05);
            expect (r.p->isDroneSounding() && r.p->layerKeysDown (false) == 2, "HOLD on again: the drone plays the last chord (A3 + C4)");
            r.set (ID::layerFocus, 1.0f); r.run (0.05);
            expect (r.p->layerKeysDown (true) == 2 && r.p->layerKeysDown (false) == 0, "layer switch: the drone chord moves to B");
            r.set (ID::layerFocus, 0.0f); r.run (0.05);
            r.p->setHold (false);
            r.run (0.05);
            expect (r.p->layerKeysDown (false) == 0, "...and HOLD off ends it");

            // 22.16 review: a held chord through a panic, a doubled note-on, an agent note.
            r.p->setHold (true);
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 60, 0.8f) }, { 0, juce::MidiMessage::noteOn (1, 67, 0.8f) } });
            r.block ({ { 0, juce::MidiMessage::noteOff (1, 60) }, { 0, juce::MidiMessage::noteOff (1, 67) } });
            r.block ({ { 0, juce::MidiMessage::allNotesOff (1) } });
            r.run (0.05);
            expect (r.p->layerKeysDown (false) == 2, "All-Notes-Off ends a held chord; the drone takes over with it (two voices)");
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 62, 0.8f) }, { 0, juce::MidiMessage::noteOn (1, 62, 0.8f) } });
            r.block ({ { 0, juce::MidiMessage::noteOff (1, 62) } });
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 65, 0.8f) } });
            r.block ({ { 0, juce::MidiMessage::noteOff (1, 65) } });
            r.run (0.05);
            expect (r.p->layerKeysDown (false) == 1, "a doubled note-on does not glue the next key to the chord (F4 replaces D4)");
            r.p->setHold (false);
            r.run (0.05);

            {   // FREQ display per layer without SPLIT: B edited moves B only, A+B moves both
                r.set (ID::layerFocus, 1.0f); r.run (0.02);
                r.block ({ { 0, juce::MidiMessage::noteOn (1, 72, 0.8f) } });
                const float a1 = r.p->getNoteRatio (false), b1 = r.p->getNoteRatio (true);
                r.block ({ { 0, juce::MidiMessage::noteOff (1, 72) } });
                r.set (ID::layerFocus, 2.0f); r.run (0.02);
                r.block ({ { 0, juce::MidiMessage::noteOn (1, 72, 0.8f) } });
                const float a2 = r.p->getNoteRatio (false), b2 = r.p->getNoteRatio (true);
                r.block ({ { 0, juce::MidiMessage::noteOff (1, 72) } });
                r.set (ID::layerFocus, 0.0f); r.run (0.05);
                expect (std::abs (a1 - 1.0f) < 1.0e-4f && std::abs (b1 - 2.0f) < 1.0e-3f
                            && std::abs (a2 - 2.0f) < 1.0e-3f && std::abs (b2 - 2.0f) < 1.0e-3f
                            && std::abs (r.p->getNoteRatio (false) - 1.0f) < 1.0e-4f && std::abs (r.p->getNoteRatio (true) - 1.0f) < 1.0e-4f,
                        "FREQ display: B edited - a key shows on B only; A+B - on both; released - both at base");
            }
            // 22.18: with SPLIT on, HOLD has a side each - left (below the split) on B, right on A.
            r.set (ID::layerMode, 2.0f); r.set (ID::splitNote, 60.0f); r.run (0.05);
            {   // FREQ display per layer: a key on B's side moves B's FREQ knobs, not A's (2026-12-10)
                const float ra0 = r.p->getNoteRatio (false);
                r.block ({ { 0, juce::MidiMessage::noteOn (1, 48, 0.8f) } });
                const float ra = r.p->getNoteRatio (false), rb = r.p->getNoteRatio (true);
                r.block ({ { 0, juce::MidiMessage::noteOff (1, 48) } });
                r.run (0.05);
                expect (std::abs (ra0 - 1.0f) < 1.0e-4f, "HOLD off after a kept key: the FREQ display is back at base");
                expect (std::abs (ra - 1.0f) < 1.0e-4f && std::abs (rb - 0.5f) < 1.0e-3f,
                        "SPLIT: a key left of the split shows on B's FREQ only (B 0.5, A stays 1.0)");
                expect (std::abs (r.p->getNoteRatio (true) - 1.0f) < 1.0e-4f, "...and B's display is back at base after its release");
                // A key held on A's side does not freeze B's display: B's release settles B alone.
                r.block ({ { 0, juce::MidiMessage::noteOn (1, 72, 0.8f) } });
                r.block ({ { 0, juce::MidiMessage::noteOn (1, 48, 0.8f) } });
                r.block ({ { 0, juce::MidiMessage::noteOff (1, 48) } });
                const float rbA = r.p->getNoteRatio (true), raA = r.p->getNoteRatio (false);
                r.block ({ { 0, juce::MidiMessage::noteOff (1, 72) } });
                r.run (0.05);
                expect (std::abs (rbA - 1.0f) < 1.0e-4f && std::abs (raA - 2.0f) < 1.0e-3f,
                        "SPLIT: B's key released while A's is held - B back at base, A still shows its key");
            }
            r.p->setHoldLeft (true);
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 48, 0.8f) }, { 0, juce::MidiMessage::noteOn (1, 52, 0.8f) } });
            r.block ({ { 0, juce::MidiMessage::noteOff (1, 48) }, { 0, juce::MidiMessage::noteOff (1, 52) } });
            r.run (0.05);
            expect (r.p->isHoldLeftOn() && ! r.p->isHoldOn() && r.p->layerKeysDown (true) == 2 && r.p->layerKeysDown (false) == 0,
                    "22.18: SPLIT, left HOLD: a chord left of the split is held on B, nothing on A");
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 67, 0.8f) } });
            r.block ({ { 0, juce::MidiMessage::noteOff (1, 67) } });
            r.run (0.05);
            expect (r.p->layerKeysDown (true) == 2 && r.p->layerKeysDown (false) == 0,
                    "a key right of the split does not touch the left chord, and is not held (right HOLD off)");
            r.p->setHold (true);
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 72, 0.8f) } });
            r.block ({ { 0, juce::MidiMessage::noteOff (1, 72) } });
            r.run (0.05);
            expect (r.p->layerKeysDown (true) == 2 && r.p->layerKeysDown (false) == 1, "right HOLD: the key right of the split is held on A, the left chord stays");
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 45, 0.8f) } });
            r.block ({ { 0, juce::MidiMessage::noteOff (1, 45) } });
            r.run (0.05);
            expect (r.p->layerKeysDown (true) == 1 && r.p->layerKeysDown (false) == 1, "a new key left replaces only the left chord");
            r.p->setHoldLeft (false);
            r.run (0.05);
            expect (r.p->layerKeysDown (true) == 0 && r.p->layerKeysDown (false) == 1, "left HOLD off releases the left side only");
            r.p->setHoldLeft (true);
            r.run (0.05);
            expect (r.p->layerKeysDown (true) == 1 && r.p->layerKeysDown (false) == 1, "left HOLD on again: its drone plays the last left key on B");
            {   // the drone shows on its own layer; a key on the other side leaves it alone
                const float ra45 = std::pow (2.0f, -15.0f / 12.0f);   // A2 (45) vs C4
                expect (std::abs (r.p->getNoteRatio (true) - ra45) < 1.0e-3f, "HOLD B's drone (A2) shows on B's FREQ display");
                r.p->setHold (false); r.run (0.05);   // A's kept key goes; A's display back at base
                r.block ({ { 0, juce::MidiMessage::noteOn (1, 76, 0.8f) } });
                r.block ({ { 0, juce::MidiMessage::noteOff (1, 76) } });
                r.run (0.05);
                expect (std::abs (r.p->getNoteRatio (true) - ra45) < 1.0e-3f && std::abs (r.p->getNoteRatio (false) - 1.0f) < 1.0e-4f,
                        "a key tapped on A's side leaves B's drone display alone; A back at base");
                r.p->setHold (true);   // as the following checks expect (A's side held: none now)
                r.run (0.05);
            }
            r.set (ID::layerMode, 0.0f); r.run (0.05);
            expect (! r.p->isHoldLeftOn() && r.p->layerKeysDown (true) == 0, "SPLIT off ends the left HOLD");
            r.p->setHoldLeft (true);
            expect (! r.p->isHoldLeftOn(), "...and without SPLIT there is no left HOLD to switch on");
            r.p->setHold (false);
            r.run (0.05);
            expect (r.p->layerKeysDown (false) == 0 && r.p->layerKeysDown (true) == 0, "both HOLDs off: nothing sounds");

            // 22.18 review: HOLD A stays on A while B is edited; a step preview and a panic reach
            // HOLD B; a key released after the split moved still belongs to its side.
            r.set (ID::layerMode, 2.0f); r.set (ID::splitNote, 60.0f); r.run (0.05);
            r.p->setHold (true);
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 72, 0.8f) } });
            r.block ({ { 0, juce::MidiMessage::noteOff (1, 72) } });
            r.set (ID::layerFocus, 1.0f); r.run (0.05);
            expect (r.p->layerKeysDown (false) == 1 && r.p->layerKeysDown (true) == 0, "SPLIT: HOLD A's key stays on A while B is edited");
            r.p->setHold (false); r.run (0.05);
            r.p->setHold (true); r.run (0.05);
            expect (r.p->layerKeysDown (false) == 1 && r.p->layerKeysDown (true) == 0, "...and HOLD A's drone plays on A, not on the edited B");
            r.set (ID::layerFocus, 0.0f); r.p->setHold (false); r.run (0.05);
            r.p->setHoldLeft (true);
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 48, 0.8f) }, { 0, juce::MidiMessage::noteOn (1, 52, 0.8f) } });
            r.block ({ { 0, juce::MidiMessage::noteOff (1, 48) }, { 0, juce::MidiMessage::noteOff (1, 52) } });
            r.block ({ { 0, juce::MidiMessage::allNotesOff (1) } });
            r.run (0.05);
            expect (r.p->isHoldLeftOn() && r.p->layerKeysDown (true) == 2, "a panic ends HOLD B's held chord; its drone takes over with it");
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 50, 0.8f) } });
            r.set (ID::splitNote, 40.0f); r.run (0.02);
            r.block ({ { 0, juce::MidiMessage::noteOff (1, 50) } });
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 36, 0.8f) } });
            r.block ({ { 0, juce::MidiMessage::noteOff (1, 36) } });
            r.run (0.05);
            expect (r.p->layerKeysDown (true) == 1 && r.p->layerKeysDown (false) == 0,
                    "split moved while a left key was down: its release still frees the side, the next left key starts a new chord");
            r.set (ID::splitNote, 60.0f);
            r.block ({ { 0, juce::MidiMessage::noteOn (SynthyProcessor::kAuditionChannel, 62, 0.8f) } });
            r.block ({ { 0, juce::MidiMessage::noteOff (SynthyProcessor::kAuditionChannel, 62) } });
            r.run (0.05);
            expect (! r.p->isHoldLeftOn() && r.p->layerKeysDown (true) == 0, "a step preview ends HOLD B too");
            r.set (ID::layerMode, 0.0f); r.run (0.05);

            // 22.15 review: a figure started by a played key ends HOLD (the key no longer does).
            r.set (ID::seqOn, 1.0f);
            r.p->setHold (true);
            r.block();
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 48, 0.8f) } });
            r.run (0.05);
            expect (! r.p->isHoldOn(), "a STEP SEQ figure started by a key ends HOLD");
            r.block ({ { 0, juce::MidiMessage::noteOff (1, 48) } });
            r.p->stopSeqLatch();
            r.set (ID::seqOn, 0.0f);
            r.run (0.1);

            r.p->setHold (true);
            r.block();
            r.block ({ { 0, juce::MidiMessage::noteOn (SynthyProcessor::kAuditionChannel, 62, 0.8f) } });
            expect (! r.p->isHoldOn(), "a step preview ends HOLD");
            r.block ({ { 0, juce::MidiMessage::noteOff (SynthyProcessor::kAuditionChannel, 62) } });
            expect (! r.p->isDroneSounding(), "...and the drone is released");
            r.run (0.05);

            r.p->setHold (true);
            r.block();
            r.set (ID::keyboardOn, 0.0f);
            r.block();
            expect (! r.p->isHoldOn(), "KEYBOARD switched off ends HOLD");
            r.block();
            expect (! r.p->isDroneSounding(), "...and the drone is released");
            r.set (ID::keyboardOn, 1.0f);
            r.run (0.05);

            r.p->setHold (true);
            r.p->resetToDefault();
            r.run (0.05);
            expect (r.p->isHoldOn() && r.p->isDroneSounding(), "RESET keeps HOLD on (and the drone)");
            r.p->randomize();
            r.run (0.05);
            expect (r.p->isHoldOn(), "RANDOM keeps HOLD on");
            r.p->setHold (false);
            r.p->resetToDefault();
            r.run (0.05);

            const auto demo = juce::File::getCurrentWorkingDirectory().getChildFile ("DemoPresets/Matrix Demo.jass");
            if (! demo.existsAsFile()) { expect (false, "DemoPresets/Matrix Demo.jass found (run from the repo root)"); return; }
            const auto tmp = juce::File::createTempFile (".jass");
            demo.copyFileTo (tmp);
            PresetIO::loadPreset (r.p->getAPVTS(), tmp, PresetIO::LoadScope::Whole);
            r.run (0.1);
            expect (! r.p->isHoldOn() && ! r.p->isDroneSounding(), "preset load with HOLD off: no drone");
            r.p->setHold (true);
            r.block();
            PresetIO::loadPreset (r.p->getAPVTS(), tmp, PresetIO::LoadScope::Whole);
            r.run (0.1);
            expect (! r.p->isSeqLatched() && r.p->isHoldOn() && r.p->isDroneSounding() && r.p->layerKeysDown (false) >= 1,
                    "preset load (no STEP SEQ latch) keeps HOLD on, the drone plays the new patch");
            // 22.15 review: a held key through a load - its voice dies, the drone takes over on it.
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 67, 0.8f) } });
            r.block ({ { 0, juce::MidiMessage::noteOff (1, 67) } });
            PresetIO::loadPreset (r.p->getAPVTS(), tmp, PresetIO::LoadScope::Whole);
            r.run (0.1);
            expect (r.p->isHoldOn() && r.p->layerKeysDown (false) == 1 && r.p->layerKeysDown (true) == 0,
                    "a held key through a preset load: HOLD on, one voice (the drone on that key)");
            // 22.16 review: a chord held on B through a load that keeps B (kill 2): no voice hangs.
            r.set (ID::layerFocus, 1.0f); r.run (0.05);
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 57, 0.8f) }, { 0, juce::MidiMessage::noteOn (1, 69, 0.8f) } });
            r.block ({ { 0, juce::MidiMessage::noteOff (1, 57) }, { 0, juce::MidiMessage::noteOff (1, 69) } });
            r.run (0.05);
            PresetIO::loadPreset (r.p->getAPVTS(), tmp, PresetIO::LoadScope::KeepLayerB);
            r.run (0.1);
            expect (r.p->isHoldOn() && r.p->layerKeysDown (true) == 2,
                    "a chord held on B through a load that keeps B: two voices (the drone), none left hanging");
            r.p->setHold (false);
            r.run (0.05);
            r.set (ID::layerFocus, 0.0f); r.run (0.05);
            r.p->setHold (true);
            r.run (0.05);
            tmp.deleteFile();

            r.p->startSeqLatch (0, 48);
            expect (! r.p->isHoldOn(), "a started STEP SEQ figure ends HOLD");
            r.set (ID::karplusOn, 1.0f);
            r.p->pluckString();
            expect (! r.p->isHoldOn(), "PLUCK under a latched figure: HOLD stays off (no C4 under the figure)");
            r.p->stopSeqLatch();
            r.run (0.05);

            // A preset whose STEP SEQ latches a figure on load ends HOLD (the figure plays the patch)
            // (maintainer 2026-12-10, spec 22.14 decision 4).
            const auto daf = juce::File::getCurrentWorkingDirectory().getChildFile ("DemoPresets/DAF Beat.jass");
            if (! daf.existsAsFile()) { expect (false, "DemoPresets/DAF Beat.jass found (run from the repo root)"); return; }
            const auto tmpDaf = juce::File::createTempFile (".jass");
            daf.copyFileTo (tmpDaf);
            r.p->setHold (true);
            r.block();
            PresetIO::loadPreset (r.p->getAPVTS(), tmpDaf, PresetIO::LoadScope::Whole);
            r.run (0.1);
            expect (r.p->isSeqLatched() && ! r.p->isHoldOn() && ! r.p->isDroneSounding(),
                    "preset load with a STEP SEQ latch: HOLD goes off, no C4 under the figure");
            tmpDaf.deleteFile();
            r.p->stopSeqLatch();
            r.p->resetToDefault();
            r.run (0.05);

            r.set (ID::karplusOn, 0.0f);
            r.p->pluckString();
            expect (! r.p->isHoldOn(), "PLUCK (SPACE) with STRING off: HOLD stays off");
            r.set (ID::karplusOn, 1.0f);
            r.p->pluckString();
            r.block();
            expect (r.p->isHoldOn() && r.p->isDroneSounding(), "PLUCK with nothing held and STRING on: HOLD on, a voice for the pluck");
        }
        {   // 22.14 review (maybe-false): the FIRST pluck with HOLD off starts the drone and must be
            // heard - the request is served in the very block whose drone onset skips the pluck.
            // STRING alone, so the string is all there is to hear.
            Rig r; r.p->allowDroneForTest();
            for (int i = 1; i <= 3; ++i) setParam (*r.p, ID::oscOn (i), 0.0f);
            r.set (ID::karplusOn, 1.0f);
            r.run (0.1);
            auto peakOver = [&r] (double seconds)
            {
                float pk = 0.0f;
                for (int i = 0; i < (int) (seconds * kSampleRate / kBlock); ++i) { r.block(); pk = juce::jmax (pk, r.buf.getMagnitude (0, kBlock)); }
                return pk;
            };
            const float before = peakOver (0.05);
            r.p->pluckString();
            const float first = peakOver (0.1);
            r.run (1.0);
            r.p->pluckString();
            const float second = peakOver (0.1);
            std::cout << "        first pluck peak " << first << ", second " << second << std::endl;
            expect (r.p->isHoldOn() && r.p->isDroneSounding(), "PLUCK, HOLD off: HOLD on with its drone");
            expect (before < 1.0e-6f && first > 1.0e-3f && first > second * 0.25f,
                    "PLUCK with HOLD off: the first pluck sounds (STRING alone, first 100 ms)");
            r.p->setHold (false);
        }
        {
            Rig r;   // no seam: the host path
            r.p->setHold (true);
            r.run (0.05);
            expect (! r.p->isDroneSounding(), "not standalone: HOLD never sounds a drone");
            r.p->setHold (false);
            r.set (ID::karplusOn, 1.0f);
            r.p->pluckString();
            expect (! r.p->isHoldOn(), "not standalone: PLUCK sets no hidden HOLD");
        }
    }

    void padChecks()
    {
        using namespace Parameters;
        using CP = ControllerProfiles;
        using PE = PercSequencer::PadEvent;
        std::cout << "Pads play PERC (22.3)" << std::endl;

        // --- profile + mapping ---------------------------------------------------------------
        std::vector<CP::Profile> shipped;
        for (int i = 0; i < ControllerProfileFiles::namedResourceListSize; ++i)
        {
            int size = 0;
            const char* data = ControllerProfileFiles::getNamedResource (ControllerProfileFiles::namedResourceList[i], size);
            CP::Profile p;
            if (data != nullptr && CP::parseText (juce::String::fromUTF8 (data, size), "?", nullptr, p))
                shipped.push_back (p);
        }
        bool allTen = shipped.size() >= 2;
        const CP::Profile* minilab = nullptr;
        for (const auto& p : shipped)
        {
            allTen = allTen && p.drumChannel == 10;
            if (p.name == "MiniLab 3") minilab = &p;
        }
        expect (allTen && minilab != nullptr, "both factory profiles carry drumChannel 10");
        if (minilab == nullptr)
            return;
        const CP::Profile* generic = nullptr;
        for (const auto& p : shipped)
            if (p.name == CP::kGenericName) generic = &p;
        expect (generic != nullptr && generic->padByNote && ! minilab->padByNote,
                "padMap: the Generic (GM) profile maps pads by NOTE, the MiniLab 3 by position");
        auto parseMap = [] (const char* json) { CP::Profile p; p.padByNote = true; return CP::parseText (json, "T", nullptr, p) && p.padByNote; };
        expect (! parseMap (R"({ "name": "T", "controls": [] })") && parseMap (R"({ "name": "T", "padMap": "note", "controls": [] })")
                && ! parseMap (R"({ "name": "T", "padMap": "position", "controls": [] })") && ! parseMap (R"({ "name": "T", "padMap": "sound", "controls": [] })"),
                "padMap: missing / position / an unknown word = position, note = by NOTE");
        {
            const int notes[] { 36, 38, 42, 46, 39, 37, 45, 38 };
            auto noteOf = [&notes] (int l) { return notes[l]; };
            expect (CP::padLaneByNote (38, 8, noteOf) == 1 && CP::padLaneByNote (37, 8, noteOf) == 5
                    && CP::padLaneByNote (40, 8, noteOf) == -1 && CP::padLaneByNote (35, 8, noteOf) == -1,
                    "pads by NOTE: 38 the snare lane (the first of two), 37 lane 6, 40 and 35 none");
        }
        auto parseDrum = [] (const char* json) { CP::Profile p; p.drumChannel = -1; return CP::parseText (json, "T", nullptr, p) ? p.drumChannel : -99; };
        expect (parseDrum (R"({ "name": "T", "controls": [] })") == 0, "a profile without drumChannel has none (an old AppData copy)");
        expect (parseDrum (R"({ "name": "T", "drumChannel": 10, "controls": [] })") == 10
                && parseDrum (R"({ "name": "T", "drumChannel": 0, "controls": [] })") == 0
                && parseDrum (R"({ "name": "T", "drumChannel": 13, "controls": [] })") == 0
                && parseDrum (R"({ "name": "T", "drumChannel": "ten", "controls": [] })") == 0,
                "drumChannel: 10 read; 0, a reserved channel (13) or a word = none, the profile still loads");
        expect (CP::padLane (36) == 0 && CP::padLane (43) == 7 && CP::padLane (44) == 0 && CP::padLane (46) == 2
                && CP::padLane (51) == 7 && CP::padLane (35) == -1 && CP::padLane (52) == -1,
                "pads by position: 36-43 and 44-51 are lanes 1-8, other notes none");

        // A synthetic kit: one short burst per key 35..50 (200 samples of 0.5), so each hit is an
        // isolated burst whose height is its level.
        std::vector<SampleZone> zs;
        for (int k = 35; k <= 50; ++k)
        {
            SampleZone z;
            z.data[0].assign (200, 0.5f);
            z.rootKey = k; z.loKey = k; z.hiKey = k;
            zs.push_back (std::move (z));
        }
        const SampleSet kit ("PadKit", std::move (zs), true);

        // --- the processor path ----------------------------------------------------------------
        {
            Rig r;   // hosted (no profile picked): the GM drum channel 10
            r.p->setPercKitForTest (&kit);
            r.p->getPatterns().perc.clear();   // nothing from the sequencer, only the pads
            r.set (ID::percOn, 1.0f);
            auto peak = [&] { return r.buf.getMagnitude (0, kBlock); };
            auto rms  = [&] { return r.buf.getRMSLevel (0, 0, kBlock); };
            expect (r.p->getDrumChannel() == 10, "in a DAW (no profile) the pads' channel is GM's 10");
            r.run (0.05);
            r.block();
            expect (peak() < 1.0e-6f, "no input: silence");

            r.block ({ { 0, juce::MidiMessage::noteOn (10, 36, (juce::uint8) 127) } });
            const float hit = peak();
            const bool noVoice = r.p->layerKeysDown (false) == 0 && r.p->layerKeysDown (true) == 0;
            r.block ({ { 0, juce::MidiMessage::noteOff (10, 36) } });
            expect (hit > 1.0e-3f, "Hit: a channel-10 pad note sounds its PERC lane");
            expect (noVoice, "Synth: the same note starts no voice in either layer");
            r.run (0.05);

            r.p->holdPerc (true);
            r.block ({ { 0, juce::MidiMessage::noteOn (10, 38, (juce::uint8) 127) } });
            const float held = peak();
            r.block ({ { 0, juce::MidiMessage::noteOff (10, 38) } });
            r.p->holdPerc (false);
            expect (held > 1.0e-3f, "Held: under PERC's STOP latch the pad still sounds");
            r.run (0.05);

            // Two pads in one block: lane 1 alone, then lanes 1 + 2 together.
            r.block ({ { 0, juce::MidiMessage::noteOn (10, 36, (juce::uint8) 127) } });
            const float one = rms();
            r.block ({ { 0, juce::MidiMessage::noteOff (10, 36) } });
            r.run (0.05);
            r.block ({ { 0, juce::MidiMessage::noteOn (10, 36, (juce::uint8) 127) }, { 0, juce::MidiMessage::noteOn (10, 37, (juce::uint8) 127) } });
            const float two = rms();
            r.block ({ { 0, juce::MidiMessage::noteOff (10, 36) }, { 0, juce::MidiMessage::noteOff (10, 37) } });
            expect (two > one * 1.5f, "Flam: two pads in one block both sound");
            r.run (0.05);

            r.set (ID::percOn, 0.0f);
            r.block ({ { 0, juce::MidiMessage::noteOn (10, 36, (juce::uint8) 127) } });
            const float off = peak();
            const bool offNoVoice = r.p->layerKeysDown (false) == 0;
            r.block ({ { 0, juce::MidiMessage::noteOff (10, 36) } });
            expect (off < 1.0e-6f && offNoVoice, "Off: PERC switched off - the pad plays nothing, not the synth either");
            r.set (ID::percOn, 1.0f);
            r.run (0.05);

            // Bank B and pad 8: LANE follows the last hit (the controller poll writes it).
            setParam (*r.p, ID::percLane, 1.0f);
            r.block ({ { 0, juce::MidiMessage::noteOn (10, 46, (juce::uint8) 127) } });
            const float bankB = peak();
            r.block ({ { 0, juce::MidiMessage::noteOff (10, 46) } });
            r.p->runControllersForTest ({ *minilab }, {});
            r.device = 0;   // 22.20: from here the pads are device 0's, through its profile
            expect (bankB > 1.0e-3f && juce::roundToInt (r.p->getAPVTS().getRawParameterValue (ID::percLane)->load()) == 3,
                    "Bank B: pad 3 (note 46) sounds and selects LANE 3");
            r.block ({ { 0, juce::MidiMessage::noteOn (10, 43, (juce::uint8) 127) } });
            r.block ({ { 0, juce::MidiMessage::noteOff (10, 43) } });
            r.p->runControllersForTest ({ *minilab }, {});
            expect (juce::roundToInt (r.p->getAPVTS().getRawParameterValue (ID::percLane)->load()) == 8, "Pad 8 (note 43) selects LANE 8");
            r.run (0.05);

            // Through the real MIDI path: velocity, a roll from poly pressure, a note-on with
            // velocity 0 as the release, a drum-channel note outside the pads, a key beside a pad.
            r.block ({ { 0, juce::MidiMessage::noteOn (10, 36, (juce::uint8) 127) } });
            const float full = peak();
            r.block ({ { 0, juce::MidiMessage::noteOff (10, 36) } });
            r.run (0.05);
            r.block ({ { 0, juce::MidiMessage::noteOn (10, 36, (juce::uint8) 32) } });
            const float quiet = peak();
            r.block ({ { 0, juce::MidiMessage::noteOff (10, 36) } });
            expect (full > 1.0e-3f && std::abs (quiet / full - 32.0f / 127.0f) < 0.01f, "MIDI path: velocity 32 plays at about 32/127 of a 127 hit");
            r.run (0.05);
            r.block ({ { 0, juce::MidiMessage::noteOn (10, 36, (juce::uint8) 100) }, { 10, juce::MidiMessage::aftertouchChange (10, 36, 80) } });
            r.run (0.2);
            const bool rolled = r.p->isPercLaneRollingForTest (0);
            r.block ({ { 0, juce::MidiMessage (0x99, 36, 0) } });   // note-on with velocity 0 = release
            expect (rolled && ! r.p->isPercLaneRollingForTest (0), "MIDI path: poly pressure 80 rolls, a note-on with velocity 0 ends it");
            r.run (0.05);
            r.block ({ { 0, juce::MidiMessage::noteOn (10, 60, (juce::uint8) 127) } });
            const float outside = peak();
            const bool outsideNoVoice = r.p->layerKeysDown (false) == 0 && r.p->layerKeysDown (true) == 0;
            r.block ({ { 0, juce::MidiMessage::noteOff (10, 60) } });
            expect (outside < 1.0e-6f && outsideNoVoice, "a channel-10 note outside the pads (60): no PERC, no voice in either layer");
            r.block ({ { 0, juce::MidiMessage::noteOn (10, 36, (juce::uint8) 127) }, { 0, juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100) } });
            const bool keyPlays = r.p->layerKeysDown (false) == 1;
            r.block ({ { 0, juce::MidiMessage::noteOff (10, 36) }, { 0, juce::MidiMessage::noteOff (1, 60) } });
            expect (keyPlays, "a key on channel 1 in the same block as a pad still starts a layer-A voice");
            r.run (0.3);

            // An AppData profile from before 22.3: no drum channel, the pads play the synth as before.
            CP::Profile old;
            CP::parseText (R"({ "name": "Old", "controls": [] })", "Old", nullptr, old);
            r.p->runControllersForTest ({ old }, {});
            r.block ({ { 0, juce::MidiMessage::noteOn (10, 36, (juce::uint8) 127) } });
            const bool synthPlays = r.p->layerKeysDown (false) == 1;
            r.block ({ { 0, juce::MidiMessage::noteOff (10, 36) } });
            expect (r.p->getDrumChannel() == 0 && synthPlays, "Old profile (no drumChannel): a channel-10 note plays the synth");
            r.p->runControllersForTest ({ *minilab }, {});
            expect (r.p->getDrumChannel() == 10, "the MiniLab 3 profile picked: channel 10 again");
            r.run (0.3);

            // The Generic (GM) profile: a note fires the lane whose NOTE it is.
            if (generic != nullptr)
            {
                r.p->runControllersForTest ({ *generic }, {});
                auto laneShown = [&r] { return juce::roundToInt (r.p->getAPVTS().getRawParameterValue (ID::percLane)->load()); };
                r.block ({ { 0, juce::MidiMessage::noteOn (10, 38, (juce::uint8) 127) } });
                const float snare = peak();
                r.block ({ { 0, juce::MidiMessage::noteOff (10, 38) } });
                r.p->runControllersForTest ({ *generic }, {});
                expect (snare > 1.0e-3f && laneShown() == 2, "Generic: note 38 plays the snare lane (2), not lane 3");
                r.run (0.05);
                r.block ({ { 0, juce::MidiMessage::noteOn (10, 40, (juce::uint8) 127) } });
                const float none = peak();
                r.block ({ { 0, juce::MidiMessage::noteOff (10, 40) } });
                expect (none < 1.0e-6f && r.p->layerKeysDown (false) == 0, "Generic: note 40 (no lane has it) is swallowed, no synth");
                // NOTE turned while the pad rolls: its release still ends the roll of the lane it hit.
                r.block ({ { 0, juce::MidiMessage::noteOn (10, 38, (juce::uint8) 100) }, { 10, juce::MidiMessage::aftertouchChange (10, 38, 80) } });
                r.run (0.1);
                const bool rolling = r.p->isPercLaneRollingForTest (1);
                setParam (*r.p, ID::percNote (2), 50.0f);
                r.block ({ { 0, juce::MidiMessage::noteOff (10, 38) } });
                expect (rolling && ! r.p->isPercLaneRollingForTest (1), "Generic: NOTE changed under a rolling pad, the release still ends its roll");
                setParam (*r.p, ID::percNote (2), 38.0f);
                r.p->runControllersForTest ({ *minilab }, {});
                r.run (0.3);
            }
            r.p->setPercKitForTest (nullptr);
            r.set (ID::percOn, 0.0f);
        }

        functionPadChecks (shipped, *minilab, kit);

        // --- velocity and rolls on PercSequencer ------------------------------------------------
        struct Ev { int at; PE kind; int lane, value; };
        auto render = [&] (PercSequencer& s, int samples, std::vector<Ev> evs)
        {
            std::vector<float> out;
            juce::AudioBuffer<float> buf (2, kBlock);
            for (int start = 0; start < samples; start += kBlock)
            {
                for (const auto& e : evs)
                    if (e.at >= start && e.at < start + kBlock)
                        s.addPadEvent (e.at - start, e.kind, e.lane, e.value);
                buf.clear();
                s.processBlock (buf, kBlock);
                for (int i = 0; i < kBlock; ++i) out.push_back (buf.getSample (0, i));
            }
            return out;
        };
        struct Burst { int at; float height; };
        auto bursts = [] (const std::vector<float>& x)
        {
            std::vector<Burst> b;
            for (size_t i = 0; i < x.size(); ++i)
                if (std::abs (x[i]) > 1.0e-6f && (i == 0 || std::abs (x[i - 1]) <= 1.0e-6f))
                    b.push_back ({ (int) i, std::abs (x[i + 10 < x.size() ? i + 10 : i]) });
            return b;
        };
        auto makeSeq = [&] (bool running)
        {
            auto s = std::make_unique<PercSequencer>();
            s->prepare (kSampleRate);
            s->setSource (&kit);
            s->padsLive = true;
            s->enabled = running;
            s->length = 16;
            s->stepSeconds = 0.05;   // 2400 samples
            return s;
        };
        const int interval = (int) (kSampleRate * 0.05);
        {
            auto s = makeSeq (false);
            const auto loud = bursts (render (*s, 4 * kBlock, { { 0, PE::Hit, 0, 127 } }));
            const auto soft = bursts (render (*s, 4 * kBlock, { { 0, PE::Hit, 0, 32 } }));
            expect (loud.size() == 1 && soft.size() == 1 && std::abs (soft[0].height / loud[0].height - 32.0f / 127.0f) < 1.0e-3f,
                    "Soft: velocity 32 plays at 32/127 of the lane's level (about a quarter)");
        }
        {
            auto s = makeSeq (false);   // standing: the repeats count from the roll's start
            const auto b = bursts (render (*s, 12 * interval,
                                           { { 0, PE::Hit, 0, 100 }, { 10, PE::Pressure, 0, 80 },
                                             { 5 * interval + 100, PE::Release, 0, 0 } }));
            bool spaced = b.size() == 6;
            for (size_t i = 1; spaced && i < b.size(); ++i)
                spaced = b[i].at == 10 + (int) i * interval;
            expect (spaced, "Roll (standing): pressure 80 repeats the hit every step from the roll's start until release");
            expect (b.size() >= 2 && std::abs (b[1].height / b[0].height - 80.0f / 100.0f) < 1.0e-3f,
                    "Roll: the first hit keeps its velocity, a repeat plays at the pressure (80/127)");
        }
        {
            auto s = makeSeq (false);
            const auto b = bursts (render (*s, 4 * interval, { { 0, PE::Hit, 1, 100 }, { 10, PE::Pressure, 1, PercSequencer::kRollOn - 1 } }));
            expect (b.size() == 1 && ! s->isRolling (1), "No roll: pressure just below kRollOn stays a single hit");
        }
        {
            auto s = makeSeq (false);   // hysteresis: rolls from kRollOn, keeps rolling down to kRollOff, stops below
            render (*s, kBlock, { { 0, PE::Hit, 2, 100 }, { 10, PE::Pressure, 2, PercSequencer::kRollOn },
                                  { 20, PE::Pressure, 2, PercSequencer::kRollOff } });
            const bool still = s->isRolling (2);
            render (*s, kBlock, { { 0, PE::Pressure, 2, PercSequencer::kRollOff - 1 } });
            expect (still && ! s->isRolling (2), "Roll hysteresis: on at kRollOn, still at kRollOff, off below it");
        }
        {
            auto s = makeSeq (true);    // running: the repeats land on the step grid
            const int start = 1000;
            const auto b = bursts (render (*s, 6 * interval - kBlock,   // steps 1..5 (step 6 = 14400 not reached)
                                           { { start, PE::Hit, 0, 100 }, { start + 10, PE::Pressure, 0, 80 } }));
            bool onGrid = b.size() >= 4 && b[0].at == start;
            for (size_t i = 1; onGrid && i < b.size(); ++i)
                onGrid = b[i].at % interval == 0;
            expect (onGrid && b.size() == 6, "Roll (running): the repeats land on PERC's steps");
            render (*s, kBlock, { { 0, PE::Release, 0, 0 } });
            expect (! s->isRolling (0), "Roll: the pad's release ends it");
        }
        {
            auto s = makeSeq (false);
            s->padsLive = false;
            const auto b = bursts (render (*s, 4 * kBlock, { { 0, PE::Hit, 0, 127 }, { 10, PE::Pressure, 0, 100 } }));
            expect (b.empty() && ! s->isRolling (0), "PERC off: a pad event plays nothing and starts no roll");
        }
        {
            auto s = makeSeq (true);    // a rolled lane with its own steps: each step once, at the sequencer's level
            for (int st = 0; st < 16; ++st) s->on[0][(size_t) st] = 127;
            const auto b = bursts (render (*s, 6 * interval - kBlock, { { 1000, PE::Hit, 0, 127 }, { 1010, PE::Pressure, 0, 80 } }));
            bool once = b.size() == 7 && b[1].at == 1000;   // steps 0..5 + the hit
            for (size_t i = 0; once && i < b.size(); ++i)
                if (i != 1)
                    once = b[i].at == (int) (i == 0 ? 0 : i - 1) * interval && std::abs (b[i].height - b[1].height) < 1.0e-5f;
            expect (once, "a rolled lane with its own steps fires each step once, at the sequencer's level");
        }
        {
            auto s = makeSeq (true);    // the pattern stops mid-roll: the pulse keeps its spacing
            const auto first = bursts (render (*s, 5000, { { 1000, PE::Hit, 0, 100 }, { 1010, PE::Pressure, 0, 80 } }));
            s->enabled = false;
            const auto then = bursts (render (*s, 5000, {}));   // continues at sample 5120
            expect (first.size() == 3 && first[2].at == 2 * interval && then.size() == 2
                    && then[0].at == 3 * interval - 5120 && then[1].at == 4 * interval - 5120,
                    "the pattern stopped mid-roll: the repeats keep one step apart");
        }
        {
            auto s = makeSeq (true);    // a roll starting just before a step: no flam on that step
            const auto b = bursts (render (*s, 3 * interval - kBlock, { { interval - 100, PE::Hit, 0, 100 }, { interval - 90, PE::Pressure, 0, 80 } }));
            expect (b.size() == 2 && b[0].at == interval - 100 && b[1].at == 2 * interval,
                    "a grid repeat less than half a step after the hit is skipped (no flam)");
        }

        //------------------------------------------------------------------------------------------
        // Story 22.10: live recording. On PercSequencer: quantisation, overdub, rolls, suppression,
        // VEL; then the processor path and the persistence of the velocities.
        std::cout << "PERC live recording (22.10)" << std::endl;
        using Hit = PercSequencer::RecordedHit;
        // Like `render`, plus what the processor does after each block: the recorded hits go into
        // the grid (here the sequencer's own copy) and are collected.
        auto renderRec = [&] (PercSequencer& s, int samples, std::vector<Ev> evs, std::vector<Hit>& got)
        {
            std::vector<float> out;
            juce::AudioBuffer<float> buf (2, kBlock);
            for (int start = 0; start < samples; start += kBlock)
            {
                for (const auto& e : evs)
                    if (e.at >= start && e.at < start + kBlock)
                        s.addPadEvent (e.at - start, e.kind, e.lane, e.value);
                buf.clear();
                s.processBlock (buf, kBlock);
                for (int i = 0; i < s.recordedCount(); ++i)
                {
                    const auto h = s.recordedAt (i);
                    s.on[h.lane][(size_t) h.step] = h.velocity;
                    got.push_back (h);
                }
                for (int i = 0; i < kBlock; ++i) out.push_back (buf.getSample (0, i));
            }
            return out;
        };
        auto recSeq = [&] { auto s = makeSeq (true); s->recording = true; return s; };
        auto one = [] (const std::vector<Hit>& got, int lane, int step, int vel)
        {
            return got.size() == 1 && got[0].lane == lane && got[0].step == step && got[0].velocity == vel;
        };
        {
            auto s = recSeq();
            std::vector<Hit> got;
            renderRec (*s, 5 * interval, { { 4 * interval + interval / 10, PE::Hit, 0, 90 } }, got);
            expect (one (got, 0, 4, 90) && s->on[0][4] == 90, "Hit on time: 10 % into step 5 sets lane 1 step 5 (velocity 90)");
        }
        {
            auto s = recSeq();
            std::vector<Hit> got;
            const auto b = bursts (renderRec (*s, 6 * interval, { { 4 * interval + interval * 7 / 10, PE::Hit, 0, 127 } }, got));
            expect (one (got, 0, 5, 127), "Hit late: 70 % into step 5 sets step 6");
            expect (b.size() == 1 && b[0].at == 4 * interval + interval * 7 / 10,
                    "the late hit sounds at once and not again on step 6 in that pass");
            const auto again = bursts (render (*s, 16 * interval, {}));   // continues at 6 * interval: step 6 next comes at 16 + 5
            const int used = (6 * interval + kBlock - 1) / kBlock * kBlock;   // renderRec ran whole blocks
            expect (again.size() == 1 && again[0].at == (16 + 5) * interval - used,
                    "the next pass plays the recorded step 6");
        }
        {
            auto s = recSeq();
            std::vector<Hit> got;
            renderRec (*s, 16 * interval + kBlock, { { 15 * interval + interval * 7 / 10, PE::Hit, 2, 100 } }, got);
            expect (one (got, 2, 0, 100), "Wrap: 70 % into the last step (LEN 16) sets step 1");
        }
        {
            auto s = recSeq();
            s->on[0][4] = 127;
            std::vector<Hit> got;
            renderRec (*s, 5 * interval, { { 4 * interval + 300, PE::Hit, 2, 64 } }, got);
            expect (one (got, 2, 4, 64) && s->on[0][4] == 127 && s->on[2][4] == 64, "Overdub: a hit on step 5 sets its own lane, lane 1 stays");
        }
        {
            auto s = recSeq();   // held over steps 5-8, the pressure rising
            std::vector<Hit> got;
            renderRec (*s, 8 * interval, { { 4 * interval + 100, PE::Hit, 0, 100 }, { 4 * interval + 110, PE::Pressure, 0, 60 },
                                           { 5 * interval + interval / 2, PE::Pressure, 0, 90 },
                                           { 6 * interval + interval / 2, PE::Pressure, 0, 110 },
                                           { 7 * interval + 100, PE::Release, 0, 0 } }, got);
            const bool ok = got.size() == 4
                         && got[0].step == 4 && got[0].velocity == 100 && got[1].step == 5 && got[1].velocity == 60
                         && got[2].step == 6 && got[2].velocity == 90  && got[3].step == 7 && got[3].velocity == 110;
            expect (ok, "Roll: a pad rolling over steps 5-8 sets 5, 6, 7, 8, each at the strength of its repeat");
        }
        {
            auto s = makeSeq (true);   // not recording
            std::vector<Hit> got;
            renderRec (*s, 2 * interval, { { 100, PE::Hit, 0, 127 } }, got);
            auto st = makeSeq (false);  // recording, but the pattern stands
            st->recording = true;
            renderRec (*st, 2 * interval, { { 100, PE::Hit, 0, 127 } }, got);
            expect (got.empty(), "no recording, or the pattern standing: a hit writes nothing");
        }
        {
            // A start delay (PERC joining a running figure): the pattern has not begun, so every hit
            // belongs to step 1 - fired there unless the hit came within half a step of it.
            auto s = recSeq();
            s->setStartDelay (2 * interval);
            std::vector<Hit> got;
            const auto b = bursts (renderRec (*s, 3 * interval, { { 100, PE::Hit, 0, 90 } }, got));
            expect (one (got, 0, 0, 90) && b.size() == 2 && b[0].at == 100 && b[1].at == 2 * interval,
                    "start delay, a hit long before step 1: lands on step 1, which still fires");
            auto t = recSeq();
            t->setStartDelay (2 * interval);
            std::vector<Hit> got2;
            const auto b2 = bursts (renderRec (*t, 3 * interval, { { 2 * interval - 500, PE::Hit, 0, 90 } }, got2));
            expect (one (got2, 0, 0, 90) && b2.size() == 1 && b2[0].at == 2 * interval - 500,
                    "start delay, a hit within half a step of step 1: lands on it, not fired twice");
        }
        {
            auto level = [&] (bool vel, std::uint8_t stored)
            {
                auto s = makeSeq (true);
                s->useVelocity = vel;
                s->on[0][0] = stored;
                const auto b = bursts (render (*s, kBlock, {}));
                return b.empty() ? 0.0f : b[0].height;
            };
            const float full = level (false, 127);
            expect (full > 0.0f && std::abs (level (true, 40) / full - 40.0f / 127.0f) < 1.0e-3f,
                    "VEL on: a step stored at 40 plays at 40/127");
            expect (level (false, 40) == full && level (true, 127) == full, "VEL off: every step full; a full-strength step is full either way");
        }

        // --- the store and its persistence ------------------------------------------------------
        {
            PercPattern pat;
            pat.set (0, 2, true);
            expect (pat.velocity (0, 2) == 127 && pat.laneVelString (0, 4).isEmpty(), "a click sets full strength; a lane of full hits writes no Vel");
            pat.setVelocity (0, 3, 64);
            expect (pat.laneVelString (0, 4) == "00007F40", "Vel: two hex digits per step, rest 00");
            pat.markClean();
            pat.set (0, 3, false);
            pat.set (0, 3, true);
            const bool clickedFull = pat.velocity (0, 3) == 127;
            pat.restoreBaseline();
            expect (clickedFull && pat.velocity (0, 3) == 64, "a recorded step clicked off and on is full; the module reset (as loaded) brings back 64");
        }
        {
            Rig src;
            src.p->getPatterns().perc.clear();
            src.p->getPatterns().perc.setVelocity (0, 3, 40);
            src.p->getPatterns().perc.set (1, 0, true);
            src.set (ID::percVel, 1.0f);
            const auto json = juce::JSON::toString (PresetIO::toVar (src.p->getAPVTS(), "vel"), false, 12);
            auto v = juce::JSON::parse (json);
            auto* lanes = v["Instrument"]["Perc"]["Lanes"].getArray();
            const bool written = lanes != nullptr && lanes->size() == 8 && (*lanes)[0]["Vel"].toString().startsWith ("00000028")
                              && (*lanes)[1]["Vel"].isVoid();
            expect (written, "preset: Vel only on the lane with a softer hit");
            Rig dst;
            PresetIO::applyVar (dst.p->getAPVTS(), juce::JSON::parse (json));
            auto& d = dst.p->getPatterns().perc;
            expect (d.velocity (0, 3) == 40 && d.velocity (1, 0) == 127 && dst.p->getAPVTS().getRawParameterValue (ID::percVel)->load() > 0.5f,
                    "preset save -> load: the recorded strengths and VEL come back");
            if (lanes != nullptr)
                if (auto* o = (*lanes)[0].getDynamicObject()) o->removeProperty ("Vel");
            Rig old;
            PresetIO::applyVar (old.p->getAPVTS(), v);
            expect (old.p->getPatterns().perc.velocity (0, 3) == 127, "a preset without Vel: every hit full");
            Rig fresh;
            expect (fresh.p->getAPVTS().getRawParameterValue (ID::percVel)->load() < 0.5f, "VELOCITY defaults off");
            juce::MemoryBlock mb;
            src.p->getStateInformation (mb);
            Rig viaState;
            viaState.p->setStateInformation (mb.getData(), (int) mb.getSize());
            expect (viaState.p->getPatterns().perc.velocity (0, 3) == 40 && viaState.p->getPatterns().perc.velocity (1, 0) == 127,
                    "DAW state get -> set: the strengths come back");
        }

        // --- the processor path -----------------------------------------------------------------
        {
            Rig r;
            r.p->setPercKitForTest (&kit);
            auto& pat = r.p->getPatterns().perc;
            pat.clear();
            r.set (ID::percOn, 1.0f);
            expect (! r.p->setPercRecording (true) && ! r.p->isPercRecording(), "in a DAW live recording is refused");
            r.p->setPercRecordingForTest (true);
            r.run (0.05);
            const auto rev = pat.revision.load();
            r.block ({ { 0, juce::MidiMessage::noteOn (10, 38, (juce::uint8) 80) } });
            r.block ({ { 0, juce::MidiMessage::noteOff (10, 38) } });
            int found = 0, vel = 0;
            for (int st = 0; st < 16; ++st)
                if (pat.get (2, st)) { ++found; vel = pat.velocity (2, st); }   // note 38 = pad 3 = lane 3 (by position)
            expect (found == 1 && vel == 80 && pat.revision.load() != rev, "processor: a pad hit while recording lands in the grid at its velocity");
            r.p->holdPerc (true);
            expect (! r.p->isPercRecording(), "STOP ends the recording");
            r.p->setPercRecordingForTest (true);
            expect (! r.p->isPercHeld(), "recording releases the STOP latch");
            r.set (ID::percOn, 0.0f);
            r.block();
            expect (! r.p->isPercRecording(), "PERC switched off ends the recording");
            r.p->setPercKitForTest (nullptr);
            r.p->holdPerc (false);
        }
    }
}

namespace
{
    // Story 22.12: factory profiles update themselves. The pure decision per matrix row, the sidecar
    // parse, and a seed run on a temp folder with the real shipped files.
    void factorySeedChecks()
    {
        using CP = ControllerProfiles;
        using SA = CP::SeedAction;
        std::cout << "Factory profile update (22.12)" << std::endl;
        const juce::String ml ("MiniLab 3.json");
        const juce::uint64 old226 = 0xad3d209615c5ad5dull;   // MiniLab 3.json as shipped by 22.6
        const juce::uint64 shipped = 0x1111ull, edited = 0x2222ull, recorded = 0x3333ull;

        expect (CP::seedAction (false, 0, shipped, ml, 0) == SA::Write, "fresh: a missing file is written");
        expect (CP::seedAction (true, old226, shipped, ml, 0) == SA::Write, "old unedited: a 22.6 copy is replaced");
        expect (CP::seedAction (true, recorded, shipped, ml, recorded) == SA::Write, "recorded unedited: replaced when the factory changed");
        expect (CP::seedAction (true, shipped, shipped, ml, shipped) == SA::Current, "recorded unedited: untouched when the factory is the same");
        expect (CP::seedAction (true, edited, shipped, ml, recorded) == SA::Keep, "edited: kept");
        expect (CP::seedAction (true, old226, shipped, ml, recorded) == SA::Keep, "with a record, an older factory layout put back on purpose is kept");
        expect (CP::seedAction (true, old226, shipped, "Generic (GM).json", 0) == SA::Keep, "a MiniLab version is no factory version of another file");
        expect (CP::seedAction (true, old226, shipped, "My Keys.json", 0) == SA::Keep, "own profile name: no factory versions");
        const char lf[] = "{\n  \"name\": \"x\"\n}\n", crlf[] = "{\r\n  \"name\": \"x\"\r\n}\r\n";
        expect (CP::contentHash (lf, sizeof (lf) - 1) == CP::contentHash (crlf, sizeof (crlf) - 1), "CRLF: the same hash as LF");
        const char bom[] = "\xEF\xBB\xBF{\n  \"name\": \"x\"\n}\n", bare[] = "{\n  \"name\": \"x\"\n}", extra[] = "{\n  \"name\": \"x\"\n}\n\n  \n";
        expect (CP::contentHash (bom, sizeof (bom) - 1) == CP::contentHash (lf, sizeof (lf) - 1), "a leading UTF-8 BOM does not count");
        expect (CP::contentHash (bare, sizeof (bare) - 1) == CP::contentHash (lf, sizeof (lf) - 1)
                && CP::contentHash (extra, sizeof (extra) - 1) == CP::contentHash (lf, sizeof (lf) - 1), "a trailing newline added or removed does not count");
        // The rule: every embedded factory file's hash is in the historical list (a factory JSON
        // changed without appending its hash to isHistoricalFactoryHash fails here).
        for (int i = 0; i < ControllerProfileFiles::namedResourceListSize; ++i)
        {
            int n = 0;
            const char* d = ControllerProfileFiles::getNamedResource (ControllerProfileFiles::namedResourceList[i], n);
            const juce::String fn (ControllerProfileFiles::getNamedResourceOriginalFilename (ControllerProfileFiles::namedResourceList[i]));
            expect (d != nullptr && CP::isHistoricalFactoryHash (fn, CP::contentHash (d, (size_t) n)),
                    ("the shipped " + fn + " is listed in isHistoricalFactoryHash").toRawUTF8());
        }
        expect (CP::parseSidecar ("garbage\n\x01\x02\nzzzzzzzzzzzzzzzz\tMiniLab 3.json\n").empty(), "sidecar garbage: no record");
        const auto rec = CP::parseSidecar ("00000000deadbeef\tMiniLab 3.json\r\n");
        expect (rec.size() == 1 && rec.count (ml) == 1 && rec.at (ml) == 0xdeadbeefull, "sidecar: a record parses (CRLF too)");
        expect (CP::parseSidecar (CP::sidecarText (rec)) == rec, "sidecar: written text reads back");

        // --- a seed run on a temp folder ----------------------------------------------------------
        auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getNonexistentChildFile ("jass-seed-test", "");
        dir.createDirectory();
        int size = 0;
        const char* shippedData = nullptr;
        for (int i = 0; i < ControllerProfileFiles::namedResourceListSize; ++i)
            if (juce::String (ControllerProfileFiles::getNamedResourceOriginalFilename (ControllerProfileFiles::namedResourceList[i])) == ml)
                shippedData = ControllerProfileFiles::getNamedResource (ControllerProfileFiles::namedResourceList[i], size);
        const juce::String shippedText = shippedData != nullptr ? juce::String::fromUTF8 (shippedData, size) : juce::String();
        auto file = dir.getChildFile (ml);
        auto contentIs = [&] (const juce::String& t) { return file.loadFileAsString().removeCharacters ("\r") == t.removeCharacters ("\r"); };

        CP::seedFactoryProfiles (dir);
        expect (contentIs (shippedText) && dir.getChildFile ("Generic (GM).json").existsAsFile()
                && dir.getChildFile (CP::kSidecarName).existsAsFile(), "seed: fresh folder gets both files and the sidecar");

        // A copy JASS wrote (recorded) is replaced, an edited one kept, an own profile untouched.
        const juce::String edit = shippedText.replace ("\"MiniLab 3\"", "\"MiniLab 3\" ", false);
        file.replaceWithText (edit);
        auto own = dir.getChildFile ("My Keys.json");
        own.replaceWithText ("{ \"name\": \"My Keys\" }");
        CP::seedFactoryProfiles (dir);
        expect (contentIs (edit), "seed: an edited copy is kept");
        expect (own.loadFileAsString() == "{ \"name\": \"My Keys\" }", "seed: an own profile is untouched");

        // The shipped content saved with CRLF or with LF counts as unedited and equals the shipped
        // file: not rewritten (its modification time stays).
        const juce::Time past (2001, 0, 1, 12, 0);
        for (const char* eol : { "\r\n", "\n" })
        {
            file.replaceWithText (shippedText.removeCharacters ("\r"), false, false, eol);
            file.setLastModificationTime (past);
            CP::seedFactoryProfiles (dir);
            expect (contentIs (shippedText) && file.getLastModificationTime() == past,
                    juce::String (eol).length() == 2 ? "seed: the shipped content saved with CRLF is not rewritten"
                                                     : "seed: the shipped content saved with LF is not rewritten");
        }

        // A recorded version (the sidecar says JASS wrote it) is replaced by the shipped one.
        const juce::String older = "{ \"name\": \"MiniLab 3\", \"controls\": [] }\n";
        file.replaceWithText (older, false, false, "\n");
        {
            auto r = CP::parseSidecar (dir.getChildFile (CP::kSidecarName).loadFileAsString());
            r[ml] = CP::contentHash (older.toRawUTF8(), older.getNumBytesAsUTF8());
            dir.getChildFile (CP::kSidecarName).replaceWithText (CP::sidecarText (r));
        }
        CP::seedFactoryProfiles (dir);
        expect (contentIs (shippedText), "seed: a recorded factory version is replaced");

        // Sidecar garbage: the copy above would now be kept (no record) - the hash list still works.
        dir.getChildFile (CP::kSidecarName).replaceWithText ("nonsense");
        file.replaceWithText (older, false, false, "\n");
        CP::seedFactoryProfiles (dir);
        expect (contentIs (older), "seed: garbage sidecar = no record, an unknown copy is kept");

        dir.deleteRecursively();
    }
}

namespace
{
    // Story 19.1: the transport. A client on a worker thread talks to a channel on a free loopback
    // port while this (message) thread dispatches; the worker ends the dispatch loop when done, so
    // this runs last in the selftest.
    struct LineClient
    {
        juce::StreamingSocket s;
        std::string buf;
        bool closed = false;
        bool connect (int port) { return s.connect ("127.0.0.1", port, 3000); }
        void send (const std::string& bytes) { s.write (bytes.data(), (int) bytes.size()); }
        // The next reply line, "" after a timeout or when the peer closed (then `closed`).
        juce::String line (int timeoutMs = 3000)
        {
            const auto end = juce::Time::getMillisecondCounter() + (juce::uint32) timeoutMs;
            for (;;)
            {
                if (const auto nl = buf.find ('\n'); nl != std::string::npos)
                {
                    const auto l = buf.substr (0, nl);
                    buf.erase (0, nl + 1);
                    return juce::String::fromUTF8 (l.data(), (int) l.size());
                }
                if (closed || juce::Time::getMillisecondCounter() > end)
                    return {};
                const int ready = s.waitUntilReady (true, 100);
                if (ready < 0) { closed = true; continue; }
                if (ready == 0) continue;
                char tmp[4096];
                const int n = s.read (tmp, (int) sizeof (tmp), false);
                if (n <= 0) { closed = true; continue; }
                buf.append (tmp, (size_t) n);
            }
        }
    };

    void loopbackChecks (Rig& r)
    {
        std::cout << "Control channel transport (19.1, loopback)" << std::endl;
        ControlChannel ch;
        ControlCommands::registerAll (ch, *r.p);
        int port = 47321;
        while (port < 47421 && ! ch.start (port)) ++port;
        if (! ch.isRunning()) { expect (false, "loopback: a free port 47321..47420"); return; }

        auto idOf = [] (const juce::String& line) { return (int) juce::JSON::parse (line)["id"]; };
        bool twoInOne = false, crlf = false, blankSilent = false, busy = false, stillServed = false;
        bool httpClosed = false, httpSilent = false;
        std::atomic<bool> workerDone { false };
        std::thread worker ([&]
        {
            LineClient c;
            if (c.connect (port))
            {
                c.send ("{\"id\":1,\"cmd\":\"app.info\"}\n{\"id\":2,\"cmd\":\"session.status\"}\n");
                const auto a = c.line(), b = c.line();
                twoInOne = idOf (a) == 1 && idOf (b) == 2;
                c.send ("{\"id\":3,\"cmd\":\"session.status\"}\r\n");
                crlf = idOf (c.line()) == 3;
                c.send ("\n   \n{\"id\":4,\"cmd\":\"session.status\"}\n");
                blankSilent = idOf (c.line()) == 4;   // the first reply after the blanks is 4's
                LineClient second;
                if (second.connect (port))
                    busy = second.line().contains ("busy");
                c.send ("{\"id\":5,\"cmd\":\"session.status\"}\n");
                stillServed = idOf (c.line()) == 5;
                c.s.close();
            }
            juce::Thread::sleep (200);   // the channel notices the close and accepts again
            LineClient h;
            if (h.connect (port))
            {
                h.send ("POST / HTTP/1.1\r\nHost: x\r\n\r\n{\"cmd\":\"session.begin\"}\n");
                httpSilent = h.line (2000).isEmpty();
                httpClosed = h.closed;
            }
            workerDone = true;
        });
        // Pumped, not runDispatchLoop + stopDispatchLoop: a posted quit ends message posting for the
        // rest of the process (9.6 - every later callAsync and every timer of the selftest was dead).
        while (! workerDone)
            EditorDriver::pump (5);
        worker.join();
        ch.stop();

        expect (twoInOne, "loopback: two requests in one write -> two replies, in order");
        expect (crlf, "loopback: a CRLF-terminated line works");
        expect (blankSilent, "loopback: blank lines get no reply");
        expect (busy, "loopback: a second concurrent client gets busy");
        expect (stillServed, "loopback: the first client is still served after that");
        expect (httpSilent && httpClosed, "loopback: an HTTP POST -> closed with no reply");
        expect (! r.p->isControlSession(), "loopback: the POST body (session.begin) did not run");
    }

    // Story 19.1: the control channel without a socket - handleLine runs the command right here on
    // the message thread, so the framing, the dispatch and every command can be asserted directly.
    void controlChecks()
    {
        using namespace Parameters;
        std::cout << "Control channel (19.1)" << std::endl;
        Rig r;
        ControlChannel ch;   // after the Rig: destroyed first
        ControlCommands::registerAll (ch, *r.p);
        auto call = [&ch] (const juce::String& line) { return juce::JSON::parse (ch.handleLine (line)); };
        auto okOf = [] (const juce::var& v) { return v["ok"].isBool() && (bool) v["ok"]; };
        auto errHas = [] (const juce::var& v, const char* s)
        {
            const bool hit = v["ok"].isBool() && ! (bool) v["ok"] && v["error"].toString().contains (s);
            if (! hit) std::cerr << "        reply: " << juce::JSON::toString (v, true) << std::endl;
            return hit;
        };
        auto raw = [&r] (const juce::String& id) { return r.p->getAPVTS().getRawParameterValue (id)->load(); };
        auto cmd = [&call] (const juce::String& name, const juce::String& argsJson = "{}")
        { return call ("{\"id\":1,\"cmd\":\"" + name + "\",\"args\":" + argsJson + "}"); };

        // ---- framing / dispatch ----
        expect (errHas (call ("{nope"), "malformed JSON"), "malformed JSON -> error reply");
        expect (errHas (call ("[1,2]"), "one JSON object"), "a JSON array -> error reply");
        expect (errHas (call ("{\"id\":3}"), "missing \"cmd\""), "missing cmd -> error reply");
        {
            const auto v = call ("{\"id\":7,\"cmd\":\"no.such\"}");
            expect (errHas (v, "unknown command") && (int) v["id"] == 7, "unknown command -> error, id echoed");
        }
        expect (errHas (call ("{\"cmd\":\"app.info\",\"args\":[1]}"), "\"args\" must be an object"), "args not an object -> error");
        expect (ch.handleLine ("POST / HTTP/1.1").isEmpty() && ch.handleLine ("GET /x HTTP/1.1").isEmpty(),
                "HTTP request lines -> closed unanswered");
        expect (errHas (call ("Host: 127.0.0.1:7788"), "malformed JSON") && errHas (call ("cmd:app.info"), "malformed JSON"),
                "header-like lines (or a typo) -> a normal malformed-JSON error");
        expect (! ControlChannel::looksLikeHttp ("{\"cmd\":\"app.info\"}") && ! ControlChannel::looksLikeHttp ("not json"),
                "a JSON line / plain garbage is no HTTP line");
        expect (okOf (cmd ("app.info")), "app.info -> ok");

        // ---- command list vs tools/mcp/channel_commands.txt (the MCP bridge's list) ----
        // A command registered here but missing from the list (or listed but gone) fails; the
        // Python selftest compares the same file with jass_mcp.py's tool table.
        {
            const auto listFile = juce::File::getCurrentWorkingDirectory().getChildFile ("tools/mcp/channel_commands.txt");
            if (! listFile.existsAsFile())
                expect (false, "tools/mcp/channel_commands.txt found (run from the repo root)");
            else
            {
                juce::StringArray listed;
                for (auto line : juce::StringArray::fromLines (listFile.loadFileAsString()))
                {
                    line = line.trim();
                    if (line.isEmpty() || line.startsWithChar ('#')) continue;
                    if (line.startsWithChar ('!')) line = line.substring (1);
                    listed.add (line.upToFirstOccurrenceOf (" ", false, false).trim());
                }
                juce::StringArray registered;
                const auto info = cmd ("app.info");   // kept: the array below points into it
                if (const auto* arr = info["result"]["commands"].getArray())
                    for (const auto& v : *arr) registered.add (v.toString());
                juce::StringArray onlyHere, onlyListed;
                for (const auto& n : registered) if (! listed.contains (n)) onlyHere.add (n);
                for (const auto& n : listed)     if (! registered.contains (n)) onlyListed.add (n);
                if (onlyHere.size() > 0)   std::cerr << "        registered, not in channel_commands.txt: " << onlyHere.joinIntoString (", ") << std::endl;
                if (onlyListed.size() > 0) std::cerr << "        in channel_commands.txt, not registered: " << onlyListed.joinIntoString (", ") << std::endl;
                expect (registered.size() > 0 && onlyHere.isEmpty() && onlyListed.isEmpty(),
                        "app.info's command list == tools/mcp/channel_commands.txt");
            }
        }

        // ---- sessions: gating ----
        expect (errHas (cmd ("param.set", R"({"id":"filterCutoff","value":800})"), "session.begin"), "param.set outside a session -> refused");
        expect (errHas (cmd ("pattern.set", R"({"lane":"A","attrs":{"on":"X"}})"), "session.begin"), "pattern.set outside a session -> refused");
        expect (errHas (cmd ("state.set", R"({"base64":"AAAA"})"), "session.begin"), "state.set outside a session -> refused");
        expect (errHas (cmd ("session.end"), "no session"), "session.end without a session -> error");

        setParam (*r.p, ID::filterCutoff, 1234.0f);   // the player's sound before the session
        r.p->getPatterns().steps[0].clear();
        r.p->setCurrentPresetName ("Player");
        r.p->markPresetClean();
        {
            const auto v = cmd ("session.begin");
            expect (okOf (v) && (bool) v["result"]["started"], "session.begin -> started");
            expect (okOf (cmd ("session.begin")) && ! (bool) cmd ("session.begin")["result"]["started"], "a second session.begin keeps the running one");
            expect ((bool) cmd ("session.status")["result"]["active"], "session.status -> active");
        }

        // ---- param.set ----
        {
            const auto v = cmd ("param.set", R"({"id":"filterCutoff","value":1e9})");
            const auto* fc = r.p->getAPVTS().getParameter (ID::filterCutoff);
            expect (okOf (v) && (bool) v["result"]["clamped"] && v["result"].hasProperty ("requested")
                        && std::abs (raw (ID::filterCutoff) - fc->getNormalisableRange().end) < 0.5f,
                    "param.set out of range -> clamped to max, clamp + request reported");
            const auto huge = cmd ("param.set", R"({"id":"filterCutoff","value":1e300})");
            expect (okOf (huge) && (bool) huge["result"]["clamped"] && (double) huge["result"]["requested"] == 1e300
                        && std::abs (raw (ID::filterCutoff) - fc->getNormalisableRange().end) < 0.5f,
                    "param.set 1e300 -> clamped in double, requested = the asked number");
            expect (errHas (cmd ("param.set", R"({"id":"noSuchParam","value":1})"), "unknown parameter"), "param.set unknown id -> error");
            expect (errHas (cmd ("param.set", R"({"id":"filterCutoff","value":"loud"})"), "number"), "param.set text on a knob -> error");
            expect (r.p->isPresetModified(), "param.set marks the preset modified");
        }
        juce::AudioParameterChoice* choice = nullptr;
        juce::AudioParameterInt* intP = nullptr;
        for (auto* ap : r.p->getParameters())
        {
            if (choice == nullptr) if (auto* c = dynamic_cast<juce::AudioParameterChoice*> (ap); c != nullptr && c->choices.size() >= 3) choice = c;
            if (intP == nullptr)   if (auto* i = dynamic_cast<juce::AudioParameterInt*> (ap); i != nullptr && i->getRange().getLength() >= 2) intP = i;
        }
        if (choice != nullptr)
        {
            const auto v = cmd ("param.set", "{\"id\":\"" + choice->paramID + "\",\"value\":\"" + choice->choices[2].toUpperCase() + "\"}");
            expect (okOf (v) && choice->getIndex() == 2, "param.set choice by text (any case) -> that index");
            expect (errHas (cmd ("param.set", "{\"id\":\"" + choice->paramID + "\",\"value\":\"no such choice\"}"), "choices"),
                    "param.set unknown choice text -> error listing the choices");
            expect (errHas (cmd ("param.set", "{\"id\":\"" + choice->paramID + "\",\"value\":1.5}"), "choices"), "param.set fractional choice index -> error");
        }
        else expect (false, "a choice parameter with 3+ choices exists");
        {
            // A choice whose texts are numbers (FILTER SLOPE "12" | "24"): the number is the text,
            // as JSON number or as text; a number no choice spells is still an index, also as text.
            const auto slopeIs = [&] (const char* json, float want)
            { return okOf (cmd ("param.set", json)) && raw (ID::filterSlope) == want; };
            expect (slopeIs (R"({"id":"filterSlope","value":24})", 1.0f),   "param.set SLOPE 24 (number) -> the choice '24'");
            expect (slopeIs (R"({"id":"filterSlope","value":12})", 0.0f),   "param.set SLOPE 12 (number) -> the choice '12', not index 12");
            expect (slopeIs (R"({"id":"filterSlope","value":"24"})", 1.0f), "param.set SLOPE '24' (text) -> the choice '24'");
            expect (slopeIs (R"({"id":"filterSlope","value":0})", 0.0f),    "param.set SLOPE 0 -> index 0");
            expect (slopeIs (R"({"id":"filterSlope","value":"1"})", 1.0f),  "param.set SLOPE '1' (text) -> index 1");
            expect (errHas (cmd ("param.set", R"({"id":"filterSlope","value":36})"), "choices"), "param.set SLOPE 36 -> error listing the choices");
            // 21.15: RATIO's labels are numbers that differ from their indices.
            expect (okOf (cmd ("param.set", R"({"id":"mixRatio","value":4})")) && raw (ID::mixRatio) == 5.0f,
                    "param.set RATIO 4 (number) -> the choice '4', not index 4");
            expect (okOf (cmd ("param.set", R"({"id":"mixRatio","value":"1/2"})")) && raw (ID::mixRatio) == 1.0f,
                    "param.set RATIO '1/2' (text) -> the choice '1/2'");
        }
        {
            expect (okOf (cmd ("param.set", R"({"id":"filterOn","value":"off"})")) && raw (ID::filterOn) < 0.5f
                        && okOf (cmd ("param.set", R"({"id":"filterOn","value":"on"})")) && raw (ID::filterOn) > 0.5f,
                    "param.set switch with \"on\" / \"off\"");
            expect (errHas (cmd ("param.set", R"({"id":"filterOn","value":"maybe"})"), "switch"), "param.set switch with other text -> error");
            expect (errHas (cmd ("param.set", R"({"id":"filterOn","value":0.7})"), "switch"), "param.set switch with 0.7 -> error (same rule as module.enable)");
        }
        if (intP != nullptr)
        {
            const int lo = intP->getRange().getStart();
            const auto v = cmd ("param.set", "{\"id\":\"" + intP->paramID + "\",\"value\":" + juce::String (lo + 1.4) + "}");
            expect (okOf (v) && intP->get() == lo + 1 && v["result"].hasProperty ("requested") && ! (bool) v["result"]["clamped"],
                    "param.set int 1.4 above min -> rounded, requested reported");
        }
        else expect (false, "an int parameter exists");

        // ---- module.enable ----
        {
            const juce::String bOn = juce::String (Modules::kLayerBPrefix) + ID::filterOn;
            const auto v = cmd ("module.enable", R"({"id":"bfilter","on":false})");
            expect (okOf (v) && v["result"]["param"].toString() == bOn && raw (bOn) < 0.5f, "module.enable bfilter -> layer B's FILTER switch");
            expect (errHas (cmd ("module.enable", R"({"id":"bfilter","on":true,"layer":"A"})"), "layer B's"), "module.enable bfilter with layer A -> conflict error");
            expect (errHas (cmd ("module.enable", "{\"id\":\"" + bOn + "\",\"on\":true,\"layer\":\"A\"}"), "layer B's"), "module.enable bfilterOn with layer A -> conflict error");
            expect (errHas (cmd ("module.enable", R"({"id":"perc","on":true,"layer":"B"})"), "no layer B"), "module.enable perc with layer B -> error");
            expect (okOf (cmd ("module.enable", R"({"id":"filter","on":true,"layer":"B"})")) && raw (bOn) > 0.5f, "module.enable filter layer B -> B's switch");
            expect (errHas (cmd ("module.enable", R"({"id":"filter","on":0.5})"), "\"on\""), "module.enable on 0.5 -> error");
            {
                const auto l1 = cmd ("module.enable", R"({"id":"lfo1","on":true})");
                const auto l0 = cmd ("module.enable", R"({"id":"lfo","on":false})");
                expect (okOf (l1) && l1["result"]["param"].toString() == juce::String (ID::lfoOn (1))
                            && okOf (l0) && l0["result"]["param"].toString() == juce::String (ID::lfoOn (1)) && raw (juce::String (ID::lfoOn (1))) < 0.5f,
                        "module.enable lfo1 and lfo -> both LFO 1's switch");
            }
        }

        // ---- pattern.set / get ----
        {
            auto v = cmd ("pattern.set", R"({"lane":"A","attrs":{"on":"X.X","pitch":[0,7,12],"gate":"100 50 100"}})");
            v = cmd ("pattern.get", R"({"lane":"A"})");
            expect (okOf (v) && v["result"]["attrs"]["on"].toString() == "X.X" && v["result"]["attrs"]["pitch"].toString() == "0 7 12"
                        && v["result"]["attrs"]["gate"].toString() == "100 50 100", "pattern.set / get A round trip");
            cmd ("pattern.set", R"({"lane":"A","attrs":{"on":"X"}})");
            v = cmd ("pattern.get", R"({"lane":"A"})");
            expect (v["result"]["attrs"]["on"].toString() == "X" && v["result"]["attrs"]["pitch"].toString() == "0",
                    "pattern.set replaces (attributes not given read empty)");
            expect (errHas (cmd ("pattern.set", R"({"lane":"A","attrs":{"pitch":"0 x 7"}})"), "whole number"), "pattern.set pitch token 'x' -> error");
            expect (errHas (cmd ("pattern.set", R"({"lane":"A","attrs":{"gate":[100,50.5]}})"), "whole number"), "pattern.set gate 50.5 -> error");
            expect (errHas (cmd ("pattern.set", R"({"lane":"A","attrs":{"on":["X"]}})"), "arrays only"), "pattern.set on as an array -> error");
            expect (errHas (cmd ("pattern.set", R"({"lane":"A","attrs":{"lane1":"X"}})"), "unknown attribute"), "pattern.set a perc row on A -> error");
            expect (errHas (cmd ("pattern.set", R"({"lane":"C","attrs":{}})"), "\"lane\""), "pattern.set lane C -> error");
            expect (errHas (cmd ("pattern.set", R"({"lane":"A","attrs":{"on":"XoX"}})"), "only 'X'"), "pattern.set on with 'o' -> error");
            expect (errHas (cmd ("pattern.set", R"({"lane":"perc","attrs":{"lane1":"X-X"}})"), "only 'X'"), "pattern.set perc row with '-' -> error");
            expect (errHas (cmd ("pattern.set", R"({"lane":"perc","attrs":{"vel1":"7F4"}})"), "hex"), "pattern.set vel odd length -> error");
            expect (errHas (cmd ("pattern.set", R"({"lane":"perc","attrs":{"vel1":"7FZZ"}})"), "hex"), "pattern.set vel non-hex -> error");
            expect (errHas (cmd ("pattern.set", R"({"lane":"A","attrs":{"pitch":[0,30]}})"), "-24..24"), "pattern.set pitch 30 -> error naming the range");
            expect (errHas (cmd ("pattern.set", R"({"lane":"A","attrs":{"gate":"100 200"}})"), "5..102"), "pattern.set gate 200 -> error naming the range");

            cmd ("pattern.set", R"({"lane":"perc","attrs":{"lane1":"X...X"}})");
            v = cmd ("pattern.get", R"({"lane":"perc"})");
            expect (v["result"]["attrs"]["lane1"].toString() == "X...X", "pattern.set / get perc round trip");
            cmd ("pattern.set", R"({"lane":"perc","attrs":{"lane2":"X"}})");
            v = cmd ("pattern.get", R"({"lane":"perc"})");
            expect (! v["result"]["attrs"]["lane1"].toString().contains ("X") && v["result"]["attrs"]["lane2"].toString() == "X",
                    "pattern.set perc replaces the whole grid");
        }

        // ---- state ----
        {
            const auto blob = cmd ("state.get")["result"]["base64"].toString();
            const float before = raw (ID::filterCutoff);
            setParam (*r.p, ID::filterCutoff, 300.0f);
            const auto v = cmd ("state.set", "{\"base64\":\"" + blob + "\"}");
            expect (okOf (v) && std::abs (raw (ID::filterCutoff) - before) < 0.5f, "state.get -> state.set restores the state");
            expect (errHas (cmd ("state.set", R"({"base64":"AAAAAAAA"})"), "not a JASS state"), "state.set garbage blob -> error");
            expect (errHas (cmd ("state.set", R"({"base64":""})"), "missing"), "state.set empty -> error");
        }

        // ---- notes / names (no editor in the selftest) ----
        expect (errHas (cmd ("note.on", R"({"note":60.5})"), "whole number"), "note.on 60.5 -> error");
        expect (errHas (cmd ("note.on", R"({"note":1e300})"), "whole number"), "note.on 1e300 -> error (no cast)");
        expect (errHas (cmd ("note.on", R"({"note":60,"velocity":0})"), "velocity"), "note.on velocity 0 -> error");
        r.p->getKeyboardState().noteOn (1, 64, 0.8f);   // the player's own key
        expect (okOf (cmd ("note.on", R"({"note":62})")) && okOf (cmd ("notes.off"))
                    && ! r.p->getKeyboardState().isNoteOn (1, 62) && r.p->getKeyboardState().isNoteOn (1, 64),
                "notes.off -> only the client's notes, the player's key stays down");
        r.p->getKeyboardState().noteOff (1, 64, 0.0f);
        expect (okOf (cmd ("note.on", R"({"note":60})")) && r.p->getKeyboardState().isNoteOn (1, 60), "note.on -> key down on channel 1");
        if (ch.onClientGone) ch.onClientGone();
        expect (! r.p->getKeyboardState().isNoteOn (1, 60), "client gone -> its notes released");
        expect (errHas (cmd ("sampler.wait", R"({"timeout_ms":-1})"), "timeout_ms"), "sampler.wait negative timeout -> error");
        expect (errHas (cmd ("preset.save", R"({"name":"a/b"})"), "no path"), "preset.save with a path -> refused");
        expect (errHas (cmd ("preset.save", R"({"name":".."})"), "no path"), "preset.save '..' -> refused");
        expect (errHas (cmd ("preset.save", R"({"name":"con<1>"})"), "no path"), "preset.save Windows-illegal name -> refused");
        expect (errHas (cmd ("preset.save", R"({"name":"CON"})"), "no path") && errHas (cmd ("preset.save", R"({"name":"nul.txt"})"), "no path")
                    && errHas (cmd ("preset.save", R"({"name":"com1"})"), "no path") && errHas (cmd ("preset.save", R"({"name":"LPT9"})"), "no path"),
                "preset.save Windows device names (CON, nul.txt, com1, LPT9) -> refused");
        {
            const auto v = cmd ("sampler.wait", R"({"timeout_ms":0})");
            expect (okOf (v) && (bool) v["result"]["ready"] && v["result"]["pending"].size() == 0,
                    "sampler.wait timeout 0, nothing pending -> ready, pending []");
        }
        {
            const auto name = "zz-selftest-" + juce::String::toHexString (juce::Random::getSystemRandom().nextInt64());
            const auto file = PresetIO::presetsFolder().getChildFile (name + ".jass");
            file.replaceWithText ("{}");
            expect (errHas (cmd ("preset.save", "{\"name\":\"" + name + "\"}"), "exists"), "preset.save an existing name without overwrite -> refused (before the editor check)");
            file.deleteFile();
        }
        {
            juce::String plainBool;   // a switch that is no module's on/off
            for (auto* ap : r.p->getParameters())
                if (auto* b = dynamic_cast<juce::AudioParameterBool*> (ap))
                    if (! Modules::isModuleEnableParamId (b->paramID) && ! b->paramID.startsWith (Modules::kLayerBPrefix)) { plainBool = b->paramID; break; }
            const std::string what = "module.enable on a switch that is no module's (" + plainBool.toStdString() + ") -> unknown module";
            expect (plainBool.isNotEmpty() && errHas (cmd ("module.enable", "{\"id\":\"" + plainBool + "\",\"on\":true}"), "unknown module"),
                    what.c_str());
        }
        expect (errHas (cmd ("preset.save", R"({"name":"zz selftest #2, dark; @x"})"), "no editor"),
                "preset.save '#,;@' name accepted (then: no editor)");

        // ---- session.end: the sound from before ----
        {
            const auto v = cmd ("session.end");
            expect (okOf (v) && std::abs (raw (ID::filterCutoff) - 1234.0f) < 0.5f, "session.end -> the knob from before the session");
            expect (r.p->getPatterns().steps[0].lastUsed() < 0 && r.p->getPatterns().perc.lastHit() < 0,
                    "session.end -> figure and grid from before the session");
            expect (r.p->getCurrentPresetName() == "Player" && ! r.p->isPresetModified(), "session.end -> name and clean flag from before");
            expect (! r.p->isControlSession() && errHas (cmd ("param.set", R"({"id":"filterCutoff","value":800})"), "session.begin"),
                    "after session.end changing commands are refused again");
        }

        // ---- stage 2: render + window.capture (no session needed) ----
        {
            const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                 .getChildFile ("jass-selftest-render-" + juce::String::toHexString (juce::Random::getSystemRandom().nextInt64()));
            const auto wavPath = dir.getChildFile ("sub").getChildFile ("r.wav");   // the parent folders do not exist yet
            const juce::String wp = wavPath.getFullPathName().replaceCharacter ('\\', '/');
            auto renderArgs = [&wp] (const juce::String& extra) { return "{\"path\":\"" + wp + "\"" + extra + "}"; };
            expect (errHas (cmd ("render", renderArgs ("")), "\"seconds\""), "render without seconds -> error");
            expect (errHas (cmd ("render", renderArgs (",\"seconds\":0")), "\"seconds\""), "render 0 s -> error");
            expect (errHas (cmd ("render", renderArgs (",\"seconds\":601")), "\"seconds\""), "render 601 s -> error");
            expect (errHas (cmd ("render", R"({"seconds":1,"path":"r.wav"})"), "absolute"), "render to a relative path -> error");
            expect (errHas (cmd ("render", "{\"seconds\":1,\"path\":\"" + wp.replace (".wav", ".mp3") + "\"}"), "ending in .wav"),
                    "render to a .mp3 path -> error");
            expect (errHas (cmd ("render", renderArgs (",\"seconds\":1,\"events\":[{\"at\":0,\"note\":60},{\"at\":1,\"note\":60,\"off\":true}]")), "events[1]"),
                    "render event at == seconds -> error naming events[1]");
            expect (errHas (cmd ("render", renderArgs (",\"seconds\":1,\"events\":[{\"at\":0,\"note\":128}]")), "events[0]"),
                    "render event note 128 -> error naming events[0]");
            expect (errHas (cmd ("render", renderArgs (",\"seconds\":1,\"events\":[{\"at\":0,\"note\":60,\"velocity\":0}]")), "velocity"),
                    "render event velocity 0 -> error");
            expect (errHas (cmd ("render", renderArgs (",\"seconds\":1,\"events\":[{\"at\":0.5,\"note\":60,\"vel\":90}]")), "unknown key"),
                    "render event with an unknown key -> error");
            expect (errHas (cmd ("render", renderArgs (",\"seconds\":1,\"events\":{}")), "\"events\""), "render events not an array -> error");
            expect (! wavPath.exists(), "no file left behind by refused renders");

            // A real render through the command: a note on at 0, off at 0.25 s, a note left on
            // (released after the render), events given out of order (sorted here).
            const double sec = 0.5;
            const auto v = cmd ("render", renderArgs (",\"seconds\":0.5,\"events\":[{\"at\":0.25,\"note\":60,\"off\":true},"
                                                      "{\"at\":0,\"note\":60,\"velocity\":110},{\"at\":0.3,\"note\":67}]"));
            const auto want = (juce::int64) std::llround (sec * kSampleRate);
            bool wavOk = false;
            {
                juce::WavAudioFormat wav;
                std::unique_ptr<juce::AudioFormatReader> rd (wav.createReaderFor (new juce::FileInputStream (wavPath), true));
                if (rd != nullptr)
                {
                    juce::AudioBuffer<float> got (2, (int) rd->lengthInSamples);
                    rd->read (&got, 0, (int) rd->lengthInSamples, 0, true, true);
                    const float pk = got.getMagnitude (0, got.getNumSamples());
                    wavOk = rd->lengthInSamples == want && rd->numChannels == 2 && rd->bitsPerSample == 32
                            && rd->usesFloatingPointData && std::abs (rd->sampleRate - kSampleRate) < 0.5
                            && std::isfinite (pk) && pk > 0.0f;
                }
            }
            if (! okOf (v)) std::cerr << "        reply: " << juce::JSON::toString (v, true) << std::endl;
            expect (okOf (v) && (juce::int64) v["result"]["frames"] == want && std::isfinite ((double) v["result"]["peakDb"])
                        && (double) v["result"]["peakDb"] > -200.0,
                    "render 0.5 s -> ok, frames = 0.5 s at the rate, finite peak");
            expect (wavOk, "render -> a 2-channel 32-bit float WAV of the right length, finite non-zero peak");
            expect (v["result"]["released"].size() == 1 && (int) v["result"]["released"][0] == 67 && ! r.p->getKeyboardState().isNoteOn (1, 67),
                    "render -> the note left on (67) released after it, 60 (switched off by its event) not among them");
            expect (! r.p->isSuspended(), "render -> the engine is no longer suspended");
            expect (errHas (cmd ("render", renderArgs (",\"seconds\":0.1")), "exists"), "render to an existing file without overwrite -> refused");
            expect (okOf (cmd ("render", renderArgs (",\"seconds\":0.1,\"overwrite\":true"))) && wavPath.getSize() < 50000,
                    "render overwrite: true -> replaced (shorter file)");
            expect (errHas (cmd ("render", renderArgs (",\"seconds\":0.1,\"overwrite\":\"yes\"")), "overwrite"), "render overwrite not a bool -> error");
            expect (errHas (cmd ("render", renderArgs (",\"seconds\":0.000001,\"overwrite\":true")), "one sample"), "render shorter than one sample -> error");
            {
                juce::StringArray many;
                for (int i = 0; i < 10001; ++i) many.add ("{\"at\":0,\"note\":60}");
                expect (errHas (cmd ("render", renderArgs (",\"seconds\":1,\"overwrite\":true,\"events\":[" + many.joinIntoString (",") + "]")), "at most 10000"),
                        "render with 10001 events -> error (cap 10000)");
            }
            {
                // The events reach the engine: one note held for 1 s vs the same note off at 0.1 s.
                auto tailRms = [] (const juce::File& f)
                {
                    juce::WavAudioFormat wav;
                    std::unique_ptr<juce::AudioFormatReader> rd (wav.createReaderFor (new juce::FileInputStream (f), true));
                    if (rd == nullptr) return -1.0f;
                    const int len = (int) rd->lengthInSamples, from = len - (int) (0.3 * rd->sampleRate);
                    juce::AudioBuffer<float> got (2, len);
                    rd->read (&got, 0, len, 0, true, true);
                    return juce::jmax (got.getRMSLevel (0, from, len - from), got.getRMSLevel (1, from, len - from));
                };
                const auto heldWav = dir.getChildFile ("held.wav"), offWav = dir.getChildFile ("off.wav");
                const auto pathOf = [] (const juce::File& f) { return f.getFullPathName().replaceCharacter ('\\', '/'); };
                const auto vh = cmd ("render", "{\"seconds\":1,\"path\":\"" + pathOf (heldWav) + "\",\"events\":[{\"at\":0,\"note\":60}]}");
                const auto vo = cmd ("render", "{\"seconds\":1,\"path\":\"" + pathOf (offWav) + "\",\"events\":[{\"at\":0,\"note\":60},{\"at\":0.1,\"note\":60,\"off\":true}]}");
                const float h = tailRms (heldWav), o = tailRms (offWav);
                std::cout << "        tail RMS held " << h << ", off at 0.1 s " << o << std::endl;
                expect (okOf (vh) && okOf (vo) && h > 0.0f && o >= 0.0f && o < h * 0.1f,
                        "render events reach the engine: the last 0.3 s after an off at 0.1 s are far quieter than a held note");
            }

            {
                // 22.14: a render with HOLD on starts silent (the drone fades unrecorded), and HOLD
                // comes back afterwards, so the drone plays on - although the render's key ended it.
                r.p->allowDroneForTest();
                setParam (*r.p, ID::keyboardOn, 1.0f);
                setParam (*r.p, ID::oscOn (1), 1.0f);
                r.p->setHold (true);
                r.block();
                const bool before = r.p->isDroneSounding();
                const auto holdChordBefore = r.p->getHoldChord();
                auto sameChord = [] (SynthyProcessor::NoteSet a, SynthyProcessor::NoteSet b) { return a.lo == b.lo && a.hi == b.hi; };
                const auto hw = dir.getChildFile ("hold.wav").getFullPathName().replaceCharacter ('\\', '/');
                const auto vd = cmd ("render", "{\"seconds\":0.2,\"path\":\"" + hw + "\",\"events\":[{\"at\":0,\"note\":64}]}");
                expect (before && okOf (vd) && (double) vd["result"]["droneFadedS"] > 0.0,
                        "render with HOLD on: the drone faded before t = 0 (droneFadedS > 0)");
                expect (r.p->isHoldOn(), "render with HOLD on: HOLD is back after the render");
                r.block();
                expect (r.p->isDroneSounding() && r.p->layerKeysDown (false) >= 1, "...and the drone plays on");
                expect (sameChord (r.p->getHoldChord(), holdChordBefore), "22.15/16: the render's key (E4) did not become HOLD's chord");

                // 22.15: an agent's note is never held - note.off still silences it.
                cmd ("note.on", R"({"note":62})");
                r.run (0.05);
                cmd ("note.off", R"({"note":62})");
                r.run (0.1);
                expect (r.p->isHoldOn() && r.p->layerKeysDown (false) == 1 && sameChord (r.p->getHoldChord(), holdChordBefore),
                        "22.15: with HOLD on an agent's note.off releases its note (only the drone is left), HOLD's note unchanged");

                // 22.15: a render with HOLD on and no drone (no generator on) still lets its keys go.
                setParam (*r.p, ID::oscOn (1), 0.0f); setParam (*r.p, ID::oscOn (2), 0.0f); setParam (*r.p, ID::oscOn (3), 0.0f);
                r.run (0.05);
                const auto ew = dir.getChildFile ("hold-empty.wav").getFullPathName().replaceCharacter ('\\', '/');
                const auto ve = cmd ("render", "{\"seconds\":0.3,\"path\":\"" + ew + "\",\"events\":[{\"at\":0,\"note\":60},{\"at\":0.1,\"note\":60,\"off\":true}]}");
                r.run (0.5);
                expect (okOf (ve) && r.p->isHoldOn() && r.p->layerKeysDown (false) == 0,
                        "22.15: render with HOLD on and no generator: its note-off still reaches the engine, nothing hangs");
                setParam (*r.p, ID::oscOn (1), 1.0f);
                r.p->setHold (false);
                r.run (0.05);

                // 22.18: a render keeps HOLD B (SPLIT) and its chord too.
                setParam (*r.p, ID::layerMode, 2.0f); setParam (*r.p, ID::splitNote, 60.0f);
                setParam (*r.p, juce::String (Modules::kLayerBPrefix) + ID::oscOn (1), 1.0f);
                r.run (0.05);
                r.p->setHoldLeft (true);
                r.block ({ { 0, juce::MidiMessage::noteOn (1, 48, 0.8f) } });
                r.block ({ { 0, juce::MidiMessage::noteOff (1, 48) } });
                r.run (0.05);
                const auto leftBefore = r.p->getHoldChord (SynthyProcessor::kHoldLeft);
                const auto lw = dir.getChildFile ("hold-left.wav").getFullPathName().replaceCharacter ('\\', '/');
                const auto vl = cmd ("render", "{\"seconds\":0.2,\"path\":\"" + lw + "\",\"events\":[{\"at\":0,\"note\":45}]}");
                r.run (0.05);
                expect (okOf (vl) && r.p->isHoldLeftOn() && sameChord (r.p->getHoldChord (SynthyProcessor::kHoldLeft), leftBefore)
                            && r.p->layerKeysDown (true) == 1,
                        "22.18: a render with HOLD B on: HOLD B and its chord come back, its drone plays on B");
                r.p->setHoldLeft (false);
                setParam (*r.p, ID::layerMode, 0.0f);
                r.run (0.05);
            }
            expect (errHas (cmd ("window.capture", "{\"path\":\"" + dir.getChildFile ("w.png").getFullPathName().replaceCharacter ('\\', '/') + "\"}"), "no editor"),
                    "window.capture without an editor -> no editor");
            expect (errHas (cmd ("window.capture", R"({"path":"w.png"})"), "absolute"), "window.capture to a relative path -> error");
            expect (errHas (cmd ("window.capture", "{\"path\":\"" + dir.getChildFile ("w.png").getFullPathName().replaceCharacter ('\\', '/') + "\",\"scale\":3}"), "scale"),
                    "window.capture scale 3 -> error");
            dir.deleteRecursively();
        }

        // ---- control.json ----
        {
            const auto f = juce::File::createTempFile (".json");
            f.deleteFile();
            expect (ControlChannel::portFromConfig (f) == 0, "control.json missing -> 0 (off)");
            auto with = [&f] (const char* text) { f.replaceWithText (text); return ControlChannel::portFromConfig (f); };
            expect (with ("{\"port\": \"7788\"}") == -1, "control.json port as a string -> rejected");
            expect (with ("{\"port\": 7788.5}") == -1, "control.json fractional port -> rejected");
            expect (with ("{\"port\": 70000}") == -1 && with ("{\"port\": 0}") == -1, "control.json port out of range -> rejected");
            expect (with ("not json") == -1 && with ("[7788]") == -1, "control.json not an object -> rejected");
            expect (with ("{\"port\": 7788}") == 7788, "control.json valid port -> 7788");
            {
                const char bom[] = "\xef\xbb\xbf{\"port\": 7789}";   // raw bytes, as PowerShell 5.1 writes them
                f.replaceWithData (bom, sizeof (bom) - 1);
                expect (ControlChannel::portFromConfig (f) == 7789, "control.json with a UTF-8 BOM -> 7789");
            }
            f.deleteFile();
        }

        // ---- the transport over a real loopback socket (LAST: it ends the dispatch loop) ----
        loopbackChecks (r);
    }
}

namespace
{
    // Story 22.20 - keyboards by device. The 22.19 B CH checks, ported: "a key on ch 2" is now a key
    // of device 0 pinned to B (its carrier is channel 2, so 'voices' still reports channel 2); ch 1
    // stays the no-device path. Then a check per row of 22.20's matrix.
    void deviceMatrixChecks();
    void deviceChecks()
    {
        using namespace Parameters;
        using SP = SynthyProcessor;
        std::cout << "Keyboards by device (22.20; 22.19's B CH ported)" << std::endl;
        auto on  = [] (int ch, int n) { return juce::MidiMessage::noteOn (ch, n, 0.8f); };
        auto off = [] (int ch, int n) { return juce::MidiMessage::noteOff (ch, n); };
        const juce::String b (Modules::kLayerBPrefix);
        Rig r;
        r.p->allowDroneForTest();
        // One block: events on channel 2 come from device 0 (sent on its channel 1), the rest are the
        // no-device path's - the 22.19 checks' "ch 2 = the second keyboard", unchanged.
        auto mb = [&r] (std::initializer_list<std::pair<int, juce::MidiMessage>> ev = {})
        {
            juce::MidiBuffer m;
            for (const auto& [pos, msg] : ev)
            {
                if (msg.getChannel() == 2)
                {
                    auto d = msg;
                    d.setChannel (1);
                    r.p->injectDeviceMidiForTest (0, d, pos);
                }
                else
                    m.addEvent (msg, pos);
            }
            r.buf.clear();
            r.p->processBlock (r.buf, m);
        };
        // Voices of a layer whose key is down on a channel (the 'voices' diagnosis).
        auto downOn = [&r] (bool layerB, int ch)
        {
            int n = 0;
            const auto all = r.p->describeVoices();   // keep it alive: the array lives inside it
            if (auto* arr = all[layerB ? "b" : "a"].getArray())
                for (const auto& v : *arr)
                    if ((int) v["channel"] == ch && (bool) v["keyDown"]) ++n;
            return n;
        };
        r.run (0.05);
        {   // hosted (the rig is the DAW path): the dialog's setter does nothing, no rows
            r.p->setKeyboardRow ("UM-ONE", SP::kNoProfile, SP::kPinB);
            expect (r.p->getKeyboards().empty() && ! r.p->hasTwoHoldSides() && r.p->pinOfChannel (2) == SP::kFollow,
                    "hosted: no keyboard rows, nothing pinned");
        }
        r.p->setDeviceRowForTest (0, nullptr, SP::kPinB);
        r.run (0.05);

        // Second manual: selection A, ch 2 plays B only, ch 1 A only.
        mb ({ { 0, on (2, 48) } });
        const int b1 = r.p->layerKeysDown (true), a1 = r.p->layerKeysDown (false);
        mb ({ { 0, on (1, 72) } });
        const int b2 = r.p->layerKeysDown (true), a2 = r.p->layerKeysDown (false);
        mb ({ { 0, off (2, 48) }, { 0, off (1, 72) } });
        r.run (0.05);
        expect (b1 == 1 && a1 == 0 && b2 == 1 && a2 == 1, "pinned B, selection A: its key sounds on B only, a ch 1 key on A only");
        expect (r.p->layerKeysDown (true) == 0 && r.p->layerKeysDown (false) == 0, "...both released: nothing left down");

        // A+B: ch 1 plays both, ch 2 B only.
        r.set (ID::layerFocus, 2.0f); r.run (0.02);
        mb ({ { 0, on (1, 60) } });
        const int ab1b = r.p->layerKeysDown (true), ab1a = r.p->layerKeysDown (false);
        mb ({ { 0, on (2, 40) } });
        const int ab2b = r.p->layerKeysDown (true), ab2a = r.p->layerKeysDown (false);
        mb ({ { 0, off (1, 60) }, { 0, off (2, 40) } });
        r.set (ID::layerFocus, 0.0f); r.run (0.05);
        expect (ab1b == 1 && ab1a == 1 && ab2b == 2 && ab2a == 1, "pinned B, A+B: a ch 1 key on both, the pinned key on B only");

        // Same note on both keyboards: two keys - ch 1's release leaves B's key and FREQ alone.
        mb ({ { 0, on (1, 48) } });
        mb ({ { 0, on (2, 48) } });
        mb ({ { 0, off (1, 48) } });
        r.run (0.02);
        expect (r.p->layerKeysDown (true) == 1 && r.p->layerKeysDown (false) == 0
                    && std::abs (r.p->getNoteRatio (true) - 0.5f) < 1.0e-3f && std::abs (r.p->getNoteRatio (false) - 1.0f) < 1.0e-4f,
                "same note on ch 1 and ch 2, ch 1 released: B's C3 sounds on and shows on B's FREQ, A back at base");
        mb ({ { 0, off (2, 48) } });
        r.run (0.05);
        expect (std::abs (r.p->getNoteRatio (true) - 1.0f) < 1.0e-4f && r.p->layerKeysDown (true) == 0, "...ch 2 released: B at base, nothing down");

        // Bend / mod wheel: ch 2's move B only, ch 1's A only (selection A).
        mb ({ { 0, juce::MidiMessage::pitchWheel (2, 16383) }, { 0, juce::MidiMessage::controllerEvent (2, 1, 127) } });
        const float bendB = r.p->layerBendForTest (true), bendA = r.p->layerBendForTest (false);
        const float wheelB = r.p->layerWheelForTest (true), wheelA = r.p->layerWheelForTest (false);
        const float ringB = r.p->getModWheelValue (true), ringA = r.p->getModWheelValue (false);   // the rings' feed
        mb ({ { 0, juce::MidiMessage::pitchWheel (1, 0) } });
        const float bendB2 = r.p->layerBendForTest (true), bendA2 = r.p->layerBendForTest (false);
        r.set (ID::layerFocus, 2.0f);
        mb ({ { 0, juce::MidiMessage::pitchWheel (1, 8192) } });
        const float bendB3 = r.p->layerBendForTest (true);
        r.set (ID::layerFocus, 0.0f);
        mb ({ { 0, juce::MidiMessage::pitchWheel (2, 8192) }, { 0, juce::MidiMessage::controllerEvent (2, 1, 0) },
                   { 0, juce::MidiMessage::controllerEvent (1, 1, 0) } });
        expect (std::abs (bendB - 1.0f) < 1.0e-6f && std::abs (bendA) < 1.0e-6f && std::abs (wheelB - 1.0f) < 1.0e-6f && wheelA < 1.0e-6f,
                "ch 2's bend and mod wheel move B only");
        expect (std::abs (ringB - 1.0f) < 1.0e-6f && ringA < 1.0e-6f, "the ModWheel rings: B's show ch 2's wheel, A's show A's");
        expect (std::abs (bendA2 + 1.0f) < 1.0e-6f && std::abs (bendB2 - 1.0f) < 1.0e-6f, "ch 1's bend moves A only (selection A)");
        expect (std::abs (bendB3) < 1.0e-6f, "...and B too while B plays from ch 1 (A+B)");
        mb ({ { 0, juce::MidiMessage::pitchWheel (2, 16383) }, { 0, juce::MidiMessage::controllerEvent (2, 1, 127) },
                   { 0, juce::MidiMessage::pitchWheel (1, 0) }, { 0, juce::MidiMessage::controllerEvent (1, 1, 127) } });
        mb ({ { 0, juce::MidiMessage::controllerEvent (2, 121, 0) } });
        expect (std::abs (r.p->layerBendForTest (true)) < 1.0e-6f && r.p->layerWheelForTest (true) < 1.0e-6f
                    && std::abs (r.p->layerBendForTest (false) + 1.0f) < 1.0e-6f && std::abs (r.p->layerWheelForTest (false) - 1.0f) < 1.0e-6f,
                "CC 121 on ch 2 recentres B's bend and zeroes B's wheel; A's stay");
        mb ({ { 0, juce::MidiMessage::controllerEvent (1, 121, 0) } });

        // HOLD B without SPLIT: holds ch 2's chord on B; off releases it on ch 2.
        expect (! r.p->isSplitOn() && r.p->hasTwoHoldSides(), "a keyboard pinned to B: HOLD has two sides without SPLIT");
        r.p->setHoldChord ({}, SynthyProcessor::kHoldLeft);   // no chord played on the left side yet
        r.p->setHoldLeft (true);
        expect (r.p->isHoldLeftOn(), "...HOLD B switches on without SPLIT");
        r.run (0.05);
        expect (r.p->layerKeysDown (true) == 1 && r.p->layerKeysDown (false) == 0 && downOn (true, SynthyProcessor::kDroneChannel) == 1
                    && std::abs (r.p->getNoteRatio (true) - 0.5f) < 1.0e-3f,
                "HOLD B before any chord, no SPLIT: its drone is C3, on B");
        mb ({ { 0, on (2, 48) }, { 0, on (2, 52) } });
        mb ({ { 0, off (2, 48) }, { 0, off (2, 52) } });
        r.run (0.05);
        expect (r.p->layerKeysDown (true) == 2 && r.p->layerKeysDown (false) == 0, "HOLD B: a ch 2 chord is held on B past its release");
        mb ({ { 0, on (1, 72) } });
        mb ({ { 0, off (1, 72) } });
        r.run (0.05);
        expect (r.p->layerKeysDown (true) == 2 && r.p->layerKeysDown (false) == 0, "a ch 1 key (HOLD A off) leaves HOLD B's chord alone and is not held");
        r.p->setHoldLeft (false);
        r.run (0.05);
        expect (r.p->layerKeysDown (true) == 0, "HOLD B off releases the chord (its note-offs on ch 2)");
        for (const int panicCh : { 2, 1 })   // a panic from the pinned keyboard, and one on ch 1, end HOLD B's held keys
        {
            r.p->setHoldLeft (true);
            mb ({ { 0, on (2, 48) }, { 0, on (2, 52) } });
            mb ({ { 0, off (2, 48) }, { 0, off (2, 52) } });
            r.run (0.05);
            const int heldCh2 = downOn (true, 2);
            mb ({ { 0, juce::MidiMessage::allNotesOff (panicCh) } });
            r.run (0.05);
            expect (heldCh2 == 2 && downOn (true, 2) == 0 && r.p->isHoldLeftOn(),
                    panicCh == 2 ? "All-Notes-Off on ch 2 ends HOLD B's ch 2 chord (HOLD B stays on, its drone takes over)"
                                 : "All-Notes-Off on ch 1 ends HOLD B's ch 2 chord too");
            r.p->setHoldLeft (false);
            r.run (0.05);
        }
        expect (r.p->layerKeysDown (true) == 0, "...HOLD B off: nothing on B");

        // The pinned keyboard's row changes while HOLD B holds its key: released, no hanging voice.
        r.p->setHoldLeft (true);
        mb ({ { 0, on (2, 50) } });
        mb ({ { 0, off (2, 50) } });
        r.run (0.05);
        const int heldBefore = downOn (true, 2);
        {
            ControllerProfiles::Profile other; other.name = "other";
            r.p->setDeviceRowForTest (0, &other, SP::kPinB);   // its row changes (another profile)
        }
        r.run (0.05);
        const int ch2After = downOn (true, 2), droneAfter = downOn (true, SynthyProcessor::kDroneChannel);
        r.p->setHoldLeft (false);
        r.run (0.05);
        expect (heldBefore == 1 && ch2After == 0 && droneAfter == 1 && r.p->layerKeysDown (true) == 0,
                "pinned keyboard's row changed with a held key: released (the drone takes over), HOLD B off - nothing hangs");
        r.p->setDeviceRowForTest (0, nullptr, SP::kPinB);
        r.run (0.02);

        // LEARN ignores ch 2.
        r.p->armSplitLearn (true);
        mb ({ { 0, on (2, 55) } });
        mb ({ { 0, off (2, 55) } });
        const bool stillArmed = r.p->isSplitLearnArmed() && r.p->takeLearnedSplitNote() < 0;
        mb ({ { 0, on (1, 57) } });
        mb ({ { 0, off (1, 57) } });
        expect (stillArmed && r.p->takeLearnedSplitNote() == 57, "split LEARN ignores a pinned keyboard's key and takes the next ch 1 key");
        r.p->armSplitLearn (false);

        // B's STEP SEQ takes ch 2's key as its root; A's does not.
        auto& fb = r.p->getPatterns().steps[1];
        fb.setOn (0, true); fb.setPitch (0, 0);
        auto& fa = r.p->getPatterns().steps[0];
        fa.setOn (0, true); fa.setPitch (0, 0);
        r.set (ID::seqOn, 1.0f);
        setParam (*r.p, b + ID::seqOn, 1.0f);
        r.run (0.02);
        mb ({ { 0, on (2, 43) } });
        mb ({ { 0, off (2, 43) } });
        const int rootB = r.p->getSeqLatchRoot (1), rootA = r.p->getSeqLatchRoot (0);
        r.run (0.1);
        mb ({ { 0, on (2, 45) } });   // B's figure runs: a ch 2 key moves its root, plays nothing live
        const int liveB = downOn (true, 2);
        mb ({ { 0, off (2, 45) } });
        expect (rootB == 43 && rootA < 0, "pinned B: its key latches B's STEP SEQ, not A's");
        expect (r.p->getSeqLatchRoot (1) == 45 && liveB == 0, "...a second ch 2 key moves B's root and plays nothing live (the figure takes it)");
        r.p->stopSeqLatch();
        r.set (ID::seqOn, 0.0f);
        setParam (*r.p, b + ID::seqOn, 0.0f);
        r.run (0.1);
        expect (r.p->layerKeysDown (true) == 0 && r.p->layerKeysDown (false) == 0, "figures stopped: nothing left down");

        // B's ARP takes the second keyboard's chord; A gets nothing.
        setParam (*r.p, b + ID::arpOn, 1.0f);
        r.run (0.02);
        mb ({ { 0, on (2, 48) }, { 0, on (2, 52) }, { 0, on (2, 55) } });
        int arpB = 0, arpA = 0, liveArp = 0;
        for (int i = 0; i < (int) (0.5 * kSampleRate / kBlock); ++i)
        {
            r.block();
            arpB = juce::jmax (arpB, downOn (true, SynthyProcessor::kPatternChannelB));
            arpA = juce::jmax (arpA, r.p->layerKeysDown (false));
            liveArp = juce::jmax (liveArp, downOn (true, 2));
        }
        mb ({ { 0, off (2, 48) }, { 0, off (2, 52) }, { 0, off (2, 55) } });
        setParam (*r.p, b + ID::arpOn, 0.0f);
        r.run (0.1);
        expect (arpB >= 1 && arpA == 0 && liveArp == 0 && r.p->layerKeysDown (true) == 0,
                "B's ARP on: a ch 2 chord arpeggiates on B (ch 13), A gets nothing; released - nothing down");

        // A's figure latched by a ch 1 key: a ch 2 key plays B live and its release leaves nothing down.
        r.set (ID::seqOn, 1.0f);
        r.run (0.02);
        mb ({ { 0, on (1, 48) } });
        mb ({ { 0, off (1, 48) } });
        r.run (0.05);
        mb ({ { 0, on (2, 60) } });
        const int liveDuring = downOn (true, 2);
        mb ({ { 0, off (2, 60) } });
        r.run (0.05);
        expect (r.p->getSeqLatchRoot (0) == 48 && liveDuring == 1 && r.p->layerKeysDown (true) == 0,
                "A's figure running: a ch 2 key plays B live, its release leaves no note hanging on B");
        r.p->stopSeqLatch();
        r.set (ID::seqOn, 0.0f);
        r.run (0.1);

        // B's matrix claim on a shared module (CHAOS) counts with a keyboard pinned to B, selection A.
        {
            auto rawOf = [&r] (const juce::String& id) { return r.p->getAPVTS().getRawParameterValue (id)->load(); };
            r.p->setDeviceRowForTest (0, nullptr, SP::kFollow);
            r.p->reconcileParamCouplingsIfDirty();
            setParam (*r.p, ID::chaosOn, 0.0f);
            setParam (*r.p, b + ID::modSlotSource (1), (float) (int) ModSource::ChaosX);
            setParam (*r.p, b + ID::modSlotModule (1), 1.0f);
            r.p->reconcileParamCouplingsIfDirty();
            const float without = rawOf (ID::chaosOn);
            r.p->setDeviceRowForTest (0, nullptr, SP::kPinB);
            r.p->reconcileParamCouplingsIfDirty();
            const float with = rawOf (ID::chaosOn);
            setParam (*r.p, b + ID::modSlotModule (1), 0.0f);
            r.p->reconcileParamCouplingsIfDirty();
            expect (without < 0.5f && with > 0.5f, "selection A: B's matrix claims CHAOS only with a keyboard pinned to B");
        }

        // Pads win: a keyboard pinned to B whose profile has its pads on ch 9 - its ch 9 notes are pads.
        {
            ControllerProfiles::Profile pads;
            pads.name = "pads9"; pads.drumChannel = 9;
            r.p->setDeviceRowForTest (0, &pads, SP::kPinB);
            r.run (0.02);
            r.p->injectDeviceMidiForTest (0, on (9, 36), 0);
            r.block();
            const int padB = r.p->layerKeysDown (true), padA = r.p->layerKeysDown (false);
            r.p->injectDeviceMidiForTest (0, off (9, 36), 0);
            r.block();
            expect (r.p->getDrumChannel() == 9 && padB == 0 && padA == 0, "pinned B, its profile's pads on ch 9: its ch 9 notes are pads, B gets nothing");
        }

        // Device 0 follows again: one HOLD (no SPLIT), its key plays the selection.
        r.p->setDeviceRowForTest (0, nullptr, SP::kFollow);
        r.run (0.05);
        expect (! r.p->hasTwoHoldSides(), "no keyboard pinned: one HOLD again (no SPLIT)");
        mb ({ { 0, on (2, 50) } });
        const int offB = r.p->layerKeysDown (true), offA = r.p->layerKeysDown (false);
        mb ({ { 0, off (2, 50) } });
        r.run (0.05);
        expect (offA == 1 && offB == 0 && r.p->layerKeysDown (false) == 0, "following keyboard, selection A: its key plays A");
        r.block ({ { 0, on (2, 51) } });   // the no-device path's ch 2 (a DAW track): A, as before
        const int plainA = r.p->layerKeysDown (false), plainB = r.p->layerKeysDown (true);
        r.block ({ { 0, off (2, 51) } });
        r.run (0.05);
        expect (plainA == 1 && plainB == 0 && r.p->layerKeysDown (false) == 0, "no device: a ch 2 key plays A (as before)");
        deviceMatrixChecks();
    }

    // Story 22.20 - one check per row of the matrix (devices 1..3 next to the no-device path).
    void deviceMatrixChecks()
    {
        using namespace Parameters;
        using SP = SynthyProcessor;
        using CP = ControllerProfiles;
        auto on  = [] (int n) { return juce::MidiMessage::noteOn (1, n, 0.8f); };
        auto off = [] (int n) { return juce::MidiMessage::noteOff (1, n); };
        const juce::String b (Modules::kLayerBPrefix);
        Rig r;
        r.p->allowDroneForTest();
        auto dev = [&r] (int slot, std::initializer_list<juce::MidiMessage> msgs)
        {
            for (const auto& m : msgs) r.p->injectDeviceMidiForTest (slot, m, 0);
            r.block();
        };
        r.run (0.05);

        {   // Two manuals: MiniLab (device 1) follows with selection A, MPK (device 2) pinned B, both on ch 1.
            r.p->setDeviceRowForTest (1, nullptr, SP::kFollow);
            r.p->setDeviceRowForTest (2, nullptr, SP::kPinB);
            r.run (0.02);
            dev (1, { on (60) });
            const int a1 = r.p->layerKeysDown (false), b1 = r.p->layerKeysDown (true);
            dev (2, { on (60) });
            const int a2 = r.p->layerKeysDown (false), b2 = r.p->layerKeysDown (true);
            dev (1, { off (60) }); dev (2, { off (60) });
            r.run (0.05);
            expect (a1 == 1 && b1 == 0 && a2 == 1 && b2 == 1 && r.p->layerKeysDown (false) == 0 && r.p->layerKeysDown (true) == 0,
                    "two manuals: the following keyboard's key plays A, the pinned-B one's B (same note, same channel)");
        }
        {   // Pinned A: UM-ONE (device 3) = A, selection B, SPLIT on: A at any position.
            r.p->setDeviceRowForTest (3, nullptr, SP::kPinA);
            r.set (ID::layerFocus, 1.0f);
            r.set (ID::layerMode, 2.0f);
            r.run (0.02);
            dev (3, { on (30) });
            const int lowA = r.p->layerKeysDown (false), lowB = r.p->layerKeysDown (true);
            dev (3, { on (90) });
            const int highA = r.p->layerKeysDown (false), highB = r.p->layerKeysDown (true);
            dev (3, { off (30), off (90) });
            r.run (0.05);
            expect (lowA == 1 && lowB == 0 && highA == 2 && highB == 0, "pinned A, selection B, SPLIT on: its keys sound on A below and above the split");
            r.set (ID::layerMode, 0.0f);
            r.set (ID::layerFocus, 0.0f);
            r.run (0.02);
        }
        {   // Same note, A twice: device 1 follows (selection A), device 3 = A holds C3; device 1 released.
            dev (1, { on (48) });
            dev (3, { on (48) });
            const int both = r.p->layerKeysDown (false);
            dev (1, { off (48) });
            r.run (0.02);
            const int after = r.p->layerKeysDown (false);
            dev (3, { off (48) });
            r.run (0.05);
            expect (both == 2 && after == 1 && r.p->layerKeysDown (false) == 0, "the same note on two keyboards, both A: one released, the other's C3 sounds on");
        }
        {   // Bend apart: device 1 follows (selection B), device 3 = A; device 1 bends.
            r.set (ID::layerFocus, 1.0f);
            r.run (0.02);
            dev (1, { juce::MidiMessage::pitchWheel (1, 16383) });
            const float bendB = r.p->layerBendForTest (true), bendA = r.p->layerBendForTest (false);
            dev (3, { juce::MidiMessage::pitchWheel (1, 0) });
            const float bendB2 = r.p->layerBendForTest (true), bendA2 = r.p->layerBendForTest (false);
            dev (1, { juce::MidiMessage::pitchWheel (1, 8192) });
            dev (3, { juce::MidiMessage::pitchWheel (1, 8192) });
            r.set (ID::layerFocus, 0.0f);
            expect (std::abs (bendB - 1.0f) < 1.0e-6f && std::abs (bendA) < 1.0e-6f && std::abs (bendA2 + 1.0f) < 1.0e-6f && std::abs (bendB2 - 1.0f) < 1.0e-6f,
                    "bend apart: the following keyboard (selection B) bends B only, the pinned-A one A only");
        }
        {   // Knobs on B: device 2 = B with a profile (CC 74 -> CUTOFF, unpinned), selection A; device 1's knob moves A.
            CP::Profile knobs;
            CP::parseText (R"({ "name": "knobs", "controls": [ { "name": "cutoff", "cc": 74, "param": "filterCutoff", "takeover": "jump" } ] })",
                           "knobs", nullptr, knobs);
            r.p->setDeviceRowForTest (2, &knobs, SP::kPinB);
            r.p->setDeviceRowForTest (1, &knobs, SP::kFollow);
            r.block();   // the row changes release the two keyboards first (that block drops their messages)
            r.set (ID::layerFocus, 0.0f);
            auto* cutA = r.p->getAPVTS().getParameter (ID::filterCutoff);
            auto* cutB = r.p->getAPVTS().getParameter (b + ID::filterCutoff);
            cutA->setValueNotifyingHost (0.5f); cutB->setValueNotifyingHost (0.5f);
            dev (2, { juce::MidiMessage::controllerEvent (1, 74, 127) });
            r.p->pollControllersForTest();
            const float a1 = cutA->getValue(), b1 = cutB->getValue();
            dev (1, { juce::MidiMessage::controllerEvent (1, 74, 0) });
            r.p->pollControllersForTest();
            expect (std::abs (a1 - 0.5f) < 1.0e-3f && b1 > 0.99f && cutA->getValue() < 0.01f && cutB->getValue() > 0.99f,
                    "knobs on B: the pinned-B keyboard's CC 74 moves B's CUTOFF (selection A), the following one's A's");
            cutA->setValueNotifyingHost (0.5f); cutB->setValueNotifyingHost (0.5f);   // placed with focus A: no mirroring
            r.set (ID::layerFocus, 2.0f);   // A+B: the pinned-B keyboard's knob moves B only - linked editing does not mirror it
            dev (2, { juce::MidiMessage::controllerEvent (1, 74, 0) });
            r.p->pollControllersForTest();
            expect (std::abs (cutA->getValue() - 0.5f) < 1.0e-3f && cutB->getValue() < 0.01f, "A+B: the pinned-B knob moves B only");
            r.set (ID::layerFocus, 0.0f);
            r.p->setDeviceRowForTest (1, nullptr, SP::kFollow);
            r.p->setDeviceRowForTest (2, nullptr, SP::kPinB);
        }
        {   // HOLD pinned: device 3 = A, SPLIT on, a key below the split, HOLD A (the main side): held on A.
            r.set (ID::layerMode, 2.0f);
            r.run (0.02);
            r.p->setHold (true);
            r.run (0.05);
            dev (3, { on (36) });
            dev (3, { off (36) });
            r.run (0.05);
            const int heldA = r.p->layerKeysDown (false), heldB = r.p->layerKeysDown (true);
            r.p->setHold (false);
            r.run (0.05);
            r.set (ID::layerMode, 0.0f);
            r.run (0.05);
            expect (heldA == 1 && heldB == 0 && r.p->layerKeysDown (false) == 0, "pinned A, SPLIT on: its key below the split is held by HOLD A, on A");
        }
        {   // Unplugged: device 2 (= B) holds a key and bends; device 1 (follows) bends too; device 2 pulled.
            r.set (ID::layerFocus, 0.0f);
            dev (2, { on (55), juce::MidiMessage::pitchWheel (1, 16383) });
            dev (1, { juce::MidiMessage::pitchWheel (1, 0) });
            const int heldB = r.p->layerKeysDown (true);
            r.p->releaseDeviceForTest (2);
            r.block();
            r.p->releaseDeviceForTest (-1);
            r.run (0.05);
            expect (heldB == 1 && r.p->layerKeysDown (true) == 0 && std::abs (r.p->layerBendForTest (true)) < 1.0e-6f
                        && std::abs (r.p->layerBendForTest (false) + 1.0f) < 1.0e-6f,
                    "unplugged: its held key ends, its bend on B recentres, the other keyboard's bend on A stays");
            dev (1, { juce::MidiMessage::pitchWheel (1, 8192) });
        }
        {   // No profile: device 1 without profile - its ch 10 note plays, its CC 74 moves nothing.
            r.p->setDeviceRowForTest (1, nullptr, SP::kFollow);
            auto* cutA = r.p->getAPVTS().getParameter (ID::filterCutoff);
            const float before = cutA->getValue();
            dev (1, { juce::MidiMessage::noteOn (10, 40, 0.8f), juce::MidiMessage::controllerEvent (10, 74, 127) });
            r.p->pollControllersForTest();
            const int keys = r.p->layerKeysDown (false);
            dev (1, { juce::MidiMessage::noteOff (10, 40) });
            r.run (0.05);
            expect (keys == 1 && cutA->getValue() == before, "no profile: its ch 10 note plays the synth, its CC 74 moves nothing");
        }
        {   // Pads apart: two keyboards with the pads on ch 10 hold the same pad; one let go, the other's roll goes on.
            CP::Profile padsP;
            padsP.name = "pads"; padsP.drumChannel = 10;
            std::vector<SampleZone> zs;
            for (int k = 35; k <= 50; ++k)
            {
                SampleZone z;
                z.data[0].assign (200, 0.5f);
                z.rootKey = k; z.loKey = k; z.hiKey = k;
                zs.push_back (std::move (z));
            }
            const SampleSet kit ("MatrixKit", std::move (zs), true);
            r.p->setPercKitForTest (&kit);
            r.set (ID::percOn, 1.0f);
            r.p->holdPerc (false);
            r.p->setDeviceRowForTest (1, &padsP, SP::kFollow);
            r.p->setDeviceRowForTest (3, &padsP, SP::kPinA);
            r.run (0.02);
            dev (1, { juce::MidiMessage::noteOn (10, 36, (juce::uint8) 100), juce::MidiMessage::aftertouchChange (10, 36, 100) });
            dev (3, { juce::MidiMessage::noteOn (10, 36, (juce::uint8) 100), juce::MidiMessage::aftertouchChange (10, 36, 100) });
            const bool rolling = r.p->isPercLaneRollingForTest (0);
            dev (1, { juce::MidiMessage::noteOff (10, 36) });
            const bool stillRolling = r.p->isPercLaneRollingForTest (0);
            dev (3, { juce::MidiMessage::noteOff (10, 36) });
            expect (rolling && stillRolling && ! r.p->isPercLaneRollingForTest (0),
                    "pads apart: the same pad held on two keyboards, one let go - the roll goes on until the other lets go");
            r.p->setPercKitForTest (nullptr);
            r.set (ID::percOn, 0.0f);
        }
        auto downOn = [&r] (bool layerB, int ch)
        {
            int n = 0;
            const auto all = r.p->describeVoices();
            if (auto* arr = all[layerB ? "b" : "a"].getArray())
                for (const auto& v : *arr)
                    if ((int) v["channel"] == ch && (bool) v["keyDown"]) ++n;
            return n;
        };
        const int ch1 = SP::kFirstCarrierChannel + 1, ch2 = SP::kFirstCarrierChannel + 2, ch3 = SP::kFirstCarrierChannel + 3;
        {   // (a) A's STEP SEQ latched from ch 1, B's from the pinned-B keyboard; that keyboard's panic ends
            // B's figure voices only. Heard per layer (the other layer's level at 0): A runs every step,
            // B only step 1 - after the panic B is silent within its step, A sounds on.
            r.set (ID::layerFocus, 0.0f);
            r.p->setDeviceRowForTest (2, nullptr, SP::kPinB);   // unplugged above: plugged in again
            r.block();
            for (int lane = 0; lane < 2; ++lane)
            {
                auto& fig = r.p->getPatterns().steps[(size_t) lane];
                for (int st = 0; st < 16; ++st) { fig.setOn (st, lane == 0 || st == 0); fig.setPitch (st, 0); fig.setGate (st, 100); }
            }
            auto norm = [&r] (const juce::String& id, float v01) { r.p->getAPVTS().getParameter (id)->setValueNotifyingHost (v01); };
            norm (ID::release, 0.0f);
            norm (b + ID::release, 0.0f);
            r.set (ID::seqOn, 1.0f);
            setParam (*r.p, b + ID::seqOn, 1.0f);
            r.run (0.02);
            r.p->injectDeviceMidiForTest (2, on (43), 0);
            r.block ({ { 0, juce::MidiMessage::noteOn (1, 48, 0.8f) } });
            r.p->injectDeviceMidiForTest (2, off (43), 0);
            r.block ({ { 0, juce::MidiMessage::noteOff (1, 48) } });
            const bool latched = r.p->getSeqLatchRoot (0) == 48 && r.p->getSeqLatchRoot (1) == 43;
            norm (ID::layerALevel, 0.0f);
            r.run (0.02);
            const float bBefore = r.buf.getRMSLevel (0, 0, kBlock);
            dev (2, { juce::MidiMessage::allNotesOff (1) });
            r.run (0.05);   // its release (at its shortest) done, still inside B's one step
            const float bAfter = r.buf.getRMSLevel (0, 0, kBlock);
            norm (ID::layerALevel, 1.0f);
            norm (ID::layerBLevel, 0.0f);
            r.run (0.02);
            const float aAfter = r.buf.getRMSLevel (0, 0, kBlock);
            r.p->stopSeqLatch();
            r.set (ID::seqOn, 0.0f);
            setParam (*r.p, b + ID::seqOn, 0.0f);
            r.p->getAPVTS().getParameter (ID::layerALevel)->setValueNotifyingHost (r.p->getAPVTS().getParameter (ID::layerALevel)->getDefaultValue());
            r.p->getAPVTS().getParameter (ID::layerBLevel)->setValueNotifyingHost (r.p->getAPVTS().getParameter (ID::layerBLevel)->getDefaultValue());
            for (const juce::String id : { juce::String (ID::release), b + ID::release })
                r.p->getAPVTS().getParameter (id)->setValueNotifyingHost (r.p->getAPVTS().getParameter (id)->getDefaultValue());
            r.run (0.2);
            expect (latched && bBefore > 1.0e-3f && bAfter < bBefore * 0.01f && aAfter > 1.0e-3f,
                    "pinned-B keyboard's All-Notes-Off: B's figure voices end, A's (latched from ch 1) keep sounding");
        }
        {   // (b) pinned-B keyboard, @module:1, FILTER (A) marked: B's CUTOFF moves; an instrument module without twin: itself (22.23).
            CP::Profile modP;
            CP::parseText (R"({ "name": "modP", "controls": [ { "name": "k1", "cc": 30, "param": "@module:1", "takeover": "jump" } ] })",
                           "modP", nullptr, modP);
            using Frame = SP::ControllerFrame;
            using MC = CP::ModuleControl;
            r.p->setControllerFrames ({ Frame { "filter", false, { MC { ID::filterCutoff, CP::ControlKind::Knob, 0 } } },
                                        Frame { "master", false, { MC { ID::masterVol, CP::ControlKind::Knob, 0 } } } });
            r.p->setDeviceRowForTest (2, &modP, SP::kPinB);
            r.block();
            auto* cutA = r.p->getAPVTS().getParameter (ID::filterCutoff);
            auto* cutB = r.p->getAPVTS().getParameter (b + ID::filterCutoff);
            auto* vol  = r.p->getAPVTS().getParameter (ID::masterVol);
            cutA->setValueNotifyingHost (0.5f); cutB->setValueNotifyingHost (0.5f);
            const bool marked = r.p->selectControllerModule ("filter", false);
            dev (2, { juce::MidiMessage::controllerEvent (1, 30, 127) });
            r.p->pollControllersForTest();
            const float a1 = cutA->getValue(), b1 = cutB->getValue();
            vol->setValueNotifyingHost (0.8f);   // 22.23: the turn to 0 below moves MASTER
            const float volBefore = vol->getValue();
            // 22.23: the pinned keyboard plays mark B (seeded from A's FILTER on its first tick);
            // both cleared, MASTER marked: B seeds MASTER again.
            r.p->clearControllerSelection();
            r.p->selectControllerModule ("master", false);
            dev (2, { juce::MidiMessage::controllerEvent (1, 30, 0) });
            r.p->pollControllersForTest();
            expect (marked && std::abs (a1 - 0.5f) < 1.0e-3f && b1 > 0.99f && vol->getValue() < volBefore - 0.01f && cutB->getValue() > 0.99f
                        && r.p->getControllerSelection (1).entryId == "master",
                    "pinned B, FILTER (A) marked, mark B seeded: @module:1 moves bfilterCutoff, not filterCutoff; MASTER (no twin): moves itself, the same for every keyboard (22.23)");
            r.p->clearControllerSelection();
            // 22.23 (maintainer 2026-12-15): FILTER hidden in A, B's FILTER marked, view A - the frame
            // the view hides keeps mark B active: knob 1 moves bfilterCutoff, knob 8 never walks it.
            r.p->setControllerFramesOffView ({});
            setParam (*r.p, ID::layerFocus, 1.0f);
            r.p->setControllerFrames ({ Frame { "filter", true, { MC { b + ID::filterCutoff, CP::ControlKind::Knob, 0 } } } });
            r.p->selectControllerModule ("filter", true);
            setParam (*r.p, ID::layerFocus, 0.0f);
            r.p->setControllerFramesOffView ({ Frame { "filter", true, { MC { b + ID::filterCutoff, CP::ControlKind::Knob, 0 } } } });
            r.p->setControllerFrames ({ Frame { "master", false, { MC { ID::masterVol, CP::ControlKind::Knob, 0 } } } });
            r.p->pollControllersForTest();
            const auto offSel = r.p->getControllerSelection (1);
            cutB->setValueNotifyingHost (0.5f);
            dev (2, { juce::MidiMessage::controllerEvent (1, 30, 127) });
            r.p->pollControllersForTest();
            expect (offSel.active && offSel.entryId == "filter" && offSel.frameLayerB && cutB->getValue() > 0.99f,
                    "a mark on a frame the view hides (FILTER hidden in A, B's FILTER marked, view A) stays active: knob 1 moves bfilterCutoff");
            r.p->setControllerFramesOffView ({});
            r.p->clearControllerSelection();
            r.p->setControllerFrames ({});
            r.p->setDeviceRowForTest (2, nullptr, SP::kPinB);
            r.block();
        }
        {   // (c) a pad rolling on keyboard 1, keyboard 1 unplugged: the roll ends; with keyboard 2 holding it too, it goes on.
            CP::Profile padsP;
            padsP.name = "pads"; padsP.drumChannel = 10;
            std::vector<SampleZone> zs;
            for (int k = 35; k <= 50; ++k)
            {
                SampleZone z;
                z.data[0].assign (200, 0.5f);
                z.rootKey = k; z.loKey = k; z.hiKey = k;
                zs.push_back (std::move (z));
            }
            const SampleSet kit ("UnplugKit", std::move (zs), true);
            r.p->setPercKitForTest (&kit);
            r.set (ID::percOn, 1.0f);
            r.p->holdPerc (false);
            auto hold = [&] (int slot) { dev (slot, { juce::MidiMessage::noteOn (10, 36, (juce::uint8) 100), juce::MidiMessage::aftertouchChange (10, 36, 100) }); };
            auto replug = [&] (int slot) { r.p->releaseDeviceForTest (-1); r.p->setDeviceRowForTest (slot, &padsP, SP::kFollow); r.block(); };
            replug (1);
            hold (1);
            const bool rolling = r.p->isPercLaneRollingForTest (0);
            r.p->releaseDeviceForTest (1);
            r.block();
            const bool endedAlone = ! r.p->isPercLaneRollingForTest (0);
            replug (1);
            r.p->setDeviceRowForTest (2, &padsP, SP::kPinB);
            r.block();
            hold (1);
            hold (2);
            r.p->releaseDeviceForTest (1);
            r.block();
            const bool goesOn = r.p->isPercLaneRollingForTest (0);
            dev (2, { juce::MidiMessage::noteOff (10, 36) });
            expect (rolling && endedAlone && goesOn && ! r.p->isPercLaneRollingForTest (0),
                    "a rolling pad's keyboard unplugged: the roll ends; held on a second keyboard too, it goes on until that one lets go");
            r.p->setPercKitForTest (nullptr);
            r.set (ID::percOn, 0.0f);
            replug (1);
            r.p->setDeviceRowForTest (1, nullptr, SP::kFollow);
            r.p->setDeviceRowForTest (2, nullptr, SP::kPinB);
            r.run (0.05);
        }
        {   // (d) no SPLIT, selection B, keyboard 3 pinned A: HOLD's drone on A, a held pinned-A key on A, a following key held on B.
            r.set (ID::layerMode, 0.0f);
            r.set (ID::layerFocus, 1.0f);
            r.run (0.02);
            r.p->setHold (true);
            r.run (0.05);
            const int droneA = downOn (false, SP::kDroneChannel), droneB = downOn (true, SP::kDroneChannel);
            dev (3, { on (64) });
            dev (3, { off (64) });
            r.run (0.05);
            const int pinnedA = downOn (false, ch3), pinnedB = downOn (true, ch3);
            dev (1, { on (67) });
            dev (1, { off (67) });
            r.run (0.05);
            const int followB = downOn (true, ch1), followA = downOn (false, ch1);
            r.p->setHold (false);
            r.run (0.05);
            r.set (ID::layerFocus, 0.0f);
            r.run (0.05);
            expect (droneA >= 1 && droneB == 0 && pinnedA == 1 && pinnedB == 0 && followB == 1 && followA == 0
                        && r.p->layerKeysDown (false) == 0 && r.p->layerKeysDown (true) == 0,
                    "no SPLIT, selection B, a keyboard pinned A: HOLD's drone on A, its held key on A, a following key held on B");
        }
        {   // (e) the devices field (state.get / voices) and removeSetting.
            const auto d = r.p->describeDevices();
            bool pinnedRow = false;
            if (auto* arr = d.getArray())
                for (const auto& row : *arr)
                    pinnedRow = pinnedRow || ((int) row["slot"] == 2 && row["layer"].toString() == "B" && (bool) row["enabled"]);
            expect (d.isArray() && d.size() >= 3 && pinnedRow, "describeDevices: the keyboard pinned to B reports layer 'B' and its slot 2");
            // In the selftest's own Settings.json (9.6: the test root, no longer the player's file).
            PresetIO::setSetting ("SelftestRemovedKey", "2");
            const bool written = PresetIO::getSetting ("SelftestRemovedKey") == "2";
            PresetIO::removeSetting ("SelftestRemovedKey");
            expect (written && PresetIO::getSetting ("SelftestRemovedKey").isEmpty() && PresetIO::settingsFile().existsAsFile(),
                    "removeSetting drops the key, the file stays");
            juce::ignoreUnused (ch2);
        }
    }

    // Story 22.24 - the sustain pedal (CC 64) from the keyboards, injected through the device seams
    // (no pedal on the desk yet). Counts: voices that render, voices the pedal holds (key up, not
    // releasing), and the channels a new note would be held on (a probe note per channel).
    void sustainPedalChecks()
    {
        using namespace Parameters;
        using SP = SynthyProcessor;
        std::cout << "Sustain pedal (22.24)" << std::endl;
        const juce::String bp (Modules::kLayerBPrefix);
        auto on    = [] (int n) { return juce::MidiMessage::noteOn (1, n, 0.8f); };
        auto off   = [] (int n) { return juce::MidiMessage::noteOff (1, n); };
        auto pedal = [] (int v) { return juce::MidiMessage::controllerEvent (1, 64, v); };
        auto fresh = [] (Rig& r)
        {
            r.p->allowDroneForTest();
            r.run (0.05);
            r.p->setDeviceRowForTest (1, nullptr, SP::kFollow);
            r.run (0.02);
        };
        auto dev = [] (Rig& r, int slot, std::initializer_list<juce::MidiMessage> msgs)
        {
            for (const auto& m : msgs) r.p->injectDeviceMidiForTest (slot, m, 0);
            r.block();
        };
        auto active = [] (Rig& r, bool b = false) { return r.p->activeVoicesForTest (b); };
        auto held   = [] (Rig& r, bool b = false) { return r.p->pedalHeldVoicesForTest (b); };
        // The notes a layer's ARP plays (its pattern channel, key down) over `seconds`.
        auto arpNotes = [] (Rig& r, bool layerB, double seconds)
        {
            std::set<int> notes;
            for (int i = 0; i < (int) (seconds * kSampleRate / kBlock); ++i)
            {
                r.block();
                const auto v = r.p->describeVoices();
                if (const auto* arr = v[layerB ? "b" : "a"].getArray())
                    for (const auto& x : *arr)
                        if ((int) x["channel"] == (layerB ? SP::kPatternChannelB : SP::kPatternChannel) && (bool) x["keyDown"])
                            notes.insert ((int) x["note"]);
            }
            return notes;
        };

        {   // AC 1 / 2: sustain and release; the threshold
            Rig r; fresh (r);
            dev (r, 1, { on (60), on (64), on (67) });
            dev (r, 1, { pedal (127) });
            dev (r, 1, { off (60), off (64), off (67) });
            r.run (0.5);
            const int a1 = active (r), h1 = held (r);
            dev (r, 1, { pedal (0) });
            const int h2 = held (r);
            r.run (1.0);
            expect (a1 == 3 && h1 == 3 && h2 == 0 && active (r) == 0 && r.p->layerKeysDown (false) == 0,
                    "22.24 pedal: a chord rings past its keys while the pedal is down, releases on the lift");
            dev (r, 1, { pedal (63) });
            dev (r, 1, { on (60) }); dev (r, 1, { off (60) });
            r.run (0.6);
            const int at63 = active (r);
            dev (r, 1, { pedal (64) });
            dev (r, 1, { on (60) }); dev (r, 1, { off (60) });
            r.run (0.6);
            const int at64 = held (r);
            dev (r, 1, { pedal (0) });
            r.run (1.0);
            expect (at63 == 0 && at64 == 1 && active (r) == 0, "22.24 pedal: CC 64 = 63 does not hold, 64 does");
        }
        {   // AC 3: two keyboards, each pedal holds its own notes - pinned A / B, then both following with SPLIT
            Rig r; fresh (r);
            r.p->setDeviceRowForTest (1, nullptr, SP::kPinA);
            r.p->setDeviceRowForTest (2, nullptr, SP::kPinB);
            r.run (0.05);
            dev (r, 1, { on (60) }); dev (r, 2, { on (48) });
            dev (r, 1, { pedal (127) });
            dev (r, 1, { off (60) }); dev (r, 2, { off (48) });
            r.run (1.0);
            const int aHeld = held (r), bActive = active (r, true);
            dev (r, 1, { pedal (0) });
            dev (r, 2, { pedal (127) });
            dev (r, 1, { on (62) }); dev (r, 2, { on (50) });
            dev (r, 1, { off (62) }); dev (r, 2, { off (50) });
            r.run (1.0);
            const int bHeld = held (r, true), aActive = active (r);
            dev (r, 2, { pedal (0) });
            r.run (1.0);
            expect (aHeld == 1 && bActive == 0 && bHeld == 1 && aActive == 0 && active (r) == 0 && active (r, true) == 0,
                    "22.24 pedal: keyboard on A holds only A's note, keyboard on B only B's");
            r.p->setDeviceRowForTest (1, nullptr, SP::kFollow);
            r.p->setDeviceRowForTest (2, nullptr, SP::kFollow);
            r.set (ID::layerMode, 2.0f); r.set (ID::splitNote, 60.0f);
            r.run (0.05);
            dev (r, 1, { on (72) }); dev (r, 2, { on (48) });
            dev (r, 1, { pedal (127) });
            dev (r, 1, { off (72) }); dev (r, 2, { off (48) });
            r.run (1.0);
            const int sA = held (r), sB = active (r, true);
            dev (r, 1, { pedal (0) });
            r.run (1.0);
            r.set (ID::layerMode, 0.0f);
            expect (sA == 1 && sB == 0 && active (r) == 0, "22.24 pedal, SPLIT: one keyboard's pedal holds its own note only");
        }
        {   // AC 4: the ARP plays the pedalled keys; replace rule per keyboard and lane
            Rig r; fresh (r);
            r.set (ID::arpOn, 1.0f); r.set (ID::arpOctaves, 1.0f);
            r.run (0.05);
            dev (r, 1, { on (60), on (64) });
            dev (r, 1, { pedal (127) });
            dev (r, 1, { off (60), off (64) });
            const auto during = arpNotes (r, false, 1.0);
            dev (r, 1, { on (67) }); dev (r, 1, { off (67) });   // a new key after the release replaces the chord
            r.run (0.3);
            const auto replaced = arpNotes (r, false, 1.0);
            dev (r, 1, { pedal (0) });
            r.run (0.5);
            const auto after = arpNotes (r, false, 0.5);
            expect (during.count (60) == 1 && during.count (64) == 1, "22.24 ARP: chord let go under the pedal - the arpeggio goes on");
            expect (replaced == std::set<int> { 67 }, "22.24 ARP: a new key after the release replaces the pedalled chord");
            expect (after.empty(), "22.24 ARP: pedal up - the arpeggio stops");

            r.p->setDeviceRowForTest (2, nullptr, SP::kFollow);   // a second keyboard's key joins
            r.run (0.05);
            dev (r, 1, { on (60) }); dev (r, 1, { pedal (127) }); dev (r, 1, { off (60) });
            dev (r, 2, { on (67) });
            r.run (0.1);
            const auto joined = arpNotes (r, false, 1.0);
            dev (r, 2, { off (67) }); dev (r, 1, { pedal (0) });
            r.run (0.5);
            expect (joined.count (60) == 1 && joined.count (67) == 1, "22.24 ARP: another keyboard's key joins the pedalled chord");

            r.set (ID::layerMode, 2.0f); r.set (ID::splitNote, 60.0f);   // SPLIT: each side its own ARP
            setParam (*r.p, bp + ID::arpOn, 1.0f); setParam (*r.p, bp + ID::arpOctaves, 1.0f);
            r.run (0.05);
            dev (r, 1, { on (48), on (52) }); dev (r, 1, { pedal (127) }); dev (r, 1, { off (48), off (52) });
            dev (r, 1, { on (72) });
            r.run (0.1);
            const auto left = arpNotes (r, true, 1.0);
            dev (r, 1, { off (72) }); dev (r, 1, { pedal (0) });
            r.run (0.5);
            r.set (ID::layerMode, 0.0f);
            expect (left.count (48) == 1 && left.count (52) == 1, "22.24 ARP, SPLIT: a right-hand key leaves the left side's pedalled chord");
        }
        {   // AC 5: HOLD off and a new HOLD chord hand the notes to the pedal; no stacking after the lift
            Rig r; fresh (r);
            r.p->setHold (true);
            r.run (0.05);
            dev (r, 1, { on (60), on (64) });
            dev (r, 1, { pedal (127) });
            dev (r, 1, { off (60), off (64) });
            r.run (0.1);
            r.p->setHold (false);
            r.run (1.0);
            const int handed = held (r);
            dev (r, 1, { pedal (0) });
            r.run (1.0);
            const int lifted = active (r);
            r.p->setHold (true);
            r.run (0.05);
            dev (r, 1, { on (60) }); dev (r, 1, { off (60) });
            dev (r, 1, { pedal (127) });
            dev (r, 1, { on (62) }); dev (r, 1, { off (62) });   // a new HOLD chord: 60 goes to the pedal
            r.run (1.0);
            const int both = active (r), pedalled = held (r);
            dev (r, 1, { pedal (0) });
            r.run (1.0);
            const int kept = active (r);
            r.p->setHold (false);
            r.run (1.0);
            expect (handed == 2 && lifted == 0, "22.24 HOLD off with the pedal down: the chord rings until the lift, then releases");
            expect (both == 2 && pedalled == 1 && kept == 1 && active (r) == 0,
                    "22.24 new HOLD chord under the pedal: the old note rings until the lift, the held one stays, nothing stacks");
        }
        {   // AC 6: step preview, figure start and KEYBOARD off cut the held chord, pedal or not
            Rig r; fresh (r);
            auto holdChord = [&]
            {
                r.p->setHold (true);
                r.run (0.05);
                dev (r, 1, { on (60), on (64) });
                dev (r, 1, { pedal (127) });
                dev (r, 1, { off (60), off (64) });
                r.run (0.1);
            };
            holdChord();
            r.block ({ { 0, juce::MidiMessage::noteOn (SP::kAuditionChannel, 72, 0.8f) } });
            r.block ({ { 0, juce::MidiMessage::noteOff (SP::kAuditionChannel, 72) } });
            r.run (1.0);
            const int preview = active (r);
            dev (r, 1, { pedal (0) });
            r.run (0.5);
            holdChord();
            r.p->startSeqLatch (0, 60);   // STEP SEQ off: nothing plays, HOLD ends
            r.block();
            r.p->stopSeqLatch();
            r.run (1.0);
            const int figure = active (r);
            dev (r, 1, { pedal (0) });
            r.run (0.5);
            holdChord();
            r.set (ID::keyboardOn, 0.0f);
            r.run (1.0);
            const int keyboardOff = active (r);
            r.set (ID::keyboardOn, 1.0f);
            dev (r, 1, { pedal (0) });
            r.run (0.5);
            expect (preview == 0, "22.24 cut: a step preview ends the held chord despite the pedal");
            expect (figure == 0, "22.24 cut: a figure starting ends the held chord despite the pedal");
            expect (keyboardOff == 0, "22.24 cut: KEYBOARD off ends the held chord despite the pedal");
            // The left HOLD side goes (SPLIT off, nothing pinned): its chord is cut, pedal or not.
            r.set (ID::layerMode, 2.0f); r.set (ID::splitNote, 60.0f);
            r.run (0.05);
            r.p->setHoldLeft (true);
            r.run (0.05);
            dev (r, 1, { on (48), on (52) });
            dev (r, 1, { pedal (127) });
            dev (r, 1, { off (48), off (52) });
            r.run (0.1);
            const int leftHeld = active (r, true);
            r.set (ID::layerMode, 0.0f);
            r.run (1.5);
            const int leftGone = active (r, true);
            dev (r, 1, { pedal (0) });
            r.run (0.5);
            expect (leftHeld == 2 && leftGone == 0, "22.24 cut: SPLIT off ends the left HOLD side's chord despite the pedal");
        }
        {   // AC 6: the split moves under a key the right HOLD side keeps - pressed again it is the
            // left side's, and the right side's voice is cut, pedal or not (latchHeldKey)
            Rig r; fresh (r);
            r.set (ID::layerMode, 2.0f); r.set (ID::splitNote, 60.0f);
            r.run (0.05);
            r.p->setHold (true);
            r.run (0.05);
            dev (r, 1, { on (64) });
            dev (r, 1, { pedal (127) });
            dev (r, 1, { off (64) });
            r.run (0.1);
            // A key's voice on a layer (the HOLD drone, channel 16, left out: it comes back with 64).
            auto keySounds = [&r] (bool layerB, int n)
            {
                const auto v = r.p->describeVoices();
                if (const auto* arr = v[layerB ? "b" : "a"].getArray())
                    for (const auto& x : *arr)
                        if ((int) x["note"] == n && (int) x["channel"] != SP::kDroneChannel) return true;
                return false;
            };
            const bool keptA = keySounds (false, 64);
            r.set (ID::splitNote, 70.0f);   // 64 now lies left of the split (layer B)
            r.run (0.05);
            dev (r, 1, { on (64) });
            r.run (1.5);
            // Without the cut the right side's 64 got its note-off under the pedal and rang on.
            const bool cutA = ! keySounds (false, 64) && held (r) == 0;
            const bool playsB = keySounds (true, 64);
            dev (r, 1, { off (64) }); dev (r, 1, { pedal (0) });
            r.p->setHold (false);
            r.run (1.5);
            r.set (ID::layerMode, 0.0f);
            expect (keptA && cutA && playsB && active (r) == 0 && active (r, true) == 0,
                    "22.24 cut: the split moved under a HOLD key - pressed again on the other side, the old side's voice ends despite the pedal");
        }
        {   // AC 7: mono glide stays mono under the pedal
            Rig r; fresh (r);
            r.set (ID::glideOn, 1.0f); r.set (ID::glideMode, 0.0f);
            r.run (0.05);
            dev (r, 1, { pedal (127) });
            dev (r, 1, { on (60) }); dev (r, 1, { off (60) });
            dev (r, 1, { on (62) });
            r.run (1.0);
            const int stepped = active (r);
            dev (r, 1, { on (64) });   // legato: 62 is still down
            r.run (1.0);
            const int legato = active (r);
            dev (r, 1, { off (62), off (64) });
            dev (r, 1, { pedal (0) });
            r.run (1.0);
            expect (stepped == 1 && legato == 1 && active (r) == 0, "22.24 mono glide under the pedal: one voice (key up, then legato)");
            dev (r, 1, { pedal (127) });
            dev (r, 1, { on (60) });
            dev (r, 1, { off (60), on (62) });   // the old key up and the next one down in one block
            r.run (1.0);
            const int sameBlock = active (r);
            dev (r, 1, { off (62) }); dev (r, 1, { pedal (0) });
            r.run (1.0);
            expect (sameBlock == 1 && active (r) == 0, "22.24 mono glide under the pedal: old key up + next key down in one block - one voice");
        }
        {   // AC 8: a pedal cycle during the release does not lengthen the tail
            Rig r; fresh (r);
            auto tail = [&] (bool cycle)
            {
                dev (r, 1, { on (60) });
                r.run (0.1);
                dev (r, 1, { off (60) });
                int blocks = 1;
                if (cycle) { dev (r, 1, { pedal (127) }); dev (r, 1, { pedal (0) }); blocks += 2; }
                for (; active (r) > 0 && blocks < 1000; ++blocks) r.block();
                return blocks;
            };
            const int plain = tail (false), cycled = tail (true);
            std::cout << "        tail " << plain << " blocks plain, " << cycled << " with a pedal cycle" << std::endl;
            expect (plain > 3 && std::abs (plain - cycled) <= 1, "22.24 pedal: the tail is as long with a pedal cycle as without (no double release)");
        }
        {   // AC 9: a keyboard that goes with its pedal down leaves nothing hanging
            Rig r; fresh (r);
            dev (r, 1, { on (60) }); dev (r, 1, { pedal (127) }); dev (r, 1, { off (60) });
            r.p->setDeviceRowForTest (1, nullptr, SP::kPinB);   // its row changes
            r.block();
            r.run (1.0);
            const int rowChange = active (r);
            dev (r, 1, { on (62) }); dev (r, 1, { off (62) });   // the foot is still down: no sustain until pressed again
            r.run (1.0);
            const int noStale = active (r, true);
            dev (r, 1, { pedal (127) }); dev (r, 1, { on (62) }); dev (r, 1, { off (62) });
            r.p->releaseDeviceForTest (1);   // unplugged
            r.block();
            r.p->releaseDeviceForTest (-1);
            r.run (1.0);
            expect (rowChange == 0 && noStale == 0 && active (r, true) == 0 && r.p->carrierPedalsForTest() == 0,
                    "22.24 release: row change and unplug with the pedal down - no voice left, no pedal state left");
        }
        {   // AC 10: an overflow input's pedal holds nothing
            Rig r; fresh (r);
            r.block ({ { 0, on (60) } });
            r.p->injectOverflowMidiForTest (pedal (127), 0);
            r.p->injectOverflowMidiForTest (juce::MidiMessage::controllerEvent (1, 66, 127), 0);
            r.block();
            r.block ({ { 0, off (60) } });
            r.run (1.0);
            expect (active (r) == 0 && (r.p->sustainedChannelsForTest (false) & 2u) == 0,
                    "22.24 overflow input: its CC 64 / 66 hold no channel-1 note");
        }
        {   // AC 11: panics and preset-load kills leave no voice and no pedal behind, on A and B
            Rig r; fresh (r);
            r.set (ID::layerFocus, 2.0f);   // A+B: both layers play the keyboard
            r.run (0.05);
            auto setUp = [&]
            {
                dev (r, 1, { pedal (127) });
                r.block ({ { 0, pedal (127) } });   // channel 1 (no-device path) too
                dev (r, 1, { on (60) }); dev (r, 1, { off (60) });
                r.block ({ { 0, on (64) } }); r.block ({ { 0, off (64) } });
                r.run (0.1);
            };
            auto clean = [&] (const char* what)
            {
                r.run (1.5);
                const bool silent = active (r) == 0 && active (r, true) == 0;
                const bool noPedal = (r.p->sustainedChannelsForTest (false) & 0x3FEu) == 0 && (r.p->sustainedChannelsForTest (true) & 0x3FEu) == 0;
                dev (r, 1, { on (62) }); dev (r, 1, { off (62) });
                r.run (1.5);
                expect (silent && noPedal && active (r) == 0 && active (r, true) == 0 && r.p->carrierPedalsForTest() == 0, what);
            };
            setUp();
            const int beforeA = held (r), beforeB = held (r, true);
            dev (r, 1, { juce::MidiMessage::allNotesOff (1) });
            clean ("22.24 panic: a keyboard's CC 123 - no voice, no pedal on A or B");
            expect (beforeA == 2 && beforeB == 2, "22.24 panic set-up: both layers hold the two notes");
            setUp();
            dev (r, 1, { juce::MidiMessage::allSoundOff (1) });
            clean ("22.24 panic: a keyboard's CC 120 - no voice, no pedal on A or B");
            setUp();
            r.block ({ { 0, juce::MidiMessage::allNotesOff (1) } });
            clean ("22.24 panic: channel 1 - no voice, no pedal on A or B");
            setUp();
            r.p->setPresetLoading (true); r.block(); r.p->setPresetLoading (false);
            clean ("22.24 preset load (kill 1): no voice, no pedal on A or B");
            setUp();
            r.p->setLoadKeepsLayerB (true);
            r.p->setPresetLoading (true); r.block(); r.p->setPresetLoading (false);
            r.p->setLoadKeepsLayerB (false);
            clean ("22.24 preset load keeping B (kill 2): no voice, no pedal on A or B");
            r.set (ID::layerFocus, 0.0f);
        }
        {   // AC 12: layer B learns the pedal's state when it starts
            Rig r; fresh (r);
            r.run (0.5);
            dev (r, 1, { pedal (127) });   // selection A: B silent, it misses this
            r.set (ID::layerFocus, 1.0f);
            r.run (0.05);
            dev (r, 1, { on (60) }); dev (r, 1, { off (60) });
            r.run (1.0);
            const int bHeld = held (r, true);
            dev (r, 1, { pedal (0) });
            r.run (1.5);
            dev (r, 1, { pedal (127) });   // B gets this one ...
            r.set (ID::layerFocus, 0.0f);
            r.run (0.5);
            dev (r, 1, { pedal (0) });     // ... but not the lift
            r.set (ID::layerFocus, 1.0f);
            r.run (0.05);
            dev (r, 1, { on (60) }); dev (r, 1, { off (60) });
            r.run (1.5);
            r.set (ID::layerFocus, 0.0f);
            expect (bHeld == 1, "22.24 layer B started with the pedal down: B's note sustains");
            expect (active (r, true) == 0, "22.24 pedal lifted while B was silent: B's note does not sustain");
        }
        {   // AC 13: CC 64 moves no knob (a profile maps CC 74 here)
            Rig r; fresh (r);
            ControllerProfiles::Profile knobs;
            ControllerProfiles::parseText (R"({ "name": "knobs", "controls": [ { "name": "cutoff", "cc": 74, "param": "filterCutoff", "takeover": "jump" } ] })",
                                           "knobs", nullptr, knobs);
            r.p->setDeviceRowForTest (1, &knobs, SP::kFollow);
            r.block();
            auto* cut = r.p->getAPVTS().getParameter (ID::filterCutoff);
            cut->setValueNotifyingHost (0.5f);
            dev (r, 1, { pedal (127) });
            r.p->pollControllersForTest();
            const float v = cut->getValue();
            dev (r, 1, { pedal (0) });
            r.p->pollControllersForTest();
            expect (std::abs (v - 0.5f) < 1.0e-3f && std::abs (cut->getValue() - 0.5f) < 1.0e-3f, "22.24 pedal: CC 64 moves no knob");
        }
        {   // Scope 12: the no-device path (a DAW track) - CC 64 on channel 1 holds, natively
            Rig r;
            r.run (0.05);
            r.block ({ { 0, pedal (127) } });
            r.block ({ { 0, on (60) } }); r.block ({ { 0, off (60) } });
            r.run (1.0);
            const int h = held (r);
            r.block ({ { 0, pedal (0) } });
            r.run (1.0);
            expect (h == 1 && active (r) == 0, "22.24 no-device path (DAW track): CC 64 on channel 1 holds until the lift");
        }
    }

    // Story 22.21 - the MPK Mini IV: one profile on both of its ports, Shift shared by "device",
    // knob 8 picks by position ("takeover": "jump" on @select), STOP/PLAY as one button.
    void mpkChecks()
    {
        using namespace Parameters;
        using SP = SynthyProcessor;
        using CP = ControllerProfiles;
        using MC = CP::ModuleControl;
        using Frame = SP::ControllerFrame;
        std::cout << "MPK Mini IV profile (22.21)" << std::endl;
        Rig r;
        r.run (0.05);
        auto known = [&r] (const juce::String& id) { return r.p->getAPVTS().getParameter (id) != nullptr; };

        // --- the shipped file ----------------------------------------------------------------
        std::vector<CP::Profile> shipped;
        for (int i = 0; i < ControllerProfileFiles::namedResourceListSize; ++i)
        {
            int size = 0;
            const char* data = ControllerProfileFiles::getNamedResource (ControllerProfileFiles::namedResourceList[i], size);
            CP::Profile p;
            if (data != nullptr && CP::parseText (juce::String::fromUTF8 (data, size), "?", known, p))
                shipped.push_back (std::move (p));
        }
        std::sort (shipped.begin(), shipped.end(), [] (const CP::Profile& a, const CP::Profile& b) { return a.name.compareIgnoreCase (b.name) < 0; });
        const CP::Profile* mpkP = nullptr;
        const CP::Profile* minilabP = nullptr;
        for (const auto& p : shipped)
        {
            if (p.name == "MPK Mini IV") mpkP = &p;
            if (p.name == "MiniLab 3")   minilabP = &p;
        }
        expect (mpkP != nullptr && minilabP != nullptr, "MPK Mini IV and MiniLab 3 ship");
        if (mpkP == nullptr || minilabP == nullptr)
            return;
        const auto shippedMpk = *mpkP;
        const auto minilab = *minilabP;
        auto has = [&] (CP::Kind k, int cc, CP::Takeover t = CP::Takeover::Scale, bool checkT = false)
        {
            for (const auto& c : shippedMpk.controls)
                if (c.kind == k && c.cc == cc && c.channel == 1 && (! checkT || c.takeover == t))
                    return true;
            return false;
        };
        bool knobs = true;
        for (int n = 1; n <= 7; ++n)
        {
            bool found = false;
            for (const auto& c : shippedMpk.controls)
                found = found || (c.kind == CP::Kind::Module && c.moduleSlot == n && c.cc == 23 + n && c.channel == 1
                                  && c.takeover == CP::Takeover::Relative && c.param.isNotEmpty());
            knobs = knobs && found;
        }
        expect (shippedMpk.controls.size() == 13 && shippedMpk.device == "MPK Mini IV" && shippedMpk.drumChannel == 10 && shippedMpk.pads.size() == 4
                    && ! shippedMpk.minilab3Leds && shippedMpk.mpkDisplay && shippedMpk.displayPort == "DAW Port" && shippedMpk.padPort == "MIDI Port"
                    && knobs && has (CP::Kind::Select, 31, CP::Takeover::Relative, true) && has (CP::Kind::Shift, 17) && has (CP::Kind::PlayStop, 76)
                    && has (CP::Kind::Record, 77) && has (CP::Kind::Power, 78) && has (CP::Kind::Tap, 82),
                "MPK Mini IV parses whole (22.22, DAW mode): knobs 1-7 @module relative (fallbacks), knob 8 relative @select, five buttons, pads, device, display, ports");
        // 22.22: the shipped profile is a DAW-mode one now; the 22.21 checks below run on its PLUGIN-mode
        // form (absolute knobs, jump select - still a profile option, no factory profile uses it).
        auto mpk = shippedMpk;
        for (auto& c : mpk.controls)
        {
            if (c.kind == CP::Kind::Module) c.takeover = CP::Takeover::Scale;
            if (c.kind == CP::Kind::Select) c.takeover = CP::Takeover::Jump;
        }
        mpk.mpkDisplay = false;
        mpk.displayPort.clear();
        mpk.padPort.clear();
        {   // the pads' notes / targets and the knobs' fallbacks (= the MiniLab 3's of the same slot)
            bool pads = mpk.pads.size() == 4;
            const std::pair<int, CP::PadTarget> want[] = { { 44, CP::PadTarget::SeqA }, { 45, CP::PadTarget::SeqB }, { 46, CP::PadTarget::Perc },
                                                           { 47, CP::PadTarget::PercPlayStop } };   // 22.26
            for (size_t i = 0; pads && i < 4; ++i)
                pads = mpk.pads[i].note == want[i].first && mpk.pads[i].target == want[i].second;
            bool fallbacks = true;
            for (const auto& m : mpk.controls)
                if (m.kind == CP::Kind::Module)
                {
                    bool same = false;
                    for (const auto& l : minilab.controls)
                        same = same || (l.kind == CP::Kind::Module && l.moduleSlot == m.moduleSlot && l.param == m.param);
                    fallbacks = fallbacks && same;
                }
            expect (pads && fallbacks, "MPK Mini IV: pads 44 / 45 / 46 = STEP SEQ A / B, PERC; knob fallbacks as the MiniLab 3's");
        }
        bool minilabRelative = true;
        for (const auto& c : minilab.controls)
            if (c.kind == CP::Kind::Select)
                minilabRelative = minilabRelative && c.takeover != CP::Takeover::Jump;
        expect (minilabRelative && minilab.device.isEmpty(), "MiniLab 3: its selector stays relative, no device key");
        auto picked = [&] (const char* port)
        {
            const int i = CP::pick (shipped, juce::StringArray (port), {});
            return i >= 0 ? shipped[(size_t) i].name : juce::String();
        };
        expect (picked ("MPK mini IV") == "MPK Mini IV" && picked ("MIDIIN2 (MPK mini IV)") == "MPK Mini IV"
                    && picked ("MPK mini IV MIDI Port") == "MPK Mini IV" && picked ("MPK mini IV DAW Port") == "MPK Mini IV"
                    && picked ("2 - MPK mini IV DAW Port") == "MPK Mini IV" && picked ("MIDIIN3 (MPK mini IV)") == "MPK Mini IV"
                    && picked ("Minilab3 MIDI") == "MiniLab 3" && picked ("Some Synth") == CP::kGenericName,
                "pick: every MPK port name (with and without Akai's driver) gets MPK Mini IV; MiniLab and Generic unchanged");
        {
            CP::Profile ps;
            const bool ok = CP::parseText (R"({ "name": "ps", "device": "  Box  ", "controls": [ { "name": "b", "cc": 5, "param": "@playStop" } ] })", "ps", nullptr, ps);
            CP::Target t;
            expect (ok && ps.controls.size() == 1 && ps.controls[0].kind == CP::Kind::PlayStop && ps.device == "Box"
                        && ! CP::fixedTarget (ps.controls[0], 0, t),
                    "@playStop parses to Kind::PlayStop (no fixed parameter); device is trimmed");
        }
        auto cc = [&r] (int slot, int num, int val) { r.p->injectDeviceMidiForTest (slot, juce::MidiMessage::controllerEvent (1, num, val), 0); };
        auto tick = [&r] { r.block(); r.p->pollControllersForTest(); };
        auto sel = [&r] { return r.p->getControllerSelection(); };
        r.p->setDeviceRowForTest (0, &mpk, SP::kFollow);   // the MIDI port
        r.p->setDeviceRowForTest (1, &mpk, SP::kFollow);   // the DAW port
        r.block();   // the row changes release the slots first
        expect (r.p->shiftPeersForTest (0) == 0b10u && r.p->shiftPeersForTest (1) == 0b01u, "two slots on one device: each is the other's Shift peer");
        auto knob = [] (const char* id, int bank) { MC m { id, CP::ControlKind::Knob, 0 }; m.bank = bank; return m; };
        Frame a { "a", false, { knob ("filterCutoff", 0), knob ("filterReso", 0), knob ("attack", 0), knob ("decay", 0), knob ("sustain", 0),
                                knob ("release", 0), knob ("lfo1Rate", 0), knob ("lfo1Depth", 1) } };   // two banks
        Frame b { "b", false, { knob ("chorusMix", 0) } }, c { "c", false, { knob ("delayMix", 0) } }, d { "d", false, { knob ("reverbMix", 0) } };
        r.p->setControllerFrames ({ a, b, c, d });
        {   // the marked module across a restart
            r.p->clearControllerSelection();
            r.p->setMarkedRestoreForTest ("a|A|1");
            tick();
            const bool restored = sel().valid && sel().entryId == "a" && sel().bank == 1 && r.p->markedModuleSettingForTest() == "a|A|1";
            r.p->clearControllerSelection();
            r.p->setMarkedRestoreForTest ("gone|A|0");
            tick();
            // 22.23 (R7): a module on no frame is restored all the same - inactive, remembered.
            const bool goneQuiet = sel().valid && ! sel().active && r.p->markedModuleSettingForTest() == "gone|A|0";
            r.p->selectControllerModule ("b", false);
            r.p->setMarkedRestoreForTest ("c|B|0");   // only on A here: marked there - unless the player marked one first
            tick();
            const bool playerFirst = sel().entryId == "b";
            r.p->clearControllerSelection();
            r.p->setMarkedRestoreForTest ("c|B|0");
            tick();
            expect (restored && goneQuiet && playerFirst && sel().entryId == "c" && ! sel().frameLayerB
                        && r.p->getControllerSelection (1).entryId == "c",
                    "marked module restored after a restart (bank too); gone = inactive; the player's own mark wins; an old file seeds both marks");
        }
        r.p->clearControllerSelection();
        cc (0, 31, 10); tick();
        const bool firstQuiet = ! sel().valid;
        cc (0, 31, 18); tick();    // nothing selected, one step right: the first module
        const bool firstPicked = sel().valid && sel().entryId == "a";
        cc (0, 31, 22); tick();    // half a step: nothing
        const bool halfQuiet = sel().entryId == "a";
        cc (0, 31, 26); tick();    // the rest of the step: the next module
        const bool stepped = sel().entryId == "b";
        cc (0, 31, 90); tick();    // a fast turn: many steps, clamped at the last
        const bool clamped = sel().entryId == "d";
        expect (firstQuiet && firstPicked && halfQuiet && stepped && clamped,
                "jump select: first message only the reference; kJumpModuleStep of travel = one module, never past the last");
        cc (0, 31, 82); tick();    // back one step
        const bool back = sel().entryId == "c";
        cc (0, 31, 0); tick();     // the knob's start: the first module
        const bool toFirst = sel().entryId == "a";
        cc (0, 31, 127); tick();   // the knob's end: the last module
        const bool toLast = sel().entryId == "d";
        cc (0, 31, 127); tick();   // its end again (sent once at the device - and again it moves nothing)
        cc (0, 31, 119); tick();   // from the end one step back
        expect (back && toFirst && toLast && sel().entryId == "c", "jump select: 0 / 127 jump to the first / last module, from there it steps back");
        r.p->clearControllerSelection();
        cc (0, 31, 111); tick();
        expect (sel().valid && sel().entryId == "d", "jump select, nothing selected: a step left picks the last module");
        r.p->selectControllerModule ("b", false);
        cc (0, 31, 119); tick();
        expect (sel().entryId == "c", "jump select: after a click it steps on from the clicked module");
        r.p->selectControllerModule ("a", false);
        cc (0, 31, 50); tick();    // a fresh reference for the Shift part (back 69 units: clamped at the first)

        cc (1, 17, 127); tick();   // SHIFT on the DAW port
        const bool peerShift = r.p->shiftHeldForTest (0) && r.p->shiftHeldForTest (1);
        cc (0, 31, 52); tick();    // under Shift: the bank steps relatively (A has two) - 2 units are no step
        const bool bankQuiet = sel().entryId == "a" && sel().bank == 0;
        cc (0, 31, 64); tick();    // a second tick under Shift: 12 units of travel in all = the next bank
        const bool bankPicked = sel().entryId == "a" && sel().bank == 1;
        cc (0, 31, 76); tick();    // another step past the last bank: round to the first
        const bool bankWrapped = sel().entryId == "a" && sel().bank == 0;
        cc (0, 31, 64); tick();    // and back the other way: round to the last
        const bool bankBack = sel().entryId == "a" && sel().bank == 1;
        {   // as at the device: one unit per tick, many ticks
            int v = 64;
            for (int i = 0; i < 13; ++i) { cc (0, 31, ++v); tick(); }
        }
        const bool bankSlow = sel().entryId == "a" && sel().bank == 0;   // 13 units one by one: one step, round to the first
        cc (0, 31, 64); tick();
        cc (1, 17, 0); tick();
        expect (peerShift && bankQuiet && bankPicked && bankWrapped && bankBack && bankSlow && ! r.p->shiftHeldForTest (0),
                "shared Shift: SHIFT on the DAW port makes knob 8 on the MIDI port step the bank, across ticks, wrapping round both ways");
        cc (0, 31, 66); tick();    // Shift released: 2 units, no module step - bank travel does not carry over
        const bool noJumpAfterShift = sel().entryId == "a" && sel().bank == 1;
        cc (0, 31, 74); tick();
        expect (noJumpAfterShift && sel().entryId == "b", "after Shift the knob steps the module again from where Shift left it");
        r.p->setControllerFrames ({ a, b });   // two modules now: the end is the second
        cc (0, 31, 127); tick();
        expect (sel().entryId == "b", "jump select: the knob's end follows a changed module count");
        r.p->setControllerFrames ({ a, b, c, d });

        // A tick with a plain and a held value while Shift is held (plain knob, then SHIFT, then the
        // knob under Shift - three blocks, one poll): the held one only, the plain is dropped.
        r.p->selectControllerModule ("a", false);
        cc (0, 31, 20); tick();   // reference: module segment 0
        cc (0, 31, 120); r.block();   // plain: alone it would step to "d"
        cc (1, 17, 127); r.block();
        cc (0, 31, 32); tick();       // held: 12 units from the reference = the next bank
        const bool mixedHeld = sel().entryId == "a" && sel().bank == 1;
        cc (1, 17, 0); tick();
        expect (mixedHeld, "a tick with a plain and a held knob value under Shift takes the held one - no module jump");

        // The relative selector (a MiniLab-like profile with a device key) under a peer's Shift: the
        // bank reference must survive from one tick to the next (it is reset while Shift is up -
        // read as the device's Shift, not the slot's own).
        {
            CP::Profile rel;
            CP::parseText (R"({ "name": "rel", "device": "X", "controls": [ { "name": "sel", "cc": 40, "channel": 1, "param": "@select" },
                                                                          { "name": "sh", "cc": 17, "channel": 1, "param": "@shift" } ] })", "rel", nullptr, rel);
            r.p->setDeviceRowForTest (0, &rel, SP::kFollow);
            r.p->setDeviceRowForTest (1, &rel, SP::kFollow);
            r.block();
            r.p->setControllerFrames ({ a, b, c, d });
            r.p->selectControllerModule ("a", false);
            cc (1, 17, 127); tick();
            cc (0, 40, 60); tick();                        // under Shift: only the reference
            cc (0, 40, 60 + CP::kBankStep); tick();        // a later tick: one bank step
            const bool relBank = sel().entryId == "a" && sel().bank == 1;
            cc (1, 17, 0); tick();
            expect (relBank, "relative selector, Shift held on a peer input: the bank steps across ticks");
            r.p->setDeviceRowForTest (0, &mpk, SP::kFollow);
            r.p->setDeviceRowForTest (1, &mpk, SP::kFollow);
            r.block();
        }

        // Another device's keyboard on the DAW port's slot: no device key, no peer, its Shift is its own.
        CP::Profile other;
        CP::parseText (R"({ "name": "other", "controls": [ { "name": "Shift", "cc": 9, "param": "@shift" } ] })", "other", nullptr, other);
        r.p->setDeviceRowForTest (1, &other, SP::kFollow);
        r.block();
        cc (1, 9, 127); tick();
        expect (r.p->shiftPeersForTest (0) == 0u && r.p->shiftPeersForTest (1) == 0u && r.p->shiftHeldForTest (1) && ! r.p->shiftHeldForTest (0),
                "another device's profile on the slot: no peers - its Shift shifts nothing of the MPK");
        cc (1, 9, 0); tick();
        r.p->setDeviceRowForTest (1, &mpk, SP::kFollow);
        r.block();
        const bool rePeered = r.p->shiftPeersForTest (0) == 0b10u;
        r.p->releaseDeviceForTest (1);   // the DAW port unplugged
        expect (rePeered && r.p->shiftPeersForTest (0) == 0u, "a peer slot freed is nobody's peer any more");
        r.block();
        r.p->releaseDeviceForTest (-1);

        // --- STOP/PLAY -----------------------------------------------------------------------------
        r.p->setDeviceRowForTest (1, &mpk, SP::kFollow);
        r.block();
        r.set (ID::percOn, 0.0f);
        r.p->holdPerc (true);
        const int stops0 = r.p->getTransportStops();
        cc (1, 76, 127); tick();
        const bool played = ! r.p->isPercHeld() && r.p->getTransportStops() == stops0;
        r.set (ID::percOn, 1.0f);   // PERC on, not held: runs (also when nothing is audible)
        cc (1, 76, 127); tick();
        const bool stopped = r.p->isPercHeld() && r.p->getTransportStops() == stops0 + 1;
        r.set (ID::percOn, 0.0f);
        r.p->setSeqRecordArmed (0, true);   // only a step recording armed: counts as running
        cc (1, 76, 127); tick();
        const bool stoppedRec = r.p->getTransportStops() == stops0 + 2;
        r.p->setSeqRecordArmed (0, false);   // the editor would end the cursor; there is none here
        r.set (ID::seqOn, 1.0f);             // PERC off, only a STEP SEQ figure sounding: runs
        r.p->startSeqLatch (0, 60);
        cc (1, 76, 127); tick();
        const bool stoppedSeq = r.p->getTransportStops() == stops0 + 3 && r.p->getSeqResumeRoot (0) == 60;
        r.set (ID::seqOn, 0.0f);
        r.set (ID::percOn, 1.0f);            // PERC on and held: one press plays, a second would stop again
        cc (1, 76, 127); cc (1, 76, 0); cc (1, 76, 127); tick();   // two presses in one tick: one Play
        expect (played && stopped && stoppedRec && stoppedSeq && ! r.p->isPercHeld() && r.p->getTransportStops() == stops0 + 3,
                "STOP/PLAY: stopped -> plays, PERC on -> stops, an armed recording -> stops, a sounding figure -> stops, two presses in a tick = one");

        r.set (ID::percOn, 0.0f);
        r.p->setControllerFrames ({});
        r.p->clearControllerSelection();
        r.p->setDeviceRowForTest (0, nullptr, SP::kFollow);
        r.p->setDeviceRowForTest (1, nullptr, SP::kFollow);
        r.block();
    }

    // Story 22.22 - the MPK Mini IV in DAW mode: its SysEx (golden vectors), two's-complement knobs,
    // the pad copies dropped by port, the display feed's frames and the view's three rows.
    void mpkDisplayChecks()
    {
        using SP = SynthyProcessor;
        using CP = ControllerProfiles;
        using MC = CP::ModuleControl;
        using Frame = SP::ControllerFrame;
        using Bytes = std::vector<juce::uint8>;
        std::cout << "MPK Mini IV display / DAW mode (22.22)" << std::endl;

        // --- pure pieces --------------------------------------------------------------------------
        expect (CP::twosDelta (1) == 1 && CP::twosDelta (63) == 63 && CP::twosDelta (64) == -64
                    && CP::twosDelta (65) == -63 && CP::twosDelta (127) == -1,
                "twosDelta: 1 / 63 right, 64 = -64, 65 = -63, 127 = -1");
        CP::MpkId id {};
        for (size_t i = 0; i < id.size(); ++i) id[i] = (juce::uint8) i;
        auto withId = [&id] (Bytes head) { head.insert (head.end(), id.begin(), id.end()); head.push_back (0xF7); return head; };
        expect (CP::mpkDawMode() == Bytes { 0xF0, 0x47, 0x00, 0x5D, 0x2D, 0x00, 0x01, 0x00, 0xF7 },
                "golden: PluginDAWMode 00 = F0 47 00 5D 2D 00 01 00 F7 (as sent at the device)");
        expect (CP::mpkScreenOwner (true, id) == withId ({ 0xF0, 0x47, 0x00, 0x5D, 0x1C, 0x00, 0x11, 0x02 })
                    && CP::mpkScreenOwner (false, id) == withId ({ 0xF0, 0x47, 0x00, 0x5D, 0x1C, 0x00, 0x11, 0x00 }),
                "golden: SetScreenOwner 02 (DAW) / 00 (give back) + the 16-byte id");
        expect (CP::mpkScreenStatusReply (id) == withId ({ 0xF0, 0x47, 0x00, 0x5D, 0x19, 0x00, 0x11, 0x02 }),
                "golden: the answer to a ScreenStatus query = 19, owner DAW + id");
        expect (CP::mpkRowString (1, "Ab") == Bytes { 0xF0, 0x47, 0x00, 0x5D, 0x10, 0x00, 0x05, 0x02, 0x01, 0x41, 0x62, 0x00, 0xF7 },
                "golden: SetDisplayString font 2, row 1, ASCII, 00");
        expect (CP::mpkRowFormat (0, 0xFFFFFF, CP::kMpkHeaderColour)
                    == Bytes { 0xF0, 0x47, 0x00, 0x5D, 0x14, 0x00, 0x09, 0x02, 0x00, 0x01, 0x1F, 0x3F, 0x1F, 0x04, 0x1B, 0x1B, 0xF7 },
                "golden: SetDisplayRowFormat font 2, row 0, centred, white on blue (RGB565 split 5 / 6 / 5)");
        {
            const auto longRow = CP::mpkRowString (2, juce::String::fromUTF8 ("\xc3\xa4") + juce::String::repeatedString ("x", 40));
            expect (longRow.size() == 8u + 2u + (size_t) CP::kMpkRowMax + 1u && longRow[9] == '?',
                    "a row: non-ASCII becomes '?', at most kMpkRowMax characters (no cut at 14 - the device scrolls)");
        }
        {
            auto report = [] (Bytes b, CP::MpkReport& out) { return CP::mpkReport (b.data(), (int) b.size(), out); };
            CP::MpkReport plugin, daw, query, status, echo, bad;
            const bool okPlugin = report ({ 0xF0, 0x47, 0x00, 0x5D, 0x2D, 0x00, 0x01, 0x01, 0xF7 }, plugin);
            const bool okDaw = report ({ 0xF0, 0x47, 0x00, 0x5D, 0x2D, 0x00, 0x01, 0x00, 0xF7 }, daw);
            const bool okQuery = report ({ 0xF0, 0x47, 0x00, 0x5D, 0x19, 0x00, 0x00, 0xF7 }, query);
            const bool okStatus = report (withId ({ 0xF0, 0x47, 0x00, 0x5D, 0x19, 0x00, 0x11, 0x01 }), status);
            report (withId ({ 0xF0, 0x47, 0x00, 0x5D, 0x19, 0x00, 0x11, 0x02 }), echo);   // our own owner, echoed
            const bool okBad = report ({ 0xF0, 0x47, 0x00, 0x5D, 0x2D, 0x00, 0x02, 0x01, 0xF7 }, bad);   // length does not fit
            expect (okPlugin && plugin.mode == 1 && ! plugin.resend && okDaw && daw.mode == 0
                        && okQuery && query.query && query.resend && query.mode < 0
                        && okStatus && ! status.query && status.resend && ! echo.resend && ! echo.query && ! okBad,
                    "MPK reports: mode 01 / 00 (the resend only on a change, at capture), an empty ScreenStatus is a query, a status naming another owner a resend, our own echo (02) nothing - it looped and flickered, a bad length nothing");
        }
        {   // mpkFrame: what one tick sends
            CP::MpkScreen screen;
            const CP::MpkRowsText rows { "FILTER A", "Bank 1/2", "" };
            auto frame = [&] (const CP::MpkRowsText& r, CP::MpkTick t) { return CP::mpkFrame (r, screen, t, id); };
            const auto first = frame (rows, {});
            const bool firstFull = first.size() == 7 && first[0] == CP::mpkScreenOwner (true, id)
                                   && first[1] == CP::mpkRowString (0, "FILTER A") && first[2] == CP::mpkRowFormat (0, 0xFFFFFF, CP::kMpkHeaderColour)
                                   && first[3] == CP::mpkRowString (1, "Bank 1/2")
                                   && first[5] == CP::mpkRowString (2, "") && first[6] == CP::mpkRowFormat (2, 0xFFFFFF, 0);
            const bool sameQuiet = frame (rows, {}).empty();
            const auto changed = frame ({ "FILTER A", "Bank 1/2", "x" }, {});
            const bool onlyRow2 = changed.size() == 3 && changed[0] == CP::mpkScreenOwner (true, id) && changed[1] == CP::mpkRowString (2, "x");
            expect (firstFull && sameQuiet && onlyRow2, "mpkFrame: the first tick sends the owner once and all three rows (string, format), then only a row that changed");
            CP::MpkTick full;  full.full = true;
            CP::MpkTick query; query.query = true;
            const bool fullAll = frame ({ "FILTER A", "Bank 1/2", "x" }, full).size() == 7;
            const auto answered = frame ({ "FILTER A", "Bank 1/2", "x" }, query);
            expect (fullAll && answered.size() == 1 && answered[0] == CP::mpkScreenStatusReply (id),
                    "mpkFrame: a report resends the whole screen; an empty query is answered with 19 02 + id");
            CP::MpkTick assertAll; assertAll.assertAll = true;
            const auto asserted = frame ({ "FILTER A", "Bank 1/2", "x" }, assertAll);
            const bool assertOk = asserted.size() == 8 && asserted[0] == CP::mpkDawMode() && asserted[1] == CP::mpkScreenOwner (true, id);
            CP::MpkTick plugin; plugin.pluginMode = true;
            int modes = 0, modesEarly = 0;
            for (int t = 1; t <= 2 * CP::kMpkModeGapTicks; ++t)
                for (const auto& m : frame ({ "FILTER A", "Bank 1/2", "x" }, plugin))
                    if (m == CP::mpkDawMode()) { ++modes; if (t < CP::kMpkModeGapTicks) ++modesEarly; }
            CP::MpkScreen fresh;
            const auto atOnce = CP::mpkFrame (rows, fresh, plugin, id);
            expect (assertOk && modes == 2 && modesEarly == 0 && ! atOnce.empty() && atOnce[0] == CP::mpkDawMode(),
                    "mpkFrame: opening sends mode 00 + owner + the screen; a PLUGIN report is answered at once, then at most once a second");
        }
        {   // the profile: an edited copy without "display" has no display / ports
            CP::Profile edited;
            CP::parseText (R"({ "name": "e", "match": "MPK mini IV", "controls": [ { "name": "k", "cc": 24, "param": "@select", "takeover": "relative" } ] })",
                           "e", nullptr, edited);
            expect (! edited.mpkDisplay && edited.displayPort.isEmpty() && edited.padPort.isEmpty()
                        && edited.controls.size() == 1 && edited.controls[0].takeover == CP::Takeover::Relative,
                    "profile: \"takeover\": \"relative\" parses; without \"display\" no MPK display, no ports");
        }

        // --- the processor ------------------------------------------------------------------------
        Rig r;
        r.run (0.05);
        auto known = [&r] (const juce::String& pid) { return r.p->getAPVTS().getParameter (pid) != nullptr; };
        CP::Profile mpk;
        for (int i = 0; i < ControllerProfileFiles::namedResourceListSize; ++i)
        {
            int size = 0;
            const char* data = ControllerProfileFiles::getNamedResource (ControllerProfileFiles::namedResourceList[i], size);
            CP::Profile p;
            if (data != nullptr && CP::parseText (juce::String::fromUTF8 (data, size), "?", known, p) && p.name == "MPK Mini IV")
                mpk = p;
        }
        expect (mpk.mpkDisplay, "the shipped MPK Mini IV profile carries the display");
        const juce::String midiPort ("MPK mini IV MIDI Port"), dawPort ("MPK mini IV DAW Port");
        auto cc = [&r] (int slot, int num, int val) { r.p->injectDeviceMidiForTest (slot, juce::MidiMessage::controllerEvent (1, num, val), 0); };
        auto sysex = [&r] (int slot, Bytes body) { r.p->injectDeviceMidiForTest (slot, juce::MidiMessage::createSysExMessage (body.data(), (int) body.size()), 0); };
        auto tick = [&r] { r.block(); r.p->pollControllersForTest(); };
        auto sel = [&r] { return r.p->getControllerSelection(); };
        r.p->setDeviceRowForTest (0, &mpk, SP::kFollow, midiPort);
        r.p->setDeviceRowForTest (1, &mpk, SP::kFollow, dawPort);
        r.block();
        expect (r.p->mpkFeedSlotForTest() == 1 && ! r.p->mpkFeedOpensForTest(),
                "feed slot = the DAW Port's; JASS_Render opens no output (never MIDI out outside the standalone)");

        // capture: the sums per Shift slot, drained every tick, zeroed on an input change
        cc (1, 24, 1); cc (1, 24, 2); cc (1, 24, 127); r.block();
        const bool burst = r.p->ccTwosForTest (1, 1, 24, false) == 2 && r.p->ccTwosForTest (1, 1, 24, true) == 0;
        cc (1, 17, 127); cc (1, 24, 3); r.block();
        const bool heldSlot = r.p->ccTwosForTest (1, 1, 24, true) == 3;
        cc (1, 50, 5); tick();   // an unmapped CC, captured and drained in the same tick
        const bool drained = r.p->ccTwosForTest (1, 1, 24, false) == 0 && r.p->ccTwosForTest (1, 1, 24, true) == 0
                             && r.p->ccTwosForTest (1, 1, 50, false) == 0;
        cc (1, 17, 0); tick();
        cc (0, 50, 5); r.block();
        const bool before = r.p->ccTwosForTest (0, 1, 50, false) == 5;
        r.p->controllerInputsChangedForTest();   // slot 0
        expect (burst && heldSlot && drained && before && r.p->ccTwosForTest (0, 1, 50, false) == 0,
                "capture sums two's-complement deltas per Shift slot (a burst = its sum), drained every tick (unmapped too), zeroed on an input change");
        r.p->pollControllersForTest();

        // a relative knob: its first message moves; nothing marked = its fallback
        r.p->clearControllerSelection();
        r.p->setControllerFrames ({});
        auto* cutoff = r.p->getAPVTS().getParameter ("filterCutoff");
        cutoff->setValueNotifyingHost (0.5f);
        cc (1, 24, 10); tick();
        const bool firstMoves = std::abs (cutoff->getValue() - (0.5f + 10.0f / 127.0f)) < 0.002f;
        cc (1, 24, 118); tick();
        expect (firstMoves && std::abs (cutoff->getValue() - 0.5f) < 0.002f,
                "relative knob: the first message moves (no reference to lose), +10 / -10 = 10 CC units each way");
        cc (1, 24, 2); cc (1, 17, 127); r.block();   // plain +2, then under Shift +3 - one tick
        cc (1, 24, 3); tick();
        cc (1, 17, 0); tick();
        expect (std::abs (cutoff->getValue() - (0.5f + 5.0f / 127.0f)) < 0.002f,
                "relative knob: Shift does not split a knob - plain and held turns of one tick add up");
        cutoff->setValueNotifyingHost (0.5f);

        // the device reports PLUGIN mode: its relative deltas are dropped until it is back in DAW mode
        sysex (1, { 0x47, 0x00, 0x5D, 0x2D, 0x00, 0x01, 0x01 }); r.block();
        const bool modeSeen = r.p->mpkModeForTest (1) == 1 && r.p->mpkResendForTest (1);
        cc (1, 24, 10); cc (0, 24, 10); tick();
        const bool dropped = std::abs (cutoff->getValue() - 0.5f) < 0.002f;
        sysex (1, { 0x47, 0x00, 0x5D, 0x2D, 0x00, 0x01, 0x00 }); r.block();
        cc (1, 24, 10); tick();
        expect (modeSeen && dropped && r.p->mpkModeForTest (1) == 0 && cutoff->getValue() > 0.55f,
                "a PLUGIN report (2D 01): relative deltas of the device (both ports) dropped; after 2D 00 they move again");
        sysex (1, { 0x47, 0x00, 0x5D, 0x19, 0x00, 0x00 }); r.block();
        expect (r.p->mpkQueryForTest (1), "an empty ScreenStatus from the device is seen as a query");

        // pads: the DAW Port's copies are swallowed while the MIDI Port is there
        auto pad = [&r] (int slot) { r.p->injectDeviceMidiForTest (slot, juce::MidiMessage::noteOn (10, 44, (juce::uint8) 100), 0);
                                     r.p->injectDeviceMidiForTest (slot, juce::MidiMessage::noteOff (10, 44), 1); };
        const int seqA0 = r.p->getFunctionPadRequests (0);
        pad (1); tick();
        const bool copyDropped = r.p->getFunctionPadRequests (0) == seqA0 && r.p->padsDroppedForTest (1) && ! r.p->padsDroppedForTest (0);
        pad (0); tick();
        const bool midiPlays = r.p->getFunctionPadRequests (0) == seqA0 + 1;
        r.p->setDeviceRowForTest (0, nullptr, SP::kFollow, midiPort);   // the MIDI Port without the profile
        r.block();
        pad (1); tick();
        expect (copyDropped && midiPlays && ! r.p->padsDroppedForTest (1) && r.p->getFunctionPadRequests (0) == seqA0 + 2,
                "pads: the DAW Port's copy is swallowed only while the MIDI Port is there; the MIDI Port's hit counts once");
        r.p->setDeviceRowForTest (0, &mpk, SP::kFollow, midiPort);
        r.block();

        // the relative selector: kRelModuleStep per module, clamped; Shift: kBankStep per bank, wrapping
        auto knob = [] (const char* pid, int bank) { MC m { pid, CP::ControlKind::Knob, 0 }; m.bank = bank; return m; };
        Frame a { "a", false, { knob ("filterCutoff", 0), knob ("filterReso", 0), knob ("attack", 0), knob ("decay", 0), knob ("sustain", 0),
                                knob ("release", 0), knob ("lfo1Rate", 0), knob ("lfo1Depth", 1) } };   // two banks
        Frame b { "b", false, { knob ("chorusMix", 0), knob ("delayMix", 1) } }, c { "c", false, { knob ("delayMix", 0) } }, d { "d", false, { knob ("reverbMix", 0) } };
        r.p->setControllerFrames ({ a, b, c, d });
        r.p->selectControllerModule ("a", false);
        cc (1, 31, CP::kRelModuleStep); tick();
        const bool firstStep = sel().entryId == "b";
        cc (1, 31, CP::kRelModuleStep / 2); tick();
        const bool half = sel().entryId == "b";
        cc (1, 31, CP::kRelModuleStep / 2); tick();
        const bool second = sel().entryId == "c";
        cc (1, 31, 63); tick();
        const bool clampedRight = sel().entryId == "d";
        cc (1, 31, 64); tick();   // -64: many steps left
        const bool clampedLeft = sel().entryId == "a";
        r.p->clearControllerSelection();
        cc (1, 31, CP::kRelModuleStep); tick();
        const bool noneRight = sel().entryId == "a";
        r.p->clearControllerSelection();
        cc (1, 31, 128 - CP::kRelModuleStep); tick();
        expect (firstStep && half && second && clampedRight && clampedLeft && noneRight && sel().entryId == "d",
                "relative selector: kRelModuleStep of summed travel = one module, clamped at both ends; nothing selected: first / last");
        r.p->selectControllerModule ("a", false);
        cc (1, 17, 127); tick();
        cc (1, 31, CP::kBankStep); tick();
        const bool bank1 = sel().entryId == "a" && sel().bank == 1;
        cc (1, 31, CP::kBankStep); tick();
        const bool wrapped = sel().bank == 0;
        cc (1, 31, 128 - CP::kBankStep); tick();
        const bool wrappedBack = sel().bank == 1;
        cc (1, 17, 0); tick();
        r.p->selectControllerModule ("a", false);
        cc (1, 31, CP::kRelModuleStep); r.block();   // a turn, then Shift + a turn: one tick
        cc (1, 17, 127); r.block();
        cc (1, 31, CP::kBankStep); tick();
        const bool both = sel().entryId == "b" && sel().bank == 1;
        cc (1, 17, 0); tick();
        expect (bank1 && wrapped && wrappedBack && both,
                "relative selector + Shift: kBankStep per bank, wrapping round both ways; module and bank in one tick (module first)");

        // the view's three rows (no editor: the caption / value come from the parameter itself)
        {
            Frame f { "filter", false, { knob ("filterCutoff", 0) }, {}, "FILTER A" };
            r.p->setControllerFrames ({ f });
            r.p->clearControllerSelection();
            CP::MpkRowsText rows;
            for (int i = 0; i <= SP::kDisplayTurnTicksForTest; ++i)
                rows = r.p->mpkRowsForTest();
            const bool nothing = rows[0] == "JASS" && rows[1] == "Knob 8: module" && rows[2].isEmpty();
            r.p->selectControllerModule ("filter", false);
            rows = r.p->mpkRowsForTest();
            const bool rest = rows[0] == "FILTER A" && rows[1].isEmpty() && rows[2].isEmpty();
            cc (1, 24, 5); tick();
            rows = r.p->mpkRowsForTest();
            const bool turning = rows[0] == "FILTER A" && rows[1] == cutoff->getName (CP::kDisplayLine1Max)
                                 && rows[2] == cutoff->getCurrentValueAsText();
            {   // the MPK's turn is not the MiniLab's (maintainer 2026-12-14: its display followed the MPK)
                cc (1, 24, 5); tick();
                juce::String l1, l2;
                r.p->displayViewForTest (l1, l2);
                expect (l1 == "FILTER A" && l2.isEmpty(), "an MPK turn shows on the MPK only - the MiniLab's display stays on the marked module");
            }
            expect (nothing && rest && turning, "MPK rows: nothing marked JASS / Knob 8: module; rest = module / bank; turning = module / caption / value");
            r.p->setDeviceRowForTest (1, &mpk, SP::kPinB, dawPort);   // the MPK pinned to B moves B's twin
            r.block();
            auto* cutoffB = r.p->getAPVTS().getParameter ("bfilterCutoff");
            cc (1, 24, 5); tick();
            rows = r.p->mpkRowsForTest();
            expect (rows[0] == "FILTER B" && rows[1] == cutoffB->getName (CP::kDisplayLine1Max) && rows[2] == cutoffB->getCurrentValueAsText(),
                    "MPK rows while turning: the layer letter is the TURNED parameter's (pinned to B on the A frame: FILTER B)");
            for (int i = 0; i <= SP::kDisplayTurnTicksForTest; ++i)
                rows = r.p->mpkRowsForTest();
            juce::String miniLine1, miniLine2;
            r.p->displayViewForTest (miniLine1, miniLine2);
            expect (rows[0] == "FILTER B" && miniLine1 == "FILTER A",
                    "MPK rows at rest, pinned to B: the layer its knobs move (FILTER B); the MiniLab's line keeps the frame's (FILTER A)");
        }

        // Story 22.23 - one mark per layer: the follower (MIDI port) plays mark A in view A, the MPK's
        // DAW port pinned to B plays mark B. Each knob 8 moves its own mark only.
        {
            auto titled = [] (Frame f, const char* title) { f.title = title; return f; };
            auto aP = titled (a, "AA A");
            aP.enableParam = "filterOn";
            const auto bT = titled (b, "BB"), cT = titled (c, "CC"), dT = titled (d, "DD");
            auto selL = [&r] (int l) { return r.p->getControllerSelection (l); };
            auto raw = [&r] (const char* pid) { return r.p->getAPVTS().getRawParameterValue (pid)->load(); };
            r.set (Parameters::ID::layerFocus, 0.0f);
            r.p->setControllerFrames ({ aP, bT, cT, dT });
            r.p->clearControllerSelection();
            r.p->setDeviceRowForTest (0, &mpk, SP::kFollow, midiPort);
            r.p->setDeviceRowForTest (1, &mpk, SP::kPinB, dawPort);
            r.block();
            tick();
            const bool slotLayers = r.p->markLayerFor (0) == 0 && r.p->markLayerFor (1) == 1 && r.p->markLayerFor (-1) == 0;
            r.p->selectControllerModule ("b", false);   // view A: a click marks A
            tick();                                     // the pinned slot's never-set mark B is seeded
            const bool seeded = selL (0).entryId == "b" && selL (1).entryId == "b" && selL (1).active;
            cc (1, 31, CP::kRelModuleStep); tick();     // the MPK's knob 8
            const bool onlyB = selL (0).entryId == "b" && selL (1).entryId == "c";
            cc (0, 31, CP::kRelModuleStep); tick();     // the follower's knob 8
            const bool onlyA = selL (0).entryId == "c" && selL (1).entryId == "c";
            expect (slotLayers && seeded && onlyB && onlyA,
                    "22.23: a slot's mark layer = its pin, else the focus; a never-set B is seeded from A; each knob 8 moves only its own mark");

            // knobs 1-7: the follower reaches A's module, the pinned keyboard B's twin on its module
            r.p->selectControllerModule ("b", false);                       // A = b (chorusMix)
            cc (1, 31, 128 - 2 * CP::kRelModuleStep); tick();               // B: c -> a
            auto* cutA = r.p->getAPVTS().getParameter ("filterCutoff");
            auto* cutB = r.p->getAPVTS().getParameter ("bfilterCutoff");
            auto* chorus = r.p->getAPVTS().getParameter ("chorusMix");
            cutA->setValueNotifyingHost (0.5f); cutB->setValueNotifyingHost (0.5f); chorus->setValueNotifyingHost (0.5f);
            cc (1, 24, 5); tick();
            const bool pinnedTwin = selL (1).entryId == "a" && cutB->getValue() > 0.52f && std::abs (cutA->getValue() - 0.5f) < 0.002f
                                    && std::abs (chorus->getValue() - 0.5f) < 0.002f;
            cc (0, 24, 5); tick();
            expect (pinnedTwin && chorus->getValue() > 0.52f && std::abs (cutA->getValue() - 0.5f) < 0.002f,
                    "22.23: knob 1 on the pinned-B MPK moves B's twin on mark B's module; the follower's knob 1 moves mark A's module");

            // "@power" on the pinned keyboard switches B's twin of mark B's module
            r.set ("filterOn", 0.0f);
            r.set ("bfilterOn", 0.0f);
            cc (1, 78, 127); cc (1, 78, 0); tick();
            expect (raw ("bfilterOn") > 0.5f && raw ("filterOn") < 0.5f, "22.23: @power on the pinned-B keyboard switches bfilterOn, A's stays off");
            r.set ("bfilterOn", 0.0f);

            // Record counts for the pressing keyboard's mark layer - a pinned keyboard's on its own
            // counter (22.25: the editor then stops that layer's figure only).
            const int recA = r.p->getTransportRecordRequests (0), recB = r.p->getTransportRecordRequests (1);
            const int pinA = r.p->getPinnedRecordRequests (0), pinB = r.p->getPinnedRecordRequests (1);
            cc (1, 77, 127); cc (1, 77, 0); tick();
            const bool recOnB = r.p->getPinnedRecordRequests (1) == pinB + 1 && r.p->getPinnedRecordRequests (0) == pinA
                             && r.p->getTransportRecordRequests (1) == recB && r.p->getTransportRecordRequests (0) == recA;
            cc (0, 77, 127); cc (0, 77, 0); tick();
            expect (recOnB && r.p->getTransportRecordRequests (0) == recA + 1 && r.p->getTransportRecordRequests (1) == recB
                    && r.p->getPinnedRecordRequests (1) == pinB + 1,
                    "22.23 / 22.25: Record from the pinned-B keyboard counts for layer B on the pinned counter, from the follower for layer A");

            // 22.25: STOP/PLAY (CC 76) on the port pinned to B asks whether B's figure runs - PERC
            // running alone makes it Play; B's lane being written makes it Stop. Never the global Stop.
            {
                const float percWas = raw ("percOn");
                r.set ("percOn", 1.0f);
                r.p->holdPerc (false);
                const int lp = r.p->getLanePlays (1), ls = r.p->getLaneStops (1), gs = r.p->getTransportStops();
                const bool percRuns = r.p->transportRunning() && ! r.p->transportRunning (1);
                cc (1, 76, 127); cc (1, 76, 0); tick();
                const bool plays = r.p->getLanePlays (1) == lp + 1 && r.p->getLaneStops (1) == ls;
                r.p->setSeqRecordArmed (1, true);
                cc (1, 76, 127); cc (1, 76, 0); tick();
                const bool stops = r.p->getLaneStops (1) == ls + 1 && r.p->getLanePlays (1) == lp + 1;
                r.p->setSeqRecordArmed (1, false);
                expect (percRuns && plays && stops && r.p->getTransportStops() == gs && ! r.p->isPercHeld()
                        && r.p->getLanePlays (0) == 0 && r.p->getLaneStops (0) == 0,
                        (juce::String ("22.25: STOP/PLAY on the port pinned to B plays B while only PERC runs") + (plays ? "" : " (FAILED)")
                         + ", stops B while B is written" + (stops ? "" : " (FAILED)") + ", and never holds PERC").toRawUTF8());
                r.set ("percOn", percWas);
            }

            // displays: each at rest shows its slot's mark; a turn is not cut by the other knob 8
            CP::MpkRowsText rows;
            juce::String l1, l2;
            for (int i = 0; i <= SP::kDisplayTurnTicksForTest; ++i)
                rows = r.p->mpkRowsForTest();
            r.p->displayViewForTest (l1, l2);
            const bool restPerSlot = rows[0] == "AA B" && rows[1] == "Bank 1/2" && l1 == "BB";   // the MiniLab line: no MiniLab = the focus's mark
            cc (1, 24, 1); tick();
            rows = r.p->mpkRowsForTest();
            const bool turning = rows[1] == cutB->getName (CP::kDisplayLine1Max);
            cc (0, 31, CP::kRelModuleStep); tick();     // the follower's knob 8: A b -> c
            rows = r.p->mpkRowsForTest();
            r.p->displayViewForTest (l1, l2);
            const bool notCut = rows[1] == cutB->getName (CP::kDisplayLine1Max) && l1 == "CC";
            cc (1, 31, CP::kRelModuleStep); tick();     // the MPK's own knob 8: B a -> b
            rows = r.p->mpkRowsForTest();
            expect (restPerSlot && turning && notCut && rows[0] == "BB" && rows[1] == "Bank 1/2" && rows[2].isEmpty(),
                    "22.23: each display rests on its slot's mark; the MPK's turn view outlasts the other keyboard's knob 8, its own cuts it");

            // a mark whose module is gone: inactive, its keyboard on the fallbacks, remembered
            r.p->setControllerFrames ({ aP, cT, dT });
            cutB->setValueNotifyingHost (0.5f);
            cc (1, 24, 5); tick();
            for (int i = 0; i <= SP::kDisplayTurnTicksForTest; ++i)
                rows = r.p->mpkRowsForTest();
            const bool inactive = selL (1).valid && ! selL (1).active && selL (1).entryId == "b" && cutB->getValue() > 0.52f
                                  && rows[0] == "JASS" && rows[1] == "Knob 8: module";
            r.p->setControllerFrames ({ aP, bT, cT, dT });
            expect (inactive && selL (1).active && selL (1).entryId == "b",
                    "22.23: mark B's module hidden: inactive (fallback bfilterCutoff, display JASS / Knob 8: module); shown again: active");

            // a pin change redraws: the revision bumps (B's mark is drawn in view A only while pinned)
            {
                const int rev = r.p->getControllerSelectionRevision();
                const bool shownPinned = r.p->controllerMarkShown (1);
                r.p->setDeviceRowForTest (1, &mpk, SP::kFollow, dawPort);
                r.block();
                const int revAfterPins = r.p->getControllerSelectionRevision();   // publishPins alone, before any poll tick
                tick();
                expect (shownPinned && ! r.p->controllerMarkShown (1) && revAfterPins != rev,
                        "22.23: B's mark is drawn in view A while a keyboard is pinned to B; the pin let go bumps the revision");
                r.p->setDeviceRowForTest (1, &mpk, SP::kPinB, dawPort);
                r.block();
                tick();
            }

            // clicks (M1 / R10): view A+B marks A, a B frame B while a B-pinned keyboard is there;
            // view B marks B; a title bar unmarks the click's mark only, and it is not seeded again
            r.set (Parameters::ID::layerFocus, 2.0f);
            auto cB = cT;
            cB.layerB = true;
            r.p->setControllerFrames ({ aP, bT, cB, dT });
            r.p->selectControllerModule ("d", false);
            const bool abA = selL (0).entryId == "d";
            r.p->selectControllerModule ("c", true);
            const bool abB = selL (1).entryId == "c" && selL (1).frameLayerB && selL (0).entryId == "d";
            r.set (Parameters::ID::layerFocus, 1.0f);
            r.p->setControllerFrames ({ aP, bT, cT, dT });
            r.p->selectControllerModule ("a", false);
            const bool viewB = selL (1).entryId == "a" && selL (0).entryId == "d";
            const bool sharedB = r.p->markLayerFor (0) == 1 && r.p->markLayerFor (1) == 1;
            cc (0, 31, CP::kRelModuleStep); tick();      // view B: the follower moves mark B too (R1)
            const bool followerOnB = selL (1).entryId == "b" && selL (0).entryId == "d";
            r.set (Parameters::ID::layerFocus, 0.0f);
            r.p->setControllerFrames ({ aP, bT, cT, dT });
            r.p->controllerModuleTouched ("d", false, true);   // title bar of A's module
            cc (0, 24, 1); tick();
            expect (abA && abB && viewB && sharedB && followerOnB && ! selL (0).valid && selL (1).entryId == "b",
                    "22.23: clicks per M1 (A+B: A, a B frame with a B-pinned keyboard: B; view B: B); view B shares mark B; a title-bar unmark is not reseeded");

            // one following keyboard: the first focus switch carries the module (seeding), after that
            // each layer keeps its own (R9)
            r.p->setDeviceRowForTest (1, &mpk, SP::kFollow, dawPort);
            r.block();
            r.p->clearControllerSelection();
            r.p->selectControllerModule ("b", false);
            r.set (Parameters::ID::layerFocus, 1.0f);
            r.p->setControllerFrames ({ aP, bT, cT, dT });
            const bool carried = selL (1).entryId == "b";
            cc (0, 31, CP::kRelModuleStep); tick();      // B: b -> c
            r.set (Parameters::ID::layerFocus, 0.0f);
            r.p->setControllerFrames ({ aP, bT, cT, dT });
            expect (carried && selL (1).entryId == "c" && selL (0).entryId == "b",
                    "22.23: one follower, focus A -> B: the module is carried over; B -> A: back on A's own mark");

            // Settings: two keys; the restore runs before any seeding (a seeded B would block it)
            r.p->setDeviceRowForTest (1, &mpk, SP::kPinB, dawPort);
            r.block();
            r.p->clearControllerSelection();
            r.p->setMarkedRestoreForTest ("a|A|0", "d|B|1");
            r.p->selectControllerModule ("b", false);   // the player marks A first
            r.set (Parameters::ID::layerFocus, 1.0f);   // focus B: setControllerFrames would seed B - but not while the restore is pending
            r.p->setControllerFrames ({ aP, bT, cT, dT });
            tick();
            r.set (Parameters::ID::layerFocus, 0.0f);
            const bool twoKeys = selL (0).entryId == "b" && selL (1).entryId == "d" && r.p->markedModuleSettingForTest (1) == "d|B|1"
                                 && r.p->markedModuleSettingForTest (0) == "b|A|0";
            r.p->clearControllerSelection();
            r.p->setMarkedRestoreForTest ("c|B|1");   // an older build's file: one key, its letter not read
            tick();
            expect (twoKeys && selL (0).entryId == "c" && selL (1).entryId == "c" && r.p->markedModuleSettingForTest (1) == "c|B|1",
                    "22.23: MarkedModule / MarkedModuleB restore each mark (the player's own wins); an old file seeds both");

            // a cleared mark is saved as "-" and stays cleared after a restart (not seeded)
            r.p->selectControllerModule ("b", false);
            r.p->controllerModuleTouched ("b", false, true);   // title bar: A cleared
            const bool savedDash = ! selL (0).valid && r.p->markedModuleSettingForTest (0) == "-";
            r.p->clearControllerSelection();
            r.p->setMarkedRestoreForTest ("a|A|0", "-");
            tick();
            cc (1, 24, 1); tick();                             // the B-pinned keyboard needs its mark
            expect (savedDash && selL (0).entryId == "a" && ! selL (1).valid && r.p->markedModuleSettingForTest (1) == "-",
                    "22.23: a title-bar-cleared mark is saved as '-'; restored as cleared it is not seeded");

            // knob 8 from an inactive mark starts at the first / last frame
            r.p->clearControllerSelection();
            r.p->selectControllerModule ("b", false);
            tick();                                            // B seeded: b
            r.p->setControllerFrames ({ aP, cT, dT });         // b hidden: both inactive
            cc (1, 31, CP::kRelModuleStep); tick();
            const bool fromInactiveRight = selL (1).entryId == "a" && selL (0).entryId == "b";
            r.p->setControllerFrames ({ aP, bT, cT, dT });
            r.p->clearControllerSelection();
            r.p->selectControllerModule ("b", false);
            tick();
            r.p->setControllerFrames ({ aP, cT, dT });
            cc (1, 31, 128 - CP::kRelModuleStep); tick();
            expect (fromInactiveRight && selL (1).entryId == "d", "22.23: knob 8 from an inactive mark: right = the first frame, left = the last");
            r.p->setControllerFrames ({ aP, bT, cT, dT });

            // AC1 in A+B: the follower writes the frame's ids, the B-pinned keyboard B's twin
            {
                r.set (Parameters::ID::layerFocus, 2.0f);
                r.p->setControllerFrames ({ aP, bT, cT, dT });
                r.p->clearControllerSelection();
                r.p->selectControllerModule ("a", false);
                tick();                                        // B seeded: a
                auto* cA = r.p->getAPVTS().getParameter ("filterCutoff");
                auto* cBp = r.p->getAPVTS().getParameter ("bfilterCutoff");
                cA->setValueNotifyingHost (0.5f); cBp->setValueNotifyingHost (0.5f);
                cc (1, 24, 5); tick();
                const bool pinnedTwinAB = cBp->getValue() > 0.52f && std::abs (cA->getValue() - 0.5f) < 0.002f;
                cc (0, 24, 5); tick();
                expect (pinnedTwinAB && cA->getValue() > 0.52f,
                        "22.23: view A+B, both marks on A's frame: the pinned-B knob 1 writes bfilterCutoff only, the follower the frame's filterCutoff");
                r.set (Parameters::ID::layerFocus, 0.0f);
                r.p->setControllerFrames ({ aP, bT, cT, dT });
            }

            // R10: in view A a title-bar click on the frame carrying B's mark marks A there, B stays
            r.p->clearControllerSelection();
            r.p->selectControllerModule ("b", false);
            tick();                                            // B seeded: b
            r.p->selectControllerModule ("c", false);          // A moves on: B's mark alone on b
            r.p->controllerModuleTouched ("b", false, true);
            expect (selL (1).valid && selL (1).entryId == "b" && selL (0).entryId == "b",
                    "22.23 (R10): a title-bar click on a frame carrying only B's mark in view A marks A, B's mark stays");

            // a keys-only keyboard pinned to B (no @module / @select) has no mark: none drawn, clicks stay A
            {
                r.p->setDeviceRowForTest (1, &mpk, SP::kFollow, dawPort);
                r.p->setDeviceRowForTest (2, nullptr, SP::kPinB);
                r.block();
                tick();
                const bool notShown = ! r.p->controllerMarkShown (1);
                r.set (Parameters::ID::layerFocus, 2.0f);
                auto cB2 = cT;
                cB2.layerB = true;
                r.p->setControllerFrames ({ aP, bT, cB2, dT });
                r.p->clearControllerSelection();
                r.p->selectControllerModule ("c", true);
                expect (notShown && selL (0).entryId == "c" && ! selL (1).valid,
                        "22.23 (M1): with no B-pinned keyboard that marks modules (keys-only pinned B), no B mark is drawn in view A and a click on a B frame in A+B marks A");
                r.set (Parameters::ID::layerFocus, 0.0f);
                r.p->setControllerFrames ({ aP, bT, cT, dT });
                r.p->setDeviceRowForTest (2, nullptr, SP::kFollow);
                r.block();
                r.p->releaseDeviceForTest (2);
                r.block();
                r.p->releaseDeviceForTest (-1);
            }

            // one follower: the seeded mark carries the bank too
            r.p->clearControllerSelection();
            r.p->selectControllerModule ("a", false);
            cc (1, 17, 127); tick();
            cc (1, 31, CP::kBankStep); tick();                 // Shift + knob 8: bank 2 of a
            cc (1, 17, 0); tick();
            const bool bank2 = selL (0).bank == 1;
            r.set (Parameters::ID::layerFocus, 1.0f);
            r.p->setControllerFrames ({ aP, bT, cT, dT });
            expect (bank2 && selL (1).entryId == "a" && selL (1).bank == 1, "22.23: focus A -> B seeds B with A's module AND bank");
            r.set (Parameters::ID::layerFocus, 0.0f);
            r.p->setControllerFrames ({ aP, bT, cT, dT });
            // AC7 (Record from the B-pinned MPK with STEP SEQ marked records into B's STEP SEQ) needs the
            // editor's write cursor: the maintainer's test at the instrument; here only the counters.
            r.p->clearControllerSelection();
            r.p->setDeviceRowForTest (1, &mpk, SP::kFollow, dawPort);
            r.block();
            r.set (Parameters::ID::layerFocus, 0.0f);
        }

        // an edited copy (no "display"): no feed, its reports are not read
        {
            auto edited = mpk;
            edited.mpkDisplay = false;
            edited.displayPort.clear();
            r.p->setDeviceRowForTest (1, &edited, SP::kFollow, dawPort);
            r.block();
            sysex (1, { 0x47, 0x00, 0x5D, 0x2D, 0x00, 0x01, 0x01 }); r.block();
            expect (r.p->mpkFeedSlotForTest() == -1 && r.p->mpkModeForTest (1) == -1,
                    "an edited copy without \"display\": no feed slot, no mode switch, its SysEx not read");
        }
        r.p->setControllerFrames ({});
        r.p->clearControllerSelection();
        r.p->setDeviceRowForTest (0, nullptr, SP::kFollow);
        r.p->setDeviceRowForTest (1, nullptr, SP::kFollow);
        r.block();
    }
}

int main (int argc, char* argv[])
{
    SynthyProcessor::midiOutForbiddenForTest() = true;   // 9.6: no selftest, render or dump opens a MIDI output
    // Story 2.5, Stage 0: every descriptor the editor hands the rack, as text, in call order. The
    // editor is built off screen on a processor no device plays (the HOSTED set: no REC, no HOLD -
    // those exist standalone only). Nothing is written to the player's JASS folder in AppData.
    if (argc >= 3 && juce::String (argv[1]) == "--dump-rack")
    {
        juce::ScopedJuceInitialiser_GUI juceInit;
        PresetIO::writesSuspended() = true;
        juce::String out;
        int n = 0;
        std::vector<rack::ModuleDescriptor> kept;   // copies: their closures stay valid while the editor lives
        rack::descriptorTap() = [&out, &n, &kept] (const rack::ModuleDescriptor& d) { out << rack::dumpDescriptor (d) << "\n"; ++n; kept.push_back (d); };
        {
            Rig r;
            SynthyEditor editor (*r.p);
            rack::descriptorTap() = nullptr;

            // PROBES: what every relevance predicate answers over eight scenes. A scene sets each switch
            // and each choice of the instrument (scene k: a Bool to bit 0 of k + its position, a Choice to
            // index (k + position) mod its size), so neighbours differ and every mode comes up. Not swept:
            // the lists that load files when they move (SET, KIT, BANK), and the sequencers' grids.
            {
                std::vector<juce::RangedAudioParameter*> swept;
                for (auto* p : r.p->getParameters())
                    if (auto* w = dynamic_cast<juce::RangedAudioParameter*> (p))
                    {
                        const auto& id = w->paramID;
                        if (id.containsIgnoreCase ("samplerSet") || id.containsIgnoreCase ("percKit") || id.containsIgnoreCase ("wavetableBank")
                            || id.containsIgnoreCase ("Step") || id.startsWithIgnoreCase ("seq") || id.startsWithIgnoreCase ("bseq") || id.startsWithIgnoreCase ("perc"))
                            continue;
                        if (dynamic_cast<juce::AudioParameterBool*> (w) != nullptr || dynamic_cast<juce::AudioParameterChoice*> (w) != nullptr)
                            swept.push_back (w);
                    }
                struct Probe { juce::String name; std::function<bool()> fn; juce::String bits; };
                std::vector<Probe> probes;
                for (const auto& d : kept)
                {
                    const juce::String mod = d.id + (d.layerB ? " (B)" : "");
                    if (d.enabledWhen) probes.push_back ({ mod + " enabledWhen", d.enabledWhen, {} });
                    if (d.slotActivity.isActive)
                        for (int slot = 0; slot < 8; ++slot)
                            probes.push_back ({ mod + " slotActive " + juce::String (slot), [f = d.slotActivity.isActive, slot] { return f (slot); }, {} });
                    for (const auto& el : d.body)
                    {
                        if (auto* k = std::get_if<rack::Knob> (&el); k != nullptr && k->activeWhen)
                            probes.push_back ({ mod + " knob " + k->paramId, k->activeWhen, {} });
                        if (auto* c = std::get_if<rack::Combo> (&el); c != nullptr && c->activeWhen)
                            probes.push_back ({ mod + " combo " + c->paramId, c->activeWhen, {} });
                    }
                }
                for (int scene = 0; scene < 8; ++scene)
                {
                    int pos = 0;
                    for (auto* w : swept)
                    {
                        if (auto* c = dynamic_cast<juce::AudioParameterChoice*> (w))
                            w->setValueNotifyingHost (w->convertTo0to1 ((float) ((scene + pos) % juce::jmax (1, c->choices.size()))));
                        else
                            w->setValueNotifyingHost ((float) ((scene + pos) & 1));
                        ++pos;
                    }
                    for (auto& pr : probes) pr.bits << (pr.fn() ? "1" : "0");
                }
                out << "PROBES (" << (int) swept.size() << " switches and choices swept over 8 scenes)\n";
                for (const auto& pr : probes) out << "  " << pr.name << ": " << pr.bits << "\n";
                out << "\n";
            }
            kept.clear();   // before the editor goes
            juce::String names;
            for (auto* p : r.p->getParameters())
                if (auto* w = dynamic_cast<juce::AudioProcessorParameterWithID*> (p))
                    names << w->paramID << " = " << w->getName (200) << "\n";
            out << "HOST PARAMETER NAMES\n" << names;
        }
        const juce::File f = juce::File::getCurrentWorkingDirectory().getChildFile (juce::String (argv[2]));
        // ...and beside it what the specs alone would build (layer A): the difference between the two
        // files is the list of what each module's bind hook adds to its spec.
        juce::String specs;
        for (const auto& m : Modules::all())
            specs << rack::dumpDescriptor (makeModuleDescriptor (m)) << "\n";
        f.getSiblingFile (f.getFileNameWithoutExtension() + ".specs" + f.getFileExtension()).replaceWithText (specs, false, false, "\n");
        const bool ok = f.replaceWithText (out, false, false, "\n");
        std::cout << "dump-rack: " << n << " descriptors -> " << f.getFullPathName() << (ok ? "" : "  (WRITE FAILED)") << std::endl;
        return ok && n > 0 ? 0 : 5;
    }
    if (argc >= 2 && juce::String (argv[1]) == "--selftest")
    {
        juce::ScopedJuceInitialiser_GUI juceInit;
        // Story 9.6, Stage A: the selftest lives in a folder of its own. Set before the first
        // processor (the stores are process statics); a fixed name, wiped at the start, so an
        // aborted run leaves one stale copy and not one per run. The player's folder is listed
        // before and after - built without jassFolder(), which now answers the root.
        const auto realJass = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("JASS");
        auto listing = [] (const juce::File& dir)
        {
            juce::StringArray rows;
            if (dir.isDirectory())
                for (const auto& f : dir.findChildFiles (juce::File::findFiles, true))
                    rows.add (f.getRelativePathFrom (dir) + "|" + juce::String (f.getSize()) + "|" + juce::String (f.getLastModificationTime().toMilliseconds()));
            rows.sort (false);
            return rows;
        };
        const bool realExisted = realJass.isDirectory();
        const auto realBefore  = listing (realJass);
        const auto testRoot = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("JASS_selftest_root");
        testRoot.deleteRecursively();
        testRoot.createDirectory();
        PresetIO::appDataRootForTest() = testRoot;
        SynthyEditor::setDisplayForTest (RigDisplay::roomy(), 1.0);   // 7.7: no editor fits itself to the runner's screen
        DoorGuard doorGuard;   // 9.6: no file dialog and no box opens in a selftest; one asked for outside a check that answers it is counted
        PresetIO::backupsSuspended() = true;   // the old-format files loaded here are temp files - no copies in PresetsBackup
        routerChecks();
        processorChecks();
        bendChecks();
        holdChecks();
        deviceChecks();
        sustainPedalChecks();
        presetChecks();
        superSawChecks();
        roundChecks();
        dualChecks();
        wavetableSrcChecks();
        mixRatioChecks();
        activeRuleChecks();
        moduleSpecChecks();
        syncChecks();
        combChecks();
        ensembleChecks();
        filterChecks();
        waveViewChecks();
        controllerChecks();
        percChecks();
        percSyncChecks();
        percMidiChecks();
        padChecks();
        factorySeedChecks();
        mpkChecks();
        mpkDisplayChecks();
        controlChecks();
        genericPathChecks();
        sequencerViewChecks();
        editorRoutingChecks();
        standaloneRigChecks();
        editorKeyChecks();
        editorClickChecks();
        editorDialogChecks();
        editorLayoutChecks();
        editorControllerChecks();
        editorScrollChecks();
        editorFoldChecks();
        editorScaleChecks();
        searchListChecks();
        missingSetChecks();
        moduleRuleChecks();   // last: it may add sets and a bank to the session's stores
        {
            std::cout << "The player's AppData (9.6)" << std::endl;
            expect (doorGuard.asked.isEmpty(), (juce::String ("no file dialog or box was asked for outside a check that answers it (") + doorGuard.asked.joinIntoString (", ") + ")").toRawUTF8());
            expect (PresetIO::jassFolder().isAChildOf (testRoot), "the selftest's JASS folder is the test root's");
            const auto realAfter = listing (realJass);
            juce::StringArray changed;
            for (const auto& row : realAfter)  if (! realBefore.contains (row)) changed.addIfNotAlreadyThere (row.upToFirstOccurrenceOf ("|", false, false));
            for (const auto& row : realBefore) if (! realAfter.contains (row))  changed.addIfNotAlreadyThere (row.upToFirstOccurrenceOf ("|", false, false));
            if (! changed.isEmpty())
                std::cout << "        changed: " << changed.joinIntoString (", ").substring (0, 400) << "  (a running JASS saves LiveState - close it for this check)" << std::endl;
            expect (changed.isEmpty() && realJass.isDirectory() == realExisted,
                    "the player's JASS folder in AppData is as it was: same files, sizes and times (and still absent where it was absent)");
            testRoot.deleteRecursively();   // the root STAYS set (a late write must never reach the player's folder); what is still open stays until the next run wipes it
        }
        std::cout << (fails == 0 ? "selftest: all passed" : "selftest: FAILED") << std::endl;
        return fails == 0 ? 0 : 4;
    }
    if (argc < 3)
    {
        std::cerr << "usage: JASS_Render <preset.jass> <out.wav> [seconds] [--b preset] [--split note] "
                     "[--solo a|b] [--roundtrip] [--save file] [--note n | --notes file]" << std::endl;
        return 2;
    }
    juce::ScopedJuceInitialiser_GUI juce;
    const auto cwd = juce::File::getCurrentWorkingDirectory();
    Options opt;
    for (int i = 3; i < argc; ++i)
    {
        const juce::String a = juce::String::fromUTF8 (argv[i]);
        const bool hasNext = i + 1 < argc;
        if      (a == "--b"     && hasNext) opt.layerB = cwd.getChildFile (juce::String::fromUTF8 (argv[++i]));
        else if (a == "--split" && hasNext) opt.split  = juce::String (argv[++i]).getIntValue();
        else if (a == "--solo"  && hasNext) opt.solo   = juce::String (argv[++i]).equalsIgnoreCase ("b") ? 2 : 1;
        else if (a == "--save"  && hasNext) opt.saveTo = cwd.getChildFile (juce::String::fromUTF8 (argv[++i]));
        else if (a == "--roundtrip")        opt.roundtrip = true;
        else if (a == "--over-init")        opt.overInit  = true;
        else if (a == "--note"  && hasNext) opt.note   = juce::String (argv[++i]).getIntValue();
        else if (a == "--notes" && hasNext) opt.notes  = cwd.getChildFile (juce::String::fromUTF8 (argv[++i]));
        else if (a == "--check-set" && hasNext)   // does this folder / .sfz load as a SAMPLER set, and if not, why
        {
            juce::String err;
            const auto src = cwd.getChildFile (juce::String::fromUTF8 (argv[++i]));
            const int idx = src.isDirectory() ? PresetIO::loadSampleSetFolder (src, &err)
                                              : SampleBankStore::instance().loadSfz (src, &err);
            std::cout << src.getFileName() << (idx >= 0 ? ": loads" : ": REJECTED - " + err) << std::endl;
            return idx >= 0 ? 0 : 1;
        }
        else if (a == "--info")
        {
            juce::PluginHostType::jucePlugInClientCurrentWrapperType = juce::AudioProcessor::wrapperType_Undefined;
            SynthyProcessor p;
            int automatable = 0;
            for (auto* prm : p.getParameters()) automatable += prm->isAutomatable() ? 1 : 0;
            std::cout << "parameters " << p.getParameters().size() << " (automatable " << automatable
                      << "), per layer " << Modules::layeredParamIds().size() << std::endl;
            return 0;
        }
        else if (! a.startsWith ("--"))     opt.seconds = a.getDoubleValue();
        else { std::cerr << "JASS_Render: unknown option " << a << std::endl; return 2; }
    }
    int code = 0;
    {
        Job job (cwd.getChildFile (juce::String::fromUTF8 (argv[1])),
                 cwd.getChildFile (juce::String::fromUTF8 (argv[2])),
                 opt);
        if (job.exitCode == 0)
            juce::MessageManager::getInstance()->runDispatchLoop();
        code = job.exitCode;
    }
    return code;
}
