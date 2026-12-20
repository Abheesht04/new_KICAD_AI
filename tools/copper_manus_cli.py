#!/usr/bin/env python3
"""First-class user-facing Copper CLI for the Manus engineering workflow.

This is invoked through `copper manus ...`; it is not intended as a separate
PowerShell workflow. The Manus API adapter remains an internal implementation
module. It keeps the API key out of command-line arguments and project files.
"""
from __future__ import annotations

import argparse
import ctypes
from ctypes import wintypes
import datetime as _dt
from decimal import Decimal, InvalidOperation, ROUND_HALF_UP
import getpass
import hashlib
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
from typing import Any

try:
    from .copper_kicad_extract import (
        KicadExtractError, load_model_map_file, resolve_catalogue_with_kicad,
        prepare_manus_catalogue_context,
    )
except ImportError:
    from copper_kicad_extract import (
        KicadExtractError, load_model_map_file, resolve_catalogue_with_kicad,
        prepare_manus_catalogue_context,
    )

ROOT = pathlib.Path(__file__).resolve().parents[1]
RUNNER = ROOT / "tools" / "copper_manus.py"
CREDENTIAL_TARGET = "CopperStudio.Manus.ApiKey"
MAX_CONTEXT_BYTES = 12 * 1024


class CliError(RuntimeError):
    pass


def _write_text_lf(path: pathlib.Path, value: str) -> None:
    """Write UTF-8 text with LF endings without relying on Path.write_text(newline=)."""
    with path.open("w", encoding="utf-8", newline="\n") as stream:
        stream.write(value)


def _credential_manager_available() -> bool:
    return os.name == "nt"


def _wincred_api() -> tuple[Any, Any, Any, Any]:
    if os.name != "nt":
        raise CliError("Windows Credential Manager is available only on Windows; use MANUS_API_KEY in the process environment on this platform.")

    class _FILETIME(ctypes.Structure):
        _fields_ = [("dwLowDateTime", wintypes.DWORD), ("dwHighDateTime", wintypes.DWORD)]

    class _CREDENTIALW(ctypes.Structure):
        _fields_ = [
            ("Flags", wintypes.DWORD),
            ("Type", wintypes.DWORD),
            ("TargetName", wintypes.LPWSTR),
            ("Comment", wintypes.LPWSTR),
            ("LastWritten", _FILETIME),
            ("CredentialBlobSize", wintypes.DWORD),
            ("CredentialBlob", ctypes.POINTER(ctypes.c_ubyte)),
            ("Persist", wintypes.DWORD),
            ("AttributeCount", wintypes.DWORD),
            ("Attributes", ctypes.c_void_p),
            ("TargetAlias", wintypes.LPWSTR),
            ("UserName", wintypes.LPWSTR),
        ]

    advapi = ctypes.WinDLL("Advapi32.dll", use_last_error=True)
    write = advapi.CredWriteW
    write.argtypes = [ctypes.POINTER(_CREDENTIALW), wintypes.DWORD]
    write.restype = wintypes.BOOL
    read = advapi.CredReadW
    read.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD,
                     ctypes.POINTER(ctypes.POINTER(_CREDENTIALW))]
    read.restype = wintypes.BOOL
    delete = advapi.CredDeleteW
    delete.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD]
    delete.restype = wintypes.BOOL
    free = advapi.CredFree
    free.argtypes = [ctypes.c_void_p]
    free.restype = None
    return _CREDENTIALW, write, read, (delete, free)


def store_api_key_windows(api_key: str) -> None:
    credential_type, write, _read, _delete_free = _wincred_api()
    encoded = api_key.encode("utf-8")
    if not encoded or len(encoded) > 5 * 512:
        raise CliError("Manus API key is empty or exceeds the Windows Credential Manager size limit.")
    blob = ctypes.create_string_buffer(encoded)
    credential = credential_type()
    credential.Flags = 0
    credential.Type = 1  # CRED_TYPE_GENERIC
    credential.TargetName = CREDENTIAL_TARGET
    credential.Comment = "Copper Studio Manus API credential"
    credential.CredentialBlobSize = len(encoded)
    credential.CredentialBlob = ctypes.cast(blob, ctypes.POINTER(ctypes.c_ubyte))
    credential.Persist = 2  # CRED_PERSIST_LOCAL_MACHINE (current user profile)
    credential.AttributeCount = 0
    credential.Attributes = None
    credential.TargetAlias = None
    credential.UserName = "Copper Studio"
    if not write(ctypes.byref(credential), 0):
        raise ctypes.WinError(ctypes.get_last_error())


def read_api_key_windows() -> str | None:
    _credential_type, _write, read, (_delete, free) = _wincred_api()
    pointer = ctypes.POINTER(_credential_type)()
    if not read(CREDENTIAL_TARGET, 1, 0, ctypes.byref(pointer)):
        error = ctypes.get_last_error()
        if error in (1168,):  # ERROR_NOT_FOUND
            return None
        raise ctypes.WinError(error)
    try:
        item = pointer.contents
        if item.CredentialBlobSize == 0 or item.CredentialBlobSize > 5 * 512:
            return None
        raw = ctypes.string_at(item.CredentialBlob, item.CredentialBlobSize)
        return raw.decode("utf-8")
    finally:
        free(pointer)


