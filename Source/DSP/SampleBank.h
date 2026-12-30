#pragma once
#include <JuceHeader.h>
#include <vector>
#include <array>
#include <atomic>
#include <memory>
#include <limits>
#include <cmath>
#include <mutex>
#include "SampleMapping.h"

// ── SAMPLER sample sets (Story 12.1, zones since Story 12.2) ────────────────────────────────
// A SampleSet is a named, immutable collection of ZONES. A 12.1 single recording is exactly a
// one-zone set (range 0–127, root supplied live by the ROOT knob); a 12.2 multisample set maps
// each zone to a key range with its own root (mapping imported via folder naming convention or
// a minimal .sfz subset — see SampleMapping.h). One code path, no special case.
//
// STEREO files stay stereo (user decision 2026-07-30 — no downmix): the voice renders a stereo
// zone as TWO panned sub-sources (PanSamplerL/R), so each channel gets its own equal-power/
// binaural/HRTF placement; a mono downmix happens only where the engine itself is mono.
//
// The store copies the RT-hardened WavetableBankStore mechanics verbatim (that file documents
// the reasoning): loading on the MESSAGE THREAD only, visibility to the audio thread via an
// atomic count with release/acquire, append-only slots with stable addresses, duplicate-safe by
// name, and NO freeing (a voice caches raw SampleZone pointers across blocks — use-after-free
// hazard). Never-free is acceptable because the store is BOUNDED (12.2 caps, 12.5 numbers):
//   · per FILE/zone:  ≤ 60 s                      (kMaxSeconds, unchanged from 12.1)
//   · per SET total:  ≤ 3600 s across all zones   (kMaxSetSeconds — a 4-velocity-layer piano
//     is ~1700–2100 s; a runaway folder still fails early with a friendly message)
//   · GLOBAL budget:  ≤ kMaxStoreBytes = 4 GiB (12.5 user decision D2) — the actual RAM
//     protector, sized for two 4-layer grand pianos plus headroom.
// Global RAM budget — the hard protector of the never-free store. History: 12.1/12.2 pinned
// it to the old worst case (≈646 MiB); story 12.5 raised it to 4 GiB (user decision D2,
// 2026-08-04) so VELOCITY-LAYERED pianos fit (Splendid ×4 ≈ 557 MB + Salamander ×4 ≈ 690 MB
// decoded, plus headroom for bigger libraries). Namespace scope so loadZone can bound a
// single allocation against it BEFORE allocating. (size_t) first ⇒ 64-bit multiply.
inline constexpr size_t kMaxSampleStoreBytes = (size_t) 4 * 1024 * 1024 * 1024;

struct SampleZone
{
    // What this zone is called — the source file's stem ("Kick", "SnareRim"). The mapping knew it
    // all along (SampleMapping::Entry::file) and threw it away here; PERC's NOTE knob reads it out
    // so a lane says "Kick" instead of "36" (Story 16.1). Empty for sets built without files.
    juce::String name;
    std::vector<float> data[2];   // [0]=L (or mono), [1]=R (empty ⇒ mono); at the FILE's rate
    double fileSampleRate = 44100.0;
    int rootKey = 60;             // key that plays the file at original speed (mapped sets)
    int loKey = 0, hiKey = 127;   // inclusive key range (mapped sets; 0..127 for single samples)
    float releaseSeconds = -1.0f; // sfz ampeg_release — note-off fade (12.4); <0 ⇒ REL knob decides
    int   loVel = 0, hiVel = 127; // inclusive velocity layer (12.5; full range for single samples)
    float veltrack = 0.0f;        // 12.5 amp_veltrack as 0..1 — how much velocity scales the gain
    float gainLin  = 1.0f;        // 12.5 sfz volume= as a linear factor (layer balancing)
    double tuneRatio = 1.0;       // 12.5 sfz tune= as a rate factor 2^(cents/1200)
    // 12.7 choke groups: `group` is the group this zone belongs to, `offBy` the group it silences
    // when it starts. 0 = none on either side, which is every zone in the sets we ship except a
    // drum kit's hi-hats. A closed hat carries both (group=1 off_by=1) — hats choke each other.
    int group = 0, offBy = 0;
    // 12.9 the recording's own sustain loop, in frames of `data` (offset= already taken off):
    // [loopStart, loopEnd) repeats while a note is held in MODE Sustain. loopEnd == 0 ⇒ no loop.
    int   loopStart = 0, loopEnd = 0;
    float attackSeconds    = 0.0f;   // sfz ampeg_attack — fade-in at note-on
    float velAttackSeconds = 0.0f;   // sfz ampeg_vel2attack — added at full velocity (mostly negative)
    // 21.19: the recording's RMS over its whole length (the mean of both channels) - VOCODER
    // brings its word to one level with it, so a quiet take is not a quiet instrument. Measured
    // once at load (measureRms); 0 for a zone built without it.
    float rms = 0.0f;
    // 12.14: the recording's highest sample (either channel) - SAMPLER levels a set by its loudest
    // zone (SampleSet::getLevelGain). Measured with the RMS.
    float peak = 0.0f;

