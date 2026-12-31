#pragma once
#include <JuceHeader.h>
#include <vector>
#include <utility>
#include <map>
#include <set>
#include <functional>
#include <algorithm>
#include "ModuleDescriptor.h"
#include "ModuleFrame.h"
#include "SynthyLookAndFeel.h"

namespace rack
{
    // The Rack owns ALL module placement on a fixed 12-column × rack-unit grid (AD-2)
    // and is the SINGLE site of frame-outer-rectangle geometry (NFR1): no module
    // computes its own bounds. It builds and owns one ModuleFrame per descriptor,
    // groups them into zones (each preceded by a full-width zone header), and sets the
    // one shared SynthyLookAndFeel (AD-7) that every frame and control beneath it
    // inherits. It also fans the live feed (LFO value + played ratio) out to its frames
    // for modulation rings + display transforms (AD-8, Story 1.4).
    class Rack : public juce::Component
    {
    public:
        // Zone now lives in ModuleDescriptor.h (AD-10) so a descriptor can declare its own
        // default zone without an include-cycle. Kept spelled `Rack::Zone` for all callers.
        using Zone = rack::Zone;

        // The main rack is the default 8-column, three-zone grid. A narrower zone set /
        // column count builds a focused sub-rack (e.g. the top-right master-bus insert:
        // 1 column, just the MasterBus zone) — PROTOTYPE for the "everything is a module"
        // refinement (Stereo/Master as modules); to be formalised via correct-course.
        explicit Rack (juce::AudioProcessorValueTreeState& apvts,
                       int columns = kDefaultCols,
                       std::vector<Zone> zones = { Zone::Generators, Zone::Modulation, Zone::Processing });
        ~Rack() override;

        // Build + own a ModuleFrame for this descriptor. The zone comes from the descriptor's
        // `defaultZone` (AD-10); within-zone order is seeded from the call order. Placement is
        // then driven exclusively by the RackLayout model, not raw insertion order.
        void addModule (ModuleDescriptor desc);

        // --- AD-16 layers (Story 21.6) --------------------------------------------------
        // Layer B's frame of a patch module: built against B's params, placed by LAYER A's layout
        // entry (`layerAId`) — one layout for both layers. It takes A's place while B is focused.
        void addLayerBModule (const juce::String& layerAId, ModuleDescriptor desc);
        // Which layer the rack shows (= layerFocus): 0 = A, 1 = B, 2 = A+B — the overall view
        // (maintainer 2026-11-23): every module either layer uses; a module A uses shows A's frame
        // (edits mirror to B), a module only B uses shows B's frame (violet, B's values, B only).
        void setLayerView (int view);
        // Forget the player's A | B picks (A+B view): a preset load calls this, leaving A+B does it
        // by itself (maintainer 2026-11-24) — the view then shows the layer each module is on in.
        void clearLayerPicks();
        // 15.12: the A+B view shows this layer's frame of a module both layers show - what the
        // module's A | B does by hand. Nothing in the other views.
        void pickLayer (const juce::String& id, bool layerB);
        int  layerView() const noexcept { return viewBoth ? 2 : (layerFocusB ? 1 : 0); }
        // After a load into B: what layer B now uses must be visible in B ("on ⇒ visible").
        void revealAfterLayerLoad();

        // --- Story 7.8: a zone folds to its header ------------------------------------
        // A click on a zone's title (chevron + title are one button) folds the zone to its band:
        // its frames are not laid out and not showing, the band keeps enable / reset / info. The
        // layout model, every parameter and the preset are untouched - a folded module stays on
        // and sounds. What reads 'the frame is showing' rests: the controller's knobs, a STEP SEQ
        // cursor, HOLD. The fold is the player's WISH per zone; it shows while the zone has a band
        // and - INPUT only - while a keyboard device is there (setInputFoldable). A module that
        // newly appears in a folded zone (made visible, dragged in, revealed by a preset load or
        // by Record) unfolds it; the start-up restore of a state does not.
        bool isZoneFolded (Zone zone) const noexcept
        { return foldWish.count (zone) != 0 && (zone != Zone::Input || inputFoldable); }
        bool foldWished (Zone zone) const noexcept { return foldWish.count (zone) != 0; }
        void setZoneFolded (Zone zone, bool folded);          // the click; refused for INPUT without a device
        void unfoldZoneOf (const juce::String& id);            // Record: the module has to be seen
        void setInputFoldable (bool foldable);                 // a keyboard device is there (the editor polls)
        juce::String foldedZonesText() const;                  // the wishes, zone names comma-separated (Settings.json)
        void setFoldedZonesText (const juce::String& names);   // at build; reports nothing back
        std::function<void()> onFoldChanged;                   // a wish changed: the editor persists it
        void setGerman (bool de);                              // the folded band's count and the button's tooltip
        juce::Button* zoneFoldButton (Zone zone);
        juce::Label*  zoneCountLabel (Zone zone);

