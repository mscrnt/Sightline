"""The AIM LEAN and the AIM CROUCH, measured through a RECORDED stream and the
real binary (v0.6.1).

WHY THIS EXISTS, and what it settles. The aim lean is emitted as the N64 D-PAD
left / right bits inside the button word the live poll publishes, and the aim
crouch is a row of the existing CROUCH action. Both of those are RECORDED
already, with no change to any stream format:

  the lean   src/platform/sl_ultra_shim.c sl_input_record_vi takes the live
             button word and writes `btn & 0xff` / `btn >> 8` into bytes 2 and
             3 of every 4-byte .input record (:2766-2769), and
             osContGetReadData rebuilds `(b[3] << 8) | b[2]` from those same
             bytes on replay (:2650-2653). The word it records is
             sl_live_btn, which is filled by sl_input_live_get
             (:4119) - the one function tools/native/inputtest.c reads to
             assert the lean bits. So the recorder stores exactly the value
             the offline case measures.
  the crouch the action sidecar (SLAC) carries the 14-action held mask, and
             CROUCH is action 2 of it. A held crouch replays as a held crouch.

What is NOT claimable from source alone is that the replay actually PRODUCES
the pose: the lean lives in the game's own aim path (src/game/bondview2.c
:5624-5628, consumed at :6339-6350) and the crouch in the native arm at
:5892-5907. That is what this file measures - crafted bytes in, the real
executable, and the EYE the camera probe prints.

WHAT IS MEASURED, and what is derived. Measured, from the camera probe of
src/native/sl_game_query.c: the signed sway target the aim path writes, the
lateral offset it is lerped towards, aim mode, the button word the GAME's own
reader returns on that tick, and the eye position (`sl_eye:`,
viewtoworldmtxf->m[3], the same authority an F8 mark cites). Plus the state
hash the replay writes - reported as a diagnostic, and a pass criterion
nowhere. Derived: nothing. The arms are compared against each other, so no
model of the lean's magnitude is needed and none is used.

The sway line exists because the eye alone is NOT a lean witness: the offset
the target is lerped towards is limited by the collision step, so where the
player stands against geometry it can stay near zero while the lean is
plainly there. The sway target is signed and is written every tick.

TWO WINDOWS per arm, which is the other thing a first run got wrong: HELD,
inside the stream's own input, and AFTER, past its end - where the replay
feeds a neutral pad, so the lean must have re-centred. See `window` below.

The arms:

  aim                 the baseline, and a NEGATIVE CONTROL: aiming with no
                      d-pad bit must leave the sway target at exactly 0
  aim + d-pad LEFT    the sway target must be NEGATIVE, and the eye displaced
                      off the baseline
  aim + d-pad RIGHT   the sway target must be POSITIVE and equal in magnitude,
                      and the eye displaced the OTHER way (the dot product of
                      the two displacements is negative - which needs no
                      knowledge of where the player is facing)
  d-pad LEFT, NO aim  the second NEGATIVE CONTROL: the same bit without aim
                      must give a sway target of exactly 0, because Rare's
                      rows make it a digital STEP instead (:5529-5533, gated
                      on !insightaimmode) - which the eye does witness, as a
                      displacement several times the lean's.
  aim + crouch        a crafted .act with the CROUCH bit held must LOWER the
                      eye; the arm without the sidecar must not.

Each arm's replay is repeated for the two new behaviours, and the repeat must
reproduce the eye series, the sway series and the state hash exactly. In the
AFTER window both lean arms must be back at the baseline with a sway target of
0: no stuck lean.

LIMIT, stated rather than worked around: this measures the REPLAY half. A
recording made from a live keyboard cannot be driven here, because the
platform layer has no synthetic keyboard hook (the only probe is
SL_POINTER_PROBE, and tools/windows/verify-action-sidecar.py records the same
limit). The recorder side is covered instead by the chain cited above, whose
last link - the published word - is asserted in the offline case.

No production player data is touched: every run pins its own config, EEPROM,
asset override, crash and trace paths under its own folder beneath
build/diag.
"""

from __future__ import annotations

import argparse
import hashlib
import os
from pathlib import Path
import re
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
DIAG = ROOT / "build" / "diag"

