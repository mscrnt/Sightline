#!/usr/bin/env python3
"""Compare bounded Win32 and Win64 native state traces on Windows.

Each run uses the isolated save and settings paths in smoke-stage-headless.py.
This compares native state and, with --audio, raw PCM from the same seeded
headless route. An optional recorded controller stream exercises input-driven
paths. This does not replace cartridge trace-verify or exercise live input,
video, or an audio device.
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
sys.path.insert(0, str(ROOT / "tools" / "trace"))
from nativediff import load_native  # noqa: E402


DEFAULT_STAGES = (9, 20, 22, 23, 24, 25, 26, 27, 28, 29, 30,
                  32, 33, 34, 35, 36, 37, 39, 41, 43, 90)

# Direct-boot IDs from LEVELID in src/bondconstants.h.  A recorded .input
# belongs to its .spec level; pairing it with another stage can still yield a
# perfectly matching Win32/Win64 run, but it is not a replay of that mission.
INPUT_STAGE_IDS = {
    "bunker1": 9, "silo": 20, "statue": 22, "control": 23,
    "archives": 24, "train": 25, "frigate": 26, "bunker2": 27,
    "aztec": 28, "streets": 29, "depot": 30, "egypt": 32,
    "dam": 33, "facility": 34, "runway": 35, "surface": 36,
    "jungle": 37, "caverns": 39, "cradle": 41, "surface2": 43,
}


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def first_difference(left, right):
    for index, (a, b) in enumerate(zip(left, right)):
        if a != b:
            entities = sorted(key for key in a[3].keys() | b[3].keys()
                              if a[3].get(key) != b[3].get(key))
            return {"index": index, "win32_tick": a[0], "win64_tick": b[0],
                    "win32_frame": a[1], "win64_frame": b[1],
                    "composite_differs": a[2] != b[2],
                    "entity_ids": entities}
    if len(left) != len(right):
        return {"index": min(len(left), len(right)),
                "reason": "different trace lengths"}
    return None


def run_stage(arch, stage, frames, timeout, tag, seed, audio, input_stream, diag):
    cmd = [sys.executable, str(ROOT / "tools" / "windows" /
                              "smoke-stage-headless.py"),
           "--architecture", arch, "--stage", str(stage),
           "--frames", str(frames), "--timeout", str(timeout),
           "--tag", tag, "--trace"]
    if diag:
        cmd.extend(("--diag", diag))
    if audio:
        cmd.append("--audio-dump")
    env = {**os.environ, "SL_RNG_SEED": seed}
    if input_stream is not None:
        env["SL_INPUT"] = str(input_stream)
    else:
        env.pop("SL_INPUT", None)
    result = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                            env=env)
    folder = ROOT / "build" / ("diag" if diag else "") / (diag or ("win32" if arch == "x86" else "win64")) / f"smoke-{tag}"
    return result.returncode, folder, result.stdout[-2000:], result.stderr[-2000:]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stages", default=",".join(map(str, DEFAULT_STAGES)),
                        help="comma-separated stage IDs")
    parser.add_argument("--frames", type=int, default=1800)
    parser.add_argument("--expected-ticks", type=int,
                        help="explicit captured-tick count for a recorded input "
                             "that changes the frame schedule")
    parser.add_argument("--jungle-frames", type=int, default=3600,
                        help="frame count for stage 37, if selected")
    parser.add_argument("--timeout", type=int, default=60)
    parser.add_argument("--seed", default="000000003231b8a1")
    parser.add_argument("--audio", action="store_true",
                        help="also require byte-identical stereo PCM output")
    parser.add_argument("--x86-diag", help="use an isolated x86 build/diag directory")
    parser.add_argument("--x64-diag", help="use an isolated x64 build/diag directory")
    parser.add_argument("--input-stream", type=Path,
                        help="replay one recorded controller stream with one stage")
    args = parser.parse_args()
    try:
        stages = [int(part) for part in args.stages.split(",")]
    except ValueError:
        parser.error("--stages must be comma-separated integers")
    if not stages or len(set(stages)) != len(stages):
        parser.error("--stages must be nonempty without duplicates")
    if args.frames < 2 or args.jungle_frames < 2 or args.timeout < 1:
        parser.error("frame counts must be at least two and timeout positive")
    if args.expected_ticks is not None and (
            args.input_stream is None or args.expected_ticks < 1 or
            args.expected_ticks > args.frames):
        parser.error("--expected-ticks requires a recorded input and a count "
                     "between 1 and --frames")
    if len(args.seed) != 16 or any(c not in "0123456789abcdefABCDEF" for c in args.seed):
        parser.error("--seed must be a 16-digit hexadecimal RNG state")
    input_stream = None
    input_spec = None
    if args.input_stream is not None:
        input_stream = args.input_stream.resolve()
        if not input_stream.is_file():
            parser.error(f"input stream does not exist: {input_stream}")
        if len(stages) != 1:
            parser.error("--input-stream requires exactly one --stages value")
        if input_stream.stat().st_size == 0 or input_stream.stat().st_size % 4:
            parser.error("input stream must contain complete four-byte controller samples")
        input_spec = input_stream.with_suffix(".spec")
        if not input_spec.is_file():
            parser.error(f"recorded input needs its level sidecar: {input_spec}")
        declared = next((field[6:] for field in input_spec.read_text(
            encoding="utf-8").split() if field.startswith("LEVEL=")), None)
        if declared not in INPUT_STAGE_IDS:
            parser.error(f"unknown recorded input level in {input_spec}: {declared}")
        if INPUT_STAGE_IDS[declared] != stages[0]:
            parser.error(f"{input_spec} declares {declared} (stage "
                         f"{INPUT_STAGE_IDS[declared]}), not stage {stages[0]}")

    diags = {"x86": args.x86_diag, "x64": args.x64_diag}
    binaries = {arch: (ROOT / "build" / "diag" / diags[arch] if diags[arch]
                       else ROOT / "build" / directory) / "sightline.exe"
                for arch, directory in (("x86", "win32"), ("x64", "win64"))}
    for arch, binary in binaries.items():
        if not binary.is_file():
            parser.error(f"missing {arch} binary: {binary}; build both architectures first")

    run_id = uuid.uuid4().hex[:12]
    summary = {"seed": args.seed, "binaries_sha256":
               {arch: sha256(path) for arch, path in binaries.items()},
               "stages": []}
    if input_stream is not None:
        summary["input_stream"] = str(input_stream)
        summary["input_sha256"] = sha256(input_stream)
        summary["input_spec"] = str(input_spec)
        summary["input_spec_sha256"] = sha256(input_spec)
    failed = False
    for stage in stages:
        frames = args.jungle_frames if stage == 37 else args.frames
        tag = f"parity-{run_id}-{stage}"
        item = {"stage": stage, "frames": frames,
                "expected_ticks": (args.expected_ticks if args.expected_ticks is not None
                                   else frames // 2 - 1)}
        for arch in ("x86", "x64"):
            code, folder, stdout, stderr = run_stage(
                arch, stage, frames, args.timeout, tag, args.seed, args.audio,
                input_stream, diags[arch])
            item[arch] = {"exit": code, "evidence": str(folder)}
            if code != 0:
                item[arch]["output"] = (stdout + stderr)[-2000:]
                failed = True
        if item["x86"]["exit"] == 0 and item["x64"]["exit"] == 0:
            try:
                left = load_native(str(Path(item["x86"]["evidence"]) / "state.bin"))
                right = load_native(str(Path(item["x64"]["evidence"]) / "state.bin"))
            except (OSError, SystemExit) as error:
                item["trace_error"] = str(error)
                failed = True
            else:
                item["ticks"] = {"x86": len(left), "x64": len(right)}
                item["first_difference"] = first_difference(left, right)
                if (len(left) != item["expected_ticks"] or
                    len(right) != item["expected_ticks"] or
                    item["first_difference"] is not None):
                    failed = True
            if args.audio:
                pcm = {arch: Path(item[arch]["evidence"]) / "audio.raw"
                       for arch in ("x86", "x64")}
                if not all(path.is_file() and path.stat().st_size > 0
                           for path in pcm.values()):
                    item["audio"] = {"error": "missing or empty PCM output"}
                    failed = True
                else:
                    hashes = {arch: sha256(path) for arch, path in pcm.items()}
                    lengths = {arch: path.stat().st_size for arch, path in pcm.items()}
                    item["audio"] = {"sha256": hashes, "bytes": lengths,
                                     "equal": (hashes["x86"] == hashes["x64"] and
                                               lengths["x86"] == lengths["x64"])}
                    if not item["audio"]["equal"]:
                        failed = True
        summary["stages"].append(item)
        verdict = "FAIL" if (item.get("first_difference") is not None or
                             "trace_error" in item or
                             item["x86"]["exit"] != 0 or
                             item["x64"]["exit"] != 0 or
                             item.get("ticks", {}).get("x86") != item["expected_ticks"] or
                             item.get("ticks", {}).get("x64") != item["expected_ticks"] or
                             (args.audio and not item.get("audio", {}).get("equal"))) else "OK"
        print(f"stage {stage}: {verdict} {item.get('ticks', {})}"
              f" audio={item.get('audio', {}).get('equal') if args.audio else 'off'}",
              flush=True)

    output_dir = ROOT / "build" / "diag" / args.x64_diag if args.x64_diag else ROOT / "build" / "win64"
    output = output_dir / f"parity-{run_id}.json"
    output.write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
    print(f"evidence: {output}")
    return int(failed)


if __name__ == "__main__":
    sys.exit(main())
