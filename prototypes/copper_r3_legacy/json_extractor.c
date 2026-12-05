#include "json_extractor.h"

#include <limits.h>
#include <string.h>

#define JSON_BAD_SIZE SIZE_MAX

typedef struct JsonParser {
    const char *source;
    size_t length;
    size_t pos;
    size_t count;
    size_t capacity;
    unsigned depth;
    CopperJsonToken *tokens;
    CopperJsonError *error;
    CopperJsonStatus status;
} JsonParser;

static void set_error(JsonParser *p, CopperJsonStatus status, const char *message) {
    if (p->status != COPPER_JSON_OK) return;
    p->status = status;
    if (p->error) {
        size_t line = 1u, column = 1u;
        for (size_t i = 0; i < p->pos && i < p->length; ++i) {
            if (p->source[i] == '\n') { ++line; column = 1u; }
            else ++column;
        }
        p->error->status = status;
        p->error->byte_offset = p->pos;
        p->error->line = line;
        p->error->column = column;
        p->error->message = message;
    }
}

static void skip_ws(JsonParser *p) {
    while (p->pos < p->length) {
        char c = p->source[p->pos];
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') break;
        ++p->pos;
    }
}

static bool is_hex(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
           (c >= 'A' && c <= 'F');
}

static bool parse_hex4(JsonParser *p, uint32_t *out) {
    uint32_t value = 0;
    for (unsigned i = 0; i < 4u; ++i) {
        if (p->pos >= p->length || !is_hex(p->source[p->pos])) return false;
        char c = p->source[p->pos++];
        uint32_t digit = c >= '0' && c <= '9' ? (uint32_t)(c - '0') :
                         c >= 'a' && c <= 'f' ? (uint32_t)(c - 'a' + 10) :
                                               (uint32_t)(c - 'A' + 10);
        value = (value << 4) | digit;
    }
    *out = value;
    return true;
}

static bool scan_raw_utf8(JsonParser *p, unsigned char first) {
    unsigned needed = 0u;
    uint32_t codepoint = 0u;
    uint32_t minimum = 0u;
    if (first >= 0xc2u && first <= 0xdfu) {
        needed = 1u; codepoint = (uint32_t)(first & 0x1fu); minimum = 0x80u;
    } else if (first >= 0xe0u && first <= 0xefu) {
        needed = 2u; codepoint = (uint32_t)(first & 0x0fu); minimum = 0x800u;
    } else if (first >= 0xf0u && first <= 0xf4u) {
        needed = 3u; codepoint = (uint32_t)(first & 0x07u); minimum = 0x10000u;
    } else return false;
    if (p->length - p->pos < needed) return false;
    for (unsigned i = 0; i < needed; ++i) {
        unsigned char next = (unsigned char)p->source[p->pos++];
        if ((next & 0xc0u) != 0x80u) return false;
        codepoint = (codepoint << 6) | (uint32_t)(next & 0x3fu);
    }
    return codepoint >= minimum && codepoint <= 0x10ffffu &&
           !(codepoint >= 0xd800u && codepoint <= 0xdfffu);
}

static bool scan_string(JsonParser *p, size_t *content_start,
                        size_t *content_length) {
    if (p->pos >= p->length || p->source[p->pos] != '"') return false;
    ++p->pos;
    size_t start = p->pos;
    while (p->pos < p->length) {
        unsigned char c = (unsigned char)p->source[p->pos++];
        if (c == '"') {
            if (content_start) *content_start = start;
            if (content_length) *content_length = (p->pos - 1u) - start;
            return true;
        }
        if (c < 0x20u) return false;
        if (c >= 0x80u) { if (!scan_raw_utf8(p, c)) return false; continue; }
        if (c != '\\') continue;
        if (p->pos >= p->length) return false;
        char e = p->source[p->pos++];
        if (e == '"' || e == '\\' || e == '/' || e == 'b' || e == 'f' ||
            e == 'n' || e == 'r' || e == 't') continue;
        if (e == 'u') {
            uint32_t cp;
            if (!parse_hex4(p, &cp)) return false;
            if (cp == 0u) return false;
            if (cp >= 0xd800u && cp <= 0xdbffu) {
                uint32_t low;
                if (p->pos + 2u > p->length || p->source[p->pos] != '\\' ||
                    p->source[p->pos + 1u] != 'u') return false;
                p->pos += 2u;
                if (!parse_hex4(p, &low) || low < 0xdc00u || low > 0xdfffu)
                    return false;
            } else if (cp >= 0xdc00u && cp <= 0xdfffu) return false;
            continue;
        }
        return false;
    }
    return false;
}

