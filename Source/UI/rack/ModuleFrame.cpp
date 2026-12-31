#include "ModuleFrame.h"
#include "../HelpTextStore.h"
#include "../RackScroller.h"              // WheelClaim (Story 7.7)
#include "SearchList.h"                   // SearchCombo: a long list is searched by typing (Story 7.10)
#include "../../DSP/ModMatrixCatalog.h"   // ModDest::oscParamSlot — per-OSC ring routing
#include "../../Audio/PresetIO.h"         // presetBaseline01 — double-click = the preset's value
#include "../../Audio/PatternStore.h"     // StepPattern — what a pattern cell binds to (AD-14)

namespace rack
{
    namespace
    {
        // typeColour() is shared from ModuleDescriptor.h (single source of the palette).

        juce::Label* makeCaption (juce::OwnedArray<juce::Label>& store, const juce::String& text)
        {
            auto* l = store.add (new juce::Label ({}, text));
            l->setJustificationType (juce::Justification::centred);
            // Font comes from SynthyLookAndFeel::getLabelFont (the one uniform UI size);
            // no per-label size here so captions match the value boxes and combos.
            l->setInterceptsMouseClicks (false, false);
            // No side border: a juce::Label keeps 5 px left and right, and in a narrow cell that
            // alone squeezed CUTOFF, DETUNE, GLOBAL or STRETCH although the cell had the room
            // (layout check, Story 9.6). The cell's own 2 px padding keeps neighbours apart.
            l->setBorderSize ({ 1, 0, 1, 0 });
            return l;
        }

        // Mirror a parameter's (float) range onto a (double) Slider so a decoupled
        // display-transform knob spans and skews exactly like its param (Story 1.4).
        juce::NormalisableRange<double> toDoubleRange (const juce::NormalisableRange<float>& r)
        {
            return { (double) r.start, (double) r.end, (double) r.interval,
                     (double) r.skew, r.symmetricSkew };
        }

        // The GATE knob's travel vs. the stored gate (maintainer 2026-10-11: reaching TIE without
        // Shift). The STORE keeps the 15.7 contract — 5..100 %, 101 = TIE, 102 = SLIDE — but on the
        // KNOB the two names are BANDS of kGateBand positions each above 100, so a plain turn
        // lands on them instead of skipping the single tick 101 was. Store → knob puts the value
        // in the middle of its band; knob → store collapses the band back to 101 / 102.
        constexpr int kGateBand = 5;
        constexpr int kGateKnobMax = 100 + 2 * kGateBand;   // 110: 101..105 = TIE, 106..110 = SLIDE

        inline int gateKnobToValue (double knob) noexcept
        {
            const int v = juce::roundToInt (knob);
            if (v <= 100)               return juce::jmax (StepPattern::kGateMin, v);
            if (v <= 100 + kGateBand)   return StepPattern::kGateTie;
            return StepPattern::kGateSlide;
        }

        inline double gateValueToKnob (int value) noexcept
        {
            if (value >= StepPattern::kGateSlide) return 100 + kGateBand + (kGateBand + 1) / 2;   // 108
            if (value == StepPattern::kGateTie)   return 100 + (kGateBand + 1) / 2;               // 103
            return (double) juce::jlimit (StepPattern::kGateMin, 100, value);
        }

        // Three-state step switch (15.2): a click cycles OFF (rest) → ON → ACCENTED → OFF — the
        // TR-909's second-press gesture — over TWO bool parameters (the step's on/off and its
        // accent). ParameterAttachments keep it repainting on preset/host changes WITHOUT firing
        // the cycle: only a real mouse click advances the state (the #56 lesson — a loader replay
        // must never read as a gesture). Drawn by hand so the third state fits the checkbox look:
        // empty = rest, tick = on, filled + tick = accented.
        // The three-state glyph (off → on → accented) shared by both switch kinds below: the
        // parameter-bound StepSwitch (any module that declares toggleParamId + accentParamId)
        // and the PatternStepSwitch of a pattern cell (AD-14), whose state lives in the store.
        class StepSwitchBase : public juce::Button
        {
        public:
            StepSwitchBase() : juce::Button ({}) {}
            virtual bool isOn()       const = 0;
            virtual bool isAccented() const = 0;

            // The drawn box keeps the button's ORIGINAL size; the bounds around it are a larger
            // hit target (the little box was too small to aim at — maintainer 2026-08-26). The
            // glyph stays anchored in the top-right corner, exactly where the whole button used
            // to sit, so the bigger target changes nothing visually.
            static constexpr int kGlyphW = 16, kGlyphH = 15;

            void paintButton (juce::Graphics& g, bool over, bool down) override
            {
                auto r = getLocalBounds().removeFromTop (kGlyphH).removeFromRight (kGlyphW)
                                         .toFloat().reduced (3.0f);
                const auto tick = findColour (juce::ToggleButton::tickColourId);
                const auto box  = findColour (juce::ToggleButton::tickDisabledColourId);
                if (isAccented())
                {
                    g.setColour (tick.withAlpha (0.45f));   // the "hot" fill behind the tick
                    g.fillRoundedRectangle (r, 3.0f);
                }
                g.setColour (over || down ? box.brighter (0.4f) : box);
                g.drawRoundedRectangle (r, 3.0f, 1.0f);
                if (isOn())
                {
                    g.setColour (tick);
                    auto t = r.reduced (2.5f);
                    juce::Path p;
                    p.startNewSubPath (t.getX(), t.getCentreY());
                    p.lineTo (t.getX() + t.getWidth() * 0.35f, t.getBottom() - 1.0f);
                    p.lineTo (t.getRight(), t.getY());
                    g.strokePath (p, juce::PathStrokeType (1.6f));
                }
            }
        };

        class StepSwitch : public StepSwitchBase
        {
        public:
            StepSwitch (juce::AudioProcessorValueTreeState& state,
                        const juce::String& onId, const juce::String& accId)
                : onValue  (state.getRawParameterValue (onId)),
                  accValue (state.getRawParameterValue (accId)),
                  onAtt  (*state.getParameter (onId),  [this] (float) { repaint(); }),
                  accAtt (*state.getParameter (accId), [this] (float) { repaint(); })
            {
            }

            bool isOn()       const override { return onValue  != nullptr && onValue->load()  > 0.5f; }
            bool isAccented() const override { return accValue != nullptr && accValue->load() > 0.5f; }

            void clicked() override
            {
                // Complete gestures, so a host records single automation events. The accent is
                // written FIRST on the way up (on+accent land as one audible state change) and
                // cleared first on the way out.
                const bool on = isOn(), acc = isAccented();
                if (! on)       { accAtt.setValueAsCompleteGesture (0.0f); onAtt.setValueAsCompleteGesture (1.0f); }
                else if (! acc) { accAtt.setValueAsCompleteGesture (1.0f); }
                else            { accAtt.setValueAsCompleteGesture (0.0f); onAtt.setValueAsCompleteGesture (0.0f); }
            }

        private:
            std::atomic<float>* onValue;
            std::atomic<float>* accValue;
            juce::ParameterAttachment onAtt, accAtt;
        };

        // The pattern cell's switch (AD-14): same gesture, state in the StepPattern. No
        // attachment — the frame's timer repaints it when the store's revision moves.
        class PatternStepSwitch : public StepSwitchBase
        {
        public:
            PatternStepSwitch (StepPattern& p, int absStep) : fig (p), step (absStep) {}

            bool isOn()       const override { return fig.on (step); }
            bool isAccented() const override { return fig.accent (step); }

            void clicked() override
            {
                const bool on = isOn(), acc = isAccented();
                if (! on)       { fig.setAccent (step, false); fig.setOn (step, true); }
                else if (! acc) { fig.setAccent (step, true); }
                else            { fig.setAccent (step, false); fig.setOn (step, false); }
                repaint();
            }

        private:
            StepPattern& fig;
            int step;
        };
    }

    // The frame's OWN flag only: JUCE calls this for the component whose setVisible changed, so a
    // minimised window or a hidden parent never arrives here (15.10; HOLD's rule of 22.14).
    void ModuleFrame::visibilityChanged()
    {
        if (desc.onShownChanged)
            desc.onShownChanged (isVisible());
    }

    ModuleFrame::ModuleFrame (juce::AudioProcessorValueTreeState& a, ModuleDescriptor d)
        : apvts (a), desc (std::move (d))
    {
        assertFitsClass (desc);   // debug guardrail (Story 1.1)
        buildHeader();
        headerButtonAtts = buttonAtt.size();   // 16.3: a body rebuild clears only what buildBody adds
        buildBody();

        // Make THIS frame's OWN controls never grab keyboard focus on click, so a module revealed
        // AFTER the editor's one-time dropFocus pass (auto-shown on preset load) doesn't steal focus
        // from the on-screen keyboard. ONLY the frame's own widgets are touched (ownedWidgets + the
        // header icons) — NOT external Display components (the KEYBOARD, scope, spectrum, ADSR curve),
        // which the frame merely hosts; the keyboard must stay the sole keyboard-focus holder. Value
        // boxes still grab focus on demand (their TextEditor is created per-edit, unaffected here).
        auto noFocus = [] (juce::Component* c)
        {
            if (c != nullptr) { c->setWantsKeyboardFocus (false); c->setMouseClickGrabsKeyboardFocus (false); }
        };
        for (auto* w : ownedWidgets) noFocus (w);
        noFocus (enableBtn.get());
        noFocus (&resetBtn);
        noFocus (infoBtn.get());

        if (desc.enableParam.isNotEmpty())
            enableValue = apvts.getRawParameterValue (desc.enableParam);

        // 15.10: a frame is born invisible, and a layer-B frame is added to the rack that way without
        // any visibility event - the module hears "not on screen" here, "on screen" from the layout.
        if (desc.onShownChanged)
            desc.onShownChanged (isVisible());

        // 22.5: a press on the frame or any child, or a wheel turn over a control, is a touch of
        // this module (see touched). Nested, so the controls keep their own mouse handling.
        addMouseListener (&touchListener, true);

        // Seed the dependent-combo watch cache with the current values so the first poll only fires
        // on a REAL change (e.g. a user picking a MODULE, or a preset load), not on startup.
        lastWatched.resize (desc.comboDeps.size(), 0);
        for (size_t i = 0; i < desc.comboDeps.size(); ++i)
            if (auto* raw = apvts.getRawParameterValue (desc.comboDeps[i].watchParamId))
                lastWatched[i] = (int) raw->load();
        listBuiltFor = lastWatched;   // buildBody (above) filled the lists from these values

        // Apply the mode-dependent knob states NOW (not on the first tick 50 ms later), so an
        // irrelevant knob never flashes up live before greying out.
        updateCondKnobs();

        // Pattern-length marker (16.2): the LEN param whose value places the red line.
        if (desc.lenMarkerLengthParam.isNotEmpty())
            markerLen = apvts.getRawParameterValue (desc.lenMarkerLengthParam);

        // Poll-and-repaint-on-change (mirrors EnvelopeDisplay) whenever the module has a
        // dynamic active state — an enable param, a derived predicate, dependent combos, a
        // per-knob relevance predicate, or the pattern-length marker.
        if (enableValue != nullptr || desc.enabledWhen || ! desc.comboDeps.empty()
            || ! condKnobs.empty() || ! markedKnobs.empty() || markerLen != nullptr
            || desc.paging.pageCount > 1
            || ! laneKnobs.empty()   // 16.4: the selected lane is polled
            || std::any_of (dynCombos.begin(), dynCombos.end(), [] (const auto& dc) { return dc.version != nullptr; })   // 2.6: a list that follows a store
            || std::any_of (desc.headerActions.begin(), desc.headerActions.end(),
                            [] (const auto& a) { return a.onToggle && a.isOn; }))   // 22.6: a latch set elsewhere
        {
            dimmed = ! moduleEnabled();
            startTimerHz (20);
        }
    }

    ModuleFrame::~ModuleFrame() { stopTimer(); removeMouseListener (&touchListener); }

    void ModuleFrame::touched (const juce::MouseEvent& e, bool wheel)
    {
        // The A | B switch and the help icon are not touches (maintainer 2026-11-27): one swaps the
        // frame, the other opens a text. A press counts anywhere else (title bar and body too); the
        // wheel only over a control — over the bare frame or the title it turns nothing.
        auto within = [&e] (const juce::Component* c)
        {
            return c != nullptr && (e.originalComponent == c || c->isParentOf (e.originalComponent));
        };
        if (within (layerABtn.get()) || within (layerBBtn.get()) || within (infoBtn.get()))
            return;
        // 22.23: a control flagged "noControllerTouch" (LAYERS' A / B selector) is no touch either -
        // a double-click on A in view B marked LAYERS for B, then for A (maintainer 2026-12-14).
        for (auto* c = e.originalComponent; c != nullptr && c != this; c = c->getParentComponent())
            if (c->getProperties()["noControllerTouch"])
                return;
        // The title bar: the header strip of the frame itself, or the title label.
        const bool onFrame  = e.originalComponent == this;
        const bool titleBar = within (&titleLabel) || (onFrame && e.y < kHeaderH);
        if (wheel && (onFrame || titleBar))
            return;
        // Story 7.7: a wheel that rolled the rack turned nothing - the mark stays where it is.
        if (wheel && WheelClaim::heldBy (WheelClaim::Owner::rack, e))
            return;
        if (onTouched) onTouched (titleBar);
    }

    void ModuleFrame::setControllerMark (int marks, const juce::String& bankTextA, const juce::String& bankTextB, int bank)
    {
        marks &= 3;
        const bool selected = marks != 0;
        const std::array<juce::String, 2> text { (marks & 1) != 0 ? bankTextA : juce::String(),
                                                 (marks & 2) != 0 ? bankTextB : juce::String() };
        if (! selected) bank = 0;
        if (marks == controllerMarks && text == controllerBankText && bank == controllerBank)
            return;
        controllerMarks = marks;
        controllerBankText = text;
        controllerBank = bank;
        // Where each countable control sits: buildBody makes one cell per body element, in body
        // order, except for a Display without a component — so a body index maps to a cell index
        // by counting. Looked up here, not at paint time (a combo's provider is asked).
        controllerCells.clear();
        controllerCellBanks.clear();
        if (selected)
            for (const auto& c : rack::countableControls (desc))
            {
                int cell = 0;
                for (int bi = 0; bi < c.bodyIndex; ++bi)
                {
                    const auto* disp = std::get_if<Display> (&desc.body[(size_t) bi]);
                    if (disp == nullptr || disp->component != nullptr) ++cell;
                }
                controllerCells.push_back (cell);
                controllerCellBanks.push_back (c.bank);
            }
        repaint();
    }

