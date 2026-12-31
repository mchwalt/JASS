#pragma once
#include <JuceHeader.h>
#include <limits>
#include "ModuleDescriptor.h"
#include "IconButton.h"
#include "../Dialogs.h"   // 9.6: the one door for file dialogs and boxes

namespace rack
{
    // Renders ONE ModuleDescriptor into the uniform module anatomy: a header strip
    // (title + optional enable toggle + reset ↺) over a body of widgets flowed into
    // the size class's slot grid. The frame owns its child widgets AND their APVTS
    // attachments (AD-6); it dims its body when the module's enable param is off
    // (AD-5/FR7). It lays out its OWN children inside whatever bounds the Rack gives
    // it (Story 1.3) — this resized() is the single body-layout site (NFR1); no
    // per-module class ever lays itself out.
    class ModuleFrame : public juce::Component,
                        private juce::Timer
    {
    public:
        ModuleFrame (juce::AudioProcessorValueTreeState& apvts, ModuleDescriptor descriptor);
        ~ModuleFrame() override;

        void resized() override;
        void visibilityChanged() override;   // 15.10: the descriptor's onShownChanged
        void paint (juce::Graphics&) override;
        void paintOverChildren (juce::Graphics&) override;

        // Push the current live feed (read by the ONE editor timer, AD-8) into this
        // frame's knobs: animate modulation rings on every knob whose modTarget currently
        // receives modulation (ringByTarget[(int) target], gated by this module's enable),
        // and refresh any display-transform knob (FREQ = base × played ratio). No audio-thread
        // work — just applies values already read from the processor's atomics.
        void updateLiveFeed (const LiveModFeed& ringByTarget, double playedRatio);

        // Module identity (stable slug from the descriptor) — used by the Rack to look a
        // module up (e.g. so the spacebar can trigger STRING-KARPLUS' PLUCK button).
        const juce::String& moduleId() const noexcept { return desc.id; }
        // Online-help resource slug: the descriptor's helpId if set, else the module id. Lets
        // instanced modules (LFO 1..4, OSC 1..3) share one help text without duplicating the .md.
        juce::String helpId() const { return desc.helpId.isNotEmpty() ? desc.helpId : desc.id; }
        // Display title (for the show/hide MODULES menu, Story 4.2).
        const juce::String& moduleTitle() const noexcept { return desc.title; }
        // Enable param id ("" if the module has no on/off) — lets the Rack couple
        // visibility to enable (hide ⇒ disable, show ⇒ enable once; Story 4.2).
        const juce::String& enableParamId() const noexcept { return desc.enableParam; }

        // Lock this module for a DAW host (AD-13, Story 18.1 — MASTER in the VST3): it renders as
        // a disabled module — body dimmed, every control and the header enable/reset switched off,
        // no mod rings — and the Rack's zone Enable skips it. The params underneath stay untouched
        // (the host ignores them; the standalone still reads them from the same patch). One-way.
        void lockForHost();
        bool isHostLocked() const noexcept { return hostLocked; }
        bool lockedWhenHosted() const noexcept { return desc.lockedWhenHosted; }
        void pollNow() { timerCallback(); }   // one tick of the frame's own poll, without a message loop (selftest)

        // A module that only DRAWS (scope, spectrum): hiding it changes nothing you can hear, so
        // the rack may take it at its word — see ModuleDescriptor::visualOnly.
        bool isVisualOnly() const noexcept { return desc.visualOnly; }

        // A+B view (maintainer 2026-11-23): a module both layers use shows a small A | B pair in
        // its header; the lit letter is the layer whose values are on screen, the header takes
        // that layer's colour (A cyan, B violet), and a click on the other letter asks the rack
        // to show the other layer's frame (onLayerSwitch(true) = show B).
        void setLayerSwitch (bool shown);
        std::function<void(bool showB)> onLayerSwitch;
        // Visibly "press" this module's first Action button (shows the press animation AND
        // fires its onClick) — lets a keyboard shortcut mirror the on-screen button.
        void clickFirstAction();

        // JASS_Render --selftest only (Story 9.6): this frame's controls as a player reads them - the
        // body cells in order, each with the caption under it (a button: its text; none: empty), the
        // widget a click or a drag goes to, and the small switch in its corner where it has one. A
        // check finds "LEN" or "PLUCK" here; the instrument's own code names no control this way.
        struct ControlForTest { juce::String caption; juce::Component* widget = nullptr; juce::Button* toggle = nullptr;
                                juce::Label* captionLabel = nullptr;   // Stage C: the caption as a component (its width is the cell's)
                                bool listFromProvider = false; };      // Stage C: a combo whose items a provider gives (sets, banks, files)
        std::vector<ControlForTest> controlsForTest() const
        {
            std::vector<ControlForTest> out;
            for (const auto& c : cells)
            {
                juce::String text = c.caption != nullptr ? c.caption->getText() : juce::String();
                if (auto* b = dynamic_cast<juce::Button*> (c.widget); b != nullptr && text.isEmpty())
                    text = b->getButtonText();
                bool provided = false;
                for (const auto& d : dynCombos) provided = provided || d.box == c.widget;
                out.push_back ({ text, c.widget, c.toggle, c.caption, provided });
            }
            return out;
        }
        juce::Component& resetButtonForTest() noexcept            { return resetBtn; }
        juce::Component* enableButtonForTest() const noexcept     { return enableBtn.get(); }
        juce::Component& titleForTest() noexcept                  { return titleLabel; }
        bool altRowActiveForTest() const noexcept                 { return altRowActive; }
        // Stage C (the layout check): the two header latches that change what a frame shows - the
        // display fold and the row toggle - and the marks the frame carries (bit 0 = A's, bit 1 = B's).
        juce::Button* collapseButtonForTest() const noexcept       { return collapseBtn.get(); }
        juce::Button* altRowButtonForTest() const noexcept         { return altRowBtn.get(); }
        int controllerMarksForTest() const noexcept               { return controllerMarks; }
        int controllerBankForTest() const noexcept                { return controllerBank; }
        // The header labels whose text changes while the instrument plays, each with the longest
        // text it shows (the page read-out with its playing-page dot, the position read-out as the
        // descriptor names it) - the layout check measures these, not the text of the moment.
        std::vector<std::pair<juce::Label*, juce::String>> headerWidestTextsForTest() const
        {
            std::vector<std::pair<juce::Label*, juce::String>> out;
            if (pageLabel != nullptr)
            {
                const juce::String n (desc.paging.pageCount);
                out.push_back ({ pageLabel.get(), n + "/" + n + " " + juce::String::fromUTF8 ("\xe2\x80\xa2") + n });
            }
            if (readoutLabel != nullptr && desc.headerReadoutWidest.isNotEmpty())
                out.push_back ({ readoutLabel.get(), desc.headerReadoutWidest });
            return out;
        }

        // The bank pills of the marks on this frame ("A 2/3"), as paintOverChildren draws them over
        // the right end of the title: B's at the right, A's left of it. One place for the geometry,
        // so the layout check measures what is painted.
        struct BankPill { int mark = 0; juce::Rectangle<int> bounds; juce::String text; };
        std::vector<BankPill> bankPills() const
        {
            std::vector<BankPill> out;
            const auto tb = titleLabel.getBounds();
            int right = tb.getRight();
            for (int m = 1; m >= 0; --m)
                if (((controllerMarks >> m) & 1) != 0 && controllerBankText[(size_t) m].isNotEmpty())
                {
                    const int w = juce::jmin (kBankPillW, juce::jmax (0, right - tb.getX()));
                    out.push_back ({ m, { right - w, tb.getY() + 1, w, tb.getHeight() - 2 }, controllerBankText[(size_t) m] });
                    right -= w + 3;
                }
            return out;
        }
        static juce::Font bankPillFont() { return juce::Font (juce::FontOptions (12.0f, juce::Font::bold)); }
        static constexpr int kBankPillW = 46;

        // Fired when the header info icon is clicked (Story 6.1); carries this module's id so
        // the editor can resolve its title + help text (in the active language) and show the
        // shared HelpPanel. Only present/shown when HelpTextStore has an entry for the id.
        std::function<void(const juce::String& id)> onHelp;

        // Collapsible display (16.2): what the module measures RIGHT NOW (collapsed or full),
        // and its worst case (always the full size — the rack keeps that room in every zone's
        // height, Rack::layout, so expanding moves modules and never the window, and the fit
        // scale uses it too). onFootprintChanged tells the Rack to re-read
        // the footprint and re-pack live — the "andere Module verschieben sich" the maintainer
        // asked for.
        SizeClass effectiveSizeClass() const noexcept
        {
            return (desc.collapseTitle.isNotEmpty() && collapsedState) ? desc.collapsedSize
                                                                       : desc.sizeClass;
        }
        SizeClass maxSizeClass() const noexcept { return desc.sizeClass; }
        std::function<void()> onFootprintChanged;

        // The module's own reset (the header ↺): every body-owned param, the paged step families
        // on every page, then the descriptor's extra. Story 7.6: a plain click (Preset) returns
        // them to the LOADED preset (the processor's clean snapshot; factory where there is none),
        // Shift-click and the header RESET (Factory) to the factory defaults + onReset, as before.
        // Public so the header RESET is exactly "every module's ↺ at once" (Rack::resetAllModules).
        enum class ResetTo { Preset, Factory };
        void doReset (ResetTo to = ResetTo::Factory);
        // Story 7.6: Shift held ⇒ the ↺ shows that a click goes to factory (editor polls Shift).
        void showFactoryReset (bool factory);

        // --- Story 22.5: the hardware knobs follow the selected module -----------------------
        // Fired on a mouse press anywhere on the module — title bar, body, any control, power and
        // ↺ — and on a wheel turn over one of its controls; never on the A | B switch and the help
        // icon (those say nothing about which module the player wants under the knobs). The rack
        // hands it on; whether it selects anything is the processor's decision (the active
        // controller profile). `titleBar` = a press on the title bar itself (the header strip or
        // the title, no child control): on the module that is already selected it unselects.
        std::function<void(bool titleBar)> onTouched;
        // The marker: an outline around the frame, with more than one bank of seven the bank as
        // "A 2/3" in the title bar, and on each control of bank `bank` (0-based) the number of the
        // hardware knob that moves it ("1" .. "7"). Fixed marks, no tooltip; only painted.
        // 22.23: one mark per layer - `marks` bit 0 = layer A's mark is on this frame (cyan
        // outline), bit 1 = B's (violet; inside A's when both are here); 0 = unmarked.
        void setControllerMark (int marks, const juce::String& bankTextA, const juce::String& bankTextB, int bank);
        // What the knobs reach here, in display order (see rack::countableControls).
        std::vector<CountableControl> countableControls() const { return rack::countableControls (desc); }
        // Story 22.13: `paramId` as this frame shows it, for the MiniLab's display - the caption
        // under its control and the value text (a knob: its read-out and, as bar01, the
        // parameter's 0..1 value; a combo: its item; a switch: On / Off, bar01 -1). The power
        // switch reads as the module title. False = not on this frame.
        bool readoutFor (const juce::String& paramId, juce::String& caption, juce::String& text, float& bar01) const;

    private:
        void applyCollapsed();   // show/hide the Display cells + re-flow this frame's body
        void timerCallback() override;
        void buildHeader();
        void buildBody();

        // Step pages (16.3): tear the body down and rebuild it against the shown page's params —
        // by construction every attachment, corner switch, alt slider and predicate rebinds
        // correctly (the same code path that built page A builds page C). Header widgets survive.
        void rebuildPagedBody();
        // "seqPitch7" + page 2 => "seqPitch103": add page*stepsPerPage to the trailing number.
        juce::String pagedId (const juce::String& id) const;
        bool idIsPaged (const juce::String& id) const;   // main id starts with a paged prefix
        int shownPage() const { return desc.paging.getPage ? juce::jlimit (0, juce::jmax (0, desc.paging.pageCount - 1), desc.paging.getPage()) : 0; }
        void updatePageButtons();   // toggle states + the playing-page dot marker

        // Apply each Knob::activeWhen predicate: an irrelevant knob is disabled (ignores the
        // mouse) and dimmed, together with its caption. Only touches widgets on a real change.
        void updateCondKnobs();

    public:
        // Re-poll a dynamic-provider combo's items (after an Action/FileAction that lists
        // it in .refreshes fired), then re-apply the param's current selection so the
        // ComboBoxAttachment stays consistent (AD-4 declarative combo refresh). Public since
        // 12.6: the editor re-lists the SET combo while the background preload adds sets.
        void refreshCombo (const juce::String& paramId);

        // Selected-lane knobs (Story 16.4, desc.laneKnobs): when the selected lane moved, rebind
        // each of them to the new lane's parameter — the attachment, the double-click baseline and
        // the read-out follow; no value is written. Polled by the timer; public for the selftest.
        void syncLaneKnobs();

        // Re-run every named read-out (Knob::textFromValue): a display can depend on EDITOR
        // state the parameter never sees — STEP SEQ's note names follow the computer keyboard's
        // octave, so the octave keys must re-text the boxes without any value changing.
        void refreshNamedReadouts();

    private:

        // Enabled/lit = param-enable AND derived-predicate. A module may have EITHER (a real
        // enable param OR a derived condition) or BOTH (Mix-Mode: mixModeOn AND osc1&&osc2).
        // Absent signals are treated as "on", so a module with neither is always-on.
        bool moduleEnabled() const
        {
            if (hostLocked) return false;   // AD-13: a host-locked module is off whatever its params say
            const bool paramOn   = (enableValue == nullptr) || enableValue->load() >= 0.5f;
            const bool derivedOn = ! desc.enabledWhen || desc.enabledWhen();
            return paramOn && derivedOn;
        }

        struct Cell
        {
            juce::Component* widget  = nullptr;   // the primary widget in this cell
            juce::Label*     caption = nullptr;   // optional caption below it (knob/combo)
            int              slots   = 1;         // grid slots this cell spans
            juce::Button*    toggle  = nullptr;   // optional per-knob on/off (top-right corner)
            bool             display = false;     // a Display cell — folded away when collapsed (16.2)
        };

        juce::AudioProcessorValueTreeState& apvts;
        ModuleDescriptor desc;

        juce::Label titleLabel;
        std::unique_ptr<juce::ToggleButton> enableBtn;   // only if enableParam set
        IconButton resetBtn { IconButton::Kind::Reset };
        std::unique_ptr<IconButton> infoBtn;              // only if HelpTextStore has this id

        std::vector<Cell> cells;
        juce::OwnedArray<juce::Component> ownedWidgets;   // owns non-Display body widgets
        juce::OwnedArray<juce::Label>     ownedCaptions;

        std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>>   sliderAtt;
        std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>> comboAtt;
        std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>>   buttonAtt;
        Dialogs::FilePicker fileChooser;   // 9.6: through the one door (Dialogs.h)
        bool fileChooserActive = false;   // guards re-entrant FileAction clicks while a dialog is open

        std::atomic<float>* enableValue = nullptr;   // raw value of the enable param (nullptr => always-on)
        bool dimmed = false;
        bool hostLocked = false;   // lockForHost() — see there
        int controllerMarks = 0;              // 22.5 / 22.23: the marks on this frame (bit 0 = A's, bit 1 = B's)
        // 22.5: the touch hook. A listener of its own (registered nested on this frame), so the
        // children's mouse events do not run through the frame's Component handlers; it hears
        // presses and wheel turns only.
        struct TouchListener : juce::MouseListener
        {
            explicit TouchListener (ModuleFrame& f) : owner (f) {}
            void mouseDown (const juce::MouseEvent& e) override { owner.touched (e, false); }
            void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails&) override { owner.touched (e, true); }
            ModuleFrame& owner;
        };
        TouchListener touchListener { *this };
        void touched (const juce::MouseEvent&, bool wheel);
        std::array<juce::String, 2> controllerBankText;   // per mark (A, B): "A 2/3"; empty with a single bank
        int controllerBank = 0;               // the bank whose controls carry the knob numbers
        std::vector<int> controllerCells;     // cell index per countable control, in countable order
        std::vector<int> controllerCellBanks; // ...and the bank each of them lies in