static size_t add_token(JsonParser *p, CopperJsonType type, size_t start,
                        size_t parent, size_t key_start, size_t key_length) {
    if (p->count == SIZE_MAX) {
        set_error(p, COPPER_JSON_ERR_MEMORY, "JSON token count overflow");
        return COPPER_JSON_NO_TOKEN;
    }
    size_t index = p->count++;
    if (p->tokens) {
        if (index >= p->capacity) {
            set_error(p, COPPER_JSON_ERR_MEMORY, "JSON token capacity exceeded");
            return COPPER_JSON_NO_TOKEN;
        }
        CopperJsonToken *t = &p->tokens[index];
        memset(t, 0, sizeof(*t));
        t->type = type;
        t->start = start;
        t->end = start;
        t->parent = parent;
        t->first_child = COPPER_JSON_NO_TOKEN;
        t->last_child = COPPER_JSON_NO_TOKEN;
        t->next_sibling = COPPER_JSON_NO_TOKEN;
        t->key_start = key_start;
        t->key_length = key_length;
        if (parent != COPPER_JSON_NO_TOKEN) {
            CopperJsonToken *pt = &p->tokens[parent];
            if (pt->first_child == COPPER_JSON_NO_TOKEN) pt->first_child = index;
            else p->tokens[pt->last_child].next_sibling = index;
            pt->last_child = index;
            ++pt->child_count;
        }
    }
    return index;
}

static bool parse_value(JsonParser *p, size_t parent,
                        size_t key_start, size_t key_length,
                        size_t *out_index);

static bool parse_container(JsonParser *p, CopperJsonType type,
                            size_t parent, size_t key_start,
                            size_t key_length, size_t *out_index) {
    size_t start = p->pos;
    char open = type == COPPER_JSON_OBJECT ? '{' : '[';
    char close = type == COPPER_JSON_OBJECT ? '}' : ']';
    if (p->source[p->pos] != open) return false;
    ++p->pos;
    size_t index = add_token(p, type, start, parent, key_start, key_length);
    if (index == COPPER_JSON_NO_TOKEN) return false;
    if (out_index) *out_index = index;
    ++p->depth;
    if (p->depth > COPPER_JSON_MAX_DEPTH) {
        set_error(p, COPPER_JSON_ERR_DEPTH, "JSON nesting limit exceeded");
        return false;
    }
    skip_ws(p);
    if (p->pos < p->length && p->source[p->pos] == close) {
        ++p->pos;
        if (p->tokens) p->tokens[index].end = p->pos;
        --p->depth;
        return true;
    }
    for (;;) {
        size_t child = COPPER_JSON_NO_TOKEN;
        size_t ks = COPPER_JSON_NO_TOKEN, kl = 0;
        if (type == COPPER_JSON_OBJECT) {
            if (p->pos >= p->length || p->source[p->pos] != '"' ||
                !scan_string(p, &ks, &kl)) {
                set_error(p, COPPER_JSON_ERR_SYNTAX, "expected JSON object key");
                return false;
            }
            skip_ws(p);
            if (p->pos >= p->length || p->source[p->pos] != ':') {
                set_error(p, COPPER_JSON_ERR_SYNTAX, "expected ':' after object key");
                return false;
            }
            ++p->pos;
            skip_ws(p);
        }
        if (!parse_value(p, index, ks, kl, &child)) return false;
        skip_ws(p);
        if (p->pos >= p->length) {
            set_error(p, COPPER_JSON_ERR_SYNTAX, "unterminated JSON container");
            return false;
        }
        if (p->source[p->pos] == close) {
            ++p->pos;
            if (p->tokens) p->tokens[index].end = p->pos;
            --p->depth;
            return true;
        }
        if (p->source[p->pos] != ',') {
            set_error(p, COPPER_JSON_ERR_SYNTAX, "expected ',' or container terminator");
            return false;
        }
        ++p->pos;
        skip_ws(p);
    }
}

