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
//   - A box with section headings (Story 12.12: the groups of a library) shows them as rows that
//     cannot be marked or picked. Typing filters the items; an item also stays when its GROUP
//     contains the text, so a group's name shows the whole group. A heading stays while one of
//     its items does.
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

    // The same with a group per item (parallel to `all`, may be shorter): an item also matches when
    // its group's name contains the text.
    inline juce::Array<int> searchMatches (const juce::StringArray& all, const juce::StringArray& groups, const juce::String& text)
    {
        juce::Array<int> hits;
        for (int i = 0; i < all.size(); ++i)
            if (text.isEmpty() || all[i].containsIgnoreCase (text) || groups[i].containsIgnoreCase (text))
                hits.add (i);
        return hits;
    }

    // A box's items and, parallel to them, the section heading each stands under ('' = none).
    // Headings are not items: the box counts, numbers and selects items only.
    inline void readBoxItems (juce::ComboBox& box, juce::StringArray& items, juce::StringArray& groups)
    {
        items.clear(); groups.clear();
        juce::String heading;
        for (juce::PopupMenu::MenuItemIterator it (*box.getRootMenu(), true); it.next();)
        {
            const auto& item = it.getItem();
            if (item.isSectionHeader) { heading = item.text; continue; }
            if (item.itemID == 0) continue;
            items.add (item.text);
            groups.add (heading);
        }
    }

    // Fills a box: the items with ids from 1, and a section heading before the first item of each
    // group. The counterpart of readBoxItems.
    inline void fillBoxItems (juce::ComboBox& box, const juce::StringArray& items, const juce::StringArray& groups)
    {
        juce::String last;
        for (int i = 0; i < items.size(); ++i)
        {
            if (groups[i] != last && groups[i].isNotEmpty()) box.addSectionHeading (groups[i]);
            last = groups[i];
            box.addItem (items[i], i + 1);
        }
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
        static constexpr int kRowH = 22, kLineH = 24, kMaxRows = 16, kPad = 6, kIndent = 10;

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
        int markedItem() const noexcept                { return juce::isPositiveAndBelow (mark, rows.size()) ? rows[mark] : -1; }
        bool keysArrived() const noexcept              { return gotKey; }
        // What the rows show right now - the window over the list; a heading reads '[Group]'.
        juce::StringArray visibleItems() const
        {
            juce::StringArray s;
            for (int r = 0; r < rowsVisible() && first + r < rows.size(); ++r) s.add (rowText (first + r, true));
            return s;
        }
        // Every row of the filtered list, headings as '[Group]'.
        juce::StringArray shownRows() const
        {
            juce::StringArray s;
            for (int r = 0; r < rows.size(); ++r) s.add (rowText (r, true));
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
            if (const int row = rowAt (e.getPosition()); row >= 0 && rows[row] >= 0 && row != mark) { mark = row; repaint(); }
        }
        void mouseUp (const juce::MouseEvent& e) override
        {
            if (const int row = rowAt (e.getPosition()); row >= 0 && rows[row] >= 0)   // a heading is not picked
                finish (rows[row]);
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
            for (int r = 0; r < rowsVisible() && first + r < rows.size(); ++r)
            {
                const int row = first + r;
                juce::Rectangle<int> cell (1, kLineH + r * kRowH, getWidth() - 2, kRowH);
                if (rows[row] < 0)
                {   // a group's heading: its name in bold over a hairline, never marked
                    g.setColour (ink.withAlpha (0.7f));
                    g.setFont (font.boldened());
                    g.drawText (rowText (row, false), cell.reduced (kPad, 0), juce::Justification::centredLeft, true);
                    g.setFont (font);
                    g.setColour (ink.withAlpha (0.25f));
                    g.fillRect (cell.getX() + kPad, cell.getBottom() - 2, cell.getWidth() - 2 * kPad, 1);
                    continue;
                }
                if (row == mark) { g.setColour (hi); g.fillRect (cell); }
                g.setColour (row == mark ? hiInk : ink);
                // A name longer than the row ends in an ellipsis - never a smaller font.
                g.drawText (items[rows[row]], cell.reduced (kPad, 0).withTrimmedLeft (grouped ? kIndent : 0),
                            juce::Justification::centredLeft, true);
                if (rows[row] == selectedAtOpen)
                {
                    g.setColour ((row == mark ? hiInk : ink).withAlpha (0.8f));
                    g.fillEllipse ((float) getWidth() - 12.0f, (float) cell.getCentreY() - 2.5f, 5.0f, 5.0f);
                }
            }
            if (rows.size() > rowsVisible())   // where in the list this window stands
            {
                const float track = (float) (rowsVisible() * kRowH);
                const float len = juce::jmax (12.0f, track * (float) rowsVisible() / (float) rows.size());
                const float pos = (track - len) * (float) first / (float) juce::jmax (1, rows.size() - rowsVisible());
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
            items.clear(); groups.clear();
            if (box != nullptr)
                readBoxItems (*box, items, groups);
            grouped = false;
            for (const auto& gname : groups) grouped = grouped || gname.isNotEmpty();
        }

        // Sets may arrive in the background while the list is open: the frame refills the box.
        void timerCallback() override
        {
            if (box == nullptr) { finish (-1); return; }
            juce::StringArray now, nowGroups;
            readBoxItems (*box, now, nowGroups);
            if (now != items || nowGroups != groups)
            {
                const juce::String markedName = markedItem() >= 0 ? items[markedItem()] : juce::String();
                readItems();
                selectedAtOpen = box->getSelectedItemIndex();
                refilter (false);
                if (const int at = rowOfName (markedName); at >= 0) { mark = at; keepMarkInView(); }
                place();
            }
        }

        int rowOfName (const juce::String& name) const
        {
            for (int r = 0; r < rows.size(); ++r)
                if (rows[r] >= 0 && items[rows[r]] == name) return r;
            return -1;
        }

        // A row's text: an item's name, or its group's for a heading (`marked`: as '[Group]').
        juce::String rowText (int row, bool marked) const
        {
            if (rows[row] >= 0) return items[rows[row]];
            const auto& name = groups[-rows[row] - 1];
            return marked ? "[" + name + "]" : name;
        }

        // The rows of `matches`: each item, and before the first item of a group its heading
        // (coded as -(item + 1): the item whose group it names).
        juce::Array<int> rowsFor (const juce::Array<int>& matches) const
        {
            juce::Array<int> r;
            juce::String last;
            for (const int i : matches)
            {
                if (groups[i] != last && groups[i].isNotEmpty()) r.add (-(i + 1));
                last = groups[i];
                r.add (i);
            }
            return r;
        }

        void refilter (bool markSelected)
        {
            shown = searchMatches (items, groups, filter);
            rows = rowsFor (shown);
            mark = shown.isEmpty() ? -1 : rows.indexOf (shown[0]);
            if (markSelected)
                if (const int at = selectedAtOpen >= 0 ? rows.indexOf (selectedAtOpen) : -1; at >= 0)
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
            return juce::isPositiveAndBelow (row, rows.size()) && (p.y - kLineH) / kRowH < rowsVisible() ? row : -1;
        }
        void scrollTo (int row)
        {
            first = juce::jlimit (0, juce::jmax (0, rows.size() - rowsVisible()), row);
            repaint();
        }
        void keepMarkInView()
        {
            if (mark < 0) return;
            // The first item of a group brings its heading into view with it.
            const int top = mark > 0 && rows[mark - 1] < 0 && rowsVisible() > 1 ? mark - 1 : mark;
            if (top < first)                        scrollTo (top);
            else if (mark >= first + rowsVisible()) scrollTo (mark - rowsVisible() + 1);
        }
        // `by` counts ITEMS: a heading is stepped over, never marked.
        void moveMark (int by)
        {
            if (shown.isEmpty()) return;
            const int at = juce::jmax (0, shown.indexOf (markedItem()));
            mark = rows.indexOf (shown[juce::jlimit (0, shown.size() - 1, at + by)]);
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
                widest = juce::jmax (widest, juce::GlyphArrangement::getStringWidthInt (font, s) + 2 * kPad + 14 + (grouped ? kIndent : 0));
            juce::Array<int> all;
            for (int i = 0; i < items.size(); ++i) all.add (i);
            const int fullRows = rowsFor (all).size();   // the unfiltered list, headings included
            const int w = juce::jmin (widest, juce::jmax (anchor.getWidth(), host->getWidth() - 8), 420);
            const int below = host->getHeight() - anchor.getBottom() - 4, above = anchor.getY() - 4;
            const bool down = below >= kLineH + 4 * kRowH || below >= above;
            const int room = down ? below : above;
            const int rows = juce::jlimit (1, kMaxRows, juce::jmin (juce::jmax (1, fullRows), (room - kLineH) / kRowH));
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
        juce::StringArray items, groups;   // groups: parallel to items, '' = no heading
        juce::Array<int> shown;      // indices into items
        juce::Array<int> rows;       // what is drawn: an item's index, or -(item + 1) = the heading of that item's group
        bool grouped = false;        // any heading at all: items stand indented under them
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
