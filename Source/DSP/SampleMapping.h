#pragma once
#include <JuceHeader.h>
#include <vector>
#include <algorithm>
#include <map>

// ── SAMPLER key-mapping import (Story 12.2) ──────────────────────────────────────────────────
// JASS derives or imports multisample mappings, it never authors them (the 12.1 analysis: only
// AUTHORING needs an editor). Two sources, both reduced to the same result — a list of
// (file, rootKey, loKey, hiKey):
//   1. a folder of files named  <anything>_<note>.wav  (note = "C3"/"A#4" or a MIDI number),
//      ranges split halfway between neighbouring roots;
//   2. an .sfz subset — <global>/<master>/<group>/<region> headers, `#include` and `#define`, and
//      the opcodes sample / default_path / key / lokey / hikey / pitch_keycenter / transpose /
//      lovel / hivel (velocity layers, 12.5) / offset / ampeg_attack / ampeg_release /
//      amp_veltrack / volume (as the file writes it, no limit of ours) / tune / loop_start /
//      loop_end / loop_mode (12.9) / group / off_by. Every other opcode is not played and is
//      named in the SfzReport; a region whose sample is a generated source (`*silence`,
//      `*sine`, …) is skipped rather than looked up as a file.
// Note names resolve with C4 = MIDI 60 — the pitch-model convention used everywhere in JASS
// (keyboard labelling, "FREQ knobs define the sound AT C4"). MESSAGE THREAD only.
namespace SampleMapping
{
    // "C3" / "A#4" / "Db2" / "60" → MIDI note, or -1 if unparsable. C4 = 60.
    inline int parseNoteToken (const juce::String& raw)
    {
        auto t = raw.trim();
        if (t.isEmpty())
            return -1;
        if (t.containsOnly ("0123456789"))
        {
            const int v = t.getIntValue();
            return (v >= 0 && v <= 127) ? v : -1;
        }
        static constexpr int base[7] = { 9, 11, 0, 2, 4, 5, 7 };   // A..G
        const auto letter = juce::CharacterFunctions::toUpperCase (t[0]);
        if (letter < 'A' || letter > 'G')
            return -1;
        int semi = base[letter - 'A'];
        int i = 1;
        if (i < t.length() && t[i] == '#')      { ++semi; ++i; }
        else if (i < t.length() && t[i] == 'b') { --semi; ++i; }   // lowercase only ('B' is a note)
        // Octave must be a well-FORMED integer (optional leading '-', then digits only) — a
        // set-membership check let "C1-2" slip through as C1 (review 2026-08-04).
        auto oct = t.substring (i);
        const bool neg = oct.startsWithChar ('-');
        const auto digits = neg ? oct.substring (1) : oct;
        if (digits.isEmpty() || ! digits.containsOnly ("0123456789"))
            return -1;
        const int midi = (oct.getIntValue() + 1) * 12 + semi;      // C4 = (4+1)*12 = 60
        return (midi >= 0 && midi <= 127) ? midi : -1;
    }

    // Root key from a filename following the convention "<anything>_<note>.<ext>". -1 if the
    // name has no '_' or the suffix is not a note.
    inline int parseRootFromFilename (const juce::String& fileNameNoExt)
    {
        if (! fileNameNoExt.containsChar ('_'))
            return -1;
        return parseNoteToken (fileNameNoExt.fromLastOccurrenceOf ("_", false, false));
    }

    // Story 12.12: is this folder's audio ONE instrument by the naming convention? At least two
    // files, EVERY one "<anything>_<note>" with the note written as a NAME (C3, F#2 - a bare number
    // does not count here: 'Sequence_1', 'CH_01' are takes, not keys), and no two on the same key.
    // Anything else is a folder of single recordings. Decides set or group from the listing alone.
    inline bool isMultisampleListing (const juce::Array<juce::File>& audioFiles)
    {
        if (audioFiles.size() < 2) return false;
        juce::Array<int> roots;
        for (const auto& f : audioFiles)
        {
            const auto stem = f.getFileNameWithoutExtension();
            const auto token = stem.fromLastOccurrenceOf ("_", false, false).trim();
            const int root = parseRootFromFilename (stem);
            if (root < 0 || ! juce::CharacterFunctions::isLetter (token[0]) || roots.contains (root))
                return false;
            roots.add (root);
        }
        return true;
    }