    void measureRms()
    {
        const size_t n = data[0].size();
        double sum = 0.0;
        float top = 0.0f;
        if (data[1].size() == n)
            for (size_t i = 0; i < n; ++i)
            {
                const double m = 0.5 * ((double) data[0][i] + (double) data[1][i]); sum += m * m;
                top = std::max ({ top, std::abs (data[0][i]), std::abs (data[1][i]) });
            }
        else
            for (size_t i = 0; i < n; ++i) { sum += (double) data[0][i] * (double) data[0][i]; top = std::max (top, std::abs (data[0][i])); }
        rms = n > 0 ? (float) std::sqrt (sum / (double) n) : 0.0f;
        peak = std::isfinite (top) ? top : 0.0f;
    }

    bool   hasLoop() const             { return loopEnd - loopStart >= 4; }
    bool   isStereo() const            { return ! data[1].empty(); }
    const float* getData (int ch) const { return data[isStereo() && ch != 0 ? 1 : 0].data(); }
    int    getLength() const           { return (int) data[0].size(); }
    size_t bytes() const               { return (data[0].size() + data[1].size()) * sizeof (float); }
};

class SampleSet
{
public:
    SampleSet (juce::String setName, std::vector<SampleZone> zs, bool isMapped)
        : name (std::move (setName)), zones (std::move (zs)), mapped (isMapped)
    {
        // 12.14: one gain for the whole set, so that its loudest zone AS PLAYED (the recording's
        // peak times its volume=) stands at kLevelTarget. Only upwards, and one figure per set:
        // the balance between keys and velocity layers is the set's own.
        float loudest = 0.0f;
        for (const auto& z : zones) loudest = std::max (loudest, z.peak * z.gainLin);
        if (loudest > kLevelSilence)
            levelGain = std::clamp (kLevelTarget / loudest, 1.0f, kLevelMaxGain);
    }

    static constexpr float kLevelTarget  = 0.8913f;   // -1 dBFS
    static constexpr float kLevelMaxGain = 100.0f;    // a quiet recording is brought up by 40 dB at most
    static constexpr float kLevelSilence = 1.0e-5f;   // below it there is nothing to level
    // What SAMPLER plays the set's zones by (PERC plays a kit as it is: its beats keep their mix).
    float getLevelGain() const noexcept { return levelGain; }

    const juce::String& getName() const { return name; }
    // Story 12.12: the GROUP the set lies in - the folder of the library it was found in
    // ('Brass'), empty for a set in the library's root. A label for the lists and nothing else:
    // a set is found, saved and restored by its NAME, wherever it lies.
    const juce::String& getGroup() const { return group; }
    // Where the library has this set: under which name (a second set of a name is 'Name (2)')
    // and in which group. BEFORE the set is published only - afterwards other threads read it.
    void placeAs (const juce::String& asName, const juce::String& inGroup)
    {
        if (asName.isNotEmpty()) name = asName;
        group = inGroup;
    }
    bool isMapped() const               { return mapped; }
    int  getNumZones() const            { return (int) zones.size(); }

