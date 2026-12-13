#define _CRT_SECURE_NO_WARNINGS
/*
 * tests/test_brd_lex_a.c — tier-A VM: synthetic programs on every opcode,
 * then golden line scans against the vscode-textmate oracle fixtures.
 */

#include "utest.h"
#include "core/lex/brd_lang.h"
#include "core/lex/brd_lex.h"
#include "core/lex/brd_lex_vm.h"
#include "core/lex/brd_lex_vm_tables.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef BRED4_TEST_ASSETS_DIR
#define BRED4_TEST_ASSETS_DIR "assets"
#endif

/* ── mini grammar helpers ─────────────────────────────────────────────── */

static void mask_set(BrdLexVmMask *m, unsigned lo, unsigned hi)
{
    for (unsigned c = lo; c <= hi; c++)
        m->w[c >> 5] |= 1u << (c & 31);
}

static void prog_first(BrdLexVmProg *p, const BrdLexVmMask *m)
{
    memcpy(p->first, m->w, sizeof(p->first));
}

static void mini(BrdLexVmGrammar *g, BrdLexVmIns *ins, uint32_t nins,
                 BrdLexVmProg *progs, uint32_t nprogs,
                 BrdLexVmMask *masks, uint32_t nmasks)
{
    memset(g, 0, sizeof(*g));
    g->ins = ins;
    g->ins_count = nins;
    g->progs = progs;
    g->prog_count = nprogs;
    g->masks = masks;
    g->mask_count = nmasks;
}

static int32_t match_all(BrdLexVm *vm, uint32_t prog, const char *text,
                         int32_t require_end, uint32_t *caps)
{
    return brd_lex_vm_match(vm, prog, (const uint8_t *)text,
                           (uint32_t)strlen(text), 0, 0, require_end, caps);
}

/* ── opcode tests ─────────────────────────────────────────────────────── */

UTEST(lex_a_vm, literal)
{
    BrdLexVmMask masks[2];
    memset(masks, 0, sizeof(masks));
    mask_set(&masks[0], 'a', 'a');
    mask_set(&masks[1], 'b', 'b');
    BrdLexVmIns ins[3] = {
        { BRD_LEX_VM_OP_CHAR, 0, 0, 1, 0 },
        { BRD_LEX_VM_OP_CHAR, 0, 1, 2, 0 },
        { BRD_LEX_VM_OP_MATCH, 0, 0, 0, 0 },
    };
    BrdLexVmProg progs[1];
    memset(progs, 0, sizeof(progs));
    progs[0].start = 0;
    progs[0].len = 3;
    progs[0].accept = 2;
    prog_first(&progs[0], &masks[0]);
    BrdLexVmGrammar g;
    mini(&g, ins, 3, progs, 1, masks, 2);
    BrdLexVm *vm = brd_lex_vm_new(&g);
    ASSERT_TRUE(vm != NULL);
    ASSERT_EQ(2, match_all(vm, 0, "ab", -1, NULL));
    ASSERT_EQ(-1, match_all(vm, 0, "ax", -1, NULL));
    ASSERT_EQ(-1, match_all(vm, 0, "a", -1, NULL));
    brd_lex_vm_free(vm);
}

UTEST(lex_a_vm, char_class)
{
    BrdLexVmMask masks[1];
    memset(masks, 0, sizeof(masks));
    mask_set(&masks[0], 'a', 'z');
    BrdLexVmIns ins[2] = {
        { BRD_LEX_VM_OP_CHAR, 0, 0, 1, 0 },
        { BRD_LEX_VM_OP_MATCH, 0, 0, 0, 0 },
    };
    BrdLexVmProg progs[1];
    memset(progs, 0, sizeof(progs));
    progs[0].start = 0;
    progs[0].len = 2;
    progs[0].accept = 1;
    prog_first(&progs[0], &masks[0]);
    BrdLexVmGrammar g;
    mini(&g, ins, 2, progs, 1, masks, 1);
    BrdLexVm *vm = brd_lex_vm_new(&g);
    ASSERT_TRUE(vm != NULL);
    ASSERT_EQ(1, match_all(vm, 0, "q", -1, NULL));
    ASSERT_EQ(-1, match_all(vm, 0, "Q", -1, NULL));
    brd_lex_vm_free(vm);
}

UTEST(lex_a_vm, split_alternative)
{
    BrdLexVmMask masks[2];
    memset(masks, 0, sizeof(masks));
    mask_set(&masks[0], 'a', 'a');
    mask_set(&masks[1], 'b', 'b');
    BrdLexVmIns ins[5] = {
        { BRD_LEX_VM_OP_SPLIT, 0, 0, 1, 3 },
        { BRD_LEX_VM_OP_CHAR, 0, 0, 2, 0 },
        { BRD_LEX_VM_OP_JMP, 0, 0, 4, 0 },
        { BRD_LEX_VM_OP_CHAR, 0, 1, 4, 0 },
        { BRD_LEX_VM_OP_MATCH, 0, 0, 0, 0 },
    };
    BrdLexVmProg progs[1];
    memset(progs, 0, sizeof(progs));
    progs[0].start = 0;
    progs[0].len = 5;
    progs[0].accept = 4;
    memset(progs[0].first, 0xFF, sizeof(progs[0].first));
    BrdLexVmGrammar g;
    mini(&g, ins, 5, progs, 1, masks, 2);
    BrdLexVm *vm = brd_lex_vm_new(&g);
    ASSERT_TRUE(vm != NULL);
    ASSERT_EQ(1, match_all(vm, 0, "a", -1, NULL));
    ASSERT_EQ(1, match_all(vm, 0, "b", -1, NULL));
    ASSERT_EQ(-1, match_all(vm, 0, "c", -1, NULL));
    brd_lex_vm_free(vm);
}

UTEST(lex_a_vm, asserts)
{
    BrdLexVmMask masks[1];
    memset(masks, 0, sizeof(masks));
    mask_set(&masks[0], 'a', 'a');
    BrdLexVmIns bol[3] = {
        { BRD_LEX_VM_OP_ASSERT, BRD_LEX_VM_AS_BOL, 0, 1, 0 },
        { BRD_LEX_VM_OP_CHAR, 0, 0, 2, 0 },
        { BRD_LEX_VM_OP_MATCH, 0, 0, 0, 0 },
    };
    BrdLexVmProg progs[1];
    memset(progs, 0, sizeof(progs));
    progs[0].start = 0;
    progs[0].len = 3;
    progs[0].accept = 2;
    prog_first(&progs[0], &masks[0]);
    BrdLexVmGrammar g;
    mini(&g, bol, 3, progs, 1, masks, 1);
    BrdLexVm *vm = brd_lex_vm_new(&g);
    ASSERT_TRUE(vm != NULL);
    ASSERT_EQ(1, match_all(vm, 0, "a", -1, NULL));
    ASSERT_EQ(-1, brd_lex_vm_match(vm, 0, (const uint8_t *)"xa", 2, 1, 1,
                                  -1, NULL));
    brd_lex_vm_free(vm);
}

UTEST(lex_a_vm, text_end)
{
    BrdLexVmMask masks[1];
    memset(masks, 0, sizeof(masks));
    mask_set(&masks[0], 'a', 'a');
    BrdLexVmIns ins[3] = {
        { BRD_LEX_VM_OP_CHAR, 0, 0, 1, 0 },
        { BRD_LEX_VM_OP_ASSERT, BRD_LEX_VM_AS_TEXT_END, 0, 2, 0 },
        { BRD_LEX_VM_OP_MATCH, 0, 0, 0, 0 },
    };
    BrdLexVmProg progs[1];
    memset(progs, 0, sizeof(progs));
    progs[0].start = 0;
    progs[0].len = 3;
    progs[0].accept = 2;
    prog_first(&progs[0], &masks[0]);
    BrdLexVmGrammar g;
    mini(&g, ins, 3, progs, 1, masks, 1);
    BrdLexVm *vm = brd_lex_vm_new(&g);
    ASSERT_TRUE(vm != NULL);
    ASSERT_EQ(1, match_all(vm, 0, "a", -1, NULL));
    ASSERT_EQ(-1, match_all(vm, 0, "ab", -1, NULL));
    brd_lex_vm_free(vm);
}

UTEST(lex_a_vm, word_boundary)
{
    BrdLexVmMask masks[1];
    memset(masks, 0, sizeof(masks));
    mask_set(&masks[0], 'a', 'a');
    BrdLexVmIns ins[3] = {
        { BRD_LEX_VM_OP_ASSERT, BRD_LEX_VM_AS_WORDB, 0, 1, 0 },
        { BRD_LEX_VM_OP_CHAR, 0, 0, 2, 0 },
        { BRD_LEX_VM_OP_MATCH, 0, 0, 0, 0 },
    };
    BrdLexVmProg progs[1];
    memset(progs, 0, sizeof(progs));
    progs[0].start = 0;
    progs[0].len = 3;
    progs[0].accept = 2;
    prog_first(&progs[0], &masks[0]);
    BrdLexVmGrammar g;
    mini(&g, ins, 3, progs, 1, masks, 1);
    BrdLexVm *vm = brd_lex_vm_new(&g);
    ASSERT_TRUE(vm != NULL);
    ASSERT_EQ(1, match_all(vm, 0, "a", -1, NULL));
    ASSERT_EQ(-1, brd_lex_vm_match(vm, 0, (const uint8_t *)"xa", 2, 1, 1,
                                  -1, NULL));
    ASSERT_EQ(2, brd_lex_vm_match(vm, 0, (const uint8_t *)"-a", 2, 1, 1,
                                 -1, NULL));
    brd_lex_vm_free(vm);
}

