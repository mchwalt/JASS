#pragma once
#include "BindTools.h"
#include "VocoderPort.h"
#include "../UI/TakeMeter.h"
#include "../DSP/SampleBank.h"
#include "../Audio/PresetIO.h"     // the word's name: pending / missing per selector

// VOCODER: SET picks the word, REC in the title bar (outside a host - the microphone is the
// standalone's) records one, and a meter in the body shows the take's time and level. Recording is
// the instrument's (VocoderPort).
void Modules::bindVocoder (rack::ModuleDescriptor& d, ModuleHost& host)
{
    namespace P = Parameters::ID;
    auto* port = host.port<VocoderPort>();
    const bool canRecord = port != nullptr && ! host.hostedByDaw();
    const juce::String layer = host.layerPrefix();

    // SET = the word, from the whole library by name (12.12: under its group's heading). As PERC's
    // KIT: '(no set)' on top at 0, the parameter is the store index + 1 whatever the list shows.
    auto* apvts = &host.apvts();
    const juce::String setId = host.id (P::vocoderSet);
    rack::Combo set { setId, "SET", std::function<juce::StringArray()> ([]
                      {
                          juce::StringArray items { "(no set)" };
                          const auto& store = SampleBankStore::instance();
                          for (const int i : store.indicesByName())
                              if (const auto* s = store.getSet (i)) items.add (s->getName());
                          return items;
                      }) };
    set.itemValues = []
    {
        juce::Array<int> values { 0 };
        for (const int i : SampleBankStore::instance().indicesByName())
            values.add (i + 1);
        return values;
    };
    set.itemGroups = []
    {
        const auto& store = SampleBankStore::instance();
        juce::StringArray groups { juce::String() };
        groups.addArray (store.groupsOf (store.indicesByName()));
        return groups;
    };
    set.indexIsValue = true;
    set.slots = 3;   // set names are the player's and can be long
    set.missingText = [apvts, setId]
    {
        const auto& name = PresetIO::hooks (*apvts).missingFor (setId);
        return name.isEmpty() ? juce::String() : name + " (missing)";
    };
    set.providerVersion = [] { return SampleBankStore::instance().getNumSets(); };   // sets arrive in the background (12.6)
    set.onUserSelect = [apvts, setId] (int)
    {
        auto& h = PresetIO::hooks (*apvts);
        h.pendingFor (setId).clear();
        PresetIO::setMissingSet (*apvts, setId, {});   // a pick ends 'missing'
        if (h.cancelSamplerSet)
            h.cancelSamplerSet (setId);                // ... and a fetch that would land on top of it
    };
    d.body.insert (d.body.begin(), rack::BodyElement { set });

    auto meter = std::make_unique<TakeMeter>();
    if (canRecord)
    {
        meter->level  = [port] { return port->level ? port->level() : 0.0f; };
        meter->status = [port, layer]
        {
            if (port->isRecording && port->isRecording (layer))
                return (port->readout ? port->readout() : juce::String()) + "  -  REC again ends the take";
            const auto last = port->readout ? port->readout() : juce::String();
            return last.isNotEmpty() && ! last.containsChar (':') ? last + " - in SET and SAMPLER under Vocoder"
                                                                  : juce::String ("REC records a take from the microphone");
        };
        d.headerActions.push_back ({ "REC",
                                     "Record a take from the microphone (Windows' default recording device); REC again, or 60 s, ends it. The take is saved in Samples/Vocoder and listed in SAMPLER",
                                     {}, [port, layer] (bool on) { if (port->record) port->record (on, layer); },
                                     [port, layer] { return port->isRecording && port->isRecording (layer); } });
    }
    else
        meter->status = [] { return juce::String ("recording is in the JASS app - SET lists the takes"); };
    d.body.push_back (rack::Display { host.own (std::move (meter)), 6 });
}
