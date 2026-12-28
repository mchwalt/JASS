#include "Rack.h"
#include "DescriptorDump.h"     // Story 2.5: the descriptor tap
#include "../HelpTextStore.h"   // has()/get() for zone info icons (Story 6.1 pattern)
#include <array>
#include <algorithm>

namespace rack
{
    namespace
    {
        ModuleType zoneTag (Rack::Zone z) noexcept
        {
            switch (z)
            {
                case Rack::Zone::Generators:    return ModuleType::Generator;
                case Rack::Zone::Modulation:    return ModuleType::Modulator;
                case Rack::Zone::Processing:    return ModuleType::Processor;
                case Rack::Zone::Visualization: return ModuleType::Processor;
                case Rack::Zone::MasterBus:     return ModuleType::Processor;
                case Rack::Zone::Input:         return ModuleType::Generator;
            }
            return ModuleType::Generator;
        }

        juce::String zoneText (Rack::Zone z) noexcept
        {
            switch (z)
            {
                case Rack::Zone::Generators:    return "GENERATORS";
                case Rack::Zone::Modulation:    return "MODULATION";
                case Rack::Zone::Processing:    return "PROCESSING";
                case Rack::Zone::Visualization: return "VISUALIZATION";
                case Rack::Zone::MasterBus:     return "MASTER BUS";
                case Rack::Zone::Input:         return "INPUT";
            }
            return {};
        }

        juce::Font zoneTitleFont() { return juce::Font (juce::FontOptions (15.0f, juce::Font::bold)); }
        juce::Font zoneCountFont() { return juce::Font (juce::FontOptions (13.0f)); }

        // Story 7.8: chevron and zone title as ONE button at the band's left end. The chevron is a
        // path (a font glyph would be tofu in the shipped font): down = open, right = folded.
        // Disabled (INPUT without a keyboard device) the chevron dims, the title stays readable.
        class ZoneFoldButton : public juce::Button
        {
        public:
            static constexpr int kChevronW = 18, kPadR = 6;
            ZoneFoldButton (const juce::String& title, juce::Colour c) : juce::Button (title), tint (c)
            {
                setButtonText (title);
                setWantsKeyboardFocus (false);
            }
            int idealWidth() const
            { return kChevronW + juce::GlyphArrangement::getStringWidthInt (zoneTitleFont(), getButtonText()) + kPadR; }
            void paintButton (juce::Graphics& g, bool over, bool down) override
            {
                juce::Colour c = tint;
                if (isEnabled() && down)      c = c.brighter (0.35f);
                else if (isEnabled() && over) c = c.brighter (0.18f);
                const float cx = 7.0f, cy = (float) getHeight() * 0.5f, s = 4.5f;
                juce::Path p;
                if (getToggleState()) p.addTriangle (cx - s * 0.6f, cy - s, cx - s * 0.6f, cy + s, cx + s * 0.8f, cy);   // folded: points right
                else                  p.addTriangle (cx - s, cy - s * 0.6f, cx + s, cy - s * 0.6f, cx, cy + s * 0.8f);   // open: points down
                g.setColour (c.withAlpha (isEnabled() ? 1.0f : 0.3f));
                g.fillPath (p);
                g.setColour (c);
                g.setFont (zoneTitleFont());
                g.drawText (getButtonText(), getLocalBounds().withTrimmedLeft (kChevronW), juce::Justification::centredLeft, false);
            }
        private:
            juce::Colour tint;
        };
    }

    Rack::Rack (juce::AudioProcessorValueTreeState& a, int columns, std::vector<Zone> zones)
        : apvts (a), cols (juce::jmax (1, columns)), zoneOrder (std::move (zones))
    {
        // One shared look for everything beneath the rack (AD-7); children inherit it.
        setLookAndFeel (&lnf);
        buildZoneHeaders();   // enable/reset/info controls for every zone header
    }

    juce::String Rack::zoneHelpId (Zone zone)
    {
        switch (zone)
        {
            case Zone::Generators:    return "zone-generators";
            case Zone::Modulation:    return "zone-modulation";
            case Zone::Processing:    return "zone-processing";
            case Zone::Visualization: return "zone-visualization";
            case Zone::MasterBus:     return "zone-masterbus";
            case Zone::Input:         return "zone-input";
        }
        return {};
    }

    void Rack::buildZoneHeaders()
    {
        // One control set per zone in render order. Built up-front (modules are added later),
        // so enable/reset exist for every zone; layout() shows/hides + positions them per pass.
        for (auto zone : zoneOrder)
        {
            ZoneHeaderControls zh;
            zh.zone = zone;
            const auto tint = typeColour (zoneTag (zone));

            // Group-bypass toggle (manual state — no APVTS attachment; syncZoneHeaderToggles
            // keeps it aligned with the members). We drive the toggle state ourselves (no
            // auto-flip) and derive the click target from the LIVE group state: any member on
            // ⇒ turn the whole group off, otherwise turn it on. (Using the button's own flipped
            // state fails for zones whose factory state isn't "all on" — e.g. CROSS MOD is off
            // by default — where the timer would immediately snap the toggle back.)
            zh.enableBtn = std::make_unique<juce::ToggleButton>();
            zh.enableBtn->setClickingTogglesState (false);
            zh.enableBtn->setColour (juce::ToggleButton::tickColourId,        tint);
            zh.enableBtn->setColour (juce::ToggleButton::tickDisabledColourId, tint.withAlpha (0.5f));
            zh.enableBtn->setTooltip ("Enable / bypass this whole group");
            zh.enableBtn->onClick = [this, zone]
            {
                int enableable = 0, on = 0;
                zoneEnableCounts (zone, enableable, on);
                setZoneEnabled (zone, on == 0);   // none on ⇒ enable all; any on ⇒ bypass all
            };
            addAndMakeVisible (*zh.enableBtn);

            zh.resetBtn = std::make_unique<IconButton> (IconButton::Kind::Reset);
            zh.resetBtn->setTint (tint);
            zh.resetBtn->setTooltip ("Restore this group's default modules");
            zh.resetBtn->onClick = [this, zone] { resetZone (zone); };
            addAndMakeVisible (*zh.resetBtn);

            // Info icon only when a zone help text exists (mirrors the module info icon).
            if (HelpTextStore::instance().has (zoneHelpId (zone)))
            {
                zh.infoBtn = std::make_unique<IconButton> (IconButton::Kind::Info);
                zh.infoBtn->setTint (tint);
                zh.infoBtn->setTooltip ("What is this group?");
                zh.infoBtn->onClick = [this, zone] { if (onZoneHelp) onZoneHelp (zone); };
                addAndMakeVisible (*zh.infoBtn);
            }

            // 7.8: the fold button (chevron + title) and the count a folded band shows.
            zh.foldBtn = std::make_unique<ZoneFoldButton> (zoneText (zone), tint);
            zh.foldBtn->setClickingTogglesState (false);
            zh.foldBtn->onClick = [this, zone] { setZoneFolded (zone, ! foldWished (zone)); };
            addAndMakeVisible (*zh.foldBtn);
            zh.countLbl = std::make_unique<juce::Label>();
            zh.countLbl->setFont (zoneCountFont());
            zh.countLbl->setColour (juce::Label::textColourId, tint.withAlpha (0.75f));
            zh.countLbl->setBorderSize ({});
            zh.countLbl->setMinimumHorizontalScale (1.0f);
            zh.countLbl->setInterceptsMouseClicks (false, false);
            addChildComponent (*zh.countLbl);

            zoneHeaders.push_back (std::move (zh));
        }
    }

    // --- Story 7.8: fold -------------------------------------------------------------

    juce::Button* Rack::zoneFoldButton (Zone zone)
    {
        if (auto* zh = zoneHeaderFor (zone)) return zh->foldBtn.get();
        return nullptr;
    }

    juce::Label* Rack::zoneCountLabel (Zone zone)
    {
        if (auto* zh = zoneHeaderFor (zone)) return zh->countLbl.get();
        return nullptr;
    }

    void Rack::setGerman (bool de)
    {
        if (german == de) return;
        german = de;
        relayout();
    }

    int Rack::shownCountIn (Zone zone) const
    {
        int n = 0;
        for (const auto& e : layoutModel)
            if (e.zone == zone && shown (e)) ++n;
        return n;
    }

    void Rack::setZoneFolded (Zone zone, bool folded)
    {
        if (folded == foldWished (zone)) return;
        if (folded && zone == Zone::Input && ! inputFoldable) return;   // nothing else to play on
        if (folded) foldWish.insert (zone); else foldWish.erase (zone);
        relayout();
        if (onLayoutChanged) onLayoutChanged();
        if (onFoldChanged) onFoldChanged();
    }

    void Rack::unfoldZoneOf (const juce::String& id)
    {
        for (const auto& e : layoutModel)
            if (e.id == id) { setZoneFolded (e.zone, false); return; }
    }

    void Rack::setInputFoldable (bool foldable)
    {
        if (inputFoldable == foldable) return;
        inputFoldable = foldable;
        relayout();   // the button's state; with a wish for INPUT the zone itself
        if (foldWished (Zone::Input) && onLayoutChanged) onLayoutChanged();
    }

