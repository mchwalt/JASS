r"""Play notes, chords and short phrases on a running JASS standalone over its control channel.

    python -I tools/control/jass_play.py C3:4                       # one note, four beats
    python -I tools/control/jass_play.py C3+E3+G3:4                 # a chord
    python -I tools/control/jass_play.py C4 E4 G4 E4 F4 A4 G4:2 R C4:3 --bpm 133

A token is a note, a chord (notes joined by +) or a rest (R or -), optionally followed by
:beats (default 1, fractions allowed: E4:0.5). A note is a name with octave - C4 is middle C,
MIDI 60, as everywhere in JASS; sharps #, flats b (F#3, Bb2) - or a MIDI number 0..127.

Options: --bpm N (120), --velocity N (1..127, 100), --gate F (share of each step that sounds,
0 < F <= 1, 0.9), --tail S (seconds to let the last notes ring out, 1.0), --port N (overrides
control.json). Everything goes over one connection, so held notes survive until released.

Playing needs no session, but this tool wraps one around the phrase (session.begin ... end) so
the player's sound is guaranteed back afterwards; when a session is already open it plays inside
it and leaves it open. Timing comes from this script's sleep calls, not from the audio clock -
fine for listening, not for measuring (use render for that).
Exit code 0 when every reply is ok, 1 when JASS refused a command, 2 on usage or connection errors.
"""
import os
import re
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)   # python -I does not put the script's folder on sys.path

import jass_ctl   # noqa: E402  - port rules and line protocol: one source

PITCH_CLASS = {"C": 0, "D": 2, "E": 4, "F": 5, "G": 7, "A": 9, "B": 11}
NOTE_RE = re.compile(r"^([A-Ga-g])([#b]*)(-?\d+)$")


class Refused(Exception):
    pass


def parse_note(text):
    if text.isdigit():
        n = int(text)
    else:
        m = NOTE_RE.match(text)
        if not m:
            raise ValueError(f"not a note: {text!r} (examples: C4, F#3, Bb2, 60)")
        letter, accidentals, octave = m.groups()
        n = (int(octave) + 1) * 12 + PITCH_CLASS[letter.upper()]
        n += accidentals.count("#") - accidentals.count("b")
    if not 0 <= n <= 127:
        raise ValueError(f"{text!r} is MIDI {n}, outside 0..127")
    return n


def parse_token(token):
    """'C4+E4:2' -> ([60, 64], 2.0); 'R:1' -> ([], 1.0)."""
    body, sep, beats_text = token.partition(":")
    beats = 1.0
    if sep:
        try:
            beats = float(beats_text)
        except ValueError:
            raise ValueError(f"{token!r}: beats must be a number") from None
        if not beats > 0:
            raise ValueError(f"{token!r}: beats must be above 0")
    if body in ("R", "r", "-"):
        return [], beats
    return [parse_note(part) for part in body.split("+") if part], beats


def parse_argv(argv):
    opts = {"bpm": 120.0, "velocity": 100, "gate": 0.9, "tail": 1.0, "port": None}
    tokens = []
    i = 0
    while i < len(argv):
        a = argv[i]
        if a.startswith("--"):
            key = a[2:]
            if key not in opts or i + 1 >= len(argv):
                raise ValueError(f"unknown option or missing value: {a}")
            value = argv[i + 1]
            try:
                opts[key] = int(value) if key in ("velocity", "port") else float(value)
            except ValueError:
                raise ValueError(f"{a} {value!r}: not a number") from None
            i += 2
        else:
            tokens.append(parse_token(a))
            i += 1
    if not tokens:
        raise ValueError("nothing to play")
    if not opts["bpm"] > 0:
        raise ValueError("--bpm must be above 0")
    if not 1 <= opts["velocity"] <= 127:
        raise ValueError("--velocity must be 1..127")
    if not 0 < opts["gate"] <= 1:
        raise ValueError("--gate must be above 0 and at most 1")
    if not opts["tail"] >= 0:
        raise ValueError("--tail must be 0 or more")
    if opts["port"] is not None and jass_ctl.valid_port(opts["port"]) is None:
        raise ValueError("--port must be 1..65535")
    return tokens, opts


def call(ch, cmd, args=None):
    reply = ch.call(cmd, args)
    if not reply.get("ok"):
        raise Refused(f"{cmd}: {reply.get('error', reply)}")
    return reply.get("result")


def play(ch, tokens, opts):
    beat_s = 60.0 / opts["bpm"]
    for notes, beats in tokens:
        step_s = beats * beat_s
        if not notes:
            time.sleep(step_s)
            continue
        on_s = step_s * opts["gate"]
        for n in notes:
            call(ch, "note.on", {"note": n, "velocity": opts["velocity"]})
        time.sleep(on_s)
        for n in notes:
            call(ch, "note.off", {"note": n})
        time.sleep(step_s - on_s)
    time.sleep(opts["tail"])


def main(argv):
    if not argv or argv[0] in ("-h", "--help"):
        print(__doc__)
        return 2
    try:
        tokens, opts = parse_argv(argv)
    except ValueError as e:
        print(f"jass_play: {e}", file=sys.stderr)
        return 2
    port = opts["port"] or jass_ctl.config_port()
    if not port:
        print("jass_play: no port - pass --port N or create %AppData%\\JASS\\control.json", file=sys.stderr)
        return 2
    try:
        ch = jass_ctl.Channel(port)
    except OSError as e:
        print(f"cannot connect to 127.0.0.1:{port} - is JASS running with control.json? ({e})", file=sys.stderr)
        return 2

    own_session = False
    code = 0
    try:
        own_session = not call(ch, "session.status")["active"]
        if own_session:
            call(ch, "session.begin")
        play(ch, tokens, opts)
    except Refused as e:
        print(f"JASS refused {e}", file=sys.stderr)
        code = 1
    except (ValueError, ConnectionError, OSError) as e:
        print(f"error: {e}", file=sys.stderr)
        code = 2
    except KeyboardInterrupt:
        code = 1
    finally:
        try:
            ch.call("notes.off")             # never leave one of our notes hanging
            if own_session:
                ch.call("session.end")
        except (ValueError, ConnectionError, OSError):
            pass                             # JASS releases a closed connection's notes itself
        ch.close()
    return code


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