static bool parse_number(JsonParser *p, size_t start) {
    if (p->pos < p->length && p->source[p->pos] == '-') ++p->pos;
    if (p->pos >= p->length) return false;
    if (p->source[p->pos] == '0') ++p->pos;
    else {
        if (p->source[p->pos] < '1' || p->source[p->pos] > '9') return false;
        while (p->pos < p->length && p->source[p->pos] >= '0' && p->source[p->pos] <= '9') ++p->pos;
    }
    if (p->pos < p->length && p->source[p->pos] == '.') {
        ++p->pos;
        if (p->pos >= p->length || p->source[p->pos] < '0' || p->source[p->pos] > '9') return false;
        while (p->pos < p->length && p->source[p->pos] >= '0' && p->source[p->pos] <= '9') ++p->pos;
    }
    if (p->pos < p->length && (p->source[p->pos] == 'e' || p->source[p->pos] == 'E')) {
        ++p->pos;
        if (p->pos < p->length && (p->source[p->pos] == '+' || p->source[p->pos] == '-')) ++p->pos;
        if (p->pos >= p->length || p->source[p->pos] < '0' || p->source[p->pos] > '9') return false;
        while (p->pos < p->length && p->source[p->pos] >= '0' && p->source[p->pos] <= '9') ++p->pos;
    }
    return add_token(p, COPPER_JSON_NUMBER, start, COPPER_JSON_NO_TOKEN,
                     COPPER_JSON_NO_TOKEN, 0) != COPPER_JSON_NO_TOKEN;
}

static bool parse_value(JsonParser *p, size_t parent,
                        size_t key_start, size_t key_length,
                        size_t *out_index) {
    skip_ws(p);
    if (p->pos >= p->length) {
        set_error(p, COPPER_JSON_ERR_SYNTAX, "expected JSON value");
        return false;
    }
    size_t start = p->pos, index = COPPER_JSON_NO_TOKEN;
    char c = p->source[p->pos];
    if (c == '{' || c == '[') {
        /* Containers are linked to their parent by the normal container path. */
        bool ok = parse_container(p, c == '{' ? COPPER_JSON_OBJECT : COPPER_JSON_ARRAY,
                                  parent, key_start, key_length, &index);
        if (ok && out_index) *out_index = index;
        return ok;
    }
    if (c == '"') {
        if (!scan_string(p, NULL, NULL)) {
            set_error(p, COPPER_JSON_ERR_SYNTAX, "invalid JSON string or escape");
            return false;
        }
        index = add_token(p, COPPER_JSON_STRING, start, parent, key_start, key_length);
        if (index == COPPER_JSON_NO_TOKEN) return false;
    } else if (c == 't' && p->length - p->pos >= 4u &&
               memcmp(p->source + p->pos, "true", 4u) == 0) {
        p->pos += 4u;
        index = add_token(p, COPPER_JSON_TRUE, start, parent, key_start, key_length);
    } else if (c == 'f' && p->length - p->pos >= 5u &&
               memcmp(p->source + p->pos, "false", 5u) == 0) {
        p->pos += 5u;
        index = add_token(p, COPPER_JSON_FALSE, start, parent, key_start, key_length);
    } else if (c == 'n' && p->length - p->pos >= 4u &&
               memcmp(p->source + p->pos, "null", 4u) == 0) {
        p->pos += 4u;
        index = add_token(p, COPPER_JSON_NULL, start, parent, key_start, key_length);
    } else if (c == '-' || (c >= '0' && c <= '9')) {
        /* Number token must inherit the parent/key just like strings and literals. */
        size_t before_count = p->count;
        if (!parse_number(p, start)) {
            set_error(p, COPPER_JSON_ERR_SYNTAX, "invalid JSON number");
            return false;
        }
        index = before_count;
        if (p->tokens) {
            p->tokens[index].parent = parent;
            p->tokens[index].key_start = key_start;
            p->tokens[index].key_length = key_length;
            if (parent != COPPER_JSON_NO_TOKEN) {
                CopperJsonToken *pt = &p->tokens[parent];
                if (pt->first_child == COPPER_JSON_NO_TOKEN) pt->first_child = index;
                else p->tokens[pt->last_child].next_sibling = index;
                pt->last_child = index;
                ++pt->child_count;
            }
        }
    } else {
        set_error(p, COPPER_JSON_ERR_SYNTAX, "invalid JSON value");
        return false;
    }
    if (index == COPPER_JSON_NO_TOKEN) return false;
    if (p->tokens) p->tokens[index].end = p->pos;
    if (out_index) *out_index = index;
    return true;
}

