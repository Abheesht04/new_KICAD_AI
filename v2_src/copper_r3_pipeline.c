#include "copper_r3_pipeline.h"

#include "cplx.h"
#include "electrical_analysis.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static void set_error(CopperR3Error *error, CopperR3Status status,
                      size_t item_index, const char *field,
                      const char *message) {
  if (error == NULL)
    return;
  error->status = status;
  error->item_index = item_index;
  error->field = field;
  error->message = message;
}

static bool text_equal(const char *left, const char *right) {
  return left != NULL && right != NULL && strcmp(left, right) == 0;
}

static double scale_to_canonical(CopperR3Quantity quantity, double si_value) {
  switch (quantity) {
  case COPPER_R3_Q_VOLTAGE:
  case COPPER_R3_Q_CURRENT:
  case COPPER_R3_Q_POWER:
  case COPPER_R3_Q_RESISTANCE:
    return si_value * 1000000.0;
  case COPPER_R3_Q_TEMPERATURE:
    return si_value * 1000.0;
  case COPPER_R3_Q_LENGTH:
    return si_value * 1000000000.0;
  case COPPER_R3_Q_LAYERS:
  case COPPER_R3_Q_COST:
    return si_value;
  default:
    return si_value;
  }
}

static bool in_bounds(double actual, bool has_minimum, double minimum,
                      bool has_maximum, double maximum) {
  if (!isfinite(actual))
    return false;
  if (has_minimum && actual < minimum)
    return false;
  if (has_maximum && actual > maximum)
    return false;
  return true;
}

static size_t net_index_by_name(const CopperDesignIntent *intent,
                                const char *name) {
  if (intent == NULL || name == NULL)
    return SIZE_MAX;
  for (size_t i = 0u; i < intent->net_count; ++i)
    if (text_equal(intent->nets[i].name, name))
      return i;
  return SIZE_MAX;
}

static size_t circuit_element_index(const Circuit *circuit,
                                    const char *reference) {
  if (circuit == NULL || reference == NULL)
    return SIZE_MAX;
  for (size_t i = 0u; i < circuit->element_count; ++i)
    if (text_equal(circuit->elements[i].reference, reference))
      return i;
  return SIZE_MAX;
}

static bool dc_net_voltage(const CopperDesignPipelineResult *pipeline,
                           const char *net_name, double *out_volts) {
  const CopperDesignIntent *intent = pipeline != NULL ? pipeline->intent : NULL;
  size_t index = net_index_by_name(intent, net_name);
  if (pipeline == NULL || index == SIZE_MAX ||
      !pipeline->engineering.simulation_converged ||
      pipeline->engineering.net_nodes == NULL ||
      index >= pipeline->engineering.net_node_count ||
      pipeline->engineering.operating_point.node_voltages_v == NULL)
    return false;
  uint32_t node = pipeline->engineering.net_nodes[index];
  if (node >= pipeline->engineering.operating_point.node_voltage_count)
    return false;
  *out_volts = pipeline->engineering.operating_point.node_voltages_v[node];
  return isfinite(*out_volts);
}

static bool dc_component_measurement(const CopperDesignPipelineResult *pipeline,
                                     const char *reference,
                                     CopperR3Quantity quantity,
                                     double *out_si) {
  const Circuit *circuit =
      pipeline != NULL ? &pipeline->engineering.circuit : NULL;
  const MnaOperatingPoint *op =
      pipeline != NULL ? &pipeline->engineering.operating_point : NULL;
  size_t index = circuit_element_index(circuit, reference);
  if (index == SIZE_MAX || op == NULL ||
      !pipeline->engineering.simulation_converged ||
      index >= op->element_current_count || op->element_currents_a == NULL)
    return false;
  const CircuitElement *element = &circuit->elements[index];
  if (element->kind != CIRCUIT_RESISTOR ||
      element->n1 >= op->node_voltage_count ||
      element->n2 >= op->node_voltage_count || op->node_voltages_v == NULL)
    return false;
  double voltage =
      op->node_voltages_v[element->n1] - op->node_voltages_v[element->n2];
  double current = op->element_currents_a[index];
  if (!isfinite(voltage) || !isfinite(current) || !isfinite(element->value_si))
    return false;
  if (voltage < 0.0)
    voltage = -voltage;
  if (current < 0.0)
    current = -current;
  switch (quantity) {
  case COPPER_R3_Q_VOLTAGE:
    *out_si = voltage;
    break;
  case COPPER_R3_Q_CURRENT:
    *out_si = current;
    break;
  case COPPER_R3_Q_POWER:
    *out_si = voltage * current;
    break;
  case COPPER_R3_Q_RESISTANCE:
    if (element->value_si <= 0.0)
      return false;
    *out_si = element->value_si;
    break;
  default:
    return false;
  }
  return isfinite(*out_si);
}

static bool ac_net_voltage(Arena *arena,
                           const CopperDesignPipelineResult *pipeline,
                           const char *net_name, double frequency_hz,
                           double *out_volts) {
  const CopperDesignIntent *intent = pipeline != NULL ? pipeline->intent : NULL;
  size_t index = net_index_by_name(intent, net_name);
  if (pipeline == NULL || index == SIZE_MAX ||
      !pipeline->engineering.simulation_converged ||
      pipeline->engineering.net_nodes == NULL ||
      index >= pipeline->engineering.net_node_count)
    return false;
  uint32_t node = pipeline->engineering.net_nodes[index];
  CopperElectricalAnalysisRequest request =
      copper_electrical_analysis_ac_request(
          &pipeline->engineering.operating_point, frequency_hz);
  CopperElectricalAnalysisResult analysis;
  if (copper_electrical_analyze(
          arena, &pipeline->engineering.circuit, &request, &analysis) !=
          COPPER_ELECTRICAL_ANALYSIS_OK ||
      analysis.result.ac.node_voltages_v == NULL ||
      node >= analysis.result.ac.node_voltage_count)
    return false;
  *out_volts = cplx_abs(analysis.result.ac.node_voltages_v[node]);
  return isfinite(*out_volts);
}

