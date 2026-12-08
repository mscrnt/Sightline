"""Build and run tools/windows/test-wheel-objectives.c against the real
objective reader (src/native/sl_wheel_objectives.c, compiled with the game's
flags and include path, as the build compiles it) and the real placement
(src/gfx/sl_wheel_objlayout.c); and tools/windows/test-wheel-producer.c, which
includes the real game-thread producer (src/native/sl_weapon_wheel.c) under
the same flags against stubbed game accessors - the gun categories, spent
single-use items and the confirm beep. No game, ROM or window.

usage: wheelobjtest.py <new or empty work directory> [--arch x64|x86]
                       [--gcc <gcc for that arch>] [--trapv]
Exit 0 when every check passes.
"""
import argparse
import os
import re
import subprocess
import sys

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
GAME = ["-DVERSION_US", "-DLANG_US", "-DREFRESH_NTSC", "-DLEFTOVERDEBUG",
        "-DLEFTOVERSPECTRUM", "-DBUGFIX_R0", "-DBYTEMATCH", "-DTARGET_N64",
        "-D_LANGUAGE_C", "-mno-ms-bitfields", "-std=gnu89",
        "-fno-toplevel-reorder", "-fms-extensions", "-fno-builtin", "-fno-common",
        "-w", "-O1", "-fno-strict-aliasing", "-I.", "-Iinclude", "-Iinclude/PR",
        "-Isrc", "-Isrc/game", "-Isrc/inflate", "-Isrc/libultra"]
HOST = ["-O1", "-Wall", "-Werror=implicit-function-declaration",
        "-Isrc/native", "-Isrc/gfx"]


def run(cmd, env):
    p = subprocess.run(cmd, cwd=REPO, env=env, capture_output=True, text=True)
    return p.returncode, p.stdout + p.stderr


def check_draw_source():
    """The list is drawn as rows and marks only: sdl_wheel_objectives_draw in
    src/gfx/sl_gfx_sdl.c fills no panel or border and writes no title. Read
    from the source, since the harness has no GL. Returns failures."""
    path = os.path.join(REPO, "src", "gfx", "sl_gfx_sdl.c")
    with open(path, encoding="utf-8") as f:
        text = f.read()
    start = text.find("static void sdl_wheel_objectives_draw(")
    end = text.find("\nstatic ", start + 1)
    body = text[start:end] if start >= 0 and end > start else ""
    checks = [
        ("objective draw found in sl_gfx_sdl.c", bool(body)),
        ("objective draw fills no panel (no GL_QUADS / polygon / triangle fill)",
         bool(body) and not any(k in body for k in ("GL_QUADS", "GL_POLYGON", "GL_TRIANGLE"))),
        ("objective draw outlines no border (no GL_LINE_LOOP / GL_LINE_STRIP)",
         bool(body) and "GL_LINE_LOOP" not in body and "GL_LINE_STRIP" not in body),
        ("objective draw writes no title", bool(body) and '"OBJECTIVES' not in body),
        ("objective draw puts each mark at its row's mark_x", "r->mark_x" in body),
    ]
    # The pointer is drawn through the shared mapping, scaled to the ring -
    # not one pixel per unit - and the ring's radius comes from the shared
    # definition the input and the tests use.
    wheel = text[text.find("static void sdl_weapon_wheel_draw("):]
    wheel = wheel[:wheel.find("\nstatic ", 1)]
    # The list's glyph scale is the ring's name scale: chosen once by the
    # shared sl_wheel_name_scale, used for the slot names, and passed into the
    # objective layout - not derived again from the screen.
    checks += [
        ("slot names use the shared sl_wheel_name_scale over the slice chord",
         "sl_wheel_name_scale(names, SL_WHEEL_SLOTS, slot_limit)" in wheel
         and "slot_limit = sl_wheel_slot_limit_px(radius)" in wheel
         and "e->name, name_scale," in wheel),
        ("the objective list is drawn at the names' scale",
         "sdl_wheel_objectives_draw(&v, w, h, cx, cy, radius, name_scale)" in wheel
         and "&ring, name_scale, &L)" in body),
        ("no screen-height scale is left in the renderer",
         "sl_wol_scale_preferred" not in text and "sl_wol_scale_floor" not in text),
    ]
    checks += [
        ("wheel draw takes its radius from sl_wheel_radius_px", "sl_wheel_radius_px(w, h)" in wheel),
        ("pointer drawn through sl_wheel_pointer_px, not raw units",
         "sl_wheel_pointer_px(v.x, v.y, radius" in wheel and "(float) v.x" not in wheel),
    ]
    # The AKIMBO slots: the production label table names both pairing slots
    # AKIMBO at their positions (5 LONGARM's, 6 SIDEARM's), and the renderer
    # draws the cue through the shared layout for exactly the pairing slots
    # and names an empty one NO PAIR. The geometry is checked in the harness.
    ww = open(os.path.join(REPO, "src", "native", "sl_weapon_wheel.c"), encoding="utf-8").read()
    lab = re.search(r"sl_wheel_slot_label\[SL_WHEEL_SLOTS\]\s*=\s*\{(.*?)\};", ww, re.S)
    labels = re.findall(r'"([^"]*)"', lab.group(1)) if lab else []
    hand = re.search(r"sl_wheel_slot_hand_of\[SL_WHEEL_SLOTS\]\s*=\s*\{(.*?)\};", ww, re.S)
    hand_of = [t.strip() for t in hand.group(1).split(",")] if hand else []
    checks += [
        ("slot labels clockwise from the top: SIDEARM MELEE EXPLOSIVE EQUIPMENT LONGARM AKIMBO AKIMBO",
         labels == ["SIDEARM", "MELEE", "EXPLOSIVE", "EQUIPMENT", "LONGARM", "AKIMBO", "AKIMBO"]),
        ("the two AKIMBO slots pair with LONGARM (5) and SIDEARM (6)",
         hand_of == ["-1", "-1", "-1", "-1", "-1", "SL_WHEEL_SLOT_LONGARM_R", "SL_WHEEL_SLOT_SIDEARM_R"]),
        ("the renderer draws the paired-guns cue through sl_wheel_akimbo_layout for pairing slots only",
         "sl_wheel_slot_hand_of[i] >= 0\n                && sl_wheel_akimbo_layout(sx, sl_wheel_slot_label[i], slot_limit," in wheel
         and "sdl_wheel_akimbo_icon(icon_x, sy - 23.0f)" in wheel),
        ("an empty AKIMBO slot is labelled NO PAIR", '"NO PAIR"' in wheel),
    ]
    inp = open(os.path.join(REPO, "src", "platform", "sl_input.c"), encoding="utf-8").read()
    point = inp[inp.find("static void wheel_point("):]
    point = point[:point.find("\n}\n")]
    checks += [
        ("wheel input moves and hit-tests through the shared pointer functions",
         "sl_wheel_pointer_move(" in point and "sl_wheel_pointer_slot(" in point
         and "100" not in point),
    ]
    fails = 0
    for what, ok in checks:
        print("%s  %s" % ("ok  " if ok else "FAIL", what))
        fails += 0 if ok else 1
    return fails


