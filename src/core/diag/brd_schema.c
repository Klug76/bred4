#include "brd_schema.h"
#include "brd_json_dom.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

/*
 * brd_schema.c — draft-07 subset evaluation over a parsed schema DOM.
 */

#define SCH_EFF_MAX 32
#define SCH_REF_DEPTH 16

struct BrdSchema {
    char        *key;
    char        *text;     /* kept until the first use */
    size_t       text_len;
    BrdJsonDom  *dom;      /* parsed on the first get; NULL = not yet/failed */
    int32_t      root;
    bool         failed;
    BrdSchema   *next;
};

static BrdSchema *g_schemas;

/* A schema whose text failed to parse stays unconstrained. */
static bool sch_ready(const BrdSchema *z)
{
    return z && z->dom;
}

/* ── registry ──────────────────────────────────────────────────────── */

bool brd_schema_register(const char *key, const char *json, size_t len)
{
    if (!key || !json) return false;
    for (BrdSchema *s = g_schemas; s; s = s->next)
        if (strcmp(s->key, key) == 0) return true;
    BrdSchema *s = (BrdSchema *)calloc(1, sizeof(*s));
    if (!s) return false;
    s->key = (char *)malloc(strlen(key) + 1);
    s->text = (char *)malloc(len + 1);
    if (!s->key || !s->text) {
        free(s->key);
        free(s->text);
        free(s);
        return false;
    }
    memcpy(s->key, key, strlen(key) + 1);
    memcpy(s->text, json, len);
    s->text[len] = 0;
    s->text_len = len;
    s->root = BRD_JSON_NONE;
    s->next = g_schemas;
    g_schemas = s;
    return true;
}

/* Parses the stored text on the first use; a parse failure marks the
 * entry permanently unconstrained. */
static BrdSchema *schema_lookup(const char *key)
{
    for (BrdSchema *s = g_schemas; s; s = s->next) {
        if (strcmp(s->key, key) != 0) continue;
        if (!s->dom && !s->failed) {
            s->failed = !brd_json_dom_parse(s->text, s->text_len, &s->dom);
            if (s->dom) {
                s->root = 0;
                free(s->text);
                s->text = NULL;
                s->text_len = 0;
            }
        }
        return s;
    }
    return NULL;
}

const BrdSchema *brd_schema_get(const char *key)
{
    return key ? schema_lookup(key) : NULL;
}

void brd_schema_release_all(void)
{
    BrdSchema *s = g_schemas;
    g_schemas = NULL;
    while (s) {
        BrdSchema *next = s->next;
        free(s->key);
        free(s->text);
        brd_json_dom_free(s->dom);
        free(s);
        s = next;
    }
}

int32_t brd_schema_root(const BrdSchema *sch)
{
    return sch_ready(sch) ? sch->root : BRD_JSON_NONE;
}

/* ── effective constraints: $ref + allOf expansion ─────────────────── */

static int sch_kind_of(const BrdJsonDom *dom, BrdJsonNode n)
{
    switch (brd_json_type(dom, n)) {
    case BRD_JSON_OBJECT: return BRD_SCH_OBJ;
    case BRD_JSON_ARRAY: return BRD_SCH_ARR;
    case BRD_JSON_STRING: return BRD_SCH_STR;
    case BRD_JSON_NUMBER: return BRD_SCH_NUM;
    case BRD_JSON_BOOL: return BRD_SCH_BOOL;
    default: return BRD_SCH_NULL;
    }
}

/* "type" keyword of one constraint node: fills `types` with allowed
 * kinds (bitmask), returns false when the keyword is absent. */
