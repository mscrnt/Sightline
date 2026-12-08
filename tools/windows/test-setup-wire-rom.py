#!/usr/bin/env python3
"""Check the Win64 setup wire reader against a player's USA ROM in memory.

The script writes no extracted game data. Build sl_setup_wire.c as a Win64 DLL
first, then pass that DLL and a compatible ROM to this check.
"""

import argparse
from collections import Counter
import ctypes
import csv
import hashlib
from pathlib import Path
import struct
import sys
import zlib


ROOT = Path(__file__).resolve().parents[2]
ROM_SHA1 = "abe01e4aeb033b6c0836819f549c791b26cfde83"


def wire_uint(data, offset):
    if offset < 0 or offset + 4 > len(data):
        raise ValueError(f"wire word outside setup file at {offset}")
    return int.from_bytes(data[offset:offset + 4], "big")


def wire_int(data, offset):
    value = wire_uint(data, offset)
    return value if value < 0x80000000 else value - 0x100000000


def wire_ids(data, offset):
    if offset < 40 or offset % 4:
        raise ValueError(f"invalid ID list offset {offset}")
    values = []
    while offset + 4 <= len(data):
        value = wire_int(data, offset)
        values.append(value)
        if value == -1:
            return values
        offset += 4
    raise ValueError("unterminated ID list")


def check_ids(host, expected, name):
    if list(host[:len(expected)]) != expected:
        raise ValueError(f"{name}: decoded IDs differ from the file")


class Header(ctypes.Structure):
    _fields_ = [("section_offsets", ctypes.c_uint * 10)]


class Cursor(ctypes.Structure):
    _fields_ = [("data", ctypes.c_void_p),
                ("bytes", ctypes.c_size_t),
                ("offset", ctypes.c_size_t)]


class PropWireRef(ctypes.Structure):
    _fields_ = [("offset", ctypes.c_size_t),
                ("type", ctypes.c_uint),
                ("words", ctypes.c_uint)]


class PropSequence(ctypes.Structure):
    _fields_ = [("records", ctypes.c_void_p),
                ("stride", ctypes.c_size_t), ("count", ctypes.c_size_t)]


class StagePlan(ctypes.Structure):
    _fields_ = [("counts", ctypes.c_size_t * 14),
                ("arena_bytes", ctypes.c_size_t)]


class NativeStage(ctypes.Structure):
    _fields_ = [("plan", StagePlan), ("file", ctypes.c_void_p),
                ("file_bytes", ctypes.c_size_t),
                ("waypoints", ctypes.c_void_p),
                ("waypoint_ids", ctypes.c_void_p),
                ("waygroups", ctypes.c_void_p),
                ("waygroup_ids", ctypes.c_void_p),
                ("paths", ctypes.c_void_p),
                ("path_ids", ctypes.c_void_p),
                ("ailists", ctypes.c_void_p),
                ("pads", ctypes.c_void_p),
                ("boundpads", ctypes.c_void_p),
                ("padnames", ctypes.c_void_p),
                ("boundpadnames", ctypes.c_void_p),
                ("intro", PropSequence),
                ("credits", ctypes.c_void_p),
                ("prop_refs", ctypes.c_void_p),
                ("props", PropSequence)]


class Waypoint(ctypes.Structure):
    _fields_ = [("pad_id", ctypes.c_int),
                ("neighbours", ctypes.POINTER(ctypes.c_int)),
                ("group_num", ctypes.c_int),
                ("dist", ctypes.c_int)]


class Waygroup(ctypes.Structure):
    _fields_ = [("neighbours", ctypes.POINTER(ctypes.c_int)),
                ("waypoints", ctypes.POINTER(ctypes.c_int)),
                ("dist", ctypes.c_int)]


class PathRecord(ctypes.Structure):
    _fields_ = [("waypoints", ctypes.POINTER(ctypes.c_int)),
                ("id", ctypes.c_ubyte),
                ("is_loop", ctypes.c_ubyte),
                ("len", ctypes.c_ushort)]


class AIList(ctypes.Structure):
    _fields_ = [("script", ctypes.c_void_p), ("id", ctypes.c_int)]


class Name(ctypes.Structure):
    _fields_ = [("name", ctypes.c_void_p)]


class Pad(ctypes.Structure):
    _fields_ = [("pos", ctypes.c_float * 3),
                ("up", ctypes.c_float * 3),
                ("look", ctypes.c_float * 3),
                ("plink", ctypes.c_void_p), ("stan", ctypes.c_void_p)]


class BoundPad(ctypes.Structure):
    _fields_ = Pad._fields_ + [("bbox", ctypes.c_float * 6)]


class Object(ctypes.Structure):
    _fields_ = [("extrascale", ctypes.c_ushort),
                ("state", ctypes.c_ubyte), ("type", ctypes.c_ubyte),
                ("obj", ctypes.c_short), ("pad", ctypes.c_short),
                ("flags", ctypes.c_uint), ("flags2", ctypes.c_uint),
                ("prop", ctypes.c_void_p), ("model", ctypes.c_void_p),
                ("mtx", ctypes.c_float * 16),
                ("runtime_pos", ctypes.c_float * 3),
                ("runtime_bitflags", ctypes.c_uint),
                ("collision", ctypes.c_void_p),
                ("projectile", ctypes.c_void_p),
                ("maxdamage", ctypes.c_float), ("damage", ctypes.c_float),
                ("shadecol", ctypes.c_ubyte * 4),
                ("nextcol", ctypes.c_ubyte * 4)]


class Guard(ctypes.Structure):
    _fields_ = [("extrascale", ctypes.c_ushort),
                ("state", ctypes.c_ubyte), ("type", ctypes.c_ubyte),
                ("chrnum", ctypes.c_ushort), ("pad_id", ctypes.c_ushort),
                ("body_id", ctypes.c_ushort), ("ai_list_id", ctypes.c_ushort),
                ("preset", ctypes.c_ushort), ("chrpreset1", ctypes.c_ushort),
                ("health", ctypes.c_ushort),
                ("reaction_time", ctypes.c_ushort),
                ("bitflags", ctypes.c_ushort), ("head_id", ctypes.c_short),
                ("data", ctypes.c_void_p)]


class Weapon(ctypes.Structure):
    _fields_ = [("base", Object), ("weaponnum", ctypes.c_byte),
                ("linked_weapon_type", ctypes.c_byte),
                ("timer", ctypes.c_short), ("dualweapon", ctypes.c_void_p)]


class Door(ctypes.Structure):
    _fields_ = [("base", Object), ("linked_door_offset", ctypes.c_int),
                ("max_frac", ctypes.c_float), ("perim_frac", ctypes.c_float),
                ("accel", ctypes.c_float), ("decel", ctypes.c_float),
                ("max_speed", ctypes.c_float),
                ("door_flags", ctypes.c_ushort), ("door_type", ctypes.c_ushort),
                ("keyflags", ctypes.c_uint),
                ("auto_close_frames", ctypes.c_uint),
                ("door_open_sound", ctypes.c_uint),
                ("frac", ctypes.c_float), ("unkac", ctypes.c_float),
                ("unkb0", ctypes.c_float), ("open_position", ctypes.c_float),
                ("speed", ctypes.c_float), ("openstate", ctypes.c_byte),
                ("unkbd", ctypes.c_byte),
                ("calculated_opacity", ctypes.c_short),
                ("tint_dist", ctypes.c_int), ("cull_dist", ctypes.c_short),
                ("sound_type", ctypes.c_byte),
                ("fade_time60", ctypes.c_byte),
                ("linked_door", ctypes.c_void_p),
                ("unkcc", ctypes.c_void_p),
                ("bbox_model_number", ctypes.c_uint),
                ("bbox", ctypes.c_float * 6),
                ("opened_time", ctypes.c_uint),
                ("portal_number", ctypes.c_int),
                ("open_sound_state", ctypes.c_void_p),
                ("close_sound_state", ctypes.c_void_p),
                ("lastcalc60i", ctypes.c_int)]


class Tag(ctypes.Structure):
    _fields_ = [("extrascale", ctypes.c_ushort),
                ("state", ctypes.c_ubyte), ("type", ctypes.c_ubyte),
                ("id", ctypes.c_ushort), ("offset_to_obj", ctypes.c_short),
                ("next_tag", ctypes.c_void_p),
                ("tagged_object", ctypes.c_void_p)]


class Key(ctypes.Structure):
    _fields_ = [("base", Object), ("keyflags", ctypes.c_uint)]


class AmmoCrate(ctypes.Structure):
    _fields_ = [("base", Object), ("ammo_type", ctypes.c_int)]


class Armour(ctypes.Structure):
    _fields_ = [("base", Object), ("initial_amount", ctypes.c_float),
                ("amount", ctypes.c_float)]


