#pragma once
#include <JuceHeader.h>
#include <vector>
#include <memory>

// AUDIO-safe registry declaration. Parameters.h includes ONLY this (no UI headers) and calls
// createParameterLayout() to get every spec-driven module's APVTS parameters, one parameter group
// per module. The definition lives in ModuleRegistry.cpp, which pulls the UI-side per-module
// headers (AllModules.h).
namespace Modules
{
    juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

    // Nested .synthy (v3): each module writes/reads ONE object keyed by its persistObject, whose
    // fields are the params keyed by persistKey. Choice values are stored as their canonical
    // choice string; bools as bool; floats/ints as numbers. Spec-driven — no hand field lists.
    // Writes/reads layer A and the instrument modules on ONE object — the preset root up to v10
    // (readers still take that shape); v11 writes Instrument / LayerA separately via
    // writeInstrumentState / writeLayerState.
    void writeState (juce::AudioProcessorValueTreeState& apvts, juce::DynamicObject& root);
    void readState  (juce::AudioProcessorValueTreeState& apvts, const juce::var& root);

    // ── AD-16 (Story 21.5): layers ──────────────────────────────────────────────────────────
    // The id prefix of layer B's copy of every patch-module parameter ("filterCutoff" → "bfilterCutoff").
    inline const char* const kLayerBPrefix = "b";
    // Is `id` (a layer-A id, unprefixed) a parameter of a patch module, i.e. does it exist per layer?
    // False for instrument modules (master bus, sequencers, boxes, displays, keyboard, LAYERS).
    bool isLayeredParamId (const juce::String& id);
    // Every patch-module parameter id, unprefixed (layer A's spelling), in spec order.
    const juce::StringArray& layeredParamIds();
    // The plain value a parameter reads as from a file that has its module but not its key
    // (ParamSpec::absentInFile), by its unprefixed id; below 0 = the parameter has none.
    float absentInFileValue (const juce::String& id);
    // Is `id` (unprefixed) the on/off switch of a patch module (oscOn1, filterOn, ...)? Linked editing
    // leaves these alone: in A+B a module's switch acts on the layer on screen (maintainer 2026-11-23).
    bool isLayeredEnableParamId (const juce::String& id);
    // Story 19.1 (control channel): a module's on/off parameter by its module id ("filter", "osc1",
    // "envelopeadsr"), layer A's spelling; "" = no such module, or one without a switch. `layered`
    // (optional) says whether the module exists per layer (layer B's switch is then "b" + the id).
    juce::String moduleEnableParamId (const juce::String& moduleId, bool* layered = nullptr);
    // Every module with its switch ("" = none) and all its parameter ids, in layer A's spelling
    // (RANDOM leaves the knobs of the modules alone that its roll switches off).
    struct ModuleParams { juce::String id, enableId; juce::StringArray paramIds; };
    std::vector<ModuleParams> moduleParams();
    // Story 19.1: is `id` a module's on/off switch in layer A's spelling (filterOn, percOn, ...)?
    bool isModuleEnableParamId (const juce::String& id);
    // The patch modules only, ids prefixed with `prefix`, persisted under the SAME object and field
    // names as layer A — so a layer is "a preset's patch part", wherever it is stored (`LayerB`).
    void writeLayerState (juce::AudioProcessorValueTreeState& apvts, const juce::String& prefix, juce::DynamicObject& root);
    // FormatVersion 11: the instrument modules only (master bus, sequencers, boxes, displays,
    // keyboard, LAYERS) — the preset's "Instrument" object.
    void writeInstrumentState (juce::AudioProcessorValueTreeState& apvts, juce::DynamicObject& root);
    void readInstrumentState  (juce::AudioProcessorValueTreeState& apvts, const juce::var& root);
    void readLayerState  (juce::AudioProcessorValueTreeState& apvts, const juce::String& prefix, const juce::var& root);
    // The patch modules' object names ("Osc1", "StepSeq", ...) — and one of them read alone into the
    // layer `prefix` names, from `root[persistObject]` (Story 21.8: a module that became layered
    // after FormatVersion 11 still sits in a v11 file's "Instrument"; PresetIO reads it from there).
    juce::StringArray layeredPersistObjects();
    void readLayerModule (juce::AudioProcessorValueTreeState& apvts, const juce::String& prefix,
                          const juce::String& persistObject, const juce::var& root);
}
