#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

// Story 7.7: a rack taller than the screen scrolls.
//
// The editor has one fixed scale (Story 7.9; when this was written, a scale fitted to the rack's
// height with a floor). A rack that needs more than the display gives at that scale used to hang
// out of the screen at the bottom, with nothing to bring the lowest rows back. The editor stops at
// the display's height and the rack rolls inside this clip.
//
// Deliberately NOT a juce::Viewport: a Viewport takes Up / Down / Page / Home / End while its bar
// shows, and those keys reach the editor by bubbling through the rack's parents (octave shift,
// PERC's ring). This component takes no key and no focus - a clip, one bar, a y offset.

// One wheel gesture, one meaning. A roll of the rack slides knobs under the pointer; without a
// claim the next notch of the same roll would turn whatever knob has just arrived there. The event
// that rolled the rack claims the wheel for the rack for kHoldMs, the event that turned a knob
// claims it for knobs. Times are the events' own, so a test sets them.
namespace WheelClaim
{
    enum class Owner { none, rack, knob };
    constexpr int kHoldMs = 350;

    struct State { Owner owner = Owner::none; juce::int64 untilMs = 0; };
    inline State& state() noexcept { static State s; return s; }

    inline bool heldBy (Owner o, const juce::MouseEvent& e) noexcept
    {
        const auto& s = state();
        return s.owner == o && e.eventTime.toMilliseconds() < s.untilMs;
    }
    inline void claim (Owner o, const juce::MouseEvent& e) noexcept
    {
        state() = { o, e.eventTime.toMilliseconds() + kHoldMs };
    }
}

class RackScroller final : public juce::Component,
                           private juce::ScrollBar::Listener
{
public:
    static constexpr int kBarW = 12;          // the editor's right margin - the rack keeps its width
    static constexpr float kWheelStep = 480.0f;   // design px per unit of wheel delta: one notch (~0.23) rolls ~112 px

    RackScroller()
    {
        setWantsKeyboardFocus (false);
        setMouseClickGrabsKeyboardFocus (false);
        bar.setAutoHide (false);
        bar.setWantsKeyboardFocus (false);
        bar.setMouseClickGrabsKeyboardFocus (false);
        bar.addListener (this);
        addChildComponent (bar);
    }
    ~RackScroller() override { bar.removeListener (this); }

    void setContent (juce::Component& c)
    {
        content = &c;
        addAndMakeVisible (c);
        bar.toFront (false);
        place();
    }

    // What the content wants; it is never shorter than the clip (a small rack fills the window, as
    // it did when it was the editor's own child).
    void setContentHeight (int h)
    {
        wantedH = juce::jmax (0, h);
        place();
    }

    int  contentHeight() const noexcept { return juce::jmax (wantedH, getHeight()); }
    int  maxOffset() const noexcept     { return juce::jmax (0, contentHeight() - getHeight()); }
    int  offset() const noexcept        { return juce::jlimit (0, maxOffset(), off); }
    bool scrolls() const noexcept       { return maxOffset() > 0; }
    bool barShown() const noexcept      { return bar.isVisible(); }
    int  contentWidth() const noexcept  { return juce::jmax (0, getWidth() - kBarW); }

    void setOffset (int y)
    {
        const int to = juce::jlimit (0, maxOffset(), y);
        if (to == off) return;
        off = to;
        place();
    }

    // Roll the least that shows `area` (content coordinates) whole; top-aligned when it is taller
    // than the clip.
    void showArea (juce::Rectangle<int> area)
    {
        const int top = offset(), bottom = top + getHeight();
        if (area.getHeight() >= getHeight() || area.getY() < top) setOffset (area.getY());
        else if (area.getBottom() > bottom)                      setOffset (area.getBottom() - getHeight());
    }

    // The clip: what of the content can be seen and clicked, in this component's coordinates.
    juce::Rectangle<int> clip() const noexcept { return { 0, 0, contentWidth(), getHeight() }; }

    void resized() override { place(); }

    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override
    {
        // The wheel ends here: nothing above the rack takes it. With nothing to roll it is spent.
        if (! scrolls() || WheelClaim::heldBy (WheelClaim::Owner::knob, e))
            return;
        // One notch, one roll. A juce::ComboBox listens to its own label, so a wheel over a combo's
        // text comes up twice - the same event, by the label and by its listener.
        const auto at = e.eventTime.toMilliseconds();
        if (at == lastWheelMs)
            return;
        lastWheelMs = at;
        if (wheel.deltaY != 0.0f)
        {
            int by = juce::roundToInt (wheel.deltaY * kWheelStep);
            if (by == 0) by = wheel.deltaY > 0.0f ? 1 : -1;
            setOffset (offset() - by);
        }
        WheelClaim::claim (WheelClaim::Owner::rack, e);   // also at the range's end: the roll is still a roll
    }

private:
    void scrollBarMoved (juce::ScrollBar*, double newRangeStart) override { setOffset (juce::roundToInt (newRangeStart)); }

    void place()
    {
        off = juce::jlimit (0, maxOffset(), off);
        if (content != nullptr)
            content->setBounds (0, -off, contentWidth(), contentHeight());
        bar.setBounds (getWidth() - kBarW, 0, kBarW, getHeight());
        bar.setRangeLimits (0.0, (double) contentHeight(), juce::dontSendNotification);
        bar.setCurrentRange ((double) off, (double) getHeight(), juce::dontSendNotification);
        bar.setSingleStepSize (40.0);
        bar.setVisible (scrolls());
    }

    juce::Component* content = nullptr;
    juce::ScrollBar bar { true };
    int wantedH = 0, off = 0;
    juce::int64 lastWheelMs = -1;
};
