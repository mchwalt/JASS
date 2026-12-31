#pragma once
#include "ParamSpec.h"
#include "../UI/rack/ModuleDescriptor.h"
#include <functional>

// UI half of the module-spec system: the full ModuleSpec (params + UI placement + optional hooks)
// and the rack-descriptor generator. Pulls the rack headers, so this is included by the UI layer
// and by the per-module <Name>Specs.h headers — NOT by Parameters.h (which uses ParamSpec.h only).

struct ModuleHost;   // ModuleHost.h - what a bind hook asks for the parameter state, components, ports

struct ModuleSpec
{
    juce::String id;             // stable slug ("filter") — help id + layout key
    juce::String helpId;         // online-help slug; empty => id. Instanced modules share one text
                                 // (LFO 1..4 => "lfo", OSC 1..3 => "osc1") instead of duplicating help.
    juce::String title;          // display title ("FILTER")
    juce::String persistObject;  // .synthy object key ("Filter") — for the future nested format
    juce::String enableParamId;  // id of the Bool param that is the header on/off ("" => always on)
    rack::ModuleType type {};
    rack::Zone       zone {};
    rack::SizeClass  size {};
    bool defaultVisible = true;
    bool alignRight = false;     // pack right within the zone row (MASTER BUS: STEREO/MASTER/COMPRESSOR)
    bool lockedWhenHosted = false;   // AD-13: in a DAW the host owns what this module sets (MASTER) - its frame is locked there
    // Frame facts that are plain data (Story 2.5): they belong to the module, not to the editor.
    bool visualOnly = false;             // nothing can be heard from it (OSCILLOSCOPE, SPECTRUM): hiding frees its height
    bool pinnedOnReset = false;          // back on screen after every MODULES reset (LAYERS)
    std::vector<juce::String> showsWith; // modules put on screen with this one in MODULES, should they be missing (GRAIN: SAMPLER holds its SET)
    juce::String    collapseTitle;       // header latch that folds the module's display away ("WAVE", "CURVE"); empty = none
    rack::SizeClass collapsedSize = rack::SizeClass::W4H1;
    bool            startCollapsed = false;
    // AD-16 (Story 21.5): a PATCH module — it exists once per layer. Layer A keeps the ids as written,
    // layer B gets the same params with every id prefixed "b" (createParameterLayout's second walk).
    // false = an INSTRUMENT module (master bus, sequencers, boxes, displays, keyboard): one for both.
    bool layered = false;
    std::vector<ParamSpec> params;

    // Optional DISPLAY order (16.2): when non-empty, the body is built from THESE param ids, in
    // THIS order — decoupling what the user sees from the params vector, whose order is the
    // append-only registration contract. Grew out of the 48-step STEP SEQ: steps 33..48 register
    // at the END (old DAW state keeps its indices) but must DISPLAY between step 32 and the
    // global knobs. An empty string is a spacer cell (an empty Caption) — one blank cell between
    // the figure and the globals keeps the rows aligned and the border readable. Ids listed here
    // must exist and be showInBody; anything not listed gets no body cell.
    std::vector<juce::String> bodyOrder;

    // Story 2.5 (P-MOD-4): the module completes its own descriptor where data cannot say it - the
    // predicates that grey a control, list providers, actions, its own components. Declared beside
    // the spec (<Name>Specs.h), defined in <Name>Bind.h, which only ModuleBuild.cpp compiles. Runs
    // after the body was built from the params, with this layer's ids already in place.
    std::function<void (rack::ModuleDescriptor&, ModuleHost&)> bind;

    // P-MOD-5: parameters of OTHER modules this module shows, reads or writes - layer A's ids (a
    // layered parameter is meant on the module's own layer unless the id carries the "b" itself).
    // The selftest checks that every id is a parameter and that a control bound to a parameter the
    // module does not own is declared Shows.
    struct Foreign { juce::String paramId; enum class Use { Shows, Reads, Writes } use; };
    std::vector<Foreign> foreign;
};

// Build the rack UI descriptor from a spec: the enable Bool becomes the header toggle; every other
// param becomes a body element (Choice=>Combo, Bool=>Toggle, Float/Int=>Knob + optional ring /
// FREQ-transform). What data cannot say - predicates, providers, actions, displays - is the bind's.
inline rack::ModuleDescriptor makeModuleDescriptor (const ModuleSpec& m)
{
    rack::ModuleDescriptor d;
    d.sizeClass = m.size; d.type = m.type; d.defaultZone = m.zone;
    d.defaultVisible = m.defaultVisible; d.id = m.id; d.helpId = m.helpId; d.title = m.title;
    d.enableParam = m.enableParamId;
    d.alignRight = m.alignRight; d.lockedWhenHosted = m.lockedWhenHosted;
    d.visualOnly = m.visualOnly; d.pinnedOnReset = m.pinnedOnReset; d.showsWith = m.showsWith;
    d.collapseTitle = m.collapseTitle; d.collapsedSize = m.collapsedSize; d.startCollapsed = m.startCollapsed;

    auto emit = [&d, &m] (const ParamSpec& p)
    {
        if (p.id == m.enableParamId || ! p.showInBody) return;   // enable bool / hidden params: no body cell
        if (p.kind == ParamSpec::Kind::Choice)
        {
            rack::Combo c { p.id, p.uiLabel, p.displayChoices.isEmpty() ? p.choices : p.displayChoices };
            c.keepOrder = p.keepOrder;   // 7.11: the order is the meaning - else the list is by name
            c.lead = p.lead;
            d.body.push_back (c);
        }
        else if (p.kind == ParamSpec::Kind::Bool)
            d.body.push_back (rack::Toggle { p.id, p.uiLabel });
        else
        {
            rack::Knob k { p.id, p.uiLabel };
            k.modTarget = p.modTarget;   // same type now (rack::ModTarget is an alias for LFOTarget)
            k.textFromValue = p.textFromValue;   // optional spec-level read-out (LFO RATE in seconds)
            k.valueFromText = p.valueFromText;   // ...and its inverse for the editable value box
            if (p.freqDisplay)
            {
                k.toDisplay   = [] (double base,  double ratio) { return base  * ratio; };
                k.fromDisplay = [] (double shown, double ratio) { return shown / ratio; };
            }
            d.body.push_back (k);
        }
    };
    if (m.bodyOrder.empty())
    {
        for (const auto& p : m.params)
            emit (p);
    }
    else
    {
        // Explicit display order (16.2): the params vector stays the registration contract,
        // this list is what the eye gets. "" = a spacer cell.
        for (const auto& id : m.bodyOrder)
        {
            if (id.isEmpty()) { d.body.push_back (rack::Caption { {} }); continue; }
            // "step:<n>" (AD-14): a PATTERN cell — a knob bound to a PatternStore figure (steps[lane]), no
            // parameter behind it. Captioned with its number, like the step knobs always were.
            if (id.startsWith ("step:"))
            {
                const int n = id.substring (5).getIntValue();
                rack::Knob k { {}, juce::String (n) };
                k.patternStep = n - 1;
                d.body.push_back (k);
                continue;
            }
            for (const auto& p : m.params)
                if (p.id == id) { emit (p); break; }
        }
    }
    return d;
}
