#include "netlist_verify.h"

#include <stdint.h>
#include <string.h>

typedef enum CopperKiCadPinType {
  COPPER_KICAD_PIN_INPUT = 0,
  COPPER_KICAD_PIN_OUTPUT,
  COPPER_KICAD_PIN_BIDIRECTIONAL,
  COPPER_KICAD_PIN_TRI_STATE,
  COPPER_KICAD_PIN_PASSIVE,
  COPPER_KICAD_PIN_FREE,
  COPPER_KICAD_PIN_UNSPECIFIED,
  COPPER_KICAD_PIN_POWER_IN,
  COPPER_KICAD_PIN_POWER_OUT,
  COPPER_KICAD_PIN_OPEN_COLLECTOR,
  COPPER_KICAD_PIN_OPEN_EMITTER,
  COPPER_KICAD_PIN_NO_CONNECT,
  COPPER_KICAD_PIN_TYPE_COUNT,
  COPPER_KICAD_PIN_TYPE_UNKNOWN = -1
} CopperKiCadPinType;

typedef enum CopperPinPairRule {
  COPPER_PIN_PAIR_OK = 0,
  COPPER_PIN_PAIR_CONFLICT = 1
} CopperPinPairRule;

/*
 * KiCad electrical compatibility matrix.
 *
 * Rows and columns follow CopperKiCadPinType order.
 * The matrix is symmetric.
 */
static const uint8_t g_pin_pair_matrix
    [COPPER_KICAD_PIN_TYPE_COUNT][COPPER_KICAD_PIN_TYPE_COUNT] = {

        /* in  out bi   tri  pas free unspec p_in p_out oc   oe   nc */

        {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1}, /* input */
        {0, 1, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1}, /* output */
        {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1}, /* bidirectional */
        {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1}, /* tri_state */
        {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1}, /* passive */
        {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1}, /* free */
        {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1}, /* unspecified */
        {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1}, /* power_in */
        {0, 1, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1}, /* power_out */
        {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1}, /* open_collector */
        {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1}, /* open_emitter */
        {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1}  /* no_connect */
};

static CopperKiCadPinType parse_pin_type(const char *text) {
  static const struct {
    const char *name;
    CopperKiCadPinType type;
  } names[] = {{"input", COPPER_KICAD_PIN_INPUT},
               {"output", COPPER_KICAD_PIN_OUTPUT},
               {"bidirectional", COPPER_KICAD_PIN_BIDIRECTIONAL},
               {"tri_state", COPPER_KICAD_PIN_TRI_STATE},
               {"passive", COPPER_KICAD_PIN_PASSIVE},
               {"free", COPPER_KICAD_PIN_FREE},
               {"unspecified", COPPER_KICAD_PIN_UNSPECIFIED},
               {"power_in", COPPER_KICAD_PIN_POWER_IN},
               {"power_out", COPPER_KICAD_PIN_POWER_OUT},
               {"open_collector", COPPER_KICAD_PIN_OPEN_COLLECTOR},
               {"open_emitter", COPPER_KICAD_PIN_OPEN_EMITTER},
               {"no_connect", COPPER_KICAD_PIN_NO_CONNECT}};

  if (!text || !text[0])
    return COPPER_KICAD_PIN_TYPE_UNKNOWN;

  for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
    if (strcmp(text, names[i].name) == 0)
      return names[i].type;
  }

  return COPPER_KICAD_PIN_TYPE_UNKNOWN;
}

static bool is_signal_driver(CopperKiCadPinType type) {
  /* Open-collector/emitter outputs require an external bias network and are
   * not treated as guaranteed push-pull drivers by this baseline rule set. */
  return type == COPPER_KICAD_PIN_OUTPUT ||
         type == COPPER_KICAD_PIN_POWER_OUT;
}

static bool is_unknown_or_unspecified(CopperKiCadPinType type) {
  return type == COPPER_KICAD_PIN_TYPE_UNKNOWN ||
         type == COPPER_KICAD_PIN_UNSPECIFIED;
}

static const CopperTopologyComponent *
component_for_terminal(const CopperTopology *topology, size_t terminal_index) {
  if (!topology)
    return NULL;

  for (size_t i = 0; i < topology->component_count; ++i) {
    const CopperTopologyComponent *component = &topology->components[i];

    size_t first = component->first_terminal;
    size_t count = component->terminal_count;

    if (terminal_index >= first && terminal_index - first < count)
      return component;
  }

  return NULL;
}

