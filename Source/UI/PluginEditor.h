#pragma once
#include <JuceHeader.h>
#include "../PluginProcessor.h"
#include "../Modules/ModuleHost.h"   // the generic module host (Story 2.5)
#include "../Modules/KarplusPort.h"
#include "../Modules/LayersPort.h"
#include "../Modules/PresetBankPort.h"
#include "../Modules/CapturePort.h"
#include "../Modules/KeyboardPort.h"
#include "../Modules/StepSeqPort.h"
#include "../Modules/PercPort.h"
#include "../Modules/VocoderPort.h"
#include "../Audio/TakeService.h"
#include "../Audio/PresetIO.h"           // PresetIO::LoadScope (loadPresetFile)
#include <optional>
#include "Dialogs.h"                  // 9.6: the one door for file dialogs and boxes
#include "WaveformDisplay.h"
#include "SpectrumDisplay.h"
#include "PresetBankPanel.h"          // PRESETS quick-access bank (F1..F12)
#include "rack/SynthyLookAndFeel.h"   // the single shared look (AD-7), moved into rack/
#include "rack/Rack.h"
#include "RackScroller.h"             // 7.7: the rack's clip - a rack taller than the screen rolls
#include "HelpPanel.h"                // movable per-module help panel (Story 6.1)
#include "PercGrid.h"                 // PERC step field + instrument names (Story 16.1)
#include "PitchModWheels.h"           // KEYBOARD's pitch + mod wheels (Story 22.2 addendum)
#include "LayerSelector.h"            // LAYERS' A / B buttons (own header since Story 2.5)
#include "EnvelopeDisplay.h"          // ENVELOPE's curve
#include "OscWaveDisplay.h"           // OSC 1-3 wave view
#include "../DSP/OscWaveView.h"       // OSC wave view: renderWavePeriod + OscMod (Story 21.12)

// On-screen keyboard that always spreads its full note range across its own width, so
// the keys fill the module with no blank gap on the right. Now that the KEYBOARD lives in
// the rack (Input zone) the frame — not the editor — sizes it, so the fill maths must run
// in the component's own resized() rather than the editor's. setKeyWidth() only re-enters
// resized() when the width actually changes (JUCE guards it), so this settles in one step.
class FillWidthKeyboard : public juce::MidiKeyboardComponent
{
public:
    using juce::MidiKeyboardComponent::MidiKeyboardComponent;

    // Show what the STEP SEQs are playing — one note per layer (Story 21.8), each in its layer's
    // colour. Their notes never enter the MidiKeyboardState (they would come back as held keys and
    // a pattern would re-root itself on its own output), so the component cannot know them: the
    // editor pushes them in from the processor's atomics instead. Purely a paint state — nothing
    // here sounds, and -1 means "that pattern is between notes".
    void setPatternNotes (int noteA, int noteB)
    {
        if (noteA == patternNotes[0] && noteB == patternNotes[1])
            return;
        patternNotes[0] = noteA;
        patternNotes[1] = noteB;
        repaint();
    }

    void resized() override
    {
        juce::MidiKeyboardComponent::resized();
        int whiteKeys = 0;
        for (int n = getRangeStart(); n <= getRangeEnd(); ++n)
            if (! juce::MidiMessage::isMidiNoteBlack(n)) ++whiteKeys;
        if (whiteKeys > 0 && getWidth() > 0)
            setKeyWidth((float) getWidth() / (float) whiteKeys);
        placeSplitButton();
    }

    // The pattern's note is drawn like a pressed key, in the MODULATION colour so it reads as
    // "played by the machine" rather than "held by you" — the two happen at the same time, since
    // the key you hold is the pattern's root.
    void drawWhiteNote (int midiNote, juce::Graphics& g, juce::Rectangle<float> area,
                        bool isDown, bool isOver, juce::Colour lineColour, juce::Colour textColour) override
    {
        juce::MidiKeyboardComponent::drawWhiteNote (midiNote, g, area, isDown, isOver, lineColour, textColour);
        paintPatternNote (midiNote, g, area);
    }

    void drawBlackNote (int midiNote, juce::Graphics& g, juce::Rectangle<float> area,
                        bool isDown, bool isOver, juce::Colour noteFillColour) override
    {
        juce::MidiKeyboardComponent::drawBlackNote (midiNote, g, area, isDown, isOver, noteFillColour);
        paintPatternNote (midiNote, g, area);
    }

    // Hover readout: name + MIDI number of the key under the mouse ("A3 · 57"), pinned to the
    // top-right corner — a fixed place to look, not a tooltip chasing the cursor. Exists for
    // transcribing from templates: sheet or GM tables name notes, SAMPLER ROOT / PERC NOTE
    // count numbers, and this shows both before the key is pressed.
    void mouseMove (const juce::MouseEvent& e) override
    {
        setHoverNote (getNoteAndVelocityAtPosition (e.position).note);
        juce::MidiKeyboardComponent::mouseMove (e);
    }

    void mouseExit (const juce::MouseEvent& e) override
    {
        setHoverNote (-1);
        juce::MidiKeyboardComponent::mouseExit (e);
    }