    // One imported mapping entry, before the audio is loaded. Since 12.5 velocity is a real
    // ZONE DIMENSION (loVel/hiVel select the layer at note-on) — the old "loudest layer wins"
    // dedupe is gone.
    struct Entry
    {
        juce::File file;
        int rootKey = 60;
        int loKey   = 0;
        int hiKey   = 127;
        int hiVel   = 127;
        int offsetFrames = 0;   // sfz offset= — skip this many frames at the file start
        float releaseSeconds = -1.0f;   // sfz ampeg_release= — note-off fade (12.4); <0 ⇒ unset
        int   loVel = 0;                // sfz lovel= — velocity layer lower bound (12.5)
        float veltrack = 0.0f;          // sfz amp_veltrack= 0..100 — velocity→gain amount (12.5);
                                        //   entriesFromSfz defaults it to 100 (spec), folders to 0
        float volumeDb  = 0.0f;         // sfz volume= — per-zone gain in dB (12.5)
        int   tuneCents = 0;            // sfz tune= — per-zone pitch offset in cents (12.5)
        int   group     = 0;            // sfz group=   — "I belong to choke group N" (12.7)
        int   offBy     = 0;            // sfz off_by=  — "when I sound, silence group N"; 0 = none
        // ── Story 12.9: what a library writes for a HELD note ──
        enum { LoopUnset = 0, LoopOff, LoopOneShot, LoopOn };
        int   transpose = 0;            // sfz transpose= — semitones on top of tune=
        float groupVolumeDb = 0.0f;     // sfz group_volume + master_volume + global_volume — carried, NOT applied
        int   loopStart = -1;           // sfz loop_start= (frame in the FILE, before offset=); <0 ⇒ unset
        int   loopEnd   = -1;           // sfz loop_end=   (last frame of the loop, inclusive); <0 ⇒ unset
        int   loopMode  = LoopUnset;    // sfz loop_mode=
        float attackSeconds    = 0.0f;  // sfz ampeg_attack=
        float velAttackSeconds = 0.0f;  // sfz ampeg_vel2attack= — added at full velocity
        bool  wavLoopAllowed   = false; // only .sfz sets take a loop from the WAV's own 'smpl' chunk
    };

    // Audio extensions the sampler accepts everywhere (LOAD dialog, folder scan, preload).
    // FLAC decodes natively via juce::AudioFormatManager::registerBasicFormats — added so the
    // big free .sfz libraries (Salamander, Splendid Grand, ...) load without conversion.
    // MP3 since JUCE 9.0.2 (its decoder is on by default; registerBasicFormats picks it up). Fine
    // for one-shots, pads and GRAIN material; a loop point will not be seamless — MP3 carries encoder
    // padding at the start — so loops stay on WAV/FLAC. The help says so.
    inline constexpr const char* kAudioWildcard = "*.wav;*.aif;*.aiff;*.flac;*.mp3";

    // Derive lo/hi for entries that only carry a root (folder convention): sort by root, split
    // halfway between neighbours, outermost zones extend to 0/127. Duplicate roots: first wins.
    inline void deriveRanges (std::vector<Entry>& entries)
    {
        // stable_sort: keeps the alphabetical pre-sort for equal roots, so "duplicate roots:
        // first (alphabetical) wins" is actually guaranteed, not STL-implementation luck.
        std::stable_sort (entries.begin(), entries.end(),
                          [] (const Entry& a, const Entry& b) { return a.rootKey < b.rootKey; });
        entries.erase (std::unique (entries.begin(), entries.end(),
                                    [] (const Entry& a, const Entry& b) { return a.rootKey == b.rootKey; }),
                       entries.end());
        for (size_t i = 0; i < entries.size(); ++i)
        {
            entries[i].loKey = (i == 0) ? 0
                                        : (entries[i - 1].rootKey + entries[i].rootKey + 1) / 2;
            entries[i].hiKey = (i + 1 == entries.size())
                                        ? 127
                                        : (entries[i].rootKey + entries[i + 1].rootKey + 1) / 2 - 1;
        }
    }

