#pragma once
#include "BindTools.h"
#include "LayersPort.h"
#include "../UI/LayerSelector.h"

// LAYERS (AD-16): the A / B selector stands in front (it writes layerFocus; MODE is gone since
// 2026-11-23 - A / B / A+B say what plays, SPLIT on the keyboard splits). SPLIT is aimed at a key, one
// semitone at a time, and reads as a note name. A layer balance is not a generator PAN: never gated
// by the output mode.
void Modules::bindLayers (rack::ModuleDescriptor& d, ModuleHost& host)
{
    namespace P = Parameters::ID;
    auto selector = std::make_unique<LayerSelector> (host.apvts());
    selector->getProperties().set ("noControllerTouch", true);   // 22.23: switching the view marks no module
    auto* sel = selector.get();
    if (auto* port = host.port<LayersPort>()) port->selector = sel;   // keys 1 / 2 press its buttons
    d.body.insert (d.body.begin(), rack::Display { host.own (std::move (selector)), 2 });

    if (auto* split = bindTools::knob (d, P::splitNote))
    {
        split->alwaysFine = true;
        split->textFromValue = [] (double v) { return juce::MidiMessage::getMidiNoteName (juce::roundToInt (v), true, true, 4); };
        split->tooltipFromValue = [] (double v)
        {
            const int n = juce::roundToInt (v);
            return juce::MidiMessage::getMidiNoteName (n, true, true, 4) + juce::String::fromUTF8 (" \xc2\xb7 ") + juce::String (n)
                 + " - keys below go to B";
        };
    }
    for (const char* pan : { P::layerAPan, P::layerBPan })
        if (auto* k = bindTools::knob (d, pan))
            k->activeWhen = [] { return true; };
}
