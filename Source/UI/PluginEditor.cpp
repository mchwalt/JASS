#include "PluginEditor.h"
#include "../DSP/WavetableBank.h"
#include "HelpTextStore.h"           // embedded EN/DE help texts (Story 6.1)
#include "../Audio/PresetIO.h"
#include "../Audio/SeqMidiIO.h"    // MIDI ⇄ STEP SEQ through the LOAD/SAVE dialogs (15.8)
#include "../Audio/Parameters.h"   // Parameters::ID for the rack
#include "../Version.h"            // JASS::versionString() (CalVer)
#include "../Modules/ModuleBuild.h" // the one path from the modules' own files to the rack (Stories 2.5, 2.6); no spec or bind header here (P-MOD-4)
#include "rack/SearchList.h"        // 7.10: an open search list owns the keys
#include "rack/ActiveRules.h"       // the layer / operand dependent activeWhen rules (selftested)
#include <map>
#include <memory>
#include <vector>
#include <utility>
#include <array>
#include <cmath>
#include <algorithm>

// SynthyLookAndFeel now lives in Source/UI/rack/SynthyLookAndFeel.{h,cpp} (AD-7) —
// the rack framework owns the single shared look.

// Story 22.11: the header-owned controller help page (Resources/<LANG>/controller.md) — one id and
// title for showControllerHelp() and the language-switch re-fit.
static constexpr const char* kControllerHelpId    = "controller";
static constexpr const char* kControllerHelpTitle = "CONTROLLER";

// --- Editor geometry (shared by refitHeight and the MODULES panel's budget line) -------------
// The design width went 1520 → 1920 with Story 7.3, hand in hand with the 24 → 30 column grid:
// together they keep the column at ~53 px, so no module changed physical size — the rack simply
// packs two rows shorter. Height was the scarce dimension then (a scale fitted the rack to the
// display's height; since Story 7.9 the scale is fixed and a high rack scrolls).
// AD-16 (Story 21.6): a parameter id for layer `pre` ("" = A, "b" = B). Only patch-module params
// exist per layer; an instrument param (STEREO's outputMode, the sequencers, …) is the same for both.
static juce::String lid (const juce::String& pre, const juce::String& id)
{
    return rack::activeRules::layerParamId (pre, id);
}

namespace EditorGeom
{
    constexpr int kDesignW    = 1920;
    constexpr int kBodyTop    = 72;   // header row + gap (matches resized())
    constexpr int kBodyBottom = 0;    // no reserved band — the keyboard is a rack module now
    constexpr int kMargin     = 12;   // getLocalBounds().reduced(12)
    constexpr double kChrome  = 90.0; // title bar + a little breathing room

    // Rack height that fits on this display at `scale` - the budget the MODULES panel reports
    // against, and where the rack begins to scroll.
    inline int affordableRackHeight (double scale, double screenH)
    {
        return (int) ((screenH - kChrome) / juce::jmax (0.01, scale)) - kBodyTop - kBodyBottom - 2 * kMargin;
    }

    // The display a given on-screen rectangle sits on — NOT the primary one. Both the editor's fit and
    // the MODULES budget line asked for getPrimaryDisplay(), which is only the same thing on a
    // single-monitor desk. On the maintainer's (JASS on a 5120x2160 at 150 %, a smaller primary
    // elsewhere) the budget line reported a screen the window had never been on: 1732 px needed
    // against 1020 px "available", while the window sat comfortably on a screen with room to spare.
    // Falls back to the primary display before the editor has a peer (bounds still empty).
    //
    // Story 7.7: answers with what the editor needs of a display - the usable area and the scale -
    // and with the test's display when one is set (SynthyEditor::setDisplayForTest): the selftest's
    // window sits far outside every screen, where JUCE answers with whatever display it lists last.
    struct Screen { juce::Rectangle<float> userBounds; double scale = 1.0; };
    inline std::optional<Screen>& screenForTest() { static std::optional<Screen> s; return s; }
    inline std::optional<Screen> displayFor (juce::Rectangle<int> screenArea)
    {
        if (screenForTest().has_value())
            return screenForTest();
        const auto& displays = juce::Desktop::getInstance().getDisplays();
        const juce::Displays::Display* d = nullptr;
        if (! screenArea.isEmpty())
            d = displays.getDisplayForRect (screenArea);
        if (d == nullptr)
            d = displays.getPrimaryDisplay();
        if (d == nullptr)
            return {};
        return Screen { d->userBounds.toFloat(), (double) d->scale };
    }

    // The MODULES panel's budget lines (7.3), from numbers - so the selftest reads them without
    // opening the call-out. Story 7.9: what the rack needs NOW against what the display gives at
    // the editor's scale (handed in - the panel is a desktop call-out and must not work out one of
    // its own); where it is more, the rack scrolls (7.7). The worst case over every module that
    // may appear is gone with the scale that was derived from it.
    struct Budget { juce::String text, detail; bool over = false; };
    inline Budget budgetText (int need, double scale, const Screen& screen, bool isDE)
    {
        const auto ua = screen.userBounds;
        const int budget = affordableRackHeight (scale, (double) ua.getHeight());
        const bool over = need > budget;
        // Both separators must be declared UTF-8. juce::String(const char*) takes plain ASCII,
        // so the raw '·' and '—' in the English literals arrived as mojibake ("Ä") while the
        // German ones, already wrapped, were fine (maintainer 2026-08-10: "Sonderzeichen!").
        juce::String t;
        t << "Rack " << need << " / " << budget << " px"
          << juce::String (juce::CharPointer_UTF8 (isDE ? " · Anzeige " : " · scale "))
          << juce::String (scale, 2);
        if (over)
            t << juce::String (juce::CharPointer_UTF8 (isDE ? " — rollt" : " — scrolls"));

        // Second line: which screen this was measured on.
        juce::String d;
        d << juce::roundToInt (ua.getWidth()) << juce::String (juce::CharPointer_UTF8 (" × "))
          << juce::roundToInt (ua.getHeight())
          << " @ " << juce::String (screen.scale * 100.0, 0) << " %";
        return { t, d, over };
    }
}

void SynthyEditor::setDisplayForTest (juce::Rectangle<int> userArea, double scale)
{
    if (userArea.isEmpty()) EditorGeom::screenForTest().reset();
    else                    EditorGeom::screenForTest() = EditorGeom::Screen { userArea.toFloat(), scale };
}

double SynthyEditor::readUiScale (const juce::String& text)
{
    const auto t = text.trim().replaceCharacter (',', '.');
    if (t.isEmpty() || ! t.containsOnly ("0123456789.")) return 0.0;
    const double v = t.getDoubleValue();
    return v > 0.0 ? juce::jlimit (0.5, 1.0, v) : 0.0;
}

// The same physical size on every display, up to the design size: 0.8 at 150 % (the maintainer's
// pick on the maintainer's screen), 1.0 at 100 % - a plain 0.8 there would be smaller than the
// 0.975 physical once named as the limit of readability (2026-08-09).
double SynthyEditor::startUiScale (double displayScale)
{
    return juce::jlimit (0.5, 1.0, 1.2 / juce::jmax (0.1, displayScale));
}

juce::String SynthyEditor::budgetTextForTest (int need, double editorScale, juce::Rectangle<int> userArea, double displayScale, bool isDE)
{
    const auto b = EditorGeom::budgetText (need, editorScale, { userArea.toFloat(), displayScale }, isDE);
    return b.text + "\n" + b.detail;
}

// --- Rack customization panel (Story 4.2) -----------------------------------
// A reorderable list of every module, grouped by zone. A left checkbox toggles
// visibility; dragging a module row reorders it (list order = on-screen order) and
// dragging it across a zone header moves it to that zone. All mutations go through the
// Rack API (setModuleVisible / setZoneVisible / applyLayoutOrder) — the single layout()
// path re-packs and the editor re-fits height (AD-10/AD-12). Shown in a CallOutBox.
namespace
{
    class RackCustomizePanel : public juce::Component,
                               private juce::Timer
    {
    public:
        explicit RackCustomizePanel (rack::Rack& r, const juce::String& lang, double scale)
            : rack (r), isDE (lang == "DE"), editorScale (scale)
        {
            rebuildRows();
            addAndMakeVisible (resetBtn);
            resetBtn.setColour (juce::TextButton::buttonColourId, juce::Colour (0xff334155));
            resetBtn.onClick = [this] { rack.resetLayout(); rebuildRows(); repaint(); };
            // The current rack becomes the default (RackLayout.json) — what "Reset layout" and
            // the zone ↺ return to from now on (maintainer 2026-10-03).
            addAndMakeVisible (saveDefaultBtn);
            saveDefaultBtn.setColour (juce::TextButton::buttonColourId, juce::Colour (0xff334155));
            saveDefaultBtn.setTooltip (isDE ? "Aktuelles Rack als Standard speichern (RackLayout.json)"
                                            : "Save the current rack as the default (RackLayout.json)");
            saveDefaultBtn.onClick = [this] { rack.adoptCurrentAsDefault(); rebuildRows(); repaint(); };
            setSize (kW, kFilterH + listHeight() + kBudgetH + kBtnH);
            setWantsKeyboardFocus (true);   // 7.10: letters typed narrow the rows

            // Discoverability toast (localized): drag-to-reorder isn't obvious, so after the
            // mouse rests a moment over the list we fade in a one-line hint, then fade it out.
            toastText = (lang == "DE")
                ? juce::String (juce::CharPointer_UTF8 ("Tipp: Reihenfolge per Drag & Drop ändern - einfach eine Modulzeile ziehen."))
                : juce::String ("Tip: reorder modules by drag & drop - just drag a row.");
            lastMoveMs = juce::Time::getMillisecondCounter();
            startTimerHz (30);
        }

        ~RackCustomizePanel() override { stopTimer(); }

        void resized() override
        {
            auto row = juce::Rectangle<int> (0, kFilterH + listHeight() + kBudgetH, getWidth(), kBtnH).reduced (6, 5);
            resetBtn.setBounds (row.removeFromLeft (row.getWidth() / 2).withTrimmedRight (3));
            saveDefaultBtn.setBounds (row.withTrimmedLeft (3));
        }

        int listHeight() const { return juce::jmax (kRowH, (int) rows.size() * kRowH); }

        // ---- Story 7.10: the rows are searched by typing ------------------------------------
        // The filter is a VIEW over `rows` (which stay the layout order): a module row is shown
        // when its title contains the text, a zone header when one of its modules is. While the
        // line has text nothing can be dragged - the order of a narrowed list is not the layout's.
        // A zone's checkbox still switches the whole zone, also its rows that are not shown.
        void parentHierarchyChanged() override { if (isShowing()) grabKeyboardFocus(); }
        void visibilityChanged() override      { if (isShowing()) grabKeyboardFocus(); }
        bool keyPressed (const juce::KeyPress& key) override
        {
            if (key.getKeyCode() == juce::KeyPress::escapeKey)
            {
                if (filter.isEmpty()) return false;   // the call-out closes on Esc itself
                filter.clear();
            }
            else if (! rack::searchTextKey (filter, key))
                return false;
            typed = true;
            rebuildView();
            repaint();
            return true;
        }
        const juce::String& filterForTest() const noexcept { return filter; }
        juce::StringArray shownTitlesForTest() const
        {
            juce::StringArray t;
            for (const int i : view) t.add (rows[(size_t) i].header ? "[" + rack::Rack::zoneName (rows[(size_t) i].zone) + "]" : rows[(size_t) i].title);
            return t;
        }
        // The row a title stands in, as a point in the panel: x on its checkbox or on its drag grip.
        juce::Point<int> pointForTest (const juce::String& title, bool grip) const
        {
            for (int vi = 0; vi < (int) view.size(); ++vi)
                if (! rows[(size_t) view[(size_t) vi]].header && rows[(size_t) view[(size_t) vi]].title == title)
                    return { grip ? 120 : 10, kFilterH + vi * kRowH + kRowH / 2 };
            return { -1, -1 };
        }
        juce::StringArray orderForTest() const
        {
            juce::StringArray t;
            for (const auto& r : rows) if (! r.header) t.add (r.id);
            return t;
        }

        // Story 7.3 / 7.9: what the current selection costs against what the display gives at the
        // editor's scale - beyond that the rack scrolls.
        // Returns { text, detail, overBudget } — the detail line names the DISPLAY the numbers were
        // measured on. Without it the line is a riddle when it disagrees with what one sees, and it
        // did disagree: it used to measure the primary display rather than this one.
        using Budget = EditorGeom::Budget;
        Budget budgetLine() const
        {
            using namespace EditorGeom;
            const auto screen = displayFor (getScreenBounds());
            if (! screen.has_value())
                return {};
            const int rackW = kDesignW - 2 * kMargin;
            return budgetText (rack.preferredHeight (rackW), editorScale, *screen, isDE);
        }

        void paint (juce::Graphics& g) override
        {
            g.fillAll (juce::Colour (0xff1b1f26));
            {
                // The filter line. No caret before a key has arrived (in a DAW the host may keep the keys).
                auto line = juce::Rectangle<int> (0, 0, getWidth(), kFilterH);
                g.setColour (juce::Colour (0xff11141a));
                g.fillRect (line);
                g.setFont (juce::FontOptions (13.0f));
                g.setColour (juce::Colours::white.withAlpha (filter.isEmpty() ? 0.45f : 0.9f));
                g.drawText (filter.isNotEmpty() ? filter + "_"
                                                : typed ? juce::String()
                                                        : juce::String (isDE ? "tippen zum Filtern" : "type to filter"),
                            line.reduced (8, 0), juce::Justification::centredLeft);
                if (view.empty())
                {
                    g.setColour (juce::Colours::white.withAlpha (0.45f));
                    g.drawText (isDE ? "kein Treffer" : "no match", juce::Rectangle<int> (0, kFilterH, getWidth(), kRowH).reduced (8, 0),
                                juce::Justification::centredLeft);
                }
            }
            for (int vi = 0; vi < (int) view.size(); ++vi)
            {
                const int i = view[(size_t) vi];
                auto rb  = juce::Rectangle<int> (0, kFilterH + vi * kRowH, getWidth(), kRowH);
                const auto& row = rows[(size_t) i];
                if (i == dragIndex)
                {
                    g.setColour (juce::Colour (0xff2b3340));
                    g.fillRect (rb);
                }
                auto box = rb.removeFromLeft (22);
                if (row.header)
                {
                    int vis = 0, total = 0; zoneCounts (row.zone, vis, total);
                    const int state = (vis == 0 ? 0 : (vis == total ? 1 : 2));   // empty / all / mixed
                    drawBox (g, box, state, juce::Colour (0xff8fb0c8));
                    g.setColour (juce::Colour (0xff8fb0c8));
                    g.setFont (juce::FontOptions (13.0f, juce::Font::bold));
                    g.drawText (rack::Rack::zoneName (row.zone), rb.reduced (4, 0),
                                juce::Justification::centredLeft);
                }
                else
                {
                    drawBox (g, box, row.visible ? 1 : 0, juce::Colours::white);
                    // Right cluster (carved right→left): drag hint, then the R and L align tags.
                    auto drag = rb.removeFromRight (18);
                    auto rBox = rb.removeFromRight (18);
                    auto lBox = rb.removeFromRight (18);
                    g.setColour (juce::Colours::white.withAlpha (row.visible ? 0.9f : 0.4f));
                    g.setFont (juce::FontOptions (13.0f));
                    g.drawText (row.title, rb.reduced (12, 0), juce::Justification::centredLeft);
                    drawAlignTag (g, lBox, "L", ! row.alignRight);   // left-aligned (default)
                    drawAlignTag (g, rBox, "R",   row.alignRight);   // right-aligned
                    g.setColour (juce::Colours::white.withAlpha (0.22f));
                    g.drawText ("::", drag, juce::Justification::centred);   // drag hint
                }
                g.setColour (juce::Colours::black.withAlpha (0.30f));
                g.drawHorizontalLine (kFilterH + vi * kRowH, 0.0f, (float) getWidth());
            }

            // Height budget band, between the list and the RESET button.
            {
                auto band = juce::Rectangle<int> (0, kFilterH + listHeight(), getWidth(), kBudgetH);
                g.setColour (juce::Colour (0xff11141a));
                g.fillRect (band);
                const auto b = budgetLine();
                auto top = band.removeFromTop (kBudgetH / 2);
                g.setColour (b.over ? juce::Colour (0xffe0b050) : juce::Colours::white.withAlpha (0.55f));
                g.setFont (juce::FontOptions (12.0f));
                g.drawText (b.text, top.reduced (8, 0), juce::Justification::centredLeft);
                g.setColour (juce::Colours::white.withAlpha (b.over ? 0.55f : 0.35f));
                g.setFont (juce::FontOptions (11.0f));
                g.drawText (b.detail, band.reduced (8, 0), juce::Justification::centredLeft);
            }

            paintToast (g);   // drag-to-reorder hint (fades in after a rest, then out)
        }

        void mouseEnter (const juce::MouseEvent& e) override { mouseInside = true; noteActivity (e); }
        void mouseExit  (const juce::MouseEvent&)     override { mouseInside = false; }
        void mouseMove  (const juce::MouseEvent& e) override { noteActivity (e); }

        void mouseDown (const juce::MouseEvent& e) override
        {
            noteActivity (e);
            dragIndex = -1;
            const int vi = e.y >= kFilterH ? (e.y - kFilterH) / kRowH : -1;
            if (! juce::isPositiveAndBelow (vi, (int) view.size())) return;
            const int i = view[(size_t) vi];
            auto& row = rows[(size_t) i];
            if (e.x < 22)   // checkbox column → toggle visibility
            {
                if (row.header)
                {
                    // Bidirectional bulk: all-on → all-off; otherwise (none/mixed) → all-on.
                    int vis = 0, total = 0; zoneCounts (row.zone, vis, total);
                    const bool target = ! (total > 0 && vis == total);
                    rack.setZoneVisible (row.zone, target);
                    for (auto& r : rows) if (! r.header && r.zone == row.zone) r.visible = target;
                }
                else
                {
                    const bool target = ! row.visible;
                    rack.setModuleVisible (row.id, target);
                    // read every tick back: a module may bring others along (GRAIN shows SAMPLER)
                    for (auto z : rack.zones())
                        for (const auto& m : rack.modulesInZone (z))
                            for (auto& r : rows) if (! r.header && r.id == m.id) r.visible = m.visible;
                }
                repaint();
                return;
            }
            if (! row.header)   // L / R alignment tags on the right of a module row
            {
                const int w = getWidth();
                if (e.x >= w - 36 && e.x < w - 18)        // R tag
                { row.alignRight = true;  rack.setModuleAlignRight (row.id, true);  repaint(); return; }
                if (e.x >= w - 54 && e.x < w - 36)        // L tag
                { row.alignRight = false; rack.setModuleAlignRight (row.id, false); repaint(); return; }
            }
            if (! row.header && filter.isEmpty()) dragIndex = i;   // only module rows are draggable - and only in the whole list (7.10)
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            // The user is already doing exactly what the hint teaches — dismiss it.
            if (toastActive) { toastActive = false; toastAlpha = 0.0f; repaint(); }
            noteActivity (e);
            if (dragIndex < 0) return;
            const int target = juce::jlimit (1, (int) rows.size() - 1, (e.y - kFilterH) / kRowH);
            if (target != dragIndex)
            {
                auto row = rows[(size_t) dragIndex];
                rows.erase (rows.begin() + dragIndex);
                rows.insert (rows.begin() + target, row);
                dragIndex = target;
                repaint();
            }
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            if (dragIndex < 0) return;
            dragIndex = -1;
            commitOrder();
        }

    private:
        struct Row { bool header; rack::Rack::Zone zone; juce::String id, title; bool visible; bool alignRight; };

        // --- drag-to-reorder hint toast -------------------------------------------------
        // Any mouse activity resets the rest timer and re-arms the toast (so it can show again
        // after the next pause). lastMovePos is remembered so the banner appears near the cursor.
        void noteActivity (const juce::MouseEvent& e)
        {
            lastMoveMs   = juce::Time::getMillisecondCounter();
            lastMoveY    = e.y;
            hoverConsumed = false;
        }

        void timerCallback() override
        {
            const auto now = juce::Time::getMillisecondCounter();

            // Show once per rest: after kRestMs of stillness while the mouse is over the list.
            if (mouseInside && ! toastActive && ! hoverConsumed && (now - lastMoveMs) >= kRestMs)
            {
                toastActive   = true;
                toastStartMs  = now;
                hoverConsumed = true;   // don't re-show until the mouse moves again
            }

            if (! toastActive) return;

            // Fade in → hold → fade out, then retire.
            const auto el = now - toastStartMs;
            float a;
            if      (el < kFadeMs)                 a = (float) el / (float) kFadeMs;
            else if (el < kFadeMs + kHoldMs)       a = 1.0f;
            else if (el < 2 * kFadeMs + kHoldMs)   a = 1.0f - (float) (el - kFadeMs - kHoldMs) / (float) kFadeMs;
            else                                   { toastActive = false; a = 0.0f; }

            if (std::abs (a - toastAlpha) > 0.02f || ! toastActive)
            {
                toastAlpha = a;
                repaint();
            }
        }

        void paintToast (juce::Graphics& g)
        {
            if (toastAlpha <= 0.01f)
                return;

            const int margin = 8, bannerH = 46;
            const int maxY = juce::jmax (4, listHeight() - bannerH - 4);
            const int y    = juce::jlimit (4, maxY, lastMoveY + 14);
            auto area = juce::Rectangle<int> (margin, y, getWidth() - 2 * margin, bannerH).toFloat();

            g.setColour (juce::Colour (0xff0f1420).withAlpha (0.94f * toastAlpha));
            g.fillRoundedRectangle (area, 7.0f);
            g.setColour (juce::Colour (0xff40c0ff).withAlpha (0.85f * toastAlpha));
            g.drawRoundedRectangle (area, 7.0f, 1.4f);

            g.setColour (juce::Colours::white.withAlpha (0.92f * toastAlpha));
            g.setFont (juce::FontOptions (12.5f));
            g.drawFittedText (toastText, area.toNearestInt().reduced (10, 6),
                              juce::Justification::centredLeft, 2);
        }

        // A small L / R alignment tag: filled/blue when active, faint outline when not.
        static void drawAlignTag (juce::Graphics& g, juce::Rectangle<int> area, const juce::String& t, bool active)
        {
            auto b = area.withSizeKeepingCentre (16, 16).toFloat();
            if (active) { g.setColour (juce::Colour (0xff4aa3ff)); g.fillRoundedRectangle (b, 3.0f); }
            else        { g.setColour (juce::Colours::white.withAlpha (0.20f)); g.drawRoundedRectangle (b, 3.0f, 1.0f); }
            g.setColour (active ? juce::Colours::white : juce::Colours::white.withAlpha (0.55f));
            g.setFont (juce::FontOptions (11.0f, juce::Font::bold));
            g.drawText (t, area, juce::Justification::centred);
        }

        // state: 0 = empty, 1 = full, 2 = partial (mixed — a thin dash)
        static void drawBox (juce::Graphics& g, juce::Rectangle<int> area, int state, juce::Colour c)
        {
            auto b = area.withSizeKeepingCentre (12, 12);
            g.setColour (c.withAlpha (0.6f));
            g.drawRect (b, 1);
            if (state == 1)      { g.setColour (c); g.fillRect (b.reduced (3)); }
            else if (state == 2) { g.setColour (c); g.fillRect (b.reduced (3, 5)); }
        }

        void zoneCounts (rack::Rack::Zone z, int& vis, int& total) const
        {
            vis = 0; total = 0;
            for (const auto& r : rows) if (! r.header && r.zone == z) { ++total; if (r.visible) ++vis; }
        }

        void rebuildRows()
        {
            rows.clear();
            for (auto z : rack.zones())
            {
                rows.push_back ({ true, z, {}, {}, true, false });
                for (const auto& m : rack.modulesInZone (z))
                    rows.push_back ({ false, z, m.id, m.title, m.visible, m.alignRight });
            }
            rebuildView();
        }

        void rebuildView()
        {
            view.clear();
            juce::StringArray titles;
            for (const auto& r : rows) titles.add (r.header ? juce::String() : r.title);
            const auto hits = rack::searchMatches (titles, filter);
            for (int i = 0; i < (int) rows.size(); ++i)
            {
                bool show = filter.isEmpty();
                if (! show && ! rows[(size_t) i].header) show = hits.contains (i);
                if (! show && rows[(size_t) i].header)
                    for (int k = i + 1; k < (int) rows.size() && ! rows[(size_t) k].header && ! show; ++k)
                        show = hits.contains (k);
                if (show) view.push_back (i);
            }
        }

        void commitOrder()
        {
            // The zone of each module row = the most recent header above it; the row order
            // drives Rack::applyLayoutOrder. Also fix each row's cached zone for future drags.
            std::vector<std::pair<juce::String, rack::Rack::Zone>> ordered;
            rack::Rack::Zone cur {};
            for (auto& r : rows)
            {
                if (r.header) cur = r.zone;
                else { r.zone = cur; ordered.push_back ({ r.id, cur }); }
            }
            rack.applyLayoutOrder (ordered);
        }

        rack::Rack& rack;
        const bool  isDE = false;   // budget-line language (the panel is built per language)
        const double editorScale = 1.0;   // 7.9: the editor's scale, handed in
        std::vector<Row> rows;
        std::vector<int> view;      // 7.10: the rows shown, as indices into rows
        juce::String filter;
        bool typed = false;
        juce::TextButton resetBtn { "Reset layout" };
        juce::TextButton saveDefaultBtn { "Save as default" };
        int dragIndex = -1;

        // toast state
        juce::String  toastText;
        juce::uint32  lastMoveMs   = 0;
        juce::uint32  toastStartMs = 0;
        int           lastMoveY    = 0;
        float         toastAlpha   = 0.0f;
        bool          toastActive  = false;
        bool          hoverConsumed = false;
        bool          mouseInside  = false;

        static constexpr int kW = 300, kRowH = 26, kBtnH = 30;   // +40 vs. before for the L/R align tags
        static constexpr int kFilterH = 24;   // 7.10: the filter line on top
        static constexpr int kBudgetH = 34;   // Story 7.3: the rack-height budget line — two rows
                                              // since the display it measured is named underneath
        static constexpr juce::uint32 kRestMs = 3000;   // rest time before the hint appears
        static constexpr juce::uint32 kFadeMs =  300;   // fade in / out duration
        static constexpr juce::uint32 kHoldMs = 4300;   // fully-visible hold (=> ~4.9 s total)
    };
}

