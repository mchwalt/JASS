#pragma once
#include <JuceHeader.h>
#include <array>
#include <cstdint>

// MIDI router in front of the two patch engines (AD-16 rule 6, Story 21.5).
//
//   LAYER  every note to A and B.
//   SPLIT  below the split note to B (left hand), from it up to A.
//
// A note-off goes where ITS note-on went — the router remembers, per channel and note, which
// layers a note-on reached. Moving the split point or switching LAYER/SPLIT while keys are held
// therefore never hangs a voice. The step preview goes to the focused layer, the HOLD drone's
// notes to the layer of their HOLD side (22.18; without SPLIT the focused one). Each layer's ARP /
// STEP SEQ plays on its own channel (Story 21.7; one per layer since 21.8), routed to that layer,
// not by pitch — an arpeggio crossing the split note stays in its layer. The keys on channel 1 are
// the live hand; a layer whose pattern is running takes none of them (liveBlock), so a key plays
// a layer live OR feeds its pattern. 22.20: a keyboard pinned to a layer (its notes arrive on its
// carrier channel, pinAMask / pinBMask) always plays that layer - the selection and the split are
// for the following keys; the carriers of following keyboards are live keys like channel 1
// (liveMask). Everything that is not a note (all-notes-off, controllers) reaches both.
//
// Audio thread only. No allocation: the two output buffers are the caller's, pre-sized.
class LayerRouter
{
public:
    enum Dest : std::uint8_t { kNone = 0, kA = 1, kB = 2, kBoth = 3 };

    struct Settings
    {
        bool playA         = true;    // the layers that take NEW notes: the selection (A, B or
        bool playB         = false;   // both), and both in a Split
        bool split         = false;   // with both: false = every key to both (A+B)
        int  splitNote     = 48;
        bool focusB        = false;   // the step preview goes to the edited layer (the drone: droneBLo/Hi)
        int  patternChannelA = 14;    // layer A's ARP / STEP SEQ (21.8: one channel per layer)
        int  patternChannelB = 13;    // layer B's
        std::uint8_t liveBlock = kNone;   // layers whose pattern runs: they take no live notes (21.8)
        int  droneChannel  = 16;
        std::uint64_t droneBLo = 0, droneBHi = 0;   // 22.18: the drone notes for B (HOLD's sides); the rest to A
        int  auditionChannel = 15;
        int  auditionChannelB = 12;   // 21.8: layer B's STEP SEQ preview — always to B
        // 22.20: bit `channel` - the live keys (channel 1 and the device carriers: a running
        // figure takes them), and the carriers of keyboards pinned to A / to B.
        std::uint32_t liveMask = 1u << 1;
        std::uint32_t pinAMask = 0, pinBMask = 0;
    };

    // B off: nothing is copied — the caller hands `in` to layer A untouched (bit-exact pre-AD-16
    // path); the router only keeps its note memory current, so a note held while B is switched
    // on still finds its note-off.
    void track (const juce::MidiBuffer& in)
    {
        for (const auto meta : in)
            remember (meta.getMessage(), kA);
    }

    void route (const juce::MidiBuffer& in, juce::MidiBuffer& toA, juce::MidiBuffer& toB, const Settings& s)
    {
        toA.clear();
        toB.clear();
        for (const auto meta : in)
        {
            const auto m  = meta.getMessage();
            const int  sp = meta.samplePosition;
            std::uint8_t d = kBoth;
            if (m.isNoteOn())
            {
                d = destForNoteOn (m, s);
                remember (m, d);
            }
            else if (m.isNoteOff())
            {
                d = slot (m);
                if (d == kNone) d = kA;   // never routed (cannot happen after track/route) — A, as before AD-16
                slot (m) = kNone;
            }
            else
            {
                if (m.isAllNotesOff() || m.isAllSoundOff())
                    forgetChannel (m.getChannel());
            }
            if (d & kA) toA.addEvent (m, sp);
            if (d & kB) toB.addEvent (m, sp);
        }
    }

    void reset() { for (auto& ch : held) ch.fill (kNone); }

    // Did a note-on of this note reach a layer and is it still held there? (21.7: a key the
    // pattern swallowed never did — its note-off is swallowed too; a key that played live keeps
    // its note-off, whatever the pattern does meanwhile.)
    bool isRouted (int channel, int note) const
    {
        return held[(size_t) juce::jlimit (1, 16, channel) - 1][(size_t) (note & 127)] != kNone;
    }

private:
    std::uint8_t destForNoteOn (const juce::MidiMessage& m, const Settings& s) const
    {
        const int ch = m.getChannel();
        if (ch == s.droneChannel)
        {
            const int n = m.getNoteNumber();
            return (((n < 64 ? s.droneBLo : s.droneBHi) >> (n & 63)) & 1u) != 0 ? kB : kA;
        }
        if (ch == s.auditionChannel)
            return s.focusB ? kB : kA;
        if (ch == s.auditionChannelB)
            return kB;
        if (ch == s.patternChannelA) return kA;
        if (ch == s.patternChannelB) return kB;
        // 22.20: a pinned keyboard plays its layer whatever the selection and the split - unless
        // that layer's running figure takes its keys, as it takes channel 1's.
        if ((s.pinBMask >> ch) & 1u) return (std::uint8_t) (kB & ~s.liveBlock);
        if ((s.pinAMask >> ch) & 1u) return (std::uint8_t) (kA & ~s.liveBlock);
        std::uint8_t d;
        if (s.playA && s.playB)
            d = ! s.split ? kBoth : (m.getNoteNumber() < s.splitNote ? kB : kA);
        else
            d = s.playB ? kB : kA;
        if ((s.liveMask >> ch) & 1u) d = (std::uint8_t) (d & ~s.liveBlock);   // the live keys only (as the chord filter); kNone = the pattern's
        return d;
    }

    void remember (const juce::MidiMessage& m, std::uint8_t d)
    {
        if (m.isNoteOn())        slot (m) = (std::uint8_t) (slot (m) | d);
        else if (m.isNoteOff())  slot (m) = kNone;
        else if (m.isAllNotesOff() || m.isAllSoundOff()) forgetChannel (m.getChannel());
    }

    std::uint8_t& slot (const juce::MidiMessage& m)
    {
        return held[(size_t) juce::jlimit (1, 16, m.getChannel()) - 1][(size_t) (m.getNoteNumber() & 127)];
    }

    void forgetChannel (int channel)
    {
        held[(size_t) juce::jlimit (1, 16, channel) - 1].fill (kNone);
    }

    std::array<std::array<std::uint8_t, 128>, 16> held {};
};
