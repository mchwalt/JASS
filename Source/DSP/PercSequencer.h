#pragma once
#include <JuceHeader.h>
#include <cmath>
#include <array>
#include "SamplePlayer.h"
#include "SampleBank.h"

// PERC (Story 16.1) — eight percussion tracks on a step grid, rendered straight into the master bus
// (four until Story 16.4: the MiniLab 3 has eight pads per bank).
//
// This is NOT a second note sequencer, and the difference is the whole design. JASS is monotimbral:
// SynthVoice::startNote starts every enabled generator for every note, and the effect chain (filter,
// distortion, delay, reverb, …) lives PER VOICE. A drum note emitted as MIDI would therefore come
// out as sawtooth-plus-sample through the bass's resonant lowpass. So PERC never enters a voice: it
// owns eight SamplePlayers of its own and mixes them into the buffer after the synth has rendered.
// "Dry" is the construction, not a setting — there is no chain here to be dry about.
//
// The maintainer's framing (2026-08-10) is the one to keep in mind while reading this: it is a
// SECOND SAMPLER INSTANCE living at processor level, which today happens to be pointed at a drum
// kit. That is why the playback is the stock SamplePlayer rather than bespoke drum code — sets,
// velocity layers, SFZ parsing and background loading all come along for free, and layer B can
// later carry any sampled instrument.
//
// Timing is sample-accurate off a step interval the processor resolves per block (tempo-synced via
// SyncDivision, or the free-running RATE). Allocation-free on the audio thread: fixed arrays, and
// the players hold their own buffers.
//
// Story 22.3: the controller's pads play the lanes by hand. AD-15 rule 3 reads "driven by a
// sequencer or the pads, never by the keyboard": the processor takes the notes of the profile's
// drum channel out of the MIDI buffer (they never reach a voice) and queues them here as pad
// events at their sample offset (addPadEvent). A hit fires its lane at the pad's velocity; pad
// pressure (poly aftertouch) above kRollOn rolls it - repeats at the step length, on the step grid
// while the pattern runs, counted from the roll's start while it stands. `padsLive` is the module's
// switch alone: the STOP latch holds the pattern, not the pads.
//
// Story 22.10: live recording - while the pattern runs and `recording` is set, the hits (and on-grid
// roll repeats) are quantised to the nearest step and handed to the processor, which writes them
// into the PatternStore. Each cell carries its velocity; the VEL switch (`useVelocity`) plays it.
class PercSequencer
{
public:
    static constexpr int kLanes    = 8;   // 4 until Story 16.4
    // 16.3: pattern capacity, same reasoning as StepSequencer — a generous fixed cap (the APVTS
    // parameter list cannot grow at runtime), shown one 48-step page at a time in the UI.
    // 16 pages since 2026-09-02, in step with the note sequencer: drums follow the song.
    static constexpr int kMaxSteps  = 768;   // was 192 (16.3), 48 (16.2), 32 before that
    static constexpr int kPageSteps = 48;    // one UI page of the grid (16.2 geometry)

    bool   enabled = false;
    double stepSeconds = 0.125;                 // one step; resolved per block by the processor
    int    length = 16;                         // 1..kMaxSteps (768) steps before the pattern repeats

    // The grid: per cell the hit's velocity, 0 = rest (22.10; a bool until then). The processor
    // copies it from the PatternStore per block.
    std::array<std::array<std::uint8_t, kMaxSteps>, kLanes> on {};
    // 22.10, PERC's VEL switch: on = a step fires at its stored velocity / 127 of the lane's level
    // (as a pad hit does), off = every step at full level, as before.
    bool useVelocity = false;
    // GM: kick, snare, closed + open hat; 16.4 adds clap, side stick, low tom, crash. The one
    // definition: PercSpecs takes the parameters' defaults from here.
    static constexpr std::array<int, kLanes> kDefaultNotes { 36, 38, 42, 46, 39, 37, 45, 49 };
    std::array<int, kLanes>    note  = kDefaultNotes;   // which instrument of the kit a lane fires
    std::array<double, kLanes> level { 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8 };
    std::array<double, kLanes> pan   { 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0 };  // -1 = left, +1 = right
    // The kit's master, 0..1 like every level knob in the rack. The headroom lives in kAmpScale
    // rather than in the knob's range: a sampled kit peaks well below a synth's raw output, so
    // full scale here is +12 dB over the recording and unity sits at a quarter turn.
    static constexpr double kAmpScale = 4.0;
    double amp = 0.5;