juce::String SynthyEditor::modulesTypedThroughWindowForTest (const juce::String& text)
{
    showModulesMenu();
    juce::String line ("(no panel)");
    if (auto* box = modulesCallout.getComponent())
    {
        if (auto* peer = box->getPeer())
            for (int i = 0; i < text.length(); ++i)
                peer->handleKeyPress (juce::KeyPress ((int) juce::CharacterFunctions::toUpperCase (text[i]), {}, text[i]));
        for (auto* c : box->getChildren())
            if (auto* panel = dynamic_cast<RackCustomizePanel*> (c))
                line = panel->filterForTest();
        box->dismiss();
    }
    return line;
}

SynthyEditor::ModulesFilterProbe SynthyEditor::modulesFilterForTest (const juce::String& text, const juce::String& title)
{
    ModulesFilterProbe out;
    if (rackBody == nullptr)
        return out;
    RackCustomizePanel panel (*rackBody, "EN", 1.0);
    auto mouse = [&panel] (juce::Point<int> at)
    {
        return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), at.toFloat(), juce::ModifierKeys::leftButtonModifier,
                                 juce::MouseInputSource::defaultPressure, juce::MouseInputSource::defaultOrientation,
                                 juce::MouseInputSource::defaultRotation, juce::MouseInputSource::defaultTiltX, juce::MouseInputSource::defaultTiltY,
                                 &panel, &panel, juce::Time::getCurrentTime(), at.toFloat(), juce::Time::getCurrentTime(), 1, false);
    };
    auto drag = [&] (juce::Point<int> from, int byRows)
    {
        panel.mouseDown (mouse (from));
        panel.mouseDrag (mouse (from.translated (0, byRows * 26)));
        panel.mouseUp (mouse (from.translated (0, byRows * 26)));
    };
    auto visibleNow = [this, &title]
    {
        for (auto z : rackBody->zones())
            for (const auto& m : rackBody->modulesInZone (z))
                if (m.title == title) return m.visible;
        return false;
    };
    out.allRows = panel.shownTitlesForTest().size();
    for (int i = 0; i < text.length(); ++i)
        panel.keyPressed (juce::KeyPress ((int) juce::CharacterFunctions::toUpperCase (text[i]), {}, text[i]));
    out.narrowed = panel.shownTitlesForTest();
    const auto orderBefore = panel.orderForTest();
    if (const auto at = panel.pointForTest (title, false); at.x >= 0)
    {
        const bool was = visibleNow();
        panel.mouseDown (mouse (at));
        panel.mouseUp (mouse (at));
        out.toggled = visibleNow() != was;
        panel.mouseDown (mouse (at));    // and back
        panel.mouseUp (mouse (at));
        drag (panel.pointForTest (title, true), 3);
    }
    out.orderKeptWhileFiltered = panel.orderForTest() == orderBefore;
    panel.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey));
    out.afterEsc = panel.shownTitlesForTest().size();
    if (const auto at = panel.pointForTest (title, true); at.x >= 0)
    {
        drag (at, 1);
        out.dragMovesWhenEmpty = panel.orderForTest() != orderBefore;
        drag (panel.pointForTest (title, true), -1);   // back where it was
        out.dragMovesWhenEmpty = out.dragMovesWhenEmpty && panel.orderForTest() == orderBefore;
    }
    return out;
}

// --- EnvelopeDisplay ---

void EnvelopeDisplay::paint(juce::Graphics& g)
{
    auto b = getLocalBounds().toFloat().reduced(2.0f);
    const float left = b.getX(), right = b.getRight();
    const float top = b.getY(), bottom = b.getBottom();
    const float w = b.getWidth(), h = b.getHeight();

    const float a = pA ? pA->load() : 0.0f;
    const float d = pD ? pD->load() : 0.0f;
    const float s = juce::jlimit(0.0f, 1.0f, pS ? pS->load() : 0.0f);
    const float r = pR ? pR->load() : 0.0f;

    // A fixed-width sustain hold; the rest of the width is split between A/D/R
    // proportional to their durations (so the SHAPE always fills the strip).
    const float sustainW = w * 0.22f;
    const float adrW = w - sustainW;
    const float sum = a + d + r;
    const float aw = (sum < 1.0e-4f) ? adrW / 3.0f : adrW * (a / sum);
    const float dw = (sum < 1.0e-4f) ? adrW / 3.0f : adrW * (d / sum);
    const float rw = (sum < 1.0e-4f) ? adrW / 3.0f : adrW * (r / sum);

    const float susY = bottom - s * h;
    const float xPeak = left + aw;
    const float xSusStart = xPeak + dw;
    const float xSusEnd = xSusStart + sustainW;
    const float xEnd = xSusEnd + rw;

    juce::Path curve;
    curve.startNewSubPath(left, bottom);   // note-on at zero
    curve.lineTo(xPeak, top);              // attack → peak
    curve.lineTo(xSusStart, susY);         // decay → sustain level
    curve.lineTo(xSusEnd, susY);           // sustain hold
    curve.lineTo(xEnd, bottom);            // release → zero

    // Soft fill under the curve, then the stroked line on top.
    juce::Path fill = curve;
    fill.lineTo(left, bottom);
    fill.closeSubPath();
    g.setColour(col.withAlpha(0.14f));
    g.fillPath(fill);

    g.setColour(col.withAlpha(0.9f));
    g.strokePath(curve, juce::PathStrokeType(1.6f));

    // Baseline.
    g.setColour(col.withAlpha(0.25f));
    g.drawLine(left, bottom, right, bottom, 1.0f);
}

// --- OscWaveDisplay (Story 21.12) ---

OscViewParams OscWaveDisplay::currentParams() const
{
    auto rd = [] (const std::atomic<float>* p, float def) { return p != nullptr ? p->load() : def; };
    OscViewParams v;
    v.wave        = static_cast<WaveformType>(juce::jlimit(0, (int) WaveformType::SuperSaw, (int) rd(pWave, 0.0f)));
    v.round       = OscMod::round(rd(pRound, 0.0f), mRound.global, mRound.own);
    v.feedback    = OscMod::feedback(rd(pFb, 0.0f), mFb.global, mFb.own);
    v.detuneCents = OscMod::detuneCents(rd(pDetune, 0.0f) * 100.0, mDetune.global, mDetune.own);   // as Parameters.h: x100
    v.voices      = OscMod::voices((double) (int) rd(pVoices, 1.0f), mVoices.global, mVoices.own);   // the voice starts from the int count
    v.ssMix       = rd(pMix, 0.75f);
    return v;
}

void OscWaveDisplay::paint(juce::Graphics& g)
{
    const auto cur = currentParams();
    if (wave.empty() || cur != drawn)
    {
        wave = renderWavePeriod(cur, 128);   // 2 x 128 points: finer than the view is wide
        drawn = cur;
    }

    auto b = getLocalBounds().toFloat().reduced(4.0f, 5.0f);
    const float midY = b.getCentreY(), halfH = b.getHeight() * 0.5f;

    // Centre line, and a faint mark where the second period starts.
    g.setColour(col.withAlpha(0.25f));
    g.drawHorizontalLine(juce::roundToInt(midY), b.getX(), b.getRight());
    g.setColour(col.withAlpha(0.12f));
    g.drawVerticalLine(juce::roundToInt(b.getCentreX()), b.getY(), b.getBottom());

    if (wave.size() < 2) return;
    juce::Path curve;
    const float dx = b.getWidth() / (float) (wave.size() - 1);
    for (size_t k = 0; k < wave.size(); ++k)
    {
        const float x = b.getX() + dx * (float) k, y = midY - wave[k] * halfH;
        if (k == 0) curve.startNewSubPath(x, y); else curve.lineTo(x, y);
    }
    juce::Path fill = curve;
    fill.lineTo(b.getRight(), midY);
    fill.lineTo(b.getX(), midY);
    fill.closeSubPath();
    g.setColour(col.withAlpha(0.12f));
    g.fillPath(fill);
    g.setColour(col.withAlpha(0.9f));
    g.strokePath(curve, juce::PathStrokeType(1.5f, juce::PathStrokeType::curved));
}

// --- SynthyEditor ---

namespace
{
    // Left-aligns the JUCE-standalone title-bar text (right of the "Options" button, which the
    // wrapper puts at x=8, width 60) so the whole strip reads as JUCE's standalone chrome — not
    // part of the JASS editor below it. Only the title text is customised; the min/close buttons
    // keep the default look. Applied to the top-level DocumentWindow in the standalone only.
    struct StandaloneTitleLnF : juce::LookAndFeel_V4
    {
        void drawDocumentWindowTitleBar (juce::DocumentWindow& window, juce::Graphics& g,
                                         int w, int h, int titleSpaceX, int titleSpaceW,
                                         const juce::Image*, bool) override
        {
            if (w * h == 0) return;
            g.fillAll (getCurrentColourScheme().getUIColour (ColourScheme::widgetBackground));
            g.setColour (juce::Colours::white.withAlpha (window.isActiveWindow() ? 0.75f : 0.4f));
            g.setFont (juce::FontOptions ((float) h * 0.6f, juce::Font::bold));
            const int textX = juce::jmax (titleSpaceX, 136);                // clear of Options and KEYS (22.20)
            const int textW = juce::jmax (0, (titleSpaceX + titleSpaceW) - textX);
            g.drawText (window.getName(), textX, 0, textW, h, juce::Justification::centredLeft, true);
        }
    };
}

