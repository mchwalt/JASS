#pragma once
#include <JuceHeader.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include "Parameters.h"
#include "PresetIO.h"             // setPresetLoading / applySeqLatchRoot / seqLatchRoot hooks
#include "../DSP/SyncDivision.h"  // export: one step lasts what the SEQ's SYNC says
#include "../DSP/StepSequencer.h" // kMaxSteps (48 since 16.2)

// STEP SEQ ⇄ Standard MIDI File (story 15.8). Import turns a .mid transcription (Los Niños,
// Der Mussolini, basic-pitch output) into the running figure; export writes the figure back
// out so it travels to a DAW. Both live behind the existing LOAD/SAVE dialogs — the file
// extension decides, no new rack UI.
//
// The SMF contract (15.6 market analysis, confirmed by this project's measurements):
//   · Position and velocity are ground truth. The grid is 1/16 (PPQ/4 ticks per step),
//     anchored on the FIRST note-on — transcriptions rarely start at tick 0.
//   · Velocity ⇒ accent by CLUSTERING, never read continuously: a spread ≥ 8 splits at the
//     midpoint and the upper class becomes the accents (Los Niños: v98 against v80/86).
//   · Duration ⇒ gate/TIE/SLIDE: within its step ⇒ percent of the step; holding through
//     following EMPTY steps ⇒ those steps are synthesized (same pitch) and chained with TIE;
//     overlapping the NEXT note-on ⇒ SLIDE — the 303 convention. Ending exactly ON the next
//     onset is a plain 100 % step (legato retrigger — DAF), NOT a tie.
//   · Cycle detection: a transcription loops its figure many times. The smallest period p
//     (2..48 steps, at least two full cycles seen) is the figure; velocities and durations
//     are FOLDED across the cycles (median), which also averages out transcription noise.
//   · Root = the figure's most frequent note (the pedal). It lands in the LATCH, so an
//     imported figure starts playing exactly like a loaded sequencer preset.
//
// PERC ⇄ drum MIDI (story 16.5) lives here too: importPerc / exportPerc at the end of the file,
// sharing the reader and the quantise gate with the figure import.
namespace SeqMidiIO
{
    using APVTS = juce::AudioProcessorValueTreeState;

    // noLaneNotes: PERC only (16.5) - the file has notes, but none on any lane's NOTE.
    enum class Error { none, unreadable, smpteTime, noNotes, notQuantized, noLaneNotes };

    struct ImportResult
    {
        Error  error   = Error::none;
        int    steps   = 0;      // figure length (LEN after import)
        int    root    = -1;     // latched root note
        double tempo   = 0.0;    // BPM from the file's first tempo event, 0 = none carried
    };

    namespace detail
    {
        struct Ev { double step; int note; int vel; double lenSteps; };

        inline void setRaw (APVTS& a, const juce::String& id, float raw)
        {
            if (auto* p = a.getParameter (id))
                p->setValueNotifyingHost (p->convertTo0to1 (raw));
        }

        // One figure position after folding: what gets written into the step row.
        struct Fold { int note = -1; juce::Array<int> vels; juce::Array<double> lens; };

        inline double median (juce::Array<double>& v)
        {
            v.sort();
            return v[v.size() / 2];
        }

        // Shared by STEP SEQ and PERC (16.5): open + parse, and refuse SMPTE time (none of our
        // sources write it; the grid math assumes ticks per quarter).
        inline Error readFile (const juce::File& file, juce::MidiFile& midi)
        {
            juce::FileInputStream in (file);
            if (! in.openedOk() || ! midi.readFrom (in))
                return Error::unreadable;
            if (midi.getTimeFormat() <= 0)
                return Error::smpteTime;
            return Error::none;
        }

        // The quantise gate (15.8 round 1): the mean distance of the onsets from their nearest
        // grid step, in steps. Uniformly random offsets average 0.25; a quantised loop sits at ~0.
        // Above kQuantGate the file is free-time material and is rejected, not mangled.
        constexpr double kQuantGate = 0.2;
        inline double gridDeviation (const juce::Array<double>& steps, double anchor)
        {
            if (steps.isEmpty()) return 0.0;
            double dev = 0.0;
            for (auto s : steps)
            {
                const double p = s - anchor;
                dev += std::abs (p - (double) std::llround (p));
            }
            return dev / steps.size();
        }
    }

