#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <vector>
#include "SampleBank.h"

// VOCODER (Story 21.19, step B): a recording - 'the word' - shapes the sound of a layer.
//
//   the word   -> bank of band-passes -> a level follower per band      (Analysis, once per layer)
//   a voice    -> the same bank       -> each band times its level, summed   (Synth, per channel strip)
//
// The figures were heard in four offline rounds (16 bands, four band-pass biquads per band,
// follower 5 / 40 ms, the word above 5 kHz let through softly) and the two things those rounds
// did with the whole file at hand are fixed figures here, measured against the round's result:
// the carrier's bands are tilted by +3 dB per octave (a saw's band levels fall by that much), and
// the sibilance follows the carrier's level. See the story for the measurements.
namespace Vocoder
{
    inline constexpr int    kMaxBands = 24;
    inline constexpr int    kStages   = 4;                 // band-pass biquads in series per band
    inline constexpr int    kNumBandChoices = 3;           // the BANDS choice, in this order
    inline constexpr int    kBandChoices[kNumBandChoices] = { 8, 16, 24 };
    // The word 6 dB under the dry saw in RMS while it speaks - per band count, measured. Speech has
    // peaks: at this level they stand 1.5 to 1.9 times over the dry saw's, and a voice's sound is
    // limited to +/- 1 after its effects - louder, and one oscillator at its default AMP would clip.
    inline constexpr float  kLevel[kNumBandChoices] = { 3.50f, 5.71f, 7.39f };
    inline constexpr double kLowHz = 100.0, kHighHz = 8000.0;
    inline constexpr double kTiltDbPerOctave = 3.0, kTiltPivotHz = 1000.0;
    inline constexpr float  kSibilance   = 0.132f;         // 30 dB under the vocoded sound (one voice)
    inline constexpr double kSibilanceHz = 5000.0;
    inline constexpr double kAttackSeconds = 0.005;
    inline constexpr double kCarrierLevelSeconds = 0.030;
    inline constexpr float  kMaxWordGain = 100.0f;         // a quiet take is brought up by 40 dB at most
    inline constexpr float  kLevelFloor  = 1.0e-7f;        // below it a follower reads exactly 0

    inline int choiceOf (int bands) noexcept
    {
        for (int i = 0; i < kNumBandChoices; ++i)
            if (kBandChoices[i] == bands) return i;
        return 1;
    }

    // The bars' gains (Story 21.20): 24 values in dB are stored, on the 24-band grid - the curve
    // belongs to the frequency, not to the number of bars. At 8 and 16 bands each stored value
    // belongs to the bar whose centre is nearest in pitch. In half-24-band steps the centres are
    // 24: 1, 3, .. 47 - 16: 1.5, 4.5, .. 46.5 - 8: 3, 9, .. 45; at 16 every third value lies
    // exactly between two bars and goes to the lower one (a table, not a float comparison).
    inline constexpr float kGainMinDb = -24.0f, kGainMaxDb = 6.0f;
    inline int gainOwner (int choice, int value) noexcept
    {
        value = std::clamp (value, 0, kMaxBands - 1);
        switch (kBandChoices[std::clamp (choice, 0, kNumBandChoices - 1)])
        {
            case 8:  return value / 3;
            case 16: return 2 * (value / 3) + (value % 3 == 2 ? 1 : 0);
            default: return value;
        }
    }
    // What a bar shows and does: the mean of its values, in dB.
    inline float barGainDb (int choice, int bar, const float* db24) noexcept
    {
        float sum = 0.0f; int n = 0;
        for (int j = 0; j < kMaxBands; ++j)
            if (gainOwner (choice, j) == bar) { sum += db24[j]; ++n; }
        return n > 0 ? sum / (float) n : 0.0f;
    }
    // Levels of one band count as another's: through the 24 grid, each value its owner's.
    inline void mapLevels (int fromChoice, int toChoice, const float* from, float* to) noexcept
    {
        float sum[kMaxBands] {}; int n[kMaxBands] {};
        for (int j = 0; j < kMaxBands; ++j)
        {
            const int b = gainOwner (toChoice, j);
            sum[b] += from[gainOwner (fromChoice, j)]; ++n[b];
        }
        for (int b = 0; b < kMaxBands; ++b) to[b] = n[b] > 0 ? sum[b] / (float) n[b] : 0.0f;
    }

    // One band count at one sample rate: the band-passes and the gain each band's carrier gets.
    struct Coeffs
    {
        int   bands = kBandChoices[1];
        float b0[kMaxBands] {}, a1[kMaxBands] {}, a2[kMaxBands] {};
        float gain[kMaxBands] {};          // tilt x level
        float centreHz[kMaxBands] {};
        float carrierCoef = 0.0f;          // the carrier's level follower (sibilance)

