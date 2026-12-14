#include "ControlCommands.h"
#include "ControlChannel.h"
#include "../PluginProcessor.h"
#include "../Audio/PresetIO.h"
#include "../Modules/ModuleRegistry.h"
#include "../Version.h"
#if JucePlugin_Build_Standalone
 #include <juce_audio_plugin_client/Standalone/juce_StandaloneFilterWindow.h>   // app.info: the audio device
#endif
#include <algorithm>
#include <cmath>
#include <memory>
#include <set>
#include <vector>

// Story 19.1 stages 1 and 2. Every handler below runs on the MESSAGE thread (ControlChannel posts
// it there and waits), so it may do what a click does: write parameters with a gesture, call the
// editor's handlers, play the on-screen keyboard. The thread commands are sampler.wait (it only
// polls, through ctx.onMessageThread) and render (checks through ctx.onMessageThread, then drives
// processBlock itself with the engine suspended and the callback lock held per block).

namespace
{
    using Reply = ControlChannel::Reply;
    Reply ok (juce::var r = {})              { return ControlChannel::ok (std::move (r)); }
    Reply fail (const juce::String& e)       { return ControlChannel::fail (e); }

    juce::var object() { return juce::var (new juce::DynamicObject()); }
    void put (juce::var& o, const juce::Identifier& k, const juce::var& v) { o.getDynamicObject()->setProperty (k, v); }

    bool isNumber (const juce::var& v) { return v.isInt() || v.isInt64() || v.isDouble(); }

    // THE integer argument check (review 2026-12-04): a JSON number, finite, whole, in lo..hi.
    // Never cast an unchecked double to int (UB for inf / huge values; 60.7 is no note).
    bool intArg (const juce::var& v, int lo, int hi, int& out)
    {
        if (! isNumber (v) || v.isBool())
            return false;
        const double d = (double) v;
        if (! std::isfinite (d) || d != std::floor (d) || d < (double) lo || d > (double) hi)
            return false;
        out = (int) d;
        return true;
    }
    bool given (const juce::var& v) { return ! (v.isVoid() || v.isUndefined()); }

    // A switch value, one rule for param.set and module.enable: true / false, 0 / 1,
    // "on" / "off" / "true" / "false".
    bool switchArg (const juce::var& v, bool& out)
    {
        if (v.isBool()) { out = (bool) v; return true; }
        int n = 0;
        if (intArg (v, 0, 1, n)) { out = n != 0; return true; }
        if (v.isString())
        {
            const auto t = v.toString().trim().toLowerCase();
            if (t == "on"  || t == "true")  { out = true;  return true; }
            if (t == "off" || t == "false") { out = false; return true; }
        }
        return false;
    }

    juce::var stringArray (const juce::StringArray& a)
    {
        juce::Array<juce::var> out;
        for (const auto& s : a) out.add (s);
        return out;
    }

    // ---- parameters --------------------------------------------------------------------------

    juce::String kindOf (const juce::RangedAudioParameter& p)
    {
        if (dynamic_cast<const juce::AudioParameterChoice*> (&p) != nullptr) return "choice";
        if (dynamic_cast<const juce::AudioParameterBool*>   (&p) != nullptr) return "bool";
        if (dynamic_cast<const juce::AudioParameterInt*>    (&p) != nullptr) return "int";
        return "float";
    }

    juce::var paramInfo (juce::RangedAudioParameter& p, bool full)
    {
        auto o = object();
        const auto& range = p.getNormalisableRange();
        put (o, "id",    p.paramID);
        put (o, "value", (double) p.convertFrom0to1 (p.getValue()));
        put (o, "text",  p.getCurrentValueAsText());
        if (full)
        {
            put (o, "name",    p.getName (64));
            put (o, "kind",    kindOf (p));
            put (o, "min",     (double) range.start);
            put (o, "max",     (double) range.end);
            put (o, "default", (double) p.convertFrom0to1 (p.getDefaultValue()));
            if (auto* c = dynamic_cast<juce::AudioParameterChoice*> (&p))
                put (o, "choices", stringArray (c->choices));
        }
        return o;
    }

    juce::RangedAudioParameter* findParam (SynthyProcessor& proc, const juce::var& args, Reply& error)
    {
        const auto id = args["id"].toString();
        if (id.isEmpty()) { error = fail ("missing \"id\""); return nullptr; }
        auto* p = proc.getAPVTS().getParameter (id);
        if (p == nullptr) error = fail ("unknown parameter '" + id + "' (param.list names them)");
        return p;
    }

    // A knob move: plain value through the parameter's range, inside a gesture, host notified.
    void writePlain (juce::RangedAudioParameter& p, float plain)
    {
        p.beginChangeGesture();
        p.setValueNotifyingHost (p.convertTo0to1 (plain));
        p.endChangeGesture();
    }

