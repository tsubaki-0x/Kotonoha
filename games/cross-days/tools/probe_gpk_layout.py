#!/usr/bin/env python3
"""Read-only metadata probe for Cross Days / School Days GPK layouts.

Only reads a fixed-size trailer, a bounded packed index and (optionally) the
English menu DLL's ASCII/UTF-16 asset path references. Never extracts, modifies
or copies commercial content. A successful inventory DOES NOT mean a GPK has
been successfully decoded or a game port works.
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import re
import struct
import sys
import zlib

TRAILER_BYTES = 32
PIDX_MARKER = b"STKFile0PIDX"
PACK_MARKER = b"STKFile0PACKFILE"
SCHOOL_DAYS_KEY = bytes.fromhex("82 ee 1d b3 57 e9 2c c2 2f 54 7b 10 4c 9a 75 49")
MAX_INDEX_BYTES = 16 * 1024 * 1024
MAX_DECODED_INDEX_BYTES = 32 * 1024 * 1024


def probe_file(path: Path) -> dict:
    """Inspect bounded metadata; never read archive payloads."""
    if path.is_symlink() or not path.is_file():
        raise ValueError(f"Expected ordinary GPK file, got: {path}")
    size = path.stat().st_size
    result = {
        "filename": path.name,
        "bytes": size,
        "trailer": "invalid",
        "school_days_pidx_codec": "not_tested",
    }
    if size < TRAILER_BYTES:
        result["reason"] = "too_small_for_trailer"
        return result

    with path.open("rb") as file:
        file.seek(size - TRAILER_BYTES)
        trailer = file.read(TRAILER_BYTES)
        if trailer[:12] != PIDX_MARKER or trailer[16:] != PACK_MARKER:
            result["reason"] = "unexpected_trailer"
            return result

        result["trailer"] = "recognized"
        length = struct.unpack_from("<I", trailer, 12)[0]
        result["pidx_bytes"] = length
        if length < 5 or length > MAX_INDEX_BYTES or length > size - TRAILER_BYTES:
            result["reason"] = "index_size_invalid_or_above_limit"
            return result

        file.seek(size - TRAILER_BYTES - length)
        encoded = file.read(length)
        if len(encoded) != length:
            result["reason"] = "truncated_index"
            return result

    decoded = bytes(value ^ SCHOOL_DAYS_KEY[index % len(SCHOOL_DAYS_KEY)]
                    for index, value in enumerate(encoded))
    expected = struct.unpack_from("<I", decoded, 0)[0]
    if expected > MAX_DECODED_INDEX_BYTES:
        result["school_days_pidx_codec"] = "incompatible"
        result["reason"] = "decoded_index_size_above_limit"
        return result

    try:
        inflater = zlib.decompressobj()
        index = inflater.decompress(decoded[4:], MAX_DECODED_INDEX_BYTES + 1)
        if (not inflater.eof or inflater.unconsumed_tail or inflater.unused_data
                or len(index) != expected):
            result["school_days_pidx_codec"] = "incompatible"
            result["reason"] = "zlib_or_length_mismatch"
            return result
    except zlib.error:
        result["school_days_pidx_codec"] = "incompatible"
        result["reason"] = "zlib_error"
        return result

    result["school_days_pidx_codec"] = "compatible_index_framing_only"
    return result


def probe_directory(path: Path) -> dict:
    if path.is_symlink() or not path.is_dir():
        raise ValueError(f"Expected ordinary directory: {path}")
    members = sorted(
        [entry for entry in path.iterdir() if entry.suffix.lower() == ".gpk"],
        key=lambda entry: entry.name.casefold(),
    )
    results = [probe_file(entry) for entry in members]
    return {
        "count": len(results),
        "total_bytes": sum(item["bytes"] for item in results),
        "recognized_trailers": sum(item["trailer"] == "recognized" for item in results),
        "school_days_framing_compatible": sum(
            item["school_days_pidx_codec"] == "compatible_index_framing_only"
            for item in results
        ),
        "packs": results,
    }


def compare_retail_manifest(probed: dict, path: Path) -> dict:
    """Validate only the documented filename+size inventory."""
    with path.open("r", encoding="utf-8") as file:
        manifest = json.load(file)
    expected = {
        entry["name"].casefold(): int(entry["size"])
        for entry in manifest["retail_files"]
    }
    actual = {entry["filename"].casefold(): entry["bytes"] for entry in probed["packs"]}
    missing = sorted(set(expected) - set(actual))
    unexpected = sorted(set(actual) - set(expected))
    size_mismatch = sorted(
        name for name in set(expected) & set(actual) if expected[name] != actual[name]
    )
    return {
        "matches": not missing and not unexpected and not size_mismatch
        and len(expected) == len(actual)
        and probed["total_bytes"] == int(manifest["retail_gpk_total_bytes"]),
        "missing": missing,
        "unexpected": unexpected,
        "size_mismatch": size_mismatch,
    }


def english_menu_references(path: Path) -> list[str]:
    """Return only external overlay path labels; not proprietary image bytes."""
    if path.is_symlink() or not path.is_file() or path.stat().st_size > 4 * 1024 * 1024:
        raise ValueError("Menu DLL must be an ordinary file of <=4 MiB")
    binary = path.read_bytes()
    # The original menu DLL uses UTF-16LE strings in its resource lookups.
    raw_strings = re.findall(rb"(?:[ -~]\x00){8,}", binary)
    references = {
        match.decode("utf-16le")
        for match in raw_strings
        if match.decode("utf-16le").startswith("Ex01/ENG/")
    }
    return sorted(references)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--retail-dir", required=True, type=Path)
    parser.add_argument("--patch-dir", type=Path)
    parser.add_argument("--manifest", type=Path)
    parser.add_argument("--english-menu-dll", type=Path)
    parser.add_argument("--expect-retail-count", type=int, default=21)
    parser.add_argument("--json", action="store_true")
    args = parser.parse_args(argv)
    try:
        retail = probe_directory(args.retail_dir)
        report = {"retail": retail}
        if args.manifest:
            report["manifest_check"] = compare_retail_manifest(retail, args.manifest)
        if args.patch_dir:
            patch = probe_directory(args.patch_dir)
            names = {file["filename"].casefold() for file in retail["packs"]}
            report["patch"] = patch
            report["patch_names_overlapping_retail"] = sorted(
                item["filename"] for item in patch["packs"]
                if item["filename"].casefold() in names
            )
            report["patch_additional_pack_names"] = sorted(
                item["filename"] for item in patch["packs"]
                if item["filename"].casefold() not in names
            )
        if args.english_menu_dll:
            report["english_ui_overlay_references"] = english_menu_references(
                args.english_menu_dll
            )

        if args.json:
            print(json.dumps(report, ensure_ascii=False, indent=2))
        else:
            for label in ("retail", "patch"):
                item = report.get(label)
                if not item:
                    continue
                print(f"{label}: {item['count']} GPKs, {item['total_bytes']} bytes,"
                      f" trailers {item['recognized_trailers']}/{item['count']},"
                      f" SchoolDays index framing"
                      f" {item['school_days_framing_compatible']}/{item['count']}")
                for member in item["packs"]:
                    print(f"  {member['filename']}:"
                          f" {member['school_days_pidx_codec']}"
                          f" ({member.get('reason', 'OK')})")
            if "manifest_check" in report:
                print("Retail manifest:",
                      "MATCH" if report["manifest_check"]["matches"] else "MISMATCH")
            if "patch" in report:
                print("Patch overlaps:", ", ".join(report["patch_names_overlapping_retail"]))
                print("Additional patch packs:", ", ".join(report["patch_additional_pack_names"]))
            if "english_ui_overlay_references" in report:
                print("English UI paths:", len(report["english_ui_overlay_references"]))
                for name in report["english_ui_overlay_references"]:
                    print(" ", name)

        if retail["count"] != args.expect_retail_count:
            print(f"Expected {args.expect_retail_count} retail GPKs,"
                  f" got {retail['count']}", file=sys.stderr)
            return 2
        if "manifest_check" in report and not report["manifest_check"]["matches"]:
            print("Retail inventory does not match baseline manifest", file=sys.stderr)
            return 3
        return 0
    except (OSError, ValueError, KeyError, json.JSONDecodeError) as exc:
        print(f"Probe failed safely: {exc}", file=sys.stderr)
        return 4


if __name__ == "__main__":
    raise SystemExit(main())