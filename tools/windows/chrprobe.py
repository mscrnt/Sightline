"""Decode and compare first-difference probe captures (SL_TRACE_CHR_PROBE).

A probe capture is written beside a chr state blob capture
(SL_TRACE_CHR_OUT, tools/windows/chrblob.py) for the same ticks and chrnums by
src/platform/sl_trace_chr.c, with payloads packed by sl_probe_player and
sl_probe_chr in src/native/sl_state_reader.c at the end-of-tick state capture.
It holds raw values the hashed fields are computed from: per tick one PLAYER
record (applied view angles) and per selected chr one CHR record (the root
position the next tick copies into prevpos, the rest of the model root's
runtime data, and weapon sound-slot occupancy). The tables below name every
word; the self-test (tools/windows/chrprobetest.py) checks them against the
packing calls so the two cannot drift silently.

usage:
  chrprobe.py dump <probe> [--id N|player] [--tick A-B]
  chrprobe.py diff <live probe> <replay probe>
  chrprobe.py chain <probe> <chr blob capture>

diff aligns records by identity (tick, id, slot) and reports the FIRST TICK at
which any aligned pair differs, with EVERY differing word of every record at
that tick (player first, then chrs by chrnum), both values and, for floats,
their bit patterns. Within one tick the records are simultaneous (all sampled
at the end-of-tick capture), so the report orders them by tick, not by cause.

chain checks, for each chr, that the blob's prevpos at tick T+1 equals the
probe's prop_pos at tick T bit for bit - i.e. that nothing between the two
end-of-tick captures moved the root before the update copied it.

Exit codes (as chrblob.py):
  0  same non-empty identity set, same frame counters, same bytes (chain: all
     adjacent pairs agree)
  1  at least one aligned pair differs (chain: at least one pair disagrees)
  2  usage error
  3  a capture is rejected: bad header, unknown layout, truncated record,
     duplicate identity
  4  nothing differs in content, but the captures do not align
"""
import argparse
import os
import struct
import sys

MAGIC = b"SLCP"
VERSION = 1
SCHEMA = 13
HEAD = 16
REC_HEAD = 12
PLAYER_ID = 0xFFFF

# (name, kind) in packing order; kind u32 s32 f32. sl_probe_player.
PLAYER1 = [
    ("vv_theta", "f32"), ("speedtheta", "f32"), ("vv_costheta", "f32"), ("vv_sintheta", "f32"),
    ("vv_verta", "f32"), ("vv_verta360", "f32"), ("speedverta", "f32"),
    ("vv_cosverta", "f32"), ("vv_sinverta", "f32"),
    ("pos.x", "f32"), ("pos.y", "f32"), ("pos.z", "f32"),
    ("mlook_published.active", "u32"), ("mlook_published.yaw", "f32"),
    ("mlook_published.pitch", "f32"),
]
# sl_probe_chr. flags: bit 0 root readable; bits 4..7 sound slots
# field_160[0].SEbuffer1, [0].SEbuffer2, [1].SEbuffer1, [1].SEbuffer2 occupied.
CHR1 = [
    ("prop_pos.x", "f32"), ("prop_pos.y", "f32"), ("prop_pos.z", "f32"), ("flags", "u32"),
    ("root.unk00_unk02", "u32"), ("root.ground", "f32"),
    ("root.pos.x", "f32"), ("root.pos.y", "f32"), ("root.pos.z", "f32"),
    ("root.subroty", "f32"), ("root.unk18", "f32"), ("root.unk1c", "u32"), ("root.unk20", "f32"),
    ("root.unk24.x", "f32"), ("root.unk24.y", "f32"), ("root.unk24.z", "f32"),
    ("root.unk30", "f32"),
    ("root.unk34.x", "f32"), ("root.unk34.y", "f32"), ("root.unk34.z", "f32"),
    ("root.unk40.x", "f32"), ("root.unk40.y", "f32"), ("root.unk40.z", "f32"),
    ("root.unk4c.x", "f32"), ("root.unk4c.y", "f32"), ("root.unk4c.z", "f32"),
    ("root.unk58", "f32"), ("root.unk5c", "f32"),
    ("field_178[0]", "s32"), ("field_178[1]", "s32"),
]
FMT = {"u32": ">I", "s32": ">i", "f32": ">f"}
PLAYER_LEN = 4 * len(PLAYER1)
CHR_LEN = 4 * len(CHR1)


