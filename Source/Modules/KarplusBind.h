#pragma once
#include "BindTools.h"
#include "KarplusPort.h"

// STRING - KARPLUS: PLUCK stands in front of the knobs. Plucking is the instrument's (KarplusPort).
void Modules::bindKarplus (rack::ModuleDescriptor& d, ModuleHost& host)
{
    auto* port = host.port<KarplusPort>();
    jassert (port != nullptr);
    if (port != nullptr && host.layerPrefix().isEmpty()) port->moduleId = d.id;   // Space presses layer A's button, as it always did
    d.body.insert (d.body.begin(), rack::Action { "PLUCK", port != nullptr ? port->pluck : std::function<void()>(), {} });
}
