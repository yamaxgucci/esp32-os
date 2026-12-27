#!/usr/bin/env python3
"""The whole way of a test profile: osmo-smdpp -> lpac -> cable -> ESIM.AXE.

    python tools/esim/e2e.py LINK --out DIR --lpac LPAC --pysim PYSIM --certs CERTS [--shots]

LINK is one of
    --qemu                ArgonOS in the emulator (esp32s3), from build/: needs
                          `argon test ver` (firmware and its flash image) and
                          `argon apps --only ESIM.AXE KBDVIRT.SYS MOUSEVIRT.SYS`
    --exec EUCARD         the card as a program here (tools/esim/eucard.c)
    --serial COM16        a board with ESIM.AXE and C:\\ESIM\\IDENT.DAT on it.  ITS
                          PROFILES ARE DELETED FIRST.  Nothing resets the board;
                          a new start of the program stands for a new start.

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
import argparse, base64, glob, json, os, shutil, socket, subprocess, sys, time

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

    def reboot(self, hard=False): pass
    def close(self): pass


class Console:
    """A card behind ArgonOS's console."""

    def open(self):
        c = Card(self.link, self.wait)
        c.start("esim wire")
        return c

    def heard(self, sec, until=None):
        got, end = b"", time.monotonic() + sec
        while time.monotonic() < end:
            got += self.link.read(.2)
            if until and until in got: break
        self.log.write(got); self.log.flush()
        return got

    def shell(self, command, until, sec=60):
        self.heard(.5)
        self.link.write(command.encode() + b"\r")
        return self.heard(sec, until).decode("utf8", "replace")


class Board(Console):
    screen, wait = None, 20

    def __init__(self, port, out):
        self.link, self.log = Serial(port, 115200), open(os.path.join(out, "console.log"), "wb")

    def reboot(self, hard=False): pass
    def close(self): self.link.close()


class Qemu(Console):
    wait, CON, MON = 60, 5690, 5691

    def __init__(self, out, ident):
        idf = os.environ.get("IDF_TOOLS_PATH", r"D:\Espressif\tools")
        self.exe = glob.glob(idf + r"\tools\qemu-xtensa\*\qemu\bin\qemu-system-xtensa.exe")[-1]
        py = glob.glob(idf + r"\python_env\*\Scripts\python.exe")[-1]
        self.out, self.log = out, open(os.path.join(out, "console.log"), "wb")
        cfg, img = os.path.join(out, "SYSTEM.CFG"), os.path.join(out, "sysfs.bin")
        open(cfg, "w").write("[modules]\ndevice = c:\\drv\\kbdvirt.sys\ndevice = c:\\drv\\mousevirt.sys\n")
        subprocess.run([py, "tools/mksysfs.py", "--board", "none", "--partitions", "partitions.csv", "--display", "panel", "--display-size", "320x240", "--out", img,
                        "--add", cfg + "=SYSTEM.CFG", "--add", "build/apps/KBDVIRT.SYS=drv/kbdvirt.sys", "--add", "build/apps/MOUSEVIRT.SYS=drv/mousevirt.sys",
                        "--add", "build/apps/ESIM.AXE=ESIM.AXE", "--add", ident + "=ESIM/IDENT.DAT"], check=True, stdout=subprocess.DEVNULL)
        self.flash, self.efuse = os.path.join(out, "flash.bin"), os.path.join(out, "efuse.bin")
        shutil.copy("build/qemu_flash.bin", self.flash); shutil.copy("build/qemu_efuse.bin", self.efuse)
        at = next(int(l.split(",")[3], 0) for l in open("partitions.csv") if l.startswith("sysfs"))
        with open(self.flash, "r+b") as f: f.seek(at); f.write(open(img, "rb").read())
        self.q = None
        self.reboot()

    def reboot(self, hard=False):
        """The power goes and comes back: the emulator is killed where it stands."""
        if self.q:
            self.q.kill(); self.q.wait(); self.link.close(); self.mon.close()
        self.q = subprocess.Popen([self.exe, "-M", "esp32s3,graphics=on", "-accel", "tcg,tb-size=64", "-m", "8M", "-drive", f"file={self.flash},if=mtd,format=raw",
            "-drive", f"file={self.efuse},if=none,format=raw,id=efuse", "-global", "driver=nvram.esp32s3.efuse,property=drive,value=efuse",
            "-global", "driver=timer.esp32s3.timg,property=wdt_disable,value=true", "-global", "driver=ssi_psram,property=is_octal,value=true",
            "-display", "none", "-monitor", f"tcp:127.0.0.1:{self.MON},server=on,wait=off", "-serial", f"tcp:127.0.0.1:{self.CON},server=on,wait=on",
            "-nic", "user,model=open_eth,hostfwd=tcp:127.0.0.1:5560-:5560,hostfwd=tcp:127.0.0.1:5561-:5561"], cwd=os.path.dirname(self.exe))
        self.link, self.mon = self._dial(self.CON), socket.create_connection(("127.0.0.1", self.MON), 5)
        if b"\\>" not in self.heard(120, b"\\>"): raise SystemExit("no prompt from the emulator")
        self.heard(2)

    def _dial(self, port):
        for _ in range(60):
            try: return Tcp(f"127.0.0.1:{port}")
            except OSError: time.sleep(.25)
        raise SystemExit("cannot reach QEMU on %d" % port)

    def shot(self, name):
        p = os.path.join(self.out, name + ".ppm").replace("\\", "/")
        self.mon.sendall(f'screendump "{p}"\n'.encode()); time.sleep(1)

    def play(self, *what): subprocess.run([sys.executable, "tools/inputplay.py", *what], timeout=60); time.sleep(.7)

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
        self.card = None

    def ok(self, what, good, saw=""):
        self.n += 1; self.bad += not good
        print(("ok    " if good else "FAIL  ") + what + ("" if good else f"   {saw}"), flush=True)

    def run(self, *args):
        """lpac once, with the card's program started and left again."""
        self.log.write("\n$ lpac " + " ".join(args) + "\n")
        c = self.card = self.at.open()
        t = time.monotonic()
        last, _ = run_lpac(c, self.net, self.lpac, list(args), lambda s: self.log.write(s[:400] + "\n"))
        self.took, self.apdus = time.monotonic() - t, c.apdus
        c.quit()
        if isinstance(self.at, HostCard): c.link.close()
        elif self.at.shell: self.at.heard(20, b"\\>")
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
    print(f"      {t.took:.1f} s, {t.apdus} APDUs")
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
        said = at.shell("c:\\esim check", b"notifications for")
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

    if isinstance(at, Qemu): # the power goes in the middle of a download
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