static bool sch_types_one(const BrdSchema *z, BrdJsonNode n, uint8_t *types)
{
    BrdJsonNode t = brd_json_member(z->dom, n, "type");
    if (t < 0) return false;
    uint8_t mask = 0;
    if (brd_json_type(z->dom, t) == BRD_JSON_STRING) {
        uint32_t l = 0;
        const char *s = brd_json_str(z->dom, t, &l);
        if (l == 7 && memcmp(s, "integer", 7) == 0)
            mask |= (1u << BRD_SCH_NUM);
        else if (l == 6 && memcmp(s, "object", 6) == 0)
            mask |= (1u << BRD_SCH_OBJ);
        else if (l == 5 && memcmp(s, "array", 5) == 0)
            mask |= (1u << BRD_SCH_ARR);
        else if (l == 6 && memcmp(s, "string", 6) == 0)
            mask |= (1u << BRD_SCH_STR);
        else if (l == 6 && memcmp(s, "number", 6) == 0)
            mask |= (1u << BRD_SCH_NUM);
        else if (l == 7 && memcmp(s, "boolean", 7) == 0)
            mask |= (1u << BRD_SCH_BOOL);
        else if (l == 4 && memcmp(s, "null", 4) == 0)
            mask |= (1u << BRD_SCH_NULL);
    } else if (brd_json_type(z->dom, t) == BRD_JSON_ARRAY) {
        uint32_t n2 = brd_json_array_len(z->dom, t);
        for (uint32_t i = 0; i < n2; i++) {
            BrdJsonNode e = brd_json_at(z->dom, t, i);
            if (brd_json_type(z->dom, e) != BRD_JSON_STRING) continue;
            uint32_t l = 0;
            const char *s = brd_json_str(z->dom, e, &l);
            if (l == 7 && memcmp(s, "integer", 7) == 0)
                mask |= (1u << BRD_SCH_NUM);
            else if (l == 6 && memcmp(s, "object", 6) == 0)
                mask |= (1u << BRD_SCH_OBJ);
            else if (l == 5 && memcmp(s, "array", 5) == 0)
                mask |= (1u << BRD_SCH_ARR);
            else if (l == 6 && memcmp(s, "string", 6) == 0)
                mask |= (1u << BRD_SCH_STR);
            else if (l == 6 && memcmp(s, "number", 6) == 0)
                mask |= (1u << BRD_SCH_NUM);
            else if (l == 7 && memcmp(s, "boolean", 7) == 0)
                mask |= (1u << BRD_SCH_BOOL);
            else if (l == 4 && memcmp(s, "null", 4) == 0)
                mask |= (1u << BRD_SCH_NULL);
        }
    }
    *types = mask;
    return true;
}

/* Collect the effective constraint nodes for `node`: $ref is resolved
 * against the schema root, allOf members are inlined. */
static int eff_collect(const BrdSchema *z, int32_t node, int32_t *out,
                       int cap, int depth)
{
    if (depth > SCH_REF_DEPTH || node < 0) return 0;
    BrdJsonDom *dom = z->dom;
    BrdJsonNode ref = brd_json_member(dom, node, "$ref");
    if (ref >= 0 && brd_json_type(dom, ref) == BRD_JSON_STRING) {
        uint32_t l = 0;
        const char *p = brd_json_str(dom, ref, &l);
        /* only "#/..." pointers into this document are supported */
        if (l >= 2 && p[0] == '#' && p[1] == '/') {
            int32_t cur = z->root;
            const char *seg = p + 2;
            const char *endp = p + l;
            while (seg <= endp && cur >= 0) {
                const char *slash = memchr(seg, '/', (size_t)(endp - seg));
                size_t seglen = slash ? (size_t)(slash - seg)
                                      : (size_t)(endp - seg);
                if (seglen == 0 && seg >= endp) break;
                cur = brd_json_member_n(dom, cur, seg, (uint32_t)seglen);
                if (!slash) break;
                seg = slash + 1;
            }
            return cur >= 0
                 ? eff_collect(z, cur, out, cap, depth + 1) : 0;
        }
        return 0;
    }
    BrdJsonNode all = brd_json_member(dom, node, "allOf");
    if (all >= 0 && brd_json_type(dom, all) == BRD_JSON_ARRAY) {
        int count = 0;
        uint32_t n = brd_json_array_len(dom, all);
        for (uint32_t i = 0; i < n && count < cap; i++)
            count += eff_collect(z, brd_json_at(dom, all, i), out + count,
                                 cap - count, depth + 1);
        return count;
    }
    if (cap > 0) {
        out[0] = node;
        return 1;
    }
    return 0;
}

/* ── public checks ─────────────────────────────────────────────────── */

bool brd_schema_type_ok(const BrdSchema *sch, int32_t node, int kind)
{
    if (!sch_ready(sch) || node < 0) return true;
    int32_t eff[SCH_EFF_MAX];
    int n = eff_collect(sch, node, eff, SCH_EFF_MAX, 0);
    uint8_t all_mask = 0;
    bool constrained = false;
    for (int i = 0; i < n; i++) {
        uint8_t mask = 0;
        if (!sch_types_one(sch, eff[i], &mask)) continue;
        constrained = true;
        all_mask |= mask;
    }
    if (!constrained) return true;
    return (all_mask & (1u << kind)) != 0;
}

