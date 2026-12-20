#include "circuit_commit.h"

#include "filesystem.h"

#include <string.h>

static bool text_present(const char *s) {
  if (!s)
    return false;
  while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')
    ++s;
  return *s != '\0';
}

static bool same_pin(const char *ra, const char *pa,
                     const char *rb, const char *pb) {
  return ra && pa && rb && pb &&
         strcmp(ra, rb) == 0 && strcmp(pa, pb) == 0;
}

static size_t find_component(const CopperDesignIntent *intent,
                              const char *reference) {
  if (!intent || !reference)
    return SIZE_MAX;
  for (size_t i = 0; i < intent->component_count; ++i) {
    if (intent->components[i].reference &&
        strcmp(intent->components[i].reference, reference) == 0)
      return i;
  }
  return SIZE_MAX;
}

static size_t find_net(const CopperDesignIntent *intent, const char *name) {
  if (!intent || !name)
    return SIZE_MAX;
  for (size_t i = 0; i < intent->net_count; ++i) {
    if (intent->nets[i].name && strcmp(intent->nets[i].name, name) == 0)
      return i;
  }
  return SIZE_MAX;
}

static const CopperIntentConnection *find_connection(
    const CopperDesignIntent *intent, const char *reference,
    const char *pin) {
  if (!intent)
    return NULL;
  for (size_t i = 0; i < intent->connection_count; ++i) {
    const CopperIntentConnection *c = &intent->connections[i];
    if (same_pin(c->reference, c->pin, reference, pin))
      return c;
  }
  return NULL;
}

static bool find_no_connect(const CopperDesignIntent *intent,
                            const char *reference, const char *pin) {
  if (!intent)
    return false;
  for (size_t i = 0; i < intent->no_connect_count; ++i) {
    const CopperIntentNoConnect *nc = &intent->no_connects[i];
    if (same_pin(nc->reference, nc->pin, reference, pin))
      return true;
  }
  return false;
}

static bool add_issue(CopperCircuitCommitResult *out, size_t capacity,
                      size_t index, CopperCircuitCommitIssueCode code,
                      const CopperNetProposal *proposal, const char *message) {
  if (out->issue_count >= capacity)
    return false;
  CopperCircuitCommitIssue *issue = &out->issues[out->issue_count++];
  issue->proposal_index = index;
  issue->code = code;
  issue->reference = proposal ? proposal->reference : NULL;
  issue->pin = proposal ? proposal->symbol_pin : NULL;
  issue->net_name = proposal ? proposal->net_name : NULL;
  issue->message = message;
  return true;
}

static bool verify_evidence_sources(const CopperPinReviewBundle *bundle,
                                    CopperCircuitCommitResult *out,
                                    size_t issue_capacity) {
  for (size_t i = 0; i < bundle->net_proposal_count; ++i) {
    const CopperNetProposal *proposal = &bundle->net_proposals[i];
    if (proposal->review_state != COPPER_PIN_REVIEW_APPROVED)
      continue;

    for (size_t e = 0; e < proposal->evidence_count; ++e) {
      const CopperPinEvidence *evidence = &proposal->evidence[e];
      if (!text_present(evidence->source_path))
        continue;

      if (!text_present(evidence->source_sha256)) {
        (void)add_issue(out, issue_capacity, i,
                        COPPER_CIRCUIT_COMMIT_ISSUE_SOURCE_HASH_MISSING,
                        proposal,
                        "Evidence has a source path but no captured SHA-256.");
        return false;
      }

      char actual[FS_SHA256_HEX_SIZE];
      FsStatus fs_status = fs_sha256_file_hex(evidence->source_path, actual);
      if (fs_status != FS_OK || strcmp(actual, evidence->source_sha256) != 0) {
        (void)add_issue(out, issue_capacity, i,
                        COPPER_CIRCUIT_COMMIT_ISSUE_SOURCE_CHANGED, proposal,
                        "Evidence source is missing or changed since proposal generation.");
        return false;
      }
    }
  }
  return true;
}

