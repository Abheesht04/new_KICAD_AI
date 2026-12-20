#!/usr/bin/env python3
"""Deterministic KiCad-library evidence extraction for Copper catalogues.

The native Copper executable parses KiCad symbol/footprint files. This module
coordinates the native extractor, enriches copper.parts-json with explicit
symbol-pin/footprint-pad maps and symbol electrical pin-role specs, and keeps a
separate provenance report. Manufacturer identity and electrical ratings are
never inferred from KiCad library files.
"""
from __future__ import annotations

import hashlib
import json
import os
import pathlib
import subprocess
from typing import Any


class KicadExtractError(RuntimeError):
    pass


def discover_kicad_roots(symbols_root: pathlib.Path | None = None,
                         footprints_root: pathlib.Path | None = None) -> tuple[pathlib.Path, pathlib.Path]:
    if bool(symbols_root) != bool(footprints_root):
        raise KicadExtractError("Supply both --symbols-root and --footprints-root, or neither.")
    if symbols_root and footprints_root:
        symbols = symbols_root.expanduser().resolve(strict=True)
        footprints = footprints_root.expanduser().resolve(strict=True)
        if not symbols.is_dir() or not footprints.is_dir():
            raise KicadExtractError("KiCad symbol and footprint roots must both be directories.")
        return symbols, footprints

    env_symbols = os.environ.get("COPPER_KICAD_SYMBOL_ROOT")
    env_footprints = os.environ.get("COPPER_KICAD_FOOTPRINT_ROOT")
    if env_symbols or env_footprints:
        if not env_symbols or not env_footprints:
            raise KicadExtractError("COPPER_KICAD_SYMBOL_ROOT and COPPER_KICAD_FOOTPRINT_ROOT must be set together.")
        return discover_kicad_roots(pathlib.Path(env_symbols), pathlib.Path(env_footprints))

    candidates: list[tuple[pathlib.Path, pathlib.Path]] = []
    if os.name == "nt":
        program_files = pathlib.Path(os.environ.get("ProgramFiles", r"C:\Program Files"))
        for version in ("9.0", "8.0", "7.0"):
            base = program_files / "KiCad" / version / "share" / "kicad"
            candidates.append((base / "symbols", base / "footprints"))
    elif sys_platform_is_macos():
        base = pathlib.Path("/Applications/KiCad/KiCad.app/Contents/SharedSupport")
        candidates.append((base / "symbols", base / "footprints"))
    else:
        for base in (pathlib.Path("/usr/share/kicad"), pathlib.Path("/usr/local/share/kicad")):
            candidates.append((base / "symbols", base / "footprints"))
    for symbols, footprints in candidates:
        if symbols.is_dir() and footprints.is_dir():
            return symbols.resolve(), footprints.resolve()
    raise KicadExtractError("KiCad libraries were not found. Supply --symbols-root and --footprints-root or set COPPER_KICAD_SYMBOL_ROOT/COPPER_KICAD_FOOTPRINT_ROOT.")


def sys_platform_is_macos() -> bool:
    import sys
    return sys.platform == "darwin"


def _write_text_lf(path: pathlib.Path, value: str) -> None:
    """Write UTF-8 text with LF endings on Python versions lacking Path.write_text(newline=)."""
    with path.open("w", encoding="utf-8", newline="\n") as stream:
        stream.write(value)


def _read_json(path: pathlib.Path) -> dict[str, Any]:
    try:
        value = json.loads(path.read_text(encoding="utf-8-sig"))
    except (OSError, UnicodeError, json.JSONDecodeError) as exc:
        raise KicadExtractError(f"Cannot read JSON {path}: {exc}") from exc
    if not isinstance(value, dict):
        raise KicadExtractError(f"JSON root must be an object: {path}")
    return value


