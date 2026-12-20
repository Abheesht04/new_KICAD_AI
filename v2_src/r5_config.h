#ifndef COPPER_R5_CONFIG_H
#define COPPER_R5_CONFIG_H

#include "r5_drc.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum R5ConfigStatus {
    R5_CONFIG_OK = 0,
    R5_CONFIG_ERR_ARGUMENT,
    R5_CONFIG_ERR_HASH,
    R5_CONFIG_ERR_MEMORY,
    R5_CONFIG_ERR_JSON,
    R5_CONFIG_ERR_IO
} R5ConfigStatus;

typedef struct R5ConfigurationManifest {
    const char *profile_id;
    const char *source_project_sha256;
    const char *staged_project_sha256;
    bool staged_project_hash_recorded;
    bool drc_execution_verified;
    const R5EffectiveRuleEvidence *rules;
    size_t rule_count;
} R5ConfigurationManifest;

/* malloc-owned deterministic JSON; caller releases with free(). */
char *r5_configuration_manifest_to_json(
    const R5ConfigurationManifest *manifest, size_t *out_length);

/* Creates a new manifest atomically; existing paths are never overwritten. */
R5ConfigStatus r5_configuration_manifest_write(
    const char *manifest_path, const R5ConfigurationManifest *manifest);

/* Convenience path-based form. Hashes the source and staged project files,
 * then writes a manifest with DRC execution explicitly unverified. */
R5ConfigStatus r5_configuration_manifest_write_for_projects(
    const char *manifest_path, const char *profile_id,
    const char *source_project_path, const char *staged_project_path,
    const R5EffectiveRuleEvidence *rules, size_t rule_count);

const char *r5_config_status_name(R5ConfigStatus status);

#ifdef __cplusplus
}
#endif
#endif /* COPPER_R5_CONFIG_H */
