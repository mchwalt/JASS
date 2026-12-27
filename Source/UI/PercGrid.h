#pragma once
#include <JuceHeader.h>
#include "../Audio/Parameters.h"
#include "../Audio/PatternStore.h"   // AD-14: the cells live here, not in the APVTS
#include "../DSP/PercSequencer.h"

// The PERC step field (Story 16.1): 8 lanes (4 until 16.4) x 768 steps, shown as four rows of one
// 48-step page, PAINTED rather than built from components.
//
// Why not the module grid every other body uses: a cell there is at least 62 px so a knob reaches
// its standard size, and 128 cells at that width would make the module six rack units tall. A step
// is a box, not a knob — at ~30 px the whole field fits one unit. So this is a Display element (the
// route the on-screen keyboard takes) that draws the switches and hit-tests clicks, writing the
// cells straight into the PatternStore (AD-14; they were APVTS parameters until 18.5). No child
// components: 128 ToggleButtons would cost more in layout and repaint than the four rows of
// rectangles they would draw (four rows then; eight lanes since 16.4, four of them on screen).
// Reading the cells back every frame (rather than caching) is what makes a preset load and a DAW
// state restore show up without a notification path of their own.
// What to call the instrument a lane fires (Story 16.1, decision B: the NOTE knob reads out a name
// instead of a number). Three sources, best first:
//   1. the ZONE's own name — the sample's filename stem, kept since 16.1 ("Kick", "SnareRim").
//      Real, per-kit, and right even for a kit mapped to its own keys;
//   2. the General MIDI drum map, for kits whose files are called s01.wav. Every GM-mapped kit —
//      SamsSonor among them — lands here correctly;
//   3. the plain note name, which is also what shows before a kit has finished loading.
// The stored parameter stays the NOTE NUMBER in all three cases. A name is a label, never a value:
// a kit arriving late, or a different kit, must not move a lane to another drum.
namespace PercNames
{
    inline juce::String gmDrum (int note)
    {
        switch (note)
        {
            case 35: return "Kick 2";      case 36: return "Kick";        case 37: return "Rimshot";
            case 38: return "Snare";       case 39: return "Clap";        case 40: return "Snare 2";
            case 41: return "Tom Lo 2";    case 42: return "HH Closed";   case 43: return "Tom Lo";
            case 44: return "HH Pedal";    case 45: return "Tom Mid 2";   case 46: return "HH Open";
            case 47: return "Tom Mid";     case 48: return "Tom Hi 2";    case 49: return "Crash";
            case 50: return "Tom Hi";      case 51: return "Ride";        case 52: return "China";
            case 53: return "Ride Bell";   case 54: return "Tambourine";  case 55: return "Splash";
            case 56: return "Cowbell";     case 57: return "Crash 2";     case 59: return "Ride 2";
            case 60: return "Bongo Hi";    case 61: return "Bongo Lo";    case 62: return "Conga Mute";
            case 63: return "Conga Hi";    case 64: return "Conga Lo";    case 69: return "Cabasa";
            case 70: return "Maracas";     case 75: return "Claves";
            default: return {};
        }
    }

    inline juce::String forNote (const SampleSet* kit, int note)
    {
        // GM first WITHIN the drum octaves (35..81). Inside that range the General MIDI meaning of
        // a key is what virtually every kit follows, and it is the shorter, canonical word: the
        // SamsSonor kick is a file called "KickSamples", which as a lane label says less than
        // "Kick" does. Outside the range the kit's own name is the only thing that can be right.
        if (const auto gm = gmDrum (note); gm.isNotEmpty())
            return gm;
        if (kit != nullptr)
            if (const auto* z = kit->zoneFor (note, 100); z != nullptr && z->name.isNotEmpty())
                return z->name;
        return juce::MidiMessage::getMidiNoteName (note, true, true, 4);   // JASS labels 60 as C4
    }
}

class PercGrid : public juce::Component, private juce::Timer
{
public:
    // Story 16.4: eight lanes, four rows on screen. The module keeps its size and row height
    // (maintainer 2026-11-28: "das Modul nur ungern höher machen"), so the grid shows one HALF —
    // lanes 1-4 or 5-8 — and two arrow buttons in the corner above the names switch it. The
    // hidden half keeps playing; it is a window, nothing more.
    static constexpr int kShownLanes = 4;

