// EditorDriver - the selftest plays the editor (Story 9.6, Stage B).
//
// The editor sits in a window that is no window: a juce::ComponentPeer of our own, with nothing
// native behind it. Mouse and key events enter where a real window's enter - the peer's
// handleMouseEvent / handleKeyPress - so everything behind that is JUCE's own path: the component
// under the point is looked up, mouse listeners of parents fire (a module's controller mark),
// isMouseOver / isMouseButtonDown are true during a press (a step's audition asks them), the
// focused child gets the keys first. Nothing shows on the desktop, the real mouse cannot reach it
// (the peer stands far outside every screen and answers "not here" for everything else), and a CI
// runner needs no display.
//
// What it is not: a picture. Nothing is painted; a look at the window stays the maintainer's.
//
// This header includes no module spec and no bind header (P-MOD-4, the guard checks it): a control
// is found by what a player reads - the module's id, the control's caption or its button text.
#pragma once

#include <JuceHeader.h>

namespace juce::detail { bool dispatchNextMessageOnSystemQueue (bool returnIfNoPendingMessages); }   // juce_events; MessageManager's own loop cannot be run twice (its quit flag is never cleared)

namespace EditorDriver
{
    // Runs the message thread's queue: everything pending, and then whatever arrives within `ms`
    // (timers fire only while something pumps). pump (0) = "drain".
    inline void pump (int ms = 0)
    {
        const auto end = juce::Time::getMillisecondCounterHiRes() + ms;
        for (;;)
        {
            while (juce::detail::dispatchNextMessageOnSystemQueue (true)) {}
            if (juce::Time::getMillisecondCounterHiRes() >= end)
                break;
            juce::Thread::sleep (1);
        }
    }

    class HeadlessPeer final : public juce::ComponentPeer
    {
    public:
        HeadlessPeer (juce::Component& c, int styleFlags) : juce::ComponentPeer (c, styleFlags) {}
        ~HeadlessPeer() override { if (focusHolder() == this) focusHolder() = nullptr; }

        void* getNativeHandle() const override                       { return nullptr; }
        void setVisible (bool) override                              {}
        void setTitle (const juce::String&) override                 {}
        void setBounds (const juce::Rectangle<int>& b, bool) override { bounds = b; handleMovedOrResized(); }
        juce::Rectangle<int> getBounds() const override              { return bounds; }
        juce::Point<float> localToGlobal (juce::Point<float> p) override  { return p + bounds.getPosition().toFloat(); }
        juce::Point<float> globalToLocal (juce::Point<float> p) override  { return p - bounds.getPosition().toFloat(); }
        using juce::ComponentPeer::localToGlobal;
        using juce::ComponentPeer::globalToLocal;
        void setMinimised (bool) override                            {}
        bool isMinimised() const override                            { return false; }
        bool isShowing() const override                              { return true; }
        void setFullScreen (bool) override                           {}
        bool isFullScreen() const override                           { return false; }
        void setIcon (const juce::Image&) override                   {}
        bool contains (juce::Point<int> p, bool) const override      { return bounds.withZeroOrigin().contains (p); }
        OptionalBorderSize getFrameSizeIfPresent() const override    { return {}; }
        juce::BorderSize<int> getFrameSize() const override          { return {}; }
        bool setAlwaysOnTop (bool) override                          { return true; }
        void toFront (bool takeKeyboardFocus) override               { if (takeKeyboardFocus) grabFocus(); }
        void toBehind (juce::ComponentPeer*) override                {}
        bool isFocused() const override                              { return focusHolder() == this; }
        void grabFocus() override
        {
            if (focusHolder() == this) return;
            if (auto* old = focusHolder()) { focusHolder() = nullptr; old->handleFocusLoss(); }
            focusHolder() = this;
            handleFocusGain();
        }
        void repaint (const juce::Rectangle<int>&) override          {}
        void performAnyPendingRepaintsNow() override                 {}
        void setAlpha (float) override                               {}
        juce::StringArray getAvailableRenderingEngines() override    { return { "none" }; }
        void textInputRequired (juce::Point<int>, juce::TextInputTarget&) override {}

    private:
        static HeadlessPeer*& focusHolder() { static HeadlessPeer* p = nullptr; return p; }   // one window has the keyboard, as on a desktop
        juce::Rectangle<int> bounds;
    };

