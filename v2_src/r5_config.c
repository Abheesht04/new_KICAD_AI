#include "r5_config.h"

#include "filesystem.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>


typedef struct R5JsonBuffer {
    char *data;
    size_t length;
    size_t capacity;
    bool failed;
} R5JsonBuffer;

static bool r5_json_reserve(R5JsonBuffer *buffer, size_t extra) {
    size_t required;
    size_t capacity;
    char *grown;
    if (!buffer || buffer->failed || extra > SIZE_MAX - buffer->length - 1u)
        return false;
    required = buffer->length + extra + 1u;
    if (required <= buffer->capacity)
        return true;
    capacity = buffer->capacity ? buffer->capacity : 512u;
    while (capacity < required) {
        if (capacity > SIZE_MAX / 2u) {
            capacity = required;
            break;
        }
        capacity *= 2u;
    }
    grown = (char *)realloc(buffer->data, capacity);
    if (!grown) {
        buffer->failed = true;
        return false;
    }
    buffer->data = grown;
    buffer->capacity = capacity;
    if (buffer->length == 0u)
        buffer->data[0] = '\0';
    return true;
}

static void r5_json_bytes(R5JsonBuffer *buffer, const char *text,
                          size_t length) {
    if (!buffer || !text || buffer->failed)
        return;
    if (!r5_json_reserve(buffer, length)) {
        buffer->failed = true;
        return;
    }
    memcpy(buffer->data + buffer->length, text, length);
    buffer->length += length;
    buffer->data[buffer->length] = '\0';
}

static void r5_json_text(R5JsonBuffer *buffer, const char *text) {
    if (text)
        r5_json_bytes(buffer, text, strlen(text));
}

static void r5_json_string(R5JsonBuffer *buffer, const char *text) {
    const unsigned char *cursor;
    if (!text) {
        r5_json_text(buffer, "null");
        return;
    }
    r5_json_text(buffer, "\"");
    for (cursor = (const unsigned char *)text; *cursor; ++cursor) {
        char escaped[7];
        switch (*cursor) {
        case '"': r5_json_text(buffer, "\\\""); break;
        case '\\': r5_json_text(buffer, "\\\\"); break;
        case '\b': r5_json_text(buffer, "\\b"); break;
        case '\f': r5_json_text(buffer, "\\f"); break;
        case '\n': r5_json_text(buffer, "\\n"); break;
        case '\r': r5_json_text(buffer, "\\r"); break;
        case '\t': r5_json_text(buffer, "\\t"); break;
        default:
            if (*cursor < 0x20u) {
                (void)snprintf(escaped, sizeof(escaped), "\\u%04x",
                               (unsigned)*cursor);
                r5_json_text(buffer, escaped);
            } else {
                r5_json_bytes(buffer, (const char *)cursor, 1u);
            }
            break;
        }
    }
    r5_json_text(buffer, "\"");
}

static const char *r5_target_name(R5RuleTarget target) {
    switch (target) {
    case R5_RULE_TARGET_NATIVE_CONSTRAINT: return "NATIVE_CONSTRAINT";
    case R5_RULE_TARGET_CUSTOM_RULE: return "CUSTOM_RULE";
    case R5_RULE_TARGET_COPPER_DFM: return "COPPER_DFM";
    case R5_RULE_TARGET_ARTIFACT_DFM: return "ARTIFACT_DFM";
    case R5_RULE_TARGET_UNSUPPORTED: return "UNSUPPORTED";
    default: return "INVALID_TARGET";
    }
}

static const char *r5_equivalence_name(R5RuleEquivalence equivalence) {
    switch (equivalence) {
    case R5_RULE_EQUIVALENCE_PROVEN: return "PROVEN";
    case R5_RULE_EQUIVALENCE_CONDITIONAL: return "CONDITIONAL";
    case R5_RULE_EQUIVALENCE_PARTIAL_SCOPE: return "PARTIAL_SCOPE";
    case R5_RULE_EQUIVALENCE_NOT_EQUIVALENT: return "NOT_EQUIVALENT";
    case R5_RULE_EQUIVALENCE_UNVERIFIED: return "UNVERIFIED";
    default: return "INVALID_EQUIVALENCE";
    }
}

