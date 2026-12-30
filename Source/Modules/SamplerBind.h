#pragma once
#include "BindTools.h"
#include "../DSP/SampleBank.h"
#include "../UI/Dialogs.h"       // 9.6: the import error goes through the one door
#include "../DSP/ChannelStrip.h"   // OutputMode
#include "../Audio/PresetIO.h"     // importSamplerSource, samplesFolder, the pending-restore hook

// SAMPLER (Story 12.1): SET, LOAD and FOLDER stand in front of the spec's controls.
//  - SET selects a STORE INDEX (indexIsValue), not through the attachment - that lands on the wrong
//    sample (found by ear: "Brass" played CH_01). Reachable from a controller knob (22.9).
//  - The pick rule: a mapped (multisample) set is a chromatic INSTRUMENT. Loop mode starts notes
//    mid-sample, which no piano survives, and STRETCH buys nothing there. When the USER picks a
//    mapped set, MODE goes to One-Shot, STRETCH off, REL is lifted from 0 to 2.16 s (by ear); if
//    nothing else sounds on the layer the ENVELOPE goes off (the sampler governs its own tail, 12.4),
//    and if nothing sounds on the other layer either the output goes to Stereo-Pan, the one mode that
//    renders a stereo recording untouched (user 2026-08-04). A preset load never runs it; a
//    single-sample set never flips anything back - except MODE Sustain on a recording without a
//    loop, which goes to One-Shot. It WRITES adsrOn and outputMode and READS the other
//    generators' switches - declared foreign (P-MOD-5).
//  - LOAD (file or .sfz) and FOLDER (12.2) import through PresetIO (a copy into the samples folder,
//    so presets find the set by name), select the set and run the pick rule; a failure names the file.
//  - REL: a set whose zones bring their own release owns the fade - greyed, showing the set's value.
//  - ROOT does nothing on a mapped set - greyed; it reads as a note name.
void Modules::bindSampler (rack::ModuleDescriptor& d, ModuleHost& host)
{
    namespace P = Parameters::ID;
    auto* apvts = &host.apvts();
    const juce::String setId = host.id (P::samplerSet);

    juce::StringArray layerGens, otherGens;   // what else can sound: on this layer, on the other
    for (const juce::String g : { juce::String (P::oscOn (1)), juce::String (P::oscOn (2)), juce::String (P::oscOn (3)),
                                  juce::String (P::subOn), juce::String (P::noiseOn), juce::String (P::karplusOn), juce::String (P::wavetableOn) })
    {
        layerGens.add (host.id (g));
        otherGens.add (host.otherId (g));
    }
    otherGens.add (host.otherId (P::samplerOn));

    auto pickRule = [apvts, setId, layerGens, otherGens,
                     modeId = host.id (P::samplerMode), stretchId = host.id (P::samplerStretch), relId = host.id (P::samplerRelease),
                     adsrId = host.id (P::adsrOn), outId = host.id (P::outputMode)] (int setIdx)
    {
        // Picking a set by hand ends any pending restore (12.6): the user's choice is the one to save.
        // ... and a set that was missing (12.8) - in the A+B view layer B's as well.
        PresetIO::userPickedSet (*apvts, setId);
        const auto* s = SampleBankStore::instance().getSet (setIdx);
        if (s == nullptr) return;
        if (! s->isMapped())
        {
            // A single recording changes nothing - but one without a loop cannot stay in Sustain:
            // the list does not offer that entry for it (below), so MODE goes to One-Shot, which is
            // how it would play anyway (maintainer 2026-12-30).
            if (auto* pm = apvts->getParameter (modeId))
                if (! s->hasLoops() && juce::roundToInt (pm->convertFrom0to1 (pm->getValue())) == (int) SamplePlayer::Mode::Sustain)
                    pm->setValueNotifyingHost (pm->convertTo0to1 ((float) (int) SamplePlayer::Mode::OneShot));
            return;
        }

        // One-Shot - or Sustain (12.9) when the set brings loops: its notes are meant to be held.
        if (auto* pm = apvts->getParameter (modeId))
            pm->setValueNotifyingHost (pm->convertTo0to1 (s->hasLoops() ? (float) (int) SamplePlayer::Mode::Sustain : 0.0f));
        if (auto* ps = apvts->getParameter (stretchId)) ps->setValueNotifyingHost (0.0f);                        // STRETCH off
        if (auto* pr = apvts->getParameter (relId))
            if (pr->getValue() <= 0.0f)
                pr->setValueNotifyingHost (pr->convertTo0to1 (2.16f));   // only from 0: a REL the player set stays
        auto anyOn = [apvts] (const juce::StringArray& ids)
        {
            for (const auto& id : ids) if (*apvts->getRawParameterValue (id) > 0.5f) return true;
            return false;
        };
        if (! anyOn (layerGens))
        {
            if (auto* pa = apvts->getParameter (adsrId)) pa->setValueNotifyingHost (0.0f);
            if (! anyOn (otherGens))
                if (auto* po = apvts->getParameter (outId))
                    po->setValueNotifyingHost (po->convertTo0to1 ((float) (int) OutputMode::StereoPan));
        }
    };

    // SET lists the library by name, A to Z; the parameter stays the store index (itemValues).
    // 12.12: by name within the library's groups, each under its heading (itemGroups).
    rack::Combo set { setId, "SET", std::function<juce::StringArray()> ([]
                      {
                          const auto& store = SampleBankStore::instance();
                          juce::StringArray items;
                          for (const int i : store.indicesByName())
                              if (const auto* s = store.getSet (i)) items.add (s->getName());
                          return items;
                      }) };
    set.itemValues = [] { return SampleBankStore::instance().indicesByName(); };
    set.itemGroups = [] { const auto& st = SampleBankStore::instance(); return st.groupsOf (st.indicesByName()); };
    set.indexIsValue = true;   // ... with itemValues supplying the value per position
    set.onUserSelect = pickRule;
    // 12.8: the set this layer was asked for is not there - the box says which.
    set.missingText = [apvts, setId]
    {
        const auto& name = PresetIO::hooks (*apvts).missingFor (setId);
        return name.isEmpty() ? juce::String() : name + " (missing)";
    };
    set.providerVersion = [] { return SampleBankStore::instance().getNumSets(); };   // sets arrive in the background (12.6)

    auto importSource = [apvts, setId, pickRule] (juce::File f)
    {
        juce::String err;
        const int idx = PresetIO::importSamplerSource (f, &err);
        if (idx >= 0)
        {
            if (auto* pr = apvts->getParameter (setId))
                pr->setValueNotifyingHost (pr->convertTo0to1 ((float) idx));
            pickRule (idx);   // importing an instrument is a user gesture too
        }
        else
            Dialogs::messageInApp ("sampler.import.failed", juce::MessageBoxIconType::WarningIcon,
                "SAMPLER", "Could not load \"" + f.getFileName() + "\": " + err);
    };

    d.body.insert (d.body.begin(), {
        rack::BodyElement { set },
        rack::BodyElement { rack::FileAction { "LOAD", importSource, { setId },
                                               PresetIO::samplesFolder(), juce::String (SampleMapping::kAudioWildcard) + ";*.sfz",
                                               /*pickDirectory*/ false, "sampler" } },
        rack::BodyElement { rack::FileAction { "FOLDER", importSource, { setId },
                                               PresetIO::samplesFolder(), "*", /*pickDirectory*/ true, "sampler", /*slots*/ 2 } } });

    auto currentSet = [setRaw = apvts->getRawParameterValue (setId)]
    {
        return SampleBankStore::instance().getSet ((int) setRaw->load());
    };
    if (auto* rel = bindTools::knob (d, host.id (P::samplerRelease)))
    {
        rel->activeWhen  = [currentSet] { const auto* s = currentSet(); return s == nullptr || ! s->ownsRelease(); };
        rel->toDisplay   = [currentSet] (double base, double)
        {
            const auto* s = currentSet();
            return (s != nullptr && s->ownsRelease()) ? (double) s->typicalRelease() : base;
        };
        rel->fromDisplay = [] (double shown, double) { return shown; };
    }
    // MODE offers Sustain only while the set brings loops (maintainer 2026-12-30: a plain WAV has
    // nothing to hold, so the entry is not on its list). The list becomes a provider that leaves
    // the entry out; Sustain is the LAST choice, so a row's place in the provided list is still its
    // value and the by-name pass (7.11) maps it as it maps any list. A MODE that still says Sustain
    // on such a set (a preset, the host) plays as One-Shot - and the box says so.
    if (auto* mode = bindTools::combo (d, host.id (P::samplerMode)))
        if (auto* all = std::get_if<juce::StringArray> (&mode->items))
        {
            const int sustain = (int) SamplePlayer::Mode::Sustain;
            const juce::StringArray names = *all;   // a copy: assigning the provider below ends `all`
            jassert (names.size() == sustain + 1);  // the rule above holds only for the last entry
            const auto loops = [currentSet] { const auto* s = currentSet(); return s != nullptr && s->hasLoops(); };
            mode->items = std::function<juce::StringArray()> ([names, loops, sustain]
            {
                auto shown = names;
                if (! loops()) shown.remove (sustain);
                return shown;
            });
            mode->providerVersion = [loops] { return loops() ? 1 : 0; };
            mode->missingText = [names, loops, sustain, modeRaw = apvts->getRawParameterValue (host.id (P::samplerMode))]
            {
                return (! loops() && (int) modeRaw->load() == sustain) ? names[(int) SamplePlayer::Mode::OneShot] : juce::String();
            };
        }

    // 12.9: in MODE Sustain a looped set plays its recordings from their start and repeats their
    // own loops - START and END have no say there, and say so by greying.
    for (const char* id : { P::samplerStart, P::samplerEnd })
        if (auto* k = bindTools::knob (d, host.id (id)))
            k->activeWhen = [currentSet, modeRaw = apvts->getRawParameterValue (host.id (P::samplerMode))]
            {
                const auto* s = currentSet();
                return ! ((int) modeRaw->load() == (int) SamplePlayer::Mode::Sustain && s != nullptr && s->hasLoops());
            };
    if (auto* root = bindTools::knob (d, host.id (P::samplerRoot)))
    {
        root->activeWhen       = [currentSet] { const auto* s = currentSet(); return s == nullptr || ! s->isMapped(); };
        root->textFromValue    = [] (double v) { return juce::MidiMessage::getMidiNoteName (juce::roundToInt (v), true, true, 4); };
        root->tooltipFromValue = [] (double v)
        {
            const int note = juce::roundToInt (v);
            return juce::MidiMessage::getMidiNoteName (note, true, true, 4)
                 + juce::String::fromUTF8 (" \xc2\xb7 ") + juce::String (note);   // the middle dot as UTF-8 escape
        };
    }
}