        void set (int choice, double sampleRate) noexcept
        {
            constexpr double kTwoPi = 6.283185307179586;
            choice = std::clamp (choice, 0, kNumBandChoices - 1);
            bands = kBandChoices[choice];
            const double spacing = std::log2 (kHighHz / kLowHz) / (double) bands;   // octaves per band
            const double r = std::pow (2.0, spacing);
            // q per stage so that the cascade crosses its neighbour at -3 dB
            const double q = std::sqrt (r) / (r - 1.0) * std::sqrt (std::pow (2.0, 1.0 / (double) kStages) - 1.0);
            for (int k = 0; k < kMaxBands; ++k)
            {
                b0[k] = a1[k] = a2[k] = gain[k] = centreHz[k] = 0.0f;
                if (k >= bands) continue;
                const double f0 = std::min (kLowHz * std::pow (2.0, ((double) k + 0.5) * spacing), 0.45 * sampleRate);
                const double w = kTwoPi * f0 / sampleRate;
                const double alpha = std::sin (w) / (2.0 * q);
                b0[k] = (float) (alpha / (1.0 + alpha));
                a1[k] = (float) (-2.0 * std::cos (w) / (1.0 + alpha));
                a2[k] = (float) ((1.0 - alpha) / (1.0 + alpha));
                centreHz[k] = (float) f0;
                gain[k] = kLevel[choice] * (float) std::pow (10.0, kTiltDbPerOctave * std::log2 (f0 / kTiltPivotHz) / 20.0);
            }
            carrierCoef = (float) (1.0 - std::exp (-1.0 / (kCarrierLevelSeconds * sampleRate)));
        }
    };

    // The bank's memory for one signal. Band-wise arrays per stage: the loop over the bands has no
    // dependency between them.
    struct BankState
    {
        float s1[kStages][kMaxBands] {}, s2[kStages][kMaxBands] {};
        void reset() noexcept
        {
            for (auto& row : s1) std::fill (std::begin (row), std::end (row), 0.0f);
            for (auto& row : s2) std::fill (std::begin (row), std::end (row), 0.0f);
        }
    };

    // x through every band; y[k] is band k's output.
    // The arrays never overlap; saying so lets the compiler compute several bands at once.
   #if defined (_MSC_VER)
    #define JASS_VOCODER_RESTRICT __restrict
   #else
    #define JASS_VOCODER_RESTRICT __restrict__
   #endif
    inline void runBank (const Coeffs& c, BankState& st, float x, float* JASS_VOCODER_RESTRICT y) noexcept
    {
        const int n = c.bands;
        const float* JASS_VOCODER_RESTRICT b0 = c.b0;
        const float* JASS_VOCODER_RESTRICT a1 = c.a1;
        const float* JASS_VOCODER_RESTRICT a2 = c.a2;
        for (int k = 0; k < n; ++k) y[k] = x;
        for (int s = 0; s < kStages; ++s)
        {
            float* JASS_VOCODER_RESTRICT s1 = st.s1[s];
            float* JASS_VOCODER_RESTRICT s2 = st.s2[s];
            for (int k = 0; k < n; ++k)
            {
                const float in  = y[k];
                const float out = b0[k] * in + s1[k];
                s1[k] = s2[k] - a1[k] * out;
                s2[k] = -b0[k] * in - a2[k] * out;
                y[k]  = out;
            }
        }
    }
   #undef JASS_VOCODER_RESTRICT

    // What the voices read for one block: the levels per sample and band, and the sibilance.
    struct Block
    {
        const Coeffs* coeffs = nullptr;    // nullptr: the vocoder does not run this block
        const float*  levels = nullptr;    // [sample * kMaxBands + band]
        const float*  sibilance = nullptr; // [sample]
        int count = 0;                     // samples that are valid
        int choice = 1;

        bool running() const noexcept                 { return coeffs != nullptr && count > 0; }
        int  clampIndex (int i) const noexcept        { return std::clamp (i, 0, count - 1); }
        const float* levelsAt (int i) const noexcept  { return levels + (size_t) clampIndex (i) * kMaxBands; }
        float sibilanceAt (int i) const noexcept      { return sibilance[(size_t) clampIndex (i)]; }
    };