SynthyEditor::SynthyEditor(SynthyProcessor& p)
    : AudioProcessorEditor(&p), processor(p)
{
    setLookAndFeel(&lnf);

    // Preset Save / Load (JASS .jass JSON)
    addAndMakeVisible(saveBtn);
    addAndMakeVisible(loadBtn);
    addChildComponent(loadNotice);   // 21.13: shown after a load into B that left the beat / tempo behind
    // Presets keep their own clean dialogs (*.jass only). MIDI ⇄ STEP SEQ (15.8) enters through
    // the sequencer's OWN header buttons instead: JUCE's native chooser shows one combined
    // filter entry, so a shared dialog could not say up front whether the user means the whole
    // patch or just the figure (maintainer 2026-08-30 — the design's announced fallback).
    saveBtn.onClick = [this]
    {
        auto flags = juce::FileBrowserComponent::saveMode
                   | juce::FileBrowserComponent::canSelectFiles
                   | juce::FileBrowserComponent::warnAboutOverwriting;
        juce::Component::SafePointer<SynthyEditor> self (this);
        presetChooser.ask ({ "preset.save", "Save preset", PresetIO::presetsFolder(), "*.jass", flags }, [self](juce::File picked)
        {
            if (self == nullptr) return;   // editor closed while the dialog was open
            auto f = picked;
            if (f == juce::File{}) return;
            if (! f.hasFileExtension("jass")) f = f.withFileExtension("jass");
            self->savePresetFile(f);
        });
    };
    loadBtn.onClick = [this]
    {
        auto flags = juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles;
        juce::Component::SafePointer<SynthyEditor> self (this);
        presetChooser.ask ({ "preset.load", "Load preset", PresetIO::presetsFolder(), "*.jass", flags }, [self](juce::File picked)
        {
            if (self == nullptr) return;
            auto f = picked;
            if (f == juce::File{}) return;
            self->loadPresetFile(f);
        });
    };

    // DELETE removes a preset FILE — the counterpart the SAVE/LOAD pair was missing (maintainer
    // 2026-08-18: "keine Möglichkeit, Presets über die GUI zu löschen"). Same chooser as LOAD,
    // restricted to the Presets folder; the file goes to the RECYCLE BIN (moveToTrash), never
    // hard-deleted, after an explicit confirmation. Any F-key assignment of the deleted preset
    // is cleared along with it — a dead slot that errors on every press helps nobody.
    addAndMakeVisible(deleteBtn);
    deleteBtn.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff334155));
    deleteBtn.onClick = [this]
    {
        auto flags = juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles;
        juce::Component::SafePointer<SynthyEditor> self (this);
        presetChooser.ask ({ "preset.delete", currentLang == "DE" ? juce::String::fromUTF8 ("Preset l\xc3\xb6schen") : "Delete preset", PresetIO::presetsFolder(), "*.jass", flags }, [self](juce::File picked)
        {
            if (self == nullptr) return;
            auto f = picked;
            if (f == juce::File{}) return;
            if (f.getParentDirectory() != PresetIO::presetsFolder())
            {
                Dialogs::message ("preset.delete.outside-folder", juce::MessageBoxIconType::InfoIcon,
                    self->currentLang == "DE" ? "Ordner" : "Folder",
                    (self->currentLang == "DE"
                        ? juce::String::fromUTF8 ("Bitte ein Preset aus dem Presets-Ordner w\xc3\xa4hlen.")
                        : juce::String("Please choose a preset from the Presets folder.")));
                return;
            }
            const auto name = f.getFileNameWithoutExtension();
            Dialogs::confirm ("preset.delete.confirm",
                juce::MessageBoxIconType::WarningIcon,
                self->currentLang == "DE" ? juce::String::fromUTF8 ("Preset l\xc3\xb6schen") : "Delete preset",
                (self->currentLang == "DE"
                    ? juce::String::fromUTF8 ("\xe2\x80\x9e") + name + juce::String::fromUTF8 ("\xe2\x80\x9c in den Papierkorb verschieben?")
                    : "Move \"" + name + "\" to the recycle bin?"),
                [self, f, name](bool ok)
                {
                    if (self == nullptr || ! ok) return;
                    if (! f.moveToTrash())
                    {
                        Dialogs::message ("preset.delete.failed", juce::MessageBoxIconType::WarningIcon,
                            self->currentLang == "DE" ? juce::String::fromUTF8 ("L\xc3\xb6schen fehlgeschlagen") : "Delete failed",
                            (self->currentLang == "DE"
                                ? juce::String::fromUTF8 ("\xe2\x80\x9e") + name + juce::String::fromUTF8 ("\xe2\x80\x9c konnte nicht gel\xc3\xb6scht werden.")
                                : "\"" + name + "\" could not be deleted."));
                        return;
                    }
                    self->clearBankSlotsFor(name);   // no F-key may keep pointing at a gone file
                });
        });
    };

    addAndMakeVisible(randomBtn);
    randomBtn.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff6d28d9));
    // RANDOM rolls among all modules (maintainer 2026-12-31): the rack then shows the modules the
    // roll has on and hides the ones it has off, as a preset load does.
    randomBtn.onClick = [this]
    {
        processor.randomize();
        setPresetName("Random");
        if (rackBody) { rackBody->revealAfterLayerLoad(); rackBody->hideInactiveModules(); rackBody->enforceHiddenDisabled(); }
    };

    addAndMakeVisible(resetBtn);
    resetBtn.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff475569));
    // RESET = every module's own ↺ pressed at once (maintainer's model, 2026-10-03): the Init
    // sound, the STEP SEQ emptied, WAVETABLE back to its built-ins, the F-key bank restored
    // through the PRESETS module's reset. The rack's layout is NOT part of it — that is the
    // MODULES menu's reset. Clean snapshot AFTER the module resets, so Init reads as Init.
    resetBtn.onClick = [this] { resetAll(); };

    // Story 19.1: the control channel reaches these handlers, never copies of them - a preset
    // loaded from outside gets the label, layout, clean flag and controller selection a click gets.
    {
        juce::Component::SafePointer<SynthyEditor> self (this);
        auto& h = processor.editorHooks;
        h.loadPreset = [self] (const juce::File& f, int scope, bool& migrated, juce::String& info) -> juce::String
        {
            if (self == nullptr) return "no editor";
            std::optional<PresetIO::LoadScope> sc;
            if (scope >= 0) sc = (PresetIO::LoadScope) scope;
            const auto r = self->loadPresetFile(f, sc, true);
            migrated = r.migrated;
            info = r.info;   // 21.13
            return r.error;
        };
        h.savePreset    = [self] (const juce::File& f) -> juce::String
                          { return self != nullptr ? self->savePresetFile(f) : juce::String ("no editor"); };
        h.resetContent  = [self] { if (self != nullptr) self->resetAll(); };
        h.resetLayout   = [self] { if (self != nullptr && self->rackBody) self->rackBody->resetLayout(); };
        h.revealEnabled = [self] { if (self != nullptr && self->rackBody) self->rackBody->revealAfterLayerLoad(); };
        // session.end: the state from before the session is back - show it as after a load, with
        // the layout it carries (the LiveState path, not a preset load's enforcement).
        h.stateRestored = [self]
        {
            if (self == nullptr) return;
            self->setPresetName(self->processor.getCurrentPresetName());
            if (self->rackBody) self->rackBody->reloadLayoutFromState();
            self->stepSeqPort.view.stopCursor();
            self->percPort.view.stopRing();   // 16.6
            if (self->rackBody) self->rackBody->clearLayerPicks();
            self->processor.clearControllerSelection();
            self->syncControllerMark();
        };
        // 19.1 stage 2 - window.capture: the editor as it is drawn now (the rack, header, panels),
        // at 1x or 2x, as a PNG. Written to a temporary sibling first: a failed write leaves an
        // existing file untouched.
        h.captureWindow = [self] (const juce::File& f, float scale) -> juce::String
        {
            if (self == nullptr) return "no editor";
            if (self->getWidth() <= 0 || self->getHeight() <= 0) return "the editor has no size";
            const auto image = self->createComponentSnapshot(self->getLocalBounds(), true, scale);
            juce::TemporaryFile tmp(f);
            {
                juce::FileOutputStream out(tmp.getFile());
                juce::PNGImageFormat png;
                if (! out.openedOk() || ! png.writeImageToStream(image, out))
                    return "cannot write " + f.getFullPathName();
                out.flush();
                if (out.getStatus().failed())
                    return "cannot write " + f.getFullPathName() + ": " + out.getStatus().getErrorMessage();
            }
            if (! tmp.overwriteTargetFileWithTemporary())
                return "cannot replace " + f.getFullPathName();
            return {};
        };
    }

    // Show/hide MODULES menu (Story 4.2): opens a popup of zones + modules to toggle.
    addAndMakeVisible(modulesBtn);
    modulesBtn.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff334155));
    modulesBtn.onClick = [this]
    {
        const int token = ++modulesClickToken;
        if (modulesClickPending)
        {
            modulesClickPending = false;   // the second click: tidy, no panel
            hideInactiveModules();
            return;
        }
        modulesClickPending = true;
        juce::Component::SafePointer<SynthyEditor> self (this);
        juce::Timer::callAfterDelay (kModulesDoubleClickMs, [self, token]
        {
            if (self == nullptr || ! self->modulesClickPending || self->modulesClickToken != token) return;
            self->modulesClickPending = false;
            self->showModulesMenu();
        });
    };

    // Online-help language selector (Story 6.1): switches the language of the per-module help
    // panels. Persisted as a global app setting (not per-preset). EN is the base/fallback.
    langBox.addItem("EN", 1);
    langBox.addItem("DE", 2);
    currentLang = loadUiLanguage();
    langBox.setSelectedId(currentLang == "DE" ? 2 : 1, juce::dontSendNotification);
    updateModulesButton();
    updateLoadButton();   // 21.13
    langBox.setColour(juce::ComboBox::backgroundColourId, juce::Colour(0xff334155));
    langBox.onChange = [this]
    {
        currentLang = (langBox.getSelectedId() == 2) ? "DE" : "EN";
        saveUiLanguage(currentLang);
        updateLoadButton();   // 21.13: tooltip in the new language
        updateModulesButton();
        if (rackBody) rackBody->setGerman(currentLang == "DE");   // 7.8: a folded band's count
        // Live-update an already-open panel (module OR zone help).
        if (helpPanel && helpPanel->isVisible() && currentHelpId.isNotEmpty() && rackBody)
        {
            // Re-fit, not just re-fill: the other language's text wraps differently, so the
            // panel's width/magnification have to be chosen again (see fitHelpContent).
            const auto pos = helpPanel->getBoundsInParent().getPosition();   // transformed position
            if (auto* f = rackBody->moduleById(currentHelpId))
                fitHelpContent(f->moduleTitle(),
                               HelpTextStore::instance().get(f->helpId(), currentLang));
            else if (currentHelpId == kControllerHelpId)   // 22.11: the header's controller page
                fitHelpContent(kControllerHelpTitle, HelpTextStore::instance().get(currentHelpId, currentLang));
            else if (currentHelpId.startsWith("zone-"))   // a group's help is showing
                for (auto z : rackBody->zones())
                    if (rack::Rack::zoneHelpId(z) == currentHelpId)
                        fitHelpContent(rack::Rack::zoneName(z),
                                       HelpTextStore::instance().get(currentHelpId, currentLang));
            placeHelpPanel(pos.x, pos.y);   // keep it where the user left it, but back in bounds
        }
    };
    addAndMakeVisible(langBox);

    // Story 22.20: KEYS - the keyboards, one row per MIDI input device (controller profile, layer).
    // An installation setting (Settings.json), not part of a preset. Standalone only.
    keysBtn.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff334155));
    keysBtn.setTooltip("Keyboards: per MIDI input its controller profile and its layer (follows A / B / SPLIT, or always A, always B)");
    keysBtn.setWantsKeyboardFocus(false);
    keysBtn.onClick = [this] { showKeysDialog(); };
    // It sits in the JUCE standalone's title bar, right of Options (set up once, like the audio /
    // MIDI settings beside it - maintainer 2026-12-13); added to the window below, not the header.

    // Story 7.9: the scale buttons. Created before dropFocus below - they never take the keys.
    for (auto* b : { &scaleDownBtn, &scaleUpBtn })
    {
        b->setColour(juce::TextButton::buttonColourId, juce::Colour(0xff334155));
        b->setWantsKeyboardFocus(false);
        addAndMakeVisible(*b);
    }
    scaleDownBtn.onClick = [this] { stepUiScale(-1); };
    scaleUpBtn.onClick   = [this] { stepUiScale(+1); };
    scaleLabel.setJustificationType(juce::Justification::centred);
    scaleLabel.setColour(juce::Label::textColourId, juce::Colour(0xffcbd5e1));
    scaleLabel.setInterceptsMouseClicks(false, false);
    addAndMakeVisible(scaleLabel);

    // Story 22.11: the controller's own help page, opened beside the button it belongs to.
    controllerHelpBtn.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff334155));
    controllerHelpBtn.setTooltip("How the controller plays JASS");
    controllerHelpBtn.setWantsKeyboardFocus(false);
    controllerHelpBtn.onClick = [this] { showControllerHelp(); };
    if (! processor.isHostedByDaw())
        addAndMakeVisible(controllerHelpBtn);

    // Current-preset display
    presetNameLabel.setFont(juce::FontOptions(15.0f, juce::Font::bold));
    presetNameLabel.setColour(juce::Label::textColourId, juce::Colour(0xffaab3c0));
    presetNameLabel.setJustificationType(juce::Justification::centredLeft);
    addAndMakeVisible(presetNameLabel);
    setPresetName(processor.getCurrentPresetName());   // restored from LiveState

    // Animated 3D wordmark in the header (decorative; transparent + ignores mouse so the
    // header buttons underneath stay clickable). Animation is a persisted setting — right-click
    // the title to toggle; off => plain 2D legacy look (and no timer / CPU).
    addAndMakeVisible(spinningTitle);
    title3DAnimated = loadTitleAnimated();
    spinningTitle.setAnimate(title3DAnimated);

    // On-screen keyboard (shares the processor's MidiKeyboardState → plays the
    // active generators with full ADSR per note, transposed relative to C4).
    keyboard = std::make_unique<FillWidthKeyboard>(
        processor.getKeyboardState(), juce::MidiKeyboardComponent::horizontalKeyboard);
    keyboard->setAvailableRange(21, 108);  // A0 .. C8 (full 88-key piano)
    keyboard->setKeyWidth(20.0f);          // FillWidthKeyboard::resized() spreads keys to fill its width
    keyboard->setOctaveForMiddleC(4);      // label MIDI 60 as "C4" (Roland convention) — matches the
                                           // docs/help everywhere ("FREQ knobs = sound at C4", SAMPLER
                                           // ROOT default 60 = C4); JUCE's default label was C3.
    keyboard->addSplitButton([this] { pressSplitButton(); });
    if (! processor.isHostedByDaw())   // 22.18: HOLD per side of a split keyboard
        keyboard->addHoldButtons ([this] { processor.setHoldLeft (! processor.isHoldLeftOn()); syncSplitButton(); },
                                  [this] { processor.setHold (! processor.isHoldOn()); syncSplitButton(); });
    // Pitch and mod wheel left of the keys (22.2 addendum): they show the hardware strips and can
    // be dragged; never take keyboard focus (the computer keys keep playing).
    wheels = std::make_unique<PitchModWheels>(processor);
    keyboard->clearKeyMappings();   // computer keys are handled by US (see buildComputerKeyMap)
    buildComputerKeyMap();
    // Highlight played (ch.1) notes and the STEP SEQ preview (15.3) — turning a step lights the key
    // it will play — but never the ch.16 HOLD drone, which nobody played.
    keyboard->setMidiChannelsToDisplay(1 | (1 << (SynthyProcessor::kAuditionChannel - 1)));
    keyboardChannelsSet = false;   // 22.20: syncSplitButton adds the keyboards' carriers (standalone)
    // Listen in on the same keyboard state (Story 15.4): while a STEP SEQ figure is being recorded,
    // every played note — computer keys, on-screen keyboard, or the MIDI keyboard, which is the
    // whole appeal — is written into the cursor's step instead of played.
    processor.getKeyboardState().addListener(this);
    // Allow playing via the computer keyboard (a, w, s, e, d, ... map to notes;
    // Up / Down shift the octave (except while a PERC ring is set, 16.6); the keyboard must have focus — grabbed on launch/click).
    // The keyboard is added to the rack as a Display module (Input zone) in buildRack();
    // the editor owns its lifetime, the frame parents + sizes it.
    keyboard->setWantsKeyboardFocus(true);
    juce::Component::SafePointer<juce::MidiKeyboardComponent> kbPtr(keyboard.get());
    juce::MessageManager::callAsync([kbPtr]() mutable { if (kbPtr) kbPtr->grabKeyboardFocus(); });

    // The editor itself must NOT grab keyboard focus either (a click on the empty
    // background would otherwise steal it from the keyboard). Up / Down still reach our
    // keyPressed via event bubbling up from the focused keyboard component.
    setWantsKeyboardFocus(false);

    // Stop every knob/toggle/combo from grabbing keyboard focus when clicked, so
    // the on-screen keyboard keeps focus and the computer keys keep playing notes
    // even WHILE the user is tweaking parameters. (The keyboard keeps its focus;
    // a slider's right-click value box still grabs focus on demand for typing.)
    // Story 1.3: stand up the rack BEFORE dropFocus so its controls are also
    // excluded from grabbing keyboard focus.
    buildRack();
    // Re-fit the window height whenever the rack layout changes (show/hide, AD-12).
    if (rackBody)
    {
        rackBody->onLayoutChanged = [this] { refitHeight(); };
        rackBody->onHeightChanged = [this] { refitHeight(); };   // a display's fold, a view switch
        rackBody->onModuleRevealed = [this] (const juce::String& id) { scrollModuleIntoView (id); };   // 7.7
        // Story 22.5 (standalone only, like every controller input): a touched module asks the
        // processor for the hardware knobs — it refuses while the active profile has no
        // "@module" / "@select" entry — and every applied layout reports the frames on screen.
        // Wired before the first layout below, so the processor's list is never behind the rack.
        if (! processor.isHostedByDaw())
        {
            rackBody->onModuleTouched = [this] (const juce::String& entryId, bool layerB, bool titleBar)
            {
                // The title bar of the module that is already selected unselects it; one of its
                // controls keeps it (maintainer 2026-11-27). 22.23: which mark a press sets or
                // unmarks is the processor's (one mark per layer).
                processor.controllerModuleTouched (entryId, layerB, titleBar);
                syncControllerMark();
            };
            rackBody->onShownFramesChanged = [this] { pushControllerFrames(); };
            // 22.13: the MiniLab's display reads a turned parameter as the rack shows it.
            juce::Component::SafePointer<SynthyEditor> self (this);
            processor.controllerReadout = [self] (const juce::String& paramId, juce::String& caption,
                                                  juce::String& text, float& bar01)
            {
                return self != nullptr && self->controllerReadoutFor (paramId, caption, text, bar01);
            };
        }
        // AD-13 (Story 18.1): in a DAW the host owns mute, level and tempo — MASTER renders locked
        // + dimmed; its stored params stay as they are for the standalone.
        if (processor.isHostedByDaw())
        {
            rackBody->setHosted (true);   // locks what the host owns (MASTER says so itself); no enable writes from the editor in a DAW
        }
        // Tell the rack which enable params ship "on" in the Init patch despite a declared
        // default of 0 (mirrors SynthyProcessor::resetToDefault): OSC 1..3. A zone RESET then
        // reproduces the factory enable state instead of silencing the oscillators.
        // The same table RESET applies (both layers, 21.6); only the enables matter to the rack.
        for (const auto& [id, plain] : SynthyProcessor::initPatchOverrides())
            if (auto* p = processor.getAPVTS().getParameter(id))
                rackBody->setFactoryEnableDefault(id, p->convertTo0to1(plain));
        // The DEFAULT rack is data: %AppData%\JASS\RackLayout.json (2026-10-03). First run seeds
        // it from the descriptor defaults so it is there to edit; afterwards the file wins, and
        // "Save as default" in the MODULES panel rewrites it. Done BEFORE the stored layout is
        // applied, because that is merged on top of the default.
        rackBody->seedOrderByName();   // the seed reads A to Z per zone; a saved default wins (2026-12-30)
        if (auto fileLayout = PresetIO::loadRackLayout();
            fileLayout.isArray() || fileLayout.getDynamicObject() != nullptr)
        {
            rackBody->setDefaultLayout(fileLayout);
            if (fileLayout.isArray())   // the flat list from before 2026-10-03: rewrite it grouped by zone, once
                PresetIO::saveRackLayout(rackBody->defaultLayoutToVar());
        }
        else
            PresetIO::saveRackLayout(rackBody->defaultLayoutToVar());
        rackBody->onDefaultLayoutChanged = [](const juce::var& v) { PresetIO::saveRackLayout(v); };
        rackBody->reloadLayoutFromState();   // apply the layout in the state so far (Story 4.3) — at
                                             // this point the wrapper's; the LiveState's follows below
        // Story 7.8: the folded zones are the installation's (Settings.json "FoldedZones"), not a
        // preset's or a state's. They are the player's WISHES: a zone without a band keeps its
        // wish, INPUT's shows only while a keyboard device is there (the tick follows the
        // devices; in a DAW the track is the keyboard). Written whenever a wish changes - the
        // click, and the unfolds the instrument does itself.
        rackBody->setGerman(currentLang == "DE");
        inputFoldable = processor.isHostedByDaw() || processor.anyKeyboardDevice();
        rackBody->setInputFoldable(inputFoldable);
        rackBody->setFoldedZonesText(PresetIO::getSetting(kFoldedZonesKey));
        rackBody->onFoldChanged = [this]
        {
            if (rackBody) PresetIO::setSetting(kFoldedZonesKey, rackBody->foldedZonesText());
        };
        // The state can be replaced behind our back after we exist: the standalone re-loads the
        // LiveState once more, asynchronously (the processor's constructor explains why), and a
        // host may hand the project state over AFTER it reopened our window (Bitwig). Follow it:
        // the layout it brings replaces the one we were built against, and a standalone start
        // WITHOUT a LiveState (Init was run) begins from the player's default rack — otherwise
        // the wrapper's old layout kept, e.g., a MOD MATRIX visible that Init had just switched off.
        processor.onStateReloaded = [this] (bool fromScratch)
        {
            if (rackBody == nullptr) return;
            if (fromScratch) rackBody->resetLayout(/*unfold*/ false);   // 7.8: no Reset layout by the player
            else             rackBody->reloadLayoutFromState();
        };
    }

    std::function<void(juce::Component&)> dropFocus = [&](juce::Component& parent)
    {
        for (auto* child : parent.getChildren())
        {
            if (child == keyboard.get())
                continue;   // the keyboard MUST keep keyboard focus
            child->setWantsKeyboardFocus(false);
            dropFocus(*child);
        }
    };
    dropFocus(*this);

    // Online-help panel (Story 6.1): ONE shared, movable panel, added AFTER dropFocus so it
    // KEEPS keyboard focus (needed for ESC-to-close). Hidden until an info icon is clicked.
    helpPanel = std::make_unique<HelpPanel>();
    helpPanel->onClose = [this] { if (helpPanel) helpPanel->setVisible(false); };
    addChildComponent(*helpPanel);
    if (rackBody)
    {
        rackBody->onModuleHelp = [this](const juce::String& id) { showModuleHelp(id); };
        rackBody->onZoneHelp   = [this](rack::Rack::Zone z)    { showZoneHelp(z); };
    }

    // Size the editor: fixed design width, height derived from the rack's VISIBLE content.
    // Re-run on every show/hide via Rack::onLayoutChanged (AD-12). Must be after the rack +
    // all chrome exist so resized() sees every component.
    refitHeight();

    // Standalone only: rebrand the JUCE wrapper's title bar to "JUCE", left-aligned next to its
    // Options button, so it's clear that strip belongs to the JUCE standalone host (not JASS). The
    // top-level DocumentWindow only exists once the editor is on screen → do it async.
    if (processor.wrapperType == juce::AudioProcessor::wrapperType_Standalone)
    {
        juce::Component::SafePointer<SynthyEditor> self (this);
        juce::MessageManager::callAsync ([self]
        {
            if (self == nullptr) return;
            if (auto* dw = dynamic_cast<juce::DocumentWindow*> (self->getTopLevelComponent()))
            {
                self->standaloneTitleLnF = std::make_unique<StandaloneTitleLnF>();
                dw->setLookAndFeel (self->standaloneTitleLnF.get());
                self->standaloneWin = dw;
                if (! self->processor.isHostedByDaw())
                {
                    dw->juce::Component::addAndMakeVisible (self->keysBtn);   // 22.20: beside Options (x 8, w 60)
                    self->keysBtn.setBounds (76, 6, 52, juce::jmax (12, dw->getTitleBarHeight() - 8));
                    // 7.9: the scale buttons move from the header into the title bar.
                    for (juce::Component* sc : { (juce::Component*) &self->scaleDownBtn, (juce::Component*) &self->scaleLabel, (juce::Component*) &self->scaleUpBtn })
                        dw->juce::Component::addAndMakeVisible (*sc);
                    self->scaleInTitleBar = true;
                    self->titleBarScaleW = 0;
                    self->placeTitleBarScale();
                }
                self->updateStandaloneTitle();
                dw->repaint();
            }
        });
    }

    // Drive the OSC FREQ-knob display (played frequency).
    startTimerHz(30);
}

void SynthyEditor::refitHeight()
{
    using namespace EditorGeom;
    const int rackW = kDesignW - 2 * kMargin;
    const int rackH = rackBody ? rackBody->preferredHeight(rackW) : 800;
    // The floor is what the help panel needs (a child of the editor, clipped by it). It was 1015,
    // the fixed canvas of the two-tower layout of 2026-06, and left black room under a low rack.
    const int designH = juce::jmax(kMinDesignH, rackH + kBodyTop + kBodyBottom + 2 * kMargin);

    // Story 7.9 - ONE FIXED SCALE. The scale is the installation's (Settings.json, UiScale; the
    // scale buttons in the header write it) or, without one, the start value of the display. It
    // depends on nothing the rack shows. Until 7.9 it was derived from the height of every module
    // that may appear, down to a floor of 1 : 1 physical pixels: each module made visible shrank
    // every knob and caption and the window's width with them, and with every module shown the
    // captions were hardly readable (maintainer 2026-12-28). That mechanism was there to keep the
    // whole rack on the display; since Story 7.7 a rack that is too high scrolls.
    //
    // Fixed once: settled at the first refit with a window on a display, and a move to another
    // display leaves it (only the width cap and the height cap follow the display) - a start value
    // that followed the display would resize the window mid-drag, and can flip between two
    // displays at the tick's rate. Before the editor has a peer the primary display answers
    // (displayFor); the tick settles it once the window is somewhere.
    int maxH = designH;
    if (const auto disp = EditorGeom::displayFor(getScreenBounds()))
    {
        const auto ua = disp->userBounds;        // excludes the taskbar
        lastFitDisplay = ua;                     // so the timer can spot a move to another screen
        lastFitDisplayScale = disp->scale;
        if (! uiScaleSettled)
        {
            const double fromFile = readUiScale(PresetIO::getSetting(kUiScaleKey));
            uiScaleWish = fromFile > 0.0 ? fromFile : startUiScale(disp->scale);
            uiScaleSettled = getPeer() != nullptr || EditorGeom::screenForTest().has_value();
        }
        // The width cap only keeps the window inside a display narrower than the design at this
        // scale (the window's 1 px border comes on top, as it always did).
        fitScale = juce::jmin(uiScaleWish, ua.getWidth() / (double) kDesignW);
        maxH = juce::jmax(400, (int) std::floor((ua.getHeight() - kChrome) / fitScale));
    }
    else if (fitScale <= 0.0)
        fitScale = uiScaleWish > 0.0 ? uiScaleWish : 1.0;

    setTransform(fitScale < 0.999 ? juce::AffineTransform::scale((float) fitScale)
                                  : juce::AffineTransform());
    updateScaleButtons();   // on every refit: the tick's (another display) moves the cap too
    setSize(kDesignW, juce::jmin(designH, maxH));
    // On EVERY call: a setSize to the same capped height calls no resized(), and the rack that has
    // just gained a module would keep its old height and the bar its old range.
    if (rackScroller)
        rackScroller->setContentHeight(rackH);
}

// Story 7.7: what the instrument brings on screen, or the player has just made visible, is rolled
// into view - the least that shows the frame whole.
void SynthyEditor::scrollModuleIntoView(const juce::String& entryId)
{
    if (rackBody == nullptr || rackScroller == nullptr || ! rackScroller->scrolls())
        return;
    for (const auto& shown : rackBody->shownFramesInReadingOrder())
        if (shown.frame != nullptr && shown.entryId == entryId)
        {
            rackScroller->showArea(shown.frame->getBounds().expanded(0, 4));
            return;
        }
}

juce::Rectangle<int> SynthyEditor::helpBoundsForTest (const juce::String& moduleId)
{
    showModuleHelp(moduleId);
    return helpPanel != nullptr && helpPanel->isVisible() ? helpPanel->getBoundsInParent() : juce::Rectangle<int>();
}

// At the right end of the standalone's title bar, left of its minimise / maximise / close buttons.
// The title bar is the window's, not the editor's: it does not carry the editor's scale, and its
// right end moves with the window's width - so this runs again whenever that changed (the tick).
void SynthyEditor::placeTitleBarScale()
{
    auto* dw = standaloneWin.getComponent();
    if (dw == nullptr || ! scaleInTitleBar || dw->getWidth() == titleBarScaleW)
        return;
    titleBarScaleW = dw->getWidth();
    int right = dw->getWidth() - 8;
    for (juce::Button* b : { dw->getMinimiseButton(), dw->getMaximiseButton(), dw->getCloseButton() })
        if (b != nullptr && b->isVisible() && b->getX() > dw->getWidth() / 2)
            right = juce::jmin(right, b->getX() - 10);
    const int h = juce::jmax(12, dw->getTitleBarHeight() - 8);
    auto sc = juce::Rectangle<int>(right - 108, 6, 108, h);
    scaleDownBtn.setBounds(sc.removeFromLeft(32));
    scaleUpBtn.setBounds(sc.removeFromRight(32));
    scaleLabel.setBounds(sc);
}

double SynthyEditor::nextUiScaleStep (double inForce, int dir)
{
    static constexpr double steps[] = { 0.6, 0.7, 0.8, 0.9, 1.0 };
    double found = 0.0;
    for (const double st : steps)
    {
        if (dir < 0 && st < inForce - 0.001) found = st;                       // the last one below
        if (dir > 0 && st > inForce + 0.001 && found == 0.0) found = st;       // the first one above
    }
    return found;
}

// The readout shows the scale IN FORCE (what the eye sees, and what a click steps from) - on a
// display narrower than the wish that is the width's, not the wish.
void SynthyEditor::updateScaleButtons()
{
    const double s = fitScale > 0.0 ? fitScale : 1.0;
    const bool tenth = std::abs(s * 10.0 - std::round(s * 10.0)) < 0.005;
    scaleLabel.setText(juce::String(s, tenth ? 1 : 2), juce::dontSendNotification);
    const double up = nextUiScaleStep(s, +1);
    const bool roomUp = lastFitDisplay.getWidth() <= 0.0f || up * EditorGeom::kDesignW <= lastFitDisplay.getWidth() + 0.5;
    scaleDownBtn.setEnabled(nextUiScaleStep(s, -1) > 0.0);
    scaleUpBtn.setEnabled(up > 0.0 && roomUp);
    const bool de = currentLang == "DE";
    scaleDownBtn.setTooltip(de ? juce::String::fromUTF8("Anzeige eine Stufe kleiner (0.6 bis 1.0). Ein hohes Rack rollt.")
                               : juce::String("One step smaller (0.6 to 1.0). A high rack scrolls."));
    scaleUpBtn.setTooltip(de ? juce::String::fromUTF8("Anzeige eine Stufe gr\xc3\xb6\xc3\x9f" "er (0.6 bis 1.0), soweit der Bildschirm breit genug ist.")
                             : juce::String("One step larger (0.6 to 1.0), as far as the display is wide enough."));
}

