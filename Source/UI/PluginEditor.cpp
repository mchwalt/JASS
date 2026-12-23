#include "PluginEditor.h"
#include "../DSP/WavetableBank.h"
#include "HelpTextStore.h"           // embedded EN/DE help texts (Story 6.1)
#include "../Audio/PresetIO.h"
#include "../Audio/SeqMidiIO.h"    // MIDI ⇄ STEP SEQ through the LOAD/SAVE dialogs (15.8)
#include "../Audio/Parameters.h"   // Parameters::ID for the rack
#include "../Version.h"            // JASS::versionString() (CalVer)
#include "../Modules/AllModules.h"  // spec-driven module descriptors (makeModuleDescriptor + Modules::*)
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
// packs two rows shorter. Height is the scarce dimension (the fit scale was at its readable floor);
// width was idle, 1520 designed against 3413 available.
// AD-16 (Story 21.6): a parameter id for layer `pre` ("" = A, "b" = B). Only patch-module params
// exist per layer; an instrument param (STEREO's outputMode, the sequencers, …) is the same for both.
static juce::String lid (const juce::String& pre, const juce::String& id)
{
    return (pre.isNotEmpty() && Modules::isLayeredParamId (id)) ? pre + id : id;
}

namespace EditorGeom
{
    constexpr int kDesignW    = 1920;
    constexpr int kBodyTop    = 72;   // header row + gap (matches resized())
    constexpr int kBodyBottom = 0;    // no reserved band — the keyboard is a rack module now
    constexpr int kMargin     = 12;   // getLocalBounds().reduced(12)
    constexpr double kChrome  = 90.0; // title bar + a little breathing room

    // Rack height that still fits on this display at `scale`, i.e. the budget the MODULES panel
    // reports against. Inverse of the sH computation in refitHeight.
    inline int affordableRackHeight (double scale, double screenH)
    {
        return (int) ((screenH - kChrome) / juce::jmax (0.01, scale)) - kBodyTop - kBodyBottom - 2 * kMargin;
    }