# N64 button bits (include/PR/os.h CONT_*; mirrored as SL_BTN_* in
# src/platform/sl_input.h).
R_TRIG = 0x0010          # AIM under 1.1 Honey (bondview2.c:5426 aimButtons)
D_LEFT = 0x0200
D_RIGHT = 0x0100

ACT_MAGIC = b"SLAC"
ACT_RECSZ = 40
ACT_VERSION = 1
ACT_ACTIONS = 14
CROUCH_BIT = 1 << 2      # enum sl_action: SL_ACT_CROUCH

EYE = re.compile(r"^sl_eye: f(\d+) (-?[\d.]+) (-?[\d.]+) (-?[\d.]+) room=(-?\d+)",
                 re.M)
# The LEAN's own witness, added to the camera probe for this measurement
# (src/native/sl_game_query.c): the signed sway target, the lateral offset it
# is lerped towards, the facing vector that scales it, aim mode, and the button
# word the game's own reader returns on that tick.
SWAY = re.compile(r"^sl_sway: f(\d+) target=(-?[\d.]+) off0=(-?[\d.]+) "
                  r"off2=(-?[\d.]+) tx=(-?[\d.]+) tz=(-?[\d.]+) aim=(\d+) "
                  r"btn=([0-9a-f]+)", re.M)


class Checks:
    def __init__(self) -> None:
        self.passed = 0
        self.failed = 0

    def ok(self, what: str, cond: bool, detail: str = "") -> None:
        if cond:
            self.passed += 1
            print(f"  ok   {what}" + (f"   {detail}" if detail else ""))
        else:
            self.failed += 1
            print(f"  FAIL {what}" + (f"   {detail}" if detail else ""))


def fresh_out(path: str) -> Path:
    """A NEW directory under build/diag, or an error: evidence is never
    overwritten, so no run can quietly replace another's numbers."""
    out = Path(path).resolve()
    if DIAG.resolve() not in out.parents and out.parent != DIAG.resolve():
        raise SystemExit(f"--out must be under {DIAG}: {out}")
    if out.exists():
        raise SystemExit(f"--out already exists, and evidence is never "
                         f"overwritten: {out}")
    out.mkdir(parents=True, exist_ok=False)
    return out


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def act_record(held: int) -> bytes:
    """One 40-byte SLAC record. Every must-be-zero field is zero; the loader
    validates them, so a mistake here is refused rather than absorbed."""
    return (struct.pack(">BBHHH", 1, 0, 0, 0, held)
            + bytes(2 * ACT_ACTIONS) + struct.pack(">I", 0))


def write_stream(case: Path, lead: int, hold: int, button: int,
                 crouch: bool) -> int:
    """The stream for one arm: `lead` neutral retraces, then `hold` retraces
    with `button` held. Returns the retrace count.

    The .act sidecar is written only for the crouch arm, so every other arm
    replays through exactly the path an ordinary recording takes.
    """
    case.mkdir(parents=True, exist_ok=False)
    rec = bytearray()
    for i in range(lead + hold):
        b = button if i >= lead else 0
        rec += bytes((0, 0, b & 0xFF, (b >> 8) & 0xFF))
    (case / "input").write_bytes(bytes(rec))
    if crouch:
        act = bytearray(ACT_MAGIC + struct.pack(">II", ACT_RECSZ, ACT_VERSION))
        for i in range(lead + hold):
            act += act_record(CROUCH_BIT if i >= lead else 0)
        (case / "input.act").write_bytes(bytes(act))
    # An isolated config, so no persisted setting of the machine's own can
    # change what this measures.
    (case / "config.ini").write_bytes(b"version=1\n")
    return lead + hold


def teleport_arg(text: str):
    """x,y,z,theta,verta,room - the same spelling measure-move-routes.py takes.

    A teleport is what makes a SHORT lead legal: without one the stream has to
    outlast the intro camera before any input means anything.
    """
    parts = [p.strip() for p in text.split(",")]
    if len(parts) != 6:
        raise argparse.ArgumentTypeError(
            "--teleport wants x,y,z,theta,verta,room")
    return tuple(float(p) if i < 5 else int(float(p))
                 for i, p in enumerate(parts))


