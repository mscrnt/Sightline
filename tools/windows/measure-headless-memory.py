#!/usr/bin/env python3
"""Screen a single isolated native run for sustained private-memory growth.

This is a regression signal, not a proof that every allocation was freed.
The stage is run once in one process; the first quarter is excluded to allow
asset loading. No player configuration, saves, or installed build are used.
"""

import argparse
import csv
import ctypes
from ctypes import wintypes
import hashlib
import json
import os
from pathlib import Path
import statistics
import subprocess
import sys
import time


ROOT = Path(__file__).resolve().parents[2]
DIAG = ROOT / "build" / "diag"
MIB = 1024 * 1024


class MemoryCounters(ctypes.Structure):
    _fields_ = [("cb", wintypes.DWORD), ("PageFaultCount", wintypes.DWORD),
                ("PeakWorkingSetSize", ctypes.c_size_t),
                ("WorkingSetSize", ctypes.c_size_t),
                ("QuotaPeakPagedPoolUsage", ctypes.c_size_t),
                ("QuotaPagedPoolUsage", ctypes.c_size_t),
                ("QuotaPeakNonPagedPoolUsage", ctypes.c_size_t),
                ("QuotaNonPagedPoolUsage", ctypes.c_size_t),
                ("PagefileUsage", ctypes.c_size_t),
                ("PeakPagefileUsage", ctypes.c_size_t),
                ("PrivateUsage", ctypes.c_size_t)]


def sample(handle):
    counters = MemoryCounters()
    counters.cb = ctypes.sizeof(counters)
    if not get_process_memory_info(
            handle, ctypes.byref(counters), counters.cb):
        raise ctypes.WinError()
    handles = wintypes.DWORD()
    if not get_process_handle_count(handle, ctypes.byref(handles)):
        raise ctypes.WinError()
    return int(counters.PrivateUsage), int(counters.WorkingSetSize), int(handles.value)


if sys.platform == "win32":
    get_process_memory_info = ctypes.WinDLL("psapi").GetProcessMemoryInfo
    get_process_memory_info.argtypes = (wintypes.HANDLE, ctypes.POINTER(MemoryCounters), wintypes.DWORD)
    get_process_memory_info.restype = wintypes.BOOL
    get_process_handle_count = ctypes.WinDLL("kernel32").GetProcessHandleCount
    get_process_handle_count.argtypes = (wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD))
    get_process_handle_count.restype = wintypes.BOOL


def sha256(path):
    h = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


