#!/usr/bin/env python3
"""Exercise windowed display-list decoding across separate Windows processes.

Each process gets its own settings and save paths. The check proves that the
first rendered Dam frame contains geometry and does not walk a zero-filled
list; it does not compare pixels or certify the whole renderer.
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
BRANCH = re.compile(r"sl_dlb: DL d=\d+ w1=([0-9a-f]{8}).* -> ([0-9a-f]{8,16})")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--architecture", choices=("x86", "x64"), default="x64")
    parser.add_argument("--stage", type=int, default=33)
    parser.add_argument("--runs", type=int, default=20)
    parser.add_argument("--timeout", type=int, default=40)
    parser.add_argument("--frames", type=int, default=8)
    args = parser.parse_args()
    if args.runs < 1 or args.timeout < 1 or args.frames < 1:
        parser.error("runs, timeout, and frames must be positive")

    build = ROOT / "build" / ("win32" if args.architecture == "x86" else "win64")
    exe = build / "sightline.exe"
    rom = ROOT / "baserom.u.z64"
    if not exe.is_file() or not rom.is_file():
        parser.error("built executable and local compatible game file are required")
    report_dir = build / ("render-start-" + uuid.uuid4().hex[:8])
    report_dir.mkdir(parents=True)
    results = []
    failed = False
    for index in range(args.runs):
        run_dir = report_dir / f"run-{index + 1:02d}"
        run_dir.mkdir()
        env = os.environ.copy()
        env.update({
            "SL_ROM": str(rom),
            "SL_BOOT_LEVEL": str(args.stage),
            "SL_FRAMES": str(args.frames),
            "SL_RUN": "0",
            "SL_WINDOW": "1",
            "SL_AUDIO": "0",
            "SL_VI_CATCHUP": "0",
            "SL_RNG_SEED": "000000003231b8a1",
            "SL_DL_CENSUS": "1",
            "SL_CONFIG": str(run_dir / "settings.ini"),
            "SL_EEPROM_RW": str(run_dir / "eeprom.bin"),
        })
        # Unset, the asset-override and crash folders default to the player's
        # own %LOCALAPPDATA%\sightline (src/native/sl_asset_override.c,
        # src/platform/sl_main.c). Each run gets empty ones inside its run
        # folder instead, and inherited pack roots are dropped so the texture
        # and world-asset roots derive from that isolated folder as well.
        for name in ("SL_TEXPACK_ROOT", "SL_WORLDASSET_ROOT"):
            env.pop(name, None)
        for name, folder in (("SL_ASSET_OVERRIDE_DIR", "assets"), ("SL_CRASH_DIR", "crashes")):
            (run_dir / folder).mkdir()
            env[name] = str(run_dir / folder)
        # The Win32 build has no crash folder: without SL_CRASH_LOG it writes
        # /tmp/sightline-crash-<pid>.txt on the current drive (sl_crash_open
        # in src/platform/sl_main.c). Win64 keeps its crash-folder report.
        if args.architecture == "x86":
            env["SL_CRASH_LOG"] = str(run_dir / "crashes" / "crash-log.txt")
        else:
            env.pop("SL_CRASH_LOG", None)
        if args.frames <= 8:
            env["SL_DL_BRANCH_DBG"] = "1"
        else:
            env.pop("SL_DL_BRANCH_DBG", None)
        try:
            process = subprocess.run(
                [str(exe)], cwd=ROOT, env=env,
                stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                timeout=args.timeout, creationflags=subprocess.CREATE_NO_WINDOW,
            )
            code = process.returncode
            stdout, stderr = process.stdout, process.stderr
        except subprocess.TimeoutExpired as error:
            code = 124
            stdout, stderr = error.stdout or b"", error.stderr or b""
        (run_dir / "stdout.txt").write_bytes(stdout)
        (run_dir / "stderr.txt").write_bytes(stderr)
        lines = stderr.decode("utf-8", errors="replace").splitlines()
        frame_line = next((line for line in lines if "sl_dl: frame 1 " in line), "")
        frame = FRAME.search(frame_line)
        drawn_frames = [int(match.group(1)) for line in lines
                        if (match := re.search(r"sl_dl: frame (\d+) ", line))]
        last_drawn = max(drawn_frames, default=0)
        guard_stops = sum("sl_dlb: GUARD STOP" in line for line in lines)
        low_native = 0
        for line in lines:
            branch = BRANCH.search(line)
            if branch and int(branch.group(1), 16) < 0x10000000 and \
                    int(branch.group(1), 16) == int(branch.group(2), 16):
                low_native += 1
        # The game submits one display frame per two pumped 60 Hz VI frames.
        ok = code == 0 and guard_stops == 0 and frame is not None and \
            last_drawn >= args.frames // 2 - 60 and \
            int(frame.group(2)) > 0 and int(frame.group(3)) == 0 and \
            int(frame.group(4)) > 0 and int(frame.group(5)) == 0
        results.append({
            "run": index + 1, "exit": code, "frame": frame_line,
            "last_drawn_frame": last_drawn,
            "guard_stops": guard_stops, "low_native_list_targets": low_native,
            "passed": ok, "stderr": str(run_dir / "stderr.txt"),
        })
        if not ok:
            failed = True
        print(f"{args.architecture} run {index + 1}/{args.runs}: "
              f"{'OK' if ok else 'FAIL'} guards={guard_stops} "
              f"last-drawn={last_drawn} low-native={low_native}", flush=True)
    report = {
        "architecture": args.architecture, "stage": args.stage,
        "pumped_frames": args.frames,
        "rng_seed": "000000003231b8a1",
        "binary": str(exe), "sha256": hashlib.sha256(exe.read_bytes()).hexdigest(),
        "all_passed": not failed, "runs": results,
        "scope": "windowed display-list census; no pixel or cartridge parity",
    }
    path = report_dir / "report.json"
    path.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(f"evidence: {path}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
