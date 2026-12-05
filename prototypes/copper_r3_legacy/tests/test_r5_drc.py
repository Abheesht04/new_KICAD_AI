import json
import os
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
RULES = ROOT / "jlcpcb_rules.rules"
MAPPING = ROOT / "r5_rule_mapping.json"
FIXTURE = ROOT / "tests" / "fixtures" / "sample_resistor_lol"
sys.path.insert(0, str(ROOT / "tools"))
import r5_drc  # noqa: E402


SCHEMA = "https://schemas.kicad.org/drc.v1.json"


def kicad_report(violations=None, unconnected=None, parity=None, units="mm"):
    def complete_finding(finding, index):
        value = dict(finding)
        value.setdefault("description", f"fixture finding {index}")
        value.setdefault("severity", "error")
        value.setdefault("items", [])
        value["items"] = [
            {"description": f"fixture item {item_index}", "uuid": f"fixture-uuid-{index}-{item_index}", **item}
            for item_index, item in enumerate(value["items"])
        ]
        return value

    return {
        "$schema": SCHEMA,
        "source": "fixture.kicad_pcb",
        "date": "2026-12-04",
        "kicad_version": "9.0.6",
        "coordinate_units": units,
        "violations": [complete_finding(item, index) for index, item in enumerate(violations or [])],
        "unconnected_items": [complete_finding(item, index) for index, item in enumerate(unconnected or [])],
        "schematic_parity": [complete_finding(item, index) for index, item in enumerate(parity or [])],
    }


class R5MappingTests(unittest.TestCase):
    def test_full_rule_mapping_is_one_to_one_and_value_consistent(self):
        mapping, source = r5_drc.validate_mapping(RULES, MAPPING)
        self.assertEqual(len(source), 48)
        self.assertEqual(len(mapping["rules"]), 48)

    def test_mapping_groups_cover_expected_categories(self):
        mapping, _ = r5_drc.validate_mapping(RULES, MAPPING)
        groups = {group: 0 for group in r5_drc.VALID_GROUPS}
        for item in mapping["rules"]:
            groups[item["group"]] += 1
        self.assertEqual(groups, {
            "native_constraint": 20,
            "custom_rule": 14,
            "artifact_only": 12,
            "copper_dfm": 2,
        })