    Reply paramSet (SynthyProcessor& proc, const juce::var& args)
    {
        Reply err;
        auto* p = findParam (proc, args, err);
        if (p == nullptr) return err;
        const juce::var value = args["value"];
        if (value.isVoid() || value.isUndefined())
            return fail ("missing \"value\"");

        double plain = 0.0;   // the asked-for value, in double: 1e300 must not become inf
        if (auto* c = dynamic_cast<juce::AudioParameterChoice*> (p))
        {
            // One rule for text and number: a choice's text first, then a whole-number index.
            // FILTER SLOPE lists "12" / "24": 24 - as JSON number or as text - is "24", never
            // index 24 (refused), and 12 is never index 12. Only what no choice spells is an index.
            int index = -1;
            const bool numeric = isNumber (value) && ! value.isBool();
            const auto text = value.toString().trim();
            for (int i = 0; i < c->choices.size() && index < 0; ++i)
            {
                const auto choice = c->choices[i].trim();
                if (value.isString() && choice.equalsIgnoreCase (text))
                    index = i;
                else if (numeric && choice.containsOnly ("+-0123456789.eE") && choice.containsAnyOf ("0123456789")
                         && choice.getDoubleValue() == (double) value)
                    index = i;
            }
            if (index < 0 && numeric && ! intArg (value, 0, c->choices.size() - 1, index))
                index = -1;
            if (index < 0 && value.isString() && text.isNotEmpty() && text.length() <= 6 && text.containsOnly ("0123456789"))
            {
                const auto n = text.getLargeIntValue();
                if (n < c->choices.size()) index = (int) n;   // "1" from a client that sends text
            }
            if (! juce::isPositiveAndBelow (index, c->choices.size()))
                return fail ("'" + value.toString() + "' is not a choice of " + p->paramID + " - choices (text or index 0.."
                             + juce::String (c->choices.size() - 1) + "): " + c->choices.joinIntoString (" | "));
            plain = (double) index;
        }
        else if (dynamic_cast<juce::AudioParameterBool*> (p) != nullptr)
        {
            bool on = false;
            if (! switchArg (value, on))
                return fail (p->paramID + " is a switch: true / false, 1 / 0, \"on\" / \"off\"");
            plain = on ? 1.0 : 0.0;
        }
        else
        {
            if (! isNumber (value) || value.isBool() || ! std::isfinite ((double) value))
                return fail (p->paramID + " takes a number in its plain units (" + juce::String (p->getNormalisableRange().start)
                             + " .. " + juce::String (p->getNormalisableRange().end) + ")");
            plain = (double) value;
        }

        const auto& range = p->getNormalisableRange();
        const double clamped = juce::jlimit ((double) range.start, (double) range.end, plain);   // in double, then cast
        writePlain (*p, (float) clamped);
        auto o = paramInfo (*p, false);
        put (o, "clamped", clamped != plain);
        // Whatever the parameter made of it (range clamp, int / step rounding): the asked-for value
        // is reported whenever the read-back differs, so a caller never mistakes 2.4 for 2.
        const double back = (double) p->convertFrom0to1 (p->getValue());
        if (std::abs (back - plain) > 1.0e-4 * juce::jmax (1.0, std::abs (plain)))
            put (o, "requested", plain);
        return ok (o);
    }

    // A module's on/off switch: layer A's id per the module specs, or "b" + a layered one.
    bool isModuleSwitch (const juce::String& id)
    {
        const juce::String bp (Modules::kLayerBPrefix);
        if (id.startsWith (bp) && Modules::isLayeredEnableParamId (id.substring (bp.length())))
            return true;
        return Modules::isModuleEnableParamId (id);
    }

    // ---- presets -----------------------------------------------------------------------------

    // A preset name -> its file in the Presets folder ("" when the name is no plain file name).
    // Refused: path separators, "..", characters Windows forbids in a file name, control
    // characters, a trailing dot. Everything else ("Bass #2, dark; @night") is a name.
    juce::File presetFile (const juce::String& rawName)
    {
        auto name = rawName.trim();
        if (name.endsWithIgnoreCase (".jass"))
            name = name.dropLastCharacters (5).trimEnd();
        if (name.isEmpty() || name.contains ("..") || name.endsWithChar ('.') || name.containsAnyOf ("/\\<>:\"|?*"))
            return {};
        for (auto ch : name)
            if (ch < 32)
                return {};
        // Windows device names (CON, NUL, COM1 ...), also with an extension ("nul.txt").
        const auto stem = name.upToFirstOccurrenceOf (".", false, false).trimEnd().toUpperCase();
        if (juce::StringArray { "CON", "PRN", "AUX", "NUL" }.contains (stem)
            || ((stem.startsWith ("COM") || stem.startsWith ("LPT")) && stem.length() == 4
                && stem.getLastCharacter() >= '1' && stem.getLastCharacter() <= '9'))
            return {};
        return PresetIO::presetsFolder().getChildFile (name + ".jass");
    }

    // The sample-set selectors still waiting for the background loader.
    juce::var pendingSets (SynthyProcessor& proc)
    {
        auto& h = PresetIO::hooks (proc.getAPVTS());
        juce::Array<juce::var> out;
        const juce::String bSet = juce::String (Modules::kLayerBPrefix) + Parameters::ID::samplerSet;
        for (const juce::String id : { juce::String (Parameters::ID::samplerSet), bSet, juce::String (Parameters::ID::percKit) })
            if (h.pendingFor (id).isNotEmpty())
                out.add (id);
        return out;
    }

    // ---- patterns ----------------------------------------------------------------------------

    // lane: "A" / "B" = that layer's STEP SEQ figure, "perc" = the PERC grid. -1 = perc.
    bool laneOf (const juce::var& args, int& lane, Reply& error)
    {
        const auto l = args["lane"].toString().trim();
        if (l.equalsIgnoreCase ("A"))    { lane = 0;  return true; }
        if (l.equalsIgnoreCase ("B"))    { lane = 1;  return true; }
        if (l.equalsIgnoreCase ("perc")) { lane = -1; return true; }
        error = fail ("\"lane\" is \"A\", \"B\" (STEP SEQ figure of that layer) or \"perc\"");
        return false;
    }

    // The pattern in its DAW-state text form, as an attribute map (StepPattern / PercPattern::writeXml).
    juce::var patternAttrs (SynthyProcessor& proc, int lane)
    {
        juce::XmlElement parent ("P");
        if (lane < 0) proc.getPatterns().perc.writeXml (parent);
        else          proc.getPatterns().steps[(size_t) lane].writeXml (parent);
        auto attrs = object();
        if (auto* el = parent.getFirstChildElement())
            for (int i = 0; i < el->getNumAttributes(); ++i)
                put (attrs, el->getAttributeName (i), el->getAttributeValue (i));
        return attrs;
    }

    Reply patternResult (SynthyProcessor& proc, int lane)
    {
        auto o = object();
        put (o, "lane", lane < 0 ? juce::String ("perc") : juce::String::charToString ((juce::juce_wchar) ('A' + lane)));
        put (o, "attrs", patternAttrs (proc, lane));
        return ok (o);
    }

