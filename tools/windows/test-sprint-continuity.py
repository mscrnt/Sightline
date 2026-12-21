"""SPRINT SPEED CONTINUITY AND RELEASE - the verdict test.

WHAT IT DECIDES. Two things, each with its own positive control.

(1) Holding Shift and turning while sprinting must not cost speed. This test
replays Dam's start corridor through the real binary, reads the player's own
horizontal ground displacement per tick, and FAILS if a commanded turn costs
more speed than the measured tolerance allows, if a turn's speed goes above the
natural envelope, or if anything that is not a sprinting turn moves at all.

(2) LETTING GO OF SHIFT MUST STOP SPRINTING. The head-velocity filter the
engine runs has a pole of 0.93, so a released sprint used to leak its speed
away over tens of ticks: measured on this corridor, the step was still 34 per
cent above the walking control's on the tick after the release, 24.6 per cent
above it four ticks later, and took 29 ticks - about half a second - to come
within 5 per cent. The release side of this test fails unless that excess is
gone promptly, unless it is gone WITHOUT dipping below walking speed (the
failure mode of dividing the whole filter state by the factor, which this test
catches on the one, three and five tick engagements), and unless the resulting
per-tick change stays inside the largest the game's own code makes on the same
ground. The positive control is a second replay of the same routes through the
same binary with the rule disabled, so "it fails on the old behaviour" is
measured in the same invocation rather than asserted.

WHAT IT ASSERTS ON. Measured body displacement, never the implementation. The
test knows nothing about how the correction works: every threshold below is
either a figure recorded from the old binary or a figure derived from this same
run's own controls. A rewrite of the mechanism that still holds the speed
passes it unchanged; one that stops holding it fails.

TWO-SIDED ON PURPOSE. Both turn directions, and both reverse turns, are
separate assertions. A fix that helps one direction and not the other is a
one-sided pass, which is exactly the failure this layout refuses: the earlier
rounds of this work produced two such candidates.

THE WINDOW, AND WHY IT ENDS WHERE IT DOES. Only the ticks from the switch to
the switch+29 are compared. Dam's start corridor does not run clear for longer
than that once the arms separate: measured, by retrace 680 an arm that holds
its speed is about twenty units further along than one that does not, and a
one-tick wall contact appears there in the faster arm at a retrace a few units
either side of where the slower one meets it. The test does not take that on
trust - it checks the room and the vertical step of every arm inside its window
and fails if they are not the same ground the controls crossed.

TOLERANCE. The replay is deterministic, so run-to-run noise is zero rather
than small, and `--repeat` proves that on the day instead of assuming it. The
tolerance therefore comes from the step cycle: steady sprint's own speed swings
by about four per cent over a stride, so a threshold tighter than that would
fail on the stride phase the switch happens to land on. Each threshold below
names which control it came from.

USAGE
    python -I -B tools/windows/test-sprint-continuity.py --out <dir>
    python -I -B tools/windows/test-sprint-continuity.py --out <dir> \
        --exe <other build>        # for the fail-on-old proof
    python -I -B tools/windows/test-sprint-continuity.py --out <dir> --repeat

Exit 0 if every check passes, 1 otherwise. Needs a local compatible game file,
like every tool here that replays.
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
MEASURE = ROOT / "tools" / "windows" / "measure-move-routes.py"

# The replay parameters. Fixed here rather than exposed, because every figure
# in OLD_TROUGH below was recorded at exactly these values and means nothing at
# others.
TELEPORT = "20167.4,60.3,16892.6,90,0,135"
LEAD, HOLD, RUN_UP, TAIL = 250, 260, 80, 20
WINDOW = 30                     # ticks from the switch that are compared

ROUTES = ("pair-straight", "pair-right", "pair-left", "pair-noshift",
          "pair-diag-run", "pair-diag-to-straight", "pair-diag-to-left",
          "pair-walk-straight", "pair-walk-right",
          # The release side. pair-shift-on is the onset, the mirror of
          # pair-noshift; the two stop arms are the game's OWN largest per-tick
          # changes on this ground, which is what the snap is judged against;
          # the three bursts are the short engagements a divide of the whole
          # filter state undershoots on; pair-restart asks whether anything
          # crosses a full stop.
          "pair-shift-on", "pair-walk-stop", "pair-sprint-stop",
          "pair-sprint-1", "pair-sprint-3", "pair-sprint-5", "pair-restart",
          # The two gates the speed block carries besides the level, with Shift
          # still down: the rule must contribute nothing on either.
          "pair-sprint-aim", "pair-sprint-crouch")

# The arms on which the release rule must do NOTHING, because the sprint level
# is still held throughout: a sprinting turn, a held diagonal, a held sprint,
# aiming and crouching with Shift down. Asserted by comparing the default run
# with a run of the same binary with the rule disabled - identity on these arms
# is the strongest available statement that the rule did not reach them.
# The arms whose SPEED is compared with the controls', and which therefore have
# to be shown to have crossed the same ground - the same room and a vertical
# step within the controls' own. Every other arm commands a halt or a vertical
# of its own, so that cap does not describe it; the room is still checked.
GROUND_CHECKED = ("pair-straight", "pair-right", "pair-left", "pair-noshift",
                  "pair-diag-run", "pair-diag-to-straight",
                  "pair-diag-to-left", "pair-walk-straight",
                  "pair-walk-right", "pair-shift-on", "pair-sprint-1",
                  "pair-sprint-3", "pair-sprint-5")

RELEASE_UNTOUCHED = ("pair-straight", "pair-right", "pair-left",
                     "pair-diag-run", "pair-diag-to-straight",
                     "pair-diag-to-left", "pair-walk-straight",
                     "pair-walk-right", "pair-walk-stop", "pair-shift-on",
                     "pair-sprint-aim", "pair-sprint-crouch")

# THE FOUR COMMANDED TURNS, and what the OLD binary did at each: the minimum
# body displacement inside the window, measured on the base-source build at
# the parameters above (build/diag/r026-oldfull, recorded 2026-12-11). These
# are the numbers a fix has to beat, and they are quoted from a run that is
# archived beside this file's evidence rather than remembered.
#
# `ref` names the arm each turn is paired against - the arm that is
# byte-identical to it until the switch and then holds its keys.
TURNS = {
    "pair-right":            {"ref": "pair-straight", "old": 10.664,
                              "what": "W+Shift to W+D+Shift"},
    "pair-left":             {"ref": "pair-straight", "old": 11.031,
                              "what": "W+Shift to W+A+Shift"},
    "pair-diag-to-straight": {"ref": "pair-diag-run", "old": 10.477,
                              "what": "W+D+Shift to W+Shift"},
    "pair-diag-to-left":     {"ref": "pair-diag-run", "old": 8.437,
                              "what": "W+D+Shift to W+A+Shift"},
}

# The arms that are NOT a sprinting turn. The TURN correction may not touch any
# of these: a correction factor above 1 here has changed ordinary movement.
#   pair-straight        sprinting, never turning
#   pair-diag-run        sprinting on a held diagonal, never turning
#   pair-noshift         Shift released at the switch
#   pair-walk-straight   Shift never pressed
#   pair-walk-right      Shift never pressed, turning
UNTOUCHED = ("pair-straight", "pair-diag-run", "pair-noshift",
             "pair-walk-straight", "pair-walk-right")

# The arms whose SERIES must still be identical to another build's, tick for
# tick. pair-noshift is deliberately absent: the release rule changes it on
# purpose, and the release section below is where that change is judged. The
# turn correction is still required to stay off it, which is the UNTOUCHED
# check above.
BASELINE_SAME = ("pair-straight", "pair-diag-run", "pair-walk-straight",
                 "pair-walk-right")

# THE RELEASE THRESHOLDS, and where each number comes from. All of them are
# measured on this corridor at the parameters above; the figures for the old
# behaviour are what the positive control reproduces in the same invocation.
#
# The walking control's own step swings about 2 per cent over a stride, so the
# band a release is judged to have reached is 5 per cent - above the stride
# cycle, far below the 34 per cent the release used to start from.
REL_BAND = 0.05
# How soon the step must be inside that band and stay there. Measured: the
# default share reaches it 5 ticks after the release and the whole-excess
# variant on the release tick itself, against 29 ticks with the rule off.
REL_BAND_BY = 10
# And how close it must be eight ticks after the release, which is past any
# share's hand-back and inside the clear ground. Measured 0.8 per cent at the
# default share and 1.2 per cent with the whole excess at once, against 18.2
# per cent with the rule off.
REL_DEV_AT = 8
REL_DEV_MAX = 0.05
# THE UNDERSHOOT FLOOR, which is what catches a rule that divides the whole
# filter state instead of subtracting the tracked excess: after a short
# engagement the state is still mostly walk-speed history, so the divide drops
# the player below walking speed. Measured lowest step against the walking
# control over the post-release window: 0.960 at every share this was measured
# at, including the whole excess at once, and 0.980 with the rule off - the
# spread is the stride phase, since the arms covered different ground during
# the run-up. A rule that undershoots lands far below this.
REL_FLOOR = 0.95
# THE PER-TICK STEP the release is allowed to make, as a multiple of the
# largest the game's own code makes on the same ground - measured in the same
# run, from the commanded stop out of a sprint, so the comparison is never
# against a remembered figure. The default share was chosen by this rule and
# measures 1.00; handing the whole excess back at once measures 4.11 and would
# fail here, which is the point of having the check rather than a comment.
REL_SNAP_MULT = 1.25

# How far above the controls' own envelope a turn's peak may sit, as a share of
# the band those controls span. The band is taken from each run rather than
# written down here, because it is the step cycle's swing at whatever stride
# phase the switch landed on: measured 0.974 units/tick across the window, so a
# quarter of it is about two per cent of the speed.
BAND_SHARE = 0.25

# How much better than the old trough is "better". Taken from the smallest
# improvement the four turns showed when this was written - +4.1%, W to W+A -
# with about half of it left as margin, so a different stride phase cannot fail
# the test while a candidate that barely moves the trough cannot pass it.
MIN_GAIN = 0.022


class Checks:
    def __init__(self) -> None:
        self.n = 0
        self.bad = 0

    def ok(self, cond: bool, what: str, detail: str = "") -> bool:
        self.n += 1
        if not cond:
            self.bad += 1
        print(f"  [{'PASS' if cond else 'FAIL'}] {what}"
              + (f"  {detail}" if detail else ""))
        return cond


def measure(exe: Path, out: Path, tag: str, share: str | None = None) -> dict:
    """One replay of every route, through the measurement tool itself.

    `share` passes SL_SPRINT_RELEASE through to the replay. The measurement
    tool strips SL_* from the environment it hands the game, so this is the
    only way to reach it and a stray variable in the caller's shell cannot
    change what any arm here measures.
    """
    case = out / tag
    case.mkdir(parents=True, exist_ok=True)
    jsonp = case / "series.json"
    cmd = [sys.executable, "-I", "-B", str(MEASURE),
           "--exe", str(exe), "--out", str(case / "evidence"),
           "--teleport", TELEPORT, "--lead", str(LEAD), "--hold", str(HOLD),
           "--run-up", str(RUN_UP), "--tail", str(TAIL), "--settle", "0",
           "--window", str(WINDOW), "--sprint-probe", "--json", str(jsonp)]
    if share is not None:
        cmd += ["--release-share", share]
    for r in ROUTES:
        cmd += ["--route", r]
    log = case / "measure.log"
    with log.open("w", encoding="utf-8", newline="\n") as fh:
        proc = subprocess.run(cmd, cwd=ROOT, stdout=fh, stderr=subprocess.STDOUT)
    print(f"  replay {tag}: exit {proc.returncode}, log {log}")
    if not jsonp.is_file():
        raise SystemExit(f"{tag}: the measurement wrote no series; see {log}")
    return json.loads(jsonp.read_text(encoding="utf-8"))


def window_of(route: dict, lo: int, hi: int):
    h = route["h"]
    missing = [r for r in range(lo, hi) if str(r) not in h]
    if missing:
        return None, f"{len(missing)} tick(s) missing from {lo}..{hi - 1}"
    return [h[str(r)] for r in range(lo, hi)], ""


def ratio_at(routes: dict, name: str, tick: int):
    """The arm's step at `tick` as a share of the walking control's.

    The walking control is the arm that never pressed Shift and is otherwise
    the same route, so this is the one comparison that says "is the player
    walking now" without a figure written down anywhere.
    """
    a = routes.get(name, {}).get("h", {}).get(str(tick))
    b = routes.get("pair-walk-straight", {}).get("h", {}).get(str(tick))
    if a is None or b in (None, 0):
        return None
    return a / b


def band_reached(routes: dict, name: str, switch: int, band: float,
                 hold: int = 10, span: int = 120):
    """The first tick from which the arm stays inside `band` of walking."""
    for r in range(switch - 1, switch + span):
        q = ratio_at(routes, name, r)
        if q is None:
            continue
        ok = True
        for t in range(r, min(r + hold, switch + span)):
            qq = ratio_at(routes, name, t)
            if qq is None:
                continue
            if abs(qq - 1.0) > band:
                ok = False
                break
        if ok:
            return r
    return None


def biggest_drop(routes: dict, name: str, lo: int, hi: int):
    """The largest one-tick FALL in the arm's own step over [lo, hi]."""
    h = routes.get(name, {}).get("h", {})
    worst, at = 0.0, None
    for r in range(lo, hi):
        a, b = h.get(str(r)), h.get(str(r + 1))
        if a is None or b is None:
            continue
        if b - a < worst:
            worst, at = b - a, r + 1
    return worst, at


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--exe", default=str(ROOT / "build/win64/sightline.exe"))
    p.add_argument("--out", required=True)
    p.add_argument("--baseline-json", default=None, dest="baseline",
                   help="a series.json this tool wrote for ANOTHER build, "
                        "usually the base-source one. Given it, the controls "
                        "are compared against it tick by tick, which is a "
                        "stronger claim than the correction factor being 1: "
                        "it says the body went to the same places. Omitted, "
                        "that comparison is reported as unavailable rather "
                        "than quietly skipped.")
    p.add_argument("--repeat", action="store_true",
                   help="replay one route twice and require the two series to "
                        "be identical, which is what makes a zero tolerance "
                        "for run-to-run noise a measurement rather than an "
                        "assumption")
    args = p.parse_args()

    exe = Path(args.exe).resolve()
    if not exe.is_file():
        p.error(f"executable missing: {exe}")
    out = Path(args.out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    c = Checks()

    print(f"exe      {exe}")
    print(f"evidence {out}")
    print("replaying; every figure below is body XZ displacement per tick")
    data = measure(exe, out, "run-a")
    switch = data["switch"]
    lo, hi = switch, switch + WINDOW
    print(f"switch at retrace {switch}; comparison window {lo}..{hi - 1}")

    routes = data["routes"]
    for name in ROUTES:
        c.ok(routes.get(name, {}).get("ok") is True,
             f"route {name} produced a measurement",
             routes.get(name, {}).get("why", ""))
    if c.bad:
        print("\na route failed to measure, so no verdict is claimed")
        print(f"{c.n - c.bad}/{c.n} checks passed")
        return 1

    # THE GROUND, before any speed is compared. Two arms are comparable only if
    # they crossed the same kind of floor; the controls define what that is.
    ref_rooms, ref_dy = set(), []
    for name in ("pair-straight", "pair-diag-run"):
        r = routes[name]
        ref_rooms |= {r["room"][str(t)] for t in range(lo, hi)}
        ref_dy += [abs(r["dy"][str(t)]) for t in range(lo, hi)]
    dy_cap = max(ref_dy) * 1.25
    print(f"\nground from the controls: room(s) {sorted(ref_rooms)}, "
          f"largest vertical step {max(ref_dy):.3f} (cap {dy_cap:.3f})")
    for name in ROUTES:
        r = routes[name]
        rooms = sorted({r["room"][str(t)] for t in range(lo, hi)})
        worst = max(abs(r["dy"][str(t)]) for t in range(lo, hi))
        if name in GROUND_CHECKED:
            c.ok(set(rooms) <= ref_rooms and worst <= dy_cap,
                 f"{name} crossed the controls' ground",
                 f"room(s) {rooms} largest vertical step {worst:.3f}")
        else:
            # THE VERTICAL CAP DOES NOT APPLY TO THESE ARMS, and saying so is
            # not a waiver: each of them COMMANDS a vertical or a halt - a
            # commanded stop settles the body, crouching lowers it by several
            # units - so a cap derived from arms that are still running would
            # reject the stimulus rather than the ground. Their room is still
            # required to be the controls', and none of them is compared with
            # the controls on speed: the stop arms supply their own largest
            # one-tick fall, and the aim and crouch arms are judged by identity
            # against the rule-off run of the same binary.
            c.ok(set(rooms) <= ref_rooms,
                 f"{name} stayed in the controls' room",
                 f"room(s) {rooms}; its own largest vertical step "
                 f"{worst:.3f}, not capped (commanded)")

    # THE NATURAL ENVELOPE, from this run's own controls: sprinting straight
    # and sprinting on a held diagonal, over the same ticks. The diagonal is
    # part of it because the same capped request is measurably a little faster
    # on a diagonal than straight ahead - that is the old binary's behaviour
    # and not something introduced here, so a turn that ends inside the
    # diagonal's band has not gained speed.
    bands = {}
    for name in ("pair-straight", "pair-diag-run"):
        w, why = window_of(routes[name], lo, hi)
        if w is None:
            c.ok(False, f"control {name} covers the window", why)
            print(f"\n{c.n - c.bad}/{c.n} checks passed")
            return 1
        bands[name] = (min(w), max(w))
        print(f"control {name:22} {min(w):7.3f} .. {max(w):7.3f}")
    env_hi = max(hi_ for _, hi_ in bands.values())
    env_lo = min(lo_ for lo_, _ in bands.values())
    band = env_hi - env_lo
    ceiling = env_hi + BAND_SHARE * band
    print(f"natural envelope {env_lo:.3f} .. {env_hi:.3f} "
          f"(band {band:.3f}); ceiling {ceiling:.3f}")

    print("\nthe four commanded turns - each one its own check, so a fix that "
          "helps one side and not the other fails")
    for name, spec in TURNS.items():
        w, why = window_of(routes[name], lo, hi)
        if w is None:
            c.ok(False, f"{name} covers the window", why)
            continue
        trough, peak = min(w), max(w)
        need = spec["old"] * (1.0 + MIN_GAIN)
        c.ok(trough >= need,
             f"{spec['what']} holds its speed through the turn",
             f"trough {trough:.3f}, old {spec['old']:.3f}, "
             f"needs {need:.3f} (+{MIN_GAIN:.1%})")
        c.ok(peak <= ceiling,
             f"{spec['what']} never goes above the natural envelope",
             f"peak {peak:.3f}, ceiling {ceiling:.3f}")

    print("\nwhat must not move at all: no sprinting turn, no correction")
    for name in UNTOUCHED:
        cf = routes[name]["cfactor"]
        vals = [v for v in cf.values() if v is not None]
        acted = [k for k, v in cf.items() if v is not None and v > 1.0]
        if not vals:
            c.ok(False, f"{name} reported the correction factor",
                 "no factor was printed; the build carries no probe, so this "
                 "control cannot be checked")
            continue
        c.ok(not acted, f"{name} is left alone on every tick",
             f"{len(vals)} tick(s) reported, {len(acted)} with a factor above 1"
             + (f", peak {max(cf[k] for k in acted):.5f}" if acted else ""))

    # THE REVERSE SIDE of the same gate list: Shift released must behave like
    # Shift released. Measured, not asserted from the flag: the no-Shift arms
    # are the slow ones, and a correction leaking into them would show up as
    # the arm running faster than its own control.
    print("\nreleasing Shift, and never pressing it, still cost what they cost")
    for name in ("pair-noshift", "pair-walk-right"):
        w, _ = window_of(routes[name], lo, hi)
        c.ok(min(w) < env_lo, f"{name} is slower than any sprint arm",
             f"trough {min(w):.3f} against the sprint envelope floor "
             f"{env_lo:.3f}")

    # ===================== THE RELEASE SIDE ==============================
    #
    # The positive control is a second replay of the SAME binary with the rule
    # disabled, so every figure below has its "before" measured in this
    # invocation. The pad limit matters: a replay past the end of its crafted
    # stream is fed a neutral controller, which releases Shift, so the rule
    # legitimately acts there - every identity comparison stops before it.
    pad = switch + (HOLD - RUN_UP) - 2
    print(f"\nletting go of Shift stops sprinting "
          f"(identity comparisons stop at retrace {pad}, where the crafted "
          f"stream ends and a neutral pad begins)")
    off = measure(exe, out, "run-c-release-off", share="0")
    off_routes = off["routes"]
    for name in ROUTES:
        if off_routes.get(name, {}).get("ok") is not True:
            c.ok(False, f"control route {name} produced a measurement",
                 off_routes.get(name, {}).get("why", ""))
    # The drop windows end where the comparison window does: past it this
    # corridor stops running clear for every arm, and a wall contact is a
    # one-tick fall that has nothing to do with a release.
    drop_lo, drop_hi = switch - 3, switch + WINDOW - 1
    # THE REFERENCE COMES FROM THE RULE-OFF RUN, which matters: a commanded
    # stop also releases the sprint level, so in the default run the rule's own
    # hand-back is part of that arm's fall and comparing against it would
    # measure the rule against itself. Measured, the difference is not small:
    # the same arm falls -1.4430 with the rule on and -0.8120 with it off.
    stop_drop, stop_at = biggest_drop(off_routes, "pair-sprint-stop",
                                      drop_lo, drop_hi)
    walk_drop, _ = biggest_drop(off_routes, "pair-walk-stop",
                                drop_lo, drop_hi)
    rel_drop, rel_at = biggest_drop(routes, "pair-noshift", drop_lo, drop_hi)
    print(f"  the game's own largest one-tick fall on this ground, with the "
          f"rule off: {stop_drop:+.4f} units at retrace {stop_at} "
          f"(commanded stop out of a sprint), {walk_drop:+.4f} out of a walk")

    for tag, src in (("the rule", routes), ("CONTROL, rule off", off_routes)):
        q = ratio_at(src, "pair-noshift", switch + REL_DEV_AT)
        band = band_reached(src, "pair-noshift", switch, REL_BAND)
        drop, at = biggest_drop(src, "pair-noshift", drop_lo, drop_hi)
        print(f"  {tag:18} {REL_DEV_AT} ticks after the release: "
              f"{(q - 1.0):+.2%} of walking; inside {REL_BAND:.0%} from "
              f"{('switch' + f'{band - switch:+d}') if band else 'never'}; "
              f"largest fall {drop:+.4f}")

    q8 = ratio_at(routes, "pair-noshift", switch + REL_DEV_AT)
    c.ok(q8 is not None and abs(q8 - 1.0) <= REL_DEV_MAX,
         f"the released sprint is walking {REL_DEV_AT} ticks later",
         f"{(q8 - 1.0):+.2%} against the walking control, limit "
         f"{REL_DEV_MAX:.0%}" if q8 is not None else "no measurement")
    band = band_reached(routes, "pair-noshift", switch, REL_BAND)
    c.ok(band is not None and band - switch <= REL_BAND_BY,
         f"and it got inside {REL_BAND:.0%} of walking within "
         f"{REL_BAND_BY} ticks",
         f"from switch{band - switch:+d}" if band else "never got there")
    # THE CONTROL MUST FAIL BOTH, or the two checks above measure nothing.
    q8o = ratio_at(off_routes, "pair-noshift", switch + REL_DEV_AT)
    bando = band_reached(off_routes, "pair-noshift", switch, REL_BAND)
    c.ok(q8o is not None and abs(q8o - 1.0) > REL_DEV_MAX,
         "CONTROL with the rule off: still not walking there",
         f"{(q8o - 1.0):+.2%}" if q8o is not None else "no measurement")
    c.ok(bando is None or bando - switch > REL_BAND_BY,
         f"CONTROL with the rule off: takes longer than {REL_BAND_BY} ticks",
         f"from switch{bando - switch:+d}" if bando else "never got there")

    # THE UNDERSHOOT FLOOR. A rule that divides the whole filter state instead
    # of subtracting the tracked excess lands below walking here, worst on the
    # shortest engagements, which is why all four arms are checked.
    print("\nand it never dips below walking speed - the short engagements "
          "are where a divide of the whole filter state would")
    for name, start in (("pair-noshift", 0), ("pair-sprint-1", 1),
                        ("pair-sprint-3", 3), ("pair-sprint-5", 5)):
        qs = [(r, ratio_at(routes, name, r))
              for r in range(switch + start, switch + WINDOW)]
        qs = [(r, q) for r, q in qs if q is not None]
        if not qs:
            c.ok(False, f"{name} covers its post-release window", "")
            continue
        low = min(qs, key=lambda t: t[1])
        high = max(qs, key=lambda t: t[1])
        c.ok(low[1] >= REL_FLOOR, f"{name} stays at or above walking speed",
             f"lowest {low[1]:.4f} at retrace {low[0]} (floor "
             f"{REL_FLOOR:.2f}), highest {high[1]:.4f}")

    # THE STEP THE RELEASE MAKES, against the game's own largest on the same
    # ground, measured in this run rather than quoted.
    c.ok(stop_drop < 0.0 and abs(rel_drop) <= REL_SNAP_MULT * abs(stop_drop),
         "the release's own step stays inside the game's largest",
         f"{rel_drop:+.4f} at retrace {rel_at} against {stop_drop:+.4f} "
         f"= {abs(rel_drop) / abs(stop_drop):.2f}x, limit "
         f"{REL_SNAP_MULT:.2f}x")

    # NOTHING CROSSES A FULL STOP. The gap is 60 ticks with no keys held, so
    # the player is at rest before the second engagement; the restart is then
    # compared with the FIRST run-up of the sprinting control, which started
    # from rest in the same way.
    print("\nstopping and sprinting again starts from rest, not from what was "
          "left over")
    rest = [routes["pair-restart"]["h"].get(str(switch + k))
            for k in range(55, 59)]
    rest = [v for v in rest if v is not None]
    c.ok(bool(rest) and max(rest) <= 0.5,
         "the gap brings the player to rest",
         f"largest step in the last four ticks of the gap {max(rest):.3f}"
         if rest else "no measurement")
    worst = 0.0
    for k in range(0, 10):
        a = routes["pair-restart"]["h"].get(str(switch + 60 + k))
        b = routes["pair-straight"]["h"].get(str(switch - RUN_UP + k))
        if a is None or b is None:
            continue
        worst = max(worst, abs(a - b))
    c.ok(worst <= 1.2,
         "the second engagement follows the first run-up's own profile",
         f"largest difference over the first ten ticks {worst:.3f} units/tick")

    # WHAT THE RULE MUST NOT REACH. Identity against the rule-off run, on
    # every arm whose sprint level never drops - including aiming and crouching
    # with Shift still down, which are the speed block's own other gates.
    print("\nwhat the release rule must not reach, against the same binary "
          "with it disabled")
    for name in RELEASE_UNTOUCHED:
        a = routes.get(name, {}).get("h", {})
        b = off_routes.get(name, {}).get("h", {})
        shared = sorted((k for k in set(a) & set(b) if int(k) <= pad), key=int)
        diffs = [k for k in shared if a[k] != b[k]]
        c.ok(bool(shared) and not diffs,
             f"{name} is identical with the rule on and off",
             f"{len(shared)} tick(s) compared, {len(diffs)} differ"
             + (f", largest {max(abs(a[k] - b[k]) for k in diffs):.6f}"
                if diffs else ""))
    # AND THE RULE'S OWN PROBE AGREES: no rail ever fired, on any arm.
    #
    # GUARDED AGAINST A VACUOUS PASS, because a rail count of zero has two
    # meanings: no rail fired, or nothing was ever measured. Measured, not
    # supposed: replayed against a build with no release rule in it at all
    # (build/diag/r031-head), every arm's hand-back column is empty on all 949
    # ticks while the rail count still reads 0, so this check used to pass on a
    # build it says nothing about. It now requires the probe to have reported
    # first, and names the absence instead of passing on it.
    rails = {n: routes[n].get("rails", 0) for n in ROUTES if n in routes}
    seen = {n: sum(1 for v in routes[n].get("handed", {}).values()
                   if v is not None) for n in rails}
    silent = sorted(n for n, v in seen.items() if v == 0)
    if silent:
        c.ok(False, "the rule's own probe reported, so the rails can be read",
             f"{len(silent)} of {len(seen)} arm(s) printed no hand-back record "
             f"at all ({silent[0]} first); this build carries no probe, so the "
             f"rail control cannot be checked and is not counted as passing")
    else:
        c.ok(all(v == 0 for v in rails.values()),
             "neither rail in the rule ever fired",
             "rails " + ", ".join(f"{n}={v}" for n, v in rails.items() if v)
             if any(rails.values()) else
             f"0 on every one of {len(rails)} arm(s), each with its probe "
             f"records present")

    # THE STRONGER CONTROL CLAIM, when another build's series is to hand: not
    # just that the correction factor was 1, but that the body visited the same
    # places tick for tick. Compared up to the pad limit rather than over the
    # whole series, for the reason given above.
    print("\nthe controls against another build, tick by tick")
    if not args.baseline:
        print("  [n/a ] no baseline series was supplied, so this comparison "
              "is not available in this invocation; the factor-is-1 checks "
              "above are the weaker claim that stands without one")
    else:
        base = json.loads(Path(args.baseline).read_text(encoding="utf-8"))
        print(f"  baseline {args.baseline}")
        print(f"  baseline exe {base.get('exe')}")
        print(f"  baseline exe sha256 {base.get('exe_sha256')}")
        for name in BASELINE_SAME:
            a = routes[name]["h"]
            b = base.get("routes", {}).get(name, {}).get("h")
            if not b:
                c.ok(False, f"{name} is present in the baseline",
                     "the baseline has no series for this route")
                continue
            shared = sorted((k for k in set(a) & set(b) if int(k) <= pad),
                            key=int)
            diffs = [k for k in shared if a[k] != b[k]]
            worst = max((abs(a[k] - b[k]) for k in diffs), default=0.0)
            c.ok(bool(shared) and not diffs,
                 f"{name} is identical to the baseline up to the pad",
                 f"{len(shared)} shared tick(s), {len(diffs)} differ"
                 + (f", largest {worst:.6f} units/tick" if diffs else ""))

    if args.repeat:
        print("\nrun-to-run noise, measured rather than assumed")
        again = measure(exe, out, "run-b")
        same = True
        detail = ""
        for name in ROUTES:
            a = data["routes"][name]["h"]
            b = again["routes"].get(name, {}).get("h", {})
            if a != b:
                same = False
                diffs = [k for k in a if a[k] != b.get(k)]
                detail = f"{name}: {len(diffs)} tick(s) differ"
                break
        c.ok(same, "two replays of every route produce identical series",
             detail or "every tick of every route matched to the last bit")

    print(f"\nexe sha256 {data['exe_sha256']}")
    print(f"{c.n - c.bad}/{c.n} checks passed")
    return 1 if c.bad else 0


if __name__ == "__main__":
    raise SystemExit(main())
