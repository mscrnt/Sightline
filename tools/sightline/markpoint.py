#!/usr/bin/env python3
"""markpoint.py - inspect ONE PIXEL of an F8 bug mark, offline.

    .venv\\Scripts\\python.exe -I -B tools\\sightline\\markpoint.py \\
        <run>\\mark-001.txt -x 640 -y 300

X and Y are the .bmp's own TOP-LEFT origin: what an image viewer reports with
the cursor on the defect. Nothing has to be converted by hand.

WHAT PROBLEM THIS SOLVES. The mark's [centre-pixel] and [candidate-draws]
sections sample the SCREEN CENTRE. A Dam mark taken on a frame with a large
blue hole at the gate therefore reported `[rooms]` primary want=8 drew=8 and an
opaque wall colour at the centre - every field true, and none of them about the
hole, because the centre landed on ordinary geometry. An off-centre defect is
not describable from a centre-only record at all, and the frame is gone by the
time anybody notices. This reads the same mark at any pixel.

WHAT IT READS, all written by the same frame:

    mark-NNN.txt   the record. The room table and the requested-room set are
                   parsed from it - they are the game's own, and the lookup
                   dl-operand -> room is the same one the live classifier does.
    mark-NNN.bmp   the colour of that pixel.
    mark-NNN.pt    the point-inspection sidecar: the full-frame window depth
                   plane and the projected-triangle catalog. The format is
                   specified in src/gfx/sl_markpt.h and written by
                   src/gfx/sl_markpt.c.

THE FOUR CASES IT SEPARATES, which is the point of it:

    (a) a room never requested          the room ledger: in the room table and
                                        not in the render request
    (b) requested but never submitted   requested, no submission names its list
    (c) submitted, no coverage here     submitted and drew, and no triangle of
                                        it covers this pixel
    (d) covered, but not the pixel      a catalogued triangle contains the
                                        pixel and did not write the depth plane

THREE HONESTY RULES, each of them a correction to something this reader used to
assert and could not support:

  A MATCH IS NOT AN OWNER. Only a cover whose RECORDED STATE could write depth
  is a candidate for having written it; exactly one such candidate, with
  nothing in the record undermining it, is named the writer; several are
  reported as an ambiguity and all of them are listed. A cover with ZWRITE
  CLEAR that interpolates exactly to the depth plane - which a blended decal
  lying on its own surface does by construction - is named as coincident and
  never as the writer.

  A NEGATIVE VERDICT IS GATED ON THE TABLE IT RESTS ON. "Never submitted" is a
  claim about the whole submission table and "no coverage here" about the whole
  catalog. When the record flags either as a floor, those rows read "not
  observed in the recorded portion" instead. Positive observations are never
  softened. "Never requested" likewise needs the request list and the room
  table to be provably whole, and the record is read for that rather than
  assumed (see MarkText).

  THE HEADER IS CHECKED AGAINST THE CHUNKS BEFORE ANY PIXEL QUESTION. EMPTY IS
  A FINDING here, so a header claiming a depth plane, a catalog or a submission
  table that the file does not carry - or carries at a different size - is
  refused rather than read as a frame where nothing drew.

The sidecar's ENDF length and CRC are verified first of all; a truncated or
corrupted file is reported and nothing is inferred from it. No dependency
outside the standard library.
"""

import argparse
import os
import re
import struct
import sys
import zlib

MAGIC = b"SLMARKPT"
MASK32 = 0xFFFFFFFF

HEAD_BYTES = 260
TRI_BYTES = 96
SUB_BYTES = 32

F_DEPTH = 0x0001
F_DEPTH_FAIL = 0x0002
F_DEPTH_NONE = 0x0004
F_TRI_TRUNC = 0x0008
F_TRI_NOMEM = 0x0010
F_SUB_TRUNC = 0x0020
F_PROV_PARTIAL = 0x0040
F_ENV = 0x0080
F_NO_VIEWPORT = 0x0100

T_FRONT = (0x0001, 0x0002, 0x0004)
T_ZTEST = 0x0008
T_ZWRITE = 0x0010
T_ZOFF = 0x0020
T_BLEND = 0x0040
T_TEXTURED = 0x0080
T_CULL = 0x0100
T_REDRAW = 0x0200
T_CLIPEMIT = 0x0400


class Bad(Exception):
    """The input cannot be trusted. Every raise carries what was wrong."""


def file_crc(buf):
    """The sidecar's ENDF checksum, recomputed.

    zlib.crc32 is the reflected IEEE 802.3 CRC-32, the same polynomial, initial
    value and final inversion src/gfx/sl_markpt.c writes - and the only
    checksum a standard-library Python computes at C speed over the several
    megabytes a depth plane occupies.
    """
    return zlib.crc32(buf) & MASK32


# ---------------------------------------------------------------- sidecar ---