    // ── Import ───────────────────────────────────────────────────────────────────────────
    // Story 21.8: `lane` = the layer whose STEP SEQ takes the figure (0 = A, 1 = B).
    inline ImportResult importFigure (APVTS& a, const juce::File& file, int lane = 0)
    {
        jassert (lane >= 0 && lane < PatternStore::kStepLanes);
        lane = juce::jlimit (0, PatternStore::kStepLanes - 1, lane);
        using namespace detail;
        ImportResult r;

        juce::MidiFile midi;
        if ((r.error = readFile (file, midi)) != Error::none)
            return r;
        const double stepTicks = midi.getTimeFormat() / 4.0;   // 1/16 grid

        // Merge every track: note pairs + the first tempo event. basic-pitch writes one track,
        // hand transcriptions sometimes split hands — the figure is monophonic either way.
        juce::Array<Ev> evs;
        for (int t = 0; t < midi.getNumTracks(); ++t)
        {
            juce::MidiMessageSequence seq (*midi.getTrack (t));
            seq.updateMatchedPairs();
            for (int i = 0; i < seq.getNumEvents(); ++i)
            {
                const auto& m = seq.getEventPointer (i)->message;
                if (m.isTempoMetaEvent() && r.tempo == 0.0)
                    r.tempo = 60.0 / m.getTempoSecondsPerQuarterNote();
                if (! m.isNoteOn())
                    continue;
                const double off = seq.getTimeOfMatchingKeyUp (i);
                const double len = off > m.getTimeStamp() ? (off - m.getTimeStamp()) / stepTicks
                                                          : 0.5;   // unmatched note-on: half a step
                evs.add ({ m.getTimeStamp() / stepTicks, m.getNoteNumber(),
                           (int) m.getVelocity(), len });
            }
        }
        if (evs.isEmpty())
        {
            r.error = Error::noNotes;
            return r;
        }

        std::sort (evs.begin(), evs.end(), [] (const Ev& x, const Ev& y) { return x.step < y.step; });
        const double anchor = evs.getReference (0).step;

        // Free-time material is rejected LOUDLY, not mangled: a raw whole-song transcription
        // (basic-pitch at its default 120 BPM) has onsets nowhere near any 1/16 grid, and
        // quantizing those is inventing a figure the file does not contain. Uniformly random
        // offsets average 0.25 steps from the grid; a quantized loop sits at ~0. (Found with
        // exactly such a file, 2026-08-30 — it imported as doubled-note hash before this.)
        {
            juce::Array<double> onsets;
            for (auto& e : evs)
                onsets.add (e.step);
            if (gridDeviation (onsets, anchor) > kQuantGate)
            {
                r.error = Error::notQuantized;
                return r;
            }
        }

        // Quantize onto the 1/16 grid, anchored on the first onset. One note per step: the
        // louder one wins (a transcription chord is an artefact; the sequencer is monophonic).
        std::map<int, Ev> grid;
        for (auto& e : evs)
        {
            const int s = (int) std::llround (e.step - anchor);
            if (s < 0) continue;
            auto it = grid.find (s);
            if (it == grid.end() || e.vel > it->second.vel)
                grid[s] = e;
        }
        const int span = grid.rbegin()->first + 1;

        // Cycle detection on positions + notes only (velocity and duration wobble per pass in a
        // real transcription — they are folded below instead of compared here).
        int period = juce::jmin (span, StepSequencer::kMaxSteps);
        bool looped = false;
        for (int p = 2; p <= StepSequencer::kMaxSteps && p < span; ++p)
        {
            if (span < 2 * p) break;   // need at least two full cycles to trust a period
            bool ok = true;
            for (int s = 0; s + p < span && ok; ++s)
            {
                const auto x = grid.find (s), y = grid.find (s + p);
                const bool hx = x != grid.end(), hy = y != grid.end();
                ok = (hx == hy) && (! hx || x->second.note == y->second.note);
            }
            if (ok) { period = p; looped = true; break; }
        }
        // A non-looping figure is as long as its music, not as its last ONSET: exporting DAF
        // Beat (16 eighths = 32 sixteenths) put the last onset on step 31, and a length of 31
        // shifted the whole figure one sixteenth against the drums on every wrap — "the first
        // pass is right, then it all smears" (maintainer, 2026-08-30). The last note's DURATION
        // belongs to the cycle. (A looped file needs none of this: its period comes from the
        // repetition, and a note held across the seam wraps into the next pass by design.)
        if (! looped)
        {
            double end = 1.0;
            for (auto& [s, e] : grid)
                if (s < StepSequencer::kMaxSteps)
                    end = juce::jmax (end, (double) s + juce::jmax (1.0, e.lenSteps));
            period = juce::jlimit (1, StepSequencer::kMaxSteps, (int) std::ceil (end - 0.1));
        }

        // Fold every cycle onto the figure: median duration, all velocities kept for clustering.
        // ONLY when a real period was found — folding a non-looping file mod 32 would pile the
        // whole piece onto 32 steps. Without a cycle the figure is the first 32 sixteenths,
        // exactly the fallback the contract names.
        std::map<int, Fold> fig;
        for (auto& [s, e] : grid)
        {
            if (! looped && s >= period) break;   // grid is an ordered map
            auto& f = fig[s % period];
            f.note = e.note;
            f.vels.add (e.vel);
            f.lens.add (e.lenSteps);
        }

        // Velocity ⇒ accent by clustering across the whole figure.
        int vmin = 127, vmax = 1;
        for (auto& [q, f] : fig)
            for (int v : f.vels) { vmin = juce::jmin (vmin, v); vmax = juce::jmax (vmax, v); }
        const bool twoClasses = (vmax - vmin) >= 8;
        const double vSplit = (vmax + vmin) / 2.0;

        // Root = most frequent note.
        std::map<int, int> hist;
        for (auto& [q, f] : fig) hist[f.note] += f.vels.size();
        int root = fig.begin()->second.note, best = 0;
        for (auto& [n, c] : hist) if (c > best) { best = c; root = n; }

        // Resolve durations into the per-step gate row. gate[q]: 5..100 = percent, 101 = TIE,
        // 102 = SLIDE. Synthesized held steps extend `on`/`pitch` beyond the played onsets.
        std::map<int, int> on, pitch, acc, gate;
        for (auto& [q, f] : fig)
        {
            on[q]    = 1;
            pitch[q] = juce::jlimit (-24, 24, f.note - root);
            int vmed; { juce::Array<double> tmp; for (int v : f.vels) tmp.add (v); vmed = (int) median (tmp); }
            acc[q]   = (twoClasses && vmed > vSplit) ? 1 : 0;
            juce::Array<double> tmp (f.lens); const double len = median (tmp);

            // Next onset within the cycle (wrapping): the reference for legato/overlap. A
            // single-note figure finds itself one period later, which is exactly right.
            int nq = 0;
            for (int d = 1; d <= period; ++d)
                if (fig.count ((q + d) % period)) { nq = d; break; }
            const double eps = 0.1;   // a tenth of a step: transcription jitter, not intent

            // How many steps the note occupies, and what the LAST of them does at its end.
            int covered, lastGate;
            if (len > nq + eps)                     { covered = nq; lastGate = 102; }   // SLIDE into the next onset
            else if (std::abs (len - nq) <= eps)    { covered = nq; lastGate = 100; }   // legato retrigger (DAF), NOT a tie
            else
            {
                covered  = juce::jlimit (1, nq, (int) std::ceil (len - eps));
                lastGate = juce::jlimit (5, 100, (int) std::llround ((len - (covered - 1)) * 100.0));
            }
            covered = juce::jmin (covered, period);   // never wrap past one full cycle
            for (int i = 0; i < covered; ++i)
            {
                const int st = (q + i) % period;
                if (i > 0)   // a synthesized held step: same pitch, plain, only there to be TIEd into
                {
                    on[st] = 1;
                    if (! pitch.count (st)) pitch[st] = pitch[q];
                    if (! acc.count (st))   acc[st] = 0;
                }
                gate[st] = (i < covered - 1) ? 101 : lastGate;   // 101 = TIE chains the holds
            }
        }

        // Write the figure — inside the preset-loading bracket (PR #60): couplings silent,
        // voices killed on both edges, so half-applied steps never sound.
        if (PresetIO::hooks(a).setPresetLoading) PresetIO::hooks(a).setPresetLoading (true);
        // The figure lives in the PatternStore (AD-14), reached through PresetIO's hook. Full
        // reset first: import replaces the WHOLE figure.
        if (auto* fig = PresetIO::hooks(a).patterns != nullptr ? &PresetIO::hooks(a).patterns->steps[(size_t) lane] : nullptr)
            for (int q = 0; q < StepPattern::kMaxSteps; ++q)
            {
                fig->setOn     (q, on.count (q) > 0);
                fig->setPitch  (q, on.count (q) ? pitch[q] : 0);
                fig->setAccent (q, acc.count (q) && acc[q]);
                fig->setGate   (q, gate.count (q) ? gate[q] : StepPattern::kGateDefault);
            }
        const juce::String pre = PresetIO::prefixOfLane (lane);
        setRaw (a, pre + Parameters::ID::seqLength, (float) period);
        setRaw (a, pre + Parameters::ID::seqSync, 5.0f);    // "1/16" — the contract's grid
        setRaw (a, pre + Parameters::ID::seqGate, 1.0f);    // measured percents assume an unscaled gate
        setRaw (a, pre + Parameters::ID::seqOn, 1.0f);      // the ARP exclusion coupling handles the rest
        if (r.tempo > 0.0)
            setRaw (a, Parameters::ID::syncTempo, (float) juce::jlimit (40.0, 250.0, r.tempo));
        if (PresetIO::hooks(a).setPresetLoading) PresetIO::hooks(a).setPresetLoading (false);
        if (PresetIO::hooks(a).applySeqLatchRoot) PresetIO::hooks(a).applySeqLatchRoot (lane, root);   // …and it plays

        r.steps = period;
        r.root  = root;
        return r;
    }

