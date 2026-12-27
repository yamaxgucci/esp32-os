#!/usr/bin/env python3
"""lpac on this PC, the test eUICC at the other end of a cable.

    python tools/esim/bridge.py LINK [--lpac PATH] [--server NAME=HOST:PORT] -- LPAC ARGUMENTS

LINK is one of
    --exec EUCARD DIR     the card as a program here (tools/esim/eucard.c)
    --tcp HOST:PORT       the console of an emulator
    --serial COM16        the console of a board

With --tcp and --serial the program ESIM.AXE is started through the console
(--start says how, --start "" when it is running already) and takes the cable
over until this ends.

    bridge.py --serial COM16 -- chip info
    bridge.py --serial COM16 --server testsmdpplus1.example.com=127.0.0.1:8000 -- \\
              profile download -s testsmdpplus1.example.com -m TS48v3_SAIP2.1_NoBERTLV

lpac asks for APDUs and for HTTP on its stdout (its "stdio" drivers); this
answers.  HTTP goes ONLY to servers named with --server, and those only on this
machine or a private network: the card has test certificates, there is nothing
for it on an operator's server, and this must not knock there by accident.  The
connection is plain HTTP; the server is one's own osmo-smdpp --nossl.

Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
"""
import argparse, http.client, ipaddress, json, os, re, socket, struct, subprocess, sys, time

AID = "A0000005591010FFFFFFFF8900000100"
STATES = ["ready", "no IDENT.DAT", "IDENT.DAT is broken", "IDENT.DAT is not under the SGP.26 test root", "no random generator"]


def crc16(data):
    c = 0xFFFF
    for b in data:
        c ^= b << 8
        for _ in range(8):
            c = (c << 1 ^ 0x1021 if c & 0x8000 else c << 1) & 0xFFFF
    return c


class Link:
    """Bytes both ways.  read() returns what there is within the time."""

    def close(self): pass


class Tcp(Link):
    def __init__(self, where):
        host, port = where.rsplit(":", 1)
        self.s = socket.create_connection((host, int(port)), 5)

    def read(self, sec):
        self.s.settimeout(max(sec, .01))
        try: return self.s.recv(65536)
        except socket.timeout: return b""

    def write(self, b): self.s.sendall(b)
    def close(self): self.s.close()


class Serial(Link):
    def __init__(self, port, baud):
        import serial
        self.s = serial.Serial()
        self.s.port, self.s.baudrate, self.s.timeout = port, baud, .01
        self.s.dtr = self.s.rts = False # opening the port must not reset the board
        self.s.open()

    def read(self, sec):
        self.s.timeout = max(sec, .01)
        b = self.s.read(1)
        return b + self.s.read(self.s.in_waiting) if b else b

    def write(self, b): self.s.write(b)
    def close(self): self.s.close()


class Exec(Link):
    def __init__(self, exe, folder):
        import queue, threading
        self.p = subprocess.Popen([os.path.abspath(exe), folder], stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0)
        self.q = queue.Queue()

        def pump():
            while True:
                b = self.p.stdout.read(4096)
                self.q.put(b)
                if not b: return
        threading.Thread(target=pump, daemon=True).start()

    def read(self, sec):
        import queue
        try: return self.q.get(timeout=max(sec, .01))
        except queue.Empty: return b""

    def write(self, b): self.p.stdin.write(b)
    def close(self): self.p.stdin.close(); self.p.wait(5)


class CardError(Exception): pass


class Card:
    def __init__(self, link, wait=6):
        self.link, self.wait, self.seq, self.buf = link, wait, 0, b""
        self.apdus = self.again = 0
        self.times = [] # what each APDU took, wire and card

    def _frame(self, kind, seq, until):
        while True:
            at = self.buf.find(b"eu")
            if at < 0: self.buf = self.buf[-1:]
            else:
                self.buf = self.buf[at:]
                if len(self.buf) >= 6:
                    n = struct.unpack_from("<H", self.buf, 4)[0]
                    if n > 264: self.buf = self.buf[2:]; continue
                    if len(self.buf) >= n + 8:
                        body, crc = self.buf[2:6 + n], struct.unpack_from("<H", self.buf, 6 + n)[0]
                        if crc16(body) != crc: self.buf = self.buf[2:]; continue
                        self.buf = self.buf[8 + n:]
                        if body[0] == ord(kind.lower()) and body[1] == seq: return body[4:]
                        continue
            left = until - time.monotonic()
            if left <= 0: return None
            self.buf += self.link.read(min(left, .5))

    def ask(self, kind, payload=b"", wait=None, tries=10):
        """Asking again is free: the card repeats its answer and does nothing
        twice.  So a frame the line spoilt costs `wait` and not the download."""
        self.seq = self.seq % 255 + 1
        body = kind.encode() + bytes([self.seq]) + struct.pack("<H", len(payload)) + payload
        frame = b"eu" + body + struct.pack("<H", crc16(body))
        for i in range(tries):
            self.again += i > 0
            self.link.write(frame)
            got = self._frame(kind, self.seq, time.monotonic() + (wait or self.wait))
            if got is not None: return got
        raise CardError(f"no answer to {kind}")

    def start(self, command, sec=40):
        """Types the command and waits for the program to have the cable."""
        if command:
            self.link.read(.2)
            self.link.write(command.encode() + b"\r")
            # Not a frame before the program has the cable: until then they are
            # keys pressed, and one of them may be the key that ends it.
            said, end = b"", time.monotonic() + sec
            while b"the card's now" not in said and time.monotonic() < end:
                said += self.link.read(.2)
                if b"Bad command" in said or b"esim: the cable cannot" in said: raise CardError(said.decode("utf8", "replace")[-300:])
            if b"the card's now" not in said: raise CardError("the card program did not start: " + said.decode("utf8", "replace")[-300:])
            time.sleep(.3)
        for _ in range(60):
            try: return self.hello(self.wait / 6, 1)
            except CardError: pass
        raise CardError("the card program did not start")

    def hello(self, wait=None, tries=10):
        h = self.ask("H", wait=wait, tries=tries)
        self.state, self.eid = h[1], h[2:18].hex()
        return h

    def reset(self): self.ask("R")
    def quit(self): self.ask("Q", wait=self.wait / 2, tries=3)

    def apdu(self, command):
        self.apdus += 1
        t = time.monotonic()
        r = self.ask("A", command)
        self.times.append((time.monotonic() - t, command[:5].hex() + " -> %d" % len(r)))
        if len(r) < 2: raise CardError("the card is not ready")
        return r