/* First `properties` member whose object contains `key`. */
static int32_t sch_properties_of(const BrdSchema *z, BrdJsonNode n)
{
    BrdJsonNode p = brd_json_member(z->dom, n, "properties");
    if (p >= 0 && brd_json_type(z->dom, p) == BRD_JSON_OBJECT) return p;
    return BRD_JSON_NONE;
}

bool brd_schema_prop_known(const BrdSchema *sch, int32_t node,
                           const char *key, uint32_t key_len)
{
    if (!sch_ready(sch) || node < 0) return true;
    int32_t eff[SCH_EFF_MAX];
    int n = eff_collect(sch, node, eff, SCH_EFF_MAX, 0);
    bool any_false = false;
    for (int i = 0; i < n; i++) {
        int32_t props = sch_properties_of(sch, eff[i]);
        if (props >= 0
            && brd_json_member_n(sch->dom, props, key, key_len) >= 0)
            return true;
        BrdJsonNode add = brd_json_member(sch->dom, eff[i],
                                          "additionalProperties");
        if (add >= 0 && brd_json_type(sch->dom, add) == BRD_JSON_BOOL
            && !brd_json_bool(sch->dom, add))
            any_false = true;
    }
    return !any_false;
}

uint8_t brd_schema_prop_bit(const BrdSchema *sch, int32_t node,
                            const char *key, uint32_t key_len)
{
    if (!sch_ready(sch) || node < 0) return 64;
    int32_t eff[SCH_EFF_MAX];
    int n = eff_collect(sch, node, eff, SCH_EFF_MAX, 0);
    for (int i = 0; i < n; i++) {
        int32_t props = sch_properties_of(sch, eff[i]);
        if (props < 0) continue;
        int members = brd_json_members(sch->dom, props);
        if (members > 64) members = 64;
        for (int m = 0; m < members; m++) {
            const char *name = brd_json_member_name(sch->dom, props, m);
            if (!name) continue;
            if (strlen(name) == key_len
                && memcmp(name, key, key_len) == 0)
                return (uint8_t)m;
        }
    }
    return 64;
}

int32_t brd_schema_child(const BrdSchema *sch, int32_t node,
                         const char *key, uint32_t key_len)
{
    if (!sch_ready(sch) || node < 0) return BRD_SCHEMA_NONE;
    int32_t eff[SCH_EFF_MAX];
    int n = eff_collect(sch, node, eff, SCH_EFF_MAX, 0);
    for (int i = 0; i < n; i++) {
        int32_t props = sch_properties_of(sch, eff[i]);
        if (props < 0) continue;
        BrdJsonNode child = brd_json_member_n(sch->dom, props, key, key_len);
        if (child >= 0) return child;
    }
    for (int i = 0; i < n; i++) {
        BrdJsonNode add = brd_json_member(sch->dom, eff[i],
                                          "additionalProperties");
        if (add < 0) continue;
        if (brd_json_type(sch->dom, add) == BRD_JSON_BOOL)
            return brd_json_bool(sch->dom, add) ? BRD_SCHEMA_NONE
                                                : BRD_SCHEMA_FORBIDDEN;
        return add;   /* additionalProperties as a schema */
    }
    return BRD_SCHEMA_NONE;
}

int32_t brd_schema_child_at(const BrdSchema *sch, int32_t node,
                            uint32_t index)
{
    if (!sch_ready(sch) || node < 0) return BRD_SCHEMA_NONE;
    int32_t eff[SCH_EFF_MAX];
    int n = eff_collect(sch, node, eff, SCH_EFF_MAX, 0);
    for (int i = 0; i < n; i++) {
        BrdJsonNode items = brd_json_member(sch->dom, eff[i], "items");
        if (items < 0) continue;
        if (brd_json_type(sch->dom, items) == BRD_JSON_ARRAY)
            return index < brd_json_array_len(sch->dom, items)
                 ? brd_json_at(sch->dom, items, index) : BRD_SCHEMA_NONE;
        return items;
    }
    return BRD_SCHEMA_NONE;
}