        // --- live-feed targets (Story 1.4) ---
        // Knobs carrying a modTarget: their ring is animated by updateLiveFeed when the
        // LFO targets that destination and the module is enabled.
        struct RingKnob { SynthySlider* slider; ModTarget target; };
        // Display-transform knobs are DECOUPLED from their param (no SliderAttachment):
        // they show toDisplay(base, ratio) and write fromDisplay(shown, ratio) back.
        struct XformKnob { SynthySlider* slider; juce::String paramId;
                           std::function<double(double,double)> toDisplay, fromDisplay; };
        // Controls carrying a relevance predicate (Knob::activeWhen / Combo::activeWhen): polled
        // by the timer, which disables + dims just that control (and its caption) when the
        // predicate is false. Component-level (setEnabled/setAlpha), so knobs and combos share it.
        // `active` caches the last applied state so we only touch the widgets on a real change.
        // `dimOnly` keeps the mouse alive and only dims: a STEP SEQ rest's pitch survives (the
        // SPACE rule) and must stay editable without re-enabling the step first (maintainer
        // 2026-08-26) — unlike a mode-irrelevant knob, whose value truly does not apply.
        struct CondKnob { juce::Component* widget; juce::Label* caption; std::function<bool()> predicate;
                          bool dimOnly = false; char active = -1; };
        // Knobs carrying Knob::highlightWhen: polled by the timer, ringed by paintOverChildren while
        // the predicate holds. `on` caches the last state so we only repaint on a real change.
        // `ring` false => the mark is a lit dot (a sequencer playhead) instead of a ring (the write
        // cursor). Both kinds share one list so the timer polls them in one pass.
        struct MarkedKnob { juce::Component* widget; juce::Label* caption; std::function<bool()> predicate;
                            bool ring = true; size_t cellIndex = 0; char on = -1; };
        std::vector<MarkedKnob> markedKnobs;

