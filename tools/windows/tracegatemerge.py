"""Combine a trace-gate report with targeted rerun reports into one verdict.

The gate (tools/windows/trace-verify-wsl.ps1) writes one report.json per run
and passes only when every selected trace is IDENTICAL. A capture that hits
the run's per-trace cap is TIMEOUT - a failure - even when it was still
progressing, and the fix is a targeted rerun with a longer cap into a fresh
output folder. The script cannot merge two runs, so this does: it reads the
original report and the rerun reports, replaces each TIMEOUT row with an
IDENTICAL row for the same level from a rerun of the same provenance, and
states the verdict.

READ ONLY. Nothing is written; the verdict goes to stdout.

EVERY REPORT IS VALIDATED FIRST against the shape the gate writes: the run's
identity (a 40-character HEAD, a positive schema, an absolute core path and its
40-character SHA-1, host or container, a distro), a positive `selected` equal
to the row count, a consistent finished/result pair, one of the gate's own
statuses per row, and - for every row that reached a capture - the full
baseline and emulator provenance the gate had checked against the run's core.
A field that is absent is never treated as matching, including when both
reports lack it.

WHAT IT NEVER TURNS INTO A PASS:
  - a READY row (never processed), or an unfinished original run: INCOMPLETE;
  - any status other than IDENTICAL that no valid replacement covers: FAIL;
  - a replacement for a row that was not TIMEOUT, for a level the original did
    not select, or for a level two rerun rows both claim: the input is
    REJECTED, because accepting any of them would rewrite a result that was not
    a timeout or pick between two answers;
  - a rerun whose run identity (HEAD, state schema, libretro core and its
    SHA-1, execution environment, distro) or whose row identity (baseline
    path, baseline ROM and EEPROM SHA-1, EEPROM use, emulator fingerprint and
    its core / SHA-1 / environment fields) differs from the original:
    REJECTED, because an IDENTICAL result from different provenance answers a
    different question;
  - an unfinished rerun, or a rerun row that is not IDENTICAL: an unfinished
    rerun is REJECTED (it may still be writing); a finished rerun whose row is
    TIMEOUT, DIVERGED or anything else replaces nothing, and the case stays
    failed with that rerun's status named.

Exit codes: 0 PASS; 1 FAIL or INCOMPLETE; 2 an input was unreadable,
malformed or rejected.

usage: tracegatemerge.py <original report.json> [<rerun report.json> ...]
"""
import json
import re
import sys

RUN_IDENTITY = ("head", "schema", "core", "core_sha1", "env", "distro")
ROW_IDENTITY = ("baseline", "baseline_rom_sha1", "baseline_eeprom_sha1", "eeprom_used",
                "fingerprint", "fp_core", "fp_sha1", "fp_env")
GATE_TOOL = "tools/windows/trace-verify-wsl.ps1"

# Every status trace-verify-wsl.ps1 writes (PENDING and CHECKED during its
# identity pass, IDENTITY / MISSING from it, READY, SKIPPED_BUDGET, and the
# outcomes of a capture and its diff). Anything else is not its report.
STATUSES = {"PENDING", "CHECKED", "IDENTITY", "MISSING", "READY", "SKIPPED_BUDGET",
            "IDENTICAL", "TIMEOUT", "DIVERGED", "NOT_COMPARABLE", "CAPTURE_FAILED", "DIFF_FAILED"}
# A row with one of these statuses passed the gate's identity pass and reached
# a capture, so the gate had set every provenance field and checked it against
# the run's core; such a row is validated in full.
CAPTURED = {"IDENTICAL", "TIMEOUT", "DIVERGED", "NOT_COMPARABLE", "CAPTURE_FAILED", "DIFF_FAILED"}
SHA40 = re.compile(r"^[0-9a-f]{40}$")
LEVEL = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._-]*$")
# The gate's own fingerprint test (trace-verify-wsl.ps1, the row identity pass).
FINGERPRINT = re.compile(r"^libretro core=(\S+) sha1=([0-9a-f]{12}) sampling=retro_run env=(\S+)$")
ENVS = {"host", "container"}
MISSING_FIELD = object()


