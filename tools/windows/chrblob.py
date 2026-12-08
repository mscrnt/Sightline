"""Decode and compare chr state blob captures (SL_TRACE_CHR_OUT).

A capture holds, per selected character per tick, the exact bytes
sl_entity_hash (src/native/sl_state_reader.c) packs before hashing - written by
src/platform/sl_trace_chr.c. This reader names every byte by the layout table
below, which mirrors that packing order for state schema 13, layout 1; the
self-test (tools/windows/chrblobtest.py) checks the table against the packing
calls in the source so the two cannot drift silently.

usage:
  chrblob.py dump <capture> [--chr N] [--tick A-B]
  chrblob.py diff <live capture> <replay capture>

A record's identity is (tick, chrnum, slot). chrnum alone is not unique: the
state reader keys colliding chrnums by slot, so two characters can share one
chrnum in a tick. A capture holding the same identity twice is rejected.

diff aligns live and replay records by identity and prints the FIRST field
that differs in an aligned pair, with both values and, for floats, their bit
patterns. It also lists every identity present on one side only and every
aligned pair whose frame counter differs.

Exit codes:
  0  both captures hold the same non-empty set of identities, and every pair
     has the same frame counter and the same bytes
  1  at least one aligned pair differs in a named field (alignment problems,
     if any, are listed as well)
  2  usage error, including a malformed --tick or --chr filter
  3  a capture is rejected: bad header, unknown layout, truncated record,
     chrnum disagreeing with its blob, duplicate identity
  4  no named field differs, but the captures do not align: nothing in
     common, identities present on one side only, or a frame counter that
     differs between an aligned pair
"""
import argparse
import struct
import sys

MAGIC = b"SLCB"
VERSION = 1
SCHEMA = 13
LAYOUT = 1
HEAD = 16
REC_HEAD = 12

# (name, kind) in packing order. kind: u8 u16 u32 s32 f32. Widths add to the
# blob length the header must declare.
LAYOUT1 = [
    ("chrnum", "u16"), ("chrflags", "u32"), ("damage", "f32"), ("maxdamage", "f32"),
    ("timer60", "s32"), ("weapon_r", "u32"), ("weapon_l", "u32"),
    ("animframe1", "f32"), ("animframe2", "f32"), ("scale", "f32"),
    ("actiontype", "u8"), ("accuracyrating", "u8"), ("speedrating", "u8"),
    ("firecount0", "u8"), ("firecount1", "u8"), ("sleep", "u8"),
    ("invalidmove", "u8"), ("numclosearghs", "u8"), ("numarghs", "u8"),
    ("arghrating", "u8"), ("aimendcount", "u8"), ("grenadeprob", "u8"),
    ("flinchcnt", "u8"), ("hidden", "u16"), ("lastwalk60", "s32"),
    ("lastmoveok60", "s32"), ("visionrange", "f32"), ("lastseetarget60", "s32"),
    ("lastshooter", "u16"), ("timeshooter", "u16"), ("hearingscale", "f32"),
    ("lastheartarget60", "s32"), ("aioffset", "u16"), ("aireturnlist", "u16"),
    ("chrseeshot", "u16"), ("chrseedie", "u16"),
    ("prevpos.x", "f32"), ("prevpos.y", "f32"), ("prevpos.z", "f32"),
    ("fallspeed.x", "f32"), ("fallspeed.y", "f32"), ("fallspeed.z", "f32"),
    ("lastknowntargetpos.x", "f32"), ("lastknowntargetpos.y", "f32"),
    ("lastknowntargetpos.z", "f32"),
]
WIDTH = {"u8": 1, "u16": 2, "u32": 4, "s32": 4, "f32": 4}
FMT = {"u8": ">B", "u16": ">H", "u32": ">I", "s32": ">i", "f32": ">f"}
BLOB_LEN = sum(WIDTH[k] for _, k in LAYOUT1)


class Rejected(Exception):
    pass


