"""MIDI monitor for measuring a controller (Windows, standard library only).

Opens every MIDI input whose name contains --match (default: all), prints each message with
its port and a decoded form, and appends it to a log file. The ports are multi-client on
Windows 10/11, so JASS may stay open. Stop with Ctrl+C.

    python tools/midi_monitor.py --list
    python tools/midi_monitor.py --match MPK --log mpk.txt

Written for the controller profiles (Epic 22): turn each knob once, press each pad / button,
note which program the device is in; the log is the measured mapping.
"""

import argparse
import ctypes
import ctypes.wintypes as wt
import queue
import sys
import time

winmm = ctypes.WinDLL("winmm")

MAXPNAMELEN = 32
CALLBACK_FUNCTION = 0x00030000
MIM_DATA, MIM_LONGDATA = 0x3C3, 0x3C4
SYSEX_BUF = 4096


class MIDIINCAPSW(ctypes.Structure):
    _fields_ = [("wMid", wt.WORD), ("wPid", wt.WORD), ("vDriverVersion", wt.UINT),
                ("szPname", wt.WCHAR * MAXPNAMELEN), ("dwSupport", wt.DWORD)]


class MIDIHDR(ctypes.Structure):
    pass


MIDIHDR._fields_ = [("lpData", ctypes.c_void_p), ("dwBufferLength", wt.DWORD),
                    ("dwBytesRecorded", wt.DWORD), ("dwUser", ctypes.c_size_t),
                    ("dwFlags", wt.DWORD), ("lpNext", ctypes.POINTER(MIDIHDR)),
                    ("reserved", ctypes.c_size_t), ("dwOffset", wt.DWORD),
                    ("dwReserved", ctypes.c_size_t * 8)]

MidiInProc = ctypes.WINFUNCTYPE(None, wt.HANDLE, wt.UINT, ctypes.c_size_t, ctypes.c_size_t, ctypes.c_size_t)

winmm.midiInOpen.argtypes = [ctypes.POINTER(wt.HANDLE), wt.UINT, MidiInProc, ctypes.c_size_t, wt.DWORD]
winmm.midiInPrepareHeader.argtypes = [wt.HANDLE, ctypes.POINTER(MIDIHDR), wt.UINT]
winmm.midiInUnprepareHeader.argtypes = [wt.HANDLE, ctypes.POINTER(MIDIHDR), wt.UINT]
winmm.midiInAddBuffer.argtypes = [wt.HANDLE, ctypes.POINTER(MIDIHDR), wt.UINT]
winmm.midiInStart.argtypes = winmm.midiInStop.argtypes = winmm.midiInReset.argtypes = winmm.midiInClose.argtypes = [wt.HANDLE]
winmm.midiInGetDevCapsW.argtypes = [ctypes.c_size_t, ctypes.POINTER(MIDIINCAPSW), wt.UINT]

NOTE_NAMES = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"]


def note_name(n):
    return f"{NOTE_NAMES[n % 12]}{n // 12 - 1}"   # 60 = C4, as in JASS


def decode(data):
    s = data[0]
    kind, ch = s & 0xF0, (s & 0x0F) + 1
    if s == 0xF0:
        return "SysEx " + " ".join(f"{b:02X}" for b in data)
    if kind == 0x90 and len(data) > 2 and data[2] > 0:
        return f"ch {ch:2d}  Note On   {data[1]:3d} ({note_name(data[1])}) vel {data[2]}"
    if kind in (0x80, 0x90) and len(data) > 2:
        return f"ch {ch:2d}  Note Off  {data[1]:3d} ({note_name(data[1])})"
    if kind == 0xA0:
        return f"ch {ch:2d}  Poly AT   {data[1]:3d} = {data[2]}"
    if kind == 0xB0:
        return f"ch {ch:2d}  CC {data[1]:3d} = {data[2]:3d}"
    if kind == 0xC0:
        return f"ch {ch:2d}  Program   {data[1]}"
    if kind == 0xD0:
        return f"ch {ch:2d}  Chan AT   {data[1]}"
    if kind == 0xE0:
        v = data[1] | (data[2] << 7)
        return f"ch {ch:2d}  Bend      {v - 8192:+d}"
    if s == 0xF8:
        return "Clock"
    if s in (0xFA, 0xFB, 0xFC):
        return {0xFA: "Start", 0xFB: "Continue", 0xFC: "Stop"}[s]
    return " ".join(f"{b:02X}" for b in data)