    juce::String Rack::foldedZonesText() const
    {
        juce::StringArray names;
        for (auto zone : zoneOrder)
            if (foldWished (zone)) names.add (zoneName (zone));
        return names.joinIntoString (",");
    }

    void Rack::setFoldedZonesText (const juce::String& names)
    {
        std::set<Zone> wish;
        for (const auto& n : juce::StringArray::fromTokens (names, ",", {}))
            for (auto zone : zoneOrder)
                if (zoneName (zone) == n.trim()) wish.insert (zone);
        if (wish == foldWish) return;
        foldWish = std::move (wish);
        relayout();
        if (onLayoutChanged) onLayoutChanged();
    }

    std::set<juce::String> Rack::shownKeys() const
    {
        std::set<juce::String> keys;
        for (const auto& e : layoutModel)
            for (const bool layerB : { false, true })
                if ((! layerB || hasLayerB (e.id)) && shownIn (e, layerB))
                    keys.insert (e.id + (layerB ? "|B|" : "|A|") + zoneName (e.zone));
        return keys;
    }

    bool Rack::unfoldNewlyShown (const std::set<juce::String>& before)
    {
        bool changed = false;
        for (const auto& e : layoutModel)
            for (const bool layerB : { false, true })
                if ((! layerB || hasLayerB (e.id)) && shownIn (e, layerB) && foldWished (e.zone)
                    && before.count (e.id + (layerB ? "|B|" : "|A|") + zoneName (e.zone)) == 0)
                { foldWish.erase (e.zone); changed = true; }
        return changed;
    }

    void Rack::revealAfterLayerLoad()
    {
        const auto before = shownKeys();
        if (revealEnabledModules())
        {
            const bool unfolded = unfoldNewlyShown (before);   // 7.8: on means SEEN
            relayout();
            writeLayoutToState();
            if (onLayoutChanged) onLayoutChanged();
            if (unfolded && onFoldChanged) onFoldChanged();
        }
    }

    Rack::ZoneHeaderControls* Rack::zoneHeaderFor (Zone zone)
    {
        for (auto& zh : zoneHeaders)
            if (zh.zone == zone) return &zh;
        return nullptr;
    }

    juce::Component* Rack::zoneInfoButton (Zone zone)
    {
        if (auto* zh = zoneHeaderFor (zone)) return zh->infoBtn.get();
        return nullptr;
    }

    void Rack::setFactoryEnableDefault (const juce::String& enableParamId, float normValue)
    {
        if (enableParamId.isNotEmpty())
            factoryEnableByParam[enableParamId] = normValue;
    }

    void Rack::zoneEnableCounts (Zone zone, int& enableable, int& on) const
    {
        enableable = 0; on = 0;
        for (const auto& e : layoutModel)
        {
            if (e.zone != zone || ! shown (e)) continue;
            for (const auto* p : framesInView (e))   // A+B: both layers' members (2026-11-23)
            {
                if (p == nullptr || p->frame == nullptr) continue;
                if (p->frame->isHostLocked()) continue;   // AD-13: the host owns this one
                const auto pid = p->frame->enableParamId();
                if (pid.isEmpty()) continue;
                ++enableable;
                if (auto* raw = apvts.getRawParameterValue (pid); raw != nullptr && raw->load() >= 0.5f)
                    ++on;
            }
        }
    }

    void Rack::setZoneEnabled (Zone zone, bool enabled)
    {
        // Group "mute with memory" over the VISIBLE enable-capable members (hidden modules stay
        // untouched — invariant). DISABLE: remember each member's current enable value, then
        // turn them all off. ENABLE: restore the remembered values so exactly the members that
        // were on come back; if nothing was remembered (the group was never bypassed — e.g. all
        // effects start off), fall back to turning the whole group ON so the toggle still acts.
        auto* zh = zoneHeaderFor (zone);

        if (! enabled)
        {
            // Merged into what is already stashed: a bypass made in another view (the other layer)
            // keeps its own memory (review 2026-11-24).
            std::map<juce::String, float> snap;
            if (zh != nullptr) snap = zh->bypassSnapshot;
            for (const auto& e : layoutModel)
            {
                if (e.zone != zone || ! shown (e)) continue;
                for (const auto* p : framesInView (e))
                {
                    if (p == nullptr || p->frame == nullptr) continue;
                    if (p->frame->isHostLocked()) continue;   // AD-13: the host owns this one
                    const auto pid = p->frame->enableParamId();
                    if (pid.isEmpty()) continue;
                    if (auto* param = apvts.getParameter (pid))
                    {
                        // Keyed by the ENABLE id, not the layout id: a bypass made in B must not be
                        // restored into A's enables (21.6 review). In A+B both layers' frames are
                        // members; on/off switches are not mirrored A -> B (2026-11-23), so each
                        // layer's value is its own. A pid already stashed keeps its first value.
                        if (snap.count (pid) == 0)
                        {
                            snap[pid] = param->getValue();   // remember
                            param->setValueNotifyingHost (0.0f);
                        }
                    }
                }
            }
            if (zh != nullptr) zh->bypassSnapshot = std::move (snap);
        }
        else
        {
            // The members of this view (in A+B both layers' frames; switches are not mirrored).
            std::vector<juce::String> pids;
            for (const auto& e : layoutModel)
            {
                if (e.zone != zone || ! shown (e)) continue;
                for (const auto* p : framesInView (e))
                {
                    if (p == nullptr || p->frame == nullptr) continue;
                    if (p->frame->isHostLocked()) continue;   // AD-13: the host owns this one
                    const auto pid = p->frame->enableParamId();
                    if (pid.isNotEmpty() && std::find (pids.begin(), pids.end(), pid) == pids.end())
                        pids.push_back (pid);
                }
            }
            // Restore what THIS view's members stashed and forget only those; a pid the bypass never
            // touched (a bypass made in the other layer's view) is left alone, and the other layer's
            // memory stays for its own restore (review 2026-11-24). Nothing of this view stashed
            // (never bypassed here) => fall back to turning the view's group on.
            bool anyStashed = false;
            if (zh != nullptr)
                for (const auto& pid : pids)
                    if (zh->bypassSnapshot.count (pid) > 0) { anyStashed = true; break; }
            for (const auto& pid : pids)
                if (auto* param = apvts.getParameter (pid))
                {
                    if (! anyStashed)
                        param->setValueNotifyingHost (1.0f);
                    else if (auto it = zh->bypassSnapshot.find (pid); it != zh->bypassSnapshot.end())
                    {
                        param->setValueNotifyingHost (it->second);
                        zh->bypassSnapshot.erase (it);
                    }
                }
        }

        syncZoneHeaderToggles();
    }

    void Rack::resetZone (Zone zone)
    {
        // Restore the group's default module selection: for every module whose FACTORY zone is
        // `zone`, put its default {zone, position, visible} back. (A module dragged OUT of this
        // zone is pulled back; a foreign module dragged IN is restored when ITS zone is reset.)
        for (auto& e : layoutModel)
            for (const auto& d : defaultLayout)
                if (d.id == e.id && d.zone == zone)
                {
                    e.zone     = d.zone;
                    e.position = d.position;
                    e.visible  = d.visible;
                    e.visibleB = d.visibleB;
                    break;
                }

        // Restore DEFAULT enable state too (user-requested: reset = default visibility + enable).
        // The factory enable value is the param's APVTS default, EXCEPT where the shipped Init
        // patch overrides it (factoryEnableByParam — e.g. oscOn is declared 0 but Init turns it
        // on). Using getDefaultValue() blindly would silence OSC/most generators (their declared
        // default is 0), which is exactly the "reset turns everything off" bug. Knobs untouched.
        if (auto* zh = zoneHeaderFor (zone)) zh->bypassSnapshot.clear();   // drop any stashed bypass
        const bool unfolded = foldWish.erase (zone) > 0;                   // 7.8: the group's default is open
        // Both layers (21.6 review): each layer's frame gets its factory (Init) enable where the
        // module is shown in that layer.
        for (const auto& e : layoutModel)
            for (const bool layerB : { false, true })
            {
                if (e.zone != zone || (layerB && ! hasLayerB (e.id)) || ! shownIn (e, layerB)) continue;
                const auto* p = placedIn (e.id, layerB);
                if (p == nullptr || p->frame == nullptr) continue;
                if (p->frame->isHostLocked()) continue;   // AD-13: the host owns this one
                const auto pid = p->frame->enableParamId();
                if (pid.isEmpty()) continue;
                if (auto* param = apvts.getParameter (pid))
                {
                    float val = param->getDefaultValue();
                    if (auto it = factoryEnableByParam.find (pid); it != factoryEnableByParam.end())
                        val = it->second;
                    param->setValueNotifyingHost (val);
                }
            }

        revealEnabledModules();      // what Init switches on must be visible (as resetAllModules does)
        relayout();
        writeLayoutToState();
        enforceHiddenDisabled();     // factory-hidden modules must stay silent (invariant)
        syncZoneHeaderToggles();
        if (onLayoutChanged) onLayoutChanged();
        if (unfolded && onFoldChanged) onFoldChanged();
    }