    // Story 22.3 — the pads. `padsLive`: PERC is switched on (its STOP latch does not count) - off,
    // pad events are dropped and every roll ends. The roll thresholds are pad pressure 0..127:
    // a held pad rolls from kRollOn and stops below kRollOff (hysteresis, no flutter at the edge).
    // Decided while the maintainer was away (2026-11-28) - tune here after the MiniLab test.
    static constexpr int kRollOn  = 20;
    static constexpr int kRollOff = 10;
    static constexpr int kMaxPadEvents = 128;   // per block; more are dropped (no allocation)
    enum class PadEvent : std::uint8_t { Hit, Pressure, Release };
    bool kitPending = false;   // the kit is being fetched (no source yet): silent, but the clock runs
    bool padsLive = false;

    // Queue one pad event for the next processBlock, `offset` samples into the block (events must
    // arrive in buffer order). Hit: `value` = velocity 1..127; Pressure: 0..127; Release: unused.
    // `source`: which input sent it (22.20: 0 the no-device path, 1 + slot a keyboard) - a lane held
    // by two keyboards rolls at the harder pressure. Events are kept in offset order (several inputs
    // queue theirs one after the other); equal offsets keep their arrival order.
    void addPadEvent (int offset, PadEvent kind, int lane, int value, int source = 0) noexcept
    {
        if (lane < 0 || lane >= kLanes)
            return;
        if (padCount >= kMaxPadEvents)
        {
            if (kind == PadEvent::Release)
                roll[(size_t) lane] = {};   // a lost release must not leave the roll running
            return;
        }
        offset = juce::jmax (0, offset);
        int at = padCount++;
        for (; at > 0 && pads[(size_t) at - 1].offset > offset; --at)
            pads[(size_t) at] = pads[(size_t) at - 1];
        pads[(size_t) at] = { offset, kind, (std::uint8_t) lane, (std::uint8_t) juce::jlimit (0, 127, value),
                              (std::uint8_t) juce::jlimit (0, kSources - 1, source) };
    }
    // Story 22.10 — live recording. While `recording` is set and the pattern runs (`enabled`), each
    // pad hit and each on-grid roll repeat is quantised to the nearest step of its lane and queued
    // here (lane, step, velocity); the processor drains the queue into the PatternStore right after
    // the block. Overdub: only that lane's step is written. A hit that rounds UP to the step about
    // to come has already sounded, so that lane's fire on it is skipped once (no double).
    bool recording = false;
    struct RecordedHit { std::uint8_t lane = 0, velocity = 0; std::int16_t step = 0; };
    static constexpr int kMaxRecorded = 256;   // per block; more are dropped (no allocation)
    int recordedCount() const noexcept { return recCount; }
    const RecordedHit& recordedAt (int i) const noexcept { return recorded[(size_t) i]; }

    // Every roll ends (the processor: the drum channel changed under a held pad). Audio thread.
    void clearRolls() noexcept { for (auto& r : roll) r = {}; }
    bool isRolling (int lane) const noexcept { return lane >= 0 && lane < kLanes && roll[(size_t) lane].rolling; }

    void prepare (double sr)
    {
        sampleRate = sr > 0.0 ? sr : 44100.0;
        for (auto& p : lanes)
        {
            p.setSampleRate (sampleRate);
            p.setEnabled (true);
            p.setMode (SamplePlayer::Mode::OneShot);   // a drum hit is a one-shot, always
            p.setRegion (0.0, 1.0);
            p.setSpeed (1.0);
            p.setStretchMode (false);                  // tape mode: a kit is played at its own pitch
            p.setReleaseFallback (0.0);                // let the sample ring out; nothing gates it
        }
        for (auto& r : roll) r = {};
        padCount = 0;
        reset();
    }