    // playhead: which step is sounding right now (-1 = not running), polled from the processor.
    // recordingSource (22.10): true while PERC records the pads live - the grid shows REC.
    // ringSource / armRing (16.6): the keyboard's writing ring - its STEP (-1 = none; its lane is
    // the selected lane, percLane), and the Shift + click that sets it on a cell.
    PercGrid (juce::AudioProcessorValueTreeState& s, PercPattern& cells, std::function<int()> playheadSource,
              std::function<void (int lane)> auditionLane, std::function<bool()> recordingSource = {},
              std::function<int()> ringSource = {}, std::function<void (int lane, int step)> armRing = {})
        : apvts (s), pattern (cells), playhead (std::move (playheadSource)), audition (std::move (auditionLane)),
          recording (std::move (recordingSource)), ringStep (std::move (ringSource)), arm (std::move (armRing))
    {
        startTimerHz (30);
    }
    ~PercGrid() override { stopTimer(); }

    // Width of the name column on the left. Unlabelled rows of boxes were the first thing the
    // maintainer stumbled over ("mir ist unklar, wie ich das programmiere"): a step grid says what
    // is switched on, but not what it plays. Each row carries the instrument its NOTE resolves to,
    // which also ties the knobs below to the rows above.
    // Tighter since 16.2 (maintainer: the rows can start further left — the old column kept
    // air between the names and the module edge that 48 steps can use better). 16.4 adds the
    // small meter strip (AMP bar, PAN dot) at the column's left edge.
    int labelWidth() const { return juce::jlimit (52, 100, getWidth() / 12) + kMeterW; }

    // Step pages (16.3): the grid draws ONE page of the pattern; the module's page buttons
    // (and FOLLOW) move this window. Steps, playhead, LEN and the COPY source stay ABSOLUTE —
    // a column copied on page A stamps onto page C without any bookkeeping.
    void setPageOffset (int firstStep)
    {
        const int clamped = juce::jlimit (0, PercSequencer::kMaxSteps - PercSequencer::kPageSteps, firstStep);
        if (clamped == pageOffset) return;
        pageOffset = clamped;
        repaint();
    }

    int pageOffsetShown() const noexcept { return pageOffset; }   // the first step of the shown page

