#include "brd_lex_vm.h"
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>

/*
 * brd_lex_vm.c — Pike VM over the generated tier-A tables (ported from
 * lex_probe1/r6_runtime/rt.c).
 */

#define MAX_STACK      256
#define MAX_SCRATCH      8
#define CAP_NODES  (1u << 17)
#define LB_CACHE_BITS   14
#define LB_CACHE_SIZE (1u << LB_CACHE_BITS)

#define EXT_SLOTS        8
#define EXT_ATOM_MAX   256

#define CAPTURE_STACK      8
#define MAX_CAPTURE_DEPTH  8

#define TP_ICASE    1
#define TP_OPT_BS   2
#define TP_LEAD_WB  4
#define TP_TAIL_WB  8
#define TP_TAIL_EOL 16
#define TP_TAIL_NEG 32
#define TP_LB_NEG   64

/* Debug seams: lexing also runs on the print worker over the private
 * layout clone, so the toggles and counters are atomics. */
#if defined(FLO_DEBUG_MODE) && FLO_DEBUG_MODE > 0
static _Atomic bool ws_run_off;
static _Atomic uint64_t ws_run_skips;
#define WS_RUN_ENABLED() \
    (!atomic_load_explicit(&ws_run_off, memory_order_relaxed))
#define WS_RUN_NOTE_SKIP() \
    (atomic_fetch_add_explicit(&ws_run_skips, 1u, memory_order_relaxed))
static _Atomic bool rev_off;
static _Atomic uint64_t rev_matches;
#define REV_ENABLED() \
    (!atomic_load_explicit(&rev_off, memory_order_relaxed))
#define REV_NOTE_MATCH() \
    (atomic_fetch_add_explicit(&rev_matches, 1u, memory_order_relaxed))
static _Atomic bool fence_off;
static _Atomic uint64_t fence_hits;
#define FENCE_ENABLED() \
    (!atomic_load_explicit(&fence_off, memory_order_relaxed))
#define FENCE_NOTE_HIT() \
    (atomic_fetch_add_explicit(&fence_hits, 1u, memory_order_relaxed))
#else
#define WS_RUN_ENABLED()   1
#define WS_RUN_NOTE_SKIP() ((void)0)
#define REV_ENABLED()      1
#define REV_NOTE_MATCH()   ((void)0)
#define FENCE_ENABLED()    1
#define FENCE_NOTE_HIT()   ((void)0)
#endif

typedef struct {
    uint32_t slot, value, parent;
} CapNode;

typedef struct {
    uint32_t pc, cap, rpos;
} Thread;

typedef struct {
    uint16_t count;
    uint16_t slots[EXT_SLOTS];
    uint32_t atom_off[EXT_SLOTS];
    uint16_t atom_len[EXT_SLOTS];
} BrdLexVmExt;

typedef struct {
    uint32_t *visited;
    uint32_t *clist, *nlist;
    Thread   *tlist, *tnlist, *tstack;
    uint32_t  gen;
    int       cap;      /* thread entries: two per program pc at most */
    uint32_t  vcap;     /* visited entries: every grammar pc */
} Scratch;

typedef BrdLexVmFrame Frame;

typedef struct {
    uint32_t set, epoch;
    int      pos;
    uint8_t  neg, val, used;
} LbCacheEnt;

/* Reverse program of a lookbehind body: CSR of reversed instruction edges,
 * built on first use for bodies made only of CHAR/SPLIT/JMP/ASSERT/SAVE/
 * MATCH. Matching walks from the accept state back to the start, so the
 * caller's start-position loop collapses into one bounded pass. */
typedef struct {
    uint32_t *off;      /* n + 1 predecessor ranges, local pc */
    uint32_t *list;
    uint32_t  n;
    uint8_t   state;    /* 0 = not built, 1 = ready, 2 = not reversible */
} RevProg;

struct BrdLexVm {
    const BrdLexVmGrammar *g;
    Scratch        scr[MAX_SCRATCH];
    CapNode       *cap_pool;
    uint32_t       cap_n;
    uint32_t       cap_limit;
    bool           cap_oom;
    LbCacheEnt    *lb_cache;
    uint32_t       lb_epoch;
    Frame         *stack;
    BrdLexVmFrame  *frames;
    BrdLexVmStacks *flat_st;   /* reused by the flat drivers */
    int            max_prog;   /* longest rule program in instructions */
    RevProg       *rev;        /* lazy, one entry per grammar program */
    uint8_t       *prog_save;  /* program contains a capture save */
};

typedef struct {
    BrdLexVm            *vm;
    const BrdLexVmGrammar *g;
    BrdLexVmStacks        *st;
    const BrdLexVmExt     *ext;
    const uint32_t       *init;   /* outer captures visible to lookarounds */
    const uint8_t        *s;
    int line_start, line_end, line_limit;
    int depth;
    int anchor;            /* \G position, -1 = unset */
    uint8_t doc_start;     /* scanning the first row of the document */
    uint8_t doc_end;       /* scanning the last row of the document */
    uint8_t cap_depth;     /* nested capture-pattern scans */
} Mctx;

typedef struct {
    uint32_t state;
    uint32_t ext_idx;
    uint32_t anchor;
    uint16_t parent;
    uint16_t pad;
    uint32_t caps[BRD_LEX_VM_MAX_SLOTS];
} AStackNode;

struct BrdLexVmStacks {
    const BrdLexVmGrammar *g;
    AStackNode *nodes;
    uint32_t    count;
    uint32_t    cap;
    uint32_t   *hash;
    uint32_t    hash_cap;
    BrdLexVmExt *exts;
    uint32_t    ext_count;
    uint32_t    ext_cap;
    uint32_t   *ext_hash;
    uint32_t    ext_hash_cap;
    uint8_t    *atom_buf;
    uint32_t    atom_len;
    uint32_t    atom_cap;
    bool        overflow;
};

static uint32_t ext_capture(BrdLexVmStacks *st, uint64_t mask,
                            const uint32_t *caps, const uint8_t *s,
                            uint32_t limit);

static int32_t match_prog(Mctx *c, uint32_t prog_id, int pos, int scan_start,
                          const uint32_t *init, uint32_t *out,
                          int require_end);
static int lookbehind_ok(Mctx *c, const BrdLexVmIns *in, int pos,
                         int scan_start, const uint32_t *init);
static void scan_one_line(Mctx *c, Frame *stack, int *depth, int max_depth,
                          uint32_t root_state, BrdLexVmSpan *out,
                          uint32_t cap, uint32_t *count, bool *overflow);
static void scan_capture(Mctx *c, uint32_t state, int s, int e,
                         BrdLexVmSpan *out, uint32_t cap,
                         uint32_t *count, bool *overflow);
static int xml_empty_ok(const Mctx *c, uint32_t s0, uint32_t s1, int pos);

static inline const BrdLexVmIns *ins_at(const BrdLexVmGrammar *g, uint32_t i)
{
    return &g->ins[i];
}

static inline const BrdLexVmProg *prog_at(const BrdLexVmGrammar *g, uint32_t i)
{
    return &g->progs[i];
}

static inline const BrdLexVmState *state_at(const BrdLexVmGrammar *g, uint32_t i)
{
    return &g->states[i];
}

/* Innermost non-zero background along the context stack: nested states with
 * no scope of their own keep the enclosing colour (TextMate scope stack). */
static int frame_base_kind(const BrdLexVmGrammar *g, const Frame *stack,
                           int depth)
{
    int kind = 0;
    for (int i = 0; i < depth; i++) {
        int b = g->states[stack[i].state].base_kind;
        if (b == 0xFF) kind = 0;   /* explicit plain: embedded code boundary */
        else if (b) kind = b;
    }
    return kind;
}

static inline const uint32_t *mask_at(const BrdLexVmGrammar *g, uint32_t i)
{
    return g->masks[i].w;
}

static inline const BrdLexVmTrie *trie_at(const BrdLexVmGrammar *g, uint32_t i)
{
    return &g->tries[i];
}

static inline const BrdLexVmTrieNode *trie_node_at(const BrdLexVmGrammar *g,
                                                  uint32_t i)
{
    return &g->trie_nodes[i];
}

static inline const BrdLexVmTrieEdge *trie_edge_at(const BrdLexVmGrammar *g,
                                                  uint32_t i)
{
    return &g->trie_edges[i];
}

static inline const BrdLexVmTrieWord *trie_word_at(const BrdLexVmGrammar *g,
                                                  uint32_t i)
{
    return &g->trie_words[i];
}

static inline const BrdLexVmTrieProg *trie_prog_at(const BrdLexVmGrammar *g,
                                                  uint32_t i)
{
    return &g->trie_progs[i];
}

static const uint8_t *str_ptr(const BrdLexVmGrammar *g, uint32_t i)
{
    return g->str_data + g->str_offs[i];
}

static int mask_has(const uint32_t *m, uint8_t b)
{
    return (int)((m[b >> 5] >> (b & 31)) & 1u);
}

static int first_ok(const BrdLexVmProg *p, uint8_t b)
{
    return mask_has(p->first, b);
}

static int is_word(uint8_t ch)
{
    return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z')
        || (ch >= '0' && ch <= '9') || ch == '_' || ch >= 0x80;
}

/* ── capture chains ───────────────────────────────────────────────────── */

static uint32_t cap_alloc(BrdLexVm *vm, uint32_t slot, uint32_t value,
                          uint32_t parent)
{
    if (vm->cap_n >= vm->cap_limit) {
        vm->cap_oom = true;
        return 0;
    }
    CapNode *n = &vm->cap_pool[vm->cap_n];
    n->slot = slot;
    n->value = value;
    n->parent = parent;
    return vm->cap_n++;
}

static uint32_t cap_get(BrdLexVm *vm, uint32_t cap, uint32_t slot,
                        uint32_t dflt)
{
    for (uint32_t c = cap; c; c = vm->cap_pool[c].parent)
        if (vm->cap_pool[c].slot == slot) return vm->cap_pool[c].value;
    return dflt;
}

static void caps_resolve(BrdLexVm *vm, uint32_t cap, const uint32_t *init,
                         uint32_t *out)
{
    uint8_t seen[BRD_LEX_VM_MAX_SLOTS];
    memset(seen, 0, sizeof(seen));
    if (init) memcpy(out, init, sizeof(uint32_t) * BRD_LEX_VM_MAX_SLOTS);
    else memset(out, 0xFF, sizeof(uint32_t) * BRD_LEX_VM_MAX_SLOTS);
    for (uint32_t c = cap; c; c = vm->cap_pool[c].parent) {
        uint32_t slot = vm->cap_pool[c].slot;
        if (slot < BRD_LEX_VM_MAX_SLOTS && !seen[slot]) {
            out[slot] = vm->cap_pool[c].value;
            seen[slot] = 1;
        }
    }
}

/* A positive lookahead records its captures in the enclosing rule, as
 * Oniguruma does; keep only the slots the sub-scan changed. */
static uint32_t caps_merge(BrdLexVm *vm, uint32_t chain, const uint32_t *got,
                           const uint32_t *base)
{
    for (uint32_t slot = 0; slot < BRD_LEX_VM_MAX_SLOTS; slot++) {
        if (got[slot] == UINT32_MAX || got[slot] == base[slot]) continue;
        uint32_t next = cap_alloc(vm, slot, got[slot], chain);
        if (!next) break;
        chain = next;
    }
    return chain;
}

/* ── backreferences ──────────────────────────────────────────────────── */

static int ext_find(const BrdLexVmStacks *st, const BrdLexVmExt *e,
                    uint32_t slot, const uint8_t **ptr, uint32_t *len)
{
    if (!st || !e) return 0;
    for (uint16_t i = 0; i < e->count; i++) {
        if (e->slots[i] != slot) continue;
        *ptr = st->atom_buf ? st->atom_buf + e->atom_off[i]
                            : (const uint8_t *)"";
        *len = e->atom_len[i];
        return 1;
    }
    return 0;
}

/* Bytes a \N refers to: capture positions inside the current line for an
 * internal ref, or the begin-capture atom carried by the context frame. */
