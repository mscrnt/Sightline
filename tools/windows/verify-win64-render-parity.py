#!/usr/bin/env python3
"""Compare one seeded campaign frame from the Win32 and Win64 renderers.

The pixel limits are a broad regression guard for missing geometry or texture,
not a claim of bit-exact rasterization or full gameplay/visual acceptance.
ROM-derived captures stay in the ignored build directory.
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
FRAME = re.compile(
    r"sl_dl: frame 1 cmds=(\d+) vtx=(\d+)\(rej=(\d+)\) "
    r"tris=(\d+) unknown=(\d+)"
)
PPM = re.compile(rb"\AP6\n(\d+) (\d+)\n255\n")
SEED = "000000003231b8a1"


def read_ppm(path):
    data = path.read_bytes()
    header = PPM.match(data)
    if header is None:
        raise ValueError(f"invalid binary PPM: {path}")
    width, height = map(int, header.groups())
    pixels = data[header.end():]
    if width <= 0 or height <= 0 or len(pixels) != width * height * 3:
        raise ValueError(f"invalid pixel count: {path}")
    return width, height, pixels


def run(arch, directory, rom, stage, exe=None):
    if exe is None:
        exe = ROOT / "build" / ("win32" if arch == "x86" else "win64") / "sightline.exe"
    if not exe.is_file():
        raise FileNotFoundError(exe)
    directory.mkdir()
    env = {key: value for key, value in os.environ.items() if not key.startswith("SL_")}
    env.update({
        "SL_ROM": str(rom),
        "SL_BOOT_LEVEL": str(stage),
        "SL_FRAMES": "160",
        "SL_RUN": "0",
        "SL_WINDOW": "1",
        "SL_WINDOW_SIZE": "640x480",
        "SL_AUDIO": "0",
        "SL_VI_CATCHUP": "0",
        "SL_RNG_SEED": SEED,
        "SL_DL_CENSUS": "1",
        "SL_SHOT": str(directory / "shot"),
        "SL_SHOT_EVERY": "100",
        "SL_SHOT_FIRST": "100",
        "SL_SHOT_LAST": "104",
        "SL_CONFIG": str(directory / "settings.ini"),
        "SL_EEPROM_RW": str(directory / "eeprom.bin"),
    })
    proc = subprocess.run(
        [str(exe)], cwd=ROOT, env=env, capture_output=True,
        timeout=90, creationflags=subprocess.CREATE_NO_WINDOW,
    )
    (directory / "stdout.txt").write_bytes(proc.stdout)
    (directory / "stderr.txt").write_bytes(proc.stderr)
    if proc.returncode != 0:
        raise RuntimeError(f"{arch} exited {proc.returncode}; see {directory / 'stderr.txt'}")
    lines = proc.stderr.decode("utf-8", errors="replace").splitlines()
    census_line = next((line for line in lines if "sl_dl: frame 1 " in line), "")
    census = FRAME.search(census_line)
    if census is None or int(census.group(3)) or int(census.group(5)):
        raise RuntimeError(f"{arch} has an incomplete frame-1 census: {census_line}")
    shots = list(directory.glob("shot-*.ppm"))
    if len(shots) != 1:
        raise RuntimeError(f"{arch} produced {len(shots)} captures, expected one")
    return {
        "architecture": arch,
        "binary_sha256": hashlib.sha256(exe.read_bytes()).hexdigest(),
        "census": census_line,
        "vertices": int(census.group(2)),
        "triangles": int(census.group(4)),
        "capture": str(shots[0]),
    }, read_ppm(shots[0])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stage", type=int, default=33)
    parser.add_argument("--x86-exe", type=Path,
                        help="isolated Win32 diagnostic executable")
    parser.add_argument("--x64-exe", type=Path,
                        help="isolated Win64 diagnostic executable")
    parser.add_argument("--evidence-root", type=Path,
                        help="directory for isolated captures and report")
    args = parser.parse_args()
    rom = ROOT / "baserom.u.z64"
    if not rom.is_file():
        raise SystemExit("a local compatible game file is required")
    out = (args.evidence_root if args.evidence_root is not None else
           ROOT / "build" / "win64" / ("render-parity-" + uuid.uuid4().hex[:8]))
    out.mkdir(parents=True, exist_ok=False)
    try:
        x86, a = run("x86", out / "x86", rom, args.stage, args.x86_exe)
        x64, b = run("x64", out / "x64", rom, args.stage, args.x64_exe)
        if a[:2] != b[:2]:
            raise ValueError(f"capture dimensions differ: {a[:2]} vs {b[:2]}")
        if x86["vertices"] != x64["vertices"] or x86["triangles"] != x64["triangles"]:
            raise ValueError("frame-1 vertex or triangle census differs")
        channel_error = 0
        changed = over_five = over_twenty = 0
        for index in range(0, len(a[2]), 3):
            pixel = [abs(a[2][index + c] - b[2][index + c]) for c in range(3)]
            peak = max(pixel)
            channel_error += sum(pixel)
            changed += peak > 0
            over_five += peak > 5
            over_twenty += peak > 20
        total = a[0] * a[1]
        mean_error = channel_error / (total * 3)
        result = {
            "seed": SEED,
            "stage": args.stage,
            "capture_window": [100, 104],
            "size": [a[0], a[1]],
            "x86": x86,
            "x64": x64,
            "changed_pixels": changed,
            "mean_channel_error": mean_error,
            "pixels_over_5": over_five,
            "pixels_over_20": over_twenty,
            "limits": {"mean_channel_error": 0.5, "fraction_over_5": 0.01,
                       "fraction_over_20": 0.001},
            "scope": "seeded campaign render regression guard; not exact pixel or gameplay parity",
        }
        result["passed"] = (mean_error <= 0.5 and over_five <= total * 0.01
                            and over_twenty <= total * 0.001)
        report = out / "report.json"
        report.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
        print(f"{a[0]}x{a[1]} changed={changed}/{total} mean={mean_error:.4f} "
              f">5={over_five} >20={over_twenty} "
              f"{'PASS' if result['passed'] else 'FAIL'}")
        print(f"evidence: {report}")
        return 0 if result["passed"] else 1
    except (OSError, ValueError, RuntimeError, subprocess.TimeoutExpired) as error:
        print(f"render parity failed: {error}; evidence directory: {out}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
