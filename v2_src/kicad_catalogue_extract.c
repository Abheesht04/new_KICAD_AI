#include "kicad_catalogue_extract.h"

#include "filesystem.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool json_string(FILE *file, const char *value) {
    const unsigned char *p = (const unsigned char *)(value ? value : "");
    if (fputc('"', file) == EOF) return false;
    while (*p) {
        switch (*p) {
        case '"': if (fputs("\\\"", file) == EOF) return false; break;
        case '\\': if (fputs("\\\\", file) == EOF) return false; break;
        case '\b': if (fputs("\\b", file) == EOF) return false; break;
        case '\f': if (fputs("\\f", file) == EOF) return false; break;
        case '\n': if (fputs("\\n", file) == EOF) return false; break;
        case '\r': if (fputs("\\r", file) == EOF) return false; break;
        case '\t': if (fputs("\\t", file) == EOF) return false; break;
        default:
            if (*p < 0x20u) {
                if (fprintf(file, "\\u%04x", (unsigned)*p) < 0) return false;
            } else if (fputc(*p, file) == EOF) return false;
            break;
        }
        ++p;
    }
    return fputc('"', file) != EOF;
}

static const char *pin_role_from_kicad(const char *type) {
    if (!type) return "unknown";
    if (!strcmp(type, "input")) return "input";
    if (!strcmp(type, "output")) return "output";
    if (!strcmp(type, "bidirectional")) return "bidirectional";
    if (!strcmp(type, "passive")) return "passive";
    if (!strcmp(type, "power_in")) return "power_in";
    if (!strcmp(type, "power_out")) return "power_out";
    if (!strcmp(type, "no_connect")) return "no_connect";
    return "unknown";
}

static size_t pad_matches(const KicadFootprintAsset *fp, const char *number,
                          const KicadFootprintPad **found) {
    size_t count = 0u;
    if (found) *found = NULL;
    if (!fp || !number) return 0u;
    for (size_t i = 0u; i < fp->pad_count; ++i) {
        if (fp->pads[i].number && !strcmp(fp->pads[i].number, number)) {
            ++count;
            if (count == 1u && found) *found = &fp->pads[i];
        }
    }
    if (count != 1u && found) *found = NULL;
    return count;
}

static size_t pin_number_matches(const KicadSymbolPin *pins, size_t count,
                                 const char *number) {
    size_t matches = 0u;
    for (size_t i = 0u; i < count; ++i)
        if (pins[i].number && number && !strcmp(pins[i].number, number))
            ++matches;
    return matches;
}

static bool exact_number_mapping(const KicadPartAssetResolution *r) {
    if (!r || !r->symbol_found || !r->footprint_found ||
        r->symbol_is_suggestion || r->footprint_is_suggestion ||
        !r->effective_symbol_pin_inventory_complete || !r->footprint ||
        r->effective_symbol_pin_count == 0u ||
        r->effective_symbol_pin_count != r->footprint->pad_count)
        return false;
    for (size_t i = 0u; i < r->effective_symbol_pin_count; ++i) {
        const KicadSymbolPin *pin = &r->effective_symbol_pins[i];
        if (!pin->number || !pin->number[0] ||
            pin_number_matches(r->effective_symbol_pins,
                               r->effective_symbol_pin_count,
                               pin->number) != 1u ||
            pad_matches(r->footprint, pin->number, NULL) != 1u)
            return false;
    }
    for (size_t i = 0u; i < r->footprint->pad_count; ++i) {
        const char *number = r->footprint->pads[i].number;
        if (!number || !number[0] ||
            pad_matches(r->footprint, number, NULL) != 1u ||
            pin_number_matches(r->effective_symbol_pins,
                               r->effective_symbol_pin_count, number) != 1u)
            return false;
    }
    return true;
}

static bool write_symbol_pins(FILE *f, const KicadPartAssetResolution *r) {
    if (fputs("\"symbol_pins\":[", f) == EOF) return false;
    for (size_t i = 0u; i < r->effective_symbol_pin_count; ++i) {
        const KicadSymbolPin *p = &r->effective_symbol_pins[i];
        if (i && fputc(',', f) == EOF) return false;
        if (fputs("{\"number\":", f) == EOF || !json_string(f, p->number) ||
            fputs(",\"name\":", f) == EOF || !json_string(f, p->name) ||
            fputs(",\"electrical_type\":", f) == EOF ||
            !json_string(f, p->electrical_type) ||
            fprintf(f, ",\"unit\":%u,\"body_style\":%u}",
                    p->unit, p->body_style) < 0)
            return false;
    }
    return fputc(']', f) != EOF;
}

