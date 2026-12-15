#pragma once
#include <JuceHeader.h>
#include "../PluginProcessor.h"

// The KEYBOARD module's pitch wheel and mod wheel (Story 22.2 addendum), left of the keys as on a
// hardware synth. They show where the hardware strips stand (pitch bend, CC 1, CC 121) and can be
// dragged with the mouse: the pitch wheel springs back to the centre on release, the mod wheel
// stays where it is left. The last mover - mouse or hardware - wins.
//
// The mouse path is no MIDI: it writes the processor's screen inlet (bend) and the mod-wheel value
// directly, so the wheels work in a DAW too, and nothing is recorded into a STEP SEQ.
// Never takes keyboard focus: the computer keys keep playing the on-screen keyboard.
class PitchModWheels : public juce::Component, public juce::SettableTooltipClient, private juce::Timer
{
public:
    explicit PitchModWheels (SynthyProcessor& p) : processor (p)
    {
        setWantsKeyboardFocus (false);
        setMouseClickGrabsKeyboardFocus (false);
        setTooltip ("PITCH: drag up / down to bend, springs back on release. "
                    "MOD: drag to set the Mod Wheel source (MOD MATRIX), it stays.");
        startTimerHz (30);
    }

    ~PitchModWheels() override
    {
        stopTimer();
        // Editor closed or module hidden mid-drag: never leave a mouse bend standing (in a DAW
        // nothing else could clear it).
        if (dragWheel == 0 && moved)
            processor.setScreenPitchBend (0.0f);
    }

