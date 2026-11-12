#pragma once
#include <stdint.h>
#include "brd_lang.h"

/*
 * brd_lex_vm_tables.h — ABI for tier-A grammar tables compiled from
 * TextMate grammars by tools/gen_lex_vm.py.
 *
 * The layout mirrors lex_probe1/r6_runtime/rt.c field for field; the
 * generator owns every value, the VM (brd_lex_vm.c) only reads. Tables
 * ship as compressed blobs (brd_lex_vm_blob.h); brd_lex_vm_grammar()
 * inflates a language once and fills this descriptor over heap memory.
 */

typedef struct {
    uint8_t  op, arg;
    uint16_t mask;
    uint32_t a, b;
} BrdLexVmIns;

typedef struct {
    uint32_t start, len, accept;
    uint32_t first[8];
    uint16_t simple_len, simple_max;
    uint32_t simple_arg;
    uint8_t  simple_kind, bol, has_caps, has_backref;
    uint16_t cap_count;
    uint16_t min_len;
    uint32_t last_mask_plus1;
} BrdLexVmProg;

typedef struct {
    uint32_t prog, push;
    uint8_t  kind, flags;
    uint16_t cap_map_count;
    uint32_t cap_map_off;
} BrdLexVmRule;

#define BRD_LEX_VM_RULE_WS_RUN 0x80u

typedef struct {
    uint32_t first, count;
    int32_t  end_prog, while_prog;
    uint8_t  end_kind, base_kind, end_last, pad;
    uint32_t cap_base;
    uint32_t end_map_off;
    uint16_t end_map_count;
    uint32_t while_map_off;
    uint16_t while_map_count;
    uint64_t ext_mask;
    uint32_t fmask[8], stopmask[8];
} BrdLexVmState;

/* CapMap flags: the entry spans the whole rule/end/while match instead of
 * reading a saved capture (capture group 0); or it re-tokenizes the
 * captured span with a nested state (capture patterns). */
#define BRD_LEX_VM_CAPMAP_WHOLE 1u
#define BRD_LEX_VM_CAPMAP_SUBSTATE 2u

typedef struct {
    uint16_t slot;
    uint8_t  kind, flags;
    uint16_t sub_state;
} BrdLexVmCapMap;

typedef struct {
    uint32_t w[8];
} BrdLexVmMask;

typedef struct {
    uint32_t root, node_first, node_count, edge_first, edge_count;
    uint32_t word_first, word_count;
} BrdLexVmTrie;

typedef struct {
    uint32_t edge_first;
    uint16_t edge_count, word_id;
} BrdLexVmTrieNode;

typedef struct {
    uint16_t len, payload;
} BrdLexVmTrieWord;

typedef struct {
    uint32_t trie, lbset, tail_mask;
    uint8_t  flags, pad[3];
} BrdLexVmTrieProg;

typedef struct {
    uint8_t g1, g2, g3, g4, g5, pad[3];
} BrdLexVmXmlBegin;

/* Markdown fence family: one rule replaces a run of fence begins that
 * differ only in the language alias. `trie` holds folded literal aliases
 * (word payload = member offset); `fence_specials` holds the non-literal
 * aliases, matched by the member's original begin program. */
typedef struct {
    uint32_t rule_first, trie, special_first, orig_prog;
    uint32_t ws_mask, tail_mask, forbid_mask;
    uint16_t rule_count, special_count, unknown_off;
    uint8_t  indent_slot, fence_slot, fence_a, fence_b, min_fence, pad;
} BrdLexVmFenceFamily;

typedef struct {
    uint32_t gate_off;
    uint16_t rule_off;
    uint8_t  gate_len, need_len;
} BrdLexVmFenceSpecial;

#define BRD_LEX_VM_SIMPLE_FENCE 8u

typedef struct {
    uint8_t  byte, pad[3];
    uint32_t child;
} BrdLexVmTrieEdge;

typedef struct {
    uint32_t alt_first;
    uint16_t alt_count;
    uint16_t tail_mask;
} BrdLexVmLbSet;

typedef struct {
    uint8_t  width, anchor;
    uint16_t pad;
    uint32_t mask_first;
} BrdLexVmLbAlt;

typedef struct {
    const BrdLexVmIns      *ins;
    uint32_t               ins_count;
    const BrdLexVmProg     *progs;
    uint32_t               prog_count;
    const BrdLexVmRule     *rules;
    uint32_t               rule_count;
    const BrdLexVmState    *states;
    uint32_t               state_count;
    const BrdLexVmCapMap   *capmaps;
    uint32_t               capmap_count;
    const BrdLexVmMask     *masks;
    uint32_t               mask_count;
    const uint8_t         *str_data;
    uint32_t               str_data_len;
    const uint32_t        *str_offs;
    const uint16_t        *str_lens;
    uint32_t               str_count;
    const BrdLexVmLbSet    *lbsets;
    uint32_t               lbset_count;
    const BrdLexVmLbAlt    *lbalts;
    uint32_t               lbalt_count;
    const uint16_t        *lbmask_ids;
    uint32_t               lbmask_count;
    const BrdLexVmTrie     *tries;
    uint32_t               trie_count;
    const BrdLexVmTrieNode *trie_nodes;
    uint32_t               trie_node_count;
    const BrdLexVmTrieEdge *trie_edges;
    uint32_t               trie_edge_count;
    const BrdLexVmTrieWord *trie_words;
    uint32_t               trie_word_count;
    const BrdLexVmTrieProg *trie_progs;
    uint32_t               trie_prog_count;
    const BrdLexVmXmlBegin *xml_begin;
    uint32_t               xml_begin_count;
    const BrdLexVmFenceFamily *fence_families;
    uint32_t               fence_family_count;
    const BrdLexVmFenceSpecial *fence_specials;
    uint32_t               fence_special_count;
    uint32_t               root_state;
} BrdLexVmGrammar;

#define BRD_LEX_VM_OP_CHAR           1
#define BRD_LEX_VM_OP_SPLIT          2
#define BRD_LEX_VM_OP_JMP            3
#define BRD_LEX_VM_OP_ASSERT         4
#define BRD_LEX_VM_OP_LOOK           5
#define BRD_LEX_VM_OP_MATCH          6
#define BRD_LEX_VM_OP_SAVE           7
#define BRD_LEX_VM_OP_BACKREF        8
#define BRD_LEX_VM_OP_LOOK_SIMPLE    9
#define BRD_LEX_VM_OP_LOOK_SET      10
#define BRD_LEX_VM_OP_XML_EMPTY_TAG 11

/* OP_LOOK lookbehind max-width sentinel: bounded by the current line start. */
#define BRD_LEX_VM_LB_UNBOUNDED 0xFFFFu

#define BRD_LEX_VM_AS_BOL        1
#define BRD_LEX_VM_AS_EOL        2
#define BRD_LEX_VM_AS_WORDB      3
#define BRD_LEX_VM_AS_NWORDB     4
#define BRD_LEX_VM_AS_TEXT_START 5
#define BRD_LEX_VM_AS_TEXT_END   6
#define BRD_LEX_VM_AS_GSTART     7

#define BRD_LEX_VM_MAX_STACK 256
#define BRD_LEX_VM_MAX_CAPS   63
#define BRD_LEX_VM_MAX_SLOTS (2 * (BRD_LEX_VM_MAX_CAPS + 1))

#define BRD_LEX_VM_NO_PUSH UINT32_MAX

/* NULL for languages whose tables are not generated yet. */
const BrdLexVmGrammar *brd_lex_vm_grammar(BrdLang lang);