def pictures(t):
    at = t.at
    at.link.write(b"c:\\esim\r"); at.heard(6); at.shot("1-empty")
    at.play("key q"); at.heard(3)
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
    c.quit(); at.heard(3)
    at.link.write(b"c:\\esim\r"); at.heard(5); at.shot("4-list")
    at.play("move 60,220", "click"); at.shot("5-choice")
    at.play("move 160,120", "click", "wait 300", "move 140,220", "click"); at.shot("6-delete")
    at.play("move 220,172", "click", "wait 300", "move 60,220", "click", "wait 500"); at.shot("7-enabled")
    at.play("move 60,220", "click", "wait 300", "move 90,172", "click", "wait 500"); at.shot("8-disabled")
    at.play("move 140,220", "click", "wait 300", "move 90,172", "click", "wait 800"); at.shot("9-deleted")
    at.play("move 280,10", "click"); at.shot("10-page")
    at.play("move 284,220", "click"); at.heard(3)
    at.link.write(b"c:\\esim en\r"); at.heard(5); at.shot("11-english")
    at.play("key delete"); at.shot("12-english-delete")
    at.play("key esc", "key q"); at.heard(3)
    said = at.shell("c:\\esim list", b"notifications for")
    print(said)
    t.ok("the screen enabled, disabled and deleted: five are left, none enabled", said.count("disabled") == 5 and "  enabled" not in said, said)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    g = p.add_mutually_exclusive_group(required=True)
    g.add_argument("--qemu", action="store_true"); g.add_argument("--exec"); g.add_argument("--serial")
    for a in ("out", "lpac", "pysim", "certs"): p.add_argument("--" + a, required=True)
    p.add_argument("--python", default=sys.executable, help="the Python that has pysim's requirements")
    p.add_argument("--port", type=int, default=8017)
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
        at = Qemu(out, ident) if a.qemu else HostCard(a.exec, out, ident) if a.exec else Board(a.serial, out)
        t = Test(at, Between([f"{SERVER}=127.0.0.1:{a.port}"]), a.lpac, out)
        if not a.only_shots: scenario(t)
        if (a.shots or a.only_shots) and a.qemu: pictures(t)
    finally:
        server.kill()
        if at: at.close()
    print(f"\n{t.n} checks, {t.bad} failed")
    sys.exit(1 if t.bad else 0)


if __name__ == "__main__": main()
