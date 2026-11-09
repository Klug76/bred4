#pragma once

#include "brd_lex.h"
#include "brd_lex_b.h"
#include "brd_lex_spans.h"
#include "brd_lex_vm.h"

/* Facade-owned document lexer: the shared span output plus both tiers.
 * Only brd_lex.c and brd_lex_a.c include this definition; the tier
 * modules take their sub-structs explicitly. */
struct BrdLex {
    BrdLang             lang;
    const BrdLexTable  *table;
    BrdLexB             b;
    BrdLexSpans         s;
    const BrdLexVmGrammar *a_g;
    BrdLexVm          *a_vm;
    BrdLexVmStacks      *a_st;
    uint32_t            a_scan_stack;
    uint32_t            a_old_valid_to;
    int                 a_next_row;
    int                 a_converge_max;
    bool                a_converge;
    uint32_t            a_pad_rows;
    uint8_t            *a_buf;
    uint32_t            a_buf_cap;
    bool                a_oom;
};
