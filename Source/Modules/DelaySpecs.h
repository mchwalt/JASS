#pragma once
#include "ModuleSpec.h"
#include "../DSP/SyncDivision.h"   // SyncDivision::kNames for the SYNC combo

// DELAY — SYNC (Tempo-Sync note division) + TIME + FB + MIX. The SYNC combo leads (leftmost),
// then the TIME knob it gates, then FB + MIX. Values verbatim from Parameters.h. (Body order is
// display-only; params are keyed by id, so reordering is safe for APVTS/preset round-trips.)
namespace Modules
{
    void bindDelay (rack::ModuleDescriptor&, ModuleHost&);   // DelayBind.h

    inline ModuleSpec delay()
    {
        ModuleSpec m;
        m.layered = true;   // AD-16: part of the patch — exists for layer A and (prefix b) layer B
        m.id = "delay"; m.title = "DELAY"; m.persistObject = "Delay"; m.enableParamId = "delayOn";
        m.defaultVisible = false;   // hidden until switched on: the stock rack is the Init set (maintainer 2026-10-03)
        m.type = rack::ModuleType::Processor; m.zone = rack::Zone::Processing; m.size = rack::SizeClass::W5H1;
        m.params = {
            { "delayOn",       "Enabled",  "",     ParamSpec::Kind::Bool },
            keepsOrder ({ "delaySyncDiv",  "SyncDiv",  "SYNC", ParamSpec::Kind::Choice, {}, 0.0f, SyncDivision::kNames }),
            { "delayTime",     "Time",     "TIME", ParamSpec::Kind::Float,  juce::NormalisableRange<float> (0.01f, 2.0f, 0.01f),  0.3f, {}, {}, LFOTarget::DelayTime },
            { "delayFeedback", "Feedback", "FB",   ParamSpec::Kind::Float,  juce::NormalisableRange<float> (0.0f, 0.95f, 0.01f),  0.4f, {}, {}, LFOTarget::DelayFeedback },
            { "delayMix",      "Mix",      "MIX",  ParamSpec::Kind::Float,  juce::NormalisableRange<float> (0.0f, 1.0f, 0.01f),   0.3f, {}, {}, LFOTarget::DelayMix },
        };
        m.bind = &bindDelay;
        return m;
    }
}
