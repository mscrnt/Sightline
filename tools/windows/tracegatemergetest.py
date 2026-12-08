"""Fixture tests for tools/windows/tracegatemerge.py.

Each case writes small reports in the shape tools/windows/trace-verify-wsl.ps1
writes (UTF-8 with a BOM, as its Set-Content -Encoding UTF8 produces; the
run's identity once its probe and core hash have run; per-row provenance and
exit codes as each status leaves them), runs the merge tool as a child
process, and checks its exit code and the line that states why. The tool must
write nothing, which is checked by listing the work directory before and after
every run.

usage: tracegatemergetest.py <new or empty work directory>
                             [--real <report.json>] [--repro <file.json> ...]
  --real   also run the tool against a live report, read only, and print the
           verdict (no expectation: an unfinished gate is INCOMPLETE)
  --repro  also run the tool on each named report, which must be REJECTED
Exit 0 when every case passes.
"""
import copy
import hashlib
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, "tracegatemerge.py")

HEAD = "b3018377095f94cc90ebee877fe33478cf270a24"
CORE_SHA1 = "ae85301abbd4f1bdf926edc8cd7faff638803afa"
EEPROM = "1cb1c52be15f6fdae88d91403766d26c17799a9c"
FP = "libretro core=parallel_n64_libretro.so sha1=ae85301abbd4 sampling=retro_run env=host"

FAILS = 0


def check(what, ok, detail=""):
    global FAILS
    print("%s  %s%s" % ("ok  " if ok else "FAIL", what, ("  [" + detail + "]") if detail else ""))
    if not ok:
        FAILS += 1


def row(level, status, **kw):
    exits = {"IDENTICAL": (0, 0), "TIMEOUT": (124, None), "DIVERGED": (0, 1),
             "NOT_COMPARABLE": (0, 2), "CAPTURE_FAILED": (1, None), "DIFF_FAILED": (0, 3)}
    cap, dif = exits.get(status, (None, None))
    r = {
        "level": level, "status": status,
        "baseline": "tools/trace/traces/%s.sltrace" % level,
        "baseline_rom_sha1": hashlib.sha1(level.encode()).hexdigest(),
        "baseline_eeprom_sha1": EEPROM, "eeprom_used": True,
        "fingerprint": FP, "fp_core": "parallel_n64_libretro.so", "fp_sha1": "ae85301abbd4",
        "fp_env": "host", "capture": "C:\\x\\%s.sltrace" % level, "capture_exit": cap,
        "diff_exit": dif, "map": "/m/%s.map" % level, "rom": "/m/%s.z64" % level,
        "reason": "", "seconds": 10.0,
    }
    r.update(kw)
    return r


def report(rows, finished=True, **kw):
    if finished:
        result = "PASS" if all(r["status"] == "IDENTICAL" for r in rows) else "FAIL"
    else:
        result = "INCOMPLETE"
    rep = {
        "tool": "tools/windows/trace-verify-wsl.ps1", "head": HEAD, "schema": 13,
        "core": "/home/u/.config/retroarch/cores/parallel_n64_libretro.so",
        "core_sha1": CORE_SHA1, "env": "host", "distro": "Ubuntu", "display": ":0",
        "xvfb": False, "timeout_sec": 300, "archive_root": "/mnt/projects/sightline",
        "python": "/p/python3", "repo": "D:\\r", "started": "2026-12-03T00:00:00",
        "finished": "2026-12-03T02:00:00" if finished else None,
        "result": result, "selected": len(rows), "traces": rows,
    }
    rep.update(kw)
    return rep


def write(work, name, rep, bom=True, raw=None):
    p = os.path.join(work, name)
    data = raw if raw is not None else json.dumps(rep, indent=1).encode("utf-8")
    with open(p, "wb") as f:
        f.write((b"\xef\xbb\xbf" if bom else b"") + data)
    return p


def run(work, args):
    before = sorted(os.listdir(work))
    p = subprocess.run([sys.executable, "-I", "-B", TOOL] + args, capture_output=True, text=True)
    after = sorted(os.listdir(work))
    return p.returncode, p.stdout + p.stderr, before == after


