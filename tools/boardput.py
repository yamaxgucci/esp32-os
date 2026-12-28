#!/usr/bin/env python3
"""
Put a file on a running board, over the console it is already talking on.

The card comes out, goes into a laptop, comes back: that is thirty seconds of a
person's attention per attempt, and an attempt is how a driver gets debugged.
The board already has a way in - the shell's `recv <file>`, which reads hex and
needs no protocol at either end - so this drives it.

    python tools/boardput.py -p COM4 build/apps/REMDISP.SYS a:\\remdisp.sys

A file over 16 KB goes the fast way, by itself: FASTPUT.AXE on the board takes the
cable from the console, raises it to 921600 and reads raw blocks with a checksum -
166 KB in 2.7 s on the S3-CAM (28 Dec 2026), where the hex took nine minutes.  The
first time it is put on the board too, from build/apps (`argon apps` builds it; it
has to be for this board's chip), which takes 40 s once.  It needs an OS with ABI
0.82; on an older one, and with --slow, everything goes as hex, 0.3 KB/s.

One upload at a time to one port, and no other program on that port meanwhile.

Nothing here resets the board.  What is running keeps running, which is the
point: this is for replacing a driver and rebooting once, not for a harness.
"""
import argparse
import http.client
import os
import re
import struct
import sys
import time
import uuid

try:
    import serial
except ImportError:
    sys.exit("boardput: pyserial is missing.  Run this with the IDF python "
             "(argon env), which has it because esptool needs it.")

# Shorter than the console's queue of key events, which holds 64
# (AG_CON_EVENT_QUEUE in console.c): a line goes out in one write, and while
# recv is busy writing the flash nobody takes keys, so what is over the queue is
# gone without a word.  24 bytes are 48 characters of hex and the end of line.
#
# It was 96, chosen for the line editor's limit (AG_LINE_MAX, 256): 194
# characters at once.  On the CYD, 27 Dec 2026, a file of 63080 bytes then
# arrived as 63074, 63069 and 63069 in three attempts; in lines of 24 it arrived
# whole the first time.
PER_LINE = 24


def drain(ser, seconds=0.3):
    end = time.time() + seconds
    out = bytearray()
    while time.time() < end:
        chunk = ser.read(4096)
        if chunk:
            out += chunk
            end = time.time() + seconds
    return bytes(out)


def over_http(host, port, name, data):
    """
    POST the file to HTTPD.AXE running on the board with /w.

    This exists because the obvious direction does not work: `wget` on the
    board fetching from a server on the laptop is an *inbound* connection to
    the laptop, and Windows Firewall refuses those by default - `no answer`,
    with nothing wrong at either end.  Opening a port needs an administrator,
    which is somebody's attention every time the machine changes.  Turning the
    transfer around costs nothing: the board listens, the laptop connects out,
    and no firewall anywhere has an opinion about that.
    """
    boundary = uuid.uuid4().hex
    head = ("--%s\r\n"
            "Content-Disposition: form-data; name=\"f\"; filename=\"%s\"\r\n"
            "Content-Type: application/octet-stream\r\n\r\n"
            % (boundary, name)).encode()
    tail = ("\r\n--%s--\r\n" % boundary).encode()

    conn = http.client.HTTPConnection(host, port, timeout=120)
    t0 = time.time()
    conn.request("POST", "/", body=head + data + tail, headers={
        "Content-Type": "multipart/form-data; boundary=" + boundary,
        "Content-Length": str(len(head) + len(data) + len(tail)),
    })
    resp = conn.getresponse()
    resp.read()
    conn.close()
    el = time.time() - t0
    print("boardput: %d -> %s in %.1f s (%.0f KB/s)"
          % (resp.status, name, el, len(data) / el / 1024.0 if el else 0))
    return 0 if resp.status in (200, 201, 303) else 1


def quiet_port(port, baud, xonxoff):
    """Open without touching DTR/RTS: see over_serial for why."""
    ser = serial.Serial()
    ser.port = port
    ser.baudrate = baud
    ser.timeout = 0.05
    ser.xonxoff = xonxoff
    ser.dtr = False
    ser.rts = False
    ser.open()
    return ser


def wait_for(ser, what, seconds):
    end, got = time.time() + seconds, b""
    while time.time() < end:
        got += ser.read(4096)
        if any(w in got for w in what):
            break
    return got


