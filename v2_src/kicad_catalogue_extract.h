#ifndef COPPER_KICAD_CATALOGUE_EXTRACT_H
#define COPPER_KICAD_CATALOGUE_EXTRACT_H

#include "kicad_asset_resolver.h"
#include "part_catalogue.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct KicadCatalogueExtractSummary {
    size_t part_count;
    size_t symbol_resolved_count;
    size_t footprint_resolved_count;
    size_t exact_mapping_candidate_count;
    size_t explicit_mapping_valid_count;
    size_t ambiguous_or_incomplete_count;
    size_t missing_asset_count;
} KicadCatalogueExtractSummary;

/* Extracts symbol-pin electrical types and footprint-pad physical metadata
 * from exact KiCad library IDs in a copper.parts-json/.parts catalogue.
 * A proposed terminal-to-pad map is emitted only when symbol pin numbers and
 * footprint pad numbers form an exact, unique one-to-one set. Such a map is
 * labelled inferred/unverified: KiCad libraries do not encode a universal
 * symbol-pin-to-footprint-pad relation. */
KicadAssetStatus kicad_catalogue_extract_write(
    const char *catalogue_path,
    const char *symbols_root,
    const char *footprints_root,
    const char *output_path,
    KicadCatalogueExtractSummary *summary,
    KicadAssetError *error);

#ifdef __cplusplus
}
#endif
#endif
