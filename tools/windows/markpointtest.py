#!/usr/bin/env python3
"""markpointtest.py - the self-test for the F8 mark's point inspection.

    .venv\\Scripts\\python.exe -I -B tools\\windows\\markpointtest.py [workdir]
                                     [--old-reader <path to an earlier reader>]

Run from the repository root. Exits 0 when every case passes and 1 if any
fails, naming them. It writes nothing into the repository: fixtures go into the
work directory it prints, and it DELETES NOTHING.

WHAT IT TESTS, AND WHY EACH CASE IS HERE

  THE OFF-CENTRE CASE IS THE WHOLE POINT, so it is first and it carries its own
  negative control. The synthetic frame's CENTRE is ordinary wall geometry and
  its defect is a rectangle elsewhere - the shape of the Dam mark that prompted
  the feature, which reported primary want=8 drew=8 and an opaque centre pixel
  while a large blue hole sat at the gate. The test asks the reader about the
  HOLE, asks it again about the CENTRE, and asserts that the centre's answer is
  WRONG about the hole. A centre-only implementation produces the centre's
  answer for every pixel, so that assertion is what makes a centre-only
  implementation fail this suite rather than pass it quietly.

  FALSE CERTAINTY IS TESTED SEPARATELY FROM ABSENT DATA, because the two have
  different failure modes. A reader that reports nothing is useless; a reader
  that reports a confident wrong answer is worse than useless, and three such
  answers were found in the first version of this reader:

    the depth OWNER was "the nearest cover", which names a draw with ZWRITE
    CLEAR whenever its depth coincides and picks one arbitrarily when several
    depth writers coincide;

    the room LEDGER printed categorical "NEVER SUBMITTED" / "no coverage" rows
    even when the submission table or the catalog was flagged incomplete - and
    the row is what gets quoted, not the header's caveat;

    the HEADER's counts were never checked against the chunks behind them, so a
    missing or short TRIS chunk read as a frame where nothing drew, which is
    one of the four answers this record exists to give.

  Each of those has cases below, and each is also run against an earlier reader
  (--old-reader) to show it FAILING there - a correction nobody can see failing
  before it is applied is not demonstrably a correction.

  FIXTURES COME FROM THE PRODUCTION WRITER. tools/windows/test-markpt.c links
  src/gfx/sl_markpt.c and drives the same API the display-list interpreter
  drives, so the bytes under test are the bytes the game writes. Nothing here
  encodes the sidecar format itself. The corrupted fixtures are PRODUCTION
  files edited and RESEALED with a valid CRC, so the checksum cannot be what
  catches them and the check under test has to do the work.

  THE COMPANION RECORD'S FORMAT IS PULLED OUT OF THE PRODUCTION SOURCE rather
  than retyped. The reader parses the room table, the requested-room set and
  the section boundary out of the mark's .txt; those lines are written by
  src/native/sl_game_query.c and src/gfx/sl_gfx_dl.c. This test EXTRACTS those
  printf format strings from those files and formats the fixture with them. A
  format change there therefore changes the fixture, and a format change that
  breaks the parser fails here - instead of the test passing against a fixture
  that drifted away from what the game writes.

  The .bmp is written here to the documented 24-bit bottom-up BMP layout; the
  correspondence between THIS reader and the engine's own BMP writer is
  established by a live mark, not by this file.
"""

import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PY = os.path.join(REPO, ".venv", "Scripts", "python.exe")
TOOL = os.path.join(REPO, "tools", "sightline", "markpoint.py")
HARNESS = os.path.join(REPO, "tools", "windows", "test-markpt.c")
WRITER = os.path.join(REPO, "src", "gfx", "sl_markpt.c")
GFX = os.path.join(REPO, "src", "gfx")
QUERY = os.path.join(REPO, "src", "native", "sl_game_query.c")
DLSRC = os.path.join(REPO, "src", "gfx", "sl_gfx_dl.c")

FW, FH = 64, 48

# The scene the harness builds, in GL coordinates (y counts from the BOTTOM).
# Kept here as the EXPECTED side of the test; the harness builds the same
# rectangles from its own copy, and a disagreement between the two shows up as
# a failing assertion rather than as a quietly agreeing pair.
WALL = (0, 40, 0, FH, 0.40)
FAR_FACE = (44, 60, 4, 20, 0.70)
NEAR_FACE = (44, 60, 4, 20, 0.30)
HOLE = (44, 60, 28, 44)

ROOM_TABLE = [
    (10, 1, 0x0E001000, 0),
    (11, 1, 0x0E002000, 0),
    (12, 1, 0x0E003000, 0),
    (13, 1, 0x0E005000, 0),
    (14, 1, 0x0E004000, 0),
]
REQUESTED = [(10, 0), (11, 1), (12, 2), (14, 3)]
TABLE_MAX = 137                      # as a Dam record carries it: below the
                                     # 256-room print scan, so the table is
                                     # provably the whole of what is loaded

# HEAD payload field offsets, from the spec in src/gfx/sl_markpt.h. Used only
# to CORRUPT a production file in a specific, named way.
H_WIN_W = 20
H_FLAGS = 60
H_TRIS_EMITTED = 64
H_TRIS_FRONT = 68
H_TRIS_CATALOGUED = 72
H_SUBS_RECORDED = 80
F_DEPTH = 0x0001