def resolve_catalogue_with_kicad(exe: pathlib.Path, catalogue_path: pathlib.Path,
                                 project: pathlib.Path,
                                 symbols_root: pathlib.Path | None = None,
                                 footprints_root: pathlib.Path | None = None) -> tuple[pathlib.Path, pathlib.Path, dict[str, Any]]:
    """Return (enriched catalogue, evidence report, summary).

    Existing explicit catalogue maps are preserved. Missing maps are proposed
    only for a complete one-to-one match of unique KiCad symbol pin numbers to
    unique footprint pad numbers. All inferred mappings remain unverified in
    the evidence report. KiCad symbol pin electrical types are retained as
    unverified pin-role specifications; no voltage/current ratings are added.
    """
    symbols, footprints = discover_kicad_roots(symbols_root, footprints_root)
    catalogue = _read_json(catalogue_path)
    if catalogue.get("schema") != "copper.parts-json" or not isinstance(catalogue.get("parts"), list):
        raise KicadExtractError(f"Expected copper.parts-json catalogue: {catalogue_path}")

    derived = project / ".copper" / "derived" / "kicad"
    derived.mkdir(parents=True, exist_ok=True)
    digest = hashlib.sha256(catalogue_path.read_bytes()).hexdigest()[:16]
    report_path = derived / f"catalogue_asset_evidence_{digest}.json"
    enriched_path = derived / f"catalogue_enriched_{digest}.json"

    completed = subprocess.run(
        [str(exe), "assets", "map-catalogue", str(catalogue_path),
         "--symbols-root", str(symbols), "--footprints-root", str(footprints),
         "--out", str(report_path)],
        cwd=str(project), text=True, encoding="utf-8", errors="replace",
        capture_output=True, timeout=180, check=False,
    )
    if completed.returncode != 0 or not report_path.is_file():
        detail = (completed.stdout + "\n" + completed.stderr).strip()
        raise KicadExtractError(f"Native KiCad catalogue extraction failed: {detail}")
    report = _read_json(report_path)
    evidence_parts = report.get("parts")
    if not isinstance(evidence_parts, list):
        raise KicadExtractError("Native KiCad evidence report has no parts array.")
    evidence_by_id = {item.get("id"): item for item in evidence_parts if isinstance(item, dict) and isinstance(item.get("id"), str)}

    enriched = json.loads(json.dumps(catalogue))
    counts = {
        "parts": len(enriched["parts"]), "symbols_resolved": 0,
        "footprints_resolved": 0, "pin_maps_added": 0,
        "pin_specs_added": 0, "explicit_maps_preserved": 0,
        "ambiguous_or_incomplete": 0, "missing_assets": 0,
    }
    for part in enriched["parts"]:
        if not isinstance(part, dict):
            raise KicadExtractError("Catalogue parts must be objects.")
        item = evidence_by_id.get(part.get("id"))
        if not item:
            counts["missing_assets"] += 1
            continue
        if item.get("symbol_found") is True and item.get("symbol_is_suggestion") is not True:
            counts["symbols_resolved"] += 1
        if item.get("footprint_found") is True and item.get("footprint_is_suggestion") is not True:
            counts["footprints_resolved"] += 1
        if (item.get("symbol_found") is not True or item.get("symbol_is_suggestion") is True or
                item.get("footprint_found") is not True or item.get("footprint_is_suggestion") is True):
            counts["missing_assets"] += 1
        if part.get("pins"):
            counts["explicit_maps_preserved"] += 1
        elif item.get("exact_number_mapping_candidate") is True:
            proposed = item.get("proposed_pins")
            if isinstance(proposed, list) and proposed:
                part["pins"] = proposed
                counts["pin_maps_added"] += 1
            else:
                counts["ambiguous_or_incomplete"] += 1
        else:
            counts["ambiguous_or_incomplete"] += 1
        if not part.get("pin_specs"):
            specs = item.get("proposed_pin_specs")
            if isinstance(specs, list) and specs:
                part["pin_specs"] = specs
                counts["pin_specs_added"] += len(specs)
        else:
            counts["pin_specs_added"] += 0

    _write_text_lf(enriched_path, json.dumps(enriched, ensure_ascii=False, allow_nan=False, indent=2) + "\n")
    summary_path = derived / f"catalogue_mapping_summary_{digest}.json"
    summary = {
        "schema": "copper.kicad-catalogue-mapping-summary",
        "schema_version": 1,
        "source_catalogue": str(catalogue_path.resolve()),
        "enriched_catalogue": str(enriched_path.resolve()),
        "evidence_report": str(report_path.resolve()),
        "symbols_root": str(symbols), "footprints_root": str(footprints),
        "mapping_policy": "unique exact symbol pin number == footprint pad number",
        "inferred_mappings_are_unverified": True,
        "counts": counts,
        "notes": [
            "KiCad symbol files provide pin names and electrical pin types, not manufacturer electrical ratings.",
            "KiCad footprint files provide pad numbers, pad types, geometry and drill data.",
            "A pin-to-pad relation is not explicitly encoded by KiCad library files; exact unique number matching is a conservative inference and remains unverified.",
            "Ambiguous, multi-unit duplicate-number, extra-pad and missing-asset cases are not auto-mapped.",
        ],
    }
    _write_text_lf(summary_path, json.dumps(summary, ensure_ascii=False, indent=2) + "\n")
    return enriched_path, report_path, summary



