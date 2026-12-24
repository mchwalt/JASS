#pragma once
#include <JuceHeader.h>
#include "../Audio/Parameters.h"
#include "rack/ModuleDescriptor.h"   // the layer colours

// Moved out of PluginEditor.h (Story 2.5): the module that shows this component builds it itself
// (its *Bind.h), so the class must not live in the editor's header.

// LAYERS (AD-16, Story 21.6): which layer the rack edits — two buttons, A and B, each on its own
// or both together (A+B: both play, the rack shows every module either layer uses, a knob on an A
// frame moves B too, on/off stays per layer — see Rack::viewFrameIsB). One of
// them is always lit: clicking the only lit button does nothing; see toggle(). Writes `layerFocus`
// (0 = A, 1 = B, 2 = A+B); polls it, so a preset load or RESET shows up here.
class LayerSelector : public juce::Component, private juce::Timer
{
public:
    explicit LayerSelector (juce::AudioProcessorValueTreeState& s) : apvts (s)
    {
        for (auto* b : { &btnA, &btnB })
        {
            addAndMakeVisible (*b);
            b->setClickingTogglesState (false);
            b->setColour (juce::TextButton::buttonColourId,   juce::Colour (0xff334155));
            b->setColour (juce::TextButton::textColourOffId,  juce::Colours::white.withAlpha (0.55f));
            b->setColour (juce::TextButton::textColourOnId,   juce::Colours::white);
        }
        btnA.setColour (juce::TextButton::buttonOnColourId, rack::kLayerAColour.darker (0.35f));
        btnB.setColour (juce::TextButton::buttonOnColourId, rack::kLayerBColour);
        btnA.setTooltip ("Layer A (key 1) - click: add A (both play, edits go to both); double-click: A only");
        btnB.setTooltip ("Layer B (key 2) - click: add B (both play, edits go to both); double-click: B only");
        btnA.onClick = [this] { toggle (true); };
        btnB.onClick = [this] { toggle (false); };
        sync();
        startTimerHz (10);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (2);
        const int h = juce::jmin (r.getHeight(), 34);
        r = r.withSizeKeepingCentre (r.getWidth(), h);
        btnA.setBounds (r.removeFromLeft (r.getWidth() / 2).reduced (2, 0));
        btnB.setBounds (r.reduced (2, 0));
    }

private:
    void timerCallback() override { sync(); }

    int focus() const
    {
        const auto* f = apvts.getRawParameterValue (Parameters::ID::layerFocus);
        return f != nullptr ? juce::roundToInt (f->load()) : 0;
    }

    void sync()
    {
        const int f = focus();
        btnA.setToggleState (f != 1, juce::dontSendNotification);
        btnB.setToggleState (f != 0, juce::dontSendNotification);
    }

public:
    // Keys 1 / 2 (21.6): exactly a click on A / B.
    void press (bool isA) { toggle (isA); }

private:
    // Maintainer 2026-11-23: a single press on an unlit layer adds it (A+B); a single press on a lit
    // one does nothing; a quick double press (or double-click, within the system's double-click
    // time) keeps only the pressed layer. So B, B quickly goes from A to B and A, A back - pressed
    // slowly, the second press changes nothing. No press ever drops the layer you pressed.
    void toggle (bool isA)
    {
        sync();   // the buttons may be up to one timer tick behind the parameter (review)
        const auto now = juce::Time::getMillisecondCounter();
        const bool quick = lastPress != 0 && lastWasA == isA
                        && (int) (now - lastPress) <= juce::MouseEvent::getDoubleClickTimeout();
        lastPress = quick ? 0u : now;   // a third quick press starts a new pair
        lastWasA  = isA;
        const int own = isA ? 0 : 1;
        const int cur = focus();
        const int f = quick ? own : (cur == 1 - own ? 2 : cur);
        if (f == cur) return;
        if (auto* p = apvts.getParameter (Parameters::ID::layerFocus))
        {
            p->beginChangeGesture();
            p->setValueNotifyingHost (p->convertTo0to1 ((float) f));
            p->endChangeGesture();
        }
        sync();
    }

    juce::AudioProcessorValueTreeState& apvts;
    juce::TextButton btnA { "A" }, btnB { "B" };
    juce::uint32 lastPress = 0;   // ms counter of the last single press (0 = none pending)
    bool lastWasA = true;
};
