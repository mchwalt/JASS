#pragma once
#include "ModuleSpec.h"

// CHORUS. Values verbatim from Parameters.h.
namespace Modules
{
    inline ModuleSpec chorus()
    {
        ModuleSpec m;
        m.layered = true;   // AD-16: part of the patch — exists for layer A and (prefix b) layer B
        m.id = "chorus"; m.title = "CHORUS"; m.persistObject = "Chorus"; m.enableParamId = "chorusOn";
        m.defaultVisible = false;   // hidden until switched on: the stock rack is the Init set (maintainer 2026-10-03)
        m.type = rack::ModuleType::Processor; m.zone = rack::Zone::Processing; m.size = rack::SizeClass::W4H1;   // W3 until Story 9.6: in A+B the A | B pair squeezed or cut the title
        m.params = {
            { "chorusOn",    "Enabled", "",      ParamSpec::Kind::Bool },
            { "chorusRate",  "Rate",    "RATE",  ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.1f, 5.0f, 0.01f),      1.5f, {}, {}, LFOTarget::ChorusRate },
            { "chorusDepth", "Depth",   "DEPTH", ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.001f, 0.02f, 0.001f), 0.005f, {}, {}, LFOTarget::ChorusDepth },
            { "chorusMix",   "Mix",     "MIX",   ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 1.0f, 0.01f),      0.5f, {}, {}, LFOTarget::ChorusMix },
        };
        return m;
    }
}