        void resized() override;            // THE placement + zone-header layout site
        void paint (juce::Graphics&) override;

        // Fan the live feed out to every frame (AD-8): the single editor timer reads the
        // processor's LFO atomic + active target + played ratio and calls this once per
        // tick. Each frame gates rings by its own enable and refreshes its transform knobs.
        // AD-16: one feed per layer; a layer's frames take its own (in A+B a frame showing B's
        // values rings with B's modulation), instrument modules both summed (the master bus sums
        // both matrices). `focusB` is unused since 2026-11-24.
        void updateLiveFeed (const LiveModFeed& feedA, const LiveModFeed& feedB, bool focusB, double playedRatioA, double playedRatioB);

        // Find a module frame by its descriptor id (nullptr if none). Lets the editor reach a
        // specific module — e.g. so the spacebar can trigger STRING-KARPLUS' PLUCK button.
        ModuleFrame* moduleById (const juce::String& id);

        // --- Show / hide (Story 4.2, AD-10) -------------------------------------------
        // Mutate the RackLayout model, then re-pack via the single layout() path and notify
        // the editor (onLayoutChanged) so it can auto-fit the window height (AD-12). Hiding
        // is UI-only: the frame keeps its APVTS attachments + audio (it is just not placed).
        void setModuleVisible (const juce::String& id, bool visible);

        // Set a module's horizontal alignment within its zone row (MODULES panel L/R toggle).
        // Persisted like visibility/order; RESET restores the descriptor default.
        void setModuleAlignRight (const juce::String& id, bool alignRight);
        // Bulk convenience: set the visibility of ALL modules in a zone (one re-pack). There is
        // NO separate zone-visibility state — a zone's header is derived (shown iff the zone has
        // ≥1 visible module), so an emptied zone auto-disappears (AD-10 single source of truth).
        void setZoneVisible (Zone zone, bool visible);
        bool isModuleVisible (const juce::String& id) const;
        // The modules a layer does not show (an instrument module: not shown at all).
        juce::StringArray hiddenModuleIds (bool layerB) const;

        // Set the full module order + zone assignment from the customization list (Story 4.2):
        // `ordered` is every module id paired with its target zone, in the desired list order;
        // within-zone position becomes the running index. Visibility is unchanged.
        void applyLayoutOrder (const std::vector<std::pair<juce::String, Zone>>& ordered);

        // --- Persistence + reset (Story 4.3, AD-11) -----------------------------------
        // The custom layout persists as ONE string property on apvts.state (`kLayoutStateProp`,
        // JSON of layoutToVar). PresetIO mirrors it into the `.synthy` "RackLayout" field;
        // getStateInformation carries it in the DAW state for free. Default layout ⇒ no property.
        // Restore the DEFAULT layout — the player's own, from %AppData%\JASS\RackLayout.json
        // (maintainer 2026-10-03: which modules the stock rack shows must be editable without a
        // compiler); the descriptor flags only seed that file on first run. Touches NO knob. A
        // module that is ON stays visible whatever the file says ("on ⇒ visible" is the first
        // rule) — so to keep a module out of the stock rack, Init must leave it off (MOD MATRIX).
        // `unfold`: the player's Reset layout opens every zone; the start without a LiveState runs
        // the same reset and leaves the folds (an installation setting, 7.8).
        void resetLayout (bool unfold = true);

