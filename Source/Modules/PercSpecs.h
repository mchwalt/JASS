#pragma once
#include "ModuleSpec.h"
#include "../DSP/SampleBank.h"   // SampleBankStore::MaxSets: the selector's range is the store's
#include "../DSP/SyncDivision.h"    // SYNC combo, fed verbatim
#include "../DSP/PercSequencer.h"   // kLanes / kMaxSteps — one definition for DSP and UI

// PERC (Story 16.1) — eight percussion tracks (four until 16.4) on a 768-step grid shown one
// 48-step page at a time, rendered straight into the master bus. The spec gives the parameters and
// the row's plain controls; the step grid (a painted component - a switch per step at a 62 px grid
// cell would be many rack units), the dynamic KIT list and the lane knobs are PercBind.h.
//
// What this module is, in one line: a SECOND SAMPLER INSTANCE at processor level, pointed at a drum
// kit. Not a second note sequencer — JASS is monotimbral, so MIDI notes would drag the drums through
// the bass's filter and effects (see PercSequencer.h for the full reasoning).
//
// Body layout (bodyOrder below, completed by the bind):
//     row 1 = the step grid (a Display spanning the full row; four of the eight lanes at a time)
//     row 2 = KIT | LANE NOTE AMP PAN | SYNC RATE LEN | VOL VEL, left-aligned (VOL is percAmp, the
//             kit's master — captioned AMP until 2026-11-28, and still "PERC AMP" in a DAW)
// Story 16.4: eight lanes with a NOTE / AMP / PAN each would be 24 knobs. The per-lane parameters
// stay (presets, DAW state and automation keep working) but get no knob of their own; one NOTE /
// AMP / PAN group edits the lane LANE selects (the frame re-points them, rack::LaneKnobs).
namespace Modules
{
    void bindPerc (rack::ModuleDescriptor&, ModuleHost&);   // PercBind.h

