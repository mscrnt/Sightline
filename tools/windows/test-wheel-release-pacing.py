#!/usr/bin/env python3
"""Measure Dam's transition from a 5 Hz wheel hold back to normal pacing.

The source's bounded SL_WHEEL_SLOW_PROBE stands in for the wheel predicate;
no player input or saved data is used. A real SDL window is opened briefly.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys


ROOT = Path(__file__).resolve().parents[2]


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--exe", type=Path, default=ROOT / "build/win64/sightline.exe")
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--timeout", type=int, default=35)
    p.add_argument("--render-fps", type=int, choices=(0, 240), default=0)
    args = p.parse_args()
    out = args.out.resolve()
    diag = (ROOT / "build/diag").resolve()
    if diag not in out.parents or out.exists():
        p.error("--out must be a new directory beneath build/diag")
    exe = args.exe.resolve()
    rom = ROOT / "baserom.u.z64"
    if not exe.is_file() or not rom.is_file():
        p.error("built game and owned ROM are required")
    out.mkdir(parents=True)
    for name in ("assets", "crashes", "appdata"):
        (out / name).mkdir()
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("SL_")}
    env.update({
        "SL_ROM": str(rom), "SL_BOOT_LEVEL": "33", "SL_FRAMES": "150",
        "SL_WINDOW": "1", "SL_AUDIO": "0", "SL_RUN": "0",
        "SL_WHEEL_SLOW_PROBE": "40-60", "SL_FPS": "60",
        "SL_RENDER_FPS": str(args.render_fps), "SL_VI_CATCHUP": "0",
        "SL_PRES_LOG": str(out / "presents.txt"),
        "SL_CONFIG": str(out / "settings.ini"),
        "SL_EEPROM_RW": str(out / "eeprom.bin"),
        "SL_ASSET_OVERRIDE_DIR": str(out / "assets"),
        "SL_CRASH_DIR": str(out / "crashes"),
        "SL_CRASH_LOG": str(out / "crashes/crash.txt"),
        "LOCALAPPDATA": str(out / "appdata"),
    })
    try:
        run = subprocess.run([str(exe)], cwd=ROOT, env=env, capture_output=True,
                             timeout=args.timeout, creationflags=subprocess.CREATE_NO_WINDOW)
        code, stdout, stderr = run.returncode, run.stdout, run.stderr
    except subprocess.TimeoutExpired as error:
        code, stdout, stderr = 124, error.stdout or b"", error.stderr or b""
    (out / "stdout.txt").write_bytes(stdout)
    (out / "stderr.txt").write_bytes(stderr)
    rows = []
    if (out / "presents.txt").is_file():
        for line in (out / "presents.txt").read_text().splitlines():
            match = re.match(r"^(\d+(?:\.\d+)?) R (\d+) ", line)
            if match:
                rows.append((float(match.group(1)), int(match.group(2))))
    # The probe counts game frames; the presentation log counts pumped frames
    # (two per game frame). Its release at game frame 61 is presented as 121.
    release_rows = [(rows[i][1], round(rows[i][0] - rows[i - 1][0], 3))
                    for i in range(1, len(rows)) if 117 <= rows[i][1] <= 129]
    held_interval = next((ms for frame, ms in release_rows if frame == 119), None)
    first_release_interval = next((ms for frame, ms in release_rows if frame == 121), None)
    report = {
        "tool": "tools/windows/test-wheel-release-pacing.py",
        "render_fps": args.render_fps,
        "exe_sha256": hashlib.sha256(exe.read_bytes()).hexdigest(),
        "exit": code, "regular_present_count": len(rows),
        "release_intervals_ms": release_rows,
        "last_held_interval_ms": held_interval,
        "first_released_interval_ms": first_release_interval,
        "probe_release_seen": b"SL_WHEEL_SLOW_PROBE RELEASE" in stderr,
    }
    report["result"] = "PASS" if code == 0 and report["probe_release_seen"] \
        and held_interval is not None and held_interval > 120 \
        and first_release_interval is not None and first_release_interval < 55 \
        and all(ms < 55 for frame, ms in release_rows if frame >= 121) \
        else "FAIL"
    (out / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"{report['result']}: exit={code}, release intervals={release_rows}, evidence={out}")
    return 0 if report["result"] == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
