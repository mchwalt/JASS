#include "ControlChannel.h"
#include <cmath>
#include <string>

ControlChannel::ControlChannel()
    : juce::Thread ("JASS control channel"),
      alive (std::make_shared<std::atomic<bool>> (false))
{
}

ControlChannel::~ControlChannel()
{
    stop();
}

void ControlChannel::addCommand (const juce::String& name, Handler h)
{
    jassert (! running);   // the table is read by the channel's thread without a lock
    commands[name] = std::move (h);
}

void ControlChannel::addThreadCommand (const juce::String& name, ThreadHandler h)
{
    jassert (! running);
    threadCommands[name] = std::move (h);
}

juce::StringArray ControlChannel::commandNames() const
{
    juce::StringArray names;
    for (const auto& [n, h] : commands)       names.add (n);
    for (const auto& [n, h] : threadCommands) names.add (n);
    names.sort (true);
    return names;
}

int ControlChannel::portFromConfig (const juce::File& configFile)
{
    if (! configFile.existsAsFile())
        return 0;
    auto text = configFile.loadFileAsString();
    if (text.startsWithChar ((juce::juce_wchar) 0xFEFF))   // a UTF-8 BOM (PowerShell 5.1 writes one)
        text = text.substring (1);
    juce::var v;
    if (juce::JSON::parse (text, v).failed() || v.getDynamicObject() == nullptr)
        return -1;
    const juce::var p = v["port"];
    if (! (p.isInt() || p.isInt64() || p.isDouble()))
        return -1;   // a string "7788" or true is no port
    const double d = (double) p;
    if (! std::isfinite (d) || d < 1.0 || d > 65535.0 || d != std::floor (d))
        return -1;
    return (int) d;
}

bool ControlChannel::looksLikeHttp (const juce::String& line)
{
    const auto t = line.trimStart();
    if (t.isEmpty() || t[0] == '{')
        return false;   // a request is a JSON object
    static const char* methods[] = { "GET ", "POST ", "PUT ", "DELETE ", "HEAD ", "OPTIONS ", "PATCH ", "CONNECT ", "TRACE " };
    for (const char* m : methods)
        if (t.startsWith (m))
            return true;
    // A browser always sends its request line first, so the connection closes before any header
    // or body arrives; header-like lines on their own are only malformed JSON.
    return t.contains (" HTTP/");
}

bool ControlChannel::start (int portNumber)
{
    stop();
    auto sock = std::make_unique<juce::StreamingSocket>();
    if (! sock->createListener (portNumber, "127.0.0.1"))   // loopback only: never reachable from outside
        return false;
    listener = std::move (sock);
    port = portNumber;
    alive->store (true);
    running = true;
    startThread (juce::Thread::Priority::low);
    return true;
}

void ControlChannel::stop()
{
    alive->store (false);   // FIRST: a command posted but not yet run must find its owner gone
    if (isThreadRunning())
    {
        signalThreadShouldExit();
        stopThread (4000);   // every wait in the thread polls at <= 100 ms
    }
    if (listener != nullptr)
        listener->close();
    listener.reset();
    clientConnected.store (false);
    if (running && onClientGone)
        onClientGone();   // message thread: notes a client left down are released now
    running = false;
}

//==============================================================================
// Transport (channel thread)

void ControlChannel::run()
{
    while (! threadShouldExit())
    {
        const int ready = listener->waitUntilReady (true, 100);
        if (ready < 0) { wait (100); continue; }
        if (ready == 0) continue;
        std::unique_ptr<juce::StreamingSocket> client (listener->waitForNextConnection());
        if (client == nullptr)
            continue;
        clientConnected.store (true);
        serveClient (*client);
        client->close();
        clientConnected.store (false);
        postClientGone();
    }
}

void ControlChannel::postClientGone()
{
    if (! onClientGone)
        return;
    auto flag = alive;
    auto fn = onClientGone;   // a copy: the posted call holds the flag, never `this`
    juce::MessageManager::callAsync ([flag, fn] { if (flag->load()) fn(); });
}

// One client at a time: anyone else who connects meanwhile gets one error line and is closed.
void ControlChannel::refuseWaitingClients()
{
    while (listener->waitUntilReady (true, 0) == 1)
    {
        std::unique_ptr<juce::StreamingSocket> extra (listener->waitForNextConnection());
        if (extra == nullptr)
            return;
        sendLine (*extra, replyLine ({}, fail ("busy: another client is connected")));
        extra->close();
    }
}

void ControlChannel::serveClient (juce::StreamingSocket& client)
{
    std::string pending;
    bool discarding = false;   // inside an over-long line: drop bytes up to its newline
    juce::HeapBlock<char> chunk (65536);

    while (! threadShouldExit())
    {
        refuseWaitingClients();
        const int ready = client.waitUntilReady (true, 100);
        if (ready < 0) return;
        if (ready == 0) continue;
        const int n = client.read (chunk.get(), 65536, false);
        if (n <= 0) return;   // the peer closed the connection
        pending.append (chunk.get(), (size_t) n);

        size_t from = 0;
        for (;;)
        {
            const auto nl = pending.find ('\n', from);
            if (nl == std::string::npos)
                break;
            std::string raw = pending.substr (from, nl - from);
            from = nl + 1;
            if (discarding) { discarding = false; continue; }   // the tail of a refused line
            if (! raw.empty() && raw.back() == '\r')
                raw.pop_back();
            if (raw.find_first_not_of (" \t") == std::string::npos)
                continue;   // blank line: nothing asked, nothing answered
            const auto reply = raw.size() > kMaxLineBytes
                                 ? replyLine ({}, fail ("line longer than 4 MB"))
                                 : handleLine (juce::String::fromUTF8 (raw.data(), (int) raw.size()));
            if (reply.isEmpty())
                return;   // an HTTP request (a browser): closed unanswered, nothing after it runs
            if (! sendLine (client, reply))
                return;
        }
        pending.erase (0, from);

        if (pending.size() > kMaxLineBytes)
        {
            if (! discarding && ! sendLine (client, replyLine ({}, fail ("line longer than 4 MB"))))
                return;
            discarding = true;
            pending.clear();
        }
    }
}