UTEST(lex_a_vm, gstart)
{
    BrdLexVmMask masks[1];
    memset(masks, 0, sizeof(masks));
    mask_set(&masks[0], 'a', 'a');
    BrdLexVmIns ins[3] = {
        { BRD_LEX_VM_OP_ASSERT, BRD_LEX_VM_AS_GSTART, 0, 1, 0 },
        { BRD_LEX_VM_OP_CHAR, 0, 0, 2, 0 },
        { BRD_LEX_VM_OP_MATCH, 0, 0, 0, 0 },
    };
    BrdLexVmProg progs[1];
    memset(progs, 0, sizeof(progs));
    progs[0].start = 0;
    progs[0].len = 3;
    progs[0].accept = 2;
    prog_first(&progs[0], &masks[0]);
    BrdLexVmGrammar g;
    mini(&g, ins, 3, progs, 1, masks, 1);
    BrdLexVm *vm = brd_lex_vm_new(&g);
    ASSERT_TRUE(vm != NULL);
    ASSERT_EQ(2, brd_lex_vm_match(vm, 0, (const uint8_t *)"-a", 2, 1, 1,
                                 -1, NULL));
    ASSERT_EQ(-1, brd_lex_vm_match(vm, 0, (const uint8_t *)"-a", 2, 1, 0,
                                  -1, NULL));
    brd_lex_vm_free(vm);
}

UTEST(lex_a_vm, lookahead)
{
    BrdLexVmMask masks[2];
    memset(masks, 0, sizeof(masks));
    mask_set(&masks[0], 'a', 'a');
    mask_set(&masks[1], 'b', 'b');
    BrdLexVmIns ins[6] = {
        { BRD_LEX_VM_OP_CHAR, 0, 0, 1, 0 },
        { BRD_LEX_VM_OP_LOOK, 1, 0, 1, 2 },
        { BRD_LEX_VM_OP_CHAR, 0, 1, 3, 0 },
        { BRD_LEX_VM_OP_MATCH, 0, 0, 0, 0 },
        { BRD_LEX_VM_OP_CHAR, 0, 1, 5, 0 },
        { BRD_LEX_VM_OP_MATCH, 0, 0, 0, 0 },
    };
    BrdLexVmProg progs[2];
    memset(progs, 0, sizeof(progs));
    progs[0].start = 0;
    progs[0].len = 4;
    progs[0].accept = 3;
    prog_first(&progs[0], &masks[0]);
    progs[1].start = 4;
    progs[1].len = 2;
    progs[1].accept = 5;
    prog_first(&progs[1], &masks[1]);
    BrdLexVmGrammar g;
    mini(&g, ins, 6, progs, 2, masks, 2);
    BrdLexVm *vm = brd_lex_vm_new(&g);
    ASSERT_TRUE(vm != NULL);
    ASSERT_EQ(2, match_all(vm, 0, "ab", -1, NULL));
    ASSERT_EQ(-1, match_all(vm, 0, "ac", -1, NULL));
    brd_lex_vm_free(vm);
}

UTEST(lex_a_vm, negative_lookahead)
{
    BrdLexVmMask masks[3];
    memset(masks, 0, sizeof(masks));
    mask_set(&masks[0], 'a', 'a');
    mask_set(&masks[1], 'c', 'c');
    mask_set(&masks[2], 'b', 'b');
    BrdLexVmIns ins[6] = {
        { BRD_LEX_VM_OP_CHAR, 0, 0, 1, 0 },
        { BRD_LEX_VM_OP_LOOK, 2, 0, 1, 2 },
        { BRD_LEX_VM_OP_CHAR, 0, 2, 3, 0 },
        { BRD_LEX_VM_OP_MATCH, 0, 0, 0, 0 },
        { BRD_LEX_VM_OP_CHAR, 0, 1, 5, 0 },
        { BRD_LEX_VM_OP_MATCH, 0, 0, 0, 0 },
    };
    BrdLexVmProg progs[2];
    memset(progs, 0, sizeof(progs));
    progs[0].start = 0;
    progs[0].len = 4;
    progs[0].accept = 3;
    prog_first(&progs[0], &masks[2]);
    progs[1].start = 4;
    progs[1].len = 2;
    progs[1].accept = 5;
    prog_first(&progs[1], &masks[1]);
    BrdLexVmGrammar g;
    mini(&g, ins, 6, progs, 2, masks, 3);
    BrdLexVm *vm = brd_lex_vm_new(&g);
    ASSERT_TRUE(vm != NULL);
    ASSERT_EQ(-1, match_all(vm, 0, "ac", -1, NULL));
    ASSERT_EQ(2, match_all(vm, 0, "ab", -1, NULL));
    brd_lex_vm_free(vm);
}

UTEST(lex_a_vm, lookbehind_simple)
{
    BrdLexVmMask masks[2];
    memset(masks, 0, sizeof(masks));
    mask_set(&masks[0], 'a', 'a');
    mask_set(&masks[1], 'b', 'b');
    BrdLexVmIns ins[3] = {
        { BRD_LEX_VM_OP_LOOK_SIMPLE, 0, 1, 0, 1 },
        { BRD_LEX_VM_OP_CHAR, 0, 1, 2, 0 },
        { BRD_LEX_VM_OP_MATCH, 0, 0, 0, 0 },
    };
    BrdLexVmProg progs[1];
    memset(progs, 0, sizeof(progs));
    progs[0].start = 0;
    progs[0].len = 3;
    progs[0].accept = 2;
    prog_first(&progs[0], &masks[1]);
    BrdLexVmGrammar g;
    mini(&g, ins, 3, progs, 1, masks, 2);
    BrdLexVm *vm = brd_lex_vm_new(&g);
    ASSERT_TRUE(vm != NULL);
    ASSERT_EQ(2, brd_lex_vm_match(vm, 0, (const uint8_t *)"ab", 2, 1, 1,
                                 -1, NULL));
    ASSERT_EQ(-1, brd_lex_vm_match(vm, 0, (const uint8_t *)"cb", 2, 1, 1,
                                  -1, NULL));
    brd_lex_vm_free(vm);
}

UTEST(lex_a_vm, lookbehind_set)
{
    BrdLexVmMask masks[2];
    memset(masks, 0, sizeof(masks));
    mask_set(&masks[0], 'a', 'a');
    mask_set(&masks[1], 'b', 'b');
    BrdLexVmLbSet sets[1] = {
        { .alt_first = 0, .alt_count = 2, .tail_mask = 3 },
    };
    BrdLexVmLbAlt alts[2] = {
        { .width = 1, .anchor = 0xFF, .mask_first = 0 },
        { .width = 2, .anchor = 0xFF, .mask_first = 1 },
    };
    uint16_t ids[3] = { 0, 1, 1 };
    BrdLexVmIns ins[3] = {
        { BRD_LEX_VM_OP_LOOK_SET, 0, 0, 0, 1 },
        { BRD_LEX_VM_OP_CHAR, 0, 2, 2, 0 },
        { BRD_LEX_VM_OP_MATCH, 0, 0, 0, 0 },
    };
    BrdLexVmMask masks3[4];
    memcpy(masks3, masks, sizeof(masks));
    memset(&masks3[2], 0, sizeof(masks3[2]));
    mask_set(&masks3[2], 'c', 'c');
    memset(&masks3[3], 0, sizeof(masks3[3]));
    mask_set(&masks3[3], 'a', 'a');
    mask_set(&masks3[3], 'b', 'b');
    BrdLexVmProg progs[1];
    memset(progs, 0, sizeof(progs));
    progs[0].start = 0;
    progs[0].len = 3;
    progs[0].accept = 2;
    prog_first(&progs[0], &masks3[2]);
    BrdLexVmGrammar g;
    mini(&g, ins, 3, progs, 1, masks3, 4);
    g.lbsets = sets;
    g.lbset_count = 1;
    g.lbalts = alts;
    g.lbalt_count = 2;
    g.lbmask_ids = ids;
    g.lbmask_count = 3;
    BrdLexVm *vm = brd_lex_vm_new(&g);
    ASSERT_TRUE(vm != NULL);
    ASSERT_EQ(2, brd_lex_vm_match(vm, 0, (const uint8_t *)"ac", 2, 1, 1,
                                 -1, NULL));
    ASSERT_EQ(3, brd_lex_vm_match(vm, 0, (const uint8_t *)"bbc", 3, 2, 2,
                                 -1, NULL));
    ASSERT_EQ(-1, brd_lex_vm_match(vm, 0, (const uint8_t *)"xc", 2, 1, 1,
                                  -1, NULL));
    brd_lex_vm_free(vm);
}

/* Unbounded (?<!\.\s*) is line-bounded: the scan never looks before the
 * line start, but any candidate start inside the line is tried. */