static bool transient_net_voltage_range(
    Arena *arena, const CopperDesignPipelineResult *pipeline,
    const char *net_name, double time_step_s, double stop_time_s,
    double *out_minimum, double *out_maximum) {
  const CopperDesignIntent *intent = pipeline != NULL ? pipeline->intent : NULL;
  size_t index = net_index_by_name(intent, net_name);
  if (pipeline == NULL || index == SIZE_MAX ||
      !pipeline->engineering.simulation_converged ||
      pipeline->engineering.net_nodes == NULL ||
      index >= pipeline->engineering.net_node_count)
    return false;
  uint32_t node = pipeline->engineering.net_nodes[index];
  MnaTransientOptions options = mna_default_transient_options();
  options.time_step_s = time_step_s;
  options.stop_time_s = stop_time_s;
  options.use_initial_operating_point = true;
  if (options.max_steps == 0u)
    options.max_steps = 100000u;
  CopperElectricalAnalysisRequest request =
      copper_electrical_analysis_transient_request(&options);
  CopperElectricalAnalysisResult analysis;
  if (copper_electrical_analyze(
          arena, &pipeline->engineering.circuit, &request, &analysis) !=
          COPPER_ELECTRICAL_ANALYSIS_OK ||
      analysis.result.transient.steps == 0u || node > analysis.result.transient.node_count ||
      analysis.result.transient.node_voltages_v == NULL)
    return false;
  const MnaTransientResult *result = &analysis.result.transient;
  const size_t stride = (size_t)result->node_count + 1u;
  double minimum = result->node_voltages_v[node];
  double maximum = minimum;
  for (size_t step = 1u; step < result->steps; ++step) {
    double value = result->node_voltages_v[step * stride + node];
    if (!isfinite(value))
      return false;
    if (value < minimum)
      minimum = value;
    if (value > maximum)
      maximum = value;
  }
  *out_minimum = minimum;
  *out_maximum = maximum;
  return isfinite(minimum) && isfinite(maximum);
}

static void evaluation_set_unverified(CopperR3Evaluation *evaluation,
                                      const char *message) {
  evaluation->verdict = COPPER_R3_VERDICT_UNVERIFIED;
  evaluation->message = message;
}

static const EngineeringResolvedComponent *
resolved_component_by_reference(const CopperDesignPipelineResult *pipeline,
                                const char *reference) {
  if (pipeline == NULL || reference == NULL)
    return NULL;
  for (size_t i = 0u; i < pipeline->engineering.resolved_component_count; ++i) {
    const EngineeringResolvedComponent *component =
        &pipeline->engineering.resolved_components[i];
    if (text_equal(component->reference, reference))
      return component;
  }
  return NULL;
}

static PartRatingName quantity_rating_name(CopperR3Quantity quantity) {
  switch (quantity) {
  case COPPER_R3_Q_VOLTAGE:
    return PART_RATING_VOLTAGE;
  case COPPER_R3_Q_CURRENT:
    return PART_RATING_CURRENT;
  case COPPER_R3_Q_POWER:
    return PART_RATING_POWER;
  case COPPER_R3_Q_RESISTANCE:
    return PART_RATING_RESISTANCE;
  case COPPER_R3_Q_TEMPERATURE:
    return PART_RATING_TEMPERATURE;
  case COPPER_R3_Q_LENGTH:
    return PART_RATING_HEIGHT;
  default:
    return PART_RATING_INVALID;
  }
}

static PartRatingBound condition_rating_bound(const char *condition) {
  if (text_equal(condition, "nominal"))
    return PART_BOUND_NOMINAL;
  if (text_equal(condition, "minimum"))
    return PART_BOUND_MINIMUM;
  if (text_equal(condition, "typical"))
    return PART_BOUND_TYPICAL;
  if (text_equal(condition, "maximum"))
    return PART_BOUND_MAXIMUM;
  return PART_BOUND_INVALID;
}

static PartRatingUnit quantity_rating_unit(CopperR3Quantity quantity) {
  switch (quantity) {
  case COPPER_R3_Q_VOLTAGE:
    return PART_UNIT_UV;
  case COPPER_R3_Q_CURRENT:
    return PART_UNIT_UA;
  case COPPER_R3_Q_POWER:
    return PART_UNIT_UW;
  case COPPER_R3_Q_RESISTANCE:
    return PART_UNIT_UOHM;
  case COPPER_R3_Q_TEMPERATURE:
    return PART_UNIT_MC;
  case COPPER_R3_Q_LENGTH:
    return PART_UNIT_UM;
  default:
    return PART_UNIT_INVALID;
  }
}

