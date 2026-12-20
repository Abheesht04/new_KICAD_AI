from __future__ import annotations

import contextlib
import io
import json
import os
import subprocess
import pathlib
import tempfile
import unittest
from unittest import mock
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from tools import copper_manus_cli as cli


class CopperManusCliTests(unittest.TestCase):
    def test_run_requires_project_and_one_prompt_form(self):
        parser = cli.build_parser()
        with self.assertRaises(SystemExit):
            parser.parse_args(["run"])
        args = parser.parse_args([
            "run", "--project", "work/test", "--prompt", "Design a filter"
        ])
        self.assertEqual(args.command, "run")
        self.assertEqual(args.prompt, "Design a filter")

    def test_run_rejects_both_prompt_forms(self):
        parser = cli.build_parser()
        with self.assertRaises(SystemExit):
            parser.parse_args([
                "run", "--project", "work/test", "--prompt", "A",
                "--prompt-file", "a.txt"
            ])

    def test_revalidate_command_is_available_without_resubmitting_to_manus(self):
        args = cli.build_parser().parse_args([
            "revalidate", "--project", "work/rc_filter", "--run-id", "20261220_001"
        ])
        self.assertEqual(args.command, "revalidate")
        self.assertEqual(args.run_id, "20261220_001")

    def test_revalidate_normalizes_saved_response_and_writes_blocked_candidate(self):
        with tempfile.TemporaryDirectory() as directory:
            project = pathlib.Path(directory) / "rc_filter"
            run = project / ".copper" / "derived" / "manus" / "runs" / "001"
            run_manus = run / "manus"
            run_input = run / "input"
            (project / ".copper").mkdir(parents=True)
            (project / ".copper" / "build.json").write_text("{}", encoding="utf-8")
            run_manus.mkdir(parents=True)
            run_input.mkdir(parents=True)
            request = "Design a two-stage passive RC low-pass signal-conditioning circuit."
            (run_input / "prompt.txt").write_text(request, encoding="utf-8")
            raw = {
                "schema": "copper.r3-engineering-intent",
                "schema_version": 1,
                "source_language": "en",
                "original_request": request,
                "extraction_complete": False,
                "user_requested_autonomous_completion": False,
                "requirements": [{
                    "id": "output_dc_voltage", "quantity": "voltage",
                    "subject_kind": "net", "subject": "OUT", "check": "mna_dc",
                    "unit": "V", "minimum": 1.65, "maximum": 1.68
                }],
                "assumptions": [],
                "constraints": [{
                    "id": "board_layer_count", "kind": "layer_count",
                    "value": "2", "unit": "layers", "mandatory": True
                }],
                "clarifications": [{
                    "id": "source_model", "question": "Confirm source model.",
                    "blocking": True
                }]
            }
            (run_manus / "model_raw.txt").write_text(json.dumps(raw), encoding="utf-8")
            (run_manus / "run_manifest.json").write_text(json.dumps({"sources": []}), encoding="utf-8")
            (run_manus / "intent_evidence.json").write_text(json.dumps({
                "task_id": "saved-task", "manus_credit_usage": 2
            }), encoding="utf-8")

            runner = cli._load_manus_runner_module()
            with mock.patch.object(cli, "_load_manus_runner_module", return_value=runner), \
                 mock.patch.object(cli, "resolve_executable", return_value=pathlib.Path("/fake/copper")), \
                 mock.patch.object(cli, "_native_command", return_value=subprocess.CompletedProcess(
                     ["/fake/copper"], 3,
                     "R3 intent: NEEDS_CLARIFICATION | requirements=1 assumptions=0 constraints=1 clarifications=1\n", ""
                 )), \
                 mock.patch.object(runner, "register_request", return_value={"exit_code": 0, "stdout": "ok", "stderr": ""}):
                output = io.StringIO()
                with contextlib.redirect_stdout(output):
                    result = cli.command_revalidate(type("Args", (), {
                        "project": project, "run_id": None, "replace_candidate": False, "exe": None
                    })())

            self.assertEqual(result, 0)
            candidate_path = project / ".copper" / "intents" / "design.r3.json"
            candidate = json.loads(candidate_path.read_text(encoding="utf-8"))
            self.assertEqual(candidate["constraints"][0]["unit"], "count")
            self.assertEqual(candidate["requirements"][0]["minimum"], 1.65)
            self.assertEqual(candidate["requirements"][0]["maximum"], 1.68)
            report = json.loads((run_manus / "manus_normalization_report.json").read_text(encoding="utf-8"))
            self.assertTrue(any("'layers' -> 'count'" in item for item in report["field_aliases"]))
            evidence = json.loads((run_manus / "intent_evidence.json").read_text(encoding="utf-8"))
            self.assertTrue(evidence["native_parse_valid"])
            self.assertEqual(evidence["r3_readiness"], "NEEDS_CLARIFICATION")
            self.assertEqual(evidence["manus_credit_usage"], 2)
            self.assertTrue(evidence["revalidated_without_new_manus_task"])
            self.assertIn("no additional credits", output.getvalue().lower())

    def test_board_size_conversion_uses_integer_nanometres(self):
        self.assertEqual(cli._parse_board_size("50x30mm"), (50_000_000, 30_000_000))

    def test_imported_catalogue_and_board_size_update_build_config(self):
        with tempfile.TemporaryDirectory() as directory:
            project = pathlib.Path(directory)
            config_path = project / ".copper" / "build.json"
            config_path.parent.mkdir(parents=True)
            config_path.write_text(json.dumps({
                "schema": "copper.build-config", "schema_version": 1,
                "r3_intent": ".copper/intents/design.r3.json",
                "board": {}, "catalogues": [], "models": [],
                "require_verified_identity": False
            }), encoding="utf-8")
            catalogue = project / ".copper" / "derived" / "parts.json"
            catalogue.parent.mkdir(parents=True)
            catalogue.write_text("{}", encoding="utf-8")
            cli._update_build_config(project, [catalogue], "50x30mm")
            config = json.loads(config_path.read_text(encoding="utf-8"))
            self.assertEqual(config["board"]["width_nm"], 50_000_000)
            self.assertEqual(config["board"]["height_nm"], 30_000_000)
            self.assertEqual(config["catalogues"][0]["path"], ".copper/derived/parts.json")

    def test_explicit_model_maps_are_merged_into_build_config(self):
        with tempfile.TemporaryDirectory() as directory:
            project = pathlib.Path(directory)
            config_path = project / ".copper" / "build.json"
            config_path.parent.mkdir(parents=True)
            config_path.write_text(json.dumps({"models": []}), encoding="utf-8")
            model = {"model_id": "dc_source_ideal", "element": "voltage_source",
                     "pins": ["1", "2"], "use_intent_value": True}
            cli._update_build_config(project, [], None, [model])
            config = json.loads(config_path.read_text(encoding="utf-8"))
            self.assertEqual(config["models"], [model])

    def test_build_parser_exposes_explicit_inferred_mapping_acknowledgement(self):
        args = cli.build_parser().parse_args([
            "build", "--project", "work/rc_filter", "--accept-inferred-kicad-maps"
        ])
        self.assertTrue(args.accept_inferred_kicad_maps)

    def test_environment_key_has_priority(self):
        with mock.patch.dict(os.environ, {"MANUS_API_KEY": "env-secret"}, clear=False):
            with mock.patch.object(cli, "_credential_manager_available", return_value=False):
                value, source = cli.load_api_key()
        self.assertEqual(value, "env-secret")
        self.assertEqual(source, "environment")

    def test_run_wires_csv_source_catalogue_and_native_project(self):
        with tempfile.TemporaryDirectory() as directory:
            root = pathlib.Path(directory)
            project = root / "rc_filter"
            (project / ".copper").mkdir(parents=True)
            (project / ".copper" / "build.json").write_text(json.dumps({
                "schema": "copper.build-config", "schema_version": 1,
                "r3_intent": ".copper/intents/design.r3.json",
                "board": {}, "catalogues": [], "models": [],
                "require_verified_identity": False
            }), encoding="utf-8")
            csv_path = root / "parts.csv"
            csv_path.write_text("id,kind\nr1,R\n", encoding="utf-8")
            normalized = project / ".copper" / "derived" / "manus" / "catalogues" / "parts.json"

            args = type("Args", (), {
                "project": project,
                "prompt": "Design a basic test circuit.",
                "prompt_file": None,
                "source": [csv_path],
                "profile": "standard",
                "timeout": 20,
                "poll_seconds": 3,
                "exe": None,
                "replace_candidate": False,
                "board_size": "50x30mm",
                "models_file": None,
                "symbols_root": None,
                "footprints_root": None,
            })()
            calls = []

            def fake_run(command, **kwargs):
                calls.append(command)
                return subprocess.CompletedProcess(command, 0, "ok\n", "")

            enriched = project / ".copper" / "derived" / "kicad" / "catalogue_enriched.json"
            evidence_report = project / ".copper" / "derived" / "kicad" / "catalogue_asset_evidence.json"

            def fake_import(_exe, _project, _csv):
                normalized.parent.mkdir(parents=True, exist_ok=True)
                normalized.write_text("{}", encoding="utf-8")
                return normalized

            def fake_extract(_exe, _catalogue, _project, _symbols, _footprints):
                enriched.parent.mkdir(parents=True, exist_ok=True)
                enriched.write_text(json.dumps({
                    "schema": "copper.parts-json", "schema_version": 1,
                    "parts": [{"id": "r1", "kind": "R", "symbol": "Device:R",
                               "footprint": "Resistor_SMD:R_0603_1608Metric"}],
                }), encoding="utf-8")
                evidence_report.write_text(json.dumps({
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
                        "symbol_pins": [], "footprint_pads": [],
                        "proposed_pins": [], "proposed_pin_specs": [],
                    }],
                }), encoding="utf-8")
                return enriched, evidence_report, {"counts": {
                    "parts": 1, "symbols_resolved": 1, "footprints_resolved": 1,
                    "pin_maps_added": 1, "pin_specs_added": 2,
                }}

            with mock.patch.dict(os.environ, {"MANUS_API_KEY": "test-secret"}, clear=False), \
                 mock.patch.object(cli, "resolve_executable", return_value=pathlib.Path("/fake/copper")), \
                 mock.patch.object(cli, "create_or_validate_project", return_value=project), \
                 mock.patch.object(cli, "_import_csv", side_effect=fake_import), \
                 mock.patch.object(cli, "resolve_catalogue_with_kicad", side_effect=fake_extract), \
                 mock.patch.object(cli.subprocess, "run", side_effect=fake_run):
                output = io.StringIO()
                with contextlib.redirect_stdout(output):
                    result = cli.command_run(args)

            self.assertEqual(result, 0)
            config = json.loads((project / ".copper" / "build.json").read_text(encoding="utf-8"))
            self.assertEqual(config["board"]["width_nm"], 50_000_000)
            self.assertEqual(len(config["catalogues"]), 1)
            self.assertEqual(config["catalogues"][0]["path"], ".copper/derived/kicad/catalogue_enriched.json")
            self.assertEqual(len(calls), 1)
            self.assertIn("--project-dir", calls[0])
            self.assertIn("--source-file", calls[0])
            self.assertIn("--context-file", calls[0])
            context_values = [calls[0][i + 1] for i, item in enumerate(calls[0][:-1])
                              if item == "--context-file"]
            self.assertEqual(len(context_values), 3)  # catalogue, compact evidence, board constraints
            self.assertNotIn(str(evidence_report), context_values)
            self.assertTrue(any("kicad_evidence_" in item for item in context_values))
            self.assertNotIn("test-secret", " ".join(map(str, calls[0])))

    def test_build_refuses_unacknowledged_kicad_inferred_pin_maps(self):
        with tempfile.TemporaryDirectory() as directory:
            project = pathlib.Path(directory)
            (project / ".copper" / "intents").mkdir(parents=True)
            (project / ".copper" / "derived" / "kicad").mkdir(parents=True)
            (project / ".copper" / "build.json").write_text("{}", encoding="utf-8")
            (project / ".copper" / "intents" / "design.r3.json").write_text(json.dumps({
                "design": {"components": [{"reference": "R1"}],
                           "nets": [{"name": "N1"}],
                           "connections": [{"reference": "R1", "pin": "1", "net": "N1"}]}
            }), encoding="utf-8")
            (project / ".copper" / "derived" / "kicad" / "catalogue_mapping_summary_test.json").write_text(json.dumps({
                "counts": {"pin_maps_added": 1}
            }), encoding="utf-8")
            completed = subprocess.CompletedProcess(["copper"], 0, "R3 intent: READY\n", "")
            with mock.patch.object(cli, "resolve_executable", return_value=pathlib.Path("/fake/copper")), \
                 mock.patch.object(cli, "_native_command", return_value=completed):
                with self.assertRaisesRegex(cli.CliError, "--accept-inferred-kicad-maps"):
                    cli.command_build(type("Args", (), {"project": project, "exe": None,
                                                         "accept_inferred_kicad_maps": False})())

    def test_status_does_not_make_network_call(self):
        output = io.StringIO()
        with mock.patch.object(cli, "load_api_key", return_value=("secret", "test")):
            with contextlib.redirect_stdout(output):
                self.assertEqual(cli.command_status(None), 0)
        self.assertIn("not tested", output.getvalue())
        self.assertNotIn("secret", output.getvalue())

    def test_missing_project_inspection_is_clear_error(self):
        with tempfile.TemporaryDirectory() as directory:
            with self.assertRaises(FileNotFoundError):
                cli.command_inspect(type("Args", (), {"project": pathlib.Path(directory) / "missing"})())

    def test_inspect_prints_requirements_and_blockers(self):
        with tempfile.TemporaryDirectory() as directory:
            project = pathlib.Path(directory)
            (project / ".copper" / "intents").mkdir(parents=True)
            (project / ".copper" / "build.json").write_text("{}", encoding="utf-8")
            (project / ".copper" / "intents" / "design.r3.json").write_text(json.dumps({
                "schema": "copper.r3-engineering-intent",
                "schema_version": 1,
                "original_request": "Test request",
                "extraction_complete": False,
                "requirements": [{"id": "REQ-1", "quantity": "voltage", "check": "mna_dc", "minimum": 1.0, "maximum": 2.0, "unit": "V", "subject": "OUT"}],
                "assumptions": [{"id": "ASM-1", "statement": "Use a proposed ideal source", "required_to_proceed": True}],
                "clarifications": [{"id": "CL-1", "question": "Confirm source impedance", "blocking": True}]
            }), encoding="utf-8")
            run = project / ".copper" / "derived" / "manus" / "runs" / "001" / "manus"
            run.mkdir(parents=True)
            (run / "intent_evidence.json").write_text(json.dumps({
                "task_id": "task-1", "native_parse_valid": True,
                "r3_readiness": "BLOCKED", "component_count": 0,
                "net_count": 0, "connection_count": 0,
                "assumption_count": 1, "clarification_count": 1
            }), encoding="utf-8")
            output = io.StringIO()
            with contextlib.redirect_stdout(output):
                result = cli.command_inspect(type("Args", (), {"project": project})())
            self.assertEqual(result, 0)
            self.assertIn("Confirm source impedance", output.getvalue())
            self.assertIn("No typed design graph", output.getvalue())

    def test_build_refuses_missing_candidate_before_native_build(self):
        with tempfile.TemporaryDirectory() as directory:
            project = pathlib.Path(directory)
            (project / ".copper").mkdir()
            (project / ".copper" / "build.json").write_text("{}", encoding="utf-8")
            with self.assertRaises(cli.CliError):
                cli.command_build(type("Args", (), {"project": project, "exe": None})())


if __name__ == "__main__":
    unittest.main()
