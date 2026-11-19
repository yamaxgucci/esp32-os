#!/usr/bin/env python3
"""kvmcon - a text console and file transfer to a machine with no network,
through the ArgonOS KVM dongle plugged into it.

The dongle is the machine's keyboard (it can type) and, once Linux is told to,
its serial port /dev/ttyUSB0 (it carries a login both ways).  This talks to the
dongle's console bridge on TCP port 2323 over the Wi-Fi the dongle is on.

  kvmcon.py HOST bootstrap          type the commands that put a login on ttyUSB0
                                    (the machine's console must be logged in as root)
  kvmcon.py HOST type "text\\n"      type on the machine's keyboard (\\n = Enter)
  kvmcon.py HOST run "command"      run in the serial shell, print output, exit code
  kvmcon.py HOST put FILE /remote   copy a file onto the machine (base64, md5-checked)
  kvmcon.py HOST console            interactive: your keystrokes in, its output out
  kvmcon.py HOST push FILE [app|os|disk]
                                    update the dongle itself (KVM.AXE, the OS image,
                                    or the agent's flash drive); HOST may be `ble`

The dongle's web password comes from $KVM_PASS, else it is asked for.
HOST is the dongle's address (its screen shows it) - port 2323 is LAN only -
or `ble` (the first "ARGON-KVM" in range) or `ble:NAME-or-ADDRESS`: the same
console over Bluetooth LE, no network needed at all (pip install bleak).
"""
import asyncio, base64, getpass, hashlib, os, queue, re, socket, sys, threading, time
sys.stdout.reconfigure(encoding="utf-8", errors="replace")

PORT = 2323
ANSI = re.compile(r"\[[0-9;?]*[a-zA-Z]")
BOOTSTRAP = ("modprobe usbserial vendor=0x303a product=0x4021; sleep 2; "
             # a unit that comes back by itself where there is systemd (the
             # login dies whenever the dongle restarts), plain setsid elsewhere
             "systemd-run --unit=kvm-serial --property=Restart=always "
             "/sbin/agetty -a root -L 115200 ttyUSB0 vt100 || "
             "setsid agetty -a root -L 115200 ttyUSB0 vt100 &\n")


def password():
    # Set, even to nothing, is an answer: a dongle whose page is open has none.
    if "KVM_PASS" in os.environ:
        return os.environ["KVM_PASS"]
    return getpass.getpass("dongle web password: ")


class Bridge:
    def __init__(self, host):
        self.s = socket.create_connection((host, PORT), timeout=10)
        # Small packets, each waiting for the last one's ACK (Nagle against
        # lwIP's delayed ACK) made an update crawl at ~2 KB/s.
        self.s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.s.sendall(password().encode() + b"\n")
        ans = self._line()
        if ans != b"OK":
            sys.exit("dongle refused: %r" % ans)
        self.s.settimeout(0.2)

    def _line(self):
        b = b""
        while not b.endswith(b"\n"):
            c = self.s.recv(1)
            if not c:
                break
            b += c
        return b.strip()

    def _packet(self, kind, data):
        # The dongle holds the sender back while the machine is slow to take
        # the bytes (TCP's window), so a send may wait - not the 0.2 s reads do.
        self.s.settimeout(60)
        try:
            framed = b"".join(
                kind + bytes([len(c) & 0xFF, len(c) >> 8]) + c
                for c in (data[i:i + 500] for i in range(0, len(data), 500)))
            for i in range(0, len(framed), 16384):
                self.s.sendall(framed[i:i + 16384])
        finally:
            self.s.settimeout(0.2)

    def type(self, text):
        self._packet(b"K", text.encode())

    def serial(self, data):
        self._packet(b"S", data if isinstance(data, bytes) else data.encode())

    def _answer(self, limit):
        out = b""
        end = time.time() + limit
        while time.time() < end:
            out += self.read(idle=0.5, limit=1.0)
            for key in (b"UPD GO", b"UPD OK", b"UPD FAIL", b"UPD DENIED", b"UPD BAD"):
                i = out.find(key)
                if i >= 0:
                    j = out.find(b"\n", i)
                    if j >= 0:
                        return out[i:j].strip()
        return b"(no answer)"

    def push(self, data, kind):
        sha = hashlib.sha256(data).hexdigest()
        self._packet(b"U", ("%s %d %s" % (kind, len(data), sha)).encode())
        ans = self._answer(20)
        if ans != b"UPD GO":
            sys.exit("dongle: %s" % ans.decode(errors="replace"))
        t = time.time()
        self._packet(b"u", data)
        ans = self._answer(60).decode(errors="replace")
        print("%d bytes in %.1f s" % (len(data), time.time() - t))
        print("dongle:", ans)
        return ans.startswith("UPD OK")

    def read(self, idle=1.0, until=None, limit=60.0):
        out, last, start = b"", time.time(), time.time()
        while time.time() - start < limit:
            try:
                d = self.s.recv(4096)
                if not d:
                    break
                out += d
                last = time.time()
                if until and until in out:
                    break
            except socket.timeout:
                if not until and time.time() - last > idle:
                    break
        return out