// A click is the one thing that moves the scale after it is settled. It is written to
// Settings.json (where the file parses), applied at once, and in the standalone the window is
// moved so that the clicked button stays under the pointer - the window grows from its top left,
// and a button at the right end would run 165 px away with every step. In a DAW the host owns the
// window; there the button moves.
void SynthyEditor::stepUiScale (int dir)
{
    const double to = nextUiScaleStep(fitScale, dir);
    auto& btn = dir < 0 ? scaleDownBtn : scaleUpBtn;
    if (to <= 0.0 || ! btn.isEnabled())
        return;
    const auto before = btn.getScreenBounds().getCentre();
    auto* top = getTopLevelComponent();
    const auto topBefore = top != nullptr ? top->getScreenBounds() : juce::Rectangle<int>();

    uiScaleWish = to;
    uiScaleSettled = true;
    PresetIO::setSetting(kUiScaleKey, juce::String(to, 1));
    if (helpPanel) helpPanel->setVisible(false);   // it is sized for the scale it was opened at
    refitHeight();
    placeTitleBarScale();   // the window has its new width now: the buttons are at its right end again

    if (! processor.isHostedByDaw() && top != nullptr && top != this && top->isOnDesktop())
    {
        const auto after = btn.getScreenBounds().getCentre();
        auto b = top->getScreenBounds().translated(before.x - after.x, before.y - after.y);
        // A window that stood wholly on its display stays on it (and so on the display its width
        // cap came from); the title bar never leaves the top.
        if (const auto* d = juce::Desktop::getInstance().getDisplays().getDisplayForRect(topBefore))
        {
            const auto ua = d->userBounds.toNearestInt();
            if (ua.contains(topBefore))
            {
                if (b.getWidth() <= ua.getWidth())
                    b.setX(juce::jlimit(ua.getX(), ua.getRight() - b.getWidth(), b.getX()));
                b.setY(juce::jmax(ua.getY(), b.getY()));
            }
        }
        top->setTopLeftPosition(b.getPosition());
    }
}

void SynthyEditor::updateModulesButton()
{
    updateScaleButtons();   // its tooltips follow the language too
    modulesBtn.setTooltip(currentLang == "DE"
        ? juce::String::fromUTF8("Module ein- und ausblenden. Doppelklick: blendet alle ausgeschalteten Module aus.")
        : juce::String("Show and hide modules. Double-click: hides every module that is switched off."));
}

void SynthyEditor::showModulesMenu()
{
    if (! rackBody) return;
    // The reorderable customization list (Story 4.2) in a call-out anchored to the button.
    // Parent = nullptr (desktop) so the editor's scale transform doesn't skew mouse coords.
    auto panel = std::make_unique<RackCustomizePanel>(*rackBody, currentLang, fitScale > 0.0 ? fitScale : 1.0);

    // NOT CallOutBox::launchAsynchronously: its private callback runs a 200 ms timer that dismisses
    // the box as soon as JASS is no longer the foreground process (juce_CallOutBox.cpp ~line 78).
    // For a menu that is fine; for this panel it is wrong — it carries the rack height BUDGET, a
    // number one reads while doing something else, and it vanished the moment the user clicked into
    // another window (maintainer 2026-08-10). Everything else is JUCE's own pattern: the modal
    // callback owns both the panel and the box, and ModalComponentManager deletes it once the modal
    // state ends — so clicking outside still closes it, and nothing leaks.
    struct KeepOpenCallout final : juce::ModalComponentManager::Callback
    {
        KeepOpenCallout (std::unique_ptr<juce::Component> c, juce::Rectangle<int> area)
            : content (std::move (c)), box (*content, area, nullptr)
        {
            box.setVisible (true);
            box.enterModalState (true, this);
        }
        void modalStateFinished (int) override {}
        std::unique_ptr<juce::Component> content;
        juce::CallOutBox box;
    };

    // Keep a SafePointer to the call-out so the destructor can dismiss it before rackBody dies
    // (the panel references *rackBody).
    modulesCallout = &(new KeepOpenCallout (std::move (panel), modulesBtn.getScreenBounds()))->box;
}

// Story 22.5: hand the processor what the rack shows — the selectable frames in reading order,
// each with its countable controls (all banks). The processor keeps the selection while its module
// is still in the list (on the other layer's frame too) and drops it otherwise.
void SynthyEditor::pushControllerFrames()
{
    if (rackBody == nullptr || processor.isHostedByDaw())
        return;
    std::vector<SynthyProcessor::ControllerFrame> frames, offView;
    const int focus = processor.getLayerFocus();
    auto shownList = rackBody->shownFramesInReadingOrder();
    const auto shownCount = shownList.size();
    for (const auto& h : rackBody->viewHiddenFrames())   // 22.23: a pinned keyboard's mark stays on these
        shownList.push_back (h);
    for (size_t i = 0; i < shownList.size(); ++i)
    {
        const auto& shown = shownList[i];
        auto& into = i < shownCount ? frames : offView;
        SynthyProcessor::ControllerFrame f { shown.entryId, shown.layerB, {} };
        f.enableParam = shown.frame->enableParamId();   // "@power": the encoder press switches it
        for (const auto& c : shown.frame->countableControls())
            f.controls.push_back (ControllerProfiles::moduleControlFrom (c));
        // 22.13: the display's rest view - the title and the layer the knobs reach.
        f.title = shown.frame->moduleTitle();
        if (shown.layerB || std::any_of (f.controls.begin(), f.controls.end(),
                                         [] (const auto& c) { return Modules::isLayeredParamId (c.paramId); }))
            f.title << (focus == 2 ? " A+B" : shown.layerB ? " B" : " A");
        if (! f.controls.empty())   // nothing to turn: not selectable
            into.push_back (std::move (f));
    }
    controllerFocusPushed = focus;
    processor.setControllerFramesOffView (std::move (offView));
    processor.setControllerFrames (std::move (frames));
    syncControllerMark();
}

// Story 22.13: a parameter as the rack shows it, for the MiniLab's display - the first shown frame
// that carries it. In A+B a layered id may be on screen as B's frame only (linked editing moved B
// with it): its "b" twin is asked then.
bool SynthyEditor::controllerReadoutFor (const juce::String& paramId, juce::String& caption,
                                         juce::String& text, float& bar01)
{
    if (rackBody == nullptr || paramId.isEmpty())
        return false;
    const auto frames = rackBody->shownFramesInReadingOrder();
    auto find = [&] (const juce::String& id)
    {
        for (const auto& shown : frames)
            if (shown.frame != nullptr && shown.frame->readoutFor (id, caption, text, bar01))
                return true;
        return false;
    };
    return find (paramId)
        || (processor.getLayerFocus() == 2 && Modules::isLayeredParamId (paramId) && find (lid ("b", paramId)));
}

// The marker follows the processor's selection: a touch, knob 8, Shift + knob 8, a frame swap, a
// profile without module targets — whatever changed it, the revision says so.
void SynthyEditor::syncControllerMark()
{
    if (rackBody == nullptr || processor.isHostedByDaw())
        return;
    const int revision = processor.getControllerSelectionRevision();
    if (revision == controllerMarkRevision)
        return;
    controllerMarkRevision = revision;
    // 22.23: both marks, each where it resolves and only while drawn (the focused layer's always,
    // the other one's with a keyboard pinned to it); the pill carries the layer letter.
    rack::Rack::ControllerMark marks[2];
    for (int l = 0; l < 2; ++l)
    {
        const auto sel = processor.getControllerSelection (l);
        auto& m = marks[l];
        m.shown = sel.valid && sel.active && processor.controllerMarkShown (l);
        m.entryId = sel.entryId;
        m.frameB = sel.frameLayerB;
        m.bank = sel.bank;
        if (sel.bankCount > 1)
            m.bankText = juce::String (l == 0 ? "A " : "B ") + juce::String (sel.bank + 1) + "/" + juce::String (sel.bankCount);
    }
    rackBody->setControllerMarks (marks[0], marks[1]);
    // 7.7: a mark that moved to another module (knob 8, a touch) is followed when it is out of sight.
    for (int l = 0; l < 2; ++l)
    {
        const juce::String at = marks[l].shown ? marks[l].entryId + (marks[l].frameB ? "|B" : "|A") : juce::String();
        if (at.isNotEmpty() && at != controllerMarkAt[l])
            scrollModuleIntoView (marks[l].entryId);
        controllerMarkAt[l] = at;
    }
}

void SynthyEditor::timerCallback()
{
    if (! processor.isHostedByDaw())
    {
        updateStandaloneTitle();   // 19.1: the channel opens after the editor; sessions come and go
        syncSplitButton();         // 22.20: a keyboard pinned or let go gives HOLD its sides
        // 16.4: PERC's NOTE / AMP / PAN reach the selected lane's parameters — a new lane is a new
        // set of ids under the hardware knobs, so the frames are pushed again.
        if (const int lane = juce::roundToInt(processor.getAPVTS().getRawParameterValue(Parameters::ID::percLane)->load());
            lane != controllerPercLane)
        {
            controllerPercLane = lane;
            pushControllerFrames();
        }
        // 22.13: the display's module title carries the layer focus (A, B, A+B).
        if (processor.getLayerFocus() != controllerFocusPushed)
            pushControllerFrames();
        syncControllerMark();   // 22.5: knob 8 / Shift + knob 8 / a profile change moved the selection
        applyTransportRequests();   // 22.6: Record / Stop from the controller move the write cursor
    }
    // RT-safety (11.1): run any auto-enable coupling deferred from the audio thread (host automation)
    // here on the message thread — where allocating + setValueNotifyingHost is safe.
    processor.reconcileParamCouplingsIfDirty();

    // AD-16 (21.6): the rack shows the focused layer's frames; in A+B every module either layer uses
    // (Rack::setLayerView / viewFrameIsB).
    if (rackBody != nullptr && rackBody->layerView() != processor.getLayerFocus())
        rackBody->setLayerView (processor.getLayerFocus());   // 0 A, 1 B, 2 A+B (overall view)
    // 21.13: LOAD says where it loads; a focus change clears the load-into-B notice.
    if (processor.getLayerFocus() != loadBtnFocus)
    {
        loadNotice.dismiss();
        updateLoadButton();
    }
    {
        auto& a = processor.getAPVTS();
        // SPLIT shown on the keyboard whenever it is on (B's keys violet), whatever the selection.
        const bool split = juce::roundToInt (a.getRawParameterValue (Parameters::ID::layerMode)->load()) == 2;
        if (keyboard != nullptr)
            keyboard->setSplitNote (split ? juce::roundToInt (a.getRawParameterValue (Parameters::ID::splitNote)->load()) : -1);
        // LEARN: the key the processor saw becomes the split point (written here, message thread).
        if (const int n = processor.takeLearnedSplitNote(); n >= 0)
            if (auto* p = a.getParameter (Parameters::ID::splitNote))
            {
                p->beginChangeGesture();   // a one-shot edit a DAW can record (review)
                p->setValueNotifyingHost (p->convertTo0to1 ((float) n));
                p->endChangeGesture();
            }
        // The SPLIT button is lit while the split is on and reads LEARN while it waits; the caught
        // key ends the wait (processor side). Polled, so a preset load or RESET shows up too.
        syncSplitButton();
        if (splitKeyDown && ! keyState.isDown ('3'))
            splitKeyDown = false;
        if (holdKeyDown && ! keyState.isDown (juce::KeyPress::returnKey))
            holdKeyDown = false;
        if (spaceKeyDown && ! keyState.isDown (juce::KeyPress::spaceKey))
            spaceKeyDown = false;
        for (int i = 0; i < 2; ++i)
            if (layerKeyDown[i] && ! keyState.isDown ('1' + i))
                layerKeyDown[i] = false;
    }

    // Story 7.6: while Shift is held every module ↺ shows "factory values" (amber + dot) — the
    // modifier has no event of its own for an unfocused rack, so it is polled with the timer.
    {
        const bool shift = keyState.shift()
                        && keyState.foreground();   // not Shift typed in another app (review)
        if (shift != shiftShownOnReset && rackBody != nullptr)
        {
            shiftShownOnReset = shift;
            rackBody->showFactoryReset (shift);
        }
    }

    placeTitleBarScale();   // 7.9: no-op unless the standalone window's width changed

    // Dragged onto another monitor? Re-fit: the height the display gives (and the width cap) are
    // that display's; the scale itself stands (7.9). Moving a window changes no bounds we already
    // watch. The check is two comparisons; refitHeight runs only on a real change - and once to
    // settle the scale when the window has arrived on its display.
    if (lastFitDisplayScale > 0.0)
        if (const auto disp = EditorGeom::displayFor (getScreenBounds()))
            if (disp->userBounds != lastFitDisplay || disp->scale != lastFitDisplayScale || (! uiScaleSettled && getPeer() != nullptr))
                refitHeight();

    const double ratioA = processor.getNoteRatio (false), ratioB = processor.getNoteRatio (true);

    // Live modulation rings (Story 8.1): build the amount currently applied to each
    // ModTarget by PERIODIC (LFO) sources = the display LFO value × the summed LFO-sourced
    // routing coefficient into that target. That is the implicit legacy LFO→its-own-target
    // routing PLUS any matrix slot whose source is LFO 1. Velocity/Envelope need a sounding
    // note, so they contribute no idle-time ring (acceptable for v1, AC7).
    namespace P = Parameters::ID;
    auto& apvts = processor.getAPVTS();

    // Build the ring feed (indexed by ModTarget == LFOTarget index). Only GLOBAL sources show at
    // idle — the free-running LFOs and Chaos, and the Mod Wheel, which stands where the hand left
    // it (22.2). Envelope/Velocity stay 0 (they need a sounding note; AC7).
    // lfoSrcVal[src] holds each such source's display value at its ModSource slot; note-bound
    // sources stay 0, so the matrix loop can add amt*lfoSrcVal[src] unconditionally.
    static constexpr int kLfoSourceIdx[kNumLFOs] = { (int) ModSource::LFO1, (int) ModSource::LFO2,
                                                     (int) ModSource::LFO3, (int) ModSource::LFO4 };
    // AD-16: one feed per layer — each frame lights with its OWN layer's LFOs and matrix (the A+B
    // view shows frames of both at once, 2026-11-23); instrument modules sum both (the master bus does).
    rack::LiveModFeed feedA {}, feedB {};
    for (const bool layerB : { false, true })
    {
    rack::LiveModFeed& feed = layerB ? feedB : feedA;
    std::array<float, ModMatrixConfig::kNumSources> lfoSrcVal {};
    // LFOs are pure matrix sources now (no built-in target) — just record each LFO's display value
    // at its ModSource slot; the matrix loop below lights the rings for LFO-sourced routings.
    for (int i = 0; i < kNumLFOs; ++i)
        lfoSrcVal[(size_t) kLfoSourceIdx[i]] = processor.getLfoDisplayValueOf(layerB, i);
    lfoSrcVal[(size_t) ModSource::ChaosX] = processor.getChaosDisplayValue(0);   // same snapshot the
    lfoSrcVal[(size_t) ModSource::ChaosY] = processor.getChaosDisplayValue(1);   // voices modulate with
    lfoSrcVal[(size_t) ModSource::ModWheel] = processor.getModWheelValue(layerB); // 22.2: the wheel stands where it stands, note or not; B's own (22.19)
    {
        const juce::String rp = layerB ? juce::String (Modules::kLayerBPrefix) : juce::String();
        const bool matrixOn = *apvts.getRawParameterValue(lid(rp, P::modMatrixOn)) > 0.5f;
        if (matrixOn)
            for (int n = 1; n <= ModMatrixConfig::kNumSlots; ++n)
            {
                const int   src = (int) *apvts.getRawParameterValue(lid(rp, P::modSlotSource(n)));
                const int   mod = (int) *apvts.getRawParameterValue(lid(rp, P::modSlotModule(n)));
                const int   par = (int) *apvts.getRawParameterValue(lid(rp, P::modSlotParam(n)));
                const float amt = *apvts.getRawParameterValue(lid(rp, P::modSlotAmount(n)));
                if (mod <= 0 || src < 0 || src >= (int) lfoSrcVal.size()) continue;   // Off / bad source
                const int   tgt = (int) ModDest::targetOf(mod, par);
                const float val = amt * lfoSrcVal[(size_t) src];   // Env/Vel contribute 0 (no idle ring)
                if (const int oscIdx = ModDest::oscIndexOf(mod); oscIdx >= 0 && oscIdx < 3)
                {
                    if (const int slot = ModDest::oscParamSlot((LFOTarget) tgt); slot >= 0)
                        feed.osc[oscIdx][slot] += val;   // per-OSC: light only that oscillator's knob
                }
                else if (tgt > 0 && tgt < (int) feed.byTarget.size())
                    feed.byTarget[(size_t) tgt] += val;   // global (incl. "Alle OSC")
            }
    }
    }

    // Story 7.8: INPUT folds only while something else can be played on. A device that goes opens
    // INPUT for good (the wish is dropped); one that comes finds the wish of an earlier sitting
    // and folds - unless HOLD is on: a fold ends HOLD, and that is the player's to do.
    if (rackBody && ! processor.isHostedByDaw())
        if (const bool foldable = processor.anyKeyboardDevice(); foldable != inputFoldable)
        {
            inputFoldable = foldable;
            if (! foldable || processor.isHoldOn() || processor.isHoldLeftOn())
                rackBody->setZoneFolded(rack::Rack::Zone::Input, false);
            rackBody->setInputFoldable(foldable);
        }

    // Enforce the KEYBOARD module's enable on its INPUT: JUCE's MidiKeyboardComponent ignores
    // the enabled flag (it never reads isEnabled), so a disabled module would otherwise still
    // be playable. When keyboardOn is off, block mouse clicks and drop keyboard focus (computer
    // keys only sound while focused); when on, restore both. Poll-and-diff (matches the frame's
    // dim sync) so this touches the component only when the toggle actually flips.
    if (keyboard)
    {
        const bool kbOn = *apvts.getRawParameterValue("keyboardOn") > 0.5f;
        if (kbOn != keyboardPlayable)
        {
            keyboardPlayable = kbOn;
            keyboard->setInterceptsMouseClicks (kbOn, kbOn);
            if (wheels)
                wheels->setInterceptsMouseClicks (kbOn, kbOn);   // 22.2 addendum: same gate as the keys
            keyboard->setWantsKeyboardFocus (kbOn);
            if (kbOn)
                keyboard->grabKeyboardFocus();
            else
            {
                releaseComputerKeys();   // module switched off mid-note: don't leave notes hanging
                if (keyboard->hasKeyboardFocus (true))
                    keyboard->giveAwayKeyboardFocus();
            }
        }
        // 7.8: the keys need a focused component below the editor's key handlers. The screen
        // keyboard is that home while it shows and plays; hidden (MODULES), folded (INPUT) or
        // switched off it cannot hold the focus, the window took it, and 1 / 2 / 3, Space, Up /
        // Down and the note keys were dead. The editor is the home then. On the edge only, and
        // never from under a value box or a modal.
        if (const bool kbHome = keyboard->isShowing() && keyboardPlayable; kbHome != keyboardHome && isShowing())
        {
            keyboardHome = kbHome;
            setWantsKeyboardFocus (! kbHome);
            if (juce::Component::getCurrentlyModalComponent() == nullptr
                && dynamic_cast<juce::TextEditor*> (juce::Component::getCurrentlyFocusedComponent()) == nullptr)
            {
                if (kbHome) keyboard->grabKeyboardFocus();
                else        grabKeyboardFocus();
            }
        }
        // 22.14: a hidden KEYBOARD hides HOLD's switch too - nothing visible could end the drone.
        // (KEYBOARD switched off ends HOLD in the processor.)
        if (processor.isHoldOn() || processor.isHoldLeftOn())   // 22.18: both sides
            if (auto* frame = keyboard != nullptr ? keyboard->getParentComponent() : nullptr; frame != nullptr && ! frame->isVisible())   // the keys sit in their module's frame
                processor.endHold();

        // Safety sweep for the computer-key notes: a key released while JASS is NOT the foreground
        // app sends us no event, so its note would hang. Releases only — starting a note still
        // requires a real key event, otherwise typing elsewhere would play JASS. Also drop
        // everything the moment we lose the foreground, mirroring what JUCE's own focusLost did.
        if (keyState.foreground())
            updateComputerKeys (false);
        else
            releaseComputerKeys();

        // Show the running pattern on the keyboard (maintainer 2026-08-11): the sequencer's notes
        // bypass the keyboard state on purpose, so the display is fed from the processor's atomic.
        if (keyboard != nullptr)
            keyboard->setPatternNotes (processor.getSeqNote (0), processor.getSeqNote (1));   // 21.8: one per layer

        // STEP SEQ and PERC keep their own view state (StepSeqPort.h, PercPort.h): the preview's
        // timeout, FOLLOW, the note boxes, the parked note, the end of the cursor and the ring.
        stepSeqPort.view.tick();
        percPort.view.tick();

        // A modal popup (MODULES call-out, a combo dropdown, …) grabs the keyboard focus, so
        // computer-key playing pauses while it's open. When it closes, hand focus back to the
        // on-screen keyboard so playing resumes without an extra click — but NOT while the user
        // is typing in a value box (a TextEditor has focus then). Edge-triggered on modal-close.
        const bool modalOpen = juce::Component::getCurrentlyModalComponent() != nullptr;
        if (modalWasOpen && ! modalOpen
            && dynamic_cast<juce::TextEditor*> (juce::Component::getCurrentlyFocusedComponent()) == nullptr)
        {
            if (keyboardHome)      keyboard->grabKeyboardFocus();
            else if (isShowing())  grabKeyboardFocus();   // 7.8: the editor is the keys' home
        }
        modalWasOpen = modalOpen;
    }

    // The live feed drives the rack (AD-8): ONE timer, rack fans out to its frames.
    if (rackBody)
        rackBody->updateLiveFeed(feedA, feedB, processor.isFocusB(), ratioA, ratioB);

    // Keep the header label in sync: it reacts both to the (async-restored)
    // preset name and to live edits flipping the "modified" flag.
    updatePresetLabel();

    // F1..F12 bank fallback: poll the physical key state here too, but ONLY while JASS is the
    // foreground app (so F-keys never fire for another program). This covers the cases keyStateChanged
    // can't — a MODULES call-out or a combo dropdown owns focus (its own top-level window), so key
    // events don't reach the editor. Shared fKeyDown[] state means no double-trigger with keyStateChanged;
    // it also re-arms a stuck "down" if a release event was ever missed.
    if (keyState.foreground())
        pollPresetHotkeys();
}

