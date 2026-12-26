#pragma once
#include <JuceHeader.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <vector>
#include "PresetIO.h"                  // jassFolder()
#include "ControllerProfileFiles.h"    // embedded factory profiles (juce_add_binary_data)
#include "../Modules/ModuleRegistry.h" // isLayeredParamId, kLayerBPrefix

// Story 22.1: controller profiles — which hardware knob / fader (MIDI CC) moves which parameter.
//
// A profile is a JSON file in %AppData%\JASS\Controllers\ (configuration as a file, never code):
//
//   { "name": "MiniLab 3", "match": "Minilab3",
//     "controls": [ { "name": "Knob 1", "cc": 74, "channel": 0, "param": "filterCutoff" }, ... ] }
//
// `channel` 0 = any, 1..11 = that channel only (12..16 are reserved by JASS and never read);
// `param` is the layer-A id (or a special target, below); an optional `"layer": "A" | "B"` pins the entry to one layer, without
// it the entry follows the A | B | A+B focus. A malformed entry or an unknown id is skipped with a
// DBG line — the rest of the profile still works; an unparsable file is not offered at all.
//
// Pure and message-thread only: the processor captures raw CC values on the audio thread and hands
// them to resolve() from a message-thread timer (see SynthyProcessor::pollControllers). Nothing in
// here is touched by the audio thread, so it needs no lock. Testable without a device
// (JASS_Render --selftest, controllerChecks).
//
// Story 22.5: `param` may also be a special target instead of a parameter id:
//
//   "@module:1" .. "@module:7"  the n-th control of the selected module's current bank; an optional
//                               "fallback": "<param id>" is what the entry moves while no module is
//                               selected (the fixed 22.1 mapping)
//   "@select"                   turning it right / left selects the next / previous module; while
//                               Shift is held, the next / previous bank. Relative. With
//                               "takeover": "jump" (Story 22.21, for a knob whose ends send 0 / 127
//                               only once and nothing beyond, the MPK Mini IV): kJumpModuleStep of
//                               travel is one module, reaching 127 / 0 jumps to the last / first
//                               module; with Shift the bank steps per kBankStep, wrapping round past
//                               the last / first - so the knob's end is never a wall
//   "@shift"                    the controller's momentary Shift (CC >= 64 = held); several entries
//                               are the same Shift (a device may use one CC per program)
//   "@tempoFine"                a relative encoder (binary offset 64): TEMPO +-1 BPM per message
//   "@power"                    a button: each press (CC >= 64) switches the selected module on or
//                               off (its enable switch); several entries, one per device program
//
// Story 22.6: transport buttons, presses like "@power" (standalone only, as every controller path):
//
//   "@play"                     PERC's STOP latch released (it starts on step 1) and every STEP SEQ
//                               that is switched on restarted with the root it had at the last stop
//                               (or the one its preset brought). Never switches a module on;
//                               nothing changes while running
//   "@stop"                     what SPACE does (every latched figure stops) plus PERC's STOP latch;
//                               ends a step recording started with "@record"
//   "@record"                   toggles STEP SEQ step recording (15.4): the write cursor on step 1
//                               of the focused layer's STEP SEQ (A+B: A), or away again
//   "@tap"                      tap tempo: the average of the last taps sets MASTER TEMPO (whole
//                               BPM, 40..250); a pause of kTapGapMs starts a new count
//   "@playStop"                 Story 22.21: one STOP/PLAY button - "@stop" while anything runs
//                               (PERC on and not held, a figure sounding, a recording armed), else
//                               "@play"
//
// Story 22.21: an optional top-level `"device": "<name>"` ties the profiles of one device's inputs
// together: slots whose profiles name the same device share Shift (the MPK Mini IV sends SHIFT on
// its DAW port, knob 8 on its MIDI port). Without it Shift belongs to its keyboard.
//
// Story 22.22 (the MPK Mini IV in DAW mode), optional top-level keys:
//
//   "display": "mpkmini4"       JASS writes the MPK Mini IV's display (three rows) over the output
//                               whose name holds "match" and "displayPort", and keeps the device in
//                               DAW mode (its display takes text only there, measured 2026-12-14)
//   "displayPort": "DAW Port"   the part of the port name that carries the display; without it no feed
//   "padPort": "MIDI Port"      the input whose name holds it plays the pads; the drum-channel pads of
//                               the device's other inputs (copies) are swallowed - only while an input
//                               of the same "device" holding padPort is there
//
// Story 22.8: a control never writes its position, it moves the value it finds. How is the entry's
// optional "takeover":
//
//   "scale"    (the default, safe for unknown hardware) anything with physical ends, a fader: moved
//              up by a share of its remaining way up, the value rises by the same share of its own
//              remaining way (down likewise) - so both meet at the ends, top = maximum, always
//   "encoder"  an endless knob: what it was turned by is added to the value; its full travel (127
//              steps) is the parameter's full range. At its end it keeps sending 127 / 0 while
//              turned further - that keeps moving the value
//   "jump"     the 22.1 behaviour, an explicit opt-out: the position is the value; on an "@select"
//              entry (22.21): steps whose knob end jumps to the first / last module, see "@select" above
//   "relative" (22.22) an endless knob sending two's-complement steps (1, 2, 3 = right, 127, 126 =
//              left; the MPK Mini IV in DAW mode): the steps are added up like "encoder" travel, from
//              the very first message; on "@select" kRelModuleStep of travel is one module (clamped),
//              with Shift kBankStep one bank, wrapping round
//
// The first message of a control (its position is not known yet) moves nothing.
//
// Story 22.3: an optional top-level `"drumChannel": 1..11` (0 or missing = none) names the channel
// the controller's pads send notes on (GM: 10). Its notes never reach the synth; they play PERC -
// pads 1-8 fire lanes 1-8, in either pad bank (notes 36-43 and 44-51); see padLane().
// An optional `"padMap": "note"` maps by sound instead: a note fires the lane whose NOTE it is (a
// GM drum pad's snare, 38, plays the snare lane) - the Generic (GM) profile carries it, so another
// keyboard's pads play PERC much like the MiniLab's (maintainer 2026-11-28). Default "position".
//
// Story 22.7: an optional top-level `"pads": [ { "name": ..., "note": 44, "target": "@seqA" } ]`
// makes pads FUNCTION pads. Story 22.26: each has ONE function - "@seqA" / "@seqB" Record of that
// layer's STEP SEQ, "@perc" PERC's Record, "@percStop" and "@percPlay" its Stop and Play. What a
// press does is read from the module's actual state (padAction); 22.7's cycle is gone.
// A profile that declares any plays PERC from ONE pad bank (notes 36-43; with "padMap": "note" no
// note from 44 up plays a lane): the other bank's notes never reach PERC - an undeclared one there
// does nothing. The notes come on "drumChannel"; without one there are no function pads and no
// lights. An optional `"padLeds": "minilab3"` paints the MiniLab 3's bank-B pads - notes 44-51
// only; a pad elsewhere acts but is never lit - with the state (padColour, over the device's DAW
// SysEx) - and writes the MiniLab's display (Story 22.13, also without function pads); with the
// MPK Mini IV's "display" (22.22) the only MIDI JASS sends. An unknown target, a
// bad note or a second entry for one note is skipped with a DBG line.
//
// A bank is up to seven controls ("page" is taken by the step pages of STEP SEQ / PERC); which
// bank a control lies in comes with the pushed control (ModuleControl::bank).
class ControllerProfiles
{
public:
    // Channels 12..16 carry JASS's own traffic (drone 16, step previews 15 / 12, pattern channels
    // 14 / 13) — never controller input.
    static constexpr int kFirstReservedChannel = 12;
    static bool isControllerChannel (int channel) noexcept { return channel >= 1 && channel < kFirstReservedChannel; }

    static constexpr const char* kGenericName = "Generic (GM)";   // the fallback when no "match" fits