    // Does the SET govern its own note-off fade? True when EVERY zone carries an .sfz
    // ampeg_release — those always win over the REL knob (12.4), so the knob is inert for this
    // instrument and the editor shows it dimmed. Salamander is the case in point (all 120 zones
    // carry one); Splendid has them on its lowest regions only, so there REL still matters.
    bool ownsRelease() const
    {
        if (zones.empty()) return false;
        for (const auto& z : zones)
            if (z.releaseSeconds <= 0.0f)
                return false;
        return true;
    }

    // The release time most of the keyboard actually uses — the MOST COMMON per-zone value, not
    // an average: Salamander's damperless top regions ring far longer and would skew a mean into
    // a number no key plays. Used for display only (the dimmed REL knob shows what is heard).
    float typicalRelease() const
    {
        float best = 0.0f;
        int   bestCount = 0;
        for (const auto& candidate : zones)
        {
            if (candidate.releaseSeconds <= 0.0f) continue;
            int n = 0;
            for (const auto& z : zones)
                if (std::abs (z.releaseSeconds - candidate.releaseSeconds) < 0.001f)
                    ++n;
            if (n > bestCount) { bestCount = n; best = candidate.releaseSeconds; }
        }
        return best;
    }
    // 12.9: does any zone bring a sustain loop? Then a pick sets MODE Sustain and START / END
    // have nothing to say in that mode (the loop is the recording's, not the player's).
    bool hasLoops() const
    {
        for (const auto& z : zones)
            if (z.hasLoop()) return true;
        return false;
    }
    bool isStereo() const               // any-zone stereo: drives the L/R pan-slot spread
    {
        for (const auto& z : zones)
            if (z.isStereo()) return true;
        return false;
    }
    size_t totalBytes() const
    {
        size_t total = 0;
        for (const auto& z : zones) total += z.bytes();
        return total;
    }

    // Zone for a played note (12.5: and its VELOCITY — layers are a zone dimension). Mapped:
    // the zone containing key AND velocity; anything not exactly covered (imported .sfz gaps)
    // falls back to the NEAREST zone — key distance dominates, velocity breaks ties — so every
    // key always sounds. Unmapped: the single zone. Audio-thread callable: linear scan, no
    // allocation (a 4-layer piano is ~230 zones, scanned once per note-on).
    const SampleZone* zoneFor (int midiNote, int velocity = 127) const
    {
        if (zones.empty()) return nullptr;
        const SampleZone* best = &zones.front();
        int bestDist = 1 << 24;
        for (const auto& z : zones)
        {
            const int kd = midiNote < z.loKey ? z.loKey - midiNote
                                              : (midiNote > z.hiKey ? midiNote - z.hiKey : 0);
            const int vd = velocity < z.loVel ? z.loVel - velocity
                                              : (velocity > z.hiVel ? velocity - z.hiVel : 0);
            const int dist = kd * 256 + vd;
            if (dist == 0)
                return &z;
            if (dist < bestDist) { bestDist = dist; best = &z; }
        }
        return best;
    }

    static constexpr double kMaxSeconds    = 60.0;    // per-file/zone cap (12.1 AC3, kept)
    // Per-set total cap. 300 → 900 s (single-layer chromatic pianos) → 3600 s (12.5: a 4-layer
    // piano is ~1700–2100 s); the GLOBAL byte budget (kMaxSampleStoreBytes) remains the hard
    // RAM protector — this cap only catches runaway folders early with a friendlier message.
    static constexpr double kMaxSetSeconds = 3600.0;

