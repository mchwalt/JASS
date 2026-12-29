#pragma once
#include <JuceHeader.h>

// Story 7.10: a long list is searched by typing.
//
// A juce::ComboBox opens a PopupMenu, which has no type-ahead; with a sample library of 40 and
// more entries the SET list is a scroll hunt. SearchCombo is a ComboBox whose list, from
// kSearchFrom items up, opens as a SearchList instead: a text line on top and the items under it.
//   - Typing narrows the list to the items that CONTAIN the text (case ignored, anywhere in the
//     name: 'str' finds 'VSCO Strings'). Backspace takes a letter back.
//   - Esc ends the filter: with text in the line it clears it and the whole list is back; with an
//     empty line it closes the list without a change (maintainer 2026-12-29).
//   - Up / Down move the mark, Enter picks it, a click picks, a click outside closes.
// The rule is the item count when the list opens - nothing here knows a module.
//
// The list is a child of the EDITOR the box stands in: the rack's scroller would
// clip it anywhere deeper. It is modal, so JUCE routes the keys to it although no rack widget
// takes focus, and it swallows every key: in the standalone the computer keyboard plays notes and
// 1 / 2 / 3 switch layers (set names carry digits). The editor asks isOpen() before it reads the
// note keys and the F keys, which it polls by itself.
// No TextEditor and no Viewport inside (a Viewport swallows Up / Down - Story 7.7's lesson).
namespace rack
{
    // Which items of `all` contain `text`, case ignored; an empty text keeps all. The one filter
    // rule, also used by the MODULES panel.
    inline juce::Array<int> searchMatches (const juce::StringArray& all, const juce::String& text)
    {
        juce::Array<int> hits;
        for (int i = 0; i < all.size(); ++i)
            if (text.isEmpty() || all[i].containsIgnoreCase (text))
                hits.add (i);
        return hits;
    }

    // What a key does to a filter line. Returns true when the text changed.
    inline bool searchTextKey (juce::String& text, const juce::KeyPress& key)
    {
        if (key.getKeyCode() == juce::KeyPress::backspaceKey)
        {
            if (text.isEmpty()) return false;
            text = text.dropLastCharacters (1);
            return true;
        }
        const juce::juce_wchar ch = key.getTextCharacter();
        if (ch >= 32 && ch != 127 && ! key.getModifiers().isCommandDown() && ! key.getModifiers().isCtrlDown())
        {
            text += juce::String::charToString (ch);
            return true;
        }
        return false;
    }

    class SearchList : public juce::Component, private juce::Timer
    {
    public:
        static constexpr int kRowH = 22, kLineH = 24, kMaxRows = 16, kPad = 6;

        // The one open list, or nullptr.
        static SearchList*& current() { static SearchList* open = nullptr; return open; }
        static bool isOpen() { return current() != nullptr; }

        // Opens the list of `box` inside the box's top-level component. `onClosed` runs on every
        // way out (a pick included), after the pick was written.
        static void open (juce::ComboBox& box, std::function<void()> onClosed)
        {
            close();
            // The editor, not the window around it: the editor carries the scale, and in a DAW
            // the window is the host's.
            juce::Component* host = box.findParentComponentOfClass<juce::AudioProcessorEditor>();
            if (host == nullptr) host = box.getTopLevelComponent();
            if (host == nullptr || host == &box)
            {
                if (onClosed) onClosed();
                return;
            }
            auto* list = new SearchList (box, std::move (onClosed));
            current() = list;
            host->addAndMakeVisible (list);
            list->place();
            list->enterModalState (true, nullptr, false);
            list->toFront (true);
        }

        static void close()
        {
            if (auto* list = current())
                list->finish (-1);
        }

        ~SearchList() override
        {
            if (current() == this) current() = nullptr;
        }