static bool key_span_equal(const CopperJsonDocument *doc, size_t start,
                           size_t length, const char *key) {
    size_t i = 0, j = 0, key_len = strlen(key);
    while (i < length && j < key_len) {
        unsigned char c = (unsigned char)doc->source[start + i++];
        if (c == '\\') {
            if (i >= length) return false;
            char e = doc->source[start + i++];
            switch (e) {
            case '"': c = '"'; break; case '\\': c = '\\'; break;
            case '/': c = '/'; break; case 'b': c = '\b'; break;
            case 'f': c = '\f'; break; case 'n': c = '\n'; break;
            case 'r': c = '\r'; break; case 't': c = '\t'; break;
            case 'u': {
                uint32_t cp = 0;
                for (unsigned k = 0; k < 4u; ++k) {
                    char h = doc->source[start + i++];
                    cp = (cp << 4) | (uint32_t)(h >= '0' && h <= '9' ? h - '0' :
                         h >= 'a' && h <= 'f' ? h - 'a' + 10 : h - 'A' + 10);
                }
                if (cp >= 0xd800u && cp <= 0xdbffu) {
                    i += 2u; uint32_t low = 0;
                    for (unsigned k = 0; k < 4u; ++k) {
                        char h = doc->source[start + i++];
                        low = (low << 4) | (uint32_t)(h >= '0' && h <= '9' ? h - '0' :
                              h >= 'a' && h <= 'f' ? h - 'a' + 10 : h - 'A' + 10);
                    }
                    cp = 0x10000u + (((cp - 0xd800u) << 10) | (low - 0xdc00u));
                }
                unsigned char b[4]; size_t n;
                if (cp <= 0x7fu) { b[0] = (unsigned char)cp; n = 1; }
                else if (cp <= 0x7ffu) { b[0] = (unsigned char)(0xc0u | (cp >> 6)); b[1] = (unsigned char)(0x80u | (cp & 63u)); n = 2; }
                else if (cp <= 0xffffu) { b[0] = (unsigned char)(0xe0u | (cp >> 12)); b[1] = (unsigned char)(0x80u | ((cp >> 6) & 63u)); b[2] = (unsigned char)(0x80u | (cp & 63u)); n = 3; }
                else { b[0] = (unsigned char)(0xf0u | (cp >> 18)); b[1] = (unsigned char)(0x80u | ((cp >> 12) & 63u)); b[2] = (unsigned char)(0x80u | ((cp >> 6) & 63u)); b[3] = (unsigned char)(0x80u | (cp & 63u)); n = 4; }
                if (j + n > key_len || memcmp(key + j, b, n) != 0) return false;
                j += n; continue;
            }
            default: return false;
            }
        }
        if ((unsigned char)key[j++] != c) return false;
    }
    return i == length && j == key_len;
}

typedef struct JsonByteIter {
    const char *source;
    size_t start;
    size_t length;
    size_t position;
    unsigned char pending[4];
    size_t pending_count;
    size_t pending_index;
} JsonByteIter;