static int backref_bytes(Mctx *c, const BrdLexVmIns *in, uint32_t cap,
                         const uint8_t **ptr, uint32_t *len)
{
    if (in->mask & 1u) return ext_find(c->st, c->ext, in->arg, ptr, len);
    uint32_t s0 = cap_get(c->vm, cap, in->arg * 2u, UINT32_MAX);
    uint32_t s1 = cap_get(c->vm, cap, in->arg * 2u + 1u, UINT32_MAX);
    if (s0 == UINT32_MAX && c->init) s0 = c->init[in->arg * 2u];
    if (s1 == UINT32_MAX && c->init) s1 = c->init[in->arg * 2u + 1u];
    if (s0 == UINT32_MAX || s1 == UINT32_MAX || s1 < s0) return 0;
    if (s0 < (uint32_t)c->line_start || s1 > (uint32_t)c->line_limit)
        return 0;
    *ptr = c->s + s0;
    *len = s1 - s0;
    return 1;
}

/* ── lookbehind ───────────────────────────────────────────────────────── */

static int lb_simple_ok(const Mctx *c, const BrdLexVmIns *in, int pos)
{
    const BrdLexVmGrammar *g = c->g;
    int width = in->mask;
    int start = pos - width;
    int ok = 0;
    if (in->arg & 2) {
        if (pos == c->line_start) ok = 1;
    }
    if (!ok && width > 0 && start >= c->line_start) {
        uint32_t ids[3] = {
            (in->a >> 20) & 0x3FFu,
            (in->a >> 10) & 0x3FFu,
            in->a & 0x3FFu,
        };
        ok = 1;
        for (int i = 0; i < width; i++) {
            if (!mask_has(mask_at(g, ids[i]), c->s[start + i])) {
                ok = 0;
                break;
            }
        }
    }
    if (in->arg & 4) {
        if (start != c->line_start) ok = 0;
    }
    if (in->arg & 1) ok = !ok;
    return ok;
}

static int lb_set_check(const Mctx *c, uint32_t set_id, int neg, int pos,
                        int cacheable)
{
    BrdLexVm *vm = c->vm;
    const BrdLexVmGrammar *g = c->g;
    uint32_t h = ((set_id * 2654435761u) ^ ((uint32_t)pos * 2246822519u)
                  ^ (neg ? 0x9E3779B9u : 0)) & (LB_CACHE_SIZE - 1);
    if (cacheable) {
        LbCacheEnt *ce = &vm->lb_cache[h];
        if (ce->used && ce->epoch == vm->lb_epoch && ce->set == set_id
            && ce->pos == pos && ce->neg == (uint8_t)neg)
            return ce->val;
    }
    const BrdLexVmLbSet *set = &g->lbsets[set_id];
    const BrdLexVmLbAlt *alts = &g->lbalts[set->alt_first];
    uint16_t ac = set->alt_count;
    uint32_t count = ac & 0x7FFFu;
    int found = 0;
    if (!(ac & 0x8000u) && pos > c->line_start && pos <= c->line_limit) {
        if (!mask_has(mask_at(g, set->tail_mask), c->s[pos - 1])) {
            if (cacheable) {
                vm->lb_cache[h] = (LbCacheEnt){
                    .set = set_id, .epoch = vm->lb_epoch, .pos = pos,
                    .neg = (uint8_t)neg, .val = (uint8_t)neg, .used = 1,
                };
            }
            return neg;
        }
    }
    for (uint32_t ai = 0; ai < count && !found; ai++) {
        const BrdLexVmLbAlt *a = &alts[ai];
        int start = pos - a->width;
        if (start < c->line_start) continue;
        if (a->anchor != 0xFF && start + a->anchor != c->line_start)
            continue;
        const uint16_t *mids = &g->lbmask_ids[a->mask_first];
        int ok = 1;
        for (int i = 0; i < a->width; i++) {
            if (!mask_has(mask_at(g, mids[i]), c->s[start + i])) {
                ok = 0;
                break;
            }
        }
        if (ok) found = 1;
    }
    if (neg) found = !found;
    if (cacheable) {
        vm->lb_cache[h] = (LbCacheEnt){
            .set = set_id, .epoch = vm->lb_epoch, .pos = pos,
            .neg = (uint8_t)neg, .val = (uint8_t)found, .used = 1,
        };
    }
    return found;
}

static int lb_set_ok(const Mctx *c, const BrdLexVmIns *in, int pos)
{
    return lb_set_check(c, in->mask, in->arg & 1, pos, 1);
}

/* ── trie ─────────────────────────────────────────────────────────────── */

static int trie_tail_ok(const Mctx *c, const BrdLexVmTrieProg *tp, int j)
{
    int ok = 0;
    if ((tp->flags & TP_TAIL_EOL) && j == c->line_end) ok = 1;
    if (!ok && tp->tail_mask != UINT32_MAX && j < c->line_limit
        && mask_has(mask_at(c->g, tp->tail_mask), c->s[j]))
        ok = 1;
    if (tp->flags & TP_TAIL_NEG) ok = !ok;
    return ok;
}

static int trie_tail_wordb(const Mctx *c, int j)
{
    int prev = j > c->line_start ? is_word(c->s[j - 1]) : 0;
    int cur = j < c->line_limit ? is_word(c->s[j]) : 0;
    return prev != cur;
}

static int trie_lookup(const Mctx *c, const BrdLexVmTrie *t,
                       const BrdLexVmTrieProg *tp, int start, int *out_len)
{
    const BrdLexVmGrammar *g = c->g;
    uint32_t node = t->node_first + t->root;
    uint32_t best_id = UINT32_MAX;
    int best_len = -1;
    int j = start;
    int icase = (tp->flags & TP_ICASE) != 0;
    while (j < c->line_limit) {
        uint8_t ch = c->s[j];
        if (icase && ch >= 'A' && ch <= 'Z') ch = (uint8_t)(ch + 32);
        const BrdLexVmTrieNode *nd = trie_node_at(g, node);
        uint32_t child = UINT32_MAX;
        for (uint32_t e = 0; e < nd->edge_count; e++) {
            const BrdLexVmTrieEdge *ed = trie_edge_at(g, nd->edge_first + e);
            if (ed->byte == ch) {
                child = ed->child;
                break;
            }
        }
        if (child == UINT32_MAX) break;
        node = child;
        j++;
        uint16_t wid = trie_node_at(g, node)->word_id;
        if (!wid) continue;
        if (tp->flags & TP_TAIL_WB) {
            if (!trie_tail_wordb(c, j)) continue;
        } else if (!trie_tail_ok(c, tp, j)) {
            continue;
        }
        if ((uint32_t)(wid - 1) < best_id) {
            best_id = wid - 1;
            best_len = trie_word_at(g, t->word_first + wid - 1)->len;
        }
    }
    *out_len = best_len;
    return best_len >= 0;
}

static int match_trie_rule(Mctx *c, uint32_t tp_id, int pos)
{
    const BrdLexVmGrammar *g = c->g;
    if (tp_id >= g->trie_prog_count) return -1;
    const BrdLexVmTrieProg *tp = trie_prog_at(g, tp_id);
    if (tp->lbset != UINT32_MAX
        && !lb_set_check(c, tp->lbset, (tp->flags & TP_LB_NEG) != 0, pos, 1))
        return -1;
    const BrdLexVmTrie *t = trie_at(g, tp->trie);
    int len = 0;
    if ((tp->flags & TP_OPT_BS) && pos < c->line_limit && c->s[pos] == '\\') {
        if (trie_lookup(c, t, tp, pos + 1, &len))
            return pos + 1 + len;
    }
    if ((tp->flags & TP_LEAD_WB) && pos > c->line_start
        && is_word(c->s[pos - 1]))
        return -1;
    if (trie_lookup(c, t, tp, pos, &len)) return pos + len;
    return -1;
}

/* ── asserts ──────────────────────────────────────────────────────────── */

static int assert_ok(const Mctx *c, int kind, int pos, int match_start)
{
    switch (kind) {
    case BRD_LEX_VM_AS_BOL:
        return pos == c->line_start;
    case BRD_LEX_VM_AS_TEXT_START:
        return c->doc_start && pos == c->line_start;
    case BRD_LEX_VM_AS_EOL:
        return pos == c->line_end;
    case BRD_LEX_VM_AS_TEXT_END:
        return c->doc_end && pos == c->line_limit;
    case BRD_LEX_VM_AS_GSTART:
        return pos == match_start;
    default:
        break;
    }
    if (kind == BRD_LEX_VM_AS_WORDB || kind == BRD_LEX_VM_AS_NWORDB) {
        int prev = pos > c->line_start ? is_word(c->s[pos - 1]) : 0;
        int cur = pos < c->line_limit ? is_word(c->s[pos]) : 0;
        int b = prev != cur;
        return kind == BRD_LEX_VM_AS_WORDB ? b : !b;
    }
    return 1;
}

/* A lookahead sub-program built only from CHAR instructions is a plain
 * literal/class match and can be decided without entering the matcher.
 * The possessive guard of the generator is exactly that shape and runs on
 * every byte of an indented run; a full match_prog per byte dominated the
 * scan of indent-heavy lines. Returns 1/0 for a match, -1 for any other
 * program shape. */
static int match_prog_simple(const Mctx *c, uint32_t prog_id, int pos)
{
    if (prog_id >= c->g->prog_count) return -1;
    const BrdLexVmProg *p = prog_at(c->g, prog_id);
    if (p->cap_count || p->has_backref) return -1;
    uint32_t pc = p->start;
    int n = 0;
    for (;;) {
        if (n >= 16) return -1;
        const BrdLexVmIns *in = ins_at(c->g, pc);
        if (in->op == BRD_LEX_VM_OP_MATCH) return n ? 1 : -1;
        if (in->op != BRD_LEX_VM_OP_CHAR) return -1;
        if (pos + n >= c->line_limit) return 0;
        if (!mask_has(mask_at(c->g, in->mask), c->s[pos + n])) return 0;
        pc = in->a;
        n++;
    }
}

/* ── fast path (no captures) ──────────────────────────────────────────── */

static void add_thread_fast(Mctx *c, Scratch *sc, uint32_t st, uint32_t *out,
                            int *on, int pos, int *matched, int *match_end,
                            int scan_start, int require_end)
{
    int sp = 0;
    if (sp < sc->cap) sc->tstack[sp++].pc = st;
    while (sp) {
        uint32_t pc = sc->tstack[--sp].pc;
        if (pc >= c->g->ins_count) continue;
        if (sc->visited[pc] == sc->gen) continue;
        sc->visited[pc] = sc->gen;
        const BrdLexVmIns *in = ins_at(c->g, pc);
        switch (in->op) {
        case BRD_LEX_VM_OP_CHAR:
            if (*on < sc->cap) out[(*on)++] = pc;
            break;
        case BRD_LEX_VM_OP_SPLIT:
            if (sp + 2 <= sc->cap) {
                sc->tstack[sp++].pc = in->b;
                sc->tstack[sp++].pc = in->a;
            }
            break;
        case BRD_LEX_VM_OP_JMP:
            if (sp < sc->cap) sc->tstack[sp++].pc = in->a;
            break;
        case BRD_LEX_VM_OP_SAVE:
            if (sp < sc->cap) sc->tstack[sp++].pc = in->a;
            break;
        case BRD_LEX_VM_OP_ASSERT:
            if (assert_ok(c, in->arg, pos, scan_start) && sp < sc->cap)
                sc->tstack[sp++].pc = in->a;
            break;
        case BRD_LEX_VM_OP_LOOK: {
            int ok;
            if (in->arg == 3 || in->arg == 4) {
                ok = lookbehind_ok(c, in, pos, scan_start, NULL);
                if (in->arg == 4) ok = !ok;
            } else {
                int r = match_prog_simple(c, in->a, pos);
                if (r < 0)
                    r = match_prog(c, in->a, pos, scan_start, NULL, NULL,
                                   -1) >= 0;
                ok = (in->arg == 1) ? r : !r;
            }
            if (ok && sp < sc->cap) sc->tstack[sp++].pc = in->b;
            break;
        }
        case BRD_LEX_VM_OP_LOOK_SIMPLE:
            if (lb_simple_ok(c, in, pos) && sp < sc->cap)
                sc->tstack[sp++].pc = in->b;
            break;
        case BRD_LEX_VM_OP_LOOK_SET:
            if (lb_set_ok(c, in, pos) && sp < sc->cap)
                sc->tstack[sp++].pc = in->b;
            break;
        case BRD_LEX_VM_OP_XML_EMPTY_TAG:
            break;
        case BRD_LEX_VM_OP_BACKREF:
            break;
        case BRD_LEX_VM_OP_MATCH:
            if (require_end >= 0 && pos != require_end) break;
            *matched = pos;
            *match_end = pos;
            return;
        default:
            break;
        }
    }
}

