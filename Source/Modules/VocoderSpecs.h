#pragma once
#include "ModuleSpec.h"
#include "../DSP/SampleBank.h"   // SampleBankStore::MaxSets: the selector's range is the store's
#include "../DSP/VocoderBank.h"  // the bars' gains: how many, and their range

// VOCODER (Story 21.19). A recording - 'the word' - shapes the layer's sound: the word is split
// into bands, each band's level sets the level of the same band of what the layer plays, right
// after FORMANT in every voice (DSP/VocoderBank.h). The word runs once per layer, started by a key
// that arrives while none is held; LOOP repeats it.
// REC in the title bar (standalone only) records a take from the microphone into Samples/Vocoder -
// a word for SET, and a sample SAMPLER plays.
// LIVE in the title bar (Story 21.20): the voice at the input shapes the sound in place of the word -
// the microphone in the JASS app, the plug-in's 'Sidechain' input in a host.
namespace Modules
{
    void bindVocoder (rack::ModuleDescriptor&, ModuleHost&);   // VocoderBind.h

    inline ModuleSpec vocoder()
    {
        ModuleSpec m;
        m.layered = true;   // AD-16: part of the patch — exists for layer A and (prefix b) layer B
        m.id = "vocoder"; m.title = "VOCODER"; m.persistObject = "Vocoder"; m.enableParamId = "vocoderOn";
        m.type = rack::ModuleType::Processor; m.zone = rack::Zone::Processing; m.size = rack::SizeClass::W24H1;   // SET 3 + BANDS 2 + SPEED + SMOOTH + LOOP + FREEZE + MIX + the bars 9 + the take's meter 5
        m.defaultVisible = false;   // hidden until switched on: the stock rack is the Init set
        m.params.push_back ({ "vocoderOn", "Enabled", "", ParamSpec::Kind::Bool });

        // SET = the word: an index into the session's SampleBankStore, VOCODER's own. As PERC's KIT:
        // 0 = NO SET, 1..MaxSets = store index + 1, the NAME is stored beside it (PresetIO,
        // 'Vocoder.File'), no DAW lane, and the bind builds the list.
        ParamSpec set { "vocoderSet", "Set", "", ParamSpec::Kind::Float,
                        juce::NormalisableRange<float> (0.0f, (float) SampleBankStore::MaxSets, 1.0f), 0.0f };
        set.showInBody = false;
        set.automatable = false;
        m.params.push_back (set);

        // 8 / 16 / 24 bands (Vocoder::kBandChoices - the same order). Heard: 16.
        // (keepsOrder: the order is the count, not the alphabet.)
        m.params.push_back (keepsOrder ({ "vocoderBands", "Bands", "BANDS", ParamSpec::Kind::Choice, {}, 1.0f, { "8", "16", "24" } }));
        // SPEED = the word's tempo, a factor - what SPEED is in SAMPLER (maintainer at the instrument,
        // 2026-12-30: 'to play the word faster, SPEED does not help'). The pitch is the layer's.
        {
            juce::NormalisableRange<float> tempo (0.25f, 4.0f, 0.01f);
            tempo.setSkewForCentre (1.0f);
            m.params.push_back ({ "vocoderSpeed", "Speed", "SPEED", ParamSpec::Kind::Float, tempo, 1.0f });
        }
        // SMOOTH = how fast a band's level falls (the followers' release), ms. Short = every sound of
        // the word stands apart, long = they run into each other. Heard: 40 ms.
        m.params.push_back ({ "vocoderSmooth", "Smooth", "SMOOTH", ParamSpec::Kind::Float, juce::NormalisableRange<float> (5.0f, 200.0f, 1.0f, 0.5f), 40.0f });
        m.params.push_back ({ "vocoderLoop",  "Loop",  "LOOP",  ParamSpec::Kind::Bool, {}, 0.0f });
        // FREEZE (21.20): the bands' levels stand while it is lit. A toggle of the body, before MIX
        // (MIX stays last), so a controller's pad reaches it as it reaches LOOP.
        m.params.push_back ({ "vocoderFreeze", "Freeze", "FREEZE", ParamSpec::Kind::Bool, {}, 0.0f });
        m.params.push_back ({ "vocoderMix",   "Mix",   "MIX",   ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 1.0f, 0.01f), 1.0f });
        // LIVE (21.20): a latch in the title bar, not a knob of the body - no controller number moves.
        // Missing in a file = off: the word speaks, as before.
        {
            ParamSpec live { "vocoderLive", "Live", "", ParamSpec::Kind::Bool, {}, 0.0f };
            live.showInBody = false;
            m.params.push_back (live);
        }
        // The bars' gains (21.20): 24 values in dB on the 24-band grid, whatever BANDS shows
        // (Vocoder::gainOwner). Parameters, so the preset, the plug-in state and layer B come
        // from here like everything else; their one control is the bars (VocoderBars, the bind).
        for (int i = 1; i <= Vocoder::kMaxBands; ++i)
        {
            ParamSpec gain { "vocoderGain" + juce::String (i), "Gain" + juce::String (i), "", ParamSpec::Kind::Float,
                             juce::NormalisableRange<float> (Vocoder::kGainMinDb, Vocoder::kGainMaxDb, 0.1f), 0.0f };
            gain.showInBody = false;
            gain.hostName = "Vocoder Gain " + juce::String (i);
            m.params.push_back (gain);
        }
        m.bodyOrder = { "vocoderBands", "vocoderSpeed", "vocoderSmooth", "vocoderLoop", "vocoderFreeze", "vocoderMix" };   // SET stands in front, the meter behind (the bind adds both)
        m.bind = &bindVocoder;
        return m;
    }
}
