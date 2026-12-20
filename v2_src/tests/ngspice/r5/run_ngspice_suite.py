#!/usr/bin/env python3
"""Cross-check Copper's 13-deck native OP suite against an installed ngspice."""
from __future__ import annotations

import argparse
import json
import math
import re
import subprocess
import tempfile
from pathlib import Path
from typing import Any

DECK_DIR = Path(__file__).resolve().parent.parent / "r5_decks"
# Linear decks use tight solver parity. Nonlinear device compact-model
# differences are allowed a larger absolute window and are reported verbatim.
NONLINEAR_ABS_TOL = {
    "11_diode_clamp.cir": 0.05,
    "12_npn_common_emitter.cir": 0.25,
    "13_nmos_switch.cir": 0.50,
}
DEFAULT_ABS_TOL = 2.0e-6
DEFAULT_REL_TOL = 2.0e-4


def read_expectation(path: Path) -> tuple[str, float, float]:
    text = path.read_text(encoding="utf-8")
    match = re.search(
        r"^\*\s*COPPER_R5_EXPECT\s+node=([^\s]+)\s+value=([^\s]+)\s+abs_tol=([^\s]+)",
        text, re.MULTILINE,
    )
    if not match:
        raise ValueError(f"Missing expectation line in {path}")
    return match.group(1), float(match.group(2)), float(match.group(3))


def extract_voltage(text: str, node: str) -> float:
    pattern = re.compile(
        rf"(?:^|\n)\s*v\(\s*{re.escape(node)}\s*\)\s*=\s*"
        r"([+-]?(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][+-]?\d+)?)",
        re.IGNORECASE,
    )
    matches = pattern.findall(text)
    if not matches:
        raise ValueError(f"ngspice output did not contain print result v({node})")
    value = float(matches[-1])
    if not math.isfinite(value):
        raise ValueError(f"ngspice returned non-finite v({node})")
    return value


def compare_native_and_ngspice(row: dict[str, Any], native_row: dict[str, Any]) -> dict[str, Any]:
    """Compare solvers without allowing mutual agreement to mask a bad reference."""
    native_v = float(native_row["actual_v"])
    spice_v = float(row["ngspice_v"])
    absolute = abs(native_v - spice_v)
    relative = absolute / max(abs(native_v), abs(spice_v), 1.0e-12)
    limit = max(float(row["cross_tool_abs_tolerance_v"]),
                float(row["cross_tool_relative_tolerance"]) *
                max(abs(native_v), abs(spice_v)))
    native_reference_ok = native_row.get("status") == "PASS"
    ngspice_reference_ok = bool(row.get("ngspice_expected_pass"))
    solver_agreement = absolute <= limit
    if not native_reference_ok or not ngspice_reference_ok:
        status = "REFERENCE_MISMATCH"
    elif not solver_agreement:
        status = "SOLVER_DISAGREEMENT"
    else:
        status = "AGREEMENT"
    return {
        "copper_v": native_v,
        "cross_tool_absolute_error_v": absolute,
        "cross_tool_relative_error": relative,
        "cross_tool_allowed_error_v": limit,
        "solver_agreement": solver_agreement,
        "native_expected_pass": native_reference_ok,
        "ngspice_expected_pass": ngspice_reference_ok,
        "reference_agreement": native_reference_ok and ngspice_reference_ok,
        "status": status,
    }