class Rejected(Exception):
    pass


class Usage(Exception):
    pass


def load(path):
    data = open(path, "rb").read()
    if len(data) < HEAD:
        raise Rejected("%s: %d bytes, shorter than the 16-byte header" % (path, len(data)))
    ver, schema, plen, clen, zero = struct.unpack(">HHHHI", data[4:16])
    if data[:4] != MAGIC:
        raise Rejected("%s: not a probe capture (magic %r)" % (path, data[:4]))
    if ver != VERSION or schema != SCHEMA or zero != 0:
        raise Rejected("%s: version %d schema %d reserved %d - this reader knows version %d schema %d"
                       % (path, ver, schema, zero, VERSION, SCHEMA))
    if plen != PLAYER_LEN or clen != CHR_LEN:
        raise Rejected("%s: payload lengths %d/%d, layout 1 is %d/%d" % (path, plen, clen, PLAYER_LEN, CHR_LEN))
    recs, seen, o, i = [], {}, HEAD, 0
    while o < len(data):
        if o + REC_HEAD > len(data):
            raise Rejected("%s: TRUNCATED record header at byte %d" % (path, o))
        tick, fc, ident, slot = struct.unpack(">IIHH", data[o:o + REC_HEAD])
        n = PLAYER_LEN if ident == PLAYER_ID else CHR_LEN
        if ident == PLAYER_ID and slot != 0xFFFF:
            raise Rejected("%s: record %d is a player record with slot %d" % (path, i, slot))
        if o + REC_HEAD + n > len(data):
            raise Rejected("%s: TRUNCATED - record %d needs %d payload bytes" % (path, i, n))
        key = (tick, ident, slot)
        if key in seen:
            raise Rejected("%s: records %d and %d share the identity tick %d id %d slot %d"
                           % (path, seen[key], i, tick, ident, slot))
        seen[key] = i
        recs.append({"tick": tick, "fc": fc, "id": ident, "slot": slot,
                     "payload": data[o + REC_HEAD:o + REC_HEAD + n]})
        o += REC_HEAD + n
        i += 1
    return recs


def fields(rec):
    table = PLAYER1 if rec["id"] == PLAYER_ID else CHR1
    out = []
    for k, (name, kind) in enumerate(table):
        raw = rec["payload"][4 * k:4 * k + 4]
        out.append((name, kind, 4 * k, raw, struct.unpack(FMT[kind], raw)[0]))
    return out


def show(kind, raw, val):
    if kind == "f32":
        return "%r (0x%s)" % (val, raw.hex())
    return "%d (0x%s)" % (val, raw.hex())


def label(rec):
    return "player" if rec["id"] == PLAYER_ID else "chr %d slot %d" % (rec["id"], rec["slot"])


def tick_range(text):
    parts = text.split("-")
    if len(parts) != 2 or not all(p.isdigit() and p.isascii() for p in parts):
        raise Usage("--tick must be <first>-<last>, decimal (got %r)" % text)
    lo, hi = int(parts[0]), int(parts[1])
    if lo > hi:
        raise Usage("--tick range is descending (got %r)" % text)
    return lo, hi


def ident(r):
    return (r["tick"], r["id"], r["slot"])


def order(k):
    return (k[0], 0 if k[1] == PLAYER_ID else 1, k[1], k[2])


def cmd_dump(a):
    lo, hi = tick_range(a.tick) if a.tick is not None else (None, None)
    want = None
    if a.id is not None:
        if a.id == "player":
            want = PLAYER_ID
        elif a.id.isdigit() and int(a.id) < PLAYER_ID:
            want = int(a.id)
        else:
            raise Usage("--id must be 'player' or a chrnum 0..65534 (got %r)" % a.id)
    for r in load(a.capture):
        if want is not None and r["id"] != want:
            continue
        if lo is not None and not (lo <= r["tick"] <= hi):
            continue
        print("tick %d fc %d %s" % (r["tick"], r["fc"], label(r)))
        for name, kind, off, raw, val in fields(r):
            print("  +%3d %-24s %s" % (off, name, show(kind, raw, val)))
    return 0