static bool
catalogue_rating_measurement(const CopperDesignPipelineResult *pipeline,
                             const CopperR3Requirement *requirement,
                             double *out_canonical) {
  const EngineeringResolvedComponent *component =
      resolved_component_by_reference(pipeline, requirement->subject);
  if (component == NULL || component->part_record == NULL)
    return false;
  PartRatingName rating_name = quantity_rating_name(requirement->quantity);
  PartRatingBound rating_bound = condition_rating_bound(requirement->condition);
  PartRatingUnit expected_unit = quantity_rating_unit(requirement->quantity);
  if (rating_name == PART_RATING_INVALID ||
      rating_bound == PART_BOUND_INVALID || expected_unit == PART_UNIT_INVALID)
    return false;
  const PartRating *rating = part_record_find_rating(component->part_record,
                                                     rating_name, rating_bound);
  if (rating == NULL || rating->unit != expected_unit ||
      rating->source.status != PART_SOURCE_VERIFIED ||
      rating->source.verified_by == NULL ||
      rating->source.verified_by[0] == '\0' ||
      rating->source.verified_on == NULL ||
      rating->source.verified_on[0] == '\0' ||
      !part_record_sources_verified(component->part_record))
    return false;
  *out_canonical = (double)rating->value;
  if (requirement->quantity == COPPER_R3_Q_LENGTH)
    *out_canonical *= 1000.0; /* catalogue height is in µm; R3 length is nm */
  return isfinite(*out_canonical);
}

static void evaluate_requirement(Arena *arena,
                                 const CopperR3Requirement *requirement,
                                 const CopperDesignPipelineResult *pipeline,
                                 CopperR3Evaluation *evaluation) {
  double actual_si = 0.0;
  bool measured = false;
  memset(evaluation, 0, sizeof(*evaluation));
  evaluation->id = requirement->id;
  evaluation->kind = requirement->quantity_text;
  evaluation->subject = requirement->subject;
  evaluation->canonical_unit = requirement->canonical_unit;
  evaluation->has_minimum = requirement->has_minimum;
  evaluation->has_maximum = requirement->has_maximum;
  evaluation->required_minimum = (double)requirement->minimum;
  evaluation->required_maximum = (double)requirement->maximum;

  if (requirement->check == COPPER_R3_CHECK_MNA_DC) {
    if (requirement->quantity == COPPER_R3_Q_VOLTAGE &&
        strcmp(requirement->subject_kind, "net") == 0) {
      measured = dc_net_voltage(pipeline, requirement->subject, &actual_si);
    } else if (strcmp(requirement->subject_kind, "component") == 0) {
      measured = dc_component_measurement(pipeline, requirement->subject,
                                          requirement->quantity, &actual_si);
    }
    if (!measured) {
      evaluation_set_unverified(evaluation,
                                "The current DC pipeline cannot produce this "
                                "measurement for the requested subject/model.");
      return;
    }
    double actual = scale_to_canonical(requirement->quantity, actual_si);
    evaluation->has_actual = true;
    evaluation->actual_minimum = actual;
    evaluation->actual_maximum = actual;
    evaluation->verdict =
        in_bounds(actual, evaluation->has_minimum, evaluation->required_minimum,
                  evaluation->has_maximum, evaluation->required_maximum)
            ? COPPER_R3_VERDICT_PASS
            : COPPER_R3_VERDICT_FAIL;
    evaluation->message =
        evaluation->verdict == COPPER_R3_VERDICT_PASS
            ? "Measured by the converged DC MNA operating point."
            : "DC MNA measurement falls outside the requested bounds.";
    return;
  }

  if (requirement->check == COPPER_R3_CHECK_MNA_AC &&
      requirement->quantity == COPPER_R3_Q_VOLTAGE &&
      strcmp(requirement->subject_kind, "net") == 0) {
    measured = ac_net_voltage(arena, pipeline, requirement->subject,
                              requirement->frequency_hz, &actual_si);
    if (!measured) {
      evaluation_set_unverified(
          evaluation,
          "AC MNA did not produce a valid node phasor; check the circuit's AC "
          "source definitions and solver diagnostics.");
      return;
    }
    double actual = scale_to_canonical(requirement->quantity, actual_si);
    evaluation->has_actual = true;
    evaluation->actual_minimum = actual;
    evaluation->actual_maximum = actual;
    evaluation->verdict =
        in_bounds(actual, evaluation->has_minimum, evaluation->required_minimum,
                  evaluation->has_maximum, evaluation->required_maximum)
            ? COPPER_R3_VERDICT_PASS
            : COPPER_R3_VERDICT_FAIL;
    evaluation->message =
        evaluation->verdict == COPPER_R3_VERDICT_PASS
            ? "AC voltage magnitude measured by Copper MNA at the requested "
              "frequency."
            : "AC voltage magnitude falls outside the requested bounds.";
    return;
  }

  if (requirement->check == COPPER_R3_CHECK_MNA_TRAN &&
      requirement->quantity == COPPER_R3_Q_VOLTAGE &&
      strcmp(requirement->subject_kind, "net") == 0) {
    double minimum_si = 0.0;
    double maximum_si = 0.0;
    measured = transient_net_voltage_range(
        arena, pipeline, requirement->subject, requirement->time_step_s,
        requirement->stop_time_s, &minimum_si, &maximum_si);
    if (!measured) {
      evaluation_set_unverified(
          evaluation, "Transient MNA did not produce a valid waveform; check "
                      "source waveforms, time-step limits and convergence.");
      return;
    }
    double actual_minimum =
        scale_to_canonical(requirement->quantity, minimum_si);
    double actual_maximum =
        scale_to_canonical(requirement->quantity, maximum_si);
    evaluation->has_actual = true;
    evaluation->actual_minimum = actual_minimum;
    evaluation->actual_maximum = actual_maximum;
    bool pass = (!evaluation->has_minimum ||
                 actual_minimum >= evaluation->required_minimum) &&
                (!evaluation->has_maximum ||
                 actual_maximum <= evaluation->required_maximum);
    evaluation->verdict =
        pass ? COPPER_R3_VERDICT_PASS : COPPER_R3_VERDICT_FAIL;
    evaluation->message = pass ? "Every simulated transient voltage sample "
                                 "remains within the requested bounds."
                               : "The simulated transient voltage waveform "
                                 "exceeds the requested bounds.";
    return;
  }

  if (requirement->check == COPPER_R3_CHECK_CATALOGUE) {
    double actual = 0.0;
    if (!catalogue_rating_measurement(pipeline, requirement, &actual)) {
      evaluation_set_unverified(
          evaluation,
          "No matching component rating with verified source provenance and "
          "compatible canonical units is available.");
      return;
    }
    evaluation->has_actual = true;
    evaluation->actual_minimum = actual;
    evaluation->actual_maximum = actual;
    evaluation->verdict =
        in_bounds(actual, evaluation->has_minimum, evaluation->required_minimum,
                  evaluation->has_maximum, evaluation->required_maximum)
            ? COPPER_R3_VERDICT_PASS
            : COPPER_R3_VERDICT_FAIL;
    evaluation->message =
        evaluation->verdict == COPPER_R3_VERDICT_PASS
            ? "The selected part rating satisfies the requested bound and "
              "carries verified source provenance."
            : "The verified catalogue rating falls outside the requested "
              "bounds.";
    return;
  }
  if (requirement->check == COPPER_R3_CHECK_GEOMETRY ||
      requirement->check == COPPER_R3_CHECK_DFM) {
    evaluation_set_unverified(evaluation,
                              "No generated physical board is supplied to this "
                              "intent-to-MNA pipeline; geometry and DFM checks "
                              "remain pending layout/fabrication stages.");
    return;
  }
  if (requirement->check == COPPER_R3_CHECK_BOM) {
    evaluation_set_unverified(
        evaluation, "The current catalogue does not provide verified supplier "
                    "pricing and currency-normalized BOM totals.");
    return;
  }
  evaluation_set_unverified(evaluation,
                            "This requirement family is not implemented by the "
                            "current deterministic pipeline.");
}

