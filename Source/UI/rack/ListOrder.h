#pragma once
#include "ModuleDescriptor.h"
#include <algorithm>

// Story 7.11: a list is by name.
//
// A selection list shows its entries A to Z unless its descriptor says the order is the meaning
// (Combo::keepOrder - sizes and series such as SYNC or SLOPE, and the lists the maintainer keeps:
// STEREO MODE, FILTER TYPE, ARP MODE, NOISE TYPE, PHASER TYPE). The first Combo::lead entries are
// the 'none' group ('Off') and stay on top.
//
// What moves is the ROW. A parameter's choices stay in enum order - the value, the preset and the
// engine never see this: a sorted list carries itemValues (row -> value), which frame, controller
// and dump already follow. A Combo that brings its own itemValues has declared its order (MOD
// MATRIX MOD, SAMPLER SET, PERC KIT, WAVETABLE BANK) and is left alone.
//
// One pass over a built descriptor, run for every module (Modules::buildModuleDescriptor). It
// names no module.
namespace rack
{
    // Row -> original index: the first `lead` entries as they stand, the rest by name (numbers by
    // their value, case ignored; equal names keep their order).
    inline juce::Array<int> orderByName (const juce::StringArray& items, int lead)
    {
        juce::Array<int> order;
        for (int i = 0; i < items.size(); ++i) order.add (i);
        std::stable_sort (order.begin() + juce::jlimit (0, items.size(), lead), order.end(),
                          [&items] (int a, int b) { return items[a].compareNatural (items[b], false) < 0; });
        return order;
    }

    inline juce::StringArray inOrder (const juce::StringArray& items, const juce::Array<int>& order)
    {
        juce::StringArray s;
        for (const int i : order) s.add (items[i]);
        return s;
    }

    inline void listsByName (ModuleDescriptor& d)
    {
        for (auto& el : d.body)
        {
            auto* c = std::get_if<Combo> (&el);
            if (c == nullptr || c->keepOrder || c->itemValues) continue;
            const int lead = c->lead;
            if (auto* statik = std::get_if<juce::StringArray> (&c->items))
            {
                // A static list is ordered once. One that already reads by name keeps its
                // binding as it is - nothing to map.
                const auto order = orderByName (*statik, lead);
                bool asListed = true;
                for (int i = 0; i < order.size(); ++i) asListed = asListed && order[i] == i;
                if (asListed) continue;
                c->items = inOrder (*statik, order);
                c->itemValues = [order] { return order; };
                c->indexIsValue = true;
            }
            else if (auto* provider = std::get_if<std::function<juce::StringArray()>> (&c->items); provider != nullptr && *provider)
            {
                // A list that changes is ordered whenever it is asked for.
                const auto source = *provider;
                c->items = std::function<juce::StringArray()> ([source, lead]
                {
                    const auto all = source();
                    return inOrder (all, orderByName (all, lead));
                });
                c->itemValues = [source, lead] { return orderByName (source(), lead); };
                c->indexIsValue = true;
            }
        }
    }
}