    void paint (juce::Graphics& g) override
    {
        juce::MidiKeyboardComponent::paint (g);
        // SPLIT (21.6): a big "B" over B's keys and "A" over A's, near the bottom of the white keys.
        if (splitNote > getRangeStart() && splitNote <= getRangeEnd())
        {
            const float yb = (float) getHeight() - 34.0f;
            auto label = [&] (const juce::String& t, int from, int to, juce::Colour c)
            {
                const auto r0 = getRectangleForKey (from), r1 = getRectangleForKey (to);
                const juce::Rectangle<float> box (r0.getX(), yb, r1.getRight() - r0.getX(), 30.0f);
                g.setColour (c);
                g.setFont (juce::FontOptions (24.0f, juce::Font::bold));
                g.drawText (t, box, juce::Justification::centred);
            };
            label ("B", getRangeStart(), splitNote - 1, rack::kLayerBColour);
            label ("A", splitNote, getRangeEnd(), rack::kLayerAColour.darker (0.9f));   // darker: legible on the white keys
        }
        if (hoverNote < 0)
            return;
        // Separator as an explicit UTF-8 escape: a bare "·" literal is non-ASCII, and MSVC
        // reads a BOM-less file as ANSI — the two UTF-8 bytes then render as mojibake.
        const auto text = juce::MidiMessage::getMidiNoteName (hoverNote, true, true, 4)   // 60 = C4, as everywhere in JASS
                        + juce::String::fromUTF8 (" \xc2\xb7 ") + juce::String (hoverNote);
        const auto box = getLocalBounds().toFloat().removeFromTop (26.0f).removeFromRight (130.0f).reduced (2.0f);
        g.setColour (juce::Colours::black.withAlpha (0.75f));
        g.fillRoundedRectangle (box, 4.0f);
        g.setColour (juce::Colours::white);
        g.setFont (juce::FontOptions (17.0f, juce::Font::bold));
        g.drawText (text, box, juce::Justification::centred);
    }

private:
    void setHoverNote (int midiNote)
    {
        if (midiNote == hoverNote)
            return;
        hoverNote = midiNote;
        repaint();
    }

    void paintPatternNote (int midiNote, juce::Graphics& g, juce::Rectangle<float> area) const
    {
        // AD-16 SPLIT (21.6): the two halves in their layer's colour — B (below the split key)
        // violet, A cyan, as on the LAYERS buttons — and a bar on the split key's left edge, where
        // B ends and A begins. The letters are drawn over the whole range in paint().
        if (splitNote >= 0)
        {
            g.setColour (midiNote < splitNote ? rack::kLayerBColour.withAlpha (0.24f)
                                              : rack::kLayerAColour.withAlpha (0.14f));
            g.fillRect (area);
            if (midiNote == splitNote)
            {
                g.setColour (juce::Colours::white);
                g.fillRect (area.withWidth (3.0f));
            }
        }
        // The running pattern notes, A cyan, B violet; one key played by both shows both halves.
        const bool a = midiNote == patternNotes[0], b = midiNote == patternNotes[1];
        if (! a && ! b)
            return;
        auto r = area.reduced (1.0f);
        if (a && b)
        {
            g.setColour (rack::kLayerAColour.withAlpha (0.75f));
            g.fillRect (r.removeFromTop (r.getHeight() * 0.5f));
            g.setColour (rack::kLayerBColour.withAlpha (0.75f));
            g.fillRect (r);
            return;
        }
        g.setColour ((a ? rack::kLayerAColour : rack::kLayerBColour).withAlpha (0.75f));
        g.fillRect (r);
    }

public:
    // SPLIT on (21.6): -1 = no split shown. Paint state only.
    void setSplitNote (int note)
    {
        if (note == splitNote) return;
        splitNote = note;
        repaint();
    }

    // SPLIT button (21.6; on/off since 2026-11-23): sits over the lowest keys, top left, where the
    // split is shown. Lit violet while the split is on; reads LEARN while a double-click waits for
    // a key. The editor owns the behaviour, the keyboard only hosts the button.
    void addSplitButton (std::function<void()> onClick)
    {
        splitButton.setClickingTogglesState (false);
        splitButton.setWantsKeyboardFocus (false);
        splitButton.setMouseClickGrabsKeyboardFocus (false);   // the keys keep playing
        splitButton.setColour (juce::TextButton::buttonColourId,   juce::Colour (0xff334155));
        splitButton.setColour (juce::TextButton::buttonOnColourId, rack::kLayerBColour);
        splitButton.setColour (juce::TextButton::textColourOffId,  juce::Colours::white.withAlpha (0.75f));
        splitButton.setColour (juce::TextButton::textColourOnId,   juce::Colours::white);
        splitButton.setTooltip ("Split on/off (key 3) - double-click (3, 3), then play a key: it becomes the split key");
        splitButton.onClick = std::move (onClick);
        addAndMakeVisible (splitButton);
        resized();
    }