static bool proposal_is_duplicate_of_prior_approved(
    const CopperPinReviewBundle *bundle, size_t proposal_index,
    const CopperNetProposal *proposal) {
  for (size_t i = 0; i < proposal_index; ++i) {
    const CopperNetProposal *previous = &bundle->net_proposals[i];
    if (previous->review_state != COPPER_PIN_REVIEW_APPROVED ||
        !same_pin(previous->reference, previous->symbol_pin,
                  proposal->reference, proposal->symbol_pin))
      continue;

    if (previous->kind == proposal->kind &&
        (proposal->kind == COPPER_NET_PROPOSAL_NO_CONNECT ||
         (previous->net_name && proposal->net_name &&
          strcmp(previous->net_name, proposal->net_name) == 0)))
      return true;
  }
  return false;
}

static bool proposal_has_prior_conflict(
    const CopperDesignIntent *base,
    const CopperPinReviewBundle *bundle,
    size_t proposal_index,
    const CopperNetProposal *proposal,
    CopperCircuitCommitResult *out,
    size_t issue_capacity) {
  if (!proposal->reference || !proposal->symbol_pin ||
      find_component(base, proposal->reference) == SIZE_MAX) {
    (void)add_issue(out, issue_capacity, proposal_index,
                    COPPER_CIRCUIT_COMMIT_ISSUE_COMPONENT_MISSING,
                    proposal,
                    "Proposal reference is absent from the base design intent.");
    return true;
  }

  const CopperIntentConnection *existing =
      find_connection(base, proposal->reference, proposal->symbol_pin);
  bool existing_nc = find_no_connect(base, proposal->reference,
                                     proposal->symbol_pin);

  if (proposal->kind == COPPER_NET_PROPOSAL_ASSIGN_NET) {
    if (!text_present(proposal->net_name)) {
      (void)add_issue(out, issue_capacity, proposal_index,
                      COPPER_CIRCUIT_COMMIT_ISSUE_PROPOSAL_INVALID,
                      proposal,
                      "Net assignment proposal has no net name.");
      return true;
    }
    if (existing_nc) {
      (void)add_issue(out, issue_capacity, proposal_index,
                      COPPER_CIRCUIT_COMMIT_ISSUE_PIN_ALREADY_NO_CONNECT,
                      proposal,
                      "Pin is already explicitly marked no-connect.");
      return true;
    }
    if (existing && strcmp(existing->net, proposal->net_name) != 0) {
      (void)add_issue(out, issue_capacity, proposal_index,
                      COPPER_CIRCUIT_COMMIT_ISSUE_PIN_ASSIGNED_OTHER_NET,
                      proposal,
                      "Pin is already assigned to a different net.");
      return true;
    }
  } else if (proposal->kind == COPPER_NET_PROPOSAL_NO_CONNECT) {
    if (text_present(proposal->net_name)) {
      (void)add_issue(out, issue_capacity, proposal_index,
                      COPPER_CIRCUIT_COMMIT_ISSUE_PROPOSAL_INVALID,
                      proposal,
                      "No-connect proposal must not carry a net name.");
      return true;
    }
    if (existing) {
      (void)add_issue(out, issue_capacity, proposal_index,
                      COPPER_CIRCUIT_COMMIT_ISSUE_PIN_CONNECTED_AND_NO_CONNECT,
                      proposal,
                      "Pin is already connected to a net.");
      return true;
    }
  } else {
    (void)add_issue(out, issue_capacity, proposal_index,
                    COPPER_CIRCUIT_COMMIT_ISSUE_PROPOSAL_INVALID,
                    proposal,
                    "Unknown connectivity proposal kind.");
    return true;
  }

  /* Check earlier approved proposals in this bundle. */
  for (size_t i = 0; i < proposal_index; ++i) {
    const CopperNetProposal *previous = &bundle->net_proposals[i];
    if (previous->review_state != COPPER_PIN_REVIEW_APPROVED ||
        !same_pin(previous->reference, previous->symbol_pin,
                  proposal->reference, proposal->symbol_pin))
      continue;

    if (previous->kind != proposal->kind ||
        (proposal->kind == COPPER_NET_PROPOSAL_ASSIGN_NET &&
         (!previous->net_name ||
          strcmp(previous->net_name, proposal->net_name) != 0))) {
      (void)add_issue(out, issue_capacity, proposal_index,
                      COPPER_CIRCUIT_COMMIT_ISSUE_PIN_ASSIGNED_OTHER_NET,
                      proposal,
                      "Approved proposals in the same batch assign conflicting states to one pin.");
      return true;
    }
  }

  return false;
}