def fast_once(port, baud, helper, dst, data, speed):
    """1 it is there and whole, 0 no such helper on the board, -1 it did not work out."""
    ser = quiet_port(port, baud, False)
    try:
        ser.write(b"END\r\n")              # a recv left over from before
        drain(ser, 0.4)
        ser.write(("run %s %s %d %d\r" % (helper, dst, len(data), speed)).encode())
        got = wait_for(ser, (b"fastput: ready", b"fastput: cannot", b"not found",
                             b"failed", b"cannot"), 8)
        if b"fastput: cannot" in got:
            sys.exit("boardput: the board cannot write %s" % dst)
        if b"fastput: ready" not in got:
            return 0
        time.sleep(0.7)                    # it takes the cable 0.4 s after saying so
        ser.baudrate = speed
        time.sleep(0.1)
        ser.reset_input_buffer()
        at = again = 0
        t0 = time.time()
        while at < len(data) and again < 8:
            block = data[at:at + 1024]
            total = 2166136261
            for c in block:
                total = ((total ^ c) * 16777619) & 0xffffffff
            ser.write(block + struct.pack("<I", total))
            end, say = time.time() + 5, b""
            while not say and time.time() < end:
                say = ser.read(1)
            if say == b"K":
                at += len(block)
                again = 0
            elif say == b"E":
                break
            else:
                again += 1
                time.sleep(0.1)
        took = time.time() - t0
        ser.baudrate = baud
        got = wait_for(ser, (b"fastput: whole %d" % len(data), b"fastput: FAILED"),
                       6 if at == len(data) else 40)
        if b"fastput: whole %d" % len(data) in got:
            print("boardput: %d bytes written in %.1f s" % (len(data), took))
            return 1
        print("boardput: the fast way stopped at %d of %d" % (at, len(data)))
        return -1
    finally:
        ser.close()


def over_fast(port, baud, dst, data):
    """True when the file is there; False: go the slow way."""
    here = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                        "build", "apps", "FASTPUT.AXE")
    drives = [dst[0].lower() + ":"] if dst[1:2] == ":" else []
    drives += [d for d in ("a:", "c:") if d not in drives]
    for d in drives:
        for speed in (921600, 115200):
            r = fast_once(port, baud, d + "\\fastput.axe", dst, data, speed)
            if r > 0:
                return True
            if r == 0:
                break
        else:
            return False
    if not os.path.exists(here):
        print("boardput: no FASTPUT.AXE on the board nor in build/apps "
              "(`argon apps` builds it) - as hex, 0.3 KB/s")
        return False
    print("boardput: putting FASTPUT.AXE on the board first, once")
    with open(here, "rb") as f:
        helper = f.read()
    if not over_serial(port, baud, drives[0] + "\\fastput.axe", helper):
        return False
    return fast_once(port, baud, drives[0] + "\\fastput.axe", dst, data, 921600) > 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("-p", "--port", help="serial port, for the hex path")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--http", metavar="HOST",
                    help="the board's address, with `httpd <port> <dir> /w` "
                         "running on it.  Two hundred times faster than the "
                         "console and the only way that scales to a megabyte")
    ap.add_argument("--http-port", type=int, default=80)
    ap.add_argument("--slow", action="store_true",
                    help="as hex through `recv`, whatever the size")
    ap.add_argument("src", help="file on this machine")
    ap.add_argument("dst", nargs="?",
                    help="path on the board, e.g. a:\\remdisp.sys "
                         "(serial); over http the name only, and the "
                         "directory is httpd's own")
    args = ap.parse_args()

    with open(args.src, "rb") as f:
        data = f.read()

    if args.http:
        name = os.path.basename(args.dst or args.src)
        print("boardput: %s -> %s:%d as %s, %d bytes"
              % (args.src, args.http, args.http_port, name, len(data)))
        sys.exit(over_http(args.http, args.http_port, name, data))

    if not args.port or not args.dst:
        sys.exit("boardput: need -p PORT and a destination, or --http HOST")
    print("boardput: %s -> %s, %d bytes" % (args.src, args.dst, len(data)))

    if len(data) > 16 * 1024 and not args.slow:
        if over_fast(args.port, args.baud, args.dst, data):
            return

    #
    # And try again if it came up short.
    #
    # A byte goes missing every few thousand on this path - once in 6208 on
    # the CYD, twice in 24336 on the S3 - and no amount of pacing has made it
    # never happen, because the console was not built to be a file transport
    # and its input buffer is small.  What matters is that a short transfer is
    # now *known* to be short: recv rewrites the file from the start, so a
    # second attempt costs twenty seconds and leaves either a whole file or an
    # error.  Silently almost-right is the one outcome not on offer.
    #
    for attempt in range(3):
        if attempt:
            print("boardput: attempt %d" % (attempt + 1))
        if over_serial(args.port, args.baud, args.dst, data):
            return
    sys.exit("boardput: three attempts, none of them whole")