class Sidecar(object):
    """A parsed mark-NNN.pt. Construction fails loudly; it never half-loads."""

    def __init__(self, path):
        self.path = path
        with open(path, "rb") as f:
            raw = f.read()
        self.size = len(raw)
        if len(raw) < 16 or raw[:8] != MAGIC:
            raise Bad("not a point-inspection sidecar: magic is %r, expected %r"
                      % (raw[:8], MAGIC))
        self.version, _res = struct.unpack_from("<II", raw, 8)
        if self.version != 1:
            raise Bad("sidecar format version %d; this reader knows version 1"
                      % self.version)

        chunks = {}
        order = []
        off = 16
        while off + 8 <= len(raw):
            tag = raw[off:off + 4]
            (size,) = struct.unpack_from("<I", raw, off + 4)
            body = off + 8
            if size > len(raw) - body:
                raise Bad("chunk %r at offset %d declares %d payload bytes but "
                          "only %d remain: the file is TRUNCATED"
                          % (tag, off, size, len(raw) - body))
            chunks[tag] = (body, size)
            order.append(tag)
            off = body + size
        if off != len(raw):
            raise Bad("%d trailing byte(s) after the last chunk: the file is "
                      "truncated or corrupt" % (len(raw) - off))

        if b"ENDF" not in chunks:
            raise Bad("no ENDF chunk: the mark was INTERRUPTED while writing "
                      "this sidecar. Nothing in it can be trusted as complete, "
                      "so no pixel question is answered from it.")
        if order[-1] != b"ENDF":
            raise Bad("ENDF is not the last chunk (last is %r): corrupt"
                      % order[-1])
        ebody, esize = chunks[b"ENDF"]
        if esize != 8:
            raise Bad("ENDF payload is %d bytes, expected 8" % esize)
        before, want_hash = struct.unpack_from("<II", raw, ebody)
        endf_tag_at = ebody - 8
        if before != endf_tag_at:
            raise Bad("ENDF says %d bytes precede it but its tag is at %d: "
                      "the file was modified or truncated"
                      % (before, endf_tag_at))
        got_hash = file_crc(raw[:before])
        if got_hash != want_hash:
            raise Bad("ENDF checksum mismatch (file %08x, recomputed %08x): "
                      "the sidecar is CORRUPT" % (want_hash, got_hash))
        self.verified = True

        if b"HEAD" not in chunks:
            raise Bad("no HEAD chunk")
        self._head(raw, *chunks[b"HEAD"])
        self.depth = None
        self.depth_w = self.depth_h = 0
        if b"DPTH" in chunks:
            self._depth(raw, *chunks[b"DPTH"])
        self.tris = []
        if b"TRIS" in chunks:
            self._tris(raw, *chunks[b"TRIS"])
        self.subs = []
        if b"SUBS" in chunks:
            self._subs(raw, *chunks[b"SUBS"])
        self.sub_by_ord = dict((s["ord"], s) for s in self.subs)
        self._consistency(set(chunks))

        # What the record's own flags and counts say about its COVERAGE, as
        # opposed to its integrity. These are not errors - a mark may honestly
        # be a floor - but every NEGATIVE conclusion below has to be gated on
        # the one of these that would have to hold for it.
        self.catalog_complete = (self.tris_dropped == 0
                                 and not (self.flags & F_TRI_NOMEM))
        self.subs_complete = (self.subs_lost == 0)
        self.attrib_complete = (self.tris_unattr == 0)

    def _consistency(self, present):
        """The header's claims against the chunks that have to back them.

        CHECKED BEFORE ANY PIXEL QUESTION IS ANSWERED, and the reason is that
        EMPTY IS A FINDING in this report. "No catalogued triangle covers this
        pixel" is one of the four answers the record exists to give, so a
        header that claims a catalog while the TRIS chunk is absent, or claims
        3289 records while the chunk carries 12, must not be read as a frame
        where nothing drew. The CRC cannot catch this class on its own: a file
        edited and resealed has a valid checksum and inconsistent contents, and
        so does one assembled by a writer with a bug.

        Every rule here is an identity the writer establishes by construction
        (src/gfx/sl_markpt.c), so a violation is corruption rather than a
        legitimately sparse mark, and the only safe response is to refuse.
        """
        bad = []

        if (self.flags & F_DEPTH) and self.depth is None:
            bad.append("the flags say a depth plane was captured and there is "
                       "no DPTH chunk")
        if self.depth is not None and not (self.flags & F_DEPTH):
            bad.append("a DPTH chunk is present and the flags do not say a "
                       "depth plane was captured (flags 0x%04x)" % self.flags)
        if self.depth is not None and \
           (self.depth_w, self.depth_h) != (self.win_w, self.win_h):
            bad.append("the depth plane is %dx%d and the window is %dx%d; the "
                       "writer sets both from one source, so they cannot differ"
                       % (self.depth_w, self.depth_h, self.win_w, self.win_h))

        if b"TRIS" not in present:
            if self.tris_catalogued:
                bad.append("the header says %u catalogued triangle(s) and "
                           "there is no TRIS chunk" % self.tris_catalogued)
        elif len(self.tris) != self.tris_catalogued:
            bad.append("the header says %u catalogued triangle(s) and the TRIS "
                       "chunk carries %d"
                       % (self.tris_catalogued, len(self.tris)))

        if b"SUBS" not in present:
            if self.subs_recorded:
                bad.append("the header says %u submission(s) and there is no "
                           "SUBS chunk" % self.subs_recorded)
        elif len(self.subs) != self.subs_recorded:
            bad.append("the header says %u submission(s) and the SUBS chunk "
                       "carries %d" % (self.subs_recorded, len(self.subs)))

        # The writer counts every triangle with a vertex in front of the eye
        # into exactly one of stored and dropped, and never counts one that the
        # interpreter did not emit.
        if self.tris_front != self.tris_catalogued + self.tris_dropped:
            bad.append("tris_front %u != catalogued %u + dropped %u, which the "
                       "writer increments as one or the other"
                       % (self.tris_front, self.tris_catalogued,
                          self.tris_dropped))
        if self.tris_front > self.tris_emitted:
            bad.append("tris_front %u exceeds the %u triangle(s) the "
                       "interpreter emitted" % (self.tris_front,
                                                self.tris_emitted))

        if bad:
            raise Bad("the header and the chunks DISAGREE, so neither can be "
                      "read as evidence:\n  - " + "\n  - ".join(bad)
                      + "\nAn absent or short chunk is NOT an empty one. No "
                        "pixel question is answered from this file.")

    def _head(self, raw, body, size):
        if size < HEAD_BYTES:
            raise Bad("HEAD is %d bytes, expected at least %d"
                      % (size, HEAD_BYTES))
        f = struct.unpack_from("<I4I8i2iI7i", raw, body)
        (self.head_version, self.mark_number, self.dl_frame, self.pumped,
         self.vi_index) = f[0:5]
        # win_* is the WINDOW: the .bmp's size and the depth plane's size, and
        # the only frame a pixel coordinate means anything against. game_fb_*
        # is the interpreter's declared framebuffer, which is the cartridge's
        # 320x240 and is NOT it.
        self.win_w, self.win_h = f[5], f[6]
        self.game_fb_w, self.game_fb_h = f[7], f[8]
        self.vp = list(f[9:13])
        self.depth_bits, self.stencil_bits = f[13], f[14]
        self.flags = f[15] & MASK32
        (self.tris_emitted, self.tris_front, self.tris_catalogued,
         self.tris_dropped, self.subs_recorded, self.subs_lost,
         self.tris_unattr) = [v & MASK32 for v in f[16:23]]
        if self.head_version != 1:
            raise Bad("HEAD layout version %d; this reader knows 1"
                      % self.head_version)
        more = struct.unpack_from("<5i f", raw, body + 92)
        self.catalog_cap, self.subs_cap = more[0], more[1]
        self.presentation, self.optimized, self.aspect_id = more[2:5]
        self.aspect_value = more[5]
        self.proj = list(struct.unpack_from("<16f", raw, body + 116))
        self.presentation_name = _cstr(raw[body + 180:body + 204])
        self.aspect_name = _cstr(raw[body + 204:body + 228])
        self.writer = _cstr(raw[body + 228:body + 260])

    def _depth(self, raw, body, size):
        if size < 16:
            raise Bad("DPTH is %d bytes, expected at least 16" % size)
        w, h, fmt, _r = struct.unpack_from("<4I", raw, body)
        if fmt != 1:
            raise Bad("DPTH format %d is not IEEE binary32" % fmt)
        want = 16 + w * h * 4
        if size != want:
            raise Bad("DPTH declares %dx%d (%d bytes of samples) but carries "
                      "%d: the depth plane is INCOMPLETE"
                      % (w, h, want - 16, size - 16))
        self.depth_w, self.depth_h = w, h
        self.depth = memoryview(raw)[body + 16:body + size].cast("f")

    def _tris(self, raw, body, size):
        if size < 8:
            raise Bad("TRIS is %d bytes, expected at least 8" % size)
        count, rec = struct.unpack_from("<II", raw, body)
        if rec != TRI_BYTES:
            raise Bad("TRIS record size is %d, this reader knows %d - the "
                      "sidecar was written by a different format version"
                      % (rec, TRI_BYTES))
        if size != 8 + count * rec:
            raise Bad("TRIS declares %d records of %d bytes (%d) but carries "
                      "%d: the catalog is INCOMPLETE"
                      % (count, rec, count * rec, size - 8))
        for i in range(count):
            o = body + 8 + i * rec
            v = struct.unpack_from("<5I2iI12f4I", raw, o)
            self.tris.append({
                "tri": v[0], "dl1": v[1], "dl1_off": v[2],
                "dlin": v[3], "dlin_off": v[4],
                "sub_ord": v[5], "depth": v[6], "flags": v[7] & MASK32,
                "sx": v[8:11], "sy": v[11:14], "wz": v[14:17], "eye": v[17:20],
                "cc0": v[20], "cc1": v[21], "geom": v[22], "texgl": v[23],
            })

    def _subs(self, raw, body, size):
        if size < 8:
            raise Bad("SUBS is %d bytes, expected at least 8" % size)
        count, rec = struct.unpack_from("<II", raw, body)
        if rec != SUB_BYTES:
            raise Bad("SUBS record size is %d, this reader knows %d"
                      % (rec, SUB_BYTES))
        if size != 8 + count * rec:
            raise Bad("SUBS declares %d records of %d bytes but carries %d: "
                      "the submission table is INCOMPLETE"
                      % (count, rec, size - 8))
        for i in range(count):
            o = body + 8 + i * rec
            v = struct.unpack_from("<2i4I2i", raw, o)
            self.subs.append({
                "ord": v[0], "kind": v[1], "addr": v[2], "off": v[3],
                "tris": v[4], "centre": v[5], "parent": v[6], "wdepth": v[7],
            })

    def depth_at(self, gx, gy):
        if self.depth is None:
            return None
        if not (0 <= gx < self.depth_w and 0 <= gy < self.depth_h):
            return None
        return self.depth[gy * self.depth_w + gx]