        std::vector<RingKnob>  ringKnobs;
        std::vector<XformKnob> xformKnobs;
        std::vector<CondKnob>  condKnobs;

        // Row toggle (15.7, desc.altRowTitle): knobs carrying an altParamId own a SECOND slider
        // on the same cell bounds; the header latch flips which of the two is visible. The cell's
        // primary widget stays the main slider — corner switch, ring and playhead anchor to it,
        // and both views share them.
        struct AltKnob { SynthySlider* main; SynthySlider* alt; };
        std::vector<AltKnob> altKnobs;

        // Pattern cells (AD-14, 18.5): a step knob bound to desc.stepPattern instead of a
        // parameter — the pitch slider, the gate alt slider (may be null) and the corner switch,
        // for ABSOLUTE step `step` (page applied at build time). Writes go straight to the store
        // from the widgets' callbacks; the timer polls the store's revision and, on a change
        // (preset load, MIDI import, keyboard recording, reset), pushes the values back into the
        // widgets without notification — the poll-and-resync the attachments used to do.
        struct PatternCell { SynthySlider* pitch; SynthySlider* gate; juce::Button* sw; int step; };
        std::vector<PatternCell> patternCells;
        // Selected-lane knobs (16.4): the slider, its attachment's index in sliderAtt and the
        // parameter family it belongs to; builtLane = the lane they are bound to now (-1 = none).
        // The knob's read-out pair is kept: a new SliderAttachment overwrites the slider's
        // text functions, so bindLaneKnob puts them back (NOTE reads "Clap · 39", not "39").
        struct LaneKnob { SynthySlider* slider; size_t attIndex; juce::String prefix;
                          std::function<juce::String (double)> textFromValue;
                          std::function<double (const juce::String&)> valueFromText; };
        std::vector<LaneKnob> laneKnobs;
        int builtLane = -1;
        void bindLaneKnob (LaneKnob& lk, const juce::String& id);
        uint32_t lastPatternRevision = 0;
        void syncPatternCells();   // store → widgets, silently
        std::unique_ptr<juce::TextButton> layerABtn, layerBBtn;   // A+B view: which layer's values (setLayerSwitch)
        bool layerSwitchShown = false;
        std::unique_ptr<juce::TextButton> altRowBtn;   // header latch; only when altRowTitle set
        juce::OwnedArray<juce::TextButton> actionBtns; // header one-shot actions (15.8), see desc.headerActions
        std::unique_ptr<juce::TextButton> collapseBtn; // display fold latch (16.2); only when collapseTitle set
        bool collapsedState = false;                   // true = Display cells folded away