        // ---- what the selftest and the keys drive -------------------------------------------
        const juce::String& text() const noexcept      { return filter; }
        juce::StringArray shownItems() const
        {
            juce::StringArray s;
            for (const int i : shown) s.add (items[i]);
            return s;
        }
        int markedItem() const noexcept                { return juce::isPositiveAndBelow (mark, shown.size()) ? shown[mark] : -1; }
        bool keysArrived() const noexcept              { return gotKey; }
        // The entries the rows show right now - the window over shownItems().
        juce::StringArray visibleItems() const
        {
            juce::StringArray s;
            for (int r = 0; r < rowsVisible() && first + r < shown.size(); ++r) s.add (items[shown[first + r]]);
            return s;
        }
        int rowCount() const                           { return rowsVisible(); }

        bool keyPressed (const juce::KeyPress& key) override
        {
            gotKey = true;
            const int code = key.getKeyCode();
            if (code == juce::KeyPress::escapeKey)
            {
                if (filter.isNotEmpty()) { filter.clear(); refilter (true); }
                else                     finish (-1);
            }
            else if (code == juce::KeyPress::returnKey)
            {
                if (const int item = markedItem(); item >= 0)
                    finish (item);
            }
            else if (code == juce::KeyPress::upKey)        moveMark (-1);
            else if (code == juce::KeyPress::downKey)      moveMark (1);
            else if (code == juce::KeyPress::pageUpKey)    moveMark (-rowsVisible());
            else if (code == juce::KeyPress::pageDownKey)  moveMark (rowsVisible());
            else if (searchTextKey (filter, key))          refilter (false);
            return true;   // every key ends here: nothing plays a note or switches a layer
        }
        bool keyStateChanged (bool) override { return true; }

        void mouseMove (const juce::MouseEvent& e) override
        {
            if (const int row = rowAt (e.getPosition()); row >= 0 && row != mark) { mark = row; repaint(); }
        }
        void mouseUp (const juce::MouseEvent& e) override
        {
            if (const int row = rowAt (e.getPosition()); row >= 0)
                finish (shown[row]);
        }
        void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& w) override
        {
            // Consumed here: the rack underneath must not roll.
            scrollTo (first - juce::roundToInt (w.deltaY * 8.0f + (w.deltaY > 0 ? 0.5f : -0.5f)));
        }
        void inputAttemptWhenModal() override { finish (-1); }   // a click outside

        void paint (juce::Graphics& g) override
        {
            auto& lf = getLookAndFeel();
            const auto back = lf.findColour (juce::PopupMenu::backgroundColourId);
            const auto ink  = lf.findColour (juce::PopupMenu::textColourId);
            const auto hi   = lf.findColour (juce::PopupMenu::highlightedBackgroundColourId);
            const auto hiInk = lf.findColour (juce::PopupMenu::highlightedTextColourId);
            g.fillAll (back);
            g.setColour (ink.withAlpha (0.5f));
            g.drawRect (getLocalBounds());
            g.setFont (font);

            auto line = getLocalBounds().removeFromTop (kLineH);
            g.setColour (ink.withAlpha (0.12f));
            g.fillRect (line.reduced (1));
            g.setColour (filter.isEmpty() ? ink.withAlpha (0.55f) : ink);
            // No caret before a key has arrived: in a DAW the host may keep the keys for itself.
            g.drawText (filter.isEmpty() ? juce::String (gotKey ? "" : "type to filter") : filter + "_",
                        line.reduced (kPad, 0), juce::Justification::centredLeft, true);

            if (shown.isEmpty())
            {
                g.setColour (ink.withAlpha (0.55f));
                g.drawText ("no match", juce::Rectangle<int> (0, kLineH, getWidth(), kRowH).reduced (kPad, 0),
                            juce::Justification::centredLeft, true);
                return;
            }
            for (int r = 0; r < rowsVisible() && first + r < shown.size(); ++r)
            {
                const int row = first + r;
                juce::Rectangle<int> cell (1, kLineH + r * kRowH, getWidth() - 2, kRowH);
                if (row == mark) { g.setColour (hi); g.fillRect (cell); }
                g.setColour (row == mark ? hiInk : ink);
                // A name longer than the row ends in an ellipsis - never a smaller font.
                g.drawText (items[shown[row]], cell.reduced (kPad, 0), juce::Justification::centredLeft, true);
                if (shown[row] == selectedAtOpen)
                {
                    g.setColour ((row == mark ? hiInk : ink).withAlpha (0.8f));
                    g.fillEllipse ((float) getWidth() - 12.0f, (float) cell.getCentreY() - 2.5f, 5.0f, 5.0f);
                }
            }
            if (shown.size() > rowsVisible())   // where in the list this window stands
            {
                const float track = (float) (rowsVisible() * kRowH);
                const float len = juce::jmax (12.0f, track * (float) rowsVisible() / (float) shown.size());
                const float pos = (track - len) * (float) first / (float) juce::jmax (1, shown.size() - rowsVisible());
                g.setColour (ink.withAlpha (0.35f));
                g.fillRect ((float) getWidth() - 4.0f, (float) kLineH + pos, 3.0f, len);
            }
        }