/* Scratch arrays are sized by the longest program, not by the whole
 * grammar: a closure visits each pc once, so thread lists never exceed a
 * program length while visited[] still indexes grammar-wide pcs. Levels are
 * allocated on first use. */
static Scratch *scratch_get(BrdLexVm *vm, int depth)
{
    if (depth >= MAX_SCRATCH) return NULL;
    Scratch *s = &vm->scr[depth];
    if (s->cap) return s;
    int cap = 2 * vm->max_prog + 8;
    uint32_t vcap = vm->g->ins_count + 8;
    s->visited = (uint32_t *)calloc(vcap, sizeof(uint32_t));
    s->clist = (uint32_t *)malloc(sizeof(uint32_t) * (size_t)cap);
    s->nlist = (uint32_t *)malloc(sizeof(uint32_t) * (size_t)cap);
    s->tlist = (Thread *)malloc(sizeof(Thread) * (size_t)cap);
    s->tnlist = (Thread *)malloc(sizeof(Thread) * (size_t)cap);
    s->tstack = (Thread *)malloc(sizeof(Thread) * (size_t)cap);
    if (!s->visited || !s->clist || !s->nlist || !s->tlist || !s->tnlist
        || !s->tstack) {
        free(s->visited);
        free(s->clist);
        free(s->nlist);
        free(s->tlist);
        free(s->tnlist);
        free(s->tstack);
        memset(s, 0, sizeof(*s));
        return NULL;
    }
    s->cap = cap;
    s->vcap = vcap;
    return s;
}

static int32_t match_fast(Mctx *c, const BrdLexVmProg *p, int pos,
                          int scan_start, int require_end)
{
    Scratch *sc = scratch_get(c->vm, c->depth);
    if (!sc) return -1;
    c->depth++;
    int matched = -1;
    int nc = 0;
    uint32_t *a = sc->clist, *b = sc->nlist;
    int match_end = -1;

    sc->gen++;
    if (sc->gen == 0) {
        memset(sc->visited, 0, sizeof(uint32_t) * (size_t)sc->vcap);
        sc->gen = 1;
    }
    add_thread_fast(c, sc, p->start, a, &nc, pos, &matched, &match_end,
                    scan_start, require_end);
    for (;;) {
        if (nc == 0) break;
        if (pos >= c->line_limit) break;
        uint8_t byte = c->s[pos];
        sc->gen++;
        if (sc->gen == 0) {
            memset(sc->visited, 0, sizeof(uint32_t) * (size_t)sc->vcap);
            sc->gen = 1;
        }
        int nn = 0;
        for (int i = 0; i < nc; i++) {
            /* A match found by this thread cuts every lower-priority thread;
             * threads already queued in b[] are higher priority and go on. */
            if (matched == pos + 1) break;
            const BrdLexVmIns *in = ins_at(c->g, a[i]);
            if (mask_has(mask_at(c->g, in->mask), byte))
                add_thread_fast(c, sc, in->a, b, &nn, pos + 1, &matched,
                                &match_end, scan_start, require_end);
        }
        uint32_t *tmp = a; a = b; b = tmp;
        nc = nn;
        pos++;
    }
    c->depth--;
    return matched;
}

/* ── capture path ─────────────────────────────────────────────────────── */

static void add_thread_caps(Mctx *c, Scratch *sc, uint32_t st, uint32_t cap,
                            Thread *out, int *on, int pos, int *matched,
                            uint32_t *match_cap, int scan_start,
                            int require_end)
{
    int sp = 0;
    if (sp < sc->cap) {
        sc->tstack[sp].pc = st;
        sc->tstack[sp++].cap = cap;
    }
    while (sp) {
        Thread th = sc->tstack[--sp];
        th.rpos = 0;
        uint32_t pc = th.pc;
        if (pc >= c->g->ins_count) continue;
        if (sc->visited[pc] == sc->gen) continue;
        sc->visited[pc] = sc->gen;
        const BrdLexVmIns *in = ins_at(c->g, pc);
        switch (in->op) {
        case BRD_LEX_VM_OP_CHAR:
            if (*on < sc->cap) {
                th.rpos = 0;
                out[(*on)++] = th;
            }
            break;
        case BRD_LEX_VM_OP_SPLIT:
            if (sp + 2 <= sc->cap) {
                sc->tstack[sp].pc = in->b;
                sc->tstack[sp++].cap = th.cap;
                sc->tstack[sp].pc = in->a;
                sc->tstack[sp++].cap = th.cap;
            }
            break;
        case BRD_LEX_VM_OP_JMP:
            if (sp < sc->cap) {
                sc->tstack[sp].pc = in->a;
                sc->tstack[sp++].cap = th.cap;
            }
            break;
        case BRD_LEX_VM_OP_SAVE: {
            uint32_t nc = cap_alloc(c->vm, in->arg, (uint32_t)pos, th.cap);
            if (nc && sp < sc->cap) {
                sc->tstack[sp].pc = in->a;
                sc->tstack[sp++].cap = nc;
            }
            break;
        }
        case BRD_LEX_VM_OP_ASSERT:
            if (assert_ok(c, in->arg, pos, scan_start) && sp < sc->cap) {
                sc->tstack[sp].pc = in->a;
                sc->tstack[sp++].cap = th.cap;
            }
            break;
        case BRD_LEX_VM_OP_LOOK: {
            int ok;
            if (in->arg == 3 || in->arg == 4) {
                const uint32_t *init = NULL;
                uint32_t linit[BRD_LEX_VM_MAX_SLOTS];
                if (prog_at(c->g, in->a)->has_backref) {
                    caps_resolve(c->vm, th.cap, c->init, linit);
                    init = linit;
                }
                ok = lookbehind_ok(c, in, pos, scan_start, init);
                if (in->arg == 4) ok = !ok;
            } else {
                int r = match_prog_simple(c, in->a, pos);
                if (r < 0) {
                    uint32_t linit[BRD_LEX_VM_MAX_SLOTS];
                    uint32_t lcaps[BRD_LEX_VM_MAX_SLOTS];
                    bool merge = in->arg == 1 && c->vm->prog_save
                              && c->vm->prog_save[in->a];
                    caps_resolve(c->vm, th.cap, c->init, linit);
                    r = match_prog(c, in->a, pos, c->anchor, linit,
                                   merge ? lcaps : NULL, -1) >= 0;
                    if (r && merge)
                        th.cap = caps_merge(c->vm, th.cap, lcaps, linit);
                }
                ok = (in->arg == 1) ? r : !r;
            }
            if (ok && sp < sc->cap) {
                sc->tstack[sp].pc = in->b;
                sc->tstack[sp++].cap = th.cap;
            }
            break;
        }
        case BRD_LEX_VM_OP_LOOK_SIMPLE:
            if (lb_simple_ok(c, in, pos) && sp < sc->cap) {
                sc->tstack[sp].pc = in->b;
                sc->tstack[sp++].cap = th.cap;
            }
            break;
        case BRD_LEX_VM_OP_LOOK_SET:
            if (lb_set_ok(c, in, pos) && sp < sc->cap) {
                sc->tstack[sp].pc = in->b;
                sc->tstack[sp++].cap = th.cap;
            }
            break;
        case BRD_LEX_VM_OP_XML_EMPTY_TAG: {
            uint32_t s0 = cap_get(c->vm, th.cap, in->arg * 2u, UINT32_MAX);
            uint32_t s1 = cap_get(c->vm, th.cap, in->arg * 2u + 1u,
                                  UINT32_MAX);
            if (xml_empty_ok(c, s0, s1, pos) && sp < sc->cap) {
                sc->tstack[sp].pc = in->a;
                sc->tstack[sp++].cap = th.cap;
            }
            break;
        }
        case BRD_LEX_VM_OP_BACKREF: {
            const uint8_t *ref = NULL;
            uint32_t len = 0;
            if (!backref_bytes(c, in, th.cap, &ref, &len)) break;
            if (len == 0) {
                if (sp < sc->cap) {
                    sc->tstack[sp].pc = in->a;
                    sc->tstack[sp++].cap = th.cap;
                }
            } else if (*on < sc->cap) {
                th.pc = pc;
                th.rpos = 0;
                out[(*on)++] = th;
            }
            break;
        }
        case BRD_LEX_VM_OP_MATCH:
            if (require_end >= 0 && pos != require_end) break;
            *matched = pos;
            *match_cap = th.cap;
            return;
        default:
            break;
        }
    }
}

static int32_t match_caps(Mctx *c, const BrdLexVmProg *p, int pos,
                          int scan_start, const uint32_t *init,
                          uint32_t *out, int require_end)
{
    Scratch *sc = scratch_get(c->vm, c->depth);
    if (!sc) return -1;
    c->depth++;
    const uint32_t *outer_init = c->init;
    c->init = init;
    int matched = -1;
    uint32_t match_cap = 0;
    int nc = 0;
    Thread *a = sc->tlist, *b = sc->tnlist;

    sc->gen++;
    if (sc->gen == 0) {
        memset(sc->visited, 0, sizeof(uint32_t) * (size_t)sc->vcap);
        sc->gen = 1;
    }
    add_thread_caps(c, sc, p->start, 0, a, &nc, pos, &matched, &match_cap,
                    scan_start, require_end);
    for (;;) {
        if (nc == 0) break;
        if (pos >= c->line_limit) break;
        uint8_t byte = c->s[pos];
        sc->gen++;
        if (sc->gen == 0) {
            memset(sc->visited, 0, sizeof(uint32_t) * (size_t)sc->vcap);
            sc->gen = 1;
        }
        int nn = 0;
        for (int i = 0; i < nc; i++) {
            /* Same priority cut as the fast path. */
            if (matched == pos + 1) break;
            const BrdLexVmIns *in = ins_at(c->g, a[i].pc);
            if (in->op == BRD_LEX_VM_OP_BACKREF) {
                const uint8_t *ref = NULL;
                uint32_t len = 0;
                if (!backref_bytes(c, in, a[i].cap, &ref, &len)) continue;
                if (a[i].rpos >= len || ref[a[i].rpos] != byte) continue;
                if (a[i].rpos + 1 >= len) {
                    add_thread_caps(c, sc, in->a, a[i].cap, b, &nn, pos + 1,
                                    &matched, &match_cap, scan_start,
                                    require_end);
                } else if (nn < sc->cap) {
                    Thread t = a[i];
                    t.rpos++;
                    b[nn++] = t;
                }
                continue;
            }
            if (mask_has(mask_at(c->g, in->mask), byte))
                add_thread_caps(c, sc, in->a, a[i].cap, b, &nn, pos + 1,
                                &matched, &match_cap, scan_start, require_end);
        }
        Thread *tmp = a; a = b; b = tmp;
        nc = nn;
        pos++;
    }
    c->depth--;
    c->init = outer_init;
    if (matched < 0) return -1;
    if (out) caps_resolve(c->vm, match_cap, init, out);
    return matched;
}

/* ── reverse lookbehind program ───────────────────────────────────────── */

static uint32_t rev_next_gen(Scratch *sc)
{
    sc->gen++;
    if (sc->gen == 0) {
        memset(sc->visited, 0, sizeof(uint32_t) * (size_t)sc->vcap);
        sc->gen = 1;
    }
    return sc->gen;
}

/* Build the reversed-edge CSR for one lookbehind body. Programs with
 * lookarounds, backrefs or the XML special case keep the forward matcher:
 * their acceptance depends on captures the reverse walk does not track. */
