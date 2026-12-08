"""Build and run tools/windows/test-roomload-fail.c against the real room
loader (src/game/bg.c), bounded writer (src/game/tex.c) and wire expander
(src/native/sl_gfx_wire.c). No game, ROM or window.

The harness stubs the symbols on the room-load path. Every other symbol the
real objects reference is never reached by these checks; each gets a
placeholder definition generated here, so the objects link unchanged.

usage: roomloadtest.py <new or empty work directory> [--gcc <x86_64 gcc>]
                       [--bg <alternative bg.c>]
--bg builds the harness against another room loader, for example an earlier
revision, as a control: the failure checks are expected to fail on a loader
that marks a partially written room loaded.
Exit 0 when the harness passes.
"""
import argparse
import os
import re
import subprocess
import sys

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
GAME = ["-DVERSION_US", "-DLANG_US", "-DREFRESH_NTSC", "-DLEFTOVERDEBUG",
        "-DLEFTOVERSPECTRUM", "-DBUGFIX_R0", "-DBYTEMATCH", "-DTARGET_N64",
        "-D_LANGUAGE_C", "-m64", "-mno-ms-bitfields", "-std=gnu89",
        "-fno-toplevel-reorder", "-fms-extensions", "-fno-builtin", "-fno-common",
        "-w", "-O1", "-fno-strict-aliasing", "-I.", "-Iinclude", "-Iinclude/PR",
        "-Isrc", "-Isrc/game", "-Isrc/inflate", "-Isrc/libultra"]


def run(cmd, env):
    p = subprocess.run(cmd, cwd=REPO, env=env, capture_output=True, text=True)
    return p.returncode, p.stdout + p.stderr


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("work")
    ap.add_argument("--gcc", default=r"C:\msys64\mingw64\bin\gcc.exe")
    ap.add_argument("--bg", default="src/game/bg.c")
    a = ap.parse_args()
    work = os.path.abspath(a.work)
    os.makedirs(work, exist_ok=True)
    if os.listdir(work):
        print("work directory must be new or empty: %s" % work)
        return 2
    env = dict(os.environ)
    env["PATH"] = os.path.dirname(a.gcc) + os.pathsep + env.get("PATH", "")
    objs = []
    for src, flags in ((a.bg, GAME), ("src/game/tex.c", GAME),
                       ("tools/windows/test-roomload-fail.c", GAME),
                       ("src/native/sl_gfx_wire.c", ["-m64", "-O1", "-Isrc/native"])):
        o = os.path.join(work, os.path.basename(src) + ".o")
        rc, out = run([a.gcc] + flags + ["-c", src, "-o", o], env)
        if rc != 0:
            print("compile failed: %s\n%s" % (src, out[-2000:]))
            return 1
        objs.append(o)
    exe = os.path.join(work, "roomload.exe")
    rc, out = run([a.gcc, "-m64", "-o", exe] + objs, env)
    undef = sorted(set(re.findall(r"undefined reference to `([^']+)'", out)))
    # placeholders for symbols the checks never reach: large, aligned, zeroed
    stub = os.path.join(work, "placeholders.c")
    with open(stub, "w", newline="\n") as f:
        f.write("/* generated: symbols referenced by the real objects but not on the\n"
                " * room-load path these checks drive. */\n")
        for s in undef:
            if s == "stderr":
                continue
            f.write("char %s[4096] __attribute__((aligned(16)));\n" % s)
        if "stderr" in undef:
            f.write("#include <stdio.h>\n#undef stderr\nvoid *stderr;\n"
                    "__attribute__((constructor)) static void sl_set_stderr(void)\n"
                    "{ stderr = (void *) __acrt_iob_func(2); }\n")
    so = os.path.join(work, "placeholders.o")
    rc, out = run([a.gcc, "-m64", "-w", "-c", stub, "-o", so], env)
    if rc != 0:
        print("placeholder compile failed\n%s" % out[-2000:])
        return 1
    rc, out = run([a.gcc, "-m64", "-o", exe] + objs + [so], env)
    if rc != 0:
        print("link failed\n%s" % out[-3000:])
        return 1
    print("linked with %d placeholder symbol(s)" % len(undef))
    p = subprocess.run([exe], capture_output=True, text=True)
    sys.stdout.write(p.stdout)
    if p.stderr.strip():
        print("[stderr]\n" + p.stderr.strip())
    print("harness exit %d" % p.returncode)
    return p.returncode


if __name__ == "__main__":
    raise SystemExit(main())
