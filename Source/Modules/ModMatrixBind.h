#pragma once
#include "BindTools.h"
#include "../DSP/ModMatrix.h"
#include "../DSP/ModMatrixCatalog.h"
#include <algorithm>

// MOD MATRIX. The spec gives every slot SRC, MOD, PARAM, QUANT, AMT; what data cannot say:
//  - MOD lists the catalog's modules SORTED by name (maintainer 2026-11-08: the catalog is append-only,
//    so COMPRESSOR ... GRAIN had piled up behind WAVETABLE). The catalog index stays the persisted
//    value; the combo maps each position back to it through itemValues. Off first, then A to Z.
//  - PARAM is the parameter list of whichever module the slot's MOD shows, re-listed on a change and
//    shown by name (7.11: the shared pass sorts it; the value stays the catalog's index). A PARAM
//    beyond the new module's list snaps back to VALUE 0, as the engine's clampParam does.
//  - A PICK of MOD keeps the parameter of the same NAME when the new module has one, else PARAM goes
//    to value 0 (maintainer 2026-12-29). Only the pick: a preset brings MOD and PARAM together and
//    must not be second-guessed, so the rule hangs on MOD's onUserSelect, not on the watch.
//  - SRC is by name too (the pass); its choices stay in enum order.
//  - QUANT only acts on a FREQ routing and is greyed on any other target (maintainer 2026-08-18).
//  - AMT takes two cells (Story 7.5): the knob reaches the size the row's height offers.
//  - A slot is active when its MOD is not Off: the frame dims the others (group of 5 controls - the
//    group also drives the row layout's gaps, so it must equal the controls per slot).
void Modules::bindModMatrix (rack::ModuleDescriptor& d, ModuleHost& host)
{
    namespace P = Parameters::ID;
    using rack::Combo;

    juce::Array<int> modOrder;
    modOrder.add (0);
    {
        juce::Array<int> rest;
        for (int i = 1; i < ModDest::kNumModules; ++i) rest.add (i);
        std::sort (rest.begin(), rest.end(), [] (int a, int b)
                   { return juce::String (ModDest::moduleLabel (a)).compareIgnoreCase (ModDest::moduleLabel (b)) < 0; });
        modOrder.addArray (rest);
    }
    juce::StringArray modItems;
    for (int i : modOrder) modItems.add (ModDest::moduleLabel (i));

    auto* apvts = &host.apvts();
    std::vector<std::atomic<float>*> slotModule;   // this layer's MOD per slot, for the activity marker
    for (int n = 1; n <= ModMatrixConfig::kNumSlots; ++n)
    {
        const juce::String modId = host.id (P::modSlotModule (n));
        const juce::String parId = host.id (P::modSlotParam (n));
        auto* modRaw = apvts->getRawParameterValue (modId);
        auto* parRaw = apvts->getRawParameterValue (parId);
        slotModule.push_back (modRaw);

        // The module PARAM was last listed for - what the box shows until the frame's next tick.
        auto shownModule = std::make_shared<int> ((int) modRaw->load());
        if (auto* mod = bindTools::combo (d, modId))
        {
            mod->items        = modItems;
            mod->indexIsValue = true;                              // position != value: see modOrder
            mod->itemValues   = [modOrder] { return modOrder; };
            mod->onUserSelect = [apvts, parId, parRaw, shownModule] (int newModule)
            {
                const int was = *shownModule, par = (int) parRaw->load();
                if (was == newModule) return;
                int keep = 0;   // no parameter of that name: the module's first
                if (par < ModDest::numParams (was))
                {
                    const juce::String name = ModDest::paramLabel (was, par);
                    for (int p = 0; p < ModDest::numParams (newModule); ++p)
                        if (name == ModDest::paramLabel (newModule, p)) { keep = p; break; }
                }
                *shownModule = newModule;
                if (keep != par)
                    if (auto* pp = apvts->getParameter (parId))
                        pp->setValueNotifyingHost (pp->convertTo0to1 ((float) keep));
            };
        }

        Combo param { parId, "PARAM",
            std::function<juce::StringArray()> ([modRaw]
            {
                const int m = (int) modRaw->load();
                juce::StringArray items;
                for (int p = 0; p < ModDest::numParams (m); ++p) items.add (ModDest::paramLabel (m, p));
                return items;
            }) };
        param.indexIsValue = true;
        bindTools::replace (d, parId, param);

        if (auto* quant = bindTools::combo (d, host.id (P::modSlotQuant (n))))
            quant->activeWhen = [modRaw, parRaw]
            {
                return ModDest::targetOf ((int) modRaw->load(), (int) parRaw->load()) == LFOTarget::Frequency;
            };

        if (auto* amt = bindTools::knob (d, host.id (P::modSlotAmount (n))))
            amt->slots = 2;

        d.comboDeps.push_back (rack::ComboDependency { modId, parId,
            [apvts, parId, shownModule] (int newModule)
            {
                *shownModule = newModule;
                if (auto* pp = apvts->getParameter (parId))
                    if ((int) apvts->getRawParameterValue (parId)->load() >= ModDest::numParams (newModule))
                        pp->setValueNotifyingHost (pp->convertTo0to1 (0.0f));
            } });
    }

    d.slotActivity.groupSize = 5;
    d.slotActivity.isActive  = [slotModule] (int slot)
    {
        return juce::isPositiveAndBelow (slot, (int) slotModule.size()) && (int) slotModule[(size_t) slot]->load() != 0;
    };
}