def delete_api_key_windows() -> bool:
    _credential_type, _write, _read, (delete, _free) = _wincred_api()
    if delete(CREDENTIAL_TARGET, 1, 0):
        return True
    error = ctypes.get_last_error()
    if error == 1168:
        return False
    raise ctypes.WinError(error)


def load_api_key() -> tuple[str | None, str]:
    env_value = os.environ.get("MANUS_API_KEY", "").strip()
    if env_value:
        return env_value, "environment"
    if _credential_manager_available():
        stored = read_api_key_windows()
        if stored:
            return stored, "Windows Credential Manager"
    return None, "not configured"


def command_configure(_args: argparse.Namespace) -> int:
    if not _credential_manager_available():
        raise CliError("Secure interactive key storage is currently implemented for Windows Credential Manager. Set MANUS_API_KEY in your shell environment on this platform.")
    print("Copper will store the key in Windows Credential Manager for your Windows user account.")
    print("The key is entered without echo and is never written to the project or command history.")
    key = getpass.getpass("Manus API key: ").strip()
    if not key:
        raise CliError("No key entered; existing credentials were not changed.")
    confirm = getpass.getpass("Confirm Manus API key: ").strip()
    if key != confirm:
        raise CliError("The confirmation did not match; existing credentials were not changed.")
    store_api_key_windows(key)
    print("Manus API key saved to Windows Credential Manager.")
    print("Run `copper manus status` to verify local configuration. No API task was created.")
    return 0


def command_status(_args: argparse.Namespace) -> int:
    key, source = load_api_key()
    if key:
        print(f"Manus credential: configured ({source})")
        print("Connection: not tested (status does not create a Manus task or spend credits).")
        return 0
    print("Manus credential: not configured")
    print("Run `copper manus configure` on Windows, or set MANUS_API_KEY in the process environment.")
    return 3


def command_logout(_args: argparse.Namespace) -> int:
    if not _credential_manager_available():
        raise CliError("There is no Copper-managed credential store on this platform; remove MANUS_API_KEY from your environment instead.")
    removed = delete_api_key_windows()
    print("Stored Manus API key removed." if removed else "No stored Manus API key was found.")
    print("An environment-provided MANUS_API_KEY is not changed.")
    return 0


def resolve_executable(explicit: str | None) -> pathlib.Path:
    try:
        from .copper_manus import resolve_copper_exe
    except ImportError:
        from copper_manus import resolve_copper_exe
    return resolve_copper_exe(explicit)


def create_or_validate_project(exe: pathlib.Path, requested: pathlib.Path) -> pathlib.Path:
    project = requested.expanduser().resolve()
    if project.exists():
        if not project.is_dir() or not (project / ".copper" / "build.json").is_file():
            raise CliError(f"Project path exists but is not an initialized Copper project: {project}")
        return project
    parent = project.parent
    parent.mkdir(parents=True, exist_ok=True)
    name = project.name
    if not name or name in (".", "..") or not re.fullmatch(r"[A-Za-z0-9_.-]{1,80}", name):
        raise CliError("Project name must use 1–80 letters, digits, dot, underscore or hyphen characters.")
    completed = subprocess.run(
        [str(exe), "new", f"{name}.kicad_sch"], cwd=str(parent),
        text=True, encoding="utf-8", errors="replace", capture_output=True,
        timeout=90, check=False,
    )
    if completed.returncode != 0:
        detail = (completed.stdout + "\n" + completed.stderr).strip()
        raise CliError(f"Copper project creation failed ({completed.returncode}): {detail}")
    created = parent / name
    if created.resolve() != project or not (created / ".copper" / "build.json").is_file():
        raise CliError("Copper did not create the expected initialized project directory.")
    return created


def _import_csv(exe: pathlib.Path, project: pathlib.Path, csv_path: pathlib.Path) -> pathlib.Path:
    raw = csv_path.resolve(strict=True)
    if not raw.is_file() or raw.suffix.lower() != ".csv":
        raise CliError(f"Catalogue source is not a CSV file: {raw}")
    digest = hashlib.sha256(raw.read_bytes()).hexdigest()[:16]
    cache_dir = project / ".copper" / "derived" / "manus" / "catalogues"
    cache_dir.mkdir(parents=True, exist_ok=True)
    output = cache_dir / f"{raw.stem}_{digest}.json"
    completed = subprocess.run(
        [str(exe), "catalogue", "import-csv", str(raw), "--out", str(output)],
        cwd=str(project), text=True, encoding="utf-8", errors="replace",
        capture_output=True, timeout=90, check=False,
    )
    detail = (completed.stdout + "\n" + completed.stderr).strip()
    print(detail)
    if completed.returncode != 0 or not output.is_file():
        raise CliError(f"CSV catalogue import failed for {raw}")
    return output


def _write_prompt(project: pathlib.Path, prompt: str) -> pathlib.Path:
    if not prompt.strip():
        raise CliError("Prompt is empty.")
    directory = project / ".copper" / "derived" / "manus" / "prompts"
    directory.mkdir(parents=True, exist_ok=True)
    stamp = _dt.datetime.now().strftime("%Y%m%d_%H%M%S_%f")
    path = directory / f"prompt_{stamp}.txt"
    _write_text_lf(path, prompt)
    return path



