"""Record, craft and replay the native ACTION sidecar (SL_ACT / SL_ACT_RECORD).

WHY THIS EXISTS. The pad stream carries N64 buttons and input.move carries the
four keyboard/mouse movement channels. Neither carries an ACTION, so before
this sidecar a HELD action - Sprint, crouch-hold, a held zoom - could not be
replayed at all, and a movement claim about a held key had no witness that did
not involve a person at a keyboard. There is no synthetic keyboard hook in the
platform layer (the only probe is SL_POINTER_PROBE), so a crafted sidecar is
the only way to drive a held action without live input.

WHAT IS MEASURED, not modelled. Every case runs the real executable through the
real replay path. The crafted bytes are the STIMULUS; what is asserted is what
production code does with them - the bytes it records back, the messages it
refuses with, and its exit code. A mistake in this file's understanding of the
format shows up as a refusal or a byte difference, never as a quiet pass.

All outputs stay under build/diag. No production player data is touched: every
run pins its own config, EEPROM, asset override, crash and run directories.
"""

from __future__ import annotations

import argparse
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import uuid

ROOT = Path(__file__).resolve().parents[2]

MAGIC = b"SLAC"
RECSZ = 40
VERSION = 1
ACTIONS = 14

# Bit per action, enum sl_action order. Only the two this file drives are named.
SPRINT = 1 << 7
CROUCH = 1 << 2
ZOOM_IN_ACTION = 5


def header(magic: bytes = MAGIC, recsz: int = RECSZ, version: int = VERSION) -> bytes:
    return magic + struct.pack(">II", recsz, version)


def record(active: int = 1, held: int = 0, zoom_in: int = 0, zoom_out: int = 0,
           pending: dict[int, int] | None = None, flags_extra: int = 0,
           reserved1: int = 0, reserved_tail: int = 0) -> bytes:
    """One 40-byte record. The keyword faults exist so a case can craft a file
    this version must refuse; they default to the zero every field must hold."""
    counts = [0] * ACTIONS
    for action, count in (pending or {}).items():
        counts[action] = count
    return (
        struct.pack(">BB", (1 if active else 0) | flags_extra, reserved1)
        + struct.pack(">HHH", zoom_in, zoom_out, held)
        + struct.pack(">" + "H" * ACTIONS, *counts)
        + struct.pack(">I", reserved_tail)
    )


def sidecar(records: list[bytes], **head) -> bytes:
    return header(**head) + b"".join(records)


DIAG = ROOT / "build" / "diag"


def fresh_out(path: str) -> Path:
    """A NEW directory under build/diag, or an error.

    Evidence is not overwritten here. Each case writes crafted sidecars, a
    trace and a stderr log; pointed at a folder that already holds some, this
    would replace them and the earlier run would be gone with no record that
    it had ever differed.
    """
    out = Path(path).resolve()
    if DIAG.resolve() not in out.parents:
        raise SystemExit(f"--out must be under {DIAG}: {out}")
    if out.exists():
        raise SystemExit(f"--out already exists, and evidence is never "
                         f"overwritten: {out}")
    out.mkdir(parents=True, exist_ok=False)
    return out


