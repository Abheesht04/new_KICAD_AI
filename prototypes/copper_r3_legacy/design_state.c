#include "design_state.h"

#include "filesystem.h"
#include "json_extractor.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <math.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define DESIGN_STATE_SCHEMA "copper.design-state"
#define DESIGN_STATE_SCHEMA_VERSION 2
#define DESIGN_STATE_MAX_ARTIFACTS 8192u
#define DESIGN_STATE_MAX_FILE_BYTES (16u * 1024u * 1024u)
#define DESIGN_STATE_HISTORY_MAX_BYTES (16u * 1024u * 1024u)
#define DESIGN_STATE_MAX_EVIDENCE 16384u
#define DESIGN_STATE_MAX_EVENTS 8192u
#define DESIGN_STATE_MAX_TEXT (COPPER_DESIGN_STATE_TEXT_MAX)

typedef struct CopperArtifactRecord {
    char *key;
    CopperArtifactType type;
    char *path;
    char sha256[COPPER_DESIGN_STATE_SHA256_HEX];
    bool has_sha256;
    CopperArtifactStatus status;
    CopperArtifactFileState file_state;
    uint64_t produced_revision;
    char **dependencies;
    size_t dependency_count;
} CopperArtifactRecord;

typedef struct CopperArtifactSet {
    CopperArtifactRecord *items;
    size_t count;
    size_t capacity;
} CopperArtifactSet;

typedef struct CopperPipelineStageRecord {
    CopperPipelineStatus status;
    char *summary;
    uint64_t produced_revision;
    char **input_artifact_keys;
    size_t input_artifact_count;
} CopperPipelineStageRecord;

typedef struct CopperEvidenceRecord {
    char *key;
    CopperEvidenceCategory category;
    CopperEvidenceSeverity severity;
    CopperEvidenceVerdict verdict;
    char *subject;
    char *metric;
    char *message;
    char *unit;
    char *source_artifact_key;
    bool has_actual;
    double actual;
    bool has_lower_bound;
    double lower_bound;
    bool has_upper_bound;
    double upper_bound;
    bool has_tolerance;
    double tolerance;
    uint64_t produced_revision;
} CopperEvidenceRecord;

typedef struct CopperEvidenceSet {
    CopperEvidenceRecord *items;
    size_t count;
    size_t capacity;
} CopperEvidenceSet;

typedef struct CopperDesignEventRecord {
    uint64_t sequence;
    char timestamp_utc[COPPER_DESIGN_STATE_TIMESTAMP_MAX];
    char *action;
    char *actor;
    char *target;
    char *message;
    char *before_value;
    char *after_value;
    uint64_t revision;
    bool board_update;
} CopperDesignEventRecord;

typedef struct CopperDesignStateImpl {
    char *project_root;
    char *state_path;
    char *history_path;
    char *board_history_path;
    char *design_name;
    char project_id[COPPER_DESIGN_STATE_PROJECT_ID_HEX];
    uint64_t next_revision;
    uint64_t committed_revision;
    bool candidate_open;
    uint64_t candidate_revision;
    uint64_t candidate_parent_revision;
    CopperArtifactSet committed;
    CopperArtifactSet candidate;
    CopperPipelineStageRecord committed_stages[COPPER_STAGE_COUNT];
    CopperPipelineStageRecord candidate_stages[COPPER_STAGE_COUNT];
    CopperEvidenceSet committed_evidence;
    CopperEvidenceSet candidate_evidence;
    CopperDesignEventRecord *events;
    size_t event_count;
    size_t event_capacity;
    uint64_t next_event_sequence;
} CopperDesignStateImpl;

typedef struct StringBuilder {
    char *data;
    size_t length;
    size_t capacity;
    bool failed;
} StringBuilder;

static void error_set(CopperDesignStateError *error,
                      CopperDesignStateStatus status, FsStatus fs_status,
                      const char *format, ...) {
    if (error == NULL) return;
    error->status = status;
    error->filesystem_status = fs_status;
    error->message[0] = '\0';
    if (format != NULL) {
        va_list args;
        va_start(args, format);
        (void)vsnprintf(error->message, sizeof(error->message), format, args);
        va_end(args);
    }
}

static char *copy_string(const char *value) {
    size_t length;
    char *copy;
    if (value == NULL) return NULL;
    length = strlen(value);
    if (length == SIZE_MAX) return NULL;
    copy = (char *)malloc(length + 1u);
    if (copy != NULL) memcpy(copy, value, length + 1u);
    return copy;
}

static bool valid_key(const char *key) {
    size_t length;
    if (key == NULL) return false;
    length = strlen(key);
    if (length == 0u || length > COPPER_DESIGN_STATE_KEY_MAX) return false;
    for (size_t i = 0; i < length; ++i) {
        unsigned char c = (unsigned char)key[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-' ||
              c == '.' || c == ':' || c == '/')) return false;
    }
    return true;
}

static bool valid_type(CopperArtifactType type) {
    return (unsigned)type <= (unsigned)COPPER_ARTIFACT_REPORT;
}

static bool valid_artifact_status(CopperArtifactStatus status) {
    return (unsigned)status <= (unsigned)COPPER_ARTIFACT_STALE;
}

const char *copper_design_state_status_name(CopperDesignStateStatus status) {
    static const char *const names[] = {
        "OK", "ARGUMENT_ERROR", "IO_ERROR", "FORMAT_ERROR",
        "UNSUPPORTED_VERSION", "MEMORY_ERROR", "NOT_FOUND",
        "DUPLICATE", "NO_CANDIDATE", "CANDIDATE_EXISTS",
        "DEPENDENCY_ERROR", "DEPENDENCY_CYCLE", "RANGE_ERROR",
        "CONFLICT"};
    if ((unsigned)status >= sizeof(names) / sizeof(names[0]))
        return "UNKNOWN_STATUS";
    return names[status];
}

const char *copper_artifact_type_name(CopperArtifactType type) {
    static const char *const names[] = {
        "other", "intent", "catalogue", "resolution", "topology",
        "circuit", "mna_result", "schematic", "netlist", "pcb",
        "physics_result", "dfm_result", "gerber", "drill", "report"};
    if ((unsigned)type >= sizeof(names) / sizeof(names[0])) return "unknown";
    return names[type];
}

const char *copper_artifact_status_name(CopperArtifactStatus status) {
    static const char *const names[] = {
        "unassessed", "pass", "fail", "unverified", "stale"};
    if ((unsigned)status >= sizeof(names) / sizeof(names[0])) return "unknown";
    return names[status];
}

const char *copper_artifact_file_state_name(CopperArtifactFileState state) {
    static const char *const names[] = {
        "not_tracked", "present", "missing", "external_change"};
    if ((unsigned)state >= sizeof(names) / sizeof(names[0])) return "unknown";
    return names[state];
}

const char *copper_pipeline_stage_name(CopperPipelineStage stage) {
    static const char *const names[COPPER_STAGE_COUNT] = {
        "intent", "resolution", "topology", "circuit", "mna_baseline",
        "schematic_generation", "netlist_parity", "pcb_generation",
        "initial_physics", "dfm_routing", "post_dfm_physics",
        "post_layout_mna", "kicad_drc", "manufacturing_export",
        "manufacturing_readback"};
    if ((unsigned)stage >= COPPER_STAGE_COUNT) return "unknown";
    return names[stage];
}

const char *copper_pipeline_status_name(CopperPipelineStatus status) {
    static const char *const names[] = {
        "not_started", "running", "pass", "fail", "unverified",
        "skipped", "stale"};
    if ((unsigned)status >= sizeof(names) / sizeof(names[0])) return "unknown";
    return names[status];
}

const char *copper_evidence_category_name(CopperEvidenceCategory category) {
    static const char *const names[] = {
        "general", "resolution", "topology", "electrical", "physics",
        "dfm", "connectivity", "kicad", "manufacturing"};
    if ((unsigned)category >= sizeof(names) / sizeof(names[0])) return "unknown";
    return names[category];
}

const char *copper_evidence_severity_name(CopperEvidenceSeverity severity) {
    static const char *const names[] = {"info", "warning", "error", "critical"};
    if ((unsigned)severity >= sizeof(names) / sizeof(names[0])) return "unknown";
    return names[severity];
}

const char *copper_evidence_verdict_name(CopperEvidenceVerdict verdict) {
    static const char *const names[] = {"pass", "fail", "unverified", "info", "stale"};
    if ((unsigned)verdict >= sizeof(names) / sizeof(names[0])) return "unknown";
    return names[verdict];
}

static bool parse_type(const char *name, CopperArtifactType *out) {
    for (unsigned i = 0; i <= (unsigned)COPPER_ARTIFACT_REPORT; ++i) {
        if (strcmp(name, copper_artifact_type_name((CopperArtifactType)i)) == 0) {
            *out = (CopperArtifactType)i;
            return true;
        }
    }
    return false;
}

static bool parse_status(const char *name, CopperArtifactStatus *out) {
    for (unsigned i = 0; i <= (unsigned)COPPER_ARTIFACT_STALE; ++i) {
        if (strcmp(name, copper_artifact_status_name((CopperArtifactStatus)i)) == 0) {
            *out = (CopperArtifactStatus)i;
            return true;
        }
    }
    return false;
}

static bool parse_file_state(const char *name, CopperArtifactFileState *out) {
    for (unsigned i = 0; i <= (unsigned)COPPER_ARTIFACT_FILE_EXTERNAL_CHANGE; ++i) {
        if (strcmp(name, copper_artifact_file_state_name((CopperArtifactFileState)i)) == 0) {
            *out = (CopperArtifactFileState)i;
            return true;
        }
    }
    return false;
}

static bool parse_pipeline_status(const char *name, CopperPipelineStatus *out) {
    for (unsigned i = 0; i <= (unsigned)COPPER_PIPELINE_STALE; ++i) {
        if (strcmp(name, copper_pipeline_status_name((CopperPipelineStatus)i)) == 0) {
            *out = (CopperPipelineStatus)i;
            return true;
        }
    }
    return false;
}

static bool parse_evidence_category(const char *name, CopperEvidenceCategory *out) {
    for (unsigned i = 0; i <= (unsigned)COPPER_EVIDENCE_MANUFACTURING; ++i) {
        if (strcmp(name, copper_evidence_category_name((CopperEvidenceCategory)i)) == 0) {
            *out = (CopperEvidenceCategory)i;
            return true;
        }
    }
    return false;
}

static bool parse_evidence_severity(const char *name, CopperEvidenceSeverity *out) {
    for (unsigned i = 0; i <= (unsigned)COPPER_EVIDENCE_CRITICAL; ++i) {
        if (strcmp(name, copper_evidence_severity_name((CopperEvidenceSeverity)i)) == 0) {
            *out = (CopperEvidenceSeverity)i;
            return true;
        }
    }
    return false;
}

static bool parse_evidence_verdict(const char *name, CopperEvidenceVerdict *out) {
    for (unsigned i = 0; i <= (unsigned)COPPER_EVIDENCE_VERDICT_STALE; ++i) {
        if (strcmp(name, copper_evidence_verdict_name((CopperEvidenceVerdict)i)) == 0) {
            *out = (CopperEvidenceVerdict)i;
            return true;
        }
    }
    return false;
}

static void artifact_clear(CopperArtifactRecord *artifact) {
    if (artifact == NULL) return;
    free(artifact->key);
    free(artifact->path);
    if (artifact->dependencies != NULL) {
        for (size_t i = 0; i < artifact->dependency_count; ++i)
            free(artifact->dependencies[i]);
    }
    free(artifact->dependencies);
    memset(artifact, 0, sizeof(*artifact));
}

static void artifact_set_clear(CopperArtifactSet *set) {
    if (set == NULL) return;
    for (size_t i = 0; i < set->count; ++i) artifact_clear(&set->items[i]);
    free(set->items);
    memset(set, 0, sizeof(*set));
}

static bool artifact_set_reserve(CopperArtifactSet *set, size_t needed) {
    size_t capacity;
    CopperArtifactRecord *items;
    if (needed <= set->capacity) return true;
    if (needed > DESIGN_STATE_MAX_ARTIFACTS) return false;
    capacity = set->capacity == 0u ? 8u : set->capacity;
    while (capacity < needed) {
        if (capacity > DESIGN_STATE_MAX_ARTIFACTS / 2u) {
            capacity = DESIGN_STATE_MAX_ARTIFACTS;
            break;
        }
        capacity *= 2u;
    }
    if (capacity < needed || capacity > SIZE_MAX / sizeof(*items)) return false;
    items = (CopperArtifactRecord *)realloc(set->items,
                                            capacity * sizeof(*items));
    if (items == NULL) return false;
    set->items = items;
    set->capacity = capacity;
    return true;
}

static ptrdiff_t artifact_find_index(const CopperArtifactSet *set,
                                     const char *key) {
    if (set == NULL || key == NULL) return -1;
    for (size_t i = 0; i < set->count; ++i)
        if (strcmp(set->items[i].key, key) == 0) return (ptrdiff_t)i;
    return -1;
}

static CopperArtifactRecord *artifact_find(CopperArtifactSet *set,
                                            const char *key) {
    ptrdiff_t index = artifact_find_index(set, key);
    return index < 0 ? NULL : &set->items[(size_t)index];
}

static bool artifact_clone(const CopperArtifactRecord *source,
                           CopperArtifactRecord *out) {
    memset(out, 0, sizeof(*out));
    out->key = copy_string(source->key);
    out->path = copy_string(source->path);
    if (source->key != NULL && out->key == NULL) goto fail;
    if (source->path != NULL && out->path == NULL) goto fail;
    out->type = source->type;
    memcpy(out->sha256, source->sha256, sizeof(out->sha256));
    out->has_sha256 = source->has_sha256;
    out->status = source->status;
    out->file_state = source->file_state;
    out->produced_revision = source->produced_revision;
    if (source->dependency_count != 0u) {
        if (source->dependency_count > SIZE_MAX / sizeof(char *)) goto fail;
        out->dependencies = (char **)calloc(source->dependency_count,
                                            sizeof(char *));
        if (out->dependencies == NULL) goto fail;
        for (size_t i = 0; i < source->dependency_count; ++i) {
            out->dependencies[i] = copy_string(source->dependencies[i]);
            if (out->dependencies[i] == NULL) goto fail;
            ++out->dependency_count;
        }
    }
    return true;
fail:
    artifact_clear(out);
    return false;
}

static bool artifact_set_clone(const CopperArtifactSet *source,
                               CopperArtifactSet *out) {
    memset(out, 0, sizeof(*out));
    if (source->count == 0u) return true;
    if (!artifact_set_reserve(out, source->count)) return false;
    for (size_t i = 0; i < source->count; ++i) {
        if (!artifact_clone(&source->items[i], &out->items[i])) {
            out->count = i;
            artifact_set_clear(out);
            return false;
        }
        ++out->count;
    }
    return true;
}

static void pipeline_stage_clear(CopperPipelineStageRecord *record) {
    if (record == NULL) return;
    free(record->summary);
    for (size_t i = 0; i < record->input_artifact_count; ++i)
        free(record->input_artifact_keys[i]);
    free(record->input_artifact_keys);
    memset(record, 0, sizeof(*record));
    record->status = COPPER_PIPELINE_NOT_STARTED;
}

static void pipeline_stages_clear(CopperPipelineStageRecord records[COPPER_STAGE_COUNT]) {
    for (size_t i = 0; i < COPPER_STAGE_COUNT; ++i) pipeline_stage_clear(&records[i]);
}

static bool clone_string_array(char *const *source, size_t count, char ***out) {
    char **items;
    *out = NULL;
    if (count == 0u) return true;
    if (source == NULL || count > SIZE_MAX / sizeof(char *)) return false;
    items = (char **)calloc(count, sizeof(char *));
    if (items == NULL) return false;
    for (size_t i = 0; i < count; ++i) {
        items[i] = copy_string(source[i]);
        if (items[i] == NULL) {
            for (size_t j = 0; j <= i; ++j) free(items[j]);
            free(items);
            return false;
        }
    }
    *out = items;
    return true;
}

static bool pipeline_stages_clone(
    const CopperPipelineStageRecord source[COPPER_STAGE_COUNT],
    CopperPipelineStageRecord out[COPPER_STAGE_COUNT]) {
    memset(out, 0, sizeof(CopperPipelineStageRecord) * COPPER_STAGE_COUNT);
    for (size_t i = 0; i < COPPER_STAGE_COUNT; ++i) {
        out[i].status = source[i].status;
        out[i].produced_revision = source[i].produced_revision;
        out[i].summary = copy_string(source[i].summary);
        if (source[i].summary != NULL && out[i].summary == NULL) goto fail;
        if (!clone_string_array(source[i].input_artifact_keys,
                                source[i].input_artifact_count,
                                &out[i].input_artifact_keys)) goto fail;
        out[i].input_artifact_count = source[i].input_artifact_count;
    }
    return true;
fail:
    pipeline_stages_clear(out);
    return false;
}

static bool pipeline_stage_inputs_equal(const CopperPipelineStageRecord *a,
                                        const CopperPipelineStageRecord *b) {
    if (a->input_artifact_count != b->input_artifact_count) return false;
    for (size_t i = 0; i < a->input_artifact_count; ++i) {
        bool found = false;
        for (size_t j = 0; j < b->input_artifact_count; ++j) {
            if (strcmp(a->input_artifact_keys[i], b->input_artifact_keys[j]) == 0) {
                found = true; break;
            }
        }
        if (!found) return false;
    }
    return true;
}

static void evidence_record_clear(CopperEvidenceRecord *record) {
    if (record == NULL) return;
    free(record->key); free(record->subject); free(record->metric);
    free(record->message); free(record->unit); free(record->source_artifact_key);
    memset(record, 0, sizeof(*record));
}

static void evidence_set_clear(CopperEvidenceSet *set) {
    if (set == NULL) return;
    for (size_t i = 0; i < set->count; ++i) evidence_record_clear(&set->items[i]);
    free(set->items);
    memset(set, 0, sizeof(*set));
}

static bool evidence_set_reserve(CopperEvidenceSet *set, size_t needed) {
    size_t capacity;
    CopperEvidenceRecord *items;
    if (needed <= set->capacity) return true;
    if (needed > DESIGN_STATE_MAX_EVIDENCE) return false;
    capacity = set->capacity == 0u ? 8u : set->capacity;
    while (capacity < needed) {
        if (capacity > DESIGN_STATE_MAX_EVIDENCE / 2u) {
            capacity = DESIGN_STATE_MAX_EVIDENCE;
            break;
        }
        capacity *= 2u;
    }
    if (capacity < needed || capacity > SIZE_MAX / sizeof(*items)) return false;
    items = (CopperEvidenceRecord *)realloc(set->items, capacity * sizeof(*items));
    if (items == NULL) return false;
    set->items = items; set->capacity = capacity;
    return true;
}

static ptrdiff_t evidence_find_index(const CopperEvidenceSet *set, const char *key) {
    if (set == NULL || key == NULL) return -1;
    for (size_t i = 0; i < set->count; ++i)
        if (strcmp(set->items[i].key, key) == 0) return (ptrdiff_t)i;
    return -1;
}

static bool evidence_record_clone(const CopperEvidenceRecord *source,
                                 CopperEvidenceRecord *out) {
    memset(out, 0, sizeof(*out));
    out->key = copy_string(source->key);
    out->subject = copy_string(source->subject);
    out->metric = copy_string(source->metric);
    out->message = copy_string(source->message);
    out->unit = copy_string(source->unit);
    out->source_artifact_key = copy_string(source->source_artifact_key);
    if ((source->key && !out->key) || (source->subject && !out->subject) ||
        (source->metric && !out->metric) || (source->message && !out->message) ||
        (source->unit && !out->unit) ||
        (source->source_artifact_key && !out->source_artifact_key)) goto fail;
    out->category = source->category; out->severity = source->severity;
    out->verdict = source->verdict; out->has_actual = source->has_actual;
    out->actual = source->actual; out->has_lower_bound = source->has_lower_bound;
    out->lower_bound = source->lower_bound; out->has_upper_bound = source->has_upper_bound;
    out->upper_bound = source->upper_bound; out->has_tolerance = source->has_tolerance;
    out->tolerance = source->tolerance; out->produced_revision = source->produced_revision;
    return true;
fail:
    evidence_record_clear(out);
    return false;
}

