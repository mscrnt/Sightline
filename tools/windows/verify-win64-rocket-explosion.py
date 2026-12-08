#!/usr/bin/env python3
"""Exercise a visible rocket explosion and compare Win32/Win64 frames.

The seeded Facility shot is a bounded effect regression. It does not prove
correctness of every explosion type or recreate a player's mission history.
ROM-derived captures stay in the ignored build/diag directory.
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
PPM = re.compile(rb"\AP6\n(\d+) (\d+)\n255\n")
EXPECTED_ROM_SHA1 = "abe01e4aeb033b6c0836819f549c791b26cfde83"
SHOTS = 90
FIRE_REGION = (250, 150, 500, 450)


def read_ppm(path):
    data = path.read_bytes()
    match = PPM.match(data)
    if match is None or tuple(map(int, match.groups())) != (640, 480):
        raise ValueError(f"invalid capture dimensions: {path}")
    pixels = data[match.end():]
    if len(pixels) != 640 * 480 * 3:
        raise ValueError(f"invalid capture length: {path}")
    return data, pixels


def fire_pixels(pixels):
    left, top, right, bottom = FIRE_REGION
    count = 0
    for y in range(top, bottom):
        for x in range(left, right):
            offset = (y * 640 + x) * 3
            r, g, b = pixels[offset:offset + 3]
            count += r > 180 and g > 120 and b < 100
    return count


def run(label, binary, directory, pad):
    if not binary.is_file():
        raise FileNotFoundError(binary)
    directory.mkdir()
    env = {key: value for key, value in os.environ.items()
           if not key.upper().startswith("SL_")}
    env.update({
        "SL_ROM": str(ROOT / "baserom.u.z64"),
        "SL_BOOT_LEVEL": "34", "SL_BOOT_DIFFICULTY": "0",
        "SL_WEAPON": "rocketlauncher", "SL_CHEATS": "invincible,maxammo",
        "SL_FRAMES": "460", "SL_RUN": "0", "SL_WINDOW": "1",
        "SL_WINDOW_POS": "-2000,-2000", "SL_WINDOW_SIZE": "640x480",
        "SL_AUDIO": "0", "SL_RNG_SEED": "000000003231b8a1",
        "SL_VI_CATCHUP": "0", "SL_FPS": "0",
        "SL_BOOT_ELAPSED_FRAMES": "0",
        "SL_TELEPORT": "1", "SL_TELEPORT_X": "8073.664",
        "SL_TELEPORT_Y": "-310.936", "SL_TELEPORT_Z": "-4165.992",
        "SL_TELEPORT_THETA": "280.2", "SL_TELEPORT_VERTA": "0.95",
        "SL_TELEPORT_ROOM": "67",
        "SL_PAD_VIRTUAL": "xbox", "SL_PAD_SCRIPT": str(pad),
        "SL_SHOT": str(directory / "shot"), "SL_SHOT_FIRST": "250",
        "SL_SHOT_LAST": "430", "SL_SHOT_EVERY": "2",
        "SL_CONFIG": str(directory / "settings.ini"),
        "SL_EEPROM_RW": str(directory / "eeprom.bin"),
    })
    process = subprocess.run([str(binary)], cwd=ROOT, env=env,
                             capture_output=True, timeout=120,
                             creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    (directory / "stdout.txt").write_bytes(process.stdout)
    (directory / "stderr.txt").write_bytes(process.stderr)
    if process.returncode:
        raise RuntimeError(f"{label} exited {process.returncode}")
    if b"SL_PAD_SCRIPT step 1" not in process.stderr:
        raise RuntimeError(f"{label} did not apply the fire input")
    if not re.search(rb"sl_cheat: weapon \d+ requested", process.stderr):
        raise RuntimeError(f"{label} did not equip the rocket launcher")
    shots = sorted(directory.glob("shot-*.ppm"))
    if len(shots) != SHOTS:
        raise RuntimeError(f"{label} captured {len(shots)} frames; expected {SHOTS}")
    captures = [read_ppm(path) for path in shots]
    fire = [fire_pixels(pixels) for _, pixels in captures]
    if fire[0] != 0 or max(fire[60:]) < 1000:
        raise RuntimeError(f"{label} did not show the expected visible blast")
    return {"binary": str(binary),
            "binary_sha256": hashlib.sha256(binary.read_bytes()).hexdigest(),
            "frame_sha256": [hashlib.sha256(data).hexdigest() for data, _ in captures],
            "fire_pixels": fire}, captures


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--x86-exe", required=True, type=Path)
    parser.add_argument("--x64-exe", required=True, type=Path)
    parser.add_argument("--evidence-root", type=Path)
    args = parser.parse_args()
    rom = ROOT / "baserom.u.z64"
    if not rom.is_file() or hashlib.sha1(rom.read_bytes()).hexdigest() != EXPECTED_ROM_SHA1:
        raise SystemExit("compatible local USA game file with expected hash is required")
    out = args.evidence_root or ROOT / "build/diag" / ("rocket-effect-" + uuid.uuid4().hex[:12])
    out.mkdir(parents=True, exist_ok=False)
    pad = out / "fire.txt"
    pad.write_text("0 0 0 0 0 0 0\n270 0 0 0 0 0 1\n276 0 0 0 0 0 0\n",
                   encoding="ascii")
    try:
        x86, left = run("Win32", args.x86_exe.resolve(), out / "x86", pad.resolve())
        x64, right = run("Win64", args.x64_exe.resolve(), out / "x64", pad.resolve())
        differing = [i for i, (a, b) in enumerate(zip(left, right)) if a[0] != b[0]]
        report = {"scope": "seeded Facility rocket blast; not all explosion types",
                  "rom_sha1": EXPECTED_ROM_SHA1,
                  "input_sha256": hashlib.sha256(pad.read_bytes()).hexdigest(),
                  "capture_count": SHOTS, "fire_region": FIRE_REGION,
                  "x86": x86, "x64": x64, "differing_frames": differing,
                  "passed": not differing}
        (out / "report.json").write_text(json.dumps(report, indent=2) + "\n",
                                         encoding="utf-8")
        print(f"visible rocket blast: {SHOTS - len(differing)}/{SHOTS} identical frames")
        print(f"evidence: {out / 'report.json'}")
        return 0 if not differing else 1
    except (OSError, RuntimeError, ValueError, subprocess.TimeoutExpired) as error:
        print(f"rocket effect check failed: {error}; evidence: {out}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
