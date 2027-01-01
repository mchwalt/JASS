#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <vector>

// VOCODER LIVE (Story 21.20): the voice at an input shapes the layer's sound while one plays.
//
//   LiveFeed   the microphone's samples on their way from the microphone's callback thread to the
//              audio thread (the JASS app only - a host hands the voice over with the block)
//   LiveLevel  brings the voice to the level a word of SET has, whatever the input's level
//
// Only the voice's band LEVELS (a few Hz) and its hiss are used, never its waveform at pitch -
// that is why a linear interpolation and a read speed trimmed by a fraction of a percent are
// enough to join two devices' clocks.
namespace Vocoder
{
    // One writer (the microphone's callback), one reader (the audio thread); open / close on the
    // message thread, and only while the writer does not run (the device's callback is added after
    // open() and removed before close()). The ring is allocated once, in the constructor: nothing
    // is allocated or freed while any thread reads or writes.
    class LiveFeed
    {
    public:
        static constexpr std::uint64_t kSize = 1u << 18;   // 262144 samples: over 1 s at 192 kHz
        static constexpr double kMaxTrim = 0.005;          // the read speed follows the fill by up to 0.5 %

        LiveFeed() : ring ((size_t) kSize, 0.0f) {}

        // ── message thread ──────────────────────────────────────────────────────────────────────
        void open (double microphoneRate) noexcept
        {
            writerRate.store (microphoneRate > 0.0 ? microphoneRate : 48000.0);
            writerBlock.store (0);
            dry.store (0);
            generation.fetch_add (1);   // the reader starts afresh, behind whatever is in the ring
            opened.store (true);
        }
        void close() noexcept { opened.store (false); }
        bool isOpen() const noexcept { return opened.load(); }

        // ── the microphone's thread ─────────────────────────────────────────────────────────────
        void push (const float* x, int n) noexcept
        {
            if (x == nullptr || n <= 0) return;
            const std::uint64_t w = written.load (std::memory_order_relaxed);
            for (int i = 0; i < n; ++i)
                ring[(size_t) ((w + (std::uint64_t) i) & (kSize - 1))] = std::isfinite (x[i]) ? x[i] : 0.0f;
            if (n > writerBlock.load (std::memory_order_relaxed)) writerBlock.store (n, std::memory_order_relaxed);
            written.store (w + (std::uint64_t) n, std::memory_order_release);
        }

        // ── audio thread ────────────────────────────────────────────────────────────────────────
        // `n` samples of the voice at the instrument's rate. False: the microphone is not open
        // (`out` is untouched). True with zeros: it is open and nothing has arrived yet.
        bool read (float* out, int n, double readerRate) noexcept
        {
            if (! opened.load() || out == nullptr || n <= 0 || readerRate <= 0.0) return false;
            const int gen = generation.load();
            const std::uint64_t w = written.load (std::memory_order_acquire);
            if (gen != seenGeneration) { seenGeneration = gen; started = false; }
            const double ratio = writerRate.load() / readerRate;             // ring samples per output sample
            // What stands between the microphone and the reader when all is well: two of the
            // microphone's blocks (its callbacks do not come evenly) and one of the instrument's.
            const double target = 2.0 * (double) std::max (1, writerBlock.load (std::memory_order_relaxed)) + (double) n * ratio + 2.0;
            if (! started)
            {
                if ((double) w < target || writerBlock.load (std::memory_order_relaxed) == 0)
                { std::fill (out, out + n, 0.0f); return true; }
                position = (double) w - target;
                smoothedFill = target;
                started = true;
            }
            double fill = (double) w - position;
            if (fill > 3.0 * target || fill > (double) kSize - 2.0)   // far behind (a stall, a lapped ring): catch up
            { position = (double) w - target; fill = target; smoothedFill = target; }
            // The fill read at a block's start jumps by a microphone block from one read to the
            // next; the read speed follows its mean, not the jumps.
            smoothedFill += 0.05 * (fill - smoothedFill);
            const double trim = std::clamp ((smoothedFill - target) / target, -1.0, 1.0) * kMaxTrim;
            const double step = ratio * (1.0 + trim);
            for (int i = 0; i < n; ++i)
            {
                const std::uint64_t i0 = (std::uint64_t) position;
                if (i0 + 1 >= w)
                {   // the ring ran empty: silence, and wait for a full target again
                    std::fill (out + i, out + n, 0.0f);
                    started = false;
                    dry.fetch_add (1, std::memory_order_relaxed);
                    return true;
                }
                const float a = ring[(size_t) (i0 & (kSize - 1))], b = ring[(size_t) ((i0 + 1) & (kSize - 1))];
                out[i] = a + (float) (position - (double) i0) * (b - a);
                position += step;
            }
            return true;
        }

