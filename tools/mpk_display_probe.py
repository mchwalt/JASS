"""Probe the Akai MPK Mini IV's display from outside (Story 22.22 experiment).

Sends Akai's display SysEx (as the vendor's Cubase / FL Studio scripts do) to the MPK's DAW port:
take the screen (SetScreenOwner 0x1C, owner DAW), then three lines (SetDisplayString 0x10 +
SetDisplayRowFormat 0x14). Frame: F0 47 00 5D <cmd> <len MSB> <len LSB> <payload> F7.

    python tools/mpk_display_probe.py                 # list the MIDI outputs, then probe
    python tools/mpk_display_probe.py --release       # hand the screen back (owner INTERNAL)

Windows only (winmm through ctypes, no packages). Close JASS first: since Story 22.22 it holds the
MPK's DAW Port output while that port is enabled. The display only takes text in DAW mode.
"""
import argparse
import ctypes
import ctypes.wintypes as wt
import random
import sys
import time

winmm = ctypes.WinDLL("winmm")


class MIDIOUTCAPSW(ctypes.Structure):
    _fields_ = [("wMid", wt.WORD), ("wPid", wt.WORD), ("vDriverVersion", wt.UINT),
                ("szPname", wt.WCHAR * 32), ("wTechnology", wt.WORD), ("wVoices", wt.WORD),
                ("wNotes", wt.WORD), ("wChannelMask", wt.WORD), ("dwSupport", wt.DWORD)]


class MIDIHDR(ctypes.Structure):
    pass


MIDIHDR._fields_ = [("lpData", ctypes.c_void_p), ("dwBufferLength", wt.DWORD),
                    ("dwBytesRecorded", wt.DWORD), ("dwUser", ctypes.c_size_t),
                    ("dwFlags", wt.DWORD), ("lpNext", ctypes.POINTER(MIDIHDR)),
                    ("reserved", ctypes.c_size_t), ("dwOffset", wt.DWORD),
                    ("dwReserved", ctypes.c_size_t * 8)]

PID = 0x5D
SCREEN_ID = bytes(random.randint(0, 127) for _ in range(16))


def outputs():
    names = []
    for i in range(winmm.midiOutGetNumDevs()):
        caps = MIDIOUTCAPSW()
        winmm.midiOutGetDevCapsW(i, ctypes.byref(caps), ctypes.sizeof(caps))
        names.append(caps.szPname)
    return names


def sysex(handle, cmd, payload):
    data = bytes([0xF0, 0x47, 0x00, PID, cmd, (len(payload) >> 7) & 0x7F, len(payload) & 0x7F]) + payload + b"\xF7"
    buf = ctypes.create_string_buffer(data, len(data))
    hdr = MIDIHDR()
    hdr.lpData = ctypes.cast(buf, ctypes.c_void_p)
    hdr.dwBufferLength = hdr.dwBytesRecorded = len(data)
    winmm.midiOutPrepareHeader(handle, ctypes.byref(hdr), ctypes.sizeof(hdr))
    winmm.midiOutLongMsg(handle, ctypes.byref(hdr), ctypes.sizeof(hdr))
    while winmm.midiOutUnprepareHeader(handle, ctypes.byref(hdr), ctypes.sizeof(hdr)) == 65:  # still playing
        time.sleep(0.005)
    print("  sent", data.hex(" "))


def rgb565(rgb):
    return bytes([round(((rgb >> 16) & 0xFF) / 255 * 0x1F), round(((rgb >> 8) & 0xFF) / 255 * 0x3F),
                  round((rgb & 0xFF) / 255 * 0x1F)])


def line(handle, row, text, fg=0xFFFFFF, bg=0x000000):
    sysex(handle, 0x10, bytes([2, row]) + text.encode("ascii", "replace") + b"\x00")  # font Normal24
    sysex(handle, 0x14, bytes([2, row, 1]) + rgb565(fg) + rgb565(bg))                # centred


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default="MPK mini IV DAW", help="part of the output name (default: the DAW port)")
    ap.add_argument("--release", action="store_true", help="give the screen back to the MPK")
    ap.add_argument("--tag", default="", help="text for line 2 (default: the port's name)")
    ap.add_argument("--bottom", default="Bank 1/2", help="text for line 3")
    ap.add_argument("--wait", type=float, default=8.0, help="seconds to hold the port open")
    args = ap.parse_args()
    names = outputs()
    for i, n in enumerate(names):
        print(f"  out {i}: {n}")
    hits = [i for i, n in enumerate(names) if args.port.lower() in n.lower()]
    if not hits:
        sys.exit(f"no output contains '{args.port}'")
    handle = wt.HANDLE()
    if winmm.midiOutOpen(ctypes.byref(handle), hits[0], 0, 0, 0) != 0:
        sys.exit(f"cannot open '{names[hits[0]]}' (in use?)")
    print(f"opened: {names[hits[0]]}")
    try:
        if args.release:
            sysex(handle, 0x1C, bytes([0]) + SCREEN_ID)
            return
        tag = args.tag or names[hits[0]].replace("MPK mini IV ", "")[:12]
        sysex(handle, 0x1C, bytes([2]) + SCREEN_ID)   # owner DAW
        line(handle, 0, "JASS", bg=0x1E6EDC)
        line(handle, 1, tag)
        line(handle, 2, args.bottom)
        print(f"look at the display: JASS / {tag} / {args.bottom}")
        time.sleep(args.wait)
    finally:
        winmm.midiOutClose(handle)


if __name__ == "__main__":
    main()
