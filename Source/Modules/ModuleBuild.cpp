#include "ModuleBuild.h"
#include "AllModules.h"
#include "../UI/rack/ActiveRules.h"   // layerSpec
#include "../DSP/ChannelStrip.h"      // OutputMode
#include "../UI/rack/ListOrder.h"     // 7.11: a list is by name

// The bind hooks. This is the ONLY translation unit that compiles them: ModuleRegistry.cpp (the
// audio side's one TU with the specs) declares them through the Specs headers and never sees their code.
#include "StereoBind.h"
#include "LfoBind.h"
#include "ArpeggiatorBind.h"
#include "DelayBind.h"
#include "CrossModBind.h"
#include "GrainBind.h"
#include "ModMatrixBind.h"
#include "OscBind.h"
#include "AdsrBind.h"
#include "KarplusBind.h"
#include "WavetableBind.h"
#include "SamplerBind.h"
#include "ChorusBind.h"
#include "LayersBind.h"
#include "PresetBankBind.h"
#include "DisplayBind.h"
#include "StepSeqBind.h"
#include "PercBind.h"
#include "VocoderBind.h"

namespace Modules
{
    std::function<bool()> panKnobsActive (juce::AudioProcessorValueTreeState& apvts)
    {
        auto* outMode = apvts.getRawParameterValue (Parameters::ID::outputMode);
        return [outMode]
        {
            const int m = (int) outMode->load();
            return m != (int) OutputMode::Mono && m != (int) OutputMode::PseudoStereo;
        };
    }

    void applySharedRules (rack::ModuleDescriptor& d, juce::AudioProcessorValueTreeState& apvts)
    {
        const auto active = panKnobsActive (apvts);
        for (auto& el : d.body)
            if (auto* k = std::get_if<rack::Knob> (&el))
                if (k->activeWhen == nullptr && k->paramId.endsWith ("Pan"))   // a rule of the module's own is never overwritten
                    k->activeWhen = active;
    }

    rack::ModuleDescriptor buildModuleDescriptor (const ModuleSpec& spec, ModuleHost& host)
    {
        const juce::String pre = host.layerPrefix();
        auto d = makeModuleDescriptor (rack::activeRules::layerSpec (pre, spec));
        if (spec.bind) spec.bind (d, host);
        applySharedRules (d, host.apvts());
        rack::listsByName (d);   // 7.11: after bind - a bind's own lists are ordered too
        if (pre.isNotEmpty() && spec.layered)   // layer B: the same module, "b" id, A's help, placed by A's layout entry
        {
            if (d.helpId.isEmpty()) d.helpId = d.id;
            d.id = pre + d.id;
        }
        d.fromSpec = true;
        return d;
    }

    const juce::StringArray& rackOrder()
    {
        static const juce::StringArray order {
            "presets", "compressor", "stereo", "master", "layers",
            "osc1", "osc2", "osc3", "sub", "noise", "stringkarplus", "wavetable", "sampler", "grain",
            "envelopeadsr", "lfo", "lfo2", "lfo3", "lfo4", "arpeggiator", "stepseq", "perc",
            "glide", "pitchenv", "chaos", "mixmode", "modmatrix",
            "comb", "filter", "formant", "vocoder", "distortion", "wavefold", "bitcrush", "phaser", "chorus", "delay", "reverb",
            "oscilloscope", "spectrum", "keyboard" };
        return order;
    }

    void buildRack (ModuleHost& layerA, ModuleHost& layerB, const RackSink& sink)
    {
        const auto specs = all();
        for (const bool b : { false, true })
            for (const auto& id : rackOrder())
                for (const auto& spec : specs)
                    if (spec.id == id && (! b || spec.layered))
                        sink (buildModuleDescriptor (spec, b ? layerB : layerA), spec, b);
    }
}
