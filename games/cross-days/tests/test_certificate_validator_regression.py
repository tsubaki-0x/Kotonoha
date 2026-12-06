#!/usr/bin/env python3
"""Regression & Semantic Negative-Control Tests for Individual Function Certificates (A6-R19 + A6-R20).

Strictly uses unittest assertions (ZERO bare `assert`, 100% immune to `python -O`).
Covers:
  - 1 positive valid v2.0.0 certificate test
  - 9 negative rejection tests (CERT-NEG-1..CERT-NEG-9):
      * CERT-NEG-1: Rejects subsystem-bulk promotion justification
      * CERT-NEG-2: Rejects bare generic test suite name without specific case/assertion
      * CERT-NEG-3: Rejects VA-range-only & round-passage justifications
      * CERT-NEG-4: Rejects missing evidence file, empty limitations, and U5 on excluded feature
      * CERT-NEG-5: Rejects cross-address evidence mismatch (0x4079e0.c used for VA 0x423700)
      * CERT-NEG-6: Rejects wrong canonical binary_sha256
      * CERT-NEG-7: Rejects duplicate (ref_id, binary, va) keys in JSONL
      * CERT-NEG-8: Rejects U5 without semantic_review_state == INTEGRATION_VERIFIED or with placeholder FUN_*
      * CERT-NEG-9: Rejects templated boilerplate contract or generic inputs/outputs claimed as SEMANTICALLY_VERIFIED
  - 1 live validation of `validation-certificates/function-certificates.jsonl`
"""
from __future__ import annotations

import hashlib
import importlib.util
import json
import pathlib
import tempfile
import unittest

LAB = pathlib.Path(r"D:\Dev\_research\CrossDays-Laboratory-20261123")
VAL_SCRIPT = LAB / "validation-certificates" / "validate_certificates.py"
SCHEMA_PATH = LAB / "validation-certificates" / "certificate-schema.json"
LIVE_JSONL = LAB / "validation-certificates" / "function-certificates.jsonl"


def load_validator():
    spec = importlib.util.spec_from_file_location("validate_certificates", VAL_SCRIPT)
    if spec is None or spec.loader is None:
        raise RuntimeError("Cannot import certificate validator")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def make_valid_cert() -> dict:
    ev_rel = "re-evidence/a6r8-decompile-all/crossdays-exe/functions/0x4079e0.c"
    ev_bytes = (LAB / ev_rel).read_bytes()
    ev_sha = hashlib.sha256(ev_bytes).hexdigest()
    return {
        "ref_id": "REF-EXE-JP-585K",
        "binary": "CrossDays.exe",
        "binary_sha256": "20b55999203275a0c89e2cc56c0456bcf18f12e717f3dd6bda492701fd7f530c",
        "rva": "0x79e0",
        "va": "0x4079e0",
        "subsystem": "SUB-01",
        "function_identity": "WindowManager::ApplyWindowMode_0x4079e0",
        "original_contract": "Reads Config.DAT WindowMode and switches Win32 window style between borderless fullscreen (0x90000000) and windowed (0x90ca0000) with SetWindowPos.",
        "binary_evidence": ev_rel,
        "asm_or_pseudocode_ref": "0x4079e0.c:L13-L59 (GetWindowLongA/SetWindowLongA/SetWindowPos)",
        "inputs": "int modeFlag (0=windowed, 1=fullscreen), HWND DAT_0048b724",
        "outputs": "BOOL status (1 on success)",
        "preconditions": "Valid main window handle and initialized display metrics.",
        "postconditions": "Window style and bounds match requested fullscreen/windowed mode.",
        "states_and_side_effects": "Updates Win32 style bits, client rect, and fullscreen global flag DAT_0048b860.",
        "independent_validation_method": "Direct Ghidra 12.2 .c body review + CrossDaysGameRuntime fullscreen/windowed toggle test.",
        "port_implementation_or_infra_equiv": "CrossDaysGameRuntime::ApplyWindowModeAndResolution via SDL_SetWindowFullscreen/SDL_SetWindowSize",
        "executed_test_case": "CrossDays.A6R18EquivalenceAndStabilityTests (Suite 1: 4-grid resolution & fullscreen toggle)",
        "result": "PASS",
        "limitations": "Automated suite uses SDL_VIDEO_DRIVER=dummy; real Windows OS DPI/fullscreen requires human GPU QA.",
        "previous_maturity": "U4",
        "proposed_maturity": "U5",
        "promotion_justification": "Verified line-by-line from 0x4079e0.c:L13-L68 and covered by live fullscreen/windowed CTest.",
        "semantic_review_state": "INTEGRATION_VERIFIED",
        "evidence_sha256": ev_sha,
        "evidence_line_range": "L13-L59",
        "review_method": "direct_c_body_inspection_and_ctest_verification",
        "tested_binary_id": "CrossDaysA6R18EquivalenceAndStabilityTests.exe",
        "build_config": "Release /DNDEBUG",
        "exercised_path": "CrossDaysGameRuntime::ApplyWindowModeAndResolution -> SDL_SetWindowFullscreen",
        "applicability_status": "specific_contracts_to_reproduce",
    }


