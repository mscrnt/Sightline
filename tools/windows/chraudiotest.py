"""Self-test for the audio-service timeline (SL_TRACE_CHR_AUDIO): the writer in
src/platform/sl_trace_chr.c, the emit sites in src/platform/sl_ultra_shim.c
and the reader tools/windows/chraudio.py. No game, ROM or window: the writer
is linked into tools/windows/test-chraudio.c and driven directly.

usage: chraudiotest.py <work directory> [--gcc <gcc>] [--ptr 4|8]
The work directory must be new or empty. Exit 0 when every check passes.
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
import chraudio  # noqa: E402

FAILS = []


def check(name, ok, detail=""):
    print("%s  %s%s" % ("ok  " if ok else "FAIL", name, (" - " + detail) if (detail and not ok) else ""))
    if not ok:
        FAILS.append(name)


def env_for(out=None, ticks=None, chrs=None, audio=None):
    e = {k: v for k, v in os.environ.items() if not k.startswith("SL_")}
    for k, v in (("SL_TRACE_CHR_OUT", out), ("SL_TRACE_CHR_TICKS", ticks), ("SL_TRACE_CHR", chrs),
                 ("SL_TRACE_CHR_AUDIO", audio)):
        if v is not None:
            e[k] = v
    return e


def run(exe, mode, env):
    p = subprocess.run([exe, mode], env=env, capture_output=True, text=True)
    return p.returncode, p.stdout, p.stderr


def pattern(t, k):
    return (struct.pack(">IIIIIII", t, 2 * t + k, 100 + 2 * t + k, 7 + t, 1000 + t, 50 + t, t // 5)
            + bytes([1 + (k % 4), 0x0F if k else 0x05, 1 + k, k]))


def body(src, start):
    s = src[src.index(start):]
    return s[:s.index("\n}\n")]


def source_checks():
    shim = open(os.path.join(REPO, "src", "platform", "sl_ultra_shim.c"), encoding="utf-8").read()
    aud = open(os.path.join(REPO, "src", "platform", "sl_audio.c"), encoding="utf-8").read()
    emit = body(shim, "static void sl_tca_emit(")
    peek = body(aud, "void sl_audio_ai_peek(")
    # anchored on the definitions ("...)\n{"), not the forward declarations
    retr = body(shim, "static void sl_vi_retrace_once(void)\n{")
    cad = body(shim, "static void sl_replay_audio_services_n(u32 want)\n{")
    fill = body(shim, "static void sl_wf_service(int force, int *attempted, int *accepted)\n{")
    check("emit calls no audio service, getter or step (notify/step/get_length/ai_retrace/frame)",
          not re.search(r"sl_audio_(service_notify|step|get_length|ai_retrace)\(|osAiGetLength|alAudioFrame", emit))
    check("emit asks the tick gate before packing anything", emit.index("sl_trace_chr_audio_tick(") < emit.index("sl_audio_ai_peek("))
    check("DAC peek only reads the queue (no assignment to g_ai_*)", not re.search(r"g_ai_\w+(\[[^]]*\])?\s*[-+*/]?=[^=]", peek))
    check("live retrace emits after the audio step",
          retr.index("sl_tca_emit(SL_TCA_LIVE_RETRACE") > retr.index("sl_audio_step();"))
    check("replay cadence keeps the parity-gated notify short-circuit",
          "tca_att = (++sl_replay_aud_parity & 1u) == 0u;" in cad
          and "if (tca_att && (tca_ok = sl_audio_service_notify()) != 0) {" in cad
          and cad.index("sl_tca_emit(SL_TCA_REPLAY_CADENCE") > cad.index("sl_replay_aud_frames++;"))
    check("wheel fill emits after its notify/step, with its own attempt and outcome",
          fill.index("sl_tca_emit(") > fill.index("if (accepted)  *accepted  = ok;"))
    check("exactly three emit sites", len(re.findall(r"\bsl_tca_emit\(SL_TCA_|\bsl_tca_emit\(force", shim)) == 3)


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

    source_checks()
    exe = os.path.join(work, "test-chraudio.exe")
    env = dict(os.environ)
    env["PATH"] = os.path.dirname(a.gcc) + os.pathsep + env.get("PATH", "")
    cp = subprocess.run([a.gcc, "-O1", "-Wall", "-Wextra", "-o", exe,
                         os.path.join(REPO, "tools", "windows", "test-chraudio.c"),
                         os.path.join(REPO, "src", "platform", "sl_trace_chr.c")],
                        env=env, capture_output=True, text=True)
    check("driver compiles with the production writer, no diagnostics",
          cp.returncode == 0 and cp.stderr.strip() == "", cp.stderr.strip()[:300])
    if cp.returncode != 0:
        return 1
    os.environ["PATH"] = env["PATH"]

    rc, out, err = run(exe, "grid", env_for())
    check("driver is the %d-bit build asked for" % (a.ptr * 8), ("ptr %d" % a.ptr) in out, out)
    check("off: nothing asked, nothing written, silent",
          "asked 0" in out and err.strip() == "" and len(os.listdir(work)) == 1, "%r %r" % (out, err))
    alone = os.path.join(work, "alone.slca")
    rc, out, err = run(exe, "grid", env_for(audio=alone))
    check("timeline without the blob capture writes nothing", "asked 0" in out and not os.path.exists(alone), out)
    b0 = os.path.join(work, "b0.slcb")
    rc, out, err = run(exe, "grid", env_for(b0, "10-12", "1"))
    check("blob on, timeline unset: nothing asked, no timeline line",
          "asked 0" in out and "audio timeline" not in err, "%r %r" % (out, err))

    b1, a1 = os.path.join(work, "b1.slcb"), os.path.join(work, "a1.slca")
    rc, out, err = run(exe, "grid", env_for(b1, "10-12", "1", a1))
    check("both on: 6 records asked (ticks 10-12, two each), open announced once",
          rc == 0 and "asked 6" in out and err.count("chr audio timeline ->") == 1, "%r %r" % (out, err))
    data = open(a1, "rb").read()
    check("header: SLCA v1 schema 13, record 32, reserved 0",
          data[:16] == b"SLCA" + struct.pack(">HHHHI", 1, 13, 32, 0, 0), data[:16].hex())
    want = b"".join(pattern(t, k) for t in (10, 11, 12) for k in (0, 1))
    check("every record round-trips byte for byte", data[16:] == want)
    recs = chraudio.load(a1)
    check("reader names 6 records with sites, flags and counters",
          len(recs) == 6 and recs[0]["site"] == 1 and recs[1]["site"] == 2 and recs[0]["att"] is False
          and recs[0]["acc"] is False and recs[1]["att"] is True and recs[1]["acc"] is True
          and recs[5]["made"] == 1 and recs[5]["af"] == 19 and recs[5]["unders"] == 2)
    with contextlib.redirect_stdout(io.StringIO()) as so:
        code = chraudio.main(["ticks", a1, "--tick", "11-11"])
    check("ticks --tick 11-11 prints one tick line", code == 0 and so.getvalue().count("tick ") == 1, so.getvalue())
    with contextlib.redirect_stdout(io.StringIO()) as so:
        code = chraudio.main(["diff", a1, a1])
    check("diff of a timeline with itself exits 0", code == 0, so.getvalue())

    def compose(name, raw):
        path = os.path.join(work, name)
        open(path, "wb").write(raw)
        return path

    mod = bytearray(data)
    mod[16 + 3 * 32 + 31] ^= 1                      # tick 11, service 1: frames produced
    with contextlib.redirect_stdout(io.StringIO()) as so:
        code = chraudio.main(["diff", a1, compose("mod.slca", bytes(mod))])
    o = so.getvalue()
    check("diff names the first differing tick and what differs",
          code == 1 and "first differing tick: 11" in o and "frames produced" in o, o[:300])
    with contextlib.redirect_stdout(io.StringIO()) as so:
        code = chraudio.main(["dump", compose("trunc.slca", data[:-1])])
    check("a truncated timeline is rejected (exit 3)", code == 3 and "TRUNCATED" in so.getvalue(), so.getvalue())
    bad = bytearray(data)
    bad[16 + 32 + 7] = 0                            # second record's ordinal low byte -> not increasing
    bad[16 + 32 + 4:16 + 32 + 8] = b"\x00\x00\x00\x00"
    with contextlib.redirect_stdout(io.StringIO()) as so:
        code = chraudio.main(["dump", compose("ord.slca", bytes(bad))])
    check("a non-increasing ordinal is rejected (exit 3)", code == 3 and "does not increase" in so.getvalue(),
          so.getvalue())
    with contextlib.redirect_stdout(io.StringIO()) as so:
        code = chraudio.main(["dump", a1, "--tick", "5-1"])
    check("a malformed --tick is a usage error (exit 2)", code == 2, so.getvalue())

    b2, a2 = os.path.join(work, "b2.slcb"), os.path.join(work, "a2.slca")
    rc, out, err = run(exe, "badlen", env_for(b2, "0-0", "0", a2))
    check("a wrong record length stops the timeline with one line and writes no record",
          "chr audio timeline STOPPED" in err and os.path.getsize(a2) == 16, "%r %d" % (err, os.path.getsize(a2)))
    b3 = os.path.join(work, "b3.slcb")
    rc, out, err = run(exe, "grid", env_for(b3, "10-12", "1", os.path.join(work, "no-such-dir", "a.slca")))
    check("an unopenable timeline is disabled with one line; the blob capture still opens",
          "chr audio timeline DISABLED" in err and os.path.getsize(b3) == 16 and "asked 0" in out, "%r %r" % (out, err))
    rc, out, err = run(exe, "grid", env_for(os.path.join(work, "b4.slcb"), "10-12", "1", ""))
    check("an empty SL_TRACE_CHR_AUDIO is disabled with one line", "SL_TRACE_CHR_AUDIO is empty" in err, err)
    b5, a5 = os.path.join(work, "b5.slcb"), os.path.join(work, "a5.slca")
    rc, out, err = run(exe, "cap", env_for(b5, "0-0", "0", a5))
    check("record cap: exactly 65536 records, then one stop line",
          os.path.getsize(a5) == 16 + 65536 * 32 and err.count("record cap") == 1,
          "%d %r" % (os.path.getsize(a5), err[-200:]))

    print("%d check(s) failed" % len(FAILS))
    return 1 if FAILS else 0


if __name__ == "__main__":
    raise SystemExit(main())
