#!/usr/bin/env python3
"""Report pointer/integer size casts in the Win64 game translation units.

This is an audit aid, not a release gate: the decompilation also has intentional
32-bit data offsets, so each diagnostic needs a source-level review. It does not
build, run, or alter the game or player data.
"""

import argparse
import json
import os
from pathlib import Path
import re
import subprocess


ROOT = Path(__file__).resolve().parents[2]
COMPILER = Path(r"C:\msys64\mingw64\bin\x86_64-w64-mingw32-gcc.exe")
WARNING = re.compile(r"^(.+?):(\d+):(\d+): warning: (.+)$")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, help="optional JSON report path")
    args = parser.parse_args()
    if not COMPILER.is_file():
        parser.error(f"Win64 compiler missing: {COMPILER}")

    flags = [
        "-m64", "-std=gnu89", "-fms-extensions", "-fno-builtin",
        "-fno-common", "-mno-ms-bitfields", "-fsyntax-only",
        "-Wpointer-to-int-cast", "-Wint-to-pointer-cast",
        "-Wimplicit-function-declaration", "-Wint-conversion",
        "-DVERSION_US", "-DLANG_US", "-DREFRESH_NTSC",
        "-DLEFTOVERDEBUG", "-DLEFTOVERSPECTRUM", "-DBUGFIX_R0",
        "-DBYTEMATCH", "-DTARGET_N64", "-D_LANGUAGE_C",
        "-I.", "-Iinclude", "-Iinclude/PR", "-Isrc", "-Isrc/game",
        "-Isrc/inflate", "-Isrc/libultra",
    ]
    results = []
    implicit = []
    conversions = []
    failed = []
    env = os.environ.copy()
    env["PATH"] = str(COMPILER.parent) + os.pathsep + env.get("PATH", "")
    for source in sorted((ROOT / "src/game").glob("*.c")):
        # build.ps1 transforms chraidata.c before compiling it.
        if source.name in {"chraidata.c", "crash.c"}:
            continue
        rel = source.relative_to(ROOT).as_posix()
        process = subprocess.run(
            [str(COMPILER), *flags, rel], cwd=ROOT,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
            encoding="utf-8", errors="replace", check=False, env=env,
        )
        if process.returncode:
            failed.append({"file": rel, "exit_code": process.returncode,
                           "stderr": process.stderr[-3000:]})
        for line in process.stderr.splitlines():
            match = WARNING.match(line)
            if not match:
                continue
            message = match.group(4)
            item = {"file": match.group(1).replace("\\", "/"),
                    "line": int(match.group(2)),
                    "column": int(match.group(3)),
                    "message": message}
            if "implicit declaration of function" in message:
                implicit.append(item)
                continue
            if "[-Wint-conversion]" in message:
                conversions.append(item)
                continue
            if "cast from pointer to integer of different size" not in message \
                    and "cast to pointer from integer of different size" not in message:
                continue
            results.append(item)

    report = {"compiler": str(COMPILER), "sources": len(list((ROOT / "src/game").glob("*.c"))) - 2,
              "warnings": results, "implicit_functions": implicit,
              "int_conversions": conversions, "failed": failed}
    if args.output:
        output = args.output.resolve()
        output.parent.mkdir(parents=True, exist_ok=True)
        output.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(f"Win64 pointer width audit: {len(results)} size-cast warnings; "
          f"{len(implicit)} implicit function warnings; "
          f"{len(conversions)} int conversion warnings; "
          f"{len(failed)} compile failures")
    for item in results[:40]:
        print(f"{item['file']}:{item['line']}: {item['message']}")
    if len(results) > 40:
        print(f"... {len(results) - 40} more in JSON report")
    for item in implicit[:25]:
        print(f"{item['file']}:{item['line']}: {item['message']}")
    if len(implicit) > 25:
        print(f"... {len(implicit) - 25} more implicit declarations in JSON report")
    for item in conversions[:25]:
        print(f"{item['file']}:{item['line']}: {item['message']}")
    if len(conversions) > 25:
        print(f"... {len(conversions) - 25} more int conversions in JSON report")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
