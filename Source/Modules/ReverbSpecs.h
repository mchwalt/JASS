#pragma once
#include "ModuleSpec.h"

// REVERB. Values verbatim from Parameters.h (persist keys mirror the PresetIO ReverbRoomSize etc.).
namespace Modules
{
    inline ModuleSpec reverb()
    {
        ModuleSpec m;
        m.layered = true;   // AD-16: part of the patch — exists for layer A and (prefix b) layer B
        m.id = "reverb"; m.title = "REVERB"; m.persistObject = "Reverb"; m.enableParamId = "reverbOn";
        m.defaultVisible = false;   // hidden until switched on: the stock rack is the Init set (maintainer 2026-10-03)
        m.type = rack::ModuleType::Processor; m.zone = rack::Zone::Processing; m.size = rack::SizeClass::W4H1;   // W3 until Story 9.6: in A+B the A | B pair squeezed or cut the title
        m.params = {
            { "reverbOn",   "Enabled",  "",     ParamSpec::Kind::Bool },
            { "reverbRoom", "RoomSize", "ROOM", ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 1.0f, 0.01f), 0.7f, {}, {}, LFOTarget::ReverbRoom },
            { "reverbDamp", "Damping",  "DAMP", ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 1.0f, 0.01f), 0.5f, {}, {}, LFOTarget::ReverbDamp },
            { "reverbMix",  "Mix",      "MIX",  ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 1.0f, 0.01f), 0.3f, {}, {}, LFOTarget::ReverbMix },
        };
        return m;
    }
}