def _parse_board_size(value: str) -> tuple[int, int]:
    match = re.fullmatch(r"\s*([0-9]+(?:\.[0-9]+)?)\s*[xX, ]\s*([0-9]+(?:\.[0-9]+)?)\s*(?:mm)?\s*", value)
    if not match:
        raise CliError("--board-size must look like 50x30mm.")
    try:
        width = (Decimal(match.group(1)) * Decimal(1_000_000)).quantize(Decimal("1"), rounding=ROUND_HALF_UP)
        height = (Decimal(match.group(2)) * Decimal(1_000_000)).quantize(Decimal("1"), rounding=ROUND_HALF_UP)
    except InvalidOperation as exc:
        raise CliError("Invalid --board-size value.") from exc
    if width <= 0 or height <= 0:
        raise CliError("Board dimensions must be positive.")
    return int(width), int(height)


def _update_build_config(project: pathlib.Path, imported_catalogues: list[pathlib.Path], board_size: str | None, model_templates: list[dict[str, Any]] | None = None) -> None:
    config_path = project / ".copper" / "build.json"
    try:
        config = json.loads(config_path.read_text(encoding="utf-8-sig"))
    except (OSError, json.JSONDecodeError) as exc:
        raise CliError(f"Could not read Copper build configuration: {config_path}: {exc}") from exc
    if not isinstance(config, dict):
        raise CliError("Copper build configuration root must be a JSON object.")
    catalogues = config.setdefault("catalogues", [])
    if not isinstance(catalogues, list):
        raise CliError(".copper/build.json catalogues must be an array.")
    for path in imported_catalogues:
        relative = path.resolve().relative_to(project.resolve()).as_posix()
        if any(isinstance(item, dict) and item.get("path") == relative for item in catalogues):
            continue
        catalogues.append({
            "path": relative,
            "source": "user",
            "name": f"manus_{path.stem[:48]}",
            "priority": 200,
        })
    if board_size:
        width_nm, height_nm = _parse_board_size(board_size)
        board = config.setdefault("board", {})
        if not isinstance(board, dict):
            raise CliError(".copper/build.json board must be an object.")
        board["width_nm"] = width_nm
        board["height_nm"] = height_nm
    if model_templates:
        models = config.setdefault("models", [])
        if not isinstance(models, list):
            raise CliError(".copper/build.json models must be an array.")
        for template in model_templates:
            model_id = template.get("model_id")
            reference = template.get("reference")
            selector = model_id or reference
            existing = [item for item in models if isinstance(item, dict) and
                        ((model_id and item.get("model_id") == model_id) or
                         (reference and item.get("reference") == reference))]
            if existing:
                if existing[0] != template:
                    raise CliError(f"Conflicting model template already exists for {selector!r}.")
                continue
            models.append(template)
    temporary = config_path.with_suffix(".json.tmp")
    _write_text_lf(temporary, json.dumps(config, ensure_ascii=False, allow_nan=False, indent=2) + "\n")
    temporary.replace(config_path)