int32_t brd_schema_resolve(const BrdSchema *sch, int32_t node, int kind)
{
    if (!sch_ready(sch) || node < 0) return BRD_SCHEMA_NONE;
    /* Combos are honored only on the node itself. oneOf/anyOf buried
     * under allOf/$ref members stay part of the conjunction and degrade
     * to "no constraint" — hoisting them would drop the sibling allOf
     * members from the bound schema. */
    int32_t branches[SCH_EFF_MAX];
    int bcount = 0;
    for (int alt = 0; alt < 2 && bcount < SCH_EFF_MAX; alt++) {
        BrdJsonNode combo = brd_json_member(sch->dom, node,
                                            alt == 0 ? "oneOf" : "anyOf");
        if (combo < 0 || brd_json_type(sch->dom, combo) != BRD_JSON_ARRAY)
            continue;
        uint32_t cnt = brd_json_array_len(sch->dom, combo);
        for (uint32_t k = 0; k < cnt && bcount < SCH_EFF_MAX; k++)
            branches[bcount++] = brd_json_at(sch->dom, combo, k);
    }
    if (bcount == 0) return node;
    int survivors = 0;
    int32_t last = BRD_SCHEMA_NONE;
    for (int i = 0; i < bcount; i++) {
        if (brd_schema_type_ok(sch, branches[i], kind)) {
            survivors++;
            last = branches[i];
        }
    }
    if (survivors == 0) return BRD_SCHEMA_FORBIDDEN;
    if (survivors == 1) return last;
    return BRD_SCHEMA_NONE;   /* several type-matching branches: skip */
}

bool brd_schema_enum_ok(const BrdSchema *sch, int32_t node, int kind,
                        const char *raw, uint32_t len)
{
    if (!sch_ready(sch) || node < 0) return true;
    int32_t eff[SCH_EFF_MAX];
    int n = eff_collect(sch, node, eff, SCH_EFF_MAX, 0);
    BrdJsonNode vals = BRD_JSON_NONE;
    bool has_const = false;
    for (int i = 0; i < n && vals < 0; i++) {
        vals = brd_json_member(sch->dom, eff[i], "enum");
        if (vals >= 0 && brd_json_type(sch->dom, vals) != BRD_JSON_ARRAY)
            vals = BRD_JSON_NONE;
        if (vals < 0) {
            vals = brd_json_member(sch->dom, eff[i], "const");
            has_const = vals >= 0;
        }
    }
    if (vals < 0) return true;
    uint32_t count = has_const ? 1u : brd_json_array_len(sch->dom, vals);
    for (uint32_t i = 0; i < count; i++) {
        BrdJsonNode v = has_const ? vals : brd_json_at(sch->dom, vals, i);
        BrdJsonType vt = brd_json_type(sch->dom, v);
        if (vt == BRD_JSON_STRING && kind == BRD_SCH_STR) {
            /* raw is the captured string content (no quotes); escaped
             * document strings compare as a prefix (lenient) */
            uint32_t sl = 0;
            const char *sv = brd_json_str(sch->dom, v, &sl);
            if (memchr(raw, '\\', len)) {
                if (len >= sl && memcmp(raw, sv, sl) == 0) return true;
                continue;
            }
            if (len == sl && memcmp(raw, sv, sl) == 0) return true;
        } else if (vt == BRD_JSON_NUMBER && kind == BRD_SCH_NUM) {
            double num = brd_json_num_text(raw, len);
            if (num == brd_json_num(sch->dom, v)) return true;
        } else if (vt == BRD_JSON_BOOL && kind == BRD_SCH_BOOL) {
            bool b = len == 4 && memcmp(raw, "true", 4) == 0;
            if (b == brd_json_bool(sch->dom, v)) return true;
        } else if (vt == BRD_JSON_NULL && kind == BRD_SCH_NULL) {
            return len == 4 && memcmp(raw, "null", 4) == 0;
        }
        /* entries of another kind are skipped */
    }
    return false;
}

static void sch_limit_one(const BrdSchema *z, BrdJsonNode n, const char *kw,
                          double *lo, double *hi, bool *have_lo, bool *have_hi)
{
    BrdJsonNode m = brd_json_member(z->dom, n, kw);
    if (m < 0 || brd_json_type(z->dom, m) != BRD_JSON_NUMBER) return;
    double v = brd_json_num(z->dom, m);
    if (strncmp(kw, "max", 3) == 0) {
        if (!*have_hi || v < *hi) {
            *hi = v;
            *have_hi = true;
        }
    } else {
        if (!*have_lo || v > *lo) {
            *lo = v;
            *have_lo = true;
        }
    }
}

