
#include "pin_profile_bind.h"

#include <stdint.h>
#include <string.h>

static bool text_present(const char *s) {
  if (!s)
    return false;

  while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')
    ++s;

  return *s != '\0';
}

/* ASCII case-insensitive equality, preserving punctuation. */
static bool text_equal_ci(const char *a, const char *b) {
  if (!a || !b)
    return a == b;

  while (*a && *b) {
    unsigned char ca = (unsigned char)*a++;
    unsigned char cb = (unsigned char)*b++;

    if (ca >= 'A' && ca <= 'Z')
      ca = (unsigned char)(ca - 'A' + 'a');

    if (cb >= 'A' && cb <= 'Z')
      cb = (unsigned char)(cb - 'A' + 'a');

    if (ca != cb)
      return false;
  }

  return *a == *b;
}

/*
 * Package comparison ignores separators and case:
 *   LQFP-48 == LQFP48
 *   LQFP 48 == LQFP48
 *
 * It does not perform synonym or package-family guessing.
 */
static bool package_equal(const char *a, const char *b) {
  if (!a || !b)
    return false;

  for (;;) {
    while (*a && ((*a >= 'A' && *a <= 'Z') || (*a >= 'a' && *a <= 'z') ||
                  (*a >= '0' && *a <= '9')) == false) {
      ++a;
    }

    while (*b && ((*b >= 'A' && *b <= 'Z') || (*b >= 'a' && *b <= 'z') ||
                  (*b >= '0' && *b <= '9')) == false) {
      ++b;
    }

    unsigned char ca = (unsigned char)*a;
    unsigned char cb = (unsigned char)*b;

    if (ca >= 'A' && ca <= 'Z')
      ca = (unsigned char)(ca - 'A' + 'a');

    if (cb >= 'A' && cb <= 'Z')
      cb = (unsigned char)(cb - 'A' + 'a');

    if (ca != cb)
      return false;

    if (!ca)
      return true;

    ++a;
    ++b;
  }
}

static bool proposal_identity_matches(const CopperPinMappingProposal *proposal,
                                      const PartRecord *part,
                                      bool *out_strong_identity) {
  bool has_id = text_present(proposal->part_id);
  bool has_mpn = text_present(proposal->mpn);
  bool has_manufacturer = text_present(proposal->manufacturer);

  if (out_strong_identity)
    *out_strong_identity = false;

  if (has_id) {
    if (!text_present(part->id) || strcmp(proposal->part_id, part->id) != 0)
      return false;
    if (has_mpn && (!text_present(part->mpn) ||
                    !text_equal_ci(proposal->mpn, part->mpn)))
      return false;
    if (has_manufacturer &&
        (!text_present(part->manufacturer) ||
         !text_equal_ci(proposal->manufacturer, part->manufacturer)))
      return false;
    if (out_strong_identity)
      *out_strong_identity = true;
    return true;
  }

  if (has_mpn && has_manufacturer) {
    bool matches = text_equal_ci(proposal->mpn, part->mpn) &&
                   text_equal_ci(proposal->manufacturer, part->manufacturer);
    if (matches && out_strong_identity)
      *out_strong_identity = true;
    return matches;
  }

  /* Package-only profiles may be considered only by the explicit
     globally-unique structural-candidate gate below. */
  return text_present(proposal->package) ||
         text_present(proposal->package_variant);
}

static bool proposal_scope_matches(const CopperPinMappingProposal *proposal,
                                   const CopperPinProfileBindOptions *options) {
  if (proposal->scope == COPPER_PIN_MAPPING_SCOPE_PART_DEFINITION) {
    return true;
  }

  if (proposal->scope == COPPER_PIN_MAPPING_SCOPE_COMPONENT_INSTANCE) {
    return options && text_present(options->target_reference) &&
           text_equal_ci(proposal->reference, options->target_reference);
  }

  return false;
}

