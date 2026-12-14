#include "core/lex/brd_lex_vm_blob.h"
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#if defined(__STDC_NO_THREADS__) || defined(__SANITIZE_THREAD__)
/* Apple clang has no C11 <threads.h>; glibc's thrd_once/mtx_* call the
 * internal pthread symbols, which bypass the TSan interceptors and hide the
 * cache synchronization from the race detector. pthreads keep the grammar
 * cache safe and visible in both cases. */
#include <pthread.h>
typedef pthread_once_t once_flag;
#define ONCE_FLAG_INIT PTHREAD_ONCE_INIT
typedef pthread_mutex_t mtx_t;
enum { mtx_plain = 0, thrd_success = 0 };
static inline void call_once(once_flag *once, void (*fn)(void))
{
    (void)pthread_once(once, fn);
}
static inline int mtx_init(mtx_t *m, int type)
{
    (void)type;
    return pthread_mutex_init(m, NULL) == 0 ? thrd_success : -1;
}
static inline int mtx_lock(mtx_t *m)
{
    return pthread_mutex_lock(m) == 0 ? thrd_success : -1;
}
static inline int mtx_unlock(mtx_t *m)
{
    return pthread_mutex_unlock(m) == 0 ? thrd_success : -1;
}
#else
#include <threads.h>
#endif
#include "core/lex/brd_lex_inflate.h"

/* Generated blobs (tools/gen_lex_vm.py). */
extern const BrdLexVmBlob brd_lex_vm_blob_json;
extern const BrdLexVmBlob brd_lex_vm_blob_ini;
extern const BrdLexVmBlob brd_lex_vm_blob_bat;
extern const BrdLexVmBlob brd_lex_vm_blob_html;
extern const BrdLexVmBlob brd_lex_vm_blob_js;
extern const BrdLexVmBlob brd_lex_vm_blob_ts;
extern const BrdLexVmBlob brd_lex_vm_blob_cs;
extern const BrdLexVmBlob brd_lex_vm_blob_ps;
extern const BrdLexVmBlob brd_lex_vm_blob_css;
extern const BrdLexVmBlob brd_lex_vm_blob_xml;
extern const BrdLexVmBlob brd_lex_vm_blob_md;
extern const BrdLexVmBlob brd_lex_vm_blob_php;
extern const BrdLexVmBlob brd_lex_vm_blob_yaml;
extern const BrdLexVmBlob brd_lex_vm_blob_shaderlab;
extern const BrdLexVmBlob brd_lex_vm_blob_hlsl;
extern const BrdLexVmBlob brd_lex_vm_blob_haxe;
extern const BrdLexVmBlob brd_lex_vm_blob_as3;
extern const BrdLexVmBlob brd_lex_vm_blob_cpp;
extern const BrdLexVmBlob brd_lex_vm_blob_python;
extern const BrdLexVmBlob brd_lex_vm_blob_reg;
extern const BrdLexVmBlob brd_lex_vm_blob_cmake;
extern const BrdLexVmBlob brd_lex_vm_blob_sh;
extern const BrdLexVmBlob brd_lex_vm_blob_swift;
extern const BrdLexVmBlob brd_lex_vm_blob_diff;
extern const BrdLexVmBlob brd_lex_vm_blob_git_commit;
extern const BrdLexVmBlob brd_lex_vm_blob_git_rebase;
extern const BrdLexVmBlob brd_lex_vm_blob_docker;
extern const BrdLexVmBlob brd_lex_vm_blob_make;
extern const BrdLexVmBlob brd_lex_vm_blob_systemverilog;
extern const BrdLexVmBlob brd_lex_vm_blob_tcl;
extern const BrdLexVmBlob brd_lex_vm_blob_latex;

#define BLOB_MAGIC 0x31584C42u
#define BLOB_VERSION 3u
#define BLOB_FLAGS_LE 1u
#define BLOB_COUNT_FIELDS 19u
#define BLOB_ARRAY_FIELDS 20u
#define BLOB_HEADER_SIZE (16u + 4u * (BLOB_COUNT_FIELDS + BLOB_ARRAY_FIELDS))
#define BLOB_MAX_RAW (64u << 20)

