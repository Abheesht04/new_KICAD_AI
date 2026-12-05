#!/usr/bin/env python3
"""Copper R5 fabrication-rule configuration and differential DRC tooling.

Only Python's standard library is required. All generated KiCad files are
written to an isolated staging directory; input boards/projects are read-only.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import re
import shutil
import subprocess
import sys
from collections import Counter, defaultdict
from decimal import Decimal, InvalidOperation, ROUND_HALF_UP
from pathlib import Path
from typing import Any

SCHEMA = "copper.r5.rule-mapping"
VALID_GROUPS = {"native_constraint", "custom_rule", "copper_dfm", "artifact_only"}
VALID_COMPARISON = {"EQUIVALENT", "PARTIAL_SCOPE", "NOT_EQUIVALENT", "ARTIFACT_ONLY"}
NATIVE_KEYS = {
    "min_clearance", "min_track_width", "min_through_hole_diameter",
    "min_via_diameter", "min_via_annular_width", "min_copper_edge_clearance",
}
SUPPORTED_CUSTOM_CONSTRAINTS = {
    "clearance", "hole_clearance", "physical_hole_clearance",
    "hole_size", "hole_to_hole", "annular_width", "text_height",
    "silk_clearance",
}


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def load_json(path: Path) -> Any:
    with path.open("r", encoding="utf-8-sig") as stream:
        return json.load(stream)


def parse_rule_file(path: Path) -> dict[str, dict[str, Any]]:
    """Parse the deliberately one-rule-per-line .rules profile format."""
    result: dict[str, dict[str, Any]] = {}
    for line_no, line in enumerate(path.read_text(encoding="utf-8-sig").splitlines(), 1):
        text = line.strip()
        if not text.startswith("(rule "):
            continue
        fields: dict[str, Any] = {}
        for match in re.finditer(r'\(([A-Za-z_][A-Za-z0-9_]*)\s+(?:"((?:[^"\\]|\\.)*)"|([^\s()]+))\)', text):
            key, quoted, atom = match.groups()
            raw = quoted if quoted is not None else atom
            if key in {"value_nm", "layers_min", "layers_max", "copper_oz_x10"}:
                try:
                    fields[key] = int(raw)
                except ValueError as exc:
                    raise ValueError(f"{path}:{line_no}: {key} must be an integer") from exc
            else:
                fields[key] = raw
        rule_id = fields.get("id")
        if not rule_id:
            raise ValueError(f"{path}:{line_no}: rule has no id")
        if rule_id in result:
            raise ValueError(f"{path}:{line_no}: duplicate rule id {rule_id}")
        result[rule_id] = fields
    if not result:
        raise ValueError(f"No fabrication rules found in {path}")
    return result


def validate_mapping(rules_path: Path, mapping_path: Path) -> tuple[dict[str, Any], dict[str, dict[str, Any]]]:
    raw_rules = parse_rule_file(rules_path)
    mapping = load_json(mapping_path)
    if mapping.get("schema") != SCHEMA or mapping.get("schema_version") != 1:
        raise ValueError("Unsupported R5 rule mapping schema/version")
    entries = mapping.get("rules")
    if not isinstance(entries, list):
        raise ValueError("Mapping rules must be an array")
    mapped: dict[str, dict[str, Any]] = {}
    for index, item in enumerate(entries):
        if not isinstance(item, dict):
            raise ValueError(f"Mapping entry {index} is not an object")
        rule_id = item.get("rule_id")
        if not isinstance(rule_id, str) or not rule_id:
            raise ValueError(f"Mapping entry {index} has no rule_id")
        if rule_id in mapped:
            raise ValueError(f"Duplicate mapping rule_id: {rule_id}")
        if item.get("group") not in VALID_GROUPS:
            raise ValueError(f"{rule_id}: invalid group {item.get('group')!r}")
        if item.get("comparison_status") not in VALID_COMPARISON:
            raise ValueError(f"{rule_id}: invalid comparison_status")
        if item.get("group") == "native_constraint":
            key = item.get("native_project_key")
            if key not in NATIVE_KEYS:
                raise ValueError(f"{rule_id}: unsupported native project key {key!r}")
        if item.get("group") == "custom_rule" and item.get("custom_constraint"):
            if item["custom_constraint"] not in SUPPORTED_CUSTOM_CONSTRAINTS:
                raise ValueError(f"{rule_id}: unsupported custom constraint")
            if not item.get("custom_condition"):
                raise ValueError(f"{rule_id}: custom rule lacks condition")
        mapped[rule_id] = item
    raw_ids, mapped_ids = set(raw_rules), set(mapped)
    missing = sorted(raw_ids - mapped_ids)
    stale = sorted(mapped_ids - raw_ids)
    if missing or stale:
        raise ValueError(f"Mapping coverage mismatch: missing={missing}; stale={stale}")
    for rule_id, raw in raw_rules.items():
        entry = mapped[rule_id]
        if entry.get("kind") != raw.get("kind") or entry.get("value_nm") != raw.get("value_nm"):
            raise ValueError(f"{rule_id}: mapping kind/value does not match source fabrication profile")
    return mapping, raw_rules


def select_rules(mapping: dict[str, Any], raw_rules: dict[str, dict[str, Any]],
                 layers: int, copper_oz_x10: int, edge: str, mask_color: str) -> list[dict[str, Any]]:
    selected = []
    mapping_by_id = {entry["rule_id"]: entry for entry in mapping["rules"]}
    for rule_id, raw in raw_rules.items():
        rmin, rmax = raw.get("layers_min", 0), raw.get("layers_max", 0)
        if rmin and layers < rmin:
            continue
        if rmax and layers > rmax:
            continue
        oz = raw.get("copper_oz_x10", 0)
        if oz and oz != copper_oz_x10:
            continue
        raw_edge = raw.get("edge")
        if raw_edge and raw_edge != edge:
            continue
        raw_mask = raw.get("mask_color")
        if raw_mask and raw_mask != mask_color:
            continue
        item = dict(mapping_by_id[rule_id])
        item["selected"] = True
        item["source_selectors"] = {k: raw[k] for k in ("layers_min", "layers_max", "copper_oz_x10", "edge", "mask_color") if k in raw}
        selected.append(item)
    return selected


def extract_form(text: str, marker: str) -> str:
    start = text.find(marker)
    if start < 0:
        raise ValueError(f"KiCad board has no {marker} form")
    depth = 0
    quoted = False
    escaped = False
    for index in range(start, len(text)):
        ch = text[index]
        if quoted:
            if escaped:
                escaped = False
            elif ch == "\\":
                escaped = True
            elif ch == '"':
                quoted = False
            continue
        if ch == '"':
            quoted = True
        elif ch == '(':
            depth += 1
        elif ch == ')':
            depth -= 1
            if depth == 0:
                return text[start:index + 1]
    raise ValueError(f"Unbalanced {marker} form in KiCad board")


def board_copper_layers(board_path: Path) -> int:
    text = board_path.read_text(encoding="utf-8-sig", errors="strict")
    form = extract_form(text, "(layers")
    layer_names = re.findall(r'\(\s*\d+\s+"([^"]+)"\s+(?:signal|power)\s*\)', form)
    copper = [name for name in layer_names if name.endswith(".Cu")]
    if len(copper) < 1:
        raise ValueError("Could not determine board copper-layer count from (layers ...)")
    return len(copper)


def mm_value(nm: int) -> float:
    return nm / 1_000_000.0


def format_mm(nm: int) -> str:
    return f"{mm_value(nm):.6f}mm"


def balanced_rule_forms(text: str) -> list[str]:
    """Extract top-level (rule ...) forms from an existing .kicad_dru."""
    forms: list[str] = []
    pos = 0
    while True:
        match = re.search(r"\(\s*rule\b", text[pos:])
        if not match:
            break
        start = pos + match.start()
        depth = 0
        quoted = False
        escaped = False
        for end in range(start, len(text)):
            ch = text[end]
            if quoted:
                if escaped:
                    escaped = False
                elif ch == "\\":
                    escaped = True
                elif ch == '"':
                    quoted = False
                continue
            if ch == '"':
                quoted = True
            elif ch == '(':
                depth += 1
            elif ch == ')':
                depth -= 1
                if depth == 0:
                    forms.append(text[start:end + 1])
                    pos = end + 1
                    break
        else:
            raise ValueError("Unbalanced existing .kicad_dru rule")
    return forms


def custom_rule_sexpr(rule: dict[str, Any]) -> str:
    constraint = rule["custom_constraint"]
    condition = rule["custom_condition"]
    # These rule forms are generated only from explicitly reviewed mapping rows.
    return (
        f'  (rule "COPPER_R5_{rule["rule_id"]}"\n'
        f'    (condition "{condition}")\n'
        f'    (constraint {constraint} (min {format_mm(int(rule["value_nm"]))}))\n'
        f'  )'
    )


def _project_rule_inventory(project_data: dict[str, Any]) -> dict[str, Any]:
    try:
        design = project_data["board"]["design_settings"]
        severities = design["rule_severities"]
        exclusions = design["drc_exclusions"]
    except (KeyError, TypeError) as exc:
        raise ValueError("KiCad project lacks board.design_settings.rule_severities or drc_exclusions") from exc
    if not isinstance(severities, dict) or not severities:
        raise ValueError("KiCad project rule_severities must be a non-empty object")
    if not isinstance(exclusions, list):
        raise ValueError("KiCad project drc_exclusions must be an array")
    invalid = {key: value for key, value in severities.items()
               if not isinstance(key, str) or not isinstance(value, str)
               or value not in {"error", "warning", "ignore"}}
    if invalid:
        raise ValueError(f"KiCad project contains unrecognized rule severity entries: {invalid}")
    return {
        "status": "PASS",
        "source": "staged_project.board.design_settings",
        "rule_severity_count": len(severities),
        "ignored_rule_ids": sorted(key for key, value in severities.items() if value == "ignore"),
        "drc_exclusion_count": len(exclusions),
        "drc_exclusions_sha256": hashlib.sha256(
            json.dumps(exclusions, sort_keys=True, separators=(",", ":")).encode("utf-8")
        ).hexdigest(),
    }


def validate_kicad_report(report: Any) -> tuple[bool, str | None]:
    """Validate the KiCad 9 drc.v1.json envelope against the native C parser contract."""
    if not isinstance(report, dict):
        return False, "DRC JSON root must be an object"
    if report.get("$schema") != "https://schemas.kicad.org/drc.v1.json":
        return False, "DRC JSON does not declare the KiCad drc.v1.json schema"
    for key in ("source", "date", "kicad_version"):
        if not isinstance(report.get(key), str) or not report[key].strip():
            return False, f"DRC JSON is missing required string field {key!r}"
    units = report.get("coordinate_units")
    if not isinstance(units, str) or units not in ("mm", "mils", "in"):
        return False, "DRC JSON coordinate_units must be mm, mils, or in"

    def valid_position(value: Any, where: str) -> tuple[bool, str | None]:
        if value is None:
            return True, None
        if not isinstance(value, dict) or "x" not in value or "y" not in value:
            return False, f"{where}.pos must contain x and y coordinates"
        for axis in ("x", "y"):
            converted = _coordinate_to_nm(value[axis], units)
            if converted is None or abs(converted) > 1_000_000_000:
                return False, f"{where}.pos.{axis} is invalid or outside the native geometry range"
        return True, None

    for field in ("violations", "unconnected_items", "schematic_parity"):
        values = report.get(field)
        if not isinstance(values, list):
            return False, f"DRC JSON field {field!r} must be an array"
        for index, item in enumerate(values):
            where = f"DRC JSON {field}[{index}]"
            if not isinstance(item, dict):
                return False, f"{where} must be an object"
            if not isinstance(item.get("type"), str) or not item["type"].strip():
                return False, f"{where} lacks a non-empty string type"
            if not isinstance(item.get("description"), str) or not item["description"].strip():
                return False, f"{where} lacks a non-empty string description"
            if not isinstance(item.get("severity"), str) or not item["severity"].strip():
                return False, f"{where} lacks a non-empty string severity"
            if "excluded" in item and not isinstance(item["excluded"], bool):
                return False, f"{where}.excluded must be boolean"
            if "layer" in item and not isinstance(item["layer"], str):
                return False, f"{where}.layer must be a string when present"
            if "comment" in item and not isinstance(item["comment"], str):
                return False, f"{where}.comment must be a string when present"
            ok, reason = valid_position(item.get("pos"), where)
            if not ok:
                return False, reason
            affected = item.get("items")
            if not isinstance(affected, list):
                return False, f"{where}.items must be an array"
            for item_index, affected_item in enumerate(affected):
                item_where = f"{where}.items[{item_index}]"
                if not isinstance(affected_item, dict):
                    return False, f"{item_where} must be an object"
                for key in ("uuid", "description"):
                    if not isinstance(affected_item.get(key), str) or not affected_item[key].strip():
                        return False, f"{item_where} lacks a non-empty string {key}"
                ok, reason = valid_position(affected_item.get("pos"), item_where)
                if not ok:
                    return False, reason

    if "included_severities" in report:
        severities = report["included_severities"]
        if not isinstance(severities, list) or any(
                not isinstance(value, str) or value not in {"error", "warning", "exclusion"}
                for value in severities):
            return False, "DRC JSON included_severities must contain only error, warning, and exclusion strings"
        if not {"error", "warning", "exclusion"}.issubset(set(severities)):
            return False, "DRC JSON explicitly reports an incomplete severity scope"
    if "ignored_checks" in report:
        ignored = report["ignored_checks"]
        if not isinstance(ignored, list):
            return False, "DRC JSON optional field 'ignored_checks' must be an array when present"
        for index, item in enumerate(ignored):
            if (not isinstance(item, dict)
                    or not isinstance(item.get("key"), str) or not item["key"].strip()
                    or not isinstance(item.get("description"), str) or not item["description"].strip()):
                return False, f"DRC JSON ignored_checks[{index}] must contain non-empty key and description strings"
    return True, None


def configure_board(args: argparse.Namespace) -> dict[str, Any]:
    board = Path(args.board).resolve()
    rules_path = Path(args.rules).resolve()
    mapping_path = Path(args.mapping).resolve()
    out_dir = Path(args.out_dir).resolve()
    if not board.is_file() or board.suffix.lower() != ".kicad_pcb":
        raise ValueError("--board must be an existing .kicad_pcb file")
    project = board.with_suffix(".kicad_pro")
    if not project.is_file():
        raise ValueError(f"Project companion is required for safe configuration: {project}")
    if out_dir == board.parent or board in out_dir.parents:
        raise ValueError("Output directory must not be the board directory or a child of it")
    mapping, raw_rules = validate_mapping(rules_path, mapping_path)
    layers = board_copper_layers(board)
    copper_oz_x10 = int(Decimal(str(args.copper_oz)) * 10)
    if copper_oz_x10 not in {10, 20, 25, 35, 45}:
        raise ValueError("Copper weight must be one of 1, 2, 2.5, 3.5, or 4.5 oz")
    edge = args.edge or "routed"
    mask_color = args.mask_color or "standard"
    selected = select_rules(mapping, raw_rules, layers, copper_oz_x10, edge, mask_color)
    if not selected:
        raise ValueError("No fabrication rules matched the board process selectors")

    stage = out_dir / board.stem
    stage.mkdir(parents=True, exist_ok=True)
    staged_board = stage / board.name
    staged_project = stage / project.name
    shutil.copy2(board, staged_board)
    project_data = load_json(project)
    if not isinstance(project_data, dict):
        raise ValueError("KiCad project root must be a JSON object")

    design_settings = project_data.setdefault("board", {}).setdefault("design_settings", {})
    if not isinstance(design_settings, dict):
        raise ValueError("KiCad project board.design_settings must be an object")
    rules_obj = design_settings.setdefault("rules", {})
    if not isinstance(rules_obj, dict):
        raise ValueError("KiCad project board.design_settings.rules must be an object")
    native_selected: dict[str, dict[str, Any]] = {}
    for item in selected:
        key = item.get("native_project_key")
        if key:
            target = mm_value(int(item["value_nm"]))
            previous = rules_obj.get(key, 0.0)
            if isinstance(previous, bool) or not isinstance(previous, (int, float)) or not math.isfinite(float(previous)) or float(previous) < 0:
                raise ValueError(f"Invalid existing KiCad constraint {key}: {previous!r}")
            effective = max(float(previous), target)
            rules_obj[key] = round(effective, 6)
            native_selected[key] = {
                "rule_id": item["rule_id"], "target_mm": round(target, 6),
                "existing_mm": float(previous), "effective_mm": round(effective, 6),
                "threshold_matches_profile": math.isclose(effective, target, abs_tol=1e-9),
            }

    staged_custom = stage / f"{board.stem}.kicad_dru"
    old_dru = board.with_suffix(".kicad_dru")
    preserved_rules = balanced_rule_forms(old_dru.read_text(encoding="utf-8-sig")) if old_dru.exists() else []
    custom_rows = [r for r in selected if r.get("group") == "custom_rule" and r.get("custom_constraint") and r.get("custom_condition")]
    generated_rules = [custom_rule_sexpr(r) for r in custom_rows]
    staged_custom.write_text("(version 1)\n\n" + "\n\n".join(preserved_rules + generated_rules) + "\n", encoding="utf-8")
    staged_project.write_text(json.dumps(project_data, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    ignored_inventory = _project_rule_inventory(project_data)
    manifest: dict[str, Any] = {
        "schema": "copper.r5.drc-configuration",
        "schema_version": 1,
        "profile": mapping.get("ruleset"),
        "target_kicad_major": mapping.get("target_kicad_major"),
        "source": {
            "board": str(board), "board_sha256": sha256_file(board),
            "project": str(project), "project_sha256": sha256_file(project),
            "fabrication_rules": str(rules_path), "fabrication_rules_sha256": sha256_file(rules_path),
            "mapping": str(mapping_path), "mapping_sha256": sha256_file(mapping_path),
            "existing_custom_rules": str(old_dru) if old_dru.exists() else None,
            "existing_custom_rules_sha256": sha256_file(old_dru) if old_dru.exists() else None,
        },
        "process": {"copper_layers": layers, "copper_oz_x10": copper_oz_x10,
                    "edge": edge, "mask_color": mask_color},
        "selected_rule_count": len(selected),
        "selected_rules": [{k: item.get(k) for k in ("rule_id", "kind", "value_nm", "group", "comparison_status", "kicad_drc_type", "native_project_key", "custom_constraint", "custom_condition")} for item in selected],
        "native_constraints": native_selected,
        "custom_rules": {"preserved_existing_count": len(preserved_rules), "generated_count": len(generated_rules),
                         "generated_rule_ids": [r["rule_id"] for r in custom_rows]},
        "ignored_rule_inventory": ignored_inventory,
        "artifacts": {"staged_board": str(staged_board), "staged_board_sha256": sha256_file(staged_board),
                      "staged_project": str(staged_project), "staged_project_sha256": sha256_file(staged_project),
                      "staged_custom_rules": str(staged_custom), "staged_custom_rules_sha256": sha256_file(staged_custom)},
        "kicad_validation": {"status": "NOT_RUN", "severity_scope_status": "NOT_RUN",
                             "note": "Configuration is generated but has not been accepted by a KiCad CLI run."},
        "limitations": [
            "A successful KiCad CLI parse/DRC run proves the generated configuration was accepted; it does not prove every Copper rule is semantically equivalent.",
            "Only rules marked EQUIVALENT are eligible for R5 differential agreement scoring.",
            "Native global minima can be stricter than a profile threshold; such threshold mismatches are recorded and excluded from equivalent scoring.",
            "Pre-existing custom rules are preserved but prevent an isolated per-rule comparison score.",
        ],
    }

    if args.kicad_cli:
        cli_path = Path(args.kicad_cli).resolve()
        drc_json = stage / "kicad_drc.json"
        log_path = stage / "kicad_drc.log"
        if not cli_path.is_file():
            raise ValueError(f"--kicad-cli does not point to an executable file: {cli_path}")
        version_run = subprocess.run([str(cli_path), "--version"], cwd=str(stage),
                                      capture_output=True, text=True, check=False, timeout=30)
        version_output = (version_run.stdout + "\n" + version_run.stderr).strip()
        version_match = re.search(r"\b(\d+)\.(\d+)(?:\.(\d+))?\b", version_output)
        cli_major = int(version_match.group(1)) if version_match else None
        target_major = mapping.get("target_kicad_major")
        version_ok = version_run.returncode == 0 and cli_major == target_major
        cmd = [str(cli_path), "pcb", "drc", "--output", str(drc_json), "--format", "json",
               "--severity-all", "--schematic-parity", "--exit-code-violations", str(staged_board)]
        completed = None
        if version_ok:
            completed = subprocess.run(cmd, cwd=str(stage), capture_output=True, text=True,
                                       check=False, timeout=180)
            log_path.write_text("VERSION_COMMAND=" + json.dumps([str(cli_path), "--version"]) +
                                "\nVERSION_EXIT=" + str(version_run.returncode) +
                                "\nVERSION_OUTPUT:\n" + version_output +
                                "\nCOMMAND=" + json.dumps(cmd) +
                                "\nEXIT=" + str(completed.returncode) +
                                "\nSTDOUT:\n" + completed.stdout +
                                "\nSTDERR:\n" + completed.stderr, encoding="utf-8")
        else:
            log_path.write_text("VERSION_COMMAND=" + json.dumps([str(cli_path), "--version"]) +
                                "\nVERSION_EXIT=" + str(version_run.returncode) +
                                "\nVERSION_OUTPUT:\n" + version_output + "\nVERSION_MISMATCH\n", encoding="utf-8")

        report_valid = False
        report_error = "KiCad DRC was not executed"
        if completed is not None and completed.returncode in (0, 5) and drc_json.is_file():
            try:
                report_data = load_json(drc_json)
                report_valid, report_error = validate_kicad_report(report_data)
            except (OSError, ValueError, json.JSONDecodeError) as exc:
                report_error = f"Cannot parse DRC JSON: {exc}"
        if not version_ok:
            status = "KICAD_VERSION_MISMATCH"
        elif completed is None or completed.returncode not in (0, 5):
            status = "CONFIG_REJECTED_OR_EXECUTION_ERROR"
        elif not drc_json.is_file() or not report_valid:
            status = "INVALID_DRC_JSON"
        else:
            status = "DRC_EXECUTED_WITHOUT_VIOLATIONS" if completed.returncode == 0 else "DRC_EXECUTED_WITH_VIOLATIONS"

        if report_valid:
            report_ignored = report_data.get("ignored_checks", [])
            report_ignored_keys = [item.get("key") for item in report_ignored
                                   if isinstance(item, dict) and isinstance(item.get("key"), str)]
            ignored_inventory["ignored_rule_ids"] = sorted(set(ignored_inventory["ignored_rule_ids"]) | set(report_ignored_keys))
            if report_ignored:
                ignored_inventory["status"] = "REVIEW"
        command_has_full_scope = all(flag in cmd for flag in ("--severity-all", "--schematic-parity"))
        manifest["ignored_rule_inventory"] = ignored_inventory
        manifest["kicad_validation"] = {
            "status": status,
            "severity_scope_status": "PASS" if command_has_full_scope and version_ok and report_valid else "FAIL",
            "exit_code": completed.returncode if completed is not None else version_run.returncode,
            "version_command": [str(cli_path), "--version"],
            "version_output": version_output[:4000],
            "version_exit_code": version_run.returncode,
            "version_major": cli_major,
            "target_major": target_major,
            "cli_executable": str(cli_path),
            "cli_executable_sha256": sha256_file(cli_path),
            "command": cmd,
            "log": str(log_path),
            "log_sha256": sha256_file(log_path),
            "drc_json": str(drc_json) if drc_json.exists() else None,
            "drc_json_sha256": sha256_file(drc_json) if drc_json.exists() else None,
            "report_validation_error": None if report_valid else report_error,
        }

    manifest_path = out_dir / "r5_drc_configuration.json"
    out_dir.mkdir(parents=True, exist_ok=True)
    manifest_path.write_text(json.dumps(manifest, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    return {"manifest": str(manifest_path), "status": manifest["kicad_validation"]["status"],
            "selected_rule_count": len(selected), "native_constraint_count": len(native_selected),
            "generated_custom_rule_count": len(generated_rules), "stage": str(stage)}

def kicad_findings(data: dict[str, Any]) -> list[dict[str, Any]]:
    """Return only board DRC violations; connectivity/parity are separate domains."""
    return [item for item in data.get("violations", [])
            if isinstance(item, dict) and not item.get("excluded", False)]


def kicad_excluded_findings(data: dict[str, Any]) -> list[dict[str, Any]]:
    return [item for item in data.get("violations", [])
            if isinstance(item, dict) and item.get("excluded", False)]

def norm_severity(value: Any) -> str | None:
    if not isinstance(value, str):
        return None
    v = value.lower()
    if v in {"error", "fatal"}:
        return "ERROR"
    if v in {"warning", "warn"}:
        return "WARNING"
    return None


def get_copper_rule_groups(data: dict[str, Any]) -> dict[str, list[dict[str, Any]]]:
    groups: dict[str, list[dict[str, Any]]] = defaultdict(list)
    for finding in data.get("findings", []):
        if isinstance(finding, dict) and isinstance(finding.get("rule_id"), str):
            groups[finding["rule_id"]].append(finding)
    return groups


def find_rule_id_in_kicad(finding: dict[str, Any]) -> str | None:
    for key in ("rule_id", "rule_name", "rule"):
        value = finding.get(key)
        if isinstance(value, str):
            match = re.search(r"(?:COPPER_R5_|COPPER::)([A-Za-z0-9_.-]+)", value)
            if match:
                return match.group(1)
    description = finding.get("description")
    if isinstance(description, str):
        match = re.search(r"COPPER_R5_([A-Za-z0-9_.-]+)", description)
        if match:
            return match.group(1)
    return None


def _coordinate_to_nm(value: Any, units: str) -> int | None:
    scales = {"mm": 1_000_000, "mils": 25_400, "in": 25_400_000}
    scale = scales.get(units.casefold())
    if scale is None or isinstance(value, bool):
        return None
    try:
        number = Decimal(str(value))
        if not number.is_finite():
            return None
        scaled = (number * scale).quantize(Decimal(1), rounding=ROUND_HALF_UP)
        return int(scaled)
    except (InvalidOperation, TypeError, ValueError, OverflowError):
        return None


def get_pos_nm(obj: dict[str, Any], units: str) -> tuple[int, int] | None:
    pos = obj.get("pos")
    if not isinstance(pos, dict) or "x" not in pos or "y" not in pos:
        return None
    x = _coordinate_to_nm(pos["x"], units)
    y = _coordinate_to_nm(pos["y"], units)
    if x is None or y is None:
        return None
    return x, y


def kicad_geometry(finding: dict[str, Any], units: str) -> tuple[int, int] | None:
    pos = get_pos_nm(finding, units)
    if pos:
        return pos
    items = finding.get("items")
    if isinstance(items, list):
        positions = [p for item in items if isinstance(item, dict) if (p := get_pos_nm(item, units))]
        if positions:
            return positions[0]
    return None


def kicad_layers(finding: dict[str, Any]) -> set[str]:
    values: set[str] = set()
    for source in [finding] + [x for x in finding.get("items", []) if isinstance(x, dict)]:
        for key in ("layer", "layer_name"):
            value = source.get(key)
            if isinstance(value, str) and value.strip():
                values.add(value.strip().casefold())
        raw_layers = source.get("layers")
        if isinstance(raw_layers, list):
            values.update(x.strip().casefold() for x in raw_layers
                          if isinstance(x, str) and x.strip())
    return values


def kicad_nets(finding: dict[str, Any]) -> set[str]:
    values: set[str] = set()
    for source in [finding] + [x for x in finding.get("items", []) if isinstance(x, dict)]:
        for key in ("net", "net_name"):
            value = source.get(key)
            if isinstance(value, str) and value.strip():
                values.add(value.strip().casefold())
    return values


def compare_context(copper_finding: dict[str, Any], kicad_finding: dict[str, Any]) -> dict[str, str]:
    copper_layer = copper_finding.get("layer")
    native_layers = kicad_layers(kicad_finding)
    if isinstance(copper_layer, str) and copper_layer:
        layer = "MATCH" if copper_layer.casefold() in native_layers else (
            "MISMATCH" if native_layers else "NOT_AVAILABLE")
    else:
        layer = "NOT_APPLICABLE"

    copper_nets = {v.casefold() for v in (copper_finding.get("net_a"), copper_finding.get("net_b"))
                   if isinstance(v, str) and v}
    native_net_names = kicad_nets(kicad_finding)
    if copper_nets:
        net = "MATCH" if copper_nets == native_net_names else (
            "MISMATCH" if native_net_names else "NOT_AVAILABLE")
    else:
        net = "NOT_APPLICABLE"
    return {"layer_match": layer, "net_match": net}


def configuration_rule_status(entry: dict[str, Any], configuration: dict[str, Any] | None) -> tuple[bool, str | None]:
    if configuration is None:
        return False, "Configuration manifest was not supplied; effective thresholds cannot be proven equivalent."
    if configuration.get("schema") != "copper.r5.drc-configuration" or configuration.get("schema_version") != 1:
        return False, "Unsupported configuration manifest schema/version."
    if not configuration.get("_runtime_integrity_verified", False):
        return False, "Configuration artifacts, hashes and KiCad execution evidence were not verified by this diff invocation."
    inventory = configuration.get("ignored_rule_inventory", {})
    if not isinstance(inventory, dict) or inventory.get("status") != "PASS":
        return False, "Ignored-rule inventory is not proven complete and clean for this staged project."
    exclusion_count = inventory.get("drc_exclusion_count")
    ignored_ids = inventory.get("ignored_rule_ids")
    if isinstance(exclusion_count, bool) or not isinstance(exclusion_count, int) or exclusion_count != 0:
        return False, "The staged board contains unknown/nonzero DRC exclusions whose per-finding effect is not isolated."
    if not isinstance(ignored_ids, list) or any(not isinstance(value, str) or not value for value in ignored_ids):
        return False, "The staged ignored-rule inventory is malformed."
    ignored = set(ignored_ids)
    native_type = entry.get("kicad_drc_type")
    if isinstance(native_type, str) and native_type in ignored:
        return False, f"KiCad rule {native_type!r} is configured with severity 'ignore'."
    custom = configuration.get("custom_rules", {})
    if not isinstance(custom, dict):
        return False, "Custom-rule manifest section is malformed."
    preserved_count = custom.get("preserved_existing_count", 0)
    if isinstance(preserved_count, bool) or not isinstance(preserved_count, int) or preserved_count != 0:
        return False, "Pre-existing .kicad_dru rules were preserved; their interaction with this check is not isolated."
    selected_rows = configuration.get("selected_rules", [])
    if not isinstance(selected_rows, list) or any(not isinstance(row, dict) for row in selected_rows):
        return False, "Selected-rule inventory is malformed."
    selected = {r.get("rule_id"): r for r in selected_rows}
    if len(selected) != len(selected_rows):
        return False, "Selected-rule inventory contains duplicate identifiers."
    rule_id = entry.get("rule_id")
    if rule_id not in selected:
        return False, "Rule was not selected for this board/process profile."
    native_key = entry.get("native_project_key")
    if native_key:
        constraint = configuration.get("native_constraints", {}).get(native_key)
        if not isinstance(constraint, dict):
            return False, f"Native project constraint {native_key} is missing from the config manifest."
        if not constraint.get("threshold_matches_profile", False):
            return False, f"Effective {native_key} threshold is stricter/different from the fabrication profile."
    elif entry.get("group") == "custom_rule":
        generated = set(custom.get("generated_rule_ids", []))
        if rule_id not in generated:
            return False, "Mapped custom rule was not generated into the staged .kicad_dru."
    else:
        return False, "Rule has no verified KiCad native/custom configuration path."
    validation = configuration.get("kicad_validation", {})
    if not isinstance(validation, dict):
        return False, "KiCad validation manifest section is malformed."
    if validation.get("status") not in {"DRC_EXECUTED_WITHOUT_VIOLATIONS", "DRC_EXECUTED_WITH_VIOLATIONS"}:
        return False, "KiCad did not successfully execute DRC using this generated configuration."
    if validation.get("severity_scope_status") != "PASS":
        return False, "KiCad severity scope was not proven by the recorded invocation."
    return True, None


def verify_configuration_artifacts(configuration: dict[str, Any], rules_path: Path,
                                   mapping_path: Path, kicad_json_path: Path) -> None:
    """Fail closed unless every input, staged artifact, CLI invocation and report matches its manifest."""
    source = configuration.get("source", {})
    artifacts = configuration.get("artifacts", {})
    validation = configuration.get("kicad_validation", {})
    expected_inputs = (("fabrication_rules", rules_path), ("mapping", mapping_path))
    for name, supplied in expected_inputs:
        recorded = source.get(name)
        if not recorded or Path(recorded).resolve() != supplied.resolve():
            raise ValueError(f"Configuration manifest {name} path does not match this diff invocation")
        if source.get(f"{name}_sha256") != sha256_file(supplied):
            raise ValueError(f"Configuration manifest {name} hash does not match the supplied file")
    source_paths: dict[str, Path] = {}
    for name in ("board", "project"):
        path_text = source.get(name)
        if not path_text:
            raise ValueError(f"Configuration manifest is missing source {name} path")
        path = Path(path_text)
        if not path.is_file() or source.get(f"{name}_sha256") != sha256_file(path):
            raise ValueError(f"Source {name} is missing or its hash changed after staging")
        source_paths[name] = path
    existing_dru = source.get("existing_custom_rules")
    existing_dru_hash = source.get("existing_custom_rules_sha256")
    if existing_dru is None:
        if existing_dru_hash is not None:
            raise ValueError("Manifest records a hash for a missing source .kicad_dru")
    else:
        existing_path = Path(existing_dru)
        if not existing_path.is_file() or not existing_dru_hash or existing_dru_hash != sha256_file(existing_path):
            raise ValueError("Source .kicad_dru is missing or its hash changed after staging")
    for prefix, path_key in (("staged_board", "staged_board"),
                             ("staged_project", "staged_project"),
                             ("staged_custom_rules", "staged_custom_rules")):
        path_text = artifacts.get(path_key)
        hash_text = artifacts.get(f"{path_key}_sha256")
        if not path_text:
            raise ValueError(f"Manifest is missing {path_key} path")
        path = Path(path_text)
        if not path.is_file() or not hash_text or hash_text != sha256_file(path):
            raise ValueError(f"Staged artifact {path_key} is missing or its hash changed")
    staged_board_path = Path(artifacts["staged_board"])
    if staged_board_path.name != source_paths["board"].name:
        raise ValueError("Staged board name does not match the source board")
    if sha256_file(staged_board_path) != source.get("board_sha256"):
        raise ValueError("Staged board bytes differ from the source board")
    staged_project_path = Path(artifacts["staged_project"])
    if staged_project_path.name != source_paths["project"].name:
        raise ValueError("Staged project name does not match the source project")
    staged_project = load_json(staged_project_path)
    source_project = load_json(source_paths["project"])
    if not isinstance(staged_project, dict) or not isinstance(source_project, dict):
        raise ValueError("Source/staged KiCad project is not a JSON object")
    design = staged_project.get("board", {}).get("design_settings", {})
    project_inventory = _project_rule_inventory(staged_project)
    recorded_inventory = configuration.get("ignored_rule_inventory", {})
    if project_inventory.get("ignored_rule_ids") != recorded_inventory.get("ignored_rule_ids"):
        # CLI report ignored keys, if present, are additive and are verified separately below.
        report_path = validation.get("drc_json")
        report = load_json(Path(report_path)) if report_path and Path(report_path).is_file() else {}
        report_keys = [item.get("key") for item in report.get("ignored_checks", [])
                       if isinstance(item, dict) and isinstance(item.get("key"), str)]
        expected = sorted(set(project_inventory.get("ignored_rule_ids", [])) | set(report_keys))
        if expected != recorded_inventory.get("ignored_rule_ids"):
            raise ValueError("Ignored-rule inventory in manifest does not match the staged project/DRC report")
    if project_inventory.get("drc_exclusion_count") != recorded_inventory.get("drc_exclusion_count"):
        raise ValueError("DRC exclusion inventory does not match the staged project")
    if (recorded_inventory.get("rule_severity_count") != project_inventory.get("rule_severity_count")
            or recorded_inventory.get("source") != "staged_project.board.design_settings"):
        raise ValueError("Rule-severity inventory metadata does not match the staged project")
    if recorded_inventory.get("drc_exclusions_sha256") != project_inventory.get("drc_exclusions_sha256"):
        raise ValueError("DRC exclusion hash does not match the staged project")
    # The only allowed project-file changes are the generated board.design_settings.rules values.
    source_design = source_project.get("board", {}).get("design_settings", {})
    staged_design = staged_project.get("board", {}).get("design_settings", {})
    source_rules_obj = source_design.get("rules", {}) if isinstance(source_design, dict) else {}
    staged_rules_obj = staged_design.get("rules", {}) if isinstance(staged_design, dict) else {}
    if not isinstance(source_rules_obj, dict) or not isinstance(staged_rules_obj, dict):
        raise ValueError("Source or staged native rule container is malformed")
    comparison_project = json.loads(json.dumps(source_project))
    expected_board = comparison_project.setdefault("board", {})
    if not isinstance(expected_board, dict):
        raise ValueError("Source project board object is malformed")
    expected_design = expected_board.setdefault("design_settings", {})
    if not isinstance(expected_design, dict):
        raise ValueError("Source project design_settings object is malformed")
    expected_design["rules"] = staged_rules_obj
    if comparison_project != staged_project:
        raise ValueError("Staged project contains changes outside the native design-rule thresholds")
    process = configuration.get("process", {})
    if not isinstance(process, dict):
        raise ValueError("Configuration process selectors are malformed")
    expected_layers = board_copper_layers(source_paths["board"])
    if process.get("copper_layers") != expected_layers:
        raise ValueError("Configured copper-layer count does not match the source board")
    copper_oz_x10 = process.get("copper_oz_x10")
    edge = process.get("edge")
    mask_color = process.get("mask_color")
    if isinstance(copper_oz_x10, bool) or copper_oz_x10 not in {10, 20, 25, 35, 45}:
        raise ValueError("Configured copper weight is invalid")
    if not isinstance(edge, str) or not isinstance(mask_color, str):
        raise ValueError("Configured edge/mask selectors are invalid")
    mapping, raw_rules = validate_mapping(rules_path, mapping_path)
    recomputed_selected = select_rules(mapping, raw_rules, expected_layers, copper_oz_x10, edge, mask_color)
    selected_rows = configuration.get("selected_rules")
    if not isinstance(selected_rows, list):
        raise ValueError("Manifest selected_rules is not an array")
    if [row.get("rule_id") for row in selected_rows if isinstance(row, dict)] != [row["rule_id"] for row in recomputed_selected]:
        raise ValueError("Manifest selected-rule inventory does not match the source profile/process selectors")
    if len(selected_rows) != len(recomputed_selected):
        raise ValueError("Manifest selected-rule inventory is malformed")
    native_constraints = configuration.get("native_constraints", {})
    if not isinstance(native_constraints, dict):
        raise ValueError("Native constraint inventory is malformed")
    expected_native = {row.get("native_project_key") for row in recomputed_selected
                       if row.get("native_project_key")}
    if set(native_constraints) != expected_native:
        raise ValueError("Native constraint inventory does not match the selected profile rules")
    for key, item in native_constraints.items():
        if not isinstance(item, dict):
            raise ValueError(f"Native constraint manifest for {key} is malformed")
        actual = design.get("rules", {}).get(key)
        previous = source_rules_obj.get(key, 0.0)
        selected_rule = next(row for row in recomputed_selected if row.get("native_project_key") == key)
        target = mm_value(int(selected_rule["value_nm"]))
        if isinstance(previous, bool) or not isinstance(previous, (int, float)) or not math.isfinite(float(previous)) or float(previous) < 0:
            raise ValueError(f"Source project native constraint {key} is invalid")
        expected_effective = max(float(previous), target)
        if isinstance(actual, bool) or not isinstance(actual, (int, float)):
            raise ValueError(f"Staged project lost native constraint {key}")
        if (not math.isclose(float(actual), expected_effective, abs_tol=1e-9)
                or not math.isclose(float(item.get("target_mm", float("nan"))), target, abs_tol=1e-9)
                or not math.isclose(float(item.get("existing_mm", float("nan"))), float(previous), abs_tol=1e-9)
                or not math.isclose(float(item.get("effective_mm", float("nan"))), expected_effective, abs_tol=1e-9)
                or bool(item.get("threshold_matches_profile")) != math.isclose(expected_effective, target, abs_tol=1e-9)):
            raise ValueError(f"Staged project native constraint {key} differs from the recomputed profile")
    dru_path = Path(artifacts["staged_custom_rules"])
    dru_text = dru_path.read_text(encoding="utf-8")
    custom_rows = [row for row in recomputed_selected if row.get("group") == "custom_rule"
                   and row.get("custom_constraint") and row.get("custom_condition")]
    generated_ids = [row["rule_id"] for row in custom_rows]
    custom_manifest = configuration.get("custom_rules", {})
    if custom_manifest.get("generated_rule_ids") != generated_ids or custom_manifest.get("generated_count") != len(generated_ids):
        raise ValueError("Generated custom-rule inventory does not match the selected fabrication profile")
    for rule_id in generated_ids:
        if f'COPPER_R5_{rule_id}' not in dru_text:
            raise ValueError(f"Staged .kicad_dru is missing generated rule {rule_id}")
    preserved_count = len(balanced_rule_forms(Path(existing_dru).read_text(encoding="utf-8-sig"))) if existing_dru else 0
    if custom_manifest.get("preserved_existing_count") != preserved_count:
        raise ValueError("Preserved .kicad_dru rule count does not match the source project")
    if existing_dru:
        existing_forms = balanced_rule_forms(Path(existing_dru).read_text(encoding="utf-8-sig"))
        for form in existing_forms:
            if form not in dru_text:
                raise ValueError("Staged .kicad_dru does not preserve every source custom rule")

    cli = validation.get("cli_executable")
    if not cli or not Path(cli).is_file() or validation.get("cli_executable_sha256") != sha256_file(Path(cli)):
        raise ValueError("Recorded KiCad CLI executable is missing or its hash changed")
    if validation.get("version_exit_code") != 0:
        raise ValueError("Recorded KiCad CLI --version command did not succeed")
    if validation.get("version_major") != configuration.get("target_kicad_major"):
        raise ValueError("Recorded KiCad CLI major version does not match the mapping target")
    command = validation.get("command")
    if not isinstance(command, list) or not all(flag in command for flag in
            ("pcb", "drc", "--format", "json", "--severity-all", "--schematic-parity", "--exit-code-violations")):
        raise ValueError("Recorded KiCad CLI command does not prove complete DRC severity/schematic-parity scope")
    if str(Path(artifacts["staged_board"]).resolve()) not in command:
        raise ValueError("Recorded KiCad CLI command did not run against the staged board")
    log_path = validation.get("log")
    if not log_path or not Path(log_path).is_file() or validation.get("log_sha256") != sha256_file(Path(log_path)):
        raise ValueError("KiCad execution log is missing or its hash changed")
    if validation.get("severity_scope_status") != "PASS":
        raise ValueError("KiCad command did not prove severity/schematic-parity scope")
    if validation.get("status") not in {"DRC_EXECUTED_WITHOUT_VIOLATIONS", "DRC_EXECUTED_WITH_VIOLATIONS"}:
        raise ValueError("Manifest does not record a successful KiCad DRC execution")
    log_text = Path(log_path).read_text(encoding="utf-8")
    expected_command_line = "COMMAND=" + json.dumps(command)
    if expected_command_line not in log_text or f"EXIT={validation.get('exit_code')}" not in log_text:
        raise ValueError("KiCad execution log does not match the recorded command/exit code")
    if "VERSION_COMMAND=" + json.dumps(validation.get("version_command")) not in log_text:
        raise ValueError("KiCad execution log does not match the recorded version command")
    if validation.get("exit_code") not in (0, 5):
        raise ValueError("KiCad DRC exit code is not an accepted successful-run code")
    expected_status = ("DRC_EXECUTED_WITHOUT_VIOLATIONS" if validation.get("exit_code") == 0
                       else "DRC_EXECUTED_WITH_VIOLATIONS")
    if validation.get("status") != expected_status:
        raise ValueError("KiCad DRC status is inconsistent with its recorded exit code")
    report_path = validation.get("drc_json")
    if not report_path or Path(report_path).resolve() != kicad_json_path.resolve():
        raise ValueError("Supplied KiCad DRC JSON path does not match the report recorded in the manifest")
    if not Path(report_path).is_file() or validation.get("drc_json_sha256") != sha256_file(Path(report_path)):
        raise ValueError("KiCad DRC JSON is missing or its hash changed")
    report = load_json(Path(report_path))
    valid, reason = validate_kicad_report(report)
    if not valid:
        raise ValueError(f"KiCad DRC report failed schema validation: {reason}")
    if report.get("kicad_version", "").split(".")[0] != str(configuration.get("target_kicad_major")):
        raise ValueError("DRC report KiCad version major does not match the staged CLI target")
    report_source = report.get("source", "")
    if Path(report_source).name != staged_board_path.name:
        raise ValueError("DRC report source does not identify the staged board used by the CLI")
    if "included_severities" in report and not {"error", "warning", "exclusion"}.issubset(set(report["included_severities"])):
        raise ValueError("DRC report severity inventory contradicts the --severity-all execution claim")
    configuration["_runtime_integrity_verified"] = True

def _finding_uuids(finding: dict[str, Any]) -> set[str]:
    values: set[str] = set()
    for key in ("object_uuid_a", "object_uuid_b"):
        value = finding.get(key)
        if isinstance(value, str) and value:
            values.add(value.casefold())
    raw_object_uuids = finding.get("object_uuids")
    if isinstance(raw_object_uuids, list):
        values.update(value.casefold() for value in raw_object_uuids
                      if isinstance(value, str) and value)
    for source in [finding] + [item for item in finding.get("items", []) if isinstance(item, dict)]:
        for key in ("uuid", "item_uuid"):
            value = source.get(key)
            if isinstance(value, str) and value:
                values.add(value.casefold())
        raw = source.get("uuids")
        if isinstance(raw, list):
            values.update(value.casefold() for value in raw if isinstance(value, str) and value)
    return values


def _distance_within(a: tuple[int, int], b: tuple[int, int], tolerance_nm: int) -> bool:
    """Axis-aligned (L-infinity) tolerance, matching the native integer geometry contract."""
    if tolerance_nm < 0:
        return False
    return abs(a[0] - b[0]) <= tolerance_nm and abs(a[1] - b[1]) <= tolerance_nm


def compare_drc(copper_data: dict[str, Any], kicad_data: dict[str, Any], mapping: dict[str, Any],
                tolerance_nm: int, configuration: dict[str, Any] | None = None) -> dict[str, Any]:
    if copper_data.get("schema") != "copper.engineering-findings":
        raise ValueError("Unsupported Copper DFM report schema")
    if not isinstance(copper_data.get("findings"), list):
        raise ValueError("Copper report findings must be an array")
    valid_report, report_reason = validate_kicad_report(kicad_data)
    if not valid_report:
        raise ValueError(f"Invalid KiCad DRC report: {report_reason}")
    entries = {entry["rule_id"]: entry for entry in mapping["rules"]}
    copper_groups = get_copper_rule_groups(copper_data)
    kfindings = kicad_findings(kicad_data)
    excluded_kicad = kicad_excluded_findings(kicad_data)
    by_type: dict[str, list[tuple[int, dict[str, Any]]]] = defaultdict(list)
    excluded_by_type: dict[str, list[dict[str, Any]]] = defaultdict(list)
    for index, issue in enumerate(kfindings):
        if isinstance(issue.get("type"), str):
            by_type[issue["type"]].append((index, issue))
    for issue in excluded_kicad:
        if isinstance(issue.get("type"), str):
            excluded_by_type[issue["type"]].append(issue)

    result_rows: list[dict[str, Any]] = []
    excluded = Counter()
    units = kicad_data["coordinate_units"]

    for rule_id, entry in sorted(entries.items()):
        status = entry.get("comparison_status")
        if status != "EQUIVALENT":
            excluded[status or "UNVERIFIED"] += 1
            result_rows.append({"rule_id": rule_id, "comparison_status": status,
                                "classification": "UNVERIFIED", "scored": False,
                                "exclusion_reason": "Mapping is not proven equivalent across geometry and scope."})
            continue
        config_ok, config_reason = configuration_rule_status(entry, configuration)
        if not config_ok:
            excluded["CONFIGURATION_NOT_EQUIVALENT"] += 1
            result_rows.append({"rule_id": rule_id, "comparison_status": status,
                                "classification": "UNVERIFIED", "scored": False,
                                "exclusion_reason": config_reason})
            continue
        native_type = entry.get("kicad_drc_type")
        candidates = [other for other in entries.values()
                      if other.get("comparison_status") == "EQUIVALENT" and other.get("kicad_drc_type") == native_type]
        if not isinstance(native_type, str) or len(candidates) != 1:
            excluded["AMBIGUOUS_KICAD_RULE_TYPE"] += 1
            result_rows.append({"rule_id": rule_id, "comparison_status": status,
                                "classification": "UNVERIFIED", "scored": False,
                                "exclusion_reason": f"KiCad type {native_type!r} is not unique among equivalent mapped rules."})
            continue

        copper_items = copper_groups.get(rule_id, [])
        copper_fails = [finding for finding in copper_items if finding.get("status") == "FAIL"]
        copper_passes = [finding for finding in copper_items if finding.get("status") == "PASS"]
        copper_unknown = [finding for finding in copper_items if finding.get("status") in {"UNVERIFIED", "INVALID_INPUT"}]
        copper_not_applicable = [finding for finding in copper_items if finding.get("status") == "NOT_APPLICABLE"]
        related = by_type.get(native_type, [])
        excluded_related = excluded_by_type.get(native_type, [])
        identified_related = []
        unidentified_related = []
        for index, issue in related:
            identified = find_rule_id_in_kicad(issue)
            if identified is None:
                unidentified_related.append((index, issue))
            elif identified == rule_id:
                identified_related.append((index, issue))
        # A native type may be shared with non-equivalent mappings; only an explicit
        # custom rule marker disambiguates the finding. In the one-to-one type case,
        # unmarked findings are attributable to this sole equivalent mapping.
        if unidentified_related:
            identified_related.extend(unidentified_related)
        related = identified_related

        if excluded_related:
            excluded["EXCLUDED_KICAD_FINDING"] += 1
            result_rows.append({"rule_id": rule_id, "comparison_status": status,
                                "copper_status": "FAIL" if copper_fails else "PASS" if copper_passes else "UNKNOWN",
                                "kicad_excluded_count": len(excluded_related),
                                "classification": "UNVERIFIED", "scored": False,
                                "exclusion_reason": "One or more KiCad findings for this rule/type are excluded; false-positive/negative attribution is unsafe."})
            continue
        if copper_unknown:
            excluded["COPPER_UNVERIFIED"] += 1
            result_rows.append({"rule_id": rule_id, "comparison_status": status,
                                "classification": "UNVERIFIED", "scored": False,
                                "exclusion_reason": "Copper reports UNVERIFIED/INVALID_INPUT for this rule."})
            continue
        if not copper_fails and not copper_passes and copper_not_applicable:
            excluded["NOT_APPLICABLE"] += 1
            result_rows.append({"rule_id": rule_id, "comparison_status": status,
                                "copper_status": "NOT_APPLICABLE", "classification": "NOT_APPLICABLE", "scored": False,
                                "exclusion_reason": "No eligible object exists for this rule in the current board."})
            continue
        if not copper_fails and not copper_passes:
            excluded["COPPER_RESULT_MISSING"] += 1
            result_rows.append({"rule_id": rule_id, "comparison_status": status,
                                "classification": "UNVERIFIED", "scored": False,
                                "exclusion_reason": "Copper report contains no PASS/FAIL result for this rule."})
            continue
        if copper_fails and copper_passes:
            excluded["CONFLICTING_COPPER_RESULTS"] += 1
            result_rows.append({"rule_id": rule_id, "comparison_status": status,
                                "classification": "UNVERIFIED", "scored": False,
                                "exclusion_reason": "Copper emitted both PASS and FAIL results for the same aggregate rule; resolve report semantics first."})
            continue

        if copper_passes:
            if related:
                classification = "CRITICAL_FALSE_NEGATIVE"
                reason = "Copper reports PASS while KiCad reports one or more active findings for the equivalent rule."
            else:
                classification = "AGREEMENT"
                reason = None
            result_rows.append({"rule_id": rule_id, "comparison_status": status,
                                "copper_status": "PASS", "copper_violation_count": 0,
                                "kicad_violation_count": len(related), "classification": classification,
                                "scored": True, "dimensions": {"geometry": "NO_COPPER_VIOLATION",
                                "layer": "NOT_APPLICABLE", "net": "NOT_APPLICABLE", "severity": "NOT_APPLICABLE"},
                                "exclusion_reason": reason})
            continue

        # Build the complete bipartite candidate graph before assigning any pair.
        # Reciprocal degree-one edges are the only acceptable unambiguous matches.
        copper_positions: list[tuple[int, int] | None] = []
        kicad_positions: list[tuple[int, int] | None] = []
        for finding in copper_fails:
            if finding.get("has_location") and isinstance(finding.get("x_nm"), int) and isinstance(finding.get("y_nm"), int):
                copper_positions.append((finding["x_nm"], finding["y_nm"]))
            else:
                copper_positions.append(None)
        for _, finding in related:
            kicad_positions.append(kicad_geometry(finding, units))
        copper_uuid = [_finding_uuids(finding) for finding in copper_fails]
        kicad_uuid = [_finding_uuids(finding) for _, finding in related]
        copper_edges: list[set[int]] = [set() for _ in copper_fails]
        kicad_edges: list[set[int]] = [set() for _ in related]
        geometry_unknown = (
            any(position is None and not copper_uuid[index]
                for index, position in enumerate(copper_positions))
            or any(position is None and not kicad_uuid[index]
                   for index, position in enumerate(kicad_positions))
        )
        for ci, cpos in enumerate(copper_positions):
            for ki, kpos in enumerate(kicad_positions):
                uuid_match = bool(copper_uuid[ci] and kicad_uuid[ki]
                                  and copper_uuid[ci].issubset(kicad_uuid[ki]))
                geometry_match = cpos is not None and kpos is not None and _distance_within(cpos, kpos, tolerance_nm)
                if uuid_match or geometry_match:
                    copper_edges[ci].add(ki)
                    kicad_edges[ki].add(ci)
        ambiguous = any(len(edges) > 1 for edges in copper_edges + kicad_edges)
        unique_pairs = [(ci, next(iter(edges))) for ci, edges in enumerate(copper_edges)
                        if len(edges) == 1 and len(kicad_edges[next(iter(edges))]) == 1]
        matched: list[dict[str, Any]] = []
        for ci, ki in unique_pairs:
            cpos = copper_positions[ci]
            kpos = kicad_positions[ki]
            issue = related[ki][1]
            severity = norm_severity(issue.get("severity"))
            copper_severity = norm_severity(copper_fails[ci].get("severity"))
            severity_match = (severity == copper_severity) if severity and copper_severity else None
            context = compare_context(copper_fails[ci], issue)
            matched.append({"geometry_match": cpos is not None and kpos is not None and _distance_within(cpos, kpos, tolerance_nm),
                            "uuid_match": bool(copper_uuid[ci] and kicad_uuid[ki]
                                               and copper_uuid[ci].issubset(kicad_uuid[ki])),
                            **context, "severity_match": severity_match,
                            "copper_position_nm": list(cpos) if cpos else None,
                            "kicad_position_nm": list(kpos) if kpos else None})
        matched_copper = {ci for ci, _ in unique_pairs}
        matched_kicad = {ki for _, ki in unique_pairs}
        unmatched_copper = [finding for index, finding in enumerate(copper_fails) if index not in matched_copper]
        extra_kicad = [(index, finding) for index, (_, finding) in enumerate(related) if index not in matched_kicad]
        severity_unknown = any(item["severity_match"] is None for item in matched)
        context_mismatch = any(item.get(key) == "MISMATCH" for item in matched
                               for key in ("layer_match", "net_match"))
        severity_mismatch = any(item["severity_match"] is False for item in matched)

        if geometry_unknown or ambiguous or severity_unknown:
            classification = "UNVERIFIED"
            reason = ("At least one finding lacks usable geometry." if geometry_unknown else
                      "Candidate geometry/UUID relationships are not reciprocal one-to-one." if ambiguous else
                      "At least one matched finding has an unknown severity.")
            scored = False
        elif severity_mismatch:
            classification, reason, scored = "RULE_MISMATCH_SEVERITY", "Copper and KiCad severities differ.", True
        elif context_mismatch:
            classification, reason, scored = "RULE_MISMATCH_GEOMETRY_CONTEXT", "Layer or net context differs.", True
        elif matched and not unmatched_copper and not extra_kicad:
            classification, reason, scored = "AGREEMENT", None, True
        elif matched:
            classification, reason, scored = "PARTIAL_AGREEMENT", "Some findings matched, but unmatched findings remain.", True
        elif unmatched_copper and extra_kicad:
            classification, reason, scored = "DISAGREEMENT", "Copper and KiCad findings have no unambiguous matched objects.", True
        elif unmatched_copper:
            classification, reason, scored = "FALSE_POSITIVE", "Copper reports a violation with no corresponding KiCad DRC finding.", True
        elif extra_kicad:
            classification, reason, scored = "FALSE_NEGATIVE", "KiCad reports a violation with no corresponding Copper finding.", True
        else:
            classification, reason, scored = "UNVERIFIED", "No comparable finding evidence was available.", False

        result_rows.append({"rule_id": rule_id, "comparison_status": status,
                            "copper_status": "FAIL", "copper_violation_count": len(copper_fails),
                            "kicad_violation_count": len(related), "matched_count": len(matched),
                            "unmatched_copper_count": len(unmatched_copper),
                            "unmatched_kicad_count": len(extra_kicad),
                            "ambiguous_candidate_count": sum(1 for edges in copper_edges + kicad_edges if len(edges) > 1),
                            "classification": classification, "scored": scored,
                            "dimensions": matched, "geometry_tolerance_nm": tolerance_nm,
                            "exclusion_reason": reason})

    scored_rows = [row for row in result_rows if row.get("scored")]
    agreement_rows = [row for row in scored_rows if row.get("classification") == "AGREEMENT"]
    return {
        "schema": "copper.r5.drc-differential",
        "schema_version": 2,
        "policy": {"rule_equivalence_required": True, "configuration_manifest_required_for_scoring": True,
                   "geometry_tolerance_nm": tolerance_nm,
                   "matching": "reciprocal_unique_candidate_pairs_only",
                   "unconnected_and_schematic_parity_are_separate_domains" : True,
                   "unknown_layer_net_is_not_claimed": True},
        "score": {"eligible_rule_count": len(scored_rows), "scored_rule_count": len(scored_rows),
                  "agreement_count": len(agreement_rows),
                  "agreement_rate": (len(agreement_rows) / len(scored_rows)) if scored_rows else None,
                  "excluded_mapping_rule_count": sum(excluded.values())},
        "classification_counts": dict(Counter(row["classification"] for row in result_rows)),
        "exclusion_counts": dict(excluded),
        "kicad_domains": {
            "board_violations": len(kicad_data["violations"]),
            "active_board_violations": len(kfindings),
            "excluded_board_violations": len(excluded_kicad),
            "unconnected_items": len(kicad_data["unconnected_items"]),
            "schematic_parity": len(kicad_data["schematic_parity"]),
        },
        "unmapped_kicad_violation_count": sum(1 for issue in kfindings if not any(
            row.get("kicad_drc_type") == issue.get("type") for row in mapping["rules"])),
        "results": result_rows,
        "notes": [
            "Agreement rate is agreements divided by all fully comparable equivalent rules; false positives, false negatives and mismatches remain in the denominator.",
            "Findings are paired only by reciprocal unique UUID or geometry candidates; ambiguous relationships are UNVERIFIED.",
            "Excluded KiCad findings are never treated as false negatives.",
            "Unconnected items and schematic-parity findings are reported separately and are not attributed to fabrication-rule mappings.",
            "Only mapping rows marked EQUIVALENT with verified staged configuration and execution evidence are eligible for the score.",
        ],
    }

def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    check = sub.add_parser("validate-mapping", help="Check one-to-one coverage against the source .rules profile")
    check.add_argument("--rules", required=True)
    check.add_argument("--mapping", required=True)
    config = sub.add_parser("configure", help="Stage KiCad project constraints and generated custom rules")
    config.add_argument("--board", required=True)
    config.add_argument("--rules", required=True)
    config.add_argument("--mapping", required=True)
    config.add_argument("--out-dir", required=True)
    config.add_argument("--copper-oz", required=True, choices=["1", "2", "2.5", "3.5", "4.5"])
    config.add_argument("--edge", choices=["routed", "vcut"])
    config.add_argument("--mask-color", choices=["standard", "black_white"], default="standard")
    config.add_argument("--kicad-cli", help="Optional target KiCad 9 CLI for validation")
    diff = sub.add_parser("diff", help="Compare Copper DFM JSON against KiCad DRC JSON")
    diff.add_argument("--copper-json", required=True)
    diff.add_argument("--kicad-json", required=True)
    diff.add_argument("--mapping", required=True)
    diff.add_argument("--rules", required=True)
    diff.add_argument("--configuration-manifest",
                      help="R5.2 staged configuration manifest proving effective profile thresholds")
    diff.add_argument("--out", required=True)
    diff.add_argument("--geometry-tolerance-nm", type=int, default=10000)

    args = parser.parse_args(argv)
    try:
        if args.command == "validate-mapping":
            mapping, raw = validate_mapping(Path(args.rules), Path(args.mapping))
            counts = Counter(item["group"] for item in mapping["rules"])
            print(json.dumps({"status": "PASS", "rule_count": len(raw), "mapping_count": len(mapping["rules"]),
                              "groups": dict(counts)}, indent=2))
            return 0
        if args.command == "configure":
            result = configure_board(args)
            print(json.dumps(result, indent=2))
            return 0 if result["status"] in {"NOT_RUN", "DRC_EXECUTED_WITHOUT_VIOLATIONS", "DRC_EXECUTED_WITH_VIOLATIONS"} else 2
        if args.command == "diff":
            mapping, _ = validate_mapping(Path(args.rules), Path(args.mapping))
            configuration = load_json(Path(args.configuration_manifest)) if args.configuration_manifest else None
            if configuration is not None:
                verify_configuration_artifacts(configuration, Path(args.rules), Path(args.mapping), Path(args.kicad_json))
            report = compare_drc(load_json(Path(args.copper_json)), load_json(Path(args.kicad_json)),
                                 mapping, max(0, args.geometry_tolerance_nm), configuration)
            out = Path(args.out)
            out.parent.mkdir(parents=True, exist_ok=True)
            out.write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
            print(json.dumps({"status": "PASS" if report["score"]["agreement_rate"] == 1.0 else "REVIEW",
                              "scored_rule_count": report["score"]["scored_rule_count"],
                              "agreement_rate": report["score"]["agreement_rate"], "out": str(out)}, indent=2))
            return 0
    except (OSError, ValueError, json.JSONDecodeError, subprocess.SubprocessError) as exc:
        print(f"R5 ERROR: {exc}", file=sys.stderr)
        return 2
    return 2


if __name__ == "__main__":
    raise SystemExit(main())
