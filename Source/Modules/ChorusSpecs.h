#pragma once
#include "ModuleSpec.h"

// CHORUS. Values verbatim from Parameters.h.
namespace Modules
{
    void bindChorus (rack::ModuleDescriptor&, ModuleHost&);   // ChorusBind.h

    inline ModuleSpec chorus()
    {
        ModuleSpec m;
        m.layered = true;   // AD-16: part of the patch — exists for layer A and (prefix b) layer B
        m.id = "chorus"; m.title = "CHORUS"; m.persistObject = "Chorus"; m.enableParamId = "chorusOn";
        m.defaultVisible = false;   // hidden until switched on: the stock rack is the Init set (maintainer 2026-10-03)
        m.type = rack::ModuleType::Processor; m.zone = rack::Zone::Processing; m.size = rack::SizeClass::W5H1;   // W4 until 21.18: TYPE's 'Ensemble' was squeezed in its box (W3 until Story 9.6: the A | B pair cut the title)
        m.params = {
            { "chorusOn",    "Enabled", "",      ParamSpec::Kind::Bool },
            { "chorusRate",  "Rate",    "RATE",  ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.1f, 5.0f, 0.01f),      1.5f, {}, {}, LFOTarget::ChorusRate },
            { "chorusDepth", "Depth",   "DEPTH", ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.001f, 0.02f, 0.001f), 0.005f, {}, {}, LFOTarget::ChorusDepth },
            { "chorusMix",   "Mix",     "MIX",   ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 1.0f, 0.01f),      0.5f, {}, {}, LFOTarget::ChorusMix },
            // 21.18: appended (the format is append-only); order == enum ChorusType. The default is the
            // Ensemble (maintainer 2026-12-28: 'classes better'); a file from before the key is a Chorus.
            { "chorusType",  "Type",    "TYPE",  ParamSpec::Kind::Choice, {}, 1.0f, { "Chorus", "Ensemble" } },
        };
        m.params.back().absentInFile = 0.0f;
        m.bind = &bindChorus;   // each TYPE keeps its own RATE, DEPTH and MIX
        m.bodyOrder = { "chorusType", "chorusRate", "chorusDepth", "chorusMix" };   // TYPE first, as on PHASER and FILTER
        return m;
    }
}