    bool ModuleFrame::readoutFor (const juce::String& paramId, juce::String& caption, juce::String& text, float& bar01) const
    {
        if (paramId.isEmpty())
            return false;
        auto onOff = [this] (const juce::String& id)
        {
            const auto* v = apvts.getRawParameterValue (id);
            return juce::String (v != nullptr && v->load() >= 0.5f ? "On" : "Off");
        };
        if (paramId == desc.enableParam)
        {
            caption = desc.title;
            text = onOff (paramId);
            bar01 = -1.0f;
            return true;
        }
        // The id a body element is bound to right now (a step page, the selected lane).
        auto bound = [this] (const juce::String& id) { return idIsPaged (id) ? pagedId (id) : rack::laneKnobId (desc, id); };
        // One cell per body element, except a Display without a component (as setControllerMark).
        size_t cell = 0;
        for (const auto& el : desc.body)
        {
            if (const auto* disp = std::get_if<Display> (&el); disp != nullptr && disp->component == nullptr)
                continue;
            const size_t ci = cell++;
            if (ci >= cells.size())
                break;
            const auto& c = cells[ci];
            const juce::String shownCaption = c.caption != nullptr ? c.caption->getText() : juce::String();
            if (const auto* k = std::get_if<Knob> (&el))
            {
                const bool main = k->paramId.isNotEmpty() && bound (k->paramId) == paramId;
                const bool alt  = ! main && k->altParamId.isNotEmpty() && bound (k->altParamId) == paramId;
                if (! main && ! alt)
                    continue;
                juce::Slider* s = dynamic_cast<juce::Slider*> (c.widget);
                if (alt)
                {
                    s = nullptr;
                    for (const auto& a : altKnobs)
                        if (a.main == c.widget) s = a.alt;
                }
                if (s == nullptr)
                    return false;
                caption = shownCaption;
                text = s->getTextFromValue (s->getValue());
                const auto* p = apvts.getParameter (paramId);   // the bar only for a continuous knob
                bar01 = (p != nullptr && ! p->isDiscrete() && ! p->isBoolean()) ? p->getValue() : -1.0f;
                return true;
            }
            if (const auto* cb = std::get_if<Combo> (&el))
            {
                if (cb->paramId.isEmpty() || cb->paramId != paramId)
                    continue;
                const auto* box = dynamic_cast<const juce::ComboBox*> (c.widget);
                if (box == nullptr)
                    return false;
                caption = shownCaption;
                text = box->getText();
                bar01 = -1.0f;
                return true;
            }
            if (const auto* t = std::get_if<Toggle> (&el))
            {
                if (t->paramId.isEmpty() || t->paramId != paramId)
                    continue;
                caption = shownCaption;
                text = onOff (paramId);
                bar01 = -1.0f;
                return true;
            }
        }
        return false;
    }

    void ModuleFrame::lockForHost()
    {
        hostLocked = true;
        if (enableBtn != nullptr)
        {
            enableBtn->setEnabled (false);
            enableBtn->setInterceptsMouseClicks (false, false);
        }
        resetBtn.setEnabled (false);
        for (auto& cell : cells)
        {
            if (cell.widget != nullptr) cell.widget->setEnabled (false);
            if (cell.toggle != nullptr) cell.toggle->setEnabled (false);
        }
        dimmed = true;
        repaint();
    }

    void ModuleFrame::buildHeader()
    {
        titleLabel.setText (desc.title, juce::dontSendNotification);
        titleLabel.setJustificationType (juce::Justification::centredLeft);
        titleLabel.setComponentID ("moduleTitle");   // SynthyLookAndFeel gives this its bold font
        addAndMakeVisible (titleLabel);

        // The enabler toggle is shown only when the module HAS an enable source: a real
        // enable param (interactive) or a derived predicate (read-only, shows the computed
        // state, e.g. a Mix-Mode-style osc1&&osc2). A module with NEITHER — a pure passive
        // display like the Scope/Spectrum — shows no toggle (there is nothing to enable).
        // Header geometry stays uniform: resized() reserves the enable slot unconditionally.
        if (desc.enableParam.isNotEmpty())
        {
            enableBtn = std::make_unique<juce::ToggleButton>();
            addAndMakeVisible (*enableBtn);
            buttonAtt.push_back (std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (
                apvts, desc.enableParam, *enableBtn));
        }
        else if (desc.enabledWhen)
        {
            // Derived-only enabler (no user param): read-only display of the computed state.
            enableBtn = std::make_unique<juce::ToggleButton>();
            addAndMakeVisible (*enableBtn);
            enableBtn->setToggleState (moduleEnabled(), juce::dontSendNotification);
            enableBtn->setInterceptsMouseClicks (false, false);
        }

        // Reset ↺ is shown when the module has resettable parameters (a Knob/Combo/Toggle
        // bound to a paramId) OR carries an extra onReset action (e.g. a display's internal
        // time-base). (resized() reserves the slot regardless so header geometry stays uniform.)
        const bool hasResettableParams = std::any_of (desc.body.begin(), desc.body.end(),
            [] (const BodyElement& el)
            {
                if (auto* k = std::get_if<Knob>   (&el)) return k->paramId.isNotEmpty() || k->patternStep >= 0;
                if (auto* c = std::get_if<Combo>  (&el)) return c->paramId.isNotEmpty();
                if (auto* t = std::get_if<Toggle> (&el)) return t->paramId.isNotEmpty();
                return false;
            });
        if (hasResettableParams || desc.onReset)
        {
            resetBtn.setTint (typeColour (desc.type));
            // Shift also forgets where the module's file dialogs last picked (maintainer 2026-12-27):
            // they open in their default folder again. Here, not in doReset - the instrument's RESET
            // runs doReset on every frame and must leave the player's folders alone.
            std::vector<juce::String> chooserKeys = desc.chooserKeys;
            for (const auto& el : desc.body)
                if (auto* fa = std::get_if<FileAction> (&el); fa != nullptr && fa->rememberKey.isNotEmpty())
                    chooserKeys.push_back (fa->rememberKey);
            resetBtn.setTooltip (chooserKeys.empty() ? "Back to the loaded preset - Shift: factory values"
                                                     : "Back to the loaded preset - Shift: factory values, file dialogs back in their default folder");
            resetBtn.onClick = [this, chooserKeys]
            {
                const bool factory = juce::ModifierKeys::currentModifiers.isShiftDown();
                if (factory)
                    for (const auto& key : chooserKeys)
                        PresetIO::forgetChooserFolder (key);
                doReset (factory ? ResetTo::Factory : ResetTo::Preset);
            };
            addAndMakeVisible (resetBtn);
        }

        // Row toggle (15.7): a header latch that flips every altParamId knob between its two
        // meanings (STEP SEQ: PITCH ⇄ GATE — the BeatStep's "the knob row cycles its meaning").
        // It lives beside the reset because it is a VIEW switch, not a parameter: nothing about
        // it lands in presets, and a preset load never flips what the user is looking at.
        if (desc.altRowTitle.isNotEmpty())
        {
            altRowBtn = std::make_unique<juce::TextButton> (desc.altRowTitle);
            altRowBtn->setClickingTogglesState (true);
            altRowBtn->setTooltip ("Flip the step knobs between PITCH and " + desc.altRowTitle);
            altRowBtn->setWantsKeyboardFocus (false);
            // A click must not move the focus either: JUCE then hands it to the frame's first focusable
            // child - an editable value box - and its Slider eats the arrow keys from then on (STEP SEQ's
            // ← / → died after one click on GATE, maintainer 2026-12-14). Same for every header button.
            altRowBtn->setMouseClickGrabsKeyboardFocus (false);
            altRowBtn->onClick = [this] { altRowActive = altRowBtn->getToggleState(); applyAltRow(); };
            addAndMakeVisible (*altRowBtn);
        }

        // Header one-shot actions (15.8): STEP SEQ's LOAD MIDI / SAVE MIDI. Plain buttons — the
        // work lives in the descriptor's callback (the editor opens the chooser and runs the
        // import/export); the frame only puts a clickable, tooltipped word in the title bar.
        for (const auto& act : desc.headerActions)
        {
            auto* b = actionBtns.add (new juce::TextButton (act.title));
            b->setTooltip (act.tooltip);
            b->setWantsKeyboardFocus (false);
            b->setMouseClickGrabsKeyboardFocus (false);
            if (act.onToggle)   // a latch, like the row toggle — the callback gets the state
            {
                b->setClickingTogglesState (true);
                // On has to show (maintainer 2026-12-10: HOLD on / off could not be told apart):
                // the lit colour SPLIT and the layer buttons use.
                b->setColour (juce::TextButton::buttonOnColourId, kLayerBColour);
                b->setColour (juce::TextButton::textColourOnId, juce::Colours::white);
                b->onClick = [b, cb = act.onToggle] { cb (b->getToggleState()); };
                if (act.isOn)
                    b->setToggleState (act.isOn(), juce::dontSendNotification);
            }
            else
                b->onClick = act.onClick;
            addAndMakeVisible (*b);
        }

        // Step pages (16.3): '<' / read-out / '>' plus the FOLLOW latch. Prev/next rather than
        // one button per page (maintainer 2026-09-01: "morgen komme ich auf die Idee, weitere
        // Pages hinzuzufügen") — the header stays this size whatever kMaxSteps grows to. The
        // read-out says shown/total and, with a dot, the page the pattern is playing on.
        // Stepping by hand drops FOLLOW so the display cannot flip away under an editing cursor
        // (the Logic/Cubase catch convention); re-latching jumps to the playing page and resumes.
        if (desc.paging.pageCount > 1)
        {
            auto makeStep = [this] (std::unique_ptr<juce::TextButton>& slot,
                                    const juce::String& glyph, int dir)
            {
                slot = std::make_unique<juce::TextButton> (glyph);
                slot->setTooltip (juce::String (dir < 0 ? "Previous" : "Next")
                                  + " page of steps (stepping by hand pauses FOLLOW)");
                slot->setWantsKeyboardFocus (false);
                slot->setMouseClickGrabsKeyboardFocus (false);
                slot->onClick = [this, dir]
                {
                    const int p = shownPage() + dir;
                    if (desc.paging.setPage && p >= 0 && p < desc.paging.pageCount)
                        desc.paging.setPage (p);
                };
                addAndMakeVisible (*slot);
            };
            makeStep (pagePrevBtn, "<", -1);
            makeStep (pageNextBtn, ">",  1);
            pageLabel = std::make_unique<juce::Label>();
            pageLabel->setJustificationType (juce::Justification::centred);
            pageLabel->setInterceptsMouseClicks (false, false);
            pageLabel->setTooltip ("Shown page / pages; the dot marks the page that is playing");
            addAndMakeVisible (*pageLabel);

            followBtn = std::make_unique<juce::TextButton> ("FOLLOW");
            followBtn->setClickingTogglesState (true);
            followBtn->setToggleState (desc.paging.getFollow ? desc.paging.getFollow() : true,
                                       juce::dontSendNotification);
            followBtn->setTooltip ("Follow the playhead: the shown page flips with the running "
                                   "pattern. Picking a page by hand pauses it; latch again to resume.");
            followBtn->setWantsKeyboardFocus (false);
            followBtn->setMouseClickGrabsKeyboardFocus (false);
            followBtn->onClick = [this]
            {
                if (desc.paging.setFollow) desc.paging.setFollow (followBtn->getToggleState());
            };
            addAndMakeVisible (*followBtn);
        }

        // Live position read-out ("Laufindex", 2026-09-02): a small header label the timer feeds
        // from desc.headerReadout — "137/384" while the figure runs, blank when it is silent.
        if (desc.headerReadout)
        {
            readoutLabel = std::make_unique<juce::Label>();
            readoutLabel->setJustificationType (juce::Justification::centred);
            readoutLabel->setInterceptsMouseClicks (false, false);
            readoutLabel->setTooltip (desc.headerReadoutTooltip);
            readoutLabel->setMinimumHorizontalScale (0.8f);   // squeeze a long set name before clipping it
            addAndMakeVisible (*readoutLabel);
        }

        // Display fold latch (16.2): toggles the module between its full size (Display cells
        // visible) and collapsedSize. Toggle ON = shown, so the lit button reads as "the curve
        // is up". The rack is told through onFootprintChanged and re-packs live.
        if (desc.collapseTitle.isNotEmpty())
        {
            collapsedState = desc.startCollapsed;
            collapseBtn = std::make_unique<juce::TextButton> (desc.collapseTitle);
            collapseBtn->setClickingTogglesState (true);
            collapseBtn->setToggleState (! collapsedState, juce::dontSendNotification);
            collapseBtn->setTooltip ("Show or fold the " + desc.collapseTitle.toLowerCase()
                                     + " display; the rack re-packs around it");
            collapseBtn->setWantsKeyboardFocus (false);
            collapseBtn->setMouseClickGrabsKeyboardFocus (false);
            collapseBtn->onClick = [this]
            {
                collapsedState = ! collapseBtn->getToggleState();
                applyCollapsed();
                if (onFootprintChanged) onFootprintChanged();
            };
            addAndMakeVisible (*collapseBtn);
        }

        // Online-help info icon (Story 6.1): shown only when a help text exists for this
        // module's help slug (helpId(), which may alias several instances to one text).
        // Clicking it asks the editor (via onHelp) to show the shared HelpPanel; onHelp carries
        // the module id so the panel title stays instance-specific ("LFO 3", not "LFO 1").
        if (HelpTextStore::instance().has (helpId()))
        {
            infoBtn = std::make_unique<IconButton> (IconButton::Kind::Info);
            infoBtn->setTint (typeColour (desc.type));
            infoBtn->setTooltip ("What does this module do?");
            infoBtn->onClick = [this] { if (onHelp) onHelp (desc.id); };
            addAndMakeVisible (*infoBtn);
        }
    }

