#include "gerber.h"

#include <limits.h>
#include <string.h>

typedef struct GerberCommandSlice {
  const char *data;
  size_t length;
  size_t source_offset;
  bool extended;
  bool eof;
} GerberCommandSlice;

typedef struct GerberState {
  G2Point current;
  bool has_current;
  uint32_t current_aperture;
  GerberInterpolation interpolation;
  GerberPolarity polarity;
  GerberApertureTransform transform;
  bool multi_quadrant;
  bool arc_mode_selected;
  bool in_region;
  uint32_t region_id;
  bool in_macro;
  bool in_aperture_block;
  bool in_step_repeat;
  bool format_seen;
  bool units_seen;
  bool operation_seen;
  bool region_contour_active;
  bool region_contour_has_draw;
  G2Point region_contour_start;
  uint64_t sequence;
} GerberState;

static GerberStatus gerber_next_command(const char *source, size_t length,
                                        size_t *cursor, bool *inside_extended,
                                        GerberCommandSlice *out) {
  if (!source || !cursor || !inside_extended || !out || *cursor > length)
    return GERBER_ERR_ARGUMENT;
  memset(out, 0, sizeof(*out));
  size_t start = SIZE_MAX;
  bool command_extended = false;
  for (size_t i = *cursor; i < length; ++i) {
    char c = source[i];
    if (c == '%') {
      if (start != SIZE_MAX)
        return GERBER_ERR_SYNTAX;
      *inside_extended = !*inside_extended;
      continue;
    }
    if (c == '*') {
      if (start == SIZE_MAX)
        continue;
      out->data = source + start;
      out->length = i - start;
      out->source_offset = start;
      out->extended = command_extended;
      *cursor = i + 1u;
      return GERBER_OK;
    }
    if (start == SIZE_MAX) {
      if (c == '\r' || c == '\n' || c == ' ' || c == '\t')
        continue;
      start = i;
      command_extended = *inside_extended;
    }
  }
  *cursor = length;
  if (start != SIZE_MAX || *inside_extended)
    return GERBER_ERR_SYNTAX;
  out->eof = true;
  return GERBER_OK;
}

static char *gerber_copy(Arena *arena, const char *s, size_t n) {
  if (!arena || (!s && n != 0u) || n == SIZE_MAX)
    return NULL;
  char *copy = (char *)arena_alloc(arena, n + 1u);
  if (!copy)
    return NULL;
  if (n)
    memcpy(copy, s, n);
  copy[n] = '\0';
  return copy;
}

static bool gerber_add_issue(Arena *arena, GerberFile *out,
                             size_t issue_capacity, GerberIssueCode code,
                             size_t offset, size_t length) {
  (void)arena;
  if (!out || out->issue_count >= issue_capacity)
    return false;
  GerberIssue *issue = &out->issues[out->issue_count++];
  issue->code = code;
  issue->source_offset = offset;
  issue->source_length = length;
  if (out->unsupported_count < SIZE_MAX)
    ++out->unsupported_count;
  return true;
}

static bool gerber_decimal_scaled(const char *text, size_t length,
                                  uint64_t scale, uint64_t *out) {
  if (!text || !out || length == 0u)
    return false;
  size_t i = 0u;
  uint64_t whole = 0u;
  uint64_t frac = 0u;
  uint64_t denominator = 1u;
  bool dot = false;
  size_t frac_digits = 0u;
  if (text[i] == '+')
    ++i;
  if (i == length)
    return false;
  for (; i < length; ++i) {
    char c = text[i];
    if (c == '.' && !dot) {
      dot = true;
      continue;
    }
    if (c < '0' || c > '9')
      return false;
    unsigned digit = (unsigned)(c - '0');
    if (!dot) {
      if (whole > (UINT64_MAX - digit) / 10u)
        return false;
      whole = whole * 10u + digit;
    } else {
      if (frac_digits >= 9u || denominator > UINT64_MAX / 10u ||
          frac > (UINT64_MAX - digit) / 10u)
        return false;
      denominator *= 10u;
      frac = frac * 10u + digit;
      ++frac_digits;
    }
  }
  if (whole > UINT64_MAX / scale)
    return false;
  uint64_t base = whole * scale;
  if (frac != 0u) {
    if (frac > UINT64_MAX / scale)
      return false;
    uint64_t numerator = frac * scale;
    if (numerator % denominator != 0u)
      return false;
    uint64_t tail = numerator / denominator;
    if (base > UINT64_MAX - tail)
      return false;
    base += tail;
  }
  *out = base;
  return true;
}

static bool gerber_decimal_scaled_signed(const char *text, size_t length,
                                         uint64_t scale, int64_t *out) {
  if (!text || !out || length == 0u)
    return false;
  bool negative = text[0] == '-';
  size_t offset = (text[0] == '-' || text[0] == '+') ? 1u : 0u;
  if (offset == length)
    return false;
  uint64_t magnitude = 0u;
  if (!gerber_decimal_scaled(text + offset, length - offset,
                             scale, &magnitude) ||
      magnitude > (uint64_t)INT64_MAX)
    return false;
  *out = negative ? -(int64_t)magnitude : (int64_t)magnitude;
  return true;
}

