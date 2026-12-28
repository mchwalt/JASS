#pragma once
#include <JuceHeader.h>
#include <array>
#include <atomic>
#include <functional>
#include "ModuleRegistry.h"           // kLayerBPrefix
#include "../Audio/Parameters.h"
#include "../Audio/PatternStore.h"    // StepPattern - the figure is content (AD-14)
#include "../DSP/StepSequencer.h"     // kMaxSteps, kPageSteps

// STEP SEQ's view state and its port (Story 2.6, P-MOD-4). The module owns what it shows and edits:
// the write cursor, the shown page and FOLLOW of each layer's figure, the preview note. What only the
// instrument can do - the figure's cells, the playhead, the latch, sounding a note, the MIDI file
// dialogs - it asks for through StepSeqPort. The instrument's key, MIDI and timer routing calls the
// view (enter, key, noteParked, tick); it never reaches the module by its id.
//
// One view for both layers' STEP SEQ: there is ONE write cursor in the rack (21.8), sitting in one
// lane's figure at a time (lane 0 = layer A, 1 = layer B).
namespace Modules
{
    struct StepSeqPort;

    class StepSeqView
    {
    public:
        static constexpr int kLanes = PatternStore::kStepLanes;
        explicit StepSeqView (StepSeqPort& p) : port (p) {}

        // --- the write cursor (Story 15.4): the step the next played note lands in; -1 = not writing.
        // UI state only: no parameter, nothing persisted. Setting it arms the lane in the processor,
        // which then stops looking for a root note.
        int  cursor() const      { return cursorStep; }
        int  cursorLane() const  { return lane; }
        void setCursor (int toLane, int step);   // -1 stops; also drives that lane's record flag
        void stopCursor()        { setCursor (lane, -1); }
        // 15.10: a cursor exists only in a STEP SEQ that is on screen, and only inside the figure. The
        // module's frame reports (ModuleDescriptor::onShownChanged); a view no frame ever spoke to is
        // seen. setCursor refuses an unseen lane and a step behind LEN - without any other effect.
        void setSeen (int l, bool shown);
        bool canWrite (int l) const { return seen[(size_t) (l & 1)]; }
        // 15.12: Record and the function pads. A STEP SEQ that is not on screen or switched off is
        // brought there first (StepSeqPort::bringOnScreen) and switched on, then the ring stands on
        // step 1 - Record never fails for a reason the player at the keyboard cannot see. A port
        // that cannot bring anything on screen records only where it could before.
        void record (int l);

        void writeNote (int midiNote);   // the cursor's step from a played note, then on
        void skipStep();                 // SPACE: this step is a rest, then on
        void keepStep (bool accent);     // ENTER / Shift+ENTER: this step plays (plain / accented), then on (15.9)
        void advanceCursor();            // next step; from the last step onto the append place (15.11)
        // 15.11: after a write on the last step the ring waits ONE step behind LEN - the append place.
        // The next write lands there and makes the figure one step longer. Only advanceCursor puts the
        // ring there; it exists only where the instrument can raise LEN (StepSeqPort::growLength) and
        // below the maximum - otherwise the ring goes back to step 1.
        bool isAppending() const { return appending; }

        // The instrument's key routing. Both answer "taken"; both do nothing without a cursor.
        // repeat: the key is held and this is its auto-repeat - taken, but it does not write on the
        // append place (a held key would otherwise run LEN up to the maximum).
        bool enter (bool shift, bool repeat = false);                  // ENTER / Shift+ENTER
        bool key (const juce::KeyPress& key, bool repeat = false);     // ESC, LEFT / RIGHT, BACKSPACE, SPACE

        // A played note, parked for tick(). Called on the AUDIO thread for hardware MIDI: one read of
        // the armed flag, one atomic store. fromLayer: the layer of a pinned keyboard (22.20), -1 = any.
        void noteParked (int midiNote, int fromLayer);
        bool isArmed() const { return armed.load(); }

