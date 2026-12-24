#pragma once
#include <JuceHeader.h>
#include "../Audio/Parameters.h"
#include "rack/ModuleDescriptor.h"   // LiveFeedReceiver
#include "../DSP/OscWaveView.h"       // renderWavePeriod + OscMod

// Moved out of PluginEditor.h (Story 2.5): the module that shows this component builds it itself
// (its *Bind.h), so the class must not live in the editor's header.

// OSC wave view (Story 21.12): two periods of the oscillator's wave, rendered offline through the
// real Oscillator code (renderWavePeriod, DSP/OscWaveView.h) from the module's WAVE, ROUND, FB,
// VOICES, DETUNE and MIX plus the live modulation the frame feeds it (the same idle feed that
// lights the knob rings: LFOs, CHAOS, mod wheel - not envelope / velocity). Normalised: shape, not
// level. A 20 Hz change check; the render itself happens only in paint, i.e. only while the view
// is showing (folded behind the WAVE latch = hidden = nothing rendered) and the values moved.
class OscWaveDisplay : public juce::Component, public rack::LiveFeedReceiver, private juce::Timer
{
public:
    // `oscIndex` 1..3; `layerPrefix` "" = layer A, "b" = layer B (OSC params are layered).
    OscWaveDisplay(juce::AudioProcessorValueTreeState& apvts, juce::Colour colour, int oscIndex,
                   const juce::String& layerPrefix = {})
        : col(colour), osc(juce::jlimit(1, 3, oscIndex) - 1)
    {
        namespace P = Parameters::ID;
        const int i = osc + 1;
        pWave   = apvts.getRawParameterValue(layerPrefix + P::oscWave(i));
        pRound  = apvts.getRawParameterValue(layerPrefix + P::oscRound(i));
        pFb     = apvts.getRawParameterValue(layerPrefix + P::oscFeedback(i));
        pVoices = apvts.getRawParameterValue(layerPrefix + P::oscUniVoices(i));
        pDetune = apvts.getRawParameterValue(layerPrefix + P::oscUniDetune(i));
        pMix    = apvts.getRawParameterValue(layerPrefix + P::oscSsMix(i));
        setInterceptsMouseClicks(false, false);
        startTimerHz(20);
    }
    ~OscWaveDisplay() override { stopTimer(); }

    void paint(juce::Graphics&) override;

    // rack::LiveFeedReceiver: this OSC's own offsets plus the "Alle OSC" ones.
    void setLiveFeed(const rack::LiveModFeed& feed) override
    {
        auto pick = [&feed, this] (LFOTarget t)
        {
            return Offset { feed.byTarget[(size_t) t], feed.osc[osc][ModDest::oscParamSlot(t)] };
        };
        mRound  = pick(LFOTarget::OscRound);
        mFb     = pick(LFOTarget::OscFeedback);
        mDetune = pick(LFOTarget::OscDetune);
        mVoices = pick(LFOTarget::OscVoices);
        check();
    }

    // The values the picture is drawn with: the knobs plus the fed modulation, scaled and clamped
    // as the voice does (OscMod).
    OscViewParams currentParams() const;

private:
    struct Offset { float global = 0.0f, own = 0.0f; };

    void timerCallback() override { check(); }
    void check()
    {
        if (! isShowing()) return;   // folded or hidden: no work at all
        if (currentParams() != drawn) repaint();
    }

    std::atomic<float> *pWave = nullptr, *pRound = nullptr, *pFb = nullptr,
                       *pVoices = nullptr, *pDetune = nullptr, *pMix = nullptr;
    Offset mRound, mFb, mDetune, mVoices;
    OscViewParams drawn;           // what `wave` was rendered from
    std::vector<float> wave;       // two periods, normalised (empty = not rendered yet)
    juce::Colour col;
    int osc = 0;                   // 0..2
};