    void reset()
    {
        sampleCounter = 0;
        stepIndex = 0;
        litStep   = -1;
        startDelay = 0;
        suppress.fill (-1);   // 22.10: a restart fires every step again
    }

    // Hold the clock for `samples` before step 0 fires (the lanes still render, so a tail or a
    // grid preview is heard). The processor uses it when the drums (re)start under a RUNNING
    // figure: both wait for the figure's next step boundary and start step 0 together — the
    // running bass step finishes instead of being cut (maintainer 2026-10-11: "rhythmischer Ruck").
    void setStartDelay (int samples) { startDelay = juce::jmax (0, samples); }

    // 18.6: in a DAW the host owns the clock - the same contract as StepSequencer::syncToHost
    // (see there): host position in steps since the song start, nudged or set outright.
    void syncToHost (double stepsFromStart)
    {
        const int steps    = juce::jlimit (1, kMaxSteps, length);
        const int interval = juce::jmax (1, (int) (sampleRate * juce::jmax (0.01, stepSeconds)));
        // Host position inside the pattern cycle, in (fractional) steps.
        double host = std::fmod (stepsFromStart, (double) steps);
        if (host < 0.0) host += steps;
        // Local position: the step being played plus the way through it, less a pending hold.
        // sampleCounter == 0 means "stepIndex fires at this sample"; otherwise stepIndex is
        // already the NEXT step and the counter is the way through the current one.
        const double local = (sampleCounter == 0 ? (double) stepIndex
                                                 : (double) (stepIndex - 1) + sampleCounter / (double) interval)
                             - startDelay / (double) interval;
        double diff = std::fmod (local - host, (double) steps);   // > 0: the local clock is ahead
        if (diff >  steps * 0.5) diff -= steps;
        if (diff < -steps * 0.5) diff += steps;
        if (std::abs (diff) > 0.5)
        {
            // A transport jump (start, locate, loop wrap): set the clock outright.
            const double whole = std::floor (host);
            const int c = (int) std::lround ((host - whole) * interval);
            // Landed inside a step: in its first half the step is CHASED (fired now, late by c
            // samples, as a DAW chases a note the playhead starts inside of), in its second half
            // it is skipped and the next one fires on time. The nudge below pulls the few samples
            // of lateness back over the following blocks.
            if (c < interval / 2) { stepIndex = (int) whole % steps;       sampleCounter = 0; }
            else                  { stepIndex = ((int) whole + 1) % steps; sampleCounter = juce::jmin (interval - 1, c); }
            startDelay = 0;
            return;
        }
        const int d = (int) std::lround (diff * interval);
        if (d > 0)
            startDelay += d;                                                   // ahead: hold
        else if (d < 0 && sampleCounter > 0)                                   // behind: advance -
            sampleCounter = juce::jmin (interval - 1, sampleCounter - d);      // (0 fires now anyway)
    }

    // The kit. Handed in per block like the SAMPLER's set, so switching kits (or one arriving from
    // the background loader) simply takes effect — SamplePlayer::setSource is a no-op when unchanged.
    void setSource (const SampleSet* s)
    {
        // A ringing hit must not go on in another kit. SamplePlayer::setSource keeps an active
        // voice playing in the new set (right for the SAMPLER's set combo); here a kick went on
        // in the new kit's sample at the kick's rate - after a session end or a preset load that
        // switched SamsSonor to the default 'bass' set, a minute of bass two octaves down
        // (maintainer 2026-12-10). A kit change stops the lanes first.
        if (s != currentSet)
        {
            for (auto& p : lanes)
                p.reset();
            currentSet = s;
        }
        for (auto& p : lanes)
            p.setSource (s);
        haveSet = (s != nullptr);
    }