    // Story 22.18: with SPLIT on, HOLD has a switch on each side of the keys - left for the keys
    // below the split (layer B), right for the keys from it up (layer A). Standalone only (the
    // editor adds them there); shown only while SPLIT is on - or, 22.20, a keyboard is pinned to a
    // layer in KEYS (left = keys pinned to B, right = keys pinned to A).
    void addHoldButtons (std::function<void()> onLeft, std::function<void()> onRight)
    {
        int i = 0;
        for (auto* b : { &holdLeftButton, &holdRightButton })
        {
            const bool left = i++ == 0;
            b->setClickingTogglesState (false);
            b->setWantsKeyboardFocus (false);
            b->setMouseClickGrabsKeyboardFocus (false);   // the keys keep playing
            b->setColour (juce::TextButton::buttonColourId,   juce::Colour (0xff334155));
            b->setColour (juce::TextButton::buttonOnColourId, left ? rack::kLayerBColour : rack::kLayerAColour.darker (0.35f));
            b->setColour (juce::TextButton::textColourOffId,  juce::Colours::white.withAlpha (0.75f));
            b->setColour (juce::TextButton::textColourOnId,   juce::Colours::white);
            b->setTooltip (left ? "HOLD B: the keys left of the split / of a keyboard pinned to B (layer B) - Enter"
                                : "The main keyboard's HOLD (with SPLIT: layer A, keys right of the split) - Shift+Enter");
            b->onClick = left ? std::move (onLeft) : std::move (onRight);
            addChildComponent (*b);
        }
        resized();
    }

    void setHoldState (bool split, bool leftOn, bool rightOn)
    {
        holdLeftButton.setVisible (split);
        holdRightButton.setVisible (split);
        holdLeftButton.setToggleState (leftOn, juce::dontSendNotification);
        holdRightButton.setToggleState (rightOn, juce::dontSendNotification);
    }

    void setSplitState (bool on, bool learning)
    {
        splitButton.setToggleState (on || learning, juce::dontSendNotification);
        const juce::String label (learning ? "LEARN" : "SPLIT");
        if (splitButton.getButtonText() != label)
            splitButton.setButtonText (label);
    }

private:
    void placeSplitButton()
    {
        splitButton.setBounds (4, 3, 64, 22);
        holdLeftButton.setBounds (4, 28, 64, 22);   // under SPLIT, at the left end of the keys
        holdRightButton.setBounds (getWidth() - 68, 28, 64, 22);   // under the hover readout, at the right end
    }

    juce::TextButton splitButton { "SPLIT" };
    juce::TextButton holdLeftButton { "HOLD B" }, holdRightButton { "HOLD A" };
    int patternNotes[2] { -1, -1 };   // 21.8: A's and B's running STEP SEQ note
    int hoverNote = -1;
    int splitNote = -1;
};




// A slowly Y-rotating, extruded 3D rendering of the "J A S S" wordmark — the old-school
// 3D-text-screensaver look, drawn with layered affine glyph fills (no OpenGL): the flat glyph
// outline is filled once per depth slice, each slice x-scaled by cos(angle) and x-shifted by
// (sliceDepth · sin(angle)), painted back-to-front with a depth shade. Purely decorative:
// transparent + ignores the mouse; also paints the static subtitle beneath it.
class SpinningTitle3D : public juce::Component, private juce::Timer
{
public:
    SpinningTitle3D()
    {
        setInterceptsMouseClicks(false, false);
        startTimerHz(30);
    }
    ~SpinningTitle3D() override { stopTimer(); }

    void resized() override;
    void paint(juce::Graphics&) override;

    // Toggle the animation (persisted app setting). When off, the component draws the plain
    // legacy 2D wordmark and stops its timer (no CPU). Portable: pure juce::Graphics either way.
    void setAnimate(bool shouldAnimate)
    {
        if (animate == shouldAnimate) return;
        animate = shouldAnimate;
        if (animate) startTimerHz(30); else stopTimer();
        repaint();
    }
    bool isAnimating() const noexcept { return animate; }

private:
    void timerCallback() override
    {
        angle += 0.026f;   // ~ one turn every ~4 s
        if (angle >= juce::MathConstants<float>::twoPi)
            angle -= juce::MathConstants<float>::twoPi;
        repaint();
    }
    void rebuildGlyphPath();

    juce::Path glyphPath;   // "J A S S" outline, centred at origin, scaled to the component
    float angle = 0.0f;
    bool  animate = true;   // false => plain static 2D title (legacy look)

    static constexpr int   kLayers = 18;     // extrusion slices (back → front)
    static constexpr float kDepth  = 9.0f;   // extrusion depth in px
};

// 21.13: the one-line notice after a load into B that left the beat / tempo behind - a band across
// the header's lower edge in layer B's tint, ~6 s, then it fades; a click dismisses it. No dialog.
class LoadNotice : public juce::Component, private juce::Timer
{
public:
    LoadNotice() { setInterceptsMouseClicks (true, false); }

