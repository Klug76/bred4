#define _CRT_SECURE_NO_WARNINGS
/*
 * tests/test_brd_lex_a.c — tier-A VM: synthetic programs on every opcode,
 * then golden line scans against the vscode-textmate oracle fixtures.
 */

#include "utest.h"
#include "core/brd_lang.h"
#include "core/brd_lex_a.h"
#include "core/brd_lex_a_tables.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef BRED4_TEST_ASSETS_DIR
#define BRED4_TEST_ASSETS_DIR "assets"
#endif

/* ── mini grammar helpers ─────────────────────────────────────────────── */

static void mask_set(BrdLexAMask *m, unsigned lo, unsigned hi)
{
    for (unsigned c = lo; c <= hi; c++)
        m->w[c >> 5] |= 1u << (c & 31);
}

static void prog_first(BrdLexAProg *p, const BrdLexAMask *m)
{
    memcpy(p->first, m->w, sizeof(p->first));
}

static void mini(BrdLexAGrammar *g, BrdLexAIns *ins, uint32_t nins,
                 BrdLexAProg *progs, uint32_t nprogs,
                 BrdLexAMask *masks, uint32_t nmasks)
{
    memset(g, 0, sizeof(*g));
    g->ins = ins;
    g->ins_count = nins;
    g->progs = progs;
    g->prog_count = nprogs;
    g->masks = masks;
    g->mask_count = nmasks;
}

static int32_t match_all(BrdLexAVm *vm, uint32_t prog, const char *text,
                         int32_t require_end, uint32_t *caps)
{
    return brd_lex_a_match(vm, prog, (const uint8_t *)text,
                           (uint32_t)strlen(text), 0, 0, require_end, caps);
}

/* ── opcode tests ─────────────────────────────────────────────────────── */

UTEST(lex_a_vm, literal)
{
    BrdLexAMask masks[2];
    memset(masks, 0, sizeof(masks));
    mask_set(&masks[0], 'a', 'a');
    mask_set(&masks[1], 'b', 'b');
    BrdLexAIns ins[3] = {
        { BRD_LEX_A_OP_CHAR, 0, 0, 1, 0 },
        { BRD_LEX_A_OP_CHAR, 0, 1, 2, 0 },
        { BRD_LEX_A_OP_MATCH, 0, 0, 0, 0 },
    };
    BrdLexAProg progs[1];
    memset(progs, 0, sizeof(progs));
    progs[0].start = 0;
    progs[0].len = 3;
    progs[0].accept = 2;
    prog_first(&progs[0], &masks[0]);
    BrdLexAGrammar g;
    mini(&g, ins, 3, progs, 1, masks, 2);
    BrdLexAVm *vm = brd_lex_a_vm_new(&g);
    ASSERT_TRUE(vm != NULL);
    ASSERT_EQ(2, match_all(vm, 0, "ab", -1, NULL));
    ASSERT_EQ(-1, match_all(vm, 0, "ax", -1, NULL));
    ASSERT_EQ(-1, match_all(vm, 0, "a", -1, NULL));
    brd_lex_a_vm_free(vm);
}

UTEST(lex_a_vm, char_class)
{
    BrdLexAMask masks[1];
    memset(masks, 0, sizeof(masks));
    mask_set(&masks[0], 'a', 'z');
    BrdLexAIns ins[2] = {
        { BRD_LEX_A_OP_CHAR, 0, 0, 1, 0 },
        { BRD_LEX_A_OP_MATCH, 0, 0, 0, 0 },
    };
    BrdLexAProg progs[1];
    memset(progs, 0, sizeof(progs));
    progs[0].start = 0;
    progs[0].len = 2;
    progs[0].accept = 1;
    prog_first(&progs[0], &masks[0]);
    BrdLexAGrammar g;
    mini(&g, ins, 2, progs, 1, masks, 1);
    BrdLexAVm *vm = brd_lex_a_vm_new(&g);
    ASSERT_TRUE(vm != NULL);
    ASSERT_EQ(1, match_all(vm, 0, "q", -1, NULL));
    ASSERT_EQ(-1, match_all(vm, 0, "Q", -1, NULL));
    brd_lex_a_vm_free(vm);
}

