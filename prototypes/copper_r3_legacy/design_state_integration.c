#include "design_state_integration.h"

#include "filesystem.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static CopperDesignStateStatus fail(CopperDesignStateError *error,
                                    CopperDesignStateStatus status,
                                    const char *message) {
  if (error != NULL) {
    error->status = status;
    error->filesystem_status = FS_OK;
    (void)snprintf(error->message, sizeof(error->message), "%s", message);
  }
  return status;
}

static bool absolute_existing_path(const char *input, char out[FS_PATH_MAX]) {
  return input != NULL && input[0] != '\0' &&
         fs_path_absolute(out, FS_PATH_MAX, input) == FS_OK &&
         fs_file_exists(out);
}

static CopperDesignStateStatus register_file(CopperDesignState *state,
                                             const char *key,
                                             CopperArtifactType type,
                                             const char *path,
                                             CopperDesignStateError *error) {
  char absolute[FS_PATH_MAX];
  CopperArtifactSpec spec;
  if (!absolute_existing_path(path, absolute))
    return fail(error, COPPER_DESIGN_STATE_ERR_NOT_FOUND,
                "An engineering input/output file could not be resolved or "
                "does not exist.");
  memset(&spec, 0, sizeof(spec));
  spec.key = key;
  spec.type = type;
  spec.path = absolute;
  spec.status = COPPER_ARTIFACT_PASS;
  return copper_design_state_register_artifact(state, &spec, error);
}

static CopperDesignStateStatus
register_runtime(CopperDesignState *state, const char *key,
                 CopperArtifactType type, CopperArtifactStatus status,
                 const char *const *dependencies, size_t dependency_count,
                 CopperDesignStateError *error) {
  CopperArtifactSpec spec;
  memset(&spec, 0, sizeof(spec));
  spec.key = key;
  spec.type = type;
  spec.status = status;
  spec.dependencies = dependencies;
  spec.dependency_count = dependency_count;
  return copper_design_state_register_artifact(state, &spec, error);
}

static CopperEvidenceVerdict
verdict_from_finding(EngineeringFindingStatus status) {
  switch (status) {
  case ENGINEERING_FINDING_PASS:
    return COPPER_EVIDENCE_VERDICT_PASS;
  case ENGINEERING_FINDING_FAIL:
    return COPPER_EVIDENCE_VERDICT_FAIL;
  case ENGINEERING_FINDING_UNVERIFIED:
    return COPPER_EVIDENCE_VERDICT_UNVERIFIED;
  case ENGINEERING_FINDING_INFO:
  default:
    return COPPER_EVIDENCE_VERDICT_INFO;
  }
}

static CopperEvidenceSeverity
severity_from_verdict(CopperEvidenceVerdict verdict) {
  switch (verdict) {
  case COPPER_EVIDENCE_VERDICT_FAIL:
    return COPPER_EVIDENCE_ERROR;
  case COPPER_EVIDENCE_VERDICT_UNVERIFIED:
    return COPPER_EVIDENCE_WARNING;
  case COPPER_EVIDENCE_VERDICT_PASS:
    return COPPER_EVIDENCE_INFO;
  case COPPER_EVIDENCE_VERDICT_INFO:
  default:
    return COPPER_EVIDENCE_INFO;
  }
}

static CopperDesignStateStatus
record_value(CopperDesignState *state, const char *key,
             CopperEvidenceCategory category, CopperEvidenceVerdict verdict,
             const char *subject, const char *metric, const char *message,
             const char *unit, const char *source_artifact, bool has_actual,
             double actual, bool has_upper, double upper,
             CopperDesignStateError *error) {
  CopperEvidenceSpec spec;
  memset(&spec, 0, sizeof(spec));
  spec.key = key;
  spec.category = category;
  spec.severity = severity_from_verdict(verdict);
  spec.verdict = verdict;
  spec.subject = subject;
  spec.metric = metric;
  spec.message = message;
  spec.unit = unit;
  spec.source_artifact_key = source_artifact;
  spec.has_actual = has_actual && isfinite(actual);
  spec.actual = actual;
  spec.has_upper_bound = has_upper && isfinite(upper);
  spec.upper_bound = upper;
  return copper_design_state_record_evidence(state, &spec, error);
}

static void make_key(char *out, size_t capacity, const char *prefix,
                     size_t index, const char *suffix) {
  (void)snprintf(out, capacity, "%s.%06zu.%s", prefix, index, suffix);
}

static CopperArtifactStatus
dfm_artifact_status(const EngineeringLoopResult *result) {
  if (!result->dfm_attempted)
    return COPPER_ARTIFACT_UNVERIFIED;
  if (result->dfm_report.fail_count != 0u)
    return COPPER_ARTIFACT_FAIL;
  if (result->dfm_report.unverified_count != 0u)
    return COPPER_ARTIFACT_UNVERIFIED;
  return COPPER_ARTIFACT_PASS;
}