    // The shown half: 0 = lanes 1-4, 4 = lanes 5-8. View state, never persisted.
    int laneOffset() const noexcept { return shownOffset; }
    void showHalfOf (int lane0)
    {
        const int off = juce::jlimit (0, PercSequencer::kLanes - kShownLanes, (lane0 / kShownLanes) * kShownLanes);
        if (off == shownOffset) return;
        shownOffset = off;
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        const auto gm = geometry();
        const auto& full = gm.full;
        const auto& r = gm.r;
        const float cw = gm.cw, ch = gm.ch;
        const int selected = selectedLane();   // 0-based

        // Lane names, from the same three sources the NOTE read-out uses, with the selected lane
        // marked and each row's AMP (bar) and PAN (dot) in the meter strip on the left.
        {
            const auto* kit = SampleBankStore::instance().getSet (      // 0 = no kit, n = index n-1
                (int) *apvts.getRawParameterValue (Parameters::ID::percKit) - 1);
            // Uppercase and as large as the row allows: at the rack's display-fit scale an 11 px
            // label was unreadable (maintainer 2026-08-11, "so klein, dass man sie nicht lesen
            // kann"). Capitals read better at small sizes than mixed case, and they match the
            // knob captions.
            g.setFont (juce::FontOptions (juce::jlimit (12.0f, 17.0f, ch * 0.42f), juce::Font::bold));
            for (int row = 0; row < kShownLanes; ++row)
            {
                const int l = shownOffset + row;
                const auto nameR = nameRect (gm, row);
                if (l == selected)
                {
                    // The lane the NOTE / AMP / PAN knobs edit: the module's colour behind its name.
                    g.setColour (juce::Colour (0xff6f86ad).withAlpha (0.45f));
                    g.fillRoundedRectangle (nameR.reduced (0.0f, 1.0f), 3.0f);
                }
                const int note = (int) *apvts.getRawParameterValue (Parameters::ID::percNote (l + 1));
                const float amp = *apvts.getRawParameterValue (Parameters::ID::percLevel (l + 1));
                const float pan = *apvts.getRawParameterValue (Parameters::ID::percPan (l + 1));
                const bool silent = amp <= 0.001f;
                g.setColour (juce::Colours::white.withAlpha (l == selected ? 1.0f : (silent ? 0.3f : 0.8f)));
                g.drawText (PercNames::forNote (kit, note).toUpperCase(),
                            nameR.withTrimmedLeft ((float) kMeterW).withTrimmedRight (6.0f),
                            juce::Justification::centredRight, true);

                // Meter strip: AMP as a vertical bar (bottom-up), PAN as a dot on a short track.
                const auto m = juce::Rectangle<float> (nameR.getX() + 2.0f, nameR.getY() + 2.0f,
                                                       (float) kMeterW - 4.0f, nameR.getHeight() - 4.0f);
                const float barH = m.getHeight() * juce::jlimit (0.0f, 1.0f, amp);
                g.setColour (juce::Colours::white.withAlpha (0.12f));
                g.fillRect (m.getX(), m.getY(), 3.0f, m.getHeight());
                g.setColour (juce::Colours::white.withAlpha (0.75f));
                g.fillRect (m.getX(), m.getBottom() - barH, 3.0f, barH);
                const float tx0 = m.getX() + 6.0f, tx1 = m.getRight();
                const float ty  = m.getCentreY();
                g.setColour (juce::Colours::white.withAlpha (0.2f));
                g.drawLine (tx0, ty, tx1, ty, 1.0f);
                g.drawLine ((tx0 + tx1) * 0.5f, ty - 2.0f, (tx0 + tx1) * 0.5f, ty + 2.0f, 1.0f);   // centre tick
                const float dx = tx0 + (tx1 - tx0) * (juce::jlimit (-1.0f, 1.0f, pan) + 1.0f) * 0.5f;
                g.setColour (juce::Colours::white.withAlpha (0.85f));
                g.fillEllipse (dx - 2.5f, ty - 2.5f, 5.0f, 5.0f);
            }
        }

        // The half switch, in the corner above the names: "1-4" / "5-8" and the two arrows. The
        // arrow that has nowhere to go is drawn dim.
        {
            const auto up = arrowRect (gm, true), down = arrowRect (gm, false);
            g.setFont (juce::FontOptions (10.0f, juce::Font::bold));
            g.setColour (juce::Colours::white.withAlpha (0.6f));
            g.drawText (juce::String (shownOffset + 1) + "-" + juce::String (shownOffset + kShownLanes),
                        juce::Rectangle<float> (full.getX() + 2.0f, r.getY(), up.getX() - full.getX() - 4.0f, ch),
                        juce::Justification::centredRight, false);
            auto arrow = [&g] (juce::Rectangle<float> b, bool pointsUp, bool live)
            {
                g.setColour (juce::Colours::white.withAlpha (live ? 0.16f : 0.05f));
                g.fillRoundedRectangle (b, 2.0f);
                const auto t = b.reduced (b.getWidth() * 0.28f, b.getHeight() * 0.3f);
                juce::Path p;
                if (pointsUp) p.addTriangle (t.getX(), t.getBottom(), t.getRight(), t.getBottom(), t.getCentreX(), t.getY());
                else          p.addTriangle (t.getX(), t.getY(), t.getRight(), t.getY(), t.getCentreX(), t.getBottom());
                g.setColour (juce::Colours::white.withAlpha (live ? 0.9f : 0.25f));
                g.fillPath (p);
            };
            arrow (up,   true,  shownOffset > 0);
            arrow (down, false, shownOffset + kShownLanes < PercSequencer::kLanes);
        }

        // Step numbers (ABSOLUTE — page C starts at 97), and the four-step grouping that makes
        // a bar readable at a glance.
        g.setFont (juce::FontOptions (10.0f));
        const int len = (int) *apvts.getRawParameterValue (Parameters::ID::percLength);
        for (int vi = 0; vi < PercSequencer::kPageSteps; ++vi)
        {
            const int s = pageOffset + vi;
            const bool inPattern = s < len;
            g.setColour (juce::Colours::white.withAlpha (inPattern ? 0.45f : 0.15f));
            if (s % 4 == 0)
                g.drawText (juce::String (s + 1),
                            juce::Rectangle<float> (r.getX() + vi * cw, (float) r.getY(), cw, ch),
                            juce::Justification::centredLeft);
        }

        const int head = playhead ? playhead() : -1;
        // 22.10: a step's strength is only drawn while VEL plays it - with VEL off it plays full.
        const bool velShown = *apvts.getRawParameterValue (Parameters::ID::percVel) > 0.5f;
        for (int row = 0; row < kShownLanes; ++row)
            for (int vi = 0; vi < PercSequencer::kPageSteps; ++vi)
            {
                const int l = shownOffset + row;
                const int s = pageOffset + vi;
                auto cell = juce::Rectangle<float> (r.getX() + vi * cw,
                                                    r.getY() + (row + 1) * ch,
                                                    cw, ch).reduced (1.5f);
                const int vel = pattern.velocity (l, s);
                const bool on  = vel != 0;
                // Steps beyond LEN are drawn but dimmed: the pattern is still there, it just does
                // not play — the same honesty the greyed-out knobs elsewhere in the rack carry.
                const bool live = s < len;
                const bool beat = (s % 4) == 0;
                // 22.10: with VEL on a hit's brightness follows its velocity (a full-strength hit
                // as ever; a soft recorded one fainter, never so faint it reads as a rest).
                const float strength = velShown ? 0.35f + 0.65f * (float) vel / 127.0f : 1.0f;

                g.setColour (on ? juce::Colour (0xff6f86ad).withAlpha (live ? strength : 0.35f * strength)
                                : juce::Colours::white.withAlpha (live ? (beat ? 0.14f : 0.07f) : 0.04f));
                g.fillRoundedRectangle (cell, 2.0f);
                if (s == head && live)
                {
                    g.setColour (juce::Colours::white.withAlpha (0.55f));   // playhead
                    g.drawRoundedRectangle (cell, 2.0f, 1.0f);
                }
            }

        // COPY mode: frame the picked source column across the shown lanes (the copy itself takes
        // all eight), so what the next click will stamp is never a matter of memory. (Absolute —
        // shown only when its page is.)
        if (copyMode && copySource >= pageOffset && copySource < pageOffset + PercSequencer::kPageSteps)
        {
            g.setColour (juce::Colours::white.withAlpha (0.85f));
            g.drawRoundedRectangle (juce::Rectangle<float> (r.getX() + (copySource - pageOffset) * cw,
                                                            r.getY() + ch,
                                                            cw, ch * kShownLanes).reduced (0.5f),
                                    3.0f, 1.5f);
        }

        // 22.10: live recording - a frame round the steps and "REC" in the number strip's right
        // end, so the state reads at a glance (not by colour alone).
        if (recording && recording())
        {
            const auto recCol = juce::Colour (0xffff7a45);
            g.setColour (recCol);
            g.drawRoundedRectangle (juce::Rectangle<float> (r.getX(), r.getY() + ch, r.getWidth(), ch * kShownLanes).reduced (0.5f),
                                    3.0f, 2.0f);
            g.setFont (juce::FontOptions (11.0f, juce::Font::bold));
            const auto tag = juce::Rectangle<float> (r.getRight() - 3.0f * cw, r.getY(), 3.0f * cw, ch);
            g.setColour (juce::Colour (0xe0181b20));   // over the step numbers
            g.fillRoundedRectangle (tag, 2.0f);
            g.setColour (recCol);
            g.fillEllipse (tag.getX() + 2.0f, tag.getCentreY() - 3.5f, 7.0f, 7.0f);
            g.drawText ("REC", tag.withTrimmedLeft (12.0f), juce::Justification::centredLeft, false);
        }

        // 16.6: the writing ring - the ONE cell the keys edit, in the STEP SEQ ring's look (the
        // module colour brightened, 2 px). Drawn last, over the playhead (white, 1 px), the COPY
        // column (1.5 px) and the REC frame (orange, round the whole field): told apart by weight
        // and size, not by colour alone. Shown only while its lane's half and its step's page are.
        if (const int rs = ringStep ? ringStep() : -1;
            rs >= pageOffset && rs < pageOffset + PercSequencer::kPageSteps
            && selected >= shownOffset && selected < shownOffset + kShownLanes)
        {
            const auto cell = juce::Rectangle<float> (r.getX() + (rs - pageOffset) * cw,
                                                      r.getY() + (selected - shownOffset + 1) * ch, cw, ch);
            g.setColour (juce::Colour (0xff6f86ad).brighter (0.7f));
            g.drawRoundedRectangle (cell.reduced (0.5f), 3.0f, 2.0f);
        }
    }

