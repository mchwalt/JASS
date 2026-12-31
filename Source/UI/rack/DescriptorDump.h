#pragma once
#include <JuceHeader.h>
#include <typeinfo>
#include "ModuleDescriptor.h"

// Story 2.5, Stage 0: a module descriptor as text - the yardstick for moving every module's body
// out of the editor. What the rack is handed must read the same before and after: the ids are the
// keys of the player's RackLayout.json, the body order is the controller knob numbering (22.5).
// Pure: it reads the descriptor and asks its side-effect-free closures (predicates, read-outs, item
// lists); it never clicks, picks or writes.
namespace rack
{
    inline juce::String dumpDescriptor (const ModuleDescriptor& d)
    {
        juce::String s;
        auto set   = [] (bool b) { return b ? "y" : "-"; };
        auto list  = [] (const juce::StringArray& a) { return "[" + a.joinIntoString ("|") + "]"; };
        auto ids   = [] (const std::vector<juce::String>& v) { juce::StringArray a; for (const auto& x : v) a.add (x); return "[" + a.joinIntoString ("|") + "]"; };
        auto size  = [] (SizeClass c) { const auto sp = sizeClassSpec (c); return juce::String ((int) c) + "(" + juce::String (sp.cols) + "x" + juce::String (sp.heightUnits) + ")"; };
        auto texts = [] (const std::function<juce::String (double)>& f)
        {
            if (! f) return juce::String ("-");
            juce::StringArray a;
            for (double v : { 0.0, 0.05, 0.5, 1.0, 12.0, 60.0, 127.0, 1000.0 }) a.add (f (v));
            return "[" + a.joinIntoString ("|") + "]";
        };

        s << "MODULE " << d.id << (d.layerB ? " (B)" : "") << "\n"
          << "  title='" << d.title << "' help='" << d.helpId << "' type=" << (int) d.type << " zone=" << (int) d.defaultZone
          << " size=" << size (d.sizeClass) << " visible=" << set (d.defaultVisible) << " enable='" << d.enableParam << "'\n"
          << "  pinned=" << set (d.pinnedOnReset) << " alignRight=" << set (d.alignRight) << " visualOnly=" << set (d.visualOnly)
          << " collapse='" << d.collapseTitle << "' collapsed=" << size (d.collapsedSize) << " startCollapsed=" << set (d.startCollapsed)
          << (d.lockedWhenHosted ? " lockedWhenHosted=y" : "")   // printed only when set (Story 2.6)
          << (d.showsWith.empty() ? juce::String() : " showsWith=" + juce::StringArray (d.showsWith.data(), (int) d.showsWith.size()).joinIntoString (","))
          << (d.onShownChanged ? " onShownChanged=y" : "")       // printed only when set (Story 15.10)
          << " altRow='" << d.altRowTitle << "' lenMarker='" << d.lenMarkerStepPrefix << "'/'" << d.lenMarkerLengthParam << "'\n"
          << "  fn: enabledWhen=" << set (d.enabledWhen != nullptr) << (d.enabledWhen ? (d.enabledWhen() ? "(1)" : "(0)") : "")
          << " onReset=" << set (d.onReset != nullptr) << " onPresetReset=" << set (d.onPresetReset != nullptr)
          << " readout=" << set (d.headerReadout != nullptr) << " w=" << d.headerReadoutWidth << " tip='" << d.headerReadoutTooltip << "'"
          << " stepPattern=" << set (d.stepPattern != nullptr) << " resetParams=" << ids (d.resetParams) << "\n"
          << "  paging: pages=" << d.paging.pageCount << " steps=" << d.paging.stepsPerPage << " prefixes=" << ids (d.paging.pagedPrefixes)
          << " fn=" << set (d.paging.getPage != nullptr) << set (d.paging.setPage != nullptr) << set (d.paging.playingPage != nullptr)
          << set (d.paging.getFollow != nullptr) << set (d.paging.setFollow != nullptr) << "\n"
          << "  laneKnobs: prefixes=" << ids (d.laneKnobs.prefixes) << " count=" << d.laneKnobs.count << " fn=" << set (d.laneKnobs.lane != nullptr)
          << "  slotActivity: group=" << d.slotActivity.groupSize << " fn=" << set (d.slotActivity.isActive != nullptr) << "\n";
        for (const auto& h : d.headerActions)
            s << "  headerAction '" << h.title << "' tip='" << h.tooltip << "' fn=" << set (h.onClick != nullptr) << set (h.onToggle != nullptr) << set (h.isOn != nullptr) << "\n";
        if (! d.chooserKeys.empty())
            s << "  chooserKeys: " << ids (d.chooserKeys) << "\n";
        for (const auto& c : d.comboDeps)
            s << "  comboDep watch='" << c.watchParamId << "' refresh='" << c.refreshParamId << "' fn=" << set (c.onWatchChanged != nullptr) << "\n";

        int i = 0;
        for (const auto& el : d.body)
        {
            s << "  [" << juce::String (i++).paddedLeft ('0', 3) << "] ";
            if (auto* k = std::get_if<Knob> (&el))
            {
                s << "Knob '" << k->paramId << "' label='" << k->label << "' ring=" << (int) k->modTarget << " slots=" << k->slots
                  << " coarse=" << k->coarseStep << " fine=" << set (k->alwaysFine) << " step=" << k->patternStep
                  << " toggle='" << k->toggleParamId << "' accent='" << k->accentParamId << "' alt='" << k->altParamId << "'"
                  << " fn: display=" << set (k->toDisplay != nullptr) << set (k->fromDisplay != nullptr)
                  << " active=" << set (k->activeWhen != nullptr) << (k->activeWhen ? (k->activeWhen() ? "(1)" : "(0)") : "")
                  << " fromText=" << set (k->valueFromText != nullptr) << " audition=" << set (k->audition != nullptr)
                  << " highlight=" << set (k->highlightWhen != nullptr) << " playing=" << set (k->playingWhen != nullptr)
                  << " altFn=" << set (k->altTextFromValue != nullptr) << set (k->altValueFromText != nullptr) << set (k->altAudition != nullptr)
                  << " text=" << texts (k->textFromValue) << " tip=" << texts (k->tooltipFromValue);
            }
            else if (auto* c = std::get_if<Combo> (&el))
            {
                s << "Combo '" << c->paramId << "' label='" << c->label << "' slots=" << c->slots << " indexIsValue=" << set (c->indexIsValue)
                  << " noController=" << set (c->noController) << " fn: pick=" << set (c->onUserSelect != nullptr)
                  << " active=" << set (c->activeWhen != nullptr) << (c->activeWhen ? (c->activeWhen() ? "(1)" : "(0)") : "");
                if (auto* items = std::get_if<juce::StringArray> (&c->items)) s << " items=" << list (*items);
                else if (auto* prov = std::get_if<std::function<juce::StringArray()>> (&c->items)) s << " provider=" << (*prov ? list ((*prov)()) : juce::String ("-"));
                if (c->itemValues)
                {
                    juce::StringArray v;
                    for (int x : c->itemValues()) v.add (juce::String (x));
                    s << " values=" << list (v);
                }
                if (c->providerVersion) s << " version=y";   // printed only when set (Story 2.6)
                if (c->itemGroups) s << " groups=" << list (c->itemGroups());   // printed only when set (Story 12.12)
            }
            else if (auto* t = std::get_if<Toggle> (&el))
                s << "Toggle '" << t->paramId << "' label='" << t->label << "'";
            else if (auto* a = std::get_if<Action> (&el))
                s << "Action '" << a->label << "' fn=" << set (a->onClick != nullptr) << " refreshes=" << ids (a->refreshes);
            else if (auto* f = std::get_if<FileAction> (&el))
                s << "FileAction '" << f->label << "' fn=" << set (f->onChoose != nullptr) << " refreshes=" << ids (f->refreshes)
                  << " folder='" << f->startFolder.getFileName() << "' wildcard='" << f->wildcard << "' dir=" << set (f->pickDirectory) << " key='" << f->rememberKey << "' slots=" << f->slots;
            else if (auto* cap = std::get_if<Caption> (&el))
                s << "Caption '" << cap->text << "'";
            else if (auto* disp = std::get_if<Display> (&el))
                s << "Display slots=" << disp->slots << " component=" << (disp->component != nullptr ? juce::String (typeid (*disp->component).name()) : juce::String ("null"));
            s << "\n";
        }
        s << "  countable=" << list (countableParamIds (d)) << "\n";
        return s;
    }

    // The tap: Rack::addModule / addLayerBModule hand every descriptor here before it becomes a frame.
    // Unset (the normal case) it costs one branch. JASS_Render --dump-rack sets it. The standalone has
    // REC and HOLD, which a hosted editor does not build: started with the environment variable
    // JASS_DUMP_RACK=<file>, any JASS appends its descriptors to that file as it builds its rack.
    inline std::function<void (const ModuleDescriptor&)>& descriptorTap()
    {
        static std::function<void (const ModuleDescriptor&)> tap = []() -> std::function<void (const ModuleDescriptor&)>
        {
            const auto path = juce::SystemStats::getEnvironmentVariable ("JASS_DUMP_RACK", {});
            if (path.isEmpty()) return {};
            return [file = juce::File (path)] (const ModuleDescriptor& d) { file.appendText (dumpDescriptor (d) + "\n", false, false, "\n"); };
        }();
        return tap;
    }
}