def load(path):
    data = open(path, "rb").read()
    if len(data) < HEAD:
        raise Rejected("%s: %d bytes, shorter than the 16-byte header" % (path, len(data)))
    magic = data[:4]
    ver, schema, layout, blen, zero = struct.unpack(">HHHHI", data[4:16])
    if magic != MAGIC:
        raise Rejected("%s: not a chr blob capture (magic %r)" % (path, magic))
    if ver != VERSION or schema != SCHEMA or layout != LAYOUT or zero != 0:
        raise Rejected("%s: version %d schema %d layout %d reserved %d - this reader knows "
                       "version %d schema %d layout %d" % (path, ver, schema, layout, zero,
                                                           VERSION, SCHEMA, LAYOUT))
    if blen != BLOB_LEN:
        raise Rejected("%s: blob length %d, layout %d is %d bytes" % (path, blen, LAYOUT, BLOB_LEN))
    rs = REC_HEAD + blen
    body = len(data) - HEAD
    if body % rs != 0:
        raise Rejected("%s: TRUNCATED - %d byte(s) past the last whole record" % (path, body % rs))
    recs = []
    seen = {}
    for i in range(body // rs):
        o = HEAD + i * rs
        tick, fc, chrnum, slot = struct.unpack(">IIHH", data[o:o + REC_HEAD])
        blob = data[o + REC_HEAD:o + rs]
        if struct.unpack(">H", blob[:2])[0] != chrnum:
            raise Rejected("%s: record %d names chr %d but its blob holds chr %d"
                           % (path, i, chrnum, struct.unpack(">H", blob[:2])[0]))
        ident = (tick, chrnum, slot)
        if ident in seen:
            raise Rejected("%s: records %d and %d share the identity tick %d chr %d slot %d"
                           % (path, seen[ident], i, tick, chrnum, slot))
        seen[ident] = i
        recs.append({"tick": tick, "fc": fc, "chr": chrnum, "slot": slot, "blob": blob})
    return recs


def ident(r):
    return (r["tick"], r["chr"], r["slot"])


class Usage(Exception):
    pass


def tick_range(text):
    """'A-B' with decimal A <= B, else a usage error."""
    parts = text.split("-")
    if len(parts) != 2 or not all(p.isdigit() and p.isascii() for p in parts):
        raise Usage("--tick must be <first>-<last>, decimal (got %r)" % text)
    lo, hi = int(parts[0]), int(parts[1])
    if lo > hi:
        raise Usage("--tick range is descending (got %r)" % text)
    return lo, hi


def fields(blob):
    out = []
    o = 0
    for name, kind in LAYOUT1:
        raw = blob[o:o + WIDTH[kind]]
        val = struct.unpack(FMT[kind], raw)[0]
        out.append((name, kind, o, raw, val))
        o += WIDTH[kind]
    return out


def show(kind, raw, val):
    if kind == "f32":
        return "%r (0x%s)" % (val, raw.hex())
    return "%d (0x%s)" % (val, raw.hex())


def cmd_dump(args):
    lo, hi = tick_range(args.tick) if args.tick is not None else (None, None)
    if args.chr is not None and not (0 <= args.chr <= 65535):
        raise Usage("--chr must be 0..65535 (got %d)" % args.chr)
    recs = load(args.capture)
    for r in recs:
        if args.chr is not None and r["chr"] != args.chr:
            continue
        if lo is not None and not (lo <= r["tick"] <= hi):
            continue
        print("tick %d fc %d chr %d slot %d" % (r["tick"], r["fc"], r["chr"], r["slot"]))
        for name, kind, off, raw, val in fields(r["blob"]):
            print("  +%3d %-22s %s" % (off, name, show(kind, raw, val)))
    return 0


def cmd_diff(args):
    a, b = load(args.live), load(args.replay)
    ia = {ident(r): r for r in a}
    ib = {ident(r): r for r in b}
    common = [ident(r) for r in a if ident(r) in ib]     # live order
    live_only = sorted(set(ia) - set(ib))
    replay_only = sorted(set(ib) - set(ia))
    fc_mismatch = [k for k in common if ia[k]["fc"] != ib[k]["fc"]]

    first = None
    for k in common:
        if ia[k]["blob"] != ib[k]["blob"]:
            first = k
            break
    if first is not None:
        ra, rb = ia[first], ib[first]
        fa, fb = fields(ra["blob"]), fields(rb["blob"])
        diffs = [(x, y) for x, y in zip(fa, fb) if x[3] != y[3]]
        print("first differing record: tick %d chr %d slot %d (live fc %d, replay fc %d)"
              % (ra["tick"], ra["chr"], ra["slot"], ra["fc"], rb["fc"]))
        for x, y in diffs:
            print("  FIELD %-22s +%3d live %s  replay %s"
                  % (x[0], x[2], show(x[1], x[3], x[4]), show(y[1], y[3], y[4])))
        print("first differing field: %s" % diffs[0][0][0])

    print("aligned %d record(s); live-only %d; replay-only %d; frame-counter mismatches %d"
          % (len(common), len(live_only), len(replay_only), len(fc_mismatch)))
    for label, keys in (("LIVE-ONLY", live_only), ("REPLAY-ONLY", replay_only),
                        ("FC MISMATCH", fc_mismatch)):
        for k in keys[:8]:
            extra = ""
            if label == "FC MISMATCH":
                extra = " live fc %d replay fc %d" % (ia[k]["fc"], ib[k]["fc"])
            print("  %-11s tick %d chr %d slot %d%s" % (label, k[0], k[1], k[2], extra))
        if len(keys) > 8:
            print("  %-11s ... %d more" % (label, len(keys) - 8))

    if first is not None:
        return 1
    if not common or live_only or replay_only or fc_mismatch:
        if not common:
            print("NOT ALIGNED: the captures have no record in common")
        else:
            print("NOT ALIGNED: no named field differs, but the record sets or frame counters do")
        return 4
    print("no field differs in %d aligned record(s)" % len(common))
    return 0


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = p.add_subparsers(dest="cmd", required=True)
    d = sub.add_parser("dump")
    d.add_argument("capture")
    d.add_argument("--chr", type=int)
    d.add_argument("--tick")
    f = sub.add_parser("diff")
    f.add_argument("live")
    f.add_argument("replay")
    args = p.parse_args(argv)
    try:
        return cmd_dump(args) if args.cmd == "dump" else cmd_diff(args)
    except Usage as e:
        print("usage error: %s" % e)
        return 2
    except Rejected as e:
        print("REJECTED: %s" % e)
        return 3


if __name__ == "__main__":
    raise SystemExit(main())