    void Rack::syncZoneHeaderToggles()
    {
        // The enable toggle is lit when ANY visible enable-capable member is on (so a group
        // that is only partly on still reads as "on", and a click bypasses the whole group).
        for (auto& zh : zoneHeaders)
        {
            int enableable = 0, on = 0;
            zoneEnableCounts (zh.zone, enableable, on);
            if (zh.enableBtn != nullptr)
                zh.enableBtn->setToggleState (on > 0, juce::dontSendNotification);
        }
    }

    Rack::~Rack() { setLookAndFeel (nullptr); }

    void Rack::addModule (ModuleDescriptor desc)
    {
        const auto zone = desc.defaultZone;                 // AD-10: zone declared on descriptor
        const auto id   = desc.id;
        const bool vis  = desc.defaultVisible;              // factory visibility (Story 4.3)
        const bool alignR = desc.alignRight;                // per-module H-alignment within the zone
        if (auto& tap = descriptorTap()) tap (desc);
        if (desc.pinnedOnReset) pinnedIds.push_back (id);
        auto* f = frames.add (new ModuleFrame (apvts, std::move (desc)));
        if (hosted && f->lockedWhenHosted()) f->lockForHost();   // added to a rack that already is hosted (see setHosted)
        addAndMakeVisible (*f);
        // Forward this frame's help-icon click up to the editor (Story 6.1).
        f->onHelp = [this] (const juce::String& mid) { if (onModuleHelp) onModuleHelp (mid); };
        f->onTouched = [this, id] (bool titleBar) { if (onModuleTouched) onModuleTouched (id, false, titleBar); };   // 22.5
        // A frame with a display fold (16.2) changes size at runtime: re-read its footprint
        // and re-pack the rack live — the rows below shift, exactly what the fold promises.
        f->onFootprintChanged = [this, f] { footprintChanged (placed, f); };
        // Placement uses the GRID height (quarter units), never the content-row count — those are
        // two different numbers since Story 7.4 and conflating them is what kept a module from
        // being any height other than a multiple of 114 px. The footprint is read from the FRAME
        // (not the descriptor, which was moved into it) so a fold's starting state counts.
        const auto spec = sizeClassSpec (f->effectiveSizeClass());
        placed.push_back ({ id, f, spec.cols, spec.heightUnits, alignR });

        // Seed the RackLayout model (AD-10): call order becomes within-zone position, so the
        // default layout reproduces today's insertion-order packing. Factory visibility from
        // the descriptor (default true; false => starts hidden so the rack doesn't overflow).
        int pos = 0;
        for (const auto& e : layoutModel)
            if (e.zone == zone) ++pos;
        layoutModel.push_back ({ id, zone, pos, vis, alignR, vis });
        defaultLayout.push_back ({ id, zone, pos, vis, alignR, vis });   // stock layout (for reset + isDefault)
    }

    const Rack::Placed* Rack::placedById (const juce::String& id) const
    {
        // AD-16 (21.6): while B is focused a patch module's entry resolves to B's frame — so
        // placement, the zone bypass and everything else that asks "which frame is this" follow
        // the focus by construction.
        // A+B (2026-11-23): A's frame where A shows the module, B's where only B does or where the
        // module's A | B is switched to B.
        bool useB = layerFocusB;
        if (viewBoth)
            for (const auto& e : layoutModel)
                if (e.id == id) { useB = viewFrameIsB (e); break; }
        if (useB)
            for (const auto& p : placedB)
                if (p.id == id) return &p;
        for (const auto& p : placed)
            if (p.id == id) return &p;
        return nullptr;
    }

    std::vector<bool> Rack::viewLayers (const juce::String& id) const
    {
        if (! viewBoth) return { layerFocusB && hasLayerB (id) };
        if (! hasLayerB (id)) return { false };   // an instrument module: one frame
        return { false, true };
    }

    std::vector<const Rack::Placed*> Rack::framesInView (const RackLayoutEntry& e) const
    {
        if (! viewBoth) return { placedById (e.id) };
        std::vector<const Placed*> out;
        for (const bool layerB : viewLayers (e.id))
            if (shownIn (e, layerB))
                out.push_back (placedIn (e.id, layerB));
        return out;
    }

    std::vector<const Rack::Placed*> Rack::allLayersById (const juce::String& id) const
    {
        std::vector<const Placed*> out;
        for (const auto& p : placed)  if (p.id == id) out.push_back (&p);
        for (const auto& p : placedB) if (p.id == id) out.push_back (&p);
        return out;
    }

    bool Rack::hasLayerB (const juce::String& id) const
    {
        for (const auto& p : placedB)
            if (p.id == id) return true;
        return false;
    }

    bool Rack::shownIn (const RackLayoutEntry& e, bool layerB) const
    {
        return (layerB && hasLayerB (e.id)) ? e.visibleB : e.visible;
    }

    const Rack::Placed* Rack::placedIn (const juce::String& id, bool layerB) const
    {
        if (layerB)
            for (const auto& p : placedB)
                if (p.id == id) return &p;
        for (const auto& p : placed)
            if (p.id == id) return &p;
        return nullptr;
    }

    void Rack::wireLayerSwitch (ModuleFrame& f, const juce::String& id)
    {
        f.onLayerSwitch = [this, id] (bool showB)
        {
            bothPick[id] = showB;
            relayout();   // same footprint (the two frames share a spec): only the frame swaps
        };
    }

    bool Rack::enabledIn (const juce::String& id, bool layerB) const
    {
        const auto* p = placedIn (id, layerB);
        if (p == nullptr || p->frame == nullptr) return false;
        const auto pid = p->frame->enableParamId();
        if (pid.isEmpty()) return true;
        const auto* raw = apvts.getRawParameterValue (pid);
        return raw != nullptr && raw->load() >= 0.5f;
    }

    std::vector<char> Rack::currentViewPicks() const
    {
        std::vector<char> v;
        v.reserve (layoutModel.size());
        for (const auto& e : layoutModel)
            v.push_back ((char) (viewBoth && viewFrameIsB (e)));
        return v;
    }

    void Rack::footprintChanged (std::vector<Placed>& list, ModuleFrame* f)
    {
        for (auto& p : list)
            if (p.frame == f)
            {
                const auto s = sizeClassSpec (f->effectiveSizeClass());
                p.cols = s.cols; p.units = s.heightUnits;
            }
        relayout();
        // The rack's height keeps the room for every display unfolded (layout), so this refit
        // finds the height it had. It is the net below that rule: a mix of folded and unfolded
        // displays that packs taller than all of them unfolded still gets a window that holds it.
        if (onLayoutChanged) onLayoutChanged();
    }

    void Rack::addLayerBModule (const juce::String& layerAId, ModuleDescriptor desc)
    {
        desc.layerB = true;
        if (auto& tap = descriptorTap()) tap (desc);
        auto* f = frames.add (new ModuleFrame (apvts, std::move (desc)));
        addChildComponent (*f);   // hidden until B is focused (layout() decides)
        wireLayerSwitch (*f, layerAId);
        for (const auto& p : placed)   // A's frame gets the same switch
            if (p.id == layerAId && p.frame != nullptr) wireLayerSwitch (*p.frame, layerAId);
        f->onHelp = [this] (const juce::String& mid) { if (onModuleHelp) onModuleHelp (mid); };
        f->onTouched = [this, layerAId] (bool titleBar) { if (onModuleTouched) onModuleTouched (layerAId, true, titleBar); };   // 22.5
        f->onFootprintChanged = [this, f] { footprintChanged (placedB, f); };
        const auto spec = sizeClassSpec (f->effectiveSizeClass());
        bool alignR = false;
        for (const auto& p : placed)
            if (p.id == layerAId) alignR = p.alignRight;
        placedB.push_back ({ layerAId, f, spec.cols, spec.heightUnits, alignR });
    }

    void Rack::setLayerView (int view)
    {
        if (view == layerView()) return;
        if (viewBoth && view != 2)
            bothPick.clear();   // leaving A+B forgets the A | B picks (maintainer 2026-11-24)
        layerFocusB = view == 1;
        viewBoth    = view == 2;
        relayout();   // the same zones and order, the other view's frames and visible set (21.6 review)
        // No onLayoutChanged: every zone is sized for the tallest view already (layout), so a
        // switch never resizes the window.
    }

    void Rack::pickLayer (const juce::String& id, bool layerB)
    {
        if (! viewBoth || ! hasLayerB (id)) return;
        if (auto it = bothPick.find (id); it != bothPick.end() && it->second == layerB) return;
        bothPick[id] = layerB;
        relayout();
    }

    void Rack::clearLayerPicks()
    {
        if (bothPick.empty()) return;
        bothPick.clear();
        if (viewBoth) relayout();   // back to "the layer it is on in"
    }

    juce::String Rack::zoneName (Zone zone) { return zoneText (zone); }

    void Rack::relayout()
    {
        layout (getWidth(), /*apply*/ true);
        repaint();
    }

    void Rack::driveEnable (const juce::String& id, bool show)
    {
        // hide  => force the module disabled (it's "not present" for the synth);
        // show  => restore its FACTORY-DEFAULT enable state, NOT force-on — e.g. CROSS MOD
        //          defaults to disabled, so re-showing it must leave it disabled.
        // 21.6 review: visibility is per layer, so a show/hide drives the edited layer's enable —
        // in A+B both layers' (2026-11-23).
        for (const bool layerB : viewLayers (id))
            driveEnableLayer (id, layerB, show);
    }

