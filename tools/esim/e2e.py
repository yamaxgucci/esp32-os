#!/usr/bin/env python3
"""The whole way of a test profile: osmo-smdpp -> lpac -> cable -> ESIM.AXE.

    python tools/esim/e2e.py LINK --out DIR --lpac LPAC --pysim PYSIM --certs CERTS [--shots]

LINK is one of
    --qemu                ArgonOS in the emulator, from build/: needs `argon build`
                          and `argon apps --only ESIM.AXE KBDVIRT.SYS MOUSEVIRT.SYS`
    --exec EUCARD         the card as a program here (tools/esim/eucard.c)
    --serial COM16        a board with ESIM.AXE and C:\\ESIM\\IDENT.DAT on it.  ITS
                          PROFILES ARE DELETED FIRST.  The board is reset three
                          times by its RTS line, once in a download.

PYSIM is a checkout of https://github.com/osmocom/pysim whose Python (--python)
has its requirements; its server is started here, on 127.0.0.1 only, with the
SGP.26 test certificates it comes with, and stopped at the end.  CERTS is what
mkident.py wants.

Besides the good way it plays the thief in the middle, between lpac and the
server: a changed signature, a server certificate signed by somebody else, a
changed byte in the profile.  The card has to refuse each, keep what it had and
take the honest profile afterwards.

Exit code 0 when all of it is as it should be.  DIR gets the console, the
server's log and, with --shots, pictures of the screen.

Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
"""
import argparse, base64, glob, json, os, re, shutil, socket, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import bridge
from bridge import Card, CardError, Exec, Net, Serial, Tcp, run_lpac

SERVER = "testsmdpplus1.example.com"
A, B = "TS48V3-SAIP2-1-NOBERTLV-UNIQUE", "TS48V2-SAIP2-1-NOBERTLV-UNIQUE"
MORE = ["TS48V1-A-UNIQUE", "TS48V4-SAIP2-1A-NOBERTLV-UNIQUE", "TS48V5-SAIP2-1A-NOBERTLV-UNIQUE"]


# ---- where the card is --------------------------------------------------------

class HostCard:
    """The same card code as a program on this machine."""
    screen = shell = None

    def __init__(self, exe, out, ident):
        self.exe, self.dir = exe, os.path.join(out, "card")
        shutil.rmtree(self.dir, ignore_errors=True); os.makedirs(self.dir)
        shutil.copy(ident, os.path.join(self.dir, "IDENT.DAT"))

    def open(self):
        c = Card(Exec(self.exe, self.dir)); c.start(""); return c

    def leave(self): pass
    def again(self): return 0
    def reboot(self): pass
    def close(self): pass


class Heard(Tcp):
    """Keeps all that came: when a program does not start, it has said why."""

    def __init__(self, where, log): super().__init__(where); self.log = log

    def read(self, sec):
        b = super().read(sec)
        self.log.write(b); self.log.flush()
        return b


class Console:
    """A card behind ArgonOS's console."""

    card = None

    def open(self):
        """The program stays with the cable from one lpac to the next: a start
        of it in the emulator takes ten seconds."""
        if not self.card:
            self.card = Card(self.link, self.wait)
            self.card.start("esim wire idle=900", sec=20 * self.wait)
        return self.card

    def leave(self):
        if self.card:
            self.card.quit(); self.card = None
            self.heard(5 * self.wait, rb"returned -?\d.*\\>")

    def again(self): return self.card.again if self.card else 0

    def heard(self, sec, until=None):
        got, end = b"", time.monotonic() + sec
        while time.monotonic() < end:
            got += self.link.read(.2)
            if until and re.search(until, got, re.S): break
        if isinstance(self, Board): self.log.write(got); self.log.flush()
        return got

    def shell(self, command, until, sec=60):
        self.leave()
        self.heard(.5)
        self.link.write(command.encode() + b"\r")
        return self.heard(sec, until).decode("utf8", "replace")


def no_colours(b): return re.sub(rb"\x1b\[[0-9;?]*[A-Za-z]", b"", b)