CopperCircuitCommitStatus copper_circuit_commit_approved(
    Arena *arena, const CopperDesignIntent *base,
    const CopperPinReviewBundle *bundle, CopperCircuitCommitResult *out) {
  if (!arena || !base || !bundle || !out ||
      (base->component_count && !base->components) ||
      (base->net_count && !base->nets) ||
      (base->connection_count && !base->connections) ||
      (base->no_connect_count && !base->no_connects) ||
      (bundle->net_proposal_count && !bundle->net_proposals))
    return COPPER_CIRCUIT_COMMIT_ERR_ARGUMENT;

  memset(out, 0, sizeof(*out));
  out->source_integrity_verified = false;
  out->proposals_read = bundle->net_proposal_count;

  size_t capacity = bundle->net_proposal_count + 8u;
  if (capacity < bundle->net_proposal_count ||
      capacity > SIZE_MAX / sizeof(*out->issues))
    return COPPER_CIRCUIT_COMMIT_ERR_MEMORY;

  out->issues = (CopperCircuitCommitIssue *)arena_alloc_array(
      arena, sizeof(*out->issues), capacity);
  if (!out->issues)
    return COPPER_CIRCUIT_COMMIT_ERR_MEMORY;

  for (size_t i = 0; i < bundle->net_proposal_count; ++i) {
    const CopperNetProposal *proposal = &bundle->net_proposals[i];
    if (proposal->review_state == COPPER_PIN_REVIEW_APPROVED)
      ++out->proposals_approved;
    else if (proposal->review_state == COPPER_PIN_REVIEW_PENDING)
      ++out->proposals_pending;
    else if (proposal->review_state == COPPER_PIN_REVIEW_REJECTED)
      ++out->proposals_rejected;
    else
      return COPPER_CIRCUIT_COMMIT_ERR_ARGUMENT;
  }

  if (out->proposals_approved == 0u) {
    out->intent = *base;
    out->status = (out->proposals_pending || out->proposals_rejected)
                      ? COPPER_CIRCUIT_COMMIT_PARTIAL
                      : COPPER_CIRCUIT_COMMIT_OK;
    out->committed = false;
    return out->status;
  }

  if (!bundle->source_files_unchanged) {
    out->status = COPPER_CIRCUIT_COMMIT_ERR_SOURCE_STALE;
    (void)add_issue(out, capacity, SIZE_MAX,
                    COPPER_CIRCUIT_COMMIT_ISSUE_SOURCE_CHANGED, NULL,
                    "Review bundle source-integrity state is not verified.");
    return out->status;
  }

  if (!verify_evidence_sources(bundle, out, capacity)) {
    out->status = COPPER_CIRCUIT_COMMIT_ERR_SOURCE_STALE;
    return out->status;
  }

  out->source_integrity_verified = true;

  size_t approved_assignments = 0u;
  size_t approved_ncs = 0u;

  for (size_t i = 0; i < bundle->net_proposal_count; ++i) {
    const CopperNetProposal *proposal = &bundle->net_proposals[i];
    if (proposal->review_state != COPPER_PIN_REVIEW_APPROVED)
      continue;

    if (!text_present(proposal->reviewed_by)) {
      (void)add_issue(out, capacity, i,
                      COPPER_CIRCUIT_COMMIT_ISSUE_APPROVER_MISSING,
                      proposal,
                      "An approved proposal must identify the reviewer.");
      continue;
    }

    if (proposal_has_prior_conflict(base, bundle, i, proposal,
                                    out, capacity))
      continue;

    if (proposal_is_duplicate_of_prior_approved(bundle, i, proposal)) {
      ++out->proposals_already_present;
      continue;
    }

    if (proposal->kind == COPPER_NET_PROPOSAL_ASSIGN_NET) {
      const CopperIntentConnection *existing =
          find_connection(base, proposal->reference, proposal->symbol_pin);
      if (existing && strcmp(existing->net, proposal->net_name) == 0) {
        ++out->proposals_already_present;
        continue;
      }
      ++approved_assignments;
    } else {
      if (find_no_connect(base, proposal->reference, proposal->symbol_pin)) {
        ++out->proposals_already_present;
        continue;
      }
      ++approved_ncs;
    }
  }

  if (out->issue_count != 0u) {
    out->status = COPPER_CIRCUIT_COMMIT_ERR_CONFLICT;
    return out->status;
  }

  size_t new_net_count = 0u;
  for (size_t i = 0; i < bundle->net_proposal_count; ++i) {
    const CopperNetProposal *proposal = &bundle->net_proposals[i];
    if (proposal->review_state != COPPER_PIN_REVIEW_APPROVED ||
        proposal->kind != COPPER_NET_PROPOSAL_ASSIGN_NET ||
        find_net(base, proposal->net_name) != SIZE_MAX)
      continue;

    bool seen = false;
    for (size_t j = 0; j < i; ++j) {
      const CopperNetProposal *previous = &bundle->net_proposals[j];
      if (previous->review_state == COPPER_PIN_REVIEW_APPROVED &&
          previous->kind == COPPER_NET_PROPOSAL_ASSIGN_NET &&
          previous->net_name &&
          strcmp(previous->net_name, proposal->net_name) == 0) {
        seen = true;
        break;
      }
    }
    if (!seen)
      ++new_net_count;
  }

  if (base->net_count > SIZE_MAX - new_net_count ||
      base->connection_count > SIZE_MAX - approved_assignments ||
      base->no_connect_count > SIZE_MAX - approved_ncs)
    return COPPER_CIRCUIT_COMMIT_ERR_MEMORY;

  CopperIntentNet *nets = NULL;
  CopperIntentConnection *connections = NULL;
  CopperIntentNoConnect *ncs = NULL;

  size_t total_nets = base->net_count + new_net_count;
  size_t total_connections = base->connection_count + approved_assignments;
  size_t total_ncs = base->no_connect_count + approved_ncs;

  if (total_nets) {
    nets = (CopperIntentNet *)arena_alloc_array(arena, sizeof(*nets), total_nets);
    if (!nets)
      return COPPER_CIRCUIT_COMMIT_ERR_MEMORY;
    if (base->net_count)
      memcpy(nets, base->nets, base->net_count * sizeof(*nets));
  }

  if (total_connections) {
    connections = (CopperIntentConnection *)arena_alloc_array(
        arena, sizeof(*connections), total_connections);
    if (!connections)
      return COPPER_CIRCUIT_COMMIT_ERR_MEMORY;
    if (base->connection_count)
      memcpy(connections, base->connections,
             base->connection_count * sizeof(*connections));
  }

  if (total_ncs) {
    ncs = (CopperIntentNoConnect *)arena_alloc_array(
        arena, sizeof(*ncs), total_ncs);
    if (!ncs)
      return COPPER_CIRCUIT_COMMIT_ERR_MEMORY;
    if (base->no_connect_count)
      memcpy(ncs, base->no_connects,
             base->no_connect_count * sizeof(*ncs));
  }

  size_t net_write = base->net_count;
  size_t connection_write = base->connection_count;
  size_t nc_write = base->no_connect_count;

  for (size_t i = 0; i < bundle->net_proposal_count; ++i) {
    const CopperNetProposal *proposal = &bundle->net_proposals[i];
    if (proposal->review_state != COPPER_PIN_REVIEW_APPROVED ||
        proposal_is_duplicate_of_prior_approved(bundle, i, proposal))
      continue;

    if (proposal->kind == COPPER_NET_PROPOSAL_ASSIGN_NET) {
      if (find_net(base, proposal->net_name) == SIZE_MAX) {
        bool already_added = false;
        for (size_t j = base->net_count; j < net_write; ++j) {
          if (nets[j].name && strcmp(nets[j].name, proposal->net_name) == 0) {
            already_added = true;
            break;
          }
        }
        if (!already_added) {
          CopperIntentNet *net = &nets[net_write++];
          memset(net, 0, sizeof(*net));
          net->name = proposal->net_name;
          net->purpose = proposal->purpose;
        }
      }

      const CopperIntentConnection *existing =
          find_connection(base, proposal->reference, proposal->symbol_pin);
      if (existing)
        continue;

      CopperIntentConnection *connection = &connections[connection_write++];
      memset(connection, 0, sizeof(*connection));
      connection->reference = proposal->reference;
      connection->pin = proposal->symbol_pin;
      connection->net = proposal->net_name;
    } else {
      if (find_no_connect(base, proposal->reference, proposal->symbol_pin))
        continue;
      CopperIntentNoConnect *nc = &ncs[nc_write++];
      memset(nc, 0, sizeof(*nc));
      nc->reference = proposal->reference;
      nc->pin = proposal->symbol_pin;
    }
    ++out->proposals_committed;
  }

  if (net_write != total_nets || connection_write != total_connections ||
      nc_write != total_ncs) {
    out->status = COPPER_CIRCUIT_COMMIT_ERR_CONFLICT;
    (void)add_issue(out, capacity, SIZE_MAX,
                    COPPER_CIRCUIT_COMMIT_ISSUE_PROPOSAL_INVALID, NULL,
                    "Commit counts changed during materialization; transaction was not published.");
    return out->status;
  }

  out->intent = *base;
  out->intent.nets = nets;
  out->intent.net_count = total_nets;
  out->intent.connections = connections;
  out->intent.connection_count = total_connections;
  out->intent.no_connects = ncs;
  out->intent.no_connect_count = total_ncs;

  out->nets_created = new_net_count;
  out->connections_created = approved_assignments;
  out->no_connects_created = approved_ncs;
  out->committed = out->proposals_committed != 0u;
  out->status = (out->proposals_pending || out->proposals_rejected)
                    ? COPPER_CIRCUIT_COMMIT_PARTIAL
                    : COPPER_CIRCUIT_COMMIT_OK;
  return out->status;
}

