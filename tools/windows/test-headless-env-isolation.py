#!/usr/bin/env python3
"""Prove the game processes the Windows test runners start never fall back to
the player's own %LOCALAPPDATA%\\sightline.

Unset, SL_ASSET_OVERRIDE_DIR and SL_CRASH_DIR default to the player's folder
(src/native/sl_asset_override.c, src/platform/sl_main.c), and the texture and
world-asset roots derive from the asset-override folder. This test runs the
real launch code of smoke-stage-headless.py, verify-win64-render-start.py and
verify-win64-object-damage.py against a fake repository root whose
sightline.exe is headless-env-probe.c, a stand-in that only records the
environment it receives. The parent environment carries decoys for every one
of those variables, for SL_CRASH_LOG and for LOCALAPPDATA, so a runner that
inherits them, or leaves them unset, fails here.

Checks per runner: the asset-override and crash folders are set, exist before
the process starts and sit inside that run's own folder (the one holding its
SL_CONFIG); neither is the real or the decoy LOCALAPPDATA or an inherited
decoy; the pack roots are unset (smoke, render start: they derive from the
isolated folder) or the runner's own explicit repository packs (object
damage); the Win32 crash log (SL_CRASH_LOG; that build has no crash folder and
otherwise writes /tmp/sightline-crash-<pid>.txt on the current drive) is in the
run folder, and Win64 runs carry none, so they keep their crash-folder report;
SL_CONFIG and SL_EEPROM_RW stay in the run folder.

Writes only under --out, a new folder below build\\diag. The game file is
never read: the fake root holds a 16-byte placeholder.

usage: test-headless-env-isolation.py --out build/diag/<new> [--runners DIR]
"""

import argparse
import importlib.util
import os
from pathlib import Path
import subprocess
import sys


REPO = Path(__file__).resolve().parents[2]
GCC = Path(r"C:\msys64\mingw64\bin\x86_64-w64-mingw32-gcc.exe")
RUNNERS = ("smoke-stage-headless.py", "verify-win64-render-start.py",
           "verify-win64-object-damage.py")


def load(path, name):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def read_probe(folder):
    record = folder / "env-probe.txt"
    if not record.is_file():
        return None
    values = {}
    for line in record.read_text(encoding="utf-8", errors="replace").splitlines():
        key, sep, value = line.partition("=")
        values[key] = value if sep else None
    return values


