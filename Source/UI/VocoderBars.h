#pragma once
#include <JuceHeader.h>
#include <functional>
#include "../DSP/VocoderBank.h"

// VOCODER's bars (Story 21.20): one bar per band - 8, 16 or 24 as BANDS says, low on the left.
// A bar's filling is the band's level as the voices read it right now (the word, the live voice
// or the colour FREEZE holds, after the bar's gain). Each bar is a fader too: dragging it sets
// the band's gain, drawn as a line across the bar; a double-click puts it back to 0 dB.
//
// The gains are 24 parameters on the 24-band grid (Vocoder::gainOwner): a bar shows the mean of
// the values it owns and sets all of them, so a curve drawn at 16 keeps its shape at 8 and 24.
class VocoderBars : public juce::Component, private juce::Timer
{
public:
    std::function<int()>        choice;   // BANDS, as Vocoder::kBandChoices counts
    std::function<float (int)>  level;    // a band's level, 0..about 1
    std::array<juce::RangedAudioParameter*, Vocoder::kMaxBands> gains {};   // dB, the 24-band grid

    VocoderBars() { startTimerHz (30); }

    int bars() const { return Vocoder::kBandChoices[std::clamp (choice ? choice() : 1, 0, Vocoder::kNumBandChoices - 1)]; }

    // A bar's gain in dB, as it is shown and applied.
    float barDb (int bar) const
    {
        float db[Vocoder::kMaxBands];
        for (int j = 0; j < Vocoder::kMaxBands; ++j) db[j] = valueOf (j);
        return Vocoder::barGainDb (currentChoice(), bar, db);
    }
    // The player moved a bar: every value it owns, one gesture.
    void setBarDb (int bar, float db)
    {
        beginBar (bar);
        writeBar (bar, db);
        endBar (bar);
    }
    void resetBar (int bar) { setBarDb (bar, 0.0f); }

    void paint (juce::Graphics& g) override
    {
        const auto ink = findColour (juce::Label::textColourId);
        const auto area = plot();
        const int n = bars();
        const float w = area.getWidth() / (float) n;
        for (int b = 0; b < n; ++b)
        {
            const auto bar = juce::Rectangle<float> (area.getX() + (float) b * w, area.getY(), w, area.getHeight()).reduced (juce::jmin (1.5f, w * 0.12f), 0.0f);
            g.setColour (ink.withAlpha (b == dragged ? 0.22f : 0.12f));
            g.fillRect (bar);
            // the level: - 48 dB .. 0 dB over the bar's height
            const float db = juce::Decibels::gainToDecibels (b < (int) shownLevels.size() ? shownLevels[(size_t) b] : 0.0f, -48.0f);
            const float part = juce::jlimit (0.0f, 1.0f, (db + 48.0f) / 48.0f);
            g.setColour (juce::Colour (0xff22d3ee));
            g.fillRect (bar.withTop (bar.getBottom() - bar.getHeight() * part));
            // the gain: a line across the bar
            const float y = yOfDb (barDb (b), area);
            g.setColour (ink.withAlpha (0.9f));
            g.fillRect (juce::Rectangle<float> (bar.getX(), y - 1.0f, bar.getWidth(), 2.0f));
        }
        // 0 dB, so a curve can be read against it
        g.setColour (ink.withAlpha (0.25f));
        g.fillRect (juce::Rectangle<float> (area.getX(), yOfDb (0.0f, area), area.getWidth(), 1.0f));
        if (dragged >= 0)
        {   // what the hand sets, said in a fixed place
            const float db = barDb (dragged);
            const float hz = (float) (Vocoder::kLowHz * std::pow (Vocoder::kHighHz / Vocoder::kLowHz, ((double) dragged + 0.5) / (double) n));
            const auto text = (db > 0.0f ? "+" : "") + juce::String (db, 1) + " dB  "
                            + (hz >= 1000.0f ? juce::String (hz / 1000.0f, 1) + " kHz" : juce::String (juce::roundToInt (hz)) + " Hz");
            g.setColour (ink.withAlpha (0.85f));
            g.setFont (juce::Font (juce::FontOptions (13.0f)));
            g.drawText (text, getLocalBounds().reduced (6, 2).removeFromTop (16), juce::Justification::centredRight, false);
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        dragged = barAt (e.position.x);
        if (dragged < 0) return;
        beginBar (dragged);
        writeBar (dragged, dbOfY (e.position.y));
        repaint();
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (dragged < 0) return;
        writeBar (dragged, dbOfY (e.position.y));
        repaint();
    }
    void mouseUp (const juce::MouseEvent&) override
    {
        if (dragged >= 0) endBar (dragged);
        dragged = -1;
        repaint();
    }
    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (const int b = barAt (e.position.x); b >= 0) resetBar (b);
        repaint();
    }

