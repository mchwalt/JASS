r"""Story 19.1 stage 3 - MCP bridge: Claude Code (or any MCP client) drives the JASS standalone.

An MCP server over stdio (JSON-RPC 2.0, one message per line) in front of the control channel
(DEVELOPER_GUIDE §7.4). Every channel command is one tool, `.` spelled `_` (`param_set`,
`session_begin`, ...); the channel's `result` comes back as the tool's text (JSON), a channel
error as a tool error carrying the channel's message unchanged. Plus two local tools: `measure`,
which analyses a rendered WAV (tools/mcp/jass_measure.py), and `help` (Story 19.2), which serves
the in-app help (Resources/<EN|DE>/<module>.md) as the agent's knob knowledge.

    claude mcp add --scope local jass -- python -I D:/Projects/C++/JASS/tools/mcp/jass_mcp.py
    python -I tools/mcp/jass_mcp.py [--port N]

The bridge starts nothing: JASS must run with %AppData%\JASS\control.json. It keeps ONE
connection, opened on the first tool call and reused (notes held by `note_on` keep sounding
between calls); a connection found dead before a call is reopened once, and that call's result
says so. A failure after a command was sent is reported, never resent (the outcome is unknown). Port by jass_ctl.py's rules (control.json, re-read on every connect), or --port N.
Standard library only; stdout carries only protocol messages, the log goes to stderr.
"""
import json
import os
import re
import select
import socket
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
for _p in (HERE, os.path.join(os.path.dirname(HERE), "control")):
    if _p not in sys.path:
        sys.path.insert(0, _p)   # python -I does not put the script's folder on sys.path

import jass_ctl        # noqa: E402  - port rules, line protocol, timeouts: one source
import jass_measure    # noqa: E402

SERVER_NAME = "jass"
SERVER_VERSION = "19.2.1"
REFUSAL_WAIT_S = 0.15   # JASS refuses a second client within ~100 ms (ControlChannel::refuseWaitingClients)
PROTOCOL_VERSIONS = ("2024-11-05", "2025-03-26", "2025-06-18", "2025-11-25")


_DECIMAL = re.compile(r"[+-]?(\d+\.\d*|\.\d+|\d+(\.\d*)?[eE][+-]?\d+)")


def _coerce_decimal_value(args):
    """param_set's value as a number when it arrives as decimal text ("1.0", "4.0", "2e3").

    An MCP client may pass a value without a numeric round trip as a string (live session
    2026-12-09: 1.0 and 4.0 were refused, 0.99 went through). Only text with a decimal point or an
    exponent is turned into a number - a bare "8" can be a choice's text and stays a string.
    """
    value = args.get("value") if isinstance(args, dict) else None
    if isinstance(value, str) and _DECIMAL.fullmatch(value.strip()):
        return {**args, "value": float(value)}
    return args


def log(msg):
    print(f"jass_mcp: {msg}", file=sys.stderr, flush=True)


# ---------------------------------------------------------------------------------------------
# Tool table: (channel command, description, properties, required). The channel checks every
# argument (Source/Control/ControlCommands.cpp); the schemas document, they do not validate.

_SESSION = " Changes the sound: needs session_begin first."
_LANE = {"type": "string", "enum": ["A", "B", "perc"], "description": "A / B = STEP SEQ figure of layer A / B, perc = PERC grid"}
_PATH = {"type": "string", "description": "absolute path"}
_OVERWRITE = {"type": "boolean", "description": "replace an existing file (default false)"}
_SWITCH = {"description": "true/false, 0/1, \"on\"/\"off\", \"true\"/\"false\""}

