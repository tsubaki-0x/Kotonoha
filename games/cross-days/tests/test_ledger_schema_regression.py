#!/usr/bin/env python3
"""Permanent regression test (A6-R15) ensuring:
1. All associated_tests fields in private a6-function-ledger.json are strictly list[str]
   (preventing recurrence of the A6-R13 str-join bug).
2. Zero character-joined test rows ('C; r; o; ...') exist in the latest matrix.
Immune to `python -O` (uses unittest self.assert*, zero bare `assert`).
"""

import json
import pathlib
import unittest

LAB_DIR = pathlib.Path(r"D:\Dev\_research\CrossDays-Laboratory-20261123")


class TestLedgerSchemaRegression(unittest.TestCase):
    def test_associated_tests_strictly_list_of_strings(self):
        ledger_path = LAB_DIR / "a6-function-ledger.json"
        if not ledger_path.exists():
            self.skipTest("Private laboratory ledger not present on this machine")
        data = json.loads(ledger_path.read_text(encoding="utf-8"))
        funcs = data.get("functions", [])
        self.assertGreater(len(funcs), 0)
        bad = []
        for idx, fn in enumerate(funcs):
            at = fn.get("associated_tests")
            if not isinstance(at, list) or not all(isinstance(x, str) for x in at):
                bad.append((idx, fn.get("va"), type(at).__name__))
        self.assertEqual(bad, [], f"Non-list[str] associated_tests found: {bad[:5]}")

    def test_zero_char_joined_matrix_rows(self):
        for name in (
            "a6-r20-function-contract-test-matrix.json",
            "a6-r19-function-contract-test-matrix.json",
            "a6-r18-function-contract-test-matrix.json",
            "a6-r17-function-contract-test-matrix.json",
            "a6-r16-function-contract-test-matrix.json",
            "a6-r15-function-contract-test-matrix.json",
            "a6-r14-function-contract-test-matrix.json",
        ):
            p = LAB_DIR / name
            if p.exists():
                mat = json.loads(p.read_text(encoding="utf-8"))
                rows = mat.get("rows", [])
                self.assertGreater(len(rows), 0)
                char_joined = [
                    r.get("original_function")
                    for r in rows
                    if "; " in str(r.get("test", ""))
                    and len(str(r.get("test", "")).split("; ")[0]) == 1
                ]
                self.assertEqual(
                    char_joined,
                    [],
                    f"Char-joined test rows found in {name}: {char_joined[:5]}",
                )
                return
        self.skipTest("No private matrix JSON found on this machine")


if __name__ == "__main__":
    unittest.main()
