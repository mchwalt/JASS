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
            setBounds (-30000, -30000, content.getWidth(), content.getHeight());
            addToDesktop (0);
            setVisible (true);
            toFront (true);
        }
        ~HeadlessWindow() override { removeFromDesktop(); }
        void paint (juce::Graphics&) override {}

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
}