static bool parse_constraint_number(const CopperR3Constraint *constraint,
                                    double *value) {
  if (constraint == NULL || value == NULL || !constraint->has_canonical_value)
    return false;
  *value = (double)constraint->canonical_value;
  return true;
}

static bool apply_constraints(Arena *arena, const CopperR3Intent *source,
                              CopperDesignIntent *design,
                              CopperR3Error *error) {
  if (source->constraint_count == 0u)
    return true;
  if (design->net_count != 0u) {
    CopperIntentNet *net_copy = (CopperIntentNet *)arena_alloc_array(
        arena, sizeof(*net_copy), design->net_count);
    if (net_copy == NULL) {
      set_error(error, COPPER_R3_ERR_MEMORY, SIZE_MAX, "constraints",
                "could not allocate a private net-constraint overlay");
      return false;
    }
    memcpy(net_copy, design->nets, sizeof(*net_copy) * design->net_count);
    design->nets = net_copy;
  }
  for (size_t i = 0u; i < source->constraint_count; ++i) {
    const CopperR3Constraint *constraint = &source->constraints[i];
    double numeric = 0.0;
    if (strcmp(constraint->kind, "net_class") == 0) {
      size_t index = net_index_by_name(design, constraint->subject);
      if (index == SIZE_MAX) {
        set_error(error, COPPER_R3_ERR_CONFLICT, i, "constraints.subject",
                  "net_class constraint references a net not present in the "
                  "embedded design intent");
        return false;
      }
      if (design->nets[index].net_class != NULL &&
          strcmp(design->nets[index].net_class, constraint->value) != 0) {
        if (!constraint->mandatory)
          continue; /* A preference never overrides an explicit design fact. */
        set_error(error, COPPER_R3_ERR_CONFLICT, i, "constraints.value",
                  "mandatory net_class constraint conflicts with the explicit "
                  "design intent");
        return false;
      }
      if (design->nets[index].net_class == NULL)
        design->nets[index].net_class = constraint->value;
      continue;
    }
    if (strcmp(constraint->kind, "layer_count") == 0) {
      if (!parse_constraint_number(constraint, &numeric) || numeric < 1.0 ||
          numeric > (double)UINT32_MAX || floor(numeric) != numeric) {
        set_error(error, COPPER_R3_ERR_RANGE, i, "constraints.layer_count",
                  "layer_count must be a positive uint32 value");
        return false;
      }
      uint32_t requested = (uint32_t)numeric;
      if (design->dfm.layer_count != 0u &&
          design->dfm.layer_count != requested) {
        if (!constraint->mandatory)
          continue; /* Soft preference: preserve the explicit DFM value. */
        set_error(error, COPPER_R3_ERR_CONFLICT, i, "constraints.layer_count",
                  "mandatory layer_count constraint conflicts with explicit "
                  "DFM intent");
        return false;
      }
      if (design->dfm.layer_count == 0u)
        design->dfm.layer_count = requested;
      design->dfm_was_supplied = true;
      continue;
    }
    if (strcmp(constraint->kind, "track_width") == 0 ||
        strcmp(constraint->kind, "clearance") == 0) {
      if (!parse_constraint_number(constraint, &numeric) || numeric <= 0.0 ||
          numeric > (double)INT64_MAX) {
        set_error(error, COPPER_R3_ERR_RANGE, i, "constraints.value",
                  "track width and clearance must be positive representable "
                  "dimensions");
        return false;
      }
      int64_t requested = (int64_t)numeric;
      int64_t *field = strcmp(constraint->kind, "track_width") == 0
                           ? &design->dfm.preferred_track_width_nm
                           : &design->dfm.preferred_clearance_nm;
      if (*field > 0 && *field != requested) {
        if (!constraint->mandatory)
          continue; /* Soft preference: preserve the explicit DFM value. */
        set_error(
            error, COPPER_R3_ERR_CONFLICT, i, "constraints.value",
            "mandatory constraint conflicts with an explicit DFM preference");
        return false;
      }
      if (*field == 0)
        *field = requested;
      design->dfm_was_supplied = true;
    }
  }
  return true;
}

