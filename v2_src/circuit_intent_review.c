#include "circuit_intent_review.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static bool text_present(const char *text) {
  if (!text)
    return false;
  while (*text == ' ' || *text == '\t' || *text == '\r' || *text == '\n')
    ++text;
  return *text != '\0';
}

static bool same_pin(const char *a_ref, const char *a_pin,
                     const char *b_ref, const char *b_pin) {
  return a_ref && a_pin && b_ref && b_pin &&
         strcmp(a_ref, b_ref) == 0 && strcmp(a_pin, b_pin) == 0;
}

static size_t find_component(const CopperDesignIntent *intent,
                              const char *reference) {
  for (size_t i = 0; i < intent->component_count; ++i) {
    if (intent->components[i].reference &&
        strcmp(intent->components[i].reference, reference) == 0)
      return i;
  }
  return SIZE_MAX;
}

static size_t find_net(const CopperDesignIntent *intent, const char *name) {
  for (size_t i = 0; i < intent->net_count; ++i) {
    if (intent->nets[i].name && strcmp(intent->nets[i].name, name) == 0)
      return i;
  }
  return SIZE_MAX;
}

static const char *arena_copy(Arena *arena, const char *value) {
  if (!value)
    return NULL;
  size_t length = strlen(value);
  if (length == SIZE_MAX)
    return NULL;
  char *copy = (char *)arena_alloc(arena, length + 1u);
  if (!copy)
    return NULL;
  memcpy(copy, value, length + 1u);
  return copy;
}

static const char *make_raw_claim(Arena *arena, const char *reference,
                                  const char *pin, const char *net,
                                  bool no_connect) {
  const char *suffix = no_connect ? " -> NO_CONNECT" : " -> ";
  size_t a = strlen(reference);
  size_t b = strlen(pin);
  size_t c = no_connect ? 0u : strlen(net);
  size_t d = strlen(suffix);
  if (a > SIZE_MAX - b - d - c - 3u)
    return NULL;
  size_t length = a + 1u + b + d + c;
  char *raw = (char *)arena_alloc(arena, length + 1u);
  if (!raw)
    return NULL;
  int written;
  if (no_connect)
    written = snprintf(raw, length + 1u, "%s.%s%s", reference, pin,
                       suffix);
  else
    written = snprintf(raw, length + 1u, "%s.%s%s%s", reference, pin,
                       suffix, net);
  if (written < 0 || (size_t)written != length)
    return NULL;
  return raw;
}

static bool add_claim(CopperNetProposal *proposals, size_t capacity,
                      size_t *count, Arena *arena,
                      const CopperIntentReviewSource *source,
                      const char *reference, const char *pin,
                      CopperNetProposalKind kind, const char *net,
                      const char *purpose, bool net_generated) {
  if (*count >= capacity)
    return false;

  CopperPinEvidence *evidence =
      (CopperPinEvidence *)arena_alloc(arena, sizeof(*evidence));
  if (!evidence)
    return false;
  memset(evidence, 0, sizeof(*evidence));
  evidence->kind = source->evidence_kind;
  evidence->source_path = source->source_path
                              ? arena_copy(arena, source->source_path)
                              : NULL;
  evidence->source_sha256 = source->source_sha256
                                ? arena_copy(arena, source->source_sha256)
                                : NULL;
  evidence->source_row = 0u;
  evidence->source_field = arena_copy(
      arena, source->source_field ? source->source_field
                                  : (kind == COPPER_NET_PROPOSAL_NO_CONNECT
                                         ? "design.no_connects"
                                         : "design.connections"));
  evidence->raw_value = make_raw_claim(
      arena, reference, pin, net, kind == COPPER_NET_PROPOSAL_NO_CONNECT);

  if ((source->source_path && !evidence->source_path) ||
      (source->source_sha256 && !evidence->source_sha256) ||
      !evidence->source_field || !evidence->raw_value)
    return false;

  CopperNetProposal *proposal = &proposals[*count];
  memset(proposal, 0, sizeof(*proposal));
  proposal->reference = reference;
  proposal->symbol_pin = pin;
  proposal->kind = kind;
  proposal->net_name = net;
  proposal->purpose = purpose;
  proposal->net_name_generated = net_generated;
  proposal->evidence = evidence;
  proposal->evidence_count = 1u;
  proposal->review_state = COPPER_PIN_REVIEW_PENDING;
  ++*count;
  return true;
}