class Rejected(Exception):
    pass


def is_int(v):
    return isinstance(v, int) and not isinstance(v, bool)


def nonempty_str(v):
    return isinstance(v, str) and v.strip() != ""


def check_run(path, rep):
    """The run-level fields, as trace-verify-wsl.ps1 writes them once its
    distro probe and core hash have run. A report saved before then (an early
    Stop-Run) has empty identity and is refused: it proves nothing."""
    bad = []
    if not (isinstance(rep.get("head"), str) and SHA40.match(rep["head"])):
        bad.append("head is not a 40-character commit SHA-1")
    if not (is_int(rep.get("schema")) and rep["schema"] > 0):
        bad.append("schema is not a positive integer")
    if not (nonempty_str(rep.get("core")) and rep["core"].startswith("/")):
        bad.append("core is not an absolute distro path")
    if not (isinstance(rep.get("core_sha1"), str) and SHA40.match(rep["core_sha1"])):
        bad.append("core_sha1 is not a 40-character SHA-1")
    if rep.get("env") not in ENVS:
        bad.append("env is not host or container")
    if not nonempty_str(rep.get("distro")):
        bad.append("distro is empty")
    sel = rep.get("selected")
    if not (is_int(sel) and sel > 0):
        bad.append("selected is not a positive integer")
    elif sel != len(rep["traces"]):
        bad.append("selected=%d but %d trace rows" % (sel, len(rep["traces"])))
    fin = rep.get("finished", MISSING_FIELD)
    if fin is MISSING_FIELD or not (fin is None or nonempty_str(fin)):
        bad.append("finished is neither null nor a timestamp")
    res = rep.get("result")
    if res not in ("INCOMPLETE", "PASS", "FAIL"):
        bad.append("result is not INCOMPLETE, PASS or FAIL")
    elif fin not in (None, MISSING_FIELD) and res == "INCOMPLETE":
        bad.append("finished is set but result is INCOMPLETE")
    elif res != "INCOMPLETE" and fin in (None, MISSING_FIELD):
        bad.append("result is %s but finished is not set" % res)
    if bad:
        raise Rejected("%s: not a usable gate report - %s" % (path, "; ".join(bad)))


def check_row(path, rep, row):
    """One trace row. Every row needs a plain level, a gate status and the
    baseline path the gate derives from the level. A row that reached a capture
    must also carry the provenance the gate had checked: the baseline's ROM and
    EEPROM identity, the emulator fingerprint and its three parts, and the
    gate's own comparison of those parts with this run's core and environment,
    plus the exit codes its status implies."""
    lvl = row["level"]
    bad = []
    if not LEVEL.match(lvl):
        bad.append("level is not a plain trace name")
    if row["status"] not in STATUSES:
        bad.append("status %r is not one the gate writes" % row["status"])
    if row.get("baseline") != "tools/trace/traces/%s.sltrace" % lvl:
        bad.append("baseline is not tools/trace/traces/%s.sltrace" % lvl)
    if row["status"] in CAPTURED:
        if not (isinstance(row.get("baseline_rom_sha1"), str) and SHA40.match(row["baseline_rom_sha1"])):
            bad.append("baseline_rom_sha1 is not a 40-character SHA-1")
        eep = row.get("baseline_eeprom_sha1", MISSING_FIELD)
        if not (isinstance(eep, str) and (eep == "" or SHA40.match(eep))):
            bad.append("baseline_eeprom_sha1 is neither empty nor a 40-character SHA-1")
        used = row.get("eeprom_used", MISSING_FIELD)
        if not isinstance(used, bool):
            bad.append("eeprom_used is not true or false")
        elif isinstance(eep, str) and eep != "" and not used:
            bad.append("the baseline names a save but eeprom_used is false")
        fp = row.get("fingerprint")
        m = FINGERPRINT.match(fp) if isinstance(fp, str) else None
        if m is None:
            bad.append("fingerprint is not a libretro fingerprint")
        else:
            if (row.get("fp_core"), row.get("fp_sha1"), row.get("fp_env")) != m.groups():
                bad.append("fp_core / fp_sha1 / fp_env do not match the fingerprint")
            core = rep.get("core")
            if isinstance(core, str) and m.group(1) != core.rsplit("/", 1)[-1]:
                bad.append("the fingerprint's core is not the run's core")
            if isinstance(rep.get("core_sha1"), str) and not rep["core_sha1"].startswith(m.group(2)):
                bad.append("the run's core SHA-1 does not start with the fingerprint's")
            if m.group(3) != rep.get("env"):
                bad.append("the fingerprint's environment is not the run's")
        if row["status"] == "IDENTICAL":
            if not (is_int(row.get("capture_exit")) and row["capture_exit"] == 0
                    and is_int(row.get("diff_exit")) and row["diff_exit"] == 0):
                bad.append("IDENTICAL without capture_exit 0 and diff_exit 0")
        elif row["status"] == "TIMEOUT":
            if not (is_int(row.get("capture_exit")) and row["capture_exit"] in (124, 137, -1)
                    and row.get("diff_exit", MISSING_FIELD) is None):
                bad.append("TIMEOUT without capture_exit 124/137/-1 and no diff")
    if bad:
        raise Rejected("%s: trace row %s - %s" % (path, lvl, "; ".join(bad)))