COMMANDS = [
    ("session.begin", "Start an agent session: JASS snapshots the player's sound and pauses LiveState saving. Needed before any command that changes the sound. End it with session_end.", {}, []),
    ("session.end", "End the agent session: the player's sound from before session_begin comes back on screen and LiveState saving resumes. Keep a sound with preset_save first.", {}, []),
    ("session.status", "Whether an agent session runs: {active, restores}.", {}, []),
    ("app.info", "Name, version, sample rate, block size, audio device, preset, modified flag, layer focus, port, whether the editor is open, session, command list.", {}, []),
    ("app.reset", "The header's RESET (all modules to defaults)." + _SESSION, {}, []),
    ("rack.reset", "MODULES > Reset layout (arrangement only)." + _SESSION, {}, []),
    ("param.list", "Every parameter: id, name, kind, plain value, text, min/max/default, choices. Layer B ids start with 'b'.",
     {"prefix": {"type": "string", "description": "only ids starting with this"}}, []),
    ("param.get", "One parameter by id.", {"id": {"type": "string"}}, ["id"]),
    ("param.set", "A knob move in plain units (choice: its text first, else its index - 24 on SLOPE is the choice '24'; write a choice back by its text, not by the value read; switch: true/false). Out of range is clamped and reported." + _SESSION,
     {"id": {"type": "string"}, "value": {"type": ["number", "string", "boolean"], "description": "number, choice text, or switch value"}}, ["id", "value"]),
    ("module.enable", "Switch a module on/off: module id (filter, osc1, bfilter = layer B) or its switch id (filterOn). On also shows it in the rack." + _SESSION,
     {"id": {"type": "string"}, "on": _SWITCH, "layer": {"type": "string", "enum": ["A", "B"]}}, ["id", "on"]),
    ("preset.list", "Preset names in the Presets folder.", {}, []),
    ("preset.load", "The header's LOAD by name. 'pending' lists sample sets still loading (then sampler_wait)." + _SESSION,
     {"name": {"type": "string"}, "scope": {"type": "string", "enum": ["whole", "keepB", "intoB"], "description": "without it the layer selection decides"}}, ["name"]),
    ("preset.save", "The header's SAVE into the Presets folder. Refuses an existing name unless overwrite. No session needed.",
     {"name": {"type": "string"}, "overwrite": _OVERWRITE}, ["name"]),
    ("sampler.wait", "Wait until no sample set is loading: {ready, pending}.",
     {"timeout_ms": {"type": "integer", "description": "default 30000"}}, []),
    ("pattern.get", "A STEP SEQ figure or the PERC grid in its text form (on, accent, pitch, gate; lane1..8, vel1..8).", {"lane": _LANE}, ["lane"]),
    ("pattern.set", "Replace a figure / grid from its text form (an attribute not given reads empty). Rows on/accent/laneN: X and . only; velN: two hex digits per step; pitch -24..24 / gate 5..102: space-separated string or array." + _SESSION,
     {"lane": _LANE, "attrs": {"type": "object", "description": "attribute -> string (or array of whole numbers for pitch / gate)"}}, ["lane", "attrs"]),
    ("note.on", "Press a key on channel 1 like the on-screen keyboard (latch, root, quantised entry). The note keeps sounding until note_off / notes_off - this bridge keeps its connection. No session needed.",
     {"note": {"type": "integer", "description": "0..127 (60 = C4)"}, "velocity": {"type": "integer", "description": "1..127, default 100"}}, ["note"]),
    ("note.off", "Release a key on channel 1.", {"note": {"type": "integer", "description": "0..127"}}, ["note"]),
    ("notes.off", "Release every note this bridge turned on (the player's keys stay down).", {}, []),
    ("state.get", "The host-state blob (getStateInformation) as base64.", {}, []),
    ("voices", "Diagnosis: the voices that render now, per layer (note, MIDI channel, key down), the STEP SEQ latch roots, HOLD and the drone. Changes nothing; no session needed.", {}, []),
    ("state.set", "Restore a host-state blob (base64). The restored state becomes the clean baseline; the preset name stays." + _SESSION,
     {"base64": {"type": "string"}}, ["base64"]),
    ("render", "Render the running engine offline into a 32-bit float stereo WAV (speakers silent meanwhile; the engine plays on from the rendered state). Events: {at, note, velocity?} / {at, note, off: true}, 0 <= at < seconds. Reply: path, sampleRate, frames, peakDb, rmsDb, renderMs, released (+ droneFadedS: the drone of KEYBOARD's HOLD switch was let fade before t = 0; HOLD comes back after the render). Analyse the file with measure. Keep renders short (seconds to a minute): the bridge waits for the whole render, and the MCP client may give up first.",
     {"seconds": {"type": "number", "description": "0 < s <= 600"}, "path": {"type": "string", "description": "absolute path ending .wav"},
      "events": {"type": "array", "items": {"type": "object"}, "description": "timed notes, at most 10000"}, "overwrite": _OVERWRITE}, ["seconds", "path"]),
    ("window.capture", "PNG of the editor as drawn now (no title bar, popups, tooltips); needs the window open.",
     {"path": {"type": "string", "description": "absolute path ending .png"}, "scale": {"type": "integer", "enum": [1, 2]}, "overwrite": _OVERWRITE}, ["path"]),
]