    Reply patternSet (SynthyProcessor& proc, const juce::var& args)
    {
        int lane = 0;
        Reply err;
        if (! laneOf (args, lane, err)) return err;
        const juce::var attrs = args["attrs"];
        auto* obj = attrs.getDynamicObject();
        if (obj == nullptr)
            return fail ("missing \"attrs\" (an object of the pattern's text attributes)");

        juce::StringArray allowed;
        if (lane < 0)
            for (int l = 1; l <= PercPattern::kLanes; ++l) { allowed.add ("lane" + juce::String (l)); allowed.add ("vel" + juce::String (l)); }
        else
            allowed.addArray (juce::StringArray { "on", "accent", "pitch", "gate" });
        const int maxSteps = lane < 0 ? PercPattern::kMaxSteps : StepPattern::kMaxSteps;

        juce::XmlElement parent ("P");
        auto* el = parent.createNewChildElement (lane < 0 ? juce::String (PercPattern::kXmlTag) : juce::String (StepPattern::kXmlTag));
        for (const auto& prop : obj->getProperties())
        {
            const juce::String key = prop.name.toString();
            if (! allowed.contains (key))
                return fail ("unknown attribute '" + key + "' - " + (lane < 0 ? "perc" : "a STEP SEQ figure") + " takes: " + allowed.joinIntoString (", "));
            const bool spaced = (key == "pitch" || key == "gate");   // the integer rows
            juce::String text;
            if (auto* arr = prop.value.getArray())   // pitch / gate also as a JSON array of whole numbers
            {
                if (! spaced)
                    return fail ("attribute '" + key + "' must be a string (arrays only for pitch / gate)");
                juce::StringArray parts;
                for (const auto& v : *arr)
                {
                    int n = 0;
                    if (! intArg (v, -99999, 99999, n))
                        return fail ("attribute '" + key + "': '" + v.toString() + "' is not a whole number");
                    parts.add (juce::String (n));
                }
                text = parts.joinIntoString (" ");
            }
            else if (prop.value.isString())
                text = prop.value.toString();
            else
                return fail ("attribute '" + key + "' must be a string" + juce::String (lane < 0 ? "" : " (pitch / gate: or an array)"));

            if (spaced)
            {
                // The StepPattern setters' ranges: refused here instead of silently clamped there.
                const bool isPitch = key == "pitch";
                const int lo = isPitch ? StepPattern::kPitchMin : StepPattern::kGateMin;
                const int hi = isPitch ? StepPattern::kPitchMax : StepPattern::kGateMax;
                for (const auto& tok : juce::StringArray::fromTokens (text, " ", {}))
                {
                    const auto digits = tok.startsWithChar ('-') ? tok.substring (1) : tok;
                    if (tok.isEmpty())
                        continue;
                    if (digits.isEmpty() || ! digits.containsOnly ("0123456789") || digits.length() > 5)
                        return fail ("attribute '" + key + "': '" + tok + "' is not a whole number");
                    if (const int n = tok.getIntValue(); n < lo || n > hi)
                        return fail ("attribute '" + key + "': " + tok + " is outside " + juce::String (lo) + ".." + juce::String (hi)
                                     + (isPitch ? " (semitones)" : " (gate %; 101 tie, 102 slide)"));
                }
            }
            else if (key.startsWith ("vel"))   // two hex digits per step, 00 = rest
            {
                if (text.length() % 2 != 0 || ! text.containsOnly ("0123456789abcdefABCDEF"))
                    return fail ("attribute '" + key + "': two hex digits per step (00 = rest, 7F = full)");
            }
            else if (! text.containsOnly ("Xx."))   // on / accent / laneN rows
                return fail ("attribute '" + key + "': only 'X' (set) and '.' (rest)");

            const int steps = spaced ? juce::StringArray::fromTokens (text, " ", {}).size()
                                     : (key.startsWith ("vel") ? text.length() / 2 : text.length());
            if (steps > maxSteps)
                return fail ("attribute '" + key + "' has " + juce::String (steps) + " steps - at most " + juce::String (maxSteps));
            el->setAttribute (key, text);
        }
        // Replace, like a DAW state: an attribute not given reads as empty (rests / defaults).
        if (lane < 0) proc.getPatterns().perc.readXml (parent);
        else          proc.getPatterns().steps[(size_t) lane].readXml (parent);
        return patternResult (proc, lane);
    }

    // ---- state -------------------------------------------------------------------------------

    Reply stateSet (SynthyProcessor& proc, const juce::var& args)
    {
        const auto b64 = args["base64"].toString();
        if (b64.isEmpty())
            return fail ("missing \"base64\" (the blob state.get returns)");
        juce::MemoryOutputStream decoded;
        if (! juce::Base64::convertFromBase64 (decoded, b64))
            return fail ("\"base64\" is not valid base64");
        auto xml = juce::AudioProcessor::getXmlFromBinary (decoded.getData(), (int) decoded.getDataSize());
        if (xml == nullptr || ! xml->hasTagName (proc.getAPVTS().state.getType()))
            return fail ("not a JASS state blob");
        proc.setStateInformation (decoded.getData(), (int) decoded.getDataSize());
        auto o = object();
        put (o, "preset", proc.getCurrentPresetName());
        put (o, "pending", pendingSets (proc));
        return ok (o);
    }

    juce::String audioDeviceName()
    {
       #if JucePlugin_Build_Standalone
        if (auto* holder = juce::StandalonePluginHolder::getInstance())
            if (auto* dev = holder->deviceManager.getCurrentAudioDevice())
                return dev->getName();
       #endif
        return {};
    }

    Reply noEditor() { return fail ("no editor (the JASS window is not open)"); }

    // ---- stage 2: files, render, window capture ---------------------------------------------------

    // An output file for render / window.capture: an absolute path ending in `ext`, not a folder,
    // an existing file only with "overwrite": true. The parent folders are created later, by the
    // writer. Reads only the arguments and the file system - no app state.
    bool outputFile (const juce::var& args, const char* ext, juce::File& out, Reply& error)
    {
        const juce::var pathArg = args["path"];
        const auto path = pathArg.isString() ? pathArg.toString().trim() : juce::String();
        if (path.isEmpty())
        {
            error = fail ("missing \"path\" (an absolute path ending in " + juce::String (ext) + ")");
            return false;
        }
        if (! juce::File::isAbsolutePath (path) || ! path.endsWithIgnoreCase (ext)
            || path.endsWithIgnoreCase (juce::String ("/") + ext) || path.endsWithIgnoreCase (juce::String ("\\") + ext))
        {
            error = fail ("\"path\" must be an absolute path ending in " + juce::String (ext) + ": '" + path + "'");
            return false;
        }
        bool overwrite = false;
        if (const juce::var o = args["overwrite"]; given (o))
        {
            if (! o.isBool())
            {
                error = fail ("\"overwrite\" is true or false");
                return false;
            }
            overwrite = (bool) o;
        }
        out = juce::File (path);
        if (out.isDirectory())
        {
            error = fail ("'" + out.getFullPathName() + "' is a folder");
            return false;
        }
        if (out.existsAsFile() && ! overwrite)
        {
            error = fail ("'" + out.getFullPathName() + "' exists - pass \"overwrite\": true to replace it");
            return false;
        }
        return true;
    }

