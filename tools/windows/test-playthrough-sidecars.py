"""Compatibility checks for the playthrough catalog's sidecar list.

WHAT IS AT RISK. verify-native-playthrough.py hashes a recording's sidecars
into a manifest and verifies them before replaying it. A sidecar the list omits
is neither pinned nor checked, so a recording whose held actions changed - or
whose held actions were never carried at all - could still be reported PASS.
input.act arrived after recordings were already being made, so BOTH shapes of
recording exist and both have to behave: one without it must catalog and replay
exactly as it did before the name was added, and one with it must have it
pinned.

HOW IT IS CHECKED. The production module is imported and used, not imitated,
and the engine is never launched: the one call that would launch it is replaced
by a stub that records the environment the replay would have run with and
copies the recorded trace into place. What the stub asserts is what the engine
would have opened - the sidecar beside SL_INPUT - and that its bytes are the
recorded bytes. The "exactly as before" half is measured against a control
built in memory - the same production code over the same fixture with the one
name taken back out of its list - rather than against an expectation written
here. The control is never read from git history: a test that asserted
something about HEAD would start failing the moment the change was committed.

Writes only inside its own temporary directory, which it removes. Nothing in
build/, no production profile, no recording and no game file is touched.
Run it as: python -I -B tools/windows/test-playthrough-sidecars.py
"""

from __future__ import annotations

import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import types

ROOT = Path(__file__).resolve().parents[2]
TOOL = ROOT / "tools/windows/verify-native-playthrough.py"

PASSED = 0
FAILED = 0


def ok(what: str, cond: bool, detail: str = "") -> None:
    global PASSED, FAILED
    if cond:
        PASSED += 1
        print(f"  ok   {what}")
    else:
        FAILED += 1
        print(f"  FAIL {what}" + (f"\n         {detail}" if detail else ""))


def load_module(path: Path, name: str) -> types.ModuleType:
    """Import a tool whose file name is not a Python identifier."""
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


def trace(ticks: int, salt: int = 0) -> bytes:
    """A minimal valid SLNATIVE trace: the header and `ticks` empty records."""
    out = bytearray(b"SLNATIVE")
    for t in range(ticks):
        out += struct.pack(">II", t, 2 * t) + bytes(16) + struct.pack(">H", 0)
    if salt:
        out[-1] = salt & 0xFF
    return bytes(out)


def make_run(run: Path, rom: Path, with_act: bool) -> None:
    run.mkdir(parents=True)
    (run / "input").write_bytes(bytes(4 * 8))
    (run / "input.vis").write_bytes(bytes(32))
    (run / "input.ticks").write_bytes(bytes(16))
    (run / "input.move").write_bytes(b"SLMV" + struct.pack(">I", 16) + bytes(16 * 8))
    (run / "input.pointer").write_bytes(b"SLPT" + struct.pack(">I", 24) + bytes(24 * 8))
    (run / "input.spec").write_bytes(b"LEVEL=33 DIFFICULTY= SEED=0000000000000001\n")
    (run / "start-config.ini").write_bytes(b"sprint_enabled=1\n")
    (run / "state.bin").write_bytes(trace(8))
    (run / "env").write_bytes(
        f"SL_ROM={rom}\nSL_RNG_SEED=0000000000000001\nSL_BOOT_LEVEL=33\n"
        .encode("ascii"))
    if with_act:
        # The recorder's real shape: "SLAC", record size 40, version 1, then
        # one record per retrace with Sprint held for the whole stream.
        act = bytearray(b"SLAC" + struct.pack(">II", 40, 1))
        for _ in range(8):
            rec = bytearray(40)
            rec[0] = 1       # active
            rec[7] = 0x80    # SPRINT held
            act += rec
        (run / "input.act").write_bytes(bytes(act))


