#pragma once
#include "BindTools.h"
#include "../UI/EnvelopeDisplay.h"

// ENVELOPE - ADSR: the curve (attack, decay, sustain, release) is a second row behind the header's
// CURVE latch (16.2); it starts folded - a look-up, not a thing to stare at (maintainer's call).
void Modules::bindAdsr (rack::ModuleDescriptor& d, ModuleHost& host)
{
    d.body.push_back (rack::Display { host.own (std::make_unique<EnvelopeDisplay> (host.apvts(), juce::Colour (0xff22d3ee), host.layerPrefix())), 4 });
}