CopperDesignStateStatus copper_design_state_capture_engineering_run(
    CopperDesignState *state, const CopperDesignStateEngineeringRun *run,
    CopperDesignStateError *error) {
  static const char *const topology_deps[] = {"input.schematic",
                                              "input.netlist"};
  static const char *const circuit_deps[] = {"result.topology",
                                             "input.catalogue"};
  static const char *const mna_deps[] = {"result.circuit"};
  static const char *const physics_deps[] = {"input.board"};
  const char *dfm_deps[3];
  size_t dfm_dep_count = 0u;
  const char *json_deps[5];
  size_t json_dep_count = 0u;
  const char *report_deps[1] = {"engineering.result_json"};
  char key[128];
  CopperDesignStateStatus status;
  if (state == NULL || run == NULL || run->topology == NULL ||
      run->result == NULL || run->schematic_path == NULL ||
      run->netlist_path == NULL || run->catalogue_path == NULL ||
      run->design_json_path == NULL || run->engineering_report_path == NULL) {
    return fail(error, COPPER_DESIGN_STATE_ERR_ARGUMENT,
                "Engineering run capture requires project state, inputs, "
                "topology, result and output paths.");
  }
  if (!copper_design_state_has_candidate(state))
    return fail(
        error, COPPER_DESIGN_STATE_ERR_NO_CANDIDATE,
        "Create a candidate revision before capturing an engineering run.");

  status = register_file(state, "input.schematic", COPPER_ARTIFACT_SCHEMATIC,
                         run->schematic_path, error);
  if (status != COPPER_DESIGN_STATE_OK)
    return status;
  status = register_file(state, "input.netlist", COPPER_ARTIFACT_NETLIST,
                         run->netlist_path, error);
  if (status != COPPER_DESIGN_STATE_OK)
    return status;
  status = register_file(state, "input.catalogue", COPPER_ARTIFACT_CATALOGUE,
                         run->catalogue_path, error);
  if (status != COPPER_DESIGN_STATE_OK)
    return status;
  if (run->board_path != NULL) {
    status = register_file(state, "input.board", COPPER_ARTIFACT_PCB,
                           run->board_path, error);
    if (status != COPPER_DESIGN_STATE_OK)
      return status;
  }
  if (run->rules_path != NULL) {
    status = register_file(state, "input.rules", COPPER_ARTIFACT_OTHER,
                           run->rules_path, error);
    if (status != COPPER_DESIGN_STATE_OK)
      return status;
  }

  status = register_runtime(state, "result.topology", COPPER_ARTIFACT_TOPOLOGY,
                            run->topology_complete && run->topology->complete
                                ? COPPER_ARTIFACT_PASS
                                : COPPER_ARTIFACT_UNVERIFIED,
                            topology_deps, 2u, error);
  if (status != COPPER_DESIGN_STATE_OK)
    return status;
  status =
      register_runtime(state, "result.circuit", COPPER_ARTIFACT_CIRCUIT,
                       run->result->circuit_built ? COPPER_ARTIFACT_PASS
                                                  : COPPER_ARTIFACT_UNVERIFIED,
                       circuit_deps, 2u, error);
  if (status != COPPER_DESIGN_STATE_OK)
    return status;
  status = register_runtime(state, "result.mna", COPPER_ARTIFACT_MNA_RESULT,
                            run->result->simulation_converged
                                ? COPPER_ARTIFACT_PASS
                                : (run->result->simulation_attempted
                                       ? COPPER_ARTIFACT_FAIL
                                       : COPPER_ARTIFACT_UNVERIFIED),
                            mna_deps, 1u, error);
  if (status != COPPER_DESIGN_STATE_OK)
    return status;

  if (run->board_path != NULL)
    dfm_deps[dfm_dep_count++] = "input.board";
  if (run->rules_path != NULL)
    dfm_deps[dfm_dep_count++] = "input.rules";
  dfm_deps[dfm_dep_count++] = "result.topology";
  status = register_runtime(state, "result.dfm", COPPER_ARTIFACT_DFM_RESULT,
                            dfm_artifact_status(run->result), dfm_deps,
                            dfm_dep_count, error);
  if (status != COPPER_DESIGN_STATE_OK)
    return status;

  /* Physics is explicitly UNVERIFIED until a physical copper extractor exists.
   */
  status = register_runtime(
      state, "result.pcb_physics", COPPER_ARTIFACT_PHYSICS_RESULT,
      COPPER_ARTIFACT_UNVERIFIED, run->board_path != NULL ? physics_deps : NULL,
      run->board_path != NULL ? 1u : 0u, error);
  if (status != COPPER_DESIGN_STATE_OK)
    return status;

  json_deps[json_dep_count++] = "result.topology";
  json_deps[json_dep_count++] = "result.circuit";
  json_deps[json_dep_count++] = "result.mna";
  json_deps[json_dep_count++] = "result.dfm";
  json_deps[json_dep_count++] = "result.pcb_physics";
  char absolute_json[FS_PATH_MAX];
  if (!absolute_existing_path(run->design_json_path, absolute_json))
    return fail(error, COPPER_DESIGN_STATE_ERR_NOT_FOUND,
                "Engineering JSON output does not exist when design-state "
                "capture begins.");
  CopperArtifactSpec json_spec = {"engineering.result_json",
                                  COPPER_ARTIFACT_OTHER,
                                  absolute_json,
                                  COPPER_ARTIFACT_PASS,
                                  json_deps,
                                  json_dep_count};
  status = copper_design_state_register_artifact(state, &json_spec, error);
  if (status != COPPER_DESIGN_STATE_OK)
    return status;

  char absolute_report[FS_PATH_MAX];
  if (!absolute_existing_path(run->engineering_report_path, absolute_report))
    return fail(error, COPPER_DESIGN_STATE_ERR_NOT_FOUND,
                "Engineering text report does not exist when design-state "
                "capture begins.");
  CopperArtifactSpec report_spec = {
      "engineering.report", COPPER_ARTIFACT_REPORT,
      absolute_report,      COPPER_ARTIFACT_PASS,
      report_deps,          1u};
  status = copper_design_state_register_artifact(state, &report_spec, error);
  if (status != COPPER_DESIGN_STATE_OK)
    return status;

  /* MNA solver diagnostics. Ground is explicitly node index zero. */
  if (run->result->simulation_attempted) {
    CopperEvidenceVerdict mna_verdict = run->result->simulation_converged
                                            ? COPPER_EVIDENCE_VERDICT_PASS
                                            : COPPER_EVIDENCE_VERDICT_FAIL;
    status = record_value(
        state, "mna.scaled_residual", COPPER_EVIDENCE_ELECTRICAL,
        run->result->operating_point.diagnostics_available
            ? mna_verdict
            : COPPER_EVIDENCE_VERDICT_UNVERIFIED,
        "DC operating point", "scaled_residual",
        run->result->operating_point.diagnostics_available
            ? "Scaled solver residual returned by MNA; non-finite values mean "
              "no accepted residual was available."
            : "MNA exited before returning numerical iteration diagnostics.",
        "1", "engineering.result_json",
        run->result->operating_point.diagnostics_available,
        run->result->operating_point.scaled_residual, false, 0.0, error);
    if (status != COPPER_DESIGN_STATE_OK)
      return status;
    if (run->result->operating_point.diagnostics_available) {
      status = record_value(
          state, "mna.iterations", COPPER_EVIDENCE_ELECTRICAL, mna_verdict,
          "DC operating point", "newton_iterations",
          "Accepted Newton iteration count returned by MNA.", "count",
          "engineering.result_json", true,
          (double)run->result->operating_point.iterations, false, 0.0, error);
      if (status != COPPER_DESIGN_STATE_OK)
        return status;
      status = record_value(
          state, "mna.max_delta_v", COPPER_EVIDENCE_ELECTRICAL, mna_verdict,
          "DC operating point", "maximum_voltage_change",
          "Maximum node-voltage change in the last accepted solver iteration.",
          "V", "engineering.result_json", true,
          run->result->operating_point.max_delta_v, false, 0.0, error);
      if (status != COPPER_DESIGN_STATE_OK)
        return status;
    }
    if (run->result->simulation_converged) {
      status = record_value(
          state, "mna.gmin_used", COPPER_EVIDENCE_ELECTRICAL, mna_verdict,
          "DC operating point", "gmin_conductance",
          "Final shunt conductance used by the converged solver.", "S",
          "engineering.result_json", true,
          run->result->operating_point.gmin_used_s, false, 0.0, error);
      if (status != COPPER_DESIGN_STATE_OK)
        return status;
    }

    if (run->result->simulation_converged) {
      for (size_t ni = 0; ni < run->result->operating_point.node_voltage_count;
           ++ni) {
        const char *subject = ni == 0u ? "GND" : NULL;
        for (size_t net = 0;
             subject == NULL && net < run->result->net_node_count &&
             net < run->topology->net_count;
             ++net) {
          if (run->result->net_nodes != NULL &&
              run->result->net_nodes[net] == ni)
            subject = run->topology->nets[net].name;
        }
        if (subject == NULL)
          subject = "internal_node";
        make_key(key, sizeof(key), "mna.node", ni, "voltage");
        status =
            record_value(state, key, COPPER_EVIDENCE_ELECTRICAL,
                         COPPER_EVIDENCE_VERDICT_PASS, subject, "node_voltage",
                         "DC node voltage; node index zero is circuit ground.",
                         "V", "engineering.result_json", true,
                         run->result->operating_point.node_voltages_v[ni],
                         false, 0.0, error);
        if (status != COPPER_DESIGN_STATE_OK)
          return status;
      }
      for (size_t ei = 0;
           ei < run->result->operating_point.element_current_count &&
           ei < run->result->circuit.element_count;
           ++ei) {
        const CircuitElement *element = &run->result->circuit.elements[ei];
        make_key(key, sizeof(key), "mna.element", ei, "current");
        status = record_value(
            state, key, COPPER_EVIDENCE_ELECTRICAL,
            COPPER_EVIDENCE_VERDICT_PASS,
            element->reference != NULL ? element->reference : "element",
            "branch_current", "DC branch current in element terminal order.",
            "A", "engineering.result_json", true,
            run->result->operating_point.element_currents_a[ei], false, 0.0,
            error);
        if (status != COPPER_DESIGN_STATE_OK)
          return status;
      }
    }
  } else {
    status = record_value(
        state, "mna.not_run", COPPER_EVIDENCE_ELECTRICAL,
        COPPER_EVIDENCE_VERDICT_UNVERIFIED, "DC operating point", "simulation",
        "The engineering invocation did not attempt a DC operating-point "
        "simulation.",
        "", "engineering.result_json", false, 0.0, false, 0.0, error);
    if (status != COPPER_DESIGN_STATE_OK)
      return status;
  }

  for (size_t si = 0; si < run->result->stress_count; ++si) {
    const EngineeringComponentStress *stress = &run->result->stresses[si];
    const double values[3] = {stress->voltage_v, stress->current_a,
                              stress->power_w};
    const bool present[3] = {stress->has_voltage, stress->has_current,
                             stress->has_power};
    const EngineeringFindingStatus states[3] = {
        stress->voltage_status, stress->current_status, stress->power_status};
    const char *metrics[3] = {"voltage_stress", "current_stress",
                              "power_dissipation"};
    const char *units[3] = {"V", "A", "W"};
    const char *suffixes[3] = {"voltage", "current", "power"};
    for (size_t m = 0; m < 3u; ++m) {
      if (!present[m])
        continue;
      make_key(key, sizeof(key), "stress", si * 3u + m, suffixes[m]);
      status = record_value(
          state, key, COPPER_EVIDENCE_ELECTRICAL,
          verdict_from_finding(states[m]), stress->reference, metrics[m],
          "Component stress calculated from the DC operating point and "
          "compared with available catalogue ratings.",
          units[m], "engineering.result_json", true, values[m], false, 0.0,
          error);
      if (status != COPPER_DESIGN_STATE_OK)
        return status;
    }
  }

  for (size_t fi = 0; fi < run->result->dfm_report.count; ++fi) {
    const ReportFinding *finding = &run->result->dfm_report.findings[fi];
    CopperEvidenceVerdict verdict =
        finding->status == REPORT_PASS   ? COPPER_EVIDENCE_VERDICT_PASS
        : finding->status == REPORT_FAIL ? COPPER_EVIDENCE_VERDICT_FAIL
                                         : COPPER_EVIDENCE_VERDICT_UNVERIFIED;
    make_key(key, sizeof(key), "dfm.finding", fi, "result");
    status = record_value(
        state, key, COPPER_EVIDENCE_DFM, verdict, finding->object,
        finding->rule_id, finding->detail, finding->has_measurement ? "nm" : "",
        "engineering.result_json", finding->has_measurement,
        (double)finding->measured_nm, finding->has_measurement,
        (double)finding->limit_nm, error);
    if (status != COPPER_DESIGN_STATE_OK)
      return status;
  }

  for (size_t fi = 0; fi < run->result->finding_count; ++fi) {
    const EngineeringFinding *finding = &run->result->findings[fi];
    if (finding->status == ENGINEERING_FINDING_INFO &&
        !finding->has_measurement)
      continue;
    make_key(key, sizeof(key), "engineering.finding", fi, "result");
    status = record_value(state, key, COPPER_EVIDENCE_GENERAL,
                          verdict_from_finding(finding->status),
                          finding->reference, finding->code, finding->message,
                          "", "engineering.result_json",
                          finding->has_measurement, finding->measured,
                          finding->has_measurement, finding->limit, error);
    if (status != COPPER_DESIGN_STATE_OK)
      return status;
  }

  char event_message[512];
  (void)snprintf(
      event_message, sizeof(event_message),
      "Imported-design engineering run captured: topology=%s, circuit=%s, "
      "MNA=%s, DFM=%s. Prompt-to-native-generation and PCB physics remain "
      "outside this command.",
      run->topology_complete && run->topology->complete ? "complete"
                                                        : "incomplete",
      run->result->circuit_built ? "built" : "incomplete",
      run->result->simulation_converged
          ? "converged"
          : (run->result->simulation_attempted ? "failed" : "not-run"),
      run->result->dfm_attempted ? "executed" : "not-run");
  CopperDesignEventSpec event = {"engineering.run.captured",
                                 "copper",
                                 "engineering_loop",
                                 event_message,
                                 NULL,
                                 NULL,
                                 false};
  return copper_design_state_record_event(state, &event, error);
}