    static constexpr int kBankSize = 7;                            // controls per bank (knobs 1..7)
    // Shift + selector moves the bank RELATIVELY: this much knob travel (in CC units) is one bank.
    static constexpr int kBankStep = 12;
    // Story 22.21: a selector with "takeover": "jump" (ends sent once): this much travel is one module.
    static constexpr int kJumpModuleStep = 8;
    // Story 22.22: a selector with "takeover": "relative": this much summed travel is one module.
    static constexpr int kRelModuleStep = 8;
    // Story 22.9: a coarse knob (LEN) under an encoder takes one step - the next multiple, or with
    // Shift one interval - per this much travel in CC units (one unit per step was too sensitive,
    // maintainer at the MiniLab 2026-11-28).
    static constexpr int kCoarseUnits = 4;
    // The selector is an endless encoder emulating an absolute value: at an end it keeps sending
    // 127 (or 0) while turned further — a repeated end value counts as this much travel.
    static constexpr int kBankEndTravel = 4;
    // The same for a knob that moves a value ("takeover": "encoder"): one poll tick with the end
    // value repeated moves the value by this many CC units.
    static constexpr int kEncoderEndTravel = 2;

    enum class Pin { Follow, A, B };
    // Param = a fixed parameter id. Append only (22.6 added Play .. Tap, 22.21 PlayStop).
    enum class Kind { Param, Module, Select, Shift, TempoFine, Power, Play, Stop, Record, Tap, PlayStop };
    enum class Takeover { Scale, Encoder, Jump, Relative };               // Story 22.8 (22.22 Relative), see above
    struct Control
    {
        juce::String name;
        int cc = -1;
        int channel = 0;          // 0 = any
        juce::String param;       // Kind::Param: layer-A id; Kind::Module: the fallback id (may be empty); else empty
        Pin layer = Pin::Follow;
        Kind kind = Kind::Param;
        int moduleSlot = 0;       // Kind::Module: 1..kBankSize
        Takeover takeover = Takeover::Scale;   // Kind::Param / Module: how the control moves the value; Kind::Select: Jump = steps with end jumps (22.21), Relative = two's-complement steps (22.22)
    };
    // Story 22.7 / 22.26: a function pad - its one function (see padAction). SeqA / SeqB / Perc
    // are Record pads; the order is the order presses of one tick are applied in.
    enum class PadTarget { SeqA, SeqB, Perc, PercStop, PercPlay };
    static constexpr int kPadTargets = 5;
    static bool padIsPerc (PadTarget t) noexcept { return t == PadTarget::Perc || t == PadTarget::PercStop || t == PadTarget::PercPlay; }
    static int  padSeqLane (PadTarget t) noexcept { return t == PadTarget::SeqA ? 0 : t == PadTarget::SeqB ? 1 : -1; }   // -1: not a STEP SEQ pad
    struct Pad
    {
        juce::String name;
        int note = -1;            // on the profile's drumChannel
        PadTarget target = PadTarget::SeqA;
    };
    struct Profile
    {
        juce::String name, match;
        juce::String device;      // 22.21: inputs whose profiles name the same device share Shift; empty = none
        int drumChannel = 0;      // 22.3: the pads' note channel, 1..11; 0 = none
        bool padByNote = false;   // 22.3: "padMap": "note" - a note fires the lane whose NOTE it is
        std::vector<Control> controls;
        std::vector<Pad> pads;    // 22.7: function pads
        bool minilab3Leds = false; // 22.7: "padLeds": "minilab3"
        bool mpkDisplay = false;   // 22.22: "display": "mpkmini4"
        juce::String displayPort;  // 22.22: the port-name part that carries the display; empty = no feed
        juce::String padPort;      // 22.22: the port-name part whose input plays the pads; empty = every input
        // Selection (and its marker) exists only while the active profile has such an entry.
        bool hasModuleTargets() const noexcept
        {
            for (const auto& c : controls)
                if (c.kind == Kind::Module || c.kind == Kind::Select) return true;
            return false;
        }
    };
    // One control of a selectable module as the rack shows it (pushed by the editor, display order).
    enum class ControlKind { Knob, Combo, Toggle, List };          // List: a combo stepped through its own value list
    struct ModuleControl
    {
        juce::String paramId;     // as the frame on screen uses it (a layer-B frame: the "b" id)
        ControlKind kind = ControlKind::Knob;
        int items = 0;            // Combo: number of items
        // Optional: false = the control is dimmed on screen right now (RATE while SYNC is on a
        // note value) — it keeps its slot, but a knob moves nothing on it. Asked on the message
        // thread when a value arrives, so it follows the module's state without a new push.
        std::function<bool()> active;
        int bank = 0;             // 0-based bank this control lies in ("@module:n" = the n-th of the current bank)
        // List: the item count and the value per item (empty = the index is the value), asked on
        // the message thread when a value arrives — a dependent list is always current.
        std::function<int()> listCount;
        std::function<juce::Array<int>()> listValues;
        // Story 22.9. Knob: > 0 = it moves in multiples of this many intervals (LEN: 8) under an
        // encoder, like the mouse wheel (coarseStepped); Shift = one interval. List: called with
        // the value after a controller pick — the combo's mouse-pick hook (SAMPLER SET).
        int coarseStep = 0;
        std::function<void (int)> onPick;
    };
    // The one conversion from the rack's countable control (rack::CountableControl — a template,
    // so this header needs no rack include). The editor and the selftest both push through it.
    template <class Countable>
    static ModuleControl moduleControlFrom (const Countable& c)
    {
        using K = typename Countable::Kind;
        return { c.paramId,
                 c.kind == K::Combo ? ControlKind::Combo : c.kind == K::Toggle ? ControlKind::Toggle
               : c.kind == K::List  ? ControlKind::List  : ControlKind::Knob,
                 c.items, c.active, c.bank, c.listCount, c.listValues, c.coarseStep, c.onPick };
    }

    //==============================================================================================
    // Pure value math (Story 22.5).

    // A knob's travel split into `count` equal parts: which part `v01` is in. -1 when count < 1.
    // Used for a combo's item under "takeover": "jump" (the position is the value).
    static int stepIndex (float v01, int count) noexcept
    {
        if (count < 1) return -1;
        return juce::jlimit (0, count - 1, (int) std::floor (juce::jlimit (0.0f, 1.0f, v01) * (float) count));
    }
    static int bankCount (int controls) noexcept { return controls <= 0 ? 0 : (controls + kBankSize - 1) / kBankSize; }
    static bool toggleOn (int ccValue) noexcept { return ccValue >= 64; }
    // A relative encoder in binary offset: 65 = one detent up, 63 = one down, 66 = two up (accelerated).
    static int relativeDelta (int ccValue) noexcept { return ccValue - 64; }
    // What one message counts: its direction only. Turned fast, the MiniLab 3 accelerates to
    // +-2 / +-3 per message (measured 2026-11-27) — a fine control wants one step per message.
    static int relativeStep (int ccValue) noexcept { return ccValue > 64 ? 1 : ccValue < 64 ? -1 : 0; }
    // Story 22.22: a relative knob in two's complement (the MPK Mini IV in DAW mode): 1, 2, 3 = right
    // (accelerated), 127, 126, 125 = left; 64 counts -64 (as Akai's FL Studio script reads it).
    static int twosDelta (int ccValue) noexcept { return ccValue < 64 ? ccValue : ccValue - 128; }
    //----------------------------------------------------------------------------------------------
    // Story 22.8: soft takeover. `last` / `now` are CC values 0..127, `last` < 0 = not known yet.

