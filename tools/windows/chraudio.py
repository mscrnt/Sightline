"""Decode and compare audio-service timelines (SL_TRACE_CHR_AUDIO).

Written beside a chr state blob capture (tools/windows/chrblob.py) for the same
ticks by src/platform/sl_trace_chr.c, from records packed at the three audio
service sites in src/platform/sl_ultra_shim.c (sl_tca_emit): the live retrace,
the replay cadence and the wheel fill. A chr weapon sound slot returns to NULL
only inside an audio frame, so this places the audio frames on the ticks.

usage:
  chraudio.py dump <timeline> [--tick A-B]
  chraudio.py ticks <timeline> [--tick A-B]        one line per tick
  chraudio.py diff <live timeline> <replay timeline>

Fields per record: tick, ordinal, site (live-retrace, replay-cadence,
fill-live, fill-replay), site counter (live: VI count; replay: services;
fill: fill services), attempted / accepted (only where the site decides it,
else '-'), frames produced by the service, audio frame count after, DAC queue
head bytes and depth after, AI submits and underruns after.

diff compares PER TICK, because the two sides issue services from different
sites with different counters: the frames produced in the tick, the audio
frame count at the tick's end, the DAC head/depth after the tick's last
service, and the submit / underrun counters. It prints the first tick at which
any of those differ, with both sides' records for that tick.

Exit codes: 0 same per-tick view over the common ticks; 1 a tick differs;
2 usage error; 3 a capture is rejected (header, length, truncation,
ordinals not strictly increasing); 4 no common ticks.
"""
import argparse
import struct
import sys

MAGIC = b"SLCA"
VERSION = 1
SCHEMA = 13
RECLEN = 32
SITES = {1: "live-retrace", 2: "replay-cadence", 3: "fill-live", 4: "fill-replay"}


class Rejected(Exception):
    pass


class Usage(Exception):
    pass


def load(path):
    data = open(path, "rb").read()
    if len(data) < 16:
        raise Rejected("%s: %d bytes, shorter than the 16-byte header" % (path, len(data)))
    if data[:4] != MAGIC:
        raise Rejected("%s: not an audio timeline (magic %r)" % (path, data[:4]))
    ver, schema, reclen, z16, z32 = struct.unpack(">HHHHI", data[4:16])
    if ver != VERSION or schema != SCHEMA or reclen != RECLEN or z16 or z32:
        raise Rejected("%s: version %d schema %d record %d reserved %d/%d - this reader knows %d/%d/%d"
                       % (path, ver, schema, reclen, z16, z32, VERSION, SCHEMA, RECLEN))
    body = len(data) - 16
    if body % RECLEN:
        raise Rejected("%s: TRUNCATED - %d byte(s) past the last whole record" % (path, body % RECLEN))
    out, prev = [], None
    for i in range(body // RECLEN):
        o = 16 + i * RECLEN
        tick, ordn, ctr, af, head, subs, unders = struct.unpack(">IIIIIII", data[o:o + 28])
        site, flags, depth, made = data[o + 28], data[o + 29], data[o + 30], data[o + 31]
        if site not in SITES:
            raise Rejected("%s: record %d has unknown site %d" % (path, i, site))
        if flags & ~0x0F:
            raise Rejected("%s: record %d has reserved flag bits 0x%02x" % (path, i, flags))
        if prev is not None and ordn <= prev:
            raise Rejected("%s: record %d ordinal %d does not increase (previous %d)" % (path, i, ordn, prev))
        prev = ordn
        att = None if not flags & 1 else bool(flags & 2)
        acc = None if not flags & 4 else bool(flags & 8)
        out.append({"tick": tick, "ord": ordn, "ctr": ctr, "af": af, "head": head, "subs": subs,
                    "unders": unders, "site": site, "att": att, "acc": acc, "depth": depth, "made": made})
    return out


def tick_range(text):
    parts = text.split("-")
    if len(parts) != 2 or not all(p.isdigit() and p.isascii() for p in parts):
        raise Usage("--tick must be <first>-<last>, decimal (got %r)" % text)
    lo, hi = int(parts[0]), int(parts[1])
    if lo > hi:
        raise Usage("--tick range is descending (got %r)" % text)
    return lo, hi


def yn(v):
    return "-" if v is None else ("y" if v else "n")


def line(r):
    return ("tick %5d ord %6d %-14s ctr %6d att %s acc %s made %d af %6d head %5d depth %d subs %5d unders %d"
            % (r["tick"], r["ord"], SITES[r["site"]], r["ctr"], yn(r["att"]), yn(r["acc"]), r["made"],
               r["af"], r["head"], r["depth"], r["subs"], r["unders"]))


def per_tick(recs):
    out = {}
    for r in recs:
        t = out.setdefault(r["tick"], {"made": 0, "services": 0, "afs": [], "last": None})
        t["made"] += r["made"]
        t["services"] += 1
        if r["made"]:
            t["afs"].append(r["af"])
        t["last"] = r
    return out


def view(t):
    last = t["last"]
    return (t["made"], tuple(t["afs"]), last["af"], last["head"], last["depth"], last["subs"], last["unders"])


def main(argv=None):
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    for name in ("dump", "ticks"):
        p = sub.add_parser(name)
        p.add_argument("capture")
        p.add_argument("--tick")
    p = sub.add_parser("diff")
    p.add_argument("live")
    p.add_argument("replay")
    try:
        a = ap.parse_args(argv)
    except SystemExit as e:
        return 2 if e.code else 0
    try:
        if a.cmd in ("dump", "ticks"):
            lo, hi = tick_range(a.tick) if a.tick else (None, None)
            recs = [r for r in load(a.capture) if lo is None or lo <= r["tick"] <= hi]
            if a.cmd == "dump":
                for r in recs:
                    print(line(r))
            else:
                for tick, t in sorted(per_tick(recs).items()):
                    v = view(t)
                    print("tick %5d services %d frames %d afs %s | end af %d head %d depth %d subs %d unders %d"
                          % (tick, t["services"], v[0], list(v[1]), v[2], v[3], v[4], v[5], v[6]))
            return 0
        la, lb = load(a.live), load(a.replay)
        ta, tb = per_tick(la), per_tick(lb)
        common = sorted(set(ta) & set(tb))
        if not common:
            print("NOT ALIGNED: no tick in common")
            return 4
        first = next((t for t in common if view(ta[t]) != view(tb[t])), None)
        print("ticks: live %d, replay %d, common %d (%d-%d)" % (len(ta), len(tb), len(common), common[0], common[-1]))
        if first is None:
            print("no tick differs in frames produced, audio frame count, DAC head/depth or AI counters")
            return 0
        names = ("frames produced", "frame counts produced", "audio frame count at end", "DAC head",
                 "DAC depth", "AI submits", "AI underruns")
        va, vb = view(ta[first]), view(tb[first])
        print("first differing tick: %d" % first)
        for n, x, y in zip(names, va, vb):
            if x != y:
                print("  %-24s live %s  replay %s" % (n, x, y))
        prev = [t for t in common if t < first]
        if prev:
            p = prev[-1]
            print("  previous common tick %d: live %s | replay %s" % (p, view(ta[p]), view(tb[p])))
        for side, recs in (("live", la), ("replay", lb)):
            for r in recs:
                if r["tick"] == first:
                    print("  %-6s %s" % (side, line(r)))
        return 1
    except Usage as e:
        print("usage error: %s" % e)
        return 2
    except Rejected as e:
        print("REJECTED: %s" % e)
        return 3


if __name__ == "__main__":
    raise SystemExit(main())
