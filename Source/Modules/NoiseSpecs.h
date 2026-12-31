#pragma once
#include "ModuleSpec.h"

// NOISE — White/Pink/Brown/Blue noise. Values verbatim from Parameters.h.
namespace Modules
{
    inline ModuleSpec noise()
    {
        ModuleSpec m;
        m.layered = true;   // AD-16: part of the patch — exists for layer A and (prefix b) layer B
        m.id = "noise"; m.title = "NOISE"; m.persistObject = "Noise"; m.enableParamId = "noiseOn";
        m.defaultVisible = false;   // hidden until switched on: the stock rack is the Init set (maintainer 2026-10-03)
        m.type = rack::ModuleType::Generator; m.zone = rack::Zone::Generators; m.size = rack::SizeClass::W4H1;
        m.params = {
            { "noiseOn",   "Enabled", "",    ParamSpec::Kind::Bool },
            keepsOrder ({ "noiseType", "Type",    "TYPE", ParamSpec::Kind::Choice, {}, 0.0f, { "White", "Pink", "Brown", "Blue" } }),
            { "noiseAmp",  "Amount",  "AMP",  ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 1.0f, 0.01f), 0.5f, {}, {}, LFOTarget::NoiseLevel },
            { "noisePan",  "Pan",     "PAN",  ParamSpec::Kind::Float, juce::NormalisableRange<float> (-1.0f, 1.0f, 0.01f), 0.0f, {}, {}, LFOTarget::NoisePan },   // Epic 10: stereo placement + auto-pan target
        };
        return m;
    }
}