static bool evidence_set_clone(const CopperEvidenceSet *source, CopperEvidenceSet *out) {
    memset(out, 0, sizeof(*out));
    if (source->count == 0u) return true;
    if (!evidence_set_reserve(out, source->count)) return false;
    for (size_t i = 0; i < source->count; ++i) {
        if (!evidence_record_clone(&source->items[i], &out->items[i])) {
            out->count = i; evidence_set_clear(out); return false;
        }
        ++out->count;
    }
    return true;
}

typedef struct CopperDesignAuxBackup {
    CopperPipelineStageRecord stages[COPPER_STAGE_COUNT];
    CopperEvidenceSet evidence;
} CopperDesignAuxBackup;

static bool aux_backup_create(const CopperPipelineStageRecord *stages,
                              const CopperEvidenceSet *evidence,
                              CopperDesignAuxBackup *backup) {
    memset(backup, 0, sizeof(*backup));
    if (!pipeline_stages_clone(stages, backup->stages) ||
        !evidence_set_clone(evidence, &backup->evidence)) {
        pipeline_stages_clear(backup->stages);
        evidence_set_clear(&backup->evidence);
        return false;
    }
    return true;
}

static void aux_backup_restore(CopperPipelineStageRecord *stages,
                               CopperEvidenceSet *evidence,
                               CopperDesignAuxBackup *backup) {
    pipeline_stages_clear(stages);
    memcpy(stages, backup->stages, sizeof(backup->stages));
    memset(backup->stages, 0, sizeof(backup->stages));
    evidence_set_clear(evidence);
    *evidence = backup->evidence;
    memset(&backup->evidence, 0, sizeof(backup->evidence));
}

static void aux_backup_clear(CopperDesignAuxBackup *backup) {
    pipeline_stages_clear(backup->stages);
    evidence_set_clear(&backup->evidence);
}

static void event_record_clear(CopperDesignEventRecord *record) {
    if (record == NULL) return;
    free(record->action); free(record->actor); free(record->target);
    free(record->message); free(record->before_value); free(record->after_value);
    memset(record, 0, sizeof(*record));
}

static void event_array_clear(CopperDesignStateImpl *impl) {
    for (size_t i = 0; i < impl->event_count; ++i) event_record_clear(&impl->events[i]);
    free(impl->events); impl->events = NULL; impl->event_count = 0u; impl->event_capacity = 0u;
}

static bool event_array_reserve(CopperDesignStateImpl *impl, size_t needed) {
    size_t capacity;
    CopperDesignEventRecord *items;
    if (needed <= impl->event_capacity) return true;
    if (needed > DESIGN_STATE_MAX_EVENTS) return false;
    capacity = impl->event_capacity == 0u ? 16u : impl->event_capacity;
    while (capacity < needed) {
        if (capacity > DESIGN_STATE_MAX_EVENTS / 2u) {
            capacity = DESIGN_STATE_MAX_EVENTS; break;
        }
        capacity *= 2u;
    }
    if (capacity < needed || capacity > SIZE_MAX / sizeof(*items)) return false;
    items = (CopperDesignEventRecord *)realloc(impl->events, capacity * sizeof(*items));
    if (items == NULL) return false;
    impl->events = items; impl->event_capacity = capacity;
    return true;
}

static bool valid_text(const char *value) {
    return value == NULL || strlen(value) <= DESIGN_STATE_MAX_TEXT;
}

static bool artifact_dependencies_equal(const CopperArtifactRecord *artifact,
                                        const CopperArtifactSpec *spec) {
    if (artifact->dependency_count != spec->dependency_count) return false;
    for (size_t i = 0; i < spec->dependency_count; ++i) {
        bool found = false;
        for (size_t j = 0; j < artifact->dependency_count; ++j) {
            if (strcmp(spec->dependencies[i], artifact->dependencies[j]) == 0) {
                found = true;
                break;
            }
        }
        if (!found) return false;
    }
    return true;
}

static bool dependency_reaches(const CopperArtifactSet *set,
                               const char *start_key, const char *target_key) {
    size_t *stack = NULL;
    bool *visited = NULL;
    size_t top = 0u;
    bool found = false;
    ptrdiff_t start = artifact_find_index(set, start_key);
    if (start < 0) return false;
    if (set->count == 0u || set->count > SIZE_MAX / sizeof(size_t)) return false;
    stack = (size_t *)malloc(set->count * sizeof(size_t));
    visited = (bool *)calloc(set->count, sizeof(bool));
    if (stack == NULL || visited == NULL) {
        /* Fail closed: do not accept a dependency edge we could not inspect. */
        found = true;
        goto done;
    }
    stack[top++] = (size_t)start;
    visited[(size_t)start] = true;
    while (top != 0u) {
        size_t index = stack[--top];
        const CopperArtifactRecord *record = &set->items[index];
        if (strcmp(record->key, target_key) == 0) {
            found = true;
            break;
        }
        for (size_t d = 0; d < record->dependency_count; ++d) {
            ptrdiff_t next = artifact_find_index(set, record->dependencies[d]);
            if (next >= 0 && !visited[(size_t)next]) {
                visited[(size_t)next] = true;
                stack[top++] = (size_t)next;
            }
        }
    }
done:
    free(stack);
    free(visited);
    return found;
}

static bool invalidate_dependents(CopperArtifactSet *set,
                                   const char *changed_key,
                                   bool include_self) {
    bool changed = true;
    bool *invalid = NULL;
    if (set->count == 0u) return true;
    invalid = (bool *)calloc(set->count, sizeof(bool));
    if (invalid == NULL) return false;
    ptrdiff_t source_index = artifact_find_index(set, changed_key);
    if (source_index >= 0) invalid[(size_t)source_index] = true;
    while (changed) {
        changed = false;
        for (size_t i = 0; i < set->count; ++i) {
            if (invalid[i]) continue;
            for (size_t d = 0; d < set->items[i].dependency_count; ++d) {
                ptrdiff_t dep = artifact_find_index(set, set->items[i].dependencies[d]);
                if (dep >= 0 && invalid[(size_t)dep]) {
                    invalid[i] = true;
                    changed = true;
                    break;
                }
            }
        }
    }
    for (size_t i = 0; i < set->count; ++i) {
        if (!invalid[i]) continue;
        if (include_self || (ptrdiff_t)i != source_index)
            set->items[i].status = COPPER_ARTIFACT_STALE;
    }
    free(invalid);
    return true;
}

static bool string_builder_reserve(StringBuilder *builder, size_t additional) {
    size_t needed;
    size_t capacity;
    char *data;
    if (builder->failed) return false;
    if (additional > SIZE_MAX - builder->length - 1u) {
        builder->failed = true;
        return false;
    }
    needed = builder->length + additional + 1u;
    if (needed <= builder->capacity) return true;
    capacity = builder->capacity == 0u ? 1024u : builder->capacity;
    while (capacity < needed) {
        if (capacity > SIZE_MAX / 2u) {
            capacity = needed;
            break;
        }
        capacity *= 2u;
    }
    data = (char *)realloc(builder->data, capacity);
    if (data == NULL) {
        builder->failed = true;
        return false;
    }
    builder->data = data;
    builder->capacity = capacity;
    return true;
}

static void string_builder_append_n(StringBuilder *builder,
                                    const char *text, size_t length) {
    if (text == NULL || !string_builder_reserve(builder, length)) return;
    memcpy(builder->data + builder->length, text, length);
    builder->length += length;
    builder->data[builder->length] = '\0';
}

static void string_builder_append(StringBuilder *builder, const char *text) {
    if (text != NULL) string_builder_append_n(builder, text, strlen(text));
}

static void string_builder_printf(StringBuilder *builder,
                                  const char *format, ...) {
    va_list args;
    va_list copy;
    int needed;
    if (builder->failed) return;
    va_start(args, format);
    va_copy(copy, args);
    needed = vsnprintf(NULL, 0, format, copy);
    va_end(copy);
    if (needed < 0 || !string_builder_reserve(builder, (size_t)needed)) {
        builder->failed = true;
        va_end(args);
        return;
    }
    (void)vsnprintf(builder->data + builder->length,
                    builder->capacity - builder->length, format, args);
    builder->length += (size_t)needed;
    va_end(args);
}

static void string_builder_json_string(StringBuilder *builder,
                                       const char *text) {
    const unsigned char *p = (const unsigned char *)text;
    string_builder_append(builder, "\"");
    if (p != NULL) {
        while (*p != 0u) {
            char escaped[7];
            switch (*p) {
                case '"': string_builder_append(builder, "\\\""); break;
                case '\\': string_builder_append(builder, "\\\\"); break;
                case '\b': string_builder_append(builder, "\\b"); break;
                case '\f': string_builder_append(builder, "\\f"); break;
                case '\n': string_builder_append(builder, "\\n"); break;
                case '\r': string_builder_append(builder, "\\r"); break;
                case '\t': string_builder_append(builder, "\\t"); break;
                default:
                    if (*p < 0x20u) {
                        (void)snprintf(escaped, sizeof(escaped), "\\u%04x", *p);
                        string_builder_append(builder, escaped);
                    } else {
                        string_builder_append_n(builder, (const char *)p, 1u);
                    }
                    break;
            }
            ++p;
        }
    }
    string_builder_append(builder, "\"");
}

static void serialize_artifact_set(StringBuilder *builder,
                                   const CopperArtifactSet *set) {
    string_builder_append(builder, "[");
    for (size_t i = 0; i < set->count; ++i) {
        const CopperArtifactRecord *a = &set->items[i];
        if (i != 0u) string_builder_append(builder, ",");
        string_builder_append(builder, "{\"key\":");
        string_builder_json_string(builder, a->key);
        string_builder_append(builder, ",\"type\":");
        string_builder_json_string(builder, copper_artifact_type_name(a->type));
        string_builder_append(builder, ",\"path\":");
        if (a->path != NULL) string_builder_json_string(builder, a->path);
        else string_builder_append(builder, "null");
        string_builder_append(builder, ",\"sha256\":");
        if (a->has_sha256) string_builder_json_string(builder, a->sha256);
        else string_builder_append(builder, "null");
        string_builder_append(builder, ",\"status\":");
        string_builder_json_string(builder, copper_artifact_status_name(a->status));
        string_builder_append(builder, ",\"file_state\":");
        string_builder_json_string(builder, copper_artifact_file_state_name(a->file_state));
        string_builder_printf(builder, ",\"produced_revision\":%" PRIu64,
                              a->produced_revision);
        string_builder_append(builder, ",\"dependencies\":[");
        for (size_t d = 0; d < a->dependency_count; ++d) {
            if (d != 0u) string_builder_append(builder, ",");
            string_builder_json_string(builder, a->dependencies[d]);
        }
        string_builder_append(builder, "]}");
    }
    string_builder_append(builder, "]");
}

static void serialize_pipeline_stages(StringBuilder *builder,
    const CopperPipelineStageRecord records[COPPER_STAGE_COUNT]) {
    string_builder_append(builder, "[");
    for (size_t i = 0; i < COPPER_STAGE_COUNT; ++i) {
        const CopperPipelineStageRecord *r = &records[i];
        if (i != 0u) string_builder_append(builder, ",");
        string_builder_append(builder, "{\"stage\":");
        string_builder_json_string(builder, copper_pipeline_stage_name((CopperPipelineStage)i));
        string_builder_append(builder, ",\"status\":");
        string_builder_json_string(builder, copper_pipeline_status_name(r->status));
        string_builder_append(builder, ",\"summary\":");
        if (r->summary) string_builder_json_string(builder, r->summary);
        else string_builder_append(builder, "null");
        string_builder_printf(builder, ",\"produced_revision\":%" PRIu64
                              ",\"inputs\":[", r->produced_revision);
        for (size_t j = 0; j < r->input_artifact_count; ++j) {
            if (j != 0u) string_builder_append(builder, ",");
            string_builder_json_string(builder, r->input_artifact_keys[j]);
        }
        string_builder_append(builder, "]}");
    }
    string_builder_append(builder, "]");
}

static void serialize_evidence_set(StringBuilder *builder, const CopperEvidenceSet *set) {
    string_builder_append(builder, "[");
    for (size_t i = 0; i < set->count; ++i) {
        const CopperEvidenceRecord *r = &set->items[i];
        if (i != 0u) string_builder_append(builder, ",");
        string_builder_append(builder, "{\"key\":"); string_builder_json_string(builder, r->key);
        string_builder_append(builder, ",\"category\":");
        string_builder_json_string(builder, copper_evidence_category_name(r->category));
        string_builder_append(builder, ",\"severity\":");
        string_builder_json_string(builder, copper_evidence_severity_name(r->severity));
        string_builder_append(builder, ",\"verdict\":");
        string_builder_json_string(builder, copper_evidence_verdict_name(r->verdict));
#define APPEND_OPTIONAL_JSON_STRING(field_name, field_value) \
        string_builder_append(builder, ",\"" field_name "\":"); \
        if (field_value) string_builder_json_string(builder, field_value); \
        else string_builder_append(builder, "null")
        APPEND_OPTIONAL_JSON_STRING("subject", r->subject);
        APPEND_OPTIONAL_JSON_STRING("metric", r->metric);
        APPEND_OPTIONAL_JSON_STRING("message", r->message);
        APPEND_OPTIONAL_JSON_STRING("unit", r->unit);
        APPEND_OPTIONAL_JSON_STRING("source_artifact_key", r->source_artifact_key);
#undef APPEND_OPTIONAL_JSON_STRING
        string_builder_printf(builder,
            ",\"has_actual\":%s,\"actual\":%.17g"
            ",\"has_lower_bound\":%s,\"lower_bound\":%.17g"
            ",\"has_upper_bound\":%s,\"upper_bound\":%.17g"
            ",\"has_tolerance\":%s,\"tolerance\":%.17g"
            ",\"produced_revision\":%" PRIu64 "}",
            r->has_actual ? "true" : "false", r->actual,
            r->has_lower_bound ? "true" : "false", r->lower_bound,
            r->has_upper_bound ? "true" : "false", r->upper_bound,
            r->has_tolerance ? "true" : "false", r->tolerance,
            r->produced_revision);
    }
    string_builder_append(builder, "]");
}

static void serialize_events(StringBuilder *builder, const CopperDesignStateImpl *impl) {
    string_builder_append(builder, "[");
    for (size_t i = 0; i < impl->event_count; ++i) {
        const CopperDesignEventRecord *r = &impl->events[i];
        if (i != 0u) string_builder_append(builder, ",");
        string_builder_printf(builder, "{\"sequence\":%" PRIu64 ",\"timestamp_utc\":", r->sequence);
        string_builder_json_string(builder, r->timestamp_utc);
        string_builder_append(builder, ",\"action\":"); string_builder_json_string(builder, r->action);
        string_builder_append(builder, ",\"actor\":"); string_builder_json_string(builder, r->actor);
        string_builder_append(builder, ",\"target\":");
        if (r->target) string_builder_json_string(builder, r->target); else string_builder_append(builder, "null");
        string_builder_append(builder, ",\"message\":");
        if (r->message) string_builder_json_string(builder, r->message); else string_builder_append(builder, "null");
        string_builder_append(builder, ",\"before_value\":");
        if (r->before_value) string_builder_json_string(builder, r->before_value); else string_builder_append(builder, "null");
        string_builder_append(builder, ",\"after_value\":");
        if (r->after_value) string_builder_json_string(builder, r->after_value); else string_builder_append(builder, "null");
        string_builder_printf(builder, ",\"revision\":%" PRIu64 ",\"board_update\":%s}",
                              r->revision, r->board_update ? "true" : "false");
    }
    string_builder_append(builder, "]");
}

static char *serialize_state(const CopperDesignStateImpl *impl,
                             size_t *out_length) {
    StringBuilder builder = {0};
    string_builder_append(&builder, "{\n  \"schema\":\"");
    string_builder_append(&builder, DESIGN_STATE_SCHEMA);
    string_builder_append(&builder, "\",\n  \"schema_version\":");
    string_builder_printf(&builder, "%u", DESIGN_STATE_SCHEMA_VERSION);
    string_builder_append(&builder, ",\n  \"project_id\":");
    string_builder_json_string(&builder, impl->project_id);
    string_builder_append(&builder, ",\n  \"design_name\":");
    if (impl->design_name) string_builder_json_string(&builder, impl->design_name);
    else string_builder_append(&builder, "null");
    string_builder_printf(&builder,
        ",\n  \"next_revision\":%" PRIu64
        ",\n  \"committed_revision\":%" PRIu64
        ",\n  \"candidate_open\":%s"
        ",\n  \"candidate_revision\":%" PRIu64
        ",\n  \"candidate_parent_revision\":%" PRIu64,
        impl->next_revision, impl->committed_revision,
        impl->candidate_open ? "true" : "false",
        impl->candidate_open ? impl->candidate_revision : 0u,
        impl->candidate_open ? impl->candidate_parent_revision : 0u);
    string_builder_append(&builder, ",\n  \"committed_artifacts\":");
    serialize_artifact_set(&builder, &impl->committed);
    string_builder_append(&builder, ",\n  \"candidate_artifacts\":");
    serialize_artifact_set(&builder, &impl->candidate);
    string_builder_append(&builder, ",\n  \"committed_pipeline\":");
    serialize_pipeline_stages(&builder, impl->committed_stages);
    string_builder_append(&builder, ",\n  \"candidate_pipeline\":");
    serialize_pipeline_stages(&builder, impl->candidate_stages);
    string_builder_append(&builder, ",\n  \"committed_evidence\":");
    serialize_evidence_set(&builder, &impl->committed_evidence);
    string_builder_append(&builder, ",\n  \"candidate_evidence\":");
    serialize_evidence_set(&builder, &impl->candidate_evidence);
    string_builder_append(&builder, ",\n  \"events\":");
    serialize_events(&builder, impl);
    string_builder_printf(&builder, ",\n  \"next_event_sequence\":%" PRIu64 "\n}\n",
                          impl->next_event_sequence);
    if (builder.failed) { free(builder.data); return NULL; }
    if (out_length != NULL) *out_length = builder.length;
    return builder.data;
}

static bool json_string_dup(const CopperJsonDocument *doc, size_t token,
                            Arena *scratch, char **out, bool nullable) {
    const char *value = NULL;
    if (token == COPPER_JSON_NO_TOKEN) return false;
    if (doc->tokens[token].type == COPPER_JSON_NULL && nullable) {
        *out = NULL;
        return true;
    }
    if (doc->tokens[token].type != COPPER_JSON_STRING ||
        !copper_json_token_string(doc, token, scratch, &value)) return false;
    *out = copy_string(value);
    return *out != NULL;
}

static bool json_u64(const CopperJsonDocument *doc, size_t token,
                     uint64_t *out) {
    int64_t value;
    if (token == COPPER_JSON_NO_TOKEN ||
        !copper_json_token_i64(doc, token, &value) || value < 0) return false;
    *out = (uint64_t)value;
    return true;
}

static bool json_bool(const CopperJsonDocument *doc, size_t token,
                      bool *out) {
    if (token == COPPER_JSON_NO_TOKEN) return false;
    if (doc->tokens[token].type == COPPER_JSON_TRUE) { *out = true; return true; }
    if (doc->tokens[token].type == COPPER_JSON_FALSE) { *out = false; return true; }
    return false;
}

static bool json_double(const CopperJsonDocument *doc, size_t token, double *out) {
    char buffer[128];
    size_t length;
    char *end = NULL;
    double value;
    if (token == COPPER_JSON_NO_TOKEN || doc->tokens[token].type != COPPER_JSON_NUMBER)
        return false;
    length = doc->tokens[token].end - doc->tokens[token].start;
    if (length == 0u || length >= sizeof(buffer)) return false;
    memcpy(buffer, doc->source + doc->tokens[token].start, length);
    buffer[length] = '\0';
    errno = 0;
    value = strtod(buffer, &end);
    if (errno == ERANGE || end == buffer || *end != '\0' || !isfinite(value)) return false;
    *out = value;
    return true;
}

