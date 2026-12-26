#pragma once
#include "ModuleSpec.h"

// STRING - KARPLUS — plucked-string model. The PLUCK Action button is injected by the editor at
// the FRONT of the body (it captures the processor). The eye gets FREQ, DAMP, STR, AMP, PAN (bodyOrder).
namespace Modules
{
    void bindKarplus (rack::ModuleDescriptor&, ModuleHost&);   // KarplusBind.h

    inline ModuleSpec string()
    {
        ModuleSpec m;
        m.layered = true;   // AD-16: part of the patch — exists for layer A and (prefix b) layer B
        m.id = "stringkarplus"; m.title = "STRING - KARPLUS"; m.persistObject = "Karplus"; m.enableParamId = "karplusOn";
        m.type = rack::ModuleType::Generator; m.zone = rack::Zone::Generators; m.size = rack::SizeClass::W8H1;   // PLUCK + 5 knobs
        m.defaultVisible = false;   // hidden until switched on (2026-10-03)
        m.params = {
            { "karplusOn",      "Enabled",   "",     ParamSpec::Kind::Bool },
            { "karplusFreq",    "Frequency", "FREQ", ParamSpec::Kind::Float, juce::NormalisableRange<float> (20.0f, 2000.0f, 1.0f, 0.3f), 261.63f },
            { "karplusAmp",     "Amplitude", "AMP",  ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 1.0f, 0.01f), 0.5f, {}, {}, LFOTarget::KarplusAmp },
            { "karplusDamping", "Damping",   "DAMP", ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 1.0f, 0.01f), 0.5f, {}, {}, LFOTarget::KarplusDamping },
            { "karplusStretch", "Stretch",   "STR",  ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 1.0f, 0.01f), 0.0f, {}, {}, LFOTarget::KarplusStretch },
            { "karplusPan",     "Pan",       "PAN",  ParamSpec::Kind::Float, juce::NormalisableRange<float> (-1.0f, 1.0f, 0.01f), 0.0f, {}, {}, LFOTarget::KarplusPan },   // Epic 10: stereo placement + auto-pan target
        };
        m.bodyOrder = { "karplusFreq", "karplusDamping", "karplusStretch", "karplusAmp", "karplusPan" };   // AMP, PAN last: the output stage
        m.bind = &bindKarplus;
        return m;
    }
}