def replay(exe: Path, case: Path, ticks: int, level: int, seed: int,
           tp=None) -> str:
    env = {k: v for k, v in os.environ.items() if not k.startswith("SL_")}
    env.update(
        SL_ROM=str(ROOT / "baserom.u.z64"),
        SL_INPUT=str(case / "input"),
        SL_CONFIG=str(case / "config.ini"),
        SL_EEPROM_RW=str(case / "eeprom.bin"),
        SL_ASSET_OVERRIDE_DIR=str(case / "assets"),
        SL_CRASH_DIR=str(case / "crashes"),
        SL_CRASH_LOG=str(case / "crashes" / "crash.txt"),
        SL_TRACE_OUT=str(case / "state.bin"),
        SL_BOOT_LEVEL=str(level),
        SL_RNG_SEED=str(seed),
        SL_WINDOW="0",
        SL_AUDIO="0",
        SL_RUN="0",
        # Two retraces per frame plus room for the boot offset, the same budget
        # tools/windows/measure-move-routes.py measured as sufficient.
        SL_FRAMES=str(2 * ticks + 400),
        SL_CAM_DBG="1",
        SL_CAM_NEAR="1",
        SL_CAM_OBJONLY="1",
    )
    if tp is not None:
        x, y, z, theta, verta, room = tp
        env.update(SL_TELEPORT="1", SL_TELEPORT_X=str(x), SL_TELEPORT_Y=str(y),
                   SL_TELEPORT_Z=str(z), SL_TELEPORT_THETA=str(theta),
                   SL_TELEPORT_VERTA=str(verta), SL_TELEPORT_ROOM=str(room))
    (case / "env.txt").write_text(
        "".join(f"{k}={v}\n" for k, v in sorted(env.items()) if k.startswith("SL_")),
        encoding="utf-8", newline="\n")
    proc = subprocess.run([str(exe)], cwd=ROOT, env=env, capture_output=True,
                          timeout=3600, creationflags=subprocess.CREATE_NO_WINDOW)
    text = proc.stderr.decode("utf-8", "replace")
    (case / "stderr.txt").write_text(text, encoding="utf-8", newline="\n")
    if proc.returncode != 0:
        raise SystemExit(f"{case.name}: the replay exited {proc.returncode}; "
                         f"see {case / 'stderr.txt'}")
    return text


def eye_series(text: str) -> list[tuple[int, float, float, float]]:
    return [(int(m.group(1)), float(m.group(2)), float(m.group(3)),
             float(m.group(4))) for m in EYE.finditer(text)]


def sway_series(text: str) -> list[tuple[int, float, float, float, float,
                                         float, int, int]]:
    return [(int(m.group(1)), float(m.group(2)), float(m.group(3)),
             float(m.group(4)), float(m.group(5)), float(m.group(6)),
             int(m.group(7)), int(m.group(8), 16))
            for m in SWAY.finditer(text)]


def sway_tail(series, n: int) -> dict:
    """What the last `n` ticks of an arm say about the lean. The target is a
    per-tick write, so its tail is its value; the offset is cumulative."""
    use = series[-n:]
    if not use:
        raise SystemExit("the camera probe printed no sway lines; the arm "
                         "cannot be measured")
    return dict(
        target=sum(s[1] for s in use) / len(use),
        off0=use[-1][2], off2=use[-1][3],
        tx=use[-1][4], tz=use[-1][5],
        aim=min(s[6] for s in use),
        btn=use[-1][7],
        btn_all=sorted({s[7] for s in use}),
    )


def window(series, lo: float, hi: float):
    """The samples whose FRAME falls in [lo, hi].

    MEASURED, and the reason this function exists: the frame budget runs past
    the end of the stream on purpose (the boot offset has to fit), and past the
    last record the replay feeds a NEUTRAL pad - src/platform/sl_ultra_shim.c
    :2756-2758, "neutral past end of stream". A lean therefore RE-CENTRES
    before the run ends, so a tail taken from the end of the output measures
    the recentring and not the lean. The first run of this file did exactly
    that and reported no lean where the series plainly showed +/-75 units
    inside the held span (build/diag/r029-replay-1, kept as evidence).
    """
    return [s for s in series if lo <= s[0] <= hi]


def mean_xyz(series, n: int) -> tuple[float, float, float]:
    use = series[-n:]
    if not use:
        raise SystemExit("no eye samples in the window; the arm cannot be "
                         "measured")
    return (sum(s[1] for s in use) / len(use),
            sum(s[2] for s in use) / len(use),
            sum(s[3] for s in use) / len(use))