static CopperDesignStateStatus
register_file_with_deps(CopperDesignState *state, const char *key,
                        CopperArtifactType type, const char *path,
                        const char *const *deps, size_t dep_count,
                        CopperDesignStateError *error) {

  char absolute[FS_PATH_MAX];
  CopperArtifactSpec spec;

  if (!absolute_existing_path(path, absolute))
    return fail(error, COPPER_DESIGN_STATE_ERR_NOT_FOUND,
                "Generated R3/R4 artifact is missing.");

  memset(&spec, 0, sizeof(spec));
  spec.key = key;
  spec.type = type;
  spec.path = absolute;
  spec.status = COPPER_ARTIFACT_PASS;
  spec.dependencies = deps;
  spec.dependency_count = dep_count;

  return copper_design_state_register_artifact(state, &spec, error);
}

static CopperDesignStateStatus
set_capture_stage(CopperDesignState *state, CopperPipelineStage stage,
                  CopperPipelineStatus status, const char *summary,
                  const char *const *inputs, size_t input_count,
                  CopperDesignStateError *error) {

  CopperPipelineStageSpec spec;
  memset(&spec, 0, sizeof(spec));

  spec.stage = stage;
  spec.status = status;
  spec.summary = summary;
  spec.input_artifact_keys = inputs;
  spec.input_artifact_count = input_count;

  return copper_design_state_set_pipeline_stage(state, &spec, error);
}

