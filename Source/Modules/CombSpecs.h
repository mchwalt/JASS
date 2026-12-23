#pragma once
#include "ModuleSpec.h"

// COMB — a comb filter tuned to the played note (Story 21.17). It sits before FILTER in the voice.
namespace Modules
{
    inline ModuleSpec comb()
    {
        ModuleSpec m;
        m.layered = true;   // AD-16: part of the patch — exists for layer A and (prefix b) layer B
        m.id = "comb"; m.title = "COMB FILTER"; m.persistObject = "Comb"; m.enableParamId = "combOn";
        m.type = rack::ModuleType::Processor; m.zone = rack::Zone::Processing; m.size = rack::SizeClass::W4H1;
        m.defaultVisible = false;   // hidden until switched on: the stock rack is the Init set
        m.params = {
            { "combOn",   "Enabled",  "",     ParamSpec::Kind::Bool },
            { "combTune", "Tune",     "TUNE", ParamSpec::Kind::Float, juce::NormalisableRange<float> (-12.0f, 48.0f, 0.01f), 0.0f,  {}, {}, LFOTarget::CombTune },
            { "combFb",   "Feedback", "FB",   ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 0.99f, 0.01f),   0.85f, {}, {}, LFOTarget::CombFeedback },
            { "combDamp", "Damp",     "DAMP", ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 1.0f, 0.01f),    0.25f, {}, {}, LFOTarget::CombDamp },
            { "combMix",  "Mix",      "MIX",  ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 1.0f, 0.01f),    1.0f,  {}, {}, LFOTarget::CombMix },
        };
        return m;
    }
}
