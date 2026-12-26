#pragma once
#include "BindTools.h"
#include "../DSP/SampleBank.h"

// GRAIN (17.2): with KEY on the grain rate is the played note, so DENS greys out. The material is the
// SAMPLER's SET, chosen over there - the header says which one (maintainer 2026-09-22: "woher sehe
// ich, welches Sample GRAIN verwendet?"); blank when no set is selected. A declared foreign read of
// SAMPLER's samplerSet (P-MOD-5).
void Modules::bindGrain (rack::ModuleDescriptor& d, ModuleHost& host)
{
    namespace P = Parameters::ID;
    bindTools::greyWhenSynced (d, host, P::grainDensity, P::grainKey);
    d.headerReadout = [set = host.raw (P::samplerSet)]
    {
        if (const auto* s = SampleBankStore::instance().getSet ((int) set->load()); s != nullptr)
            return s->getName();
        return juce::String();
    };
    d.headerReadoutWidth   = 120;   // set names ("SalamanderPiano") need more than the step counter's 56
    d.headerReadoutTooltip = "The SAMPLER set the cloud plays - pick it in the SAMPLER module";
}
