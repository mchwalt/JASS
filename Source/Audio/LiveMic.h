#pragma once
#include <JuceHeader.h>
#include "SharedMic.h"
#include "../DSP/VocoderLive.h"

// Story 21.20: the microphone for VOCODER LIVE in the JASS app - open exactly while a layer's
// VOCODER is on with LIVE lit, closed otherwise. The processor owns it (standalone only; a host
// hands the voice over through the plug-in's 'Sidechain' input). Message thread throughout; the
// microphone's callback only pushes into the feed.
//
// Until the microphone is open the layer is silent at MIX 1 (the voice is silence), so a key
// played right after a preset load does not sound raw for a moment. A microphone that does not
// open, or goes away, is not asked again until LIVE is switched off and on: the layer plays dry
// then (`hasFailed`, read by the audio thread) and the module's meter says why. A box appears only when
// the player clicked LIVE himself - never at a preset load or the app's start.
namespace Takes
{
    class LiveMic : private juce::Timer
    {
    public:
        explicit LiveMic (Vocoder::LiveFeed& target) : feed (target) {}
        ~LiveMic() override { stopTimer(); close(); }

        // What may be replaced (the selftest does): where the samples come from, whether LIVE is
        // wanted now, and how a box is shown.
        // No default source: the processor hands out a tap of the app's one microphone
        // (SharedMic.h) - a device of LIVE's own beside REC's is what this replaced.
        std::function<std::unique_ptr<Source>()> makeSource;
        std::function<bool()> wanted;
        std::function<void (const char* reason, const juce::String& text)> say;

        void begin() { startTimerHz (5); }

        bool isOpen() const                    { return source != nullptr; }
        const juce::String& failure() const    { return error; }   // empty: nothing went wrong
        bool hasFailed() const noexcept        { return failed.load (std::memory_order_relaxed); }   // any thread

        // The player clicked LIVE on: open now, and say so if that fails.
        // (the flag falls before the device is asked: a held key waits in silence, not raw)
        void clicked() { error.clear(); failed.store (false, std::memory_order_relaxed); update (true); }

        // Opens or closes as LIVE is wanted. `tell`: a failure gets a box.
        void update (bool tell = false)
        {
            work (tell);
            failed.store (error.isNotEmpty(), std::memory_order_relaxed);
        }

        void pollForTest() { update(); }

    private:
        void timerCallback() override { update(); }

        void work (bool tell)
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

        void close()
        {
            if (source != nullptr) { source->close(); source.reset(); }   // returns when no callback runs any more
            feed.close();
        }

        Vocoder::LiveFeed& feed;
        std::unique_ptr<Source> source;
        juce::String error;
        std::atomic<bool> failed { false };   // `error` is set - for the audio thread
    };
}