MEASURE_TOOL = {
    "name": "measure",
    "description": ("Analyse a WAV (e.g. from render; absolute path, at most 10 min of audio): seconds, peakDb / rmsDb "
                    "(dBFS, all channels; nonFinite counted), onsetCount and onsets (first sample above -40 dBFS after "
                    ">= 5 ms quiet; at most 2000 listed, onsetsListed when capped). Without bpm onsets are seconds; with bpm "
                    "each is {t, step, devMs} - the offset to the nearest 1/grid step from t = 0 - plus maxAbsDevMs, "
                    "meanDevMs, meanAbsDevMs and rmsPerBeatDb. With window [t0, t1]: f0 (f0Hz, clarity, note, cents) by "
                    "autocorrelation, 40..2000 Hz. Timbre over the window when given, else the whole file (timbreSpan): "
                    "centroidHz (spectral centroid), hfRatioDb (energy >= 3 kHz vs total; warm = low, biting / glassy = high), "
                    "lowRatioDb (energy < 150 Hz vs total; bass weight), widthCorr (L/R correlation: 1 mono, ~0 wide), "
                    "decayS (loudest 10 ms frame - at or after noteOff when given - to -20 dB; null if it never gets there; "
                    "dry = short). Reads 32/64-bit float and 8/16/24/32-bit PCM. Needs no JASS."),
    "inputSchema": {"type": "object", "properties": {
        "path": _PATH,
        "bpm": {"type": "number", "description": "tempo the render ran at"},
        "grid": {"type": "integer", "description": "steps per 4/4 bar, default 16 (1/16 notes)"},
        "window": {"type": "array", "items": {"type": "number"}, "minItems": 2, "maxItems": 2, "description": "[t0, t1] seconds for the f0 estimate and the timbre numbers"},
        "noteOff": {"type": "number", "description": "seconds: the render's last note-off; decayS is measured from there"}},
        "required": ["path"]},
}

# Story 19.2: the in-app help as the agent's knob knowledge - one source, read from the repo.
REPO_ROOT = os.path.dirname(os.path.dirname(HERE))
HELP_LANGS = ("EN", "DE")
HELP_ALIASES = {"osc2": "osc1", "osc3": "osc1"}

HELP_TOOL = {
    "name": "help",
    "description": ("The in-app help of a JASS module: the help source in the repo (Resources/<lang>/<module>.md; "
                    "the app shows the copy built into it): what each knob does. Without module: the list of help pages "
                    "(module ids plus overview pages such as zone-* - osc1, filter, envelopeadsr, ...; osc2 / osc3 read "
                    "osc1; a layer-B id such as bfilter reads filter). Read it before setting a module's knobs. Needs no JASS."),
    "inputSchema": {"type": "object", "properties": {
        "module": {"type": "string", "description": "module id, e.g. filter; omit for the list"},
        "lang": {"type": "string", "enum": list(HELP_LANGS), "description": "default EN"}}},
}

LOCAL_TOOLS = ("measure", "help")


def help_modules(lang):
    folder = os.path.join(REPO_ROOT, "Resources", lang)
    try:
        names = os.listdir(folder)
    except OSError as e:
        raise ToolError(f"help folder not readable: {folder} ({e.strerror or e})") from None
    return sorted(n[:-3] for n in names if n.endswith(".md"))


def help_text(args):
    """Returns the help text, or the module list as JSON. Raises ToolError."""
    lang = args.get("lang")
    if lang is None:
        lang = "EN"
    if not isinstance(lang, str) or lang.upper() not in HELP_LANGS:
        raise ToolError(f"lang must be one of {', '.join(HELP_LANGS)}")
    lang = lang.upper()
    modules = help_modules(lang)
    module = args.get("module")
    if module is None or module == "":
        return json.dumps({"lang": lang, "modules": modules, "aliases": HELP_ALIASES}, ensure_ascii=False)
    if not isinstance(module, str):
        raise ToolError("module must be a string (a module id)")
    key = module.strip().lower()
    if key.endswith(".md"):
        key = key[:-3]
    key = HELP_ALIASES.get(key, key)
    if key not in modules and key.startswith("b"):   # layer B: bfilter -> filter, bosc2 -> osc1
        rest = HELP_ALIASES.get(key[1:], key[1:])
        if rest in modules:
            key = rest
    if key not in modules:   # only listed ids are opened: no path from outside reaches the file system
        raise ToolError(f"unknown module {module!r} - known ({lang}): {', '.join(modules)}; aliases: "
                        + ", ".join(f"{a} -> {b}" for a, b in HELP_ALIASES.items()))
    path = os.path.join(REPO_ROOT, "Resources", lang, key + ".md")
    try:
        with open(path, encoding="utf-8-sig") as f:
            return f.read()
    except (OSError, UnicodeDecodeError) as e:
        raise ToolError(f"cannot read {path}: {e}") from None