        // Pattern-length marker (16.2): cell indices of the step knobs in figure order, the
        // LEN param's raw value, and the last length painted (poll-and-repaint like the rest).
        std::vector<int> markerCells;
        std::atomic<float>* markerLen = nullptr;
        int lastMarkerLen = -1;
        bool altRowActive = false;
        void applyAltRow();   // show/hide the pairs per altRowActive

        // Step pages (16.3): '<' / page read-out / '>' + FOLLOW latch (header, like the row
        // toggle — the maintainer swapped per-page buttons for prev/next so a future cap raise
        // never grows the header), the last page the body was BUILT for (poll-and-rebuild on
        // change), the read-out cache, and how many buttonAtt entries belong to the HEADER
        // (the enable toggle) so a body rebuild can clear only its own attachments.
        std::unique_ptr<juce::TextButton> pagePrevBtn, pageNextBtn;
        std::unique_ptr<juce::Label>      pageLabel;
        std::unique_ptr<juce::TextButton> followBtn;
        std::unique_ptr<juce::Label>      readoutLabel;   // live position ("step/LEN"), timer-fed
        int    builtPage       = 0;
        juce::String lastPageText, lastReadoutText;
        char   lastFollowState = -1;
        bool   hasPagedCells   = false;   // false (PERC): page flips need no body rebuild
        size_t headerButtonAtts = 0;
        double liveRatio = 1.0;   // latest played-note ratio (1.0 = base); read by write-back