def check_producer_source():
    """What the harnesses cannot see by running: the producer has ONE sound
    call, inside wheel_equip and guarded by the equipment rule, so no other
    path (release, click, tap, replay) can sound on its own; and the input
    model offers no SPENT entry and gives each right-hand gun slot its own
    category list, with no shared pool left behind. Returns failures."""
    ww = open(os.path.join(REPO, "src", "native", "sl_weapon_wheel.c"), encoding="utf-8").read()
    code = "\n".join(l for l in ww.splitlines()
                     if not l.lstrip().startswith(("*", "/*", "//")))
    eq = ww[ww.find("static void wheel_equip("):]
    eq = eq[:eq.find("\n}\n")]
    inp = open(os.path.join(REPO, "src", "platform", "sl_input.c"), encoding="utf-8").read()
    lay = inp[inp.find("static void wheel_layout("):]
    lay = lay[:lay.find("\n}\n")]
    tot = inp[inp.find("static int wheel_slot_total("):]
    tot = tot[:tot.find("\n}\n")]
    checks = [
        ("the producer has exactly one sndPlaySfx call", code.count("sndPlaySfx(") == 1),
        ("... it is wheel_equip's, under `if (beep)`",
         "if (beep)\n        sndPlaySfx(" in eq),
        ("... and beep is the EQUIPMENT class of the entry equipped",
         "beep = wheel_class_for(item, wheel_prop_obj(bondinvGetItemByIndex(index)))\n"
         "           == SL_WHEEL_CLASS_EQUIPMENT;" in eq),
        ("the producer marks SPENT entries and keeps them (no index shift)",
         "e->flags |= SL_WHEEL_ITEM_SPENT;" in ww and "next.count = count;" in ww),
        ("the serial advances when an entry's SPENT mark flips",
         "& SL_WHEEL_ITEM_SPENT) != 0) { changed = 1; break; }" in ww),
        ("the input model leaves SPENT entries out of the class lists and both category lists",
         lay.count("SL_WHEEL_ITEM_SPENT) != 0) continue;") == 2),
        ("each right-hand gun slot cycles its own category list; no shared gun pool remains",
         "g_wheel_guns" not in inp and "wheel_pool_taken" not in inp
         and "g_wheel_pool_n[p]" in tot),
        ("no SIDEARM / LONGARM fallback crosses categories (seated from wheel_pool_of only)",
         "p = wheel_pool_of(s);" in lay and "SL_WHEEL_ITEM_ONEHAND" not in inp),
    ]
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
    ap.add_argument("--trapv", action="store_true",
                    help="build the placement and the harness with -ftrapv, so a signed "
                         "overflow aborts the run instead of wrapping")
    a = ap.parse_args()
    host = HOST + (["-ftrapv"] if a.trapv else [])
    gcc = a.gcc or (r"C:\msys64\mingw64\bin\gcc.exe" if a.arch == "x64"
                    else r"C:\msys64\mingw32\bin\gcc.exe")
    m = "-m64" if a.arch == "x64" else "-m32"
    work = os.path.abspath(a.work)
    os.makedirs(work, exist_ok=True)
    if os.listdir(work):
        print("work directory must be new or empty: %s" % work)
        return 2
    env = dict(os.environ)
    env["PATH"] = os.path.dirname(gcc) + os.pathsep + env.get("PATH", "")
    objs = []
    for src, flags in (("src/native/sl_wheel_objectives.c",
                        GAME + ["-Isrc/native", "-Werror=implicit-function-declaration"]),
                       ("src/gfx/sl_wheel_objlayout.c", host),
                       ("tools/windows/test-wheel-objectives.c", host)):
        o = os.path.join(work, os.path.basename(src) + ".o")
        rc, out = run([gcc, m] + flags + ["-c", src, "-o", o], env)
        if rc != 0 or "warning" in out:
            print("compile %s: %s\n%s" % ("failed" if rc else "warned", src, out[-2000:]))
            if rc != 0:
                return 1
        objs.append(o)
    exe = os.path.join(work, "wheelobj.exe")
    rc, out = run([gcc, m, "-o", exe] + objs, env)
    if rc != 0:
        print("link failed\n%s" % out[-3000:])
        return 1
    # A wrapped 64-bit square once left the pointer's ceiling-root loop
    # spinning, so a harness that does not finish is a failure, not a wait.
    try:
        p = subprocess.run([exe], capture_output=True, text=True, env=env, timeout=300)
    except subprocess.TimeoutExpired as e:
        sys.stdout.write(e.stdout.decode("utf-8", "replace") if isinstance(e.stdout, bytes) else (e.stdout or ""))
        print("FAIL  harness (%s) did not finish within 300 s" % a.arch)
        return 1
    sys.stdout.write(p.stdout)
    if p.stderr.strip():
        print("[stderr]\n" + p.stderr.strip())
    print("harness (%s) exit %d" % (a.arch, p.returncode))

    # The producer harness includes src/native/sl_weapon_wheel.c itself, so it
    # is one translation unit built with the game's flags, as the build builds
    # the producer.
    prod_o = os.path.join(work, "test-wheel-producer.c.o")
    rc, out = run([gcc, m] + GAME + ["-Isrc/native", "-Werror=implicit-function-declaration",
                                     "-c", "tools/windows/test-wheel-producer.c", "-o", prod_o], env)
    if rc != 0:
        print("compile failed: tools/windows/test-wheel-producer.c\n%s" % out[-3000:])
        return 1
    prod_exe = os.path.join(work, "wheelprod.exe")
    rc, out = run([gcc, m, "-o", prod_exe, prod_o], env)
    if rc != 0:
        print("producer link failed\n%s" % out[-3000:])
        return 1
    try:
        q = subprocess.run([prod_exe], capture_output=True, text=True, env=env, timeout=120)
    except subprocess.TimeoutExpired:
        print("FAIL  producer harness (%s) did not finish within 120 s" % a.arch)
        return 1
    sys.stdout.write(q.stdout)
    if q.stderr.strip():
        print("[stderr]\n" + q.stderr.strip())
    print("producer harness (%s) exit %d" % (a.arch, q.returncode))

    source_fails = check_draw_source() + check_producer_source()
    print("draw-source checks: %d failed" % source_fails)
    return p.returncode or q.returncode or (1 if source_fails else 0)


if __name__ == "__main__":
    raise SystemExit(main())