    // Load one WAV/AIFF whole (first two channels) as a zone. Empty vectors on unreadable /
    // zero-length / over-cap files (no silent truncation).
    // `wavLoop` (12.9): the first loop of a WAV 'smpl' chunk as [start, last] frames, {-1,-1}
    // without one. Only an .sfz set acts on it - a single file or a folder set never loops by
    // itself (MODE Loop is the player's own tool for that).
    static bool loadZone (const juce::File& file, SampleZone& out, std::pair<int, int>* wavLoop = nullptr)
    {
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (file));
        if (reader == nullptr || reader->lengthInSamples <= 0 || reader->sampleRate <= 0)
            return false;
        if ((double) reader->lengthInSamples / reader->sampleRate > kMaxSeconds)
            return false;   // over the per-file cap — reject outright
        // Corrupt-header guard (review 2026-08-04): a bogus 32-bit sampleRate (GHz range) can
        // pass the SECONDS cap with a huge lengthInSamples — bound the actual allocation in
        // 64-bit BEFORE it happens (int overflow / multi-GB alloc on the message thread).
        const juce::int64 len64  = reader->lengthInSamples;
        const juce::int64 bytes  = len64 * (reader->numChannels > 1 ? 2 : 1) * (juce::int64) sizeof (float);
        if (len64 > (juce::int64) std::numeric_limits<int>::max() / 8
            || bytes > (juce::int64) kMaxSampleStoreBytes)
            return false;

        if (wavLoop != nullptr)
        {
            const auto& meta = reader->metadataValues;
            *wavLoop = { -1, -1 };
            if (meta.getValue ("NumSampleLoops", "0").getIntValue() > 0
                && meta.containsKey ("Loop0Start") && meta.containsKey ("Loop0End"))
                *wavLoop = { meta["Loop0Start"].getIntValue(), meta["Loop0End"].getIntValue() };
        }
        const int total = (int) reader->lengthInSamples;
        const int nCh   = juce::jmax (1, (int) reader->numChannels);
        juce::AudioBuffer<float> buf (nCh, total);
        reader->read (&buf, 0, total, 0, true, nCh > 1);

