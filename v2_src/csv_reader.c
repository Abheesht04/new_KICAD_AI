
#include "csv_reader.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

typedef struct CopperCsvFieldBuffer {
  char *data;
  size_t length;
  size_t capacity;
} CopperCsvFieldBuffer;

static void field_buffer_destroy(CopperCsvFieldBuffer *buffer) {
  if (!buffer)
    return;

  free(buffer->data);
  memset(buffer, 0, sizeof(*buffer));
}

static CopperCsvStatus field_buffer_append(CopperCsvFieldBuffer *buffer,
                                           char value) {
  if (!buffer)
    return COPPER_CSV_ERR_ARGUMENT;

  if (buffer->length >= COPPER_CSV_MAX_FIELD_BYTES)
    return COPPER_CSV_ERR_FIELD_TOO_LARGE;

  if (buffer->length == SIZE_MAX)
    return COPPER_CSV_ERR_FIELD_TOO_LARGE;

  size_t required = buffer->length + 1u;

  if (required > buffer->capacity) {
    size_t next_capacity = buffer->capacity ? buffer->capacity * 2u : 256u;

    if (next_capacity < buffer->capacity)
      return COPPER_CSV_ERR_FIELD_TOO_LARGE;

    if (next_capacity > COPPER_CSV_MAX_FIELD_BYTES)
      next_capacity = COPPER_CSV_MAX_FIELD_BYTES;

    if (next_capacity < required)
      next_capacity = required;

    char *next = (char *)realloc(buffer->data, next_capacity);

    if (!next)
      return COPPER_CSV_ERR_MEMORY;

    buffer->data = next;
    buffer->capacity = next_capacity;
  }

  buffer->data[buffer->length++] = value;
  return COPPER_CSV_OK;
}

bool copper_csv_reader_init(CopperCsvReader *reader, const char *data,
                            size_t length, char delimiter,
                            size_t start_offset) {
  if (!reader || !data ||
      (delimiter != ',' && delimiter != ';' && delimiter != '\t') ||
      start_offset > length) {
    return false;
  }

  memset(reader, 0, sizeof(*reader));

  reader->data = data;
  reader->length = length;
  reader->cursor = start_offset;
  reader->delimiter = delimiter;
  reader->initialized = true;

  return true;
}

