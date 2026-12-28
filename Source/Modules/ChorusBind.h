#pragma once
#include "BindTools.h"

// CHORUS (21.18): each TYPE has its own RATE, DEPTH and MIX. The two types do not sound alike at
// the same settings - an Ensemble's settings can make a cruel Chorus (maintainer 2026-12-28) - so
// a pick of TYPE puts the type left behind away with its three values and brings back what the
// picked type had last; the first time that is the factory setting.
// A user gesture only, as SAMPLER's SET rule: a preset, a DAW's automation and RESET are snapshots
// and move nothing else. What is put away lives on the state tree (so it travels in a DAW project)
// and is forgotten by a preset load (PresetIO::applyVar): after it the other type starts at the
// factory setting.
namespace chorusBind
{
    inline juce::Identifier memoryKey (const juce::String& layerPrefix) { return juce::Identifier ("chorusOtherType" + layerPrefix); }
}

void Modules::bindChorus (rack::ModuleDescriptor& d, ModuleHost& host)
{
    namespace P = Parameters::ID;
    auto* apvts = &host.apvts();
    const juce::String typeId = host.id (P::chorusType);
    const juce::StringArray knobs { host.id (P::chorusRate), host.id (P::chorusDepth), host.id (P::chorusMix) };
    const auto key = chorusBind::memoryKey (host.layerPrefix());
    for (auto& el : d.body)
        if (auto* c = std::get_if<rack::Combo> (&el); c != nullptr && c->paramId == typeId)
        {
            c->indexIsValue = true;   // the hook travels on this path; index == value for a Choice
            c->onUserSelect = [apvts, knobs, key] (int picked)
            {
                // "<type>|<rate>|<depth>|<mix>", the three as 0..1: the settings of the type NOT playing.
                juce::StringArray kept;
                kept.addTokens (apvts->state.getProperty (key).toString(), "|", {});
                const int left = picked == 0 ? 1 : 0;
                juce::String put (left);
                for (const auto& id : knobs)
                    if (auto* p = apvts->getParameter (id))
                        put << "|" << juce::String (p->getValue(), 9);
                const bool known = kept.size() == 1 + knobs.size() && kept[0].getIntValue() == picked;
                for (int i = 0; i < knobs.size(); ++i)
                    if (auto* p = apvts->getParameter (knobs[i]))
                        p->setValueNotifyingHost (known ? kept[i + 1].getFloatValue() : p->getDefaultValue());
                apvts->state.setProperty (key, put, nullptr);
            };
        }
}