static bool r5_hash_is_hex_sha256(const char *hash) {
    size_t i;
    if (!hash || strlen(hash) != 64u)
        return false;
    for (i = 0; i < 64u; ++i) {
        char c = hash[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
              (c >= 'A' && c <= 'F')))
            return false;
    }
    return true;
}

static bool r5_manifest_is_valid(const R5ConfigurationManifest *manifest) {
    size_t i;
    if (!manifest || !manifest->profile_id || manifest->profile_id[0] == '\0' ||
        !r5_hash_is_hex_sha256(manifest->source_project_sha256) ||
        !r5_hash_is_hex_sha256(manifest->staged_project_sha256) ||
        (manifest->rule_count && !manifest->rules))
        return false;
    for (i = 0; i < manifest->rule_count; ++i) {
        const R5EffectiveRuleEvidence *rule = &manifest->rules[i];
        if (!rule->fabricator_rule_id || rule->fabricator_rule_id[0] == '\0' ||
            !rule->copper_rule_kind || rule->copper_rule_kind[0] == '\0' ||
            (unsigned)rule->target > R5_RULE_TARGET_UNSUPPORTED ||
            (unsigned)rule->equivalence > R5_RULE_EQUIVALENCE_UNVERIFIED)
            return false;
        if (rule->has_effective_limit &&
            rule->effective_limit_nm < 0)
            return false;
        if (rule->requested_limit_nm < 0)
            return false;
    }
    return true;
}

char *r5_configuration_manifest_to_json(
    const R5ConfigurationManifest *manifest, size_t *out_length) {
    R5JsonBuffer buffer = {0};
    size_t i;
    if (out_length)
        *out_length = 0u;
    if (!r5_manifest_is_valid(manifest))
        return NULL;

    r5_json_text(&buffer,
        "{\"schema\":\"copper.r5.native-drc-configuration\","
        "\"schema_version\":1,\"profile_id\":");
    r5_json_string(&buffer, manifest->profile_id);
    r5_json_text(&buffer, ",\"source_project_sha256\":");
    r5_json_string(&buffer, manifest->source_project_sha256);
    r5_json_text(&buffer, ",\"staged_project_sha256\":");
    r5_json_string(&buffer, manifest->staged_project_sha256);
    r5_json_text(&buffer, ",\"staged_project_hash_recorded\":");
    r5_json_text(&buffer,
                 manifest->staged_project_hash_recorded ? "true" : "false");
    r5_json_text(&buffer, ",\"drc_execution_verified\":");
    r5_json_text(&buffer,
                 manifest->drc_execution_verified ? "true" : "false");
    r5_json_text(&buffer, ",\"rules\":[");

    for (i = 0; i < manifest->rule_count; ++i) {
        const R5EffectiveRuleEvidence *rule = &manifest->rules[i];
        if (i)
            r5_json_text(&buffer, ",");
        r5_json_text(&buffer, "{\"fabricator_rule_id\":");
        r5_json_string(&buffer, rule->fabricator_rule_id);
        r5_json_text(&buffer, ",\"copper_rule_kind\":");
        r5_json_string(&buffer, rule->copper_rule_kind);
        r5_json_text(&buffer, ",\"kicad_rule_id\":");
        r5_json_string(&buffer, rule->kicad_rule_id);
        r5_json_text(&buffer, ",\"target\":");
        r5_json_string(&buffer, r5_target_name(rule->target));
        r5_json_text(&buffer, ",\"equivalence\":");
        r5_json_string(&buffer, r5_equivalence_name(rule->equivalence));
        {
            char number[64];
            int n = snprintf(number, sizeof(number),
                ",\"requested_limit_nm\":%lld,\"has_effective_limit\":%s",
                (long long)rule->requested_limit_nm,
                rule->has_effective_limit ? "true" : "false");
            if (n < 0 || (size_t)n >= sizeof(number))
                buffer.failed = true;
            else
                r5_json_text(&buffer, number);
        }
        if (rule->has_effective_limit) {
            char number[64];
            int n = snprintf(number, sizeof(number),
                             ",\"effective_limit_nm\":%lld",
                             (long long)rule->effective_limit_nm);
            if (n < 0 || (size_t)n >= sizeof(number))
                buffer.failed = true;
            else
                r5_json_text(&buffer, number);
        } else {
            r5_json_text(&buffer, ",\"effective_limit_nm\":null");
        }
        r5_json_text(&buffer, ",\"staged_project_hash_verified\":");
        r5_json_text(&buffer,
            rule->staged_project_hash_verified ? "true" : "false");
        r5_json_text(&buffer, ",\"drc_execution_verified\":");
        r5_json_text(&buffer,
            rule->drc_execution_verified ? "true" : "false");
        r5_json_text(&buffer, ",\"kicad_cli_version_verified\":");
        r5_json_text(&buffer,
            rule->kicad_cli_version_verified ? "true" : "false");
        r5_json_text(&buffer, ",\"severity_scope_verified\":");
        r5_json_text(&buffer,
            rule->severity_scope_verified ? "true" : "false");
        r5_json_text(&buffer, ",\"ignored_rule_inventory_verified\":");
        r5_json_text(&buffer,
            rule->ignored_rule_inventory_verified ? "true" : "false");
        r5_json_text(&buffer, ",\"project_has_no_ignored_rules\":");
        r5_json_text(&buffer,
            rule->project_has_no_ignored_rules ? "true" : "false");
        r5_json_text(&buffer, ",\"project_has_no_drc_exclusions\":");
        r5_json_text(&buffer,
            rule->project_has_no_drc_exclusions ? "true" : "false");
        r5_json_text(&buffer, "}");
    }
    r5_json_text(&buffer, "]}\n");

    if (buffer.failed) {
        free(buffer.data);
        return NULL;
    }
    if (!buffer.data) {
        buffer.data = (char *)malloc(1u);
        if (!buffer.data)
            return NULL;
        buffer.data[0] = '\0';
    }
    if (out_length)
        *out_length = buffer.length;
    return buffer.data;
}

