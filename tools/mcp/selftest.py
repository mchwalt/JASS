r"""Selftest for the MCP bridge (Story 19.1 stage 3). Standard library only:

    python -I tools/mcp/selftest.py

Starts jass_mcp.py as a child over stdio, puts a fake control channel in front of it (a local
socket server with canned replies) and checks: initialize, tools/list (every channel command +
measure), a call, a channel error, one connection over several calls, reconnect after a drop,
JASS down, a JSON-RPC parse error; then `measure` on synthesised WAVs (clicks on a 1/16 grid at
120 BPM as 32-bit float stereo, one of them 2 ms late; a 220 Hz sine as 16- and 24-bit PCM) and
its timbre numbers (Story 19.2: sine / saw / 55 Hz, mono and decorrelated noise, a decaying tone,
silence); and the `help` tool (EN / DE list and every file, the osc2 / osc3 alias, refusals).
Exit code 0 when every check passes.
"""
import array
import json
import math
import os
import queue
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)
import jass_measure   # noqa: E402


def read_channel_commands(path=os.path.join(HERE, "channel_commands.txt")):
    """tools/mcp/channel_commands.txt: every command Source/Control/ControlCommands.cpp registers
    (DEVELOPER_GUIDE §7.4; JASS_Render --selftest checks app.info against the same file).
    Returns (all commands, the ones the bridge deliberately does not expose: "!name  reason")."""
    every, hidden = [], []
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            name = line.lstrip("!").split()[0]
            every.append(name)
            if line.startswith("!"):
                hidden.append(name)
    return every, hidden


CHANNEL_COMMANDS, HIDDEN_COMMANDS = read_channel_commands()
EXPOSED_COMMANDS = [c for c in CHANNEL_COMMANDS if c not in HIDDEN_COMMANDS]
SESSION_ERROR = "param.set changes the sound: send session.begin first (session.end brings the player's sound back)"

failures = []
passed = 0


def check(cond, what):
    global passed
    if cond:
        passed += 1
    else:
        failures.append(what)
        print(f"FAIL: {what}", file=sys.stderr)


class FakeJass:
    """Answers one client at a time like the channel: app.info ok, param.set the session error,
    note.on ok, `rack.reset` ok and then drops the connection (a restart seen from outside)."""

    def __init__(self, busy=False):
        self.busy = busy   # answer every connection with the channel's busy refusal and close it
        self.srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.srv.bind(("127.0.0.1", 0))
        self.srv.listen(4)
        self.port = self.srv.getsockname()[1]
        self.accepts = 0
        self.requests = []
        self.stopping = False
        self.conn = None
        self.thread = threading.Thread(target=self.run, daemon=True)
        self.thread.start()

    def run(self):
        while not self.stopping:
            try:
                conn, _ = self.srv.accept()
            except OSError:
                return
            self.accepts += 1
            self.conn = conn
            self.serve(conn)

    def serve(self, conn):
        buf = b""
        with conn:
            if self.busy:
                try:
                    conn.sendall(b'{"id":null,"ok":false,"error":"busy: another client is connected"}\n')
                except OSError:
                    pass
                return
            while True:
                try:
                    chunk = conn.recv(65536)
                except OSError:
                    return
                if not chunk:
                    return
                buf += chunk
                while b"\n" in buf:
                    line, _, buf = buf.partition(b"\n")
                    req = json.loads(line)
                    self.requests.append(req)
                    cmd = req.get("cmd")
                    if cmd == "state.get":
                        continue   # stalls: never answered
                    if cmd == "param.set":
                        reply = {"id": req["id"], "ok": False, "error": SESSION_ERROR}
                    elif cmd == "app.info":
                        reply = {"id": req["id"], "ok": True, "result": {"cmd": cmd, "name": "JASS", "commands": CHANNEL_COMMANDS}}
                    else:
                        reply = {"id": req["id"], "ok": True, "result": {"cmd": cmd, "args": req.get("args"), "name": "JASS"}}
                    try:
                        conn.sendall(json.dumps(reply).encode() + b"\n")
                    except OSError:
                        return
                    if cmd == "rack.reset":
                        return

    def stop(self):
        """JASS quits: the listener and the open connection go away."""
        self.stopping = True
        self.srv.close()
        if self.conn is not None:
            try:
                self.conn.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
        self.thread.join(5)