def run_one(ngspice: str, deck: Path, out_dir: Path) -> dict[str, Any]:
    node, expected, expected_tol = read_expectation(deck)
    source = deck.read_text(encoding="utf-8")
    generated = source + (
        "\n.control\nset noaskquit\nop\n"
        f"print v({node})\nquit 0\n.endc\n.end\n"
    )
    staged = out_dir / deck.name
    log = out_dir / (deck.stem + ".ngspice.log")
    staged.write_text(generated, encoding="utf-8")
    command = [ngspice, "-b", "-o", str(log), str(staged)]
    completed = subprocess.run(command, capture_output=True, text=True, check=False)
    log_text = log.read_text(encoding="utf-8", errors="replace") if log.exists() else ""
    combined = completed.stdout + "\n" + completed.stderr + "\n" + log_text
    if completed.returncode != 0:
        return {
            "deck": deck.name, "status": "NGSPICE_EXECUTION_ERROR",
            "exit_code": completed.returncode, "command": command,
            "log": str(log), "diagnostic": combined[-4000:],
        }
    try:
        actual = extract_voltage(combined, node)
    except ValueError as exc:
        return {
            "deck": deck.name, "status": "NGSPICE_RESULT_UNPARSED",
            "exit_code": completed.returncode, "command": command,
            "log": str(log), "diagnostic": str(exc) + "\n" + combined[-4000:],
        }

    # Native report is loaded by caller and added to this row.
    abs_tol = NONLINEAR_ABS_TOL.get(deck.name, DEFAULT_ABS_TOL)
    return {
        "deck": deck.name, "node": node, "expected_v": expected,
        "expected_abs_tolerance_v": expected_tol, "ngspice_v": actual,
        "ngspice_expected_error_v": abs(actual - expected),
        "ngspice_expected_pass": abs(actual - expected) <= max(expected_tol, abs_tol),
        "cross_tool_abs_tolerance_v": abs_tol,
        "cross_tool_relative_tolerance": DEFAULT_REL_TOL,
        "exit_code": completed.returncode, "log": str(log),
        "status": "PENDING_NATIVE_COMPARISON",
    }


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--ngspice", required=True)
    parser.add_argument("--native-exe", required=True)
    parser.add_argument("--source-dir", required=True)
    parser.add_argument("--out-dir", required=True)
    args = parser.parse_args()
    source_dir = Path(args.source_dir).resolve()
    out_dir = Path(args.out_dir).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    native_json = out_dir / "r5_spice_native.json"
    native_command = [args.native_exe, "--json", str(native_json)]
    native = subprocess.run(native_command, capture_output=True, text=True, check=False)
    if native.returncode != 0 or not native_json.is_file():
        raise SystemExit(
            "Native Copper SPICE suite failed before ngspice comparison.\n"
            + native.stdout + "\n" + native.stderr
        )
    native_report = json.loads(native_json.read_text(encoding="utf-8"))
    native_by_deck = {row["deck"]: row for row in native_report.get("results", [])}
    rows: list[dict[str, Any]] = []
    for deck in sorted(DECK_DIR.glob("*.cir")):
        row = run_one(args.ngspice, deck, out_dir)
        native_row = native_by_deck.get(deck.name)
        if native_row is None or row.get("ngspice_v") is None:
            row["status"] = row.get("status", "NATIVE_RESULT_MISSING")
            row["native_result"] = native_row
        else:
            row.update(compare_native_and_ngspice(row, native_row))
        rows.append(row)

    complete_rows = [r for r in rows if "cross_tool_relative_error" in r]
    max_relative = max((r["cross_tool_relative_error"] for r in complete_rows), default=None)
    failed = [r for r in rows if r.get("status") != "AGREEMENT"]
    report = {
        "schema": "copper.r5.spice-differential",
        "schema_version": 1,
        "native_suite": str(native_json),
        "ngspice_executable": args.ngspice,
        "deck_count": len(rows),
        "agreement_count": len(rows) - len(failed),
        "disagreement_count": len(failed),
        "maximum_relative_error": max_relative,
        "relative_error_definition": "abs(copper-ngspice)/max(abs(copper),abs(ngspice),1e-12)",
        "results": rows,
        "limitations": [
            "The nonlinear compact-model decks use wider declared absolute parity windows than linear decks.",
            "A deck-level voltage match does not prove all device currents, AC behavior or transient behavior agree.",
            "The current 13-deck suite is an operating-point oracle, not a complete solver conformance suite.",
        ],
    }
    output = out_dir / "r5_spice_differential.json"
    output.write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"R5 ngspice oracle: {report['agreement_count']}/{report['deck_count']} agreement")
    print(f"Maximum relative error: {max_relative}")
    print(f"Report: {output}")
    for row in failed:
        print(f"{row['deck']}: {row['status']}")
    return 0 if not failed and len(rows) == 13 else 1


if __name__ == "__main__":
    raise SystemExit(main())
