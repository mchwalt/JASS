#pragma once
#include <JuceHeader.h>
#include <functional>

// VOCODER asks the instrument for its recorder (Story 21.19): start and stop a take from the
// microphone for a layer, and what to show meanwhile - and for what LIVE (21.20) hears. The module
// knows no device and no file.
namespace Modules
{
    struct VocoderPort
    {
        std::function<void (bool on, const juce::String& layer)> record;      // REC pressed / released
        std::function<bool (const juce::String& layer)>          isRecording; // this layer's take is running
        std::function<juce::String()>                            readout;     // "0:07 -12 dB", or the last take's name
        std::function<float()>                                   level;       // the input's peak, 0..1
        // LIVE (Story 21.20): the voice at the input in place of the word.
        std::function<void()>                                    liveClicked; // the player lit LIVE (the app opens the microphone now)
        std::function<float()>                                   liveLevel;   // the live input's peak, 0..1
        std::function<juce::String()>                            liveStatus;  // why LIVE hears nothing, or empty
        // The bars (Story 21.20): a band's level as the layer's voices read it, 0..about 1.
        std::function<float (const juce::String& layer, int band)> bandLevel;
    };
}
