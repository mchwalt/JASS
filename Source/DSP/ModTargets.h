#pragma once

// ── SINGLE SOURCE OF TRUTH for modulation targets (MOD MATRIX destinations) ──────────────────
// Add a target = ONE line in the table below. Everything is generated from it:
//   • the LFOTarget enum            (this file)
//   • the target count kCount        → ModMatrixConfig::kNumTargets, LiveModFeed size
//   • the persisted string names     → PresetIO kLfoTarget
//   • the DEST combo labels          → ModMatrixSpecs
//   • the target → module-enable map → PluginProcessor auto-enable
// The rack's ModTarget is a type alias for LFOTarget, so knobs/rings share the same vocabulary.
//
// The ONE thing not generated is the per-target DSP APPLY in SynthVoice: each target writes a
// different object/field with its own scale + clamp, so it is inherently object-specific (and
// must stay allocation-free on the audio thread). Adding a target => this table + one apply line.
//
// Dependency-free on purpose (no JUCE, no audio headers) so both the audio and UI layers can
// share it. APPEND-ONLY: new rows go at the END (indices are persisted in presets / DAW state).
//
//                       ENUM,               "PersistName",       "DEST Label",   "enableParamId"
#define JASS_MOD_TARGETS(X)                                                                       \
    X(Off,               "Off",              "Off",          "")                                  \
    X(Frequency,         "Frequency",        "Pitch",        "")                                  \
    X(Amplitude,         "Amplitude",        "Amplitude",    "")                                  \
    X(FilterCutoff,      "FilterCutoff",     "Cutoff",       "filterOn")                          \
    X(WavetablePosition, "WavetablePosition","WT Pos",       "wavetableOn")                       \
    X(FormantVowel,      "FormantVowel",     "Vowel",        "formantOn")                         \
    X(FilterResonance,   "FilterResonance",  "Resonance",    "filterOn")                          \
    X(WavefolderDrive,   "WavefolderDrive",  "Wavefold",     "wavefoldOn")                        \
    X(DelayTime,         "DelayTime",        "Delay Time",   "delayOn")                           \
    X(DelayMix,          "DelayMix",         "Delay Mix",    "delayOn")                           \
    X(ReverbMix,         "ReverbMix",        "Reverb Mix",   "reverbOn")                          \
    X(ChorusDepth,       "ChorusDepth",      "Chorus Depth", "chorusOn")                          \
    X(DistortionDrive,   "DistortionDrive",  "Dist Drive",   "distortionOn")                      \
    X(BitcrushMix,       "BitcrushMix",      "Bitcrush",     "bitcrushOn")                         \
    X(SubLevel,          "SubLevel",         "Sub Level",    "subOn")                             \
    X(OscDetune,         "OscDetune",        "Detune",       "")                                  \
    /* Epic 8.3 — full per-module coverage. Labels/enableId columns are now informational only    \
       (the MOD MATRIX combo + auto-enable are driven by ModMatrixCatalog); persist strings are   \
       used solely by the v4→v5 migration, which never encounters these new targets. Append-only.*/\
    X(WavetableFreq,     "WavetableFreq",    "WT Freq",      "wavetableOn")                       \
    X(WavetableAmp,      "WavetableAmp",     "WT Amp",       "wavetableOn")                       \
    X(FormantReso,       "FormantReso",      "Formant Reso", "formantOn")                         \
    X(FormantMix,        "FormantMix",       "Formant Mix",  "formantOn")                         \
    X(WavefolderSym,     "WavefolderSym",    "Wavefold Sym", "wavefoldOn")                        \
    X(WavefolderMix,     "WavefolderMix",    "Wavefold Mix", "wavefoldOn")                        \
    X(DistortionMix,     "DistortionMix",    "Dist Mix",     "distortionOn")                      \
    X(BitcrushBits,      "BitcrushBits",     "Bitcrush Bits","bitcrushOn")                        \
    X(BitcrushRate,      "BitcrushRate",     "Bitcrush Rate","bitcrushOn")                        \
    X(ChorusRate,        "ChorusRate",       "Chorus Rate",  "chorusOn")                          \
    X(ChorusMix,         "ChorusMix",        "Chorus Mix",   "chorusOn")                          \
    X(DelayFeedback,     "DelayFeedback",    "Delay FB",     "delayOn")                           \
    X(ReverbRoom,        "ReverbRoom",       "Reverb Room",  "reverbOn")                          \
    X(ReverbDamp,        "ReverbDamp",       "Reverb Damp",  "reverbOn")                          \
    X(OscFeedback,       "OscFeedback",      "Feedback",     "")                                  \
    X(OscVoices,         "OscVoices",        "Voices",       "")                                  \
    X(WavetableVoices,   "WavetableVoices",  "WT Voices",    "wavetableOn")                       \
    X(WavetableDetune,   "WavetableDetune",  "WT Detune",    "wavetableOn")                       \
    X(PhaserRate,        "PhaserRate",       "Phaser Rate",  "phaserOn")                          \
    X(PhaserDepth,       "PhaserDepth",      "Phaser Depth", "phaserOn")                          \
    X(PhaserFeedback,    "PhaserFeedback",   "Phaser FB",    "phaserOn")                          \
    X(PhaserMix,         "PhaserMix",        "Phaser Mix",   "phaserOn")                          \
    /* Per-VOICE generators/modulators previously missing from the matrix (append-only). NOISE     \
       level, KARPLUS amp/damp/stretch (FREQ is fixed at pluck time → intentionally NOT a target), \
       PITCH ENV amount. Applied in SynthVoice like the other per-voice targets. */                \
    X(NoiseLevel,        "NoiseLevel",       "Noise Level",  "noiseOn")                           \
    X(KarplusAmp,        "KarplusAmp",       "Karplus Amp",  "karplusOn")                         \
    X(KarplusDamping,    "KarplusDamping",   "Karplus Damp", "karplusOn")                         \
    X(KarplusStretch,    "KarplusStretch",   "Karplus Str",  "karplusOn")                         \
    X(PitchEnvAmount,    "PitchEnvAmount",   "Pitch Env Amt","pitchEnvOn")                        \
    /* GLOBAL master-bus targets (STEREO/MASTER/COMPRESSOR). Unlike everything above these run on  \
       the summed mix in PluginProcessor::processBlock, NOT per voice — so they are applied there  \
       at block rate from the GLOBAL uiLfo values (LFO sources only; Velocity/Envelope have no     \
       single global value). MasterTempo modulates the Tempo-Sync BPM (wobbling synced beats). */  \
    X(StereoWidth,       "StereoWidth",      "Stereo Width", "stereoOn")                          \
    X(StereoTime,        "StereoTime",       "Stereo Time",  "stereoOn")                          \
    X(MasterVol,         "MasterVol",        "Master Vol",   "masterOn")                          \
    X(MasterTempo,       "MasterTempo",      "Master Tempo", "masterOn")                          \
    X(CompThreshold,     "CompThreshold",    "Comp Thresh",  "compOn")                            \
    X(CompRatio,         "CompRatio",        "Comp Ratio",   "compOn")                            \
    X(CompAttack,        "CompAttack",       "Comp Attack",  "compOn")                            \
    X(CompRelease,       "CompRelease",      "Comp Release", "compOn")                            \
    X(CompMakeup,        "CompMakeup",       "Comp Makeup",  "compOn")                            \
    /* Spatialization (Epic 10): per-generator stereo PAN as a mod target (auto-panning). OscPan is  \
       per-oscillator (oscIndex-scoped, like Frequency); the others are per generator. Only audible   \
       in Stereo-Pan output mode. Applied in SynthVoice by re-deriving the per-generator pan gains.*/ \
    X(OscPan,            "OscPan",           "Pan",          "")                                  \
    X(SubPan,            "SubPan",           "Sub Pan",      "subOn")                             \
    X(NoisePan,          "NoisePan",         "Noise Pan",    "noiseOn")                           \
    X(KarplusPan,        "KarplusPan",       "Karplus Pan",  "karplusOn")                         \
    X(WavetablePan,      "WavetablePan",     "WT Pan",       "wavetableOn")                       \
    /* SAMPLER (Story 12.1): per-voice level + pan (pan offsets BOTH stereo sub-sources). */      \
    X(SamplerLevel,      "SamplerLevel",     "Sampler Level","samplerOn")                         \
    X(SamplerPan,        "SamplerPan",       "Sampler Pan",  "samplerOn")                         \
    /* Feedback-FM completion: self-FM depth on the WAVETABLE and SUB generators, matching the    \
       per-oscillator OscFeedback target that shipped with the OSC FB knob. */                    \
    X(WavetableFeedback, "WavetableFeedback","WT FB",        "wavetableOn")                       \
    X(SubFeedback,       "SubFeedback",      "Sub FB",       "subOn")                             \
    /* GRAIN (Story 17.1): the cloud's three dimensions + amp + pan, per voice. GrainPitch is the  \
       CENTRE of the per-grain pitch draw in semitones (the PITCH knob is the spread), so a slow    \
       source on it with QUANT on walks the cloud up a scale. Applied in SynthVoice; a new grain     \
       reads the modulated values at spawn time, grains in flight keep theirs. */                   \
    X(GrainPosition,     "GrainPosition",    "Grain Pos",    "grainOn")                           \
    X(GrainSize,         "GrainSize",        "Grain Size",   "grainOn")                           \
    X(GrainPitch,        "GrainPitch",       "Grain Pitch",  "grainOn")                           \
    X(GrainAmp,          "GrainAmp",         "Grain Amp",    "grainOn")                           \
    X(GrainPan,          "GrainPan",         "Grain Pan",    "grainOn")                           \
    /* OSC ROUND (Story 21.11): the pitch-tracked softening, per oscillator (oscIndex-scoped, like   \
       OscFeedback) and on "Alle OSC". Applied in SynthVoice like FB. */                            \
    X(OscRound,          "OscRound",         "Round",        "")                                  \
    /* FILTER DRIVE (Story 21.1): the saturation into the filter, per voice, like RESO. */          \
    X(FilterDrive,       "FilterDrive",      "Filter Drive", "filterOn")                          \
    /* OSC DUAL (Story 21.2): the detune of an oscillator's left / right pair and how far the pair  \
       spreads around its PAN - per oscillator (oscIndex-scoped) and on "Alle OSC", like ROUND. */   \
    X(OscDual,           "OscDual",          "Dual",         "")                                  \
    X(OscWidth,          "OscWidth",         "Width",        "")                                  \
    /* COMB (Story 21.17): the tuned comb filter, per voice. TUNE moves +/- 4 octaves at full. */   \
    X(CombTune,          "CombTune",         "Comb Tune",    "combOn")                            \
    X(CombFeedback,      "CombFeedback",     "Comb FB",      "combOn")                            \
    X(CombDamp,          "CombDamp",         "Comb Damp",    "combOn")                            \
    X(CombMix,           "CombMix",          "Comb Mix",     "combOn")

