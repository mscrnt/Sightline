#!/usr/bin/env python3
"""Census the compatible USA ROM's model node wire graph without extracting files.

This establishes the input bounds for a future Win64 model sidecar decoder.
It does not validate host structures or claim a playable Win64 model loader.
"""

import csv
import ctypes
import hashlib
from pathlib import Path
import re
import sys
import zlib
from collections import Counter


ROOT = Path(__file__).resolve().parents[2]
USA_SHA1 = "abe01e4aeb033b6c0836819f549c791b26cfde83"
HEADER = re.compile(
    r"MODELFILEHEADER\(\s*([^,]+),\s*[^,]+,\s*[^,]+,\s*[^,]+,"
    r"\s*([^,]+),\s*[^,]+,\s*[^,]+,\s*[^,]+,\s*([^,)]+)"
)
MODEL_CATEGORIES = {"chr", "gun", "prop"}
NODE_BYTES = 24
TEXTURE_BYTES = 12
WIRE_VERTEX_BYTES = 16


def word(data, offset):
    if offset < 0 or offset + 4 > len(data):
        raise ValueError(f"word at {offset:#x} outside model")
    return int.from_bytes(data[offset:offset + 4], "big")


def half(data, offset):
    if offset < 0 or offset + 2 > len(data):
        raise ValueError(f"halfword at {offset:#x} outside model")
    return int.from_bytes(data[offset:offset + 2], "big")


def model_offset(value, data, name):
    if not value:
        return 0
    if value >> 24 != 5:
        raise ValueError(f"{name}: expected segment 05 address, got {value:#x}")
    offset = value & 0xFFFFFF
    if offset >= len(data):
        raise ValueError(f"{name}: offset {offset:#x} outside {len(data):#x} bytes")
    return offset


def checked_array(data, value, count, stride, name):
    """Check a cartridge-addressed array before a host-side decoder uses it."""
    if count < 0 or count > len(data) // stride:
        raise ValueError(f"{name}: count {count} exceeds file bounds")
    if not value:
        if count:
            raise ValueError(f"{name}: null pointer with {count} elements")
        return 0
    offset = model_offset(value, data, name)
    if offset + count * stride > len(data):
        raise ValueError(f"{name}: array ends outside model")
    return count


def headers():
    found = {}
    for path in (ROOT / "assets/obseg").rglob("*"):
        if path.name.lower() != "modelfileheader.inc.c":
            continue
        match = HEADER.search(path.read_text(encoding="utf-8", errors="replace"))
        if not match:
            raise ValueError(f"missing MODELFILEHEADER metadata: {path}")
        key = (path.parts[-3], match[1].strip().lower())
        if key in found:
            raise ValueError(f"duplicate model metadata: {key}")
        found[key] = (int(match[2], 0), int(match[3], 0))
    return found


class NativeNode(ctypes.Structure):
    _fields_ = [("opcode", ctypes.c_uint16)] + [
        (name, ctypes.c_size_t) for name in
        ("data", "parent", "next", "prev", "child")
    ]


class NativeEntry(ctypes.Structure):
    _fields_ = [("offset", ctypes.c_size_t), ("node", NativeNode)]


class HostNode(ctypes.Structure):
    _fields_ = [("opcode", ctypes.c_uint16)] + [
        (name, ctypes.c_void_p) for name in
        ("data", "parent", "next", "prev", "child")
    ]


class HostGraph(ctypes.Structure):
    _fields_ = [("nodes", ctypes.POINTER(HostNode)),
                ("switches", ctypes.POINTER(ctypes.c_void_p)),
                ("node_offsets", ctypes.POINTER(ctypes.c_size_t)),
                ("data_offsets", ctypes.POINTER(ctypes.c_size_t)),
                ("node_count", ctypes.c_size_t),
                ("switch_count", ctypes.c_size_t)]


class HostFile(ctypes.Structure):
    _fields_ = [("graph", HostGraph), ("data", ctypes.c_void_p),
                ("textures", ctypes.c_void_p), ("wire", ctypes.c_void_p),
                ("wire_bytes", ctypes.c_size_t), ("spans", ctypes.c_void_p),
                ("span_count", ctypes.c_size_t),
                ("span_capacity", ctypes.c_size_t)]


