import json
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "tools" / "r5_drc.py"
RULES = ROOT / "jlcpcb_rules.rules"
MAPPING = ROOT / "r5_rule_mapping.json"
FIXTURE = ROOT / "tests" / "fixtures" / "sample_resistor_lol"

sys.path.insert(0, str(ROOT / "tools"))
import r5_drc  # noqa: E402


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
            "selected_rules": [{"rule_id": "via_diameter_min"}],
            "native_constraints": {"min_via_diameter": {
                "threshold_matches_profile": True,
            }},
            "custom_rules": {"preserved_existing_count": 0, "generated_rule_ids": []},
            "kicad_validation": {"status": "DRC_EXECUTED_WITHOUT_VIOLATIONS"},
        }

    def test_equivalent_via_diameter_agreement_matches_geometry_and_severity(self):
        copper = {
            "schema": "copper.engineering-findings",
            "schema_version": 3,
            "findings": [{
                "status": "FAIL", "severity": "ERROR", "rule_id": "via_diameter_min",
                "has_location": True, "x_nm": 1_000_000, "y_nm": 2_000_000,
                "layer": None, "net_a": None, "net_b": None,
            }],
        }
        kicad = {
            "coordinate_units": "mm",
            "violations": [{
                "type": "via_diameter", "severity": "error",
                "pos": {"x": 1.0, "y": 2.0}, "items": [],
            }],
            "unconnected_items": [],
        }
        result = r5_drc.compare_drc(copper, kicad, self.mapping, 10_000, self.config_manifest())
        row = next(item for item in result["results"] if item["rule_id"] == "via_diameter_min")
        self.assertEqual(row["classification"], "AGREEMENT")
        self.assertTrue(row["scored"])
        self.assertEqual(result["score"]["agreement_rate"], 1.0)

    def test_copper_pass_with_kicad_violation_is_critical_false_negative(self):
        copper = {"schema": "copper.engineering-findings", "findings": [{
            "status": "PASS", "severity": "INFO", "rule_id": "via_diameter_min",
        }]}
        kicad = {"coordinate_units": "mm", "violations": [{
            "type": "via_diameter", "severity": "error", "pos": {"x": 0.1, "y": 0.2}, "items": [],
        }], "unconnected_items": []}
        result = r5_drc.compare_drc(copper, kicad, self.mapping, 10_000, self.config_manifest())
        row = next(item for item in result["results"] if item["rule_id"] == "via_diameter_min")
        self.assertEqual(row["classification"], "CRITICAL_FALSE_NEGATIVE")
        self.assertFalse(row["scored"])

    def test_non_equivalent_rules_are_excluded_from_score(self):
        copper = {"schema": "copper.engineering-findings", "findings": []}
        kicad = {"coordinate_units": "mm", "violations": [], "unconnected_items": []}
        result = r5_drc.compare_drc(copper, kicad, self.mapping, 10_000, self.config_manifest())
        row = next(item for item in result["results"] if item["rule_id"] == "trace_min_1oz_2l")
        self.assertEqual(row["classification"], "UNVERIFIED")
        self.assertFalse(row["scored"])
        self.assertEqual(result["score"]["scored_rule_count"], 0)

    def test_copper_failure_without_native_violation_is_false_positive(self):
        copper = {"schema": "copper.engineering-findings", "findings": [{
            "status": "FAIL", "severity": "ERROR", "rule_id": "via_diameter_min",
            "has_location": True, "x_nm": 1000000, "y_nm": 2000000,
        }]}
        kicad = {"coordinate_units": "mm", "violations": [], "unconnected_items": []}
        result = r5_drc.compare_drc(copper, kicad, self.mapping, 10000, self.config_manifest())
        row = next(item for item in result["results"] if item["rule_id"] == "via_diameter_min")
        self.assertEqual(row["classification"], "FALSE_POSITIVE")
        self.assertFalse(row["scored"])

    def test_partially_matched_findings_are_not_counted_as_full_agreement(self):
        copper = {"schema": "copper.engineering-findings", "findings": [
            {"status": "FAIL", "severity": "ERROR", "rule_id": "via_diameter_min",
             "has_location": True, "x_nm": 1000000, "y_nm": 2000000},
            {"status": "FAIL", "severity": "ERROR", "rule_id": "via_diameter_min",
             "has_location": True, "x_nm": 3000000, "y_nm": 4000000},
        ]}
        kicad = {"coordinate_units": "mm", "violations": [{
            "type": "via_diameter", "severity": "error",
            "pos": {"x": 1.0, "y": 2.0}, "items": [],
        }], "unconnected_items": []}
        result = r5_drc.compare_drc(copper, kicad, self.mapping, 10000, self.config_manifest())
        row = next(item for item in result["results"] if item["rule_id"] == "via_diameter_min")
        self.assertEqual(row["classification"], "PARTIAL_AGREEMENT")
        self.assertFalse(row["scored"])

    def test_layer_and_net_are_compared_only_when_both_sources_provide_them(self):
        copper = {"schema": "copper.engineering-findings", "findings": [{
            "status": "FAIL", "severity": "ERROR", "rule_id": "via_diameter_min",
            "has_location": True, "x_nm": 1000000, "y_nm": 2000000,
            "layer": "F.Cu", "net_a": "VCC", "net_b": None,
        }]}
        kicad = {"coordinate_units": "mm", "violations": [{
            "type": "via_diameter", "severity": "error",
            "pos": {"x": 1.0, "y": 2.0},
            "items": [{"layer": "F.Cu", "net": "VCC"}],
        }], "unconnected_items": []}
        result = r5_drc.compare_drc(copper, kicad, self.mapping, 10000, self.config_manifest())
        row = next(item for item in result["results"] if item["rule_id"] == "via_diameter_min")
        self.assertEqual(row["dimensions"][0]["layer_match"], "MATCH")
        self.assertEqual(row["dimensions"][0]["net_match"], "MATCH")
        self.assertEqual(row["classification"], "AGREEMENT")

    def test_unavailable_severity_is_unverified_not_scored(self):
        copper = {"schema": "copper.engineering-findings", "findings": [{
            "status": "FAIL", "severity": "ERROR", "rule_id": "via_diameter_min",
            "has_location": True, "x_nm": 1000000, "y_nm": 2000000,
        }]}
        kicad = {"coordinate_units": "mm", "violations": [{
            "type": "via_diameter", "pos": {"x": 1.0, "y": 2.0}, "items": [],
        }], "unconnected_items": []}
        result = r5_drc.compare_drc(copper, kicad, self.mapping, 10000, self.config_manifest())
        row = next(item for item in result["results"] if item["rule_id"] == "via_diameter_min")
        self.assertEqual(row["classification"], "UNVERIFIED")
        self.assertFalse(row["scored"])

    def test_equivalent_mapping_without_native_config_is_not_scored(self):
        copper = {"schema": "copper.engineering-findings", "findings": [{
            "status": "PASS", "rule_id": "via_diameter_min",
        }]}
        kicad = {"coordinate_units": "mm", "violations": [], "unconnected_items": []}
        result = r5_drc.compare_drc(copper, kicad, self.mapping, 10_000)
        row = next(item for item in result["results"] if item["rule_id"] == "via_diameter_min")
        self.assertEqual(row["classification"], "UNVERIFIED")
        self.assertFalse(row["scored"])

    def test_stricter_native_threshold_is_not_scored_as_equivalent(self):
        copper = {"schema": "copper.engineering-findings", "findings": [{
            "status": "PASS", "rule_id": "via_diameter_min",
        }]}
        kicad = {"coordinate_units": "mm", "violations": [], "unconnected_items": []}
        config = self.config_manifest()
        config["native_constraints"]["min_via_diameter"]["threshold_matches_profile"] = False
        result = r5_drc.compare_drc(copper, kicad, self.mapping, 10000, config)
        row = next(item for item in result["results"] if item["rule_id"] == "via_diameter_min")
        self.assertEqual(row["classification"], "UNVERIFIED")
        self.assertFalse(row["scored"])

    def test_preexisting_custom_rules_prevent_unproven_isolation(self):
        copper = {"schema": "copper.engineering-findings", "findings": [{
            "status": "PASS", "rule_id": "via_diameter_min",
        }]}
        kicad = {"coordinate_units": "mm", "violations": [], "unconnected_items": []}
        config = self.config_manifest()
        config["custom_rules"]["preserved_existing_count"] = 1
        result = r5_drc.compare_drc(copper, kicad, self.mapping, 10000, config)
        row = next(item for item in result["results"] if item["rule_id"] == "via_diameter_min")
        self.assertEqual(row["classification"], "UNVERIFIED")
        self.assertFalse(row["scored"])

    def test_not_applicable_is_reported_and_excluded(self):
        copper = {"schema": "copper.engineering-findings", "findings": [{
            "status": "NOT_APPLICABLE", "rule_id": "via_diameter_min",
        }]}
        kicad = {"coordinate_units": "mm", "violations": [], "unconnected_items": []}
        result = r5_drc.compare_drc(copper, kicad, self.mapping, 10_000, self.config_manifest())
        row = next(item for item in result["results"] if item["rule_id"] == "via_diameter_min")
        self.assertEqual(row["classification"], "NOT_APPLICABLE")
        self.assertFalse(row["scored"])

    def test_missing_geometry_does_not_become_false_positive(self):
        copper = {"schema": "copper.engineering-findings", "findings": [{
            "status": "FAIL", "severity": "ERROR", "rule_id": "via_diameter_min",
            "has_location": False,
        }]}
        kicad = {"coordinate_units": "mm", "violations": [{
            "type": "via_diameter", "severity": "error", "items": [],
        }], "unconnected_items": []}
        result = r5_drc.compare_drc(copper, kicad, self.mapping, 10_000)
        row = next(item for item in result["results"] if item["rule_id"] == "via_diameter_min")
        self.assertEqual(row["classification"], "UNVERIFIED")
        self.assertFalse(row["scored"])