static bool parse_pipeline_stages(const CopperJsonDocument *doc, size_t array,
                                  Arena *scratch,
                                  CopperPipelineStageRecord out[COPPER_STAGE_COUNT]) {
    if (array == COPPER_JSON_NO_TOKEN || doc->tokens[array].type != COPPER_JSON_ARRAY ||
        doc->tokens[array].child_count != COPPER_STAGE_COUNT) return false;
    for (size_t i = 0; i < COPPER_STAGE_COUNT; ++i) {
        size_t object = copper_json_array_at(doc, array, i);
        size_t token;
        char *stage_name = NULL, *status_name = NULL;
        if (object == COPPER_JSON_NO_TOKEN || doc->tokens[object].type != COPPER_JSON_OBJECT)
            goto fail;
        token = copper_json_object_get(doc, object, "stage");
        if (!json_string_dup(doc, token, scratch, &stage_name, false) ||
            strcmp(stage_name, copper_pipeline_stage_name((CopperPipelineStage)i)) != 0)
            goto fail;
        token = copper_json_object_get(doc, object, "status");
        if (!json_string_dup(doc, token, scratch, &status_name, false) ||
            !parse_pipeline_status(status_name, &out[i].status)) goto fail;
        token = copper_json_object_get(doc, object, "summary");
        if (!json_string_dup(doc, token, scratch, &out[i].summary, true)) goto fail;
        token = copper_json_object_get(doc, object, "produced_revision");
        if (!json_u64(doc, token, &out[i].produced_revision)) goto fail;
        token = copper_json_object_get(doc, object, "inputs");
        if (token == COPPER_JSON_NO_TOKEN || doc->tokens[token].type != COPPER_JSON_ARRAY)
            goto fail;
        out[i].input_artifact_count = doc->tokens[token].child_count;
        if (out[i].input_artifact_count > DESIGN_STATE_MAX_ARTIFACTS) goto fail;
        if (out[i].input_artifact_count != 0u) {
            out[i].input_artifact_keys = (char **)calloc(out[i].input_artifact_count, sizeof(char *));
            if (out[i].input_artifact_keys == NULL) goto fail;
            for (size_t j = 0; j < out[i].input_artifact_count; ++j) {
                size_t input_token = copper_json_array_at(doc, token, j);
                if (!json_string_dup(doc, input_token, scratch,
                                     &out[i].input_artifact_keys[j], false) ||
                    !valid_key(out[i].input_artifact_keys[j])) goto fail;
            }
        }
        free(stage_name); free(status_name);
        continue;
fail:
        free(stage_name); free(status_name);
        return false;
    }
    return true;
}

