#pragma once
#include <JuceHeader.h>
#include "../Audio/Parameters.h"

// Moved out of PluginEditor.h (Story 2.5): the module that shows this component builds it itself
// (its *Bind.h), so the class must not live in the editor's header.

// A compact ADSR curve preview: attack ramp → decay to the sustain level →
// sustain hold → release tail. The A/D/R segment widths are drawn proportional
// to their durations (always filling the strip), the sustain segment is a fixed
// hold, and the sustain knob sets the hold height. Self-contained: it polls the
// four envelope params and only repaints when one of them moves.
class EnvelopeDisplay : public juce::Component, private juce::Timer
{
public:
    // `layerPrefix` (AD-16, 21.6): "" = layer A's envelope, "b" = layer B's.
    EnvelopeDisplay(juce::AudioProcessorValueTreeState& apvts, juce::Colour colour,
                    const juce::String& layerPrefix = {})
        : col(colour)
    {
        pA = apvts.getRawParameterValue(layerPrefix + Parameters::ID::attack);
        pD = apvts.getRawParameterValue(layerPrefix + Parameters::ID::decay);
        pS = apvts.getRawParameterValue(layerPrefix + Parameters::ID::sustain);
        pR = apvts.getRawParameterValue(layerPrefix + Parameters::ID::release);
        startTimerHz(20);
    }
    ~EnvelopeDisplay() override { stopTimer(); }

    void paint(juce::Graphics&) override;

private:
    void timerCallback() override
    {
        if (pA == nullptr || pD == nullptr || pS == nullptr || pR == nullptr) return;   // paint() guards too
        const float a = pA->load(), d = pD->load(), s = pS->load(), r = pR->load();
        if (a != lA || d != lD || s != lS || r != lR)
        {
            lA = a; lD = d; lS = s; lR = r;
            repaint();
        }
    }

    std::atomic<float> *pA = nullptr, *pD = nullptr, *pS = nullptr, *pR = nullptr;
    float lA = -1, lD = -1, lS = -1, lR = -1;
    juce::Colour col;
};
