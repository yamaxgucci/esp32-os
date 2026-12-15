#!/usr/bin/env python3
"""Build JSBENCH.AXE (QuickJS-ng on the board) and, with --host, jsbench.exe.

QuickJS-ng (MIT) lives in third_party/quickjs-ng as a modified copy; its
README lists the changes.

    python apps/jsbench/build.py            build the .AXE
    python apps/jsbench/build.py --host     the same program for the PC
"""
import argparse
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
QJS = os.path.join(ROOT, "third_party", "quickjs-ng")
HERE = os.path.join(ROOT, "apps", "jsbench")
MKAXE = os.path.join(ROOT, "tools", "mkaxe.py")
GCC = "xtensa-esp32s3-elf-gcc"

ENGINE = ["quickjs.c", "libregexp.c", "libunicode.c", "dtoa.c"]

# __DJGPP is QuickJS-ng's switch for "no threads, no atomics, gettimeofday":
# exactly the shape of an ArgonOS process.  Nothing else in the engine reads it.
# Defines for the engine; third_party/quickjs-ng/README.md says what each
# CONFIG_* switch changes and why.  __DJGPP is QuickJS-ng's own switch for
# "no threads, no atomics, gettimeofday": exactly the shape of an ArgonOS
# process.
ENGINE_DEFS = ["-D__DJGPP=1", "-DNDEBUG", "-DCONFIG_NO_FUNC_SOURCE=1",
               "-DCONFIG_ARENA_OFF=1", "-DCONFIG_LAZY_COMPILE=1"]


def compile_one(cmd):
    p = subprocess.run(cmd, capture_output=True, text=True)
    if p.returncode != 0:
        sys.stderr.write(p.stdout + p.stderr)
    return p.returncode


def build_board(opt):
    objdir = os.path.join(ROOT, "build", "jsbench")
    os.makedirs(objdir, exist_ok=True)
    base = [GCC, "-c", opt, "-ffunction-sections", "-fdata-sections",
            "-fno-builtin", "-mlongcalls", "-w"]
    objs = []
    for name in ENGINE:
        obj = os.path.join(objdir, name[:-2] + ".o")
        cmd = base + ENGINE_DEFS + ["-include", os.path.join(HERE, "prelude.h"),
                                    "-I", QJS, os.path.join(QJS, name), "-o", obj]
        print("cc", name)
        if compile_one(cmd):
            return 1
        objs.append(obj)
    for src, inc in ((os.path.join(HERE, "jsbench.c"), [QJS]),
                     (os.path.join(HERE, "jsheap.c"), []),
                     (os.path.join(HERE, "fmt.c"), []),
                     (os.path.join(HERE, "port.c"), [])):
        obj = os.path.join(objdir, os.path.basename(src)[:-2] + ".o")
        cmd = base + ["-include", os.path.join(HERE, "prelude.h"),
                      "-I", os.path.join(ROOT, "sdk", "include")]
        for i in inc:
            cmd += ["-I", i]
        print("cc", os.path.basename(src))
        if compile_one(cmd + [src, "-o", obj]):
            return 1
        objs.append(obj)
    onstack = os.path.join(objdir, "onstack.o")
    print("as onstack.S")
    if compile_one([GCC, "-c", os.path.join(HERE, "onstack.S"), "-o", onstack]):
        return 1
    objs.append(onstack)
    shim = os.path.join(objdir, "libc_shim.o")
    print("cc libc_shim.c")
    if compile_one(base + ["-I", os.path.join(ROOT, "sdk", "include"),
                           "-I", os.path.join(ROOT, "apps", "common", "libc"),
                           os.path.join(ROOT, "apps", "common", "libc",
                                        "libc_shim.c"), "-o", shim]):
        return 1
    objs.append(shim)

    out = os.path.join("build", "apps", "JSBENCH.AXE")
    cmd = [sys.executable, MKAXE, "--arch", "xtensa", "--gcc", GCC,
           "--libs", "c", "--libs", "m",
           "--ldflags=-Wl,--gc-sections -Wl,--allow-multiple-definition",
           "--keep-elf", os.path.join(ROOT, "build", "apps", "JSBENCH.elf"),
           "-o", out] + objs
    print("link", out)
    return subprocess.call(cmd, cwd=ROOT)


def build_host(opt):
    gcc = os.environ.get("HOST_GCC", r"D:\dev\mingw64\bin\gcc.exe")
    out = os.path.join(ROOT, "build", "jsbench-host.exe")
    srcs = [os.path.join(QJS, n) for n in ENGINE] + [os.path.join(HERE, "jsbench.c"), os.path.join(HERE, "jsheap.c")]
    cmd = [gcc, opt, "-w", "-DJSBENCH_HOST=1", "-DNDEBUG"] + ENGINE_DEFS[1:] + ["-I", QJS] + srcs + [
        "-o", out, "-lm"]
    print("host", out)
    return subprocess.call(cmd)


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--host", action="store_true", help="build for the PC")
    ap.add_argument("--opt", default="-O2",
                    help="optimisation level (default -O2: this is a "
                         "speed measurement)")
    args = ap.parse_args()
    return build_host(args.opt) if args.host else build_board(args.opt)


if __name__ == "__main__":
    sys.exit(main())