    // ── Export ───────────────────────────────────────────────────────────────────────────
    // One cycle, 480 PPQ (120 ticks per 1/16 step). Velocities are exactly what the engine
    // emits (127 accented / 100 plain). TIE chains merge into one note; a pitch takeover (TIE
    // or SLIDE with a new pitch) exports as the 303's OVERLAP — documented asymmetry: a
    // pitch-changing TIE reimports as SLIDE, because MIDI cannot carry the difference.
    inline bool exportFigure (APVTS& a, const juce::File& file, int lane = 0)
    {
        jassert (lane >= 0 && lane < PatternStore::kStepLanes);
        lane = juce::jlimit (0, PatternStore::kStepLanes - 1, lane);
        constexpr int ppq = 480, overlap = 30;
        auto raw = [&a] (const juce::String& id) { return a.getRawParameterValue (id)->load(); };

        // One step lasts what the SEQ's SYNC says it lasts — NOT a hard-coded 1/16. The first
        // cut exported DAF Beat (SYNC 1/8) at 120 ticks/step: musically notated double-time,
        // and the re-import (whose grid IS fixed at 1/16) ran the figure at twice the drums'
        // speed ("die Töne werden gedoppelt", maintainer 2026-08-30). Free falls back to 1/16.
        // A binary-division figure round-trips exactly (an 1/8 step reimports as a TIE'd pair
        // of 16ths — same music); triplet/dotted grids export truthfully but won't survive the
        // reimport's 1/16 quantize gate — MIDI time is absolute, the 303 grid is not.
        const juce::String pre = PresetIO::prefixOfLane (lane);
        const int    syncIdx   = (int) raw (pre + Parameters::ID::seqSync);
        const double beats     = SyncDivision::isSynced (syncIdx) ? SyncDivision::beatsPerCycle (syncIdx) : 0.25;
        const int    stepTicks = (int) std::llround (ppq * beats);

        const int len  = juce::jlimit (1, StepSequencer::kMaxSteps, (int) raw (pre + Parameters::ID::seqLength));
        const int root = PresetIO::hooks(a).seqLatchRoot && PresetIO::hooks(a).seqLatchRoot (lane) >= 0
                             ? PresetIO::hooks(a).seqLatchRoot (lane) : 48;   // C3 — the same fallback the preset writer uses

        juce::MidiMessageSequence seq;
        {
            const double bpm = raw (Parameters::ID::syncTempo);
            seq.addEvent (juce::MidiMessage::tempoMetaEvent ((int) std::llround (60.0e6 / bpm)), 0.0);
        }

        // The figure lives in the PatternStore (AD-14); without the hook there is nothing to export.
        const StepPattern* fig = PresetIO::hooks(a).patterns != nullptr ? &PresetIO::hooks(a).patterns->steps[(size_t) lane] : nullptr;
        if (fig == nullptr)
            return false;
        auto stepOn    = [fig] (int s) { return fig->on (s); };
        auto stepNote  = [fig, root] (int s) { return juce::jlimit (0, 127, root + fig->pitch (s)); };
        auto stepAcc   = [fig] (int s) { return fig->accent (s); };
        auto stepGate  = [fig] (int s) { return fig->gate (s); };

        bool wroteNote = false;
        int s = 0;
        while (s < len)
        {
            if (! stepOn (s)) { ++s; continue; }
            // A chain: this step plus every following step it TIEs/SLIDEs into. A pitch change
            // inside the chain closes the running note with an overlap and opens the next one.
            int noteStart = s * stepTicks;
            int note = stepNote (s);
            int vel  = stepAcc (s) ? 127 : 100;
            while (true)
            {
                const int g = stepGate (s);
                const bool chains = (g >= 101) && (s + 1 < len) && stepOn (s + 1);
                if (! chains)
                {
                    const int pct = (g >= 101) ? 100 : juce::jlimit (5, 100, g);   // chain end at LEN: full step
                    const int end = s * stepTicks + stepTicks * pct / 100;
                    seq.addEvent (juce::MidiMessage::noteOn  (1, note, (juce::uint8) vel), noteStart);
                    seq.addEvent (juce::MidiMessage::noteOff (1, note), end);
                    wroteNote = true;
                    ++s;
                    break;
                }
                if (stepNote (s + 1) != note)
                {
                    // Takeover: close with the 303 overlap, the new pitch starts ON the boundary.
                    const int boundary = (s + 1) * stepTicks;
                    seq.addEvent (juce::MidiMessage::noteOn  (1, note, (juce::uint8) vel), noteStart);
                    seq.addEvent (juce::MidiMessage::noteOff (1, note), boundary + overlap);
                    wroteNote = true;
                    noteStart = boundary;
                    note = stepNote (s + 1);
                    vel  = stepAcc (s + 1) ? 127 : 100;
                }
                ++s;   // same pitch: the TIE simply extends the running note
            }
        }
        if (! wroteNote)
            return false;   // an all-rest figure exports nothing a reader could use

        seq.updateMatchedPairs();
        juce::MidiFile midi;
        midi.setTicksPerQuarterNote (ppq);
        midi.addTrack (seq);
        file.deleteFile();
        juce::FileOutputStream out (file);
        return out.openedOk() && midi.writeTo (out);
    }