R5ConfigStatus r5_configuration_manifest_write(
    const char *manifest_path, const R5ConfigurationManifest *manifest) {
    char *json;
    size_t length = 0u;
    FsStatus fs_status;
    if (!manifest_path || manifest_path[0] == '\0' ||
        !r5_manifest_is_valid(manifest))
        return R5_CONFIG_ERR_ARGUMENT;
    json = r5_configuration_manifest_to_json(manifest, &length);
    if (!json)
        return R5_CONFIG_ERR_MEMORY;
    fs_status = fs_write_file_atomic_exclusive(manifest_path, json, length);
    free(json);
    if (fs_status == FS_OK)
        return R5_CONFIG_OK;
    if (fs_status == FS_ERR_OUT_OF_MEMORY)
        return R5_CONFIG_ERR_MEMORY;
    if (fs_status == FS_ERR_RANGE)
        return R5_CONFIG_ERR_ARGUMENT;
    return R5_CONFIG_ERR_IO;
}

R5ConfigStatus r5_configuration_manifest_write_for_projects(
    const char *manifest_path, const char *profile_id,
    const char *source_project_path, const char *staged_project_path,
    const R5EffectiveRuleEvidence *rules, size_t rule_count) {
    R5ConfigurationManifest manifest;
    char source_hash[FS_SHA256_HEX_SIZE];
    char staged_hash[FS_SHA256_HEX_SIZE];
    if (!manifest_path || !profile_id || !source_project_path ||
        !staged_project_path || source_project_path[0] == '\0' ||
        staged_project_path[0] == '\0' ||
        strcmp(source_project_path, staged_project_path) == 0 ||
        (rule_count && !rules))
        return R5_CONFIG_ERR_ARGUMENT;
    if (fs_sha256_file_hex(source_project_path, source_hash) != FS_OK ||
        fs_sha256_file_hex(staged_project_path, staged_hash) != FS_OK)
        return R5_CONFIG_ERR_HASH;
    memset(&manifest, 0, sizeof(manifest));
    manifest.profile_id = profile_id;
    manifest.source_project_sha256 = source_hash;
    manifest.staged_project_sha256 = staged_hash;
    manifest.staged_project_hash_recorded = true;
    manifest.drc_execution_verified = false;
    manifest.rules = rules;
    manifest.rule_count = rule_count;
    return r5_configuration_manifest_write(manifest_path, &manifest);
}

const char *r5_config_status_name(R5ConfigStatus status) {
    static const char *const names[] = {
        "OK", "ARGUMENT", "HASH", "MEMORY", "JSON", "IO"
    };
    return (unsigned)status < sizeof(names) / sizeof(names[0])
        ? names[(size_t)status] : "UNKNOWN";
}