    // A temporary sibling of `target` (the folders created): the result is written there and moved
    // over the target only when complete, so a failed or aborted write never leaves half a file
    // or destroys the one it would replace.
    std::unique_ptr<juce::TemporaryFile> tempFor (const juce::File& target, Reply& error)
    {
        if (const auto r = target.getParentDirectory().createDirectory(); r.failed())
        {
            error = fail ("cannot create the folder " + target.getParentDirectory().getFullPathName() + ": " + r.getErrorMessage());
            return nullptr;
        }
        return std::make_unique<juce::TemporaryFile> (target);
    }

    double toDb (double gain) { return gain > 1.0e-10 ? 20.0 * std::log10 (gain) : -200.0; }   // JSON has no -inf

    constexpr int kMaxRenderEvents = 10000;

    struct RenderEvent
    {
        double at = 0.0;
        int note = 60, velocity = 100;
        bool off = false;
        int index = 0;   // its place in the request, for the error and a stable order
    };

    // {"at": s, "note": n, "velocity"?: v} or {"at": s, "note": n, "off": true}; 0 <= at < seconds.
    bool renderEvents (const juce::var& arg, double seconds, std::vector<RenderEvent>& out, Reply& error)
    {
        if (! given (arg))
            return true;
        const auto* arr = arg.getArray();
        if (arr == nullptr)
        {
            error = fail ("\"events\" is an array of {\"at\": s, \"note\": n, \"velocity\"?: v} / {\"at\": s, \"note\": n, \"off\": true}");
            return false;
        }
        if (arr->size() > kMaxRenderEvents)
        {
            error = fail ("\"events\": " + juce::String (arr->size()) + " events - at most " + juce::String (kMaxRenderEvents));
            return false;
        }
        for (int i = 0; i < arr->size(); ++i)
        {
            const juce::var& e = arr->getReference (i);
            const juce::String where = "events[" + juce::String (i) + "]: ";
            auto* obj = e.getDynamicObject();
            if (obj == nullptr)
            {
                error = fail (where + "not an object");
                return false;
            }
            for (const auto& prop : obj->getProperties())
                if (! juce::StringArray { "at", "note", "velocity", "off" }.contains (prop.name.toString()))
                {
                    error = fail (where + "unknown key '" + prop.name.toString() + "' (at, note, velocity, off)");
                    return false;
                }
            RenderEvent ev;
            ev.index = i;
            const juce::var at = e["at"];
            if (! isNumber (at) || at.isBool() || ! std::isfinite ((double) at) || (double) at < 0.0 || (double) at >= seconds)
            {
                error = fail (where + "\"at\" is a time in seconds, 0 <= at < " + juce::String (seconds));
                return false;
            }
            ev.at = (double) at;
            if (! intArg (e["note"], 0, 127, ev.note))
            {
                error = fail (where + "\"note\" is a MIDI note, a whole number 0..127");
                return false;
            }
            if (const juce::var off = e["off"]; given (off))
            {
                if (! off.isBool())
                {
                    error = fail (where + "\"off\" is true or false");
                    return false;
                }
                ev.off = (bool) off;
            }
            if (const juce::var v = e["velocity"]; given (v))
            {
                if (ev.off)
                {
                    error = fail (where + "a note-off takes no \"velocity\"");
                    return false;
                }
                if (! intArg (v, 1, 127, ev.velocity))
                {
                    error = fail (where + "\"velocity\" is a whole number 1..127");
                    return false;
                }
            }
            out.push_back (ev);
        }
        // Sorted by time here; at the same time the request's order stays.
        std::stable_sort (out.begin(), out.end(), [] (const RenderEvent& a, const RenderEvent& b) { return a.at < b.at; });
        return true;
    }