    void Rack::driveEnableLayer (const juce::String& id, bool layerB, bool show)
    {
        if (layerB && ! hasLayerB (id)) layerB = false;   // an instrument module has one frame
        const auto* p = placedIn (id, layerB);
        if (p == nullptr || p->frame == nullptr || p->frame->isHostLocked()) return;   // AD-13: never write a host-locked enable
        const auto pid = p->frame->enableParamId();
        if (pid.isNotEmpty())
            if (auto* param = apvts.getParameter (pid))
                param->setValueNotifyingHost (show ? param->getDefaultValue() : 0.0f);
    }

    void Rack::setModuleVisible (const juce::String& id, bool visible)
    {
        // Interactive toggle: flip visibility AND couple the enable (hide ⇒ disable,
        // show ⇒ enable once). Order is owned by the list, so position is kept.
        bool changed = false;
        const auto before = shownKeys();
        for (auto& e : layoutModel)
            if (e.id == id && shown (e) != visible)
            {
                for (const bool layerB : viewLayers (e.id)) visFlag (e, layerB) = visible;   // A+B: both
                changed = true;
            }
        if (! changed) return;
        const bool unfolded = unfoldNewlyShown (before);   // 7.8
        driveEnable (id, visible);   // the edited layer's enable
        relayout();
        writeLayoutToState();
        if (onLayoutChanged) onLayoutChanged();
        if (unfolded && onFoldChanged) onFoldChanged();
        if (visible && onModuleRevealed) onModuleRevealed (id);
    }

    void Rack::setModuleAlignRight (const juce::String& id, bool alignRight)
    {
        bool changed = false;
        for (auto& e : layoutModel)
            if (e.id == id && e.alignRight != alignRight) { e.alignRight = alignRight; changed = true; }
        if (! changed) return;
        relayout();                 // UI-only: no enable coupling (unlike setModuleVisible)
        writeLayoutToState();
        if (onLayoutChanged) onLayoutChanged();
    }

    void Rack::applyLayoutOrder (const std::vector<std::pair<juce::String, rack::Zone>>& ordered)
    {
        // The customization list is the authority on order + zone: assign each listed module
        // its zone and a within-zone position = its running index among same-zone entries in
        // `ordered`. Visibility is left untouched (owned by setModuleVisible).
        std::vector<std::pair<Zone, int>> next;   // per-zone running counter
        auto counterFor = [&] (Zone z) -> int&
        {
            for (auto& c : next) if (c.first == z) return c.second;
            next.push_back ({ z, 0 });
            return next.back().second;
        };

        const auto before = shownKeys();
        for (const auto& [id, zone] : ordered)
            for (auto& e : layoutModel)
                if (e.id == id) { e.zone = zone; e.position = counterFor (zone)++; break; }

        const bool unfolded = unfoldNewlyShown (before);   // 7.8: a shown module dragged into a folded zone
        relayout();
        writeLayoutToState();
        if (onLayoutChanged) onLayoutChanged();
        if (unfolded && onFoldChanged) onFoldChanged();
    }

    // --- Layout persistence (Story 4.3, AD-11) --------------------------------------

    Rack::Zone Rack::zoneFromName (const juce::String& name)
    {
        if (name == "MODULATION")    return Zone::Modulation;
        if (name == "PROCESSING")    return Zone::Processing;
        if (name == "VISUALIZATION") return Zone::Visualization;
        if (name == "MASTER BUS")    return Zone::MasterBus;
        if (name == "INPUT")         return Zone::Input;
        return Zone::Generators;
    }

    juce::var Rack::entriesToVar (const std::vector<RackLayoutEntry>& entries) const
    {
        // Grouped by zone (maintainer 2026-10-03: the flat list of 38 five-line records was hard
        // to read): one object keyed by zone name in render order, each an array of
        // {id, vis, alignR} in zone order. The array index IS the position, so moving a line
        // moves the module and a line cut from one zone and pasted into another moves it there.
        // Every zone is written, empty or not, so a hand edit can see where a module may go.
        auto* root = new juce::DynamicObject();
        auto zonesWritten = zoneOrder;
        for (const auto& e : entries)   // a zone outside the render order still gets written
            if (std::find (zonesWritten.begin(), zonesWritten.end(), e.zone) == zonesWritten.end())
                zonesWritten.push_back (e.zone);
        for (auto zone : zonesWritten)
        {
            std::vector<const RackLayoutEntry*> es;
            for (const auto& e : entries)
                if (e.zone == zone) es.push_back (&e);
            std::stable_sort (es.begin(), es.end(),
                              [] (const RackLayoutEntry* a, const RackLayoutEntry* b)
                              { return a->position < b->position; });
            juce::Array<juce::var> arr;
            for (const auto* e : es)
            {
                auto* o = new juce::DynamicObject();
                o->setProperty ("id",     e->id);
                o->setProperty ("vis",    e->visible);
                if (hasLayerB (e->id))
                    o->setProperty ("visB", e->visibleB);   // 21.6 review: B's own visibility
                o->setProperty ("alignR", e->alignRight);
                arr.add (juce::var (o));
            }
            root->setProperty (zoneName (zone), arr);
        }
        return juce::var (root);
    }

    void Rack::forEachLayoutItem (const juce::var& v, const std::function<void (const LayoutItem&)>& fn)
    {
        // Both shapes read, append-only: the grouped object (2026-10-03) and the flat array
        // ({id, zone, pos, vis, alignR}) every preset and RackLayout.json before it carried.
        // A field the data does not have stays void, so the caller keeps its current value.
        if (auto* obj = v.getDynamicObject())
        {
            for (const auto& prop : obj->getProperties())
                if (auto* arr = prop.value.getArray())
                    for (int i = 0; i < arr->size(); ++i)
                    {
                        const auto& item = arr->getReference (i);
                        LayoutItem it;
                        it.id     = item.getProperty ("id", {}).toString();
                        it.zone   = prop.name.toString();
                        it.pos    = i;
                        it.vis    = item.getProperty ("vis", {});
                        it.visB   = item.getProperty ("visB", {});
                        it.alignR = item.getProperty ("alignR", {});
                        if (it.id.isNotEmpty()) fn (it);
                    }
            return;
        }
        if (auto* arr = v.getArray())
            for (const auto& item : *arr)
            {
                LayoutItem it;
                it.id     = item.getProperty ("id", {}).toString();
                it.zone   = item.getProperty ("zone", {}).toString();
                it.pos    = item.getProperty ("pos", {});
                it.vis    = item.getProperty ("vis", {});
                it.alignR = item.getProperty ("alignR", {});
                if (it.id.isNotEmpty()) fn (it);
            }
    }

    void Rack::mergeLayoutItem (std::vector<RackLayoutEntry>& into, const LayoutItem& it)
    {
        for (auto& e : into)
            if (e.id == it.id)
            {
                if (it.zone.isNotEmpty())  e.zone       = zoneFromName (it.zone);
                if (! it.pos.isVoid())     e.position   = (int)  it.pos;
                if (! it.vis.isVoid())     e.visible    = (bool) it.vis;
                // B's own flag; data from before it (2026-11-19) copies A's - the load's reveal /
                // hide passes then settle B on what B actually uses.
                if (! it.visB.isVoid())    e.visibleB   = (bool) it.visB;
                else if (! it.vis.isVoid()) e.visibleB  = (bool) it.vis;
                if (! it.alignR.isVoid())  e.alignRight = (bool) it.alignR;
                return;
            }
    }

    juce::var Rack::layoutToVar() const        { return entriesToVar (layoutModel); }
    juce::var Rack::defaultLayoutToVar() const { return entriesToVar (defaultLayout); }

    void Rack::setDefaultLayout (const juce::var& fileEntries)
    {
        // Merge the file over the descriptor seed, by id. A module the file predates keeps its
        // descriptor default (so a new module needs no hand edit to appear in the file's world);
        // an id the rack no longer has is ignored. The current model follows: this runs at
        // build time, before any stored layout is applied on top (reloadLayoutFromState).
        forEachLayoutItem (fileEntries, [this] (const LayoutItem& it) { mergeLayoutItem (defaultLayout, it); });
        showPinned (defaultLayout);   // a pinned module is part of every default (21.6: LAYERS)
        layoutModel = defaultLayout;
        relayout();
    }

    void Rack::adoptCurrentAsDefault()
    {
        defaultLayout = layoutModel;   // what is on screen now IS the default from here on
        showPinned (defaultLayout);
        writeLayoutToState();          // model == default ⇒ the state property clears
        if (onDefaultLayoutChanged) onDefaultLayoutChanged (defaultLayoutToVar());
    }