FAILURES = []


def fail(name, why):
    FAILURES.append((name, why))
    print("FAIL  %s" % name)
    for line in str(why).splitlines():
        print("      %s" % line)


def ok(name, note=""):
    print("ok    %s%s" % (name, ("  (%s)" % note) if note else ""))


# ------------------------------------------------- production format strings --


def c_literal(src, needle):
    """The C string literal in `src` that contains `needle`, unescaped.

    Deliberately narrow: it matches one complete double-quoted literal on one
    line. Every format string this test needs is written that way in the
    production sources, and a literal that has since been split across lines
    will not match - which fails the test instead of silently falling back to a
    retyped copy.
    """
    for m in re.finditer(r'"((?:[^"\\]|\\.)*)"', src):
        lit = m.group(1)
        if needle in lit:
            return (lit.replace("\\n", "\n").replace("\\t", "\t")
                       .replace('\\"', '"').replace("\\\\", "\\"))
    raise AssertionError("no single-line C string literal contains %r" % needle)


def load_text_formats():
    with open(QUERY, "r", encoding="utf-8", errors="replace") as f:
        q = f.read()
    with open(DLSRC, "r", encoding="utf-8", errors="replace") as f:
        d = f.read()
    return {
        "req_head": c_literal(q, "requested-primary   %d candidate room(s)"),
        "win_head": c_literal(q, "requested-windows   per entry:"),
        "win_row": c_literal(q, "room %-4d order %d  window ["),
        "tab_head": c_literal(q, "room-table          loaded rooms"),
        "tab_max": c_literal(q, "as well as by the resolver. max=%d"),
        "tab_row": c_literal(q, "room %-4d loaded=%d primary-dl="),
        # The section that follows the game's half. Its presence after the last
        # room-table row is how the reader proves the [rooms] section was not
        # cut off by a filled report buffer.
        "subs_head": c_literal(d, "[submitted-lists]"),
    }


def write_record(path, fmts, with_rooms=True, req_count=None,
                 table_max=TABLE_MAX, close_section=True, requested=None):
    """A mark .txt fixture, with the room lines in the production format."""
    requested = REQUESTED if requested is None else requested
    if req_count is None:
        req_count = len(requested)
    out = []
    out.append("sightline bug mark 1\n")
    out.append("=====================\n")
    out.append("\n[mark]\nmark-number         1\n")
    if with_rooms:
        out.append("\n[rooms]\nstage-id            33\n")
        out.append(fmts["req_head"] % req_count)
        out.append("                    rooms:")
        for room, _o in requested:
            out.append(" %d" % room)
        out.append("\n")
        out.append(fmts["win_head"])
        for room, order in requested:
            out.append(fmts["win_row"] % (room, order, 0.0, 0.0,
                                          float(FW), float(FH)))
        # The room-table heading is three concatenated literals in the
        # production source; only the last carries max=.
        out.append(fmts["tab_head"])
        if table_max is not None:
            out.append(fmts["tab_max"] % table_max)
        for room, loaded, prim, sec in ROOM_TABLE:
            out.append(fmts["tab_row"] % (room, loaded, prim, sec))
    if close_section:
        out.append("\n")
        out.append(fmts["subs_head"])
        out.append("(the submission table itself is in the sidecar)\n")
    with open(path, "w", encoding="utf-8", newline="") as f:
        f.write("".join(out))


def colour_at(gx, gy):
    x0, x1, y0, y1, _z = WALL
    if x0 <= gx < x1 and y0 <= gy < y1:
        return (128, 128, 128)
    x0, x1, y0, y1, _z = NEAR_FACE
    if x0 <= gx < x1 and y0 <= gy < y1:
        return (200, 40, 40)
    x0, x1, y0, y1 = HOLE
    if x0 <= gx < x1 and y0 <= gy < y1:
        return (24, 32, 160)          # the blue hole
    return (16, 16, 16)


def write_bmp(path):
    stride = ((FW * 3) + 3) & ~3
    data = bytearray(stride * FH)
    for gy in range(FH):
        for gx in range(FW):
            r, g, b = colour_at(gx, gy)
            o = gy * stride + gx * 3     # BMP row 0 is the BOTTOM row, as GL's
            data[o + 0] = b
            data[o + 1] = g
            data[o + 2] = r
    hdr = bytearray(54)
    hdr[0:2] = b"BM"
    struct.pack_into("<I", hdr, 2, 54 + len(data))
    struct.pack_into("<I", hdr, 10, 54)
    struct.pack_into("<I", hdr, 14, 40)
    struct.pack_into("<i", hdr, 18, FW)
    struct.pack_into("<i", hdr, 22, FH)
    struct.pack_into("<H", hdr, 26, 1)
    struct.pack_into("<H", hdr, 28, 24)
    struct.pack_into("<I", hdr, 34, len(data))
    with open(path, "wb") as f:
        f.write(bytes(hdr))
        f.write(bytes(data))


# ------------------------------------------------------------------ plumbing --