        // The instrument's 30 Hz tick: the preview's timeout, FOLLOW, the note boxes when the pitch
        // reference moved, the parked note, the end of writing when the module is switched.
        void tick();
        void shutdown();   // the window closes: no lane stays armed, no preview keeps sounding

        // --- step pages (16.3)
        int  shownPage (int l) const { return page[(size_t) l]; }
        void setPage (int l, int p, bool manual);   // manual = a page button: pauses FOLLOW
        int  playingPage (int l) const;             // -1 when the figure stands
        bool follow (int l) const   { return following[(size_t) l]; }
        void setFollow (int l, bool f);             // re-latching jumps to the playing page

        // --- the preview of a step while it is edited (15.3)
        int  pitchReference (int l) const;   // the root a step offset sounds against (15.6)
        void audition (int l, int semitones, bool sounding, bool accented = false);
        void auditionGated (int l, int semitones, bool accented, int gate);
        void stopAudition();

        bool isOn (int l) const;      // the layer's STEP SEQ switch
        int  length (int l) const;    // LEN

    private:
        static constexpr int kPendingFromB = 256;   // 22.20: parked by a keyboard pinned to B (B's figure only)
        static constexpr int kPendingFromA = 512;   // ...pinned to A (A's figure only)
        juce::String prefix (int l) const { return l == 0 ? juce::String() : juce::String (kLayerBPrefix); }
        float param (int l, const char* id) const;
        void moveCursor (int toLane, int step, bool append);   // setCursor's body; append: onto the append place
        bool canAppend (int len) const;
        bool grown();   // after a write: on the append place LEN goes up by one; false = the ring went to step 1

        StepSeqPort& port;
        int cursorStep = -1, lane = 0;
        bool appending = false;   // 15.11: the ring stands on the append place (cursorStep == LEN)
        std::atomic<bool> armed { false };
        std::atomic<int>  pending { -1 };
        std::array<int,  kLanes> page {};
        std::array<bool, kLanes> following { true, true };
        std::array<int,  kLanes> refShown { -1, -1 };     // the reference the note boxes were last texted with
        std::array<bool, kLanes> onLast { false, false }; // edge: the module was switched
        std::array<bool, kLanes> seen { true, true };     // 15.10: the lane's frame is on screen
        int  auditionNote = -1;        // MIDI note previewing, or -1
        int  auditionChannel = 1;      // ...and the channel it sounds on
        bool auditionAccented = false;
        int  auditionTicks = 0;        // 30 Hz ticks until the safety release (a wheel or a typed value has no drag end)
    };

    struct StepSeqPort
    {
        // --- the instrument's side
        juce::AudioProcessorValueTreeState* apvts = nullptr;
        std::function<StepPattern& (int lane)> pattern;
        std::function<int (int lane)>    playingStep;     // -1 when the figure stands
        std::function<double (int lane)> stepSeconds;     // the step length last resolved (SYNC against the tempo, or RATE)
        std::function<bool (int lane)>   isLatched;
        std::function<int (int lane)>    latchRoot;
        std::function<void (int lane, bool armed)> setRecordArmed;
        std::function<void (int channel, int note, float velocity)> noteOn;   // the keyboard state
        std::function<void (int channel, int note)> noteOff;
        std::function<int (int lane)>    auditionChannel; // the layer's preview channel (21.8)
        std::function<int()>             baseOctave;      // the computer keys' octave: the reference without a latch
        std::function<void()>            refreshReadouts; // the rack re-texts the note boxes
        std::function<void (int lane)>   loadMidi, saveMidi;   // the file dialogs and their messages (15.8)
        std::function<void()>            writingStarted;  // a cursor was set: one writing surface in the rack
        // 15.11: LEN of that layer's figure plus one - false when it did not rise (at the maximum). The
        // instrument's, because it is not an edit to mirror onto the other layer (the A+B view).
        std::function<bool (int lane)>   growLength;
        // 15.12: show that layer's STEP SEQ - the layer view, in the A+B view the module's A | B, and
        // a module that is on but not shown. The rack's and the layer selection's, hence here.
        std::function<void (int lane)>   bringOnScreen;
        std::function<void()>            intoView;        // 7.7: the frame, shown but rolled out of sight, comes into the clip
        juce::String moduleId;   // the rack entry both layers' STEP SEQ share; set by the bind

