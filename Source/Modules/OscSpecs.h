#pragma once
#include "ModuleSpec.h"

// OSC 1-3 — indexed factory (like addOsc). FREQ shows the played frequency (freqDisplay) and
// carries the Frequency ring; AMP carries the Amplitude ring. Default freq differs per osc
// (octave stack C4/C5/C3). Body order (bodyOrder below): WAVE and ROUND together as the shape
// controls, then FREQ, VOICES, DETUNE, FB, MIX (Story 21.10, SuperSaw only), DUAL, WIDTH (Story
// 21.2, the left / right pair) and AMP·PAN last as the output stage - AMP and PAN close every module
// (rack-wide rule, maintainer 2026-12-05). ROUND (Story 21.11), MIX, DUAL and WIDTH are appended to
// the params (the registration / persistence contract); only the display order places them.
// Controller knob numbers follow the display order: bank 1 = WAVE..MIX, bank 2 = DUAL, WIDTH, AMP,
// PAN. Values verbatim.
namespace Modules
{
    void bindOsc (rack::ModuleDescriptor&, ModuleHost&, int i);   // OscBind.h

    inline ModuleSpec osc (int i)
    {
        static const float defFreq[3] = { 261.63f, 523.25f, 130.81f };
        const juce::String p = "osc" + juce::String (i);
        ModuleSpec m;
        m.layered = true;   // AD-16: part of the patch — exists for layer A and (prefix b) layer B
        m.id = p; m.helpId = "osc1"; m.title = "OSC " + juce::String (i); m.persistObject = "Osc" + juce::String (i); m.enableParamId = p + "On";
        // W10U7 (21.2): the knob row (WAVE over 2 cells + 10 knobs = 12 cells) plus the wave view the
        // editor adds; folded (the default) it is W10H1. Three OSCs fill the 30-column GENERATORS row.
        m.type = rack::ModuleType::Generator; m.zone = rack::Zone::Generators; m.size = rack::SizeClass::W10U7;
        m.params = {
            { p + "On",        "Enabled",      "",       ParamSpec::Kind::Bool },
            { p + "Wave",      "Waveform",     "WAVE",   ParamSpec::Kind::Choice, {}, (i == 1 ? 1.0f : 0.0f), { "Sine", "Sawtooth", "Square", "Triangle", "SuperSaw" } },   // append-only (index == WaveformType); OSC 1 defaults to Sawtooth (harmonics-rich starting point); OSC 2/3 Sine
            { p + "Freq",      "Frequency",    "FREQ",   ParamSpec::Kind::Float, juce::NormalisableRange<float> (20.0f, 10000.0f, 1.0f, 0.3f), defFreq[i - 1], {}, {}, LFOTarget::Frequency, true },
            { p + "UniVoices", "UnisonVoices", "VOICES", ParamSpec::Kind::Int,   juce::NormalisableRange<float> (1.0f, 7.0f, 1.0f), 1.0f, {}, {}, LFOTarget::OscVoices },
            { p + "UniDetune", "UnisonDetune", "DETUNE", ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 1.0f, 0.001f), 0.2f, {}, {}, LFOTarget::OscDetune },
            { p + "Feedback",  "Feedback",     "FB",     ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 1.0f, 0.001f), 0.0f, {}, {}, LFOTarget::OscFeedback },
            { p + "Amp",       "Amplitude",    "AMP",    ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 1.0f, 0.01f), 0.5f, {}, {}, LFOTarget::Amplitude },
            { p + "Pan",       "Pan",          "PAN",    ParamSpec::Kind::Float, juce::NormalisableRange<float> (-1.0f, 1.0f, 0.01f), 0.0f, {}, {}, LFOTarget::OscPan },   // Epic 10: stereo placement + auto-pan target (only active in Stereo-Pan mode)
            { p + "SsMix",     "SuperSawMix",  "MIX",    ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 1.0f, 0.001f), 0.75f },   // append-only (21.10): SuperSaw centre / sides, 0.75 = equal
            // append-only (21.11): softens the wave per oscillator, pitch-tracked; 0 = off (old presets)
            { p + "Round",     "Round",        "ROUND",  ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 1.0f, 0.001f), 0.0f, {}, {}, LFOTarget::OscRound },
            // append-only (21.2): the left / right pair - DUAL its detune in cents (skewed: 0-20 ct get
            // most of the travel), WIDTH how far it spreads around PAN. DUAL 0 = no pair (old presets).
            { p + "Dual",      "Dual",         "DUAL",   ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 50.0f, 0.01f, 0.5f), 0.0f, {}, {}, LFOTarget::OscDual },
            { p + "Width",     "Width",        "WIDTH",  ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 1.0f, 0.001f), 0.0f, {}, {}, LFOTarget::OscWidth },
        };
        m.bodyOrder = { p + "Wave", p + "Round", p + "Freq", p + "UniVoices", p + "UniDetune", p + "Feedback", p + "SsMix", p + "Dual", p + "Width", p + "Amp", p + "Pan" };
        m.collapseTitle = "WAVE"; m.collapsedSize = rack::SizeClass::W10H1; m.startCollapsed = true;   // 21.12: the wave view starts folded
        m.bind = [i] (rack::ModuleDescriptor& d, ModuleHost& h) { bindOsc (d, h, i); };
        m.foreign = { { "mixModeOn", ModuleSpec::Foreign::Use::Reads }, { "mixSrcA", ModuleSpec::Foreign::Use::Reads }, { "mixSrcB", ModuleSpec::Foreign::Use::Reads }, { "mixRatio", ModuleSpec::Foreign::Use::Reads }, { "mixMode", ModuleSpec::Foreign::Use::Reads }, { "outputMode", ModuleSpec::Foreign::Use::Reads } };   // FREQ under a CROSS MOD RATIO; WIDTH in Mono / Pseudo-Stereo
        return m;
    }
}
