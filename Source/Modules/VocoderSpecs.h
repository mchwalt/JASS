#pragma once
#include "ModuleSpec.h"

// VOCODER (Story 21.19). Step A: the module records a take from the microphone into the sample
// library (REC in its title bar, standalone only; Samples/Vocoder) - SAMPLER plays the takes.
// The filter bank that lets a take shape the layer's sound, and LIVE, follow in steps B and C;
// until then the module does not change the sound.
namespace Modules
{
    void bindVocoder (rack::ModuleDescriptor&, ModuleHost&);   // VocoderBind.h

    inline ModuleSpec vocoder()
    {
        ModuleSpec m;
        m.layered = true;   // AD-16: part of the patch — exists for layer A and (prefix b) layer B
        m.id = "vocoder"; m.title = "VOCODER"; m.persistObject = "Vocoder"; m.enableParamId = "vocoderOn";
        m.type = rack::ModuleType::Processor; m.zone = rack::Zone::Processing; m.size = rack::SizeClass::W6H1;   // title + REC + the A / B switch need the width
        m.defaultVisible = false;   // hidden until switched on: the stock rack is the Init set
        m.params = {
            { "vocoderOn", "Enabled", "", ParamSpec::Kind::Bool },
        };
        m.bind = &bindVocoder;
        return m;
    }
}
