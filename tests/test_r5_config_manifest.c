#ifdef NDEBUG
#undef NDEBUG
#endif
#include "r5_config.h"
#include "filesystem.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
  if (argc != 2) {
    fprintf(stderr, "Usage: %s OUTPUT.json\n", argv[0]);
    return 64;
  }

  R5EffectiveRuleEvidence evidence;
  memset(&evidence, 0, sizeof(evidence));
  evidence.fabricator_rule_id = "via_diameter_min";
  evidence.copper_rule_kind = "via_diameter_min";
  evidence.kicad_rule_id = "via_diameter";
  evidence.target = R5_RULE_TARGET_NATIVE_CONSTRAINT;
  evidence.equivalence = R5_RULE_EQUIVALENCE_PROVEN;
  evidence.requested_limit_nm = INT64_C(250000);
  evidence.effective_limit_nm = INT64_C(250000);
  evidence.has_effective_limit = true;
  evidence.staged_project_hash_verified = true;
  evidence.drc_execution_verified = true;
  evidence.kicad_cli_version_verified = true;
  evidence.severity_scope_verified = true;
  evidence.ignored_rule_inventory_verified = true;
  evidence.project_has_no_ignored_rules = true;
  evidence.project_has_no_drc_exclusions = true;

  R5ConfigurationManifest manifest;
  memset(&manifest, 0, sizeof(manifest));
  manifest.profile_id = "JLCPCB_2L_1OZ_STANDARD";
  manifest.source_project_sha256 =
      "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
  manifest.staged_project_sha256 =
      "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
  manifest.staged_project_hash_recorded = true;
  manifest.drc_execution_verified = true;
  manifest.rules = &evidence;
  manifest.rule_count = 1u;

  size_t length = 0u;
  char *json = r5_configuration_manifest_to_json(&manifest, &length);
  assert(json != NULL && length > 0u);
  assert(strstr(json, "\"kicad_cli_version_verified\":true") != NULL);
  assert(strstr(json, "\"severity_scope_verified\":true") != NULL);
  assert(strstr(json, "\"ignored_rule_inventory_verified\":true") != NULL);
  assert(strstr(json, "\"project_has_no_ignored_rules\":true") != NULL);
  assert(strstr(json, "\"project_has_no_drc_exclusions\":true") != NULL);

  assert(fs_write_file_atomic_replace(argv[1], json, length) == FS_OK);
  free(json);
  puts("Copper R5 config manifest tests: PASS");
  return 0;
}