    // What an endless knob was turned by, in CC units. Its first message only says where it stands;
    // at an end it repeats 127 / 0 while turned further, which counts as `endTravel`.
    static int encoderDelta (int last, int now, int endTravel) noexcept
    {
        if (last < 0)    return 0;
        if (now != last) return now - last;
        if (now >= 127)  return endTravel;
        if (now <= 0)    return -endTravel;
        return 0;
    }
    // Value scaling: the control went from fPrev to fNow (0..1) - the value p (0..1) goes the same
    // share of its own remaining way in that direction. Control at an end = value at that end.
    static float scaledValue (float p, float fPrev, float fNow) noexcept
    {
        if (fNow > fPrev)
            return fNow >= 1.0f ? 1.0f : p + (1.0f - p) * (fNow - fPrev) / (1.0f - fPrev);
        if (fNow < fPrev)
            return fNow <= 0.0f ? 0.0f : p * fNow / fPrev;
        return p;
    }
    // A control with ends at rest may flicker by one CC unit, and scaling up and down are not
    // inverse - the value would creep towards the control's position. So a one-unit move against
    // the direction of the control's previous move is no move (the ends always count). `ref` is
    // where the control last really stood (< 0 = not known yet), `dir` its last direction.
    // Returns where to scale from: -1 on the first message, `now` (= nothing moves) for a move
    // that is ignored, else the old reference - which then becomes `now`.
    static int scaleReference (int& ref, int now, int& dir) noexcept
    {
        if (ref < 0) { ref = now; dir = 0; return -1; }
        if (now == ref) return now;
        const int d = now > ref ? 1 : -1;
        if (std::abs (now - ref) == 1 && dir != 0 && d != dir && now > 0 && now < 127)
            return now;
        const int from = ref;
        ref = now;
        dir = d;
        return from;
    }
    // Travel that steps (the module and bank selector, combos, lists, switches): `d` is added to
    // `travel`, every whole `step` of it is one step, the rest stays. Turned back: counted afresh.
    static int takeSteps (float& travel, float d, float step) noexcept
    {
        if ((d > 0.0f && travel < 0.0f) || (d < 0.0f && travel > 0.0f))
            travel = 0.0f;
        travel += d;
        const int steps = (int) (travel / step);   // towards zero
        travel -= (float) steps * step;
        return steps;
    }
    // Story 22.9: a coarse knob (LEN, Knob::coarseStep) under an encoder. Each of `steps` (sign =
    // direction) moves value `v` to the next / previous multiple of `quantum` — from 1: 8, 16 …;
    // from 13 down: 8; from 8 down: the minimum — like SynthySlider::mouseWheelMove. `fine`
    // (Shift held): one `interval` per step. Clamped to lo..hi; `v` is first put on the interval grid.
    static double coarseStepped (double v, int steps, double quantum, double interval, double lo, double hi, bool fine) noexcept
    {
        const double iv = interval > 0.0 ? interval : 1.0;
        v = juce::jlimit (lo, hi, lo + std::round ((v - lo) / iv) * iv);
        if (fine || quantum <= 0.0)
            return juce::jlimit (lo, hi, v + (double) steps * iv);
        const double eps = iv * 1e-6;
        for (int i = 0; i < std::abs (steps); ++i)
        {
            const double m = std::floor (v / quantum + 1e-9);
            const double nv = steps > 0 ? (m + 1.0) * quantum
                                        : (v - m * quantum < eps ? (m - 1.0) * quantum : m * quantum);
            v = juce::jlimit (lo, hi, nv);
        }
        return v;
    }
    // Where a continuous value p (0..1) goes. Relative (22.22): `now` is the summed delta in CC
    // units, `last` is not used - there is no first message to lose.
    static float takenOver (Takeover mode, float p, int last, int now) noexcept
    {
        if (mode == Takeover::Jump) return (float) now / 127.0f;
        if (mode == Takeover::Relative)
            return juce::jlimit (0.0f, 1.0f, p + (float) now / 127.0f);
        if (last < 0)               return p;
        if (mode == Takeover::Encoder)
            return juce::jlimit (0.0f, 1.0f, p + (float) encoderDelta (last, now, kEncoderEndTravel) / 127.0f);
        return juce::jlimit (0.0f, 1.0f, scaledValue (p, (float) last / 127.0f, (float) now / 127.0f));
    }
    // Where a stepped value goes: item `index` of `count` (a combo, a list, a parameter with few
    // steps). -1 when there is nothing to pick. An encoder's full travel steps through all items
    // (never more than one item per CC unit); anything with exactly two steps is a switch: a clear
    // turn (kBankStep) right is on, left is off. `travel` is the control's accumulator, in CC units.
    // Relative (22.22): `now` is the summed delta, `last` is not used (as an encoder's travel).
    static int steppedIndex (Takeover mode, int index, int count, int last, int now, float& travel) noexcept
    {
        if (count < 1) return -1;
        index = juce::jlimit (0, count - 1, index);
        if (mode == Takeover::Jump)
            return stepIndex ((float) now / 127.0f, count);   // two steps: on from CC 64
        if (mode == Takeover::Relative)
        {
            const float step = count == 2 ? (float) kBankStep : juce::jmax (1.0f, 127.0f / (float) count);
            return juce::jlimit (0, count - 1, index + takeSteps (travel, (float) now, step));
        }
        if (last < 0 || (mode == Takeover::Scale && now == last))
            return index;
        const float step = juce::jmax (1.0f, 127.0f / (float) count);
        int steps = 0;
        if (mode == Takeover::Encoder)
            steps = takeSteps (travel, (float) encoderDelta (last, now, kEncoderEndTravel), count == 2 ? (float) kBankStep : step);
        else
        {
            if (now >= 127) return count - 1;
            if (now <= 0)   return 0;
            const float pos = juce::jlimit (0.0f, 1.0f, ((float) index + 0.5f) / (float) count + travel / 127.0f);
            steps = takeSteps (travel, (scaledValue (pos, (float) last / 127.0f, (float) now / 127.0f) - pos) * 127.0f, step);
        }
        return juce::jlimit (0, count - 1, index + steps);
    }

    // TEMPO after `detents` encoder steps: whole BPM, inside lo..hi.
    static double tempoAfterDetents (double bpm, int detents, double lo = 40.0, double hi = 250.0) noexcept
    {
        return juce::jlimit (lo, hi, std::round (bpm) + (double) detents);
    }
    // Story 22.6: tap tempo. `taps` holds the times (ms) of the current count, oldest first; a tap
    // at `nowMs` is added. A pause longer than kTapGapMs starts a new count; only the last
    // kTapCount taps are averaged. Returns the tempo (whole BPM, lo..hi), or -1 while the count
    // has a single tap. Pure: the processor owns `taps` (message thread).
    static constexpr double kTapGapMs = 2000.0;
    static constexpr size_t kTapCount = 5;      // four intervals
    static double tapTempo (std::vector<double>& taps, double nowMs, double lo = 40.0, double hi = 250.0)
    {
        if (! taps.empty() && (nowMs - taps.back() > kTapGapMs || nowMs < taps.back()))
            taps.clear();
        taps.push_back (nowMs);
        while (taps.size() > kTapCount)
            taps.erase (taps.begin());
        if (taps.size() < 2)
            return -1.0;
        const double interval = (taps.back() - taps.front()) / (double) (taps.size() - 1);
        if (interval <= 0.0)
            return -1.0;
        return juce::jlimit (lo, hi, std::round (60000.0 / interval));
    }
    // The MiniLab 3 reports a program change (ARTURIA / DAW / User) as
    // F0 00 20 6B 7F 42 02 00 40 62 xx F7. Raw bytes, safe on the audio thread.
    static bool isProgramChangeSysEx (const juce::uint8* d, int n) noexcept
    {
        static constexpr juce::uint8 head[] = { 0xF0, 0x00, 0x20, 0x6B, 0x7F, 0x42, 0x02, 0x00, 0x40, 0x62 };
        if (d == nullptr || n != 12 || d[11] != 0xF7)
            return false;
        for (int i = 0; i < 10; ++i)
            if (d[i] != head[i]) return false;
        return true;
    }
    // The program that report names (measured 2026-11-27): 01 = ARTURIA -> 0, 02 = DAW -> 1, as
    // minilab3ModeReply counts; a User program or anything else -> -1 (unknown, the query decides).
    static int programReportMode (const juce::uint8* d, int n) noexcept
    {
        if (! isProgramChangeSysEx (d, n)) return -1;
        return d[10] == 0x01 ? 0 : d[10] == 0x02 ? 1 : -1;
    }
    // Story 22.3: which PERC lane (0-based) a pad note fires - by position, the same in both pad
    // banks of the MiniLab 3 (A: 36-43, B: 44-51). -1 = no lane (the note is still swallowed).
    static constexpr int kPadFirstNote = 36;
    static constexpr int kPadsPerBank  = 8;
    // 22.7: `oneBank` (the profile has function pads) - only bank A (36-43) plays PERC.
    static int padLane (int note, bool oneBank = false) noexcept
    {
        if (note < kPadFirstNote || note >= kPadFirstNote + (oneBank ? 1 : 2) * kPadsPerBank)
            return -1;
        return (note - kPadFirstNote) % kPadsPerBank;
    }

