#include "part_companion_verify.h"

#include "g2_types.h"

#include <stdint.h>
#include <string.h>

static bool source_is_verified(const PartSource *source) {
  return source && source->status == PART_SOURCE_VERIFIED && source->url &&
         source->url[0] && source->document && source->document[0] &&
         source->verified_by && source->verified_by[0] && source->verified_on &&
         source->verified_on[0];
}

static const char *find_pin_net(const CopperDesignIntent *intent,
                                const char *reference, const char *pin,
                                bool *ambiguous) {
  const char *found_net = NULL;
  bool found = false;

  if (ambiguous)
    *ambiguous = false;

  if (!intent || !reference || !pin)
    return NULL;

  for (size_t i = 0; i < intent->connection_count; ++i) {
    const CopperIntentConnection *connection = &intent->connections[i];

    if (!connection->reference || !connection->pin || !connection->net)
      continue;

    if (strcmp(connection->reference, reference) != 0 ||
        strcmp(connection->pin, pin) != 0)
      continue;

    if (found) {
      if (ambiguous)
        *ambiguous = true;
      return NULL;
    }

    found = true;
    found_net = connection->net;
  }

  return found ? found_net : NULL;
}

static bool part_has_symbol_pin(const PartRecord *part, const char *pin) {
  if (!part || !part->pins || !pin)
    return false;

  for (size_t i = 0; i < part->pin_count; ++i) {
    if (part->pins[i].symbol_pin && strcmp(part->pins[i].symbol_pin, pin) == 0)
      return true;
  }

  return false;
}

static void add_issue(PartCompanionVerifyResult *out,
                      PartCompanionIssueSeverity severity, const char *rule_id,
                      const char *reason_code, const char *owner,
                      const char *requirement, const char *companion,
                      const char *anchor_pin, const char *net,
                      const char *message) {
  if (!out)
    return;

  if (out->issue_count >= out->issue_capacity) {
    ++out->dropped_issue_count;
    out->complete = false;
    return;
  }

  PartCompanionVerifyIssue *issue = &out->issues[out->issue_count++];

  issue->severity = severity;
  issue->rule_id = rule_id;
  issue->reason_code = reason_code;
  issue->owner_reference = owner;
  issue->requirement_id = requirement;
  issue->companion_reference = companion;
  issue->anchor_symbol_pin = anchor_pin;
  issue->net = net;
  issue->message = message;

  switch (severity) {
  case PART_COMPANION_ISSUE_INFO:
    ++out->pass_count;
    break;
  case PART_COMPANION_ISSUE_WARNING:
    ++out->warning_count;
    break;
  case PART_COMPANION_ISSUE_FAILURE:
    ++out->fail_count;
    break;
  case PART_COMPANION_ISSUE_GAP:
    ++out->unverified_count;
    break;
  }
}

static bool candidate_rating_usable(const PartRecord *part,
                                    const PartCompanionRequirement *requirement,
                                    bool *uncertain) {
  const PartRating *rating;

  if (uncertain)
    *uncertain = false;

  if (!part || !requirement)
    return false;

  rating =
      part_record_find_rating(part, requirement->rating, PART_BOUND_MINIMUM);

  if (!rating) {
    if (uncertain)
      *uncertain = true;
    return false;
  }

  if (rating->unit != requirement->unit) {
    if (uncertain)
      *uncertain = true;
    return false;
  }

  if (!source_is_verified(&rating->source)) {
    if (uncertain)
      *uncertain = true;
    return false;
  }

  return rating->value >= requirement->minimum_value;
}