static CopperDesignStateStatus
record_r4_evidence(CopperDesignState *state, const char *key,
                   CopperEvidenceVerdict verdict,
                   CopperEvidenceSeverity severity, const char *subject,
                   const char *metric, const char *message,
                   const char *source_artifact, CopperDesignStateError *error) {

  CopperEvidenceSpec spec;
  memset(&spec, 0, sizeof(spec));

  spec.key = key;
  spec.category = COPPER_EVIDENCE_KICAD;
  spec.severity = severity;
  spec.verdict = verdict;
  spec.subject = subject;
  spec.metric = metric;
  spec.message = message;
  spec.unit = "";
  spec.source_artifact_key = source_artifact;

  return copper_design_state_record_evidence(state, &spec, error);
}

static CopperDesignStateStatus
require_candidate_stage_pass(const CopperDesignState *state,
                             CopperPipelineStage stage,
                             CopperDesignStateError *error) {

  CopperPipelineStageView view;

  CopperDesignStateStatus status = copper_design_state_get_pipeline_stage(
      state, COPPER_DESIGN_STATE_CANDIDATE, stage, &view, error);

  if (status != COPPER_DESIGN_STATE_OK)
    return status;

  if (view.status != COPPER_PIPELINE_PASS)
    return fail(error, COPPER_DESIGN_STATE_ERR_DEPENDENCY,
                "R3 prerequisites must PASS before R4 capture.");

  return COPPER_DESIGN_STATE_OK;
}