static CopperR3Evaluation *allocate_evaluations(Arena *arena, size_t count) {
  if (count == 0u)
    return NULL;
  CopperR3Evaluation *items =
      (CopperR3Evaluation *)arena_alloc_array(arena, sizeof(*items), count);
  if (items != NULL)
    memset(items, 0, sizeof(*items) * count);
  return items;
}

static void evaluate_constraint(Arena *arena,
                                const CopperR3Constraint *constraint,
                                const CopperDesignIntent *design,
                                const CopperDesignPipelineResult *pipeline,
                                CopperR3Evaluation *evaluation) {
  memset(evaluation, 0, sizeof(*evaluation));
  evaluation->id = constraint->id;
  evaluation->kind = constraint->kind;
  evaluation->subject = constraint->subject;
  evaluation->canonical_unit = constraint->canonical_unit != NULL
                                   ? constraint->canonical_unit
                                   : constraint->unit;
  if (constraint->has_canonical_value) {
    evaluation->has_maximum = true;
    evaluation->required_maximum = (double)constraint->canonical_value;
  }
  if (strcmp(constraint->kind, "voltage_limit") == 0 ||
      strcmp(constraint->kind, "current_limit") == 0) {
    CopperR3Quantity quantity = strcmp(constraint->kind, "voltage_limit") == 0
                                    ? COPPER_R3_Q_VOLTAGE
                                    : COPPER_R3_Q_CURRENT;
    bool measured = false;
    double actual_si = 0.0;
    size_t net_index = net_index_by_name(design, constraint->subject);
    if (quantity == COPPER_R3_Q_VOLTAGE && net_index != SIZE_MAX)
      measured = dc_net_voltage(pipeline, constraint->subject, &actual_si);
    else if (constraint->subject != NULL)
      measured = dc_component_measurement(pipeline, constraint->subject,
                                          quantity, &actual_si);
    if (!measured) {
      evaluation_set_unverified(evaluation,
                                "No compatible converged DC measurement exists "
                                "for this voltage/current limit subject.");
      return;
    }
    double actual = scale_to_canonical(quantity, actual_si);
    evaluation->has_actual = true;
    evaluation->actual_minimum = actual;
    evaluation->actual_maximum = actual;
    evaluation->verdict = actual <= evaluation->required_maximum
                              ? COPPER_R3_VERDICT_PASS
                              : COPPER_R3_VERDICT_FAIL;
    evaluation->message =
        evaluation->verdict == COPPER_R3_VERDICT_PASS
            ? "Measured DC operating value is within the declared limit."
            : "Measured DC operating value exceeds the declared limit.";
    return;
  }
  if (strcmp(constraint->kind, "net_class") == 0) {
    size_t index = net_index_by_name(design, constraint->subject);
    evaluation->verdict =
        index != SIZE_MAX &&
                text_equal(design->nets[index].net_class, constraint->value)
            ? COPPER_R3_VERDICT_UNVERIFIED
            : COPPER_R3_VERDICT_FAIL;
    evaluation->message =
        evaluation->verdict == COPPER_R3_VERDICT_FAIL
            ? "Requested net class was not applied to the logical net."
            : "Net class was applied to logical intent; electrical/physical "
              "routing behavior is not yet validated.";
    return;
  }
  if (strcmp(constraint->kind, "layer_count") == 0 ||
      strcmp(constraint->kind, "track_width") == 0 ||
      strcmp(constraint->kind, "clearance") == 0) {
    evaluation_set_unverified(
        evaluation, "Constraint is attached to the DFM intent, but no physical "
                    "PCB has been generated and checked yet.");
    return;
  }
  if (strcmp(constraint->kind, "temperature_limit") == 0) {
    evaluation_set_unverified(evaluation,
                              "Copper does not yet have a validated thermal "
                              "model for the target board/component.");
    return;
  }
  if (strcmp(constraint->kind, "keepout") == 0 ||
      strcmp(constraint->kind, "placement_group") == 0) {
    evaluation_set_unverified(evaluation,
                              "Placement geometry enforcement is deferred to "
                              "the placement/layout milestone.");
    return;
  }
  if (strcmp(constraint->kind, "fabrication") == 0) {
    evaluation_set_unverified(
        evaluation,
        "Fabrication text has been retained, but a validated fabricator "
        "profile/ruleset is required before it can be checked.");
    return;
  }
  evaluation_set_unverified(
      evaluation, "Constraint kind is not evaluated by the current pipeline.");
  (void)arena;
}

static void count_verdict(CopperR3PipelineResult *out,
                          CopperR3Verdict verdict) {
  if (verdict == COPPER_R3_VERDICT_PASS)
    ++out->pass_count;
  else if (verdict == COPPER_R3_VERDICT_FAIL)
    ++out->fail_count;
  else
    ++out->unverified_count;
}