        // Combos built from a dynamic provider (e.g. the Wavetable bank list). Recorded so
        // an Action/FileAction can re-poll them declaratively via refreshCombo (Story 1.5).
        struct DynCombo
        {
            juce::String paramId; juce::ComboBox* box; std::function<juce::StringArray()> provider;
            std::function<int()> version;                               // Combo::providerVersion, polled per tick
            int lastVersion = std::numeric_limits<int>::min();          // unread: the first tick re-lists
            std::function<juce::StringArray()> groups;                  // Combo::itemGroups (12.12), may be empty
        };
        std::vector<DynCombo> dynCombos;

        // Dependent combos (MOD MATRIX): desc.comboDeps links a watched param to a combo to re-list.
        // lastWatched caches each watched value so the timer only reacts to real changes.
        std::vector<int> lastWatched;
        // listBuiltFor: the watched value each dependent list was last filled for. refreshCombo runs
        // outside the timer too (a module reset re-lists every dynamic combo at once); when the watched
        // param goes back to its old value before the next tick (app reset, then a preset load), the
        // timer sees no change and the list stayed the one for the in-between value - PARAM showed '-'
        // on a FILTER > CUTOFF routing (maintainer 2026-12-10). The timer re-lists on this mismatch too.
        std::vector<int> listBuiltFor;