def _cstr(b):
    i = b.find(b"\0")
    if i >= 0:
        b = b[:i]
    return b.decode("ascii", "replace")


# -------------------------------------------------------------------- bmp ---


class Bmp(object):
    """Just enough BMP to read one pixel of what the engine wrote."""

    def __init__(self, path):
        self.path = path
        with open(path, "rb") as f:
            self.raw = f.read()
        r = self.raw
        if len(r) < 54 or r[:2] != b"BM":
            raise Bad("not a BMP: %r" % r[:2])
        (self.data_off,) = struct.unpack_from("<I", r, 10)
        self.w, self.h = struct.unpack_from("<ii", r, 18)
        (self.bpp,) = struct.unpack_from("<H", r, 28)
        if self.bpp != 24:
            raise Bad("BMP is %d bits per pixel; the mark writes 24" % self.bpp)
        self.top_down = self.h < 0
        self.h = abs(self.h)
        self.stride = ((self.w * 3) + 3) & ~3
        need = self.data_off + self.stride * self.h
        if len(r) < need:
            raise Bad("BMP is %d bytes but %dx%d at stride %d needs %d: the "
                      "screenshot is TRUNCATED"
                      % (len(r), self.w, self.h, self.stride, need))

    def rgb_image(self, x, y):
        """RGB at TOP-LEFT image coordinates."""
        if not (0 <= x < self.w and 0 <= y < self.h):
            return None
        row = y if self.top_down else (self.h - 1 - y)
        o = self.data_off + row * self.stride + x * 3
        return (self.raw[o + 2], self.raw[o + 1], self.raw[o])


# ------------------------------------------------------------------- text ---

RE_REQ = re.compile(r"^\s*room\s+(\d+)\s+order\s+(-?\d+)\s+window\s+"
                    r"\[([-0-9.]+),([-0-9.]+)\]-\[([-0-9.]+),([-0-9.]+)\]")
RE_TAB = re.compile(r"^\s*room\s+(\d+)\s+loaded=(-?\d+)\s+primary-dl="
                    r"([0-9a-fA-F]+)\s+secondary-dl=([0-9a-fA-F]+)")
RE_REQN = re.compile(r"^requested-primary\s+(-?\d+)\s+candidate")
RE_TABMAX = re.compile(r"\bmax=(\d+)\s*$")

# The game prints at most this many of each list, so a count above the cap is
# a list the record could not have carried in full whatever else happened:
#   src/native/sl_game_query.c  `for (i = 0; i < nd && i < 64; i++)`     (request)
#   src/native/sl_game_query.c  `for (i = 0; i < g_MaxNumRooms && i < 256; ...)`
# The room-table loop also SKIPS unloaded rooms, so the number of rows it
# prints says nothing about how many rooms exist - only `max=` does.
REQ_ROW_CAP = 64
TABLE_SCAN_CAP = 256


