#pragma once
#include "ModuleSpec.h"

// UI-side aggregation: pulls every per-component header and lists all spec-driven modules. Used by
// the editor (to build rack descriptors) and by ModuleRegistry.cpp (to add APVTS params). Add a
// module here + its <Name>Specs.h include as it is migrated off the hand-written code.
#include "FilterSpecs.h"
#include "CompressorSpecs.h"
#include "StereoSpecs.h"
#include "MasterSpecs.h"
#include "SubSpecs.h"
#include "NoiseSpecs.h"
#include "FormantSpecs.h"
#include "DistortionSpecs.h"
#include "WavefoldSpecs.h"
#include "BitcrushSpecs.h"
#include "PhaserSpecs.h"
#include "ChorusSpecs.h"
#include "CombSpecs.h"
#include "VocoderSpecs.h"
#include "DelaySpecs.h"
#include "ReverbSpecs.h"
#include "ArpeggiatorSpecs.h"
#include "GlideSpecs.h"
#include "PitchEnvSpecs.h"
#include "OscSpecs.h"
#include "CrossModSpecs.h"
#include "LfoSpecs.h"
#include "ModMatrixSpecs.h"
#include "KarplusSpecs.h"
#include "WavetableSpecs.h"
#include "AdsrSpecs.h"
#include "DisplaySpecs.h"
#include "PresetBankSpecs.h"
#include "SamplerSpecs.h"
#include "StepSeqSpecs.h"
#include "PercSpecs.h"
#include "ChaosSpecs.h"
#include "GrainSpecs.h"
#include "LayersSpecs.h"

namespace Modules
{
    inline std::vector<ModuleSpec> all()
    {
        return {
            filter(), compressor(), stereo(), master(), sub(), noise(),
            formant(), distortion(), wavefold(), bitcrush(), phaser(), chorus(),
            delay(), reverb(), arpeggiator(), glide(), pitchEnv(),
            osc(1), osc(2), osc(3), crossmod(), lfo(1), lfo(2), lfo(3), lfo(4), modMatrix(),
            string(), wavetable(), adsr(), oscilloscope(), spectrum(), keyboard(),
            // Registration order below is the ORDER THE SPECS ARE WALKED (preset read/write); the
            // host-facing APVTS order is sorted by zone + title in createParameterLayout (18.5) —
            // VST3 ids are hashes of the id strings, so neither order is an index contract.
            presetBank(),   // appended LAST (historical: kept the APVTS order append-only; UI order comes from buildRack)
            sampler(),      // Story 12.1 — appended after presetBank for the same reason
            stepSeq(),      // Story 15.1 — appended last, same append-only reason
            perc(),         // Story 16.1 — ditto (140 params; append-only keeps old presets valid)
            chaos(),        // LFO expansion — ditto (Lorenz mod source)
            grain(),        // Story 17.1 — ditto (granular cloud on the SAMPLER's set)
            // bass() (Story 20.2) removed 2026-11-23: layer B with its own STEP SEQ replaces the box (AD-16)
            layers(),       // Story 21.5 (AD-16) — split on/off, split note, focus, level/balance
            comb(),         // Story 21.17 — ditto (comb filter tuned to the played note)
            vocoder(),      // Story 21.19 — ditto (records takes; the bank follows)
        };
    }
}