CopperCsvStatus copper_csv_reader_next(CopperCsvReader *reader,
                                       Arena *row_arena, const char **fields,
                                       size_t field_capacity,
                                       size_t *field_count,
                                       size_t *error_offset) {
  if (error_offset)
    *error_offset = reader ? reader->cursor : 0u;

  if (!reader || !reader->initialized || !row_arena || !fields ||
      !field_count || field_capacity == 0u) {
    return COPPER_CSV_ERR_ARGUMENT;
  }

  *field_count = 0u;

  size_t position = reader->cursor;

  /*
   * Skip blank physical records before a logical record starts.
   * Newlines inside quoted fields remain part of that field.
   */
  while (position < reader->length &&
         (reader->data[position] == '\r' || reader->data[position] == '\n')) {
    ++position;
  }

  if (position >= reader->length) {
    reader->cursor = position;

    if (error_offset)
      *error_offset = position;

    return COPPER_CSV_END;
  }

  for (;;) {
    CopperCsvFieldBuffer value = {0};

    bool quoted = position < reader->length && reader->data[position] == '"';

    if (*field_count >= field_capacity) {
      field_buffer_destroy(&value);

      if (error_offset)
        *error_offset = position;

      return COPPER_CSV_ERR_TOO_MANY_COLUMNS;
    }

    if (quoted) {
      bool closed = false;
      ++position;

      while (position < reader->length) {
        char current = reader->data[position];

        if (current == '\0') {
          field_buffer_destroy(&value);

          if (error_offset)
            *error_offset = position;

          return COPPER_CSV_ERR_MALFORMED;
        }

        if (current == '"') {
          if (position + 1u < reader->length &&
              reader->data[position + 1u] == '"') {

            CopperCsvStatus append_status = field_buffer_append(&value, '"');

            if (append_status != COPPER_CSV_OK) {
              field_buffer_destroy(&value);

              if (error_offset)
                *error_offset = position;

              return append_status;
            }

            position += 2u;
            continue;
          }

          ++position;
          closed = true;
          break;
        }

        CopperCsvStatus append_status = field_buffer_append(&value, current);

        if (append_status != COPPER_CSV_OK) {
          field_buffer_destroy(&value);

          if (error_offset)
            *error_offset = position;

          return append_status;
        }

        ++position;
      }

      /*
       * Permit harmless whitespace between a closing quote
       * and the delimiter/record terminator.
       */
      if (closed) {
        while (position < reader->length && (reader->data[position] == ' ' ||
                                             reader->data[position] == '\t')) {
          ++position;
        }
      }

      if (!closed ||
          (position < reader->length &&
           reader->data[position] != reader->delimiter &&
           reader->data[position] != '\r' && reader->data[position] != '\n')) {

        field_buffer_destroy(&value);

        if (error_offset)
          *error_offset = position;

        return COPPER_CSV_ERR_MALFORMED;
      }
    } else {
      while (position < reader->length &&
             reader->data[position] != reader->delimiter &&
             reader->data[position] != '\r' && reader->data[position] != '\n') {

        char current = reader->data[position];

        if (current == '"' || current == '\0') {
          field_buffer_destroy(&value);

          if (error_offset)
            *error_offset = position;

          return COPPER_CSV_ERR_MALFORMED;
        }

        CopperCsvStatus append_status = field_buffer_append(&value, current);

        if (append_status != COPPER_CSV_OK) {
          field_buffer_destroy(&value);

          if (error_offset)
            *error_offset = position;

          return append_status;
        }

        ++position;
      }
    }

    if (value.length == SIZE_MAX) {
      field_buffer_destroy(&value);
      return COPPER_CSV_ERR_FIELD_TOO_LARGE;
    }

    char *field = (char *)arena_alloc(row_arena, value.length + 1u);

    if (!field) {
      field_buffer_destroy(&value);

      if (error_offset)
        *error_offset = position;

      return COPPER_CSV_ERR_MEMORY;
    }

    if (value.length)
      memcpy(field, value.data, value.length);

    field[value.length] = '\0';

    field_buffer_destroy(&value);

    fields[(*field_count)++] = field;

    if (position >= reader->length) {
      reader->cursor = position;
      return COPPER_CSV_OK;
    }

    if (reader->data[position] == reader->delimiter) {
      ++position;
      continue;
    }

    if (reader->data[position] == '\r' || reader->data[position] == '\n') {

      if (reader->data[position] == '\r') {
        ++position;

        if (position < reader->length && reader->data[position] == '\n') {
          ++position;
        }
      } else {
        ++position;
      }

      reader->cursor = position;
      return COPPER_CSV_OK;
    }

    if (error_offset)
      *error_offset = position;

    return COPPER_CSV_ERR_MALFORMED;
  }
}

bool copper_csv_header_equal_normalized(const char *a, const char *b) {
  if (!a || !b)
    return false;

  for (;;) {
    while (*a && !isalnum((unsigned char)*a))
      ++a;

    while (*b && !isalnum((unsigned char)*b))
      ++b;

    if (!*a || !*b)
      return *a == *b;

    if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) {
      return false;
    }

    ++a;
    ++b;
  }
}

const char *copper_csv_status_name(CopperCsvStatus status) {
  switch (status) {
  case COPPER_CSV_OK:
    return "ok";
  case COPPER_CSV_END:
    return "end";
  case COPPER_CSV_ERR_ARGUMENT:
    return "argument";
  case COPPER_CSV_ERR_MALFORMED:
    return "malformed";
  case COPPER_CSV_ERR_TOO_MANY_COLUMNS:
    return "too-many-columns";
  case COPPER_CSV_ERR_FIELD_TOO_LARGE:
    return "field-too-large";
  case COPPER_CSV_ERR_MEMORY:
    return "memory";
  default:
    return "unknown";
  }
}
