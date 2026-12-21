"""The paired-comparison gate in measure-move-routes.py, on synthetic series.

WHY THIS EXISTS, and why it runs no game. compare_pairs is the gate that
decides whether a measured pair of routes may produce a figure at all. Its two
load-bearing rules are:

  1. the two arms must be IDENTICAL over the run-up they share, and
  2. the first tick at which they differ must be EXACTLY switch-1 - the
     one-record look-ahead the frame-boundary publish produces.

Rule 2 was written as `first_diff < switch - 1`, which only rejects the EARLY
case. A first difference at the switch itself, or ten ticks after it, passed -
and a late first difference means the switched record did not take effect when
the clock says it did, so the comparison window is offset from the change
being measured and the figures are not about the switch. That is a silent
wrong answer, the exact failure mode this project keeps paying for.

A real replay cannot produce that offset on demand, so it cannot test the
gate. Synthetic series can: the arms here are plain dictionaries with a chosen
first difference, so each rule is exercised directly, in a second, with no
executable, no ROM and no evidence folder. The positive case is kept beside the
negatives so a gate that rejects everything fails too.
"""

from __future__ import annotations

import contextlib
import importlib.util
import io
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]
TOOL = ROOT / "tools" / "windows" / "measure-move-routes.py"

SWITCH = 630          # lead 250 + 3 x (40 + 60) + run-up 80
RUN_UP = 80
SETTLE = 0
WINDOW = 30
FLOOR = 0.6
FIRST = 400           # first retrace present in the synthetic series
LAST = 700            # last retrace present


def load():
    spec = importlib.util.spec_from_file_location("mmr", TOOL)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


class Checks:
    def __init__(self) -> None:
        self.passed = self.failed = 0

    def ok(self, what: str, cond: bool, detail: str = "") -> None:
        if cond:
            self.passed += 1
            print(f"  ok   {what}")
        else:
            self.failed += 1
            print(f"  FAIL {what}" + (f"\n         {detail}" if detail else ""))


def arm(name: str, first_diff: int | None, before: float = 11.6,
        after: float = 11.0) -> dict:
    """One synthetic arm: `before` units a tick, then `after` from first_diff.

    first_diff None is the reference arm, which never changes. Every series
    compare_pairs reads is provided, keyed by retrace, over FIRST..LAST.
    """
    h, dy, room, pos, eye = {}, {}, {}, {}, {}
    for r in range(FIRST, LAST + 1):
        v = after if (first_diff is not None and r >= first_diff) else before
        h[r] = v
        dy[r] = 0.01
        room[r] = 135
        pos[r] = (20000.0 - v * r, 60.0, 16900.0)
        eye[r] = v
    return {"name": name, "ok": True, "by_retrace": dict(h),
            "h_by_retrace": h, "eh_by_retrace": eye, "dy_by_retrace": dy,
            "room_by_retrace": room, "pos_by_retrace": pos,
            "sprint_by_retrace": {}}


def run_gate(mod, first_diff: int | None, run_up: int = RUN_UP):
    """compare_pairs over one pair, with its printed output captured."""
    results = {"pair-right": arm("pair-right", first_diff),
               "pair-straight": arm("pair-straight", None)}
    buf = io.StringIO()
    with contextlib.redirect_stdout(buf):
        ok = mod.compare_pairs(results, SWITCH, SETTLE, WINDOW, FLOOR, run_up)
    return ok, buf.getvalue()


def main() -> int:
    mod = load()
    ck = Checks()

    print("== the positive case: the first difference is exactly switch-1 ==")
    ok, text = run_gate(mod, SWITCH - 1)
    ck.ok("the gate accepts it", ok is True, text)
    ck.ok("it is not reported as broken", "PAIRING BROKEN" not in text, text)
    ck.ok("the first differing tick is reported at offset -1",
          f"(switch {SWITCH}, offset -1)" in text, text)
    ck.ok("a figure is produced", "window mean" in text, text)

    print("\n== the negative cases: any other offset is rejected ==")
    # +0 is the one the old condition let through: the arms differ first AT
    # the switch, which means the look-ahead did not happen and the window is
    # one tick out from the change.
    for offset in (0, 1, 5, 20):
        ok, text = run_gate(mod, SWITCH + offset)
        ck.ok(f"an offset of {offset:+d} is rejected", ok is False, text)
        ck.ok(f"an offset of {offset:+d} says why",
              "PAIRING BROKEN" in text and f"exactly {SWITCH - 1}" in text,
              text)
        ck.ok(f"an offset of {offset:+d} claims no figure",
              "window mean" not in text, text)
    # Earlier than switch-1 was always rejected; it must stay rejected.
    for offset in (-2, -30):
        ok, text = run_gate(mod, SWITCH + offset)
        ck.ok(f"an offset of {offset:+d} is rejected", ok is False, text)
        ck.ok(f"an offset of {offset:+d} claims no figure",
              "window mean" not in text, text)
    # No difference at all is not a pairing either: the arms would be the same
    # run, so there is nothing to compare.
    ok, text = run_gate(mod, None)
    ck.ok("two identical arms are rejected", ok is False, text)

    print("\n== the identity window and the baseline follow the run-up ==")
    # Both used to be constants (120 and 40 ticks) regardless of the run-up,
    # so a shorter run-up reached back into the neutral lead before it, where
    # the arms are identical and standing still.
    ok, text = run_gate(mod, SWITCH - 1, run_up=RUN_UP)
    ck.ok("the run-up window is the ticks spent running (80 -> 79)",
          f"retraces {SWITCH - RUN_UP}..{SWITCH - 2} ({RUN_UP - 1} tick(s)"
          in text, text)
    ck.ok("79 shared ticks are compared", "79 shared tick(s) compared" in text,
          text)
    ok2, text2 = run_gate(mod, SWITCH - 1, run_up=20)
    ck.ok("a 20-tick run-up compares 19 ticks, not 119",
          ok2 is True and "19 shared tick(s) compared" in text2, text2)
    # The baseline is the run-up ticks STRICTLY BEFORE the look-ahead tick, so
    # a 20-tick run-up gives 18 of them (610..628 running, 629 is the
    # look-ahead) - and, the point of the check, none from before 610.
    ck.ok("a 20-tick run-up takes the baseline from 18 ticks inside the run-up",
          "18 shared run-up tick(s) before the switch, retraces 611..628"
          in text2, text2)
    ck.ok("an 80-tick run-up takes the baseline from 39 ticks",
          "39 shared run-up tick(s)" in text, text)
    ok3, text3 = run_gate(mod, SWITCH - 1, run_up=120)
    ck.ok("a 120-tick run-up reaches back 119 ticks",
          ok3 is True and f"retraces {SWITCH - 120}..{SWITCH - 2}" in text3,
          text3)

    print(f"\nmove-route gate: {ck.passed + ck.failed} check(s), "
          f"{ck.failed} failed")
    return 1 if ck.failed else 0


if __name__ == "__main__":
    sys.exit(main())