// Off = 0 (slot inactive / no ring). Order == the table above.
enum class LFOTarget
{
   #define X(name, persist, label, enable) name,
    JASS_MOD_TARGETS(X)
   #undef X
};

namespace ModTargets
{
    inline constexpr int kCount =
       #define X(a, b, c, d) + 1
        JASS_MOD_TARGETS(X)
       #undef X
        ;

    // Persisted enum-string name for a target index (canonical; used in .jass presets).
    inline const char* persist (int i)
    {
        static const char* const a[] = {
           #define X(name, persist, label, enable) persist,
            JASS_MOD_TARGETS(X)
           #undef X
        };
        return (i >= 0 && i < kCount) ? a[i] : "";
    }

    // Human label shown in the MOD MATRIX DEST combo.
    inline const char* label (int i)
    {
        static const char* const a[] = {
           #define X(name, persist, label, enable) label,
            JASS_MOD_TARGETS(X)
           #undef X
        };
        return (i >= 0 && i < kCount) ? a[i] : "";
    }

    // APVTS enable-param id of the module a target drives ("" = none / global voice param).
    inline const char* enableId (int i)
    {
        static const char* const a[] = {
           #define X(name, persist, label, enable) enable,
            JASS_MOD_TARGETS(X)
           #undef X
        };
        return (i >= 0 && i < kCount) ? a[i] : "";
    }
}