def local(host):
    try: a = ipaddress.ip_address(socket.gethostbyname(host))
    except OSError: return False
    return a.is_loopback or a.is_private


class Net:
    def __init__(self, servers):
        self.at = {}
        for s in servers:
            name, where = s.split("=", 1)
            host, port = where.rsplit(":", 1)
            if not local(host): sys.exit(f"{host} is neither this machine nor a private network: refused")
            self.at[name.lower()] = (host, int(port))

    def post(self, url, body, headers):
        m = re.match(r"https?://([^/:]+)(?::\d+)?(/.*)$", url)
        if not m or m[1].lower() not in self.at:
            print(f"bridge: {url} is not a server given with --server: refused", file=sys.stderr)
            return 0, b""
        c = http.client.HTTPConnection(*self.at[m[1].lower()], timeout=30)
        c.request("POST", m[2], body, {**dict(h.split(": ", 1) for h in headers), "Host": m[1]})
        r = c.getresponse()
        got = r.status, r.read()
        c.close()
        return got


def run_lpac(card, net, lpac, args, log=None, mss=240):
    """Runs lpac once.  Returns (its last "lpa" payload, all it printed)."""
    env = {**os.environ, "LPAC_APDU": "stdio", "LPAC_HTTP": "stdio", "LPAC_CUSTOM_ES10X_MSS": str(mss)}
    p = subprocess.Popen([os.path.abspath(lpac), *args], stdin=subprocess.PIPE, stdout=subprocess.PIPE, env=env, text=True, encoding="utf-8")
    last, lines, channel = None, [], 0

    def answer(kind, payload):
        p.stdin.write(json.dumps({"type": kind, "payload": payload}) + "\n"); p.stdin.flush()

    for line in p.stdout:
        lines.append(line.rstrip())
        if log: log(line.rstrip())
        try: m = json.loads(line)
        except ValueError: continue
        kind, w = m.get("type"), m.get("payload") or {}
        if kind == "apdu":
            what, param, data = w["func"], bytes.fromhex(w.get("param") or ""), None
            code = 0
            if what == "connect": card.reset()
            elif what == "logic_channel_open":
                r = card.apdu(bytes.fromhex("0070000001"))
                code = -1
                if r[-2:] == b"\x90\x00":
                    channel = r[0]
                    r = card.apdu(bytes([channel, 0xA4, 4, 0, len(param)]) + param)
                    code = channel if r[-2] in (0x90, 0x61) else -1
            elif what == "logic_channel_close": card.apdu(bytes([0, 0x70, 0x80, param[0]]))
            elif what == "transmit": data = card.apdu(param).hex()
            answer("apdu", {"ecode": code, **({"data": data} if data is not None else {})})
        elif kind == "http":
            code, got = net.post(w["url"], bytes.fromhex(w["tx"]), w["headers"])
            answer("http", {"rcode": code, "rx": got.hex()})
        elif kind == "lpa": last = w
    p.wait()
    return last, lines


def find_lpac(given):
    for p in (given, os.environ.get("LPAC")):
        if p: return p
    import shutil
    return shutil.which("lpac") or sys.exit("where is lpac?  --lpac PATH, or LPAC in the environment")


def add_link(p):
    g = p.add_mutually_exclusive_group(required=True)
    g.add_argument("--exec", nargs=2, metavar=("EUCARD", "DIR"))
    g.add_argument("--tcp")
    g.add_argument("--serial")
    p.add_argument("--baud", type=int, default=115200)
    p.add_argument("--start", default="esim wire", help='what to type at the console (default "%(default)s")')


def open_link(a):
    """The card at the end of the link, ready, or an exit."""
    link = Exec(*a.exec) if a.exec else Tcp(a.tcp) if a.tcp else Serial(a.serial, a.baud)
    card = Card(link)
    card.start("" if a.exec else a.start)
    if card.state: sys.exit("the card is not ready: " + (STATES[card.state] if card.state < len(STATES) else str(card.state)))
    return card


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    add_link(p)
    p.add_argument("--lpac")
    p.add_argument("--server", action="append", default=[], metavar="NAME=HOST:PORT")
    p.add_argument("-v", "--verbose", action="store_true")
    p.add_argument("args", nargs="+", metavar="LPAC ARGUMENTS")
    a = p.parse_args()
    lpac, net = find_lpac(a.lpac), Net(a.server)
    card = open_link(a)
    try:
        show = lambda s: print(s) if a.verbose or '"type":"progress"' in s else None
        last, _ = run_lpac(card, net, lpac, a.args, show)
    finally:
        card.quit(); card.link.close()
    print(json.dumps(last, indent=2, ensure_ascii=False))
    print(f"{card.apdus} APDUs, {card.again} frames sent again", file=sys.stderr)
    sys.exit(0 if last and last.get("code") == 0 else 1)


if __name__ == "__main__": main()
