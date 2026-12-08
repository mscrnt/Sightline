#!/usr/bin/env python3
"""Validate every compatible USA ROM clipping file in memory."""

import csv
import ctypes
import hashlib
from pathlib import Path
import sys
import zlib


ROOT = Path(__file__).resolve().parents[2]
USA_SHA1 = "abe01e4aeb033b6c0836819f549c791b26cfde83"


class File(ctypes.Structure):
    _fields_ = [(name, ctypes.c_size_t) for name in
                ("first_tile", "region_count", "tile_count", "tile_end")]


def main():
    rom = Path(sys.argv[1]).read_bytes()
    if hashlib.sha1(rom).hexdigest() != USA_SHA1:
        raise ValueError("expected compatible USA ROM")
    library = ctypes.CDLL(sys.argv[2])
    library.sl_stan_wire_scan.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                          ctypes.POINTER(File)]
    library.sl_stan_wire_region.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                            ctypes.c_size_t,
                                            ctypes.POINTER(ctypes.c_size_t)]
    files = regions = tiles = 0
    with (ROOT / "scripts/filelist.u.csv").open(newline="", encoding="utf-8") as stream:
        for row in csv.reader(stream):
            if len(row) < 3 or not row[2].startswith("assets/obseg/stan/"):
                continue
            start, length = int(row[0]), int(row[1])
            if length == 0 and row[4] == "1":
                continue
            if length < 3 or start + length > len(rom):
                raise ValueError(f"{row[2]}: invalid ROM range")
            packed = rom[start:start + length]
            if packed[:2] != b"\x11\x72":
                raise ValueError(f"{row[2]}: not 1172 compressed")
            raw = zlib.decompress(packed[2:], -15)
            source = ctypes.create_string_buffer(raw)
            file = File()
            if library.sl_stan_wire_scan(source, len(raw), ctypes.byref(file)):
                raise ValueError(f"{row[2]}: invalid clipping file")
            for index in range(file.region_count):
                offset = ctypes.c_size_t()
                if library.sl_stan_wire_region(source, len(raw), index,
                                                ctypes.byref(offset)):
                    raise ValueError(f"{row[2]}: region {index} invalid")
            files += 1
            regions += file.region_count
            tiles += file.tile_count
    if not files:
        raise ValueError("no clipping files checked")
    print(f"clipping wire: {files} files, {regions} region offsets, {tiles} tiles")


if __name__ == "__main__":
    main()