    inline ModuleSpec perc()
    {
        ModuleSpec m;
        m.id = "perc"; m.title = "PERC"; m.persistObject = "Perc"; m.enableParamId = "percOn";
        m.type = rack::ModuleType::Generator;   // it IS a sound source, even though it sits here
        // Next to STEP SEQ rather than in a zone of its own: a PERCUSSION zone for a single module
        // is an empty drawer, and the point of the layer-B framing is that PERC is not a new
        // category but a second instance of something the rack already has (decision 2026-08-10).
        m.zone = rack::Zone::Modulation; m.size = rack::SizeClass::W24U7;   // 16.2: 48-step grid plus one knob row at W24 — approved by eye ("das sah gut aus", 2026-08-31)
        m.defaultVisible = false;   // 2026-10-03: hidden until switched on (stock rack = Init set). Was visible from 2026-08-11; see the same note in StepSeqSpecs.h —
                                    // a factory-visible module is always in the worst-case height

        m.params.push_back ({ "percOn", "Enabled", "", ParamSpec::Kind::Bool, {}, 0.0f });

        // KIT = an index into the session's SampleBankStore, its own and independent of the
        // SAMPLER's SET — otherwise a sampled instrument and a drum kit could not coexist, which is
        // exactly the case this module exists for. Not shown from the spec: the editor builds the
        // dynamic combo (indexIsValue), as it does for the SAMPLER.
        // 0 = NO KIT, 1..MaxSets = store index + 1. A module that ships pointing at whatever sample sits
        // at index 0 is simply wrong — the maintainer's fresh install offered "Drums_110BPM", a
        // one-shot loop, as its drum kit. With no kit chosen PERC has nothing to play and says so.
        ParamSpec kit { "percKit", "Kit", "", ParamSpec::Kind::Float,
                        juce::NormalisableRange<float> (0.0f, (float) SampleBankStore::MaxSets, 1.0f), 0.0f };
        kit.showInBody = false;
        kit.automatable = false;   // 12.8: a session-local index, as SAMPLER's SET - no DAW lane
        m.params.push_back (kit);

        // Same clock the LFOs, DELAY and STEP SEQ ride on, so a bass on eighths and a beat on
        // sixteenths cannot drift apart. Default 1/16 = the classic one-bar drum grid at LEN 16.
        // The kit's own master. Two jobs, two controls: the per-lane AMPs set the BALANCE (kick
        // against hats), this one sets how loud the whole kit stands against the rest of the rack.
        // Without it that second job would mean moving four knobs and wrecking the balance on the
        // way (maintainer 2026-08-11).
        //
        // 0..1 like every other level knob in the rack — a knob that reads 0..4 in one module and
        // 0..1 everywhere else teaches nothing but mistrust (maintainer: "Standard ist 0 bis 1").
        // The headroom moved INSIDE instead: PercSequencer multiplies by kAmpScale, so full scale
        // is +12 dB over the kit as recorded and unity sits at a quarter turn. A drum kit is
        // mastered with reserve — SamsSonor even ships group_volume=-3.8 — while three oscillators
        // with unison sit near full scale, which is why PERC sounded quiet at maximum before.
        // Shown as VOL (two AMP knobs in one row read as one too many, maintainer 2026-11-28); the DAW
        // name stays "PERC AMP" (hostName).
        m.params.push_back ({ "percAmp", "Amp", "VOL", ParamSpec::Kind::Float,
                              juce::NormalisableRange<float> (0.0f, 1.0f, 0.01f), 0.5f });
        m.params.back().hostName = "AMP";
        m.params.push_back (keepsOrder ({ "percSync", "SyncDiv", "SYNC", ParamSpec::Kind::Choice, {}, 5.0f, SyncDivision::kNames }));
        m.params.push_back ({ "percRate", "Rate", "RATE", ParamSpec::Kind::Float,
                              juce::NormalisableRange<float> (0.5f, 32.0f, 0.1f), 8.0f });   // steps/s when Free
        m.params.push_back ({ "percLength", "Length", "LEN", ParamSpec::Kind::Int,
                              juce::NormalisableRange<float> (1.0f, (float) PercSequencer::kMaxSteps, 1.0f),
                              16.0f });   // one bar of sixteenths — the common case

        // Per lane: WHICH instrument of the kit it fires, and how loud. The note number is the
        // stored value on purpose (never a list position): a kit still loading in the background,
        // or a different kit entirely, must not silently move a lane to another drum. The knob
        // READS OUT the instrument's name — the editor resolves it from the loaded set, falling
        // back to the General MIDI drum map and then to the plain note name.
        for (int l = 1; l <= PercSequencer::kLanes; ++l)
        {
            // The caption carries the LANE NUMBER: it is the parameter's DAW name ("PERC NOTE 5").
            // No knob of its own since 16.4 (showInBody = false): the body's NOTE / AMP / PAN edit
            // the lane LANE selects. Lanes 5..8 register after lane 4's PAN — append-only.
            m.params.push_back ({ "percNote" + juce::String (l), "Note" + juce::String (l),
                                  "NOTE " + juce::String (l),
                                  ParamSpec::Kind::Int, juce::NormalisableRange<float> (24.0f, 96.0f, 1.0f),
                                  (float) PercSequencer::kDefaultNotes[(size_t) (l - 1)] });   // GM kit, see there
            m.params.back().showInBody = false;
            // AMP, not LVL: every other module in the rack calls a level knob AMP, and PERC is not
            // the place to invent a second word for it (maintainer 2026-08-11).
            // Balance only, 0..1 — the boost lives on the module's own AMP above. A per-lane knob
            // that could also amplify would mean two ways to do the same thing, and no way to tell
            // from the panel which of them is holding the level.
            m.params.push_back ({ "percLevel" + juce::String (l), "Amp" + juce::String (l),
                                  "AMP " + juce::String (l),
                                  ParamSpec::Kind::Float, juce::NormalisableRange<float> (0.0f, 1.0f, 0.01f), 0.8f });
            m.params.back().legacyPersistKey = "Level" + juce::String (l);   // pre-2026-08 presets; still read
            m.params.back().showInBody = false;
            // Placement per lane. PERC writes straight to the bus, so this is its own constant-power
            // pan — it never passes the STEREO stage the voices go through. Default centred: a
            // default that spreads the kit would rewrite every preset that omits the parameter.
            m.params.push_back ({ "percPan" + juce::String (l), "Pan" + juce::String (l),
                                  "PAN " + juce::String (l),
                                  ParamSpec::Kind::Float, juce::NormalisableRange<float> (-1.0f, 1.0f, 0.01f), 0.0f });
            m.params.back().showInBody = false;
        }

        // Story 16.4: which lane the NOTE / AMP / PAN knobs edit. View state — it changes no sound —
        // but a parameter, so a controller bank (22.5) reaches it like any knob. Appended last.
        // Not automatable, not in presets (PresetIO leaves it out and keeps it through a load), not
        // part of the "modified" compare: selecting a lane is looking, not editing.
        m.params.push_back ({ "percLane", "Lane", "LANE", ParamSpec::Kind::Int,
                              juce::NormalisableRange<float> (1.0f, (float) PercSequencer::kLanes, 1.0f), 1.0f });
        m.params.back().automatable = false;

        // Story 22.10: VEL. Live recording stores each pad hit's velocity in its step; on, a step
        // fires at that strength (velocity / 127 of the lane's AMP, as the pad hit sounded), off,
        // every step at full level as before. Default off and appended last: every preset and
        // pattern sounds as it did. Saved with presets ("Velocity"). The editor places the toggle.
        m.params.push_back ({ "percVel", "Velocity", "VELOCITY", ParamSpec::Kind::Bool, {}, 0.0f });

        // The grid itself is NOT here (AD-14, Story 18.5). Its 4 x 768 cells (four lanes then) were Bool params
        // from 16.1 to 18.4 — registered in three append-only blocks (1..32, 33..48, 49..768) so
        // old DAW state kept its indices — and that is exactly what put 3072 "PERC Lane 2 Step
        // 17" entries into every DAW's parameter list. A pattern is content: the cells live in
        // PatternStore::perc, PercGrid paints and writes that, PresetIO writes the preset's
        // `Lanes[].Steps` rows from it, and the DAW state carries it as one XML element. Removing
        // the params does not break the append-only contract for the REST: VST3 ids are hashes of
        // the id strings, so every remaining parameter keeps its id.

        // DISPLAY order of the spec's own controls; the bind puts the grid and KIT in front and the
        // lane knobs NOTE AMP PAN behind LANE. The registration order above is untouched.
        m.bodyOrder = { "percLane", "percSync", "percRate", "percLength", "percAmp", "percVel" };
        m.bind = &bindPerc;
        return m;
    }
}
