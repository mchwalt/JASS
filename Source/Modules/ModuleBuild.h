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

    // Module ids the editor still builds by hand. The rule has no exception - this is the visible,
    // shrinking remainder of the move (Story 2.5 ends with "stepseq" and "perc", Story 2.6 with none).
    const juce::StringArray& notYetFromSpec();
}
