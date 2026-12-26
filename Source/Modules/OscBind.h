#pragma once
#include "BindTools.h"
#include "ModuleBuild.h"
#include "../UI/rack/ActiveRules.h"
#include "../UI/OscWaveDisplay.h"

// OSC 1-3: the greying rules (SuperSaw VOICES / MIX, sine ROUND, WIDTH, FREQ under a CROSS MOD RATIO)
// are rack/ActiveRules.h, asked by the selftest too. 21.12: the wave view is a second row behind the
// header's WAVE latch; 12 cells = the knob row's layout width, so the picture gets a row of its own.
void Modules::bindOsc (rack::ModuleDescriptor& d, ModuleHost& host, int i)
{
    rack::activeRules::injectOsc (d, host.apvts(), host.layerPrefix(), i, panKnobsActive (host.apvts()));
    d.body.push_back (rack::Display { host.own (std::make_unique<OscWaveDisplay> (host.apvts(), juce::Colour (0xff22d3ee), i, host.layerPrefix())), 12 });
}