def tool_name(cmd):
    return cmd.replace(".", "_")


def build_tools():
    tools, by_name = [], {}
    for cmd, desc, props, required in COMMANDS:
        schema = {"type": "object", "properties": props}
        if required:
            schema["required"] = required
        name = tool_name(cmd)
        tools.append({"name": name, "description": desc, "inputSchema": schema})
        by_name[name] = cmd
    tools.append(MEASURE_TOOL)
    tools.append(HELP_TOOL)
    return tools, by_name


TOOLS, TOOL_TO_CMD = build_tools()


# ---------------------------------------------------------------------------------------------
# The one connection to JASS.

class ToolError(Exception):
    pass


class Bridge:
    def __init__(self, port_override=None):
        self.port_override = port_override
        self.ch = None
        self.port = None
        self.connected_before = False   # a connection has answered before (=> later connects are reconnects)
        self.commands_checked = False

    def _port(self):
        port = self.port_override or jass_ctl.config_port()
        if not port:
            raise ToolError("no port: JASS's control channel is off - create %AppData%\\JASS\\control.json "
                            "with {\"port\": 7788}, restart JASS, or start the bridge with --port N")
        return port

    def _connect(self):
        port = self._port()
        try:
            self.ch = jass_ctl.Channel(port, timeout=10.0)
        except OSError:
            self.ch = None
            raise ToolError(f"JASS not reachable on 127.0.0.1:{port} - is it running with control.json?") from None
        self.port = port
        self._await_refusal()
        log(f"connected to 127.0.0.1:{port}")

    def _await_refusal(self):
        """JASS serves one client; one that connects meanwhile gets a busy line within ~100 ms and is
        closed. Wait for that before sending, so a refusal is never mistaken for a lost command."""
        sock = self.ch.sock
        try:
            readable, _, _ = select.select([sock], [], [], REFUSAL_WAIT_S)
            data = sock.recv(65536) if readable else None
        except OSError:
            data = b""
        if data is None:
            return   # nothing came: the channel is ours
        self._drop()
        text = data.decode("utf-8", "replace").strip()
        if not text or '"busy' in text:   # closed at once, or the busy line
            raise ToolError(_busy_message(text))
        raise ToolError(f"JASS sent something before any request ({text[:200]!r}) - connection closed")

    def _drop(self):
        if self.ch is not None:
            try:
                self.ch.close()
            except OSError:
                pass
        self.ch = None

    def _alive(self):
        """Probe the kept connection without blocking: readable means EOF / reset / unsolicited data,
        none of which an idle, healthy connection shows."""
        sock = self.ch.sock
        try:
            readable, _, _ = select.select([sock], [], [], 0)
        except (OSError, ValueError):
            return False
        return not readable and not self.ch.buf

    def call(self, cmd, args):
        """Returns (reply dict, note or None). Raises ToolError. The request is sent at most once:
        a dead connection is found before sending, so a reconnect never repeats a command."""
        note = None
        if self.ch is not None and not self._alive():
            log("the kept connection is gone; reconnecting")
            self._drop()
        if self.ch is None:
            self._connect()
            if self.connected_before:
                note = self._reconnect_note()
            if not self.commands_checked:
                self._check_commands()
        reply = self._send(cmd, args)
        self.connected_before = True
        return reply, note

    def _check_commands(self):
        """First connect: compare the tool table with JASS's command list (log only)."""
        reply = self._send("app.info", {})
        self.commands_checked = True
        cmds = (reply.get("result") or {}).get("commands") if reply.get("ok") else None
        if not isinstance(cmds, list):
            log("app.info gave no command list - tool table not checked")
            return
        ours, theirs = set(TOOL_TO_CMD.values()), {c for c in cmds if isinstance(c, str)}
        if ours - theirs:
            log(f"warning: tools for commands this JASS does not know: {sorted(ours - theirs)}")
        if theirs - ours:
            log(f"warning: JASS commands without a tool here: {sorted(theirs - ours)}")

    def _reconnect_note(self):
        return (f"note: the connection to JASS had dropped and was reopened (127.0.0.1:{self.port}) before this "
                "command was sent. JASS released the notes held over the old connection. A session survives a dropped "
                "connection (session_end is still due) unless JASS was restarted - check with session_status.")

    def _send(self, cmd, args):
        """Sends once. Every failure after sending is a ToolError: the outcome is unknown, no resend."""
        timeout = jass_ctl.timeout_for(args)
        rid = self.ch.next_id
        unknown = ("JASS may or may not have run it - check with a reading command "
                   "(session_status, param_get, pattern_get, app_info)")
        try:
            reply = self.ch.call(cmd, args)
        except socket.timeout:
            self._drop()
            raise ToolError(f"{cmd}: no reply within {timeout:.0f} s - connection closed; {unknown}. "
                            "The next call reconnects.") from None
        except ValueError as e:
            self._drop()
            raise ToolError(f"{cmd}: unreadable reply from JASS ({e}) - connection closed; {unknown}") from None
        except OSError as e:
            self._drop()
            raise ToolError(f"{cmd}: connection to JASS lost after sending ({e}); {unknown}") from None
        if not isinstance(reply, dict):
            self._drop()
            raise ToolError(f"{cmd}: unexpected reply from JASS - connection closed; {unknown}")
        err = reply.get("error")
        if reply.get("ok") is False and isinstance(err, str) and err.startswith("busy"):
            self._drop()   # JASS serves one client; a refused one was never served
            raise ToolError(f"{cmd}: " + _busy_message(err))
        if reply.get("id") != rid:
            self._drop()
            raise ToolError(f"{cmd}: reply for request {reply.get('id')!r}, expected {rid} - connection closed; {unknown}")
        return reply

    def call_tool(self, name, args):
        """Returns an MCP CallToolResult."""
        if name == "measure":
            path = args.get("path")
            if not isinstance(path, str) or not os.path.isabs(path):
                return _result("path must be absolute", True)
            try:
                res = jass_measure.measure(path, args.get("bpm"), args.get("grid", 16), args.get("window"),
                                           args.get("noteOff"))
            except Exception as e:   # every measure failure is the tool's error, never a protocol error
                msg = str(e) if isinstance(e, jass_measure.MeasureError) else f"measure failed: {type(e).__name__}: {e}"
                return _result(msg, True)
            return _result(json.dumps(res, ensure_ascii=False), False)
        if name == "help":
            try:
                return _result(help_text(args), False)
            except ToolError as e:
                return _result(str(e), True)
        cmd = TOOL_TO_CMD[name]
        if cmd == "param.set":
            args = _coerce_decimal_value(args)
        try:
            reply, note = self.call(cmd, args)
        except ToolError as e:
            return _result(str(e), True)
        if reply.get("ok"):
            text = json.dumps(reply.get("result"), ensure_ascii=False)
            return _result(text, False, note)
        err = reply.get("error")
        return _result(err if isinstance(err, str) else json.dumps(err, ensure_ascii=False), True, note)

    def close(self):
        self._drop()


