#!/usr/bin/env python3
"""Metadata-only Cross Days STKFile0PIDX inspector.

Only bounded, XOR-decoded GPK *index* blocks are inspected. No entry bodies,
scripts, images, audio, or videos are read or exported. Never modifies inputs.

This is a research oracle, not yet a Kotonoha game port.
"""
from __future__ import annotations

import argparse
from collections import Counter
import json
from pathlib import Path
import struct
import sys
import zlib

TRAILER_MARKER = b"STKFile0PIDX"
PACK_MARKER = b"STKFile0PACKFILE"
# Original CrossDays.exe and patch CrossDaysENG.exe carry these exact 16
# CIPHERCODE bytes immediately before ASCII "[Company]=\"Overflow\"".
CROSS_DAYS_KEY = bytes.fromhex("56 7c 1b 90 b6 fe 3f db b6 06 79 ea cc 11 a0 4f")
MAX_COMPRESSED_INDEX = 16 * 1024 * 1024
MAX_DECODED_INDEX = 32 * 1024 * 1024


class IndexErrorSafe(ValueError):
    """Malformed or unsupported archive metadata; never attempt extraction."""


def key_from_executable(executable: Path) -> bytes:
    if executable.is_symlink() or not executable.is_file():
        raise IndexErrorSafe("Executable must be an ordinary file")
    if executable.stat().st_size > 64 * 1024 * 1024:
        raise IndexErrorSafe("Executable exceeds inspection limit")
    data = executable.read_bytes()
    anchor = b'[Company]="Overflow"'
    locations = [i for i in range(len(data)) if data.startswith(anchor, i)]
    if len(locations) != 1 or locations[0] < 16:
        raise IndexErrorSafe("Unique executable CIPHERCODE anchor not found")
    return data[locations[0] - 16:locations[0]]


def decode_index(encoded: bytes, key: bytes = CROSS_DAYS_KEY) -> bytes:
    if len(key) != 16:
        raise IndexErrorSafe("CIPHERCODE must be exactly 16 bytes")
    if not (5 <= len(encoded) <= MAX_COMPRESSED_INDEX):
        raise IndexErrorSafe("Encoded index length outside safe limits")
    unpacked = bytes(value ^ key[i & 15] for i, value in enumerate(encoded))
    decoded_size = struct.unpack_from("<I", unpacked, 0)[0]
    if decoded_size > MAX_DECODED_INDEX:
        raise IndexErrorSafe("Decoded index declares excessive size")
    try:
        z = zlib.decompressobj()
        decoded = z.decompress(unpacked[4:], MAX_DECODED_INDEX + 1)
        if (not z.eof or z.unused_data or z.unconsumed_tail
                or len(decoded) != decoded_size):
            raise IndexErrorSafe("Invalid zlib index framing or decoded length")
    except zlib.error as exc:
        raise IndexErrorSafe("Index zlib decoding failed") from exc
    return decoded


def summarize_index(index: bytes, physical_end: int) -> dict:
    if not index or physical_end < 0:
        raise IndexErrorSafe("Missing index or invalid physical end")
    cursor = 0
    count = 0
    magic = Counter()
    versions = Counter()
    prefixes = Counter()
    previous_end = 0
    seen_names: set[str] = set()
    terminator = False
    while cursor < len(index):
        if cursor + 2 > len(index):
            raise IndexErrorSafe("Truncated entry name length")
        (units,) = struct.unpack_from("<H", index, cursor)
        cursor += 2
        if units == 0:
            if any(index[cursor:]):
                raise IndexErrorSafe("Nonzero bytes after index terminator")
            terminator = True
            cursor = len(index)
            break
        length = units * 2
        if cursor + length + 23 > len(index):
            raise IndexErrorSafe("Entry name or header exceeds decoded index")
        try:
            name = index[cursor:cursor + length].decode("utf-16le")
        except UnicodeError as exc:
            raise IndexErrorSafe("Invalid UTF-16 filename") from exc
        cursor += length
        normalized = name.replace("\\", "/")
        if (normalized.startswith("/") or ":" in normalized or "\x00" in normalized
                or any(part in ("", ".", "..") for part in normalized.split("/"))):
            raise IndexErrorSafe("Unsafe or malformed logical filename")
        folded = normalized.casefold()
        if folded in seen_names:
            raise IndexErrorSafe("Ambiguous duplicate filename")
        seen_names.add(folded)
        sub, version, zero, offset, stored, mode, original, inline = struct.unpack_from(
            "<HHHII4sIB", index, cursor
        )
        cursor += 23
        if stored < inline or cursor + inline > len(index):
            raise IndexErrorSafe("Invalid inline prefix size")
        cursor += inline
        if mode not in (b"DFLT", b"    "):
            raise IndexErrorSafe("Unknown entry storage mode")
        if zero != 0:
            raise IndexErrorSafe("Nonzero reserved field")
        last = offset + stored - inline
        if offset < previous_end or last > physical_end:
            raise IndexErrorSafe("Entry physical range overlap or exceeds archive")
        previous_end = last
        magic[mode.decode("ascii").strip() or "RAW"] += 1
        versions[f"{sub}/{version}"] += 1
        prefixes[inline] += 1
        count += 1
    if count == 0 or previous_end != physical_end:
        raise IndexErrorSafe("Empty index or last body not at index boundary")
    return {
        "entry_count": count,
        "terminator_present": terminator,
        "storage_modes": dict(sorted(magic.items())),
        "entry_versions": dict(sorted(versions.items())),
        "inline_prefix_sizes": dict(sorted(prefixes.items())),
        "physical_layout_ok": True,
    }