static bool rev_build(BrdLexVm *vm, uint32_t prog_id)
{
    const BrdLexVmGrammar *g = vm->g;
    const BrdLexVmProg *p = prog_at(g, prog_id);
    RevProg *rp = &vm->rev[prog_id];
    uint32_t n = p->len;
    rp->state = 2;
    if (n == 0 || p->start + n > g->ins_count
        || p->accept < p->start || p->accept >= p->start + n)
        return false;
    if (p->simple_kind == 5) return false;
    if (p->accept == p->start) {
        rp->n = n;
        rp->state = 1;
        return true;
    }
    uint32_t edges = 0;
    for (uint32_t i = 0; i < n; i++) {
        const BrdLexVmIns *in = ins_at(g, p->start + i);
        switch (in->op) {
        case BRD_LEX_VM_OP_CHAR:
        case BRD_LEX_VM_OP_JMP:
        case BRD_LEX_VM_OP_ASSERT:
        case BRD_LEX_VM_OP_SAVE:
            if (in->a < p->start || in->a >= p->start + n) return false;
            edges++;
            break;
        case BRD_LEX_VM_OP_SPLIT:
            if (in->a < p->start || in->a >= p->start + n
                || in->b < p->start || in->b >= p->start + n)
                return false;
            edges += 2;
            break;
        case BRD_LEX_VM_OP_MATCH:
            break;
        default:
            return false;
        }
    }
    uint32_t *off = (uint32_t *)calloc((size_t)n + 1, sizeof(*off));
    uint32_t *list = (uint32_t *)malloc((size_t)(edges ? edges : 1)
                                        * sizeof(*list));
    uint32_t *cur = (uint32_t *)malloc(((size_t)n + 1) * sizeof(*cur));
    if (!off || !list || !cur) {
        free(off);
        free(list);
        free(cur);
        return false;
    }
    for (uint32_t i = 0; i < n; i++) {
        const BrdLexVmIns *in = ins_at(g, p->start + i);
        if (in->op == BRD_LEX_VM_OP_MATCH) continue;
        off[in->a - p->start + 1]++;
        if (in->op == BRD_LEX_VM_OP_SPLIT)
            off[in->b - p->start + 1]++;
    }
    for (uint32_t i = 1; i <= n; i++) off[i] += off[i - 1];
    memcpy(cur, off, ((size_t)n + 1) * sizeof(*cur));
    for (uint32_t i = 0; i < n; i++) {
        const BrdLexVmIns *in = ins_at(g, p->start + i);
        if (in->op == BRD_LEX_VM_OP_MATCH) continue;
        list[cur[in->a - p->start]++] = i;
        if (in->op == BRD_LEX_VM_OP_SPLIT)
            list[cur[in->b - p->start]++] = i;
    }
    free(cur);
    rp->off = off;
    rp->list = list;
    rp->n = n;
    rp->state = 1;
    return true;
}

/* Add CHAR predecessors of `v` that accept `byte` to the next state set. */
static uint32_t rev_step_char(const BrdLexVmGrammar *g, Scratch *sc,
                              const RevProg *rp, uint32_t base, uint32_t v,
                              uint8_t byte, uint32_t gen, uint32_t *out,
                              uint32_t nn, uint32_t *sp)
{
    for (uint32_t k = rp->off[v]; k < rp->off[v + 1]; k++) {
        uint32_t u = rp->list[k];
        uint32_t gpc = base + u;
        if (sc->visited[gpc] == gen) continue;
        const BrdLexVmIns *in = ins_at(g, gpc);
        if (in->op != BRD_LEX_VM_OP_CHAR) continue;
        if (!mask_has(mask_at(g, in->mask), byte)) continue;
        sc->visited[gpc] = gen;
        if (nn < (uint32_t)sc->cap) out[nn++] = u;
        if (*sp < (uint32_t)sc->cap) sc->tstack[(*sp)++].pc = u;
    }
    return nn;
}

/* Expand zero-width predecessors of the states queued in tstack. */
static uint32_t rev_expand(const Mctx *c, Scratch *sc, const RevProg *rp,
                           uint32_t base, int cur, int scan_start,
                           uint32_t gen, uint32_t *out, uint32_t nn,
                           uint32_t *sp)
{
    const BrdLexVmGrammar *g = c->g;
    while (*sp) {
        uint32_t v = sc->tstack[--(*sp)].pc;
        for (uint32_t k = rp->off[v]; k < rp->off[v + 1]; k++) {
            uint32_t u = rp->list[k];
            uint32_t gpc = base + u;
            if (sc->visited[gpc] == gen) continue;
            const BrdLexVmIns *in = ins_at(g, gpc);
            int ok;
            switch (in->op) {
            case BRD_LEX_VM_OP_CHAR:
                continue;
            case BRD_LEX_VM_OP_SPLIT:
            case BRD_LEX_VM_OP_JMP:
            case BRD_LEX_VM_OP_SAVE:
                ok = 1;
                break;
            case BRD_LEX_VM_OP_ASSERT:
                ok = assert_ok(c, in->arg, cur, scan_start);
                break;
            default:
                ok = 0;
                break;
            }
            if (!ok) continue;
            sc->visited[gpc] = gen;
            if (nn < (uint32_t)sc->cap) out[nn++] = u;
            if (*sp < (uint32_t)sc->cap) sc->tstack[(*sp)++].pc = u;
        }
    }
    return nn;
}

/* -1 = not reversible, 0/1 = lookbehind result. Requires the caller to have
 * already applied the last-byte prefilter. */
static int rev_match(Mctx *c, uint32_t prog_id, int pos, int max_width,
                     int scan_start)
{
    BrdLexVm *vm = c->vm;
    const BrdLexVmGrammar *g = c->g;
    if (prog_id >= g->prog_count) return -1;
    if (!vm->rev) {
        vm->rev = (RevProg *)calloc((size_t)g->prog_count, sizeof(RevProg));
        if (!vm->rev) return -1;
    }
    RevProg *rp = &vm->rev[prog_id];
    if (rp->state == 0 && !rev_build(vm, prog_id)) rp->state = 2;
    if (rp->state != 1) return -1;
    const BrdLexVmProg *p = prog_at(g, prog_id);
    if (p->accept == p->start) return 1;
    Scratch *sc = scratch_get(vm, c->depth);
    if (!sc) return -1;
    c->depth++;
    uint32_t base = p->start;
    uint32_t accept = p->accept - base;
    uint32_t *set = sc->clist, *nset = sc->nlist;
    int cur = pos;
    uint32_t gen = rev_next_gen(sc);
    uint32_t sp = 0;
    sc->tstack[sp++].pc = accept;
    uint32_t ns = rev_expand(c, sc, rp, base, cur, scan_start, gen, set, 0,
                             &sp);
    int width = 0;
    bool first = true;
    for (;;) {
        if (sc->visited[base] == gen) {
            c->depth--;
            return 1;
        }
        if (width >= max_width || cur <= c->line_start) break;
        uint8_t byte = c->s[cur - 1];
        gen = rev_next_gen(sc);
        uint32_t nn = 0;
        sp = 0;
        for (uint32_t i = 0; i < ns; i++)
            nn = rev_step_char(g, sc, rp, base, set[i], byte, gen, nset, nn,
                               &sp);
        if (first) {
            nn = rev_step_char(g, sc, rp, base, accept, byte, gen, nset, nn,
                               &sp);
            first = false;
        }
        cur--;
        width++;
        nn = rev_expand(c, sc, rp, base, cur, scan_start, gen, nset, nn, &sp);
        uint32_t *tmp = set;
        set = nset;
        nset = tmp;
        ns = nn;
        if (ns == 0) break;
    }
    c->depth--;
    return 0;
}

/* ── lookbehind program / XML specializations ─────────────────────────── */

static int lookbehind_ok(Mctx *c, const BrdLexVmIns *in, int pos,
                         int scan_start, const uint32_t *init)
{
    const BrdLexVmProg *lp = prog_at(c->g, in->a);
    uint32_t lm = lp->last_mask_plus1;
    if (lm && pos > c->line_start
        && !mask_has(mask_at(c->g, lm - 1u), c->s[pos - 1]))
        return 0;
    int max_width = in->mask;
    if (max_width == (int)BRD_LEX_VM_LB_UNBOUNDED)
        max_width = pos - c->line_start;
    if (REV_ENABLED()) {
        int r = rev_match(c, in->a, pos, max_width, scan_start);
        if (r >= 0) {
            REV_NOTE_MATCH();
            return r;
        }
    }
    for (int w = 0; w <= max_width; w++) {
        int start = pos - w;
        if (start < c->line_start) break;
        if (start >= c->line_limit) continue;
        if (!first_ok(lp, c->s[start])) continue;
        int r = match_prog(c, in->a, start, scan_start, init, NULL, pos);
        if (r >= 0) return 1;
    }
    return 0;
}

static int match_xml_end(Mctx *c, const BrdLexVmProg *p, int pos,
                         const uint32_t *init)
{
    if (!init) return -1;
    if (pos + 2 > c->line_limit) return -1;
    if (c->s[pos] != '<' || c->s[pos + 1] != '/') return -1;
    uint32_t slot = p->simple_arg;
    uint32_t s0 = init[2 * slot], s1 = init[2 * slot + 1];
    if (s0 == UINT32_MAX || s1 == UINT32_MAX || s1 < s0) return -1;
    if (s0 < (uint32_t)c->line_start || s1 > (uint32_t)c->line_limit)
        return -1;
    uint32_t len = s1 - s0;
    if ((uint32_t)(c->line_limit - pos - 2) < len) return -1;
    int icase = p->simple_max & 1;
    for (uint32_t i = 0; i < len; i++) {
        uint8_t a = c->s[pos + 2 + (int)i];
        uint8_t b = c->s[s0 + i];
        if (icase) {
            if (a >= 'A' && a <= 'Z') a = (uint8_t)(a + 32);
            if (b >= 'A' && b <= 'Z') b = (uint8_t)(b + 32);
        }
        if (a != b) return -1;
    }
    int j = pos + 2 + (int)len;
    while (j < c->line_limit) {
        uint8_t ch = c->s[j];
        if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n'
            && ch != '\f' && ch != '\v')
            break;
        j++;
    }
    if (j < c->line_limit && c->s[j] == '>') return j + 1;
    return -1;
}

static int xml_empty_ok(const Mctx *c, uint32_t s0, uint32_t s1, int pos)
{
    if (s0 == UINT32_MAX || s1 == UINT32_MAX || s1 < s0) return 0;
    if (s0 < (uint32_t)c->line_start || s1 > (uint32_t)c->line_limit)
        return 0;
    int j = pos;
    if (j >= c->line_limit) return 0;
    if (c->s[j] != '>') {
        uint8_t ch = c->s[j];
        if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n'
            && ch != '\f' && ch != '\v')
            return 0;
        while (j < c->line_limit && c->s[j] != '>') j++;
        if (j >= c->line_limit) return 0;
    }
    j++;
    uint32_t len = s1 - s0;
    if ((uint32_t)(c->line_limit - j) < len + 3) return 0;
    if (c->s[j] != '<' || c->s[j + 1] != '/') return 0;
    if (memcmp(c->s + j + 2, c->s + s0, len) != 0) return 0;
    return c->s[j + 2 + len] == '>';
}

static int is_xml_name_char(uint8_t ch)
{
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z')
        || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' || ch == ':';
}

static int match_xml_no_content_begin(const Mctx *c, int pos)
{
    if (pos >= c->line_limit || c->s[pos] != '<') return -1;
    int j = pos + 1;
    while (j < c->line_limit && is_xml_name_char(c->s[j])) j++;
    if (j == pos + 1) return -1;
    if (!xml_empty_ok(c, (uint32_t)(pos + 1), (uint32_t)j, j)) return -1;
    return j;
}

static void set_cap(uint32_t *caps, uint8_t slot, uint32_t a, uint32_t b)
{
    if (slot == 0xFF) return;
    caps[2 * slot] = a;
    caps[2 * slot + 1] = b;
}