UTEST(lex_a_vm, split_alternative)
{
    BrdLexAMask masks[2];
    memset(masks, 0, sizeof(masks));
    mask_set(&masks[0], 'a', 'a');
    mask_set(&masks[1], 'b', 'b');
    BrdLexAIns ins[5] = {
        { BRD_LEX_A_OP_SPLIT, 0, 0, 1, 3 },
        { BRD_LEX_A_OP_CHAR, 0, 0, 2, 0 },
        { BRD_LEX_A_OP_JMP, 0, 0, 4, 0 },
        { BRD_LEX_A_OP_CHAR, 0, 1, 4, 0 },
        { BRD_LEX_A_OP_MATCH, 0, 0, 0, 0 },
    };
    BrdLexAProg progs[1];
    memset(progs, 0, sizeof(progs));
    progs[0].start = 0;
    progs[0].len = 5;
    progs[0].accept = 4;
    memset(progs[0].first, 0xFF, sizeof(progs[0].first));
    BrdLexAGrammar g;
    mini(&g, ins, 5, progs, 1, masks, 2);
    BrdLexAVm *vm = brd_lex_a_vm_new(&g);
    ASSERT_TRUE(vm != NULL);
    ASSERT_EQ(1, match_all(vm, 0, "a", -1, NULL));
    ASSERT_EQ(1, match_all(vm, 0, "b", -1, NULL));
    ASSERT_EQ(-1, match_all(vm, 0, "c", -1, NULL));
    brd_lex_a_vm_free(vm);
}

UTEST(lex_a_vm, asserts)
{
    BrdLexAMask masks[1];
    memset(masks, 0, sizeof(masks));
    mask_set(&masks[0], 'a', 'a');
    BrdLexAIns bol[3] = {
        { BRD_LEX_A_OP_ASSERT, BRD_LEX_A_AS_BOL, 0, 1, 0 },
        { BRD_LEX_A_OP_CHAR, 0, 0, 2, 0 },
        { BRD_LEX_A_OP_MATCH, 0, 0, 0, 0 },
    };
    BrdLexAProg progs[1];
    memset(progs, 0, sizeof(progs));
    progs[0].start = 0;
    progs[0].len = 3;
    progs[0].accept = 2;
    prog_first(&progs[0], &masks[0]);
    BrdLexAGrammar g;
    mini(&g, bol, 3, progs, 1, masks, 1);
    BrdLexAVm *vm = brd_lex_a_vm_new(&g);
    ASSERT_TRUE(vm != NULL);
    ASSERT_EQ(1, match_all(vm, 0, "a", -1, NULL));
    ASSERT_EQ(-1, brd_lex_a_match(vm, 0, (const uint8_t *)"xa", 2, 1, 1,
                                  -1, NULL));
    brd_lex_a_vm_free(vm);
}

UTEST(lex_a_vm, text_end)
{
    BrdLexAMask masks[1];
    memset(masks, 0, sizeof(masks));
    mask_set(&masks[0], 'a', 'a');
    BrdLexAIns ins[3] = {
        { BRD_LEX_A_OP_CHAR, 0, 0, 1, 0 },
        { BRD_LEX_A_OP_ASSERT, BRD_LEX_A_AS_TEXT_END, 0, 2, 0 },
        { BRD_LEX_A_OP_MATCH, 0, 0, 0, 0 },
    };
    BrdLexAProg progs[1];
    memset(progs, 0, sizeof(progs));
    progs[0].start = 0;
    progs[0].len = 3;
    progs[0].accept = 2;
    prog_first(&progs[0], &masks[0]);
    BrdLexAGrammar g;
    mini(&g, ins, 3, progs, 1, masks, 1);
    BrdLexAVm *vm = brd_lex_a_vm_new(&g);
    ASSERT_TRUE(vm != NULL);
    ASSERT_EQ(1, match_all(vm, 0, "a", -1, NULL));
    ASSERT_EQ(-1, match_all(vm, 0, "ab", -1, NULL));
    brd_lex_a_vm_free(vm);
}