def prepare_manus_catalogue_context(enriched_catalogue_path: pathlib.Path,
                                   evidence_report_path: pathlib.Path,
                                   project: pathlib.Path) -> tuple[pathlib.Path, pathlib.Path]:
    """Create compact model context while retaining full native evidence locally.

    The enriched catalogue remains the authoritative local build input. Manus gets
    a minified catalogue copy plus a concise evidence view: exact asset identities,
    resolution status and proposed one-to-one number maps. The enriched catalogue
    carries instance-facing pins and pin roles. Pad geometry, full symbol inventory,
    absolute filesystem paths and raw KiCad metadata remain in the complete local
    evidence report for Copper's own validation and audit trail.
    """
    enriched = _read_json(enriched_catalogue_path)
    if enriched.get("schema") != "copper.parts-json" or not isinstance(enriched.get("parts"), list):
        raise KicadExtractError("Cannot prepare Manus context from an invalid enriched catalogue.")

    # Keep catalogue identity/value/model fields and inferred maps, but remove
    # duplicate raw CSV columns and absolute source-document paths from the model
    # context. The unmodified enriched catalogue remains the native build input.
    compact_catalogue = json.loads(json.dumps(enriched))
    for part in compact_catalogue.get("parts", []):
        if not isinstance(part, dict):
            continue
        part.pop("raw", None)
        part.pop("source_row", None)
        specs = part.get("pin_specs")
        if isinstance(specs, list):
            for spec in specs:
                if isinstance(spec, dict) and isinstance(spec.get("source"), dict):
                    spec["source"].pop("document", None)

    evidence = _read_json(evidence_report_path)
    if evidence.get("schema") != "copper.kicad-catalogue-evidence":
        raise KicadExtractError("Cannot prepare Manus context from an invalid KiCad evidence report.")
    raw_parts = evidence.get("parts")
    if not isinstance(raw_parts, list):
        raise KicadExtractError("KiCad evidence report has no parts array.")

    def select_list(items: Any, fields: tuple[str, ...]) -> list[dict[str, Any]]:
        if not isinstance(items, list):
            return []
        selected: list[dict[str, Any]] = []
        for item in items:
            if isinstance(item, dict):
                selected.append({key: item[key] for key in fields if key in item})
        return selected

    compact_parts: list[dict[str, Any]] = []
    resolved_symbols = resolved_footprints = exact_candidates = explicit_maps = 0
    missing_assets = ambiguous_maps = 0
    for item in raw_parts:
        if not isinstance(item, dict):
            continue
        compact: dict[str, Any] = {}
        scalar_fields = (
            "id", "symbol_id", "footprint_id", "effective_symbol_id",
            "effective_footprint_id", "symbol_found", "footprint_found",
            "symbol_is_suggestion", "footprint_is_suggestion",
            "explicit_mapping_valid", "exact_number_mapping_candidate",
            "resolver_status", "mapping_status",
        )
        compact.update({key: item[key] for key in scalar_fields if key in item})
        compact["proposed_pins"] = select_list(
            item.get("proposed_pins"),
            ("terminal", "symbol_pin", "footprint_pad", "unit", "body_style"),
        )
        specs = select_list(
            item.get("proposed_pin_specs"),
            ("unit", "body_style", "symbol_pin", "role"),
        )
        raw_specs = item.get("proposed_pin_specs")
        if isinstance(raw_specs, list):
            for index, raw_spec in enumerate(raw_specs):
                if index >= len(specs) or not isinstance(raw_spec, dict):
                    continue
                source = raw_spec.get("source")
                if isinstance(source, dict):
                    specs[index]["source"] = {
                        key: source[key] for key in ("url", "status") if key in source
                    }
        compact["proposed_pin_specs"] = specs
        symbol_meta = item.get("symbol_metadata")
        if isinstance(symbol_meta, dict):
            compact["symbol_metadata"] = {
                key: symbol_meta[key]
                for key in ("reference_prefix", "footprint_default", "footprint_filter")
                if key in symbol_meta
            }
        message = item.get("message")
        if message:
            compact["message"] = message
        compact_parts.append(compact)

        symbol_ok = item.get("symbol_found") is True and item.get("symbol_is_suggestion") is not True
        footprint_ok = item.get("footprint_found") is True and item.get("footprint_is_suggestion") is not True
        resolved_symbols += int(symbol_ok)
        resolved_footprints += int(footprint_ok)
        exact_candidates += int(item.get("exact_number_mapping_candidate") is True)
        explicit_maps += int(item.get("explicit_mapping_valid") is True)
        missing_assets += int(not symbol_ok or not footprint_ok)
        ambiguous_maps += int(not item.get("exact_number_mapping_candidate") and
                              not item.get("explicit_mapping_valid") and symbol_ok and footprint_ok)

    compact_evidence = {
        "schema": "copper.kicad-catalogue-evidence",
        "schema_version": 1,
        "mapping_policy": evidence.get("mapping_policy", "exact_unique_pin_number_to_pad_number_only"),
        "mapping_is_unverified_inference": True,
        "context_profile": "manus-compact-v1",
        "omissions": [
            "Full symbol pin inventories and all footprint pad geometry are retained in Copper's full local evidence report.",
            "KiCad library filesystem paths, raw CSV rows and nonessential simulation metadata are retained locally.",
            "Pin-number equality is an unverified inference unless an explicit map is independently verified.",
        ],
        "summary": {
            "parts": len(compact_parts),
            "symbols_resolved": resolved_symbols,
            "footprints_resolved": resolved_footprints,
            "exact_number_mapping_candidates": exact_candidates,
            "explicit_mappings_valid": explicit_maps,
            "missing_assets": missing_assets,
            "ambiguous_or_incomplete_mappings": ambiguous_maps,
        },
        "parts": compact_parts,
    }

    seed = enriched_catalogue_path.read_bytes() + evidence_report_path.read_bytes()
    digest = hashlib.sha256(seed).hexdigest()[:16]
    context_dir = project / ".copper" / "derived" / "manus" / "contexts"
    context_dir.mkdir(parents=True, exist_ok=True)
    compact_catalogue_path = context_dir / f"catalogue_{digest}.json"
    compact_evidence_path = context_dir / f"kicad_evidence_{digest}.json"
    _write_text_lf(
        compact_catalogue_path,
        json.dumps(compact_catalogue, ensure_ascii=False, allow_nan=False, separators=(",", ":")) + "\n",
    )
    _write_text_lf(
        compact_evidence_path,
        json.dumps(compact_evidence, ensure_ascii=False, allow_nan=False, separators=(",", ":")) + "\n",
    )
    return compact_catalogue_path, compact_evidence_path