def find_gcc():
    for p in (os.environ.get("SL_GCC"),
              r"C:\msys64\mingw64\bin\gcc.exe",
              r"C:\msys64\mingw32\bin\gcc.exe"):
        if p and os.path.exists(p):
            return p
    w = shutil.which("gcc")
    if w:
        return w
    return None


def run_reader(tool, args):
    cmd = [PY, "-I", "-B", tool] + list(args)
    p = subprocess.run(cmd, capture_output=True, text=True, cwd=REPO)
    return p.returncode, p.stdout + p.stderr


def must_contain(name, text, needles, rc=None, want_rc=None):
    missing = [n for n in needles if n not in text]
    if want_rc is not None and rc != want_rc:
        fail(name, "exit code %r, expected %r\n--- output ---\n%s"
             % (rc, want_rc, text))
        return False
    if missing:
        fail(name, "missing from the report: %s\n--- output ---\n%s"
             % (missing, text))
        return False
    ok(name)
    return True


def must_not_contain(name, text, needles):
    present = [n for n in needles if n in text]
    if present:
        fail(name, "present and should not be: %s\n--- output ---\n%s"
             % (present, text))
        return False
    ok(name)
    return True


def expect(name, cond, why):
    if cond:
        ok(name)
    else:
        fail(name, why)


# --------------------------------------------------------------- chunk edits --


def chunks(buf):
    out = []
    off = 16
    while off + 8 <= len(buf):
        tag = bytes(buf[off:off + 4])
        (size,) = struct.unpack_from("<I", buf, off + 4)
        out.append((tag, off, size))
        off += 8 + size
    return out


def head_payload(buf):
    for tag, off, _size in chunks(buf):
        if tag == b"HEAD":
            return off + 8
    raise AssertionError("no HEAD chunk")


def patch_head(buf, field, value):
    struct.pack_into("<I", buf, head_payload(buf) + field, value & 0xFFFFFFFF)
    return buf


def read_head(buf, field):
    (v,) = struct.unpack_from("<I", buf, head_payload(buf) + field)
    return v


def drop_chunk(buf, tag):
    for t, off, size in chunks(buf):
        if t == tag:
            return bytearray(buf[:off]) + bytearray(buf[off + 8 + size:])
    raise AssertionError("no %r chunk to drop" % tag)


def reseal(buf):
    """Recompute ENDF over edited bytes, so a case tests ONE thing.

    Without this, every edit below would be caught by the checksum and the
    header-consistency, record-size and length checks would never be reached -
    a suite that passes for the wrong reason. A resealed file is exactly what a
    writer with a counting bug, or a deliberate edit, produces: valid CRC,
    inconsistent contents.
    """
    buf = bytearray(buf)
    for tag, off, _size in chunks(buf):
        if tag == b"ENDF":
            struct.pack_into("<I", buf, off + 8, off)
            struct.pack_into("<I", buf, off + 12,
                             zlib.crc32(bytes(buf[:off])) & 0xFFFFFFFF)
            return buf
    raise AssertionError("no ENDF to reseal")


