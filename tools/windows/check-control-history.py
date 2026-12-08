"""Enter Control after an Archives exit, then again from the saved cartridge.

Each architecture runs five bounded, headless launches in a new directory:

history          boots Archives (stage 24), teleports Bond into the exit
                 region (room 64) so the level ends with every objective
                 incomplete, and lets the front end return through the title
                 screens to file select, where the automated route enters
                 Control (mission 15, stage 23) in the same process;
reopen           a cold boot on the save written by the history launch, routed
                 to Control;
baseline         a cold boot on a fresh copy of the fixture save, routed to
                 Control;
active-history   the history sequence, then synthetic play in Control;
active-baseline  the baseline sequence, then the same synthetic play.

SL_INPUT holds one 4-byte record per poll (byte 0 stick y, 1 stick x, 2
buttons low, 3 buttons high; sl_ultra_shim.c) and measured one poll per state
tick in these runs. The idle arms tap START every 90 records up to record 2700
(history) or 1800 (cold), so their taps continue into Control. The active arms
stop START before Control is entered, so the Control intro plays to its end,
and from --active-history-record or --active-cold-record they hold the stick
back for 150 records, right for 30 and forward for 100, tap Z 16 times (6
records on, 14 off), then tap B once.

Every launch passes when it exits 0, survives every requested frame, finishes
the five-step route, is still in Control at the end after at least
--min-control-frames frames there, writes a 2,048-byte save whose first folder
passes the cartridge checksum, writes no crash report and logs no model-witness
alert. An active launch must also show, from game state rather than input
bytes:
- gameplay control: the frame at which the Control intro hands the camera back
  (SL_MISSION_DBG cameramode=0) is at least 150 frames before pumped frame
  2r, where r is the first scripted record (sl_mission frames are pumped
  frames; record r was measured to take effect near frame 2r - 16, and every
  window below opens 40 frames before 2r);
- movement: the eye (SL_CAM_DBG `sl_eye`, viewtoworldmtxf m[3]) stays within
  1 unit from 10 frames after the camera hand-back until the input window
  opens, a sample that must span at least 100 frames with at least 50 eye
  lines and no gap over 4 frames (the line is printed every second pumped
  frame), then moves at least
  --min-move units in the ground plane within the 300 ticks after it; the view
  angle (SL_TRACE_CHR_PROBE player record, vv_theta) turns at least 10 degrees
  across the stick-right hold. The probe's pos field and the state trace's
  player entry are not used for movement: player->pos is a cutscene-camera
  field (sl_game_query.c), and in these runs neither changed while the eye
  moved;
- firing: SL_INV_DBG logs a reserve-ammo decrease inside the fire window. The
  first decrease after the intro is the automatic initial load and falls
  before the window; a later one is a reload, which needs rounds to have left
  the magazine. --omit-fire keeps the movement and turn script and leaves out
  only the Z and B taps, as a negative control: the firing check must fail
  while movement and turn still pass.

With both executables given, the x86 and x64 state traces of the reopen,
baseline and active-baseline arms must be identical. For both active arms the
eye lines, the player probe records and the inventory log must be identical,
and for the active-history arm also the player and world-prop entries of the
state trace (keys 0xFFFF and 0xFFFE); its character entries are not compared,
for the reason below.

The history arm's x86/x64 trace comparison is recorded but does not decide the
verdict. animInit (src/game/model.c) leaves Model.animframe1 and animframe2
unset, so a model allocated after an earlier stage starts with whatever bytes
that memory held, and those bytes differ between the two builds. Measured on
2026-12-05: the history traces first differ at the first Control tick, and
field captures (SL_TRACE_CHR_OUT, tools/windows/chrblob.py) of 16 of the 24
differing characters show only those two fields differing at entry, and for
8 of them 5,400 ticks later. In a cold boot the captured character reads 0.0
in both fields on both builds, and the cold-boot traces are identical.

Limits: the Archives launch starts at the level, not from mission select, and
its exit is reached by teleport, not by play. It does not reproduce a death, an
abort from the watch menu, a debriefing or a mission chosen again from mission
select. The synthetic play is a fixed open-loop script, not a recorded
session, and the input record offsets are calibrated for the default seed and
fixture. Bond starts Control in a small area (room 91 in these runs); the
measured eye displacement is tens of units, bounded by its walls. The
world-prop digest does not include characters, so guard state in the
active-history arm is compared only through its effect on Bond and props.
The model witness exists only in the Win64 build and samples once per pumped
frame.

The ROM is supplied by the user. All writable state stays in the new directory,
isolated from the player's save and settings.
"""