    // ══ PERC ⇄ drum MIDI (story 16.5) ═══════════════════════════════════════════════════════
    // The file is a plain drum MIDI file, no JASS format: lane ↔ note through each lane's NOTE
    // (percNote 1..8), both ways. Only the GRID travels - cells with their velocities, LEN and
    // SYNC; the kit, the lane NOTE / AMP / PAN, VOL and the rest of the patch stay.
    //
    // Reading (decisions of 2026-12-14):
    //   · Notes on channel 10 only, if the file has any there - a song file would otherwise put the
    //     bass's note 36 on the kick lane. Without channel 10, every channel counts (as 15.8).
    //   · A note no lane plays is skipped and NAMED; lanes are never re-pointed. Two lanes on the
    //     same note: the first one takes the hits. A file whose notes are all skipped is an error.
    //   · The grid is measured, not assumed: the mean onset distance to 1/16 and to 1/8T, both in
    //     their own steps; the smaller wins, a tie goes to 1/16, and the winner must pass the 15.8
    //     gate. Testing 1/16 first would let a swung hat through at 0.167 and straighten the
    //     shuffle; straight 16ths miss 1/8T by 0.25, swung eighths hit it exactly.
    //   · Step 0 = the file's own tick 0 (the downbeat), not the first note - drums must not arrive
    //     rotated. Whole empty bars before the first hit are dropped. A bar = the first time
    //     signature (4/4 without one).
    //   · LEN = the last onset + 1 step or the end-of-track, whichever is later, rounded up to whole
    //     bars (an end-of-track less than half a step past a bar line opens no new bar). Over 768
    //     steps the first whole bars that fit come in, and the result says so.
    //   · Two hits of one lane on one step: the louder wins.
    struct PercImport
    {
        static constexpr int kLanes = PercPattern::kLanes, kMaxSteps = PercPattern::kMaxSteps;
        Error error    = Error::none;
        int   sync     = SyncDivision::kSixteenth;   // the grid found: kSixteenth (1/16) or kEighthTriplet (1/8T)
        int   steps    = 0;    // LEN
        int   barSteps = 16;   // one bar in steps at that grid
        int   barsInFile = 0, barsLoaded = 0;   // barsInFile > barsLoaded: the file was cut at 768
        juce::Array<int> skippedNotes;          // notes no lane plays, ascending, each once
        std::array<std::array<uint8_t, kMaxSteps>, kLanes> vel {};   // the grid: 0 = rest, 1..127 = hit

