"""Measure the PLAYER'S OWN DISPLACEMENT along a scripted movement route.

WHAT THIS IS FOR. Claims about how fast the player moves - "sprinting into a
diagonal loses speed" - are claims about world units per tick, and nothing that
reads the input channels can settle one. This drives the real executable
through the real replay path with crafted sidecars (held actions in input.act,
the four movement channels in input.move) and reads the POSITION the game
prints each frame.

WHICH POSITION, AND WHY. The primary series is the BODY: horizontal (XZ)
displacement of field_488.collision_position, the position the collision step
maintains and the one the player prop is copied from, printed each frame as
`sl_body:`. The eye - viewtoworldmtxf->m[3], printed as `sl_eye:` - is kept as
a SECONDARY, DIAGNOSTIC series only: the camera adds the head animation into
its translation (src/game/bondview2.c adds headpos into move_offset), so
differencing the eye measures the walk cycle as well as the travel. Both are
printed side by side so the difference is visible rather than assumed; the
vertical component is always reported separately from the horizontal one.
Measured on Dam, seed 1: over the compared windows the eye and body XZ means
agree to three decimals. player->pos is NOT a witness at all - measured and
recorded in src/native/sl_game_query.c, it is a cutscene-camera field, FROZEN
during gameplay, so it cannot locate a walking player.

THE FOUR THINGS THAT ARE MEASURED, NOT ASSUMED
==============================================

1. WHEN PLAY STARTS. The level opens on an intro camera that FLIES - measured
   on Dam, seed 1: camera mode 1 until pumped frame 2273, during which the eye
   jumps 10,350 units between two samples and then descends at ~12 units a
   sample, which reads exactly like running if nothing checks. `sl_cam:` prints
   cameramode every frame; it drops to 0 when play begins. No sample before
   that transition is used for anything, and the transition frame is reported.
   With --teleport the level is entered through the game's own intro-to-FP
   transition instead (src/native/sl_teleport.c), which starts play at a
   chosen spot; the mode gate still applies and still reports.

2. THE CLOCK. The sidecars are indexed by RETRACE, one record each; the probe
   prints once per pumped FRAME. Neither the ratio nor the offset may be
   guessed, so every route runs CALIBRATION PULSES - short stretches of plain
   forward walking at retrace indices chosen here, all of them after the mode
   transition - and the frame each one starts moving on is read back out of the
   series. Three pulses give a line plus a residual to judge it by. Measured on
   Dam, seed 1: frame = 2.0000 * retrace + 5.0, residual 0.00 over 3 pulses.
   Every stretch then reports the retrace its first and last sample imply,
   against the retrace range its input actually occupies.

3. STANDING STILL. The lead-in holds nothing, so the samples between the mode
   transition and the first pulse are a control: no input must mean no
   displacement, at constant height, in one room. Measured on Dam, seed 1,
   body XZ: 190 samples, largest step 0.753 units, height span 0.036, one
   room. A route whose control fails is reported as
   BLOCKED and prints no figures.

4. CUTS ARE NOT MOVEMENT. A single sample above CUT_UNITS - three times the
   fastest displacement ever measured here - is a teleport or a camera cut, not
   locomotion, and is excluded from onset detection and refused inside a
   measured stretch. A room change is NOT a cut: a running player crosses
   rooms, and the intro jump above was 770 times the maximum tick speed, so
   magnitude is what separates them. Room changes are reported per stretch.

WHAT IS AND IS NOT MEASURED. The output is displacement between consecutive
samples, in world units, along the route actually walked - terrain, collision
and the animation's root motion included, which is the point. It is NOT a model
of the speed scalars: a route that walks into a wall measures the wall, which
is why the start position, the rooms and the per-tick series are all printed
and why a stretch whose speed collapses must be read as geometry until proven
otherwise.

Outputs go under build/diag. Every run pins its own config, save, asset, crash
and trace paths: production player data is never read or written.
Run it as: python -I -B tools/windows/measure-move-routes.py --out <dir>
"""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import re
import statistics
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]

# The two sidecar formats written here, both documented in sl_ultra_shim.c.
MOVE_MAGIC, MOVE_RECSZ = b"SLMV", 16
ACT_MAGIC, ACT_RECSZ, ACT_VERSION, ACT_ACTIONS = b"SLAC", 40, 1, 14
SPRINT_BIT = 1 << 7            # enum sl_action order; SL_ACTCH_SPRINT
CROUCH_BIT = 1 << 2            # the same order; SL_ACT_CROUCH
# AIM is not an action but an N64 BUTTON: under control style 1.1 Honey, which
# is the style every stage starts in on this build, the game's own aimButtons
# mask reads R_TRIG (src/game/bondview2.c). It therefore travels in the VI
# stream, not in the .act sidecar.
AIM_BUTTON = 0x0010
FULL = 70                      # what a held direction key publishes (+/-70)

# Three times the fastest per-tick displacement on record for this game (13.47
# units/tick, bondview2.c's SL_SPRINT_Q note). Nothing locomotive reaches it.
CUT_UNITS = 40.0

PULSES = 3                     # calibration pulses; 3 gives one residual
PULSE = 40                     # ticks of plain forward walking per pulse
GAP = 60                       # ticks of nothing held after each pulse


class Seg:
    def __init__(self, label: str, ticks: int, walk: int = 0, strafe: int = 0,
                 sprint: bool = False, role: str = "measure",
                 aim: bool = False, crouch: bool = False) -> None:
        self.label, self.ticks, self.role = label, ticks, role
        self.walk, self.strafe, self.sprint = walk, strafe, sprint
        # THE TWO GATES the speed block carries besides the sprint level, and
        # they arrive by DIFFERENT routes, which is why they are separate
        # fields rather than one mask: aim is an N64 BUTTON (R_TRIG under
        # control style 1.1 Honey, bondview2.c aimButtons) and reaches the game
        # through the VI stream, while crouch is a native ACTION and reaches it
        # through the .act sidecar.
        self.aim, self.crouch = aim, crouch