static bool candidate_satisfies_net_relation(
    const CopperDesignIntent *intent, const CopperIntentComponent *owner,
    const PartRecord *owner_part, const PartRecord *candidate_part,
    const CopperIntentComponent *candidate,
    const PartCompanionRequirement *requirement, const char *anchor_net) {
  bool ambiguous = false;

  if (!intent || !owner || !owner_part || !candidate || !candidate_part ||
      !requirement || !anchor_net)
    return false;

  if (requirement->net_relation != PART_COMPANION_NET_SAME_AS_ANCHOR)
    return false;

  const char *companion_net =
      find_pin_net(intent, candidate->reference,
                   requirement->companion_symbol_pin, &ambiguous);

  if (ambiguous || !companion_net || strcmp(anchor_net, companion_net) != 0)
    return false;

  if (requirement->return_anchor_symbol_pin) {
    if (!part_has_symbol_pin(owner_part,
                             requirement->return_anchor_symbol_pin) ||
        !part_has_symbol_pin(candidate_part,
                             requirement->return_companion_symbol_pin))
      return false;

    const char *owner_return_net =
        find_pin_net(intent, owner->reference,
                     requirement->return_anchor_symbol_pin, &ambiguous);

    if (ambiguous || !owner_return_net ||
        strcmp(anchor_net, owner_return_net) == 0)
      return false;

    const char *candidate_return_net =
        find_pin_net(intent, candidate->reference,
                     requirement->return_companion_symbol_pin, &ambiguous);

    if (ambiguous || !candidate_return_net ||
        strcmp(owner_return_net, candidate_return_net) != 0)
      return false;
  }

  return true;
}

typedef enum CompanionPadLookupStatus {
  COMPANION_PAD_LOOKUP_FOUND = 0,
  COMPANION_PAD_LOOKUP_DNP,
  COMPANION_PAD_LOOKUP_UNAVAILABLE,
  COMPANION_PAD_LOOKUP_INVALID
} CompanionPadLookupStatus;

static const char *part_footprint_pad_for_symbol_pin(
    const PartRecord *part, const char *symbol_pin, bool *ambiguous) {
  const char *footprint_pad = NULL;
  size_t matches = 0u;

  if (ambiguous)
    *ambiguous = false;
  if (!part || !part->pins || !symbol_pin)
    return NULL;

  for (size_t i = 0; i < part->pin_count; ++i) {
    const PartPinMap *mapping = &part->pins[i];
    if (!mapping->symbol_pin ||
        strcmp(mapping->symbol_pin, symbol_pin) != 0)
      continue;
    ++matches;
    if (!mapping->footprint_pad || !mapping->footprint_pad[0])
      continue;
    footprint_pad = mapping->footprint_pad;
  }

  if (matches != 1u || !footprint_pad) {
    if (ambiguous && matches > 1u)
      *ambiguous = true;
    return NULL;
  }
  return footprint_pad;
}

static CompanionPadLookupStatus board_pin_position(
    const Board *board, const char *reference, const PartRecord *part,
    const char *symbol_pin, G2Point *out_position) {
  if (!board || !reference || !part || !symbol_pin || !out_position ||
      (board->footprint_count && !board->footprints) ||
      (board->pad_count && !board->pads))
    return COMPANION_PAD_LOOKUP_INVALID;

  size_t footprint_index = SIZE_MAX;
  for (size_t i = 0; i < board->footprint_count; ++i) {
    const BoardFootprint *footprint = &board->footprints[i];
    if (!footprint->reference ||
        strcmp(footprint->reference, reference) != 0)
      continue;
    if (footprint_index != SIZE_MAX)
      return COMPANION_PAD_LOOKUP_UNAVAILABLE;
    footprint_index = i;
  }

  if (footprint_index == SIZE_MAX)
    return COMPANION_PAD_LOOKUP_UNAVAILABLE;

  const BoardFootprint *footprint = &board->footprints[footprint_index];
  if (footprint->dnp)
    return COMPANION_PAD_LOOKUP_DNP;
  if (!footprint->placed)
    return COMPANION_PAD_LOOKUP_UNAVAILABLE;

  bool mapping_ambiguous = false;
  const char *footprint_pad = part_footprint_pad_for_symbol_pin(
      part, symbol_pin, &mapping_ambiguous);
  if (!footprint_pad || mapping_ambiguous)
    return COMPANION_PAD_LOOKUP_UNAVAILABLE;

  if ((size_t)footprint->first_pad > board->pad_count ||
      (size_t)footprint->pad_count >
          board->pad_count - (size_t)footprint->first_pad)
    return COMPANION_PAD_LOOKUP_INVALID;

  const BoardPad *found_pad = NULL;
  for (size_t i = footprint->first_pad;
       i < (size_t)footprint->first_pad + footprint->pad_count; ++i) {
    const BoardPad *pad = &board->pads[i];
    if (pad->footprint != footprint_index || !pad->number ||
        strcmp(pad->number, footprint_pad) != 0)
      continue;
    if (found_pad)
      return COMPANION_PAD_LOOKUP_UNAVAILABLE;
    found_pad = pad;
  }

  if (!found_pad)
    return COMPANION_PAD_LOOKUP_UNAVAILABLE;

  uint64_t zero_distance = 0u;
  if (g2_distance_squared(found_pad->pos, found_pad->pos,
                          &zero_distance) != G2_OK)
    return COMPANION_PAD_LOOKUP_INVALID;

  *out_position = found_pad->pos;
  return COMPANION_PAD_LOOKUP_FOUND;
}