def command_run(args: argparse.Namespace) -> int:
    api_key, key_source = load_api_key()
    if not api_key:
        raise CliError("Manus API key is not configured. Run `copper manus configure` first.")
    exe = resolve_executable(args.exe)
    project = create_or_validate_project(exe, args.project)
    candidate_path = project / ".copper" / "intents" / "design.r3.json"
    if candidate_path.exists() and not args.replace_candidate:
        raise CliError(
            f"A design.r3.json already exists in {project}. Use a new project directory or --replace-candidate; the previous candidate will be archived."
        )

    prompt_path = args.prompt_file.resolve(strict=True) if args.prompt_file else _write_prompt(project, args.prompt)
    if not prompt_path.is_file():
        raise CliError(f"Prompt file does not exist: {prompt_path}")

    source_paths = [path.resolve(strict=True) for path in args.source]
    for path in source_paths:
        if not path.is_file():
            raise CliError(f"Source is not a regular file: {path}")
        if path.stat().st_size > 8 * 1024 * 1024:
            raise CliError(f"Source exceeds 8 MiB safety limit: {path}")

    context_paths: list[pathlib.Path] = []
    imported_catalogues: list[pathlib.Path] = []
    asset_reports: list[pathlib.Path] = []
    for source in source_paths:
        if source.suffix.lower() == ".csv":
            normalized = _import_csv(exe, project, source)
            try:
                enriched, asset_report, asset_summary = resolve_catalogue_with_kicad(
                    exe, normalized, project, getattr(args, "symbols_root", None), getattr(args, "footprints_root", None)
                )
            except KicadExtractError as exc:
                raise CliError(str(exc)) from exc
            imported_catalogues.append(enriched)
            asset_reports.append(asset_report)
            try:
                compact_catalogue, compact_evidence = prepare_manus_catalogue_context(
                    enriched, asset_report, project
                )
            except KicadExtractError as exc:
                raise CliError(str(exc)) from exc
            context_paths.extend([compact_catalogue, compact_evidence])
            print("KiCad asset extraction:")
            print(f"  Symbols resolved    : {asset_summary['counts']['symbols_resolved']}/{asset_summary['counts']['parts']}")
            print(f"  Footprints resolved : {asset_summary['counts']['footprints_resolved']}/{asset_summary['counts']['parts']}")
            print(f"  Pin maps added      : {asset_summary['counts']['pin_maps_added']} (exact number match; unverified)")
            print(f"  Pin roles extracted : {asset_summary['counts']['pin_specs_added']} (KiCad symbol electrical types; unverified)")
            print(f"  Full asset evidence : {asset_report} (retained locally for Copper gates)")
            print(f"  Manus asset context : {compact_evidence} ({compact_evidence.stat().st_size} bytes; curated)")
        else:
            try:
                source.read_text(encoding="utf-8-sig")
            except UnicodeDecodeError as exc:
                raise CliError(f"Source is not UTF-8 text and cannot be supplied as Manus context: {source}") from exc
            context_paths.append(source)

    model_templates: list[dict[str, Any]] = []
    if getattr(args, "models_file", None):
        models_source = args.models_file.resolve(strict=True)
        if not models_source.is_file():
            raise CliError(f"Model map source is not a regular file: {models_source}")
        if models_source.stat().st_size > 8 * 1024 * 1024:
            raise CliError(f"Model map source exceeds 8 MiB safety limit: {models_source}")
        try:
            model_templates = load_model_map_file(models_source)
        except KicadExtractError as exc:
            raise CliError(str(exc)) from exc
        model_store = project / ".copper" / "derived" / "manus" / "models"
        model_store.mkdir(parents=True, exist_ok=True)
        model_copy = model_store / models_source.name
        shutil.copy2(models_source, model_copy)
        context_paths.append(model_copy)
        if models_source not in source_paths:
            source_paths.append(models_source)

    board_context_path = None
    if args.board_size:
        width_nm, height_nm = _parse_board_size(args.board_size)
        board_context_path = project / ".copper" / "derived" / "manus" / "board_constraints.json"
        board_context_path.parent.mkdir(parents=True, exist_ok=True)
        _write_text_lf(board_context_path, json.dumps({
            "schema": "copper.board-constraints-context", "schema_version": 1,
            "dimensions_nm": {"width": width_nm, "height": height_nm},
            "dimensions_mm": {"width": width_nm / 1_000_000, "height": height_nm / 1_000_000},
            "source": "explicit copper manus --board-size user input",
            "dimension_status": "user_supplied_exact_target",
        }, indent=2) + "\n")
        context_paths.append(board_context_path)

    _update_build_config(project, imported_catalogues, args.board_size, model_templates)

    context_sizes = [(path, path.stat().st_size) for path in context_paths]
    total = sum(size for _path, size in context_sizes)
    if total > MAX_CONTEXT_BYTES:
        breakdown = "; ".join(f"{path.name}={size} bytes" for path, size in context_sizes)
        raise CliError(
            f"Curated Manus context totals {total} bytes; adapter limit is {MAX_CONTEXT_BYTES} bytes. "
            f"Context breakdown: {breakdown}. No Manus task was submitted. "
            "Reduce optional source context; the full KiCad evidence remains stored locally."
        )

    stamp = _dt.datetime.now().strftime("%Y%m%d_%H%M%S_%f")
    run_root = project / ".copper" / "derived" / "manus" / "runs" / stamp
    run_root.parent.mkdir(parents=True, exist_ok=True)

    args_for_runner = [
        sys.executable, str(RUNNER),
        "--prompt-file", str(prompt_path),
        "--out-dir", str(run_root),
        "--exe", str(exe),
        "--project-dir", str(project),
        "--profile", args.profile,
        "--timeout-minutes", str(args.timeout),
        "--poll-seconds", str(args.poll_seconds),
    ]
    for source in source_paths:
        args_for_runner.extend(["--source-file", str(source)])
    for context in context_paths:
        args_for_runner.extend(["--context-file", str(context)])

    env = os.environ.copy()
    env["MANUS_API_KEY"] = api_key
    print(f"Project       : {project}")
    print(f"Prompt        : {prompt_path}")
    print(f"Source files  : {len(source_paths)}")
    print(f"CSV catalogues: {len(imported_catalogues)}")
    print(f"KiCad evidence : {len(asset_reports)} reports")
    print(f"Model templates: {len(model_templates)} explicit mappings")
    print(f"Credential    : {key_source}")
    print("Manus task    : submitting (this creates one billable Manus task)...", flush=True)
    completed = subprocess.run(args_for_runner, cwd=str(ROOT), env=env, check=False)
    print(f"\nRun artifacts : {run_root}")
    if completed.returncode == 0:
        print("Next          : copper manus inspect --project <same project path>")
        print("Build         : only after review and native R3 readiness is READY")
    return completed.returncode


def _latest_run(project: pathlib.Path) -> pathlib.Path | None:
    runs = project / ".copper" / "derived" / "manus" / "runs"
    if not runs.is_dir():
        return None
    candidates = [p for p in runs.iterdir() if p.is_dir() and (p / "manus" / "intent_evidence.json").is_file()]
    return max(candidates, key=lambda p: p.stat().st_mtime_ns) if candidates else None


def _load_json(path: pathlib.Path) -> dict[str, Any] | None:
    try:
        value = json.loads(path.read_text(encoding="utf-8-sig"))
    except (OSError, UnicodeError, json.JSONDecodeError):
        return None
    return value if isinstance(value, dict) else None