        // --- the module's side
        StepSeqView view { *this };
    };

    // -------------------------------------------------------------------------------------------------
    inline float StepSeqView::param (int l, const char* id) const
    {
        auto* v = port.apvts != nullptr ? port.apvts->getRawParameterValue (prefix (l) + id) : nullptr;
        return v != nullptr ? v->load() : 0.0f;
    }
    inline bool StepSeqView::isOn (int l) const   { return param (l, Parameters::ID::seqOn) >= 0.5f; }
    inline int  StepSeqView::length (int l) const { return (int) param (l, Parameters::ID::seqLength); }

    // While a figure is LATCHED the reference is its latched root: what you click is what the loop
    // plays (15.6). Without a latch it is the computer keyboard's current C, moving with the octave keys.
    inline int StepSeqView::pitchReference (int l) const
    {
        return port.isLatched (l) ? port.latchRoot (l) : 12 * port.baseOctave();
    }

    inline void StepSeqView::stopAudition()
    {
        if (auditionNote >= 0)
            port.noteOff (auditionChannel, auditionNote);
        auditionNote  = -1;
        auditionTicks = 0;
    }

    // Sound the step that is being edited (15.3). It rides the layer's own preview channel: channel 1
    // is swallowed while STEP SEQ or the ARP runs - precisely the moment a preview is wanted.
    inline void StepSeqView::audition (int l, int semitones, bool sounding, bool accented)
    {
        const int ch = port.auditionChannel (l);
        if (! sounding)
        {
            stopAudition();
            return;
        }
        const int note = juce::jlimit (0, 127, pitchReference (l) + semitones);
        if (note != auditionNote || accented != auditionAccented || ch != auditionChannel)   // an accent change re-triggers too (15.2)
        {
            if (auditionNote >= 0)
                port.noteOff (auditionChannel, auditionNote);   // re-trigger: a drag scrubs the scale
            // 100 is what the sequencer emits for a plain step; an ACCENTED one plays hot (127), so
            // the preview sounds exactly like the figure will (15.2).
            port.noteOn (ch, note, accented ? 1.0f : 100.0f / 127.0f);
            auditionNote = note;
            auditionChannel = ch;
            auditionAccented = accented;
        }
        auditionTicks = 24;   // ~0.8 s at 30 Hz - a hanging note is worse than a short one
    }

    // The GATE row's preview (maintainer 2026-10-10): the step's pitch for gate % of the step length
    // the figure itself gives the note. TIE and SLIDE have no second step to run into here, so they
    // sound as one full step. Always a fresh attack: hearing the length means hearing it end.
    inline void StepSeqView::auditionGated (int l, int semitones, bool accented, int gate)
    {
        stopAudition();   // re-trigger: a note still sounding would just be extended
        audition (l, semitones, true, accented);
        const double frac = gate >= StepPattern::kGateTie ? 1.0 : juce::jlimit (5, 100, gate) / 100.0;
        const double hold = frac * juce::jmax (0.02, port.stepSeconds (l));
        auditionTicks = juce::jmax (1, juce::roundToInt (hold * 30.0));   // the tick runs at 30 Hz
    }

    inline void StepSeqView::setSeen (int l, bool shown)
    {
        seen[(size_t) (l & 1)] = shown;
        if (! shown && cursorStep >= 0 && lane == (l & 1))
            stopCursor();   // as ESC ends it: disarmed, the parked note dropped, FOLLOW resumes
    }

    inline void StepSeqView::setCursor (int toLane, int step) { moveCursor (toLane, step, false); }

