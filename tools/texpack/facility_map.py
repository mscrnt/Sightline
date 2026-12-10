"""Generate and check the engine-neutral Facility texture map.

WHAT THIS IS FOR. Which rooms of a stage draw which cartridge texture ids, and
what each id's logical size is, is a property of the GAME DATA. It survives any
renderer, so it is written out as data a later reader can use without this
tooling, without Unreal, and without a decode of its own.

SCOPE, STATED BECAUSE IT IS NOT THE WHOLE STAGE. The 70-id set this file calls
``primary_opaque_ids`` is the stage's PRIMARY, OPAQUE background texture ids:
the ones drawn by the rooms' opaque display lists. The stage also draws
SECONDARY, TRANSPARENT geometry -- glass, grates and similar -- in a second
list per room, and those ids are recorded separately as
``secondary_transparent_ids``. Neither set is a complete all-material texture
map of the level: props, characters, weapons, the HUD and the sky are drawn
from their own data and are not background rooms at all.

WHAT IT CONTAINS AND WHAT IT MUST NOT. The mapping section records only what
the source data and the accepted replacement tables say. It carries no pixels,
no ROM bytes, no geometry, no vertex data, no absolute path, and nothing about
this machine: no installed-pack payload, no texture-dump presence. Those are
local state, true today and false after an uninstall, and a file meant to
outlive the experiment cannot record them as if they were facts about the game.
Collected-art evidence, when asked for, goes in a separate ``evidence``
section that the checker never regenerates.

LABEL DEFINITIONS (machine-independent, and a deliberate change from the
earlier inventory, which also required the replacement to be INSTALLED):

* ``direct``   - the id is in the set's mapping table, the entry is not marked
                 ``sample`` (resampled out of a re-UV'd remaster item, so not a
                 drop-in), and the entry's declared N64 size equals the image
                 table's logical size for that id.
* ``fallback`` - the id is in the table, but it is resampled or its declared
                 size disagrees with the image table, so a drop-in binding on
                 the cartridge texture coordinates is not established.
* ``absent``   - the id is not in the table at all.

AUTHORITIES. Room composition and texture ids come from the two production
background decoders, read in place and read only, and their triangles are
compared one for one. Logical sizes come from the notes' per-id image table,
``images text and font/imageTypes.txt``, which is the authority for an id's
width and height (gedocs topic ``textures``); images.def carries compressed
sizes and hit types, not dimensions, so it cannot answer this. Replacement
identity comes from ``tools/texpack/mapping/xbla-accepted.json`` and
``community.json``, consumed read-only and never second-guessed. The style of
this file follows those two: ``version``/``schema_version`` first, an
``about`` string, one space of indent, hex ids as four lowercase digits, and
``n64``-style ``[w, h]`` pairs.

EXIT CODES. 0 everything asked for was checked and passed. 1 a check failed.
2 the inputs cannot be used at all, so nothing was checked. 3 every check that
could run passed, but something could NOT be verified and is reported as
UNVERIFIED -- with no ROM, the ROM-derived provenance cannot be re-decoded and
the mapping cannot be compared against a fresh generation. 3 is not a pass.

PORTABILITY. Inputs are named relative to a checkout given by ``--root``, the
only non-checkout input is the notes tree, and nothing outside the checkout is
read. The script imports no module from the repository it happens to live in,
so it runs unchanged from either tree and produces identical bytes.
"""

import argparse
import hashlib
import json
import os
import pathlib
import re
import subprocess
import sys

SCHEMA_VERSION = 1

#: Files whose presence identifies a usable checkout.
MARKERS = (
    "tools/texpack/uvcarry.py",
    "tools/worldasset/gameshade.py",
    "tools/texpack/mapping/xbla-accepted.json",
    "tools/texpack/mapping/community.json",
    "src/game/bg.c",
)

#: The per-id image table inside the notes, relative to the notes root.
IMAGE_TABLE = "images text and font/imageTypes.txt"