def main():
    work = None
    old_reader = None
    argv = sys.argv[1:]
    i = 0
    while i < len(argv):
        if argv[i] == "--old-reader":
            i += 1
            old_reader = os.path.abspath(argv[i]) if i < len(argv) else None
        elif work is None:
            work = os.path.abspath(argv[i])
        i += 1

    if not os.path.exists(PY):
        print("markpointtest: %s is missing; run from the repository root" % PY)
        return 1
    gcc = find_gcc()
    if gcc is None:
        print("markpointtest: no gcc found. Set SL_GCC, or install MSYS2's")
        print("               mingw-w64 gcc. NOT SKIPPED: the fixtures must")
        print("               come from the production writer and cannot be")
        print("               produced without a compiler.")
        return 1
    if old_reader is not None and not os.path.exists(old_reader):
        print("markpointtest: --old-reader %s does not exist" % old_reader)
        return 1

    if work is None:
        work = tempfile.mkdtemp(prefix="markpt-")
    else:
        os.makedirs(work, exist_ok=True)
    print("markpointtest: gcc        %s" % gcc)
    print("markpointtest: work dir   %s  (nothing is deleted)" % work)
    print("markpointtest: old reader %s"
          % (old_reader if old_reader else
             "NOT GIVEN - the earlier-reader controls are not run"))

    # The compiler's own directory has to be on PATH for its child processes
    # and its DLLs: invoking it by absolute path alone exits non-zero with no
    # diagnostic at all, which reads as a compile error and is not one.
    env = dict(os.environ)
    env["PATH"] = os.path.dirname(gcc) + os.pathsep + env.get("PATH", "")

    exe = os.path.join(work, "test-markpt.exe")
    cmd = [gcc, "-O1", "-Wall", "-Wextra", "-I", GFX, HARNESS, WRITER,
           "-o", exe]
    p = subprocess.run(cmd, capture_output=True, text=True, cwd=REPO, env=env)
    if p.returncode != 0:
        print("markpointtest: the harness did not compile (gcc exit %d)"
              % p.returncode)
        print(p.stdout + p.stderr)
        return 1
    if p.stderr.strip():
        print("markpointtest: compiler diagnostics (not fatal):")
        print(p.stderr.rstrip())
    ok("harness compiles against the production writer")

    try:
        fmts = load_text_formats()
        ok("record formats extracted from the production sources",
           "%d format(s)" % len(fmts))
    except AssertionError as e:
        fail("record formats extracted from the production sources", e)
        return 1

    def scene(name, **kw):
        d = os.path.join(work, name)
        os.makedirs(d, exist_ok=True)
        pt = os.path.join(d, "mark-001.pt")
        r = subprocess.run([exe, name, pt], capture_output=True, text=True,
                           env=env)
        if r.returncode != 0:
            raise AssertionError("harness scene %s failed: %s"
                                 % (name, r.stdout + r.stderr))
        write_record(os.path.join(d, "mark-001.txt"), fmts, **kw)
        write_bmp(os.path.join(d, "mark-001.bmp"))
        return pt

    def tool(args):
        return run_reader(TOOL, args)

    base = scene("base")
    ok("scene 'base' written by the production writer",
       "%d bytes" % os.path.getsize(base))

    cx, ciy = FW // 2, FH // 2 - 1       # image y for GL y = FH/2
    hole_gx, hole_gy = 50, 35
    hole_iy = FH - 1 - hole_gy
    ov_gx, ov_gy = 50, 12
    ov_iy = FH - 1 - ov_gy

    # ---- 1. THE OFF-CENTRE DEFECT ---------------------------------------
    rc, hole = tool([base, "-x", str(hole_gx), "-y", str(hole_iy)])
    must_contain("off-centre hole: the pixel is reported as uncovered",
                 hole,
                 ["exact-covers         0 catalogued triangle(s)",
                  "CASE (c): NO CATALOGUED GEOMETRY COVERS THIS PIXEL",
                  "depth                1.000000000",
                  "AT OR BEYOND THE FAR PLANE",
                  "colour               r=24 g=32 b=160"],
                 rc, 0)
    must_contain("off-centre hole: case (b) is named for the missing room",
                 hole, ["(b) REQUESTED, NEVER SUBMITTED"])
    must_contain("off-centre hole: case (a) is named for the unrequested room",
                 hole, ["(a) loaded but NEVER REQUESTED this frame: 13"])
    must_contain("off-centre hole: case (c) is named for a room that drew "
                 "elsewhere", hole,
                 ["(c) drew, no coverage at this pixel",
                  "(c) submitted, DREW NOTHING"])
    # (a)-(d) all four, in one complete-evidence report. This is the check that
    # the softening below has not cost the distinctions it is protecting.
    expect("the four cases stay distinguishable when the evidence is complete",
           all(s in hole for s in
               ["(a) loaded but NEVER REQUESTED",
                "(b) REQUESTED, NEVER SUBMITTED",
                "(c) submitted, DREW NOTHING",
                "(c) drew, no coverage at this pixel"])
           and "indeterminate" not in hole,
           "one of the four verdicts is missing, or an indeterminate verdict "
           "appeared on complete evidence:\n" + hole)

    # ---- 2. THE CENTRE, AND THE NEGATIVE CONTROL -------------------------
    rc, centre = tool([base, "-x", str(cx), "-y", str(ciy)])
    must_contain("centre pixel: owned by the wall, with its list and offset",
                 centre,
                 ["CASE (d) RESOLVED",
                  "room 10 primary",
                  "0e001000",
                  "interpolated-z     0.400000",
                  "colour               r=128 g=128 b=128"],
                 rc, 0)

    print("")
    print("  --- negative control: what a CENTRE-ONLY record says about the")
    print("      off-centre hole at image (%d,%d) ---" % (hole_gx, hole_iy))
    for line in centre.splitlines():
        if ("CASE" in line or line.startswith("owner")
                or line.startswith("colour") or line.startswith("depth")
                or "exact-covers" in line):
            print("      %s" % line)
    print("")
    must_contain("centre-only control FAILS on the hole: it claims a covered, "
                 "owned wall pixel", centre,
                 ["CASE (d) RESOLVED", "room 10 primary"])
    must_not_contain("centre-only control FAILS on the hole: it never reports "
                     "the uncovered far-plane pixel the hole is", centre,
                     ["CASE (c): NO CATALOGUED GEOMETRY COVERS THIS PIXEL",
                      "AT OR BEYOND THE FAR PLANE",
                      "r=24 g=32 b=160"])
    expect("centre and off-centre verdicts differ (a centre-only reader cannot "
           "produce both)",
           ("CASE (d) RESOLVED" in centre) and ("CASE (d) RESOLVED" not in hole),
           "both reports reached the same verdict")

    # ---- 3. CASE (d): covered, and did not win the depth plane -----------
    rc, ov = tool([base, "-x", str(ov_gx), "-y", str(ov_iy)])
    must_contain("overlap pixel: the nearer list wrote the depth plane",
                 ov,
                 ["exact-covers         2 catalogued triangle(s)",
                  "CASE (d) RESOLVED",
                  "05001000",
                  "interpolated-z     0.300000",
                  "behind the depth plane: covered, did not win",
                  "colour               r=200 g=40 b=40"],
                 rc, 0)
    must_contain("overlap pixel: the loser is named as a room, by lookup",
                 ov, ["room 11 primary"])

    # ---- 4. OWNER SELECTION: a matching cover that cannot have written ---
    nozw = scene("nozwrite")
    rc, t_nozw = tool([nozw, "-x", "10", "-y", "10"])
    must_contain("a matching cover with ZWRITE CLEAR is NOT named the writer",
                 t_nozw,
                 ["NO DEPTH WRITER MATCHES",
                  "EVERY ONE OF THEM HAS ZWRITE CLEAR",
                  "matches the depth plane with ZWRITE CLEAR: cannot have "
                  "written it",
                  "coincident 1/1"],
                 rc, 0)
    must_not_contain("a matching cover with ZWRITE CLEAR yields no owner and "
                     "no resolved case (d)", t_nozw,
                     ["CASE (d) RESOLVED", "owner  "])

    # ---- 5. OWNER SELECTION: several matching depth writers --------------
    amb = scene("ambiguous")
    rc, t_amb = tool([amb, "-x", "10", "-y", "10"])
    must_contain("several matching depth writers are reported as AMBIGUOUS",
                 t_amb,
                 ["CASE (d), AMBIGUOUS: 2 depth-write candidate(s)",
                  "none",
                  "candidate 1/2",
                  "candidate 2/2",
                  "room 10 primary",
                  "room 11 primary",
                  "depth-write candidate (ambiguous)"],
                 rc, 0)
    must_not_contain("several matching depth writers yield no single owner",
                     t_amb, ["CASE (d) RESOLVED", "owner  "])

    # ---- 6. OWNER SELECTION: the positive case still resolves ------------
    dec = scene("decal")
    rc, t_dec = tool([dec, "-x", "10", "-y", "10"])
    must_contain("one depth writer beside a coincident non-writer still "
                 "resolves", t_dec,
                 ["CASE (d) RESOLVED",
                  # The covering half of the writer's quad, whichever of its
                  # two triangles that is - the quad is split on a diagonal and
                  # pinning the sequence number would be pinning the split.
                  "room 10 primary",
                  "ALSO MATCHING, AND NOT THE WRITER: 1 cover(s)",
                  "sole depth-write candidate: wrote the depth plane",
                  "matches the depth plane with ZWRITE CLEAR: cannot have "
                  "written it"],
                 rc, 0)

    # ---- 7. OWNER SELECTION: a truncated catalog undermines a sole match -
    cap = scene("cap")
    rc, t_cap = tool([cap, "-x", str(cx), "-y", str(ciy)])
    must_contain("a truncated catalog downgrades a sole match to a candidate",
                 t_cap,
                 ["SOLE DEPTH-WRITE CANDIDATE, NOT PROVEN",
                  "the catalog is incomplete",
                  "candidate            seq=",
                  "depth-write candidate, not proven",
                  "DROPPED at the 32768-record cap",
                  "coverage-is-a-floor"],
                 rc, 0)
    must_not_contain("a truncated catalog yields no owner", t_cap,
                     ["CASE (d) RESOLVED"])

    # ---- 8. LEDGER: a truncated submission table -------------------------
    sl = scene("subslost")
    rc, t_sl = tool([sl, "-x", str(hole_gx), "-y", str(hole_iy)])
    must_contain("a truncated submission table withdraws NEVER SUBMITTED",
                 t_sl,
                 ["EVIDENCE IS A FLOOR for the negative verdicts below",
                  "the submission table lost 12 node(s)",
                  "indeterminate: NOT OBSERVED submitted in the recorded "
                  "portion",
                  "indeterminate: submitted, no triangle attributed to it in "
                  "the recorded portion"],
                 rc, 0)
    must_not_contain("a truncated submission table prints no categorical "
                     "NEVER SUBMITTED row", t_sl,
                     ["(b) REQUESTED, NEVER SUBMITTED",
                      "(c) submitted, DREW NOTHING"])
    must_contain("a truncated submission table keeps POSITIVE observations",
                 t_sl, ["(c) drew, no coverage at this pixel"])

    # ---- 9. LEDGER: a truncated catalog ----------------------------------
    rc, t_capled = tool([cap, "-x", str(hole_gx), "-y", str(hole_iy)])
    must_contain("a truncated catalog withdraws 'no coverage at this pixel'",
                 t_capled,
                 ["the catalog dropped",
                  "indeterminate: drew; coverage at this pixel NOT OBSERVED "
                  "in the recorded catalog"],
                 rc, 0)
    must_contain("a truncated catalog keeps the submission-side verdicts",
                 t_capled, ["(b) REQUESTED, NEVER SUBMITTED",
                            "(c) submitted, DREW NOTHING"])

    # ---- 10. LEDGER: an incomplete request list --------------------------
    inc = os.path.join(work, "shortrequest")
    os.makedirs(inc, exist_ok=True)
    shutil.copyfile(base, os.path.join(inc, "mark-001.pt"))
    shutil.copyfile(os.path.join(work, "base", "mark-001.bmp"),
                    os.path.join(inc, "mark-001.bmp"))
    write_record(os.path.join(inc, "mark-001.txt"), fmts, req_count=7)
    rc, t_inc = tool([os.path.join(inc, "mark-001.pt"),
                      "-x", str(hole_gx), "-y", str(hole_iy)])
    must_contain("an incomplete request list withholds case (a)",
                 t_inc,
                 ["(a) WITHHELD",
                  "the record states 7 candidate room(s) and carries 4 window "
                  "row(s)",
                  "That is what was recorded, not a claim that they were never"],
                 rc, 0)
    must_not_contain("an incomplete request list makes no (a) claim either way",
                     t_inc, ["(a) loaded but NEVER REQUESTED",
                             "every room the table lists was in the render "
                             "request"])

    # ---- 11. LEDGER: a room table past its print scan --------------------
    bnd = os.path.join(work, "boundedtable")
    os.makedirs(bnd, exist_ok=True)
    shutil.copyfile(base, os.path.join(bnd, "mark-001.pt"))
    shutil.copyfile(os.path.join(work, "base", "mark-001.bmp"),
                    os.path.join(bnd, "mark-001.bmp"))
    write_record(os.path.join(bnd, "mark-001.txt"), fmts, table_max=300)
    rc, t_bnd = tool([os.path.join(bnd, "mark-001.pt"),
                      "-x", str(hole_gx), "-y", str(hole_iy)])
    must_contain("a room table past the print scan withholds case (a)",
                 t_bnd,
                 ["(a) WITHHELD",
                  "max=300 is above the 256-room print scan"],
                 rc, 0)

    # ---- 12. LEDGER: a [rooms] section that was cut off ------------------
    cut = os.path.join(work, "cutsection")
    os.makedirs(cut, exist_ok=True)
    shutil.copyfile(base, os.path.join(cut, "mark-001.pt"))
    shutil.copyfile(os.path.join(work, "base", "mark-001.bmp"),
                    os.path.join(cut, "mark-001.bmp"))
    write_record(os.path.join(cut, "mark-001.txt"), fmts, close_section=False)
    rc, t_cut = tool([os.path.join(cut, "mark-001.pt"),
                      "-x", str(hole_gx), "-y", str(hole_iy)])
    must_contain("a [rooms] section with no following section withholds (a)",
                 t_cut,
                 ["(a) WITHHELD",
                  "not followed by [submitted-lists]"],
                 rc, 0)

    # ---- 13. HEADER vs CHUNKS, every mismatch kind, all RESEALED ---------
    with open(base, "rb") as f:
        good = bytearray(f.read())
    bad_dir = os.path.join(work, "corrupt")
    os.makedirs(bad_dir, exist_ok=True)
    write_record(os.path.join(bad_dir, "mark-001.txt"), fmts)
    write_bmp(os.path.join(bad_dir, "mark-001.bmp"))

    def variant(name, buf):
        p = os.path.join(bad_dir, name + ".pt")
        with open(p, "wb") as f:
            f.write(bytes(buf))
        for ext in (".txt", ".bmp"):
            src = os.path.join(bad_dir, "mark-001" + ext)
            dst = os.path.join(bad_dir, name + ext)
            if not os.path.exists(dst):
                shutil.copyfile(src, dst)
        return p

    v_nodpth = variant("head-says-depth-no-chunk",
                       reseal(drop_chunk(good, b"DPTH")))
    rc, t = tool([v_nodpth, "-x", "1", "-y", "1"])
    must_contain("header claims a depth plane with no DPTH chunk: REJECTED",
                 t, ["sidecar-state       REJECTED",
                     "the header and the chunks DISAGREE",
                     "the flags say a depth plane was captured and there is no "
                     "DPTH chunk",
                     "An absent or short chunk is NOT an empty one"], rc, 3)

    b = bytearray(good)
    patch_head(b, H_FLAGS, read_head(b, H_FLAGS) & ~F_DEPTH)
    v = variant("depth-chunk-flag-clear", reseal(b))
    rc, t = tool([v, "-x", "1", "-y", "1"])
    must_contain("a DPTH chunk with the flag clear: REJECTED", t,
                 ["sidecar-state       REJECTED",
                  "a DPTH chunk is present and the flags do not say"], rc, 3)

    b = bytearray(good)
    patch_head(b, H_WIN_W, 999)
    v = variant("depth-dims-vs-window", reseal(b))
    rc, t = tool([v, "-x", "1", "-y", "1"])
    must_contain("a depth plane sized unlike the window: REJECTED", t,
                 ["sidecar-state       REJECTED",
                  "the window is 999x48"], rc, 3)

    b = bytearray(good)
    patch_head(b, H_TRIS_CATALOGUED, read_head(b, H_TRIS_CATALOGUED) + 5)
    patch_head(b, H_TRIS_FRONT, read_head(b, H_TRIS_FRONT) + 5)
    patch_head(b, H_TRIS_EMITTED, read_head(b, H_TRIS_EMITTED) + 5)
    v = variant("tris-count-mismatch", reseal(b))
    rc, t = tool([v, "-x", "1", "-y", "1"])
    must_contain("header catalog count unlike the TRIS chunk: REJECTED", t,
                 ["sidecar-state       REJECTED",
                  "catalogued triangle(s) and the TRIS chunk carries"], rc, 3)

    b = bytearray(good)
    patch_head(b, H_SUBS_RECORDED, read_head(b, H_SUBS_RECORDED) + 3)
    v = variant("subs-count-mismatch", reseal(b))
    rc, t = tool([v, "-x", "1", "-y", "1"])
    must_contain("header submission count unlike the SUBS chunk: REJECTED", t,
                 ["sidecar-state       REJECTED",
                  "submission(s) and the SUBS chunk carries"], rc, 3)

    v = variant("catalog-claimed-no-chunk",
                reseal(drop_chunk(good, b"TRIS")))
    rc, t = tool([v, "-x", "1", "-y", "1"])
    must_contain("header claims a catalog with no TRIS chunk: REJECTED", t,
                 ["sidecar-state       REJECTED",
                  "catalogued triangle(s) and there is no TRIS chunk"], rc, 3)

    v = variant("subs-claimed-no-chunk",
                reseal(drop_chunk(good, b"SUBS")))
    rc, t = tool([v, "-x", "1", "-y", "1"])
    must_contain("header claims submissions with no SUBS chunk: REJECTED", t,
                 ["sidecar-state       REJECTED",
                  "submission(s) and there is no SUBS chunk"], rc, 3)

    b = bytearray(good)
    patch_head(b, H_TRIS_FRONT, read_head(b, H_TRIS_FRONT) + 7)
    v = variant("counts-identity-broken", reseal(b))
    rc, t = tool([v, "-x", "1", "-y", "1"])
    must_contain("a broken stored/dropped count identity: REJECTED", t,
                 ["sidecar-state       REJECTED",
                  "!= catalogued"], rc, 3)

    # ---- 14. the byte-level failure paths from the first round -----------
    cs = chunks(good)
    dpth = [c for c in cs if c[0] == b"DPTH"]
    cut_at = dpth[0][1] + 8 + 2000 if dpth else len(good) // 2
    v = variant("cut-mid-depth", good[:cut_at])
    rc, t = tool([v, "-x", "1", "-y", "1"])
    must_contain("partial write: truncated inside the depth plane is detected",
                 t, ["sidecar-state       REJECTED", "TRUNCATED"], rc, 3)

    v = variant("no-endf", good[:-16])
    rc, t = tool([v, "-x", "1", "-y", "1"])
    must_contain("partial write: a sidecar with no ENDF is refused outright",
                 t, ["sidecar-state       REJECTED", "no ENDF chunk",
                     "INTERRUPTED while writing"], rc, 3)

    b = bytearray(good)
    if dpth:
        b[dpth[0][1] + 8 + 64] ^= 0x40
    v = variant("one-bad-byte", b)
    rc, t = tool([v, "-x", "1", "-y", "1"])
    must_contain("corruption: a single flipped byte fails the checksum",
                 t, ["sidecar-state       REJECTED", "checksum mismatch",
                     "CORRUPT"], rc, 3)

    b = bytearray(good)
    tris = [c for c in chunks(b) if c[0] == b"TRIS"]
    struct.pack_into("<I", b, tris[0][1] + 8 + 4, 104)
    v = variant("wrong-record-size", reseal(b))
    rc, t = tool([v, "-x", "1", "-y", "1"])
    must_contain("format drift: a foreign record size is refused, not reparsed",
                 t, ["sidecar-state       REJECTED", "TRIS record size is 104",
                     "this reader knows 96"], rc, 3)

    b = bytearray(good)
    for tag, off, _size in chunks(b):
        if tag == b"ENDF":
            struct.pack_into("<I", b, off + 8, off - 4)
            break
    v = variant("endf-lies", b)
    rc, t = tool([v, "-x", "1", "-y", "1"])
    must_contain("ENDF length mismatch is detected", t,
                 ["sidecar-state       REJECTED",
                  "modified or truncated"], rc, 3)

    v = variant("not-a-sidecar", bytearray(b"NOTAMARK") + good[8:64])
    rc, t = tool([v, "-x", "1", "-y", "1"])
    must_contain("a file that is not a sidecar is refused", t,
                 ["not a point-inspection sidecar"], rc, 3)

    nod = scene("nodepth")
    rc, t = tool([nod, "-x", str(cx), "-y", str(ciy)])
    must_contain("no depth read-back: reported, and nothing is attributed",
                 t,
                 ["depth                UNAVAILABLE - the read-back FAILED",
                  "INDETERMINATE - no depth plane",
                  "sidecar-state        VERIFIED"],
                 rc, 0)
    must_not_contain("no depth read-back: no pixel owner is invented", t,
                     ["CASE (d) RESOLVED"])

    unk = scene("unknownroom")
    rc, t = tool([unk, "-x", str(cx), "-y", str(ciy)])
    must_contain("unknown room: the list is named as unresolved, not guessed",
                 t, ["in no room's row", "CASE (d) RESOLVED"], rc, 0)
    must_not_contain("unknown room: no room number is invented for it", t,
                     ["room 10 ", "room 11 ", "room 12 "])

    only = os.path.join(work, "nosidecar")
    os.makedirs(only, exist_ok=True)
    write_record(os.path.join(only, "mark-001.txt"), fmts)
    rc, t = tool([os.path.join(only, "mark-001.txt"), "-x", "1", "-y", "1"])
    must_contain("a mark with no sidecar says so and infers nothing", t,
                 ["sidecar             MISSING", "no off-centre"], rc, 2)

    nor = os.path.join(work, "norecord")
    os.makedirs(nor, exist_ok=True)
    shutil.copyfile(base, os.path.join(nor, "mark-001.pt"))
    rc, t = tool([os.path.join(nor, "mark-001.pt"), "-x", str(cx),
                  "-y", str(ciy)])
    must_contain("no record beside the sidecar: the room ledger is unavailable",
                 t, ["UNAVAILABLE - the mark's .txt is not beside the sidecar",
                     "CASE (d) RESOLVED"], rc, 0)
    must_not_contain("no record: a dl operand is not resolved to a room "
                     "without the table", t, ["room 10 primary"])

    nolvl = os.path.join(work, "norooms")
    os.makedirs(nolvl, exist_ok=True)
    shutil.copyfile(base, os.path.join(nolvl, "mark-001.pt"))
    write_record(os.path.join(nolvl, "mark-001.txt"), fmts, with_rooms=False)
    rc, t = tool([os.path.join(nolvl, "mark-001.pt"), "-x", str(cx),
                  "-y", str(ciy)])
    must_contain("a record with no room section draws no room conclusion", t,
                 ["UNAVAILABLE - the .txt carries no [rooms] request section"],
                 rc, 0)

    rc, t = tool([base, "-x", "5000", "-y", "5"])
    must_contain("a pixel outside the frame is refused", t,
                 ["OUTSIDE the 64x48 frame"], rc, 4)

    # ---- 15. THE EARLIER READER, SHOWN FAILING ---------------------------
    #
    # A correction nobody can see failing before it is applied is not
    # demonstrably a correction. These run the SAME production fixtures through
    # an earlier reader and assert it reaches the wrong answer - so if a later
    # change silently reverts one of the three rules, the pair of assertions
    # (new reader right, old reader wrong) stops agreeing.
    if old_reader is None:
        print("")
        print("  --- earlier-reader controls NOT RUN (no --old-reader given) ---")
    else:
        print("")
        print("  --- earlier-reader controls: the SAME fixtures, through %s ---"
              % os.path.basename(old_reader))

        def old(args):
            return run_reader(old_reader, args)

        rc, o = old([nozw, "-x", "10", "-y", "10"])
        must_contain("EARLIER READER FAILS: it names a ZWRITE-CLEAR cover the "
                     "depth owner", o,
                     ["CASE (d) RESOLVED", "owns the depth plane"], rc, 0)
        must_not_contain("EARLIER READER FAILS: it never says no depth writer "
                         "matches", o, ["NO DEPTH WRITER MATCHES"])

        rc, o = old([amb, "-x", "10", "-y", "10"])
        must_contain("EARLIER READER FAILS: it names one owner out of two "
                     "coplanar depth writers", o,
                     ["CASE (d) RESOLVED", "owns the depth plane"], rc, 0)
        must_not_contain("EARLIER READER FAILS: it never reports the ambiguity",
                         o, ["AMBIGUOUS"])

        rc, o = old([sl, "-x", str(hole_gx), "-y", str(hole_iy)])
        must_contain("EARLIER READER FAILS: categorical NEVER SUBMITTED on a "
                     "truncated submission table", o,
                     ["(b) REQUESTED, NEVER SUBMITTED"], rc, 0)
        must_not_contain("EARLIER READER FAILS: no indeterminate row on "
                         "incomplete evidence", o, ["indeterminate"])

        rc, o = old([os.path.join(inc, "mark-001.pt"),
                     "-x", str(hole_gx), "-y", str(hole_iy)])
        must_contain("EARLIER READER FAILS: a categorical (a) claim on an "
                     "incomplete request list", o,
                     ["(a) loaded but NEVER REQUESTED this frame"], rc, 0)
        must_not_contain("EARLIER READER FAILS: it never withholds (a)", o,
                         ["(a) WITHHELD"])

        rc, o = old([v_nodpth, "-x", "1", "-y", "1"])
        must_contain("EARLIER READER FAILS: it accepts a header claiming a "
                     "depth plane with no DPTH chunk", o,
                     ["sidecar-state        VERIFIED",
                      "depth                UNAVAILABLE"], rc, 0)

        rc, o = old([os.path.join(bad_dir, "tris-count-mismatch.pt"),
                     "-x", str(cx), "-y", str(ciy)])
        must_contain("EARLIER READER FAILS: it accepts a header catalog count "
                     "unlike the TRIS chunk", o,
                     ["sidecar-state        VERIFIED"], rc, 0)

    print("")
    if FAILURES:
        print("markpointtest: %d FAILURE(S)" % len(FAILURES))
        for name, _why in FAILURES:
            print("  - %s" % name)
        return 1
    print("markpointtest: all cases passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