    inline void StepSeqView::record (int l)
    {
        l &= 1;
        if (port.bringOnScreen != nullptr)
        {
            if (! canWrite (l) || ! isOn (l))
                port.bringOnScreen (l);
            if (! isOn (l) && port.apvts != nullptr)
                if (auto* on = port.apvts->getParameter (prefix (l) + Parameters::ID::seqOn))
                {
                    on->beginChangeGesture();
                    on->setValueNotifyingHost (1.0f);
                    on->endChangeGesture();
                    // The switch-on is this press's own: tick() must not read it as the player
                    // switching the module, which ends the writing.
                    onLast[(size_t) l] = true;
                    port.bringOnScreen (l);   // on means shown: the frame comes with it
                }
        }
        if (isOn (l))
            setCursor (l, 0);   // refused where the frame did not come (15.10)
        if (port.intoView != nullptr)
            port.intoView();    // 7.7: on screen is not yet in sight - the rack may be rolled elsewhere
    }

    inline bool StepSeqView::canAppend (int len) const
    {
        return port.growLength != nullptr && len > 0 && len < StepSequencer::kMaxSteps;
    }

    inline void StepSeqView::moveCursor (int toLane, int step, bool append)
    {
        if (step == cursorStep && toLane == lane)
            return;
        // Stopping "the cursor of" a lane that has none is nothing - it must not end the other lane's
        // (15.10: the pad of the layer not shown starts its figure while the shown one is written).
        if (step < 0 && toLane != lane)
            return;
        // 15.10: no cursor out of sight, none behind the end of the figure (a touch right of LEN
        // sounds its step and selects nothing). Refused BEFORE anything else happens: the other
        // lane's cursor stays, nothing is armed, no writingStarted. A missing LEN (0) refuses nothing.
        // 15.11: the one step behind LEN is open to advanceCursor alone (append) - never to a touch.
        if (step >= 0)
            if (const int len = length (toLane); ! canWrite (toLane) || (len > 0 && step >= len && ! (append && step == len)))
                return;
        // A ring that ends on the append place of a full page leaves the view on the page behind
        // the figure: back to the figure's last page.
        if (appending && step < 0 && lane == toLane)
            if (const int len = length (lane); len > 0 && cursorStep == len && len % StepSequencer::kPageSteps == 0)
                setPage (lane, (len - 1) / StepSequencer::kPageSteps, false);
        appending = append && step >= 0;
        if (toLane != lane)   // 21.8: one cursor - taking it into another STEP SEQ ends the old one
        {
            port.setRecordArmed (lane, false);
            pending.store (-1);   // a note parked for the old figure must not land in the new one (review)
        }
        lane = toLane;
        cursorStep = step;
        armed.store (cursorStep >= 0);
        port.setRecordArmed (lane, cursorStep >= 0);
        if (cursorStep < 0)
            pending.store (-1);   // drop anything parked between the last note and the stop
        else if (port.writingStarted)
            port.writingStarted();   // 22.10 / 16.6: one recording, one writing ring at a time
        // Step pages (16.3): editing wins over the playhead - the shown page follows the cursor across
        // a 48-step boundary. Not a manual page pick: FOLLOW stays latched and resumes once it stops.
        if (cursorStep >= 0)
            setPage (lane, cursorStep / StepSequencer::kPageSteps, false);
    }

    inline int StepSeqView::playingPage (int l) const
    {
        const int s = port.playingStep (l);
        return s >= 0 ? s / StepSequencer::kPageSteps : -1;
    }

    // A MANUAL pick - a page button - pauses FOLLOW (the Logic / Cubase catch convention): the display
    // must never flip away under an editing cursor.
    inline void StepSeqView::setPage (int l, int p, bool manual)
    {
        page[(size_t) l] = juce::jlimit (0, StepSequencer::kMaxSteps / StepSequencer::kPageSteps - 1, p);
        if (manual)
            following[(size_t) l] = false;
    }

    inline void StepSeqView::setFollow (int l, bool f)
    {
        following[(size_t) l] = f;
        if (f)   // re-latching jumps to the playing page and resumes following
            if (const int p = playingPage (l); p >= 0) setPage (l, p, false);
    }

