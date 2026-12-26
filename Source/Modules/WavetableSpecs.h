#pragma once
#include "ModuleSpec.h"
#include "../DSP/WavetableBank.h"   // WavetableBankStore::MaxBanks for the BANK int range

// WAVETABLE. BANK is an Int param shown as a bank-name combo and LOAD WAV is a file action behind
// it - those two the editor still builds (Story 2.5 moves them here); size, order and rings are true.
namespace Modules
{
    void bindWavetable (rack::ModuleDescriptor&, ModuleHost&);   // WavetableBind.h

    inline ModuleSpec wavetable()
    {
        ModuleSpec m;
        m.layered = true;   // AD-16: part of the patch — exists for layer A and (prefix b) layer B
        m.id = "wavetable"; m.title = "WAVETABLE"; m.persistObject = "Wavetable"; m.enableParamId = "wavetableOn";
        m.type = rack::ModuleType::Generator; m.zone = rack::Zone::Generators; m.size = rack::SizeClass::W10H1;   // BANK + LOAD WAV + 7 knobs
        m.defaultVisible = false;   // hidden until switched on (2026-10-03)
        m.params = {
            { "wavetableOn",        "Enabled",      "",       ParamSpec::Kind::Bool },
            { "wavetableBank",      "BankIndex",    "BANK",   ParamSpec::Kind::Int,   juce::NormalisableRange<float> (0.0f, (float) (WavetableBankStore::MaxBanks - 1), 1.0f), 0.0f },
            { "wavetablePosition",  "Position",     "POS",    ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 1.0f, 0.001f), 0.16f, {}, {}, LFOTarget::WavetablePosition },   // default 0.16: a livelier starting frame than the flat first frame (0.0)
            { "wavetableFreq",      "Frequency",    "FREQ",   ParamSpec::Kind::Float, juce::NormalisableRange<float> (20.0f, 10000.0f, 1.0f, 0.3f), 261.63f, {}, {}, LFOTarget::WavetableFreq },
            { "wavetableAmp",       "Amplitude",    "AMP",    ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 1.0f, 0.01f), 0.5f, {}, {}, LFOTarget::WavetableAmp },
            { "wavetableUniVoices", "UnisonVoices", "VOICES", ParamSpec::Kind::Int,   juce::NormalisableRange<float> (1.0f, 7.0f, 1.0f), 1.0f, {}, {}, LFOTarget::WavetableVoices },
            { "wavetableUniDetune", "UnisonDetune", "DETUNE", ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 1.0f, 0.001f), 0.2f, {}, {}, LFOTarget::WavetableDetune },
            { "wavetablePan",       "Pan",          "PAN",    ParamSpec::Kind::Float, juce::NormalisableRange<float> (-1.0f, 1.0f, 0.01f), 0.0f, {}, {}, LFOTarget::WavetablePan },   // Epic 10: stereo placement + auto-pan target
            { "wavetableFeedback",  "Feedback",     "FB",     ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 1.0f, 0.001f), 0.0f, {}, {}, LFOTarget::WavetableFeedback },   // Self-FM depth, same scale as the OSC FB knob
        };
        m.bodyOrder = { "wavetableBank", "wavetablePosition", "wavetableFreq", "wavetableUniVoices", "wavetableUniDetune",
                        "wavetableFeedback", "wavetableAmp", "wavetablePan" };   // like OSC: ... DETUNE, FB, AMP, PAN
        m.bind = &bindWavetable;
        m.foreign = { { "mixModeOn", ModuleSpec::Foreign::Use::Reads }, { "mixSrcA", ModuleSpec::Foreign::Use::Reads }, { "mixSrcB", ModuleSpec::Foreign::Use::Reads }, { "mixRatio", ModuleSpec::Foreign::Use::Reads }, { "mixMode", ModuleSpec::Foreign::Use::Reads } };   // FREQ under a CROSS MOD RATIO
        return m;
    }
}
