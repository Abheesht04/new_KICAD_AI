#ifdef NDEBUG
#undef NDEBUG
#endif
#include "circuit_commit.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static CopperPinEvidence test_evidence(void) {
  CopperPinEvidence evidence;
  memset(&evidence, 0, sizeof(evidence));
  evidence.kind = COPPER_PIN_EVIDENCE_USER_ENTRY;
  evidence.source_field = "review";
  evidence.raw_value = "explicitly approved in test";
  return evidence;
}

static CopperDesignIntent base_intent(CopperIntentComponent *components) {
  CopperDesignIntent intent;
  memset(&intent, 0, sizeof(intent));
  intent.schema_version = COPPER_DESIGN_INTENT_VERSION;
  intent.design_id = "commit-test";
  intent.name = "Commit test";
  intent.components = components;
  intent.component_count = 2u;
  return intent;
}

static void test_approved_proposals_commit_atomically(void) {
  Arena arena;
  arena_init(&arena, 4096u);

  CopperIntentComponent components[] = {
      {.reference = "R1", .value = "10k", .kind = "resistor"},
      {.reference = "J1", .value = "Conn_01x02", .kind = "connector"},
  };
  CopperDesignIntent base = base_intent(components);
  CopperPinEvidence evidence = test_evidence();

  CopperNetProposal proposals[] = {
      {.reference = "R1", .symbol_pin = "2",
       .kind = COPPER_NET_PROPOSAL_ASSIGN_NET,
       .net_name = "SIGNAL_OUT", .purpose = "signal",
       .evidence = &evidence, .evidence_count = 1u,
       .review_state = COPPER_PIN_REVIEW_APPROVED,
       .reviewed_by = "human-reviewer"},
      {.reference = "J1", .symbol_pin = "1",
       .kind = COPPER_NET_PROPOSAL_ASSIGN_NET,
       .net_name = "SIGNAL_OUT", .purpose = "signal",
       .evidence = &evidence, .evidence_count = 1u,
       .review_state = COPPER_PIN_REVIEW_APPROVED,
       .reviewed_by = "human-reviewer"},
      {.reference = "J1", .symbol_pin = "2",
       .kind = COPPER_NET_PROPOSAL_NO_CONNECT,
       .evidence = &evidence, .evidence_count = 1u,
       .review_state = COPPER_PIN_REVIEW_APPROVED,
       .reviewed_by = "human-reviewer"},
  };
  CopperPinReviewBundle bundle = {
      .net_proposals = proposals,
      .net_proposal_count = 3u,
      .source_files_unchanged = true,
      .all_proposals_reviewed = true,
  };

  CopperCircuitCommitResult result;
  CopperCircuitCommitStatus status = copper_circuit_commit_approved(
      &arena, &base, &bundle, &result);

  assert(status == COPPER_CIRCUIT_COMMIT_OK);
  assert(result.committed);
  assert(result.source_integrity_verified);
  assert(result.proposals_approved == 3u);
  assert(result.proposals_committed == 3u);
  assert(result.nets_created == 1u);
  assert(result.connections_created == 2u);
  assert(result.no_connects_created == 1u);
  assert(result.intent.net_count == 1u);
  assert(result.intent.connection_count == 2u);
  assert(result.intent.no_connect_count == 1u);
  assert(strcmp(result.intent.nets[0].name, "SIGNAL_OUT") == 0);
  assert(strcmp(result.intent.nets[0].purpose, "signal") == 0);

  /* Commit is idempotent when the same approved bundle is replayed. */
  CopperCircuitCommitResult replay;
  status = copper_circuit_commit_approved(
      &arena, &result.intent, &bundle, &replay);
  assert(status == COPPER_CIRCUIT_COMMIT_OK);
  assert(!replay.committed);
  assert(replay.proposals_already_present == 3u);
  assert(replay.intent.net_count == 1u);
  assert(replay.intent.connection_count == 2u);
  assert(replay.intent.no_connect_count == 1u);

  arena_destroy(&arena);
}