    // The word's side, once per layer. Audio thread; prepare() off it.
    class Analysis
    {
    public:
        void prepare (double rate, int maxBlock)
        {
            sampleRate = rate > 0.0 ? rate : 44100.0;
            for (int i = 0; i < kNumBandChoices; ++i) coeffs[i].set (i, sampleRate);
            capacity = std::max (maxBlock, 8192);   // a host may hand over more than it announced
            levels.assign ((size_t) capacity * kMaxBands, 0.0f);
            sibilance.assign ((size_t) capacity, 0.0f);
            attackCoef = (float) std::exp (-1.0 / (kAttackSeconds * sampleRate));
            hpCoef = (float) (1.0 / (1.0 + 6.283185307179586 * kSibilanceHz / sampleRate));
            reset();
        }

        void reset() noexcept
        {
            state.reset();
            std::fill (std::begin (follow), std::end (follow), 0.0f);
            hpX1 = hpY1 = hpX2 = hpY2 = 0.0f;
            position = 0.0;
            speaking = false;
            live = false;
            block = {};
            showNothing();
        }

        // The vocoder does not run this block (off, no set, nothing sounds).
        void idle() noexcept { block = {}; rested = true; showNothing(); }

        // The bars' gains for the blocks that follow: one factor per band of the choice that runs.
        void setBandGains (const float* perBand) noexcept { std::copy (perBand, perBand + kMaxBands, bandGain); }

        // What the bars show: each band's level as the voices read it (after its gain), at the end
        // of the last block. Any thread.
        float shownLevel (int band) const noexcept { return shown[(size_t) std::clamp (band, 0, kMaxBands - 1)].load (std::memory_order_relaxed); }

        // FREEZE (Story 21.20): the followers' levels as they stand are held. After the analysis
        // stood still (no key, the module off, no input) nothing speaks - nothing is held.
        void hold() noexcept
        {
            for (int k = 0; k < kMaxBands; ++k) held[k] = rested || lastChoice < 0 ? 0.0f : follow[k];
            heldChoice = std::max (lastChoice, 0);
        }
        void setHeld (const float* levels24, int choice) noexcept
        {
            std::copy (levels24, levels24 + kMaxBands, held);
            heldChoice = std::clamp (choice, 0, kNumBandChoices - 1);
        }
        const float* heldLevels() const noexcept { return held; }
        int heldBands() const noexcept           { return heldChoice; }

        // One block of the held colour: every sample the same levels (times the bars' gains), no
        // sibilance (it is the voice's own sound and cannot be held). Neither the word nor the
        // voice is read; the word's clock stands. BANDS changed meanwhile: the colour is carried
        // over to the new bars (mapLevels) and stays there.
        void processHeld (int choice, int numSamples) noexcept
        {
            block = {};
            if (capacity <= 0 || numSamples <= 0) return;
            choice = std::clamp (choice, 0, kNumBandChoices - 1);
            if (choice != heldChoice)
            {
                float mapped[kMaxBands];
                mapLevels (heldChoice, choice, held, mapped);
                std::copy (mapped, mapped + kMaxBands, held);
                heldChoice = choice;
            }
            const Coeffs& c = coeffs[choice];
            const int n = std::min (numSamples, capacity);
            float row[kMaxBands] {};
            for (int k = 0; k < c.bands; ++k) row[k] = held[k] * bandGain[k];
            for (int i = 0; i < n; ++i) std::copy (row, row + kMaxBands, levels.data() + (size_t) i * kMaxBands);
            std::fill (sibilance.begin(), sibilance.begin() + n, 0.0f);
            block.coeffs = &c;
            block.levels = levels.data();
            block.sibilance = sibilance.data();
            block.count = n;
            block.choice = choice;
            show (c, n);
        }