    //----------------------------------------------------------------------------------------------
    // Story 22.7 - function pads. Pure: the processor reads the module's state, these decide.
    enum class PadState { Off, Stopped, Recording, Playing };   // Off = the module is switched off
    static PadState padState (bool moduleOn, bool recording, bool playing) noexcept
    {
        if (! moduleOn) return PadState::Off;
        if (recording)  return PadState::Recording;
        return playing ? PadState::Playing : PadState::Stopped;
    }
    // What a press does (22.26, maintainer 2026-12-26: one function per pad, no cycle).
    //  - A Record pad toggles: recording -> it ends and the module plays (the figure on its root,
    //    PERC runs on); anything else -> record. Off records too: the module is shown and switched
    //    on first (15.12; PERC since 22.26).
    //  - PERC Stop: playing or recording -> stop. It never switches PERC on.
    //  - PERC Play: off (switched on), stopped, recording (ends, runs on) -> play; playing: nothing,
    //    a running pattern is never restarted.
    enum class PadAction { None, Record, Play, Stop };
    static PadAction padAction (PadTarget t, PadState s) noexcept
    {
        switch (t)
        {
            case PadTarget::SeqA:
            case PadTarget::SeqB:
            case PadTarget::Perc:     return s == PadState::Recording ? PadAction::Play : PadAction::Record;
            case PadTarget::PercStop: return (s == PadState::Recording || s == PadState::Playing) ? PadAction::Stop : PadAction::None;
            case PadTarget::PercPlay: return s == PadState::Playing ? PadAction::None : PadAction::Play;
        }
        return PadAction::None;
    }
    // The root a STEP SEQ plays on when its recording ends: the one it runs on, else the one it
    // stopped on, else the one the recording wrote against (the editor's pitch reference).
    static int seqPlayRoot (int latched, int resume, int reference) noexcept
    {
        return latched >= 0 ? latched : resume >= 0 ? resume : juce::jlimit (0, 127, reference);
    }
    // Pad colours, RGB 0..127 (maintainer 2026-11-29, all told apart at the device).
    struct Rgb
    {
        juce::uint8 r = 0, g = 0, b = 0;
        bool operator== (const Rgb& o) const noexcept { return r == o.r && g == o.g && b == o.b; }
        bool operator!= (const Rgb& o) const noexcept { return ! (*this == o); }
    };
    static Rgb padColour (PadState s) noexcept
    {
        switch (s)
        {
            case PadState::Stopped:   return { 12, 12, 12 };   // dim white
            case PadState::Recording: return { 127, 0, 0 };    // red
            case PadState::Playing:   return { 0, 20, 127 };   // blue
            case PadState::Off:       break;
        }
        return {};                                             // dark: off or unassigned
    }
    // 22.26: a STEP SEQ pad shows what its figure does (the table above). PERC has three pads and
    // exactly one is lit - the one of its state: Record red while recording, Stop dim white while
    // PERC is on and stands, Play blue while the pattern runs without recording. PERC off: all dark.
    static Rgb padColour (PadTarget t, PadState s) noexcept
    {
        switch (t)
        {
            case PadTarget::SeqA:
            case PadTarget::SeqB:     return padColour (s);
            case PadTarget::Perc:     return s == PadState::Recording ? padColour (s) : Rgb {};
            case PadTarget::PercStop: return s == PadState::Stopped   ? padColour (s) : Rgb {};
            case PadTarget::PercPlay: return s == PadState::Playing   ? padColour (s) : Rgb {};
        }
        return {};
    }
    // The MiniLab 3's DAW SysEx (Bitwig extension + Ableton script, checked at the device
    // 2026-11-29). Undocumented by Arturia - a firmware may change it.
    static constexpr int kLedPadFirstNote = kPadFirstNote + kPadsPerBank;   // bank B: 44..51
    static constexpr int kLedFirstId = 0x44;                                // bank B pads 1-8 = 0x44..0x4B
    static std::vector<juce::uint8> minilab3Connect (bool connect)
    {
        return { 0xF0, 0x00, 0x20, 0x6B, 0x7F, 0x42, 0x02, 0x02, 0x40, 0x6A, (juce::uint8) (connect ? 0x21 : 0x20), 0xF7 };
    }
    static std::vector<juce::uint8> minilab3PadColour (int padId, Rgb c)
    {
        return { 0xF0, 0x00, 0x20, 0x6B, 0x7F, 0x42, 0x02, 0x02, 0x16, (juce::uint8) (padId & 0x7F),
                 (juce::uint8) (c.r & 0x7F), (juce::uint8) (c.g & 0x7F), (juce::uint8) (c.b & 0x7F), 0xF7 };
    }
    // Mode query and its reply (measured at the device 2026-11-29): the reply
    // F0 00 20 6B 7F 42 02 00 40 01 xx F7 says xx = 01 DAW program (connected, colours shown) or
    // 00 ARTURIA program (colours ignored). The DAW program's own report (40 62 02) is unreliable,
    // so JASS asks. minilab3ModeReply: 1 / 0, -1 = not this reply. Raw bytes, audio-thread safe.
    static std::vector<juce::uint8> minilab3ModeQuery()
    {
        return { 0xF0, 0x00, 0x20, 0x6B, 0x7F, 0x42, 0x01, 0x00, 0x40, 0x01, 0xF7 };
    }
    static int minilab3ModeReply (const juce::uint8* d, int n) noexcept
    {
        static constexpr juce::uint8 head[] = { 0xF0, 0x00, 0x20, 0x6B, 0x7F, 0x42, 0x02, 0x00, 0x40, 0x01 };
        if (d == nullptr || n != 12 || d[11] != 0xF7 || d[10] > 1)
            return -1;
        for (int i = 0; i < 10; ++i)
            if (d[i] != head[i]) return -1;
        return d[10];
    }
    // Story 22.13 — the OLED, two text lines (measured at the device 2026-12-04, firmware 1.20):
    // screen 1F 07 is the only one the firmware shows; it stays until the next one replaces it.
    // Knob / fader graphic screens (1F 03/04/05/08, 04 01 60 headers) are ignored. Never send the
    // Ableton connect (02 00 40 6A 21) or 40 6A 10: they drop the host screen.
    static constexpr int kDisplayLine1Max = 16, kDisplayLine2Max = 19;   // measured
    static constexpr int kDisplayBarWidth = 8;
    // The text as the display can take it: 7-bit printable ASCII ('·' becomes '-', anything else
    // '?'), trimmed, at most maxChars.
    static juce::String displayText (const juce::String& s, int maxChars)
    {
        const auto trimmed = s.trim();   // held: the char pointer must not outlive it
        juce::String out;
        for (auto p = trimmed.getCharPointer(); ! p.isEmpty() && out.length() < maxChars; ++p)
        {
            const auto c = *p;
            out += c == 0x00B7 ? juce::juce_wchar ('-') : (c >= 0x20 && c <= 0x7E) ? c : juce::juce_wchar ('?');
        }
        return out;
    }
    // A text bar of `width` characters for a 0..1 value: '#' filled, '-' empty (rounded).
    static juce::String valueBar (float v01, int width = kDisplayBarWidth)
    {
        const int filled = juce::roundToInt (juce::jlimit (0.0f, 1.0f, v01) * (float) width);
        return juce::String::repeatedString ("#", filled) + juce::String::repeatedString ("-", width - filled);
    }
    // The turn view's line 2: the value text, and for a continuous knob (bar01 >= 0) two spaces
    // and the bar - dropped when the value would not fit beside it (the value matters more).
    static juce::String displayValueLine (const juce::String& text, float bar01)
    {
        const auto t = displayText (text, kDisplayLine2Max);
        if (bar01 < 0.0f || t.length() + 2 + kDisplayBarWidth > kDisplayLine2Max)
            return t;
        return t + "  " + valueBar (bar01, kDisplayBarWidth);
    }
    static std::vector<juce::uint8> minilab3Screen (const juce::String& line1, const juce::String& line2)
    {
        std::vector<juce::uint8> out { 0xF0, 0x00, 0x20, 0x6B, 0x7F, 0x42, 0x04, 0x02, 0x60,   // Arturia header, display command
                                       0x1F, 0x07,          // screen 1F 07: two text lines (the only one firmware 1.20 shows)
                                       0x01,                // stays until the next screen replaces it
                                       0x00, 0x00, 0x00,    // three pictogram slots, none
                                       0x00,                // terminator of the option block
                                       0x01 };              // line 1 tag
        for (auto c : displayText (line1, kDisplayLine1Max).toStdString()) out.push_back ((juce::uint8) (c & 0x7F));
        out.insert (out.end(), { 0x00, 0x02 });             // line 1 terminator, line 2 tag
        for (auto c : displayText (line2, kDisplayLine2Max).toStdString()) out.push_back ((juce::uint8) (c & 0x7F));
        out.insert (out.end(), { 0x00, 0xF7 });             // line 2 terminator, end of SysEx
        return out;
    }
    //----------------------------------------------------------------------------------------------
    // Story 22.22 - the Akai MPK Mini IV's display (measured at the device 2026-12-14, firmware 1.43;
    // bytes as Akai's own FL Studio / Cubase scripts send them). Frame:
    // F0 47 00 5D <cmd> <len MSB> <len LSB> <payload> F7. The display takes text only in DAW mode and
    // only over the DAW Port. Raw bytes: the parser is safe on the audio thread.
    static constexpr juce::uint8 kMpkPluginDawMode = 0x2D, kMpkSetScreenOwner = 0x1C, kMpkScreenStatus = 0x19,
                                 kMpkSetDisplayString = 0x10, kMpkSetRowFormat = 0x14;
    static constexpr int kMpkRows = 3;
    static constexpr int kMpkRowMax = 32;          // ~14 characters show; longer text scrolls on the device
    static constexpr int kMpkModeGapTicks = 30;    // a PLUGIN report is answered at most once a second (30 Hz poll)
    using MpkId = std::array<juce::uint8, 16>;     // the screen id, 16 bytes 0..127, random per run
    using MpkRowsText = std::array<juce::String, kMpkRows>;
    using SysExList = std::vector<std::vector<juce::uint8>>;
    static std::vector<juce::uint8> mpkSysEx (juce::uint8 cmd, const std::vector<juce::uint8>& payload)
    {
        const auto n = payload.size();
        std::vector<juce::uint8> out { 0xF0, 0x47, 0x00, 0x5D, cmd, (juce::uint8) ((n >> 7) & 0x7F), (juce::uint8) (n & 0x7F) };
        for (auto b : payload) out.push_back ((juce::uint8) (b & 0x7F));
        out.push_back (0xF7);
        return out;
    }
    // PluginDAWMode with payload 00: the device routes as in DAW mode (knobs relative on the DAW Port).
    static std::vector<juce::uint8> mpkDawMode() { return mpkSysEx (kMpkPluginDawMode, { 0x00 }); }
    // SetScreenOwner: 02 (DAW) takes the screen, 00 gives it back (INTERNAL); both carry the id.
    static std::vector<juce::uint8> mpkScreenOwner (bool daw, const MpkId& id)
    {
        std::vector<juce::uint8> payload { (juce::uint8) (daw ? 0x02 : 0x00) };
        payload.insert (payload.end(), id.begin(), id.end());
        return mpkSysEx (kMpkSetScreenOwner, payload);
    }
    // The answer to the device's empty ScreenStatus query: owner DAW + our id (FL reportScreenStatus).
    static std::vector<juce::uint8> mpkScreenStatusReply (const MpkId& id)
    {
        std::vector<juce::uint8> payload { 0x02 };
        payload.insert (payload.end(), id.begin(), id.end());
        return mpkSysEx (kMpkScreenStatus, payload);
    }
    // SetDisplayString: font 2 (Normal24), row 0..2, ASCII text, a terminating 00.
    static std::vector<juce::uint8> mpkRowString (int row, const juce::String& text)
    {
        std::vector<juce::uint8> payload { 0x02, (juce::uint8) (row & 0x7F) };
        for (auto c : displayText (text, kMpkRowMax).toStdString()) payload.push_back ((juce::uint8) (c & 0x7F));
        payload.push_back (0x00);
        return mpkSysEx (kMpkSetDisplayString, payload);
    }
    // A colour 0xRRGGBB as the display takes it: RGB565 split into three bytes (5 / 6 / 5 bits).
    static std::array<juce::uint8, 3> mpkColour (int rgb) noexcept
    {
        auto part = [rgb] (int shift, int top) { return (juce::uint8) juce::roundToInt ((double) ((rgb >> shift) & 0xFF) / 255.0 * top); };
        return { part (16, 0x1F), part (8, 0x3F), part (0, 0x1F) };
    }
    // SetDisplayRowFormat: font 2, row, justify 1 (centre), foreground, background.
    static std::vector<juce::uint8> mpkRowFormat (int row, int fg, int bg)
    {
        std::vector<juce::uint8> payload { 0x02, (juce::uint8) (row & 0x7F), 0x01 };
        for (auto b : mpkColour (fg)) payload.push_back (b);
        for (auto b : mpkColour (bg)) payload.push_back (b);
        return mpkSysEx (kMpkSetRowFormat, payload);
    }
    static constexpr int kMpkHeaderColour = 0x1E6EDC;   // row 0's background (blue, as the probe showed it)
    // One MPK SysEx: its command (0..127) and payload, -1 = not one (a wrong head, length or end).
    static int mpkSysExCommand (const juce::uint8* d, int n, const juce::uint8*& payload, int& length) noexcept
    {
        if (d == nullptr || n < 8 || d[0] != 0xF0 || d[1] != 0x47 || d[2] != 0x00 || d[3] != 0x5D || d[n - 1] != 0xF7)
            return -1;
        length = ((d[5] & 0x7F) << 7) | (d[6] & 0x7F);
        if (n != 8 + length)
            return -1;
        payload = d + 7;
        return d[4] & 0x7F;
    }
    // What a message from the MPK means for the feed (capture, per display slot).
    struct MpkReport
    {
        int mode = -1;        // PluginDAWMode report: 1 PLUGIN routing, 0 DAW, -1 none
        bool resend = false;  // the screen is not ours (an empty query, a status naming another owner): all again
        bool query = false;   // an EMPTY ScreenStatus: the device asks who owns the screen
    };
    static bool mpkReport (const juce::uint8* d, int n, MpkReport& out) noexcept
    {
        const juce::uint8* payload = nullptr;
        int length = 0;
        const int cmd = mpkSysExCommand (d, n, payload, length);
        if (cmd == kMpkPluginDawMode)
        {
            out = {};
            out.mode = length >= 1 && payload[0] == 0x01 ? 1 : 0;
            return true;   // the caller resends the screen only when the mode CHANGED
        }
        if (cmd == kMpkScreenStatus)
        {
            // Measured at the device (2026-12-14): every owner message JASS sends is answered with a
            // status "02 + id" - resending on that looped at 30 Hz and the screen flickered. A status
            // naming the DAW owner (02) is our own echo; INTERNAL / another owner means it was taken.
            out = {};
            out.query = length == 0;
            out.resend = length == 0 || payload[0] != 0x02;
            return true;
        }
        return false;
    }
    // The feed's memory of the screen (message thread): the rows as last sent, false = unknown.
    struct MpkScreen
    {
        MpkRowsText shown;
        bool known = false;
        int modeTicks = kMpkModeGapTicks;   // ticks since the last PluginDAWMode 00
    };
    struct MpkTick
    {
        bool assertAll = false;   // the feed (re)opened: mode, owner and the whole screen
        bool full = false;        // the device sent ScreenStatus / PluginDAWMode: the whole screen
        bool query = false;       // ...an empty ScreenStatus: answer it
        bool pluginMode = false;  // the device's last mode report is PLUGIN: switch it back (once a second)
    };
    // Pure: what one poll tick sends to the MPK. Rows are cleaned (displayText, kMpkRowMax); a row
    // goes out (owner, string, format) when it changed, all three on a full resend. `screen` is
    // updated to what was sent.
    static SysExList mpkFrame (const MpkRowsText& rows, MpkScreen& screen, const MpkTick& tick, const MpkId& id)
    {
        SysExList out;
        if (screen.modeTicks < kMpkModeGapTicks)
            ++screen.modeTicks;
        if (tick.assertAll || (tick.pluginMode && screen.modeTicks >= kMpkModeGapTicks))
        {
            out.push_back (mpkDawMode());
            screen.modeTicks = 0;
        }
        if (tick.query)
            out.push_back (mpkScreenStatusReply (id));
        const bool full = tick.assertAll || tick.full || ! screen.known;
        bool ownerSent = false;
        for (int r = 0; r < kMpkRows; ++r)
        {
            const auto text = displayText (rows[(size_t) r], kMpkRowMax);
            if (! full && text == screen.shown[(size_t) r])
                continue;
            if (! ownerSent)
            {
                out.push_back (mpkScreenOwner (true, id));   // once per tick, before the first row sent
                ownerSent = true;
            }
            out.push_back (mpkRowString (r, text));
            out.push_back (mpkRowFormat (r, 0xFFFFFF, r == 0 ? kMpkHeaderColour : 0x000000));
            screen.shown[(size_t) r] = text;
        }
        screen.known = true;
        return out;
    }
    static bool isLitPadNote (int note) noexcept { return note >= kLedPadFirstNote && note < kLedPadFirstNote + kPadsPerBank; }
    // The colour of each bank-B pad (index 0..7 = pad id kLedFirstId + index): its declared pad's
    // state, dark when no pad is declared on it. `stateOf (PadTarget)` reads the module.
    using LedColours = std::array<Rgb, kPadsPerBank>;
    template <typename StateOf>
    static LedColours ledColours (const std::vector<Pad>& pads, StateOf&& stateOf)
    {
        LedColours out {};
        for (const auto& pad : pads)
            if (isLitPadNote (pad.note))
                out[(size_t) (pad.note - kLedPadFirstNote)] = padColour (pad.target, stateOf (pad.target));
        return out;
    }
    // Which pads need a message: those whose colour differs from `shown` (packed RGB, -1 =
    // unknown); `shown` is updated to the colours as sent.
    static int packRgb (Rgb c) noexcept { return (c.r << 16) | (c.g << 8) | c.b; }
    static std::vector<int> ledsToSend (const LedColours& colours, std::array<int, kPadsPerBank>& shown)
    {
        std::vector<int> out;
        for (size_t i = 0; i < colours.size(); ++i)
            if (const int packed = packRgb (colours[i]); packed != shown[i])
            {
                shown[i] = packed;
                out.push_back ((int) i);
            }
        return out;
    }
    // "padMap": "note": the first lane (0-based) whose NOTE is this note; -1 = none (swallowed).
    template <typename NoteOfLane>
    static int padLaneByNote (int note, int lanes, NoteOfLane&& noteOfLane)
    {
        for (int l = 0; l < lanes; ++l)
            if (noteOfLane (l) == note)
                return l;
        return -1;
    }

