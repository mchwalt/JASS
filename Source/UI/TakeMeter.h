#pragma once
#include <JuceHeader.h>
#include <functional>

// VOCODER's display (Story 21.19): the microphone's level while a take is recorded, and a line
// that says what the module holds - the running take, the last take, or how to start.
class TakeMeter : public juce::Component, private juce::Timer
{
public:
    std::function<float()>        level;    // 0..1, the input's peak right now
    std::function<juce::String()> status;   // one line of text

    TakeMeter() { setInterceptsMouseClicks (false, false); startTimerHz (20); }

    void paint (juce::Graphics& g) override
    {
        auto area = getLocalBounds().reduced (6, 4);
        const auto ink = findColour (juce::Label::textColourId);
        g.setColour (ink.withAlpha (0.85f));
        g.setFont (juce::Font (juce::FontOptions (13.0f)));
        g.drawText (shownText, area.removeFromTop (juce::jmin (18, area.getHeight() / 2)), juce::Justification::centredLeft, true);

        auto bar = area.removeFromTop (juce::jmin (10, area.getHeight())).toFloat().reduced (0.0f, 1.0f);
        g.setColour (ink.withAlpha (0.15f));
        g.fillRect (bar);
        // -60 dB .. 0 dB over the bar's width
        const float db = juce::Decibels::gainToDecibels (shownLevel, -60.0f);
        const float part = juce::jlimit (0.0f, 1.0f, (db + 60.0f) / 60.0f);
        g.setColour (db > -3.0f ? juce::Colour (0xffe0a030) : juce::Colour (0xff22d3ee));   // amber near full, never red
        g.fillRect (bar.withWidth (bar.getWidth() * part));
    }

private:
    void timerCallback() override
    {
        const float now = level ? level() : 0.0f;
        const auto text = status ? status() : juce::String();
        const float held = juce::jmax (now, shownLevel * 0.8f);   // falls back slowly, so a peak can be read
        if (text != shownText || std::abs (held - shownLevel) > 1.0e-4f)
        {
            shownText = text;
            shownLevel = held < 1.0e-4f ? 0.0f : held;
            repaint();
        }
    }

    float shownLevel = 0.0f;
    juce::String shownText;
};
