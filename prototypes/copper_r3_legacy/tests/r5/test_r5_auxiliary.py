#!/usr/bin/env python3
from __future__ import annotations

import importlib.util
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def load_module(name: str, path: Path):
    spec = importlib.util.spec_from_file_location(name, path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Could not load {path}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


corpus = load_module("r5_corpus", ROOT / "tools" / "r5_corpus.py")
ngspice = load_module("r5_ngspice_suite", ROOT / "tests" / "ngspice" / "r5" / "run_ngspice_suite.py")


class CorpusManifestTests(unittest.TestCase):
    def test_example_manifest_schema_is_valid(self):
        manifest = {
            "schema": "copper.r5.board-corpus", "schema_version": 1,
            "boards": [{
                "id": "owned_board", "board": "boards/board.kicad_pcb",
                "source": "internal source revision abc123", "license": "Proprietary owner-authorized",
                "copper_oz": "1", "edge": "routed", "mask_color": "standard",
            }],
        }
        self.assertEqual(len(corpus.require_manifest(manifest)), 1)

    def test_manifest_rejects_missing_license_provenance(self):
        manifest = {
            "schema": "copper.r5.board-corpus", "schema_version": 1,
            "boards": [{
                "id": "board", "board": "board.kicad_pcb", "source": "",
                "license": "", "copper_oz": "1", "edge": "routed",
                "mask_color": "standard",
            }],
        }
        with self.assertRaises(ValueError):
            corpus.require_manifest(manifest)

    def test_manifest_rejects_duplicate_ids(self):
        row = {
            "id": "duplicate", "board": "board.kicad_pcb", "source": "source",
            "license": "MIT", "copper_oz": "1", "edge": "routed",
            "mask_color": "standard",
        }
        with self.assertRaises(ValueError):
            corpus.require_manifest({
                "schema": "copper.r5.board-corpus", "schema_version": 1,
                "boards": [row, dict(row)],
            })


class NgspiceOutputTests(unittest.TestCase):
    def test_reference_mismatch_is_not_hidden_by_solver_agreement(self):
        row = {
            "ngspice_v": 2.0, "ngspice_expected_pass": False,
            "cross_tool_abs_tolerance_v": 1e-6,
            "cross_tool_relative_tolerance": 1e-4,
        }
        native = {"actual_v": 2.0, "status": "PASS"}
        result = ngspice.compare_native_and_ngspice(row, native)
        self.assertTrue(result["solver_agreement"])
        self.assertFalse(result["reference_agreement"])
        self.assertEqual(result["status"], "REFERENCE_MISMATCH")

    def test_solver_disagreement_is_separate_from_reference_status(self):
        row = {
            "ngspice_v": 2.2, "ngspice_expected_pass": True,
            "cross_tool_abs_tolerance_v": 1e-6,
            "cross_tool_relative_tolerance": 1e-4,
        }
        native = {"actual_v": 2.0, "status": "PASS"}
        result = ngspice.compare_native_and_ngspice(row, native)
        self.assertTrue(result["reference_agreement"])
        self.assertFalse(result["solver_agreement"])
        self.assertEqual(result["status"], "SOLVER_DISAGREEMENT")

    def test_print_output_voltage_is_parsed(self):
        self.assertAlmostEqual(ngspice.extract_voltage("v(vout) = 3.000000e+00\n", "VOUT"), 3.0)

    def test_unparsed_or_nonfinite_result_is_rejected(self):
        with self.assertRaises(ValueError):
            ngspice.extract_voltage("No. of Data Rows : 1\n", "VOUT")
        with self.assertRaises(ValueError):
            ngspice.extract_voltage("v(vout) = nan\n", "VOUT")


if __name__ == "__main__":
    unittest.main(verbosity=2)