    void Rack::applyLayoutVar (const juce::var& v)
    {
        // Restore from persisted layout: set zone/position/visible by id. Unknown ids are
        // ignored; modules absent from the data get their FACTORY default. NO enable coupling
        // and NO write-back here — this is the load path (enables come from their own params).
        // Start from the stock layout, not from whatever is on screen: a module added after a
        // preset was saved (GRAIN, 17.1) has no entry in that preset, and without this reset it
        // kept the visibility the PREVIOUS patch left behind — once `Grain Cloud` had shown it,
        // `Sampler Demo` and every other older preset showed it too (maintainer 2026-10-02).
        // A preset with no layout at all already took this route (reloadLayoutFromState).
        layoutModel = defaultLayout;
        std::vector<juce::String> noVisB;   // patch modules stored before visibility was per layer
        forEachLayoutItem (v, [this, &noVisB] (const LayoutItem& it)
        {
            mergeLayoutItem (layoutModel, it);
            if (it.visB.isVoid() && ! it.vis.isVoid() && hasLayerB (it.id)) noVisB.push_back (it.id);
        });
        splitLegacyVisibility (noVisB);
        relayout();
        if (onLayoutChanged) onLayoutChanged();
    }

    void Rack::splitLegacyVisibility (const std::vector<juce::String>& ids)
    {
        // Layout data from before 2026-11-19 has ONE visibility, written under "shown if on in A or
        // in B" — a module B uses (B's Init LFO 1 + MOD MATRIX) was stored visible for A as well.
        // Split it once by who uses it: on in B only ⇒ B's module, gone from A; on in A only ⇒ gone
        // from B; on in both or neither ⇒ as stored (the player's choice). Saved per layer from now on.
        auto isOn = [this] (const juce::String& id, bool layerB)
        {
            const auto* p = placedIn (id, layerB);
            if (p == nullptr || p->frame == nullptr) return false;
            const auto pid = p->frame->enableParamId();
            if (pid.isEmpty()) return true;   // nothing to read: treat as used
            const auto* raw = apvts.getRawParameterValue (pid);
            return raw != nullptr && raw->load() > 0.5f;
        };
        for (auto& e : layoutModel)
            if (std::find (ids.begin(), ids.end(), e.id) != ids.end() && e.visible)
            {
                const bool a = isOn (e.id, false), b = isOn (e.id, true);
                if (b && ! a) e.visible  = false;
                if (a && ! b) e.visibleB = false;
            }
    }

    bool Rack::isDefaultLayout() const
    {
        for (const auto& e : layoutModel)
        {
            bool matched = false;
            for (const auto& d : defaultLayout)
                if (d.id == e.id)
                {
                    if (d.zone != e.zone || d.position != e.position || e.visible != d.visible
                        || (hasLayerB (e.id) && e.visibleB != d.visibleB)
                        || e.alignRight != d.alignRight) return false;
                    matched = true; break;
                }
            if (! matched) return false;
        }
        return true;
    }

    void Rack::writeLayoutToState()
    {
        const juce::Identifier prop (kLayoutStateProp);
        if (isDefaultLayout())
            apvts.state.removeProperty (prop, nullptr);              // default ⇒ no property (clean preset)
        else
            apvts.state.setProperty (prop, juce::JSON::toString (layoutToVar()), nullptr);
    }

    void Rack::resetLayout (bool unfold)
    {
        layoutModel = defaultLayout;   // the player's default (RackLayout.json; descriptor seed)
        revealEnabledModules();        // on ⇒ visible outranks the file (first rule of the rack)
        const bool unfolded = unfold && ! foldWish.empty();
        if (unfolded) foldWish.clear();   // 7.8: the default rack is open
        relayout();
        writeLayoutToState();          // now default ⇒ clears the property
        enforceHiddenDisabled();       // factory-hidden modules must be silent (invariant)
        if (onLayoutChanged) onLayoutChanged();
        if (unfolded && onFoldChanged) onFoldChanged();
    }

    bool Rack::showPinned (std::vector<RackLayoutEntry>& entries) const
    {
        bool changed = false;
        for (auto& e : entries)
            if (! e.visible && std::find (pinnedIds.begin(), pinnedIds.end(), e.id) != pinnedIds.end())
            { e.visible = true; changed = true; }
        return changed;
    }

    void Rack::showFactoryReset (bool factory)
    {
        for (auto* f : frames)
            if (f != nullptr)
                f->showFactoryReset (factory);
    }

    void Rack::resetAllModules()
    {
        // Every module's own ↺, visible or not: the body-derived param family, the paged steps
        // (STEP SEQ ends up EMPTY, where a bare params-to-default leaves every step on at the
        // root), and the extras (WAVETABLE drops user banks, the scope its time-base, PRESETS
        // its F-key bank). Enables are not touched by doReset — the caller's resetToDefault
        // has already put them at Init (OSC 1..3 on).
        const auto before = shownKeys();
        for (auto* f : frames)
            if (f != nullptr)
                f->doReset();

        // Layout untouched — except that what Init switched on must be visible (invariant), so a
        // preset that had hidden the oscillators does not leave RESET sounding like nothing —
        // and a pinned module (LAYERS, 21.6) is back on screen.
        const bool pinnedShown = showPinned (layoutModel);
        if (revealEnabledModules() || pinnedShown)
        {
            const bool unfolded = unfoldNewlyShown (before);   // 7.8: what Init switches on is seen
            relayout();
            writeLayoutToState();
            if (onLayoutChanged) onLayoutChanged();
            if (unfolded && onFoldChanged) onFoldChanged();
        }
        enforceHiddenDisabled();
        syncZoneHeaderToggles();
    }

    void Rack::hideInactiveModules()
    {
        const bool hid = hideUnusedModules();
        bool folded = false;
        for (auto zone : zoneOrder)
        {
            if (foldWished (zone) || shownCountIn (zone) > 0 || (zone == Zone::Input && ! inputFoldable)) continue;
            bool band = false;
            for (const auto& e : layoutModel)
                band = band || (e.zone == zone && (shownIn (e, false) || shownIn (e, true)));
            if (band) { foldWish.insert (zone); folded = true; }
        }
        if (! hid && ! folded) return;
        relayout();
        if (hid) writeLayoutToState();
        if (onLayoutChanged) onLayoutChanged();
        if (hid) enforceHiddenDisabled();
        if (folded && onFoldChanged) onFoldChanged();
    }

    void Rack::reloadLayoutFromState (bool presetLoad)
    {
        const auto before = shownKeys();   // 7.8: before the model is replaced
        const auto s = apvts.state.getProperty (juce::Identifier (kLayoutStateProp)).toString();
        if (s.isNotEmpty())
            applyLayoutVar (juce::JSON::parse (s));
        else
        {
            layoutModel = defaultLayout;   // no stored layout ⇒ stock
            relayout();
            if (onLayoutChanged) onLayoutChanged();
        }
        // BEFORE enforcing the hidden⇒silent invariant: reveal any module that is ON but that the
        // layout hides (e.g. a preset using the default-hidden COMPRESSOR). "On ⇒ visible" is the
        // first rule and outranks any layout, the player's default file included (maintainer
        // 2026-10-03) — a module the file hides must therefore be OFF to stay hidden, which is why
        // Init switches the MOD MATRIX off. On a preset load the reverse holds too: what the preset
        // leaves off goes away, so the rack reads as the patch. Not at start-up — the LiveState
        // restores the bench as left.
        bool changed = revealEnabledModules();
        if (presetLoad)
            changed = hideUnusedModules() || changed;
        if (changed)
        {
            relayout();
            writeLayoutToState();
            if (onLayoutChanged) onLayoutChanged();
        }
        // 7.8: a module the load shows in a folded zone that was not shown before unfolds it - the
        // preset's own layout counts as well as the reveal. An explicit load only: the start-up
        // restore and a host's hand-over bring the bench as left, folds included.
        if (presetLoad && unfoldNewlyShown (before))
        {
            relayout();
            if (onLayoutChanged) onLayoutChanged();
            if (onFoldChanged) onFoldChanged();
        }
        enforceHiddenDisabled();   // any STILL-hidden module ⇒ silent (invariant)
    }

    bool Rack::hideUnusedModules()
    {
        bool changed = false;
        for (auto& e : layoutModel)
            for (const bool layerB : { false, true })   // per layer (21.6 review)
            {
                if (layerB && ! hasLayerB (e.id)) continue;
                if (! shownIn (e, layerB)) continue;
                if (e.zone == Zone::MasterBus || e.zone == Zone::Input) continue;   // infrastructure, not patch
                if (isVisualOnly (e.id)) continue;                                   // the player's scope, not the preset's
                const auto* p = placedIn (e.id, layerB);
                if (p == nullptr || p->frame == nullptr || p->frame->isHostLocked()) continue;   // AD-13: leave it
                const auto pid = p->frame->enableParamId();
                if (pid.isEmpty()) continue;   // nothing to read — leave it
                if (auto* param = apvts.getParameter (pid); param != nullptr && param->getValue() <= 0.5f)
                { visFlag (e, layerB) = false; changed = true; }   // off in this layer ⇒ hidden there
            }
        return changed;
    }

    void Rack::enforceHiddenDisabled()
    {
        if (hosted) return;   // the host owns the state; the editor only reads it (see setHosted)
        for (const auto& e : layoutModel)
            for (const bool layerB : { false, true })   // per layer (21.6 review)
                if ((! layerB || hasLayerB (e.id)) && ! shownIn (e, layerB))
                    driveEnableLayer (e.id, layerB, false);   // hidden ⇒ silent (invariant)
    }

