#pragma once
#include "BindTools.h"

// CHORUS (21.18): picking TYPE sets MIX. The string machine is the wet signal alone, a chorus is
// half and half - so a pick of Ensemble puts MIX at 1 and a pick of Chorus back at its default
// (maintainer 2026-12-28: one click must give the sound of the listening file). A user gesture
// only, as SAMPLER's SET rule: a preset load, a DAW's automation and RESET leave MIX alone.
void Modules::bindChorus (rack::ModuleDescriptor& d, ModuleHost& host)
{
    namespace P = Parameters::ID;
    auto* apvts = &host.apvts();
    const juce::String typeId = host.id (P::chorusType), mixId = host.id (P::chorusMix);
    for (auto& el : d.body)
        if (auto* c = std::get_if<rack::Combo> (&el); c != nullptr && c->paramId == typeId)
        {
            c->indexIsValue = true;   // the hook travels on this path; index == value for a Choice
            c->onUserSelect = [apvts, mixId] (int type)
            {
                if (auto* mix = apvts->getParameter (mixId))
                    mix->setValueNotifyingHost (type == (int) ChorusType::Ensemble ? 1.0f : mix->getDefaultValue());
            };
        }
}