def command_inspect(args: argparse.Namespace) -> int:
    project = args.project.expanduser().resolve(strict=True)
    if not (project / ".copper" / "build.json").is_file():
        raise CliError(f"Not a Copper project: {project}")
    run = _latest_run(project)
    candidate = project / ".copper" / "intents" / "design.r3.json"
    evidence = _load_json(run / "manus" / "intent_evidence.json") if run else None
    proposal = _load_json(candidate)
    if not run and not candidate.is_file():
        print(f"Project: {project}")
        print("No Manus proposal found. Run `copper manus run --project ... --prompt ...` first.")
        return 3

    print("========== COPPER MANUS DESIGN REVIEW ==========")
    print(f"Project       : {project}")
    print(f"Latest run    : {run if run else 'not available'}")
    print(f"R3 candidate  : {candidate if candidate.is_file() else 'not written'}")
    if evidence:
        print(f"Manus task    : {evidence.get('task_id', 'unknown')}")
        print(f"Task URL      : {evidence.get('task_url', 'not recorded')}")
        print(f"Native parse  : {'PASS' if evidence.get('native_parse_valid') else 'FAIL'}")
        print(f"R3 readiness  : {evidence.get('r3_readiness', 'unknown')}")
        print(f"Components    : {evidence.get('component_count', 0)}")
        print(f"Nets          : {evidence.get('net_count', 0)}")
        print(f"Connections   : {evidence.get('connection_count', 0)}")
        print(f"Requirements  : {len(proposal.get('requirements', [])) if proposal else 0}")
        print(f"Assumptions   : {evidence.get('assumption_count', 0)}")
        print(f"Clarifications: {evidence.get('clarification_count', 0)}")
        if evidence.get("manus_credit_usage") is not None:
            print(f"Credit usage  : {evidence.get('manus_credit_usage')}")
    build_config = _load_json(project / ".copper" / "build.json") or {}
    board_config = build_config.get("board") if isinstance(build_config.get("board"), dict) else {}
    catalogues_config = build_config.get("catalogues") if isinstance(build_config.get("catalogues"), list) else []
    models_config = build_config.get("models") if isinstance(build_config.get("models"), list) else []
    width_nm = board_config.get("width_nm")
    height_nm = board_config.get("height_nm")
    if isinstance(width_nm, int) and isinstance(height_nm, int):
        board_display = f"{width_nm / 1_000_000:g} x {height_nm / 1_000_000:g} mm"
    else:
        board_display = "not configured"
    print("\n--- BUILD CONFIGURATION ---")
    print(f"  Board size : {board_display}")
    print(f"  Catalogues : {len(catalogues_config)}")
    print(f"  Model maps : {len(models_config)}")
    print(f"  Build file : {project / '.copper' / 'build.json'}")
    if proposal:
        design = proposal.get("design") if isinstance(proposal.get("design"), dict) else {}
        print("\n--- REQUIREMENTS ---")
        for item in proposal.get("requirements", []):
            if isinstance(item, dict):
                print(f"  {item.get('id', '?')}: {item.get('quantity', '?')} {item.get('check', '?')} {item.get('minimum', '')}..{item.get('maximum', '')} {item.get('unit', '')} @ {item.get('subject', '?')}")
        print("\n--- ASSUMPTIONS (proposed, not approved) ---")
        for item in proposal.get("assumptions", []):
            if isinstance(item, dict):
                print(f"  [{item.get('id', '?')}] {item.get('statement', '')}")
        print("\n--- BLOCKING CLARIFICATIONS ---")
        for item in proposal.get("clarifications", []):
            if isinstance(item, dict):
                marker = "BLOCKING" if item.get("blocking", True) else "non-blocking"
                print(f"  [{marker}] {item.get('id', '?')}: {item.get('question', '')}")
        if not proposal.get("clarifications"):
            print("  None recorded.")
        print("\n--- DESIGN GRAPH ---")
        print(f"  Components: {len(design.get('components', []))}")
        print(f"  Nets      : {len(design.get('nets', []))}")
        print(f"  Connections: {len(design.get('connections', []))}")
        if not design:
            print("  No typed design graph was supplied. Copper cannot generate a board from requirements alone yet.")
    mapping_summary = _latest_kicad_mapping_summary(project)
    if mapping_summary:
        counts = mapping_summary.get("counts", {}) if isinstance(mapping_summary.get("counts"), dict) else {}
        print("\n--- KICAD LIBRARY EXTRACTION ---")
        print(f"  Parts             : {counts.get('parts', 0)}")
        print(f"  Symbols resolved  : {counts.get('symbols_resolved', 0)}")
        print(f"  Footprints resolved: {counts.get('footprints_resolved', 0)}")
        print(f"  Pin maps added    : {counts.get('pin_maps_added', 0)} (inferred/unverified)")
        print(f"  Pin roles extracted: {counts.get('pin_specs_added', 0)} (unverified KiCad electrical types)")
        print(f"  Ambiguous/missing : {counts.get('ambiguous_or_incomplete', 0)}/{counts.get('missing_assets', 0)}")
        print(f"  Catalogue reports : {mapping_summary.get('catalogue_summary_count', 1)}")
        for evidence_path in mapping_summary.get("evidence_reports", [mapping_summary.get("evidence_report", "not recorded")]):
            print(f"  Evidence          : {evidence_path}")
    normalization = (run / "manus" / "manus_normalization_report.json") if run else None
    if normalization and normalization.is_file():
        report = _load_json(normalization) or {}
        print("\n--- NORMALIZATION / QUARANTINE ---")
        print(f"  Unmapped records: {len(report.get('unmapped_records', []))}")
        print(f"  Unmapped fields : {len(report.get('unmapped_fields', []))}")
        print(f"  Duplicate keys  : {len(report.get('duplicate_identical_keys_collapsed', []))}")
        for record in report.get("unmapped_records", []):
            print(f"  - {record.get('collection')}[{record.get('index')}]: {record.get('reason')}")
    print("\n--- NEXT ACTION ---")
    if not evidence or evidence.get("r3_readiness") != "READY":
        print("  Resolve the blocking clarifications and obtain a READY native R3 intent before building.")
        print("  Do not edit generated assumptions into confirmed facts without explicit review.")
    elif not proposal or not isinstance(proposal.get("design"), dict):
        print("  R3 is READY but no typed design graph is present; board generation is not available.")
    else:
        print("  Review the candidate, configure .copper/build.json, then explicitly run `copper manus build --project ...`.")
    print(f"\nReview files: {project / '.copper' / 'intents'} and {run / 'manus' if run else project}")
    return 0