        // --- The default layout as data (2026-10-03) ----------------------------------
        // The descriptor defaults captured at build are the SEED. The editor hands in the file's
        // entries (merged by id over the seed: a module the file does not know keeps its
        // descriptor default, an id the rack does not know is ignored), and asks for the full
        // list back to write the seed file. "Save as default" adopts the current rack as the
        // default and reports it, so the editor can write the file.
        juce::var defaultLayoutToVar() const;
        void setDefaultLayout (const juce::var& fileEntries);
        // The SEED reads A to Z within each zone (maintainer 2026-12-30: 'A-Z as the factory
        // state only'). Called once after the modules were added and before the file is merged:
        // an installation without a RackLayout.json starts by name, a module the file does not
        // know stands at its place by name, and a player's own saved default wins as before.
        void seedOrderByName();
        void adoptCurrentAsDefault();
        std::function<void(const juce::var&)> onDefaultLayoutChanged;

        // The header's RESET (maintainer's model, 2026-10-03): "RESET = every module's own ↺ at
        // once", and nothing else — the rack's layout is the MODULES menu's business. Runs each
        // frame's doReset (hidden ones too, so Init is Init), then reveals what is now switched
        // on (an Init oscillator a preset had hidden must come back, or Init would be silent) and
        // re-enforces hidden ⇒ silent. The caller sets the params to default first
        // (processor.resetToDefault) — this adds the per-module extras on top.
        void resetAllModules();
        // A double-click on MODULES (maintainer 2026-12-28): hide every module that is switched
        // off - what a preset load does by itself (hideUnusedModules, the same exemptions: MASTER
        // BUS, INPUT, the displays), on the player's word. No sound changes: off is off.
        // A zone that then shows no module in this view (its band stands for the other layer's
        // modules, with their room) is folded to its band - the rack is as high as what is left.
        void hideInactiveModules();
        // Story 7.6: Shift held ⇒ every module's ↺ shows "factory" (the editor polls Shift).
        void showFactoryReset (bool factory);
        // re-apply the persisted layout from apvts.state. `presetLoad` = an explicit preset load
        // (not the start-up LiveState restore): the rack then shows exactly the patch — modules
        // the preset leaves switched off are hidden (hideUnusedModules).
        void reloadLayoutFromState (bool presetLoad = false);

        // Invariant guard: a HIDDEN module must never be audible. Forces every hidden module's
        // enableParam off. Call after any path that may re-enable params under a stale layout
        // (header RESET/RANDOM, preset load) so nothing plays invisibly.
        void enforceHiddenDisabled();
        // In a DAW the editor never WRITES enables on its own account (2026-10-20): a window the host
        // opens before it hands the project state over would switch the restored modules off, and
        // every such write reaches the host as an edit it queues and re-applies. "On => visible"
        // (revealEnabledModules) still runs; what it never hides, enforceHiddenDisabled never silences.
        // A module whose descriptor says lockedWhenHosted (MASTER, AD-13) is locked here.
        void setHosted (bool h)
        {
            hosted = h;
            if (h)
                for (auto* f : frames)
                    if (f->lockedWhenHosted()) f->lockForHost();
        }

        static constexpr const char* kLayoutStateProp = "rackLayout";

        // Menu data: the modules of a zone in placement order, with title + visibility.
        struct ModuleInfo { juce::String id, title; bool visible; bool alignRight; };
        std::vector<ModuleInfo> modulesInZone (Zone zone) const;
        const std::vector<Zone>& zones() const noexcept { return zoneOrder; }
        static juce::String zoneName (Zone zone);
        // Help-resource slug for a zone's info icon (e.g. Generators -> "zone-generators").
        static juce::String zoneHelpId (Zone zone);

        // --- Zone-header standard controls (mirror the per-module enable/reset/info) -----
        // ENABLE = group bypass: toggle the enable param of every VISIBLE enable-capable
        // module in the zone (they stay visible, just dimmed). Does NOT touch visibility, so
        // it is distinct from the MODULES-panel show/hide. Hidden modules are left off
        // (invariant: a hidden module is never audible).
        void setZoneEnabled (Zone zone, bool enabled);
        // RESET = restore this group's DEFAULT module selection: every module whose factory
        // zone is `zone` gets its default {zone, position, visible} back (re-packs, persists,
        // enforces hidden⇒silent). Does not change any audio param value.
        void resetZone (Zone zone);