#: Where the notes sit relative to a checkout, matching gedocs.py's fallback.
DOCS_RELATIVE = ("..", "goldeneye_docs", "notes", "GE Documentation")

#: The public identity of the supported ROM, as docs/xbla-setup.md states it.
#: Recorded as an identity, never as content: no ROM byte appears in the file.
ROM_SHA1 = "abe01e4aeb033b6c0836819f549c791b26cfde83"
ROM_BYTES = 12582912

MAPPING_FILES = ("xbla-accepted.json", "community.json")
SETS = ("xbla", "community")

ABSOLUTE = re.compile(r"(^[A-Za-z]:[\\/])|(^\\\\)|(^/)")


class MapError(Exception):
    """A source that cannot be used, or a check that failed, with the reason."""


# ------------------------------------------------------------------ inputs --

def find_root(explicit=None):
    candidates = []
    if explicit:
        candidates.append(pathlib.Path(explicit).expanduser())
    else:
        env = os.environ.get("SL_SIGHTLINE_ROOT")
        if env:
            candidates.append(pathlib.Path(env))
        candidates.append(pathlib.Path(__file__).resolve().parents[2] / "sightline")
        candidates.append(pathlib.Path.cwd())
    reasons = []
    for candidate in candidates:
        missing = [m for m in MARKERS if not (candidate / m).is_file()]
        if not missing:
            return candidate.resolve()
        reasons.append("%s is missing %s" % (candidate, ", ".join(missing[:2])))
    raise MapError("no Sightline checkout found: %s" % "; ".join(reasons))


def find_docs(root, explicit=None):
    candidates = []
    if explicit:
        candidates.append(pathlib.Path(explicit))
    env = os.environ.get("GEDOCS_DOCS_ROOT")
    if env:
        candidates.append(pathlib.Path(env))
    candidates.append(root.joinpath(*DOCS_RELATIVE))
    for candidate in candidates:
        if (candidate / IMAGE_TABLE).is_file():
            return candidate.resolve()
    raise MapError("no notes tree carrying %s" % IMAGE_TABLE)


def load_decoders(root):
    """The production decoders, imported in place, writing no bytecode."""
    sys.dont_write_bytecode = True
    os.environ["PYTHONDONTWRITEBYTECODE"] = "1"
    for relative in ("tools/texpack", "tools/worldasset"):
        path = str(root / relative)
        if path not in sys.path:
            sys.path.insert(0, path)
    try:
        import uvcarry
        import gameshade
    except Exception as exc:                        # pragma: no cover - setup
        raise MapError("cannot import the decoders from %s: %s" % (root, exc))
    return uvcarry, gameshade


def digest(path):
    sha = hashlib.sha256()
    with open(path, "rb") as handle:
        for block in iter(lambda: handle.read(1 << 20), b""):
            sha.update(block)
    return sha.hexdigest()


def image_table(docs):
    """{id: (width, height)} from the notes' per-id image table.

    Lines read ``<id> (<address>) <description> [W<hex> H<hex>] ...``; the
    bracketed pair is the entry's logical size, in hexadecimal.
    """
    table = {}
    with open(docs / IMAGE_TABLE, "r", encoding="utf-8", errors="replace") as handle:
        for line in handle:
            line = line.strip()
            if len(line) < 5 or line[4] not in " \t":
                continue
            try:
                ident = int(line[:4], 16)
            except ValueError:
                continue
            start = line.find("[W")
            end = line.find("]", start) if start >= 0 else -1
            if start < 0 or end < 0:
                continue
            body = line[start + 2:end].split("H")
            if len(body) != 2:
                continue
            try:
                table[ident] = (int(body[0].strip(), 16),
                                int(body[1].strip(), 16))
            except ValueError:
                continue
    if not table:
        raise MapError("the image table parsed to nothing")
    return table