bool ControlChannel::sendLine (juce::StreamingSocket& client, const juce::String& line)
{
    const std::string bytes = (line + "\n").toStdString();
    const char* p = bytes.data();
    int left = (int) bytes.size();
    int stalledMs = 0;
    while (left > 0)
    {
        if (threadShouldExit())
            return false;
        const int written = client.write (p, left);
        if (written > 0)
        {
            p += written;
            left -= written;
            stalledMs = 0;
            continue;
        }
        // The socket is non-blocking after a read: a full send buffer is not an error yet.
        if (client.waitUntilReady (false, 100) < 0)
            return false;
        stalledMs += 100;
        if (stalledMs > kCommandTimeoutMs)
            return false;   // the client stopped reading
    }
    return true;
}

//==============================================================================
// Dispatch

namespace
{
    ControlChannel::Reply guarded (const std::function<ControlChannel::Reply()>& fn)
    {
        try
        {
            return fn();
        }
        catch (const std::exception& e)
        {
            return ControlChannel::fail (juce::String ("internal error: ") + e.what());
        }
        catch (...)
        {
            return ControlChannel::fail ("internal error");
        }
    }

    struct Request
    {
        std::function<ControlChannel::Reply()> fn;
        ControlChannel::Reply reply;
        juce::WaitableEvent done;
        // 0 queued, 1 running (the message thread took it), 2 abandoned (the caller gave up: it
        // never runs late, so an error reply is never followed by the act).
        std::atomic<int> state { 0 };
        bool claim (int to) { int expected = 0; return state.compare_exchange_strong (expected, to); }
    };
}

ControlChannel::Reply ControlChannel::runOnMessageThread (std::function<Reply()> fn)
{
    auto* mm = juce::MessageManager::getInstanceWithoutCreating();
    if (mm == nullptr)
        return fail ("no message thread");
    if (mm->isThisTheMessageThread())
        return guarded (fn);   // handleLine driven directly (no socket)

    auto req = std::make_shared<Request>();
    req->fn = std::move (fn);
    auto flag = alive;   // the request may outlive this channel: it holds the flag, never `this`
    if (! juce::MessageManager::callAsync ([req, flag]
          {
              if (! req->claim (1))
                  return;   // abandoned: the caller has answered already
              req->reply = flag->load() ? guarded (req->fn) : fail ("JASS is shutting down");
              req->done.signal();
          }))
        return fail ("no message thread");

    for (int waited = 0;; waited += 50)
    {
        if (req->done.wait (50))
            return req->reply;
        if (threadShouldExit())
        {
            if (req->claim (2))
                return fail ("JASS is shutting down");
            req->done.wait (-1);   // it is running right now: it finishes on the message thread
            return req->reply;
        }
        if (waited >= kCommandTimeoutMs)
        {
            if (! req->claim (2))
            {
                req->done.wait (-1);   // it is running right now: take its reply
                return req->reply;
            }
            return fail ("timed out after 10 s waiting for the message thread (a modal dialog open?) - the command was NOT run");
        }
    }
}

juce::String ControlChannel::replyLine (const juce::var& id, const Reply& r)
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("id", id);
    o->setProperty ("ok", r.ok);
    if (r.ok)
        o->setProperty ("result", r.result);
    else
        o->setProperty ("error", r.error);
    return juce::JSON::toString (juce::var (o), true);
}

juce::String ControlChannel::handleLine (const juce::String& line)
{
    if (looksLikeHttp (line))
        return {};
    juce::var request;
    if (const auto parsed = juce::JSON::parse (line, request); parsed.failed())
        return replyLine ({}, fail ("malformed JSON: " + parsed.getErrorMessage()));
    if (request.getDynamicObject() == nullptr)   // not isObject(): a JSON array counts as one there
        return replyLine ({}, fail ("a request is one JSON object: {\"id\":..,\"cmd\":\"..\",\"args\":{..}}"));

    const juce::var id = request["id"];
    const juce::var cmd = request["cmd"];
    if (! cmd.isString() || cmd.toString().isEmpty())
        return replyLine (id, fail ("missing \"cmd\""));
    juce::var args = request["args"];
    if (args.isVoid() || args.isUndefined())
        args = juce::var (new juce::DynamicObject());
    else if (args.getDynamicObject() == nullptr)
        return replyLine (id, fail ("\"args\" must be an object"));

    const juce::String name = cmd.toString();
    if (const auto it = commands.find (name); it != commands.end())
    {
        const Handler h = it->second;   // a copy: the posted call must not point into the table
        return replyLine (id, runOnMessageThread ([h, args] { return h (args); }));
    }
    if (const auto it = threadCommands.find (name); it != threadCommands.end())
    {
        ThreadContext ctx;
        ctx.onMessageThread = [this] (std::function<Reply()> fn) { return runOnMessageThread (std::move (fn)); };
        ctx.shouldExit = [this] { return threadShouldExit(); };
        const ThreadHandler& h = it->second;
        return replyLine (id, guarded ([&] { return h (args, ctx); }));
    }
    return replyLine (id, fail ("unknown command '" + name + "' - known: " + commandNames().joinIntoString (", ")));
}