def run(exe: Path, out: Path, stream: Path, act: bytes | None,
        act_record: bool = True, frames: int | None = None,
        extra_env: dict[str, str] | None = None) -> subprocess.CompletedProcess:
    """Replay `stream` once, headless and fully isolated.

    `act` None means no sidecar at all, which is the compatibility case: the
    game must behave as it did before the format existed.
    """
    out.mkdir(parents=True)
    case_stream = out / "input"
    # The siblings travel with the stream: a replay finds .move / .vis / .ticks
    # beside SL_INPUT by name, which is the same discovery the sidecar uses.
    for suffix in ("", ".move", ".vis", ".ticks", ".pointer", ".spec", ".wfill"):
        src = Path(str(stream) + suffix)
        if src.is_file():
            shutil.copyfile(src, Path(str(case_stream) + suffix))
    if act is not None:
        Path(str(case_stream) + ".act").write_bytes(act)

    env = {k: v for k, v in os.environ.items() if not k.startswith("SL_")}
    env.update(
        SL_ROM=str(ROOT / "baserom.u.z64"),
        SL_INPUT=str(case_stream),
        SL_WINDOW="0",
        SL_AUDIO="0",
        SL_RUN="0",
        SL_TRACE_OUT=str(out / "state.bin"),
        SL_CONFIG=str(out / "config.ini"),
        SL_EEPROM_RW=str(out / "eeprom.bin"),
        SL_ASSET_OVERRIDE_DIR=str(out / "assets"),
        SL_CRASH_DIR=str(out / "crashes"),
        SL_CRASH_LOG=str(out / "crashes" / "crash.txt"),
    )
    if act_record:
        env["SL_ACT_RECORD"] = str(out / "roundtrip.act")
    env["SL_FRAMES"] = str(frames if frames is not None else 240)
    # The stream's .spec records the level and seed it was captured at; replay
    # with the same pair so the run reaches the same place in the game.
    spec = Path(str(stream) + ".spec")
    if spec.is_file():
        text = spec.read_text(encoding="utf-8", errors="replace")
        m = re.search(r"LEVEL=(\d+)", text)
        if m:
            env["SL_BOOT_LEVEL"] = m.group(1)
        m = re.search(r"SEED=([0-9a-fA-F]+)", text)
        if m:
            env["SL_RNG_SEED"] = str(int(m.group(1), 16))
    if extra_env:
        env.update(extra_env)
    proc = subprocess.run([str(exe)], cwd=ROOT, env=env, capture_output=True,
                          timeout=300, creationflags=subprocess.CREATE_NO_WINDOW)
    (out / "stderr.txt").write_bytes(proc.stderr)
    (out / "stdout.txt").write_bytes(proc.stdout)
    return proc


class Checks:
    def __init__(self) -> None:
        self.passed = 0
        self.failed = 0

    def ok(self, what: str, cond: bool, detail: str = "") -> None:
        if cond:
            self.passed += 1
            print(f"  ok   {what}")
        else:
            self.failed += 1
            print(f"  FAIL {what}" + (f"\n         {detail}" if detail else ""))


def preflight(stream: Path) -> None:
    """Refuse a stream this suite's frame-read checks cannot judge.

    MEASURED. Two of the checks here assert on the shim's `ACT FRAME READS
    aligned=<n> no-next-record=<m>` line: in the roundtrip case every frame
    must find a record, and in the header-only case no frame may. Both are
    statements about the FRAME BOUNDARIES, and a replay only reproduces the
    recorded boundaries when the stream carries its VI schedule beside it -
    the `.vis` sidecar. Driven from a stream with no `.vis`, the frames and
    the retraces are related by the runtime's own pacing instead, the frame
    reads legitimately do not line up, and those two checks fail - reporting
    a format fault that is not there. Run on tools/trace/inputs/dam-seam-03
    the same build passes every check.

    So the requirement is stated here, before anything runs, instead of
    surfacing as two misleading failures at the end. It is a restriction on
    the FIXTURE, not on the sidecar: a stream with no .vis replays correctly,
    it just cannot witness frame-read alignment. Of the streams in
    tools/trace/inputs, dam-seam-03.input and dam-pad.input carry one.
    """
    vis = Path(str(stream) + ".vis")
    if not vis.is_file():
        raise SystemExit(
            f"PREFLIGHT: {stream.name} has no .vis sibling, so this suite "
            f"cannot run.\n"
            f"  expected: {vis}\n"
            f"  why: the frame-read checks assert on ACT FRAME READS "
            f"alignment, which only reproduces the recorded frame boundaries "
            f"when the stream's VI schedule replays with it. Without it those "
            f"two checks fail for a reason that is not a sidecar fault.\n"
            f"  fix: pick a stream recorded with its VI schedule, e.g. "
            f"tools/trace/inputs/dam-seam-03.input")
    if vis.stat().st_size == 0:
        raise SystemExit(
            f"PREFLIGHT: {vis.name} is empty, so the frame boundaries it "
            f"should carry are not there; pick a stream whose .vis has "
            f"records, e.g. tools/trace/inputs/dam-seam-03.input")


