#pragma once
#include "BindTools.h"

// LFO 1-4: RATE only acts on "Free" - a tempo-synced LFO takes its speed from the division.
void Modules::bindLfo (rack::ModuleDescriptor& d, ModuleHost& host, int i)
{
    namespace P = Parameters::ID;
    bindTools::greyWhenSynced (d, host, P::lfoRate (i), P::lfoSyncDiv (i));
}