static bool gerber_coordinate_to_nm(const char *text, size_t length,
                                    const GerberFile *file, G2Nm *out_nm) {
  if (!text || !file || !out_nm || length == 0u ||
      file->units == GERBER_UNITS_UNKNOWN)
    return false;
  uint64_t unit_nm = file->units == GERBER_UNITS_MM
                         ? UINT64_C(1000000)
                         : UINT64_C(25400000);
  if (file->zero_suppression == GERBER_ZERO_SUPPRESSION_NONE) {
    bool negative = text[0] == '-';
    size_t offset = (text[0] == '-' || text[0] == '+') ? 1u : 0u;
    if (offset == length)
      return false;
    uint64_t magnitude = 0u;
    if (!gerber_decimal_scaled(text + offset, length - offset, unit_nm,
                               &magnitude) ||
        magnitude > (uint64_t)G2_COORD_MAX_NM)
      return false;
    *out_nm = negative ? -(G2Nm)magnitude : (G2Nm)magnitude;
    return true;
  }
  if (file->integer_digits == 0u || file->integer_digits > 6u ||
      file->fractional_digits > 6u)
    return false;
  size_t total = (size_t)file->integer_digits + file->fractional_digits;
  if (total == 0u || total > 12u)
    return false;
  bool negative = false;
  size_t pos = 0u;
  if (text[pos] == '-') {
    negative = true;
    ++pos;
  } else if (text[pos] == '+') {
    ++pos;
  }
  size_t count = length - pos;
  if (count == 0u || count > total)
    return false;
  char digits[13];
  memset(digits, '0', total);
  digits[total] = '\0';
  if (file->zero_suppression == GERBER_ZERO_SUPPRESSION_LEADING) {
    memcpy(digits + total - count, text + pos, count);
  } else if (file->zero_suppression == GERBER_ZERO_SUPPRESSION_TRAILING) {
    memcpy(digits, text + pos, count);
  } else {
    return false;
  }
  uint64_t raw = 0u;
  for (size_t i = 0u; i < total; ++i) {
    if (digits[i] < '0' || digits[i] > '9')
      return false;
    unsigned digit = (unsigned)(digits[i] - '0');
    if (raw > (UINT64_MAX - digit) / 10u)
      return false;
    raw = raw * 10u + digit;
  }
  uint64_t denominator = 1u;
  for (unsigned i = 0u; i < file->fractional_digits; ++i)
    denominator *= 10u;
  if (raw > UINT64_MAX / unit_nm)
    return false;
  uint64_t numerator = raw * unit_nm;
  if (numerator % denominator != 0u)
    return false;
  uint64_t magnitude = numerator / denominator;
  if (magnitude > (uint64_t)G2_COORD_MAX_NM)
    return false;
  *out_nm = negative ? -(G2Nm)magnitude : (G2Nm)magnitude;
  return true;
}

static bool gerber_parse_uint(const char *s, size_t n, uint32_t *out) {
  if (!s || !out || n == 0u)
    return false;
  uint64_t value = 0u;
  for (size_t i = 0u; i < n; ++i) {
    if (s[i] < '0' || s[i] > '9')
      return false;
    unsigned d = (unsigned)(s[i] - '0');
    if (value > (UINT32_MAX - d) / 10u)
      return false;
    value = value * 10u + d;
  }
  *out = (uint32_t)value;
  return true;
}