// Preset bank F1..F12 edge detection — shared by keyStateChanged (low-latency, fires the instant a
// key transitions while WE hold focus) and the GUI timer (fallback: catches presses when key events
// don't reach us — e.g. a MODULES call-out or a combo dropdown has focus). Both share fKeyDown[], so
// whichever observes the edge first handles it once; the other sees no new edge (no double-trigger).
// Edge detection on the physical key state is immune to auto-repeat. Single press = load; double = assign.
void SynthyEditor::pollPresetHotkeys()
{
    if (presetBank == nullptr) return;
    if (rack::SearchList::isOpen()) return;   // 7.10: no preset loads under a list being typed into
    const juce::uint32 now = juce::Time::getMillisecondCounter();
    constexpr juce::uint32 kDoublePressMs = 500;   // two presses within this window = "double press"
    for (int i = 0; i < 12; ++i)
    {
        const bool phys = keyState.isDown (juce::KeyPress::F1Key + i);
        if (phys && ! fKeyDown[i])                 // press edge
        {
            fKeyDown[i] = true;
            if (now - fKeyLastPressMs[i] <= kDoublePressMs)
            {
                fKeyLastPressMs[i] = 0;            // consume, so a third press starts fresh
                assignPresetSlot (i);             // second quick press => assign dialog
            }
            else
            {
                fKeyLastPressMs[i] = now;
                if (presetBank->isAssigned (i))   // first press => load (empty slot: nothing)
                    triggerPresetSlot (i);
            }
        }
        else if (! phys && fKeyDown[i])            // release edge
        {
            fKeyDown[i] = false;
        }
    }
}

bool SynthyEditor::keyStateChanged (bool /*isKeyDown*/)
{
    pollPresetHotkeys();       // we have focus here → lowest-latency path
    updateComputerKeys(true);  // start/stop notes for the note keys (focus implied by the event)
    // Keys 1 / 2 / 3 released: re-armed at once, so a quick tap-tap counts as a double press (the
    // 30 Hz timer alone could miss a short gap). The timer stays as the fallback.
    if (splitKeyDown && ! keyState.isDown ('3')) splitKeyDown = false;
    if (holdKeyDown && ! keyState.isDown (juce::KeyPress::returnKey)) holdKeyDown = false;
    if (spaceKeyDown && ! keyState.isDown (juce::KeyPress::spaceKey)) spaceKeyDown = false;
    for (int i = 0; i < 2; ++i)
        if (layerKeyDown[i] && ! keyState.isDown ('1' + i))
            layerKeyDown[i] = false;
    return false;              // observe only; let the event propagate normally
}

// A loaded-and-untouched preset shows its name; once any parameter changes
// (and until the user saves) it's an unsaved working state → "Current State".
void SynthyEditor::updatePresetLabel()
{
    auto text = processor.isPresetModified()
                  ? juce::String("Current State")
                  : ("Preset: " + processor.getCurrentPresetName());
    if (text != shownLabel)
    {
        shownLabel = text;
        presetNameLabel.setText(text, juce::dontSendNotification);
    }
}

void SynthyEditor::setPresetName(const juce::String& name)
{
    processor.setCurrentPresetName(name);   // keep the processor (LiveState) in sync
    updatePresetLabel();
}

// Shared SAVE path: the SAVE dialog and the control channel's preset.save (Story 19.1).
// Returns "" or why the file could not be written (then nothing is marked saved).
juce::String SynthyEditor::savePresetFile(const juce::File& f)
{
    if (! PresetIO::saveToFile(processor.getAPVTS(), f, f.getFileNameWithoutExtension()))
        return "could not write " + f.getFullPathName();
    processor.markPresetClean();   // current state now matches the saved file
    setPresetName(f.getFileNameWithoutExtension());
    return {};
}

// Standalone title strip: "JUCE" plus the control channel's tag (19.1) - the only UI it has.
void SynthyEditor::updateStandaloneTitle()
{
    auto* dw = standaloneWin.getComponent();
    if (dw == nullptr)
        return;
    // 22.20: right of KEYS, the keyboards connected now with their layer (maintainer 2026-12-13);
    // rebuilt only when the KEYS rows change (plugged, unplugged, row edited).
    if (const int rev = processor.getKeyboardsRevision(); rev != titleKeyboardsRevision)
    {
        titleKeyboardsRevision = rev;
        juce::StringArray parts;
        for (const auto& k : processor.getKeyboards())
            if (k.enabled)
                parts.add (k.name + " (" + (k.layer == SynthyProcessor::kPinA ? juce::String ("A")
                                            : k.layer == SynthyProcessor::kPinB ? juce::String ("B")
                                                                                : juce::String ("A/B")) + ")");   // follows the selection
        titleKeyboards = parts.joinIntoString (juce::String::fromUTF8 ("  \xc2\xb7  "));
    }
    const auto juceTitle = "JUCE" + processor.controlTitleSuffix();
    const auto title = titleKeyboards.isEmpty() ? juceTitle : titleKeyboards + "     |     " + juceTitle;
    if (dw->getName() != title)
        dw->setName (title);
}

// The header's RESET (also the control channel's app.reset, Story 19.1).
void SynthyEditor::resetAll()
{
    processor.resetToDefault(); setPresetName("Init");
    if (rackBody) rackBody->resetAllModules();
    processor.markPresetClean();
    processor.clearControllerSelection();   // 22.5: like a preset load
    syncControllerMark();
}

// 21.13: with B alone lit, LOAD loads only the sound into B - the button says so (text, B's tint,
// tooltip). Called from the constructor, the focus watch (timerCallback) and a language change.
void SynthyEditor::updateLoadButton()
{
    loadBtnFocus = processor.getLayerFocus();
    if (loadBtnFocus == 1)
    {
        loadBtn.setButtonText("LOAD B");
        loadBtn.setColour(juce::TextButton::buttonColourId, rack::kLayerBColour);
        loadBtn.setTooltip(currentLang == "DE"
            ? juce::String::fromUTF8("L\xc3\xa4" "dt den Klang des Presets in Layer B - Beat, Tempo und MASTER bleiben. F\xc3\xbcr das ganze Preset A w\xc3\xa4hlen.")
            : juce::String("Loads the preset's sound into layer B - beat, tempo and MASTER stay. Select A to load the whole preset."));
    }
    else
    {
        loadBtn.setButtonText("LOAD");
        loadBtn.removeColour(juce::TextButton::buttonColourId);
        loadBtn.setTooltip({});
    }
}

// Shared LOAD path: used by the LOAD button and by the preset-bank F-keys. Loads a .jass file,
// fails loudly on a bad file, keeps the header label in sync, reflects the loaded layout, and
// surfaces a format migration. (Was inline in loadBtn.onClick; extracted for reuse.)
SynthyEditor::PresetLoadOutcome SynthyEditor::loadPresetFile(const juce::File& f,
                                                              std::optional<PresetIO::LoadScope> forcedScope, bool quiet)
{
    // AD-16 (21.6, revised 2026-11-23): B alone lit loads the file's sound into B; otherwise the
    // file decides — a two-layer preset loads whole with its own selection, a single-layer one
    // reaches the instrument and A and keeps B (PresetIO::loadPreset). The control channel may
    // name the scope itself (19.1) and loads `quiet`: errors come back as text, no dialog opens.
    const int focus = processor.getLayerFocus();
    const auto scope = forcedScope.has_value() ? *forcedScope
                     : focus == 1 ? PresetIO::LoadScope::IntoLayerB
                     : focus == 2 ? PresetIO::LoadScope::Whole
                                  : PresetIO::LoadScope::KeepLayerB;
    loadNotice.dismiss();   // 21.13: a new load replaces the previous notice
    const double tempoBefore = processor.getAPVTS().getRawParameterValue(Parameters::ID::syncTempo)->load();
    const auto res = PresetIO::loadPreset(processor.getAPVTS(), f, scope);
    PresetLoadOutcome out;
    out.ok = res.ok;
    out.migrated = res.migrated;
    // Only a file that is really too OLD gets the "load it with A once" advice; a corrupt or
    // foreign file falls through to the loud generic error below (review 2026-11-18).
    if (! res.ok && scope == PresetIO::LoadScope::IntoLayerB && res.fileVersion > 0 && res.fileVersion < 10)
    {
        out.error = "'" + f.getFileNameWithoutExtension() + "' is in an older format: load it with A once and save it, then load it into B";
        if (quiet) return out;
        Dialogs::message ("preset.load.old-into-b", juce::MessageBoxIconType::WarningIcon,
            currentLang == "DE" ? "In Layer B laden" : "Load into layer B",
            currentLang == "DE"
                ? juce::String::fromUTF8 ("\xe2\x80\x9e") + f.getFileNameWithoutExtension() + juce::String::fromUTF8 ("\xe2\x80\x9c")
                      + " ist in einem alten Format. Einmal mit A laden und speichern, dann in B laden."
                : "\"" + f.getFileNameWithoutExtension() + "\" is in an older format. Load it with A once and save it, then load it into B.");
        return out;
    }
    if (res.ok && scope == PresetIO::LoadScope::IntoLayerB)
    {
        // Only layer B changed: the instrument keeps its name and its clean baseline, the rack shows
        // what B now uses. The header then reads "Current State" — the state is no file any more.
        processor.requestGlobalLfoRearm();
        processor.markLayerBClean();   // B's ↺ / double-click now return to THIS sound (review)
        if (rackBody) rackBody->revealAfterLayerLoad();
        processor.clearControllerSelection();   // 22.5: a loaded sound starts with nothing selected
        syncControllerMark();
        // 21.13: say what the file would have brought and B did not take (beat / tempo).
        // In a DAW the host's tempo rules - a file's tempo is never 'left out' there (review 2026-12-15).
        auto left = PresetIO::leftOutByLayerLoad(juce::JSON::parse(f), tempoBefore);
        if (processor.isHostedByDaw())
            left.tempo = false;
        if (left.any())
        {
            const bool de = currentLang == "DE";
            const juce::String what = left.beat && left.tempo ? "beat / tempo" : left.beat ? "beat" : "tempo";
            const juce::String whatDe = left.beat && left.tempo ? "Beat / Tempo" : left.beat ? "Beat" : "Tempo";
            out.info = "loaded into B: sound only - " + what + " not taken; use scope whole to load the whole preset";
            loadNotice.show(de ? juce::String::fromUTF8("In B geladen: nur der Klang - ") + whatDe
                                     + juce::String::fromUTF8(" nicht \xc3\xbc" "bernommen. F\xc3\xbcr das ganze Preset A w\xc3\xa4hlen und laden.")
                               : "Loaded into B: sound only - " + what + " not taken. Select A to load the whole preset.");
        }
        return out;
    }
    if (! res.ok)
    {
        out.error = "'" + f.getFileNameWithoutExtension() + "' could not be loaded (corrupt or not a JASS preset)";
        if (quiet) return out;
        // Fail LOUDLY — a corrupt / non-JASS / missing file must not silently reset to defaults.
        Dialogs::message ("preset.load.failed", juce::MessageBoxIconType::WarningIcon,
            currentLang == "DE" ? "Laden fehlgeschlagen" : "Load failed",
            (currentLang == "DE"
                ? juce::String::fromUTF8 ("\xe2\x80\x9e") + f.getFileNameWithoutExtension()
                      + juce::String::fromUTF8 ("\xe2\x80\x9c konnte nicht geladen werden (defekt oder kein JASS-Preset).")
                : "\"" + f.getFileNameWithoutExtension()
                      + "\" could not be loaded (corrupt or not a JASS preset)."));
        return out;
    }

    loadedFormatVersion = res.migrated ? PresetIO::kFormatVersion : res.fileVersion;
    setPresetName(f.getFileNameWithoutExtension());
    processor.requestGlobalLfoRearm();   // 20.1: a global One-Shot sweeps once from the load
    if (rackBody) rackBody->reloadLayoutFromState (/*presetLoad*/ true);
                                                       // reflect the loaded layout (Story 4.3) and
                                                       // show exactly the patch: modules the preset
                                                       // leaves off are hidden, hidden modules are
                                                       // forced off (enforceHiddenDisabled).
    processor.markPresetClean();   // snapshot the SETTLED state AFTER layout enforcement, so a
                                   // freshly loaded preset reads as clean (not "Current State").

    // The STEP SEQ latch is restored by PresetIO from the patch's own "StepSeq.LatchRoot" (15.5),
    // so a sequencer patch starts on the note it was saved on — nothing to do here.

    // A loaded preset must never sit in figure-writing mode: the cursor is state about the PREVIOUS
    // patch (armed by touching a step knob, 15.4 AC7), and the freshly loaded figure is exactly what
    // the next played key would overwrite.
    stepSeqPort.view.stopCursor();
    percPort.view.stopRing();   // 16.6: PERC's writing ring, likewise
    // ...and PERC's STOP latch is a hand on the PREVIOUS patch's transport, like the cursor: a
    // loaded preset plays its pattern (maintainer 2026-11-29: "beim Laden eines Presets wird ein
    // gesetztes Stopp nicht zurückgesetzt"). Releasing it starts PERC on step 1.
    processor.holdPerc(false);
    // A+B: a loaded sound starts from the automatic frame pick, not from an A | B choice made for
    // the previous one (review decision 2026-11-24).
    if (rackBody != nullptr)
        rackBody->clearLayerPicks();
    // 22.5: nothing is selected after a preset load — the controller knobs are back on their fixed
    // fallback until a module is touched or knob 8 picks one.
    processor.clearControllerSelection();
    syncControllerMark();

    if (res.migrated && ! quiet)
    {
        // Surface the conversion (AC6): the user should know a format upgrade happened
        // and that the original was backed up.
        Dialogs::message ("preset.load.migrated", juce::MessageBoxIconType::InfoIcon,
            currentLang == "DE" ? "Preset migriert" : "Preset migrated",
            (currentLang == "DE"
                ? "Von Format v" + juce::String(res.fileVersion) + " auf v"
                      + juce::String(PresetIO::kFormatVersion)
                      + " aktualisiert.\nEine Sicherung liegt im Ordner PresetsBackup."
                : "Upgraded from format v" + juce::String(res.fileVersion) + " to v"
                      + juce::String(PresetIO::kFormatVersion)
                      + ".\nA backup was saved to the PresetsBackup folder."));
    }
    return out;
}

// STEP SEQ's LOAD MIDI / SAVE MIDI (story 15.8): the choosers behind the module's own header
// buttons. Each module's pair opens where that pair last picked a file (the MIDI folder in AppData the first
// time): passing no folder left it to Windows, whose memory is one per application - after a
// wavetable or a sample the MIDI dialog opened in that folder (maintainer 2026-12-27).
// Shift + click is the way back to the MIDI folder; Shift + reset of the module forgets the folder.
namespace
{
    constexpr const char* kSeqMidiKey  = PresetIO::kStepSeqMidiChooserKey;
    constexpr const char* kPercMidiKey = PresetIO::kPercMidiChooserKey;
    juce::File midiStartFolder (const char* key)
    {
        const auto midi = PresetIO::midiFolder();   // beside Presets, Samples, Wavetables
        return PresetIO::chooserWantsDefault() ? midi : PresetIO::lastChooserFolder (key, midi);
    }
}
void SynthyEditor::chooseMidiImport(int lane)
{
    auto flags = juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles;
    juce::Component::SafePointer<SynthyEditor> self (this);
    presetChooser.ask ({ kSeqMidiKey, currentLang == "DE" ? "MIDI-Figur laden" : "Load MIDI figure", midiStartFolder (kSeqMidiKey), "*.mid;*.midi", flags }, [self, lane](juce::File picked)
    {
        if (self == nullptr) return;
        if (auto f = picked; f != juce::File{})
        {
            PresetIO::rememberChooserFolder (kSeqMidiKey, f.getParentDirectory());
            self->importMidiFigure(f, lane);
        }
    });
}

void SynthyEditor::chooseMidiExport(int lane)
{
    auto flags = juce::FileBrowserComponent::saveMode
               | juce::FileBrowserComponent::canSelectFiles
               | juce::FileBrowserComponent::warnAboutOverwriting;
    juce::Component::SafePointer<SynthyEditor> self (this);
    presetChooser.ask ({ kSeqMidiKey, currentLang == "DE" ? "Figur als MIDI speichern" : "Save figure as MIDI", midiStartFolder (kSeqMidiKey), "*.mid", flags }, [self, lane](juce::File picked)
    {
        if (self == nullptr) return;
        auto f = picked;
        if (f == juce::File{}) return;
        if (! f.hasFileExtension("mid;midi")) f = f.withFileExtension("mid");
        PresetIO::rememberChooserFolder (kSeqMidiKey, f.getParentDirectory());
        // Exports the FIGURE, not the patch: preset name and clean-state stay untouched —
        // writing a .mid does not make the .jass on disk any truer.
        if (! SeqMidiIO::exportFigure(self->processor.getAPVTS(), f, lane))
            Dialogs::message ("seq.midi.export.failed", juce::MessageBoxIconType::WarningIcon,
                self->currentLang == "DE" ? "MIDI-Export fehlgeschlagen" : "MIDI export failed",
                (self->currentLang == "DE"
                    ? juce::String::fromUTF8 ("Die Figur enth\xc3\xa4lt keine aktiven Steps oder die Datei ist nicht schreibbar.")
                    : juce::String("The figure has no active steps, or the file is not writable.")));
    });
}

// The import itself (story 15.8): the transcription becomes the running figure. Errors are as
// LOUD as the preset path's — a file that silently does nothing teaches the user the feature
// does not exist. Success is silent: the imported figure latches to its root and PLAYS.
void SynthyEditor::importMidiFigure(const juce::File& f, int lane)
{
    const auto res = SeqMidiIO::importFigure(processor.getAPVTS(), f, lane);
    if (res.error != SeqMidiIO::Error::none)
    {
        const bool de = currentLang == "DE";
        juce::String why;
        switch (res.error)
        {
            case SeqMidiIO::Error::smpteTime:
                why = de ? juce::String::fromUTF8 ("verwendet SMPTE-Zeitformat \xe2\x80\x93 nicht unterst\xc3\xbctzt.")
                         : juce::String::fromUTF8 ("uses SMPTE time format \xe2\x80\x93 not supported.");
                break;
            case SeqMidiIO::Error::noNotes:
                why = de ? juce::String::fromUTF8 ("enth\xc3\xa4lt keine Noten.")
                         : juce::String("contains no notes.");
                break;
            case SeqMidiIO::Error::notQuantized:
                why = de ? juce::String("liegt nicht auf einem 1/16-Raster (frei eingespieltes oder "
                                        "roh transkribiertes Material). Bitte in der DAW quantisieren "
                                        "oder einen geloopten Ausschnitt exportieren.")
                         : juce::String("is not on a 1/16 grid (freely played or raw transcription "
                                        "material). Please quantize it in the DAW, or export a looped "
                                        "section.");
                break;
            default:
                why = de ? juce::String("konnte nicht gelesen werden (keine MIDI-Datei?).")
                         : juce::String("could not be read (not a MIDI file?).");
                break;
        }
        Dialogs::message ("seq.midi.import.failed", juce::MessageBoxIconType::WarningIcon,
            de ? "MIDI-Import fehlgeschlagen" : "MIDI import failed",
            juce::String::fromUTF8 ("\xe2\x80\x9e") + f.getFileNameWithoutExtension() + juce::String::fromUTF8 ("\xe2\x80\x9c ") + why);
        return;
    }
    // Same hygiene as a preset load: an armed write cursor belongs to the figure that is gone.
    stepSeqPort.view.stopCursor();
}

// PERC's LOAD MIDI / SAVE MIDI (story 16.5): the same gesture as STEP SEQ's, the file a plain drum
// MIDI file. Only the grid travels; kit, lane NOTE / AMP / PAN and the rest of the patch stay.
void SynthyEditor::choosePercMidiImport()
{
    auto flags = juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles;
    juce::Component::SafePointer<SynthyEditor> self (this);
    presetChooser.ask ({ kPercMidiKey, currentLang == "DE" ? "MIDI-Beat laden" : "Load MIDI beat", midiStartFolder (kPercMidiKey), "*.mid;*.midi", flags }, [self](juce::File picked)
    {
        if (self == nullptr) return;
        if (auto f = picked; f != juce::File{})
        {
            PresetIO::rememberChooserFolder (kPercMidiKey, f.getParentDirectory());
            self->importPercMidi(f);
        }
    });
}

void SynthyEditor::choosePercMidiExport()
{
    auto flags = juce::FileBrowserComponent::saveMode
               | juce::FileBrowserComponent::canSelectFiles
               | juce::FileBrowserComponent::warnAboutOverwriting;
    juce::Component::SafePointer<SynthyEditor> self (this);
    presetChooser.ask ({ kPercMidiKey, currentLang == "DE" ? "Beat als MIDI speichern" : "Save beat as MIDI", midiStartFolder (kPercMidiKey), "*.mid", flags }, [self](juce::File picked)
    {
        if (self == nullptr) return;
        auto f = picked;
        if (f == juce::File{}) return;
        if (! f.hasFileExtension("mid;midi")) f = f.withFileExtension("mid");
        PresetIO::rememberChooserFolder (kPercMidiKey, f.getParentDirectory());
        // The beat, not the patch: preset name and clean state stay untouched (as 15.8's export).
        if (! SeqMidiIO::exportPerc(self->processor.getAPVTS(), f, self->processor.getRunningBpm()))
            Dialogs::message ("perc.midi.export.failed", juce::MessageBoxIconType::WarningIcon,
                self->currentLang == "DE" ? "MIDI-Export fehlgeschlagen" : "MIDI export failed",
                (self->currentLang == "DE"
                    ? juce::String::fromUTF8("Der Beat enth\xc3\xa4lt keine Schl\xc3\xa4ge oder die Datei ist nicht schreibbar.")
                    : juce::String("The beat has no hits, or the file is not writable.")));
    });
}