enum {
    BLB_INS, BLB_PROGS, BLB_RULES, BLB_STATES, BLB_CAPMAPS, BLB_MASKS,
    BLB_STR_DATA, BLB_STR_OFFS, BLB_STR_LENS, BLB_LBSETS, BLB_LBALTS,
    BLB_LBMASK_IDS, BLB_TRIES, BLB_TRIE_NODES, BLB_TRIE_EDGES,
    BLB_TRIE_WORDS, BLB_TRIE_PROGS, BLB_XML_BEGIN, BLB_FENCE_FAMILIES,
    BLB_FENCE_SPECIALS, BLB_ARRAY_COUNT
};

enum {
    BLB_C_INS, BLB_C_PROGS, BLB_C_RULES, BLB_C_STATES, BLB_C_CAPMAPS,
    BLB_C_MASKS, BLB_C_STR_DATA_LEN, BLB_C_STR_COUNT, BLB_C_LBSETS,
    BLB_C_LBALTS, BLB_C_LBMASKS, BLB_C_TRIES, BLB_C_TRIE_NODES,
    BLB_C_TRIE_EDGES, BLB_C_TRIE_WORDS, BLB_C_TRIE_PROGS, BLB_C_XML_BEGIN,
    BLB_C_FENCE_FAMILIES, BLB_C_FENCE_SPECIALS, BLB_COUNT_COUNT
};

enum {
    PACKED_INS = 12u,
    PACKED_PROG = 64u,
    PACKED_RULE = 16u,
    PACKED_STATE = 108u,
    PACKED_CAPMAP = 6u,
    PACKED_MASK = 32u,
    PACKED_LBSET = 8u,
    PACKED_LBALT = 8u,
    PACKED_LBMASK_ID = 2u,
    PACKED_TRIE = 28u,
    PACKED_TRIE_NODE = 8u,
    PACKED_TRIE_EDGE = 8u,
    PACKED_TRIE_WORD = 4u,
    PACKED_TRIE_PROG = 16u,
    PACKED_XML_BEGIN = 8u,
    PACKED_FENCE_FAMILY = 40u,
    PACKED_FENCE_SPECIAL = 8u
};

static const BrdLexVmGrammar *g_grammar[BRD_LANG_COUNT];
static unsigned char g_state[BRD_LANG_COUNT];

/* Guards the lazy cache: the UI thread attaches a lexer while the print
 * worker scans its layout clone. The blob provider must not call back
 * into the cache (the lock is not recursive). */
static once_flag g_cache_once = ONCE_FLAG_INIT;
static mtx_t g_cache_mtx;
static bool g_cache_locked;

static void cache_init(void)
{
    g_cache_locked = mtx_init(&g_cache_mtx, mtx_plain) == thrd_success;
}

/* Returns true when the mutex is held; a mutex failure degrades to the
 * old single-threaded path instead of touching an uninitialized lock. */
static bool cache_lock(void)
{
    call_once(&g_cache_once, cache_init);
    if (!g_cache_locked) return false;
    return mtx_lock(&g_cache_mtx) == thrd_success;
}

static void cache_unlock(bool locked)
{
    if (locked) mtx_unlock(&g_cache_mtx);
}

/* The grammar struct sits at the start of its heap block. */
static void free_cache_locked(void)
{
    for (size_t i = 0; i < BRD_LANG_COUNT; i++) {
        free((void *)g_grammar[i]);
        g_grammar[i] = NULL;
    }
}

static void free_cache(void)
{
    const bool locked = cache_lock();
    free_cache_locked();
    cache_unlock(locked);
}

static void register_cleanup(void)
{
    static int registered;
    if (!registered) {
        registered = 1;
        atexit(free_cache);
    }
}

static uint16_t rd_u16(const unsigned char *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd_u32(const unsigned char *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16)
        | ((uint32_t)p[3] << 24);
}

static uint64_t rd_u64(const unsigned char *p)
{
    return (uint64_t)rd_u32(p) | ((uint64_t)rd_u32(p + 4) << 32);
}

static void unpack_ins(const unsigned char *p, BrdLexVmIns *d, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++, p += PACKED_INS, d++) {
        d->op = p[0];
        d->arg = p[1];
        d->mask = rd_u16(p + 2);
        d->a = rd_u32(p + 4);
        d->b = rd_u32(p + 8);
    }
}

static void unpack_progs(const unsigned char *p, BrdLexVmProg *d, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++, p += PACKED_PROG, d++) {
        d->start = rd_u32(p);
        d->len = rd_u32(p + 4);
        d->accept = rd_u32(p + 8);
        for (int j = 0; j < 8; j++)
            d->first[j] = rd_u32(p + 12 + 4u * (uint32_t)j);
        d->simple_len = rd_u16(p + 44);
        d->simple_max = rd_u16(p + 46);
        d->simple_arg = rd_u32(p + 48);
        d->simple_kind = p[52];
        d->bol = p[53];
        d->has_caps = p[54];
        d->has_backref = p[55];
        d->cap_count = rd_u16(p + 56);
        d->min_len = rd_u16(p + 58);
        d->last_mask_plus1 = rd_u32(p + 60);
    }
}