const char *copper_circuit_commit_status_name(CopperCircuitCommitStatus status) {
  switch (status) {
  case COPPER_CIRCUIT_COMMIT_OK: return "ok";
  case COPPER_CIRCUIT_COMMIT_PARTIAL: return "partial";
  case COPPER_CIRCUIT_COMMIT_ERR_ARGUMENT: return "argument";
  case COPPER_CIRCUIT_COMMIT_ERR_MEMORY: return "memory";
  case COPPER_CIRCUIT_COMMIT_ERR_SOURCE_STALE: return "source-stale";
  case COPPER_CIRCUIT_COMMIT_ERR_CONFLICT: return "conflict";
  default: return "unknown";
  }
}

const char *copper_circuit_commit_issue_name(CopperCircuitCommitIssueCode code) {
  switch (code) {
  case COPPER_CIRCUIT_COMMIT_ISSUE_APPROVAL_INCOMPLETE: return "approval-incomplete";
  case COPPER_CIRCUIT_COMMIT_ISSUE_APPROVER_MISSING: return "approver-missing";
  case COPPER_CIRCUIT_COMMIT_ISSUE_COMPONENT_MISSING: return "component-missing";
  case COPPER_CIRCUIT_COMMIT_ISSUE_PIN_ASSIGNED_OTHER_NET: return "pin-assigned-other-net";
  case COPPER_CIRCUIT_COMMIT_ISSUE_PIN_ALREADY_NO_CONNECT: return "pin-already-no-connect";
  case COPPER_CIRCUIT_COMMIT_ISSUE_PIN_CONNECTED_AND_NO_CONNECT: return "pin-connected-and-no-connect";
  case COPPER_CIRCUIT_COMMIT_ISSUE_PROPOSAL_INVALID: return "proposal-invalid";
  case COPPER_CIRCUIT_COMMIT_ISSUE_SOURCE_HASH_MISSING: return "source-hash-missing";
  case COPPER_CIRCUIT_COMMIT_ISSUE_SOURCE_CHANGED: return "source-changed";
  default: return "unknown";
  }
}