import argparse
from contextlib import nullcontext
import json
import math
import os
import re
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "trace"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from nativediff import load_native  # noqa: E402
from sltrace.savefile import find_records  # noqa: E402
import chrprobe  # noqa: E402

ARCHIVES, CONTROL, TITLE = 24, 23, 90
# Archives exit region (room 64); the level ends without starting the clock.
ARCHIVES_EXIT = dict(SL_TELEPORT="1", SL_TELEPORT_X="452",
                     SL_TELEPORT_Z="-4464", SL_TELEPORT_ROOM="64")
ARMS = ("history", "reopen", "baseline", "active-history", "active-baseline")
PLAYER_KEY, PROPS_KEY = 0xFFFF, 0xFFFE
START, Z_TRIG, B_BUTTON = 0x10, 0x20, 0x40   # high byte of the N64 button word
MOVE_TICKS, FIRE_FROM, FIRE_TO = 300, 300, 700  # offsets from the input start
# Input record r was measured to take effect near pumped frame 2r - 16
# (SL_INPUT_DEBUG poll log and the eye); windows open LEAD frames early.
LEAD = 40
# The eye line is printed every second pumped frame (measured); the stillness
# sample must cover at least STILL_SPAN frames with that density.
STILL_SPAN, STILL_SAMPLES, STILL_GAP = 100, 50, 4


def start_taps(frames, first, last):
    """SL_INPUT words: START held 4 of every 90 records in [first, last)."""
    words = bytearray(frames * 4)
    for vi in range(first, min(frames, last)):
        if (vi - first) % 90 < 4:
            words[vi * 4 + 3] = START
    return words


def active_input(frames, first, last, act, fire=True):
    words = start_taps(frames, first, last)

    def hold(begin, end, offset, value):
        for record in range(begin, end):
            words[record * 4 + offset] = value

    hold(act, act + 150, 0, 256 - 100)       # stick back (-100)
    hold(act + 150, act + 180, 1, 60)        # stick right: turn
    hold(act + 180, act + 280, 0, 100)       # forward again
    if not fire:                             # --omit-fire negative control
        return words
    for shot in range(16):
        begin = act + FIRE_FROM + 20 * shot
        hold(begin, begin + 6, 3, Z_TRIG)
    hold(act + 640, act + 646, 3, B_BUTTON)  # reload what was fired
    return words


def first_difference(left, right):
    for index, (a, b) in enumerate(zip(left, right)):
        if a != b:
            return {"index": index, "x86_tick": a[0], "x64_tick": b[0],
                    "x86_frame": a[1], "x64_frame": b[1]}
    if len(left) != len(right):
        return {"index": min(len(left), len(right)),
                "reason": "different trace lengths"}
    return None


def keyed_difference(left, right, keys):
    """First tick at which any of the given entity entries differ."""
    for a, b in zip(left, right):
        if a[0] != b[0] or any(a[3].get(k) != b[3].get(k) for k in keys):
            return {"x86_tick": a[0], "x64_tick": b[0]}
    if len(left) != len(right):
        return {"reason": "different trace lengths"}
    return None


def player_probe(work):
    return {r["tick"]: r for r in chrprobe.load(str(work / "probe.bin"))
            if r["id"] == chrprobe.PLAYER_ID}


