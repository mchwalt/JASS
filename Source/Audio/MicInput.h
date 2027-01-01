#pragma once
#include <JuceHeader.h>
#include "TakeRecorder.h"

// Story 21.19: the microphone, opened only while it is needed.
//
// JUCE's standalone opens as many inputs as the instrument's main bus has
// (juce_StandaloneFilterWindow.h), and in the app JASS has none - so the app's own audio device
// never delivers an input sample, whatever is plugged in. (The plug-in has an input since Story
// 21.20, 'Sidechain', for VOCODER LIVE in a host; the app deliberately has not - its Audio / MIDI
// dialog would offer it and keep a ticked input open for as long as JASS runs.)
// This opens a device manager OF ITS OWN with one input - the recording device Windows has as
// its default - for the length of a take (REC, TakeService.h) or while LIVE is lit (LiveMic.h),
// and closes it again. Standalone only; never built in a host.
namespace Takes
{
    class MicInput : public Source, private juce::AudioIODeviceCallback
    {
    public:
        ~MicInput() override { close(); }

        juce::String open (double& sampleRate) override
        {
            close();
            manager = std::make_unique<juce::AudioDeviceManager>();
            const auto error = manager->initialise (1, 0, nullptr, true);
            auto* device = manager->getCurrentAudioDevice();
            if (error.isNotEmpty() || device == nullptr || device->getActiveInputChannels().countNumberOfSetBits() == 0)
            {
                manager.reset();
                return error.isNotEmpty() ? error : juce::String ("no recording device");
            }
            sampleRate = device->getCurrentSampleRate();
            gone.store (false);
            return {};
        }

        void start (std::function<void (const float*, int)> newSink) override
        {
            sink = std::move (newSink);
            if (manager != nullptr) manager->addAudioCallback (this);
        }

        void close() override
        {
            if (manager == nullptr) return;
            manager->removeAudioCallback (this);   // returns only when no callback is running
            manager->closeAudioDevice();
            manager.reset();
            sink = {};
        }

        bool stopped() const override { return gone.load(); }

    private:
        void audioDeviceIOCallbackWithContext (const float* const* input, int numInputs, float* const* output, int numOutputs,
                                               int numSamples, const juce::AudioIODeviceCallbackContext&) override
        {
            if (numInputs > 0 && input[0] != nullptr && sink)
                sink (input[0], numSamples);
            for (int ch = 0; ch < numOutputs; ++ch)
                if (output[ch] != nullptr) juce::FloatVectorOperations::clear (output[ch], numSamples);
        }
        void audioDeviceAboutToStart (juce::AudioIODevice*) override {}
        void audioDeviceStopped() override { gone.store (true); }

        std::unique_ptr<juce::AudioDeviceManager> manager;
        std::function<void (const float*, int)> sink;
        std::atomic<bool> gone { false };
    };
}