static bool parse_evidence_set(const CopperJsonDocument *doc, size_t array,
                               Arena *scratch, CopperEvidenceSet *out) {
    if (array == COPPER_JSON_NO_TOKEN || doc->tokens[array].type != COPPER_JSON_ARRAY ||
        doc->tokens[array].child_count > DESIGN_STATE_MAX_EVIDENCE ||
        !evidence_set_reserve(out, doc->tokens[array].child_count)) return false;
    for (size_t i = 0; i < doc->tokens[array].child_count; ++i) {
        size_t object = copper_json_array_at(doc, array, i), token;
        CopperEvidenceRecord r;
        char *category = NULL, *severity = NULL, *verdict = NULL;
        memset(&r, 0, sizeof(r));
        if (object == COPPER_JSON_NO_TOKEN || doc->tokens[object].type != COPPER_JSON_OBJECT)
            goto fail;
#define PARSE_EVIDENCE_STRING(field, nullable) \
        token = copper_json_object_get(doc, object, #field); \
        if (!json_string_dup(doc, token, scratch, &r.field, nullable)) goto fail
        PARSE_EVIDENCE_STRING(key, false);
        if (!valid_key(r.key) || evidence_find_index(out, r.key) >= 0) goto fail;
        token = copper_json_object_get(doc, object, "category");
        if (!json_string_dup(doc, token, scratch, &category, false) ||
            !parse_evidence_category(category, &r.category)) goto fail;
        token = copper_json_object_get(doc, object, "severity");
        if (!json_string_dup(doc, token, scratch, &severity, false) ||
            !parse_evidence_severity(severity, &r.severity)) goto fail;
        token = copper_json_object_get(doc, object, "verdict");
        if (!json_string_dup(doc, token, scratch, &verdict, false) ||
            !parse_evidence_verdict(verdict, &r.verdict)) goto fail;
        PARSE_EVIDENCE_STRING(subject, true);
        PARSE_EVIDENCE_STRING(metric, true);
        PARSE_EVIDENCE_STRING(message, true);
        PARSE_EVIDENCE_STRING(unit, true);
        PARSE_EVIDENCE_STRING(source_artifact_key, true);
#undef PARSE_EVIDENCE_STRING
#define PARSE_EVIDENCE_BOOL(field) \
        token = copper_json_object_get(doc, object, #field); \
        if (!json_bool(doc, token, &r.field)) goto fail
        PARSE_EVIDENCE_BOOL(has_actual);
        PARSE_EVIDENCE_BOOL(has_lower_bound);
        PARSE_EVIDENCE_BOOL(has_upper_bound);
        PARSE_EVIDENCE_BOOL(has_tolerance);
#undef PARSE_EVIDENCE_BOOL
#define PARSE_EVIDENCE_DOUBLE(field) \
        token = copper_json_object_get(doc, object, #field); \
        if (!json_double(doc, token, &r.field)) goto fail
        PARSE_EVIDENCE_DOUBLE(actual);
        PARSE_EVIDENCE_DOUBLE(lower_bound);
        PARSE_EVIDENCE_DOUBLE(upper_bound);
        PARSE_EVIDENCE_DOUBLE(tolerance);
#undef PARSE_EVIDENCE_DOUBLE
        if (r.has_tolerance && r.tolerance < 0.0) goto fail;
        token = copper_json_object_get(doc, object, "produced_revision");
        if (!json_u64(doc, token, &r.produced_revision)) goto fail;
        if (!evidence_set_reserve(out, out->count + 1u)) goto fail;
        out->items[out->count++] = r;
        free(category); free(severity); free(verdict);
        continue;
fail:
        evidence_record_clear(&r);
        free(category); free(severity); free(verdict);
        return false;
    }
    return true;
}

static bool parse_events(const CopperJsonDocument *doc, size_t array, Arena *scratch,
                         CopperDesignStateImpl *impl) {
    if (array == COPPER_JSON_NO_TOKEN || doc->tokens[array].type != COPPER_JSON_ARRAY ||
        doc->tokens[array].child_count > DESIGN_STATE_MAX_EVENTS ||
        !event_array_reserve(impl, doc->tokens[array].child_count)) return false;
    for (size_t i = 0; i < doc->tokens[array].child_count; ++i) {
        size_t object = copper_json_array_at(doc, array, i), token;
        CopperDesignEventRecord r;
        memset(&r, 0, sizeof(r));
        if (object == COPPER_JSON_NO_TOKEN || doc->tokens[object].type != COPPER_JSON_OBJECT)
            goto fail;
        token = copper_json_object_get(doc, object, "sequence");
        if (!json_u64(doc, token, &r.sequence) || r.sequence == 0u) goto fail;
        char *timestamp = NULL;
        if (!json_string_dup(doc, copper_json_object_get(doc, object, "timestamp_utc"),
                             scratch, &timestamp, false) ||
            strlen(timestamp) >= sizeof(r.timestamp_utc)) { free(timestamp); goto fail; }
        memcpy(r.timestamp_utc, timestamp, strlen(timestamp) + 1u); free(timestamp);
#define PARSE_EVENT_STRING(field, nullable) \
        token = copper_json_object_get(doc, object, #field); \
        if (!json_string_dup(doc, token, scratch, &r.field, nullable)) goto fail
        PARSE_EVENT_STRING(action, false);
        PARSE_EVENT_STRING(actor, false);
        PARSE_EVENT_STRING(target, true);
        PARSE_EVENT_STRING(message, true);
        PARSE_EVENT_STRING(before_value, true);
        PARSE_EVENT_STRING(after_value, true);
#undef PARSE_EVENT_STRING
        token = copper_json_object_get(doc, object, "revision");
        if (!json_u64(doc, token, &r.revision)) goto fail;
        token = copper_json_object_get(doc, object, "board_update");
        if (!json_bool(doc, token, &r.board_update)) goto fail;
        if (i != 0u && r.sequence <= impl->events[i - 1u].sequence) goto fail;
        impl->events[impl->event_count++] = r;
        continue;
fail:
        event_record_clear(&r);
        return false;
    }
    return true;
}

static bool parse_artifact_set(const CopperJsonDocument *doc, size_t array,
                               Arena *scratch, CopperArtifactSet *out) {
    size_t count;
    if (array == COPPER_JSON_NO_TOKEN ||
        doc->tokens[array].type != COPPER_JSON_ARRAY) return false;
    count = doc->tokens[array].child_count;
    if (count > DESIGN_STATE_MAX_ARTIFACTS || !artifact_set_reserve(out, count))
        return false;
    for (size_t i = 0; i < count; ++i) {
        size_t object = copper_json_array_at(doc, array, i);
        size_t token;
        CopperArtifactRecord a;
        char *type_name = NULL, *status_name = NULL, *file_state_name = NULL;
        char *hash = NULL;
        memset(&a, 0, sizeof(a));
        if (object == COPPER_JSON_NO_TOKEN ||
            doc->tokens[object].type != COPPER_JSON_OBJECT) goto fail;
        token = copper_json_object_get(doc, object, "key");
        if (!json_string_dup(doc, token, scratch, &a.key, false) ||
            !valid_key(a.key)) goto fail;
        if (artifact_find_index(out, a.key) >= 0) goto fail;
        token = copper_json_object_get(doc, object, "type");
        if (!json_string_dup(doc, token, scratch, &type_name, false) ||
            !parse_type(type_name, &a.type)) goto fail;
        token = copper_json_object_get(doc, object, "path");
        if (!json_string_dup(doc, token, scratch, &a.path, true)) goto fail;
        token = copper_json_object_get(doc, object, "sha256");
        if (!json_string_dup(doc, token, scratch, &hash, true)) goto fail;
        if (hash != NULL) {
            if (strlen(hash) != 64u) goto fail;
            memcpy(a.sha256, hash, 65u);
            a.has_sha256 = true;
        }
        token = copper_json_object_get(doc, object, "status");
        if (!json_string_dup(doc, token, scratch, &status_name, false) ||
            !parse_status(status_name, &a.status)) goto fail;
        token = copper_json_object_get(doc, object, "file_state");
        if (!json_string_dup(doc, token, scratch, &file_state_name, false) ||
            !parse_file_state(file_state_name, &a.file_state)) goto fail;
        token = copper_json_object_get(doc, object, "produced_revision");
        if (!json_u64(doc, token, &a.produced_revision)) goto fail;
        token = copper_json_object_get(doc, object, "dependencies");
        if (token == COPPER_JSON_NO_TOKEN ||
            doc->tokens[token].type != COPPER_JSON_ARRAY) goto fail;
        a.dependency_count = doc->tokens[token].child_count;
        if (a.dependency_count != 0u) {
            if (a.dependency_count > DESIGN_STATE_MAX_ARTIFACTS ||
                a.dependency_count > SIZE_MAX / sizeof(char *)) goto fail;
            a.dependencies = (char **)calloc(a.dependency_count, sizeof(char *));
            if (a.dependencies == NULL) goto fail;
            for (size_t d = 0; d < a.dependency_count; ++d) {
                size_t dep_token = copper_json_array_at(doc, token, d);
                if (!json_string_dup(doc, dep_token, scratch,
                                     &a.dependencies[d], false) ||
                    !valid_key(a.dependencies[d])) goto fail;
                for (size_t prior = 0; prior < d; ++prior)
                    if (strcmp(a.dependencies[d], a.dependencies[prior]) == 0)
                        goto fail;
            }
        }
        if ((a.path == NULL && (a.has_sha256 ||
                               a.file_state != COPPER_ARTIFACT_FILE_NOT_TRACKED)) ||
            (a.path != NULL && !a.has_sha256)) goto fail;
        if (a.path != NULL && a.file_state == COPPER_ARTIFACT_FILE_NOT_TRACKED)
            goto fail;
        if (!artifact_set_reserve(out, out->count + 1u)) goto fail;
        out->items[out->count++] = a;
        free(type_name); free(status_name); free(file_state_name); free(hash);
        continue;
fail:
        artifact_clear(&a);
        free(type_name); free(status_name); free(file_state_name); free(hash);
        return false;
    }
    for (size_t i = 0; i < out->count; ++i) {
        const CopperArtifactRecord *a = &out->items[i];
        for (size_t d = 0; d < a->dependency_count; ++d) {
            if (artifact_find_index(out, a->dependencies[d]) < 0 ||
                strcmp(a->key, a->dependencies[d]) == 0 ||
                dependency_reaches(out, a->dependencies[d], a->key)) return false;
        }
    }
    return true;
}

static bool parse_state(CopperDesignStateImpl *impl,
                        const unsigned char *data, size_t length,
                        bool *out_version_mismatch) {
    Arena scratch;
    CopperJsonDocument doc;
    CopperJsonError json_error;
    CopperJsonStatus json_status;
    size_t token;
    char *schema = NULL;
    char *project_id = NULL;
    uint64_t schema_version;
    bool candidate_open;
    if (out_version_mismatch != NULL) *out_version_mismatch = false;
    arena_init(&scratch, 4096u);
    memset(&doc, 0, sizeof(doc));
    memset(&json_error, 0, sizeof(json_error));
    json_status = copper_json_parse(&scratch, (const char *)data, length,
                                    &doc, &json_error);
    if (json_status != COPPER_JSON_OK || doc.tokens[doc.root].type != COPPER_JSON_OBJECT)
        goto fail;
    token = copper_json_object_get(&doc, doc.root, "schema");
    if (!json_string_dup(&doc, token, &scratch, &schema, false) ||
        strcmp(schema, DESIGN_STATE_SCHEMA) != 0) goto fail;
    token = copper_json_object_get(&doc, doc.root, "schema_version");
    if (!json_u64(&doc, token, &schema_version)) goto fail;
    if (schema_version != 1u && schema_version != DESIGN_STATE_SCHEMA_VERSION) {
        if (out_version_mismatch != NULL) *out_version_mismatch = true;
        free(schema);
        arena_destroy(&scratch);
        return false;
    }
    token = copper_json_object_get(&doc, doc.root, "project_id");
    if (!json_string_dup(&doc, token, &scratch, &project_id, false) ||
        strlen(project_id) != 32u) goto fail;
    for (size_t i = 0; i < 32u; ++i) {
        char c = project_id[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) goto fail;
    }
    memcpy(impl->project_id, project_id, 33u);
    impl->next_event_sequence = 1u;
    if (schema_version >= 2u) {
        token = copper_json_object_get(&doc, doc.root, "design_name");
        if (!json_string_dup(&doc, token, &scratch, &impl->design_name, true)) goto fail;
    }
    token = copper_json_object_get(&doc, doc.root, "next_revision");
    if (!json_u64(&doc, token, &impl->next_revision)) goto fail;
    token = copper_json_object_get(&doc, doc.root, "committed_revision");
    if (!json_u64(&doc, token, &impl->committed_revision)) goto fail;
    token = copper_json_object_get(&doc, doc.root, "candidate_open");
    if (!json_bool(&doc, token, &candidate_open)) goto fail;
    impl->candidate_open = candidate_open;
    token = copper_json_object_get(&doc, doc.root, "candidate_revision");
    if (!json_u64(&doc, token, &impl->candidate_revision)) goto fail;
    token = copper_json_object_get(&doc, doc.root, "candidate_parent_revision");
    if (!json_u64(&doc, token, &impl->candidate_parent_revision)) goto fail;
    token = copper_json_object_get(&doc, doc.root, "committed_artifacts");
    if (!parse_artifact_set(&doc, token, &scratch, &impl->committed)) goto fail;
    token = copper_json_object_get(&doc, doc.root, "candidate_artifacts");
    if (!parse_artifact_set(&doc, token, &scratch, &impl->candidate)) goto fail;
    if (schema_version >= 2u) {
        token = copper_json_object_get(&doc, doc.root, "committed_pipeline");
        if (!parse_pipeline_stages(&doc, token, &scratch, impl->committed_stages)) goto fail;
        token = copper_json_object_get(&doc, doc.root, "candidate_pipeline");
        if (!parse_pipeline_stages(&doc, token, &scratch, impl->candidate_stages)) goto fail;
        token = copper_json_object_get(&doc, doc.root, "committed_evidence");
        if (!parse_evidence_set(&doc, token, &scratch, &impl->committed_evidence)) goto fail;
        token = copper_json_object_get(&doc, doc.root, "candidate_evidence");
        if (!parse_evidence_set(&doc, token, &scratch, &impl->candidate_evidence)) goto fail;
        token = copper_json_object_get(&doc, doc.root, "events");
        if (!parse_events(&doc, token, &scratch, impl)) goto fail;
        token = copper_json_object_get(&doc, doc.root, "next_event_sequence");
        if (!json_u64(&doc, token, &impl->next_event_sequence) ||
            impl->next_event_sequence == 0u) goto fail;
        if (impl->event_count != 0u &&
            impl->next_event_sequence <= impl->events[impl->event_count - 1u].sequence) goto fail;
        for (size_t i = 0; i < COPPER_STAGE_COUNT; ++i) {
            for (size_t j = 0; j < impl->committed_stages[i].input_artifact_count; ++j)
                if (artifact_find_index(&impl->committed,
                    impl->committed_stages[i].input_artifact_keys[j]) < 0) goto fail;
            for (size_t j = 0; j < impl->candidate_stages[i].input_artifact_count; ++j)
                if (artifact_find_index(&impl->candidate,
                    impl->candidate_stages[i].input_artifact_keys[j]) < 0) goto fail;
        }
        for (size_t i = 0; i < impl->committed_evidence.count; ++i) {
            const char *key = impl->committed_evidence.items[i].source_artifact_key;
            if (key != NULL && artifact_find_index(&impl->committed, key) < 0) goto fail;
        }
        for (size_t i = 0; i < impl->candidate_evidence.count; ++i) {
            const char *key = impl->candidate_evidence.items[i].source_artifact_key;
            if (key != NULL && artifact_find_index(&impl->candidate, key) < 0) goto fail;
        }
    }
    if (impl->next_revision == 0u ||
        impl->next_revision <= impl->committed_revision ||
        (impl->candidate_open &&
         (impl->candidate_revision == 0u ||
          impl->candidate_revision >= impl->next_revision ||
          impl->candidate_parent_revision != impl->committed_revision)) ||
        (!impl->candidate_open &&
         (impl->candidate_revision != 0u ||
          impl->candidate_parent_revision != 0u || impl->candidate.count != 0u)))
        goto fail;
    free(schema); free(project_id);
    arena_destroy(&scratch);
    return true;
fail:
    free(schema); free(project_id);
    arena_destroy(&scratch);
    return false;
}

static void generate_project_id(CopperDesignStateImpl *impl) {
    char seed[FS_PATH_MAX + 128];
    unsigned char digest[FS_SHA256_SIZE];
    char hex[FS_SHA256_HEX_SIZE];
    int n = snprintf(seed, sizeof(seed), "%s|%lld|%lu|%p",
                     impl->project_root, (long long)time(NULL),
                     (unsigned long)clock(), (void *)impl);
    if (n < 0 || (size_t)n >= sizeof(seed)) {
        memcpy(seed, "copper-design-state", sizeof("copper-design-state"));
        n = (int)(sizeof("copper-design-state") - 1u);
    }
    fs_sha256_bytes(seed, (size_t)n, digest);
    fs_sha256_hex(digest, hex);
    memcpy(impl->project_id, hex, 32u);
    impl->project_id[32] = '\0';
}

static bool append_history(const CopperDesignStateImpl *impl,
                           const char *event, const char *detail) {
    void *old_data = NULL;
    size_t old_size = 0u;
    StringBuilder line = {0};
    FsStatus status;
    time_t now = time(NULL);
    string_builder_printf(&line, "unix_time=%lld event=%s committed=R%06" PRIu64,
                          (long long)now, event, impl->committed_revision);
    if (impl->candidate_open)
        string_builder_printf(&line, " candidate=R%06" PRIu64,
                              impl->candidate_revision);
    if (detail != NULL && detail[0] != '\0') {
        string_builder_append(&line, " detail=");
        for (const unsigned char *p = (const unsigned char *)detail; *p; ++p) {
            char c = (*p == '\n' || *p == '\r' || *p == '\t') ? ' ' : (char)*p;
            string_builder_append_n(&line, &c, 1u);
        }
    }
    string_builder_append(&line, "\n");
    if (line.failed) { free(line.data); return false; }
    status = fs_read_file(impl->history_path, &old_data, &old_size);
    if (status != FS_OK && status != FS_ERR_NOT_FOUND) {
        free(line.data);
        return false;
    }
    if (line.length > DESIGN_STATE_HISTORY_MAX_BYTES ||
        old_size > DESIGN_STATE_HISTORY_MAX_BYTES - line.length) {
        free(old_data); free(line.data);
        return false;
    }
    char *combined = (char *)malloc(old_size + line.length + 1u);
    if (combined == NULL) { free(old_data); free(line.data); return false; }
    if (old_size != 0u) memcpy(combined, old_data, old_size);
    memcpy(combined + old_size, line.data, line.length);
    combined[old_size + line.length] = '\0';
    status = fs_write_file_atomic_replace(impl->history_path, combined,
                                          old_size + line.length);
    free(old_data); free(line.data); free(combined);
    return status == FS_OK;
}

static CopperDesignStateStatus persist_state(CopperDesignStateImpl *impl,
                                              const char *event,
                                              const char *detail,
                                              CopperDesignStateError *error) {
    size_t length = 0u;
    char *json = serialize_state(impl, &length);
    FsStatus fs_status;
    if (json == NULL) {
        error_set(error, COPPER_DESIGN_STATE_ERR_MEMORY, FS_OK,
                  "Could not serialize design state.");
        return COPPER_DESIGN_STATE_ERR_MEMORY;
    }
    if (length > DESIGN_STATE_MAX_FILE_BYTES) {
        free(json);
        error_set(error, COPPER_DESIGN_STATE_ERR_RANGE, FS_OK,
                  "Design-state manifest exceeds the %u-byte safety limit.",
                  (unsigned)DESIGN_STATE_MAX_FILE_BYTES);
        return COPPER_DESIGN_STATE_ERR_RANGE;
    }
    fs_status = fs_write_file_atomic_replace(impl->state_path, json, length);
    free(json);
    if (fs_status != FS_OK) {
        error_set(error, COPPER_DESIGN_STATE_ERR_IO, fs_status,
                  "Could not persist design state: %s", fs_status_name(fs_status));
        return COPPER_DESIGN_STATE_ERR_IO;
    }
    /* The state manifest is authoritative. History is an auxiliary audit log. */
    (void)append_history(impl, event, detail);
    error_set(error, COPPER_DESIGN_STATE_OK, FS_OK, "OK");
    return COPPER_DESIGN_STATE_OK;
}

static CopperArtifactSet *select_set(CopperDesignStateImpl *impl,
                                     CopperDesignStateSnapshot snapshot) {
    if (snapshot == COPPER_DESIGN_STATE_COMMITTED) return &impl->committed;
    if (snapshot == COPPER_DESIGN_STATE_CANDIDATE && impl->candidate_open)
        return &impl->candidate;
    return NULL;
}

static const CopperArtifactSet *select_set_const(
    const CopperDesignStateImpl *impl, CopperDesignStateSnapshot snapshot) {
    if (snapshot == COPPER_DESIGN_STATE_COMMITTED) return &impl->committed;
    if (snapshot == COPPER_DESIGN_STATE_CANDIDATE && impl->candidate_open)
        return &impl->candidate;
    return NULL;
}

static CopperDesignStateStatus refresh_set(CopperArtifactSet *set,
                                           bool *out_changed,
                                           CopperDesignStateError *error) {
    bool *newly_invalid = NULL;
    if (out_changed != NULL) *out_changed = false;
    if (set->count == 0u) return COPPER_DESIGN_STATE_OK;
    newly_invalid = (bool *)calloc(set->count, sizeof(bool));
    if (newly_invalid == NULL) {
        error_set(error, COPPER_DESIGN_STATE_ERR_MEMORY, FS_OK,
                  "Could not allocate artifact refresh workspace.");
        return COPPER_DESIGN_STATE_ERR_MEMORY;
    }
    for (size_t i = 0; i < set->count; ++i) {
        CopperArtifactRecord *a = &set->items[i];
        char current_hash[COPPER_DESIGN_STATE_SHA256_HEX];
        FsStatus fs_status;
        CopperArtifactFileState next_state;
        if (a->path == NULL) continue;
        fs_status = fs_sha256_file_hex(a->path, current_hash);
        if (fs_status == FS_ERR_NOT_FOUND) next_state = COPPER_ARTIFACT_FILE_MISSING;
        else if (fs_status != FS_OK) {
            free(newly_invalid);
            error_set(error, COPPER_DESIGN_STATE_ERR_IO, fs_status,
                      "Could not inspect artifact '%s': %s", a->key,
                      fs_status_name(fs_status));
            return COPPER_DESIGN_STATE_ERR_IO;
        } else if (!a->has_sha256 || strcmp(current_hash, a->sha256) != 0) {
            next_state = COPPER_ARTIFACT_FILE_EXTERNAL_CHANGE;
        } else {
            next_state = COPPER_ARTIFACT_FILE_PRESENT;
        }
        if (next_state != a->file_state) {
            a->file_state = next_state;
            if (out_changed != NULL) *out_changed = true;
        }
        if (next_state == COPPER_ARTIFACT_FILE_MISSING ||
            next_state == COPPER_ARTIFACT_FILE_EXTERNAL_CHANGE) {
            if (a->status != COPPER_ARTIFACT_STALE) {
                a->status = COPPER_ARTIFACT_STALE;
                if (out_changed != NULL) *out_changed = true;
            }
            newly_invalid[i] = true;
        }
    }
    /* Propagate invalidation to all transitive downstream artifacts. */
    bool propagated = true;
    while (propagated) {
        propagated = false;
        for (size_t i = 0; i < set->count; ++i) {
            CopperArtifactRecord *a = &set->items[i];
            if (newly_invalid[i]) continue;
            for (size_t d = 0; d < a->dependency_count; ++d) {
                ptrdiff_t dep = artifact_find_index(set, a->dependencies[d]);
                if (dep >= 0 && newly_invalid[(size_t)dep]) {
                    newly_invalid[i] = true;
                    a->status = COPPER_ARTIFACT_STALE;
                    propagated = true;
                    if (out_changed != NULL) *out_changed = true;
                    break;
                }
            }
        }
    }
    free(newly_invalid);
    return COPPER_DESIGN_STATE_OK;
}

static bool artifact_set_has_stale_inputs(const CopperArtifactSet *set) {
    for (size_t i = 0; i < set->count; ++i) {
        const CopperArtifactRecord *a = &set->items[i];
        if (a->status == COPPER_ARTIFACT_STALE ||
            a->file_state == COPPER_ARTIFACT_FILE_MISSING ||
            a->file_state == COPPER_ARTIFACT_FILE_EXTERNAL_CHANGE) return true;
    }
    return false;
}

static bool stage_has_prerequisite(CopperPipelineStage stage,
                                   CopperPipelineStage prerequisite) {
    switch (stage) {
        case COPPER_STAGE_RESOLUTION:
            return prerequisite == COPPER_STAGE_INTENT;
        case COPPER_STAGE_TOPOLOGY:
            return prerequisite == COPPER_STAGE_RESOLUTION;
        case COPPER_STAGE_CIRCUIT:
            return prerequisite == COPPER_STAGE_TOPOLOGY;
        case COPPER_STAGE_MNA_BASELINE:
            return prerequisite == COPPER_STAGE_CIRCUIT;
        case COPPER_STAGE_SCHEMATIC_GENERATION:
        case COPPER_STAGE_PCB_GENERATION:
            return prerequisite == COPPER_STAGE_RESOLUTION ||
                   prerequisite == COPPER_STAGE_TOPOLOGY;
        case COPPER_STAGE_NETLIST_PARITY:
            return prerequisite == COPPER_STAGE_SCHEMATIC_GENERATION ||
                   prerequisite == COPPER_STAGE_TOPOLOGY;
        case COPPER_STAGE_INITIAL_PHYSICS:
            return prerequisite == COPPER_STAGE_PCB_GENERATION;
        case COPPER_STAGE_DFM_ROUTING:
            return prerequisite == COPPER_STAGE_PCB_GENERATION ||
                   prerequisite == COPPER_STAGE_INITIAL_PHYSICS;
        case COPPER_STAGE_POST_DFM_PHYSICS:
            return prerequisite == COPPER_STAGE_DFM_ROUTING;
        case COPPER_STAGE_POST_LAYOUT_MNA:
            return prerequisite == COPPER_STAGE_MNA_BASELINE ||
                   prerequisite == COPPER_STAGE_POST_DFM_PHYSICS;
        case COPPER_STAGE_KICAD_DRC:
            return prerequisite == COPPER_STAGE_SCHEMATIC_GENERATION ||
                   prerequisite == COPPER_STAGE_PCB_GENERATION ||
                   prerequisite == COPPER_STAGE_DFM_ROUTING;
        case COPPER_STAGE_MANUFACTURING_EXPORT:
            return prerequisite == COPPER_STAGE_NETLIST_PARITY ||
                   prerequisite == COPPER_STAGE_POST_LAYOUT_MNA ||
                   prerequisite == COPPER_STAGE_KICAD_DRC;
        case COPPER_STAGE_MANUFACTURING_READBACK:
            return prerequisite == COPPER_STAGE_MANUFACTURING_EXPORT;
        case COPPER_STAGE_INTENT:
        case COPPER_STAGE_COUNT:
        default:
            return false;
    }
}

static bool pipeline_prerequisites_pass(
    const CopperPipelineStageRecord records[COPPER_STAGE_COUNT],
    CopperPipelineStage stage) {
    for (size_t i = 0; i < COPPER_STAGE_COUNT; ++i) {
        if (stage_has_prerequisite(stage, (CopperPipelineStage)i) &&
            records[i].status != COPPER_PIPELINE_PASS) return false;
    }
    return true;
}

static void propagate_pipeline_stale(
    CopperPipelineStageRecord records[COPPER_STAGE_COUNT]) {
    bool changed = true;
    while (changed) {
        changed = false;
        for (size_t i = 0; i < COPPER_STAGE_COUNT; ++i) {
            if (records[i].status == COPPER_PIPELINE_STALE) continue;
            for (size_t p = 0; p < COPPER_STAGE_COUNT; ++p) {
                if (stage_has_prerequisite((CopperPipelineStage)i, (CopperPipelineStage)p) &&
                    records[p].status == COPPER_PIPELINE_STALE) {
                    records[i].status = COPPER_PIPELINE_STALE;
                    changed = true;
                    break;
                }
            }
        }
    }
}

static bool stage_inputs_stale(const CopperPipelineStageRecord *stage,
                               const CopperArtifactSet *artifacts) {
    for (size_t i = 0; i < stage->input_artifact_count; ++i) {
        const CopperArtifactRecord *a = artifact_find((CopperArtifactSet *)artifacts,
                                                       stage->input_artifact_keys[i]);
        if (a == NULL || a->status == COPPER_ARTIFACT_STALE ||
            a->file_state == COPPER_ARTIFACT_FILE_MISSING ||
            a->file_state == COPPER_ARTIFACT_FILE_EXTERNAL_CHANGE) return true;
    }
    return false;
}

static void invalidate_pipeline_for_artifact(
    CopperPipelineStageRecord stages[COPPER_STAGE_COUNT],
    const CopperArtifactSet *artifacts, const char *changed_key,
    CopperArtifactType changed_type) {
    CopperPipelineStage root = COPPER_STAGE_COUNT;
    switch (changed_type) {
        case COPPER_ARTIFACT_INTENT: root = COPPER_STAGE_INTENT; break;
        case COPPER_ARTIFACT_RESOLUTION:
        case COPPER_ARTIFACT_CATALOGUE: root = COPPER_STAGE_RESOLUTION; break;
        case COPPER_ARTIFACT_TOPOLOGY: root = COPPER_STAGE_TOPOLOGY; break;
        case COPPER_ARTIFACT_CIRCUIT: root = COPPER_STAGE_CIRCUIT; break;
        case COPPER_ARTIFACT_MNA_RESULT: root = COPPER_STAGE_MNA_BASELINE; break;
        case COPPER_ARTIFACT_SCHEMATIC: root = COPPER_STAGE_SCHEMATIC_GENERATION; break;
        case COPPER_ARTIFACT_NETLIST: root = COPPER_STAGE_NETLIST_PARITY; break;
        case COPPER_ARTIFACT_PCB: root = COPPER_STAGE_PCB_GENERATION; break;
        case COPPER_ARTIFACT_PHYSICS_RESULT: root = COPPER_STAGE_INITIAL_PHYSICS; break;
        case COPPER_ARTIFACT_DFM_RESULT: root = COPPER_STAGE_DFM_ROUTING; break;
        case COPPER_ARTIFACT_GERBER:
        case COPPER_ARTIFACT_DRILL: root = COPPER_STAGE_MANUFACTURING_EXPORT; break;
        case COPPER_ARTIFACT_REPORT:
        case COPPER_ARTIFACT_OTHER:
        default: break;
    }
    if (root < COPPER_STAGE_COUNT) stages[root].status = COPPER_PIPELINE_STALE;
    for (size_t i = 0; i < COPPER_STAGE_COUNT; ++i) {
        CopperPipelineStageRecord *stage = &stages[i];
        bool depends = false;
        for (size_t j = 0; j < stage->input_artifact_count; ++j) {
            if (strcmp(stage->input_artifact_keys[j], changed_key) == 0) {
                depends = true; break;
            }
        }
        if (depends || stage_inputs_stale(stage, artifacts))
            stage->status = COPPER_PIPELINE_STALE;
    }
    propagate_pipeline_stale(stages);
}

static void invalidate_evidence_for_stale_artifacts(
    CopperEvidenceSet *evidence, const CopperArtifactSet *artifacts) {
    for (size_t i = 0; i < evidence->count; ++i) {
        CopperEvidenceRecord *r = &evidence->items[i];
        if (r->source_artifact_key == NULL) continue;
        const CopperArtifactRecord *a = artifact_find((CopperArtifactSet *)artifacts,
                                                       r->source_artifact_key);
        if (a == NULL || a->status == COPPER_ARTIFACT_STALE ||
            a->file_state == COPPER_ARTIFACT_FILE_MISSING ||
            a->file_state == COPPER_ARTIFACT_FILE_EXTERNAL_CHANGE)
            r->verdict = COPPER_EVIDENCE_VERDICT_STALE;
    }
}

static void invalidate_snapshot_for_artifact(
    CopperPipelineStageRecord stages[COPPER_STAGE_COUNT],
    CopperEvidenceSet *evidence, const CopperArtifactSet *artifacts,
    const char *key, CopperArtifactType type) {
    invalidate_pipeline_for_artifact(stages, artifacts, key, type);
    for (size_t i = 0; i < evidence->count; ++i) {
        CopperEvidenceRecord *r = &evidence->items[i];
        if (r->source_artifact_key != NULL && strcmp(r->source_artifact_key, key) == 0)
            r->verdict = COPPER_EVIDENCE_VERDICT_STALE;
    }
    invalidate_evidence_for_stale_artifacts(evidence, artifacts);
}

static void invalidate_for_all_stale_artifacts(
    CopperPipelineStageRecord stages[COPPER_STAGE_COUNT],
    CopperEvidenceSet *evidence, const CopperArtifactSet *artifacts) {
    for (size_t i = 0; i < artifacts->count; ++i) {
        const CopperArtifactRecord *a = &artifacts->items[i];
        if (a->status == COPPER_ARTIFACT_STALE ||
            a->file_state == COPPER_ARTIFACT_FILE_MISSING ||
            a->file_state == COPPER_ARTIFACT_FILE_EXTERNAL_CHANGE)
            invalidate_pipeline_for_artifact(stages, artifacts, a->key, a->type);
    }
    invalidate_evidence_for_stale_artifacts(evidence, artifacts);
}

static bool make_timestamp_utc(char out[COPPER_DESIGN_STATE_TIMESTAMP_MAX]) {
    time_t now = time(NULL);
    struct tm value;
#if defined(_WIN32)
    if (gmtime_s(&value, &now) != 0) return false;
#else
    struct tm *utc = gmtime(&now);
    if (utc == NULL) return false;
    value = *utc;
#endif
    return strftime(out, COPPER_DESIGN_STATE_TIMESTAMP_MAX,
                    "%Y-%m-%dT%H:%M:%SZ", &value) != 0u;
}

static bool append_text_line(const char *path, const char *line) {
    void *old_data = NULL;
    size_t old_size = 0u;
    FsStatus fs = fs_read_file(path, &old_data, &old_size);
    if (fs != FS_OK && fs != FS_ERR_NOT_FOUND) return false;
    size_t line_size = strlen(line);
    if (old_size > DESIGN_STATE_HISTORY_MAX_BYTES - line_size) {
        free(old_data); return false;
    }
    char *combined = (char *)malloc(old_size + line_size + 1u);
    if (combined == NULL) { free(old_data); return false; }
    if (old_size) memcpy(combined, old_data, old_size);
    memcpy(combined + old_size, line, line_size + 1u);
    fs = fs_write_file_atomic_replace(path, combined, old_size + line_size);
    free(old_data); free(combined);
    return fs == FS_OK;
}

CopperDesignStateStatus copper_design_state_open(
    CopperDesignState *state, const CopperProject *project,
    bool create_if_missing, CopperDesignStateError *error) {
    CopperDesignStateImpl *impl = NULL;
    char state_path[FS_PATH_MAX];
    char history_path[FS_PATH_MAX];
    char board_history_path[FS_PATH_MAX];
    void *data = NULL;
    size_t data_size = 0u;
    FsStatus fs_status;
    CopperProjectError project_error;
    bool created = false;
    bool version_mismatch = false;
    if (state == NULL || project == NULL || project->root_dir == NULL ||
        project->copper_dir == NULL || project->history_dir == NULL) {
        error_set(error, COPPER_DESIGN_STATE_ERR_ARGUMENT, FS_ERR_ARGUMENT,
                  "A valid CopperProject and output state are required.");
        return COPPER_DESIGN_STATE_ERR_ARGUMENT;
    }
    state->implementation = NULL;
    memset(&project_error, 0, sizeof(project_error));
    if (copper_project_ensure_workspace(project, &project_error) != COPPER_PROJECT_OK) {
        error_set(error, COPPER_DESIGN_STATE_ERR_IO, project_error.filesystem_code,
                  "Could not prepare Copper workspace: %s",
                  project_error.message != NULL ? project_error.message : "unknown error");
        return COPPER_DESIGN_STATE_ERR_IO;
    }
    fs_status = fs_path_join(state_path, sizeof(state_path), project->copper_dir,
                             "design_state.json");
    if (fs_status == FS_OK)
        fs_status = fs_path_join(history_path, sizeof(history_path),
                                 project->history_dir, "design_state.txt");
    if (fs_status == FS_OK)
        fs_status = fs_path_join(board_history_path, sizeof(board_history_path),
                                 project->history_dir, "board_updates.txt");
    if (fs_status != FS_OK) {
        error_set(error, COPPER_DESIGN_STATE_ERR_RANGE, fs_status,
                  "Design-state path exceeds filesystem path capacity.");
        return COPPER_DESIGN_STATE_ERR_RANGE;
    }
    impl = (CopperDesignStateImpl *)calloc(1u, sizeof(*impl));
    if (impl == NULL) {
        error_set(error, COPPER_DESIGN_STATE_ERR_MEMORY, FS_OK,
                  "Could not allocate design state.");
        return COPPER_DESIGN_STATE_ERR_MEMORY;
    }
    impl->project_root = copy_string(project->root_dir);
    impl->state_path = copy_string(state_path);
    impl->history_path = copy_string(history_path);
    impl->board_history_path = copy_string(board_history_path);
    impl->next_event_sequence = 1u;
    if (impl->project_root == NULL || impl->state_path == NULL ||
        impl->history_path == NULL || impl->board_history_path == NULL) goto memory_fail;

    fs_status = fs_read_file(state_path, &data, &data_size);
    if (fs_status == FS_ERR_NOT_FOUND) {
        if (!create_if_missing) {
            error_set(error, COPPER_DESIGN_STATE_ERR_NOT_FOUND, fs_status,
                      "No design-state manifest exists for this project.");
            goto open_fail;
        }
        generate_project_id(impl);
        impl->next_revision = 1u;
        impl->committed_revision = 0u;
        created = true;
    } else if (fs_status != FS_OK) {
        error_set(error, COPPER_DESIGN_STATE_ERR_IO, fs_status,
                  "Could not read design-state manifest: %s", fs_status_name(fs_status));
        goto open_fail;
    } else {
        if (data_size > DESIGN_STATE_MAX_FILE_BYTES ||
            !parse_state(impl, (const unsigned char *)data, data_size,
                         &version_mismatch)) {
            error_set(error, version_mismatch ? COPPER_DESIGN_STATE_ERR_VERSION :
                      COPPER_DESIGN_STATE_ERR_FORMAT, FS_OK,
                      version_mismatch ? "Unsupported design-state schema version." :
                      "Design-state manifest is malformed or incompatible.");
            goto open_fail;
        }
    }
    free(data);
    data = NULL;
    if (created) {
        CopperDesignStateStatus persist = persist_state(impl, "initialize", "R000000", error);
        if (persist != COPPER_DESIGN_STATE_OK) goto open_fail;
    } else {
        bool committed_changed = false;
        bool candidate_changed = false;
        CopperDesignStateStatus refresh_status = refresh_set(
            &impl->committed, &committed_changed, error);
        if (refresh_status != COPPER_DESIGN_STATE_OK) goto open_fail;
        if (committed_changed)
            invalidate_for_all_stale_artifacts(impl->committed_stages,
                &impl->committed_evidence, &impl->committed);
        if (impl->candidate_open) {
            refresh_status = refresh_set(&impl->candidate, &candidate_changed, error);
            if (refresh_status != COPPER_DESIGN_STATE_OK) goto open_fail;
            if (candidate_changed)
                invalidate_for_all_stale_artifacts(impl->candidate_stages,
                    &impl->candidate_evidence, &impl->candidate);
        }
        if (committed_changed || candidate_changed) {
            CopperDesignStateStatus persist = persist_state(
                impl, "external_file_change", "Tracked artifact hash or presence changed", error);
            if (persist != COPPER_DESIGN_STATE_OK) goto open_fail;
        }
    }
    state->implementation = impl;
    error_set(error, COPPER_DESIGN_STATE_OK, FS_OK, "OK");
    return COPPER_DESIGN_STATE_OK;

memory_fail:
    error_set(error, COPPER_DESIGN_STATE_ERR_MEMORY, FS_OK,
              "Could not allocate project state paths.");
open_fail:
    free(data);
    if (impl != NULL) {
        free(impl->project_root); free(impl->state_path); free(impl->history_path);
        free(impl->board_history_path); free(impl->design_name);
        artifact_set_clear(&impl->committed);
        artifact_set_clear(&impl->candidate);
        pipeline_stages_clear(impl->committed_stages);
        pipeline_stages_clear(impl->candidate_stages);
        evidence_set_clear(&impl->committed_evidence);
        evidence_set_clear(&impl->candidate_evidence);
        event_array_clear(impl);
        free(impl);
    }
    return error != NULL ? error->status : COPPER_DESIGN_STATE_ERR_IO;
}

void copper_design_state_close(CopperDesignState *state) {
    CopperDesignStateImpl *impl;
    if (state == NULL || state->implementation == NULL) return;
    impl = (CopperDesignStateImpl *)state->implementation;
    free(impl->project_root); free(impl->state_path); free(impl->history_path);
    free(impl->board_history_path); free(impl->design_name);
    artifact_set_clear(&impl->committed);
    artifact_set_clear(&impl->candidate);
    pipeline_stages_clear(impl->committed_stages);
    pipeline_stages_clear(impl->candidate_stages);
    evidence_set_clear(&impl->committed_evidence);
    evidence_set_clear(&impl->candidate_evidence);
    event_array_clear(impl);
    free(impl);
    state->implementation = NULL;
}

const char *copper_design_state_project_id(const CopperDesignState *state) {
    const CopperDesignStateImpl *impl = state != NULL ?
        (const CopperDesignStateImpl *)state->implementation : NULL;
    return impl != NULL ? impl->project_id : NULL;
}

const char *copper_design_state_project_root(const CopperDesignState *state) {
    const CopperDesignStateImpl *impl = state != NULL ?
        (const CopperDesignStateImpl *)state->implementation : NULL;
    return impl != NULL ? impl->project_root : NULL;
}

const char *copper_design_state_design_name(const CopperDesignState *state) {
    const CopperDesignStateImpl *impl = state != NULL ?
        (const CopperDesignStateImpl *)state->implementation : NULL;
    return impl != NULL ? impl->design_name : NULL;
}

CopperDesignStateStatus copper_design_state_set_design_name(
    CopperDesignState *state, const char *design_name,
    CopperDesignStateError *error) {
    CopperDesignStateImpl *impl = state != NULL ?
        (CopperDesignStateImpl *)state->implementation : NULL;
    char *replacement;
    if (impl == NULL || design_name == NULL || design_name[0] == '\0' ||
        strlen(design_name) > 127u) {
        error_set(error, COPPER_DESIGN_STATE_ERR_ARGUMENT, FS_ERR_ARGUMENT,
                  "Design name must contain 1 to 127 bytes.");
        return COPPER_DESIGN_STATE_ERR_ARGUMENT;
    }
    replacement = copy_string(design_name);
    if (replacement == NULL) {
        error_set(error, COPPER_DESIGN_STATE_ERR_MEMORY, FS_OK,
                  "Could not allocate design name.");
        return COPPER_DESIGN_STATE_ERR_MEMORY;
    }
    char *old = impl->design_name;
    impl->design_name = replacement;
    CopperDesignStateStatus result = persist_state(impl, "design_name_updated", design_name, error);
    if (result != COPPER_DESIGN_STATE_OK) {
        free(impl->design_name);
        impl->design_name = old;
    } else {
        free(old);
    }
    return result;
}

uint64_t copper_design_state_committed_revision(const CopperDesignState *state) {
    const CopperDesignStateImpl *impl = state != NULL ?
        (const CopperDesignStateImpl *)state->implementation : NULL;
    return impl != NULL ? impl->committed_revision : 0u;
}

bool copper_design_state_has_candidate(const CopperDesignState *state) {
    const CopperDesignStateImpl *impl = state != NULL ?
        (const CopperDesignStateImpl *)state->implementation : NULL;
    return impl != NULL && impl->candidate_open;
}

uint64_t copper_design_state_candidate_revision(const CopperDesignState *state) {
    const CopperDesignStateImpl *impl = state != NULL ?
        (const CopperDesignStateImpl *)state->implementation : NULL;
    return impl != NULL && impl->candidate_open ? impl->candidate_revision : 0u;
}

CopperDesignStateStatus copper_design_state_create_candidate(
    CopperDesignState *state, uint64_t *out_revision,
    CopperDesignStateError *error) {
    CopperDesignStateImpl *impl = state != NULL ?
        (CopperDesignStateImpl *)state->implementation : NULL;
    if (impl == NULL || out_revision == NULL) {
        error_set(error, COPPER_DESIGN_STATE_ERR_ARGUMENT, FS_ERR_ARGUMENT,
                  "State and revision output are required.");
        return COPPER_DESIGN_STATE_ERR_ARGUMENT;
    }
    if (impl->candidate_open) {
        error_set(error, COPPER_DESIGN_STATE_ERR_CANDIDATE_EXISTS, FS_OK,
                  "A candidate revision is already active.");
        return COPPER_DESIGN_STATE_ERR_CANDIDATE_EXISTS;
    }
    if (impl->next_revision == 0u || impl->next_revision > (uint64_t)INT64_MAX) {
        error_set(error, COPPER_DESIGN_STATE_ERR_RANGE, FS_OK,
                  "Revision counter has reached the supported range.");
        return COPPER_DESIGN_STATE_ERR_RANGE;
    }
    if (!artifact_set_clone(&impl->committed, &impl->candidate) ||
        !pipeline_stages_clone(impl->committed_stages, impl->candidate_stages) ||
        !evidence_set_clone(&impl->committed_evidence, &impl->candidate_evidence)) {
        artifact_set_clear(&impl->candidate);
        pipeline_stages_clear(impl->candidate_stages);
        evidence_set_clear(&impl->candidate_evidence);
        error_set(error, COPPER_DESIGN_STATE_ERR_MEMORY, FS_OK,
                  "Could not clone committed artifact and evidence snapshot.");
        return COPPER_DESIGN_STATE_ERR_MEMORY;
    }
    impl->candidate_open = true;
    impl->candidate_revision = impl->next_revision++;
    impl->candidate_parent_revision = impl->committed_revision;
    CopperDesignStateStatus status = persist_state(
        impl, "candidate_created", NULL, error);
    if (status != COPPER_DESIGN_STATE_OK) {
        artifact_set_clear(&impl->candidate);
        pipeline_stages_clear(impl->candidate_stages);
        evidence_set_clear(&impl->candidate_evidence);
        impl->candidate_open = false;
        impl->candidate_revision = 0u;
        impl->candidate_parent_revision = 0u;
        return status;
    }
    *out_revision = impl->candidate_revision;
    return COPPER_DESIGN_STATE_OK;
}

CopperDesignStateStatus copper_design_state_register_artifact(
    CopperDesignState *state, const CopperArtifactSpec *spec,
    CopperDesignStateError *error) {
    CopperDesignStateImpl *impl = state != NULL ?
        (CopperDesignStateImpl *)state->implementation : NULL;
    CopperArtifactSet *set;
    CopperArtifactRecord replacement;
    CopperPipelineStageRecord stages_backup[COPPER_STAGE_COUNT];
    CopperEvidenceSet evidence_backup = {0};
    ptrdiff_t existing;
    char absolute_path[FS_PATH_MAX];
    bool content_changed = false;
    FsStatus fs_status;
    if (impl == NULL || spec == NULL || !valid_key(spec->key) ||
        !valid_type(spec->type) || !valid_artifact_status(spec->status) ||
        (spec->dependency_count != 0u && spec->dependencies == NULL)) {
        error_set(error, COPPER_DESIGN_STATE_ERR_ARGUMENT, FS_ERR_ARGUMENT,
                  "Invalid artifact registration arguments.");
        return COPPER_DESIGN_STATE_ERR_ARGUMENT;
    }
    if (!impl->candidate_open) {
        error_set(error, COPPER_DESIGN_STATE_ERR_NO_CANDIDATE, FS_OK,
                  "Create a candidate revision before registering artifacts.");
        return COPPER_DESIGN_STATE_ERR_NO_CANDIDATE;
    }
    set = &impl->candidate;
    if (spec->dependency_count > DESIGN_STATE_MAX_ARTIFACTS) {
        error_set(error, COPPER_DESIGN_STATE_ERR_RANGE, FS_OK,
                  "Artifact dependency count exceeds the configured limit.");
        return COPPER_DESIGN_STATE_ERR_RANGE;
    }
    memset(&replacement, 0, sizeof(replacement));
    replacement.key = copy_string(spec->key);
    if (replacement.key == NULL) goto memory_fail;
    replacement.type = spec->type;
    replacement.status = spec->status;
    replacement.produced_revision = impl->candidate_revision;
    if (spec->path != NULL && spec->path[0] != '\0') {
        if (fs_path_is_absolute(spec->path)) {
            fs_status = fs_path_absolute(absolute_path, sizeof(absolute_path), spec->path);
        } else {
            char rooted_path[FS_PATH_MAX];
            fs_status = fs_path_join(rooted_path, sizeof(rooted_path),
                                     impl->project_root, spec->path);
            if (fs_status == FS_OK)
                fs_status = fs_path_absolute(absolute_path, sizeof(absolute_path),
                                             rooted_path);
        }
        if (fs_status != FS_OK) {
            artifact_clear(&replacement);
            error_set(error, COPPER_DESIGN_STATE_ERR_IO, fs_status,
                      "Could not normalize artifact path: %s", fs_status_name(fs_status));
            return COPPER_DESIGN_STATE_ERR_IO;
        }
        replacement.path = copy_string(absolute_path);
        if (replacement.path == NULL) goto memory_fail;
        fs_status = fs_sha256_file_hex(replacement.path, replacement.sha256);
        if (fs_status != FS_OK) {
            artifact_clear(&replacement);
            error_set(error, COPPER_DESIGN_STATE_ERR_IO, fs_status,
                      "Artifact file must exist before registration: %s",
                      fs_status_name(fs_status));
            return COPPER_DESIGN_STATE_ERR_IO;
        }
        replacement.has_sha256 = true;
        replacement.file_state = COPPER_ARTIFACT_FILE_PRESENT;
    } else {
        replacement.file_state = COPPER_ARTIFACT_FILE_NOT_TRACKED;
    }
    if (spec->dependency_count != 0u) {
        replacement.dependencies = (char **)calloc(spec->dependency_count,
                                                    sizeof(char *));
        if (replacement.dependencies == NULL) goto memory_fail;
        for (size_t i = 0; i < spec->dependency_count; ++i) {
            if (!valid_key(spec->dependencies[i])) {
                artifact_clear(&replacement);
                error_set(error, COPPER_DESIGN_STATE_ERR_ARGUMENT, FS_ERR_ARGUMENT,
                          "Invalid dependency key in artifact '%s'.", spec->key);
                return COPPER_DESIGN_STATE_ERR_ARGUMENT;
            }
            if (strcmp(spec->key, spec->dependencies[i]) == 0) {
                artifact_clear(&replacement);
                error_set(error, COPPER_DESIGN_STATE_ERR_DEPENDENCY_CYCLE, FS_OK,
                          "Artifact '%s' cannot depend on itself.", spec->key);
                return COPPER_DESIGN_STATE_ERR_DEPENDENCY_CYCLE;
            }
            ptrdiff_t dependency_index = artifact_find_index(set, spec->dependencies[i]);
            if (dependency_index < 0) {
                artifact_clear(&replacement);
                error_set(error, COPPER_DESIGN_STATE_ERR_DEPENDENCY, FS_OK,
                          "Dependency '%s' is not registered in the candidate.",
                          spec->dependencies[i]);
                return COPPER_DESIGN_STATE_ERR_DEPENDENCY;
            }
            const CopperArtifactRecord *dependency = &set->items[(size_t)dependency_index];
            if (spec->status != COPPER_ARTIFACT_UNASSESSED &&
                spec->status != COPPER_ARTIFACT_STALE &&
                (dependency->status == COPPER_ARTIFACT_STALE ||
                 dependency->file_state == COPPER_ARTIFACT_FILE_MISSING ||
                 dependency->file_state == COPPER_ARTIFACT_FILE_EXTERNAL_CHANGE)) {
                artifact_clear(&replacement);
                error_set(error, COPPER_DESIGN_STATE_ERR_CONFLICT, FS_OK,
                          "Cannot assign a validation verdict to '%s': dependency '%s' is stale.",
                          spec->key, spec->dependencies[i]);
                return COPPER_DESIGN_STATE_ERR_CONFLICT;
            }
            for (size_t j = 0; j < i; ++j) {
                if (strcmp(spec->dependencies[i], spec->dependencies[j]) == 0) {
                    artifact_clear(&replacement);
                    error_set(error, COPPER_DESIGN_STATE_ERR_DUPLICATE, FS_OK,
                              "Duplicate dependency '%s'.", spec->dependencies[i]);
                    return COPPER_DESIGN_STATE_ERR_DUPLICATE;
                }
            }
            if (dependency_reaches(set, spec->dependencies[i], spec->key)) {
                artifact_clear(&replacement);
                error_set(error, COPPER_DESIGN_STATE_ERR_DEPENDENCY_CYCLE, FS_OK,
                          "Registering '%s' would create a dependency cycle.", spec->key);
                return COPPER_DESIGN_STATE_ERR_DEPENDENCY_CYCLE;
            }
            replacement.dependencies[i] = copy_string(spec->dependencies[i]);
            if (replacement.dependencies[i] == NULL) goto memory_fail;
            ++replacement.dependency_count;
        }
    }
    CopperArtifactSet backup = {0};
    memset(stages_backup, 0, sizeof(stages_backup));
    if (!artifact_set_clone(set, &backup) ||
        !pipeline_stages_clone(impl->candidate_stages, stages_backup) ||
        !evidence_set_clone(&impl->candidate_evidence, &evidence_backup)) {
        artifact_set_clear(&backup);
        artifact_clear(&replacement);
        pipeline_stages_clear(stages_backup);
        evidence_set_clear(&evidence_backup);
        error_set(error, COPPER_DESIGN_STATE_ERR_MEMORY, FS_OK,
                  "Could not create a complete snapshot for a safe artifact update.");
        return COPPER_DESIGN_STATE_ERR_MEMORY;
    }
    existing = artifact_find_index(set, spec->key);
    if (existing >= 0) {
        const CopperArtifactRecord *old = &set->items[(size_t)existing];
        content_changed = old->type != replacement.type ||
            old->status != replacement.status ||
            ((old->path == NULL) != (replacement.path == NULL)) ||
            (old->path != NULL && strcmp(old->path, replacement.path) != 0) ||
            old->has_sha256 != replacement.has_sha256 ||
            (old->has_sha256 && strcmp(old->sha256, replacement.sha256) != 0) ||
            !artifact_dependencies_equal(old, spec);
        if (content_changed && !invalidate_dependents(set, spec->key, false)) {
            artifact_clear(&replacement);
            artifact_set_clear(&backup);
            pipeline_stages_clear(stages_backup);
            evidence_set_clear(&evidence_backup);
            error_set(error, COPPER_DESIGN_STATE_ERR_MEMORY, FS_OK,
                      "Could not invalidate artifacts downstream of '%s'.", spec->key);
            return COPPER_DESIGN_STATE_ERR_MEMORY;
        }
        artifact_clear(&set->items[(size_t)existing]);
        set->items[(size_t)existing] = replacement;
    } else {
        if (!artifact_set_reserve(set, set->count + 1u)) {
            artifact_clear(&replacement);
            artifact_set_clear(&backup);
            error_set(error, COPPER_DESIGN_STATE_ERR_MEMORY, FS_OK,
                      "Could not grow candidate artifact table.");
            return COPPER_DESIGN_STATE_ERR_MEMORY;
        }
        set->items[set->count++] = replacement;
        content_changed = true;
    }
    /* A first-time artifact registration establishes an input; it does not
       make an already-unexecuted pipeline stage stale. Only replacing an
       existing artifact can invalidate evidence derived from its old content. */
    if (existing >= 0 && content_changed)
        invalidate_snapshot_for_artifact(impl->candidate_stages,
            &impl->candidate_evidence, set, spec->key, spec->type);
    CopperDesignStateStatus status = persist_state(
        impl, existing >= 0 ? "artifact_updated" : "artifact_registered",
        spec->key, error);
    if (status != COPPER_DESIGN_STATE_OK) {
        artifact_set_clear(set);
        *set = backup;
        pipeline_stages_clear(impl->candidate_stages);
        memcpy(impl->candidate_stages, stages_backup, sizeof(stages_backup));
        evidence_set_clear(&impl->candidate_evidence);
        impl->candidate_evidence = evidence_backup;
        return status;
    }
    artifact_set_clear(&backup);
    pipeline_stages_clear(stages_backup);
    evidence_set_clear(&evidence_backup);
    return COPPER_DESIGN_STATE_OK;

memory_fail:
    artifact_clear(&replacement);
    error_set(error, COPPER_DESIGN_STATE_ERR_MEMORY, FS_OK,
              "Could not allocate artifact record '%s'.", spec->key);
    return COPPER_DESIGN_STATE_ERR_MEMORY;
}

CopperDesignStateStatus copper_design_state_set_artifact_status(
    CopperDesignState *state, const char *key, CopperArtifactStatus status_value,
    CopperDesignStateError *error) {
    CopperDesignStateImpl *impl = state != NULL ?
        (CopperDesignStateImpl *)state->implementation : NULL;
    CopperArtifactRecord *artifact;
    CopperArtifactSet artifact_backup = {0};
    CopperDesignAuxBackup aux_backup;
    bool refreshed = false;
    if (impl == NULL || !valid_key(key) || !valid_artifact_status(status_value)) {
        error_set(error, COPPER_DESIGN_STATE_ERR_ARGUMENT, FS_ERR_ARGUMENT,
                  "Invalid artifact status update.");
        return COPPER_DESIGN_STATE_ERR_ARGUMENT;
    }
    if (!impl->candidate_open) {
        error_set(error, COPPER_DESIGN_STATE_ERR_NO_CANDIDATE, FS_OK,
                  "No active candidate revision.");
        return COPPER_DESIGN_STATE_ERR_NO_CANDIDATE;
    }
    if (artifact_find_index(&impl->candidate, key) < 0) {
        error_set(error, COPPER_DESIGN_STATE_ERR_NOT_FOUND, FS_OK,
                  "Artifact '%s' does not exist in the candidate.", key);
        return COPPER_DESIGN_STATE_ERR_NOT_FOUND;
    }
    if (!artifact_set_clone(&impl->candidate, &artifact_backup) ||
        !aux_backup_create(impl->candidate_stages, &impl->candidate_evidence,
                           &aux_backup)) {
        artifact_set_clear(&artifact_backup);
        error_set(error, COPPER_DESIGN_STATE_ERR_MEMORY, FS_OK,
                  "Could not snapshot candidate before status update.");
        return COPPER_DESIGN_STATE_ERR_MEMORY;
    }
    CopperDesignStateStatus refresh_status = refresh_set(
        &impl->candidate, &refreshed, error);
    if (refresh_status != COPPER_DESIGN_STATE_OK) {
        artifact_set_clear(&impl->candidate);
        impl->candidate = artifact_backup;
        aux_backup_restore(impl->candidate_stages, &impl->candidate_evidence, &aux_backup);
        return refresh_status;
    }
    if (refreshed) {
        invalidate_for_all_stale_artifacts(impl->candidate_stages,
            &impl->candidate_evidence, &impl->candidate);
        refresh_status = persist_state(impl, "artifact_refresh_before_verdict", key, error);
        if (refresh_status != COPPER_DESIGN_STATE_OK) {
            artifact_set_clear(&impl->candidate);
            impl->candidate = artifact_backup;
            aux_backup_restore(impl->candidate_stages, &impl->candidate_evidence, &aux_backup);
            return refresh_status;
        }
        artifact_set_clear(&artifact_backup);
        aux_backup_clear(&aux_backup);
        error_set(error, COPPER_DESIGN_STATE_ERR_CONFLICT, FS_OK,
                  "Tracked files changed; regenerate affected evidence before assigning a verdict.");
        return COPPER_DESIGN_STATE_ERR_CONFLICT;
    }
    artifact = artifact_find(&impl->candidate, key);
    if (artifact == NULL || (artifact->path != NULL &&
        artifact->file_state != COPPER_ARTIFACT_FILE_PRESENT)) {
        artifact_set_clear(&artifact_backup);
        aux_backup_clear(&aux_backup);
        error_set(error, COPPER_DESIGN_STATE_ERR_CONFLICT, FS_OK,
                  "Artifact '%s' is not backed by an unchanged file.", key);
        return COPPER_DESIGN_STATE_ERR_CONFLICT;
    }
    for (size_t d = 0; d < artifact->dependency_count; ++d) {
        const CopperArtifactRecord *dependency = artifact_find(
            &impl->candidate, artifact->dependencies[d]);
        if (dependency == NULL || dependency->status == COPPER_ARTIFACT_STALE ||
            dependency->file_state == COPPER_ARTIFACT_FILE_MISSING ||
            dependency->file_state == COPPER_ARTIFACT_FILE_EXTERNAL_CHANGE) {
            artifact_set_clear(&artifact_backup);
            aux_backup_clear(&aux_backup);
            error_set(error, COPPER_DESIGN_STATE_ERR_CONFLICT, FS_OK,
                      "Cannot assign a verdict to '%s': dependency '%s' is stale.",
                      key, artifact->dependencies[d]);
            return COPPER_DESIGN_STATE_ERR_CONFLICT;
        }
    }
    CopperArtifactStatus old_status = artifact->status;
    artifact->status = status_value;
    if (old_status != status_value &&
        !invalidate_dependents(&impl->candidate, key, false)) {
        artifact_set_clear(&impl->candidate);
        impl->candidate = artifact_backup;
        aux_backup_restore(impl->candidate_stages, &impl->candidate_evidence, &aux_backup);
        error_set(error, COPPER_DESIGN_STATE_ERR_MEMORY, FS_OK,
                  "Could not invalidate artifacts downstream of '%s'.", key);
        return COPPER_DESIGN_STATE_ERR_MEMORY;
    }
    if (old_status != status_value)
        invalidate_for_all_stale_artifacts(impl->candidate_stages,
            &impl->candidate_evidence, &impl->candidate);
    CopperDesignStateStatus result = persist_state(impl, "artifact_status", key, error);
    if (result != COPPER_DESIGN_STATE_OK) {
        artifact_set_clear(&impl->candidate);
        impl->candidate = artifact_backup;
        aux_backup_restore(impl->candidate_stages, &impl->candidate_evidence, &aux_backup);
    } else {
        artifact_set_clear(&artifact_backup);
        aux_backup_clear(&aux_backup);
    }
    return result;
}

CopperDesignStateStatus copper_design_state_invalidate(
    CopperDesignState *state, const char *key, CopperDesignStateError *error) {
    CopperDesignStateImpl *impl = state != NULL ?
        (CopperDesignStateImpl *)state->implementation : NULL;
    CopperArtifactSet artifact_backup = {0};
    CopperDesignAuxBackup aux_backup;
    if (impl == NULL || !valid_key(key)) {
        error_set(error, COPPER_DESIGN_STATE_ERR_ARGUMENT, FS_ERR_ARGUMENT,
                  "Invalid artifact key.");
        return COPPER_DESIGN_STATE_ERR_ARGUMENT;
    }
    if (!impl->candidate_open) {
        error_set(error, COPPER_DESIGN_STATE_ERR_NO_CANDIDATE, FS_OK,
                  "No active candidate revision.");
        return COPPER_DESIGN_STATE_ERR_NO_CANDIDATE;
    }
    if (artifact_find_index(&impl->candidate, key) < 0) {
        error_set(error, COPPER_DESIGN_STATE_ERR_NOT_FOUND, FS_OK,
                  "Artifact '%s' does not exist in the candidate.", key);
        return COPPER_DESIGN_STATE_ERR_NOT_FOUND;
    }
    if (!artifact_set_clone(&impl->candidate, &artifact_backup) ||
        !aux_backup_create(impl->candidate_stages, &impl->candidate_evidence,
                           &aux_backup)) {
        artifact_set_clear(&artifact_backup);
        error_set(error, COPPER_DESIGN_STATE_ERR_MEMORY, FS_OK,
                  "Could not snapshot candidate before invalidation.");
        return COPPER_DESIGN_STATE_ERR_MEMORY;
    }
    if (!invalidate_dependents(&impl->candidate, key, true)) {
        artifact_set_clear(&impl->candidate);
        impl->candidate = artifact_backup;
        aux_backup_restore(impl->candidate_stages, &impl->candidate_evidence, &aux_backup);
        error_set(error, COPPER_DESIGN_STATE_ERR_MEMORY, FS_OK,
                  "Could not invalidate artifacts downstream of '%s'.", key);
        return COPPER_DESIGN_STATE_ERR_MEMORY;
    }
    invalidate_for_all_stale_artifacts(impl->candidate_stages,
        &impl->candidate_evidence, &impl->candidate);
    CopperDesignStateStatus result = persist_state(impl, "artifact_invalidated", key, error);
    if (result != COPPER_DESIGN_STATE_OK) {
        artifact_set_clear(&impl->candidate);
        impl->candidate = artifact_backup;
        aux_backup_restore(impl->candidate_stages, &impl->candidate_evidence, &aux_backup);
    } else {
        artifact_set_clear(&artifact_backup);
        aux_backup_clear(&aux_backup);
    }
    return result;
}

CopperDesignStateStatus copper_design_state_refresh_files(
    CopperDesignState *state, CopperDesignStateSnapshot snapshot,
    CopperDesignStateError *error) {
    CopperDesignStateImpl *impl = state != NULL ?
        (CopperDesignStateImpl *)state->implementation : NULL;
    CopperArtifactSet *set;
    CopperPipelineStageRecord *stages;
    CopperEvidenceSet *evidence;
    bool changed = false;
    if (impl == NULL || (snapshot != COPPER_DESIGN_STATE_COMMITTED &&
                         snapshot != COPPER_DESIGN_STATE_CANDIDATE)) {
        error_set(error, COPPER_DESIGN_STATE_ERR_ARGUMENT, FS_ERR_ARGUMENT,
                  "Invalid state or snapshot selector.");
        return COPPER_DESIGN_STATE_ERR_ARGUMENT;
    }
    set = select_set(impl, snapshot);
    if (set == NULL) {
        error_set(error, COPPER_DESIGN_STATE_ERR_NO_CANDIDATE, FS_OK,
                  "Requested candidate snapshot does not exist.");
        return COPPER_DESIGN_STATE_ERR_NO_CANDIDATE;
    }
    stages = snapshot == COPPER_DESIGN_STATE_COMMITTED ?
        impl->committed_stages : impl->candidate_stages;
    evidence = snapshot == COPPER_DESIGN_STATE_COMMITTED ?
        &impl->committed_evidence : &impl->candidate_evidence;
    CopperArtifactSet artifact_backup = {0};
    CopperDesignAuxBackup aux_backup;
    if (!artifact_set_clone(set, &artifact_backup) ||
        !aux_backup_create(stages, evidence, &aux_backup)) {
        artifact_set_clear(&artifact_backup);
        error_set(error, COPPER_DESIGN_STATE_ERR_MEMORY, FS_OK,
                  "Could not snapshot artifacts and evidence before refresh.");
        return COPPER_DESIGN_STATE_ERR_MEMORY;
    }
    CopperDesignStateStatus status = refresh_set(set, &changed, error);
    if (status != COPPER_DESIGN_STATE_OK) {
        artifact_set_clear(set); *set = artifact_backup;
        aux_backup_restore(stages, evidence, &aux_backup);
        return status;
    }
    if (!changed) {
        artifact_set_clear(&artifact_backup); aux_backup_clear(&aux_backup);
        error_set(error, COPPER_DESIGN_STATE_OK, FS_OK,
                  "No external artifact changes detected.");
        return COPPER_DESIGN_STATE_OK;
    }
    invalidate_for_all_stale_artifacts(stages, evidence, set);
    status = persist_state(impl, "artifact_refresh",
        snapshot == COPPER_DESIGN_STATE_COMMITTED ? "committed" : "candidate", error);
    if (status != COPPER_DESIGN_STATE_OK) {
        artifact_set_clear(set); *set = artifact_backup;
        aux_backup_restore(stages, evidence, &aux_backup);
    } else {
        artifact_set_clear(&artifact_backup); aux_backup_clear(&aux_backup);
    }
    return status;
}

CopperDesignStateStatus copper_design_state_commit_candidate(
    CopperDesignState *state, CopperDesignStateError *error) {
    CopperDesignStateImpl *impl = state != NULL ?
        (CopperDesignStateImpl *)state->implementation : NULL;
    CopperArtifactSet old_committed;
    CopperPipelineStageRecord old_stages[COPPER_STAGE_COUNT];
    CopperEvidenceSet old_evidence;
    uint64_t old_revision;
    if (impl == NULL) {
        error_set(error, COPPER_DESIGN_STATE_ERR_ARGUMENT, FS_ERR_ARGUMENT,
                  "A valid design state is required.");
        return COPPER_DESIGN_STATE_ERR_ARGUMENT;
    }
    if (!impl->candidate_open) {
        error_set(error, COPPER_DESIGN_STATE_ERR_NO_CANDIDATE, FS_OK,
                  "No candidate revision is available to commit.");
        return COPPER_DESIGN_STATE_ERR_NO_CANDIDATE;
    }
    CopperArtifactSet refresh_backup = {0};
    bool refreshed = false;
    if (!artifact_set_clone(&impl->candidate, &refresh_backup)) {
        error_set(error, COPPER_DESIGN_STATE_ERR_MEMORY, FS_OK,
                  "Could not snapshot candidate before commit validation.");
        return COPPER_DESIGN_STATE_ERR_MEMORY;
    }
    CopperDesignStateStatus refresh_status = refresh_set(
        &impl->candidate, &refreshed, error);
    if (refresh_status != COPPER_DESIGN_STATE_OK) {
        artifact_set_clear(&impl->candidate);
        impl->candidate = refresh_backup;
        return refresh_status;
    }
    if (refreshed) {
        refresh_status = persist_state(impl, "candidate_refresh_before_commit",
                                       "Tracked artifact files changed", error);
        if (refresh_status != COPPER_DESIGN_STATE_OK) {
            artifact_set_clear(&impl->candidate);
            impl->candidate = refresh_backup;
            return refresh_status;
        }
        artifact_set_clear(&refresh_backup);
        error_set(error, COPPER_DESIGN_STATE_ERR_CONFLICT, FS_OK,
                  "Candidate files changed externally; stale evidence must be regenerated before commit.");
        return COPPER_DESIGN_STATE_ERR_CONFLICT;
    }
    artifact_set_clear(&refresh_backup);
    if (artifact_set_has_stale_inputs(&impl->candidate)) {
        error_set(error, COPPER_DESIGN_STATE_ERR_CONFLICT, FS_OK,
                  "Candidate contains stale or missing artifacts; regenerate them before commit.");
        return COPPER_DESIGN_STATE_ERR_CONFLICT;
    }
    old_committed = impl->committed;
    memcpy(old_stages, impl->committed_stages, sizeof(old_stages));
    old_evidence = impl->committed_evidence;
    old_revision = impl->committed_revision;
    impl->committed = impl->candidate;
    memset(&impl->candidate, 0, sizeof(impl->candidate));
    memcpy(impl->committed_stages, impl->candidate_stages, sizeof(impl->committed_stages));
    memset(impl->candidate_stages, 0, sizeof(impl->candidate_stages));
    impl->committed_evidence = impl->candidate_evidence;
    memset(&impl->candidate_evidence, 0, sizeof(impl->candidate_evidence));
    impl->committed_revision = impl->candidate_revision;
    impl->candidate_open = false;
    impl->candidate_revision = 0u;
    impl->candidate_parent_revision = 0u;
    CopperDesignStateStatus status = persist_state(impl, "candidate_committed", NULL, error);
    if (status != COPPER_DESIGN_STATE_OK) {
        impl->candidate = impl->committed;
        impl->committed = old_committed;
        memcpy(impl->candidate_stages, impl->committed_stages, sizeof(impl->candidate_stages));
        memcpy(impl->committed_stages, old_stages, sizeof(impl->committed_stages));
        impl->candidate_evidence = impl->committed_evidence;
        impl->committed_evidence = old_evidence;
        impl->committed_revision = old_revision;
        /* Keep the candidate available for retry. */
        impl->candidate_open = true;
        impl->candidate_revision = impl->next_revision - 1u;
        impl->candidate_parent_revision = old_revision;
        return status;
    }
    artifact_set_clear(&old_committed);
    pipeline_stages_clear(old_stages);
    evidence_set_clear(&old_evidence);
    return COPPER_DESIGN_STATE_OK;
}

CopperDesignStateStatus copper_design_state_reject_candidate(
    CopperDesignState *state, CopperDesignStateError *error) {
    CopperDesignStateImpl *impl = state != NULL ?
        (CopperDesignStateImpl *)state->implementation : NULL;
    if (impl == NULL) {
        error_set(error, COPPER_DESIGN_STATE_ERR_ARGUMENT, FS_ERR_ARGUMENT,
                  "A valid design state is required.");
        return COPPER_DESIGN_STATE_ERR_ARGUMENT;
    }
    if (!impl->candidate_open) {
        error_set(error, COPPER_DESIGN_STATE_ERR_NO_CANDIDATE, FS_OK,
                  "No candidate revision is available to reject.");
        return COPPER_DESIGN_STATE_ERR_NO_CANDIDATE;
    }
    CopperArtifactSet rejected = impl->candidate;
    CopperPipelineStageRecord rejected_stages[COPPER_STAGE_COUNT];
    CopperEvidenceSet rejected_evidence = impl->candidate_evidence;
    memcpy(rejected_stages, impl->candidate_stages, sizeof(rejected_stages));
    uint64_t rejected_revision = impl->candidate_revision;
    uint64_t rejected_parent = impl->candidate_parent_revision;
    memset(&impl->candidate, 0, sizeof(impl->candidate));
    memset(impl->candidate_stages, 0, sizeof(impl->candidate_stages));
    memset(&impl->candidate_evidence, 0, sizeof(impl->candidate_evidence));
    impl->candidate_open = false;
    impl->candidate_revision = 0u;
    impl->candidate_parent_revision = 0u;
    CopperDesignStateStatus result = persist_state(impl, "candidate_rejected", NULL, error);
    if (result != COPPER_DESIGN_STATE_OK) {
        impl->candidate = rejected;
        memcpy(impl->candidate_stages, rejected_stages, sizeof(rejected_stages));
        impl->candidate_evidence = rejected_evidence;
        impl->candidate_open = true;
        impl->candidate_revision = rejected_revision;
        impl->candidate_parent_revision = rejected_parent;
    } else {
        artifact_set_clear(&rejected);
        pipeline_stages_clear(rejected_stages);
        evidence_set_clear(&rejected_evidence);
    }
    return result;
}

static void artifact_to_view(const CopperArtifactRecord *artifact,
                             CopperArtifactView *out) {
    out->key = artifact->key;
    out->type = artifact->type;
    out->path = artifact->path;
    out->sha256 = artifact->has_sha256 ? artifact->sha256 : NULL;
    out->status = artifact->status;
    out->file_state = artifact->file_state;
    out->produced_revision = artifact->produced_revision;
    out->dependencies = (const char *const *)artifact->dependencies;
    out->dependency_count = artifact->dependency_count;
}

CopperDesignStateStatus copper_design_state_get_artifact(
    const CopperDesignState *state, CopperDesignStateSnapshot snapshot,
    const char *key, CopperArtifactView *out,
    CopperDesignStateError *error) {
    const CopperDesignStateImpl *impl = state != NULL ?
        (const CopperDesignStateImpl *)state->implementation : NULL;
    const CopperArtifactSet *set;
    ptrdiff_t index;
    if (impl == NULL || !valid_key(key) || out == NULL) {
        error_set(error, COPPER_DESIGN_STATE_ERR_ARGUMENT, FS_ERR_ARGUMENT,
                  "Invalid artifact query arguments.");
        return COPPER_DESIGN_STATE_ERR_ARGUMENT;
    }
    set = select_set_const(impl, snapshot);
    if (set == NULL) {
        error_set(error, COPPER_DESIGN_STATE_ERR_NO_CANDIDATE, FS_OK,
                  "Requested candidate snapshot does not exist.");
        return COPPER_DESIGN_STATE_ERR_NO_CANDIDATE;
    }
    index = artifact_find_index(set, key);
    if (index < 0) {
        error_set(error, COPPER_DESIGN_STATE_ERR_NOT_FOUND, FS_OK,
                  "Artifact '%s' was not found.", key);
        return COPPER_DESIGN_STATE_ERR_NOT_FOUND;
    }
    artifact_to_view(&set->items[(size_t)index], out);
    error_set(error, COPPER_DESIGN_STATE_OK, FS_OK, "OK");
    return COPPER_DESIGN_STATE_OK;
}

size_t copper_design_state_artifact_count(
    const CopperDesignState *state, CopperDesignStateSnapshot snapshot) {
    const CopperDesignStateImpl *impl = state != NULL ?
        (const CopperDesignStateImpl *)state->implementation : NULL;
    const CopperArtifactSet *set = impl != NULL ? select_set_const(impl, snapshot) : NULL;
    return set != NULL ? set->count : 0u;
}

CopperDesignStateStatus copper_design_state_artifact_at(
    const CopperDesignState *state, CopperDesignStateSnapshot snapshot,
    size_t index, CopperArtifactView *out, CopperDesignStateError *error) {
    const CopperDesignStateImpl *impl = state != NULL ?
        (const CopperDesignStateImpl *)state->implementation : NULL;
    const CopperArtifactSet *set;
    if (impl == NULL || out == NULL) {
        error_set(error, COPPER_DESIGN_STATE_ERR_ARGUMENT, FS_ERR_ARGUMENT,
                  "Invalid artifact enumeration arguments.");
        return COPPER_DESIGN_STATE_ERR_ARGUMENT;
    }
    set = select_set_const(impl, snapshot);
    if (set == NULL) {
        error_set(error, COPPER_DESIGN_STATE_ERR_NO_CANDIDATE, FS_OK,
                  "Requested candidate snapshot does not exist.");
        return COPPER_DESIGN_STATE_ERR_NO_CANDIDATE;
    }
    if (index >= set->count) {
        error_set(error, COPPER_DESIGN_STATE_ERR_NOT_FOUND, FS_OK,
                  "Artifact index is out of range.");
        return COPPER_DESIGN_STATE_ERR_NOT_FOUND;
    }
    artifact_to_view(&set->items[index], out);
    error_set(error, COPPER_DESIGN_STATE_OK, FS_OK, "OK");
    return COPPER_DESIGN_STATE_OK;
}


static const CopperPipelineStageRecord *select_stage_records_const(
    const CopperDesignStateImpl *impl, CopperDesignStateSnapshot snapshot) {
    if (snapshot == COPPER_DESIGN_STATE_COMMITTED) return impl->committed_stages;
    if (snapshot == COPPER_DESIGN_STATE_CANDIDATE && impl->candidate_open)
        return impl->candidate_stages;
    return NULL;
}

static const CopperEvidenceSet *select_evidence_set_const(
    const CopperDesignStateImpl *impl, CopperDesignStateSnapshot snapshot) {
    if (snapshot == COPPER_DESIGN_STATE_COMMITTED) return &impl->committed_evidence;
    if (snapshot == COPPER_DESIGN_STATE_CANDIDATE && impl->candidate_open)
        return &impl->candidate_evidence;
    return NULL;
}

static uint64_t snapshot_revision(const CopperDesignStateImpl *impl,
                                  CopperDesignStateSnapshot snapshot) {
    return snapshot == COPPER_DESIGN_STATE_COMMITTED ? impl->committed_revision :
           (impl->candidate_open ? impl->candidate_revision : 0u);
}

static void pipeline_stage_to_view(const CopperPipelineStageRecord *record,
                                   CopperPipelineStage stage,
                                   CopperPipelineStageView *out) {
    out->stage = stage;
    out->status = record->status;
    out->summary = record->summary;
    out->produced_revision = record->produced_revision;
    out->input_artifact_keys = (const char *const *)record->input_artifact_keys;
    out->input_artifact_count = record->input_artifact_count;
}

CopperDesignStateStatus copper_design_state_set_pipeline_stage(
    CopperDesignState *state, const CopperPipelineStageSpec *spec,
    CopperDesignStateError *error) {
    CopperDesignStateImpl *impl = state != NULL ?
        (CopperDesignStateImpl *)state->implementation : NULL;
    CopperPipelineStageRecord backup[COPPER_STAGE_COUNT];
    CopperPipelineStageRecord replacement;
    if (impl == NULL || spec == NULL || (unsigned)spec->stage >= COPPER_STAGE_COUNT ||
        (unsigned)spec->status > (unsigned)COPPER_PIPELINE_STALE ||
        (spec->input_artifact_count != 0u && spec->input_artifact_keys == NULL) ||
        !valid_text(spec->summary)) {
        error_set(error, COPPER_DESIGN_STATE_ERR_ARGUMENT, FS_ERR_ARGUMENT,
                  "Invalid pipeline stage update.");
        return COPPER_DESIGN_STATE_ERR_ARGUMENT;
    }
    if (!impl->candidate_open) {
        error_set(error, COPPER_DESIGN_STATE_ERR_NO_CANDIDATE, FS_OK,
                  "Create a candidate before updating pipeline stages.");
        return COPPER_DESIGN_STATE_ERR_NO_CANDIDATE;
    }
    if (spec->input_artifact_count > DESIGN_STATE_MAX_ARTIFACTS) {
        error_set(error, COPPER_DESIGN_STATE_ERR_RANGE, FS_OK,
                  "Pipeline stage input count exceeds the configured limit.");
        return COPPER_DESIGN_STATE_ERR_RANGE;
    }
    if ((spec->status == COPPER_PIPELINE_RUNNING || spec->status == COPPER_PIPELINE_PASS) &&
        !pipeline_prerequisites_pass(impl->candidate_stages, spec->stage)) {
        error_set(error, COPPER_DESIGN_STATE_ERR_CONFLICT, FS_OK,
                  "Pipeline stage '%s' cannot run/pass until all prerequisite stages PASS.",
                  copper_pipeline_stage_name(spec->stage));
        return COPPER_DESIGN_STATE_ERR_CONFLICT;
    }
    if (spec->status == COPPER_PIPELINE_PASS && spec->input_artifact_count == 0u) {
        error_set(error, COPPER_DESIGN_STATE_ERR_DEPENDENCY, FS_OK,
                  "A pipeline stage cannot PASS without at least one registered input artifact.");
        return COPPER_DESIGN_STATE_ERR_DEPENDENCY;
    }
    memset(&replacement, 0, sizeof(replacement));
    replacement.status = spec->status;
    replacement.produced_revision = impl->candidate_revision;
    replacement.summary = copy_string(spec->summary);
    if (spec->summary != NULL && replacement.summary == NULL) goto memory_fail;
    if (spec->input_artifact_count != 0u) {
        replacement.input_artifact_keys = (char **)calloc(
            spec->input_artifact_count, sizeof(char *));
        if (replacement.input_artifact_keys == NULL) goto memory_fail;
        for (size_t i = 0; i < spec->input_artifact_count; ++i) {
            const char *key = spec->input_artifact_keys[i];
            if (!valid_key(key) || artifact_find_index(&impl->candidate, key) < 0) {
                pipeline_stage_clear(&replacement);
                error_set(error, COPPER_DESIGN_STATE_ERR_DEPENDENCY, FS_OK,
                          "Pipeline stage input artifact '%s' is not registered.",
                          key != NULL ? key : "(null)");
                return COPPER_DESIGN_STATE_ERR_DEPENDENCY;
            }
            for (size_t j = 0; j < i; ++j) {
                if (strcmp(key, spec->input_artifact_keys[j]) == 0) {
                    pipeline_stage_clear(&replacement);
                    error_set(error, COPPER_DESIGN_STATE_ERR_DUPLICATE, FS_OK,
                              "Duplicate pipeline input '%s'.", key);
                    return COPPER_DESIGN_STATE_ERR_DUPLICATE;
                }
            }
            const CopperArtifactRecord *artifact = artifact_find(&impl->candidate, key);
            if ((spec->status == COPPER_PIPELINE_PASS || spec->status == COPPER_PIPELINE_RUNNING) &&
                (artifact->status == COPPER_ARTIFACT_STALE ||
                 artifact->file_state == COPPER_ARTIFACT_FILE_MISSING ||
                 artifact->file_state == COPPER_ARTIFACT_FILE_EXTERNAL_CHANGE)) {
                pipeline_stage_clear(&replacement);
                error_set(error, COPPER_DESIGN_STATE_ERR_CONFLICT, FS_OK,
                          "Pipeline stage input '%s' is stale or externally modified.", key);
                return COPPER_DESIGN_STATE_ERR_CONFLICT;
            }
            replacement.input_artifact_keys[i] = copy_string(key);
            if (replacement.input_artifact_keys[i] == NULL) goto memory_fail;
            ++replacement.input_artifact_count;
        }
    }
    if (!pipeline_stages_clone(impl->candidate_stages, backup)) {
        pipeline_stage_clear(&replacement);
        error_set(error, COPPER_DESIGN_STATE_ERR_MEMORY, FS_OK,
                  "Could not snapshot pipeline before update.");
        return COPPER_DESIGN_STATE_ERR_MEMORY;
    }
    CopperPipelineStatus old_status = impl->candidate_stages[spec->stage].status;
    bool stage_inputs_changed = !pipeline_stage_inputs_equal(
        &impl->candidate_stages[spec->stage], &replacement);
    pipeline_stage_clear(&impl->candidate_stages[spec->stage]);
    impl->candidate_stages[spec->stage] = replacement;
    /* Changing a previously passing stage or its inputs invalidates downstream
       checkpoints. They must be re-run in dependency order. */
    if (old_status == COPPER_PIPELINE_PASS &&
        (spec->status != COPPER_PIPELINE_PASS || stage_inputs_changed)) {
        for (size_t i = 0; i < COPPER_STAGE_COUNT; ++i) {
            for (size_t p = 0; p < COPPER_STAGE_COUNT; ++p) {
                if ((CopperPipelineStage)p == spec->stage &&
                    stage_has_prerequisite((CopperPipelineStage)i, (CopperPipelineStage)p))
                    impl->candidate_stages[i].status = COPPER_PIPELINE_STALE;
            }
        }
        propagate_pipeline_stale(impl->candidate_stages);
    }
    CopperDesignStateStatus result = persist_state(impl, "pipeline_stage_updated",
        copper_pipeline_stage_name(spec->stage), error);
    if (result != COPPER_DESIGN_STATE_OK) {
        pipeline_stages_clear(impl->candidate_stages);
        memcpy(impl->candidate_stages, backup, sizeof(backup));
    } else {
        pipeline_stages_clear(backup);
    }
    return result;
memory_fail:
    pipeline_stage_clear(&replacement);
    error_set(error, COPPER_DESIGN_STATE_ERR_MEMORY, FS_OK,
              "Could not allocate pipeline stage record.");
    return COPPER_DESIGN_STATE_ERR_MEMORY;
}

CopperDesignStateStatus copper_design_state_get_pipeline_stage(
    const CopperDesignState *state, CopperDesignStateSnapshot snapshot,
    CopperPipelineStage stage, CopperPipelineStageView *out,
    CopperDesignStateError *error) {
    const CopperDesignStateImpl *impl = state != NULL ?
        (const CopperDesignStateImpl *)state->implementation : NULL;
    const CopperPipelineStageRecord *records;
    if (impl == NULL || out == NULL || (unsigned)stage >= COPPER_STAGE_COUNT) {
        error_set(error, COPPER_DESIGN_STATE_ERR_ARGUMENT, FS_ERR_ARGUMENT,
                  "Invalid pipeline stage query.");
        return COPPER_DESIGN_STATE_ERR_ARGUMENT;
    }
    records = select_stage_records_const(impl, snapshot);
    if (records == NULL) {
        error_set(error, COPPER_DESIGN_STATE_ERR_NO_CANDIDATE, FS_OK,
                  "Requested pipeline snapshot does not exist.");
        return COPPER_DESIGN_STATE_ERR_NO_CANDIDATE;
    }
    pipeline_stage_to_view(&records[stage], stage, out);
    error_set(error, COPPER_DESIGN_STATE_OK, FS_OK, "OK");
    return COPPER_DESIGN_STATE_OK;
}

static void evidence_to_view(const CopperEvidenceRecord *record,
                             CopperEvidenceView *out) {
    out->key = record->key; out->category = record->category;
    out->severity = record->severity; out->verdict = record->verdict;
    out->subject = record->subject; out->metric = record->metric;
    out->message = record->message; out->unit = record->unit;
    out->source_artifact_key = record->source_artifact_key;
    out->has_actual = record->has_actual; out->actual = record->actual;
    out->has_lower_bound = record->has_lower_bound; out->lower_bound = record->lower_bound;
    out->has_upper_bound = record->has_upper_bound; out->upper_bound = record->upper_bound;
    out->has_tolerance = record->has_tolerance; out->tolerance = record->tolerance;
    out->produced_revision = record->produced_revision;
}

CopperDesignStateStatus copper_design_state_record_evidence(
    CopperDesignState *state, const CopperEvidenceSpec *spec,
    CopperDesignStateError *error) {
    CopperDesignStateImpl *impl = state != NULL ?
        (CopperDesignStateImpl *)state->implementation : NULL;
    CopperEvidenceRecord replacement;
    CopperEvidenceSet backup = {0};
    if (impl == NULL || spec == NULL || !valid_key(spec->key) ||
        (unsigned)spec->category > (unsigned)COPPER_EVIDENCE_MANUFACTURING ||
        (unsigned)spec->severity > (unsigned)COPPER_EVIDENCE_CRITICAL ||
        (unsigned)spec->verdict > (unsigned)COPPER_EVIDENCE_VERDICT_STALE ||
        !valid_text(spec->subject) || !valid_text(spec->metric) ||
        !valid_text(spec->message) || !valid_text(spec->unit) ||
        (spec->source_artifact_key != NULL && !valid_key(spec->source_artifact_key)) ||
        (spec->has_actual && !isfinite(spec->actual)) ||
        (spec->has_lower_bound && !isfinite(spec->lower_bound)) ||
        (spec->has_upper_bound && !isfinite(spec->upper_bound)) ||
        (spec->has_tolerance && (!isfinite(spec->tolerance) || spec->tolerance < 0.0)) ||
        (spec->has_lower_bound && spec->has_upper_bound &&
         spec->lower_bound > spec->upper_bound)) {
        error_set(error, COPPER_DESIGN_STATE_ERR_ARGUMENT, FS_ERR_ARGUMENT,
                  "Invalid engineering evidence record or non-finite numeric value.");
        return COPPER_DESIGN_STATE_ERR_ARGUMENT;
    }
    if (!impl->candidate_open) {
        error_set(error, COPPER_DESIGN_STATE_ERR_NO_CANDIDATE, FS_OK,
                  "Create a candidate before recording engineering evidence.");
        return COPPER_DESIGN_STATE_ERR_NO_CANDIDATE;
    }
    const CopperArtifactRecord *source = NULL;
    if (spec->source_artifact_key != NULL) {
        source = artifact_find(&impl->candidate, spec->source_artifact_key);
        if (source == NULL) {
            error_set(error, COPPER_DESIGN_STATE_ERR_DEPENDENCY, FS_OK,
                      "Evidence source artifact '%s' is not registered.",
                      spec->source_artifact_key);
            return COPPER_DESIGN_STATE_ERR_DEPENDENCY;
        }
        if (spec->verdict == COPPER_EVIDENCE_VERDICT_PASS &&
            (source->status == COPPER_ARTIFACT_STALE ||
             source->file_state == COPPER_ARTIFACT_FILE_MISSING ||
             source->file_state == COPPER_ARTIFACT_FILE_EXTERNAL_CHANGE)) {
            error_set(error, COPPER_DESIGN_STATE_ERR_CONFLICT, FS_OK,
                      "Cannot record PASS evidence against stale artifact '%s'.",
                      spec->source_artifact_key);
            return COPPER_DESIGN_STATE_ERR_CONFLICT;
        }
    }
    memset(&replacement, 0, sizeof(replacement));
    replacement.key = copy_string(spec->key);
    replacement.subject = copy_string(spec->subject);
    replacement.metric = copy_string(spec->metric);
    replacement.message = copy_string(spec->message);
    replacement.unit = copy_string(spec->unit);
    replacement.source_artifact_key = copy_string(spec->source_artifact_key);
    if (!replacement.key || (spec->subject && !replacement.subject) ||
        (spec->metric && !replacement.metric) || (spec->message && !replacement.message) ||
        (spec->unit && !replacement.unit) ||
        (spec->source_artifact_key && !replacement.source_artifact_key)) goto memory_fail;
    replacement.category = spec->category; replacement.severity = spec->severity;
    replacement.verdict = spec->verdict; replacement.has_actual = spec->has_actual;
    replacement.actual = spec->actual; replacement.has_lower_bound = spec->has_lower_bound;
    replacement.lower_bound = spec->lower_bound; replacement.has_upper_bound = spec->has_upper_bound;
    replacement.upper_bound = spec->upper_bound; replacement.has_tolerance = spec->has_tolerance;
    replacement.tolerance = spec->tolerance; replacement.produced_revision = impl->candidate_revision;
    if (!evidence_set_clone(&impl->candidate_evidence, &backup)) goto memory_fail;
    ptrdiff_t existing = evidence_find_index(&impl->candidate_evidence, spec->key);
    if (existing >= 0) {
        evidence_record_clear(&impl->candidate_evidence.items[(size_t)existing]);
        impl->candidate_evidence.items[(size_t)existing] = replacement;
    } else {
        if (!evidence_set_reserve(&impl->candidate_evidence,
                                  impl->candidate_evidence.count + 1u)) goto memory_fail;
        impl->candidate_evidence.items[impl->candidate_evidence.count++] = replacement;
    }
    CopperDesignStateStatus result = persist_state(impl, "engineering_evidence_recorded",
                                                    spec->key, error);
    if (result != COPPER_DESIGN_STATE_OK) {
        evidence_set_clear(&impl->candidate_evidence);
        impl->candidate_evidence = backup;
    } else {
        evidence_set_clear(&backup);
    }
    return result;
memory_fail:
    evidence_record_clear(&replacement);
    evidence_set_clear(&backup);
    error_set(error, COPPER_DESIGN_STATE_ERR_MEMORY, FS_OK,
              "Could not allocate engineering evidence record.");
    return COPPER_DESIGN_STATE_ERR_MEMORY;
}

CopperDesignStateStatus copper_design_state_get_evidence(
    const CopperDesignState *state, CopperDesignStateSnapshot snapshot,
    const char *key, CopperEvidenceView *out, CopperDesignStateError *error) {
    const CopperDesignStateImpl *impl = state != NULL ?
        (const CopperDesignStateImpl *)state->implementation : NULL;
    const CopperEvidenceSet *set;
    if (impl == NULL || !valid_key(key) || out == NULL) {
        error_set(error, COPPER_DESIGN_STATE_ERR_ARGUMENT, FS_ERR_ARGUMENT,
                  "Invalid evidence query.");
        return COPPER_DESIGN_STATE_ERR_ARGUMENT;
    }
    set = select_evidence_set_const(impl, snapshot);
    if (set == NULL) {
        error_set(error, COPPER_DESIGN_STATE_ERR_NO_CANDIDATE, FS_OK,
                  "Requested evidence snapshot does not exist.");
        return COPPER_DESIGN_STATE_ERR_NO_CANDIDATE;
    }
    ptrdiff_t index = evidence_find_index(set, key);
    if (index < 0) {
        error_set(error, COPPER_DESIGN_STATE_ERR_NOT_FOUND, FS_OK,
                  "Evidence '%s' was not found.", key);
        return COPPER_DESIGN_STATE_ERR_NOT_FOUND;
    }
    evidence_to_view(&set->items[(size_t)index], out);
    error_set(error, COPPER_DESIGN_STATE_OK, FS_OK, "OK");
    return COPPER_DESIGN_STATE_OK;
}

size_t copper_design_state_evidence_count(const CopperDesignState *state,
                                         CopperDesignStateSnapshot snapshot) {
    const CopperDesignStateImpl *impl = state != NULL ?
        (const CopperDesignStateImpl *)state->implementation : NULL;
    const CopperEvidenceSet *set = impl ? select_evidence_set_const(impl, snapshot) : NULL;
    return set ? set->count : 0u;
}

CopperDesignStateStatus copper_design_state_evidence_at(
    const CopperDesignState *state, CopperDesignStateSnapshot snapshot,
    size_t index, CopperEvidenceView *out, CopperDesignStateError *error) {
    const CopperDesignStateImpl *impl = state != NULL ?
        (const CopperDesignStateImpl *)state->implementation : NULL;
    const CopperEvidenceSet *set;
    if (impl == NULL || out == NULL) {
        error_set(error, COPPER_DESIGN_STATE_ERR_ARGUMENT, FS_ERR_ARGUMENT,
                  "Invalid evidence enumeration arguments.");
        return COPPER_DESIGN_STATE_ERR_ARGUMENT;
    }
    set = select_evidence_set_const(impl, snapshot);
    if (set == NULL) {
        error_set(error, COPPER_DESIGN_STATE_ERR_NO_CANDIDATE, FS_OK,
                  "Requested evidence snapshot does not exist.");
        return COPPER_DESIGN_STATE_ERR_NO_CANDIDATE;
    }
    if (index >= set->count) {
        error_set(error, COPPER_DESIGN_STATE_ERR_NOT_FOUND, FS_OK,
                  "Evidence index is out of range.");
        return COPPER_DESIGN_STATE_ERR_NOT_FOUND;
    }
    evidence_to_view(&set->items[index], out);
    error_set(error, COPPER_DESIGN_STATE_OK, FS_OK, "OK");
    return COPPER_DESIGN_STATE_OK;
}

CopperDesignStateStatus copper_design_state_record_event(
    CopperDesignState *state, const CopperDesignEventSpec *spec,
    CopperDesignStateError *error) {
    CopperDesignStateImpl *impl = state != NULL ?
        (CopperDesignStateImpl *)state->implementation : NULL;
    CopperDesignEventRecord record;
    if (impl == NULL || spec == NULL || spec->action == NULL || spec->action[0] == '\0' ||
        spec->actor == NULL || spec->actor[0] == '\0' ||
        !valid_text(spec->action) || !valid_text(spec->actor) ||
        !valid_text(spec->target) || !valid_text(spec->message) ||
        !valid_text(spec->before_value) || !valid_text(spec->after_value)) {
        error_set(error, COPPER_DESIGN_STATE_ERR_ARGUMENT, FS_ERR_ARGUMENT,
                  "Event requires an action, actor and bounded text fields.");
        return COPPER_DESIGN_STATE_ERR_ARGUMENT;
    }
    if (impl->next_event_sequence == 0u ||
        impl->next_event_sequence > (uint64_t)INT64_MAX ||
        !event_array_reserve(impl, impl->event_count + 1u)) {
        error_set(error, COPPER_DESIGN_STATE_ERR_RANGE, FS_OK,
                  "Event ledger reached its configured capacity.");
        return COPPER_DESIGN_STATE_ERR_RANGE;
    }
    memset(&record, 0, sizeof(record));
    record.sequence = impl->next_event_sequence;
    if (!make_timestamp_utc(record.timestamp_utc)) {
        error_set(error, COPPER_DESIGN_STATE_ERR_IO, FS_OK,
                  "Could not obtain a UTC timestamp for event.");
        return COPPER_DESIGN_STATE_ERR_IO;
    }
    record.action = copy_string(spec->action); record.actor = copy_string(spec->actor);
    record.target = copy_string(spec->target); record.message = copy_string(spec->message);
    record.before_value = copy_string(spec->before_value);
    record.after_value = copy_string(spec->after_value);
    if (!record.action || !record.actor || (spec->target && !record.target) ||
        (spec->message && !record.message) || (spec->before_value && !record.before_value) ||
        (spec->after_value && !record.after_value)) {
        event_record_clear(&record);
        error_set(error, COPPER_DESIGN_STATE_ERR_MEMORY, FS_OK,
                  "Could not allocate event record.");
        return COPPER_DESIGN_STATE_ERR_MEMORY;
    }
    record.revision = impl->candidate_open ? impl->candidate_revision : impl->committed_revision;
    record.board_update = spec->board_update;
    impl->events[impl->event_count++] = record;
    impl->next_event_sequence++;
    CopperDesignStateStatus result = persist_state(impl, "event_recorded", spec->action, error);
    if (result != COPPER_DESIGN_STATE_OK) {
        --impl->event_count; --impl->next_event_sequence;
        event_record_clear(&impl->events[impl->event_count]);
        return result;
    }
    if (record.board_update) {
        StringBuilder line = {0};
        string_builder_printf(&line,
            "============================================================\n"
            "EVENT: %" PRIu64 "  TIME: %s  REVISION: R%06" PRIu64 "\n"
            "ACTION: %s\nACTOR: %s\nTARGET: %s\nMESSAGE: %s\n"
            "BEFORE: %s\nAFTER: %s\n\n",
            record.sequence, record.timestamp_utc, record.revision,
            record.action, record.actor, record.target ? record.target : "-",
            record.message ? record.message : "-",
            record.before_value ? record.before_value : "-",
            record.after_value ? record.after_value : "-");
        if (line.failed || !append_text_line(impl->board_history_path, line.data ? line.data : "")) {
            free(line.data);
            error_set(error, COPPER_DESIGN_STATE_ERR_IO, FS_ERR_IO,
                      "Event was persisted, but board_updates.txt could not be updated.");
            return COPPER_DESIGN_STATE_ERR_IO;
        }
        free(line.data);
    }
    error_set(error, COPPER_DESIGN_STATE_OK, FS_OK, "OK");
    return COPPER_DESIGN_STATE_OK;
}

size_t copper_design_state_event_count(const CopperDesignState *state) {
    const CopperDesignStateImpl *impl = state != NULL ?
        (const CopperDesignStateImpl *)state->implementation : NULL;
    return impl ? impl->event_count : 0u;
}

CopperDesignStateStatus copper_design_state_event_at(
    const CopperDesignState *state, size_t index,
    CopperDesignEventView *out, CopperDesignStateError *error) {
    const CopperDesignStateImpl *impl = state != NULL ?
        (const CopperDesignStateImpl *)state->implementation : NULL;
    if (impl == NULL || out == NULL) {
        error_set(error, COPPER_DESIGN_STATE_ERR_ARGUMENT, FS_ERR_ARGUMENT,
                  "Invalid event query.");
        return COPPER_DESIGN_STATE_ERR_ARGUMENT;
    }
    if (index >= impl->event_count) {
        error_set(error, COPPER_DESIGN_STATE_ERR_NOT_FOUND, FS_OK,
                  "Event index is out of range.");
        return COPPER_DESIGN_STATE_ERR_NOT_FOUND;
    }
    const CopperDesignEventRecord *r = &impl->events[index];
    out->sequence = r->sequence; out->timestamp_utc = r->timestamp_utc;
    out->action = r->action; out->actor = r->actor; out->target = r->target;
    out->message = r->message; out->before_value = r->before_value;
    out->after_value = r->after_value; out->revision = r->revision;
    out->board_update = r->board_update;
    error_set(error, COPPER_DESIGN_STATE_OK, FS_OK, "OK");
    return COPPER_DESIGN_STATE_OK;
}

CopperDesignStateStatus copper_design_state_get_summary(
    const CopperDesignState *state, CopperDesignStateSnapshot snapshot,
    CopperDesignStateSummary *out, CopperDesignStateError *error) {
    const CopperDesignStateImpl *impl = state != NULL ?
        (const CopperDesignStateImpl *)state->implementation : NULL;
    const CopperArtifactSet *artifacts;
    const CopperPipelineStageRecord *stages;
    const CopperEvidenceSet *evidence;
    if (impl == NULL || out == NULL) {
        error_set(error, COPPER_DESIGN_STATE_ERR_ARGUMENT, FS_ERR_ARGUMENT,
                  "Invalid summary query.");
        return COPPER_DESIGN_STATE_ERR_ARGUMENT;
    }
    artifacts = select_set_const(impl, snapshot);
    stages = select_stage_records_const(impl, snapshot);
    evidence = select_evidence_set_const(impl, snapshot);
    if (artifacts == NULL || stages == NULL || evidence == NULL) {
        error_set(error, COPPER_DESIGN_STATE_ERR_NO_CANDIDATE, FS_OK,
                  "Requested summary snapshot does not exist.");
        return COPPER_DESIGN_STATE_ERR_NO_CANDIDATE;
    }
    memset(out, 0, sizeof(*out));
    out->revision = snapshot_revision(impl, snapshot);
    out->artifact_count = artifacts->count;
    out->can_commit = snapshot == COPPER_DESIGN_STATE_CANDIDATE &&
                      !artifact_set_has_stale_inputs(artifacts);
    for (size_t i = 0; i < artifacts->count; ++i) {
        const CopperArtifactRecord *r = &artifacts->items[i];
        if (r->status == COPPER_ARTIFACT_STALE ||
            r->file_state == COPPER_ARTIFACT_FILE_MISSING ||
            r->file_state == COPPER_ARTIFACT_FILE_EXTERNAL_CHANGE) ++out->artifact_stale_count;
        if (r->status == COPPER_ARTIFACT_FAIL) ++out->artifact_failed_count;
        if (r->status == COPPER_ARTIFACT_UNVERIFIED) ++out->artifact_unverified_count;
    }
    for (size_t i = 0; i < COPPER_STAGE_COUNT; ++i) {
        switch (stages[i].status) {
            case COPPER_PIPELINE_PASS: ++out->pipeline_pass_count; break;
            case COPPER_PIPELINE_FAIL: ++out->pipeline_fail_count; break;
            case COPPER_PIPELINE_UNVERIFIED: ++out->pipeline_unverified_count; break;
            case COPPER_PIPELINE_STALE: ++out->pipeline_stale_count; break;
            default: break;
        }
    }
    for (size_t i = 0; i < evidence->count; ++i) {
        const CopperEvidenceRecord *r = &evidence->items[i];
        switch (r->verdict) {
            case COPPER_EVIDENCE_VERDICT_PASS: ++out->evidence_pass_count; break;
            case COPPER_EVIDENCE_VERDICT_FAIL: ++out->evidence_fail_count; break;
            case COPPER_EVIDENCE_VERDICT_UNVERIFIED: ++out->evidence_unverified_count; break;
            case COPPER_EVIDENCE_VERDICT_STALE: ++out->evidence_stale_count; break;
            case COPPER_EVIDENCE_VERDICT_INFO: break;
        }
        if (r->severity == COPPER_EVIDENCE_WARNING) ++out->evidence_warning_count;
    }
    bool all_stages_pass = true;
    for (size_t i = 0; i < COPPER_STAGE_COUNT; ++i)
        if (stages[i].status != COPPER_PIPELINE_PASS) { all_stages_pass = false; break; }
    out->ready_for_manufacturing = all_stages_pass &&
        out->artifact_stale_count == 0u && out->artifact_failed_count == 0u &&
        out->artifact_unverified_count == 0u && out->evidence_fail_count == 0u &&
        out->evidence_unverified_count == 0u && out->evidence_stale_count == 0u;
    error_set(error, COPPER_DESIGN_STATE_OK, FS_OK, "OK");
    return COPPER_DESIGN_STATE_OK;
}

CopperDesignStateStatus copper_design_state_write_report(
    const CopperDesignState *state, CopperDesignStateSnapshot snapshot,
    const char *output_path, CopperDesignStateError *error) {
    const CopperDesignStateImpl *impl = state != NULL ?
        (const CopperDesignStateImpl *)state->implementation : NULL;
    const CopperArtifactSet *artifacts;
    const CopperPipelineStageRecord *stages;
    const CopperEvidenceSet *evidence;
    CopperDesignStateSummary summary;
    StringBuilder b = {0};
    size_t i;
    char absolute_path[FS_PATH_MAX];
    if (impl == NULL || output_path == NULL || output_path[0] == '\0') {
        error_set(error, COPPER_DESIGN_STATE_ERR_ARGUMENT, FS_ERR_ARGUMENT,
                  "State and report output path are required.");
        return COPPER_DESIGN_STATE_ERR_ARGUMENT;
    }
    artifacts = select_set_const(impl, snapshot);
    stages = select_stage_records_const(impl, snapshot);
    evidence = select_evidence_set_const(impl, snapshot);
    if (artifacts == NULL || stages == NULL || evidence == NULL) {
        error_set(error, COPPER_DESIGN_STATE_ERR_NO_CANDIDATE, FS_OK,
                  "Requested report snapshot does not exist.");
        return COPPER_DESIGN_STATE_ERR_NO_CANDIDATE;
    }
    CopperDesignStateStatus s = copper_design_state_get_summary(state, snapshot, &summary, error);
    if (s != COPPER_DESIGN_STATE_OK) return s;
    string_builder_append(&b, "COPPER DESIGN STATE REPORT\n");
    string_builder_append(&b, "============================================================\n");
    string_builder_printf(&b, "Design: %s\nProject ID: %s\nProject root: %s\n",
        impl->design_name ? impl->design_name : "(unnamed)", impl->project_id, impl->project_root);
    string_builder_printf(&b, "Snapshot: %s\nRevision: R%06" PRIu64 "\n",
        snapshot == COPPER_DESIGN_STATE_COMMITTED ? "COMMITTED" : "CANDIDATE", summary.revision);
    string_builder_printf(&b, "Committed revision: R%06" PRIu64 "\nCandidate revision: %s",
        impl->committed_revision, impl->candidate_open ? "R" : "none");
    if (impl->candidate_open) string_builder_printf(&b, "%06" PRIu64, impl->candidate_revision);
    string_builder_append(&b, "\n\n1. ARTIFACT REGISTRY\n------------------------------------------------------------\n");
    if (artifacts->count == 0u) string_builder_append(&b, "(no artifacts registered)\n");
    for (i = 0; i < artifacts->count; ++i) {
        const CopperArtifactRecord *r = &artifacts->items[i];
        string_builder_printf(&b, "[%zu] %s | type=%s | status=%s | file=%s\n",
            i + 1u, r->key, copper_artifact_type_name(r->type),
            copper_artifact_status_name(r->status), copper_artifact_file_state_name(r->file_state));
        string_builder_printf(&b, "    path: %s\n    sha256: %s\n    produced_revision: R%06" PRIu64 "\n",
            r->path ? r->path : "(runtime-only)", r->has_sha256 ? r->sha256 : "(none)",
            r->produced_revision);
        string_builder_append(&b, "    dependencies:");
        if (r->dependency_count == 0u) string_builder_append(&b, " (none)");
        for (size_t d = 0; d < r->dependency_count; ++d)
            string_builder_printf(&b, "%s%s", d == 0u ? " " : ", ", r->dependencies[d]);
        string_builder_append(&b, "\n");
    }
    string_builder_append(&b, "\n2. PIPELINE CHECKPOINTS\n------------------------------------------------------------\n");
    for (i = 0; i < COPPER_STAGE_COUNT; ++i) {
        const CopperPipelineStageRecord *r = &stages[i];
        string_builder_printf(&b, "%-25s %s | revision=R%06" PRIu64 "\n",
            copper_pipeline_stage_name((CopperPipelineStage)i),
            copper_pipeline_status_name(r->status), r->produced_revision);
        if (r->summary) string_builder_printf(&b, "    %s\n", r->summary);
        if (r->input_artifact_count) {
            string_builder_append(&b, "    inputs:");
            for (size_t j = 0; j < r->input_artifact_count; ++j)
                string_builder_printf(&b, "%s%s", j == 0u ? " " : ", ", r->input_artifact_keys[j]);
            string_builder_append(&b, "\n");
        }
    }
    string_builder_append(&b, "\n3. ENGINEERING EVIDENCE / RAW NUMBERS\n------------------------------------------------------------\n");
    if (evidence->count == 0u) string_builder_append(&b, "(no engineering evidence recorded)\n");
    for (i = 0; i < evidence->count; ++i) {
        const CopperEvidenceRecord *r = &evidence->items[i];
        string_builder_printf(&b, "[%zu] %s | %s | %s | severity=%s\n",
            i + 1u, r->key, copper_evidence_category_name(r->category),
            copper_evidence_verdict_name(r->verdict), copper_evidence_severity_name(r->severity));
        string_builder_printf(&b, "    subject: %s | metric: %s\n    message: %s\n",
            r->subject ? r->subject : "-", r->metric ? r->metric : "-",
            r->message ? r->message : "-");
        if (r->has_actual) string_builder_printf(&b, "    actual: %.17g %s\n", r->actual, r->unit ? r->unit : "");
        if (r->has_lower_bound) string_builder_printf(&b, "    lower_bound: %.17g %s\n", r->lower_bound, r->unit ? r->unit : "");
        if (r->has_upper_bound) string_builder_printf(&b, "    upper_bound: %.17g %s\n", r->upper_bound, r->unit ? r->unit : "");
        if (r->has_tolerance) string_builder_printf(&b, "    tolerance: %.17g %s\n", r->tolerance, r->unit ? r->unit : "");
        if (r->source_artifact_key) string_builder_printf(&b, "    source_artifact: %s\n", r->source_artifact_key);
        string_builder_printf(&b, "    produced_revision: R%06" PRIu64 "\n", r->produced_revision);
    }
    string_builder_append(&b, "\n4. SUMMARY\n------------------------------------------------------------\n");
    string_builder_printf(&b,
        "Artifacts: %zu (stale=%zu, failed=%zu, unverified=%zu)\n"
        "Pipeline: pass=%zu, fail=%zu, unverified=%zu, stale=%zu, total=%u\n"
        "Evidence: pass=%zu, fail=%zu, unverified=%zu, stale=%zu, warnings=%zu\n"
        "Can commit candidate: %s\nReady for manufacturing: %s\n",
        summary.artifact_count, summary.artifact_stale_count,
        summary.artifact_failed_count, summary.artifact_unverified_count,
        summary.pipeline_pass_count, summary.pipeline_fail_count,
        summary.pipeline_unverified_count, summary.pipeline_stale_count,
        (unsigned)COPPER_STAGE_COUNT, summary.evidence_pass_count,
        summary.evidence_fail_count, summary.evidence_unverified_count,
        summary.evidence_stale_count, summary.evidence_warning_count,
        summary.can_commit ? "YES" : "NO",
        summary.ready_for_manufacturing ? "YES" : "NO");
    string_builder_append(&b, "\n5. RECENT DESIGN EVENTS\n------------------------------------------------------------\n");
    size_t first_event = impl->event_count > 50u ? impl->event_count - 50u : 0u;
    if (first_event == impl->event_count) string_builder_append(&b, "(no events)\n");
    for (i = first_event; i < impl->event_count; ++i) {
        const CopperDesignEventRecord *r = &impl->events[i];
        string_builder_printf(&b, "#%" PRIu64 " %s R%06" PRIu64 " %s by %s target=%s: %s\n",
            r->sequence, r->timestamp_utc, r->revision, r->action, r->actor,
            r->target ? r->target : "-", r->message ? r->message : "-");
    }
    if (b.failed) {
        free(b.data);
        error_set(error, COPPER_DESIGN_STATE_ERR_MEMORY, FS_OK,
                  "Could not build engineering report.");
        return COPPER_DESIGN_STATE_ERR_MEMORY;
    }
    FsStatus fs = fs_path_is_absolute(output_path) ?
        fs_path_absolute(absolute_path, sizeof(absolute_path), output_path) :
        fs_path_join(absolute_path, sizeof(absolute_path), impl->project_root, output_path);
    if (fs == FS_OK) fs = fs_write_file_atomic_replace(absolute_path, b.data, b.length);
    free(b.data);
    if (fs != FS_OK) {
        error_set(error, COPPER_DESIGN_STATE_ERR_IO, fs,
                  "Could not write engineering report: %s", fs_status_name(fs));
        return COPPER_DESIGN_STATE_ERR_IO;
    }
    error_set(error, COPPER_DESIGN_STATE_OK, FS_OK, "OK");
    return COPPER_DESIGN_STATE_OK;
}

const char *copper_design_state_manifest_path(const CopperDesignState *state) {
    const CopperDesignStateImpl *impl = state != NULL ?
        (const CopperDesignStateImpl *)state->implementation : NULL;
    return impl != NULL ? impl->state_path : NULL;
}

const char *copper_design_state_history_path(const CopperDesignState *state) {
    const CopperDesignStateImpl *impl = state != NULL ?
        (const CopperDesignStateImpl *)state->implementation : NULL;
    return impl != NULL ? impl->history_path : NULL;
}


const char *copper_design_state_board_history_path(const CopperDesignState *state) {
    const CopperDesignStateImpl *impl = state != NULL ?
        (const CopperDesignStateImpl *)state->implementation : NULL;
    return impl != NULL ? impl->board_history_path : NULL;
}
