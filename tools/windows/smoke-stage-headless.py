#!/usr/bin/env python3
"""Run a bounded, isolated Windows stage boot without touching player data."""

import argparse
import os
from pathlib import Path
import subprocess
import sys


ROOT = Path(__file__).resolve().parents[2]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--architecture", choices=("x86", "x64"), required=True)
    parser.add_argument("--stage", type=int, default=33)
    parser.add_argument("--frames", type=int, default=300)
    parser.add_argument("--timeout", type=int, default=25)
    parser.add_argument("--tag", required=True)
    parser.add_argument("--diag", help="one build/diag directory name for an isolated diagnostic binary")
    parser.add_argument("--trace", action="store_true",
                        help="write a native state trace in the isolated evidence folder")
    parser.add_argument("--audio-dump", action="store_true",
                        help="write raw stereo PCM in the isolated evidence folder")
    parser.add_argument("--audio-commands", action="store_true",
                        help="write native audio command lists in the isolated evidence folder")
    args = parser.parse_args()
    if not args.tag.isascii() or not args.tag.replace("-", "").isalnum():
        parser.error("tag must contain only ASCII letters, digits and hyphens")
    if args.diag and (not args.diag.isascii() or
                      not args.diag.replace("-", "").isalnum()):
        parser.error("diag must be one ASCII directory name")
    if args.audio_commands and not args.diag:
        parser.error("--audio-commands requires a diagnostic build selected by --diag")
    target = (ROOT / "build" / "diag" / args.diag if args.diag else
              ROOT / "build" / ("win64" if args.architecture == "x64" else "win32"))
    exe = target / "sightline.exe"
    scratch = target / f"smoke-{args.tag}"
    scratch.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    env.update({
        "SL_ROM": str(ROOT / "baserom.u.z64"),
        "SL_BOOT_LEVEL": str(args.stage),
        "SL_FRAMES": str(args.frames),
        "SL_RUN": "0",
        "SL_WINDOW": "0",
        "SL_AUDIO": "0",
        "SL_CONFIG": str(scratch / "settings.ini"),
        "SL_EEPROM_RW": str(scratch / "eeprom.bin"),
    })
    # Unset, the asset-override and crash folders default to the player's own
    # %LOCALAPPDATA%\sightline (src/native/sl_asset_override.c,
    # src/platform/sl_main.c). Each run gets empty ones inside its evidence
    # folder instead, and inherited pack roots are dropped so the texture and
    # world-asset roots derive from that isolated folder as well.
    for name in ("SL_TEXPACK_ROOT", "SL_WORLDASSET_ROOT"):
        env.pop(name, None)
    for name, folder in (("SL_ASSET_OVERRIDE_DIR", "assets"), ("SL_CRASH_DIR", "crashes")):
        (scratch / folder).mkdir(exist_ok=True)
        env[name] = str(scratch / folder)
    # The Win32 build has no crash folder: without SL_CRASH_LOG it writes
    # /tmp/sightline-crash-<pid>.txt on the current drive (sl_crash_open in
    # src/platform/sl_main.c). Win64 keeps its crash-folder report.
    if args.architecture == "x86":
        env["SL_CRASH_LOG"] = str(scratch / "crashes" / "crash-log.txt")
    else:
        env.pop("SL_CRASH_LOG", None)
    if args.trace:
        env["SL_TRACE_OUT"] = str(scratch / "state.bin")
    if args.audio_dump:
        env["SL_AUDIO_DUMP"] = str(scratch / "audio.raw")
    if args.audio_commands:
        env["SL_ACMD_OUT"] = str(scratch / "acmd.bin")
    if not exe.is_file():
        parser.error(f"missing built executable: {exe}")
    try:
        result = subprocess.run([str(exe)], cwd=ROOT, env=env,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                timeout=args.timeout,
                                creationflags=subprocess.CREATE_NO_WINDOW)
        code = result.returncode
        stdout, stderr = result.stdout, result.stderr
    except subprocess.TimeoutExpired as error:
        code = 124
        stdout = error.stdout or b""
        stderr = error.stderr or b""
    if code == 0 and args.audio_commands and not (scratch / "acmd.bin").is_file():
        code = 1
        stderr += b"\nmissing audio command capture; rebuild --diag with SL_ALHEAP_TRACE\n"
    (scratch / "stdout.txt").write_bytes(stdout)
    (scratch / "stderr.txt").write_bytes(stderr)
    lines = stderr.decode("utf-8", errors="replace").splitlines()
    print(f"{args.architecture} stage={args.stage} frames={args.frames} "
          f"exit={code} evidence={scratch}")
    for line in lines[-18:]:
        print(line)
    return code


if __name__ == "__main__":
    sys.exit(main())