    void show (const juce::String& text)
    {
        message = text;
        startMs = juce::Time::getMillisecondCounter();
        setAlpha (1.0f);
        setVisible (true);
        toFront (false);
        repaint();
        startTimerHz (30);
    }
    void dismiss() { stopTimer(); setVisible (false); }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        g.setColour (juce::Colour (0xff1e1b2e).interpolatedWith (rack::kLayerBColour, 0.35f));
        g.fillRoundedRectangle (r, 4.0f);
        g.setColour (rack::kLayerBColour);
        g.drawRoundedRectangle (r.reduced (0.5f), 4.0f, 1.0f);
        g.setColour (juce::Colours::white);
        g.setFont (juce::FontOptions (13.0f, juce::Font::bold));
        g.drawFittedText (message, getLocalBounds().reduced (10, 0), juce::Justification::centred, 1);
    }
    void mouseDown (const juce::MouseEvent&) override { dismiss(); }

private:
    void timerCallback() override
    {
        const auto t = (int) (juce::Time::getMillisecondCounter() - startMs);
        if (t >= kShowMs + kFadeMs) { dismiss(); return; }
        if (t > kShowMs) setAlpha (1.0f - (float) (t - kShowMs) / (float) kFadeMs);
    }
    static constexpr int kShowMs = 6000, kFadeMs = 700;
    juce::String message;
    juce::uint32 startMs = 0;
};

class SynthyEditor : public juce::AudioProcessorEditor,
                     private juce::Timer,
                     private juce::MidiKeyboardState::Listener   // notes played WHILE recording a
                                                                 // STEP SEQ figure (Story 15.4)
{
public:
    explicit SynthyEditor(SynthyProcessor&);
    ~SynthyEditor() override
    {
        stopTimer();
        processor.onStateReloaded = nullptr;   // the async re-load must not reach a dead editor
        processor.editorHooks = {};            // 19.1: the control channel answers "no editor" now
        if (rackBody != nullptr && rackBody->onShownFramesChanged != nullptr)
        {
            // 22.5: no rack on screen, nothing to select — the knobs are back on their fallback.
            rackBody->onShownFramesChanged = nullptr;
            rackBody->onModuleTouched = nullptr;
            processor.controllerReadout = nullptr;   // 22.13: the display falls back to the parameter's own text
            processor.setControllerFrames ({});
        }
        processor.getKeyboardState().removeListener (this);
        stepSeqPort.view.shutdown();   // no STEP SEQ stays armed (it would look enabled and stay silent), no preview keeps sounding
        // Dismiss the MODULES call-out NOW (before rackBody is destroyed): its RackCustomizePanel
        // holds a reference to *rackBody, so a callout left open when the editor closes would dangle.
        if (auto* co = modulesCallout.getComponent())
            co->dismiss();
        delete keysDialog.getComponent();   // 22.20: the KEYS dialog holds the processor - it goes with us
        if (auto* dw = standaloneWin.getComponent())   // detach our title-bar look before it dies
        {
            dw->removeChildComponent(&keysBtn);       // 22.20: KEYS lives in the title bar
            for (juce::Component* sc : { (juce::Component*) &scaleDownBtn, (juce::Component*) &scaleLabel, (juce::Component*) &scaleUpBtn })
                dw->removeChildComponent(sc);         // 7.9: so do the scale buttons
            dw->setLookAndFeel(nullptr);
        }
        setLookAndFeel(nullptr);
    }

    void paint(juce::Graphics&) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress& key) override;
    bool keyStateChanged(bool isKeyDown) override;   // F1..F12 preset-bank triggers (event-driven)
    void mouseDown(const juce::MouseEvent& e) override;   // right-click title => 3D-anim toggle menu
    void timerCallback() override;
    // JASS_Render --selftest only: the tick runs the controller's Record / Stop / function-pad routing
    // in the standalone alone, and the selftest's processor is the DAW path.
    void applyTransportRequestsForTest() { applyTransportRequests(); }
    // JASS_Render --selftest only: the editor's rack, to show a module or change the layer view as
    // the player's MODULES panel and LAYERS buttons do.
    rack::Rack* rackForTest() noexcept { return rackBody.get(); }
    Takes::Service& takesForTest() noexcept { return takeService; }
    // Story 7.10: the MODULES panel, built off screen and played - `text` typed into it, the
    // checkbox of the module titled `title` clicked, Esc pressed, its row pulled (which moves nothing).
    struct ModulesFilterProbe
    {
        int allRows = 0, afterEsc = 0;
        juce::StringArray narrowed;       // the rows shown with the text typed (zone headers as "[ZONE]")
        bool toggled = false;             // the click on the checkbox changed the module's visibility
        juce::StringArray allTitles;      // every row of the whole list, in the list's order
        bool dragLeavesOrder = false;     // a row pulled over its neighbours moves neither the rows nor the rack
    };
    ModulesFilterProbe modulesFilterForTest (const juce::String& text, const juce::String& title);
    // A double-click on MODULES hides every module that is switched off; the panel must not open
    // for it (maintainer 2026-12-28). So a click waits kModulesDoubleClickMs for a second one:
    // none comes - the panel opens; one comes - the rack is tidied and no panel is seen.
    static constexpr int kModulesDoubleClickMs = 300;
    void hideInactiveModules() { if (rackBody) rackBody->hideInactiveModules(); }
    bool modulesPanelOpenForTest() const noexcept { return modulesCallout != nullptr; }
    // Opens MODULES as a click does and sends `text` as key presses to its WINDOW - the way a
    // typed key travels, not straight into the panel. Returns the filter line; closes the panel.
    juce::String modulesTypedThroughWindowForTest (const juce::String& text);
    // Story 7.7: the rack's clip, and the display the editor fits itself to - set BEFORE an editor is
    // built (an empty area gives the machine's displays back). The budget lines of the MODULES panel
    // as text ("first\nsecond"), from numbers.
    RackScroller* rackScrollerForTest() noexcept { return rackScroller.get(); }
    double fitScaleForTest() const noexcept { return fitScale; }
    static void setDisplayForTest (juce::Rectangle<int> userArea, double scale);
    static juce::String budgetTextForTest (int need, double editorScale, juce::Rectangle<int> userArea, double displayScale, bool isDE);
    // Story 7.9: the editor's floor (design px) - what the help panel, a child of the editor, needs.
    static constexpr int kMinDesignH = 640;
    // UiScale as it stands in Settings.json: a number or a string, a decimal comma allowed;
    // clamped to 0.5 .. 1.0; 0 = missing or no number. And a display's start value.
    static double readUiScale (const juce::String& text);
    static double startUiScale (double displayScale);
    // The step below (dir < 0) / above the scale in force; 0 where there is none.
    static double nextUiScaleStep (double inForce, int dir);
    juce::String scaleReadoutForTest() const { return scaleLabel.getText(); }
    // The header row's controls (not the wordmark behind them), and a module's help as it opens.
    std::vector<juce::Component*> headerControlsForTest()
    {
        return { &saveBtn, &loadBtn, &deleteBtn, &randomBtn, &resetBtn, &presetNameLabel, &scaleDownBtn, &scaleLabel, &scaleUpBtn,
                 &controllerHelpBtn, &langBox, &modulesBtn };
    }
    juce::Rectangle<int> helpBoundsForTest (const juce::String& moduleId);
    // ...and STEP SEQ's own tick (the end of writing when the module is switched) and whether a
    // layer's STEP SEQ is the one on screen.
    void stepSeqTickForTest() { stepSeqPort.view.tick(); }
    bool stepSeqOnScreenForTest (int lane) const { return stepSeqPort.view.canWrite (lane); }

    // Story 9.6: the ONE place the editor asks the machine about keys - is a physical key down, is
    // JASS the foreground program, is Shift held right now. The F-keys, the computer keys' notes,
    // the re-arming of 1 / 2 / 3 / Enter / Space and the Shift look of the reset buttons all read
    // it. The app's answers are JUCE's (the defaults); JASS_Render --selftest feeds its own, so a
    // check can hold F3 down without anybody touching the keyboard.
    struct KeyState
    {
        std::function<bool (int keyCode)> isDown     = [] (int keyCode) { return juce::KeyPress::isKeyCurrentlyDown (keyCode); };
        std::function<bool()>             foreground = [] { return juce::Process::isForegroundProcess(); };
        std::function<bool()>             shift      = [] { return juce::ModifierKeys::getCurrentModifiersRealtime().isShiftDown(); };
    };
    void setKeyStateForTest (KeyState s) { keyState = std::move (s); }
    // ...and the timer's tick, for a check that does not want to wait for it.
    void tickForTest() { timerCallback(); }
    // ...and what STEP SEQ's and PERC's views show (the ring, the page, FOLLOW) - read only.
    const Modules::StepSeqView& stepSeqViewForTest() const noexcept { return stepSeqPort.view; }
    const Modules::PercView&    percViewForTest() const noexcept    { return percPort.view; }