static size_t
count_effective_pin_matches(const KicadPartAssetResolution *assets,
                            const CopperPinMappingProposal *proposal,
                            const KicadSymbolPin **out_pin) {
  size_t count = 0u;

  if (out_pin)
    *out_pin = NULL;

  for (size_t i = 0; i < assets->effective_symbol_pin_count; ++i) {
    const KicadSymbolPin *pin = &assets->effective_symbol_pins[i];

    if (!pin->number || strcmp(pin->number, proposal->symbol_pin) != 0)
      continue;

    if (proposal->has_symbol_unit && pin->unit != proposal->symbol_unit)
      continue;

    if (proposal->has_body_style && pin->body_style != proposal->body_style)
      continue;

    ++count;

    if (count == 1u && out_pin)
      *out_pin = pin;
  }

  if (count != 1u && out_pin)
    *out_pin = NULL;

  return count;
}

static bool same_pin_identity(const PartPinMap *a, const PartPinMap *b) {
  if (!a || !b || !a->symbol_pin || !b->symbol_pin ||
      strcmp(a->symbol_pin, b->symbol_pin) != 0) {
    return false;
  }

  if (a->has_symbol_unit != b->has_symbol_unit ||
      a->has_body_style != b->has_body_style) {
    return false;
  }

  if (a->has_symbol_unit && a->symbol_unit != b->symbol_unit) {
    return false;
  }

  if (a->has_body_style && a->body_style != b->body_style) {
    return false;
  }

  return true;
}

static bool push_issue(CopperPinProfileBindResult *out, size_t capacity,
                       size_t proposal_index, size_t source_row,
                       CopperPinProfileBindIssueCode code,
                       const char *message) {
  if (out->issue_count >= capacity)
    return false;

  CopperPinProfileBindIssue *issue = &out->issues[out->issue_count++];

  issue->proposal_index = proposal_index;
  issue->source_row = source_row;
  issue->code = code;
  issue->message = message;

  return true;
}

static size_t proposal_source_row(const CopperPinMappingProposal *proposal) {
  if (!proposal || !proposal->evidence || proposal->evidence_count == 0u) {
    return 0u;
  }

  return proposal->evidence[0].source_row;
}

/*
 * Compare one proposal with the selected component identity.
 *
 * `strong_identity` is true only for:
 *   exact part_id
 *   exact manufacturer + MPN
 */

static const char *
mapping_terminal_name(const CopperPinMappingProposal *proposal,
                      const KicadSymbolPin *symbol_pin) {
  if (text_present(proposal->logical_terminal))
    return proposal->logical_terminal;

  if (text_present(proposal->datasheet_pin_name))
    return proposal->datasheet_pin_name;

  if (symbol_pin && text_present(symbol_pin->name))
    return symbol_pin->name;

  /*
   * Last-resort identity label, not a semantic interpretation.
   * The caller records a warning for this fallback.
   */
  return proposal->symbol_pin;
}

static bool append_mapping(PartPinMap *maps, size_t *map_count, size_t capacity,
                           const PartPinMap *candidate, size_t proposal_index,
                           size_t source_row, CopperPinProfileBindResult *out,
                           size_t issue_capacity) {
  for (size_t i = 0; i < *map_count; ++i) {
    const PartPinMap *existing = &maps[i];

    if (same_pin_identity(existing, candidate)) {
      if (existing->footprint_pad && candidate->footprint_pad &&
          strcmp(existing->footprint_pad, candidate->footprint_pad) == 0 &&
          existing->terminal && candidate->terminal &&
          strcmp(existing->terminal, candidate->terminal) == 0) {

        (void)push_issue(out, issue_capacity, proposal_index, source_row,
                         COPPER_PIN_PROFILE_ISSUE_DUPLICATE_MAPPING,
                         "Duplicate mapping proposal agrees with an existing "
                         "mapping; retained once.");

        return true;
      }

      (void)push_issue(out, issue_capacity, proposal_index, source_row,
                       COPPER_PIN_PROFILE_ISSUE_MAPPING_CONFLICT,
                       "The same effective symbol pin identity maps to "
                       "conflicting terminal or pad information.");

      return false;
    }

    if (existing->symbol_pin && candidate->symbol_pin &&
        strcmp(existing->symbol_pin, candidate->symbol_pin) != 0 &&
        existing->footprint_pad && candidate->footprint_pad &&
        strcmp(existing->footprint_pad, candidate->footprint_pad) == 0) {

      (void)push_issue(out, issue_capacity, proposal_index, source_row,
                       COPPER_PIN_PROFILE_ISSUE_MAPPING_CONFLICT,
                       "Different physical symbol pin numbers map to the same "
                       "footprint pad.");

      return false;
    }

  }

  if (*map_count >= capacity)
    return false;

  maps[(*map_count)++] = *candidate;
  return true;
}