static int match_xml_no_content_begin_caps(const Mctx *c, int pos,
                                           uint32_t info_id, uint32_t *caps)
{
    if (pos >= c->line_limit || c->s[pos] != '<') return -1;
    int j = pos + 1;
    while (j < c->line_limit && is_xml_name_char(c->s[j])) j++;
    if (j == pos + 1) return -1;
    if (!xml_empty_ok(c, (uint32_t)(pos + 1), (uint32_t)j, j)) return -1;
    const BrdLexVmXmlBegin *ib = &c->g->xml_begin[info_id];
    set_cap(caps, ib->g1, (uint32_t)pos, (uint32_t)(pos + 1));
    int sep = -1;
    for (int k = pos + 1; k < j; k++)
        if (c->s[k] == ':') sep = k;
    if (sep >= 0) {
        set_cap(caps, ib->g2, (uint32_t)(pos + 1), (uint32_t)sep);
        set_cap(caps, ib->g3, (uint32_t)(sep + 1), (uint32_t)j);
    } else {
        set_cap(caps, ib->g3, (uint32_t)(pos + 1), (uint32_t)j);
    }
    set_cap(caps, ib->g4, (uint32_t)j, (uint32_t)j);
    set_cap(caps, ib->g5, (uint32_t)j, (uint32_t)j);
    return j;
}

/* ── program entry ────────────────────────────────────────────────────── */

static int32_t match_prog(Mctx *c, uint32_t prog_id, int pos, int scan_start,
                          const uint32_t *init, uint32_t *out,
                          int require_end)
{
    if (prog_id >= c->g->prog_count) return -1;
    if (c->depth == 0) c->vm->cap_n = 1;
    const BrdLexVmProg *p = prog_at(c->g, prog_id);
    if (p->simple_kind == 5) return match_xml_end(c, p, pos, init);
    if (p->has_caps || (init && p->cap_count > 0)) {
        return match_caps(c, p, pos, scan_start, init, out, require_end);
    }
    return match_fast(c, p, pos, scan_start, require_end);
}

/* ── fence family ─────────────────────────────────────────────────────── */

static int fence_gate_ok(const uint8_t *s, int len, const uint8_t *gate,
                         uint32_t gate_len)
{
    if (len < (int)gate_len) return 0;
    for (uint32_t i = 0; i < gate_len; i++) {
        uint8_t b = s[i];
        if (b >= 'A' && b <= 'Z') b = (uint8_t)(b + 32);
        if (b != gate[i]) return 0;
    }
    return 1;
}

static int32_t fence_family_try(Mctx *c, const BrdLexVmFenceFamily *fam,
                                uint32_t pos, uint32_t *caps,
                                uint16_t *out_off)
{
    const BrdLexVmGrammar *g = c->g;
    const int line_end = c->line_end;
    const int p = (int)pos;
    if (p != c->line_start && p != c->anchor) return -1;
    if (p > line_end) return -1;
    if (fam->indent_slot == 0 || fam->fence_slot == 0
        || fam->indent_slot > BRD_LEX_VM_MAX_CAPS
        || fam->fence_slot > BRD_LEX_VM_MAX_CAPS
        || fam->ws_mask >= g->mask_count
        || fam->tail_mask >= g->mask_count
        || fam->forbid_mask >= g->mask_count
        || fam->trie >= g->trie_count)
        return -1;
    const uint32_t *ws = mask_at(g, fam->ws_mask);
    int i = p;
    while (i < line_end && mask_has(ws, c->s[i])) i++;
    const int indent_end = i;
    if (i >= line_end) return -1;
    const uint8_t fb = c->s[i];
    if (fb != fam->fence_a && fb != fam->fence_b) return -1;
    int j = i + 1;
    while (j < line_end && c->s[j] == fb) j++;
    if (j - i < (int)fam->min_fence) return -1;
    const int fence_end = j;
    int k = j;
    while (k < line_end && mask_has(ws, c->s[k])) k++;
    const int alias_start = k;
    const uint32_t *forbid = mask_at(g, fam->forbid_mask);
    int last_forbid = alias_start - 1;
    for (int x = line_end - 1; x >= alias_start; x--) {
        if (mask_has(forbid, c->s[x])) {
            last_forbid = x;
            break;
        }
    }

    const BrdLexVmTrie *t = trie_at(g, fam->trie);
    uint32_t node = t->node_first + t->root;
    const uint32_t *tail = mask_at(g, fam->tail_mask);
    int best_off = 0xFFFF;
    int32_t best_end = -1;
    int q = alias_start;
    while (q < line_end) {
        uint8_t ch = c->s[q];
        if (ch >= 'A' && ch <= 'Z') ch = (uint8_t)(ch + 32);
        const BrdLexVmTrieNode *nd = trie_node_at(g, node);
        uint32_t child = UINT32_MAX;
        for (uint32_t e = 0; e < nd->edge_count; e++) {
            const BrdLexVmTrieEdge *ed = trie_edge_at(g, nd->edge_first + e);
            if (ed->byte == ch) {
                child = ed->child;
                break;
            }
        }
        if (child == UINT32_MAX) break;
        node = child;
        q++;
        uint16_t wid = trie_node_at(g, node)->word_id;
        if (!wid) continue;
        if (q != line_end && (q <= last_forbid || !mask_has(tail, c->s[q])))
            continue;
        int off = (int)trie_word_at(g, t->word_first + wid - 1)->payload;
        if (off < best_off) {
            best_off = off;
            best_end = q;
        }
    }

    int special_caps = 0;
    if (fam->special_count) {
        for (uint16_t si = 0; si < fam->special_count; si++) {
            const BrdLexVmFenceSpecial *sp =
                &g->fence_specials[fam->special_first + si];
            if (best_off != 0xFFFF && sp->rule_off >= best_off) break;
            if (sp->need_len > line_end - alias_start) continue;
            if (!fence_gate_ok(c->s + alias_start, line_end - alias_start,
                               str_ptr(g, sp->gate_off), sp->gate_len))
                continue;
            const BrdLexVmRule *mr =
                &g->rules[fam->rule_first + sp->rule_off];
            uint32_t prog = sp->rule_off == 0 ? fam->orig_prog : mr->prog;
            if (prog >= g->prog_count) continue;
            uint32_t scaps[BRD_LEX_VM_MAX_SLOTS];
            memset(scaps, 0xFF, sizeof(scaps));
            int32_t m = match_prog(c, prog, p, c->anchor, NULL, scaps, -1);
            if (m < p) continue;
            best_off = sp->rule_off;
            best_end = m;
            memcpy(caps, scaps, sizeof(scaps));
            special_caps = 1;
            break;
        }
    }

    if (best_off == 0xFFFF && fam->unknown_off != 0xFFFF
        && last_forbid < alias_start) {
        best_off = fam->unknown_off;
        best_end = alias_start;
    }
    if (best_off == 0xFFFF || best_end < p) return -1;
    if (!special_caps) {
        memset(caps, 0xFF, sizeof(uint32_t) * BRD_LEX_VM_MAX_SLOTS);
        uint32_t is = fam->indent_slot, fs = fam->fence_slot;
        caps[2 * is] = (uint32_t)p;
        caps[2 * is + 1] = (uint32_t)indent_end;
        caps[2 * fs] = (uint32_t)i;
        caps[2 * fs + 1] = (uint32_t)fence_end;
        caps[0] = (uint32_t)p;
        caps[1] = (uint32_t)best_end;
    }
    *out_off = (uint16_t)best_off;
    return best_end;
}

/* ── rule / state dispatch ────────────────────────────────────────────── */

static int32_t state_try_impl(Mctx *c, uint32_t state, uint32_t pos,
                              uint32_t *out_end, uint32_t *caps,
                              int skip_ws_run)
{
    const BrdLexVmGrammar *g = c->g;
    if (state >= g->state_count) return -1;
    if (pos >= (uint32_t)c->line_limit) return -1;
    const BrdLexVmState *st = state_at(g, state);
    uint8_t byte = c->s[pos];
    uint32_t mcaps[BRD_LEX_VM_MAX_SLOTS];
    for (uint32_t i = 0; i < st->count; i++) {
        uint32_t ri = st->first + i;
        const BrdLexVmRule *r = &g->rules[ri];
        if (skip_ws_run && (r->flags & BRD_LEX_VM_RULE_WS_RUN)
            && WS_RUN_ENABLED()) {
            WS_RUN_NOTE_SKIP();
            continue;
        }
        const BrdLexVmProg *p = prog_at(g, r->prog);
        if (p->bol && pos != (uint32_t)c->line_start) continue;
        if (p->min_len && p->min_len > (uint32_t)c->line_limit - pos)
            continue;
        if (!first_ok(p, byte)) continue;

        uint32_t sk = p->simple_kind & 0x7Fu;
        if (r->cap_map_count > 0 || r->push != BRD_LEX_VM_NO_PUSH || sk == 7)
            memset(mcaps, 0xFF, sizeof(mcaps));
        int32_t m;
        if (sk == 1) {
            uint32_t n = p->simple_len;
            m = -1;
            if ((uint64_t)pos + n <= (uint64_t)c->line_limit
                && memcmp(c->s + pos, str_ptr(g, p->simple_arg), n) == 0)
                m = (int32_t)(pos + n);
        } else if (sk == 2) {
            m = mask_has(mask_at(g, p->simple_arg), byte)
              ? (int32_t)(pos + 1) : -1;
        } else if (sk == 3) {
            uint32_t j = pos, cnt = 0;
            while (j < (uint32_t)c->line_limit) {
                uint8_t b2 = c->s[j];
                if (!mask_has(mask_at(g, p->simple_arg), b2)) break;
                j++;
                cnt++;
                if (p->simple_max && cnt >= p->simple_max) break;
            }
            m = (cnt >= p->simple_len) ? (int32_t)j : -1;
        } else if (sk == 4) {
            m = match_trie_rule(c, p->simple_arg, (int)pos);
        } else if (sk == 6) {
            m = match_xml_no_content_begin(c, (int)pos);
        } else if (sk == 7) {
            m = match_xml_no_content_begin_caps(c, (int)pos, p->simple_arg,
                                                mcaps);
        } else if (sk == BRD_LEX_VM_SIMPLE_FENCE) {
            if (p->simple_arg >= g->fence_family_count) continue;
            const BrdLexVmFenceFamily *fam = &g->fence_families[p->simple_arg];
            if (fam->rule_count == 0) continue;
            if (!FENCE_ENABLED()) {
                if (fam->orig_prog >= g->prog_count) continue;
                m = match_prog(c, fam->orig_prog, (int)pos, c->anchor,
                               NULL, mcaps, -1);
            } else {
                uint16_t off = 0;
                m = fence_family_try(c, fam, pos, mcaps, &off);
                if (m < 0) {
                    i += fam->rule_count - 1;
                    continue;
                }
                if (fam->rule_first + off >= g->rule_count) continue;
                ri = fam->rule_first + off;
                FENCE_NOTE_HIT();
            }
        } else {
            m = match_prog(c, r->prog, (int)pos, c->anchor, NULL,
                           mcaps, -1);
        }
        if (m < (int32_t)pos) continue;
        if (!p->has_caps && sk != 7) memset(mcaps, 0xFF, sizeof(mcaps));
        mcaps[0] = pos;
        mcaps[1] = (uint32_t)m;
        if (out_end) *out_end = (uint32_t)m;
        if (caps) memcpy(caps, mcaps, sizeof(mcaps));
        return (int32_t)ri;
    }
    return -1;
}

int32_t brd_lex_vm_state_try(BrdLexVm *vm, uint32_t state, const uint8_t *line,
                            uint32_t len, uint32_t pos, uint32_t scan_start,
                            uint32_t *out_end, uint32_t *caps)
{
    if (!vm || !line || pos > len) return -1;
    if (vm->lb_epoch++ == 0) vm->lb_epoch = 1;
    vm->cap_n = 1;
    vm->cap_oom = false;
    Mctx c = {
        .vm = vm, .g = vm->g, .st = NULL, .ext = NULL, .s = line,
        .line_start = 0, .line_end = (int)len, .line_limit = (int)len,
        .depth = 0, .anchor = (int)scan_start, .doc_start = 1, .doc_end = 1,
    };
    return state_try_impl(&c, state, pos, out_end, caps, 0);
}