// The import: errors as loud as the preset path, and a failed load changes nothing. Success is
// silent - the beat plays - unless notes were skipped or bars cut; then one info box says which.
// No preset-loading bracket (it kills every voice): held chords, the running STEP SEQ figure and a
// running PERC carry on; PERC keeps its position, wrapped into the new LEN.
void SynthyEditor::importPercMidi(const juce::File& f)
{
    const bool de = currentLang == "DE";
    auto& params = processor.getAPVTS();
    const auto res = SeqMidiIO::readPerc(f, SeqMidiIO::percLaneNotes(params));
    // At most eight names: a song file without channel 10 would list every melodic note.
    auto noteList = [&res, de]
    {
        constexpr int kShown = 8;
        juce::StringArray names;
        for (int i = 0; i < juce::jmin(kShown, res.skippedNotes.size()); ++i)
            names.add(SeqMidiIO::drumNoteName(res.skippedNotes[i]));
        auto text = names.joinIntoString(", ");
        if (const int more = res.skippedNotes.size() - kShown; more > 0)
            text << (de ? " und " : " and ") << more << (de ? " weitere" : " more");
        return text;
    };
    const juce::String fileName = juce::String::fromUTF8("\xe2\x80\x9e") + f.getFileNameWithoutExtension()
                                + juce::String::fromUTF8("\xe2\x80\x9c ");
    if (res.error != SeqMidiIO::Error::none)
    {
        juce::String why;
        switch (res.error)
        {
            case SeqMidiIO::Error::smpteTime:
                why = de ? juce::String::fromUTF8("verwendet SMPTE-Zeitformat \xe2\x80\x93 nicht unterst\xc3\xbctzt.")
                         : juce::String::fromUTF8("uses SMPTE time format \xe2\x80\x93 not supported.");
                break;
            case SeqMidiIO::Error::noNotes:
                why = de ? juce::String::fromUTF8("enth\xc3\xa4lt keine Noten.")
                         : juce::String("contains no notes.");
                break;
            case SeqMidiIO::Error::noLaneNotes:
                why = de ? juce::String::fromUTF8("hat keine Note, die eine PERC-Spur spielt (") + noteList()
                               + juce::String::fromUTF8("). Stelle die NOTE einer Spur auf eine davon und lade noch einmal.")
                         : juce::String("has no note a PERC lane plays (") + noteList()
                               + "). Set a lane's NOTE to one of them and load again.";
                break;
            case SeqMidiIO::Error::notQuantized:
                why = de ? juce::String::fromUTF8("liegt weder auf einem 1/16- noch auf einem 1/8T-Raster (frei eingespielt "
                                                  "oder roh transkribiert). Bitte in der DAW quantisieren und noch einmal laden.")
                         : juce::String("is on neither a 1/16 nor a 1/8T grid (played freely or transcribed raw). "
                                        "Please quantise it in the DAW and load it again.");
                break;
            default:
                why = de ? juce::String("konnte nicht gelesen werden (keine MIDI-Datei?).")
                         : juce::String("could not be read (not a MIDI file?).");
                break;
        }
        Dialogs::message ("perc.midi.import.failed", juce::MessageBoxIconType::WarningIcon,
            de ? "MIDI-Import fehlgeschlagen" : "MIDI import failed",
            fileName + why);
        return;
    }
    processor.setPercRecording(false);   // a take must not overdub into the loaded beat
    percPort.view.stopRing();                      // 16.6: the ring belongs to the beat that is gone
    SeqMidiIO::applyPerc(params, res);   // grid, LEN, SYNC, PERC on
    processor.holdPerc(false);           // a set STOP is released: the loaded beat plays

    juce::StringArray notes;
    if (! res.skippedNotes.isEmpty())
        notes.add(de ? juce::String(res.skippedNotes.size())
                           + juce::String::fromUTF8(" Noten ohne Spur \xc3\xbc" "bersprungen: ") + noteList()
                           + juce::String::fromUTF8(". Um sie zu laden: die NOTE einer Spur auf diese Trommel stellen und noch einmal laden.")
                     : juce::String(res.skippedNotes.size()) + " notes without a lane skipped: " + noteList()
                           + ". To load them, set a lane's NOTE to that drum and load again.");
    if (res.cut())
        notes.add(de ? juce::String::fromUTF8("L\xc3\xa4nger als 768 Steps: die ersten ") + juce::String(res.barsLoaded)
                           + " von " + juce::String(res.barsInFile) + " Takten geladen."
                     : "Longer than 768 steps: the first " + juce::String(res.barsLoaded) + " of "
                           + juce::String(res.barsInFile) + " bars loaded.");
    if (! notes.isEmpty())
        Dialogs::message ("perc.midi.import.notes", juce::MessageBoxIconType::InfoIcon,
            de ? "MIDI-Beat geladen" : "MIDI beat loaded",
            fileName + "\n\n" + notes.joinIntoString("\n\n"));
}

// Remove every F-key assignment of this preset name — the bank stores names and re-resolves them
// at trigger time, so a renamed or deleted file leaves a slot that can only ever error. Called by
// the DELETE flow and by triggerPresetSlot when the resolve fails (maintainer 2026-08-18).
void SynthyEditor::clearBankSlotsFor(const juce::String& name)
{
    bool changed = false;
    for (size_t i = 0; i < presetSlots.size(); ++i)
        if (presetSlots[i] == name)
        {
            presetSlots[i] = {};
            if (presetBank) presetBank->setAssignment((int) i, {});
            changed = true;
        }
    if (changed)
        PresetIO::savePresetBanks(presetSlots);
}

// Preset quick-access bank: load the preset assigned to a slot (F-key tap / single click).
void SynthyEditor::triggerPresetSlot(int slot)
{
    if (slot < 0 || slot >= (int) presetSlots.size()) return;
    const auto name = presetSlots[(size_t) slot];
    if (name.isEmpty()) return;   // empty slot => nothing to load
    const auto f = PresetIO::presetsFolder().getChildFile(name + ".jass");
    if (! f.existsAsFile())
    {
        // The file behind this slot is gone (renamed or deleted on disk). Say so, then CLEAR the
        // assignment — pressing the key again must not repeat the error (maintainer 2026-08-18).
        Dialogs::message ("preset.slot.missing", juce::MessageBoxIconType::InfoIcon,
            currentLang == "DE" ? "Preset fehlt" : "Preset missing",
            (currentLang == "DE"
                ? juce::String::fromUTF8 ("\xe2\x80\x9e") + name + juce::String::fromUTF8 ("\xe2\x80\x9c gibt es nicht mehr \xe2\x80\x94 die Belegung von F")
                      + juce::String(slot + 1) + " wird entfernt."
                : "\"" + name + juce::String::fromUTF8 ("\" no longer exists \xe2\x80\x94 clearing the F")
                      + juce::String(slot + 1) + " assignment."));
        clearBankSlotsFor(name);
        return;
    }
    loadPresetFile(f);
}

// Preset quick-access bank: restore the FACTORY default (the four demo presets on F1..F4, rest
// empty), invoked by RESET. Updates the display, the in-memory slots, and the persisted global file.
void SynthyEditor::resetPresetBank()
{
    presetSlots = PresetIO::defaultPresetBank();
    PresetIO::savePresetBanks(presetSlots);
    if (presetBank) presetBank->setAllAssignments(presetSlots);
}

// Preset quick-access bank: open the assign dialog for a slot (double-click / long-hold). The
// chosen preset name is stored in the slot, persisted globally, and shown on the button.
void SynthyEditor::assignPresetSlot(int slot)
{
    if (slot < 0 || slot >= (int) presetSlots.size()) return;
    auto chooserFlags = juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles;
    juce::Component::SafePointer<SynthyEditor> self (this);
    presetChooser.ask ({ "preset.assign", (currentLang == "DE" ? "Preset auf F" : "Assign preset to F") + juce::String(slot + 1), PresetIO::presetsFolder(), "*.jass", chooserFlags }, [this, self, slot](juce::File picked)
    {
        if (self == nullptr) return;   // editor closed while the dialog was open (then `this` is valid below)
        auto f = picked;
        if (f == juce::File{}) return;
        const auto name = f.getFileNameWithoutExtension();

        // The bank stores only the NAME and re-resolves it inside the Presets folder at trigger time.
        // So a file picked from ELSEWHERE would silently resolve to a different (or missing) preset —
        // reject anything outside the Presets folder and say why.
        if (f.getParentDirectory() != PresetIO::presetsFolder())
        {
            Dialogs::message ("preset.assign.outside-folder", juce::MessageBoxIconType::InfoIcon,
                currentLang == "DE" ? "Ordner" : "Folder",
                (currentLang == "DE"
                    ? juce::String::fromUTF8 ("Bitte ein Preset aus dem Presets-Ordner w\xc3\xa4hlen.")
                    : juce::String("Please choose a preset from the Presets folder.")));
            return;
        }

        // No duplicate assignments: the same preset must not sit on two keys. If it is already
        // on another slot, reject (keep everything as-is) and say where it lives.
        for (int other = 0; other < (int) presetSlots.size(); ++other)
            if (other != slot && presetSlots[(size_t) other] == name)
            {
                Dialogs::message ("preset.assign.duplicate", juce::MessageBoxIconType::InfoIcon,
                    currentLang == "DE" ? "Bereits belegt" : "Already assigned",
                    (currentLang == "DE"
                        ? juce::String::fromUTF8 ("\xe2\x80\x9e") + name + juce::String::fromUTF8 ("\xe2\x80\x9c liegt bereits auf F") + juce::String(other + 1)
                              + ".\nBitte diese Taste zuerst neu belegen."
                        : "\"" + name + "\" is already on F" + juce::String(other + 1)
                              + ".\nReassign that key first."));
                return;
            }

        presetSlots[(size_t) slot] = name;
        PresetIO::savePresetBanks(presetSlots);
        if (presetBank) presetBank->setAssignment(slot, name);
    });
}

// Computer-key → note map for a German (QWERTZ) keyboard: HOME row = white keys, TOP row = black
// keys, spanning the full width from 'a' up to the 'ä'/'#' keys (~2.5 octaves). Playing is detected
// via KeyPress::isKeyCurrentlyDown → VkKeyScan (Windows), which resolves each character to the
// physical key for the ACTIVE layout, so the umlaut keys (ö/ä) register. Octave = Up/Down.
void SynthyEditor::buildComputerKeyMap()
{
    // Letters use CHARACTERS — JUCE resolves them to the active layout via VkKeyScan. The keys
    // PAST the letter block are addressed by their raw virtual-key CODE (physical key) instead of
    // the layout character (ö/ä/#/+), so they don't depend on the German character assignment.
    // 0x10000 == JUCE's Windows extendedKeyModifier: it tells isCurrentlyDown "the low bits are a
    // raw VK, don't run VkKeyScan". (Non-Windows falls back to the character.)
    struct KM { int code; int offsetFromC; };
   #if JUCE_WINDOWS
    constexpr int E = 0x10000;
    const int keyOe = E | 0xC0, keyAe = E | 0xDE, keyHash = E | 0xBF, keyPlus = E | 0xBB;   // VK_OEM_3/7/2/PLUS
   #else
    const int keyOe = L'ö', keyAe = L'ä', keyHash = '#', keyPlus = '+';
   #endif
    const KM whites[] = { {'a',0},{'s',2},{'d',4},{'f',5},{'g',7},{'h',9},{'j',11},
                          {'k',12},{'l',14},{keyOe,16},{keyAe,17},{keyHash,19} };   // C D E F G A B C D E F G
    const KM blacks[] = { {'w',1},{'e',3},{'t',6},{'z',8},{'u',10},{'o',13},{'p',15},{keyPlus,18} };   // C# D# F# G# A# C# D# F#
    computerKeys.clear();
    computerKeys.reserve(std::size(whites) + std::size(blacks));
    for (const auto& k : whites) computerKeys.push_back({ juce::KeyPress(k.code, juce::ModifierKeys(), 0), k.offsetFromC, -1 });
    for (const auto& k : blacks) computerKeys.push_back({ juce::KeyPress(k.code, juce::ModifierKeys(), 0), k.offsetFromC, -1 });
}

// Reconcile the physical key state with what is sounding. The note is resolved ONCE, at press time,
// and remembered per key — that is the whole point: the octave may move underneath a held key and
// its note-off still lands on the note that was actually started. (JUCE's own implementation keys
// its state by note number and cannot do this, which is why we do not use its key mappings.)
//
// allowNoteOn=false is the timer's safety sweep: releases only. Starting notes requires a real key
// event (i.e. focus), otherwise typing in another application would play JASS.
void SynthyEditor::updateComputerKeys(bool allowNoteOn)
{
    if (keyboard == nullptr)
        return;
    if (rack::SearchList::isOpen())   // 7.10: letters typed into a list are text, not notes
        allowNoteOn = false;
    const int ch = keyboard->getMidiChannel();
    // A note key must NOT care about modifiers. KeyPress::isCurrentlyDown() also compares them
    // against the KeyPress's own (none, here), so holding SHIFT made every note key read as
    // released â and the sweep below then cut the sound. Which is exactly what SHIFT is for while
    // playing: fine-dragging a knob (user report 2026-08-10, "damit hÃ¶rt abrupt das Spiel auf").
    // The static form asks only about the physical key, with the same layout resolution.
    //
    // Typing into a value box must not play either: this handler hangs off the EDITOR, so key
    // events bubble up to it even while a TextEditor has focus. Note-ONs are suppressed there â
    // releases are not, or a note started before the click would hang.
    const bool typing = dynamic_cast<juce::TextEditor*> (juce::Component::getCurrentlyFocusedComponent()) != nullptr;
    for (auto& k : computerKeys)
    {
        const bool down = keyState.isDown (k.key.getKeyCode());
        if (down && k.sounding < 0)
        {
            if (! allowNoteOn || ! keyboardPlayable || typing)
                continue;
            k.sounding = juce::jlimit(0, 127, 12 * kbBaseOctave + k.offsetFromC);
            processor.getKeyboardState().noteOn(ch, k.sounding, 1.0f);
        }
        else if (! down && k.sounding >= 0)
        {
            processor.getKeyboardState().noteOff(ch, k.sounding, 0.0f);
            k.sounding = -1;
        }
    }
}

// Move every SOUNDING computer-key note to the current octave (called when Up/Down shifts it while
// keys are held). It is a re-trigger, not a glide: the new note starts a fresh envelope, which is
// what makes the switch audible. Keys that are not sounding are untouched — they pick up the new
// octave at their next press, like always.
void SynthyEditor::retuneSoundingComputerKeys()
{
    if (keyboard == nullptr)
        return;
    const int ch = keyboard->getMidiChannel();
    for (auto& k : computerKeys)
    {
        if (k.sounding < 0)
            continue;
        const int note = juce::jlimit(0, 127, 12 * kbBaseOctave + k.offsetFromC);
        if (note == k.sounding)
            continue;                       // clamped to the same note — leave it playing
        processor.getKeyboardState().noteOff(ch, k.sounding, 0.0f);
        processor.getKeyboardState().noteOn(ch, note, 1.0f);
        k.sounding = note;
    }
}

// Story 22.6: the controller's Record toggles step recording in the focused layer's STEP SEQ (A+B:
// A) — the cursor on step 1, or away; its Stop takes the cursor away too. The processor only counts
// the presses (the cursor is editor state); two Record presses inside one tick cancel out.
// 15.12: a keyboard pinned to the layer that is not on screen, and the function pads, bring that
// layer's STEP SEQ on screen first (StepSeqView::record) - 15.10's refusal is gone.
void SynthyEditor::applyTransportRequests()
{
    // 22.7: function pads first, one press at a time - each reads the state the one before left.
    // Pads of one tick act in the targets' order, not in the order they were pressed (22.26: PERC's
    // Record and STOP/PLAY inside one tick - Record first).
    for (int t = 0; t < ControllerProfiles::kPadTargets; ++t)
    {
        const int requests = processor.getFunctionPadRequests (t);
        int& seen = padRequestSeen[(size_t) t];
        if (seen >= 0)
            // At most 3 presses per tick: a burst beyond that is a bounce or a backlog, and a
            // module must never race through record / play / record unseen.
            for (int n = juce::jmin (requests - seen, 3); n > 0; --n)
                stepFunctionPad ((ControllerProfiles::PadTarget) t);
        seen = requests;
    }

    const int stops = processor.getTransportStops();
    const int records[2] { processor.getTransportRecordRequests (0), processor.getTransportRecordRequests (1) };
    if (transportStopSeen < 0 || transportRecordSeen[0] < 0)
    {
        transportStopSeen = stops;
        transportRecordSeen[0] = records[0];
        transportRecordSeen[1] = records[1];
        for (int l = 0; l < 2; ++l)
        {
            laneStopSeen[l]     = processor.getLaneStops (l);
            lanePlaySeen[l]     = processor.getLanePlays (l);
            pinnedRecordSeen[l] = processor.getPinnedRecordRequests (l);
        }
        return;
    }
    // 22.25: Stop and Play of a keyboard pinned to a layer - that lane only. The processor stopped
    // the figure already; here its write ring ends (the other lane's stays) and Play finds the root.
    for (int l = 0; l < 2; ++l)
    {
        if (const int n = processor.getLaneStops (l); n != laneStopSeen[l])
        {
            laneStopSeen[l] = n;
            if (stepSeqPort.view.cursor() >= 0 && stepSeqPort.view.cursorLane() == l)
                stepSeqPort.view.stopCursor();
        }
        if (const int n = processor.getLanePlays (l); n != lanePlaySeen[l])
        {
            lanePlaySeen[l] = n;
            playSeqLane (l);
        }
    }
    if (stops != transportStopSeen)
    {
        transportStopSeen = stops;
        if (stepSeqPort.view.cursor() >= 0)
            stepSeqPort.view.stopCursor();
    }
    // 22.23: one counter per mark layer, A first (one cursor: B's press then acts on what A's left).
    // 22.25: ...and one per pinned keyboard's layer (pass 1), which stops its own lane only.
    for (int pass = 0; pass < 2; ++pass)
    for (int layer = 0; layer < 2; ++layer)
    {
        const bool pinned = pass == 1;
        int& seen = pinned ? pinnedRecordSeen[layer] : transportRecordSeen[layer];
        const int now = pinned ? processor.getPinnedRecordRequests (layer) : records[layer];
        if (now == seen)
            continue;
        const bool toggle = ((now - seen) & 1) != 0;
        seen = now;
        // 22.10 (maintainer 2026-11-28): Record acts on the MARKED module - PERC marked: live
        // recording; otherwise step recording in STEP SEQ. 22.23: the mark is the pressing
        // keyboard's layer's, and the lane that layer (STEP SEQ, another module or none marked);
        // PERC only while it is that mark's ACTIVE module (a hidden PERC never records). Never both.
        const auto sel = processor.getControllerSelection (layer);
        if (toggle && sel.valid && sel.active && sel.entryId == percPort.moduleId)
        {
            percPort.view.setRecording (! processor.isPercRecording());
            continue;
        }
        if (toggle)
        {
            const int lane = layer;
            if (stepSeqPort.view.cursor() >= 0 && stepSeqPort.view.cursorLane() == lane)
                stepSeqPort.view.stopCursor();
            else
            {
                // Recording starts from a standing transport (maintainer 2026-11-28: "muss auch
                // gleichzeitig stoppen"): what a Stop press does, minus its cursor removal - the
                // roots are remembered, so Play restarts the figure that was just written.
                // 22.25 (maintainer 2026-12-26): from a keyboard pinned to a layer only that layer's
                // figure stops - the other one and PERC run on, as with the function pad.
                if (pinned)
                    processor.stopSeqLatch (lane);
                else
                {
                    processor.stopSeqLatch();
                    processor.holdPerc (true);
                }
                // 15.12: a STEP SEQ that is not on screen or switched off is shown and switched on
                // first; a cursor in the other layer is handed over (StepSeqView::setCursor).
                stepSeqPort.view.record (lane);
                // Switching a STEP SEQ on takes two relayouts before its lane is armed: a key held
                // meanwhile (it played that layer's ARP) must not have started the figure (review).
                processor.stopSeqLatch (lane);
            }
        }
    }
}

// Story 22.7 / 22.26: one function-pad press. Each pad has one function (maintainer 2026-12-26,
// no cycle any more); what the press does is decided from the module's ACTUAL state - a change by
// mouse, keys or Shift + pads counts (ControllerProfiles::padAction). A Record pad toggles: a
// module that is hidden or off is shown and switched on and records (15.12; PERC since 22.26), the
// second press ends the recording and the module plays. PERC's STOP/PLAY pad is its transport -
// with one keyboard per layer no transport button reaches the drums (22.25). A STEP SEQ pad acts
// on its own layer only; one recording at a time stays (the ports' writingStarted, see
// serveModulePorts, ends the other).
void SynthyEditor::stepFunctionPad(ControllerProfiles::PadTarget target)
{
    using CP = ControllerProfiles;
    const auto action = CP::padAction(target, processor.getFunctionPadState(target));
    if (action == CP::PadAction::None)
        return;
    const int lane = CP::padSeqLane(target);
    if (lane < 0)   // PERC's two pads
    {
        if      (action == CP::PadAction::Record) percPort.view.record();   // on, on screen, the pattern runs (22.10)
        else if (action == CP::PadAction::Play)   percPort.view.play();     // on, on screen; a recording ends, PERC runs on
        else                                      processor.holdPerc(true); // the STOP latch
        return;
    }
    if (action == CP::PadAction::Record)
    {
        processor.stopSeqLatch(lane);   // the figure stops for its recording; its root stays remembered
        stepSeqPort.view.record (lane);                // step recording from step 1, its STEP SEQ on screen (15.12)
        processor.stopSeqLatch(lane);   // ...and nothing a held key latched while it was switched on (review)
    }
    else if (action == CP::PadAction::Play)
        playSeqLane (lane);             // the recording ends and the figure plays what was written
}

// The root it runs on, else the one it stopped on, else the one the keys were written against - so
// it plays what was entered, also a figure that never ran. A STEP SEQ that is off plays nothing.
void SynthyEditor::playSeqLane (int lane)
{
    if (! stepSeqPort.view.isOn (lane))
        return;
    const int root = ControllerProfiles::seqPlayRoot (processor.getSeqLatchRoot (lane), processor.getSeqResumeRoot (lane),
                                                      stepSeqPort.view.pitchReference (lane));
    stepSeqPort.view.setCursor (lane, -1);
    if (! processor.isSeqLatched (lane))
        processor.resumeSeqLatch (lane, root);   // back in at once, on the drums' grid
}

// MidiKeyboardState calls this on the AUDIO thread for hardware MIDI (the state is pumped from
// processBlock), so nothing is written here — the note is parked and the 30 Hz timer picks it up on
// the message thread. Our own preview channel and the HOLD drone are not played notes.
void SynthyEditor::handleNoteOn(juce::MidiKeyboardState*, int midiChannel, int midiNote, float)
{
    if (! stepSeqPort.view.isArmed())
        return;
    if (midiChannel == SynthyProcessor::kAuditionChannel || midiChannel == SynthyProcessor::kAuditionChannelB
        || midiChannel == SynthyProcessor::kDroneChannel)
        return;
    // 22.20: a pinned keyboard's key is marked - the timer writes it into its own layer's figure only.
    const int pin = processor.pinOfChannel (midiChannel);
    stepSeqPort.view.noteParked (midiNote, pin == SynthyProcessor::kPinB ? 1 : pin == SynthyProcessor::kPinA ? 0 : -1);
}

void SynthyEditor::handleNoteOff(juce::MidiKeyboardState*, int, int, float) {}

// Note-off everything we started (KEYBOARD module switched off, focus lost, …). Only our own
// notes — external MIDI hardware and the ch.16 HOLD drone are untouched.
void SynthyEditor::releaseComputerKeys()
{
    if (keyboard == nullptr)
        return;
    const int ch = keyboard->getMidiChannel();
    for (auto& k : computerKeys)
        if (k.sounding >= 0)
        {
            processor.getKeyboardState().noteOff(ch, k.sounding, 0.0f);
            k.sounding = -1;
        }
}