        // One block of the word. `restartAt`: the sample at which the word starts again, or -1.
        // `voices`: how many voices will add the sibilance - it is the same signal in each, so it
        // is handed out at 1 / sqrt (voices) to stand where it stands under one voice.
        // `speed`: the word's tempo as a factor (2 = twice as fast). Its pitch is the layer's, so
        // nothing else moves with it.
        void process (const SampleZone* zone, int choice, float releaseMs, bool loop, int numSamples, int restartAt, int voices = 1, double speed = 1.0) noexcept
        {
            block = {};
            if (zone == nullptr || zone->getLength() < 2 || capacity <= 0 || numSamples <= 0)
                return;
            choice = std::clamp (choice, 0, kNumBandChoices - 1);
            if (choice != lastChoice)
            {   // other bands: the old memory belongs to other filters
                state.reset();
                std::fill (std::begin (follow), std::end (follow), 0.0f);
                lastChoice = choice;
            }
            rested = false;
            if (live)
            {   // the live voice spoke until now (21.20): its memory is not the word's. lastZone is
                // nullptr since then, so the word speaks from its start just below.
                live = false;
                hpX1 = hpY1 = hpX2 = hpY2 = 0.0f;
            }
            if (zone != lastZone)
            {   // another word was picked: it speaks from its start
                lastZone = zone;
                position = 0.0;
                speaking = true;
                state.reset();   // ... and not with the last word's levels
                std::fill (std::begin (follow), std::end (follow), 0.0f);
            }
            const Coeffs& c = coeffs[choice];
            const int n = std::min (numSamples, capacity);
            const float gain = zone->rms > 0.0f ? std::min (1.0f / zone->rms, kMaxWordGain) : 0.0f;
            const double step = zone->fileSampleRate / sampleRate * std::clamp (speed, 0.1, 8.0);   // its own tempo, whatever the key
            const double length = (double) zone->getLength();
            const float* l = zone->getData (0);
            const float* r = zone->isStereo() ? zone->getData (1) : nullptr;
            const float releaseCoef = (float) std::exp (-1.0 / (std::clamp ((double) releaseMs, 1.0, 1000.0) * 0.001 * sampleRate));
            const float hissShare = 1.0f / std::sqrt ((float) std::max (1, voices));

            for (int i = 0; i < n; ++i)
            {
                if (i == restartAt) { position = 0.0; speaking = true; }
                float x = 0.0f;
                if (speaking)
                {
                    const int   i0 = (int) position;
                    const int   i1 = std::min (i0 + 1, zone->getLength() - 1);
                    const float t  = (float) (position - (double) i0);
                    float a = l[i0], b = l[i1];
                    if (r != nullptr) { a = 0.5f * (a + r[i0]); b = 0.5f * (b + r[i1]); }
                    x = gain * (a + t * (b - a));
                    position += step;
                    if (position >= length - 1.0)
                    {
                        if (loop) position = std::fmod (position, length - 1.0);
                        else      { speaking = false; position = 0.0; }
                    }
                }
                analyse (c, x, i, releaseCoef, hissShare);
            }
            if (numSamples > n)
            {   // a block longer than the buffers: the voices repeat the last levels, the word keeps
                // its time - and a key behind the buffers' end still starts it
                int rest = numSamples - n;
                if (restartAt >= n && restartAt < numSamples) { position = 0.0; speaking = true; rest = numSamples - restartAt; }
                if (speaking)
                {
                    position += step * (double) rest;
                    if (position >= length - 1.0)
                    {
                        if (loop) position = std::fmod (position, length - 1.0);
                        else      { speaking = false; position = 0.0; }
                    }
                }
            }
            block.coeffs = &c;
            block.levels = levels.data();
            block.sibilance = sibilance.data();
            block.count = n;
            block.choice = choice;
            show (c, n);
        }

        // LIVE (Story 21.20): one block of a voice that arrives now, already at a word's level
        // (Vocoder::LiveLevel) and at the instrument's rate. No clock: it speaks while it is there.
        // The word is forgotten - when LIVE goes off it starts from its beginning.
        void processLive (const float* voice, int choice, float releaseMs, int numSamples, int voices = 1) noexcept
        {
            block = {};
            if (voice == nullptr || capacity <= 0 || numSamples <= 0)
                return;
            choice = std::clamp (choice, 0, kNumBandChoices - 1);
            if (choice != lastChoice || ! live || rested)
            {   // other bands, the word spoke until now, or the analysis stood still (the module was
                // off, there was no input): the old memory is not this voice's
                state.reset();
                std::fill (std::begin (follow), std::end (follow), 0.0f);
                hpX1 = hpY1 = hpX2 = hpY2 = 0.0f;
                lastChoice = choice;
            }
            live = true;
            rested = false;
            lastZone = nullptr;
            position = 0.0;
            speaking = false;
            const Coeffs& c = coeffs[choice];
            const int n = std::min (numSamples, capacity);
            const float releaseCoef = (float) std::exp (-1.0 / (std::clamp ((double) releaseMs, 1.0, 1000.0) * 0.001 * sampleRate));
            const float hissShare = 1.0f / std::sqrt ((float) std::max (1, voices));
            for (int i = 0; i < n; ++i)
                analyse (c, std::isfinite (voice[i]) ? voice[i] : 0.0f, i, releaseCoef, hissShare);
            block.coeffs = &c;
            block.levels = levels.data();
            block.sibilance = sibilance.data();
            block.count = n;
            block.choice = choice;
            show (c, n);
        }
        bool isLive() const noexcept { return live; }