def launch(exe, rom, work, save, arm, args):
    work.mkdir()
    for sub in ("local-data", "assets", "crashes"):
        (work / sub).mkdir()
    env = {key: value for key, value in os.environ.items()
           if not key.startswith("SL_")}
    env.update(LOCALAPPDATA=str(work / "local-data"), SL_ROM=str(rom),
               SL_EEPROM_RW=str(save), SL_CONFIG=str(work / "settings.ini"),
               SL_ASSET_OVERRIDE_DIR=str(work / "assets"),
               SL_CRASH_DIR=str(work / "crashes"),
               SL_CRASH_LOG=str(work / "crashes" / "crash-log.txt"),
               SL_FRAMES=str(args.frames), SL_RUN="0", SL_WINDOW="0",
               SL_AUDIO="0", SL_AUTO_ROUTE="control", SL_MISSION_DBG="1",
               SL_MODEL_WATCH="1", SL_RNG_SEED=args.seed,
               SL_TRACE_OUT=str(work / "state.bin"))
    if arm.endswith("history"):
        env.update(ARCHIVES_EXIT, SL_BOOT_LEVEL=str(ARCHIVES))
    act = None
    if arm == "history":
        # No input until the level has ended (frame 244 when measured).
        words = start_taps(args.frames, 300, 2700)
    elif arm == "active-history":
        act = args.active_history_record
        words = active_input(args.frames, 300, 560, act, not args.omit_fire)
    elif arm == "active-baseline":
        act = args.active_cold_record
        words = active_input(args.frames, 0, 340, act, not args.omit_fire)
    else:
        words = start_taps(args.frames, 0, 1800)
    if act is not None:
        env.update(SL_INV_DBG="1", SL_CAM_DBG="1", SL_CAM_NEAR="1",
                   SL_CAM_OBJONLY="1", SL_TRACE_CHR_OUT=str(work / "chr.bin"),
                   SL_TRACE_CHR_TICKS=f"0-{min(7199, args.frames)}",
                   SL_TRACE_CHR="0", SL_TRACE_CHR_PROBE=str(work / "probe.bin"))
    stream = work / "input.bin"
    stream.write_bytes(bytes(words))
    env["SL_INPUT"] = str(stream)
    started = time.monotonic()
    try:
        result = subprocess.run([str(exe)], cwd=exe.parent, env=env,
                                capture_output=True, timeout=args.timeout,
                                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        code = result.returncode
        out, err = result.stdout, result.stderr
    except subprocess.TimeoutExpired as exc:
        code, out, err = "TIMEOUT", exc.stdout or b"", exc.stderr or b""
    seconds = round(time.monotonic() - started, 1)
    (work / "stdout.txt").write_bytes(out)
    (work / "stderr.txt").write_bytes(err)
    log = err.decode("utf-8", errors="replace")
    run = check(work, save, arm, args, code, seconds, log)
    if act is not None:
        check_active(work, log, act, args, run)
    return run


def check(work, save, arm, args, code, seconds, log):
    stages = [(int(f), int(s)) for f, s in
              re.findall(r"^sl_mission: f(\d+) stage=(\d+) ", log, re.M)]
    sequence = [s for _, s in stages]
    want = ([ARCHIVES, TITLE, CONTROL] if arm.endswith("history")
            else [TITLE, CONTROL])
    entry = stages[-1][0] if sequence and sequence[-1] == CONTROL else None
    health = re.findall(r"^sl_mission: f(\d+) dead=(\d+) cameramode=\d+ "
                        r"health=([0-9.]+)", log, re.M)
    hits = (find_records(save.read_bytes())
            if save.is_file() and save.stat().st_size == 2048 else None)
    failures = []
    if code != 0:
        failures.append(f"exit {code}")
    # The frame limit is reached either in the pump or in sl_frame_advance.
    if not re.search(rf"^sightline native: survived {args.frames} (pumped )?frames\r?$",
                     log, re.M):
        failures.append("did not survive every requested frame")
    if "sl_autoroute: done p5 steps=5" not in log or "sl_autoroute: refused" in log:
        failures.append("Control route did not finish")
    if sequence != want:
        failures.append(f"stage sequence {sequence}, expected {want}")
    if entry is None or args.frames - entry < args.min_control_frames:
        failures.append(f"Control entered at frame {entry}")
    if re.search(r"^sl_model_watch: (FIRST_BAD|BAD) ", log, re.M):
        failures.append("model witness alert")
    # SL_CRASH_LOG is created empty at start-up; any content is a report.
    if any(p.is_file() and p.stat().st_size for p in (work / "crashes").rglob("*")):
        failures.append("crash report written")
    if hits is None or 32 not in hits:
        failures.append(f"save first folder invalid: {hits}")
    return {"arm": arm, "dir": str(work), "exit": code, "seconds": seconds,
            "stages": stages, "control_entry_frame": entry,
            "last_player": list(health[-1]) if health else None,
            "valid_folders": hits, "failures": failures}


def check_active(work, log, act, args, run):
    """Movement and firing measured from game state, not from input bytes."""
    failures = run["failures"]
    entry = run["control_entry_frame"] or 0
    # sl_mission frames are pumped frames, two per state tick in these runs.
    handover = next((int(f) for f in re.findall(
        r"^sl_mission: f(\d+) dead=\d+ cameramode=0 ", log, re.M)
        if int(f) > entry), None)
    start = 2 * act - LEAD
    if handover is None or handover + 110 > start:
        failures.append(f"scripted input starts within {110 + LEAD} frames of "
                        f"gameplay (camera handed back at frame {handover}, "
                        f"input at record {act})")
    try:
        player = player_probe(work)
    except (OSError, chrprobe.Rejected) as exc:
        player = {}
        failures.append(f"player probe unreadable: {exc}")

    def value(tick, name):
        rec = player.get(tick)
        if rec is None:
            return None
        return {n: v for n, _, _, _, v in chrprobe.fields(rec)}[name]

    moved = drift = turned = None
    eye = [(int(f), float(x), float(z)) for f, x, z in re.findall(
        r"^sl_eye: f(\d+) (-?[\d.]+) -?[\d.]+ (-?[\d.]+) ", log, re.M)]
    still = [e for e in eye if (handover or start) + 10 <= e[0] < start]
    span = still[-1][0] - still[0][0] if still else None
    gap = max((b[0] - a[0] for a, b in zip(still, still[1:])), default=None)
    if (span is None or span < STILL_SPAN or len(still) < STILL_SAMPLES
            or gap is None or gap > STILL_GAP):
        failures.append(f"eye stillness sample too thin: span {span} frames, "
                        f"{len(still)} samples, largest gap {gap} (need "
                        f">= {STILL_SPAN}, >= {STILL_SAMPLES}, <= {STILL_GAP})")
    if still:
        x0, z0 = still[-1][1], still[-1][2]
        drift = max(math.hypot(x - x0, z - z0) for _, x, z in still)
        moved = max((math.hypot(x - x0, z - z0) for f, x, z in eye
                     if start <= f < 2 * (act + MOVE_TICKS)), default=0.0)
    before, after = value(act + 145, "vv_theta"), value(act + 185, "vv_theta")
    if before is not None and after is not None:
        turned = abs((after - before + 180.0) % 360.0 - 180.0)
    if drift is None or drift > 1.0:
        failures.append(f"eye not still before the input (drift {drift})")
    if moved is None or moved < args.min_move:
        failures.append(f"Bond moved {moved} units, fewer than {args.min_move}")
    if turned is None or turned < 10.0:
        failures.append(f"Bond turned {turned} degrees, fewer than 10")
    ammo = [(int(f), int(t), int(a), int(b)) for f, t, a, b in re.findall(
        r"^sl_inv: f(\d+) ammo\[(\d+)\] (-?\d+) -> (-?\d+)", log, re.M)]
    window = (2 * (act + FIRE_FROM) - LEAD, 2 * (act + FIRE_TO))
    reloads = [e for e in ammo if window[0] <= e[0] <= window[1] and e[3] < e[2]]
    if not reloads:
        failures.append(f"no reserve-ammo decrease in frames {window}")
    run.update(gameplay_frame=handover, input_record=act,
               eye_lines=len(eye), still_span_frames=span,
               still_samples=len(still), still_max_gap=gap,
               still_drift=None if drift is None else round(drift, 3),
               moved_units=None if moved is None else round(moved, 1),
               turned_degrees=None if turned is None else round(turned, 1),
               ammo_events=ammo, fire_window_frames=list(window),
               reloads_in_window=len(reloads))


def compare(root, arm):
    left = load_native(str(root / f"x86-{arm}" / "state.bin"))
    right = load_native(str(root / f"x64-{arm}" / "state.bin"))
    result = {"ticks": [len(left), len(right)],
              "first_difference": first_difference(left, right)}
    # Gated: the whole trace, except for the arms that follow Archives, where
    # characters carry the animframe bytes left by the earlier stage.
    differs = [not left or result["first_difference"] is not None]
    if arm.endswith("history"):
        differs = []
    if arm.startswith("active"):
        probes = [player_probe(root / f"{a}-{arm}") for a in ("x86", "x64")]
        result["probe_ticks"] = [len(p) for p in probes]
        result["probe_first_difference"] = next(
            (t for t in sorted(probes[0].keys() | probes[1].keys())
             if (probes[0].get(t) or {}).get("payload")
             != (probes[1].get(t) or {}).get("payload")), None)
        logs = [(root / f"{a}-{arm}" / "stderr.txt").read_text(errors="replace")
                for a in ("x86", "x64")]
        eyes = [re.findall(r"^sl_eye: .*$", log, re.M) for log in logs]
        result["eye_lines"] = [len(e) for e in eyes]
        result["eye_lines_equal"] = eyes[0] == eyes[1]
        result["inventory_logs_equal"] = (re.findall(r"^sl_inv: .*$", logs[0], re.M)
                                          == re.findall(r"^sl_inv: .*$", logs[1], re.M))
        differs += [not probes[0], not eyes[0],
                    result["probe_first_difference"] is not None,
                    not result["eye_lines_equal"],
                    not result["inventory_logs_equal"]]
    if arm == "active-history":
        result["player_props_difference"] = keyed_difference(
            left, right, (PLAYER_KEY, PROPS_KEY))
        differs += [not left, result["player_props_difference"] is not None]
    return result, any(differs)


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--x86", type=Path, help="Win32 sightline.exe")
    parser.add_argument("--x64", type=Path, help="Win64 sightline.exe")
    parser.add_argument("--rom", type=Path, required=True)
    parser.add_argument("--frames", type=int, default=12000)
    parser.add_argument("--min-control-frames", type=int, default=9000)
    parser.add_argument("--timeout", type=int, default=300,
                        help="seconds allowed for each launch")
    parser.add_argument("--seed", default="000000003231b8a1")
    parser.add_argument("--active-history-record", type=int, default=1340,
                        help="SL_INPUT record at which the active-history play starts")
    parser.add_argument("--active-cold-record", type=int, default=1120,
                        help="SL_INPUT record at which the active-baseline play starts")
    parser.add_argument("--omit-fire", action="store_true",
                        help="negative control: leave out the Z and B taps; the "
                             "firing check must then fail")
    parser.add_argument("--min-move", type=float, default=30.0,
                        help="ground-plane units the eye must cover")
    parser.add_argument("--fixture", type=Path,
                        default=Path(__file__).resolve().parents[1] /
                        "trace/inputs/runway.eeprom")
    parser.add_argument("--keep-dir", type=Path,
                        help="new directory for saves, traces and logs")
    args = parser.parse_args()
    exes = {arch: path.resolve() for arch, path in
            (("x86", args.x86), ("x64", args.x64)) if path}
    if not exes:
        parser.error("give --x86, --x64 or both")
    rom, fixture = args.rom.resolve(), args.fixture.resolve()
    if not all(p.is_file() for p in (*exes.values(), rom, fixture)):
        parser.error("executables, ROM and fixture must exist")
    if rom.stat().st_size != 12582912:
        parser.error("ROM must be the 12 MiB North American cartridge image")
    if args.frames < 3000 or not 0 < args.min_control_frames < args.frames:
        parser.error("--frames must be at least 3000 and exceed "
                     "--min-control-frames")
    if not all(600 <= a and a + FIRE_TO < args.frames // 2 and a + FIRE_TO < 7200
               for a in (args.active_history_record, args.active_cold_record)):
        parser.error("active input records must be at least 600 and leave "
                     "the scripted play inside the run")
    if len(args.seed) != 16 or any(c not in "0123456789abcdefABCDEF" for c in args.seed):
        parser.error("--seed must be a 16-digit hexadecimal RNG state")
    seed_save = fixture.read_bytes()[:2048]
    if len(seed_save) != 2048 or 32 not in find_records(seed_save):
        parser.error("fixture does not contain a valid first folder")
    if args.keep_dir:
        root = args.keep_dir.resolve()
        if root.exists():
            parser.error("--keep-dir must name a new directory")
        root.mkdir(parents=True)
        context = nullcontext(root)
    else:
        context = tempfile.TemporaryDirectory(prefix="sightline-control-history-")
    with context as temp:
        root = Path(temp)
        runs = {}
        for arch, exe in exes.items():
            saves = {name: root / f"{arch}-{name}-eeprom.bin" for name in
                     ("history", "baseline", "active-history", "active-baseline")}
            for path in saves.values():
                path.write_bytes(seed_save)
            for arm, save in (("history", saves["history"]),
                              ("reopen", saves["history"]),
                              ("baseline", saves["baseline"]),
                              ("active-history", saves["active-history"]),
                              ("active-baseline", saves["active-baseline"])):
                runs[f"{arch}-{arm}"] = launch(exe, rom, root / f"{arch}-{arm}",
                                               save, arm, args)
                print(json.dumps(runs[f"{arch}-{arm}"]), flush=True)
        parity = {}
        if len(exes) == 2:
            for arm in ARMS:
                parity[arm], failed_gate = compare(root, arm)
                if failed_gate:
                    runs[f"x86-{arm}"]["failures"].append("x86/x64 comparison differs")
        failed = sorted(k for k, run in runs.items() if run["failures"])
        summary = {"frames": args.frames, "seed": args.seed, "parity": parity,
                   "runs": runs, "verdict": "FAIL" if failed else "PASS"}
        (root / "summary.json").write_text(json.dumps(summary, indent=1) + "\n")
        print(json.dumps({"parity": parity, "failed": failed,
                          "verdict": summary["verdict"]}))
        return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
