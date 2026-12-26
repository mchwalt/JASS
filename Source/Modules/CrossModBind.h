#pragma once
#include "BindTools.h"
#include "../UI/rack/ActiveRules.h"   // mixRatioActive
#include <array>

// CROSS MOD: lit = switched on AND both SELECTED operands enabled (21.14: SRC WAVETABLE reads
// wavetableOn) - a declared foreign read of OSC 1-3 and WAVETABLE (P-MOD-5). RATIO does nothing in
// SYNC and is greyed there (21.16).
void Modules::bindCrossMod (rack::ModuleDescriptor& d, ModuleHost& host)
{
    namespace P = Parameters::ID;
    auto* selA = host.raw (P::mixSrcA);
    auto* selB = host.raw (P::mixSrcB);
    std::array<std::atomic<float>*, 4> srcOn { host.raw (P::oscOn (1)), host.raw (P::oscOn (2)), host.raw (P::oscOn (3)), host.raw (P::wavetableOn) };
    if (auto* c = bindTools::combo (d, host.id (P::mixRatio)))
        c->activeWhen = rack::activeRules::mixRatioActive (host.apvts(), host.layerPrefix());
    d.enabledWhen = [selA, selB, srcOn]
    {
        const int a = juce::jlimit (0, 3, (int) selA->load());   // 3 = WAVETABLE
        const int b = juce::jlimit (0, 2, (int) selB->load());
        return srcOn[(size_t) a]->load() >= 0.5f && srcOn[(size_t) b]->load() >= 0.5f;
    };
}
