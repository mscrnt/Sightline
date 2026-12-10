"""Fixtures for the durable Facility texture map.

Every case runs the tool's own ``main`` end to end, not ``check`` in
isolation: the two have already disagreed once, when a changed return type
made every run print an empty failure and exit 1 while the checks themselves
were passing. A fixture that calls only the inner function cannot see that.

Each negative asserts BOTH the exit code and a phrase from its own reason, so
a tool that refuses everything for one reason cannot pass this file.

Fixtures are written with write_bytes: on Windows write_text turns LF into
CRLF, and the map is a byte-compared artefact. Scratch is one mkdtemp this
script creates and never deletes; nothing outside it is written or removed,
and the production checkout is read only.
"""

import argparse
import contextlib
import io
import json
import pathlib
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

import facility_map


def run(args):
    """Call main with stdout captured; return (exit code, output)."""
    buffer = io.StringIO()
    with contextlib.redirect_stdout(buffer):
        code = facility_map.main(args)
    return code, buffer.getvalue()


def save(path, document):
    path.write_bytes(facility_map.serialize(document))


def case(name, wanted_code, phrase, code, output):
    ok = (code == wanted_code) and (phrase in output)
    print("%s %s exit=%d wanted=%d phrase=%s"
          % ("PASS" if ok else "FAIL", name, code, wanted_code,
             "found" if phrase in output else "ABSENT"))
    if not ok:
        for line in output.strip().splitlines()[-4:]:
            print("     %s" % line)
    return ok


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root",
                        default=str(pathlib.Path(__file__).resolve().parents[2]),
                        help="a Sightline checkout, read only")
    args = parser.parse_args(argv)

    scratch = pathlib.Path(tempfile.mkdtemp(prefix="sl-facmap-"))
    print("FIXTURES in %s" % scratch)
    good = scratch / "good.json"
    base = ["--root", args.root, "--out", str(good)]

    results = []
    code, output = run(base)
    results.append(case("generate", 0, "FACMAP WROTE", code, output))
    code, output = run(base + ["--check"])
    results.append(case("check_pass", 0, "problems=0", code, output))

    document = json.loads(good.read_text(encoding="ascii"))

    def tampered(name, mutate, wanted_phrase, wanted_code=1):
        copy = json.loads(json.dumps(document))
        mutate(copy)
        path = scratch / ("%s.json" % name)
        save(path, copy)
        got, text = run(["--root", args.root, "--out", str(path), "--check"])
        results.append(case(name, wanted_code, wanted_phrase, got, text))

    def set_count(copy, key, value):
        copy["mapping"]["counts"][key] = value

    tampered("count_tampered",
             lambda c: set_count(c, "primary_opaque_ids", 69),
             "counts.primary_opaque_ids is 69")

    def drop_room(copy):
        key = sorted(copy["mapping"]["rooms"], key=int)[-1]
        del copy["mapping"]["rooms"][key]
    tampered("room_count_wrong", drop_room, "counts.rooms")

    def flip_label(copy):
        for ident, record in sorted(copy["mapping"]["primary_opaque_ids"].items()):
            if record["xbla"] == "absent":
                record["xbla"] = "direct"
                return
        raise RuntimeError("no absent xbla label to flip")
    tampered("label_disagrees", flip_label, "the table says")

    def drop_secondary(copy):
        for room, record in sorted(copy["mapping"]["rooms"].items(), key=lambda kv: int(kv[0])):
            if record["secondary_transparent_ids"]:
                record["secondary_transparent_ids"].pop(0)
                return
        raise RuntimeError("no secondary id to drop")
    tampered("secondary_id_dropped", drop_secondary, "which does not name it")

    def absolute(copy):
        copy["mapping"]["note_path"] = "D:\\Projects\\sightline\\assets"
    tampered("absolute_path", absolute, "absolute paths present")

    def source_hash(copy):
        copy["provenance"]["checkout_sources"][0]["sha256"] = "0" * 64
    tampered("provenance_hash_drift", source_hash, "provenance hash drift")

    def missing_source(copy):
        copy["provenance"]["checkout_sources"].append(
            {"path": "tools/texpack/mapping/not-a-real-table.json",
             "sha256": "0" * 64})
    tampered("missing_checkout_source", missing_source,
             "is absent from the checkout")

    def rom_hash(copy):
        copy["provenance"]["rom_derived"][0]["sha256"] = "1" * 64
    tampered("rom_derived_hash_tampered", rom_hash, "decodes to")

    def table_hash(copy):
        copy["mapping"]["tables"][0]["sha256"] = "2" * 64
    tampered("table_hash_changed", table_hash, "has changed")

    def drift(copy):
        key = sorted(copy["mapping"]["rooms"], key=int)[0]
        copy["mapping"]["rooms"][key]["primary_opaque_triangles"] += 1
    tampered("mapping_drift", drift, "differs from a fresh generation")

    # No ROM: the distinct unverified status and its documented exit code, not
    # a pass and not a failure.
    code, output = run(["--root", args.root, "--out", str(good), "--check",
                        "--rom", str(scratch / "no-such-rom.z64")])
    results.append(case("rom_absent", 3, "FACMAP UNVERIFIED", code, output))
    results.append(case("rom_absent_no_failures", 3, "problems=0", code, output))

    passed = sum(1 for ok in results if ok)
    print("FACMAPGATE %d/%d checks passed" % (passed, len(results)))
    return 0 if passed == len(results) else 1


if __name__ == "__main__":
    sys.exit(main())
