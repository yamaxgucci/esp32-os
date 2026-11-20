#!/usr/bin/env python3
"""kvmcon - a text console and file transfer to a machine with no network,
through the ArgonOS KVM dongle plugged into it.

The dongle is the machine's keyboard (it can type) and, once Linux is told to,
its serial port /dev/ttyUSB0 (it carries a login both ways).  This talks to the
dongle's console bridge on TCP port 2323 over the Wi-Fi the dongle is on.

  kvmcon.py HOST bootstrap          type the commands that put a login prompt on
                                    ttyUSB0, then log the keyboard console out
                                    (the machine's console must be logged in as root)
  kvmcon.py HOST type "text\\n"      type on the machine's keyboard (\\n = Enter)
  kvmcon.py HOST run "command"      log in on ttyUSB0, run, print output and exit code
  kvmcon.py HOST put FILE /remote   log in, copy a file onto the machine (base64, md5)
  kvmcon.py HOST console            log in, then interactive: keystrokes in, output out
  kvmcon.py HOST stop               close the serial login (systemctl stop kvm-serial)
  kvmcon.py HOST push FILE [app|os|disk]
                                    update the dongle itself (KVM.AXE, the OS image,
                                    or the agent's flash drive); HOST may be `ble`

run, put and console close the serial login when they finish (`stop`), unless
--keep is given.  The login on ttyUSB0 asks for a password - there is no root
autologin, so bytes that reach the port by accident run nothing (20 Nov 2026:
the server's VM disks were overwritten while a passwordless root shell sat on
that port).  The user is $KVM_TARGET_USER (root), the password
$KVM_TARGET_PASS, else it is asked for; it is never stored or logged.

The dongle's web password comes from $KVM_PASS, else it is asked for; a dongle
with no password set has no bridge at all.
HOST is the dongle's address (its screen shows it) - port 2323 is LAN only -
or `ble` (the first "ARGON-KVM" in range) or `ble:NAME-or-ADDRESS`: the same
console over Bluetooth LE, no network needed at all (pip install bleak).

Everything sent to the machine is journalled in %LOCALAPPDATA%\\kvmcon\\log
(~/.local/state/kvmcon elsewhere): time, dongle, channel, the text - a file's
name, size and md5 instead of its bytes, and never a password.
"""
import asyncio, base64, getpass, hashlib, os, queue, re, socket, sys, threading, time
sys.stdout.reconfigure(encoding="utf-8", errors="replace")

PORT = 2323
ANSI = re.compile(r"\[[0-9;?]*[a-zA-Z]")
BOOTSTRAP = ("modprobe usbserial vendor=0x303a product=0x4021; sleep 2; "
             # a shell on that port logs itself out after 10 idle minutes
             "echo 'case $(tty) in /dev/ttyUSB*) readonly TMOUT=600;; esac' "
             "> /etc/profile.d/kvm-tmout.sh; "
             # A login PROMPT, not a shell: no -a root.  It lives two hours at
             # most and is not restarted; `stop` ends it sooner.  A unit left
             # over (active or failed) would make systemd-run refuse the name.
             "systemctl stop kvm-serial 2>/dev/null; "
             "systemctl reset-failed kvm-serial 2>/dev/null; "
             "if command -v systemd-run >/dev/null; then "
             "systemd-run --unit=kvm-serial --property=RuntimeMaxSec=2h "
             "/sbin/agetty -L 115200 ttyUSB0 vt100; "
             "else setsid timeout 7200 agetty -L 115200 ttyUSB0 vt100 & fi\n"
             # and the keyboard's root console does not stay open behind it
             "sleep 1; exit\n")
PROMPT = re.compile(r"[#$] ?$")


# ---- the journal: what went to the machine -------------------------------

def _logdir():
    base = os.environ.get("LOCALAPPDATA") or os.path.expanduser("~/.local/state")
    d = os.path.join(base, "kvmcon", "log")
    os.makedirs(d, exist_ok=True)
    return d


class Journal:
    def __init__(self, host):
        self.host = host
        self.path = os.path.join(_logdir(), time.strftime("kvmcon-%Y%m%d.log"))

    def __call__(self, chan, text):
        line = "%s %s %s %r\n" % (time.strftime("%Y-%m-%d %H:%M:%S"), self.host, chan, text)
        try:
            with open(self.path, "a", encoding="utf-8") as f:
                f.write(line)
        except OSError:
            pass