        // Called when a zone header's info icon is clicked (carries the zone) so the editor
        // can show the shared HelpPanel with the group's help text.
        std::function<void(Zone)> onZoneHelp;
        // Keep the zone-header enable toggles in sync with the live enable params (called by
        // the editor's timer, since individual module toggles change the params behind us).
        void syncZoneHeaderToggles();
        // The zone's info icon component (anchor for the help panel; nullptr if that zone has
        // no help). Lets the editor place the shared HelpPanel right next to the clicked icon.
        juce::Component* zoneInfoButton (Zone zone);

        // Override the FACTORY enable value for one enable-param, for those params whose raw
        // APVTS default does NOT equal the shipped Init state — currently only oscOn(1..3),
        // which resetToDefault() turns on explicitly (their declared default is 0 for preset
        // compatibility). resetZone() uses these when restoring a group's default enable state
        // so it reproduces the factory patch instead of silencing everything.
        void setFactoryEnableDefault (const juce::String& enableParamId, float normValue);

        // Called after any layout mutation (show/hide) so the editor can re-fit height.
        std::function<void()> onLayoutChanged;
        // Maintainer 2026-12-28: a zone is as high as what it shows NOW - no room is kept for the
        // other layer's view or for a display unfolded. So a click on a display's fold and a
        // switch of the view A / B / A+B can change the rack's height; they report here (no
        // layout changed), and the window follows the rack both ways - empty room under KEYBOARD
        // was the maintainer's fault report against a window that only grew.
        std::function<void()> onHeightChanged;
        // Story 7.7: the player has just made this module visible (MODULES panel) - after the layout
        // and after onLayoutChanged, so the editor can roll the new frame into sight.
        std::function<void (const juce::String& id)> onModuleRevealed;

        // Called when a module's header info icon is clicked (Story 6.1); carries the module
        // id so the editor can resolve title + help text and show the shared HelpPanel.
        std::function<void(const juce::String& id)> onModuleHelp;

        // --- Story 22.5: the hardware knobs follow the selected module ----------------------
        // A frame is named by its layout-entry id (the layer-A id) plus the layer of the frame —
        // the key the processor's selection uses. The rack only reports: a touch, and what it
        // shows; which module is selected (and whether a touch selects at all) is decided by the
        // processor, and the editor hands the result back for the marker.
        // `titleBar`: the press was on the frame's title bar, not on one of its controls.
        std::function<void(const juce::String& entryId, bool layerB, bool titleBar)> onModuleTouched;
        // Fired at the end of every applied layout: the set of frames on screen may have changed
        // (show / hide, view A / B / A+B, a frame swap inside A+B, a resize).
        std::function<void()> onShownFramesChanged;
        struct ShownFrame { juce::String entryId; bool layerB = false; ModuleFrame* frame = nullptr; };
        // The frames on screen in reading order: top to bottom, left to right.
        std::vector<ShownFrame> shownFramesInReadingOrder() const;
        // 22.23: the frames the VIEW hides although their own layer shows them (view A: B's modules;
        // view B: A's) - a pinned keyboard's mark stays on them. Not those hidden in their own layer.
        std::vector<ShownFrame> viewHiddenFrames() const;
        // Mark the selected frames (outline, bank text, knob numbers on the controls of bank
        // `bank`), unmark every other. 22.23: one mark per layer - [0] A's, [1] B's; `shown` false
        // = not drawn. `frameB` names the frame it sits on (entryId + layer), whatever its own layer.
        struct ControllerMark { bool shown = false; juce::String entryId; bool frameB = false; juce::String bankText; int bank = 0; };
        void setControllerMarks (const ControllerMark& a, const ControllerMark& b);

        // JASS_Render --selftest only (Story 9.6, Stage C): the zone header bands of the last applied
        // layout, top to bottom - a zone's modules lie between its band and the next one.
        std::vector<juce::Rectangle<int>> zoneBandsForTest() const
        {
            std::vector<juce::Rectangle<int>> out;
            for (const auto& z : zoneBands) out.push_back (z.bounds);
            return out;
        }