    // Scan a folder for "<anything>_<note>" audio files → entries with derived ranges. Files
    // without a parsable note suffix are skipped (a mixed folder still yields its mapped part).
    inline std::vector<Entry> entriesFromFolder (const juce::File& dir)
    {
        std::vector<Entry> entries;
        auto files = dir.findChildFiles (juce::File::findFiles, false, kAudioWildcard);
        files.sort();
        for (const auto& f : files)
            if (const int root = parseRootFromFilename (f.getFileNameWithoutExtension()); root >= 0)
                entries.push_back ({ f, root, 0, 127 });
        deriveRanges (entries);
        return entries;
    }

    // ── Minimal .sfz parser (Story 12.2 AC3, hardened by review 2026-08-04) ──────────────────
    // Recognised: <global>/<master>/<group> (three levels of defaults since 12.9), <region>, and
    // <control> (ONLY for default_path= — very common in real files); any other header suspends
    // parsing until the next known one. Opcodes: sample= (value may contain spaces — runs until
    // the next token containing '='), key= / lokey= / hikey= / pitch_keycenter= (note names or
    // numbers), lovel= / hivel= (velocity LAYERS — real zone dimension since 12.5), offset=,
    // ampeg_release= (12.4), amp_veltrack= / volume= / tune= (12.5), default_path=. Everything
    // Since 12.9 also #include, sequential #define, loop_start / loop_end / loop_mode,
    // ampeg_attack / ampeg_vel2attack, transpose; regions with
    // trigger=release / release_key / legato and seq_position>1 are left out (SfzReport says so).
    // else is ignored. Missing pitch_keycenter ⇒ 60, missing amp_veltrack ⇒ 100 (both the SFZ
    // defaults — D1 in story 12.5: imported .sfz sets respond to touch). "//" starts a comment.
    // Robustness rules:
    //   · headers glued to their first opcode ("<region>sample=x", legal SFZ) are split;
    //   · a region with an UNPARSABLE key/lokey/hikey/pitch_keycenter value is DROPPED — the
    //     old "treat as unset" fallback turned a typo into a full-keyboard region that shadowed
    //     every other zone (zoneFor is first-match);
    //   · regions covered by an earlier region in KEY *and* VELOCITY are dropped (first-match
    //     zoneFor could never reach them; they'd only charge the caps).
    inline constexpr float kUnsetF = -1.0e9f;      // "opcode absent" sentinels (0 is a valid value)
    inline constexpr int   kUnsetI = -100000;

    // What the reader did NOT play, and what it did to get the file in (Story 12.9). A library
    // file carries far more than JASS reads; the report says which losses a set has, so nobody
    // has to guess why it sounds different from its own player. `--check-set` prints it.
    struct SfzReport
    {
        juce::String error;                    // non-empty: the file cannot be read at all
        bool usedInclude = false;              // an #include was resolved
        int  layered = 0;                      // regions hidden behind an earlier one (first wins)
        int  skippedTrigger = 0;               // trigger=release / release_key / legato
        int  skippedRoundRobin = 0;            // seq_position > 1
        std::map<juce::String, int> notPlayed; // effect -> number of opcodes

        juce::StringArray lines() const
        {
            juce::StringArray out;
            if (layered > 0)           out.add (juce::String (layered) + " regions share key and velocity with an earlier one - the first is played");
            if (skippedTrigger > 0)    out.add (juce::String (skippedTrigger) + " release / legato regions are not played");
            if (skippedRoundRobin > 0) out.add (juce::String (skippedRoundRobin) + " alternating takes are not played (the first take always sounds)");
            for (const auto& n : notPlayed)
                out.add (n.first + " (" + juce::String (n.second) + " opcodes)");
            return out;
        }
    };