    void ModuleFrame::buildBody()
    {
        // Seed only — resized() sets the real diameter per cell (one standard, capped by the cell).
        const int knobD = KnobSize::Standard;

        // Step pages (16.3): the body is built FOR the shown page — a paged knob cell binds the
        // shown page's params instead of page A's. desc.body itself always keeps the page-A ids
        // (the editor's injected lambdas translate themselves through the shared page state).
        builtPage = shownPage();
        hasPagedCells = false;
        builtLane = desc.laneKnobs.lane ? juce::jlimit (1, juce::jmax (1, desc.laneKnobs.count), desc.laneKnobs.lane()) : -1;

        for (auto& el : desc.body)
        {
            if (auto* k0 = std::get_if<Knob> (&el))
            {
                // Page translation (16.3): a shallow copy with the four bound ids shifted by
                // builtPage * stepsPerPage. Everything below reads through `k`, so page A and
                // page D are built by literally the same code.
                Knob pagedCopy;
                const Knob* k = k0;
                // A pattern cell (AD-14) pages by INDEX: no id arithmetic, only its caption moves.
                const bool patternCell = (k0->patternStep >= 0 && desc.stepPattern != nullptr);
                if (idIsPaged (k0->paramId) || (patternCell && desc.paging.pageCount > 1))
                {
                    hasPagedCells = true;
                    pagedCopy = *k0;
                    if (pagedCopy.paramId.isNotEmpty())       pagedCopy.paramId       = pagedId (pagedCopy.paramId);
                    if (pagedCopy.toggleParamId.isNotEmpty()) pagedCopy.toggleParamId = pagedId (pagedCopy.toggleParamId);
                    if (pagedCopy.accentParamId.isNotEmpty()) pagedCopy.accentParamId = pagedId (pagedCopy.accentParamId);
                    if (pagedCopy.altParamId.isNotEmpty())    pagedCopy.altParamId    = pagedId (pagedCopy.altParamId);
                    // The CAPTION counts along too: a step knob's label is its number, so page C
                    // must read 97..144, exactly as PERC's self-drawn number strip does.
                    if (pagedCopy.label.isNotEmpty() && pagedCopy.label.containsOnly ("0123456789"))
                        pagedCopy.label = juce::String (pagedCopy.label.getIntValue()
                                                        + builtPage * desc.paging.stepsPerPage);
                    k = &pagedCopy;
                }
                // Selected-lane knob (16.4): bind the selected lane's parameter, not the lane-1 id
                // the body carries. syncLaneKnobs rebinds it when the lane moves.
                Knob laneCopy;
                const juce::String lanePrefix = patternCell ? juce::String() : laneKnobPrefix (desc, k->paramId);
                if (lanePrefix.isNotEmpty())
                {
                    laneCopy = *k;
                    laneCopy.paramId = laneKnobId (desc, k->paramId);
                    k = &laneCopy;
                }
                // The ABSOLUTE step this cell edits (pattern cells only; -1 otherwise).
                const int absStep = patternCell ? k0->patternStep + builtPage * juce::jmax (0, desc.paging.stepsPerPage) : -1;
                StepPattern* const fig = patternCell ? desc.stepPattern : nullptr;
                SynthySlider* gateSlider = nullptr;   // the pattern cell's alt-row slider, if built
                juce::Button* cornerSw   = nullptr;   // ...and its corner switch

                auto* s = static_cast<SynthySlider*> (ownedWidgets.add (new SynthySlider()));
                s->setKnobDiameter (knobD);
                if (k->coarseStep > 0) s->setCoarseStep (k->coarseStep);   // LEN: 8s bare, 1s shifted
                if (k->alwaysFine) s->setAlwaysFine (true);                  // SPLIT: always fine (21.6)
                // Anatomy: NAME caption ABOVE the knob, numeric VALUE box BELOW it (like the
                // legacy/C# UI) — the value read-out is existing behaviour and must survive the
                // migration (FR13). The box is editable in place (double-click) and shows the
                // parameter's unit suffix when it declares one.
                s->setTextBoxStyle (juce::Slider::TextBoxBelow, false, 60, 14);
                if (auto* rp = apvts.getParameter (k->paramId))
                    if (const auto unit = rp->getLabel(); unit.isNotEmpty())
                        s->setTextValueSuffix (" " + unit);
                addAndMakeVisible (*s);

                // A knob with a FULLY-set display-transform pair is DECOUPLED from its
                // param (AD-4): it shows a derived value (base × ratio) and writes the
                // base back on edit. A missing OR half-set pair => normal bound knob.
                const bool hasXform = (k->toDisplay != nullptr && k->fromDisplay != nullptr);
                if (hasXform)
                {
                    // Mirror the param's range/skew so the decoupled knob feels identical.
                    if (auto* rp = apvts.getParameter (k->paramId))
                        s->setNormalisableRange (toDoubleRange (rp->getNormalisableRange()));

                    const auto id       = k->paramId;
                    const auto fromDisp = k->fromDisplay;
                    s->onValueChange = [this, s, id, fromDisp]
                    {
                        if (auto* p = apvts.getParameter (id))
                        {
                            // ratio<=0 (no note) or disabled module => identity, no bad write-back.
                            const double er   = (moduleEnabled() && liveRatio > 0.0) ? liveRatio : 1.0;
                            const double base = fromDisp (s->getValue(), er);
                            p->setValueNotifyingHost (p->convertTo0to1 ((float) base));
                        }
                    };
                    // Initialise the display from the current base (before the first live tick).
                    if (auto* raw = apvts.getRawParameterValue (id))
                        s->setValue ((double) raw->load(), juce::dontSendNotification);
                    xformKnobs.push_back ({ s, id, k->toDisplay, k->fromDisplay });
                    // Story 7.6: double-click = the loaded preset's value here too (OSC FREQ was the
                    // one knob without it). The baseline is a BASE value; the slider shows base ×
                    // the played ratio, so hand it over in display units — onValueChange above turns
                    // it back with the same ratio, and the stored base is exactly the preset's.
                    s->setDoubleClickReturnValue (false, 0.0);
                    s->presetBaseline = [this, id, toDisp = k->toDisplay]() -> double
                    {
                        if (PresetIO::hooks (apvts).presetBaseline01)
                            if (const float v01 = PresetIO::hooks (apvts).presetBaseline01 (id); v01 >= 0.0f)
                                if (auto* p = apvts.getParameter (id))
                                {
                                    const double er = (moduleEnabled() && liveRatio > 0.0) ? liveRatio : 1.0;
                                    return toDisp ((double) p->convertFrom0to1 (v01), er);
                                }
                        return std::numeric_limits<double>::quiet_NaN();
                    };
                }
                else if (patternCell)
                {
                    // Pattern cell (AD-14): the knob IS the step's pitch. Writes go to the store
                    // from onValueChange (a real gesture or a typed value); the store → knob
                    // direction is syncPatternCells, driven by the timer on a revision change.
                    s->setRange ((double) StepPattern::kPitchMin, (double) StepPattern::kPitchMax, 1.0);
                    s->setValue ((double) fig->pitch (absStep), juce::dontSendNotification);
                    s->onValueChange = [s, fig, absStep] { fig->setPitch (absStep, juce::roundToInt (s->getValue())); };
                    s->setDoubleClickReturnValue (false, 0.0);   // same rack-wide rule as below
                    // Double-click = the figure as loaded (the store keeps that baseline).
                    s->presetBaseline = [fig, absStep]() -> double { return (double) fig->baselinePitch (absStep); };
                }
                else
                {
                    sliderAtt.push_back (std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
                        apvts, k->paramId, *s));
                    if (lanePrefix.isNotEmpty())
                        laneKnobs.push_back ({ s, sliderAtt.size() - 1, lanePrefix, k->textFromValue, k->valueFromText });
                    // JUCE's SliderAttachment silently arms "double-click = parameter default".
                    // With click-to-audition that is a trap — two quick clicks on a STEP SEQ knob
                    // wiped its pitch back to 0 (maintainer 2026-08-26: nobody needs this). Off,
                    // rack-wide: a reset gesture that can fire by accident is not a reset gesture.
                    s->setDoubleClickReturnValue (false, 0.0);
                    // Instead, double-click restores the LOADED preset's value (same day's wish):
                    // while a knob is untouched that IS its current value — a no-op — and after
                    // twisting it while comparing, it is the one-gesture way back. Not wired for
                    // the decoupled display-transform knobs above: their shown value rides the
                    // live ratio, so "the preset's value" is not what their slider displays.
                    s->presetBaseline = [&a = apvts, id = k->paramId]() -> double
                    {
                        if (PresetIO::hooks(a).presetBaseline01)
                            if (const float v01 = PresetIO::hooks(a).presetBaseline01 (id); v01 >= 0.0f)
                                if (auto* p = a.getParameter (id))
                                    return (double) p->convertFrom0to1 (v01);
                        return std::numeric_limits<double>::quiet_NaN();
                    };
                }

                // Named read-out (PERC NOTE: "Kick" instead of "36"). valueFromText has to be given
                // too, or typing into the box would parse the name back as a number and land on 0.
                if (k->textFromValue)
                {
                    s->textFromValueFunction = k->textFromValue;
                    s->valueFromTextFunction = k->valueFromText ? k->valueFromText
                                             : [] (const juce::String& t) { return t.getDoubleValue(); };
                    s->updateText();
                    // The value box can be narrower than the name (PERC NOTE: "HH Closed · 42"):
                    // hovering the knob shows the full read-out as a tooltip, kept in sync below
                    // and in refreshNamedReadouts. tooltipFromValue may say MORE than the box
                    // (STEP SEQ: box "E1", hover "E1 · 40"); default is the box text. Chained like
                    // the audition hook — a transform knob has already claimed onValueChange.
                    s->tooltipFromValue = k->tooltipFromValue ? k->tooltipFromValue : k->textFromValue;
                    s->refreshTooltip();
                    s->onValueChange = [s, prev = std::move (s->onValueChange)]
                    {
                        if (prev) prev();
                        s->refreshTooltip();
                    };
                }

                if (k->modTarget != ModTarget::Off)
                    ringKnobs.push_back ({ s, k->modTarget });

                cells.push_back ({ s, makeCaption (ownedCaptions, k->label), juce::jmax (1, k->slots) });
                if (auto* cap = cells.back().caption) addAndMakeVisible (*cap);

                // Pattern-length marker (16.2): remember the step-knob cells in figure order —
                // bodyOrder lists them musically, so index LEN-1 IS the figure's last step.
                if (desc.lenMarkerLengthParam.isNotEmpty()
                    && (patternCell || (desc.lenMarkerStepPrefix.isNotEmpty() && k->paramId.startsWith (desc.lenMarkerStepPrefix))))
                    markerCells.push_back ((int) cells.size() - 1);

                // Mode-dependent knob (e.g. STEREO WIDTH/TIME outside Pseudo-Stereo): the timer
                // disables + dims this one knob while the module stays live. Applied there, not
                // here, so the initial state is set by the first poll.
                if (k->activeWhen)
                    condKnobs.push_back ({ s, cells.back().caption, k->activeWhen });

                // Highlight predicate (Story 15.4): the ring is drawn over the children, so the cell
                // keeps its widget and only gains a mark.
                // The cell index, not the toggle pointer: the step's on/off switch is created a few
                // lines further down, so it does not exist yet — and the playhead dot is anchored
                // to it at paint time.
                if (k->highlightWhen)
                    markedKnobs.push_back ({ s, cells.back().caption, k->highlightWhen, true, cells.size() - 1 });
                if (k->playingWhen)
                    markedKnobs.push_back ({ s, cells.back().caption, k->playingWhen, false, cells.size() - 1 });

                // Per-knob ON/OFF switch (STEP SEQ steps): a checkbox in this cell's top-right,
                // dimming the knob when off via the same condKnobs path as activeWhen. The
                // predicate is built HERE from the parameter, so no editor injection is needed.
                // dimOnly: a rest keeps its pitch (the SPACE rule), so the knob stays draggable
                // while off — dial in (and audition) a rest's note without re-enabling it first.
                if (k->toggleParamId.isNotEmpty() || patternCell)
                {
                    juce::Button* tb;
                    if (patternCell)
                    {
                        // The pattern cell's switch reads and writes the store (AD-14).
                        tb = static_cast<juce::Button*> (ownedWidgets.add (new PatternStepSwitch (*fig, absStep)));
                    }
                    else if (k->accentParamId.isNotEmpty())
                    {
                        // Three-state switch (15.2): off → on → accented, one gesture per click.
                        tb = static_cast<juce::Button*> (ownedWidgets.add (
                                 new StepSwitch (apvts, k->toggleParamId, k->accentParamId)));
                    }
                    else
                    {
                        auto* plain = static_cast<juce::ToggleButton*> (ownedWidgets.add (new juce::ToggleButton()));
                        buttonAtt.push_back (std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (
                            apvts, k->toggleParamId, *plain));
                        tb = plain;
                    }
                    tb->setWantsKeyboardFocus (false);   // never steal focus from the on-screen keyboard
                    addAndMakeVisible (*tb);
                    cells.back().toggle = tb;
                    cornerSw = tb;
                    if (patternCell)
                        condKnobs.push_back ({ s, cells.back().caption,
                                               [fig, absStep] { return fig->on (absStep); }, true });
                    else if (auto* v = apvts.getRawParameterValue (k->toggleParamId))
                        condKnobs.push_back ({ s, cells.back().caption,
                                               [v] { return v->load() > 0.5f; }, true });

                    // Bringing a rest back sounds the step once (15.3), so you hear what you just
                    // restored. The switch has no value of its own — it shares the knob's cell and
                    // previews the knob's pitch. Nothing here releases the note: there is no
                    // gesture to end, so the editor's safety cutoff closes it.
                    // Guarded like the knob below: the ButtonAttachment replays a loaded preset
                    // through setToggleState(sendNotificationSync), so onClick also fires for every
                    // step the preset switches on — and previewing arms the write cursor (15.4).
                    // Only a click with the mouse actually on the switch is a gesture. (The
                    // three-state StepSwitch only ever changes state from a real click, but the
                    // mouse guard stays — one rule for both kinds.) The ON test reads the PARAM,
                    // not getToggleState — the StepSwitch never sets its Button toggle state.
                    if (k->audition)
                    {
                        auto* onRaw = patternCell ? nullptr : apvts.getRawParameterValue (k->toggleParamId);
                        tb->onClick = [tb, s, onRaw, fig, absStep, aud = k->audition]
                        {
                            const bool on = fig != nullptr ? fig->on (absStep)
                                                           : (onRaw != nullptr && onRaw->load() > 0.5f);
                            if (on && (tb->isMouseButtonDown (true) || tb->isMouseOver (true)))
                                aud ((int) s->getValue(), true);
                        };
                    }
                }

                // Preview while editing (Story 15.3): re-trigger on every step of the knob so a
                // drag scrubs the scale, and release when the drag ends. Chained ONTO whatever
                // onValueChange already does — for a transform knob that is the write-back.
                if (k->audition)
                {
                    // A CLICK sounds the step too, without changing it — the quickest way to ask
                    // "what is on this step?". That is why the note is not released unconditionally
                    // at the end of the gesture: a click and its release are milliseconds apart, so
                    // a plain click has to ring on and be closed by the editor's timeout, while a
                    // drag ends when the button does. The flag tells the two apart.
                    auto moved = std::make_shared<bool> (false);
                    s->onValueChange = [s, moved, aud = k->audition, prev = std::move (s->onValueChange)]
                    {
                        if (prev) prev();
                        // Only a real gesture may sound. onValueChange also fires when a preset or
                        // host automation moves the knob, and loading a preset must stay silent.
                        // Dragging keeps the button captured even off the cell, while the wheel
                        // never presses one — so either is enough to call it a gesture.
                        if (s->isMouseButtonDown (true) || s->isMouseOver (true))
                        {
                            *moved = true;
                            aud ((int) s->getValue(), true);
                        }
                    };
                    s->onDragStart = [s, moved, aud = k->audition]
                    {
                        *moved = false;
                        aud ((int) s->getValue(), true);
                    };
                    s->onDragEnd = [moved, aud = k->audition] { if (*moved) aud (0, false); };
                }

                // Row toggle (15.7): a SECOND slider on this same cell, editing the alternate
                // param; the header latch flips which of the two is visible. Built like the main
                // knob — attachment, no double-click default, preset-baseline double-click, dims
                // with the step — but its read-out comes from altTextFromValue ("36%" / "TIE" /
                // "SLIDE") and its audition replays the STEP'S PITCH (the main slider holds the
                // semitones), so a gate edit is heard on the note it phrases.
                const bool altPattern = patternCell && desc.altRowTitle.isNotEmpty();   // the cell's GATE (AD-14)
                if (altPattern || (k->altParamId.isNotEmpty() && apvts.getParameter (k->altParamId) != nullptr))
                {
                    auto* g = static_cast<SynthySlider*> (ownedWidgets.add (new SynthySlider()));
                    g->setKnobDiameter (knobD);
                    g->setTextBoxStyle (juce::Slider::TextBoxBelow, false, 60, 14);
                    if (altPattern)
                    {
                        g->setRange ((double) StepPattern::kGateMin, (double) kGateKnobMax, 1.0);   // TIE / SLIDE as bands
                        g->setValue (gateValueToKnob (fig->gate (absStep)), juce::dontSendNotification);
                        g->onValueChange = [g, fig, absStep] { fig->setGate (absStep, gateKnobToValue (g->getValue())); };
                        g->setDoubleClickReturnValue (false, 0.0);
                        // NO double-click-to-baseline on the gate row (maintainer 2026-10-10): with the
                        // gate PREVIEW, clicking a knob to hear the length is the row's main gesture, and
                        // two such clicks counted as a double-click reset the gate to the loaded value
                        // ("springt irgendwann auf 100 %"). presetBaseline stays unset ⇒ nothing fires.
                        gateSlider = g;
                    }
                    else
                    {
                        sliderAtt.push_back (std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
                            apvts, k->altParamId, *g));
                        g->setDoubleClickReturnValue (false, 0.0);
                        g->presetBaseline = [&a = apvts, id = k->altParamId]() -> double
                        {
                            if (PresetIO::hooks(a).presetBaseline01)
                                if (const float v01 = PresetIO::hooks(a).presetBaseline01 (id); v01 >= 0.0f)
                                    if (auto* p = a.getParameter (id))
                                        return (double) p->convertFrom0to1 (v01);
                            return std::numeric_limits<double>::quiet_NaN();
                        };
                    }
                    if (k->altTextFromValue)
                    {
                        // The editor's read-out and parser speak STORE values (5..102); a pattern
                        // cell's knob travels 5..110 (TIE / SLIDE bands), so translate at the edge.
                        std::function<juce::String (double)> text = k->altTextFromValue;
                        std::function<double (const juce::String&)> parse = k->altValueFromText
                            ? k->altValueFromText
                            : [] (const juce::String& t) { return t.getDoubleValue(); };
                        if (altPattern)
                        {
                            text  = [f = k->altTextFromValue] (double v) { return f ((double) gateKnobToValue (v)); };
                            parse = [f = parse] (const juce::String& t) { return gateValueToKnob (juce::roundToInt (f (t))); };
                        }
                        g->textFromValueFunction = text;
                        g->valueFromTextFunction = parse;
                        g->updateText();
                        g->tooltipFromValue = text;
                        g->refreshTooltip();
                    }
                    if (k->altAudition)
                    {
                        // The GATE preview sounds ONCE, on release, with the final value: a length
                        // is judged by hearing it end, so re-sounding it on every tick of a drag
                        // only machine-gunned the note (maintainer 2026-10-10: "beim Drehen des
                        // Wertes nicht staendig Toene"). A plain click (press + release) plays it
                        // too. Nothing to release afterwards — the gate decides when it stops.
                        g->onDragEnd = [g, s, aud = k->altAudition]
                        {
                            aud (gateKnobToValue (g->getValue()), (int) s->getValue(), true);
                        };
                    }
                    else if (k->audition)
                    {
                        auto movedG = std::make_shared<bool> (false);
                        g->onValueChange = [g, s, movedG, aud = k->audition,
                                            prev = std::move (g->onValueChange)]
                        {
                            if (prev) prev();
                            if (g->isMouseButtonDown (true) || g->isMouseOver (true))
                            {
                                *movedG = true;
                                aud ((int) s->getValue(), true);
                            }
                        };
                        g->onDragStart = [s, movedG, aud = k->audition]
                        {
                            *movedG = false;
                            aud ((int) s->getValue(), true);
                        };
                        g->onDragEnd = [movedG, aud = k->audition] { if (*movedG) aud (0, false); };
                    }
                    if (patternCell)
                        condKnobs.push_back ({ g, nullptr, [fig, absStep] { return fig->on (absStep); }, true });
                    else if (k->toggleParamId.isNotEmpty())
                        if (auto* v = apvts.getRawParameterValue (k->toggleParamId))
                            condKnobs.push_back ({ g, nullptr, [v] { return v->load() > 0.5f; }, true });
                    addChildComponent (*g);   // hidden until the row toggle flips (applyAltRow)
                    if (auto* tb = cells.back().toggle)
                        tb->toFront (false);   // the corner switch overlaps the cell — keep it clickable above g
                    altKnobs.push_back ({ s, g });
                }

                // Pattern cell (AD-14): remember the widgets so the timer can resync them from the
                // store (preset load, MIDI import, keyboard recording, reset).
                if (patternCell)
                    patternCells.push_back ({ s, gateSlider, cornerSw, absStep });
            }
            else if (auto* c = std::get_if<Combo> (&el))
            {
                auto* box = static_cast<juce::ComboBox*> (ownedWidgets.add (new SearchCombo()));   // 7.10: from 13 items up its list is searched by typing
                const auto groupsNow = [c] { return c->itemGroups ? c->itemGroups() : juce::StringArray(); };   // 12.12: headings
                if (auto* statik = std::get_if<juce::StringArray> (&c->items))
                    fillBoxItems (*box, *statik, groupsNow());
                else if (auto* provider = std::get_if<std::function<juce::StringArray()>> (&c->items))
                {
                    if (*provider) fillBoxItems (*box, (*provider)(), groupsNow());
                    dynCombos.push_back ({ c->paramId, box, *provider, c->providerVersion });   // re-pollable via refreshCombo
                    dynCombos.back().groups = c->itemGroups;
                }
                addAndMakeVisible (*box);
                if (c->itemValues)
                    comboValues.push_back ({ c->paramId, c->itemValues });
                if (c->indexIsValue)
                {
                    // Item INDEX == param value. Bypass ComboBoxParameterAttachment (its value is
                    // index/(numItems-1), which mismaps a variable item count against a fixed range —
                    // MOD MATRIX PARAM). Sync combo→param by index; param→combo via refreshCombo.
                    if (auto* raw = apvts.getRawParameterValue (c->paramId))
                        box->setSelectedItemIndex (comboPositionFor (c->paramId, (int) raw->load()),
                                                   juce::dontSendNotification);
                    juce::ComboBox* boxPtr = box;
                    const juce::String pid = c->paramId;
                    const auto userHook = c->onUserSelect;   // user-gesture-only (see descriptor)
                    box->onChange = [this, boxPtr, pid, userHook]
                    {
                        const int pos = juce::jmax (0, boxPtr->getSelectedItemIndex());
                        // With a value list the position is only where the item sits; the VALUE is
                        // what the parameter has always meant.
                        const auto vals = valuesFor (pid);
                        const int value = juce::isPositiveAndBelow (pos, vals.size()) ? vals[pos] : pos;
                        if (auto* pp = apvts.getParameter (pid))
                        {
                            pp->beginChangeGesture();   // as every other writer does; the attachment had it (7.11)
                            pp->setValueNotifyingHost (pp->convertTo0to1 ((float) value));
                            pp->endChangeGesture();
                        }
                        if (userHook)
                            userHook (value);
                    };
                    indexValueCombos.push_back ({ c->paramId, box });   // timer resyncs it from the param
                    if (c->missingText)
                        missingCombos.push_back ({ box, c->missingText, false });
                }
                else
                    comboAtt.push_back (std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (
                        apvts, c->paramId, *box));
                // A combo needs more width than a knob to show its item text — two slots by
                // default; descriptors may widen (SAMPLER SET shows user-named sets in full).
                cells.push_back ({ box, makeCaption (ownedCaptions, c->label), juce::jmax (1, c->slots) });
                if (auto* cap = cells.back().caption) addAndMakeVisible (*cap);

                // Mode-dependent combo (MOD MATRIX QUANT outside FREQ routings): same polling
                // path as the mode-dependent knobs — disabled + dimmed, layout untouched.
                if (c->activeWhen)
                    condKnobs.push_back ({ box, cells.back().caption, c->activeWhen });
            }
            else if (auto* t = std::get_if<Toggle> (&el))
            {
                // Body toggle renders like every other captioned element: NAME above, checkbox
                // below (review feedback 2026-08-04 — button-side text was unreadable squeezed
                // between knobs). The button itself carries no text.
                auto* btn = static_cast<juce::ToggleButton*> (ownedWidgets.add (new juce::ToggleButton()));
                addAndMakeVisible (*btn);
                buttonAtt.push_back (std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (
                    apvts, t->paramId, *btn));
                cells.push_back ({ btn, makeCaption (ownedCaptions, t->label), 1 });
                if (auto* cap = cells.back().caption) addAndMakeVisible (*cap);
            }
            else if (auto* act = std::get_if<Action> (&el))
            {
                auto* btn = static_cast<juce::TextButton*> (ownedWidgets.add (new juce::TextButton (act->label)));
                auto onClick   = act->onClick;
                auto refreshes = act->refreshes;
                btn->onClick = [this, onClick, refreshes]
                {
                    if (onClick) onClick();
                    for (const auto& id : refreshes) refreshCombo (id);   // declarative combo refresh
                };
                actionButtons.push_back (btn);   // so a shortcut (e.g. spacebar) can trigger it
                addAndMakeVisible (*btn);
                cells.push_back ({ btn, nullptr, 1 });
            }
            else if (auto* fa = std::get_if<FileAction> (&el))
            {
                auto* btn = static_cast<juce::TextButton*> (ownedWidgets.add (new juce::TextButton (fa->label)));
                if (fa->rememberKey.isNotEmpty())
                    btn->setTooltip ("Opens where it last picked - Shift: in the default folder");
                auto cb        = fa->onChoose;
                auto refreshes = fa->refreshes;
                auto startDir  = fa->startFolder;
                auto wildcard  = fa->wildcard;
                auto pickDir   = fa->pickDirectory;
                auto memKey    = fa->rememberKey;
                btn->onClick = [this, cb, refreshes, startDir, wildcard, pickDir, memKey]
                {
                    if (fileChooserActive)   // a dialog is already open — ignore re-entrant clicks
                        return;              // (prevents destroying the in-flight chooser mid-callback)
                    fileChooserActive = true;
                    // Reopen where this chooser last picked; `startDir` is the first-run default and
                    // the way back to it is Shift + click.
                    juce::Component::SafePointer<ModuleFrame> self (this);
                    fileChooser.ask ({ memKey, pickDir ? "Select a folder" : "Select a file",
                                       PresetIO::chooserWantsDefault() ? startDir : PresetIO::lastChooserFolder (memKey, startDir),
                                       wildcard,
                                       juce::FileBrowserComponent::openMode
                                           | (pickDir ? juce::FileBrowserComponent::canSelectDirectories
                                                      : juce::FileBrowserComponent::canSelectFiles) },
                        [self, cb, refreshes, pickDir, memKey] (juce::File f)
                        {
                            if (self == nullptr) return;   // frame destroyed while the dialog was open
                            if (cb && (pickDir ? f.isDirectory() : f.existsAsFile()))
                            {
                                // Remember the PARENT in both cases: for a file that is its folder,
                                // for a picked set folder it is the place the sibling sets live.
                                PresetIO::rememberChooserFolder (memKey, f.getParentDirectory());
                                cb (f);
                                for (const auto& id : refreshes) self->refreshCombo (id);   // re-list bank combo
                            }
                            self->fileChooserActive = false;   // dialog closed — allow the next open
                        });
                };
                addAndMakeVisible (*btn);
                jassert (fa->slots >= 1 && fa->slots <= 2);   // one cell, or two for a word one cell squeezes
                cells.push_back ({ btn, nullptr, juce::jlimit (1, 2, fa->slots) });
            }
            else if (auto* cap = std::get_if<Caption> (&el))
            {
                auto* l = makeCaption (ownedCaptions, cap->text);
                addAndMakeVisible (*l);
                cells.push_back ({ l, nullptr, 1 });
            }
            else if (auto* disp = std::get_if<Display> (&el))
            {
                if (disp->component != nullptr)   // null-safe (1.1 review carry-over)
                {
                    addAndMakeVisible (*disp->component);
                    cells.push_back ({ disp->component, nullptr, juce::jmax (1, disp->slots),
                                       nullptr, /*display*/ true });
                }
            }
        }

        // Apply the fold's starting state (16.2) once the cells exist.
        if (desc.collapseTitle.isNotEmpty())
            applyCollapsed();
    }

    // Display fold (16.2): hide/show every Display cell and re-flow the body. resized() is
    // called explicitly because the rack may hand this frame the SAME bounds (today the
    // neighbouring modules keep the row tall), and JUCE skips resized() when nothing moved.
    void ModuleFrame::applyCollapsed()
    {
        for (auto& cell : cells)
            if (cell.display && cell.widget != nullptr)
                cell.widget->setVisible (! collapsedState);
        resized();
        repaint();
    }

    // --- Step pages (16.3) --------------------------------------------------------------------

    bool ModuleFrame::idIsPaged (const juce::String& id) const
    {
        if (desc.paging.pageCount <= 1 || desc.paging.stepsPerPage <= 0)
            return false;
        for (const auto& pre : desc.paging.pagedPrefixes)
            if (id.length() > pre.length() && id.startsWith (pre)
                && id.substring (pre.length()).containsOnly ("0123456789"))
                return true;
        return false;
    }

    juce::String ModuleFrame::pagedId (const juce::String& id) const
    {
        if (builtPage <= 0)
            return id;
        int i = id.length();
        while (i > 0 && juce::CharacterFunctions::isDigit (id[i - 1])) --i;
        const int n = id.substring (i).getIntValue();
        return id.substring (0, i) + juce::String (n + builtPage * desc.paging.stepsPerPage);
    }

    void ModuleFrame::rebuildPagedBody()
    {
        // Tear down ONLY what buildBody created — header widgets and their attachments stay.
        // Attachments go FIRST (their destructors talk to the widgets they watch), widgets after.
        sliderAtt.clear();
        comboAtt.clear();
        buttonAtt.erase (buttonAtt.begin() + (long) headerButtonAtts, buttonAtt.end());
        cells.clear();               // Display components are editor-owned: buildBody re-adds them
        markedKnobs.clear();
        ringKnobs.clear();
        xformKnobs.clear();
        condKnobs.clear();
        altKnobs.clear();
        patternCells.clear();
        laneKnobs.clear();
        dynCombos.clear();
        indexValueCombos.clear();
        missingCombos.clear();
        comboValues.clear();
        actionButtons.clear();
        markerCells.clear();
        ownedWidgets.clear();        // deletes the body widgets (Components detach themselves)
        ownedCaptions.clear();

        buildBody();

        // Mirror the constructor's after-build passes for the fresh widgets.
        for (auto* w : ownedWidgets)
            if (w != nullptr) { w->setWantsKeyboardFocus (false); w->setMouseClickGrabsKeyboardFocus (false); }
        applyAltRow();       // a page flip keeps the GATE view if it was up
        updateCondKnobs();
        resized();
        repaint();
    }

    void ModuleFrame::updatePageButtons()
    {
        const int  shown   = shownPage();
        const int  playing = desc.paging.playingPage ? desc.paging.playingPage() : -1;
        const bool follow  = desc.paging.getFollow ? desc.paging.getFollow() : false;

        // Read-out: "2/4", with the playing page marked by a dot — "•2/4" when the pattern plays
        // the shown page, "2/4 •1" when it plays elsewhere. Text, not colour, so it stays
        // readable for red-green colour vision.
        if (pageLabel != nullptr)
        {
            const auto dot = juce::String::fromUTF8 ("\xe2\x80\xa2");
            auto text = juce::String (shown + 1) + "/" + juce::String (desc.paging.pageCount);
            if (playing == shown)                 text = dot + text;
            else if (playing >= 0)                text = text + " " + dot + juce::String (playing + 1);
            if (text != lastPageText)
            {
                lastPageText = text;
                pageLabel->setText (text, juce::dontSendNotification);
            }
        }
        if (pagePrevBtn != nullptr) pagePrevBtn->setEnabled (shown > 0);
        if (pageNextBtn != nullptr) pageNextBtn->setEnabled (shown < desc.paging.pageCount - 1);
        const char fs = follow ? (char) 1 : (char) 0;
        if (fs != lastFollowState)
        {
            lastFollowState = fs;
            if (followBtn != nullptr)
                followBtn->setToggleState (follow, juce::dontSendNotification);
        }
    }

    void ModuleFrame::showFactoryReset (bool factory)
    {
        if (resetBtn.isAlternate() != factory)
            resetBtn.setAlternate (factory);
    }

    void ModuleFrame::doReset (ResetTo to)
    {
        // Reset ALL of the module's parameters, EXCEPT the enable flag. The body is the single
        // source of truth for which params the module owns (every Knob/Combo/Toggle carries its
        // paramId), so we derive the reset set from it — this can never drift out of sync with
        // the module's controls the way a hand-maintained list would.
        // Story 7.6 (maintainer 2026-11-16: "Preset MatrixDemo laden, OSC 2 zurücksetzen — andere
        // Werte als das Preset"): a plain ↺ goes back to the LOADED preset — the same baseline the
        // knob double-click uses — and only Shift / the header RESET goes to the factory values.
        const bool toPreset = (to == ResetTo::Preset);
        auto resetId = [this, toPreset] (const juce::String& id)
        {
            if (id.isEmpty() || id == desc.enableParam)
                return;
            if (auto* p = apvts.getParameter (id))
            {
                float v01 = p->getDefaultValue();
                if (PresetIO::hooks (apvts).factoryValue01)   // Init differs from the default (21.6)
                    if (const float f = PresetIO::hooks (apvts).factoryValue01 (id); f >= 0.0f)
                        v01 = f;
                if (toPreset && PresetIO::hooks (apvts).presetBaseline01)
                    if (const float b = PresetIO::hooks (apvts).presetBaseline01 (id); b >= 0.0f)
                        v01 = b;   // no clean snapshot (modified LiveState at startup) ⇒ factory
                p->setValueNotifyingHost (v01);
                // A+B linked editing (21.6 review): A's reset is mirrored to B as a DELTA, which
                // leaves B at neither its preset nor its factory value — put B on its OWN baseline.
                if (! desc.layerB && Modules::isLayeredParamId (id) && ! Modules::isLayeredEnableParamId (id))   // the switch stays per layer (2026-11-23)
                    if (auto* f = apvts.getRawParameterValue (Parameters::ID::layerFocus); f != nullptr && juce::roundToInt (f->load()) == 2)
                    {
                        const juce::String bid = juce::String (Modules::kLayerBPrefix) + id;
                        if (auto* pb = apvts.getParameter (bid))
                        {
                            float b01 = pb->getDefaultValue();
                            if (PresetIO::hooks (apvts).factoryValue01)
                                if (const float fv = PresetIO::hooks (apvts).factoryValue01 (bid); fv >= 0.0f) b01 = fv;
                            if (toPreset && PresetIO::hooks (apvts).presetBaseline01)
                                if (const float bb = PresetIO::hooks (apvts).presetBaseline01 (bid); bb >= 0.0f) b01 = bb;
                            pb->setValueNotifyingHost (b01);
                        }
                    }
            }
        };

        // A knob owns more than its main param: the corner toggle (STEP SEQ's on/off), the accent
        // switch and the alt-row param (the gate) all belong to it — resetting only paramId left a
        // step ON at pitch 0 after a reset, so the "empty the pattern" button filled it with the
        // root instead (maintainer 2026-09-02). Reset the whole family.
        auto resetKnob = [&] (const Knob& k)
        {
            // 16.4: a selected-lane knob stands for its whole family — every lane goes back.
            if (const auto pre = laneKnobPrefix (desc, k.paramId); pre.isNotEmpty())
                for (int l = 1; l <= desc.laneKnobs.count; ++l)
                    resetId (pre + juce::String (l));
            resetId (k.paramId);
            resetId (k.toggleParamId);
            resetId (k.accentParamId);
            resetId (k.altParamId);
        };
        for (const auto& el : desc.body)
        {
            if (auto* k = std::get_if<Knob>   (&el)) resetKnob (*k);
            else if (auto* c = std::get_if<Combo>  (&el)) resetId (c->paramId);
            else if (auto* t = std::get_if<Toggle> (&el)) resetId (t->paramId);
        }

        // Pattern cells (AD-14): the figure is content, not parameters — handled as one block,
        // every page at once. Factory: emptied ("empties the pattern", the button's old words).
        // Preset (7.6): the figure as loaded; no snapshot ⇒ emptied, like the params' fallback.
        if (desc.stepPattern != nullptr && ! patternCells.empty())
            if (! toPreset || ! desc.stepPattern->restoreBaseline())
                desc.stepPattern->clear();

        // Step pages (16.3): the body lists one page — reset the SAME family on every other page
        // too. Each id carries a trailing step number; shift it by page*stepsPerPage.
        if (desc.paging.pageCount > 1 && desc.paging.stepsPerPage > 0)
        {
            auto resetShifted = [&] (const juce::String& id, int off)
            {
                if (id.isEmpty()) return;
                int i = id.length();
                while (i > 0 && juce::CharacterFunctions::isDigit (id[i - 1])) --i;
                if (i >= id.length()) return;   // no trailing number: not a paged id
                resetId (id.substring (0, i) + juce::String (id.substring (i).getIntValue() + off));
            };
            for (const auto& el : desc.body)
                if (auto* k = std::get_if<Knob> (&el))
                    if (idIsPaged (k->paramId))
                        for (int p = 1; p < desc.paging.pageCount; ++p)
                        {
                            const int off = p * desc.paging.stepsPerPage;
                            resetShifted (k->paramId,       off);
                            resetShifted (k->toggleParamId, off);
                            resetShifted (k->accentParamId, off);
                            resetShifted (k->altParamId,    off);
                        }
        }

        // Extra non-param reset (e.g. the Oscilloscope's time-base, or WAVETABLE dropping its
        // user-loaded banks). Run it, then re-poll any dynamic-provider combo so its item list
        // reflects the post-reset state (e.g. the BANK list shrinks back to the built-ins) and the
        // now-default selection is re-applied.
        if (toPreset)   // 7.6: never the factory extra — but a display (scope time-base) has no preset state
        {
            if (desc.onPresetReset) desc.onPresetReset();
            else if (desc.visualOnly && desc.onReset) desc.onReset();
        }
        else if (desc.onReset) desc.onReset();
        for (auto& dc : dynCombos)
            refreshCombo (dc.paramId);
    }

    void ModuleFrame::setLayerSwitch (bool shown)
    {
        if (shown == layerSwitchShown) return;
        layerSwitchShown = shown;
        if (shown && layerABtn == nullptr)
        {
            auto make = [this] (const char* text, bool isB)
            {
                auto b = std::make_unique<juce::TextButton> (text);
                b->setClickingTogglesState (false);
                b->setWantsKeyboardFocus (false);
                b->setMouseClickGrabsKeyboardFocus (false);
                b->setColour (juce::TextButton::buttonColourId,   juce::Colour (0xff334155));
                b->setColour (juce::TextButton::buttonOnColourId, isB ? kLayerBColour : kLayerAColour.darker (0.35f));
                b->setColour (juce::TextButton::textColourOffId,  juce::Colours::white.withAlpha (0.55f));
                b->setColour (juce::TextButton::textColourOnId,   juce::Colours::white);
                b->setToggleState (isB == desc.layerB, juce::dontSendNotification);   // this frame's layer is lit
                b->setTooltip (isB ? "Show layer B's values of this module (edits go to B only)"
                                   : "Show layer A's values of this module (edits go to both, except on/off)");
                b->onClick = [this, isB] { if (isB != desc.layerB && onLayerSwitch) onLayerSwitch (isB); };
                addChildComponent (*b);
                return b;
            };
            layerABtn = make ("A", false);
            layerBBtn = make ("B", true);
        }
        if (layerABtn != nullptr) layerABtn->setVisible (shown);
        if (layerBBtn != nullptr) layerBBtn->setVisible (shown);
        resized();
        repaint();
    }

    void ModuleFrame::resized()
    {
        auto r = getLocalBounds();

        // --- header strip ---
        // Reserve the right-side slots UNCONDITIONALLY so the title region is identical
        // in every module (uniform header geometry): reset is always present, and the
        // enable slot stays reserved even when a module has no toggle — so titles and
        // ↺ buttons line up across the whole rack.
        auto header = r.removeFromTop (kHeaderH).reduced (4, 2);
        // The enable toggle sits at the FAR top-right; the reset ↺ directly to its left.
        // Both slots are reserved unconditionally so header geometry is identical across
        // every module (a module without an enable just leaves that slot empty).
        auto enableSlot = header.removeFromRight (24);
        if (enableBtn != nullptr)
            enableBtn->setBounds (enableSlot);
        resetBtn.setBounds (header.removeFromRight (20));
        // Info icon slot reserved unconditionally (like enable/reset) so titles line up
        // across every module; only occupied when this module has help (Story 6.1).
        auto infoSlot = header.removeFromRight (20);
        if (infoBtn != nullptr)
            infoBtn->setBounds (infoSlot);
        // A | B (A+B view, 2026-11-23): only while shown, so every other header is untouched.
        if (layerSwitchShown && layerABtn != nullptr && layerBBtn != nullptr)
        {
            // 42, not 40: reduced by 1 a 40 px slot held 38, so after B's 19 and the gap of 2 the
            // A button got 17 px and its letter was drawn squeezed (layout check, Story 9.6).
            jassert (getWidth() == 0 || header.getWidth() >= 42);   // a header too narrow for the pair hands it less, silently
            auto slot = header.removeFromRight (42).reduced (1, 1);
            layerBBtn->setBounds (slot.removeFromRight (19));
            slot.removeFromRight (2);
            layerABtn->setBounds (slot.removeFromRight (19));
        }
        // Row toggle (15.7): only modules that declare one give up header width for it, so
        // every other module's header geometry is untouched.
        if (altRowBtn != nullptr)
            altRowBtn->setBounds (header.removeFromRight (46).reduced (2, 1));
        // Header actions (15.8), left of the row toggle. Reverse order, so the declaration
        // order reads left-to-right on screen (removeFromRight fills right-to-left).
        for (int i = actionBtns.size(); --i >= 0;)
            actionBtns[i]->setBounds (header.removeFromRight (72).reduced (2, 1));
        // Step pages (16.3), left of the header actions: … < 2/4 > FOLLOW [LOAD MIDI] …
        if (followBtn != nullptr)
            followBtn->setBounds (header.removeFromRight (62).reduced (2, 1));
        if (readoutLabel != nullptr)   // "137/384" right of the pager: 56 px fits "704/704"; GRAIN asks for 120
            readoutLabel->setBounds (header.removeFromRight (desc.headerReadoutWidth).reduced (0, 1));
        if (pageNextBtn != nullptr)
            pageNextBtn->setBounds (header.removeFromRight (24).reduced (2, 1));
        if (pageLabel != nullptr)   // 72: "16/16 •12" (16 pages since 2026-09-02) needs the room
            pageLabel->setBounds (header.removeFromRight (72).reduced (0, 1));
        if (pagePrevBtn != nullptr)
            pagePrevBtn->setBounds (header.removeFromRight (24).reduced (2, 1));
        // Display fold latch (16.2), same slot family as the row toggle.
        if (collapseBtn != nullptr)
            collapseBtn->setBounds (header.removeFromRight (52).reduced (2, 1));
        header.removeFromLeft (11);   // room for the status-LED dot painted at the header's left edge
        titleLabel.setBounds (header);

        // --- body slot grid (the single body-layout site) ---
        auto body = r.reduced (5, 4);
        // The FOLDED size when the display is away (16.2) — the fold changes the flow: fewer
        // content rows, and the Display cells drop out of the slot accounting below entirely,
        // so the remaining knobs spread exactly as if the module had been born this size.
        const auto spec = sizeClassSpec (effectiveSizeClass());

        // The body fills the module width from its CONTENT, decoupled from the grid column
        // span AND from the knob size (PROTOTYPE): lay the content slots (combo=2, display=N,
        // else 1) across `units` rows. nCols is derived so the cells fill the full width with
        // no trailing empty cells — the cause of the old "module doesn't use its space" look.
        const int units = juce::jmax (1, spec.units);
        auto folded = [this] (const Cell& cell) { return collapsedState && cell.display; };   // 16.2
        int rawTotal = 0;
        for (auto& cell : cells)
            if (! folded (cell))
                rawTotal += juce::jmax (1, cell.slots);
        rawTotal = juce::jmax (1, rawTotal);
        const int nCols = juce::jmax (1, (rawTotal + units - 1) / units);   // ceil(rawTotal / units)

        // Row count from the cells we actually place (sum of their clamped spans), NOT
        // from bodySlots(desc.body): a skipped null-Display would inflate the count and
        // leave a phantom gap. (deferred 1.2 review item)
        int total = 0;
        for (auto& cell : cells)
            if (! folded (cell))
                total += juce::jlimit (1, nCols, cell.slots);
        total = juce::jmax (1, total);
        const int nRows = (total + nCols - 1) / nCols;
        const int cellW = body.getWidth()  / nCols;
        const int cellH = body.getHeight() / juce::jmax (1, nRows);

        // Cells are a whole number of pixels wide, so nCols of them rarely fill the body exactly —
        // in MOD MATRIX 32 × 54 px leave 16 px, which piled up at the RIGHT edge as a dead strip
        // ("Trauerrand", maintainer 2026-08-11). A module that repeats a GROUP of controls
        // (desc.slotActivity, a routing slot) can spend that remainder instead of hoarding it: the
        // leftover is split into the gaps BETWEEN the groups, which both empties the right edge and
        // separates the slots. paint() fills these gaps in the dim colour so the grouping reads as
        // grouping rather than as a layout accident. Modules without groups are untouched.
        groupGaps.clear();
        int groupSpan = 0;
        if (const int gs = desc.slotActivity.groupSize; gs > 0)
            for (int i = 0; i < gs && i < (int) cells.size(); ++i)
                groupSpan += juce::jlimit (1, nCols, cells[(size_t) i].slots);
        const int groupsPerRow = (groupSpan > 0) ? nCols / groupSpan : 0;
        const int leftover     = body.getWidth() - nCols * cellW;
        const int groupGap     = (groupsPerRow > 1 && leftover > 0) ? leftover / (groupsPerRow - 1) : 0;
        for (int gi = 1; gi < groupsPerRow && groupGap > 0; ++gi)
            groupGaps.push_back ({ body.getX() + gi * groupSpan * cellW + (gi - 1) * groupGap,
                                   body.getY(), groupGap, body.getHeight() });

        int col = 0, row = 0;
        for (auto& cell : cells)
        {
            if (folded (cell))
                continue;   // 16.2: a folded Display claims no slot — the knobs close the gap
            const int span = juce::jlimit (1, nCols, cell.slots);
            if (col + span > nCols) { col = 0; ++row; }

            // Never lay a (spanning) cell out below the body's bottom edge: bound the
            // row to the grid we sized for. (deferred 1.2 review item)
            const int placeRow = juce::jmin (row, nRows - 1);
            const int gapShift = (groupGap > 0 && groupSpan > 0) ? (col / groupSpan) * groupGap : 0;
            juce::Rectangle<int> cellR (body.getX() + col * cellW + gapShift,
                                        body.getY() + placeRow * cellH,
                                        cellW * span, cellH);

            if (cell.caption != nullptr)   // knob/combo/toggle: NAME caption on top, widget below
            {
                auto cr = cellR.reduced (2);
                const int capH = 13;   // fits the uniform 13pt caption font
                auto* knob = dynamic_cast<SynthySlider*> (cell.widget);
                const bool isKnob   = knob != nullptr;
                const bool isButton = dynamic_cast<juce::Button*> (cell.widget) != nullptr;

                // ONE knob size for the whole rack (KnobSize::Standard), exactly as kComboW is one
                // width for every combo — the cell no longer decides how big a knob is, it only
                // decides whether the standard FITS. It is capped by
                //   · height: what is left after caption + value box,
                //   · width : the cell minus the 4 px per side drawRotarySlider reduces by,
                // and never falls below Minimum. A module whose cell cannot host the standard is
                // telling us its size class is wrong; that is a layout fix, not a knob fix. This is
                // why the module HEIGHTS below are derived from the standard (a knob row is
                // 13 caption + 40 + 8 + 14 value + 4 = 79 px) instead of the reverse.
                const int kValueH = 14, kKnobPad = 8;
                const int knobD = isKnob
                    ? juce::jlimit (KnobSize::Minimum, KnobSize::Standard,
                                    juce::jmin (cr.getHeight() - capH - kKnobPad - kValueH,
                                                cr.getWidth() - kKnobPad))
                    : KnobSize::Standard;
                // A knob's widget takes the whole cell below its caption: the value box then always
                // sits on the cell's bottom edge and the rotary — which the LookAndFeel caps at
                // knobD — is centred in what is left. Sizing the widget to the diameter instead
                // would let a WIDTH-limited knob (a narrow cell in SAMPLER or STEP SEQ) float in the
                // middle of its cell with air under the value box. A combo is just the short box.
                const int wH = isKnob ? juce::jmax (knobD + kKnobPad + kValueH, cr.getHeight() - capH)
                                      : kComboH;

                if (isKnob)
                {
                    // Knob block (NAME + rotary + value box) centred vertically in the cell,
                    // CENTRED horizontally; the slider draws the rotary in its top square and the
                    // value box in the bottom 14 px. The LookAndFeel caps the rotary at the
                    // slider's own knob diameter, so it is set here, per cell, not once per module.
                    knob->setKnobDiameter (knobD);
                    const int blockH = capH + wH;
                    const int top = juce::jmax (cr.getY(), cr.getCentreY() - blockH / 2);
                    cell.caption->setBounds (cr.getX(), top, cr.getWidth(), capH);
                    const int sw = juce::jmin (cr.getWidth(), knobD + kKnobPad);
                    cell.widget->setBounds (cr.getCentreX() - sw / 2, top + capH, sw, wH);
                    // The optional switch rides in the cell's top-right corner, on the caption's
                    // line: it belongs to this knob, so it must not claim a cell of its own.
                    // The bounds reach 8 px further left and 7 px further down than the drawn
                    // box (StepSwitch anchors its glyph top-right, so nothing moves visually):
                    // pure hit area, into the cell corner's empty air — the box itself was too
                    // small to aim at (maintainer 2026-08-26).
                    if (cell.toggle != nullptr)
                        cell.toggle->setBounds (cr.getRight() - 24, top - 1, 24, capH + 9);
                }
                else if (isButton)
                {
                    // Captioned toggle: NAME above, the bare checkbox glyph centred below on the
                    // shared widget centre-line (the glyph draws at the LEFT of the bounds, so
                    // a narrow box centred on the cell centres the glyph itself).
                    const int boxY = juce::jmax (cr.getY() + capH, cr.getCentreY() - wH / 2);
                    cell.caption->setBounds (cr.getX(), boxY - capH, cr.getWidth(), capH);
                    cell.widget->setBounds (cr.getCentreX() - 12, boxY, 24, wH);
                }
                else
                {
                    // Combo: box centred on the cell centre-line — EXACTLY like the press
                    // buttons (LOAD WAV etc., which use withSizeKeepingCentre) — so all
                    // interactive widgets sit on one line; its NAME caption sits directly above.
                    // Width is CAPPED and centred, exactly as a knob is capped at 62 px: one width
                    // for every combo in the rack, instead of "whatever this module's cell happens
                    // to be". Wider cells now leave air rather than a stretched box.
                    const int boxY = juce::jmax (cr.getY() + capH, cr.getCentreY() - wH / 2);
                    const int cw = juce::jmin (cr.getWidth(), kComboW * juce::jmax (1, span) / 2);
                    cell.caption->setBounds (cr.getX(), boxY - capH, cr.getWidth(), capH);
                    cell.widget->setBounds (cr.getCentreX() - cw / 2, boxY, cw, wH);
                }
            }
            else if (cell.widget != nullptr)
            {
                auto cr = cellR.reduced (2);
                if (dynamic_cast<juce::Button*> (cell.widget) != nullptr)
                    // Toggle / Action / FileAction button: fixed height, capped width,
                    // centred — so it never stretches to fill a tall (e.g. L) cell.
                    cell.widget->setBounds (cr.withSizeKeepingCentre (juce::jmin (cr.getWidth(), kButtonW),
                                                                      juce::jmin (cr.getHeight(), kButtonH)));
                else
                    cell.widget->setBounds (cr);   // static Caption text fills the cell
            }

            col += span;
            if (col >= nCols) { col = 0; ++row; }
        }

        // Row toggle (15.7): the alternate slider rides EXACTLY on its main knob's bounds —
        // the row flip is a visibility swap, never a re-layout.
        for (auto& ak : altKnobs)
        {
            ak.alt->setKnobDiameter (ak.main->getKnobDiameter());
            ak.alt->setBounds (ak.main->getBounds());
        }
    }

    void ModuleFrame::paint (juce::Graphics& g)
    {
        auto r = getLocalBounds().toFloat();
        g.setColour (juce::Colour (0xff2a2f38));
        g.fillRoundedRectangle (r, 6.0f);

        // header bar
        auto header = r.removeFromTop ((float) kHeaderH);
        g.setColour (juce::Colours::white.withAlpha (0.04f));
        g.fillRect (header);

        // identity strip along the top edge
        g.setColour (typeColour (desc.type));
        g.fillRect (getLocalBounds().removeFromTop (2));

        // AD-16 (21.6): a layer-B frame says so — violet header tint and a violet strip under the
        // type strip. Violet, not red/green: readable with red-green colour vision.
        if (desc.layerB)
        {
            g.setColour (kLayerBColour.withAlpha (0.20f));
            g.fillRect (header);
            g.setColour (kLayerBColour);
            g.fillRect (getLocalBounds().removeFromTop (5).removeFromBottom (3));
        }
        // A+B view, a module both layers use (2026-11-23): A's frame says it is A — cyan tint and
        // strip, the counterpart of B's violet, so the header colour follows the A | B choice.
        else if (layerSwitchShown)
        {
            g.setColour (kLayerAColour.withAlpha (0.16f));
            g.fillRect (header);
            g.setColour (kLayerAColour);
            g.fillRect (getLocalBounds().removeFromTop (5).removeFromBottom (3));
        }

        g.setColour (juce::Colours::black.withAlpha (0.5f));
        g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (0.5f), 6.0f, 1.0f);
        g.drawHorizontalLine (kHeaderH, 0.0f, (float) getWidth());

        // Module status LED (left of the title): lit green when the module is active (enabled), a
        // hollow grey ring when off. Same language as the MOD MATRIX per-slot dots — one glance tells
        // you what's live. resized() insets the title to leave room. (Painted after the header so it
        // sits on top; updated whenever the frame repaints on an enable change.)
        {
            juce::Rectangle<float> dot (6.0f, kHeaderH * 0.5f - 3.0f, 6.0f, 6.0f);
            if (moduleEnabled()) { g.setColour (juce::Colour (0xff7bd88f)); g.fillEllipse (dot); }
            else                 { g.setColour (juce::Colours::white.withAlpha (0.28f)); g.drawEllipse (dot, 1.0f); }
        }

        // Separators between repeated control groups (see resized/groupGaps): the pixels the cell
        // grid could not use, spent between MOD MATRIX's routing slots instead of left over at the
        // right edge. Same dim tone the inactive slots use, so it reads as "nothing here" rather
        // than as a fifth column.
        g.setColour (juce::Colour (0xff15181d).withAlpha (0.45f));
        for (const auto& gap : groupGaps)
            g.fillRect (gap);
    }

    void ModuleFrame::paintOverChildren (juce::Graphics& g)
    {
        // Pattern-length marker (16.2, maintainer: "eine rote Trennlinie hinter das letzte
        // aktive Element"): a red line on the right edge of the LEN-th step knob, so where the
        // figure wraps is visible at a glance — the knob-row counterpart of PERC's dimmed
        // beyond-LEN cells. Red is a POSITION here, not a colour code, so it stays readable
        // for red-green colour vision too.
        if (! markerCells.empty() && markerLen != nullptr)
        {
            // Page-aware since 16.3: the line lands on the page that CONTAINS the boundary; on
            // any other page it is simply absent (the figure runs on past both edges).
            int len = (int) markerLen->load();
            if (desc.paging.pageCount > 1 && desc.paging.stepsPerPage > 0)
                len -= builtPage * desc.paging.stepsPerPage;
            else
                len = juce::jlimit (1, (int) markerCells.size(), len);
            if (len >= 1 && len <= (int) markerCells.size())
            {
                const auto& cell = cells[(size_t) markerCells[(size_t) len - 1]];
                if (cell.widget != nullptr)
                {
                    auto b = cell.widget->getBounds();
                    if (cell.caption != nullptr) b = b.getUnion (cell.caption->getBounds());
                    g.setColour (juce::Colour (0xffd64541));
                    g.fillRect (b.getRight() - 1, b.getY(), 3, b.getHeight());
                }
            }
            // 15.11: the figure ends exactly at the page before - the line stands at this page's left
            // edge, so a write ring on the first step here is seen to stand behind the figure.
            else if (len == 0 && ! markerCells.empty())
            {
                const auto& cell = cells[(size_t) markerCells[0]];
                if (cell.widget != nullptr)
                {
                    auto b = cell.widget->getBounds();
                    if (cell.caption != nullptr) b = b.getUnion (cell.caption->getBounds());
                    g.setColour (juce::Colour (0xffd64541));
                    g.fillRect (b.getX() - 2, b.getY(), 3, b.getHeight());
                }
            }
        }

        // Write cursor (Story 15.4): a ring around the ONE step the keyboard will write next. Drawn
        // in the module's identity colour, brightened — the rack's other marks are a green dot
        // (active) and a grey ring (off), so this cannot be mistaken for either. Painted before the
        // dim overlay so a disabled module's cursor fades with everything else.
        for (const auto& m : markedKnobs)
        {
            if (m.on != 1 || m.widget == nullptr) continue;
            auto b = m.widget->getBounds();
            if (m.caption != nullptr) b = b.getUnion (m.caption->getBounds());
            if (m.ring)
            {
                g.setColour (typeColour (desc.type).brighter (0.7f));
                g.drawRoundedRectangle (b.expanded (2).toFloat(), 4.0f, 2.0f);
            }
            else
            {
                // Playhead: the same lit dot the MOD MATRIX marks a live slot with. It rides the
                // caption's line, BETWEEN the step number and its on/off box (maintainer 2026-08-11:
                // at the cell's left edge it sat in front of the knob and read as belonging to the
                // neighbour). Without a switch to anchor to it hugs the caption's right edge.
                const float d  = 6.0f;
                const auto& cell = cells[juce::jmin (m.cellIndex, cells.size() - 1)];
                const auto  line = m.caption != nullptr ? m.caption->getBounds() : b;
                // Anchor to the DRAWN box, not the bounds — the switch's hit area is wider than
                // its glyph, and the dot must hug what the eye sees.
                const float right = cell.toggle != nullptr
                                        ? (float) cell.toggle->getRight() - (float) StepSwitch::kGlyphW - 2.0f
                                        : (float) line.getRight();
                g.setColour (juce::Colour (0xff7bd88f));
                g.fillEllipse (right - d, (float) line.getCentreY() - d * 0.5f, d, d);
            }
        }

        if (dimmed)
        {
            // dim the BODY only; the header stays lit (FR7)
            auto body = getLocalBounds().withTrimmedTop (kHeaderH);
            g.setColour (juce::Colour (0xff15181d).withAlpha (0.55f));
            g.fillRect (body);
        }

        // Per-slot activity (MOD MATRIX): dim inactive (Off) slots and mark each slot with a dot —
        // filled/lit when the slot is wired, hollow when Off — so it's obvious at a glance which of
        // the routing slots are live. Purely visual (drawn over the children); the controls stay
        // fully clickable so an Off slot can still be assigned.
        if (desc.slotActivity.groupSize > 0 && ! slotActiveCache.empty())
        {
            const int gs = desc.slotActivity.groupSize;
            for (int gi = 0; gi < (int) slotActiveCache.size(); ++gi)
            {
                juce::Rectangle<int> b; bool has = false;
                juce::Component* lastW   = nullptr;   // the group's final control (the AMT knob)
                juce::Component* prevW   = nullptr;   //   …and the one before it (the PARAM combo)
                juce::Label*     lastCap = nullptr;   // their NAME captions (may be null)
                juce::Label*     prevCap = nullptr;
                for (int c = gi * gs; c < gi * gs + gs && c < (int) cells.size(); ++c)
                {
                    if (auto* w = cells[(size_t) c].widget)
                    {
                        auto wb = w->getBounds();
                        if (cells[(size_t) c].caption != nullptr) wb = wb.getUnion (cells[(size_t) c].caption->getBounds());
                        b = has ? b.getUnion (wb) : wb; has = true;
                        prevW = lastW; lastW = w;
                        prevCap = lastCap; lastCap = cells[(size_t) c].caption;
                    }
                }
                if (! has) continue;

                const bool active = slotActiveCache[(size_t) gi] != 0;
                if (! active)   // dim the whole inactive slot
                {
                    g.setColour (juce::Colour (0xff15181d).withAlpha (0.45f));
                    g.fillRect (b.expanded (2));
                }
                // Status dot immediately LEFT of the slot's final control (the AMT knob): lit
                // green = active, hollow grey = Off. It sits ON THE HEIGHT OF the knob's NAME
                // caption ("AMT") — beside the label line, not floating between the widgets —
                // and is anchored to that cell (not the group's corner) so every slot in a row
                // carries its dot right beside its knob. Fallback without a caption: the rotary
                // centre (a SynthySlider's bottom 14 px is its value box, see resized). In tight
                // layouts the dot is re-centred into the actual gap so it never sits ON the
                // neighbouring cell.
                const float d  = 6.0f;
                const auto  wb = lastW->getBounds();
                float cy, anchorL;      // dot centre-line + left edge of the AMT cell's content
                if (lastCap != nullptr)
                {
                    cy      = lastCap->getBounds().toFloat().getCentreY();
                    anchorL = (float) juce::jmin (lastCap->getX(), wb.getX());
                }
                else
                {
                    const int rotaryH = dynamic_cast<SynthySlider*> (lastW) != nullptr ? wb.getHeight() - 14
                                                                                       : wb.getHeight();
                    cy      = (float) wb.getY() + (float) rotaryH * 0.5f;
                    anchorL = (float) wb.getX();
                }
                // Right edge of the previous cell (caption OR widget, whichever reaches further).
                float neighbourR = 0.0f; bool hasNeighbour = false;
                if (prevW   != nullptr) { neighbourR = (float) prevW->getRight(); hasNeighbour = true; }
                if (prevCap != nullptr) { neighbourR = juce::jmax (neighbourR, (float) prevCap->getRight()); hasNeighbour = true; }
                float dotX = anchorL - 3.0f - d;
                if (hasNeighbour && dotX < neighbourR + 1.0f)
                    dotX = (neighbourR + anchorL - d) * 0.5f;
                juce::Rectangle<float> dot (dotX, cy - d * 0.5f, d, d);
                if (active) { g.setColour (juce::Colour (0xff7bd88f)); g.fillEllipse (dot); }
                else        { g.setColour (juce::Colours::white.withAlpha (0.28f)); g.drawEllipse (dot, 1.0f); }
            }
        }

        // Controller selection (22.5): this module has the hardware knobs. An outline, painted
        // last, so it stays bright on a module that is off (an off module can be selected). With
        // more than one bank of seven the bank stands in the title bar, at the right end: "A 2/3".
        // 22.23: one mark per layer, in the layer's colour (cyan A, violet B - the pair the whole UI
        // uses; in A+B both marks are on screen at once). Both on this frame: A's outline outside,
        // B's inside it. The bank pills carry the letter as a second cue ("A 2/3"), side by side.
        if (controllerMarks != 0)
        {
            const juce::Colour markColour[2] { rack::kLayerAColour, rack::kLayerBColour };
            float inset = 1.0f;
            for (int m = 0; m < 2; ++m)
                if ((controllerMarks >> m) & 1)
                {
                    g.setColour (markColour[m]);
                    g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (inset), 6.0f, 2.0f);
                    inset += 3.0f;
                }
            for (const auto& pill : bankPills())   // from the right: B's, then A's left of it ("A 2/3" "B 1/2")
            {
                g.setColour (markColour[pill.mark]);
                g.fillRoundedRectangle (pill.bounds.toFloat(), 3.0f);
                g.setColour (juce::Colour (0xff15181d));
                g.setFont (bankPillFont());
                g.drawFittedText (pill.text, pill.bounds, juce::Justification::centred, 1, 0.7f);
            }
            // The knob numbers: control n of the current bank carries the number of the hardware
            // knob that moves it, at the top-left corner of its cell — after Shift + knob 8 the
            // bank text alone did not say WHICH seven controls the knobs now reach (click test b,
            // 2026-11-27). A control that is not on screen gets no badge; the others keep theirs.
            g.setFont (juce::FontOptions (11.0f, juce::Font::bold));
            for (int n = 0, k = -1; n < (int) controllerCells.size(); ++n)
            {
                if (controllerCellBanks[(size_t) n] != controllerBank) continue;
                ++k;   // in every bank the numbers start at 1 (a slot bank has fewer than seven)
                const int ci = controllerCells[(size_t) n];
                if (ci < 0 || ci >= (int) cells.size()) continue;
                const auto& cell = cells[(size_t) ci];
                if (cell.widget == nullptr || ! cell.widget->isVisible() || cell.widget->getBounds().isEmpty()) continue;
                // An inactive (dimmed) control carries no number: the gap says this knob is idle
                // right now. The state is the one the timer keeps for the dimming itself.
                bool inactive = false;
                for (const auto& ck : condKnobs)
                    inactive = inactive || (ck.widget == cell.widget && ! ck.dimOnly && ck.active == 0);
                if (inactive) continue;
                // A knob's badge sits BELOW its caption, in the top-left corner of the rotary: on
                // the caption line it covered the start of the name in narrow cells (FILTER since
                // 21.1, the OSCs since 21.11 - maintainer 2026-12-09). Combos keep the cell corner.
                // A toggle's badge stands left of its checkbox, on the box's line (the glyph fills
                // the box's left side, the caption sits above).
                auto b = cell.widget->getBounds();
                if (dynamic_cast<juce::Button*> (cell.widget) != nullptr)
                {
                    const int left = cell.caption != nullptr ? cell.caption->getX() : b.getX() - 15;
                    b.setX (juce::jmax (left, b.getX() - 15));
                }
                else if (cell.caption != nullptr && dynamic_cast<SynthySlider*> (cell.widget) == nullptr)
                    b = b.getUnion (cell.caption->getBounds());
                const juce::Rectangle<int> badge (b.getX(), b.getY(), 13, 13);
                g.setColour (juce::Colours::white.withAlpha (0.92f));
                g.fillRoundedRectangle (badge.toFloat(), 3.0f);
                g.setColour (juce::Colour (0xff15181d));
                g.drawText (juce::String (k + 1), badge, juce::Justification::centred, false);
            }
        }
    }

    void ModuleFrame::timerCallback()
    {
        // Step pages (16.3): the shown page is editor-owned view state — poll it, and when it
        // moved (a page button, FOLLOW's auto-flip, the write cursor crossing a boundary),
        // rebuild the body against the new page's params. A paging module without paged cells
        // (PERC — its grid is a custom Display that windows itself) only repaints.
        if (desc.paging.pageCount > 1)
        {
            if (shownPage() != builtPage)
            {
                if (hasPagedCells) rebuildPagedBody();   // sets builtPage via buildBody
                else               { builtPage = shownPage(); repaint(); }
            }
            updatePageButtons();
        }

        syncLaneKnobs();   // 16.4: the selected lane moved (LANE knob, a grid click, a controller)

        // Pattern cells (AD-14): one integer compare per tick; on a change push the store into
        // the widgets. Our own edits bump the revision too, but land on equal values (no-ops).
        if (desc.stepPattern != nullptr && ! patternCells.empty())
        {
            const auto rev = desc.stepPattern->revision.load (std::memory_order_relaxed);
            if (rev != lastPatternRevision) { lastPatternRevision = rev; syncPatternCells(); }
        }

        // Header latches whose state can change elsewhere (22.6: PERC's STOP from the controller).
        for (int i = 0; i < actionBtns.size() && i < (int) desc.headerActions.size(); ++i)
            if (const auto& act = desc.headerActions[(size_t) i]; act.onToggle && act.isOn)
                if (const bool on = act.isOn(); on != actionBtns[i]->getToggleState())
                    actionBtns[i]->setToggleState (on, juce::dontSendNotification);

        // Live position read-out: poll the hook, re-text only on change (same discipline as
        // the page label — a Label::setText per tick would repaint the header at timer rate).
        if (readoutLabel != nullptr)
        {
            const auto text = desc.headerReadout();
            if (text != lastReadoutText)
            {
                lastReadoutText = text;
                readoutLabel->setText (text, juce::dontSendNotification);
            }
        }

        // Pattern-length marker (16.2): poll LEN and repaint only on a real change.
        if (markerLen != nullptr)
        {
            const int now = (int) markerLen->load();
            if (now != lastMarkerLen) { lastMarkerLen = now; repaint(); }
        }

        // Dependent combos (MOD MATRIX): when a watched param (MODULE) changes, let the descriptor
        // clamp the dependent param (PARAM) if it is now out of range, then re-list the PARAM combo.
        for (size_t i = 0; i < desc.comboDeps.size(); ++i)
        {
            const auto& dep = desc.comboDeps[i];
            auto* raw = apvts.getRawParameterValue (dep.watchParamId);
            if (raw == nullptr) continue;
            const int now = (int) raw->load();
            if (now != lastWatched[i])
            {
                lastWatched[i] = now;
                if (dep.onWatchChanged) dep.onWatchChanged (now);   // e.g. clamp the PARAM param
                refreshCombo (dep.refreshParamId);                  // re-list the dependent combo
            }
            else if (now != listBuiltFor[i])
                refreshCombo (dep.refreshParamId);   // filled in between for another value (see header)
        }

        // Provider lists that follow something outside the rack (SET, KIT: sets arrive from a
        // background thread, 12.6). BEFORE the resync below: a parameter that already points at a
        // set the list did not have yet must find its item in the same tick, or the box keeps
        // reading "(no kit)" while the drums run (maintainer 2026-08-11).
        for (auto& dc : dynCombos)
            if (dc.version)
                if (const int v = dc.version(); v != dc.lastVersion)
                {
                    dc.lastVersion = v;
                    refreshCombo (dc.paramId);
                }

        // Resync indexIsValue combos whose param changed WITHOUT a MODULE change (preset load / host
        // automation) — they have no attachment, so nothing else would update their displayed item.
        // 12.8: a box whose set is missing shows the missing name, not the item the index points at.
        for (auto& m : missingCombos)
        {
            const juce::String text = m.text ? m.text() : juce::String();
            if (text.isNotEmpty())
            {
                if (! m.showing || m.box->getText() != text)
                    m.box->setText (text, juce::dontSendNotification);   // no item selected
                m.showing = true;
            }
            else if (m.showing)
            {
                m.showing = false;
                m.box->setSelectedItemIndex (-1, juce::dontSendNotification);   // the resync below puts the item back
            }
        }
        for (auto& iv : indexValueCombos)
        {
            if (iv.second == nullptr) continue;
            if (std::any_of (missingCombos.begin(), missingCombos.end(),
                             [&iv] (const MissingCombo& m) { return m.showing && m.box == iv.second; }))
                continue;
            if (auto* raw = apvts.getRawParameterValue (iv.first))
            {
                const int want = comboPositionFor (iv.first, (int) raw->load());
                if (want >= 0 && want != iv.second->getSelectedItemIndex() && want < iv.second->getNumItems())
                    iv.second->setSelectedItemIndex (want, juce::dontSendNotification);
            }
        }

        // Highlight predicates (STEP SEQ's write cursor): repaint only when a ring appears or goes.
        for (auto& m : markedKnobs)
        {
            const char now = (m.predicate && m.predicate()) ? (char) 1 : (char) 0;
            if (m.on != now) { m.on = now; repaint(); }
        }

        // Per-slot activity (MOD MATRIX): recompute each slot's active flag; repaint on any change so
        // paintOverChildren can dim the inactive slots and draw the lit/hollow dots.
        if (desc.slotActivity.groupSize > 0 && desc.slotActivity.isActive)
        {
            const int gs        = desc.slotActivity.groupSize;
            const int numGroups = (int) cells.size() / gs;
            bool changed = false;
            if ((int) slotActiveCache.size() != numGroups) { slotActiveCache.assign ((size_t) numGroups, (char) -1); changed = true; }
            for (int gi = 0; gi < numGroups; ++gi)
            {
                const char a = desc.slotActivity.isActive (gi) ? (char) 1 : (char) 0;
                if (slotActiveCache[(size_t) gi] != a) { slotActiveCache[(size_t) gi] = a; changed = true; }
            }
            if (changed) repaint();
        }

        updateCondKnobs();

        if (enableValue == nullptr && ! desc.enabledWhen) return;
        const bool en = moduleEnabled();
        // A derived (predicate) enabler has no attachment — keep its display toggle in sync.
        if (enableValue == nullptr && enableBtn != nullptr)
            enableBtn->setToggleState (en, juce::dontSendNotification);
        const bool off = ! en;
        if (off != dimmed) { dimmed = off; repaint(); }
    }

    void ModuleFrame::bindLaneKnob (LaneKnob& lk, const juce::String& id)
    {
        auto* s = lk.slider;
        // The old attachment goes FIRST (its destructor detaches from the slider), then the new one
        // reads the new parameter's value into the slider without writing anything back.
        sliderAtt[lk.attIndex].reset();
        sliderAtt[lk.attIndex] = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, id, *s);
        s->setDoubleClickReturnValue (false, 0.0);   // the attachment re-arms it; same rule as buildBody
        s->presetBaseline = [&a = apvts, id]() -> double
        {
            if (PresetIO::hooks (a).presetBaseline01)
                if (const float v01 = PresetIO::hooks (a).presetBaseline01 (id); v01 >= 0.0f)
                    if (auto* p = a.getParameter (id))
                        return (double) p->convertFrom0to1 (v01);
            return std::numeric_limits<double>::quiet_NaN();
        };
        // The attachment replaced the slider's text functions with the parameter's own: put the
        // knob's read-out back, exactly as buildBody sets it.
        if (lk.textFromValue)
        {
            s->textFromValueFunction = lk.textFromValue;
            s->valueFromTextFunction = lk.valueFromText ? lk.valueFromText
                                     : [] (const juce::String& t) { return t.getDoubleValue(); };
        }
        s->updateText();
        if (lk.textFromValue)
            s->refreshTooltip();
    }

    void ModuleFrame::syncLaneKnobs()
    {
        if (laneKnobs.empty() || ! desc.laneKnobs.lane)
            return;
        const int lane = juce::jlimit (1, juce::jmax (1, desc.laneKnobs.count), desc.laneKnobs.lane());
        if (lane == builtLane)
            return;
        // Not in the middle of a drag: the gesture began on the old lane's parameter and must end
        // there. The first tick after the release rebinds.
        for (const auto& lk : laneKnobs)
            if (lk.slider->isMouseButtonDown())
                return;
        builtLane = lane;
        for (auto& lk : laneKnobs)
            bindLaneKnob (lk, lk.prefix + juce::String (lane));
    }

    void ModuleFrame::syncPatternCells()
    {
        auto* fig = desc.stepPattern;
        if (fig == nullptr) return;
        for (auto& c : patternCells)
        {
            if (c.pitch != nullptr)
            {
                c.pitch->setValue ((double) fig->pitch (c.step), juce::dontSendNotification);
                c.pitch->refreshTooltip();
            }
            if (c.gate != nullptr)
            {
                c.gate->setValue (gateValueToKnob (fig->gate (c.step)), juce::dontSendNotification);
                c.gate->refreshTooltip();
            }
            if (c.sw != nullptr)
                c.sw->repaint();
        }
    }

    void ModuleFrame::applyAltRow()
    {
        // The row flip is a pure visibility swap on identical bounds (see resized): the cell —
        // and with it the corner switch, the write ring and the playhead — stays where it is.
        for (auto& ak : altKnobs)
        {
            ak.main->setVisible (! altRowActive);
            ak.alt ->setVisible (  altRowActive);
        }
    }

    void ModuleFrame::refreshNamedReadouts()
    {
        // Only sliders that carry a textFromValue read-out; everyone else keeps JUCE's own text.
        for (auto& cell : cells)
            if (auto* s = dynamic_cast<SynthySlider*> (cell.widget))
                if (s->textFromValueFunction)
                {
                    s->updateText();
                    s->refreshTooltip();   // full text on hover, same reference as the box
                }
    }

    void ModuleFrame::updateCondKnobs()
    {
        // A knob that does not apply in the current mode is switched off rather than hidden: the
        // module keeps its layout (no reflow when the mode changes) and the greyed knob still shows
        // its stored value. setEnabled stops the mouse; the alpha carries the visual cue, since a
        // custom slider LookAndFeel need not honour isEnabled by itself.
        for (auto& ck : condKnobs)
        {
            const char want = ck.predicate() ? (char) 1 : (char) 0;
            if (ck.active == want) continue;
            ck.active = want;
            if (controllerMarks != 0) repaint();   // 22.5: the knob-number badge comes or goes
            const bool on = (want == 1);
            if (ck.widget != nullptr)
            {
                if (! ck.dimOnly)          // a dim-only control (a rest's pitch knob) keeps the mouse
                    ck.widget->setEnabled (on);
                ck.widget->setAlpha (on ? 1.0f : 0.35f);
            }
            if (ck.caption != nullptr)
                ck.caption->setAlpha (on ? 1.0f : 0.35f);
        }
    }

    void ModuleFrame::updateLiveFeed (const LiveModFeed& ringByTarget, double playedRatio)
    {
        const bool en = moduleEnabled();

        // Modulation rings (Story 8.1): every knob whose modTarget currently receives
        // periodic (LFO) modulation shows the moving ring, driven by that target's summed
        // amount; the rest are driven to 0. A disabled module shows no rings. The
        // SynthySlider itself repaints only on a meaningful change (NFR5).
        // Per-OSC (Epic 8.3): an OSC module's FREQ/AMP/DETUNE knob also picks up its own
        // oscillator's ring amount, so a routing to a single OSC lights only that OSC's knob
        // (the global "Alle OSC" amount still arrives via byTarget).
        int oscIdx = -1;
        const juce::String baseId = desc.layerB ? desc.id.substring (1) : desc.id;   // 21.6: "bosc2" is OSC 2 too
        if (baseId.length() == 4 && baseId.startsWith ("osc"))
            if (const int d = baseId[3] - '0'; d >= 1 && d <= 3) oscIdx = d - 1;

        for (auto& rk : ringKnobs)
        {
            float amt = ringByTarget.byTarget[(size_t) rk.target];
            if (oscIdx >= 0)
                if (const int slot = ModDest::oscParamSlot (rk.target); slot >= 0)
                    amt += ringByTarget.osc[oscIdx][slot];
            rk.slider->setModAmount (en ? amt : 0.0f);
        }

        // A Display that follows the modulation (21.12, the OSC wave view) gets the same feed as
        // the rings - an empty one while the module is off, as the rings show none then.
        for (auto& cell : cells)
            if (cell.display)
                if (auto* rx = dynamic_cast<LiveFeedReceiver*> (cell.widget))
                    rx->setLiveFeed (en ? ringByTarget : LiveModFeed {});

        // Display transforms: show base × ratio. Guard (AD-4): a disabled module or a
        // non-positive ratio (no note sounding) => identity, so we never divide a stale
        // ratio nor corrupt the base param.
        liveRatio = playedRatio;
        const double er = (en && playedRatio > 0.0) ? playedRatio : 1.0;
        for (auto& xk : xformKnobs)
        {
            if (xk.slider->isMouseButtonDown())   // don't fight the user mid-drag
                continue;
            if (auto* raw = apvts.getRawParameterValue (xk.paramId))
                xk.slider->setValue (xk.toDisplay ((double) raw->load(), er), juce::dontSendNotification);
        }
    }

    juce::Array<int> ModuleFrame::valuesFor (const juce::String& paramId) const
    {
        for (const auto& cv : comboValues)
            if (cv.first == paramId && cv.second)
                return cv.second();
        return {};
    }

    int ModuleFrame::comboPositionFor (const juce::String& paramId, int value) const
    {
        const auto vals = valuesFor (paramId);
        return vals.isEmpty() ? value : vals.indexOf (value);
    }

    void ModuleFrame::refreshCombo (const juce::String& paramId)
    {
        for (auto& dc : dynCombos)
        {
            if (dc.paramId != paramId || dc.box == nullptr || ! dc.provider)
                continue;

            dc.box->clear (juce::dontSendNotification);
            fillBoxItems (*dc.box, dc.provider(), dc.groups ? dc.groups() : juce::StringArray());   // item ids are 1-based (index + 1)

            // Re-apply the param's current selection so the ComboBoxAttachment and the box
            // don't drift after we repopulated the items (clearing doesn't touch the param).
            // Item ids are position+1, and with a value list the position has to be looked up.
            if (auto* raw = apvts.getRawParameterValue (paramId))
                dc.box->setSelectedId (comboPositionFor (paramId, (int) raw->load()) + 1,
                                       juce::dontSendNotification);
        }

        // Note which watched value a dependent list now reflects (the provider read it just now).
        for (size_t i = 0; i < desc.comboDeps.size() && i < listBuiltFor.size(); ++i)
            if (desc.comboDeps[i].refreshParamId == paramId)
                if (auto* raw = apvts.getRawParameterValue (desc.comboDeps[i].watchParamId))
                    listBuiltFor[i] = (int) raw->load();
    }

    void ModuleFrame::clickFirstAction()
    {
        if (! actionButtons.empty() && actionButtons.front() != nullptr)
            actionButtons.front()->triggerClick();   // press animation + fires onClick
    }
}
