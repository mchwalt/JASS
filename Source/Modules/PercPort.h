#pragma once
#include <JuceHeader.h>
#include <functional>
#include "../Audio/Parameters.h"
#include "../Audio/PatternStore.h"    // PercPattern - the beat is content (AD-14)
#include "../DSP/PercSequencer.h"     // kLanes, kMaxSteps, kPageSteps
#include "../UI/PercGrid.h"           // the module's own step field

// PERC's view state and its port (Story 2.6, P-MOD-4). The module owns what it shows and edits: the
// writing ring (16.6), the shown page and FOLLOW, its step field. What only the instrument can do -
// the beat's cells, the playhead, sounding a lane, live recording, the STOP latch, the MIDI file
// dialogs - it asks for through PercPort. The instrument's key and timer routing calls the view
// (enter, key, tick); it never reaches the module by its id - the module tells its id (moduleId)
// where the instrument needs one as data (Record acts on the marked module, 22.10).
namespace Modules
{
    struct PercPort;

    class PercView
    {
    public:
        explicit PercView (PercPort& p) : port (p) {}

        // --- the writing ring (16.6): one cell the keys edit. Its lane is the selected lane (percLane -
        // the knobs below edit it too), its step lives here: 0-based, -1 = no ring. Never persisted.
        int  ring() const      { return ringStep; }
        void setRing (int step);   // -1 ends; >= 0 is a writing surface (ends the others), shows the ring's page
        void stopRing()        { setRing (-1); }
        int  ringLane() const;     // the selected lane, 0-based
        void ringReveal();         // bring the ring's half and page into view
        void ringWrite (int velocity);   // 127 / 64 / 0: write the cell, move on

        // The instrument's key routing. Both answer "taken"; both do nothing without a ring.
        bool enter (bool shift);                // ENTER: a hit at full strength; Shift: a soft one (64)
        bool key (const juce::KeyPress& key);   // ESC, the four arrows, BACKSPACE, SPACE

        void tick();   // the instrument's 30 Hz tick: FOLLOW, the end of the ring

        // --- live recording (22.10): one place for the REC latch, Record and the function pad. The
        // instrument refuses while PERC is off; only an accepted start is a writing surface.
        void setRecording (bool on);
        // --- the function pads (22.26): Record and Play (the STOP/PLAY pad on a PERC that stands
        // or is off) never fail because PERC is off or hidden - it is switched on and brought on
        // screen first. Stop is the port's hold and switches nothing.
        void switchOn();
        void record();   // on, on screen, live recording: the pattern runs
        void play();     // on, on screen, the pattern runs; a recording ends and it runs on

        void doublePattern();   // x2: the pattern repeats behind itself, LEN doubles

        // --- step pages (16.3)
        int  shownPage() const { return page; }
        void setPage (int p, bool manual);   // manual = a page button: pauses FOLLOW
        int  playingPage() const;            // -1 when the pattern stands
        bool follow() const    { return following; }
        void setFollow (bool f);             // re-latching jumps to the playing page

        // The module's step field (the bind sets it; the last one built). A ring nobody sees must not
        // keep taking keys: `shown` answers for it - by default the grid on screen. The host owns the
        // grid; the pointer follows its life, whatever the order the two are destroyed in.
        juce::Component::SafePointer<PercGrid> grid;
        std::function<bool()> shown;

    private:
        float param (const char* id) const;
        bool isShown() const { return shown ? shown() : (grid != nullptr && grid->isShowing()); }

        PercPort& port;
        int  ringStep = -1;
        bool onLast = false;     // edge: PERC switched off or on (ends the ring)
        int  page = 0;
        bool following = true;
    };

    struct PercPort
    {
        // --- the instrument's side
        juce::AudioProcessorValueTreeState* apvts = nullptr;
        PercPattern* pattern = nullptr;
        std::function<int()>  playingStep;                           // -1 when the pattern stands
        std::function<void (int lane, int velocity)> auditionLane;   // sound a lane now
        std::function<bool()> isRecording;
        std::function<bool (bool on)> setRecording;                  // false = refused (PERC is off)
        std::function<void (bool)> hold;                             // the STOP latch
        std::function<bool()> isHeld;
        std::function<void()> loadMidi, saveMidi;                    // the file dialogs and their messages (16.5)
        std::function<void()> writingStarted;                        // a ring was set / a recording began: one writing surface in the rack
        std::function<void()> bringOnScreen;                         // 22.26: PERC is on - show its frame now (on means shown)