static CopperDesignStateStatus
record_r3_evidence(CopperDesignState *state,
                   const CopperR3Evaluation *evaluation, bool is_constraint,
                   CopperDesignStateError *error) {
  CopperEvidenceSpec evidence;
  char key[COPPER_DESIGN_STATE_KEY_MAX + 1u];
  int written = snprintf(key, sizeof(key), "r3.%s.%s",
                         is_constraint ? "constraint" : "requirement",
                         evaluation->id != NULL ? evaluation->id : "unknown");
  if (written < 0 || (size_t)written >= sizeof(key))
    return COPPER_DESIGN_STATE_ERR_RANGE;
  memset(&evidence, 0, sizeof(evidence));
  evidence.key = key;
  evidence.category =
      is_constraint ? ((evaluation->kind != NULL &&
                        (strcmp(evaluation->kind, "current_limit") == 0 ||
                         strcmp(evaluation->kind, "voltage_limit") == 0 ||
                         strcmp(evaluation->kind, "net_class") == 0))
                           ? COPPER_EVIDENCE_ELECTRICAL
                           : COPPER_EVIDENCE_DFM)
      : (evaluation->kind != NULL && strcmp(evaluation->kind, "cost") == 0)
          ? COPPER_EVIDENCE_GENERAL
          : COPPER_EVIDENCE_ELECTRICAL;
  evidence.severity = evaluation->verdict == COPPER_R3_VERDICT_FAIL
                          ? COPPER_EVIDENCE_ERROR
                      : evaluation->verdict == COPPER_R3_VERDICT_UNVERIFIED
                          ? COPPER_EVIDENCE_WARNING
                          : COPPER_EVIDENCE_INFO;
  evidence.verdict = evaluation->verdict == COPPER_R3_VERDICT_PASS
                         ? COPPER_EVIDENCE_VERDICT_PASS
                     : evaluation->verdict == COPPER_R3_VERDICT_FAIL
                         ? COPPER_EVIDENCE_VERDICT_FAIL
                         : COPPER_EVIDENCE_VERDICT_UNVERIFIED;
  evidence.subject = evaluation->subject;
  evidence.metric = evaluation->kind;
  evidence.message = evaluation->message;
  evidence.unit = evaluation->canonical_unit;
  evidence.source_artifact_key = "pipeline.intent";
  evidence.has_actual = evaluation->has_actual;
  evidence.actual = evaluation->actual_minimum;
  evidence.has_lower_bound = evaluation->has_minimum;
  evidence.lower_bound = evaluation->required_minimum;
  evidence.has_upper_bound = evaluation->has_maximum;
  evidence.upper_bound = evaluation->required_maximum;
  return copper_design_state_record_evidence(state, &evidence, error);
}

CopperR3Status
copper_r3_pipeline_run(Arena *arena, const CopperR3Intent *intent,
                       const CopperDesignPipelineOptions *pipeline_options,
                       CopperR3PipelineResult *out) {
  CopperDesignIntent adapted;
  CopperDesignPipelineOptions options;
  CopperR3Error error;
  if (arena == NULL || intent == NULL || out == NULL)
    return COPPER_R3_ERR_ARGUMENT;
  memset(out, 0, sizeof(*out));
  out->readiness = copper_r3_readiness(intent);
  out->pipeline_status = COPPER_DESIGN_PIPELINE_ERR_INTENT;
  if (out->readiness != COPPER_R3_READY)
    return COPPER_R3_ERR_CONFLICT;
  if (!intent->has_design)
    return COPPER_R3_ERR_ARGUMENT;
  if (pipeline_options == NULL) {
    return COPPER_R3_ERR_ARGUMENT;
  }
  adapted = intent->design;
  if (!apply_constraints(arena, intent, &adapted, &error))
    return error.status;

  options = *pipeline_options;
  CopperDesignPipelineStatus pipeline_status =
      copper_design_pipeline_run(arena, &adapted, &options, &out->pipeline);
  out->pipeline_status = pipeline_status;
  out->pipeline_executed = true;
  out->design_adapted = true;
  out->pipeline.parsed_intent = adapted;
  out->pipeline.intent = &out->pipeline.parsed_intent;
  out->pipeline.intent_parsed = true;

  out->requirement_count = intent->requirement_count;
  out->constraint_count = intent->constraint_count;
  out->requirements = allocate_evaluations(arena, out->requirement_count);
  out->constraints = allocate_evaluations(arena, out->constraint_count);
  if ((out->requirement_count != 0u && out->requirements == NULL) ||
      (out->constraint_count != 0u && out->constraints == NULL))
    return COPPER_R3_ERR_MEMORY;

  for (size_t i = 0u; i < out->requirement_count; ++i) {
    evaluate_requirement(arena, &intent->requirements[i], &out->pipeline,
                         &out->requirements[i]);
    count_verdict(out, out->requirements[i].verdict);
  }
  for (size_t i = 0u; i < out->constraint_count; ++i) {
    evaluate_constraint(arena, &intent->constraints[i], &adapted,
                        &out->pipeline, &out->constraints[i]);
    count_verdict(out, out->constraints[i].verdict);
  }

  if (options.design_state != NULL &&
      copper_design_state_has_candidate(options.design_state)) {
    CopperDesignStateError state_error;
    CopperArtifactView artifact;
    bool source_artifact_available =
        copper_design_state_get_artifact(
            options.design_state, COPPER_DESIGN_STATE_CANDIDATE,
            "pipeline.intent", &artifact,
            &state_error) == COPPER_DESIGN_STATE_OK;
    if (source_artifact_available) {
      for (size_t i = 0u; i < out->requirement_count; ++i) {
        CopperDesignStateStatus status = record_r3_evidence(
            options.design_state, &out->requirements[i], false, &state_error);
        if (status != COPPER_DESIGN_STATE_OK)
          return COPPER_R3_ERR_CONFLICT;
      }
      for (size_t i = 0u; i < out->constraint_count; ++i) {
        CopperDesignStateStatus status = record_r3_evidence(
            options.design_state, &out->constraints[i], true, &state_error);
        if (status != COPPER_DESIGN_STATE_OK)
          return COPPER_R3_ERR_CONFLICT;
      }
    }
  }
  return COPPER_R3_OK;
}