        // Total stacked height the current population needs at `width`, in the view and with the
        // displays as they are now (2026-12-28; until then every zone kept the room of the tallest
        // view and of every display unfolded, which stood empty in the rack).
        int preferredHeight (int width) const;

        // Does this module only draw (see ModuleDescriptor::visualOnly)? Such a module may be
        // hidden for good: it is exempt from the worst-case measurement and from auto-reveal.
        bool isVisualOnly (const juce::String& id) const;

        // --- fixed grid constants (frozen from the mockup; AC4) ---
        static constexpr int kDefaultCols = 30;   // fine proportional grid (12 → 24 → 30); a pure
                                                  // layout raster, independent of knob size.
                                                  // Story 7.3 widened 24 → 30 together with the
                                                  // design width 1520 → 1920: that keeps the column
                                                  // at ~53 px, so every module keeps its physical
                                                  // size, but six more columns per row pack the
                                                  // rack two rows shorter. Height was the scarce
                                                  // dimension; width was idle. MEASURED:
                                                  // 1980 px → 1608 px.
        static constexpr int kGutter      = 10;   // uniform gutter between cells
        static constexpr int kHu          = 21;   // one QUARTER rack unit (Story 7.4). The raster was
                                                  // a whole 114 px row — sized so a 1-unit body fits
                                                  // name caption + 46 px knob + value box — which made
                                                  // every height a multiple of it: a module needing a
                                                  // little more than one row had to take two, and the
                                                  // second row arrived with the header height built in
                                                  // again. n quarters are n*21 + (n-1)*10 px, so 4 is
                                                  // still exactly 114 and 8 exactly 238 (nothing moved),
                                                  // while 5 = 145 and 6 = 176 exist now.
        static constexpr int kZoneHeaderH = 28;   // full-width zone separator band
        static constexpr int kZoneLabelW  = 172;  // reserved width for the zone title before its
                                                  // header controls (>= widest label at 15pt bold)
        static constexpr int kPad         = 8;    // inner padding around the grid

        // Fan ModuleFrame::refreshNamedReadouts out to every frame: value boxes that depend on
        // EDITOR state (STEP SEQ note names follow the keyboard octave) re-text in one call.
        void refreshNamedReadouts() { for (auto* f : frames) f->refreshNamedReadouts(); }

    private:
        struct Placed
        {
            juce::String id;           // stable module id (RackLayout key, AD-10)
            ModuleFrame* frame = nullptr;
            int cols = 1, units = 1;   // footprint from the size class
            bool alignRight = false;   // pack right within the zone row (from the descriptor)
        };
        // AD-10: the ordered, editable placement model — the single source of truth for
        // WHERE each module sits. `layout()` walks this (per zone, by position, visible only)
        // instead of raw insertion order. In Story 4.1 `visible` is always true (show/hide is
        // Story 4.3) and persistence is Story 4.2 — this is the plumbing those build on.
        struct RackLayoutEntry
        {
            juce::String id;
            Zone zone {};
            int  position = 0;      // within-zone order
            bool visible  = true;
            bool alignRight = false;// pack right within the zone row (user-editable; persisted)
            // 21.6 review (maintainer 2026-11-19): visibility PER LAYER for a patch module — the
            // rack shows what is on in the layer being edited, not in "A or B". Zone and order stay
            // one layout. `visible` is layer A's (and an instrument module's only) value.
            bool visibleB = true;
        };
        struct ZoneBand { juce::String text; ModuleType tag; juce::Rectangle<int> bounds;
                          int lineStartX = 0; int lineEndX = 0; };