UTEST(lex_a_vm, lookbehind_line_bounded)
{
    BrdLexVmMask masks[7];
    memset(masks, 0, sizeof(masks));
    mask_set(&masks[0], 'a', 'a');
    mask_set(&masks[1], 'w', 'w');
    mask_set(&masks[2], 'i', 'i');
    mask_set(&masks[3], 't', 't');
    mask_set(&masks[4], '.', '.');
    mask_set(&masks[5], 0x09, 0x0D);
    mask_set(&masks[5], ' ', ' ');
    memcpy(&masks[6], &masks[5], sizeof(masks[6]));
    mask_set(&masks[6], '.', '.');
    BrdLexVmIns ins[11] = {
        { BRD_LEX_VM_OP_LOOK, 4, BRD_LEX_VM_LB_UNBOUNDED, 1, 1 },
        { BRD_LEX_VM_OP_CHAR, 0, 0, 2, 0 },
        { BRD_LEX_VM_OP_CHAR, 0, 1, 3, 0 },
        { BRD_LEX_VM_OP_CHAR, 0, 0, 4, 0 },
        { BRD_LEX_VM_OP_CHAR, 0, 2, 5, 0 },
        { BRD_LEX_VM_OP_CHAR, 0, 3, 6, 0 },
        { BRD_LEX_VM_OP_MATCH, 0, 0, 0, 0 },
        { BRD_LEX_VM_OP_CHAR, 0, 4, 8, 0 },
        { BRD_LEX_VM_OP_SPLIT, 0, 0, 9, 10 },
        { BRD_LEX_VM_OP_CHAR, 0, 5, 8, 0 },
        { BRD_LEX_VM_OP_MATCH, 0, 0, 0, 0 },
    };
    BrdLexVmProg progs[2];
    memset(progs, 0, sizeof(progs));
    progs[0].start = 0;
    progs[0].len = 7;
    progs[0].accept = 6;
    prog_first(&progs[0], &masks[0]);
    progs[1].start = 7;
    progs[1].len = 4;
    progs[1].accept = 10;
    prog_first(&progs[1], &masks[4]);
    progs[1].last_mask_plus1 = 7;
    BrdLexVmGrammar g;
    mini(&g, ins, 11, progs, 2, masks, 7);
    BrdLexVm *vm = brd_lex_vm_new(&g);
    ASSERT_TRUE(vm != NULL);
    ASSERT_EQ(5, match_all(vm, 0, "await", -1, NULL));
    ASSERT_EQ(-1, brd_lex_vm_match(vm, 0, (const uint8_t *)".await", 6, 1, 1,
                                   -1, NULL));
    ASSERT_EQ(-1, brd_lex_vm_match(vm, 0, (const uint8_t *)".   await", 9, 4, 4,
                                   -1, NULL));
    ASSERT_EQ(7, brd_lex_vm_match(vm, 0, (const uint8_t *)", await", 7, 2, 2,
                                  -1, NULL));
    brd_lex_vm_free(vm);
}

UTEST(lex_a_vm, zero_length_and_require_end)
{
    BrdLexVmMask masks[1];
    memset(masks, 0, sizeof(masks));
    mask_set(&masks[0], 'a', 'a');
    BrdLexVmIns ins[2] = {
        { BRD_LEX_VM_OP_CHAR, 0, 0, 1, 0 },
        { BRD_LEX_VM_OP_MATCH, 0, 0, 0, 0 },
    };
    BrdLexVmProg progs[1];
    memset(progs, 0, sizeof(progs));
    progs[0].start = 0;
    progs[0].len = 2;
    progs[0].accept = 1;
    prog_first(&progs[0], &masks[0]);
    BrdLexVmGrammar g;
    mini(&g, ins, 2, progs, 1, masks, 1);
    BrdLexVm *vm = brd_lex_vm_new(&g);
    ASSERT_TRUE(vm != NULL);
    ASSERT_EQ(1, match_all(vm, 0, "a", 1, NULL));
    ASSERT_EQ(-1, match_all(vm, 0, "a", 0, NULL));
    ASSERT_EQ(-1, match_all(vm, 0, "b", -1, NULL));
    brd_lex_vm_free(vm);
}

UTEST(lex_a_vm, captures)
{
    BrdLexVmMask masks[1];
    memset(masks, 0, sizeof(masks));
    mask_set(&masks[0], 'a', 'a');
    BrdLexVmIns ins[4] = {
        { BRD_LEX_VM_OP_SAVE, 2, 0, 1, 0 },
        { BRD_LEX_VM_OP_CHAR, 0, 0, 2, 0 },
        { BRD_LEX_VM_OP_SAVE, 3, 0, 3, 0 },
        { BRD_LEX_VM_OP_MATCH, 0, 0, 0, 0 },
    };
    BrdLexVmProg progs[1];
    memset(progs, 0, sizeof(progs));
    progs[0].start = 0;
    progs[0].len = 4;
    progs[0].accept = 3;
    progs[0].has_caps = 1;
    progs[0].cap_count = 2;
    prog_first(&progs[0], &masks[0]);
    BrdLexVmGrammar g;
    mini(&g, ins, 4, progs, 1, masks, 1);
    BrdLexVm *vm = brd_lex_vm_new(&g);
    ASSERT_TRUE(vm != NULL);
    uint32_t caps[BRD_LEX_VM_MAX_SLOTS];
    ASSERT_EQ(1, match_all(vm, 0, "a", -1, caps));
    ASSERT_EQ(0u, caps[2]);
    ASSERT_EQ(1u, caps[3]);
    ASSERT_EQ(UINT32_MAX, caps[4]);
    brd_lex_vm_free(vm);
}

UTEST(lex_a_flat, single_line)
{
    const BrdLexVmGrammar *g = brd_lex_vm_grammar(BRD_LANG_JSON);
    ASSERT_TRUE(g != NULL);
    BrdLexVm *vm = brd_lex_vm_new(g);
    ASSERT_TRUE(vm != NULL);
    const char *line = "\"key\": 1";
    BrdLexVmSpan spans[128];
    bool overflow = false;
    int n = brd_lex_vm_line_flat(vm, (const uint8_t *)line,
                                (uint32_t)strlen(line), spans, 128,
                                &overflow);
    ASSERT_FALSE(overflow);
    ASSERT_TRUE(n > 0);
    ASSERT_EQ(0u, spans[0].start);
    brd_lex_vm_free(vm);
}

UTEST(lex_a_stacks, row_keeps_context)
{
    const BrdLexVmGrammar *g = brd_lex_vm_grammar(BRD_LANG_JSON);
    ASSERT_TRUE(g != NULL);
    BrdLexVm *vm = brd_lex_vm_new(g);
    BrdLexVmStacks *st = brd_lex_vm_stacks_new(g);
    ASSERT_TRUE(vm != NULL);
    ASSERT_TRUE(st != NULL);

    BrdLexVmFrame frames[BRD_LEX_VM_MAX_STACK];
    const char *row0 = "{\n";
    uint32_t end0 = 0;
    bool overflow = false;
    int n = brd_lex_vm_scan_row(vm, st, 0, (const uint8_t *)row0, 2, 1,
                               BRD_LEX_VM_DOC_START, NULL, 0, &overflow,
                               &end0);
    ASSERT_GE(n, 0);
    ASSERT_TRUE(end0 != 0 && end0 != 0xFFFF);
    int depth = brd_lex_vm_stack_expand(st, end0, frames, BRD_LEX_VM_MAX_STACK);
    ASSERT_EQ(2, depth);

    const char *row1 = "  \"a\": 1\n";
    uint32_t end1 = 0;
    n = brd_lex_vm_scan_row(vm, st, end0, (const uint8_t *)row1,
                           (uint32_t)strlen(row1), 9, 0, NULL, 0, &overflow,
                           &end1);
    ASSERT_GE(n, 0);
    depth = brd_lex_vm_stack_expand(st, end1, frames, BRD_LEX_VM_MAX_STACK);
    ASSERT_TRUE(depth >= 2);

    const char *row2 = "}\n";
    uint32_t end2 = 0;
    n = brd_lex_vm_scan_row(vm, st, end1, (const uint8_t *)row2, 2, 1,
                           BRD_LEX_VM_DOC_END, NULL, 0, &overflow, &end2);
    ASSERT_GE(n, 0);
    ASSERT_EQ(0u, end2);

    brd_lex_vm_stacks_free(st);
    brd_lex_vm_free(vm);
}

/* ── captures, backreferences, ext atoms (A4) ─────────────────────────── */

static void mini_full(BrdLexVmGrammar *g, BrdLexVmIns *ins, uint32_t nins,
                      BrdLexVmProg *progs, uint32_t nprogs,
                      BrdLexVmMask *masks, uint32_t nmasks,
                      BrdLexVmRule *rules, uint32_t nrules,
                      BrdLexVmState *states, uint32_t nstates,
                      BrdLexVmCapMap *capmaps, uint32_t ncapmaps,
                      uint32_t root)
{
    mini(g, ins, nins, progs, nprogs, masks, nmasks);
    g->rules = rules;
    g->rule_count = nrules;
    g->states = states;
    g->state_count = nstates;
    g->capmaps = capmaps;
    g->capmap_count = ncapmaps;
    g->root_state = root;
}

static int kind_at(const BrdLexVmSpan *spans, int n, uint32_t pos)
{
    int kind = 0;
    for (int i = 0; i < n; i++)
        if (spans[i].start <= pos && pos < spans[i].end)
            kind = spans[i].kind;
    return kind;
}

UTEST(lex_a_vm, text_start_document_scope)
{
    BrdLexVmMask masks[1];
    memset(masks, 0, sizeof(masks));
    mask_set(&masks[0], 'a', 'a');
    BrdLexVmIns ins[3] = {
        { BRD_LEX_VM_OP_ASSERT, BRD_LEX_VM_AS_TEXT_START, 0, 1, 0 },
        { BRD_LEX_VM_OP_CHAR, 0, 0, 2, 0 },
        { BRD_LEX_VM_OP_MATCH, 0, 0, 0, 0 },
    };
    BrdLexVmProg progs[1];
    memset(progs, 0, sizeof(progs));
    progs[0].start = 0;
    progs[0].len = 3;
    progs[0].accept = 2;
    prog_first(&progs[0], &masks[0]);
    BrdLexVmRule rules[1];
    BrdLexVmState states[1];
    memset(rules, 0, sizeof(rules));
    memset(states, 0, sizeof(states));
    rules[0].prog = 0;
    rules[0].push = BRD_LEX_VM_NO_PUSH;
    rules[0].kind = 14;
    states[0].count = 1;
    states[0].end_prog = -1;
    states[0].while_prog = -1;
    memcpy(states[0].fmask, masks[0].w, sizeof(states[0].fmask));
    memcpy(states[0].stopmask, masks[0].w, sizeof(states[0].stopmask));
    BrdLexVmGrammar g;
    mini_full(&g, ins, 3, progs, 1, masks, 1, rules, 1, states, 1, NULL, 0, 0);
    BrdLexVm *vm = brd_lex_vm_new(&g);
    BrdLexVmStacks *st = brd_lex_vm_stacks_new(&g);
    ASSERT_TRUE(vm != NULL);
    ASSERT_TRUE(st != NULL);

    BrdLexVmSpan spans[8];
    uint32_t end = 0;
    int n = brd_lex_vm_scan_row(vm, st, 0, (const uint8_t *)"a\n", 2, 1,
                               BRD_LEX_VM_DOC_START, spans, 8, NULL, &end);
    ASSERT_GE(n, 0);
    ASSERT_EQ(14, kind_at(spans, n, 0));
    n = brd_lex_vm_scan_row(vm, st, 0, (const uint8_t *)"a\n", 2, 1, 0, spans,
                            8, NULL, &end);
    ASSERT_GE(n, 0);
    ASSERT_EQ(0, kind_at(spans, n, 0));
    brd_lex_vm_stacks_free(st);
    brd_lex_vm_free(vm);
}