    namespace sfzDetail
    {
        using Macros = std::map<juce::String, juce::String, std::greater<juce::String>>;
        inline constexpr int kMaxIncludeDepth = 8;

        // `#define $NAME value` on this line? Longest name first (std::greater) so `$KEY_SN`
        // cannot eat the prefix of `$KEY_SN_RH`.
        inline bool readDefine (const juce::String& line, juce::String& name, juce::String& value)
        {
            if (! line.startsWithIgnoreCase ("#define"))
                return false;
            juce::StringArray t;
            t.addTokens (line, " \t", "");
            t.removeEmptyStrings();
            if (t.size() < 3 || ! t[1].startsWithChar ('$'))
                return false;
            name = t[1]; value = t[2];
            return true;
        }

        inline juce::String withMacros (juce::String line, const Macros& macros)
        {
            for (const auto& m : macros)
                if (line.contains (m.first))
                    line = line.replace (m.first, m.second);
            return line;
        }

        // The file as ONE list of lines: comments stripped, macros replaced, every #include
        // replaced by the lines of the file it names. #define is SEQUENTIAL (12.9): libraries set
        // a macro, include a fragment that uses it, set it again and include the next (Sonatina:
        // `#define $VIB_PITCH 20` before `#include "includes/vibrato.sfz"`). An include path is
        // read relative to the MAIN file first (what players do), else to the including file.
        inline void expand (const juce::File& file, const juce::File& mainDir, Macros& macros,
                            juce::StringArray& out, juce::Array<juce::File>& chain, SfzReport& report)
        {
            if (report.error.isNotEmpty())
                return;
            if (chain.contains (file))
            {
                report.error = "\"" + file.getFileName() + "\" includes itself";
                return;
            }
            if (chain.size() >= kMaxIncludeDepth)
            {
                report.error = "#include is nested deeper than " + juce::String (kMaxIncludeDepth)
                             + " files (at \"" + file.getFileName() + "\")";
                return;
            }
            chain.add (file);
            juce::StringArray lines;
            lines.addLines (file.loadFileAsString());
            for (const auto& raw : lines)
            {
                const auto line = raw.upToFirstOccurrenceOf ("//", false, false).trim();
                juce::String name, value;
                if (readDefine (line, name, value))
                {
                    macros[name] = value;
                    continue;
                }
                if (line.startsWithIgnoreCase ("#include"))
                {
                    const auto path = withMacros (line.fromFirstOccurrenceOf ("\"", false, false)
                                                      .upToFirstOccurrenceOf ("\"", false, false), macros)
                                          .replaceCharacter ('\\', '/');
                    if (path.isEmpty())
                        continue;
                    auto inc = mainDir.getChildFile (path);
                    if (! inc.existsAsFile())
                        inc = file.getParentDirectory().getChildFile (path);
                    if (! inc.existsAsFile())
                    {
                        report.error = "\"" + path + "\" (included by \"" + file.getFileName() + "\") is not there";
                        return;
                    }
                    report.usedInclude = true;
                    expand (inc, mainDir, macros, out, chain, report);
                    if (report.error.isNotEmpty())
                        return;
                    continue;
                }
                if (line.startsWithChar ('#'))
                    continue;                  // any other directive is ignored
                out.add (withMacros (line, macros));
            }
            chain.removeLast();
        }

