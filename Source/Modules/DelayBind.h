#pragma once
#include "BindTools.h"

// DELAY: the free-running knob is TIME rather than RATE, the relationship to SYNC is the same.
void Modules::bindDelay (rack::ModuleDescriptor& d, ModuleHost& host)
{
    namespace P = Parameters::ID;
    bindTools::greyWhenSynced (d, host, P::delayTime, P::delaySyncDiv);
}