UTEST(lex_a_vm, text_end_document_scope)
{
    BrdLexVmMask masks[1];
    memset(masks, 0, sizeof(masks));
    mask_set(&masks[0], 'a', 'a');
    BrdLexVmIns ins[3] = {
        { BRD_LEX_VM_OP_CHAR, 0, 0, 1, 0 },
        { BRD_LEX_VM_OP_ASSERT, BRD_LEX_VM_AS_TEXT_END, 0, 2, 0 },
        { BRD_LEX_VM_OP_MATCH, 0, 0, 0, 0 },
    };
    BrdLexVmProg progs[1];
    memset(progs, 0, sizeof(progs));
    progs[0].start = 0;
    progs[0].len = 3;
    progs[0].accept = 2;
    prog_first(&progs[0], &masks[0]);
    BrdLexVmRule rules[1];
    BrdLexVmState states[1];
    memset(rules, 0, sizeof(rules));
    memset(states, 0, sizeof(states));
    rules[0].prog = 0;
    rules[0].push = BRD_LEX_VM_NO_PUSH;
    rules[0].kind = 14;
    states[0].count = 1;
    states[0].end_prog = -1;
    states[0].while_prog = -1;
    memcpy(states[0].fmask, masks[0].w, sizeof(states[0].fmask));
    memcpy(states[0].stopmask, masks[0].w, sizeof(states[0].stopmask));
    BrdLexVmGrammar g;
    mini_full(&g, ins, 3, progs, 1, masks, 1, rules, 1, states, 1, NULL, 0, 0);
    BrdLexVm *vm = brd_lex_vm_new(&g);
    BrdLexVmStacks *st = brd_lex_vm_stacks_new(&g);
    ASSERT_TRUE(vm != NULL);
    ASSERT_TRUE(st != NULL);

    BrdLexVmSpan spans[8];
    uint32_t end = 0;
    int n = brd_lex_vm_scan_row(vm, st, 0, (const uint8_t *)"a", 1, 1,
                               BRD_LEX_VM_DOC_END, spans, 8, NULL, &end);
    ASSERT_GE(n, 0);
    ASSERT_EQ(14, kind_at(spans, n, 0));
    n = brd_lex_vm_scan_row(vm, st, 0, (const uint8_t *)"a", 1, 1, 0, spans,
                            8, NULL, &end);
    ASSERT_GE(n, 0);
    ASSERT_EQ(0, kind_at(spans, n, 0));
    brd_lex_vm_stacks_free(st);
    brd_lex_vm_free(vm);
}

UTEST(lex_a_vm, backref_internal)
{
    BrdLexVmMask masks[2];
    memset(masks, 0, sizeof(masks));
    mask_set(&masks[0], 'a', 'a');
    mask_set(&masks[1], 'b', 'b');
    BrdLexVmIns ins[6] = {
        { BRD_LEX_VM_OP_SAVE, 2, 0, 1, 0 },
        { BRD_LEX_VM_OP_CHAR, 0, 0, 2, 0 },
        { BRD_LEX_VM_OP_CHAR, 0, 1, 3, 0 },
        { BRD_LEX_VM_OP_SAVE, 3, 0, 4, 0 },
        { BRD_LEX_VM_OP_BACKREF, 1, 0, 5, 0 },
        { BRD_LEX_VM_OP_MATCH, 0, 0, 0, 0 },
    };
    BrdLexVmProg progs[1];
    memset(progs, 0, sizeof(progs));
    progs[0].start = 0;
    progs[0].len = 6;
    progs[0].accept = 5;
    progs[0].has_caps = 1;
    progs[0].has_backref = 1;
    progs[0].cap_count = 2;
    prog_first(&progs[0], &masks[0]);
    BrdLexVmGrammar g;
    mini(&g, ins, 6, progs, 1, masks, 2);
    BrdLexVm *vm = brd_lex_vm_new(&g);
    ASSERT_TRUE(vm != NULL);
    uint32_t caps[BRD_LEX_VM_MAX_SLOTS];
    ASSERT_EQ(4, match_all(vm, 0, "abab", -1, caps));
    ASSERT_EQ(0u, caps[2]);
    ASSERT_EQ(2u, caps[3]);
    ASSERT_EQ(-1, match_all(vm, 0, "abac", -1, NULL));
    ASSERT_EQ(-1, match_all(vm, 0, "ab", -1, NULL));
    ASSERT_EQ(4, match_all(vm, 0, "ababab", -1, NULL));
    brd_lex_vm_free(vm);
}

UTEST(lex_a_flat, capmap_whole_match)
{
    BrdLexVmMask masks[1];
    memset(masks, 0, sizeof(masks));
    mask_set(&masks[0], 'a', 'a');
    BrdLexVmIns ins[2] = {
        { BRD_LEX_VM_OP_CHAR, 0, 0, 1, 0 },
        { BRD_LEX_VM_OP_MATCH, 0, 0, 0, 0 },
    };
    BrdLexVmProg progs[1];
    memset(progs, 0, sizeof(progs));
    progs[0].start = 0;
    progs[0].len = 2;
    progs[0].accept = 1;
    prog_first(&progs[0], &masks[0]);
    BrdLexVmCapMap capmaps[2] = {
        { 0, 9, BRD_LEX_VM_CAPMAP_WHOLE, 0 },
        { 2, 3, 0, 0 },
    };
    BrdLexVmRule rules[1];
    memset(rules, 0, sizeof(rules));
    rules[0].prog = 0;
    rules[0].push = BRD_LEX_VM_NO_PUSH;
    rules[0].kind = 6;
    rules[0].flags = 2;
    rules[0].cap_map_count = 2;
    rules[0].cap_map_off = 0;
    BrdLexVmState states[1];
    memset(states, 0, sizeof(states));
    states[0].first = 0;
    states[0].count = 1;
    states[0].end_prog = -1;
    states[0].while_prog = -1;
    memcpy(states[0].fmask, masks[0].w, sizeof(states[0].fmask));
    memcpy(states[0].stopmask, masks[0].w, sizeof(states[0].stopmask));
    BrdLexVmGrammar g;
    mini_full(&g, ins, 2, progs, 1, masks, 1, rules, 1, states, 1,
              capmaps, 2, 0);
    BrdLexVm *vm = brd_lex_vm_new(&g);
    ASSERT_TRUE(vm != NULL);
    BrdLexVmSpan spans[8];
    bool overflow = false;
    int n = brd_lex_vm_line_flat(vm, (const uint8_t *)"a", 1, spans, 8,
                                &overflow);
    ASSERT_FALSE(overflow);
    ASSERT_EQ(2, n);
    ASSERT_EQ(6, (int)spans[0].kind);
    ASSERT_EQ(9, (int)spans[1].kind);
    ASSERT_EQ(0u, spans[1].start);
    ASSERT_EQ(1u, spans[1].end);
    brd_lex_vm_free(vm);
}

/* Root: <<<(\w+) pushes state 1; the state end program matches BOL,
 * the begin capture (external \N) and EOL. */
