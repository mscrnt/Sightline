"""Round-trip check for the wheel-hold audio fill sidecar (.wfill) through a
re-recorded replay, and the derived-name boundary its writer and reader share.

SOURCE CHECKS (always run; no game, no ROM):
  - the derived "<stream>.wfill" name is accepted by the replay lookup for
    exactly the stream lengths the recorder derives it for - both bounds are
    read out of src/platform/sl_ultra_shim.c and evaluated at the limit;
  - the replay of a fill record feeds the recording accumulator
    (sl_wf_replay_fill), after its outcome checks, with the record's `before`.

ROUND TRIP (only with --exe and --rom; HEADLESS - no window, no audio device,
config and save isolated under the work directory, nothing the player owns is
read or written):
  1. record a short level run with the SL_WFILL_SYNTH seam, which forms fill
     records through the production accumulator and writer;
  2. replay it while re-recording (SL_INPUT + SL_INPUT_RECORD and the .vis,
     .ticks and .move recorders beside the new stream);
  3. the re-recorded .wfill must equal the original byte for byte, with at
     least one record;
  4. replay the re-recording: exit 0, every fill record consumed;
  5. negative: the same re-record with the replay audio cadence forced off
     (SL_REPLAY_AUDIO=0) must leave a sidecar that is NOT marked complete;
  6. with --exe-pre (a build without the correction), the re-recording is
     expected to lose the records - the defect this guards.

usage: wfillrttest.py <new or empty work directory>
                      [--exe <sightline.exe> --rom <your ROM> [--exe-pre <exe>]]
                      [--frames N] [--synth N]
Exit 0 when every check that ran passes.
"""
import argparse
import os
import re
import subprocess
import sys

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
SHIM = os.path.join(REPO, "src", "platform", "sl_ultra_shim.c")
HEADSZ, RECSZ = 16, 12

FAILS = 0


def check(what, ok, detail=""):
    global FAILS
    print("%s  %s%s" % ("ok  " if ok else "FAIL", what, ("  [" + detail + "]") if detail else ""))
    if not ok:
        FAILS += 1


def body(src, start):
    """The DEFINITION of `start` (its signature followed by the opening brace on
    the next line), not a forward declaration of the same name."""
    i = src.index(start + "\n{")
    return src[i:src.index("\n}\n", i)]


def source_checks():
    src = open(SHIM, encoding="utf-8").read()

    # The writer: sl_wf_record_path(buf, n) refuses when sl + 7 > n, i.e.
    # derives exactly when sl + 7 <= n. Every caller passes a 512-byte buffer.
    rp = body(src, "static const char *sl_wf_record_path(char *buf, size_t n)")
    m_w = re.search(r"if \(sl \+ (\d+) > n\)\s*return NULL;", rp)
    w_suffix = re.search(r'memcpy\(buf \+ sl, "\.wfill", (\d+)\);', rp)
    callers = re.findall(r"sl_wf_record_path\((\w+), sizeof \1\)", src)
    sizes = set()
    for name in set(callers):
        for m in re.finditer(r"char %s\[(\d+)\];" % name, src):
            sizes.add(int(m.group(1)))
    check("the recorder derives the name when the stream plus suffix fits",
          m_w is not None and w_suffix is not None and m_w.group(1) == w_suffix.group(1),
          "bound %s, suffix %s" % (m_w and m_w.group(1), w_suffix and w_suffix.group(1)))
    check("every recorder path buffer is the same size", len(sizes) == 1, "sizes %s" % sorted(sizes))

    # The reader: the derived lookup beside SL_INPUT in sl_shim_configure.
    blk = src[src.index('if ((v = getenv("SL_WFILL")) != NULL) {'):]
    blk = blk[:blk.index("if (!sl_wf_present) sl_wf_looked = 1;")]
    m_r = re.search(r"char side\[(\d+)\];.*?if \(vl \+ (\d+) (<=|<) sizeof side\)", blk, re.S)
    r_suffix = re.search(r'memcpy\(side \+ vl, "\.wfill", (\d+)\);', blk)
    ok_parse = m_w is not None and m_r is not None and r_suffix is not None and len(sizes) == 1
    check("the reader's derived-name bound parses", ok_parse)
    if ok_parse:
        wbuf = sizes.pop()
        wk = int(m_w.group(1))
        rbuf, rk, rop = int(m_r.group(1)), int(m_r.group(2)), m_r.group(3)
        mismatches = []
        for length in range(wbuf - 16, wbuf + 2):
            writes = not (length + wk > wbuf)
            reads = (length + rk <= rbuf) if rop == "<=" else (length + rk < rbuf)
            if writes != reads:
                mismatches.append(length)
        limit = wbuf - wk
        check("reader and writer agree on every stream length around the limit",
              not mismatches, "limit %d, disagree at %s" % (limit, mismatches or "none"))
        check("a stream of exactly the limit length is derived and found",
              (limit + wk <= wbuf) and ((limit + rk <= rbuf) if rop == "<=" else (limit + rk < rbuf)),
              "length %d" % limit)

    # The replay feeds the recording accumulator, after its outcome checks.
    rf = body(src, "static void sl_wf_replay_fill(void)")
    i_chk = rf.find("if (got_acc != want_acc)")
    i_acc = rf.find("sl_wf_cur_count++;")
    check("the replayed fill is appended to the recording accumulator",
          i_acc > 0 and "sl_wf_cur_attempt |= 1u << sl_wf_cur_count;" in rf
          and "sl_wf_cur_accept |= 1u << sl_wf_cur_count; sl_wf_cur_steps++;" in rf)
    check("... only after the replayed outcome was checked against the record",
          0 < i_chk < i_acc)
    check("... with the record's own `before`", "sl_wf_cur_before = p[4];" in rf)
    check("... and a record it cannot carry fails the re-recording closed",
          rf.count("sl_wf_record_fail(") >= 4)
    check("the frame boundary still writes through the one writer",
          "sl_wf_record_frame();" in body(src, "static void sl_wf_frame_end(void)"))