        // The effect an opcode JASS does not play would have had - empty for the ones that are
        // read, and for the ones whose absence nobody hears (labels, CC defaults).
        inline juce::String lossOf (const juce::String& op)
        {
            if (op.startsWith ("label_") || op.startsWith ("set_cc") || op.startsWith ("sw_label")
                || op == "group_label" || op == "sustain_cc" || op.startsWith ("set_hdcc"))
                return {};
            if (op.startsWith ("sw_"))                       return "key switches are not read: every articulation is mapped, the first wins";
            if (op.startsWith ("xfin_") || op.startsWith ("xfout_"))
                return op.contains ("cc") ? "a controller blends the layers: not played"
                                          : "velocity blends two layers: not played, the first wins";
            if (op.contains ("cc"))                          return "level or tone rides on a controller: not played";
            if (op == "cutoff" || op == "resonance" || op.startsWith ("fil_") || op.startsWith ("fileg_")
                || op == "cutoff2" || op.startsWith ("fil2_"))
                return "the set's own filter is not played (soft notes stay bright)";
            if (op.startsWith ("amplfo_") || op.startsWith ("pitchlfo_") || op.startsWith ("fillfo_")
                || op.startsWith ("lfo") || op.startsWith ("eq"))
                return "vibrato / tremolo / EQ of the set are not played";
            if (op == "ampeg_hold" || op == "ampeg_decay" || op == "ampeg_sustain")
                return "the decay to a sustain level is not played (a held note stays at full level)";
            if (op == "pan")                                 return "pan is not played";
            return {};
        }
    }

