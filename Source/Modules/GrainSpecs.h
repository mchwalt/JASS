#pragma once
#include "ModuleSpec.h"

// GRAIN (Story 17.1) — granular cloud on the SAMPLER's material. No set selector of its own: the
// SAMPLER's SET is the material (the note picks the zone exactly as the sampler does), so there is
// one loader, one "File" side channel, one place to pick a sound. A texture generator, not a
// pitch-shifter (Story 12.3 measured that road and chose STRETCH for it).
//
// Params are append-only. Matrix targets (GrainPosition/Size/Pitch/Amp/Pan) arrive with the target
// table (ModTargets.h) — the modTarget fields below light the knobs' rings once they exist.
namespace Modules
{
    void bindGrain (rack::ModuleDescriptor&, ModuleHost&);   // GrainBind.h

    inline ModuleSpec grain()
    {
        ModuleSpec m;
        m.layered = true;   // AD-16: part of the patch — exists for layer A and (prefix b) layer B
        m.id = "grain"; m.title = "GRAIN"; m.persistObject = "Grain"; m.enableParamId = "grainOn";
        m.type = rack::ModuleType::Generator; m.zone = rack::Zone::Generators; m.size = rack::SizeClass::W10H1;   // eight cells; W12 was loose (maintainer 2026-09-21)
        m.defaultVisible = false;   // the rack is full; shown from the rack menu like PERC/CHAOS
        m.showsWith = { "sampler" };   // its material is the SAMPLER's SET: shown in MODULES, it brings the SAMPLER along (maintainer 2026-12-30)
        m.params = {
            { "grainOn",      "Enabled",  "",      ParamSpec::Kind::Bool, {}, 0.0f },
            // WHERE: centre of the grain start positions, as a fraction of the zone (like START/END).
            { "grainPos",     "Position", "POS",   ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 1.0f, 0.001f), 0.0f, {}, {}, LFOTarget::GrainPosition },
            // Random spread of the start position around POS, fraction of the zone. 0 = every grain
            // reads the same spot (stutter; at high DENS the density becomes the pitch).
            { "grainSpray",   "Spray",    "SPRAY", ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 1.0f, 0.001f), 0.1f },
            // HOW LONG: 5 ms reads as metallic buzz, 300 ms as an echo-like smear. Log-skewed.
            { "grainSize",    "Size",     "SIZE",  ParamSpec::Kind::Float, juce::NormalisableRange<float> (5.0f, 300.0f, 0.1f, 0.4f), 60.0f, {}, {}, LFOTarget::GrainSize },
            // Grains per second. Overlap = SIZE · DENS; the engine holds 32 grains at once and drops
            // the rest (never steals), so DENS saturates at 32 / SIZE. Log-skewed.
            { "grainDensity", "Density",  "DENS",  ParamSpec::Kind::Float, juce::NormalisableRange<float> (1.0f, 200.0f, 0.1f, 0.35f), 20.0f },
            // HOW FAR: random per-grain transposition spread in semitones (± this). With QUANT on,
            // grains land on scale degrees relative to the played note, every degree equally likely.
            { "grainPitch",   "Pitch",    "PITCH", ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 24.0f, 1.0f), 0.0f, {}, {}, LFOTarget::GrainPitch },   // ring: the CENTRE target
            // Same five choices, same order, as the MOD MATRIX's QUANT (ModMatrixSpecs.h) — the
            // index IS the quant code the engine reads (0 Off … 4 Penta).
            leads ({ "grainQuant",   "Quant",    "QUANT", ParamSpec::Kind::Choice, {}, 0.0f, { "Off", "Chrom", "Major", "Minor", "Penta" } }),
            { "grainAmp",     "Amp",      "AMP",   ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 1.0f, 0.01f), 0.5f, {}, {}, LFOTarget::GrainAmp },
            { "grainPan",     "Pan",      "PAN",   ParamSpec::Kind::Float, juce::NormalisableRange<float> (-1.0f, 1.0f, 0.01f), 0.0f, {}, {}, LFOTarget::GrainPan },
            // Story 17.2 — KEY: pitch-synchronous mode. The grain rate follows the played note (DENS
            // is ignored, greyed in the editor) and the content is NOT transposed by the key: the pitch
            // is the repetition rate, the sample's formants stay put (FOF / VOSIM). Append-only,
            // default off ⇒ 17.1 presets unchanged.
            { "grainKey",     "Key",      "KEY",   ParamSpec::Kind::Bool, {}, 0.0f },
        };
        // House rule (maintainer 2026-09-21): combo and toggle come before the knobs. Display order
        // only — the params list above stays in its append-only order.
        m.bodyOrder = { "grainQuant", "grainKey", "grainPos", "grainSpray", "grainSize", "grainDensity",
                        "grainPitch", "grainAmp", "grainPan" };
        m.bind = &bindGrain;
        m.foreign = { { "samplerSet", ModuleSpec::Foreign::Use::Reads } };   // the cloud plays the SAMPLER's set; the header names it
        return m;
    }
}
