#!/usr/bin/env python3
"""Synthetic unit tests for Cross Days deterministic KTRF compiler."""
from __future__ import annotations

import struct
import unittest

import build_cross_days_ktrf as compiler


def make_synthetic_ir() -> dict:
    return {
        "schema_version": 1,
        "source_binary": "SYNTHETIC",
        "profile_id": "overflow.cross-days",
        "profile_version": "1.0.0",
        "counted_script_max": 2,
        "op_script_count": 0,
        "route_names": ["01-00"],
        "start_coordinate": {"route": 0, "scene": 0, "scene_key": "01/01-00-A00"},
        "feeling_flags": ["999", "998", "000", "997"],
        "endings_ini": {str(i): f"System/Title/end_{i:02d}.png" for i in range(23)},
        "sp_checkpoints": {"SP100": {"route": 0, "scene": 0, "scene_key": "01/01-00-A00"}},
        "replay_keys": ["REP03_3A_Y00"],
        "nodes": [
            {"route": 0, "route_name": "01-00", "scene": 0, "scene_key": "01/01-00-A00", "counted_in_progress": True, "in_script_gpk": True},
            {"route": 0, "route_name": "01-00", "scene": 1, "scene_key": "01/01-00-A01", "counted_in_progress": True, "in_script_gpk": True},
        ],
        "next_transitions": [
            {
                "src_route": 0, "src_scene": 0, "src_key": "01/01-00-A00", "priority": 0,
                "conds": [{"kind": "cmp", "sym": ["choice"], "op": "==", "rhs": 0}],
                "effects": [
                    ["checkpoint", "SP100", "01/01-00-A00"],
                    ["feeling", "999", 2, "01/01-00-A00"],
                    ["set_session_int", "SCENE", 1],
                ],
                "terminal": False, "dst_route": 0, "dst_scene": 1, "dst_script": "01/01-00-A01",
            },
            {
                "src_route": 0, "src_scene": 0, "src_key": "01/01-00-A00", "priority": 1,
                "conds": [{"kind": "cmp", "sym": ["choice"], "op": "!=", "rhs": 0}],
                "effects": [
                    ["register_ending", 0],
                    ["set_global_bool", "REP03_3A_Y00", 1],
                    ["clear_session"],
                    ["set_session_int", "ROOT", -1],
                ],
                "terminal": True, "dst_route": -1, "dst_scene": -1, "dst_script": "",
            },
            {
                "src_route": 0, "src_scene": 1, "src_key": "01/01-00-A01", "priority": 0,
                "conds": [],
                "effects": [["register_ending", 1], ["clear_session"], ["set_session_int", "ROOT", -1]],
                "terminal": True, "dst_route": -1, "dst_scene": -1, "dst_script": "",
            },
        ],
        "back_transitions": [
            {
                "src_route": 0, "src_scene": 1, "src_key": "01/01-00-A01", "priority": 0,
                "conds": [],
                "effects": [["set_session_int", "SCENE", 0]],
                "terminal": False, "dst_route": 0, "dst_scene": 0, "dst_script": "01/01-00-A00",
            },
        ],
    }


class TestCrossDaysKtrfCompiler(unittest.TestCase):
    def test_deterministic_two_runs_identical_sha256(self) -> None:
        ir = make_synthetic_ir()
        b1, s1 = compiler.compile_ir_to_ktrf(ir)
        b2, s2 = compiler.compile_ir_to_ktrf(ir)
        self.assertEqual(b1, b2)
        self.assertEqual(s1["sha256"], s2["sha256"])
        self.assertEqual(b1[:4], b"KTRF")
        sec_count = struct.unpack_from("<I", b1, 16)[0]
        self.assertEqual(sec_count, 16)
        self.assertEqual(s1["endings"], 23)
        self.assertEqual(s1["choices"], 1)
        self.assertEqual(s1["hooks"], 2)
        self.assertEqual(s1["sp_checkpoints"], 1)
        self.assertEqual(s1["back_rules"], 1)


if __name__ == "__main__":
    unittest.main()
