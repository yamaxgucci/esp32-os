#!/usr/bin/env python3
"""Runs MUSICGEN.AXE in QEMU with nobody at the desk and photographs it.

    python apps/musicgen/host/qemushot.py OUTDIR [FLASH.BIN] [cost|wav]

`wav` renders six pieces to a card image, OUTDIR/card.img; tools/fatget.py takes them out.  `cost` takes no pictures: it counts the instructions the music needs instead
(QEMU's icount: one instruction is one nanosecond), style by style.

From the root of the tree, after `argon test ver` has built the firmware and
its flash image, and `argon apps --only MUSICGEN.AXE KBDVIRT.SYS MOUSEVIRT.SYS`.
Needs no window: the pictures come from QEMU's own monitor, so it works on a
machine reached over ssh.  Uses a copy of the flash image, in OUTDIR.
"""
import glob, os, re, shutil, socket, subprocess, sys, time

cost, wav = "cost" in sys.argv[2:], "wav" in sys.argv[2:]
src = next((a for a in sys.argv[2:] if a not in ("cost", "wav")), "build/qemu_flash.bin")
out = os.path.abspath(sys.argv[1]); os.makedirs(out, exist_ok=True)
idf = os.environ.get("IDF_TOOLS_PATH", r"D:\Espressif\tools")
qemu = glob.glob(idf + r"\tools\qemu-xtensa\*\qemu\bin\qemu-system-xtensa.exe")[-1]
py = glob.glob(idf + r"\python_env\*\Scripts\python.exe")[-1]
cfg = os.path.join(out, "SYSTEM.CFG")
open(cfg, "w").write("[modules]\ndevice = c:\\drv\\kbdvirt.sys\ndevice = c:\\drv\\mousevirt.sys\n")
img = os.path.join(out, "sysfs.bin")
subprocess.run([py, "tools/mksysfs.py", "--board", "none", "--partitions", "partitions.csv", "--display", "panel", "--display-size", "320x240", "--out", img,
                "--add", cfg + "=SYSTEM.CFG", "--add", "build/apps/KBDVIRT.SYS=drv/kbdvirt.sys", "--add", "build/apps/MOUSEVIRT.SYS=drv/mousevirt.sys",
                "--add", "build/apps/MUSICGEN.AXE=MUSICGEN.AXE"], check=True)
flash, efuse = os.path.join(out, "flash.bin"), os.path.join(out, "efuse.bin")
shutil.copy(src, flash); shutil.copy(os.path.join(os.path.dirname(src), "qemu_efuse.bin"), efuse)
at = next(int(l.split(",")[3], 0) for l in open("partitions.csv") if l.startswith("sysfs"))
with open(flash, "r+b") as f: f.seek(at); f.write(open(img, "rb").read())

card = []
if wav:
    empty = os.path.join(out, "card"); os.makedirs(empty, exist_ok=True); open(os.path.join(empty, "README"), "w").write("musicgen\n")
    subprocess.run([py, "tools/mkfatimg.py", empty, "-o", os.path.join(out, "card.img")], check=True)
    card = ["-drive", "if=sd,format=raw,file=" + os.path.join(out, "card.img")]
CON, MON = (5688, 5689) if cost else (5686, 5687)
q = subprocess.Popen([qemu, "-M", "esp32s3,graphics=on", "-accel", "tcg,tb-size=64", "-m", "8M", "-drive", f"file={flash},if=mtd,format=raw",
    "-drive", f"file={efuse},if=none,format=raw,id=efuse", "-global", "driver=nvram.esp32s3.efuse,property=drive,value=efuse",
    "-global", "driver=timer.esp32s3.timg,property=wdt_disable,value=true", "-global", "driver=ssi_psram,property=is_octal,value=true",
    "-display", "none", "-monitor", f"tcp:127.0.0.1:{MON},server=on,wait=off", "-serial", f"tcp:127.0.0.1:{CON},server=on,wait=on",
    "-nic", "user,model=open_eth" + ("" if cost else ",hostfwd=tcp:127.0.0.1:5560-:5560,hostfwd=tcp:127.0.0.1:5561-:5561")]
    + (["-icount", "shift=0"] if cost else []) + card, cwd=os.path.dirname(qemu))
log = b""
def dial(port):
    for _ in range(60):
        try: s = socket.create_connection(("127.0.0.1", port), 2); s.settimeout(.2); return s
        except OSError: time.sleep(.25)
    raise SystemExit("cannot reach QEMU on %d" % port)
def listen(sec, until=None):
    global log
    t, mark = time.time(), len(log)
    while time.time() - t < sec:
        try: log += con.recv(65536)
        except socket.timeout: pass
        if until and until in log[mark:]: return True
    return until is None
n = 0
def shot(name):
    p = os.path.join(out, name + ".ppm").replace("\\", "/")
    mon.sendall(f'screendump "{p}"\n'.encode()); listen(1)
def play(*what): subprocess.run([py, "tools/inputplay.py", *what], timeout=60); listen(.5)
try:
    con, mon = dial(CON), dial(MON)
    if not listen(400 if cost else 90, b"\\>"): raise SystemExit("no prompt")
    listen(3)
    if cost or wav:
        for st, pl in ((0, 0), (0, 6), (1, 1), (2, 1), (3, 1), (4, 0)):
            to = f"a:\\M{st}{pl}.WAV sec=8" if wav else "t:\\m.wav sec=4"
            con.sendall(f"run c:\\MUSICGEN.AXE {to} style={st} place={pl} seed=4711 force=75\r".encode())
            listen(200, b"worst "); listen(3)
        raise SystemExit
    con.sendall(b"run c:\\MUSICGEN.AXE pcmnull style=0 place=0 seed=4711\r")
    listen(12); shot("1-start")
    play("home", "move 40,210", "click", "wait 9000"); shot("2-playing")
    play("move 90,100", "press", "glide 130,50", "release", "move 186,60", "click", "wait 4000"); shot("3-mood")
    play("move 100,10", "click", "wait 700"); shot("4-style")
    play("move 60,170", "click", "wait 5000"); shot("5-space")
    play("move 20,10", "click", "wait 400", "move 200,210", "click", "wait 2000"); shot("6-parts")
    play("key o", "wait 700"); shot("7-more")
    play("key n", "wait 200", "key q", "wait 200"); listen(6, b"worst turn"); listen(2)
    con.sendall(b"type c:\\cfg\\MUSICGEN.CFG\r"); listen(4)
finally:
    q.kill()
    open(os.path.join(out, "console.log"), "wb").write(log)
    print(log.decode("utf8", "replace")[-2500:])