class TestCertificateValidatorRegression(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.mod = load_validator()
        cls.schema = json.loads(SCHEMA_PATH.read_text(encoding="utf-8"))

    def test_valid_certificate_passes(self) -> None:
        errs = self.mod.validate_certificate(make_valid_cert(), self.schema, LAB)
        self.assertEqual(errs, [], f"Valid certificate unexpectedly failed: {errs}")

    def test_cert_neg_1_rejects_subsystem_bulk_promotion(self) -> None:
        bad = make_valid_cert()
        bad["promotion_justification"] = "Promoted by subsystem membership because all functions in SUB-01 passed."
        errs = self.mod.validate_certificate(bad, self.schema, LAB)
        self.assertTrue(len(errs) >= 1, "Expected subsystem-bulk promotion to be rejected")

    def test_cert_neg_2_rejects_bare_generic_suite_name(self) -> None:
        bad = make_valid_cert()
        bad["executed_test_case"] = "CrossDays.A6R17FinalWaveClosureTests"
        errs = self.mod.validate_certificate(bad, self.schema, LAB)
        self.assertTrue(any("bare generic suite name" in e for e in errs), f"Unexpected errors: {errs}")

    def test_cert_neg_3_rejects_va_range_only_and_round_passage(self) -> None:
        bad = make_valid_cert()
        bad["promotion_justification"] = "VA range 0x401000..0x407fff"
        errs = self.mod.validate_certificate(bad, self.schema, LAB)
        self.assertTrue(any("VA range" in e for e in errs), f"Unexpected errors: {errs}")
        bad2 = make_valid_cert()
        bad2["promotion_justification"] = "Carried over from A6-R14 round passage."
        errs2 = self.mod.validate_certificate(bad2, self.schema, LAB)
        self.assertTrue(any("round passage" in e for e in errs2), f"Unexpected errors: {errs2}")

    def test_cert_neg_4_rejects_missing_evidence_empty_limitations_and_excluded_u5(self) -> None:
        bad = make_valid_cert()
        bad["binary_evidence"] = "re-evidence/nonexistent_0xdeadbeef.c"
        bad["limitations"] = "none"
        bad["applicability_status"] = "owner_excluded_feature"
        errs = self.mod.validate_certificate(bad, self.schema, LAB)
        self.assertTrue(any("does not exist" in e for e in errs), f"Missing file not caught: {errs}")
        self.assertTrue(any("limitations" in e for e in errs), f"Short limitations not caught: {errs}")
        self.assertTrue(any("non-applicable/excluded" in e for e in errs), f"Excluded U5 not caught: {errs}")

    def test_cert_neg_5_rejects_cross_address_evidence_mismatch(self) -> None:
        bad = make_valid_cert()
        bad["va"] = "0x423700"
        bad["rva"] = "0x23700"
        errs = self.mod.validate_certificate(bad, self.schema, LAB)
        self.assertTrue(any("cross-address evidence mismatch" in e for e in errs), f"Cross-address not caught: {errs}")

    def test_cert_neg_6_rejects_wrong_canonical_binary_sha256(self) -> None:
        bad = make_valid_cert()
        bad["binary_sha256"] = "a" * 64
        errs = self.mod.validate_certificate(bad, self.schema, LAB)
        self.assertTrue(any("binary_sha256 mismatch" in e for e in errs), f"Wrong binary hash not caught: {errs}")

    def test_cert_neg_7_rejects_duplicate_ref_id_va_in_jsonl(self) -> None:
        c = make_valid_cert()
        with tempfile.TemporaryDirectory(prefix="cd_cert_dup_") as td:
            p = pathlib.Path(td) / "dup.jsonl"
            p.write_text(json.dumps(c) + "\n" + json.dumps(c) + "\n", encoding="utf-8")
            res = self.mod.validate_jsonl_file(p, SCHEMA_PATH, LAB)
            self.assertFalse(res["ok"], "Duplicate (ref_id, binary, va) should fail validation")
            flat = " ".join(e for item in res["sample_errors"] for e in item.get("errors", []))
            self.assertIn("duplicate certificate key", flat)

    def test_cert_neg_8_rejects_u5_without_integration_verified_or_with_placeholder(self) -> None:
        bad = make_valid_cert()
        bad["semantic_review_state"] = "SEMANTIC_REVIEW_PENDING"
        errs = self.mod.validate_certificate(bad, self.schema, LAB)
        self.assertTrue(any("INTEGRATION_VERIFIED" in e for e in errs), f"Missing INTEGRATION_VERIFIED not caught: {errs}")
        bad2 = make_valid_cert()
        bad2["function_identity"] = "0x4079e0 (FUN_004079e0)"
        errs2 = self.mod.validate_certificate(bad2, self.schema, LAB)
        self.assertTrue(any("placeholder function_identity" in e for e in errs2), f"Placeholder FUN_* U5 not caught: {errs2}")

    def test_cert_neg_9_rejects_templated_contract_and_generic_io_when_verified(self) -> None:
        bad = make_valid_cert()
        bad["proposed_maturity"] = "U4"
        bad["semantic_review_state"] = "SEMANTICALLY_VERIFIED"
        bad["original_contract"] = "Re-audited SUB-01 procedure: internal helper."
        bad["inputs"] = "N/A"
        bad["outputs"] = "various"
        errs = self.mod.validate_certificate(bad, self.schema, LAB)
        self.assertTrue(any("templated boilerplate" in e for e in errs), f"Template not caught: {errs}")
        self.assertTrue(any("generic inputs" in e for e in errs), f"Generic inputs not caught: {errs}")
        self.assertTrue(any("generic outputs" in e for e in errs), f"Generic outputs not caught: {errs}")

    def test_r21_rejects_wrong_reference_and_rva(self) -> None:
        bad = make_valid_cert()
        bad["ref_id"] = "REF-DLL-MENU-JP-159K"
        bad["rva"] = "0x1"
        errs = self.mod.validate_certificate(bad, self.schema, LAB)
        self.assertTrue(errs)
        self.assertTrue(any("ref" in e.lower() for e in errs), errs)
        self.assertTrue(any("rva" in e.lower() for e in errs), errs)

    def test_r21_rejects_numeric_address_duplicate(self) -> None:
        c = make_valid_cert()
        c2 = dict(c, va="0x004079e0", rva="0x000079e0")
        with tempfile.TemporaryDirectory(prefix="cd_cert_r21_") as td:
            p = pathlib.Path(td) / "dup.jsonl"
            p.write_text(json.dumps(c) + "\n" + json.dumps(c2) + "\n", encoding="utf-8")
            res = self.mod.validate_jsonl_file(p, SCHEMA_PATH, LAB)
            self.assertFalse(res["ok"])
            flat = " ".join(e for item in res["sample_errors"] for e in item.get("errors", []))
            self.assertIn("duplicate certificate key", flat)

    def test_live_function_certificates_jsonl_is_valid(self) -> None:
        if not LIVE_JSONL.exists():
            self.fail(f"Live certificate file missing: {LIVE_JSONL}")
        res = self.mod.validate_jsonl_file(LIVE_JSONL, SCHEMA_PATH, LAB)
        self.assertTrue(res["ok"], f"Live certificate validation failed: {res.get('sample_errors', [])[:5]}")
        self.assertGreaterEqual(res["total_certificates"], 418)


if __name__ == "__main__":
    unittest.main()