def load_mapping(root, name):
    """{id: entry} of one replacement table, read only and not reinterpreted."""
    with open(root / "tools" / "texpack" / "mapping" / name, "r",
              encoding="utf-8") as handle:
        data = json.load(handle)
    entries = {}
    for entry in data.get("entries", ()):
        ident = int(entry["id"], 16)
        n64 = entry.get("n64") or [0, 0]
        entries[ident] = {
            "n64": (int(n64[0]), int(n64[1])),
            "sample": "sample" in entry,
            "bleed": "bleed" in entry,
            "level": "level" in entry,
        }
    return entries


# ------------------------------------------------------------- composition --

def stage_rooms(uvcarry, gameshade, blob):
    """Per-room texture ids, from both decoders compared one triangle at a time.

    The decoders are independent readers of the same background: uvcarry walks
    the point table and the tile state, gameshade walks the display lists for
    the list kind. They visit rooms and lists in the same order once the
    untextured triangles gameshade keeps are dropped, so a disagreement on any
    id is a decode error rather than a difference of opinion, and refuses the
    run instead of being averaged away.
    """
    rooms = uvcarry.read_bg(blob)
    walked = [t for t in gameshade.read_bg_walk(blob) if t[3] is not None]
    by_room = {}
    for tri in walked:
        by_room.setdefault(tri[0], []).append(tri)

    out = {}
    compared = 0
    mismatches = []
    # Every record the source room table carries gets an entry, including one
    # with no geometry at all: the stage's room count is a property of the
    # table, not of which rooms happen to have triangles, and a room silently
    # absent from the output would make the count depend on the decode.
    for room in rooms:
        out[room["room"]] = {"primary": 0, "transparent": 0, "ids": {},
                             "transparent_ids": {}, "status": "no_geometry"}
    for room in rooms:
        number = room["room"]
        mine = room["tris"]
        theirs = by_room.get(number, [])
        if len(mine) != len(theirs):
            mismatches.append("room %d: %d triangles against %d"
                              % (number, len(mine), len(theirs)))
            continue
        record = out[number]
        record["status"] = "decoded" if mine else "no_geometry"
        for index, (tri, other) in enumerate(zip(mine, theirs)):
            _room, kind, _mode, tex, _pos, _col, _st, _env = other
            compared += 1
            if tri["tex"] != tex:
                mismatches.append("room %d triangle %d: id %04x against %04x"
                                  % (number, index, tri["tex"], tex))
                continue
            # The second list is the transparent pass. Its ids come out of the
            # same walk at no extra cost, so they are recorded rather than
            # left for a later pass to rediscover.
            if kind == "primary":
                record["primary"] += 1
                record["ids"][tex] = record["ids"].get(tex, 0) + 1
            else:
                record["transparent"] += 1
                record["transparent_ids"][tex] = \
                    record["transparent_ids"].get(tex, 0) + 1
    return out, compared, mismatches


def label(ident, mapping, logical):
    """One set's honest label for one id, from the table and the size alone."""
    entry = mapping.get(ident)
    if entry is None:
        return "absent", "not in the mapping table"
    if entry["sample"]:
        return "fallback", "resampled, not a drop-in"
    if logical is None:
        return "fallback", "no image-table entry for the id"
    if entry["n64"] != tuple(logical):
        return "fallback", ("declared %dx%d, image table %dx%d"
                            % (entry["n64"][0], entry["n64"][1],
                               logical[0], logical[1]))
    return "direct", ""


def id_records(id_rooms, id_tris, sizes, mappings, triangle_key):
    """One id dictionary: where it is drawn, its size, and each set's label.

    Only presence and the label are kept per id. The replacement tables
    themselves are referenced by path and hash and never copied in, so there is
    one authority for a mapping and the checker can recompute every label from
    it.
    """
    out = {}
    for ident in sorted(id_rooms):
        logical = sizes.get(ident)
        entry = {
            "rooms": id_rooms[ident],
            triangle_key: id_tris[ident],
            "n64": list(logical) if logical else None,
        }
        for name in SETS:
            verdict, reason = label(ident, mappings[name], logical)
            entry[name] = verdict
            if reason:
                entry["%s_reason" % name] = reason
        out["%04x" % ident] = entry
    return out