static bool iter_next(JsonByteIter *it, unsigned char *out) {
    if (it->pending_index < it->pending_count) {
        *out = it->pending[it->pending_index++];
        return true;
    }
    it->pending_count = 0;
    it->pending_index = 0;
    if (it->position >= it->length) return false;
    unsigned char c = (unsigned char)it->source[it->start + it->position++];
    if (c != '\\') { *out = c; return true; }
    char e = it->source[it->start + it->position++];
    switch (e) {
    case '"': c = '"'; break; case '\\': c = '\\'; break;
    case '/': c = '/'; break; case 'b': c = '\b'; break;
    case 'f': c = '\f'; break; case 'n': c = '\n'; break;
    case 'r': c = '\r'; break; case 't': c = '\t'; break;
    case 'u': {
        uint32_t cp = 0;
        for (unsigned k = 0; k < 4u; ++k) {
            char h = it->source[it->start + it->position++];
            cp = (cp << 4) | (uint32_t)(h >= '0' && h <= '9' ? h - '0' :
                 h >= 'a' && h <= 'f' ? h - 'a' + 10 : h - 'A' + 10);
        }
        if (cp >= 0xd800u && cp <= 0xdbffu) {
            it->position += 2u;
            uint32_t low = 0;
            for (unsigned k = 0; k < 4u; ++k) {
                char h = it->source[it->start + it->position++];
                low = (low << 4) | (uint32_t)(h >= '0' && h <= '9' ? h - '0' :
                      h >= 'a' && h <= 'f' ? h - 'a' + 10 : h - 'A' + 10);
            }
            cp = 0x10000u + (((cp - 0xd800u) << 10) | (low - 0xdc00u));
        }
        if (cp <= 0x7fu) { it->pending[0] = (unsigned char)cp; it->pending_count = 1u; }
        else if (cp <= 0x7ffu) {
            it->pending[0] = (unsigned char)(0xc0u | (cp >> 6));
            it->pending[1] = (unsigned char)(0x80u | (cp & 63u)); it->pending_count = 2u;
        } else if (cp <= 0xffffu) {
            it->pending[0] = (unsigned char)(0xe0u | (cp >> 12));
            it->pending[1] = (unsigned char)(0x80u | ((cp >> 6) & 63u));
            it->pending[2] = (unsigned char)(0x80u | (cp & 63u)); it->pending_count = 3u;
        } else {
            it->pending[0] = (unsigned char)(0xf0u | (cp >> 18));
            it->pending[1] = (unsigned char)(0x80u | ((cp >> 12) & 63u));
            it->pending[2] = (unsigned char)(0x80u | ((cp >> 6) & 63u));
            it->pending[3] = (unsigned char)(0x80u | (cp & 63u)); it->pending_count = 4u;
        }
        return iter_next(it, out);
    }
    default: return false;
    }
    *out = c;
    return true;
}

static bool key_spans_equal(const CopperJsonDocument *doc,
                            size_t a_start, size_t a_length,
                            size_t b_start, size_t b_length) {
    JsonByteIter a = {doc->source, a_start, a_length, 0u, {0}, 0u, 0u};
    JsonByteIter b = {doc->source, b_start, b_length, 0u, {0}, 0u, 0u};
    for (;;) {
        unsigned char ac = 0, bc = 0;
        bool ah = iter_next(&a, &ac), bh = iter_next(&b, &bc);
        if (ah != bh) return false;
        if (!ah) return true;
        if (ac != bc) return false;
    }
}

static bool duplicate_keys(const CopperJsonDocument *doc, size_t object_index) {
    const CopperJsonToken *object = &doc->tokens[object_index];
    for (size_t a = object->first_child; a != COPPER_JSON_NO_TOKEN;
         a = doc->tokens[a].next_sibling) {
        for (size_t b = doc->tokens[a].next_sibling;
             b != COPPER_JSON_NO_TOKEN; b = doc->tokens[b].next_sibling) {
            if (key_spans_equal(doc, doc->tokens[a].key_start,
                                doc->tokens[a].key_length,
                                doc->tokens[b].key_start,
                                doc->tokens[b].key_length)) return true;
        }
    }
    return false;
}

const char *copper_json_status_name(CopperJsonStatus s) {
    switch (s) {
    case COPPER_JSON_OK: return "OK";
    case COPPER_JSON_ERR_ARGUMENT: return "ARGUMENT";
    case COPPER_JSON_ERR_SYNTAX: return "SYNTAX";
    case COPPER_JSON_ERR_DEPTH: return "DEPTH";
    case COPPER_JSON_ERR_MEMORY: return "MEMORY";
    case COPPER_JSON_ERR_DUPLICATE_KEY: return "DUPLICATE_KEY";
    case COPPER_JSON_ERR_TYPE: return "TYPE";
    case COPPER_JSON_ERR_RANGE: return "RANGE";
    default: return "UNKNOWN";
    }
}

