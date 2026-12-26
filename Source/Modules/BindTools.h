#pragma once
#include "ModuleSpec.h"
#include "ModuleHost.h"
#include "../Audio/Parameters.h"

// Small helpers for the bind hooks (<Name>Bind.h). A bind addresses a control by its PARAMETER ID,
// never by its position in the body - the display order is data and may change.
namespace Modules::bindTools
{
    inline rack::Knob* knob (rack::ModuleDescriptor& d, const juce::String& paramId)
    {
        for (auto& el : d.body)
            if (auto* k = std::get_if<rack::Knob> (&el); k != nullptr && k->paramId == paramId) return k;
        jassertfalse;   // the spec has no such knob - a typo here would silently leave a rule out
        return nullptr;
    }

    inline rack::Combo* combo (rack::ModuleDescriptor& d, const juce::String& paramId)
    {
        for (auto& el : d.body)
            if (auto* c = std::get_if<rack::Combo> (&el); c != nullptr && c->paramId == paramId) return c;
        jassertfalse;
        return nullptr;
    }

    // The body cell bound to `paramId` (whatever kind the spec gave it), to replace it or insert beside it.
    inline int indexOf (const rack::ModuleDescriptor& d, const juce::String& paramId)
    {
        for (int i = 0; i < (int) d.body.size(); ++i)
        {
            const bool hit = std::visit ([&paramId] (const auto& el)
            {
                if constexpr (requires { el.paramId; }) return el.paramId == paramId;
                else                                    return false;
            }, d.body[(size_t) i]);
            if (hit) return i;
        }
        jassertfalse;
        return -1;
    }

    inline void replace (rack::ModuleDescriptor& d, const juce::String& paramId, rack::BodyElement with)
    {
        if (const int i = indexOf (d, paramId); i >= 0) d.body[(size_t) i] = std::move (with);
    }

    // A free-running knob is meaningless while its module is tempo-synced: SYNC other than "Free"
    // (index 0) means the division decides and the DSP ignores the knob - greyed (user 2026-08-10).
    // Also serves a Bool: GRAIN's DENS under KEY.
    inline void greyWhenSynced (rack::ModuleDescriptor& d, ModuleHost& host, const juce::String& knobParam, const juce::String& syncParam)
    {
        auto* sync = host.raw (syncParam);
        if (auto* k = knob (d, host.id (knobParam)))
            k->activeWhen = [sync] { return sync != nullptr && (int) sync->load() == 0; };
    }
}