CopperIntentReviewStageStatus copper_design_intent_stage_review(
    Arena *arena, const CopperDesignIntent *candidate,
    const CopperIntentReviewSource *source,
    CopperDesignIntent *base_out, CopperPinReviewBundle *bundle_out,
    CopperIntentReviewStageReport *report_out) {
  if (!arena || !candidate || !source || !base_out || !bundle_out ||
      (candidate->component_count && !candidate->components) ||
      (candidate->net_count && !candidate->nets) ||
      (candidate->connection_count && !candidate->connections) ||
      (candidate->no_connect_count && !candidate->no_connects))
    return COPPER_INTENT_REVIEW_STAGE_ERR_ARGUMENT;

  memset(base_out, 0, sizeof(*base_out));
  memset(bundle_out, 0, sizeof(*bundle_out));
  if (report_out)
    memset(report_out, 0, sizeof(*report_out));

  if (source->source_path && !text_present(source->source_sha256))
    return COPPER_INTENT_REVIEW_STAGE_ERR_SOURCE_EVIDENCE;

  if (candidate->connection_count >
      SIZE_MAX - candidate->no_connect_count)
    return COPPER_INTENT_REVIEW_STAGE_ERR_MEMORY;

  const size_t capacity =
      candidate->connection_count + candidate->no_connect_count;
  if (capacity > SIZE_MAX / sizeof(CopperNetProposal))
    return COPPER_INTENT_REVIEW_STAGE_ERR_MEMORY;

  CopperNetProposal *proposals = capacity
      ? (CopperNetProposal *)arena_alloc_array(
            arena, sizeof(*proposals), capacity)
      : NULL;
  if (capacity && !proposals)
    return COPPER_INTENT_REVIEW_STAGE_ERR_MEMORY;

  CopperIntentReviewStageReport report = {0};
  report.connections_read = candidate->connection_count;
  report.no_connects_read = candidate->no_connect_count;

  size_t proposal_count = 0u;

  for (size_t i = 0; i < candidate->connection_count; ++i) {
    const CopperIntentConnection *connection = &candidate->connections[i];
    if (!text_present(connection->reference) ||
        !text_present(connection->pin) || !text_present(connection->net) ||
        find_component(candidate, connection->reference) == SIZE_MAX ||
        find_net(candidate, connection->net) == SIZE_MAX)
      return COPPER_INTENT_REVIEW_STAGE_ERR_CONFLICT;

    for (size_t j = 0; j < i; ++j) {
      const CopperIntentConnection *previous = &candidate->connections[j];
      if (!same_pin(previous->reference, previous->pin,
                    connection->reference, connection->pin))
        continue;
      if (strcmp(previous->net, connection->net) != 0)
        return COPPER_INTENT_REVIEW_STAGE_ERR_CONFLICT;
      ++report.duplicate_connections_collapsed;
      goto next_connection;
    }

    for (size_t j = 0; j < candidate->no_connect_count; ++j) {
      const CopperIntentNoConnect *nc = &candidate->no_connects[j];
      if (same_pin(nc->reference, nc->pin,
                   connection->reference, connection->pin))
        return COPPER_INTENT_REVIEW_STAGE_ERR_CONFLICT;
    }

    {
      size_t net_index = find_net(candidate, connection->net);
      const CopperIntentNet *net = &candidate->nets[net_index];
      if (!add_claim(proposals, capacity, &proposal_count, arena, source,
                     connection->reference, connection->pin,
                     COPPER_NET_PROPOSAL_ASSIGN_NET, connection->net,
                     net->purpose, false))
        return COPPER_INTENT_REVIEW_STAGE_ERR_MEMORY;
    }

  next_connection:
    ;
  }

  for (size_t i = 0; i < candidate->no_connect_count; ++i) {
    const CopperIntentNoConnect *nc = &candidate->no_connects[i];
    if (!text_present(nc->reference) || !text_present(nc->pin) ||
        find_component(candidate, nc->reference) == SIZE_MAX)
      return COPPER_INTENT_REVIEW_STAGE_ERR_CONFLICT;

    for (size_t j = 0; j < i; ++j) {
      const CopperIntentNoConnect *previous = &candidate->no_connects[j];
      if (same_pin(previous->reference, previous->pin,
                   nc->reference, nc->pin)) {
        ++report.duplicate_no_connects_collapsed;
        goto next_no_connect;
      }
    }

    for (size_t j = 0; j < candidate->connection_count; ++j) {
      const CopperIntentConnection *connection =
          &candidate->connections[j];
      if (same_pin(connection->reference, connection->pin,
                   nc->reference, nc->pin))
        return COPPER_INTENT_REVIEW_STAGE_ERR_CONFLICT;
    }

    if (!add_claim(proposals, capacity, &proposal_count, arena, source,
                   nc->reference, nc->pin,
                   COPPER_NET_PROPOSAL_NO_CONNECT, NULL, NULL, false))
      return COPPER_INTENT_REVIEW_STAGE_ERR_MEMORY;

  next_no_connect:
    ;
  }

  CopperDesignIntent base = *candidate;
  base.connections = NULL;
  base.connection_count = 0u;
  base.no_connects = NULL;
  base.no_connect_count = 0u;

  CopperPinReviewBundle bundle = {0};
  bundle.net_proposals = proposals;
  bundle.net_proposal_count = proposal_count;
  bundle.source_files_unchanged = source->source_files_unchanged;
  bundle.all_proposals_reviewed = proposal_count == 0u;

  report.proposals_created = proposal_count;

  *base_out = base;
  *bundle_out = bundle;
  if (report_out)
    *report_out = report;

  return COPPER_INTENT_REVIEW_STAGE_OK;
}

const char *copper_intent_review_stage_status_name(
    CopperIntentReviewStageStatus status) {
  switch (status) {
  case COPPER_INTENT_REVIEW_STAGE_OK:
    return "ok";
  case COPPER_INTENT_REVIEW_STAGE_ERR_ARGUMENT:
    return "argument";
  case COPPER_INTENT_REVIEW_STAGE_ERR_MEMORY:
    return "memory";
  case COPPER_INTENT_REVIEW_STAGE_ERR_CONFLICT:
    return "conflict";
  case COPPER_INTENT_REVIEW_STAGE_ERR_SOURCE_EVIDENCE:
    return "source-evidence";
  default:
    return "unknown";
  }
}