static bool write_footprint_pads(FILE *f, const KicadFootprintAsset *fp) {
    if (fputs("\"footprint_pads\":[", f) == EOF) return false;
    for (size_t i = 0u; i < fp->pad_count; ++i) {
        const KicadFootprintPad *p = &fp->pads[i];
        if (i && fputc(',', f) == EOF) return false;
        if (fputs("{\"number\":", f) == EOF || !json_string(f, p->number) ||
            fputs(",\"type\":", f) == EOF || !json_string(f, p->type) ||
            fputs(",\"shape\":", f) == EOF || !json_string(f, p->shape) ||
            fputs(",\"layers\":", f) == EOF || !json_string(f, p->layers ? p->layers : "") ||
            fprintf(f, ",\"x_nm\":%lld,\"y_nm\":%lld,\"rotation_mdeg\":%lld,"
                       "\"size_x_nm\":%lld,\"size_y_nm\":%lld,"
                       "\"drill_x_nm\":%lld,\"drill_y_nm\":%lld,"
                       "\"drill_offset_x_nm\":%lld,\"drill_offset_y_nm\":%lld}",
                    (long long)p->x_nm, (long long)p->y_nm,
                    (long long)p->rotation_mdeg, (long long)p->size_x_nm,
                    (long long)p->size_y_nm, (long long)p->drill_x_nm,
                    (long long)p->drill_y_nm,
                    (long long)p->drill_offset_x_nm,
                    (long long)p->drill_offset_y_nm) < 0)
            return false;
    }
    return fputc(']', f) != EOF;
}

static bool write_symbol_metadata(FILE *f, const KicadSymbolAsset *symbol) {
    if (fputs("\"symbol_metadata\":{\"reference_prefix\":", f) == EOF ||
        !json_string(f, symbol && symbol->reference_prefix ? symbol->reference_prefix : "") ||
        fputs(",\"footprint_default\":", f) == EOF ||
        !json_string(f, symbol && symbol->footprint_default ? symbol->footprint_default : "") ||
        fputs(",\"footprint_filter\":", f) == EOF ||
        !json_string(f, symbol && symbol->footprint_filter ? symbol->footprint_filter : "") ||
        fputs(",\"datasheet\":", f) == EOF ||
        !json_string(f, symbol && symbol->datasheet ? symbol->datasheet : "") ||
        fputs(",\"simulation\":{\"name\":", f) == EOF ||
        !json_string(f, symbol && symbol->sim_name ? symbol->sim_name : "") ||
        fputs(",\"library\":", f) == EOF ||
        !json_string(f, symbol && symbol->sim_library ? symbol->sim_library : "") ||
        fputs(",\"device\":", f) == EOF ||
        !json_string(f, symbol && symbol->sim_device ? symbol->sim_device : "") ||
        fputs(",\"pins\":", f) == EOF ||
        !json_string(f, symbol && symbol->sim_pins ? symbol->sim_pins : "") ||
        fputs(",\"params\":", f) == EOF ||
        !json_string(f, symbol && symbol->sim_params ? symbol->sim_params : "") ||
        fputs(",\"type\":", f) == EOF ||
        !json_string(f, symbol && symbol->sim_type ? symbol->sim_type : "") ||
        fputs("}}", f) == EOF)
        return false;
    return true;
}

static bool write_footprint_metadata(FILE *f, const KicadFootprintAsset *fp) {
    if (fputs("\"footprint_metadata\":{\"description\":", f) == EOF ||
        !json_string(f, fp && fp->description ? fp->description : "") ||
        fputs(",\"tags\":", f) == EOF ||
        !json_string(f, fp && fp->tags ? fp->tags : "") ||
        fputs("}", f) == EOF)
        return false;
    return true;
}

static bool write_proposed_maps(FILE *f, const KicadPartAssetResolution *r,
                                bool maps_allowed, bool specs_allowed) {
    if (fputs("\"proposed_pins\":[", f) == EOF) return false;
    if (maps_allowed) {
        for (size_t i = 0u; i < r->effective_symbol_pin_count; ++i) {
            const KicadSymbolPin *p = &r->effective_symbol_pins[i];
            if (i && fputc(',', f) == EOF) return false;
            if (fputs("{\"terminal\":", f) == EOF ||
                !json_string(f, p->number) ||
                fputs(",\"symbol_pin\":", f) == EOF ||
                !json_string(f, p->number) ||
                fputs(",\"footprint_pad\":", f) == EOF ||
                !json_string(f, p->number) ||
                fprintf(f, ",\"unit\":%u,\"body_style\":%u}",
                        p->unit, p->body_style) < 0)
                return false;
        }
    }
    if (fputs("],\"proposed_pin_specs\":[", f) == EOF) return false;
    if (specs_allowed) {
        for (size_t i = 0u; i < r->effective_symbol_pin_count; ++i) {
            const KicadSymbolPin *p = &r->effective_symbol_pins[i];
            if (i && fputc(',', f) == EOF) return false;
            if (fprintf(f, "{\"unit\":%u,\"body_style\":%u,\"symbol_pin\":",
                        p->unit, p->body_style) < 0 ||
                !json_string(f, p->number) ||
                fputs(",\"role\":", f) == EOF ||
                !json_string(f, pin_role_from_kicad(p->electrical_type)) ||
                fputs(",\"source\":{\"url\":", f) == EOF ||
                !json_string(f, "kicad-library://symbol-pin-electrical-type") ||
                fputs(",\"document\":", f) == EOF ||
                !json_string(f, r->symbol_path ? r->symbol_path : "KiCad symbol library") ||
                fputs(",\"status\":\"unverified\"}", f) == EOF ||
                fputc('}', f) == EOF)
                return false;
        }
    }
    return fputc(']', f) != EOF;
}