    // For the selftest: where a bar lies and what the component last drew.
    juce::Rectangle<float> plotForTest() const { return plot(); }
    float shownForTest (int bar) const { return bar >= 0 && bar < (int) shownLevels.size() ? shownLevels[(size_t) bar] : 0.0f; }
    void refreshForTest() { timerCallback(); }

private:
    int currentChoice() const { return std::clamp (choice ? choice() : 1, 0, Vocoder::kNumBandChoices - 1); }
    float valueOf (int j) const
    {
        auto* p = gains[(size_t) j];
        return p != nullptr ? p->convertFrom0to1 (p->getValue()) : 0.0f;
    }
    juce::Rectangle<float> plot() const { return getLocalBounds().toFloat().reduced (6.0f, 4.0f).withTrimmedTop (16.0f); }
    static float yOfDb (float db, juce::Rectangle<float> area)
    {
        const float part = (juce::jlimit (Vocoder::kGainMinDb, Vocoder::kGainMaxDb, db) - Vocoder::kGainMinDb) / (Vocoder::kGainMaxDb - Vocoder::kGainMinDb);
        return area.getBottom() - part * area.getHeight();
    }
    float dbOfY (float y) const
    {
        const auto area = plot();
        if (area.getHeight() <= 0.0f) return 0.0f;
        const float part = juce::jlimit (0.0f, 1.0f, (area.getBottom() - y) / area.getHeight());
        const float db = Vocoder::kGainMinDb + part * (Vocoder::kGainMaxDb - Vocoder::kGainMinDb);
        return std::abs (db) < 0.75f ? 0.0f : db;   // 0 dB catches the hand
    }
    int barAt (float x) const
    {
        const auto area = plot();
        if (area.getWidth() <= 0.0f || x < area.getX() || x >= area.getRight()) return -1;
        return juce::jlimit (0, bars() - 1, (int) ((x - area.getX()) / area.getWidth() * (float) bars()));
    }
    template <typename Fn> void eachOwned (int bar, Fn&& fn)
    {
        const int c = currentChoice();
        for (int j = 0; j < Vocoder::kMaxBands; ++j)
            if (Vocoder::gainOwner (c, j) == bar && gains[(size_t) j] != nullptr) fn (*gains[(size_t) j]);
    }
    void beginBar (int bar) { eachOwned (bar, [] (juce::RangedAudioParameter& p) { p.beginChangeGesture(); }); }
    void endBar (int bar)   { eachOwned (bar, [] (juce::RangedAudioParameter& p) { p.endChangeGesture(); }); }
    void writeBar (int bar, float db)
    {
        db = juce::jlimit (Vocoder::kGainMinDb, Vocoder::kGainMaxDb, db);
        eachOwned (bar, [db] (juce::RangedAudioParameter& p) { p.setValueNotifyingHost (p.convertTo0to1 (db)); });
    }

    void timerCallback() override
    {
        const int n = bars();
        bool moved = (int) shownLevels.size() != n;
        shownLevels.resize ((size_t) n, 0.0f);
        float db[Vocoder::kMaxBands];
        for (int j = 0; j < Vocoder::kMaxBands; ++j) { db[j] = valueOf (j); moved = moved || db[j] != shownDb[j]; shownDb[j] = db[j]; }
        for (int b = 0; b < n; ++b)
        {
            const float now = level ? level (b) : 0.0f;
            const float next = juce::jmax (now, shownLevels[(size_t) b] * 0.85f) < 1.0e-4f ? 0.0f : juce::jmax (now, shownLevels[(size_t) b] * 0.85f);
            moved = moved || std::abs (next - shownLevels[(size_t) b]) > 1.0e-4f;
            shownLevels[(size_t) b] = next;
        }
        if (moved) repaint();
    }

    std::vector<float> shownLevels;
    float shownDb[Vocoder::kMaxBands] {};
    int dragged = -1;
};