        out.data[0].assign (buf.getReadPointer (0), buf.getReadPointer (0) + total);
        out.data[1].clear();
        if (nCh > 1)
            out.data[1].assign (buf.getReadPointer (1), buf.getReadPointer (1) + total);
        out.fileSampleRate = reader->sampleRate;
        out.measureRms();   // 21.19
        return true;
    }

    // 12.1 single-file set: one unmapped zone, full key range (ROOT knob supplies the root).
    static std::unique_ptr<SampleSet> loadFromFile (const juce::File& file)
    {
        SampleZone z;
        if (! loadZone (file, z))
            return nullptr;
        std::vector<SampleZone> zs;
        zs.push_back (std::move (z));
        return std::make_unique<SampleSet> (file.getFileNameWithoutExtension(), std::move (zs), false);
    }

    // 12.2 mapped set from a list of (file, root, lo, hi) entries. nullptr when no entry loads
    // or the set total exceeds kMaxSetSeconds — the WHOLE set is rejected (no partial sets).
    // `error` names the offending FILE and reason (user request 2026-08-03: no guessing).
    // `shouldAbort` is polled PER ZONE, not per set: a four-layer grand piano is hundreds of
    // files and tens of seconds, and the background preload (12.6) has to be able to stop within
    // milliseconds when the app is closing — otherwise the shutdown would hang on it.
    static std::unique_ptr<SampleSet> loadFromEntries (const juce::String& setName,
                                                       const std::vector<SampleMapping::Entry>& entries,
                                                       juce::String& error,
                                                       const std::function<bool()>& shouldAbort = {})
    {
        if (entries.empty())
        {
            error = "no mappable samples found (files must be named like \"Name_C3.wav\", "
                    "or the .sfz must contain <region> sample=... entries)";
            return nullptr;
        }
        std::vector<SampleZone> zs;
        double totalSeconds = 0.0;
        for (const auto& e : entries)
        {
            if (shouldAbort && shouldAbort())
            {   // dropped, not half-built: the set is simply absent and loads normally next time
                error = "cancelled";
                return nullptr;
            }
            SampleZone z;
            std::pair<int, int> wavLoop { -1, -1 };
            if (! loadZone (e.file, z, &wavLoop))
            {   // one bad/over-cap file rejects the set — no truncation surprises
                error = "\"" + e.file.getFileName() + "\" is missing, unreadable, or longer than 60 s"
                      + (e.file.existsAsFile() ? juce::String() : juce::String(" (not found at "
                            + e.file.getFullPathName() + ")"));
                return nullptr;
            }
            // 12.9 the sustain loop, in FILE frames first: the .sfz says it (loop_mode on, points
            // from the opcodes or else from the WAV), or the .sfz says nothing and the WAV brings
            // one - that is how the players read it, and how string and horn sections are written.
            int loopFirst = -1, loopLast = -1;
            const bool sfzLoops = e.loopMode == SampleMapping::Entry::LoopOn;
            const bool wavLoops = e.loopMode == SampleMapping::Entry::LoopUnset && e.wavLoopAllowed;
            if (sfzLoops || wavLoops)
            {
                loopFirst = (sfzLoops && e.loopStart >= 0) ? e.loopStart : wavLoop.first;
                loopLast  = (sfzLoops && e.loopEnd   >= 0) ? e.loopEnd   : wavLoop.second;
                if (sfzLoops && loopFirst < 0 && loopLast >= 0) loopFirst = 0;
            }
            // sfz offset=: drop pre-attack frames the library wants skipped (applied at load
            // time so playback code stays offset-free). The loop points move with it.
            int offsetTaken = 0;
            if (e.offsetFrames > 0 && e.offsetFrames < z.getLength() - 4)
            {
                offsetTaken = e.offsetFrames;
                for (auto& chan : z.data)
                    if (! chan.empty())
                        chan.erase (chan.begin(), chan.begin() + e.offsetFrames);
                z.measureRms();   // 12.14: level and peak of what is played, not of what was cut off
            }
            if (loopFirst >= 0 && loopLast >= 0)
            {
                z.loopStart = juce::jlimit (0, z.getLength(), loopFirst - offsetTaken);
                z.loopEnd   = juce::jlimit (0, z.getLength(), loopLast + 1 - offsetTaken);
                if (! z.hasLoop()) z.loopStart = z.loopEnd = 0;
            }
            z.attackSeconds    = e.attackSeconds;
            z.velAttackSeconds = e.velAttackSeconds;
            z.name    = e.file.getFileNameWithoutExtension();   // 16.1: "Kick", for PERC's NOTE read-out
            z.rootKey = e.rootKey;
            z.loKey   = e.loKey;
            z.hiKey   = e.hiKey;
            z.releaseSeconds = e.releaseSeconds;
            z.loVel   = e.loVel;
            z.hiVel   = e.hiVel;
            z.veltrack  = juce::jlimit (0.0f, 100.0f, e.veltrack) / 100.0f;
            z.gainLin   = juce::Decibels::decibelsToGain (e.volumeDb);
            z.tuneRatio = std::pow (2.0, (e.tuneCents + 100 * e.transpose) / 1200.0);
            z.group     = e.group;
            z.offBy     = e.offBy;
            totalSeconds += (double) z.getLength() / z.fileSampleRate;
            if (totalSeconds > kMaxSetSeconds)
            {
                error = "the set exceeds 60 minutes of audio in total (reached at \""
                      + e.file.getFileName() + "\")";
                return nullptr;
            }
            zs.push_back (std::move (z));
        }
        return std::make_unique<SampleSet> (setName, std::move (zs), true);
    }

private:
    juce::String name, group;
    float levelGain = 1.0f;          // 12.14, see the constructor
    std::vector<SampleZone> zones;   // immutable after construction; addresses stable (never-free store)
    bool mapped = false;
};

// Shared store — single instance across all voices. Same lock-free contract as WavetableBankStore.
class SampleBankStore
{
public:
    // Set-count cap. 32 until Story 12.8 (a cap from the days when a set was one WAV; a library of
    // 40 entries lost its last folders without a word). Fixed, not a growing vector: the audio
    // thread reads the array behind the atomic count without a lock, and the store never frees.
    // SAMPLER's SET and PERC's KIT derive their ranges from it.
    static constexpr int MaxSets = 128;
    bool isFull() const { return count.load (std::memory_order_acquire) >= MaxSets; }
    static juce::String fullText() { return "the sample list is full (" + juce::String (MaxSets) + " sets)"; }
    static constexpr size_t kMaxStoreBytes = kMaxSampleStoreBytes;   // budget: see namespace const

    static SampleBankStore& instance()
    {
        static SampleBankStore store;
        return store;
    }