// SPLIT (maintainer 2026-11-23, replaces the MODE knob): a click (key 3) switches the split on or
// off. A quick double click (3, 3 within the system's double-click time) arms LEARN — the next
// played key (on-screen, computer keys or MIDI) becomes the split key, and the split stays on
// whatever the first click did. Any click while it waits cancels the learn and changes nothing else.
void SynthyEditor::pressSplitButton()
{
    const auto now = juce::Time::getMillisecondCounter();
    const bool learn = lastSplitPress != 0
                    && (int) (now - lastSplitPress) <= juce::MouseEvent::getDoubleClickTimeout();
    lastSplitPress = learn ? 0u : now;
    auto* m = processor.getAPVTS().getParameter (Parameters::ID::layerMode);
    const bool splitOn = m != nullptr && juce::roundToInt (m->convertFrom0to1 (m->getValue())) == 2;
    auto setSplit = [m] (bool on)
    {
        if (m == nullptr) return;
        m->beginChangeGesture();
        m->setValueNotifyingHost (m->convertTo0to1 (on ? 2.0f : 0.0f));
        m->endChangeGesture();
    };

    if (processor.isSplitLearnArmed())
    {
        processor.armSplitLearn (false);
        lastSplitPress = 0;   // a cancel never starts a double
    }
    else if (learn)
    {
        if (! splitOn) setSplit (true);
        processor.armSplitLearn (true);
    }
    else
        setSplit (! splitOn);
    syncSplitButton();
}

void SynthyEditor::syncSplitButton()
{
    if (keyboard == nullptr) return;
    const bool splitOn = processor.isSplitOn();
    keyboard->setSplitState (splitOn, processor.isSplitLearnArmed());
    // 22.19 / 22.20: HOLD has two sides with SPLIT or while a keyboard is pinned to a layer.
    keyboard->setHoldState (processor.hasTwoHoldSides() && ! processor.isHostedByDaw(), processor.isHoldLeftOn(), processor.isHoldOn());
    // 22.20: the keys of every keyboard light up (their carriers, standalone only); the drone's
    // never do. Hosted: channel 1 and the preview, as before.
    if (! keyboardChannelsSet && ! processor.isHostedByDaw())
    {
        keyboardChannelsSet = true;
        int mask = 1 | (1 << (SynthyProcessor::kAuditionChannel - 1));
        for (int s = 0; s < SynthyProcessor::kMaxDevices; ++s)
            mask |= 1 << (SynthyProcessor::kFirstCarrierChannel + s - 1);
        keyboard->setMidiChannelsToDisplay (mask);
    }
}

bool SynthyEditor::keyPressed(const juce::KeyPress& key)
{
    // LAYERS (21.6, maintainer 2026-11-16): keys 1 and 2 are the A and B buttons, key 3 the
    // keyboard's SPLIT button — a press is a click, a quick 1, 1 / 2, 2 / 3, 3 a double-click.
    // Auto-repeat while a key is held is ignored, or holding it would count as a double press.
    if (layerSelector != nullptr && ! key.getModifiers().isAnyModifierKeyDown())
    {
        const auto c = key.getTextCharacter();
        if (c == '1' || c == '2')
        {
            const int i = c == '1' ? 0 : 1;
            if (! layerKeyDown[i]) { layerKeyDown[i] = true; layerSelector->press (i == 0); }
            return true;
        }
        if (c == '3')
        {
            if (! splitKeyDown) { splitKeyDown = true; pressSplitButton(); }
            return true;
        }
    }
    const auto mods = key.getModifiers();
    // 15.9: while a figure is being written, ENTER belongs to the writing - it switches the
    // cursor's step on (Shift: accented) and moves on, SPACE's counterpart. Ranked before HOLD and
    // without HOLD's gates, so it works in a DAW and with KEYBOARD hidden, like SPACE's rest.
    // Matched on the key code (a KeyPress compare includes the modifiers and would miss Shift).
    // holdKeyDown is set on every ENTER taken here: holding ENTER past the figure's end stops
    // the writing, and the next auto-repeat must not then toggle HOLD.
    if (key.getKeyCode() == juce::KeyPress::returnKey
        && ! (mods.isCtrlDown() || mods.isAltDown() || mods.isCommandDown())
        && stepSeqPort.view.enter (mods.isShiftDown(), holdKeyDown))   // holdKeyDown: this is the held key's repeat (15.11)
    {
        holdKeyDown = true;
        return true;
    }
    // 16.6: PERC's writing ring takes ENTER the same way - a hit at full strength (Shift: a soft
    // one, 64) and on to the next step; holdKeyDown for the same auto-repeat reason.
    if (key.getKeyCode() == juce::KeyPress::returnKey
        && ! (mods.isCtrlDown() || mods.isAltDown() || mods.isCommandDown())
        && percPort.view.enter (mods.isShiftDown()))
    {
        holdKeyDown = true;
        return true;
    }
    // Story 22.17: Enter switches KEYBOARD's HOLD on and off, without reaching for the mouse
    // (maintainer 2026-12-10). Only where the switch is: standalone, KEYBOARD shown and on.
    // Auto-repeat while Enter is held is ignored, or holding it would flicker HOLD.
    // 22.18: with SPLIT on, Enter is the left side's HOLD (B) and Shift+Enter the right side's (A).
    // 22.20: so too while a keyboard is pinned to a layer, with or without SPLIT.
    if (key.getKeyCode() == juce::KeyPress::returnKey
        && ! (mods.isCtrlDown() || mods.isAltDown() || mods.isCommandDown())
        && ! processor.isHostedByDaw())
    {
        auto* f = keyboard != nullptr ? keyboard->getParentComponent() : nullptr;   // the keys' module frame
        const bool kbOn = processor.getAPVTS().getRawParameterValue (Parameters::ID::keyboardOn)->load() > 0.5f;
        if (f != nullptr && f->isVisible() && kbOn)
        {
            if (! holdKeyDown)
            {
                holdKeyDown = true;
                if (processor.hasTwoHoldSides() && ! mods.isShiftDown())
                    processor.setHoldLeft (! processor.isHoldLeftOn());
                else
                    processor.setHold (! processor.isHoldOn());
                syncSplitButton();
            }
            return true;
        }
    }
    // ESC closes an open help panel (Story 6.1) — fallback in case the panel lost focus.
    if (key == juce::KeyPress::escapeKey && helpPanel && helpPanel->isVisible())
    {
        helpPanel->setVisible(false);
        return true;
    }
    // While a figure is being written (15.4) the cursor's keys belong to STEP SEQ: ESC ends the
    // writing, LEFT / RIGHT move the cursor, BACKSPACE takes back, SPACE is a rest (StepSeqPort.h).
    // After the help panel's ESC above; a SPACE taken is remembered (16.6, see below).
    if (stepSeqPort.view.key (key, key == juce::KeyPress::spaceKey && spaceKeyDown))   // a held SPACE's repeat (15.11)
    {
        if (key == juce::KeyPress::spaceKey) spaceKeyDown = true;
        return true;
    }
    // 16.6: PERC's writing ring - ESC, the four arrows, BACKSPACE, SPACE (PercPort.h). Before the
    // octave keys (UP / DOWN move the ring between the lanes while it is set) and before every
    // other SPACE meaning. Cursor and ring exclude each other, so the order of the two is free.
    if (percPort.view.key (key))
    {
        if (key == juce::KeyPress::spaceKey) spaceKeyDown = true;   // a SPACE held on after the ring ends must not stop a latch or pluck
        return true;
    }
    // Up / Down arrows shift the computer-keyboard octave. (Moved off z/x — those are now note keys,
    // so the whole letter area from 'a' to the 'ä'/'#' keys is free for playing.)
    if (key == juce::KeyPress::upKey || key == juce::KeyPress::downKey)
    {
        int dir = (key == juce::KeyPress::upKey) ? 1 : -1;
        const int oct = juce::jlimit(1, 7, kbBaseOctave + dir);
        if (oct == kbBaseOctave)
            return true;                    // already at the end of the range — nothing to do
        kbBaseOctave = oct;
        // Shifting mid-play is a performance gesture, so held keys FOLLOW the octave: their note
        // moves with the switch instead of either dying (the pre-2026-08-09 behaviour) or sitting
        // stubbornly at the old pitch. Because we own the key→note bookkeeping, moving a note is
        // just note-off/note-on on OUR remembered note — no bitmask can fall out of sync, and
        // releasing the key later still lands on whatever note it is currently sounding.
        retuneSoundingComputerKeys();
        // A LATCHED step-sequencer figure has no held key left to retune, so the octave shift is
        // handed to its root directly — the pattern moves with the arrows like everything else.
        processor.transposeSeqLatch (dir * 12);
        // STEP SEQ's note read-outs are relative to this octave — re-text them (no value changed,
        // so nothing else would).
        if (rackBody != nullptr)
            rackBody->refreshNamedReadouts();
        return true;
    }
    // 16.6: a SPACE still held after its ring ended (ESC, a STEP SEQ knob touch ...) - its
    // auto-repeat must not then stop a latched figure, pluck the string or reach the host.
    if (key == juce::KeyPress::spaceKey && spaceKeyDown)
        return true;
    // In a DAW, SPACE is the host's transport (2026-10-20): a plugin window that happens to hold
    // the focus must not swallow it - and must not stop the latched figure or pluck the string
    // while the host keeps playing (maintainer, Bitwig: the bass track "hoert immer mal wieder
    // auf"). Writing a figure (above) still takes it as a rest: an explicit mode of this window.
    if (key == juce::KeyPress::spaceKey && processor.isHostedByDaw())
        return false;
    // SPACE stops a LATCHED figure. Since the pattern outlives the key that started it, something
    // has to end it — and the key that means "nothing" everywhere else is the obvious one. Ranked
    // between writing (above: SPACE is a rest) and the Karplus pluck (below), so it only claims the
    // key while there is actually a figure running.
    if (key == juce::KeyPress::spaceKey && processor.isSeqLatched())
    {
        processor.stopSeqLatch();
        return true;
    }
    // Spacebar re-plucks the Karplus string. Trigger the actual PLUCK button so it
    // visibly presses too (its onClick calls pluckString); fall back to the direct call.
    if (key == juce::KeyPress::spaceKey)
    {
        if (auto* f = rackBody ? rackBody->moduleById (karplusPort.moduleId) : nullptr)   // the id the module registered
            f->clickFirstAction();
        else
            processor.pluckString();
        return true;
    }
    // ESC closes the help panel. Handled HERE (not in the panel) so the panel never needs to
    // grab keyboard focus — opening help therefore never interrupts computer-keyboard playing.
    if (key == juce::KeyPress::escapeKey && helpPanel && helpPanel->isVisible())
    {
        helpPanel->setVisible(false);
        return true;
    }
    return false;
}

void SynthyEditor::paint(juce::Graphics& g)
{
    g.fillAll(juce::Colour(0xff1a1a2e));
    // The title ("J A S S" + subtitle) is drawn by the animated SpinningTitle3D child now.
}

// --- SpinningTitle3D: extruded, Y-rotating 3D wordmark (see PluginEditor.h) -----------------

void SpinningTitle3D::resized()
{
    rebuildGlyphPath();
}

void SpinningTitle3D::rebuildGlyphPath()
{
    glyphPath.clear();
    constexpr float band = 20.0f;   // subtitle strip along the bottom
    const float h = juce::jmax(12.0f, ((float) getHeight() - band) * 0.66f);
    juce::GlyphArrangement ga;
    ga.addLineOfText(juce::Font(juce::FontOptions(h, juce::Font::bold)), "J A S S", 0.0f, 0.0f);
    ga.createPath(glyphPath);
    const auto tb = glyphPath.getBounds();
    glyphPath.applyTransform(juce::AffineTransform::translation(-tb.getCentreX(), -tb.getCentreY()));
}

void SpinningTitle3D::paint(juce::Graphics& g)
{
    auto area    = getLocalBounds().toFloat();
    auto subArea = area.removeFromBottom(20.0f);

    if (! animate)
    {
        // Plain legacy 2D wordmark (animation disabled in settings).
        g.setColour(juce::Colour(0xff40c0ff));
        g.setFont(juce::FontOptions(26.0f, juce::Font::bold));
        g.drawText("J A S S", area.toNearestInt(), juce::Justification::centred);
    }
    else if (! glyphPath.isEmpty())
    {
        const float cx = area.getCentreX();
        const float cy = area.getCentreY();
        const float ct = std::cos(angle);
        const float st = std::sin(angle);

        // Extrusion slices, sorted far → near for the painter's algorithm. A slice at depth z0
        // has centre rotated-z = z0·cos(angle); larger = farther from the viewer → drawn first.
        std::array<float, (size_t) kLayers> z0s;
        for (int i = 0; i < kLayers; ++i)
            z0s[(size_t) i] = -kDepth * 0.5f + kDepth * (float) i / (float) (kLayers - 1);
        std::sort(z0s.begin(), z0s.end(), [ct](float a, float b) { return a * ct > b * ct; });

        const juce::Colour back  (0xff0b3a5e);   // deep blue (far side / wall base)
        const juce::Colour wall  (0xff2f6f96);   // muted blue (wall top) — kept CLEARLY darker than
        const juce::Colour front (0xff6fd3ff);   // the bright near face, so the front reads as ONE
        for (int k = 0; k < kLayers; ++k)         // crisp lit surface instead of a smeared stack.
        {
            const float z0 = z0s[(size_t) k];
            const float t  = (float) k / (float) (kLayers - 1);   // 0 = back, 1 = front
            juce::Path p = glyphPath;
            // Orthographic Y-rotation of a flat (z = z0) glyph reduces to an affine:
            //   x' = x·cos + z0·sin ,  y' = y   → x-scale by cos, x-shift by z0·sin.
            p.applyTransform(juce::AffineTransform::scale(ct, 1.0f)
                                 .translated(cx + z0 * st, cy));
            // The wall stays in the darker back→wall range; only the very front slice is the
            // bright face → the stirnfläche keeps a defined edge (no bright doubled outline).
            const bool isFront = (k == kLayers - 1);
            g.setColour(isFront ? front : back.interpolatedWith(wall, t));
            g.fillPath(p);
        }
    }

    g.setColour(juce::Colour(0xff8899aa));
    g.setFont(juce::FontOptions(13.0f));
    g.drawText("Just Another Simple Synthesizer  (v" + JASS::versionString() + ")",
               subArea.toNearestInt(), juce::Justification::centred);
}

// The editor carries one scale (AD-12, Story 7.9) that shrinks EVERY child — at 0.65 the panel's
// 14 pt body type renders at about 9 pt: help you need reading glasses for. The panel is a plain overlay, so it can simply cancel the transform and
// draw at true pixel size. Both helpers below exist so the two callers agree on the size the
// panel actually occupies on screen (kWidth is its UNSCALED width).
// Fill the panel and pick the geometry it is shown at. Text size stays at full magnification —
// readability is the whole point of opting out of the editor's scale. What varies is the shape:
// a long text (MOD MATRIX, KEYBOARD) is first given a WIDER panel, since fewer wrapped lines
// make it shorter and this design has width to spare. Whatever is still too tall for the window
// scrolls inside the panel, so nothing is ever cut off at the bottom.
void SynthyEditor::fitHelpContent(const juce::String& title, const juce::String& body)
{
    helpScale = (fitScale > 0.0) ? 1.0 / fitScale : 1.0;

    // Cap in the panel's OWN coordinates: it is drawn magnified by helpScale, so the window
    // height it may occupy has to be divided by that factor.
    const int availH    = juce::jmax(200, getHeight() - 8 - 80);   // 80 = keyboard clearance
    const int maxPanelH = juce::jmax(120, (int) (availH / helpScale));

    for (const int w : { HelpPanel::kWidth, 480, 620, 760 })
        if (helpPanel->setContent(title, body, w, maxPanelH))
            return;   // fits without scrolling at this width
    // Still longer than the window even at 760 px: the panel stays at that width and scrolls.
}

int SynthyEditor::helpPanelWidthOnScreen() const
{
    return juce::roundToInt((helpPanel != nullptr ? helpPanel->getWidth() : HelpPanel::kWidth)
                            * helpScale);
}

void SynthyEditor::placeHelpPanel(int wantX, int wantY)
{
    if (helpPanel == nullptr) return;

    helpPanel->setTransform(helpScale > 1.001 ? juce::AffineTransform::scale((float) helpScale)
                                              : juce::AffineTransform());
    // Clamp against the size the panel occupies AFTER its own transform, or a scaled-up panel
    // would hang off the right/bottom edge.
    const int effW = juce::roundToInt(helpPanel->getWidth()  * helpScale);
    const int effH = juce::roundToInt(helpPanel->getHeight() * helpScale);
    const int maxX = juce::jmax(8, getWidth()  - effW - 8);
    const int maxY = juce::jmax(8, getHeight() - effH - 80);   // keep clear of the keyboard
    const int x    = juce::jlimit(8, maxX, wantX);
    const int y    = juce::jlimit(8, maxY, wantY);
    // JUCE transforms a component's WHOLE bounds — position included (getBoundsInParent()), so
    // a scale of 1.54 would also multiply x/y and push the panel off the bottom right. Feed it
    // the pre-image of the position we want, exactly as JUCE's own setCentrePosition() does.
    helpPanel->setTopLeftPosition(juce::roundToInt(x / helpScale),
                                  juce::roundToInt(y / helpScale));
}

void SynthyEditor::showModuleHelp(const juce::String& id)
{
    if (helpPanel == nullptr || rackBody == nullptr)
        return;

    // Toggle: clicking the SAME module's info icon while its panel is open closes it.
    if (helpPanel->isVisible() && currentHelpId == id)
    {
        helpPanel->setVisible(false);
        return;
    }

    auto* f = rackBody->moduleById(id);
    const juce::String title  = (f != nullptr) ? f->moduleTitle() : id;
    const juce::String helpId = (f != nullptr) ? f->helpId()      : id;   // may alias (LFO 1..4 => "lfo")
    fitHelpContent(title, HelpTextStore::instance().get(helpId, currentLang));   // sets size first
    currentHelpId = id;

    // Anchor beside the clicked module: to its right if there's room, else to its left,
    // aligned to its top — then clamp fully inside the editor (above the keyboard band).
    const int panelW = helpPanelWidthOnScreen();
    int x = getWidth() / 2 - panelW / 2, y = 90;
    if (f != nullptr)
    {
        auto tl = getLocalPoint(f, juce::Point<int>(0, 0));   // module top-left in editor coords
        x = tl.x + f->getWidth() + 8;
        if (x + panelW > getWidth() - 8)
            x = tl.x - panelW - 8;                            // no room right → place left
        y = tl.y;
    }
    placeHelpPanel(x, y);

    helpPanel->setVisible(true);
    helpPanel->toFront(false);   // false = do NOT steal keyboard focus (keeps the on-screen
                                 // keyboard playable via the computer keys). ESC is handled by
                                 // the editor's keyPressed, so the panel needs no focus.
}

void SynthyEditor::showZoneHelp(rack::Rack::Zone zone)
{
    if (helpPanel == nullptr)
        return;

    const juce::String helpId = rack::Rack::zoneHelpId(zone);   // e.g. "zone-generators"

    // Toggle: clicking the SAME group's info icon while its panel is open closes it.
    if (helpPanel->isVisible() && currentHelpId == helpId)
    {
        helpPanel->setVisible(false);
        return;
    }

    // Panel title = the group name; content = the zone's help text in the active language.
    fitHelpContent(rack::Rack::zoneName(zone),
                   HelpTextStore::instance().get(helpId, currentLang));
    currentHelpId = helpId;

    // Anchor beside the clicked info icon (it sits at the header's right edge): place the panel
    // to its LEFT, just below the header row; fall back to the right if there's no room left.
    const int panelW = helpPanelWidthOnScreen();
    int x = getWidth() / 2 - panelW / 2, y = 96;
    if (rackBody != nullptr)
        if (auto* anchor = rackBody->zoneInfoButton(zone))
        {
            auto tl = getLocalPoint(anchor, juce::Point<int>(0, 0));
            x = tl.x - panelW - 8;
            if (x < 8)
                x = tl.x + anchor->getWidth() + 8;
            y = tl.y + anchor->getHeight() + 6;
        }
    placeHelpPanel(x, y);

    helpPanel->setVisible(true);
    helpPanel->toFront(false);
}

namespace
{
    // Story 22.20 - the KEYS dialog: one row per MIDI input device JASS has seen - its name, its
    // controller profile (or none) and its layer. A change applies at once (the device's keys are
    // released first). A device that is not connected stays greyed, with a button to remove its row.
    class KeysPanel : public juce::Component, private juce::Timer
    {
    public:
        explicit KeysPanel (SynthyProcessor& p) : proc (p)
        {
            heading.setText ("One row per MIDI input. Profile: what its knobs and pads do. Layer: what its keys play.",
                             juce::dontSendNotification);
            heading.setColour (juce::Label::textColourId, juce::Colour (0xffcbd5e1));
            addAndMakeVisible (heading);
            footer.setColour (juce::Label::textColourId, juce::Colour (0xff94a3b8));
            footer.setJustificationType (juce::Justification::topLeft);
            addAndMakeVisible (footer);
            viewport.setViewedComponent (&list, false);
            viewport.setScrollBarsShown (true, false);
            addAndMakeVisible (viewport);
            rebuild();
            startTimerHz (4);
        }

        void paint (juce::Graphics& g) override { g.fillAll (juce::Colour (0xff1e293b)); }

        void resized() override
        {
            auto area = getLocalBounds().reduced (12);
            heading.setBounds (area.removeFromTop (24));
            area.removeFromTop (6);
            footer.setBounds (area.removeFromBottom (kFooterH));
            area.removeFromBottom (8);
            viewport.setBounds (area);
            const int w = viewport.getMaximumVisibleWidth();
            list.setSize (w, rows.size() * kRowH);
            for (int i = 0; i < rows.size(); ++i)
            {
                auto* r = rows[i];
                auto line = juce::Rectangle<int> (0, i * kRowH, w, kRowH);
                r->remove.setBounds (line.removeFromRight (80).reduced (4, 3));
                r->layer.setBounds (line.removeFromRight (170).reduced (4, 3));
                r->profile.setBounds (line.removeFromRight (180).reduced (4, 3));
                r->name.setBounds (line.reduced (0, 3));
            }
        }

    private:
        static constexpr int kRowH = 30, kFooterH = 48, kMaxListH = 8 * kRowH + 4;
        struct Row
        {
            juce::String device, storedProfile;   // the row's profile as kept (a layer change keeps it)
            juce::Label name;
            juce::ComboBox profile, layer;
            juce::TextButton remove { "Remove" };
        };
        SynthyProcessor& proc;
        juce::OwnedArray<Row> rows;
        juce::Component list;
        juce::Viewport viewport;
        juce::Label heading, footer;
        int shownRevision = -1, shownProfiles = -1;

        void timerCallback() override
        {
            // Rebuilt only when something changed (a device came or went, a row changed, the
            // Controllers folder) - never inside a combo's or button's own callback.
            if (proc.getKeyboardsRevision() != shownRevision || proc.getControllerProfilesRevision() != shownProfiles)
                rebuild();
        }