def check_preflight(ck: Checks, stream: Path, out: Path) -> None:
    """The preflight accepts the selected stream and refuses one with no .vis.

    The negative case is built by copying the stream and its siblings WITHOUT
    the .vis, so it exercises the real condition rather than a flag.
    """
    try:
        preflight(stream)
        ck.ok("the selected stream passes preflight", True)
    except SystemExit as exc:
        ck.ok("the selected stream passes preflight", False, str(exc))
    case = out / "preflight-no-vis"
    case.mkdir()
    copy = case / "input"
    for suffix in ("", ".move", ".spec"):
        src = Path(str(stream) + suffix)
        if src.is_file():
            shutil.copyfile(src, Path(str(copy) + suffix))
    try:
        preflight(copy)
        ck.ok("a stream with no .vis is refused at preflight", False,
              "it was accepted")
    except SystemExit as exc:
        ck.ok("a stream with no .vis is refused at preflight",
              "PREFLIGHT" in str(exc) and ".vis" in str(exc), str(exc))


def check_source_pin(ck: Checks) -> None:
    """The record carries one field per action, so the sidecar's action count
    and the channel store's must agree. Pinned rather than trusted."""
    shim = (ROOT / "src/platform/sl_ultra_shim.c").read_text(encoding="utf-8", errors="replace")
    chan = (ROOT / "src/native/sl_action_channels.c").read_text(encoding="utf-8", errors="replace")
    m_shim = re.search(r"#define SL_ACT_ACTIONS\s+(\d+)", shim)
    m_chan = re.search(r"#define SL_ACTCH_COUNT\s+(\d+)", chan)
    ck.ok("the sidecar's action count matches the channel store's",
          bool(m_shim and m_chan and m_shim.group(1) == m_chan.group(1)),
          f"shim={m_shim and m_shim.group(1)} store={m_chan and m_chan.group(1)}")
    ck.ok("this file's action count matches the source",
          bool(m_shim) and int(m_shim.group(1)) == ACTIONS,
          f"source={m_shim and m_shim.group(1)} here={ACTIONS}")
    m_rec = re.search(r"#define SL_ACT_RECSZ\s+(\d+)", shim)
    ck.ok("this file's record size matches the source",
          bool(m_rec) and int(m_rec.group(1)) == RECSZ,
          f"source={m_rec and m_rec.group(1)} here={RECSZ}")
    # The live publish must stay behind the replay guard, or a replay's record
    # would be cleared between retraces by the live poll.
    inp = (ROOT / "src/platform/sl_input.c").read_text(encoding="utf-8", errors="replace")
    guarded = re.search(
        r"if \(!sl_act_replay_active\(\)\) \{\s*\n\s*sl_action_channels_set\(", inp)
    ck.ok("the live action publish sits behind the replay guard", bool(guarded))


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", default=str(ROOT / "build/win64/sightline.exe"))
    parser.add_argument("--stream", required=True,
                        help="an existing recorded input stream to replay")
    parser.add_argument("--out", default="")
    parser.add_argument("--frames", type=int, default=240,
                        help="pumped frames per replay; the stream's capture used 240")
    args = parser.parse_args()

    exe = Path(args.exe).resolve()
    stream = Path(args.stream).resolve()
    if not exe.is_file():
        parser.error(f"executable missing: {exe}")
    if not stream.is_file():
        parser.error(f"input stream missing: {stream}")
    if not (ROOT / "baserom.u.z64").is_file():
        parser.error("local compatible game file is required")
    # Before any replay: the fixture must be one these checks can judge.
    preflight(stream)
    out = fresh_out(args.out) if args.out else fresh_out(
        str(ROOT / "build/diag" / ("action-sidecar-" + uuid.uuid4().hex[:8])))
    retraces = stream.stat().st_size // 4
    print(f"stream {stream} ({retraces} retraces)\nevidence {out}\n")

    ck = Checks()
    print("== the fixture preflight ==")
    check_preflight(ck, stream, out)
    print("\n== source pins ==")
    check_source_pin(ck)

    # ---- 0. EVIDENCE IS NEVER OVERWRITTEN ---------------------------------
    print("\n== the output guard ==")
    guard = out / "guard"
    guard.mkdir()
    (guard / "kept.txt").write_bytes(b"an earlier run's evidence\n")
    before = (guard / "kept.txt").read_bytes()
    try:
        fresh_out(str(guard))
        ck.ok("a second run into the same folder is refused", False, "it was not")
    except SystemExit as exc:
        ck.ok("a second run into the same folder is refused",
              "already exists" in str(exc), str(exc))
    ck.ok("the earlier run's file is untouched",
          (guard / "kept.txt").read_bytes() == before)
    try:
        fresh_out(str(ROOT / "build" / "not-diag" / "x"))
        ck.ok("an output path outside build/diag is refused", False, "it was not")
    except SystemExit as exc:
        ck.ok("an output path outside build/diag is refused",
              "must be under" in str(exc), str(exc))

    # ---- 1. ROUNDTRIP, with values a byte could not have held ------------
    # Sprint held throughout, a crouch edge, a zoom pulse part way through its
    # ticks, and an edge count of 300 - above 255 on purpose, because the
    # format widened its count fields precisely so nothing is clamped.
    print("\n== roundtrip: what was restored is what is recorded back ==")
    crafted = sidecar([
        record(active=1, held=SPRINT, zoom_in=1, zoom_out=0,
               pending={CROUCH.bit_length() - 1: 1, ZOOM_IN_ACTION: 300})
        for _ in range(retraces)
    ])
    r1 = run(exe, out / "roundtrip", stream, crafted, frames=args.frames)
    back = (out / "roundtrip" / "roundtrip.act").read_bytes()
    ck.ok("the replay loaded the sidecar", r1.returncode == 0
          and b"action sidecar" in r1.stderr, r1.stderr[-300:].decode("utf-8", "replace"))
    ck.ok("the re-recorded sidecar is a prefix of the crafted one, byte for byte",
          len(back) > len(header()) and crafted.startswith(back),
          f"crafted {len(crafted)} bytes, back {len(back)} bytes")
    ck.ok("the re-recording contains real records, not just a header",
          (len(back) - len(header())) // RECSZ >= 1,
          f"{(len(back) - len(header())) // RECSZ} record(s)")
    if len(back) > len(header()):
        first = back[len(header()):len(header()) + RECSZ]
        ck.ok("a count above 255 survived the round trip",
              struct.unpack(">H", first[8 + ZOOM_IN_ACTION * 2:10 + ZOOM_IN_ACTION * 2])[0] == 300,
              first.hex())
        ck.ok("the held mask survived the round trip",
              struct.unpack(">H", first[6:8])[0] == SPRINT, first.hex())
    # The byte equality above is also the dynamic evidence that a live poll
    # cannot overwrite a replay: anything else publishing to the store between
    # the restore and the re-record would write a different record here.
    m1 = re.search(r"ACT FRAME READS aligned=(\d+) no-next-record=(\d+)",
                   r1.stderr.decode("utf-8", "replace"))
    ck.ok("every frame of the run read a record from the sidecar",
          bool(m1) and int(m1.group(1)) > 0 and m1.group(2) == "0",
          m1.group(0) if m1 else "no ACT FRAME READS line")
    ck.ok("the recording was not aborted part way",
          b"recording-aborted" not in r1.stderr)

    # ---- 2. MISSING SIDECAR IS INERT -------------------------------------
    print("\n== a stream with no sidecar behaves as it did before the format ==")
    r2 = run(exe, out / "missing", stream, None, act_record=False, frames=args.frames)
    ck.ok("the replay ran", r2.returncode == 0, r2.stderr[-300:].decode("utf-8", "replace"))
    ck.ok("no action sidecar was loaded", b"action sidecar" not in r2.stderr)
    ck.ok("no action record was published", b"ACT FRAME READS" not in r2.stderr)

    # ---- 3. NEUTRAL AFTER THE END ----------------------------------------
    print("\n== past the end of a short sidecar the actions go neutral ==")
    short_n = 5
    short = sidecar([record(active=1, held=SPRINT) for _ in range(short_n)])
    r3 = run(exe, out / "short", stream, short, frames=args.frames)
    back3 = (out / "short" / "roundtrip.act").read_bytes()
    recs3 = [back3[i:i + RECSZ] for i in range(len(header()), len(back3), RECSZ)]
    tail = recs3[short_n:]
    ck.ok("the replay ran with the short sidecar", r3.returncode == 0)
    ck.ok("the sidecar's own records came back held",
          len(recs3) >= short_n
          and all(struct.unpack(">H", r[6:8])[0] == SPRINT for r in recs3[:short_n]))
    ck.ok("every record past the end is neutral: inactive, nothing held, no counts",
          len(tail) > 0 and all(r == bytes(RECSZ) for r in tail),
          f"{len(tail)} tail record(s); first {tail[0].hex() if tail else '-'}")

    # ---- 4. MALFORMED IS REFUSED -----------------------------------------
    print("\n== a malformed sidecar is refused, by name, before the run ==")
    good = record(active=1, held=SPRINT)
    faults = [
        ("bad magic", sidecar([good], magic=b"SLXX"), b"has magic"),
        ("wrong record size", sidecar([good], recsz=24), b"recsz"),
        ("unknown version", sidecar([good], version=2), b"version"),
        ("a trailing partial record", sidecar([good]) + b"\x00" * 7, b"not a whole multiple"),
        ("an unknown flag bit", sidecar([record(active=1, flags_extra=0x80)]),
         b"an unknown flag bit"),
        ("a nonzero reserved byte", sidecar([record(active=1, reserved1=1)]),
         b"nonzero reserved byte"),
        ("a nonzero reserved word", sidecar([record(active=1, reserved_tail=1)]),
         b"nonzero reserved word"),
        ("a held bit past the action count",
         sidecar([record(active=1, held=1 << ACTIONS)]), b"past the action count"),
    ]
    for i, (name, blob, needle) in enumerate(faults):
        proc = run(exe, out / f"fault-{i}", stream, blob, frames=60)
        ck.ok(f"refused: {name}",
              proc.returncode == 2 and needle in proc.stderr,
              f"exit {proc.returncode}; " + proc.stderr[-220:].decode("utf-8", "replace"))

    # ---- 5. A HEADER-ONLY FILE IS VALID, AND IS NOT THE SAME AS ABSENT ----
    # MEASURED: a well-formed header with no records is accepted, because zero
    # records is a whole multiple of the record size. It is not an error, and
    # it does not mean "no sidecar": the sidecar owns the channels, so every
    # frame is past its end and the actions stay neutral for the whole run.
    # That is the only difference from case 2, where live input keeps them.
    print("\n== a header with no records is valid, and holds the actions neutral ==")
    r5 = run(exe, out / "empty", stream, header(), frames=args.frames)
    err5 = r5.stderr.decode("utf-8", "replace")
    ck.ok("the replay ran", r5.returncode == 0, err5[-300:])
    ck.ok("it loaded as a sidecar with no retraces", "(0 retraces)" in err5)
    m5 = re.search(r"ACT FRAME READS aligned=(\d+) no-next-record=(\d+)", err5)
    ck.ok("no frame ever found a record, and every frame went neutral",
          bool(m5) and m5.group(1) == "0" and int(m5.group(2)) > 0,
          m5.group(0) if m5 else "no ACT FRAME READS line")
    back5 = (out / "empty" / "roundtrip.act").read_bytes()
    recs5 = [back5[i:i + RECSZ] for i in range(len(header()), len(back5), RECSZ)]
    ck.ok("every re-recorded record is neutral",
          len(recs5) > 0 and all(r == bytes(RECSZ) for r in recs5),
          f"{len(recs5)} record(s)")

    print(f"\naction sidecar: {ck.passed + ck.failed} check(s), {ck.failed} failed")
    print("evidence:", out)
    raise SystemExit(1 if ck.failed else 0)


if __name__ == "__main__":
    main()