CopperDesignStateStatus
copper_design_state_capture_r3_kicad_run(CopperDesignState *state,
                                         const CopperDesignStateR3KicadRun *run,
                                         CopperDesignStateError *error) {

  static const char *const compiler_intent_deps[] = {"r4.r3_source"};

  static const char *const schematic_deps[] = {
      "r4.compiler_intent", "pipeline.resolution", "pipeline.topology"};

  static const char *const pcb_deps[] = {
      "r4.compiler_intent", "pipeline.resolution", "pipeline.topology"};

  static const char *const project_deps[] = {"r4.schematic", "r4.pcb"};

  static const char *const manifest_deps[] = {
      "r4.compiler_intent", "r4.schematic", "r4.pcb", "r4.project"};

  static const char *const report_deps[] = {"r4.r3_source",
                                            "r4.generation_manifest"};

  static const char *const schematic_inputs[] = {
      "r4.schematic", "r4.compiler_intent", "r4.generation_manifest"};

  static const char *const pcb_inputs[] = {"r4.pcb", "r4.compiler_intent",
                                           "r4.generation_manifest"};

  static const char *const parity_inputs[] = {"r4.schematic",
                                              "pipeline.topology"};

  static const char *const board_inputs[] = {"r4.pcb"};

  static const char *const post_layout_inputs[] = {"r4.pcb", "pipeline.mna"};

  static const char *const drc_inputs[] = {"r4.schematic", "r4.pcb"};

  char copper_dir[FS_PATH_MAX];
  char compiler_intent_path[FS_PATH_MAX];
  char evidence_key[COPPER_DESIGN_STATE_KEY_MAX + 1u];

  CopperDesignStateStatus status;

  const CopperR3PipelineResult *pipeline;
  const CopperR3KicadAdapterResult *adapter;

  if (state == NULL || run == NULL || run->pipeline == NULL ||
      run->adapter == NULL) {
    return fail(error, COPPER_DESIGN_STATE_ERR_ARGUMENT,
                "State, R3 pipeline and adapter results are required.");
  }

  if (!copper_design_state_has_candidate(state)) {
    return fail(error, COPPER_DESIGN_STATE_ERR_NO_CANDIDATE,
                "An active candidate revision is required.");
  }

  pipeline = run->pipeline;
  adapter = run->adapter;

  /*
   * Do not capture output from a rejected or incomplete R3 execution.
   */
  if (pipeline->readiness != COPPER_R3_READY || !pipeline->pipeline_executed ||
      !pipeline->design_adapted ||
      pipeline->pipeline_status != COPPER_DESIGN_PIPELINE_OK ||
      pipeline->pipeline.status != COPPER_DESIGN_PIPELINE_OK ||
      pipeline->fail_count != 0u ||
      !pipeline->pipeline.engineering.simulation_converged) {

    return fail(error, COPPER_DESIGN_STATE_ERR_DEPENDENCY,
                "A READY R3 run and converged MNA baseline are required.");
  }

  /*
   * The native compiler must have completed successfully.
   * PARTIAL adapter results are allowed because generation can succeed
   * while engineering qualifications remain UNVERIFIED.
   */
  if ((adapter->status != COPPER_R3_KICAD_ADAPTER_OK &&
       adapter->status != COPPER_R3_KICAD_ADAPTER_PARTIAL) ||
      !adapter->compiler_invoked ||
      adapter->compiler_status != COPPER_KICAD_COMPILE_OK ||
      adapter->compiler.project_directory == NULL ||
      adapter->compiler.schematic_path == NULL ||
      adapter->compiler.board_path == NULL ||
      adapter->compiler.project_file_path == NULL ||
      adapter->compiler.manifest_path == NULL ||
      adapter->source_r3_path == NULL || adapter->adapter_report_path == NULL) {

    return fail(error, COPPER_DESIGN_STATE_ERR_ARGUMENT,
                "Adapter did not produce a complete native KiCad result.");
  }

  /*
   * Confirm the earlier R3 execution was captured into this
   * exact candidate, rather than a different Design State.
   */
  static const CopperPipelineStage required_stages[] = {
      COPPER_STAGE_INTENT, COPPER_STAGE_RESOLUTION, COPPER_STAGE_TOPOLOGY,
      COPPER_STAGE_CIRCUIT, COPPER_STAGE_MNA_BASELINE};

  for (size_t i = 0u; i < sizeof(required_stages) / sizeof(required_stages[0]);
       ++i) {

    status = require_candidate_stage_pass(state, required_stages[i], error);

    if (status != COPPER_DESIGN_STATE_OK)
      return status;
  }

  /*
   * The compiler's projected intent is written to:
   * <project>/.copper/intent.json
   */
  if (fs_path_join(copper_dir, sizeof(copper_dir),
                   adapter->compiler.project_directory, ".copper") != FS_OK ||
      fs_path_join(compiler_intent_path, sizeof(compiler_intent_path),
                   copper_dir, "intent.json") != FS_OK) {

    return fail(error, COPPER_DESIGN_STATE_ERR_RANGE,
                "Compiler intent path exceeds path limits.");
  }

  /*
   * Register actual file artifacts.
   * These registrations calculate and retain their SHA-256 hashes.
   */

  status =
      register_file_with_deps(state, "r4.r3_source", COPPER_ARTIFACT_INTENT,
                              adapter->source_r3_path, NULL, 0u, error);
  if (status != COPPER_DESIGN_STATE_OK)
    return status;

  status = register_file_with_deps(state, "r4.compiler_intent",
                                   COPPER_ARTIFACT_INTENT, compiler_intent_path,
                                   compiler_intent_deps, 1u, error);
  if (status != COPPER_DESIGN_STATE_OK)
    return status;

  status = register_file_with_deps(
      state, "r4.schematic", COPPER_ARTIFACT_SCHEMATIC,
      adapter->compiler.schematic_path, schematic_deps,
      sizeof(schematic_deps) / sizeof(schematic_deps[0]), error);
  if (status != COPPER_DESIGN_STATE_OK)
    return status;

  status = register_file_with_deps(
      state, "r4.pcb", COPPER_ARTIFACT_PCB, adapter->compiler.board_path,
      pcb_deps, sizeof(pcb_deps) / sizeof(pcb_deps[0]), error);
  if (status != COPPER_DESIGN_STATE_OK)
    return status;

  status = register_file_with_deps(
      state, "r4.project", COPPER_ARTIFACT_OTHER,
      adapter->compiler.project_file_path, project_deps,
      sizeof(project_deps) / sizeof(project_deps[0]), error);
  if (status != COPPER_DESIGN_STATE_OK)
    return status;

  status = register_file_with_deps(
      state, "r4.generation_manifest", COPPER_ARTIFACT_REPORT,
      adapter->compiler.manifest_path, manifest_deps,
      sizeof(manifest_deps) / sizeof(manifest_deps[0]), error);
  if (status != COPPER_DESIGN_STATE_OK)
    return status;

  status = register_file_with_deps(
      state, "r4.adapter_report", COPPER_ARTIFACT_REPORT,
      adapter->adapter_report_path, report_deps,
      sizeof(report_deps) / sizeof(report_deps[0]), error);
  if (status != COPPER_DESIGN_STATE_OK)
    return status;

  /*
   * R4 generation itself passed. The compiler also performed its
   * internal Copper parser read-back.
   */
  status = set_capture_stage(
      state, COPPER_STAGE_SCHEMATIC_GENERATION, COPPER_PIPELINE_PASS,
      "Native schematic generated and internal Copper read-back passed.",
      schematic_inputs, sizeof(schematic_inputs) / sizeof(schematic_inputs[0]),
      error);
  if (status != COPPER_DESIGN_STATE_OK)
    return status;

  status = set_capture_stage(
      state, COPPER_STAGE_PCB_GENERATION, COPPER_PIPELINE_PASS,
      "Native PCB generated and internal Copper read-back passed. Board is not "
      "routed.",
      pcb_inputs, sizeof(pcb_inputs) / sizeof(pcb_inputs[0]), error);
  if (status != COPPER_DESIGN_STATE_OK)
    return status;

  /*
   * Keep every stage beyond compiler-v1 generation honest.
   */
  status = set_capture_stage(
      state, COPPER_STAGE_NETLIST_PARITY, COPPER_PIPELINE_UNVERIFIED,
      "External KiCad ERC and schematic/netlist parity have not been run.",
      parity_inputs, 2u, error);
  if (status != COPPER_DESIGN_STATE_OK)
    return status;

  status = set_capture_stage(state, COPPER_STAGE_INITIAL_PHYSICS,
                             COPPER_PIPELINE_UNVERIFIED,
                             "Initial board contains no tracks or vias; "
                             "physical extraction is pending.",
                             board_inputs, 1u, error);
  if (status != COPPER_DESIGN_STATE_OK)
    return status;

  status = set_capture_stage(
      state, COPPER_STAGE_DFM_ROUTING, COPPER_PIPELINE_SKIPPED,
      "Placement, routing and post-route DFM are deferred to R7.", board_inputs,
      1u, error);
  if (status != COPPER_DESIGN_STATE_OK)
    return status;

  status = set_capture_stage(
      state, COPPER_STAGE_POST_DFM_PHYSICS, COPPER_PIPELINE_SKIPPED,
      "Post-DFM physical extraction awaits routed board geometry.",
      board_inputs, 1u, error);
  if (status != COPPER_DESIGN_STATE_OK)
    return status;

  status = set_capture_stage(
      state, COPPER_STAGE_POST_LAYOUT_MNA, COPPER_PIPELINE_SKIPPED,
      "Post-layout MNA awaits the R8 physical conductor network.",
      post_layout_inputs, 2u, error);
  if (status != COPPER_DESIGN_STATE_OK)
    return status;

  status = set_capture_stage(
      state, COPPER_STAGE_KICAD_DRC, COPPER_PIPELINE_UNVERIFIED,
      "Native KiCad ERC/DRC and external parity have not been executed.",
      drc_inputs, 2u, error);
  if (status != COPPER_DESIGN_STATE_OK)
    return status;

  status = set_capture_stage(
      state, COPPER_STAGE_MANUFACTURING_EXPORT, COPPER_PIPELINE_SKIPPED,
      "Gerber and Excellon export are not provided by compiler-v1.", NULL, 0u,
      error);
  if (status != COPPER_DESIGN_STATE_OK)
    return status;

  status = set_capture_stage(
      state, COPPER_STAGE_MANUFACTURING_READBACK, COPPER_PIPELINE_SKIPPED,
      "Artifact-level read-back is deferred to R6.", NULL, 0u, error);
  if (status != COPPER_DESIGN_STATE_OK)
    return status;

  /*
   * Explicit evidence: internal read-back is not the same as
   * external KiCad oracle validation.
   */
  status = record_r4_evidence(
      state, "r4.internal_readback", COPPER_EVIDENCE_VERDICT_PASS,
      COPPER_EVIDENCE_INFO, adapter->compiler.project_name,
      "copper_parser_round_trip",
      "Generated schematic and PCB passed the compiler's internal Copper "
      "parser read-back.",
      "r4.generation_manifest", error);
  if (status != COPPER_DESIGN_STATE_OK)
    return status;

  status = record_r4_evidence(
      state, "r4.kicad_oracle_pending", COPPER_EVIDENCE_VERDICT_UNVERIFIED,
      COPPER_EVIDENCE_WARNING, adapter->compiler.project_name,
      "native_kicad_erc_drc",
      "External KiCad ERC, DRC and schematic/PCB parity are pending.",
      "r4.adapter_report", error);
  if (status != COPPER_DESIGN_STATE_OK)
    return status;

  /*
   * Preserve each adapter qualification as a separate finding.
   */
  for (size_t i = 0u; i < adapter->issue_count; ++i) {
    const CopperR3KicadAdapterIssue *issue = &adapter->issues[i];

    int n = snprintf(evidence_key, sizeof(evidence_key),
                     "r4.adapter_issue.%06zu", i);
    if (n < 0 || (size_t)n >= sizeof(evidence_key))
      return fail(error, COPPER_DESIGN_STATE_ERR_RANGE,
                  "Adapter evidence key exceeds the supported length.");

    CopperEvidenceVerdict verdict =
        issue->severity == COPPER_R3_KICAD_ADAPTER_ISSUE_GAP
            ? COPPER_EVIDENCE_VERDICT_UNVERIFIED
            : COPPER_EVIDENCE_VERDICT_INFO;

    status = record_r4_evidence(
        state, evidence_key, verdict, COPPER_EVIDENCE_WARNING,
        issue->reference != NULL ? issue->reference
                                 : adapter->compiler.project_name,
        issue->code, issue->message, "r4.adapter_report", error);

    if (status != COPPER_DESIGN_STATE_OK)
      return status;
  }

  CopperDesignEventSpec event;
  memset(&event, 0, sizeof(event));

  event.action = "design.r3_r4_build.captured";
  event.actor = "copper";
  event.target = adapter->compiler.project_name;
  event.message = adapter->status == COPPER_R3_KICAD_ADAPTER_PARTIAL
                      ? "R3 and R4 outputs captured; engineering "
                        "qualifications remain UNVERIFIED."
                      : "R3 and R4 outputs captured in the candidate revision.";
  event.after_value = adapter->compiler.design_hash_sha256;

  return copper_design_state_record_event(state, &event, error);
}