    static bool matches (const Control& c, int channel, int cc) noexcept
    {
        return c.cc == cc && (c.channel == 0 || c.channel == channel);
    }
    // One parameter a CC moves. `pinned` = the entry named its layer: in A+B the processor must not
    // mirror it to B (linked editing), the entry wants that one layer only.
    struct Target
    {
        juce::String paramId;
        bool pinned = false;
    };
    using IdPredicate = std::function<bool (const juce::String&)>;

    //==============================================================================================
    // Parse one profile. False = not a profile (no object, no "controls" array) — not offered.
    // `paramExists` decides which ids are known; unknown ones are skipped, not fatal.
    static bool parse (const juce::var& v, const juce::String& fallbackName, const IdPredicate& paramExists, Profile& out)
    {
        auto* obj = v.getDynamicObject();
        if (obj == nullptr)
            return false;
        const auto& controls = obj->getProperty ("controls");
        if (! controls.isArray())
            return false;

        Profile p;
        p.name  = obj->getProperty ("name").toString().trim();
        p.match = obj->getProperty ("match").toString().trim();
        p.device = obj->getProperty ("device").toString().trim();   // 22.21
        if (p.name.isEmpty())
            p.name = fallbackName;
        if (p.name.isEmpty())
            return false;

        // 22.3: the pads' channel. A bad value is not fatal: no drum channel (the pads play the synth).
        if (const auto& dc = obj->getProperty ("drumChannel"); ! dc.isVoid())
        {
            const double d = (dc.isInt() || dc.isInt64() || dc.isDouble()) ? (double) dc : -1.0;
            if (d >= 1.0 && d < (double) kFirstReservedChannel && d == std::floor (d))
                p.drumChannel = (int) d;
            else if (d != 0.0)
            { DBG ("Controller profile '" << p.name << "': drumChannel must be 1.." << (kFirstReservedChannel - 1) << " (0 = none), ignored"); }
        }
        if (const auto& pm = obj->getProperty ("padMap"); ! pm.isVoid())
        {
            const auto m = pm.toString().trim().toLowerCase();
            p.padByNote = m == "note";
            if (m != "note" && m != "position")
            { DBG ("Controller profile '" << p.name << "': padMap must be \"position\" or \"note\", position used"); }
        }

        // 22.7: function pads and their lights. Bad entries are skipped, never fatal.
        if (const auto& pl = obj->getProperty ("padLeds"); ! pl.isVoid())
        {
            const auto m = pl.toString().trim().toLowerCase();
            p.minilab3Leds = m == "minilab3";
            if (! p.minilab3Leds && m.isNotEmpty() && m != "none")
            { DBG ("Controller profile '" << p.name << "': unknown padLeds '" << m << "', no lights"); }
        }
        // 22.22: the MPK Mini IV's display and its ports.
        if (const auto& dv = obj->getProperty ("display"); ! dv.isVoid())
        {
            const auto m = dv.toString().trim().toLowerCase();
            p.mpkDisplay = m == "mpkmini4";
            if (! p.mpkDisplay && m.isNotEmpty() && m != "none")
            { DBG ("Controller profile '" << p.name << "': unknown display '" << m << "', no display"); }
        }
        p.displayPort = obj->getProperty ("displayPort").toString().trim();
        p.padPort     = obj->getProperty ("padPort").toString().trim();
        if (const auto& pads = obj->getProperty ("pads"); pads.isArray())
        {
            for (const auto& e : *pads.getArray())
            {
                auto* eo = e.getDynamicObject();
                if (eo == nullptr) { DBG ("Controller profile '" << p.name << "': pad is not an object, skipped"); continue; }
                Pad pad;
                pad.name = eo->getProperty ("name").toString();
                const auto& nv = eo->getProperty ("note");
                const double n = (nv.isInt() || nv.isInt64() || nv.isDouble()) ? (double) nv : -1.0;
                if (! (n >= 0.0 && n < 128.0 && n == std::floor (n)))
                { DBG ("Controller profile '" << p.name << "': pad '" << pad.name << "' needs a note 0..127, skipped"); continue; }
                pad.note = (int) n;
                const auto target = eo->getProperty ("target").toString().trim();
                if      (target == "@seqA") pad.target = PadTarget::SeqA;
                else if (target == "@seqB") pad.target = PadTarget::SeqB;
                else if (target == "@perc") pad.target = PadTarget::Perc;
                else if (target == "@percStop") pad.target = PadTarget::PercStop;
                else if (target == "@percPlay") pad.target = PadTarget::PercPlay;
                else { DBG ("Controller profile '" << p.name << "': pad '" << pad.name << "' unknown target '" << target << "', skipped"); continue; }
                bool taken = false;
                for (const auto& q : p.pads) taken = taken || q.note == pad.note;
                if (taken) { DBG ("Controller profile '" << p.name << "': pad '" << pad.name << "' note taken, skipped"); continue; }
                if (p.minilab3Leds && ! isLitPadNote (pad.note))
                { DBG ("Controller profile '" << p.name << "': pad '" << pad.name << "' (note " << pad.note << ") acts but is never lit - lights are notes 44-51"); }
                p.pads.push_back (std::move (pad));
            }
        }
        else if (! pads.isVoid())
        { DBG ("Controller profile '" << p.name << "': pads is not an array, ignored"); }

        for (const auto& e : *controls.getArray())
        {
            auto* eo = e.getDynamicObject();
            if (eo == nullptr) { DBG ("Controller profile '" << p.name << "': entry is not an object, skipped"); continue; }

            Control c;
            c.name  = eo->getProperty ("name").toString();
            c.param = eo->getProperty ("param").toString().trim();
            const auto& ccVar = eo->getProperty ("cc");
            const auto& chVar = eo->getProperty ("channel");
            auto isNumber = [] (const juce::var& x) { return x.isInt() || x.isInt64() || x.isDouble(); };
            if (! isNumber (ccVar))
            { DBG ("Controller profile '" << p.name << "': '" << c.name << "' has no cc, skipped"); continue; }
            if (! chVar.isVoid() && ! isNumber (chVar))
            { DBG ("Controller profile '" << p.name << "': '" << c.name << "' channel is not a number, skipped"); continue; }
            // Range-check as double first: casting a huge value to int is undefined.
            const double ccD = (double) ccVar, chD = chVar.isVoid() ? 0.0 : (double) chVar;
            if (! (ccD >= 0.0 && ccD < 128.0) || ! (chD >= 0.0 && chD < 17.0))
            { DBG ("Controller profile '" << p.name << "': '" << c.name << "' cc/channel out of range, skipped"); continue; }
            c.cc = (int) ccD;
            c.channel = (int) chD;
            if (c.channel >= kFirstReservedChannel)
            { DBG ("Controller profile '" << p.name << "': '" << c.name << "' reserved channel " << c.channel << ", skipped"); continue; }

            const auto layer = eo->getProperty ("layer").toString().trim().toUpperCase();
            if      (layer.isEmpty()) c.layer = Pin::Follow;
            else if (layer == "A")    c.layer = Pin::A;
            else if (layer == "B")    c.layer = Pin::B;
            else { DBG ("Controller profile '" << p.name << "': '" << c.name << "' layer must be A or B, skipped"); continue; }

            // 22.8: how the control moves its value. An unknown word is not fatal: the default.
            const auto takeover = eo->getProperty ("takeover").toString().trim().toLowerCase();
            if      (takeover == "encoder") c.takeover = Takeover::Encoder;
            else if (takeover == "jump")    c.takeover = Takeover::Jump;
            else if (takeover == "relative") c.takeover = Takeover::Relative;   // 22.22
            else if (takeover.isNotEmpty() && takeover != "scale")
            { DBG ("Controller profile '" << p.name << "': '" << c.name << "' unknown takeover '" << takeover << "', scale used"); }

            auto known = [&] (const juce::String& id)
            { return id.isNotEmpty() && ! id.startsWithChar ('@') && (paramExists == nullptr || paramExists (id)); };
            if (c.param.startsWithChar ('@'))
            {
                // A special target (22.5) is no parameter id: it is never checked against the layout
                // and never leaves this class as one.
                const auto target = c.param;
                c.param.clear();
                if      (target == "@select")    c.kind = Kind::Select;
                else if (target == "@shift")     c.kind = Kind::Shift;
                else if (target == "@tempoFine") c.kind = Kind::TempoFine;
                else if (target == "@power")     c.kind = Kind::Power;
                else if (target == "@play")      c.kind = Kind::Play;     // 22.6
                else if (target == "@stop")      c.kind = Kind::Stop;
                else if (target == "@record")    c.kind = Kind::Record;
                else if (target == "@tap")       c.kind = Kind::Tap;
                else if (target == "@playStop")  c.kind = Kind::PlayStop; // 22.21
                else if (target.startsWith ("@module:") && target.length() == 9
                         && target[8] >= '1' && target[8] < '1' + kBankSize)
                {
                    c.kind = Kind::Module;
                    c.moduleSlot = (int) (target[8] - '0');
                    // An unknown fallback drops only the fallback: the knob still follows the module.
                    const auto fb = eo->getProperty ("fallback").toString().trim();
                    if (known (fb))
                        c.param = fb;
                    else if (fb.isNotEmpty())
                    { DBG ("Controller profile '" << p.name << "': '" << c.name << "' unknown fallback '" << fb << "', fallback dropped"); }
                }
                else { DBG ("Controller profile '" << p.name << "': unknown target '" << target << "', skipped"); continue; }
            }
            else if (! known (c.param))
            { DBG ("Controller profile '" << p.name << "': unknown parameter '" << c.param << "', skipped"); continue; }

            p.controls.push_back (std::move (c));
        }
        out = std::move (p);
        return true;
    }

