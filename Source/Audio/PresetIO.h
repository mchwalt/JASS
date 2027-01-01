#pragma once
#include <JuceHeader.h>
#include <array>
#include <map>
#include "Parameters.h"
#include "../Modules/ModuleRegistry.h"   // spec-driven nested read/write (writeState/readState)
#include "../DSP/ModMatrixCatalog.h"     // v9 "Slots": generated ParamName (the catalog is dependency-free by design)
#include "../DSP/StepSequencer.h"        // kMaxSteps — the Steps array length (48 since 16.2)
#include "PatternStore.h"                // AD-14: the PERC grid is content, read/written here via a hook
#include "DemoPresets.h"   // embedded shipped demo presets (juce_add_binary_data)
#include "Wavetables.h"    // embedded shipped example wavetables (juce_add_binary_data)
#include "Samples.h"       // embedded shipped SAMPLER examples (Story 12.1)

// Reads/writes JASS's ".jass" JSON preset format (nested-per-module). The C# compatibility
// (shared "%AppData%\Synthy" folder + ".synthy" extension) was dropped; migrateLegacyAppData()
// performs a one-time rebrand of any existing Synthy folder to JASS. Enum strings are still the
// canonical (no-space) names the old format used, so old presets keep loading after the rename.
namespace PresetIO
{
    inline const juce::StringArray kWaveform   { "Sine", "Sawtooth", "Square", "Triangle", "SuperSaw" };   // append-only (21.10)
    inline const juce::StringArray kMixMode    { "Additive", "RingMod", "FM" };
    inline const juce::StringArray kMixSrc     { "OSC 1", "OSC 2", "OSC 3" };   // Epic 5 - legacy flat loader only; the current SRC list (with WAVETABLE, 21.14) lives in CrossModSpecs.h
    inline const juce::StringArray kFilterType { "Off", "Lowpass", "Highpass" };
    inline const juce::StringArray kDistortion { "Off", "SoftClip", "HardClip", "Foldback" };
    inline const juce::StringArray kLfoWave    { "Sine", "Triangle", "Square", "Sawtooth", "SampleHold", "OneShot" };   // append-only
    // Persisted target names — generated from the single source (ModTargets.h). Index == LFOTarget.
    inline const juce::StringArray kLfoTarget = [] { juce::StringArray a;
        for (int i = 0; i < ModTargets::kCount; ++i) a.add (ModTargets::persist (i)); return a; }();
    inline const juce::StringArray kNoiseType  { "Off", "White", "Pink", "Brown", "Blue" };
    inline const juce::StringArray kSubWave     { "Sine", "Square" };
    inline const juce::StringArray kArpMode     { "Up", "Down", "UpDown", "Random" };
    inline const juce::StringArray kPhaserType  { "Phaser", "Flanger" };   // Feature 2 (append-only; C# ignores)
    inline const juce::StringArray kGlideMode   { "Mono", "Poly" };        // Feature 4 (append-only; C# ignores)
    inline constexpr const char* kModSourceNames[] { "LFO1", "Envelope", "Velocity", "LFO2", "LFO3", "LFO4", "ChaosX", "ChaosY", "ModWheel" };   // Epic 8 (append-only; == ModSource)
    static_assert (std::size (kModSourceNames) == (size_t) ModMatrixConfig::kNumSources, "kModSource must list every ModSource");
    inline const juce::StringArray kModSource   (kModSourceNames, (int) std::size (kModSourceNames));
    // Mod-matrix MODULE names — generated from the single source (ModMatrixCatalog.h). Index == ModDest.
    inline const juce::StringArray kModModule = [] { juce::StringArray a;
        for (int i = 0; i < ModDest::kNumModules; ++i) a.add (ModDest::moduleLabel (i)); return a; }();
    // kLfoTarget (above) is still used to READ the legacy v4 "SlotNTarget" strings during migration.

    // Bumped to 2 in the layout era (Story 4.3: RackLayout added). Loading is version-tolerant:
    // applyVar always factory-resets first, so older files (v1 / no version) load safely and
    // missing fields fall back to factory. The number is for future *value* migrations.
    constexpr int kFormatVersion = 12;  // v12 (Story 21.8, 2026-11-23) = STEP SEQ and ARP are patch
                                        //       modules: "StepSeq" (with its "Steps" and "LatchRoot")
                                        //       and "Arp" move from "Instrument" into "LayerA" /
                                        //       "LayerB"; their TARGET is gone. A v11 file's
                                        //       "Instrument.StepSeq" / ".Arp" is read into the layer(s)
                                        //       its "LayerTarget" named (Auto / A: layer A).
                                        // v11 (AD-16, 2026-11-16) = grouped by layer: "Instrument",
                                        //       "LayerA", "LayerB" (maintainer: "das .jass-Format um eine
                                        //       Gruppierung nach Layer aufbohren"). v10 kept everything
                                        //       but layer B on the root; readers take both.
                                        // v10 = every field is ALWAYS written, defaults included
                                        //       (maintainer 2026-08-29: "beim Lesen kenne ich die
                                        //       Defaults nicht" — a terse file is only terse for the
                                        //       writer). Readers still accept omissions (missing ⇒
                                        //       default), only the writer stopped producing them.
                                        // v9 = PERC lanes and MOD MATRIX routings become arrays
                                        //      ("Lanes" / "Slots" — structure only, values unchanged;
                                        //      same cure the v7 STEP SEQ "Steps" array applied).
                                        // v8 = step objects gain "Gate" (5..100 %, "TIE", "SLIDE"; 15.7).
                                        // v7 = StepSeq steps as an ARRAY of note objects + accent (15.2).
                                        // v6 = MOD MATRIX modules + params sorted A→Z (param INT remapped).
                                        // v5 = MOD MATRIX DEST split into MODULE + PARAM (per-OSC targets).
                                        // v4 = LFO built-in target folded into matrix slots.
                                        // v3 = nested-per-module. v<3 = flat (legacy).

    // Where the JASS folder lives: the user's roaming AppData - or a test root (Story 9.6).
    // JASS_Render --selftest sets one ONCE, before the first processor exists (the sample and
    // wavetable stores are process statics that fill from here), so a selftest run reads and writes
    // a folder of its own and leaves the player's presets, settings and LiveState alone. Nothing
    // else may set it: the app, a render and the VST3 always use the real folder.
    inline juce::File& appDataRootForTest()
    {
        static juce::File root;
        return root;
    }

