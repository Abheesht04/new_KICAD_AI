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
    copper_oz_x10 = int(round(float(args.copper_oz) * 10))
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

    rules_obj = project_data.setdefault("board", {}).setdefault("design_settings", {}).setdefault("rules", {})
    if not isinstance(rules_obj, dict):
        raise ValueError("KiCad project board.design_settings.rules must be an object")
    native_selected: dict[str, dict[str, Any]] = {}
    for item in selected:
        key = item.get("native_project_key")
        if key:
            target = mm_value(int(item["value_nm"]))
            previous = rules_obj.get(key, 0.0)
            if not isinstance(previous, (int, float)) or not math.isfinite(float(previous)) or float(previous) < 0:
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
        "artifacts": {"staged_board": str(staged_board), "staged_board_sha256": sha256_file(staged_board),
                      "staged_project": str(staged_project), "staged_project_sha256": sha256_file(staged_project),
                      "staged_custom_rules": str(staged_custom), "staged_custom_rules_sha256": sha256_file(staged_custom)},
        "kicad_validation": {"status": "NOT_RUN", "note": "Configuration is generated but has not been accepted by a KiCad CLI run."},
        "limitations": [
            "A successful KiCad CLI parse/DRC run proves the generated configuration was accepted; it does not prove every Copper rule is semantically equivalent.",
            "Only rules marked EQUIVALENT are eligible for R5 differential agreement scoring.",
            "Native global minima can be stricter than a profile threshold; such threshold mismatches are recorded and excluded from equivalent scoring.",
            "Existing custom rules are preserved verbatim; they may add stricter checks beyond the selected profile.",
        ],
    }

    if args.kicad_cli:
        cli = str(Path(args.kicad_cli).resolve())
        drc_json = stage / "kicad_drc.json"
        cmd = [cli, "pcb", "drc", "--output", str(drc_json), "--format", "json",
               "--severity-all", "--exit-code-violations", str(staged_board)]
        completed = subprocess.run(cmd, cwd=str(stage), capture_output=True, text=True, check=False)
        log_path = stage / "kicad_drc.log"
        log_path.write_text("COMMAND=" + json.dumps(cmd) + "\nEXIT=" + str(completed.returncode) +
                            "\nSTDOUT:\n" + completed.stdout + "\nSTDERR:\n" + completed.stderr, encoding="utf-8")
        if completed.returncode not in (0, 5) or not drc_json.is_file():
            status = "CONFIG_REJECTED_OR_EXECUTION_ERROR"
        else:
            report = load_json(drc_json)
            if not isinstance(report, dict) or not isinstance(report.get("violations", []), list):
                status = "INVALID_DRC_JSON"
            else:
                status = "DRC_EXECUTED_WITHOUT_VIOLATIONS" if completed.returncode == 0 else "DRC_EXECUTED_WITH_VIOLATIONS"
        manifest["kicad_validation"] = {
            "status": status, "exit_code": completed.returncode,
            "version_output": (completed.stdout + "\n" + completed.stderr).strip()[:4000],
            "command": cmd, "log": str(log_path),
            "drc_json": str(drc_json) if drc_json.exists() else None,
            "drc_json_sha256": sha256_file(drc_json) if drc_json.exists() else None,
        }

    manifest_path = out_dir / "r5_drc_configuration.json"
    out_dir.mkdir(parents=True, exist_ok=True)
    manifest_path.write_text(json.dumps(manifest, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    return {"manifest": str(manifest_path), "status": manifest["kicad_validation"]["status"],
            "selected_rule_count": len(selected), "native_constraint_count": len(native_selected),
            "generated_custom_rule_count": len(generated_rules), "stage": str(stage)}


def kicad_findings(data: dict[str, Any]) -> list[dict[str, Any]]:
    findings = []
    for item in data.get("violations", []):
        if isinstance(item, dict) and not item.get("excluded", False):
            findings.append(item)
    for item in data.get("unconnected_items", []):
        if isinstance(item, dict) and not item.get("excluded", False):
            findings.append(item)
    return findings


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


def get_pos_nm(obj: dict[str, Any], units: str) -> tuple[int, int] | None:
    pos = obj.get("pos")
    if not isinstance(pos, dict):
        return None
    try:
        x, y = float(pos["x"]), float(pos["y"])
        scale = 1_000_000 if units.lower() == "mm" else 1.0
        if not math.isfinite(x) or not math.isfinite(y):
            return None
        return int(round(x * scale)), int(round(y * scale))
    except (KeyError, TypeError, ValueError, OverflowError):
        return None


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
    if configuration.get("schema") != "copper.r5.drc-configuration":
        return False, "Unsupported configuration manifest schema."
    preserved = configuration.get("custom_rules", {}).get("preserved_existing_count", 0)
    if preserved:
        return False, "Pre-existing .kicad_dru rules were preserved; their interaction with this check is not isolated."
    selected = {r.get("rule_id"): r for r in configuration.get("selected_rules", []) if isinstance(r, dict)}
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
        generated = set(configuration.get("custom_rules", {}).get("generated_rule_ids", []))
        if rule_id not in generated:
            return False, "Mapped custom rule was not generated into the staged .kicad_dru."
    else:
        return False, "Rule has no verified KiCad native/custom configuration path."
    validation = configuration.get("kicad_validation", {})
    if validation.get("status") not in {"DRC_EXECUTED_WITHOUT_VIOLATIONS", "DRC_EXECUTED_WITH_VIOLATIONS"}:
        return False, "KiCad did not successfully execute DRC using this generated configuration."
    return True, None


def compare_drc(copper_data: dict[str, Any], kicad_data: dict[str, Any], mapping: dict[str, Any], tolerance_nm: int, configuration: dict[str, Any] | None = None) -> dict[str, Any]:
    if copper_data.get("schema") != "copper.engineering-findings":
        raise ValueError("Unsupported Copper DFM report schema")
    if not isinstance(copper_data.get("findings"), list):
        raise ValueError("Copper report findings must be an array")
    if not isinstance(kicad_data.get("violations", []), list):
        raise ValueError("KiCad DRC violations must be an array")
    entries = {entry["rule_id"]: entry for entry in mapping["rules"]}
    copper_groups = get_copper_rule_groups(copper_data)
    kfindings = kicad_findings(kicad_data)
    by_type: dict[str, list[dict[str, Any]]] = defaultdict(list)
    for issue in kfindings:
        issue_type = issue.get("type")
        if isinstance(issue_type, str):
            by_type[issue_type].append(issue)
    result_rows = []
    excluded = Counter()
    used_kicad: set[int] = set()
    units = str(kicad_data.get("coordinate_units", "mm"))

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
        copper_items = copper_groups.get(rule_id, [])
        copper_fails = [f for f in copper_items if f.get("status") == "FAIL"]
        copper_passes = [f for f in copper_items if f.get("status") == "PASS"]
        copper_unverified = [f for f in copper_items if f.get("status") in {"UNVERIFIED", "INVALID_INPUT"}]
        copper_violations = [f for f in copper_fails]

        if len(candidates) != 1:
            excluded["AMBIGUOUS_KICAD_RULE_TYPE"] += 1
            result_rows.append({"rule_id": rule_id, "comparison_status": status,
                                "classification": "UNVERIFIED", "scored": False,
                                "exclusion_reason": f"KiCad type {native_type!r} is not unique among equivalent mapped rules."})
            continue

        related = []
        for idx, issue in enumerate(kfindings):
            if issue.get("type") == native_type:
                identified = find_rule_id_in_kicad(issue)
                if identified is not None:
                    if identified == rule_id:
                        related.append((idx, issue))
                elif len(candidates) == 1:
                    related.append((idx, issue))
        if copper_unverified:
            excluded["COPPER_UNVERIFIED"] += 1
            result_rows.append({"rule_id": rule_id, "comparison_status": status,
                                "classification": "UNVERIFIED", "scored": False,
                                "exclusion_reason": "Copper reports UNVERIFIED/INVALID_INPUT for this rule."})
            continue

        copper_not_applicable = [f for f in copper_items if f.get("status") == "NOT_APPLICABLE"]
        if not copper_violations and not copper_passes and copper_not_applicable:
            excluded["NOT_APPLICABLE"] += 1
            result_rows.append({"rule_id": rule_id, "comparison_status": status,
                                "copper_status": "NOT_APPLICABLE",
                                "classification": "NOT_APPLICABLE", "scored": False,
                                "exclusion_reason": "No eligible object exists for this rule in the current board."})
            continue
        if not copper_violations and not copper_passes:
            excluded["COPPER_RESULT_MISSING"] += 1
            result_rows.append({"rule_id": rule_id, "comparison_status": status,
                                "classification": "UNVERIFIED", "scored": False,
                                "exclusion_reason": "Copper report contains no PASS/FAIL result for this rule."})
            continue

        # Copper's PASS is an aggregate rule result. A FAIL is per-object and must
        # be paired with a KiCad finding at the same geometry before agreement.
        if copper_violations:
            unmatched_copper = []
            matched = []
            geometry_unknown = False
            for cf in copper_violations:
                cpos = None
                if cf.get("has_location") and isinstance(cf.get("x_nm"), int) and isinstance(cf.get("y_nm"), int):
                    cpos = (cf["x_nm"], cf["y_nm"])
                else:
                    geometry_unknown = True
                match = None
                if cpos is not None:
                    for ki, kf in related:
                        if ki in used_kicad:
                            continue
                        kpos = kicad_geometry(kf, units)
                        if kpos is None:
                            geometry_unknown = True
                            continue
                        if math.hypot(cpos[0] - kpos[0], cpos[1] - kpos[1]) <= tolerance_nm:
                            match = (ki, kf, kpos)
                            break
                if match:
                    used_kicad.add(match[0])
                    kseverity = norm_severity(match[1].get("severity"))
                    cseverity = cf.get("severity")
                    severity_match = (kseverity == cseverity) if kseverity else None
                    context = compare_context(cf, match[1])
                    matched.append({"geometry_match": True, **context,
                                    "severity_match": severity_match,
                                    "copper_position_nm": list(cpos), "kicad_position_nm": list(match[2])})
                else:
                    unmatched_copper.append(cf)
            extra_kicad = [(ki, kf) for ki, kf in related if ki not in used_kicad]
            severity_unknown = any(m["severity_match"] is None for m in matched)
            if geometry_unknown or severity_unknown:
                classification = "UNVERIFIED"
            elif matched and not unmatched_copper and not extra_kicad:
                classification = "AGREEMENT"
            elif matched:
                classification = "PARTIAL_AGREEMENT"
            elif unmatched_copper and extra_kicad:
                classification = "DISAGREEMENT"
            elif unmatched_copper:
                classification = "FALSE_POSITIVE"
            elif extra_kicad:
                classification = "FALSE_NEGATIVE"
            else:
                classification = "UNVERIFIED"
            severity_states = [m["severity_match"] for m in matched if m["severity_match"] is not None]
            severity_ok = all(severity_states) if severity_states else None
            context_mismatch = any(
                dimension.get(key) == "MISMATCH"
                for dimension in matched for key in ("layer_match", "net_match"))
            if severity_ok is False:
                classification = "RULE_MISMATCH_SEVERITY"
            elif context_mismatch:
                classification = "RULE_MISMATCH_GEOMETRY_CONTEXT"
            scored = classification == "AGREEMENT" and severity_ok is True and not context_mismatch
            result_rows.append({"rule_id": rule_id, "comparison_status": status,
                                "copper_status": "FAIL", "copper_violation_count": len(copper_violations),
                                "kicad_violation_count": len(related), "matched_count": len(matched),
                                "unmatched_copper_count": len(unmatched_copper),
                                "unmatched_kicad_count": len(extra_kicad),
                                "classification": classification, "scored": scored,
                                "dimensions": matched,
                                "geometry_tolerance_nm": tolerance_nm,
                                "exclusion_reason": None if scored else (
                                    "Geometry is unavailable for one or more findings; no false-positive/false-negative label is safe."
                                    if geometry_unknown else
                                    "Rule-specific findings did not establish full geometry and severity agreement.")})
        else:
            # A PASS is meaningful only if KiCad found no violation for this rule.
            if related:
                classification = "CRITICAL_FALSE_NEGATIVE"
                scored = False
            else:
                classification = "AGREEMENT"
                scored = True
            result_rows.append({"rule_id": rule_id, "comparison_status": status,
                                "copper_status": "PASS", "copper_violation_count": 0,
                                "kicad_violation_count": len(related),
                                "classification": classification, "scored": scored,
                                "dimensions": {"geometry": "NO_VIOLATION_ON_BOTH", "layer": "NOT_APPLICABLE",
                                               "net": "NOT_APPLICABLE", "severity": "NOT_APPLICABLE"},
                                "exclusion_reason": None if scored else "Copper PASS conflicts with one or more KiCad findings."})

    scored_rows = [row for row in result_rows if row.get("scored")]
    agreement_rows = [row for row in scored_rows if row.get("classification") == "AGREEMENT"]
    total = len(scored_rows)
    return {
        "schema": "copper.r5.drc-differential",
        "schema_version": 1,
        "policy": {"rule_equivalence_required": True, "configuration_manifest_required_for_scoring": True,
                   "geometry_tolerance_nm": tolerance_nm,
                   "unknown_layer_net_is_not_claimed": True},
        "score": {"scored_rule_count": total, "agreement_count": len(agreement_rows),
                  "agreement_rate": (len(agreement_rows) / total) if total else None,
                  "excluded_mapping_rule_count": sum(excluded.values())},
        "classification_counts": dict(Counter(row["classification"] for row in result_rows)),
        "exclusion_counts": dict(excluded),
        "unmapped_kicad_violation_count": sum(1 for issue in kfindings if not any(
            row.get("kicad_drc_type") == issue.get("type") for row in mapping["rules"])),
        "results": result_rows,
        "notes": [
            "This report never compares total violation counts as a substitute for rule-level equivalence.",
            "A finding is paired only when the KiCad rule type is unambiguous and positions are available within tolerance.",
            "Layer and net are explicitly marked NOT_AVAILABLE unless both source schemas expose normalized values; they are never inferred from free-form descriptions.",
            "Only mapping rows marked EQUIVALENT are eligible for the agreement rate.",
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
                source = configuration.get("source", {})
                if source.get("fabrication_rules_sha256") != sha256_file(Path(args.rules)) or \
                   source.get("mapping_sha256") != sha256_file(Path(args.mapping)):
                    raise ValueError("Configuration manifest hashes do not match supplied rules/mapping")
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