def _busy_message(said):
    return ("not run - JASS's control channel is held by another client (such as jass_ctl.py, or a second "
            "bridge)" + (f"; JASS said: {said}" if said else "; JASS closed the connection at once") +
            ". Close that client and call again.")


def _result(text, is_error, note=None):
    content = [{"type": "text", "text": text}]
    if note:
        content.append({"type": "text", "text": note})
    return {"content": content, "isError": bool(is_error)}


# ---------------------------------------------------------------------------------------------
# JSON-RPC over stdio.

class RpcError(Exception):
    def __init__(self, code, message):
        super().__init__(message)
        self.code = code


class Server:
    def __init__(self, bridge, out):
        self.bridge = bridge
        self.out = out

    def send(self, msg):
        self.out.write(json.dumps(msg, ensure_ascii=False).encode("utf-8") + b"\n")
        self.out.flush()

    def error(self, mid, code, message):
        self.send({"jsonrpc": "2.0", "id": mid, "error": {"code": code, "message": message}})

    def handle_line(self, line):
        line = line.strip()
        if line.startswith(b"\xef\xbb\xbf"):
            line = line[3:].strip()
        if not line:
            return
        try:
            msg = json.loads(line.decode("utf-8"))
        except (ValueError, UnicodeDecodeError) as e:
            self.error(None, -32700, f"parse error: {e}")
            return
        if isinstance(msg, list):
            self.error(None, -32600, "batches are not supported: one JSON-RPC message per line")
            return
        if not isinstance(msg, dict) or msg.get("jsonrpc") != "2.0":
            self.error(msg.get("id") if isinstance(msg, dict) else None, -32600, "invalid request: not a JSON-RPC 2.0 object")
            return
        method = msg.get("method")
        if not isinstance(method, str):
            if "id" in msg and "result" not in msg and "error" not in msg:
                self.error(msg.get("id"), -32600, "invalid request: no method")
            return   # otherwise a response to a request we never send: nothing to answer
        is_request = "id" in msg
        mid = msg.get("id")
        try:
            result = self.dispatch(method, msg.get("params"), is_request)
        except RpcError as e:
            if is_request:
                self.error(mid, e.code, str(e))
            return
        except Exception as e:   # never die on one bad call
            log(f"{method} failed: {e!r}")
            if is_request:
                self.error(mid, -32603, f"internal error: {e}")
            return
        if is_request:
            self.send({"jsonrpc": "2.0", "id": mid, "result": result})

    def dispatch(self, method, params, is_request):
        if params is not None and not isinstance(params, dict):
            raise RpcError(-32602, "params must be an object")
        params = params or {}
        if not is_request:
            return None   # notifications/initialized, notifications/cancelled, ...: nothing to say
        if method == "initialize":
            asked = params.get("protocolVersion")
            version = asked if asked in PROTOCOL_VERSIONS else PROTOCOL_VERSIONS[-1]
            return {"protocolVersion": version,
                    "capabilities": {"tools": {"listChanged": False}},
                    "serverInfo": {"name": SERVER_NAME, "version": SERVER_VERSION},
                    "instructions": ("Drives the running JASS standalone over its control channel (DEVELOPER_GUIDE 7.4). "
                                     "Commands that change the sound need session_begin first; session_end restores the "
                                     "player's sound, so keep a result with preset_save before. One connection: held notes "
                                     "sound until note_off. render writes a WAV, measure analyses it; help serves the in-app "
                                     "help of a module (what its knobs do).")}
        if method == "ping":
            return {}
        if method == "tools/list":
            return {"tools": TOOLS}
        if method == "tools/call":
            name = params.get("name")
            args = params.get("arguments")
            if args is None:
                args = {}
            if not isinstance(name, str) or (name not in TOOL_TO_CMD and name not in LOCAL_TOOLS):
                raise RpcError(-32602, f"unknown tool: {name!r}")
            if not isinstance(args, dict):
                raise RpcError(-32602, "arguments must be an object")
            return self.bridge.call_tool(name, args)
        raise RpcError(-32601, f"method not found: {method}")