    // The display a given on-screen rectangle sits on — NOT the primary one. Both the fit scale and
    // the MODULES budget line asked for getPrimaryDisplay(), which is only the same thing on a
    // single-monitor desk. On the maintainer's (JASS on a 5120x2160 at 150 %, a smaller primary
    // elsewhere) the budget line reported a screen the window had never been on: 1732 px needed
    // against 1020 px "available", while the window sat comfortably on a screen with room to spare.
    // Falls back to the primary display before the editor has a peer (bounds still empty).
    inline const juce::Displays::Display* displayFor (juce::Rectangle<int> screenArea)
    {
        const auto& displays = juce::Desktop::getInstance().getDisplays();
        if (! screenArea.isEmpty())
            if (auto* d = displays.getDisplayForRect (screenArea))
                return d;
        return displays.getPrimaryDisplay();
    }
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
        explicit RackCustomizePanel (rack::Rack& r, const juce::String& lang = "EN")
            : rack (r), isDE (lang == "DE")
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
            setSize (kW, listHeight() + kBudgetH + kBtnH);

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
            auto row = juce::Rectangle<int> (0, listHeight() + kBudgetH, getWidth(), kBtnH).reduced (6, 5);
            resetBtn.setBounds (row.removeFromLeft (row.getWidth() / 2).withTrimmedRight (3));
            saveDefaultBtn.setBounds (row.withTrimmedLeft (3));
        }

        int listHeight() const { return juce::jmax (kRowH, (int) rows.size() * kRowH); }

        // Story 7.3: rack height is a BUDGET, not something the fit scale can keep absorbing —
        // it already sits at its readable floor. Show what the current selection costs, so hiding
        // or revealing a module is a visible trade instead of type that silently gets smaller.
        // Returns { text, detail, overBudget } — the detail line names the DISPLAY the numbers were
        // measured on. Without it the line is a riddle when it disagrees with what one sees, and it
        // did disagree: it used to measure the primary display rather than this one.
        struct Budget { juce::String text, detail; bool over = false; };
        Budget budgetLine() const
        {
            using namespace EditorGeom;
            auto* disp = displayFor (getScreenBounds());
            if (disp == nullptr)
                return {};
            const auto ua = disp->userBounds;
            const double minScale = juce::jlimit (0.5, 1.0, 1.0 / juce::jmax (1.0, (double) disp->scale));
            const int need   = rack.maxHeight (kDesignW - 2 * kMargin);
            const int budget = affordableRackHeight (minScale, (double) ua.getHeight());
            const double worstH = (double) juce::jmax (1015, need + kBodyTop + kBodyBottom + 2 * kMargin);
            const double scale  = juce::jlimit (minScale, 1.0,
                                                juce::jmin ((ua.getHeight() - kChrome) / worstH,
                                                            ua.getWidth() / (double) kDesignW));
            const bool over = need > budget;
            // Both separators must be declared UTF-8. juce::String(const char*) takes plain ASCII,
            // so the raw '·' and '—' in the English literals arrived as mojibake ("Ä") while the
            // German ones, already wrapped, were fine (maintainer 2026-08-10: "Sonderzeichen!").
            juce::String t;
            t << "Rack " << need << " / " << budget << " px"
              << juce::String (juce::CharPointer_UTF8 (isDE ? " · Anzeige " : " · scale "))
              << juce::String (scale, 2);
            if (over)
                t << juce::String (juce::CharPointer_UTF8 (isDE ? " — zu hoch!" : " — over budget!"));

            // Second line: which screen this was measured on. The warning above had to shrink to
            // fit the 300 px panel, so the advice moves down here where there is room for it.
            juce::String d;
            d << juce::roundToInt (ua.getWidth()) << juce::String (juce::CharPointer_UTF8 (" × "))
              << juce::roundToInt (ua.getHeight())
              << " @ " << juce::String (disp->scale * 100.0, 0) << " %";
            if (over)
                d << juce::String (juce::CharPointer_UTF8 (isDE ? " · Modul ausblenden"
                                                                : " · hide a module"));
            return { t, d, over };
        }

        void paint (juce::Graphics& g) override
        {
            g.fillAll (juce::Colour (0xff1b1f26));
            for (int i = 0; i < (int) rows.size(); ++i)
            {
                auto rb  = juce::Rectangle<int> (0, i * kRowH, getWidth(), kRowH);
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
                g.drawHorizontalLine (i * kRowH, 0.0f, (float) getWidth());
            }

            // Height budget band, between the list and the RESET button.
            {
                auto band = juce::Rectangle<int> (0, listHeight(), getWidth(), kBudgetH);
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
            const int i = e.y / kRowH;
            if (! juce::isPositiveAndBelow (i, (int) rows.size())) return;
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
                else { row.visible = ! row.visible; rack.setModuleVisible (row.id, row.visible); }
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
            if (! row.header) dragIndex = i;   // only module rows are draggable
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            // The user is already doing exactly what the hint teaches — dismiss it.
            if (toastActive) { toastActive = false; toastAlpha = 0.0f; repaint(); }
            noteActivity (e);
            if (dragIndex < 0) return;
            const int target = juce::jlimit (1, (int) rows.size() - 1, e.y / kRowH);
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
        std::vector<Row> rows;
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
        static constexpr int kBudgetH = 34;   // Story 7.3: the rack-height budget line — two rows
                                              // since the display it measured is named underneath
        static constexpr juce::uint32 kRestMs = 3000;   // rest time before the hint appears
        static constexpr juce::uint32 kFadeMs =  300;   // fade in / out duration
        static constexpr juce::uint32 kHoldMs = 4300;   // fully-visible hold (=> ~4.9 s total)
    };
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
        presetChooser = std::make_unique<juce::FileChooser>(
            "Save preset", PresetIO::presetsFolder(), "*.jass");
        auto flags = juce::FileBrowserComponent::saveMode
                   | juce::FileBrowserComponent::canSelectFiles
                   | juce::FileBrowserComponent::warnAboutOverwriting;
        juce::Component::SafePointer<SynthyEditor> self (this);
        presetChooser->launchAsync(flags, [self](const juce::FileChooser& fc)
        {
            if (self == nullptr) return;   // editor closed while the dialog was open
            auto f = fc.getResult();
            if (f == juce::File{}) return;
            if (! f.hasFileExtension("jass")) f = f.withFileExtension("jass");
            self->savePresetFile(f);
        });
    };
    loadBtn.onClick = [this]
    {
        presetChooser = std::make_unique<juce::FileChooser>(
            "Load preset", PresetIO::presetsFolder(), "*.jass");
        auto flags = juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles;
        juce::Component::SafePointer<SynthyEditor> self (this);
        presetChooser->launchAsync(flags, [self](const juce::FileChooser& fc)
        {
            if (self == nullptr) return;
            auto f = fc.getResult();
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
        presetChooser = std::make_unique<juce::FileChooser>(
            currentLang == "DE" ? "Preset l\xc3\xb6schen" : "Delete preset",
            PresetIO::presetsFolder(), "*.jass");
        auto flags = juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles;
        juce::Component::SafePointer<SynthyEditor> self (this);
        presetChooser->launchAsync(flags, [self](const juce::FileChooser& fc)
        {
            if (self == nullptr) return;
            auto f = fc.getResult();
            if (f == juce::File{}) return;
            if (f.getParentDirectory() != PresetIO::presetsFolder())
            {
                juce::NativeMessageBox::showMessageBoxAsync(
                    juce::MessageBoxIconType::InfoIcon,
                    self->currentLang == "DE" ? "Ordner" : "Folder",
                    (self->currentLang == "DE"
                        ? juce::String("Bitte ein Preset aus dem Presets-Ordner w\xc3\xa4hlen.")
                        : juce::String("Please choose a preset from the Presets folder.")));
                return;
            }
            const auto name = f.getFileNameWithoutExtension();
            juce::NativeMessageBox::showOkCancelBox(
                juce::MessageBoxIconType::WarningIcon,
                self->currentLang == "DE" ? "Preset l\xc3\xb6schen" : "Delete preset",
                (self->currentLang == "DE"
                    ? "\xe2\x80\x9e" + name + "\xe2\x80\x9c in den Papierkorb verschieben?"
                    : "Move \"" + name + "\" to the recycle bin?"),
                nullptr,
                juce::ModalCallbackFunction::create([self, f, name](int result)
                {
                    if (self == nullptr || result == 0) return;   // 0 = cancel
                    if (! f.moveToTrash())
                    {
                        juce::NativeMessageBox::showMessageBoxAsync(
                            juce::MessageBoxIconType::WarningIcon,
                            self->currentLang == "DE" ? "L\xc3\xb6schen fehlgeschlagen" : "Delete failed",
                            (self->currentLang == "DE"
                                ? "\xe2\x80\x9e" + name + "\xe2\x80\x9c konnte nicht gel\xc3\xb6scht werden."
                                : "\"" + name + "\" could not be deleted."));
                        return;
                    }
                    self->clearBankSlotsFor(name);   // no F-key may keep pointing at a gone file
                }));
        });
    };

    addAndMakeVisible(randomBtn);
    randomBtn.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff6d28d9));
    randomBtn.onClick = [this] { processor.randomize(); setPresetName("Random");
                                 if (rackBody) rackBody->enforceHiddenDisabled(); };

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
            self->seqStopCursor();
            self->percStopRing();   // 16.6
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
    modulesBtn.onClick = [this] { showModulesMenu(); };

    // Online-help language selector (Story 6.1): switches the language of the per-module help
    // panels. Persisted as a global app setting (not per-preset). EN is the base/fallback.
    langBox.addItem("EN", 1);
    langBox.addItem("DE", 2);
    currentLang = loadUiLanguage();
    langBox.setSelectedId(currentLang == "DE" ? 2 : 1, juce::dontSendNotification);
    updateLoadButton();   // 21.13
    langBox.setColour(juce::ComboBox::backgroundColourId, juce::Colour(0xff334155));
    langBox.onChange = [this]
    {
        currentLang = (langBox.getSelectedId() == 2) ? "DE" : "EN";
        saveUiLanguage(currentLang);
        updateLoadButton();   // 21.13: tooltip in the new language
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
            if (auto* master = rackBody->moduleById ("master"))
                master->lockForHost();
            rackBody->setHosted (true);   // no enable writes from the editor in a DAW (see Rack::setHosted)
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
        // The state can be replaced behind our back after we exist: the standalone re-loads the
        // LiveState once more, asynchronously (the processor's constructor explains why), and a
        // host may hand the project state over AFTER it reopened our window (Bitwig). Follow it:
        // the layout it brings replaces the one we were built against, and a standalone start
        // WITHOUT a LiveState (Init was run) begins from the player's default rack — otherwise
        // the wrapper's old layout kept, e.g., a MOD MATRIX visible that Init had just switched off.
        processor.onStateReloaded = [this] (bool fromScratch)
        {
            if (rackBody == nullptr) return;
            if (fromScratch) rackBody->resetLayout();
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
    // Height follows the rack's visible content so the full rack always fits without scrolling.
    const int rackW = kDesignW - 2 * kMargin;
    const int rackH = rackBody ? rackBody->preferredHeight(rackW) : 800;
    const int designH = juce::jmax(1015, rackH + kBodyTop + kBodyBottom + 2 * kMargin);

    // The display-fit down-scale comes from the WORST CASE — but since Story 7.3 that means every
    // module which MAY appear (Rack::maxHeight), not every module that exists. Deriving it from
    // what is on screen right now made the editor grow and shrink on every preset change (a preset
    // reveals the modules it enables): visibly jumpy, which is what PR #27 fixed. Measuring the
    // may-appear set keeps that property — revealing only ever ADDS to the visible set, so preset
    // switching cannot oscillate — while giving the height back when the user hides a module, which
    // the old "count everything" rule never did.
    //
    // The floor is DERIVED, not a magic number: never render smaller than 1:1 in physical pixels.
    // On a desktop at 150 % that is 1/1.5 = 0.667 — and 0.65 is exactly where the maintainer says
    // the rack stops being readable (2026-08-09). At 100 % it is 1.0, at 125 % it is 0.8. Below
    // this JASS would be smaller than an unscaled UI, which is not a trade worth making.
    //
    // Measured on the display the WINDOW IS ON, not the primary one — those are the same thing only
    // on a single-monitor desk. On the maintainer's (JASS on a 5120x2160 at 150 %, primary elsewhere)
    // the scale was being derived from a screen the window had never touched.
    if (auto* disp = EditorGeom::displayFor(getScreenBounds()))
    {
        const auto ua = disp->userBounds;        // excludes the taskbar
        lastFitDisplay = ua;                     // so the timer can spot a move to another screen
        lastFitDisplayScale = disp->scale;
        const double minScale = juce::jlimit(0.5, 1.0, 1.0 / juce::jmax(1.0, (double) disp->scale));
        const int worstRackH = rackBody ? rackBody->maxHeight(rackW) : rackH;
        const int worstH = juce::jmax(1015, worstRackH + kBodyTop + kBodyBottom + 2 * kMargin);
        const double sH = (ua.getHeight() - kChrome) / (double) worstH;
        const double sW =  ua.getWidth()             / (double) kDesignW;
        fitScale = juce::jlimit(minScale, 1.0, juce::jmin(sH, sW));
    }
    else if (fitScale <= 0.0)
        fitScale = 1.0;

    setTransform(fitScale < 0.999 ? juce::AffineTransform::scale((float) fitScale)
                                  : juce::AffineTransform());
    setSize(kDesignW, designH);
}

void SynthyEditor::showModulesMenu()
{
    if (! rackBody) return;
    // The reorderable customization list (Story 4.2) in a call-out anchored to the button.
    // Parent = nullptr (desktop) so the editor's auto-fit transform doesn't skew mouse coords.
    auto panel = std::make_unique<RackCustomizePanel>(*rackBody, currentLang);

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
        if (splitKeyDown && ! juce::KeyPress::isKeyCurrentlyDown ('3'))
            splitKeyDown = false;
        if (holdKeyDown && ! juce::KeyPress::isKeyCurrentlyDown (juce::KeyPress::returnKey))
            holdKeyDown = false;
        if (spaceKeyDown && ! juce::KeyPress::isKeyCurrentlyDown (juce::KeyPress::spaceKey))
            spaceKeyDown = false;
        for (int i = 0; i < 2; ++i)
            if (layerKeyDown[i] && ! juce::KeyPress::isKeyCurrentlyDown ('1' + i))
                layerKeyDown[i] = false;
    }

    // Story 7.6: while Shift is held every module ↺ shows "factory values" (amber + dot) — the
    // modifier has no event of its own for an unfocused rack, so it is polled with the timer.
    {
        const bool shift = juce::ModifierKeys::getCurrentModifiersRealtime().isShiftDown()
                        && juce::Process::isForegroundProcess();   // not Shift typed in another app (review)
        if (shift != shiftShownOnReset && rackBody != nullptr)
        {
            shiftShownOnReset = shift;
            rackBody->showFactoryReset (shift);
        }
    }

    // Dragged onto another monitor? Re-fit. Moving a window changes no bounds we already watch, so
    // without this the rack keeps the previous screen's scale — on a desk that mixes a 5120x2160 at
    // 150 % with a smaller display, that is the difference between fitting and being cut off. The
    // check itself is two comparisons; refitHeight (which re-measures the rack) runs only on a
    // real change.
    if (lastFitDisplayScale > 0.0)
        if (auto* disp = EditorGeom::displayFor (getScreenBounds()))
            if (disp->userBounds != lastFitDisplay || disp->scale != lastFitDisplayScale)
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
        // 22.14: a hidden KEYBOARD hides HOLD's switch too - nothing visible could end the drone.
        // (KEYBOARD switched off ends HOLD in the processor.)
        if (processor.isHoldOn() || processor.isHoldLeftOn())   // 22.18: both sides
            if (auto* f = rackBody ? rackBody->moduleById ("keyboard") : nullptr; f != nullptr && ! f->isVisible())
                processor.endHold();

        // Safety sweep for the computer-key notes: a key released while JASS is NOT the foreground
        // app sends us no event, so its note would hang. Releases only — starting a note still
        // requires a real key event, otherwise typing elsewhere would play JASS. Also drop
        // everything the moment we lose the foreground, mirroring what JUCE's own focusLost did.
        if (juce::Process::isForegroundProcess())
            updateComputerKeys (false);
        else
            releaseComputerKeys();

        // Same idea for the STEP SEQ preview (15.3): a knob moved by the wheel or the value box
        // never reports a drag end, so the note is closed on a timeout instead.
        if (auditionTicks > 0 && --auditionTicks == 0)
            stopAudition();

        // Show the running pattern on the keyboard (maintainer 2026-08-11): the sequencer's notes
        // bypass the keyboard state on purpose, so the display is fed from the processor's atomic.
        if (keyboard != nullptr)
            keyboard->setPatternNotes (processor.getSeqNote (0), processor.getSeqNote (1));   // 21.8: one per layer

        // Step pages (16.3), the FOLLOW auto-flip: while a pattern runs and FOLLOW is latched,
        // the shown page tracks the playhead's page. Editing wins — while the write cursor is
        // armed the display stays with the cursor (seqSetCursor moves it), so the flip is skipped.
        for (int l = 0; l < SynthyProcessor::kNumLanes; ++l)   // 21.8: each STEP SEQ its own pager
            if (seqFollow[(size_t) l] && ! (seqCursor >= 0 && seqCursorLane == l))
                if (const int p = seqPlayingPage (l); p >= 0 && p != seqShownPage[(size_t) l])
                    setSeqPage (l, p, false);
        // 16.6: so is PERC's - while its writing ring is set the page stays with the ring.
        if (percFollow && percRing < 0)
            if (const int p = percPlayingPage(); p >= 0 && p != percShownPage)
                setPercPage (p, false);

        // The STEP SEQ note boxes resolve their names over the root that actually sounds (15.6) —
        // re-text them whenever that reference moves: a new latch, a stopped one, an octave shift.
        {
            bool moved = false;
            for (int l = 0; l < SynthyProcessor::kNumLanes; ++l)
                if (const int ref = seqPitchReference (l); ref != seqRefShown[(size_t) l])
                {
                    seqRefShown[(size_t) l] = ref;
                    moved = true;
                }
            if (moved && rackBody != nullptr)
                rackBody->refreshNamedReadouts();
        }

        // Recording a figure (15.4): parameters are written HERE, on the message thread, from the
        // note handleNoteOn parked — that callback runs on the audio thread for hardware MIDI.
        // Switching STEP SEQ off ends the recording, so an armed cursor can never outlive its module.
        for (int l = 0; l < SynthyProcessor::kNumLanes; ++l)   // 21.8: the cursor's own STEP SEQ
        {
            const juce::String pre = l == 0 ? juce::String() : juce::String (Modules::kLayerBPrefix);
            const bool seqOnNow = *apvts.getRawParameterValue (pre + Parameters::ID::seqOn) >= 0.5f;
            if (seqCursor >= 0 && seqCursorLane == l)
            {
                // AC6 ends the recording when the module is SWITCHED — off AND on (maintainer
                // 2026-11-23: off and on again must leave entry for sure; a step clicked to listen
                // while the module was off had re-armed the ring, and switching on kept it, so the
                // next key landed on that step). Being off is no reason on its own: writing a figure
                // into a silent sequencer is a sane way to work (and the only quiet one).
                if (seqOnLast[(size_t) l] != seqOnNow)
                    seqStopCursor();
                else if (const int pending = seqPendingNote.exchange (-1); pending >= 0)
                {
                    // 22.20: a pinned keyboard's key writes into its own layer's figure only.
                    if (((pending & kSeqPendingFromB) == 0 || seqCursorLane == 1) && ((pending & kSeqPendingFromA) == 0 || seqCursorLane == 0))
                        seqWriteNote (pending & 127);
                }
            }
            seqOnLast[(size_t) l] = seqOnNow;
        }
        // 16.6: PERC's writing ring ends when PERC is switched (off or on - the STEP SEQ rule;
        // arming it while off is allowed) and when LEN falls to or below its step.
        {
            const bool percOnNow = *apvts.getRawParameterValue (Parameters::ID::percOn) >= 0.5f;
            // ...and when PERC is hidden (MODULES) or its grid is gone: an unseen ring must not
            // keep taking the arrows, ENTER and SPACE.
            if (percRing >= 0
                && (percGrid == nullptr || ! percGrid->isShowing() || percOnNow != percOnLast
                    || percRing >= (int) *apvts.getRawParameterValue (Parameters::ID::percLength)))
                percStopRing();
            percOnLast = percOnNow;
        }

        // A modal popup (MODULES call-out, a combo dropdown, …) grabs the keyboard focus, so
        // computer-key playing pauses while it's open. When it closes, hand focus back to the
        // on-screen keyboard so playing resumes without an extra click — but NOT while the user
        // is typing in a value box (a TextEditor has focus then). Edge-triggered on modal-close.
        const bool modalOpen = juce::Component::getCurrentlyModalComponent() != nullptr;
        if (keyboardPlayable && modalWasOpen && ! modalOpen
            && dynamic_cast<juce::TextEditor*> (juce::Component::getCurrentlyFocusedComponent()) == nullptr)
            keyboard->grabKeyboardFocus();
        modalWasOpen = modalOpen;
    }

    // Story 12.6: the sample sets are preloaded on a background thread, so the SET combo has to
    // pick up entries as they land. Edge-triggered on the set COUNT — a plain int compare per
    // tick, and the re-list only happens while sets are still arriving (a few times at startup).
    if (const int sets = SampleBankStore::instance().getNumSets(); sets != shownSampleSets)
    {
        shownSampleSets = sets;
        if (rackBody)
        {
            if (auto* f = rackBody->moduleById("sampler"))
                f->refreshCombo(Parameters::ID::samplerSet);
            if (auto* f = rackBody->moduleById(juce::String(Modules::kLayerBPrefix) + "sampler"))   // layer B's (review)
                f->refreshCombo(juce::String(Modules::kLayerBPrefix) + Parameters::ID::samplerSet);
            // ...and PERC's KIT, for exactly the same reason. Without this its list stayed as it was
            // built — at startup that is EMPTY apart from "(no kit)" — so the combo could not show
            // the kit the patch was actually playing: the parameter pointed at a real set, the
            // resync skipped an item index the list did not have yet, and the box kept reading
            // "(no kit)" while the drums ran (maintainer 2026-08-11).
            if (auto* f = rackBody->moduleById("perc"))
                f->refreshCombo(Parameters::ID::percKit);
        }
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
    if (juce::Process::isForegroundProcess())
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
    const juce::uint32 now = juce::Time::getMillisecondCounter();
    constexpr juce::uint32 kDoublePressMs = 500;   // two presses within this window = "double press"
    for (int i = 0; i < 12; ++i)
    {
        const bool phys = juce::KeyPress::isKeyCurrentlyDown (juce::KeyPress::F1Key + i);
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
    if (splitKeyDown && ! juce::KeyPress::isKeyCurrentlyDown ('3')) splitKeyDown = false;
    if (holdKeyDown && ! juce::KeyPress::isKeyCurrentlyDown (juce::KeyPress::returnKey)) holdKeyDown = false;
    if (spaceKeyDown && ! juce::KeyPress::isKeyCurrentlyDown (juce::KeyPress::spaceKey)) spaceKeyDown = false;
    for (int i = 0; i < 2; ++i)
        if (layerKeyDown[i] && ! juce::KeyPress::isKeyCurrentlyDown ('1' + i))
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
        juce::NativeMessageBox::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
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
        juce::NativeMessageBox::showMessageBoxAsync(
            juce::MessageBoxIconType::WarningIcon,
            currentLang == "DE" ? "Laden fehlgeschlagen" : "Load failed",
            (currentLang == "DE"
                ? "\xe2\x80\x9e" + f.getFileNameWithoutExtension()
                      + "\xe2\x80\x9c konnte nicht geladen werden (defekt oder kein JASS-Preset)."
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
    seqStopCursor();
    percStopRing();   // 16.6: PERC's writing ring, likewise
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
        juce::NativeMessageBox::showMessageBoxAsync(
            juce::MessageBoxIconType::InfoIcon,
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
// buttons. They start at the system's last-used folder — transcriptions live in Downloads or a
// DAW project, never in the Presets folder.
void SynthyEditor::chooseMidiImport(int lane)
{
    presetChooser = std::make_unique<juce::FileChooser>(
        currentLang == "DE" ? "MIDI-Figur laden" : "Load MIDI figure",
        juce::File(), "*.mid;*.midi");
    auto flags = juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles;
    juce::Component::SafePointer<SynthyEditor> self (this);
    presetChooser->launchAsync(flags, [self, lane](const juce::FileChooser& fc)
    {
        if (self == nullptr) return;
        if (auto f = fc.getResult(); f != juce::File{})
            self->importMidiFigure(f, lane);
    });
}

void SynthyEditor::chooseMidiExport(int lane)
{
    presetChooser = std::make_unique<juce::FileChooser>(
        currentLang == "DE" ? "Figur als MIDI speichern" : "Save figure as MIDI",
        juce::File(), "*.mid");
    auto flags = juce::FileBrowserComponent::saveMode
               | juce::FileBrowserComponent::canSelectFiles
               | juce::FileBrowserComponent::warnAboutOverwriting;
    juce::Component::SafePointer<SynthyEditor> self (this);
    presetChooser->launchAsync(flags, [self, lane](const juce::FileChooser& fc)
    {
        if (self == nullptr) return;
        auto f = fc.getResult();
        if (f == juce::File{}) return;
        if (! f.hasFileExtension("mid;midi")) f = f.withFileExtension("mid");
        // Exports the FIGURE, not the patch: preset name and clean-state stay untouched —
        // writing a .mid does not make the .jass on disk any truer.
        if (! SeqMidiIO::exportFigure(self->processor.getAPVTS(), f, lane))
            juce::NativeMessageBox::showMessageBoxAsync(
                juce::MessageBoxIconType::WarningIcon,
                self->currentLang == "DE" ? "MIDI-Export fehlgeschlagen" : "MIDI export failed",
                (self->currentLang == "DE"
                    ? juce::String("Die Figur enth\xc3\xa4lt keine aktiven Steps oder die Datei ist nicht schreibbar.")
                    : juce::String("The figure has no active steps, or the file is not writable.")));
    });
}

// PERC's x2 (maintainer 2026-08-30): append the pattern behind itself and double LEN — the
// classic drum-machine "same bar again, then vary the copy". Capped at kMaxSteps; short of the
// cap it copies what still fits (a partial doubling beats a dead button), at the cap it does
// nothing. Cells go to the PatternStore (AD-14), LEN is still a parameter.
void SynthyEditor::doublePercPattern()
{
    namespace P = Parameters::ID;
    auto& a = processor.getAPVTS();
    auto& grid = processor.getPatterns().perc;
    const int len    = (int) *a.getRawParameterValue(P::percLength);
    const int newLen = juce::jmin(2 * len, (int) PercSequencer::kMaxSteps);
    if (newLen <= len)
        return;
    for (int l = 0; l < PercSequencer::kLanes; ++l)
        for (int s = 0; s + len < newLen; ++s)
            grid.setVelocity(l, s + len, grid.velocity(l, s));   // 22.10: a recorded hit keeps its strength
    if (auto* lp = a.getParameter(P::percLength))
        lp->setValueNotifyingHost(lp->convertTo0to1((float) newLen));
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
                why = de ? juce::String("verwendet SMPTE-Zeitformat \xe2\x80\x93 nicht unterst\xc3\xbctzt.")
                         : juce::String("uses SMPTE time format \xe2\x80\x93 not supported.");
                break;
            case SeqMidiIO::Error::noNotes:
                why = de ? juce::String("enth\xc3\xa4lt keine Noten.")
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
        juce::NativeMessageBox::showMessageBoxAsync(
            juce::MessageBoxIconType::WarningIcon,
            de ? "MIDI-Import fehlgeschlagen" : "MIDI import failed",
            "\xe2\x80\x9e" + f.getFileNameWithoutExtension() + "\xe2\x80\x9c " + why);
        return;
    }
    // Same hygiene as a preset load: an armed write cursor belongs to the figure that is gone.
    seqStopCursor();
}

// PERC's LOAD MIDI / SAVE MIDI (story 16.5): the same gesture as STEP SEQ's, the file a plain drum
// MIDI file. Only the grid travels; kit, lane NOTE / AMP / PAN and the rest of the patch stay.
void SynthyEditor::choosePercMidiImport()
{
    presetChooser = std::make_unique<juce::FileChooser>(
        currentLang == "DE" ? "MIDI-Beat laden" : "Load MIDI beat",
        juce::File(), "*.mid;*.midi");
    auto flags = juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles;
    juce::Component::SafePointer<SynthyEditor> self (this);
    presetChooser->launchAsync(flags, [self](const juce::FileChooser& fc)
    {
        if (self == nullptr) return;
        if (auto f = fc.getResult(); f != juce::File{})
            self->importPercMidi(f);
    });
}

void SynthyEditor::choosePercMidiExport()
{
    presetChooser = std::make_unique<juce::FileChooser>(
        currentLang == "DE" ? "Beat als MIDI speichern" : "Save beat as MIDI",
        juce::File(), "*.mid");
    auto flags = juce::FileBrowserComponent::saveMode
               | juce::FileBrowserComponent::canSelectFiles
               | juce::FileBrowserComponent::warnAboutOverwriting;
    juce::Component::SafePointer<SynthyEditor> self (this);
    presetChooser->launchAsync(flags, [self](const juce::FileChooser& fc)
    {
        if (self == nullptr) return;
        auto f = fc.getResult();
        if (f == juce::File{}) return;
        if (! f.hasFileExtension("mid;midi")) f = f.withFileExtension("mid");
        // The beat, not the patch: preset name and clean state stay untouched (as 15.8's export).
        if (! SeqMidiIO::exportPerc(self->processor.getAPVTS(), f, self->processor.getRunningBpm()))
            juce::NativeMessageBox::showMessageBoxAsync(
                juce::MessageBoxIconType::WarningIcon,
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
        juce::NativeMessageBox::showMessageBoxAsync(
            juce::MessageBoxIconType::WarningIcon,
            de ? "MIDI-Import fehlgeschlagen" : "MIDI import failed",
            fileName + why);
        return;
    }
    processor.setPercRecording(false);   // a take must not overdub into the loaded beat
    percStopRing();                      // 16.6: the ring belongs to the beat that is gone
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
        juce::NativeMessageBox::showMessageBoxAsync(
            juce::MessageBoxIconType::InfoIcon,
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
        juce::NativeMessageBox::showMessageBoxAsync(
            juce::MessageBoxIconType::InfoIcon,
            currentLang == "DE" ? "Preset fehlt" : "Preset missing",
            (currentLang == "DE"
                ? "\xe2\x80\x9e" + name + "\xe2\x80\x9c gibt es nicht mehr \xe2\x80\x94 die Belegung von F"
                      + juce::String(slot + 1) + " wird entfernt."
                : "\"" + name + "\" no longer exists \xe2\x80\x94 clearing the F"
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
    presetChooser = std::make_unique<juce::FileChooser>(
        (currentLang == "DE" ? "Preset auf F" : "Assign preset to F") + juce::String(slot + 1),
        PresetIO::presetsFolder(), "*.jass");
    auto chooserFlags = juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles;
    juce::Component::SafePointer<SynthyEditor> self (this);
    presetChooser->launchAsync(chooserFlags, [this, self, slot](const juce::FileChooser& fc)
    {
        if (self == nullptr) return;   // editor closed while the dialog was open (then `this` is valid below)
        auto f = fc.getResult();
        if (f == juce::File{}) return;
        const auto name = f.getFileNameWithoutExtension();

        // The bank stores only the NAME and re-resolves it inside the Presets folder at trigger time.
        // So a file picked from ELSEWHERE would silently resolve to a different (or missing) preset —
        // reject anything outside the Presets folder and say why.
        if (f.getParentDirectory() != PresetIO::presetsFolder())
        {
            juce::NativeMessageBox::showMessageBoxAsync(
                juce::MessageBoxIconType::InfoIcon,
                currentLang == "DE" ? "Ordner" : "Folder",
                (currentLang == "DE"
                    ? juce::String("Bitte ein Preset aus dem Presets-Ordner w\xc3\xa4hlen.")
                    : juce::String("Please choose a preset from the Presets folder.")));
            return;
        }

        // No duplicate assignments: the same preset must not sit on two keys. If it is already
        // on another slot, reject (keep everything as-is) and say where it lives.
        for (int other = 0; other < (int) presetSlots.size(); ++other)
            if (other != slot && presetSlots[(size_t) other] == name)
            {
                juce::NativeMessageBox::showMessageBoxAsync(
                    juce::MessageBoxIconType::InfoIcon,
                    currentLang == "DE" ? "Bereits belegt" : "Already assigned",
                    (currentLang == "DE"
                        ? "\xe2\x80\x9e" + name + "\xe2\x80\x9c liegt bereits auf F" + juce::String(other + 1)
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
        const bool down = juce::KeyPress::isKeyCurrentlyDown (k.key.getKeyCode());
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

// The root a step's semitone offset resolves against — for the preview, for writing by playing,
// and for the note names in the boxes, so all three always agree with the figure itself (15.6).
// While a figure is LATCHED that is the latched root: clicking a step then sounds exactly what the
// running loop plays there (before, the preview stayed in the keyboard's key while the pattern ran
// transposed — no way to build a melody by ear, maintainer 2026-08-23). Without a latch it is the
// computer keyboard's current C, moving with the Up/Down octave keys as before.
int SynthyEditor::seqPitchReference(int lane) const
{
    return processor.isSeqLatched(lane) ? processor.getSeqLatchRoot(lane) : 12 * kbBaseOctave;
}

// Sound the step that is being edited (Story 15.3). A step's value is a number of SEMITONES, so it
// needs a reference pitch: seqPitchReference() — the root the figure actually sounds at.
//
// It rides its own MIDI channel. Channel 1 would be swallowed: while STEP SEQ (or the ARP) runs the
// processor drops every channel-1 note so that only the pattern sounds — precisely the moment a
// preview is wanted. Velocity is the 100 the sequencer itself emits, or the preview would be louder
// than the step it previews.
void SynthyEditor::stopAudition()
{
    if (auditionNote >= 0)
        processor.getKeyboardState().noteOff(auditionChannel, auditionNote, 0.0f);
    auditionNote  = -1;
    auditionTicks = 0;
}

void SynthyEditor::auditionStep(int lane, int semitones, bool sounding, bool accented)
{
    auto& state = processor.getKeyboardState();
    // 21.8: each layer's preview channel — the router sends it to that layer, so a step of B's
    // STEP SEQ sounds through B, whatever the selection.
    const int ch = SynthyProcessor::auditionChannelOf(lane);
    if (! sounding)
    {
        stopAudition();
        return;
    }
    const int note = juce::jlimit(0, 127, seqPitchReference(lane) + semitones);
    if (note != auditionNote || accented != auditionAccented || ch != auditionChannel)   // accent change re-triggers too (15.2)
    {
        if (auditionNote >= 0)
            state.noteOff(auditionChannel, auditionNote, 0.0f);   // re-trigger: a drag scrubs the scale
        // 100 is what the sequencer emits for a plain step; an ACCENTED one plays hot (127),
        // so the preview sounds exactly like the figure will (15.2).
        state.noteOn(ch, note, accented ? 1.0f : 100.0f / 127.0f);
        auditionNote = note;
        auditionChannel = ch;
        auditionAccented = accented;
    }
    auditionTicks = 24;   // ~0.8 s at the editor's 30 Hz — the wheel and the value box have no
                          // drag end, and a hanging note is worse than a short one
}

// The GATE row's preview (maintainer 2026-10-10: turning a gate knob sounded a note of always the
// same length, so the value could not be judged by ear). The step's pitch is played for gate% of
// the step length the processor last resolved (SYNC against the tempo, or RATE) — the length the
// figure itself will give the note. TIE and SLIDE have no second step to run into here, so they
// sound as one full step. Always a fresh attack: hearing the length means hearing it end.
void SynthyEditor::auditionStepGated(int lane, int semitones, bool accented, int gate)
{
    stopAudition();   // re-trigger: a note still sounding would just be extended
    auditionStep(lane, semitones, true, accented);
    const double frac  = gate >= StepPattern::kGateTie ? 1.0 : juce::jlimit(5, 100, gate) / 100.0;
    const double hold  = frac * juce::jmax(0.02, processor.getSeqStepSeconds(lane));
    auditionTicks = juce::jmax(1, juce::roundToInt(hold * 30.0));   // the timer runs at 30 Hz
}

// --- Writing a figure by playing it (Story 15.4) -------------------------------------------------
// The cursor is the step the next played note lands in. It is UI state only: no parameter, nothing
// persisted (AC9). Setting it also arms the processor, which then stops looking for a root note —
// otherwise every key entered would restart and transpose the figure while it is being written.
void SynthyEditor::seqSetCursor(int lane, int step)
{
    if (step == seqCursor && lane == seqCursorLane)
        return;
    if (lane != seqCursorLane)   // 21.8: one cursor — taking it into another STEP SEQ ends the old one
    {
        processor.setSeqRecordArmed(seqCursorLane, false);
        seqPendingNote.store(-1);   // a note parked for the old figure must not land in the new one (review)
    }
    seqCursorLane = lane;
    seqCursor = step;
    processor.setSeqRecordArmed(lane, seqCursor >= 0);
    if (seqCursor < 0)
        seqPendingNote.store(-1);   // drop anything parked between the last note and the stop
    else
    {
        processor.setPercRecording(false);   // 22.10: one recording at a time
        percRing = -1;                       // 16.6: one writing ring at a time
    }
    // Step pages (16.3): editing wins over the playhead — the shown page follows the cursor
    // across a 48-step boundary (a write running past page A continues visibly on page B).
    // Not a manual page pick: FOLLOW stays latched and resumes once the cursor stops.
    if (seqCursor >= 0)
        setSeqPage(lane, seqCursor / StepSequencer::kPageSteps, false);
}

// Story 22.6: the controller's Record toggles step recording in the focused layer's STEP SEQ (A+B:
// A) — the cursor on step 1, or away; its Stop takes the cursor away too. The processor only counts
// the presses (the cursor is editor state); two Record presses inside one tick cancel out.
void SynthyEditor::applyTransportRequests()
{
    // 22.7: function pads first, one press at a time - each reads the state the one before left.
    for (int t = 0; t < ControllerProfiles::kPadTargets; ++t)
    {
        const int requests = processor.getFunctionPadRequests (t);
        int& seen = padRequestSeen[(size_t) t];
        if (seen >= 0)
            // At most one full cycle (3 presses) per tick: a burst beyond that is a bounce or a
            // backlog, and a module must never race through record / play / stop unseen.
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
        return;
    }
    if (stops != transportStopSeen)
    {
        transportStopSeen = stops;
        if (seqCursor >= 0)
            seqStopCursor();
    }
    // 22.23: one counter per mark layer, A first (one cursor: B's press then acts on what A's left).
    for (int layer = 0; layer < 2; ++layer)
    {
        if (records[layer] == transportRecordSeen[layer])
            continue;
        const bool toggle = ((records[layer] - transportRecordSeen[layer]) & 1) != 0;
        transportRecordSeen[layer] = records[layer];
        // 22.10 (maintainer 2026-11-28): Record acts on the MARKED module - PERC marked: live
        // recording; otherwise step recording in STEP SEQ. 22.23: the mark is the pressing
        // keyboard's layer's, and the lane that layer (STEP SEQ, another module or none marked);
        // PERC only while it is that mark's ACTIVE module (a hidden PERC never records). Never both.
        const auto sel = processor.getControllerSelection (layer);
        if (toggle && sel.valid && sel.active && sel.entryId == "perc")
        {
            setPercRecording(! processor.isPercRecording());
            continue;
        }
        if (toggle)
        {
            const int lane = layer;
            const juce::String pre = lane == 0 ? juce::String() : juce::String (Modules::kLayerBPrefix);
            const bool seqOn = *processor.getAPVTS().getRawParameterValue (pre + Parameters::ID::seqOn) >= 0.5f;
            if (seqCursor >= 0 && seqCursorLane == lane)
                seqStopCursor();
            else if (seqOn)
            {
                // Recording starts from a standing transport (maintainer 2026-11-28: "muss auch
                // gleichzeitig stoppen"): what a Stop press does, minus its cursor removal - the
                // roots are remembered, so Play restarts the figure that was just written.
                processor.stopSeqLatch();
                processor.holdPerc (true);
                seqSetCursor (lane, 0);   // a cursor in the other layer is handed over (seqSetCursor)
            }
        }
    }
}

// Story 22.10: PERC live recording on / off (REC latch, or Record with PERC marked). Starting it
// takes STEP SEQ's write cursor away - one recording at a time. The processor refuses while PERC is
// off (the latch then stays dark and the cursor stays).
void SynthyEditor::setPercRecording(bool on)
{
    if (processor.setPercRecording(on) && on && seqCursor >= 0)
        seqStopCursor();
}

// Story 22.7: one function-pad press. It reads the module's ACTUAL state - a change by mouse, keys
// or Shift + pads counts - and moves on: stopped -> recording -> playing -> stopped. Switched off:
// nothing. STEP SEQ acts on its own layer only (the other one and PERC keep running); one recording
// at a time stays (seqSetCursor / setPercRecording end the other).
void SynthyEditor::stepFunctionPad(ControllerProfiles::PadTarget target)
{
    using CP = ControllerProfiles;
    const auto action = CP::padAction(processor.getFunctionPadState(target));
    if (action == CP::PadAction::None)
        return;
    if (target == CP::PadTarget::Perc)
    {
        if      (action == CP::PadAction::Record) setPercRecording(true);    // the pattern runs (22.10)
        else if (action == CP::PadAction::Play)   setPercRecording(false);   // recording ends, PERC runs on
        else                                      processor.holdPerc(true);  // the STOP latch
        return;
    }
    const int lane = target == CP::PadTarget::SeqB ? 1 : 0;
    if (action == CP::PadAction::Record)
    {
        processor.stopSeqLatch(lane);   // it stands already ("stopped"); its root stays remembered
        seqSetCursor(lane, 0);          // step recording from step 1
    }
    else if (action == CP::PadAction::Play)
    {
        // The root it runs on, else the one it stopped on, else the one the keys were written
        // against - so it plays what was entered.
        const int root = CP::seqPlayRoot(processor.getSeqLatchRoot(lane), processor.getSeqResumeRoot(lane),
                                         seqPitchReference(lane));
        seqSetCursor(lane, -1);
        if (! processor.isSeqLatched(lane))
            processor.startSeqLatch(lane, root);
    }
    else
        processor.stopSeqLatch(lane);   // root remembered for Play
}

// --- Step pages (16.3) ---------------------------------------------------------------------------
// The shown page is view state the ModuleFrames poll (they rebuild their step cells against the
// new page's params); PERC's grid gets its window pushed directly. A MANUAL pick — a page button —
// pauses FOLLOW (the Logic/Cubase catch convention): the display must never flip away under an
// editing cursor. Re-latching FOLLOW (setFollow true) jumps to the playing page and resumes.
int SynthyEditor::seqPlayingPage(int lane) const
{
    const int s = processor.getSeqStep(lane);
    return s >= 0 ? s / StepSequencer::kPageSteps : -1;
}

int SynthyEditor::percPlayingPage() const
{
    const int s = processor.getPercStep();
    return s >= 0 ? s / PercSequencer::kPageSteps : -1;
}

void SynthyEditor::setSeqPage(int lane, int page, bool manual)
{
    seqShownPage[(size_t) lane] = juce::jlimit(0, StepSequencer::kMaxSteps / StepSequencer::kPageSteps - 1, page);
    if (manual)
        seqFollow[(size_t) lane] = false;
}

void SynthyEditor::setPercPage(int page, bool manual)
{
    percShownPage = juce::jlimit(0, PercSequencer::kMaxSteps / PercSequencer::kPageSteps - 1, page);
    if (manual)
        percFollow = false;
    if (percGrid != nullptr)
        percGrid->setPageOffset(percShownPage * PercSequencer::kPageSteps);
}

// Write the played note into the cursor's step and move on. The value is the offset from
// seqPitchReference() — the SAME reference auditionStep previews with (15.3), so what a knob
// sounds and what a key writes agree. With a latch running that means WYSIWYG: the keys played
// into the figure are exactly the notes the figure then plays (15.6).
void SynthyEditor::seqWriteNote(int midiNote)
{
    if (seqCursor < 0 || seqCursor >= StepSequencer::kMaxSteps)
        return;
    auto& fig       = processor.getPatterns().steps[(size_t) seqCursorLane];   // the figure is content (AD-14)
    const int semis = juce::jlimit(-24, 24, midiNote - seqPitchReference(seqCursorLane));

    fig.setPitch(seqCursor, semis);
    // A written step is not a rest (AC3) — a figure entered by playing must sound without a
    // second pass over 32 switches.
    fig.setOn(seqCursor, true);

    auditionStep(seqCursorLane, semis, true);   // hear what was just written, through 15.3's one preview path
    seqAdvanceCursor();
}

// SPACE: this step stays silent. Skipping has to SWITCH THE STEP OFF, not merely step over it —
// after ↺ every step is on at offset 0, so a step passed by without a word would play the root
// rather than rest (maintainer 2026-08-11). The pitch is left alone, so switching the step back on
// restores whatever was written there before.
void SynthyEditor::seqSkipStep()
{
    if (seqCursor < 0)
        return;
    processor.getPatterns().steps[(size_t) seqCursorLane].setOn(seqCursor, false);
    seqAdvanceCursor();
}

// ENTER / Shift+ENTER (15.9): SPACE's counterpart - this step plays, with the note it keeps, and
// the cursor moves on. ENTER makes it plain (an accented step loses its accent - no other key
// removes one), Shift+ENTER accented. Pitch and GATE stay as they are. The accent is written
// before the switch, as the corner switch does, so the audio thread never plays a stale accent.
// The preview is the gated one: a fresh attack at the step's own length, so two neighbouring
// steps on the same pitch sound as two notes, not one long one.
void SynthyEditor::seqKeepStep(bool accent)
{
    if (seqCursor < 0 || seqCursor >= StepSequencer::kMaxSteps)
        return;
    auto& fig = processor.getPatterns().steps[(size_t) seqCursorLane];
    fig.setAccent(seqCursor, accent);
    fig.setOn(seqCursor, true);
    auditionStepGated(seqCursorLane, fig.pitch(seqCursor), accent, fig.gate(seqCursor));
    seqAdvanceCursor();
}

// Next step — past LEN back to step 1 (maintainer test 2026-12-14: a figure is a loop, the second
// pass writes on; ESC ends the writing). Before, it stopped after LEN (15.4 AC6).
void SynthyEditor::seqAdvanceCursor()
{
    if (seqCursor < 0)
        return;
    const juce::String pre = seqCursorLane == 0 ? juce::String() : juce::String (Modules::kLayerBPrefix);
    const int len  = (int) *processor.getAPVTS().getRawParameterValue(pre + Parameters::ID::seqLength);
    const int next = seqCursor + 1;
    seqSetCursor(seqCursorLane, (next >= len || next >= StepSequencer::kMaxSteps) ? 0 : next);
}

// --- PERC's writing ring (Story 16.6) -------------------------------------------------------------
// One cell the keys edit: its lane is the selected lane (percLane - the knobs below edit it too),
// its step lives here. Set by Shift + click on a cell; ENTER / Shift + ENTER / SPACE write and move
// on, BACKSPACE takes back, the arrows move it, ESC ends it. One ring in the rack: setting this one
// ends STEP SEQ's cursor (and seqSetCursor ends this one). REC is left alone - both write the same
// lock-free cells.
void SynthyEditor::percSetRing(int step)
{
    percRing = step < 0 ? -1 : juce::jlimit(0, PercSequencer::kMaxSteps - 1, step);
    if (percRing < 0)
        return;
    if (seqCursor >= 0)
        seqStopCursor();
    percRingReveal();
}

int SynthyEditor::percRingLane() const
{
    return juce::jlimit(0, PercSequencer::kLanes - 1,
                        juce::roundToInt(processor.getAPVTS().getRawParameterValue(Parameters::ID::percLane)->load()) - 1);
}

// The page follows the ring (not a manual pick: FOLLOW stays latched and resumes when the ring
// ends), and so does the shown half - also after a half arrow or a page button looked elsewhere.
void SynthyEditor::percRingReveal()
{
    if (percRing < 0)
        return;
    setPercPage(percRing / PercSequencer::kPageSteps, false);
    if (percGrid != nullptr)
    {
        percGrid->showHalfOf(percRingLane());
        percGrid->repaint();
    }
}

// ENTER (127), Shift + ENTER (64) or SPACE (0): the ring's cell gets that strength and the ring moves
// one step on; past LEN back to step 1 (STEP SEQ's rule; ESC ends it). A hit set is heard as it will
// play - the soft one softer only while VEL plays strengths; a rest is silent.
void SynthyEditor::percRingWrite(int velocity)
{
    if (percRing < 0)
        return;
    const int lane = percRingLane();
    processor.getPatterns().perc.setVelocity(lane, percRing, velocity);
    if (velocity > 0)
    {
        const bool velOn = processor.getAPVTS().getRawParameterValue(Parameters::ID::percVel)->load() > 0.5f;
        processor.auditionPercLane(lane, velOn ? velocity : 127);
    }
    const int len  = (int) *processor.getAPVTS().getRawParameterValue(Parameters::ID::percLength);
    const int next = percRing + 1;
    percSetRing((next >= len || next >= PercSequencer::kMaxSteps) ? 0 : next);
    if (percGrid != nullptr)
        percGrid->repaint();
}

// The ring's keys besides ENTER (which keyPressed takes before HOLD). Called only while the ring is
// set. ↑ / ↓ are the one exception to the octave rule (maintainer 2026-12-14): they move the ring
// between the lanes - selecting the lane as a click on its name does, without its sound - and are
// always taken here, also on lane 1 / 8 where they go nowhere.
bool SynthyEditor::percRingKey(const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey)
    {
        percStopRing();
        if (percGrid != nullptr) percGrid->repaint();
        return true;
    }
    if (key == juce::KeyPress::upKey || key == juce::KeyPress::downKey)
    {
        const int lane = percRingLane();
        const int to   = lane + (key == juce::KeyPress::upKey ? -1 : 1);
        if (to >= 0 && to < PercSequencer::kLanes && percGrid != nullptr)
            percGrid->selectLane(to);
        percRingReveal();
        return true;
    }
    if (key == juce::KeyPress::leftKey || key == juce::KeyPress::rightKey)
    {
        const int len = (int) *processor.getAPVTS().getRawParameterValue(Parameters::ID::percLength);
        const int last = juce::jlimit(0, PercSequencer::kMaxSteps - 1, len - 1);
        percSetRing(juce::jlimit(0, last, percRing + (key == juce::KeyPress::rightKey ? 1 : -1)));
        return true;
    }
    if (key == juce::KeyPress::backspaceKey)
    {
        if (percRing > 0)
        {
            percSetRing(percRing - 1);
            processor.getPatterns().perc.setVelocity(percRingLane(), percRing, 0);
        }
        percRingReveal();
        return true;
    }
    if (key == juce::KeyPress::spaceKey)
    {
        spaceKeyDown = true;   // a SPACE held on after the ring ends must not stop a latch or pluck
        percRingWrite(0);
        return true;
    }
    return false;
}

// MidiKeyboardState calls this on the AUDIO thread for hardware MIDI (the state is pumped from
// processBlock), so nothing is written here — the note is parked and the 30 Hz timer picks it up on
// the message thread. Our own preview channel and the HOLD drone are not played notes.
void SynthyEditor::handleNoteOn(juce::MidiKeyboardState*, int midiChannel, int midiNote, float)
{
    if (seqCursor < 0)
        return;
    if (midiChannel == SynthyProcessor::kAuditionChannel || midiChannel == SynthyProcessor::kAuditionChannelB
        || midiChannel == SynthyProcessor::kDroneChannel)
        return;
    // 22.20: a pinned keyboard's key is marked - the timer writes it into its own layer's figure only.
    const int pin = processor.pinOfChannel (midiChannel);
    seqPendingNote.store((midiNote & 127) | (pin == SynthyProcessor::kPinB ? kSeqPendingFromB : pin == SynthyProcessor::kPinA ? kSeqPendingFromA : 0));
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
        && seqCursor >= 0)
    {
        holdKeyDown = true;
        seqKeepStep(mods.isShiftDown());
        return true;
    }
    // 16.6: PERC's writing ring takes ENTER the same way - a hit at full strength (Shift: a soft
    // one, 64) and on to the next step; holdKeyDown for the same auto-repeat reason.
    if (key.getKeyCode() == juce::KeyPress::returnKey
        && ! (mods.isCtrlDown() || mods.isAltDown() || mods.isCommandDown())
        && percRing >= 0)
    {
        holdKeyDown = true;
        percRingWrite(mods.isShiftDown() ? 64 : 127);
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
        auto* f = rackBody ? rackBody->moduleById ("keyboard") : nullptr;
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
    // ESC ends figure-writing (15.4). Entry is cheap by design — every touch of a step knob moves
    // the cursor there (AC7) — but until now the only exits were writing past the pattern's end or
    // switching the module off. Tuning a step by ear left the sequencer armed indefinitely, with
    // every played key overwriting the figure. ESC is the universal "stop editing" key.
    if (key == juce::KeyPress::escapeKey && seqCursor >= 0)
    {
        seqStopCursor();
        return true;
    }
    // 16.6: PERC's writing ring - ESC, the four arrows, BACKSPACE, SPACE. Before the octave keys
    // (↑ / ↓ move the ring between the lanes while it is set) and before every other SPACE meaning.
    if (percRing >= 0 && percRingKey(key))
        return true;
    // ← / → move the write cursor without touching the figure (15.6): step back to fix a slip,
    // step forward to leave steps as they are. Like SPACE, the keys are only claimed while a
    // figure is being written — outside of that they keep whatever meaning they have elsewhere.
    if ((key == juce::KeyPress::leftKey || key == juce::KeyPress::rightKey) && seqCursor >= 0)
    {
        const juce::String pre = seqCursorLane == 0 ? juce::String() : juce::String (Modules::kLayerBPrefix);
        const int len  = (int) *processor.getAPVTS().getRawParameterValue(pre + Parameters::ID::seqLength);
        const int last = juce::jmin(len, (int) StepSequencer::kMaxSteps) - 1;
        const int dir  = (key == juce::KeyPress::rightKey) ? 1 : -1;
        seqSetCursor(seqCursorLane, juce::jlimit(0, last, seqCursor + dir));
        return true;
    }
    // Backspace takes back the last entry: cursor back one step AND that step switched off. The
    // pitch survives (the SPACE rule), so re-writing or re-enabling the step restores it. On the
    // first step there is nothing to take back — the key is consumed, nothing changes.
    if (key == juce::KeyPress::backspaceKey && seqCursor >= 0)
    {
        if (seqCursor > 0)
        {
            const int prev = seqCursor - 1;
            seqSetCursor(seqCursorLane, prev);
            processor.getPatterns().steps[(size_t) seqCursorLane].setOn(prev, false);
        }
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
    // While a figure is being recorded (15.4) SPACE means "leave this step empty and move on".
    // It takes precedence over the Karplus pluck below: during recording the whole keyboard is a
    // writing surface, and a rest is the one thing no note key can express.
    if (key == juce::KeyPress::spaceKey && seqCursor >= 0)
    {
        spaceKeyDown = true;   // 16.6: see below
        seqSkipStep();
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
        if (auto* f = rackBody ? rackBody->moduleById("stringkarplus") : nullptr)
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

// The editor carries a display-fit down-scale (AD-12) that shrinks EVERY child — on a 1440 px
// display that is 0.65, which renders the panel's 14 pt body type at about 9 pt: help you need
// reading glasses for. The panel is a plain overlay, so it can simply cancel the transform and
// draw at true pixel size. Both helpers below exist so the two callers agree on the size the
// panel actually occupies on screen (kWidth is its UNSCALED width).
// Fill the panel and pick the geometry it is shown at. Text size stays at full magnification —
// readability is the whole point of opting out of the auto-fit scale. What varies is the shape:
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

void SynthyEditor::buildRack()
{
    // TEMP (Story 1.3): a throwaway population to verify the grid engine, zone headers
    // and shared look at the fixed 1920×1200 target. It mirrors the mockup census
    // (≈10×S, 6×M, 4×L) and binds REAL Parameters::ID values so the frames' APVTS
    // attachments resolve. Story 1.5 replaces this with the real module descriptors.
    using namespace rack;
    auto& apvts = processor.getAPVTS();
    // MASTER BUS is the top row (first zone), then the three main zones below it.
    rackBody = std::make_unique<Rack>(apvts, Rack::kDefaultCols,
        std::vector<Rack::Zone>{ Rack::Zone::MasterBus, Rack::Zone::Generators,
                                 Rack::Zone::Modulation, Rack::Zone::Processing,
                                 Rack::Zone::Visualization, Rack::Zone::Input });

    namespace P = Parameters::ID;

    // Per-generator PAN gating (Epic 10 follow-up). In Mono and Pseudo-Stereo the voice renders
    // SINGLE-channel — positionToGains collapses to gain 1.0 and the pan VALUE is never read — so
    // every PAN knob is inert in those two modes. Left looking live it actively misleads, because PAN
    // is the one control that makes Stereo-Pan / Binaural / Kunstkopf differ from each other at all:
    // with every generator centred those three modes render identical mono, since there is no
    // direction to place. So grey the knobs out where they do nothing. Applied centrally on the way
    // into the rack, which also covers the hand-built bodies (KARPLUS, WAVETABLE) and any PAN
    // parameter added later; an explicit per-knob predicate (STEREO's WIDTH/TIME) is never overwritten.
    auto* outModeRaw = apvts.getRawParameterValue (P::outputMode);
    auto panKnobsActive = [outModeRaw]
    {
        const int m = (int) outModeRaw->load();
        return m != (int) OutputMode::Mono && m != (int) OutputMode::PseudoStereo;
    };
    // AD-16 (Story 21.6): two frame sets for the PATCH modules. Every patch module below is built
    // by a `patch` builder: it runs once now for layer A (pre = "") and once more at the end of
    // this function for layer B (pre = "b"), where `lid(pre, id)` prefixes the patch params and
    // leaves instrument params (STEREO's outputMode, …) alone. Lambdas that read a param at run
    // time capture `pre` BY VALUE, so A's frames keep A's ids after B's pass. B's frames go to
    // Rack::addLayerBModule: placed by A's layout entry, shown while B is focused.
    juce::String pre;
    std::vector<std::function<void()>> patchBuilders;
    auto patch = [&patchBuilders] (std::function<void()> build) { build(); patchBuilders.push_back (std::move (build)); };
    auto LS = [&pre] (ModuleSpec m)   // a patch module's spec with layer B's ids
    {
        if (pre.isEmpty() || ! m.layered) return m;
        for (auto& p : m.params) p.id = lid (pre, p.id);
        if (m.enableParamId.isNotEmpty()) m.enableParamId = lid (pre, m.enableParamId);
        for (auto& id : m.bodyOrder) if (id.isNotEmpty() && ! id.startsWith ("step:")) id = lid (pre, id);
        return m;
    };

    auto addRackModule = [this, panKnobsActive, &pre] (ModuleDescriptor d)
    {
        for (auto& el : d.body)
            if (auto* k = std::get_if<Knob> (&el))
                if (k->activeWhen == nullptr && k->paramId.endsWith ("Pan"))
                    k->activeWhen = panKnobsActive;
        if (pre.isEmpty())
        {
            rackBody->addModule (std::move (d));
            return;
        }
        const auto aId = d.id;                      // layer B: same module, "b" id, A's help,
        if (d.helpId.isEmpty()) d.helpId = aId;     // placed by A's layout entry
        d.id = pre + aId;
        rackBody->addLayerBModule (aId, std::move (d));
    };

    // small builders to keep the descriptor list readable
    auto K = [](juce::String id, juce::String lbl) { return Knob{ std::move(id), std::move(lbl) }; };
    auto C = [](juce::String id, juce::String lbl, juce::StringArray items)
             { return Combo{ std::move(id), std::move(lbl), std::move(items) }; };
    // Story 1.4 (verification wiring; folded into the real descriptors in 1.5/2.2):
    // a knob tagged as an LFO ring target …
    auto Kmod = [](juce::String id, juce::String lbl, ModTarget mt)
             { Knob k{ std::move(id), std::move(lbl) }; k.modTarget = mt; return k; };
    // (Kfreq — the FREQ display-transform helper — is now in OscSpecs.h via freqDisplay.)

    // A free-running knob is meaningless while its module is tempo-synced: SYNC other than "Free"
    // means the division decides and the DSP ignores the knob entirely. Grey it out instead of
    // leaving it sitting there looking live (user 2026-08-10) - the same treatment STEREO's
    // WIDTH/TIME get outside Pseudo-Stereo. Index 0 is "Free" (SyncDivision::kNames), so the knob
    // is active exactly when the index is 0.
    auto greyWhenSynced = [&apvts] (ModuleDescriptor& d, const juce::String& knobId,
                                    const juce::String& syncParamId)
    {
        auto* sync = apvts.getRawParameterValue (syncParamId);
        for (auto& el : d.body)
            if (auto* k = std::get_if<Knob> (&el))
                if (k->paramId == knobId)
                    k->activeWhen = [sync] { return sync != nullptr && (int) sync->load() == 0; };
    };

    auto add = [&](Rack::Zone zone, SizeClass sc, ModuleType type, juce::String title,
                   juce::String enableParam, std::vector<BodyElement> body,
                   std::function<void()> onReset = {}, bool visualOnly = false,
                   bool defaultVisible = true)
    {
        ModuleDescriptor d;
        d.sizeClass = sc; d.type = type; d.visualOnly = visualOnly;
        d.defaultVisible = defaultVisible;   // false = hidden until switched on (stock rack = Init set)
        // Stable slug from the title (e.g. "OSC 1" -> "osc1") — the RackLayout key for
        // show/hide + drag-drop (AD-10). Derived once here so every module gets one.
        d.id = title.toLowerCase().retainCharacters("abcdefghijklmnopqrstuvwxyz0123456789");
        d.title = std::move(title);
        d.defaultZone = zone;   // AD-10: zone declared on the descriptor
        d.enableParam = std::move(enableParam); d.body = std::move(body);
        d.onReset = std::move(onReset);   // extra non-param reset (e.g. scope time-base)
        addRackModule(std::move(d));
    };


    // ---- MASTER BUS (top row; PROTOTYPE: decisions A+B) ----
    // Stereo becomes a normal module whose Enable IS stereoOn (no special-case header
    // chrome); Master is the new XS class (a single knob). Demonstrates "everything is a
    // module" before we formalise FR14 / the XS size class via correct-course.
    // COMPRESSOR: master-bus glue (runs on the summed mix in processBlock). id "compressor".
    // MASTER BUS — spec-driven (Modules::*). See Source/Modules/*Specs.h.
    // PRESETS quick-access bank (F1..F12): a custom panel the editor owns (like the scope/keyboard),
    // injected as a Display. The 12 slot assignments are a GLOBAL app setting (PresetIO), not
    // per-preset; they are loaded here and re-persisted whenever a slot is (re)assigned. Added
    // FIRST so it is the left-most MASTER BUS module (it is left-aligned; the others hug the right).
    {
        auto* panel = new PresetBankPanel();
        presetBank = panel;
        rackOwned.add(panel);
        presetSlots = PresetIO::loadPresetBanks();
        // Defensive: enforce uniqueness in case the file ever holds duplicates (hand-edited / older).
        // Keep the first occurrence, clear later ones; self-heal the file if anything changed.
        bool deduped = false;
        for (int a = 0; a < (int) presetSlots.size(); ++a)
            if (presetSlots[(size_t) a].isNotEmpty())
                for (int b = a + 1; b < (int) presetSlots.size(); ++b)
                    if (presetSlots[(size_t) b] == presetSlots[(size_t) a])
                    { presetSlots[(size_t) b].clear(); deduped = true; }
        if (deduped) PresetIO::savePresetBanks(presetSlots);
        panel->setAllAssignments(presetSlots);
        panel->onLoadSlot   = [this](int i) { triggerPresetSlot(i); };
        panel->onAssignSlot = [this](int i) { assignPresetSlot(i); };
        // The module's ↺ restores the factory F-key bank — the bank is this module's content,
        // and the header RESET reaches it through the sum of all module resets.
        add(Rack::Zone::MasterBus, SizeClass::W8H1, ModuleType::Processor, "PRESETS",
            P::presetBankOn, { Display{ panel, 8 } }, [this] { resetPresetBank(); });
    }

    addRackModule(makeModuleDescriptor(Modules::compressor()));
    // STEREO — spec-driven; the editor injects the per-knob relevance predicates (they read apvts
    // atomics, which a static spec can't capture). WIDTH/TIME drive the Haas widener, which ONLY
    // runs in Pseudo-Stereo; ROOM drives the Kunstkopf early-reflection stage (Story 10.4), which
    // ONLY runs in Kunstkopf — in every other output mode the DSP ignores them, so the knobs are
    // greyed out there instead of sitting there looking live.
    {
        auto d = makeModuleDescriptor(Modules::stereo());
        auto* mode = apvts.getRawParameterValue (P::outputMode);
        auto pseudoOnly    = [mode] { return (int) mode->load() == (int) OutputMode::PseudoStereo; };
        auto kunstkopfOnly = [mode] { return (int) mode->load() == (int) OutputMode::Kunstkopf; };
        for (auto& el : d.body)
            if (auto* k = std::get_if<Knob> (&el))
            {
                if (k->paramId == P::stereoWidth || k->paramId == P::stereoTime)
                    k->activeWhen = pseudoOnly;
                else if (k->paramId == P::hrtfRoom)
                    k->activeWhen = kunstkopfOnly;
            }
        addRackModule(std::move(d));
    }
    addRackModule(makeModuleDescriptor(Modules::master()));

    // LAYERS (AD-16, Story 21.6; maintainer 2026-11-16: "der Layer Block ist ein Modul und gehört
    // auf den MasterBus") — an instrument module: which layer the rack edits (A, B or both =
    // linked editing), B ON, LAYER/SPLIT with the split point (+ LEARN: the next played key), each
    // layer's level and balance. Loading a preset into a layer is the header's LOAD, which follows
    // the A/B selection (maintainer 2026-11-16) — no extra load/copy buttons here. No module
    // enable: A's level and the selection matter with B off too, so nothing here may dim.
    {
        ModuleDescriptor d;
        d.id = "layers"; d.title = "LAYERS";
        d.pinnedOnReset = true;   // back on screen after every reset (maintainer 2026-11-16)
        d.sizeClass = SizeClass::W10H1; d.type = ModuleType::Processor;
        d.defaultZone = Rack::Zone::MasterBus;
        auto* selector = new LayerSelector (apvts);
        selector->getProperties().set ("noControllerTouch", true);   // 22.23: switching the view marks nothing
        rackOwned.add (selector);
        layerSelector = selector;   // keys 1 / 2 press its buttons
        Knob split = K (P::splitNote, "SPLIT");
        split.alwaysFine = true;   // a key is aimed at, one semitone at a time (maintainer 2026-11-16)
        split.textFromValue = [] (double v) { return juce::MidiMessage::getMidiNoteName (juce::roundToInt (v), true, true, 4); };
        split.tooltipFromValue = [] (double v)
        {
            const int n = juce::roundToInt (v);
            return juce::MidiMessage::getMidiNoteName (n, true, true, 4) + juce::String::fromUTF8 (" \xc2\xb7 ") + juce::String (n)
                 + " - keys below go to B";
        };
        Knob aPan = K (P::layerAPan, "A PAN"), bPan = K (P::layerBPan, "B PAN");
        aPan.activeWhen = [] { return true; };   // a layer balance is not a generator PAN: never gated by the output mode
        bPan.activeWhen = [] { return true; };
        d.body = {
            Display { selector, 2 },
            split,   // MODE is gone (maintainer 2026-11-23): A / B / A+B say what plays, SPLIT on the keyboard splits
            K (P::layerALevel, "A LVL"), aPan,
            K (P::layerBLevel, "B LVL"), bPan,
        };
        addRackModule (std::move (d));
    }

    // 21.15: while a CROSS MOD RATIO is set, the SRC runs at DEST x ratio, not at its own FREQ - greyed,
    // by the voice's own rule (OSC 1's FREQ still tunes SUB: accepted, see the help). src: 0..2 = OSC 1-3, 3 = WAVETABLE (the SRC choice order).
    auto freqActive = [&apvts] (const juce::String& layerPrefix, int src) -> std::function<bool()>
    {
        auto* on    = apvts.getRawParameterValue(lid(layerPrefix, P::mixModeOn));
        auto* selA  = apvts.getRawParameterValue(lid(layerPrefix, P::mixSrcA));
        auto* selB  = apvts.getRawParameterValue(lid(layerPrefix, P::mixSrcB));
        auto* ratio = apvts.getRawParameterValue(lid(layerPrefix, P::mixRatio));
        auto* mode  = apvts.getRawParameterValue(lid(layerPrefix, P::mixMode));
        return [on, selA, selB, ratio, mode, src]
        {
            return ! ((int) selA->load() == src
                      && mixRatioDrivesSrc(on->load() > 0.5f, (MixMode) (int) mode->load(), src, (int) selB->load(), (int) ratio->load()));
        };
    };

    // ---- GENERATORS ----
    // OSC 1-3 — spec-driven (OscSpecs.h). FREQ display-transform + AMP ring come from the spec.
    patch([&] {   // 21.6: built for layer A here, again for layer B at the end
    for (int i = 1; i <= 3; ++i)
    {
        // 21.10: the SuperSaw is always seven saws (VOICES greyed); MIX only acts on the SuperSaw.
        // 21.11: ROUND softens corners - the sine has none, so ROUND is greyed there.
        // 21.2: WIDTH is greyed like every generator PAN in Mono / Pseudo-Stereo, where it does nothing.
        // DUAL works on every wave, the SuperSaw included (2026-12-18).
        auto d = makeModuleDescriptor(LS(Modules::osc(i)));
        auto* wave = apvts.getRawParameterValue(lid(pre, P::oscWave(i)));
        auto isSuperSaw = [wave] { return wave != nullptr && (int) wave->load() == (int) WaveformType::SuperSaw; };
        auto isSine     = [wave] { return wave != nullptr && (int) wave->load() == (int) WaveformType::Sine; };
        for (auto& el : d.body)
            if (auto* k = std::get_if<Knob>(&el))
            {
                if (k->paramId == lid(pre, P::oscUniVoices(i))) k->activeWhen = [isSuperSaw] { return ! isSuperSaw(); };
                if (k->paramId == lid(pre, P::oscSsMix(i)))     k->activeWhen = isSuperSaw;
                if (k->paramId == lid(pre, P::oscRound(i)))     k->activeWhen = [isSine] { return ! isSine(); };
                if (k->paramId == lid(pre, P::oscWidth(i)))     k->activeWhen = panKnobsActive;
                if (k->paramId == lid(pre, P::oscFreq(i)))      k->activeWhen = freqActive(pre, i - 1);   // 21.15
            }
        // 21.12: the wave view, a second row under the knobs behind the header's WAVE latch (like
        // ADSR's CURVE). It starts FOLDED: the module keeps its one-row footprint until asked.
        // 12 slots = the knob row's LAYOUT width (ModuleFrame lays the WAVE combo over 2 cells, + 10 knobs
        // since 21.2), so the picture gets a row of its own. The capacity count (elementSlots) sees 11 + 12 = 23.
        d.body.push_back(Display{ rackOwned.add(new OscWaveDisplay(apvts, juce::Colour(0xff22d3ee), i, pre)), 12 });
        d.collapseTitle = "WAVE";
        d.collapsedSize = SizeClass::W10H1;
        d.startCollapsed = true;
        addRackModule(std::move(d));
    }
    });
    // CROSS MOD now lives in the MODULATION zone (it shapes the oscillators, it is not a source).
    // Added below with the other modulators so its default within-zone position is natural.

    patch([&] {   // 21.6: built for layer A here, again for layer B at the end
    addRackModule(makeModuleDescriptor(LS(Modules::sub())));
    addRackModule(makeModuleDescriptor(LS(Modules::noise())));
    });
    patch([&] {   // 21.6: built for layer A here, again for layer B at the end
    add(Rack::Zone::Generators, SizeClass::W8H1, ModuleType::Generator, "STRING - KARPLUS", lid(pre, P::karplusOn),   // W8: PLUCK + 5 knobs incl. PAN
        { Action{ "PLUCK", [this, pre] { processor.pluckString(); }, {} },
          K(lid(pre, P::karplusFreq), "FREQ"),
          K(lid(pre, P::karplusDamping), "DAMP"), K(lid(pre, P::karplusStretch), "STR"),
          K(lid(pre, P::karplusAmp), "AMP"),   // AMP·PAN grouped last as the output stage (rack-wide convention)
          Kmod(lid(pre, P::karplusPan), "PAN", ModTarget::KarplusPan) },   // Epic 10: stereo placement + auto-pan target
        {}, /*visualOnly*/ false, /*defaultVisible*/ false);     // hidden until switched on (2026-10-03)
    });
    patch([&] {   // 21.6: built for layer A here, again for layer B at the end
    Knob wtFreq = Kmod(lid(pre, P::wavetableFreq), "FREQ", ModTarget::WavetableFreq);
    wtFreq.activeWhen = freqActive(pre, 3);   // 21.15: greyed while a CROSS MOD RATIO drives the WAVETABLE
    // BANK: item index == store index == param value, so the combo must bypass the
    // ComboBoxAttachment (indexIsValue). With the attachment, 6 items were spread over the
    // full 0..63 range: "Digital" wrote 13, "Vocal" 38 … and getBank() clamped every one of
    // them to the LAST bank — all built-ins except Basic played Spectral (user-heard 2026-08-18).
    Combo bankCombo{ lid(pre, P::wavetableBank), "BANK",
                     std::function<juce::StringArray()>([] { return WavetableBankStore::instance().getNames(); }) };
    bankCombo.indexIsValue = true;
    // 22.9: reachable from a controller knob — the banks are in memory, a step loads nothing.
    add(Rack::Zone::Generators, SizeClass::W10H1, ModuleType::Generator, "WAVETABLE", lid(pre, P::wavetableOn),   // W10: BANK+LOAD+7 knobs incl. FB+PAN (9 slots of 10)
        { bankCombo,
          FileAction{ "LOAD WAV",
                      [this, bankId = lid(pre, P::wavetableBank)] (juce::File f)
                      {
                          int idx = WavetableBankStore::instance().loadWav(f);
                          if (idx >= 0)
                              if (auto* pr = processor.getAPVTS().getParameter(bankId))
                                  pr->setValueNotifyingHost(pr->convertTo0to1((float) idx));
                      },
                      { juce::String(lid(pre, P::wavetableBank)) },   // refresh the BANK combo after load
                      PresetIO::wavetablesFolder(), "*.wav",   // first run: the shipped examples folder
                      /*pickDirectory*/ false, "wavetable" },  // then: wherever LOAD WAV last picked
          Kmod(lid(pre, P::wavetablePosition), "POS", ModTarget::WavetablePosition), wtFreq,
          Kmod(lid(pre, P::wavetableUniVoices), "VOICES", ModTarget::WavetableVoices), Kmod(lid(pre, P::wavetableUniDetune), "DETUNE", ModTarget::WavetableDetune),
          Kmod(lid(pre, P::wavetableFeedback), "FB", ModTarget::WavetableFeedback),   // Self-FM depth (body order matches OSC: … DETUNE, FB, AMP, PAN)
          Kmod(lid(pre, P::wavetableAmp), "AMP", ModTarget::WavetableAmp),   // AMP·PAN grouped last as the output stage (rack-wide convention)
          Kmod(lid(pre, P::wavetablePan), "PAN", ModTarget::WavetablePan) },   // Epic 10: stereo placement + auto-pan target
        [this, pre]   // ↺ (Shift) drops user-loaded banks → back to the standard list —
        {             // unless the OTHER layer plays one of them (21.6 review)
            const juce::String other = pre.isEmpty() ? juce::String (Modules::kLayerBPrefix) : juce::String();
            auto& store = WavetableBankStore::instance();
            if ((int) processor.getAPVTS().getRawParameterValue (other + P::wavetableBank)->load() < store.getBuiltInCount())
                store.resetToBuiltIns();
        },
        /*visualOnly*/ false, /*defaultVisible*/ false);             // hidden until switched on (2026-10-03)
    });
    // SAMPLER (Story 12.1) — recordings as a generator: dynamic SET combo over the session's
    // SampleBankStore + LOAD (which COPIES the file into %AppData%\JASS\Samples so presets can
    // re-resolve it by name). Hand-built body like WAVETABLE; default-HIDDEN like COMPRESSOR
    // (show via MODULES) so the GENERATORS zone stays compact.
    patch([&] {   // 21.6: built for layer A here, again for layer B at the end
    {
        ModuleDescriptor d;
        d.sizeClass = SizeClass::W12H1; d.type = ModuleType::Generator;
        d.id = "sampler"; d.title = "SAMPLER";
        d.defaultZone = Rack::Zone::Generators;
        d.defaultVisible = false;   // hidden until switched on: the stock rack is the Init set
                                    // (maintainer 2026-10-03; visible from the start before)
        d.enableParam = lid(pre, P::samplerOn);
        // SET selects a STORE INDEX: bind by item index (indexIsValue), NOT via ComboBoxAttachment —
        // that maps item positions across the whole 0..31 range and lands on the wrong sample
        // (the classic combo-index bug class; found by ear: "Brass" played CH_01).
        Combo setCombo{ lid(pre, P::samplerSet), "SET",
                        std::function<juce::StringArray()>([] { return SampleBankStore::instance().getNames(); }) };
        setCombo.indexIsValue = true;
        // 22.9: reachable from a controller knob — the sets are in memory, a step loads nothing;
        // a controller pick runs onUserSelect below like a mouse pick.
        // Standard width (2 slots), NOT the 3 it used to claim for long set names like
        // "SalamanderPiano" (user 2026-08-09: "beim SAMPLER ist die Combo noch zu breit").
        // Since every combo is now capped at one width, a wider one just stands out. The
        // full name still shows in the drop-down list; only the closed box may clip it.
        // Side benefit: one content slot back makes the SAMPLER cells - and its knobs -
        // a little larger (52 -> 56 px; still under the standard 62, accepted by the user).
        // A mapped (multisample) set is a chromatic INSTRUMENT — Loop mode starts its notes at
        // the shared loop phase, i.e. mid-sample, which no piano survives; and STRETCH buys
        // nothing when every zone transposes at most a couple of semitones, while costing CPU,
        // 60 ms engine lead and phase-vocoder character. When the USER picks a mapped set,
        // MODE follows to One-Shot and STRETCH switches off (requests 2026-08-04); preset loads
        // stay untouched (programmatic combo updates don't fire onUserSelect), and picking a
        // single-sample set never flips anything back — loops keep their setting.
        auto oneShotForMappedSet = [this, pre] (int setIdx)
        {
            // Picking a set by hand ends any pending restore (12.6): the user's choice is the
            // one that must be saved, not the set a preset was still waiting for.
            PresetIO::hooks(processor.getAPVTS()).pendingFor (lid(pre, P::samplerSet)).clear();
            const auto* s = SampleBankStore::instance().getSet (setIdx);
            if (s != nullptr && s->isMapped())
            {
                if (auto* pm = processor.getAPVTS().getParameter (lid(pre, P::samplerMode)))
                    pm->setValueNotifyingHost (pm->convertTo0to1 (0.0f));   // One-Shot
                if (auto* ps = processor.getAPVTS().getParameter (lid(pre, P::samplerStretch)))
                    ps->setValueNotifyingHost (0.0f);                        // STRETCH off
                // An instrument wants a note-off fade everywhere: lift REL off 0 so zones the
                // .sfz left without ampeg_release (Splendid's mid range) fade too. Only from 0 —
                // a deliberately set knob value survives the set switch; zones with own values
                // ignore REL either way. (user request 2026-08-04)
                if (auto* pr = processor.getAPVTS().getParameter (lid(pre, P::samplerRelease)))
                    if (pr->getValue() <= 0.0f)
                        pr->setValueNotifyingHost (pr->convertTo0to1 (2.16f));   // user's pick (by ear)
                // ...and its tail must not be cut by the global ADSR: switch the ENVELOPE module
                // off, but ONLY when the sampler is the sole active generator — in a hybrid
                // preset the envelope belongs to the other generators too, and yanking it would
                // gut the whole voice. Cross-module, but through APVTS only (AD-9); precedent:
                // the mod matrix auto-enables source+target modules. (user request 2026-08-04)
                auto isOn = [this, pre] (const juce::String& id)
                { return *processor.getAPVTS().getRawParameterValue (id) > 0.5f; };
                const bool otherGenOn = isOn (lid(pre, P::oscOn (1))) || isOn (lid(pre, P::oscOn (2))) || isOn (lid(pre, P::oscOn (3)))
                                     || isOn (lid(pre, P::subOn)) || isOn (lid(pre, P::noiseOn))
                                     || isOn (lid(pre, P::karplusOn)) || isOn (lid(pre, P::wavetableOn));
                // The OUTPUT MODE is the instrument's: only when the other layer sounds nothing
                // either (review 2026-11-18 — a B pick must not re-spatialise A's oscillators).
                const juce::String other = pre.isEmpty() ? juce::String (Modules::kLayerBPrefix) : juce::String();
                const bool otherLayerOn = isOn (other + P::oscOn (1)) || isOn (other + P::oscOn (2)) || isOn (other + P::oscOn (3))
                                       || isOn (other + P::subOn) || isOn (other + P::noiseOn) || isOn (other + P::karplusOn)
                                       || isOn (other + P::wavetableOn) || isOn (other + P::samplerOn);
                if (! otherGenOn)
                {
                    if (auto* pa = processor.getAPVTS().getParameter (lid(pre, P::adsrOn)))
                        pa->setValueNotifyingHost (0.0f);   // sampler governs its own tail (12.4)
                    // ...and the output stage must not colour it: Stereo-Pan is the one mode
                    // that renders a stereo recording untouched (hard L/R). Kunstkopf/Binaural
                    // re-spatialise through HRIR/ITD — audibly wrong on a piano (user 2026-08-04);
                    // Mono/Pseudo-Stereo sum the mic channels (comb). Same guard: sole generator.
                    if (! otherLayerOn)
                        if (auto* po = processor.getAPVTS().getParameter (lid(pre, P::outputMode)))
                            po->setValueNotifyingHost (po->convertTo0to1 ((float) (int) OutputMode::StereoPan));
                }
            }
        };
        setCombo.onUserSelect = oneShotForMappedSet;
        // Shared by LOAD (file or .sfz) and FOLDER (12.2): import via PresetIO (copies into
        // %AppData%\JASS\Samples for preset portability), select on success, explain on failure.
        auto importSource = [this, pre, oneShotForMappedSet] (juce::File f)
        {
            juce::String err;
            const int idx = PresetIO::importSamplerSource(f, &err);
            if (idx >= 0)
            {
                if (auto* pr = processor.getAPVTS().getParameter(lid(pre, P::samplerSet)))
                    pr->setValueNotifyingHost(pr->convertTo0to1((float) idx));
                oneShotForMappedSet(idx);   // importing an instrument is a user gesture too
            }
            else   // name the culprit — a generic limits lecture forces the user to guess
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                    "SAMPLER", "Could not load \"" + f.getFileName() + "\": " + err);
        };
        // ROOT applies only to single samples — a mapped (multisample) set carries its own root
        // per zone, so the knob dims (per-knob relevance, like STEREO's WIDTH/TIME).
        // 12.4: the sampler's own note-off fade — the fallback for zones whose .sfz brought no
        // ampeg_release (those always win). When the loaded set carries one on EVERY zone, the
        // knob cannot change anything: it then dims like ROOT does for mapped sets, and — user
        // request 2026-08-08 — displays the release the instrument actually plays instead of its
        // own inert value. Decoupled display (toDisplay/fromDisplay), so the shown number follows
        // the SET; fromDisplay is identity because a dimmed knob cannot be dragged anyway.
        Knob relKnob = K(lid(pre, P::samplerRelease), "REL");
        auto currentSampleSet = [this, pre]
        {
            return SampleBankStore::instance().getSet(
                static_cast<int>(*processor.getAPVTS().getRawParameterValue(lid(pre, P::samplerSet))));
        };
        relKnob.activeWhen = [currentSampleSet]
        {
            const auto* s = currentSampleSet();
            return s == nullptr || ! s->ownsRelease();
        };
        relKnob.toDisplay = [currentSampleSet](double base, double)
        {
            const auto* s = currentSampleSet();
            return (s != nullptr && s->ownsRelease()) ? (double) s->typicalRelease() : base;
        };
        relKnob.fromDisplay = [](double shown, double) { return shown; };

        Knob rootKnob = K(lid(pre, P::samplerRoot), "ROOT");
        rootKnob.activeWhen = [this, pre]
        {
            const auto* s = SampleBankStore::instance().getSet(
                static_cast<int>(*processor.getAPVTS().getRawParameterValue(lid(pre, P::samplerSet))));
            return s == nullptr || ! s->isMapped();
        };
        // ROOT is a key, so it reads as one: the box says "C4", the hover adds the MIDI number
        // ("C4 · 60") — same convention as STEP SEQ and PERC NOTE (maintainer 2026-08-18).
        // The stored value stays the note number; typing a number into the box still works.
        rootKnob.textFromValue = [](double v)
        { return juce::MidiMessage::getMidiNoteName(juce::roundToInt(v), true, true, 4); };
        rootKnob.tooltipFromValue = [](double v)
        {
            const int note = juce::roundToInt(v);
            return juce::MidiMessage::getMidiNoteName(note, true, true, 4)
                 + juce::String::fromUTF8(" \xc2\xb7 ") + juce::String(note);   // "·" as UTF-8 escape (BOM-less file + MSVC = mojibake)
        };
        d.body = {
            setCombo,
            FileAction{ "LOAD", importSource,
                        { juce::String(lid(pre, P::samplerSet)) },   // refresh the SET combo after load
                        PresetIO::samplesFolder(), juce::String(SampleMapping::kAudioWildcard) + ";*.sfz",
                        /*pickDirectory*/ false, "sampler" },   // reopens where LOAD/FOLDER last picked
            // 12.2: import a whole folder as ONE multisample set (mapping derived from filenames
            // "Name_C3.wav" — or from an .sfz found inside the folder).
            FileAction{ "FOLDER", importSource,
                        { juce::String(lid(pre, P::samplerSet)) },
                        PresetIO::samplesFolder(), "*", /*pickDirectory*/ true, "sampler" },
            Combo{ lid(pre, P::samplerMode), "MODE", juce::StringArray{ "One-Shot", "Loop", "Reverse", "Rev-Loop" } },
            // 12.3: pitch/time decoupling — grouped right beside MODE (both choose the playback
            // regime); renders caption-above like the knobs (review feedback 2026-08-04).
            Toggle{ lid(pre, P::samplerStretch), "STRETCH" },
            rootKnob, K(lid(pre, P::samplerStart), "START"), K(lid(pre, P::samplerEnd), "END"),
            K(lid(pre, P::samplerSpeed), "SPEED"),
            relKnob,
            Kmod(lid(pre, P::samplerLevel), "AMP", ModTarget::SamplerLevel),   // renamed from LEVEL (generator standard)
            Kmod(lid(pre, P::samplerPan),   "PAN",   ModTarget::SamplerPan) };
        addRackModule(std::move(d));
    }
    });
    // GRAIN (Story 17.1) — spec-driven, right after the SAMPLER whose SET it plays. Hidden by
    // default (the rack is full); the rack menu shows it. 17.2: with KEY on the grain rate is the
    // played note, so DENS greys out — same path as an LFO's RATE under Tempo-Sync (Bool reads 0/1).
    patch([&] {   // 21.6: built for layer A here, again for layer B at the end
    {
        auto d = makeModuleDescriptor(LS(Modules::grain()));
        greyWhenSynced(d, lid(pre, P::grainDensity), lid(pre, P::grainKey));
        // The material is the SAMPLER's SET, chosen over there — say so in GRAIN's own header
        // (maintainer 2026-09-22: "woher sehe ich, welches Sample GRAIN verwendet?"). Same readout
        // hook as STEP SEQ's step counter; blank when no set is selected.
        d.headerReadout = [&apvts, pre]
        {
            const int idx = (int) *apvts.getRawParameterValue(lid(pre, P::samplerSet));
            if (const auto* set = SampleBankStore::instance().getSet(idx); set != nullptr)
                return set->getName();
            return juce::String();
        };
        d.headerReadoutWidth   = 120;   // set names ("SalamanderPiano") need more than the step counter's 56
        d.headerReadoutTooltip = "The SAMPLER set the cloud plays - pick it in the SAMPLER module";
        addRackModule(std::move(d));
    }
    });

    // ---- MODULATION ----
    // ADSR: the second unit-row is the REAL EnvelopeDisplay (attack→decay→sustain→release
    // curve), a Display body element (AD-5), owned by rackOwned so its lifetime is tied
    // to the editor. The curve FOLDS behind the header's CURVE latch (16.2, maintainer
    // 2026-08-31): folded the module is one knob row (W4H1) and the rack re-packs live.
    // It starts FOLDED — since the sequencers took the width, ADSR lives among the flat
    // modulators, and the curve is a look-up, not a thing to stare at (maintainer's call).
    patch([&] {   // 21.6: built for layer A here, again for layer B at the end
    {
        ModuleDescriptor d;
        d.sizeClass = SizeClass::W4U7; d.type = ModuleType::Modulator;
        d.title = "ENVELOPE - ADSR";
        d.id = d.title.toLowerCase().retainCharacters("abcdefghijklmnopqrstuvwxyz0123456789");
        d.defaultZone = Rack::Zone::Modulation;
        d.enableParam = lid(pre, P::adsrOn);
        d.body = { K(lid(pre, P::attack), "ATK"), K(lid(pre, P::decay), "DEC"), K(lid(pre, P::sustain), "SUS"), K(lid(pre, P::release), "REL"),
                   Display{ rackOwned.add(new EnvelopeDisplay(apvts, juce::Colour(0xff22d3ee), pre)), 4 } };
        d.collapseTitle = "CURVE";
        d.collapsedSize = SizeClass::W4H1;
        d.startCollapsed = true;
        addRackModule(std::move(d));
    }
    });
    // LFOs (indexed), ARP, GLIDE, PITCH ENV, MOD MATRIX — spec-driven. LFO 1 visible (id "lfo");
    // further LFOs hidden by default. MOD MATRIX builds its 4 SRC·DEST·AMT rows from the spec.
    patch([&] {   // 21.6: built for layer A here, again for layer B at the end
    for (int i = 1; i <= kNumLFOs; ++i)
    {
        auto d = makeModuleDescriptor(LS(Modules::lfo(i)));
        greyWhenSynced(d, lid(pre, P::lfoRate(i)), lid(pre, P::lfoSyncDiv(i)));
        addRackModule(std::move(d));
    }
    });
    patch([&] {   // 21.8: each layer has its own ARP (built for A here, again for B at the end)
    {
        auto d = makeModuleDescriptor(LS(Modules::arpeggiator()));
        greyWhenSynced(d, lid(pre, P::arpRate), lid(pre, P::arpSync));   // 21.9: RATE only on Free
        addRackModule(std::move(d));
    }
    });
    // STEP SEQ (Story 15.1) — spec-driven; the editor only adds the mutual exclusion with the ARP.
    // Both REPLACE the held chord, so both running at once is not a thing; rather than a silent
    // precedence rule that leaves a lit ARP doing nothing, switching one on switches the other off,
    // so the rack always shows the truth. (The processor enforces the precedence as well, for the
    // case where a preset arrives with both set.)
    patch([&] {   // 21.8: each layer has its own STEP SEQ (built for A here, again for B at the end)
        // The lane = the layer this frame belongs to; every hook below captures it BY VALUE, so A's
        // frame keeps driving A's figure after B's pass.
        const int lane = pre.isEmpty() ? 0 : 1;
        auto d = makeModuleDescriptor(LS(Modules::stepSeq()));
        // Pin each step's on/off into the corner of its own pitch knob. The switch params are
        // declared showInBody=false so they claim no grid cell; ModuleFrame draws them top-right
        // and greys the knob when a step is off, through the same path as any inactive control.
        // ... and let each step sound while it is being edited (Story 15.3): a semitone offset is
        // a number, not a note, so writing a figure without hearing it is guesswork. The hook is
        // injected here because only the editor knows the keyboard state and the current octave.
        // ... and let the KEYBOARD write the figure (Story 15.4): each step knob knows its own index,
        // so touching it moves the write cursor there (AC7) and the ring marks where the next played
        // note will land. Both hooks are UI state the spec cannot express — only the editor owns the
        // cursor, the keyboard state and the current octave.
        // The step cells are PATTERN cells (AD-14): Knob::patternStep says which step of page A
        // the cell shows; the frame binds the knob, the three-state corner switch and the GATE
        // alt row to PatternStore::step itself, so nothing here names a parameter.
        d.stepPattern = &processor.getPatterns().steps[(size_t) lane];
        for (auto& el : d.body)
            if (auto* k = std::get_if<Knob>(&el))
                if (k->patternStep >= 0)
                {
                    const int step = k->patternStep + 1;   // 1-based, page A
                    // Step pages (16.3): this CELL shows step `step` OF THE SHOWN PAGE — the frame
                    // rebinds its params per page, and these editor hooks translate themselves
                    // through the same shared page state, so cell 7 on page C selects, marks and
                    // previews step 103. (Read seqShownPage at CALL time, never captured.)
                    auto absStep = [this, step, lane] { return step + seqShownPage[(size_t) lane] * StepSequencer::kPageSteps; };
                    k->audition = [this, absStep, lane](int semis, bool sounding)
                    {
                        if (sounding) seqSetCursor(lane, absStep() - 1);   // a click selects, exactly as 15.3 sounds
                        // An accented step previews HOT (15.2) — the same velocity the figure plays.
                        const bool acc = processor.getPatterns().steps[(size_t) lane].accent(absStep() - 1);
                        auditionStep(lane, semis, sounding, acc);
                    };
                    k->highlightWhen = [this, absStep, lane] { return seqCursor == absStep() - 1 && seqCursorLane == lane; };
                    // …and mark the step the pattern is ON, the way PERC's grid marks its column
                    // (maintainer 2026-08-11). Ring = where writing goes, dot = what is sounding.
                    k->playingWhen = [this, absStep, lane] { return processor.getSeqStep(lane) == absStep() - 1; };
                    // …and read out the NOTE, not the raw semitone count (maintainer 2026-08-18):
                    // the value stays an offset, the display resolves it through the SAME reference
                    // audition sounds it with — seqPitchReference(), so box, preview and the RUNNING
                    // figure always agree, latched or not (15.6). The timer re-texts the boxes when
                    // that reference moves (a new latch, the octave keys). 60 = C4, as everywhere.
                    k->textFromValue = [this, lane](double v)
                    {
                        const int note = juce::jlimit(0, 127, seqPitchReference(lane) + juce::roundToInt(v));
                        return juce::MidiMessage::getMidiNoteName(note, true, true, 4);
                    };
                    // Hover adds the MIDI number the box has no room for ("E1 · 40") — for
                    // transcribing from templates that count in numbers (maintainer 2026-08-18).
                    k->tooltipFromValue = [this, lane](double v)
                    {
                        const int note = juce::jlimit(0, 127, seqPitchReference(lane) + juce::roundToInt(v));
                        return juce::MidiMessage::getMidiNoteName(note, true, true, 4)
                             + juce::String::fromUTF8(" \xc2\xb7 ") + juce::String(note);   // "·" as UTF-8 escape
                    };
                    // …and give the knob its SECOND meaning (15.7): the per-step gate. The GATE
                    // header latch flips the row (the frame builds the alt slider on the pattern
                    // cell's gate); the value is one continuum — 5..100 % of the step, then TIE
                    // (held through, next step takes over without a retrigger) and SLIDE (the
                    // same, gliding — the 303). Read-out spells the two names.
                    // ...and hear the gate while turning it: the step at exactly that length.
                    k->altAudition = [this, absStep, lane](int gate, int semis, bool sounding)
                    {
                        if (! sounding) return;
                        seqSetCursor(lane, absStep() - 1);   // a touch selects, as on the pitch row
                        const bool acc = processor.getPatterns().steps[(size_t) lane].accent(absStep() - 1);
                        auditionStepGated(lane, semis, acc, gate);
                    };
                    k->altTextFromValue = [](double v)
                    {
                        const int gv = juce::roundToInt(v);
                        if (gv >= 102) return juce::String("SLIDE");
                        if (gv == 101) return juce::String("TIE");
                        return juce::String(gv) + "%";
                    };
                    k->altValueFromText = [](const juce::String& t)
                    {
                        const auto u = t.trim().toUpperCase();
                        if (u.startsWith("SL"))  return 102.0;   // "SLIDE" (any spelling attempt)
                        if (u.startsWith("TIE") || u == "T") return 101.0;
                        return (double) juce::jlimit(5, 100, (int) u.getDoubleValue());
                    };
                }
                else if (k->paramId == lid(pre, P::seqLength))
                    // LEN across 768 steps (cap raise 2026-09-02): bare drag/wheel in 8s —
                    // half a bar of 16ths per move — Shift in single steps, as before.
                    k->coarseStep = 8;
        // The reset ↺ empties the pattern and arms step entry at step 1 (AC1): the button that
        // clears a figure is precisely the moment one wants to fill it again, so recording needs no
        // control of its own. doReset() writes the defaults first and calls this after.
        // Only while the module is ON (maintainer 2026-10-19): the header RESET fires every module's
        // ↺, STEP SEQ included, and Init leaves it off — the next key must sound the Init patch, not
        // land in step 1. Arming is the active sequencer's reset; an off module's reset just empties.
        d.onReset = [this, lane, onId = lid(pre, P::seqOn)]
        {
            const bool on = *processor.getAPVTS().getRawParameterValue (onId) >= 0.5f;
            if (on)                      seqSetCursor (lane, 0);
            else if (seqCursorLane == lane) seqStopCursor();
        };
        d.altRowTitle = "GATE";   // 15.7: the header latch that flips the knobs to the gate row
        // 16.2: the red line after step LEN — "where does the figure end", at a glance. The
        // marker cells are the pattern cells (no prefix needed since AD-14).
        d.lenMarkerLengthParam = lid(pre, P::seqLength);
        // Step pages (16.3): the 48 knobs are a window onto kMaxSteps; A/B/C/D + FOLLOW in the
        // header. State lives HERE (the cursor, the timer's auto-flip and these hooks share it).
        d.paging.pageCount     = StepSequencer::kMaxSteps / StepSequencer::kPageSteps;
        d.paging.stepsPerPage  = StepSequencer::kPageSteps;   // pattern cells page by index (AD-14)
        d.paging.getPage       = [this, lane] { return seqShownPage[(size_t) lane]; };
        d.paging.setPage       = [this, lane](int p) { setSeqPage(lane, p, true); };
        d.paging.playingPage   = [this, lane] { return seqPlayingPage(lane); };
        d.paging.getFollow     = [this, lane] { return (bool) seqFollow[(size_t) lane]; };
        d.paging.setFollow     = [this, lane](bool f)
        {
            seqFollow[(size_t) lane] = f;
            if (f)   // re-latching jumps to the playing page and resumes following
                if (const int p = seqPlayingPage(lane); p >= 0) setSeqPage(lane, p, false);
        };
        // Laufindex (maintainer 2026-09-02): live "step/LEN" beside the pager — at 768 steps
        // the playing-page dot alone no longer says where in the figure the playhead is.
        d.headerReadout = [this, lane, lenId = lid(pre, P::seqLength)]
        {
            const int s = processor.getSeqStep(lane);
            if (s < 0) return juce::String();
            const int len = (int) *processor.getAPVTS().getRawParameterValue(lenId);
            return juce::String(s + 1) + "/" + juce::String(len);
        };
        // MIDI ⇄ figure (15.8): the sequencer's own entry points, so "whole preset or just the
        // MIDI track?" is answered by WHERE the user clicks, before any dialog opens.
        d.headerActions.push_back({ "LOAD MIDI",
                                    "Import a .mid transcription as the figure",
                                    [this, lane] { chooseMidiImport(lane); } });
        d.headerActions.push_back({ "SAVE MIDI",
                                    "Export the figure as a .mid file",
                                    [this, lane] { chooseMidiExport(lane); } });
        greyWhenSynced(d, lid(pre, P::seqRate), lid(pre, P::seqSync));
        addRackModule(std::move(d));
    });
    // PERC (Story 16.1) — the drum grid next to the note sequencer. Two things the spec cannot
    // declare: the step field is a painted component (128 switches would be six rack units at the
    // grid's 62 px cell), and the KIT list is dynamic, exactly like the SAMPLER's SET.
    {
        auto d = makeModuleDescriptor(Modules::perc());
        auto* grid = new PercGrid(apvts, processor.getPatterns().perc,
                                  [this] { return processor.getPercStep(); },
                                  [this](int lane) { processor.auditionPercLane(lane); },
                                  [this] { return processor.isPercRecording(); },    // 22.10: REC shown on the grid
                                  [this] { return percRing; },                        // 16.6: the writing ring
                                  [this](int lane, int step)                          // 16.6: Shift + click sets it
                                  {
                                      if (percGrid != nullptr && lane != percRingLane())
                                          percGrid->selectLane(lane);
                                      percSetRing(step);
                                  });
        // Module ↺ clears the grid too (AD-14): the cells are no parameters, so the frame's
        // parameter reset cannot reach them — and a reset that keeps the beat is no reset.
        d.onReset = [this] { processor.getPatterns().perc.clear(); percStopRing(); };   // 16.6: and the ring ends
        // 7.6: a plain ↺ brings the grid back as loaded (no snapshot ⇒ cleared, like factory).
        d.onPresetReset = [this]
        {
            auto& grid = processor.getPatterns().perc;
            if (! grid.restoreBaseline())
                grid.clear();
            percStopRing();   // 16.6
        };
        rackOwned.add(grid);   // typed pointer kept: the COPY latch below talks to PercGrid itself
        percGrid = grid;       // 16.3: page flips push their window offset into the grid
        // Step pages (16.3): same A/B/C/D + FOLLOW as STEP SEQ. No paged body cells here — the
        // grid windows itself via setPageOffset — so a flip costs a repaint, not a rebuild.
        d.paging.pageCount    = PercSequencer::kMaxSteps / PercSequencer::kPageSteps;
        d.paging.stepsPerPage = PercSequencer::kPageSteps;
        d.paging.getPage      = [this] { return percShownPage; };
        d.paging.setPage      = [this](int p) { setPercPage(p, true); };
        d.paging.playingPage  = [this] { return percPlayingPage(); };
        d.paging.getFollow    = [this] { return percFollow; };
        d.paging.setFollow    = [this](bool f)
        {
            percFollow = f;
            if (f)
                if (const int p = percPlayingPage(); p >= 0) setPercPage(p, false);
        };
        // Step duplication (maintainer 2026-08-30, "3. bitte" = both): COPY latches a
        // column-stamp mode on the grid; x2 appends the pattern behind itself. Visible header
        // buttons, no context menu — the house rule.
        // STOP (maintainer 2026-10-10): PERC runs the moment it is on, unlike STEP SEQ which waits
        // for a key — so editing a beat meant editing against the beat. A latch, like COPY: held,
        // the pattern stands still (clicks still sound their lane); released, it starts on step 1.
        d.headerActions.push_back({ "STOP",
                                    "Hold the pattern while you edit (clicks still sound); release = start on step 1",
                                    {}, [this](bool on) { processor.holdPerc(on); },
                                    [this] { return processor.isPercHeld(); } });   // 22.6: a controller's Stop / Play sets it too
        // REC (Story 22.10): live recording from the pads - the pattern runs (from step 1 if it
        // stood), every hit lands on its nearest step. The same latch as Shift + Record with PERC
        // marked; STOP or REC again ends it. Standalone only, like every controller path.
        if (! processor.isHostedByDaw())
            d.headerActions.push_back({ "REC",
                                        "Record the pads live: the pattern runs, every hit lands on its nearest step (overdub); STOP or REC again ends it",
                                        {}, [this](bool on) { setPercRecording(on); },
                                        [this] { return processor.isPercRecording(); } });
        d.headerActions.push_back({ "COPY",
                                    "Copy a step column: click the source, then every target (right-click re-picks)",
                                    {}, [grid](bool on) { grid->setCopyMode(on); } });
        d.headerActions.push_back({ "x2",
                                    "Double the pattern: steps 1..LEN repeat behind themselves, LEN doubles",
                                    [this] { doublePercPattern(); }, {} });
        // MIDI ⇄ beat (16.5): STEP SEQ's two buttons, for the drums. The grid only - the kit stays.
        d.headerActions.push_back({ "LOAD MIDI",
                                    "Load a drum .mid as the beat (notes go to the lanes with that NOTE; the kit stays)",
                                    [this] { choosePercMidiImport(); } });
        d.headerActions.push_back({ "SAVE MIDI",
                                    "Save the beat as a drum .mid (channel 10, the lanes' NOTEs)",
                                    [this] { choosePercMidiExport(); } });
        // The grid goes FIRST so it fills row 1 and the controls wrap into row 2 beneath it. Cells
        // fill in body order, so this one insert is the whole layout.
        constexpr int kGridSlots = 19;   // row 1 = the grid; row 2 keeps the same nineteen slots
        d.body.insert(d.body.begin(), Display{ grid, kGridSlots });
        // Item 0 is "(no kit)", so the value is the store index PLUS ONE and a fresh PERC points at
        // nothing instead of at whatever sample sits at index 0 — which on this machine was
        // "Drums_110BPM", a one-shot loop offered as a drum kit (maintainer 2026-08-11).
        // Only MAPPED sets are offered: a single WAV would put the same recording on every lane
        // at different pitches, which is never what a drum track wants (maintainer 2026-08-11). The
        // filtering is why the combo carries an explicit value list — its positions are no longer
        // store indices, and a value that quietly follows the list is the oldest bug in this rack.
        Combo kitCombo{ P::percKit, "KIT",
                        std::function<juce::StringArray()>([]
                        {
                            juce::StringArray items { "(no kit)" };
                            const auto& store = SampleBankStore::instance();
                            for (int i = 0; i < store.getNumSets(); ++i)
                                if (const auto* s = store.getSet(i); s != nullptr && s->isMapped())
                                    items.add(s->getName());
                            return items;
                        }) };
        kitCombo.itemValues = []
        {
            juce::Array<int> values { 0 };   // 0 = "(no kit)"
            const auto& store = SampleBankStore::instance();
            for (int i = 0; i < store.getNumSets(); ++i)
                if (const auto* s = store.getSet(i); s != nullptr && s->isMapped())
                    values.add(i + 1);       // the parameter stays store index + 1
            return values;
        };
        kitCombo.indexIsValue = true;   // ... with itemValues supplying the value per position
        // 22.9: reachable from a controller knob — the kits are in memory, a step loads nothing.
        // A hand pick (mouse or knob) ends a preset's pending kit restore, as SET's does: the kit
        // still being fetched must not land on top of it later, and PERC must not stay muted.
        kitCombo.onUserSelect = [this] (int)
        {
            auto& h = PresetIO::hooks(processor.getAPVTS());
            h.pendingFor(P::percKit).clear();
            if (h.cancelSamplerSet)
                h.cancelSamplerSet(P::percKit);   // drops the fetch, clears percKitPending
        };
        d.body.insert(d.body.begin() + 1, kitCombo);
        // Story 16.4: eight lanes, ONE NOTE / AMP / PAN group for the lane LANE selects (24 knobs
        // would not fit, maintainer 2026-11-28). The knobs carry lane 1's ids; the frame re-points
        // them at the selected lane (rack::LaneKnobs), the controller gets the selected lane's id.
        // Row 2, left-aligned, in the maintainer's order (2026-11-28): KIT · LANE NOTE AMP PAN ·
        // SYNC RATE LEN · VOL. VOL is the kit's master (percAmp, captioned AMP until then — two AMP
        // knobs in one row read as one too many). The controller follows the same order (22.9): MiniLab
        // bank 1 is KIT LANE NOTE AMP PAN SYNC RATE, bank 2 LEN VOL. Free space stays on the right.
        {
            auto* laneRaw = apvts.getRawParameterValue(P::percLane);
            d.laneKnobs.prefixes = { "percNote", "percLevel", "percPan" };
            d.laneKnobs.count    = PercSequencer::kLanes;
            d.laneKnobs.lane     = [laneRaw] { return juce::roundToInt(laneRaw->load()); };
            // The spec's elements, picked by id (the grid and KIT are already in front).
            auto take = [&d](const juce::String& id) -> BodyElement
            {
                for (const auto& el : d.body)
                    if (const auto* k = std::get_if<Knob>(&el); k != nullptr && k->paramId == id) return el;
                    else if (const auto* c = std::get_if<Combo>(&el); c != nullptr && c->paramId == id) return el;
                jassertfalse;
                return Caption { {} };
            };
            auto vol = take(P::percAmp);
            if (auto* k = std::get_if<Knob>(&vol)) k->label = "VOL";
            // 22.10: VEL after VOL - both act on the whole kit; bank 1 of the controller stays as it was.
            d.body = { d.body[0], d.body[1],   // grid, KIT
                       take(P::percLane),
                       Knob { P::percNote(1),  "NOTE" }, Knob { P::percLevel(1), "AMP" }, Knob { P::percPan(1), "PAN" },
                       take(P::percSync), take(P::percRate), take(P::percLength),
                       vol, Toggle { P::percVel, "VEL" } };
            // Spacers at the END keep row 2 at the grid's nineteen slots, so the knobs sit left at
            // their old spacing and the free space is on the right (a combo takes two slots).
            int used = 0;
            for (const auto& el : d.body)
                if (const auto* c = std::get_if<Combo>(&el))  used += juce::jmax(1, c->slots);
                else if (const auto* k = std::get_if<Knob>(&el)) used += juce::jmax(1, k->slots);
                else if (! std::holds_alternative<Display>(el)) used += 1;
            d.body.insert(d.body.end(), (size_t) juce::jmax(0, kGridSlots - used), BodyElement { Caption { {} } });
        }
        // NOTE reads out the instrument (decision B, 2026-08-10): the zone's own name if the kit
        // brought one, else the General MIDI drum map, else the note name. The MIDI number rides
        // along ("Kick · 36", 2026-08-18) so a GM drum-map template transfers without guessing.
        for (auto& el : d.body)
            if (auto* k = std::get_if<Knob>(&el))
            {
                if (k->paramId.startsWith("percNote"))
                    k->textFromValue = [this](double v)
                    {
                        const auto* kit = SampleBankStore::instance().getSet(
                            static_cast<int>(*processor.getAPVTS().getRawParameterValue(P::percKit)) - 1);
                        return PercNames::forNote(kit, (int) v) + juce::String::fromUTF8(" \xc2\xb7 ") + juce::String((int) v);   // "·" as UTF-8 escape
                    };
                else if (k->paramId == P::percLength)
                    k->coarseStep = 8;   // same LEN feel as STEP SEQ: 8s bare, single steps shifted
            }
        greyWhenSynced(d, P::percRate, P::percSync);
        addRackModule(std::move(d));
    }
    patch([&] {   // 21.6: built for layer A here, again for layer B at the end
    addRackModule(makeModuleDescriptor(LS(Modules::glide())));
    addRackModule(makeModuleDescriptor(LS(Modules::pitchEnv())));
    });
    addRackModule(makeModuleDescriptor(Modules::chaos()));   // LFO expansion — Lorenz mod source
    // CROSS MOD — spec-driven; the editor injects the derived lit/dim predicate (reads apvts atomics,
    // which a static spec can't capture). Lit = mixModeOn AND both SELECTED operands enabled (21.14:
    // SRC WAVETABLE reads wavetableOn).
    patch([&] {   // 21.6: built for layer A here, again for layer B at the end
    {
        auto d = makeModuleDescriptor(LS(Modules::crossmod()));
        auto* selA = apvts.getRawParameterValue (lid(pre, P::mixSrcA));
        auto* selB = apvts.getRawParameterValue (lid(pre, P::mixSrcB));
        std::array<std::atomic<float>*, 4> srcOn { apvts.getRawParameterValue (lid(pre, P::oscOn (1))),
                                                   apvts.getRawParameterValue (lid(pre, P::oscOn (2))),
                                                   apvts.getRawParameterValue (lid(pre, P::oscOn (3))),
                                                   apvts.getRawParameterValue (lid(pre, P::wavetableOn)) };
        // 21.16: RATIO does nothing in SYNC (mixRatioDrivesSrc) - greyed there.
        auto* mode = apvts.getRawParameterValue (lid(pre, P::mixMode));
        for (auto& el : d.body)
            if (auto* c = std::get_if<Combo> (&el); c != nullptr && c->paramId == lid(pre, P::mixRatio))
                c->activeWhen = [mode] { return (int) mode->load() != (int) MixMode::Sync; };
        d.enabledWhen = [selA, selB, srcOn]
        {
            const int a = juce::jlimit (0, 3, (int) selA->load());   // 3 = WAVETABLE
            const int b = juce::jlimit (0, 2, (int) selB->load());
            return srcOn[(size_t) a]->load() >= 0.5f && srcOn[(size_t) b]->load() >= 0.5f;
        };
        addRackModule(std::move(d));
    }
    });
    // MOD MATRIX — APVTS params are spec-driven (ModMatrixSpecs.h), but the BODY is hand-built here:
    // each slot's PARAM combo is DEPENDENT on its MODULE selection (which params exist depends on the
    // picked module), and a static spec can't read APVTS. The editor supplies the per-slot provider +
    // ComboDependency (clamp PARAM if out of range, then re-list) where apvts is available.
    patch([&] {   // 21.6: built for layer A here, again for layer B at the end
    {
        ModuleDescriptor d;
        // Full rack width since QUANT: a fifth control per slot makes 24 cells per row, and the
        // two columns W28 saved would push the combos below ~52 px. W30 keeps them at ~55 —
        // still below the 62 px knob guideline, but the only knob (AMT) spans 2 cells and is
        // capped by the row height anyway, so only combo text pays (the popup shows full names).
        // Height: 7 quarter units = 207 px instead of 238 (Story 7.4). Two rows at the standard knob
        // size, captions and value boxes intact — the maintainer's call: "Beschriftungen werden NICHT
        // geopfert". (176 px is reachable, but only by dropping the repeated captions.)
        d.sizeClass = SizeClass::W30U7; d.type = ModuleType::Modulator;   // 8 slots (4/row × 2),
        d.id = "modmatrix"; d.title = "MOD MATRIX"; d.defaultZone = Rack::Zone::Modulation;   // roomy combos + knobs
        d.enableParam = lid(pre, P::modMatrixOn);
        d.defaultVisible = false;   // seed for RackLayout.json: Init switches the matrix OFF (2026-10-03). This
                                    // descriptor is hand-built, so the flag in ModMatrixSpecs.h does not reach it.

        static constexpr const char* srcNames[] { "LFO 1", "Envelope", "Velocity", "LFO 2", "LFO 3", "LFO 4", "Chaos X", "Chaos Y", "Mod Wheel" };   // == ModSource
        static_assert (std::size (srcNames) == (size_t) ModMatrixConfig::kNumSources, "SRC must list every ModSource");
        const juce::StringArray srcItems (srcNames, (int) std::size (srcNames));
        // MOD lists the catalog's modules SORTED by name (maintainer 2026-11-08: the catalog is
        // append-only, so COMPRESSOR … GRAIN had piled up behind WAVETABLE). The catalog index stays
        // the persisted value; the combo shows items in display order and maps each position back
        // to its index through itemValues — the PERC KIT pattern. Off first, then A→Z.
        juce::Array<int> modOrder;
        modOrder.add (0);
        {
            juce::Array<int> rest;
            for (int i = 1; i < ModDest::kNumModules; ++i) rest.add (i);
            std::sort (rest.begin(), rest.end(), [] (int a, int b)
                       { return juce::String (ModDest::moduleLabel (a)).compareIgnoreCase (ModDest::moduleLabel (b)) < 0; });
            modOrder.addArray (rest);
        }
        juce::StringArray modItems;
        for (int i : modOrder) modItems.add (ModDest::moduleLabel (i));

        for (int n = 1; n <= ModMatrixConfig::kNumSlots; ++n)
        {
            const juce::String modId = lid(pre, P::modSlotModule (n));
            const juce::String parId = lid(pre, P::modSlotParam  (n));
            d.body.push_back (C (lid(pre, P::modSlotSource (n)), "SRC", srcItems));
            Combo modCombo = C (modId, "MOD", modItems);
            modCombo.indexIsValue = true;                       // position ≠ value: see modOrder above
            modCombo.itemValues   = [modOrder] { return modOrder; };
            d.body.push_back (modCombo);
            // PARAM: the params of whichever MODULE this slot currently selects (re-listed on change).
            // indexIsValue: the selected item index IS the param value (0/1/2), so a 2-item module
            // maps its 2nd entry to 1 (not the ComboBoxAttachment's index/(numItems-1) mismap).
            Combo paramCombo { parId, "PARAM",
                std::function<juce::StringArray()> ([this, modId]
                {
                    const int m = (int) processor.getAPVTS().getRawParameterValue (modId)->load();
                    juce::StringArray items;
                    for (int p = 0; p < ModDest::numParams (m); ++p) items.add (ModDest::paramLabel (m, p));
                    return items;
                }) };
            paramCombo.indexIsValue = true;
            d.body.push_back (paramCombo);
            // AMT takes TWO slots (Story 7.5): a 1-slot cell here is 62 px wide but 100 px tall, and
            // a knob is capped by the narrower side — so the row's height went to waste next to a
            // small knob. Two slots make the cell 108 px and the knob reaches the 65 px the height
            // offers. The module keeps its 28 columns; the combos give up 2 px of width for it.
            // QUANT: per-slot scale mask for pitch routings (Off/Chrom/Major/Minor/Penta) — a
            // stepped source (S&H, Chaos) on FREQ becomes a melody instead of detune. Items match
            // the spec's Choice strings (attachment maps by index; kept short to fit the cell).
            // Placed BEFORE AMT: the knob stays the routing's LAST control, so the green activity
            // dot keeps anchoring beside AMT (paintOverChildren anchors to the group's final cell)
            // and the four combos read as one cluster. The mask only acts on FREQ routings, so on
            // any other target the combo is greyed via activeWhen (maintainer, 2026-08-18).
            Combo quantCombo = C (lid(pre, P::modSlotQuant (n)), "QUANT",
                                  juce::StringArray { "Off", "Chrom", "Major", "Minor", "Penta" });
            auto* qMod = apvts.getRawParameterValue (modId);
            auto* qPar = apvts.getRawParameterValue (parId);
            quantCombo.activeWhen = [qMod, qPar]
            {
                return ModDest::targetOf ((int) qMod->load(), (int) qPar->load()) == LFOTarget::Frequency;
            };
            d.body.push_back (quantCombo);
            Knob amt = K (lid(pre, P::modSlotAmount (n)), "AMT");
            amt.slots = 2;
            d.body.push_back (amt);
            // MODULE changed → if PARAM is now beyond the new module's param count, snap it back to 0.
            d.comboDeps.push_back (ComboDependency { modId, parId,
                [this, parId] (int newModule)
                {
                    auto& a = processor.getAPVTS();
                    if (auto* pp = a.getParameter (parId))
                        if ((int) a.getRawParameterValue (parId)->load() >= ModDest::numParams (newModule))
                            pp->setValueNotifyingHost (pp->convertTo0to1 (0.0f));
                } });
        }
        // Per-slot activity highlight: a slot is "active" when its MOD combo != Off (index 0). The
        // frame dims inactive slots and draws a lit dot on active ones (groupSize 5 =
        // SRC/MOD/PARAM/AMT/QUANT — the group ALSO drives the row layout's gap logic, so a stale
        // count here shifts every fifth control and clips the row's right edge).
        d.slotActivity.groupSize = 5;
        d.slotActivity.isActive  = [this, pre] (int slot)
        {
            return (int) processor.getAPVTS().getRawParameterValue (lid(pre, P::modSlotModule (slot + 1)))->load() != 0;
        };
        addRackModule (std::move (d));
    }
    });

    // ---- PROCESSING (spec-driven) ----
    patch([&] {   // 21.6: built for layer A here, again for layer B at the end
    addRackModule(makeModuleDescriptor(LS(Modules::comb())));   // 21.17: before FILTER, as in the voice
    addRackModule(makeModuleDescriptor(LS(Modules::filter())));
    // PROCESSING — spec-driven (Modules::*). Display-only combo labels (e.g. DISTORTION
    // "Soft Clip") live in the spec's displayChoices; canonical strings stay in choices.
    addRackModule(makeModuleDescriptor(LS(Modules::formant())));
    addRackModule(makeModuleDescriptor(LS(Modules::distortion())));
    addRackModule(makeModuleDescriptor(LS(Modules::wavefold())));
    addRackModule(makeModuleDescriptor(LS(Modules::bitcrush())));
    addRackModule(makeModuleDescriptor(LS(Modules::phaser())));
    addRackModule(makeModuleDescriptor(LS(Modules::chorus())));
    {
        // DELAY's free-running knob is TIME rather than RATE, but the relationship is identical.
        auto d = makeModuleDescriptor(LS(Modules::delay()));
        greyWhenSynced(d, lid(pre, P::delayTime), lid(pre, P::delaySyncDiv));
        addRackModule(std::move(d));
    }
    addRackModule(makeModuleDescriptor(LS(Modules::reverb())));
    });
    // Real visualizers (own instances, separate from the legacy ones behind the rack —
    // one-parent rule). setShowTitle(false): the module header already shows the title.
    // Sharing the one WaveformCapture across instances is safe (updateSnapshot is idempotent
    // per frame). Sample rate reaches them via the capture (set in prepareToPlay).
    auto* scope = new WaveformDisplay(processor.getWaveformCapture());
    scope->setShowTitle(false);
    scope->setEnableSource(apvts.getRawParameterValue(P::scopeOn));   // scopeOn off => freeze+blank
    rackOwned.add(scope);
    // visualOnly: the two VISUALIZATION modules are the only ones in the rack that nothing can be
    // heard from, so hiding them frees their height for good (see ModuleDescriptor::visualOnly).
    // Together they are one row of 2 units plus the zone header — measured at 286 px (1732 → 1446
    // of a 1929 px budget), which is what makes room for another module of that size without
    // touching the readability floor.
    add(Rack::Zone::Visualization, SizeClass::W12H2, ModuleType::Processor, "OSCILLOSCOPE", P::scopeOn,
        { Display{ scope, 12 } },
        [scope] { scope->resetTimeRange(); },   // ↺ restores the 10 ms default time-base
        /*visualOnly*/ true);
    auto* spec = new SpectrumDisplay(processor.getWaveformCapture());
    spec->setShowTitle(false);
    spec->setEnableSource(apvts.getRawParameterValue(P::spectrumOn));   // spectrumOn off => freeze+blank
    rackOwned.add(spec);
    // SPECTRUM has no adjustable state yet — its ↺ is a uniform-anatomy placeholder (a no-op
    // for now) so every module carries the same header controls; wire real params here later.
    add(Rack::Zone::Visualization, SizeClass::W12H2, ModuleType::Processor, "SPECTRUM", P::spectrumOn,
        { Display{ spec, 12 } },
        [] { },
        /*visualOnly*/ true);

    // The on-screen keyboard is itself a module (INPUT zone) so it can be hidden like any
    // other — e.g. when playing via an external MIDI keyboard. It wraps the existing keyboard
    // as a Display (AD-5; the editor owns its lifetime). enableParam keyboardOn is UI-only: it
    // dims the module and blocks the input of the keys and the wheels (see the poll below). The
    // ↺ resets BEND A / BEND B (body knobs; GLIDE's ↺ no longer does); the onReset is a no-op.
    // Full-width single row (W30H1). Its own info icon carries the play/shortcut help.
    // 22.2 addendum: pitch wheel and mod wheel left of the keys, then each layer's bend range.
    // BEND A / BEND B are GLIDE's layered bendRange / "b"bendRange (persisted there, hidden from
    // GLIDE's body) — fixed ids like LAYERS' knobs, so each moves only its own layer.
    // Story 22.14: HOLD — a latch in the title bar that plays the drone (C4, the edited layer's
    // sound) while it is on. It replaced the drone that started by itself. UI state in the
    // processor, polled by the frame: a played key, PLUCK or a started figure moves it too.
    // Standalone only — in a DAW the drone never sounds, so the switch is not shown.
    {
        ModuleDescriptor d;
        d.sizeClass = SizeClass::W30H1; d.type = ModuleType::Generator;
        d.id = "keyboard"; d.title = "KEYBOARD";
        d.defaultZone = Rack::Zone::Input;
        d.enableParam = P::keyboardOn;
        d.body = { Display{ wheels.get(), 2 },
                   K(P::bendRange, "BEND A"),
                   K(juce::String(Modules::kLayerBPrefix) + P::bendRange, "BEND B"),
                   Display{ keyboard.get(), 24 } };
        d.onReset = [] { };
        if (! processor.isHostedByDaw())
            d.headerActions.push_back({ "HOLD",
                                        "Hold the last played note or chord (C4 before any) on the edited layer's sound, to hear the patch without playing; the next key after letting go replaces it (Enter). With SPLIT this is HOLD A, the right side's on layer A (Shift+Enter)",
                                        {}, [this](bool on) { processor.setHold(on); },
                                        [this] { return processor.isHoldOn(); } });
        addRackModule(std::move(d));
    }

    // AD-16 (21.6): layer B's frames — every patch builder once more, with B's ids.
    pre = Modules::kLayerBPrefix;
    for (auto& build : patchBuilders)
        build();
    pre.clear();

    // Added LAST so the opaque rack covers the legacy body; the header chrome stays live.
    addAndMakeVisible(*rackBody);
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
        rackBody->setBounds(rb);
    }
}
