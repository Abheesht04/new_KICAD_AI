#ifndef COPPER_WORKBENCH_CATALOGUE_H
#define COPPER_WORKBENCH_CATALOGUE_H
#include <stddef.h>
/* Native catalogue creation and replacement. Never certifies a CAD identity. */
int wb_catalogue_scan(const char *symbol_root, const char *footprint_root,
                      const char *out_dir, const char *only_symbol);
int wb_catalogue_override(const char *base, const char *replacement,
                          const char *id, const char *out);
int wb_catalogue_search(const char *path, const char *query, size_t limit);
int wb_catalogue_export_part(const char *base, const char *id, const char *out);
int wb_footprint_search(const char *inventory, const char *query, size_t limit);
#endif
