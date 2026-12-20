
#ifndef COPPER_CSV_READER_H
#define COPPER_CSV_READER_H

#include "arena.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define COPPER_CSV_MAX_COLUMNS 1024u
#define COPPER_CSV_MAX_FIELD_BYTES (64u * 1024u * 1024u)

typedef enum CopperCsvStatus {
  COPPER_CSV_OK = 0,
  COPPER_CSV_END,
  COPPER_CSV_ERR_ARGUMENT,
  COPPER_CSV_ERR_MALFORMED,
  COPPER_CSV_ERR_TOO_MANY_COLUMNS,
  COPPER_CSV_ERR_FIELD_TOO_LARGE,
  COPPER_CSV_ERR_MEMORY
} CopperCsvStatus;

typedef struct CopperCsvReader {
  const char *data;
  size_t length;
  size_t cursor;
  char delimiter;
  bool initialized;
} CopperCsvReader;

/*
 * Input is borrowed and must remain alive for the reader's lifetime.
 * start_offset permits UTF-8 BOM handling by the caller.
 */
bool copper_csv_reader_init(CopperCsvReader *reader, const char *data,
                            size_t length, char delimiter, size_t start_offset);

/*
 * Reads one logical record.
 *
 * Quoted fields support commas, CR/LF and escaped double quotes.
 * Returned field strings belong to row_arena.
 *
 * Reset/reinitialize row_arena between records to bound memory use.
 */
CopperCsvStatus copper_csv_reader_next(CopperCsvReader *reader,
                                       Arena *row_arena, const char **fields,
                                       size_t field_capacity,
                                       size_t *field_count,
                                       size_t *error_offset);

/* Compares headers while ignoring punctuation, spaces and case. */
bool copper_csv_header_equal_normalized(const char *a, const char *b);

const char *copper_csv_status_name(CopperCsvStatus status);

#ifdef __cplusplus
}
#endif

#endif
