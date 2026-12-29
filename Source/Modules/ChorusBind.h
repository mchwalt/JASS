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
//
// The A+B view (review 2026-12-29): linked editing would drag B's three knobs along by the distance
// A's travelled, and B's own memory would never be asked. So TYPE is not mirrored (PluginProcessor:
// parameterChanged) - the pick on A's frame switches B here, with B's own memory, and puts B's
// knobs where B's swap says, not where the link pushed them.
namespace chorusBind
{
    inline juce::Identifier memoryKey (const juce::String& layerPrefix) { return juce::Identifier ("chorusOtherType" + layerPrefix); }

    struct Layer { juce::String typeId; juce::StringArray knobs; juce::Identifier key; };

    inline std::vector<float> read (juce::AudioProcessorValueTreeState& a, const Layer& l)
    {
        std::vector<float> v;
        for (const auto& id : l.knobs)
            if (auto* p = a.getParameter (id)) v.push_back (p->getValue()); else v.push_back (0.0f);
        return v;
    }
    inline void write (juce::AudioProcessorValueTreeState& a, const Layer& l, const std::vector<float>& v)
    {
        for (int i = 0; i < l.knobs.size(); ++i)
            if (auto* p = a.getParameter (l.knobs[i]))
                p->setValueNotifyingHost (v[(size_t) i]);
    }
    // The layer now plays `picked`: `now` (its three knobs as they stood, 0..1) is put away for the
    // type left, and the picked type's come back - the factory setting when none were put away.
    inline void swap (juce::AudioProcessorValueTreeState& a, const Layer& l, int picked, const std::vector<float>& now)
    {
        // "<type>|<rate>|<depth>|<mix>": the settings of the type NOT playing.
        juce::StringArray kept;
        kept.addTokens (a.state.getProperty (l.key).toString(), "|", {});
        juce::String put (picked == 0 ? 1 : 0);
        for (const float v : now) put << "|" << juce::String (v, 9);
        const bool known = kept.size() == 1 + l.knobs.size() && kept[0].getIntValue() == picked;
        std::vector<float> back;
        for (int i = 0; i < l.knobs.size(); ++i)
        {
            auto* p = a.getParameter (l.knobs[i]);
            back.push_back (known ? kept[i + 1].getFloatValue() : (p != nullptr ? p->getDefaultValue() : 0.0f));
        }
        write (a, l, back);
        a.state.setProperty (l.key, put, nullptr);
    }
}

void Modules::bindChorus (rack::ModuleDescriptor& d, ModuleHost& host)
{
    namespace P = Parameters::ID;
    auto* apvts = &host.apvts();
    auto layer = [&host] (bool own)
    {
        auto idOf = [&host, own] (const char* id) { return own ? host.id (id) : host.otherId (id); };
        return chorusBind::Layer { idOf (P::chorusType), { idOf (P::chorusRate), idOf (P::chorusDepth), idOf (P::chorusMix) },
                                   chorusBind::memoryKey (own ? host.layerPrefix() : host.otherLayerPrefix()) };
    };
    const auto own = layer (true), other = layer (false);
    const bool isA = host.layerPrefix().isEmpty();
    for (auto& el : d.body)
        if (auto* c = std::get_if<rack::Combo> (&el); c != nullptr && c->paramId == own.typeId)
        {
            c->indexIsValue = true;   // the hook travels on this path; index == value for a Choice
            c->onUserSelect = [apvts, own, other, isA] (int picked)
            {
                const auto* focus = apvts->getRawParameterValue (Parameters::ID::layerFocus);
                const bool both = isA && focus != nullptr && juce::roundToInt (focus->load()) == 2;   // the A+B view
                const auto otherNow = chorusBind::read (*apvts, other);
                const auto* otherType = apvts->getRawParameterValue (other.typeId);
                const bool otherSwitches = both && otherType != nullptr && juce::roundToInt (otherType->load()) != picked;
                chorusBind::swap (*apvts, own, picked, chorusBind::read (*apvts, own));   // in A+B the link drags B's knobs along ...
                if (! both)
                    return;
                if (otherSwitches)
                {
                    if (auto* p = apvts->getParameter (other.typeId))
                        p->setValueNotifyingHost (p->convertTo0to1 ((float) picked));
                    chorusBind::swap (*apvts, other, picked, otherNow);   // ... B's own swap puts them right
                }
                else
                    chorusBind::write (*apvts, other, otherNow);          // B already played this type: its knobs stay
            };
        }
}