    bool Rack::isVisualOnly (const juce::String& id) const
    {
        const auto* p = placedById (id);
        return p != nullptr && p->frame != nullptr && p->frame->isVisualOnly();
    }

    bool Rack::revealEnabledModules()
    {
        bool changed = false;
        for (auto& e : layoutModel)
            for (const bool layerB : { false, true })   // per layer (21.6 review): on in a layer ⇒ shown there
            {
                if (layerB && ! hasLayerB (e.id)) continue;
                // A hidden VISUAL-ONLY module stays hidden: the user put the scope away, and no preset
                // is entitled to bring back the 266 px that bought. Its enable param is driven off by
                // enforceHiddenDisabled, which for a display only stops it drawing.
                if (shownIn (e, layerB) || isVisualOnly (e.id)) continue;
                const auto* p = placedIn (e.id, layerB);
                if (p == nullptr || p->frame == nullptr || p->frame->isHostLocked()) continue;   // AD-13: the host owns this one
                const auto pid = p->frame->enableParamId();
                if (pid.isNotEmpty())
                    if (auto* param = apvts.getParameter (pid); param != nullptr && param->getValue() > 0.5f)
                    { visFlag (e, layerB) = true; changed = true; }   // enabled ⇒ show (leave the enable as-is)
            }
        return changed;
    }

    void Rack::setZoneVisible (Zone zone, bool visible)
    {
        // Bulk-set every module in the zone (no separate zone state). The zone's header is
        // derived in layout() — emptying a zone makes its header disappear automatically.
        // Each member's enable is coupled too (hide ⇒ disable, show ⇒ enable once).
        bool changed = false;
        const auto before = shownKeys();
        for (auto& e : layoutModel)
            if (e.zone == zone && shown (e) != visible)
            {
                for (const bool layerB : viewLayers (e.id)) visFlag (e, layerB) = visible;   // A+B: both
                driveEnable (e.id, visible);   // the edited layer's enable (A+B: both)
                changed = true;
            }
        if (! changed) return;
        const bool unfolded = unfoldNewlyShown (before);   // 7.8
        relayout();
        writeLayoutToState();
        if (onLayoutChanged) onLayoutChanged();
        if (unfolded && onFoldChanged) onFoldChanged();
    }

    bool Rack::isModuleVisible (const juce::String& id) const
    {
        for (const auto& e : layoutModel)
            if (e.id == id) return shown (e);
        return false;
    }

    std::vector<Rack::ModuleInfo> Rack::modulesInZone (Zone zone) const
    {
        std::vector<const RackLayoutEntry*> es;
        for (const auto& e : layoutModel)
            if (e.zone == zone) es.push_back (&e);
        std::stable_sort (es.begin(), es.end(),
                          [] (const RackLayoutEntry* a, const RackLayoutEntry* b)
                          { return a->position < b->position; });

        std::vector<ModuleInfo> out;
        for (const auto* e : es)
        {
            juce::String title = e->id;
            if (const auto* p = placedById (e->id); p != nullptr && p->frame != nullptr)
                title = p->frame->moduleTitle();
            out.push_back ({ e->id, title, shown (*e), e->alignRight });
        }
        return out;
    }

    int Rack::preferredHeight (int width) const
    {
        // layout() does not mutate when apply == false, but it is non-const (it writes
        // member scratch only when applying) — measure via a const_cast-free copy path.
        // Every zone is as tall as the tallest of the views A, B and A+B (layout), so the height
        // is the same in each (maintainer 2026-11-19: switching must not resize the window).
        return const_cast<Rack*> (this)->layout (width, /*apply*/ false);
    }

    int Rack::maxHeight (int width) const
    {
        // What the rack needs at `width` for every module that MAY appear — which is NOT every
        // module that exists (Story 7.3). The set is "visible now, OR visible in the descriptor
        // defaults":
        //   · a preset revealing a module it enables (revealEnabledModules) can only ever add to
        //     the visible set, so the measurement never oscillates while switching presets — the
        //     property PR #27 was built for;
        //   · a module the user hid in the MODULES panel drops out and gives its height BACK.
        //     Before 7.3 this measured everything unconditionally, so hiding a module bought
        //     exactly nothing while the fit scale sat at its readable floor.
        // Measure with apply == false so nothing on screen moves; the model is restored either way.
        // A VISUAL-ONLY module (scope, spectrum) is the exception: it cannot be revealed behind the
        // user's back — revealEnabledModules skips it — so what it frees, it frees for good. Before
        // this, hiding either of them changed the worst case by nothing at all, while the panel's
        // own over-budget advice said "hide a module" (maintainer measured it: 1732 px, unmoved).
        auto* self  = const_cast<Rack*> (this);
        auto  saved = self->layoutModel;
        for (auto& e : self->layoutModel)
        {
            // Worst case over BOTH layers (21.6 review): the rack must fit whichever is edited.
            if (hasLayerB (e.id)) e.visible = e.visible || e.visibleB;
            if (! e.visible && ! isVisualOnly (e.id))
                for (const auto& d : defaultLayout)
                    if (d.id == e.id) { e.visible = d.visible || d.visibleB; break; }
            e.visibleB = e.visible;
        }
        // A folded display (16.2) measures at its EXPANDED footprint, so unfolding it can
        // never overflow the window the way a preset-revealed module could — the same
        // worst-case principle PR #27 established for visibility.
        auto savedPlaced = self->placed;
        for (auto& p : self->placed)
            if (p.frame != nullptr && p.frame->effectiveSizeClass() != p.frame->maxSizeClass())
            {
                const auto s = sizeClassSpec (p.frame->maxSizeClass());
                p.cols = s.cols; p.units = s.heightUnits;
            }
        self->ignoreFolds = true;   // 7.8: a click on a band must not rescale the window under the pointer
        const int h = self->layout (width, /*apply*/ false);
        self->ignoreFolds = false;
        self->placed      = std::move (savedPlaced);
        self->layoutModel = std::move (saved);
        return h;
    }

