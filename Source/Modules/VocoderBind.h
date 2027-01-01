#pragma once
#include "BindTools.h"
#include "VocoderPort.h"
#include "../UI/TakeMeter.h"
#include "../UI/VocoderBars.h"
#include "../DSP/SampleBank.h"
#include "../Audio/PresetIO.h"     // the word's name: pending / missing per selector

// VOCODER: SET picks the word, REC in the title bar (outside a host - the microphone is the
// standalone's) records one, LIVE beside it lets the voice at the input speak in place of the word
// (21.20: the microphone in the app, the plug-in's Sidechain input in a host), and a meter in the
// body shows the take's or the input's level. Recording and the input are the instrument's
// (VocoderPort).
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
        PresetIO::userPickedSet (*apvts, setId);   // a pick ends 'missing' and a fetch that would land on top of it
    };
    d.body.insert (d.body.begin(), rack::BodyElement { set });

    // LIVE: a latch on the parameter (saved with the sound). Lit, SET / SPEED / LOOP rest.
    const juce::String liveId = host.id (P::vocoderLive), onId = host.id (P::vocoderOn);
    auto liveOn = [apvts, liveId] { const auto* v = apvts->getRawParameterValue (liveId); return v != nullptr && v->load() > 0.5f; };
    auto listening = [apvts, onId, liveOn] { const auto* v = apvts->getRawParameterValue (onId); return liveOn() && v != nullptr && v->load() > 0.5f; };
    d.headerActions.push_back ({ "LIVE",
                                 host.hostedByDaw() ? "The voice at the plug-in's Sidechain input shapes the sound in place of the word - route a track to it in the host"
                                                    : "The voice at the microphone (Windows' default recording device) shapes the sound in place of the word; the microphone is open while LIVE is lit",
                                 {}, [apvts, liveId, port] (bool on)
                                 {
                                     if (auto* p = apvts->getParameter (liveId))
                                     {
                                         p->beginChangeGesture();
                                         p->setValueNotifyingHost (on ? 1.0f : 0.0f);
                                         p->endChangeGesture();
                                     }
                                     if (on && port != nullptr && port->liveClicked) port->liveClicked();
                                 },
                                 liveOn });

    // The bars (21.20): a bar per band, its level and its gain. The gains are the module's 24
    // hidden parameters; RESET reaches them through the two hooks below (the frame's own reset
    // walks the body's knobs, and these have none).
    {
        auto bars = std::make_unique<VocoderBars>();
        bars->choice = [bands = host.raw (P::vocoderBands)] { return bands != nullptr ? (int) bands->load() : 1; };
        bars->level  = [port, layer] (int band) { return port != nullptr && port->bandLevel ? port->bandLevel (layer, band) : 0.0f; };
        std::array<juce::RangedAudioParameter*, Vocoder::kMaxBands> gains {};
        for (int j = 0; j < Vocoder::kMaxBands; ++j)
            gains[(size_t) j] = apvts->getParameter (host.id (P::vocoderGain (j + 1)));
        bars->gains = gains;
        auto back = [apvts, gains] (bool toPreset)
        {
            for (auto* g : gains)
            {
                if (g == nullptr) continue;
                float to = g->getDefaultValue();
                if (toPreset && PresetIO::hooks (*apvts).presetBaseline01)
                    if (const float b = PresetIO::hooks (*apvts).presetBaseline01 (g->getParameterID()); b >= 0.0f) to = b;
                if (std::abs (g->getValue() - to) < 1.0e-6f) continue;
                g->beginChangeGesture();
                g->setValueNotifyingHost (to);
                g->endChangeGesture();
            }
        };
        d.onReset       = [back] { back (false); };
        d.onPresetReset = [back] { back (true); };
        d.body.push_back (rack::Display { host.own (std::move (bars)), 9 });
    }

    auto meter = std::make_unique<TakeMeter>();
    const auto liveLine = [port, listening]() -> juce::String
    {
        if (! listening()) return {};
        const auto why = port != nullptr && port->liveStatus ? port->liveStatus() : juce::String();
        return why.isNotEmpty() ? why : juce::String ("LIVE - the voice at the input shapes the sound");
    };
    const auto liveLevel = [port, listening] { return listening() && port != nullptr && port->liveLevel ? port->liveLevel() : -1.0f; };
    if (canRecord)
    {
        meter->level  = [port, liveLevel] { const float live = liveLevel(); return live >= 0.0f ? live : port->level ? port->level() : 0.0f; };
        meter->status = [port, layer, liveLine]
        {
            if (const auto live = liveLine(); live.isNotEmpty() && ! (port->isRecording && port->isRecording (layer)))
                return live;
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
    {
        meter->level  = [liveLevel] { return juce::jmax (0.0f, liveLevel()); };
        meter->status = [liveLine]
        {
            const auto live = liveLine();
            return live.isNotEmpty() ? live : juce::String ("recording is in the JASS app - SET lists the takes");
        };
    }
    d.body.push_back (rack::Display { host.own (std::move (meter)), 5 });
}