def over_serial(port, baud, dst, data):
    # No DTR/RTS handling at all: touching either resets the chip through the
    # auto-reset circuit, and the whole point is to leave the board running.
    #
    # Opened without touching DTR or RTS, because those two lines are wired to
    # EN and IO0 on every one of these boards - the auto-reset circuit the
    # flasher uses.  A library that asserts them at open pulses EN, so simply
    # *uploading a file* restarted whatever the board was running: a driver
    # replaced under a game killed the game, and the run had to start again.
    # They have to be off before the handle exists, not cleared after it, which
    # is too late; pyserial does that if they are set before open().
    #
    ser = quiet_port(port, baud, True)
    try:
        #
        # END first, in case the last run of this was interrupted.  A `recv`
        # that never finished is still sitting there reading lines as hex, and
        # the next attempt's "recv a:\..." goes into the file as data and comes
        # back as `not hex: 'r'` - which reads like a bug in this tool and is
        # not one.  At a prompt END is merely an unknown command.
        #
        ser.write(b"END\r\n")
        drain(ser, 0.4)
        ser.write(b"\r\n")
        drain(ser, 0.4)

        ser.write(("recv %s\r\n" % dst).encode())
        reply = drain(ser, 1.0)
        if b"send hex" not in reply:
            sys.exit("boardput: the board did not start recv:\n%s"
                     % reply.decode("latin-1")[-400:])

        # A short read timeout, because it is also the quiet gap that paces the
        # loop: too long and every line pays it, too short and the echo's own
        # stutter looks like the end of it.
        ser.timeout = 0.01
        sent = 0
        t0 = time.time()
        for i in range(0, len(data), PER_LINE):
            ser.write((data[i:i + PER_LINE].hex() + "\r\n").encode())
            #
            # Wait for the echo of that line before sending the next, and let
            # the echo be the only clock.
            #
            # Two wrong versions came before this one and each was wrong in an
            # interesting way.  The first slept twenty milliseconds after every
            # line: correct, and a quarter of an hour for a megabyte, with the
            # processor idle throughout - the sleep restarted whenever a byte
            # arrived, which for an echoing console is always.  The second
            # dropped the wait entirely, on the theory that XON/XOFF would hold
            # the sender back.  It does not: 24336 bytes went out and 8997
            # arrived, ending in `odd number of hex digits`, because the board
            # simply lost what it had no room for and said nothing.
            #
            # A silent partial write is the worst of the three outcomes - an
            # image that is half itself will load and then fail somewhere with
            # no hint of why - so pacing here is correctness and not politeness.
            # The console echoes what it has taken, so the echo is the board
            # saying "next": exactly as fast as it can go and no faster.
            #
            # Not "wait for a newline": this console is a screen, not a
            # teletype, and what comes back is cursor motion - `ESC [ 25 ; 1 H`
            # where a terminal would have put a line feed.  A version that
            # waited for '\n' waited for ever with the echo arriving the whole
            # time.  So the criterion is the echo going quiet, which needs no
            # agreement about what the bytes mean.
            # Quiet alone is not enough, and the CYD proved it: its console
            # stutters mid-line often enough that a gap in the echo was read as
            # the end of it, and 6208 bytes arrived as 6143.  So the echo has to
            # be at least as long as what was typed - a console echoes what it
            # takes, character for character, plus whatever cursor motion it
            # needs - and only then does quiet mean finished.
            want = len(data[i:i + PER_LINE]) * 2 + 2
            got = 0
            deadline = time.time() + 5.0
            while time.time() < deadline:
                chunk = ser.read(4096)
                if chunk:
                    got += len(chunk)
                elif got >= want:
                    break
            if got == 0:
                sys.exit("boardput: no echo after %d bytes - the board stopped "
                         "reading" % sent)
            sent += min(PER_LINE, len(data) - i)
            if (i // PER_LINE) % 512 == 0: # every 12 KB
                el = time.time() - t0
                rate = sent / el / 1024.0 if el > 0 else 0
                print("  %d/%d bytes, %.1f KB/s" % (sent, len(data), rate),
                      flush=True)

        ser.write(b"END\r\n")
        tail = drain(ser, 2.0).decode("latin-1")

        #
        # Check the count the board reports, and fail on a mismatch.
        #
        # The failure mode of this whole path is a file that is *almost* right:
        # an .AXE short by sixty bytes loads, runs, and dies somewhere with no
        # hint that the image was not the one that was built.  The board already
        # says how many bytes it wrote; not looking at it was how two corrupted
        # transfers got as far as being debugged as driver bugs.
        #
        m = re.search(r"(\d+) bytes written", re.sub(r"\x1b\[[0-9;]*[A-Za-z]",
                                                     "", tail))
        if m is None:
            sys.exit("boardput: the board never said how much it wrote:\n%s"
                     % tail[-300:])
        wrote = int(m.group(1))
        if wrote != len(data):
            print("boardput: %d bytes of %d arrived" % (wrote, len(data)))
            return False
        print("boardput: %d bytes written" % wrote)
        return True
    finally:
        ser.close()


if __name__ == "__main__":
    main()