static bool gerber_parse_aperture(const char *cmd, size_t n,
                                  const GerberFile *file,
                                  GerberAperture *out) {
  if (!cmd || !file || !out || n < 7u ||
      file->units == GERBER_UNITS_UNKNOWN ||
      strncmp(cmd, "ADD", 3u) != 0)
    return false;
  size_t p = 3u;
  size_t code_start = p;
  while (p < n && cmd[p] >= '0' && cmd[p] <= '9')
    ++p;
  uint32_t code = 0u;
  if (p == code_start || p >= n ||
      !gerber_parse_uint(cmd + code_start, p - code_start, &code) || code < 10u)
    return false;
  char shape = cmd[p++];
  if (p >= n || cmd[p] != ',')
    return false;
  ++p;
  const char *params = cmd + p;
  size_t params_len = n - p;
  size_t x1 = 0u;
  while (x1 < params_len && params[x1] != 'X')
    ++x1;
  uint64_t scale = file->units == GERBER_UNITS_MM
                       ? UINT64_C(1000000) : UINT64_C(25400000);
  uint64_t first = 0u, second = 0u, third = 0u;
  if (x1 == 0u || !gerber_decimal_scaled(params, x1, scale, &first))
    return false;
  memset(out, 0, sizeof(*out));
  out->code = code;
  if (shape == 'C') {
    out->kind = GERBER_APERTURE_CIRCLE;
    out->width_nm = (G2Nm)first;
    out->height_nm = (G2Nm)first;
    if (x1 < params_len &&
        !gerber_decimal_scaled(params + x1 + 1u, params_len - x1 - 1u,
                               scale, &third))
      return false;
  } else if (shape == 'R' || shape == 'O') {
    if (x1 >= params_len)
      return false;
    size_t x2 = x1 + 1u;
    while (x2 < params_len && params[x2] != 'X')
      ++x2;
    if (!gerber_decimal_scaled(params + x1 + 1u, x2 - x1 - 1u,
                               scale, &second))
      return false;
    out->kind = shape == 'R' ? GERBER_APERTURE_RECTANGLE
                             : GERBER_APERTURE_OBROUND;
    out->width_nm = (G2Nm)first;
    out->height_nm = (G2Nm)second;
    if (x2 < params_len &&
        !gerber_decimal_scaled(params + x2 + 1u, params_len - x2 - 1u,
                               scale, &third))
      return false;
  } else if (shape == 'P') {
    out->kind = GERBER_APERTURE_POLYGON;
    out->width_nm = (G2Nm)first;
    out->height_nm = (G2Nm)first;
    if (x1 < params_len) {
      size_t x2 = x1 + 1u;
      while (x2 < params_len && params[x2] != 'X')
        ++x2;
      if (!gerber_parse_uint(params + x1 + 1u, x2 - x1 - 1u,
                             &out->vertices) ||
          out->vertices < 3u || out->vertices > 12u)
        return false;
      if (x2 < params_len) {
        uint64_t angle = 0u;
        if (!gerber_decimal_scaled(params + x2 + 1u,
                                   params_len - x2 - 1u, 1000u, &angle) ||
            angle > 360000u)
          return false;
        out->rotation_mdeg = (int32_t)angle;
      }
    }
  } else {
    return false;
  }
  if (first == 0u || first > (uint64_t)G2_COORD_MAX_NM ||
      second > (uint64_t)G2_COORD_MAX_NM ||
      third > (uint64_t)G2_COORD_MAX_NM)
    return false;
  if ((shape == 'R' || shape == 'O') && second == 0u)
    return false;
  uint64_t minimum_aperture_dimension = first;
  if ((shape == 'R' || shape == 'O') && second < minimum_aperture_dimension)
    minimum_aperture_dimension = second;
  if (third != 0u && third >= minimum_aperture_dimension)
    return false;
  out->hole_diameter_nm = (G2Nm)third;
  out->supported = true;
  return true;
}

static GerberAperture *gerber_find_aperture(GerberFile *out, uint32_t code) {
  for (size_t i = 0u; i < out->aperture_count; ++i)
    if (out->apertures[i].code == code)
      return &out->apertures[i];
  return NULL;
}

static bool gerber_add_attribute(Arena *arena, GerberFile *out,
                                 size_t capacity, GerberAttributeKind kind,
                                 const char *payload, size_t length,
                                 size_t offset, uint64_t sequence) {
  if (out->attribute_count >= capacity)
    return false;
  size_t comma = 0u;
  while (comma < length && payload[comma] != ',')
    ++comma;
  if (comma == 0u && kind != GERBER_ATTRIBUTE_DELETE)
    return false;
  GerberAttribute *a = &out->attributes[out->attribute_count];
  memset(a, 0, sizeof(*a));
  a->kind = kind;
  a->name = gerber_copy(arena, payload, comma);
  a->value = comma < length
                 ? gerber_copy(arena, payload + comma + 1u,
                               length - comma - 1u)
                 : gerber_copy(arena, "", 0u);
  a->sequence = sequence;
  a->source_offset = offset;
  if (!a->name || !a->value)
    return false;
  if (kind == GERBER_ATTRIBUTE_FILE && strcmp(a->name, "FileFunction") == 0)
    out->file_function = a->value;
  ++out->attribute_count;
  return true;
}

static bool gerber_add_object(Arena *arena, GerberFile *out,
                              size_t capacity, GerberState *state,
                              GerberImageObjectKind kind,
                              const GerberCommandSlice *command,
                              G2Point end, bool has_end,
                              G2Nm offset_i, G2Nm offset_j,
                              bool has_offsets) {
  if (out->object_count >= capacity)
    return false;
  GerberImageObject *o = &out->objects[out->object_count++];
  memset(o, 0, sizeof(*o));
  o->sequence = state->sequence++;
  o->kind = kind;
  o->polarity = state->polarity;
  o->interpolation = state->interpolation;
  o->aperture_code = state->current_aperture;
  o->start = state->current;
  o->has_start = state->has_current;
  o->end = end;
  o->has_end = has_end;
  o->offset_i_nm = offset_i;
  o->offset_j_nm = offset_j;
  o->has_arc_offsets = has_offsets;
  o->region_id = state->in_region ? state->region_id : 0u;
  o->transform = state->transform;
  o->multi_quadrant = state->multi_quadrant;
  o->source_offset = command->source_offset;
  o->source_length = command->length;
  (void)arena;
  return true;
}