class Board(Console):
    screen, wait = None, 6

    def __init__(self, port, out):
        self.link, self.log = Serial(port, 115200), open(os.path.join(out, "console.log"), "wb")

    def reboot(self):
        """The chip's reset line: whatever it was doing, it does not finish."""
        self.card = None
        self.link.s.rts = True; time.sleep(.1); self.link.s.rts = False
        said = self.heard(12)
        for _ in range(5): # AUTOEXEC may have opened the file manager: F10 leaves it
            if re.search(rb"\\>\s*$", no_colours(said)): return
            self.link.write(b"\x1b[21~")
            said = self.heard(3)
        raise SystemExit("no prompt from the board: " + repr(said[-300:]))

    def close(self): self.leave(); self.link.close()


class Qemu(Console):
    wait = 6

    def __init__(self, out, ident, ports, hands, chip, build, app=None):
        self.CON, self.MON = ports, ports + 1
        idf = os.environ.get("IDF_TOOLS_PATH", r"D:\Espressif\tools")
        self.exe = glob.glob(idf + r"\tools\qemu-xtensa\*\qemu\bin\qemu-system-xtensa.exe")[-1]
        py = glob.glob(idf + r"\python_env\*\Scripts\python.exe")[-1]
        self.out, self.log = out, open(os.path.join(out, "console.log"), "wb")
        small = chip == "esp32"
        table = "partitions_4mb.csv" if small else "partitions.csv"
        at = {l.split(",")[0]: int(l.split(",")[3], 0) for l in open(table) if l.count(",") > 3 and l[0] != "#"}
        cfg, img = os.path.join(out, "SYSTEM.CFG"), os.path.join(out, "sysfs.bin")
        what = ["--add", ident + "=ESIM/IDENT.DAT", "--add", "%s=ESIM.AXE" % (app or "build/apps/ESIM" + ("32.AXE" if small else ".AXE"))]
        if hands:
            open(cfg, "w").write("[modules]\ndevice = c:\\drv\\kbdvirt.sys\ndevice = c:\\drv\\mousevirt.sys\n")
            what += ["--add", cfg + "=SYSTEM.CFG", "--add", "build/apps/KBDVIRT.SYS=drv/kbdvirt.sys", "--add", "build/apps/MOUSEVIRT.SYS=drv/mousevirt.sys"]
        subprocess.run([py, "tools/mksysfs.py", "--board", "none", "--partitions", table, "--sdkconfig", os.path.join(build, "..", "sdkconfig"), "--out", img,
                        *(["--display", "none"] if small or not hands else ["--display", "panel", "--display-size", "320x240"]), *what], check=True, stdout=subprocess.DEVNULL)
        self.flash, self.efuse = os.path.join(out, "flash.bin"), os.path.join(out, "efuse.bin")
        # put together here, so that a build made by `argon build` is enough
        whole = bytearray(b"\xff" * ((4 if small else 8) << 20))
        for where, name in ((0x1000 if small else 0, "bootloader/bootloader.bin"), (0x8000, "partition_table/partition-table.bin"), (at["factory"], "argonos.bin"), (at["sysfs"], img)):
            b = open(os.path.join(build, name), "rb").read()
            whole[where:where + len(b)] = b
        open(self.flash, "wb").write(whole); open(self.efuse, "wb").write(bytes(1024))
        self.wait = 60 if small else 6
        self.machine = ["-M", chip, "-global", f"driver=timer.{chip}.timg,property=wdt_disable,value=true", "-global", f"driver=nvram.{chip}.efuse,property=drive,value=efuse"]
        if not small:
            # with a panel and nobody looking QEMU takes half a second for every rectangle
            self.machine[1] = "esp32s3,graphics=on" if hands else "esp32s3"
            self.machine += ["-m", "8M", "-global", "driver=ssi_psram,property=is_octal,value=true",
                             "-nic", "user,model=open_eth" + (f",hostfwd=tcp:127.0.0.1:{ports + 2}-:5560,hostfwd=tcp:127.0.0.1:{ports + 3}-:5561" if hands else "")]
        self.q, self.seen = None, None
        self.reboot()

    def reboot(self):
        """The power goes and comes back: the emulator is killed where it stands."""
        self.card = None
        if self.q:
            self.q.kill(); self.q.wait(); self.link.close(); self.mon.close()
        self.q = subprocess.Popen([self.exe, *self.machine, "-accel", "tcg,tb-size=64", "-drive", f"file={self.flash},if=mtd,format=raw",
            "-drive", f"file={self.efuse},if=none,format=raw,id=efuse", "-display", "none", "-monitor", f"tcp:127.0.0.1:{self.MON},server=on,wait=off",
            "-serial", f"tcp:127.0.0.1:{self.CON},server=on,wait=on"], cwd=os.path.dirname(self.exe))
        self.link, self.mon = self._dial(self.CON), socket.create_connection(("127.0.0.1", self.MON), 5)
        if b"\\>" not in self.heard(120, rb"\\>"): raise SystemExit("no prompt from the emulator")
        self.heard(2)

    def _dial(self, port):
        for _ in range(60):
            try: return Heard(f"127.0.0.1:{port}", self.log)
            except OSError: time.sleep(.25)
        raise SystemExit("cannot reach QEMU on %d" % port)

    def look(self, name):
        p = os.path.join(self.out, name + ".ppm")
        self.mon.sendall('screendump "{}"\n'.format(p.replace("\\", "/")).encode()); self.heard(1)
        return open(p, "rb").read()

    def shot(self, name, sec=60):
        """A panel with no window is brought up to date twice a second and the
        guest waits for that at every rectangle: so the picture is taken when
        it has become another one and is that no more."""
        end = time.monotonic() + sec
        while (now := self.look(name)) == self.seen and time.monotonic() < end: pass
        while True:
            self.heard(3)
            was, now = now, self.look(name)
            if was == now or time.monotonic() > end: break
        self.seen = now

    def play(self, *what):
        """tools/inputplay.py, at this emulator's ports: another may hold the usual ones."""
        run = "import sys, inputplay as i; i.MOUSE_PORT, i.KBD_PORT = %d, %d; sys.exit(i.main())" % (self.MON + 1, self.MON + 2)
        subprocess.run([sys.executable, "-c", run, *what], timeout=90, env={**os.environ, "PYTHONPATH": "tools"}); time.sleep(.7)

    def close(self):
        if self.q: self.q.kill(); self.q.wait()
        self.log.close()


