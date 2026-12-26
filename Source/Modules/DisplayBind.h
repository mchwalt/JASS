#pragma once
#include "BindTools.h"
#include "CapturePort.h"
#include "KeyboardPort.h"
#include "../UI/WaveformDisplay.h"
#include "../UI/SpectrumDisplay.h"

// OSCILLOSCOPE: the module's own display of the instrument's capture; switched off it freezes and
// blanks. Reset restores the 10 ms time-base.
void Modules::bindOscilloscope (rack::ModuleDescriptor& d, ModuleHost& host)
{
    auto* port = host.port<CapturePort>();
    jassert (port != nullptr && port->capture != nullptr);
    if (port == nullptr || port->capture == nullptr) return;
    auto scope = std::make_unique<WaveformDisplay> (*port->capture);
    auto* s = scope.get();
    s->setShowTitle (false);
    s->setEnableSource (host.raw (Parameters::ID::scopeOn));
    d.body.push_back (rack::Display { host.own (std::move (scope)), 12 });
    d.onReset = [s] { s->resetTimeRange(); };
}

// SPECTRUM: as the oscilloscope; nothing of its own to reset.
void Modules::bindSpectrum (rack::ModuleDescriptor& d, ModuleHost& host)
{
    auto* port = host.port<CapturePort>();
    jassert (port != nullptr && port->capture != nullptr);
    if (port == nullptr || port->capture == nullptr) return;
    auto spec = std::make_unique<SpectrumDisplay> (*port->capture);
    spec->setShowTitle (false);
    spec->setEnableSource (host.raw (Parameters::ID::spectrumOn));
    d.body.push_back (rack::Display { host.own (std::move (spec)), 12 });
    d.onReset = [] { };
}

// KEYBOARD: the wheels, BEND A and BEND B (GLIDE's bendRange of each layer, SHOWN here - declared
// foreign, P-MOD-5), then the keys. The keys and wheels are the instrument's components
// (KeyboardPort). HOLD in the header exists in the standalone only.
void Modules::bindKeyboard (rack::ModuleDescriptor& d, ModuleHost& host)
{
    namespace P = Parameters::ID;
    auto* port = host.port<KeyboardPort>();
    jassert (port != nullptr);
    if (port == nullptr) return;
    d.body = { rack::Display { port->wheels, 2 },
               rack::Knob { P::bendRange, "BEND A" },
               rack::Knob { juce::String (kLayerBPrefix) + P::bendRange, "BEND B" },
               rack::Display { port->keyboard, 24 } };
    d.onReset = [] { };
    if (! host.hostedByDaw())
        d.headerActions.push_back ({ "HOLD",
                                     "Hold the last played note or chord (C4 before any) on the edited layer's sound, to hear the patch without playing; the next key after letting go replaces it (Enter). With SPLIT this is HOLD A, the right side's on layer A (Shift+Enter)",
                                     {}, port->setHold, port->isHoldOn });
}
