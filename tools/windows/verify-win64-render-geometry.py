#!/usr/bin/env python3
"""Compare first-frame display-list reachability across Windows builds.

This checks command counts and coarse geometry, not pixel or gameplay parity.
Each run uses the isolated settings and save paths provided by
verify-win64-render-start.py. Reports and ROM-derived logs stay under build/.
"""

import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import uuid


ROOT = Path(__file__).resolve().parents[2]
RUNNER = Path(__file__).with_name("verify-win64-render-start.py")
PLAYABLE_STAGES = (9, 20, *range(22, 31), *range(32, 38), 39, 41)
FRAME = re.compile(
    r"sl_dl: frame 1 cmds=(?P<cmds>\d+) vtx=(?P<vtx>\d+)"
    r"\(rej=(?P<rej>\d+)\) tris=(?P<tris>\d+) unknown=(?P<unknown>\d+) "
    r"bounds x\[(?P<xmin>-?\d+),(?P<xmax>-?\d+)\] "
    r"y\[(?P<ymin>-?\d+),(?P<ymax>-?\d+)\] "
    r"z\[(?P<zmin>-?\d+),(?P<zmax>-?\d+)\]"
)
FRAME_FIELDS = ("cmds", "vtx", "tris", "xmin", "xmax", "ymin", "ymax", "zmin", "zmax")


def run_stage(architecture, stage):
    process = subprocess.run(
        [sys.executable, str(RUNNER), "--architecture", architecture,
         "--stage", str(stage), "--runs", "1"],
        cwd=ROOT, text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        timeout=90,
    )
    match = re.search(r"^evidence: (.+)$", process.stdout, re.MULTILINE)
    report = Path(match.group(1).strip()) if match else None
    data = json.loads(report.read_text(encoding="utf-8")) if report and report.is_file() else None
    run = data["runs"][0] if data and len(data.get("runs", [])) == 1 else None
    frame = FRAME.fullmatch(run["frame"]) if run else None
    fields = {key: int(value) for key, value in frame.groupdict().items()} if frame else None
    passed = process.returncode == 0 and bool(data and data.get("all_passed")) and \
        bool(run and run.get("passed")) and fields is not None
    return {
        "passed": passed, "report": str(report) if report else None,
        "binary_sha256": data.get("sha256") if data else None,
        "frame": fields, "stdout": process.stdout, "stderr": process.stderr,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stage", type=int, action="append", dest="stages",
                        help="one stage to compare; repeat to select several")
    args = parser.parse_args()
    stages = tuple(args.stages) if args.stages else PLAYABLE_STAGES
    if not stages or any(stage not in PLAYABLE_STAGES for stage in stages):
        parser.error("stages must be playable campaign stage IDs")

    rows = []
    all_passed = True
    for stage in stages:
        x86 = run_stage("x86", stage)
        x64 = run_stage("x64", stage)
        mismatches = []
        if x86["passed"] and x64["passed"]:
            mismatches = [field for field in FRAME_FIELDS
                          if x86["frame"][field] != x64["frame"][field]]
        passed = x86["passed"] and x64["passed"] and not mismatches
        rows.append({"stage": stage, "passed": passed, "mismatches": mismatches,
                     "x86": x86, "x64": x64})
        all_passed &= passed
        print(f"stage {stage}: {'OK' if passed else 'FAIL'}"
              f"{' fields=' + ','.join(mismatches) if mismatches else ''}", flush=True)

    report_dir = ROOT / "build" / "win64"
    report = report_dir / f"geometry-parity-{uuid.uuid4().hex[:12]}.json"
    report.write_text(json.dumps({
        "scope": "first windowed frame display-list command, vertex and triangle counts "
                 "plus coordinate bounds; "
                 "no pixel, audio, gameplay, or cartridge parity",
        "runner_sha256": hashlib.sha256(RUNNER.read_bytes()).hexdigest(),
        "all_passed": all_passed, "stages": rows,
    }, indent=2) + "\n", encoding="utf-8")
    print(f"evidence: {report}")
    return 0 if all_passed else 1


if __name__ == "__main__":
    sys.exit(main())
