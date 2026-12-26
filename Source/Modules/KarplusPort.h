#pragma once
#include <JuceHeader.h>
#include <functional>

// STRING - KARPLUS asks the instrument for one thing: pluck the string now (the PLUCK button).
// It tells the id of its frame (layer A's), so the instrument's Space key can press the module's own
// PLUCK button visibly - the instrument spells no module id (Story 2.6).
namespace Modules { struct KarplusPort { std::function<void()> pluck; juce::String moduleId; }; }