class R5ConfigurationTests(unittest.TestCase):
    def test_configuration_is_staged_and_original_project_is_unchanged(self):
        board = FIXTURE / "sample_resistor_lol.kicad_pcb"
        project = FIXTURE / "sample_resistor_lol.kicad_pro"
        before_board = r5_drc.sha256_file(board)
        before_project = r5_drc.sha256_file(project)
        with tempfile.TemporaryDirectory(prefix="copper-r5-config-") as temp:
            args = type("Args", (), {
                "board": str(board), "rules": str(RULES), "mapping": str(MAPPING),
                "out_dir": str(Path(temp) / "out"), "copper_oz": "1", "edge": "routed",
                "mask_color": "standard", "kicad_cli": None,
            })()
            result = r5_drc.configure_board(args)
            manifest = json.loads(Path(result["manifest"]).read_text(encoding="utf-8"))
            stage = Path(result["stage"])
            self.assertTrue((stage / board.name).is_file())
            self.assertTrue((stage / project.name).is_file())
            self.assertTrue((stage / "sample_resistor_lol.kicad_dru").is_file())
            self.assertEqual(manifest["kicad_validation"]["status"], "NOT_RUN")
            self.assertEqual(manifest["process"]["copper_layers"], 2)
            self.assertEqual(r5_drc.sha256_file(board), before_board)
            self.assertEqual(r5_drc.sha256_file(project), before_project)


if __name__ == "__main__":
    unittest.main(verbosity=2)
