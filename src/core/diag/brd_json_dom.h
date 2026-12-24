#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * brd_json_dom.h — minimal read-only JSON DOM for schema documents.
 *
 * Values live in one flat node array; strings and numbers are stored
 * decoded in a single byte pool (strings unescaped, numbers as raw text).
 * Used by the JSON schema validator; not a general-purpose parser.
 */

typedef struct BrdJsonDom BrdJsonDom;
typedef int32_t BrdJsonNode;   /* < 0 = none */

typedef enum {
    BRD_JSON_NULL = 0,
    BRD_JSON_BOOL,
    BRD_JSON_NUMBER,
    BRD_JSON_STRING,
    BRD_JSON_ARRAY,
    BRD_JSON_OBJECT
} BrdJsonType;

#define BRD_JSON_NONE ((BrdJsonNode)-1)

/* Parses `text` (len bytes, UTF-8, may contain NULs as data). Returns
 * false on malformed input or OOM; `*out` is then untouched. */
bool brd_json_dom_parse(const char *text, size_t len, BrdJsonDom **out);
void brd_json_dom_free(BrdJsonDom *dom);

/* Root value of the document (object, array or scalar). */
BrdJsonNode brd_json_root(const BrdJsonDom *dom);

BrdJsonType brd_json_type(const BrdJsonDom *dom, BrdJsonNode n);

/* Object members in document order. */
int          brd_json_members(const BrdJsonDom *dom, BrdJsonNode obj);
const char  *brd_json_member_name(const BrdJsonDom *dom, BrdJsonNode obj,
                                   int index);
BrdJsonNode  brd_json_member_value(const BrdJsonDom *dom, BrdJsonNode obj,
                                   int index);
BrdJsonNode  brd_json_member(const BrdJsonDom *dom, BrdJsonNode obj,
                             const char *name);
BrdJsonNode  brd_json_member_n(const BrdJsonDom *dom, BrdJsonNode obj,
                               const char *name, uint32_t name_len);

/* Array elements. */
uint32_t    brd_json_array_len(const BrdJsonDom *dom, BrdJsonNode arr);
BrdJsonNode brd_json_at(const BrdJsonDom *dom, BrdJsonNode arr, uint32_t i);

/* Scalars; strings/numbers return their pool text (not NUL-terminated
 * for numbers, NUL-terminated for strings). */
bool        brd_json_bool(const BrdJsonDom *dom, BrdJsonNode n);
const char *brd_json_str(const BrdJsonDom *dom, BrdJsonNode n,
                         uint32_t *len);
/* Raw pool text of a string or number node (numbers are not NUL-terminated);
 * NULL for any other type. */
const char *brd_json_scalar(const BrdJsonDom *dom, BrdJsonNode n,
                            uint32_t *len);
double      brd_json_num(const BrdJsonDom *dom, BrdJsonNode n);
/* Raw number text (len bytes) -> double. */
double      brd_json_num_text(const char *raw, uint32_t len);