CopperJsonStatus copper_json_parse(Arena *arena, const char *source,
                                   size_t source_length,
                                   CopperJsonDocument *out,
                                   CopperJsonError *error) {
    if (error) memset(error, 0, sizeof(*error));
    if (!arena || !source || !out) return COPPER_JSON_ERR_ARGUMENT;
    memset(out, 0, sizeof(*out));
    JsonParser count_parser;
    memset(&count_parser, 0, sizeof(count_parser));
    count_parser.source = source; count_parser.length = source_length;
    count_parser.status = COPPER_JSON_OK;
    size_t root = COPPER_JSON_NO_TOKEN;
    if (!parse_value(&count_parser, COPPER_JSON_NO_TOKEN,
                     COPPER_JSON_NO_TOKEN, 0, &root)) {
        if (error && count_parser.status == COPPER_JSON_OK)
            set_error(&count_parser, COPPER_JSON_ERR_SYNTAX, "invalid JSON document");
        if (error && error->status == COPPER_JSON_OK) *error = (CopperJsonError){count_parser.status, count_parser.pos, 1u, count_parser.pos + 1u, "invalid JSON document"};
        return count_parser.status == COPPER_JSON_OK ? COPPER_JSON_ERR_SYNTAX : count_parser.status;
    }
    skip_ws(&count_parser);
    if (count_parser.pos != source_length) {
        set_error(&count_parser, COPPER_JSON_ERR_SYNTAX, "trailing content after JSON value");
        return count_parser.status;
    }
    CopperJsonToken *tokens = (CopperJsonToken *)arena_alloc_array(
        arena, sizeof(*tokens), count_parser.count);
    if (count_parser.count && !tokens) return COPPER_JSON_ERR_MEMORY;
    JsonParser fill_parser;
    memset(&fill_parser, 0, sizeof(fill_parser));
    fill_parser.source = source; fill_parser.length = source_length;
    fill_parser.status = COPPER_JSON_OK; fill_parser.tokens = tokens;
    fill_parser.capacity = count_parser.count;
    root = COPPER_JSON_NO_TOKEN;
    if (!parse_value(&fill_parser, COPPER_JSON_NO_TOKEN,
                     COPPER_JSON_NO_TOKEN, 0, &root)) return fill_parser.status;
    skip_ws(&fill_parser);
    if (fill_parser.pos != source_length) return COPPER_JSON_ERR_SYNTAX;
    CopperJsonDocument doc = {source, source_length, tokens,
                              fill_parser.count, root, arena};
    for (size_t i = 0; i < doc.token_count; ++i) {
        if (tokens[i].type == COPPER_JSON_OBJECT && duplicate_keys(&doc, i)) {
            if (error) {
                size_t line = 1u, column = 1u;
                for (size_t pos = 0; pos < tokens[i].start; ++pos) {
                    if (source[pos] == '\n') { ++line; column = 1u; }
                    else ++column;
                }
                *error = (CopperJsonError){COPPER_JSON_ERR_DUPLICATE_KEY,
                    tokens[i].start, line, column,
                    "duplicate key in JSON object"};
            }
            return COPPER_JSON_ERR_DUPLICATE_KEY;
        }
    }
    *out = doc;
    return COPPER_JSON_OK;
}

size_t copper_json_object_get(const CopperJsonDocument *doc,
                              size_t object_token, const char *key) {
    if (!doc || !key || object_token >= doc->token_count ||
        doc->tokens[object_token].type != COPPER_JSON_OBJECT) return COPPER_JSON_NO_TOKEN;
    for (size_t i = doc->tokens[object_token].first_child;
         i != COPPER_JSON_NO_TOKEN; i = doc->tokens[i].next_sibling)
        if (key_span_equal(doc, doc->tokens[i].key_start,
                           doc->tokens[i].key_length, key)) return i;
    return COPPER_JSON_NO_TOKEN;
}

size_t copper_json_array_at(const CopperJsonDocument *doc,
                            size_t array_token, size_t index) {
    if (!doc || array_token >= doc->token_count ||
        doc->tokens[array_token].type != COPPER_JSON_ARRAY) return COPPER_JSON_NO_TOKEN;
    size_t i = doc->tokens[array_token].first_child;
    while (i != COPPER_JSON_NO_TOKEN && index) {
        i = doc->tokens[i].next_sibling;
        --index;
    }
    return i;
}

size_t copper_json_object_key_count(const CopperJsonDocument *doc,
                                    size_t object_token, const char *key) {
    if (!doc || !key || object_token >= doc->token_count ||
        doc->tokens[object_token].type != COPPER_JSON_OBJECT) return 0;
    size_t count = 0;
    for (size_t i = doc->tokens[object_token].first_child;
         i != COPPER_JSON_NO_TOKEN; i = doc->tokens[i].next_sibling)
        if (key_span_equal(doc, doc->tokens[i].key_start,
                           doc->tokens[i].key_length, key)) ++count;
    return count;
}

