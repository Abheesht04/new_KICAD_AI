#ifndef COPPER_PROJECT_KICAD_H
#define COPPER_PROJECT_KICAD_H

#include "arena.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum ProjectSettingsStatus {
    PROJECT_SETTINGS_OK = 0,
    PROJECT_SETTINGS_ERR_ARGUMENT,
    PROJECT_SETTINGS_ERR_IO,
    PROJECT_SETTINGS_ERR_JSON,
    PROJECT_SETTINGS_ERR_ROOT,
    PROJECT_SETTINGS_ERR_MEMORY,
    PROJECT_SETTINGS_ERR_RANGE
} ProjectSettingsStatus;

typedef enum ProjectJsonValueKind {
    PROJECT_JSON_NULL = 0,
    PROJECT_JSON_BOOLEAN,
    PROJECT_JSON_NUMBER,
    PROJECT_JSON_STRING,
    PROJECT_JSON_OBJECT,
    PROJECT_JSON_ARRAY
} ProjectJsonValueKind;

typedef struct ProjectSettingKV {
    const char *name;
    const char *value_json; /* original JSON literal, validated by the parser */
    ProjectJsonValueKind value_kind;
} ProjectSettingKV;

typedef struct ProjectNetClassIR {
    const char *name;
    int64_t clearance_nm;
    int64_t track_width_nm;
    int64_t diff_pair_width_nm;
    int64_t diff_pair_gap_nm;
    int64_t diff_pair_via_gap_nm;
    int64_t via_diameter_nm;
    int64_t via_drill_nm;
    int64_t microvia_diameter_nm;
    int64_t microvia_drill_nm;
    int64_t bus_width;
    int64_t priority;
    const char *raw_object_json;
} ProjectNetClassIR;

typedef struct ProjectSettingsIR {
    Arena *arena;
    uint32_t metadata_version;
    const char *filename;
    ProjectNetClassIR *net_classes;
    size_t net_class_count;
    ProjectSettingKV *board_rules;
    size_t board_rule_count;
    ProjectSettingKV *board_rule_severities;
    size_t board_rule_severity_count;
    ProjectSettingKV *erc_rule_severities;
    size_t erc_rule_severity_count;
    const char *source_json; /* full source retained in arena */
    size_t source_json_length;
} ProjectSettingsIR;

typedef struct ProjectSettingsDiag {
    ProjectSettingsStatus status;
    char message[192];
    size_t line;
    size_t column;
} ProjectSettingsDiag;

/* KiCad 9 board-wide dimensional constraints stored under
 * board.design_settings.rules. Values cross the Copper/KiCad boundary in
 * integer nanometres; the project file stores millimetres as JSON numbers. */
typedef enum ProjectBoardRuleKey {
    PROJECT_BOARD_RULE_MIN_CLEARANCE = 0,
    PROJECT_BOARD_RULE_MIN_TRACK_WIDTH,
    PROJECT_BOARD_RULE_MIN_CONNECTION,
    PROJECT_BOARD_RULE_MIN_VIA_ANNULAR_WIDTH,
    PROJECT_BOARD_RULE_MIN_VIA_DIAMETER,
    PROJECT_BOARD_RULE_MIN_THROUGH_HOLE_DIAMETER,
    PROJECT_BOARD_RULE_MIN_COPPER_EDGE_CLEARANCE,
    PROJECT_BOARD_RULE_MIN_HOLE_CLEARANCE,
    PROJECT_BOARD_RULE_MIN_HOLE_TO_HOLE,
    PROJECT_BOARD_RULE_MIN_MICROVIA_DIAMETER,
    PROJECT_BOARD_RULE_MIN_MICROVIA_DRILL,
    PROJECT_BOARD_RULE_MIN_SILK_CLEARANCE,
    PROJECT_BOARD_RULE_MIN_TEXT_HEIGHT,
    PROJECT_BOARD_RULE_MIN_TEXT_THICKNESS, /* legacy project key */
    PROJECT_BOARD_RULE_MIN_SILK_LINE_WIDTH, /* current KiCad key */
    PROJECT_BOARD_RULE_MIN_GROOVE_WIDTH,
    PROJECT_BOARD_RULE_COUNT
} ProjectBoardRuleKey;

typedef struct ProjectBoardRuleOverride {
    ProjectBoardRuleKey key;
    int64_t value_nm;
} ProjectBoardRuleOverride;

/* Rendered JSON is malloc-owned and released with free(). */
ProjectSettingsStatus project_settings_render_board_rule_overrides(
    const char *source_json, size_t source_length,
    const ProjectBoardRuleOverride *overrides, size_t override_count,
    char **out_json, size_t *out_length, ProjectSettingsDiag *diag);

/* Reads source_path and atomically creates staged_path. Existing destinations
 * are never overwritten. The source project is never modified. */
ProjectSettingsStatus project_settings_stage_board_rule_overrides(
    const char *source_path, const char *staged_path,
    const ProjectBoardRuleOverride *overrides, size_t override_count,
    ProjectSettingsDiag *diag);

const char *project_board_rule_key_name(ProjectBoardRuleKey key);

ProjectSettingsStatus project_settings_init(ProjectSettingsIR *out, Arena *arena);
ProjectSettingsStatus project_settings_parse(Arena *arena, const char *source,
                                               size_t source_length,
                                               ProjectSettingsIR *out,
                                               ProjectSettingsDiag *diag);
ProjectSettingsStatus project_settings_load_kicad(const char *path, Arena *arena,
                                                    ProjectSettingsIR *out,
                                                    ProjectSettingsDiag *diag);
const char *project_settings_status_name(ProjectSettingsStatus status);

#ifdef __cplusplus
}
#endif
#endif