        void apply (Row& r, bool profileChanged)
        {
            juce::String profile = r.storedProfile;   // a layer change keeps the stored profile string
            if (profileChanged)
            {
                const int pid = r.profile.getSelectedId();
                profile = pid <= 1 ? juce::String (SynthyProcessor::kNoProfile) : r.profile.getItemText (pid - 1);
                r.storedProfile = profile;
            }
            const int lid = r.layer.getSelectedId();
            proc.setKeyboardRow (r.device, profile, lid == 2 ? SynthyProcessor::kPinA : lid == 3 ? SynthyProcessor::kPinB : SynthyProcessor::kFollow);
        }

        void rebuild()
        {
            shownRevision = proc.getKeyboardsRevision();
            shownProfiles = proc.getControllerProfilesRevision();
            rows.clear();
            const auto names = proc.getControllerProfileNames();
            for (const auto& k : proc.getKeyboards())
            {
                auto* r = rows.add (new Row());
                r->device = k.name;
                r->storedProfile = k.profile;
                const bool noSlot = k.enabled && k.slot < 0;   // beyond the 8 slots
                r->name.setText (k.name + (! k.enabled ? juce::String ("  (not connected)")
                                                       : noSlot ? juce::String ("  (no slot: follows, no profile)") : juce::String()),
                                 juce::dontSendNotification);
                r->name.setColour (juce::Label::textColourId, juce::Colour (0xffe2e8f0));
                r->name.setMinimumHorizontalScale (0.6f);
                r->name.setTooltip (k.name);
                r->profile.addItem ("No profile", 1);
                // The acting profile is shown: the stored one, or - "" (first-seen default) or a name
                // no longer in the folder - the one that acts for it.
                const auto shown = (k.profile.isEmpty() || ! names.contains (k.profile)) ? k.activeProfile : k.profile;
                int sel = 1;
                for (int i = 0; i < names.size(); ++i)
                {
                    r->profile.addItem (names[i], i + 2);
                    if (names[i] == shown)
                        sel = i + 2;
                }
                r->profile.setSelectedId (sel, juce::dontSendNotification);
                r->profile.setTooltip ("Controller profile of this input (files in %AppData%\\JASS\\Controllers)");
                r->layer.addItem ("Follows A / B / SPLIT", 1);
                r->layer.addItem ("Always A", 2);
                r->layer.addItem ("Always B", 3);
                r->layer.setSelectedId (k.layer == SynthyProcessor::kPinA ? 2 : k.layer == SynthyProcessor::kPinB ? 3 : 1, juce::dontSendNotification);
                auto* raw = r;
                r->profile.onChange = [this, raw] { apply (*raw, true); };
                r->layer.onChange   = [this, raw] { apply (*raw, false); };
                const juce::String device = k.name;
                r->remove.onClick = [this, device] { proc.removeKeyboardRow (device); };   // the timer rebuilds
                r->remove.setVisible (! k.enabled);
                for (juce::Component* c : { (juce::Component*) &r->name, (juce::Component*) &r->profile, (juce::Component*) &r->layer })
                {
                    c->setAlpha (k.enabled && ! noSlot ? 1.0f : 0.5f);
                    list.addAndMakeVisible (c);
                }
                list.addChildComponent (r->remove);
            }
            juce::String note = rows.isEmpty() ? juce::String ("No MIDI input seen yet. ") : juce::String();
            note << "Switch each keyboard's main MIDI port on in Options > Audio/MIDI Settings (not its DAW / plug-in ports).";
            if (proc.keyboardsOverflow())
                note << "\nMore than " << SynthyProcessor::kMaxDevices << " inputs are on: the others follow A / B / SPLIT, without profile.";
            footer.setText (note, juce::dontSendNotification);
            const int listH = juce::jmin (kMaxListH, rows.size() * kRowH);
            setSize (760, 12 + 24 + 6 + listH + 8 + kFooterH + 12);
            resized();
        }
    };
}

// Story 22.20: KEYS - the non-modal keyboard dialog (one at a time; the editor deletes it).
void SynthyEditor::showKeysDialog()
{
    if (auto* d = keysDialog.getComponent())
    {
        d->toFront (true);
        return;
    }
    juce::DialogWindow::LaunchOptions o;
    o.content.setOwned (new KeysPanel (processor));
    o.dialogTitle = "Keyboards";
    o.dialogBackgroundColour = juce::Colour (0xff1e293b);
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = true;
    o.resizable = false;
    o.componentToCentreAround = this;
    keysDialog = o.launchAsync();
}

void SynthyEditor::showControllerHelp()
{
    if (helpPanel == nullptr)
        return;

    const juce::String helpId = kControllerHelpId;

    // Toggle like the module and group icons: a second click on "?" closes the open page.
    if (helpPanel->isVisible() && currentHelpId == helpId)
    {
        helpPanel->setVisible(false);
        return;
    }

    fitHelpContent(kControllerHelpTitle, HelpTextStore::instance().get(helpId, currentLang));
    currentHelpId = helpId;

    // Just below the header, right-aligned to the "?" so the page hangs under the combo.
    const int panelW = helpPanelWidthOnScreen();
    int x = getWidth() / 2 - panelW / 2, y = 96;
    if (controllerHelpBtn.isShowing())
    {
        const auto b = controllerHelpBtn.getBoundsInParent();
        x = b.getRight() - panelW;
        y = b.getBottom() + 6;
    }
    placeHelpPanel(x, y);

    helpPanel->setVisible(true);
    helpPanel->toFront(false);
}

juce::File SynthyEditor::uiLanguageFile()
{
    return PresetIO::jassFolder().getChildFile("ui-language.txt");
}

juce::String SynthyEditor::loadUiLanguage()
{
    auto f = uiLanguageFile();
    if (f.existsAsFile())
    {
        auto s = f.loadFileAsString().trim().toUpperCase();
        if (s == "EN" || s == "DE")
            return s;
    }
    return "EN";
}

void SynthyEditor::saveUiLanguage(const juce::String& lang)
{
    uiLanguageFile().replaceWithText(lang);
}

juce::File SynthyEditor::titleAnimFile()
{
    return PresetIO::jassFolder().getChildFile("title-anim.txt");
}

bool SynthyEditor::loadTitleAnimated()
{
    auto f = titleAnimFile();
    if (f.existsAsFile())
        return f.loadFileAsString().trim() != "0";   // "0" => off; anything else / missing => on
    return true;
}

void SynthyEditor::saveTitleAnimated(bool on)
{
    titleAnimFile().replaceWithText(on ? "1" : "0");
}

void SynthyEditor::mouseDown(const juce::MouseEvent& e)
{
    // Right-click on the title band toggles the 3D animation (persisted). The wordmark component
    // is click-transparent, so the click lands here on the editor; the header buttons keep their
    // own clicks. Left-clicks are ignored (nothing to do in the header background).
    if (! e.mods.isPopupMenu() || ! g_titleBounds.contains(e.getPosition()))
        return;

    juce::PopupMenu m;
    // "About"-style info (disabled items): app version (CalVer) + the format version of the
    // currently loaded preset (Story 9.2, AC2/AC6).
    m.addItem(100, "JASS " + JASS::versionString(), false, false);
    m.addItem(101, (currentLang == "DE" ? "Preset-Format v" : "Preset format v")
                       + juce::String(loadedFormatVersion), false, false);
    m.addSeparator();
    m.addItem(1, (currentLang == "DE" ? "3D-Titel animieren" : "Animate 3D title"),
              true, title3DAnimated);
    juce::Component::SafePointer<SynthyEditor> self (this);
    m.showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea(
                        juce::Rectangle<int>(e.getScreenX(), e.getScreenY(), 1, 1)),
                    [self](int r) mutable
                    {
                        if (self == nullptr || r != 1) return;   // editor closed while menu was open
                        self->title3DAnimated = ! self->title3DAnimated;
                        self->spinningTitle.setAnimate(self->title3DAnimated);
                        self->saveTitleAnimated(self->title3DAnimated);
                    });
}

// The editor's module host (Story 2.5): what a module's bind hook may ask for. One per layer. It is
// generic - no module is named here; the ports modules declare are served in findPort.
namespace
{
    struct EditorModuleHost final : ModuleHost
    {
        EditorModuleHost (SynthyProcessor& p, juce::OwnedArray<juce::Component>& o, juce::String layer)
            : processor (p), owned (o), pre (std::move (layer)) {}
        juce::AudioProcessorValueTreeState& apvts() override { return processor.getAPVTS(); }
        juce::String layerPrefix() const override            { return pre; }
        bool hostedByDaw() const override                    { return processor.wrapperType != juce::AudioProcessor::wrapperType_Standalone; }
        juce::Component* own (std::unique_ptr<juce::Component> c) override { return owned.add (c.release()); }

        SynthyProcessor& processor;
        juce::OwnedArray<juce::Component>& owned;
        juce::String pre;
    };
}

// The instrument's side of the ports the modules declare in their own files (KarplusPort.h,
// StepSeqPort.h, ...): what only the editor or the processor can do. A module asks its host for its
// port; the host knows no module, and no module is assembled or reached by its id here.
void SynthyEditor::serveModulePorts()
{
    karplusPort.pluck         = [this] { processor.pluckString(); };
    presetBankPort.loadSlot   = [this] (int i) { triggerPresetSlot (i); };
    presetBankPort.assignSlot = [this] (int i) { assignPresetSlot (i); };
    presetBankPort.resetBank  = [this] { resetPresetBank(); };
    capturePort.capture       = &processor.getWaveformCapture();
    keyboardPort.keyboard     = keyboard.get();
    keyboardPort.wheels       = wheels.get();
    keyboardPort.setHold      = [this] (bool on) { processor.setHold (on); };
    keyboardPort.isHoldOn     = [this] { return processor.isHoldOn(); };
    // STEP SEQ and PERC own their view state (cursor, ring, pages - StepSeqPort.h, PercPort.h); this is
    // what they ask the instrument for. The dialogs stay here: one file chooser, the help language.
    stepSeqPort.apvts           = &processor.getAPVTS();
    stepSeqPort.pattern         = [this] (int lane) -> StepPattern& { return processor.getPatterns().steps[(size_t) lane]; };
    stepSeqPort.playingStep     = [this] (int lane) { return processor.getSeqStep (lane); };
    stepSeqPort.stepSeconds     = [this] (int lane) { return processor.getSeqStepSeconds (lane); };
    stepSeqPort.isLatched       = [this] (int lane) { return processor.isSeqLatched (lane); };
    stepSeqPort.latchRoot       = [this] (int lane) { return processor.getSeqLatchRoot (lane); };
    stepSeqPort.setRecordArmed  = [this] (int lane, bool on) { processor.setSeqRecordArmed (lane, on); };
    stepSeqPort.noteOn          = [this] (int ch, int note, float vel) { processor.getKeyboardState().noteOn (ch, note, vel); };
    stepSeqPort.noteOff         = [this] (int ch, int note) { processor.getKeyboardState().noteOff (ch, note, 0.0f); };
    stepSeqPort.auditionChannel = [] (int lane) { return SynthyProcessor::auditionChannelOf (lane); };
    stepSeqPort.baseOctave      = [this] { return kbBaseOctave; };
    stepSeqPort.refreshReadouts = [this] { if (rackBody != nullptr) rackBody->refreshNamedReadouts(); };
    stepSeqPort.loadMidi        = [this] (int lane) { chooseMidiImport (lane); };
    stepSeqPort.saveMidi        = [this] (int lane) { chooseMidiExport (lane); };
    // One writing surface in the rack: a cursor ends PERC's recording (22.10) and its ring (16.6) ...
    stepSeqPort.writingStarted  = [this] { processor.setPercRecording (false); percPort.view.stopRing(); };
    stepSeqPort.growLength      = [this] (int lane) { return processor.growSeqLength (lane); };   // 15.11
    // 15.12: Record for a STEP SEQ that is not on screen. The layer view follows the recorded layer
    // (A <-> B - the LAYERS selection, as a press on it); the A+B view stays and switches the module's
    // A | B. The rack is moved here and now: the tick would only do it after the ring was refused.
    stepSeqPort.bringOnScreen   = [this] (int lane)
    {
        if (rackBody == nullptr) return;
        if (const int focus = processor.getLayerFocus(); focus != 2 && focus != lane)
            if (auto* p = processor.getAPVTS().getParameter (Parameters::ID::layerFocus))
            {
                p->beginChangeGesture();
                p->setValueNotifyingHost (p->convertTo0to1 ((float) lane));
                p->endChangeGesture();
            }
        rackBody->setLayerView (processor.getLayerFocus());
        rackBody->revealAfterLayerLoad();   // on means shown, in the layer it is on in
        rackBody->unfoldZoneOf (stepSeqPort.moduleId);   // 7.8: no writing out of sight
        rackBody->pickLayer (stepSeqPort.moduleId, lane == 1);
    };
    // 7.7: Record on a STEP SEQ that is shown but rolled out of sight brings it back.
    stepSeqPort.intoView        = [this] { scrollModuleIntoView (stepSeqPort.moduleId); };
    percPort.apvts              = &processor.getAPVTS();
    percPort.pattern            = &processor.getPatterns().perc;
    percPort.playingStep        = [this] { return processor.getPercStep(); };
    percPort.auditionLane       = [this] (int lane, int velocity) { processor.auditionPercLane (lane, velocity); };
    percPort.isRecording        = [this] { return processor.isPercRecording(); };
    percPort.setRecording       = [this] (bool on) { return processor.setPercRecording (on); };
    percPort.hold               = [this] (bool on) { processor.holdPerc (on); };
    percPort.isHeld             = [this] { return processor.isPercHeld(); };
    // 22.26: PERC switched on by its Record or STOP/PLAY pad - on means shown, here and now: a module
    // that is on but hidden is switched off again by the next enforceHiddenDisabled.
    percPort.bringOnScreen      = [this]
    {
        if (rackBody == nullptr) return;
        rackBody->revealAfterLayerLoad();
        rackBody->unfoldZoneOf (percPort.moduleId);   // 7.8
        scrollModuleIntoView (percPort.moduleId);   // 7.7: shown, but perhaps rolled out of sight
    };
    percPort.loadMidi           = [this] { choosePercMidiImport(); };
    percPort.saveMidi           = [this] { choosePercMidiExport(); };
    // ... and a ring or an accepted recording ends STEP SEQ's cursor.
    percPort.writingStarted     = [this] { if (stepSeqPort.view.cursor() >= 0) stepSeqPort.view.stopCursor(); };
    // VOCODER's recorder (21.19): a take from the microphone into Samples/Vocoder. The microphone is
    // the processor's, shared with LIVE (21.20) - REC while LIVE runs opens nothing a second time.
    takeService.makeSource = [this] { return processor.microphoneTap(); };
    takeService.say = [] (const char* reason, const juce::String& text)
    {
        Dialogs::messageInApp (reason, juce::MessageBoxIconType::WarningIcon, "VOCODER", text);
    };
    vocoderPort.record        = [this] (bool on, const juce::String& layer) { if (on) takeService.start (layer); else takeService.stop(); };
    vocoderPort.isRecording   = [this] (const juce::String& layer) { return takeService.isRecording (layer); };
    vocoderPort.readout       = [this] { return takeService.readout(); };
    vocoderPort.level         = [this] { return takeService.level(); };
    // ... and LIVE (21.20): the input is the processor's; the editor only shows its box.
    processor.setLiveMicSay ([] (const char* reason, const juce::String& text)
    {
        Dialogs::messageInApp (reason, juce::MessageBoxIconType::WarningIcon, "VOCODER", text);
    });
    vocoderPort.liveClicked   = [this] { processor.liveClicked(); };
    vocoderPort.liveLevel     = [this] { return processor.liveInputPeak(); };
    vocoderPort.liveStatus    = [this] { return processor.liveInputStatus(); };
    vocoderPort.bandLevel     = [this] (const juce::String& layer, int band) { return processor.vocoderBandLevel (layer.isNotEmpty(), band); };
    for (auto* h : { moduleHostA.get(), moduleHostB.get() })
    {
        h->serve (&vocoderPort);
        h->serve (&stepSeqPort); h->serve (&percPort);
        h->serve (&karplusPort); h->serve (&layersPort); h->serve (&presetBankPort);
        h->serve (&capturePort); h->serve (&keyboardPort);
    }
}

// PRESETS' F1..F12 assignments are a file of the installation, not of the module: read after the
// rack is built, with the handles the modules registered in their ports.
void SynthyEditor::loadPresetBank()
{
    // What the modules registered in their ports: the typed handles the key routing uses.
    layerSelector = layersPort.selector;      // keys 1 / 2 press its buttons
    presetBank    = presetBankPort.panel;     // F1..F12
    // PRESETS: the 12 assignments are a file of the installation, not of the module. Self-heal a
    // pre-existing bank where one preset sits on several keys (possible before the uniqueness rule):
    // keep the first, clear the rest.
    presetSlots = PresetIO::loadPresetBanks();
    bool deduped = false;
    for (int a = 0; a < (int) presetSlots.size(); ++a)
        if (presetSlots[(size_t) a].isNotEmpty())
            for (int b = a + 1; b < (int) presetSlots.size(); ++b)
                if (presetSlots[(size_t) b] == presetSlots[(size_t) a])
                { presetSlots[(size_t) b].clear(); deduped = true; }
    if (deduped) PresetIO::savePresetBanks(presetSlots);
    if (presetBank != nullptr) presetBank->setAllAssignments(presetSlots);
}

void SynthyEditor::buildRack()
{
    using namespace rack;
    auto& apvts = processor.getAPVTS();
    // MASTER BUS is the top row (first zone), then the three main zones below it.
    rackBody = std::make_unique<Rack>(apvts, Rack::kDefaultCols,
        std::vector<Rack::Zone>{ Rack::Zone::MasterBus, Rack::Zone::Generators,
                                 Rack::Zone::Modulation, Rack::Zone::Processing,
                                 Rack::Zone::Visualization, Rack::Zone::Input });

    // Every module is complete in its own files (spec + bind, P-MOD-4) and reaches the rack down
    // one path, Modules::buildRack. Nothing of a module is assembled here: this function creates the
    // rack, gives it the two layer hosts and hands on what the modules built.
    moduleHostA = std::make_unique<EditorModuleHost> (processor, rackOwned, juce::String());
    moduleHostB = std::make_unique<EditorModuleHost> (processor, rackOwned, juce::String (Modules::kLayerBPrefix));
    serveModulePorts();
    // Layer A's frames in Modules::rackOrder() - the seed layout for a module a layout file does not
    // know - then layer B's patch modules: placed by A's layout entry, shown while B is focused.
    Modules::buildRack (*moduleHostA, *moduleHostB, [this] (rack::ModuleDescriptor d, const ModuleSpec& spec, bool layerB)
    {
        if (layerB) rackBody->addLayerBModule (spec.id, std::move (d));
        else        rackBody->addModule (std::move (d));
    });

    loadPresetBank();

    // Added LAST so the opaque rack covers the legacy body; the header chrome stays live.
    // 7.7: inside its clip, which rolls it when it is taller than the display allows.
    rackScroller = std::make_unique<RackScroller>();
    rackScroller->setContent(*rackBody);
    addAndMakeVisible(*rackScroller);
}

void SynthyEditor::resized()
{
    auto area = getLocalBounds().reduced(12);

    // ===== Header — Save/Load/Random/Reset left, Title + Current State center =====
    // (Master + Stereo moved out of the header into the MASTER BUS rack zone.) The header
    // is kept compact; the freed space gives the title + preset name room to breathe.
    auto headerRow = area.removeFromTop(64);
    // The title is centred over the FULL header width so "J A S S" sits in the true middle
    // of the window; the left cluster only overlays the left edge, clear of the centred text.
    g_titleBounds = headerRow;
    spinningTitle.setBounds(g_titleBounds);   // animated wordmark spans the full header row
    // MODULES show/hide menu button overlays the right edge (clear of the centred title).
    modulesBtn.setBounds(headerRow.removeFromRight(120).reduced(8, 17));
    // Help-language selector sits just left of the MODULES button (Story 6.1).
    langBox.setBounds(headerRow.removeFromRight(66).reduced(4, 20));
    // The controller help "?" (22.11) - standalone only, no room taken in a DAW, where it is hidden.
    // KEYS (22.20) lives in the standalone title bar, beside Options.
    if (! processor.isHostedByDaw())
    {
        controllerHelpBtn.setBounds(headerRow.removeFromRight(24).reduced(0, 20));
    }
    // 7.9: << 0.8 >> left of them - in a DAW; the standalone has them in its title bar. Wide
    // enough for '0.96'.
    if (! scaleInTitleBar)
    {
        auto sc = headerRow.removeFromRight(116).reduced(4, 20);
        scaleDownBtn.setBounds(sc.removeFromLeft(32));
        scaleUpBtn.setBounds(sc.removeFromRight(32));
        scaleLabel.setBounds(sc);
    }
    // Left cluster: the file buttons (SAVE/LOAD/DELETE on top, RANDOM/RESET below) AND the
    // current-preset name belong together (the preset name is about what was loaded/saved).
    // Three columns since DELETE joined; the block widened so no button got smaller.
    auto leftGroup = headerRow.removeFromLeft(415);
    auto leftBtns = leftGroup.removeFromLeft(225);
    auto row1 = leftBtns.removeFromTop(30);
    saveBtn.setBounds(row1.removeFromLeft(75).reduced(3, 2));
    loadBtn.setBounds(row1.removeFromLeft(75).reduced(3, 2));
    deleteBtn.setBounds(row1.reduced(3, 2));
    auto row2 = leftBtns.removeFromTop(30);
    randomBtn.setBounds(row2.removeFromLeft(row2.getWidth() / 2).reduced(3, 2));
    resetBtn.setBounds(row2.reduced(3, 2));
    leftGroup.removeFromLeft(10);
    presetNameLabel.setBounds(leftGroup);   // grouped with the load/save controls
    area.removeFromTop(8);
    // 21.13: the load-into-B notice - one line across the header's lower edge, over the rack top.
    loadNotice.setBounds(getLocalBounds().reduced(12).withTop(12 + 64).withHeight(22));

    // The whole body below the header row belongs to the rack — the on-screen keyboard is
    // now a rack module (INPUT zone), no longer a separate bottom band.
    juce::ignoreUnused(area);
    if (rackBody)
    {
        auto rb = getLocalBounds().reduced(12);
        rb.removeFromTop(64 + 8);    // header row + gap (mirrors the header band above)
        // 7.7: the rack sits in its clip; the clip reaches into the right margin, where its bar is,
        // so the rack keeps its width whether it rolls or not.
        if (rackScroller)
            rackScroller->setBounds(rb.withRight(rb.getRight() + RackScroller::kBarW));
    }
}