class Client:
    READ_TIMEOUT_S = 30.0

    def __init__(self, port):
        env = dict(os.environ, JASS_MCP_BASE_TIMEOUT_S="1")   # short socket timeout for the stall check
        self.p = subprocess.Popen([sys.executable, "-I", os.path.join(HERE, "jass_mcp.py"), "--port", str(port)],
                                  stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env)
        self.next_id = 1
        self.stderr = []
        self.lines = queue.Queue()
        threading.Thread(target=lambda: self.stderr.extend(self.p.stderr), daemon=True).start()
        threading.Thread(target=self._pump, daemon=True).start()

    def _pump(self):
        for line in self.p.stdout:
            self.lines.put(line)
        self.lines.put(b"")

    def raw(self, line):
        self.p.stdin.write(line + b"\n")
        self.p.stdin.flush()

    def read(self):
        try:
            line = self.lines.get(timeout=self.READ_TIMEOUT_S)
        except queue.Empty:
            raise RuntimeError(f"bridge gave no reply within {self.READ_TIMEOUT_S:.0f} s") from None
        if not line:
            raise RuntimeError("bridge closed stdout; stderr: " + b"".join(self.stderr).decode(errors="replace"))
        return json.loads(line)

    def request(self, method, params=None):
        mid = self.next_id
        self.next_id += 1
        msg = {"jsonrpc": "2.0", "id": mid, "method": method}
        if params is not None:
            msg["params"] = params
        self.raw(json.dumps(msg).encode())
        reply = self.read()
        check(reply.get("id") == mid, f"{method}: reply id {reply.get('id')} != {mid}")
        return reply

    def tool(self, name, args=None):
        reply = self.request("tools/call", {"name": name, "arguments": args or {}})
        return reply.get("result") or {}

    def close(self):
        try:
            self.p.stdin.close()
            self.p.wait(10)
        except (OSError, subprocess.TimeoutExpired):
            self.p.kill()
            self.p.wait(10)


def text(result, i=0):
    content = result.get("content") or []
    return content[i]["text"] if len(content) > i else ""