static PartCompanionVerifyStatus part_companion_verify_impl(
    Arena *arena, const CopperDesignIntent *intent,
    const CopperIntentResolution *resolution, const Board *placed_board,
    PartCompanionVerifyResult *out);

static PartCompanionVerifyStatus
finalize_result(PartCompanionVerifyResult *out) {
  if (out->dropped_issue_count != 0u) {
    out->complete = false;
    out->connectivity_passed = false;
  }

  if (out->fail_count != 0u) {
    out->status = PART_COMPANION_VERIFY_FAIL;
  } else if (out->unverified_count != 0u || !out->complete) {
    out->status = PART_COMPANION_VERIFY_UNVERIFIED;
  } else {
    out->status = PART_COMPANION_VERIFY_PASS;
  }

  out->passed = out->status == PART_COMPANION_VERIFY_PASS;

  return out->status;
}

static PartCompanionVerifyStatus part_companion_verify_impl(
    Arena *arena, const CopperDesignIntent *intent,
    const CopperIntentResolution *resolution, const Board *placed_board,
    PartCompanionVerifyResult *out) {
  size_t capacity = 8u;

  if (out)
    memset(out, 0, sizeof(*out));

  if (!arena || !intent || !resolution || !out ||
      intent->component_count != resolution->component_count ||
      (intent->component_count && !intent->components) ||
      (resolution->component_count && !resolution->components) ||
      (intent->connection_count && !intent->connections) ||
      (placed_board &&
       ((placed_board->footprint_count && !placed_board->footprints) ||
        (placed_board->pad_count && !placed_board->pads))))
    return PART_COMPANION_VERIFY_ERR_ARGUMENT;

  if (resolution && resolution->component_count > SIZE_MAX - capacity)
    return PART_COMPANION_VERIFY_ERR_MEMORY;

  capacity += resolution->component_count;

  /*
   * Conservative issue capacity:
   * one metadata issue per component,
   * one requirement result and one placement result
   * per requirement.
   */
  for (size_t i = 0; i < resolution->component_count; ++i) {
    const CopperIntentResolvedComponent *resolved = &resolution->components[i];

    if (!resolved->selected || !resolved->selected->part)
      continue;

    const PartRecord *part = resolved->selected->part;

    if (part->companion_requirement_count > (SIZE_MAX - capacity) / 2u)
      return PART_COMPANION_VERIFY_ERR_MEMORY;

    capacity += part->companion_requirement_count * 2u;
    if (capacity == SIZE_MAX)
      return PART_COMPANION_VERIFY_ERR_MEMORY;
  }

  out->issues = arena_alloc_array(arena, sizeof(*out->issues), capacity);

  if (!out->issues)
    return PART_COMPANION_VERIFY_ERR_MEMORY;

  memset(out->issues, 0, capacity * sizeof(*out->issues));

  out->issue_capacity = capacity;
  out->complete = true;
  out->connectivity_passed = true;
  out->placement_verified = true;

  for (size_t oi = 0; oi < intent->component_count; ++oi) {
    const CopperIntentComponent *owner = &intent->components[oi];

    if (!owner->reference || !owner->reference[0]) {
      out->connectivity_passed = false;
      add_issue(out, PART_COMPANION_ISSUE_FAILURE,
                "companion.owner_reference", "OWNER_REFERENCE_MISSING",
                NULL, NULL, NULL, NULL, NULL,
                "Owner component has no usable reference designator.");
      continue;
    }

    const CopperIntentResolvedComponent *owner_resolved =
        &resolution->components[oi];

    if (!owner_resolved->selected || !owner_resolved->selected->part) {

      out->connectivity_passed = false;

      add_issue(out, PART_COMPANION_ISSUE_GAP, "companion.owner_resolution",
                "OWNER_PART_UNRESOLVED", owner->reference, NULL, NULL, NULL,
                NULL,
                "Cannot evaluate companion requirements without a resolved "
                "owner part.");

      continue;
    }

    const PartRecord *owner_part = owner_resolved->selected->part;

    if (!part_record_companion_requirements_verified(owner_part)) {

      out->connectivity_passed = false;
      /* Unknown or partial metadata may hide placement requirements too. */
      out->placement_verified = false;

      const char *reason = owner_part->companion_metadata_status ==
                                   PART_COMPANION_METADATA_PARTIAL
                               ? "COMPANION_METADATA_PARTIAL"
                           : owner_part->companion_metadata_status ==
                                   PART_COMPANION_METADATA_COMPLETE_VERIFIED
                               ? "COMPANION_METADATA_PROVENANCE_MISSING"
                           : owner_part->companion_metadata_status ==
                                   PART_COMPANION_METADATA_COMPLETE_UNVERIFIED
                               ? "COMPANION_METADATA_UNVERIFIED"
                               : "COMPANION_METADATA_UNKNOWN";

      add_issue(out, PART_COMPANION_ISSUE_GAP,
                "companion.metadata_completeness", reason, owner->reference,
                NULL, NULL, NULL, NULL,
                "The catalogue does not establish a complete, human-verified "
                "companion requirement list.");
    }

    if (owner_part->companion_requirement_count &&
        !owner_part->companion_requirements) {

      out->connectivity_passed = false;

      add_issue(
          out, PART_COMPANION_ISSUE_FAILURE, "companion.requirement_storage",
          "REQUIREMENT_ARRAY_MISSING", owner->reference, NULL, NULL, NULL, NULL,
          "Companion requirement count is non-zero but its array is missing.");

      continue;
    }

    for (size_t ri = 0; ri < owner_part->companion_requirement_count; ++ri) {

      const PartCompanionRequirement *requirement =
          &owner_part->companion_requirements[ri];

      bool requirement_verified = source_is_verified(&requirement->source);

      bool anchor_ambiguous = false;

      if (!part_has_symbol_pin(owner_part, requirement->anchor_symbol_pin)) {
        out->connectivity_passed = false;
        ++out->missing_requirement_count;
        add_issue(out, PART_COMPANION_ISSUE_FAILURE,
                  "companion.anchor_pin_mapping", "ANCHOR_PIN_NOT_IN_PART",
                  owner->reference, requirement->id, NULL,
                  requirement->anchor_symbol_pin, NULL,
                  "The required anchor pin is absent from the owner's resolved part pin map.");
        continue;
      }

      const char *anchor_net =
          find_pin_net(intent, owner->reference, requirement->anchor_symbol_pin,
                       &anchor_ambiguous);

      if (anchor_ambiguous || !anchor_net) {
        out->connectivity_passed = false;
        ++out->unverified_requirement_count;

        add_issue(
            out,
            requirement_verified ? PART_COMPANION_ISSUE_FAILURE
                                 : PART_COMPANION_ISSUE_GAP,
            "companion.anchor_connection",
            anchor_ambiguous ? "ANCHOR_PIN_AMBIGUOUS"
                             : "ANCHOR_PIN_NOT_CONNECTED",
            owner->reference, requirement->id, NULL,
            requirement->anchor_symbol_pin, NULL,
            "The required anchor pin is not assigned unambiguously to a net.");

        continue;
      }

      size_t satisfied_count = 0u;
      size_t logical_satisfied_count = 0u;
      bool uncertain_candidate = false;
      bool placement_uncertain = false;
      bool placement_too_far = false;
      bool anchor_position_loaded = false;
      G2Point anchor_position = {0, 0};
      CompanionPadLookupStatus anchor_lookup =
          COMPANION_PAD_LOOKUP_UNAVAILABLE;
      const char *first_match = NULL;

      for (size_t ci = 0; ci < intent->component_count; ++ci) {

        const CopperIntentComponent *candidate = &intent->components[ci];

        if (!candidate->reference || !candidate->reference[0]) {
          uncertain_candidate = true;
          continue;
        }

        if (strcmp(candidate->reference, owner->reference) == 0)
          continue;

        const CopperIntentResolvedComponent *candidate_resolved =
            &resolution->components[ci];

        if (!candidate_resolved->selected ||
            !candidate_resolved->selected->part)
          continue;

        const PartRecord *candidate_part = candidate_resolved->selected->part;

        if (candidate_part->kind != requirement->kind)
          continue;

        if (!part_has_symbol_pin(candidate_part,
                                 requirement->companion_symbol_pin))
          continue;

        bool rating_uncertain = false;

        if (!candidate_rating_usable(candidate_part, requirement,
                                     &rating_uncertain)) {

          if (rating_uncertain)
            uncertain_candidate = true;

          continue;
        }

        /*
         * Require verified candidate identity as well as
         * a verified minimum electrical rating.
         */
        if (!source_is_verified(&candidate_part->identity_source)) {

          uncertain_candidate = true;
          continue;
        }

        if (!candidate_satisfies_net_relation(
                intent, owner, owner_part, candidate_part, candidate,
                requirement, anchor_net))
          continue;

        ++logical_satisfied_count;
        if (!first_match)
          first_match = candidate->reference;

        if (requirement->max_distance_nm > 0 && placed_board) {
          if (!anchor_position_loaded) {
            anchor_lookup = board_pin_position(
                placed_board, owner->reference, owner_part,
                requirement->anchor_symbol_pin, &anchor_position);
            anchor_position_loaded = true;
          }

          if (anchor_lookup != COMPANION_PAD_LOOKUP_FOUND) {
            placement_uncertain = true;
            continue;
          }

          G2Point candidate_position;
          CompanionPadLookupStatus candidate_lookup = board_pin_position(
              placed_board, candidate->reference, candidate_part,
              requirement->companion_symbol_pin, &candidate_position);

          if (candidate_lookup == COMPANION_PAD_LOOKUP_DNP)
            continue;
          if (candidate_lookup != COMPANION_PAD_LOOKUP_FOUND) {
            placement_uncertain = true;
            continue;
          }

          G2Order distance_order = G2_ORDER_GREATER;
          G2Status distance_status = g2_compare_distance(
              anchor_position, candidate_position,
              requirement->max_distance_nm, &distance_order);

          if (distance_status != G2_OK) {
            placement_uncertain = true;
            continue;
          }
          if (distance_order == G2_ORDER_GREATER) {
            placement_too_far = true;
            continue;
          }
        }

        ++satisfied_count;
      }

      if (satisfied_count < requirement->minimum_count) {

        out->connectivity_passed = false;
        ++out->missing_requirement_count;

        bool verified_missing = requirement_verified && !uncertain_candidate &&
                                !placement_uncertain;

        if (verified_missing && placed_board &&
            requirement->max_distance_nm > 0 && placement_too_far &&
            logical_satisfied_count >= requirement->minimum_count) {
          add_issue(
              out, PART_COMPANION_ISSUE_FAILURE,
              "companion.placement_distance",
              "COMPANION_PLACEMENT_DISTANCE_EXCEEDED", owner->reference,
              requirement->id, first_match, requirement->anchor_symbol_pin,
              anchor_net,
              "A logically valid companion exists, but its mapped PCB pad is "
              "farther from the owner pad than the verified maximum distance.");
        } else if (verified_missing) {
          add_issue(
              out, PART_COMPANION_ISSUE_FAILURE, "companion.required_component",
              "REQUIRED_COMPANION_MISSING", owner->reference, requirement->id,
              NULL, requirement->anchor_symbol_pin, anchor_net,
              "The required number of verified, correctly connected and "
              "physically qualified companion components is missing.");
        } else {
          ++out->unverified_requirement_count;
          out->placement_verified = false;

          add_issue(
              out, PART_COMPANION_ISSUE_GAP,
              placed_board && requirement->max_distance_nm > 0
                  ? "companion.placement_distance"
                  : "companion.required_component",
              placed_board && requirement->max_distance_nm > 0
                  ? "PLACEMENT_COORDINATES_UNAVAILABLE"
                  : "COMPANION_SELECTION_UNVERIFIED",
              owner->reference, requirement->id, NULL,
              requirement->anchor_symbol_pin, anchor_net,
              placed_board && requirement->max_distance_nm > 0
                  ? "The board does not provide an unambiguous placed owner "
                    "and companion pad mapping for the distance check."
                  : "Available components cannot conclusively satisfy this "
                    "requirement because candidate ratings or provenance are "
                    "incomplete.");
        }

        continue;
      }

      if (!requirement_verified) {
        out->connectivity_passed = false;
        out->placement_verified = false;
        ++out->unverified_requirement_count;

        add_issue(out, PART_COMPANION_ISSUE_GAP, "companion.requirement_source",
                  "REQUIREMENT_SOURCE_UNVERIFIED", owner->reference,
                  requirement->id, first_match, requirement->anchor_symbol_pin,
                  anchor_net,
                  "A matching companion exists, but the requirement itself is "
                  "not verified against its source.");

        continue;
      }

      ++out->satisfied_requirement_count;

      add_issue(out, PART_COMPANION_ISSUE_INFO, "companion.required_component",
                "REQUIRED_COMPANION_SATISFIED", owner->reference,
                requirement->id, first_match, requirement->anchor_symbol_pin,
                anchor_net,
                "The required companion count, minimum rating and net "
                "relationships are satisfied.");

      /*
       * Connectivity is checked now. Physical distance is not:
       * the pre-layout topology has no pad coordinates.
       */
      if (requirement->max_distance_nm > 0 && !placed_board) {
        out->placement_verified = false;
        ++out->placement_pending_count;

        add_issue(out, PART_COMPANION_ISSUE_GAP, "companion.placement_distance",
                  "PLACEMENT_DISTANCE_PENDING", owner->reference,
                  requirement->id, first_match, requirement->anchor_symbol_pin,
                  anchor_net,
                  "The companion's maximum placement distance requires PCB pad "
                  "coordinates and is deferred to the layout stage.");
      }
    }
  }

  return finalize_result(out);
}