# ---- the thief in the middle ----------------------------------------------------

def forged(answer):
    """The server's certificate with a key of ours in it, signed by nobody it
    names, and what the server signed signed again with that key: all is well
    but for the one thing the card has to check."""
    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.hazmat.primitives.asymmetric import ec, utils

    def read(b, at=0):
        n, h = b[at + 1], 2
        if n > 128: h, n = 2 + n - 128, int.from_bytes(b[at + 2:at + 2 + n - 128], "big")
        return at + h, at + h + n

    def wrap(tag, v):
        return bytes([tag]) + (bytes([len(v)]) if len(v) < 128 else bytes([0x81, len(v)]) if len(v) < 256 else bytes([0x82]) + len(v).to_bytes(2, "big")) + v
    ours, nobody, sha = ec.generate_private_key(ec.SECP256R1()), ec.generate_private_key(ec.SECP256R1()), ec.ECDSA(hashes.SHA256())
    cert = base64.b64decode(answer["serverCertificate"])
    old = __import__("cryptography.x509", fromlist=["x"]).load_der_x509_certificate(cert).public_key()
    raw = lambda k: k.public_bytes(serialization.Encoding.X962, serialization.PublicFormat.UncompressedPoint)
    body, _ = read(cert)
    _, tbs_end = read(cert, body)
    tbs = cert[body:tbs_end].replace(raw(old), raw(ours.public_key()))
    alg_end = read(cert, tbs_end)[1]
    new = wrap(0x30, tbs + cert[tbs_end:alg_end] + wrap(3, b"\0" + nobody.sign(tbs, sha)))
    r, s = utils.decode_dss_signature(ours.sign(base64.b64decode(answer["serverSigned1"]), sha))
    sig = b"\x5f\x37\x40" + r.to_bytes(32, "big") + s.to_bytes(32, "big")
    return {**answer, "serverCertificate": base64.b64encode(new).decode(), "serverSignature1": base64.b64encode(sig).decode()}


def flip(field, at):
    def f(answer):
        b = bytearray(base64.b64decode(answer[field]))
        b[at] ^= 1
        return {**answer, field: base64.b64encode(bytes(b)).decode()}
    return f


