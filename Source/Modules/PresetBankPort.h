#pragma once
#include <functional>

class PresetBankPanel;

// PRESETS: loading and assigning a slot and restoring the factory bank are instrument behaviour (files,
// dialogs) - the module asks for them here. It registers its panel, so F1-F12 and the bank file can
// reach it. The assignments are a file of the installation, read by the instrument, not by the module.
namespace Modules
{
    struct PresetBankPort
    {
        std::function<void (int slot)> loadSlot, assignSlot;
        std::function<void()> resetBank;
        PresetBankPanel* panel = nullptr;   // set by the module's bind
    };
}