def load(path):
    """A report as a dict, read UTF-8 with or without a BOM. The gate rewrites
    the whole file after every case, so a read can catch it part-written; that
    is reported as such rather than as a gate result."""
    try:
        with open(path, "rb") as f:
            raw = f.read()
    except OSError as e:
        raise Rejected("%s: cannot be read (%s)" % (path, e))
    try:
        text = raw.decode("utf-8-sig")
    except UnicodeDecodeError as e:
        raise Rejected("%s: not UTF-8 (%s)" % (path, e))
    if not text.strip():
        raise Rejected("%s: empty - the gate may be rewriting it; read it again" % path)
    try:
        rep = json.loads(text)
    except ValueError as e:
        raise Rejected("%s: incomplete or malformed JSON (%s) - if the gate is still "
                       "running it may have been read mid-write; read it again" % (path, e))
    if not isinstance(rep, dict) or not isinstance(rep.get("traces"), list):
        raise Rejected("%s: not a trace-gate report (no 'traces' list)" % path)
    if rep.get("tool") != GATE_TOOL:
        raise Rejected("%s: written by %r, not %s" % (path, rep.get("tool"), GATE_TOOL))
    levels = []
    for i, row in enumerate(rep["traces"]):
        if not isinstance(row, dict) or not isinstance(row.get("level"), str) \
                or not isinstance(row.get("status"), str):
            raise Rejected("%s: trace row %d has no level or status" % (path, i))
        levels.append(row["level"])
    dup = sorted({l for l in levels if levels.count(l) > 1})
    if dup:
        raise Rejected("%s: level(s) listed more than once: %s" % (path, ", ".join(dup)))
    check_run(path, rep)
    for row in rep["traces"]:
        check_row(path, rep, row)
    if rep["result"] == "PASS" and any(r["status"] != "IDENTICAL" for r in rep["traces"]):
        raise Rejected("%s: result is PASS but not every row is IDENTICAL" % path)
    return rep


def mismatch(fields, a, b):
    """Fields that differ. A field absent from EITHER side is a difference:
    two reports that both lack it have not shown the same provenance, they have
    shown none."""
    out = []
    for k in fields:
        va, vb = a.get(k, MISSING_FIELD), b.get(k, MISSING_FIELD)
        if va is MISSING_FIELD or vb is MISSING_FIELD:
            out.append("%s (missing in %s)" % (k, "both" if va is vb else
                                                "the original" if va is MISSING_FIELD else "the rerun"))
        elif va != vb:
            out.append("%s (%r vs %r)" % (k, va, vb))
    return out