    void paint (juce::Graphics& g) override
    {
        const auto area = getLocalBounds().toFloat();
        const bool on = isLive();   // keyboardOn gates the input
        paintWheel (g, wheelBounds (0), bendShown, true, on);
        paintWheel (g, wheelBounds (1), modShown, false, on);

        g.setColour (juce::Colour (0xffaaaaaa).withAlpha (on ? 1.0f : 0.5f));
        g.setFont (juce::FontOptions (11.0f, juce::Font::bold));
        for (int i = 0; i < 2; ++i)
        {
            const auto col = column (i);
            g.drawText (i == 0 ? "PITCH" : "MOD",
                        juce::Rectangle<float> (col.getX() - 4.0f, area.getBottom() - kLabelH,
                                                col.getWidth() + 8.0f, kLabelH),
                        juce::Justification::centred, false);
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        dragWheel = e.position.x < getWidth() * 0.5f ? 0 : 1;
        dragStartY = e.position.y;
        // Grabbing a wheel where it stands (the hardware may hold it): no jump on the first move.
        dragStartValue = dragWheel == 0 ? bendShown : modShown;
        dragValue = dragStartValue;
        moved = false;
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (dragWheel < 0)
            return;
        const float travel = juce::jmax (8.0f, wheelBounds (dragWheel).getHeight());
        const float dy = dragStartY - e.position.y;   // up = positive
        moved = true;
        if (dragWheel == 0)
        {
            // Half the wheel's height bends fully up or down.
            dragValue = juce::jlimit (-1.0f, 1.0f, dragStartValue + dy / (travel * 0.5f));
            processor.setScreenPitchBend (dragValue);
            setShown (dragValue, modShown);
        }
        else
        {
            // The wheel's height is the whole 0..1 travel.
            dragValue = juce::jlimit (0.0f, 1.0f, dragStartValue + dy / travel);
            processor.setScreenModWheel (dragValue);
            setShown (bendShown, dragValue);
        }
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        // A pitch wheel springs back - but only one the mouse moved: a plain click must not
        // cancel a bend the hardware strip holds.
        if (dragWheel == 0 && moved)
        {
            processor.setScreenPitchBend (0.0f);
            setShown (0.0f, modShown);
            releaseHoldTicks = kReleaseHoldTicks;   // until the audio has taken the release
        }
        dragWheel = -1;
        moved = false;
    }

private:
    static constexpr float kLabelH = 13.0f;

    // KEYBOARD switched off: the editor blocks the clicks (same gate as the keys); draw dimmed.
    bool isLive() const
    {
        bool self = true, children = true;
        getInterceptsMouseClicks (self, children);
        return isEnabled() && self;
    }

    // Two equal columns, each wheel narrower than its column and centred in it.
    juce::Rectangle<float> column (int i) const
    {
        auto r = getLocalBounds().toFloat().reduced (2.0f, 2.0f);
        const float w = r.getWidth() * 0.5f;
        return { r.getX() + w * (float) i, r.getY(), w, r.getHeight() };
    }

    juce::Rectangle<float> wheelBounds (int i) const
    {
        auto c = column (i);
        c.removeFromBottom (kLabelH);
        const float w = juce::jmin (c.getWidth() * 0.6f, 26.0f);
        return c.withSizeKeepingCentre (w, c.getHeight()).reduced (0.0f, 1.0f);
    }

    // A recessed slot with the wheel in it: ridges that roll with the value and an accent line
    // where the wheel stands. bipolar: -1..1 with the centre mark; else 0..1 from the bottom.
    static void paintWheel (juce::Graphics& g, juce::Rectangle<float> r, float value, bool bipolar, bool on)
    {
        if (r.getHeight() < 4.0f || r.getWidth() < 4.0f)
            return;
        const float alpha = on ? 1.0f : 0.45f;

        // The slot in the panel.
        g.setColour (juce::Colour (0xff121417).withAlpha (alpha));
        g.fillRoundedRectangle (r.expanded (2.0f, 2.0f), 4.0f);

        // The wheel: lit in the middle, dark towards both ends (a cylinder seen from the front).
        juce::ColourGradient body (juce::Colour (0xff1c1f24), r.getX(), r.getY(),
                                   juce::Colour (0xff1c1f24), r.getX(), r.getBottom(), false);
        body.addColour (0.5, juce::Colour (0xff3c424c));
        g.setGradientFill (body);
        g.setOpacity (alpha);
        g.fillRoundedRectangle (r, 3.0f);
        g.setOpacity (1.0f);

        // Ridges roll with the value.
        const float pos01 = bipolar ? (value + 1.0f) * 0.5f : value;
        const float spacing = 6.0f;
        const float offset = std::fmod (pos01 * r.getHeight() * 0.8f, spacing);
        g.setColour (juce::Colour (0xff15181c).withAlpha (0.7f * alpha));
        for (float y = r.getY() + offset; y < r.getBottom(); y += spacing)
            g.drawHorizontalLine ((int) y, r.getX() + 2.0f, r.getRight() - 2.0f);

        // Centre mark of the pitch wheel (where it rests).
        if (bipolar)
        {
            g.setColour (juce::Colour (0xff555b66).withAlpha (alpha));
            g.drawHorizontalLine ((int) r.getCentreY(), r.getX() - 3.0f, r.getX());
            g.drawHorizontalLine ((int) r.getCentreY(), r.getRight(), r.getRight() + 3.0f);
        }

        // The position line, in the rack's accent colour.
        const float y = r.getBottom() - 3.0f - pos01 * (r.getHeight() - 6.0f);
        g.setColour (juce::Colour (0xff40c0ff).withAlpha (alpha));
        g.fillRoundedRectangle (r.getX() + 1.0f, y - 1.5f, r.getWidth() - 2.0f, 3.0f, 1.5f);

        g.setColour (juce::Colour (0xff000000).withAlpha (0.6f * alpha));
        g.drawRoundedRectangle (r, 3.0f, 1.0f);
    }

    void setShown (float bend, float mod)
    {
        if (std::abs (bend - bendShown) < 1.0e-4f && std::abs (mod - modShown) < 1.0e-4f)
            return;
        bendShown = bend;
        modShown = mod;
        repaint();
    }

    void timerCallback() override
    {
        // While a wheel is held by the mouse it shows the mouse; otherwise where the audio is.
        // Just released: the processor may still publish the dragged bend for a block or two -
        // show the centre until it reads (near) centre or a few ticks have passed.
        float bend = dragWheel == 0 ? dragValue : processor.getPitchBendShown();
        if (dragWheel != 0 && releaseHoldTicks > 0)
        {
            if (std::abs (bend) < 1.0e-3f) releaseHoldTicks = 0;
            else { --releaseHoldTicks; bend = 0.0f; }
        }
        const float mod  = dragWheel == 1 ? dragValue : processor.getModWheelValue();
        const bool on = isLive();
        if (on != lastOn) { lastOn = on; repaint(); }
        setShown (bend, mod);
    }

    SynthyProcessor& processor;
    float bendShown = 0.0f, modShown = 0.0f;
    int dragWheel = -1;            // -1 none, 0 pitch, 1 mod
    float dragStartY = 0.0f, dragStartValue = 0.0f, dragValue = 0.0f;
    bool lastOn = true;
    bool moved = false;            // the current mouse gesture actually dragged its wheel
    static constexpr int kReleaseHoldTicks = 4;   // ~130 ms at 30 Hz
    int releaseHoldTicks = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PitchModWheels)
};