def main(argv):
    if hasattr(sys.stderr, "reconfigure"):
        sys.stderr.reconfigure(encoding="utf-8")
    port = None
    if argv[:1] == ["--port"]:
        try:
            port = jass_ctl.valid_port(json.loads(argv[1]))
        except (IndexError, ValueError):
            port = None
        if port is None:
            log("--port needs a whole number 1..65535")
            return 2
        argv = argv[2:]
    if argv:
        print(__doc__, file=sys.stderr)
        return 2
    # Test hook (selftest.py): a short base socket timeout instead of jass_ctl's 60 s.
    base = os.environ.get("JASS_MCP_BASE_TIMEOUT_S")
    if base:
        try:
            jass_ctl.BASE_TIMEOUT_S = max(0.1, float(base))
        except ValueError:
            log(f"JASS_MCP_BASE_TIMEOUT_S={base!r} ignored")
    bridge = Bridge(port)
    server = Server(bridge, sys.stdout.buffer)
    log(f"ready ({len(TOOLS)} tools; port {'--port ' + str(port) if port else 'from control.json'})")
    try:
        while True:
            line = sys.stdin.buffer.readline()
            if not line:
                break   # the client closed stdin: done
            server.handle_line(line)
    except KeyboardInterrupt:
        pass
    finally:
        bridge.close()
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