static bool gerber_parse_fs(const char *cmd, size_t n, GerberFile *out) {
  if (!cmd || !out || n != 10u || cmd[0] != 'F' || cmd[1] != 'S')
    return false;
  /* The 2026.05 syntax retains "LA" for backwards compatibility. */
  if (cmd[2] == 'L')
    out->zero_suppression = GERBER_ZERO_SUPPRESSION_LEADING;
  else if (cmd[2] == 'T') {
    out->zero_suppression = GERBER_ZERO_SUPPRESSION_TRAILING;
    out->legacy_format_used = true;
  } else {
    return false;
  }
  if (cmd[3] != 'A' || cmd[4] != 'X' || cmd[7] != 'Y' ||
      cmd[5] < '1' || cmd[5] > '6' ||
      cmd[6] < '5' || cmd[6] > '6' ||
      cmd[8] != cmd[5] || cmd[9] != cmd[6])
    return false;
  out->absolute_coordinates = true;
  out->integer_digits = (uint8_t)(cmd[5] - '0');
  out->fractional_digits = (uint8_t)(cmd[6] - '0');
  out->format_valid = true;
  if (out->fractional_digits != 6u)
    out->legacy_format_used = true;
  return true;
}

static bool gerber_parse_coordinate_fields(const char *cmd, size_t n,
                                           const GerberFile *file,
                                           G2Point *position, bool *has_x,
                                           bool *has_y, G2Nm *offset_i,
                                           G2Nm *offset_j, bool *has_i,
                                           bool *has_j, uint32_t *dcode,
                                           bool *has_d) {
  size_t p = 0u;
  *has_x = *has_y = *has_i = *has_j = *has_d = false;
  while (p < n) {
    char axis = cmd[p++];
    if (axis == 'X' || axis == 'Y' || axis == 'I' || axis == 'J') {
      size_t begin = p;
      if (p < n && (cmd[p] == '+' || cmd[p] == '-'))
        ++p;
      while (p < n && cmd[p] != 'X' && cmd[p] != 'Y' && cmd[p] != 'I' &&
             cmd[p] != 'J' && cmd[p] != 'D' && cmd[p] != 'G')
        ++p;
      G2Nm value = 0;
      if (!gerber_coordinate_to_nm(cmd + begin, p - begin, file, &value))
        return false;
      if (axis == 'X') {
        position->x = value;
        *has_x = true;
      } else if (axis == 'Y') {
        position->y = value;
        *has_y = true;
      } else if (axis == 'I') {
        *offset_i = value;
        *has_i = true;
      } else {
        *offset_j = value;
        *has_j = true;
      }
    } else if (axis == 'D') {
      size_t begin = p;
      while (p < n && cmd[p] >= '0' && cmd[p] <= '9')
        ++p;
      if (!gerber_parse_uint(cmd + begin, p - begin, dcode))
        return false;
      *has_d = true;
    } else if (axis == 'G') {
      if (p + 1u >= n || cmd[p] < '0' || cmd[p] > '9' ||
          cmd[p + 1u] < '0' || cmd[p + 1u] > '9')
        return false;
      p += 2u;
    } else {
      return false;
    }
  }
  return true;
}