    // The window the editor sits in, as it sits in the standalone's window. Far outside every
    // screen: JUCE's own "where is the real mouse" timer never finds it there.
    class HeadlessWindow final : public juce::Component
    {
    public:
        explicit HeadlessWindow (juce::Component& content)
        {
            setOpaque (true);
            addAndMakeVisible (content);
            content.setTopLeftPosition (0, 0);
            setBounds (-30000, -30000, content.getBoundsInParent().getWidth(), content.getBoundsInParent().getHeight());
            addToDesktop (0);
            setVisible (true);
            toFront (true);
        }
        ~HeadlessWindow() override { removeFromDesktop(); }
        void paint (juce::Graphics&) override {}
        // The window follows its editor's size, as the standalone's does: an editor that grew (every
        // module shown) is not cut off at the size it started with, where no click would reach it.
        void childBoundsChanged (juce::Component* child) override
        {
            // getBoundsInParent: with the editor's transform, as the standalone's window does (7.9).
            if (child != nullptr && child->getBoundsInParent().getBottomRight() != getLocalBounds().getBottomRight())
                setSize (child->getBoundsInParent().getRight(), child->getBoundsInParent().getBottom());
        }

    protected:
        juce::ComponentPeer* createNewPeer (const juce::DesktopWindowOptions& options) override
        {
            return new HeadlessPeer (*this, options.getStyleFlags());
        }
    };

    // Mouse and keys, delivered to the window's peer.
    struct Hands
    {
        explicit Hands (juce::Component& anyComponentInTheWindow) : top (*anyComponentInTheWindow.getTopLevelComponent()) {}

        juce::ComponentPeer* peer() const { return top.getPeer(); }