private:
    SynthyProcessor& processor;
    KeyState keyState;
    SynthyLookAndFeel lnf;

    // Preset save/load (shared .synthy JSON format) + delete + randomize + reset
    juce::TextButton saveBtn { "SAVE" }, loadBtn { "LOAD" }, randomBtn { "RANDOM" }, resetBtn { "RESET" };
    juce::TextButton deleteBtn { "DELETE" };   // delete a preset FILE (to the recycle bin, confirmed)
    juce::TextButton modulesBtn { "MODULES" };   // show/hide menu (Story 4.2)
    bool modulesClickPending = false;            // a click on MODULES waits for its second
    int  modulesClickToken = 0;
    void updateModulesButton();                  // the tooltip names the double-click
    void showModulesMenu();
    void refitHeight();   // recompute window height from the rack's visible content (AD-12)
    double fitScale = 0.0;   // the ONE scale of the editor (0 = not computed yet); see refitHeight()
    // Story 7.9: the scale the installation wants - Settings.json's UiScale, or the start value of
    // the display the editor first stood on. It depends on nothing the rack shows, and once it
    // is settled a move to another display does not change it; fitScale is this, capped by the
    // display's width.
    double uiScaleWish = 0.0;
    bool   uiScaleSettled = false;
    static constexpr const char* kUiScaleKey = "UiScale";   // Settings.json
    // The screen the current fit was measured on. Dragging the window to a monitor of a different
    // size or scaling has to re-fit — nothing else triggers refitHeight() when only the position
    // changes, and the window would keep the other screen's scale.
    juce::Rectangle<float> lastFitDisplay;   // JUCE 9: userBounds is float
    double lastFitDisplayScale = 0.0;
    // The help panel opts OUT of that scale so its text stays readable — these three keep the
    // sizing, the "cancel the transform" and the resulting on-screen size in one place.
    double helpScale = 1.0;   // magnification the panel is currently shown at (>= 1.0)
    void fitHelpContent(const juce::String& title, const juce::String& body);
    int  helpPanelWidthOnScreen() const;
    void placeHelpPanel(int wantX, int wantY);
    Dialogs::FilePicker presetChooser;   // 9.6: every dialog through the one door (Dialogs.h)
    juce::Label presetNameLabel;                 // shows the currently loaded preset
    juce::String shownLabel;                     // last text pushed to the label (change-detect)
    void setPresetName(const juce::String& name);
    void updatePresetLabel();                    // composes "Preset: X" / "Current State"
    // Shared LOAD path (LOAD button, bank F-keys, control channel). `scope` unset = the layer
    // selection decides; `quiet` (19.1) = no dialogs, the outcome carries the error text instead.
    // 21.13: `info` = what a load into B left behind (no error), for the control channel.
    struct PresetLoadOutcome { bool ok = false; bool migrated = false; juce::String error; juce::String info; };
    LoadNotice loadNotice;                       // 21.13: "loaded into B: sound only ..."
    int loadBtnFocus = -1;                       // 21.13: layer focus the LOAD button was drawn for
    void updateLoadButton();                     // 21.13: "LOAD B" in B's tint while B alone is lit
    PresetLoadOutcome loadPresetFile(const juce::File& f, std::optional<PresetIO::LoadScope> scope = std::nullopt,
                                     bool quiet = false);
    juce::String savePresetFile(const juce::File& f);   // shared SAVE path (SAVE dialog + control channel); "" or the error
    void updateStandaloneTitle();                // "JUCE" + the control channel's tag (19.1)
    void resetAll();                             // the header's RESET (also the control channel's app.reset)
    // STEP SEQ header LOAD MIDI / SAVE MIDI (15.8) — of the layer whose module was clicked (21.8).
    void chooseMidiImport(int lane);
    void chooseMidiExport(int lane);
    void importMidiFigure(const juce::File& f, int lane);   // the import itself: figure into that STEP SEQ
    // PERC header LOAD MIDI / SAVE MIDI (16.5): the beat as a drum MIDI file.
    void choosePercMidiImport();
    void choosePercMidiExport();
    void importPercMidi(const juce::File& f);

    // Preset quick-access bank (F1..F12) — a MASTER BUS module. The 12 slot assignments are a
    // GLOBAL app setting (PresetIO::PresetBanks.json), not per-preset.
    PresetBankPanel* presetBank = nullptr;             // owned by rackOwned; typed handle for the F-keys
    std::array<juce::String, 12> presetSlots;          // slot -> preset name (mirrors the panel + the file)
    void triggerPresetSlot(int slot);                  // load the preset assigned to a slot (no-op if empty)
    void assignPresetSlot(int slot);                   // open the assign dialog for a slot
    void clearBankSlotsFor(const juce::String& name);  // remove every F-key assignment of this preset name
    void resetPresetBank();                            // restore factory bank (demos on F1..F4) — RESET button
    void pollPresetHotkeys();                          // F1..F12 edge detection (keyStateChanged + timer fallback)
    // F1..F12 (preset bank) — handled in keyStateChanged (event-driven): the on-screen keyboard
    // consumes only its note keys, so F-key transitions bubble up. A single press on a filled slot
    // loads; a DOUBLE press opens the assign dialog.
    bool          fKeyDown[12]       { };   // last observed physical state (press/release edge detect)
    juce::uint32  fKeyLastPressMs[12]{ };   // time of the previous press (double-press detection)

    // On-screen keyboard (the HOLD drone lives in the processor, Story 22.14)
    // Computer-key playing is OURS, not JUCE's (its mappings are cleared): MidiKeyboardComponent
    // keys its internal state by NOTE NUMBER, so shifting the octave under a held key desynchronises
    // it — the note-off would land on the new octave. We remember the note each PHYSICAL key started,
    // so a held note keeps playing (and releases correctly) across any number of octave shifts.
    struct ComputerKey
    {
        juce::KeyPress key;
        int offsetFromC = 0;
        int sounding    = -1;   // MIDI note this key started, or -1
    };
    void buildComputerKeyMap();                    // fills computerKeys (QWERTZ layout)
    void updateComputerKeys (bool allowNoteOn);    // reconcile physical key state -> notes
    void retuneSoundingComputerKeys();             // held keys follow an octave shift
    void releaseComputerKeys();                    // note-off everything we started
    std::vector<ComputerKey> computerKeys;
    std::unique_ptr<FillWidthKeyboard> keyboard;   // lives in the rack's Input zone (hideable)
    std::unique_ptr<PitchModWheels> wheels;        // 22.2 addendum: left of the keys in the same module
    LayerSelector* layerSelector = nullptr;        // 21.6: owned by rackOwned; keys 1 / 2 press it
    void pressSplitButton();                       // the keyboard's SPLIT button (or key 3): split on/off; double = LEARN
    juce::uint32 lastSplitPress = 0;               // ms counter of the last single SPLIT press (0 = none pending)
    bool layerKeyDown[2] {};                       // keys 1 / 2 held: auto-repeat is no double press
    void syncSplitButton();                        // its lit state and label from layerMode + the learn wait
    bool splitKeyDown = false;                     // key 3 edge detection (keyPressed auto-repeats)
    bool holdKeyDown = false;                      // Enter edge detection (22.17: Enter switches HOLD)
    bool spaceKeyDown = false;                     // 16.6: SPACE taken by a writing ring - its auto-repeat must not stop a latch or pluck

    // Without a TooltipWindow instance JUCE shows NO tooltips at all — every setTooltip in the
    // rack (module reset/info buttons, the full-text knob read-outs) was silent until this line.
    juce::TooltipWindow tooltipWindow { this, 400 };
    int kbBaseOctave = 4;   // computer-keyboard octave (Up / Down arrows shift it)

    // STEP SEQ's write cursor, pages and preview and PERC's writing ring and pages are the modules'
    // own view state (Story 2.6): stepSeqPort.view / percPort.view, declared with the ports below.
    // Story 22.6: the controller's Record / Stop presses as the processor counted them, last seen
    // (-1 = not read yet: the first tick only takes the counts, it acts on nothing).
    int  transportRecordSeen[2] { -1, -1 }, transportStopSeen = -1;   // 22.23: Record per mark layer
    int  laneStopSeen[2] { -1, -1 }, lanePlaySeen[2] { -1, -1 }, pinnedRecordSeen[2] { -1, -1 };   // 22.25: a pinned keyboard's transport
    void playSeqLane (int lane);   // the figure of that layer plays what was entered (the pad's Play, a pinned Play)
    void applyTransportRequests();
    // Story 22.7: function-pad presses per target as last seen (-1 = not read yet), and one press:
    // its module steps on from the state it is in (stopped -> recording -> playing -> stopped).
    // -1 = not seen yet. Filled, never a brace list: a target added later would start at 0 and the
    // first tick would act on presses counted before this editor existed (22.26).
    std::array<int, ControllerProfiles::kPadTargets> padRequestSeen = [] { std::array<int, ControllerProfiles::kPadTargets> a {}; a.fill (-1); return a; }();
    void stepFunctionPad (ControllerProfiles::PadTarget target);

    int controllerPercLane = -1;             // 16.4: PERC's LANE when the controller frames were last pushed
    int controllerFocusPushed = -1;          // 22.13: layer focus when the controller frames were last pushed (frame titles)
    // handleNoteOn runs on the AUDIO thread for hardware MIDI (MidiKeyboardState is pumped in
    // processBlock), so it only parks the note in STEP SEQ's view; the 30 Hz timer's tick writes it.
    void handleNoteOn  (juce::MidiKeyboardState*, int midiChannel, int midiNote, float velocity) override;
    void handleNoteOff (juce::MidiKeyboardState*, int midiChannel, int midiNote, float velocity) override;
    bool keyboardPlayable = true;   // mirrors keyboardOn: false => dimmed AND input-blocked
    bool keyboardHome = true;       // 7.8: the screen keyboard holds the key focus (else the editor does)
    bool inputFoldable = false;     // 7.8: a keyboard device is there (in a DAW: always)
    static constexpr const char* kFoldedZonesKey = "FoldedZones";   // Settings.json
    bool modalWasOpen = false;      // edge-detect: a modal popup (e.g. MODULES) closing => refocus keyboard

    // Layout bounds for paint() — the centred title band.
    juce::Rectangle<int> g_titleBounds;
    SpinningTitle3D spinningTitle;   // animated 3D "J A S S" wordmark + subtitle (fills g_titleBounds)
    // Standalone: our look for the JUCE wrapper's title bar ("JUCE", left-aligned) + a safe handle
    // to that top-level window so we can detach the look in the destructor.
    std::unique_ptr<juce::LookAndFeel> standaloneTitleLnF;
    juce::Component::SafePointer<juce::DocumentWindow> standaloneWin;
    int titleKeyboardsRevision = -1;                   // 22.20: the title bar lists the connected keyboards
    juce::String titleKeyboards;
    juce::Component::SafePointer<juce::CallOutBox> modulesCallout;   // MODULES call-out; dismissed on teardown
    bool title3DAnimated = true;     // persisted: 3D header animation on/off (right-click title)
    int  loadedFormatVersion = 4;    // FormatVersion of the last preset loaded via the LOAD dialog
                                     // (shown in the right-click title info menu; AC6 of Story 9.2)
    static juce::File titleAnimFile();       // %AppData%\Synthy setting for the 3D-title toggle
    static bool loadTitleAnimated();         // persisted flag, else true
    static void saveTitleAnimated(bool on);

    // The rack IS the editor body now (legacy per-module panels removed in Story 3.3):
    // buildRack() assembles every module as a declarative descriptor (AD-1) and
    // the Rack owns all placement (AD-2). The header chrome + keyboard sit in their own
    // bands.
    // DECLARATION ORDER MATTERS (members destruct in reverse): rackOwned holds the Display
    // components (ADSR curve, scope, spectrum, preset bank) that the rack's ModuleFrames reference
    // by raw pointer. rackBody MUST be declared AFTER rackOwned so it is destroyed FIRST — otherwise
    // the frames would dangle over already-freed Displays during teardown.
    // Story 2.5: the module hosts (layer A, layer B). Bind closures hold raw pointers into them and
    // their components land in rackOwned - declared BEFORE both, so they are destroyed last.
    std::unique_ptr<ModuleHost> moduleHostA, moduleHostB;
    Modules::KarplusPort karplusPort;         // the instrument's side of the ports the modules declare
    Modules::LayersPort layersPort;
    Modules::PresetBankPort presetBankPort;
    Modules::CapturePort capturePort;
    Modules::KeyboardPort keyboardPort;
    Modules::StepSeqPort stepSeqPort;         // ...and STEP SEQ's and PERC's, each with the module's view state
    Modules::PercPort percPort;
    Modules::VocoderPort vocoderPort;         // 21.19: VOCODER's recorder ...
    Takes::Service takeService;               // ... which is this (the microphone is open only while a take runs)
    juce::OwnedArray<juce::Component> rackOwned;   // owns the rack's Display components (ADSR curve, scope, spectrum)
    std::unique_ptr<RackScroller> rackScroller;    // 7.7: the rack's clip; declared before the rack, so it outlives it
    std::unique_ptr<rack::Rack> rackBody;
    juce::String controllerMarkAt[2];              // 7.7: where each layer's mark was last drawn (entry + frame)
    void scrollModuleIntoView (const juce::String& entryId);
    bool shiftShownOnReset = false;   // 7.6: last Shift state shown on the module ↺ icons
    void buildRack();           // the rack, its two layer hosts, the modules' descriptors handed on - nothing of a module
    void serveModulePorts();    // the instrument's side of the ports the modules declare
    void loadPresetBank();      // PRESETS' F-key assignments: a file of the installation

    // Online help (Story 6.1): a header language selector + one shared movable HelpPanel.
    juce::ComboBox langBox;                 // EN / DE
    // Story 22.20: KEYS opens the one-time keyboard configuration - one row per MIDI input device:
    // its controller profile (or none) and its layer (follows the selection / A / B). It replaces
    // 22.1's profile combo and 22.19's B CH. Standalone only (hidden in a DAW).
    juce::TextButton keysBtn { "KEYS" };
    juce::Component::SafePointer<juce::DialogWindow> keysDialog;   // non-modal; deleted with the editor
    void showKeysDialog();
    // Story 22.11: a small "?" beside KEYS opens the controller help page
    // (Resources/<LANG>/controller.md) in the shared HelpPanel. Shown wherever KEYS is.
    juce::TextButton controllerHelpBtn { "?" };
    // Story 7.9: the scale buttons - one step of 0.6 .. 1.0 down / up, the scale in force between
    // them. In the standalone they sit in the window's title bar, left of minimise / close
    // (maintainer 2026-12-28, at the instrument); in a DAW, which has no title bar of ours, in the
    // header row at the right.
    bool scaleInTitleBar = false;
    int  titleBarScaleW = 0;      // the window width the three were last placed for
    void placeTitleBarScale();
    juce::TextButton scaleDownBtn { "<<" }, scaleUpBtn { ">>" };
    juce::Label scaleLabel;
    void stepUiScale (int dir);
    void updateScaleButtons();
    bool keyboardChannelsSet = false;   // the on-screen keyboard shows the device carriers (standalone)
    void showControllerHelp();
    // Story 22.5: the knobs follow the selected module. The processor owns the selection; the
    // editor pushes the frames the rack shows (after every applied layout) and reads the selection
    // back for the marker. Standalone only — in a DAW neither is wired.
    void pushControllerFrames();
    bool controllerReadoutFor (const juce::String& paramId, juce::String& caption, juce::String& text, float& bar01);   // 22.13
    void syncControllerMark();
    int controllerMarkRevision = -1;        // selection revision the marker was last drawn for
    juce::String currentLang { "EN" };      // active help language (persisted as a global app setting)
    std::unique_ptr<HelpPanel> helpPanel;   // reused for every module; closed via ✕ / ESC
    juce::String currentHelpId;             // module/zone id currently shown (for live re-render on language switch)
    void showModuleHelp(const juce::String& id);
    void showZoneHelp(rack::Rack::Zone zone);   // shared HelpPanel for a group header's info icon
    static juce::File uiLanguageFile();     // %AppData%\Synthy settings file for the language choice
    static juce::String loadUiLanguage();   // persisted language, else "EN"
    static void saveUiLanguage(const juce::String& lang);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SynthyEditor)
};