        bool cut() const noexcept { return barsInFile > barsLoaded; }
    };

    // Decision 11: the text event a JASS PERC file names its SYNC with, e.g. "JASS PERC SYNC 1/8".
    constexpr const char* kPercSyncMarker = "JASS PERC SYNC ";

    // "39 Hand Clap" - the GM drum name where there is one (35..81), the bare number otherwise.
    inline juce::String drumNoteName (int note)
    {
        const juce::String gm (juce::MidiMessage::getRhythmInstrumentName (note));
        return gm.isNotEmpty() ? juce::String (note) + " " + gm : juce::String (note);
    }

    inline std::array<int, PercImport::kLanes> percLaneNotes (APVTS& a)
    {
        std::array<int, PercImport::kLanes> notes {};
        for (int l = 0; l < PercImport::kLanes; ++l)
            notes[(size_t) l] = juce::roundToInt (a.getRawParameterValue (Parameters::ID::percNote (l + 1))->load());
        return notes;
    }

    // The file into a grid - reads, decides, writes nothing.
    inline PercImport readPerc (const juce::File& file, const std::array<int, PercImport::kLanes>& laneNotes)
    {
        using namespace detail;
        PercImport r;
        juce::MidiFile midi;
        if ((r.error = readFile (file, midi)) != Error::none)
            return r;
        const double ppq = midi.getTimeFormat();

        struct Hit { double tick; int channel, note, vel, lane, track; };
        juce::Array<Hit> hits;
        juce::Array<double> trackEot;   // per track; only tracks that bring a lane hit count (below)
        double tsTime = -1.0;
        int tsNum = 4, tsDen = 4;
        int marked = -1;   // Decision 11: the SYNC a JASS file was saved at ("JASS PERC SYNC 1/8"), -1 = none
        for (int t = 0; t < midi.getNumTracks(); ++t)
        {
            trackEot.add (0.0);
            const auto& seq = *midi.getTrack (t);
            for (int i = 0; i < seq.getNumEvents(); ++i)
            {
                const auto& m = seq.getEventPointer (i)->message;
                const double at = m.getTimeStamp();
                if (m.isTimeSignatureMetaEvent() && (tsTime < 0.0 || at < tsTime))
                {
                    int n = 4, d = 4;
                    m.getTimeSignatureInfo (n, d);
                    if (n > 0 && d > 0) { tsNum = n; tsDen = d; tsTime = at; }
                }
                if (m.isTextMetaEvent() && marked < 0)
                    if (const auto text = m.getTextFromTextMetaEvent(); text.startsWith (kPercSyncMarker))
                        if (const int idx = SyncDivision::kNames.indexOf (text.substring ((int) std::strlen (kPercSyncMarker)).trim());
                            SyncDivision::isSynced (idx))
                            marked = idx;
                if (m.isEndOfTrackMetaEvent())
                    trackEot.set (t, juce::jmax (trackEot[t], at));
                if (m.isNoteOn())   // velocity 0 is a note-off: isNoteOn() skips it
                    hits.add ({ at, m.getChannel(), m.getNoteNumber(), (int) m.getVelocity(), -1, t });
            }
        }
        // Channel 10 decides, if the file has it.
        if (std::any_of (hits.begin(), hits.end(), [] (const Hit& h) { return h.channel == 10; }))
            hits.removeIf ([] (const Hit& h) { return h.channel != 10; });
        if (hits.isEmpty())
        {
            r.error = Error::noNotes;
            return r;
        }

        // Lane by note: the FIRST lane on that note takes it; a note no lane plays is skipped.
        juce::Array<Hit> mapped;
        for (auto h : hits)
        {
            for (int l = 0; l < PercImport::kLanes && h.lane < 0; ++l)
                if (laneNotes[(size_t) l] == h.note)
                    h.lane = l;
            if (h.lane >= 0)            mapped.add (h);
            else                        r.skippedNotes.addIfNotAlreadyThere (h.note);
        }
        r.skippedNotes.sort();
        if (mapped.isEmpty())
        {
            r.error = Error::noLaneNotes;
            return r;
        }

        // Which grid: both measured on the file's own tick grid, the smaller distance wins.
        auto deviation = [&mapped, ppq] (int syncIdx)
        {
            const double stepTicks = ppq * SyncDivision::beatsPerCycle (syncIdx);
            juce::Array<double> pos;
            for (const auto& h : mapped)
                pos.add (h.tick / stepTicks);
            return gridDeviation (pos, 0.0);
        };
        // Decision 11: a file JASS saved names its SYNC; if the hits sit on that grid, it is taken
        // (the DAF beat at 1/8 came back at 1/16 with LEN doubled before). Otherwise - a DAW's file,
        // or the marker off its grid - the detection below, unchanged.
        const bool useMarked = marked > 0 && deviation (marked) <= kQuantGate;
        if (useMarked)
            r.sync = marked;
        else
        {
            const double d16 = deviation (SyncDivision::kSixteenth), d8t = deviation (SyncDivision::kEighthTriplet);
            const bool triplet = d8t < d16 - 1.0e-9;   // a tie (quarters only) goes to 1/16
            if ((triplet ? d8t : d16) > kQuantGate)
            {
                r.error = Error::notQuantized;
                return r;
            }
            r.sync = triplet ? SyncDivision::kEighthTriplet : SyncDivision::kSixteenth;
        }
        const double beats     = SyncDivision::beatsPerCycle (r.sync);
        const double stepTicks = ppq * beats;
        const double barInSteps = tsNum * 4.0 / tsDen / beats;
        r.barSteps = (useMarked && std::abs (barInSteps - std::round (barInSteps)) > 1.0e-6)
                         ? 1   // the marker's steps do not fill a bar (1/4. in 4/4): LEN in whole steps
                         : juce::jlimit (1, PercImport::kMaxSteps, (int) std::llround (barInSteps));

        // Step 0 = tick 0; whole empty bars before the first hit are dropped.
        int first = std::numeric_limits<int>::max(), last = 0;
        for (const auto& h : mapped)
        {
            const int s = (int) std::llround (h.tick / stepTicks);
            first = juce::jmin (first, s);
            last  = juce::jmax (last, s);
        }
        const int shift = (first / r.barSteps) * r.barSteps;
        // End-of-track only from the tracks that brought a lane hit: in a song file the bass or the
        // pads run for the whole song, the drum track may be eight bars.
        double eot = 0.0;
        for (const auto& h : mapped)
            eot = juce::jmax (eot, trackEot[h.track]);
        const double end = juce::jmax ((double) (last - shift + 1), eot / stepTicks - shift);
        r.barsInFile = juce::jmax (1, (int) std::ceil ((end - 0.5) / r.barSteps));
        r.barsLoaded = juce::jmin (r.barsInFile, juce::jmax (1, PercImport::kMaxSteps / r.barSteps));
        r.steps      = r.barsLoaded * r.barSteps;
        // Decision 11: with the marker, a whole-step end-of-track is LEN exactly (JASS wrote it at
        // LEN) - no bar rounding, so 1/4T at LEN 16 stays 16. Past 768 the bar cut above holds.
        if (useMarked)
        {
            const double eotSteps = std::round (eot / stepTicks);
            const int exact = (int) eotSteps - shift;
            if (std::abs (eot - eotSteps * stepTicks) <= 1.0 && exact >= last - shift + 1 && exact <= PercImport::kMaxSteps)
            {
                r.steps = exact;
                r.barsInFile = r.barsLoaded = 1;   // nothing cut
            }
        }

        for (const auto& h : mapped)
        {
            const int s = (int) std::llround (h.tick / stepTicks) - shift;
            if (s < 0 || s >= r.steps) continue;   // past the cut
            auto& cell = r.vel[(size_t) h.lane][(size_t) s];
            cell = (uint8_t) juce::jmax ((int) cell, juce::jlimit (1, 127, h.vel));   // the louder wins
        }
        return r;
    }

