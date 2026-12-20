import importlib.util
import pathlib
import unittest
import json

ROOT = pathlib.Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("copper_manus", ROOT / "tools" / "copper_manus.py")
MODULE = importlib.util.module_from_spec(SPEC)
assert SPEC.loader is not None
SPEC.loader.exec_module(MODULE)


class CopperManusRunnerTests(unittest.TestCase):
    def make_proposal(self, request):
        return {
            "schema": "copper.r3-engineering-intent",
            "schema_version": 1,
            "source_language": "en",
            "original_request": request,
            "extraction_complete": True,
            "user_requested_autonomous_completion": False,
            "requirements": [],
            "assumptions": [{
                "id": "a1",
                "statement": "A test assumption",
                "required_to_proceed": False,
                "state": "proposed",
            }],
            "constraints": [],
            "clarifications": [],
        }

    def test_layer_count_plural_unit_is_normalized_to_canonical_count(self):
        proposal = self.make_proposal("Build a two-layer board")
        proposal["requirements"] = [{
            "id": "output_dc_voltage",
            "quantity": "voltage",
            "subject_kind": "net",
            "subject": "OUT",
            "check": "mna_dc",
            "unit": "V",
            "minimum": 1.65,
            "maximum": 1.68,
        }]
        proposal["constraints"] = [{
            "id": "board_layer_count",
            "kind": "layer_count",
            "value": "2",
            "unit": "layers",
            "mandatory": True,
        }]
        normalized, report = MODULE.normalize_r3_proposal(
            json.dumps(proposal), "Build a two-layer board"
        )
        self.assertEqual(normalized["constraints"][0]["value"], "2")
        self.assertEqual(normalized["constraints"][0]["unit"], "count")
        self.assertEqual(normalized["requirements"][0]["minimum"], 1.65)
        self.assertEqual(normalized["requirements"][0]["maximum"], 1.68)
        self.assertEqual(normalized["requirements"][0]["unit"], "V")
        self.assertTrue(any("'layers' -> 'count'" in item for item in report["field_aliases"]))
        self.assertEqual(report["normalizer_version"], 3)

    def test_layer_singular_unit_is_normalized_but_canonical_count_is_preserved(self):
        for unit in ("layer", "count"):
            with self.subTest(unit=unit):
                proposal = self.make_proposal("Build a two-layer board")
                proposal["constraints"] = [{
                    "id": "board_layer_count",
                    "kind": "layer_count",
                    "value": "2",
                    "unit": unit,
                    "mandatory": True,
                }]
                normalized, _report = MODULE.normalize_r3_proposal(
                    json.dumps(proposal), "Build a two-layer board"
                )
                self.assertEqual(normalized["constraints"][0]["unit"], "count")
                self.assertEqual(normalized["constraints"][0]["value"], "2")

    def test_structured_output_schema_is_strict_root_object(self):
        schema = MODULE.structured_output_schema()
        self.assertEqual(schema["type"], "object")
        self.assertFalse(schema["additionalProperties"])
        self.assertEqual(set(schema["required"]), {"r3_json", "review_notes"})
        self.assertEqual(schema["properties"]["r3_json"]["type"], "string")

    def test_proposal_accepts_untrusted_proposed_assumption(self):
        MODULE.check_proposal(self.make_proposal("request text"), "request text")

    def test_proposal_rejects_changed_original_request(self):
        with self.assertRaisesRegex(ValueError, "changed original_request"):
            MODULE.check_proposal(self.make_proposal("changed"), "original")

    def test_proposal_rejects_trusted_assumption_state(self):
        proposal = self.make_proposal("request")
        proposal["assumptions"][0]["state"] = "confirmed"
        with self.assertRaisesRegex(ValueError, "trusted assumption decision"):
            MODULE.check_proposal(proposal, "request")

    def test_proposal_rejects_resolved_clarification(self):
        proposal = self.make_proposal("request")
        proposal["clarifications"] = [{"id": "q1", "resolved": True}]
        with self.assertRaisesRegex(ValueError, "trusted resolution"):
            MODULE.check_proposal(proposal, "request")

    def test_proposal_rejects_user_confirmed_net_source(self):
        proposal = self.make_proposal("request")
        proposal["design"] = {
            "nets": [{"name": "VIN", "source": {"user_confirmed": True}}]
        }
        with self.assertRaisesRegex(ValueError, "user_confirmed source"):
            MODULE.check_proposal(proposal, "request")

    def test_structured_result_extracted_from_event(self):
        expected = {"success": True, "value": {"r3_json": "{}", "review_notes": "ok"}}
        response = {"messages": [{"type": "structured_output_result", "structured_output_result": expected}]}
        self.assertEqual(MODULE.extract_structured_result(response), expected)

    def test_prompt_contains_untrusted_context_and_request(self):
        request = "Build a simple test circuit."
        context = [{"name": "parts.json", "text": '{"part":"R1"}'}]
        prompt = MODULE.build_task_message(request, context)
        self.assertIn("REQUEST_BEGIN", prompt)
        self.assertIn(request, prompt)
        self.assertIn("untrusted", prompt.lower())
        self.assertIn("BEGIN CONTEXT: parts.json", prompt)
        self.assertIn("do not ask the user questions", prompt.lower())

    def test_native_readiness_accepts_ready_and_blocked_valid_intents(self):
        self.assertEqual(MODULE.parse_native_readiness(0, "R3 intent: READY | requirements=0"), (True, "READY"))
        self.assertEqual(MODULE.parse_native_readiness(3, "R3 intent: NEEDS_CLARIFICATION | requirements=0"), (True, "NEEDS_CLARIFICATION"))
        self.assertEqual(MODULE.parse_native_readiness(3, "INVALID: parse failed"), (False, "INVALID"))
        self.assertEqual(MODULE.parse_native_readiness(1, "INVALID: parse failed"), (False, "INVALID"))

    def test_task_create_uses_manus_v2_private_task_and_api_key_header(self):
        class FakeResponse:
            def __enter__(self):
                return self
            def __exit__(self, *args):
                return False
            def read(self, limit=-1):
                return b'{"ok":true,"task_id":"task_test_123","task_url":"https://manus.im/app/task_test_123"}'

        class FakeOpener:
            def __init__(self):
                self.request = None
            def open(self, request, timeout=None):
                self.request = request
                return FakeResponse()

        client = MODULE.ManusClient("do-not-log-this-key", 20)
        fake = FakeOpener()
        client.opener = fake
        response = client.create_task("test request", "standard", "Copper R3 test")
        self.assertEqual(response["task_id"], "task_test_123")
        self.assertEqual(fake.request.full_url, "https://api.manus.ai/v2/task.create")
        self.assertEqual(fake.request.get_header("X-manus-api-key"), "do-not-log-this-key")
        payload = json.loads(fake.request.data.decode("utf-8"))
        self.assertEqual(payload["message"]["content"], "test request")
        self.assertEqual(payload["agent_profile"], "standard")
        self.assertEqual(payload["share_visibility"], "private")
        self.assertTrue(payload["clear_connectors"])
        self.assertFalse(payload["interactive_mode"])
        self.assertFalse(payload["structured_output_schema"]["additionalProperties"])

    def test_safe_slug(self):
        self.assertEqual(MODULE.safe_slug("RC filter / Rev A", "fallback"), "RC_filter_Rev_A")


if __name__ == "__main__":
    unittest.main()
