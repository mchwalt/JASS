#pragma once
#include <JuceHeader.h>
#include <memory>
#include <typeindex>
#include <map>
#include "ModuleRegistry.h"   // isLayeredParamId

// What a module gets from whoever builds it (Story 2.5, P-MOD-4). A static spec cannot hold the
// parameter state, a component of its own or a service of the instrument - a module's `bind` hook
// (ModuleSpec::bind, <Name>Bind.h) asks this host for them. The host is GENERIC: it knows no module.
// Adding a module never edits this file; a module that needs instrument behaviour declares a small
// port struct in its own files and asks for it with port<T>().
//
// Two hosts exist: the editor's (one per layer) and the headless one of JASS_Render --selftest. No
// editor or processor header stands behind this interface, so a module file never includes one.
struct ModuleHost
{
    virtual ~ModuleHost() = default;

    virtual juce::AudioProcessorValueTreeState& apvts() = 0;

    // AD-16: the layer this host builds for ("" = A, "b" = B) and the other one.
    virtual juce::String layerPrefix() const = 0;
    juce::String otherLayerPrefix() const { return layerPrefix().isEmpty() ? juce::String (Modules::kLayerBPrefix) : juce::String(); }

    virtual bool hostedByDaw() const = 0;   // false = the standalone (REC, HOLD exist only there)

    // The host keeps a component the module built alive for as long as the rack's frames point at it
    // (AD-5: the editor owns lifetime, the module builds). Returns the same pointer, never nullptr.
    virtual juce::Component* own (std::unique_ptr<juce::Component> component) = 0;

    // A parameter id on this host's layer: only patch-module params exist per layer, an instrument
    // param (STEREO's outputMode, the sequencers) is the same for both.
    juce::String id (const juce::String& paramId) const        { return idOn (layerPrefix(), paramId); }
    juce::String otherId (const juce::String& paramId) const   { return idOn (otherLayerPrefix(), paramId); }
    std::atomic<float>* raw (const juce::String& paramId)      { return apvts().getRawParameterValue (id (paramId)); }

    // A module's own service interface, or nullptr when this host does not serve it.
    template <class Port> Port* port() { return static_cast<Port*> (findPort (typeid (Port))); }

    // Whoever builds the host offers a port: the instrument's side of a module's service interface.
    // The host itself stays generic - it only keeps the pointer under the port's type.
    template <class Port> void serve (Port* p) { ports[typeid (Port)] = p; }

protected:
    virtual void* findPort (std::type_index t)
    {
        const auto it = ports.find (t);
        return it != ports.end() ? it->second : nullptr;
    }
    std::map<std::type_index, void*> ports;

private:
    static juce::String idOn (const juce::String& pre, const juce::String& paramId)
    {
        return (pre.isNotEmpty() && Modules::isLayeredParamId (paramId)) ? pre + paramId : paramId;
    }
};
