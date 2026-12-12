#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

/*
 * brd_schema.h — JSON Schema (draft-07 subset) evaluation for the
 * streaming JSON diagnostics validator.
 *
 * Supported keywords: type, enum, const, properties, required,
 * additionalProperties (bool | schema), items (schema | tuple),
 * minItems, maxItems, minLength, maxLength, minimum, maximum,
 * allOf (conjunction), $ref ("#/..." pointers, materialized on the fly).
 * Everything else (pattern, format, oneOf/anyOf with several
 * type-matching branches, if/then/else, ...) degrades to "no constraint"
 * or is pruned by value type — no false positives by design.
 */

typedef struct BrdSchema BrdSchema;

/* Value kinds the validator reports; mirrors BrdJsonType plus the two
 * container kinds the streaming machine pushes as frames. */
enum {
    BRD_SCH_OBJ = 0,
    BRD_SCH_ARR,
    BRD_SCH_STR,
    BRD_SCH_NUM,
    BRD_SCH_BOOL,
    BRD_SCH_NULL
};

/* Registers schema text under `key` (idempotent: an existing key is
 * kept). The text is copied; parsing happens lazily on first get.
 * Returns false on OOM. */
bool brd_schema_register(const char *key, const char *json, size_t len);
/* Drops every registered schema (tests call this in teardown so the
 * process-wide cache does not show up in leak dumps). */
void brd_schema_release_all(void);

/* NULL when the key is unknown or its text failed to parse. */
const BrdSchema *brd_schema_get(const char *key);

/* Built-in schemas (generated table). */
uint32_t     brd_schema_builtin_count(void);
void         brd_schema_register_builtins(void);
/* Case-insensitive basename -> builtin key; NULL when none matches. */
const char  *brd_schema_builtin_for_basename(const char *base);

/* Root constraint node. */
int32_t brd_schema_root(const BrdSchema *sch);

/* Schema for a child of an object constraint: properties[key], else
 * additionalProperties (false -> BRD_SCHEMA_FORBIDDEN, schema -> that
 * node, absent -> BRD_SCHEMA_NONE). */
#define BRD_SCHEMA_NONE      (-1)
#define BRD_SCHEMA_FORBIDDEN (-2)
int32_t brd_schema_child(const BrdSchema *sch, int32_t node,
                         const char *key, uint32_t key_len);
/* True when the property is declared in `properties` or
 * additionalProperties is not `false`. */
bool    brd_schema_prop_known(const BrdSchema *sch, int32_t node,
                              const char *key, uint32_t key_len);
/* Bit index (0..63) of the property for the seen-set: the ordinal of the
 * first exact match among the effective members' properties, in
 * eff_collect order; 64 once the ordinal reaches 64. */
uint8_t brd_schema_prop_bit(const BrdSchema *sch, int32_t node,
                            const char *key, uint32_t key_len);
/* Schema for an array element: items schema, or tuple[index] when items
 * is an array; BRD_SCHEMA_NONE when out of the tuple or unconstrained. */
int32_t brd_schema_child_at(const BrdSchema *sch, int32_t node,
                            uint32_t index);

/* oneOf/anyOf pruning by value kind: a node without them is returned
 * as-is; exactly one type-matching branch wins; several -> NONE (skip);
 * zero -> FORBIDDEN (no branch allows the kind). */
int32_t brd_schema_resolve(const BrdSchema *sch, int32_t node, int kind);

bool brd_schema_type_ok(const BrdSchema *sch, int32_t node, int kind);
/* enum / const membership of a raw scalar (quotes kept for strings). */
bool brd_schema_enum_ok(const BrdSchema *sch, int32_t node, int kind,
                        const char *raw, uint32_t len);
/* minItems/maxItems (kind = array, num = element count), minLength/
 * maxLength (kind = string, num = char count), minimum/maximum
 * (kind = number). */
bool brd_schema_range_ok(const BrdSchema *sch, int32_t node, int kind,
                         double num);
/* required: every required name among the first 64 canonically numbered
 * properties must have its bit set in `seen`. A non-zero key_cap means the
 * caller saw an overlong key it could not identify: required names longer
 * than that cap are skipped (their presence cannot be proven). */
bool brd_schema_required_ok(const BrdSchema *sch, int32_t node,
                            uint64_t seen, uint32_t key_cap);
