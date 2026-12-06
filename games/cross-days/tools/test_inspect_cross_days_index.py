#!/usr/bin/env python3
"""Synthetic-only tests for Cross Days GPK index inspection. No retail reads."""

from pathlib import Path
import struct
import tempfile
import unittest
import zlib

from inspect_cross_days_index import (
    CROSS_DAYS_KEY,
    IndexErrorSafe,
    decode_index,
    inspect_directory,
    inspect_file,
    key_from_executable,
    summarize_index,
)


def fake_archive(path: Path, names=("fake/one.bin",), body=b"synthetic body",
                 terminated=True, overlapping=False) -> None:
    headers = []
    for i, name in enumerate(names):
        encoded_name = name.encode("utf-16le")
        start = (0 if overlapping else len(body) * i)
        # Each synthetic entry owns a separate body chunk; no actual bytes read.
        header = (
            struct.pack("<H", len(encoded_name) // 2)
            + encoded_name
            + struct.pack("<HHHII4sIB", 0, 0, 0, start, len(body),
                          b"    ", 0, 0)
        )
        headers.append(header)
    index = b"".join(headers) + (b"\x00\x00" if terminated else b"")
    packed = struct.pack("<I", len(index)) + zlib.compress(index)
    encrypted = bytes(value ^ CROSS_DAYS_KEY[i & 15]
                      for i, value in enumerate(packed))
    physical = body * len(names)
    footer = b"STKFile0PIDX" + struct.pack("<I", len(encrypted)) \
             + b"STKFile0PACKFILE"
    path.write_bytes(physical + encrypted + footer)


class CrossDaysIndexTests(unittest.TestCase):
    def test_valid_synthetic_archive(self):
        with tempfile.TemporaryDirectory() as directory:
            file = Path(directory) / "synthetic.gpk"
            fake_archive(file, ("foo.bin", "bar.dat"))
            original_bytes = file.read_bytes()
            record = inspect_file(file)
            self.assertEqual(record["entry_count"], 2)
            self.assertTrue(record["terminator_present"])
            self.assertEqual(record["storage_modes"], {"RAW": 2})
            self.assertEqual(file.read_bytes(), original_bytes)

    def test_rejects_wrong_cipher(self):
        with tempfile.TemporaryDirectory() as directory:
            file = Path(directory) / "fake.GPK"
            fake_archive(file)
            with self.assertRaises(IndexErrorSafe):
                inspect_file(file, key=b"\x00" * 16)

    def test_rejects_nonarchive_or_truncated(self):
        with tempfile.TemporaryDirectory() as directory:
            file = Path(directory) / "fake.GPK"
            file.write_bytes(b"garbage")
            with self.assertRaises(IndexErrorSafe):
                inspect_file(file)

    def test_detects_missing_terminator_but_can_study_patch(self):
        with tempfile.TemporaryDirectory() as directory:
            file = Path(directory) / "fake.GPK"
            fake_archive(file, terminated=False)
            with self.assertRaisesRegex(IndexErrorSafe, "missing terminator"):
                inspect_file(file)
            self.assertFalse(
                inspect_file(file, require_terminator=False)["terminator_present"]
            )

    def test_rejects_unsafe_path_and_collisions(self):
        with tempfile.TemporaryDirectory() as directory:
            file = Path(directory) / "bad.GPK"
            fake_archive(file, names=("../secret.dat",))
            with self.assertRaisesRegex(IndexErrorSafe, "Unsafe"):
                inspect_file(file)
            fake_archive(file, names=("A.bin", "a.BIN"))
            with self.assertRaisesRegex(IndexErrorSafe, "duplicate"):
                inspect_file(file)

    def test_rejects_overlapping_layout(self):
        with tempfile.TemporaryDirectory() as directory:
            file = Path(directory) / "bad.GPK"
            fake_archive(file, names=("one", "two"), overlapping=True)
            with self.assertRaisesRegex(IndexErrorSafe, "overlap"):
                inspect_file(file)

    def test_directory_census(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            fake_archive(root / "first.GPK")
            fake_archive(root / "second.gpk", names=("a", "b"))
            result = inspect_directory(root)
            self.assertEqual(result["gpk_count"], 2)
            self.assertEqual(result["total_indexed_entries"], 3)

    def test_reads_key_from_test_executable_without_running(self):
        with tempfile.TemporaryDirectory() as directory:
            file = Path(directory) / "synthetic.exe"
            file.write_bytes(b"synthetic" + CROSS_DAYS_KEY
                             + b'[Company]="Overflow"' + b"end")
            self.assertEqual(key_from_executable(file), CROSS_DAYS_KEY)

    def test_rejects_unbounded_output(self):
        encoded = struct.pack("<I", 0xFFFFFFFF) + zlib.compress(b"small")
        encrypted = bytes(value ^ CROSS_DAYS_KEY[i & 15]
                          for i, value in enumerate(encoded))
        with self.assertRaisesRegex(IndexErrorSafe, "excessive"):
            decode_index(encrypted)


if __name__ == "__main__":
    unittest.main()