        // --- the module's side
        juce::String moduleId;   // the id the module's frame carries
        PercView view { *this };
    };

    // -------------------------------------------------------------------------------------------------
    inline float PercView::param (const char* id) const
    {
        auto* v = port.apvts != nullptr ? port.apvts->getRawParameterValue (id) : nullptr;
        return v != nullptr ? v->load() : 0.0f;
    }

    inline void PercView::setRing (int step)
    {
        ringStep = step < 0 ? -1 : juce::jlimit (0, PercSequencer::kMaxSteps - 1, step);
        if (ringStep < 0)
            return;
        if (port.writingStarted)
            port.writingStarted();   // one ring in the rack: STEP SEQ's cursor ends
        ringReveal();
    }

    inline int PercView::ringLane() const
    {
        return juce::jlimit (0, PercSequencer::kLanes - 1, juce::roundToInt (param (Parameters::ID::percLane)) - 1);
    }

    // The page follows the ring (not a manual pick: FOLLOW stays latched and resumes when the ring
    // ends), and so does the shown half - also after a half arrow or a page button looked elsewhere.
    inline void PercView::ringReveal()
    {
        if (ringStep < 0)
            return;
        setPage (ringStep / PercSequencer::kPageSteps, false);
        if (grid != nullptr)
        {
            grid->showHalfOf (ringLane());
            grid->repaint();
        }
    }

    // The ring's cell gets that strength and the ring moves one step on; past LEN back to step 1 (STEP
    // SEQ's rule; ESC ends it). A hit set is heard as it will play - the soft one softer only while VEL
    // plays strengths; a rest is silent.
    inline void PercView::ringWrite (int velocity)
    {
        if (ringStep < 0 || port.pattern == nullptr)
            return;
        const int lane = ringLane();
        port.pattern->setVelocity (lane, ringStep, velocity);
        if (velocity > 0)
        {
            const bool velOn = param (Parameters::ID::percVel) > 0.5f;
            port.auditionLane (lane, velOn ? velocity : 127);
        }
        const int len  = (int) param (Parameters::ID::percLength);
        const int next = ringStep + 1;
        setRing ((next >= len || next >= PercSequencer::kMaxSteps) ? 0 : next);
        if (grid != nullptr)
            grid->repaint();
    }

    inline bool PercView::enter (bool shift)
    {
        if (ringStep < 0)
            return false;
        ringWrite (shift ? 64 : 127);
        return true;
    }

    // UP / DOWN are the one exception to the octave rule (maintainer 2026-12-14): they move the ring
    // between the lanes - selecting the lane as a click on its name does, without its sound - and are
    // always taken here, also on lane 1 / 8 where they go nowhere.
    inline bool PercView::key (const juce::KeyPress& k)
    {
        if (ringStep < 0)
            return false;
        if (k == juce::KeyPress::escapeKey)
        {
            stopRing();
            if (grid != nullptr) grid->repaint();
            return true;
        }
        if (k == juce::KeyPress::upKey || k == juce::KeyPress::downKey)
        {
            const int lane = ringLane();
            const int to   = lane + (k == juce::KeyPress::upKey ? -1 : 1);
            if (to >= 0 && to < PercSequencer::kLanes && grid != nullptr)
                grid->selectLane (to);
            ringReveal();
            return true;
        }
        if (k == juce::KeyPress::leftKey || k == juce::KeyPress::rightKey)
        {
            const int len  = (int) param (Parameters::ID::percLength);
            const int last = juce::jlimit (0, PercSequencer::kMaxSteps - 1, len - 1);
            setRing (juce::jlimit (0, last, ringStep + (k == juce::KeyPress::rightKey ? 1 : -1)));
            return true;
        }
        if (k == juce::KeyPress::backspaceKey)
        {
            if (ringStep > 0 && port.pattern != nullptr)
            {
                setRing (ringStep - 1);
                port.pattern->setVelocity (ringLane(), ringStep, 0);
            }
            ringReveal();
            return true;
        }
        if (k == juce::KeyPress::spaceKey)
        {
            ringWrite (0);
            return true;
        }
        return false;
    }