static void heredoc_grammar(BrdLexVmGrammar *g, BrdLexVmIns *ins,
                            BrdLexVmProg *progs, BrdLexVmMask *masks,
                            BrdLexVmRule *rules, BrdLexVmState *states,
                            uint32_t ref_slot, uint32_t ext_bit)
{
    memset(masks, 0, sizeof(BrdLexVmMask) * 2);
    mask_set(&masks[0], '<', '<');
    mask_set(&masks[1], 'A', 'Z');
    mask_set(&masks[1], 'a', 'z');
    BrdLexVmIns tmpl[12] = {
        { BRD_LEX_VM_OP_CHAR, 0, 0, 1, 0 },
        { BRD_LEX_VM_OP_CHAR, 0, 0, 2, 0 },
        { BRD_LEX_VM_OP_CHAR, 0, 0, 3, 0 },
        { BRD_LEX_VM_OP_SAVE, 2, 0, 4, 0 },
        { BRD_LEX_VM_OP_CHAR, 0, 1, 5, 0 },
        { BRD_LEX_VM_OP_SPLIT, 0, 0, 4, 6 },
        { BRD_LEX_VM_OP_SAVE, 3, 0, 7, 0 },
        { BRD_LEX_VM_OP_MATCH, 0, 0, 0, 0 },
        { BRD_LEX_VM_OP_ASSERT, BRD_LEX_VM_AS_BOL, 0, 9, 0 },
        { BRD_LEX_VM_OP_BACKREF, (uint8_t)ref_slot, 1, 10, 0 },
        { BRD_LEX_VM_OP_ASSERT, BRD_LEX_VM_AS_EOL, 0, 11, 0 },
        { BRD_LEX_VM_OP_MATCH, 0, 0, 0, 0 },
    };
    memcpy(ins, tmpl, sizeof(tmpl));

    memset(progs, 0, sizeof(BrdLexVmProg) * 2);
    progs[0].start = 0;
    progs[0].len = 8;
    progs[0].accept = 7;
    progs[0].has_caps = 1;
    progs[0].cap_count = 1;
    prog_first(&progs[0], &masks[0]);
    progs[1].start = 8;
    progs[1].len = 4;
    progs[1].accept = 11;
    progs[1].has_caps = 1;
    progs[1].has_backref = 1;
    progs[1].cap_count = 1;
    progs[1].bol = 1;
    memset(progs[1].first, 0xFF, sizeof(progs[1].first));

    memset(rules, 0, sizeof(BrdLexVmRule) * 1);
    rules[0].prog = 0;
    rules[0].push = 1;
    rules[0].kind = 14;
    rules[0].flags = 1;
    memset(states, 0, sizeof(BrdLexVmState) * 2);
    states[0].first = 0;
    states[0].count = 1;
    states[0].end_prog = -1;
    states[0].while_prog = -1;
    memcpy(states[0].fmask, masks[0].w, sizeof(states[0].fmask));
    memcpy(states[0].stopmask, masks[0].w, sizeof(states[0].stopmask));
    states[1].first = 0;
    states[1].count = 0;
    states[1].end_prog = 1;
    states[1].while_prog = -1;
    states[1].base_kind = 2;
    states[1].ext_mask = 1ull << ext_bit;
    mini_full(g, ins, 12, progs, 2, masks, 2, rules, 1, states, 2, NULL, 0,
              0);
}

UTEST(lex_a_stacks, heredoc_external_backref)
{
    BrdLexVmMask masks[2];
    BrdLexVmIns ins[12];
    BrdLexVmProg progs[2];
    BrdLexVmRule rules[1];
    BrdLexVmState states[2];
    BrdLexVmGrammar g;
    heredoc_grammar(&g, ins, progs, masks, rules, states, 1, 1);
    BrdLexVm *vm = brd_lex_vm_new(&g);
    BrdLexVmStacks *st = brd_lex_vm_stacks_new(&g);
    ASSERT_TRUE(vm != NULL);
    ASSERT_TRUE(st != NULL);

    const char *row0 = "<<<LABEL\n";
    const char *row1 = "hello\n";
    const char *row2 = "LABEL\n";
    uint32_t end0 = 0, end1 = 0, end2 = 0;
    ASSERT_GE(brd_lex_vm_scan_row(vm, st, 0, (const uint8_t *)row0, 9, 8,
                                 BRD_LEX_VM_DOC_START, NULL, 0, NULL, &end0),
              0);
    ASSERT_TRUE(end0 != 0 && end0 != 0xFFFF);
    BrdLexVmFrame frames[4];
    ASSERT_EQ(2, brd_lex_vm_stack_expand(st, end0, frames, 4));
    ASSERT_TRUE(frames[1].ext_idx != 0);

    ASSERT_GE(brd_lex_vm_scan_row(vm, st, end0, (const uint8_t *)row1, 6, 5,
                                 0, NULL, 0, NULL, &end1), 0);
    ASSERT_EQ(end0, end1);

    ASSERT_GE(brd_lex_vm_scan_row(vm, st, end1, (const uint8_t *)row2, 6, 5,
                                 BRD_LEX_VM_DOC_END, NULL, 0, NULL, &end2),
              0);
    ASSERT_EQ(0u, end2);
    brd_lex_vm_stacks_free(st);
    brd_lex_vm_free(vm);
}

UTEST(lex_a_stacks, heredoc_label_identity)
{
    BrdLexVmMask masks[2];
    BrdLexVmIns ins[12];
    BrdLexVmProg progs[2];
    BrdLexVmRule rules[1];
    BrdLexVmState states[2];
    BrdLexVmGrammar g;
    heredoc_grammar(&g, ins, progs, masks, rules, states, 1, 1);
    BrdLexVm *vm = brd_lex_vm_new(&g);
    BrdLexVmStacks *st = brd_lex_vm_stacks_new(&g);
    ASSERT_TRUE(vm != NULL);
    ASSERT_TRUE(st != NULL);

    uint32_t a = 0, b = 0;
    uint8_t whole = BRD_LEX_VM_DOC_START | BRD_LEX_VM_DOC_END;
    ASSERT_GE(brd_lex_vm_scan_row(vm, st, 0, (const uint8_t *)"<<<A\n", 5, 4,
                                 whole, NULL, 0, NULL, &a), 0);
    ASSERT_GE(brd_lex_vm_scan_row(vm, st, 0, (const uint8_t *)"<<<B\n", 5, 4,
                                 whole, NULL, 0, NULL, &b), 0);
    ASSERT_TRUE(a != 0 && b != 0);
    ASSERT_TRUE(a != b);
    brd_lex_vm_stacks_free(st);
    brd_lex_vm_free(vm);
}

UTEST(lex_a_stacks, heredoc_unset_slot)
{
    BrdLexVmMask masks[2];
    BrdLexVmIns ins[12];
    BrdLexVmProg progs[2];
    BrdLexVmRule rules[1];
    BrdLexVmState states[2];
    BrdLexVmGrammar g;
    heredoc_grammar(&g, ins, progs, masks, rules, states, 2, 2);
    BrdLexVm *vm = brd_lex_vm_new(&g);
    BrdLexVmStacks *st = brd_lex_vm_stacks_new(&g);
    ASSERT_TRUE(vm != NULL);
    ASSERT_TRUE(st != NULL);

    uint32_t end0 = 0, end1 = 0;
    ASSERT_GE(brd_lex_vm_scan_row(vm, st, 0, (const uint8_t *)"<<<LABEL\n", 9,
                                 8, BRD_LEX_VM_DOC_START, NULL, 0, NULL,
                                 &end0), 0);
    ASSERT_GE(brd_lex_vm_scan_row(vm, st, end0, (const uint8_t *)"LABEL\n", 6,
                                 5, BRD_LEX_VM_DOC_END, NULL, 0, NULL, &end1),
              0);
    ASSERT_TRUE(end0 != 0);
    ASSERT_EQ(end0, end1);
    brd_lex_vm_stacks_free(st);
    brd_lex_vm_free(vm);
}

UTEST(lex_a_stacks, heredoc_label_too_long)
{
    BrdLexVmMask masks[2];
    BrdLexVmIns ins[12];
    BrdLexVmProg progs[2];
    BrdLexVmRule rules[1];
    BrdLexVmState states[2];
    BrdLexVmGrammar g;
    heredoc_grammar(&g, ins, progs, masks, rules, states, 1, 1);
    BrdLexVm *vm = brd_lex_vm_new(&g);
    BrdLexVmStacks *st = brd_lex_vm_stacks_new(&g);
    ASSERT_TRUE(vm != NULL);
    ASSERT_TRUE(st != NULL);

    char open[320], close[320];
    memset(open, 'a', sizeof(open));
    memset(close, 'a', sizeof(close));
    memcpy(open, "<<<", 3);
    open[307] = '\n';
    close[307] = '\n';
    uint32_t end0 = 0, end1 = 0;
    ASSERT_GE(brd_lex_vm_scan_row(vm, st, 0, (const uint8_t *)open, 308, 307,
                                 BRD_LEX_VM_DOC_START, NULL, 0, NULL, &end0),
              0);
    ASSERT_GE(brd_lex_vm_scan_row(vm, st, end0, (const uint8_t *)close, 308,
                                 307, BRD_LEX_VM_DOC_END, NULL, 0, NULL,
                                 &end1), 0);
    ASSERT_TRUE(end0 != 0);
    ASSERT_EQ(end0, end1);
    brd_lex_vm_stacks_free(st);
    brd_lex_vm_free(vm);
}

UTEST(lex_a_vm, cap_limit_oom)
{
    BrdLexVmMask masks[1];
    memset(masks, 0, sizeof(masks));
    mask_set(&masks[0], 'a', 'a');
    BrdLexVmIns ins[7] = {
        { BRD_LEX_VM_OP_SAVE, 2, 0, 1, 0 },
        { BRD_LEX_VM_OP_CHAR, 0, 0, 2, 0 },
        { BRD_LEX_VM_OP_SAVE, 3, 0, 3, 0 },
        { BRD_LEX_VM_OP_SAVE, 4, 0, 4, 0 },
        { BRD_LEX_VM_OP_CHAR, 0, 0, 5, 0 },
        { BRD_LEX_VM_OP_SAVE, 5, 0, 6, 0 },
        { BRD_LEX_VM_OP_MATCH, 0, 0, 0, 0 },
    };
    BrdLexVmProg progs[1];
    memset(progs, 0, sizeof(progs));
    progs[0].start = 0;
    progs[0].len = 7;
    progs[0].accept = 6;
    progs[0].has_caps = 1;
    progs[0].cap_count = 4;
    prog_first(&progs[0], &masks[0]);
    BrdLexVmRule rules[1];
    memset(rules, 0, sizeof(rules));
    rules[0].prog = 0;
    rules[0].push = BRD_LEX_VM_NO_PUSH;
    rules[0].kind = 3;
    rules[0].flags = 2;
    BrdLexVmState states[1];
    memset(states, 0, sizeof(states));
    states[0].first = 0;
    states[0].count = 1;
    states[0].end_prog = -1;
    states[0].while_prog = -1;
    memcpy(states[0].fmask, masks[0].w, sizeof(states[0].fmask));
    memcpy(states[0].stopmask, masks[0].w, sizeof(states[0].stopmask));
    BrdLexVmGrammar g;
    mini_full(&g, ins, 7, progs, 1, masks, 1, rules, 1, states, 1, NULL, 0,
              0);
    BrdLexVm *vm = brd_lex_vm_new(&g);
    BrdLexVmStacks *st = brd_lex_vm_stacks_new(&g);
    ASSERT_TRUE(vm != NULL);
    ASSERT_TRUE(st != NULL);

    brd_lex_vm_debug_set_cap_limit(vm, 2);
    ASSERT_EQ(-1, match_all(vm, 0, "aa", -1, NULL));
    ASSERT_TRUE(brd_lex_vm_debug_cap_oom(vm));
    uint32_t end = 1;
    ASSERT_EQ(-1, brd_lex_vm_scan_row(vm, st, 0, (const uint8_t *)"aa\n", 3, 2,
                                     BRD_LEX_VM_DOC_START | BRD_LEX_VM_DOC_END,
                                     NULL, 0, NULL, &end));
    ASSERT_TRUE(brd_lex_vm_debug_cap_oom(vm));

    brd_lex_vm_debug_set_cap_limit(vm, 1u << 17);
    ASSERT_EQ(2, match_all(vm, 0, "aa", -1, NULL));
    ASSERT_FALSE(brd_lex_vm_debug_cap_oom(vm));
    brd_lex_vm_stacks_free(st);
    brd_lex_vm_free(vm);
}


