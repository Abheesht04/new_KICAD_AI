#ifndef COPPER_CATALOGUE_JSON_H
#define COPPER_CATALOGUE_JSON_H
#include "IR.h"
#include <stdbool.h>
#include <stddef.h>
/* Converts the canonical JSON representation to the existing typed catalogue
 * parser's IR. It does not grant verification to supplier data. */
IRNode *copper_catalogue_json_to_ir(Arena *arena,const char *text,size_t length);
/* Explicit column mappings, e.g. mpn=Manufacturer Part Number. UTF-8 CSV,
 * RFC-style quoting, delimiter supplied by caller. Writes exclusive output. */
bool copper_catalogue_csv_import(const char *source,const char *output,char delimiter,
                                 const char *const *maps,size_t map_count,
                                 size_t *rows,const char **message);
#endif
