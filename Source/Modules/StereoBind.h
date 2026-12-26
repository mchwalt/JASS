#pragma once
#include "BindTools.h"
#include "../DSP/ChannelStrip.h"   // OutputMode

// STEREO: WIDTH / TIME drive the Haas widener, which ONLY runs in Pseudo-Stereo; ROOM drives the
// Kunstkopf early-reflection stage (Story 10.4), which ONLY runs in Kunstkopf. In every other output
// mode the DSP ignores them, so the knobs are greyed there instead of sitting there looking live.
void Modules::bindStereo (rack::ModuleDescriptor& d, ModuleHost& host)
{
    namespace P = Parameters::ID;
    auto* mode = host.raw (P::outputMode);
    auto pseudoOnly    = [mode] { return (int) mode->load() == (int) OutputMode::PseudoStereo; };
    auto kunstkopfOnly = [mode] { return (int) mode->load() == (int) OutputMode::Kunstkopf; };
    if (auto* k = bindTools::knob (d, P::stereoWidth)) k->activeWhen = pseudoOnly;
    if (auto* k = bindTools::knob (d, P::stereoTime))  k->activeWhen = pseudoOnly;
    if (auto* k = bindTools::knob (d, P::hrtfRoom))    k->activeWhen = kunstkopfOnly;
}
