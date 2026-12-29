#pragma once
#include <JuceHeader.h>
#include <atomic>
#include <vector>
#include <cmath>

// Story 21.19, step A: a take from the microphone becomes a sample of the library.
//
// Three parts, each usable without the others:
//   Recorder  - takes blocks of mono samples and keeps them; knows no device. The audio callback
//               calls process(), which copies into memory reserved beforehand and does nothing
//               else: no allocation, no file. The selftest feeds it by hand.
//   names     - 'Take 001', 'Take 002', ... The next number is one above the highest that the
//               WHOLE library or the store knows: a number is never used twice in a session,
//               because the store never unloads and would answer a reused name with the old take.
//   writeTake - 24-bit mono WAV into Samples/Vocoder (a group of the library by Story 12.12, so
//               SAMPLER lists the takes under [Vocoder] with no code of its own).
namespace Takes
{
    inline constexpr const char* kGroupFolder = "Vocoder";
    inline constexpr double kMaxSeconds = 60.0;       // the sampler's per-file cap (SampleSet::kMaxSeconds)
    inline constexpr float  kSilencePeak = 0.001f;    // -60 dBFS: a take that never rises above it is no take
    inline constexpr float  kTargetPeak  = 0.7079f;   // -3 dBFS: where a take's loudest sample is brought to
    inline constexpr double kLeadSeconds = 0.005;     // kept before the first sound, so its onset is whole
    inline constexpr double kTailSeconds = 0.25;      // kept after the last sound

    class Recorder
    {
    public:
        // Message thread, BEFORE the first process(): reserves the whole take.
        void prepare (double sampleRate, double maxSeconds = kMaxSeconds)
        {
            rate = sampleRate > 0.0 ? sampleRate : 44100.0;
            data.assign ((size_t) juce::jmax (1.0, std::floor (rate * maxSeconds)), 0.0f);
            written.store (0, std::memory_order_release);
            blockPeak.store (0.0f, std::memory_order_release);
        }

        // Audio thread. Copies what still fits; a full recorder ignores the rest.
        void process (const float* in, int numSamples) noexcept
        {
            const int at = written.load (std::memory_order_relaxed);
            const int n = juce::jmin (numSamples, (int) data.size() - at);
            if (in == nullptr || n <= 0) return;
            float peak = 0.0f;
            for (int i = 0; i < n; ++i)
            {
                const float x = in[i];
                data[(size_t) (at + i)] = x;
                peak = juce::jmax (peak, std::abs (x));
            }
            blockPeak.store (peak, std::memory_order_relaxed);
            written.store (at + n, std::memory_order_release);
        }

        int    frames() const noexcept     { return written.load (std::memory_order_acquire); }
        double seconds() const noexcept    { return (double) frames() / rate; }
        bool   full() const noexcept       { return frames() >= (int) data.size(); }
        float  level() const noexcept      { return blockPeak.load (std::memory_order_relaxed); }   // the last block's peak
        double sampleRate() const noexcept { return rate; }
        const float* memory() const noexcept { return data.data(); }   // the selftest: the address never moves

        // Message thread, AFTER the source has stopped calling process(). The take as one mono
        // buffer; empty when it holds nothing above kSilencePeak.
        //   trim:      silence before the first sound goes (a key must speak at once), the end
        //              keeps a short tail. START / END of the SAMPLER do the rest.
        //   normalise: the loudest sample is brought to -3 dBFS (a laptop microphone gives a set
        //              far quieter than the others).
        juce::AudioBuffer<float> finish (bool trim, bool normalise) const
        {
            const int n = frames();
            float peak = 0.0f;
            for (int i = 0; i < n; ++i) peak = juce::jmax (peak, std::abs (data[(size_t) i]));
            if (n <= 0 || peak < kSilencePeak) return {};

            int from = 0, to = n;
            if (trim)
            {
                const float gate = juce::jmax (kSilencePeak, peak * 0.02f);   // 34 dB under the take's peak
                int first = 0, last = n - 1;
                while (first < n && std::abs (data[(size_t) first]) < gate) ++first;
                while (last > first && std::abs (data[(size_t) last]) < gate) --last;
                from = juce::jmax (0, first - (int) std::lround (kLeadSeconds * rate));
                to   = juce::jmin (n, last + 1 + (int) std::lround (kTailSeconds * rate));
            }
            juce::AudioBuffer<float> take (1, to - from);
            take.copyFrom (0, 0, data.data() + from, to - from);
            if (normalise)
                take.applyGain (kTargetPeak / peak);
            return take;
        }

    private:
        std::vector<float> data;
        std::atomic<int>   written { 0 };
        std::atomic<float> blockPeak { 0.0f };
        double rate = 44100.0;
    };

    // 'Take 012' -> 12; anything else -> -1.
    inline int takeNumber (const juce::String& name)
    {
        if (! name.startsWithIgnoreCase ("Take ")) return -1;
        const auto digits = name.substring (5).trim();
        return digits.isNotEmpty() && digits.containsOnly ("0123456789") ? digits.getIntValue() : -1;
    }

    // The next take's name: one above the highest number in the whole library (every folder) and
    // among the names the store holds. Gaps are never filled.
    inline juce::String nextTakeName (const juce::File& libraryRoot, const juce::StringArray& storeNames)
    {
        int highest = 0;
        for (const auto& f : libraryRoot.findChildFiles (juce::File::findFiles, true, "Take *"))
            highest = juce::jmax (highest, takeNumber (f.getFileNameWithoutExtension()));
        for (const auto& name : storeNames)
            highest = juce::jmax (highest, takeNumber (name));
        return "Take " + juce::String (highest + 1).paddedLeft ('0', 3);
    }

    // Writes the take as a 24-bit mono WAV into <libraryRoot>/Vocoder. An invalid File on failure.
    inline juce::File writeTake (const juce::AudioBuffer<float>& take, double sampleRate,
                                 const juce::File& libraryRoot, const juce::String& name)
    {
        const auto dir = libraryRoot.getChildFile (kGroupFolder);
        if (take.getNumSamples() <= 0 || ! dir.createDirectory()) return {};
        const auto file = dir.getChildFile (name + ".wav");
        file.deleteFile();
        juce::WavAudioFormat wav;
        if (auto out = std::unique_ptr<juce::FileOutputStream> (file.createOutputStream()))
            if (auto writer = std::unique_ptr<juce::AudioFormatWriter> (wav.createWriterFor (out.get(), sampleRate, 1, 24, {}, 0)))
            {
                out.release();   // the writer owns the stream now
                if (writer->writeFromAudioSampleBuffer (take, 0, take.getNumSamples()))
                    return file;
            }
        return {};
    }

    // Where the samples come from. The microphone is one (MicInput.h); the selftest has its own.
    struct Source
    {
        virtual ~Source() = default;
        // Opens the input. Returns an error text, or empty and the device's sample rate.
        virtual juce::String open (double& sampleRate) = 0;
        // From now on `sink` is called with mono blocks on the source's own thread.
        virtual void start (std::function<void (const float*, int)> sink) = 0;
        virtual void close() = 0;            // no call of the sink after this returns
        virtual bool stopped() const = 0;    // the device went away by itself
    };
}
