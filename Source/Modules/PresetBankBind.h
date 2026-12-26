#pragma once
#include "BindTools.h"
#include "PresetBankPort.h"
#include "../UI/PresetBankPanel.h"

// PRESETS: the quick-access bank (F1..F12) is the module's own panel. Loading and assigning a slot,
// and the factory bank on reset, are the instrument's (PresetBankPort).
void Modules::bindPresetBank (rack::ModuleDescriptor& d, ModuleHost& host)
{
    auto panel = std::make_unique<PresetBankPanel>();
    auto* p = panel.get();
    auto* port = host.port<PresetBankPort>();
    jassert (port != nullptr);
    if (port != nullptr)
    {
        port->panel     = p;
        p->onLoadSlot   = port->loadSlot;
        p->onAssignSlot = port->assignSlot;
        d.onReset       = port->resetBank;
    }
    d.body.push_back (rack::Display { host.own (std::move (panel)), 8 });
}
