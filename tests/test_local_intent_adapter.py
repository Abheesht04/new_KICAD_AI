"""Offline adapter acceptance test, invoked directly by CTest.

This is a command-line acceptance script rather than a unittest module. Keep
all execution behind main() so broad unittest discovery can import this file
without treating unittest's positional arguments as the Copper executable.
"""
import json
import pathlib
import subprocess
import sys
import tempfile


def main() -> int:
    if len(sys.argv) != 2:
        print(
            "usage: test_local_intent_adapter.py <path-to-copper-executable>",
            file=sys.stderr,
        )
        return 2

    exe = pathlib.Path(sys.argv[1]).resolve()
    if not exe.is_file():
        print(f"Copper executable not found: {exe}", file=sys.stderr)
        return 2

    root = pathlib.Path(__file__).resolve().parent.parent
    with tempfile.TemporaryDirectory() as tmp:
        p = pathlib.Path(tmp)
        prompt = p / "request.txt"
        prompt.write_text(
            "Design a board with unspecified supply.", encoding="utf-8"
        )
        obj = {
            "schema": "copper.r3-engineering-intent",
            "schema_version": 1,
            "source_language": "en",
            "original_request": prompt.read_text(encoding="utf-8"),
            "extraction_complete": False,
            "user_requested_autonomous_completion": False,
            "requirements": [],
            "assumptions": [],
            "constraints": [],
            "clarifications": [
                {
                    "id": "supply",
                    "question": "What supply voltage is available?",
                    "blocking": True,
                }
            ],
        }
        proposal = p / "input.json"

        def run(name: str, expected: int) -> None:
            proposal.write_text(json.dumps(obj), encoding="utf-8")
            result = subprocess.run(
                [
                    sys.executable,
                    str(root / "tools" / "copper_local_intent.py"),
                    "--exe",
                    str(exe),
                    "--prompt-file",
                    str(prompt),
                    "--response-file",
                    str(proposal),
                    "--out-dir",
                    str(p / name),
                ],
                capture_output=True,
                text=True,
                timeout=60,
            )
            print(result.stdout, result.stderr)
            assert result.returncode == expected, (result.returncode, expected)

        run("blocked", 3)
        evidence = json.loads(
            (p / "blocked" / "intent_evidence.json").read_text(encoding="utf-8")
        )
        assert evidence["native_exit"] == 3
        assert not evidence["engineering_validated"]
        assert evidence["user_review_required"]

        obj["assumptions"] = [{"state": "confirmed"}]
        run("rejected", 2)
        assert not (p / "rejected" / "proposal.r3.json").exists()

    print("Local NLP offline replay: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
