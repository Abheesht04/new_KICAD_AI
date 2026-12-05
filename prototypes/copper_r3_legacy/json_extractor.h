#ifndef COPPER_JSON_EXTRACTOR_H
#define COPPER_JSON_EXTRACTOR_H

#include "arena.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define COPPER_JSON_NO_TOKEN SIZE_MAX
#define COPPER_JSON_MAX_DEPTH 128u

typedef enum CopperJsonType {
    COPPER_JSON_OBJECT = 0,
    COPPER_JSON_ARRAY,
    COPPER_JSON_STRING,
    COPPER_JSON_NUMBER,
    COPPER_JSON_TRUE,
    COPPER_JSON_FALSE,
    COPPER_JSON_NULL
} CopperJsonType;

typedef enum CopperJsonStatus {
    COPPER_JSON_OK = 0,
    COPPER_JSON_ERR_ARGUMENT,
    COPPER_JSON_ERR_SYNTAX,
    COPPER_JSON_ERR_DEPTH,
    COPPER_JSON_ERR_MEMORY,
    COPPER_JSON_ERR_DUPLICATE_KEY,
    COPPER_JSON_ERR_TYPE,
    COPPER_JSON_ERR_RANGE
} CopperJsonStatus;

typedef struct CopperJsonToken {
    CopperJsonType type;
    size_t start;       /* byte offset in source; includes quotes for strings */
    size_t end;         /* one-past-last byte */
    size_t parent;      /* token index or COPPER_JSON_NO_TOKEN */
    size_t first_child;
    size_t last_child;
    size_t next_sibling;
    size_t child_count;
    size_t key_start;   /* decoded from source span when parent is an object */
    size_t key_length;
} CopperJsonToken;

typedef struct CopperJsonDocument {
    const char *source;
    size_t source_length;
    CopperJsonToken *tokens;
    size_t token_count;
    size_t root;
    Arena *arena;
} CopperJsonDocument;

typedef struct CopperJsonError {
    CopperJsonStatus status;
    size_t byte_offset;
    size_t line;
    size_t column;
    const char *message;
} CopperJsonError;

const char *copper_json_status_name(CopperJsonStatus status);
CopperJsonStatus copper_json_parse(Arena *arena, const char *source,
                                   size_t source_length,
                                   CopperJsonDocument *out,
                                   CopperJsonError *error);
size_t copper_json_object_get(const CopperJsonDocument *doc,
                              size_t object_token, const char *key);
size_t copper_json_array_at(const CopperJsonDocument *doc,
                            size_t array_token, size_t index);
bool copper_json_token_string(const CopperJsonDocument *doc,
                              size_t token, Arena *arena, const char **out);
bool copper_json_token_i64(const CopperJsonDocument *doc, size_t token,
                           int64_t *out);
bool copper_json_token_bool(const CopperJsonDocument *doc, size_t token,
                            bool *out);
/* Converts a JSON decimal to an exact integer after multiplying by scale.
 * Values with precision finer than the target unit are rejected, not rounded. */
bool copper_json_token_scaled_i64(const CopperJsonDocument *doc,
                                  size_t token, int64_t scale,
                                  int64_t *out);
size_t copper_json_object_key_count(const CopperJsonDocument *doc,
                                    size_t object_token, const char *key);
bool copper_json_object_keys_allowed(const CopperJsonDocument *doc,
                                     size_t object_token,
                                     const char *const *allowed_keys,
                                     size_t allowed_key_count);

#ifdef __cplusplus
}
#endif
#endif
