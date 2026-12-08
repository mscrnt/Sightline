#!/usr/bin/env python3
"""Take a scripted bug mark on a level frame and after a mission ends.

Two isolated windowed processes boot Bunker 1 (stage 9) with the same seed:

  level  teleported into room 4, marked at display frame 300 - a level frame.
  exit   teleported outside the exit door into room 30, which ends the mission
         within about a second; marked at display frame 600, by which point
         the title stage (90) has loaded.

The exit arm is the regression for the mark writer reading the title stage's
placeholder player record: before the guard in src/native/sl_game_query.c it
faulted after writing the .bmp and before the .txt. Each arm passes only if the
process exits 0, writes mark-001.txt and mark-001.bmp, leaves no crash report,
and the record names the stage the arm expects. No pixel or cartridge parity is
checked.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import uuid


ROOT = Path(__file__).resolve().parents[2]
SEED = "ffffffffd04bce29"
POSE = {"SL_TELEPORT": "1", "SL_TELEPORT_X": "-6.044", "SL_TELEPORT_Y": "532.284",
        "SL_TELEPORT_THETA": "179.250", "SL_TELEPORT_VERTA": "-11.650"}
ARMS = (
    ("level", {"SL_TELEPORT_Z": "-2453.588", "SL_TELEPORT_ROOM": "4",
               "SL_MARK_AT": "300", "SL_FRAMES": "700"},
     ("stage-id            9 ", "player-room         4 ")),
    ("exit", {"SL_TELEPORT_Z": "-2700", "SL_TELEPORT_ROOM": "30",
              "SL_MARK_AT": "600", "SL_FRAMES": "1400"},
     ("NO LEVEL RUNNING - the mark was taken on stage 90,",)),
)


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--architecture", choices=("x86", "x64"), default="x64")
    parser.add_argument("--diag", help="one build/diag directory name for an isolated build")
    parser.add_argument("--timeout", type=int, default=120)
    parser.add_argument("--window-pos", help="X,Y for the game window (SL_WINDOW_POS)")
    args = parser.parse_args()
    if args.diag and (not args.diag.isascii() or not args.diag.replace("-", "").isalnum()):
        parser.error("diag must be one ASCII directory name")
    target = (ROOT / "build" / "diag" / args.diag if args.diag else
              ROOT / "build" / ("win64" if args.architecture == "x64" else "win32"))
    exe = target / "sightline.exe"
    rom = ROOT / "baserom.u.z64"
    if not exe.is_file() or not rom.is_file():
        parser.error("built executable and local compatible game file are required")
    report_dir = target / ("mark-transition-" + uuid.uuid4().hex[:8])
    report_dir.mkdir(parents=True)
    results = []
    for name, arm_env, expect in ARMS:
        run_dir = report_dir / name
        run_dir.mkdir()
        env = os.environ.copy()
        env.update(POSE)
        env.update(arm_env)
        env.update({
            "SL_ROM": str(rom), "SL_BOOT_LEVEL": "9", "SL_BOOT_DIFFICULTY": "0",
            "SL_CHEATS": "invincible,invisible", "SL_RNG_SEED": SEED,
            "SL_RUN": "1", "SL_RUN_DIR": str(run_dir / "runs"),
            "SL_WINDOW": "1", "SL_AUDIO": "0", "SL_VI_CATCHUP": "0",
            "SL_CONFIG": str(run_dir / "settings.ini"),
            "SL_EEPROM_RW": str(run_dir / "eeprom.bin"),
        })
        if args.window_pos:
            env["SL_WINDOW_POS"] = args.window_pos
        (run_dir / "runs").mkdir()
        # Unset, the asset-override and crash folders default to the player's
        # own %LOCALAPPDATA%\sightline (src/native/sl_asset_override.c,
        # src/platform/sl_main.c). Each run gets empty ones inside its run
        # folder instead, and inherited pack roots are dropped so the texture
        # and world-asset roots derive from that isolated folder as well.
        for key in ("SL_TEXPACK_ROOT", "SL_WORLDASSET_ROOT"):
            env.pop(key, None)
        for key, folder in (("SL_ASSET_OVERRIDE_DIR", "assets"), ("SL_CRASH_DIR", "crashes")):
            (run_dir / folder).mkdir()
            env[key] = str(run_dir / folder)
        # Both builds are given an explicit crash log inside the run folder;
        # the Win32 build would otherwise write /tmp/sightline-crash-<pid>.txt
        # on the current drive (sl_crash_open in src/platform/sl_main.c).
        env["SL_CRASH_LOG"] = str(run_dir / "crashes" / "crash-log.txt")
        try:
            process = subprocess.run([str(exe)], cwd=run_dir, env=env,
                                     stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                     timeout=args.timeout)
            code = process.returncode
            stdout, stderr = process.stdout, process.stderr
        except subprocess.TimeoutExpired as error:
            code = 124
            stdout, stderr = error.stdout or b"", error.stderr or b""
        (run_dir / "stdout.txt").write_bytes(stdout)
        (run_dir / "stderr.txt").write_bytes(stderr)
        texts = sorted((run_dir / "runs").glob("*/mark-001.txt"))
        shots = sorted((run_dir / "runs").glob("*/mark-001.bmp"))
        crashes = [p.name for p in (run_dir / "crashes").iterdir()
                   if p.is_file() and p.stat().st_size > 0]
        record = texts[0].read_text(encoding="utf-8", errors="replace") if texts else ""
        missing = [line for line in expect if line not in record]
        ok = code == 0 and len(texts) == 1 and len(shots) == 1 and not crashes and not missing
        results.append({
            "arm": name, "exit": code, "mark_txt": str(texts[0]) if texts else None,
            "mark_bmp_sha256": hashlib.sha256(shots[0].read_bytes()).hexdigest() if shots else None,
            "crash_files": crashes, "missing_lines": missing, "passed": ok,
        })
        print(f"{args.architecture} {name}: {'OK' if ok else 'FAIL'} exit={code} "
              f"txt={len(texts)} bmp={len(shots)} crash-files={len(crashes)} "
              f"missing={len(missing)}", flush=True)
    passed = all(r["passed"] for r in results)
    report = {
        "architecture": args.architecture, "stage": 9, "rng_seed": SEED,
        "binary": str(exe), "sha256": hashlib.sha256(exe.read_bytes()).hexdigest(),
        "all_passed": passed, "arms": results,
        "scope": "scripted bug mark on a level frame and on the title stage after a"
                 " mission end; no pixel or cartridge parity",
    }
    path = report_dir / "report.json"
    path.write_bytes((json.dumps(report, indent=2) + "\n").encode("utf-8"))
    print(f"evidence: {path}")
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main())