bool copper_json_object_keys_allowed(const CopperJsonDocument *doc,
                                     size_t object_token,
                                     const char *const *allowed_keys,
                                     size_t allowed_key_count) {
    if (!doc || object_token >= doc->token_count || !allowed_keys ||
        doc->tokens[object_token].type != COPPER_JSON_OBJECT) return false;
    const CopperJsonToken *object = &doc->tokens[object_token];
    for (size_t token = object->first_child; token != COPPER_JSON_NO_TOKEN;
         token = doc->tokens[token].next_sibling) {
        bool found = false;
        for (size_t i = 0; i < allowed_key_count; ++i) {
            if (allowed_keys[i] && key_span_equal(doc,
                    doc->tokens[token].key_start,
                    doc->tokens[token].key_length, allowed_keys[i])) {
                found = true;
                break;
            }
        }
        if (!found) return false;
    }
    return true;
}

static bool emit_utf8(char *out, size_t capacity, size_t *used, uint32_t cp) {
    unsigned char b[4]; size_t n;
    if (cp == 0u) return false;
    if (cp <= 0x7fu) { b[0] = (unsigned char)cp; n = 1u; }
    else if (cp <= 0x7ffu) { b[0] = (unsigned char)(0xc0u | (cp >> 6)); b[1] = (unsigned char)(0x80u | (cp & 63u)); n = 2u; }
    else if (cp <= 0xffffu) { b[0] = (unsigned char)(0xe0u | (cp >> 12)); b[1] = (unsigned char)(0x80u | ((cp >> 6) & 63u)); b[2] = (unsigned char)(0x80u | (cp & 63u)); n = 3u; }
    else if (cp <= 0x10ffffu) { b[0] = (unsigned char)(0xf0u | (cp >> 18)); b[1] = (unsigned char)(0x80u | ((cp >> 12) & 63u)); b[2] = (unsigned char)(0x80u | ((cp >> 6) & 63u)); b[3] = (unsigned char)(0x80u | (cp & 63u)); n = 4u; }
    else return false;
    if (*used > capacity || n > capacity - *used) return false;
    memcpy(out + *used, b, n); *used += n; return true;
}

bool copper_json_token_string(const CopperJsonDocument *doc, size_t token,
                              Arena *arena, const char **out) {
    if (!doc || !arena || !out || token >= doc->token_count ||
        doc->tokens[token].type != COPPER_JSON_STRING) return false;
    const CopperJsonToken *t = &doc->tokens[token];
    size_t max = t->end - t->start;
    char *dst = (char *)arena_alloc(arena, max + 1u);
    if (!dst) return false;
    size_t used = 0;
    for (size_t i = t->start + 1u; i + 1u < t->end;) {
        unsigned char c = (unsigned char)doc->source[i++];
        if (c != '\\') { dst[used++] = (char)c; continue; }
        char e = doc->source[i++];
        switch (e) {
        case '"': dst[used++] = '"'; break; case '\\': dst[used++] = '\\'; break;
        case '/': dst[used++] = '/'; break; case 'b': dst[used++] = '\b'; break;
        case 'f': dst[used++] = '\f'; break; case 'n': dst[used++] = '\n'; break;
        case 'r': dst[used++] = '\r'; break; case 't': dst[used++] = '\t'; break;
        case 'u': {
            uint32_t cp = 0;
            for (unsigned k = 0; k < 4u; ++k) {
                char h = doc->source[i++];
                cp = (cp << 4) | (uint32_t)(h >= '0' && h <= '9' ? h - '0' :
                     h >= 'a' && h <= 'f' ? h - 'a' + 10 : h - 'A' + 10);
            }
            if (cp >= 0xd800u && cp <= 0xdbffu) {
                i += 2u; uint32_t low = 0;
                for (unsigned k = 0; k < 4u; ++k) {
                    char h = doc->source[i++];
                    low = (low << 4) | (uint32_t)(h >= '0' && h <= '9' ? h - '0' :
                          h >= 'a' && h <= 'f' ? h - 'a' + 10 : h - 'A' + 10);
                }
                cp = 0x10000u + (((cp - 0xd800u) << 10) | (low - 0xdc00u));
            }
            if (!emit_utf8(dst, max, &used, cp)) return false;
            break;
        }
        default: return false;
        }
    }
    dst[used] = '\0'; *out = dst; return true;
}