    // render {seconds, path, events?, overwrite?} - runs on the CHANNEL'S thread (never the message
    // thread: the UI stays live). Exclusive access to the running engine without re-preparing it:
    // suspendProcessing(true) makes the audio callback play silence (it takes the callback lock
    // and skips processBlock while suspended), and every rendered block runs under the same
    // callback lock - so no audio-thread call can overlap. The lock is taken per block, not for
    // the whole render, so the device thread is never stalled for seconds. No releaseResources /
    // prepareToPlay: the engine continues from the rendered state (sequencer phase, voices).
    Reply render (SynthyProcessor& p, const juce::var& args, ControlChannel::ThreadContext& ctx)
    {
        // ---- arguments (no app state touched) ----
        const juce::var secArg = args["seconds"];
        if (! isNumber (secArg) || secArg.isBool() || ! std::isfinite ((double) secArg)
            || (double) secArg <= 0.0 || (double) secArg > 600.0)
            return fail ("\"seconds\" is a number, 0 < seconds <= 600");
        const double seconds = (double) secArg;
        juce::File target;
        Reply err;
        if (! outputFile (args, ".wav", target, err)) return err;
        std::vector<RenderEvent> events;
        if (! renderEvents (args["events"], seconds, events, err)) return err;

        // ---- readiness, on the message thread ----
        double sr = 0.0;
        int bs = 0, numCh = 0, generation = 0;
        {
            const auto r = ctx.onMessageThread ([&p, &sr, &bs, &numCh, &generation]
            {
                const auto pending = pendingSets (p);
                if (pending.size() > 0 || p.isPercKitPending())
                {
                    juce::StringArray names;
                    for (const auto& v : *pending.getArray()) names.add (v.toString());
                    if (p.isPercKitPending() && ! names.contains (Parameters::ID::percKit)) names.add (Parameters::ID::percKit);
                    return fail ("sample set still loading: sampler.wait (pending: " + names.joinIntoString (", ") + ")");
                }
                if (p.isSuspended())
                    return fail ("the engine is suspended (another render running?)");
                sr = p.getSampleRate();
                bs = p.getBlockSize();
                numCh = juce::jmax (p.getTotalNumInputChannels(), p.getTotalNumOutputChannels());
                generation = p.getPrepareGeneration();
                if (sr <= 0.0 || bs <= 0 || numCh <= 0)
                    return fail ("the engine is not prepared (no audio device running?)");
                return ok();
            });
            if (! r.ok) return r;
        }
        const auto total = (juce::int64) std::llround (seconds * sr);
        if (total <= 0)
            return fail ("\"seconds\" is shorter than one sample at " + juce::String (sr) + " Hz");

        // ---- the file: written as it goes into a temporary sibling ----
        auto tmp = tempFor (target, err);
        if (tmp == nullptr) return err;
        std::unique_ptr<juce::AudioFormatWriter> writer;
        {
            std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (tmp->getFile());
            if (! static_cast<juce::FileOutputStream*> (stream.get())->openedOk())
                return fail ("cannot write " + target.getFullPathName());
            juce::WavAudioFormat wav;
            writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions{}
                                                      .withSampleRate (sr)
                                                      .withNumChannels (2)
                                                      .withBitsPerSample (32)
                                                      .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
            if (writer == nullptr)
                return fail ("cannot write a 32-bit float WAV to " + target.getFullPathName());
        }

        juce::AudioBuffer<float> block (numCh, bs), stereo (2, bs);
        juce::MidiBuffer midi;
        midi.ensureSize (4096);
        std::set<int> held;   // notes the events left on: released after the render

        // RAII: whatever happens below (error, shutdown, device change), the held notes are
        // released and the device plays the engine again.
        // Under the callback lock: the engine is still the one prepared at the start. A device
        // restart re-prepares (generation), may change the rate, the block size or - through
        // setPlayConfigDetails, outside any lock of ours - the channel count.
        auto unchanged = [&p, sr, generation, numCh] (int n)
        {
            return p.getPrepareGeneration() == generation && p.getSampleRate() == sr && p.getBlockSize() >= n
                && juce::jmax (p.getTotalNumInputChannels(), p.getTotalNumOutputChannels()) == numCh;
        };

        struct Suspension
        {
            std::function<bool (int)> unchanged;
            SynthyProcessor& proc;
            std::set<int>& held;
            juce::AudioBuffer<float>& scratch;
            juce::MidiBuffer& midi;
            int bs;
            juce::Array<juce::var> released;
            bool restoreHold = false, restoreHoldLeft = false;   // 22.14/18: the player's HOLD comes back after the render
            SynthyProcessor::NoteSet restoreHoldChord, restoreHoldChordLeft;   // 22.15/16: ...on the player's chords, not the render's keys
            explicit Suspension (std::function<bool (int)> same, SynthyProcessor& pr, std::set<int>& h, juce::AudioBuffer<float>& b, juce::MidiBuffer& m, int blockSize)
                : unchanged (std::move (same)), proc (pr), held (h), scratch (b), midi (m), bs (blockSize) { proc.suspendProcessing (true); }
            // One more block, unrecorded, carrying the note-offs: the release takes the very path
            // the note-ons took (latch, root, PERC routing). Then the device plays on.
            void releaseHeld()
            {
                if (held.empty()) return;
                {
                    const juce::ScopedLock sl (proc.getCallbackLock());
                    const int n = juce::jmin (bs, proc.getBlockSize());   // never more than prepared
                    if (n > 0 && unchanged (n))
                    {
                        midi.clear();
                        for (const int note : held) midi.addEvent (juce::MidiMessage::noteOff (1, note), 0);
                        scratch.setSize (scratch.getNumChannels(), n, false, false, true);
                        scratch.clear();
                        proc.processBlock (scratch, midi);
                    }
                    else   // the device stopped / changed meanwhile: the keyboard's path on the next block
                        for (const int note : held) proc.getKeyboardState().noteOff (1, note, 0.0f);
                }
                for (const int note : held) released.add (note);
                held.clear();
            }
            // HOLD is put back on every exit (also an aborted render): the render's own keys and
            // the drone's step-aside switch it off, and the drone resumes after it.
            ~Suspension()
            {
                releaseHeld();
                proc.setHoldChord (restoreHoldChord, SynthyProcessor::kHoldMain);
                proc.setHoldChord (restoreHoldChordLeft, SynthyProcessor::kHoldLeft);
                if (restoreHold) proc.setHold (true);
                if (restoreHoldLeft) proc.setHoldLeft (true);
                proc.suspendProcessing (false);
            }
        };

        double peak = 0.0, sumSq = 0.0;
        juce::int64 nonFinite = 0;   // NaN / inf samples: written as they are, left out of peak / RMS
        const double t0 = juce::Time::getMillisecondCounterHiRes();
        juce::Array<juce::var> released;
        double droneFadeS = 0.0;   // see below: the drone's unrecorded fade
        {
            Suspension guard (unchanged, p, held, block, midi, bs);
            guard.restoreHold = p.isHoldOn();
            guard.restoreHoldLeft = p.isHoldLeftOn();
            guard.restoreHoldChord = p.getHoldChord (SynthyProcessor::kHoldMain);
            guard.restoreHoldChordLeft = p.getHoldChord (SynthyProcessor::kHoldLeft);

            // A render plays its events and nothing else. With KEYBOARD's HOLD on (22.14; before
            // it, every preset load armed the drone) a render began on a sounding C4: its first
            // note landed on the drone's fade and peaked ~5 dB above every later render (Warm Bite
            // Bass, 2026-12-10 - read as a SLOPE / DRIVE overshoot). HOLD goes off for the render
            // whenever it is on (22.15: else it would keep the render's own keys past their
            // note-offs); a sounding drone or held key fades unrecorded until no voice plays
            // (capped at 10 s); the reply says so. HOLD itself comes back when the render ends (Suspension).
            {
                bool drone = false;
                {
                    const juce::ScopedLock sl (p.getCallbackLock());
                    drone = p.isDroneSounding();
                }
                if (p.isHoldOn() || p.isHoldLeftOn())
                    p.stepDroneAside();   // 22.15: always - else HOLD keeps the render's own keys
                if (drone)
                {
                    juce::int64 done = 0;
                    const auto cap = (juce::int64) (10.0 * sr);
                    for (int blocks = 0; done < cap; ++blocks)
                    {
                        if (ctx.shouldExit())
                            return fail ("JASS is shutting down - render aborted, nothing written");
                        midi.clear();
                        block.setSize (numCh, bs, false, false, true);
                        block.clear();
                        const juce::ScopedLock sl (p.getCallbackLock());
                        if (! unchanged (bs))
                            return fail ("the audio device changed during the render - aborted, nothing written");
                        // two blocks first: the drone's note-off reaches the voice one block later
                        if (blocks >= 2 && ! p.anyVoiceSounding())
                            break;
                        p.processBlock (block, midi);
                        done += bs;
                    }
                    droneFadeS = (double) done / sr;
                }
            }

            size_t next = 0;
            for (juce::int64 pos = 0; pos < total; pos += bs)
            {
                if (ctx.shouldExit())
                    return fail ("JASS is shutting down - render aborted, nothing written");
                const int n = (int) juce::jmin ((juce::int64) bs, total - pos);
                midi.clear();
                while (next < events.size())
                {
                    // An event just below `seconds` may round to `total`: it belongs to the last sample.
                    const auto s = juce::jmin (total - 1, (juce::int64) std::llround (events[next].at * sr));
                    if (s >= pos + n) break;
                    const auto& ev = events[next++];
                    const int at = (int) juce::jlimit ((juce::int64) 0, (juce::int64) n - 1, s - pos);
                    if (ev.off)
                    {
                        midi.addEvent (juce::MidiMessage::noteOff (1, ev.note), at);
                        held.erase (ev.note);
                    }
                    else
                    {
                        midi.addEvent (juce::MidiMessage::noteOn (1, ev.note, (juce::uint8) ev.velocity), at);
                        held.insert (ev.note);
                    }
                }
                block.setSize (numCh, n, false, false, true);
                block.clear();
                {
                    const juce::ScopedLock sl (p.getCallbackLock());
                    if (! unchanged (n))
                        return fail ("the audio device changed during the render - aborted, nothing written");
                    p.processBlock (block, midi);
                }
                stereo.setSize (2, n, false, false, true);
                stereo.copyFrom (0, 0, block, 0, 0, n);
                stereo.copyFrom (1, 0, block, numCh > 1 ? 1 : 0, 0, n);
                for (int c = 0; c < 2; ++c)
                {
                    const float* d = stereo.getReadPointer (c);
                    for (int i = 0; i < n; ++i)
                    {
                        const double x = (double) d[i];
                        if (! std::isfinite (x)) { ++nonFinite; continue; }
                        peak = juce::jmax (peak, std::abs (x));
                        sumSq += x * x;
                    }
                }
                if (! writer->writeFromAudioSampleBuffer (stereo, 0, n))
                    return fail ("writing " + target.getFullPathName() + " failed - nothing written");
            }
            guard.releaseHeld();
            released = guard.released;
        }   // the device plays the engine again here
        const double renderMs = juce::Time::getMillisecondCounterHiRes() - t0;

        writer.reset();   // flushes the header
        // A failed flush / header write is not reported by the writer: the data alone must be there.
        if (tmp->getFile().getSize() < total * 2 * (juce::int64) sizeof (float))
            return fail ("writing " + target.getFullPathName() + " failed (file short) - nothing written");
        if (! tmp->overwriteTargetFileWithTemporary())
            return fail ("cannot replace " + target.getFullPathName());

        auto o = object();
        put (o, "path",       target.getFullPathName());
        put (o, "seconds",    (double) total / sr);
        put (o, "sampleRate", sr);
        put (o, "frames",     total);
        put (o, "blockSize",  bs);
        put (o, "peakDb",     toDb (peak));
        const auto finiteCount = 2 * total - nonFinite;
        put (o, "rmsDb",      toDb (finiteCount > 0 ? std::sqrt (sumSq / (double) finiteCount) : 0.0));
        put (o, "nonFinite",  nonFinite);
        put (o, "renderMs",   renderMs);
        put (o, "released",   released);
        if (droneFadeS > 0.0)
            put (o, "droneFadedS", droneFadeS);   // the HOLD drone was let fade before t = 0
        return ok (o);
    }

