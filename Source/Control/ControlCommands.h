#pragma once

class ControlChannel;
class SynthyProcessor;

// Story 19.1 stage 1 - the control channel's commands (app, param, module, preset, sampler,
// pattern, note, state, rack, reset). Each one acts through the same path the UI takes; the list
// and the protocol are in docs/DEVELOPER_GUIDE.md. Every handler runs on the message thread (or,
// for sampler.wait, reaches it through the channel), never on the audio thread.
namespace ControlCommands
{
    void registerAll (ControlChannel& channel, SynthyProcessor& processor);
}