    // Write the played note into the cursor's step and move on. The value is the offset from
    // pitchReference() - the SAME reference the preview uses (15.3), so what a knob sounds and what a
    // key writes agree; with a latch running the keys played are the notes the figure then plays (15.6).
    inline void StepSeqView::writeNote (int midiNote)
    {
        if (cursorStep < 0 || cursorStep >= StepSequencer::kMaxSteps)
            return;
        auto& fig       = port.pattern (lane);
        const int semis = juce::jlimit (-24, 24, midiNote - pitchReference (lane));
        fig.setPitch (cursorStep, semis);
        fig.setOn (cursorStep, true);   // a written step is not a rest (AC3)
        audition (lane, semis, true);   // hear what was just written, through the one preview path
        if (grown()) advanceCursor();
    }

    // SPACE: this step stays silent. Skipping SWITCHES THE STEP OFF - a step merely passed by would
    // play whatever is parked there (maintainer 2026-08-11). The pitch is left alone, so switching the
    // step back on restores what was written there.
    inline void StepSeqView::skipStep()
    {
        if (cursorStep < 0)
            return;
        port.pattern (lane).setOn (cursorStep, false);
        if (grown()) advanceCursor();
    }

    // ENTER makes the step plain (an accented step loses its accent - no other key removes one),
    // Shift+ENTER accented. Pitch and GATE stay. The accent is written before the switch, as the corner
    // switch does, so the audio thread never plays a stale accent. The preview is the gated one: two
    // neighbouring steps on the same pitch sound as two notes.
    inline void StepSeqView::keepStep (bool accent)
    {
        if (cursorStep < 0 || cursorStep >= StepSequencer::kMaxSteps)
            return;
        auto& fig = port.pattern (lane);
        fig.setAccent (cursorStep, accent);
        fig.setOn (cursorStep, true);
        auditionGated (lane, fig.pitch (cursorStep), accent, fig.gate (cursorStep));
        if (grown()) advanceCursor();
    }

    // 15.11: the cell is written FIRST, then LEN goes up - the other order lets one audio block play
    // what was parked on the step. The ring is then on the figure's last step and advanceCursor takes
    // it to the new append place. LEN that did not rise: back to step 1, as at the maximum.
    inline bool StepSeqView::grown()
    {
        // The flag is checked against LEN in tick() only: LEN changed since (a preset load, the
        // host) and a key before the next tick must not grow a figure the ring no longer ends.
        if (! appending || cursorStep != length (lane))
        {
            appending = false;
            return true;
        }
        appending = false;
        if (port.growLength != nullptr && port.growLength (lane) && length (lane) > cursorStep)
            return true;
        setCursor (lane, 0);
        return false;
    }

    // From the last step onto the append place, one step behind LEN (15.11, maintainer 2026-12-26:
    // the figure grows with the NEXT note - sixteen notes at LEN 16 stay LEN 16). Where nothing can
    // grow - LEN at its maximum, a port without growLength - back to step 1 (2026-12-14).
    inline void StepSeqView::advanceCursor()
    {
        if (cursorStep < 0)
            return;
        const int len  = length (lane);
        const int next = cursorStep + 1;
        if (next == len && canAppend (len))
            moveCursor (lane, next, true);
        else
            setCursor (lane, (next >= len || next >= StepSequencer::kMaxSteps) ? 0 : next);
    }

    inline bool StepSeqView::enter (bool shift, bool repeat)
    {
        if (cursorStep < 0)
            return false;
        if (repeat && appending)
            return true;   // a held ENTER stops at the end of the figure
        keepStep (shift);
        return true;
    }