def be32(b, o):
    return (b[o] << 24) | (b[o + 1] << 16) | (b[o + 2] << 8) | b[o + 3]


def wfill(path):
    """(status, records) of a .wfill, or (None, None) when absent/short."""
    try:
        d = open(path, "rb").read()
    except OSError:
        return None, None
    if len(d) < HEADSZ:
        return None, None
    return be32(d, 12), (len(d) - HEADSZ) // RECSZ


def run(exe, work, tag, frames, extra, log):
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("SL_")}
    env.update({
        "SL_ROM": ARGS.rom,
        "SL_EEPROM_RW": os.path.join(work, "save.bin"),
        "SL_CONFIG": os.path.join(work, "config.ini"),
        "SL_BOOT_LEVEL": "33",
        "SL_BOOT_DIFFICULTY": "1",
        "SL_CHEATS": "invincible,invisible,maxammo",
        "SL_FRAMES": str(frames),
        "SL_AUDIO": "0",
    })
    env.update(extra)
    err = os.path.join(work, tag + ".stderr.txt")
    with open(err, "wb") as e, open(os.path.join(work, tag + ".stdout.txt"), "wb") as o:
        p = subprocess.run([exe], cwd=os.path.dirname(exe), env=env, stdout=o, stderr=e,
                           timeout=900)
    text = open(err, encoding="utf-8", errors="replace").read()
    log.append((tag, p.returncode))
    return p.returncode, text


def stream_env(record_stream=None, replay_stream=None, run_dir=None):
    e = {}
    if replay_stream is None:
        e.update({"SL_RUN": "1", "SL_RUN_DIR": run_dir, "SL_INPUT_RECORD": record_stream})
    else:
        e.update({"SL_RUN": "0", "SL_INPUT": replay_stream})
        if record_stream is not None:
            e.update({"SL_INPUT_RECORD": record_stream,
                      "SL_VIS_RECORD": record_stream + ".vis",
                      "SL_TICKS_RECORD": record_stream + ".ticks",
                      "SL_MOVE_RECORD": record_stream + ".move"})
    return e