    // The grid into PERC: cells + velocities, LEN, SYNC, and PERC switched on. No preset-loading
    // bracket - it would kill every voice, and the point is swapping the beat under a playing
    // sound; a running PERC goes on at its position (wrapped into the new LEN). Ending a live
    // recording and releasing STOP are the caller's (processor state, not parameters).
    inline void applyPerc (APVTS& a, const PercImport& r)
    {
        auto* store = PresetIO::hooks (a).patterns;
        if (r.error != Error::none || store == nullptr)
            return;
        auto& grid = store->perc;
        for (int l = 0; l < PercImport::kLanes; ++l)
            for (int s = 0; s < PercImport::kMaxSteps; ++s)
                grid.setVelocity (l, s, r.vel[(size_t) l][(size_t) s]);
        detail::setRaw (a, Parameters::ID::percSync, (float) r.sync);
        detail::setRaw (a, Parameters::ID::percLength, (float) r.steps);
        detail::setRaw (a, Parameters::ID::percOn, 1.0f);
    }

    // Read + apply with the lanes' current NOTEs. Changes nothing on an error.
    inline PercImport importPerc (APVTS& a, const juce::File& file)
    {
        auto r = readPerc (file, percLaneNotes (a));
        applyPerc (a, r);
        return r;
    }