class R5DifferentialTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.mapping, _ = r5_drc.validate_mapping(RULES, MAPPING)

    def config_manifest(self):
        return {
            "schema": "copper.r5.drc-configuration",
            "schema_version": 1,
            "_runtime_integrity_verified": True,
            "selected_rules": [{"rule_id": "via_diameter_min"}],
            "native_constraints": {"min_via_diameter": {
                "threshold_matches_profile": True,
            }},
            "custom_rules": {"preserved_existing_count": 0, "generated_rule_ids": []},
            "ignored_rule_inventory": {
                "status": "PASS", "ignored_rule_ids": [], "drc_exclusion_count": 0,
            },
            "kicad_validation": {
                "status": "DRC_EXECUTED_WITHOUT_VIOLATIONS", "severity_scope_status": "PASS",
            },
        }

    def compare(self, copper_findings, report=None, config=None, tolerance=10_000):
        copper = {"schema": "copper.engineering-findings", "schema_version": 3,
                  "findings": copper_findings}
        report = report or kicad_report()
        config = config if config is not None else self.config_manifest()
        return r5_drc.compare_drc(copper, report, self.mapping, tolerance, config)

    def row(self, report, rule_id="via_diameter_min"):
        return next(item for item in report["results"] if item["rule_id"] == rule_id)

    def test_equivalent_via_diameter_agreement_matches_geometry_and_severity(self):
        result = self.compare([{
            "status": "FAIL", "severity": "ERROR", "rule_id": "via_diameter_min",
            "has_location": True, "x_nm": 1_000_000, "y_nm": 2_000_000,
        }], kicad_report([{
            "type": "via_diameter", "severity": "error",
            "pos": {"x": 1.0, "y": 2.0}, "items": [],
        }]))
        row = self.row(result)
        self.assertEqual(row["classification"], "AGREEMENT")
        self.assertTrue(row["scored"])
        self.assertEqual(result["score"]["eligible_rule_count"], 1)
        self.assertEqual(result["score"]["agreement_rate"], 1.0)

    def test_critical_false_negative_is_in_the_score_denominator(self):
        result = self.compare([{"status": "PASS", "rule_id": "via_diameter_min"}],
                              kicad_report([{
                                  "type": "via_diameter", "severity": "error",
                                  "pos": {"x": 0.1, "y": 0.2}, "items": [],
                              }]))
        row = self.row(result)
        self.assertEqual(row["classification"], "CRITICAL_FALSE_NEGATIVE")
        self.assertTrue(row["scored"])
        self.assertEqual(result["score"]["eligible_rule_count"], 1)
        self.assertEqual(result["score"]["agreement_count"], 0)
        self.assertEqual(result["score"]["agreement_rate"], 0.0)

    def test_false_positive_is_in_the_score_denominator(self):
        result = self.compare([{
            "status": "FAIL", "severity": "ERROR", "rule_id": "via_diameter_min",
            "has_location": True, "x_nm": 1_000_000, "y_nm": 2_000_000,
        }])
        row = self.row(result)
        self.assertEqual(row["classification"], "FALSE_POSITIVE")
        self.assertTrue(row["scored"])
        self.assertEqual(result["score"]["agreement_rate"], 0.0)

    def test_non_equivalent_rules_are_excluded_from_score(self):
        result = self.compare([])
        row = self.row(result, "trace_min_1oz_2l")
        self.assertEqual(row["classification"], "UNVERIFIED")
        self.assertFalse(row["scored"])
        self.assertEqual(result["score"]["eligible_rule_count"], 0)

    def test_candidate_matching_is_reciprocal_and_ambiguity_safe(self):
        result = self.compare([
            {"status": "FAIL", "severity": "ERROR", "rule_id": "via_diameter_min",
             "has_location": True, "x_nm": 1_000_000, "y_nm": 2_000_000},
            {"status": "FAIL", "severity": "ERROR", "rule_id": "via_diameter_min",
             "has_location": True, "x_nm": 1_005_000, "y_nm": 2_000_000},
        ], kicad_report([{
            "type": "via_diameter", "severity": "error", "pos": {"x": 1.0025, "y": 2.0}, "items": [],
        }]), tolerance=10_000)
        row = self.row(result)
        self.assertEqual(row["classification"], "UNVERIFIED")
        self.assertFalse(row["scored"])
        self.assertGreater(row["ambiguous_candidate_count"], 0)

    def test_excluded_kicad_finding_is_not_misreported_as_false_negative(self):
        result = self.compare([{"status": "PASS", "rule_id": "via_diameter_min"}],
                              kicad_report([{
                                  "type": "via_diameter", "severity": "error", "excluded": True,
                                  "pos": {"x": 0.1, "y": 0.2}, "items": [],
                              }]))
        row = self.row(result)
        self.assertEqual(row["classification"], "UNVERIFIED")
        self.assertFalse(row["scored"])
        self.assertEqual(result["exclusion_counts"]["EXCLUDED_KICAD_FINDING"], 1)

    def test_unconnected_and_schematic_parity_are_separate_domains(self):
        result = self.compare([{"status": "PASS", "rule_id": "via_diameter_min"}],
                              kicad_report([], unconnected=[{"type": "unconnected_items", "severity": "error"}],
                                           parity=[{"type": "schematic_parity", "severity": "warning"}]))
        row = self.row(result)
        self.assertEqual(row["classification"], "AGREEMENT")
        self.assertEqual(result["kicad_domains"]["unconnected_items"], 1)
        self.assertEqual(result["kicad_domains"]["schematic_parity"], 1)
        self.assertEqual(result["kicad_domains"]["active_board_violations"], 0)

    def test_layer_and_net_are_compared_when_both_sources_provide_them(self):
        result = self.compare([{
            "status": "FAIL", "severity": "ERROR", "rule_id": "via_diameter_min",
            "has_location": True, "x_nm": 1_000_000, "y_nm": 2_000_000,
            "layer": "F.Cu", "net_a": "VCC", "net_b": None,
        }], kicad_report([{
            "type": "via_diameter", "severity": "error", "pos": {"x": 1.0, "y": 2.0},
            "items": [{"layer": "F.Cu", "net": "VCC"}],
        }]))
        row = self.row(result)
        self.assertEqual(row["dimensions"][0]["layer_match"], "MATCH")
        self.assertEqual(row["dimensions"][0]["net_match"], "MATCH")
        self.assertEqual(row["classification"], "AGREEMENT")

    def test_context_mismatch_counts_as_a_comparable_disagreement(self):
        result = self.compare([{
            "status": "FAIL", "severity": "ERROR", "rule_id": "via_diameter_min",
            "has_location": True, "x_nm": 1_000_000, "y_nm": 2_000_000, "layer": "F.Cu",
        }], kicad_report([{
            "type": "via_diameter", "severity": "error", "pos": {"x": 1.0, "y": 2.0},
            "items": [{"layer": "B.Cu"}],
        }]))
        row = self.row(result)
        self.assertEqual(row["classification"], "RULE_MISMATCH_GEOMETRY_CONTEXT")
        self.assertTrue(row["scored"])
        self.assertEqual(result["score"]["agreement_rate"], 0.0)

    def test_uuid_pair_can_match_without_geometry(self):
        result = self.compare([{
            "status": "FAIL", "severity": "ERROR", "rule_id": "via_diameter_min",
            "object_uuid_a": "uuid-a", "object_uuid_b": "uuid-b", "has_location": False,
        }], kicad_report([{
            "type": "via_diameter", "severity": "error",
            "items": [{"uuid": "uuid-a"}, {"uuid": "uuid-b"}],
        }]))
        row = self.row(result)
        self.assertEqual(row["classification"], "AGREEMENT")
        self.assertTrue(row["scored"])
        self.assertTrue(row["dimensions"][0]["uuid_match"])

    def test_axis_aligned_tolerance_matches_native_contract(self):
        self.assertTrue(r5_drc._distance_within((0, 0), (10, 10), 10))
        self.assertFalse(r5_drc._distance_within((0, 0), (11, 0), 10))
        self.assertFalse(r5_drc._distance_within((0, 0), (0, 11), 10))

    def test_finding_and_affected_item_schema_is_checked_before_scoring(self):
        report = kicad_report([{"type": "via_diameter", "severity": "error", "items": [{"uuid": "u"}]}])
        report["violations"][0]["items"][0].pop("description")
        ok, reason = r5_drc.validate_kicad_report(report)
        self.assertFalse(ok)
        self.assertIn("description", reason)
        report = kicad_report([{"type": "via_diameter", "severity": "error", "items": [],
                                "pos": {"x": 2000.0, "y": 0.0}}])
        ok, reason = r5_drc.validate_kicad_report(report)
        self.assertFalse(ok)
        self.assertIn("native geometry range", reason)

    def test_optional_kicad_metadata_is_schema_validated(self):
        report = kicad_report()
        report["included_severities"] = ["error"]
        ok, reason = r5_drc.validate_kicad_report(report)
        self.assertFalse(ok)
        self.assertIn("incomplete severity scope", reason)
        report["included_severities"] = ["error", "warning", "exclusion"]
        report["ignored_checks"] = [{"key": "clearance"}]
        ok, reason = r5_drc.validate_kicad_report(report)
        self.assertFalse(ok)
        self.assertIn("key and description", reason)

    def test_unavailable_severity_is_unverified_not_scored(self):
        result = self.compare([{
            "status": "FAIL", "severity": "ERROR", "rule_id": "via_diameter_min",
            "has_location": True, "x_nm": 1_000_000, "y_nm": 2_000_000,
        }], kicad_report([{
            "type": "via_diameter", "severity": "unrecognized", "pos": {"x": 1.0, "y": 2.0}, "items": [],
        }]))
        row = self.row(result)
        self.assertEqual(row["classification"], "UNVERIFIED")
        self.assertFalse(row["scored"])

    def test_ignored_rule_inventory_prevents_scoring(self):
        config = self.config_manifest()
        config["ignored_rule_inventory"]["ignored_rule_ids"] = ["via_diameter"]
        result = self.compare([{"status": "PASS", "rule_id": "via_diameter_min"}], config=config)
        row = self.row(result)
        self.assertEqual(row["classification"], "UNVERIFIED")

    def test_missing_runtime_integrity_flag_prevents_scoring(self):
        config = self.config_manifest()
        config.pop("_runtime_integrity_verified")
        result = self.compare([{"status": "PASS", "rule_id": "via_diameter_min"}], config=config)
        self.assertEqual(self.row(result)["classification"], "UNVERIFIED")

    def test_stricter_native_threshold_is_not_scored_as_equivalent(self):
        config = self.config_manifest()
        config["native_constraints"]["min_via_diameter"]["threshold_matches_profile"] = False
        result = self.compare([{"status": "PASS", "rule_id": "via_diameter_min"}], config=config)
        self.assertEqual(self.row(result)["classification"], "UNVERIFIED")

    def test_preexisting_custom_rules_prevent_unproven_isolation(self):
        config = self.config_manifest()
        config["custom_rules"]["preserved_existing_count"] = 1
        result = self.compare([{"status": "PASS", "rule_id": "via_diameter_min"}], config=config)
        self.assertEqual(self.row(result)["classification"], "UNVERIFIED")

    def test_not_applicable_is_reported_and_excluded(self):
        result = self.compare([{"status": "NOT_APPLICABLE", "rule_id": "via_diameter_min"}])
        row = self.row(result)
        self.assertEqual(row["classification"], "NOT_APPLICABLE")
        self.assertFalse(row["scored"])

    def test_missing_geometry_does_not_become_false_positive(self):
        result = self.compare([{
            "status": "FAIL", "severity": "ERROR", "rule_id": "via_diameter_min", "has_location": False,
        }], kicad_report([{
            "type": "via_diameter", "severity": "error", "items": [],
        }]))
        row = self.row(result)
        self.assertEqual(row["classification"], "UNVERIFIED")
        self.assertFalse(row["scored"])

    def test_coordinate_conversion_uses_decimal_ties_away_from_zero(self):
        self.assertEqual(r5_drc._coordinate_to_nm("0.0000005", "mm"), 1)
        self.assertEqual(r5_drc._coordinate_to_nm("-0.0000005", "mm"), -1)
        self.assertIsNone(r5_drc._coordinate_to_nm(float("nan"), "mm"))
        self.assertIsNone(r5_drc._coordinate_to_nm(True, "mm"))

    def test_invalid_kicad_schema_is_rejected(self):
        report = kicad_report()
        report["$schema"] = "unknown"
        with self.assertRaises(ValueError):
            self.compare([{"status": "PASS", "rule_id": "via_diameter_min"}], report)