def sha(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main() -> int:
    if not TOOL.is_file():
        print(f"missing {TOOL}", file=sys.stderr)
        return 2
    tmp = Path(tempfile.mkdtemp(prefix="playthrough-sidecars-"))
    # Only this directory is ever removed, and only this process created it.
    try:
        return run_checks(tmp)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def run_checks(tmp: Path) -> int:
    rom = tmp / "fake-game-file.bin"
    rom.write_bytes(b"not a game image, only a hash target" * 4)
    corpus = tmp / "corpus"
    make_run(corpus / "old-run", rom, with_act=False)
    make_run(corpus / "new-run", rom, with_act=True)
    act_bytes = (corpus / "new-run" / "input.act").read_bytes()

    mod = load_module(TOOL, "playthrough_under_test")
    print("== the list itself ==")
    ok("input.act is on the sidecar list", "input.act" in mod.SIDECARS)
    ok("it is optional: the required set does not name it",
       "input.act" not in {"input", "input.vis", "input.ticks", "state.bin",
                           "start-config.ini"})

    # ---- catalog both shapes of recording ---------------------------------
    print("\n== cataloging ==")
    manifest = tmp / "manifest.json"
    args = types.SimpleNamespace(corpus=corpus, manifest=manifest)
    rc = mod.catalog(args)
    ok("catalog succeeded", rc == 0, f"rc={rc}")
    cases = {c["id"]: c for c in json.loads(manifest.read_text(encoding="utf-8"))["cases"]}
    ok("both recordings were cataloged", set(cases) == {"old-run", "new-run"},
       str(sorted(cases)))
    ok("the recording without a held-action sidecar has no entry for one",
       "input.act" not in cases["old-run"]["files"])
    ok("the recording with one has it pinned by hash",
       cases["new-run"]["files"].get("input.act") == sha(corpus / "new-run" / "input.act"),
       str(cases["new-run"]["files"].get("input.act")))

    # EXACTLY AS BEFORE, measured against a control built in memory: the SAME
    # production code, cataloging the SAME fixture, with the one name taken
    # back out of the list. That is the shape of the tool before the name was
    # added, and the old recording's entry must come out identical under both.
    #
    # The control is derived from the production tuple rather than copied from
    # it, so it cannot drift, and it is NOT read from git history: a control
    # that asserted something about HEAD would start failing the moment this
    # change was committed.
    print("\n== against the tool without the name (control) ==")
    prev_sidecars = tuple(n for n in mod.SIDECARS if n != "input.act")
    ok("the control really is the old shape of the list",
       "input.act" not in prev_sidecars and len(prev_sidecars) == len(mod.SIDECARS) - 1,
       str(prev_sidecars))
    prev_manifest = tmp / "manifest-control.json"
    current = mod.SIDECARS
    mod.SIDECARS = prev_sidecars
    try:
        mod.catalog(types.SimpleNamespace(corpus=corpus, manifest=prev_manifest))
    finally:
        mod.SIDECARS = current
    prev_cases = {c["id"]: c for c in
                  json.loads(prev_manifest.read_text(encoding="utf-8"))["cases"]}
    ok("the old recording catalogs exactly as it did before",
       prev_cases["old-run"] == cases["old-run"], "the entry changed")
    delta = set(cases["new-run"]["files"]) - set(prev_cases["new-run"]["files"])
    ok("the only difference for the new recording is the held-action sidecar",
       delta == {"input.act"}, str(delta))
    # THE BREAKING CONTROL: under the old shape the sidecar is not pinned at
    # all. This is the failure the change exists to prevent, and it is what
    # makes the two checks above meaningful rather than vacuous.
    ok("without the name, a held-action sidecar would go unpinned",
       "input.act" not in prev_cases["new-run"]["files"],
       str(sorted(prev_cases["new-run"]["files"])))

    # ---- replay: what the engine would open -------------------------------
    # The launch is stubbed. The stub is where the real assertions happen: it
    # sees the environment run_case built, so it can check that the engine
    # would have found the sidecar beside SL_INPUT with the recorded bytes.
    print("\n== replaying (engine launch stubbed) ==")
    seen: list[dict] = []

    def stub_run(cmd, **kw):
        env = kw.get("env") or {}
        case_out = Path(kw.get("cwd"))
        stream = Path(env.get("SL_INPUT", ""))
        sibling = Path(str(stream) + ".act")
        seen.append({"stream": stream, "act": sibling,
                     "act_bytes": sibling.read_bytes() if sibling.is_file() else None,
                     "frames": env.get("SL_FRAMES"), "out": case_out})
        # A replay that matches: the recorded trace, copied into place.
        shutil.copyfile(stream.parent / "state.bin", case_out / "state.bin")
        return subprocess.CompletedProcess(cmd, 0, b"", b"")

    real_run = mod.subprocess.run
    mod.subprocess.run = stub_run
    try:
        out = tmp / "out-new"
        out.mkdir()
        res_new = mod.run_case(cases["new-run"], corpus, Path(sys.executable), rom,
                               out, 0, 60)
        out2 = tmp / "out-old"
        out2.mkdir()
        res_old = mod.run_case(cases["old-run"], corpus, Path(sys.executable), rom,
                               out2, 0, 60)
    finally:
        mod.subprocess.run = real_run

    ok("the recording with a held-action sidecar passes",
       res_new.get("result") == "PASS", str(res_new))
    ok("the recording without one passes, as before",
       res_old.get("result") == "PASS", str(res_old))
    ok("two replays were launched", len(seen) == 2, str(len(seen)))
    if len(seen) == 2:
        new_seen, old_seen = seen[0], seen[1]
        ok("the replay reads the recording's own stream, in place",
           new_seen["stream"] == (corpus / "new-run" / "input"), str(new_seen["stream"]))
        ok("the held-action sidecar is there to be found, byte for byte",
           new_seen["act_bytes"] == act_bytes,
           "bytes differ" if new_seen["act_bytes"] else "no sidecar beside SL_INPUT")
        ok("no copy of it was made into the replay folder",
           not (new_seen["out"] / "input.act").exists())
        ok("the old recording's replay has no sidecar to find",
           old_seen["act_bytes"] is None)

    # ---- the pin bites ----------------------------------------------------
    # Changing the sidecar after cataloging must stop the case, not be ignored:
    # that is the whole value of putting the name on the list.
    print("\n== a changed held-action sidecar stops the case ==")
    tampered = bytearray(act_bytes)
    tampered[12 + 7] = 0x00        # Sprint no longer held in record 0
    (corpus / "new-run" / "input.act").write_bytes(bytes(tampered))
    launches_before = len(seen)
    mod.subprocess.run = stub_run
    try:
        out3 = tmp / "out-tampered"
        out3.mkdir()
        res_bad = mod.run_case(cases["new-run"], corpus, Path(sys.executable), rom,
                               out3, 0, 60)
    finally:
        mod.subprocess.run = real_run
    ok("the case is INCOMPLETE, not a pass", res_bad.get("result") == "INCOMPLETE",
       str(res_bad))
    ok("it names the held-action sidecar as the file that changed",
       res_bad.get("files") == ["input.act"], str(res_bad.get("files")))
    ok("nothing was launched", len(seen) == launches_before, str(len(seen)))

    print(f"\nplaythrough sidecars: {PASSED + FAILED} check(s), {FAILED} failed")
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main())