    private:
        SearchList (juce::ComboBox& b, std::function<void()> closed)
            : box (&b), onClosed (std::move (closed)), font (b.getLookAndFeel().getComboBoxFont (b))
        {
            setWantsKeyboardFocus (true);
            setAlwaysOnTop (true);
            readItems();
            selectedAtOpen = b.getSelectedItemIndex();
            refilter (true);
            startTimerHz (10);
        }

        void readItems()
        {
            items.clear();
            if (box != nullptr)
                for (int i = 0; i < box->getNumItems(); ++i)
                    items.add (box->getItemText (i));
        }

        // Sets may arrive in the background while the list is open: the frame refills the box.
        void timerCallback() override
        {
            if (box == nullptr) { finish (-1); return; }
            juce::StringArray now;
            for (int i = 0; i < box->getNumItems(); ++i) now.add (box->getItemText (i));
            if (now != items)
            {
                const juce::String markedName = markedItem() >= 0 ? items[markedItem()] : juce::String();
                items = now;
                selectedAtOpen = box->getSelectedItemIndex();
                refilter (false);
                if (const int at = shownIndexOfName (markedName); at >= 0) { mark = at; keepMarkInView(); }
                place();
            }
        }

        int shownIndexOfName (const juce::String& name) const
        {
            for (int r = 0; r < shown.size(); ++r)
                if (items[shown[r]] == name) return r;
            return -1;
        }

        void refilter (bool markSelected)
        {
            shown = searchMatches (items, filter);
            mark = shown.isEmpty() ? -1 : 0;
            if (markSelected)
                if (const int at = shown.indexOf (selectedAtOpen); at >= 0)
                    mark = at;
            first = 0;
            keepMarkInView();
            repaint();
        }

        int rowsVisible() const { return juce::jmax (1, (getHeight() - kLineH) / kRowH); }
        int rowAt (juce::Point<int> p) const
        {
            if (p.y < kLineH || p.x < 0 || p.x >= getWidth()) return -1;
            const int row = first + (p.y - kLineH) / kRowH;
            return juce::isPositiveAndBelow (row, shown.size()) && (p.y - kLineH) / kRowH < rowsVisible() ? row : -1;
        }
        void scrollTo (int row)
        {
            first = juce::jlimit (0, juce::jmax (0, shown.size() - rowsVisible()), row);
            repaint();
        }
        void keepMarkInView()
        {
            if (mark < 0) return;
            if (mark < first)                       scrollTo (mark);
            else if (mark >= first + rowsVisible()) scrollTo (mark - rowsVisible() + 1);
        }
        void moveMark (int by)
        {
            if (shown.isEmpty()) return;
            mark = juce::jlimit (0, shown.size() - 1, mark + by);
            keepMarkInView();
            repaint();
        }