int32_t brd_lex_vm_match(BrdLexVm *vm, uint32_t prog, const uint8_t *line,
                        uint32_t len, uint32_t pos, uint32_t scan_start,
                        int32_t require_end, uint32_t *caps)
{
    if (!vm || !line || prog >= vm->g->prog_count) return -1;
    if (pos > len || scan_start > len) return -1;
    if (vm->lb_epoch++ == 0) vm->lb_epoch = 1;
    vm->cap_n = 1;
    vm->cap_oom = false;
    Mctx c = {
        .vm = vm, .g = vm->g, .st = NULL, .ext = NULL, .s = line,
        .line_start = 0, .line_end = (int)len, .line_limit = (int)len,
        .depth = 0, .anchor = (int)scan_start, .doc_start = 1, .doc_end = 1,
    };
    return match_prog(&c, prog, (int)pos, (int)scan_start, NULL, caps,
                      require_end);
}

/* ── flat line driver ─────────────────────────────────────────────────── */

static void emit_span(const Mctx *c, BrdLexVmSpan *out, uint32_t cap,
                      uint32_t *count, bool *overflow, int start, int end,
                      int kind)
{
    if (kind == 0 || end <= start) return;
    if (start < c->line_start) start = c->line_start;
    if (end > c->line_end) end = c->line_end;
    if (end <= start) return;
    if (out && *count < cap) {
        out[*count].start = (uint32_t)start;
        out[*count].end = (uint32_t)end;
        out[*count].kind = (uint8_t)kind;
        out[*count].pad = 0;
    } else {
        if (overflow) *overflow = true;
    }
    (*count)++;
}

static void emit_map(Mctx *c, BrdLexVmSpan *out, uint32_t cap,
                     uint32_t *count, bool *overflow, uint32_t off,
                     uint32_t n, const uint32_t *caps, int match_start,
                     int match_end)
{
    for (uint32_t i = 0; i < n; i++) {
        const BrdLexVmCapMap *m = &c->g->capmaps[off + i];
        int s, e;
        if (m->flags & BRD_LEX_VM_CAPMAP_WHOLE) {
            s = match_start;
            e = match_end;
        } else {
            uint32_t cs = caps[2 * m->slot];
            uint32_t ce = caps[2 * m->slot + 1];
            if (cs == UINT32_MAX || ce == UINT32_MAX || ce <= cs) continue;
            s = (int)cs;
            e = (int)ce;
        }
        emit_span(c, out, cap, count, overflow, s, e, m->kind);
        if (m->flags & BRD_LEX_VM_CAPMAP_SUBSTATE)
            scan_capture(c, m->sub_state, s, e, out, cap, count, overflow);
    }
}

static int try_end(Mctx *c, const BrdLexVmState *s, Frame *stack, int *depth,
                   uint32_t root_state, BrdLexVmSpan *out, uint32_t cap,
                   uint32_t *count, bool *overflow, int *pos,
                   int *zero_pos)
{
    if (s->end_prog < 0) return 0;
    const BrdLexVmProg *ep = prog_at(c->g, (uint32_t)s->end_prog);
    if (ep->bol && *pos != c->line_start) return 0;
    /* The virtual position right after a row's EOL bytes has no byte of
     * its own: only zero-width ends can match there, and first_ok would
     * read one past the buffer. */
    if (*pos < c->line_limit && !first_ok(ep, c->s[*pos])) return 0;
    uint32_t ecaps[BRD_LEX_VM_MAX_SLOTS];
    memset(ecaps, 0xFF, sizeof(ecaps));
    const BrdLexVmExt *ext = NULL;
    uint32_t ext_idx = stack[*depth - 1].ext_idx;
    if (ext_idx && c->st && ext_idx <= c->st->ext_count)
        ext = &c->st->exts[ext_idx - 1];
    c->ext = ext;
    int32_t m = match_prog(c, (uint32_t)s->end_prog, *pos, c->anchor,
                           stack[*depth - 1].caps, ecaps, -1);
    c->ext = NULL;
    if (m < *pos) return 0;
    int end_kind = s->end_kind
                  ? s->end_kind : frame_base_kind(c->g, stack, *depth - 1);
    emit_span(c, out, cap, count, overflow, *pos, (int)m, end_kind);
    emit_map(c, out, cap, count, overflow, s->end_map_off,
             s->end_map_count, ecaps, *pos, (int)m);
    c->anchor = (int)stack[*depth - 1].anchor;
    (*depth)--;
    if (*depth < 1) {
        *depth = 1;
        stack[0].state = root_state;
        stack[0].ext_idx = 0;
        stack[0].anchor = UINT32_MAX;
        memset(stack[0].caps, 0xFF, sizeof(stack[0].caps));
        c->anchor = -1;
    }
    if (m != *pos) {
        *pos = (int)m;
        *zero_pos = -1;
    }
    return 1;
}


/* ── line / text drivers ──────────────────────────────────────────────── */

/* A run of space/tab is the class the generator's ws-run predicate assumes:
 * once a ws-run rule failed at one byte of such a run it cannot match at a
 * later byte of the same run (see ws_run_safe in tools/gen_lex_vm.py). */
static int is_ws_run_byte(uint8_t b)
{
    return b == ' ' || b == '\t';
}

static void scan_one_line(Mctx *c, Frame *stack, int *depth, int max_depth,
                          uint32_t root_state, BrdLexVmSpan *out,
                          uint32_t cap, uint32_t *count, bool *overflow)
{
    const BrdLexVmGrammar *g = c->g;
    c->anchor = (*depth > 0 && stack[*depth - 1].begin_eol)
              ? c->line_start : -1;
    int line_pos = c->line_start;
    for (;;) {
        const BrdLexVmState *s = state_at(g, stack[*depth - 1].state);
        if (s->while_prog < 0) break;
        uint32_t wcaps[BRD_LEX_VM_MAX_SLOTS];
        memset(wcaps, 0xFF, sizeof(wcaps));
        const BrdLexVmExt *ext = NULL;
        uint32_t ext_idx = stack[*depth - 1].ext_idx;
        if (ext_idx && c->st && ext_idx <= c->st->ext_count)
            ext = &c->st->exts[ext_idx - 1];
        c->ext = ext;
        int32_t wm = match_prog(c, (uint32_t)s->while_prog, line_pos,
                                c->anchor, stack[*depth - 1].caps, wcaps,
                                -1);
        c->ext = NULL;
        if (wm < 0) {
            c->anchor = (int)stack[*depth - 1].anchor;
            (*depth)--;
            if (*depth < 1) {
                *depth = 1;
                stack[0].state = root_state;
                stack[0].ext_idx = 0;
                stack[0].anchor = UINT32_MAX;
                memset(stack[0].caps, 0xFF, sizeof(stack[0].caps));
                c->anchor = -1;
            }
            continue;
        }
        emit_span(c, out, cap, count, overflow, c->line_start, (int)wm,
                  s->end_kind ? s->end_kind
                              : frame_base_kind(g, stack, *depth - 1));
        emit_map(c, out, cap, count, overflow, s->while_map_off,
                 s->while_map_count, wcaps, c->line_start, (int)wm);
        if (wm > line_pos) line_pos = (int)wm;
        break;
    }

    int pos = line_pos;
    int zero_pos = -1;
    int zero_count = 0;
    int ws_end = 0;
    int ws_skip = 0;
    while (pos < c->line_limit) {
        const BrdLexVmState *s = state_at(g, stack[*depth - 1].state);
        int base_kind = frame_base_kind(g, stack, *depth);
        uint8_t byte = c->s[pos];
        int handled = 0;

        if (!s->end_last) {
            handled = try_end(c, s, stack, depth, root_state, out, cap,
                              count, overflow, &pos, &zero_pos);
            if (handled) {
                ws_end = 0;
                ws_skip = 0;
                continue;
            }
        }
        if (ws_end && pos >= ws_end) {
            ws_end = 0;
            ws_skip = 0;
        }
        if (!ws_end && is_ws_run_byte(byte)) {
            ws_end = pos + 1;
            while (ws_end < c->line_limit && is_ws_run_byte(c->s[ws_end]))
                ws_end++;
        }

        uint32_t me = 0;
        uint32_t mcaps[BRD_LEX_VM_MAX_SLOTS];
        c->ext = NULL;
        int32_t ri = state_try_impl(c, stack[*depth - 1].state, (uint32_t)pos,
                                    &me, mcaps, ws_skip);
        if (ri >= 0) {
            const BrdLexVmRule *r = &g->rules[ri];
            int m = (int)me;
            if (m > pos) {
                emit_span(c, out, cap, count, overflow, pos, m,
                          r->kind ? r->kind : base_kind);
                emit_map(c, out, cap, count, overflow, r->cap_map_off,
                         r->cap_map_count, mcaps, pos, m);
            }
            if (r->push != BRD_LEX_VM_NO_PUSH) {
                ws_end = 0;
                ws_skip = 0;
                int nd = *depth + 1;
                if (nd > max_depth) {
                    nd = max_depth;
                    *depth = max_depth - 1;
                }
                uint32_t ext_idx = 0;
                if (c->st && (uint32_t)r->push < g->state_count
                    && state_at(g, r->push)->ext_mask)
                    ext_idx = ext_capture(
                        c->st, state_at(g, r->push)->ext_mask, mcaps, c->s,
                        (uint32_t)c->line_limit);
                stack[nd - 1].state = r->push;
                stack[nd - 1].ext_idx = ext_idx;
                stack[nd - 1].anchor = (uint32_t)c->anchor;
                stack[nd - 1].begin_eol = (uint8_t)(m >= c->line_limit);
                /* Only the slots the pushed state's end/while programs can
                 * reference survive: identical contexts then intern to one
                 * node instead of one per begin match. */
                uint64_t keep = state_at(g, r->push)->ext_mask;
                memcpy(stack[nd - 1].caps, mcaps,
                       sizeof(uint32_t) * BRD_LEX_VM_MAX_SLOTS);
                for (uint32_t slot = 0; slot <= BRD_LEX_VM_MAX_CAPS; slot++) {
                    if (slot < 64 && ((keep >> slot) & 1u)) continue;
                    stack[nd - 1].caps[2u * slot] = UINT32_MAX;
                    stack[nd - 1].caps[2u * slot + 1u] = UINT32_MAX;
                }
                if (keep & 1u) {
                    stack[nd - 1].caps[0] = (uint32_t)pos;
                    stack[nd - 1].caps[1] = (uint32_t)m;
                }
                *depth = nd;
                c->anchor = m;
            }
            if (m == pos) {
                /* Zero-width pushes (e.g. nested \G-anchored begins) are
                 * retried at the same position; only a long chain of them
                 * forces progress. */
                if (zero_pos != pos) {
                    zero_pos = pos;
                    zero_count = 0;
                }
                if (++zero_count > 8) {
                    pos++;
                    zero_pos = -1;
                    zero_count = 0;
                }
            } else {
                pos = m;
                zero_pos = -1;
                zero_count = 0;
            }
            handled = 1;
        }
        if (handled) continue;

        if (ws_end && pos < ws_end && !ws_skip) ws_skip = 1;

        if (s->end_last) {
            handled = try_end(c, s, stack, depth, root_state, out, cap,
                              count, overflow, &pos, &zero_pos);
            if (handled) {
                ws_end = 0;
                ws_skip = 0;
                continue;
            }
        }

        if (!mask_has(s->stopmask, byte)) {
            int j = pos;
            while (j < c->line_limit) {
                uint8_t b2 = c->s[j];
                if (mask_has(s->stopmask, b2)) break;
                j++;
            }
            if (j > pos) {
                emit_span(c, out, cap, count, overflow, pos, j, base_kind);
                pos = j;
                zero_pos = -1;
                continue;
            }
        }
        emit_span(c, out, cap, count, overflow, pos, pos + 1, base_kind);
        pos++;
        zero_pos = -1;
    }

    /* A begin/end rule may anchor its end on the newline itself
     * ((?<=\n)(?<!\\\n) in the C/C++ documentation comment): the EOL
     * bytes are inside the row, but the position where the previous byte
     * is '\n' lies one past them.  Give nullable ends that virtual
     * position; rows without EOL (capture sub-scans) have none. */
    while (c->line_limit > c->line_end && *depth > 0) {
        const BrdLexVmState *es = state_at(g, stack[*depth - 1].state);
        if (es->end_prog < 0
            || !(prog_at(g, (uint32_t)es->end_prog)->simple_kind & 0x80))
            break;
        int vpos = c->line_limit;
        if (!try_end(c, es, stack, depth, root_state, out, cap, count,
                     overflow, &vpos, &zero_pos))
            break;
    }
}