static bool build_event_target(const CopperDesignState *state, const char *kind,
                               const char *id, char *out, size_t capacity) {
  const char *project_id = copper_design_state_project_id(state);
  if (project_id == NULL || kind == NULL || id == NULL || out == NULL ||
      capacity == 0u)
    return false;
  int count = snprintf(out, capacity, "r3:%s:%s:%s", project_id, kind, id);
  return count >= 0 && (size_t)count < capacity;
}

CopperR3Status copper_r3_assumption_set_state(CopperR3Intent *intent,
                                              const char *assumption_id,
                                              CopperR3AssumptionState new_state,
                                              const char *actor,
                                              CopperDesignState *design_state,
                                              CopperR3Error *error) {
  if (error != NULL)
    memset(error, 0, sizeof(*error));
  if (intent == NULL || assumption_id == NULL || assumption_id[0] == '\0' ||
      actor == NULL || actor[0] == '\0' || design_state == NULL ||
      (new_state != COPPER_R3_ASSUMPTION_CONFIRMED &&
       new_state != COPPER_R3_ASSUMPTION_REJECTED)) {
    set_error(error, COPPER_R3_ERR_ARGUMENT, SIZE_MAX, "assumption",
              "valid intent, ID, actor, state manager and terminal state are "
              "required");
    return COPPER_R3_ERR_ARGUMENT;
  }
  if (!copper_design_state_has_candidate(design_state)) {
    set_error(
        error, COPPER_R3_ERR_CONFLICT, SIZE_MAX, "design_state",
        "an active candidate revision is required for a trusted decision");
    return COPPER_R3_ERR_CONFLICT;
  }
  size_t index = SIZE_MAX;
  for (size_t i = 0u; i < intent->assumption_count; ++i)
    if (text_equal(intent->assumptions[i].id, assumption_id)) {
      index = i;
      break;
    }
  if (index == SIZE_MAX) {
    set_error(error, COPPER_R3_ERR_SCHEMA, SIZE_MAX, "assumption.id",
              "assumption ID was not found");
    return COPPER_R3_ERR_SCHEMA;
  }
  CopperR3Assumption *assumption = &intent->assumptions[index];
  if (assumption->state != COPPER_R3_ASSUMPTION_PROPOSED) {
    set_error(
        error, COPPER_R3_ERR_CONFLICT, index, "assumption.state",
        "only a proposed assumption can receive its first trusted decision");
    return COPPER_R3_ERR_CONFLICT;
  }
  char target[COPPER_DESIGN_STATE_TEXT_MAX + 1u];
  if (!build_event_target(design_state, "assumption", assumption_id, target,
                          sizeof(target))) {
    set_error(error, COPPER_R3_ERR_RANGE, index, "assumption.id",
              "assumption event target exceeds Design State limits");
    return COPPER_R3_ERR_RANGE;
  }
  const char *after =
      new_state == COPPER_R3_ASSUMPTION_CONFIRMED ? "confirmed" : "rejected";
  CopperDesignEventSpec event;
  memset(&event, 0, sizeof(event));
  event.action = "r3.assumption.state";
  event.actor = actor;
  event.target = target;
  event.message =
      "Trusted user/application decision recorded for an R3 assumption.";
  event.before_value = "proposed";
  event.after_value = after;
  CopperDesignStateError state_error;
  CopperDesignStateStatus state_status =
      copper_design_state_record_event(design_state, &event, &state_error);
  if (state_status != COPPER_DESIGN_STATE_OK) {
    set_error(error, COPPER_R3_ERR_CONFLICT, index, "design_state",
              state_error.message);
    return COPPER_R3_ERR_CONFLICT;
  }
  assumption->state = new_state;
  return COPPER_R3_OK;
}

CopperR3Status copper_r3_clarification_resolve(
    Arena *arena, CopperR3Intent *intent, const char *clarification_id,
    const char *resolution, const char *actor, CopperDesignState *design_state,
    CopperR3Error *error) {
  if (error != NULL)
    memset(error, 0, sizeof(*error));
  if (arena == NULL || intent == NULL || clarification_id == NULL ||
      clarification_id[0] == '\0' || resolution == NULL ||
      resolution[0] == '\0' || actor == NULL || actor[0] == '\0' ||
      design_state == NULL) {
    set_error(
        error, COPPER_R3_ERR_ARGUMENT, SIZE_MAX, "clarification",
        "arena, intent, ID, resolution, actor and state manager are required");
    return COPPER_R3_ERR_ARGUMENT;
  }
  if (!copper_design_state_has_candidate(design_state)) {
    set_error(
        error, COPPER_R3_ERR_CONFLICT, SIZE_MAX, "design_state",
        "an active candidate revision is required to resolve a clarification");
    return COPPER_R3_ERR_CONFLICT;
  }
  size_t index = SIZE_MAX;
  for (size_t i = 0u; i < intent->clarification_count; ++i)
    if (text_equal(intent->clarifications[i].id, clarification_id)) {
      index = i;
      break;
    }
  if (index == SIZE_MAX) {
    set_error(error, COPPER_R3_ERR_SCHEMA, SIZE_MAX, "clarification.id",
              "clarification ID was not found");
    return COPPER_R3_ERR_SCHEMA;
  }
  CopperR3Clarification *clarification = &intent->clarifications[index];
  if (clarification->resolved) {
    set_error(error, COPPER_R3_ERR_CONFLICT, index, "clarification.resolved",
              "clarification has already been resolved");
    return COPPER_R3_ERR_CONFLICT;
  }
  size_t resolution_length = strlen(resolution);
  char *copy = (char *)arena_alloc(arena, resolution_length + 1u);
  if (copy == NULL) {
    set_error(error, COPPER_R3_ERR_MEMORY, index, "clarification.resolution",
              "could not allocate resolution text");
    return COPPER_R3_ERR_MEMORY;
  }
  memcpy(copy, resolution, resolution_length + 1u);
  char target[COPPER_DESIGN_STATE_TEXT_MAX + 1u];
  if (!build_event_target(design_state, "clarification", clarification_id,
                          target, sizeof(target))) {
    set_error(error, COPPER_R3_ERR_RANGE, index, "clarification.id",
              "clarification event target exceeds Design State limits");
    return COPPER_R3_ERR_RANGE;
  }
  CopperDesignEventSpec event;
  memset(&event, 0, sizeof(event));
  event.action = "r3.clarification.resolved";
  event.actor = actor;
  event.target = target;
  event.message = clarification->question;
  event.before_value = "unresolved";
  event.after_value = copy;
  CopperDesignStateError state_error;
  CopperDesignStateStatus state_status =
      copper_design_state_record_event(design_state, &event, &state_error);
  if (state_status != COPPER_DESIGN_STATE_OK) {
    set_error(error, COPPER_R3_ERR_CONFLICT, index, "design_state",
              state_error.message);
    return COPPER_R3_ERR_CONFLICT;
  }
  clarification->resolution = copy;
  clarification->resolved = true;
  return COPPER_R3_OK;
}

