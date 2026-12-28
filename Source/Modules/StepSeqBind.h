#pragma once
#include "BindTools.h"
#include "StepSeqPort.h"

// STEP SEQ (Story 15.1; one per layer, 21.8). The spec gives the 48 step cells of one page and the
// globals; everything here is what data cannot say. The view state - the write cursor, the shown
// page, FOLLOW, the preview - is the module's own (StepSeqPort.h, port->view); the lane is the layer
// this frame belongs to (0 = A, 1 = B), captured by value in every hook.
//  - The step cells are PATTERN cells (AD-14): Knob::patternStep says which step of the shown page a
//    cell shows; the frame binds the knob, the three-state corner switch and the GATE alt row to the
//    figure itself. A cell reads the shown page at CALL time, so cell 7 on page C selects, marks and
//    previews step 103.
//  - A touch selects (the cursor goes there, 15.4 AC7) and sounds the step (15.3), an accented one
//    hot (15.2). The ring marks where writing goes, the dot what is sounding (maintainer 2026-08-11).
//  - The box reads the NOTE, not the semitone count (maintainer 2026-08-18), through the same
//    reference the preview sounds with (15.6); the tooltip adds the MIDI number.
//  - GATE (15.7): the knob's second row - 5..100 % of the step, then TIE and SLIDE - heard at exactly
//    that length while it is turned (2026-10-10).
//  - LEN moves in eights, Shift in single steps (2026-09-02). RATE is greyed under SYNC.
//  - Reset arms writing at step 1 - only while the module is ON (maintainer 2026-10-19): the header
//    RESET fires every module's reset, and after Init the next key must sound the patch.
//  - The pager A-D with FOLLOW (16.3), the running "step/LEN" beside it (2026-09-02), and LOAD MIDI /
//    SAVE MIDI (15.8) - the dialogs are the instrument's.
void Modules::bindStepSeq (rack::ModuleDescriptor& d, ModuleHost& host)
{
    namespace P = Parameters::ID;
    auto* port = host.port<StepSeqPort>();
    jassert (port != nullptr);
    if (port == nullptr) return;
    auto* view = &port->view;
    const int lane = host.layerPrefix().isEmpty() ? 0 : 1;
    if (lane == 0)
        port->moduleId = d.id;   // 15.12: the entry Record asks the rack to show

    d.stepPattern = &port->pattern (lane);
    for (auto& el : d.body)
        if (auto* k = std::get_if<rack::Knob> (&el))
        {
            if (k->patternStep >= 0)
            {
                const int step = k->patternStep + 1;   // 1-based, page A
                auto absStep = [view, step, lane] { return step + view->shownPage (lane) * StepSequencer::kPageSteps; };
                k->audition = [port, view, absStep, lane] (int semis, bool sounding)
                {
                    if (sounding) view->setCursor (lane, absStep() - 1);
                    const bool acc = port->pattern (lane).accent (absStep() - 1);
                    view->audition (lane, semis, sounding, acc);
                };
                k->highlightWhen = [view, absStep, lane] { return view->cursor() == absStep() - 1 && view->cursorLane() == lane; };
                k->playingWhen   = [port, absStep, lane] { return port->playingStep (lane) == absStep() - 1; };
                k->textFromValue = [view, lane] (double v)
                {
                    const int note = juce::jlimit (0, 127, view->pitchReference (lane) + juce::roundToInt (v));
                    return juce::MidiMessage::getMidiNoteName (note, true, true, 4);   // 60 = C4, as everywhere
                };
                k->tooltipFromValue = [view, lane] (double v)
                {
                    const int note = juce::jlimit (0, 127, view->pitchReference (lane) + juce::roundToInt (v));
                    return juce::MidiMessage::getMidiNoteName (note, true, true, 4)
                         + juce::String::fromUTF8 (" \xc2\xb7 ") + juce::String (note);   // the middle dot as UTF-8 escape
                };
                k->altAudition = [port, view, absStep, lane] (int gate, int semis, bool sounding)
                {
                    if (! sounding) return;
                    view->setCursor (lane, absStep() - 1);   // a touch selects, as on the pitch row
                    const bool acc = port->pattern (lane).accent (absStep() - 1);
                    view->auditionGated (lane, semis, acc, gate);
                };
                k->altTextFromValue = [] (double v)
                {
                    const int gv = juce::roundToInt (v);
                    if (gv >= 102) return juce::String ("SLIDE");
                    if (gv == 101) return juce::String ("TIE");
                    return juce::String (gv) + "%";
                };
                k->altValueFromText = [] (const juce::String& t)
                {
                    const auto u = t.trim().toUpperCase();
                    if (u.startsWith ("SL"))  return 102.0;   // "SLIDE" (any spelling attempt)
                    if (u.startsWith ("TIE") || u == "T") return 101.0;
                    return (double) juce::jlimit (5, 100, (int) u.getDoubleValue());
                };
            }
            else if (k->paramId == host.id (P::seqLength))
                k->coarseStep = 8;
        }

    d.onShownChanged = [view, lane] (bool shown) { view->setSeen (lane, shown); };   // 15.10: no cursor out of sight
    d.onReset = [view, lane, on = host.raw (P::seqOn)]
    {
        if (on != nullptr && on->load() >= 0.5f) view->setCursor (lane, 0);
        else if (view->cursorLane() == lane)     view->stopCursor();
    };
    d.altRowTitle = "GATE";
    d.lenMarkerLengthParam = host.id (P::seqLength);   // 16.2: the red line after step LEN

    d.paging.pageCount    = StepSequencer::kMaxSteps / StepSequencer::kPageSteps;
    d.paging.stepsPerPage = StepSequencer::kPageSteps;
    d.paging.getPage      = [view, lane] { return view->shownPage (lane); };
    d.paging.setPage      = [view, lane] (int p) { view->setPage (lane, p, true); };
    d.paging.playingPage  = [view, lane] { return view->playingPage (lane); };
    d.paging.getFollow    = [view, lane] { return view->follow (lane); };
    d.paging.setFollow    = [view, lane] (bool f) { view->setFollow (lane, f); };

    d.headerReadout = [port, view, lane]
    {
        const int s = port->playingStep (lane);
        if (s < 0) return juce::String();
        return juce::String (s + 1) + "/" + juce::String (view->length (lane));
    };
    d.headerReadoutWidest = juce::String (StepSequencer::kMaxSteps) + "/" + juce::String (StepSequencer::kMaxSteps);
    d.headerActions.push_back ({ "LOAD MIDI", "Import a .mid transcription as the figure - Shift: open in the MIDI folder",
                                 [port, lane] { if (port->loadMidi) port->loadMidi (lane); } });
    d.headerActions.push_back ({ "SAVE MIDI", "Export the figure as a .mid file - Shift: open in the MIDI folder",
                                 [port, lane] { if (port->saveMidi) port->saveMidi (lane); } });
    d.chooserKeys = { PresetIO::kStepSeqMidiChooserKey };
    bindTools::greyWhenSynced (d, host, P::seqRate, P::seqSync);
}
