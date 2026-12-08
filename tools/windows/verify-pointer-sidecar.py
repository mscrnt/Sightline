"""Record and replay a native title-menu pointer route on Win32 and Win64.

This catches a gap the state trace alone misses: the game can produce identical
state hashes while a mouse click enters a different front-end menu. The probe
uses the normal SDL pointer and A-button path in an isolated windowed run.
All outputs, including ROM-derived captures, stay under ignored build/diag.
"""

from __future__ import annotations

import argparse
import hashlib
import os
from pathlib import Path
import re
import struct
import subprocess
import uuid


ROOT = Path(__file__).resolve().parents[2]
MENU = re.compile(rb"sightline front: menu (-?\d+) -> (-?\d+)")
EXPECTED = [(b"-2", b"5"), (b"5", b"6"), (b"6", b"7")]
SEED = "000000003231b8a1"
PROBE = ";".join(
    [f"{frame}:320,240,click" for frame in range(10, 451, 40)]
    + ["490:450,300,click", "530:100,120,click"]
)


def run(exe: Path, out: Path, input_stream: Path | None = None) -> bytes:
    out.mkdir()
    env = {k: v for k, v in os.environ.items() if not k.startswith("SL_")}
    env.update(
        SL_ROM=str(ROOT / "baserom.u.z64"),
        SL_BOOT_LEVEL="90",
        SL_FRAMES="1200",
        SL_WINDOW="1",
        SL_WINDOW_SIZE="640x480",
        SL_AUDIO="0",
        SL_RUN="0",
        SL_VI_CATCHUP="0",
        SL_RNG_SEED=SEED,
        SL_CONFIG=str(out / "settings.ini"),
        SL_EEPROM_RW=str(out / "eeprom.bin"),
        SL_TRACE_OUT=str(out / "state.bin"),
        SL_INPUT_DEBUG="1",
        SL_ASSET_OVERRIDE_DIR=str(exe.parent / "data" / "asset-overrides"),
    )
    if input_stream is None:
        stream = out / "input"
        env.update(
            SL_POINTER_PROBE=PROBE,
            SL_INPUT_RECORD=str(stream),
            SL_MOVE_RECORD=str(stream) + ".move",
            SL_POINTER_RECORD=str(stream) + ".pointer",
            SL_VIS_RECORD=str(stream) + ".vis",
            SL_TICKS_RECORD=str(stream) + ".ticks",
        )
    else:
        env["SL_INPUT"] = str(input_stream)
        env["SL_POINTER_RECORD"] = str(out / "roundtrip.pointer")
    proc = subprocess.run(
        [str(exe)], cwd=ROOT, env=env, capture_output=True,
        timeout=90, creationflags=subprocess.CREATE_NO_WINDOW,
    )
    (out / "stdout.txt").write_bytes(proc.stdout)
    (out / "stderr.txt").write_bytes(proc.stderr)
    if proc.returncode != 0 or b"survived 1200 pumped frames" not in proc.stderr:
        raise AssertionError(f"{exe.name} failed; see {out / 'stderr.txt'}")
    menus = MENU.findall(proc.stderr)
    if menus != EXPECTED:
        raise AssertionError(f"menu route {menus!r} != {EXPECTED!r}; see {out / 'stderr.txt'}")
    return (out / "state.bin").read_bytes()


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--x86-diag", required=True)
    parser.add_argument("--x64-diag", required=True)
    args = parser.parse_args()
    if not (ROOT / "baserom.u.z64").is_file():
        parser.error("local compatible game file is required")
    exes = {
        arch: ROOT / "build" / "diag" / getattr(args, f"{arch}_diag") / "sightline.exe"
        for arch in ("x86", "x64")
    }
    if not all(exe.is_file() for exe in exes.values()):
        parser.error("both isolated executables must exist")
    out = ROOT / "build" / "diag" / ("pointer-sidecar-" + uuid.uuid4().hex[:8])
    out.mkdir()

    original = run(exes["x64"], out / "record")
    stream = out / "record" / "input"
    pointer = (out / "record" / "input.pointer").read_bytes()
    if pointer[:8] != b"SLPT" + struct.pack(">I", 24):
        raise AssertionError("bad pointer sidecar header")
    if (len(pointer) - 8) // 24 != len(stream.read_bytes()) // 4:
        raise AssertionError("pointer and pad record counts differ")
    records = [pointer[i:i + 24] for i in range(8, len(pointer), 24)]
    positions = {struct.unpack(">ii", rec[4:12]) for rec in records if rec[0] & 1}
    if not {(320, 240), (450, 300), (100, 120)} <= positions:
        raise AssertionError("pointer positions were not captured")

    for arch in ("x64", "x86"):
        replay_dir = out / ("replay-" + arch)
        replay = run(exes[arch], replay_dir, stream)
        if replay != original:
            raise AssertionError(f"{arch} state trace differs from live recording")
        roundtrip = (replay_dir / "roundtrip.pointer").read_bytes()
        if not pointer.startswith(roundtrip):
            raise AssertionError(f"{arch} pointer re-recording changed VI samples")
    print("menu route, state trace, and pointer sidecar: PASS (Win32 and Win64)")
    print("state SHA256:", hashlib.sha256(original).hexdigest())
    print("evidence:", out)


if __name__ == "__main__":
    main()
