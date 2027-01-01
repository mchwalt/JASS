#pragma once
#include <JuceHeader.h>
#include "MicInput.h"
#include "../DSP/VocoderLive.h"

// Story 21.20: the microphone for VOCODER LIVE in the JASS app - open exactly while a layer's
// VOCODER is on with LIVE lit, closed otherwise. The processor owns it (standalone only; a host
// hands the voice over through the plug-in's 'Sidechain' input). Message thread throughout; the
// microphone's callback only pushes into the feed.
//
// A microphone that does not open, or goes away, is not asked again until LIVE is switched off
// and on: the layer plays dry meanwhile and the module's meter says why. A box appears only when
// the player clicked LIVE himself - never at a preset load or the app's start.
namespace Takes
{
    // JASS_Render sets this: a selftest never opens a real recording device.
    inline std::atomic<bool> realMicrophoneForbidden { false };

    class LiveMic : private juce::Timer
    {
    public:
        explicit LiveMic (Vocoder::LiveFeed& target) : feed (target) {}
        ~LiveMic() override { stopTimer(); close(); }

        // What may be replaced (the selftest does): where the samples come from, whether LIVE is
        // wanted now, and how a box is shown.
        std::function<std::unique_ptr<Source>()> makeSource = []
        {
            return realMicrophoneForbidden.load() ? std::unique_ptr<Source>() : std::unique_ptr<Source> (new MicInput());
        };
        std::function<bool()> wanted;
        std::function<void (const char* reason, const juce::String& text)> say;

        void begin() { startTimerHz (5); }

        bool isOpen() const                    { return source != nullptr; }
        const juce::String& failure() const    { return error; }   // empty: nothing went wrong

        // The player clicked LIVE on: open now, and say so if that fails.
        void clicked() { error.clear(); update (true); }

        // Opens or closes as LIVE is wanted. `tell`: a failure gets a box.
        void update (bool tell = false)
        {
            if (! (wanted && wanted()))
            {
                close();
                error.clear();   // LIVE off and on again asks the microphone again
                return;
            }
            if (source != nullptr && source->stopped())
            {
                close();
                error = "the recording device went away";
            }
            if (source != nullptr || error.isNotEmpty())
                return;
            auto next = makeSource ? makeSource() : nullptr;
            double rate = 0.0;
            error = next != nullptr ? next->open (rate) : juce::String ("no recording device");
            if (error.isNotEmpty())
            {
                if (tell && say)
                    say ("vocoder.live.no-input",
                         "LIVE hears no microphone (" + error + ").\n\n"
                         "JASS listens to the device Windows has as its default recording device. Check that a "
                         "microphone is connected and set as default (Windows Settings > System > Sound > Input), and that "
                         "desktop apps may use it (Windows Settings > Privacy & security > Microphone). "
                         "Until then the layer plays without VOCODER.");
                return;
            }
            feed.open (rate);                       // before the first sample is pushed
            source = std::move (next);
            source->start ([this] (const float* in, int n) { feed.push (in, n); });
        }

        void pollForTest() { update(); }

    private:
        void timerCallback() override { update(); }
        void close()
        {
            if (source != nullptr) { source->close(); source.reset(); }   // returns when no callback runs any more
            feed.close();
        }

        Vocoder::LiveFeed& feed;
        std::unique_ptr<Source> source;
        juce::String error;
    };
}