static bool external_source_matches_net(
    const CopperTopology *topology, size_t net_index,
    const CopperTopologyNet *net) {
  if (!topology || !net || !net->has_source || !net->source_kind ||
      !net->source_reference || !net->source_reference[0] ||
      !net->source_pin || !net->source_pin[0])
    return false;

  if (strcmp(net->source_kind, "external_power") != 0 &&
      strcmp(net->source_kind, "external_signal") != 0)
    return false;

  size_t matches = 0u;
  for (size_t ci = 0; ci < topology->component_count; ++ci) {
    const CopperTopologyComponent *component = &topology->components[ci];
    if (!component->reference ||
        strcmp(component->reference, net->source_reference) != 0)
      continue;

    size_t first = (size_t)component->first_terminal;
    size_t count = (size_t)component->terminal_count;
    if (first > topology->terminal_count ||
        count > topology->terminal_count - first)
      return false;

    for (size_t ti = first; ti < first + count; ++ti) {
      const CopperTopologyTerminal *terminal = &topology->terminals[ti];
      if (!terminal->number ||
          strcmp(terminal->number, net->source_pin) != 0)
        continue;
      ++matches;
      if (terminal->net_index != net_index || terminal->no_connect ||
          parse_pin_type(terminal->electrical_type) ==
              COPPER_KICAD_PIN_NO_CONNECT)
        return false;
    }
  }
  return matches == 1u;
}

static bool add_issue(CopperNetlistVerifyResult *result,
                      CopperNetlistVerifySeverity severity, const char *rule_id,
                      const char *reason_code, const char *reference,
                      const char *pin, const char *net, const char *message) {
  if (!result)
    return false;

  if (result->issue_count >= result->issue_capacity) {
    ++result->dropped_issue_count;
    result->complete = false;
    return false;
  }

  CopperNetlistVerifyIssue *issue = &result->issues[result->issue_count++];

  issue->severity = severity;
  issue->rule_id = rule_id;
  issue->reason_code = reason_code;
  issue->reference = reference;
  issue->pin = pin;
  issue->net = net;
  issue->message = message;

  if (severity == COPPER_NETLIST_VERIFY_FAILURE)
    ++result->fail_count;
  else if (severity == COPPER_NETLIST_VERIFY_GAP)
    ++result->unverified_count;
  else if (severity == COPPER_NETLIST_VERIFY_WARNING)
    ++result->warning_count;
  else
    ++result->pass_count;

  return true;
}

static bool checked_issue_capacity(size_t terminals, size_t nets,
                                   size_t *out_capacity) {
  size_t pairs = 0u;
  size_t capacity;

  if (!out_capacity)
    return false;

  if (terminals > 1u) {
    if (terminals > SIZE_MAX / (terminals - 1u))
      return false;

    pairs = (terminals * (terminals - 1u)) / 2u;
  }

  if (terminals > (SIZE_MAX - 16u) / 6u)
    return false;

  capacity = terminals * 6u + 16u;

  if (nets > (SIZE_MAX - capacity) / 4u)
    return false;

  capacity += nets * 4u;

  if (pairs > SIZE_MAX - capacity)
    return false;

  capacity += pairs;
  *out_capacity = capacity;

  return true;
}

CopperNetlistVerifyOptions copper_netlist_verify_default_options(void) {
  CopperNetlistVerifyOptions options;

  options.require_footprint_pad_mapping = true;
  options.require_electrical_pin_types = true;
  options.single_connection_policy = COPPER_SINGLE_CONNECTION_WARN;

  return options;
}

static CopperNetlistVerifyStatus
finalize_result(CopperNetlistVerifyResult *out) {
  if (!out)
    return COPPER_NETLIST_VERIFY_ERR_ARGUMENT;

  if (out->dropped_issue_count != 0u)
    out->complete = false;

  if (out->fail_count != 0u)
    out->status = COPPER_NETLIST_VERIFY_FAIL;
  else if (out->unverified_count != 0u || !out->complete)
    out->status = COPPER_NETLIST_VERIFY_UNVERIFIED;
  else
    out->status = COPPER_NETLIST_VERIFY_PASS;

  out->passed = out->status == COPPER_NETLIST_VERIFY_PASS;

  return out->status;
}