bool copper_json_token_i64(const CopperJsonDocument *doc, size_t token,
                           int64_t *out) {
    if (!doc || !out || token >= doc->token_count ||
        doc->tokens[token].type != COPPER_JSON_NUMBER) return false;
    const CopperJsonToken *t = &doc->tokens[token];
    size_t i = t->start; bool neg = false; uint64_t v = 0;
    if (doc->source[i] == '-') { neg = true; ++i; }
    if (i >= t->end) return false;
    for (; i < t->end; ++i) {
        char c = doc->source[i]; if (c < '0' || c > '9') return false;
        unsigned d = (unsigned)(c - '0');
        if (v > (UINT64_MAX - d) / 10u) return false;
        v = v * 10u + d;
    }
    if (neg) {
        if (v > (uint64_t)INT64_MAX + 1u) return false;
        *out = v == (uint64_t)INT64_MAX + 1u ? INT64_MIN : -(int64_t)v;
    } else {
        if (v > INT64_MAX) return false;
        *out = (int64_t)v;
    }
    return true;
}

bool copper_json_token_bool(const CopperJsonDocument *doc, size_t token,
                            bool *out) {
    if (!doc || !out || token >= doc->token_count) return false;
    if (doc->tokens[token].type == COPPER_JSON_TRUE) { *out = true; return true; }
    if (doc->tokens[token].type == COPPER_JSON_FALSE) { *out = false; return true; }
    return false;
}

bool copper_json_token_scaled_i64(const CopperJsonDocument *doc,
                                  size_t token, int64_t scale,
                                  int64_t *out) {
    if (!doc || !out || token >= doc->token_count || scale <= 0 ||
        doc->tokens[token].type != COPPER_JSON_NUMBER) return false;
    const CopperJsonToken *t = &doc->tokens[token];
    size_t i = t->start; bool neg = false; uint64_t whole = 0, frac = 0;
    uint64_t scale10 = 1u; unsigned frac_digits = 0; int exponent = 0;
    if (doc->source[i] == '-') { neg = true; ++i; }
    while (i < t->end && doc->source[i] >= '0' && doc->source[i] <= '9') {
        unsigned d = (unsigned)(doc->source[i++] - '0');
        if (whole > (UINT64_MAX - d) / 10u) return false;
        whole = whole * 10u + d;
    }
    if (i < t->end && doc->source[i] == '.') {
        ++i;
        while (i < t->end && doc->source[i] >= '0' && doc->source[i] <= '9') {
            unsigned d = (unsigned)(doc->source[i++] - '0');
            if (frac_digits < 18u) {
                if (scale10 > UINT64_MAX / 10u || frac > (UINT64_MAX - d) / 10u) return false;
                scale10 *= 10u; frac = frac * 10u + d; ++frac_digits;
            } else if (d != 0u) return false;
        }
    }
    if (i < t->end && (doc->source[i] == 'e' || doc->source[i] == 'E')) {
        ++i; bool exp_neg = false;
        if (i < t->end && (doc->source[i] == '+' || doc->source[i] == '-')) exp_neg = doc->source[i++] == '-';
        if (i >= t->end) return false;
        int e = 0;
        while (i < t->end) {
            char c = doc->source[i++]; if (c < '0' || c > '9') return false;
            if (e > 100) return false;
            e = e * 10 + (c - '0');
        }
        exponent = exp_neg ? -e : e;
    }
    if (i != t->end) return false;
    if (whole > UINT64_MAX / (uint64_t)scale) return false;
    uint64_t numerator = whole * (uint64_t)scale;
    if (frac_digits) {
        if (frac > UINT64_MAX / (uint64_t)scale) return false;
        uint64_t fractional_product = frac * (uint64_t)scale;
        if (fractional_product % scale10 != 0u) return false;
        uint64_t part = fractional_product / scale10;
        if (numerator > UINT64_MAX - part) return false;
        numerator += part;
    }
    while (exponent > 0) {
        if (numerator > UINT64_MAX / 10u) return false;
        numerator *= 10u; --exponent;
    }
    while (exponent < 0) {
        if (numerator % 10u != 0u) return false;
        numerator /= 10u; ++exponent;
    }
    if (neg) {
        if (numerator > (uint64_t)INT64_MAX + 1u) return false;
        *out = numerator == (uint64_t)INT64_MAX + 1u ? INT64_MIN : -(int64_t)numerator;
    } else {
        if (numerator > INT64_MAX) return false;
        *out = (int64_t)numerator;
    }
    return true;
}
