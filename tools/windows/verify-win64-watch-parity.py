#!/usr/bin/env python3
"""Replay the recorded Frigate watch and compare Win32/Win64 captures.

The trace opens Bond's watch through normal recorded input. ROM-derived images
and logs remain under ignored build/win64; the repository stores only the test.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import uuid


ROOT = Path(__file__).resolve().parents[2]
INPUT = ROOT / "tools/trace/inputs/frigate.input"
EEPROM = ROOT / "tools/trace/inputs/frigate.eeprom"
PPM = re.compile(rb"\AP6\n(\d+) (\d+)\n255\n")


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def image(path):
    data = path.read_bytes()
    header = PPM.match(data)
    if header is None:
        raise ValueError(f"invalid PPM: {path}")
    width, height = map(int, header.groups())
    pixels = data[header.end():]
    if len(pixels) != width * height * 3:
        raise ValueError(f"invalid PPM size: {path}")
    return width, height, pixels


def run(arch, folder, diag=None):
    exe = (ROOT / "build" / "diag" / diag / "sightline.exe") if diag else ROOT / "build" / ("win32" if arch == "x86" else "win64") / "sightline.exe"
    if not exe.is_file():
        raise FileNotFoundError(exe)
    folder.mkdir()
    shutil.copyfile(EEPROM, folder / "eeprom.bin")
    env = {key: value for key, value in os.environ.items() if not key.startswith("SL_")}
    env.update({
        "SL_ROM": str(ROOT / "baserom.u.z64"),
        "SL_BOOT_LEVEL": "26",
        "SL_INPUT": str(INPUT),
        "SL_FRAMES": "1800",
        "SL_RUN": "0",
        "SL_WINDOW": "1",
        "SL_WINDOW_SIZE": "640x480",
        "SL_AUDIO": "0",
        "SL_VI_CATCHUP": "0",
        "SL_RNG_SEED": "000000003231b8a1",
        "SL_SHOT": str(folder / "shot"),
        "SL_SHOT_READ_FIRST": "790",
        "SL_SHOT_READ_LAST": "850",
        "SL_SHOT_EVERY": "8",
        "SL_CONFIG": str(folder / "settings.ini"),
        "SL_EEPROM_RW": str(folder / "eeprom.bin"),
    })
    proc = subprocess.run([str(exe)], cwd=ROOT, env=env, capture_output=True,
                          timeout=60, creationflags=subprocess.CREATE_NO_WINDOW)
    (folder / "stderr.txt").write_bytes(proc.stderr)
    if proc.returncode:
        raise RuntimeError(f"{arch} exited {proc.returncode}: {folder / 'stderr.txt'}")
    shots = sorted(folder.glob("shot-*.ppm"))
    if len(shots) != 8:
        raise RuntimeError(f"{arch} produced {len(shots)} watch captures, expected 8")
    return {"binary_sha256": digest(exe),
            "capture_sha256": [digest(path) for path in shots]}, shots


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--x86-diag", help="name of isolated build/diag directory with the Win32 executable")
    parser.add_argument("--x64-diag", help="name of isolated build/diag directory with the Win64 executable")
    args = parser.parse_args()
    if not (ROOT / "baserom.u.z64").is_file() or not INPUT.is_file() or not EEPROM.is_file():
        print("local compatible game file and recorded Frigate fixture required", file=sys.stderr)
        return 1
    out_root = ROOT / "build" / "diag" / args.x64_diag if args.x64_diag else ROOT / "build/win64"
    out = out_root / ("watch-parity-" + uuid.uuid4().hex[:8])
    out.mkdir(parents=True)
    try:
        x86, left = run("x86", out / "x86", args.x86_diag)
        x64, right = run("x64", out / "x64", args.x64_diag)
        differences = []
        for a, b in zip(left, right):
            left_image, right_image = image(a), image(b)
            if left_image[:2] != right_image[:2]:
                raise ValueError(f"capture dimensions differ: {a.name}")
            differences.append(sum(x != y for x, y in zip(left_image[2], right_image[2])))
        result = {
            "fixture": "frigate watch, input reads 790..850",
            "input_sha256": digest(INPUT), "eeprom_sha256": digest(EEPROM),
            "x86": x86, "x64": x64, "different_channels": differences,
            "passed": all(count == 0 for count in differences),
        }
        report = out / "report.json"
        report.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
        print(f"watch frames: {len(differences)}; differing channels: {differences}; "
              f"{'PASS' if result['passed'] else 'FAIL'}")
        print(f"evidence: {report}")
        return 0 if result["passed"] else 1
    except (OSError, ValueError, RuntimeError, subprocess.TimeoutExpired) as error:
        print(f"watch parity failed: {error}; evidence: {out}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