class TintedGlass(ctypes.Structure):
    _fields_ = [("base", Object), ("tint_dist", ctypes.c_int),
                ("cull_dist", ctypes.c_int),
                ("calculated_opacity", ctypes.c_int),
                ("portal_number", ctypes.c_int), ("unk90", ctypes.c_float)]


class MultiAmmoSlot(ctypes.Structure):
    _fields_ = [("modelnum", ctypes.c_ushort),
                ("quantity", ctypes.c_ushort)]


class MultiAmmo(ctypes.Structure):
    _fields_ = [("base", Object), ("slots", MultiAmmoSlot * 13)]


class MonitorFields(ctypes.Structure):
    _fields_ = [("cmdlist", ctypes.c_void_p),
                ("offset", ctypes.c_ushort), ("pause60", ctypes.c_short),
                ("tconfig", ctypes.c_void_p),
                ("params", ctypes.c_float * 21),
                ("colors", ctypes.c_ubyte * 12),
                ("colfrac", ctypes.c_float), ("colinc", ctypes.c_float)]


class MonitorObj(ctypes.Structure):
    _fields_ = [("base", Object), ("monitor", MonitorFields),
                ("owner_offset", ctypes.c_int), ("owner_part", ctypes.c_int),
                ("image_num", ctypes.c_int)]


class MultiMonitor(ctypes.Structure):
    _fields_ = [("base", Object), ("monitors", MonitorFields * 4),
                ("image_nums", ctypes.c_ubyte * 4)]


class WatchText(ctypes.Structure):
    _fields_ = [("extrascale", ctypes.c_ushort),
                ("state", ctypes.c_ubyte), ("type", ctypes.c_ubyte),
                ("menu", ctypes.c_int), ("reserved", ctypes.c_ushort),
                ("text", ctypes.c_ushort), ("next_entry", ctypes.c_void_p)]


class DoorScale(ctypes.Structure):
    _fields_ = [("extrascale", ctypes.c_ushort),
                ("state", ctypes.c_ubyte), ("type", ctypes.c_ubyte),
                ("scale", ctypes.c_int)]


class GuardAttribute(ctypes.Structure):
    _fields_ = [("extrascale", ctypes.c_ushort),
                ("state", ctypes.c_ubyte), ("type", ctypes.c_ubyte),
                ("chrnum", ctypes.c_int), ("unk8", ctypes.c_short),
                ("unk_a", ctypes.c_byte), ("grenade_prob", ctypes.c_byte)]


class Cutscene(ctypes.Structure):
    _fields_ = [("extrascale", ctypes.c_ushort),
                ("state", ctypes.c_ubyte), ("type", ctypes.c_ubyte),
                ("pos", ctypes.c_float * 3), ("theta", ctypes.c_float),
                ("verta", ctypes.c_float), ("pad", ctypes.c_int)]


class ObjectiveStart(ctypes.Structure):
    _fields_ = [("extrascale", ctypes.c_ushort),
                ("state", ctypes.c_ubyte), ("type", ctypes.c_ubyte),
                ("menu", ctypes.c_int),
                ("reserved", ctypes.c_ushort), ("text", ctypes.c_ushort),
                ("unk_c", ctypes.c_ushort), ("unk_e", ctypes.c_ubyte),
                ("difficulty", ctypes.c_byte)]


class ObjectiveValue(ctypes.Structure):
    _fields_ = [("extrascale", ctypes.c_ushort),
                ("state", ctypes.c_ubyte), ("type", ctypes.c_ubyte),
                ("value", ctypes.c_int)]


class ObjectiveCriteria(ctypes.Structure):
    _fields_ = [("extrascale", ctypes.c_ushort),
                ("state", ctypes.c_ubyte), ("type", ctypes.c_ubyte),
                ("value", ctypes.c_int),
                ("flag", ctypes.c_int), ("next", ctypes.c_void_p)]


class ObjectiveDeposit(ctypes.Structure):
    _fields_ = [("extrascale", ctypes.c_ushort),
                ("state", ctypes.c_ubyte), ("type", ctypes.c_ubyte),
                ("weaponnum", ctypes.c_int),
                ("padid", ctypes.c_int), ("flag", ctypes.c_int),
                ("next", ctypes.c_void_p)]


class LinkIndex(ctypes.Union):
    _fields_ = [("ptr", ctypes.c_void_p), ("index", ctypes.c_int)]


class Link(ctypes.Structure):
    _fields_ = [("extrascale", ctypes.c_ushort),
                ("state", ctypes.c_ubyte), ("type", ctypes.c_ubyte),
                ("first", LinkIndex), ("second", LinkIndex),
                ("next", ctypes.c_void_p)]


class SafeLink(ctypes.Structure):
    _fields_ = [("extrascale", ctypes.c_ushort),
                ("state", ctypes.c_ubyte), ("type", ctypes.c_ubyte),
                ("item", LinkIndex), ("safe", LinkIndex),
                ("door", LinkIndex), ("next", ctypes.c_void_p)]


class Rename(ctypes.Structure):
    _fields_ = [("extrascale", ctypes.c_ushort),
                ("state", ctypes.c_ubyte), ("type", ctypes.c_ubyte),
                ("tag_id", ctypes.c_int), ("texts", ctypes.c_int * 7),
                ("renamed_object", ctypes.c_void_p)]


class CCTV(ctypes.Structure):
    _fields_ = [("base", Object), ("lookpad", ctypes.c_int),
                ("matrix", ctypes.c_float * 16),
                ("c4", ctypes.c_float), ("c8", ctypes.c_float),
                ("cc", ctypes.c_float), ("d0", ctypes.c_float),
                ("d4", ctypes.c_int), ("d8", ctypes.c_float),
                ("dc", ctypes.c_float), ("timer", ctypes.c_int),
                ("convert_to_f32", ctypes.c_int), ("e8", ctypes.c_float),
                ("ec", ctypes.c_int), ("f0", ctypes.c_int),
                ("f4", ctypes.c_int), ("f8", ctypes.c_int)]


class Autogun(ctypes.Structure):
    _fields_ = [("base", Object), ("pad_id", ctypes.c_int),
                ("angles", ctypes.c_float * 10),
                ("unk_ac", ctypes.c_int),
                ("unk_b0", ctypes.c_float), ("unk_b4", ctypes.c_float),
                ("unk_b8", ctypes.c_int), ("unk_bc", ctypes.c_int),
                ("unk_c0", ctypes.c_int), ("sound_c4", ctypes.c_void_p),
                ("sound_c8", ctypes.c_void_p), ("beam", ctypes.c_void_p),
                ("is_active", ctypes.c_int), ("unk_d4", ctypes.c_float)]


class Vehicle(ctypes.Structure):
    _fields_ = [("base", Object), ("ailist", ctypes.c_void_p),
                ("ai_offset", ctypes.c_ushort), ("ai_return_list", ctypes.c_short),
                ("motion", ctypes.c_float * 7), ("path", ctypes.c_void_p),
                ("next_step", ctypes.c_int), ("sound", ctypes.c_void_p)]


class Aircraft(ctypes.Structure):
    _fields_ = [("base", Object), ("ailist", ctypes.c_void_p),
                ("ai_offset", ctypes.c_ushort), ("ai_return_list", ctypes.c_short),
                ("motion", ctypes.c_float * 8), ("next_step", ctypes.c_int),
                ("path", ctypes.c_void_p), ("sound", ctypes.c_void_p)]


class Tank(ctypes.Structure):
    # collision is the runtime edge count (src/bondtypes.h TankRecord), so
    # rect follows it by 4 bytes on every build.
    _fields_ = [("base", Object), ("collision", ctypes.c_int),
                ("rect", ctypes.c_float * 8), ("unknown", ctypes.c_int * 8),
                ("is_firing", ctypes.c_int), ("turret_vertical", ctypes.c_float),
                ("turret_orientation", ctypes.c_float), ("unk_d0", ctypes.c_float),
                ("stan_y", ctypes.c_float), ("ammo", ctypes.c_int),
                ("tank_orientation", ctypes.c_float)]