    inline juce::File appDataRoot()
    {
        const auto& test = appDataRootForTest();
        return test != juce::File() ? test
                                    : juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory);
    }

    // App-data root: %AppData%\Roaming\JASS (renamed from "Synthy" after the C# break).
    inline juce::File jassFolder()
    {
        auto dir = appDataRoot().getChildFile("JASS");
        dir.createDirectory();
        return dir;
    }

    // One-time rebrand: move a legacy %AppData%\Synthy tree to %AppData%\JASS, renaming every
    // *.synthy to *.jass (LiveState, presets, backups, sub-folders). Runs ONLY when JASS does
    // not exist yet and Synthy does. MUST be called first at startup, before any jassFolder()
    // use (jassFolder() creates the dir, which would suppress the migration). The old folder is
    // left untouched as a safety copy.
    inline void migrateLegacyAppData()
    {
        auto root   = appDataRoot();   // the same root as jassFolder(): a test root has no Synthy folder
        auto oldDir = root.getChildFile("Synthy");
        auto newDir = root.getChildFile("JASS");
        if (newDir.exists() || ! oldDir.isDirectory())
            return;   // already on JASS, or nothing to migrate

        newDir.createDirectory();
        std::function<void(const juce::File&, const juce::File&)> copyTree =
            [&] (const juce::File& src, const juce::File& dst)
        {
            for (const auto& child : src.findChildFiles(juce::File::findFilesAndDirectories, false))
            {
                if (child.isDirectory())
                {
                    auto sub = dst.getChildFile(child.getFileName());
                    sub.createDirectory();
                    copyTree(child, sub);
                }
                else
                {
                    auto name = child.hasFileExtension("synthy")
                                    ? child.getFileNameWithoutExtension() + ".jass"
                                    : child.getFileName();
                    child.copyFileTo(dst.getChildFile(name));
                }
            }
        };
        copyTree(oldDir, newDir);
    }

    // Named presets folder: %AppData%\Roaming\JASS\Presets.
    inline juce::File presetsFolder()
    {
        auto dir = jassFolder().getChildFile("Presets");
        dir.createDirectory();
        return dir;
    }

    // Live state: auto-loaded on start, auto-saved on change — carries the working patch across
    // launches (also used for A/B). %AppData%\Roaming\JASS\LiveState.jass.
    inline juce::File liveStateFile()
    {
        return jassFolder().getChildFile("LiveState.jass");
    }

    // ---- Preset quick-access bank (F1..F12) --------------------------------------------------
    // The 12 slot->preset assignments are a GLOBAL app setting (like the UI language / 3D-title
    // toggle), NOT part of any preset — so they live in their own tiny JSON file, independent of
    // the loaded patch. Each slot stores a preset NAME (without extension); the loader resolves it
    // to presetsFolder()/<name>.jass at trigger time (robust if the folder moves). Empty = unassigned.
    inline constexpr int kNumPresetSlots = 12;

    // %AppData%\Roaming\JASS\PresetBanks.json
    inline juce::File presetBanksFile()
    {
        return jassFolder().getChildFile("PresetBanks.json");
    }

    // Factory-default bank: the four shipped demo presets pre-assigned to F1..F4 (rest empty).
    // RESET restores this and first run seeds it. Names MUST match the DemoPresets/*.jass basenames
    // (they are seeded into the Presets folder on first run by seedDemoPresets).
    inline std::array<juce::String, kNumPresetSlots> defaultPresetBank()
    {
        std::array<juce::String, kNumPresetSlots> slots;   // default-constructed (empty strings)
        slots[0] = "Matrix Demo";
        slots[1] = "Matrix Demo 2";
        slots[2] = "FX Motion";
        slots[3] = "Helikopter";
        slots[4] = "Matrix Showcase";   // full MOD MATRIX demo (per-OSC + full coverage + 8 slots)
        slots[5] = "Kopfkino";          // Kunstkopf/ROOM showcase (Story 10.4): plucks circling the head
        slots[6] = "Sampler Demo";      // SAMPLER showcase (Story 12.1, user-authored)
        slots[7] = "GrandPiano";        // the plain instrument: SplendidPiano set, nothing else on
        slots[8] = "Grain Cloud";       // 17.1: GRAIN on the EPiano set, CHAOS X → POS, LFO → PITCH centre, QUANT Major
        // F10 is deliberately EMPTY. F9 and F10 held `DAF Bass` and `Drum Pattern`, the two
        // presets that introduced the STEP SEQ — both retired 2026-08-11: `DAF Beat` plays the same
        // bass figure with PERC underneath it, which is the better demonstration of either, and a
        // drum map driven through the STEP SEQ was the workaround PERC replaced. F9 was taken by
        // `Grain Cloud` on 2026-09-21; F10 by `SuperSawDemo` on 2026-12-04, by its DUAL version on
        // 2026-12-26 (maintainer) - `SuperSawDemo` still ships, it is just not on a key.
        slots[9]  = "SuperSawDemo DUAL";   // 21.2: two SuperSaws an octave apart over a sine sub, wide by OSC DUAL in Stereo-Pan
        slots[10] = "DAF Beat";         // 16.1: the bass figure with PERC underneath it
        slots[11] = "Los Ninos";        // Liaisons Dangereuses: 24-step polymetric bass over 4/4 PERC
        return slots;
    }

    // Load the 12 slot assignments. Missing file => factory default (demos on F1..F4); an existing
    // file is honoured as-is (a short array leaves the rest empty).
    inline std::array<juce::String, kNumPresetSlots> loadPresetBanks()
    {
        if (! presetBanksFile().existsAsFile())
            return defaultPresetBank();   // first run: pre-assign the demo presets

        std::array<juce::String, kNumPresetSlots> slots;   // default-constructed (empty strings)
        auto v = juce::JSON::parse(presetBanksFile().loadFileAsString());
        if (auto* arr = v.getArray())
            for (int i = 0; i < juce::jmin((int) arr->size(), kNumPresetSlots); ++i)
                slots[(size_t) i] = (*arr)[i].toString();
        return slots;
    }

    // Story 2.5 (JASS_Render --dump-rack): while set, nothing here writes a settings file - the tool
    // builds the editor to read its descriptors and must leave the player's AppData as it found it.
    inline bool& writesSuspended() { static bool suspended = false; return suspended; }

    // While set, loading an old-format file keeps no copy in PresetsBackup. For JASS_Render --selftest:
    // its old-format files are temp files, and every run used to leave three copies in the player's folder.
    inline bool& backupsSuspended() { static bool suspended = false; return suspended; }

    // Persist the 12 slot assignments as a JSON array of strings.
    inline void savePresetBanks(const std::array<juce::String, kNumPresetSlots>& slots)
    {
        if (writesSuspended()) return;
        juce::Array<juce::var> arr;
        for (const auto& s : slots)
            arr.add(s);
        presetBanksFile().replaceWithText(juce::JSON::toString(juce::var(arr), false));
    }

    // First-run seeding: write each SHIPPED demo preset (embedded from DemoPresets/*.jass via
    // juce_add_binary_data) into the user's Presets folder if it isn't already there. Idempotent —
    // an existing file (incl. one the user edited) is never overwritten. Call once at startup.
    inline void seedDemoPresets()
    {
        auto dir = presetsFolder();
        for (int i = 0; i < DemoPresets::namedResourceListSize; ++i)
        {
            int size = 0;
            const char* data = DemoPresets::getNamedResource(DemoPresets::namedResourceList[i], size);
            if (data == nullptr || size <= 0)
                continue;
            auto dest = dir.getChildFile(DemoPresets::getNamedResourceOriginalFilename(DemoPresets::namedResourceList[i]));
            if (! dest.existsAsFile())
                dest.replaceWithData(data, (size_t) size);
        }
    }

    // Example wavetables live in %AppData%\Roaming\JASS\Wavetables — the LOAD WAV dialog opens here.
    inline juce::File wavetablesFolder()
    {
        auto dir = jassFolder().getChildFile("Wavetables");
        dir.createDirectory();
        return dir;
    }

    // SAMPLER user samples (Story 12.1): LOAD copies files here so presets can re-resolve them by
    // name across sessions ("Sampler.File").
    inline juce::File samplesFolder()
    {
        auto dir = jassFolder().getChildFile("Samples");
        dir.createDirectory();
        return dir;
    }

    // %AppData%\Roaming\JASS\Settings.json — small UI preferences that belong to the INSTALLATION,
    // not to any preset: today only the folder each file chooser last visited. Flat string map;
    // a missing file or key reads as empty. Kept separate from PresetBanks.json so neither file
    // has to learn the other's shape.
    inline juce::File settingsFile()
    {
        return jassFolder().getChildFile("Settings.json");
    }

    inline juce::String getSetting(const juce::String& key)
    {
        if (! settingsFile().existsAsFile()) return {};
        auto v = juce::JSON::parse(settingsFile().loadFileAsString());
        if (auto* obj = v.getDynamicObject())
            return obj->getProperty(key).toString();
        return {};
    }

    // 22.23: the key is in the file at all (an empty value counts) - tells an older build's file apart.
    inline bool hasSetting(const juce::String& key)
    {
        if (! settingsFile().existsAsFile()) return false;
        auto v = juce::JSON::parse(settingsFile().loadFileAsString());
        auto* obj = v.getDynamicObject();
        return obj != nullptr && obj->hasProperty(key);
    }

    inline void setSetting(const juce::String& key, const juce::String& value)
    {
        if (writesSuspended()) return;
        juce::var v;
        if (settingsFile().existsAsFile())
        {
            const auto text = settingsFile().loadFileAsString();
            v = juce::JSON::parse(text);
            // Story 7.9: a file that is there and does not parse is left alone. It used to be
            // replaced by a fresh object - one slip of a hand in the file (a decimal comma) cost
            // every other key at the next write, the keyboards among them.
            if (v.getDynamicObject() == nullptr && text.trim().isNotEmpty())
                return;
        }
        if (v.getDynamicObject() == nullptr)
            v = juce::var(new juce::DynamicObject());
        v.getDynamicObject()->setProperty(key, value);
        settingsFile().replaceWithText(juce::JSON::toString(v, false));
    }

    // Story 22.20: a key that is no longer read (22.19's "LayerBChannel", 22.1's "ControllerProfile")
    // leaves the file on the next write of the keyboards. Missing file or key: nothing to do.
    inline void removeSetting(const juce::String& key)
    {
        if (writesSuspended() || ! settingsFile().existsAsFile()) return;
        auto v = juce::JSON::parse(settingsFile().loadFileAsString());
        auto* obj = v.getDynamicObject();
        if (obj == nullptr || ! obj->hasProperty(key)) return;
        obj->removeProperty(key);
        settingsFile().replaceWithText(juce::JSON::toString(v, false));
    }

    // %AppData%\Roaming\JASS\RackLayout.json — the player's DEFAULT rack, grouped by zone:
    // {"ZONE": [{id, vis, alignR}, …], …} in rack order, one module per line, the array order
    // being the position — the same shape a preset's "RackLayout" field has (the flat
    // {id, zone, pos, vis, alignR} array from before 2026-10-03 still loads). "Reset
    // layout" and the zone ↺ restore THIS; a preset's own layout overrides it while that preset
    // is loaded. Seeded on first run from the descriptor defaults, then edited by hand or via
    // "Save as default" in the MODULES panel — which modules the stock rack shows must never
    // need a compiler (maintainer 2026-10-03). Missing file ⇒ empty var (caller seeds it).
    inline juce::File rackLayoutFile()
    {
        return jassFolder().getChildFile("RackLayout.json");
    }

    inline juce::var loadRackLayout()
    {
        if (! rackLayoutFile().existsAsFile()) return {};
        return juce::JSON::parse(rackLayoutFile().loadFileAsString());
    }

    // One module per line, its attributes comma-separated (maintainer 2026-10-03): JUCE's pretty
    // printer gives every attribute a line of its own, which made 38 modules a 266-line scroll.
    // Valid JSON throughout, so loading stays a plain JSON::parse.
    inline juce::String rackLayoutText(const juce::var& layout)
    {
        auto* obj = layout.getDynamicObject();
        if (obj == nullptr)
            return juce::JSON::toString(layout, false);   // legacy array shape: pretty-printed
        juce::String s("{\n");
        bool firstZone = true;
        for (const auto& zone : obj->getProperties())
        {
            if (! firstZone) s << ",\n";
            firstZone = false;
            s << "  " << juce::JSON::toString(juce::var(zone.name.toString()), true) << ": [";
            if (auto* arr = zone.value.getArray(); arr != nullptr && ! arr->isEmpty())
            {
                s << "\n";
                for (int i = 0; i < arr->size(); ++i)
                    s << "    " << juce::JSON::toString(arr->getReference(i), true)
                      << (i + 1 < arr->size() ? ",\n" : "\n");
                s << "  ";
            }
            s << "]";
        }
        s << "\n}\n";
        return s;
    }

    inline void saveRackLayout(const juce::var& layout)
    {
        if (writesSuspended()) return;
        rackLayoutFile().replaceWithText(rackLayoutText(layout));   // hand-editable
    }

    // The folder a file chooser opens in: where the SAME chooser (by key) last picked something,
    // or `fallback` on the first run / when that folder has gone. The dialogs used to open in the
    // AppData folder every time, so loading three files from D:\Samples meant navigating there
    // three times (maintainer 2026-10-02). JUCE passes an explicit start folder straight to the
    // native dialog, which then ignores Windows' own recent-folder memory — hence our own.
    inline juce::File lastChooserFolder(const juce::String& key, const juce::File& fallback)
    {
        if (key.isNotEmpty())
            if (auto dir = juce::File(getSetting("chooser." + key)); dir.isDirectory())
                return dir;
        return fallback;
    }

    inline void rememberChooserFolder(const juce::String& key, const juce::File& dir)
    {
        if (key.isNotEmpty() && dir.isDirectory())
            setSetting("chooser." + key, dir.getFullPathName());
    }

    // The way back to the default folder (maintainer 2026-12-27): Shift + click on a file button
    // opens its dialog in the default folder once (the callers ask `chooserWantsDefault`), and
    // Shift + reset of the module forgets what its dialogs remembered.
    inline void forgetChooserFolder(const juce::String& key)
    {
        if (key.isNotEmpty())
            removeSetting("chooser." + key);
    }

    inline bool chooserWantsDefault()
    {
        return juce::ModifierKeys::currentModifiers.isShiftDown();
    }

    // The remember-keys of the MIDI dialogs, which the instrument opens for STEP SEQ and PERC: the
    // modules name them in `ModuleDescriptor::chooserKeys`, the editor opens the dialogs with them.
    constexpr const char* kStepSeqMidiChooserKey = "stepseqMidi";
    constexpr const char* kPercMidiChooserKey    = "percMidi";

    // Figures and beats as .mid: %AppData%\Roaming\JASS\MIDI, where both MIDI dialogs open first.
    inline juce::File midiFolder()
    {
        auto dir = jassFolder().getChildFile("MIDI");
        dir.createDirectory();
        return dir;
    }

    // First-run seeding of the shipped SAMPLER examples (embedded from Samples/*.wav + *.sfz)
    // into %AppData%\JASS\Samples. Same idempotent pattern as seedWavetables below.
    // "<Folder>__<File>" names (Story 12.2 example sets) seed into a SUBFOLDER — binary-data
    // resources are flat, so the multisample folder structure is encoded in the filename.
    // Story 12.12: each shipped file is written ONCE per installation (Settings.json
    // 'SamplesSeeded' remembers which) and then left alone - a player who moves the shipped Organ
    // into a group, or deletes it, does not find it back in the root at the next start.
    inline void seedSamples()
    {
        auto dir = samplesFolder();
        juce::StringArray seeded;
        seeded.addTokens (getSetting ("SamplesSeeded"), "|", "");
        const int before = seeded.size();
        // An installation from before 12.12 has its shipped sets already - perhaps sorted into
        // groups since, perhaps deleted. Nothing is written there: every file counts as seeded.
        const bool olderInstallation = ! hasSetting ("SamplesSeeded")
                                    && dir.getNumberOfChildFiles (juce::File::findFilesAndDirectories) > 0;
        for (int i = 0; i < Samples::namedResourceListSize; ++i)
        {
            int size = 0;
            const char* data = Samples::getNamedResource(Samples::namedResourceList[i], size);
            if (data == nullptr || size <= 0) continue;
            juce::String name = Samples::getNamedResourceOriginalFilename(Samples::namedResourceList[i]);
            if (seeded.contains (name)) continue;
            seeded.add (name);
            if (olderInstallation) continue;
            auto target = dir;
            if (name.contains("__"))
            {
                target = dir.getChildFile(name.upToFirstOccurrenceOf("__", false, false));
                target.createDirectory();
                name = name.fromFirstOccurrenceOf("__", false, false);
            }
            auto file = target.getChildFile(name);
            if (! file.existsAsFile())
                file.replaceWithData(data, (size_t) size);
        }
        if (seeded.size() != before)
            setSetting ("SamplesSeeded", seeded.joinIntoString ("|"));
    }

    // Load a subfolder of the Samples folder as ONE mapped set (Story 12.2): a contained .sfz
    // wins (imported mapping); otherwise the folder naming convention applies. Message thread.
    inline int loadSampleSetFolder(const juce::File& dir, juce::String* error = nullptr,
                                   const std::function<bool()>& shouldAbort = {})
    {
        auto sfzs = dir.findChildFiles(juce::File::findFiles, false, "*.sfz");
        if (! sfzs.isEmpty())
        {
            sfzs.sort();
            return SampleBankStore::instance().loadSfz(sfzs.getReference(0), error, shouldAbort);
        }
        return SampleBankStore::instance().loadFolder(dir, error, shouldAbort);
    }

    // ── Story 12.12: the library has groups ─────────────────────────────────────────────────
    // What the Samples folder holds, read from the directory listing alone - nothing is decoded,
    // so a set that fails to load is still a set. The rule, for a folder:
    //   1. an .sfz directly inside            -> ONE set (the first .sfz A to Z; subfolders unread)
    //   2. else its audio is a multisample by name (SampleMapping::isMultisampleListing) -> ONE set
    //   3. else it is a GROUP: every audio file in it is a single sample of the group, every
    //      subfolder that is a set by 1 or 2 a set of the group. One level - no group in a group.
    // The root is the group without a name. A set is found by its NAME wherever it lies; a name
    // that comes twice gets an appendix, 'Horns (2)' (maintainer 2026-12-29), in this fixed order:
    // root files, root sets, then the groups A to Z, in each files before sets. The appendix is a
    // POSITION, not an identity: moving or deleting the first 'Horns' renumbers the other.
    struct LibraryEntry
    {
        enum class Kind { Single, Folder, Sfz };
        Kind kind = Kind::Single;
        juce::File source;       // the audio file, the folder, or the .sfz
        juce::String ownName;    // as on disk: the file's stem, the folder's name, the .sfz's stem
        juce::String name;       // as the library has it - ownName, or 'ownName (2)'
        juce::String group;      // '' = the root
    };

    // Rule 1 / 2 for one folder. `entry` gets kind, source and ownName.
    inline bool readSetFolder (const juce::File& dir, LibraryEntry& entry)
    {
        auto sfzs = dir.findChildFiles (juce::File::findFiles, false, "*.sfz");
        if (! sfzs.isEmpty())
        {
            sfzs.sort();
            entry.kind = LibraryEntry::Kind::Sfz;
            entry.source = sfzs.getReference (0);
            entry.ownName = entry.source.getFileNameWithoutExtension();
            return true;
        }
        if (! SampleMapping::isMultisampleListing (dir.findChildFiles (juce::File::findFiles, false, SampleMapping::kAudioWildcard)))
            return false;
        entry.kind = LibraryEntry::Kind::Folder;
        entry.source = dir;
        entry.ownName = dir.getFileName();
        return true;
    }

    // The whole library under `root`, in the naming order. `notes`: what a player should know
    // (a name that comes twice, a folder that is read as nothing), one line each.
    inline std::vector<LibraryEntry> listLibrary (const juce::File& root, juce::StringArray* notes = nullptr)
    {
        std::vector<LibraryEntry> all;
        auto say = [notes] (const juce::String& line) { if (notes != nullptr) notes->add (line); };
        auto singles = [&all] (const juce::File& dir, const juce::String& group)
        {
            auto files = dir.findChildFiles (juce::File::findFiles, false, SampleMapping::kAudioWildcard);
            files.sort();
            for (const auto& f : files)
                all.push_back ({ LibraryEntry::Kind::Single, f, f.getFileNameWithoutExtension(), {}, group });
            return files.size();
        };
        singles (root, {});
        auto dirs = root.findChildFiles (juce::File::findDirectories, false);
        dirs.sort();
        juce::Array<juce::File> groups;
        for (const auto& d : dirs)
        {
            LibraryEntry e;
            if (readSetFolder (d, e)) all.push_back (e);
            else                      groups.add (d);
        }
        for (const auto& g : groups)
        {
            const auto name = g.getFileName();
            int found = singles (g, name);
            auto subs = g.findChildFiles (juce::File::findDirectories, false);
            subs.sort();
            for (const auto& d : subs)
            {
                LibraryEntry e;
                e.group = name;
                if (readSetFolder (d, e)) { all.push_back (e); ++found; }
                else say ("'" + name + "/" + d.getFileName() + "' is not read - a folder inside a group has to be one instrument (an .sfz, or note-named files)");
            }
            if (found == 0)
                say ("'" + name + "' holds nothing to play");
        }

        // Names: a name on disk is taken as it is, first come first; a later one of the same name
        // gets the lowest appendix that no name on disk and no earlier appendix carries.
        juce::StringArray onDisk, used;
        for (const auto& e : all) onDisk.add (e.ownName);
        for (auto& e : all)
        {
            e.name = e.ownName;
            for (int n = 2; used.contains (e.name, true); ++n)
            {
                const auto candidate = e.ownName + " (" + juce::String (n) + ")";
                if (! onDisk.contains (candidate, true) && ! used.contains (candidate, true))
                    e.name = candidate;
            }
            used.add (e.name);
            if (e.name != e.ownName)
                say ("'" + e.ownName + "' comes more than once - " + e.source.getRelativePathFrom (root).replaceCharacter ('\\', '/')
                     + " is listed as '" + e.name + "'");
        }
        return all;
    }

    inline int loadLibraryEntry (const LibraryEntry& e, juce::String* error = nullptr,
                                 const std::function<bool()>& shouldAbort = {})
    {
        auto& store = SampleBankStore::instance();
        const SampleBankStore::Place place { e.name, e.group };
        switch (e.kind)
        {
            case LibraryEntry::Kind::Single: return store.loadFile (e.source, error, place);
            case LibraryEntry::Kind::Sfz:    return store.loadSfz (e.source, error, shouldAbort, place);
            case LibraryEntry::Kind::Folder: break;
        }
        return store.loadFolder (e.source, error, shouldAbort, place);
    }

    // The ONE look-up of a set by name in the installed library (both restore paths use it): the
    // same listing the scan reads, so a set in a group and a 'Horns (2)' are found before the
    // scan has reached them.
    inline bool locateSet (const juce::String& name, LibraryEntry& found, const juce::File& root = samplesFolder())
    {
        for (const auto& e : listLibrary (root))
            if (e.name.equalsIgnoreCase (name)) { found = e; return true; }
        return false;
    }

    // Import a user-chosen SAMPLER source (Story 12.2): copies it into %AppData%\JASS\Samples
    // first (preset portability — presets reference sets by NAME), then loads it. Handles all
    // three source kinds; returns the set index or -1. Copy failures fall back to loading in
    // place (exotic paths still play, they just won't survive into other sessions' presets).
    //   · audio file       → Samples\<name>.<ext>            (12.1 behaviour, unchanged)
    //   · folder           → Samples\<folder>\ (audio + any .sfz, flat)
    //   · .sfz             → Samples\<sfzname>\ (the .sfz + its referenced samples; a file that is
    //                        not self-contained is written resolved - copySfzResolved, 12.9)
    // Copy an .sfz plus its referenced samples into `dest`, preserving the sfz's relative
    // paths. Paths escaping the sfz's tree (`..`, absolute, other drive) are skipped — that set
    // still plays from RAM this session, it just won't survive into future sessions.
    // Story 12.9: an .sfz that is NOT self-contained - it includes other files, or its samples
    // lie outside its own folder, which is how every big library is laid out - cannot be copied
    // as it is: the copy would point at nothing. It is written RESOLVED instead: one region per
    // mapped key with exactly the opcodes JASS reads, its samples beside it under samples/. The
    // original's leading comment lines (the library's credit and licence) travel along.
    inline bool sfzNeedsResolving(const juce::File& sfz, const std::vector<SampleMapping::Entry>& entries,
                                  const SampleMapping::SfzReport& report)
    {
        if (report.usedInclude)
            return true;
        for (const auto& e : entries)
        {
            const auto rel = e.file.getRelativePathFrom(sfz.getParentDirectory());
            if (rel.startsWith("..") || juce::File::isAbsolutePath(rel))
                return true;
        }
        return false;
    }

    inline void copySfzResolved(const juce::File& sfz, const std::vector<SampleMapping::Entry>& entries,
                                const juce::File& dest)
    {
        auto destSfz = dest.getChildFile(sfz.getFileName());
        if (destSfz.existsAsFile())
            return;   // installed before: the library keeps what it has
        dest.createDirectory();
        using E = SampleMapping::Entry;
        juce::String text;
        {
            juce::StringArray head;
            head.addLines(sfz.loadFileAsString());
            for (const auto& l : head)
            {
                if (! l.trim().startsWith("//") && l.trim().isNotEmpty())
                    break;
                text << l << "\n";
            }
        }
        text << "// Written by JASS from \"" << sfz.getFileName() << "\": includes and macros resolved, the opcodes JASS plays.\n\n";
        std::map<juce::String, juce::String> placed;   // source path -> path below dest
        juce::StringArray taken;
        for (const auto& e : entries)
        {
            auto& rel = placed[e.file.getFullPathName()];
            if (rel.isEmpty())
            {
                juce::String name = e.file.getFileName();
                for (int n = 2; taken.contains(name, true); ++n)   // two folders, one file name
                    name = e.file.getFileNameWithoutExtension() + " " + juce::String(n) + e.file.getFileExtension();
                taken.add(name);
                rel = "samples/" + name;
                auto d = dest.getChildFile(rel);
                d.getParentDirectory().createDirectory();
                if (! d.existsAsFile())
                    e.file.copyFileTo(d);
            }
            text << "<region> sample=" << rel
                 << " lokey=" << e.loKey << " hikey=" << e.hiKey << " pitch_keycenter=" << e.rootKey
                 << " lovel=" << e.loVel << " hivel=" << e.hiVel
                 << " amp_veltrack=" << juce::String(e.veltrack, 1);
            if (e.volumeDb != 0.0f)        text << " volume=" << juce::String(e.volumeDb, 2);
            if (e.groupVolumeDb != 0.0f)   text << " group_volume=" << juce::String(e.groupVolumeDb, 2);
            if (e.tuneCents != 0)          text << " tune=" << e.tuneCents;
            if (e.transpose != 0)          text << " transpose=" << e.transpose;
            if (e.offsetFrames > 0)        text << " offset=" << e.offsetFrames;
            if (e.releaseSeconds > 0.0f)   text << " ampeg_release=" << juce::String(e.releaseSeconds, 3);
            if (e.attackSeconds > 0.0f)    text << " ampeg_attack=" << juce::String(e.attackSeconds, 3);
            if (e.velAttackSeconds != 0.0f) text << " ampeg_vel2attack=" << juce::String(e.velAttackSeconds, 3);
            if (e.group != 0)              text << " group=" << e.group;
            if (e.offBy != 0)              text << " off_by=" << e.offBy;
            if (e.loopMode != E::LoopUnset)
                text << " loop_mode=" << (e.loopMode == E::LoopOn ? "loop_continuous" : e.loopMode == E::LoopOneShot ? "one_shot" : "no_loop");
            if (e.loopStart >= 0)          text << " loop_start=" << e.loopStart;
            if (e.loopEnd >= 0)            text << " loop_end=" << e.loopEnd;
            text << "\n";
        }
        destSfz.replaceWithText(text, false, false, "\n");
    }

    inline void copySfzPortable(const juce::File& sfz, const juce::File& dest)
    {
        SampleMapping::SfzReport report;
        const auto entries = SampleMapping::entriesFromSfz(sfz, &report);
        if (sfzNeedsResolving(sfz, entries, report))
        {
            copySfzResolved(sfz, entries, dest);
            return;
        }
        dest.createDirectory();
        auto destSfz = dest.getChildFile(sfz.getFileName());
        if (! destSfz.existsAsFile())
            sfz.copyFileTo(destSfz);
        for (const auto& e : entries)
        {
            auto rel = e.file.getRelativePathFrom(sfz.getParentDirectory());
            if (rel.startsWith("..") || juce::File::isAbsolutePath(rel)) continue;
            auto d = dest.getChildFile(rel);
            d.getParentDirectory().createDirectory();
            if (! d.existsAsFile())
                e.file.copyFileTo(d);
        }
    }

    inline int importSamplerSource(const juce::File& src, juce::String* error = nullptr)
    {
        auto& store = SampleBankStore::instance();
        // All branches: LOAD FIRST, COPY ONLY ON SUCCESS (review 2026-08-04: now including the
        // single-file branch). The audio lives in RAM once loaded — the AppData copy exists
        // purely so future sessions can re-resolve the set by name, so a REJECTED source must
        // not leave a dead copy behind (it would silently fail at every preload from then on).
        // Copy failures are non-fatal: the set still plays this session.
        // 12.12: a source INSIDE the library is loaded where it lies - copying it would put a
        // second set of its name into the root. A group folder is not an instrument.
        if (src.isAChildOf (samplesFolder()))
        {
            const auto listing = listLibrary (samplesFolder());
            for (const auto& e : listing)
                if (e.source == src || (e.kind == LibraryEntry::Kind::Sfz && e.source.getParentDirectory() == src))
                    return loadLibraryEntry (e, error);
            if (src.isDirectory() && src.getParentDirectory() == samplesFolder())
            {
                if (error) *error = "this is a group of the sample library - choose ONE instrument in it";
                return -1;
            }
        }
        if (src.isDirectory())
        {
            if (src == samplesFolder())
            {   // review 2026-08-04: confirming the chooser at its start location would import
                // the whole library root as a set named "Samples" (+ a recursive self-copy)
                if (error) *error = "this IS the JASS sample library folder - choose a folder "
                                    "that contains ONE instrument (or a subfolder in here)";
                return -1;
            }
            const int idx = loadSampleSetFolder(src, error);
            if (idx < 0) return -1;
            auto dest = samplesFolder().getChildFile(src.getFileName());
            auto sfzs = src.findChildFiles(juce::File::findFiles, false, "*.sfz");
            if (! sfzs.isEmpty())
            {   // mapped via the contained .sfz — its samples may live in SUBFOLDERS, which a
                // flat copy would lose (dead AppData folder, review 2026-08-04)
                sfzs.sort();
                copySfzPortable(sfzs.getReference(0), dest);
            }
            else
            {
                dest.createDirectory();
                for (auto& f : src.findChildFiles(juce::File::findFiles, false, SampleMapping::kAudioWildcard))
                {
                    auto d = dest.getChildFile(f.getFileName());
                    if (! d.existsAsFile())
                        f.copyFileTo(d);
                }
            }
            return idx;
        }
        if (src.hasFileExtension("sfz"))
        {
            const int idx = store.loadSfz(src, error);
            if (idx < 0) return -1;
            copySfzPortable(src, samplesFolder().getChildFile(src.getFileNameWithoutExtension()));
            return idx;
        }
        const int idx = store.loadFile(src, error);   // single audio file (12.1)
        if (idx < 0) return -1;
        auto dest = samplesFolder().getChildFile(src.getFileName());
        if (! dest.existsAsFile())
            src.copyFileTo(dest);
        return idx;
    }

    // Pre-load every sample from the Samples folder into the store at startup (message thread),
    // so the SET combo is populated without a manual LOAD. Alphabetical => deterministic indices
    // (stable preset SET references as long as the folder is stable); bounded by the store caps.
    // Single files first (12.1 indices stay put), then subfolders = multisample sets (12.2).
    // Installed by the processor (12.6): "this preset wants the set named X". Loading it is the
    // background loader's job — applyVar must never decode a set on the message thread. Left
    // empty where no loader exists (plugin build), in which case applyVar loads synchronously.
    // `targetParamId` says WHICH selector the set belongs to once it lands: the SAMPLER's SET, or
    // PERC's KIT (Story 16.1) — two independent instruments that must be able to wait for two
    // different sets. Without the parameter this hook would always drop the loaded set on the
    // sampler, which for a drum kit is exactly the wrong instrument.

    // Set name a preset asked for that has not arrived yet. While this is pending, the SET index
    // still points at some OTHER set — and the LiveState is written every 1.5 s. Saving the name
    // behind that index would quietly swap the patch's instrument, so toVar() persists this name
    // instead. Cleared when the set is selected, when it cannot be found, and when the user picks
    // a set by hand (their choice wins over a pending restore).

    // STEP SEQ latch root (Story 15.5), read on save and applied on load. It lives in the processor
    // — a performance state, not a parameter — so PresetIO reaches it through hooks, exactly as it
    // reaches the background sample loader. Unset hooks (plugin build without an editor, tests) mean
    // the field is simply not written and not applied. -1 = no latch.

    // The UI's way back to "as loaded" (maintainer 2026-08-26): a parameter's NORMALISED value in
    // the clean snapshot the processor keeps for the modified-star — i.e. what the loaded (or last
    // saved) preset gave it — or -1 when no clean baseline exists (a modified working state
    // restored from LiveState). ModuleFrame maps a knob's double-click onto it.

    // Preset-load bracket. A saved preset is a snapshot taken AFTER every parameter coupling
    // already ran, so applyVar must land it VERBATIM: the processor silences its couplings
    // (matrix auto-enable, ARP/SEQ exclusion, CROSS-MOD) while this reports true and drops their
    // auto-enable memories — carried across a load, those made the result depend on the PREVIOUS
    // patch (presets needed two or three loads to arrive intact, maintainer 2026-08-23).
    // Unset (plugin build without the hook, tests): loads behave as before.

    // AD-14 (Story 18.5): the sequencer patterns are content, not parameters, so they do not come
    // through the APVTS this file is handed. The processor points this at its PatternStore; toVar
    // writes the PERC rows and the STEP SEQ steps from it and applyVar fills it. Unset (tests): the
    // rows are written empty and a loaded pattern is dropped — the same "hook not set" stance as
    // the latch root above.
    // PER-INSTANCE hooks (2026-10-20). The hooks described above used to be process-global
    // functions — which is one instance, the standalone. Two plugin instances in one DAW process
    // overwrote each other's: a kit requested by one landed in the other's loader (its PERC waited
    // forever for a kit that arrived next door), a preset loaded in one wrote its patterns into
    // the other's store, and the first instance to close took every hook with it. Each processor
    // now registers its own set, keyed by its APVTS — the handle every PresetIO function is
    // already given, so `hooks (a)` is the instance that owns the patch being read or written.
    struct InstanceHooks
    {
        std::function<void(const juce::String& setName, const juce::String& targetParamId)> requestSamplerSet;
        // Withdraw whatever set is still being fetched for that selector (review 2026-11-18): a
        // request outlives the load that issued it, and must not land on a layer reset since.
        std::function<void(const juce::String& targetParamId)> cancelSamplerSet;
        juce::String pendingSamplerSetName;
        // 21.20: FREEZE's held colour is state of the layer, not a parameter. For a save: the 24
        // levels and the band count they belong to (false = nothing to write). After a load: the
        // same back (count < 0 = the file brought none).
        std::function<bool (bool layerB, float* levels24, int& bands)> vocoderHeldForSave;
        std::function<void (bool layerB, const float* levels24, int bands)> vocoderHeldLoaded;
        juce::String pendingPercKitName;      // the same guard for PERC's kit (Story 16.1)
        juce::String pendingBSamplerSetName;  // ...and for layer B's SAMPLER (AD-16, Story 21.5)
        juce::String pendingVocoderSetName, pendingBVocoderSetName;   // ...and VOCODER's word, per layer (21.19)
        // The pending name that belongs to a set selector (samplerSet, bsamplerSet, percKit,
        // vocoderSet, bvocoderSet).
        juce::String& pendingFor (const juce::String& paramId)
        {
            if (paramId == Parameters::ID::percKit) return pendingPercKitName;
            if (paramId == Parameters::ID::vocoderSet) return pendingVocoderSetName;
            if (paramId == juce::String (Modules::kLayerBPrefix) + Parameters::ID::vocoderSet) return pendingBVocoderSetName;
            if (paramId == juce::String (Modules::kLayerBPrefix) + Parameters::ID::samplerSet) return pendingBSamplerSetName;
            return pendingSamplerSetName;
        }
        // 12.8: the set a selector was ASKED for and that is not there (not installed, rejected, the
        // list or the RAM budget full). While a name stands here the patch keeps it on disk
        // (currentSetName), the module is silent and its box shows the name - instead of the
        // neighbour the stale index points at being played, shown and saved. Cleared by a pick, a
        // set that arrives, a preset load, RESET. Written through setMissingSet only.
        juce::String missingSamplerSetName, missingPercKitName, missingBSamplerSetName;
        juce::String missingVocoderSetName, missingBVocoderSetName;   // 21.19
        juce::String& missingFor (const juce::String& paramId)
        {
            if (paramId == Parameters::ID::percKit) return missingPercKitName;
            if (paramId == Parameters::ID::vocoderSet) return missingVocoderSetName;
            if (paramId == juce::String (Modules::kLayerBPrefix) + Parameters::ID::vocoderSet) return missingBVocoderSetName;
            if (paramId == juce::String (Modules::kLayerBPrefix) + Parameters::ID::samplerSet) return missingBSamplerSetName;
            return missingSamplerSetName;
        }
        std::function<void(const juce::String& targetParamId, bool missing)> missingChanged;   // the audio side's flag
        // STEP SEQ latch per lane (Story 21.8: lane = layer, 0 = A, 1 = B).
        std::function<int(int lane)>            seqLatchRoot;
        std::function<void(int lane, int note)> applySeqLatchRoot;
        std::function<float(const juce::String& paramId)> presetBaseline01;
        std::function<float(const juce::String& paramId)> factoryValue01;   // the Init value (normalised), -1 = the declared default
        std::function<void(bool)> setPresetLoading;
        // A single-layer LOAD keeps layer B (loadPreset): the processor then spares B's voices from
        // the load's voice kill. Set around loadFromFile, message thread.
        std::function<void(bool)> setLoadKeepsLayerB;
        PatternStore* patterns = nullptr;
    };
    inline juce::CriticalSection& hooksLock() { static juce::CriticalSection l; return l; }
    inline std::map<const juce::AudioProcessorValueTreeState*, InstanceHooks>& hooksMap()
    { static std::map<const juce::AudioProcessorValueTreeState*, InstanceHooks> m; return m; }
    // The hooks of the instance that owns `a` — an empty set for one that never registered
    // (tests), which reads exactly like the old "hook not set". The reference stays valid while
    // the instance is registered: std::map never moves its nodes. The lock covers registration
    // against a host that builds or tears down instances off the message thread.
    inline InstanceHooks& hooks (const juce::AudioProcessorValueTreeState& a) { const juce::ScopedLock sl (hooksLock()); return hooksMap()[&a]; }
    inline void unregisterHooks (const juce::AudioProcessorValueTreeState& a) { const juce::ScopedLock sl (hooksLock()); hooksMap().erase (&a); }

    // The set selectors of the instrument, in one place: SAMPLER's SET per layer, PERC's KIT and
    // (21.19) VOCODER's word per layer. KIT and the word count from 1, so that 0 can mean 'none'.
    inline juce::String vocoderSetId (bool layerB)
    {
        return (layerB ? juce::String (Modules::kLayerBPrefix) : juce::String()) + Parameters::ID::vocoderSet;
    }
    inline bool isVocoderSetId (const juce::String& paramId) { return paramId == vocoderSetId (false) || paramId == vocoderSetId (true); }
    inline int setValueOffset (const juce::String& paramId)
    {
        return paramId == Parameters::ID::percKit || isVocoderSetId (paramId) ? 1 : 0;
    }
    inline juce::StringArray setSelectorIds()
    {
        return { Parameters::ID::samplerSet, juce::String (Modules::kLayerBPrefix) + Parameters::ID::samplerSet,
                 Parameters::ID::percKit, vocoderSetId (false), vocoderSetId (true) };
    }

    // 12.8: the selector's set is missing under this name; an empty name ends it. Message thread.
    inline void setMissingSet (const juce::AudioProcessorValueTreeState& a, const juce::String& paramId, const juce::String& name)
    {
        auto& h = hooks (a);
        if (h.missingFor (paramId) == name) return;
        h.missingFor (paramId) = name;
        if (h.missingChanged) h.missingChanged (paramId, name.isNotEmpty());
    }
    // `words`: VOCODER's word of the layers named (21.19) - RANDOM leaves VOCODER alone and says false.
    inline void clearMissingSets (const juce::AudioProcessorValueTreeState& a, bool layerA = true, bool layerB = true, bool perc = true, bool words = true)
    {
        if (layerA) setMissingSet (a, Parameters::ID::samplerSet, {});
        if (layerB) setMissingSet (a, juce::String (Modules::kLayerBPrefix) + Parameters::ID::samplerSet, {});
        if (perc)   setMissingSet (a, Parameters::ID::percKit, {});
        if (layerA && words) setMissingSet (a, vocoderSetId (false), {});   // 21.19: the word goes with its layer
        if (layerB && words) setMissingSet (a, vocoderSetId (true), {});
    }
    // What the bulk preload could not take, one line each on stderr (JASS_Render shows it; the
    // app has no console). Once per name and process: every instance preloads the same folder.
    inline void logSkippedSet (const juce::String& name, const juce::String& why)
    {
        static juce::StringArray said; static juce::CriticalSection lock;
        const juce::ScopedLock sl (lock);
        if (said.contains (name)) return;
        said.add (name);
        std::cerr << "sample library: skipped '" << name << "'" << (why.isNotEmpty() ? " - " + why : juce::String()) << std::endl;
    }

    inline void logLibraryNote (const juce::String& line)
    {
        static juce::StringArray said; static juce::CriticalSection lock;
        const juce::ScopedLock sl (lock);
        if (said.contains (line)) return;
        said.add (line);
        std::cerr << "sample library: " << line << std::endl;
    }

    // `shouldAbort` is polled between sets so the caller can cut a long preload short — the
    // background thread of 12.6 passes its threadShouldExit() here. Default: never abort.
    inline void preloadSamples(std::function<bool()> shouldAbort = {})
    {
        // 12.12: the listing says what is a set, in which group and under which name.
        juce::StringArray notes;
        const auto library = listLibrary (samplesFolder(), &notes);
        for (const auto& line : notes)
            logLibraryNote (line);
        for (const auto& e : library)
        {
            if (shouldAbort && shouldAbort()) return;
            juce::String why;
            if (loadLibraryEntry (e, &why, shouldAbort) < 0 && ! (shouldAbort && shouldAbort()))   // also polled per zone inside
                logSkippedSet (e.name, why);
        }
    }

    // First-run seeding of the shipped example wavetables (embedded from Wavetables/*.wav). Same
    // idempotent pattern as seedDemoPresets — an existing file is never overwritten. Call once.
    inline void seedWavetables()
    {
        auto dir = wavetablesFolder();
        for (int i = 0; i < Wavetables::namedResourceListSize; ++i)
        {
            int size = 0;
            const char* data = Wavetables::getNamedResource(Wavetables::namedResourceList[i], size);
            if (data == nullptr || size <= 0)
                continue;
            auto dest = dir.getChildFile(Wavetables::getNamedResourceOriginalFilename(Wavetables::namedResourceList[i]));
            if (! dest.existsAsFile())
                dest.replaceWithData(data, (size_t) size);
        }
    }

    namespace detail
    {
        using APVTS = juce::AudioProcessorValueTreeState;

        inline double rawF(APVTS& a, const juce::String& id) { return (double) *a.getRawParameterValue(id); }
        inline int    rawI(APVTS& a, const juce::String& id) { return (int)    *a.getRawParameterValue(id); }
        inline bool   rawB(APVTS& a, const juce::String& id) { return *a.getRawParameterValue(id) > 0.5f; }
        inline juce::String rawChoice(APVTS& a, const juce::String& id, const juce::StringArray& names)
        {
            int i = rawI(a, id);
            return juce::isPositiveAndBelow(i, names.size()) ? names[i] : names[0];
        }

        // Set a parameter from an engineering (raw) value via its normalisable range.
        inline void setRaw(APVTS& a, const juce::String& id, float rawValue)
        {
            if (auto* p = a.getParameter(id))
                p->setValueNotifyingHost(p->convertTo0to1(rawValue));
        }
        inline void setChoice(APVTS& a, const juce::String& id, const juce::StringArray& names, const juce::var& v, int fallback)
        {
            int idx = names.indexOf(v.toString());
            setRaw(a, id, (float) (idx >= 0 ? idx : fallback));
        }

        // Filter/Distortion/LFO/Noise used to fold their bypass into the choice's "Off"
        // entry; now a separate <on> bool gates them. The on-DISK format is UNCHANGED for
        // C# compatibility: "Off" is still written when disabled. `names` is the full
        // canonical list incl. "Off" at index 0; the live choice param holds the trimmed
        // list, so its index maps to names[index + 1].
        inline juce::String choiceOrOff(APVTS& a, const juce::String& onId, const juce::String& typeId, const juce::StringArray& names)
        {
            if (! rawB(a, onId)) return names[0];               // disabled → "Off"
            int i = rawI(a, typeId) + 1;
            return juce::isPositiveAndBelow(i, names.size()) ? names[i] : names[0];
        }
        inline void setChoiceOrOff(APVTS& a, const juce::String& onId, const juce::String& typeId, const juce::StringArray& names, const juce::var& v)
        {
            int idx = names.indexOf(v.toString());
            if (idx < 0) return;                                // field missing/unknown → keep state
            if (idx == 0) { setRaw(a, onId, 0.0f); }            // "Off" → disabled (type kept as-is)
            else { setRaw(a, onId, 1.0f); setRaw(a, typeId, (float) (idx - 1)); }
        }

        // JSON readers with fallback to the current value (missing fields keep state).
        inline double jnum (const juce::var& o, const char* k, double def) { return o.hasProperty(k) ? (double) o[k] : def; }
        inline bool   jbool(const juce::var& o, const char* k, bool def)   { return o.hasProperty(k) ? (bool)   o[k] : def; }
        inline int    jint (const juce::var& o, const char* k, int def)    { return o.hasProperty(k) ? (int)    o[k] : def; }
    }

    using APVTS = juce::AudioProcessorValueTreeState;
    namespace ID = Parameters::ID;

    // ── Export ──
    // `modified` flags an unsaved working state (only meaningful for LiveState;
    // a freshly saved named preset is by definition unmodified).
    // The NAME of the set a selector points at (or is still fetching): what a patch persists
    // beside the session-local index (toVar), and since 2026-10-19 what a DAW project persists
    // too. An index into a store whose contents and ORDER depend on what is installed, and on
    // what has finished loading, is no identity for a drum kit.
    // 21.18: what CHORUS put away for its other TYPE (ChorusBind.h) belonged to the old sound - every
    // way a layer gets a new one (preset, layer load, RESET) forgets it, so the other type starts at
    // the factory setting.
    inline void forgetChorusMemory (APVTS& a, const juce::String& layerPrefix)
    {
        a.state.removeProperty (juce::Identifier ("chorusOtherType" + layerPrefix), nullptr);
    }

    inline juce::String currentSetName (APVTS& a, const char* paramId)
    {
        const int idx = static_cast<int> (*a.getRawParameterValue (paramId)) - setValueOffset (paramId);   // KIT and VOCODER's word count from 1
        const auto& pending = hooks(a).pendingFor (paramId);
        if (pending.isNotEmpty())
            return pending;   // a set still being fetched for this patch wins over the index
        if (const auto& missing = hooks(a).missingFor (paramId); missing.isNotEmpty())
            return missing;   // 12.8: ... and so does one that is not there - the patch keeps its instrument
        // Below 0 is KIT's '(no kit)' / VOCODER's '(no set)': it has no name (getSet clamps, and would name the first entry).
        const auto* set = idx >= 0 ? SampleBankStore::instance().getSet (idx) : nullptr;
        return set != nullptr ? set->getName() : juce::String();
    }

    // The lane (= layer) an id prefix belongs to: "" = A (0), "b" = B (1). Story 21.8.
    inline int laneOfPrefix (const juce::String& prefix) { return prefix.isEmpty() ? 0 : 1; }
    inline juce::String prefixOfLane (int lane) { return lane == 0 ? juce::String() : juce::String (Modules::kLayerBPrefix); }

    // The STEP SEQ's content inside a layer's "StepSeq" object (Story 21.8: STEP SEQ is a patch
    // module, so its figure and latch travel with the layer): "LatchRoot" and the "Steps" array.
    inline void writeStepSeqContent (APVTS& a, const juce::String& prefix, juce::DynamicObject& root)
    {
        using namespace detail;
        const int lane = juce::jlimit (0, PatternStore::kStepLanes - 1, laneOfPrefix (prefix));
        // STEP SEQ (Story 15.5): the root the figure is LATCHED to. Since the latch outlives the key
        // that started it, a patch can be saved while a figure is running — and then it should come
        // back running, on the same note. That is what makes a sequencer patch play itself when it
        // is loaded rather than wait to be touched. It is not a parameter: it is a performance
        // state, it has no knob, and automating it would be meaningless. Absent / -1 ⇒ the patch
        // loads silent, which is every preset written before this field existed.
        if (hooks(a).seqLatchRoot)
            if (const int n = hooks(a).seqLatchRoot(lane); n >= 0)
                if (auto* mod = root.getProperty("StepSeq").getDynamicObject())
                    mod->setProperty("LatchRoot", n);

        // STEP SEQ steps as an ARRAY of note objects (FormatVersion 7, story 15.2) — a figure in
        // the file reads as music instead of as a knob dump. Replaces the flat Pitch1/Step1/…
        // keys the spec pass wrote above. Per step: "On", "Note" — the ABSOLUTE MIDI note,
        // canonical (maintainer's design 2026-08-24; the key name was reserved when the Comment
        // field landed) — "Name", its spelled form, generated purely for the reader's eyes (the
        // loader ignores it, so number and name can never diverge), "Accent" (15.2) and "Gate" (15.7),
        // both always written since v10. Absolute pitch is resolved against the latch root written
        // just above — or C3 (48), the keyboard's default C, for a patch saved without a running
        // figure. applyVar reverses the same rule, so offsets round-trip
        // exactly and the figure still transposes with the played key.
        if (auto* mod = root.getProperty("StepSeq").getDynamicObject())
        {
            const int ref = mod->hasProperty("LatchRoot") ? (int) mod->getProperty("LatchRoot") : 48;
            // The figure comes from the PatternStore (AD-14), not from parameters. Only the USED
            // steps are written (16 pages would be ~750 "Off C3" lines in every file otherwise —
            // these files are read by eye). Used = up to LEN, extended to the last step that
            // differs from factory default (OFF, pitch 0, plain, gate 100) so material parked
            // beyond the LEN line survives the round-trip. The reader has always tolerated a
            // short array: it factory-resets first, so a missing step IS the default.
            const StepPattern* fig = hooks(a).patterns != nullptr ? &hooks(a).patterns->steps[(size_t) lane] : nullptr;
            int used = juce::jlimit(1, (int) StepPattern::kMaxSteps,
                                    (int) *a.getRawParameterValue(prefix + ID::seqLength));
            if (fig != nullptr)
                used = juce::jmax(used, fig->lastUsed() + 1);
            // …rounded UP to a full 16-step bar (maintainer 2026-09-02, the Laufindex formula
            // "(LEN/16)*16 + 16" with integer division): the array always ends on a bar
            // boundary, so the last bar reads complete instead of stopping mid-line. A LEN
            // already on the boundary gains nothing — at most 15 rest lines are added.
            used = juce::jmin((int) StepPattern::kMaxSteps, ((used + 15) / 16) * 16);
            juce::Array<juce::var> steps;
            for (int s = 1; s <= used; ++s)
            {
                const int q = s - 1;   // the store is 0-based
                auto* st = new juce::DynamicObject();
                // "Step" — the running index, FIRST so every line of the file says where it is
                // (maintainer 2026-09-02: nobody counts 384 objects by eye while paging through
                // a preset). Orientation only: the loader reads by POSITION and ignores this,
                // exactly as it ignores "Name" — the two can never disagree with the music.
                st->setProperty("Step", s);
                const int note = juce::jlimit(0, 127, ref + (fig != nullptr ? fig->pitch(q) : 0));
                st->setProperty("On",   fig != nullptr && fig->on(q));
                st->setProperty("Note", note);
                st->setProperty("Name", juce::MidiMessage::getMidiNoteName(note, true, true, 4));
                // Written even when false/100 (v10): a field the file omits forces the reader to
                // know the default by heart — the maintainer reads these files. Loaders still
                // treat a missing field as the default, so older terse files load unchanged.
                st->setProperty("Accent", fig != nullptr && fig->accent(q));
                // v8 (15.7): the step's gate — a percent of the step, or the two values past the
                // top of that continuum (100 = exactly the pre-15.7 behaviour).
                const int sg = fig != nullptr ? fig->gate(q) : StepPattern::kGateDefault;
                if      (sg >= StepPattern::kGateSlide) st->setProperty("Gate", "SLIDE");
                else if (sg == StepPattern::kGateTie)   st->setProperty("Gate", "TIE");
                else                                    st->setProperty("Gate", sg);
                steps.add(juce::var(st));
            }
            mod->setProperty("Steps", juce::var(steps));
        }

    }

    // ── The patch part of a preset (AD-16, Story 21.5) ──────────────────────────────────────
    // What a PATCH writes beyond its spec-driven module objects: the SAMPLER set's name and the
    // MOD MATRIX routings as an array. One routine for both layers — layer A on the preset root
    // (prefix ""), layer B inside "LayerB" (prefix "b"), under the same object and field names.
    inline void writePatchExtras (APVTS& a, const juce::String& prefix, juce::DynamicObject& root)
    {
        using namespace detail;
        // SAMPLER (Story 12.1): persist the selected sample's NAME alongside the session-local SET
        // index, so applyVar can re-resolve it from the Samples folder across sessions. A set
        // still being fetched for this patch wins over whatever the index points at right now
        // (see pendingSamplerSetName) — otherwise a save during the load would rewrite the patch
        // to a different instrument.
        {
            const juce::String setParam = prefix + ID::samplerSet;
            const juce::String setName = currentSetName (a, setParam.toRawUTF8());
            if (setName.isNotEmpty())
                if (auto* mod = root.getProperty("Sampler").getDynamicObject())
                    mod->setProperty("File", setName);
        }
        // VOCODER (Story 21.19): its word, by name, for the same reason. '(no set)' writes none.
        {
            const juce::String wordParam = prefix + ID::vocoderSet;
            const juce::String wordName = currentSetName (a, wordParam.toRawUTF8());
            if (wordName.isNotEmpty())
                if (auto* mod = root.getProperty("Vocoder").getDynamicObject())
                    mod->setProperty("File", wordName);
        }
        // ... and the colour FREEZE holds (21.20), written only while FREEZE is lit: 'Held' (the
        // levels) and 'HeldBands' (8 / 16 / 24 - the bars they belong to).
        if (auto* mod = root.getProperty("Vocoder").getDynamicObject())
        {
            const auto* lit = a.getRawParameterValue (prefix + ID::vocoderFreeze);
            float levels[24] {}; int bands = 16;
            if (lit != nullptr && lit->load() > 0.5f && hooks(a).vocoderHeldForSave
                && hooks(a).vocoderHeldForSave (prefix.isNotEmpty(), levels, bands))
            {
                juce::Array<juce::var> held;
                for (int k = 0; k < bands && k < 24; ++k) held.add ((double) levels[k]);
                mod->setProperty ("Held", held);
                mod->setProperty ("HeldBands", bands);
            }
        }

        // MOD MATRIX routings as an ARRAY of slot objects (FormatVersion 9), same reasoning. The
        // flat SlotNSource/… keys the spec pass wrote move into one object per slot: "Source" and
        // "Module" keep their label form (the append-only combo contract is unchanged), "Param"
        // stays the persisted INT index into the module's param list — "ParamName" spells it out
        // for the reader and is ignored by the loader, like the STEP SEQ "Name" — then "Amount"
        // and "Quant".
        if (auto* mod = root.getProperty("ModMatrix").getDynamicObject())
        {
            int nSlots = 0;
            while (mod->hasProperty("Slot" + juce::String(nSlots + 1) + "Source")) ++nSlots;
            juce::Array<juce::var> slots;
            for (int n = 1; n <= nSlots; ++n)
            {
                const juce::String k = "Slot" + juce::String(n);
                const juce::String module = mod->getProperty(k + "Module").toString();
                // An "Off" slot is factory state and stays OUT of the file (maintainer
                // 2026-09-02, the step-array cure applied here): the reader factory-resets
                // first, so a missing slot IS off. Survivors compact upward on reload —
                // slot order carries no meaning, only the routings do. The flat keys are
                // still removed for EVERY slot below, or they would be written flat.
                if (module != "Off")
                {
                    auto* sl = new juce::DynamicObject();
                    sl->setProperty("Source", mod->getProperty(k + "Source"));
                    sl->setProperty("Module", module);
                    const int pi = (int) mod->getProperty(k + "Param");
                    sl->setProperty("Param", pi);
                    if (const int mi = ModDest::moduleIndexForLabel(module.toRawUTF8()); mi >= 0)
                        sl->setProperty("ParamName", ModDest::paramLabel(mi, pi));
                    sl->setProperty("Amount", mod->getProperty(k + "Amount"));
                    sl->setProperty("Quant", mod->getProperty(k + "Quant"));
                    slots.add(juce::var(sl));
                }
                for (const auto* f : { "Source", "Module", "Param", "Amount", "Quant" })
                    mod->removeProperty(k + f);
            }
            mod->setProperty("Slots", juce::var(slots));
        }

        writeStepSeqContent(a, prefix, root);   // 21.8: the layer's own STEP SEQ figure + latch
    }

    // Layer B differs from a fresh layer? (Then it is written even while it does not play — a parked
    // second sound survives a save.) "Fresh" is B's Init — RESET gives B its own bass since
    // 2026-11-18, and applyVar puts that Init back when a file has no LayerB — so a single-layer
    // sound saved after RESET stays a single-layer file, and an A+B load of it keeps the player's
    // B (review 2026-11-18). A B at the bare declared defaults (an older state) differs from Init
    // and is written as it is, so it round-trips exactly.
    inline bool layerBIsDefault (APVTS& a)
    {
        // 21.8: B's STEP SEQ figure and latch are part of the layer — a B with a figure is in use.
        if (hooks (a).patterns != nullptr && hooks (a).patterns->steps[1].lastUsed() >= 0)
            return false;
        if (hooks (a).seqLatchRoot && hooks (a).seqLatchRoot (1) >= 0)
            return false;
        for (const auto& id : Modules::layeredParamIds())
        {
            const juce::String bid = juce::String (Modules::kLayerBPrefix) + id;
            if (auto* p = a.getParameter (bid))
            {
                float init = p->getDefaultValue();
                if (hooks (a).factoryValue01)
                    if (const float f = hooks (a).factoryValue01 (bid); f >= 0.0f) init = f;
                if (std::abs (p->getValue() - init) > 1.0e-6f)
                {
                    // What an older file or DAW project reads as (CHORUS TYPE = Chorus) is no edit
                    // either: such a B has not been touched (review 2026-12-29).
                    const float absent = Modules::absentInFileValue (id);
                    if (absent < 0.0f || std::abs (p->getValue() - p->convertTo0to1 (absent)) > 1.0e-6f)
                        return false;
                }
            }
        }
        return true;
    }

    inline juce::var toVar(APVTS& a, const juce::String& name, bool modified = false)
    {
        using namespace detail;
        auto* root = new juce::DynamicObject();
        root->setProperty("FormatVersion", kFormatVersion);
        root->setProperty("Name", name);
        root->setProperty("Modified", modified);

        // Every module writes its own nested object (spec-driven; Source/Modules/*Specs.h), grouped
        // by what it belongs to (v11): the instrument, layer A's patch, layer B's patch (below).
        auto* inst = new juce::DynamicObject();
        auto* layerA = new juce::DynamicObject();
        Modules::writeInstrumentState(a, *inst);
        Modules::writeLayerState(a, {}, *layerA);
        root->setProperty("Instrument", juce::var(inst));
        root->setProperty("LayerA", juce::var(layerA));

        // Rack layout (Story 4.3, AD-11): append-only. The editor's Rack stores the custom
        // layout as a JSON string on apvts.state ("rackLayout"); mirror it into the preset as
        // a nested, readable "RackLayout" field. Absent when the layout is the default ⇒ field
        // omitted (clean preset, missing⇒default on load; the C# app ignores the unknown field).
        if (auto s = a.state.getProperty(juce::Identifier("rackLayout")).toString(); s.isNotEmpty())
            root->setProperty("RackLayout", juce::JSON::parse(s));

        // PERC (Story 16.1): the same treatment for the drum kit, and for the same reason — KIT is
        // an index into a store whose contents depend on what is installed locally. A preset that
        // carried only the index would point at whatever set happens to sit there on another
        // machine, which for a drum pattern means a piano.
        {
            const juce::String kitName = currentSetName (a, ID::percKit);   // pending, missing, or the kit's; '(no kit)' has none
            // "File", not "Kit": the module's own writeState already puts the session-local INDEX
            // under "Kit". The name goes beside it, exactly as the SAMPLER stores "Set" + "File".
            if (kitName.isNotEmpty())
                if (auto* mod = inst->getProperty("Perc").getDynamicObject())
                    mod->setProperty("File", kitName);
        }

        // PERC lanes as an ARRAY of lane objects (FormatVersion 9) — the same cure the v7 pass
        // above applied to STEP SEQ: a drum pattern in the file reads as a groove, not as 140
        // flat keys. Per lane: "Note" (the kit key, canonical), "Name" (the GM drum name,
        // generated purely for the reader — the loader ignores it, so number and name can never
        // diverge), "Amp", "Pan", and "Steps" — the step row as one string, 'X' = hit,
        // '.' = rest, exactly the row the PERC grid shows.
        if (auto* mod = inst->getProperty("Perc").getDynamicObject())
        {
            int nLanes = 0;   // counted, not assumed — the spec is the single source
            while (mod->hasProperty("Note" + juce::String(nLanes + 1))) ++nLanes;
            // The rows come from the PatternStore (AD-14), not from parameters. Only the used
            // cells are written (same cure as the STEP SEQ array above — 16 pages would be four
            // 768-dot rows in every file): up to LENGTH, extended to the last hit in any lane so
            // hits parked beyond it survive. All rows share one width — the grid alignment is
            // what makes the file readable. Reading pads with rests, as ever.
            const PercPattern* grid = hooks(a).patterns != nullptr ? &hooks(a).patterns->perc : nullptr;
            int used = juce::jlimit(1, (int) PercPattern::kMaxSteps, (int) mod->getProperty("Length"));
            if (grid != nullptr)
                used = juce::jmax(used, grid->lastHit() + 1);
            juce::Array<juce::var> lanes;
            for (int l = 1; l <= nLanes; ++l)
            {
                const juce::String L((l));
                auto* ln = new juce::DynamicObject();
                const int note = (int) mod->getProperty("Note" + L);
                ln->setProperty("Note", note);
                if (const juce::String gm (juce::MidiMessage::getRhythmInstrumentName(note)); gm.isNotEmpty())
                    ln->setProperty("Name", gm);
                ln->setProperty("Amp", mod->getProperty("Amp" + L));
                ln->setProperty("Pan", mod->getProperty("Pan" + L));
                ln->setProperty("Steps", grid != nullptr ? grid->laneString(l - 1, used)
                                                         : juce::String::repeatedString(".", used));
                // 22.10: "Vel" (two hex digits per step, 00 = rest) only when the lane holds a
                // hit below full strength - a pattern without one writes exactly what it did.
                if (grid != nullptr)
                    if (const auto vel = grid->laneVelString(l - 1, used); vel.isNotEmpty())
                        ln->setProperty("Vel", vel);
                lanes.add(juce::var(ln));
                mod->removeProperty("Note" + L);
                mod->removeProperty("Amp" + L);
                mod->removeProperty("Pan" + L);
            }
            mod->setProperty("Lanes", juce::var(lanes));
            mod->removeProperty("Lane");   // 16.4: LANE is view state - a preset neither carries nor moves it
        }

        writePatchExtras(a, {}, *layerA);   // layer A: sampler name + matrix slots

        // Layer B (AD-16): the patch modules once more, same object/field names, inside "LayerB".
        // Omitted while B is off AND untouched — a single-layer preset stays the file it was.
        if (juce::roundToInt (a.getRawParameterValue(ID::layerMode)->load()) != 0 || ! layerBIsDefault(a))
        {
            auto* lb = new juce::DynamicObject();
            Modules::writeLayerState(a, Modules::kLayerBPrefix, *lb);
            writePatchExtras(a, Modules::kLayerBPrefix, *lb);
            root->setProperty("LayerB", juce::var(lb));
        }

        return juce::var(root);
    }

    inline bool saveToFile(APVTS& a, const juce::File& file, const juce::String& name, bool modified = false)
    {
        // 12 decimal places, NOT the default 15: toVar stores every float as its shortest
        // round-trip decimal (≤ 12 places), but JUCE's serialiseDouble re-expands a double to
        // 15+ places unless capped — the cap makes it print the short form and trim the zeros.
        return file.replaceWithText(juce::JSON::toString(toVar(a, name, modified), false, 12));
    }

    // ── Import (LEGACY FLAT reader, v<3) ──
    // Reads the OLD flat .synthy format. Retained ONLY to convert existing presets to v3 once
    // (see convertLegacyPresetsToV3). New code uses applyVar (nested) below.
    // Re-resolve a set by NAME into `paramId` — the body of applyVar's resolveSet, shared with the
    // DAW-state restore (setStateInformation). Already loaded ⇒ select it; otherwise the background
    // loader (12.6) fetches it first and selects it when it lands, `pending` guarding the LiveState
    // meanwhile. Without a loader (tests) the original synchronous path runs. `valueOffset` is 1
    // for PERC, whose KIT counts from 1 so that 0 can mean "no kit". Message thread.
    inline void resolveSetByName (APVTS& a, const juce::String& name, const char* paramId,
                                  juce::String& pending, int valueOffset)
    {
        setMissingSet (a, paramId, {});   // 12.8: a new answer for this selector, whatever it is
        if (name.isEmpty())
            return;
        int idx = SampleBankStore::instance().indexOf (name);
        if (idx < 0 && hooks(a).requestSamplerSet)
        {
            pending = name;
            hooks(a).requestSamplerSet (name, paramId);
            return;
        }
        pending.clear();
        if (hooks(a).cancelSamplerSet)
            hooks(a).cancelSamplerSet (paramId);   // an older request for this selector must not land on top
        if (idx < 0)
        {
            if (LibraryEntry e; locateSet (name, e))   // 12.12: wherever the library has it
                idx = loadLibraryEntry (e);
        }
        if (idx < 0)
        {
            setMissingSet (a, paramId, name);   // 12.8: said, not swallowed
            return;
        }
        if (auto* p = a.getParameter (paramId))
            p->setValueNotifyingHost (p->convertTo0to1 ((float) (idx + valueOffset)));
    }

    // VOCODER's word of a layer (Story 21.19), by the name the patch object carries. An empty name
    // - no VOCODER object, or '(no set)' - ends 'missing' and withdraws a fetch the previous sound
    // may still be waiting for: it would land on this one.
    inline void resolveWordByName (APVTS& a, const juce::String& name, const juce::String& layerPrefix)
    {
        const juce::String wordParam = layerPrefix + Parameters::ID::vocoderSet;
        if (name.isNotEmpty())
        {
            resolveSetByName (a, name, wordParam.toRawUTF8(), hooks(a).pendingFor (wordParam), 1);
            return;
        }
        setMissingSet (a, wordParam, {});
        hooks(a).pendingFor (wordParam).clear();
        if (hooks(a).cancelSamplerSet) hooks(a).cancelSamplerSet (wordParam);
    }
    // The player picked a set in a SET box: the pick is what counts from here - a name that was
    // missing and a fetch that would land on top of it are withdrawn. In the A+B view the pick
    // goes to layer B as well (the processor mirrors the value), so B's are withdrawn with it:
    // without this B stayed silent and saved the old name (code review 2026-12-30).
    inline void userPickedSet (APVTS& a, const juce::String& setId)
    {
        auto withdraw = [&a] (const juce::String& id)
        {
            auto& h = hooks (a);
            h.pendingFor (id).clear();
            setMissingSet (a, id, {});
            if (h.cancelSamplerSet) h.cancelSamplerSet (id);
        };
        withdraw (setId);
        const auto* focus = a.getRawParameterValue (Parameters::ID::layerFocus);
        if (focus != nullptr && (int) focus->load() == 2
            && (setId == Parameters::ID::samplerSet || setId == Parameters::ID::vocoderSet))
            withdraw (juce::String (Modules::kLayerBPrefix) + setId);
    }
    inline void resolveWord (APVTS& a, const juce::var& patch, const juce::String& layerPrefix)
    {
        juce::String name;
        float held[24] {}; int heldBands = -1;   // 21.20: FREEZE's colour; none = the layer holds what stands
        if (auto* mod = patch["Vocoder"].getDynamicObject())
        {
            name = mod->getProperty ("File").toString();
            if (const auto* levels = mod->getProperty ("Held").getArray())
            {
                heldBands = juce::jlimit (8, 24, (int) mod->getProperty ("HeldBands"));
                for (int k = 0; k < 24 && k < levels->size(); ++k)
                {
                    const double v = (double) levels->getReference (k);
                    held[k] = std::isfinite (v) ? (float) juce::jlimit (0.0, 64.0, v) : 0.0f;
                }
            }
        }
        if (hooks(a).vocoderHeldLoaded) hooks(a).vocoderHeldLoaded (layerPrefix.isNotEmpty(), held, heldBands);
        resolveWordByName (a, name, layerPrefix);
    }

    inline void applyVarFlatLegacy(APVTS& a, const juce::var& v)
    {
        using namespace detail;
        if (! v.isObject())
            return;

        // Format version (Story: versioning). Absent ⇒ 1 (pre-versioned files). We ALWAYS load
        // by first establishing a factory baseline (below), then layering the file's values on
        // top, so any version — including older presets that lack newer fields — loads safely
        // and picks up factory defaults for whatever it omits. The version number is reserved
        // for future *value* migrations (a field whose meaning changed), not mere new fields
        // (those are handled by the missing⇒default fallback).
        const int fileVersion = jint(v, "FormatVersion", 1);
        juce::ignoreUnused(fileVersion);

        if (hooks(a).setPresetLoading) hooks(a).setPresetLoading(true);   // couplings off — same bracket as applyVar

        // FACTORY RESET before reading (a preset is a COMPLETE snapshot): reset every parameter
        // to its default AND clear the rack layout to factory. Any field the file omits then
        // falls back to factory instead of inheriting the previously loaded patch. (Per-field
        // readers below use the now-default current value as their "missing key" fallback.)
        for (auto* p : a.processor.getParameters())
            if (auto* rp = dynamic_cast<juce::RangedAudioParameter*>(p); rp == nullptr || rp->paramID != ID::percLane)   // 16.4: view state
                p->setValueNotifyingHost(p->getDefaultValue());
        a.state.removeProperty(juce::Identifier("rackLayout"), nullptr);   // factory layout baseline
        forgetChorusMemory(a, {});
        forgetChorusMemory(a, Modules::kLayerBPrefix);
        clearMissingSets(a);
        resolveWordByName (a, {}, {});                       // 21.19: such a file knows no word - one
        resolveWordByName (a, {}, Modules::kLayerBPrefix);   // still being fetched is not to land on it

        if (auto oscs = v["Oscillators"]; oscs.isArray())
        {
            for (int o = 0; o < juce::jmin(3, oscs.size()); ++o)
            {
                auto od = oscs[o];
                setRaw   (a, ID::oscOn(o + 1),        jbool(od, "Enabled", rawB(a, ID::oscOn(o + 1))) ? 1.f : 0.f);
                setChoice(a, ID::oscWave(o + 1), kWaveform, od["Waveform"], rawI(a, ID::oscWave(o + 1)));
                setRaw   (a, ID::oscFreq(o + 1),      (float) jnum(od, "Frequency", rawF(a, ID::oscFreq(o + 1))));
                setRaw   (a, ID::oscAmp(o + 1),       (float) jnum(od, "Amplitude", rawF(a, ID::oscAmp(o + 1))));
                setRaw   (a, ID::oscUniVoices(o + 1), (float) jint(od, "UnisonVoices", rawI(a, ID::oscUniVoices(o + 1))));
                setRaw   (a, ID::oscUniDetune(o + 1), (float) jnum(od, "UnisonDetune", rawF(a, ID::oscUniDetune(o + 1))));
                setRaw   (a, ID::oscFeedback(o + 1),  (float) jnum(od, "Feedback",     rawF(a, ID::oscFeedback(o + 1))));   // Self-FM (missing => factory 0)
            }
        }

        setRaw   (a, ID::masterVol, (float) jnum(v, "MasterVolume", rawF(a, ID::masterVol)));
        setRaw   (a, ID::syncTempo, (float) jnum(v, "SyncTempo", rawF(a, ID::syncTempo)));   // Tempo-Sync; missing => factory 120
        setRaw   (a, ID::masterOn,  jbool(v, "MasterOn",  rawB(a, ID::masterOn))  ? 1.f : 0.f);   // Story 2.4; missing => keep default (on)
        setChoiceOrOff(a, ID::mixModeOn, ID::mixMode, kMixMode, v["MixMode"]);   // "Additive" => off
        // Back-compat: a Story-2.4-era preset may carry an explicit MixModeOn=false next to a
        // RingMod/FM mode (off + mode were separate then) — honour it so it stays additive.
        if (v.hasProperty("MixModeOn") && ! (bool) v["MixModeOn"]) setRaw(a, ID::mixModeOn, 0.0f);
        setChoice(a, ID::mixSrcA, kMixSrc, v["MixSrcA"], rawI(a, ID::mixSrcA));   // Epic 5 (missing => default 0/1)
        setChoice(a, ID::mixSrcB, kMixSrc, v["MixSrcB"], rawI(a, ID::mixSrcB));
        setRaw   (a, ID::scopeOn,    jbool(v, "ScopeOn",    rawB(a, ID::scopeOn))    ? 1.f : 0.f);   // missing => on
        setRaw   (a, ID::spectrumOn, jbool(v, "SpectrumOn", rawB(a, ID::spectrumOn)) ? 1.f : 0.f);
        setRaw   (a, ID::keyboardOn, jbool(v, "KeyboardOn", rawB(a, ID::keyboardOn)) ? 1.f : 0.f);   // missing => on

        setRaw(a, ID::adsrOn,  jbool(v, "AdsrOn", rawB(a, ID::adsrOn)) ? 1.f : 0.f);   // Story 2.4; missing => keep default (on)
        setRaw(a, ID::attack,  (float) jnum(v, "Attack",  rawF(a, ID::attack)));
        setRaw(a, ID::decay,   (float) jnum(v, "Decay",   rawF(a, ID::decay)));
        setRaw(a, ID::sustain, (float) jnum(v, "Sustain", rawF(a, ID::sustain)));
        setRaw(a, ID::release, (float) jnum(v, "Release", rawF(a, ID::release)));

        setChoiceOrOff(a, ID::filterOn, ID::filterType, kFilterType, v["FilterType"]);
        setRaw(a, ID::filterCutoff, (float) jnum(v, "FilterCutoff",    rawF(a, ID::filterCutoff)));
        setRaw(a, ID::filterReso,   (float) jnum(v, "FilterResonance", rawF(a, ID::filterReso)));

        setRaw(a, ID::formantOn,    jbool(v, "FormantEnabled", rawB(a, ID::formantOn)) ? 1.f : 0.f);   // Feature 3; missing => off
        setRaw(a, ID::formantVowel, (float) jnum(v, "FormantVowel",     rawF(a, ID::formantVowel)));
        setRaw(a, ID::formantReso,  (float) jnum(v, "FormantResonance", rawF(a, ID::formantReso)));
        setRaw(a, ID::formantMix,   (float) jnum(v, "FormantMix",       rawF(a, ID::formantMix)));

        setChoiceOrOff(a, ID::distortionOn, ID::distortionType, kDistortion, v["DistortionType"]);
        setRaw(a, ID::distortionDrive, (float) jnum(v, "DistortionDrive", rawF(a, ID::distortionDrive)));
        setRaw(a, ID::distortionMix,   (float) jnum(v, "DistortionMix",   rawF(a, ID::distortionMix)));

        setRaw(a, ID::wavefoldOn,       jbool(v, "WavefoldEnabled", rawB(a, ID::wavefoldOn)) ? 1.f : 0.f);
        setRaw(a, ID::wavefoldDrive,    (float) jnum(v, "WavefoldDrive",    rawF(a, ID::wavefoldDrive)));
        setRaw(a, ID::wavefoldSymmetry, (float) jnum(v, "WavefoldSymmetry", rawF(a, ID::wavefoldSymmetry)));
        setRaw(a, ID::wavefoldMix,      (float) jnum(v, "WavefoldMix",      rawF(a, ID::wavefoldMix)));

        setRaw(a, ID::bitcrushOn,   jbool(v, "BitcrushEnabled", rawB(a, ID::bitcrushOn)) ? 1.f : 0.f);
        setRaw(a, ID::bitcrushBits, (float) jint(v, "BitcrushBits", rawI(a, ID::bitcrushBits)));
        setRaw(a, ID::bitcrushRate, (float) jint(v, "BitcrushRate", rawI(a, ID::bitcrushRate)));
        setRaw(a, ID::bitcrushMix,  (float) jnum(v, "BitcrushMix",  rawF(a, ID::bitcrushMix)));

        setRaw   (a, ID::phaserOn,       jbool(v, "PhaserEnabled", rawB(a, ID::phaserOn)) ? 1.f : 0.f);   // Feature 2; missing => off
        setChoice(a, ID::phaserType, kPhaserType, v["PhaserType"], rawI(a, ID::phaserType));
        setRaw   (a, ID::phaserRate,     (float) jnum(v, "PhaserRate",     rawF(a, ID::phaserRate)));
        setRaw   (a, ID::phaserDepth,    (float) jnum(v, "PhaserDepth",    rawF(a, ID::phaserDepth)));
        setRaw   (a, ID::phaserFeedback, (float) jnum(v, "PhaserFeedback", rawF(a, ID::phaserFeedback)));
        setRaw   (a, ID::phaserMix,      (float) jnum(v, "PhaserMix",      rawF(a, ID::phaserMix)));

        setRaw   (a, ID::subOn, jbool(v, "SubEnabled", rawB(a, ID::subOn)) ? 1.f : 0.f);
        setChoice(a, ID::subWave, kSubWave, v["SubWaveform"], rawI(a, ID::subWave));
        // Stored as -1 / -2; map back to choice index 0 / 1.
        setRaw   (a, ID::subOctave, (float) (-jint(v, "SubOctave", -(rawI(a, ID::subOctave) + 1)) - 1));
        setRaw   (a, ID::subLevel, (float) jnum(v, "SubLevel", rawF(a, ID::subLevel)));

        setRaw(a, ID::stereoOn,    jbool(v, "StereoEnabled", rawB(a, ID::stereoOn)) ? 1.f : 0.f);
        setRaw(a, ID::stereoWidth, (float) jnum(v, "StereoWidth", rawF(a, ID::stereoWidth)));
        setRaw(a, ID::stereoTime,  (float) jnum(v, "StereoTime",  rawF(a, ID::stereoTime)));

        setRaw(a, ID::compOn,        jbool(v, "CompEnabled", rawB(a, ID::compOn)) ? 1.f : 0.f);   // append-only; missing => off
        setRaw(a, ID::compThreshold, (float) jnum(v, "CompThreshold", rawF(a, ID::compThreshold)));
        setRaw(a, ID::compRatio,     (float) jnum(v, "CompRatio",     rawF(a, ID::compRatio)));
        setRaw(a, ID::compAttack,    (float) jnum(v, "CompAttack",    rawF(a, ID::compAttack)));
        setRaw(a, ID::compRelease,   (float) jnum(v, "CompRelease",   rawF(a, ID::compRelease)));
        setRaw(a, ID::compMakeup,    (float) jnum(v, "CompMakeup",    rawF(a, ID::compMakeup)));

        // Modulation matrix (Epic 8; append-only; missing => Off/0, ModMatrixOn missing => on).
        setRaw(a, ID::modMatrixOn, jbool(v, "ModMatrixOn", rawB(a, ID::modMatrixOn)) ? 1.f : 0.f);
        for (int n = 1; n <= ModMatrixConfig::kNumSlots; ++n)
        {
            const juce::String p = "ModSlot" + juce::String(n);
            setChoice(a, ID::modSlotSource(n), kModSource, v[juce::Identifier(p + "Source")], rawI(a, ID::modSlotSource(n)));
            // v<3 flat presets predate the matrix entirely: no Module/Param keys. Reset to Off so a
            // reused scratch APVTS never carries a stale routing; migrateSlotTargetsToModuleParam
            // (below) converts any legacy "Target" string when one is present.
            setRaw   (a, ID::modSlotModule(n), 0.0f);   // 0 == "Off"
            setRaw   (a, ID::modSlotParam(n),  0.0f);
            setRaw   (a, ID::modSlotAmount(n), (float) jnum(v, (p + "Amount").toRawUTF8(), rawF(a, ID::modSlotAmount(n))));
        }

        setRaw   (a, ID::arpOn,      jbool(v, "ArpEnabled", rawB(a, ID::arpOn)) ? 1.f : 0.f);
        setRaw   (a, ID::arpRate,    (float) jnum(v, "ArpRate", rawF(a, ID::arpRate)));
        setChoice(a, ID::arpMode, kArpMode, v["ArpMode"], rawI(a, ID::arpMode));
        setRaw   (a, ID::arpOctaves, (float) jint(v, "ArpOctaves", rawI(a, ID::arpOctaves)));
        setRaw   (a, ID::arpGate,    (float) jnum(v, "ArpGate", rawF(a, ID::arpGate)));

        setRaw   (a, ID::glideOn,   jbool(v, "GlideEnabled", rawB(a, ID::glideOn)) ? 1.f : 0.f);   // Feature 4; missing => off
        setRaw   (a, ID::glideTime, (float) jnum(v, "GlideTime", rawF(a, ID::glideTime)));
        setChoice(a, ID::glideMode, kGlideMode, v["GlideMode"], rawI(a, ID::glideMode));   // missing => Mono

        setRaw   (a, ID::pitchEnvOn,     jbool(v, "PitchEnvEnabled", rawB(a, ID::pitchEnvOn)) ? 1.f : 0.f);   // append-only; missing => off
        setRaw   (a, ID::pitchEnvAmount, (float) jnum(v, "PitchEnvAmount", rawF(a, ID::pitchEnvAmount)));
        setRaw   (a, ID::pitchEnvTime,   (float) jnum(v, "PitchEnvTime",   rawF(a, ID::pitchEnvTime)));

        // LFOs — indexed read-back. LFO 1 falls back to the PRE-INDEXING field names
        // ("LfoWaveform" …) so older JASS presets and the current LiveState keep their LFO 1
        // across the rename (C# compatibility dropped 2026-07-18).
        for (int i = 1; i <= kNumLFOs; ++i)
        {
            const juce::String p = "Lfo" + juce::String(i);
            auto pick = [&](const char* suffix, const char* legacy) -> juce::var
            {
                juce::var nv = v[juce::Identifier(p + suffix)];
                if (! nv.isVoid()) return nv;
                return (i == 1) ? v[juce::Identifier(legacy)] : juce::var();
            };
            setChoice(a, ID::lfoWave(i), kLfoWave, pick("Waveform", "LfoWaveform"), rawI(a, ID::lfoWave(i)));
            setChoiceOrOff(a, ID::lfoOn(i), ID::lfoTarget(i), kLfoTarget, pick("Target", "LfoTarget"));
            if (juce::var rv = pick("Rate",  "LfoRate");  ! rv.isVoid()) setRaw(a, ID::lfoRate(i),  (float) (double) rv);
            if (juce::var dv = pick("Depth", "LfoDepth"); ! dv.isVoid()) setRaw(a, ID::lfoDepth(i), (float) (double) dv);
            setChoice(a, ID::lfoSyncDiv(i), SyncDivision::kNames, pick("SyncDiv", "LfoSyncDiv"), rawI(a, ID::lfoSyncDiv(i)));
        }

        setRaw(a, ID::delayOn,       jbool(v, "DelayEnabled", rawB(a, ID::delayOn)) ? 1.f : 0.f);
        setRaw(a, ID::delayTime,     (float) jnum(v, "DelayTime",     rawF(a, ID::delayTime)));
        setRaw(a, ID::delayFeedback, (float) jnum(v, "DelayFeedback", rawF(a, ID::delayFeedback)));
        setRaw(a, ID::delayMix,      (float) jnum(v, "DelayMix",      rawF(a, ID::delayMix)));
        setChoice(a, ID::delaySyncDiv, SyncDivision::kNames, v["DelaySyncDiv"], rawI(a, ID::delaySyncDiv));   // Tempo-Sync; missing => Free

        setRaw(a, ID::chorusOn,    jbool(v, "ChorusEnabled", rawB(a, ID::chorusOn)) ? 1.f : 0.f);
        setRaw(a, ID::chorusRate,  (float) jnum(v, "ChorusRate",  rawF(a, ID::chorusRate)));
        setRaw(a, ID::chorusDepth, (float) jnum(v, "ChorusDepth", rawF(a, ID::chorusDepth)));
        setRaw(a, ID::chorusMix,   (float) jnum(v, "ChorusMix",   rawF(a, ID::chorusMix)));
        setRaw(a, ID::chorusType,  0.0f);   // 21.18: a flat file is from before TYPE - it played the Chorus

        setRaw(a, ID::reverbOn,   jbool(v, "ReverbEnabled", rawB(a, ID::reverbOn)) ? 1.f : 0.f);
        setRaw(a, ID::reverbRoom, (float) jnum(v, "ReverbRoomSize", rawF(a, ID::reverbRoom)));
        setRaw(a, ID::reverbDamp, (float) jnum(v, "ReverbDamping",  rawF(a, ID::reverbDamp)));
        setRaw(a, ID::reverbMix,  (float) jnum(v, "ReverbMix",      rawF(a, ID::reverbMix)));

        setRaw(a, ID::karplusOn,      jbool(v, "KarplusEnabled", rawB(a, ID::karplusOn)) ? 1.f : 0.f);
        setRaw(a, ID::karplusFreq,    (float) jnum(v, "KarplusFrequency", rawF(a, ID::karplusFreq)));
        setRaw(a, ID::karplusAmp,     (float) jnum(v, "KarplusAmplitude", rawF(a, ID::karplusAmp)));
        setRaw(a, ID::karplusDamping, (float) jnum(v, "KarplusDamping",   rawF(a, ID::karplusDamping)));
        setRaw(a, ID::karplusStretch, (float) jnum(v, "KarplusStretch",   rawF(a, ID::karplusStretch)));

        setChoiceOrOff(a, ID::noiseOn, ID::noiseType, kNoiseType, v["NoiseType"]);
        setRaw(a, ID::noiseAmp, (float) jnum(v, "NoiseAmplitude", rawF(a, ID::noiseAmp)));

        setRaw(a, ID::wavetableOn,        jbool(v, "WavetableEnabled", rawB(a, ID::wavetableOn)) ? 1.f : 0.f);
        setRaw(a, ID::wavetableBank,      (float) jint(v, "WavetableBankIndex",    rawI(a, ID::wavetableBank)));
        setRaw(a, ID::wavetablePosition,  (float) jnum(v, "WavetablePosition",     rawF(a, ID::wavetablePosition)));
        setRaw(a, ID::wavetableFreq,      (float) jnum(v, "WavetableFrequency",    rawF(a, ID::wavetableFreq)));
        setRaw(a, ID::wavetableAmp,       (float) jnum(v, "WavetableAmplitude",    rawF(a, ID::wavetableAmp)));
        setRaw(a, ID::wavetableUniVoices, (float) jint(v, "WavetableUnisonVoices", rawI(a, ID::wavetableUniVoices)));
        setRaw(a, ID::wavetableUniDetune, (float) jnum(v, "WavetableUnisonDetune", rawF(a, ID::wavetableUniDetune)));

        // Rack layout (Story 4.3): layer the "RackLayout" field onto the factory-cleared
        // property (baseline set above). Absent ⇒ stays factory-default. The editor re-applies
        // it via Rack::reloadLayoutFromState() after a load.
        if (v.hasProperty("RackLayout"))
            a.state.setProperty(juce::Identifier("rackLayout"), juce::JSON::toString(v["RackLayout"]), nullptr);

        if (hooks(a).setPresetLoading) hooks(a).setPresetLoading(false);
    }

    // ── Import (nested v3 — the live reader) ──
    // MOD MATRIX "Slots" from the v9 ARRAY (see writePatchExtras): rebuild the flat keys the spec
    // pass understands and run it on just that module — the label → index mapping keeps living in
    // ModuleRegistry. `prefix` picks the layer (AD-16): "" = A, "b" = B. Older files carry the flat
    // keys directly and were read by the spec pass already.
    inline void readMatrixSlots (APVTS& a, const juce::String& prefix, const juce::var& src)
    {
        auto* mod = src["ModMatrix"].getDynamicObject();
        if (mod == nullptr)
            return;
        auto* slots = mod->getProperty("Slots").getArray();
        if (slots == nullptr)
            return;
        auto* flat = new juce::DynamicObject();
        for (int n = 0; n < slots->size(); ++n)
        {
            const auto& sl = slots->getReference(n);
            if (! sl.isObject()) continue;
            const juce::String k = "Slot" + juce::String(n + 1);
            flat->setProperty(k + "Source", sl["Source"]);
            flat->setProperty(k + "Module", sl["Module"]);
            flat->setProperty(k + "Param",  sl["Param"]);   // "ParamName" is reader-only
            flat->setProperty(k + "Amount", sl["Amount"]);
            if (! sl["Quant"].isVoid())
                flat->setProperty(k + "Quant", sl["Quant"]);   // omitted = "Off" (default)
        }
        auto* rt = new juce::DynamicObject();
        rt->setProperty("ModMatrix", juce::var(flat));
        if (prefix.isEmpty()) Modules::readState(a, juce::var(rt));
        else                  Modules::readLayerState(a, prefix, juce::var(rt));
    }

    // The STEP SEQ content of one layer's "StepSeq" object into lane `lane`'s figure (Story 21.8;
    // the reader half of writeStepSeqContent). Returns the stored latch root, -1 = none.
    inline int readStepSeqContent (APVTS& a, int lane, const juce::var& seqObj)
    {
        jassert (lane >= 0 && lane < PatternStore::kStepLanes);
        lane = juce::jlimit (0, PatternStore::kStepLanes - 1, lane);
        // STEP SEQ steps into the PatternStore (AD-14). A v7+ file carries the ARRAY of note
        // objects (see toVar): the absolute "Note" minus the file's latch root (C3 = 48 when
        // none) restores the engine's offset; "Name" is readability only and deliberately
        // ignored — the number is canonical. A pre-v7 file carries flat Pitch<n>/Step<n> keys —
        // until 18.5 the spec pass read those as parameters; now this is their one reader.
        int latch = -1;
        if (auto* seq = seqObj.getDynamicObject())
        {
            if (seq->hasProperty ("LatchRoot"))
                latch = (int) seq->getProperty ("LatchRoot");
            const int ref = seq->hasProperty("LatchRoot")
                                ? juce::jlimit(0, 127, (int) seq->getProperty("LatchRoot")) : 48;
            StepPattern* fig = hooks(a).patterns != nullptr ? &hooks(a).patterns->steps[(size_t) lane] : nullptr;
            if (auto* steps = seq->getProperty("Steps").getArray())
            {
                for (int s = 0; fig != nullptr && s < juce::jmin((int) StepPattern::kMaxSteps, steps->size()); ++s)
                {
                    const auto& st = steps->getReference(s);
                    if (! st.isObject()) continue;
                    fig->setOn    (s, (bool) st["On"]);
                    fig->setPitch (s, juce::jlimit(StepPattern::kPitchMin, StepPattern::kPitchMax, (int) st["Note"] - ref));
                    fig->setAccent(s, (bool) st["Accent"]);
                    // v8 gate (15.7): a number is a percent, the two names are the top of the
                    // continuum; missing (every v7 file) ⇒ 100 = the pre-15.7 behaviour.
                    int sg = StepPattern::kGateDefault;
                    if (const auto gv = st["Gate"]; gv.isString())
                        sg = gv.toString().equalsIgnoreCase("SLIDE") ? StepPattern::kGateSlide
                           : gv.toString().equalsIgnoreCase("TIE")   ? StepPattern::kGateTie : StepPattern::kGateDefault;
                    else if (gv.isInt() || gv.isInt64() || gv.isDouble())
                        sg = juce::jlimit(StepPattern::kGateMin, 100, (int) gv);
                    fig->setGate(s, sg);
                }
            }
            else if (fig != nullptr)
            {
                // Pre-v7 flat keys: "Pitch<n>" (offset), "Step<n>" (on), and — from the short
                // window between 15.2 and v7 — "Accent<n>" / "Gate<n>". Keys are contiguous from 1.
                for (int s = 1; s <= StepPattern::kMaxSteps; ++s)
                {
                    const juce::Identifier kp ("Pitch" + juce::String(s)), ko ("Step" + juce::String(s)),
                                           ka ("Accent" + juce::String(s)), kg ("Gate" + juce::String(s));
                    if (! seq->hasProperty(kp) && ! seq->hasProperty(ko)) break;
                    if (seq->hasProperty(kp)) fig->setPitch (s - 1, (int) seq->getProperty(kp));
                    if (seq->hasProperty(ko)) fig->setOn    (s - 1, (bool) seq->getProperty(ko));
                    if (seq->hasProperty(ka)) fig->setAccent(s - 1, (bool) seq->getProperty(ka));
                    if (seq->hasProperty(kg)) fig->setGate  (s - 1, (int) seq->getProperty(kg));
                }
            }
        }

        return latch;
    }

    // `keepLayerB` (a single-layer LOAD, see loadPreset): layer B is left exactly as it is - its
    // parameters are not reset, its figure and latch not touched - so a figure running in B keeps
    // running through the load instead of being stopped and re-latched (review 2026-11-24).
    inline void applyVar(APVTS& a, const juce::var& v, bool keepLayerB = false)
    {
        if (! v.isObject())
            return;
        const int fileVersion = (int) v.getProperty("FormatVersion", 1);
        const juce::String bp (Modules::kLayerBPrefix);
        const int laneB = laneOfPrefix(bp);
        auto isLayerBParam = [&bp] (const juce::String& id)
        { return id.startsWith(bp) && Modules::isLayeredParamId(id.substring(bp.length())); };
        // Couplings off while the snapshot lands (see setPresetLoading) — the writes below would
        // otherwise fire them hundreds of times against half-applied intermediate states.
        if (hooks(a).setPresetLoading) hooks(a).setPresetLoading(true);
        // A preset is a COMPLETE snapshot: factory-reset every parameter first, then layer the
        // file's values on top (missing field => factory default). Clear the rack-layout baseline.
        for (auto* p : a.processor.getParameters())
        {
            if (auto* rp = dynamic_cast<juce::RangedAudioParameter*>(p); rp != nullptr
                && ((keepLayerB && isLayerBParam(rp->paramID)) || rp->paramID == ID::percLane))
                continue;   // 16.4: PERC's selected lane is view state, a load does not move it
            p->setValueNotifyingHost(p->getDefaultValue());
        }
        a.state.removeProperty(juce::Identifier("rackLayout"), nullptr);
        forgetChorusMemory(a, {});
        if (! keepLayerB)
            forgetChorusMemory(a, Modules::kLayerBPrefix);
        clearMissingSets(a, true, ! keepLayerB, true);
        if (hooks(a).patterns)   // AD-14: part of the snapshot too
        {
            hooks(a).patterns->perc.clear();
            for (int lane = 0; lane < PatternStore::kStepLanes; ++lane)
                if (! (keepLayerB && lane == laneB))
                    hooks(a).patterns->steps[(size_t) lane].clear();
        }

        // v11 groups the file by layer ("Instrument", "LayerA", "LayerB"); up to v10 the instrument
        // AND layer A sat on the root. Everything below reads from `instSrc` / `layerASrc`, which
        // are the root itself for an older file.
        const bool grouped = v["Instrument"].isObject() && v["LayerA"].isObject();
        const juce::var instSrc   = grouped ? v["Instrument"] : v;
        const juce::var layerASrc = grouped ? v["LayerA"]     : v;
        if (grouped)
        {
            Modules::readInstrumentState(a, instSrc);
            Modules::readLayerState(a, {}, layerASrc);
        }
        else
            Modules::readState(a, v);   // each module reads its own nested object (spec-driven)
        // v11 (Story 21.8): STEP SEQ and ARP were instrument modules with a TARGET. A patch module
        // a v11 file still keeps in "Instrument" is read into the layer(s) its "LayerTarget" named —
        // Auto / A / none: layer A; B: layer B; A+B: both — once, here. Generic over the layered
        // modules; only those two ever lived there. Gated on the file version (house rule for
        // migration passes): only a v11 file has them there.
        std::vector<int> legacyLanes;   // the lanes the v11 STEP SEQ goes to (content, below)
        if (grouped && fileVersion == 11)
            for (const auto& obj : Modules::layeredPersistObjects())
                if (! layerASrc[juce::Identifier (obj)].isObject() && instSrc[juce::Identifier (obj)].isObject())
                {
                    const juce::String target = instSrc[juce::Identifier (obj)]["LayerTarget"].toString();
                    std::vector<int> lanes;
                    if (target == "B")        lanes = { 1 };
                    else if (target == "A+B") lanes = { 0, 1 };
                    else                      lanes = { 0 };
                    if (keepLayerB) lanes.erase(std::remove(lanes.begin(), lanes.end(), laneB), lanes.end());
                    for (const int lane : lanes)
                        Modules::readLayerModule(a, prefixOfLane(lane), obj, instSrc);
                    if (obj == "StepSeq") legacyLanes = lanes;
                }
        // Files written while LAYERS had a B ON switch (develop, 2026-11-16 only): B ON + "Split" is
        // SPLIT, anything else is no split (the read above matched "Split" in the new list already —
        // B off must undo that).
        if (auto* lay = instSrc["Layers"].getDynamicObject(); fileVersion == 11 && lay != nullptr && lay->hasProperty("BOn"))
            if (auto* p = a.getParameter(ID::layerMode))
            {
                const bool split = (bool) lay->getProperty("BOn") && lay->getProperty("Mode").toString() == "Split";
                p->setValueNotifyingHost(p->convertTo0to1(split ? 2.0f : 0.0f));
            }
        // MODE is only Split on / off since 2026-11-23: what plays outside a Split is the A / B
        // selection, so a stored "Dual" reads as no split (the selection survives every load).
        if (auto* p = a.getParameter(ID::layerMode); p != nullptr && juce::roundToInt(p->convertFrom0to1(p->getValue())) == 1)
            p->setValueNotifyingHost(p->convertTo0to1(0.0f));

        // STEP SEQ content per lane (Story 21.8): a v12 file carries it in each layer's "StepSeq";
        // a v11 file in "Instrument" — moved to the layer(s) its TARGET named, just above; a file up
        // to v10 on the root, which is layer A's source. See readStepSeqContent.
        int laneLatch[PatternStore::kStepLanes];
        for (auto& l : laneLatch) l = -1;
        if (const auto seqA = layerASrc["StepSeq"]; seqA.isObject())
            laneLatch[0] = readStepSeqContent(a, 0, seqA);
        for (const int lane : legacyLanes)
            laneLatch[lane] = readStepSeqContent(a, lane, instSrc["StepSeq"]);

        // PERC "Lanes" / MOD MATRIX "Slots" from the v9 ARRAYS (see toVar): rebuild the flat keys
        // the spec pass understands and run it again on just that one module — so the mapping
        // (choice label → index, clamping, legacyPersistKey) keeps living in exactly one place,
        // ModuleRegistry::readState. Older files carry the flat keys directly and were already
        // read by the spec pass above; a v9 file has no flat keys, so nothing is read twice.
        {
            auto respell = [&a](const char* object, juce::DynamicObject* flat)
            {
                auto* rt = new juce::DynamicObject();
                rt->setProperty(object, juce::var(flat));
                Modules::readState(a, juce::var(rt));
            };
            if (auto* mod = instSrc["Perc"].getDynamicObject())
            {
                if (auto* lanes = mod->getProperty("Lanes").getArray())
                {
                    auto* flat = new juce::DynamicObject();
                    for (int l = 0; l < lanes->size(); ++l)
                    {
                        const auto& ln = lanes->getReference(l);
                        if (! ln.isObject()) continue;
                        const juce::String L(l + 1);
                        flat->setProperty("Note" + L, ln["Note"]);
                        flat->setProperty("Amp"  + L, ln["Amp"]);
                        if (! ln["Pan"].isVoid())
                            flat->setProperty("Pan" + L, ln["Pan"]);   // omitted = centred (default)
                        // The row goes to the PatternStore (AD-14), not through the spec pass:
                        // the cells are no parameters any more.
                        if (hooks(a).patterns)
                        {
                            hooks(a).patterns->perc.setLaneString(l, ln["Steps"].toString());
                            // 22.10: missing "Vel" = every hit at full strength.
                            hooks(a).patterns->perc.setLaneVelString(l, ln["Vel"].toString());
                        }
                    }
                    respell("Perc", flat);
                }
                else if (hooks(a).patterns)
                {
                    // Pre-v9 file: the grid as flat "Step<lane>_<step>" keys. Until 18.5 the spec
                    // pass read them as parameters; now this is their one reader. Files of that
                    // age hold at most 48 steps, but the loop takes whatever is there.
                    for (int l = 1; l <= PercPattern::kLanes; ++l)
                        for (int s = 1; s <= PercPattern::kMaxSteps; ++s)
                        {
                            const juce::Identifier key ("Step" + juce::String(l) + "_" + juce::String(s));
                            if (! mod->hasProperty(key)) break;   // keys are contiguous from 1
                            hooks(a).patterns->perc.set(l - 1, s - 1, (bool) mod->getProperty(key));
                        }
                }
            }
            readMatrixSlots(a, {}, layerASrc);   // layer A
        }

        if (v.hasProperty("RackLayout"))
            a.state.setProperty(juce::Identifier("rackLayout"), juce::JSON::toString(v["RackLayout"]), nullptr);

        // SAMPLER (Story 12.1): the SET param is a session-local index, so the preset also carries
        // the selected sample's NAME ("Sampler.File", written by toVar). Re-resolve it: already
        // loaded => re-select; else load "<name>.*" from %AppData%\JASS\Samples — or, since 12.2,
        // the subfolder "<name>\" holding a multisample set. Missing source => the combo stays
        // where the index landed (documented: samples live in the Samples folder).
        // Message-thread only (applyVar always is), like every store load.
        // One routine, two instruments (Story 16.1): the SAMPLER's SET and PERC's KIT are both
        // session-local indices into the same store, so both persist a NAME and both re-resolve it
        // the same way. A patch can now be waiting for TWO sets at once — an instrument and a drum
        // kit — which is why this resolves both instead of returning after the first request.
        // `valueOffset` is 1 for PERC, whose KIT counts from 1 so that 0 can mean "no kit".
        auto resolveSet = [&a] (const juce::var& src, const char* object, const char* field,
                                const char* paramId, juce::String& pending, int valueOffset = 0)
        {
            auto* mod = src[object].getDynamicObject();
            if (mod == nullptr)
                return;
            // Not in the store yet ⇒ the background loader (12.6) fetches it instead of decoding
            // it here — a grand piano is several hundred MB, and doing that on the message thread
            // is what kept the window from appearing for ten seconds. See resolveSetByName.
            resolveSetByName (a, mod->getProperty (field).toString(), paramId, pending, valueOffset);
        };
        resolveSet (layerASrc, "Sampler", "File", ID::samplerSet, hooks(a).pendingSamplerSetName);
        resolveSet (instSrc,   "Perc",    "File", ID::percKit,    hooks(a).pendingPercKitName, 1);
        // 21.19: VOCODER's word. A file without one (every preset before this story) must also END
        // what the previous sound was still waiting for - see resolveWord.
        resolveWord (a, layerASrc, {});

        // Layer B (AD-16, Story 21.5): the patch modules under "LayerB", same names as on the root.
        // Missing ⇒ B is a fresh layer: its Init sound (RESET's bass, 2026-11-18), not the bare
        // declared defaults — toVar leaves an untouched Init B out of the file, so this is what
        // brings it back (a LiveState after a restart, a DAW-less round trip). A LOAD from the
        // header keeps the player's B instead (loadPreset), whatever this sets.
        if (keepLayerB)
        {
            // the player's B stays as it is (loadPreset, single-layer file)
        }
        else if (const auto lb = v["LayerB"]; lb.isObject())
        {
            Modules::readLayerState(a, Modules::kLayerBPrefix, lb);
            readMatrixSlots(a, Modules::kLayerBPrefix, lb);
            if (const auto seqB = lb["StepSeq"]; seqB.isObject())
                laneLatch[1] = readStepSeqContent(a, 1, seqB);   // 21.8
            resolveSet (lb, "Sampler", "File", (juce::String (Modules::kLayerBPrefix) + ID::samplerSet).toRawUTF8(),
                        hooks(a).pendingBSamplerSetName);
            resolveWord (a, lb, Modules::kLayerBPrefix);   // 21.19
        }
        else if (hooks(a).factoryValue01)
        {
            for (const auto& id : Modules::layeredParamIds())
            {
                const juce::String bid = juce::String (Modules::kLayerBPrefix) + id;
                if (const float f = hooks(a).factoryValue01 (bid); f >= 0.0f)
                    if (auto* p = a.getParameter (bid))
                        p->setValueNotifyingHost (f);
            }
            resolveWordByName (a, {}, Modules::kLayerBPrefix);   // 21.19: a fresh B waits for no word
        }

        // STEP SEQ latch (15.5): a patch saved with a figure running comes back running, on the note
        // it was running on. Missing field ⇒ -1 ⇒ no latch, which also CLEARS whatever the previous
        // patch left playing — switching presets must never leave a figure sounding under the new
        // patch. Presets written before this field behave exactly as they did.
        // 21.8: per lane — each layer's figure comes back running (or stopped) on its own.
        if (hooks(a).applySeqLatchRoot)
            for (int lane = 0; lane < PatternStore::kStepLanes; ++lane)
                if (! (keepLayerB && lane == laneB))   // a kept B keeps its running figure
                    hooks(a).applySeqLatchRoot (lane, laneLatch[lane]);

        if (hooks(a).setPresetLoading) hooks(a).setPresetLoading(false);   // couplings live again — for GESTURES
    }

    // v3→v4 step: fold each enabled LFO's (now UI-less) built-in TARGET into a free MOD MATRIX slot,
    // so patches that routed an LFO via its own target keep working now that LFOs are pure sources.
    // Operates on the already-loaded apvts. LFO target index i (0=Frequency…) maps to matrix target
    // i+1 (== LFOTarget); the LFO's ModSource is kLfoSrc[i]. Skips if no slot is free.
    inline void migrateLfoTargetsToSlots(APVTS& a)
    {
        using namespace detail;
        static constexpr int kLfoSrc[kNumLFOs] = { (int) ModSource::LFO1, (int) ModSource::LFO2,
                                                   (int) ModSource::LFO3, (int) ModSource::LFO4 };
        bool migratedAny = false;
        for (int i = 1; i <= kNumLFOs; ++i)
        {
            if (! rawB(a, ID::lfoOn(i))) continue;                 // LFO off => nothing was routing
            const int matrixTgt = rawI(a, ID::lfoTarget(i)) + 1;   // LFO target idx -> LFOTarget
            const auto mp = ModDest::fromLegacyTarget(matrixTgt);  // v5: LFOTarget -> (module, param)
            for (int n = 1; n <= ModMatrixConfig::kNumSlots; ++n)
            {
                if (rawI(a, ID::modSlotModule(n)) != 0) continue;  // slot occupied (module != Off)
                setRaw(a, ID::modSlotSource(n), (float) kLfoSrc[i - 1]);
                setRaw(a, ID::modSlotModule(n), (float) mp.module);
                setRaw(a, ID::modSlotParam(n),  (float) mp.param);
                setRaw(a, ID::modSlotAmount(n), 1.0f);
                migratedAny = true;
                break;
            }
        }
        // An LFO's built-in target used to modulate INDEPENDENTLY of the MOD MATRIX master switch.
        // Now the matrix is the only route, so a patch that relied on that routing (ModMatrixOn was
        // often false) must have the matrix turned ON — otherwise the migrated slot is silent and the
        // preset loses its modulation (e.g. Helikopter's amp chop, whuwhu's pitch wobble).
        if (migratedAny)
            setRaw(a, ID::modMatrixOn, 1.0f);
    }

    // v4→v5 step: the matrix DEST used to be a single "SlotNTarget" LFOTarget string. Convert each
    // present legacy target into the new MODULE + PARAM pair (global Pitch/Amp/Detune → "Alle OSC",
    // so old patches keep their all-oscillator behaviour). Reads the ORIGINAL parsed file `v`; the
    // spec-driven readState already reset Module/Param to Off (their keys are absent in a v4 file).
    inline void migrateSlotTargetsToModuleParam(APVTS& a, const juce::var& v)
    {
        using namespace detail;
        const auto mm = v[juce::Identifier("ModMatrix")];
        if (! mm.isObject()) return;   // no nested matrix object (pre-v4 / flat) — nothing to convert
        for (int n = 1; n <= ModMatrixConfig::kNumSlots; ++n)
        {
            const juce::var tv = mm[juce::Identifier("Slot" + juce::String(n) + "Target")];
            if (! tv.isString()) continue;                         // slot carried no legacy target
            const int legacy = kLfoTarget.indexOf(tv.toString());  // target string -> LFOTarget index
            if (legacy <= 0) continue;                             // 0 / unknown == Off (slot inactive)
            const auto mp = ModDest::fromLegacyTarget(legacy);
            setRaw(a, ID::modSlotModule(n), (float) mp.module);
            setRaw(a, ID::modSlotParam(n),  (float) mp.param);
        }
    }

    // v5→v6 step: the MOD MATRIX modules + params were reordered A→Z (ModMatrixCatalog). Modules
    // persist as a string (self-correcting on load), but PARAM persists as an INT index — so a v5
    // file's SlotNParam points into the OLD (append-order) param list and must be remapped to the new
    // alphabetical index. The v5 param order was append-only stable, so this table interprets every
    // v5 file (early or late in the session) correctly. Demos are v4 → handled by fromLegacyTarget.
    inline int v5ParamRemap (const juce::String& moduleLabel, int oldIdx)
    {
        using T = LFOTarget;
        static const std::vector<T> oscOrder  { T::Frequency, T::Amplitude, T::OscDetune, T::OscFeedback, T::OscVoices };
        static const std::vector<T> wtOrder   { T::WavetablePosition, T::WavetableFreq, T::WavetableAmp, T::WavetableVoices, T::WavetableDetune };
        static const std::vector<T> filtOrder { T::FilterCutoff, T::FilterResonance };
        static const std::vector<T> formOrder { T::FormantVowel, T::FormantReso, T::FormantMix };
        static const std::vector<T> foldOrder { T::WavefolderDrive, T::WavefolderSym, T::WavefolderMix };
        static const std::vector<T> distOrder { T::DistortionDrive, T::DistortionMix };
        static const std::vector<T> crushOrd  { T::BitcrushMix, T::BitcrushBits, T::BitcrushRate };
        static const std::vector<T> chorOrder { T::ChorusDepth, T::ChorusRate, T::ChorusMix };
        static const std::vector<T> delOrder  { T::DelayTime, T::DelayMix, T::DelayFeedback };
        static const std::vector<T> revOrder  { T::ReverbMix, T::ReverbRoom, T::ReverbDamp };
        static const std::vector<T> subOrder  { T::SubLevel };
        const std::vector<T>* ord = nullptr;
        if      (moduleLabel.startsWith ("OSC") || moduleLabel == "Alle OSC") ord = &oscOrder;
        else if (moduleLabel == "WAVETABLE")  ord = &wtOrder;
        else if (moduleLabel == "FILTER")     ord = &filtOrder;
        else if (moduleLabel == "FORMANT")    ord = &formOrder;
        else if (moduleLabel == "WAVEFOLD")   ord = &foldOrder;
        else if (moduleLabel == "DISTORTION") ord = &distOrder;
        else if (moduleLabel == "BITCRUSH")   ord = &crushOrd;
        else if (moduleLabel == "CHORUS")     ord = &chorOrder;
        else if (moduleLabel == "DELAY")      ord = &delOrder;
        else if (moduleLabel == "REVERB")     ord = &revOrder;
        else if (moduleLabel == "SUB")        ord = &subOrder;
        if (ord == nullptr || oldIdx < 0 || oldIdx >= (int) ord->size())
            return oldIdx;                                   // unknown module / out of range → leave as-is
        const T target = (*ord)[(size_t) oldIdx];
        const int m = ModDest::moduleIndexForLabel (moduleLabel.toRawUTF8());
        if (m < 0) return oldIdx;
        for (int p = 0; p < ModDest::numParams (m); ++p)     // find the target's NEW alphabetical index
            if (ModDest::targetOf (m, p) == target) return p;
        return oldIdx;
    }

    inline void migrateV5ParamOrder (APVTS& a, const juce::var& v)
    {
        using namespace detail;
        const auto mm = v[juce::Identifier ("ModMatrix")];
        if (! mm.isObject()) return;
        for (int n = 1; n <= ModMatrixConfig::kNumSlots; ++n)
        {
            const juce::var modV = mm[juce::Identifier ("Slot" + juce::String (n) + "Module")];
            if (! modV.isString()) continue;   // not a v5 file (v4 has SlotNTarget; pre-v4 has nothing)
            const int oldIdx = (int) mm[juce::Identifier ("Slot" + juce::String (n) + "Param")];
            setRaw (a, ID::modSlotParam (n), (float) v5ParamRemap (modV.toString(), oldIdx));
        }
    }

    // One-time conversion at startup: bring every preset (+ LiveState) up to the current format.
    // v<3 flat => nested (via the legacy flat reader); v3 => fold LFO targets into matrix slots.
    // Loads into `a` as scratch, then re-saves. Idempotent (skips current-version files). Call BEFORE
    // the normal LiveState load — the scratch mutation of `a` is then overwritten by that load.
    inline void convertOldPresets(APVTS& a)
    {
        auto files = presetsFolder().findChildFiles(juce::File::findFiles, false, "*.jass");
        files.add(liveStateFile());
        const juce::File backupDir = jassFolder().getChildFile("PresetsBackup");   // safety net
        for (const auto& f : files)
        {
            if (! f.existsAsFile()) continue;
            auto v = juce::JSON::parse(f.loadFileAsString());
            if (! v.isObject()) continue;
            const int ver = (int) v.getProperty("FormatVersion", 1);
            if (ver >= kFormatVersion) continue;   // already current
            backupDir.createDirectory();
            f.copyFileTo(backupDir.getChildFile(f.getFileName()));   // keep the original, just in case
            if (ver < 3) applyVarFlatLegacy(a, v);                   // flat -> apvts (scratch)
            else         applyVar(a, v);                             // nested v3 -> apvts (scratch)
            // Version-GATED, not just content-guarded (bug found at the v9 bump, 2026-08-29): the
            // v5 remap's own check — "SlotNModule is a string" — is true for every v6+ file too,
            // so from the v7 bump on each conversion re-applied the v5→v6 permutation to already
            // -sorted indices and rotated matrix targets (Alle OSC: FREQ→FB→DETUNE→AMP→…).
            if (ver < 5) migrateSlotTargetsToModuleParam(a, v);      // v4 files only: SlotNTarget -> Module+Param
            if (ver < 6) migrateV5ParamOrder(a, v);                  // v5 files only: SlotNParam int -> A→Z reorder
            if (ver < 4) migrateLfoTargetsToSlots(a);                // v3→v4 ONLY: v4+ already route LFOs
                                                                     // via the matrix — re-folding doubles them
            const auto name = v.getProperty("Name", f.getFileNameWithoutExtension()).toString();
            const bool mod  = (bool) v.getProperty("Modified", false);
            saveToFile(a, f, name, mod);                             // re-save at the current version
        }
    }

    // Outcome of a preset load. `ok`=false means the file was missing or not a valid JASS
    // preset (caller should report it loudly, not silently fall back to defaults). `migrated`
    // is set when the file was an older FormatVersion and was upgraded in place (a backup was
    // written to jassFolder()/PresetsBackup first). `fileVersion` is the version read from disk.
    struct LoadResult
    {
        bool ok = false;
        int  fileVersion = 0;
        bool migrated = false;
    };

    inline LoadResult loadFromFile(APVTS& a, const juce::File& file, bool keepLayerB = false)
    {
        LoadResult r;
        if (! file.existsAsFile())
            return r;
        auto v = juce::JSON::parse(file.loadFileAsString());
        if (! v.isObject())
            return r;   // corrupt / not JSON / not an object → ok stays false (loud fail upstream)

        r.fileVersion = (int) v.getProperty("FormatVersion", 1);

        if (r.fileVersion < kFormatVersion)
        {
            // Older format: back up the original BEFORE we rewrite it, then migrate + re-save in
            // place at the current version (same scheme as the startup convertOldPresets). This is
            // the direct-LOAD counterpart to that batch pass, so a hand-picked old file is upgraded
            // dependably instead of silently mis-loading (e.g. a flat file through the nested reader).
            if (! backupsSuspended())
            {
                const juce::File backupDir = jassFolder().getChildFile("PresetsBackup");
                backupDir.createDirectory();
                file.copyFileTo(backupDir.getChildFile(file.getFileName()));
            }

            if (r.fileVersion < 3) applyVarFlatLegacy(a, v);   // flat legacy → apvts
            else                   applyVar(a, v, keepLayerB); // nested v3 → apvts
            // Version-gated like convertOldPresets (see the note there): re-running the v5 remap
            // on a v6+ file rotates the matrix param indices.
            if (r.fileVersion < 5) migrateSlotTargetsToModuleParam(a, v);   // v4 files only
            if (r.fileVersion < 6) migrateV5ParamOrder(a, v);               // v5 files only
            if (r.fileVersion < 4) migrateLfoTargetsToSlots(a);   // v3→v4 ONLY (v4+ re-fold doubles LFOs)

            const auto name = v.getProperty("Name", file.getFileNameWithoutExtension()).toString();
            const bool mod  = (bool) v.getProperty("Modified", false);
            saveToFile(a, file, name, mod);                    // rewrite at the current version
            r.migrated = true;
        }
        else
        {
            applyVar(a, v, keepLayerB);
        }

        r.ok = true;
        return r;
    }

    // ── AD-16: a preset's SOUND into one layer (Story 21.5/21.6) ─────────────────────────────
    // The file's layer A ("LayerA" in v11, the root up to v10) — patch modules, SAMPLER set name,
    // matrix slots, since 21.8 its STEP SEQ figure and latch and its ARP — lands in the layer `prefix`
    // names; the instrument (master bus, PERC, LAYERS) and the other layer stay as they are, so any single-layer
    // preset is layer material. The header's LOAD uses it with B selected. v10 and later only:
    // older files need the migration pass, which rewrites the file (every file in the Presets
    // folder is converted at startup anyway). Message thread.
    inline LoadResult loadIntoLayer(APVTS& a, const juce::File& file, const juce::String& prefix)
    {
        LoadResult r;
        if (! file.existsAsFile())
            return r;
        const auto v = juce::JSON::parse(file.loadFileAsString());
        if (! v.isObject())
            return r;
        r.fileVersion = (int) v.getProperty("FormatVersion", 1);
        if (r.fileVersion < 10)
            return r;   // ok = false: the caller says "open and save it once"
        const juce::var src = (v["Instrument"].isObject() && v["LayerA"].isObject()) ? v["LayerA"] : v;

        if (hooks(a).setPresetLoading) hooks(a).setPresetLoading(true);   // couplings off + voices stopped
        for (const auto& id : Modules::layeredParamIds())   // a layer is a complete snapshot too: defaults first
            if (auto* p = a.getParameter(prefix + id))
                p->setValueNotifyingHost(p->getDefaultValue());
        forgetChorusMemory(a, prefix);
        clearMissingSets(a, prefix.isEmpty(), prefix.isNotEmpty(), false);
        Modules::readLayerState(a, prefix, src);
        // 21.8: a v11 file keeps STEP SEQ and ARP in "Instrument" — they are part of the sound now.
        const juce::var inst = r.fileVersion == 11 ? v["Instrument"] : juce::var();   // v11 only (gated)
        if (inst.isObject())
            for (const auto& obj : Modules::layeredPersistObjects())
                if (! src[juce::Identifier (obj)].isObject() && inst[juce::Identifier (obj)].isObject())
                    Modules::readLayerModule(a, prefix, obj, inst);
        readMatrixSlots(a, prefix, src);
        // ...and the figure with its latch, into this layer's lane.
        {
            const int lane = laneOfPrefix(prefix);
            const juce::var seqSrc = src["StepSeq"].isObject() ? src["StepSeq"] : inst["StepSeq"];
            if (hooks(a).patterns) hooks(a).patterns->steps[(size_t) lane].clear();
            const int latch = seqSrc.isObject() ? readStepSeqContent(a, lane, seqSrc) : -1;
            if (hooks(a).applySeqLatchRoot) hooks(a).applySeqLatchRoot(lane, latch);
        }
        const juce::String setParam = prefix + ID::samplerSet;
        juce::String setName;
        if (auto* mod = src["Sampler"].getDynamicObject())
            setName = mod->getProperty("File").toString();
        if (setName.isNotEmpty())
            resolveSetByName(a, setName, setParam.toRawUTF8(), hooks(a).pendingFor(setParam), 0);
        else
        {
            // The file names no set: a set still being fetched for this layer's PREVIOUS sound
            // must not land on the new one (review 2026-11-18).
            hooks(a).pendingFor(setParam).clear();
            if (hooks(a).cancelSamplerSet) hooks(a).cancelSamplerSet(setParam);
        }
        resolveWord (a, src, prefix);   // 21.19: VOCODER's word of this layer
        if (hooks(a).setPresetLoading) hooks(a).setPresetLoading(false);
        r.ok = true;
        return r;
    }

    // 21.13: what a load into B (loadIntoLayer) leaves behind that the file would bring - its PERC
    // beat (PERC on and a hit in any lane), and its tempo when the file uses it (a beat, its STEP
    // SEQ or ARP on) and it differs from `currentTempo` (MASTER) by more than 0.05 BPM. Pure: the
    // parsed file in, flags out. Root up to v10, "Instrument" / "LayerA" from v11 (v11 also keeps
    // STEP SEQ and ARP in "Instrument").
    struct LayerLoadLeftOut
    {
        bool beat = false, tempo = false;
        bool any() const noexcept { return beat || tempo; }
    };

    inline LayerLoadLeftOut leftOutByLayerLoad (const juce::var& file, double currentTempo)
    {
        LayerLoadLeftOut r;
        if (! file.isObject()) return r;
        const bool grouped = file["Instrument"].isObject() && file["LayerA"].isObject();
        const juce::var inst  = grouped ? file["Instrument"] : file;
        const juce::var layer = grouped ? file["LayerA"]     : file;

        const juce::var perc = inst["Perc"];
        if (perc.isObject() && (bool) perc.getProperty ("Enabled", false))
            if (auto* lanes = perc["Lanes"].getArray())
                for (const auto& ln : *lanes)
                    if (ln["Steps"].toString().containsAnyOf ("Xx")) { r.beat = true; break; }   // the reader takes both

        auto on = [&] (const char* obj)
        {
            for (const auto& src : { layer, inst })
                if (const juce::var m = src[juce::Identifier (obj)]; m.isObject() && (bool) m.getProperty ("Enabled", false))
                    return true;
            return false;
        };
        const bool usesTempo = r.beat || on ("StepSeq") || on ("Arp");
        if (const juce::var master = inst["Master"]; usesTempo && master.isObject() && master.hasProperty ("Tempo"))
            r.tempo = std::abs ((double) master["Tempo"] - currentTempo) > 0.05;
        return r;
    }

    // What a preset LOAD reaches (maintainer 2026-11-16, revised 2026-11-23: "das muss das Preset
    // doch mitbringen, was benoetigt wird"):
    //   a file WITH a layer B — always the whole file, both layers, the instrument and its LAYERS
    //             settings including the A / B selection it was saved with (unless B alone is lit);
    //   a file without B (every older one) — the file's instrument and layer A; layer B stays as it
    //             is (and B's LAYERS settings with it), so a single-layer preset never wipes a B;
    //   B only lit — just the file's sound, into layer B (loadIntoLayer), to build a combination.
    // So the caller only chooses IntoLayerB or not: KeepLayerB and Whole both mean "a normal load",
    // and the FILE decides between them (it has a LayerB or not). They stay two names so a caller
    // can say what it expects - the value itself is not honoured.
    enum class LoadScope { KeepLayerB, IntoLayerB, Whole };

    inline LoadResult loadPreset(APVTS& a, const juce::File& file, LoadScope scope)
    {
        if (scope == LoadScope::IntoLayerB)
            return loadIntoLayer(a, file, Modules::kLayerBPrefix);

        // A file without a layer B (every preset from before AD-16, and one saved with B off and
        // untouched) says nothing about B — so even "the whole file" leaves B as it is, exactly
        // like A only (maintainer 2026-11-18: "alte Presets ueberschreiben immer nur Layer A").
        // Before, A + B reset B to the declared defaults: no oscillators, a silent B in a Split.
        // A two-layer file is a sound made of both layers: it loads whole whatever is lit (2026-11-23).
        scope = juce::JSON::parse(file)["LayerB"].isObject() ? LoadScope::Whole : LoadScope::KeepLayerB;

        // What survives a single-layer load: the selection and every LAYERS setting (split, levels,
        // balance) - restored after the load. Layer B itself is never touched (applyVar's keepLayerB):
        // its parameters, figure and latch stay, so a figure running in B runs on, and its voices are
        // spared the load's voice kill (setLoadKeepsLayerB). A two-layer file brings all of it itself.
        const bool keepB = (scope == LoadScope::KeepLayerB);
        std::vector<std::pair<juce::String, float>> keep;
        auto keepId = [&] (const juce::String& id) { if (auto* p = a.getParameter(id)) keep.push_back({ id, p->getValue() }); };
        if (keepB)
            for (const char* id : { ID::layerFocus, ID::layerMode, ID::splitNote, ID::layerALevel, ID::layerBLevel,
                                    ID::layerAPan, ID::layerBPan })
                keepId(id);

        if (hooks(a).setLoadKeepsLayerB) hooks(a).setLoadKeepsLayerB(keepB);
        const auto r = loadFromFile(a, file, keepB);
        if (r.ok && ! keep.empty())
        {
            if (hooks(a).setPresetLoading) hooks(a).setPresetLoading(true);   // the restore is no gesture either
            for (const auto& [id, v01] : keep)
                if (auto* p = a.getParameter(id))
                    p->setValueNotifyingHost(v01);
            if (hooks(a).setPresetLoading) hooks(a).setPresetLoading(false);
        }
        if (hooks(a).setLoadKeepsLayerB) hooks(a).setLoadKeepsLayerB(false);
        return r;
    }
    inline LoadResult loadIntoLayerB(APVTS& a, const juce::File& file) { return loadIntoLayer(a, file, Modules::kLayerBPrefix); }

    // Reads just the "Name" field of a preset file (empty if absent/unreadable).
    inline juce::String nameFromFile(const juce::File& file)
    {
        if (! file.existsAsFile())
            return {};
        auto v = juce::JSON::parse(file.loadFileAsString());
        if (v.isObject() && v.hasProperty("Name"))
            return v["Name"].toString();
        return {};
    }

    // Reads the "Modified" flag (unsaved working state). False if absent/unreadable.
    inline bool modifiedFromFile(const juce::File& file)
    {
        if (! file.existsAsFile())
            return false;
        auto v = juce::JSON::parse(file.loadFileAsString());
        return v.isObject() && (bool) v.getProperty("Modified", false);
    }
}