class Logged:
    """A bridge whose serial and keyboard traffic is journalled.  `secret`
    sends without the text (a password); `quiet` blocks (a file's body) are
    summarised by whoever sent them."""

    def __init__(self, b, journal):
        self.b, self.j = b, journal

    def serial(self, data, secret=False, quiet=False):
        if secret:
            self.j("serial", "<password, %d bytes>" % len(data))
        elif not quiet:
            self.j("serial", data if isinstance(data, str) else data.decode(errors="replace"))
        self.b.serial(data)

    def type(self, text):
        self.j("keyboard", text)
        self.b.type(text)

    def __getattr__(self, name):
        return getattr(self.b, name)


def login(b):
    """Get to a shell on ttyUSB0: through the login prompt, or the shell a
    --keep left open."""
    b.serial("\n")
    text = ANSI.sub("", b.read(idle=1.5, limit=6).decode(errors="replace")).rstrip()
    if PROMPT.search(text) and "login:" not in text[-20:]:
        return
    if not text.endswith("login:"):
        sys.exit("no login prompt on the machine's port (got %r) - run bootstrap first"
                 % text[-60:])
    user = os.environ.get("KVM_TARGET_USER", "root")
    b.serial(user + "\n")
    text = ANSI.sub("", b.read(until=b"assword:", limit=10).decode(errors="replace"))
    if "assword:" not in text:
        sys.exit("the machine did not ask for a password (got %r)" % text[-60:])
    pw = os.environ.get("KVM_TARGET_PASS")
    if pw is None:
        pw = getpass.getpass("password for %s on the machine: " % user)
    b.serial(pw + "\n", secret=True)
    text = ANSI.sub("", b.read(idle=2.0, limit=15).decode(errors="replace")).rstrip()
    if "incorrect" in text or not PROMPT.search(text):
        sys.exit("login failed (%r)" % text[-60:])


def stop(b):
    """End the serial login: the unit, and with it the shell and the prompt."""
    b.serial("systemctl --no-block stop kvm-serial 2>/dev/null || exit\n")
    b.read(idle=1.0, limit=3)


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
    b.j("serial", "<put %s -> %s, %d bytes, md5 %s>" % (local, remote, len(data), md5))
    b.serial("stty -echo; base64 -d > '%s' <<'__KVMEOF__'\n" % remote, quiet=True)
    enc = base64.encodebytes(data)
    for i in range(0, len(enc), 4096):
        b.serial(enc[i:i + 4096], quiet=True)
        b.read(idle=0.05, limit=0.3)  # keep the return path drained
    b.serial("__KVMEOF__\nstty echo\n", quiet=True)
    b.read(idle=1.0)
    out, code = run(b, "md5sum '%s'" % remote)
    ok = md5 in out
    print("%s -> %s: %d bytes, %s" % (local, remote, len(data),
                                       "md5 OK" if ok else "MD5 MISMATCH: " + out))
    return ok


def console(b):
    tail = [""]  # the end of what the machine said, to know a password prompt

    def pump():
        while True:
            d = b.read(idle=0.1, limit=0.5)
            if d:
                t = d.decode(errors="replace")
                tail[0] = (tail[0] + t)[-40:]
                sys.stdout.write(t)
                sys.stdout.flush()
    threading.Thread(target=pump, daemon=True).start()
    print("console: type lines, Ctrl+C to leave")
    try:
        for line in sys.stdin:
            secret = ANSI.sub("", tail[0]).rstrip().endswith("assword:")
            b.serial(line.replace("\r\n", "\n"), secret=secret)
    except KeyboardInterrupt:
        pass


def main(a):
    keep = "--keep" in a
    a = [x for x in a if x != "--keep"]
    if len(a) < 2:
        sys.exit(__doc__)
    b = Logged(open_bridge(a[0]), Journal(a[0]))
    cmd = a[1]
    b.j("command", " ".join([cmd] + (a[2:3] if cmd in ("run", "type") else a[2:])))
    if cmd == "bootstrap":
        b.type(BOOTSTRAP)
        print("typed; in ~3 s a login prompt appears on ttyUSB0 and the keyboard's "
              "console logs out - try: kvmcon.py HOST run 'uname -a'")
    elif cmd == "type":
        b.type(a[2].encode().decode("unicode_escape"))
    elif cmd == "stop":
        stop(b)
        print("serial login closed")
    elif cmd in ("run", "put", "console"):
        login(b)
        ok = True
        try:
            if cmd == "run":
                out, code = run(b, a[2])
                sys.stdout.write(out)
                print("[exit %s]" % code)
                ok = code == "0"
            elif cmd == "put":
                ok = put(b, a[2], a[3])
            else:
                console(b)
        finally:
            if not keep:
                stop(b)
        sys.exit(0 if ok else 1)
    elif cmd == "push":
        kind = a[3] if len(a) > 3 else "app"
        sys.exit(0 if b.push(open(a[2], "rb").read(), kind) else 1)
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main(sys.argv[1:])