    inline int PercView::playingPage() const
    {
        const int s = port.playingStep();
        return s >= 0 ? s / PercSequencer::kPageSteps : -1;
    }

    inline void PercView::setPage (int p, bool manual)
    {
        page = juce::jlimit (0, PercSequencer::kMaxSteps / PercSequencer::kPageSteps - 1, p);
        if (manual)
            following = false;
        if (grid != nullptr)
            grid->setPageOffset (page * PercSequencer::kPageSteps);
    }

    inline void PercView::setFollow (bool f)
    {
        following = f;
        if (f)
            if (const int p = playingPage(); p >= 0) setPage (p, false);
    }

    inline void PercView::tick()
    {
        // FOLLOW: while the ring is set the page stays with the ring.
        if (following && ringStep < 0)
            if (const int p = playingPage(); p >= 0 && p != page)
                setPage (p, false);
        // The ring ends when PERC is switched (off or on - the STEP SEQ rule; arming it while off is
        // allowed), when LEN falls to or below its step, and when PERC is hidden or its grid is gone:
        // an unseen ring must not keep taking the arrows, ENTER and SPACE.
        const bool onNow = param (Parameters::ID::percOn) >= 0.5f;
        if (ringStep >= 0 && (! isShown() || onNow != onLast || ringStep >= (int) param (Parameters::ID::percLength)))
            stopRing();
        onLast = onNow;
    }

    inline void PercView::setRecording (bool on)
    {
        if (port.setRecording (on) && on && port.writingStarted)
            port.writingStarted();   // one recording at a time: STEP SEQ's cursor ends
    }

    // 22.26. The switch comes first: the instrument refuses a recording while PERC is off. The
    // reveal comes in the same call, also for a PERC that was on already: on but hidden does not
    // last (the rack switches a hidden module off, and the engine then ends the recording). Not
    // the rack's show / hide - showing restores the switch's default, which is off. Switching PERC
    // on ends a step ring, as every switch of it does (tick).
    inline void PercView::switchOn()
    {
        if (port.apvts != nullptr && param (Parameters::ID::percOn) < 0.5f)
            if (auto* on = port.apvts->getParameter (Parameters::ID::percOn))
            {
                on->beginChangeGesture();
                on->setValueNotifyingHost (1.0f);
                on->endChangeGesture();
            }
        if (port.bringOnScreen)
            port.bringOnScreen();
    }

    inline void PercView::record()
    {
        switchOn();
        setRecording (true);   // releases a held STOP itself
    }

    inline void PercView::play()
    {
        switchOn();
        if (port.setRecording) port.setRecording (false);
        if (port.hold)         port.hold (false);   // from STOP the pattern starts on step 1; a running one runs on
    }

    // x2 (maintainer 2026-08-30): the classic drum-machine "same bar again, then vary the copy". Capped
    // at kMaxSteps; short of the cap it copies what still fits (a partial doubling beats a dead
    // button), at the cap it does nothing. Cells go to the pattern, LEN is still a parameter.
    inline void PercView::doublePattern()
    {
        if (port.apvts == nullptr || port.pattern == nullptr)
            return;
        const int len    = (int) param (Parameters::ID::percLength);
        const int newLen = juce::jmin (2 * len, (int) PercSequencer::kMaxSteps);
        if (newLen <= len)
            return;
        for (int l = 0; l < PercSequencer::kLanes; ++l)
            for (int s = 0; s + len < newLen; ++s)
                port.pattern->setVelocity (l, s + len, port.pattern->velocity (l, s));   // 22.10: a recorded hit keeps its strength
        if (auto* lp = port.apvts->getParameter (Parameters::ID::percLength))
            lp->setValueNotifyingHost (lp->convertTo0to1 ((float) newLen));
    }
}