    // Samples from the START OF THE NEXT BLOCK until this pattern wraps to step 0. The STEP SEQ uses
    // it to enter on the downbeat instead of wherever the key happened to fall (Story 16.1 AC6):
    // the drums are the clock everything else joins, which is the one thing a beat cannot negotiate.
    int samplesToPatternStart() const
    {
        const int steps    = juce::jlimit (1, kMaxSteps, length);
        const int interval = stepInterval();
        const int toBoundary   = (sampleCounter == 0) ? 0 : interval - sampleCounter;
        const int stepsToWrap  = (steps - stepIndex % steps) % steps;
        return startDelay + toBoundary + stepsToWrap * interval;   // a pending start counts too
    }

    // Samples since the pattern's last start - the counterpart of samplesToPatternStart, for the
    // grace of a figure's quantised entry. -1 while the clock has not run yet (a pending start, or
    // nothing played): then there is no downbeat a figure could be late for.
    int samplesSincePatternStart() const
    {
        if (startDelay > 0 || litStep < 0)
            return -1;
        const int total = juce::jlimit (1, kMaxSteps, length) * stepInterval();
        return (total - samplesToPatternStart() % total) % total;
    }

    int currentStep() const noexcept { return stepIndex; }
    // What is sounding NOW. `stepIndex` has already been advanced to the next step by the time the
    // grid paints, so using it put the playhead one cell ahead of the beat you hear (fixed
    // 2026-08-11, when STEP SEQ got a playhead of its own and the two had to agree).
    int playingStep() const noexcept { return litStep; }

    // Advance the clock and ADD the eight tracks into the buffer. Called after the synth has
    // rendered and before the compressor, so PERC gets the master glue and the MASTER level and
    // nothing else.
    // Sound one lane once, now — the grid plays a step as you place it (maintainer 2026-08-11:
    // "links klick setzt und spielt die Note"). Called from the audio thread via an atomic the
    // processor consumes, so no lock and no allocation.
    // `gain` (22.3): a pad's velocity / pressure as a share of the lane's level; 1 = full level.
    void triggerLane (int lane, double gain = 1.0)
    {
        if (! haveSet || lane < 0 || lane >= kLanes)
            return;
        const int n = juce::jlimit (0, 127, note[(size_t) lane]);
        lanes[(size_t) lane].setLevel (level[(size_t) lane] * amp * kAmpScale * gain);
        // Velocity 127 to the sample (as the sequencer): the pad's dynamics are the level above,
        // so a soft hit is the same drum, quieter - not a different velocity layer of the kit.
        lanes[(size_t) lane].trigger (ratioFor (n), n, 127);
        chokeFrom (lane);
    }

    // Choke groups across the tracks (Story 12.7). A lane retriggering itself already cuts its
    // own tail inside SamplePlayer, so what this adds is the case a kit actually needs: the CLOSED
    // hat on one lane silencing the OPEN hat ringing on another. The kit declares it — `off_by=N`
    // on the closed hat, `group=N` on the open one — so nothing here knows anything about hi-hats.
    void chokeFrom (int lane)
    {
        const auto* z = lanes[(size_t) lane].currentZone();
        if (z == nullptr || z->offBy == 0)
            return;
        for (int o = 0; o < kLanes; ++o)
        {
            if (o == lane)
                continue;   // never choke the hit that just started
            if (const auto* oz = lanes[(size_t) o].currentZone(); oz != nullptr && oz->group == z->offBy)
                lanes[(size_t) o].chokeOff();
        }
    }

    // The clock of processBlock without its sound: the start delay, the step count, the playhead.
    // A skip pending for a step that passes (22.10) is spent, as a fired step spends it.
    void advanceSilently (int numSamples)
    {
        const int steps    = juce::jlimit (1, kMaxSteps, length);
        const int interval = stepInterval();
        for (int i = 0; i < numSamples; ++i)
        {
            if (startDelay > 0)
            {
                --startDelay;
                continue;
            }
            if (enabled && sampleCounter == 0)
            {
                const int s = stepIndex % steps;
                litStep = s;
                for (auto& sup : suppress)
                    if (sup == s) sup = -1;
                stepIndex = (stepIndex + 1) % steps;
            }
            if (++sampleCounter >= interval)
                sampleCounter = 0;
        }
    }