def case(work, what, args, want_code, want_text):
    code, out, clean = run(work, args)
    ok = code == want_code and want_text in out and clean
    check(what, ok, "exit %d, wrote nothing: %s%s" % (code, clean, "" if ok else "\n" + out))


def without(d, *keys):
    d = copy.deepcopy(d)
    for k in keys:
        d.pop(k, None)
    return d


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    work = os.path.abspath(sys.argv[1])
    if os.path.exists(work) and os.listdir(work):
        print("work directory must be new or empty: %s" % work)
        return 2
    os.makedirs(work, exist_ok=True)

    base = [row("archives", "IDENTICAL"), row("aztec", "IDENTICAL"),
            row("aztec-sweep-007agent", "TIMEOUT", seconds=300.2),
            row("caverns-sweep-007agent", "TIMEOUT", seconds=300.2)]
    full_pass = [row("archives", "IDENTICAL"), row("aztec", "IDENTICAL")]

    o_pass = write(work, "o-pass.json", report(full_pass))
    o_pass_nobom = write(work, "o-pass-nobom.json", report(full_pass), bom=False)
    o_to = write(work, "o-timeouts.json", report(base))
    rr_both = write(work, "rr-both.json", report([row("aztec-sweep-007agent", "IDENTICAL", seconds=304.1),
                                                   row("caverns-sweep-007agent", "IDENTICAL", seconds=323.0)],
                                                  timeout_sec=900))
    rr_az = write(work, "rr-aztec.json", report([row("aztec-sweep-007agent", "IDENTICAL")], timeout_sec=900))
    rr_cv = write(work, "rr-caverns.json", report([row("caverns-sweep-007agent", "IDENTICAL")], timeout_sec=900))

    print("== pass and replacement")
    case(work, "complete pass: every row IDENTICAL, run finished -> PASS, exit 0",
         [o_pass], 0, "VERDICT: PASS")
    case(work, "the same without a BOM is read too", [o_pass_nobom], 0, "VERDICT: PASS")
    big = [row("lvl%03d" % i, "IDENTICAL") for i in range(124)]
    case(work, "a 124-row report of IDENTICAL rows -> PASS",
         [write(work, "o-124.json", report(big))], 0, "all 124 selected traces IDENTICAL")
    case(work, "two TIMEOUTs, no rerun -> FAIL, exit 1", [o_to], 1, "VERDICT: FAIL")
    case(work, "both TIMEOUTs replaced by one rerun's IDENTICAL rows -> PASS",
         [o_to, rr_both], 0, "VERDICT: PASS")
    case(work, "... the replacement names its source report",
         [o_to, rr_both], 0, "replaced aztec-sweep-007agent")
    case(work, "both replaced from two separate reruns -> PASS", [o_to, rr_az, rr_cv], 0, "VERDICT: PASS")
    case(work, "only one replaced -> FAIL, the other still TIMEOUT", [o_to, rr_az], 1, "caverns-sweep-007agent       TIMEOUT")
    rr_noeep = write(work, "rr-no-eeprom.json", report([row("aztec-sweep-007agent", "IDENTICAL",
                                                            baseline_eeprom_sha1="", eeprom_used=False)]))
    o_noeep = write(work, "o-no-eeprom.json", report([row("aztec", "IDENTICAL"),
                                                      row("aztec-sweep-007agent", "TIMEOUT",
                                                          baseline_eeprom_sha1="", eeprom_used=False)]))
    case(work, "a trace with no save (empty EEPROM SHA-1, eeprom_used false) replaces normally",
         [o_noeep, rr_noeep], 0, "VERDICT: PASS")

    print("== never a pass")
    o_ready = write(work, "o-ready.json", report(full_pass + [row("bunker1", "READY")], finished=False))
    case(work, "an unfinished run with READY rows -> INCOMPLETE, exit 1", [o_ready], 1, "VERDICT: INCOMPLETE")
    o_ready_fin = write(work, "o-ready-fin.json", report(full_pass + [row("bunker1", "READY")]))
    case(work, "a READY row in a finished report is still INCOMPLETE", [o_ready_fin], 1, "unprocessed READY rows remain")
    o_unfin = write(work, "o-unfinished.json", report(full_pass, finished=False))
    case(work, "every row IDENTICAL but the run unfinished -> INCOMPLETE", [o_unfin], 1, "has not finished")
    o_div = write(work, "o-diverged.json", report(full_pass + [row("dam", "DIVERGED")]))
    case(work, "a DIVERGED row -> FAIL", [o_div], 1, "dam                          DIVERGED")
    rr_to = write(work, "rr-timeout-again.json", report([row("aztec-sweep-007agent", "TIMEOUT"),
                                                          row("caverns-sweep-007agent", "IDENTICAL")]))
    case(work, "a rerun that times out again replaces nothing -> FAIL", [o_to, rr_to], 1, "TIMEOUT -> TIMEOUT (not a replacement)")
    rr_div = write(work, "rr-diverged.json", report([row("aztec-sweep-007agent", "DIVERGED"),
                                                      row("caverns-sweep-007agent", "IDENTICAL")]))
    case(work, "a rerun that DIVERGES fails the case, naming the rerun", [o_to, rr_div], 1, "aztec-sweep-007agent         DIVERGED")
    rr_ident = write(work, "rr-identity.json", report([without(row("aztec-sweep-007agent", "IDENTITY"),
                                                               "fp_core", "fp_sha1", "fp_env")]))
    case(work, "a rerun row stopped at identity replaces nothing -> FAIL", [o_to, rr_ident], 1,
         "never captured; not a replacement")

    print("== codex r090 reproductions (exit 2)")
    repro1 = {"tool": "tools/windows/trace-verify-wsl.ps1", "finished": "2026-12-03T02:00:00",
              "result": "PASS", "traces": [{"level": "dam", "status": "IDENTICAL"}]}
    case(work, "a finished PASS report with no run identity, no selected, no row provenance",
         [write(work, "x-missing-identity.json", repro1)], 2, "not a usable gate report")
    repro2 = {"tool": "tools/windows/trace-verify-wsl.ps1", "finished": "2026-12-03T02:00:00",
              "result": "PASS", "selected": 0, "traces": []}
    case(work, "a finished PASS report with selected=0 and no rows",
         [write(work, "x-empty-selected.json", repro2)], 2, "selected is not a positive integer")
    case(work, "selected=0 with no rows, even with full run identity",
         [write(work, "x-empty-full.json", report([], selected=0))], 2, "selected is not a positive integer")
    o_noeepf = report([row("aztec", "IDENTICAL"), without(row("aztec-sweep-007agent", "TIMEOUT"), "baseline_eeprom_sha1")])
    rr_noeepf = report([without(row("aztec-sweep-007agent", "IDENTICAL"), "baseline_eeprom_sha1")])
    case(work, "original and rerun both missing the same row identity field",
         [write(work, "x-o-noeepf.json", o_noeepf), write(work, "x-rr-noeepf.json", rr_noeepf)], 2,
         "baseline_eeprom_sha1 is neither empty nor a 40-character SHA-1")
    o_nofp = report([row("aztec", "IDENTICAL"), without(row("aztec-sweep-007agent", "TIMEOUT"), "fp_core", "fp_sha1", "fp_env")])
    rr_nofp = report([without(row("aztec-sweep-007agent", "IDENTICAL"), "fp_core", "fp_sha1", "fp_env")])
    case(work, "original and rerun both missing the fingerprint parts",
         [write(work, "x-o-nofp.json", o_nofp), write(work, "x-rr-nofp.json", rr_nofp)], 2,
         "fp_core / fp_sha1 / fp_env do not match the fingerprint")
    if "--repro" in sys.argv:
        for p in sys.argv[sys.argv.index("--repro") + 1:]:
            if p.startswith("--"):
                break
            case(work, "codex repro %s is REJECTED" % os.path.basename(p), [p], 2, "REJECTED")

    print("== rejected input (exit 2)")
    rr_head = write(work, "rr-head.json", report([row("aztec-sweep-007agent", "IDENTICAL")], head="d" * 40))
    case(work, "rerun at another HEAD", [o_to, rr_head], 2, "run identity differs from the original: head")
    rr_core = write(work, "rr-core.json", report([row("aztec-sweep-007agent", "IDENTICAL")], core_sha1="0" * 40))
    case(work, "rerun with another core", [o_to, rr_core], 2, "core SHA-1 does not start with the fingerprint's")
    rr_schema = write(work, "rr-schema.json", report([row("aztec-sweep-007agent", "IDENTICAL")], schema=12))
    case(work, "rerun under another state schema", [o_to, rr_schema], 2, "schema")
    rr_env = write(work, "rr-env.json", report([row("aztec-sweep-007agent", "IDENTICAL")], env="container"))
    case(work, "rerun in another environment", [o_to, rr_env], 2, "environment is not the run's")
    rr_base = write(work, "rr-baseline.json", report([row("aztec-sweep-007agent", "IDENTICAL", baseline_rom_sha1="0" * 40)]))
    case(work, "rerun row with a different baseline ROM", [o_to, rr_base], 2, "provenance differs from the original: baseline_rom_sha1")
    rr_fp = write(work, "rr-fp.json", report([row("aztec-sweep-007agent", "IDENTICAL", fp_sha1="111111111111")]))
    case(work, "rerun row whose fingerprint parts disagree", [o_to, rr_fp], 2, "fp_sha1")
    rr_wrong = write(work, "rr-wrong-level.json", report([row("jungle", "IDENTICAL")]))
    case(work, "rerun of a level the original did not select", [o_to, rr_wrong], 2, "level jungle is not in the original run")
    rr_notto = write(work, "rr-not-timeout.json", report([row("aztec", "IDENTICAL")]))
    case(work, "rerun for a row that was not a TIMEOUT", [o_to, rr_notto], 2, "was IDENTICAL in the original run; only a TIMEOUT")
    o_div_to = write(work, "o-diverged-row.json", report([row("dam", "DIVERGED")]))
    rr_dam = write(work, "rr-dam.json", report([row("dam", "IDENTICAL")]))
    case(work, "a DIVERGED row cannot be replaced", [o_div_to, rr_dam], 2, "was DIVERGED in the original run")
    case(work, "the same level in two reruns is ambiguous", [o_to, rr_az, rr_both], 2, "two reruns for one case are ambiguous")
    rr_dup = write(work, "rr-dup.json", report([row("aztec-sweep-007agent", "IDENTICAL"),
                                                row("aztec-sweep-007agent", "IDENTICAL")]))
    case(work, "a level twice in one rerun", [o_to, rr_dup], 2, "listed more than once")
    o_dup = write(work, "o-dup.json", report(full_pass + [row("aztec", "IDENTICAL")]))
    case(work, "a level twice in the original", [o_dup], 2, "listed more than once")
    rr_unfin = write(work, "rr-unfinished.json", report([row("aztec-sweep-007agent", "IDENTICAL")], finished=False))
    case(work, "an unfinished rerun", [o_to, rr_unfin], 2, "has not finished")
    full = json.dumps(report(base)).encode("utf-8")
    case(work, "a report cut mid-write", [write(work, "o-midwrite.json", None, raw=full[: len(full) // 2])],
         2, "incomplete or malformed JSON")
    case(work, "an empty report (caught mid-rewrite)", [write(work, "o-empty.json", None, raw=b"")], 2, "empty")
    case(work, "a top-level JSON array", [write(work, "o-array.json", [1, 2])], 2, "not a trace-gate report")
    case(work, "a report from another tool", [write(work, "o-tool.json", report(full_pass, tool="x"))],
         2, "not tools/windows/trace-verify-wsl.ps1")
    case(work, "selected count disagrees with the rows",
         [write(work, "o-selected.json", report(full_pass, selected=3))], 2, "selected=3 but 2 trace rows")
    case(work, "selected given as a boolean",
         [write(work, "o-selected-bool.json", report([row("aztec", "IDENTICAL")], selected=True))],
         2, "selected is not a positive integer")
    case(work, "schema given as a boolean", [write(work, "o-schema-bool.json", report(full_pass, schema=True))],
         2, "schema is not a positive integer")
    case(work, "a short HEAD", [write(work, "o-head.json", report(full_pass, head="b3018377"))],
         2, "head is not a 40-character commit SHA-1")
    case(work, "an empty core SHA-1 (report saved before the core was hashed)",
         [write(work, "o-nocore.json", report(full_pass, core_sha1=""))], 2, "core_sha1 is not a 40-character SHA-1")
    case(work, "a status the gate never writes",
         [write(work, "o-status.json", report([row("aztec", "PASSED")]))], 2, "is not one the gate writes")
    case(work, "IDENTICAL without a diff exit of 0",
         [write(work, "o-ident-nodiff.json", report([row("aztec", "IDENTICAL", diff_exit=None)]))],
         2, "IDENTICAL without capture_exit 0 and diff_exit 0")
    case(work, "TIMEOUT with a capture exit of 0",
         [write(work, "o-to-exit.json", report([row("aztec", "TIMEOUT", capture_exit=0)]))],
         2, "TIMEOUT without capture_exit 124/137/-1 and no diff")
    case(work, "result PASS beside a non-IDENTICAL row",
         [write(work, "o-pass-lie.json", report(base, result="PASS"))], 2, "result is PASS but not every row is IDENTICAL")
    case(work, "finished set while the result says INCOMPLETE",
         [write(work, "o-fin-inc.json", report(full_pass, result="INCOMPLETE"))], 2, "finished is set but result is INCOMPLETE")
    case(work, "a baseline path that is not the level's",
         [write(work, "o-basepath.json", report([row("aztec", "IDENTICAL", baseline="tools/trace/traces/dam.sltrace")]))],
         2, "baseline is not tools/trace/traces/aztec.sltrace")
    case(work, "a level name with a path in it",
         [write(work, "o-levelpath.json", report([row("../aztec", "IDENTICAL")]))], 2, "level is not a plain trace name")
    case(work, "the fingerprint's core is not the run's core",
         [write(work, "o-corename.json", report(full_pass, core="/x/other_libretro.so"))], 2, "fingerprint's core is not the run's core")
    case(work, "a save named by the baseline but eeprom_used false",
         [write(work, "o-eepused.json", report([row("aztec", "IDENTICAL", eeprom_used=False)]))],
         2, "the baseline names a save but eeprom_used is false")
    case(work, "a missing file", [os.path.join(work, "absent.json")], 2, "cannot be read")
    case(work, "no arguments", [], 2, "usage")

    # The comparison itself, called directly: validation already refuses every
    # report that lacks an identity field, so through the command line this
    # path is unreachable - it is the second line, and it is pinned here so it
    # cannot quietly regress to "absent on both sides = equal".
    print("== the comparison, directly")
    import importlib.util
    spec = importlib.util.spec_from_file_location("tracegatemerge_under_test", TOOL)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    check("a field absent from both reports is a difference",
          mod.mismatch(("fp_sha1",), {}, {}) == ["fp_sha1 (missing in both)"])
    check("a field absent from one report is a difference",
          mod.mismatch(("fp_sha1",), {"fp_sha1": "a"}, {}) == ["fp_sha1 (missing in the rerun)"])
    check("equal present fields are not",
          mod.mismatch(("fp_sha1",), {"fp_sha1": "a"}, {"fp_sha1": "a"}) == [])

    if "--real" in sys.argv:
        real = sys.argv[sys.argv.index("--real") + 1]
        code, out, _ = run(work, [real])
        print("== live report, read only (no expectation)")
        print("\n".join("  " + l for l in out.strip().splitlines()[:8]))
        print("  exit %d" % code)

    print("%d check(s) failed" % FAILS)
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