UTEST(lex_a_flat, bol_after_first_line)
{
    const BrdLexVmGrammar *g = brd_lex_vm_grammar(BRD_LANG_INI);
    ASSERT_TRUE(g != NULL);
    BrdLexVm *vm = brd_lex_vm_new(g);
    ASSERT_TRUE(vm != NULL);
    const char *text = "[one]\n[two]\n";
    BrdLexVmSpan spans[64];
    bool overflow = false;
    int n = brd_lex_vm_text_flat(vm, (const uint8_t *)text,
                                (uint32_t)strlen(text), spans, 64,
                                &overflow);
    ASSERT_FALSE(overflow);
    ASSERT_EQ(BRD_LEX_K_PUNCT, kind_at(spans, n, 0));  /* [ of [one] */
    ASSERT_EQ(BRD_LEX_K_PUNCT, kind_at(spans, n, 6));  /* [ of [two] */
    brd_lex_vm_free(vm);
}

UTEST(lex_a_flat, latex_environment_body_plain)
{
    const BrdLexVmGrammar *g = brd_lex_vm_grammar(BRD_LANG_LATEX);
    ASSERT_TRUE(g != NULL);
    BrdLexVm *vm = brd_lex_vm_new(g);
    ASSERT_TRUE(vm != NULL);
    const char *text =
        "\\begin{itemize}\n"
        "  plain text\n"
        "\\end{itemize}\n";
    BrdLexVmSpan spans[256];
    bool overflow = false;
    int n = brd_lex_vm_text_flat(vm, (const uint8_t *)text,
                                (uint32_t)strlen(text), spans, 256,
                                &overflow);
    ASSERT_FALSE(overflow);
    ASSERT_TRUE(n > 0);
    EXPECT_EQ(BRD_LEX_K_FUNCTION, kind_at(spans, n, 1));      /* begin */
    uint32_t end_cmd = (uint32_t)(strstr(text, "\\end") - text);
    EXPECT_EQ(BRD_LEX_K_FUNCTION, kind_at(spans, n, end_cmd + 1));
    uint32_t plain = (uint32_t)(strstr(text, "plain text") - text);
    EXPECT_EQ(0, kind_at(spans, n, plain));
    brd_lex_vm_free(vm);
}

UTEST(lex_a_flat, nested_html)
{
    const BrdLexVmGrammar *g = brd_lex_vm_grammar(BRD_LANG_HTML);
    ASSERT_TRUE(g != NULL);
    BrdLexVm *vm = brd_lex_vm_new(g);
    ASSERT_TRUE(vm != NULL);

    const char *script = "<script>var x = 1;</script>";
    BrdLexVmSpan spans[128];
    bool overflow = false;
    int n = brd_lex_vm_line_flat(vm, (const uint8_t *)script,
                                (uint32_t)strlen(script), spans, 128,
                                &overflow);
    ASSERT_FALSE(overflow);
    ASSERT_EQ(BRD_LEX_K_TAG, kind_at(spans, n, 1));       /* script */
    ASSERT_TRUE(kind_at(spans, n, 9) != 0);               /* var    */
    ASSERT_EQ(BRD_LEX_K_NUMBER, kind_at(spans, n, 16));   /* 1      */
    ASSERT_EQ(BRD_LEX_K_TAG, kind_at(spans, n, 20));      /* </script */

    const char *style = "<style>a { color: red; }</style>";
    n = brd_lex_vm_line_flat(vm, (const uint8_t *)style,
                            (uint32_t)strlen(style), spans, 128, &overflow);
    ASSERT_FALSE(overflow);
    ASSERT_EQ(BRD_LEX_K_TAG, kind_at(spans, n, 1));       /* style  */
    ASSERT_TRUE(kind_at(spans, n, 12) != 0);              /* color  */
    ASSERT_EQ(BRD_LEX_K_PUNCT, kind_at(spans, n, 21));   /* ;      */
    brd_lex_vm_free(vm);
}

UTEST(lex_a_flat, nested_php_xml)
{
    static const struct {
        BrdLang lang;
        const char *text;
        uint32_t off;
        int kind;
    } cases[] = {
        { BRD_LANG_PHP, "<div><?php $x = 1; ?></div>", 1, BRD_LEX_K_TAG },
        { BRD_LANG_PHP, "<div><?php $x = 1; ?></div>", 12, BRD_LEX_K_VARIABLE },
        { BRD_LANG_PHP, "<div><?php $x = 1; ?></div>", 16, BRD_LEX_K_NUMBER },
        { BRD_LANG_PHP, "<div><?php $x = 1; ?></div>", 23, BRD_LEX_K_TAG },
        { BRD_LANG_XML, "<root><![CDATA[<x>]]></root>", 1, BRD_LEX_K_TAG },
        { BRD_LANG_XML, "<root><![CDATA[<x>]]></root>", 15, BRD_LEX_K_STRING },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        const BrdLexVmGrammar *g = brd_lex_vm_grammar(cases[i].lang);
        ASSERT_TRUE(g != NULL);
        BrdLexVm *vm = brd_lex_vm_new(g);
        ASSERT_TRUE(vm != NULL);
        BrdLexVmSpan spans[128];
        bool overflow = false;
        int n = brd_lex_vm_line_flat(vm, (const uint8_t *)cases[i].text,
                                    (uint32_t)strlen(cases[i].text), spans,
                                    128, &overflow);
        ASSERT_FALSE(overflow);
        ASSERT_EQ(cases[i].kind, kind_at(spans, n, cases[i].off));
        brd_lex_vm_free(vm);
    }
}

/* assets/3_in_1.php regression: inside a .php file the html root embeds JS,
 * so a quoted regexp under <script> must stay a regexp instead of opening a
 * string that swallows the rest of the line. */
UTEST(lex_a_flat, php_embedded_js_regexp)
{
    static const char k_text[] = "<script>var r = /\"/g; x = foo;</script>";
    static const struct {
        uint32_t off;
        int kind;
    } cases[] = {
        { 17, BRD_LEX_K_STRING },    /* the quote inside the regexp */
        { 27, BRD_LEX_K_VARIABLE },  /* foo after the regexp, not a string */
    };
    const BrdLexVmGrammar *g = brd_lex_vm_grammar(BRD_LANG_PHP);
    ASSERT_TRUE(g != NULL);
    BrdLexVm *vm = brd_lex_vm_new(g);
    ASSERT_TRUE(vm != NULL);
    BrdLexVmSpan spans[128];
    bool overflow = false;
    int n = brd_lex_vm_line_flat(vm, (const uint8_t *)k_text,
                                (uint32_t)strlen(k_text), spans, 128,
                                &overflow);
    ASSERT_FALSE(overflow);
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
        ASSERT_EQ(cases[i].kind, kind_at(spans, n, cases[i].off));
    brd_lex_vm_free(vm);
}

UTEST(lex_a_flat, nested_markdown_fences)
{
    const BrdLexVmGrammar *g = brd_lex_vm_grammar(BRD_LANG_MD);
    ASSERT_TRUE(g != NULL);
    BrdLexVm *vm = brd_lex_vm_new(g);
    ASSERT_TRUE(vm != NULL);
    BrdLexVmSpan spans[512];
    bool overflow = false;

    const char *json = "```json\n{\"a\": 1}\n```\n";
    int n = brd_lex_vm_text_flat(vm, (const uint8_t *)json,
                                (uint32_t)strlen(json), spans, 512,
                                &overflow);
    ASSERT_FALSE(overflow);
    ASSERT_EQ(BRD_LEX_K_PUNCT, kind_at(spans, n, 0));     /* ```    */
    ASSERT_EQ(BRD_LEX_K_PUNCT, kind_at(spans, n, 9));     /* "      */
    ASSERT_EQ(BRD_LEX_K_TYPE, kind_at(spans, n, 10));     /* a      */
    ASSERT_EQ(BRD_LEX_K_NUMBER, kind_at(spans, n, 14));   /* 1      */
    ASSERT_EQ(BRD_LEX_K_PUNCT, kind_at(spans, n, 17));    /* ```    */

    const char *plain = "```nosuch\nplain text\n```\n";
    n = brd_lex_vm_text_flat(vm, (const uint8_t *)plain,
                            (uint32_t)strlen(plain), spans, 512, &overflow);
    ASSERT_FALSE(overflow);
    ASSERT_EQ(BRD_LEX_K_MARKUP, kind_at(spans, n, 10));    /* plain  */
    ASSERT_EQ(BRD_LEX_K_MARKUP, kind_at(spans, n, 16));    /* text   */

    const char *script = "<script>\nvar x = 1;\n</script>\n";
    const BrdLexVmGrammar *hg = brd_lex_vm_grammar(BRD_LANG_HTML);
    ASSERT_TRUE(hg != NULL);
    BrdLexVm *hvm = brd_lex_vm_new(hg);
    ASSERT_TRUE(hvm != NULL);
    n = brd_lex_vm_text_flat(hvm, (const uint8_t *)script,
                            (uint32_t)strlen(script), spans, 512, &overflow);
    ASSERT_FALSE(overflow);
    ASSERT_TRUE(kind_at(spans, n, 10) != 0);               /* var    */
    brd_lex_vm_free(hvm);

    const char *link = "Inline: [Example](https://example.com)\n";
    n = brd_lex_vm_text_flat(vm, (const uint8_t *)link,
                            (uint32_t)strlen(link), spans, 512, &overflow);
    ASSERT_FALSE(overflow);
    ASSERT_EQ(BRD_LEX_K_VARIABLE, kind_at(spans, n, 9));  /* Example, link title */
    brd_lex_vm_free(vm);
}