UTEST(lex_a_vm, word_boundary)
{
    BrdLexAMask masks[1];
    memset(masks, 0, sizeof(masks));
    mask_set(&masks[0], 'a', 'a');
    BrdLexAIns ins[3] = {
        { BRD_LEX_A_OP_ASSERT, BRD_LEX_A_AS_WORDB, 0, 1, 0 },
        { BRD_LEX_A_OP_CHAR, 0, 0, 2, 0 },
        { BRD_LEX_A_OP_MATCH, 0, 0, 0, 0 },
    };
    BrdLexAProg progs[1];
    memset(progs, 0, sizeof(progs));
    progs[0].start = 0;
    progs[0].len = 3;
    progs[0].accept = 2;
    prog_first(&progs[0], &masks[0]);
    BrdLexAGrammar g;
    mini(&g, ins, 3, progs, 1, masks, 1);
    BrdLexAVm *vm = brd_lex_a_vm_new(&g);
    ASSERT_TRUE(vm != NULL);
    ASSERT_EQ(1, match_all(vm, 0, "a", -1, NULL));
    ASSERT_EQ(-1, brd_lex_a_match(vm, 0, (const uint8_t *)"xa", 2, 1, 1,
                                  -1, NULL));
    ASSERT_EQ(2, brd_lex_a_match(vm, 0, (const uint8_t *)"-a", 2, 1, 1,
                                 -1, NULL));
    brd_lex_a_vm_free(vm);
}

UTEST(lex_a_vm, gstart)
{
    BrdLexAMask masks[1];
    memset(masks, 0, sizeof(masks));
    mask_set(&masks[0], 'a', 'a');
    BrdLexAIns ins[3] = {
        { BRD_LEX_A_OP_ASSERT, BRD_LEX_A_AS_GSTART, 0, 1, 0 },
        { BRD_LEX_A_OP_CHAR, 0, 0, 2, 0 },
        { BRD_LEX_A_OP_MATCH, 0, 0, 0, 0 },
    };
    BrdLexAProg progs[1];
    memset(progs, 0, sizeof(progs));
    progs[0].start = 0;
    progs[0].len = 3;
    progs[0].accept = 2;
    prog_first(&progs[0], &masks[0]);
    BrdLexAGrammar g;
    mini(&g, ins, 3, progs, 1, masks, 1);
    BrdLexAVm *vm = brd_lex_a_vm_new(&g);
    ASSERT_TRUE(vm != NULL);
    ASSERT_EQ(2, brd_lex_a_match(vm, 0, (const uint8_t *)"-a", 2, 1, 1,
                                 -1, NULL));
    ASSERT_EQ(-1, brd_lex_a_match(vm, 0, (const uint8_t *)"-a", 2, 1, 0,
                                  -1, NULL));
    brd_lex_a_vm_free(vm);
}

UTEST(lex_a_vm, lookahead)
{
    BrdLexAMask masks[2];
    memset(masks, 0, sizeof(masks));
    mask_set(&masks[0], 'a', 'a');
    mask_set(&masks[1], 'b', 'b');
    BrdLexAIns ins[6] = {
        { BRD_LEX_A_OP_CHAR, 0, 0, 1, 0 },
        { BRD_LEX_A_OP_LOOK, 1, 0, 1, 2 },
        { BRD_LEX_A_OP_CHAR, 0, 1, 3, 0 },
        { BRD_LEX_A_OP_MATCH, 0, 0, 0, 0 },
        { BRD_LEX_A_OP_CHAR, 0, 1, 5, 0 },
        { BRD_LEX_A_OP_MATCH, 0, 0, 0, 0 },
    };
    BrdLexAProg progs[2];
    memset(progs, 0, sizeof(progs));
    progs[0].start = 0;
    progs[0].len = 4;
    progs[0].accept = 3;
    prog_first(&progs[0], &masks[0]);
    progs[1].start = 4;
    progs[1].len = 2;
    progs[1].accept = 5;
    prog_first(&progs[1], &masks[1]);
    BrdLexAGrammar g;
    mini(&g, ins, 6, progs, 2, masks, 2);
    BrdLexAVm *vm = brd_lex_a_vm_new(&g);
    ASSERT_TRUE(vm != NULL);
    ASSERT_EQ(2, match_all(vm, 0, "ab", -1, NULL));
    ASSERT_EQ(-1, match_all(vm, 0, "ac", -1, NULL));
    brd_lex_a_vm_free(vm);
}

