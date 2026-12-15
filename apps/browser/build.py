#!/usr/bin/env python3
"""Build BROWSER.AXE, and the PC renderer brhost.exe.

    python apps/browser/build.py [--sdk DIR]     the .AXE
    python apps/browser/build.py --host          build/brhost.exe

--sdk picks the SDK headers the image is built against: the Touch-LCD-2.8B
runs the lcd28b line, whose gfx table has the glass (ABI 0.69 there), so for
that board pass its sdk/include.  BROWSER_HAVE_TLS is defined when the SDK
has net->tls_connect.
"""
import argparse
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
HERE = os.path.join(ROOT, "apps", "browser")
JSB = os.path.join(ROOT, "apps", "jsbench")
MINIZ = os.path.join(ROOT, "third_party", "miniz")
QJS = os.path.join(ROOT, "third_party", "quickjs-ng")
ENGINE = ["quickjs.c", "libregexp.c", "libunicode.c", "dtoa.c"]
# the same switches as JSBENCH (third_party/quickjs-ng/README.md says why)
ENGINE_DEFS = ["-D__DJGPP=1", "-DNDEBUG", "-DCONFIG_NO_FUNC_SOURCE=1",
               "-DCONFIG_ARENA_OFF=1", "-DCONFIG_LAZY_COMPILE=1"]
GEN = os.path.join(ROOT, "build", "browser", "gen")
MKAXE = os.path.join(ROOT, "tools", "mkaxe.py")
GCC = "xtensa-esp32s3-elf-gcc"

CORE = ["html.c", "css.c", "layout.c", "render.c", "font.c", "font_data.c", "url.c", "js.c"]


def gen_dom_js():
    """dom.js as a C string: build/browser/gen/dom_js.h"""
    os.makedirs(GEN, exist_ok=True)
    src = open(os.path.join(HERE, "dom.js"), encoding="utf-8").read()
    out = ["/* generated from apps/browser/dom.js by build.py - do not edit */",
           "static const char k_dom_js[] ="]
    in_comment = False
    for line in src.splitlines():
        # the .AXE has to fit on C:: no indentation, no comment lines
        line = line.strip()
        if in_comment:
            if "*/" in line:
                in_comment = False
            continue
        if line.startswith("/*"):
            in_comment = "*/" not in line
            continue
        if not line or line.startswith("//"):
            continue
        esc = line.replace("\\", "\\\\").replace('"', '\\"')
        out.append('    "' + esc + '\\n"')
    out.append(";")
    path = os.path.join(GEN, "dom_js.h")
    text = "\n".join(out) + "\n"
    if not os.path.exists(path) or open(path, encoding="utf-8").read() != text:
        open(path, "w", encoding="utf-8", newline="\n").write(text)


BOARD = ["browser.c", "net.c"]


def run(cmd):
    p = subprocess.run(cmd, capture_output=True, text=True)
    if p.returncode != 0:
        sys.stderr.write(p.stdout + p.stderr)
    return p.returncode