def planar(a, b) -> tuple[float, float]:
    """The XZ displacement of a from b. The lean is lateral, and which axis is
    lateral depends on where the player is facing, so no single axis is named
    anywhere in this file."""
    return (a[0] - b[0], a[2] - b[2])


def mag(v) -> float:
    return (v[0] * v[0] + v[1] * v[1]) ** 0.5


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--exe", default=str(ROOT / "build/win64/sightline.exe"))
    p.add_argument("--out", required=True)
    p.add_argument("--lead", type=int, default=1400,
                   help="neutral retraces before the arm's input; it must "
                        "outlast the intro camera (measured default, same as "
                        "measure-move-routes.py)")
    p.add_argument("--hold", type=int, default=240,
                   help="retraces with the arm's button held")
    p.add_argument("--tail", type=int, default=60,
                   help="eye samples at the end of an arm to average over")
    p.add_argument("--level", type=int, default=33, help="33 is Dam")
    p.add_argument("--seed", type=int, default=1)
    p.add_argument("--eps", type=float, default=1.0,
                   help="units of eye displacement that count as a lean")
    p.add_argument("--teleport", type=teleport_arg, default=None,
                   help="x,y,z,theta,verta,room - start play at this spot "
                        "through the native teleport fixture, which is what "
                        "allows a short --lead")
    args = p.parse_args()

    exe = Path(args.exe).resolve()
    if not exe.is_file():
        p.error(f"executable missing: {exe}")
    if not (ROOT / "baserom.u.z64").is_file():
        p.error("a local compatible game file is required")
    out = fresh_out(args.out)
    (out / "invocation.txt").write_text(
        f"tool      tools/windows/test-aim-replay.py\n"
        f"exe       {exe}\n"
        f"exe_sha   {sha256_file(exe)}\n"
        f"out       {out}\n"
        f"lead      {args.lead}\nhold      {args.hold}\ntail      {args.tail}\n"
        f"level     {args.level}\nseed      {args.seed}\neps       {args.eps}\n"
        f"teleport  {args.teleport}\n",
        encoding="utf-8", newline="\n")

    arms = {
        "aim":            dict(button=R_TRIG, crouch=False),
        "aim-left":       dict(button=R_TRIG | D_LEFT, crouch=False),
        "aim-right":      dict(button=R_TRIG | D_RIGHT, crouch=False),
        "left-no-aim":    dict(button=D_LEFT, crouch=False),
        "aim-crouch":     dict(button=R_TRIG, crouch=True),
        # the repeats: the two behaviours this change introduces
        "aim-left-again": dict(button=R_TRIG | D_LEFT, crouch=False),
        "aim-crouch-again": dict(button=R_TRIG, crouch=True),
    }

    ck = Checks()
    res = {}
    for name, arm in arms.items():
        case = out / name
        ticks = write_stream(case, args.lead, args.hold, arm["button"],
                             arm["crouch"])
        print(f"\n== {name}: button=0x{arm['button']:04x} "
              f"crouch={int(arm['crouch'])} ticks={ticks} ==")
        text = replay(exe, case, ticks, args.level, args.seed, args.teleport)
        series = eye_series(text)
        sway = sway_series(text)
        # THE TWO WINDOWS. `held` sits inside the stream's own input, after the
        # lean has had time to settle and before the records run out; `after`
        # sits past the end of the stream, where the replay feeds a neutral pad
        # and the lean must have re-centred. frame ~= 2 * retrace + a small
        # boot offset, hence the factor of two.
        held = window(series, 2.0 * (args.lead + args.hold // 2), 2.0 * ticks)
        after = window(series, 2.0 * ticks + 100, 1e9)
        held_s = window(sway, 2.0 * (args.lead + args.hold // 2), 2.0 * ticks)
        after_s = window(sway, 2.0 * ticks + 100, 1e9)
        res[name] = dict(
            series=series, sway=sway,
            mean=mean_xyz(held, args.tail), tail=sway_tail(held_s, args.tail),
            mean_after=mean_xyz(after, args.tail),
            tail_after=sway_tail(after_s, args.tail),
            hash=sha256_file(case / "state.bin"))
        m, t = res[name]["mean"], res[name]["tail"]
        ma, ta = res[name]["mean_after"], res[name]["tail_after"]
        print(f"   eye samples {len(series)} (held window {len(held)}, "
              f"after {len(after)})  state {res[name]['hash'][:16]}")
        print(f"   HELD  eye {m[0]:.3f} {m[1]:.3f} {m[2]:.3f}   sway "
              f"target {t['target']:.3f} off ({t['off0']:.3f},{t['off2']:.3f}) "
              f"facing ({t['tx']:.3f},{t['tz']:.3f}) aim {t['aim']} "
              f"btn {[f'{b:04x}' for b in t['btn_all']]}")
        print(f"   AFTER eye {ma[0]:.3f} {ma[1]:.3f} {ma[2]:.3f}   sway "
              f"target {ta['target']:.3f} off ({ta['off0']:.3f},"
              f"{ta['off2']:.3f}) aim {ta['aim']} "
              f"btn {[f'{b:04x}' for b in ta['btn_all']]}")
        ck.ok(f"{name}: the held window has samples to measure",
              len(held) > args.tail and len(after) > args.tail,
              f"held {len(held)} after {len(after)}")

    base = res["aim"]["mean"]
    bt = res["aim"]["tail"]
    lt = res["aim-left"]["tail"]
    rt = res["aim-right"]["tail"]
    nt = res["left-no-aim"]["tail"]

    # ---- THE STIMULUS ARRIVED. Asserted first, because every verdict below
    # is about what the game did with these bytes, and a stream whose buttons
    # never reached the game would otherwise read as "no lean".
    print("\n== the stimulus: the recorded bits reach the game's own reader ==")
    ck.ok("aim+LEFT: the game reads R | d-pad LEFT on every tail tick, in aim "
          "mode", lt["btn_all"] == [R_TRIG | D_LEFT] and lt["aim"] == 1,
          f"btn={[f'{b:04x}' for b in lt['btn_all']]} aim={lt['aim']}")
    ck.ok("aim+RIGHT: the game reads R | d-pad RIGHT on every tail tick, in "
          "aim mode", rt["btn_all"] == [R_TRIG | D_RIGHT] and rt["aim"] == 1,
          f"btn={[f'{b:04x}' for b in rt['btn_all']]} aim={rt['aim']}")
    ck.ok("aim only: R and no d-pad bit, in aim mode",
          bt["btn_all"] == [R_TRIG] and bt["aim"] == 1,
          f"btn={[f'{b:04x}' for b in bt['btn_all']]} aim={bt['aim']}")
    ck.ok("LEFT with no aim: the d-pad bit arrives and aim mode is OFF",
          nt["btn_all"] == [D_LEFT] and nt["aim"] == 0,
          f"btn={[f'{b:04x}' for b in nt['btn_all']]} aim={nt['aim']}")

    # ---- THE LEAN ITSELF, from the signed sway target: this is the state the
    # aim path writes (currentPlayerSetSwayTarget), and it is the witness the
    # eye cannot be, because the lateral OFFSET it is lerped towards is limited
    # by the collision step and can legitimately stay near zero where the
    # player stands against geometry.
    print("\n== the lean: signed, and only while aiming ==")
    ck.ok("aiming, d-pad LEFT -> the sway target is NEGATIVE",
          lt["target"] < -args.eps, f"target={lt['target']:.3f}")
    ck.ok("aiming, d-pad RIGHT -> the sway target is POSITIVE",
          rt["target"] > args.eps, f"target={rt['target']:.3f}")
    ck.ok("the two are OPPOSITE in sign and equal in magnitude",
          lt["target"] < 0 < rt["target"]
          and abs(abs(lt["target"]) - abs(rt["target"])) < 0.001,
          f"{lt['target']:.3f} vs {rt['target']:.3f}")
    ck.ok("NEGATIVE CONTROL: aiming with no d-pad bit -> the sway target is 0",
          abs(bt["target"]) < 1e-6, f"target={bt['target']:.6f}")
    ck.ok("NEGATIVE CONTROL: the same bit with NO aim -> no sway at all "
          "(Rare's aim gate)", abs(nt["target"]) < 1e-6,
          f"target={nt['target']:.6f}")
    print("\n== the lean MOVES the player, opposite ways, and lets go ==")
    dl = planar(res["aim-left"]["mean"], base)
    dr = planar(res["aim-right"]["mean"], base)
    dn = planar(res["left-no-aim"]["mean"], base)
    dot = dl[0] * dr[0] + dl[1] * dr[1]
    ck.ok("inside the held span, LEFT displaces the eye off the aim baseline",
          mag(dl) > 10.0, f"|d|={mag(dl):.3f} ({dl[0]:.3f},{dl[1]:.3f})")
    ck.ok("inside the held span, RIGHT displaces it the OTHER way",
          mag(dr) > 10.0 and dot < 0.0,
          f"|d|={mag(dr):.3f} ({dr[0]:.3f},{dr[1]:.3f}) dot={dot:.1f}")
    ck.ok("each is about the 75 units the sway target sets, not travel",
          30.0 < mag(dl) < 150.0 and 30.0 < mag(dr) < 150.0,
          f"|left|={mag(dl):.3f} |right|={mag(dr):.3f}")
    ck.ok("the same bits with NO aim travel far instead (Rare's digital step)",
          mag(dn) > 4.0 * max(mag(dl), args.eps),
          f"|no-aim|={mag(dn):.3f} vs |aim-lean|={mag(dl):.3f}")
    # NO STUCK LEAN. Past the end of the stream the pad is neutral, which is
    # the same stimulus as letting the key go, and the lean must come back.
    dla = planar(res["aim-left"]["mean_after"], res["aim"]["mean_after"])
    dra = planar(res["aim-right"]["mean_after"], res["aim"]["mean_after"])
    ck.ok("when the input stops the lean RE-CENTRES: no stuck lean either way",
          mag(dla) < 5.0 and mag(dra) < 5.0,
          f"|left|={mag(dla):.3f} |right|={mag(dra):.3f}")
    ck.ok("and the sway target is back to 0 on both arms",
          abs(res["aim-left"]["tail_after"]["target"]) < 1e-6
          and abs(res["aim-right"]["tail_after"]["target"]) < 1e-6,
          f"{res['aim-left']['tail_after']['target']:.6f} / "
          f"{res['aim-right']['tail_after']['target']:.6f}")

    print("\n== the crouch: a recorded action, replayed ==")
    dy = res["aim-crouch"]["mean"][1] - base[1]
    ck.ok("a recorded CROUCH action lowers the eye on replay", dy < -args.eps,
          f"dy={dy:.3f}")
    ck.ok("NEGATIVE CONTROL: the arm with no crouch sidecar does not lower it",
          abs(res["aim"]["mean"][1] - res["aim-left"]["mean"][1]) < 1.0,
          f"aim y={base[1]:.3f} aim-left y={res['aim-left']['mean'][1]:.3f}")

    print("\n== the repeats: a replay is a replay (the SAME witness series) ==")
    for a, b in (("aim-left", "aim-left-again"),
                 ("aim-crouch", "aim-crouch-again")):
        ck.ok(f"{a}: the eye series reproduces exactly",
              res[a]["series"] == res[b]["series"],
              f"{len(res[a]['series'])} vs {len(res[b]['series'])} samples")
        ck.ok(f"{a}: the sway series reproduces exactly",
              res[a]["sway"] == res[b]["sway"],
              f"{len(res[a]['sway'])} vs {len(res[b]['sway'])} samples")
        ck.ok(f"{a}: the state hash reproduces exactly",
              res[a]["hash"] == res[b]["hash"],
              f"{res[a]['hash'][:16]} vs {res[b]['hash'][:16]}")

    report = [f"AIM REPLAY ({exe.name})",
              f"  checks  : {ck.passed + ck.failed}",
              f"  failed  : {ck.failed}"]
    for name in arms:
        m = res[name]["mean"]
        report.append(f"  {name:<18} eye {m[0]:.3f} {m[1]:.3f} {m[2]:.3f} "
                      f"state {res[name]['hash']}")
    (out / "report.txt").write_text("\n".join(report) + "\n",
                                    encoding="utf-8", newline="\n")
    print("\n" + "\n".join(report))
    print(f"\nevidence: {out}")
    return 1 if ck.failed else 0


if __name__ == "__main__":
    sys.exit(main())