UTEST(lex_a_vm, negative_lookahead)
{
    BrdLexAMask masks[3];
    memset(masks, 0, sizeof(masks));
    mask_set(&masks[0], 'a', 'a');
    mask_set(&masks[1], 'c', 'c');
    mask_set(&masks[2], 'b', 'b');
    BrdLexAIns ins[6] = {
        { BRD_LEX_A_OP_CHAR, 0, 0, 1, 0 },
        { BRD_LEX_A_OP_LOOK, 2, 0, 1, 2 },
        { BRD_LEX_A_OP_CHAR, 0, 2, 3, 0 },
        { BRD_LEX_A_OP_MATCH, 0, 0, 0, 0 },
        { BRD_LEX_A_OP_CHAR, 0, 1, 5, 0 },
        { BRD_LEX_A_OP_MATCH, 0, 0, 0, 0 },
    };
    BrdLexAProg progs[2];
    memset(progs, 0, sizeof(progs));
    progs[0].start = 0;
    progs[0].len = 4;
    progs[0].accept = 3;
    prog_first(&progs[0], &masks[2]);
    progs[1].start = 4;
    progs[1].len = 2;
    progs[1].accept = 5;
    prog_first(&progs[1], &masks[1]);
    BrdLexAGrammar g;
    mini(&g, ins, 6, progs, 2, masks, 3);
    BrdLexAVm *vm = brd_lex_a_vm_new(&g);
    ASSERT_TRUE(vm != NULL);
    ASSERT_EQ(-1, match_all(vm, 0, "ac", -1, NULL));
    ASSERT_EQ(2, match_all(vm, 0, "ab", -1, NULL));
    brd_lex_a_vm_free(vm);
}

UTEST(lex_a_vm, lookbehind_simple)
{
    BrdLexAMask masks[2];
    memset(masks, 0, sizeof(masks));
    mask_set(&masks[0], 'a', 'a');
    mask_set(&masks[1], 'b', 'b');
    BrdLexAIns ins[3] = {
        { BRD_LEX_A_OP_LOOK_SIMPLE, 0, 1, 0, 1 },
        { BRD_LEX_A_OP_CHAR, 0, 1, 2, 0 },
        { BRD_LEX_A_OP_MATCH, 0, 0, 0, 0 },
    };
    BrdLexAProg progs[1];
    memset(progs, 0, sizeof(progs));
    progs[0].start = 0;
    progs[0].len = 3;
    progs[0].accept = 2;
    prog_first(&progs[0], &masks[1]);
    BrdLexAGrammar g;
    mini(&g, ins, 3, progs, 1, masks, 2);
    BrdLexAVm *vm = brd_lex_a_vm_new(&g);
    ASSERT_TRUE(vm != NULL);
    ASSERT_EQ(2, brd_lex_a_match(vm, 0, (const uint8_t *)"ab", 2, 1, 1,
                                 -1, NULL));
    ASSERT_EQ(-1, brd_lex_a_match(vm, 0, (const uint8_t *)"cb", 2, 1, 1,
                                  -1, NULL));
    brd_lex_a_vm_free(vm);
}