        const Block&  current() const noexcept          { return block; }
        const Coeffs& coeffsFor (int choice) const noexcept { return coeffs[std::clamp (choice, 0, kNumBandChoices - 1)]; }
        bool   isSpeaking() const noexcept               { return speaking; }
        // After how many samples the word, as the next process() will speak it, is over: 0 = it is
        // over already, a very large figure = it loops. For the clock: a key that arrives in the
        // block where the word ends is a key after its end (code review 2026-12-30).
        int samplesToEnd (const SampleZone* zone, bool loop, double speed) const noexcept
        {
            if (zone == nullptr || zone->getLength() < 2 || sampleRate <= 0.0) return 0;
            const bool fresh = zone != lastZone;
            if (! fresh && ! speaking) return 0;
            if (loop) return std::numeric_limits<int>::max();
            const double step = zone->fileSampleRate / sampleRate * std::clamp (speed, 0.1, 8.0);
            const double left = ((double) zone->getLength() - 1.0 - (fresh ? 0.0 : position)) / step;
            return (int) std::clamp (std::ceil (left), 0.0, 1.0e9);
        }
        double wordPosition() const noexcept             { return position; }   // frames of the recording

    private:
        // One sample of the modulator (the word or the live voice): the bank, a follower per band,
        // and what stands above 5 kHz (two one-pole high-passes), written at sample `i` of the block.
        void analyse (const Coeffs& c, float x, int i, float releaseCoef, float hissShare) noexcept
        {
            float bands[kMaxBands];
            runBank (c, state, x, bands);
            float* out = levels.data() + (size_t) i * kMaxBands;
            for (int k = 0; k < c.bands; ++k)
            {
                const float s  = std::abs (bands[k]);
                const float cf = s > follow[k] ? attackCoef : releaseCoef;
                float v = cf * follow[k] + (1.0f - cf) * s;
                if (v < kLevelFloor) v = 0.0f;
                follow[k] = v;
                out[k] = v * bandGain[k];   // the bar's gain; the follower itself stays the voice's
            }
            const float h1 = hpCoef * (hpY1 + x - hpX1);   hpX1 = x;  hpY1 = h1;
            float h2 = hpCoef * (hpY2 + h1 - hpX2);        hpX2 = h1;
            if (std::abs (h2) < 1.0e-12f) h2 = 0.0f;
            hpY2 = h2;
            sibilance[(size_t) i] = h2 * hissShare;
        }

        void show (const Coeffs& c, int n) noexcept
        {
            const float* last = levels.data() + (size_t) (n - 1) * kMaxBands;
            for (int k = 0; k < kMaxBands; ++k) shown[(size_t) k].store (k < c.bands ? last[k] : 0.0f, std::memory_order_relaxed);
            showing = true;
        }
        void showNothing() noexcept
        {
            if (! showing) return;
            for (auto& s : shown) s.store (0.0f, std::memory_order_relaxed);
            showing = false;
        }

        float bandGain[kMaxBands] { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 };
        float held[kMaxBands] {};          // FREEZE: the levels that stand
        int heldChoice = 1;
        std::array<std::atomic<float>, kMaxBands> shown {};
        bool showing = false;
        bool live = false;                 // the last block was a live voice's
        bool rested = false;               // the analysis has stood still since (idle): a live voice starts from nothing
        double sampleRate = 44100.0;
        Coeffs coeffs[kNumBandChoices];
        BankState state;
        float follow[kMaxBands] {};
        float attackCoef = 0.0f, hpCoef = 0.0f;
        float hpX1 = 0.0f, hpY1 = 0.0f, hpX2 = 0.0f, hpY2 = 0.0f;
        double position = 0.0;
        bool speaking = false;
        const SampleZone* lastZone = nullptr;
        int lastChoice = -1;
        int capacity = 0;
        std::vector<float> levels, sibilance;
        Block block;
    };

    // A voice's side, one per channel strip: the carrier through the bank, each band at the word's
    // level, plus the sibilance at the carrier's level; MIX against the dry carrier.
    struct Synth
    {
        bool  enabled = false;
        float mix = 1.0f;

        void reset() noexcept { state.reset(); carrierLevel = 0.0f; }

        float process (float x, const Coeffs& c, const float* levels, float sibilance) noexcept
        {
            float bands[kMaxBands];
            runBank (c, state, x, bands);
            float wet = 0.0f;
            for (int k = 0; k < c.bands; ++k)
                wet += bands[k] * c.gain[k] * levels[k];
            carrierLevel += c.carrierCoef * (std::abs (x) - carrierLevel);
            wet += kSibilance * sibilance * carrierLevel;
            return x + mix * (wet - x);
        }

    private:
        BankState state;
        float carrierLevel = 0.0f;
    };
}