CopperNetlistVerifyStatus
copper_netlist_verify(Arena *arena, const CopperTopology *topology,
                      const CopperNetlistVerifyOptions *provided_options,
                      CopperNetlistVerifyResult *out) {
  CopperNetlistVerifyOptions defaults;
  const CopperNetlistVerifyOptions *options = provided_options;
  size_t issue_capacity;

  if (out)
    memset(out, 0, sizeof(*out));

  if (!arena || !topology || !out || !topology->arena ||
      (topology->component_count && !topology->components) ||
      (topology->terminal_count && !topology->terminals) ||
      (topology->net_count && !topology->nets))
    return COPPER_NETLIST_VERIFY_ERR_ARGUMENT;

  if (!options) {
    defaults = copper_netlist_verify_default_options();
    options = &defaults;
  }

  if (options->single_connection_policy < COPPER_SINGLE_CONNECTION_IGNORE ||
      options->single_connection_policy > COPPER_SINGLE_CONNECTION_FAIL)
    return COPPER_NETLIST_VERIFY_ERR_ARGUMENT;

  if (!checked_issue_capacity(topology->terminal_count, topology->net_count,
                              &issue_capacity))
    return COPPER_NETLIST_VERIFY_ERR_MEMORY;

  out->issues = (CopperNetlistVerifyIssue *)arena_alloc_array(
      arena, sizeof(*out->issues), issue_capacity);

  if (!out->issues)
    return COPPER_NETLIST_VERIFY_ERR_MEMORY;

  memset(out->issues, 0, issue_capacity * sizeof(*out->issues));

  out->issue_capacity = issue_capacity;
  out->complete = true;

  /*
   * Structural graph integrity is checked independently.
   * An incomplete graph is diagnosed at terminal level below.
   */
  CopperTopologyStatus topology_status = copper_topology_validate(topology);

  if (topology_status != COPPER_TOPOLOGY_OK &&
      topology_status != COPPER_TOPOLOGY_INCOMPLETE) {

    (void)add_issue(out, COPPER_NETLIST_VERIFY_FAILURE,
                    "netlist.topology_structure", "TOPOLOGY_INVALID", NULL,
                    NULL, NULL,
                    "Topology structure or connection indices are invalid.");

    return finalize_result(out);
  }

  if (topology->issue_count != 0u) {
    (void)add_issue(out, COPPER_NETLIST_VERIFY_FAILURE,
                    "netlist.topology_issues", "TOPOLOGY_HAS_ISSUES", NULL,
                    NULL, NULL,
                    "Topology contains unresolved construction issues.");
  }

  /* ---------------------------------------------------------
     Terminal-level validation
     --------------------------------------------------------- */

  for (size_t i = 0; i < topology->terminal_count; ++i) {
    const CopperTopologyTerminal *terminal = &topology->terminals[i];

    const CopperTopologyComponent *component =
        component_for_terminal(topology, i);

    if (!component) {
      (void)add_issue(out, COPPER_NETLIST_VERIFY_FAILURE,
                      "netlist.terminal_owner", "TERMINAL_OWNER_MISSING", NULL,
                      terminal->number, NULL,
                      "Terminal is not owned by a topology component.");

      continue;
    }

    if (options->require_footprint_pad_mapping &&
        (!terminal->footprint_pad || !terminal->footprint_pad[0])) {

      (void)add_issue(out, COPPER_NETLIST_VERIFY_FAILURE,
                      "netlist.pin_pad_mapping",
                      "FOOTPRINT_PAD_MAPPING_MISSING", component->reference,
                      terminal->number, NULL,
                      "Symbol terminal has no explicit footprint-pad mapping.");
    }

    if (terminal->net_index == COPPER_TOPOLOGY_NO_NET &&
        !terminal->no_connect) {

      (void)add_issue(
          out, COPPER_NETLIST_VERIFY_FAILURE, "netlist.pin_unconnected",
          "PIN_NOT_CONNECTED_OR_NO_CONNECT", component->reference,
          terminal->number, NULL,
          "Pin is neither assigned to a net nor explicitly marked no-connect.");
    }

    if (terminal->no_connect && terminal->net_index != COPPER_TOPOLOGY_NO_NET) {

      (void)add_issue(
          out, COPPER_NETLIST_VERIFY_FAILURE, "netlist.no_connect_conflict",
          "NO_CONNECT_PIN_ON_NET", component->reference, terminal->number,
          terminal->net_index < topology->net_count
              ? topology->nets[terminal->net_index].name
              : NULL,
          "A terminal cannot be both no-connect and assigned to a net.");
    }

    CopperKiCadPinType pin_type = parse_pin_type(terminal->electrical_type);

    if (options->require_electrical_pin_types &&
        pin_type == COPPER_KICAD_PIN_TYPE_UNKNOWN) {

      (void)add_issue(out, COPPER_NETLIST_VERIFY_GAP,
                      "netlist.pin_electrical_type",
                      "PIN_ELECTRICAL_TYPE_UNRECOGNIZED", component->reference,
                      terminal->number,
                      terminal->net_index < topology->net_count
                          ? topology->nets[terminal->net_index].name
                          : NULL,
                      "KiCad electrical pin type is missing or unrecognized.");

    } else if (options->require_electrical_pin_types &&
               pin_type == COPPER_KICAD_PIN_UNSPECIFIED) {

      (void)add_issue(out, COPPER_NETLIST_VERIFY_GAP,
                      "netlist.pin_electrical_type",
                      "PIN_ELECTRICAL_TYPE_UNSPECIFIED", component->reference,
                      terminal->number,
                      terminal->net_index < topology->net_count
                          ? topology->nets[terminal->net_index].name
                          : NULL,
                      "KiCad marks this pin's electrical type as unspecified.");
    }

    if (pin_type == COPPER_KICAD_PIN_NO_CONNECT &&
        terminal->net_index != COPPER_TOPOLOGY_NO_NET) {

      (void)add_issue(
          out, COPPER_NETLIST_VERIFY_FAILURE, "netlist.no_connect_pin_type",
          "NO_CONNECT_TYPE_CONNECTED", component->reference, terminal->number,
          topology->nets[terminal->net_index].name,
          "A KiCad no_connect pin type is assigned to an electrical net.");
    }

    if (terminal->has_part_electrical_spec &&
        terminal->part_electrical_spec.role == PART_PIN_ROLE_NO_CONNECT &&
        terminal->net_index != COPPER_TOPOLOGY_NO_NET) {

      (void)add_issue(
          out, COPPER_NETLIST_VERIFY_FAILURE, "netlist.part_role_no_connect",
          "PART_NO_CONNECT_ROLE_CONNECTED", component->reference,
          terminal->number, topology->nets[terminal->net_index].name,
          "Catalogue metadata declares this terminal no-connect, but it is "
          "connected.");
    }
  }

  /* ---------------------------------------------------------
     Net-level validation
     --------------------------------------------------------- */

  for (size_t ni = 0; ni < topology->net_count; ++ni) {
    const CopperTopologyNet *net = &topology->nets[ni];

    size_t connected_count = 0u;
    size_t input_count = 0u;
    size_t power_input_count = 0u;

    bool signal_driver = false;
    bool power_driver = false;
    bool unknown_type = false;

    bool external_source_valid =
        net->has_source && external_source_matches_net(topology, ni, net);
    bool external_signal = external_source_valid &&
                           strcmp(net->source_kind, "external_signal") == 0;
    bool external_power = external_source_valid &&
                          strcmp(net->source_kind, "external_power") == 0;

    if (net->has_source && !external_source_valid) {
      (void)add_issue(out, COPPER_NETLIST_VERIFY_FAILURE,
                      "netlist.external_source_reference",
                      "EXTERNAL_SOURCE_NOT_ON_NET", net->source_reference,
                      net->source_pin, net->name,
                      "External source must identify exactly one real terminal connected to this exact net.");
    } else if (external_source_valid && !net->source_user_confirmed) {
      (void)add_issue(out, COPPER_NETLIST_VERIFY_GAP,
                      "netlist.external_source",
                      "EXTERNAL_SOURCE_UNCONFIRMED", net->source_reference,
                      net->source_pin, net->name,
                      "External source declaration has not been explicitly confirmed by the user.");
    }

    const CopperTopologyTerminal *first_terminal = NULL;
    const CopperTopologyComponent *first_component = NULL;
    size_t first_terminal_index = SIZE_MAX;

    /* Count connected terminals and driver classes. */
    for (size_t ti = 0; ti < topology->terminal_count; ++ti) {
      const CopperTopologyTerminal *terminal = &topology->terminals[ti];

      if (terminal->net_index != ni)
        continue;

      ++connected_count;

      if (!first_terminal) {
        first_terminal = terminal;
        first_terminal_index = ti;
      }

      CopperKiCadPinType type = parse_pin_type(terminal->electrical_type);

      if (options->require_electrical_pin_types &&
          is_unknown_or_unspecified(type))
        unknown_type = true;

      if (type == COPPER_KICAD_PIN_INPUT)
        ++input_count;

      if (type == COPPER_KICAD_PIN_POWER_IN)
        ++power_input_count;

      if (is_signal_driver(type))
        signal_driver = true;

      if (type == COPPER_KICAD_PIN_POWER_OUT)
        power_driver = true;
    }

    if (connected_count == 0u) {
      (void)add_issue(out, COPPER_NETLIST_VERIFY_FAILURE, "netlist.empty_net",
                      "NET_HAS_NO_TERMINALS", NULL, NULL, net->name,
                      "Declared net contains no connected symbol terminals.");

      continue;
    }

    if (connected_count == 1u &&
        options->single_connection_policy != COPPER_SINGLE_CONNECTION_IGNORE) {

      first_component = component_for_terminal(topology, first_terminal_index);

      CopperNetlistVerifySeverity severity =
          options->single_connection_policy == COPPER_SINGLE_CONNECTION_FAIL
              ? COPPER_NETLIST_VERIFY_FAILURE
              : COPPER_NETLIST_VERIFY_WARNING;

      (void)add_issue(out, severity, "netlist.single_connection",
                      "NET_HAS_ONE_TERMINAL",
                      first_component ? first_component->reference : NULL,
                      first_terminal ? first_terminal->number : NULL, net->name,
                      "Net has one connected terminal; check whether it is an "
                      "intentional board boundary or test point.");
    }

    /* Pairwise pin electrical conflict matrix. */
    for (size_t a = 0; a < topology->terminal_count; ++a) {
      const CopperTopologyTerminal *ta = &topology->terminals[a];

      if (ta->net_index != ni)
        continue;

      CopperKiCadPinType type_a = parse_pin_type(ta->electrical_type);

      if (type_a == COPPER_KICAD_PIN_TYPE_UNKNOWN)
        continue;

      for (size_t b = a + 1u; b < topology->terminal_count; ++b) {
        const CopperTopologyTerminal *tb = &topology->terminals[b];

        if (tb->net_index != ni)
          continue;

        CopperKiCadPinType type_b = parse_pin_type(tb->electrical_type);

        if (type_b == COPPER_KICAD_PIN_TYPE_UNKNOWN)
          continue;

        if (g_pin_pair_matrix[type_a][type_b] != COPPER_PIN_PAIR_CONFLICT)
          continue;

        const CopperTopologyComponent *owner =
            component_for_terminal(topology, a);

        (void)add_issue(out, COPPER_NETLIST_VERIFY_FAILURE,
                        "netlist.pin_type_conflict",
                        "ELECTRICAL_PIN_TYPE_CONFLICT",
                        owner ? owner->reference : NULL, ta->number, net->name,
                        "Two pins on this net have a conflicting KiCad "
                        "electrical pin-type pair.");

        break;
      }
    }

    /* A known input needs a guaranteed signal driver. */
    if (input_count != 0u && !signal_driver) {
      if (external_signal && net->source_user_confirmed) {
        /* Explicit trusted source declaration satisfies this boundary. */
      } else if (!external_signal) {
        (void)add_issue(
            out,
            unknown_type ? COPPER_NETLIST_VERIFY_GAP
                         : COPPER_NETLIST_VERIFY_FAILURE,
            "netlist.input_driver",
            unknown_type ? "DRIVER_STATUS_UNKNOWN" : "INPUT_HAS_NO_DRIVER",
            NULL, NULL, net->name,
            unknown_type
                ? "Another pin has an unknown electrical type; driver "
                  "verification is incomplete."
                : "Net contains input pins but no guaranteed signal driver.");
      }
    }

    /* A power input needs a power output or a later explicit
       external-source declaration (Batch 7). */
    if (power_input_count != 0u && !power_driver) {
      if (external_power && net->source_user_confirmed) {
        /* Explicit trusted source declaration satisfies this boundary. */
      } else if (!external_power) {
        (void)add_issue(
            out,
            unknown_type ? COPPER_NETLIST_VERIFY_GAP
                         : COPPER_NETLIST_VERIFY_FAILURE,
            "netlist.power_driver",
            unknown_type ? "POWER_SOURCE_STATUS_UNKNOWN"
                         : "POWER_INPUT_HAS_NO_SOURCE",
            NULL, NULL, net->name,
            unknown_type
                ? "Another pin has an unknown electrical type; power-source "
                  "verification is incomplete."
                : "Net contains power-input pins but no power-output pin.");
      }
    }
  }

  return finalize_result(out);
}

const char *
copper_netlist_verify_status_name(CopperNetlistVerifyStatus status) {
  static const char *const names[] = {"PASS", "FAIL", "UNVERIFIED",
                                      "ERR_ARGUMENT", "ERR_MEMORY"};

  return (unsigned)status < sizeof(names) / sizeof(names[0]) ? names[status]
                                                             : "UNKNOWN";
}

const char *
copper_netlist_verify_severity_name(CopperNetlistVerifySeverity severity) {
  static const char *const names[] = {"INFO", "WARNING", "FAIL", "UNVERIFIED"};

  return (unsigned)severity < sizeof(names) / sizeof(names[0]) ? names[severity]
                                                               : "UNKNOWN";
}