    static bool parseText (const juce::String& json, const juce::String& fallbackName, const IdPredicate& paramExists, Profile& out)
    {
        juce::var v;
        if (juce::JSON::parse (json, v).failed())
        {
            DBG ("Controller profile '" << fallbackName << "': not valid JSON, not offered");
            return false;
        }
        return parse (v, fallbackName, paramExists, out);
    }

    //==============================================================================================
    // Which profile is active: the hand pick if it names one ("" / "Auto" = automatic); else the
    // first profile whose "match" occurs in an enabled input name (case and spaces ignored, so
    // "MiniLab 3" also finds the port "Minilab3 MIDI"); else Generic (GM). -1 = none at all.
    static int pick (const std::vector<Profile>& profiles, const juce::StringArray& inputNames, const juce::String& handPick)
    {
        auto indexOf = [&] (const juce::String& name)
        {
            for (size_t i = 0; i < profiles.size(); ++i)
                if (profiles[i].name == name) return (int) i;
            return -1;
        };
        if (handPick.isNotEmpty() && handPick != "Auto")
            if (const int i = indexOf (handPick); i >= 0)
                return i;

        auto squash = [] (const juce::String& s) { return s.removeCharacters (" ").toLowerCase(); };
        for (const auto& input : inputNames)
            for (size_t i = 0; i < profiles.size(); ++i)
                if (const auto m = squash (profiles[i].match); m.isNotEmpty() && squash (input).contains (m))
                    return (int) i;
        return indexOf (kGenericName);
    }

