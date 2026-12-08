#!/usr/bin/env python3
"""Reproduce Facility tank damage and require exact Win32/Win64 pixels.

Builds both architectures from one source tree by default. The scripted input,
settings, saves and captures live only under ignored build/diag. This is a
native damage/render gate, not a replacement for cartridge trace-verify.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import uuid


ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools/trace"))
from nativediff import load_native  # noqa: E402

EXPECTED_ROM_SHA1 = "abe01e4aeb033b6c0836819f549c791b26cfde83"
PPM_HEADER = re.compile(rb"\AP6\n(\d+) (\d+)\n255\n")
FRAME_COUNT = 17
TANK_REGION = (240, 80, 360, 340)


def digest_file(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def source_digest():
    """Detect source edits between the two architecture builds."""
    digest = hashlib.sha256()
    paths = sorted(path for folder in (ROOT / "src", ROOT / "include")
                   for path in folder.rglob("*") if path.is_file() and
                   path.suffix in (".c", ".h"))
    paths.append(ROOT / "tools/windows/build.ps1")
    for path in paths:
        digest.update(path.relative_to(ROOT).as_posix().encode())
        digest.update(b"\0")
        digest.update(path.read_bytes())
    return digest.hexdigest()


def read_ppm(path):
    data = path.read_bytes()
    header = PPM_HEADER.match(data)
    if header is None:
        raise ValueError(f"invalid PPM header: {path}")
    width, height = map(int, header.groups())
    pixels = data[header.end():]
    if (width, height) != (640, 480) or len(pixels) != width * height * 3:
        raise ValueError(f"invalid PPM dimensions or length: {path}")
    return pixels


def changed_pixels(left, right, region=None):
    if len(left) != len(right):
        raise ValueError("different image lengths")
    xmin, ymin, xmax, ymax = region or (0, 0, 640, 480)
    changed = 0
    for y in range(ymin, ymax):
        for x in range(xmin, xmax):
            index = (y * 640 + x) * 3
            if left[index:index + 3] != right[index:index + 3]:
                changed += 1
    return changed


def build(arch, name, log, timeout):
    command = ["powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass",
               "-File", str(ROOT / "tools/windows/build.ps1"),
               "-Architecture", arch, "-DiagOut", name]
    with log.open("wb") as output:
        result = subprocess.run(command, cwd=ROOT, stdout=output,
                                stderr=subprocess.STDOUT, timeout=timeout,
                                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    if result.returncode:
        raise RuntimeError(f"{arch} build exited {result.returncode}; see {log}")
    binary = ROOT / "build/diag" / name / "sightline.exe"
    if not binary.is_file():
        raise RuntimeError(f"{arch} build produced no {binary}")
    return binary


def pad_script(path):
    # The recorded Facility test fires RT at this fixed pose every 12 frames.
    steps = ["0 0 0 0 0 0 0"]
    steps.extend(f"{frame} 0 0 0 0 0 {int((frame - 120) % 12 == 0)}"
                 for frame in range(120, 835, 6))
    path.write_text("\n".join(steps) + "\n", encoding="ascii")


def capture(arch, binary, folder, script, timeout):
    folder.mkdir()
    env = {key: value for key, value in os.environ.items()
           if not key.upper().startswith("SL_")}
    env.update({
        "SL_ROM": str(ROOT / "baserom.u.z64"),
        "SL_BOOT_LEVEL": "34", "SL_BOOT_DIFFICULTY": "0",
        "SL_CHEATS": "invincible,invisible,maxammo",
        "SL_WINDOW": "1", "SL_WINDOW_SIZE": "640x480",
        "SL_WINDOW_POS": "-2000,-2000", "SL_AUDIO": "0",
        "SL_WORLDASSET_ROOT": str(ROOT / "worldassets"),
        "SL_TEXPACK_ROOT": str(ROOT / "texpacks"),
        "SL_RNG_SEED": "ffffffff97b3f64d", "SL_RUN": "0", "SL_FRAMES": "440",
        "SL_TELEPORT": "1", "SL_TELEPORT_X": "8073.664",
        "SL_TELEPORT_Y": "-310.936", "SL_TELEPORT_Z": "-4165.992",
        "SL_TELEPORT_THETA": "280.2", "SL_TELEPORT_VERTA": "0.95",
        "SL_TELEPORT_ROOM": "67", "SL_PAD_VIRTUAL": "xbox",
        "SL_PAD_SCRIPT": str(script), "SL_FPS": "0", "SL_VI_CATCHUP": "0",
        "SL_SHOT": str(folder / "shot"), "SL_SHOT_FIRST": "100",
        "SL_SHOT_LAST": "440", "SL_SHOT_EVERY": "20",
        "SL_CONFIG": str(folder / "settings.ini"),
        "SL_EEPROM_RW": str(folder / "eeprom.bin"),
        "SL_TRACE_OUT": str(folder / "state.bin"),
    })
    # Unset, the asset-override and crash folders default to the player's own
    # %LOCALAPPDATA%\sightline (src/native/sl_asset_override.c,
    # src/platform/sl_main.c). Each capture gets empty ones inside its own
    # folder; the pack roots above stay explicit.
    for name, sub in (("SL_ASSET_OVERRIDE_DIR", "assets"), ("SL_CRASH_DIR", "crashes")):
        (folder / sub).mkdir()
        env[name] = str(folder / sub)
    # The Win32 build has no crash folder: without SL_CRASH_LOG it writes
    # /tmp/sightline-crash-<pid>.txt on the current drive (sl_crash_open in
    # src/platform/sl_main.c). Win64 keeps its crash-folder report.
    if arch == "x86":
        env["SL_CRASH_LOG"] = str(folder / "crashes" / "crash-log.txt")
    result = subprocess.run([str(binary)], cwd=ROOT, env=env,
                            capture_output=True, timeout=timeout,
                            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    (folder / "stdout.txt").write_bytes(result.stdout)
    (folder / "stderr.txt").write_bytes(result.stderr)
    if result.returncode:
        raise RuntimeError(f"{arch} capture exited {result.returncode}; see {folder}")
    if b"SL_PAD_SCRIPT step" not in result.stderr:
        raise RuntimeError(f"{arch} did not apply scripted input; see {folder}")
    shots = sorted(folder.glob("shot-*.ppm"))
    if len(shots) != FRAME_COUNT:
        raise RuntimeError(f"{arch} captured {len(shots)} frames, expected {FRAME_COUNT}")
    return shots


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--prebuilt-x86", type=Path)
    parser.add_argument("--prebuilt-x64", type=Path)
    parser.add_argument("--build-timeout", type=int, default=300)
    parser.add_argument("--capture-timeout", type=int, default=120)
    args = parser.parse_args()
    if (args.prebuilt_x86 is None) != (args.prebuilt_x64 is None):
        parser.error("supply both prebuilt binaries, or neither to build fresh")
    if args.build_timeout < 1 or args.capture_timeout < 1:
        parser.error("timeouts must be positive")
    rom = ROOT / "baserom.u.z64"
    if not rom.is_file() or hashlib.sha1(rom.read_bytes()).hexdigest() != EXPECTED_ROM_SHA1:
        parser.error("a compatible USA game file is required at baserom.u.z64")
    out = ROOT / "build/diag" / ("object-damage-gate-" + uuid.uuid4().hex[:10])
    out.mkdir(parents=True)
    report = {"scenario": "Facility tank-room damage", "output": str(out),
              "source_sha256_before": source_digest(), "passed": False}
    try:
        script = out / "fire-rt.txt"
        pad_script(script)
        report["input_sha256"] = digest_file(script)
        if args.prebuilt_x86 is None:
            binaries = {}
            for arch in ("x86", "x64"):
                name = f"object-damage-{out.name[-10:]}-{arch}"
                binaries[arch] = build(arch, name, out / f"build-{arch}.log",
                                       args.build_timeout)
        else:
            binaries = {"x86": args.prebuilt_x86.resolve(),
                        "x64": args.prebuilt_x64.resolve()}
            if any(not path.is_file() for path in binaries.values()):
                raise ValueError("a prebuilt binary does not exist")
        report["source_sha256_after"] = source_digest()
        if report["source_sha256_before"] != report["source_sha256_after"]:
            raise RuntimeError("source changed during paired build")
        report["binaries"] = {arch: {"path": str(path), "sha256": digest_file(path)}
                              for arch, path in binaries.items()}
        report["built_fresh"] = args.prebuilt_x86 is None
        shots = {arch: capture(arch, binary, out / arch, script,
                               args.capture_timeout)
                 for arch, binary in binaries.items()}
        differences = []
        for x86, x64 in zip(shots["x86"], shots["x64"]):
            if x86.name != x64.name:
                raise RuntimeError("capture names differ")
            differences.append(changed_pixels(read_ppm(x86), read_ppm(x64)))
        before = read_ppm(shots["x86"][7])
        after = read_ppm(shots["x86"][8])
        damage_transition = changed_pixels(before, after, TANK_REGION)
        states = {arch: load_native(str(out / arch / "state.bin"))
                  for arch in binaries}
        first_state_difference = next((index for index, pair in enumerate(
            zip(states["x86"], states["x64"])) if pair[0] != pair[1]), None)
        state_ticks = {arch: len(ticks) for arch, ticks in states.items()}
        report.update({"frames": FRAME_COUNT, "different_pixels_by_frame": differences,
                       "tank_region_change_at_damage": damage_transition,
                       "state_ticks": state_ticks,
                       "first_state_difference": first_state_difference,
                       "passed": max(differences) == 0 and damage_transition >= 5000
                       and state_ticks["x86"] == state_ticks["x64"]
                       and state_ticks["x86"] >= 200
                       and first_state_difference is None})
        print(f"Facility tank: {FRAME_COUNT} frames; max cross-architecture pixel "
              f"difference={max(differences)}; damage transition={damage_transition}; "
              f"state ticks={state_ticks}; first state difference={first_state_difference}; "
              f"{'PASS' if report['passed'] else 'FAIL'}")
    except (OSError, ValueError, RuntimeError, subprocess.TimeoutExpired) as error:
        report["error"] = str(error)
        print(f"Facility tank gate failed: {error}", file=sys.stderr)
    (out / "report.json").write_text(json.dumps(report, indent=2) + "\n",
                                     encoding="utf-8")
    print(f"evidence: {out / 'report.json'}")
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    sys.exit(main())
