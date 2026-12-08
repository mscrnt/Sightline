"""Build and run tools/windows/test-moveframe.c against the production channel
store (src/native/sl_move_channels.c), and check from the source that the
replay pump publishes the frame-read movement record where the driver's
replay side assumes (src/platform/sl_ultra_shim.c). No game, ROM or window.

usage: moveframetest.py <new or empty work directory> [--arch x64|x86] [--gcc <gcc>]
Exit 0 when every check passes.
"""
import argparse
import os
import re
import subprocess

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))


def source_checks():
    src = open(os.path.join(REPO, "src", "platform", "sl_ultra_shim.c"), encoding="utf-8").read()
    fr = src[src.index("static void sl_move_publish_frame_read(void)"):]
    fr = fr[:fr.index("\n}\n")]
    head = src[src.index("int move_frame_read = 0;"):]
    head = head[:head.index("sl_move_publish_frame_read();") + 40]
    loop = head.index("while (sl_vi_polls < target)")
    checks = [
        ("the frame read publishes the cursor's next record and never advances it",
         "sl_move_apply(sl_move_data + sl_move_pos);" in fr and "sl_move_pos +=" not in fr
         and "sl_move_pos++" not in fr),
        ("with no next record the frame read makes movement and look inactive",
         re.search(r"if \(sl_move_pos \+ SL_MOVE_RECSZ > sl_move_len\) \{\s*"
                   r"sl_move_channels_set\(0, 0, 0, 0, 0\);\s*sl_mouse_look_set\(0, 0\.0f, 0\.0f\);", fr)
         is not None),
        ("the frame read runs after the pad head loop, not inside it",
         head.index("sl_move_publish_frame_read();") > loop),
        ("only for a stamped stream past its opening frame, with no lag",
         re.search(r"if \(sl_vis_head_had\) \{\s*target = sl_vis_head_prev \+ 2u;\s*move_frame_read = 1;", head)
         is not None and "if (move_frame_read && sl_vis_lag == 0u)" in head
         and head.index("if (sl_vis_stamped_in) {") < head.index("move_frame_read = 1;")),
        ("the per-VI publish still advances one record per retrace",
         re.search(r"sl_move_apply\(sl_move_data \+ sl_move_pos\);\s*sl_move_pos \+= SL_MOVE_RECSZ;", src)
         is not None),
        ("the live input poll is the only live publisher (sl_input.c), called from sl_gfx_poll only",
         src.count("sl_gfx_poll()") == 1),
    ]
    gfx = open(os.path.join(REPO, "src", "gfx", "sl_gfx_sdl.c"), encoding="utf-8").read()
    checks.append(("sl_input_live_poll is called once, from the SDL poll",
                   gfx.count("sl_input_live_poll();") == 1))
    fails = 0
    for what, ok in checks:
        print("%s  %s" % ("ok  " if ok else "FAIL", what))
        fails += 0 if ok else 1
    return fails


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("work")
    ap.add_argument("--arch", choices=["x64", "x86"], default="x64")
    ap.add_argument("--gcc")
    a = ap.parse_args()
    gcc = a.gcc or (r"C:\msys64\mingw64\bin\gcc.exe" if a.arch == "x64" else r"C:\msys64\mingw32\bin\gcc.exe")
    work = os.path.abspath(a.work)
    os.makedirs(work, exist_ok=True)
    if os.listdir(work):
        print("work directory must be new or empty: %s" % work)
        return 2
    env = dict(os.environ)
    env["PATH"] = os.path.dirname(gcc) + os.pathsep + env.get("PATH", "")
    exe = os.path.join(work, "moveframe.exe")
    p = subprocess.run([gcc, "-m64" if a.arch == "x64" else "-m32", "-O1", "-Wall", "-Wextra", "-o", exe,
                        os.path.join(REPO, "tools", "windows", "test-moveframe.c"),
                        os.path.join(REPO, "src", "native", "sl_move_channels.c")],
                       cwd=REPO, env=env, capture_output=True, text=True)
    out = (p.stdout + p.stderr).strip()
    print("%s  driver compiles with the production channel store, no diagnostics"
          % ("ok  " if p.returncode == 0 and out == "" else "FAIL"))
    if p.returncode != 0:
        print(out[-2000:])
        return 1
    try:
        r = subprocess.run([exe], capture_output=True, text=True, env=env, timeout=120)
    except subprocess.TimeoutExpired:
        print("FAIL  driver did not finish within 120 s")
        return 1
    print(r.stdout, end="")
    fails = source_checks() + (1 if out else 0)
    print("source checks and build: %d failed; driver exit %d" % (fails, r.returncode))
    return r.returncode or (1 if fails else 0)


if __name__ == "__main__":
    raise SystemExit(main())