UTEST(lex_a_vm, lookbehind_set)
{
    BrdLexAMask masks[2];
    memset(masks, 0, sizeof(masks));
    mask_set(&masks[0], 'a', 'a');
    mask_set(&masks[1], 'b', 'b');
    BrdLexALbSet sets[1] = {
        { .alt_first = 0, .alt_count = 2, .tail_mask = 3 },
    };
    BrdLexALbAlt alts[2] = {
        { .width = 1, .anchor = 0xFF, .mask_first = 0 },
        { .width = 2, .anchor = 0xFF, .mask_first = 1 },
    };
    uint16_t ids[3] = { 0, 1, 1 };
    BrdLexAIns ins[3] = {
        { BRD_LEX_A_OP_LOOK_SET, 0, 0, 0, 1 },
        { BRD_LEX_A_OP_CHAR, 0, 2, 2, 0 },
        { BRD_LEX_A_OP_MATCH, 0, 0, 0, 0 },
    };
    BrdLexAMask masks3[4];
    memcpy(masks3, masks, sizeof(masks));
    memset(&masks3[2], 0, sizeof(masks3[2]));
    mask_set(&masks3[2], 'c', 'c');
    memset(&masks3[3], 0, sizeof(masks3[3]));
    mask_set(&masks3[3], 'a', 'a');
    mask_set(&masks3[3], 'b', 'b');
    BrdLexAProg progs[1];
    memset(progs, 0, sizeof(progs));
    progs[0].start = 0;
    progs[0].len = 3;
    progs[0].accept = 2;
    prog_first(&progs[0], &masks3[2]);
    BrdLexAGrammar g;
    mini(&g, ins, 3, progs, 1, masks3, 4);
    g.lbsets = sets;
    g.lbset_count = 1;
    g.lbalts = alts;
    g.lbalt_count = 2;
    g.lbmask_ids = ids;
    g.lbmask_count = 3;
    BrdLexAVm *vm = brd_lex_a_vm_new(&g);
    ASSERT_TRUE(vm != NULL);
    ASSERT_EQ(2, brd_lex_a_match(vm, 0, (const uint8_t *)"ac", 2, 1, 1,
                                 -1, NULL));
    ASSERT_EQ(3, brd_lex_a_match(vm, 0, (const uint8_t *)"bbc", 3, 2, 2,
                                 -1, NULL));
    ASSERT_EQ(-1, brd_lex_a_match(vm, 0, (const uint8_t *)"xc", 2, 1, 1,
                                  -1, NULL));
    brd_lex_a_vm_free(vm);
}

UTEST(lex_a_vm, zero_length_and_require_end)
{
    BrdLexAMask masks[1];
    memset(masks, 0, sizeof(masks));
    mask_set(&masks[0], 'a', 'a');
    BrdLexAIns ins[2] = {
        { BRD_LEX_A_OP_CHAR, 0, 0, 1, 0 },
        { BRD_LEX_A_OP_MATCH, 0, 0, 0, 0 },
    };
    BrdLexAProg progs[1];
    memset(progs, 0, sizeof(progs));
    progs[0].start = 0;
    progs[0].len = 2;
    progs[0].accept = 1;
    prog_first(&progs[0], &masks[0]);
    BrdLexAGrammar g;
    mini(&g, ins, 2, progs, 1, masks, 1);
    BrdLexAVm *vm = brd_lex_a_vm_new(&g);
    ASSERT_TRUE(vm != NULL);
    ASSERT_EQ(1, match_all(vm, 0, "a", 1, NULL));
    ASSERT_EQ(-1, match_all(vm, 0, "a", 0, NULL));
    ASSERT_EQ(-1, match_all(vm, 0, "b", -1, NULL));
    brd_lex_a_vm_free(vm);
}

