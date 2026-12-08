"""Self-test for the chr state blob capture (src/platform/sl_trace_chr.c) and
its reader (tools/windows/chrblob.py). No game, ROM or window: the capture
writer is linked into tools/windows/test-chrblob.c and driven directly.

usage: chrblobtest.py <work directory> [--gcc <path to gcc>] [--ptr 4|8]
The work directory must be new or empty; nothing outside it is written.
--ptr asserts the pointer width the driver was built for, so one run with the
mingw64 gcc (8) and one with the mingw32 gcc (4) cover both Windows targets.
Exit 0 when every check passes.
"""
import argparse
import contextlib
import io
import os
import re
import struct
import subprocess
import sys

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(REPO, "tools", "windows"))
import chrblob  # noqa: E402

FAILS = []


def check(name, ok, detail=""):
    print("%s  %s%s" % ("ok  " if ok else "FAIL", name, (" - " + detail) if (detail and not ok) else ""))
    if not ok:
        FAILS.append(name)


def env_for(out, ticks, chrs):
    e = {k: v for k, v in os.environ.items() if not k.startswith("SL_")}
    if out is not None:
        e["SL_TRACE_CHR_OUT"] = out
    if ticks is not None:
        e["SL_TRACE_CHR_TICKS"] = ticks
    if chrs is not None:
        e["SL_TRACE_CHR"] = chrs
    return e


def run(exe, mode, tmpl, env):
    p = subprocess.run([exe, mode, tmpl], env=env, capture_output=True, text=True)
    return p.returncode, p.stdout, p.stderr


def source_layout():
    """The packing calls of sl_entity_hash, in order, as (kind, expression)."""
    src = open(os.path.join(REPO, "src", "native", "sl_state_reader.c"), encoding="utf-8").read()
    body = src[src.index("static void sl_entity_hash("):]
    body = body[body.index("pk_reset();"):body.index("sl_sha1(sl_blob")]
    calls = re.findall(r"\b(pk8|pk16|pk32|pkf)\((.*?)\);", body)
    return calls


