#ifdef NDEBUG
#undef NDEBUG
#endif
#include "circuit_intent_review.h"
#include "circuit_commit.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_stage_and_commit_prompt_candidate(void) {
  Arena arena;
  arena_init(&arena, 8192u);

  CopperIntentComponent components[] = {
      {.reference = "U1", .kind = "integrated_circuit"},
      {.reference = "J1", .kind = "connector"},
  };
  CopperIntentNet nets[] = {
      {.name = "VCC", .purpose = "power"},
  };
  CopperIntentConnection connections[] = {
      {.reference = "U1", .pin = "1", .net = "VCC"},
      {.reference = "J1", .pin = "1", .net = "VCC"},
      /* Duplicate row should be collapsed, not committed twice. */
      {.reference = "J1", .pin = "1", .net = "VCC"},
  };
  CopperIntentNoConnect no_connects[] = {
      {.reference = "U1", .pin = "2"},
  };

  CopperDesignIntent candidate;
  memset(&candidate, 0, sizeof(candidate));
  candidate.schema_version = COPPER_DESIGN_INTENT_VERSION;
  candidate.design_id = "prompt-candidate";
  candidate.components = components;
  candidate.component_count = 2u;
  candidate.nets = nets;
  candidate.net_count = 1u;
  candidate.connections = connections;
  candidate.connection_count = 3u;
  candidate.no_connects = no_connects;
  candidate.no_connect_count = 1u;

  CopperIntentReviewSource source = {
      .evidence_kind = COPPER_PIN_EVIDENCE_MODEL_SUGGESTION,
      .source_field = "design.connections",
      .source_files_unchanged = true,
  };
  CopperDesignIntent base;
  CopperPinReviewBundle bundle;
  CopperIntentReviewStageReport report;

  CopperIntentReviewStageStatus stage = copper_design_intent_stage_review(
      &arena, &candidate, &source, &base, &bundle, &report);

  assert(stage == COPPER_INTENT_REVIEW_STAGE_OK);
  assert(report.connections_read == 3u);
  assert(report.no_connects_read == 1u);
  assert(report.duplicate_connections_collapsed == 1u);
  assert(report.proposals_created == 3u);
  assert(base.component_count == 2u);
  assert(base.net_count == 1u);
  assert(base.connection_count == 0u);
  assert(base.no_connect_count == 0u);
  assert(bundle.net_proposal_count == 3u);
  assert(bundle.source_files_unchanged);

  for (size_t i = 0; i < bundle.net_proposal_count; ++i) {
    assert(bundle.net_proposals[i].review_state == COPPER_PIN_REVIEW_PENDING);
    assert(bundle.net_proposals[i].evidence_count == 1u);
    assert(bundle.net_proposals[i].evidence[0].kind ==
           COPPER_PIN_EVIDENCE_MODEL_SUGGESTION);
    bundle.net_proposals[i].review_state = COPPER_PIN_REVIEW_APPROVED;
    bundle.net_proposals[i].reviewed_by = "test-reviewer";
  }

  CopperCircuitCommitResult committed;
  CopperCircuitCommitStatus commit_status = copper_circuit_commit_approved(
      &arena, &base, &bundle, &committed);

  assert(commit_status == COPPER_CIRCUIT_COMMIT_OK);
  assert(committed.committed);
  assert(committed.intent.connection_count == 2u);
  assert(committed.intent.no_connect_count == 1u);
  assert(committed.intent.net_count == 1u);
  assert(strcmp(committed.intent.nets[0].purpose, "power") == 0);

  arena_destroy(&arena);
}

static void test_conflicting_candidate_is_rejected(void) {
  Arena arena;
  arena_init(&arena, 4096u);

  CopperIntentComponent components[] = {
      {.reference = "R1"},
  };
  CopperIntentNet nets[] = {
      {.name = "NET_A"}, {.name = "NET_B"},
  };
  CopperIntentConnection connections[] = {
      {.reference = "R1", .pin = "1", .net = "NET_A"},
      {.reference = "R1", .pin = "1", .net = "NET_B"},
  };
  CopperDesignIntent candidate;
  memset(&candidate, 0, sizeof(candidate));
  candidate.components = components;
  candidate.component_count = 1u;
  candidate.nets = nets;
  candidate.net_count = 2u;
  candidate.connections = connections;
  candidate.connection_count = 2u;

  CopperIntentReviewSource source = {
      .evidence_kind = COPPER_PIN_EVIDENCE_MODEL_SUGGESTION,
      .source_files_unchanged = true,
  };
  CopperDesignIntent base;
  CopperPinReviewBundle bundle;

  assert(copper_design_intent_stage_review(
             &arena, &candidate, &source, &base, &bundle, NULL) ==
         COPPER_INTENT_REVIEW_STAGE_ERR_CONFLICT);
  assert(bundle.net_proposals == NULL);
  assert(bundle.net_proposal_count == 0u);

  arena_destroy(&arena);
}

static void test_source_path_requires_hash(void) {
  Arena arena;
  arena_init(&arena, 4096u);
  CopperDesignIntent candidate;
  memset(&candidate, 0, sizeof(candidate));

  CopperIntentReviewSource source = {
      .evidence_kind = COPPER_PIN_EVIDENCE_MODEL_SUGGESTION,
      .source_path = "proposal.r3.json",
      .source_sha256 = NULL,
      .source_files_unchanged = true,
  };
  CopperDesignIntent base;
  CopperPinReviewBundle bundle;

  assert(copper_design_intent_stage_review(
             &arena, &candidate, &source, &base, &bundle, NULL) ==
         COPPER_INTENT_REVIEW_STAGE_ERR_SOURCE_EVIDENCE);

  arena_destroy(&arena);
}

int main(void) {
  test_stage_and_commit_prompt_candidate();
  test_conflicting_candidate_is_rejected();
  test_source_path_requires_hash();
  puts("circuit intent review tests: PASS");
  return 0;
}
