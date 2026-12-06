#!/usr/bin/env python3
"""Synthetic-only tests: no retail game data is needed or read."""

import json
from pathlib import Path
import struct
import sys
import tempfile
import unittest
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parent))
from probe_gpk_layout import (  # noqa: E402
    PACK_MARKER,
    PIDX_MARKER,
    SCHOOL_DAYS_KEY,
    compare_retail_manifest,
    english_menu_references,
    probe_directory,
    probe_file,
)


def write_fixture(path: Path, decoded: bytes = b"synthetic-index") -> None:
    packed = struct.pack("<I", len(decoded)) + zlib.compress(decoded)
    encoded = bytes(
        value ^ SCHOOL_DAYS_KEY[index % len(SCHOOL_DAYS_KEY)]
        for index, value in enumerate(packed)
    )
    trailer = PIDX_MARKER + struct.pack("<I", len(encoded)) + PACK_MARKER
    path.write_bytes(b"fictional-test-payload" + encoded + trailer)


class ProbeTests(unittest.TestCase):
    def test_synthetic_valid_framing(self):
        with tempfile.TemporaryDirectory() as directory:
            p = Path(directory) / "fixture.gpk"
            write_fixture(p)
            result = probe_file(p)
            self.assertEqual(result["trailer"], "recognized")
            self.assertEqual(result["school_days_pidx_codec"],
                             "compatible_index_framing_only")

    def test_truncated_or_invalid_footer(self):
        with tempfile.TemporaryDirectory() as directory:
            p = Path(directory) / "fixture.GPK"
            p.write_bytes(b"x" * 21)
            self.assertEqual(probe_file(p)["reason"], "too_small_for_trailer")
            p.write_bytes(b"x" * 70)
            self.assertEqual(probe_file(p)["reason"], "unexpected_trailer")

    def test_mismatched_key_is_reported_not_decoded(self):
        with tempfile.TemporaryDirectory() as directory:
            p = Path(directory) / "fixture.GPK"
            write_fixture(p)
            blob = bytearray(p.read_bytes())
            blob[-33] ^= 0xFF  # damage encrypted index while keeping footer intact
            p.write_bytes(blob)
            self.assertNotEqual(probe_file(p)["school_days_pidx_codec"],
                                "compatible_index_framing_only")

    def test_directory_case_and_retail_manifest(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            write_fixture(root / "Ini.GPK")
            write_fixture(root / "SCRIPT.gpk")
            result = probe_directory(root)
            self.assertEqual(result["count"], 2)
            manifest = root / "baseline.json"
            manifest.write_text(json.dumps({
                "retail_files": [
                    {"name": entry["filename"], "size": entry["bytes"]}
                    for entry in result["packs"]
                ],
                "retail_gpk_total_bytes": result["total_bytes"],
            }), encoding="utf-8")
            self.assertTrue(compare_retail_manifest(result, manifest)["matches"])
            (root / "Ini.GPK").write_bytes(b"spoiled")
            self.assertFalse(compare_retail_manifest(probe_directory(root), manifest)
                             ["matches"])

    def test_english_path_labels_only(self):
        with tempfile.TemporaryDirectory() as directory:
            file = Path(directory) / "fake.dll"
            file.write_bytes(
                "Ex01/ENG/IMG/Title.png".encode("utf-16le") + b"\x00\x00"
                + "System/BackLog/BackLog.png".encode("utf-16le") + b"\x00\x00"
            )
            self.assertEqual(english_menu_references(file),
                             ["Ex01/ENG/IMG/Title.png"])


if __name__ == "__main__":
    unittest.main()