def class_counts(prefix, id_rooms, id_out, mappings):
    counts = {}
    for name in SETS:
        counts["%s%s_mapped" % (prefix, name)] = sum(
            1 for i in id_rooms if i in mappings[name])
        for verdict in ("direct", "fallback", "absent"):
            counts["%s%s_%s" % (prefix, name, verdict)] = sum(
                1 for v in id_out.values() if v[name] == verdict)
    counts["%seither_mapped" % prefix] = sum(
        1 for i in id_rooms
        if i in mappings["xbla"] or i in mappings["community"])
    counts["%sboth_mapped" % prefix] = sum(
        1 for i in id_rooms
        if i in mappings["xbla"] and i in mappings["community"])
    counts["%sneither_mapped" % prefix] = \
        len(id_out) - counts["%seither_mapped" % prefix]
    counts["%swithout_image_table_entry" % prefix] = sum(
        1 for v in id_out.values() if v["n64"] is None)
    return counts


def build_mapping(root, stage, level_id, background, bg_sha, rooms, sizes,
                  mappings):
    """The mapping section: source composition plus table-derived labels."""
    room_out = {}
    primary_rooms, primary_tris = {}, {}
    transparent_rooms, transparent_tris = {}, {}
    for number in sorted(rooms):
        record = rooms[number]
        opaque = sorted(record["ids"])
        clear = sorted(record["transparent_ids"])
        room_out["%d" % number] = {
            "status": record["status"],
            "primary_opaque_triangles": record["primary"],
            "secondary_transparent_triangles": record["transparent"],
            "primary_opaque_ids": ["%04x" % i for i in opaque],
            "secondary_transparent_ids": ["%04x" % i for i in clear],
        }
        for ident in opaque:
            primary_rooms.setdefault(ident, []).append(number)
            primary_tris[ident] = primary_tris.get(ident, 0) + record["ids"][ident]
        for ident in clear:
            transparent_rooms.setdefault(ident, []).append(number)
            transparent_tris[ident] = transparent_tris.get(ident, 0) \
                + record["transparent_ids"][ident]

    primary_out = id_records(primary_rooms, primary_tris, sizes, mappings,
                             "primary_opaque_triangles")
    transparent_out = id_records(transparent_rooms, transparent_tris, sizes,
                                 mappings, "secondary_transparent_triangles")

    counts = {"rooms": len(room_out),
              "primary_opaque_ids": len(primary_out),
              "secondary_transparent_ids": len(transparent_out),
              "ids_in_either_class": len(set(primary_out) | set(transparent_out)),
              "classes_overlap": len(set(primary_out) & set(transparent_out))}
    counts.update(class_counts("", primary_rooms, primary_out, mappings))
    counts.update(class_counts("transparent_", transparent_rooms,
                               transparent_out, mappings))

    return {
        "stage": stage,
        "level_id": level_id,
        "scope": "primary/opaque Facility background texture IDs, with the "
                 "stage's secondary/transparent background ids recorded "
                 "separately; not an all-material texture map of the level",
        "background": background,
        "background_sha256": bg_sha,
        "tables": [
            {"path": "tools/texpack/mapping/%s" % name,
             "sha256": digest(root / "tools" / "texpack" / "mapping" / name)}
            for name in MAPPING_FILES],
        "counts": counts,
        "rooms": room_out,
        "primary_opaque_ids": primary_out,
        "secondary_transparent_ids": transparent_out,
    }