def inspect_file(path: Path, key: bytes = CROSS_DAYS_KEY,
                 require_terminator: bool = True) -> dict:
    if path.is_symlink() or not path.is_file():
        raise IndexErrorSafe("GPK must be an ordinary file")
    size = path.stat().st_size
    if size <= 32:
        raise IndexErrorSafe("File too small for GPK footer")
    with path.open("rb") as file:
        file.seek(size - 32)
        footer = file.read(32)
        if footer[:12] != TRAILER_MARKER or footer[16:32] != PACK_MARKER:
            raise IndexErrorSafe("Not an STKFile0PIDX archive")
        index_size = struct.unpack_from("<I", footer, 12)[0]
        if index_size < 5 or index_size > MAX_COMPRESSED_INDEX:
            raise IndexErrorSafe("Index length outside safe limit")
        index_start = size - 32 - index_size
        if index_start < 0:
            raise IndexErrorSafe("Index offset before file start")
        file.seek(index_start)
        encrypted = file.read(index_size)
    decoded = decode_index(encrypted, key)
    summary = summarize_index(decoded, index_start)
    if require_terminator and not summary["terminator_present"]:
        raise IndexErrorSafe("Decoded index is missing terminator")
    return {
        "filename": path.name,
        "archive_bytes": size,
        "encoded_index_bytes": index_size,
        "decoded_index_bytes": len(decoded),
        **summary,
    }


def inspect_directory(directory: Path, key: bytes = CROSS_DAYS_KEY,
                      require_terminator: bool = True) -> dict:
    if directory.is_symlink() or not directory.is_dir():
        raise IndexErrorSafe("Expected GPK directory")
    paths = sorted(
        [p for p in directory.iterdir() if p.suffix.lower() == ".gpk"],
        key=lambda p: p.name.casefold()
    )
    items = [inspect_file(p, key, require_terminator) for p in paths]
    return {
        "gpk_count": len(items),
        "total_bytes": sum(row["archive_bytes"] for row in items),
        "total_indexed_entries": sum(row["entry_count"] for row in items),
        "all_indices_have_terminators": all(x["terminator_present"] for x in items),
        "all_physical_layouts_ok": all(x["physical_layout_ok"] for x in items),
        "archives": items,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--retail-dir", type=Path, required=True)
    parser.add_argument("--manifest", type=Path)
    parser.add_argument("--original-exe", type=Path,
                        help="Optional check that retail EXE carries the matching key")
    parser.add_argument("--patch-dir", type=Path,
                        help="Optional additional patch pack inspection, without extracting")
    parser.add_argument("--json", action="store_true")
    args = parser.parse_args(argv)
    try:
        key = CROSS_DAYS_KEY
        if args.original_exe:
            if key_from_executable(args.original_exe) != key:
                raise IndexErrorSafe("Retail EXE cipher key differs from expected")
        retail = inspect_directory(args.retail_dir, key)
        if retail["gpk_count"] != 21:
            raise IndexErrorSafe("Retail archive count must be exactly 21")
        out: dict = {"retail": retail}
        if args.manifest:
            from probe_gpk_layout import compare_retail_manifest
            original_probe = {
                "total_bytes": retail["total_bytes"],
                "packs": [
                    {"filename": row["filename"], "bytes": row["archive_bytes"]}
                    for row in retail["archives"]
                ],
            }
            out["retail_manifest"] = compare_retail_manifest(
                original_probe, args.manifest
            )
            if not out["retail_manifest"]["matches"]:
                raise IndexErrorSafe("Retail GPK filenames/sizes differ from original MDF")
        if args.patch_dir:
            out["patch"] = inspect_directory(
                args.patch_dir, key, require_terminator=False
            )
        if args.json:
            print(json.dumps(out, indent=2, ensure_ascii=False))
        else:
            for title in ("retail", "patch"):
                if title not in out:
                    continue
                group = out[title]
                print(f"{title}: {group['gpk_count']} GPKs;"
                      f" {group['total_indexed_entries']} indexed entries;"
                      f" {group['total_bytes']} bytes")
                for row in group["archives"]:
                    print(f" {row['filename']}: {row['entry_count']} entries,"
                          f" types={row['storage_modes']},"
                          f" versions={row['entry_versions']},"
                          f" terminator={row['terminator_present']}")
            if args.manifest:
                print("Retail manifest MATCH")
            if args.original_exe:
                print("Original executable CIPHERCODE MATCH")
        return 0
    except (IndexErrorSafe, OSError, KeyError, ValueError) as exc:
        print(f"Index inspection failed safely: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())