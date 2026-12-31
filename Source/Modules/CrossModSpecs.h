#pragma once
#include "ModuleSpec.h"

// CROSS MOD (ex MIX MODE) — RingMod / FM / SYNC between two selectable OSCs. id stays "mixmode" (layout
// key). mixSrcB defaults to OSC 2 (index 1). The derived lit/dim state (enabledWhen) reads apvts
// atomics, so the EDITOR injects it after makeModuleDescriptor (a static spec can't capture apvts).
namespace Modules
{
    void bindCrossMod (rack::ModuleDescriptor&, ModuleHost&);   // CrossModBind.h

    inline ModuleSpec crossmod()
    {
        ModuleSpec m;
        m.layered = true;   // AD-16: part of the patch — exists for layer A and (prefix b) layer B
        m.id = "mixmode"; m.title = "CROSS MOD"; m.persistObject = "CrossMod"; m.enableParamId = "mixModeOn";
        // CROSS MOD shapes the oscillators (RingMod / FM / SYNC) — it is a modulator, not a sound source,
        // so it lives in the MODULATION zone (user decision 2026-07-19).
        m.type = rack::ModuleType::Modulator; m.zone = rack::Zone::Modulation; m.size = rack::SizeClass::W7H1;   // W7 since 21.16: four combos and a switch at W6 cut "WAVETABLE" off
        m.defaultVisible = false;   // Story 7.3: used by no preset — see SubSpecs.h for the reasoning
        m.params = {
            { "mixModeOn", "On",   "",      ParamSpec::Kind::Bool },   // default off => additive
            // 21.16: SYNC appended - each cycle of SRC restarts DEST. Order == MixMode (DSP/Oscillator.h).
            { "mixMode",   "Mode", "MODE",  ParamSpec::Kind::Choice, {}, 0.0f, { "RingMod", "FM", "SYNC" } },
            // A = modulator, B = carrier: in FM, A modulates B's frequency (B is the DEST). In
            // RingMod (A×B) it is symmetric, so the SRC/DEST naming is just cosmetic there.
            // 21.14: SRC may also be the WAVETABLE (index 3, appended - persisted by label): it is
            // consumed as the modulator while CROSS MOD is on; DEST stays an OSC.
            { "mixSrcA",   "SrcA", "SRC",  ParamSpec::Kind::Choice, {}, 0.0f, { "OSC 1", "OSC 2", "OSC 3", "WAVETABLE" } },
            { "mixSrcB",   "SrcB", "DEST", ParamSpec::Kind::Choice, {}, 1.0f, { "OSC 1", "OSC 2", "OSC 3" } },   // default OSC 2
            // 21.15: SRC locked to DEST x ratio; FREE = the SRC's own FREQ. Last, so the controller
            // numbers of MODE / SRC / DEST stay. Order == mixRatioFactor (DSP/Oscillator.h).
            keepsOrder ({ "mixRatio",  "Ratio", "RATIO", ParamSpec::Kind::Choice, {}, 0.0f, { "FREE", "1/2", "1", "2", "3", "4", "5", "6", "7", "8" } }),
            // 21.16: SRC and DEST at 8 x the sample rate - less aliasing, more CPU. Off by default: the
            // sound of every older preset. A quality setting, so no automation lane and RANDOM keeps it.
            { "mixOversample", "Oversample", "HQ", ParamSpec::Kind::Bool },
        };
        m.params.back().automatable = false;
        m.bind = &bindCrossMod;
        m.foreign = { { "osc1On", ModuleSpec::Foreign::Use::Reads }, { "osc2On", ModuleSpec::Foreign::Use::Reads }, { "osc3On", ModuleSpec::Foreign::Use::Reads }, { "wavetableOn", ModuleSpec::Foreign::Use::Reads } };   // lit only when both operands are on
        return m;
    }
}
