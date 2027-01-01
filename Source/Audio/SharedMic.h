#pragma once
#include <JuceHeader.h>
#include "MicInput.h"

// Story 21.20: ONE microphone for REC and LIVE.
//
// Both used to open a device manager of their own on the same recording device; REC while LIVE
// runs opened it a second time. Now the app has one `SharedMic` (the processor owns it,
// standalone only) and each consumer takes a `tap()` - a `Takes::Source` like the device itself,
// so REC's service (TakeService.h) and LIVE's (LiveMic.h) keep their code. The device opens with
// the first tap that opens and closes with the last that closes: the microphone is open exactly
// while LIVE is lit on a layer whose VOCODER is on, or a take runs (the rule of 2026-12-29).
//
// Threads. Taps are made, opened, started and closed on the message thread. The device's
// callback thread hands each block to every started tap's sink under `lock`; the message thread
// takes that lock only to put a sink in or take it out. So a tap's `close` returns only when no
// callback runs its sink any more.
//
// THE RULE: never open or close the device while holding `lock`. `MicInput::close` waits for the
// running callback, and the callback waits for `lock` - holding it there hangs both. A last
// close is: sink out under the lock, lock released, then the device closed.
namespace Takes
{
    // JASS_Render sets this: a selftest never opens a real recording device.
    inline std::atomic<bool> realMicrophoneForbidden { false };

    class SharedMic
    {
    public:
        SharedMic() = default;
        ~SharedMic() { jassert (holders == 0); closeDevice(); }

        // What may be replaced (the selftest does): the device itself.
        std::function<std::unique_ptr<Source>()> makeDevice = []
        {
            return realMicrophoneForbidden.load() ? std::unique_ptr<Source>() : std::unique_ptr<Source> (new MicInput());
        };

        // A consumer's view of the microphone. It must not outlive this object.
        std::unique_ptr<Source> tap() { return std::unique_ptr<Source> (new Tap (*this)); }

        bool isOpen() const noexcept    { return device != nullptr; }
        int holdersForTest() const noexcept { return holders; }

    private:
        static constexpr int kSlots = 2;   // REC and LIVE
        using Sink = std::function<void (const float*, int)>;

        class Tap : public Source
        {
        public:
            explicit Tap (SharedMic& m) : mic (m) {}
            ~Tap() override { close(); }

            juce::String open (double& sampleRate) override
            {
                close();
                const auto error = mic.acquire (sampleRate);
                held = error.isEmpty();
                return error;
            }
            void start (Sink sink) override
            {
                if (held && slot < 0) slot = mic.putSink (std::move (sink));
            }
            void close() override   // idempotent; a tap that never opened changes nothing
            {
                if (! held) return;
                if (slot >= 0) { mic.takeSink (slot); slot = -1; }
                held = false;
                mic.release();
            }
            bool stopped() const override { return mic.device == nullptr || mic.device->stopped(); }

        private:
            SharedMic& mic;
            bool held = false;
            int slot = -1;
        };

        // The first holder opens the device, the others get its rate. A device that has gone
        // away is not 'held': while another tap still has it the answer is an error (never the
        // dead device's rate - a take on it would record nothing).
        juce::String acquire (double& sampleRate)
        {
            if (device != nullptr && device->stopped())
            {
                if (holders > 0) return "the recording device went away";
                closeDevice();
            }
            if (device == nullptr)
            {
                auto next = makeDevice ? makeDevice() : nullptr;
                double r = 0.0;
                const auto error = next != nullptr ? next->open (r) : juce::String ("no recording device");
                if (error.isNotEmpty()) return error;
                device = std::move (next);
                rate = r;
                device->start ([this] (const float* in, int n)
                {
                    const juce::ScopedLock sl (lock);
                    for (auto& s : sinks)
                        if (s) s (in, n);
                });
            }
            ++holders;
            sampleRate = rate;
            return {};
        }
        void release()
        {
            if (--holders <= 0) { holders = 0; closeDevice(); }
        }
        void closeDevice()
        {   // NOT under `lock` (see THE RULE)
            if (device != nullptr) { device->close(); device.reset(); }
        }
        int putSink (Sink sink)
        {
            const juce::ScopedLock sl (lock);
            for (int i = 0; i < kSlots; ++i)
                if (! sinks[i]) { sinks[i] = std::move (sink); return i; }
            return -1;
        }
        void takeSink (int i)
        {
            Sink old;   // destroyed after the lock is released
            {
                const juce::ScopedLock sl (lock);
                std::swap (old, sinks[i]);
            }
        }

        std::unique_ptr<Source> device;
        double rate = 0.0;
        int holders = 0;                 // taps that are open (message thread)
        juce::CriticalSection lock;      // the sinks
        Sink sinks[kSlots];
    };
}