def round_trip(work):
    log = []
    exe = os.path.abspath(ARGS.exe)
    frames = ARGS.frames
    a = os.path.join(work, "a", "a.input")
    b = os.path.join(work, "b", "b.input")
    c = os.path.join(work, "c", "c.input")
    for d in (a, b, c):
        os.makedirs(os.path.dirname(d), exist_ok=True)

    env = stream_env(record_stream=a, run_dir=os.path.join(work, "runs"))
    env["SL_WFILL_SYNTH"] = str(ARGS.synth)
    rc, _ = run(exe, work, "1-record", frames, env, log)
    st, na = wfill(a + ".wfill")
    check("record under the synth seam exits 0 with a complete sidecar holding records",
          rc == 0 and st == 0 and (na or 0) > 0, "exit %s status %s records %s" % (rc, st, na))

    rc, text = run(exe, work, "2-replay-rerecord", frames, stream_env(record_stream=b, replay_stream=a), log)
    st_b, nb = wfill(b + ".wfill")
    check("replay while re-recording exits 0, every source record consumed",
          rc == 0 and re.search(r"WHEEL FILL replay services=\d+ steps=\d+ consumed=(\d+) of \1 ", text) is not None,
          "exit %s" % rc)
    same = os.path.exists(a + ".wfill") and os.path.exists(b + ".wfill") and \
        open(a + ".wfill", "rb").read() == open(b + ".wfill", "rb").read()
    check("the re-recorded .wfill equals the original byte for byte",
          same and (nb or 0) > 0, "records %s vs %s, status %s" % (na, nb, st_b))

    # THE RE-RECORDED FILL, REPLAYED ON THE CADENCE IT DESCRIBES. A fill record
    # is placed inside its frame's recorded VI span. The re-recorded .vis is
    # NOT that cadence: a replay re-records the VI stream one frame behind the
    # original (measured here and printed below as a note - it is the same
    # with or without the fill correction, and it is the parked replay-fidelity
    # work, not this check's subject). So the re-recorded input and fill are
    # replayed against the ORIGINAL .vis, which is the cadence their records
    # were written for: every record must be reissued, checked and consumed.
    env = stream_env(replay_stream=b)
    env["SL_VIS"] = a + ".vis"
    rc, text = run(exe, work, "3-replay-rerecorded-fill", frames, env, log)
    check("the re-recorded fill replays on its cadence: exit 0, every record consumed",
          rc == 0 and re.search(r"WHEEL FILL replay services=\d+ steps=\d+ consumed=(\d+) of \1 ", text) is not None,
          "exit %s" % rc)
    va, vb = open(a + ".vis", "rb").read(), open(b + ".vis", "rb").read()
    print("note  re-recorded .vis %s the original (%d of %d frame words differ) - "
          "pre-existing, outside this check"
          % ("EQUALS" if va == vb else "differs from", sum(
              1 for i in range(4, min(len(va), len(vb)), 4) if va[i:i + 4] != vb[i:i + 4]),
             (min(len(va), len(vb)) - 4) // 4))

    env = stream_env(record_stream=c, replay_stream=a)
    env["SL_REPLAY_AUDIO"] = "0"
    rc, text = run(exe, work, "4-rerecord-cadence-off", frames, env, log)
    st_c, nc = wfill(c + ".wfill")
    check("a re-record that cannot reissue the fill leaves a sidecar not marked complete",
          st_c is not None and st_c != 0, "exit %s status %s records %s" % (rc, st_c, nc))

    if ARGS.exe_pre:
        d = os.path.join(work, "pre", "d.input")
        os.makedirs(os.path.dirname(d), exist_ok=True)
        rc, _ = run(os.path.abspath(ARGS.exe_pre), work, "5-pre-rerecord", frames,
                    stream_env(record_stream=d, replay_stream=a), log)
        st_d, nd = wfill(d + ".wfill")
        check("control: the build without the correction loses the records on re-record",
              rc == 0 and st_d == 0 and nd == 0, "exit %s status %s records %s" % (rc, st_d, nd))
    for tag, code in log:
        print("  run %-24s exit %s" % (tag, code))


def main():
    global ARGS
    ap = argparse.ArgumentParser()
    ap.add_argument("work")
    ap.add_argument("--exe")
    ap.add_argument("--exe-pre")
    ap.add_argument("--rom")
    ap.add_argument("--frames", type=int, default=300)
    ap.add_argument("--synth", type=int, default=3)
    ARGS = ap.parse_args()
    work = os.path.abspath(ARGS.work)
    if os.path.exists(work) and os.listdir(work):
        print("work directory must be new or empty: %s" % work)
        return 2
    os.makedirs(work, exist_ok=True)
    print("== source checks")
    source_checks()
    if ARGS.exe or ARGS.rom:
        if not (ARGS.exe and ARGS.rom):
            print("--exe and --rom go together")
            return 2
        print("== headless round trip")
        round_trip(work)
    print("%d check(s) failed" % FAILS)
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
