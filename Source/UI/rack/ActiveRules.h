#pragma once
#include <JuceHeader.h>
#include <functional>
#include "ModuleDescriptor.h"
#include "../../Audio/Parameters.h"
#include "../../DSP/Oscillator.h"          // WaveformType, MixMode, mixRatioDrivesSrc
#include "../../Modules/ModuleSpec.h"
#include "../../Modules/ModuleRegistry.h"  // isLayeredParamId

// The relevance rules the editor injects into spec-built descriptors (Knob::activeWhen /
// Combo::activeWhen) - the ones that depend on a layer prefix or an operand index. They live here,
// not in the editor, so JASS_Render --selftest can build the same descriptors and ask the same
// predicates: a wrong SRC index or layer prefix greys the wrong knob AND blocks its hardware knob
// (a dimmed control is not moved by a controller), and no render would notice.
namespace rack::activeRules
{
    // AD-16 (Story 21.6): a parameter id for layer `pre` ("" = A, "b" = B). Only patch-module params
    // exist per layer; an instrument param (STEREO's outputMode, the sequencers, ...) is the same for both.
    inline juce::String layerParamId (const juce::String& pre, const juce::String& id)
    {
        return (pre.isNotEmpty() && Modules::isLayeredParamId (id)) ? pre + id : id;
    }

    // A patch module's spec with layer `pre`'s ids.
    inline ModuleSpec layerSpec (const juce::String& pre, ModuleSpec m)
    {
        if (pre.isEmpty() || ! m.layered) return m;
        for (auto& p : m.params) p.id = layerParamId (pre, p.id);
        if (m.enableParamId.isNotEmpty()) m.enableParamId = layerParamId (pre, m.enableParamId);
        for (auto& id : m.bodyOrder) if (id.isNotEmpty() && ! id.startsWith ("step:")) id = layerParamId (pre, id);
        return m;
    }

    // 21.15: while a CROSS MOD RATIO is set, the SRC runs at DEST x ratio, not at its own FREQ - greyed,
    // by the voice's own rule (OSC 1's FREQ still tunes SUB: accepted, see the help).
    // src: 0..2 = OSC 1-3, 3 = WAVETABLE (the SRC choice order).
    inline std::function<bool()> srcFreqActive (juce::AudioProcessorValueTreeState& apvts, const juce::String& pre, int src)
    {
        namespace P = Parameters::ID;
        auto* on    = apvts.getRawParameterValue (layerParamId (pre, P::mixModeOn));
        auto* selA  = apvts.getRawParameterValue (layerParamId (pre, P::mixSrcA));
        auto* selB  = apvts.getRawParameterValue (layerParamId (pre, P::mixSrcB));
        auto* ratio = apvts.getRawParameterValue (layerParamId (pre, P::mixRatio));
        auto* mode  = apvts.getRawParameterValue (layerParamId (pre, P::mixMode));
        return [on, selA, selB, ratio, mode, src]
        {
            return ! ((int) selA->load() == src
                      && mixRatioDrivesSrc (on->load() > 0.5f, (MixMode) (int) mode->load(), src, (int) selB->load(), (int) ratio->load()));
        };
    }

    inline std::function<bool()> wavetableFreqActive (juce::AudioProcessorValueTreeState& apvts, const juce::String& pre)
    {
        return srcFreqActive (apvts, pre, 3);
    }

    // 21.16: RATIO does nothing in SYNC (mixRatioDrivesSrc) - greyed there.
    inline std::function<bool()> mixRatioActive (juce::AudioProcessorValueTreeState& apvts, const juce::String& pre)
    {
        auto* mode = apvts.getRawParameterValue (layerParamId (pre, Parameters::ID::mixMode));
        return [mode] { return (int) mode->load() != (int) MixMode::Sync; };
    }

    // OSC i (1..3) of layer `pre`:
    // 21.10: the SuperSaw is always seven saws (VOICES greyed); MIX only acts on the SuperSaw.
    // 21.11: ROUND softens corners - the sine has none, so ROUND is greyed there.
    // 21.2:  WIDTH is greyed like every generator PAN in Mono / Pseudo-Stereo, where it does nothing.
    // 21.15: FREQ is greyed while a CROSS MOD RATIO drives this oscillator.
    // DUAL works on every wave, the SuperSaw included (2026-12-18).
    inline void injectOsc (ModuleDescriptor& d, juce::AudioProcessorValueTreeState& apvts, const juce::String& pre, int i,
                           std::function<bool()> panKnobsActive)
    {
        namespace P = Parameters::ID;
        auto* wave = apvts.getRawParameterValue (layerParamId (pre, P::oscWave (i)));
        auto isSuperSaw = [wave] { return wave != nullptr && (int) wave->load() == (int) WaveformType::SuperSaw; };
        auto isSine     = [wave] { return wave != nullptr && (int) wave->load() == (int) WaveformType::Sine; };
        for (auto& el : d.body)
            if (auto* k = std::get_if<Knob> (&el))
            {
                if (k->paramId == layerParamId (pre, P::oscUniVoices (i))) k->activeWhen = [isSuperSaw] { return ! isSuperSaw(); };
                if (k->paramId == layerParamId (pre, P::oscSsMix (i)))     k->activeWhen = isSuperSaw;
                if (k->paramId == layerParamId (pre, P::oscRound (i)))     k->activeWhen = [isSine] { return ! isSine(); };
                if (k->paramId == layerParamId (pre, P::oscWidth (i)))     k->activeWhen = panKnobsActive;
                if (k->paramId == layerParamId (pre, P::oscFreq (i)))      k->activeWhen = srcFreqActive (apvts, pre, i - 1);
            }
    }
}
