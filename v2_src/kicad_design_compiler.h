#ifndef COPPER_KICAD_DESIGN_COMPILER_H
#define COPPER_KICAD_DESIGN_COMPILER_H

#include "arena.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum CopperKicadCompileStatus {
  COPPER_KICAD_COMPILE_OK = 0,
  COPPER_KICAD_COMPILE_ERR_ARGUMENT,
  COPPER_KICAD_COMPILE_ERR_IO,
  COPPER_KICAD_COMPILE_ERR_JSON,
  COPPER_KICAD_COMPILE_ERR_SCHEMA,
  COPPER_KICAD_COMPILE_ERR_ASSET,
  COPPER_KICAD_COMPILE_ERR_MAPPING,
  COPPER_KICAD_COMPILE_ERR_RANGE,
  COPPER_KICAD_COMPILE_ERR_MEMORY,
  COPPER_KICAD_COMPILE_ERR_EXISTS,
  COPPER_KICAD_COMPILE_ERR_WRITE,
  COPPER_KICAD_COMPILE_ERR_INTEGRITY
} CopperKicadCompileStatus;

typedef struct CopperKicadCompileOptions {
  const char *intent_path;
  const char *output_parent;
  const char *symbol_root;
  const char *footprint_root;
  uint32_t maximum_components; /* 0 selects the built-in limit (64). */
} CopperKicadCompileOptions;

typedef struct CopperKicadCompileResult {
  CopperKicadCompileStatus status;
  const char *project_name;
  const char *project_directory;
  const char *schematic_path;
  const char *board_path;
  const char *project_file_path;
  const char *manifest_path;
  const char *intent_hash_sha256; /* exact input bytes */
  const char *design_hash_sha256; /* canonical compiler-v1 model + assets */
  size_t component_count;
  size_t pad_count;
  size_t net_count;
  size_t no_connect_count;
  bool two_layer_board;
  bool routing_generated;
  const char *message;
} CopperKicadCompileResult;

typedef struct CopperKicadManifestVerifyResult {
  CopperKicadCompileStatus status;
  size_t checked_file_count;
  size_t mismatched_file_count;
  size_t mismatched_identity_count;
  bool complete;
  bool passed;
  const char *message;
} CopperKicadManifestVerifyResult;

const char *copper_kicad_compile_status_name(CopperKicadCompileStatus status);

/* Native C replacement for tools/copper_design_compile.py.
 * Input schema is the current compiler-v1 form used by
 * tests/fixture_design_intent.json: {schema:"copper.design-intent",
 * schema_version:1, project:{name,board},
 *  components:[{reference,value,symbol_id,footprint_id,pins:[...]}]}.
 * The compiler validates exact symbol-pin and footprint-pad mappings against
 * local KiCad libraries, then writes deterministic .kicad_sch/.kicad_pcb,
 * .kicad_pro, .copper/intent.json and generation_manifest.json (v3).
 * Canonical design identity covers this compiler subset, not arbitrary routed
 * boards or the full engineering-intent/Design State model.
 * v1 deliberately supports single-unit symbols and two-layer boards only.
 * No tracks or vias are generated; connectivity is therefore NOT claimed.
 */
CopperKicadCompileStatus
copper_kicad_design_compile(Arena *arena,
                            const CopperKicadCompileOptions *options,
                            CopperKicadCompileResult *out);

/* In-memory compiler-v1 frontend used by typed adapters. The JSON bytes are
 * parsed and validated by exactly the same implementation as the file API. */
CopperKicadCompileStatus copper_kicad_design_compile_json(
    Arena *arena, const CopperKicadCompileOptions *options,
    const char *intent_json, size_t intent_json_length,
    CopperKicadCompileResult *out);

/*
 * Checks generated artifacts against generation_manifest.json.
 * Detects stale or modified files and inconsistent identity hashes.
 *
 * This verifies integrity against the manifest; it does not authenticate
 * a manifest that an attacker can also rewrite.
 */
CopperKicadCompileStatus
copper_kicad_compile_manifest_verify(Arena *arena, const char *manifest_path,
                                     const CopperKicadCompileResult *compiled,
                                     CopperKicadManifestVerifyResult *out);

#ifdef COPPER_TESTING
typedef enum CopperKicadTestReadbackFault {
  COPPER_KICAD_TEST_READBACK_FAULT_NONE = 0,
  COPPER_KICAD_TEST_READBACK_FAULT_SCHEMATIC,
  COPPER_KICAD_TEST_READBACK_FAULT_BOARD
} CopperKicadTestReadbackFault;

/* One-shot fault injection for proving the pre-manifest native read-back gate. */
void copper_kicad_test_inject_readback_fault_once(
    CopperKicadTestReadbackFault fault);
#endif

/* Native C replacement for tools/kicad_asset_context.py. Extracts explicit
 * `symbol Lib:Entry` and `footprint Lib:Entry` IDs from a prompt, loads the
 * corresponding local KiCad assets, and writes deterministic schema-v2 JSON.
 * Coordinates are integer nanometres and angles are integer millidegrees. */
typedef struct CopperKicadAssetContextResult {
  size_t symbol_count;
  size_t footprint_count;
  size_t symbol_pin_count;
  size_t footprint_pad_count;
  const char *output_path;
} CopperKicadAssetContextResult;

CopperKicadCompileStatus copper_kicad_asset_context_write(
    Arena *arena, const char *prompt_path, const char *symbol_root,
    const char *footprint_root, const char *output_path,
    CopperKicadAssetContextResult *out);

#ifdef __cplusplus
}
#endif
#endif