        void mouse (juce::Component& c, juce::Point<float> local, juce::ModifierKeys mods)
        {
            if (auto* p = peer())
            {
                juce::ModifierKeys::currentModifiers = mods;   // what a native window does with every event
                p->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, p->globalToLocal (c.localPointToGlobal (local)),
                                     mods, juce::MouseInputSource::defaultPressure, juce::MouseInputSource::defaultOrientation, ++clock);
            }
        }
        // Move there, press, release. `keys`: Shift / Ctrl / Alt held meanwhile.
        void click (juce::Component& c, juce::Point<float> local, juce::ModifierKeys keys = {})
        {
            const auto k = keys.withoutMouseButtons();
            mouse (c, local, k);
            mouse (c, local, k.withFlags (juce::ModifierKeys::leftButtonModifier));
            mouse (c, local, k);
            juce::ModifierKeys::currentModifiers = {};
        }
        void click (juce::Component& c, juce::ModifierKeys keys = {}) { click (c, c.getLocalBounds().getCentre().toFloat(), keys); }
        // The pointer there, the wheel turned by `deltaY` (one notch of a desktop mouse is about 0.23),
        // `afterMs` after the event before it - the wheel's claim (Story 7.7) reads the events' times.
        void wheel (juce::Component& c, juce::Point<float> local, float deltaY, int afterMs = 1)
        {
            if (auto* p = peer())
            {
                mouse (c, local, {});
                clock += juce::jmax (1, afterMs) - 1;
                juce::MouseWheelDetails w;
                w.deltaX = 0.0f; w.deltaY = deltaY; w.isReversed = false; w.isSmooth = false; w.isInertial = false;
                p->handleMouseWheel (juce::MouseInputSource::InputSourceType::mouse, p->globalToLocal (c.localPointToGlobal (local)), ++clock, w);
            }
        }
        // The pointer leaves the window (ends every "mouse is over" state).
        void leave()
        {
            if (auto* p = peer())
                p->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, { -10.0f, -10.0f }, {},
                                     juce::MouseInputSource::defaultPressure, juce::MouseInputSource::defaultOrientation, ++clock);
        }
        bool key (const juce::KeyPress& k)
        {
            auto* p = peer();
            if (p == nullptr) return false;
            juce::ModifierKeys::currentModifiers = k.getModifiers();
            const bool used = p->handleKeyPress (k);
            juce::ModifierKeys::currentModifiers = {};
            return used;
        }

        juce::Component& top;
        juce::int64 clock = juce::Time::currentTimeMillis();   // event times: strictly rising, a millisecond apart
    };

    // Every component below `root`, depth first.
    inline void collect (juce::Component& root, std::vector<juce::Component*>& out)
    {
        for (auto* c : root.getChildren()) { out.push_back (c); collect (*c, out); }
    }
    // The button a player reads as `text` below `root` (nullptr when none or hidden).
    inline juce::Button* buttonByText (juce::Component& root, const juce::String& text)
    {
        std::vector<juce::Component*> all; collect (root, all);
        for (auto* c : all)
            if (auto* b = dynamic_cast<juce::Button*> (c); b != nullptr && b->isShowing() && b->getButtonText() == text)
                return b;
        return nullptr;
    }

    // ---- Stage C: does a text fit where it is drawn ------------------------------------------------
    // The instrument's look and feel draws neither a button's word nor a label itself, so JUCE's stock
    // code decides, and this copies what it measures with. PINNED TO JUCE 9.0.7 - an update of JUCE
    // re-reads these three places:
    //   LookAndFeel_V2::drawButtonText        juce_LookAndFeel_V2.cpp:271-291   font from getTextButtonFont
    //                                         (V4: min (16, 0.6 x height)), an indent left and right of
    //                                         min (0.6 x font height, 2 + corner / 2), then drawFittedText
    //                                         on two lines
    //   LookAndFeel_V2::drawLabel             juce_LookAndFeel_V2.cpp:1354-1380 the label less its border,
    //                                         drawFittedText on as many lines as its height holds
    //   LookAndFeel_V4::positionComboBoxText  juce_LookAndFeel_V4.cpp:951-958   a combo's text is a label
    //                                         at (1, 1, width - 30, height - 2)
    // drawFittedText (juce_GlyphArrangement.cpp:269-330) leaves a line alone that fits, squeezes one
    // that does not down to a minimum scale (0.7; a label may name its own), and beyond that wraps it
    // or cuts it.
    static_assert (JUCE_MAJOR_VERSION == 9 && JUCE_MINOR_VERSION == 0 && JUCE_BUILDNUMBER == 7,
                   "JUCE was updated: re-read the three places named above against the fit formulas below, then move this pin");
    struct TextFit
    {
        float needed = 0.0f, available = 0.0f, squeezeTo = 0.7f;
        bool fits() const noexcept     { return needed <= available; }                  // on one line, as written
        bool squeezed() const noexcept { return ! fits() && needed * squeezeTo < available; }
        bool cut() const noexcept      { return ! fits() && ! squeezed(); }             // a second line, or dots
    };
    inline float textWidth (const juce::Font& f, const juce::String& text)
    {
        return juce::GlyphArrangement::getStringWidth (f, text.trim());
    }
    inline TextFit buttonTextFit (juce::TextButton& b)
    {
        const auto font = b.getLookAndFeel().getTextButtonFont (b, b.getHeight());
        const int cornerSize = juce::jmin (b.getHeight(), b.getWidth()) / 2;
        const int fontHeight = juce::roundToInt (font.getHeight() * 0.6f);
        const int left  = juce::jmin (fontHeight, 2 + cornerSize / (b.isConnectedOnLeft() ? 4 : 2));
        const int right = juce::jmin (fontHeight, 2 + cornerSize / (b.isConnectedOnRight() ? 4 : 2));
        return { textWidth (font, b.getButtonText()), (float) (b.getWidth() - left - right),
                 juce::Font::getDefaultMinimumHorizontalScaleFactor() };
    }
    // How many lines the label's height holds (a caption: one; a text that fills a cell: several).
    inline int labelLines (juce::Label& l)
    {
        const auto font = l.getLookAndFeel().getLabelFont (l);
        const auto area = l.getLookAndFeel().getLabelBorderSize (l).subtractedFrom (l.getLocalBounds());
        return juce::jmax (1, (int) ((float) area.getHeight() / font.getHeight()));
    }
    inline TextFit labelTextFit (juce::Label& l, const juce::String& text)
    {
        const auto font = l.getLookAndFeel().getLabelFont (l);
        const auto area = l.getLookAndFeel().getLabelBorderSize (l).subtractedFrom (l.getLocalBounds());
        const float own = l.getMinimumHorizontalScale();
        return { textWidth (font, text), (float) area.getWidth(),
                 own > 0.0f ? own : juce::Font::getDefaultMinimumHorizontalScaleFactor() };
    }
    inline TextFit comboItemFit (juce::ComboBox& box, const juce::String& item)
    {
        const juce::Label stock;   // the combo's text label is a plain juce::Label: its border is the stock one
        return { textWidth (box.getLookAndFeel().getComboBoxFont (box), item),
                 (float) (box.getWidth() - 30 - stock.getBorderSize().getLeftAndRight()),
                 juce::Font::getDefaultMinimumHorizontalScaleFactor() };
    }
}