        // How far the reader is behind the microphone, in seconds (for the selftest and a read-out).
        double lagSeconds() const noexcept
        {
            const double rate = writerRate.load();
            return started && rate > 0.0 ? ((double) written.load() - position) / rate : 0.0;
        }

        // How often the ring ran empty since open (the microphone's callbacks came too late).
        int underruns() const noexcept { return dry.load (std::memory_order_relaxed); }

    private:
        std::vector<float> ring;
        std::atomic<std::uint64_t> written { 0 };
        std::atomic<double> writerRate { 48000.0 };
        std::atomic<int> writerBlock { 0 };      // the largest block the microphone delivered since open
        std::atomic<int> generation { 0 };
        std::atomic<bool> opened { false };
        // the reader's own
        std::atomic<int> dry { 0 };
        double position = 0.0, smoothedFill = 0.0;
        int seenGeneration = -1;
        bool started = false;
    };

    // A word is brought to RMS 1 over its whole file; a live voice has no whole file. This takes
    // the voice's level from its first 50 ms, then holds the loudest it has been and scales by it:
    // a voice at any steady level stands where a word stands, and the pauses between words do not
    // pump. The held level falls (slowly) only while the voice is near it - in silence it stands
    // still, so the room's noise is not brought up after a pause. Audio thread.
    class LiveLevel
    {
    public:
        static constexpr double kLevelSeconds = 0.050;   // the short-term level
        static constexpr double kFallSeconds  = 30.0;    // the held level falls this slowly while the voice is there
        static constexpr float  kLoudestOverRms = 2.2f;  // the loudest 50 ms of a word stand about 7 dB over its RMS (measured: 4 to 9 dB)
        static constexpr float  kMaxGain = 100.0f;       // + 40 dB, as a word's (Vocoder::kMaxWordGain)
        static constexpr float  kLimit = 8.0f;           // a word's peaks stand 17 to 19 dB over its RMS (measured)
        static constexpr float  kVoiceSquare = 1.0e-5f;  // - 50 dBFS: above it a voice is there
        static constexpr float  kNearSquare  = 0.01f;    // within 20 dB of the held level: the voice is 'near it'

        void prepare (double sampleRate) noexcept
        {
            const double rate = sampleRate > 0.0 ? sampleRate : 44100.0;
            levelCoef = (float) (1.0 - std::exp (-1.0 / (kLevelSeconds * rate)));
            fallCoef  = (float) std::exp (-2.0 / (kFallSeconds * rate));   // on the squared level
            seedSamples = (int) (kLevelSeconds * rate);
            reset();
        }
        // LIVE was switched on: the next voice sets the level anew.
        void reset() noexcept { meanSquare = heldSquare = 0.0f; seeding = 0; shown.store (0.0f, std::memory_order_relaxed); }

        // In place. Also keeps the input's peak for the module's meter.
        void process (float* x, int n) noexcept
        {
            const float floorSquare = (kLoudestOverRms / kMaxGain) * (kLoudestOverRms / kMaxGain);
            float top = 0.0f;
            for (int i = 0; i < n; ++i)
            {
                const float v = std::isfinite (x[i]) ? x[i] : 0.0f;
                top = std::max (top, std::abs (v));
                meanSquare += levelCoef * (v * v - meanSquare);
                if (seeding < seedSamples)
                {   // the first 50 ms of a voice: its level so far IS the level (a one-pole has
                    // reached 1 - e^-t/T of it after t)
                    if (meanSquare > kVoiceSquare || seeding > 0)
                    {
                        ++seeding;
                        const float reached = 1.0f - std::exp (-(float) seeding / (float) seedSamples);
                        heldSquare = std::max (heldSquare, meanSquare / std::max (reached, 0.05f));
                    }
                }
                else if (meanSquare >= heldSquare)            heldSquare = meanSquare;
                else if (meanSquare > heldSquare * kNearSquare) heldSquare = std::max (meanSquare, heldSquare * fallCoef);
                const float gain = heldSquare > 0.0f ? kLoudestOverRms / std::sqrt (std::max (heldSquare, floorSquare)) : 0.0f;
                x[i] = std::clamp (v * gain, -kLimit, kLimit);
            }
            if (meanSquare < 1.0e-20f) meanSquare = 0.0f;
            shown.store (top, std::memory_order_relaxed);
        }

        float peak() const noexcept { return shown.load (std::memory_order_relaxed); }   // any thread
        void  clearPeak() noexcept  { shown.store (0.0f, std::memory_order_relaxed); }

    private:
        float levelCoef = 0.0f, fallCoef = 1.0f;
        float meanSquare = 0.0f, heldSquare = 0.0f;
        int seedSamples = 2205, seeding = 0;
        std::atomic<float> shown { 0.0f };
    };
}