        // One set of standard controls per zone header (built once for every zone in
        // zoneOrder). enable = group bypass (manual toggle, no APVTS attachment — its state
        // is derived from the members and refreshed by syncZoneHeaderToggles); reset = restore
        // the group's default module selection; info = zone help (created only when a help
        // resource exists for the zone). Positioned/hidden by layout() per shown zone.
        struct ZoneHeaderControls
        {
            Zone zone {};
            std::unique_ptr<juce::ToggleButton> enableBtn;
            std::unique_ptr<IconButton>         resetBtn;
            std::unique_ptr<IconButton>         infoBtn;
            std::unique_ptr<juce::Button>       foldBtn;    // 7.8: chevron + zone title
            std::unique_ptr<juce::Label>        countLbl;   // 7.8: '7 modules' on a folded band
            // "Mute with memory": when the group is bypassed we stash each member's enable value
            // here, so re-enabling restores exactly the members that were on (empty => not
            // bypassed / nothing remembered; enable then falls back to turning the group on).
            std::map<juce::String, float> bypassSnapshot;
        };
        std::vector<ZoneHeaderControls> zoneHeaders;   // one per zone in zoneOrder
        std::map<juce::String, float> factoryEnableByParam;   // enable-param id -> factory (Init) value
        void buildZoneHeaders();                       // create the controls (constructor)
        ZoneHeaderControls* zoneHeaderFor (Zone zone); // lookup (nullptr if none)
        // Count VISIBLE enable-capable modules in a zone and how many are currently ON.
        void zoneEnableCounts (Zone zone, int& enableable, int& on) const;

        // footprint/frame lookup by id (nullptr if unknown)
        const Placed* placedById (const juce::String& id) const;
        // A frame folded or unfolded its display (16.2): re-read its footprint in `list` (placed or
        // placedB) and re-pack live - the rows below shift, the window stays.
        void footprintChanged (std::vector<Placed>& list, ModuleFrame* f);

        // The ONE packing path (row-major first-fit, never overlaps). When apply is
        // true it sets frame bounds + zone-header bands; either way it returns the
        // total height consumed. Isolated here so it can later be swapped for a
        // different strategy (e.g. dense-fill) without touching the call sites.
        int layout (int width, bool apply);

        juce::AudioProcessorValueTreeState& apvts;
        bool hosted = false;                       // see setHosted
        const int cols;                            // columns this rack instance packs into
        std::vector<Zone> zoneOrder;               // zones rendered, top→bottom
        SynthyLookAndFeel lnf;                     // the single shared look (AD-7)
        // Re-pack in place (reads the model) + repaint; used after a visibility change.
        void relayout();

        // Couple visibility → enable on an INTERACTIVE toggle (Story 4.2): hide ⇒ disable,
        // show ⇒ restore the module's FACTORY-DEFAULT enable state (not force-on — e.g. CROSS MOD
        // defaults to disabled). Writes the module's enableParam if it has one. NOT used on
        // load/reset (there visibility + enables are restored independently).
        void driveEnable (const juce::String& id, bool show);             // the layer being edited
        void driveEnableLayer (const juce::String& id, bool layerB, bool show);
        // Per-layer visibility (21.6 review): does the module have a B frame, is it shown in a
        // layer / in the layer being edited, and the flag to write for a layer.
        bool hasLayerB (const juce::String& id) const;
        bool shownIn (const RackLayoutEntry& e, bool layerB) const;
        bool shown (const RackLayoutEntry& e) const
        { return viewBoth ? (shownIn (e, false) || shownIn (e, true)) : shownIn (e, layerFocusB); }
        bool& visFlag (RackLayoutEntry& e, bool layerB) const { return (layerB && hasLayerB (e.id)) ? e.visibleB : e.visible; }
        const Placed* placedIn (const juce::String& id, bool layerB) const;
        // The layers the current view acts on for a module: the edited layer, or in A+B both
        // (B only where the module has a B frame). Show/hide and the zone controls loop over these.
        std::vector<bool> viewLayers (const juce::String& id) const;
        // The frames behind a shown entry that the zone controls act on: in A+B each layer's frame
        // where the module is shown in that layer; otherwise the one on screen.
        std::vector<const Placed*> framesInView (const RackLayoutEntry& e) const;

        // Preset-load reconciliation (complement of enforceHiddenDisabled): a module the loaded
        // preset left ENABLED must be visible — you can't play through a module you can't see, and
        // a preset that uses a default-hidden module (e.g. COMPRESSOR) has no custom layout. Marks
        // such modules visible WITHOUT touching their enable. Returns true if anything changed.
        bool revealEnabledModules();

        // The other direction, on an explicit preset load only (maintainer 2026-10-02): a module
        // the preset leaves switched OFF is hidden, so the rack shows the patch and nothing else.
        // Exempt: the MASTER BUS and INPUT zones (infrastructure, not patch) and visual-only
        // displays (whether the scope is up is the player's call, no preset's). Returns true if
        // anything changed.
        bool hideUnusedModules();

