#pragma once
#include "BindTools.h"
#include "../UI/rack/ActiveRules.h"
#include "../DSP/WavetableBank.h"
#include "../Audio/PresetIO.h"   // wavetablesFolder

// WAVETABLE.
//  - BANK: the parameter is the store index, so the combo bypasses the attachment (indexIsValue).
//    With the attachment 6 items were spread over 0..63 and every built-in but Basic played Spectral
//    (user-heard 2026-08-18). Reachable from a controller knob (22.9): the banks are in memory, a
//    step loads nothing. The list has two groups (maintainer 2026-12-29, Story 7.11): the shipped
//    banks A to Z, under them the loaded ones A to Z - itemValues maps each row to its store index.
//  - LOAD WAV behind it: loads a bank and selects it; opens in the shipped examples folder first,
//    then wherever it last picked.
//  - FREQ is greyed while a CROSS MOD RATIO drives the WAVETABLE (21.15).
//  - Reset (Shift) drops the loaded banks - unless the OTHER layer plays one of them (21.6 review).
void Modules::bindWavetable (rack::ModuleDescriptor& d, ModuleHost& host)
{
    namespace P = Parameters::ID;
    auto* apvts = &host.apvts();
    const juce::String bankId = host.id (P::wavetableBank);

    auto bankOrder = []
    {
        const auto& store = WavetableBankStore::instance();
        const auto names = store.getNames();
        const int shipped = juce::jlimit (0, names.size(), store.getBuiltInCount());
        juce::Array<int> order;
        for (int i = 0; i < names.size(); ++i) order.add (i);
        auto byName = [&names] (int a, int b) { return names[a].compareNatural (names[b], false) < 0; };
        std::stable_sort (order.begin(), order.begin() + shipped, byName);
        std::stable_sort (order.begin() + shipped, order.end(), byName);
        return order;
    };
    rack::Combo bank { bankId, "BANK", std::function<juce::StringArray()> ([bankOrder]
                       {
                           const auto names = WavetableBankStore::instance().getNames();
                           juce::StringArray items;
                           for (const int i : bankOrder()) items.add (names[i]);
                           return items;
                       }) };
    bank.itemValues = bankOrder;
    bank.indexIsValue = true;   // ... with itemValues supplying the store index per row
    const int at = bindTools::indexOf (d, bankId);
    bindTools::replace (d, bankId, bank);
    d.body.insert (d.body.begin() + (at + 1),
        rack::FileAction { "LOAD WAV",
            [apvts, bankId] (juce::File f)
            {
                const int idx = WavetableBankStore::instance().loadWav (f);
                if (idx >= 0)
                    if (auto* pr = apvts->getParameter (bankId))
                        pr->setValueNotifyingHost (pr->convertTo0to1 ((float) idx));
            },
            { bankId },                                   // refresh the BANK combo after load
            PresetIO::wavetablesFolder(), "*.wav",
            /*pickDirectory*/ false, "wavetable", /*slots*/ 2 });

    if (auto* k = bindTools::knob (d, host.id (P::wavetableFreq)))
        k->activeWhen = rack::activeRules::wavetableFreqActive (*apvts, host.layerPrefix());

    d.onReset = [otherBank = apvts->getRawParameterValue (host.otherId (P::wavetableBank))]
    {
        auto& store = WavetableBankStore::instance();
        if ((int) otherBank->load() < store.getBuiltInCount())
            store.resetToBuiltIns();
    };
}