static size_t count_effective_symbol_number(
    const KicadPartAssetResolution *assets, const char *number) {
  size_t count = 0u;
  if (!assets || !number)
    return 0u;
  for (size_t i = 0; i < assets->effective_symbol_pin_count; ++i) {
    const KicadSymbolPin *pin = &assets->effective_symbol_pins[i];
    if (pin->number && strcmp(pin->number, number) == 0)
      ++count;
  }
  return count;
}

static size_t count_mapping_identity_matches(
    const PartPinMap *maps, size_t map_count,
    const KicadSymbolPin *pin) {
  size_t matches = 0u;
  if (!maps || !pin || !pin->number)
    return 0u;
  for (size_t i = 0; i < map_count; ++i) {
    const PartPinMap *map = &maps[i];
    if (!map->symbol_pin || strcmp(map->symbol_pin, pin->number) != 0)
      continue;
    if (map->has_symbol_unit && map->symbol_unit != pin->unit)
      continue;
    if (map->has_body_style && map->body_style != pin->body_style)
      continue;
    if (!text_present(map->footprint_pad))
      continue;
    ++matches;
  }
  return matches;
}

CopperPinProfileBindStatus
copper_pin_profile_bind(Arena *arena, const PartRecord *part,
                        const KicadPartAssetResolution *assets,
                        const CopperPinReviewBundle *review,
                        const CopperPinProfileBindOptions *options,
                        CopperPinProfileBindResult *out) {
  if (!arena || !part || !assets || !review || !out ||
      (review->mapping_proposal_count && !review->mapping_proposals)) {
    return COPPER_PIN_PROFILE_BIND_ERR_ARGUMENT;
  }

  memset(out, 0, sizeof(*out));
  out->all_mapping_proposals_approved = true;

  if (!review->source_files_unchanged) {
    out->status = COPPER_PIN_PROFILE_BIND_PARTIAL;
    return out->status;
  }

  size_t proposal_count = review->mapping_proposal_count;

  if (proposal_count > (SIZE_MAX - 8u) / 3u)
    return COPPER_PIN_PROFILE_BIND_ERR_MEMORY;

  size_t issue_capacity = proposal_count * 3u + 8u;

  out->issues = (CopperPinProfileBindIssue *)arena_alloc_array(
      arena, sizeof(*out->issues), issue_capacity);

  if (!out->issues)
    return COPPER_PIN_PROFILE_BIND_ERR_MEMORY;

  size_t map_capacity = part->pin_count + proposal_count;

  if (map_capacity < part->pin_count ||
      map_capacity > SIZE_MAX / sizeof(PartPinMap)) {
    return COPPER_PIN_PROFILE_BIND_ERR_MEMORY;
  }

  PartPinMap *maps =
      map_capacity
          ? (PartPinMap *)arena_alloc_array(arena, sizeof(*maps), map_capacity)
          : NULL;

  if (map_capacity && !maps)
    return COPPER_PIN_PROFILE_BIND_ERR_MEMORY;

  size_t map_count = 0u;

  /*
   * Preserve existing catalogue maps.
   * CSV profiles can enrich missing declarations, not silently
   * replace conflicting catalogue data.
   */
  if (part->pin_count) {
    if (!part->pins)
      return COPPER_PIN_PROFILE_BIND_ERR_ARGUMENT;

    memcpy(maps, part->pins, part->pin_count * sizeof(*maps));

    map_count = part->pin_count;
  }

  out->symbol_asset_available =
      assets->symbol_found && assets->effective_symbol_pin_inventory_complete &&
      assets->effective_symbol_pins != NULL;

  out->footprint_asset_available =
      assets->footprint_found && assets->footprint != NULL;

  out->asset_selection_confirmed =
      !assets->symbol_is_suggestion && !assets->footprint_is_suggestion;

  if (!out->symbol_asset_available || !out->footprint_asset_available) {
    out->status = COPPER_PIN_PROFILE_BIND_PARTIAL;

    (void)push_issue(out, issue_capacity, SIZE_MAX, 0u,
                     COPPER_PIN_PROFILE_ISSUE_ASSET_VALIDATION_FAILED,
                     "A complete effective KiCad symbol inventory and selected "
                     "footprint are required to bind a physical pinout.");

    return out->status;
  }

  bool saw_structural_candidate = false;
  bool saw_strong_identity = false;
  bool saw_package_selector = false;
  bool all_packages_match = true;
  bool all_variants_verified = true;

  for (size_t i = 0; i < proposal_count; ++i) {
    const CopperPinMappingProposal *proposal = &review->mapping_proposals[i];

    ++out->proposals_considered;

    if (proposal->review_state == COPPER_PIN_REVIEW_REJECTED) {
      ++out->proposals_rejected;
      ++out->proposals_ignored;
      out->all_mapping_proposals_approved = false;
      continue;
    }
    if (proposal->review_state == COPPER_PIN_REVIEW_PENDING) {
      ++out->proposals_pending;
      out->all_mapping_proposals_approved = false;
    } else if (proposal->review_state != COPPER_PIN_REVIEW_APPROVED) {
      ++out->proposals_ignored;
      out->all_mapping_proposals_approved = false;
      continue;
    }

    if (proposal->scope != COPPER_PIN_MAPPING_SCOPE_PART_DEFINITION &&
        proposal->scope != COPPER_PIN_MAPPING_SCOPE_COMPONENT_INSTANCE) {
      ++out->proposals_ignored;
      continue;
    }

    if (!proposal_scope_matches(proposal, options)) {
      ++out->proposals_ignored;
      continue;
    }

    bool strong_identity = false;
    bool identity_fields_match =
        proposal_identity_matches(proposal, part, &strong_identity);

    if (!identity_fields_match) {
      ++out->proposals_ignored;
      continue;
    }

    if (strong_identity)
      saw_strong_identity = true;
    else
      saw_structural_candidate = true;

    if (text_present(proposal->package)) {
      saw_package_selector = true;

      if (!text_present(part->package)) {
        all_packages_match = false;

        (void)push_issue(out, issue_capacity, i, proposal_source_row(proposal),
                         COPPER_PIN_PROFILE_ISSUE_PACKAGE_UNKNOWN,
                         "The proposal specifies a package, but the catalogue "
                         "part has no package identity.");

      } else if (!package_equal(proposal->package, part->package)) {

        all_packages_match = false;
        ++out->proposals_ignored;

        (void)push_issue(
            out, issue_capacity, i, proposal_source_row(proposal),
            COPPER_PIN_PROFILE_ISSUE_PACKAGE_MISMATCH,
            "Proposal package does not match the selected catalogue part.");

        continue;
      }
    }

    if (text_present(proposal->package_variant)) {
      all_variants_verified = false;

      (void)push_issue(out, issue_capacity, i, proposal_source_row(proposal),
                       COPPER_PIN_PROFILE_ISSUE_VARIANT_UNVERIFIED,
                       "Package variant was retained, but the current "
                       "PartRecord schema cannot verify it.");
    }

    /*
     * A package-only profile requires an independently established
     * unique structural candidate. Package equality alone is not
     * enough to identify a component.
     */
    if (!strong_identity &&
        !(options && options->structural_candidate_is_unique)) {
      ++out->proposals_ignored;

      (void)push_issue(
          out, issue_capacity, i, proposal_source_row(proposal),
          COPPER_PIN_PROFILE_ISSUE_STRUCTURAL_MATCH_NEEDS_UNIQUENESS,
          "Pinout profile has no exact part identity; structural matching must "
          "be unique across all catalogue candidates.");

      continue;
    }

    if (!text_present(proposal->symbol_pin) ||
        !text_present(proposal->footprint_pad)) {
      ++out->proposals_ignored;
      continue;
    }

    const KicadSymbolPin *effective_pin = NULL;

    size_t pin_matches =
        count_effective_pin_matches(assets, proposal, &effective_pin);

    if (pin_matches == 0u) {
      (void)push_issue(out, issue_capacity, i, proposal_source_row(proposal),
                       COPPER_PIN_PROFILE_ISSUE_SYMBOL_PIN_MISSING,
                       "CSV symbol pin does not exist in the selected "
                       "effective KiCad symbol.");

      continue;
    }

    if (pin_matches > 1u || !effective_pin) {
      (void)push_issue(out, issue_capacity, i, proposal_source_row(proposal),
                       COPPER_PIN_PROFILE_ISSUE_SYMBOL_PIN_AMBIGUOUS,
                       "CSV symbol pin matches multiple effective pin "
                       "identities; unit/body-style evidence is required.");

      continue;
    }

    if (!kicad_footprint_has_pad(assets->footprint, proposal->footprint_pad)) {
      (void)push_issue(
          out, issue_capacity, i, proposal_source_row(proposal),
          COPPER_PIN_PROFILE_ISSUE_PAD_MISSING,
          "CSV package pin does not exist in the selected KiCad footprint.");

      continue;
    }

    const char *terminal = mapping_terminal_name(proposal, effective_pin);

    if (!text_present(terminal)) {
      (void)push_issue(out, issue_capacity, i, proposal_source_row(proposal),
                       COPPER_PIN_PROFILE_ISSUE_TERMINAL_NAME_MISSING,
                       "No logical terminal or usable pin name was available.");

      continue;
    }

    if (!text_present(proposal->logical_terminal) &&
        !text_present(proposal->datasheet_pin_name) &&
        !text_present(effective_pin->name)) {

      (void)push_issue(out, issue_capacity, i, proposal_source_row(proposal),
                       COPPER_PIN_PROFILE_ISSUE_TERMINAL_NAME_MISSING,
                       "Terminal label fell back to the symbol pin number; "
                       "semantic naming remains unresolved.");
    }

    PartPinMap candidate;
    memset(&candidate, 0, sizeof(candidate));

    candidate.terminal = terminal;
    candidate.symbol_pin = effective_pin->number;
    candidate.footprint_pad = proposal->footprint_pad;

    /*
     * The selected effective pin is unique, so preserve its
     * exact identity even if the CSV omitted selectors.
     */
    candidate.has_symbol_unit = true;
    candidate.symbol_unit = effective_pin->unit;
    candidate.has_body_style = true;
    candidate.body_style = effective_pin->body_style;

    size_t previous_count = map_count;

    if (!append_mapping(maps, &map_count, map_capacity, &candidate, i,
                        proposal_source_row(proposal), out, issue_capacity)) {
      continue;
    }

    if (map_count > previous_count)
      ++out->proposals_bound;
  }

  out->identity_matched = saw_strong_identity;

  out->structural_match = saw_structural_candidate && options &&
                          options->structural_candidate_is_unique;

  out->package_matched = !saw_package_selector || all_packages_match;

  out->package_variant_verified = all_variants_verified;

  if (saw_structural_candidate && !saw_strong_identity &&
      !out->structural_match) {
    out->status = COPPER_PIN_PROFILE_BIND_UNBOUND;
    return out->status;
  }

  if (out->proposals_bound == 0u && map_count == part->pin_count) {
    out->status = COPPER_PIN_PROFILE_BIND_NO_MATCH;
    return out->status;
  }

  /*
   * Count unique physical symbol pin numbers and verify coverage.
   */
  for (size_t i = 0; i < assets->effective_symbol_pin_count; ++i) {
    const KicadSymbolPin *pin = &assets->effective_symbol_pins[i];
    if (!text_present(pin->number))
      continue;
    ++out->effective_symbol_pin_identities;

    size_t matches = count_mapping_identity_matches(maps, map_count, pin);
    bool repeated_number =
        count_effective_symbol_number(assets, pin->number) > 1u;
    bool selector_disambiguates = false;

    if (repeated_number) {
      for (size_t mi = 0; mi < map_count; ++mi) {
        const PartPinMap *map = &maps[mi];
        if (!map->symbol_pin || strcmp(map->symbol_pin, pin->number) != 0)
          continue;
        if (!map->has_symbol_unit || !map->has_body_style)
          continue;
        if (map->symbol_unit == pin->unit &&
            map->body_style == pin->body_style &&
            text_present(map->footprint_pad)) {
          selector_disambiguates = true;
          break;
        }
      }
      if (!selector_disambiguates)
        matches = 0u;
    }

    if (matches == 1u)
      ++out->mapped_symbol_pin_identities;
    else if (matches > 1u) {
      (void)push_issue(out, issue_capacity, SIZE_MAX, 0u,
                       COPPER_PIN_PROFILE_ISSUE_MAPPING_CONFLICT,
                       "Multiple maps match the same effective symbol pin identity.");
    }
  }

  out->mapping_complete =
      out->effective_symbol_pin_identities > 0u &&
      out->mapped_symbol_pin_identities ==
          out->effective_symbol_pin_identities;

  if (!out->mapping_complete) {
    (void)push_issue(out, issue_capacity, SIZE_MAX, 0u,
                     COPPER_PIN_PROFILE_ISSUE_PIN_COVERAGE_INCOMPLETE,
                     "Not every effective symbol pin identity has exactly one unambiguous physical pad mapping.");
  }

  /*
   * Construct a request-scoped PartRecord.
   * Do not alter the original catalogue record.
   */
  out->enriched_part = *part;
  out->enriched_part.symbol_id = assets->effective_symbol_id
                                     ? assets->effective_symbol_id
                                     : part->symbol_id;

  out->enriched_part.footprint_id = assets->effective_footprint_id
                                        ? assets->effective_footprint_id
                                        : part->footprint_id;

  out->enriched_part.pins = maps;
  out->enriched_part.pin_count = map_count;

  out->resolved_maps = maps;
  out->resolved_map_count = map_count;

  /*
   * Run the native KiCad validator only when the required physical
   * and logical identities are available.
   */
  if (out->mapping_complete && assets->symbol_library && assets->footprint &&
      text_present(out->enriched_part.symbol_id) &&
      text_present(out->enriched_part.footprint_id)) {

    KicadAssetError asset_error;

    out->asset_validation_status =
        kicad_part_assets_validate(&out->enriched_part, assets->symbol_library,
                                   assets->footprint, &asset_error);

    out->mapping_valid_against_assets =
        out->asset_validation_status == KICAD_ASSET_OK;

    if (!out->mapping_valid_against_assets) {
      (void)push_issue(out, issue_capacity, SIZE_MAX, 0u,
                       COPPER_PIN_PROFILE_ISSUE_ASSET_VALIDATION_FAILED,
                       asset_error.message
                           ? asset_error.message
                           : "Native KiCad pin mapping validation failed.");
    }
  } else {
    out->asset_validation_status = KICAD_ASSET_ERR_SCHEMA;
  }

  if (out->mapping_valid_against_assets && out->identity_matched &&
      out->package_matched && out->package_variant_verified &&
      out->asset_selection_confirmed &&
      out->all_mapping_proposals_approved &&
      out->proposals_rejected == 0u && out->proposals_ignored == 0u) {

    out->status = COPPER_PIN_PROFILE_BIND_OK;

  } else if (out->mapping_valid_against_assets && out->structural_match &&
             out->package_matched) {

    /*
     * Structurally unique is still not equivalent to an
     * exact part identity. Keep this at PARTIAL.
     */
    out->status = COPPER_PIN_PROFILE_BIND_PARTIAL;

  } else {
    out->status = COPPER_PIN_PROFILE_BIND_PARTIAL;
  }

  return out->status;
}

const char *
copper_pin_profile_bind_status_name(CopperPinProfileBindStatus status) {
  switch (status) {
  case COPPER_PIN_PROFILE_BIND_OK:
    return "ok";
  case COPPER_PIN_PROFILE_BIND_PARTIAL:
    return "partial";
  case COPPER_PIN_PROFILE_BIND_UNBOUND:
    return "unbound";
  case COPPER_PIN_PROFILE_BIND_NO_MATCH:
    return "no-match";
  case COPPER_PIN_PROFILE_BIND_AMBIGUOUS:
    return "ambiguous";
  case COPPER_PIN_PROFILE_BIND_ERR_ARGUMENT:
    return "argument";
  case COPPER_PIN_PROFILE_BIND_ERR_MEMORY:
    return "memory";
  default:
    return "unknown";
  }
}