def merge(orig_path, rerun_paths):
    orig = load(orig_path)
    rows = {r["level"]: r for r in orig["traces"]}
    order = [r["level"] for r in orig["traces"]]
    final = {l: (rows[l]["status"], None) for l in order}   # level -> (status, source)
    claimed = {}
    notes = []

    for path in rerun_paths:
        rr = load(path)
        bad = mismatch(RUN_IDENTITY, orig, rr)
        if bad:
            raise Rejected("%s: run identity differs from the original: %s" % (path, "; ".join(bad)))
        if not rr.get("finished"):
            raise Rejected("%s: the rerun has not finished (result %r) - it may still be "
                           "writing" % (path, rr.get("result")))
        for row in rr["traces"]:
            lvl = row["level"]
            if lvl not in rows:
                raise Rejected("%s: level %s is not in the original run" % (path, lvl))
            if rows[lvl]["status"] != "TIMEOUT":
                raise Rejected("%s: level %s was %s in the original run; only a TIMEOUT "
                               "may be replaced" % (path, lvl, rows[lvl]["status"]))
            if lvl in claimed:
                raise Rejected("%s: level %s is also in %s - two reruns for one case are "
                               "ambiguous" % (path, lvl, claimed[lvl]))
            claimed[lvl] = path
            if row["status"] not in CAPTURED:
                # Stopped before a capture (identity, missing input, budget):
                # there is no result to compare and nothing to replace with.
                final[lvl] = (row["status"], path)
                notes.append("  rerun    %-28s TIMEOUT -> %s (never captured; not a replacement)  from %s"
                             % (lvl, row["status"], path))
                continue
            bad = mismatch(ROW_IDENTITY, rows[lvl], row)
            if bad:
                raise Rejected("%s: level %s provenance differs from the original: %s"
                               % (path, lvl, "; ".join(bad)))
            if row["status"] == "IDENTICAL":
                final[lvl] = ("IDENTICAL", path)
                notes.append("  replaced %-28s TIMEOUT -> IDENTICAL  (%s s)  from %s"
                             % (lvl, row.get("seconds"), path))
            else:
                final[lvl] = (row["status"], path)
                notes.append("  rerun    %-28s TIMEOUT -> %s (not a replacement)  from %s"
                             % (lvl, row["status"], path))
    return orig, order, rows, final, notes


def count(statuses):
    out = {}
    for s in statuses:
        out[s] = out.get(s, 0) + 1
    return ", ".join("%s %d" % kv for kv in sorted(out.items()))


def main(argv):
    if len(argv) < 2:
        print(__doc__.strip().splitlines()[-1])
        return 2
    try:
        orig, order, rows, final, notes = merge(argv[1], argv[2:])
    except Rejected as e:
        print("REJECTED: %s" % e)
        return 2
    print("original: %s" % argv[1])
    print("  head %s  schema %s  core %s (%s)  env %s  distro %s"
          % (orig.get("head"), orig.get("schema"), orig.get("core"),
             str(orig.get("core_sha1"))[:12], orig.get("env"), orig.get("distro")))
    print("  run result %s, finished %s, %d selected" % (orig.get("result"), orig.get("finished"), len(order)))
    print("  before: %s" % count(rows[l]["status"] for l in order))
    for n in notes:
        print(n)
    after = [final[l][0] for l in order]
    print("  after:  %s" % count(after))
    failing = [(l, final[l][0]) for l in order if final[l][0] != "IDENTICAL"]
    unfinished = not orig.get("finished")
    if not failing and not unfinished:
        print("VERDICT: PASS - all %d selected traces IDENTICAL" % len(order))
        return 0
    if unfinished or any(s == "READY" for _, s in failing):
        verdict = "INCOMPLETE"
        why = "the original run has not finished" if unfinished else "unprocessed READY rows remain"
    else:
        verdict, why = "FAIL", "not every selected trace is IDENTICAL"
    print("VERDICT: %s - %s; %d of %d not IDENTICAL" % (verdict, why, len(failing), len(order)))
    for l, s in failing[:40]:
        print("  %-28s %s" % (l, s))
    if len(failing) > 40:
        print("  ... %d more" % (len(failing) - 40))
    return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