def classify(rows, min_seconds, max_growth_mib, max_handle_growth):
    if not rows or rows[-1][0] < min_seconds or len(rows) < 20:
        return {"result": "INCONCLUSIVE", "reason": "run too short for a growth screen"}
    # Ignore the loading quarter. Compare medians, not single peaks, so one
    # allocator spike or Windows working-set trim does not become a leak claim.
    steady = [r for r in rows if r[0] >= rows[-1][0] * 0.25]
    width = max(3, len(steady) // 3)
    first, last = steady[:width], steady[-width:]
    private_growth = statistics.median(r[1] for r in last) - statistics.median(r[1] for r in first)
    handle_growth = statistics.median(r[3] for r in last) - statistics.median(r[3] for r in first)
    return {
        "result": "GROWTH_SIGNAL" if private_growth > max_growth_mib * MIB
                  or handle_growth > max_handle_growth else "PASS",
        "private_growth_mib": round(private_growth / MIB, 3),
        "handle_growth": handle_growth,
        "steady_samples": len(steady),
        "first_window_samples": len(first),
        "last_window_samples": len(last),
    }


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--architecture", choices=("x86", "x64"), default="x64")
    p.add_argument("--stage", type=int, default=33)
    p.add_argument("--frames", type=int, default=120000)
    p.add_argument("--timeout", type=float, default=180)
    p.add_argument("--interval", type=float, default=0.05)
    p.add_argument("--min-seconds", type=float, default=5)
    p.add_argument("--max-growth-mib", type=float, default=16)
    p.add_argument("--max-handle-growth", type=int, default=32)
    p.add_argument("--out", type=Path, required=True,
                   help="new evidence directory under build/diag")
    args = p.parse_args()
    if sys.platform != "win32":
        p.error("Windows only: reads process counters through Win32")
    if (args.stage < 0 or args.frames < 100 or args.timeout <= 0
            or not 0.005 <= args.interval <= 1 or args.min_seconds < 0
            or args.max_growth_mib < 0 or args.max_handle_growth < 0):
        p.error("invalid stage, duration, interval, or growth threshold")
    out = args.out.resolve()
    if DIAG.resolve() not in out.parents or out.exists():
        p.error("--out must name a new directory below build/diag")
    exe = ROOT / "build" / ("win64" if args.architecture == "x64" else "win32") / "sightline.exe"
    rom = ROOT / "baserom.u.z64"
    if not exe.is_file() or not rom.is_file():
        p.error("built executable and owned baserom.u.z64 are required")
    out.mkdir(parents=True)
    for name in ("assets", "crashes", "appdata"):
        (out / name).mkdir()
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("SL_")}
    env.update({
        "SL_ROM": str(rom), "SL_BOOT_LEVEL": str(args.stage),
        "SL_FRAMES": str(args.frames), "SL_RUN": "0", "SL_WINDOW": "0",
        "SL_AUDIO": "0", "SL_CONFIG": str(out / "settings.ini"),
        "SL_EEPROM_RW": str(out / "eeprom.bin"),
        "SL_ASSET_OVERRIDE_DIR": str(out / "assets"),
        "SL_CRASH_DIR": str(out / "crashes"),
        "SL_CRASH_LOG": str(out / "crashes" / "crash-log.txt"),
        "LOCALAPPDATA": str(out / "appdata"),
    })
    report = {
        "tool": "tools/windows/measure-headless-memory.py",
        "architecture": args.architecture, "stage": args.stage, "frames": args.frames,
        "executable": str(exe), "timeout_seconds": args.timeout,
        "executable_sha256": sha256(exe), "rom_sha256": sha256(rom),
        "interval_seconds": args.interval, "min_seconds": args.min_seconds,
        "max_growth_mib": args.max_growth_mib,
        "max_handle_growth": args.max_handle_growth,
        "head": subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip(),
        "working_tree": subprocess.check_output(["git", "status", "--porcelain=v1"], cwd=ROOT, text=True).splitlines(),
        "result": "INCOMPLETE",
    }
    rows = []
    with (out / "stdout.txt").open("wb") as stdout, (out / "stderr.txt").open("wb") as stderr:
        proc = subprocess.Popen([str(exe)], cwd=ROOT, env=env, stdout=stdout,
                                stderr=stderr, creationflags=subprocess.CREATE_NO_WINDOW)
        # A process handle stays valid through exit, while sampling a finished
        # process can fail. Use the owned Popen handle, never a PID lookup.
        handle = int(proc._handle)
        start = time.perf_counter()
        timed_out = False
        sample_error = None
        while proc.poll() is None:
            elapsed = time.perf_counter() - start
            if elapsed >= args.timeout:
                timed_out = True
                proc.kill()
                break
            try:
                private, working, handles = sample(handle)
                rows.append((round(elapsed, 4), private, working, handles))
            except OSError as error:
                if proc.poll() is None:
                    sample_error = str(error)
                break
            time.sleep(args.interval)
        if sample_error and proc.poll() is None:
            proc.kill()
        code = proc.wait()
        elapsed = time.perf_counter() - start
    with (out / "samples.csv").open("w", newline="", encoding="utf-8") as stream:
        writer = csv.writer(stream)
        writer.writerow(("seconds", "private_bytes", "working_set_bytes", "handles"))
        writer.writerows(rows)
    report.update(classify(rows, args.min_seconds, args.max_growth_mib,
                           args.max_handle_growth))
    report.update({"exit_code": code, "elapsed_seconds": round(elapsed, 3),
                   "sample_count": len(rows), "private_peak_mib":
                   round(max((r[1] for r in rows), default=0) / MIB, 3),
                   "working_set_peak_mib": round(max((r[2] for r in rows), default=0) / MIB, 3),
                   "timed_out": timed_out, "sample_error": sample_error})
    if code != 0 or timed_out or sample_error:
        report["result"] = "FAIL"
    (out / "report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(f"{report['result']}: {args.architecture} stage={args.stage} frames={args.frames}, "
          f"{elapsed:.1f}s, {len(rows)} samples; {out / 'report.json'}")
    if "private_growth_mib" in report:
        print(f"post-warmup private growth {report['private_growth_mib']:+.2f} MiB; "
              f"handles {report['handle_growth']:+g}")
    return 0 if report["result"] == "PASS" else 2 if report["result"] == "INCONCLUSIVE" else 1


if __name__ == "__main__":
    sys.exit(main())
