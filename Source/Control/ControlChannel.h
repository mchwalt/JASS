#pragma once
#include <JuceHeader.h>
#include <atomic>
#include <functional>
#include <map>
#include <memory>

// Story 19.1 stage 1 - the control channel: drive the standalone from outside.
//
// A local TCP socket that takes one JSON object per line and answers with one per line:
//   {"id":1,"cmd":"param.set","args":{"id":"filterCutoff","value":800}}
//   {"id":1,"ok":true,"result":{...}}   or   {"id":1,"ok":false,"error":"..."}
//
// OFF unless %AppData%\JASS\control.json names a port ({"port": 7788}); binds 127.0.0.1 only, one
// client at a time, no authentication - it never leaves the machine (docs/DEVELOPER_GUIDE.md).
//
// Threading: the channel's own thread accepts, reads, frames and parses lines, and WAITS. Every
// command runs on the message thread (callAsync + a shared request + WaitableEvent, 10 s limit),
// the same thread a knob or a menu acts on - the channel is one more editor, not a second engine.
// Nothing here touches the audio thread. stop() (message thread) flips a shared "alive" flag
// first, so a command already posted but not yet run never reaches a dying owner.
//
// The channel knows no command itself: the owner registers them (ControlCommands.cpp). This class
// is the transport and the dispatch table only, so it can be driven without any UI.
class ControlChannel : private juce::Thread
{
public:
    struct Reply
    {
        bool ok = true;
        juce::var result;
        juce::String error;
    };
    static Reply ok (juce::var result = {})          { return { true, std::move (result), {} }; }
    static Reply fail (const juce::String& error)    { return { false, {}, error }; }

    // A command run on the message thread.
    using Handler = std::function<Reply (const juce::var& args)>;

    // A command that has to wait for something (sampler.wait) or takes long (render): it runs on
    // the channel's thread and reaches the app through `onMessageThread`. The one exception is
    // render, which drives processBlock itself under the processor's own exclusion (suspended +
    // callback lock); it must poll `shouldExit` so stop() can join it.
    struct ThreadContext
    {
        std::function<Reply (std::function<Reply()>)> onMessageThread;
        std::function<bool()> shouldExit;
    };
    using ThreadHandler = std::function<Reply (const juce::var& args, ThreadContext&)>;

    ControlChannel();
    ~ControlChannel() override;

    // Register before start(); the table is read-only once the thread runs.
    void addCommand (const juce::String& name, Handler h);
    void addThreadCommand (const juce::String& name, ThreadHandler h);
    juce::StringArray commandNames() const;

    // The port named by control.json: > 0 = that port, 0 = no file (channel off), -1 = the file
    // exists but is rejected (not JSON, no "port", not a whole number in 1..65535) - also off.
    static int portFromConfig (const juce::File& configFile);

    // An HTTP request line ("POST / HTTP/1.1") - a browser's first line. The channel closes the
    // connection on it without an answer, so a web page cannot drive JASS (a POST body never runs).
    static bool looksLikeHttp (const juce::String& line);

    // Message thread: called when a client goes away (posted, only while the channel is alive) and
    // once from stop(). The commands release the notes the client left down. Set before start().
    std::function<void()> onClientGone;

    // Bind 127.0.0.1:port and start the thread. False when the port cannot be bound.
    bool start (int port);
    // Message thread. Joins the thread; commands still queued are dropped unrun.
    void stop();

    int  getPort() const noexcept     { return port; }
    bool isRunning() const noexcept   { return running; }
    bool hasClient() const noexcept   { return clientConnected.load(); }

    // One request line in, one reply line out (without the newline). The transport calls it on the
    // channel's thread; public so the framing and dispatch can be exercised without a socket.
    // An EMPTY reply means "close the connection unanswered" (looksLikeHttp).
    juce::String handleLine (const juce::String& line);

    static constexpr size_t kMaxLineBytes = 4u * 1024u * 1024u;   // a longer line is refused
    static constexpr int    kCommandTimeoutMs = 10000;            // message-thread wait per command

private:
    void run() override;
    void serveClient (juce::StreamingSocket& client);
    void refuseWaitingClients();
    void postClientGone();
    bool sendLine (juce::StreamingSocket& client, const juce::String& line);
    Reply runOnMessageThread (std::function<Reply()> fn);
    static juce::String replyLine (const juce::var& id, const Reply& r);

    std::map<juce::String, Handler> commands;
    std::map<juce::String, ThreadHandler> threadCommands;
    std::unique_ptr<juce::StreamingSocket> listener;
    std::shared_ptr<std::atomic<bool>> alive;
    std::atomic<bool> clientConnected { false };
    int  port = 0;
    bool running = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ControlChannel)
};
