r"""Story 19.1 - send commands to a running JASS standalone over its control channel.

JASS listens only when %AppData%\JASS\control.json names a port ({"port": 7788}) and only on
127.0.0.1. Standard library only; run it with `python -I`.

    python -I tools/control/jass_ctl.py app.info
    python -I tools/control/jass_ctl.py session.begin
    python -I tools/control/jass_ctl.py param.set id=filterCutoff value=800
    python -I tools/control/jass_ctl.py preset.load name="Light Pad"
    python -I tools/control/jass_ctl.py session.end
    python -I tools/control/jass_ctl.py --raw "not json"        # send one line as it is
    python -I tools/control/jass_ctl.py - < requests.txt        # one request line per stdin line

Arguments after the command are either ONE JSON object or key=value pairs. A value is parsed as
JSON first - numbers, true/false/null, arrays - and only otherwise taken as a string, so a
string that reads as JSON needs JSON quotes: name='"true"', name='"42"'. From
PowerShell 5.1 prefer key=value or stdin: it strips the inner double quotes of a '{json}' argument.
Commands that change the sound need a session (session.begin ... session.end); it survives the
per-call connections of this tool. Notes a connection leaves down are released when it closes:
to hold a note, send note.on and note.off in one stdin run.
--port N overrides control.json. Exit code 0 when every reply is ok, 1 otherwise, 2 on usage or
connection errors.
"""
import json
import os
import socket
import sys

BASE_TIMEOUT_S = 60.0


def valid_port(value):
    """The same rule as JASS: a JSON number, whole, 1..65535 (no string, no bool)."""
    if isinstance(value, bool) or not isinstance(value, (int, float)):
        return None
    if isinstance(value, float) and not value.is_integer():
        return None
    value = int(value)
    return value if 1 <= value <= 65535 else None


def config_port():
    appdata = os.environ.get("APPDATA", "")
    if not appdata:
        return None   # never a path relative to the current folder
    path = os.path.join(appdata, "JASS", "control.json")
    try:
        with open(path, encoding="utf-8-sig") as f:   # -sig: a BOM (PowerShell 5.1) is fine
            data = json.load(f)
    except (OSError, ValueError):
        return None
    return valid_port(data.get("port")) if isinstance(data, dict) else None


def parse_args(rest):
    if not rest:
        return {}
    if len(rest) == 1 and rest[0].lstrip().startswith("{"):
        args = json.loads(rest[0])
        if not isinstance(args, dict):
            raise ValueError("the JSON argument must be an object")
        return args
    args = {}
    for item in rest:
        key, sep, value = item.partition("=")
        if not sep or not key:
            raise ValueError(f"expected key=value, got {item!r}")
        try:
            args[key] = json.loads(value)
        except ValueError:
            args[key] = value
    return args


def timeout_for(args):
    """Socket timeout: long enough for a command that waits (sampler.wait timeout_ms) or
    renders (render seconds: an offline render of a heavy patch may run slower than real time)."""
    if not isinstance(args, dict):
        return BASE_TIMEOUT_S
    timeout = BASE_TIMEOUT_S
    t = args.get("timeout_ms")
    if isinstance(t, (int, float)) and not isinstance(t, bool) and t > 0:
        timeout = max(timeout, t / 1000.0 + 15.0)
    s = args.get("seconds")
    if isinstance(s, (int, float)) and not isinstance(s, bool) and s > 0:
        timeout = max(timeout, s * 4.0 + 30.0)
    return timeout


class Channel:
    def __init__(self, port, timeout=BASE_TIMEOUT_S):
        self.sock = socket.create_connection(("127.0.0.1", port), timeout=timeout)
        self.buf = b""
        self.next_id = 1

    def send_line(self, line, timeout=None):
        if timeout is not None:
            self.sock.settimeout(timeout)
        self.sock.sendall(line.encode("utf-8") + b"\n")
        while b"\n" not in self.buf:
            chunk = self.sock.recv(65536)
            if not chunk:
                raise ConnectionError("JASS closed the connection without a reply")
            self.buf += chunk
        reply, _, self.buf = self.buf.partition(b"\n")
        return json.loads(reply.decode("utf-8"))

    def call(self, cmd, args=None):
        req = {"id": self.next_id, "cmd": cmd, "args": args or {}}
        self.next_id += 1
        return self.send_line(json.dumps(req), timeout_for(args or {}))

    def close(self):
        self.sock.close()


def usage(message):
    print(f"jass_ctl: {message}\n", file=sys.stderr)
    print(__doc__, file=sys.stderr)
    return 2


def main(argv):
    # python -I on Windows: the console streams default to cp1252 - preset names with umlauts
    # would be garbled on the way in and raise on the way out. JASS speaks UTF-8.
    for stream in (sys.stdin, sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8")
    port = None
    if argv and argv[0] == "--port":
        if len(argv) < 2:
            return usage("--port needs a number")
        try:
            port = valid_port(json.loads(argv[1]))
        except ValueError:
            port = None
        if port is None:
            return usage(f"--port {argv[1]!r}: a whole number 1..65535")
        argv = argv[2:]
    if not argv:
        print(__doc__)
        return 2
    if argv[0] == "--raw" and not " ".join(argv[1:]).strip():
        return usage("--raw needs a non-blank line (JASS does not answer a blank one)")

    requests = None
    if argv[0] == "-":
        # PowerShell 5.1 may put a UTF-8 BOM in front of what it pipes in: drop it.
        requests = [line.lstrip("\ufeff").rstrip("\r\n") for line in sys.stdin if line.strip("\ufeff \t\r\n")]
        if not requests:
            return usage("no request lines on stdin")
    elif argv[0] != "--raw":
        try:
            args = parse_args(argv[1:])
        except ValueError as e:
            return usage(str(e))

    port = port or config_port()
    if not port:
        return usage("no port: pass --port N or create %AppData%\\JASS\\control.json with {\"port\": 7788}")
    try:
        ch = Channel(port)
    except OSError as e:
        print(f"cannot connect to 127.0.0.1:{port} - is JASS running with control.json? ({e})", file=sys.stderr)
        return 2

    replies = []
    try:
        if argv[0] == "--raw":
            raw = " ".join(argv[1:])
            try:
                t = timeout_for(json.loads(raw).get("args", {}))
            except (ValueError, AttributeError):
                t = BASE_TIMEOUT_S
            replies.append(ch.send_line(raw, t))
        elif requests is not None:
            for line in requests:
                try:
                    t = timeout_for(json.loads(line).get("args", {}))
                except (ValueError, AttributeError):
                    t = BASE_TIMEOUT_S
                replies.append(ch.send_line(line, t))
        else:
            replies.append(ch.call(argv[0], args))
    except (ValueError, ConnectionError, OSError) as e:
        for r in replies:
            print(json.dumps(r, indent=2, ensure_ascii=False))
        print(f"error: {e}", file=sys.stderr)
        return 2
    finally:
        ch.close()

    all_ok = True
    for r in replies:
        print(json.dumps(r, indent=2, ensure_ascii=False))
        all_ok = all_ok and bool(r.get("ok"))
    return 0 if all_ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