def inside(path, folder):
    try:
        Path(path).resolve().relative_to(folder.resolve())
        return True
    except (ValueError, OSError):
        return False


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", required=True)
    parser.add_argument("--runners", default=str(REPO / "tools" / "windows"),
                        help="folder holding the three runner scripts under test")
    args = parser.parse_args()
    diag = (REPO / "build" / "diag").resolve()
    out = Path(args.out)
    out = (out if out.is_absolute() else REPO / out).resolve()
    if not inside(out, diag) or out == diag:
        parser.error("--out must be a folder below build/diag")
    if out.exists():
        parser.error(f"--out already exists: {out}")
    runners = Path(args.runners).resolve()
    out.mkdir(parents=True)

    fake = out / "fakeroot"
    probe = out / "headless-env-probe.exe"
    gcc_env = dict(os.environ)
    gcc_env["PATH"] = str(GCC.parent) + os.pathsep + gcc_env.get("PATH", "")
    built = subprocess.run([str(GCC), "-O2", "-Wall", "-Wextra", "-Werror", "-static",
                            str(REPO / "tools" / "windows" / "headless-env-probe.c"),
                            "-o", str(probe)], capture_output=True, text=True, env=gcc_env)
    if built.returncode != 0 or not probe.is_file():
        print(built.stdout + built.stderr)
        print("FAIL  probe did not compile")
        return 1
    for arch in ("win32", "win64"):
        (fake / "build" / arch).mkdir(parents=True)
        (fake / "build" / arch / "sightline.exe").write_bytes(probe.read_bytes())
    (fake / "baserom.u.z64").write_bytes(b"not a game file\n")

    real_lad = os.environ.get("LOCALAPPDATA", "")
    decoy = out / "decoy"
    decoys = {
        "SL_ASSET_OVERRIDE_DIR": decoy / "assets", "SL_CRASH_DIR": decoy / "crashes",
        "SL_TEXPACK_ROOT": decoy / "texpacks", "SL_WORLDASSET_ROOT": decoy / "worldassets",
        "LOCALAPPDATA": decoy / "lad", "SL_CRASH_LOG": decoy / "crash-log.txt",
    }
    for name, path in decoys.items():
        if name != "SL_CRASH_LOG":
            path.mkdir(parents=True)
        os.environ[name] = str(path)
    sys.path.insert(0, str(REPO / "tools" / "trace"))   # verify-win64-object-damage imports nativediff

    checks = []

    def check(ok, what):
        checks.append(bool(ok))
        print(f"{'ok  ' if ok else 'FAIL'}  {what}")

    def judge(label, arch, record, folder, packs):
        check(record is not None, f"{label}: the game process ran and recorded its environment")
        if record is None:
            return
        for name in ("SL_ASSET_OVERRIDE_DIR", "SL_CRASH_DIR"):
            value = record.get(name)
            check(value is not None and inside(value, folder) and record.get(f"isdir:{name}") == "1",
                  f"{label}: {name} is an existing folder inside the run folder ({value})")
            check(value is not None and not inside(value, decoy) and
                  not (real_lad and inside(value, Path(real_lad))),
                  f"{label}: {name} is neither inherited nor under LOCALAPPDATA")
        if packs is None:
            check(record.get("SL_TEXPACK_ROOT") is None and record.get("SL_WORLDASSET_ROOT") is None,
                  f"{label}: inherited pack roots dropped; they derive from the isolated folder")
        else:
            check(record.get("SL_TEXPACK_ROOT") == str(packs[0]) and
                  record.get("SL_WORLDASSET_ROOT") == str(packs[1]),
                  f"{label}: the runner's explicit pack roots are kept")
        log = record.get("SL_CRASH_LOG")
        if arch == "x86":
            check(log is not None and inside(log, folder),
                  f"{label}: the Win32 crash log is inside the run folder ({log})")
        else:
            check(log is None, f"{label}: no crash log path, so the Win64 crash-folder report is used")
        check(inside(record.get("SL_CONFIG") or "", folder) and inside(record.get("SL_EEPROM_RW") or "", folder)
              and record.get("SL_RUN") == "0",
              f"{label}: settings and save stay in the run folder; run capture off")

    # smoke-stage-headless.py: one run per architecture
    smoke = load(runners / RUNNERS[0], "sl_smoke_under_test")
    smoke.ROOT = fake
    for arch, folder in (("x86", "win32"), ("x64", "win64")):
        sys.argv = [RUNNERS[0], "--architecture", arch, "--stage", "33", "--frames", "1",
                    "--timeout", "30", "--tag", f"isolation-{arch}"]
        smoke.main()
        run = fake / "build" / folder / f"smoke-isolation-{arch}"
        judge(f"smoke {arch}", arch, read_probe(run), run, None)

    # verify-win64-render-start.py: one windowed run per architecture (the
    # probe opens no window)
    start = load(runners / RUNNERS[1], "sl_render_start_under_test")
    start.ROOT = fake
    for arch, build in (("x86", "win32"), ("x64", "win64")):
        sys.argv = [RUNNERS[1], "--architecture", arch, "--runs", "1", "--frames", "8", "--timeout", "30"]
        start.main()
        runs = sorted((fake / "build" / build).glob("render-start-*/run-01"))
        run = runs[0] if len(runs) == 1 else out / "missing-render-start-run"
        judge(f"render start {arch}", arch, read_probe(run), run, None)

    # verify-win64-object-damage.py: one capture; the probe takes no shots, so
    # capture() stops after the process exits, which is after the record
    damage = load(runners / RUNNERS[2], "sl_object_damage_under_test")
    damage.ROOT = fake
    script = out / "pad-script.txt"
    damage.pad_script(script)
    for arch, build in (("x86", "win32"), ("x64", "win64")):
        folder = out / f"object-damage-{arch}"
        try:
            damage.capture(arch, fake / "build" / build / "sightline.exe", folder, script, 30)
        except RuntimeError as error:
            print(f"      object damage stopped as expected without shots: {error}")
        judge(f"object damage {arch}", arch, read_probe(folder), folder,
              (fake / "texpacks", fake / "worldassets"))

    failed = checks.count(False)
    print(f"headless env isolation: {len(checks)} checks, {failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