def _load_manus_runner_module() -> Any:
    import importlib.util
    spec = importlib.util.spec_from_file_location("copper_manus_runner_revalidate", RUNNER)
    if spec is None or spec.loader is None:
        raise CliError(f"Could not load Manus adapter module: {RUNNER}")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def command_revalidate(args: argparse.Namespace) -> int:
    """Re-normalize a saved Manus response and rerun Copper validation without an API call."""
    project = args.project.expanduser().resolve(strict=True)
    if not (project / ".copper" / "build.json").is_file():
        raise CliError(f"Not a Copper project: {project}")

    runs_root = project / ".copper" / "derived" / "manus" / "runs"
    if args.run_id:
        run = runs_root / args.run_id
        if not run.is_dir():
            raise CliError(f"Manus run does not exist: {run}")
    else:
        run = _latest_run(project)
        if run is None:
            raise CliError("No saved Manus run is available to revalidate.")

    run_manus = run / "manus"
    raw_path = run_manus / "model_raw.txt"
    prompt_path = run / "input" / "prompt.txt"
    manifest_path = run_manus / "run_manifest.json"
    if not raw_path.is_file() or not prompt_path.is_file():
        raise CliError("Saved run is missing model_raw.txt or input/prompt.txt; cannot revalidate safely.")

    runner = _load_manus_runner_module()
    request = prompt_path.read_text(encoding="utf-8-sig")
    raw_model_output = raw_path.read_text(encoding="utf-8-sig")
    proposal, normalization_report = runner.normalize_r3_proposal(raw_model_output, request)
    runner.check_proposal(proposal, request)
    proposal_path = run_manus / "proposal.r3.json"
    normalization_path = run_manus / "manus_normalization_report.json"
    runner.write_json(proposal_path, proposal)
    runner.write_json(normalization_path, normalization_report)

    exe = resolve_executable(args.exe)
    validation = _native_command(
        exe, ["design", "validate-intent", "--intent", str(proposal_path)], project
    )
    validation_text = (validation.stdout or "")
    if validation.stdout and validation.stderr:
        validation_text += "\n"
    validation_text += validation.stderr or ""
    _write_text_lf(run_manus / "native_validation.txt", validation_text)
    native_parse_valid, readiness = runner.parse_native_readiness(
        validation.returncode, validation_text
    )

    evidence_path = run_manus / "intent_evidence.json"
    evidence = _load_json(evidence_path) or {}
    design = proposal.get("design") if isinstance(proposal.get("design"), dict) else {}
    project_intake: dict[str, Any] | None = None
    project_candidate = project / ".copper" / "intents" / "design.r3.json"

    if native_parse_valid:
        new_digest = hashlib.sha256(proposal_path.read_bytes()).hexdigest()
        if project_candidate.is_file():
            old_digest = hashlib.sha256(project_candidate.read_bytes()).hexdigest()
            if old_digest != new_digest and not args.replace_candidate:
                raise CliError(
                    "A different project R3 candidate already exists. Re-run with --replace-candidate to archive and replace it."
                )
        project_candidate.parent.mkdir(parents=True, exist_ok=True)
        if project_candidate.is_file() and hashlib.sha256(project_candidate.read_bytes()).hexdigest() != new_digest:
            archive = run_manus / "previous_project_design.r3.json"
            shutil.copy2(project_candidate, archive)
        shutil.copy2(proposal_path, project_candidate)

        source_paths: list[pathlib.Path] = []
        manifest = _load_json(manifest_path) if manifest_path.is_file() else {}
        for item in (manifest or {}).get("sources", []):
            if not isinstance(item, dict) or not isinstance(item.get("path"), str):
                continue
            source = pathlib.Path(item["path"]).expanduser().resolve(strict=True)
            expected_hash = item.get("sha256")
            if expected_hash and hashlib.sha256(source.read_bytes()).hexdigest() != expected_hash:
                raise CliError(f"Source changed since the Manus run; refusing to register changed evidence: {source}")
            source_paths.append(source)
        project_intake = runner.register_request(exe, project, request, source_paths)
        runner.write_json(run_manus / "project_intake.json", project_intake)

    evidence.update({
        "proposal_sha256": hashlib.sha256(proposal_path.read_bytes()).hexdigest(),
        "normalization_report": str(normalization_path),
        "normalizer_version": normalization_report.get("normalizer_version"),
        "normalized_duplicate_keys": len(normalization_report.get("duplicate_identical_keys_collapsed", [])),
        "unmapped_record_count": len(normalization_report.get("unmapped_records", [])),
        "extraction_complete_forced_false": normalization_report.get("extraction_complete_forced_false", False),
        "copper_native_exit": validation.returncode,
        "native_parse_valid": native_parse_valid,
        "r3_readiness": readiness,
        "r3_intent_ready": readiness == "READY",
        "build_prerequisites_verified": False,
        "copper_native_validation_output": validation_text.strip(),
        "component_count": len(design.get("components", [])),
        "net_count": len(design.get("nets", [])),
        "connection_count": len(design.get("connections", [])),
        "clarification_count": len(proposal.get("clarifications", [])),
        "assumption_count": len(proposal.get("assumptions", [])),
        "copper_project": str(project) if native_parse_valid else evidence.get("copper_project"),
        "project_intake_exit": project_intake.get("exit_code") if project_intake else evidence.get("project_intake_exit"),
        "engineering_validated": False,
        "user_review_required": True,
        "build_started": False,
        "revalidated_without_new_manus_task": True,
    })
    runner.write_json(evidence_path, evidence)

    print("========== COPPER MANUS REVALIDATION ==========")
    print(f"Project           : {project}")
    print(f"Saved run         : {run.name}")
    print("Manus API call    : NOT MADE (no additional credits)")
    print(f"Native R3 parse   : {'PASS' if native_parse_valid else 'FAIL'}")
    print(f"R3 readiness      : {readiness}")
    print(f"Components / nets : {len(design.get('components', []))} / {len(design.get('nets', []))}")
    print(f"Connections       : {len(design.get('connections', []))}")
    print(f"Clarifications    : {len(proposal.get('clarifications', []))}")
    print(f"R3 proposal       : {proposal_path}")
    print(f"Normalization     : {normalization_path}")
    if native_parse_valid:
        print(f"Project candidate : {project_candidate}")
        print("Build status      : NOT RUN; review clarifications and typed graph first.")
    return 0 if native_parse_valid else 1


