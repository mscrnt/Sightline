"""Self-test for the first-difference probe (SL_TRACE_CHR_PROBE): the writer in
src/platform/sl_trace_chr.c, the packing in src/native/sl_state_reader.c and
the reader tools/windows/chrprobe.py. No game, ROM or window: the writer is
linked into tools/windows/test-chrprobe.c and driven directly.

usage: chrprobetest.py <work directory> [--gcc <path to gcc>] [--ptr 4|8]
The work directory must be new or empty; nothing outside it is written.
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
import chrprobe  # noqa: E402

FAILS = []


def check(name, ok, detail=""):
    print("%s  %s%s" % ("ok  " if ok else "FAIL", name, (" - " + detail) if (detail and not ok) else ""))
    if not ok:
        FAILS.append(name)


def env_for(out=None, ticks=None, chrs=None, probe=None):
    e = {k: v for k, v in os.environ.items() if not k.startswith("SL_")}
    for k, v in (("SL_TRACE_CHR_OUT", out), ("SL_TRACE_CHR_TICKS", ticks),
                 ("SL_TRACE_CHR", chrs), ("SL_TRACE_CHR_PROBE", probe)):
        if v is not None:
            e[k] = v
    return e


def run(exe, mode, env):
    p = subprocess.run([exe, mode], env=env, capture_output=True, text=True)
    return p.returncode, p.stdout, p.stderr


def packing_calls(fn):
    """The sl_pr_w32 / sl_pr_wf calls of one packing function, in order,
    leaving out the zero fill of an unreadable root."""
    src = open(os.path.join(REPO, "src", "native", "sl_state_reader.c"), encoding="utf-8").read()
    body = src[src.index("static void %s(" % fn):]
    body = body[:body.index("\n}\n")]
    calls = re.findall(r"\bsl_pr_(w32|wf)\(b, &n, (.*?)\);", body)
    return [(k, e) for k, e in calls if e.strip() != "0u"]


def sound_and_name_ok(calls, table):
    bad = []
    for (k, expr), (name, kind) in zip(calls, table):
        want = "wf" if kind == "f32" else "w32"
        if k != want:
            bad.append("%s %s vs %s:%s" % (k, expr, name, kind))
            continue
        key = name.replace("root.", "").replace("prop_pos", "pos").replace("[", "").replace("]", "")
        key = key.replace("mlook_published.", "ml_")
        flat = re.sub(r"[^a-z0-9_]", "", expr.replace("f[0]", "x").replace("f[1]", "y").replace("f[2]", "z")
                      .replace("->", "_").replace(".", "_").lower())
        tail = re.sub(r"[^a-z0-9_]", "", key.replace(".", "_").lower())
        if name == "flags":
            ok = expr.strip() == "flags"
        elif name == "root.unk00_unk02":
            ok = "unk00" in expr and "unk02" in expr
        elif name == "mlook_published.active":
            ok = "ml_on" in expr
        else:
            ok = tail.split("_")[-1] in flat and (not tail.startswith("ml_") or "ml_" in flat)
        if not ok:
            bad.append("%s vs %s" % (expr, name))
    return bad


def pattern_player(t):
    return bytes(((k * 7 + t) & 0xFF) for k in range(60))


def pattern_chr(t, c):
    return bytes(((k * 13 + t + c) & 0xFF) for k in range(120))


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

    # 1. reader tables against the packing calls
    pc, cc = packing_calls("sl_probe_player"), packing_calls("sl_probe_chr")
    check("PLAYER1 has one entry per packing call (%d)" % len(pc), len(pc) == len(chrprobe.PLAYER1),
          "%d vs %d" % (len(pc), len(chrprobe.PLAYER1)))
    check("CHR1 has one entry per packing call (%d)" % len(cc), len(cc) == len(chrprobe.CHR1),
          "%d vs %d" % (len(cc), len(chrprobe.CHR1)))
    bad = sound_and_name_ok(pc, chrprobe.PLAYER1) + sound_and_name_ok(cc, chrprobe.CHR1)
    check("every packing call matches its table entry's kind and name", not bad, "; ".join(bad[:4]))
    wsrc = open(os.path.join(REPO, "src", "platform", "sl_trace_chr.c"), encoding="utf-8").read()
    m1 = re.search(r"#define SL_TP_PLAYER_LEN\s+(\d+)u", wsrc)
    m2 = re.search(r"#define SL_TP_CHR_LEN\s+(\d+)u", wsrc)
    check("writer lengths equal the tables (%d / %d)" % (chrprobe.PLAYER_LEN, chrprobe.CHR_LEN),
          m1 and m2 and int(m1.group(1)) == chrprobe.PLAYER_LEN and int(m2.group(1)) == chrprobe.CHR_LEN)
    ssrc = open(os.path.join(REPO, "src", "native", "sl_state_reader.c"), encoding="utf-8").read()
    eh = ssrc[ssrc.index("static void sl_entity_hash("):]
    eh = eh[:eh.index("\n}\n")]
    check("the chr probe runs after the hash is taken, never inside the packed blob",
          eh.index("sl_probe_chr(") > eh.index("sl_sha1(sl_blob"))
    pr = ssrc[ssrc.index("static void sl_probe_player("):ssrc.index("static void sl_entity_hash(")]
    check("probe packing never touches the hashed buffer (no pk_reset / pk* / sl_blob)",
          not re.search(r"\bpk(_reset|8|16|32|64|f)\(|sl_blob", pr))
    check("probe packing writes no pointer value (occupancy tests only)",
          "!= NULL) flags |=" in pr and not re.search(r"\(u32\)\s*\(?uintptr_t", pr))

    # 2. build
    exe = os.path.join(work, "test-chrprobe.exe")
    env = dict(os.environ)
    env["PATH"] = os.path.dirname(a.gcc) + os.pathsep + env.get("PATH", "")
    cp = subprocess.run([a.gcc, "-O1", "-Wall", "-Wextra", "-o", exe,
                         os.path.join(REPO, "tools", "windows", "test-chrprobe.c"),
                         os.path.join(REPO, "src", "platform", "sl_trace_chr.c")],
                        env=env, capture_output=True, text=True)
    check("driver compiles with the production writer, no diagnostics",
          cp.returncode == 0 and cp.stderr.strip() == "", cp.stderr.strip()[:300])
    if cp.returncode != 0:
        return 1
    os.environ["PATH"] = env["PATH"]

    # 3. everything off: silent, nothing written
    rc, out, err = run(exe, "grid", env_for())
    check("driver is the %d-bit build asked for" % (a.ptr * 8), ("ptr %d" % a.ptr) in out, out)
    check("off: nothing wanted, nothing written, silent",
          rc == 0 and "blobs 0 players 0 chrs 0" in out and err.strip() == "" and len(os.listdir(work)) == 1,
          "%r %r" % (out, err))

    # 4. probe alone, without the blob capture: refused by the blob parser, no probe file
    pr_alone = os.path.join(work, "alone.slcp")
    rc, out, err = run(exe, "grid", env_for(probe=pr_alone))
    check("probe without the blob capture writes nothing",
          "players 0 chrs 0" in out and not os.path.exists(pr_alone), out)

    # 5. blob capture on, probe unset: blob unchanged in behaviour, no probe records
    b5 = os.path.join(work, "b5.slcb")
    rc, out, err = run(exe, "grid", env_for(b5, "10-12", "7,1"))
    check("blob on, probe unset: 6 blobs, 0 probe records, no probe line",
          "blobs 6 players 0 chrs 0" in out and "chr probe" not in err, "%r %r" % (out, err))

    # 6. both on: grid
    b6, p6 = os.path.join(work, "b6.slcb"), os.path.join(work, "p6.slcp")
    rc, out, err = run(exe, "grid", env_for(b6, "10-12", "7,1", p6))
    check("both on: 6 blobs, 3 player and 6 chr probe records",
          rc == 0 and "blobs 6 players 3 chrs 6" in out, out)
    check("probe open is announced once", err.count("chr probe ->") == 1, err)
    recs = chrprobe.load(p6)
    check("probe file holds 9 records", len(recs) == 9, str(len(recs)))
    want = []
    for t in (10, 11, 12):
        want.append((t, t + 1000, 0xFFFF, 0xFFFF, pattern_player(t)))
        for c in (1, 7):
            want.append((t, t + 1000, c, c + 40, pattern_chr(t, c)))
    got = sorted((r["tick"], r["fc"], r["id"], r["slot"], r["payload"]) for r in recs)
    check("every record's identity, frame counter and payload round-trips bit for bit",
          got == sorted(want))
    data = open(p6, "rb").read()
    check("header: SLCP v1 schema 13, lengths 60/120, reserved 0",
          data[:16] == b"SLCP" + struct.pack(">HHHHI", 1, 13, 60, 120, 0), data[:16].hex())
    order = [(r["tick"], r["id"]) for r in recs]
    check("within a tick the player record comes first",
          all(order[i][1] == 0xFFFF for i in range(0, 9, 3)), str(order))
    blob_recs = chrblob.load(b6)
    check("blob capture is identical in content with and without the probe",
          open(b5, "rb").read() == open(b6, "rb").read())

    # 7. reader: dump, diff and chain
    with contextlib.redirect_stdout(io.StringIO()) as so:
        code = chrprobe.main(["dump", p6, "--id", "player", "--tick", "11-11"])
    check("dump --id player --tick 11-11 prints one record with all 15 names",
          code == 0 and so.getvalue().count("tick 11 ") == 1
          and all(n in so.getvalue() for n, _ in chrprobe.PLAYER1), so.getvalue()[:200])
    with contextlib.redirect_stdout(io.StringIO()) as so:
        code = chrprobe.main(["diff", p6, p6])
    check("diff of a capture with itself exits 0", code == 0, so.getvalue()[-200:])

    def compose(name, rs):
        path = os.path.join(work, name)
        with open(path, "wb") as f:
            f.write(data[:16])
            for r in rs:
                f.write(struct.pack(">IIHH", r["tick"], r["fc"], r["id"], r["slot"]) + r["payload"])
        return path

    mod = [dict(r) for r in recs]
    for r in mod:
        if r["tick"] == 11 and r["id"] == 7:                      # root.pos.x: word 6
            p = bytearray(r["payload"]); p[27] ^= 1; r["payload"] = bytes(p)
        if r["tick"] == 12 and r["id"] == 0xFFFF:                  # later difference
            p = bytearray(r["payload"]); p[3] ^= 1; r["payload"] = bytes(p)
    rp = compose("mod.slcp", mod)
    with contextlib.redirect_stdout(io.StringIO()) as so:
        code = chrprobe.main(["diff", p6, rp])
    o = so.getvalue()
    check("diff names the first differing tick and field, one ULP, with bits",
          code == 1 and "first differing tick: 11" in o and "root.pos.x" in o and "vv_theta" not in o, o[:400])
    check("diff lists the records identical at that tick", "identical at that tick: player, chr 1 slot 41" in o, o)
    short = compose("short.slcp", [r for r in recs if not (r["tick"] == 12 and r["id"] == 1)])
    with contextlib.redirect_stdout(io.StringIO()) as so:
        code = chrprobe.main(["diff", p6, short])
    check("a missing record is not aligned (exit 4)", code == 4 and "LIVE-ONLY" in so.getvalue(), so.getvalue())
    with open(os.path.join(work, "trunc.slcp"), "wb") as f:
        f.write(data[:-1])
    with contextlib.redirect_stdout(io.StringIO()) as so:
        code = chrprobe.main(["dump", os.path.join(work, "trunc.slcp")])
    check("a truncated capture is rejected (exit 3)", code == 3 and "TRUNCATED" in so.getvalue(), so.getvalue())
    with contextlib.redirect_stdout(io.StringIO()) as so:
        code = chrprobe.main(["dump", p6, "--id", "x"])
    check("a malformed --id is a usage error (exit 2)", code == 2, so.getvalue())
    # chain: synthesise a blob capture whose prevpos at T+1 equals prop_pos at T
    bdata = bytearray(open(b6, "rb").read())
    head = 16
    rs = 12 + 125
    prop = {(r["tick"], r["id"], r["slot"]): r["payload"][0:12] for r in recs if r["id"] != 0xFFFF}
    for i, br in enumerate(blob_recs):
        o = head + i * rs + 12
        src = prop.get((br["tick"] - 1, br["chr"], br["slot"]))
        if src is not None:
            bdata[o + 89:o + 101] = src            # prevpos.x/y/z at blob offset 89
    good = os.path.join(work, "chain-good.slcb")
    open(good, "wb").write(bytes(bdata))
    off = [x[2] for x in chrblob.fields(blob_recs[0]["blob"]) if x[0] == "prevpos.x"][0]
    check("blob prevpos.x sits at offset 89 (the chain test's assumption)", off == 89, str(off))
    with contextlib.redirect_stdout(io.StringIO()) as so:
        code = chrprobe.main(["chain", p6, good])
    check("chain: 4 adjacent pairs agree", code == 0 and "4 pair(s) agree, 0 disagree" in so.getvalue(),
          so.getvalue())
    with contextlib.redirect_stdout(io.StringIO()) as so:
        code = chrprobe.main(["chain", p6, b6])
    check("chain: an unrelated prevpos disagrees (exit 1)", code == 1, so.getvalue())

    # 8. faults: bad length stops the probe only; unopenable probe leaves the blob running
    b8, p8 = os.path.join(work, "b8.slcb"), os.path.join(work, "p8.slcp")
    rc, out, err = run(exe, "badlen", env_for(b8, "0-0", "0", p8))
    check("a wrong payload length stops the probe with one line and writes no record",
          "chr probe STOPPED" in err and os.path.getsize(p8) == 16, "%r %d" % (err, os.path.getsize(p8)))
    b9 = os.path.join(work, "b9.slcb")
    bad_path = os.path.join(work, "no-such-dir", "p.slcp")
    rc, out, err = run(exe, "grid", env_for(b9, "10-12", "7,1", bad_path))
    check("an unopenable probe is disabled with one line; the blob capture still writes 6",
          "chr probe DISABLED" in err and "blobs 6 players 0 chrs 0" in out, "%r %r" % (out, err))
    pe = os.path.join(work, "pe.slcb")
    rc, out, err = run(exe, "grid", env_for(pe, "10-12", "7,1", ""))
    check("an empty SL_TRACE_CHR_PROBE is disabled with one line", "SL_TRACE_CHR_PROBE is empty" in err, err)
    b10, p10 = os.path.join(work, "b10.slcb"), os.path.join(work, "p10.slcp")
    rc, out, err = run(exe, "cap", env_for(b10, "0-0", "0", p10))
    size = os.path.getsize(p10)
    check("record cap: exactly 65536 records, then one stop line",
          size == 16 + 65536 * 72 and err.count("record cap") == 1, "%d %r" % (size, err[-200:]))

    print("%d check(s) failed" % len(FAILS))
    return 1 if FAILS else 0


if __name__ == "__main__":
    raise SystemExit(main())