def cmd_diff(a):
    la, lb = load(a.live), load(a.replay)
    ia = {ident(r): r for r in la}
    ib = {ident(r): r for r in lb}
    common = sorted(set(ia) & set(ib), key=order)
    live_only = sorted(set(ia) - set(ib), key=order)
    replay_only = sorted(set(ib) - set(ia), key=order)
    fc_mismatch = [k for k in common if ia[k]["fc"] != ib[k]["fc"]]
    first_tick = next((k[0] for k in common if ia[k]["payload"] != ib[k]["payload"]), None)
    if first_tick is not None:
        print("first differing tick: %d" % first_tick)
        for k in common:
            if k[0] != first_tick or ia[k]["payload"] == ib[k]["payload"]:
                continue
            ra, rb = ia[k], ib[k]
            print("  %s (live fc %d, replay fc %d)" % (label(ra), ra["fc"], rb["fc"]))
            for x, y in zip(fields(ra), fields(rb)):
                if x[3] != y[3]:
                    print("    FIELD %-24s +%3d live %s  replay %s"
                          % (x[0], x[2], show(x[1], x[3], x[4]), show(y[1], y[3], y[4])))
        same = [label(ia[k]) for k in common if k[0] == first_tick and ia[k]["payload"] == ib[k]["payload"]]
        print("  identical at that tick: %s" % (", ".join(same) or "none"))
    print("aligned %d record(s); live-only %d; replay-only %d; frame-counter mismatches %d"
          % (len(common), len(live_only), len(replay_only), len(fc_mismatch)))
    for name, keys in (("LIVE-ONLY", live_only), ("REPLAY-ONLY", replay_only), ("FC MISMATCH", fc_mismatch)):
        for k in keys[:8]:
            print("  %-11s tick %d id %d slot %d" % (name, k[0], k[1], k[2]))
        if len(keys) > 8:
            print("  %-11s ... %d more" % (name, len(keys) - 8))
    if first_tick is not None:
        return 1
    if not common or live_only or replay_only or fc_mismatch:
        print("NOT ALIGNED")
        return 4
    print("no word differs in %d aligned record(s)" % len(common))
    return 0


def cmd_chain(a):
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import chrblob
    probe = {(r["tick"], r["id"], r["slot"]): r for r in load(a.capture) if r["id"] != PLAYER_ID}
    blobs = {}
    try:
        blob_recs = chrblob.load(a.blob)
    except chrblob.Rejected as e:
        raise Rejected(str(e))
    for r in blob_recs:
        f = {name: raw for name, _, _, raw, _ in chrblob.fields(r["blob"])}
        blobs[(r["tick"], r["chr"], r["slot"])] = f["prevpos.x"] + f["prevpos.y"] + f["prevpos.z"]
    agree = disagree = 0
    for (t, c, s), r in sorted(probe.items()):
        nxt = blobs.get((t + 1, c, s))
        if nxt is None:
            continue
        if r["payload"][0:12] == nxt:
            agree += 1
        else:
            disagree += 1
            if disagree <= 8:
                print("  chr %d slot %d: prop_pos at tick %d %s != blob prevpos at tick %d %s"
                      % (c, s, t, r["payload"][0:12].hex(), t + 1, nxt.hex()))
    print("chain: %d pair(s) agree, %d disagree (prop_pos at T vs blob prevpos at T+1)" % (agree, disagree))
    if agree + disagree == 0:
        return 4
    return 1 if disagree else 0


def main(argv=None):
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    d = sub.add_parser("dump")
    d.add_argument("capture")
    d.add_argument("--id")
    d.add_argument("--tick")
    f = sub.add_parser("diff")
    f.add_argument("live")
    f.add_argument("replay")
    c = sub.add_parser("chain")
    c.add_argument("capture")
    c.add_argument("blob")
    try:
        a = ap.parse_args(argv)
    except SystemExit as e:
        return 2 if e.code else 0
    try:
        return {"dump": cmd_dump, "diff": cmd_diff, "chain": cmd_chain}[a.cmd](a)
    except Usage as e:
        print("usage error: %s" % e)
        return 2
    except Rejected as e:
        print("REJECTED: %s" % e)
        return 3


if __name__ == "__main__":
    raise SystemExit(main())