def provenance(root, docs, commit, checkout_sources, rom_derived):
    """Two kinds of input, kept apart because they are verified differently.

    A checkout source is a file in the tree and is hashed from the filesystem.
    A ROM-derived asset is NOT a file in the tree: it is produced by the
    production reader from the user's own ROM, so what is recorded is the
    logical asset name, the digest of the decoded bytes, how they were
    obtained, and the ROM's public identity. Requiring the first kind's
    existence test of the second would make the map reject itself.
    """
    return {
        "production_commit": commit,
        "rom": {"sha1": ROM_SHA1, "bytes": ROM_BYTES,
                "about": "the supported ROM's public identity, from "
                         "docs/xbla-setup.md; no ROM byte is recorded here"},
        "notes": [{"path": IMAGE_TABLE, "sha256": digest(docs / IMAGE_TABLE)}],
        "checkout_sources": checkout_sources,
        "rom_derived": rom_derived,
    }


def head_commit(root):
    """The checkout's HEAD, read with git's optional locks disabled."""
    env = dict(os.environ)
    env["GIT_OPTIONAL_LOCKS"] = "0"
    try:
        done = subprocess.run(["git", "-C", str(root), "rev-parse", "HEAD"],
                              capture_output=True, text=True, env=env,
                              check=False)
    except OSError:
        return "unknown"
    return done.stdout.strip() if done.returncode == 0 else "unknown"


def serialize(document):
    """One canonical form: sorted keys, one space of indent, LF, ASCII."""
    return (json.dumps(document, indent=1, sort_keys=True,
                       ensure_ascii=True) + "\n").encode("ascii")


def absolute_paths(node, path="$"):
    """Every string in the document that looks like an absolute path."""
    found = []
    if isinstance(node, dict):
        for key, value in node.items():
            found += absolute_paths(value, "%s.%s" % (path, key))
    elif isinstance(node, list):
        for index, value in enumerate(node):
            found += absolute_paths(value, "%s[%d]" % (path, index))
    elif isinstance(node, str) and ABSOLUTE.search(node):
        found.append("%s=%s" % (path, node))
    return found


# -------------------------------------------------------------- generation --

def generate(root, docs, stage, rom, evidence_dir=None):
    uvcarry, gameshade = load_decoders(root)
    sizes = image_table(docs)
    mappings = {"xbla": load_mapping(root, "xbla-accepted.json"),
                "community": load_mapping(root, "community.json")}

    level_id, relative = uvcarry.stage_of(str(root), stage)
    blob = uvcarry.rom_file(str(rom), relative, str(root))
    bg_sha = hashlib.sha256(blob).hexdigest()
    rooms, compared, mismatches = stage_rooms(uvcarry, gameshade, blob)
    if mismatches:
        raise MapError("the two decoders disagree: %s" % "; ".join(mismatches[:3]))

    sources = [{"path": "assets/images.def",
                "sha256": digest(root / "assets" / "images.def"),
                "about": "compressed sizes and hit types; carries no dimensions"}]
    for name in MAPPING_FILES:
        sources.append({
            "path": "tools/texpack/mapping/%s" % name,
            "sha256": digest(root / "tools" / "texpack" / "mapping" / name)})
    rom_derived = [{
        "asset": relative.replace("\\", "/"),
        "sha256": bg_sha,
        "bytes": len(blob),
        "reader": "tools/texpack/uvcarry.py rom_file",
        "rom_sha1": ROM_SHA1,
        "about": "the stage background, decoded read-only from the user's own "
                 "ROM; not a file in the checkout",
    }]

    document = {
        "schema_version": SCHEMA_VERSION,
        "set": "facility-texture-map",
        "about":
            "Which rooms of the Facility background draw which cartridge "
            "texture ids, each id's logical size from the notes' image table, "
            "and each replacement set's honest label for it. Engine-neutral "
            "and machine-independent: no pixels, no ROM bytes, no geometry, "
            "no installed-pack or local dump state. Labels: direct means the "
            "set's table names a drop-in whose declared N64 size equals the "
            "image table's; fallback means the table names it but it is "
            "resampled or its size disagrees; absent means the table does not "
            "name it.",
        "mapping": build_mapping(root, stage, level_id,
                                 relative.replace("\\", "/"), bg_sha,
                                 rooms, sizes, mappings),
        "provenance": provenance(root, docs, head_commit(root), sources,
                                 rom_derived),
    }
    document["mapping"]["triangles_compared"] = compared
    if evidence_dir:
        document["evidence"] = evidence(evidence_dir, document["mapping"])
    return document