    // Column-copy mode, driven by the COPY latch in the module header (maintainer 2026-08-30):
    // the first click picks the SOURCE step — the whole column, all eight lanes, the hidden half
    // too — and every further click stamps it onto the clicked step. Any number of targets, until
    // the latch goes off. Entering and leaving both clear the source, so a fresh COPY never
    // carries a stale column, and the ordinary paint gesture is untouched when the latch is off.
    void setCopyMode (bool shouldCopy)
    {
        copyMode = shouldCopy;
        copySource = -1;
        repaint();
    }

    // Left sets a step AND sounds it, right clears one (maintainer 2026-08-11). Two buttons, two
    // meanings — a toggle made every correction a guess about what the click would do, and placing
    // a step without hearing the instrument is the blind writing this module set out to end.
    // Dragging keeps going in the same sense, so a run of sixteen hats is one gesture.
    // 16.4: a click on a lane's NAME selects the lane (the knobs below edit it) and sounds it
    // once; a click on an arrow switches the shown half. Neither starts a paint gesture.
    void mouseDown (const juce::MouseEvent& e) override
    {
        pressOnSteps = false;
        const auto gm = geometry();
        if (arrowRect (gm, true).contains (e.position))  { showHalfOf (shownOffset - kShownLanes); return; }
        if (arrowRect (gm, false).contains (e.position)) { showHalfOf (shownOffset + kShownLanes); return; }
        for (int row = 0; row < kShownLanes; ++row)
            if (nameRect (gm, row).contains (e.position))
            {
                const int l = shownOffset + row;
                selectLane (l);
                if (audition) audition (l);
                return;
            }
        pressOnSteps = true;
        if (copyMode) { copyAt (e); return; }   // 16.6: Shift + click / double-click stamp as plain clicks
        // 16.6: Shift + click (either button) sets the keyboard's writing ring on the cell - the
        // hit stays as it is, nothing sounds, no paint gesture follows. Beyond LEN it is ignored.
        if (e.mods.isShiftDown())
        {
            pressOnSteps = false;
            armAt (e.position);
            return;
        }
        // 16.6 (maintainer test 2026-12-14): a double-click sets the ring too. Its first click has
        // already set (or, right, cleared) the hit and sounded it; the cell gets back the strength it
        // had before that click, so arming leaves the beat as it was. Beyond LEN the double-click is
        // two plain clicks.
        if (e.getNumberOfClicks() >= 2 && cellAt (e.position) == dblCell && dblCell >= 0)
        {
            pressOnSteps = false;
            const int s = stepAt (e.position);
            const int len = (int) *apvts.getRawParameterValue (Parameters::ID::percLength);
            if (s < len && arm)
            {
                pattern.setVelocity (dblCell / PercSequencer::kMaxSteps, s, dblPrevVelocity);
                armAt (e.position);
                dblCell = -1;
                return;
            }
        }
        dblCell = cellAt (e.position);
        if (dblCell >= 0)
            dblPrevVelocity = pattern.velocity (dblCell / PercSequencer::kMaxSteps, dblCell % PercSequencer::kMaxSteps);
        lastCell = -1; setAt (e);
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (copyMode || ! pressOnSteps) return;   // stamping is per CLICK — a drag must not smear columns
        setAt (e);
    }