static bool vm_begin(BrdLexVm *vm, Mctx *c, Frame **stack, int *depth)
{
    const BrdLexVmGrammar *g = vm->g;
    if (g->root_state >= g->state_count) return false;
    if (vm->lb_epoch++ == 0) vm->lb_epoch = 1;
    vm->cap_n = 1;
    vm->cap_oom = false;
    *c = (Mctx){
        .vm = vm, .g = g, .st = NULL, .ext = NULL, .s = NULL,
        .line_start = 0, .line_end = 0, .line_limit = 0, .depth = 0,
        .anchor = -1,
    };
    *stack = vm->stack;
    *depth = 1;
    (*stack)[0].state = g->root_state;
    (*stack)[0].ext_idx = 0;
    (*stack)[0].anchor = UINT32_MAX;
    (*stack)[0].begin_eol = 0;
    memset((*stack)[0].caps, 0xFF, sizeof((*stack)[0].caps));
    return true;
}

/* Re-tokenize a captured span as a nested substring: the capture range
 * becomes an independent line for ^/$/\b/lookbehind, matching how
 * vscode-textmate tokenizes capture patterns. */
static void scan_capture(Mctx *c, uint32_t state, int s, int e,
                         BrdLexVmSpan *out, uint32_t cap, uint32_t *count,
                         bool *overflow)
{
    if (state >= c->g->state_count || e <= s) return;
    if (c->cap_depth >= MAX_CAPTURE_DEPTH) return;
    Frame stack[CAPTURE_STACK];
    int depth = 1;
    int saved_start = c->line_start, saved_end = c->line_end;
    int saved_limit = c->line_limit, saved_anchor = c->anchor;
    uint8_t saved_doc_start = c->doc_start, saved_doc_end = c->doc_end;
    const BrdLexVmExt *saved_ext = c->ext;

    stack[0].state = state;
    stack[0].ext_idx = 0;
    stack[0].anchor = UINT32_MAX;
    memset(stack[0].caps, 0xFF, sizeof(stack[0].caps));
    c->line_start = s;
    c->line_end = e;
    c->line_limit = e;
    c->anchor = -1;
    c->doc_start = (uint8_t)(saved_doc_start && s == 0);
    c->doc_end = 1;
    c->ext = NULL;
    c->cap_depth++;
    if (c->vm->lb_epoch++ == 0) c->vm->lb_epoch = 1;
    scan_one_line(c, stack, &depth, CAPTURE_STACK, state, out, cap, count,
                  overflow);
    c->cap_depth--;
    c->line_start = saved_start;
    c->line_end = saved_end;
    c->line_limit = saved_limit;
    c->anchor = saved_anchor;
    c->doc_start = saved_doc_start;
    c->doc_end = saved_doc_end;
    c->ext = saved_ext;
}

int brd_lex_vm_line_flat(BrdLexVm *vm, const uint8_t *line, uint32_t len,
                        BrdLexVmSpan *out, uint32_t cap, bool *overflow)
{
    if (!vm || !line || !out || cap == 0) return 0;
    if (overflow) *overflow = false;
    Mctx c;
    Frame *stack;
    int depth;
    if (!vm_begin(vm, &c, &stack, &depth)) return 0;
    if (!vm->flat_st) vm->flat_st = brd_lex_vm_stacks_new(vm->g);
    c.st = vm->flat_st;
    if (c.st) brd_lex_vm_stacks_reset(c.st);
    c.s = line;
    c.line_start = 0;
    c.line_end = (int)len;
    c.line_limit = (int)len;
    c.doc_start = 1;
    c.doc_end = 1;
    uint32_t count = 0;
    scan_one_line(&c, stack, &depth, BRD_LEX_VM_MAX_STACK, vm->g->root_state,
                  out, cap, &count, overflow);
    return (int)(count < cap ? count : cap);
}

int brd_lex_vm_text_flat(BrdLexVm *vm, const uint8_t *text, uint32_t len,
                        BrdLexVmSpan *out, uint32_t cap, bool *overflow)
{
    if (!vm || !text || !out || cap == 0 || len == 0) return 0;
    if (overflow) *overflow = false;
    Mctx c;
    Frame *stack;
    int depth;
    if (!vm_begin(vm, &c, &stack, &depth)) return 0;
    if (!vm->flat_st) vm->flat_st = brd_lex_vm_stacks_new(vm->g);
    c.st = vm->flat_st;
    if (c.st) brd_lex_vm_stacks_reset(c.st);
    c.s = text;
    uint32_t count = 0;
    uint32_t line_start = 0;
    while (line_start < len) {
        uint32_t line_end = line_start;
        while (line_end < len && text[line_end] != '\n') line_end++;
        bool has_nl = line_end < len;
        c.line_start = (int)line_start;
        c.line_end = (int)line_end;
        c.line_limit = (int)(has_nl ? line_end + 1 : line_end);
        c.doc_start = (uint8_t)(line_start == 0);
        c.doc_end = (uint8_t)(c.line_limit == (int)len);
        scan_one_line(&c, stack, &depth, BRD_LEX_VM_MAX_STACK,
                      vm->g->root_state, out, cap, &count, overflow);
        line_start = has_nl ? line_end + 1 : len;
    }
    return (int)(count < cap ? count : cap);
}

/* ── persistent context stacks ────────────────────────────────────────── */

/* Atom identity: the same label must intern to the same ext id, different
 * labels to different stacks (the id takes part in the stack hash). */
static uint32_t ext_hash_of(uint16_t count, const uint16_t *slots,
                            const uint16_t *lens, const uint8_t *s,
                            const uint32_t *offs)
{
    uint32_t h = 2166136261u;
    h = (h ^ count) * 16777619u;
    for (uint16_t i = 0; i < count; i++) {
        h = (h ^ slots[i]) * 16777619u;
        h = (h ^ lens[i]) * 16777619u;
        for (uint16_t k = 0; k < lens[i]; k++)
            h = (h ^ s[offs[i] + k]) * 16777619u;
    }
    return h ? h : 1u;
}

static uint32_t ext_hash_entry(const BrdLexVmStacks *st, const BrdLexVmExt *e)
{
    uint32_t h = 2166136261u;
    h = (h ^ e->count) * 16777619u;
    for (uint16_t i = 0; i < e->count; i++) {
        h = (h ^ e->slots[i]) * 16777619u;
        h = (h ^ e->atom_len[i]) * 16777619u;
        for (uint16_t k = 0; k < e->atom_len[i]; k++)
            h = (h ^ st->atom_buf[e->atom_off[i] + k]) * 16777619u;
    }
    return h ? h : 1u;
}

static bool ext_equal(const BrdLexVmStacks *st, const BrdLexVmExt *e,
                      uint16_t count, const uint16_t *slots,
                      const uint16_t *lens, const uint8_t *s,
                      const uint32_t *offs)
{
    if (e->count != count) return false;
    for (uint16_t i = 0; i < count; i++) {
        if (e->slots[i] != slots[i] || e->atom_len[i] != lens[i])
            return false;
        if (lens[i] && memcmp(st->atom_buf + e->atom_off[i], s + offs[i],
                              lens[i]) != 0)
            return false;
    }
    return true;
}

static bool ext_rehash(BrdLexVmStacks *st, uint32_t new_cap)
{
    uint32_t *nh = (uint32_t *)calloc(new_cap, sizeof(uint32_t));
    if (!nh) return false;
    for (uint32_t id = 1; id <= st->ext_count; id++) {
        uint32_t slot = ext_hash_entry(st, &st->exts[id - 1])
                      & (new_cap - 1);
        while (nh[slot]) slot = (slot + 1) & (new_cap - 1);
        nh[slot] = id;
    }
    free(st->ext_hash);
    st->ext_hash = nh;
    st->ext_hash_cap = new_cap;
    return true;
}

static uint32_t ext_intern(BrdLexVmStacks *st, uint16_t count,
                           const uint16_t *slots, const uint16_t *lens,
                           const uint8_t *s, const uint32_t *offs)
{
    uint32_t h = ext_hash_of(count, slots, lens, s, offs);
    uint32_t slot = h & (st->ext_hash_cap - 1);
    for (;;) {
        uint32_t id = st->ext_hash[slot];
        if (!id) break;
        if (ext_equal(st, &st->exts[id - 1], count, slots, lens, s, offs))
            return id;
        slot = (slot + 1) & (st->ext_hash_cap - 1);
    }
    if (st->ext_count >= 65534) return 0;
    if (st->ext_count == st->ext_cap) {
        uint32_t nc = st->ext_cap * 2;
        BrdLexVmExt *ne = (BrdLexVmExt *)realloc(st->exts,
                                               sizeof(BrdLexVmExt) * nc);
        if (!ne) return 0;
        st->exts = ne;
        st->ext_cap = nc;
    }
    if ((st->ext_count + 1) * 4 >= st->ext_hash_cap * 3) {
        if (!ext_rehash(st, st->ext_hash_cap * 2)) return 0;
        slot = h & (st->ext_hash_cap - 1);
        while (st->ext_hash[slot])
            slot = (slot + 1) & (st->ext_hash_cap - 1);
    }
    uint32_t total = 0;
    for (uint16_t i = 0; i < count; i++) total += lens[i];
    if (total && st->atom_len + total > st->atom_cap) {
        uint32_t nc = st->atom_cap ? st->atom_cap : 256;
        while (nc < st->atom_len + total) nc *= 2;
        uint8_t *nb = (uint8_t *)realloc(st->atom_buf, nc);
        if (!nb) return 0;
        st->atom_buf = nb;
        st->atom_cap = nc;
    }
    BrdLexVmExt *e = &st->exts[st->ext_count];
    e->count = count;
    for (uint16_t i = 0; i < count; i++) {
        e->slots[i] = slots[i];
        e->atom_len[i] = lens[i];
        e->atom_off[i] = st->atom_len;
        if (lens[i]) {
            memcpy(st->atom_buf + st->atom_len, s + offs[i], lens[i]);
            st->atom_len += lens[i];
        }
    }
    st->ext_count++;
    st->ext_hash[slot] = st->ext_count;
    return st->ext_count;
}

static uint32_t ext_capture(BrdLexVmStacks *st, uint64_t mask,
                            const uint32_t *caps, const uint8_t *s,
                            uint32_t limit)
{
    if (!st || !mask) return 0;
    uint16_t slots[EXT_SLOTS], lens[EXT_SLOTS];
    uint32_t offs[EXT_SLOTS];
    uint16_t n = 0;
    for (uint32_t slot = 0; slot < 64 && n < EXT_SLOTS; slot++) {
        if (!((mask >> slot) & 1u)) continue;
        uint32_t a = caps[2 * slot];
        uint32_t b = caps[2 * slot + 1];
        if (a == UINT32_MAX || b == UINT32_MAX || b < a) continue;
        if (a > limit || b > limit) continue;
        uint32_t len = b - a;
        if (len > EXT_ATOM_MAX) continue;
        slots[n] = (uint16_t)slot;
        lens[n] = (uint16_t)len;
        offs[n] = a;
        n++;
    }
    if (!n) return 0;
    return ext_intern(st, n, slots, lens, s, offs);
}

static uint32_t stack_hash(uint16_t parent, uint32_t state, uint32_t ext_idx,
                           uint32_t anchor, uint8_t begin_eol,
                           const uint32_t *caps)
{
    uint32_t h = 2166136261u;
    h = (h ^ parent) * 16777619u;
    h = (h ^ state) * 16777619u;
    h = (h ^ ext_idx) * 16777619u;
    h = (h ^ anchor) * 16777619u;
    h = (h ^ begin_eol) * 16777619u;
    for (int i = 0; i < BRD_LEX_VM_MAX_SLOTS; i++)
        h = (h ^ caps[i]) * 16777619u;
    return h ? h : 1u;
}