    // The fixed parameter one entry moves with the layer focus `focus` (0 A, 1 B, 2 A+B): its
    // `param`, or for an "@module:n" entry its fallback. A layered parameter follows the focus (B:
    // the "b" id; A+B: A's id — linked editing moves B by the same knob distance), unless the entry
    // is pinned; anything else is set by its own id. False = the entry has no fixed parameter
    // ("@select", "@shift", "@tempoFine", "@power", the 22.6 transport targets, "@playStop", an
    // "@module:n" without fallback).
    static bool fixedTarget (const Control& c, int focus, Target& out,
                             const IdPredicate& isLayered = Modules::isLayeredParamId)
    {
        if ((c.kind != Kind::Param && c.kind != Kind::Module) || c.param.isEmpty())
            return false;
        const juce::String bp (Modules::kLayerBPrefix);
        if (! isLayered (c.param))     out = { c.param, false };
        else if (c.layer == Pin::A)    out = { c.param, true };
        else if (c.layer == Pin::B)    out = { bp + c.param, true };
        else                           out = { focus == 1 ? bp + c.param : c.param, false };
        return true;
    }

    // What CC `cc` on `channel` (1..16) moves while no module is selected — the fixed path. Never
    // returns an "@..." target as a parameter id.
    static std::vector<Target> resolve (const Profile& profile, int channel, int cc, int focus,
                                        const IdPredicate& isLayered = Modules::isLayeredParamId)
    {
        std::vector<Target> out;
        if (! isControllerChannel (channel))
            return out;
        for (const auto& c : profile.controls)
        {
            Target t;
            if (matches (c, channel, cc) && fixedTarget (c, focus, t, isLayered))
                out.push_back (std::move (t));
        }
        return out;
    }

    //==============================================================================================
    // %AppData%\JASS\Controllers
    static juce::File folder()
    {
        auto dir = PresetIO::jassFolder().getChildFile ("Controllers");
        dir.createDirectory();
        return dir;
    }

    //==============================================================================================
    // Story 22.12: factory profiles update themselves. A copy the player never edited — its content
    // is a factory version (one this JASS wrote, recorded in the sidecar, or one shipped before
    // 22.12, listed below) — is replaced by the shipped file; an edited copy is never touched.

    // FNV-1a 64 over the bytes, a leading UTF-8 BOM, trailing whitespace and every CR skipped (a
    // copy re-saved with CRLF, a BOM or a trailing newline added or removed = the same content).
    static juce::uint64 contentHash (const void* data, size_t size)
    {
        const auto* p = static_cast<const unsigned char*> (data);
        size_t begin = 0;
        if (size >= 3 && p[0] == 0xEF && p[1] == 0xBB && p[2] == 0xBF)
            begin = 3;
        while (size > begin && (p[size - 1] == ' ' || p[size - 1] == '\t' || p[size - 1] == '\r' || p[size - 1] == '\n'))
            --size;
        juce::uint64 h = 0xcbf29ce484222325ull;
        for (size_t i = begin; i < size; ++i)
        {
            if (p[i] == '\r')
                continue;
            h ^= p[i];
            h *= 0x100000001b3ull;
        }
        return h;
    }