static void md_fence_family_case(int *utest_result)
{
    static const char text[] =
        "# H\n"
        "\n"
        "  ```json\n"
        "  {\"a\": 1}\n"
        "  ```\n"
        "\n"
        "~~~yaml\n"
        "k: v\n"
        "~~~\n"
        "\n"
        "```C#\n"
        "var x = 1;\n"
        "```\n"
        "\n"
        "```css.erb\n"
        "a {}\n"
        "```\n"
        "\n"
        "```{.python}\n"
        "x = 1\n"
        "```\n"
        "\n"
        "````\n"
        "plain\n"
        "````\n"
        "\n"
        "```nosuch foo=1\n"
        "unknown\n"
        "```\n"
        "\n"
        "```json `bad`\n"
        "not a fence\n"
        "```\n"
        "\n"
        "text **bold** and `code`\n";
    const BrdLexVmGrammar *g = brd_lex_vm_grammar(BRD_LANG_MD);
    ASSERT_TRUE(g != NULL);
    enum { CAP = 4096 };
    static BrdLexVmSpan fast[CAP], slow[CAP];
    bool overflow = false;

    brd_lex_vm_debug_set_fence(true);
    BrdLexVm *vm = brd_lex_vm_new(g);
    ASSERT_TRUE(vm != NULL);
    int nf = brd_lex_vm_text_flat(vm, (const uint8_t *)text,
                                  (uint32_t)strlen(text), fast, CAP,
                                  &overflow);
    ASSERT_FALSE(overflow);
    ASSERT_TRUE(brd_lex_vm_debug_fence_hits() > 0);
    brd_lex_vm_free(vm);

    brd_lex_vm_debug_set_fence(false);
    vm = brd_lex_vm_new(g);
    ASSERT_TRUE(vm != NULL);
    int ns = brd_lex_vm_text_flat(vm, (const uint8_t *)text,
                                  (uint32_t)strlen(text), slow, CAP,
                                  &overflow);
    ASSERT_FALSE(overflow);
    brd_lex_vm_free(vm);
    brd_lex_vm_debug_set_fence(true);

    ASSERT_EQ(nf, ns);
    for (int i = 0; i < nf; i++) {
        ASSERT_EQ(fast[i].start, slow[i].start);
        ASSERT_EQ(fast[i].end, slow[i].end);
        ASSERT_EQ(fast[i].kind, slow[i].kind);
    }
}

UTEST(lex_a_flat, md_fence_family_preserves_spans)
{
    md_fence_family_case(utest_result);
    brd_lex_vm_debug_set_fence(true);
}

UTEST(lex_a_flat, md_frontmatter_document_anchors)
{
    static const char text[] =
        "---\n"
        "title: probe\n"
        "---\n"
        "# H1\n"
        "\n"
        "---\n"
        "\n"
        "## H2\n";
    const BrdLexVmGrammar *g = brd_lex_vm_grammar(BRD_LANG_MD);
    ASSERT_TRUE(g != NULL);
    BrdLexVm *vm = brd_lex_vm_new(g);
    ASSERT_TRUE(vm != NULL);
    BrdLexVmSpan spans[512];
    bool overflow = false;
    int n = brd_lex_vm_text_flat(vm, (const uint8_t *)text,
                                (uint32_t)strlen(text), spans, 512,
                                &overflow);
    ASSERT_FALSE(overflow);
    ASSERT_TRUE(kind_at(spans, n, 4) != 0);
    ASSERT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 24));
    ASSERT_EQ(0, kind_at(spans, n, 28));
    ASSERT_EQ(BRD_LEX_K_KEYWORD, kind_at(spans, n, 36));
    brd_lex_vm_free(vm);
}

UTEST(lex_a_flat, grammar_invalid_class)
{
    static const struct {
        BrdLang lang;
        const char *text;
        uint32_t at;
    } cases[] = {
        { BRD_LANG_JSON, "{\"a\": 1 x}\n", 8 },
        { BRD_LANG_JSON, "{\"a\": \"\\q\"}\n", 7 },
        { BRD_LANG_HTML, "<div class==x>\n", 11 },
        { BRD_LANG_HTML, "a < b\n", 2 },
        { BRD_LANG_XML, "<root>&</root>\n", 6 },
        { BRD_LANG_XML, "<r a=\"x & y\"/>\n", 8 },
    };
    BrdLexVmSpan spans[512];
    bool overflow = false;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        const BrdLexVmGrammar *g = brd_lex_vm_grammar(cases[i].lang);
        ASSERT_TRUE(g != NULL);
        BrdLexVm *vm = brd_lex_vm_new(g);
        ASSERT_TRUE(vm != NULL);
        int n = brd_lex_vm_text_flat(vm, (const uint8_t *)cases[i].text,
                                     (uint32_t)strlen(cases[i].text), spans,
                                     512, &overflow);
        ASSERT_FALSE(overflow);
        ASSERT_EQ(BRD_LEX_K_INVALID, kind_at(spans, n, cases[i].at));
        brd_lex_vm_free(vm);
    }

    const char *ok = "<r>&amp;</r>\n";
    const BrdLexVmGrammar *g = brd_lex_vm_grammar(BRD_LANG_XML);
    BrdLexVm *vm = brd_lex_vm_new(g);
    ASSERT_TRUE(vm != NULL);
    int n = brd_lex_vm_text_flat(vm, (const uint8_t *)ok, (uint32_t)strlen(ok),
                                 spans, 512, &overflow);
    ASSERT_FALSE(overflow);
    ASSERT_EQ(BRD_LEX_K_CONST, kind_at(spans, n, 4));
    brd_lex_vm_free(vm);
}

UTEST(lex_a_flat, json_background_spaces)
{
    const BrdLexVmGrammar *g = brd_lex_vm_grammar(BRD_LANG_JSON);
    ASSERT_TRUE(g != NULL);
    BrdLexVm *vm = brd_lex_vm_new(g);
    ASSERT_TRUE(vm != NULL);
    const char *line = "{\"a\": \"x y\"}";
    BrdLexVmSpan spans[128];
    bool overflow = false;
    int n = brd_lex_vm_line_flat(vm, (const uint8_t *)line,
                                (uint32_t)strlen(line), spans, 128,
                                &overflow);
    ASSERT_FALSE(overflow);
    ASSERT_TRUE(n > 0);
    ASSERT_EQ(0, kind_at(spans, n, 5));
    ASSERT_EQ(2, kind_at(spans, n, 8));
    ASSERT_EQ(6, kind_at(spans, n, 2));
    ASSERT_EQ(9, kind_at(spans, n, 1));
    brd_lex_vm_free(vm);
}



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
    const BrdLexVmGrammar *g = brd_lex_vm_grammar(lang);
    ASSERT_TRUE(g != NULL);
    BrdLexVm *vm = brd_lex_vm_new(g);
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

    enum { SPAN_CAP = 65536 };
    BrdLexVmSpan *spans = (BrdLexVmSpan *)malloc(sizeof(BrdLexVmSpan) * SPAN_CAP);
    ASSERT_TRUE(spans != NULL);
    bool overflow = false;
    int nspans = brd_lex_vm_text_flat(vm, doc, off, spans, SPAN_CAP, &overflow);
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
    brd_lex_vm_free(vm);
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

typedef struct {
    BrdLang lang;
    const char *fixture;
} GoldFixture;

static const GoldFixture k_gold_fixtures[] = {
    { BRD_LANG_JSON, "json_small" },
    { BRD_LANG_INI, "ini_small" },
    { BRD_LANG_BAT, "batch" },
    { BRD_LANG_HTML, "html_small" },
    { BRD_LANG_HTML, "html" },
    { BRD_LANG_JS, "javascript" },
    { BRD_LANG_CSS, "css" },
    { BRD_LANG_XML, "xml_small" },
    { BRD_LANG_MD, "markdown" },
    { BRD_LANG_PHP, "php" },
    { BRD_LANG_TS, "ts" },
    { BRD_LANG_CS, "cs" },
    { BRD_LANG_PS, "ps" },
    { BRD_LANG_YAML, "yaml" },
    { BRD_LANG_SHADERLAB, "shaderlab" },
    { BRD_LANG_HLSL, "hlsl" },
    { BRD_LANG_HAXE, "haxe" },
    { BRD_LANG_AS3, "as3" },
    { BRD_LANG_CPP, "cpp" },
    { BRD_LANG_CPP, "c_sample" },
    { BRD_LANG_PYTHON, "python" },
    { BRD_LANG_REG, "reg_small" },
    { BRD_LANG_CMAKE, "cmake_small" },
    { BRD_LANG_SH, "sh" },
    { BRD_LANG_SWIFT, "swift" },
    { BRD_LANG_DIFF, "diff" },
    { BRD_LANG_GIT_COMMIT, "git_commit" },
    { BRD_LANG_GIT_REBASE, "git_rebase" },
    { BRD_LANG_DOCKER, "docker" },
    { BRD_LANG_MAKE, "make" },
    { BRD_LANG_SYSTEMVERILOG, "systemverilog" },
    { BRD_LANG_TCL, "tcl" },
    { BRD_LANG_LATEX, "latex" },
};