def check_monitor_fields(host, data, pos, name):
    if (host.cmdlist or host.tconfig or
            host.offset != int.from_bytes(data[pos + 4:pos + 6], "big") or
            host.pause60 != struct.unpack_from(">h", data, pos + 6)[0] or
            bytes(host.colors) != data[pos + 0x60:pos + 0x6c]):
        raise ValueError(f"{name}: monitor fields differ at {pos}")
    expected = b"".join(data[p:p + 4][::-1]
                        for p in range(pos + 0x0c, pos + 0x60, 4))
    actual = ctypes.string_at(ctypes.addressof(host) + MonitorFields.params.offset, 84)
    if actual != expected:
        raise ValueError(f"{name}: monitor float fields differ at {pos}")
    expected_end = (data[pos + 0x6c:pos + 0x70][::-1] +
                    data[pos + 0x70:pos + 0x74][::-1])
    actual_end = ctypes.string_at(ctypes.addressof(host) + MonitorFields.colfrac.offset,
                                  8)
    if actual_end != expected_end:
        raise ValueError(f"{name}: monitor colour timing differs at {pos}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--rom", type=Path, required=True)
    parser.add_argument("--dll", type=Path, required=True)
    args = parser.parse_args()

    rom = args.rom.read_bytes()
    if hashlib.sha1(rom).hexdigest() != ROM_SHA1:
        parser.error("ROM does not match the supported GoldenEye USA image")

    lib = ctypes.CDLL(str(args.dll.resolve()))
    lib.sl_setup_wire_header.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                          ctypes.POINTER(Header)]
    lib.sl_setup_wire_header.restype = ctypes.c_int
    lib.sl_setup_wire_next.argtypes = [ctypes.POINTER(Cursor),
                                      ctypes.POINTER(ctypes.c_void_p),
                                      ctypes.POINTER(ctypes.c_uint),
                                      ctypes.POINTER(ctypes.c_uint)]
    lib.sl_setup_wire_next.restype = ctypes.c_int
    lib.sl_setup_wire_section_span.argtypes = [ctypes.POINTER(Header),
                                               ctypes.c_size_t, ctypes.c_uint,
                                               ctypes.POINTER(ctypes.c_size_t),
                                               ctypes.POINTER(ctypes.c_size_t)]
    lib.sl_setup_wire_section_span.restype = ctypes.c_int
    lib.sl_setup_prop_wire_refs.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                             ctypes.POINTER(Header),
                                             ctypes.POINTER(PropWireRef),
                                             ctypes.c_size_t,
                                             ctypes.POINTER(ctypes.c_size_t)]
    lib.sl_setup_prop_wire_refs.restype = ctypes.c_int
    lib.sl_setup_prop_sequence_bind.argtypes = [ctypes.POINTER(PropSequence),
                                                 ctypes.c_void_p, ctypes.c_size_t,
                                                 ctypes.c_size_t]
    lib.sl_setup_prop_sequence_bind.restype = ctypes.c_int
    lib.sl_setup_prop_native_stride.argtypes = []
    lib.sl_setup_prop_native_stride.restype = ctypes.c_size_t
    lib.sl_setup_prop_sequence_decode_known.argtypes = [
        ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(PropWireRef),
        ctypes.c_size_t, ctypes.POINTER(PropSequence)]
    lib.sl_setup_prop_sequence_decode_known.restype = ctypes.c_int
    lib.sl_setup_waypoints_measure.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                               ctypes.POINTER(Header),
                                               ctypes.POINTER(ctypes.c_size_t),
                                               ctypes.POINTER(ctypes.c_size_t)]
    lib.sl_setup_waypoints_measure.restype = ctypes.c_int
    lib.sl_setup_waypoints_decode.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                              ctypes.POINTER(Header),
                                              ctypes.POINTER(Waypoint),
                                              ctypes.c_size_t,
                                              ctypes.POINTER(ctypes.c_int),
                                              ctypes.c_size_t]
    lib.sl_setup_waypoints_decode.restype = ctypes.c_int
    for prefix, host_type in (("waygroups", Waygroup), ("paths", PathRecord)):
        measure = getattr(lib, f"sl_setup_{prefix}_measure")
        measure.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                            ctypes.POINTER(Header),
                            ctypes.POINTER(ctypes.c_size_t),
                            ctypes.POINTER(ctypes.c_size_t)]
        measure.restype = ctypes.c_int
        decode = getattr(lib, f"sl_setup_{prefix}_decode")
        decode.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                           ctypes.POINTER(Header), ctypes.POINTER(host_type),
                           ctypes.c_size_t, ctypes.POINTER(ctypes.c_int),
                           ctypes.c_size_t]
        decode.restype = ctypes.c_int
    lib.sl_setup_ai_lists_measure.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                              ctypes.POINTER(Header),
                                              ctypes.POINTER(ctypes.c_size_t)]
    lib.sl_setup_ai_lists_measure.restype = ctypes.c_int
    lib.sl_setup_ai_lists_decode.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                             ctypes.POINTER(Header),
                                             ctypes.POINTER(AIList), ctypes.c_size_t]
    lib.sl_setup_ai_lists_decode.restype = ctypes.c_int
    lib.sl_setup_names_measure.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                           ctypes.POINTER(Header), ctypes.c_uint,
                                           ctypes.POINTER(ctypes.c_size_t)]
    lib.sl_setup_names_measure.restype = ctypes.c_int
    lib.sl_setup_names_decode.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                          ctypes.POINTER(Header), ctypes.c_uint,
                                          ctypes.POINTER(Name), ctypes.c_size_t]
    lib.sl_setup_names_decode.restype = ctypes.c_int
    lib.sl_setup_intro_measure.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                           ctypes.POINTER(Header),
                                           ctypes.POINTER(ctypes.c_size_t),
                                           ctypes.POINTER(ctypes.c_size_t)]
    lib.sl_setup_intro_measure.restype = ctypes.c_int
    lib.sl_setup_intro_cursor.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                          ctypes.POINTER(Header),
                                          ctypes.POINTER(Cursor)]
    lib.sl_setup_intro_cursor.restype = ctypes.c_int
    lib.sl_setup_intro_next.argtypes = [ctypes.POINTER(Cursor),
                                        ctypes.POINTER(ctypes.c_void_p),
                                        ctypes.POINTER(ctypes.c_uint),
                                        ctypes.POINTER(ctypes.c_uint)]
    lib.sl_setup_intro_next.restype = ctypes.c_int
    lib.sl_setup_intro_native_stride.argtypes = []
    lib.sl_setup_intro_native_stride.restype = ctypes.c_size_t
    lib.sl_setup_intro_sequence_decode.argtypes = [
        ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(Header),
        ctypes.POINTER(PropSequence), ctypes.c_void_p,
        ctypes.c_size_t, ctypes.c_size_t]
    lib.sl_setup_intro_sequence_decode.restype = ctypes.c_int
    lib.sl_setup_native_stage_plan.argtypes = [
        ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(StagePlan)]
    lib.sl_setup_native_stage_plan.restype = ctypes.c_int
    lib.sl_setup_native_stage_decode.argtypes = [
        ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p,
        ctypes.c_size_t, ctypes.POINTER(NativeStage)]
    lib.sl_setup_native_stage_decode.restype = ctypes.c_int
    lib.sl_setup_object_common_decode.argtypes = [ctypes.c_void_p,
                                                   ctypes.c_size_t,
                                                   ctypes.POINTER(Object)]
    lib.sl_setup_object_common_decode.restype = ctypes.c_int
    lib.sl_setup_guard_decode.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                          ctypes.POINTER(Guard)]
    lib.sl_setup_guard_decode.restype = ctypes.c_int
    lib.sl_setup_weapon_decode.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                           ctypes.POINTER(Weapon)]
    lib.sl_setup_weapon_decode.restype = ctypes.c_int
    lib.sl_setup_door_decode.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                         ctypes.POINTER(Door)]
    lib.sl_setup_door_decode.restype = ctypes.c_int
    lib.sl_setup_tag_decode.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                        ctypes.POINTER(Tag)]
    lib.sl_setup_tag_decode.restype = ctypes.c_int
    for symbol, host_type in (("sl_setup_key_decode", Key),
                              ("sl_setup_ammo_crate_decode", AmmoCrate),
                              ("sl_setup_armour_decode", Armour),
                              ("sl_setup_tinted_glass_decode", TintedGlass),
                              ("sl_setup_multi_ammo_decode", MultiAmmo),
                              ("sl_setup_monitor_decode", MonitorObj),
                              ("sl_setup_multi_monitor_decode", MultiMonitor),
                              ("sl_setup_watch_text_decode", WatchText),
                              ("sl_setup_door_scale_decode", DoorScale),
                              ("sl_setup_guard_attribute_decode", GuardAttribute),
                              ("sl_setup_cutscene_decode", Cutscene),
                              ("sl_setup_objective_start_decode", ObjectiveStart),
                              ("sl_setup_objective_value_decode", ObjectiveValue),
                              ("sl_setup_objective_criteria_decode", ObjectiveCriteria),
                              ("sl_setup_objective_deposit_decode", ObjectiveDeposit),
                              ("sl_setup_link_decode", Link),
                              ("sl_setup_safe_link_decode", SafeLink),
                              ("sl_setup_rename_decode", Rename),
                              ("sl_setup_cctv_decode", CCTV),
                              ("sl_setup_autogun_decode", Autogun),
                              ("sl_setup_vehicle_decode", Vehicle),
                              ("sl_setup_aircraft_decode", Aircraft),
                              ("sl_setup_tank_decode", Tank)):
        decode = getattr(lib, symbol)
        decode.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                           ctypes.POINTER(host_type)]
        decode.restype = ctypes.c_int
    lib.sl_setup_pads_measure.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                          ctypes.POINTER(Header), ctypes.c_uint,
                                          ctypes.POINTER(ctypes.c_size_t)]
    lib.sl_setup_pads_measure.restype = ctypes.c_int
    for symbol, host_type in (("sl_setup_pads_decode", Pad),
                              ("sl_setup_boundpads_decode", BoundPad)):
        decode = getattr(lib, symbol)
        decode.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                           ctypes.POINTER(Header), ctypes.POINTER(host_type),
                           ctypes.c_size_t]
        decode.restype = ctypes.c_int

    files = records = 0
    waypoint_records = waypoint_ids = 0
    group_records = group_ids = path_records = path_ids = 0
    ai_records = name_records = bound_name_records = 0
    pad_records = bound_pad_records = 0
    intro_records = intro_words = 0
    largest_stage_arena = 0
    object_records = 0
    guard_records = 0
    weapon_records = 0
    door_records = 0
    tag_records = 0
    key_records = crate_records = armour_records = 0
    tinted_records = 0
    multi_ammo_records = 0
    monitor_records = multi_monitor_records = 0
    watch_text_records = 0
    prop_type_counts = Counter()
    with (ROOT / "scripts/filelist.u.csv").open(newline="", encoding="utf-8") as stream:
        for row in csv.reader(stream):
            if len(row) < 3 or "/setup/" not in row[2] or not row[2].endswith(".bin"):
                continue
            name = row[2]
            start, length = int(row[0]), int(row[1])
            if start < 0 or length < 2 or start + length > len(rom):
                raise ValueError(f"{name}: file list is outside the ROM")
            compressed = rom[start:start + length]
            if compressed[:2] != b"\x11\x72":
                raise ValueError(f"{name}: expected a 1172 compressed setup")
            inflater = zlib.decompressobj(-15)
            data = inflater.decompress(compressed[2:]) + inflater.flush()
            if not inflater.eof:
                raise ValueError(f"{name}: truncated 1172 stream")
            buffer = ctypes.create_string_buffer(data)
            header = Header()
            if lib.sl_setup_wire_header(buffer, len(data), ctypes.byref(header)) != 0:
                raise ValueError(f"{name}: invalid setup header")

            for section in range(10):
                section_start = ctypes.c_size_t()
                section_end = ctypes.c_size_t()
                if lib.sl_setup_wire_section_span(ctypes.byref(header), len(data),
                                                  section,
                                                  ctypes.byref(section_start),
                                                  ctypes.byref(section_end)) < 0:
                    raise ValueError(f"{name}: invalid section {section}")

            prop_start = ctypes.c_size_t()
            prop_end = ctypes.c_size_t()
            present = lib.sl_setup_wire_section_span(ctypes.byref(header),
                                                     len(data), 3,
                                                     ctypes.byref(prop_start),
                                                     ctypes.byref(prop_end))
            if present < 0:
                raise ValueError(f"{name}: invalid prop section")
            if present:
                prop_count = ctypes.c_size_t()
                if lib.sl_setup_prop_wire_refs(buffer, len(data),
                                               ctypes.byref(header), None, 0,
                                               ctypes.byref(prop_count)) != 0:
                    raise ValueError(f"{name}: invalid prop map")
                prop_refs = (PropWireRef * prop_count.value)()
                if lib.sl_setup_prop_wire_refs(buffer, len(data),
                                               ctypes.byref(header), prop_refs,
                                               prop_count.value,
                                               ctypes.byref(prop_count)) != 0:
                    raise ValueError(f"{name}: prop map fill failed")
                host_stride = lib.sl_setup_prop_native_stride()
                if host_stride < max(ctypes.sizeof(t) for t in
                                     (Object, Door, MultiMonitor, CCTV, Autogun,
                                      Vehicle, Aircraft, Tank, Rename, SafeLink,
                                      ObjectiveDeposit)) or host_stride % 8:
                    raise ValueError("native prop stride is too small or unaligned")
                host_storage = ctypes.create_string_buffer(prop_count.value * host_stride)
                host_sequence = PropSequence()
                if lib.sl_setup_prop_sequence_bind(ctypes.byref(host_sequence),
                                                    host_storage, host_stride,
                                                    prop_count.value) != 0:
                    raise ValueError(f"{name}: native prop slot bind failed")
                if lib.sl_setup_prop_sequence_decode_known(
                        buffer, len(data), prop_refs, prop_count.value,
                        ctypes.byref(host_sequence)) != 0:
                    raise ValueError(f"{name}: full native prop decode failed")
                for slot_index, ref in enumerate(prop_refs):
                    if host_storage[slot_index * host_stride + 3][0] != ref.type:
                        raise ValueError(f"{name}: native prop type differs at {slot_index}: "
                                         f"wire {ref.type}, host "
                                         f"{host_storage[slot_index * host_stride + 3][0]}")
                cursor = Cursor(ctypes.addressof(buffer), prop_end.value,
                                prop_start.value)
                prop_index = 0
                while True:
                    offset = cursor.offset
                    record = ctypes.c_void_p()
                    kind = ctypes.c_uint()
                    words = ctypes.c_uint()
                    result = lib.sl_setup_wire_next(ctypes.byref(cursor),
                                                    ctypes.byref(record),
                                                    ctypes.byref(kind),
                                                    ctypes.byref(words))
                    if result < 0:
                        raise ValueError(f"{name}: invalid prop at byte {cursor.offset}")
                    ref = prop_refs[prop_index]
                    if (ref.offset != offset or
                            ref.type != (kind.value if result else 0x30) or
                            ref.words != (words.value if result else 1)):
                        raise ValueError(f"{name}: prop map differs at index {prop_index}")
                    prop_index += 1
                    if result == 0:
                        if cursor.offset != prop_end.value or prop_index != prop_count.value:
                            raise ValueError(f"{name}: data after prop terminator")
                        break
                    if kind.value in (3, 5, 12, 17, 36, 42, 43):
                        object_data = Object()
                        pos = cursor.offset - words.value * 4
                        if lib.sl_setup_object_common_decode(record,
                                                               words.value * 4,
                                                               ctypes.byref(object_data)) != 0:
                            raise ValueError(f"{name}: object decode failed at {pos}")
                        expected = data[pos:pos + 0x80]
                        if (object_data.extrascale != int.from_bytes(expected[:2], "big") or
                                object_data.state != expected[2] or
                                object_data.type != expected[3] or
                                object_data.obj != struct.unpack_from(">h", expected, 4)[0] or
                                object_data.pad != struct.unpack_from(">h", expected, 6)[0] or
                                object_data.flags != wire_uint(expected, 8) or
                                object_data.flags2 != wire_uint(expected, 12) or
                                bytes(object_data.shadecol) != expected[0x78:0x7c] or
                                bytes(object_data.nextcol) != expected[0x7c:0x80] or
                                object_data.prop or object_data.model or
                                object_data.collision or object_data.projectile):
                            raise ValueError(f"{name}: object fields differ at {pos}")
                        if (ctypes.string_at(ctypes.addressof(object_data) + Object.maxdamage.offset, 8) !=
                                expected[0x70:0x74][::-1] + expected[0x74:0x78][::-1]):
                            raise ValueError(f"{name}: object damage fields differ at {pos}")
                        object_records += 1
                    if kind.value == 9:
                        guard = Guard()
                        pos = cursor.offset - words.value * 4
                        if lib.sl_setup_guard_decode(record, words.value * 4,
                                                      ctypes.byref(guard)) != 0:
                            raise ValueError(f"{name}: guard decode failed at {pos}")
                        expected = data[pos:pos + 28]
                        fields = (guard.chrnum, guard.pad_id, guard.body_id,
                                  guard.ai_list_id, guard.preset, guard.chrpreset1,
                                  guard.health, guard.reaction_time,
                                  guard.bitflags, guard.head_id)
                        source = struct.unpack_from(">9Hh", expected, 4)
                        if (guard.extrascale != int.from_bytes(expected[:2], "big") or
                                guard.state != expected[2] or guard.type != 9 or
                                fields != source or guard.data):
                            raise ValueError(f"{name}: guard fields differ at {pos}")
                        guard_records += 1
                    if kind.value == 8:
                        weapon = Weapon()
                        pos = cursor.offset - words.value * 4
                        if lib.sl_setup_weapon_decode(record, words.value * 4,
                                                       ctypes.byref(weapon)) != 0:
                            raise ValueError(f"{name}: weapon decode failed at {pos}")
                        expected = data[pos:pos + 0x88]
                        if (weapon.base.type != 8 or
                                weapon.weaponnum != struct.unpack_from(">b", expected, 0x80)[0] or
                                weapon.linked_weapon_type != struct.unpack_from(">b", expected, 0x81)[0] or
                                weapon.timer != struct.unpack_from(">h", expected, 0x82)[0] or
                                weapon.dualweapon):
                            raise ValueError(f"{name}: weapon fields differ at {pos}")
                        weapon_records += 1
                    if kind.value == 1:
                        door = Door()
                        pos = cursor.offset - words.value * 4
                        if lib.sl_setup_door_decode(record, words.value * 4,
                                                     ctypes.byref(door)) != 0:
                            raise ValueError(f"{name}: door decode failed at {pos}")
                        expected = data[pos:pos + 0x100]
                        for field, offset in (("linked_door_offset", 0x80),
                                              ("tint_dist", 0xc0),
                                              ("portal_number", 0xf0),
                                              ("lastcalc60i", 0xfc)):
                            if getattr(door, field) != struct.unpack_from(">i", expected, offset)[0]:
                                raise ValueError(f"{name}: door {field} differs at {pos}")
                        for field, offset in (("door_flags", 0x98),
                                              ("door_type", 0x9a)):
                            if getattr(door, field) != struct.unpack_from(">H", expected, offset)[0]:
                                raise ValueError(f"{name}: door {field} differs at {pos}")
                        for field, offset in (("max_frac", 0x84),
                                              ("perim_frac", 0x88),
                                              ("accel", 0x8c), ("decel", 0x90),
                                              ("max_speed", 0x94), ("frac", 0xa8),
                                              ("unkac", 0xac), ("unkb0", 0xb0),
                                              ("open_position", 0xb4),
                                              ("speed", 0xb8)):
                            actual = ctypes.string_at(ctypes.addressof(door) +
                                                      getattr(Door, field).offset, 4)
                            if actual != expected[offset:offset + 4][::-1]:
                                raise ValueError(f"{name}: door {field} differs at {pos}")
                        if (door.door_open_sound != wire_uint(expected, 0xa4) or
                                door.keyflags != wire_uint(expected, 0x9c) or
                                door.bbox_model_number != wire_uint(expected, 0xd0) or
                                door.linked_door or door.unkcc or
                                door.open_sound_state or door.close_sound_state):
                            raise ValueError(f"{name}: door links differ at {pos}")
                        actual_box = ctypes.string_at(ctypes.addressof(door) +
                                                       Door.bbox.offset, 24)
                        expected_box = b"".join(expected[p:p + 4][::-1]
                                                 for p in range(0xd4, 0xec, 4))
                        if actual_box != expected_box:
                            raise ValueError(f"{name}: door bbox differs at {pos}")
                        door_records += 1
                    if kind.value == 22:
                        tag = Tag()
                        pos = cursor.offset - words.value * 4
                        if lib.sl_setup_tag_decode(record, words.value * 4,
                                                    ctypes.byref(tag)) != 0:
                            raise ValueError(f"{name}: tag decode failed at {pos}")
                        expected = data[pos:pos + 16]
                        if (tag.type != 22 or
                                tag.id != struct.unpack_from(">H", expected, 4)[0] or
                                tag.offset_to_obj != struct.unpack_from(">h", expected, 6)[0] or
                                tag.next_tag or tag.tagged_object):
                            raise ValueError(f"{name}: tag fields differ at {pos}")
                        tag_records += 1
                    if kind.value in (4, 7, 21):
                        host_type, symbol = {4: (Key, "sl_setup_key_decode"),
                                             7: (AmmoCrate, "sl_setup_ammo_crate_decode"),
                                             21: (Armour, "sl_setup_armour_decode")}[kind.value]
                        host = host_type()
                        pos = cursor.offset - words.value * 4
                        if getattr(lib, symbol)(record, words.value * 4,
                                                ctypes.byref(host)) != 0:
                            raise ValueError(f"{name}: type {kind.value} decode failed at {pos}")
                        if host.base.type != kind.value:
                            raise ValueError(f"{name}: type {kind.value} differs at {pos}")
                        if kind.value == 4:
                            if host.keyflags != wire_uint(data, pos + 0x80):
                                raise ValueError(f"{name}: key flags differ at {pos}")
                            key_records += 1
                        elif kind.value == 7:
                            if host.ammo_type != wire_int(data, pos + 0x80):
                                raise ValueError(f"{name}: ammo type differs at {pos}")
                            crate_records += 1
                        else:
                            actual = ctypes.string_at(ctypes.addressof(host) +
                                                      Armour.initial_amount.offset, 8)
                            expected = (data[pos + 0x80:pos + 0x84][::-1] +
                                        data[pos + 0x84:pos + 0x88][::-1])
                            if actual != expected:
                                raise ValueError(f"{name}: armour floats differ at {pos}")
                            armour_records += 1
                    if kind.value == 47:
                        glass = TintedGlass()
                        pos = cursor.offset - words.value * 4
                        if lib.sl_setup_tinted_glass_decode(record, words.value * 4,
                                                             ctypes.byref(glass)) != 0:
                            raise ValueError(f"{name}: tinted glass decode failed at {pos}")
                        if (glass.base.type != 47 or
                                (glass.tint_dist, glass.cull_dist,
                                 glass.calculated_opacity, glass.portal_number) !=
                                struct.unpack_from(">iiii", data, pos + 0x80) or
                                ctypes.string_at(ctypes.addressof(glass) +
                                                 TintedGlass.unk90.offset, 4) !=
                                data[pos + 0x90:pos + 0x94][::-1]):
                            raise ValueError(f"{name}: tinted glass fields differ at {pos}")
                        tinted_records += 1
                    if kind.value == 20:
                        box = MultiAmmo()
                        pos = cursor.offset - words.value * 4
                        if lib.sl_setup_multi_ammo_decode(record, words.value * 4,
                                                           ctypes.byref(box)) != 0:
                            raise ValueError(f"{name}: multi ammo decode failed at {pos}")
                        if box.base.type != 20:
                            raise ValueError(f"{name}: multi ammo type differs at {pos}")
                        for slot_index, slot in enumerate(box.slots):
                            if (slot.modelnum, slot.quantity) != struct.unpack_from(
                                    ">HH", data, pos + 0x80 + slot_index * 4):
                                raise ValueError(f"{name}: ammo slot differs at {pos}")
                        multi_ammo_records += 1
                    if kind.value == 10:
                        host = MonitorObj()
                        pos = cursor.offset - words.value * 4
                        if lib.sl_setup_monitor_decode(record, words.value * 4,
                                                        ctypes.byref(host)) != 0:
                            raise ValueError(f"{name}: monitor decode failed at {pos}")
                        if (host.base.type != 10 or
                                (host.owner_offset, host.owner_part, host.image_num) !=
                                struct.unpack_from(">iii", data, pos + 0xf4)):
                            raise ValueError(f"{name}: monitor owner differs at {pos}")
                        check_monitor_fields(host.monitor, data, pos + 0x80, name)
                        monitor_records += 1
                    if kind.value == 11:
                        host = MultiMonitor()
                        pos = cursor.offset - words.value * 4
                        if lib.sl_setup_multi_monitor_decode(record, words.value * 4,
                                                              ctypes.byref(host)) != 0:
                            raise ValueError(f"{name}: multi monitor decode failed at {pos}")
                        if (host.base.type != 11 or bytes(host.image_nums) !=
                                data[pos + 0x250:pos + 0x254]):
                            raise ValueError(f"{name}: multi monitor images differ at {pos}")
                        for monitor_index, monitor in enumerate(host.monitors):
                            check_monitor_fields(monitor, data,
                                                 pos + 0x80 + monitor_index * 0x74,
                                                 name)
                        multi_monitor_records += 1
                    if kind.value == 35:
                        host = WatchText()
                        pos = cursor.offset - words.value * 4
                        if lib.sl_setup_watch_text_decode(record, words.value * 4,
                                                           ctypes.byref(host)) != 0:
                            raise ValueError(f"{name}: watch text decode failed at {pos}")
                        if (host.type != 35 or host.menu != wire_int(data, pos + 4) or
                                host.reserved != int.from_bytes(data[pos + 8:pos + 10], "big") or
                                host.text != int.from_bytes(data[pos + 10:pos + 12], "big") or
                                host.next_entry):
                            raise ValueError(f"{name}: watch text differs at {pos}")
                        watch_text_records += 1
                    if kind.value in (2, 18, 46):
                        host_type, symbol = {
                            2: (DoorScale, "sl_setup_door_scale_decode"),
                            18: (GuardAttribute, "sl_setup_guard_attribute_decode"),
                            46: (Cutscene, "sl_setup_cutscene_decode"),
                        }[kind.value]
                        host = host_type()
                        pos = cursor.offset - words.value * 4
                        if getattr(lib, symbol)(record, words.value * 4,
                                                ctypes.byref(host)) != 0:
                            raise ValueError(f"{name}: type {kind.value} decode failed at {pos}")
                        if host.type != kind.value:
                            raise ValueError(f"{name}: type {kind.value} differs at {pos}")
                        if kind.value == 2 and host.scale != wire_int(data, pos + 4):
                            raise ValueError(f"{name}: door scale differs at {pos}")
                        if kind.value == 18 and (
                            host.chrnum != wire_int(data, pos + 4) or
                            (host.unk8, host.unk_a, host.grenade_prob) !=
                            struct.unpack_from(">hbb", data, pos + 8)
                        ):
                            raise ValueError(f"{name}: guard attribute differs at {pos}")
                        if kind.value == 46:
                            for field, offset in (("pos", 4), ("theta", 16),
                                                  ("verta", 20)):
                                actual = ctypes.string_at(
                                    ctypes.addressof(host) +
                                    getattr(Cutscene, field).offset,
                                    12 if field == "pos" else 4)
                                expected = b"".join(
                                    data[p:p + 4][::-1]
                                    for p in range(pos + offset,
                                                   pos + offset + len(actual), 4))
                                if actual != expected:
                                    raise ValueError(f"{name}: cutscene {field} differs at {pos}")
                            if host.pad != wire_int(data, pos + 24):
                                raise ValueError(f"{name}: cutscene pad differs at {pos}")
                    if kind.value == 23:
                        host = ObjectiveStart()
                        pos = cursor.offset - words.value * 4
                        if lib.sl_setup_objective_start_decode(record, words.value * 4,
                                                                ctypes.byref(host)) != 0:
                            raise ValueError(f"{name}: objective start decode failed at {pos}")
                        if (host.extrascale != int.from_bytes(data[pos:pos + 2], "big") or
                                host.state != data[pos + 2] or host.type != 23 or
                                host.menu != wire_int(data, pos + 4) or
                                (host.reserved, host.text, host.unk_c,
                                 host.unk_e, host.difficulty) !=
                                (*struct.unpack_from(">HHH", data, pos + 8),
                                 data[pos + 14],
                                 struct.unpack_from(">b", data, pos + 15)[0])):
                            raise ValueError(f"{name}: objective start differs at {pos}")
                    if kind.value in (25, 26, 27, 28, 29):
                        host = ObjectiveValue()
                        pos = cursor.offset - words.value * 4
                        if lib.sl_setup_objective_value_decode(record, words.value * 4,
                                                                ctypes.byref(host)) != 0:
                            raise ValueError(f"{name}: objective value decode failed at {pos}")
                        if host.type != kind.value or host.value != wire_int(data, pos + 4):
                            raise ValueError(f"{name}: objective value differs at {pos}")
                    if kind.value in (30, 32):
                        host = ObjectiveCriteria()
                        pos = cursor.offset - words.value * 4
                        if lib.sl_setup_objective_criteria_decode(record, words.value * 4,
                                                                   ctypes.byref(host)) != 0:
                            raise ValueError(f"{name}: objective criteria decode failed at {pos}")
                        if (host.extrascale != int.from_bytes(data[pos:pos + 2], "big") or
                                host.state != data[pos + 2] or host.type != kind.value or
                                host.value != wire_int(data, pos + 4) or
                                host.flag != wire_int(data, pos + 8) or host.next):
                            raise ValueError(f"{name}: objective criteria differs at {pos}")
                    if kind.value == 33:
                        host = ObjectiveDeposit()
                        pos = cursor.offset - words.value * 4
                        if lib.sl_setup_objective_deposit_decode(record, words.value * 4,
                                                                  ctypes.byref(host)) != 0:
                            raise ValueError(f"{name}: objective deposit decode failed at {pos}")
                        if (host.extrascale != int.from_bytes(data[pos:pos + 2], "big") or
                                host.state != data[pos + 2] or host.type != 33 or
                                (host.weaponnum, host.padid, host.flag) !=
                                struct.unpack_from(">iii", data, pos + 4) or host.next):
                            raise ValueError(f"{name}: objective deposit differs at {pos}")
                    if kind.value in (14, 19, 38):
                        host = Link()
                        pos = cursor.offset - words.value * 4
                        if lib.sl_setup_link_decode(record, words.value * 4,
                                                     ctypes.byref(host)) != 0:
                            raise ValueError(f"{name}: link decode failed at {pos}")
                        if (host.type != kind.value or
                                host.first.index != wire_int(data, pos + 4) or
                                host.second.index != wire_int(data, pos + 8) or
                                host.next):
                            raise ValueError(f"{name}: link fields differ at {pos}")
                    if kind.value == 44:
                        host = SafeLink()
                        pos = cursor.offset - words.value * 4
                        if lib.sl_setup_safe_link_decode(record, words.value * 4,
                                                          ctypes.byref(host)) != 0:
                            raise ValueError(f"{name}: safe link decode failed at {pos}")
                        if (host.type != 44 or
                                (host.item.index, host.safe.index, host.door.index) !=
                                struct.unpack_from(">iii", data, pos + 4) or host.next):
                            raise ValueError(f"{name}: safe link differs at {pos}")
                    if kind.value == 37:
                        host = Rename()
                        pos = cursor.offset - words.value * 4
                        if lib.sl_setup_rename_decode(record, words.value * 4,
                                                       ctypes.byref(host)) != 0:
                            raise ValueError(f"{name}: rename decode failed at {pos}")
                        if (host.type != 37 or host.tag_id != wire_int(data, pos + 4) or
                                list(host.texts) != list(struct.unpack_from(">iiiiiii", data,
                                                                           pos + 8)) or
                                host.renamed_object):
                            raise ValueError(f"{name}: rename fields differ at {pos}")
                    if kind.value == 6:
                        host = CCTV()
                        pos = cursor.offset - words.value * 4
                        if lib.sl_setup_cctv_decode(record, words.value * 4,
                                                     ctypes.byref(host)) != 0:
                            raise ValueError(f"{name}: CCTV decode failed at {pos}")
                        if (host.base.type != 6 or
                                host.lookpad != wire_int(data, pos + 0x80) or
                                any(getattr(host, f) for f in ("ec", "f0", "f4", "f8"))):
                            raise ValueError(f"{name}: CCTV fields differ at {pos}")
                        actual = ctypes.string_at(ctypes.addressof(host) + CCTV.matrix.offset, 64)
                        expected = b"".join(data[p:p + 4][::-1]
                                            for p in range(pos + 0x84, pos + 0xc4, 4))
                        if actual != expected:
                            raise ValueError(f"{name}: CCTV matrix differs at {pos}")
                    if kind.value == 13:
                        host = Autogun()
                        pos = cursor.offset - words.value * 4
                        if lib.sl_setup_autogun_decode(record, words.value * 4,
                                                        ctypes.byref(host)) != 0:
                            raise ValueError(f"{name}: autogun decode failed at {pos}")
                        if (host.base.type != 13 or
                                host.pad_id != wire_int(data, pos + 0x80) or
                                host.is_active != wire_int(data, pos + 0xd0) or
                                host.sound_c4 or host.sound_c8 or host.beam):
                            raise ValueError(f"{name}: autogun fields differ at {pos}")
                        actual = ctypes.string_at(ctypes.addressof(host) + Autogun.angles.offset,
                                                  40)
                        expected = b"".join(data[p:p + 4][::-1]
                                            for p in range(pos + 0x84, pos + 0xac, 4))
                        if actual != expected:
                            raise ValueError(f"{name}: autogun angles differ at {pos}")
                    if kind.value in (39, 40):
                        host_type, symbol = ((Vehicle, "sl_setup_vehicle_decode")
                                             if kind.value == 39 else
                                             (Aircraft, "sl_setup_aircraft_decode"))
                        host = host_type()
                        pos = cursor.offset - words.value * 4
                        if getattr(lib, symbol)(record, words.value * 4,
                                                ctypes.byref(host)) != 0:
                            raise ValueError(f"{name}: vehicle decode failed at {pos}")
                        if (host.base.type != kind.value or
                                host.ailist != wire_uint(data, pos + 0x80) or
                                (host.ai_offset, host.ai_return_list) !=
                                struct.unpack_from(">Hh", data, pos + 0x84) or
                                host.next_step != wire_int(data, pos + 0xa8) or
                                host.path or host.sound):
                            raise ValueError(f"{name}: vehicle fields differ at {pos}")
                        actual = ctypes.string_at(ctypes.addressof(host) +
                                                  host_type.motion.offset,
                                                  28 if kind.value == 39 else 32)
                        expected = b"".join(data[p:p + 4][::-1]
                                            for p in range(pos + 0x88,
                                                           pos + 0x88 + len(actual), 4))
                        if actual != expected:
                            raise ValueError(f"{name}: vehicle motion differs at {pos}")
                    if kind.value == 45:
                        host = Tank()
                        pos = cursor.offset - words.value * 4
                        if lib.sl_setup_tank_decode(record, words.value * 4,
                                                     ctypes.byref(host)) != 0:
                            raise ValueError(f"{name}: tank decode failed at {pos}")
                        if (host.base.type != 45 or host.collision or
                                list(host.unknown) != list(struct.unpack_from(">iiiiiiii",
                                                                            data, pos + 0xa4)) or
                                host.is_firing != wire_int(data, pos + 0xc4) or
                                host.ammo != wire_int(data, pos + 0xd8)):
                            raise ValueError(f"{name}: tank fields differ at {pos}")
                        actual = ctypes.string_at(ctypes.addressof(host) + Tank.rect.offset,
                                                  32)
                        expected = b"".join(data[p:p + 4][::-1]
                                            for p in range(pos + 0x84, pos + 0xa4, 4))
                        if actual != expected:
                            raise ValueError(f"{name}: tank rect differs at {pos}")
                    records += 1
                    prop_type_counts[kind.value] += 1

            count = ctypes.c_size_t()
            id_count = ctypes.c_size_t()
            if lib.sl_setup_waypoints_measure(buffer, len(data),
                                               ctypes.byref(header),
                                               ctypes.byref(count),
                                               ctypes.byref(id_count)) != 0:
                raise ValueError(f"{name}: invalid waypoint section")
            host_waypoints = (Waypoint * count.value)()
            host_ids = (ctypes.c_int * id_count.value)()
            if lib.sl_setup_waypoints_decode(buffer, len(data),
                                              ctypes.byref(header),
                                              host_waypoints, count.value,
                                              host_ids, id_count.value) != 0:
                raise ValueError(f"{name}: waypoint decode failed")
            if count.value and host_waypoints[-1].pad_id != -1:
                raise ValueError(f"{name}: missing host waypoint terminator")
            for index in range(max(count.value - 1, 0)):
                pos = header.section_offsets[0] + index * 16
                host = host_waypoints[index]
                if (host.pad_id != wire_int(data, pos) or
                        host.group_num != wire_int(data, pos + 8) or
                        host.dist != wire_int(data, pos + 12)):
                    raise ValueError(f"{name}: waypoint {index} fields differ")
                check_ids(host.neighbours, wire_ids(data, wire_uint(data, pos + 4)),
                          f"{name}: waypoint {index}")
            waypoint_records += count.value
            waypoint_ids += id_count.value

            for prefix, host_type in (("waygroups", Waygroup), ("paths", PathRecord)):
                count = ctypes.c_size_t()
                id_count = ctypes.c_size_t()
                measure = getattr(lib, f"sl_setup_{prefix}_measure")
                decode = getattr(lib, f"sl_setup_{prefix}_decode")
                if measure(buffer, len(data), ctypes.byref(header),
                           ctypes.byref(count), ctypes.byref(id_count)) != 0:
                    raise ValueError(f"{name}: invalid {prefix} section")
                host_records = (host_type * count.value)()
                host_ids = (ctypes.c_int * id_count.value)()
                if decode(buffer, len(data), ctypes.byref(header),
                          host_records, count.value, host_ids, id_count.value) != 0:
                    raise ValueError(f"{name}: {prefix} decode failed")
                if count.value:
                    terminal = host_records[-1]
                    if prefix == "waygroups" and (terminal.neighbours or terminal.waypoints):
                        raise ValueError(f"{name}: missing host waygroup terminator")
                    if prefix == "paths" and terminal.waypoints:
                        raise ValueError(f"{name}: missing host path terminator")
                for index in range(max(count.value - 1, 0)):
                    if prefix == "waygroups":
                        pos = header.section_offsets[1] + index * 12
                        host = host_records[index]
                        if host.dist != wire_int(data, pos + 8):
                            raise ValueError(f"{name}: waygroup {index} distance differs")
                        check_ids(host.neighbours, wire_ids(data, wire_uint(data, pos)),
                                  f"{name}: waygroup {index} neighbours")
                        check_ids(host.waypoints, wire_ids(data, wire_uint(data, pos + 4)),
                                  f"{name}: waygroup {index} waypoints")
                    else:
                        pos = header.section_offsets[4] + index * 8
                        host = host_records[index]
                        if (host.id != data[pos + 4] or
                                host.is_loop != data[pos + 5] or
                                host.len != int.from_bytes(data[pos + 6:pos + 8], "big")):
                            raise ValueError(f"{name}: path {index} fields differ")
                        check_ids(host.waypoints, wire_ids(data, wire_uint(data, pos)),
                                  f"{name}: path {index}")
                if prefix == "waygroups":
                    group_records += count.value
                    group_ids += id_count.value
                else:
                    path_records += count.value
                    path_ids += id_count.value

            count = ctypes.c_size_t()
            if lib.sl_setup_ai_lists_measure(buffer, len(data),
                                              ctypes.byref(header),
                                              ctypes.byref(count)) != 0:
                raise ValueError(f"{name}: invalid AI directory")
            host_ai = (AIList * count.value)()
            if lib.sl_setup_ai_lists_decode(buffer, len(data),
                                             ctypes.byref(header), host_ai,
                                             count.value) != 0:
                raise ValueError(f"{name}: AI directory decode failed")
            for index in range(max(count.value - 1, 0)):
                pos = header.section_offsets[5] + index * 8
                if (host_ai[index].script != ctypes.addressof(buffer) + wire_uint(data, pos) or
                        host_ai[index].id != wire_int(data, pos + 4)):
                    raise ValueError(f"{name}: AI directory entry {index} differs")
            if count.value and host_ai[-1].script:
                raise ValueError(f"{name}: missing host AI terminator")
            ai_records += count.value

            for section in (8, 9):
                count = ctypes.c_size_t()
                if lib.sl_setup_names_measure(buffer, len(data),
                                               ctypes.byref(header), section,
                                               ctypes.byref(count)) != 0:
                    raise ValueError(f"{name}: invalid name directory {section}")
                host_names = (Name * count.value)()
                if lib.sl_setup_names_decode(buffer, len(data),
                                              ctypes.byref(header), section,
                                              host_names, count.value) != 0:
                    raise ValueError(f"{name}: name directory {section} decode failed")
                for index in range(max(count.value - 1, 0)):
                    pos = header.section_offsets[section] + index * 4
                    offset = wire_uint(data, pos)
                    expected = data[offset:data.index(0, offset)]
                    if (host_names[index].name != ctypes.addressof(buffer) + offset or
                            ctypes.string_at(host_names[index].name) != expected):
                        raise ValueError(f"{name}: name entry {section}:{index} differs")
                if count.value and host_names[-1].name:
                    raise ValueError(f"{name}: missing name terminator {section}")
                if section == 8:
                    name_records += count.value
                else:
                    bound_name_records += count.value

            for section, stride, host_type, decode in (
                    (6, 44, Pad, lib.sl_setup_pads_decode),
                    (7, 68, BoundPad, lib.sl_setup_boundpads_decode)):
                count = ctypes.c_size_t()
                if lib.sl_setup_pads_measure(buffer, len(data),
                                              ctypes.byref(header), section,
                                              ctypes.byref(count)) != 0:
                    raise ValueError(f"{name}: invalid pad section {section}")
                host_pads = (host_type * count.value)()
                if decode(buffer, len(data), ctypes.byref(header), host_pads,
                          count.value) != 0:
                    raise ValueError(f"{name}: pad decode {section} failed")
                if count.value and host_pads[-1].plink:
                    raise ValueError(f"{name}: missing pad terminator {section}")
                for index in range(max(count.value - 1, 0)):
                    pos = header.section_offsets[section] + index * stride
                    item = host_pads[index]
                    for field, offset in (("pos", 0), ("up", 12), ("look", 24)):
                        expected = struct.unpack_from(">3f", data, pos + offset)
                        if tuple(getattr(item, field)) != expected:
                            raise ValueError(f"{name}: pad {section}:{index} {field} differs")
                    offset = wire_uint(data, pos + 36)
                    expected_name = data[offset:data.index(0, offset)]
                    if (item.plink != ctypes.addressof(buffer) + offset or
                            ctypes.string_at(item.plink) != expected_name or item.stan):
                        raise ValueError(f"{name}: pad {section}:{index} links differ")
                    if section == 7 and tuple(item.bbox) != struct.unpack_from(">6f", data, pos + 44):
                        raise ValueError(f"{name}: bound pad {index} bbox differs")
                if section == 6:
                    pad_records += count.value
                else:
                    bound_pad_records += count.value

            count = ctypes.c_size_t()
            words_count = ctypes.c_size_t()
            if lib.sl_setup_intro_measure(buffer, len(data),
                                           ctypes.byref(header),
                                           ctypes.byref(count),
                                           ctypes.byref(words_count)) != 0:
                raise ValueError(f"{name}: invalid intro section")
            intro_cursor = Cursor()
            if lib.sl_setup_intro_cursor(buffer, len(data),
                                          ctypes.byref(header),
                                          ctypes.byref(intro_cursor)) != 1:
                raise ValueError(f"{name}: intro cursor failed")
            expected_words = {0: 3, 1: 4, 2: 4, 3: 8, 4: 2,
                              5: 2, 6: 10, 7: 3, 8: 2, 9: 1}
            n = w = 0
            intro_positions = []
            while True:
                record = ctypes.c_void_p()
                kind = ctypes.c_uint()
                length = ctypes.c_uint()
                pos = intro_cursor.offset
                result = lib.sl_setup_intro_next(ctypes.byref(intro_cursor),
                                                  ctypes.byref(record),
                                                  ctypes.byref(kind),
                                                  ctypes.byref(length))
                if result < 0 or kind.value != wire_uint(data, pos) or \
                        length.value != expected_words[kind.value] or \
                        record.value != ctypes.addressof(buffer) + pos:
                    raise ValueError(f"{name}: intro command at {pos} differs")
                intro_positions.append((pos, kind.value, length.value))
                n += 1
                w += length.value
                if result == 0:
                    break
            if (n, w) != (count.value, words_count.value):
                raise ValueError(f"{name}: intro measure differs from cursor")
            intro_stride = lib.sl_setup_intro_native_stride()
            intro_arena = (ctypes.c_ubyte * (count.value * intro_stride))()
            intro_sequence = PropSequence()
            if lib.sl_setup_intro_sequence_decode(
                    buffer, len(data), ctypes.byref(header),
                    ctypes.byref(intro_sequence), intro_arena,
                    intro_stride, count.value) != 0 or \
                    intro_sequence.count != count.value:
                raise ValueError(f"{name}: native intro decode failed")
            for i, (pos, kind, length) in enumerate(intro_positions):
                slot = bytes(intro_arena[i * intro_stride:(i + 1) * intro_stride])
                if kind == 6:
                    for j in range(7):
                        got = int.from_bytes(slot[j * 4:j * 4 + 4],
                                             "little", signed=True)
                        if got != wire_int(data, pos + j * 4):
                            raise ValueError(f"{name}: camera word {j} differs")
                    if (int.from_bytes(slot[32:34], "little") !=
                            int.from_bytes(data[pos + 28:pos + 30], "big") or
                        int.from_bytes(slot[34:36], "little") !=
                            int.from_bytes(data[pos + 30:pos + 32], "big") or
                        int.from_bytes(slot[40:44], "little", signed=True) !=
                            wire_int(data, pos + 32) or any(slot[48:56])):
                        raise ValueError(f"{name}: native camera pointer/labels differ")
                else:
                    for j in range(length):
                        got = int.from_bytes(slot[j * 4:j * 4 + 4],
                                             "little", signed=True)
                        if got != wire_int(data, pos + j * 4):
                            raise ValueError(f"{name}: intro word {j} differs")
            stage_plan = StagePlan()
            if lib.sl_setup_native_stage_plan(buffer, len(data),
                                               ctypes.byref(stage_plan)) != 0:
                raise ValueError(f"{name}: native stage plan failed")
            largest_stage_arena = max(largest_stage_arena,
                                      stage_plan.arena_bytes)
            stage_arena = ctypes.create_string_buffer(stage_plan.arena_bytes)
            stage = NativeStage()
            if lib.sl_setup_native_stage_decode(
                    buffer, len(data), stage_arena, stage_plan.arena_bytes,
                    ctypes.byref(stage)) != 0 or \
                    stage.plan.arena_bytes != stage_plan.arena_bytes or \
                    list(stage.plan.counts) != list(stage_plan.counts) or \
                    stage.file != ctypes.addressof(buffer) or \
                    stage.file_bytes != len(data) or \
                    stage.intro.count != count.value or \
                    stage.props.count != (prop_count.value if present else 0) or \
                    buffer.raw[:len(data)] != data:
                raise ValueError(f"{name}: native stage decode differs")
            arena_start = ctypes.addressof(stage_arena)
            arena_end = arena_start + stage_plan.arena_bytes
            stage_sections = [stage.waypoints, stage.waypoint_ids,
                              stage.waygroups, stage.waygroup_ids,
                              stage.paths, stage.path_ids, stage.ailists,
                              stage.pads, stage.boundpads, stage.padnames,
                              stage.boundpadnames, stage.intro.records,
                              stage.credits, stage.prop_refs,
                              stage.props.records]
            for pointer in stage_sections:
                if pointer is not None and not arena_start <= pointer < arena_end:
                    raise ValueError(f"{name}: native stage pointer outside arena")
            intro_records += n
            intro_words += w
            files += 1

    if (files, records, waypoint_records, waypoint_ids,
            group_records, group_ids, path_records, path_ids,
            ai_records, name_records, bound_name_records,
            pad_records, bound_pad_records, intro_records, object_records,
            guard_records, weapon_records, door_records, tag_records,
            key_records, crate_records, armour_records, tinted_records,
            multi_ammo_records, monitor_records, multi_monitor_records,
            watch_text_records) != (
            34, 6367, 2936, 11262, 375, 4332, 126, 876, 695, 861, 108,
            7053, 2862, 613, 2052, 665, 1039, 564, 398, 26, 48, 76, 192,
            234, 230, 55, 105):
        raise ValueError("setup census changed: "
                         f"{files} files, {records} props, "
                         f"{waypoint_records} waypoints, {waypoint_ids} IDs, "
                         f"{group_records} groups, {group_ids} IDs, "
                         f"{path_records} paths, {path_ids} IDs, "
                         f"{ai_records} AI lists, {name_records} names, "
                         f"{bound_name_records} bound names, "
                         f"{pad_records} pads, {bound_pad_records} bound pads, "
                         f"{intro_records} intro commands, "
                         f"{object_records} common objects, "
                         f"{guard_records} guards, {weapon_records} weapons, "
                         f"{door_records} doors, {tag_records} tags, "
                         f"{key_records} keys, {crate_records} ammo crates, "
                         f"{armour_records} armour, {tinted_records} tinted glass, "
                         f"{multi_ammo_records} ammo boxes, "
                         f"{monitor_records} monitors, {multi_monitor_records} multi monitors, "
                         f"{watch_text_records} watch text entries")
    if (prop_type_counts[2], prop_type_counts[18], prop_type_counts[46]) != (
            3, 98, 31):
        raise ValueError("setup census changed: door scale, guard attribute or cutscene count")
    objective_counts = (80, 80, 92, 47, 46, 16, 1, 2, 5, 4, 1)
    if tuple(prop_type_counts[t] for t in range(23, 35) if t != 31) != objective_counts:
        raise ValueError("setup census changed: objective record count")
    if tuple(prop_type_counts[t] for t in (14, 19, 37, 38, 44)) != (
            2, 10, 59, 27, 6):
        raise ValueError("setup census changed: link or rename record count")
    if (prop_type_counts[6], prop_type_counts[13]) != (15, 41):
        raise ValueError("setup census changed: CCTV or autogun count")
    if (prop_type_counts[39], prop_type_counts[40], prop_type_counts[45]) != (
            9, 6, 2):
        raise ValueError("setup census changed: vehicle, aircraft or tank count")
    print("setup wire ROM census: 34 files, 6367 props, "
          "2936 waypoints, 375 groups, 126 paths, 695 AI entries, "
          "969 name entries, 7053 pads, 2862 bound pads, "
          f"{intro_records} intro commands ({intro_words} words), "
          f"max native stage arena {largest_stage_arena} bytes, "
          f"{object_records} common objects, {guard_records} guards, "
          f"{weapon_records} weapons, {door_records} doors, "
          f"{tag_records} tags, {key_records} keys, "
          f"{crate_records} ammo crates, {armour_records} armour, "
          f"{tinted_records} tinted glass, {multi_ammo_records} ammo boxes, "
          f"{monitor_records} monitors, {multi_monitor_records} multi monitors, "
          f"{watch_text_records} watch text entries, "
          "decoded or bounded")
    print("remaining prop kinds: " + ", ".join(
        f"{kind:02x}={count}" for kind, count in sorted(prop_type_counts.items())
        if kind not in (1, 3, 4, 5, 7, 8, 9, 10, 11, 12, 17, 20, 21, 22,
                        2, 6, 13, 14, 18, 19, 23, 24, 25, 26, 27, 28,
                        29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 42,
                        39, 40, 43, 44, 45, 46, 47)))


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, zlib.error) as error:
        print(f"setup wire ROM census: {error}", file=sys.stderr)
        sys.exit(1)