class MarkText(object):
    """The room facts, read out of the mark's own text.

    The room table is the game's: `room N loaded=.. primary-dl=.. secondary-dl=..`
    rows written by src/native/sl_game_query.c from g_BgRoomInfo. Resolving a
    depth-1 operand through it is a LOOKUP, the same one sl_mark_room_of_dl
    performs live - not an inference. A line that is not there yields an
    explicit `unavailable`, never a guess.

    HOW COMPLETENESS OF THESE TWO LISTS IS ESTABLISHED. The record does not
    carry a "this list is complete" field, so three things it DOES carry are
    used and the conservative reading is taken when any of them is missing:

      the request list   `requested-primary N candidate room(s)` states N, and
                         the window rows below it are one per entry. N rows
                         present means the list is whole; fewer means the 64-row
                         print cap or a filled report buffer cut it.
      the room table     the table heading states `max=N`, the number of rooms
                         the game has. The print loop scans at most 256 of them,
                         so N above 256 means the table cannot be the whole of
                         what is loaded. The row COUNT proves nothing either way
                         because unloaded rooms are skipped.
      the section        `[submitted-lists]` is written immediately after the
                         room table is the last thing the game's half writes
                         (sl_run_mark_full). Its presence AFTER the last table
                         row is what proves the [rooms] section was not cut off
                         by the report buffer filling - the game's half clamps
                         silently and prints no marker of its own.

    When any of these is absent or disagrees, the room ledger says what was NOT
    OBSERVED instead of what did not happen. That distinction is the whole
    point: "never requested" is a claim about the whole request list, and a
    truncated list cannot support it.
    """

    def __init__(self, path):
        self.path = path
        self.requested = []          # [(room, order, window)]
        self.table = {}              # room -> (loaded, prim_dl, sec_dl)
        self.dl_to_room = {}         # dl operand -> (room, 'primary'|'secondary')
        self.requested_count = None
        self.table_max = None
        self.have_room_section = False
        self.rooms_section_closed = False
        self.text = ""
        if path is None or not os.path.exists(path):
            self._completeness()
            return
        with open(path, "r", encoding="utf-8", errors="replace") as f:
            self.text = f.read()
        last_table_row = -1
        subs_header = -1
        in_table = False
        for n, line in enumerate(self.text.splitlines()):
            if line.startswith("room-table"):
                in_table = True
            if line.startswith("[submitted-lists]"):
                subs_header = n
            if in_table and self.table_max is None:
                m = RE_TABMAX.search(line)
                if m:
                    self.table_max = int(m.group(1))
            m = RE_REQN.match(line)
            if m:
                self.requested_count = int(m.group(1))
                self.have_room_section = True
            m = RE_REQ.match(line)
            if m and not in_table:
                self.requested.append((int(m.group(1)), int(m.group(2)),
                                       tuple(float(m.group(i))
                                             for i in (3, 4, 5, 6))))
                self.have_room_section = True
                continue
            m = RE_TAB.match(line)
            if m:
                room = int(m.group(1))
                prim = int(m.group(3), 16)
                sec = int(m.group(4), 16)
                self.table[room] = (int(m.group(2)), prim, sec)
                last_table_row = n
                if prim:
                    self.dl_to_room[prim] = (room, "primary")
                if sec:
                    self.dl_to_room[sec] = (room, "secondary")
        self.rooms_section_closed = (subs_header > last_table_row >= 0)
        self._completeness()

    def _completeness(self):
        """Set the three gates, and the reasons, conservatively."""
        self.req_why = []
        self.tab_why = []
        if self.requested_count is None:
            self.req_why.append("the record states no candidate-room count")
        else:
            if len(self.requested) != self.requested_count:
                self.req_why.append(
                    "the record states %d candidate room(s) and carries %d "
                    "window row(s)" % (self.requested_count,
                                       len(self.requested)))
            if self.requested_count > REQ_ROW_CAP:
                self.req_why.append(
                    "%d candidate room(s) is above the %d-row print cap"
                    % (self.requested_count, REQ_ROW_CAP))
        if not self.rooms_section_closed:
            self.req_why.append("the [rooms] section is not followed by "
                                "[submitted-lists], so it may have been cut "
                                "off by a filled report buffer")
            self.tab_why.append("the [rooms] section is not followed by "
                                "[submitted-lists], so it may have been cut "
                                "off by a filled report buffer")
        if self.table_max is None:
            self.tab_why.append("the room table states no max= room count")
        elif self.table_max > TABLE_SCAN_CAP:
            self.tab_why.append(
                "max=%d is above the %d-room print scan, so rooms past it are "
                "absent from the table" % (self.table_max, TABLE_SCAN_CAP))
        self.requested_complete = not self.req_why
        self.table_complete = not self.tab_why

    def resolve(self, dl):
        return self.dl_to_room.get(dl)


# ------------------------------------------------------------- the geometry --


def tri_cover(t, px, py):
    """Barycentric weights of (px, py) in a catalogued triangle.

    Returns (inside, w0, w1, w2, area). `inside` is False for a triangle the
    point is outside of OR for one that cannot be placed - a caller must check
    the FRONT bits before trusting a placement at all.
    """
    x0, x1, x2 = t["sx"]
    y0, y1, y2 = t["sy"]
    area = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0)
    if area == 0.0:
        return (False, 0.0, 0.0, 0.0, 0.0)
    w0 = ((x1 - px) * (y2 - py) - (y1 - py) * (x2 - px)) / area
    w1 = ((x2 - px) * (y0 - py) - (y2 - py) * (x0 - px)) / area
    w2 = 1.0 - w0 - w1
    eps = -1e-7
    inside = w0 >= eps and w1 >= eps and w2 >= eps
    return (inside, w0, w1, w2, area)


def interp_wz(t, w0, w1, w2):
    """Window depth at a barycentric position.

    EXACT, to float rounding, and the reason is worth keeping next to the code:
    window depth is 0.5*(z_clip/w_clip) + 0.5, and z_clip/w_clip is an affine
    function of window x and y over a planar triangle. So interpolating it
    linearly in WINDOW space is what the rasteriser did. No other interpolated
    quantity has this property - colour and texture coordinates are
    perspective-corrected, and neither is recorded.
    """
    z0, z1, z2 = t["wz"]
    return w0 * z0 + w1 * z1 + w2 * z2


def front_count(t):
    return sum(1 for i in range(3) if t["flags"] & T_FRONT[i])


def state_words(t):
    f = t["flags"]
    bits = []
    bits.append("ztest" if f & T_ZTEST else "ZTEST-OFF")
    bits.append("zwrite" if f & T_ZWRITE else "ZWRITE-OFF")
    if f & T_BLEND:
        bits.append("blend")
    if f & T_ZOFF:
        bits.append("zoffset")
    if f & T_CULL:
        bits.append("cull")
    if f & T_REDRAW:
        bits.append("redraw-pass")
    if f & T_CLIPEMIT:
        bits.append("near-crossing")
    bits.append("textured" if f & T_TEXTURED else "untextured")
    return " ".join(bits)