static void unpack_rules(const unsigned char *p, BrdLexVmRule *d, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++, p += PACKED_RULE, d++) {
        d->prog = rd_u32(p);
        d->push = rd_u32(p + 4);
        d->kind = p[8];
        d->flags = p[9];
        d->cap_map_count = rd_u16(p + 10);
        d->cap_map_off = rd_u32(p + 12);
    }
}

static void unpack_states(const unsigned char *p, BrdLexVmState *d,
                          uint32_t n)
{
    for (uint32_t i = 0; i < n; i++, p += PACKED_STATE, d++) {
        d->first = rd_u32(p);
        d->count = rd_u32(p + 4);
        d->end_prog = (int32_t)rd_u32(p + 8);
        d->while_prog = (int32_t)rd_u32(p + 12);
        d->end_kind = p[16];
        d->base_kind = p[17];
        d->end_last = p[18];
        d->cap_base = rd_u32(p + 20);
        d->end_map_off = rd_u32(p + 24);
        d->end_map_count = rd_u16(p + 28);
        d->while_map_off = rd_u32(p + 30);
        d->while_map_count = rd_u16(p + 34);
        d->ext_mask = rd_u64(p + 36);
        for (int j = 0; j < 8; j++) {
            d->fmask[j] = rd_u32(p + 44 + 4u * (uint32_t)j);
            d->stopmask[j] = rd_u32(p + 76 + 4u * (uint32_t)j);
        }
    }
}

static void unpack_capmaps(const unsigned char *p, BrdLexVmCapMap *d,
                           uint32_t n)
{
    for (uint32_t i = 0; i < n; i++, p += PACKED_CAPMAP, d++) {
        d->slot = rd_u16(p);
        d->kind = p[2];
        d->flags = p[3];
        d->sub_state = rd_u16(p + 4);
    }
}

static void unpack_masks(const unsigned char *p, BrdLexVmMask *d, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++, p += PACKED_MASK, d++) {
        for (int j = 0; j < 8; j++)
            d->w[j] = rd_u32(p + 4u * (uint32_t)j);
    }
}

static void unpack_u32s(const unsigned char *p, uint32_t *d, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++, p += 4, d++)
        *d = rd_u32(p);
}

static void unpack_u16s(const unsigned char *p, uint16_t *d, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++, p += 2, d++)
        *d = rd_u16(p);
}

static void unpack_lbsets(const unsigned char *p, BrdLexVmLbSet *d,
                          uint32_t n)
{
    for (uint32_t i = 0; i < n; i++, p += PACKED_LBSET, d++) {
        d->alt_first = rd_u32(p);
        d->alt_count = rd_u16(p + 4);
        d->tail_mask = rd_u16(p + 6);
    }
}

static void unpack_lbalts(const unsigned char *p, BrdLexVmLbAlt *d,
                          uint32_t n)
{
    for (uint32_t i = 0; i < n; i++, p += PACKED_LBALT, d++) {
        d->width = p[0];
        d->anchor = p[1];
        d->mask_first = rd_u32(p + 4);
    }
}

static void unpack_tries(const unsigned char *p, BrdLexVmTrie *d, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++, p += PACKED_TRIE, d++) {
        d->root = rd_u32(p);
        d->node_first = rd_u32(p + 4);
        d->node_count = rd_u32(p + 8);
        d->edge_first = rd_u32(p + 12);
        d->edge_count = rd_u32(p + 16);
        d->word_first = rd_u32(p + 20);
        d->word_count = rd_u32(p + 24);
    }
}

static void unpack_trie_nodes(const unsigned char *p, BrdLexVmTrieNode *d,
                              uint32_t n)
{
    for (uint32_t i = 0; i < n; i++, p += PACKED_TRIE_NODE, d++) {
        d->edge_first = rd_u32(p);
        d->edge_count = rd_u16(p + 4);
        d->word_id = rd_u16(p + 6);
    }
}

static void unpack_trie_edges(const unsigned char *p, BrdLexVmTrieEdge *d,
                              uint32_t n)
{
    for (uint32_t i = 0; i < n; i++, p += PACKED_TRIE_EDGE, d++) {
        d->byte = p[0];
        d->child = rd_u32(p + 4);
    }
}