def bridge_checks():
    fake = FakeJass()
    c = Client(fake.port)
    try:
        r = c.request("initialize", {"protocolVersion": "2025-06-18", "capabilities": {},
                                     "clientInfo": {"name": "selftest", "version": "1"}})
        res = r.get("result", {})
        check(res.get("protocolVersion") == "2025-06-18", "initialize: protocol version echoed")
        check("tools" in res.get("capabilities", {}), "initialize: tools capability")
        check(res.get("serverInfo", {}).get("name") == "jass", "initialize: server name")
        c.raw(b'{"jsonrpc":"2.0","method":"notifications/initialized"}')   # no reply expected

        tools = c.request("tools/list").get("result", {}).get("tools", [])
        names = {t["name"] for t in tools}
        for cmd in EXPOSED_COMMANDS:
            check(cmd.replace(".", "_") in names, f"tools/list: {cmd} present")
        for cmd in HIDDEN_COMMANDS:
            check(cmd.replace(".", "_") not in names, f"tools/list: {cmd} deliberately absent")
        check("measure" in names, "tools/list: measure present")
        check("help" in names, "tools/list: help present")
        check(len(names) == len(EXPOSED_COMMANDS) + 2, f"tools/list: {len(names)} tools, expected {len(EXPOSED_COMMANDS) + 2}")
        mdesc = next((t.get("description", "") for t in tools if t["name"] == "measure"), "")
        for field in ("centroidHz", "hfRatioDb", "lowRatioDb", "widthCorr", "decayS"):
            check(field in mdesc, f"tools/list: measure description names {field}")
        check(all(t.get("inputSchema", {}).get("type") == "object" for t in tools), "tools/list: every schema an object")
        check(fake.accepts == 0, "no connection before the first tool call")
        help_checks(c)
        check(fake.accepts == 0, "help needs no connection to JASS")

        res = c.tool("app_info")
        check(res.get("isError") is False, "app_info: no error")
        body = json.loads(text(res) or "null") or {}
        check(body.get("cmd") == "app.info" and body.get("name") == "JASS", "app_info: channel result as text")
        check(len(res.get("content", [])) == 1, "app_info: no reconnect note on the first call")

        res = c.tool("param_set", {"id": "filterCutoff", "value": 800})
        check(res.get("isError") is True, "param_set outside a session: isError")
        check(text(res) == SESSION_ERROR, "param_set: the channel's message unchanged")
        check(fake.requests[-1].get("args") == {"id": "filterCutoff", "value": 800}, "param_set: args passed 1:1")

        c.tool("note_on", {"note": 60})
        res = c.tool("note_off", {"note": 60})
        check(res.get("isError") is False, "note_off: ok")
        check(fake.accepts == 1, f"one connection over four calls (accepts {fake.accepts})")
        check([q["cmd"] for q in fake.requests] == ["app.info", "app.info", "param.set", "note.on", "note.off"],
              "commands spelled with dots (first connect checks app.info's command list)")
        check("warning" not in b"".join(c.stderr).decode(errors="replace"), "tool table matches the command list")
        # Live session 2026-12-09: a client passed 1.0 / 4.0 as text; decimal text becomes a number,
        # bare integers and choice texts stay strings (a choice's text may be "8").
        for sent, want in (("1.0", 1.0), (" 4.0 ", 4.0), ("2e3", 2000.0), ("8", "8"), ("-1 Oct", "-1 Oct"), (True, True)):
            c.tool("param_set", {"id": "filterReso", "value": sent})
            got = fake.requests[-1].get("args", {}).get("value")
            check(got == want and type(got) is type(want), f"param_set: value {sent!r} reaches JASS as {want!r} (got {got!r})")

        c.tool("rack_reset")   # the fake drops the connection after this reply
        time.sleep(0.3)        # let the close arrive: the probe before the next call must see it
        res = c.tool("session_status")
        check(res.get("isError") is False, "after a drop: the next call succeeds")
        check("reopened" in text(res, 1), "after a drop: the result notes the reconnect")
        check(fake.accepts == 2, f"after a drop: exactly one reconnect (accepts {fake.accepts})")
        res = c.tool("session_status")
        check(len(res.get("content", [])) == 1, "the call after that carries no note")

        res = c.tool("state_get")   # the fake never answers it; base timeout 1 s
        check(res.get("isError") is True and "no reply within" in text(res), f"stall: tool error ({text(res)[:120]!r})")
        check("may or may not" in text(res), "stall: says the outcome is unknown")
        check(sum(1 for q in fake.requests if q["cmd"] == "state.get") == 1, "stall: the command was sent exactly once")
        res = c.tool("session_status")
        check(res.get("isError") is False and "reopened" in text(res, 1), "after a stall: the next call reconnects")
        check(fake.accepts == 3, f"after a stall: one new connection (accepts {fake.accepts})")

        c.raw(b'{"jsonrpc":"2.0","id":99}')
        r = c.read()
        check(r.get("id") == 99 and r.get("error", {}).get("code") == -32600, "request without method: -32600")

        c.raw(b"this is not json")
        r = c.read()
        check(r.get("error", {}).get("code") == -32700 and r.get("id") is None, "malformed line: -32700, id null")
        r = c.request("no/such/method")
        check(r.get("error", {}).get("code") == -32601, "unknown method: -32601")
        r = c.request("tools/call", {"name": "nope", "arguments": {}})
        check(r.get("error", {}).get("code") == -32602, "unknown tool: -32602")
        check(c.request("ping").get("result") == {}, "ping after errors: server alive")

        fake.stop()
        res = c.tool("app_info")   # the old connection is dead and nobody listens any more
        check(res.get("isError") is True, "JASS down: tool error")
        check(f"JASS not reachable on 127.0.0.1:{fake.port}" in text(res) and "control.json" in text(res),
              f"JASS down: message names the port and control.json ({text(res)!r})")
        res = c.tool("app_info")
        check(res.get("isError") is True and "not reachable" in text(res), "JASS still down: still a tool error")
        check(c.request("ping").get("result") == {}, "JASS down: server keeps running")
        return c
    except Exception:
        c.close()
        raise


