#!/usr/bin/env python3
"""Pin and replay native player recordings against future Sightline builds.

Catalog writes a versioned manifest of private recording hashes and F8 mark
positions. Run verifies those hashes, replays in an isolated profile, and
compares state at each tick. A shortened replay is PARTIAL, never a pass.
No screenshots, ROM bytes, assets, or player data enter the repository.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[2]
SCHEMA = "sightline-native-playthrough/1"
# Every file a case may carry. Membership is what makes a name eligible to be
# hashed and verified; only the `required` set in run_case must be present, so
# every name here is optional and a recording that predates one stays valid.
# input.act is such a name: recordings made before the held-action sidecar
# existed have none, and they must catalog and replay exactly as before - while
# a recording that HAS one must have it pinned, or a replay would drop held
# Sprint and still report PASS.
SIDECARS = ("input", "input.vis", "input.ticks", "input.move", "input.act",
            "input.pointer", "input.wheel", "input.wfill", "input.spec",
            "state.bin", "start-config.ini", "start-eeprom.bin")


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def env_record(path: Path) -> dict[str, str]:
    values = {}
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        key, sep, value = line.partition("=")
        if sep:
            values[key] = value
    return values


def catalog(args: argparse.Namespace) -> int:
    corpus = args.corpus.resolve()
    if not corpus.is_dir() or args.manifest.exists():
        raise ValueError("corpus must exist and manifest must be new")
    cases = []
    for source in sorted(corpus.rglob("state.bin")):
        run = source.parent
        if not (run / "input").is_file() or not (run / "env").is_file():
            continue
        files = {name: sha256(run / name) for name in SIDECARS if (run / name).is_file()}
        marks = []
        for path in sorted(run.glob("mark-*.txt")):
            body = path.read_text(encoding="utf-8", errors="replace")
            frame = re.search(r"^pumped-frame\s+(\d+)", body, re.M)
            vi = re.search(r"^vi-retrace-index\s+(\d+)", body, re.M)
            if not frame or not vi:
                raise ValueError(f"unparseable mark: {path}")
            marks.append({"name": path.stem, "pumped_frame": int(frame[1]),
                          "vi_index": int(vi[1]), "sha256": sha256(path)})
        source_env = env_record(run / "env")
        source_rom = Path(source_env.get("SL_ROM", ""))
        if not source_rom.is_file():
            raise ValueError(f"source ROM unavailable for hash pin: {run}")
        # Only simulation inputs are carried forward. Paths to the owner's
        # install, save, asset roots and run folder never enter the manifest.
        options = {key: source_env[key] for key in
                   ("SL_RNG_SEED", "SL_UNLOCK_ALL_CHEATS", "SL_BOOT_LEVEL",
                    "SL_BOOT_DIFFICULTY", "SL_CHEATS") if key in source_env}
        cases.append({"id": run.name, "path": run.relative_to(corpus).as_posix(),
                      "files": files, "marks": marks, "options": options,
                      "rom_sha256": sha256(source_rom)})
    if not cases:
        raise ValueError("no recording with input, env and state.bin found")
    manifest = {"schema": SCHEMA, "cases": cases}
    args.manifest.parent.mkdir(parents=True, exist_ok=True)
    args.manifest.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(f"cataloged {len(cases)} case(s), {sum(len(c['marks']) for c in cases)} F8 marks: {args.manifest}")
    return 0


def capture(args: argparse.Namespace) -> int:
    """Record a short deterministic private case with a scratch save/profile."""
    out = args.out.resolve() if args.out else None
    if not out or out.exists() or (ROOT / "build/diag").resolve() not in out.parents:
        raise ValueError("--out must be a new directory under build/diag")
    if args.frames < 10 or args.frames > 10000:
        raise ValueError("capture needs 10..10000 frames")
    exe, rom = args.exe.resolve(), args.rom.resolve()
    if not exe.is_file() or not rom.is_file():
        raise ValueError("executable and owned ROM must exist")
    out.mkdir(parents=True)
    for name in ("assets", "crashes", "runs", "appdata"):
        (out / name).mkdir()
    (out / "config.ini").write_text("\n", encoding="utf-8")
    env = {key: value for key, value in os.environ.items() if not key.upper().startswith("SL_")}
    env.update({"SL_ROM": str(rom), "SL_BOOT_LEVEL": str(args.capture_level),
                "SL_RNG_SEED": args.seed, "SL_FRAMES": str(args.frames),
                "SL_RUN": "1", "SL_RUN_TRACE": "1", "SL_RUN_DIR": str(out / "runs"),
                "SL_WINDOW": "0", "SL_AUDIO": "0", "SL_CONFIG": str(out / "config.ini"),
                "SL_EEPROM_RW": str(out / "eeprom.bin"),
                "SL_ASSET_OVERRIDE_DIR": str(out / "assets"),
                "SL_CRASH_DIR": str(out / "crashes"),
                "SL_CRASH_LOG": str(out / "crashes/crash.txt"),
                "LOCALAPPDATA": str(out / "appdata")})
    try:
        proc = subprocess.run([str(exe)], cwd=out, env=env, capture_output=True,
                              timeout=args.timeout, creationflags=subprocess.CREATE_NO_WINDOW)
        code, stdout, stderr = proc.returncode, proc.stdout, proc.stderr
    except subprocess.TimeoutExpired as exc:
        code, stdout, stderr = 124, exc.stdout or b"", exc.stderr or b""
    (out / "stdout.txt").write_bytes(stdout)
    (out / "stderr.txt").write_bytes(stderr)
    recordings = list((out / "runs").glob("*/state.bin"))
    print(f"capture exit={code}, recordings={len(recordings)}, evidence={out}")
    return 0 if code == 0 and len(recordings) == 1 else 1


def records(path: Path):
    """Yield complete SLNATIVE records; reject truncation and trailing bytes."""
    with path.open("rb") as f:
        if f.read(8) != b"SLNATIVE":
            raise ValueError(f"{path}: wrong trace header")
        while True:
            header = f.read(26)
            if not header:
                return
            if len(header) != 26:
                raise ValueError(f"{path}: truncated record header")
            tick, frame = struct.unpack_from(">II", header)
            count = struct.unpack_from(">H", header, 24)[0]
            body = f.read(count * 10)
            if len(body) != count * 10:
                raise ValueError(f"{path}: truncated entities at tick {tick}")
            entities = {struct.unpack_from(">H", body, i)[0]: body[i + 2:i + 10]
                        for i in range(0, len(body), 10)}
            yield tick, frame, header[8:24], entities


def compare(expected: Path, actual: Path) -> dict:
    """Find the earliest state difference without loading a long run into RAM."""
    import itertools
    count = 0
    first = None
    last_frame = 0
    exp_iter = records(expected)
    got_iter = records(actual)
    for want, got in itertools.zip_longest(exp_iter, got_iter):
        if want is None or got is None:
            return {"matched_ticks": count, "last_frame": last_frame,
                    "first_difference": first,
                    "length": "actual-longer" if want is None else "actual-shorter"}
        count += 1
        last_frame = got[1]
        if first is None:
            fields = []
            if want[:2] != got[:2]:
                fields.append("tick-or-frame")
            for key, label in ((0xFFFF, "player"), (0xFFFE, "props")):
                if want[3].get(key) != got[3].get(key):
                    fields.append(label)
            if want[2] != got[2]:
                fields.append("composite")
            chr_keys = {key for key in want[3] | got[3] if key < 0xFFFE}
            changed = [key for key in chr_keys if want[3].get(key) != got[3].get(key)]
            if changed:
                fields.append(f"characters:{len(changed)}")
            if fields:
                first = {"record": count, "expected_tick": want[0], "actual_tick": got[0],
                         "expected_frame": want[1], "actual_frame": got[1], "fields": fields,
                         "first_character_keys": sorted(changed)[:8]}
    return {"matched_ticks": count, "last_frame": last_frame,
            "first_difference": first, "length": "equal"}


def safe_case_path(corpus: Path, value: str) -> Path:
    path = (corpus / value).resolve()
    if path != corpus and corpus not in path.parents:
        raise ValueError(f"case escapes corpus: {value}")
    return path


def run_case(case: dict, corpus: Path, exe: Path, rom: Path,
             out: Path, frames: int, timeout: int) -> dict:
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]{0,127}", case["id"]):
        raise ValueError(f"unsafe case id: {case['id']!r}")
    source = safe_case_path(corpus, case["path"])
    if sha256(rom) != case.get("rom_sha256"):
        return {"id": case["id"], "result": "INCOMPLETE",
                "reason": "ROM hash does not match source recording"}
    if any(name not in SIDECARS for name in case["files"]):
        raise ValueError(f"unexpected source file in {case['id']}")
    required = {"input", "input.vis", "input.ticks", "state.bin", "start-config.ini"}
    if not required.issubset(case["files"]):
        return {"id": case["id"], "result": "INCOMPLETE",
                "reason": "required replay evidence absent in manifest",
                "missing": sorted(required - case["files"].keys())}
    bad = [name for name, digest in case["files"].items()
           if not (source / name).is_file() or sha256(source / name) != digest]
    if bad:
        return {"id": case["id"], "result": "INCOMPLETE",
                "reason": "source evidence missing or changed", "files": bad}
    bad_marks = [mark["name"] for mark in case["marks"]
                 if not re.fullmatch(r"mark-\d{3}", mark["name"])
                 or not (source / (mark["name"] + ".txt")).is_file()
                 or sha256(source / (mark["name"] + ".txt")) != mark["sha256"]]
    if bad_marks:
        return {"id": case["id"], "result": "INCOMPLETE",
                "reason": "F8 marker evidence missing or changed", "marks": bad_marks}
    case_out = out / case["id"]
    case_out.mkdir()
    for name in ("assets", "crashes", "appdata"):
        (case_out / name).mkdir()
    shutil.copyfile(source / "start-config.ini", case_out / "config.ini")
    if "start-eeprom.bin" in case["files"]:
        shutil.copyfile(source / "start-eeprom.bin", case_out / "eeprom.bin")
    env = {key: value for key, value in os.environ.items() if not key.upper().startswith("SL_")}
    env.update(case["options"])
    env.update({"SL_ROM": str(rom), "SL_INPUT": str(source / "input"),
                "SL_TRACE_OUT": str(case_out / "state.bin"),
                "SL_CONFIG": str(case_out / "config.ini"),
                "SL_EEPROM_RW": str(case_out / "eeprom.bin"),
                "SL_ASSET_OVERRIDE_DIR": str(case_out / "assets"),
                "SL_CRASH_DIR": str(case_out / "crashes"),
                "SL_CRASH_LOG": str(case_out / "crashes/crash.txt"),
                "LOCALAPPDATA": str(case_out / "appdata"),
                "SL_RUN": "0", "SL_WINDOW": "0", "SL_AUDIO": "0"})
    if frames:
        env["SL_FRAMES"] = str(frames)
    else:
        # A full playthrough must not inherit the engine's 1000-frame default.
        env["SL_FRAMES"] = str((source / "input.ticks").stat().st_size)
    start = time.monotonic()
    try:
        proc = subprocess.run([str(exe)], cwd=case_out, env=env, capture_output=True,
                              timeout=timeout, creationflags=subprocess.CREATE_NO_WINDOW)
        code, stdout, stderr = proc.returncode, proc.stdout, proc.stderr
    except subprocess.TimeoutExpired as exc:
        code, stdout, stderr = 124, exc.stdout or b"", exc.stderr or b""
    (case_out / "stdout.txt").write_bytes(stdout)
    (case_out / "stderr.txt").write_bytes(stderr)
    result = {"id": case["id"], "exit": code, "seconds": round(time.monotonic() - start, 2),
              "requested_frames": frames, "marks": case["marks"]}
    if b"exact run sidecars are incomplete or mismatched" in stderr:
        result.update(result="INCOMPLETE", reason="recorded sidecars cannot form an exact replay")
    elif not (case_out / "state.bin").is_file():
        result.update(result="FAIL", reason="no native state trace")
    else:
        result.update(compare(source / "state.bin", case_out / "state.bin"))
        result["result"] = ("PASS" if code == 0 and result["length"] == "equal"
                            and result["first_difference"] is None and frames == 0
                            else "PARTIAL" if code == 0 and frames > 0
                            and result["first_difference"] is None
                            and result["length"] == "actual-shorter" else "FAIL")
    result["covered_marks"] = [m["name"] for m in case["marks"]
                               if m["pumped_frame"] <= result.get("last_frame", 0) * 2]
    return result


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("command", choices=("catalog", "run", "capture"))
    parser.add_argument("--corpus", type=Path)
    parser.add_argument("--manifest", type=Path)
    parser.add_argument("--exe", type=Path, default=ROOT / "build/win64/sightline.exe")
    parser.add_argument("--rom", type=Path, default=ROOT / "baserom.u.z64")
    parser.add_argument("--out", type=Path)
    parser.add_argument("--case")
    parser.add_argument("--frames", type=int, default=0,
                        help="diagnostic prefix; reports PARTIAL even when it matches")
    parser.add_argument("--capture-level", type=int, default=33)
    parser.add_argument("--seed", default="0000000078fb48d9")
    parser.add_argument("--timeout", type=int, default=3600)
    args = parser.parse_args()
    try:
        if args.command == "capture":
            return capture(args)
        if args.corpus is None or args.manifest is None:
            raise ValueError("--corpus and --manifest are required for catalog/run")
        if args.command == "catalog":
            return catalog(args)
        corpus, exe, rom = args.corpus.resolve(), args.exe.resolve(), args.rom.resolve()
        out = args.out.resolve() if args.out else None
        if not out or out.exists() or (ROOT / "build/diag").resolve() not in out.parents:
            raise ValueError("--out must be a new directory under build/diag")
        if not exe.is_file() or not rom.is_file():
            raise ValueError("executable and owned ROM must exist")
        manifest = json.loads(args.manifest.read_text(encoding="utf-8"))
        if manifest.get("schema") != SCHEMA or not manifest.get("cases"):
            raise ValueError("unsupported or empty manifest")
        selected = [case for case in manifest["cases"]
                    if not args.case or case["id"] == args.case]
        if not selected:
            raise ValueError("case not in manifest")
        out.mkdir(parents=True)
        report = {"schema": SCHEMA, "manifest_sha256": sha256(args.manifest),
                  "exe_sha256": sha256(exe), "rom_sha256": sha256(rom),
                  "cases": []}
        for case in selected:
            entry = run_case(case, corpus, exe, rom, out, args.frames, args.timeout)
            report["cases"].append(entry)
            (out / "report.json").write_text(json.dumps(report, indent=2) + "\n")
            print(f"{case['id']}: {entry['result']} {entry.get('first_difference') or entry.get('reason', '')}")
        return 0 if all(case["result"] == "PASS" for case in report["cases"]) else 1
    except (OSError, ValueError, KeyError, json.JSONDecodeError) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