class R5ConfigurationTests(unittest.TestCase):
    def make_args(self, out_dir, cli=None):
        board = FIXTURE / "sample_resistor_lol.kicad_pcb"
        return type("Args", (), {
            "board": str(board), "rules": str(RULES), "mapping": str(MAPPING),
            "out_dir": str(out_dir), "copper_oz": "1", "edge": "routed",
            "mask_color": "standard", "kicad_cli": cli,
        })()

    def test_malformed_ignored_rule_inventory_fails_closed(self):
        config = R5DifferentialTests().config_manifest()
        config["ignored_rule_inventory"]["ignored_rule_ids"] = {"not": "an array"}
        # The public scoring gate must reject corrupt evidence, not throw an incidental TypeError.
        ok, reason = r5_drc.configuration_rule_status(
            {"rule_id": "via_diameter_min", "native_project_key": "min_via_diameter"}, config
        )
        self.assertFalse(ok)
        self.assertIn("malformed", reason)

    @unittest.skipIf(os.name == "nt", "POSIX executable fixture is used for this local acceptance test")
    def test_unrelated_staged_project_change_invalidates_manifest(self):
        with tempfile.TemporaryDirectory(prefix="copper-r5-tamper-") as temp:
            temp_path = Path(temp)
            fake_cli = temp_path / "fake-kicad-cli"
            fake_cli.write_text("""#!/usr/bin/env python3
import json, pathlib, sys
if sys.argv[1:] == ['--version']:
    print('9.0.6')
    raise SystemExit(0)
out = pathlib.Path(sys.argv[sys.argv.index('--output') + 1])
out.write_text(json.dumps({
 '$schema': 'https://schemas.kicad.org/drc.v1.json',
 'source': pathlib.Path(sys.argv[-1]).name, 'date': '2026-12-04', 'kicad_version': '9.0.6',
 'coordinate_units': 'mm', 'violations': [], 'unconnected_items': [], 'schematic_parity': []
}))
raise SystemExit(0)
""", encoding="utf-8")
            fake_cli.chmod(0o755)
            result = r5_drc.configure_board(self.make_args(temp_path / "out", str(fake_cli)))
            manifest = json.loads(Path(result["manifest"]).read_text(encoding="utf-8"))
            staged_project = Path(manifest["artifacts"]["staged_project"])
            data = json.loads(staged_project.read_text(encoding="utf-8"))
            data["board"]["design_settings"]["unexpected_extra"] = True
            staged_project.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")
            manifest["artifacts"]["staged_project_sha256"] = r5_drc.sha256_file(staged_project)
            with self.assertRaisesRegex(ValueError, "outside the native design-rule thresholds"):
                r5_drc.verify_configuration_artifacts(
                    manifest, RULES, MAPPING, Path(manifest["kicad_validation"]["drc_json"])
                )

    def test_configuration_is_staged_and_original_project_is_unchanged(self):
        board = FIXTURE / "sample_resistor_lol.kicad_pcb"
        project = FIXTURE / "sample_resistor_lol.kicad_pro"
        before_board = r5_drc.sha256_file(board)
        before_project = r5_drc.sha256_file(project)
        with tempfile.TemporaryDirectory(prefix="copper-r5-config-") as temp:
            result = r5_drc.configure_board(self.make_args(Path(temp) / "out"))
            manifest = json.loads(Path(result["manifest"]).read_text(encoding="utf-8"))
            stage = Path(result["stage"])
            self.assertTrue((stage / board.name).is_file())
            self.assertTrue((stage / project.name).is_file())
            self.assertTrue((stage / "sample_resistor_lol.kicad_dru").is_file())
            self.assertEqual(manifest["kicad_validation"]["status"], "NOT_RUN")
            self.assertEqual(manifest["process"]["copper_layers"], 2)
            self.assertEqual(manifest["ignored_rule_inventory"]["status"], "PASS")
            self.assertEqual(r5_drc.sha256_file(board), before_board)
            self.assertEqual(r5_drc.sha256_file(project), before_project)

    @unittest.skipIf(os.name == "nt", "POSIX executable fixture is used for this local acceptance test")
    def test_cli_execution_manifest_is_reproducible_and_verifiable(self):
        with tempfile.TemporaryDirectory(prefix="copper-r5-cli-") as temp:
            temp_path = Path(temp)
            fake_cli = temp_path / "fake-kicad-cli"
            fake_cli.write_text("""#!/usr/bin/env python3
import json, pathlib, sys
if sys.argv[1:] == ['--version']:
    print('9.0.6')
    raise SystemExit(0)
out = pathlib.Path(sys.argv[sys.argv.index('--output') + 1])
out.write_text(json.dumps({
 '$schema': 'https://schemas.kicad.org/drc.v1.json',
 'source': pathlib.Path(sys.argv[-1]).name, 'date': '2026-12-04', 'kicad_version': '9.0.6',
 'coordinate_units': 'mm', 'violations': [], 'unconnected_items': [], 'schematic_parity': []
}))
raise SystemExit(0)
""", encoding="utf-8")
            fake_cli.chmod(0o755)
            result = r5_drc.configure_board(self.make_args(temp_path / "out", str(fake_cli)))
            manifest = json.loads(Path(result["manifest"]).read_text(encoding="utf-8"))
            self.assertEqual(manifest["kicad_validation"]["status"], "DRC_EXECUTED_WITHOUT_VIOLATIONS")
            self.assertEqual(manifest["kicad_validation"]["severity_scope_status"], "PASS")
            self.assertTrue(manifest["kicad_validation"]["log_sha256"])
            self.assertTrue(manifest["kicad_validation"]["cli_executable_sha256"])
            r5_drc.verify_configuration_artifacts(manifest, RULES, MAPPING,
                                                  Path(manifest["kicad_validation"]["drc_json"]))
            self.assertTrue(manifest["_runtime_integrity_verified"])
            # A changed report must invalidate the evidence bundle.
            report_path = Path(manifest["kicad_validation"]["drc_json"])
            report_path.write_text("{}", encoding="utf-8")
            with self.assertRaises(ValueError):
                r5_drc.verify_configuration_artifacts(manifest, RULES, MAPPING, report_path)


if __name__ == "__main__":
    unittest.main(verbosity=2)