def help_checks(c):
    """Story 19.2: the in-app help, read from the repo's Resources folder."""
    root = os.path.dirname(os.path.dirname(HERE))
    for lang in ("EN", "DE"):
        res = c.tool("help", {"lang": lang} if lang == "DE" else {})
        body = json.loads(text(res)) if res.get("isError") is False else {}
        want = sorted(n[:-3] for n in os.listdir(os.path.join(root, "Resources", lang)) if n.endswith(".md"))
        check(body.get("modules") == want and body.get("lang") == lang, f"help list {lang}: every help file as an id")
        check("filter" in want and "osc1" in want, f"help list {lang}: filter and osc1 present")
        for module in want:
            res = c.tool("help", {"module": module, "lang": lang})
            with open(os.path.join(root, "Resources", lang, module + ".md"), encoding="utf-8-sig") as f:
                check(res.get("isError") is False and text(res) == f.read(), f"help {lang} {module}: the file as is")
    with open(os.path.join(root, "Resources", "EN", "osc1.md"), encoding="utf-8-sig") as f:
        osc1 = f.read()
    for alias in ("osc2", "osc3", "OSC3"):
        res = c.tool("help", {"module": alias})
        check(res.get("isError") is False and text(res) == osc1, f"help {alias}: reads osc1.md")
    with open(os.path.join(root, "Resources", "EN", "filter.md"), encoding="utf-8-sig") as f:
        filt = f.read()
    res = c.tool("help", {"module": "bfilter"})
    check(res.get("isError") is False and text(res) == filt, "help bfilter: layer B reads filter.md")
    res = c.tool("help", {"module": "bosc3"})
    check(res.get("isError") is False and text(res) == osc1, "help bosc3: layer B alias reads osc1.md")
    res = c.tool("help", {"module": "filter", "lang": None})
    check(res.get("isError") is False and text(res) == filt, "help lang null: EN")
    res = c.tool("help", {"module": "nosuchmodule"})
    check(res.get("isError") is True and "unknown module" in text(res) and "filter" in text(res),
          f"help unknown module: tool error naming the list ({text(res)[:120]!r})")
    res = c.tool("help", {"module": "../../CLAUDE"})
    check(res.get("isError") is True and "unknown module" in text(res), "help: a path is refused")
    res = c.tool("help", {"module": "filter", "lang": "FR"})
    check(res.get("isError") is True and "lang" in text(res), "help: unknown language refused")


def busy_checks():
    fake = FakeJass(busy=True)
    c = Client(fake.port)
    try:
        c.request("initialize", {"protocolVersion": "2025-06-18", "capabilities": {}, "clientInfo": {"name": "t", "version": "1"}})
        for i in range(2):
            res = c.tool("app_info")
            check(res.get("isError") is True and "held by another client" in text(res) and "jass_ctl.py" in text(res),
                  f"busy {i}: tool error naming the cause ({text(res)[:120]!r})")
            check(len(res.get("content", [])) == 1, f"busy {i}: no reconnect note")
    finally:
        c.close()
        fake.stop()


def write_wav(path, sr, channels, samples, kind, junk=False, extensible=False):
    """kind: 'f32', 'i16' or 'i24'; samples interleaved floats. junk: a leading JUNK chunk (JUCE's
    layout); extensible: WAVE_FORMAT_EXTENSIBLE with the sub-format GUID."""
    if kind == "f32":
        a = array.array("f", samples)
        if sys.byteorder == "big":
            a.byteswap()
        data, tag, bits = a.tobytes(), 3, 32
    elif kind == "i16":
        a = array.array("h", [max(-32768, min(32767, int(round(v * 32767)))) for v in samples])
        if sys.byteorder == "big":
            a.byteswap()
        data, tag, bits = a.tobytes(), 1, 16
    else:
        out = bytearray()
        for v in samples:
            out += max(-(1 << 23), min((1 << 23) - 1, int(round(v * ((1 << 23) - 1))))).to_bytes(3, "little", signed=True)
        data, tag, bits = bytes(out), 1, 24
    block = channels * bits // 8
    if extensible:
        guid_tail = b"\x00\x00\x00\x00\x10\x00\x80\x00\x00\xaa\x00\x38\x9b\x71"
        fmt = struct.pack("<HHIIHHHHI", 0xFFFE, channels, sr, sr * block, block, bits, 22, bits, 3) \
            + struct.pack("<H", tag) + guid_tail
    else:
        fmt = struct.pack("<HHIIHH", tag, channels, sr, sr * block, block, bits)
    chunks = (b"JUNK" + struct.pack("<I", 28) + bytes(28)) if junk else b""
    chunks += b"fmt " + struct.pack("<I", len(fmt)) + fmt + b"data" + struct.pack("<I", len(data)) + data
    with open(path, "wb") as f:
        f.write(b"RIFF" + struct.pack("<I", 4 + len(chunks)) + b"WAVE" + chunks)