    inline bool StepSeqView::key (const juce::KeyPress& k, bool repeat)
    {
        if (cursorStep < 0)
            return false;
        // ESC ends figure-writing (15.4): entry is cheap - every touch of a step knob moves the cursor
        // there - so the universal "stop editing" key is the exit.
        if (k == juce::KeyPress::escapeKey)
        {
            stopCursor();
            return true;
        }
        // LEFT / RIGHT move the cursor without touching the figure (15.6).
        if (k == juce::KeyPress::leftKey || k == juce::KeyPress::rightKey)
        {
            const int last = juce::jmin (length (lane), (int) StepSequencer::kMaxSteps) - 1;
            const int dir  = (k == juce::KeyPress::rightKey) ? 1 : -1;
            if (appending && dir > 0)
                return true;   // nothing behind the append place; RIGHT never enters it either (last)
            setCursor (lane, juce::jlimit (0, last, cursorStep + dir));
            return true;
        }
        // BACKSPACE takes back the last entry: the cursor one step back AND that step switched off. The
        // pitch survives (the SPACE rule). On the first step the key is consumed, nothing changes.
        if (k == juce::KeyPress::backspaceKey)
        {
            if (cursorStep > 0)
            {
                const int prev = cursorStep - 1;
                setCursor (lane, prev);
                port.pattern (lane).setOn (prev, false);
            }
            return true;
        }
        // SPACE: leave this step empty and move on - a rest is the one thing no note key can express.
        if (k == juce::KeyPress::spaceKey)
        {
            if (! (repeat && appending))   // a held SPACE stops at the end of the figure
                skipStep();
            return true;
        }
        return false;
    }

    inline void StepSeqView::noteParked (int midiNote, int fromLayer)
    {
        if (! armed.load())
            return;
        pending.store ((midiNote & 127) | (fromLayer == 1 ? kPendingFromB : fromLayer == 0 ? kPendingFromA : 0));
    }

    inline void StepSeqView::tick()
    {
        // A knob moved by the wheel or the value box never reports a drag end: the preview closes on a timeout.
        if (auditionTicks > 0 && --auditionTicks == 0)
            stopAudition();

        // FOLLOW (16.3): while a figure runs, the shown page tracks the playhead's page. Editing wins -
        // while the cursor is set in this lane the display stays with the cursor.
        for (int l = 0; l < kLanes; ++l)
            if (following[(size_t) l] && ! (cursorStep >= 0 && lane == l))
                if (const int p = playingPage (l); p >= 0 && p != page[(size_t) l])
                    setPage (l, p, false);

        // The note boxes resolve their names over the root that actually sounds (15.6): re-text them
        // when that reference moves - a new latch, a stopped one, an octave shift.
        {
            bool moved = false;
            for (int l = 0; l < kLanes; ++l)
                if (const int ref = pitchReference (l); ref != refShown[(size_t) l])
                {
                    refShown[(size_t) l] = ref;
                    moved = true;
                }
            if (moved && port.refreshReadouts)
                port.refreshReadouts();
        }

        // Writing (15.4) happens HERE, on the message thread, from the note noteParked left.
        for (int l = 0; l < kLanes; ++l)
        {
            const bool onNow = isOn (l);
            if (cursorStep >= 0 && lane == l)
            {
                // The writing ends when the module is SWITCHED - off AND on (maintainer 2026-11-23: off
                // and on again must leave entry for sure). Being off is no reason on its own: writing
                // into a silent sequencer is a sane way to work (and the only quiet one).
                // 15.10: ...and when LEN is turned below the cursor's step (the ring on step 8 stays
                // at LEN 8 and ends at LEN 7) - before a parked note can land behind the figure.
                // 15.11: the append place is the one exception, and only as long as LEN stands where
                // advanceCursor left it: LEN turned up puts the ring inside the figure (no longer
                // appending), turned below it ends the writing like any other ring.
                const int len = length (l);
                if (appending && cursorStep != len)
                    appending = false;
                if (onLast[(size_t) l] != onNow || (len > 0 && cursorStep >= len && ! appending))
                    stopCursor();
                else if (const int p = pending.exchange (-1); p >= 0)
                {
                    // 22.20: a pinned keyboard's key writes into its own layer's figure only.
                    if (((p & kPendingFromB) == 0 || lane == 1) && ((p & kPendingFromA) == 0 || lane == 0))
                        writeNote (p & 127);
                }
            }
            onLast[(size_t) l] = onNow;
        }
    }

    inline void StepSeqView::shutdown()
    {
        if (port.setRecordArmed)
            for (int l = 0; l < kLanes; ++l)
                port.setRecordArmed (l, false);   // a closed window must never leave a sequencer rootless
        stopAudition();
    }
}
