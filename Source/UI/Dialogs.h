// Dialogs - the one door for file dialogs and message boxes (Story 9.6, Stage B).
//
// Every file chooser and every message box of the instrument is asked for here, and nowhere else
// (the PR guard greps for juce::FileChooser, NativeMessageBox and AlertWindow outside this file).
// In the app the door opens what it always opened. In JASS_Render --selftest a hook stands in the
// door: it records the request and answers it, so no system window ever opens in a test - a bad
// MIDI file in CI would otherwise stop the run behind a box nobody can click.
//
// A request names itself without words a player reads: titles and texts are bilingual, the key of
// a file request ("stepseqMidi", "preset.load") and the reason of a box ("preset.load.failed")
// are not. Checks compare those, and the start folder.
#pragma once

#include <JuceHeader.h>

namespace Dialogs
{
    struct FileRequest
    {
        juce::String key;        // which dialog: the remember key where there is one, else a name of its own
        juce::String title;
        juce::File   start;      // the folder (or file) the dialog opens on
        juce::String wildcard;
        int          flags = 0;  // juce::FileBrowserComponent flags
    };
    struct BoxRequest
    {
        juce::String reason;     // language-free
        juce::MessageBoxIconType icon = juce::MessageBoxIconType::InfoIcon;
        juce::String title, text;
        bool asksOkCancel = false;
    };
    // JASS_Render --selftest: the answers. `file` returns the picked file (none = cancelled),
    // `box` the answer to an OK / Cancel box (its result is ignored for a plain message). A request
    // without a handler is cancelled.
    struct TestHook
    {
        std::function<juce::File (const FileRequest&)> file;
        std::function<bool (const BoxRequest&)>        box;
    };
    inline TestHook*& hookForTest() noexcept { static TestHook* hook = nullptr; return hook; }

    // One per owner (the editor, a module frame): it keeps the open dialog alive. `done` gets the
    // picked file, or none when the player cancelled - after the dialog closed, never inside ask()
    // in the app; at once under the test hook.
    class FilePicker
    {
    public:
        void ask (FileRequest request, std::function<void (juce::File)> done)
        {
            if (auto* hook = hookForTest())
            {
                const auto picked = hook->file ? hook->file (request) : juce::File();
                if (done) done (picked);
                return;
            }
            chooser = std::make_unique<juce::FileChooser> (request.title, request.start, request.wildcard);
            chooser->launchAsync (request.flags, [done = std::move (done)] (const juce::FileChooser& fc)
            {
                if (done) done (fc.getResult());
            });
        }

    private:
        std::unique_ptr<juce::FileChooser> chooser;
    };

    // A message with one button, the system's box.
    inline void message (const char* reason, juce::MessageBoxIconType icon, const juce::String& title, const juce::String& text)
    {
        if (auto* hook = hookForTest())
        {
            if (hook->box) hook->box ({ reason, icon, title, text, false });
            return;
        }
        juce::NativeMessageBox::showMessageBoxAsync (icon, title, text);
    }
    // The same, drawn by JASS itself (SAMPLER's import error has always been one of these).
    inline void messageInApp (const char* reason, juce::MessageBoxIconType icon, const juce::String& title, const juce::String& text)
    {
        if (auto* hook = hookForTest())
        {
            if (hook->box) hook->box ({ reason, icon, title, text, false });
            return;
        }
        juce::AlertWindow::showMessageBoxAsync (icon, title, text);
    }
    // OK / Cancel. `done (true)` = OK.
    inline void confirm (const char* reason, juce::MessageBoxIconType icon, const juce::String& title, const juce::String& text,
                         std::function<void (bool ok)> done)
    {
        if (auto* hook = hookForTest())
        {
            const bool ok = hook->box && hook->box ({ reason, icon, title, text, true });
            if (done) done (ok);
            return;
        }
        juce::NativeMessageBox::showOkCancelBox (icon, title, text, nullptr,
            juce::ModalCallbackFunction::create ([done = std::move (done)] (int result) { if (done) done (result != 0); }));
    }
}