static void unpack_trie_words(const unsigned char *p, BrdLexVmTrieWord *d,
                              uint32_t n)
{
    for (uint32_t i = 0; i < n; i++, p += PACKED_TRIE_WORD, d++) {
        d->len = rd_u16(p);
        d->payload = rd_u16(p + 2);
    }
}

static void unpack_fence_families(const unsigned char *p,
                                  BrdLexVmFenceFamily *d, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++, p += PACKED_FENCE_FAMILY, d++) {
        d->rule_first = rd_u32(p);
        d->trie = rd_u32(p + 4);
        d->special_first = rd_u32(p + 8);
        d->orig_prog = rd_u32(p + 12);
        d->ws_mask = rd_u32(p + 16);
        d->tail_mask = rd_u32(p + 20);
        d->forbid_mask = rd_u32(p + 24);
        d->rule_count = rd_u16(p + 28);
        d->special_count = rd_u16(p + 30);
        d->unknown_off = rd_u16(p + 32);
        d->indent_slot = p[34];
        d->fence_slot = p[35];
        d->fence_a = p[36];
        d->fence_b = p[37];
        d->min_fence = p[38];
    }
}

static void unpack_fence_specials(const unsigned char *p,
                                  BrdLexVmFenceSpecial *d, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++, p += PACKED_FENCE_SPECIAL, d++) {
        d->gate_off = rd_u32(p);
        d->rule_off = rd_u16(p + 4);
        d->gate_len = p[6];
        d->need_len = p[7];
    }
}

static void unpack_trie_progs(const unsigned char *p, BrdLexVmTrieProg *d,
                              uint32_t n)
{
    for (uint32_t i = 0; i < n; i++, p += PACKED_TRIE_PROG, d++) {
        d->trie = rd_u32(p);
        d->lbset = rd_u32(p + 4);
        d->tail_mask = rd_u32(p + 8);
        d->flags = p[12];
    }
}

static void unpack_xml_begin(const unsigned char *p, BrdLexVmXmlBegin *d,
                             uint32_t n)
{
    for (uint32_t i = 0; i < n; i++, p += PACKED_XML_BEGIN, d++) {
        d->g1 = p[0];
        d->g2 = p[1];
        d->g3 = p[2];
        d->g4 = p[3];
        d->g5 = p[4];
    }
}

static const BrdLexVmBlob *default_blob(BrdLang lang)
{
    switch (lang) {
    case BRD_LANG_JSON: return &brd_lex_vm_blob_json;
    case BRD_LANG_INI:  return &brd_lex_vm_blob_ini;
    case BRD_LANG_BAT:  return &brd_lex_vm_blob_bat;
    case BRD_LANG_HTML: return &brd_lex_vm_blob_html;
    case BRD_LANG_JS:   return &brd_lex_vm_blob_js;
    case BRD_LANG_TS:   return &brd_lex_vm_blob_ts;
    case BRD_LANG_CS:   return &brd_lex_vm_blob_cs;
    case BRD_LANG_PS:   return &brd_lex_vm_blob_ps;
    case BRD_LANG_CSS:  return &brd_lex_vm_blob_css;
    case BRD_LANG_XML:  return &brd_lex_vm_blob_xml;
    case BRD_LANG_MD:   return &brd_lex_vm_blob_md;
    case BRD_LANG_PHP:  return &brd_lex_vm_blob_php;
    case BRD_LANG_YAML: return &brd_lex_vm_blob_yaml;
    case BRD_LANG_SHADERLAB: return &brd_lex_vm_blob_shaderlab;
    case BRD_LANG_HLSL: return &brd_lex_vm_blob_hlsl;
    case BRD_LANG_HAXE: return &brd_lex_vm_blob_haxe;
    case BRD_LANG_AS3:  return &brd_lex_vm_blob_as3;
    case BRD_LANG_CPP:  return &brd_lex_vm_blob_cpp;
    case BRD_LANG_PYTHON: return &brd_lex_vm_blob_python;
    case BRD_LANG_REG:  return &brd_lex_vm_blob_reg;
    case BRD_LANG_CMAKE: return &brd_lex_vm_blob_cmake;
    case BRD_LANG_SH:    return &brd_lex_vm_blob_sh;
    case BRD_LANG_SWIFT: return &brd_lex_vm_blob_swift;
    case BRD_LANG_DIFF:  return &brd_lex_vm_blob_diff;
    case BRD_LANG_GIT_COMMIT: return &brd_lex_vm_blob_git_commit;
    case BRD_LANG_GIT_REBASE: return &brd_lex_vm_blob_git_rebase;
    case BRD_LANG_DOCKER: return &brd_lex_vm_blob_docker;
    case BRD_LANG_MAKE:  return &brd_lex_vm_blob_make;
    case BRD_LANG_SYSTEMVERILOG: return &brd_lex_vm_blob_systemverilog;
    case BRD_LANG_TCL:   return &brd_lex_vm_blob_tcl;
    case BRD_LANG_LATEX: return &brd_lex_vm_blob_latex;
    default:            return NULL;
    }
}