        // indexIsValue combos have NO ComboBoxAttachment, so nothing resyncs them when their param
        // changes without a MODULE change (preset load / host automation). The timer polls these and
        // re-selects the item matching the param value.
        std::vector<std::pair<juce::String, juce::ComboBox*>> indexValueCombos;
        // 12.8: combos with a missingText - while `showing`, the box carries that text and the
        // parameter resync leaves it alone.
        struct MissingCombo { juce::ComboBox* box = nullptr; std::function<juce::String()> text; bool showing = false; };
        std::vector<MissingCombo> missingCombos;

        // Optional value list per indexIsValue combo (Knob-free equivalent of a lookup table). When
        // a combo declares one, the parameter stores values[position] instead of the position, so a
        // FILTERED list cannot silently re-point the parameter. Empty => position is the value.
        std::vector<std::pair<juce::String, std::function<juce::Array<int>()>>> comboValues;
        // Position of `value` in that combo's value list; without a list the value IS the position.
        // -1 when the current value is not in the (filtered) list — the box then shows nothing,
        // which is the honest answer: what is selected is not among the things offered.
        int comboPositionFor (const juce::String& paramId, int value) const;
        juce::Array<int> valuesFor (const juce::String& paramId) const;

        std::vector<juce::Button*> actionButtons;   // Action-button widgets, in body order (for clickFirstAction)

        // Per-slot activity (MOD MATRIX, desc.slotActivity): cached active state per slot so the timer
        // only repaints on change; paintOverChildren dims inactive slots + draws the lit/hollow dots.
        std::vector<char> slotActiveCache;

        // Vertical bands between repeated control GROUPS (MOD MATRIX's routing slots), computed in
        // resized() from the pixels the cell grid cannot use and painted in the dim colour. Empty
        // for every module that does not repeat a group.
        std::vector<juce::Rectangle<int>> groupGaps;

        static constexpr int kHeaderH = 22;
        static constexpr int kComboH  = 22;   // combo box: short (half-height), wide, left-aligned
        // ONE width for every combo, the way AD-3 gives every knob ONE diameter. Before this a
        // combo simply filled its cell, and since the cell is body-width / nCols, the same control
        // came out 106 px wide in MOD MATRIX and 120 px in FILTER — visibly ragged across the rack
        // for no reason. 106 is the width MOD MATRIX has always had and which reads fine there
        // (its MOD combo shows "DISTORTION"), so it is the proven lower bound rather than a guess.
        // A combo declaring more slots than the default 2 scales with them — nothing does today
        // (SAMPLER SET gave up its extra slot: once every combo shares one width, a wider one just
        // stands out), but the mechanism stays for a genuinely long item list.
        static constexpr int kComboW  = 106;
        static constexpr int kButtonW = 90;   // Action/FileAction/Toggle button: capped width
        static constexpr int kButtonH = 26;   //   …and fixed height (never stretched to the cell)

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ModuleFrame)
    };
}
