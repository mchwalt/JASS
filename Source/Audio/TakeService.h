#pragma once
#include <JuceHeader.h>
#include "TakeRecorder.h"
#include "MicInput.h"
#include "PresetIO.h"
#include "../DSP/SampleBank.h"

// Story 21.19, step A: REC of the VOCODER module, as the instrument's service (VocoderPort.h).
// One recorder for the instrument: a take belongs to the layer whose REC started it, the other
// layer's REC stays dark meanwhile. Message thread throughout; only Recorder::process runs on
// the source's thread.
namespace Takes
{
    class Service : private juce::Timer
    {
    public:
        // What may be replaced (the selftest does): where the samples come from, how a box is
        // shown (reason id, text), and the library's root.
        // No default: the editor hands over a tap of the app's one microphone (SharedMic.h, Story 21.20).
        // A service nobody wired records nothing - it must not open a device of its own beside LIVE's.
        std::function<std::unique_ptr<Source>()> makeSource;
        std::function<void (const char* reason, const juce::String& text)> say;
        std::function<juce::File()> libraryRoot = [] { return PresetIO::samplesFolder(); };

        ~Service() override { cancel(); }

        bool isRecording() const                              { return source != nullptr; }
        bool isRecording (const juce::String& layer) const    { return source != nullptr && layer == recordingLayer; }
        const juce::String& lastTake() const                  { return lastName; }
        double seconds() const                                { return recorder.seconds(); }
        float  level() const                                  { return isRecording() ? recorder.level() : 0.0f; }

        // "0:07 -12 dB" while recording, else the last take's name.
        juce::String readout() const
        {
            if (! isRecording()) return lastName;
            const int s = (int) recorder.seconds();
            const float db = juce::Decibels::gainToDecibels (recorder.level(), -60.0f);
            return juce::String (s / 60) + ":" + juce::String (s % 60).paddedLeft ('0', 2) + " " + juce::String (juce::roundToInt (db)) + " dB";
        }

        // REC on. False (and a box) when nothing can be recorded.
        bool start (const juce::String& layer)
        {
            if (isRecording()) return false;   // one take at a time
            if (SampleBankStore::instance().isFull())
            {
                tell ("vocoder.rec.full", "The sample library is full (" + juce::String (SampleBankStore::MaxSets)
                      + " sets) - a take would have no place. Delete sets or takes in the Samples folder and restart JASS.");
                return false;
            }
            auto next = makeSource ? makeSource() : nullptr;
            double rate = 0.0;
            const auto error = next != nullptr ? next->open (rate) : juce::String ("no source");
            if (error.isNotEmpty())
            {
                tell ("vocoder.rec.no-input", noInputText (error));
                return false;
            }
            recorder.prepare (rate, kMaxSeconds);
            recordingLayer = layer;
            source = std::move (next);
            source->start ([this] (const float* in, int n) { recorder.process (in, n); });
            startTimerHz (10);
            return true;
        }

        // REC off: the take is trimmed, levelled, written and loaded. Returns the store index of
        // the new set, or -1 (a box says why).
        int stop()
        {
            if (! isRecording()) return -1;
            stopTimer();
            source->close();
            source.reset();
            const auto take = recorder.finish (true, true);
            if (take.getNumSamples() <= 0)
            {
                tell ("vocoder.rec.silent", noInputText ("only silence arrived"));
                return -1;
            }
            const auto root = libraryRoot();
            const auto name = nextTakeName (root, SampleBankStore::instance().getNames());
            const auto file = writeTake (take, recorder.sampleRate(), root, name);
            if (file == juce::File())
            {
                tell ("vocoder.rec.write-failed", "The take could not be written to " + root.getChildFile (kGroupFolder).getFullPathName() + ".");
                return -1;
            }
            juce::String why;
            const SampleBankStore::Place place { name, kGroupFolder };
            const int index = SampleBankStore::instance().loadFile (file, &why, place);
            if (index < 0)
            {
                tell ("vocoder.rec.load-failed", "The take was written as " + file.getFileName() + " but could not be loaded: " + why);
                return -1;
            }
            lastName = name;
            return index;
        }

        // Ends a recording without keeping anything (the editor closes).
        void cancel()
        {
            stopTimer();
            if (source != nullptr) { source->close(); source.reset(); }
        }

        void pollForTest() { timerCallback(); }

    private:
        void timerCallback() override
        {
            if (isRecording() && (recorder.full() || source->stopped()))
                stop();   // 60 s, or the device went away: the take ends with what is there
        }
        void tell (const char* reason, const juce::String& text) { if (say) say (reason, text); }
        static juce::String noInputText (const juce::String& detail)
        {
            return "No sound from the microphone (" + detail + ").\n\n"
                   "JASS records from the device Windows has as its default recording device. Check that a "
                   "microphone is connected and set as default (Windows Settings > System > Sound > Input), and that "
                   "desktop apps may use it (Windows Settings > Privacy & security > Microphone).";
        }

        Recorder recorder;
        std::unique_ptr<Source> source;
        juce::String recordingLayer, lastName;
    };
}