static void test_pending_proposals_are_not_committed(void) {
  Arena arena;
  arena_init(&arena, 4096u);

  CopperIntentComponent components[] = {
      {.reference = "R1"}, {.reference = "J1"},
  };
  CopperDesignIntent base = base_intent(components);
  CopperNetProposal proposal;
  memset(&proposal, 0, sizeof(proposal));
  proposal.reference = "R1";
  proposal.symbol_pin = "1";
  proposal.kind = COPPER_NET_PROPOSAL_ASSIGN_NET;
  proposal.net_name = "UNREVIEWED";
  proposal.review_state = COPPER_PIN_REVIEW_PENDING;
  CopperPinReviewBundle bundle = {
      .net_proposals = &proposal,
      .net_proposal_count = 1u,
      .source_files_unchanged = true,
  };

  CopperCircuitCommitResult result;
  CopperCircuitCommitStatus status = copper_circuit_commit_approved(
      &arena, &base, &bundle, &result);

  assert(status == COPPER_CIRCUIT_COMMIT_PARTIAL);
  assert(!result.committed);
  assert(result.proposals_pending == 1u);
  assert(result.intent.net_count == 0u);
  assert(result.intent.connection_count == 0u);

  arena_destroy(&arena);
}

static void test_conflict_aborts_entire_commit(void) {
  Arena arena;
  arena_init(&arena, 4096u);

  CopperIntentComponent components[] = {
      {.reference = "R1"}, {.reference = "J1"},
  };
  CopperIntentNet nets[] = {{.name = "EXISTING"}};
  CopperIntentConnection existing[] = {
      {.reference = "R1", .pin = "1", .net = "EXISTING"},
  };
  CopperDesignIntent base = base_intent(components);
  base.nets = nets;
  base.net_count = 1u;
  base.connections = existing;
  base.connection_count = 1u;

  CopperPinEvidence evidence = test_evidence();
  CopperNetProposal proposals[] = {
      {.reference = "J1", .symbol_pin = "1",
       .kind = COPPER_NET_PROPOSAL_ASSIGN_NET, .net_name = "NEW",
       .evidence = &evidence, .evidence_count = 1u,
       .review_state = COPPER_PIN_REVIEW_APPROVED,
       .reviewed_by = "reviewer"},
      {.reference = "R1", .symbol_pin = "1",
       .kind = COPPER_NET_PROPOSAL_ASSIGN_NET, .net_name = "OTHER",
       .evidence = &evidence, .evidence_count = 1u,
       .review_state = COPPER_PIN_REVIEW_APPROVED,
       .reviewed_by = "reviewer"},
  };
  CopperPinReviewBundle bundle = {
      .net_proposals = proposals,
      .net_proposal_count = 2u,
      .source_files_unchanged = true,
  };

  CopperCircuitCommitResult result;
  CopperCircuitCommitStatus status = copper_circuit_commit_approved(
      &arena, &base, &bundle, &result);

  assert(status == COPPER_CIRCUIT_COMMIT_ERR_CONFLICT);
  assert(!result.committed);
  assert(result.issue_count > 0u);
  assert(base.net_count == 1u);
  assert(base.connection_count == 1u);

  arena_destroy(&arena);
}

static void test_approved_requires_reviewer(void) {
  Arena arena;
  arena_init(&arena, 4096u);
  CopperIntentComponent components[] = {
      {.reference = "R1"}, {.reference = "J1"},
  };
  CopperDesignIntent base = base_intent(components);
  CopperNetProposal proposal;
  memset(&proposal, 0, sizeof(proposal));
  proposal.reference = "R1";
  proposal.symbol_pin = "1";
  proposal.kind = COPPER_NET_PROPOSAL_ASSIGN_NET;
  proposal.net_name = "NET_A";
  proposal.review_state = COPPER_PIN_REVIEW_APPROVED;
  CopperPinReviewBundle bundle = {
      .net_proposals = &proposal,
      .net_proposal_count = 1u,
      .source_files_unchanged = true,
  };
  CopperCircuitCommitResult result;
  CopperCircuitCommitStatus status = copper_circuit_commit_approved(
      &arena, &base, &bundle, &result);
  assert(status == COPPER_CIRCUIT_COMMIT_ERR_CONFLICT);
  assert(!result.committed);
  assert(result.issue_count == 1u);

  arena_destroy(&arena);
}

int main(void) {
  test_approved_proposals_commit_atomically();
  test_pending_proposals_are_not_committed();
  test_conflict_aborts_entire_commit();
  test_approved_requires_reviewer();
  puts("circuit commit tests: PASS");
  return 0;
}