def preamble(lead: int) -> list[Seg]:
    """Lead-in, then calibration pulses that come back to where they started.

    A pulse is forward then backward, in equal measure, because the ground a
    route needs is scarce: Dam's start has roughly 2,800 clear units ahead of
    it (measured, see the module docstring's survey), and three one-way pulses
    would spend a sixth of that before the route began. The drift each pulse
    leaves is reported with the route.
    """
    out = [Seg("lead-in", lead, role="leadin")]
    for i in range(PULSES):
        out.append(Seg(f"pulse{i}", PULSE // 2, walk=FULL, role="pulse"))
        out.append(Seg(f"pulse{i}-back", PULSE // 2, walk=-FULL, role="pulseback"))
        out.append(Seg(f"gap{i}", GAP, role="gap"))
    return out


def routes(hold: int, lead: int, run_up: int) -> dict[str, list[Seg]]:
    """The routes.

    THE PAIRED DESIGN, and why. A three-stretch route needs clear ground for
    all three stretches, and Dam's start does not have it: the survey in this
    file's own evidence folder found no heading there that runs 400 ticks
    without hitting geometry. So the comparison is made BETWEEN runs instead of
    within one. Every `pair-*` route is byte-identical to `pair-straight` for
    its first `run_up` ticks of running - same spot, same facing, same run-up,
    and the replay is deterministic - and then changes ONE thing. Each pair's
    series is checked to be identical up to the switch before anything after it
    is compared, so the only difference left in the comparison window is the
    key that changed. The window is short, which is what makes it fit.
    """
    W, D, A = FULL, FULL, -FULL
    tail = hold - run_up
    paired = {
        # Sprint, straight all the way: the reference arm.
        "pair-straight": [Seg("W+Shift run-up", run_up, walk=W, sprint=True,
                              role="runup"),
                          Seg("W+Shift", tail, walk=W, sprint=True)],
        # The reported symptom: still sprinting, a diagonal from the switch on.
        "pair-right": [Seg("W+Shift run-up", run_up, walk=W, sprint=True,
                           role="runup"),
                       Seg("W+D+Shift", tail, walk=W, strafe=D, sprint=True)],
        # The mirror: a drop that is really geometry on one side will not
        # appear on both.
        "pair-left": [Seg("W+Shift run-up", run_up, walk=W, sprint=True,
                          role="runup"),
                      Seg("W+A+Shift", tail, walk=W, strafe=A, sprint=True)],
        # Sprint released at the switch, nothing else changed: this is what
        # losing the boost actually looks like, for scale.
        "pair-noshift": [Seg("W+Shift run-up", run_up, walk=W, sprint=True,
                             role="runup"),
                         Seg("W (Shift released)", tail, walk=W)],
        # THE OTHER TWO TRANSITIONS the sprint rule has to hold speed across,
        # with a DIAGONAL run-up so the switch starts from one: back to
        # straight, and across to the opposite diagonal (a 90 degree change of
        # command, twice the angle of the pairs above).
        "pair-diag-run": [Seg("W+D+Shift run-up", run_up, walk=W, strafe=D,
                              sprint=True, role="runup"),
                          Seg("W+D+Shift", tail, walk=W, strafe=D,
                              sprint=True)],
        "pair-diag-to-straight": [Seg("W+D+Shift run-up", run_up, walk=W,
                                      strafe=D, sprint=True, role="runup"),
                                  Seg("W+Shift", tail, walk=W, sprint=True)],
        "pair-diag-to-left": [Seg("W+D+Shift run-up", run_up, walk=W, strafe=D,
                                  sprint=True, role="runup"),
                              Seg("W+A+Shift", tail, walk=W, strafe=A,
                                  sprint=True)],
        # THE RELEASE SIDE, and the arms that bound it. Every one of these
        # shares pair-walk-straight's or pair-straight's run-up exactly, so the
        # only difference in the window is the key that changed at the switch.
        #
        #   pair-shift-on       the MIRROR of pair-noshift: Shift PRESSED from a
        #                       steady walk. The release and the onset go
        #                       through the same low-pass, so this is what says
        #                       whether a release rule has made the two
        #                       asymmetric, measured rather than argued.
        #   pair-walk-stop      Rare's OWN stop, from a walk. The control that
        #                       attributes the decay profile to the cartridge's
        #                       filter instead of to anything added here.
        #   pair-sprint-stop    the same stop from a sprint.
        #   pair-sprint-1/3/5   SHORT sprint engagements. A release rule that
        #                       divides the whole filter state by the factor
        #                       undershoots here - the state is still mostly
        #                       walk history after a few ticks - so these are
        #                       the arms that catch that class of fix. The
        #                       burst is role=runup so truncation is checked
        #                       and no figure is averaged over it.
        #   pair-restart        sprint, let everything go, then sprint again:
        #                       whether any state crosses the gap.
        "pair-shift-on": [Seg("W run-up", run_up, walk=W, role="runup"),
                          Seg("W+Shift (pressed)", tail, walk=W, sprint=True)],
        "pair-walk-stop": [Seg("W run-up", run_up, walk=W, role="runup"),
                           Seg("nothing held", tail)],
        "pair-sprint-stop": [Seg("W+Shift run-up", run_up, walk=W, sprint=True,
                                 role="runup"),
                             Seg("nothing held", tail)],
        "pair-sprint-1": [Seg("W run-up", run_up, walk=W, role="runup"),
                          Seg("W+Shift burst", 1, walk=W, sprint=True,
                              role="runup"),
                          Seg("W (Shift released)", tail - 1, walk=W)],
        "pair-sprint-3": [Seg("W run-up", run_up, walk=W, role="runup"),
                          Seg("W+Shift burst", 3, walk=W, sprint=True,
                              role="runup"),
                          Seg("W (Shift released)", tail - 3, walk=W)],
        "pair-sprint-5": [Seg("W run-up", run_up, walk=W, role="runup"),
                          Seg("W+Shift burst", 5, walk=W, sprint=True,
                              role="runup"),
                          Seg("W (Shift released)", tail - 5, walk=W)],
        "pair-restart": [Seg("W+Shift run-up", run_up, walk=W, sprint=True,
                             role="runup"),
                         Seg("nothing held", 60, role="runup"),
                         Seg("W+Shift again", tail - 60, walk=W, sprint=True)],
        # THE TWO GATES, with Shift still DOWN. The speed block stops scaling
        # while the player is aiming or crouched, and the sprint LEVEL is still
        # held, so a release rule must contribute nothing on these ticks: they
        # are the arms that say so by being identical to a run with the rule
        # disabled. Aim arrives as a button and crouch as an action, which the
        # Seg fields keep apart.
        "pair-sprint-aim": [Seg("W+Shift run-up", run_up, walk=W, sprint=True,
                                role="runup"),
                            Seg("W+Shift+aim", tail, walk=W, sprint=True,
                                aim=True)],
        "pair-sprint-crouch": [Seg("W+Shift run-up", run_up, walk=W,
                                   sprint=True, role="runup"),
                               Seg("W+Shift+crouch", tail, walk=W, sprint=True,
                                   crouch=True)],
        # PURE SIDEWAYS, the documented special case: strafing never builds
        # Rare's forward run-up (bondview2.c:6197 needs analogWalk > 60), so
        # the sprint rule caps it at the un-boosted diagonal. These two arms
        # ask what holding Shift does to a pure strafe, if the ground allows.
        "pair-strafe-straight": [Seg("D run-up", run_up, strafe=D, role="runup"),
                                 Seg("D", tail, strafe=D)],
        "pair-strafe-shift": [Seg("D run-up", run_up, strafe=D, role="runup"),
                              Seg("D+Shift", tail, strafe=D, sprint=True)],
        # The no-Shift control pair: the same two arms with Sprint never held,
        # so whatever the ground does to a diagonal, it does here too.
        "pair-walk-straight": [Seg("W run-up", run_up, walk=W, role="runup"),
                               Seg("W", tail, walk=W)],
        "pair-walk-right": [Seg("W run-up", run_up, walk=W, role="runup"),
                            Seg("W+D", tail, walk=W, strafe=D)],
    }
    table = {name: preamble(lead) + segs for name, segs in paired.items()}
    table.update({
        # The reported symptom: sprint straight, turn into a diagonal while
        # still sprinting, come back to straight - one run, so the three
        # stretches share one piece of ground and one facing, and the keys are
        # never released between them.
        "sprint-w-wd-w": preamble(lead) + [
            Seg("W+Shift", hold, walk=W, sprint=True),
            Seg("W+D+Shift", hold, walk=W, strafe=D, sprint=True),
            Seg("W+Shift again", hold, walk=W, sprint=True),
        ],
        # The mirror. A drop that is really a wall or a slope on one side of
        # the route will not mirror.
        "sprint-w-wa-w": preamble(lead) + [
            Seg("W+Shift", hold, walk=W, sprint=True),
            Seg("W+A+Shift", hold, walk=W, strafe=A, sprint=True),
            Seg("W+Shift again", hold, walk=W, sprint=True),
        ],
        # The control: the same keys, no Shift at all.
        "walk-w-wd-w": preamble(lead) + [
            Seg("W", hold, walk=W),
            Seg("W+D", hold, walk=W, strafe=D),
            Seg("W again", hold, walk=W),
        ],
        # Pure sideways, with and without Shift: the documented case that never
        # builds Rare's forward run-up.
        "strafe-d": preamble(lead) + [
            Seg("D", hold, strafe=D),
            Seg("D+Shift", hold, strafe=D, sprint=True),
        ],
        # Ground survey: one long sprint straight ahead. Used to find out how
        # far a spot and a facing actually run before the geometry stops them.
        "survey": preamble(lead) + [
            Seg("W+Shift", hold, walk=W, sprint=True),
        ],
    })
    return table


DIAG = ROOT / "build" / "diag"


def fresh_out(path: str) -> Path:
    """A NEW directory under build/diag, or an error.

    Evidence is not overwritten here. Every run of this tool writes crafted
    sidecars, a trace and a stderr log; pointed at a folder that already holds
    some, it would replace them, and the earlier measurement would be gone with
    no record that it ever differed. So the directory must not exist, and it
    must be under build/diag - the one tree these outputs belong in.
    """
    out = Path(path).resolve()
    if DIAG.resolve() not in out.parents:
        raise SystemExit(f"--out must be under {DIAG}: {out}")
    if out.exists():
        raise SystemExit(f"--out already exists, and evidence is never "
                         f"overwritten: {out}")
    out.mkdir(parents=True, exist_ok=False)
    return out


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fh:
        for block in iter(lambda: fh.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def write_invocation(out: Path, args, exe: Path) -> None:
    """Pin the run: the full command line, every resolved parameter, and the
    hashes of the three things that decide the numbers.

    A figure from this tool is only comparable with another figure if both
    runs used the same spot, the same run-up, the same window and the same
    binary - and two runs of this tool with different `--run-up` produce
    different, equally correct baselines. Quoting one run's baseline beside
    another run's window mean is then a mistake nothing in the output catches,
    because neither output said which parameters produced it. This file is
    what makes that mistake visible: it is written into the evidence folder
    before the first replay, and the same text is printed to the log.
    """
    tool = Path(__file__).resolve()
    rom = ROOT / "baserom.u.z64"
    lines = [
        "INVOCATION",
        "  argv: " + " ".join(sys.argv),
        "  cwd:  " + str(Path.cwd()),
        "PARAMETERS (resolved)",
    ]
    for key in sorted(vars(args)):
        lines.append(f"  {key} = {getattr(args, key)!r}")
    switch = args.lead + PULSES * (PULSE + GAP) + args.run_up
    lines += [
        "DERIVED",
        f"  preamble = lead {args.lead} + {PULSES} pulse(s) x "
        f"({PULSE} + {GAP}) = {args.lead + PULSES * (PULSE + GAP)} retrace(s)",
        f"  run-up starts at retrace {args.lead + PULSES * (PULSE + GAP)}, "
        f"switch at retrace {switch}, stretch ends at "
        f"{args.lead + PULSES * (PULSE + GAP) + args.hold}",
        f"  comparison window = retraces {switch + args.settle}.."
        f"{switch + args.settle + args.window - 1}",
        "HASHES",
        f"  tool   {tool.name} sha256 {sha256_file(tool)}",
        f"  exe    {exe} sha256 {sha256_file(exe)} "
        f"({exe.stat().st_size} bytes)",
        f"  game   {rom.name} sha256 {sha256_file(rom)}",
    ]
    text = "\n".join(lines) + "\n"
    (out / "invocation.txt").write_text(text, encoding="utf-8", newline="\n")
    print(text, end="")


def write_fixture_record(case: Path, segs: list[Seg], spans) -> None:
    """Pin the crafted stimulus: the segment table, the retrace each segment
    starts at, and the hash and change points of each crafted file.

    The change points are read back OUT of the bytes rather than restated
    from the table, so the record describes the file that was written. A
    reader comparing two runs can tell from this alone whether the two
    fixtures differ, and where.
    """
    lines = [f"FIXTURE {case.name}", "  segments (retrace range, keys)"]
    for seg, start, end in spans:
        lines.append(f"    {start:6d}..{end - 1:<6d} {seg.label:<22} "
                     f"role={seg.role:<9} walk={seg.walk:+4d} "
                     f"strafe={seg.strafe:+4d} sprint={int(seg.sprint)} "
                     f"aim={int(seg.aim)} crouch={int(seg.crouch)}")
    for name, head, recsz in (("input", 0, 4), ("input.move", 8, MOVE_RECSZ),
                              ("input.act", 12, ACT_RECSZ)):
        path = case / name
        if not path.is_file():
            continue
        body = path.read_bytes()[head:]
        n = len(body) // recsz
        changes, prev = [], None
        for i in range(n):
            rec = body[i * recsz:(i + 1) * recsz]
            if rec != prev:
                changes.append(i)
            prev = rec
        lines.append(f"  {name}: {n} record(s), sha256 {sha256_file(path)}")
        lines.append(f"    changes at retrace(s) {changes}")
    (case / "fixture.txt").write_text("\n".join(lines) + "\n",
                                      encoding="utf-8", newline="\n")


def move_record(walk: int, strafe: int) -> bytes:
    return (struct.pack(">Bbbbb", 1, walk, strafe, 0, 0) + b"\x00\x00\x00"
            + struct.pack(">II", 0, 0))


def act_record(sprint: bool, crouch: bool = False) -> bytes:
    held = (SPRINT_BIT if sprint else 0) | (CROUCH_BIT if crouch else 0)
    return (struct.pack(">BBHHH", 1, 0, 0, 0, held)
            + bytes(2 * ACT_ACTIONS) + struct.pack(">I", 0))


def vi_record(aim: bool) -> bytes:
    """One retrace of the N64 controller stream: the button word only.

    The byte order is the one the shim's reader uses (low byte first at offset
    2), which is also what tools/windows/test-aim-replay.py writes - the aim
    row's own fixture - so the two tools craft the same bytes for the same
    button.
    """
    b = AIM_BUTTON if aim else 0
    return bytes((0, 0, b & 0xFF, (b >> 8) & 0xFF))


def write_stream(case: Path, segs: list[Seg]):
    """The three files a replay reads, one record per retrace in each.

    Returns the retrace count and each segment's retrace range - the only
    thing known by construction. Which FRAMES those retraces land on is
    measured later, from the pulses.
    """
    case.mkdir(parents=True, exist_ok=False)   # a case folder is written once
    move = bytearray(MOVE_MAGIC + struct.pack(">I", MOVE_RECSZ))
    act = bytearray(ACT_MAGIC + struct.pack(">II", ACT_RECSZ, ACT_VERSION))
    vi = bytearray()
    spans, at = [], 0
    for s in segs:
        spans.append((s, at, at + s.ticks))
        for _ in range(s.ticks):
            move += move_record(s.walk, s.strafe)
            act += act_record(s.sprint, s.crouch)
            vi += vi_record(s.aim)
        at += s.ticks
    (case / "input").write_bytes(bytes(vi))         # buttons; zero unless aim
    (case / "input.move").write_bytes(bytes(move))
    (case / "input.act").write_bytes(bytes(act))
    # sprint_enabled is a persisted setting and the seam is gated on it, so
    # without this line every sprint route would measure plain walking.
    (case / "config.ini").write_bytes(b"sprint_enabled=1\n")
    return at, spans


def replay(exe: Path, case: Path, ticks: int, args) -> str:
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
        SL_BOOT_LEVEL=str(args.level),
        SL_RNG_SEED=str(args.seed),
        SL_WINDOW="0",
        SL_AUDIO="0",
        SL_RUN="0",
        # THE FRAME BUDGET, with room for the clock's offset. The sidecars are
        # indexed by retrace and the probe counts frames: the last retrace does
        # not land on frame 2 * ticks but on 2 * ticks + <offset>, and the
        # offset is a property of the run (measured: 5 on a direct boot, 85
        # with a teleport, because the teleport's settle delays play). Budget
        # 2 * ticks and then a margin that covers any offset seen, or the final
        # stretch is silently cut short - which is what the truncation check in
        # report() refuses even when this is generous enough.
        SL_FRAMES=str(2 * ticks + 400),
        SL_CAM_DBG="1",
        SL_CAM_NEAR="1",            # the prop listing is not wanted
        SL_CAM_OBJONLY="1",
    )
    if args.sprint_probe:
        # The seam's own req/cap/factor per tick. It rides the camera probe,
        # which is already on above, and prints one extra line per tick.
        env["SL_SPRINT_DBG"] = "1"
    if args.release_share is not None:
        # THE RELEASE RULE'S CONTROL, passed through explicitly. The whole SL_*
        # environment is stripped above so a replay cannot inherit a stray
        # setting from the shell, which means the control has to be named here
        # to reach the binary at all. 0 is the behaviour measured before the
        # rule existed, and it is what makes the positive control a comparison
        # between two runs of ONE binary rather than between two builds.
        env["SL_SPRINT_RELEASE"] = str(args.release_share)
    if args.teleport:
        x, y, z, theta, verta, room = args.teleport
        env.update(SL_TELEPORT="1", SL_TELEPORT_X=str(x), SL_TELEPORT_Y=str(y),
                   SL_TELEPORT_Z=str(z), SL_TELEPORT_THETA=str(theta),
                   SL_TELEPORT_VERTA=str(verta), SL_TELEPORT_ROOM=str(room))
    # The environment is written out beside the evidence: a measurement nobody
    # can re-run is not evidence.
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


EYE = re.compile(r"^sl_eye: f(\d+) (-?[\d.]+) (-?[\d.]+) (-?[\d.]+) room=(-?\d+)", re.M)
BODY = re.compile(r"^sl_body: f(\d+) (-?[\d.]+) (-?[\d.]+) (-?[\d.]+) stan=(-?[\d.]+)", re.M)
CAM = re.compile(r"^sl_cam: f(\d+) mode=(-?\d+)", re.M)
# The sprint seam's own numbers, printed by the native probe on the same frame
# number as sl_body (src/native/sl_game_query.c). Only present when
# SL_SPRINT_DBG is set, so every use of it is optional.
SPRINT = re.compile(
    r"^sl_sprint: f(\d+) seq=(\d+) fresh=(\d) fwd=(-?[\d.]+) side=(-?[\d.]+) "
    r"fmax=(-?[\d.]+) req=(-?[\d.]+) cap=(-?[\d.]+) factor=(-?[\d.]+) "
    r"boost=(-?[\d.]+) t60=(-?\d+)", re.M)
# The MECHANISM probe: the physical quantities the tick's displacement is
# actually built from, printed on the same frame number by the same native
# probe. Also only present when SL_SPRINT_DBG is set.
PHYS = re.compile(
    r"^sl_phys: f(\d+) seq=(\d+) fresh=(\d) drive=(-?[\d.]+) fwd=(-?[\d.]+) "
    r"side=(-?[\d.]+) sideterm=(-?[\d.]+) headx=(-?[\d.]+) headz=(-?[\d.]+) "
    r"amp=(-?[\d.]+) anim=(-?\d+)"
    # The continuity rule's own numbers, appended by a build that carries it.
    # Optional, so one parser reads both sides of an old-versus-new witness.
    r"(?: cseq=(\d+) ctarget=(-?[\d.]+) cbefore=(-?[\d.]+) "
    r"ckcmd=(-?[\d.]+) ckspeed=(-?[\d.]+) cfactor=(-?[\d.]+))?", re.M)
# The RELEASE rule's own numbers, on their own line, printed by a build that
# carries it. A build without it prints no such line at all, which is how one
# parser reads both sides of the old-versus-new witness: `rails` is cumulative,
# so any one line carries the whole run's rail count.
SREL = re.compile(
    r"^sl_srel: f(\d+) rseq=(\d+) fresh=(\d) exx=(-?[\d.]+) exz=(-?[\d.]+) "
    r"before=(-?[\d.]+) after=(-?[\d.]+) factor=(-?[\d.]+) handed=(-?\d+) "
    r"railed=(-?\d+) rails=(\d+)", re.M)


class Series:
    """The per-frame samples: the BODY, the eye, and the camera mode.

    WHICH POSITION THE FIGURES COME FROM. The primary series here is the
    player's own ground position - field_488.collision_position, printed as
    `sl_body:` - because the camera build ADDS the head animation to the eye
    (bondview2.c:7920 adds headpos into move_offset), so differencing the eye
    measures the walk cycle's bob and lean along with the travel. The eye is
    kept beside it and reported, so the two can be compared on the same ticks,
    but no speed figure is taken from it.
    """

    def __init__(self, text: str) -> None:
        mode = {int(m.group(1)): int(m.group(2)) for m in CAM.finditer(text)}
        eye = {int(m.group(1)): (float(m.group(2)), float(m.group(3)),
                                 float(m.group(4))) for m in EYE.finditer(text)}
        room = {int(m.group(1)): int(m.group(5)) for m in EYE.finditer(text)}
        spr = {}
        for m in SPRINT.finditer(text):
            spr[int(m.group(1))] = {
                "seq": int(m.group(2)), "fresh": int(m.group(3)),
                "fwd": float(m.group(4)), "side": float(m.group(5)),
                "fmax": float(m.group(6)), "req": float(m.group(7)),
                "cap": float(m.group(8)), "factor": float(m.group(9)),
                "boost": float(m.group(10)), "t60": int(m.group(11))}
        phy = {}
        for m in PHYS.finditer(text):
            phy[int(m.group(1))] = {
                "seq": int(m.group(2)), "fresh": int(m.group(3)),
                "drive": float(m.group(4)), "fwd": float(m.group(5)),
                "side": float(m.group(6)), "sideterm": float(m.group(7)),
                "headx": float(m.group(8)), "headz": float(m.group(9)),
                "amp": float(m.group(10)), "anim": int(m.group(11)),
                "cseq": int(m.group(12)) if m.group(12) else None,
                "ctarget": float(m.group(13)) if m.group(13) else None,
                "cbefore": float(m.group(14)) if m.group(14) else None,
                "ckcmd": float(m.group(15)) if m.group(15) else None,
                "ckspeed": float(m.group(16)) if m.group(16) else None,
                "cfactor": float(m.group(17)) if m.group(17) else None}
        rel = {}
        for m in SREL.finditer(text):
            rel[int(m.group(1))] = {
                "rseq": int(m.group(2)), "fresh": int(m.group(3)),
                "exx": float(m.group(4)), "exz": float(m.group(5)),
                "before": float(m.group(6)), "after": float(m.group(7)),
                "factor": float(m.group(8)), "handed": int(m.group(9)),
                "railed": int(m.group(10)), "rails": int(m.group(11))}
        self.frames, self.pos, self.eye, self.room, self.mode = [], [], [], [], []
        self.stan, self.sprint, self.phys, self.srel = [], [], [], []
        for m in BODY.finditer(text):
            f = int(m.group(1))
            self.sprint.append(spr.get(f))
            self.phys.append(phy.get(f))
            self.srel.append(rel.get(f))
            self.frames.append(f)
            self.pos.append((float(m.group(2)), float(m.group(3)), float(m.group(4))))
            self.stan.append(float(m.group(5)))
            self.eye.append(eye.get(f, (0.0, 0.0, 0.0)))
            self.room.append(room.get(f, -1))
            self.mode.append(mode.get(f, -1))
        # Step i is the move INTO sample i, so it is attributed to the sample
        # that ends it; sample 0 has no step. HORIZONTAL and VERTICAL are kept
        # apart on purpose: locomotion speed is the XZ component, and a route
        # that crosses a slope or a step would otherwise report the climb as
        # speed. Comparing two arms is only meaningful when both crossed the
        # same kind of floor, so the vertical series is what proves they did.
        self.step = [0.0] + [math.dist(a, b) for a, b in zip(self.pos, self.pos[1:])]
        self.hstep = [0.0] + [math.hypot(b[0] - a[0], b[2] - a[2])
                              for a, b in zip(self.pos, self.pos[1:])]
        self.dy = [0.0] + [b[1] - a[1] for a, b in zip(self.pos, self.pos[1:])]
        self.ehstep = [0.0] + [math.hypot(b[0] - a[0], b[2] - a[2])
                               for a, b in zip(self.eye, self.eye[1:])]
        self.cut = [s > CUT_UNITS for s in self.step]
        self.frame_steps = sorted({b - a for a, b in zip(self.frames, self.frames[1:])})
        self.mode_runs = []
        for i, m in enumerate(self.mode):
            if not self.mode_runs or self.mode_runs[-1][0] != m:
                self.mode_runs.append([m, self.frames[i], self.frames[i]])
            else:
                self.mode_runs[-1][2] = self.frames[i]

    def play_from(self) -> int | None:
        """First sample at camera mode 0 that stays at mode 0 to the end."""
        for i in range(len(self.mode)):
            if all(m == 0 for m in self.mode[i:]):
                return i
        return None

    def index_of_frame(self, frame: float) -> int:
        lo, hi = 0, len(self.frames)
        while lo < hi:
            mid = (lo + hi) // 2
            if self.frames[mid] < frame:
                lo = mid + 1
            else:
                hi = mid
        return lo


def measure_clock(series: Series, spans, play: int, threshold: float):
    """Frames per retrace and the offset, from the calibration pulses.

    Each pulse starts at a retrace index chosen in write_stream; the frame it
    starts moving on is read out of the series. The least-squares line through
    those points IS the clock, and the largest residual judges it. Cut samples
    are skipped: a camera jump is not an onset.
    """
    points, at = [], play
    for seg, start, end in spans:
        if seg.role != "pulse":
            continue
        # A SUSTAINED onset, not the first sample over the threshold. Play
        # beginning moves the body by itself - the teleport's floor and eye
        # height resolve on that frame - and that single sample used to be
        # taken for the first pulse, which threw the whole fit (measured: a
        # 2.91 slope and a 60-frame residual). A pulse runs for PULSE ticks, so
        # requiring five consecutive moving samples rejects a one-frame
        # settle without being able to miss a pulse.
        i = None
        for k in range(max(at, 1), len(series.step) - 5):
            if series.cut[k]:
                continue
            if all(series.step[k + j] > threshold for j in range(5)):
                i = k
                break
        if i is None:
            return None
        points.append((start, series.frames[i], i))
        # Move past this pulse's movement: find where it has gone quiet for
        # five samples running, so the next pulse is the next thing found.
        k = i
        while k < len(series.step) and not all(
                s <= threshold for s in series.step[k:k + 5]):
            k += 1
        at = k
    if len(points) < 3:
        return None
    n = len(points)
    sx = sum(p[0] for p in points)
    sy = sum(p[1] for p in points)
    sxx = sum(p[0] * p[0] for p in points)
    sxy = sum(p[0] * p[1] for p in points)
    denom = n * sxx - sx * sx
    if denom == 0:
        return None
    a = (n * sxy - sx * sy) / denom
    b = (sy - a * sx) / n
    resid = [abs(y - (a * x + b)) for x, y, _ in points]
    return {"frames_per_retrace": a, "offset": b, "points": points,
            "max_residual": max(resid)}


def blocker(name: str, why: str, **extra) -> dict:
    print(f"  BLOCKER: {why} No figure is claimed.")
    return dict({"name": name, "ok": False, "blocker": why}, **extra)


def report(name: str, spans, series: Series, args) -> dict:
    tail, threshold = args.tail, args.threshold
    print(f"\n--- {name} ---")
    print(f"  {len(series.frames)} body sample(s); frame step(s) seen "
          f"{series.frame_steps}; cut sample(s) "
          f"{[i for i, c in enumerate(series.cut) if c][:8]}")
    if not series.frames:
        return blocker(name, "the probe printed no sl_body samples - this "
                             "needs a build whose camera probe prints the "
                             "player's collision position.")
    print("  camera mode timeline (mode, first frame, last frame): "
          f"{[tuple(r) for r in series.mode_runs][:6]}")
    play = series.play_from()
    if play is None:
        return blocker(name, "the camera never settled to play (mode 0).")
    print(f"  PLAY STARTS at sample {play}, frame {series.frames[play]}, "
          f"room {series.room[play]}, "
          f"position {series.pos[play][0]:.1f} {series.pos[play][1]:.1f} "
          f"{series.pos[play][2]:.1f}")

    clock = measure_clock(series, spans, play, threshold)
    if clock is None:
        return blocker(name, "the calibration pulses could not be located, so "
                             "the retrace-to-frame clock is unmeasured.")
    a, b = clock["frames_per_retrace"], clock["offset"]
    print(f"  CLOCK MEASURED from {len(clock['points'])} pulse(s): "
          f"frame = {a:.4f} * retrace + {b:.1f}; largest residual "
          f"{clock['max_residual']:.2f} frame(s)")
    print(f"    pulse onsets (declared retrace -> measured frame): "
          f"{[(p[0], p[1]) for p in clock['points']]}")
    if not (1.5 <= a <= 2.5) or clock["max_residual"] > 2.0:
        return blocker(name, "the clock does not fit (slope or residual out of "
                             "range).", clock=clock)
    if series.frames[play] > a * clock["points"][0][0] + b:
        return blocker(name, "play started after the first calibration pulse, "
                             "so the pulses are not all in gameplay.",
                       clock=clock)

    # CONTROL: nothing is held between the mode transition and the first pulse.
    first_pulse_frame = clock["points"][0][1]
    quiet_hi = series.index_of_frame(first_pulse_frame)
    idx = list(range(play + 1, quiet_hi))
    quiet = [series.step[i] for i in idx]
    ys = [series.pos[i][1] for i in idx]
    rooms = {series.room[i] for i in idx}
    quiet_max = max(quiet) if quiet else float("nan")
    y_span = (max(ys) - min(ys)) if ys else float("nan")
    print(f"  NEUTRAL CONTROL: {len(quiet)} sample(s) with nothing held, "
          f"largest step {quiet_max:.4f} units, height span {y_span:.3f}, "
          f"room(s) {sorted(rooms)}")
    if len(quiet) < args.flat:
        return blocker(name, f"the flat neutral window is {len(quiet)} "
                             f"sample(s), fewer than the {args.flat} required.")
    if quiet_max > threshold or y_span > 1.0 or len(rooms) != 1:
        return blocker(name, "holding nothing did not mean standing still, so "
                             "the witness is not trusted.")

    # TRUNCATION IS A HARD FAILURE. Every tick a segment declares must have
    # been observed: a run whose frame budget ran out part way through the
    # last stretch would otherwise average a shorter, earlier window and read
    # as a perfectly good measurement.
    for seg, start, end in spans:
        if seg.role not in ("measure", "runup"):
            continue
        lo = series.index_of_frame(a * start + b)
        hi = series.index_of_frame(a * end + b)
        seen = len(range(lo, min(hi, len(series.step))))
        if seen < seg.ticks:
            return blocker(name, f"{seg.label} declares retraces {start}-"
                                 f"{end - 1} ({seg.ticks} tick(s)) but only "
                                 f"{seen} were observed: the run ended early.")

    rows = []
    for seg, start, end in spans:
        if seg.role != "measure":
            continue
        lo = series.index_of_frame(a * start + b)
        hi = series.index_of_frame(a * end + b)
        window = list(range(lo, min(hi, len(series.step))))
        if len(window) < tail + 2:
            return blocker(name, f"{seg.label} resolved to {len(window)} "
                                 f"sample(s), too few to average {tail}.")
        # BOUNDARY CHECK: the retrace each end of the window implies, against
        # the retrace range the segment's input actually occupies.
        imp_lo = (series.frames[window[0]] - b) / a
        imp_hi = (series.frames[window[-1]] - b) / a
        if abs(imp_lo - start) > 1.0 or abs(imp_hi - (end - 1)) > 1.0:
            return blocker(name, f"{seg.label} aligns to retrace "
                                 f"{imp_lo:.2f}-{imp_hi:.2f}, not its own "
                                 f"{start}-{end - 1}.")
        cuts = [i for i in window if series.cut[i]]
        if cuts:
            return blocker(name, f"{seg.label} contains {len(cuts)} cut "
                                 f"sample(s) at {cuts[:4]}.")
        steps = [series.step[i] for i in window]
        last = steps[-tail:]
        rows.append({
            "label": seg.label, "retraces": [start, end],
            "implied": [round(imp_lo, 2), round(imp_hi, 2)],
            "frames": [series.frames[window[0]], series.frames[window[-1]]],
            "samples": len(window),
            "mean_tail": statistics.fmean(last),
            "median_tail": statistics.median(last),
            "min_tail": min(last), "max_tail": max(last),
            "total": sum(steps),
            "rooms": sorted({series.room[i] for i in window}),
            "modes": sorted({series.mode[i] for i in window}),
            "first8": [round(s, 3) for s in steps[:8]],
            "last8": [round(s, 3) for s in steps[-8:]],
            "start_pos": series.pos[window[0]],
            "end_pos": series.pos[window[-1]],
        })
    print(f"  averaging the last {tail} sample(s) of each stretch; boundaries "
          f"checked against the record index")
    for r in rows:
        print(f"  {r['label']:<16} retrace {r['retraces'][0]:>5}-{r['retraces'][1] - 1:<5} "
              f"(implied {r['implied'][0]:.2f}-{r['implied'][1]:.2f}) "
              f"n={r['samples']:>4}  mean {r['mean_tail']:7.3f}  "
              f"median {r['median_tail']:7.3f}  "
              f"range {r['min_tail']:7.3f}-{r['max_tail']:7.3f}  "
              f"total {r['total']:9.1f}  room(s) {r['rooms']} mode(s) {r['modes']}")
    for r in rows:
        print(f"    {r['label']:<16} from {r['start_pos'][0]:.1f} "
              f"{r['start_pos'][1]:.1f} {r['start_pos'][2]:.1f} "
              f"to {r['end_pos'][0]:.1f} {r['end_pos'][1]:.1f} {r['end_pos'][2]:.1f}")
        print(f"    {r['label']:<16} first8 {r['first8']}")
        print(f"    {r['label']:<16} last8  {r['last8']}")
    if len(rows) >= 2:
        base = rows[0]["mean_tail"]
        for r in rows[1:]:
            d = r["mean_tail"] - base
            print(f"  {r['label']} vs {rows[0]['label']}: {d:+.3f} units/tick "
                  f"({100.0 * d / base:+.2f}%)")
    # The step at each RETRACE, for comparing one route against another. The
    # retrace is computed from the measured clock, never from a sample count.
    by_retrace = {}
    for i in range(play, len(series.step)):
        r = (series.frames[i] - b) / a
        if abs(r - round(r)) < 0.01:
            by_retrace[int(round(r))] = series.step[i]
    def per_retrace(values):
        out = {}
        for i in range(play, len(values)):
            r = (series.frames[i] - b) / a
            if abs(r - round(r)) < 0.01:
                out[int(round(r))] = values[i]
        return out

    return {"name": name, "ok": True, "clock": clock, "segments": rows,
            "by_retrace": by_retrace,
            "h_by_retrace": per_retrace(series.hstep),
            "eh_by_retrace": per_retrace(series.ehstep),
            "dy_by_retrace": per_retrace(series.dy),
            "room_by_retrace": per_retrace(series.room),
            "pos_by_retrace": per_retrace(series.pos),
            "sprint_by_retrace": per_retrace(series.sprint),
            "phys_by_retrace": per_retrace(series.phys),
            "srel_by_retrace": per_retrace(series.srel)}


PAIRS = (("pair-right", "pair-straight"), ("pair-left", "pair-straight"),
         ("pair-diag-to-straight", "pair-diag-run"),
         ("pair-diag-to-left", "pair-diag-run"),
         ("pair-strafe-shift", "pair-strafe-straight"),
         ("pair-noshift", "pair-straight"),
         ("pair-walk-right", "pair-walk-straight"),
         # The release side. pair-shift-on and the three short bursts all run
         # the WALK run-up, so their reference is the walk control; the stop
         # arms and pair-restart are deliberately NOT here, because their
         # window contains a deliberate stop and the geometry floor below -
         # which exists to fail a window that ran into a wall - cannot tell a
         # commanded stop from one.
         ("pair-shift-on", "pair-walk-straight"),
         ("pair-sprint-1", "pair-walk-straight"),
         ("pair-sprint-3", "pair-walk-straight"),
         ("pair-sprint-5", "pair-walk-straight"))


def compare_pairs(results: dict, switch: int, settle: int, window: int,
                  floor: float, run_up: int) -> bool:
    """Compare each paired arm with its reference, around the switch retrace.

    The two arms are the same run until `switch`, so the identity check below
    is not a formality: if the series differ before the switch, the pairing is
    broken and nothing after it means anything.

    THE IDENTITY WINDOW IS THE RUN-UP, measured from `run_up`, not a constant.
    It used to be a hardcoded 120 ticks: with a shorter run-up that reached
    back past the start of running into the neutral gap before it, where both
    arms stand still and are identical for a reason that proves nothing about
    the run. The window is now exactly the ticks both arms spent RUNNING with
    the same keys, so "identical" means identical while moving.
    """
    print(f"\n=== paired comparison at the switch (retrace {switch}) ===")
    print(f"  the window is the {window} tick(s) starting {settle} tick(s) "
          f"after the switch, so the direction change has taken effect")
    ok_all = True
    for arm, ref in PAIRS:
        a, b = results.get(arm), results.get(ref)
        if not a or not b or not a.get("ok") or not b.get("ok"):
            continue
        sa, sb = a["by_retrace"], b["by_retrace"]
        # The look-ahead tick is excluded by construction, not by taste: at
        # each frame boundary the shim publishes the record AFTER the cursor
        # (sl_act_publish_frame_read, and sl_move_publish_frame_read's comment
        # has the reasoning), so the game work of the frame BEFORE the switch
        # already reads the switched record. The first tick that differs is
        # therefore expected to be switch-1, and that it is exactly there -
        # not earlier, not later - is itself a check on the clock.
        shared = [r for r in range(switch - run_up, switch - 1)
                  if r in sa and r in sb]
        diff = [abs(sa[r] - sb[r]) for r in shared]
        both = sorted(set(sa) & set(sb))
        first_diff = next((r for r in both if sa[r] != sb[r]), None)
        identical = bool(shared) and max(diff) == 0.0
        print(f"\n  {arm} vs {ref}")
        print(f"    the run-up: retraces {switch - run_up}..{switch - 2} "
              f"({run_up - 1} tick(s) of running with the same keys)")
        print(f"    before the switch: {len(shared)} shared tick(s) compared, "
              f"largest difference {max(diff) if diff else float('nan'):.6f} -> "
              f"{'IDENTICAL' if identical else 'NOT IDENTICAL'}")
        print(f"    first differing tick: retrace {first_diff} "
              f"(switch {switch}, offset "
              f"{first_diff - switch if first_diff is not None else '-'}) - "
              f"the one-record look-ahead requires exactly -1")
        # EXACTLY switch-1, in both directions. Earlier means the arms were
        # not the same run; LATER means the switched record did not take
        # effect when the clock says it did, so the window is not aligned to
        # the change being measured. The test used to reject only the earlier
        # case, which let a late first difference through with the window
        # silently offset from the switch.
        if not identical or first_diff is None or first_diff != switch - 1:
            print("    PAIRING BROKEN: the first differing tick must be "
                  f"exactly {switch - 1}. No figure is claimed for this arm.")
            ok_all = False
            continue
        # THE BASELINE IS THE SHARED PREFIX, not the other arm's later ticks.
        # Both arms were sprinting straight, on identical ticks, right up to
        # the switch, so the mean of those ticks is the sprint-straight speed
        # at this exact spot and run-up state - and it cannot be contaminated
        # by the geometry each arm meets afterwards, which the far ends of
        # these routes certainly are (measured: the straight arm scrapes a
        # wall about 20 ticks past the switch at the far end of Dam's start
        # corridor).
        ha, hb = a["h_by_retrace"], b["h_by_retrace"]
        # The baseline cannot reach back past the start of running either, so
        # it is the last 40 run-up ticks or the whole run-up, whichever is
        # shorter, and the count is printed rather than assumed.
        base_n = min(40, run_up - 1)
        base_ticks = [ha[r] for r in range(switch - base_n, switch - 1)
                      if r in ha]
        baseline = statistics.fmean(base_ticks)
        lo, hi = switch + settle, switch + settle + window
        wa = [ha[r] for r in range(lo, hi) if r in ha]
        wb = [hb[r] for r in range(lo, hi) if r in hb]
        if len(wa) < window or len(wb) < window:
            print(f"    window incomplete ({len(wa)} and {len(wb)} tick(s)): "
                  f"no figure is claimed for this arm.")
            ok_all = False
            continue
        after = [(r, ha[r]) for r in range(switch, switch + settle + window)
                 if r in ha]
        dip_r, dip = min(after, key=lambda t: t[1])
        ma, mb = statistics.fmean(wa), statistics.fmean(wb)
        pa = a["pos_by_retrace"].get(hi - 1)
        pb = b["pos_by_retrace"].get(hi - 1)
        # THE TERRAIN EACH ARM CROSSED. Two arms are comparable only if both
        # ran on the same kind of floor: the diagonals leave the reference's
        # line, so they can meet a slope, a step or another room that the
        # reference never touches. Printed per arm, for the same window.
        for label, src in ((arm, a), (ref, b)):
            dys = [src["dy_by_retrace"][r] for r in range(lo, hi)
                   if r in src["dy_by_retrace"]]
            rooms = sorted({src["room_by_retrace"][r] for r in range(lo, hi)
                            if r in src["room_by_retrace"]})
            ys = [src["pos_by_retrace"][r][1] for r in range(lo, hi)
                  if r in src["pos_by_retrace"]]
            print(f"    TERRAIN {label:<20} room(s) {rooms} "
                  f"height {min(ys):.2f}..{max(ys):.2f} (span {max(ys) - min(ys):.2f}) "
                  f"largest step up/down {max(dys):+.3f}/{min(dys):+.3f} "
                  f"mean |dy| {statistics.fmean([abs(d) for d in dys]):.4f}")
        print(f"    all figures below are the BODY's HORIZONTAL (XZ) "
              f"displacement - the player's ground position, not the eye")
        for label, src in ((arm, a), (ref, b)):
            eh = [src["eh_by_retrace"][r] for r in range(lo, hi)
                  if r in src["eh_by_retrace"]]
            bh = [src["h_by_retrace"][r] for r in range(lo, hi)
                  if r in src["h_by_retrace"]]
            print(f"    EYE vs BODY {label:<16} eye XZ mean "
                  f"{statistics.fmean(eh):7.3f}  body XZ mean "
                  f"{statistics.fmean(bh):7.3f}  difference "
                  f"{statistics.fmean(eh) - statistics.fmean(bh):+.3f}")
        print(f"    baseline (the {len(base_ticks)} shared run-up tick(s) "
              f"before the switch, retraces {switch - base_n}..{switch - 2}): "
              f"{baseline:7.3f} units/tick")
        print(f"    {arm:<20} dip to {dip:7.3f} at retrace {dip_r} "
              f"(switch{dip_r - switch:+d}): {dip - baseline:+.3f} units/tick "
              f"({100.0 * (dip - baseline) / baseline:+.2f}%)")
        print(f"    {arm:<20} window mean {ma:7.3f}  median "
              f"{statistics.median(wa):7.3f}  range {min(wa):7.3f}-{max(wa):7.3f}"
              f"  vs baseline {ma - baseline:+.3f}  end "
              f"{pa[0]:.1f} {pa[1]:.1f} {pa[2]:.1f}")
        print(f"    {ref:<20} window mean {mb:7.3f}  median "
              f"{statistics.median(wb):7.3f}  range {min(wb):7.3f}-{max(wb):7.3f}"
              f"  vs baseline {mb - baseline:+.3f}  end "
              f"{pb[0]:.1f} {pb[1]:.1f} {pb[2]:.1f}")
        # A sample far below the baseline is the GROUND, not the input, and a
        # collision inside either arm's window makes that window's mean
        # something other than a speed. It fails the arm rather than being
        # noted beside a number that would then be quoted.
        hit = False
        for label, w in ((arm, wa), (ref, wb)):
            if min(w) < floor * baseline:
                print(f"    GEOMETRY IN THE WINDOW: {label} has a sample of "
                      f"{min(w):.3f}, under {floor:.0%} of the baseline "
                      f"{baseline:.3f}. A window mean that contains a collision "
                      f"is not a speed, so no figure is claimed for this arm.")
                hit = True
        if hit:
            ok_all = False
            print(f"    tick by tick from the switch, {arm:<20} "
                  f"{[round(sa[r], 2) for r in range(switch, switch + 16) if r in sa]}")
            print(f"    tick by tick from the switch, {ref:<20} "
                  f"{[round(sb[r], 2) for r in range(switch, switch + 16) if r in sb]}")
            continue
        print(f"    tick by tick from the switch, {arm:<20} "
              f"{[round(sa[r], 2) for r in range(switch, switch + 16) if r in sa]}")
        print(f"    tick by tick from the switch, {ref:<20} "
              f"{[round(sb[r], 2) for r in range(switch, switch + 16) if r in sb]}")
        # The HORIZONTAL series over a longer span than the 3D tick-by-tick
        # lines above. The dip's recovery is slower than its onset, so a
        # sixteen-tick view ends inside it and makes a transient look like a
        # new steady state.
        for label, h in ((arm, ha), (ref, hb)):
            print(f"    body XZ from the switch, {label:<20} "
                  f"{[round(h[r], 2) for r in range(switch, switch + 24) if r in h]}")
        for label, src in ((arm, a), (ref, b)):
            report_seam(label, src, switch)
            report_phys(label, src, switch)
    return ok_all


def report_phys(label: str, src: dict, switch: int) -> None:
    """The movement chain's own quantities around the switch, if measured.

    This is the span between the seam, which sets two scalars, and the ground,
    which is what the step series measures. The displacement a tick produces is
    built from the head position, and the head position is produced by the walk
    animation that the drive and the forward ratio select, multiplied by the
    head amplitude. Printing those four together is what makes it possible to
    say WHICH of them moves when the realized speed dips, instead of inferring
    it from the source.
    """
    phy = src.get("phys_by_retrace") or {}
    rows = [(r, phy[r]) for r in sorted(phy) if phy[r] is not None]
    if not rows:
        return
    fresh = [(r, v) for r, v in rows if v["fresh"]]
    print(f"    PHYS {label:<20} {len(rows)} tick(s) printed, "
          f"{len(fresh)} fresh")
    if not fresh:
        return
    have_cont = any(v["cfactor"] is not None for _, v in fresh)
    if have_cont:
        acted = [(r, v) for r, v in fresh if v["cfactor"] and v["cfactor"] > 1.0]
        print(f"    CONT {label:<20} the continuity rule was reached on "
              f"{sum(1 for _, v in fresh if v['cfactor'] is not None)} tick(s) "
              f"and applied a factor on {len(acted)}"
              + (f", peak {max(v['cfactor'] for _, v in acted):.5f} at retrace "
                 f"{max(acted, key=lambda t: t[1]['cfactor'])[0]}" if acted else ""))
    else:
        print(f"    CONT {label:<20} this build carries no continuity rule")
    for r, v in fresh:
        if switch - 4 <= r <= switch + 19:
            cont = ""
            if v["cfactor"] is not None:
                cont = (f" ctarget {v['ctarget']:7.4f} cbefore "
                        f"{v['cbefore']:7.4f} kcmd {v['ckcmd']:7.5f} "
                        f"kspeed {v['ckspeed']:7.5f} cfactor "
                        f"{v['cfactor']:7.5f}")
            print(f"      retrace {r:<6} drive {v['drive']:6.3f} fwd "
                  f"{v['fwd']:6.3f} side {v['side']:+6.3f} sideterm "
                  f"{v['sideterm']:+7.4f} headx {v['headx']:+7.4f} headz "
                  f"{v['headz']:+7.4f} amp {v['amp']:5.3f} anim {v['anim']}"
                  f"{cont}")


def report_seam(label: str, src: dict, switch: int) -> None:
    """The sprint seam's req, cap and applied factor per tick, if measured.

    Printed only when the run carried SL_SPRINT_DBG, and reported as what it
    is: the seam's own numbers, not a conclusion. The alignment of the probe
    against the fixture is MEASURED here too - the sideways scalar is a direct
    function of the input record, so the retrace at which it first leaves zero
    says where the probe sits relative to the switch, instead of that being
    assumed.
    """
    spr = src.get("sprint_by_retrace") or {}
    rows = [(r, spr[r]) for r in sorted(spr) if spr[r] is not None]
    if not rows:
        return
    fresh = [(r, v) for r, v in rows if v["fresh"]]
    print(f"    SEAM {label:<20} {len(rows)} tick(s) printed, "
          f"{len(fresh)} with the seam running this tick")
    if not fresh:
        print(f"    SEAM {label:<20} the seam never ran: its gates withheld "
              f"it on every tick (a no-Sprint arm looks exactly like this)")
        return
    side_on = next((r for r, v in fresh if abs(v["side"]) > 0.01), None)
    if side_on is not None:
        print(f"    SEAM {label:<20} sideways first nonzero at retrace "
              f"{side_on} (switch {switch}, offset {side_on - switch:+d}): "
              f"this is the probe's measured alignment to the fixture")
    applied = [r for r, v in fresh if v["factor"] > 1.001]
    if applied:
        print(f"    SEAM {label:<20} the scale is applied on "
              f"{len(applied)} tick(s), last at retrace {max(applied)} "
              f"(switch {max(applied) - switch:+d})")
    else:
        print(f"    SEAM {label:<20} the scale is never applied "
              f"(req was never under cap)")
    for r, v in fresh:
        if switch - 4 <= r <= switch + 11:
            print(f"      retrace {r:<6} fwd {v['fwd']:6.3f} side "
                  f"{v['side']:+6.3f} fmax {v['fmax']:6.3f} req {v['req']:6.3f}"
                  f"  cap {v['cap']:6.3f}  factor {v['factor']:6.4f}"
                  f"  boost {v['boost']:5.3f} t60 {v['t60']}")


def teleport_arg(text: str):
    parts = [p.strip() for p in text.split(",")]
    if len(parts) not in (3, 6):
        raise argparse.ArgumentTypeError("expected x,z,theta or x,y,z,theta,verta,room")
    if len(parts) == 3:
        x, z, theta = (float(parts[0]), float(parts[1]), float(parts[2]))
        return (x, 0.0, z, theta, 0.0, -1)
    return (float(parts[0]), float(parts[1]), float(parts[2]),
            float(parts[3]), float(parts[4]), int(parts[5]))


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--exe", default=str(ROOT / "build/win64/sightline.exe"))
    p.add_argument("--out", required=True)
    p.add_argument("--route", action="append", default=[])
    p.add_argument("--hold", type=int, default=300, help="ticks per stretch")
    p.add_argument("--lead", type=int, default=1400,
                   help="ticks held neutral before the calibration pulses; it "
                        "must outlast the intro camera")
    p.add_argument("--tail", type=int, default=60,
                   help="samples at the end of a stretch to average over")
    p.add_argument("--flat", type=int, default=120,
                   help="samples of provably still player required before the "
                        "first scripted input")
    p.add_argument("--threshold", type=float, default=1.0,
                   help="units per sample that count as moving")
    p.add_argument("--teleport", type=teleport_arg, default=None,
                   help="x,z,theta or x,y,z,theta,verta,room - start play at "
                        "this spot through the native teleport fixture")
    p.add_argument("--run-up", type=int, default=120, dest="run_up",
                   help="ticks of running before a paired route's switch")
    p.add_argument("--floor", type=float, default=0.6,
                   help="a window sample under this fraction of the baseline "
                        "is geometry, and fails the arm")
    p.add_argument("--settle", type=int, default=10,
                   help="ticks skipped after the switch before comparing")
    p.add_argument("--window", type=int, default=40,
                   help="ticks compared after the settle")
    p.add_argument("--sprint-probe", action="store_true", dest="sprint_probe",
                   help="also print the sprint seam's req, cap and applied "
                        "factor per tick (SL_SPRINT_DBG)")
    p.add_argument("--release-share", default=None, dest="release_share",
                   help="SL_SPRINT_RELEASE for the replay: the share of the "
                        "sprint excess handed back per tick when the player "
                        "lets go. 0 is the behaviour before the rule existed. "
                        "Omitted, the variable is not set at all and the "
                        "binary's own default stands.")
    p.add_argument("--level", type=int, default=33, help="33 is Dam")
    p.add_argument("--seed", type=int, default=1)
    p.add_argument("--json", default=None, dest="json_out",
                   help="also write the per-retrace series to this file, so a "
                        "verdict tool can assert on the same replay instead "
                        "of re-implementing it")
    args = p.parse_args()

    exe = Path(args.exe).resolve()
    if not exe.is_file():
        p.error(f"executable missing: {exe}")
    if not (ROOT / "baserom.u.z64").is_file():
        p.error("local compatible game file is required")
    out = fresh_out(args.out)
    table = routes(args.hold, args.lead, args.run_up)
    wanted = args.route or ["pair-straight", "pair-right", "pair-left",
                            "pair-noshift", "pair-walk-straight",
                            "pair-walk-right"]
    bad = [r for r in wanted if r not in table]
    if bad:
        p.error(f"unknown route(s) {bad}; known: {list(table)}")

    print(f"exe {exe}\nevidence {out}\nlevel {args.level} seed {args.seed} "
          f"hold {args.hold} lead {args.lead} tail {args.tail} "
          f"flat {args.flat} threshold {args.threshold} "
          f"teleport {args.teleport}")
    write_invocation(out, args, exe)
    results = {}
    for name in wanted:
        segs = table[name]
        case = out / name
        ticks, spans = write_stream(case, segs)
        write_fixture_record(case, segs, spans)
        text = replay(exe, case, ticks, args)
        results[name] = report(name, spans, Series(text), args)
    paired_ok = True
    if any(name.startswith("pair-") for name in wanted):
        switch = args.lead + PULSES * (PULSE + GAP) + args.run_up
        paired_ok = compare_pairs(results, switch, args.settle, args.window,
                                  args.floor, args.run_up)
    if args.json_out:
        # THE SAME REPLAY, machine readable. A verdict tool reads this rather
        # than parsing the printed report or driving its own replay, so the
        # numbers it judges are the numbers in the evidence folder beside it.
        dump = {"exe": str(exe), "exe_sha256": sha256_file(exe),
                "evidence": str(out),
                "switch": args.lead + PULSES * (PULSE + GAP) + args.run_up,
                "routes": {}}
        for name, r in results.items():
            if not r.get("ok"):
                dump["routes"][name] = {"ok": False, "why": r.get("why")}
                continue
            phys = r.get("phys_by_retrace") or {}
            srel = r.get("srel_by_retrace") or {}
            dump["routes"][name] = {
                "ok": True,
                "h": {str(k): v for k, v in r["h_by_retrace"].items()},
                "room": {str(k): v for k, v in r["room_by_retrace"].items()},
                "dy": {str(k): v for k, v in r["dy_by_retrace"].items()},
                "cfactor": {str(k): (v["cfactor"] if v else None)
                            for k, v in phys.items()},
                # The release rule's hand-back, per retrace. THE PROBE IS
                # STICKY by design - it prints the LAST record on every frame,
                # so a reader of `handed` alone sees a 1 on every tick after
                # the first hand-back and would count hundreds where one
                # happened. `fresh` is the field that separates them: it is 1
                # only on a frame whose record is new. `factor` is the scale
                # the seam published for that record, which is what says
                # whether the shadow was being fed. A build without the rule
                # contributes empty objects, which is how a verdict tool tells
                # "the rule is absent" from "the rule stood aside".
                "handed": {str(k): (v["handed"] if v else None)
                           for k, v in srel.items()},
                "fresh": {str(k): (v["fresh"] if v else None)
                          for k, v in srel.items()},
                "factor": {str(k): (v["factor"] if v else None)
                           for k, v in srel.items()},
                "railed": {str(k): (v["railed"] if v else None)
                           for k, v in srel.items()},
                "rails": max([v["rails"] for v in srel.values() if v]
                             or [0]),
            }
        jp = Path(args.json_out)
        jp.parent.mkdir(parents=True, exist_ok=True)
        jp.write_text(json.dumps(dump, indent=1, sort_keys=True),
                      encoding="utf-8", newline="\n")
        print(f"series written to {jp}")
    blocked = [r["name"] for r in results.values() if not r.get("ok")]
    print(f"\nevidence: {out}")
    if blocked:
        print(f"BLOCKED route(s): {blocked}")
    return 0 if paired_ok and not blocked else 1


if __name__ == "__main__":
    sys.exit(main())
