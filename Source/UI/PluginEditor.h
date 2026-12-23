#pragma once
#include <JuceHeader.h>
#include "../PluginProcessor.h"
#include "../Modules/ModuleHost.h"   // the generic module host (Story 2.5)
#include "../Audio/PresetIO.h"           // PresetIO::LoadScope (loadPresetFile)
#include <optional>
#include "WaveformDisplay.h"
#include "SpectrumDisplay.h"
#include "PresetBankPanel.h"          // PRESETS quick-access bank (F1..F12)
#include "rack/SynthyLookAndFeel.h"   // the single shared look (AD-7), moved into rack/
#include "rack/Rack.h"
#include "HelpPanel.h"                // movable per-module help panel (Story 6.1)
#include "PercGrid.h"                 // PERC step field + instrument names (Story 16.1)
#include "PitchModWheels.h"           // KEYBOARD's pitch + mod wheels (Story 22.2 addendum)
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

// OSC wave view (Story 21.12): two periods of the oscillator's wave, rendered offline through the
// real Oscillator code (renderWavePeriod, DSP/OscWaveView.h) from the module's WAVE, ROUND, FB,
// VOICES, DETUNE and MIX plus the live modulation the frame feeds it (the same idle feed that
// lights the knob rings: LFOs, CHAOS, mod wheel - not envelope / velocity). Normalised: shape, not
// level. A 20 Hz change check; the render itself happens only in paint, i.e. only while the view
// is showing (folded behind the WAVE latch = hidden = nothing rendered) and the values moved.
class OscWaveDisplay : public juce::Component, public rack::LiveFeedReceiver, private juce::Timer
{
public:
    // `oscIndex` 1..3; `layerPrefix` "" = layer A, "b" = layer B (OSC params are layered).
    OscWaveDisplay(juce::AudioProcessorValueTreeState& apvts, juce::Colour colour, int oscIndex,
                   const juce::String& layerPrefix = {})
        : col(colour), osc(juce::jlimit(1, 3, oscIndex) - 1)
    {
        namespace P = Parameters::ID;
        const int i = osc + 1;
        pWave   = apvts.getRawParameterValue(layerPrefix + P::oscWave(i));
        pRound  = apvts.getRawParameterValue(layerPrefix + P::oscRound(i));
        pFb     = apvts.getRawParameterValue(layerPrefix + P::oscFeedback(i));
        pVoices = apvts.getRawParameterValue(layerPrefix + P::oscUniVoices(i));
        pDetune = apvts.getRawParameterValue(layerPrefix + P::oscUniDetune(i));
        pMix    = apvts.getRawParameterValue(layerPrefix + P::oscSsMix(i));
        setInterceptsMouseClicks(false, false);
        startTimerHz(20);
    }
    ~OscWaveDisplay() override { stopTimer(); }

    void paint(juce::Graphics&) override;

    // rack::LiveFeedReceiver: this OSC's own offsets plus the "Alle OSC" ones.
    void setLiveFeed(const rack::LiveModFeed& feed) override
    {
        auto pick = [&feed, this] (LFOTarget t)
        {
            return Offset { feed.byTarget[(size_t) t], feed.osc[osc][ModDest::oscParamSlot(t)] };
        };
        mRound  = pick(LFOTarget::OscRound);
        mFb     = pick(LFOTarget::OscFeedback);
        mDetune = pick(LFOTarget::OscDetune);
        mVoices = pick(LFOTarget::OscVoices);
        check();
    }

    // The values the picture is drawn with: the knobs plus the fed modulation, scaled and clamped
    // as the voice does (OscMod).
    OscViewParams currentParams() const;

private:
    struct Offset { float global = 0.0f, own = 0.0f; };

    void timerCallback() override { check(); }
    void check()
    {
        if (! isShowing()) return;   // folded or hidden: no work at all
        if (currentParams() != drawn) repaint();
    }