def evidence(directory, mapping):
    """Optional, clearly separated: which ids a local collection holds.

    Never regenerated by the checker and never consulted by a label, because
    it describes one machine at one moment. Only ids and counts are recorded;
    no path, no bytes.
    """
    directory = pathlib.Path(directory)
    held = set()
    for entry in sorted(directory.glob("*.sltx")):
        try:
            held.add(int(entry.stem, 16))
        except ValueError:
            continue
    wanted = {int(k, 16) for k in mapping["ids"]}
    return {
        "about": "a local cartridge-art collection at one moment, recorded "
                 "for the experiment only; it is not a property of the game "
                 "and the checker does not regenerate it",
        "collected_of_stage_ids": len(wanted & held),
        "stage_ids": len(wanted),
        "missing_stage_ids": ["%04x" % i for i in sorted(wanted - held)],
        "collection_entries": len(held),
    }


# ------------------------------------------------------------------ checks --

#: The two id classes, with the room list key and the id dictionary key each
#: is recorded under. Kept distinct everywhere: an id drawn by both passes is
#: listed in both, and the overlap is counted rather than merged away.
CLASSES = (
    ("primary_opaque_ids", "primary_opaque_ids"),
    ("secondary_transparent_ids", "secondary_transparent_ids"),
)


def check(document, root, docs, expected=None, rom=None):
    """Validate one document's schema, counts, labels, paths and provenance.

    Returns (problems, notes). A note is something that could not be verified
    here, which is never reported as a pass.
    """
    problems = []
    notes = []
    if document.get("schema_version") != SCHEMA_VERSION:
        problems.append("schema_version is %r" % document.get("schema_version"))
    mapping = document.get("mapping")
    if not isinstance(mapping, dict):
        return ["no mapping section"], notes

    for key in ("stage", "level_id", "scope", "background",
                "background_sha256", "tables", "counts", "rooms",
                "primary_opaque_ids", "secondary_transparent_ids"):
        if key not in mapping:
            problems.append("mapping has no %s" % key)
    counts = mapping.get("counts", {})
    rooms = mapping.get("rooms", {})
    if counts.get("rooms") != len(rooms):
        problems.append("counts.rooms %r against %d room records"
                        % (counts.get("rooms"), len(rooms)))
    for room_key, id_key in CLASSES:
        if counts.get(id_key) != len(mapping.get(id_key, {})):
            problems.append("counts.%s %r against %d id records"
                            % (id_key, counts.get(id_key),
                               len(mapping.get(id_key, {}))))

    expected = expected or {}
    for key, want in expected.items():
        if counts.get(key) != want:
            problems.append("counts.%s is %r, expected %r"
                            % (key, counts.get(key), want))

    # Each class: every id a room names has a record, and every record is named
    # by some room. A dropped per-room id therefore fails here even when the
    # union is untouched.
    for room_key, id_key in CLASSES:
        named = set()
        for room, record in sorted(rooms.items()):
            for ident in record.get(room_key, ()):
                named.add(ident)
                if ident not in mapping.get(id_key, {}):
                    problems.append("room %s names %s %s with no record"
                                    % (room, id_key, ident))
        for ident, record in sorted(mapping.get(id_key, {}).items()):
            if ident not in named:
                problems.append("%s %s is in no room" % (id_key, ident))
            for room in record.get("rooms", ()):
                listed = rooms.get("%d" % room, {}).get(room_key, ())
                if ident not in listed:
                    problems.append("%s %s claims room %d, which does not "
                                    "name it" % (id_key, ident, room))

    overlap = set(mapping.get("primary_opaque_ids", {})) \
        & set(mapping.get("secondary_transparent_ids", {}))
    if counts.get("classes_overlap") != len(overlap):
        problems.append("counts.classes_overlap is %r, measured %d"
                        % (counts.get("classes_overlap"), len(overlap)))

    # Labels have to agree with the referenced tables, recomputed here.
    sizes = image_table(docs)
    mappings = {name: load_mapping(root, "%s.json" % (
        "xbla-accepted" if name == "xbla" else name)) for name in SETS}
    for _room_key, id_key in CLASSES:
        for ident, record in sorted(mapping.get(id_key, {}).items()):
            value = int(ident, 16)
            for name in SETS:
                want, _reason = label(value, mappings[name], sizes.get(value))
                if record.get(name) != want:
                    problems.append("%s %s %s label is %r, the table says %r"
                                    % (id_key, ident, name, record.get(name),
                                       want))
            logical = sizes.get(value)
            if logical and record.get("n64") != list(logical):
                problems.append("%s %s n64 %r, image table %r"
                                % (id_key, ident, record.get("n64"),
                                   list(logical)))

    for entry in mapping.get("tables", ()):
        path = root / entry["path"]
        if not path.is_file():
            problems.append("referenced table %s is absent" % entry["path"])
        elif digest(path) != entry["sha256"]:
            problems.append("referenced table %s has changed" % entry["path"])

    stray = absolute_paths(document)
    if stray:
        problems.append("absolute paths present: %s" % "; ".join(stray[:3]))

    prov = document.get("provenance", {})
    for entry in prov.get("checkout_sources", ()):
        path = root / entry["path"]
        if not path.is_file():
            problems.append("provenance source %s is absent from the checkout"
                            % entry["path"])
        elif digest(path) != entry["sha256"]:
            problems.append("provenance hash drift for %s" % entry["path"])
    for entry in prov.get("notes", ()):
        note = docs / entry["path"]
        if not note.is_file():
            problems.append("provenance note %s is absent" % entry["path"])
        elif digest(note) != entry["sha256"]:
            problems.append("provenance hash drift for the note %s"
                            % entry["path"])
    if prov.get("rom", {}).get("sha1") != ROM_SHA1:
        problems.append("the recorded ROM identity is not the supported one")

    # The ROM-derived asset is verified by decoding it again through the same
    # production reader. Without a ROM it is UNVERIFIED, which is a note and
    # never silence.
    for entry in prov.get("rom_derived", ()):
        if entry.get("rom_sha1") != ROM_SHA1:
            problems.append("ROM-derived %s records another ROM identity"
                            % entry.get("asset"))
        if not rom or not pathlib.Path(rom).is_file():
            notes.append("ROM-derived provenance not verified for %s: no ROM"
                         % entry.get("asset"))
            continue
        try:
            uvcarry, _gameshade = load_decoders(root)
            blob = uvcarry.rom_file(str(rom), entry["asset"], str(root))
        except Exception as exc:                     # pragma: no cover - setup
            notes.append("ROM-derived provenance not verified for %s: %s"
                         % (entry.get("asset"), exc))
            continue
        actual = hashlib.sha256(blob).hexdigest()
        if actual != entry["sha256"]:
            problems.append("ROM-derived %s decodes to %s, recorded %s"
                            % (entry.get("asset"), actual[:16],
                               str(entry.get("sha256"))[:16]))
        elif entry.get("bytes") not in (None, len(blob)):
            problems.append("ROM-derived %s is %d bytes, recorded %r"
                            % (entry.get("asset"), len(blob),
                               entry.get("bytes")))
    return problems, notes