    // ── Export ───────────────────────────────────────────────────────────────────────────
    // Channel 10, each hit one step long at its stored velocity (whatever VEL says), one note per
    // step and note (two lanes on one note: the louder cell). Ticks per step from PERC's SYNC
    // (15.8 round 2: a hard-coded 1/16 notated an 1/8 beat double-time; Free writes 1/16). An
    // explicit end-of-track at LEN keeps trailing rests, so the clip is LEN long. `bpm` = the base
    // tempo (the host's in a DAW, MASTER standalone - SynthyProcessor::getRunningBpm).
    // False for an empty beat, or when the file cannot be written.
    inline bool exportPerc (APVTS& a, const juce::File& file, double bpm)
    {
        constexpr int ppq = 480, channel = 10;
        const PercPattern* grid = PresetIO::hooks (a).patterns != nullptr ? &PresetIO::hooks (a).patterns->perc : nullptr;
        if (grid == nullptr)
            return false;
        auto raw = [&a] (const juce::String& id) { return a.getRawParameterValue (id)->load(); };
        const int    syncIdx   = (int) raw (Parameters::ID::percSync);
        const double beats     = SyncDivision::isSynced (syncIdx) ? SyncDivision::beatsPerCycle (syncIdx) : 0.25;
        const int    stepTicks = (int) std::llround (ppq * beats);
        const int    len       = juce::jlimit (1, PercPattern::kMaxSteps, (int) raw (Parameters::ID::percLength));
        const auto   notes     = percLaneNotes (a);
        if (bpm <= 0.0)
            bpm = raw (Parameters::ID::syncTempo);

        juce::MidiMessageSequence seq;
        seq.addEvent (juce::MidiMessage::textMetaEvent (3, "JASS PERC"), 0.0);   // track name
        // Decision 11: the SYNC it was saved at, so JASS reads it back on its own grid (Free = 1/16).
        seq.addEvent (juce::MidiMessage::textMetaEvent (1, kPercSyncMarker
                          + SyncDivision::kNames[SyncDivision::isSynced (syncIdx) ? syncIdx : SyncDivision::kSixteenth]), 0.0);
        seq.addEvent (juce::MidiMessage::tempoMetaEvent ((int) std::llround (60.0e6 / juce::jmax (1.0, bpm))), 0.0);
        // A bar = the whole LEN when LEN is not whole 4/4 bars (LEN 24 at 1/16 = 6/4, LEN 9 at 1/8T
        // = 3/4), so the reimport's bar rounding gives LEN back. Not expressible over 4, 8 or 16
        // (or a numerator past a byte): 4/4.
        {
            const double quarters = len * beats;
            int num = 4, den = 4;
            if (std::abs (quarters / 4.0 - std::round (quarters / 4.0)) > 1.0e-9)
                for (int d : { 4, 8, 16 })
                {
                    const double n = quarters * d / 4.0;
                    if (std::abs (n - std::round (n)) < 1.0e-9 && std::round (n) <= 255.0)
                    {
                        num = (int) std::round (n); den = d;
                        break;
                    }
                }
            seq.addEvent (juce::MidiMessage::timeSignatureMetaEvent (num, den), 0.0);
        }
        bool wroteNote = false;
        for (int s = 0; s < len; ++s)
        {
            std::map<int, int> hit;   // note -> velocity, the louder cell
            for (int l = 0; l < PercPattern::kLanes; ++l)
                if (const int v = grid->velocity (l, s); v > 0)
                {
                    const int n = juce::jlimit (0, 127, notes[(size_t) l]);
                    hit[n] = juce::jmax (hit[n], v);
                }
            // Step s's note-offs sit at the same tick as step s+1's note-ons; added first, they
            // stay first (MidiMessageSequence keeps insertion order for equal times).
            for (const auto& [n, v] : hit)
            {
                seq.addEvent (juce::MidiMessage::noteOn  (channel, n, (juce::uint8) v), (double) (s * stepTicks));
                seq.addEvent (juce::MidiMessage::noteOff (channel, n), (double) ((s + 1) * stepTicks));
                wroteNote = true;
            }
        }
        if (! wroteNote)
            return false;   // an empty beat exports nothing a DAW could use
        seq.addEvent (juce::MidiMessage::endOfTrack(), (double) (len * stepTicks));
        seq.updateMatchedPairs();

        juce::MidiFile midi;
        midi.setTicksPerQuarterNote (ppq);
        midi.addTrack (seq);
        // Through a temporary file: a failed write must not cost the .mid already there.
        juce::TemporaryFile tmp (file);
        {
            juce::FileOutputStream out (tmp.getFile());
            if (! out.openedOk() || ! midi.writeTo (out))
                return false;
            out.flush();
            if (out.getStatus().failed())
                return false;
        }
        return tmp.overwriteTargetFileWithTemporary();
    }
}