def name_dl(txt, dl):
    r = txt.resolve(dl)
    if r is not None:
        return "room %d %s" % (r[0], r[1])
    if dl == 0:
        return "no depth-1 list recorded"
    seg = (dl >> 24) & 0x0F
    if (dl & 0xF0000000) == 0 and (dl >> 24) != 0:
        return "segment %u list, in no room's row" % seg
    return "in no room's row - not room geometry"


# ----------------------------------------------------------------- report ---


def paths_for(arg):
    """Accept any of the three mark files and find its siblings."""
    base, ext = os.path.splitext(arg)
    if ext.lower() not in (".txt", ".bmp", ".pt"):
        base = arg
    return (base + ".txt", base + ".bmp", base + ".pt")


def main(argv=None):
    ap = argparse.ArgumentParser(
        description="Inspect one pixel of an F8 bug mark, offline.")
    ap.add_argument("mark", help="any of mark-NNN.txt / .bmp / .pt")
    ap.add_argument("-x", type=int, required=True,
                    help="pixel X (top-left origin, as an image viewer shows)")
    ap.add_argument("-y", type=int, required=True,
                    help="pixel Y (top-left origin). --gl-y takes it bottom-up")
    ap.add_argument("--gl-y", action="store_true",
                    help="treat Y as GL/BMP row order instead (0 = bottom)")
    ap.add_argument("--depth-tol", type=float, default=2e-5,
                    help="how close an interpolated depth must be to the depth "
                         "plane to be called its owner (default 2e-5)")
    ap.add_argument("--max-covers", type=int, default=12,
                    help="how many covering triangles to print (default 12)")
    ap.add_argument("--rooms", action="store_true",
                    help="also print the full requested/submitted room ledger")
    args = ap.parse_args(argv)

    txt_p, bmp_p, pt_p = paths_for(args.mark)
    out = []

    def say(s=""):
        out.append(s)

    say("sightline mark point inspection")
    say("=" * 31)

    if not os.path.exists(pt_p):
        say("sidecar             MISSING: %s" % pt_p)
        say("")
        say("This mark was taken by a build without the point-inspection")
        say("sidecar, or the file was not kept. The .txt's own sections still")
        say("describe the SCREEN CENTRE and nothing else, so no off-centre")
        say("pixel can be answered from this mark. Nothing is inferred.")
        print("\n".join(out))
        return 2

    try:
        sc = Sidecar(pt_p)
    except Bad as e:
        say("sidecar             %s" % pt_p)
        say("sidecar-state       REJECTED")
        say("reason              %s" % e)
        say("")
        say("No pixel question is answered from a sidecar that failed its own")
        say("completeness check. Take a new mark; the frame cannot be")
        say("reconstructed from a partial one.")
        print("\n".join(out))
        return 3

    mt = MarkText(txt_p if os.path.exists(txt_p) else None)

    say("mark                %s  (mark %u, dl frame %u, pumped frame %u, vi %u)"
        % (os.path.basename(pt_p), sc.mark_number, sc.dl_frame, sc.pumped,
           sc.vi_index))
    say("sidecar-state        VERIFIED  (%s, file format v%d, %d bytes, ENDF "
        "length and checksum match)"
        % (sc.writer or "writer unrecorded", sc.version, sc.size))
    say("record               %s" % (txt_p if mt.text else
                                     "%s  NOT FOUND - the room table and the "
                                     "requested set are unavailable" % txt_p))
    say("resolution           %dx%d  (the window: the .bmp and the depth plane)"
        % (sc.win_w, sc.win_h))
    say("game-framebuffer     %dx%d  (the interpreter's declared framebuffer, "
        "not the window)" % (sc.game_fb_w, sc.game_fb_h))
    if sc.flags & F_ENV:
        say("presentation         %d %s" % (sc.presentation,
                                            sc.presentation_name or "?"))
        say("optimized-rendering  %d" % sc.optimized)
        say("aspect               %d %s (%.6f)"
            % (sc.aspect_id, sc.aspect_name or "?", sc.aspect_value))
    else:
        say("presentation/aspect  UNRECORDED in this sidecar")
    if sc.flags & F_NO_VIEWPORT:
        say("game-viewport        NOT ESTABLISHED - no triangle in this frame "
            "could be placed in window space")
    else:
        say("game-viewport        x=%d y=%d w=%d h=%d  (GL, bottom-left origin)"
            % tuple(sc.vp))

    # ---- the pixel -------------------------------------------------------
    w, h = sc.win_w, sc.win_h
    if w <= 0 or h <= 0:
        say("")
        say("PIXEL ADDRESSING UNAVAILABLE - this sidecar records no window size,")
        say("so no backend read a framebuffer back on the marked frame. There is")
        say("neither a colour nor a depth to ask about and nothing is guessed.")
        print("\n".join(out))
        return 4
    if args.gl_y:
        gy = args.y
        iy = h - 1 - gy
    else:
        iy = args.y
        gy = h - 1 - iy
    gx = ix = args.x
    say("")
    say("pixel                image (x=%d, y=%d)  ->  GL (x=%d, y=%d)"
        % (ix, iy, gx, gy))
    if not (0 <= ix < w and 0 <= iy < h):
        say("                     OUTSIDE the %dx%d frame. Nothing to inspect."
            % (w, h))
        print("\n".join(out))
        return 4
    px, py = gx + 0.5, gy + 0.5          # GL samples at pixel centres

    # ---- colour ----------------------------------------------------------
    if os.path.exists(bmp_p):
        try:
            bmp = Bmp(bmp_p)
            if (bmp.w, bmp.h) != (w, h):
                say("colour               .bmp is %dx%d but the sidecar says "
                    "%dx%d - they are not the same frame; colour NOT reported"
                    % (bmp.w, bmp.h, w, h))
            else:
                rgb = bmp.rgb_image(ix, iy)
                say("colour               r=%d g=%d b=%d  (#%02x%02x%02x, from "
                    "%s)" % (rgb[0], rgb[1], rgb[2], rgb[0], rgb[1], rgb[2],
                             os.path.basename(bmp_p)))
        except Bad as e:
            say("colour               UNAVAILABLE: %s" % e)
    else:
        say("colour               UNAVAILABLE - %s is not beside the sidecar"
            % os.path.basename(bmp_p))

    # ---- depth -----------------------------------------------------------
    dz = sc.depth_at(gx, gy)
    if sc.depth is None:
        why = ("the read-back FAILED on the marked frame"
               if sc.flags & F_DEPTH_FAIL else
               "no window backend offered one (headless run)")
        say("depth                UNAVAILABLE - %s" % why)
        say("                     Without a depth plane, a covering triangle "
            "cannot be told from the one that owns the pixel.")
    elif dz is None:
        say("depth                UNAVAILABLE - the depth plane is %dx%d and "
            "does not contain this pixel" % (sc.depth_w, sc.depth_h))
    else:
        say("depth                %.9f  (window depth, 0 = near plane, "
            "1 = far; %d bits granted)" % (dz, sc.depth_bits))
        if dz >= 0.999999:
            say("                     AT OR BEYOND THE FAR PLANE. Nothing wrote "
                "depth at this pixel:")
            say("                     it is cleared background, sky, a 2D pass, "
                "or a draw with depth write off.")

    # ---- coverage --------------------------------------------------------
    covers, maybe, degenerate = [], [], 0
    for t in sc.tris:
        fc = front_count(t)
        if fc == 0:
            continue
        if fc < 3:
            xs = [t["sx"][i] for i in range(3) if t["flags"] & T_FRONT[i]]
            ys = [t["sy"][i] for i in range(3) if t["flags"] & T_FRONT[i]]
            if min(xs) - 1.0 <= px <= max(xs) + 1.0 and \
               min(ys) - 1.0 <= py <= max(ys) + 1.0:
                maybe.append(t)
            continue
        inside, w0, w1, w2, area = tri_cover(t, px, py)
        if area == 0.0:
            degenerate += 1
            continue
        if inside:
            covers.append((t, interp_wz(t, w0, w1, w2)))

    say("")
    say("[coverage]")
    say("catalog              %u of %u emitted triangle(s) stored%s"
        % (sc.tris_catalogued, sc.tris_emitted,
           "" if not sc.tris_dropped else
           ", %u DROPPED at the %d-record cap" % (sc.tris_dropped,
                                                  sc.catalog_cap)))
    if sc.flags & F_TRI_NOMEM:
        say("                     THE CATALOG WAS NEVER ALLOCATED on this mark. "
            "Coverage below is empty for that reason, not because nothing drew.")
    if sc.flags & (F_TRI_TRUNC | F_SUB_TRUNC | F_PROV_PARTIAL):
        say("coverage-is-a-floor  truncation or unattributed triangles are "
            "flagged in this sidecar")
        say("                     (catalog-truncated=%d subs-lost=%u "
            "unattributed=%u). An ABSENCE below is an absence from a bounded"
            % (bool(sc.flags & F_TRI_TRUNC), sc.subs_lost, sc.tris_unattr))
        say("                     record and is NOT evidence that nothing "
            "covered this pixel.")
    say("exact-covers         %d catalogued triangle(s) contain this pixel"
        % len(covers))
    if maybe:
        say("possible-covers      %d near-plane-crossing triangle(s) whose "
            "in-front vertices bound it." % len(maybe))
        say("                     What the rasteriser drew for those is a "
            "clipped shape this record does not hold,")
        say("                     so they are never tested as exact covers.")
    if degenerate:
        say("degenerate           %d triangle(s) projected to zero area and "
            "were not tested" % degenerate)

    # ---- who, if anyone, wrote the depth at this pixel -------------------
    #
    # A MATCH IS NOT AN OWNER. The first version of this reader took "the cover
    # nearest the depth plane, within tolerance" and called it the owner, which
    # is wrong in two ways the record can see:
    #
    #   a draw with ZWRITE CLEAR cannot have written the value, however exactly
    #   it interpolates to it - and a blended decal lying on the surface it
    #   decorates interpolates to it exactly, by construction;
    #
    #   coplanar depth writers are ordinary (a room's floor and a decal pass,
    #   two submissions of the same quad), and picking the numerically nearest
    #   of several equal matches names one arbitrarily.
    #
    # So the rule is: only a draw whose RECORDED STATE could write depth is a
    # candidate; EXACTLY ONE candidate, with nothing in the record undermining
    # it, is an owner; everything else is reported as the ambiguity it is.
    covers.sort(key=lambda c: c[1])
    tol = args.depth_tol

    def matches(c):
        return dz is not None and abs(c[1] - dz) <= tol

    writers = [c for c in covers if c[0]["flags"] & T_ZWRITE]
    cand = [c for c in writers if matches(c)]
    nonwriter_match = [c for c in covers
                       if not (c[0]["flags"] & T_ZWRITE) and matches(c)]
    cand_ids = set(id(c[0]) for c in cand)
    nonwriter_ids = set(id(c[0]) for c in nonwriter_match)

    # Each of these is something THE RECORD ITSELF says, not a caution added
    # for its own sake: a near-plane-crossing triangle this report cannot place
    # may be the real writer, and a dropped catalog record certainly may be.
    undermine = []
    if maybe:
        undermine.append("%d near-plane-crossing triangle(s) could not be "
                         "placed and may also cover this pixel" % len(maybe))
    if not sc.catalog_complete:
        undermine.append("the catalog is incomplete (%u dropped%s), so a draw "
                         "that is not in it may have written the value"
                         % (sc.tris_dropped,
                            ", never allocated"
                            if sc.flags & F_TRI_NOMEM else ""))
    owner = cand[0] if (len(cand) == 1 and not undermine) else None

    def say_cand(c, label):
        t, z = c
        say("%-20s seq=%u  %s" % (label, t["tri"], name_dl(mt, t["dl1"])))
        say("  dl-top             %08x + 0x%04x   (depth-1 list, and the byte "
            "offset of the triangle command)" % (t["dl1"], t["dl1_off"] & 0xFFFF))
        say("  dl-inner           %08x + 0x%04x   nesting-depth=%d "
            "submission-ord=%d"
            % (t["dlin"], t["dlin_off"] & 0xFFFF, t["depth"], t["sub_ord"]))
        say("  interpolated-z     %.9f  against the depth plane's %.9f "
            "(difference %.3g)" % (z, dz, abs(z - dz)))
        say("  eye-distance       %.2f .. %.2f" % (min(t["eye"]), max(t["eye"])))
        say("  state              %s" % state_words(t))
        say("  material           cc=%08x %08x geom=%08x texture=%u"
            % (t["cc0"], t["cc1"], t["geom"], t["texgl"]))
        if not (t["flags"] & T_ZTEST):
            say("  note               DEPTH TEST OFF on this draw: it wrote "
                "depth unconditionally, so")
            say("                     the depth plane does not order it against "
                "anything nearer.")

    say("")
    say("[verdict]")
    if sc.depth is None:
        say("INDETERMINATE - no depth plane. %d triangle(s) cover this pixel; "
            "which one became" % len(covers))
        say("the visible surface cannot be decided from coverage alone.")
    elif not covers:
        if maybe:
            say("NO EXACT COVER, %d NEAR-PLANE-CROSSING POSSIBLE(S). The "
                "triangles listed as possible" % len(maybe))
            say("covers were clipped by the rasteriser and this record holds "
                "their unclipped projection,")
            say("so whether one of them reached this pixel is NOT decided "
                "here. Everything below is")
            say("about the exactly-placeable geometry only.")
            say("")
        if dz is not None and dz >= 0.999999:
            say("CASE (c): NO CATALOGUED GEOMETRY COVERS THIS PIXEL, and nothing "
                "wrote depth here.")
            say("The pixel's colour came from the clear, a 2D pass, or a draw "
                "that writes no depth.")
            say("Whatever should have been here did not reach the rasteriser as "
                "world geometry at this")
            say("pixel. The room ledger below says whether its room was even "
                "requested and submitted.")
        else:
            say("UNEXPLAINED: depth %.9f was written at this pixel and NO "
                "catalogued triangle covers it." % dz)
            say("Something outside this catalog wrote depth here. The catalog "
                "holds only triangles that")
            say("reach emit_tri, so a skydome, 2D or redraw path is the first "
                "thing to look at - and a")
            say("truncation flag above, if set, is the second.")
    elif owner is not None:
        say("CASE (d) RESOLVED: the pixel's depth belongs to a catalogued "
            "triangle.")
        say("It is the ONLY cover whose recorded state can write depth and "
            "whose interpolated depth")
        say("matches the plane, and nothing in this record undermines that.")
        say("")
        say_cand(owner, "owner")
        if nonwriter_match:
            say("")
            say("ALSO MATCHING, AND NOT THE WRITER: %d cover(s) interpolate to "
                "the same depth with" % len(nonwriter_match))
            say("ZWRITE CLEAR. They cannot have written the value and are "
                "listed below for what they")
            say("are - draws sitting exactly on this surface.")
        say("")
        say("WHAT THIS DOES AND DOES NOT SAY. It names the draw that wrote the "
            "DEPTH at this pixel.")
        say("A later draw with depth write off, or a blended one, can paint "
            "over it without changing")
        say("the depth plane, so this is not a proof of the COLOUR. Nothing "
            "outside this catalog -")
        say("the 2D passes, the clear, the hand-built sky primitives - is "
            "ruled out either.")
    elif len(cand) > 1:
        say("CASE (d), AMBIGUOUS: %d depth-write candidate(s) contain this "
            "pixel and interpolate to" % len(cand))
        say("the depth plane's %.9f within %g. The record cannot say which of "
            "them wrote it: it" % (dz, tol))
        say("holds no draw order between writes at a pixel and no sub-tolerance "
            "resolution, and")
        say("coplanar depth writers are ordinary. All of them are named; none "
            "is called the owner.")
        for n, c in enumerate(cand):
            say("")
            say_cand(c, "candidate %d/%d" % (n + 1, len(cand)))
    elif len(cand) == 1:
        say("SOLE DEPTH-WRITE CANDIDATE, NOT PROVEN: one cover can write depth "
            "and matches the")
        say("plane, but this record undermines the conclusion:")
        for u in undermine:
            say("  - %s" % u)
        say("It is named below as a candidate, not as the owner.")
        say("")
        say_cand(cand[0], "candidate")
    elif nonwriter_match:
        say("NO DEPTH WRITER MATCHES. %d cover(s) interpolate to the depth "
            "plane's %.9f and" % (len(nonwriter_match), dz))
        say("EVERY ONE OF THEM HAS ZWRITE CLEAR, so none of them wrote it. "
            "Something else did:")
        say("a draw outside this catalog (a 2D pass, the clear, the hand-built "
            "sky primitives), or")
        say("a depth writer the catalog did not keep. The matching covers are "
            "named below as")
        say("coincident, which is what they are.")
        for n, c in enumerate(nonwriter_match[:args.max_covers]):
            say("")
            say_cand(c, "coincident %d/%d" % (n + 1, len(nonwriter_match)))
    elif not writers:
        say("NO COVER CAN WRITE DEPTH. All %d cover(s) at this pixel have "
            "ZWRITE CLEAR, so the" % len(covers))
        say("depth plane's %.9f was written by something this catalog does not "
            "hold. Coverage" % dz)
        say("here is real; depth attribution is not available from it.")
    else:
        say("COVERED BUT UNMATCHED: %d cover(s) contain this pixel, %d of them "
            "can write depth," % (len(covers), len(writers)))
        near = min(writers, key=lambda c: abs(c[1] - dz))
        say("and none interpolates to the depth plane's %.9f within %g "
            "(nearest writer is %.9f," % (dz, tol, near[1]))
        say("%.3g away). Either a draw outside the catalog wrote the depth, or "
            "the tolerance is" % abs(near[1] - dz))
        say("too tight for this frame's precision (%d bits). Raise --depth-tol "
            "before concluding" % sc.depth_bits)
        say("anything.")

    # ---- the other covers ------------------------------------------------
    if covers:
        say("")
        say("[covers, nearest depth first]  %d shown of %d"
            % (min(len(covers), args.max_covers), len(covers)))
        say("   interp-z     dz        seq      dl-top    +off   room/list"
            "                      state")
        for t, z in covers[:args.max_covers]:
            d = ("%+.3g" % (z - dz)) if dz is not None else "   -   "
            flag = ""
            if owner is not None and id(t) == id(owner[0]):
                flag = "  <- sole depth-write candidate: wrote the depth plane"
            elif id(t) in cand_ids:
                flag = "  <- depth-write candidate (ambiguous)" \
                       if len(cand) > 1 else \
                       "  <- depth-write candidate, not proven"
            elif id(t) in nonwriter_ids:
                flag = ("  <- matches the depth plane with ZWRITE CLEAR: "
                        "cannot have written it")
            elif dz is not None and z > dz:
                flag = "  <- behind the depth plane: covered, did not win"
            elif dz is not None and z < dz:
                flag = ("  <- in front of the depth plane, writes no depth"
                        if not (t["flags"] & T_ZWRITE) else
                        "  <- in front of the depth plane AND writes depth: "
                        "inconsistent with that value being final")
            say("  %.7f  %-9s %-8u %08x  0x%04x %-30s %s%s"
                % (z, d, t["tri"], t["dl1"], t["dl1_off"] & 0xFFFF,
                   name_dl(mt, t["dl1"])[:30], state_words(t), flag))

    # ---- the room ledger -------------------------------------------------
    say("")
    say("[room ledger]  requested -> submitted -> drew. This is where cases "
        "(a) and (b) are decided.")
    if not mt.text:
        say("UNAVAILABLE - the mark's .txt is not beside the sidecar, and the "
            "requested-room set and")
        say("the room table are the game's, recorded only there.")
    elif not mt.have_room_section:
        say("UNAVAILABLE - the .txt carries no [rooms] request section (a mark "
            "taken outside a level")
        say("says so in as many words). No room conclusion is drawn.")
    else:
        sub_rooms = {}
        for s in sc.subs:
            r = mt.resolve(s["addr"])
            if r is None:
                continue
            e = sub_rooms.setdefault(r[0], {"lists": 0, "tris": 0, "kinds": set()})
            e["lists"] += 1
            e["tris"] += s["tris"]
            e["kinds"].add(r[1])
        covered_rooms = set()
        for t, _z in covers:
            r = mt.resolve(t["dl1"])
            if r is not None:
                covered_rooms.add(r[0])

        # EVERY NEGATIVE VERDICT IS GATED ON THE TABLE IT WOULD REST ON, and
        # that is the correction. A row reading "REQUESTED, NEVER SUBMITTED"
        # next to a header warning that the submission table overflowed is a
        # contradiction, and the row is what gets quoted: a reader takes the
        # verdict and leaves the caveat behind. So the verdict itself becomes
        # "not observed in the recorded portion" whenever the evidence for the
        # absence is a floor. POSITIVE observations are never softened - a
        # submission that is there is there, and a triangle that covers the
        # pixel covers it, however much else is missing.
        subs_ok = sc.subs_complete
        tris_ok = sc.catalog_complete
        attrib_ok = sc.attrib_complete
        if not (subs_ok and tris_ok and attrib_ok):
            say("  EVIDENCE IS A FLOOR for the negative verdicts below:"
                "%s%s%s."
                % (" the submission table lost %u node(s);" % sc.subs_lost
                   if not subs_ok else "",
                   " the catalog dropped %u record(s);" % sc.tris_dropped
                   if not tris_ok else "",
                   " %u triangle(s) are unattributed;" % sc.tris_unattr
                   if not attrib_ok else ""))
            say("  Rows that would otherwise read NEVER or NO COVERAGE read NOT "
                "OBSERVED instead.")
        req_ids = [r[0] for r in mt.requested]
        say("  room  order  submitted  tris  at-this-pixel  verdict")
        for room, order, _win in mt.requested:
            e = sub_rooms.get(room)
            if e is None:
                verdict = ("(b) REQUESTED, NEVER SUBMITTED" if subs_ok else
                           "indeterminate: NOT OBSERVED submitted in the "
                           "recorded portion")
                lists, tris = 0, 0
            elif room in covered_rooms:
                verdict = "(d) drew, and covers this pixel"
                lists, tris = e["lists"], e["tris"]
            elif e["tris"] == 0:
                verdict = ("(c) submitted, DREW NOTHING"
                           if (subs_ok and attrib_ok) else
                           "indeterminate: submitted, no triangle attributed "
                           "to it in the recorded portion")
                lists, tris = e["lists"], 0
            else:
                verdict = ("(c) drew, no coverage at this pixel" if tris_ok else
                           "indeterminate: drew; coverage at this pixel NOT "
                           "OBSERVED in the recorded catalog")
                lists, tris = e["lists"], e["tris"]
            say("  %-5d %-6d %-10d %-5d %-14s %s"
                % (room, order, lists, tris,
                   "yes" if room in covered_rooms else "no", verdict))

        # ---- case (a), and the two lists it depends on -------------------
        #
        # "Never requested" is a claim about the WHOLE request list and "every
        # loaded room was requested" is a claim about the whole room table.
        # Neither survives a list the record could not carry in full, and the
        # record signals that three ways (see MarkText). With any of them
        # unmet, the rooms are still NAMED - that is useful - and the
        # conclusion is withheld.
        never = sorted(r for r in mt.table if r not in req_ids)
        if not mt.requested_complete or not mt.table_complete:
            say("  (a) WITHHELD - the lists it would rest on are not provably "
                "complete:")
            for why in (mt.req_why + [w for w in mt.tab_why
                                      if w not in mt.req_why]):
                say("      - %s" % why)
            if never:
                say("      In the rows that ARE present, these appear in the "
                    "room table and not in the")
                say("      request: %s. That is what was recorded, not a claim "
                    "that they were never" % " ".join(str(r) for r in never))
                say("      requested.")
            else:
                say("      In the rows that ARE present, every table room also "
                    "appears in the request.")
                say("      That is not evidence that no unrequested room exists.")
        elif never:
            say("  (a) loaded but NEVER REQUESTED this frame: %s"
                % " ".join(str(r) for r in never))
            say("      The request list is complete in this record (%d of %d "
                "rows) and the room table" % (len(mt.requested),
                                              mt.requested_count))
            say("      is within its print scan (max=%d), so a room in this "
                "list was not in the render" % mt.table_max)
            say("      request at all - no gate, submission or draw downstream "
                "of the request can")
            say("      explain its absence.")
        else:
            say("  (a) every room the table lists was in the render request "
                "(list complete: %d of %d" % (len(mt.requested),
                                              mt.requested_count))
            say("      rows, table max=%d within the %d-room print scan)."
                % (mt.table_max, TABLE_SCAN_CAP))
        unres = [s for s in sc.subs
                 if s["addr"] and mt.resolve(s["addr"]) is None]
        if unres:
            say("  %d submission(s) resolve to no room - characters, props, the "
                "view model and the 2D" % len(unres))
            say("      passes all branch from lists that are in no room's row. "
                "They are not missing rooms.")

    if args.rooms and mt.text:
        say("")
        say("[submissions]  every G_DL the interpreter executed, as the sidecar "
            "holds it")
        say("   ord  kind    addr      +off   tris  centre  parent  what")
        kinds = {0: "frame ", 1: "call  ", 2: "branch"}
        for s in sc.subs:
            say("  %-5d %s %08x  0x%04x %-5u %-7u %-7d %s"
                % (s["ord"], kinds.get(s["kind"], "?     "), s["addr"],
                   s["off"] & 0xFFFF, s["tris"], s["centre"], s["parent"],
                   name_dl(mt, s["addr"])))

    print("\n".join(out))
    return 0


if __name__ == "__main__":
    sys.exit(main())