    int getNumSets() const { return count.load (std::memory_order_acquire); }

    const SampleSet* getSet (int index) const
    {
        int n = count.load (std::memory_order_acquire);
        if (n == 0) return nullptr;
        index = juce::jlimit (0, n - 1, index);
        return sets[(size_t) index].get();
    }

    juce::StringArray getNames() const
    {
        juce::StringArray names;
        int n = count.load (std::memory_order_acquire);
        for (int i = 0; i < n; ++i)
            names.add (sets[(size_t) i]->getName());
        return names;
    }

    // The store's indices in the order a list shows them: by name, A to Z, case ignored and
    // numbers by their value ('Set 2' before 'Set 10'); two equal names keep their store order.
    // The store itself is append-only - an index is what a parameter holds - so the order is a
    // view (maintainer 2026-12-29: the lists are sorted by name). mappedOnly: PERC's kits.
    // Story 12.12: by name WITHIN a group - the sets without a group first, then the groups A to
    // Z, each with its sets A to Z. groupsOf gives the heading per entry of such an order.
    juce::Array<int> indicesByName (bool mappedOnly = false) const
    {
        juce::Array<int> order;
        const int n = count.load (std::memory_order_acquire);
        for (int i = 0; i < n; ++i)
            if (! mappedOnly || sets[(size_t) i]->isMapped())
                order.add (i);
        std::stable_sort (order.begin(), order.end(), [this] (int a, int b)
        {
            const auto& sa = *sets[(size_t) a];
            const auto& sb = *sets[(size_t) b];
            if (sa.getGroup().isEmpty() != sb.getGroup().isEmpty()) return sa.getGroup().isEmpty();
            if (const int g = sa.getGroup().compareNatural (sb.getGroup(), false); g != 0) return g < 0;
            return sa.getName().compareNatural (sb.getName(), false) < 0;
        });
        return order;
    }

    juce::StringArray groupsOf (const juce::Array<int>& order) const
    {
        juce::StringArray groups;
        for (const int i : order)
            groups.add (getSet (i) != nullptr ? getSet (i)->getGroup() : juce::String());
        return groups;
    }

    // Where the library has a set (Story 12.12): the name it goes by when that is not the
    // file's / folder's own ('Horns (2)'), and its group. Empty: the root, the own name.
    struct Place { juce::String name, group; };

    // Find a loaded set by name (case-insensitive). -1 if absent.
    int indexOf (const juce::String& name) const
    {
        int n = count.load (std::memory_order_acquire);
        for (int i = 0; i < n; ++i)
            if (sets[(size_t) i]->getName().equalsIgnoreCase (name))
                return i;
        return -1;
    }

    // Load a single audio file and append it. Returns the set index, or -1 on failure
    // (unreadable / over the caps / store full — `error`, when given, says which and why).
    // Duplicate-safe by name. Runs on ANY non-audio thread: since 12.6 the startup preload
    // works through a background thread while the message thread may import a file or resolve
    // a preset's set, so the load paths are serialised by `writerLock` (see below).
    int loadFile (const juce::File& file, juce::String* error = nullptr, const Place& place = {})
    {
        // Duplicate-safe by name — but only within the SAME kind (review 2026-08-04): silently
        // returning a mapped set for a single-file load (or vice versa) flips a preset's set
        // identity across sessions, because preload order decides who claims the name first.
        const auto setName = place.name.isNotEmpty() ? place.name : file.getFileNameWithoutExtension();
        const int existing = indexOf (setName);
        if (existing >= 0)
        {
            if (! getSet (existing)->isMapped()) return existing;
            if (error) *error = "a multisample set named \"" + setName
                              + "\" is already loaded — rename the file";
            return -1;
        }
        if (isFull()) { if (error) *error = fullText(); return -1; }   // 12.8: before decoding, not after
        auto set = SampleSet::loadFromFile (file);
        if (set == nullptr)
        {
            if (error) *error = "\"" + file.getFileName() + "\" is unreadable or longer than 60 s";
            return -1;
        }
        set->placeAs (setName, place.group);
        return append (std::move (set), error);
    }

