#pragma once
#include "ModuleSpec.h"
#include "../DSP/SampleBank.h"   // SampleBankStore::MaxSets: the selector's range is the store's

// SAMPLER (Story 12.1) — recordings as a sound source. Params only; the rack body is hand-built
// in the editor (dynamic SET combo + LOAD file action, like WAVETABLE). The SET index references
// the session's SampleBankStore; the selected file NAME is persisted separately by PresetIO
// ("Sampler.File") so presets restore across sessions from %AppData%\JASS\Samples.
namespace Modules
{
    void bindSampler (rack::ModuleDescriptor&, ModuleHost&);   // SamplerBind.h

    inline ModuleSpec sampler()
    {
        ModuleSpec m;
        m.layered = true;   // AD-16: part of the patch — exists for layer A and (prefix b) layer B
        m.id = "sampler"; m.title = "SAMPLER"; m.persistObject = "Sampler"; m.enableParamId = "samplerOn";
        m.type = rack::ModuleType::Generator; m.zone = rack::Zone::Generators; m.size = rack::SizeClass::W14H1;   // SET + LOAD + FOLDER + 9: at W12 the one-slot FOLDER read "FOLD.." (maintainer 2026-12-27)
        m.defaultVisible = false;   // hidden until switched on (2026-10-03)
        m.params = {
            { "samplerOn",    "Enabled", "",      ParamSpec::Kind::Bool, {}, 0.0f },
            // SET = index into the session store (dynamic combo in the editor; not shown from spec).
            // Default 2 = "CH_01" in the shipped alphabetical catalog (user pick, 2026-07-30) —
            // keep in step with Samples/ if the catalog changes below index 2.
            { "samplerSet",   "Set",     "",      ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, (float) (SampleBankStore::MaxSets - 1), 1.0f), 2.0f, {}, {}, LFOTarget::Off, false, false },   // 12.8: the range is the store's
            { "samplerRoot",  "Root",    "ROOT",  ParamSpec::Kind::Int,   juce::NormalisableRange<float> (24.0f, 96.0f, 1.0f), 60.0f },
            { "samplerStart", "Start",   "START", ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 1.0f, 0.001f), 0.0f },
            { "samplerEnd",   "End",     "END",   ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 1.0f, 0.001f), 1.0f },
            { "samplerMode",  "Mode",    "MODE",  ParamSpec::Kind::Choice, {}, 1.0f, { "One-Shot", "Loop", "Reverse", "Rev-Loop", "Sustain" } },   // default Loop (user pick)
            { "samplerLevel", "Amp",     "AMP",   ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 2.0f, 0.01f), 0.5f, {}, {}, LFOTarget::SamplerLevel },   // renamed from Level/LEVEL (generator standard); APVTS id stays samplerLevel
            { "samplerPan",   "Pan",     "PAN",   ParamSpec::Kind::Float, juce::NormalisableRange<float> (-1.0f, 1.0f, 0.01f), 0.0f, {}, {}, LFOTarget::SamplerPan },
            // Playback-speed multiplier on top of the key transposition (tape-style: pitch moves
            // with it). Log-skewed so 1.0 sits centred. Append-only (added after first build).
            { "samplerSpeed", "Speed",   "SPEED", ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.25f, 4.0f, 0.01f, 0.5f), 1.0f },
            // Story 12.3: pitch/time DECOUPLING. Off (default) = 12.1 tape-style, bit-identical.
            // On = the key sets only the pitch (signalsmith-stretch, ~60 ms latency) and SPEED
            // sets only the time — every loop voice traverses START..END in the same wall-clock
            // time regardless of pitch, so transposed loops stay beat-locked by construction.
            { "samplerStretch", "Stretch", "STRETCH", ParamSpec::Kind::Bool, {}, 0.0f },
            // Story 12.4: the sampler's OWN note-off fade (seconds to −60 dB). A zone's .sfz
            // ampeg_release wins where present; this knob covers zones without one (folder /
            // single-sample sets). Default 0 = OFF — old presets keep the pre-12.4 behaviour
            // (missing ⇒ default). Append-only (added after first build).
            { "samplerRelease", "Release", "REL", ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 8.0f, 0.01f, 0.5f), 0.0f },
        };
        m.params[6].legacyPersistKey = "Level";   // pre-2026-08 presets store Sampler.Level; still read
        // 12.8: SET is a session-local index into the store - which set sits at a number depends on
        // the Samples folder that day, so a DAW lane on it never meant a set. No automation
        // (maintainer 2026-12-29); the value still travels in the state, the NAME beside it.
        for (auto& sp : m.params)
            if (sp.id == "samplerSet") sp.automatable = false;
        m.bodyOrder = { "samplerMode", "samplerStretch", "samplerRoot", "samplerStart", "samplerEnd", "samplerSpeed",
                        "samplerRelease", "samplerLevel", "samplerPan" };   // SET, LOAD, FOLDER stand in front (the editor adds them)
        m.bind = &bindSampler;
        // The pick rule (SamplerBind.h): a mapped set switches the ENVELOPE off and the output to Stereo-Pan
        // when nothing else sounds.
        m.foreign = { { "adsrOn", ModuleSpec::Foreign::Use::Writes }, { "outputMode", ModuleSpec::Foreign::Use::Writes }, { "osc1On", ModuleSpec::Foreign::Use::Reads }, { "osc2On", ModuleSpec::Foreign::Use::Reads }, { "osc3On", ModuleSpec::Foreign::Use::Reads }, { "subOn", ModuleSpec::Foreign::Use::Reads }, { "noiseOn", ModuleSpec::Foreign::Use::Reads }, { "karplusOn", ModuleSpec::Foreign::Use::Reads }, { "wavetableOn", ModuleSpec::Foreign::Use::Reads } };
        return m;
    }
}
