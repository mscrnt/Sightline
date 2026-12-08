#!/usr/bin/env python3
"""Check native background wire bounds against every USA ROM background file.

The ROM is only read in memory. No game data is emitted or added to the repo.
"""

import csv
import ctypes
import hashlib
from pathlib import Path
import sys


ROOT = Path(__file__).resolve().parents[2]
USA_SHA1 = "abe01e4aeb033b6c0836819f549c791b26cfde83"


class Header(ctypes.Structure):
    _fields_ = [(name, ctypes.c_size_t) for name in
                ("rooms", "portals", "visibility", "environment", "prefix_bytes")]


class Room(ctypes.Structure):
    _fields_ = ([(name, ctypes.c_uint32) for name in
                 ("point", "primary", "secondary")] +
                [("position", ctypes.c_float * 3)])


class Portal(ctypes.Structure):
    _fields_ = ([("polygon", ctypes.c_size_t)] +
                [(name, ctypes.c_uint8) for name in
                 ("room1", "room2", "controls1", "controls2", "points")])


def check_file(lib, name, data):
    source = ctypes.create_string_buffer(data)
    header = Header()
    prefix = ctypes.create_string_buffer(data[:0x40])
    if lib.sl_bg_wire_header_read(prefix, 0x40, len(data), ctypes.byref(header)):
        raise ValueError(f"{name}: invalid header")
    if header.prefix_bytes > len(data):
        raise ValueError(f"{name}: prefix beyond file")
    rooms = ctypes.c_size_t()
    portals = ctypes.c_size_t()
    if lib.sl_bg_wire_room_count(source, header.prefix_bytes, len(data),
                                  ctypes.byref(header), ctypes.byref(rooms)):
        raise ValueError(f"{name}: invalid room table")
    if lib.sl_bg_wire_portal_count(source, header.prefix_bytes,
                                    ctypes.byref(header), ctypes.byref(portals)):
        raise ValueError(f"{name}: invalid portal table")
    room = Room()
    portal = Portal()
    for i in range(rooms.value):
        if lib.sl_bg_wire_room_read(source, header.prefix_bytes, len(data),
                                    ctypes.byref(header), i, ctypes.byref(room)):
            raise ValueError(f"{name}: room {i} invalid")
    for i in range(portals.value):
        if lib.sl_bg_wire_portal_read(source, header.prefix_bytes,
                                      ctypes.byref(header), i, ctypes.byref(portal)):
            raise ValueError(f"{name}: portal {i} invalid")
    return rooms.value, portals.value


def main():
    rom = Path(sys.argv[1]).read_bytes()
    if hashlib.sha1(rom).hexdigest() != USA_SHA1:
        raise ValueError("expected compatible USA ROM")
    lib = ctypes.CDLL(sys.argv[2])
    lib.sl_bg_wire_header_read.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                           ctypes.c_size_t, ctypes.POINTER(Header)]
    lib.sl_bg_wire_room_count.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                          ctypes.c_size_t, ctypes.POINTER(Header),
                                          ctypes.POINTER(ctypes.c_size_t)]
    lib.sl_bg_wire_portal_count.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                            ctypes.POINTER(Header),
                                            ctypes.POINTER(ctypes.c_size_t)]
    lib.sl_bg_wire_room_read.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                         ctypes.c_size_t, ctypes.POINTER(Header),
                                         ctypes.c_size_t, ctypes.POINTER(Room)]
    lib.sl_bg_wire_portal_read.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                           ctypes.POINTER(Header), ctypes.c_size_t,
                                           ctypes.POINTER(Portal)]
    files = rooms = portals = 0
    with (ROOT / "scripts/filelist.u.csv").open(newline="", encoding="utf-8") as stream:
        for row in csv.reader(stream):
            if (len(row) < 3 or not row[2].startswith("assets/obseg/bg/") or
                    not row[2].endswith(".bin")):
                continue
            start, length = int(row[0]), int(row[1])
            if length == 0 and row[4] == "1":
                continue  # Unused placeholder resource in the USA file table.
            if length < 0x40 or start + length > len(rom):
                raise ValueError(f"{row[2]}: invalid ROM range")
            nrooms, nportals = check_file(lib, row[2], rom[start:start + length])
            files += 1
            rooms += nrooms
            portals += nportals
    if not files:
        raise ValueError("no background files checked")
    print(f"background wire: {files} files, {rooms} room records, "
          f"{portals} portal records")


if __name__ == "__main__":
    main()