def measure_checks(c, tmp):
    sr, bpm = 48000, 120.0
    step = int(sr * 60 / bpm / 4)   # 6000 samples per 1/16
    late = int(sr * 0.002)          # click 5 comes 2 ms late
    n = sr * 2
    mono = [0.0] * n
    for k in range(16):
        start = k * step + (late if k == 5 else 0)
        for i in range(int(sr * 0.003)):   # 3 ms decaying 2 kHz burst
            mono[start + i] = 0.5 * math.exp(-i / (sr * 0.0008)) * math.sin(2 * math.pi * 2000 * i / sr + 0.3)
    clicks = os.path.join(tmp, "clicks.wav")
    write_wav(clicks, sr, 2, [v for s in mono for v in (s, s)], "f32")

    res = c.tool("measure", {"path": clicks, "bpm": bpm})
    check(res.get("isError") is False, f"measure clicks: no error ({text(res)[:200]})")
    m = json.loads(text(res)) if res.get("isError") is False else {}
    check(m.get("onsetCount") == 16, f"clicks: 16 onsets (got {m.get('onsetCount')})")
    check(abs(m.get("maxAbsDevMs", 0) - 2.0) < 0.05, f"clicks: max deviation 2 ms (got {m.get('maxAbsDevMs')})")
    check(abs(m.get("meanDevMs", 0) - 2.0 / 16) < 0.01, f"clicks: mean deviation 0.125 ms (got {m.get('meanDevMs')})")
    ons = m.get("onsets", [])
    check([o.get("step") for o in ons] == list(range(16)), "clicks: onsets on steps 0..15")
    check(len(m.get("rmsPerBeatDb", [])) == 4, "clicks: RMS for 4 beats")
    check(abs(m.get("seconds", 0) - 2.0) < 1e-6 and m.get("channels") == 2 and m.get("format") == "32-bit float",
          "clicks: 2 s, stereo, 32-bit float")
    want = 20 * math.log10(max(map(abs, mono)))
    check(abs(m.get("peakDb", -99) - want) < 0.01, f"clicks: peak {want:.2f} dBFS (got {m.get('peakDb')})")

    sine = [0.5 * math.sin(2 * math.pi * 220.0 * i / sr) for i in range(sr)]
    for kind in ("i16", "i24"):
        path = os.path.join(tmp, f"sine_{kind}.wav")
        write_wav(path, sr, 1, sine, kind)
        res = c.tool("measure", {"path": path, "window": [0.2, 0.8]})
        m = json.loads(text(res)) if res.get("isError") is False else {}
        f0 = (m.get("f0") or {}).get("f0Hz") or 0
        check(abs(f0 - 220.0) / 220.0 < 0.01, f"sine {kind}: f0 220 Hz within 1 % (got {f0})")
        check((m.get("f0") or {}).get("note") == "A3", f"sine {kind}: note A3 (got {(m.get('f0') or {}).get('note')})")
        check(abs(m.get("rmsDb", 0) - 20 * math.log10(0.5 / math.sqrt(2))) < 0.1, f"sine {kind}: RMS -9.03 dBFS (got {m.get('rmsDb')})")
        check(m.get("onsetCount") == 1, f"sine {kind}: one onset (got {m.get('onsetCount')})")

    variant = os.path.join(tmp, "clicks_junk_ext.wav")
    write_wav(variant, sr, 2, [v for s in mono for v in (s, s)], "f32", junk=True, extensible=True)
    res = c.tool("measure", {"path": variant, "bpm": bpm})
    m = json.loads(text(res)) if res.get("isError") is False else {}
    check(m.get("onsetCount") == 16 and m.get("format") == "32-bit float",
          f"JUNK chunk + EXTENSIBLE float: read like the plain file ({text(res)[:120]!r})")

    inter = [v for s in mono for v in (s, s)]
    inter[1001], inter[2001] = float("nan"), float("inf")
    nanfile = os.path.join(tmp, "clicks_nan.wav")
    write_wav(nanfile, sr, 2, inter, "f32")
    res = c.tool("measure", {"path": nanfile, "bpm": bpm})
    m = json.loads(text(res)) if res.get("isError") is False else {}
    check(m.get("nonFinite") == 2, f"NaN / inf: nonFinite 2 (got {m.get('nonFinite')})")
    check(abs(m.get("peakDb", -999) - want) < 0.01, f"NaN / inf: peakDb finite and unchanged (got {m.get('peakDb')})")

    res = c.tool("measure", {"path": "clicks.wav"})
    check(res.get("isError") is True and text(res) == "path must be absolute", "measure: relative path refused")
    res = c.tool("measure", {"path": clicks, "window": [0.5, 0.2]})
    check(res.get("isError") is True and "window" in text(res), "measure: window t1 < t0 refused")
    res = c.tool("measure", {"path": clicks, "window": [0.1, 1e300]})
    check(res.get("isError") is False, f"measure: huge t1 clamped to the duration ({text(res)[:120]!r})")

    res = c.tool("measure", {"path": os.path.join(tmp, "missing.wav")})
    check(res.get("isError") is True and "cannot read" in text(res), "measure: missing file is a tool error")
    junk = os.path.join(tmp, "junk.wav")
    with open(junk, "wb") as f:
        f.write(b"not a wave file at all")
    res = c.tool("measure", {"path": junk})
    check(res.get("isError") is True and "RIFF" in text(res), "measure: unreadable WAV is a tool error")
    res = c.tool("measure", {"path": clicks, "bpm": "fast"})
    check(res.get("isError") is True, "measure: bad bpm is a tool error")

    timbre_checks(c, tmp, sr)

    # the module on its own (CLI path uses the same function)
    m = jass_measure.measure(clicks, 120, 16)
    check(m["onsetCount"] == 16, "jass_measure.measure directly")