static bool stack_rehash(BrdLexVmStacks *st, uint32_t new_cap)
{
    uint32_t *nh = (uint32_t *)calloc(new_cap, sizeof(uint32_t));
    if (!nh) return false;
    for (uint32_t id = 1; id <= st->count; id++) {
        AStackNode *n = &st->nodes[id - 1];
        uint32_t slot = stack_hash(n->parent, n->state, n->ext_idx, n->anchor,
                                   (uint8_t)n->pad, n->caps)
                      & (new_cap - 1);
        while (nh[slot]) slot = (slot + 1) & (new_cap - 1);
        nh[slot] = id;
    }
    free(st->hash);
    st->hash = nh;
    st->hash_cap = new_cap;
    return true;
}

BrdLexVmStacks *brd_lex_vm_stacks_new(const BrdLexVmGrammar *g)
{
    if (!g) return NULL;
    BrdLexVmStacks *st = (BrdLexVmStacks *)calloc(1, sizeof(*st));
    if (!st) return NULL;
    st->g = g;
    st->cap = 64;
    st->hash_cap = 128;
    st->ext_cap = 32;
    st->ext_hash_cap = 64;
    st->nodes = (AStackNode *)calloc(st->cap, sizeof(AStackNode));
    st->hash = (uint32_t *)calloc(st->hash_cap, sizeof(uint32_t));
    st->exts = (BrdLexVmExt *)calloc(st->ext_cap, sizeof(BrdLexVmExt));
    st->ext_hash = (uint32_t *)calloc(st->ext_hash_cap, sizeof(uint32_t));
    if (!st->nodes || !st->hash || !st->exts || !st->ext_hash) {
        brd_lex_vm_stacks_free(st);
        return NULL;
    }
    return st;
}

void brd_lex_vm_stacks_free(BrdLexVmStacks *st)
{
    if (!st) return;
    free(st->nodes);
    free(st->hash);
    free(st->exts);
    free(st->ext_hash);
    free(st->atom_buf);
    free(st);
}

void brd_lex_vm_stacks_reset(BrdLexVmStacks *st)
{
    if (!st) return;
    st->count = 0;
    st->ext_count = 0;
    st->atom_len = 0;
    st->overflow = false;
    if (st->hash)
        memset(st->hash, 0, sizeof(uint32_t) * st->hash_cap);
    if (st->ext_hash)
        memset(st->ext_hash, 0, sizeof(uint32_t) * st->ext_hash_cap);
}

static uint32_t stack_find_or_add(BrdLexVmStacks *st, uint16_t parent,
                                  uint32_t state, uint32_t ext_idx,
                                  uint32_t anchor, uint8_t begin_eol,
                                  const uint32_t *caps)
{
    uint32_t h = stack_hash(parent, state, ext_idx, anchor, begin_eol, caps);
    uint32_t slot = h & (st->hash_cap - 1);
    for (;;) {
        uint32_t id = st->hash[slot];
        if (!id) break;
        AStackNode *n = &st->nodes[id - 1];
        if (n->parent == parent && n->state == state
            && n->ext_idx == ext_idx && n->anchor == anchor
            && (uint8_t)n->pad == begin_eol
            && memcmp(n->caps, caps, sizeof(n->caps)) == 0)
            return id;
        slot = (slot + 1) & (st->hash_cap - 1);
    }
    if (st->count >= 65534) {
        st->overflow = true;
        return 0xFFFF;
    }
    if (st->count == st->cap) {
        uint32_t nc = st->cap * 2;
        AStackNode *nn = (AStackNode *)realloc(st->nodes,
                                               sizeof(AStackNode) * nc);
        if (!nn) {
            st->overflow = true;
            return 0xFFFF;
        }
        st->nodes = nn;
        st->cap = nc;
    }
    if ((st->count + 1) * 4 >= st->hash_cap * 3) {
        if (!stack_rehash(st, st->hash_cap * 2)) {
            st->overflow = true;
            return 0xFFFF;
        }
        slot = h & (st->hash_cap - 1);
        while (st->hash[slot]) slot = (slot + 1) & (st->hash_cap - 1);
    }
    AStackNode *n = &st->nodes[st->count];
    n->state = state;
    n->ext_idx = ext_idx;
    n->anchor = anchor;
    n->parent = parent;
    n->pad = begin_eol;
    memcpy(n->caps, caps, sizeof(n->caps));
    st->count++;
    st->hash[slot] = st->count;
    return st->count;
}

uint32_t brd_lex_vm_stack_intern(BrdLexVmStacks *st, const BrdLexVmFrame *frames,
                                int depth)
{
    if (!st || !frames || depth < 1) return 0xFFFF;
    uint32_t id = 0;
    for (int i = 1; i < depth; i++) {
        id = stack_find_or_add(st, (uint16_t)id, frames[i].state,
                               frames[i].ext_idx, frames[i].anchor,
                               frames[i].begin_eol, frames[i].caps);
        if (id == 0xFFFF) return 0xFFFF;
    }
    return id;
}

int brd_lex_vm_stack_expand(BrdLexVmStacks *st, uint32_t id,
                           BrdLexVmFrame *frames, int cap)
{
    if (!st || !frames || cap < 1) return -1;
    frames[0].state = st->g->root_state;
    frames[0].ext_idx = 0;
    frames[0].anchor = UINT32_MAX;
    frames[0].begin_eol = 0;
    memset(frames[0].caps, 0xFF, sizeof(frames[0].caps));
    if (id == 0) return 1;
    if (id == 0xFFFF || id > st->count) return -1;
    uint16_t ids[MAX_STACK];
    int depth = 0;
    uint32_t cur = id;
    while (cur) {
        if (depth >= MAX_STACK || cur > st->count) return -1;
        ids[depth++] = (uint16_t)cur;
        cur = st->nodes[cur - 1].parent;
    }
    if (depth + 1 > cap) return -1;
    for (int i = depth - 1; i >= 0; i--) {
        const AStackNode *n = &st->nodes[ids[i] - 1];
        int dst = 1 + (depth - 1 - i);
        frames[dst].state = n->state;
        frames[dst].ext_idx = n->ext_idx;
        frames[dst].anchor = n->anchor;
        frames[dst].begin_eol = (uint8_t)n->pad;
        memcpy(frames[dst].caps, n->caps, sizeof(frames[dst].caps));
    }
    return depth + 1;
}

int brd_lex_vm_scan_row(BrdLexVm *vm, BrdLexVmStacks *st, uint32_t start_stack,
                       const uint8_t *text, uint32_t len, uint32_t line_end,
                       uint8_t doc_flags, BrdLexVmSpan *out, uint32_t cap,
                       bool *overflow, uint32_t *end_stack)
{
    if (!vm || !st || !text || len < line_end) return -1;
    if (st->overflow) return -1;
    int depth = brd_lex_vm_stack_expand(st, start_stack, vm->frames, MAX_STACK);
    if (depth < 0) return -1;
    if (overflow) *overflow = false;
    if (vm->lb_epoch++ == 0) vm->lb_epoch = 1;
    vm->cap_n = 1;
    vm->cap_oom = false;
    Mctx c = {
        .vm = vm, .g = vm->g, .st = st, .ext = NULL, .s = text,
        .line_start = 0, .line_end = (int)line_end,
        .line_limit = (int)len, .depth = 0, .anchor = -1,
        .doc_start = (uint8_t)((doc_flags & BRD_LEX_VM_DOC_START) != 0),
        .doc_end = (uint8_t)((doc_flags & BRD_LEX_VM_DOC_END) != 0),
    };
    uint32_t count = 0;
    scan_one_line(&c, vm->frames, &depth, BRD_LEX_VM_MAX_STACK,
                  vm->g->root_state, out, cap, &count, overflow);
    if (vm->cap_oom) return -1;
    uint32_t end = brd_lex_vm_stack_intern(st, vm->frames, depth);
    if (end == 0xFFFF) return -1;
    if (end_stack) *end_stack = end;
    return (int)(count < cap ? count : cap);
}

/* ── VM lifecycle ─────────────────────────────────────────────────────── */

BrdLexVm *brd_lex_vm_new(const BrdLexVmGrammar *g)
{
    if (!g || !g->ins) return NULL;
    BrdLexVm *vm = (BrdLexVm *)calloc(1, sizeof(*vm));
    if (!vm) return NULL;
    vm->g = g;
    for (uint32_t i = 0; i < g->prog_count; i++)
        if ((int)g->progs[i].len > vm->max_prog)
            vm->max_prog = (int)g->progs[i].len;
    vm->prog_save = (uint8_t *)calloc(g->prog_count ? g->prog_count : 1, 1);
    if (!vm->prog_save) {
        brd_lex_vm_free(vm);
        return NULL;
    }
    for (uint32_t i = 0; i < g->prog_count; i++) {
        const BrdLexVmProg *p = &g->progs[i];
        for (uint32_t j = 0; j < p->len; j++) {
            if (g->ins[p->start + j].op == BRD_LEX_VM_OP_SAVE) {
                vm->prog_save[i] = 1;
                break;
            }
        }
    }
    vm->cap_pool = (CapNode *)calloc(CAP_NODES, sizeof(CapNode));
    vm->cap_limit = CAP_NODES;
    vm->lb_cache = (LbCacheEnt *)calloc(LB_CACHE_SIZE, sizeof(LbCacheEnt));
    vm->stack = (Frame *)calloc(MAX_STACK, sizeof(Frame));
    vm->frames = (BrdLexVmFrame *)calloc(MAX_STACK, sizeof(BrdLexVmFrame));
    vm->lb_epoch = 1;
    if (!vm->cap_pool || !vm->lb_cache || !vm->stack || !vm->frames) {
        brd_lex_vm_free(vm);
        return NULL;
    }
    return vm;
}

void brd_lex_vm_free(BrdLexVm *vm)
{
    if (!vm) return;
    for (int i = 0; i < MAX_SCRATCH; i++) {
        free(vm->scr[i].visited);
        free(vm->scr[i].clist);
        free(vm->scr[i].nlist);
        free(vm->scr[i].tlist);
        free(vm->scr[i].tnlist);
        free(vm->scr[i].tstack);
    }
    free(vm->cap_pool);
    free(vm->lb_cache);
    free(vm->stack);
    free(vm->frames);
    free(vm->prog_save);
    if (vm->rev) {
        for (uint32_t i = 0; i < vm->g->prog_count; i++) {
            free(vm->rev[i].off);
            free(vm->rev[i].list);
        }
        free(vm->rev);
    }
    brd_lex_vm_stacks_free(vm->flat_st);
    free(vm);
}

#if defined(FLO_DEBUG_MODE) && FLO_DEBUG_MODE > 0
void brd_lex_vm_debug_set_cap_limit(BrdLexVm *vm, uint32_t limit)
{
    if (!vm) return;
    if (limit < 1) limit = 1;
    if (limit > CAP_NODES) limit = CAP_NODES;
    vm->cap_limit = limit;
}

bool brd_lex_vm_debug_cap_oom(const BrdLexVm *vm)
{
    return vm != NULL && vm->cap_oom;
}

void brd_lex_vm_debug_set_ws_run(bool enabled)
{
    atomic_store_explicit(&ws_run_off, !enabled, memory_order_relaxed);
    atomic_store_explicit(&ws_run_skips, 0u, memory_order_relaxed);
}

uint64_t brd_lex_vm_debug_ws_run_skips(void)
{
    return atomic_load_explicit(&ws_run_skips, memory_order_relaxed);
}

void brd_lex_vm_debug_set_rev(bool enabled)
{
    atomic_store_explicit(&rev_off, !enabled, memory_order_relaxed);
    atomic_store_explicit(&rev_matches, 0u, memory_order_relaxed);
}

uint64_t brd_lex_vm_debug_rev_matches(void)
{
    return atomic_load_explicit(&rev_matches, memory_order_relaxed);
}

void brd_lex_vm_debug_set_fence(bool enabled)
{
    atomic_store_explicit(&fence_off, !enabled, memory_order_relaxed);
    atomic_store_explicit(&fence_hits, 0u, memory_order_relaxed);
}

uint64_t brd_lex_vm_debug_fence_hits(void)
{
    return atomic_load_explicit(&fence_hits, memory_order_relaxed);
}
#endif
