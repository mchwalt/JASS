#pragma once
#include <JuceHeader.h>
#include <functional>

// VOCODER asks the instrument for its recorder (Story 21.19): start and stop a take from the
// microphone for a layer, and what to show meanwhile. The module knows no device and no file.
namespace Modules
{
    struct VocoderPort
    {
        std::function<void (bool on, const juce::String& layer)> record;      // REC pressed / released
        std::function<bool (const juce::String& layer)>          isRecording; // this layer's take is running
        std::function<juce::String()>                            readout;     // "0:07 -12 dB", or the last take's name
        std::function<float()>                                   level;       // the input's peak, 0..1
    };
}
