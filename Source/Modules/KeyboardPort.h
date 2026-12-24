#pragma once
#include <JuceHeader.h>
#include <functional>

// KEYBOARD: the on-screen keys and the two wheels are the instrument's own components (they play
// the processor and take the computer keys) - the only components a host provides. HOLD exists in
// the standalone only.
namespace Modules
{
    struct KeyboardPort
    {
        juce::Component* keyboard = nullptr;
        juce::Component* wheels = nullptr;
        std::function<void (bool)> setHold;
        std::function<bool()> isHoldOn;
    };
}