CopperDesignStateStatus copper_design_state_capture_r5_drc(
    CopperDesignState *state, const R5KicadDrcReport *report,
    const char *drc_artifact_key, const char *command_artifact_key,
    bool command_scope_verified, CopperDesignStateError *error) {

  if (!state || !report || !drc_artifact_key || !command_artifact_key)
    return COPPER_DESIGN_STATE_ERR_ARGUMENT;

  CopperArtifactView artifact;

  CopperDesignStateStatus status = copper_design_state_get_artifact(
      state, COPPER_DESIGN_STATE_CANDIDATE, drc_artifact_key, &artifact, error);

  if (status != COPPER_DESIGN_STATE_OK)
    return status;

  status =
      copper_design_state_get_artifact(state, COPPER_DESIGN_STATE_CANDIDATE,
                                       command_artifact_key, &artifact, error);

  if (status != COPPER_DESIGN_STATE_OK)
    return status;

  bool known_error = report->error_count != 0u;

  /* The CLI invocation and the report metadata are independent sources of
   * scope evidence. A verified command line can establish requested severity
   * flags even when KiCad omitted included_severities from its JSON. */
  bool severity_scope_verified =
      command_scope_verified || report->scope_complete;
  bool ignored_checks_verified =
      report->ignored_check_inventory_known &&
      report->ignored_check_count == 0u;
  bool scope_verified = report->complete && severity_scope_verified &&
                        report->unknown_severity_count == 0u &&
                        ignored_checks_verified;

  CopperEvidenceVerdict verdict;

  CopperEvidenceSeverity severity;

  if (known_error) {
    verdict = COPPER_EVIDENCE_VERDICT_FAIL;
    severity = COPPER_EVIDENCE_ERROR;
  } else if (!scope_verified) {
    verdict = COPPER_EVIDENCE_VERDICT_UNVERIFIED;
    severity = COPPER_EVIDENCE_WARNING;
  } else {
    verdict = COPPER_EVIDENCE_VERDICT_PASS;
    severity = COPPER_EVIDENCE_INFO;
  }

  CopperEvidenceSpec evidence;
  memset(&evidence, 0, sizeof(evidence));

  evidence.key = "r5.kicad.drc.errors";
  evidence.category = COPPER_EVIDENCE_KICAD;
  evidence.severity = severity;
  evidence.verdict = verdict;

  evidence.subject = "PCB";
  evidence.metric = "DRC errors";
  evidence.message = "KiCad native DRC error count";
  evidence.unit = "count";

  evidence.source_artifact_key = drc_artifact_key;

  evidence.has_actual = true;
  evidence.actual = (double)report->error_count;

  status = copper_design_state_record_evidence(state, &evidence, error);

  if (status != COPPER_DESIGN_STATE_OK)
    return status;

  /*
   * Record severity-scope verification separately.
   */
  memset(&evidence, 0, sizeof(evidence));

  evidence.key = "r5.kicad.drc.severity_scope";
  evidence.category = COPPER_EVIDENCE_KICAD;

  evidence.subject = "PCB";
  evidence.metric = "DRC severity coverage";
  evidence.message = "Verification of KiCad CLI severity scope";
  evidence.unit = "";

  evidence.source_artifact_key = command_artifact_key;

  evidence.verdict = scope_verified ? COPPER_EVIDENCE_VERDICT_PASS
                                    : COPPER_EVIDENCE_VERDICT_UNVERIFIED;

  evidence.severity =
      scope_verified ? COPPER_EVIDENCE_INFO : COPPER_EVIDENCE_WARNING;

  status = copper_design_state_record_evidence(state, &evidence, error);
  if (status != COPPER_DESIGN_STATE_OK)
    return status;

  memset(&evidence, 0, sizeof(evidence));
  evidence.key = "r5.kicad.drc.excluded";
  evidence.category = COPPER_EVIDENCE_KICAD;
  evidence.severity = report->excluded_count != 0u
                          ? COPPER_EVIDENCE_WARNING
                          : COPPER_EVIDENCE_INFO;
  evidence.verdict = report->excluded_count != 0u
                         ? COPPER_EVIDENCE_VERDICT_UNVERIFIED
                         : COPPER_EVIDENCE_VERDICT_PASS;
  evidence.subject = "PCB";
  evidence.metric = "Excluded DRC findings";
  evidence.message = "KiCad excluded findings retained separately";
  evidence.unit = "count";
  evidence.source_artifact_key = drc_artifact_key;
  evidence.has_actual = true;
  evidence.actual = (double)report->excluded_count;
  status = copper_design_state_record_evidence(state, &evidence, error);
  if (status != COPPER_DESIGN_STATE_OK)
    return status;

  memset(&evidence, 0, sizeof(evidence));
  evidence.key = "r5.kicad.drc.ignored_checks";
  evidence.category = COPPER_EVIDENCE_KICAD;
  evidence.severity = ignored_checks_verified
                          ? COPPER_EVIDENCE_INFO
                          : COPPER_EVIDENCE_WARNING;
  evidence.verdict = ignored_checks_verified
                         ? COPPER_EVIDENCE_VERDICT_PASS
                         : COPPER_EVIDENCE_VERDICT_UNVERIFIED;
  evidence.subject = "PCB";
  evidence.metric = "Ignored DRC checks";
  evidence.message = "KiCad ignored-check inventory";
  evidence.unit = "count";
  evidence.source_artifact_key = drc_artifact_key;
  evidence.has_actual = report->ignored_check_inventory_known;
  evidence.actual = (double)report->ignored_check_count;
  return copper_design_state_record_evidence(state, &evidence, error);
}
