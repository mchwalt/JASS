#pragma once
#include "ModuleSpec.h"

// FILTER module — one header per component (decision: FilterSpecs.h, DistortionSpecs.h, …).
// IDs are copied verbatim from Parameters::ID::filter* (the DSP/PresetIO still use those). Ranges
// and defaults MUST match the originals so the default patch stays byte-identical.
namespace Modules
{
    inline ModuleSpec filter()
    {
        ModuleSpec m;
        m.layered = true;   // AD-16: part of the patch — exists for layer A and (prefix b) layer B
        m.id = "filter"; m.title = "FILTER"; m.persistObject = "Filter"; m.enableParamId = "filterOn";
        m.defaultVisible = false;   // hidden until switched on: the stock rack is the Init set (maintainer 2026-10-03)
        m.type = rack::ModuleType::Processor;
        m.zone = rack::Zone::Processing;
        m.size = rack::SizeClass::W7H1;   // 21.1: six controls; W6 made the knobs too small, one unit wider (maintainer 2026-12-09)
        m.params = {
            { "filterOn",     "Enabled",   "",       ParamSpec::Kind::Bool },
            keepsOrder ({ "filterType",   "Type",      "TYPE",   ParamSpec::Kind::Choice, {}, 0.0f, { "Lowpass", "Highpass" } }),
            { "filterCutoff", "Cutoff",    "CUTOFF", ParamSpec::Kind::Float, juce::NormalisableRange<float> (20.0f, 20000.0f, 1.0f, 0.3f), 550.0f,  {}, {}, LFOTarget::FilterCutoff },
            { "filterReso",   "Resonance", "RESO",   ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.1f, 10.0f, 0.01f),          0.707f, {}, {}, LFOTarget::FilterResonance },
            // Keytracking (0..100 %): the cutoff follows the played pitch so the timbre stays even
            // across the keyboard. 0 = off (a fixed cutoff, the pre-tracking behaviour, so old
            // presets and the default patch are byte-identical); 100 = the cutoff tracks the note
            // one-for-one in octaves, referenced to C4 like every generator's FREQ.
            { "filterTrack",  "Track",     "TRACK",  ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 100.0f, 1.0f),          0.0f },
            // Story 21.1, append-only: SLOPE 12 | 24 dB/oct (24 = a 4-pole ladder low-pass / a
            // biquad-cascade high-pass) and DRIVE (tanh saturation into the filter with automatic
            // make-up). The defaults (12, 0) take today's biquad unchanged - old presets identical.
            keepsOrder ({ "filterSlope",  "Slope",     "SLOPE",  ParamSpec::Kind::Choice, {}, 0.0f, { "12", "24" } }),
            { "filterDrive",  "Drive",     "DRIVE",  ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 1.0f, 0.01f),           0.0f,   {}, {}, LFOTarget::FilterDrive },
        };
        // Display order (maintainer 2026-12-09): TYPE, SLOPE, CUTOFF, RESO, DRIVE, TRACK. The params
        // above stay in registration order (persistence contract); controller knob numbers follow
        // this display order (CUTOFF 2 -> 3, RESO 3 -> 4, TRACK 4 -> 6).
        m.bodyOrder = { "filterType", "filterSlope", "filterCutoff", "filterReso", "filterDrive", "filterTrack" };
        return m;
    }
}