    int Rack::layout (int width, bool apply)
    {
        if (apply)
        {
            zoneBands.clear();
            // Hide every zone-header control up-front; the loop below re-shows + positions the
            // controls of each zone that is actually rendered this pass.
            for (auto& zh : zoneHeaders)
            {
                if (zh.enableBtn) zh.enableBtn->setVisible (false);
                if (zh.resetBtn)  zh.resetBtn->setVisible (false);
                if (zh.infoBtn)   zh.infoBtn->setVisible (false);
                if (zh.foldBtn)   zh.foldBtn->setVisible (false);
                if (zh.countLbl)  zh.countLbl->setVisible (false);
            }
        }

        std::vector<ModuleFrame*> shownFrames;   // frames actually placed this pass (apply only)

        const int gridLeft  = kPad;
        const int gridWidth = juce::jmax (cols, width - 2 * kPad);   // guard tiny widths
        // Floor at 1: at a very small width the gutters can exceed gridWidth, making the raw cell
        // width negative (broken/negative bounds). 1px is a safe degenerate fallback.
        const int wc        = juce::jmax (1, (gridWidth - (cols - 1) * kGutter) / cols);   // Wc

        int y = kPad;

        for (auto zone : zoneOrder)
        {
            // Derived zone visibility (Story 4.2): a zone with no visible module contributes
            // NO header band, no modules, no height — the header disappears automatically.
            // 21.6 review (maintainer 2026-11-19): a zone shows when EITHER layer has a module in
            // it, so the zone headers and separators stand still when A/B is switched.
            bool anyVisible = false;
            for (const auto& e : layoutModel)
                if (e.zone == zone && (shownIn (e, false) || shownIn (e, true))) { anyVisible = true; break; }
            if (! anyVisible)
                continue;

            // --- full-width zone header band ---
            if (apply)
            {
                ZoneBand band { zoneText (zone), zoneTag (zone),
                                { gridLeft, y, gridWidth, kZoneHeaderH } };
                band.lineStartX = gridLeft + kZoneLabelW;
                band.lineEndX   = gridLeft + gridWidth - 4;   // full width until the controls trim it

                // Standard controls sit at the RIGHT edge, same order/sizes as a module header
                // (far-right: enable 24 → reset 20 → info 20). The separator line runs between
                // the title and this cluster. Vertically centred in the header band.
                if (auto* zh = zoneHeaderFor (zone))
                {
                    const int cyc = y + kZoneHeaderH / 2;
                    const int bh  = 18, gap = 4;
                    int cx = gridLeft + gridWidth - 4;   // right edge (matches module header pad)

                    int enableable = 0, on = 0;
                    zoneEnableCounts (zone, enableable, on);

                    if (zh->enableBtn != nullptr && enableable > 0)
                    {
                        cx -= 24;
                        zh->enableBtn->setBounds (cx, cyc - bh / 2, 24, bh);
                        zh->enableBtn->setToggleState (on > 0, juce::dontSendNotification);
                        zh->enableBtn->setVisible (true);
                        cx -= gap;
                    }
                    if (zh->resetBtn != nullptr)
                    {
                        cx -= 20;
                        zh->resetBtn->setBounds (cx, cyc - bh / 2, 20, bh);
                        zh->resetBtn->setVisible (true);
                        cx -= gap;
                    }
                    if (zh->infoBtn != nullptr)
                    {
                        cx -= 20;
                        zh->infoBtn->setBounds (cx, cyc - bh / 2, 20, bh);
                        zh->infoBtn->setVisible (true);
                        cx -= gap;
                    }
                    band.lineEndX = cx - 2;   // separator stops just left of the cluster

                    // 7.8: chevron + title at the left end, on a folded band the count after it.
                    if (zh->foldBtn != nullptr)
                    {
                        const bool folded = isZoneFolded (zone);
                        const bool can    = zone != Zone::Input || inputFoldable;
                        auto* fb = static_cast<ZoneFoldButton*> (zh->foldBtn.get());
                        int lx = gridLeft + fb->idealWidth();
                        fb->setBounds (gridLeft, y, fb->idealWidth(), kZoneHeaderH);
                        fb->setToggleState (folded, juce::dontSendNotification);
                        fb->setEnabled (can);
                        fb->setTooltip (! can ? (german ? juce::String::fromUTF8 ("Einklappen braucht ein angeschlossenes MIDI-Keyboard")
                                                        : juce::String ("Folding needs a connected MIDI keyboard"))
                                              : folded ? (german ? "Zone aufklappen" : "Unfold this zone")
                                                       : (german ? "Zone einklappen - die Module spielen weiter" : "Fold this zone - its modules keep playing"));
                        fb->setVisible (true);
                        if (folded && zh->countLbl != nullptr)
                        {
                            const int n = shownCountIn (zone);
                            const auto text = juce::String (n) + (german ? (n == 1 ? " Modul" : " Module") : (n == 1 ? " module" : " modules"));
                            const int lw = juce::GlyphArrangement::getStringWidthInt (zoneCountFont(), text) + 4;
                            zh->countLbl->setText (text, juce::dontSendNotification);
                            zh->countLbl->setBounds (lx + 4, y, lw, kZoneHeaderH);
                            zh->countLbl->setVisible (true);
                            lx += 4 + lw;
                        }
                        band.lineStartX = juce::jmax (band.lineStartX, lx + 8);
                    }
                }

                zoneBands.push_back (band);
            }
            y += kZoneHeaderH + kGutter;

            // 7.8: a folded zone is its band - no frames, no rows. Not while the worst case is
            // measured (maxHeight): the fit scale does not know the fold.
            if (! ignoreFolds && isZoneFolded (zone))
                continue;

            // --- pack this zone's frames into the cols-wide grid (row-major first-fit) ---
            const int zoneTopY = y;
            std::vector<std::vector<char>> occ;   // occupancy, grown on demand

            auto ensureRows = [&] (int upto)
            {
                while ((int) occ.size() <= upto)
                    occ.emplace_back ((size_t) cols, (char) 0);   // all columns free
            };
            auto fits = [&] (int r, int c, int fcols, int units) -> bool
            {
                if (c + fcols > cols) return false;
                for (int rr = r; rr < r + units; ++rr)
                {
                    if (rr >= (int) occ.size()) continue;   // beyond the grid = free
                    for (int cc = c; cc < c + fcols; ++cc)
                        if (occ[(size_t) rr][(size_t) cc]) return false;
                }
                return true;
            };

            struct Placement { ModuleFrame* frame; int fc, fr, fcols, funits; bool alignRight; };
            std::vector<Placement> zonePlaced;
            int maxRowUsed = -1, maxColUsed = -1;

            // AD-10: walk the RackLayout model for this zone — visible only, ordered by
            // position — instead of raw insertion order of `placed`. Position is seeded in
            // call order (addModule), so the default layout packs identically to before.
            std::vector<const RackLayoutEntry*> entries;
            for (const auto& e : layoutModel)
                if (e.zone == zone && shown (e))
                    entries.push_back (&e);
            std::stable_sort (entries.begin(), entries.end(),
                              [] (const RackLayoutEntry* a, const RackLayoutEntry* b)
                              { return a->position < b->position; });
            // Within the zone, pack LEFT-aligned modules before RIGHT-aligned ones (stable, so
            // position order is preserved inside each group). This guarantees a left-aligned
            // module (PRESETS) claims the leftmost columns regardless of where the right-aligned
            // ones (STEREO/MASTER) sit in the position order. No-op for zones with no right group.
            std::stable_partition (entries.begin(), entries.end(),
                                   [] (const RackLayoutEntry* e) { return ! e->alignRight; });

            for (const auto* e : entries)
            {
                const auto* pl = placedById (e->id);
                if (pl == nullptr || pl->frame == nullptr) continue;
                // Clamp the footprint width to the rack width: a module wider than `cols` would make
                // the inner fit-loop's `c + fcols <= cols` never true, so `found` never flips and the
                // outer `for(;!found;++fr)` loops forever (growing rows unbounded). Placing it
                // full-width is the sane fallback for such a misconfiguration.
                const int fcols = juce::jmin (pl->cols, cols), funits = pl->units;

                // first free top-left cell that fits the cols×units footprint
                int fr = 0, fc = 0;
                for (bool found = false; ! found; ++fr)
                    for (int c = 0; c + fcols <= cols; ++c)
                        if (fits (fr, c, fcols, funits)) { fc = c; found = true; break; }
                --fr;   // the for-loop over-incremented once after finding

                ensureRows (fr + funits - 1);
                for (int rr = fr; rr < fr + funits; ++rr)
                    for (int cc = fc; cc < fc + fcols; ++cc)
                        occ[(size_t) rr][(size_t) cc] = 1;

                if (apply)
                    zonePlaced.push_back ({ pl->frame, fc, fr, fcols, funits, e->alignRight });

                maxRowUsed = juce::jmax (maxRowUsed, fr + funits - 1);
                maxColUsed = juce::jmax (maxColUsed, fc + fcols - 1);
            }

            if (apply)
            {
                // Per-module horizontal alignment (AD-10 follow-up): right-aligned modules are
                // shifted, as one block, to hug the right edge; left-aligned modules keep their
                // flush-left column. The MASTER BUS uses this to keep PRESETS on the left and
                // STEREO/MASTER/COMPRESSOR on the right (balancing the zone title). Zones with no
                // right-aligned module get shift 0 everywhere = the old flush-left packing.
                // Computed PER ROW (a zone can be multi-row): each row's right-aligned block is
                // shifted so its rightmost column lands on the last grid column. Exact for the
                // single-row master bus and correct for right-aligned modules in wider zones.
                std::vector<int> rightMaxCol ((size_t) juce::jmax (0, maxRowUsed + 1), -1);
                for (const auto& t : zonePlaced)
                    if (t.alignRight)
                        for (int rr = t.fr; rr < t.fr + t.funits && rr < (int) rightMaxCol.size(); ++rr)
                            rightMaxCol[(size_t) rr] = juce::jmax (rightMaxCol[(size_t) rr], t.fc + t.fcols - 1);

                for (const auto& t : zonePlaced)
                {
                    int colShift = 0;
                    if (t.alignRight)
                    {
                        int rmax = -1;   // tightest right col over the rows this frame occupies
                        for (int rr = t.fr; rr < t.fr + t.funits && rr < (int) rightMaxCol.size(); ++rr)
                            rmax = juce::jmax (rmax, rightMaxCol[(size_t) rr]);
                        if (rmax >= 0) colShift = cols - 1 - rmax;
                    }
                    const int px = gridLeft + (t.fc + colShift) * (wc + kGutter);
                    const int py = zoneTopY + t.fr * (kHu + kGutter);
                    const int pw = t.fcols * wc + (t.fcols - 1) * kGutter;
                    const int ph = t.funits * kHu + (t.funits - 1) * kGutter;
                    t.frame->setBounds (px, py, pw, ph);
                    shownFrames.push_back (t.frame);
                }
            }

            // ...and it is as tall as the tallest packing of the three views (A, B, A+B), so every
            // zone below starts at the same y in each — only a zone's CONTENT changes on a switch.
            // ...and as tall as each view needs with every display unfolded (WAVE, CURVE): the room a
            // fold can take is kept, so a click on a fold moves the modules and never the window
            // (maintainer 2026-12-27: a window that pumps is a no-go). Before Story 9.6 only the fit
            // SCALE knew the unfolded case, the height did not, and with a full rack an unfolded
            // display pushed the lowest row out of the window.
            const int rowsUsed = std::max ({ maxRowUsed + 1, zoneRowsIn (zone, 0), zoneRowsIn (zone, 1), zoneRowsIn (zone, 2),
                                             zoneRowsIn (zone, 0, true), zoneRowsIn (zone, 1, true), zoneRowsIn (zone, 2, true) });
            if (rowsUsed > 0)
                y = zoneTopY + rowsUsed * kHu + (rowsUsed - 1) * kGutter;
            y += kGutter;   // gap before the next zone
        }

        // Frames not placed this pass (module hidden or its zone hidden) are taken out of
        // view — but kept alive with their APVTS attachments intact (hiding is UI-only).
        if (apply)
        {
            for (auto* f : frames)
                f->setVisible (std::find (shownFrames.begin(), shownFrames.end(), f) != shownFrames.end());

            lastViewPicks = currentViewPicks();   // A+B: what this layout shows (updateLiveFeed watches it)

            // A | B in the header (A+B view): on both frames of a module both layers use.
            for (const auto& e : layoutModel)
            {
                const bool both = viewBoth && hasLayerB (e.id) && shownIn (e, false) && shownIn (e, true);
                for (const auto* p : allLayersById (e.id))
                    if (p->frame != nullptr) p->frame->setLayerSwitch (both);
            }

            // The zone-header controls were created before any module frame (constructor vs.
            // addModule), so they sit BEHIND the frames in z-order. Pull the visible ones to the
            // front so a frame can never intercept a header button's click. (false = no focus.)
            for (auto& zh : zoneHeaders)
            {
                if (zh.enableBtn != nullptr && zh.enableBtn->isVisible()) zh.enableBtn->toFront (false);
                if (zh.resetBtn  != nullptr && zh.resetBtn->isVisible())  zh.resetBtn->toFront (false);
                if (zh.infoBtn   != nullptr && zh.infoBtn->isVisible())   zh.infoBtn->toFront (false);
                if (zh.foldBtn   != nullptr && zh.foldBtn->isVisible())   zh.foldBtn->toFront (false);
            }

            // 22.5: what is on screen may have changed — the editor passes the list on to the
            // processor, which keeps or drops the controller selection.
            if (onShownFramesChanged) onShownFramesChanged();
        }

        return y + kPad;
    }

