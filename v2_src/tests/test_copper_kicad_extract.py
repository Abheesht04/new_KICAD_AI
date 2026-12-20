from __future__ import annotations

import json
import pathlib
import subprocess
import tempfile
import unittest
from unittest import mock

from tools import copper_kicad_extract as extract


class CopperKicadExtractTests(unittest.TestCase):
    def test_explicit_kicad_roots_require_both_directories(self):
        with tempfile.TemporaryDirectory() as directory:
            root = pathlib.Path(directory)
            symbols = root / "symbols"
            footprints = root / "footprints"
            symbols.mkdir()
            footprints.mkdir()
            found = extract.discover_kicad_roots(symbols, footprints)
            self.assertEqual(found, (symbols.resolve(), footprints.resolve()))
            with self.assertRaises(extract.KicadExtractError):
                extract.discover_kicad_roots(symbols, None)

    def test_model_map_file_is_strict_and_supported(self):
        with tempfile.TemporaryDirectory() as directory:
            path = pathlib.Path(directory) / "models.json"
            path.write_text(json.dumps({
                "schema": "copper.model-maps", "schema_version": 1,
                "models": [{"model_id": "source.dc", "element": "voltage_source",
                            "pins": ["1", "2"], "use_intent_value": True}],
            }), encoding="utf-8")
            models = extract.load_model_map_file(path)
            self.assertEqual(models[0]["element"], "voltage_source")
            path.write_text(json.dumps({
                "schema": "copper.model-maps", "schema_version": 1,
                "models": [{"model_id": "source.dc", "element": "mosfet",
                            "pins": ["1", "2"], "use_intent_value": True}],
            }), encoding="utf-8")
            with self.assertRaises(extract.KicadExtractError):
                extract.load_model_map_file(path)

    def test_exact_kicad_pin_pad_match_enriches_catalogue_without_claiming_verification(self):
        with tempfile.TemporaryDirectory() as directory:
            root = pathlib.Path(directory)
            project = root / "project"
            project.mkdir()
            symbols = root / "symbols"
            footprints = root / "footprints"
            symbols.mkdir()
            footprints.mkdir()
            catalogue_path = root / "parts.json"
            catalogue_path.write_text(json.dumps({
                "schema": "copper.parts-json", "schema_version": 1,
                "parts": [{"id": "r1", "kind": "R", "symbol": "Device:R",
                           "footprint": "Resistor_SMD:R_0603_1608Metric"}],
            }), encoding="utf-8")

            def fake_run(command, **_kwargs):
                output = pathlib.Path(command[command.index("--out") + 1])
                output.parent.mkdir(parents=True, exist_ok=True)
                output.write_text(json.dumps({
                    "schema": "copper.kicad-catalogue-evidence", "schema_version": 1,
                    "parts": [{
                        "id": "r1", "symbol_found": True, "footprint_found": True,
                        "exact_number_mapping_candidate": True,
                        "proposed_pins": [
                            {"terminal": "1", "symbol_pin": "1", "footprint_pad": "1", "unit": 1, "body_style": 1},
                            {"terminal": "2", "symbol_pin": "2", "footprint_pad": "2", "unit": 1, "body_style": 1},
                        ],
                        "proposed_pin_specs": [{
                            "unit": 1, "body_style": 1, "symbol_pin": "1", "role": "passive",
                            "source": {"url": "kicad-library://pin", "document": "Device.kicad_sym", "status": "unverified"},
                        }],
                    }],
                }), encoding="utf-8")
                return subprocess.CompletedProcess(command, 0, "ok", "")

            with mock.patch.object(extract, "discover_kicad_roots", return_value=(symbols, footprints)), \
                 mock.patch.object(extract.subprocess, "run", side_effect=fake_run):
                enriched_path, report_path, summary = extract.resolve_catalogue_with_kicad(
                    pathlib.Path("/fake/copper"), catalogue_path, project
                )
            enriched = json.loads(enriched_path.read_text(encoding="utf-8"))
            part = enriched["parts"][0]
            self.assertEqual(len(part["pins"]), 2)
            self.assertEqual(part["pin_specs"][0]["role"], "passive")
            self.assertTrue(report_path.is_file())
            self.assertEqual(summary["counts"]["pin_maps_added"], 1)
            self.assertTrue(summary["inferred_mappings_are_unverified"])
            self.assertTrue(any("is not explicitly encoded" in note for note in summary["notes"]))

    def test_manus_context_is_compact_but_preserves_mapping_and_pin_roles(self):
        with tempfile.TemporaryDirectory() as directory:
            root = pathlib.Path(directory)
            project = root / "project"
            project.mkdir()
            enriched = root / "catalogue_enriched.json"
            evidence = root / "catalogue_asset_evidence.json"
            enriched.write_text(json.dumps({
                "schema": "copper.parts-json", "schema_version": 1,
                "parts": [{"id": "r1", "kind": "R", "symbol": "Device:R",
                           "footprint": "Resistor_SMD:R_0603_1608Metric",
                           "pins": [{"terminal": "1", "symbol_pin": "1", "footprint_pad": "1"}],
                           "pin_specs": [{"symbol_pin": "1", "role": "passive",
                                          "source": {"status": "unverified"}}]}],
            }), encoding="utf-8")
            evidence_payload = {
                "schema": "copper.kicad-catalogue-evidence", "schema_version": 1,
                "mapping_policy": "exact_unique_pin_number_to_pad_number_only",
                "mapping_is_unverified_inference": True,
                "parts": [{
                    "id": "r1", "symbol_id": "Device:R",
                    "footprint_id": "Resistor_SMD:R_0603_1608Metric",
                    "effective_symbol_id": "Device:R",
                    "effective_footprint_id": "Resistor_SMD:R_0603_1608Metric",
                    "symbol_found": True, "footprint_found": True,
                    "symbol_is_suggestion": False, "footprint_is_suggestion": False,
                    "explicit_mapping_valid": False, "exact_number_mapping_candidate": True,
                    "resolver_status": "INFERRED_UNVERIFIED",
                    "mapping_status": "INFERRED_UNVERIFIED",
                    "symbol_path": "C:/Program Files/KiCad/symbols/Device.kicad_sym",
                    "footprint_path": "C:/Program Files/KiCad/footprints/Resistor_SMD.pretty/R_0603.kicad_mod",
                    "symbol_pins": [{"number": "1", "name": "~", "electrical_type": "passive", "unit": 1, "body_style": 1}],
                    "footprint_pads": [{"number": "1", "type": "smd", "shape": "roundrect", "layers": "F.Cu F.Paste F.Mask", "x_nm": 1000, "y_nm": 2000, "size_x_nm": 500000}],
                    "proposed_pins": [{"terminal": "1", "symbol_pin": "1", "footprint_pad": "1", "unit": 1, "body_style": 1}],
                    "proposed_pin_specs": [{"unit": 1, "body_style": 1, "symbol_pin": "1", "role": "passive",
                                             "source": {"url": "kicad-library://pin", "document": "C:/Program Files/KiCad/Device.kicad_sym", "status": "unverified"}}],
                    "symbol_metadata": {"reference_prefix": "R", "footprint_default": "Resistor_SMD:R_0603_1608Metric",
                                        "footprint_filter": "R_*", "simulation": {"params": "large raw metadata"}},
                }],
            }
            evidence.write_text(json.dumps(evidence_payload), encoding="utf-8")

            compact_catalogue, compact_evidence = extract.prepare_manus_catalogue_context(
                enriched, evidence, project
            )
            compact = json.loads(compact_evidence.read_text(encoding="utf-8"))
            item = compact["parts"][0]
            self.assertTrue(compact["mapping_is_unverified_inference"])
            self.assertTrue(item["exact_number_mapping_candidate"])
            self.assertEqual(item["proposed_pins"][0]["footprint_pad"], "1")
            self.assertEqual(item["proposed_pin_specs"][0]["role"], "passive")
            self.assertNotIn("footprint_pads", item)
            self.assertNotIn("symbol_pins", item)
            self.assertNotIn("symbol_path", item)
            self.assertNotIn("simulation", item.get("symbol_metadata", {}))
            self.assertTrue(compact_catalogue.is_file())
            catalogue_context = json.loads(compact_catalogue.read_text(encoding="utf-8"))
            catalogue_part = catalogue_context["parts"][0]
            self.assertEqual(catalogue_part["pins"][0]["footprint_pad"], "1")
            self.assertEqual(catalogue_part["pin_specs"][0]["role"], "passive")
            self.assertNotIn("raw", catalogue_part)
            self.assertNotIn("document", catalogue_part["pin_specs"][0]["source"])
            self.assertIn("x_nm", json.loads(evidence.read_text(encoding="utf-8"))["parts"][0]["footprint_pads"][0])

    def test_ambiguous_mapping_is_not_materialized(self):
        with tempfile.TemporaryDirectory() as directory:
            root = pathlib.Path(directory)
            project = root / "project"
            project.mkdir()
            symbols = root / "symbols"
            footprints = root / "footprints"
            symbols.mkdir()
            footprints.mkdir()
            catalogue_path = root / "parts.json"
            catalogue_path.write_text(json.dumps({
                "schema": "copper.parts-json", "schema_version": 1,
                "parts": [{"id": "u1", "kind": "IC", "symbol": "Logic:IC", "footprint": "Package:QFP"}],
            }), encoding="utf-8")

            def fake_run(command, **_kwargs):
                output = pathlib.Path(command[command.index("--out") + 1])
                output.parent.mkdir(parents=True, exist_ok=True)
                output.write_text(json.dumps({"parts": [{
                    "id": "u1", "symbol_found": True, "footprint_found": True,
                    "exact_number_mapping_candidate": False,
                    "proposed_pins": [], "proposed_pin_specs": [],
                }]}), encoding="utf-8")
                return subprocess.CompletedProcess(command, 0, "ok", "")

            with mock.patch.object(extract, "discover_kicad_roots", return_value=(symbols, footprints)), \
                 mock.patch.object(extract.subprocess, "run", side_effect=fake_run):
                enriched_path, _report, summary = extract.resolve_catalogue_with_kicad(
                    pathlib.Path("/fake/copper"), catalogue_path, project
                )
            part = json.loads(enriched_path.read_text(encoding="utf-8"))["parts"][0]
            self.assertNotIn("pins", part)
            self.assertEqual(summary["counts"]["ambiguous_or_incomplete"], 1)


if __name__ == "__main__":
    unittest.main()