PartCompanionVerifyStatus
part_companion_verify(Arena *arena, const CopperDesignIntent *intent,
                      const CopperIntentResolution *resolution,
                      PartCompanionVerifyResult *out) {
  return part_companion_verify_impl(arena, intent, resolution, NULL, out);
}

PartCompanionVerifyStatus
part_companion_verify_placed(Arena *arena, const CopperDesignIntent *intent,
                             const CopperIntentResolution *resolution,
                             const Board *board,
                             PartCompanionVerifyResult *out) {
  if (!board)
    return PART_COMPANION_VERIFY_ERR_ARGUMENT;
  return part_companion_verify_impl(arena, intent, resolution, board, out);
}

const char *
part_companion_verify_status_name(PartCompanionVerifyStatus status) {
  static const char *const names[] = {"PASS", "FAIL", "UNVERIFIED",
                                      "ERR_ARGUMENT", "ERR_MEMORY"};

  return (unsigned)status < sizeof(names) / sizeof(names[0]) ? names[status]
                                                             : "UNKNOWN";
}

const char *
part_companion_issue_severity_name(PartCompanionIssueSeverity severity) {
  static const char *const names[] = {"INFO", "WARNING", "FAIL", "UNVERIFIED"};

  return (unsigned)severity < sizeof(names) / sizeof(names[0]) ? names[severity]
                                                               : "UNKNOWN";
}