DEFAULT_EXPECTED = {"rooms": 77, "primary_opaque_ids": 70, "xbla_mapped": 40,
                    "community_mapped": 46, "either_mapped": 57}


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", default="",
                        help="the Sightline checkout to read, read-only")
    parser.add_argument("--docs", default="", help="the notes tree")
    parser.add_argument("--rom", default="", help="the ROM, read-only")
    parser.add_argument("--stage", default="facility")
    parser.add_argument("--out", required=True,
                        help="the JSON to write, or to compare against")
    parser.add_argument("--check", action="store_true",
                        help="regenerate and byte-compare the mapping section")
    parser.add_argument("--evidence-dir", default="",
                        help="optional collected-art directory for the "
                             "evidence section; never used by a label")
    parser.add_argument("--expect", default="",
                        help="override the expected counts, as k=v,k=v")
    args = parser.parse_args(argv)

    try:
        root = find_root(args.root or None)
        docs = find_docs(root, args.docs or None)
    except MapError as exc:
        print("FACMAP REFUSED %s" % exc)
        return 2

    rom = pathlib.Path(args.rom) if args.rom else root / "baserom.u.z64"
    have_rom = rom.is_file()
    fresh = None
    if have_rom:
        try:
            fresh = generate(root, docs, args.stage, rom,
                             args.evidence_dir or None)
        except MapError as exc:
            print("FACMAP REFUSED %s" % exc)
            return 2

    expected = dict(DEFAULT_EXPECTED)
    for pair in filter(None, args.expect.split(",")):
        key, _, value = pair.partition("=")
        expected[key.strip()] = int(value)

    out = pathlib.Path(args.out)
    if args.check:
        if not out.is_file():
            print("FACMAP REFUSED %s is absent" % out)
            return 2
        try:
            committed = json.loads(out.read_text(encoding="ascii"))
        except (ValueError, UnicodeDecodeError) as exc:
            print("FACMAP REFUSED %s does not parse as ASCII JSON: %s"
                  % (out, exc))
            return 2
        problems, notes = check(committed, root, docs, expected,
                                rom if have_rom else None)
        if fresh is None:
            notes.append("the mapping section was not compared against a "
                         "fresh generation: no ROM at %s" % rom.name)
            drift = None
        else:
            drift = serialize(committed.get("mapping")) != \
                serialize(fresh["mapping"])
            if drift:
                problems.append("the mapping section differs from a fresh "
                                "generation from the same sources")
        for problem in problems:
            print("FACMAP FAIL %s" % problem)
        for note in notes:
            print("FACMAP UNVERIFIED %s" % note)
        print("FACMAP CHECK file=%s bytes=%d sha256=%s problems=%d "
              "unverified=%d drift=%s"
              % (out.name, out.stat().st_size, digest(out), len(problems),
                 len(notes), drift))
        if problems:
            return 1
        return 3 if notes else 0

    if fresh is None:
        print("FACMAP REFUSED no ROM at %s, so nothing can be generated" % rom)
        return 2
    problems, notes = check(fresh, root, docs, expected, rom)
    for problem in problems:
        print("FACMAP FAIL %s" % problem)
    for note in notes:
        print("FACMAP UNVERIFIED %s" % note)
    if problems:
        return 1
    blob = serialize(fresh)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(blob)
    counts = fresh["mapping"]["counts"]
    print("FACMAP WROTE %s bytes=%d sha256=%s"
          % (out, len(blob), hashlib.sha256(blob).hexdigest()))
    print("FACMAP COUNTS rooms=%d primary_opaque_ids=%d xbla_mapped=%d "
          "community_mapped=%d either=%d both=%d neither=%d"
          % (counts["rooms"], counts["primary_opaque_ids"],
             counts["xbla_mapped"],
             counts["community_mapped"], counts["either_mapped"],
             counts["both_mapped"], counts["neither_mapped"]))
    print("FACMAP LABELS xbla direct=%d fallback=%d absent=%d | "
          "community direct=%d fallback=%d absent=%d"
          % (counts["xbla_direct"], counts["xbla_fallback"],
             counts["xbla_absent"], counts["community_direct"],
             counts["community_fallback"], counts["community_absent"]))
    print("FACMAP TRANSPARENT ids=%d overlap_with_primary=%d "
          "xbla_mapped=%d community_mapped=%d either=%d"
          % (counts["secondary_transparent_ids"], counts["classes_overlap"],
             counts["transparent_xbla_mapped"],
             counts["transparent_community_mapped"],
             counts["transparent_either_mapped"]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