class Between(Net):
    """Passes everything on; `change` (a function's name on the server, what to
    do with its answer) spoils one of them."""
    change, spoilt, cut, said = None, 0, None, None

    def post(self, url, body, headers):
        if url.endswith("/authenticateClient"): # what the card answered to the server's proof
            r = base64.b64decode(json.loads(body)["authenticateServerResponse"])
            at = 3 + (r[2] - 128 if r[2] > 128 else 0)
            self.said = r[-1] if r[at] == 0xA1 else 0 # AuthenticateResponseError: its code comes last
        code, got = super().post(url, body, headers)
        if self.change and url.endswith("/" + self.change[0]):
            got = json.dumps(self.change[1](json.loads(got))).encode()
            self.spoilt += 1
        if self.cut and url.endswith("/getBoundProfilePackage"): self.cut()
        return code, got


# ---- the scenario -----------------------------------------------------------------

class Test:
    def __init__(self, at, net, lpac, out):
        self.at, self.net, self.lpac, self.bad, self.n = at, net, lpac, 0, 0
        self.log = open(os.path.join(out, "lpac.log"), "w", encoding="utf8")

    def ok(self, what, good, saw=""):
        self.n += 1; self.bad += not good
        print(("ok    " if good else "FAIL  ") + what + ("" if good else f"   {saw}"), flush=True)

    def run(self, *args):
        """lpac once."""
        self.log.write("\n$ lpac " + " ".join(args) + "\n")
        c, t = self.at.open(), time.monotonic()
        before = c.apdus
        last, _ = run_lpac(c, self.net, self.lpac, list(args), lambda s: self.log.write(s[:400] + "\n"))
        self.took, self.apdus, self.times = time.monotonic() - t, c.apdus - before, c.times[before:]
        self.log.write("times, ms: " + ", ".join(f"{x * 1000:.0f} ({what})" for x, what in self.times) + "\n")
        if isinstance(self.at, HostCard): c.quit(); c.link.close()
        self.log.flush()
        return last or {"code": -1, "data": None}

    def good(self, *args):
        r = self.run(*args)
        self.ok("lpac " + " ".join(args), r["code"] == 0, r)
        return r["data"]

    def refused(self, what, *args):
        r = self.run(*args)
        self.ok(what + "  [" + ": ".join(str(r.get(k)) for k in ("message", "data")) + "]", r["code"] != 0, r)

    def profiles(self): return {p["iccid"]: p for p in self.run("profile", "list")["data"] or []}
    def on(self): return [i for i, p in self.profiles().items() if p["profileState"] == "enabled"]
    def get(self, which): return "profile", "download", "-s", SERVER, "-m", which


