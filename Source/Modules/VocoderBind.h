#pragma once
#include "BindTools.h"
#include "VocoderPort.h"
#include "../UI/TakeMeter.h"

// VOCODER: REC in the title bar (outside a host - the microphone is the standalone's) and a meter in
// the body with the take's time and level. Recording is the instrument's (VocoderPort).
void Modules::bindVocoder (rack::ModuleDescriptor& d, ModuleHost& host)
{
    auto* port = host.port<VocoderPort>();
    const bool canRecord = port != nullptr && ! host.hostedByDaw();
    const juce::String layer = host.layerPrefix();

    auto meter = std::make_unique<TakeMeter>();
    if (canRecord)
    {
        meter->level  = [port] { return port->level ? port->level() : 0.0f; };
        meter->status = [port, layer]
        {
            if (port->isRecording && port->isRecording (layer))
                return (port->readout ? port->readout() : juce::String()) + "  -  REC again ends the take";
            const auto last = port->readout ? port->readout() : juce::String();
            return last.isNotEmpty() && ! last.containsChar (':') ? last + " - in SAMPLER under Vocoder"
                                                                  : juce::String ("REC records a take from the microphone");
        };
        d.headerActions.push_back ({ "REC",
                                     "Record a take from the microphone (Windows' default recording device); REC again, or 60 s, ends it. The take is saved in Samples/Vocoder and listed in SAMPLER",
                                     {}, [port, layer] (bool on) { if (port->record) port->record (on, layer); },
                                     [port, layer] { return port->isRecording && port->isRecording (layer); } });
    }
    else
        meter->status = [] { return juce::String ("recording is in the JASS app - load takes with SAMPLER"); };
    d.body.push_back (rack::Display { host.own (std::move (meter)), 6 });
}