    inline std::vector<Entry> entriesFromSfz (const juce::File& sfzFile, SfzReport* reportOut = nullptr)
    {
        struct Scope
        {
            juce::String sample;
            int lo = -1, hi = -1, root = -1, hiVel = -1, offset = -1;
            float rel = -1.0f;
            int   loVel = -1;             // 12.5 velocity layer bounds
            float vt    = -1.0f;          // 12.5 amp_veltrack (percent); <0 ⇒ unset
            float vol   = kUnsetF;        // 12.5 volume (dB)
            float volGroup = kUnsetF;     // 12.9 group_volume / master_volume / global_volume (dB, summed; carried only)
            int   tune  = kUnsetI;        // 12.5 tune (cents)
            int   transpose = kUnsetI;    // 12.9 transpose (semitones)
            int   group = kUnsetI;        // 12.7 choke group membership
            int   offBy = kUnsetI;        // 12.7 choke group this region silences
            int   loopStart = -1, loopEnd = -1, loopMode = -1;   // 12.9
            float attack = -1.0f;         // 12.9 ampeg_attack (seconds)
            float velAttack = kUnsetF;    // 12.9 ampeg_vel2attack (seconds at full velocity)
            int   skip = 0;               // 12.9: 1 = release / legato trigger, 2 = a later round-robin take
            bool bad = false;

            // `top` laid over this scope: every opcode `top` carries wins.
            void overlay (const Scope& top)
            {
                if (top.sample.isNotEmpty())    sample = top.sample;
                if (top.lo >= 0)                lo = top.lo;
                if (top.hi >= 0)                hi = top.hi;
                if (top.root >= 0)              root = top.root;
                if (top.loVel >= 0)             loVel = top.loVel;
                if (top.hiVel >= 0)             hiVel = top.hiVel;
                if (top.offset >= 0)            offset = top.offset;
                if (top.rel >= 0.0f)            rel = top.rel;
                if (top.vt >= 0.0f)             vt = top.vt;
                if (top.vol != kUnsetF)         vol = top.vol;
                if (top.volGroup != kUnsetF)    volGroup = (volGroup == kUnsetF ? 0.0f : volGroup) + top.volGroup;
                if (top.tune != kUnsetI)        tune = top.tune;
                if (top.transpose != kUnsetI)   transpose = top.transpose;
                if (top.group != kUnsetI)       group = top.group;
                if (top.offBy != kUnsetI)       offBy = top.offBy;
                if (top.loopStart >= 0)         loopStart = top.loopStart;
                if (top.loopEnd >= 0)           loopEnd = top.loopEnd;
                if (top.loopMode >= 0)          loopMode = top.loopMode;
                if (top.attack >= 0.0f)         attack = top.attack;
                if (top.velAttack != kUnsetF)   velAttack = top.velAttack;
                if (top.skip != 0)              skip = top.skip;
                bad = bad || top.bad;
            }
        };
        // Three header levels since 12.9: <global> holds for the file, <master> until the next
        // <master>, <group> until the next <group>. Before, all three reset ONE scope, so a
        // <global> opcode was lost at the first <group>.
        Scope global, master, group, region;
        Scope* headerScope = &group;
        bool inRegion = false, ignoring = false, inControl = false;
        juce::String defaultPath;
        std::vector<Entry> entries;
        SfzReport localReport;
        SfzReport& report = reportOut != nullptr ? *reportOut : localReport;
        report = {};
        const auto baseDir = sfzFile.getParentDirectory();

        auto flushRegion = [&]
        {
            if (! inRegion)
                return;
            Scope s = global;
            s.overlay (master);
            s.overlay (group);
            s.overlay (region);
            inRegion = false;
            region = {};
            if (s.root  < 0) s.root  = 60;    // SFZ default: unchanged on middle C
            if (s.lo    < 0) s.lo    = 0;
            if (s.hi    < 0) s.hi    = 127;
            if (s.loVel < 0) s.loVel = 0;
            if (s.hiVel < 0) s.hiVel = 127;
            if (s.offset < 0) s.offset = 0;
            if (s.vt    < 0.0f) s.vt = 100.0f;   // D1 (12.5): .sfz sets track velocity per spec default
            if (s.vol  == kUnsetF) s.vol  = 0.0f;
            if (s.tune == kUnsetI) s.tune = 0;
            if (s.transpose == kUnsetI) s.transpose = 0;
            if (s.group == kUnsetI) s.group = 0;   // 12.7: 0 = belongs to no choke group / silences none
            if (s.offBy == kUnsetI) s.offBy = 0;
            // SFZ reserves sample values starting with '*' for generated sources — *silence and
            // the built-in waveforms (*sine, *saw, *square, *noise). They are not filenames, and
            // treating them as one made a whole kit fail to load ("*silence is missing"). Skip the
            // region: we synthesise none of them, and *silence exists only to carry a choke group
            // (Story 12.7), which contributes no sound of its own in any case.
            const bool generated = s.sample.startsWithChar ('*');
            if (s.bad || s.sample.isEmpty() || generated || s.lo > s.hi || s.loVel > s.hiVel)
                return;
            // 12.9: regions that answer a key RELEASE or a legato move are not notes of their own,
            // and a later round-robin take is not played yet - said in the report, not mapped.
            if (s.skip == 1) { ++report.skippedTrigger;    return; }
            if (s.skip == 2) { ++report.skippedRoundRobin; return; }

            Entry fresh;
            fresh.file    = baseDir.getChildFile ((defaultPath + s.sample).replaceCharacter ('\\', '/'));
            fresh.rootKey = juce::jlimit (0, 127, s.root);
            fresh.loKey   = s.lo;
            fresh.hiKey   = s.hi;
            fresh.loVel   = s.loVel;
            fresh.hiVel   = s.hiVel;
            fresh.offsetFrames   = s.offset;
            fresh.releaseSeconds = s.rel;
            fresh.veltrack  = s.vt;
            fresh.volumeDb  = s.vol;
            fresh.groupVolumeDb = s.volGroup == kUnsetF ? 0.0f : s.volGroup;
            fresh.tuneCents = s.tune;
            fresh.transpose = s.transpose;
            fresh.group     = s.group;
            fresh.offBy     = s.offBy;
            fresh.loopStart = s.loopStart;
            fresh.loopEnd   = s.loopEnd;
            fresh.loopMode  = s.loopMode < 0 ? Entry::LoopUnset : s.loopMode;
            fresh.attackSeconds    = juce::jmax (0.0f, s.attack);
            fresh.velAttackSeconds = s.velAttack == kUnsetF ? 0.0f : s.velAttack;
            fresh.wavLoopAllowed   = true;
            // 12.5 dedupe: velocity is a zone dimension now. Drop a region only when an
            // earlier one covers it in KEY *and* VELOCITY (true duplicate/subset — zoneFor
            // is first-match, so it could never sound); distinct layers always survive.
            for (const auto& e : entries)
                if (e.loKey <= s.lo && e.hiKey >= s.hi && e.loVel <= s.loVel && e.hiVel >= s.hiVel)
                {
                    ++report.layered;
                    return;
                }
            entries.push_back (std::move (fresh));
        };

        // The file with its includes, comments stripped and macros replaced. A macro USED before
        // its #define keeps working (kits name their drum map anywhere): the main file's first
        // definitions are known from the start, the walk then redefines in order.
        sfzDetail::Macros macros;
        {
            juce::StringArray mainLines;
            mainLines.addLines (sfzFile.loadFileAsString());
            for (const auto& raw : mainLines)
            {
                juce::String name, value;
                if (sfzDetail::readDefine (raw.upToFirstOccurrenceOf ("//", false, false).trim(), name, value)
                    && macros.find (name) == macros.end())
                    macros[name] = value;
            }
        }
        juce::StringArray lines;
        juce::Array<juce::File> chain;
        sfzDetail::expand (sfzFile, baseDir, macros, lines, chain, report);
        if (report.error.isNotEmpty())
            return {};

        for (auto line : lines)
        {
            line = line.replace (">", "> ");   // split headers glued to their first opcode
            juce::StringArray tokens;
            tokens.addTokens (line, " \t", "");
            tokens.removeEmptyStrings();
            for (int i = 0; i < tokens.size(); ++i)
            {
                const auto& tok = tokens.getReference (i);
                if (tok.startsWithChar ('<'))
                {
                    flushRegion();
                    inControl = false;
                    ignoring  = false;
                    if (tok == "<region>")       inRegion = true;
                    else if (tok == "<group>")   { group = {}; headerScope = &group; }
                    else if (tok == "<master>")  { master = {}; group = {}; headerScope = &master; }
                    else if (tok == "<global>")  { global = {}; master = {}; group = {}; headerScope = &global; }
                    else if (tok == "<control>") inControl = true;
                    else                         ignoring = true;
                    continue;
                }
                if (ignoring || ! tok.contains ("="))
                    continue;
                const auto opcode = tok.upToFirstOccurrenceOf ("=", false, false).toLowerCase();
                auto value        = tok.fromFirstOccurrenceOf ("=", false, false);
                if (opcode == "sample" || opcode == "default_path")   // value may contain spaces
                    while (i + 1 < tokens.size() && ! tokens.getReference (i + 1).contains ("="))
                        value << " " << tokens.getReference (++i);

                if (inControl)
                {
                    if (opcode == "default_path")
                        defaultPath = value.endsWithChar ('/') || value.endsWithChar ('\\')
                                          || value.isEmpty() ? value : value + "/";
                    continue;   // no other <control> opcode is interpreted
                }

                Scope& s = inRegion ? region : *headerScope;
                auto note = [&s] (const juce::String& v)
                {
                    const int k = parseNoteToken (v);
                    if (k < 0) s.bad = true;   // typo ⇒ drop the region, never widen it
                    return k;
                };
                if      (opcode == "sample")          s.sample = value;
                else if (opcode == "lokey")           s.lo = note (value);
                else if (opcode == "hikey")           s.hi = note (value);
                else if (opcode == "pitch_keycenter") s.root = note (value);
                else if (opcode == "key")             s.lo = s.hi = s.root = note (value);
                else if (opcode == "lovel")           // velocity layer bounds (12.5: real zones)
                    s.loVel = juce::jlimit (0, 127, value.getIntValue());
                else if (opcode == "hivel")
                    s.hiVel = juce::jlimit (0, 127, value.getIntValue());
                else if (opcode == "offset")          // skip pre-attack junk the library trims
                    s.offset = juce::jmax (0, value.getIntValue());
                else if (opcode == "ampeg_release")   // note-off fade in seconds (Story 12.4);
                {                                     // ≤0 / garbage parses to 0 ⇒ treated as unset
                    const float v = value.getFloatValue();
                    if (v > 0.0f) s.rel = juce::jmin (v, 30.0f);
                }
                else if (opcode == "amp_veltrack")    // velocity→gain amount (12.5); negative
                    s.vt = juce::jlimit (0.0f, 100.0f, value.getFloatValue());   // tracking: unsupported
                else if (opcode == "volume")          // per-zone gain in dB (12.5: layer balancing) -
                {                                     // taken as the file writes it, no limit of ours
                    const float v = value.getFloatValue();          // (maintainer, 2026-12-31)
                    if (std::isfinite (v)) s.vol = v;
                }
                // READ but NOT APPLIED (12.9, decided without the maintainer's ear): the installed
                // drum kit carries up to -16 dB per drum here, and applying it would rebalance every
                // beat that plays it. Kept in the entry and in a resolved copy, said in the report.
                else if (opcode == "group_volume" || opcode == "master_volume" || opcode == "global_volume")
                {
                    const float v = value.getFloatValue();
                    s.volGroup = (s.volGroup == kUnsetF ? 0.0f : s.volGroup) + (std::isfinite (v) ? v : 0.0f);
                    ++report.notPlayed["the file's balance between its groups (group_volume / master_volume) is not applied"];
                }
                else if (opcode == "tune")            // per-zone cents (12.5: stretch tuning)
                    s.tune = juce::jlimit (-1200, 1200, value.getIntValue());
                else if (opcode == "transpose")       // 12.9: semitones (a round-robin take recorded a key away)
                    s.transpose = juce::jlimit (-48, 48, value.getIntValue());
                // Choke groups (12.7): group= names the group a region BELONGS to, off_by= the group
                // it SILENCES when it sounds. Every drum kit uses the pair for its hi-hats. 0 means
                // "none", which is also what unparsable input lands on — the same silent tolerance
                // the rest of this parser shows.
                else if (opcode == "group")
                    s.group = juce::jmax (0, value.getIntValue());
                else if (opcode == "off_by" || opcode == "offby")
                    s.offBy = juce::jmax (0, value.getIntValue());
                // 12.9: the sustain loop of a recording. loop_end is the LAST frame of the loop
                // (inclusive, as SFZ counts). Without loop_mode the points alone start nothing -
                // then the WAV's own loop (if it has one) decides, as SFZ players do.
                else if (opcode == "loop_start" || opcode == "loopstart")
                    s.loopStart = juce::jmax (0, value.getIntValue());
                else if (opcode == "loop_end" || opcode == "loopend")
                    s.loopEnd = juce::jmax (0, value.getIntValue());
                else if (opcode == "loop_mode" || opcode == "loopmode")
                {
                    const auto v = value.toLowerCase();
                    s.loopMode = (v == "loop_continuous" || v == "loop_sustain") ? Entry::LoopOn
                               : v == "one_shot"                                 ? Entry::LoopOneShot
                                                                                 : Entry::LoopOff;
                    if (v == "one_shot")
                        ++report.notPlayed["notes marked to ring out to their end stop at note-off (REL decides)"];
                }
                else if (opcode == "ampeg_attack")    // 12.9: fade-in in seconds (a looped file skips its own attack)
                    s.attack = juce::jlimit (0.0f, 10.0f, value.getFloatValue());
                else if (opcode == "ampeg_vel2attack")   // ... and what full velocity adds to it (usually the negative)
                    s.velAttack = juce::jlimit (-10.0f, 10.0f, value.getFloatValue());
                else if (opcode == "trigger")
                {
                    const auto v = value.toLowerCase();
                    if (v == "release" || v == "release_key" || v == "legato")
                        s.skip = 1;
                }
                else if (opcode == "seq_position")
                {
                    if (value.getIntValue() > 1 && s.skip == 0)
                        s.skip = 2;
                }
                else if (const auto loss = sfzDetail::lossOf (opcode); loss.isNotEmpty())
                    ++report.notPlayed[loss];
                // every other opcode: ignored by design
            }
        }
        flushRegion();
        return entries;
    }
}