    void processBlock (juce::AudioBuffer<float>& buffer, int numSamples)
    {
        // 22.3: the module off (or no kit) ends every roll; this block's pad events are dropped.
        if (! padsLive || ! haveSet)
            for (auto& r : roll) r = {};
        const int padEvents = (padsLive && haveSet) ? padCount : 0;
        padCount = 0;   // consumed by this block, whatever happens below
        recCount = 0;   // 22.10: the queue holds this block's recorded hits (the processor drained the last)

        if (! haveSet)
        {
            // No kit: nothing to render, and nothing to preview either. While one is being FETCHED
            // the clock runs on in silence: a figure that entered on this clock (a state restored
            // at the start of the app, its kit still on the way from the disk) is then on the
            // beat when the drums come in. Standing still, the clock said "the pattern starts
            // now" for as long as the fetch took, the figure started at once, and the drums began
            // their bar whenever the kit landed (found 2026-12-25: a step apart after every start).
            if (kitPending)
                advanceSilently (numSamples);
            return;
        }

        const int steps    = juce::jlimit (1, kMaxSteps, length);
        const int interval = stepInterval();
        float* outL = buffer.getWritePointer (0);
        float* outR = buffer.getNumChannels() > 1 ? buffer.getWritePointer (1) : nullptr;
        int nextPad = 0;
        // 22.10: a skip pending for a step LEN no longer reaches would wait forever and later
        // swallow a real hit - drop it.
        for (auto& sup : suppress)
            if (sup >= steps) sup = -1;

        for (int i = 0; i < numSamples; ++i)
        {
            // 22.3: the pad events due at this sample, in buffer order.
            while (nextPad < padEvents && pads[(size_t) nextPad].offset <= i)
                handlePad (pads[(size_t) nextPad++], interval);
            // A roll lands on the step grid while the pattern runs (this sample is on its clock),
            // else on its own count.
            const bool onGrid = enabled && startDelay == 0;
            bool stepFired = false;
            std::uint32_t firedLanes = 0;

            // The clock only runs while the module is on (its switch IS the transport). The render
            // below runs either way, so a hit previewed from the grid — or the tail of one still
            // ringing when the module was switched off — is still heard.
            if (startDelay > 0)
            {
                --startDelay;   // waiting for the figure's boundary: the clock holds, the lanes render
            }
            else
            {
                if (enabled && sampleCounter == 0)
                {
                    const int s = stepIndex % steps;
                    litStep = s;
                    stepFired = true;
                    for (int l = 0; l < kLanes; ++l)
                    {
                        // 22.10: a hit recorded onto this step just before it came has sounded
                        // already - skip this lane once.
                        if (suppress[(size_t) l] == s)
                        {
                            suppress[(size_t) l] = -1;
                            firedLanes |= 1u << l;   // it sounded: a roll must not repeat it on this step
                            continue;
                        }
                        if (const auto vel = on[(size_t) l][(size_t) s]; vel != 0)
                        {
                            const int n = juce::jlimit (0, 127, note[(size_t) l]);
                            double g = level[(size_t) l] * amp * kAmpScale;
                            if (useVelocity)
                                g *= vel / 127.0;   // VEL on: the step's stored strength
                            lanes[(size_t) l].setLevel (g);
                            // Velocity 127, not the sequencer's 100: an SFZ tracks velocity per the spec
                            // default, so 100 costs 4.2 dB for nothing (the `Drum Pattern` preset had to
                            // compensate exactly that). Balance belongs on the LEVEL knob, where one can
                            // see it.
                            lanes[(size_t) l].trigger (ratioFor (n), n, 127);
                            chokeFrom (l);   // 12.7: a closed hat silences the open one on its own lane
                            firedLanes |= 1u << l;
                        }
                    }
                    stepIndex = (stepIndex + 1) % steps;
                }
                if (++sampleCounter >= interval)
                    sampleCounter = 0;
            }

            // 22.3: rolls. On the grid a repeat comes with each step (a lane whose own step just
            // fired is not hit twice, nor one the pad or the roll hit less than half a step ago - no
            // flam right after the strike, no double when the pattern starts mid-roll); standing,
            // every `interval` samples from the roll's start. The count is re-armed on every grid
            // step, so a STOP mid-roll keeps the pulse going.
            for (int l = 0; l < kLanes; ++l)
            {
                auto& r = roll[(size_t) l];
                if (! r.held)
                    continue;
                if (r.sinceHit < interval)
                    ++r.sinceHit;
                if (! r.rolling)
                    continue;
                if (onGrid)
                {
                    --r.countdown;   // runs on the grid too, so a STOP keeps the spacing from the last step
                    if (stepFired)
                    {
                        if ((firedLanes & (1u << l)) == 0 && r.sinceHit >= interval / 2)
                        {
                            triggerLane (l, r.pressure / 127.0);
                            recordHit (l, r.pressure, interval);   // 22.10: lands on the step that just fired
                            r.sinceHit = 0;
                        }
                        r.countdown = interval;
                    }
                }
                else if (--r.countdown <= 0)
                {
                    triggerLane (l, r.pressure / 127.0);
                    recordHit (l, r.pressure, interval);   // 22.10: e.g. during a start delay
                    r.sinceHit = 0;
                    r.countdown = interval;
                }
            }

            for (int l = 0; l < kLanes; ++l)
            {
                const auto o = lanes[(size_t) l].nextSample();
                // Constant power (sin/cos), so moving a lane off centre does not change how loud
                // it is — the same law the voice panner uses. PERC has to do this itself: it never
                // reaches the STEREO stage.
                const double a = (juce::jlimit (-1.0, 1.0, pan[(size_t) l]) + 1.0) * 0.25 * juce::MathConstants<double>::pi;
                outL[i] += o.l * (float) std::cos (a);
                if (outR != nullptr) outR[i] += o.r * (float) std::sin (a);
            }
        }
        // An event the loop did not reach (offset past the block) still counts: a hit then sounds
        // from the next block, a release is not lost.
        while (nextPad < padEvents)
            handlePad (pads[(size_t) nextPad++], interval);
    }

private:
    int stepInterval() const noexcept
    {
        return juce::jmax (1, (int) (sampleRate * juce::jmax (0.01, stepSeconds)));
    }