    // window.capture {path, scale?: 1 | 2, overwrite?} - message thread, through the editor.
    Reply windowCapture (SynthyProcessor& p, const juce::var& args)
    {
        juce::File target;
        Reply err;
        if (! outputFile (args, ".png", target, err)) return err;
        int scale = 1;
        if (given (args["scale"]) && ! intArg (args["scale"], 1, 2, scale))
            return fail ("\"scale\" is 1 or 2");
        if (! p.editorHooks.captureWindow) return noEditor();
        if (const auto r = target.getParentDirectory().createDirectory(); r.failed())
            return fail ("cannot create the folder " + target.getParentDirectory().getFullPathName() + ": " + r.getErrorMessage());
        if (const auto error = p.editorHooks.captureWindow (target, (float) scale); error.isNotEmpty())
            return fail (error);
        auto o = object();
        put (o, "path",  target.getFullPathName());
        put (o, "scale", scale);
        put (o, "bytes", (juce::int64) target.getSize());
        return ok (o);
    }
}

void ControlCommands::registerAll (ControlChannel& ch, SynthyProcessor& proc)
{
    auto& p = proc;   // every handler runs on the message thread, after the channel checked p is alive

    // Commands that change the sound run only inside an agent session (maintainer 2026-12-04):
    // session.begin snapshots the player's sound and pauses LiveState saving, session.end brings
    // the sound back. Reading, notes, preset.save and sampler.wait need no session.
    auto addChanging = [&ch, &p] (const juce::String& name, ControlChannel::Handler h)
    {
        ch.addCommand (name, [&p, name, h] (const juce::var& args)
        {
            if (! p.isControlSession())
                return fail (name + " changes the sound: send session.begin first (session.end brings the player's sound back)");
            return h (args);
        });
    };

    // The channel-1 notes a client turned on (message thread only). Released when the client goes
    // away and when the channel stops, so a dropped connection never leaves a note hanging.
    auto held = std::make_shared<std::set<int>>();
    ch.onClientGone = [&p, held]
    {
        for (const int n : *held)
        {
            p.getKeyboardState().noteOff (1, n, 0.0f);
            p.setAgentNote (n, false);
        }
        held->clear();
    };

    // ---- sessions ------------------------------------------------------------------------------
    ch.addCommand ("session.begin", [&p] (const juce::var&)
    {
        auto o = object();
        put (o, "started", p.beginControlSession());   // false: one is running already (kept as it is)
        put (o, "preset",  p.getCurrentPresetName());
        return ok (o);
    });

    ch.addCommand ("session.end", [&p] (const juce::var&)
    {
        if (! p.endControlSession())
            return fail ("no session running");
        auto o = object();
        put (o, "preset",   p.getCurrentPresetName());
        put (o, "modified", p.isPresetModified());
        put (o, "pending",  pendingSets (p));
        return ok (o);
    });

    ch.addCommand ("session.status", [&p] (const juce::var&)
    {
        auto o = object();
        put (o, "active", p.isControlSession());
        put (o, "restores", p.isControlSession() ? juce::var (p.getControlSessionPresetName()) : juce::var());
        return ok (o);
    });

    // Diagnosis: the voices that render now (layer, note, channel, key down), the latches, HOLD.
    // No session needed - it changes nothing.
    ch.addCommand ("voices", [&p] (const juce::var&) { return ok (p.describeVoices()); });

    // ---- app -----------------------------------------------------------------------------------
    ch.addCommand ("app.info", [&p, &ch] (const juce::var&)
    {
        auto o = object();
        put (o, "name",        "JASS");
        put (o, "version",     JASS::versionString());
        put (o, "hosted",      p.isHostedByDaw());
        put (o, "sampleRate",  p.getSampleRate());
        put (o, "blockSize",   p.getBlockSize());
        put (o, "audioDevice", audioDeviceName());
        put (o, "preset",      p.getCurrentPresetName());
        put (o, "modified",    p.isPresetModified());
        put (o, "layerFocus",  p.getLayerFocus());
        put (o, "editor",      (bool) p.editorHooks.loadPreset);
        put (o, "port",        p.getControlPort());
        put (o, "session",     p.isControlSession());
        put (o, "commands",    stringArray (ch.commandNames()));
        return ok (o);
    });

    addChanging ("app.reset", [&p] (const juce::var&)
    {
        if (! p.editorHooks.resetContent) return noEditor();
        p.editorHooks.resetContent();
        auto o = object();
        put (o, "preset", p.getCurrentPresetName());
        return ok (o);
    });

    addChanging ("rack.reset", [&p] (const juce::var&)
    {
        if (! p.editorHooks.resetLayout) return noEditor();
        p.editorHooks.resetLayout();
        return ok (true);
    });

    // ---- parameters ----------------------------------------------------------------------------
    ch.addCommand ("param.list", [&p] (const juce::var& args)
    {
        const auto prefix = args["prefix"].toString();
        juce::Array<juce::var> list;
        for (auto* ap : p.getParameters())
            if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (ap))
                if (prefix.isEmpty() || rp->paramID.startsWith (prefix))
                    list.add (paramInfo (*rp, true));
        auto o = object();
        put (o, "count", list.size());
        put (o, "params", list);
        return ok (o);
    });

    ch.addCommand ("param.get", [&p] (const juce::var& args)
    {
        Reply err;
        auto* rp = findParam (p, args, err);
        return rp == nullptr ? err : ok (paramInfo (*rp, true));
    });

    addChanging ("param.set", [&p] (const juce::var& args) { return paramSet (p, args); });

    // ---- modules -------------------------------------------------------------------------------
    // {id: module id ("filter", "osc1", "envelopeadsr") or its switch's parameter id, on, layer?: "A" | "B"}
    addChanging ("module.enable", [&p] (const juce::var& args)
    {
        const auto id = args["id"].toString().trim();
        const juce::var onArg = args["on"];
        if (id.isEmpty()) return fail ("missing \"id\"");
        bool on = false;
        if (! switchArg (onArg, on)) return fail ("\"on\" is true / false, 1 / 0, \"on\" / \"off\"");
        const auto layer = args["layer"].toString().trim();
        if (layer.isNotEmpty() && ! layer.equalsIgnoreCase ("A") && ! layer.equalsIgnoreCase ("B"))
            return fail ("\"layer\" is \"A\" or \"B\"");
        const bool askA = layer.equalsIgnoreCase ("A"), askB = layer.equalsIgnoreCase ("B");
        const juce::String bp (Modules::kLayerBPrefix);
        auto conflict = [&] { return fail ("'" + id + "' is layer B's, but \"layer\" says A - drop one of them"); };

        bool layered = false;
        juce::String param = Modules::moduleEnableParamId (id, &layered);
        if (param.isNotEmpty())                      // a module id, layer A's spelling ("filter")
        {
            if (askB)
            {
                if (! layered) return fail ("module '" + id + "' has no layer B");
                param = bp + param;
            }
        }
        else if (id.startsWith (bp)
                 && (param = Modules::moduleEnableParamId (id.substring (bp.length()), &layered)).isNotEmpty())
        {                                            // "bfilter" = layer B's FILTER
            if (askA)      return conflict();
            if (! layered) return fail ("module '" + id.substring (bp.length()) + "' has no layer B");
            param = bp + param;
        }
        else if (isModuleSwitch (id))
        {                                            // the switch's own id ("filterOn", "bfilterOn")
            const bool idIsB = id.startsWith (bp) && Modules::isLayeredEnableParamId (id.substring (bp.length()));
            param = id;
            if (idIsB && askA) return conflict();
            if (! idIsB && askB)
            {
                if (! Modules::isLayeredEnableParamId (id)) return fail ("'" + id + "' has no layer B");
                param = bp + id;
            }
        }
        auto* rp = param.isNotEmpty() ? p.getAPVTS().getParameter (param) : nullptr;
        if (rp == nullptr)
            return fail ("unknown module '" + id + "' (or one without an on/off switch)");

        writePlain (*rp, on ? 1.0f : 0.0f);
        if (on && p.editorHooks.revealEnabled)
            p.editorHooks.revealEnabled();   // on => visible, as the rack keeps it
        auto o = object();
        put (o, "param", param);
        put (o, "on", rp->getValue() > 0.5f);
        return ok (o);
    });

    // ---- presets -------------------------------------------------------------------------------
    ch.addCommand ("preset.list", [] (const juce::var&)
    {
        auto files = PresetIO::presetsFolder().findChildFiles (juce::File::findFiles, false, "*.jass");
        juce::StringArray names;
        for (const auto& f : files) names.add (f.getFileNameWithoutExtension());
        names.sort (true);
        auto o = object();
        put (o, "folder", PresetIO::presetsFolder().getFullPathName());
        put (o, "presets", stringArray (names));
        return ok (o);
    });

    // {name, scope?: "whole" | "keepB" | "intoB"} - without scope, what the header's LOAD would do.
    addChanging ("preset.load", [&p] (const juce::var& args)
    {
        const auto name = args["name"].toString();
        const auto file = presetFile (name);
        if (file == juce::File())     return fail ("\"name\" must be a preset name (no path)");
        if (! file.existsAsFile())    return fail ("no preset '" + name + "' in " + PresetIO::presetsFolder().getFullPathName());
        int scope = -1;
        if (const auto s = args["scope"].toString().trim(); s.isNotEmpty())
        {
            if      (s.equalsIgnoreCase ("keepB")) scope = 0;
            else if (s.equalsIgnoreCase ("intoB")) scope = 1;
            else if (s.equalsIgnoreCase ("whole")) scope = 2;
            else return fail ("\"scope\" is \"whole\", \"keepB\" or \"intoB\"");
        }
        if (! p.editorHooks.loadPreset) return noEditor();
        bool migrated = false;
        juce::String info;
        if (const auto error = p.editorHooks.loadPreset (file, scope, migrated, info); error.isNotEmpty())
            return fail (error);
        auto o = object();
        put (o, "preset",   p.getCurrentPresetName());
        put (o, "modified", p.isPresetModified());
        put (o, "migrated", migrated);
        if (info.isNotEmpty()) put (o, "info", info);   // 21.13: what a load into B left behind
        put (o, "pending",  pendingSets (p));   // sample sets still loading: sampler.wait
        return ok (o);
    });

    // {name, overwrite?: false}
    ch.addCommand ("preset.save", [&p] (const juce::var& args)
    {
        const auto name = args["name"].toString();
        const auto file = presetFile (name);
        if (file == juce::File()) return fail ("\"name\" must be a preset name (no path)");
        if (file.existsAsFile() && ! (bool) args["overwrite"])
            return fail ("preset '" + file.getFileNameWithoutExtension() + "' exists - pass \"overwrite\": true to replace it");
        if (! p.editorHooks.savePreset) return noEditor();
        if (const auto error = p.editorHooks.savePreset (file); error.isNotEmpty())
            return fail (error);
        auto o = object();
        put (o, "preset", p.getCurrentPresetName());
        put (o, "file", file.getFullPathName());
        return ok (o);
    });

    // {timeout_ms?: 30000} - waits on the channel's thread until no sample set is pending.
    ch.addThreadCommand ("sampler.wait", [&p] (const juce::var& args, ControlChannel::ThreadContext& ctx)
    {
        const juce::var t = args["timeout_ms"];
        int timeoutMs = 30000;
        if (given (t) && ! intArg (t, 0, 600000, timeoutMs))
            return fail ("\"timeout_ms\" is a whole number 0..600000");
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + timeoutMs;
        for (;;)
        {
            const auto r = ctx.onMessageThread ([&p] { return ok (pendingSets (p)); });
            if (! r.ok) return r;
            const bool ready = r.result.size() == 0;
            if (ready || juce::Time::getMillisecondCounterHiRes() >= deadline)
            {
                auto o = object();
                put (o, "ready", ready);
                put (o, "pending", r.result);
                return ok (o);
            }
            if (ctx.shouldExit()) return fail ("JASS is shutting down");
            juce::Thread::sleep (50);
        }
    });

    // ---- patterns ------------------------------------------------------------------------------
    ch.addCommand ("pattern.get", [&p] (const juce::var& args)
    {
        int lane = 0;
        Reply err;
        return laneOf (args, lane, err) ? patternResult (p, lane) : err;
    });

    addChanging ("pattern.set", [&p] (const juce::var& args) { return patternSet (p, args); });

    // ---- notes: the on-screen keyboard's path (channel 1) --------------------------------------
    ch.addCommand ("note.on", [&p, held] (const juce::var& args)
    {
        int note = 0, vel = 100;
        if (! intArg (args["note"], 0, 127, note)) return fail ("\"note\" is a MIDI note, a whole number 0..127");
        if (given (args["velocity"]) && ! intArg (args["velocity"], 1, 127, vel))
            return fail ("\"velocity\" is a whole number 1..127");
        p.setAgentNote (note, true);   // 22.15: HOLD never keeps an agent's note
        p.getKeyboardState().noteOn (1, note, (float) vel / 127.0f);
        held->insert (note);
        auto o = object();
        put (o, "note", note);
        put (o, "velocity", vel);
        return ok (o);
    });

    ch.addCommand ("note.off", [&p, held] (const juce::var& args)
    {
        int note = 0;
        if (! intArg (args["note"], 0, 127, note)) return fail ("\"note\" is a MIDI note, a whole number 0..127");
        p.getKeyboardState().noteOff (1, note, 0.0f);
        p.setAgentNote (note, false);
        held->erase (note);
        return ok (true);
    });

    // Only the notes this channel turned on: keys the player holds stay down.
    ch.addCommand ("notes.off", [&p, held] (const juce::var&)
    {
        juce::Array<juce::var> released;
        for (const int n : *held)
        {
            p.getKeyboardState().noteOff (1, n, 0.0f);
            p.setAgentNote (n, false);
            released.add (n);
        }
        held->clear();
        auto o = object();
        put (o, "released", released);
        return ok (o);
    });

    // ---- state: the host-state blob (getStateInformation), standard base64 -----------------------
    ch.addCommand ("state.get", [&p] (const juce::var&)
    {
        juce::MemoryBlock mb;
        p.getStateInformation (mb);
        auto o = object();
        put (o, "base64", juce::Base64::toBase64 (mb.getData(), mb.getSize()));
        put (o, "bytes", (int) mb.getSize());
        put (o, "devices", p.describeDevices());   // 22.20: the keyboards, read-only (Settings.json, not in the blob)
        return ok (o);
    });

    addChanging ("state.set", [&p] (const juce::var& args) { return stateSet (p, args); });

    // ---- stage 2: hear and see the result -------------------------------------------------------
    // Neither changes the saved sound, so neither needs a session.
    // {seconds, path, events?, overwrite?} - an offline render of the running engine to a WAV.
    ch.addThreadCommand ("render", [&p] (const juce::var& args, ControlChannel::ThreadContext& ctx) { return render (p, args, ctx); });
    // {path, scale?: 1 | 2, overwrite?} - a PNG of the editor.
    ch.addCommand ("window.capture", [&p] (const juce::var& args) { return windowCapture (p, args); });
}