UTEST(lex_a_vm, captures)
{
    BrdLexAMask masks[1];
    memset(masks, 0, sizeof(masks));
    mask_set(&masks[0], 'a', 'a');
    BrdLexAIns ins[4] = {
        { BRD_LEX_A_OP_SAVE, 2, 0, 1, 0 },
        { BRD_LEX_A_OP_CHAR, 0, 0, 2, 0 },
        { BRD_LEX_A_OP_SAVE, 3, 0, 3, 0 },
        { BRD_LEX_A_OP_MATCH, 0, 0, 0, 0 },
    };
    BrdLexAProg progs[1];
    memset(progs, 0, sizeof(progs));
    progs[0].start = 0;
    progs[0].len = 4;
    progs[0].accept = 3;
    progs[0].has_caps = 1;
    progs[0].cap_count = 2;
    prog_first(&progs[0], &masks[0]);
    BrdLexAGrammar g;
    mini(&g, ins, 4, progs, 1, masks, 1);
    BrdLexAVm *vm = brd_lex_a_vm_new(&g);
    ASSERT_TRUE(vm != NULL);
    uint32_t caps[BRD_LEX_A_MAX_SLOTS];
    ASSERT_EQ(1, match_all(vm, 0, "a", -1, caps));
    ASSERT_EQ(0u, caps[2]);
    ASSERT_EQ(1u, caps[3]);
    ASSERT_EQ(UINT32_MAX, caps[4]);
    brd_lex_a_vm_free(vm);
}

UTEST(lex_a_flat, single_line)
{
    const BrdLexAGrammar *g = brd_lex_a_grammar(BRD_LANG_JSON);
    ASSERT_TRUE(g != NULL);
    BrdLexAVm *vm = brd_lex_a_vm_new(g);
    ASSERT_TRUE(vm != NULL);
    const char *line = "\"key\": 1";
    BrdLexASpan spans[128];
    bool overflow = false;
    int n = brd_lex_a_line_flat(vm, (const uint8_t *)line,
                                (uint32_t)strlen(line), spans, 128,
                                &overflow);
    ASSERT_FALSE(overflow);
    ASSERT_TRUE(n > 0);
    ASSERT_EQ(0u, spans[0].start);
    brd_lex_a_vm_free(vm);
}

UTEST(lex_a_stacks, row_keeps_context)
{
    const BrdLexAGrammar *g = brd_lex_a_grammar(BRD_LANG_JSON);
    ASSERT_TRUE(g != NULL);
    BrdLexAVm *vm = brd_lex_a_vm_new(g);
    BrdLexAStacks *st = brd_lex_a_stacks_new(g);
    ASSERT_TRUE(vm != NULL);
    ASSERT_TRUE(st != NULL);

    BrdLexAFrame frames[BRD_LEX_A_MAX_STACK];
    const char *row0 = "{\n";
    uint32_t end0 = 0;
    bool overflow = false;
    int n = brd_lex_a_scan_row(vm, st, 0, (const uint8_t *)row0, 2, 1,
                               NULL, 0, &overflow, &end0);
    ASSERT_GE(n, 0);
    ASSERT_TRUE(end0 != 0 && end0 != 0xFFFF);
    int depth = brd_lex_a_stack_expand(st, end0, frames, BRD_LEX_A_MAX_STACK);
    ASSERT_EQ(2, depth);

    const char *row1 = "  \"a\": 1\n";
    uint32_t end1 = 0;
    n = brd_lex_a_scan_row(vm, st, end0, (const uint8_t *)row1,
                           (uint32_t)strlen(row1), 9, NULL, 0, &overflow,
                           &end1);
    ASSERT_GE(n, 0);
    depth = brd_lex_a_stack_expand(st, end1, frames, BRD_LEX_A_MAX_STACK);
    ASSERT_TRUE(depth >= 2);

    const char *row2 = "}\n";
    uint32_t end2 = 0;
    n = brd_lex_a_scan_row(vm, st, end1, (const uint8_t *)row2, 2, 1,
                           NULL, 0, &overflow, &end2);
    ASSERT_GE(n, 0);
    ASSERT_EQ(0u, end2);

    brd_lex_a_stacks_free(st);
    brd_lex_a_vm_free(vm);
}

/* ── golden fixtures ──────────────────────────────────────────────────── */

typedef struct {
    long total, agree, fp, fn, both, cls_same, ohl, ehl;
} GoldStats;