CopperR3Status copper_r3_replay_design_state_events(
    CopperR3Intent *intent, const CopperDesignState *design_state,
    CopperDesignStateSnapshot snapshot, CopperR3Error *error) {
  if (error != NULL)
    memset(error, 0, sizeof(*error));
  if (intent == NULL || design_state == NULL) {
    set_error(error, COPPER_R3_ERR_ARGUMENT, SIZE_MAX, "argument",
              "intent and Design State are required");
    return COPPER_R3_ERR_ARGUMENT;
  }
  if (snapshot != COPPER_DESIGN_STATE_COMMITTED &&
      snapshot != COPPER_DESIGN_STATE_CANDIDATE) {
    set_error(error, COPPER_R3_ERR_ARGUMENT, SIZE_MAX, "snapshot",
              "invalid Design State snapshot selector");
    return COPPER_R3_ERR_ARGUMENT;
  }
  CopperDesignStateSummary snapshot_summary;
  CopperDesignStateError summary_error;
  if (copper_design_state_get_summary(design_state, snapshot, &snapshot_summary,
                                      &summary_error) !=
      COPPER_DESIGN_STATE_OK) {
    set_error(error, COPPER_R3_ERR_CONFLICT, SIZE_MAX, "snapshot",
              summary_error.message);
    return COPPER_R3_ERR_CONFLICT;
  }
  const char *project_id = copper_design_state_project_id(design_state);
  if (project_id == NULL) {
    set_error(error, COPPER_R3_ERR_ARGUMENT, SIZE_MAX,
              "design_state.project_id",
              "Design State project ID is unavailable");
    return COPPER_R3_ERR_ARGUMENT;
  }
  char assumption_prefix[COPPER_DESIGN_STATE_TEXT_MAX + 1u];
  char clarification_prefix[COPPER_DESIGN_STATE_TEXT_MAX + 1u];
  int a_count = snprintf(assumption_prefix, sizeof(assumption_prefix),
                         "r3:%s:assumption:", project_id);
  int c_count = snprintf(clarification_prefix, sizeof(clarification_prefix),
                         "r3:%s:clarification:", project_id);
  if (a_count < 0 || c_count < 0 ||
      (size_t)a_count >= sizeof(assumption_prefix) ||
      (size_t)c_count >= sizeof(clarification_prefix)) {
    set_error(error, COPPER_R3_ERR_RANGE, SIZE_MAX, "design_state.project_id",
              "project ID is too long for R3 event replay");
    return COPPER_R3_ERR_RANGE;
  }
  size_t count = copper_design_state_event_count(design_state);
  for (size_t i = 0u; i < count; ++i) {
    CopperDesignEventView event;
    CopperDesignStateError state_error;
    if (copper_design_state_event_at(design_state, i, &event, &state_error) !=
        COPPER_DESIGN_STATE_OK)
      continue;
    if (event.target == NULL || event.action == NULL ||
        event.revision > snapshot_summary.revision)
      continue;
    if (strcmp(event.action, "r3.assumption.state") == 0 &&
        strncmp(event.target, assumption_prefix, (size_t)a_count) == 0 &&
        event.after_value != NULL) {
      const char *id = event.target + a_count;
      for (size_t ai = 0u; ai < intent->assumption_count; ++ai) {
        CopperR3Assumption *assumption = &intent->assumptions[ai];
        if (!text_equal(assumption->id, id))
          continue;
        if (strcmp(event.after_value, "confirmed") == 0)
          assumption->state = COPPER_R3_ASSUMPTION_CONFIRMED;
        else if (strcmp(event.after_value, "rejected") == 0)
          assumption->state = COPPER_R3_ASSUMPTION_REJECTED;
      }
    } else if (strcmp(event.action, "r3.clarification.resolved") == 0 &&
               strncmp(event.target, clarification_prefix, (size_t)c_count) ==
                   0 &&
               event.after_value != NULL) {
      const char *id = event.target + c_count;
      for (size_t ci = 0u; ci < intent->clarification_count; ++ci) {
        CopperR3Clarification *clarification = &intent->clarifications[ci];
        if (text_equal(clarification->id, id)) {
          clarification->resolution = event.after_value;
          clarification->resolved = true;
        }
      }
    }
  }
  return COPPER_R3_OK;
}

const char *copper_r3_verdict_name(CopperR3Verdict verdict) {
  static const char *const names[] = {"PASS", "FAIL", "UNVERIFIED"};
  return (unsigned)verdict < sizeof(names) / sizeof(names[0]) ? names[verdict]
                                                              : "UNVERIFIED";
}