    std::vector<Rack::ShownFrame> Rack::shownFramesInReadingOrder() const
    {
        std::vector<ShownFrame> out;
        for (const auto& p : placed)
            if (p.frame != nullptr && p.frame->isVisible()) out.push_back ({ p.id, false, p.frame });
        for (const auto& p : placedB)
            if (p.frame != nullptr && p.frame->isVisible()) out.push_back ({ p.id, true, p.frame });
        // Reading order by the frames' top-left corners: every frame of a grid row starts at the
        // same y, so (y, x) is row by row, left to right.
        std::stable_sort (out.begin(), out.end(), [] (const ShownFrame& a, const ShownFrame& b)
        {
            const auto pa = a.frame->getPosition(), pb = b.frame->getPosition();
            return pa.y != pb.y ? pa.y < pb.y : pa.x < pb.x;
        });
        return out;
    }

    std::vector<Rack::ShownFrame> Rack::viewHiddenFrames() const
    {
        std::vector<ShownFrame> out;
        for (const auto& e : layoutModel)
            for (const bool b : { false, true })
                if ((! b || hasLayerB (e.id)) && shownIn (e, b) && ! isZoneFolded (e.zone))   // 7.8: a folded zone is out of reach, not 'the other view's'
                    if (const auto* p = placedIn (e.id, b); p != nullptr && p->frame != nullptr && ! p->frame->isVisible())
                        out.push_back ({ e.id, b, p->frame });
        return out;
    }

    void Rack::setControllerMarks (const ControllerMark& a, const ControllerMark& b)
    {
        // The knob numbers follow the frame's own layer's mark, else the other one on it.
        auto apply = [&] (const juce::String& id, bool frameB, ModuleFrame* frame)
        {
            if (frame == nullptr) return;
            const bool onA = a.shown && a.frameB == frameB && a.entryId == id;
            const bool onB = b.shown && b.frameB == frameB && b.entryId == id;
            const int bank = (frameB ? (onB ? b.bank : a.bank) : (onA ? a.bank : b.bank));
            frame->setControllerMark ((onA ? 1 : 0) | (onB ? 2 : 0), a.bankText, b.bankText, bank);
        };
        for (const auto& p : placed)  apply (p.id, false, p.frame);
        for (const auto& p : placedB) apply (p.id, true, p.frame);
    }

    int Rack::zoneRowsIn (Zone zone, int view, bool unfolded) const
    {
        // The same first-fit packing as layout(), for one view's visible modules of one zone,
        // counting rows only (no bounds, no alignment shift — that is horizontal). In A+B a module
        // packs with the frame that view shows: A's where A shows it, else B's.
        auto shownInView = [&] (const RackLayoutEntry& e)
        { return view == 2 ? (shownIn (e, false) || shownIn (e, true)) : shownIn (e, view == 1); };
        auto frameLayerB = [&] (const RackLayoutEntry& e)
        { return view == 2 ? viewFrameIsB (e) : view == 1; };
        std::vector<const RackLayoutEntry*> es;
        for (const auto& e : layoutModel)
            if (e.zone == zone && shownInView (e))
                es.push_back (&e);
        std::stable_sort (es.begin(), es.end(),
                          [] (const RackLayoutEntry* a, const RackLayoutEntry* b) { return a->position < b->position; });
        std::stable_partition (es.begin(), es.end(), [] (const RackLayoutEntry* e) { return ! e->alignRight; });
        std::vector<std::vector<char>> occ;
        int maxRow = -1;
        for (const auto* e : es)
        {
            const auto* pl = placedIn (e->id, frameLayerB (*e));
            if (pl == nullptr || pl->frame == nullptr) continue;
            int fcols = juce::jmin (pl->cols, cols), funits = pl->units;
            if (unfolded && pl->frame->effectiveSizeClass() != pl->frame->maxSizeClass())
            {
                const auto full = sizeClassSpec (pl->frame->maxSizeClass());
                fcols = juce::jmin (full.cols, cols); funits = full.heightUnits;
            }
            auto fits = [&] (int r, int c)
            {
                for (int rr = r; rr < r + funits; ++rr)
                {
                    if (rr >= (int) occ.size()) continue;
                    for (int cc = c; cc < c + fcols; ++cc)
                        if (occ[(size_t) rr][(size_t) cc]) return false;
                }
                return true;
            };
            int fr = 0, fc = 0;
            for (bool found = false; ! found; ++fr)
                for (int c = 0; c + fcols <= cols; ++c)
                    if (fits (fr, c)) { fc = c; found = true; break; }
            --fr;
            while ((int) occ.size() <= fr + funits - 1) occ.emplace_back ((size_t) cols, (char) 0);
            for (int rr = fr; rr < fr + funits; ++rr)
                for (int cc = fc; cc < fc + fcols; ++cc)
                    occ[(size_t) rr][(size_t) cc] = 1;
            maxRow = juce::jmax (maxRow, fr + funits - 1);
        }
        return maxRow + 1;
    }

    void Rack::resized()
    {
        layout (getWidth(), /*apply*/ true);
    }

    void Rack::updateLiveFeed (const LiveModFeed& feedA, const LiveModFeed& feedB, bool focusB, double playedRatioA, double playedRatioB)
    {
        // A+B: a module switched on or off in one layer changes which frame the view shows
        // (viewFrameIsB) — re-pack when it does. Same footprint, so only the frames swap.
        if (viewBoth && currentViewPicks() != lastViewPicks)
            relayout();
        // An instrument module (master bus, PERC, displays) serves both layers, and the master-bus
        // modulation sums both matrices (AD-16 D3): its rings show feedA + feedB (review 2026-11-24).
        // `focusB` no longer decides anything here; kept in the signature for the editor's call.
        juce::ignoreUnused (focusB);
        LiveModFeed both = feedA;
        for (size_t t = 0; t < both.byTarget.size(); ++t) both.byTarget[t] += feedB.byTarget[t];
        for (int o = 0; o < 3; ++o)
            for (int k = 0; k < ModDest::kOscRingSlots; ++k) both.osc[o][k] += feedB.osc[o][k];
        // 21.6: the hidden layer's frames (and hidden modules) skip the 20 Hz fan-out.
        for (const auto& p : placed)
            if (p.frame != nullptr && p.frame->isVisible())
                p.frame->updateLiveFeed (hasLayerB (p.id) ? feedA : both, playedRatioA);
        // Each layer's frames show the note THAT layer plays (2026-12-10: with SPLIT a B key moved
        // A's FREQ knobs, and A's OSCs looked as if they were playing).
        for (const auto& p : placedB)
            if (p.frame != nullptr && p.frame->isVisible())
                p.frame->updateLiveFeed (feedB, playedRatioB);

        // Individual module enable toggles change the params behind our back; refresh the
        // zone-header group toggles from the live values on the same (editor) tick.
        syncZoneHeaderToggles();
    }

    ModuleFrame* Rack::moduleById (const juce::String& id)
    {
        for (auto* f : frames)
            if (f != nullptr && f->moduleId() == id)
                return f;
        return nullptr;
    }

    void Rack::paint (juce::Graphics& g)
    {
        g.fillAll (juce::Colour (0xff15181d));   // rack ground (matches mockup --ground)

        for (const auto& z : zoneBands)
        {
            const auto b = z.bounds;
            const auto col = typeColour (z.tag);

            // The title is the fold button's (7.8).
            // Separator line runs from just right of the title to just left of the right-edge
            // control cluster (enable/reset/info), so it never runs under any of them.
            const int lineX0 = juce::jmax (z.lineStartX, b.getX() + kZoneLabelW);
            const int lineX1 = z.lineEndX;
            if (lineX1 > lineX0 + 8)
            {
                const auto yMid = (float) b.getCentreY();
                g.setColour (col.withAlpha (0.35f));
                g.drawLine ((float) lineX0, yMid, (float) lineX1, yMid, 1.5f);
            }
        }
    }
}