SVC = "0000fff0-0000-1000-8000-00805f9b34fb"
RD = "0000fff1-0000-1000-8000-00805f9b34fb"   # notifications from the board
WR = "0000fff2-0000-1000-8000-00805f9b34fb"   # writes to it
WINDOW = 512                                  # payload bytes beyond the last ack


class BleBridge:
    """The same calls as Bridge, over the board's BLE peripheral: writes are
    [kind][bytes], notifications are 'D'+output or 'A'+u32 bytes taken."""

    def __init__(self, target):
        from bleak import BleakClient, BleakScanner
        self.loop = asyncio.new_event_loop()
        threading.Thread(target=self.loop.run_forever, daemon=True).start()
        self.rx = queue.Queue()
        self.sent = 0
        self.acked = 0
        self.ackev = threading.Condition()
        self.answer = queue.Queue()

        async def find():
            if target and len(target) == 17 and target.count(":") == 5:
                return target
            # A few scans: right after a client leaves, the dongle takes a
            # moment to advertise again, and one 8 s scan could miss it.
            for _ in range(3):
                devs = await BleakScanner.discover(timeout=8.0)
                for d in devs:
                    n = d.name or ""
                    if (target and target in n) or (not target and n.startswith("ARGON-KVM")):
                        print("found %s (%s)" % (n, d.address))
                        return d
            sys.exit("no ARGON-KVM in Bluetooth range")

        dev = self._do(find())
        self.cl = BleakClient(dev)
        self._do(self.cl.connect(timeout=20.0))
        # The dongle takes one client.  A process that leaves without saying
        # so keeps the link open in Windows' stack for a while, and the next
        # one cannot connect - so always say so, however this ends.
        import atexit
        atexit.register(self.close)
        self._do(self.cl.start_notify(RD, self._note))
        time.sleep(0.3)
        self.chunk = max(20, min(180, self.cl.mtu_size - 4))
        self._do(self.cl.write_gatt_char(WR, b"P" + password().encode(), response=True))
        try:
            ans = self.answer.get(timeout=5)
        except queue.Empty:
            sys.exit("the dongle did not answer over Bluetooth (old KVM.AXE?)")
        if ans != b"O":
            sys.exit("dongle refused the password")

    def close(self):
        try:
            if self.cl.is_connected:
                self._do(self.cl.disconnect(), timeout=10)
        except Exception:
            pass

    def _do(self, coro, timeout=60):
        return asyncio.run_coroutine_threadsafe(coro, self.loop).result(timeout)

    def _note(self, _h, data):
        data = bytes(data)
        if not data:
            return
        if data[:1] == b"D":
            self.rx.put(data[1:])
        elif data[:1] == b"A" and len(data) >= 5:
            with self.ackev:
                self.acked = int.from_bytes(data[1:5], "little")
                self.ackev.notify_all()
        elif data[:1] in (b"O", b"N"):
            self.answer.put(data[:1])
        elif data[:1] == b"R":
            self.answer.put(data[1:].strip())

    def _packet(self, kind, data):
        for i in range(0, len(data), self.chunk):
            c = data[i:i + self.chunk]
            with self.ackev:
                t0 = time.time()
                while self.sent + len(c) - self.acked > WINDOW:
                    if not self.ackev.wait(10) and time.time() - t0 > 10:
                        sys.exit("the dongle stopped taking data over Bluetooth")
            self._do(self.cl.write_gatt_char(WR, kind + c, response=False))
            self.sent += len(c)

    def type(self, text):
        self._packet(b"K", text.encode())

    def serial(self, data):
        self._packet(b"S", data if isinstance(data, bytes) else data.encode())

    def push(self, data, kind):
        sha = hashlib.sha256(data).hexdigest()
        hdr = ("%s %d %s" % (kind, len(data), sha)).encode()
        with self.ackev:
            self.sent += len(hdr)
        self._do(self.cl.write_gatt_char(WR, b"U" + hdr, response=True))
        ans = self.answer.get(timeout=20)
        if ans != b"UPD GO":
            sys.exit("dongle: %s" % ans.decode(errors="replace"))
        t = time.time()
        step = max(len(data) // 20, 1)
        for i in range(0, len(data), step):
            self._packet(b"u", data[i:i + step])
            print("  %d/%d bytes, %.1f KB/s" % (min(i + step, len(data)), len(data),
                  (i + step) / 1024 / max(time.time() - t, 1e-3)), flush=True)
        ans = self.answer.get(timeout=60).decode(errors="replace")
        print("dongle:", ans)
        return ans.startswith("UPD OK")

    def read(self, idle=1.0, until=None, limit=60.0):
        out, last, start = b"", time.time(), time.time()
        while time.time() - start < limit:
            try:
                out += self.rx.get(timeout=0.1)
                last = time.time()
                if until and until in out:
                    break
            except queue.Empty:
                if not until and time.time() - last > idle:
                    break
        return out


def open_bridge(host):
    if host == "ble" or host.startswith("ble:"):
        return BleBridge(host[4:])
    return Bridge(host)


def run(b, cmd, limit=120.0):
    mark = "__KVMEND%d__" % int(time.time())
    b.serial("%s; echo %s$?\n" % (cmd, mark))
    # The echoed command line carries the marker followed by "$?"; only the
    # shell's own output has it followed by digits - the exit code.
    done = re.compile(re.escape(mark) + r"(\d+)\r?\n")
    raw, end = b"", time.time() + limit
    while time.time() < end:
        raw += b.read(idle=0.3, limit=1.0)
        text = ANSI.sub("", raw.decode(errors="replace"))
        m = done.search(text)
        if m:
            body = text[:m.start()]
            first = body.find("\n")  # drop the echoed command line
            return (body[first + 1:] if first >= 0 else body), m.group(1)
    return ANSI.sub("", raw.decode(errors="replace")), "?"


def put(b, local, remote):
    data = open(local, "rb").read()
    md5 = hashlib.md5(data).hexdigest()
    b.serial("stty -echo; base64 -d > '%s' <<'__KVMEOF__'\n" % remote)
    enc = base64.encodebytes(data)
    for i in range(0, len(enc), 4096):
        b.serial(enc[i:i + 4096])
        b.read(idle=0.05, limit=0.3)  # keep the return path drained
    b.serial("__KVMEOF__\nstty echo\n")
    b.read(idle=1.0)
    out, code = run(b, "md5sum '%s'" % remote)
    ok = md5 in out
    print("%s -> %s: %d bytes, %s" % (local, remote, len(data),
                                       "md5 OK" if ok else "MD5 MISMATCH: " + out))
    return ok


def console(b):
    def pump():
        while True:
            d = b.read(idle=0.1, limit=0.5)
            if d:
                sys.stdout.write(d.decode(errors="replace"))
                sys.stdout.flush()
    threading.Thread(target=pump, daemon=True).start()
    print("console: type lines, Ctrl+C to leave")
    try:
        for line in sys.stdin:
            b.serial(line.replace("\r\n", "\n"))
    except KeyboardInterrupt:
        pass


def main(a):
    if len(a) < 2:
        sys.exit(__doc__)
    b = open_bridge(a[0])
    cmd = a[1]
    if cmd == "bootstrap":
        b.type(BOOTSTRAP)
        print("typed; in ~3 s a login appears on ttyUSB0 - try: kvmcon.py HOST run 'uname -a'")
        print("(the first time, log in: kvmcon.py HOST console, then root and the password)")
    elif cmd == "type":
        b.type(a[2].encode().decode("unicode_escape"))
    elif cmd == "run":
        out, code = run(b, a[2])
        sys.stdout.write(out)
        print("[exit %s]" % code)
        sys.exit(0 if code == "0" else 1)
    elif cmd == "put":
        sys.exit(0 if put(b, a[2], a[3]) else 1)
    elif cmd == "console":
        console(b)
    elif cmd == "push":
        kind = a[3] if len(a) > 3 else "app"
        sys.exit(0 if b.push(open(a[2], "rb").read(), kind) else 1)
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main(sys.argv[1:])