    // Every version of a shipped file in the git history of Resources/Controllers (contentHash of
    // the blob; the commit that shipped it). Rule: whenever a factory file changes, append the
    // contentHash of its new content here — `JASS_Render --selftest` fails while the embedded file's
    // hash is missing. The list is what lets a copy without a sidecar record (any build before
    // 22.12) update itself.
    static bool isHistoricalFactoryHash (const juce::String& fileName, juce::uint64 hash)
    {
        static const juce::uint64 miniLab[] = {
            0xb7877555b1c1887full, // abc042f 22.1
            0xca26a4056030f14aull, // 0d30e41
            0xea902d32ae9a919cull, // b48bf32
            0x21b962ad9a77138cull, // e84d30f
            0xe9ec278c946d57a6ull, // 81ca930 22.5
            0x3e5bb854b84a7f2dull, // 8c9ed48
            0x0d2c6d8a4af59f28ull, // 6e4390a
            0xdec1ec7a029030e7ull, // eea0f34
            0x57e19bd3fb999bf9ull, // b7b103e 22.8
            0xad3d209615c5ad5dull, // 2ca4b3f 22.6
            0xf1889ff5a0480211ull, // d14fcc2 22.3
            0xdd59444b44b4e74eull, // b4b87c0 22.7
            0xd2dc5ead957f069aull, // 22.26
        };
        static const juce::uint64 generic[] = {
            0x0eda26fcf85d056dull, // abc042f 22.1
            0x1607ab03ef961911ull, // d14fcc2 22.3
            0x9bde6eba7358ce40ull, // 4e20f52
        };
        static const juce::uint64 mpkMini4[] = {
            0xfac160d45e3ef08eull, // 22.21
            0x695a38ccc4b944d8ull, // 22.22
            0x6dd85383883dd1bcull, // 22.26
        };
        auto in = [hash] (const auto& list) { return std::find (std::begin (list), std::end (list), hash) != std::end (list); };
        if (fileName == "MiniLab 3.json")     return in (miniLab);
        if (fileName == "Generic (GM).json")  return in (generic);
        if (fileName == "MPK Mini IV.json")   return in (mpkMini4);
        return false;
    }

    enum class SeedAction { Write, Current, Keep };   // write the shipped file / already it / edited, leave it

    // Pure: what happens to the AppData copy of shipped file `fileName`. `copyHash` matters only if
    // the copy exists; `recordedHash` = what this JASS last wrote there (0 = no record). With a
    // record only the recorded version counts as unedited — an older factory layout the player put
    // back on purpose is kept; the historical list applies only without a record.
    static SeedAction seedAction (bool copyExists, juce::uint64 copyHash, juce::uint64 shippedHash,
                                  const juce::String& fileName, juce::uint64 recordedHash)
    {
        if (! copyExists)                 return SeedAction::Write;
        if (copyHash == shippedHash)      return SeedAction::Current;
        const bool unedited = recordedHash != 0 ? copyHash == recordedHash
                                                : isHistoricalFactoryHash (fileName, copyHash);
        return unedited ? SeedAction::Write : SeedAction::Keep;
    }

    // The sidecar ".factory": one line per file JASS wrote, "<16 hex digits><TAB><file name>".
    // A missing file or a garbage line = no record.
    static constexpr const char* kSidecarName = ".factory";

    static std::map<juce::String, juce::uint64> parseSidecar (const juce::String& text)
    {
        std::map<juce::String, juce::uint64> out;
        for (const auto& line : juce::StringArray::fromLines (text))
        {
            const auto tab = line.indexOfChar ('\t');
            const auto hex = line.substring (0, tab).trim();
            const auto name = line.substring (tab + 1).trim();
            if (tab != 16 || hex.length() != 16 || ! hex.containsOnly ("0123456789abcdefABCDEF") || name.isEmpty())
                continue;
            out[name] = (juce::uint64) hex.getHexValue64();
        }
        return out;
    }

    static juce::String sidecarText (const std::map<juce::String, juce::uint64>& records)
    {
        juce::String s;
        for (const auto& [name, hash] : records)
            s << juce::String::toHexString ((juce::int64) hash).paddedLeft ('0', 16) << '\t' << name << '\n';
        return s;
    }

    // Copy each shipped profile into `dir`: a missing one is written (a deleted file comes back on
    // the next start), an unedited one is updated to the shipped content, an edited one is kept.
    // A profile the player added has no shipped file of its name and is never looked at. Call once
    // at startup, standalone only (the selftest passes a temp folder).
    static void seedFactoryProfiles (juce::File dir = folder())
    {
        const auto sidecar = dir.getChildFile (kSidecarName);
        auto records = parseSidecar (sidecar.existsAsFile() ? sidecar.loadFileAsString() : juce::String());
        const auto before = records;
        for (int i = 0; i < ControllerProfileFiles::namedResourceListSize; ++i)
        {
            int size = 0;
            const char* data = ControllerProfileFiles::getNamedResource (ControllerProfileFiles::namedResourceList[i], size);
            if (data == nullptr || size <= 0)
                continue;
            const juce::String fileName (ControllerProfileFiles::getNamedResourceOriginalFilename (ControllerProfileFiles::namedResourceList[i]));
            auto dest = dir.getChildFile (fileName);
            const auto shippedHash = contentHash (data, (size_t) size);
            const bool exists = dest.existsAsFile();
            juce::uint64 copyHash = 0;
            if (exists)
            {
                juce::MemoryBlock mb;
                if (! dest.loadFileAsData (mb))
                    continue;   // unreadable: leave it alone
                copyHash = contentHash (mb.getData(), mb.getSize());
            }
            const auto rec = records.find (fileName);
            switch (seedAction (exists, copyHash, shippedHash, fileName, rec != records.end() ? rec->second : 0))
            {
                case SeedAction::Write:
                    if (dest.replaceWithData (data, (size_t) size))
                        records[fileName] = shippedHash;
                    break;
                case SeedAction::Current:
                    records[fileName] = shippedHash;
                    break;
                case SeedAction::Keep:
                    DBG ("Controller profile " << fileName << " was edited: kept, factory update skipped");
                    break;
            }
        }
        if (records != before || (! records.empty() && ! sidecar.existsAsFile()))
            sidecar.replaceWithText (sidecarText (records));
    }

    // Every *.json in the folder that parses, sorted by name; a second file with a name already
    // taken is skipped (the hand pick and the combo address profiles by name).
    static std::vector<Profile> loadFolder (const IdPredicate& paramExists)
    {
        std::vector<Profile> out;
        auto files = folder().findChildFiles (juce::File::findFiles, false, "*.json");
        files.sort();
        for (const auto& f : files)
        {
            Profile p;
            if (! parseText (f.loadFileAsString(), f.getFileNameWithoutExtension(), paramExists, p))
                continue;
            bool taken = false;
            for (const auto& q : out) taken = taken || q.name == p.name;
            if (taken) { DBG ("Controller profile '" << p.name << "' in " << f.getFileName() << ": name taken, skipped"); continue; }
            // Story 22.20: "none" marks a keyboard row without profile (Settings.json "Keyboards").
            if (p.name == "none") { DBG ("Controller profile 'none' in " << f.getFileName() << ": reserved name, skipped"); continue; }
            out.push_back (std::move (p));
        }
        std::sort (out.begin(), out.end(), [] (const Profile& a, const Profile& b) { return a.name.compareNatural (b.name) < 0; });
        return out;
    }

    // Names + modification times of the folder's files: a change means "load again" (an edit
    // takes effect without a restart).
    static juce::String folderSignature()
    {
        juce::String sig;
        auto files = folder().findChildFiles (juce::File::findFiles, false, "*.json");
        files.sort();
        for (const auto& f : files)
            sig << f.getFileName() << ':' << f.getLastModificationTime().toMilliseconds() << ':' << f.getSize() << ';';
        return sig;
    }
};