def build_board(sdk, opt):
    objdir = os.path.join(ROOT, "build", "browser")
    os.makedirs(objdir, exist_ok=True)
    tls = "tls_connect" in open(os.path.join(sdk, "argon", "abi.h"), encoding="utf-8").read()
    base = [GCC, "-c", opt, "-ffunction-sections", "-fdata-sections", "-fno-builtin",
            "-mlongcalls", "-Wall", "-Wno-unused-function", "-Wno-unused-variable",
            "-Wno-unused-but-set-variable", "-include", os.path.join(JSB, "prelude.h"),
            "-I", sdk, "-I", HERE, "-I", MINIZ, "-I", QJS, "-I", GEN, "-DMINIZ_NO_MALLOC", "-DMINIZ_NO_TIME",
            "-DMINIZ_NO_ARCHIVE_APIS", "-DMINIZ_NO_STDIO", "-DNDEBUG"] + (["-DBROWSER_HAVE_TLS=1"] if tls else [])
    gen_dom_js()
    # the bitmaps deflated: 335 KB of the .AXE otherwise (font/packfont.py)
    packed = os.path.join(GEN, "font_data_z.c")
    if not os.path.exists(packed) or os.path.getmtime(packed) < os.path.getmtime(os.path.join(HERE, "font_data.c")):
        if subprocess.call([sys.executable, os.path.join(HERE, "font", "packfont.py"),
                            os.path.join(HERE, "font_data.c"), packed]):
            return 1
    base += ["-DFONT_PACKED=1"]
    objs = []
    for name in ENGINE:
        # -Os: 200 KB less than -O2, and the .AXE must fit on the 1 MB C: drive
        obj = os.path.join(objdir, name[:-2] + "-os.o")
        if not os.path.exists(obj) or os.path.getmtime(obj) < os.path.getmtime(os.path.join(QJS, name)):
            print("cc", name)
            if run([GCC, "-c", "-Os", "-ffunction-sections", "-fdata-sections", "-fno-builtin", "-mlongcalls", "-w"]
                   + ENGINE_DEFS + ["-include", os.path.join(JSB, "prelude.h"), "-I", QJS,
                                    os.path.join(QJS, name), "-o", obj]):
                return 1
        objs.append(obj)
    srcs = [os.path.join(HERE, s) if s != "font_data.c" else packed for s in CORE + BOARD] + [
        os.path.join(JSB, "jsheap.c"), os.path.join(JSB, "fmt.c"), os.path.join(JSB, "port.c"),
        os.path.join(MINIZ, "miniz_tinfl.c")]
    for src in srcs:
        obj = os.path.join(objdir, os.path.basename(src)[:-2] + ".o")
        print("cc", os.path.basename(src))
        if run(base + [src, "-o", obj]):
            return 1
        objs.append(obj)
    obj = os.path.join(objdir, "onstack.o")
    if run([GCC, "-c", os.path.join(JSB, "onstack.S"), "-o", obj]):
        return 1
    objs.append(obj)
    shim = os.path.join(objdir, "libc_shim.o")
    if run([GCC, "-c", opt, "-ffunction-sections", "-fdata-sections", "-fno-builtin",
            "-mlongcalls", "-w", "-I", sdk, "-I", os.path.join(ROOT, "apps", "common", "libc"),
            os.path.join(ROOT, "apps", "common", "libc", "libc_shim.c"), "-o", shim]):
        return 1
    objs.append(shim)
    out = os.path.join("build", "apps", "BROWSER.AXE")
    cmd = [sys.executable, MKAXE, "--arch", "xtensa", "--gcc", GCC,
           "--libs", "c", "--libs", "m",
           "--ldflags=-Wl,--gc-sections -Wl,--allow-multiple-definition",
           "--keep-elf", os.path.join(ROOT, "build", "apps", "BROWSER.elf"),
           "-o", out] + objs
    print("link", out, "(TLS)" if tls else "(no TLS in this SDK)")
    return subprocess.call(cmd, cwd=ROOT)


def build_host(opt):
    gcc = os.environ.get("HOST_GCC", r"D:\dev\mingw64\bin\gcc.exe")
    out = os.path.join(ROOT, "build", "brhost.exe")
    gen_dom_js()
    objdir = os.path.join(ROOT, "build", "brhost")
    os.makedirs(objdir, exist_ok=True)
    objs = []
    for name in ENGINE:
        obj = os.path.join(objdir, name[:-2] + ".o")
        if not os.path.exists(obj) or os.path.getmtime(obj) < os.path.getmtime(os.path.join(QJS, name)):
            print("host cc", name)
            if subprocess.call([gcc, "-c", "-O2", "-w"] + ENGINE_DEFS[1:] +
                               ["-I", QJS, os.path.join(QJS, name), "-o", obj]):
                return 1
        objs.append(obj)
    srcs = [os.path.join(HERE, s) for s in CORE] + [os.path.join(HERE, "host", "brhost.c")]
    return subprocess.call([gcc, opt, "-g", "-Wall", "-Wno-unused-function",
                            "-Wno-unused-variable", "-Wno-unused-but-set-variable",
                            "-DJS_MEM_LIMIT=(64u<<20)", "-DJS_STACK_LIMIT=(1024u*1024u)",
                            "-I", HERE, "-I", QJS, "-I", GEN] + srcs + objs + ["-o", out, "-lm"])


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--host", action="store_true")
    ap.add_argument("--sdk", default=os.path.join(ROOT, "sdk", "include"))
    ap.add_argument("--opt", default="-O2")
    a = ap.parse_args()
    return build_host(a.opt) if a.host else build_board(os.path.abspath(a.sdk), a.opt)


if __name__ == "__main__":
    sys.exit(main())