    // The selected lane (percLane, 0-based) - also the writing ring's lane (16.6).
    int selectedLane() const
    {
        return juce::jlimit (0, PercSequencer::kLanes - 1,
                             juce::roundToInt (apvts.getRawParameterValue (Parameters::ID::percLane)->load()) - 1);
    }
    // Select a lane as a click on its name does, without the sound (the ring's ↑ / ↓ use it too).
    // A real parameter write: the preset reads modified and a host records it.
    void selectLane (int lane0)
    {
        if (auto* p = apvts.getParameter (Parameters::ID::percLane))
        {
            p->beginChangeGesture();
            p->setValueNotifyingHost (p->convertTo0to1 ((float) (lane0 + 1)));
            p->endChangeGesture();
        }
    }

private:
    static constexpr int kMeterW = 20;   // AMP bar + PAN dot strip at the left of the name column
    static constexpr int kHalfLabelW = 24;   // the "1-4" / "5-8" label beside the arrows keeps this

    struct Geometry { juce::Rectangle<float> full, r; float cw = 1.0f, ch = 1.0f; };
    Geometry geometry() const
    {
        Geometry gm;
        gm.full = getLocalBounds().reduced (2).toFloat();
        gm.r    = gm.full.withTrimmedLeft ((float) labelWidth());
        gm.cw   = gm.r.getWidth()  / (float) PercSequencer::kPageSteps;
        gm.ch   = gm.r.getHeight() / (float) (kShownLanes + 1);   // +1 = the number strip
        return gm;
    }
    // The name cell of shown row `row` (meter strip included).
    juce::Rectangle<float> nameRect (const Geometry& gm, int row) const
    {
        return { gm.full.getX(), gm.r.getY() + (row + 1) * gm.ch, (float) labelWidth() - 2.0f, gm.ch };
    }
    // The two half-switch arrows, right-aligned in the name column's number-strip row.
    juce::Rectangle<float> arrowRect (const Geometry& gm, bool up) const
    {
        // Sized from the row, but capped so the "1-4" label left of them keeps kHalfLabelW.
        const float room = ((float) labelWidth() - 6.0f - 4.0f - (float) kHalfLabelW - 2.0f) * 0.5f;
        const float w = juce::jmax (8.0f, juce::jmin (gm.ch + 4.0f, room));
        const float h = juce::jmin (juce::jmax (8.0f, gm.ch - 2.0f), w);
        const float right = gm.full.getX() + (float) labelWidth() - 6.0f;
        const float x = up ? right - 2.0f * w - 2.0f : right - w;
        return { x, gm.r.getY() + (gm.ch - h) * 0.5f, w, h };   // centred in the number strip
    }


public:
    // JASS_Render --selftest only (9.6): the middle of a cell - shown row 0..3, step column on the
    // shown page - in this component's coordinates, for a click.
    juce::Point<float> cellCentreForTest (int shownRow, int stepOnPage) const
    {
        const auto gm = geometry();
        return { gm.r.getX() + ((float) stepOnPage + 0.5f) * gm.cw, gm.r.getY() + ((float) shownRow + 1.5f) * gm.ch };
    }
private:
    // Which step column the pointer is in — ABSOLUTE (page offset applied) — or -1 (also -1 in
    // the number strip / name column).
    int stepAt (juce::Point<float> p) const
    {
        const auto gm = geometry();
        const int vi = (int) ((p.x - gm.r.getX()) / gm.cw);
        const int row = (int) ((p.y - gm.r.getY()) / gm.ch) - 1;   // row 0 is the number strip
        const int s  = pageOffset + vi;
        return (p.x >= gm.r.getX() && vi >= 0 && vi < PercSequencer::kPageSteps && s < PercSequencer::kMaxSteps
                && row >= 0 && row < kShownLanes) ? s : -1;
    }

