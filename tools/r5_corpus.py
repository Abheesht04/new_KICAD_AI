#!/usr/bin/env python3
"""Run a licensed/owned KiCad board corpus through the R5 DRC oracle.

The manifest is explicit about board provenance and license terms. Boards are
never modified; all generated project/configuration artifacts are staged under
--out-dir.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import re
import subprocess
import sys
from pathlib import Path
from typing import Any


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


def slug(value: str) -> str:
    result = re.sub(r"[^A-Za-z0-9_.-]+", "_", value).strip("_.-")
    return result[:64] or "board"


def run(command: list[str], cwd: Path | None = None,
        allowed: set[int] | None = None) -> subprocess.CompletedProcess[str]:
    result = subprocess.run(command, cwd=str(cwd) if cwd else None,
                            capture_output=True, text=True, check=False)
    if allowed is None:
        allowed = {0}
    if result.returncode not in allowed:
        raise RuntimeError(
            f"Command failed ({result.returncode}): {command}\n"
            f"STDOUT:\n{result.stdout}\nSTDERR:\n{result.stderr}"
        )
    return result


def require_manifest(data: Any) -> list[dict[str, Any]]:
    if (not isinstance(data, dict) or
            data.get("schema") != "copper.r5.board-corpus" or
            data.get("schema_version") != 1):
        raise ValueError("Corpus manifest must use schema copper.r5.board-corpus version 1")
    boards = data.get("boards")
    if not isinstance(boards, list) or not boards:
        raise ValueError("Corpus manifest boards must be a non-empty array")
    ids: set[str] = set()
    for index, row in enumerate(boards):
        if not isinstance(row, dict):
            raise ValueError(f"boards[{index}] must be an object")
        board_id = row.get("id")
        if not isinstance(board_id, str) or not board_id.strip() or board_id in ids:
            raise ValueError(f"boards[{index}].id must be unique and non-empty")
        ids.add(board_id)
        for field in ("board", "source", "license", "copper_oz", "edge", "mask_color"):
            if not isinstance(row.get(field), str) or not row[field].strip():
                raise ValueError(f"boards[{index}].{field} must be a non-empty string")
        if row["copper_oz"] not in {"1", "2", "2.5", "3.5", "4.5"}:
            raise ValueError(f"boards[{index}].copper_oz is not supported")
        if row["edge"] not in {"routed", "vcut"}:
            raise ValueError(f"boards[{index}].edge must be routed or vcut")
        if row["mask_color"] not in {"standard", "black_white"}:
            raise ValueError(f"boards[{index}].mask_color must be standard or black_white")
    return boards


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--manifest", required=True)
    parser.add_argument("--copper", required=True)
    parser.add_argument("--kicad-cli", required=True)
    parser.add_argument("--rules", required=True)
    parser.add_argument("--mapping", required=True)
    parser.add_argument("--out-dir", required=True)
    parser.add_argument("--r5-tool", default=str(Path(__file__).resolve().parents[1] / "r5_drc.py"))
    args = parser.parse_args()

    manifest_path = Path(args.manifest).resolve()
    base = manifest_path.parent
    manifest = json.loads(manifest_path.read_text(encoding="utf-8-sig"))
    board_rows = require_manifest(manifest)
    out_dir = Path(args.out_dir).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    rules = Path(args.rules).resolve()
    mapping = Path(args.mapping).resolve()
    copper = Path(args.copper).resolve()
    kicad = Path(args.kicad_cli).resolve()
    r5_tool = Path(args.r5_tool).resolve()
    for path, label in ((rules, "rules"), (mapping, "mapping"),
                        (copper, "Copper executable"), (kicad, "KiCad CLI"),
                        (r5_tool, "R5 tooling")):
        if not path.is_file():
            raise ValueError(f"{label} file does not exist: {path}")

    results: list[dict[str, Any]] = []
    for row in board_rows:
        board_path = (base / row["board"]).resolve()
        if not board_path.is_file() or board_path.suffix.lower() != ".kicad_pcb":
            raise ValueError(f"Board {row['id']} is not an existing .kicad_pcb: {board_path}")
        if not board_path.with_suffix(".kicad_pro").is_file():
            raise ValueError(f"Board {row['id']} is missing companion .kicad_pro")
        item_dir = out_dir / slug(row["id"])
        item_dir.mkdir(parents=True, exist_ok=True)
        mask_for_cli = "green" if row["mask_color"] == "standard" else "black"
        config_command = [
            sys.executable, str(r5_tool), "configure", "--board", str(board_path),
            "--rules", str(rules), "--mapping", str(mapping),
            "--out-dir", str(item_dir / "configuration"),
            "--copper-oz", row["copper_oz"], "--edge", row["edge"],
            "--mask-color", row["mask_color"], "--kicad-cli", str(kicad),
        ]
        config = run(config_command, allowed={0})
        config_result = json.loads(config.stdout)
        config_manifest = json.loads(Path(config_result["manifest"]).read_text(encoding="utf-8"))
        staged_board = Path(config_manifest["artifacts"]["staged_board"])
        kicad_json = Path(config_manifest["kicad_validation"].get("drc_json") or "")
        if not kicad_json.is_file():
            raise RuntimeError(f"KiCad did not produce DRC JSON for corpus board {row['id']}")

        copper_json = item_dir / "copper_dfm.json"
        copper_command = [
            str(copper), "user", "dfm-check", str(staged_board),
            "--rules", str(rules), "--copper-oz", row["copper_oz"],
            "--edge", row["edge"], "--mask-color", mask_for_cli,
            "--json", str(copper_json),
        ]
        copper_run = run(copper_command, allowed={0, 2, 3})
        if not copper_json.is_file():
            raise RuntimeError(f"Copper did not write DFM JSON for corpus board {row['id']}")
        diff_json = item_dir / "drc_differential.json"
        diff_command = [
            sys.executable, str(r5_tool), "diff", "--copper-json", str(copper_json),
            "--kicad-json", str(kicad_json), "--mapping", str(mapping),
            "--rules", str(rules), "--configuration-manifest", str(config_result["manifest"]),
            "--out", str(diff_json),
        ]
        diff_run = run(diff_command, allowed={0})
        diff_report = json.loads(diff_json.read_text(encoding="utf-8"))
        results.append({
            "id": row["id"], "board": str(board_path),
            "board_sha256": sha256_file(board_path),
            "source": row["source"], "license": row["license"],
            "process": {k: row[k] for k in ("copper_oz", "edge", "mask_color")},
            "staged_board": str(staged_board),
            "kicad_validation_status": config_manifest["kicad_validation"]["status"],
            "copper_exit_code": copper_run.returncode,
            "copper_stdout_tail": copper_run.stdout[-2000:],
            "differential_report": str(diff_json),
            "score": diff_report.get("score"),
            "classification_counts": diff_report.get("classification_counts"),
            "commands": {"configure": config_command,
                         "copper_dfm": copper_command, "diff": diff_command},
            "artifacts": {"copper_json": str(copper_json),
                          "kicad_json": str(kicad_json),
                          "diff_json": str(diff_json)},
        })

    report = {
        "schema": "copper.r5.board-corpus-results",
        "schema_version": 1,
        "corpus_manifest": str(manifest_path),
        "corpus_manifest_sha256": sha256_file(manifest_path),
        "rules_sha256": sha256_file(rules),
        "mapping_sha256": sha256_file(mapping),
        "toolchain": {"copper": str(copper), "kicad_cli": str(kicad)},
        "board_count": len(results),
        "results": results,
        "limitations": [
            "This runner does not supply or redistribute third-party boards; each corpus entry must carry source and license/provenance metadata.",
            "Agreement scoring is limited to mapping rows with comparison_status EQUIVALENT.",
            "The generated native KiCad project settings and .kicad_dru must be accepted by the target KiCad CLI; any rejection stops the run.",
        ],
    }
    output = out_dir / "r5_board_corpus_results.json"
    output.write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"R5 corpus run completed: {len(results)} boards")
    print(f"Results: {output}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, ValueError, RuntimeError, json.JSONDecodeError,
            subprocess.SubprocessError) as exc:
        print(f"R5 CORPUS ERROR: {exc}", file=sys.stderr)
        raise SystemExit(2)