static int hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static uint8_t *hex_decode(const char *s, size_t *out_len)
{
    size_t n = strlen(s);
    if (n % 2) return NULL;
    uint8_t *buf = (uint8_t *)malloc(n / 2 + 1);
    if (!buf) return NULL;
    for (size_t i = 0; i < n / 2; i++) {
        int hi = hexval((unsigned char)s[2 * i]);
        int lo = hexval((unsigned char)s[2 * i + 1]);
        if (hi < 0 || lo < 0) {
            free(buf);
            return NULL;
        }
        buf[i] = (uint8_t)((hi << 4) | lo);
    }
    *out_len = n / 2;
    return buf;
}

static uint8_t *hex_digits_decode(const char *s, size_t *out_len)
{
    size_t n = strlen(s);
    uint8_t *buf = (uint8_t *)malloc(n ? n : 1);
    if (!buf) return NULL;
    for (size_t i = 0; i < n; i++) {
        int v = hexval((unsigned char)s[i]);
        if (v < 0) {
            free(buf);
            return NULL;
        }
        buf[i] = (uint8_t)v;
    }
    *out_len = n;
    return buf;
}

typedef struct {
    uint8_t *text;
    uint32_t len;
    uint8_t *want;
} GoldLine;

static void gold_run(int *utest_result, BrdLang lang, const char *name,
                     GoldStats *st)
{
    memset(st, 0, sizeof(*st));
    const BrdLexAGrammar *g = brd_lex_a_grammar(lang);
    ASSERT_TRUE(g != NULL);
    BrdLexAVm *vm = brd_lex_a_vm_new(g);
    ASSERT_TRUE(vm != NULL);

    char path[512];
    snprintf(path, sizeof(path), "%s/lex_a/%s.gold",
             BRED4_TEST_ASSETS_DIR, name);
    FILE *f = fopen(path, "r");
    ASSERT_TRUE_MSG(f != NULL, path);

    GoldLine *lines = NULL;
    int nlines = 0, lcap = 0;
    uint64_t total_len = 0;
    static char line[1 << 20];
    while (fgets(line, sizeof(line), f)) {
        size_t ln = strlen(line);
        while (ln && (line[ln - 1] == '\n' || line[ln - 1] == '\r'))
            line[--ln] = 0;
        char *tab = strchr(line, '\t');
        ASSERT_TRUE(tab != NULL);
        *tab = 0;
        size_t tlen = 0, clen = 0;
        uint8_t *text = hex_decode(line, &tlen);
        uint8_t *want = hex_digits_decode(tab + 1, &clen);
        ASSERT_TRUE(text != NULL);
        ASSERT_TRUE(want != NULL);
        ASSERT_EQ(tlen, clen);
        if (nlines == lcap) {
            int nc = lcap ? lcap * 2 : 64;
            GoldLine *nl = (GoldLine *)realloc(lines,
                                               sizeof(*lines) * (size_t)nc);
            ASSERT_TRUE(nl != NULL);
            lines = nl;
            lcap = nc;
        }
        lines[nlines].text = text;
        lines[nlines].len = (uint32_t)tlen;
        lines[nlines].want = want;
        total_len += tlen + 1;
        nlines++;
    }
    fclose(f);
    ASSERT_TRUE(nlines > 0);

    uint8_t *doc = (uint8_t *)malloc((size_t)total_len);
    uint32_t *starts = (uint32_t *)malloc(sizeof(uint32_t) * (size_t)nlines);
    ASSERT_TRUE(doc != NULL);
    ASSERT_TRUE(starts != NULL);
    uint32_t off = 0;
    for (int i = 0; i < nlines; i++) {
        starts[i] = off;
        memcpy(doc + off, lines[i].text, lines[i].len);
        off += lines[i].len;
        doc[off++] = '\n';
    }

    enum { SPAN_CAP = 16384 };
    BrdLexASpan *spans = (BrdLexASpan *)malloc(sizeof(BrdLexASpan) * SPAN_CAP);
    ASSERT_TRUE(spans != NULL);
    bool overflow = false;
    int nspans = brd_lex_a_text_flat(vm, doc, off, spans, SPAN_CAP, &overflow);
    ASSERT_TRUE(nspans > 0);
    ASSERT_FALSE(overflow);

    uint8_t *got = (uint8_t *)calloc(off ? off : 1, 1);
    ASSERT_TRUE(got != NULL);
    for (int s = 0; s < nspans; s++) {
        if (spans[s].kind == 0 || spans[s].end <= spans[s].start) continue;
        uint32_t e = spans[s].end < off ? spans[s].end : off;
        for (uint32_t i = spans[s].start; i < e; i++)
            got[i] = spans[s].kind;
    }

    for (int ln = 0; ln < nlines; ln++) {
        const uint8_t *w = lines[ln].want;
        const uint8_t *gt = got + starts[ln];
        uint32_t n = lines[ln].len;
        int diffs = 0;
        for (uint32_t i = 0; i < n; i++) {
            int o = w[i] != 0, e = gt[i] != 0;
            st->total++;
            st->ohl += o;
            st->ehl += e;
            if (o == e) {
                st->agree++;
                if (o) {
                    st->both++;
                    if (w[i] == gt[i]) st->cls_same++;
                }
            } else if (o) {
                st->fn++;
            } else {
                st->fp++;
            }
            if ((w[i] != 0) != (gt[i] != 0)) diffs++;
        }
        if (getenv("LEX_A_GOLD_DEBUG") && diffs) {
            printf("  line %s[%d] diffs=%d text=", name, ln, diffs);
            for (uint32_t i = 0; i < n && i < 90; i++) {
                unsigned char ch = lines[ln].text[i];
                putchar(ch >= 32 && ch < 127 ? ch : '.');
            }
            printf("\n    ");
            int shown = 0;
            for (uint32_t i = 0; i < n && shown < 24; i++) {
                if ((w[i] != 0) != (gt[i] != 0)) {
                    printf("%u:w%x/g%x ", (unsigned)i, w[i], gt[i]);
                    shown++;
                }
            }
            printf("\n");
        }
    }

    for (int i = 0; i < nlines; i++) {
        free(lines[i].text);
        free(lines[i].want);
    }
    free(lines);
    free(starts);
    free(doc);
    free(spans);
    free(got);
    brd_lex_a_vm_free(vm);
}