        // Under the box when there is room, else above it; never outside the host.
        void place()
        {
            auto* host = getParentComponent();
            if (host == nullptr || box == nullptr) return;
            const auto anchor = host->getLocalArea (box.getComponent(), box->getLocalBounds());
            int widest = anchor.getWidth();
            for (const auto& s : items)
                widest = juce::jmax (widest, juce::GlyphArrangement::getStringWidthInt (font, s) + 2 * kPad + 14);
            const int w = juce::jmin (widest, juce::jmax (anchor.getWidth(), host->getWidth() - 8), 420);
            const int below = host->getHeight() - anchor.getBottom() - 4, above = anchor.getY() - 4;
            const bool down = below >= kLineH + 4 * kRowH || below >= above;
            const int room = down ? below : above;
            const int rows = juce::jlimit (1, kMaxRows, juce::jmin (juce::jmax (1, items.size()), (room - kLineH) / kRowH));
            const int h = kLineH + rows * kRowH;
            const int x = juce::jlimit (4, juce::jmax (4, host->getWidth() - w - 4), anchor.getX());
            setBounds (x, down ? anchor.getBottom() : anchor.getY() - h, w, h);
            // The first row was chosen before the height was known (one row then): with the last
            // entry current it stood on that entry, alone on top of empty rows. Fill the rows.
            scrollTo (first);
            keepMarkInView();
        }

        // item >= 0: pick it. Every way out ends here.
        void finish (int item)
        {
            if (finished) return;
            finished = true;
            stopTimer();
            if (current() == this) current() = nullptr;
            exitModalState (0);
            setVisible (false);
            auto closed = std::move (onClosed);
            juce::Component::SafePointer<juce::ComboBox> target (box.getComponent());
            const juce::String name = juce::isPositiveAndBelow (item, items.size()) ? items[item] : juce::String();
            juce::MessageManager::callAsync ([self = juce::Component::SafePointer<SearchList> (this)] { delete self.getComponent(); });
            if (target != nullptr && item >= 0)
            {
                // By name where the box still has it there, else by what stands at the position now
                // (the box may have been refilled since the snapshot).
                int at = item < target->getNumItems() && target->getItemText (item) == name ? item : -1;
                for (int i = 0; at < 0 && i < target->getNumItems(); ++i)
                    if (target->getItemText (i) == name) at = i;
                if (at >= 0)
                    target->setSelectedItemIndex (at, juce::sendNotificationSync);
            }
            if (closed) closed();
        }

        juce::Component::SafePointer<juce::ComboBox> box;
        std::function<void()> onClosed;
        juce::Font font;
        juce::StringArray items;
        juce::Array<int> shown;      // indices into items
        juce::String filter;
        int mark = -1, first = 0, selectedAtOpen = -1;
        bool gotKey = false, finished = false;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SearchList)
    };

    // A ComboBox whose long list opens as a SearchList.
    class SearchCombo : public juce::ComboBox
    {
    public:
        static constexpr int kSearchFrom = 13;   // a list of up to 12 items opens as it always did

        // Which way the last showPopup went - what the selftest reads instead of a window.
        enum class Opened { None, Menu, Search };
        Opened lastOpened = Opened::None;
        static bool& menusSuppressedForTest() { static bool off = false; return off; }

        void showPopup() override
        {
            if (getNumItems() >= kSearchFrom)
            {
                lastOpened = Opened::Search;
                // hidePopup on every way out: the box holds 'menu active' from before showPopup,
                // and with it standing it never opens again and ignores the wheel.
                SearchList::open (*this, [safe = juce::Component::SafePointer<SearchCombo> (this)]
                {
                    if (safe != nullptr) safe->hidePopup();
                });
                return;
            }
            lastOpened = Opened::Menu;
            if (menusSuppressedForTest()) { hidePopup(); return; }   // no desktop window in a test run
            juce::ComboBox::showPopup();
        }
    };
}