class HostSpan(ctypes.Structure):
    _fields_ = [("offset", ctypes.c_size_t), ("count", ctypes.c_size_t),
                ("kind", ctypes.c_uint), ("data", ctypes.c_void_p)]


class HostVertex(ctypes.Structure):
    _fields_ = [("x", ctypes.c_int16), ("y", ctypes.c_int16),
                ("z", ctypes.c_int16), ("index", ctypes.c_int16),
                ("middle", ctypes.c_uint64), ("tail", ctypes.c_uint32)]


def main(rom_path, dll_path=None, graph_dll_path=None, file_dll_path=None):
    rom = rom_path.read_bytes()
    if hashlib.sha1(rom).hexdigest() != USA_SHA1:
        raise ValueError("expected the compatible USA ROM SHA-1")
    metadata = headers()
    native = ctypes.CDLL(str(dll_path.resolve())) if dll_path else None
    host_graph_lib = (ctypes.CDLL(str(graph_dll_path.resolve()))
                      if graph_dll_path else None)
    host_file_lib = (ctypes.CDLL(str(file_dll_path.resolve()))
                     if file_dll_path else None)
    if native:
        native.sl_model_wire_node_at.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                                  ctypes.c_size_t,
                                                  ctypes.POINTER(NativeNode)]
        native.sl_model_wire_node_at.restype = ctypes.c_int
        native.sl_model_wire_scan.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                              ctypes.c_size_t, ctypes.c_size_t,
                                              ctypes.POINTER(NativeEntry),
                                              ctypes.c_size_t,
                                              ctypes.POINTER(ctypes.c_size_t)]
        native.sl_model_wire_scan.restype = ctypes.c_int
    if host_graph_lib:
        host_graph_lib.sl_model_decode_graph.argtypes = [
            ctypes.c_void_p, ctypes.c_size_t, ctypes.c_size_t,
            ctypes.c_size_t, ctypes.POINTER(HostGraph)]
        host_graph_lib.sl_model_decode_graph.restype = ctypes.c_int
        host_graph_lib.sl_model_native_graph_free.argtypes = [
            ctypes.POINTER(HostGraph)]
    if host_file_lib:
        host_file_lib.sl_model_decode_file.argtypes = [
            ctypes.c_void_p, ctypes.c_size_t, ctypes.c_size_t,
            ctypes.c_size_t, ctypes.POINTER(HostFile)]
        host_file_lib.sl_model_decode_file.restype = ctypes.c_int
        host_file_lib.sl_model_native_file_free.argtypes = [
            ctypes.POINTER(HostFile)]
    types = Counter()
    relation_targets = Counter()
    files = switches = nodes = max_nodes = render_vertices = collision_vertices = 0
    max_file = ""
    seen_keys = set()

    with (ROOT / "scripts/filelist.u.csv").open(newline="", encoding="utf-8") as stream:
        for row in csv.reader(stream):
            if len(row) < 3 or "/obseg/" not in row[2] or not row[2].endswith(".bin"):
                continue
            name = row[2]
            category = name.split("/")[2]
            if category not in MODEL_CATEGORIES:
                continue
            key = (category, Path(name).stem[1:-1].lower())
            if key not in metadata:
                raise ValueError(f"{name}: no model header metadata")
            seen_keys.add(key)
            num_switches, num_textures = metadata[key]
            start, length = int(row[0]), int(row[1])
            if start < 0 or length < 3 or start + length > len(rom):
                raise ValueError(f"{name}: ROM range outside image")
            compressed = rom[start:start + length]
            if compressed[:2] != b"\x11\x72":
                raise ValueError(f"{name}: expected 1172 compression")
            inflater = zlib.decompressobj(-15)
            data = inflater.decompress(compressed[2:]) + inflater.flush()
            if not inflater.eof:
                raise ValueError(f"{name}: truncated compressed stream")
            native_bytes = (ctypes.create_string_buffer(data)
                            if native or host_graph_lib or host_file_lib else None)
            root = num_switches * 4 + num_textures * TEXTURE_BYTES
            if root + NODE_BYTES > len(data):
                raise ValueError(f"{name}: root node outside model")

            switch_offsets = []
            for index in range(num_switches):
                switch_offsets.append(model_offset(word(data, index * 4), data,
                                                   f"{name} switch {index}"))
            switches += num_switches

            visited = set()
            node_types = {}
            collision_links = []
            rodata_refs = []
            pending = [root]
            while pending:
                offset = pending.pop()
                if offset in visited:
                    continue
                if offset % 4 or offset + NODE_BYTES > len(data):
                    raise ValueError(f"{name}: node {offset:#x} outside model")
                visited.add(offset)
                opcode = int.from_bytes(data[offset:offset + 2], "big") & 0xFF
                types[opcode] += 1
                node_types[offset] = opcode
                if native:
                    decoded = NativeNode()
                    if native.sl_model_wire_node_at(native_bytes, len(data), offset,
                                                    ctypes.byref(decoded)) != 0:
                        raise ValueError(f"{name}: native reader rejected node {offset:#x}")
                    expected = [model_offset(value, data, name) if value else
                                ctypes.c_size_t(-1).value for value in
                                (word(data, offset + field)
                                 for field in (4, 8, 12, 16, 20))]
                    actual = [getattr(decoded, field) for field in
                              ("data", "parent", "next", "prev", "child")]
                    if decoded.opcode != int.from_bytes(data[offset:offset + 2], "big") \
                            or actual != expected:
                        raise ValueError(f"{name}: native reader differs at {offset:#x}")
                rodata = model_offset(word(data, offset + 4), data,
                                      f"{name} node {offset:#x} rodata")
                label = f"{name} node {offset:#x}"
                if opcode == 4:
                    count = half(data, rodata + 16)
                    render_vertices += checked_array(
                        data, word(data, rodata + 12), count,
                        WIRE_VERTEX_BYTES, f"{label} render vertices")
                elif opcode == 24:
                    count = half(data, rodata + 12)
                    collision_count = half(data, rodata + 14)
                    render_vertices += checked_array(
                        data, word(data, rodata + 8), count,
                        WIRE_VERTEX_BYTES, f"{label} render vertices")
                    collision_vertices += checked_array(
                        data, word(data, rodata + 16), collision_count,
                        WIRE_VERTEX_BYTES, f"{label} collision vertices")
                    collision_start = model_offset(
                        word(data, rodata + 16), data,
                        f"{label} collision vertices")
                    if collision_count:
                        for vertex in range(collision_count):
                            link = word(data, collision_start + vertex * 16 + 8)
                            if link:
                                collision_links.append((model_offset(
                                    link, data, f"{label} collision link"), label))
                    usage_start = model_offset(word(data, rodata + 20), data,
                                               f"{label} point usage")
                    checked_array(data, word(data, rodata + 20), count,
                                  2, f"{label} point usage")
                    if count:
                        for vertex in range(count):
                            next_vertex = half(data, usage_start + vertex * 2)
                            if next_vertex != 0xFFFF and next_vertex >= count:
                                raise ValueError(
                                    f"{label}: point usage {vertex} -> "
                                    f"{next_vertex} outside {count}")
                elif opcode == 22:
                    count = word(data, rodata) * 4
                    render_vertices += checked_array(
                        data, word(data, rodata + 4), count,
                        WIRE_VERTEX_BYTES, f"{label} flare vertices")
                if opcode in (4, 24):
                    for field_name, delta in (("primary display list", 0),
                                              ("secondary display list", 4)):
                        value = word(data, rodata + delta)
                        if value:
                            model_offset(value, data, f"{label} {field_name}")
                elif opcode == 22:
                    value = word(data, rodata + 8)
                    if value:
                        model_offset(value, data, f"{label} primary display list")
                elif opcode == 12:
                    value = word(data, rodata + 24)
                    if value:
                        model_offset(value, data, f"{label} gunfire image")
                elif opcode == 13:
                    value = word(data, rodata + 16)
                    if value:
                        model_offset(value, data, f"{label} shadow image")
                for field_name, delta in ({
                    1: (("first_group", 4),),
                    2: (("child_group", 20),),
                    8: (("affects", 8),),
                    9: (("left", 24), ("right", 28)),
                    13: (("header", 20),),
                    18: (("controls", 0),),
                }.get(opcode, ())):
                    value = word(data, rodata + delta)
                    if value:
                        rodata_refs.append((field_name, model_offset(
                            value, data, f"{label} {field_name}")))
                for field in (8, 12, 16, 20):
                    child = model_offset(word(data, offset + field), data,
                                         f"{name} node {offset:#x} link {field:#x}")
                    if child:
                        pending.append(child)
            if native:
                capacity = len(data) // NODE_BYTES + 1
                entries = (NativeEntry * capacity)()
                native_count = ctypes.c_size_t()
                if native.sl_model_wire_scan(native_bytes, len(data), num_switches,
                                             num_textures, entries, capacity,
                                             ctypes.byref(native_count)) != 0:
                    raise ValueError(f"{name}: native graph scan failed")
                if {entries[i].offset for i in range(native_count.value)} != visited:
                    raise ValueError(f"{name}: native graph differs")
            if host_graph_lib:
                graph = HostGraph()
                if host_graph_lib.sl_model_decode_graph(
                        native_bytes, len(data), num_switches, num_textures,
                        ctypes.byref(graph)) != 0:
                    raise ValueError(f"{name}: host graph decode failed")
                try:
                    if graph.node_count != len(visited) or \
                            graph.switch_count != num_switches:
                        raise ValueError(f"{name}: host graph count differs")
                    addresses = {graph.node_offsets[i]:
                                 ctypes.addressof(graph.nodes[i])
                                 for i in range(graph.node_count)}
                    if set(addresses) != visited:
                        raise ValueError(f"{name}: host graph nodes differ")
                    for i in range(graph.node_count):
                        at = graph.node_offsets[i]
                        node = graph.nodes[i]
                        if node.opcode != int.from_bytes(data[at:at + 2], "big") \
                                or node.data is not None \
                                or graph.data_offsets[i] != model_offset(
                                    word(data, at + 4), data, name):
                            raise ValueError(f"{name}: host node {at:#x} differs")
                        for field, delta in (("parent", 8), ("next", 12),
                                             ("prev", 16), ("child", 20)):
                            raw_target = word(data, at + delta)
                            target = (model_offset(raw_target, data, name)
                                      if raw_target else None)
                            if getattr(node, field) != addresses.get(target):
                                raise ValueError(
                                    f"{name}: host node {at:#x} {field} differs")
                    for i in range(num_switches):
                        expected = (addresses.get(switch_offsets[i])
                                    if word(data, i * 4) else None)
                        if graph.switches[i] != expected:
                            raise ValueError(f"{name}: host switch {i} differs")
                finally:
                    host_graph_lib.sl_model_native_graph_free(ctypes.byref(graph))
            if host_file_lib:
                host_file = HostFile()
                if host_file_lib.sl_model_decode_file(
                        native_bytes, len(data), num_switches, num_textures,
                        ctypes.byref(host_file)) != 0:
                    raise ValueError(
                        f"{name}: native file decode failed; "
                        f"nodes={[(hex(at), node_types[at]) for at in sorted(visited)]}")
                try:
                    if host_file.graph.node_count != len(visited) or \
                            host_file.wire_bytes != len(data) or \
                            not host_file.data or not host_file.textures:
                        raise ValueError(f"{name}: native file metadata differs")
                    if any(not host_file.graph.nodes[i].data
                           for i in range(host_file.graph.node_count)):
                        raise ValueError(f"{name}: missing native rodata")
                    addresses = {host_file.graph.node_offsets[i]:
                                 ctypes.addressof(host_file.graph.nodes[i])
                                 for i in range(host_file.graph.node_count)}
                    spans = ctypes.cast(host_file.spans,
                                        ctypes.POINTER(HostSpan))
                    if ctypes.sizeof(HostVertex) != 24:
                        raise ValueError("unexpected x64 host vertex layout")
                    for span_index in range(host_file.span_count):
                        span = spans[span_index]
                        stride = 2 if span.kind == 3 else 12 if span.kind == 4 else 16
                        if span.offset + span.count * stride > len(data):
                            raise ValueError(f"{name}: native span outside wire")
                        for vertex in range(span.count):
                            source = span.offset + vertex * stride
                            if span.kind == 3:
                                expected = int.from_bytes(data[source:source + 2],
                                                          "big", signed=True)
                                actual = ctypes.c_int16.from_address(
                                    span.data + vertex * 2).value
                                if actual != expected:
                                    raise ValueError(f"{name}: point usage differs")
                                continue
                            if span.kind == 4:
                                address = span.data + vertex * 12
                                if (ctypes.c_uint32.from_address(address).value !=
                                        word(data, source) or
                                        ctypes.string_at(address + 4, 8) !=
                                        data[source + 4:source + 12]):
                                    raise ValueError(f"{name}: image record differs")
                                continue
                            address = span.data + vertex * 24
                            point = HostVertex.from_address(address)
                            expected = [int.from_bytes(data[source + part:
                                                            source + part + 2],
                                                       "big", signed=True)
                                        for part in (0, 2, 4, 6)]
                            if [point.x, point.y, point.z, point.index] != expected:
                                raise ValueError(f"{name}: vertex coordinates differ")
                            if span.kind == 1:
                                st = [int.from_bytes(data[source + part:
                                                          source + part + 2],
                                                     "big", signed=True)
                                      for part in (8, 10)]
                                host_st = [ctypes.c_int16.from_address(address + part).value
                                           for part in (8, 10)]
                                if host_st != st or ctypes.string_at(
                                        address + 16, 4) != data[source + 12:
                                                                 source + 16]:
                                    raise ValueError(f"{name}: render vertex differs")
                            elif span.kind == 2:
                                raw_link = word(data, source + 8)
                                related = (model_offset(raw_link, data, name)
                                           if raw_link else None)
                                actual_link = ctypes.c_void_p.from_address(
                                    address + 8).value
                                expected_link = addresses.get(related)
                                actual_index = ctypes.c_int16.from_address(
                                    address + 16).value
                                related_index = int.from_bytes(
                                    data[source + 12:source + 14],
                                    "big", signed=True)
                                if actual_link != expected_link or \
                                        actual_index != related_index:
                                    raise ValueError(f"{name}: collision link differs")
                            else:
                                raise ValueError(f"{name}: unknown native span kind")
                finally:
                    host_file_lib.sl_model_native_file_free(
                        ctypes.byref(host_file))
            files += 1
            nodes += len(visited)
            data_offsets = {model_offset(word(data, at + 4), data, name)
                            for at in visited}
            for field_name, target in rodata_refs:
                kind = ("node" if target in visited else
                        "rodata" if target in data_offsets else "other")
                relation_targets[(field_name, kind)] += 1
            for related, label in collision_links:
                if node_types.get(related) != 24:
                    raise ValueError(
                        f"{label}: collision link {related:#x} is not "
                        "a reachable collision node")
            for index, offset in enumerate(switch_offsets):
                if offset and offset not in visited:
                    raise ValueError(f"{name}: switch {index} is not a reachable node")
            if len(visited) > max_nodes:
                max_nodes, max_file = len(visited), name

    if seen_keys != set(metadata):
        raise ValueError(f"model metadata not covered: {sorted(set(metadata) - seen_keys)[:5]}")
    print(f"model wire census: {files} files, {switches} switches, {nodes} nodes")
    print(f"opcodes: {dict(sorted(types.items()))}")
    print(f"largest graph: {max_nodes} nodes in {max_file}")
    print(f"vertex spans: {render_vertices} render, {collision_vertices} collision")
    print(f"rodata relations: {dict(sorted(relation_targets.items()))}")


if __name__ == "__main__":
    try:
        main(Path(sys.argv[1] if len(sys.argv) > 1 else "baserom.u.z64"),
             Path(sys.argv[2]) if len(sys.argv) > 2 else None,
             Path(sys.argv[3]) if len(sys.argv) > 3 else None,
             Path(sys.argv[4]) if len(sys.argv) > 4 else None)
    except (OSError, ValueError, zlib.error) as error:
        raise SystemExit(f"model wire census failed: {error}")