    // 22.3: one queued pad event, and each lane's roll (audio thread only).
    static constexpr int kSources = 9;   // 22.20: the no-device path + 8 keyboards
    struct PadQueued { int offset = 0; PadEvent kind = PadEvent::Hit; std::uint8_t lane = 0, value = 0, source = 0; };
    struct Roll
    {
        bool held = false;      // the pad is down (hit seen, no release yet)
        int  holders = 0;       // 22.20: pads holding this lane (two keyboards: the roll ends at the last release)
        bool rolling = false;
        int  pressure = 0;      // pad pressure, 0..127 (22.20: the highest of the inputs holding it)
        std::array<std::uint8_t, kSources> pressureBy {};   // 22.20: each input's latest pressure on this lane
        int  countdown = 0;     // samples to the next repeat while the pattern stands
        int  sinceHit = 0;      // samples since the pad's hit or the roll's last repeat (capped at a step)
    };
    void handlePad (const PadQueued& e, int interval) noexcept
    {
        auto& r = roll[(size_t) e.lane];
        switch (e.kind)
        {
            case PadEvent::Hit:
                triggerLane ((int) e.lane, e.value / 127.0);   // the first hit keeps its velocity
                recordHit ((int) e.lane, e.value, interval);   // 22.10: quantised into the grid
                if (r.held)
                    ++r.holders;   // 22.20: another pad joins a held lane - a running roll goes on
                else
                {
                    r = {};
                    r.held = true;
                    r.holders = 1;
                }
                break;
            case PadEvent::Pressure:
            {
                if (! r.held)
                    break;
                r.pressureBy[(size_t) e.source] = e.value;
                int top = 0;
                for (auto p : r.pressureBy) top = juce::jmax (top, (int) p);
                r.pressure = top;
                if (! r.rolling && r.pressure >= kRollOn)
                {
                    r.rolling = true;
                    // Standing: the first repeat one step after the roll starts (+1: the count
                    // already ticks on this very sample, after the event).
                    r.countdown = interval + 1;
                }
                else if (r.rolling && r.pressure < kRollOff)
                    r.rolling = false;
                break;
            }
            case PadEvent::Release:
                if (r.holders > 1)   // 22.20: another pad still holds the lane - its roll goes on
                {
                    --r.holders;
                    r.pressureBy[(size_t) e.source] = 0;
                    int top = 0;
                    for (auto p : r.pressureBy) top = juce::jmax (top, (int) p);
                    r.pressure = top;
                    if (r.rolling && r.pressure < kRollOff)
                        r.rolling = false;
                    break;
                }
                r = {};
                break;
        }
    }
    std::array<PadQueued, kMaxPadEvents> pads {};
    int padCount = 0;
    std::array<Roll, kLanes> roll {};

