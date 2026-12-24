#pragma once
#include "ModuleSpec.h"
#include "ModuleHost.h"

// The one generic path from a module's spec to the descriptor the rack gets (Story 2.5, P-MOD-4):
//   spec with this layer's ids -> the module's own bind hook -> the rules every module shares
//   -> for layer B the id / help rewrite.
// The editor and JASS_Render --selftest both call it; nothing else assembles a module descriptor.
namespace Modules
{
    rack::ModuleDescriptor buildModuleDescriptor (const ModuleSpec& spec, ModuleHost& host);

    // A generator's PAN does nothing in Mono and Pseudo-Stereo (the voice renders one channel), so
    // every "...Pan" knob without a rule of its own is greyed there. Reads STEREO's outputMode - a
    // declared foreign read of every module with a PAN (P-MOD-5).
    void applySharedRules (rack::ModuleDescriptor& d, juce::AudioProcessorValueTreeState& apvts);

    std::function<bool()> panKnobsActive (juce::AudioProcessorValueTreeState& apvts);   // the rule's predicate (OSC WIDTH shares it)

    // The order in which the frames reach the rack: the seed layout for a module a layout file does
    // not know. Layer A's pass takes all of it, layer B's pass the patch modules in the same order.
    const juce::StringArray& rackOrder();

    // The whole rack: every module of rackOrder() for layer A, then the patch modules in the same
    // order for layer B (AD-16: B's frames are placed by A's layout entry). The sink gets each
    // descriptor with its spec; `layerB` says which pass it came from.
    using RackSink = std::function<void (rack::ModuleDescriptor, const ModuleSpec&, bool layerB)>;
    void buildRack (ModuleHost& layerA, ModuleHost& layerB, const RackSink& sink);
}