def msg_len(status):
    if status < 0xF0:
        return 2 if (status & 0xF0) in (0xC0, 0xD0) else 3
    return {0xF1: 2, 0xF2: 3, 0xF3: 2}.get(status, 1)


def list_inputs():
    out = []
    for i in range(winmm.midiInGetNumDevs()):
        caps = MIDIINCAPSW()
        if winmm.midiInGetDevCapsW(i, ctypes.byref(caps), ctypes.sizeof(caps)) == 0:
            out.append((i, caps.szPname))
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--list", action="store_true", help="list the MIDI inputs and exit")
    ap.add_argument("--match", default="", help="open only inputs whose name contains this (case ignored)")
    ap.add_argument("--log", default="midi_monitor.log", help="file the messages are appended to")
    ap.add_argument("--clock", action="store_true", help="also show MIDI clock / active sensing")
    a = ap.parse_args()

    inputs = list_inputs()
    if a.list or not inputs:
        for i, name in inputs:
            print(f"{i}: {name}")
        if not inputs:
            print("no MIDI inputs")
        return

    events = queue.Queue()
    names = {}

    @MidiInProc
    def on_midi(handle, msg, inst, p1, p2):   # system thread: queue only
        if msg == MIM_DATA:
            events.put((inst, p1 & 0xFFFFFFFF, None))
        elif msg == MIM_LONGDATA:
            hdr = ctypes.cast(p1, ctypes.POINTER(MIDIHDR)).contents
            data = ctypes.string_at(hdr.lpData, hdr.dwBytesRecorded) if hdr.dwBytesRecorded else b""
            events.put((inst, None, (data, p1)))

    opened = []   # (handle, headers, buffers)
    for i, name in inputs:
        if a.match.lower() not in name.lower():
            continue
        h = wt.HANDLE()
        if winmm.midiInOpen(ctypes.byref(h), i, on_midi, i, CALLBACK_FUNCTION) != 0:
            print(f"cannot open {i}: {name} (in use exclusively?)")
            continue
        hdrs, bufs = [], []
        for _ in range(4):   # SysEx buffers
            buf = ctypes.create_string_buffer(SYSEX_BUF)
            hdr = MIDIHDR()
            hdr.lpData = ctypes.cast(buf, ctypes.c_void_p)
            hdr.dwBufferLength = SYSEX_BUF
            winmm.midiInPrepareHeader(h, ctypes.byref(hdr), ctypes.sizeof(hdr))
            winmm.midiInAddBuffer(h, ctypes.byref(hdr), ctypes.sizeof(hdr))
            hdrs.append(hdr)
            bufs.append(buf)
        winmm.midiInStart(h)
        names[i] = name
        opened.append((h, hdrs, bufs))
        print(f"listening: {i}: {name}")
    if not opened:
        print(f"no input matches '{a.match}'; --list shows them")
        return

    print(f"logging to {a.log} - Ctrl+C to stop")
    t0 = time.perf_counter()
    with open(a.log, "a", encoding="utf-8") as log:
        log.write(f"--- {time.strftime('%Y-%m-%d %H:%M:%S')}  match='{a.match}'\n")
        try:
            while True:
                try:
                    inst, short, long_ = events.get(timeout=0.2)
                except queue.Empty:
                    continue
                if short is not None:
                    status = short & 0xFF
                    if not a.clock and status in (0xF8, 0xFE):
                        continue
                    data = [status, (short >> 8) & 0x7F, (short >> 16) & 0x7F][:msg_len(status)]
                    text = decode(data)
                else:
                    data, hdr_ptr = long_
                    text = decode(list(data)) if data else ""
                    for h, hdrs, _ in opened:   # hand the buffer back
                        for hdr in hdrs:
                            if ctypes.addressof(hdr) == hdr_ptr:
                                winmm.midiInAddBuffer(h, ctypes.byref(hdr), ctypes.sizeof(hdr))
                    if not text:
                        continue
                line = f"{time.perf_counter() - t0:8.3f}  {names.get(inst, inst)!s:28.28}  {text}"
                print(line)
                log.write(line + "\n")
                log.flush()
        except KeyboardInterrupt:
            pass
        finally:
            for h, hdrs, _ in opened:
                winmm.midiInStop(h)
                winmm.midiInReset(h)
                for hdr in hdrs:
                    winmm.midiInUnprepareHeader(h, ctypes.byref(hdr), ctypes.sizeof(hdr))
                winmm.midiInClose(h)


if __name__ == "__main__":
    sys.exit(main())