    std::atomic<float> *pWave = nullptr, *pRound = nullptr, *pFb = nullptr,
                       *pVoices = nullptr, *pDetune = nullptr, *pMix = nullptr;
    Offset mRound, mFb, mDetune, mVoices;
    OscViewParams drawn;           // what `wave` was rendered from
    std::vector<float> wave;       // two periods, normalised (empty = not rendered yet)
    juce::Colour col;
    int osc = 0;                   // 0..2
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
        for (int l = 0; l < SynthyProcessor::kNumLanes; ++l)
            processor.setSeqRecordArmed (l, false);   // a closed window must never leave a sequencer
                                                      // rootless — it would look enabled and stay silent
        stopAudition();   // the timer is gone — close a running STEP SEQ preview by hand
        // Dismiss the MODULES call-out NOW (before rackBody is destroyed): its RackCustomizePanel
        // holds a reference to *rackBody, so a callout left open when the editor closes would dangle.
        if (auto* co = modulesCallout.getComponent())
            co->dismiss();
        delete keysDialog.getComponent();   // 22.20: the KEYS dialog holds the processor - it goes with us
        if (auto* dw = standaloneWin.getComponent())   // detach our title-bar look before it dies
        {
            dw->removeChildComponent(&keysBtn);       // 22.20: KEYS lives in the title bar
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

private:
    SynthyProcessor& processor;
    SynthyLookAndFeel lnf;

    // Preset save/load (shared .synthy JSON format) + delete + randomize + reset
    juce::TextButton saveBtn { "SAVE" }, loadBtn { "LOAD" }, randomBtn { "RANDOM" }, resetBtn { "RESET" };
    juce::TextButton deleteBtn { "DELETE" };   // delete a preset FILE (to the recycle bin, confirmed)
    juce::TextButton modulesBtn { "MODULES" };   // show/hide menu (Story 4.2)
    void showModulesMenu();
    void refitHeight();   // recompute window height from the rack's visible content (AD-12)
    double fitScale = 0.0;   // the ONE display-fit scale (0 = not computed yet); see refitHeight()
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
    std::unique_ptr<juce::FileChooser> presetChooser;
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
    void doublePercPattern();                    // PERC header x2: pattern doubles behind itself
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

    // Preview of a STEP SEQ step while it is edited (Story 15.3). The step's value is an offset in
    // semitones, so it needs a reference — seqPitchReference(): the LATCHED root while a figure is
    // running (what you click is what the loop plays), otherwise the computer keyboard's current C.
    // Story 21.8: every STEP SEQ function takes the LANE (= the layer whose module it is: 0 = A,
    // 1 = B); the preview plays on that layer's audition channel, so B's steps sound in B.
    void auditionStep (int lane, int semitones, bool sounding, bool accented = false);
    void stopAudition();              // close a running preview, whichever lane it belongs to
    // GATE preview: sound the step for gate% of the current step length (TIE / SLIDE = one full
    // step), re-triggering on every call so a scrubbed gate is heard length by length.
    void auditionStepGated (int lane, int semitones, bool accented, int gate);
    int  seqPitchReference (int lane) const;   // the root a step offset actually sounds against (15.6)
    std::array<int, SynthyProcessor::kNumLanes> seqRefShown { -1, -1 };   // last reference the note boxes were texted with
    int auditionNote  = -1;   // MIDI note currently previewing, or -1
    int auditionChannel = SynthyProcessor::kAuditionChannel;   // ...and the channel it sounds on
    bool auditionAccented = false;   // 15.2: preview velocity of the sounding audition note
    int auditionTicks = 0;    // 30 Hz timer ticks until the safety release (a wheel or a typed
                              // value has no drag end that could close the note)

    // --- Writing a figure by playing it (Story 15.4) ------------------------------------------
    // The write cursor is the ONE step the next played note goes into: 0-based, -1 = not recording.
    // Pure UI state — nothing about it belongs in a preset (AC9). Reset (↺) arms it at step 0, a
    // click on any step knob moves it there; past LEN it wraps to step 0 (16.6 maintainer test), and
    // ESC or STEP SEQ going off clears it.
    // One cursor for the whole rack (21.8): it sits in ONE lane's figure at a time.
    int  seqCursor = -1;
    int  seqCursorLane = 0;
    void seqSetCursor (int lane, int step);  // -1 stops; also drives that lane's record flag
    void seqStopCursor() { seqSetCursor (seqCursorLane, -1); }
    // Story 16.6: PERC's writing ring - one cell the keys edit. Its lane is the selected lane
    // (percLane), so only the STEP is stored: 0-based, -1 = no ring. UI state, never persisted.
    // One ring in the rack: setting it ends STEP SEQ's cursor, and seqSetCursor (step >= 0) ends it.
    int  percRing = -1;
    bool percOnLast = false;                 // edge: PERC switched off or on (ends the ring)
    void percSetRing (int step);             // -1 ends; >= 0 ends STEP SEQ's cursor, shows the ring's page
    void percStopRing() { percSetRing (-1); }
    int  percRingLane() const;               // the selected lane, 0-based
    void percRingReveal();                   // bring the ring's half and page into view
    void percRingWrite (int velocity);       // ENTER (127) / Shift+ENTER (64) / SPACE (0): write, move on
    bool percRingKey (const juce::KeyPress& key);   // the ring's keys other than ENTER; true = taken
    // Story 22.6: the controller's Record / Stop presses as the processor counted them, last seen
    // (-1 = not read yet: the first tick only takes the counts, it acts on nothing).
    int  transportRecordSeen[2] { -1, -1 }, transportStopSeen = -1;   // 22.23: Record per mark layer
    void applyTransportRequests();
    void setPercRecording (bool on);         // 22.10: PERC live recording (ends a STEP SEQ cursor)
    // Story 22.7: function-pad presses per target as last seen (-1 = not read yet), and one press:
    // its module steps on from the state it is in (stopped -> recording -> playing -> stopped).
    std::array<int, ControllerProfiles::kPadTargets> padRequestSeen { -1, -1, -1 };
    void stepFunctionPad (ControllerProfiles::PadTarget target);

    // --- Step pages (16.3) ---------------------------------------------------------------------
    // View state for the two paged sequencer grids: which 48-step page is shown, and whether the
    // display follows the playhead (the catch convention: a MANUAL page pick pauses FOLLOW so the
    // page cannot flip away under an editing cursor; re-latching jumps to the playing page). The
    // ModuleFrames poll these through their descriptor's paging hooks and rebuild/repaint on a
    // change; the timer below does the auto-flip. Pure UI state — never in a preset.
    std::array<int,  SynthyProcessor::kNumLanes> seqShownPage { 0, 0 };   // per STEP SEQ (21.8)
    std::array<bool, SynthyProcessor::kNumLanes> seqFollow    { true, true };
    int  percShownPage = 0;
    bool percFollow    = true;
    int controllerPercLane = -1;             // 16.4: PERC's LANE when the controller frames were last pushed
    int controllerFocusPushed = -1;          // 22.13: layer focus when the controller frames were last pushed (frame titles)
    PercGrid* percGrid = nullptr;            // typed pointer (rackOwned owns it): page offset pushes
    int  seqPlayingPage (int lane) const;   // page under that lane's playhead, -1 when not running
    int  percPlayingPage() const;
    void setSeqPage  (int lane, int page, bool manual);   // manual = a page-button pick (pauses FOLLOW)
    void setPercPage (int page, bool manual);
    void seqWriteNote (int midiNote);        // write the cursor's step from a played note, advance
    void seqAdvanceCursor();                 // next step, past LEN back to step 0
    void seqSkipStep();                      // SPACE: switch this step OFF (a rest) and move on
    void seqKeepStep (bool accent);          // ENTER / Shift+ENTER: switch this step ON (plain / accented) and move on (15.9)
    // handleNoteOn runs on the AUDIO thread for hardware MIDI (MidiKeyboardState is pumped in
    // processBlock), so it only parks the note here; the 30 Hz timer picks it up on the message
    // thread and does the parameter write. -1 = nothing pending.
    std::atomic<int> seqPendingNote { -1 };
    static constexpr int kSeqPendingFromB = 256;   // 22.20: the parked note came from a keyboard pinned to B (B's figure only)
    static constexpr int kSeqPendingFromA = 512;   // ...pinned to A (A's figure only)
    std::array<bool, SynthyProcessor::kNumLanes> seqOnLast { false, false };   // edge: "STEP SEQ was switched off" (ends a recording)
    void handleNoteOn  (juce::MidiKeyboardState*, int midiChannel, int midiNote, float velocity) override;
    void handleNoteOff (juce::MidiKeyboardState*, int midiChannel, int midiNote, float velocity) override;
    bool keyboardPlayable = true;   // mirrors keyboardOn: false => dimmed AND input-blocked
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
    int shownSampleSets = -1;   // set count the SET combo was last listed with (12.6 background preload)
    juce::OwnedArray<juce::Component> rackOwned;   // owns the rack's Display components (ADSR curve, scope, spectrum)
    std::unique_ptr<rack::Rack> rackBody;
    bool shiftShownOnReset = false;   // 7.6: last Shift state shown on the module ↺ icons
    void buildRack();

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
