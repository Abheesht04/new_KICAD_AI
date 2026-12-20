#ifndef COPPER_R3_KICAD_ADAPTER_H
#define COPPER_R3_KICAD_ADAPTER_H

#include "copper_r3_pipeline.h"
#include "jlc_catalogue.h"
#include "kicad_design_compiler.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum CopperR3KicadAdapterStatus {
  COPPER_R3_KICAD_ADAPTER_OK = 0,
  COPPER_R3_KICAD_ADAPTER_PARTIAL,
  COPPER_R3_KICAD_ADAPTER_ERR_ARGUMENT,
  COPPER_R3_KICAD_ADAPTER_ERR_READINESS,
  COPPER_R3_KICAD_ADAPTER_ERR_PIPELINE,
  COPPER_R3_KICAD_ADAPTER_ERR_RESOLUTION,
  COPPER_R3_KICAD_ADAPTER_ERR_ASSET,
  COPPER_R3_KICAD_ADAPTER_ERR_UNSUPPORTED,
  COPPER_R3_KICAD_ADAPTER_ERR_MEMORY,
  COPPER_R3_KICAD_ADAPTER_ERR_COMPILER,
  COPPER_R3_KICAD_ADAPTER_ERR_IO
} CopperR3KicadAdapterStatus;

typedef enum CopperR3KicadAdapterIssueSeverity {
  COPPER_R3_KICAD_ADAPTER_ISSUE_WARNING = 0,
  COPPER_R3_KICAD_ADAPTER_ISSUE_GAP
} CopperR3KicadAdapterIssueSeverity;

typedef struct CopperR3KicadAdapterIssue {
  CopperR3KicadAdapterIssueSeverity severity;
  const char *code;
  const char *reference;
  const char *message;
} CopperR3KicadAdapterIssue;

typedef struct CopperR3KicadAdapterOptions {
  const char *output_parent;
  const char *symbol_root;
  const char *footprint_root;

  /* The compiler-v1 layout uses a fixed initial placement grid. Explicit
   * dimensions are required; dimensions are integer nanometres. */
  int64_t board_width_nm;
  int64_t board_height_nm;

  uint32_t maximum_components; /* 0 selects the compiler-v1 limit (64). */

  /* Exact source bytes parsed into `intent`. The adapter stores these bytes
   * in the generated project's .copper directory for provenance. */
  const char *source_r3_json;
  size_t source_r3_json_length;

  /*
   * Optional offline supplier catalogue overlays.
   *
   * JlcPart.part_id is used as the exact join key against PartRecord.id.
   * Supplier data must not replace the engineering PartRecord.
   */
  const JlcCatalogue **jlc_catalogues;
  size_t jlc_catalogue_count;
} CopperR3KicadAdapterOptions;

typedef struct CopperR3KicadAdapterSupplierMatch {
  const char *reference;
  const char *part_id;
  const char *lcsc_id;
  const char *mpn;
  const char *manufacturer;
  bool availability_stale;
} CopperR3KicadAdapterSupplierMatch;

typedef struct CopperR3KicadAdapterResult {
  CopperR3KicadAdapterStatus status;
  bool compiler_invoked;
  CopperKicadCompileStatus compiler_status;
  CopperKicadCompileResult compiler;

  CopperR3KicadAdapterIssue *issues;
  size_t issue_count;
  size_t issue_capacity;

  size_t component_count;
  size_t pin_count;
  size_t net_count;
  size_t no_connect_count;
  size_t unverified_part_count;
  size_t net_class_count;
  size_t net_assignment_count;
  size_t board_rule_count;
  bool netclass_dimensions_provisional;

  const char *source_r3_sha256;
  const char *adapter_report_path;
  const char *source_r3_path;
  const char *message;

  /* Offline supplier-catalogue resolution summary. */
  size_t supplier_catalogue_count;
  size_t supplier_matched_count;
  size_t supplier_unsourced_count;
  size_t supplier_stale_count;
  size_t supplier_identity_conflict_count;

  CopperR3KicadAdapterSupplierMatch *supplier_matches;
  size_t supplier_match_count;
  size_t supplier_match_capacity;
} CopperR3KicadAdapterResult;

/* Project a successfully executed, ready R3 result into the restricted native
 * compiler-v1 model, then invoke the existing KiCad compiler in memory.
 *
 * This first bridge deliberately rejects unsupported cases: unresolved or
 * inferred assets, derived/multi-unit symbols, non-two-layer boards, missing
 * pin assignments, implicit no-connects and single-terminal nets. R3
 * UNVERIFIED findings do not authorize release; they produce a PARTIAL
 * candidate and are retained in the adapter report. The exact source R3 JSON
 * is copied into the generated project for traceability.
 *
 * `intent`, `pipeline_result`, catalogue records and the source JSON must stay
 * alive for the call. All returned issue strings, result paths and compiler
 * output strings are copied/owned by `arena`.
 */
CopperR3KicadAdapterStatus
copper_r3_kicad_adapter_compile(Arena *arena, const CopperR3Intent *intent,
                                const CopperR3PipelineResult *pipeline_result,
                                const CopperR3KicadAdapterOptions *options,
                                CopperR3KicadAdapterResult *out);

const char *
copper_r3_kicad_adapter_status_name(CopperR3KicadAdapterStatus status);

#ifdef __cplusplus
}
#endif

#endif