UTEST(lex_a_golden, coverage)
{
    enum { NFIX = (int)(sizeof(k_gold_fixtures) / sizeof(k_gold_fixtures[0])) };
    for (int lang = 0; lang < BRD_LANG_COUNT; lang++) {
        if (!brd_lex_vm_grammar((BrdLang)lang)) continue;
        int found = 0;
        for (int i = 0; i < NFIX; i++)
            if (k_gold_fixtures[i].lang == (BrdLang)lang) found = 1;
        ASSERT_TRUE_MSG(found, brd_lang_name((BrdLang)lang));
    }
    for (int i = 0; i < NFIX; i++) {
        ASSERT_TRUE(brd_lex_vm_grammar(k_gold_fixtures[i].lang) != NULL);
        char path[512];
        snprintf(path, sizeof(path), "%s/lex_a/%s.gold",
                 BRED4_TEST_ASSETS_DIR, k_gold_fixtures[i].fixture);
        FILE *f = fopen(path, "r");
        ASSERT_TRUE_MSG(f != NULL, path);
        fclose(f);
    }
}

UTEST(lex_a_golden, json)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_JSON, "json_small", &st);
    gold_report("json", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 99.5);
    ASSERT_TRUE(gold_class_pct(&st) >= 99.0);
}

UTEST(lex_a_golden, ini)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_INI, "ini_small", &st);
    gold_report("ini", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 99.0);
    ASSERT_TRUE(gold_class_pct(&st) >= 99.0);
}

UTEST(lex_a_golden, batch)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_BAT, "batch", &st);
    gold_report("batch", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 99.0);
    ASSERT_TRUE(gold_class_pct(&st) >= 98.5);
}

UTEST(lex_a_golden, html_small)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_HTML, "html_small", &st);
    gold_report("html_small", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 99.5);
    ASSERT_TRUE(gold_class_pct(&st) >= 94.0);
}

UTEST(lex_a_golden, html)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_HTML, "html", &st);
    gold_report("html", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 99.5);
    ASSERT_TRUE(gold_class_pct(&st) >= 94.0);
}

UTEST(lex_a_golden, javascript)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_JS, "javascript", &st);
    gold_report("javascript", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 99.0);
    ASSERT_TRUE(gold_class_pct(&st) >= 99.0);
}

UTEST(lex_a_golden, css)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_CSS, "css", &st);
    gold_report("css", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 99.0);
    ASSERT_TRUE(gold_class_pct(&st) >= 99.0);
}

UTEST(lex_a_golden, xml_small)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_XML, "xml_small", &st);
    gold_report("xml_small", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 99.5);
    ASSERT_TRUE(gold_class_pct(&st) >= 80.0);
}

UTEST(lex_a_golden, markdown)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_MD, "markdown", &st);
    gold_report("markdown", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 98.0);
    ASSERT_TRUE(gold_class_pct(&st) >= 90.0);
}

UTEST(lex_a_golden, php)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_PHP, "php", &st);
    gold_report("php", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 97.5);
    ASSERT_TRUE(gold_class_pct(&st) >= 95.0);
}

UTEST(lex_a_golden, ts)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_TS, "ts", &st);
    gold_report("ts", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 99.0);
    ASSERT_TRUE(gold_class_pct(&st) >= 99.0);
}

/* The C# grammar now compiles fully: unbounded lookbehind is line-bounded,
 * capture patterns are re-tokenized, and zero-width \G begins retry at the
 * same position.  The fixture matches the oracle byte for byte. */
UTEST(lex_a_golden, cs)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_CS, "cs", &st);
    gold_report("cs", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 99.5);
    ASSERT_TRUE(gold_class_pct(&st) >= 99.0);
}

UTEST(lex_a_golden, ps)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_PS, "ps", &st);
    gold_report("ps", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 99.0);
    ASSERT_TRUE(gold_class_pct(&st) >= 98.0);
}

UTEST(lex_a_golden, yaml)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_YAML, "yaml", &st);
    gold_report("yaml", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 99.5);
    ASSERT_TRUE(gold_class_pct(&st) >= 99.0);
}

UTEST(lex_a_golden, shaderlab)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_SHADERLAB, "shaderlab", &st);
    gold_report("shaderlab", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 99.5);
    ASSERT_TRUE(gold_class_pct(&st) >= 99.0);
}

UTEST(lex_a_golden, hlsl)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_HLSL, "hlsl", &st);
    gold_report("hlsl", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 99.5);
    ASSERT_TRUE(gold_class_pct(&st) >= 99.0);
}

UTEST(lex_a_golden, haxe)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_HAXE, "haxe", &st);
    gold_report("haxe", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 99.5);
    ASSERT_TRUE(gold_class_pct(&st) >= 99.0);
}

UTEST(lex_a_golden, as3)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_AS3, "as3", &st);
    gold_report("as3", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 99.5);
    ASSERT_TRUE(gold_class_pct(&st) >= 99.0);
}

UTEST(lex_a_golden, cpp)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_CPP, "cpp", &st);
    gold_report("cpp", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 99.0);
    ASSERT_TRUE(gold_class_pct(&st) >= 98.0);
}

UTEST(lex_a_golden, python)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_PYTHON, "python", &st);
    gold_report("python", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 99.0);
    ASSERT_TRUE(gold_class_pct(&st) >= 98.0);
}

/* Oracle is source.c while highlighting runs source.cpp; the gap is the
 * documented C-vs-C++ grammar delta, reproduced by the TextMate reference. */
UTEST(lex_a_golden, c_sample)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_CPP, "c_sample", &st);
    gold_report("c_sample", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 75.0);
    ASSERT_TRUE(gold_class_pct(&st) >= 95.0);
}

UTEST(lex_a_golden, reg)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_REG, "reg_small", &st);
    gold_report("reg", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 99.0);
    ASSERT_TRUE(gold_class_pct(&st) >= 99.0);
}

UTEST(lex_a_golden, cmake)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_CMAKE, "cmake_small", &st);
    gold_report("cmake", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 99.0);
    ASSERT_TRUE(gold_class_pct(&st) >= 99.0);
}

/* Heredoc delimiters and bodies stay plain: the VS Code grammar relies on
 * external backreferences the VM does not expand. */
UTEST(lex_a_golden, sh)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_SH, "sh", &st);
    gold_report("sh", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 99.0);
    ASSERT_TRUE(gold_class_pct(&st) >= 97.5);
}

/* The oracle resets meta.embedded.* scopes to plain, so interpolation
 * delimiters are string-coloured here and count as FP by construction. */
UTEST(lex_a_golden, swift)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_SWIFT, "swift", &st);
    gold_report("swift", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 98.0);
    ASSERT_TRUE(gold_class_pct(&st) >= 96.5);
}

/* git-rebase embeds the shell grammar for exec lines; the inherited
 * arithmetic_dollar gap is the same upstream miss as in sh. */
UTEST(lex_a_golden, diff)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_DIFF, "diff", &st);
    gold_report("diff", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 99.0);
    ASSERT_TRUE(gold_class_pct(&st) >= 98.0);
}

/* The commit summary keeps its own 50-column invalid hint the oracle
 * does not reproduce on this fixture (FP 18 on `& diff test`). */
UTEST(lex_a_golden, git_commit)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_GIT_COMMIT, "git_commit", &st);
    gold_report("git_commit", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 99.0);
    ASSERT_TRUE(gold_class_pct(&st) >= 99.0);
}

/* vscode-textmate leaves exec-line contents plain: the shell grammar
 * include inside match-captures does not resolve there. Our engine
 * applies it (richer colouring, FP only). */
UTEST(lex_a_golden, git_rebase)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_GIT_REBASE, "git_rebase", &st);
    gold_report("git_rebase", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 98.5);
    ASSERT_TRUE(gold_class_pct(&st) >= 99.0);
}

UTEST(lex_a_golden, docker)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_DOCKER, "docker", &st);
    gold_report("docker", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 99.0);
    ASSERT_TRUE(gold_class_pct(&st) >= 98.0);
}

UTEST(lex_a_golden, make)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_MAKE, "make", &st);
    gold_report("make", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 99.0);
    ASSERT_TRUE(gold_class_pct(&st) >= 98.0);
}

UTEST(lex_a_golden, systemverilog)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_SYSTEMVERILOG, "systemverilog", &st);
    gold_report("systemverilog", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 99.0);
    ASSERT_TRUE(gold_class_pct(&st) >= 98.0);
}

UTEST(lex_a_golden, tcl)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_TCL, "tcl", &st);
    gold_report("tcl", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 99.0);
    ASSERT_TRUE(gold_class_pct(&st) >= 98.0);
}

UTEST(lex_a_golden, latex)
{
    GoldStats st;
    gold_run(utest_result, BRD_LANG_LATEX, "latex", &st);
    gold_report("latex", &st);
    ASSERT_TRUE(gold_agree_pct(&st) >= 99.0);
    ASSERT_TRUE(gold_class_pct(&st) >= 98.0);
}

UTEST_MAIN();