#if defined(FLO_DEBUG_MODE) && FLO_DEBUG_MODE > 0
static BrdLexVmBlobProviderFn g_provider;

void brd_lex_vm_debug_set_blob_provider(BrdLexVmBlobProviderFn fn)
{
    const bool locked = cache_lock();
    g_provider = fn;
    cache_unlock(locked);
}

void brd_lex_vm_debug_reset_cache(void)
{
    /* Debug seam: drops grammar buffers, so no caller may hold them. */
    const bool locked = cache_lock();
    free_cache_locked();
    memset(g_state, 0, sizeof(g_state));
    cache_unlock(locked);
}
#endif

static const BrdLexVmBlob *blob_for(BrdLang lang)
{
#if defined(FLO_DEBUG_MODE) && FLO_DEBUG_MODE > 0
    if (g_provider)
        return g_provider(lang);
#endif
    return default_blob(lang);
}

static const BrdLexVmGrammar *build_grammar(const BrdLexVmBlob *blob)
{
    static const size_t k_elem[BLB_ARRAY_COUNT] = {
        sizeof(BrdLexVmIns), sizeof(BrdLexVmProg), sizeof(BrdLexVmRule),
        sizeof(BrdLexVmState), sizeof(BrdLexVmCapMap), sizeof(BrdLexVmMask),
        1u, sizeof(uint32_t), sizeof(uint16_t), sizeof(BrdLexVmLbSet),
        sizeof(BrdLexVmLbAlt), sizeof(uint16_t), sizeof(BrdLexVmTrie),
        sizeof(BrdLexVmTrieNode), sizeof(BrdLexVmTrieEdge),
        sizeof(BrdLexVmTrieWord), sizeof(BrdLexVmTrieProg),
        sizeof(BrdLexVmXmlBegin), sizeof(BrdLexVmFenceFamily),
        sizeof(BrdLexVmFenceSpecial)
    };
    static const uint32_t k_packed[BLB_ARRAY_COUNT] = {
        PACKED_INS, PACKED_PROG, PACKED_RULE, PACKED_STATE, PACKED_CAPMAP,
        PACKED_MASK, 1u, 4u, 2u, PACKED_LBSET, PACKED_LBALT,
        PACKED_LBMASK_ID, PACKED_TRIE, PACKED_TRIE_NODE, PACKED_TRIE_EDGE,
        PACKED_TRIE_WORD, PACKED_TRIE_PROG, PACKED_XML_BEGIN,
        PACKED_FENCE_FAMILY, PACKED_FENCE_SPECIAL
    };
    uint32_t c[BLB_COUNT_COUNT];
    uint32_t o[BLB_ARRAY_COUNT];
    uint32_t cnt[BLB_ARRAY_COUNT];
    size_t off[BLB_ARRAY_COUNT];
    size_t total;
    unsigned char *raw = NULL;
    unsigned char *buf = NULL;
    BrdLexVmGrammar *g = NULL;
    uint32_t root;

    if (!blob || !blob->data || blob->comp_size == 0
        || blob->raw_size < BLOB_HEADER_SIZE || blob->raw_size > BLOB_MAX_RAW)
        return NULL;
    raw = (unsigned char *)malloc(blob->raw_size);
    if (!raw)
        return NULL;
    if (!brd_lex_inflate_raw(blob->data, blob->comp_size, raw,
                             blob->raw_size))
        goto done;
    if (rd_u32(raw) != BLOB_MAGIC || rd_u16(raw + 4) != BLOB_VERSION
        || rd_u16(raw + 6) != BLOB_FLAGS_LE
        || rd_u32(raw + 8) != blob->raw_size)
        goto done;
    root = rd_u32(raw + 12);
    for (size_t i = 0; i < BLOB_COUNT_FIELDS; i++)
        c[i] = rd_u32(raw + 16 + 4 * i);
    for (size_t i = 0; i < BLOB_ARRAY_FIELDS; i++)
        o[i] = rd_u32(raw + 16 + 4 * BLOB_COUNT_FIELDS + 4 * i);

    cnt[BLB_INS] = c[BLB_C_INS];
    cnt[BLB_PROGS] = c[BLB_C_PROGS];
    cnt[BLB_RULES] = c[BLB_C_RULES];
    cnt[BLB_STATES] = c[BLB_C_STATES];
    cnt[BLB_CAPMAPS] = c[BLB_C_CAPMAPS];
    cnt[BLB_MASKS] = c[BLB_C_MASKS];
    cnt[BLB_STR_DATA] = c[BLB_C_STR_DATA_LEN];
    cnt[BLB_STR_OFFS] = c[BLB_C_STR_COUNT];
    cnt[BLB_STR_LENS] = c[BLB_C_STR_COUNT];
    cnt[BLB_LBSETS] = c[BLB_C_LBSETS];
    cnt[BLB_LBALTS] = c[BLB_C_LBALTS];
    cnt[BLB_LBMASK_IDS] = c[BLB_C_LBMASKS];
    cnt[BLB_TRIES] = c[BLB_C_TRIES];
    cnt[BLB_TRIE_NODES] = c[BLB_C_TRIE_NODES];
    cnt[BLB_TRIE_EDGES] = c[BLB_C_TRIE_EDGES];
    cnt[BLB_TRIE_WORDS] = c[BLB_C_TRIE_WORDS];
    cnt[BLB_TRIE_PROGS] = c[BLB_C_TRIE_PROGS];
    cnt[BLB_XML_BEGIN] = c[BLB_C_XML_BEGIN];
    cnt[BLB_FENCE_FAMILIES] = c[BLB_C_FENCE_FAMILIES];
    cnt[BLB_FENCE_SPECIALS] = c[BLB_C_FENCE_SPECIALS];

    if (cnt[BLB_INS] == 0 || cnt[BLB_PROGS] == 0 || cnt[BLB_RULES] == 0
        || cnt[BLB_STATES] == 0 || root >= cnt[BLB_STATES])
        goto done;
    for (size_t i = 0; i < BLB_ARRAY_COUNT; i++) {
        if (cnt[i] == 0) {
            if (o[i] != 0)
                goto done;
            continue;
        }
        if (o[i] == 0 || (o[i] & 7u) != 0
            || (uint64_t)o[i] + (uint64_t)cnt[i] * k_packed[i]
                > (uint64_t)blob->raw_size)
            goto done;
        if ((uint64_t)cnt[i] * k_elem[i] > (uint64_t)BLOB_MAX_RAW)
            goto done;
    }

    total = sizeof(BrdLexVmGrammar);
    for (size_t i = 0; i < BLB_ARRAY_COUNT; i++) {
        if (!cnt[i]) {
            off[i] = 0;
            continue;
        }
        total = (total + 7u) & ~(size_t)7u;
        off[i] = total;
        total += (size_t)cnt[i] * k_elem[i];
    }
    buf = (unsigned char *)calloc(1, total);
    if (!buf)
        goto done;
    g = (BrdLexVmGrammar *)buf;
    g->root_state = root;
    if (cnt[BLB_INS]) {
        g->ins = (const BrdLexVmIns *)(buf + off[BLB_INS]);
        g->ins_count = cnt[BLB_INS];
    }
    if (cnt[BLB_PROGS]) {
        g->progs = (const BrdLexVmProg *)(buf + off[BLB_PROGS]);
        g->prog_count = cnt[BLB_PROGS];
    }
    if (cnt[BLB_RULES]) {
        g->rules = (const BrdLexVmRule *)(buf + off[BLB_RULES]);
        g->rule_count = cnt[BLB_RULES];
    }
    if (cnt[BLB_STATES]) {
        g->states = (const BrdLexVmState *)(buf + off[BLB_STATES]);
        g->state_count = cnt[BLB_STATES];
    }
    if (cnt[BLB_CAPMAPS]) {
        g->capmaps = (const BrdLexVmCapMap *)(buf + off[BLB_CAPMAPS]);
        g->capmap_count = cnt[BLB_CAPMAPS];
    }
    if (cnt[BLB_MASKS]) {
        g->masks = (const BrdLexVmMask *)(buf + off[BLB_MASKS]);
        g->mask_count = cnt[BLB_MASKS];
    }
    if (cnt[BLB_STR_OFFS]) {
        g->str_offs = (const uint32_t *)(buf + off[BLB_STR_OFFS]);
        g->str_lens = (const uint16_t *)(buf + off[BLB_STR_LENS]);
        g->str_count = cnt[BLB_STR_OFFS];
    }
    g->str_data = cnt[BLB_STR_DATA] ? buf + off[BLB_STR_DATA]
                                    : (const uint8_t *)buf;
    g->str_data_len = cnt[BLB_STR_DATA];
    if (cnt[BLB_LBSETS]) {
        g->lbsets = (const BrdLexVmLbSet *)(buf + off[BLB_LBSETS]);
        g->lbset_count = cnt[BLB_LBSETS];
    }
    if (cnt[BLB_LBALTS]) {
        g->lbalts = (const BrdLexVmLbAlt *)(buf + off[BLB_LBALTS]);
        g->lbalt_count = cnt[BLB_LBALTS];
    }
    if (cnt[BLB_LBMASK_IDS]) {
        g->lbmask_ids = (const uint16_t *)(buf + off[BLB_LBMASK_IDS]);
        g->lbmask_count = cnt[BLB_LBMASK_IDS];
    }
    if (cnt[BLB_TRIES]) {
        g->tries = (const BrdLexVmTrie *)(buf + off[BLB_TRIES]);
        g->trie_count = cnt[BLB_TRIES];
    }
    if (cnt[BLB_TRIE_NODES]) {
        g->trie_nodes = (const BrdLexVmTrieNode *)(buf + off[BLB_TRIE_NODES]);
        g->trie_node_count = cnt[BLB_TRIE_NODES];
    }
    if (cnt[BLB_TRIE_EDGES]) {
        g->trie_edges = (const BrdLexVmTrieEdge *)(buf + off[BLB_TRIE_EDGES]);
        g->trie_edge_count = cnt[BLB_TRIE_EDGES];
    }
    if (cnt[BLB_TRIE_WORDS]) {
        g->trie_words = (const BrdLexVmTrieWord *)(buf + off[BLB_TRIE_WORDS]);
        g->trie_word_count = cnt[BLB_TRIE_WORDS];
    }
    if (cnt[BLB_TRIE_PROGS]) {
        g->trie_progs = (const BrdLexVmTrieProg *)(buf + off[BLB_TRIE_PROGS]);
        g->trie_prog_count = cnt[BLB_TRIE_PROGS];
    }
    if (cnt[BLB_XML_BEGIN]) {
        g->xml_begin = (const BrdLexVmXmlBegin *)(buf + off[BLB_XML_BEGIN]);
        g->xml_begin_count = cnt[BLB_XML_BEGIN];
    }
    if (cnt[BLB_FENCE_FAMILIES]) {
        g->fence_families =
            (const BrdLexVmFenceFamily *)(buf + off[BLB_FENCE_FAMILIES]);
        g->fence_family_count = cnt[BLB_FENCE_FAMILIES];
    }
    if (cnt[BLB_FENCE_SPECIALS]) {
        g->fence_specials =
            (const BrdLexVmFenceSpecial *)(buf + off[BLB_FENCE_SPECIALS]);
        g->fence_special_count = cnt[BLB_FENCE_SPECIALS];
    }

    unpack_ins(raw + o[BLB_INS], (BrdLexVmIns *)(buf + off[BLB_INS]),
               cnt[BLB_INS]);
    unpack_progs(raw + o[BLB_PROGS], (BrdLexVmProg *)(buf + off[BLB_PROGS]),
                 cnt[BLB_PROGS]);
    unpack_rules(raw + o[BLB_RULES], (BrdLexVmRule *)(buf + off[BLB_RULES]),
                 cnt[BLB_RULES]);
    unpack_states(raw + o[BLB_STATES],
                  (BrdLexVmState *)(buf + off[BLB_STATES]),
                  cnt[BLB_STATES]);
    if (cnt[BLB_CAPMAPS])
        unpack_capmaps(raw + o[BLB_CAPMAPS],
                       (BrdLexVmCapMap *)(buf + off[BLB_CAPMAPS]),
                       cnt[BLB_CAPMAPS]);
    if (cnt[BLB_MASKS])
        unpack_masks(raw + o[BLB_MASKS],
                     (BrdLexVmMask *)(buf + off[BLB_MASKS]),
                     cnt[BLB_MASKS]);
    if (cnt[BLB_STR_DATA])
        memcpy(buf + off[BLB_STR_DATA], raw + o[BLB_STR_DATA],
               cnt[BLB_STR_DATA]);
    if (cnt[BLB_STR_OFFS]) {
        unpack_u32s(raw + o[BLB_STR_OFFS],
                    (uint32_t *)(buf + off[BLB_STR_OFFS]),
                    cnt[BLB_STR_OFFS]);
        unpack_u16s(raw + o[BLB_STR_LENS],
                    (uint16_t *)(buf + off[BLB_STR_LENS]),
                    cnt[BLB_STR_LENS]);
    }
    if (cnt[BLB_LBSETS])
        unpack_lbsets(raw + o[BLB_LBSETS],
                      (BrdLexVmLbSet *)(buf + off[BLB_LBSETS]),
                      cnt[BLB_LBSETS]);
    if (cnt[BLB_LBALTS])
        unpack_lbalts(raw + o[BLB_LBALTS],
                      (BrdLexVmLbAlt *)(buf + off[BLB_LBALTS]),
                      cnt[BLB_LBALTS]);
    if (cnt[BLB_LBMASK_IDS])
        unpack_u16s(raw + o[BLB_LBMASK_IDS],
                    (uint16_t *)(buf + off[BLB_LBMASK_IDS]),
                    cnt[BLB_LBMASK_IDS]);
    if (cnt[BLB_TRIES])
        unpack_tries(raw + o[BLB_TRIES],
                     (BrdLexVmTrie *)(buf + off[BLB_TRIES]),
                     cnt[BLB_TRIES]);
    if (cnt[BLB_TRIE_NODES])
        unpack_trie_nodes(raw + o[BLB_TRIE_NODES],
                          (BrdLexVmTrieNode *)(buf + off[BLB_TRIE_NODES]),
                          cnt[BLB_TRIE_NODES]);
    if (cnt[BLB_TRIE_EDGES])
        unpack_trie_edges(raw + o[BLB_TRIE_EDGES],
                          (BrdLexVmTrieEdge *)(buf + off[BLB_TRIE_EDGES]),
                          cnt[BLB_TRIE_EDGES]);
    if (cnt[BLB_TRIE_WORDS])
        unpack_trie_words(raw + o[BLB_TRIE_WORDS],
                          (BrdLexVmTrieWord *)(buf + off[BLB_TRIE_WORDS]),
                          cnt[BLB_TRIE_WORDS]);
    if (cnt[BLB_TRIE_PROGS])
        unpack_trie_progs(raw + o[BLB_TRIE_PROGS],
                          (BrdLexVmTrieProg *)(buf + off[BLB_TRIE_PROGS]),
                          cnt[BLB_TRIE_PROGS]);
    if (cnt[BLB_XML_BEGIN])
        unpack_xml_begin(raw + o[BLB_XML_BEGIN],
                         (BrdLexVmXmlBegin *)(buf + off[BLB_XML_BEGIN]),
                         cnt[BLB_XML_BEGIN]);
    if (cnt[BLB_FENCE_FAMILIES])
        unpack_fence_families(raw + o[BLB_FENCE_FAMILIES],
                              (BrdLexVmFenceFamily *)
                                  (buf + off[BLB_FENCE_FAMILIES]),
                              cnt[BLB_FENCE_FAMILIES]);
    if (cnt[BLB_FENCE_SPECIALS])
        unpack_fence_specials(raw + o[BLB_FENCE_SPECIALS],
                              (BrdLexVmFenceSpecial *)
                                  (buf + off[BLB_FENCE_SPECIALS]),
                              cnt[BLB_FENCE_SPECIALS]);

done:
    free(raw);
    if (!g)
        free(buf);
    return g;
}

const BrdLexVmGrammar *brd_lex_vm_grammar(BrdLang lang)
{
    const BrdLexVmGrammar *g;

    if ((unsigned)lang >= (unsigned)BRD_LANG_COUNT)
        return NULL;
    const bool locked = cache_lock();
    if (g_state[lang] == 1) {
        g = g_grammar[lang];
    } else if (g_state[lang] == 2) {
        g = NULL;
    } else {
        const BrdLexVmBlob *blob = blob_for(lang);
        g = blob ? build_grammar(blob) : NULL;
        g_grammar[lang] = g;
        g_state[lang] = g ? 1u : 2u;
        if (g)
            register_cleanup();
    }
    cache_unlock(locked);
    return g;
}