def load_model_map_file(path: pathlib.Path) -> list[dict[str, Any]]:
    value = _read_json(path)
    if value.get("schema") != "copper.model-maps" or value.get("schema_version") != 1:
        raise KicadExtractError("Model map file must use copper.model-maps schema_version 1.")
    models = value.get("models")
    if not isinstance(models, list):
        raise KicadExtractError("Model map file requires a models array.")
    allowed_elements = {"resistor", "capacitor", "inductor", "voltage_source", "current_source"}
    seen: set[str] = set()
    for index, model in enumerate(models):
        if not isinstance(model, dict):
            raise KicadExtractError(f"models[{index}] must be an object.")
        model_id = model.get("model_id")
        reference = model.get("reference")
        selector = model_id if isinstance(model_id, str) and model_id.strip() else reference
        element = model.get("element")
        pins = model.get("pins")
        if not isinstance(selector, str) or not selector.strip() or selector in seen:
            raise KicadExtractError(f"models[{index}] requires a unique non-empty model_id or reference.")
        if element not in allowed_elements:
            raise KicadExtractError(f"models[{index}].element is unsupported: {element}")
        if not isinstance(pins, list) or not 2 <= len(pins) <= 4 or not all(isinstance(pin, str) and pin for pin in pins):
            raise KicadExtractError(f"models[{index}].pins must contain 2 to 4 ordered symbol pin numbers.")
        if model.get("use_intent_value") is not True:
            raise KicadExtractError(f"models[{index}].use_intent_value must be true; Copper does not infer source values.")
        if set(model) - {"model_id", "reference", "element", "pins", "use_intent_value"}:
            raise KicadExtractError(f"models[{index}] contains unsupported fields.")
        seen.add(selector)
    return models