    // The cell under the pointer as lane*kMaxSteps+step (lane of the shown half), or -1.
    int cellAt (juce::Point<float> p) const
    {
        const int s = stepAt (p);
        if (s < 0)
            return -1;
        const auto gm = geometry();
        const int row = (int) ((p.y - gm.r.getY()) / gm.ch) - 1;
        return (shownOffset + row) * PercSequencer::kMaxSteps + s;
    }

    // 16.6: set the keyboard's writing ring on the cell under the pointer (Shift + click or a
    // double-click); a step at or beyond LEN is ignored.
    void armAt (juce::Point<float> p)
    {
        const int cell = cellAt (p);
        const int len = (int) *apvts.getRawParameterValue (Parameters::ID::percLength);
        if (cell < 0 || cell % PercSequencer::kMaxSteps >= len || ! arm)
            return;
        arm (cell / PercSequencer::kMaxSteps, cell % PercSequencer::kMaxSteps);
        repaint();
    }

    void copyAt (const juce::MouseEvent& e)
    {
        const int s = stepAt (e.position);
        if (s < 0)
            return;
        if (copySource < 0 || e.mods.isRightButtonDown())   // right click re-picks the source
        {
            copySource = s;
            repaint();
            return;
        }
        if (s == copySource)
            return;
        for (int l = 0; l < PercSequencer::kLanes; ++l)   // all eight, the hidden half too
            pattern.setVelocity (l, s, pattern.velocity (l, copySource));   // 22.10: with its strength
        repaint();
    }