def scenario(t):
    at, net = t.at, t.net
    for i, p in t.profiles().items(): # a board may have some from the last time
        if p["profileState"] == "enabled": t.run("profile", "disable", i)
        t.run("profile", "delete", i)
    t.run("notification", "remove", "-a")

    info = t.good("chip", "info")
    t.ok("an EID of the test EUM", str(info["eidValue"]).startswith("89049032"), info)
    t.ok("an empty card", t.profiles() == {})

    t.good(*t.get(A))
    ms = sorted(int(x * 1000) for x, _ in t.times)
    print(f"      {t.took:.1f} s; {t.apdus} APDUs, {sum(ms) / 1000:.1f} s of it: half within {ms[len(ms) // 2]} ms, the longest {ms[-3:]} ms, {t.at.again()} asked again")
    a = list(t.profiles())
    t.ok("one profile, not enabled", len(a) == 1 and t.on() == [], a)
    a = a[0]
    t.refused("the same ICCID a second time is refused", *t.get(A))
    t.good(*t.get(B))
    b = [i for i in t.profiles() if i != a]
    t.ok("two profiles", len(b) == 1, b)
    b = b[0]

    t.good("profile", "enable", a)
    t.ok("the first is enabled", t.on() == [a])
    t.refused("enabling it again is refused", "profile", "enable", a)
    t.refused("an enabled profile is not deleted", "profile", "delete", a)
    t.good("profile", "enable", b)
    t.ok("enabling the other disables the first", t.on() == [b])
    t.good("profile", "nickname", a, "Домашний")
    before = t.profiles()
    t.ok("the nickname is kept", before[a]["profileNickname"] == "Домашний", before[a])

    at.reboot()
    t.ok("after the power went and came back all is as it was", t.profiles() == before)
    if at.shell:
        said = at.shell("esim check", b"notifications for")
        t.ok("esim check: both packages whole", said.count(", whole") == 2 and "DAMAGED" not in said, said)

    notes = t.good("notification", "list")
    t.ok("notifications wait for the server", len(notes) >= 5, notes)
    t.good("notification", "process", "-a", "-r")
    t.ok("the server took them, none is left", t.good("notification", "list") == [])

    # the thief
    have = t.profiles()
    # the last number: what the card says, 1 invalidCertificate, 2 invalidSignature
    thief = (("a changed server signature", "initiateAuthentication", flip("serverSignature1", 40), 2),
             ("a server certificate signed by a stranger", "initiateAuthentication", forged, 1),
             ("a changed certificate", "initiateAuthentication", flip("serverCertificate", 300), 1),
             ("a changed byte in the profile", "getBoundProfilePackage", flip("boundProfilePackage", -2000), 0),
             ("a changed byte in the key agreement", "getBoundProfilePackage", flip("boundProfilePackage", 60), 0))
    for what, where, how, code in thief:
        net.change, net.spoilt, net.said = (where, how), 0, None
        t.refused(what + " is refused", *t.get(MORE[0]))
        t.ok("  and it was the card that refused", net.spoilt == 1 and net.said == code, (net.spoilt, net.said))
        net.change = None
        t.ok("  and nothing changed on the card", t.profiles() == have)
        t.run("notification", "process", "-a", "-r")

    if not isinstance(at, HostCard): # the power goes in the middle of a download
        class Gone(Exception): pass
        plain, count = Card.apdu, [0]
        def apdu(self, command):
            count[0] += net.loading
            if count[0] == 25: raise Gone
            return plain(self, command)
        net.loading = 0
        net.cut = lambda: setattr(net, "loading", 1)
        Card.apdu = apdu
        try: t.run(*t.get(MORE[0])); went = False
        except Gone: went = True
        Card.apdu, net.cut = plain, None
        at.reboot()
        t.ok("the power went during a download: the card is as it was before", went and t.profiles() == have)

    t.good(*t.get(MORE[0]))
    t.ok("the honest profile is taken after all that", len(t.profiles()) == 3)

    t.good("profile", "disable", b)
    t.ok("none is enabled", t.on() == [])
    for i in t.profiles(): t.good("profile", "delete", i)
    t.ok("an empty card again", t.profiles() == {})
    at.reboot()
    t.ok("and after the power went and came back", t.profiles() == {})
    t.good("notification", "process", "-a", "-r")


def short(t):
    """The good way once, for a machine too slow for all of it."""
    t.good("chip", "info")
    t.good(*t.get(A))
    print(f"      {t.took:.0f} s, the longest APDU {max(x for x, _ in t.times):.1f} s, {t.at.again()} asked again", flush=True)
    a = list(t.profiles())
    t.ok("one profile", len(a) == 1, a)
    t.good("profile", "enable", a[0])
    t.good("notification", "process", "-a", "-r")
    if t.at.shell:
        said = t.at.shell("esim check", b"never used", 900)
        print(re.sub(r"\x1b\[[0-9;?]*[A-Za-z]", " ", said)[-700:])
        t.ok("esim check: enabled and whole", "ENABLED" in said and ", whole" in said, said)