bool brd_schema_range_ok(const BrdSchema *sch, int32_t node, int kind,
                         double num)
{
    if (!sch_ready(sch) || node < 0) return true;
    int32_t eff[SCH_EFF_MAX];
    int n = eff_collect(sch, node, eff, SCH_EFF_MAX, 0);
    /* keyword applicability per value kind */
    static const char *kws_min[] = { "minimum", "minLength", "minItems" };
    static const char *kws_max[] = { "maximum", "maxLength", "maxItems" };
    int sel = kind == BRD_SCH_NUM ? 0
            : kind == BRD_SCH_STR ? 1
            : kind == BRD_SCH_ARR ? 2 : -1;
    if (sel < 0) return true;
    double lo = 0, hi = 0;
    bool have_lo = false, have_hi = false;
    for (int i = 0; i < n; i++) {
        sch_limit_one(sch, eff[i], kws_min[sel], &lo, &hi, &have_lo, &have_hi);
        sch_limit_one(sch, eff[i], kws_max[sel], &lo, &hi, &have_lo, &have_hi);
    }
    if (have_lo && num < lo) return false;
    if (have_hi && num > hi) return false;
    return true;
}

bool brd_schema_required_ok(const BrdSchema *sch, int32_t node, uint64_t seen)
{
    if (!sch_ready(sch) || node < 0) return true;
    int32_t eff[SCH_EFF_MAX];
    int n = eff_collect(sch, node, eff, SCH_EFF_MAX, 0);
    for (int i = 0; i < n; i++) {
        BrdJsonNode req = brd_json_member(sch->dom, eff[i], "required");
        if (req < 0 || brd_json_type(sch->dom, req) != BRD_JSON_ARRAY)
            continue;
        uint32_t cnt = brd_json_array_len(sch->dom, req);
        for (uint32_t k = 0; k < cnt; k++) {
            BrdJsonNode e = brd_json_at(sch->dom, req, k);
            if (brd_json_type(sch->dom, e) != BRD_JSON_STRING) continue;
            uint32_t l = 0;
            const char *name = brd_json_str(sch->dom, e, &l);
            uint8_t bit = brd_schema_prop_bit(sch, node, name, l);
            if (bit < 64 && !(seen & ((uint64_t)1 << bit))) return false;
        }
    }
    return true;
}

/* ── built-ins ─────────────────────────────────────────────────────── */

typedef struct {
    const char        *key;
    const char        *json;
    const char *const *basenames;
} SchemaBuiltin;

extern const char brd_schema_json_package[];
extern const char brd_schema_json_tsconfig[];
extern const char brd_schema_json_jsconfig[];

static const char *const k_base_package[] = { "package.json", NULL };
static const char *const k_base_tsconfig[] = { "tsconfig.json", NULL };
static const char *const k_base_jsconfig[] = { "jsconfig.json", NULL };

static const SchemaBuiltin k_builtins[] = {
    { "builtin:package.json", brd_schema_json_package, k_base_package },
    { "builtin:tsconfig.json", brd_schema_json_tsconfig, k_base_tsconfig },
    { "builtin:jsconfig.json", brd_schema_json_jsconfig, k_base_jsconfig },
};

uint32_t brd_schema_builtin_count(void)
{
    return (uint32_t)(sizeof(k_builtins) / sizeof(k_builtins[0]));
}

void brd_schema_register_builtins(void)
{
    for (uint32_t i = 0; i < brd_schema_builtin_count(); i++)
        brd_schema_register(k_builtins[i].key, k_builtins[i].json,
                            strlen(k_builtins[i].json));
}

const char *brd_schema_builtin_for_basename(const char *base)
{
    for (uint32_t i = 0; i < brd_schema_builtin_count(); i++) {
        const char *const *names = k_builtins[i].basenames;
        for (uint32_t k = 0; names[k]; k++) {
            const char *a = base, *b = names[k];
            while (*a && *b) {
                int ca = tolower((unsigned char)*a);
                int cb = tolower((unsigned char)*b);
                if (ca != cb) break;
                a++;
                b++;
            }
            if (*a == 0 && *b == 0) return k_builtins[i].key;
        }
    }
    return NULL;
}