def timbre_checks(c, tmp, sr):
    """Story 19.2: centroidHz, hfRatioDb, lowRatioDb, widthCorr, decayS on synthesised files."""
    import random
    rng = random.Random(19)
    n = sr * 2
    files = {
        "sine": [0.5 * math.sin(2 * math.pi * 220.0 * i / sr) for i in range(n)],
        "saw": [0.5 * (2.0 * ((220.0 * i / sr) % 1.0) - 1.0) for i in range(n)],
        "bass": [0.5 * math.sin(2 * math.pi * 55.0 * i / sr) for i in range(n)],
    }
    got = {}
    for name, mono in files.items():
        path = os.path.join(tmp, f"timbre_{name}.wav")
        write_wav(path, sr, 2, [v for s in mono for v in (s, s)], "f32")
        res = c.tool("measure", {"path": path})
        got[name] = json.loads(text(res)) if res.get("isError") is False else {}
    sine, saw, bass = got["sine"], got["saw"], got["bass"]
    for name, m in got.items():
        for field in ("centroidHz", "hfRatioDb", "lowRatioDb", "widthCorr", "decayS", "timbreSpan"):
            check(field in m, f"timbre {name}: {field} present")
    check(abs((sine.get("centroidHz") or 0) - 220.0) < 5.0, f"sine: centroid ~ 220 Hz (got {sine.get('centroidHz')})")
    check((sine.get("hfRatioDb") or 0) < -80.0, f"sine: hfRatio far down (got {sine.get('hfRatioDb')})")
    check((saw.get("centroidHz") or 0) > 2 * (sine.get("centroidHz") or 1e9), "saw: centroid well above the sine's")
    check(-20.0 < (saw.get("hfRatioDb") or -999) < -8.0, f"saw: hfRatio ~ -13.5 dB (got {saw.get('hfRatioDb')})")
    low_b, low_s = bass.get("lowRatioDb"), sine.get("lowRatioDb")
    check(low_b is not None and low_b > -1.0 and low_s is not None and low_s < -20.0,
          f"lowRatio: 55 Hz full ({bass.get('lowRatioDb')}), 220 Hz thin ({sine.get('lowRatioDb')})")
    check(sine.get("widthCorr") == 1.0, f"L = R: widthCorr 1 (got {sine.get('widthCorr')})")
    check(sine.get("decayS") is None, f"steady tone: decayS null (got {sine.get('decayS')})")
    check(sine.get("timbreSpan") == [0.0, 2.0], f"no window: span = whole file (got {sine.get('timbreSpan')})")

    left = [rng.uniform(-0.5, 0.5) for _ in range(n)]
    right = [rng.uniform(-0.5, 0.5) for _ in range(n)]
    path = os.path.join(tmp, "timbre_noise_mono.wav")
    write_wav(path, sr, 2, [v for s in left for v in (s, s)], "f32")
    res = c.tool("measure", {"path": path})
    m = json.loads(text(res)) if res.get("isError") is False else {}
    check(abs((m.get("widthCorr") or 0) - 1.0) < 1e-3, f"mono noise: widthCorr ~ 1 (got {m.get('widthCorr')})")
    check((m.get("hfRatioDb") or -999) > -2.0, f"white noise: hfRatio ~ 0 dB (got {m.get('hfRatioDb')})")
    path = os.path.join(tmp, "timbre_noise_wide.wav")
    write_wav(path, sr, 2, [v for p in zip(left, right) for v in p], "f32")
    res = c.tool("measure", {"path": path})
    m = json.loads(text(res)) if res.get("isError") is False else {}
    check(abs(m.get("widthCorr", 1.0) if m.get("widthCorr") is not None else 1.0) < 0.05,
          f"decorrelated noise: widthCorr ~ 0 (got {m.get('widthCorr')})")

    # a tone held for 0.5 s, then an exponential tail (tau 0.2 s): -20 dB after tau * ln 10 = 0.46 s
    tau, hold = 0.2, int(sr * 0.5)
    tone = [0.5 * math.sin(2 * math.pi * 220.0 * i / sr) * (1.0 if i < hold else math.exp(-(i - hold) / (sr * tau)))
            for i in range(n)]
    path = os.path.join(tmp, "timbre_decay.wav")
    write_wav(path, sr, 1, tone, "f32")
    res = c.tool("measure", {"path": path, "noteOff": 0.5})
    m = json.loads(text(res)) if res.get("isError") is False else {}
    want = tau * math.log(10.0)
    check(abs((m.get("decayS") or 0) - want) < 0.03, f"decaying tone: decayS ~ {want:.3f} s (got {m.get('decayS')})")
    check(m.get("widthCorr") == 1.0, f"one-channel file: widthCorr 1 (got {m.get('widthCorr')})")
    res = c.tool("measure", {"path": path, "window": [0.0, 0.4]})
    m = json.loads(text(res)) if res.get("isError") is False else {}
    check(m.get("decayS") is None and m.get("timbreSpan") == [0.0, 0.4],
          f"window before the tail: decayS null, span = window ({m.get('decayS')}, {m.get('timbreSpan')})")
    check(abs((m.get("centroidHz") or 0) - 220.0) < 10.0, f"window: centroid of the held tone (got {m.get('centroidHz')})")
    res = c.tool("measure", {"path": path, "noteOff": -1})
    check(res.get("isError") is True and "noteOff" in text(res), "measure: negative noteOff refused")
    res = c.tool("measure", {"path": path, "noteOff": 0.5, "window": [0.3, 2.0]})
    m = json.loads(text(res)) if res.get("isError") is False else {}
    check(abs((m.get("decayS") or 0) - want) < 0.03, f"window [0.3, 2]: decayS ~ {want:.3f} s (got {m.get('decayS')})")
    for args, what in (({"noteOff": 2.0}, "at the file end"), ({"noteOff": 1e308}, "huge"),
                       ({"noteOff": 0.5, "window": [0.0, 0.4]}, "after the window")):
        res = c.tool("measure", dict(args, path=path))
        check(res.get("isError") is True and "span" in text(res), f"measure: noteOff {what} refused ({text(res)[:100]!r})")
    res = c.tool("measure", {"path": path, "noteOff": 0.2, "window": [0.0, 0.4]})
    m = json.loads(text(res)) if res.get("isError") is False else {}
    check(res.get("isError") is False and m.get("decayS") is None, "noteOff inside the window: accepted")

    # a 10 s sine: more than 96 frames (thinning) and a window not starting at 0
    long_sine = [0.5 * math.sin(2 * math.pi * 220.0 * i / sr) for i in range(sr * 10)]
    path = os.path.join(tmp, "timbre_long.wav")
    write_wav(path, sr, 1, long_sine, "f32")
    for extra in ({}, {"window": [1.0, 10.0]}):
        res = c.tool("measure", dict(extra, path=path))
        m = json.loads(text(res)) if res.get("isError") is False else {}
        check(abs((m.get("centroidHz") or 0) - 220.0) < 5.0 and (m.get("hfRatioDb") or 0) < -80.0,
              f"10 s sine {extra}: centroid ~220, hf far down ({m.get('centroidHz')}, {m.get('hfRatioDb')})")

    # short window (< 4096 samples) and a remainder frame: a tone that only starts in the remainder
    gap = 4096 + 1000
    late_tone = [0.0] * gap + [0.5 * math.sin(2 * math.pi * 440.0 * i / sr) for i in range(1500)]
    path = os.path.join(tmp, "timbre_remainder.wav")
    write_wav(path, sr, 1, late_tone, "f32")
    res = c.tool("measure", {"path": path})
    m = json.loads(text(res)) if res.get("isError") is False else {}
    check(abs((m.get("centroidHz") or 0) - 440.0) < 40.0, f"remainder frame analysed: centroid ~440 (got {m.get('centroidHz')})")
    res = c.tool("measure", {"path": path, "window": [gap / sr, (gap + 1500) / sr]})
    m = json.loads(text(res)) if res.get("isError") is False else {}
    check(abs((m.get("centroidHz") or 0) - 440.0) < 60.0, f"window < 4096 samples: centroid ~440 (got {m.get('centroidHz')})")

    # anti-phase stereo: L = -R; the mono mix would cancel to silence
    path = os.path.join(tmp, "timbre_antiphase.wav")
    write_wav(path, sr, 2, [v for s in files["saw"] for v in (s, -s)], "f32")
    res = c.tool("measure", {"path": path})
    m = json.loads(text(res)) if res.get("isError") is False else {}
    check(m.get("centroidHz") is not None and abs(m["centroidHz"] - (saw.get("centroidHz") or 0)) < 5.0,
          f"anti-phase: centroid of the saw (got {m.get('centroidHz')}, saw {saw.get('centroidHz')})")
    check(m.get("widthCorr") is not None and m["widthCorr"] < -0.99, f"anti-phase: widthCorr ~ -1 (got {m.get('widthCorr')})")

    silent = os.path.join(tmp, "timbre_silent.wav")
    write_wav(silent, sr, 2, [0.0] * (2 * sr // 4), "f32")
    res = c.tool("measure", {"path": silent})
    m = json.loads(text(res)) if res.get("isError") is False else {}
    check(res.get("isError") is False and all(m.get(f, 0) is None for f in
          ("centroidHz", "hfRatioDb", "lowRatioDb", "widthCorr", "decayS")), "silence: timbre fields null")


def command_list_checks():
    """The bridge's tool table against channel_commands.txt, both directions (no JASS needed)."""
    import jass_mcp
    table = [c[0] for c in jass_mcp.COMMANDS]
    check(len(CHANNEL_COMMANDS) == len(set(CHANNEL_COMMANDS)), "channel_commands.txt: no command twice")
    check(len(table) == len(set(table)), "jass_mcp.py: no command twice in the tool table")
    missing = sorted(set(EXPOSED_COMMANDS) - set(table))
    extra = sorted(set(table) - set(EXPOSED_COMMANDS))
    check(not missing, f"channel_commands.txt commands without a tool in jass_mcp.py: {missing}")
    check(not extra, f"jass_mcp.py tools for commands not in channel_commands.txt (or marked '!'): {extra}")


def main():
    command_list_checks()
    with tempfile.TemporaryDirectory() as tmp:
        busy_checks()
        c = bridge_checks()
        try:
            measure_checks(c, tmp)
        finally:
            c.close()
        check(c.p.returncode == 0, f"bridge exits 0 when stdin closes (got {c.p.returncode})")
    if failures:
        print(f"{len(failures)} FAILED, {passed} passed", file=sys.stderr)
        return 1
    print(f"all {passed} checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