KicadAssetStatus kicad_catalogue_extract_write(
    const char *catalogue_path, const char *symbols_root,
    const char *footprints_root, const char *output_path,
    KicadCatalogueExtractSummary *summary, KicadAssetError *error) {
    if (summary) memset(summary, 0, sizeof(*summary));
    if (error) memset(error, 0, sizeof(*error));
    if (!catalogue_path || !symbols_root || !footprints_root || !output_path || !summary) {
        if (error) { error->code = KICAD_ASSET_ERR_ARGUMENT; error->message = "catalogue, KiCad roots, output and summary are required"; }
        return KICAD_ASSET_ERR_ARGUMENT;
    }
    Arena arena;
    arena_init(&arena, 256u * 1024u);
    PartCatalogue catalogue;
    PartCatalogueError catalogue_error = {0};
    PartCatalogueStatus pc = part_catalogue_parse_file(&arena, catalogue_path,
                                                       &catalogue, &catalogue_error);
    if (pc != PART_CATALOGUE_OK) {
        if (error) { error->code = KICAD_ASSET_ERR_SCHEMA; error->message = catalogue_error.message ? catalogue_error.message : "catalogue parse failed"; error->item_index = catalogue_error.item_index; }
        arena_destroy(&arena);
        return KICAD_ASSET_ERR_SCHEMA;
    }
    KicadAssetRootOptions root_options;
    memset(&root_options, 0, sizeof(root_options));
    root_options.symbol_root = symbols_root;
    root_options.footprint_root = footprints_root;
    KicadAssetRoots roots;
    KicadAssetDiscoveryStatus ds = kicad_asset_roots_discover(&arena, &root_options, &roots);
    if (ds != KICAD_DISCOVERY_OK) {
        if (error) { error->code = KICAD_ASSET_ERR_NOT_FOUND; error->message = "KiCad symbol/footprint roots could not be discovered"; }
        arena_destroy(&arena);
        return KICAD_ASSET_ERR_NOT_FOUND;
    }
    FILE *f = NULL;
#ifdef _WIN32
    if (fopen_s(&f, output_path, "wb") != 0) f = NULL;
#else
    f = fopen(output_path, "wb");
#endif
    if (!f) {
        if (error) { error->code = KICAD_ASSET_ERR_IO; error->message = "cannot create KiCad catalogue evidence report"; }
        arena_destroy(&arena);
        return KICAD_ASSET_ERR_IO;
    }
    bool ok = fputs("{\"schema\":\"copper.kicad-catalogue-evidence\",\"schema_version\":1,\"mapping_policy\":\"exact_unique_pin_number_to_pad_number_only\",\"mapping_is_unverified_inference\":true,\"parts\":[", f) != EOF;
    summary->part_count = catalogue.part_count;
    for (size_t i = 0u; ok && i < catalogue.part_count; ++i) {
        const PartRecord *part = &catalogue.parts[i];
        KicadPartAssetResolution r;
        KicadAssetError local = {0};
        KicadAssetStatus status = kicad_part_asset_resolve(&arena, part, &roots, &r, &local);
        bool exact = exact_number_mapping(&r);
        if (i && fputc(',', f) == EOF) ok = false;
        if (!ok) break;
        if (r.symbol_found && !r.symbol_is_suggestion) ++summary->symbol_resolved_count;
        if (r.footprint_found && !r.footprint_is_suggestion) ++summary->footprint_resolved_count;
        if (r.explicit_mapping_valid) ++summary->explicit_mapping_valid_count;
        if (exact && part->pin_count == 0u) ++summary->exact_mapping_candidate_count;
        if ((!r.symbol_found || r.symbol_is_suggestion ||
             !r.footprint_found || r.footprint_is_suggestion))
            ++summary->missing_asset_count;
        if ((!exact && !r.explicit_mapping_valid) && r.symbol_found && r.footprint_found) ++summary->ambiguous_or_incomplete_count;
        ok = fputs("{\"id\":", f) != EOF && json_string(f, part->id) &&
             fputs(",\"symbol_id\":", f) != EOF && json_string(f, part->symbol_id ? part->symbol_id : "") &&
             fputs(",\"footprint_id\":", f) != EOF && json_string(f, part->footprint_id ? part->footprint_id : "") &&
             fputs(",\"effective_symbol_id\":", f) != EOF && json_string(f, r.effective_symbol_id ? r.effective_symbol_id : "") &&
             fputs(",\"effective_footprint_id\":", f) != EOF && json_string(f, r.effective_footprint_id ? r.effective_footprint_id : "") &&
             fputs(",\"suggested_symbol_id\":", f) != EOF && json_string(f, r.suggested_symbol_id ? r.suggested_symbol_id : "") &&
             fputs(",\"suggested_footprint_id\":", f) != EOF && json_string(f, r.suggested_footprint_id ? r.suggested_footprint_id : "") &&
             fputs(",\"suggested_footprint_filter\":", f) != EOF && json_string(f, r.suggested_footprint_filter ? r.suggested_footprint_filter : "") &&
             fputs(",\"symbol_found\":", f) != EOF && fputs(r.symbol_found ? "true" : "false", f) != EOF &&
             fputs(",\"footprint_found\":", f) != EOF && fputs(r.footprint_found ? "true" : "false", f) != EOF &&
             fputs(",\"symbol_is_suggestion\":", f) != EOF && fputs(r.symbol_is_suggestion ? "true" : "false", f) != EOF &&
             fputs(",\"footprint_is_suggestion\":", f) != EOF && fputs(r.footprint_is_suggestion ? "true" : "false", f) != EOF &&
             fputs(",\"explicit_mapping_valid\":", f) != EOF && fputs(r.explicit_mapping_valid ? "true" : "false", f) != EOF &&
             fputs(",\"exact_number_mapping_candidate\":", f) != EOF && fputs(exact ? "true" : "false", f) != EOF &&
             fputs(",\"resolver_status\":", f) != EOF && json_string(f, r.explicit_mapping_valid ? "OK" : (exact ? "INFERRED_UNVERIFIED" : kicad_asset_status_name(status))) &&
             fputs(",\"mapping_status\":", f) != EOF && json_string(f, r.explicit_mapping_valid ? "EXPLICIT_VALID" : (exact ? "INFERRED_UNVERIFIED" : ((r.symbol_is_suggestion || r.footprint_is_suggestion) ? "SUGGESTED_ASSET_NOT_ACCEPTED" : kicad_pin_map_resolution_name(r.pin_map_resolution)))) &&
             fputs(",\"symbol_path\":", f) != EOF && json_string(f, r.symbol_path ? r.symbol_path : "") &&
             fputs(",\"footprint_path\":", f) != EOF && json_string(f, r.footprint_path ? r.footprint_path : "") &&
             fputs(",\"message\":", f) != EOF && json_string(f, r.message ? r.message : "") && fputc(',', f) != EOF;
        if (ok && r.symbol_found && r.effective_symbol_pin_inventory_complete) ok = write_symbol_pins(f, &r);
        else if (ok) ok = fputs("\"symbol_pins\":[]", f) != EOF;
        if (ok && fputc(',', f) != EOF) ok = write_symbol_metadata(f, r.symbol);
        else ok = false;
        if (ok && fputc(',', f) != EOF) {
            if (r.footprint_found) ok = write_footprint_pads(f, r.footprint);
            else ok = fputs("\"footprint_pads\":[]", f) != EOF;
        } else ok = false;
        if (ok && fputc(',', f) != EOF) ok = write_footprint_metadata(f, r.footprint);
        else ok = false;
        if (ok && fputc(',', f) != EOF) ok = write_proposed_maps(f, &r, exact && part->pin_count == 0u,
                                                    r.symbol_found && !r.symbol_is_suggestion && r.effective_symbol_pin_inventory_complete);
        else ok = false;
        if (ok && fputc('}', f) == EOF) ok = false;
    }
    if (ok) ok = fputs("]}\n", f) != EOF;
    if (fclose(f) != 0) ok = false;
    arena_destroy(&arena);
    if (!ok) {
        if (error) { error->code = KICAD_ASSET_ERR_IO; error->message = "failed writing KiCad catalogue evidence report"; }
        return KICAD_ASSET_ERR_IO;
    }
    if (error) { error->code = KICAD_ASSET_OK; error->message = NULL; error->item_index = SIZE_MAX; }
    return KICAD_ASSET_OK;
}