GerberStatus gerber_parse(Arena *arena, const char *text, size_t length,
                          const GerberParseOptions *options, GerberFile *out) {
  if (out)
    memset(out, 0, sizeof(*out));
  if (!arena || !text || length == 0u || !out)
    return GERBER_ERR_ARGUMENT;
  size_t object_cap = options && options->max_objects ? options->max_objects : 65536u;
  size_t aperture_cap = options && options->max_apertures ? options->max_apertures : 256u;
  size_t issue_cap = options && options->max_issues ? options->max_issues : 1024u;
  size_t attr_cap = options && options->max_attributes ? options->max_attributes : 1024u;
  if (object_cap > SIZE_MAX / sizeof(*out->objects) ||
      aperture_cap > SIZE_MAX / sizeof(*out->apertures) ||
      issue_cap > SIZE_MAX / sizeof(*out->issues) ||
      attr_cap > SIZE_MAX / sizeof(*out->attributes))
    return GERBER_ERR_LIMIT;
  out->objects = (GerberImageObject *)arena_alloc_array(arena, sizeof(*out->objects), object_cap);
  out->apertures = (GerberAperture *)arena_alloc_array(arena, sizeof(*out->apertures), aperture_cap);
  out->issues = (GerberIssue *)arena_alloc_array(arena, sizeof(*out->issues), issue_cap);
  out->attributes = (GerberAttribute *)arena_alloc_array(arena, sizeof(*out->attributes), attr_cap);
  if (!out->objects || !out->apertures || !out->issues || !out->attributes)
    return GERBER_ERR_MEMORY;
  out->current_polarity = GERBER_POLARITY_DARK;
  GerberState state;
  memset(&state, 0, sizeof(state));
  state.polarity = GERBER_POLARITY_DARK;
  state.interpolation = GERBER_INTERPOLATION_LINEAR;
  state.transform.scale_ppm = INT64_C(1000000);
  state.multi_quadrant = false;
  bool inside_extended = false;
  size_t cursor = 0u;
  bool partial = false;
  while (cursor < length) {
    GerberCommandSlice c;
    GerberStatus scan = gerber_next_command(text, length, &cursor, &inside_extended, &c);
    if (scan != GERBER_OK) {
      (void)gerber_add_issue(arena, out, issue_cap, GERBER_ISSUE_MISSING_END, cursor, length - cursor);
      return GERBER_ERR_SYNTAX;
    }
    if (c.eof)
      break;
    if (state.in_macro && !c.extended)
      state.in_macro = false;
    if (c.length == 0u)
      continue;
    const char *cmd = c.data;
    size_t n = c.length;
    if (!c.extended && n == 3u && memcmp(cmd, "M02", 3u) == 0) {
      for (size_t tail = cursor; tail < length; ++tail) {
        char trailing = text[tail];
        if (trailing != ' ' && trailing != '\t' &&
            trailing != '\r' && trailing != '\n')
          return GERBER_ERR_FORMAT;
      }
      out->terminated = true;
      break;
    }

    if (state.in_macro && c.extended)
      continue;

    if (c.extended) {
      if (n >= 2u && cmd[0] == 'F' && cmd[1] == 'S') {
        if (state.format_seen || state.operation_seen ||
            !gerber_parse_fs(cmd, n, out))
          return GERBER_ERR_FORMAT;
        state.format_seen = true;
        if (out->legacy_format_used) {
          if (!gerber_add_issue(arena, out, issue_cap,
                                GERBER_ISSUE_UNKNOWN_COMMAND,
                                c.source_offset, n))
            return GERBER_ERR_LIMIT;
          partial = true;
        }
      } else if (n == 4u && strncmp(cmd, "MOMM", 4u) == 0) {
        if (state.units_seen || state.operation_seen)
          return GERBER_ERR_FORMAT;
        out->units = GERBER_UNITS_MM;
        state.units_seen = true;
      } else if (n == 4u && strncmp(cmd, "MOIN", 4u) == 0) {
        if (state.units_seen || state.operation_seen)
          return GERBER_ERR_FORMAT;
        out->units = GERBER_UNITS_INCH;
        state.units_seen = true;
      } else if (n >= 4u && strncmp(cmd, "ADD", 3u) == 0) {
        GerberAperture aperture;
        if (!gerber_parse_aperture(cmd, n, out, &aperture)) {
          size_t ap = 3u;
          while (ap < n && cmd[ap] >= '0' && cmd[ap] <= '9')
            ++ap;
          uint32_t macro_code = 0u;
          size_t comma = ap;
          while (comma < n && cmd[comma] != ',')
            ++comma;
          if (ap > 3u && ap < n && comma > ap &&
              gerber_parse_uint(cmd + 3u, ap - 3u, &macro_code) &&
              macro_code >= 10u) {
            memset(&aperture, 0, sizeof(aperture));
            aperture.code = macro_code;
            aperture.kind = GERBER_APERTURE_MACRO;
            aperture.macro_name = gerber_copy(arena, cmd + ap, comma - ap);
            aperture.supported = false;
            if (!aperture.macro_name || out->aperture_count >= aperture_cap)
              return GERBER_ERR_LIMIT;
            if (gerber_find_aperture(out, aperture.code))
              return GERBER_ERR_FORMAT;
            out->apertures[out->aperture_count++] = aperture;
            if (!gerber_add_issue(arena, out, issue_cap,
                                  GERBER_ISSUE_UNSUPPORTED_APERTURE_MACRO,
                                  c.source_offset, n))
              return GERBER_ERR_LIMIT;
          } else {
            if (!gerber_add_issue(arena, out, issue_cap,
                                  GERBER_ISSUE_UNDEFINED_APERTURE,
                                  c.source_offset, n))
              return GERBER_ERR_LIMIT;
          }
          partial = true;
        } else {
          if (gerber_find_aperture(out, aperture.code)) {
            if (!gerber_add_issue(arena, out, issue_cap, GERBER_ISSUE_DUPLICATE_APERTURE, c.source_offset, n))
              return GERBER_ERR_LIMIT;
            partial = true;
          } else if (out->aperture_count >= aperture_cap) {
            return GERBER_ERR_LIMIT;
          } else {
            out->apertures[out->aperture_count++] = aperture;
          }
        }
      } else if (n >= 2u && cmd[0] == 'A' && cmd[1] == 'M') {
        state.in_macro = true;
        if (!gerber_add_issue(arena, out, issue_cap, GERBER_ISSUE_UNSUPPORTED_APERTURE_MACRO, c.source_offset, n))
          return GERBER_ERR_LIMIT;
        partial = true;
      } else if (n == 2u && strncmp(cmd, "LP", 2u) == 0) {
        return GERBER_ERR_FORMAT;
      } else if (n >= 3u && strncmp(cmd, "LP", 2u) == 0) {
        if (cmd[2] == 'D') state.polarity = GERBER_POLARITY_DARK;
        else if (cmd[2] == 'C') state.polarity = GERBER_POLARITY_CLEAR;
        else return GERBER_ERR_FORMAT;
      } else if (n >= 2u && strncmp(cmd, "LM", 2u) == 0) {
        const char *mode = cmd + 2u;
        size_t mode_length = n - 2u;
        if (mode_length == 1u && mode[0] == 'N') {
          state.transform.mirror_x = false;
          state.transform.mirror_y = false;
        } else if (mode_length == 1u && mode[0] == 'X') {
          state.transform.mirror_x = true;
          state.transform.mirror_y = false;
        } else if (mode_length == 1u && mode[0] == 'Y') {
          state.transform.mirror_x = false;
          state.transform.mirror_y = true;
        } else if (mode_length == 2u && mode[0] == 'X' && mode[1] == 'Y') {
          state.transform.mirror_x = true;
          state.transform.mirror_y = true;
        } else {
          return GERBER_ERR_FORMAT;
        }
      } else if (n >= 2u && strncmp(cmd, "LR", 2u) == 0) {
        int64_t angle = 0;
        if (!gerber_decimal_scaled_signed(cmd + 2u, n - 2u,
                                          1000u, &angle) ||
            angle < -360000 || angle > 360000)
          return GERBER_ERR_RANGE;
        state.transform.rotation_mdeg = (int32_t)angle;
      } else if (n >= 2u && strncmp(cmd, "LS", 2u) == 0) {
        uint64_t scale = 0u;
        if (!gerber_decimal_scaled(cmd + 2u, n - 2u, 1000000u, &scale) ||
            scale == 0u || scale > (uint64_t)INT64_MAX)
          return GERBER_ERR_RANGE;
        state.transform.scale_ppm = (int64_t)scale;
      } else if (n >= 2u && (cmd[0] == 'T' && (cmd[1] == 'F' || cmd[1] == 'A' || cmd[1] == 'O' || cmd[1] == 'D'))) {
        GerberAttributeKind kind = cmd[1] == 'F' ? GERBER_ATTRIBUTE_FILE :
                                   cmd[1] == 'A' ? GERBER_ATTRIBUTE_APERTURE :
                                   cmd[1] == 'O' ? GERBER_ATTRIBUTE_OBJECT : GERBER_ATTRIBUTE_DELETE;
        size_t attr_offset = (n >= 3u && cmd[2] == '.') ? 3u : 2u;
        if (!gerber_add_attribute(arena, out, attr_cap, kind,
                                  cmd + attr_offset, n - attr_offset,
                                  c.source_offset, state.sequence++))
          return GERBER_ERR_LIMIT;
      } else if (n >= 2u && cmd[0] == 'A' && cmd[1] == 'B') {
        if (n == 2u) state.in_aperture_block = false;
        else state.in_aperture_block = true;
        if (!gerber_add_issue(arena, out, issue_cap, GERBER_ISSUE_UNSUPPORTED_APERTURE_BLOCK, c.source_offset, n))
          return GERBER_ERR_LIMIT;
        partial = true;
      } else if (n >= 2u && cmd[0] == 'S' && cmd[1] == 'R') {
        if (n == 2u) state.in_step_repeat = false;
        else state.in_step_repeat = true;
        if (!gerber_add_issue(arena, out, issue_cap, GERBER_ISSUE_UNSUPPORTED_STEP_REPEAT, c.source_offset, n))
          return GERBER_ERR_LIMIT;
        partial = true;
      } else {
        if (!gerber_add_issue(arena, out, issue_cap, GERBER_ISSUE_UNKNOWN_COMMAND, c.source_offset, n))
          return GERBER_ERR_LIMIT;
        partial = true;
      }
      out->current_polarity = state.polarity;
      continue;
    }

    if (state.in_macro || state.in_aperture_block || state.in_step_repeat)
      continue;

    /* Plot-state and region commands are modal and may be concatenated with
     * coordinate words. G04 consumes the rest of its command as a comment. */
    bool standalone_region_command = false;
    for (size_t gi = 0u; gi + 2u < n; ++gi) {
      if (cmd[gi] != 'G')
        continue;
      if (cmd[gi + 1u] < '0' || cmd[gi + 1u] > '9' ||
          cmd[gi + 2u] < '0' || cmd[gi + 2u] > '9')
        return GERBER_ERR_SYNTAX;
      unsigned gc = (unsigned)(cmd[gi + 1u] - '0') * 10u +
                    (unsigned)(cmd[gi + 2u] - '0');
      if (gc == 1u) state.interpolation = GERBER_INTERPOLATION_LINEAR;
      else if (gc == 2u) state.interpolation = GERBER_INTERPOLATION_CW;
      else if (gc == 3u) state.interpolation = GERBER_INTERPOLATION_CCW;
      else if (gc == 4u) { standalone_region_command = true; break; }
      else if (gc == 74u) {
        state.multi_quadrant = false;
        state.arc_mode_selected = true;
        if (!gerber_add_issue(arena, out, issue_cap,
                              GERBER_ISSUE_LEGACY_SINGLE_QUADRANT_ARC,
                              c.source_offset + gi, 3u))
          return GERBER_ERR_LIMIT;
        partial = true;
      } else if (gc == 75u) {
        state.multi_quadrant = true;
        state.arc_mode_selected = true;
      }
      else if (gc == 36u) {
        if (state.in_region) return GERBER_ERR_FORMAT;
        state.in_region = true;
        ++state.region_id;
        if (!gerber_add_object(arena, out, object_cap, &state,
                               GERBER_OBJECT_REGION_BEGIN, &c, state.current,
                               state.has_current, 0, 0, false)) return GERBER_ERR_LIMIT;
        standalone_region_command = true;
      } else if (gc == 37u) {
        if (!state.in_region) return GERBER_ERR_FORMAT;
        if (!state.region_contour_active || !state.region_contour_has_draw ||
            state.current.x != state.region_contour_start.x ||
            state.current.y != state.region_contour_start.y) {
          if (!gerber_add_issue(arena, out, issue_cap,
                                GERBER_ISSUE_UNCLOSED_REGION_CONTOUR,
                                c.source_offset, n))
            return GERBER_ERR_LIMIT;
          partial = true;
        }
        if (!gerber_add_object(arena, out, object_cap, &state,
                               GERBER_OBJECT_REGION_END, &c, state.current,
                               state.has_current, 0, 0, false)) return GERBER_ERR_LIMIT;
        state.in_region = false;
        state.region_contour_active = false;
        standalone_region_command = true;
      } else {
        if (!gerber_add_issue(arena, out, issue_cap,
                              GERBER_ISSUE_UNSUPPORTED_INTERPOLATION,
                              c.source_offset + gi, 3u)) return GERBER_ERR_LIMIT;
        partial = true;
      }
      gi += 2u;
    }
    if (standalone_region_command)
      continue;

    G2Point next = state.current;
    bool has_x = false, has_y = false, has_i = false, has_j = false, has_d = false;
    G2Nm offset_i = 0, offset_j = 0;
    uint32_t dcode = 0u;
    size_t field_start = 0u;
    while (field_start < n && cmd[field_start] != 'X' && cmd[field_start] != 'Y' &&
           cmd[field_start] != 'I' && cmd[field_start] != 'J' && cmd[field_start] != 'D') {
      if (cmd[field_start] == 'G') {
        size_t g = field_start + 1u;
        while (g < n && cmd[g] >= '0' && cmd[g] <= '9') ++g;
        field_start = g;
      } else {
        ++field_start;
      }
    }
    if (field_start < n && !gerber_parse_coordinate_fields(
          cmd + field_start, n - field_start, out, &next, &has_x, &has_y,
          &offset_i, &offset_j, &has_i, &has_j, &dcode, &has_d)) {
      if (!gerber_add_issue(arena, out, issue_cap, GERBER_ISSUE_INVALID_COORDINATE, c.source_offset, n))
        return GERBER_ERR_LIMIT;
      partial = true;
      continue;
    }
    if (has_x || has_y) {
      if (!out->format_valid || out->units == GERBER_UNITS_UNKNOWN)
        return GERBER_ERR_FORMAT;
      if (!out->absolute_coordinates) {
        if (has_x && (next.x > G2_COORD_MAX_NM - state.current.x || next.x < -G2_COORD_MAX_NM - state.current.x))
          return GERBER_ERR_RANGE;
        if (has_y && (next.y > G2_COORD_MAX_NM - state.current.y || next.y < -G2_COORD_MAX_NM - state.current.y))
          return GERBER_ERR_RANGE;
        if (has_x) next.x += state.current.x;
        if (has_y) next.y += state.current.y;
      } else {
        if (!has_x) next.x = state.current.x;
        if (!has_y) next.y = state.current.y;
      }
    }
    if (has_d && dcode >= 10u) {
      if (!gerber_find_aperture(out, dcode)) {
        if (!gerber_add_issue(arena, out, issue_cap, GERBER_ISSUE_UNDEFINED_APERTURE, c.source_offset, n))
          return GERBER_ERR_LIMIT;
        partial = true;
      } else {
        state.current_aperture = dcode;
        if (!gerber_find_aperture(out, dcode)->supported)
          partial = true;
      }
      continue;
    }
    if (!has_d) {
      if (has_x || has_y) {
        state.current = next;
        state.has_current = true;
      }
      continue;
    }
    if (dcode < 1u || dcode > 3u) {
      if (!gerber_add_issue(arena, out, issue_cap, GERBER_ISSUE_UNKNOWN_COMMAND, c.source_offset, n))
        return GERBER_ERR_LIMIT;
      partial = true;
      continue;
    }
    if (dcode == 1u) {
      if (!state.format_seen || !state.units_seen ||
          !state.has_current || !(has_x || has_y))
        return GERBER_ERR_FORMAT;
      if (state.interpolation != GERBER_INTERPOLATION_LINEAR &&
          (!(has_i && has_j) || !state.arc_mode_selected))
        return GERBER_ERR_FORMAT;
      if (!state.in_region &&
          (state.current_aperture == 0u ||
           !gerber_find_aperture(out, state.current_aperture) ||
           !gerber_find_aperture(out, state.current_aperture)->supported)) {
        if (!gerber_add_issue(arena, out, issue_cap,
                              GERBER_ISSUE_UNDEFINED_APERTURE,
                              c.source_offset, n))
          return GERBER_ERR_LIMIT;
        partial = true;
      }
      if (state.in_region && !state.region_contour_active) {
        if (!gerber_add_issue(arena, out, issue_cap,
                              GERBER_ISSUE_INVALID_REGION,
                              c.source_offset, n))
          return GERBER_ERR_LIMIT;
        partial = true;
      }
      GerberImageObjectKind kind = state.in_region ? GERBER_OBJECT_REGION_EDGE : GERBER_OBJECT_DRAW;
      if (!gerber_add_object(arena, out, object_cap, &state, kind, &c, next, true,
                             offset_i, offset_j, has_i || has_j)) return GERBER_ERR_LIMIT;
      if (state.in_region)
        state.region_contour_has_draw = true;
      state.operation_seen = true;
    } else if (dcode == 2u) {
      if (!has_x && !has_y) return GERBER_ERR_FORMAT;
      if (!state.format_seen || !state.units_seen)
        return GERBER_ERR_FORMAT;
      if (state.in_region && state.region_contour_active &&
          (!state.region_contour_has_draw ||
           state.current.x != state.region_contour_start.x ||
           state.current.y != state.region_contour_start.y)) {
        if (!gerber_add_issue(arena, out, issue_cap,
                              GERBER_ISSUE_UNCLOSED_REGION_CONTOUR,
                              c.source_offset, n))
          return GERBER_ERR_LIMIT;
        partial = true;
      }
      if (!gerber_add_object(arena, out, object_cap, &state,
                             GERBER_OBJECT_MOVE, &c, next, true, 0, 0, false))
        return GERBER_ERR_LIMIT;
      if (state.in_region) {
        state.region_contour_active = true;
        state.region_contour_has_draw = false;
        state.region_contour_start = next;
      }
      state.operation_seen = true;
    } else {
      if (!has_x && !has_y) return GERBER_ERR_FORMAT;
      if (!state.format_seen || !state.units_seen || state.in_region ||
          state.current_aperture == 0u ||
          !gerber_find_aperture(out, state.current_aperture) ||
          !gerber_find_aperture(out, state.current_aperture)->supported) {
        if (!gerber_add_issue(arena, out, issue_cap,
                              GERBER_ISSUE_UNDEFINED_APERTURE,
                              c.source_offset, n))
          return GERBER_ERR_LIMIT;
        partial = true;
      }
      if (!gerber_add_object(arena, out, object_cap, &state,
                             GERBER_OBJECT_FLASH, &c, next, true, 0, 0, false))
        return GERBER_ERR_LIMIT;
      state.operation_seen = true;
    }
    state.current = next;
    state.has_current = true;
  }
  if (state.in_region)
    return GERBER_ERR_FORMAT;
  if (!out->terminated) {
    if (!gerber_add_issue(arena, out, issue_cap, GERBER_ISSUE_MISSING_END, length, 0u))
      return GERBER_ERR_LIMIT;
    partial = true;
  }
  if (!out->format_valid || out->units == GERBER_UNITS_UNKNOWN)
    partial = true;
  out->complete = !partial && out->terminated && out->format_valid && out->units != GERBER_UNITS_UNKNOWN;
  return out->complete ? GERBER_OK : GERBER_PARTIAL;
}

const char *gerber_status_name(GerberStatus status) {
  switch (status) {
  case GERBER_OK: return "OK";
  case GERBER_PARTIAL: return "PARTIAL";
  case GERBER_ERR_ARGUMENT: return "ERR_ARGUMENT";
  case GERBER_ERR_SYNTAX: return "ERR_SYNTAX";
  case GERBER_ERR_FORMAT: return "ERR_FORMAT";
  case GERBER_ERR_RANGE: return "ERR_RANGE";
  case GERBER_ERR_MEMORY: return "ERR_MEMORY";
  case GERBER_ERR_LIMIT: return "ERR_LIMIT";
  default: return "UNKNOWN_STATUS";
  }
}
