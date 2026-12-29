#pragma once
#include "BindTools.h"
#include "PercPort.h"
#include "../DSP/SampleBank.h"
#include "../Audio/PresetIO.h"   // the pending kit restore a hand pick ends

// PERC (Story 16.1): the drum grid next to the note sequencer. The spec gives LANE, SYNC, RATE, LEN,
// VOL and VEL; everything here is what data cannot say. The view state - the writing ring, the shown
// page, FOLLOW - is the module's own (PercPort.h, port->view).
//  - Row 1 is the step field, a painted component of the module's own (128 switches would be six
//    rack units): nineteen slots wide, the first body element.
//  - Row 2, left-aligned, in the maintainer's order (2026-11-28): KIT · LANE NOTE AMP PAN · SYNC RATE
//    LEN · VOL VEL; spacers at the end keep it at the grid's nineteen slots. The controller follows
//    the same order (22.9): bank 1 is KIT LANE NOTE AMP PAN SYNC RATE, bank 2 LEN VOL.
//  - KIT lists the MAPPED sets only (a single WAV would put one recording on every lane), after
//    "(no kit)": the value is the store index + 1, carried by an explicit value list - a value that
//    quietly follows the list is the oldest bug in this rack. A hand pick ends a preset's pending
//    kit restore, as SET's does.
//  - Eight lanes, ONE NOTE / AMP / PAN group for the lane LANE selects (16.4): the knobs carry lane
//    1's ids and the frame re-points them (rack::LaneKnobs).
//  - NOTE reads out the instrument (2026-08-10): the kit's own name, else the General MIDI drum map,
//    else the note name - with the MIDI number ("Kick · 36", 2026-08-18).
//  - Header: STOP (2026-10-10: hold the pattern while editing), REC (22.10, standalone only), COPY
//    and x2 (2026-08-30), LOAD MIDI / SAVE MIDI (16.5; the dialogs are the instrument's).
//  - Reset clears the beat (the cells are no parameters) and ends the ring; a plain reset brings the
//    beat back as loaded (7.6).
void Modules::bindPerc (rack::ModuleDescriptor& d, ModuleHost& host)
{
    namespace P = Parameters::ID;
    auto* port = host.port<PercPort>();
    jassert (port != nullptr && port->pattern != nullptr);
    if (port == nullptr || port->pattern == nullptr) return;
    auto* view  = &port->view;
    auto* apvts = &host.apvts();
    port->moduleId = d.id;

    auto gridOwned = std::make_unique<PercGrid> (*apvts, *port->pattern,
                                                 [port] { return port->playingStep(); },
                                                 [port] (int lane) { port->auditionLane (lane, 127); },
                                                 [port] { return port->isRecording(); },      // 22.10: REC shown on the grid
                                                 [view] { return view->ring(); },             // 16.6: the writing ring
                                                 [view] (int lane, int step)                  // 16.6: Shift + click sets it
                                                 {
                                                     if (view->grid != nullptr && lane != view->ringLane())
                                                         view->grid->selectLane (lane);
                                                     view->setRing (step);
                                                 });
    auto* grid = static_cast<PercGrid*> (host.own (std::move (gridOwned)));
    view->grid = grid;   // page flips push their window into the grid; the ring reveals its half (null again when the host drops it)

    d.onReset = [port, view] { port->pattern->clear(); view->stopRing(); };
    d.onPresetReset = [port, view]
    {
        if (! port->pattern->restoreBaseline())
            port->pattern->clear();
        view->stopRing();
    };

    // Step pages (16.3): the same A-D + FOLLOW as STEP SEQ. No paged body cells - the grid windows itself.
    d.paging.pageCount    = PercSequencer::kMaxSteps / PercSequencer::kPageSteps;
    d.paging.stepsPerPage = PercSequencer::kPageSteps;
    d.paging.getPage      = [view] { return view->shownPage(); };
    d.paging.setPage      = [view] (int p) { view->setPage (p, true); };
    d.paging.playingPage  = [view] { return view->playingPage(); };
    d.paging.getFollow    = [view] { return view->follow(); };
    d.paging.setFollow    = [view] (bool f) { view->setFollow (f); };

    d.headerActions.push_back ({ "STOP",
                                 "Hold the pattern while you edit (clicks still sound); release = start on step 1",
                                 {}, [port] (bool on) { port->hold (on); },
                                 [port] { return port->isHeld(); } });   // 22.6: a controller's Stop / Play sets it too
    if (! host.hostedByDaw())
        d.headerActions.push_back ({ "REC",
                                     "Record the pads live: the pattern runs, every hit lands on its nearest step (overdub); STOP or REC again ends it",
                                     {}, [view] (bool on) { view->setRecording (on); },
                                     [port] { return port->isRecording(); } });
    d.headerActions.push_back ({ "COPY",
                                 "Copy a step column: click the source, then every target (right-click re-picks)",
                                 {}, [grid] (bool on) { grid->setCopyMode (on); } });
    d.headerActions.push_back ({ "x2",
                                 "Double the pattern: steps 1..LEN repeat behind themselves, LEN doubles",
                                 [view] { view->doublePattern(); }, {} });
    d.headerActions.push_back ({ "LOAD MIDI",
                                 "Load a drum .mid as the beat (notes go to the lanes with that NOTE; the kit stays) - Shift: open in the MIDI folder",
                                 [port] { if (port->loadMidi) port->loadMidi(); } });
    d.headerActions.push_back ({ "SAVE MIDI",
                                 "Save the beat as a drum .mid (channel 10, the lanes' NOTEs) - Shift: open in the MIDI folder",
                                 [port] { if (port->saveMidi) port->saveMidi(); } });
    d.chooserKeys = { PresetIO::kPercMidiChooserKey };

    // KIT: item 0 is "(no kit)", so a fresh PERC points at nothing instead of at whatever sample sits
    // at index 0 (maintainer 2026-08-11).
    rack::Combo kit { P::percKit, "KIT",
                      std::function<juce::StringArray()> ([]
                      {
                          juce::StringArray items { "(no kit)" };
                          const auto& store = SampleBankStore::instance();
                          for (const int i : store.indicesByName (true))   // by name, A to Z
                              if (const auto* s = store.getSet (i))
                                  items.add (s->getName());
                          return items;
                      }) };
    kit.itemValues = []
    {
        juce::Array<int> values { 0 };   // 0 = "(no kit)"
        const auto& store = SampleBankStore::instance();
        for (const int i : store.indicesByName (true))
            values.add (i + 1);          // the parameter stays store index + 1
        return values;
    };
    kit.itemGroups = []   // 12.12: a heading per group that holds a kit; '(no kit)' stands above them
    {
        const auto& store = SampleBankStore::instance();
        juce::StringArray groups { juce::String() };
        groups.addArray (store.groupsOf (store.indicesByName (true)));
        return groups;
    };
    kit.indexIsValue = true;   // ... with itemValues supplying the value per position
    kit.missingText = [apvts]   // 12.8: the kit asked for is not there
    {
        const auto& name = PresetIO::hooks (*apvts).missingFor (P::percKit);
        return name.isEmpty() ? juce::String() : name + " (missing)";
    };
    kit.providerVersion = [] { return SampleBankStore::instance().getNumSets(); };   // kits arrive in the background (12.6)
    kit.onUserSelect = [apvts] (int)
    {
        auto& h = PresetIO::hooks (*apvts);
        h.pendingFor (P::percKit).clear();
        PresetIO::setMissingSet (*apvts, P::percKit, {});   // 12.8: a pick ends 'missing'
        if (h.cancelSamplerSet)
            h.cancelSamplerSet (P::percKit);   // drops the fetch, clears the pending kit
    };

    // The lane knobs, right after LANE.
    auto* laneRaw = host.raw (P::percLane);
    d.laneKnobs.prefixes = { "percNote", "percLevel", "percPan" };
    d.laneKnobs.count    = PercSequencer::kLanes;
    d.laneKnobs.lane     = [laneRaw] { return juce::roundToInt (laneRaw->load()); };
    const int at = bindTools::indexOf (d, P::percLane);
    jassert (at >= 0);   // the lane knobs stand right after LANE: without it there is no place for them
    if (at >= 0)
        d.body.insert (d.body.begin() + at + 1, { rack::BodyElement { rack::Knob { P::percNote (1),  "NOTE" } },
                                                  rack::BodyElement { rack::Knob { P::percLevel (1), "AMP" } },
                                                  rack::BodyElement { rack::Knob { P::percPan (1),   "PAN" } } });
    constexpr int kGridSlots = 19;   // row 1 = the grid; row 2 keeps the same nineteen slots
    d.body.insert (d.body.begin(), { rack::BodyElement { rack::Display { grid, kGridSlots } }, rack::BodyElement { kit } });
    int used = 0;
    for (const auto& el : d.body)
        if (const auto* c = std::get_if<rack::Combo> (&el))     used += juce::jmax (1, c->slots);
        else if (const auto* k = std::get_if<rack::Knob> (&el)) used += juce::jmax (1, k->slots);
        else if (! std::holds_alternative<rack::Display> (el))  used += 1;
    d.body.insert (d.body.end(), (size_t) juce::jmax (0, kGridSlots - used), rack::BodyElement { rack::Caption { {} } });

    for (auto& el : d.body)
        if (auto* k = std::get_if<rack::Knob> (&el))
        {
            if (k->paramId.startsWith ("percNote"))
                k->textFromValue = [kitRaw = host.raw (P::percKit)] (double v)
                {
                    const int kit = static_cast<int> (kitRaw->load()) - 1;   // -1 = '(no kit)': General MIDI names
                    const auto* set = kit >= 0 ? SampleBankStore::instance().getSet (kit) : nullptr;
                    return PercNames::forNote (set, (int) v) + juce::String::fromUTF8 (" \xc2\xb7 ") + juce::String ((int) v);   // the middle dot as UTF-8 escape
                };
            else if (k->paramId == P::percLength)
                k->coarseStep = 8;   // the same LEN feel as STEP SEQ: eights bare, single steps shifted
        }
    bindTools::greyWhenSynced (d, host, P::percRate, P::percSync);
}