    void setAt (const juce::MouseEvent& e)
    {
        const bool value = ! e.mods.isRightButtonDown();
        const auto p = e.position;
        const auto gm = geometry();
        const int vi  = (int) ((p.x - gm.r.getX()) / gm.cw);
        const int row = (int) ((p.y - gm.r.getY()) / gm.ch) - 1;   // row 0 is the number strip
        const int s   = pageOffset + vi;                          // absolute (16.3)
        if (p.x < gm.r.getX() || vi < 0 || vi >= PercSequencer::kPageSteps || s >= PercSequencer::kMaxSteps
            || row < 0 || row >= kShownLanes)
            return;
        const int l = shownOffset + row;                          // 16.4: the shown half
        // One preview per CELL, not per mouse event — otherwise holding the button still would
        // machine-gun the sample, and a drag would fire it per pixel.
        const int cell = l * PercSequencer::kMaxSteps + s;
        const bool newCell = (cell != lastCell);
        lastCell = cell;

        // Left click on a step that is ALREADY set still sounds it (maintainer 2026-08-11): asking
        // "what is on this one?" is as common as placing it, and the answer costs nothing.
        if (value && newCell && audition)
            audition (l);
        if (pattern.get (l, s) == value)
            return;   // nothing to write — the preview above has already happened
        pattern.set (l, s, value);
        repaint();
    }

    void timerCallback() override
    {
        // 16.4: the shown half follows the selected lane — LANE turned to 7 (knob, controller,
        // later a pad) brings rows 5-8 up. Only on a CHANGE of the lane, so the arrows can show
        // the other half without being pulled back on the next tick.
        if (const int lane = selectedLane(); lane != lastSeenLane)
        {
            lastSeenLane = lane;
            showHalfOf (lane);
        }
        repaint();
    }

    juce::AudioProcessorValueTreeState& apvts;   // KIT, NOTE, AMP, PAN, LEN, LANE — still parameters
    PercPattern& pattern;                        // the cells (AD-14)
    std::function<int()> playhead;
    std::function<void (int lane)> audition;
    std::function<bool()> recording;   // 22.10: live recording on (REC shown); may be empty
    std::function<int()> ringStep;     // 16.6: the writing ring's step, -1 = none; may be empty
    std::function<void (int lane, int step)> arm;   // 16.6: Shift + click or a double-click sets the ring; may be empty
    int lastCell = -1;   // lane*kMaxSteps+step the pointer last previewed (one sound per cell)
    int dblCell = -1;          // 16.6: the cell a plain click last pressed - a double-click arms the ring there
    int dblPrevVelocity = 0;   // 16.6: that cell's strength before the click, restored by the double-click
    bool copyMode = false;   // COPY latch state (header button)
    int copySource = -1;     // picked source column (ABSOLUTE step), -1 = next click picks it
    int pageOffset = 0;      // 16.3: first step of the shown page (0/48/96/144)
    int shownOffset = 0;     // 16.4: first lane shown (0 or 4)
    int lastSeenLane = -1;   // 16.4: the selected lane at the last tick (-1 = not polled yet)
    bool pressOnSteps = false;   // the current press started on a step (a drag may paint)
};