static void gold_report(const char *name, const GoldStats *st)
{
    double agree = st->total ? 100.0 * (double)st->agree / (double)st->total
                             : 0.0;
    double cls = st->both ? 100.0 * (double)st->cls_same / (double)st->both
                          : 0.0;
    printf("golden %-10s bytes=%ld agree=%.2f%% FP=%ld FN=%ld class=%.1f%%\n",
           name, st->total, agree, st->fp, st->fn, cls);
}

static double gold_agree_pct(const GoldStats *st)
{
    return st->total ? 100.0 * (double)st->agree / (double)st->total : 0.0;
}

static double gold_class_pct(const GoldStats *st)
{
    return st->both ? 100.0 * (double)st->cls_same / (double)st->both : 0.0;
}

UTEST(lex_a_golden, json)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_JSON, "json_small", &st);
    gold_report("json", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 99.0);
    ASSERT_TRUE(gold_class_pct(&st) >= 75.0);
}

UTEST(lex_a_golden, ini)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_INI, "ini_small", &st);
    gold_report("ini", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 86.0);
    ASSERT_TRUE(gold_class_pct(&st) >= 87.0);
}

UTEST(lex_a_golden, batch)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_BAT, "batch", &st);
    gold_report("batch", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 96.0);
    ASSERT_TRUE(gold_class_pct(&st) >= 96.0);
}

UTEST(lex_a_golden, csv)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_CSV, "csv", &st);
    gold_report("csv", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 93.0);
    ASSERT_TRUE(gold_class_pct(&st) >= 99.0);
}

UTEST_MAIN();
