#pragma once
#include "BindTools.h"

// ARP (21.9): RATE only acts on "Free".
void Modules::bindArpeggiator (rack::ModuleDescriptor& d, ModuleHost& host)
{
    namespace P = Parameters::ID;
    bindTools::greyWhenSynced (d, host, P::arpRate, P::arpSync);
}
