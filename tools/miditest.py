#!/usr/bin/env python3
"""ArgonOS - a musical keyboard, end to end, against a guest in QEMU.

This is the keyboard: it connects to MIDIVIRT.SYS and sends MIDI, and then
reads the guest's console to see what /dev/midi made of it - first with
`midi listen`, then under DX7, SYNTH, GRAIN, MORPH and PIANO, each started with no switch
that names a keyboard, because that is how somebody will start them.

    python tools/miditest.py        against a guest already running
    .\\argon.cmd miditest            boots one, runs this, stops it

QEMU has neither USB host nor Bluetooth, so the drivers below /dev/midi are
not here: host-tests/test_midi.c and test_usbmidi.c hold those.

Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
"""

import argparse
import socket
import sys
import time

from kvmtest import RESULTS, Console, note

ALT = "\x1b%d"


def keyboard(host, port, seconds=15):
    """QEMU answers for the guest before the guest does, so a connection alone
    proves nothing: what came out of it is what is checked."""
    end = time.time() + seconds
    while True:
        try:
            s = socket.create_connection((host, port), 2.0)
            s.settimeout(0.5)
            return s
        except OSError:
            if time.time() > end:
                raise
            time.sleep(0.3)


def seen(con, text, name, seconds=8):
    ok = con.wait(text, seconds)
    return note(ok, name, "" if ok else "no %r; the console: %s" % (text, con.tail(900)))


def slot(con, n):
    """To slot n's shell; keys typed before the switch go to the old one."""
    con.buf = b""
    con.send(ALT % n)
    con.wait("(%d) " % n, 15)
    con.wait("~never~", 1.0)


def ask(con, line, text, seconds=20):
    """`line` until its answer has `text`: the emulator is in no hurry."""
    end = time.time() + seconds
    while True:
        con.buf = b""
        con.send(line)
        con.wait("/dev/midi: open", 4)
        con.wait("~never~", 0.5)
        got = con.tail(3000)
        if text in got or time.time() > end:
            return got


def listen(con, host, port):
    con.buf = b""
    con.send("midi listen 12")
    if not seen(con, "listening for 12", "midi listen opens /dev/midi"):
        return
    kb = keyboard(host, port)
    time.sleep(1.0)
    kb.sendall(bytes([0x90, 60, 100]))
    seen(con, "note on    60 C 4  velocity 100", "a note arrives with its velocity")
    kb.sendall(bytes([60, 0]))
    seen(con, "note off   60 C 4", "running status; velocity 0 is a release")
    kb.sendall(bytes([0xF0, 0x7E, 1, 2, 3, 0xF7, 0x95]))
    time.sleep(0.3)
    kb.sendall(bytes([0xF8, 61]))
    time.sleep(0.3)
    kb.sendall(bytes([99]))
    seen(con, "ch  6  note on    61 C#4  velocity 99",
         "SysEx skipped, a note cut in three by the network and a clock is whole")
    kb.sendall(bytes([0xB0, 64, 127, 0xE0, 0, 0x40, 0x85, 61, 0]))
    seen(con, "controller 64 = 127", "the pedal")
    seen(con, "bend 0", "the bend wheel in its middle")
    seen(con, "6 events", "and nothing beside them", 30)
    kb.close()


def program(con, host, port, line, name, probe):
    """`line` in slot 1, `midi` asked from slot 2 while it runs."""
    slot(con, 1)
    for _ in range(3):          # a slow switch takes the line half typed
        con.buf = b""
        con.send(line)
        if con.wait("(loading)", 12):
            break
    slot(con, 2)
    text = ask(con, "midi", "open 1 times", 40)
    ok = "open 1 times" in text
    note(ok, name + " opens the keyboard by itself", "" if ok else text[-900:])
    if not ok:
        slot(con, 1)
        print("slot 1 shows: " + con.tail(1200))
        return
    kb = keyboard(host, port)
    time.sleep(1.0)
    kb.sendall(bytes([0x90, 60, 100, 64, 100]))
    if probe:
        got, end = b"", time.time() + 5
        while time.time() < end and got.count(b"\xf7") < 2:
            try:
                got += kb.recv(64)
            except socket.timeout:
                pass
        note(got == bytes([0xF0, 0x7D, 60, 0xF7, 0xF0, 0x7D, 64, 0xF7]),
             name + " says it has taken both notes", got.hex())
    text = ask(con, "midi", "2 notes held")
    ok = "open 1 times" in text and "2 notes held" in text and "thrown away" not in text
    note(ok, name + " holds them, none lost", "" if ok else text[-900:])
    kb.sendall(bytes([0x80, 60, 0, 64, 0]))
    text = ask(con, "midi", "0 notes held")
    ok = "0 notes held" in text
    note(ok, name + " lets them go", "" if ok else text[-900:])
    if name == "PIANO":
        con.send(ALT % 1)
        time.sleep(1.5)
        con.buf = b""
        kb.sendall(bytes([0xC0, 1]))
        seen(con, "now piano 1", "a program change has another piano sound", 15)
    kb.close()
    for _ in range(3):          # nor does an Esc wait for a slow switch
        con.send(ALT % 1)
        time.sleep(1.5)
        con.s.sendall(b"\x1b")
        time.sleep(1.5)
        slot(con, 2)
        text = ask(con, "midi", "open 0 times", 8)
        if "open 0 times" in text:
            break
    ok = "open 0 times" in text
    note(ok, name + " gives the device back when it ends", "" if ok else text[-900:])


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--midi", type=int, default=45559)
    ap.add_argument("--console", type=int, default=5556)
    ap.add_argument("--piano", action="store_true", help="only PIANO: it wants an emulator of its own, see miditest.ps1")
    args = ap.parse_args()

    con = Console(args.host, args.console)
    if not con.wait("Type 'help'", 60):
        note(False, "the guest boots", con.tail())
        return 1
    con.wait(r"C:\>", 10)

    text = ask(con, "midi", "no musical")
    note("no musical keyboard connected" in text, "with none, midi says so",
         "" if "no musical" in text else text[-500:])
    # SYNTH will not start on a machine with nowhere for sound to go.
    for drv in ("midivirt", "pcmvirt"):
        for _ in range(5):      # the card comes up when it comes up
            con.buf = b""
            con.send(r"drv install a:\%s.sys" % drv)
            if con.wait("autoload on boot", 25 if con.wait("sys/drv", 5) else 1):
                break
        seen(con, "autoload on boot", drv.upper() + ".SYS installs", 1)
    if args.piano:
        program(con, args.host, args.midi, r"run a:\piano.axe pcmnull log=60", "PIANO", False)
        return verdict()
    listen(con, args.host, args.midi)
    program(con, args.host, args.midi, r"run a:\dx7.axe pcmnull", "DX7", True)
    program(con, args.host, args.midi, r"run a:\synth.axe", "SYNTH", False)
    program(con, args.host, args.midi, r"run a:\grain.axe pcmnull", "GRAIN", False)
    program(con, args.host, args.midi, r"run a:\morph.axe pcmnull", "MORPH", False)
    return verdict()


def verdict():
    bad = [r for r in RESULTS if not r[0]]
    print("%d checks, %d failed" % (len(RESULTS), len(bad)))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