        // --- Layout persistence helpers (Story 4.3) ---
        // One item of persisted layout data in either shape (grouped object or legacy array);
        // a void field means "not in the data" and leaves the entry's current value alone.
        struct LayoutItem { juce::String id, zone; juce::var pos, vis, alignR, visB; };
        juce::var entriesToVar (const std::vector<RackLayoutEntry>& entries) const;   // → {"ZONE": [{id,vis,alignR}, …], …} in render order
        static void forEachLayoutItem (const juce::var& v, const std::function<void (const LayoutItem&)>& fn);
        static void mergeLayoutItem (std::vector<RackLayoutEntry>& into, const LayoutItem& it);   // by id; unknown ids ignored
        juce::var layoutToVar() const;                  // model → JSON var
        void applyLayoutVar (const juce::var& v);       // JSON var → model (by id), then re-pack (no enable coupling)
        void splitLegacyVisibility (const std::vector<juce::String>& ids);   // pre-2026-11-19 data: one flag → per layer
        bool isDefaultLayout() const;                   // model == captured defaults?
        void writeLayoutToState();                      // persist to apvts.state (or clear when default)
        static Zone zoneFromName (const juce::String& name);   // inverse of zoneName

        juce::OwnedArray<ModuleFrame> frames;
        std::vector<Placed> placed;                // id -> frame + footprint (build order)
        std::vector<Placed> placedB;               // 21.6: layer A id -> layer B's frame (patch modules)
        bool layerFocusB = false;                  // view B
        bool viewBoth    = false;                  // view A+B (layerFocusB is then false)
        std::map<juce::String, bool> bothPick;     // A+B: the player's A | B choice per module (true = B)
        // A+B: which layer's frame the view shows for an entry — B's where only B shows it; where
        // both do, the player's A | B choice, else the layer the module is ON in (A when both or
        // neither are): an A frame that is off while B's plays showed a greyed module with no
        // rings (maintainer 2026-11-23).
        bool viewFrameIsB (const RackLayoutEntry& e) const
        {
            const bool a = shownIn (e, false), b = hasLayerB (e.id) && shownIn (e, true);
            if (! b) return false;
            if (! a) return true;
            if (auto it = bothPick.find (e.id); it != bothPick.end()) return it->second;
            return ! enabledIn (e.id, false) && enabledIn (e.id, true);
        }
        bool enabledIn (const juce::String& id, bool layerB) const;   // the layer's enable param (no enable = on)
        std::vector<char> lastViewPicks;           // A+B: the frame picks of the last layout (re-pack on a change)
        std::vector<char> currentViewPicks() const;
        void wireLayerSwitch (ModuleFrame& f, const juce::String& id);
        std::vector<juce::String> pinnedIds;       // descriptor pinnedOnReset (LAYERS)
        std::map<juce::String, std::vector<juce::String>> showsWith;   // descriptor showsWith (GRAIN -> SAMPLER)
        // Pinned modules visible in `entries` — returns true if anything changed.
        bool showPinned (std::vector<RackLayoutEntry>& entries) const;
        // Both layers' frames of a module (B's only where one exists).
        std::vector<const Placed*> allLayersById (const juce::String& id) const;
        std::vector<RackLayoutEntry> layoutModel;  // AD-10 single source of truth for placement
        std::vector<RackLayoutEntry> defaultLayout;// descriptor defaults, captured at build (for reset + isDefault)
        std::vector<ZoneBand> zoneBands;           // computed in layout(), drawn in paint()

        // 7.8
        std::set<Zone> foldWish;                   // the zones the player folded
        bool inputFoldable = true;                 // INPUT's wish shows only with a keyboard device
        bool german        = false;
        // What is shown, per layer and zone - 'newly shown in a folded zone' is measured against it.
        std::set<juce::String> shownKeys() const;
        bool unfoldNewlyShown (const std::set<juce::String>& before);   // true: a wish was dropped (re-pack + report)
        int  shownCountIn (Zone zone) const;       // the zone's modules in this view

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Rack)
    };
}