    // 22.10: quantise a hit sounding NOW to the nearest step and queue it. Called before this
    // sample's step fire (a pad) or right after it (a grid repeat). `sampleCounter` is the way
    // through the current step (stepIndex - 1); 0 means stepIndex fires on this very sample.
    // First half of a step: that step; second half: the next one (wrapping at LEN), whose fire for
    // this lane is then skipped once - the hit has sounded. While a start delay holds the clock the
    // pattern has not begun: the hit is on the first step to come, skipped there only if the hit
    // was within half a step of it.
    void recordHit (int lane, int vel, int interval) noexcept
    {
        if (! (enabled && recording) || vel <= 0 || lane < 0 || lane >= kLanes || recCount >= kMaxRecorded)
            return;
        const int steps = juce::jlimit (1, kMaxSteps, length);
        const int next  = stepIndex % steps;
        const int prev  = (stepIndex - 1 + steps) % steps;
        int step;
        bool skipFire;
        if (startDelay > 0)
        {
            // The pattern has not started yet: every hit belongs to the first step; within half a
            // step of it, it has sounded close enough to skip that step's fire.
            step = next;
            skipFire = startDelay <= interval / 2;
        }
        else if (sampleCounter == 0 || sampleCounter >= interval / 2) { step = next; skipFire = true; }
        else                                                          { step = prev; skipFire = false; }
        if (skipFire)
            suppress[(size_t) lane] = step;
        recorded[(size_t) recCount++] = { (std::uint8_t) lane, (std::uint8_t) juce::jlimit (1, 127, vel), (std::int16_t) step };
    }
    std::array<RecordedHit, kMaxRecorded> recorded {};
    int recCount = 0;
    std::array<int, kLanes> suppress { -1, -1, -1, -1, -1, -1, -1, -1 };   // step whose fire a lane skips once

    // Same transposition rule as a voice: the zone's own root then plays it at its natural speed,
    // so a chromatically mapped kit sounds as recorded.
    static double ratioFor (int midiNote)
    {
        return juce::MidiMessage::getMidiNoteInHertz (midiNote)
             / juce::MidiMessage::getMidiNoteInHertz (60);
    }

    std::array<SamplePlayer, kLanes> lanes;
    double sampleRate = 44100.0;
    int    sampleCounter = 0;
    int    startDelay = 0;   // samples still to wait before step 0 (setStartDelay)
    int    stepIndex = 0;
    int    litStep = -1;   // step sounding right now (playhead); stepIndex is already the next one
    bool   haveSet = false;
    const SampleSet* currentSet = nullptr;   // the kit handed in last (setSource: a change stops the lanes)
};