def pictures(t):
    at = t.at
    over = lambda: at.heard(30, rb"returned -?\d.*\\>")
    at.look("start"); at.link.write(b"esim\r"); at.heard(25); at.shot("1-empty")
    at.play("key q"); over()
    for m in [A, B] + MORE: t.good(*t.get(m))
    ids = list(t.profiles())
    t.good("profile", "enable", ids[1])
    c = at.open(); at.shot("2-wire") # the cable at work
    half = {"n": 0}
    def look(s):
        if "es10b_load_bound_profile_package" in s: half["n"] = 1
    plain = Card.apdu
    def apdu(self, command):
        if half["n"]:
            half["n"] += 1
            if half["n"] == 30: time.sleep(1); at.shot("3-loading")
        return plain(self, command)
    Card.apdu = apdu
    run_lpac(c, t.net, t.lpac, list(t.get("TS48V1-B-UNIQUE")), look)
    Card.apdu = plain
    at.leave()
    at.link.write(b"esim\r"); at.heard(10); at.shot("4-list")
    at.play("move 60,220", "click"); at.shot("5-choice")
    at.play("move 160,120", "click", "wait 300", "move 140,220", "click"); at.shot("6-delete")
    at.play("move 220,172", "click", "wait 300", "move 60,220", "click", "wait 500"); at.shot("7-enabled")
    at.play("move 60,220", "click", "wait 300", "move 90,172", "click", "wait 500"); at.shot("8-disabled")
    at.play("move 140,220", "click", "wait 300", "move 90,172", "click", "wait 800"); at.shot("9-deleted")
    at.play("move 280,10", "click"); at.shot("10-page")
    at.play("move 284,220", "click"); over()
    at.link.write(b"esim en\r"); at.heard(10); at.shot("11-english")
    at.play("key delete"); at.shot("12-english-delete")
    at.play("key esc", "key q"); over()
    said = at.shell("esim list", b"notifications for")
    print(said)
    t.ok("the screen enabled, disabled and deleted: five are left, none enabled", said.count("disabled") >= 5 and "ENABLED" not in said, said)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    g = p.add_mutually_exclusive_group(required=True)
    g.add_argument("--qemu", action="store_true"); g.add_argument("--exec"); g.add_argument("--serial")
    for a in ("out", "lpac", "pysim", "certs"): p.add_argument("--" + a, required=True)
    p.add_argument("--python", default=sys.executable, help="the Python that has pysim's requirements")
    p.add_argument("--port", type=int, default=8017, help="the server's; the emulator takes the next four (default %(default)s)")
    p.add_argument("--chip", choices=("esp32s3", "esp32"), default="esp32s3", help="esp32: a build without external memory, `argon target esp32-cyd`, no screen")
    p.add_argument("--build", default="build", help="the build directory of the firmware (default %(default)s)")
    p.add_argument("--app", help="another image of the program: the emulator's esp32 does not run code from flash, which is where ESIM32.AXE keeps it")
    p.add_argument("--short", action="store_true", help="one download, enable and a look: for the emulator's esp32, where a flash read takes 40 ms")
    p.add_argument("--shots", action="store_true")
    p.add_argument("--only-shots", action="store_true")
    a = p.parse_args()
    sys.stdout.reconfigure(encoding="utf8")
    out = os.path.abspath(a.out); os.makedirs(out, exist_ok=True)
    ident = os.path.join(out, "IDENT.DAT")
    subprocess.run([sys.executable, os.path.join(HERE, "mkident.py"), a.certs, "-o", ident], check=True)

    server = subprocess.Popen([os.path.abspath(a.python), "osmo-smdpp.py", "--nossl", "-m", "-H", "127.0.0.1", "-p", str(a.port), "-v"], cwd=a.pysim,
                              stdout=open(os.path.join(out, "smdpp.log"), "wb"), stderr=subprocess.STDOUT)
    at = t = None
    try:
        for _ in range(120):
            try: socket.create_connection(("127.0.0.1", a.port), 1).close(); break
            except OSError: time.sleep(.5)
        else: raise SystemExit("the server did not start: " + os.path.join(out, "smdpp.log"))
        at = Qemu(out, ident, a.port + 1, a.shots or a.only_shots, a.chip, os.path.abspath(a.build), a.app) if a.qemu else HostCard(a.exec, out, ident) if a.exec else Board(a.serial, out)
        t = Test(at, Between([f"{SERVER}=127.0.0.1:{a.port}"]), a.lpac, out)
        if a.short: short(t)
        elif not a.only_shots: scenario(t)
        if (a.shots or a.only_shots) and a.qemu: pictures(t)
    finally:
        server.kill()
        if at: at.close()
    print(f"\n{t.n} checks, {t.bad} failed")
    sys.exit(1 if t.bad else 0)


if __name__ == "__main__": main()