def norm(expr):
    m = re.search(r"(prevpos|fallspeed|lastknowntargetpos)\.f\[(\d)\]", expr)
    if m:
        return "%s.%s" % (m.group(1), "xyz"[int(m.group(2))])
    m = re.search(r"weapons_held\[(\d)\]", expr)
    if m:
        return "weapon_r" if m.group(1) == "0" else "weapon_l"
    m = re.search(r"firecount\[(\d)\]", expr)
    if m:
        return "firecount" + m.group(1)
    for k, v in (("af1", "animframe1"), ("af2", "animframe2"), ("sc", "scale")):
        if expr.strip() == k:
            return v
    m = re.search(r"c->(\w+)", expr)
    return m.group(1) if m else expr.strip()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("work")
    ap.add_argument("--gcc", default=r"C:\msys64\mingw64\bin\gcc.exe")
    ap.add_argument("--ptr", type=int, choices=(4, 8), default=8)
    a = ap.parse_args()
    work = os.path.abspath(a.work)
    os.makedirs(work, exist_ok=True)
    if os.listdir(work):
        print("work directory must be new or empty: %s" % work)
        return 2

    # 1. the reader's table against the packing calls in the source
    calls = source_layout()
    kinds = {"pk8": ("u8",), "pk16": ("u16",), "pk32": ("u32", "s32"), "pkf": ("f32",)}
    ok = len(calls) == len(chrblob.LAYOUT1)
    bad = []
    for (fn, expr), (name, kind) in zip(calls, chrblob.LAYOUT1):
        if kind not in kinds[fn] or norm(expr) != name:
            bad.append("%s(%s) vs %s:%s" % (fn, expr, name, kind))
    check("layout table matches sl_entity_hash packing order (%d calls)" % len(calls),
          ok and not bad, "; ".join(bad[:4]) or "count %d vs %d" % (len(calls), len(chrblob.LAYOUT1)))
    check("layout length is 125 bytes", chrblob.BLOB_LEN == 125, str(chrblob.BLOB_LEN))

    # 2. build the driver against the production writer
    exe = os.path.join(work, "test-chrblob.exe")
    env = dict(os.environ)
    env["PATH"] = os.path.dirname(a.gcc) + os.pathsep + env.get("PATH", "")
    cp = subprocess.run([a.gcc, "-O1", "-Wall", "-Wextra", "-o", exe,
                         os.path.join(REPO, "tools", "windows", "test-chrblob.c"),
                         os.path.join(REPO, "src", "platform", "sl_trace_chr.c")],
                        env=env, capture_output=True, text=True)
    check("driver compiles with the production writer, no diagnostics",
          cp.returncode == 0 and cp.stderr.strip() == "", cp.stderr.strip()[:300])
    if cp.returncode != 0:
        return 1
    os.environ["PATH"] = env["PATH"]

    # template blob with a distinct, exactly representable value per field,
    # including float bit patterns that a lossy reader would not round-trip
    special = {"damage": b"\x80\x00\x00\x00",          # -0.0
               "maxdamage": b"\x7f\xc0\x00\x01",       # NaN with a payload
               "visionrange": b"\x00\x00\x00\x01",     # smallest denormal
               "prevpos.x": b"\x3f\x80\x00\x00"}       # 1.0
    tmpl = bytearray()
    for i, (name, kind) in enumerate(chrblob.LAYOUT1):
        if name in special:
            tmpl += special[name]
        elif kind == "f32":
            tmpl += struct.pack(">f", float(i) + 0.5)
        else:
            w = chrblob.WIDTH[kind]
            tmpl += ((i * 37 + 11) % (256 ** w if w < 4 else 2 ** 31)).to_bytes(w, "big")
    tmpl_path = os.path.join(work, "template.bin")
    open(tmpl_path, "wb").write(bytes(tmpl))

    # 3. disabled: no variable set -> no file, no stderr
    rc, out, err = run(exe, "grid", tmpl_path, env_for(None, None, None))
    check("driver is the %d-bit build asked for" % (a.ptr * 8), ("ptr %d" % a.ptr) in out, out)
    check("disabled mode: nothing wanted, nothing written, silent",
          rc == 0 and "wanted 0" in out and err.strip() == "" and len(os.listdir(work)) == 2,
          "%s %r %r" % (rc, out, err))

    # 4. selection limits
    cap1 = os.path.join(work, "grid.slcb")
    rc, out, err = run(exe, "grid", tmpl_path, env_for(cap1, "10-12", "7,1"))
    recs = chrblob.load(cap1) if os.path.exists(cap1) else []
    sel = sorted((r["tick"], r["chr"]) for r in recs)
    check("range 10-12 x chrs {7,1}: exactly 6 records, only those",
          "wanted 6" in out and sel == sorted((t, c) for t in (10, 11, 12) for c in (1, 7)),
          "%r %r" % (out, sel))
    check("records carry tick, frame counter and slot as written",
          all(r["fc"] == r["tick"] + 1000 and r["slot"] == r["chr"] + 40 for r in recs))

    # 5. malformed / unbounded settings are refused, the file is not created
    for label, ticks, chrs, outp in (
            ("descending range", "12-10", "7", "m1"),
            ("non-numeric range", "a-b", "7", "m2"),
            ("range of 7201 ticks", "0-7200", "7", "m3"),
            ("no dash", "10", "7", "m4"),
            ("nine chrs", "0-5", "1,2,3,4,5,6,7,8,9", "m5"),
            ("chrnum above 65535", "0-5", "70000", "m6"),
            ("empty chr entry", "0-5", "7,,1", "m7"),
            ("missing chr list", "0-5", None, "m8"),
            # values that wrap a 32-bit unsigned long if the bound is tested
            # after the multiply-add: 4294967296 -> 0, 4294967303 -> 7
            ("tick end 4294967296 (wraps to 0)", "0-4294967296", "7", "o1"),
            ("tick range 4294967296-4294967297", "4294967296-4294967297", "7", "o2"),
            ("tick start 9999999999", "9999999999-9999999999", "7", "o3"),
            ("chrnum 4294967303 (wraps to 7)", "0-5", "4294967303", "o4"),
            ("chrnum 65536", "0-5", "65536", "o5"),
            ("eleven-digit tick", "0-10000000000", "7", "o6")):
        p = os.path.join(work, outp + ".slcb")
        rc, out, err = run(exe, "grid", tmpl_path, env_for(p, ticks, chrs))
        check("refused: %s" % label,
              "wanted 0" in out and "DISABLED" in err and not os.path.exists(p),
              "%r %r" % (out, err.strip()))
    check("accepted: range of exactly 7200 ticks",
          "DISABLED" not in run(exe, "grid", tmpl_path,
                                env_for(os.path.join(work, "span.slcb"), "0-7199", "7"))[2])

    # 6. a blob of the wrong length stops the capture instead of writing it
    p = os.path.join(work, "badlen.slcb")
    rc, out, err = run(exe, "badlen", tmpl_path, env_for(p, "0-0", "0"))
    check("wrong blob length: capture STOPPED, header only",
          "STOPPED" in err and os.path.getsize(p) == 16 and chrblob.load(p) == [], err.strip())

    # 7. the record cap
    p = os.path.join(work, "cap.slcb")
    rc, out, err = run(exe, "cap", tmpl_path, env_for(p, "0-0", "0"))
    n = len(chrblob.load(p))
    check("record cap: stops at 65536 records with a STOPPED line",
          n == 65536 and "cap" in err, "%d %r" % (n, err.strip()))

    # 8. exact decoding, float bit patterns included
    rec = recs[0]
    fl = {name: (raw, val) for name, kind, off, raw, val in chrblob.fields(rec["blob"])}
    exp = bytearray(tmpl)
    exp[0:2] = rec["chr"].to_bytes(2, "big")
    check("every field's raw bytes equal the written blob",
          b"".join(fl[n][0] for n, _ in chrblob.LAYOUT1) == bytes(exp))
    check("float bit patterns preserved: -0.0, NaN payload, denormal",
          fl["damage"][0] == b"\x80\x00\x00\x00" and fl["maxdamage"][0] == b"\x7f\xc0\x00\x01"
          and fl["visionrange"][0] == b"\x00\x00\x00\x01" and fl["prevpos.x"][1] == 1.0)

    # 9. truncated and malformed captures are rejected
    good = open(cap1, "rb").read()
    for label, data in (("cut mid-record", good[:-5]),
                        ("bad magic", b"XXXX" + good[4:]),
                        ("unknown layout", good[:8] + b"\x00\x02" + good[10:]),
                        ("wrong blob length", good[:10] + b"\x00\x7c" + good[12:]),
                        ("nonzero reserved", good[:12] + b"\x00\x00\x00\x01" + good[16:]),
                        ("short header", good[:10])):
        p = os.path.join(work, "bad-%s.slcb" % label.replace(" ", "-"))
        open(p, "wb").write(data)
        rc = chrblob.main(["dump", p])
        check("rejected: %s (exit 3)" % label, rc == 3)

    # 10. live/replay comparison: identical files agree; one changed field is named
    same = os.path.join(work, "replay-same.slcb")
    open(same, "wb").write(good)
    check("identical live/replay fixtures: no field differs (exit 0)",
          chrblob.main(["diff", cap1, same]) == 0)
    off = sum(chrblob.WIDTH[k] for n, k in chrblob.LAYOUT1[:[n for n, _ in chrblob.LAYOUT1].index("lastseetarget60")])
    data = bytearray(good)
    rs = chrblob.REC_HEAD + chrblob.BLOB_LEN
    pos = chrblob.HEAD + 3 * rs + chrblob.REC_HEAD + off
    data[pos + 3] ^= 0x01
    diffp = os.path.join(work, "replay-diff.slcb")
    open(diffp, "wb").write(bytes(data))
    buf = io.StringIO()
    with contextlib.redirect_stdout(buf):
        rc = chrblob.main(["diff", cap1, diffp])
    txt = buf.getvalue()
    check("one changed field: diff exits 1 and names lastseetarget60 first",
          rc == 1 and "first differing field: lastseetarget60" in txt, txt.strip()[-200:])

    # 11. alignment: identity is (tick, chrnum, slot); unmatched records,
    # duplicates and metadata mismatches never pass as "no field differs"
    head, body = good[:chrblob.HEAD], good[chrblob.HEAD:]
    R = [bytearray(body[i:i + rs]) for i in range(0, len(body), rs)]

    def compose(name, records):
        p = os.path.join(work, name + ".slcb")
        open(p, "wb").write(head + b"".join(bytes(r) for r in records))
        return p

    def diff(live, rep):
        b2 = io.StringIO()
        with contextlib.redirect_stdout(b2):
            code = chrblob.main(["diff", live, rep])
        return code, b2.getvalue()

    def setf(r, off, width, val):
        r[off:off + width] = val.to_bytes(width, "big")
        return r

    live = compose("live-all", R)
    for label, recs in (("missing first record", R[1:]),
                        ("missing middle record", R[:3] + R[4:]),
                        ("missing trailing record", R[:-1])):
        code, txt = diff(live, compose("rep-" + label.replace(" ", "-"), recs))
        check("%s: exit 4 and LIVE-ONLY listed" % label,
              code == 4 and "LIVE-ONLY" in txt and "NOT ALIGNED" in txt, txt.strip()[-160:])
    code, txt = diff(compose("live-short", R[:-1]), live)
    check("extra replay record: exit 4 and REPLAY-ONLY listed",
          code == 4 and "REPLAY-ONLY" in txt, txt.strip()[-160:])

    # same chrnum in two slots at the same tick
    twin = setf(bytearray(R[0]), 10, 2, R[0][10] * 256 + R[0][11] + 7)
    l2 = compose("live-twin", R + [twin])
    code, txt = diff(l2, compose("rep-twin", R + [bytearray(twin)]))
    check("duplicate chrnum in different slots aligns by slot: exit 0", code == 0, txt.strip()[-160:])
    twin_b = bytearray(twin)
    twin_b[chrblob.REC_HEAD + off + 3] ^= 0x01
    code, txt = diff(l2, compose("rep-twin-diff", R + [twin_b]))
    slot_twin = twin[10] * 256 + twin[11]
    check("difference in the second slot is reported against that slot",
          code == 1 and ("slot %d" % slot_twin) in txt
          and "first differing field: lastseetarget60" in txt, txt.strip()[-200:])

    p = compose("dup-identity", R + [bytearray(R[0])])
    check("duplicate identical identity in one capture: rejected (exit 3)",
          chrblob.main(["dump", p]) == 3 and diff(p, live)[0] == 3)

    shifted = [setf(bytearray(r), 0, 4, int.from_bytes(r[0:4], "big") + 100) for r in R]
    code, txt = diff(live, compose("rep-shifted", shifted))
    check("no overlap: exit 4, says nothing in common",
          code == 4 and "no record in common" in txt, txt.strip()[-160:])
    code, txt = diff(compose("empty-a", []), compose("empty-b", []))
    check("two empty captures: exit 4, not a pass", code == 4, txt.strip()[-120:])

    fcd = [bytearray(r) for r in R]
    setf(fcd[2], 4, 4, int.from_bytes(fcd[2][4:8], "big") + 1)
    code, txt = diff(live, compose("rep-fc", fcd))
    check("equal blobs, different frame counter: exit 4 with FC MISMATCH",
          code == 4 and "FC MISMATCH" in txt, txt.strip()[-160:])

    # 12. malformed filters fail as usage errors, not tracebacks
    for label, argv in (("--tick abc", ["dump", cap1, "--tick", "abc"]),
                        ("--tick 5", ["dump", cap1, "--tick", "5"]),
                        ("--tick 9-3", ["dump", cap1, "--tick", "9-3"]),
                        ("--tick 1-2-3", ["dump", cap1, "--tick", "1-2-3"]),
                        ("--tick -1-5", ["dump", cap1, "--tick", "-1-5"]),
                        ("--chr 70000", ["dump", cap1, "--chr", "70000"])):
        b3 = io.StringIO()
        try:
            with contextlib.redirect_stdout(b3):
                code = chrblob.main(argv)
        except SystemExit as e:
            code = e.code
        except Exception as e:                              # noqa: BLE001
            code = "raised %s" % type(e).__name__
        check("malformed filter %s: usage error, exit 2" % label, code == 2, str(code))
    p2 = subprocess.run([sys.executable, "-I", "-B",
                         os.path.join(REPO, "tools", "windows", "chrblob.py"),
                         "dump", cap1, "--tick", "x-y"], capture_output=True, text=True)
    check("CLI: malformed --tick exits 2 with no traceback",
          p2.returncode == 2 and "Traceback" not in p2.stderr + p2.stdout,
          (p2.stdout + p2.stderr).strip()[-160:])

    print("\n%d check(s) failed" % len(FAILS) if FAILS else "\nALL CHECKS PASSED")
    return 1 if FAILS else 0


if __name__ == "__main__":
    raise SystemExit(main())