    // 12.2: load a folder of "<anything>_<note>.wav" files as ONE mapped set named after the
    // folder. Files without a note suffix are skipped; no parsable file ⇒ -1.
    int loadFolder (const juce::File& dir, juce::String* error = nullptr,
                    const std::function<bool()>& shouldAbort = {}, const Place& place = {})
    {
        const auto setName = place.name.isNotEmpty() ? place.name : dir.getFileName();
        const int existing = indexOf (setName);
        if (existing >= 0)
        {
            if (getSet (existing)->isMapped()) return existing;
            if (error) *error = "a single sample named \"" + setName
                              + "\" is already loaded — rename the folder";
            return -1;
        }
        if (isFull()) { if (error) *error = fullText(); return -1; }   // 12.8: before decoding, not after
        juce::String err;
        auto set = SampleSet::loadFromEntries (setName,
                                               SampleMapping::entriesFromFolder (dir), err, shouldAbort);
        if (set == nullptr) { if (error) *error = err; return -1; }
        set->placeAs (setName, place.group);
        return append (std::move (set), error);
    }

    // 12.2: import a minimal .sfz as ONE mapped set named after the file.
    int loadSfz (const juce::File& sfzFile, juce::String* error = nullptr,
                 const std::function<bool()>& shouldAbort = {}, const Place& place = {})
    {
        const auto setName = place.name.isNotEmpty() ? place.name : sfzFile.getFileNameWithoutExtension();
        const int existing = indexOf (setName);
        if (existing >= 0)
        {
            if (getSet (existing)->isMapped()) return existing;
            if (error) *error = "a single sample named \"" + setName
                              + "\" is already loaded — rename the .sfz";
            return -1;
        }
        if (isFull()) { if (error) *error = fullText(); return -1; }   // 12.8: before decoding, not after
        juce::String err;
        SampleMapping::SfzReport report;
        const auto entries = SampleMapping::entriesFromSfz (sfzFile, &report);
        if (report.error.isNotEmpty()) { if (error) *error = report.error; return -1; }
        auto set = SampleSet::loadFromEntries (setName, entries, err, shouldAbort);
        if (set == nullptr) { if (error) *error = err; return -1; }
        set->placeAs (setName, place.group);
        return append (std::move (set), error);
    }

private:
    SampleBankStore() = default;

    // Publish a finished set (or reject it). Single choke point for the count/budget caps, so
    // every load path enforces them identically.
    int append (std::unique_ptr<SampleSet> set, juce::String* error = nullptr)
    {
        if (set == nullptr) return -1;

        // ONLY the publication is serialised — never the decoding above it. Holding the lock
        // across a set's decode would block the message thread (a preset resolving its own set)
        // for as long as the background preload works on a grand piano: the app would look
        // frozen and refuse to close. (12.6)
        const std::lock_guard<std::mutex> guard (writerLock);

        // Two threads may have decoded the same name concurrently — first one wins, ours is
        // simply dropped here (it was never visible to the audio thread, so freeing it is safe).
        if (const int existing = indexOf (set->getName()); existing >= 0)
            if (getSet (existing)->isMapped() == set->isMapped())
                return existing;

        int n = count.load (std::memory_order_acquire);
        if (n >= MaxSets)
        {
            if (error) *error = fullText();
            return -1;
        }
        if (bytesLoaded + set->totalBytes() > kMaxStoreBytes)
        {
            if (error) *error = "the sample memory budget is exhausted (unload is not supported "
                                "in this session — restart with fewer/smaller sets)";
            return -1;
        }
        bytesLoaded += set->totalBytes();
        sets[(size_t) n] = std::move (set);
        count.store (n + 1, std::memory_order_release);
        return n;
    }

    std::array<std::unique_ptr<SampleSet>, MaxSets> sets;
    std::atomic<int> count { 0 };
    size_t bytesLoaded = 0;   // writer-side only, guarded by writerLock

    // Serialises the LOADING paths against each other (background preload vs. message thread).
    // The AUDIO thread never touches it: it only reads `count`/`sets` through acquire/release,
    // exactly as before — the lock-free read contract of the never-free store is unchanged.
    std::mutex writerLock;
};