def _native_command(exe: pathlib.Path, args: list[str], cwd: pathlib.Path) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [str(exe), *args], cwd=str(cwd), text=True, encoding="utf-8",
        errors="replace", capture_output=True, timeout=600, check=False,
    )


def _latest_kicad_mapping_summary(project: pathlib.Path) -> dict[str, Any] | None:
    directory = project / ".copper" / "derived" / "kicad"
    if not directory.is_dir():
        return None
    candidates = sorted(directory.glob("catalogue_mapping_summary_*.json"),
                        key=lambda path: path.stat().st_mtime_ns)
    if not candidates:
        return None
    latest = _load_json(candidates[-1]) or {}
    totals: dict[str, int] = {}
    reports: list[str] = []
    for path in candidates:
        item = _load_json(path) or {}
        counts = item.get("counts", {}) if isinstance(item.get("counts"), dict) else {}
        for key, value in counts.items():
            if isinstance(value, int) and not isinstance(value, bool):
                totals[key] = totals.get(key, 0) + value
        if isinstance(item.get("evidence_report"), str):
            reports.append(item["evidence_report"])
    latest["counts"] = totals
    latest["evidence_reports"] = reports
    latest["catalogue_summary_count"] = len(candidates)
    return latest


def command_build(args: argparse.Namespace) -> int:
    project = args.project.expanduser().resolve(strict=True)
    if not (project / ".copper" / "build.json").is_file():
        raise CliError(f"Not a Copper project: {project}")
    candidate = project / ".copper" / "intents" / "design.r3.json"
    if not candidate.is_file():
        raise CliError("No R3 candidate exists. Run `copper manus run` and inspect it first.")
    exe = resolve_executable(args.exe)
    validation = _native_command(exe, ["design", "validate-intent", "--intent", str(candidate)], project)
    print((validation.stdout + "\n" + validation.stderr).strip())
    if validation.returncode != 0:
        raise CliError("Native R3 validation is not READY. Build has not started.")
    proposal = _load_json(candidate) or {}
    design = proposal.get("design") if isinstance(proposal.get("design"), dict) else None
    if not design or not isinstance(design.get("components"), list) or not design.get("components"):
        raise CliError("R3 is not READY with a typed component graph. Build has not started.")
    if not isinstance(design.get("nets"), list) or not design.get("nets"):
        raise CliError("The design graph has no typed nets. Build has not started.")
    if not isinstance(design.get("connections"), list) or not design.get("connections"):
        raise CliError("The design graph has no typed pin-to-net connections. Build has not started.")
    mapping_summary = _latest_kicad_mapping_summary(project)
    mapping_counts = mapping_summary.get("counts", {}) if mapping_summary and isinstance(mapping_summary.get("counts"), dict) else {}
    inferred_maps = int(mapping_counts.get("pin_maps_added", 0) or 0)
    missing_assets = int(mapping_counts.get("missing_assets", 0) or 0)
    ambiguous_assets = int(mapping_counts.get("ambiguous_or_incomplete", 0) or 0)
    if missing_assets or ambiguous_assets:
        raise CliError(
            f"KiCad asset preflight is incomplete: missing/suggested assets={missing_assets}, ambiguous/incomplete mappings={ambiguous_assets}. Review the catalogue asset evidence and resolve these parts before building. Build has not started."
        )
    if inferred_maps and not getattr(args, "accept_inferred_kicad_maps", False):
        raise CliError(
            f"{inferred_maps} symbol-pin-to-footprint-pad maps were inferred from exact KiCad pin/pad numbers and remain unverified. Review the KiCad evidence report, then rerun with --accept-inferred-kicad-maps to acknowledge this mapping convention. Build has not started."
        )
    if inferred_maps:
        print(f"User acknowledgement: accepting {inferred_maps} KiCad-derived exact-number pin/pad maps as unverified design mappings.")
    print("Starting native Copper build...")
    built = _native_command(exe, ["build", "--project", str(project)], project)
    if built.stdout:
        print(built.stdout, end="" if built.stdout.endswith("\n") else "\n")
    if built.stderr:
        print(built.stderr, file=sys.stderr, end="" if built.stderr.endswith("\n") else "\n")
    if built.returncode != 0:
        raise CliError(f"Copper build failed with exit code {built.returncode}. No manufacturing success is implied.")
    for command in (["status", "--project", str(project)], ["report", "--project", str(project)]):
        result = _native_command(exe, command, project)
        if result.stdout:
            print(result.stdout, end="" if result.stdout.endswith("\n") else "\n")
        if result.stderr:
            print(result.stderr, file=sys.stderr, end="" if result.stderr.endswith("\n") else "\n")
    print("\nGenerated project files:")
    found = 0
    for pattern in ("*.kicad_sch", "*.kicad_pcb", "*.kicad_pro", "*.json"):
        for path in project.rglob(pattern):
            if ".copper" in path.parts and path.suffix == ".json":
                continue
            if any(part in {"build", "build-windows-verify"} for part in path.parts):
                continue
            print(f"  {path.relative_to(project)}")
            found += 1
    if not found:
        print("  No schematic/PCB outputs were found; inspect the native build report.")
    print("Build completed. Inspect KiCad ERC/DRC, routing, post-layout analysis and manufacturing evidence separately.")
    return 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(prog="copper manus", description="User-facing Manus engineering workflow")
    sub = parser.add_subparsers(dest="command", required=True)

    sub.add_parser("configure", help="securely store the Manus API key")
    sub.add_parser("status", help="show whether Manus credentials are configured")
    sub.add_parser("logout", help="remove the Windows Credential Manager entry")

    run = sub.add_parser("run", help="submit an engineering prompt and create/update a Copper project")
    run.add_argument("--project", type=pathlib.Path, required=True, help="Copper project directory to create or reuse")
    prompt = run.add_mutually_exclusive_group(required=True)
    prompt.add_argument("--prompt", help="engineering prompt text")
    prompt.add_argument("--prompt-file", type=pathlib.Path, help="UTF-8 prompt file")
    run.add_argument("--source", type=pathlib.Path, action="append", default=[], help="source file; repeat for multiple CSV/catalogue/text sources")
    run.add_argument("--models-file", type=pathlib.Path, help="explicit copper.model-maps JSON for non-passive/source models")
    run.add_argument("--symbols-root", type=pathlib.Path, help="KiCad symbols directory; auto-detected when omitted")
    run.add_argument("--footprints-root", type=pathlib.Path, help="KiCad footprints directory; auto-detected when omitted")
    run.add_argument("--board-size", help="explicit board dimensions, e.g. 50x30mm; writes nanometres to build.json")
    run.add_argument("--profile", default="standard", choices=("standard", "lite", "max", "max-medium", "max-high", "max-extra", "max-ultra"))
    run.add_argument("--timeout", type=int, default=20, help="Manus task timeout in minutes (1..240)")
    run.add_argument("--poll-seconds", type=int, default=3)
    run.add_argument("--exe", help=argparse.SUPPRESS)
    run.add_argument("--replace-candidate", action="store_true", help="archive and replace an existing R3 candidate")

    revalidate = sub.add_parser(
        "revalidate",
        help="re-normalize a saved Manus response and rerun native R3 validation without another API call",
    )
    revalidate.add_argument("--project", type=pathlib.Path, required=True)
    revalidate.add_argument("--run-id", help="saved run folder name; defaults to the latest run")
    revalidate.add_argument("--replace-candidate", action="store_true", help="archive and replace a different project R3 candidate")
    revalidate.add_argument("--exe", help=argparse.SUPPRESS)

    inspect = sub.add_parser("inspect", help="inspect the latest proposal, requirements and blockers")
    inspect.add_argument("--project", type=pathlib.Path, required=True)

    build = sub.add_parser("build", help="run the native Copper build after explicit user review")
    build.add_argument("--project", type=pathlib.Path, required=True)
    build.add_argument("--accept-inferred-kicad-maps", action="store_true",
                       help="explicitly accept exact unique KiCad symbol-pin/footprint-pad number matches; they remain unverified")
    build.add_argument("--exe", help=argparse.SUPPRESS)
    return parser


def main() -> int:
    parser = build_parser()
    args = parser.parse_args()
    if args.command == "configure":
        return command_configure(args)
    if args.command == "status":
        return command_status(args)
    if args.command == "logout":
        return command_logout(args)
    if args.command == "run":
        if not 1 <= args.timeout <= 240 or not 1 <= args.poll_seconds <= 60:
            parser.error("--timeout must be 1..240 and --poll-seconds must be 1..60")
        if args.prompt_file:
            args.prompt_file = args.prompt_file.resolve(strict=True)
        return command_run(args)
    if args.command == "revalidate":
        return command_revalidate(args)
    if args.command == "inspect":
        return command_inspect(args)
    if args.command == "build":
        return command_build(args)
    parser.error("unknown command")
    return 64


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (CliError, OSError, ValueError, KeyError, TypeError, subprocess.SubprocessError) as exc:
        print(f"Copper Manus: {exc}", file=sys.stderr)
        sys.exit(2)
