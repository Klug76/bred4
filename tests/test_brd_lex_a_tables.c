/*
 * tests/test_brd_lex_a_tables.c — structural validation of the tier-A
 * tables as reconstructed from the compressed blobs. The generator is the
 * only producer; this test guards the ABI indexes the VM will trust
 * blindly.
 */

#include "utest.h"
#include "core/lex/brd_lang.h"
#include "core/lex/brd_lex_vm_blob.h"
#include "core/lex/brd_lex_vm_tables.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>

static uint32_t low_kind(uint8_t k)
{
    return (uint32_t)(k & 0x7Fu);
}

static void check_grammar(int *utest_result, BrdLang lang, const char *name)
{
    const BrdLexVmGrammar *g = brd_lex_vm_grammar(lang);
    ASSERT_TRUE_MSG(g != NULL, name);
    ASSERT_TRUE(g->state_count > 0);
    ASSERT_TRUE(g->rule_count > 0);
    ASSERT_TRUE(g->prog_count > 0);
    ASSERT_TRUE(g->ins_count > 0);
    ASSERT_TRUE(g->mask_count > 0);
    ASSERT_TRUE(g->root_state < g->state_count);

    for (uint32_t i = 0; i < g->state_count; i++) {
        const BrdLexVmState *s = &g->states[i];
        ASSERT_TRUE((uint64_t)s->first + s->count <= g->rule_count);
        ASSERT_TRUE(s->end_prog == -1
                    || (uint32_t)s->end_prog < g->prog_count);
        ASSERT_TRUE(s->while_prog == -1
                    || (uint32_t)s->while_prog < g->prog_count);
        ASSERT_TRUE((uint64_t)s->end_map_off + s->end_map_count
                    <= g->capmap_count);
        ASSERT_TRUE((uint64_t)s->while_map_off + s->while_map_count
                    <= g->capmap_count);
        ASSERT_TRUE(s->end_kind <= 15);
        ASSERT_TRUE(s->base_kind <= 15 || s->base_kind == 0xFF);
        ASSERT_TRUE(s->end_last <= 1);
        ASSERT_TRUE((s->ext_mask >> 63) == 0);
    }

    for (uint32_t i = 0; i < g->rule_count; i++) {
        const BrdLexVmRule *r = &g->rules[i];
        ASSERT_TRUE(r->prog < g->prog_count);
        ASSERT_TRUE(r->push == BRD_LEX_VM_NO_PUSH || r->push < g->state_count);
        ASSERT_TRUE((uint64_t)r->cap_map_off + r->cap_map_count
                    <= g->capmap_count);
        ASSERT_TRUE(r->kind <= 15);
        ASSERT_TRUE((r->flags & ~BRD_LEX_VM_RULE_WS_RUN) <= 3);
    }

    for (uint32_t i = 0; i < g->capmap_count; i++) {
        const BrdLexVmCapMap *m = &g->capmaps[i];
        ASSERT_TRUE(m->slot < BRD_LEX_VM_MAX_SLOTS);
        ASSERT_TRUE(m->kind <= 15);
        ASSERT_TRUE(m->flags <= (BRD_LEX_VM_CAPMAP_WHOLE
                                 | BRD_LEX_VM_CAPMAP_SUBSTATE));
        if (m->flags & BRD_LEX_VM_CAPMAP_SUBSTATE)
            ASSERT_TRUE(m->sub_state < g->state_count);
    }

    for (uint32_t i = 0; i < g->prog_count; i++) {
        const BrdLexVmProg *p = &g->progs[i];
        uint32_t kind = low_kind(p->simple_kind);
        ASSERT_TRUE(kind <= 8);
        if (p->has_backref) ASSERT_TRUE(p->has_caps == 1);
        ASSERT_TRUE(p->last_mask_plus1 == 0
                    || p->last_mask_plus1 <= g->mask_count);

        /* Trie programs carry no bytecode: the VM matches them directly. */
        if (kind == 4) {
            ASSERT_TRUE(p->simple_arg < g->trie_prog_count);
            continue;
        }
        /* Fence-family programs are a table reference, no bytecode. */
        if (kind == 8) {
            ASSERT_TRUE(p->simple_arg < g->fence_family_count);
            ASSERT_TRUE(p->has_caps == 1);
            continue;
        }

        ASSERT_TRUE(p->len > 0);
        ASSERT_TRUE((uint64_t)p->start + p->len <= g->ins_count);
        ASSERT_TRUE(p->accept >= p->start);
        ASSERT_TRUE(p->accept < p->start + p->len);

        uint32_t end = p->start + p->len;
        for (uint32_t pc = p->start; pc < end; pc++) {
            const BrdLexVmIns *in = &g->ins[pc];
            ASSERT_TRUE(in->op >= BRD_LEX_VM_OP_CHAR);
            ASSERT_TRUE(in->op <= BRD_LEX_VM_OP_XML_EMPTY_TAG);
            switch (in->op) {
            case BRD_LEX_VM_OP_CHAR:
                ASSERT_TRUE((uint32_t)in->mask < g->mask_count);
                ASSERT_TRUE(in->a >= p->start && in->a < end);
                break;
            case BRD_LEX_VM_OP_SPLIT:
                ASSERT_TRUE(in->a >= p->start && in->a < end);
                ASSERT_TRUE(in->b >= p->start && in->b < end);
                break;
            case BRD_LEX_VM_OP_JMP:
                ASSERT_TRUE(in->a >= p->start && in->a < end);
                break;
            case BRD_LEX_VM_OP_ASSERT:
                ASSERT_TRUE(in->arg >= BRD_LEX_VM_AS_BOL);
                ASSERT_TRUE(in->arg <= BRD_LEX_VM_AS_GSTART);
                ASSERT_TRUE(in->a >= p->start && in->a < end);
                break;
            case BRD_LEX_VM_OP_LOOK:
                ASSERT_TRUE(in->arg <= 4);
                ASSERT_TRUE(in->a < g->prog_count);
                ASSERT_TRUE(in->b >= p->start && in->b < end);
                break;
            case BRD_LEX_VM_OP_MATCH:
                break;
            case BRD_LEX_VM_OP_SAVE:
                ASSERT_TRUE(in->arg < BRD_LEX_VM_MAX_SLOTS);
                ASSERT_TRUE(in->a >= p->start && in->a < end);
                break;
            case BRD_LEX_VM_OP_BACKREF:
                ASSERT_TRUE(in->arg < BRD_LEX_VM_MAX_SLOTS);
                ASSERT_TRUE(in->mask <= 1);
                ASSERT_TRUE(in->a >= p->start && in->a < end);
                break;
            case BRD_LEX_VM_OP_LOOK_SIMPLE: {
                ASSERT_TRUE(in->mask <= 3);
                ASSERT_TRUE(((in->a >> 20) & 0x3FFu) < g->mask_count);
                ASSERT_TRUE(((in->a >> 10) & 0x3FFu) < g->mask_count);
                ASSERT_TRUE((in->a & 0x3FFu) < g->mask_count);
                ASSERT_TRUE(in->b >= p->start && in->b < end);
                break;
            }
            case BRD_LEX_VM_OP_LOOK_SET:
                ASSERT_TRUE((uint32_t)in->mask < g->lbset_count);
                ASSERT_TRUE(in->b >= p->start && in->b < end);
                break;
            case BRD_LEX_VM_OP_XML_EMPTY_TAG:
                ASSERT_TRUE((uint32_t)in->arg * 2u + 1u
                            < (uint32_t)BRD_LEX_VM_MAX_SLOTS);
                ASSERT_TRUE(in->a >= p->start && in->a < end);
                break;
            default:
                ASSERT_TRUE(in->op == 0);
                break;
            }
        }

        uint32_t kind2 = low_kind(p->simple_kind);
        if (kind2 == 1)
            ASSERT_TRUE(p->simple_arg < g->str_count);
        else if (kind2 == 2 || kind2 == 3)
            ASSERT_TRUE(p->simple_arg < g->mask_count);
        else if (kind2 == 4)
            ASSERT_TRUE(p->simple_arg < g->trie_prog_count);
    }

    if (g->str_count) {
        ASSERT_TRUE(g->str_offs != NULL);
        ASSERT_TRUE(g->str_lens != NULL);
        for (uint32_t i = 0; i < g->str_count; i++)
            ASSERT_TRUE((uint64_t)g->str_offs[i] + g->str_lens[i]
                        <= g->str_data_len);
    }

    for (uint32_t i = 0; i < g->lbset_count; i++) {
        const BrdLexVmLbSet *s = &g->lbsets[i];
        uint32_t count = s->alt_count & 0x7FFFu;
        ASSERT_TRUE((uint64_t)s->alt_first + count <= g->lbalt_count);
        if (!(s->alt_count & 0x8000u))
            ASSERT_TRUE((uint32_t)s->tail_mask < g->mask_count);
    }
    for (uint32_t i = 0; i < g->lbalt_count; i++) {
        const BrdLexVmLbAlt *a = &g->lbalts[i];
        ASSERT_TRUE(a->width <= 16);
        ASSERT_TRUE((uint64_t)a->mask_first + a->width <= g->lbmask_count);
        ASSERT_TRUE(a->anchor == 0xFF || a->anchor <= a->width);
    }
    for (uint32_t i = 0; i < g->lbmask_count; i++)
        ASSERT_TRUE((uint32_t)g->lbmask_ids[i] < g->mask_count);

    for (uint32_t i = 0; i < g->trie_count; i++) {
        const BrdLexVmTrie *t = &g->tries[i];
        ASSERT_TRUE((uint64_t)t->node_first + t->node_count
                    <= g->trie_node_count);
        ASSERT_TRUE((uint64_t)t->edge_first + t->edge_count
                    <= g->trie_edge_count);
        ASSERT_TRUE((uint64_t)t->word_first + t->word_count
                    <= g->trie_word_count);
        ASSERT_TRUE(t->root < t->node_count);
    }
    for (uint32_t i = 0; i < g->trie_node_count; i++) {
        const BrdLexVmTrieNode *n = &g->trie_nodes[i];
        ASSERT_TRUE((uint64_t)n->edge_first + n->edge_count
                    <= g->trie_edge_count);
        ASSERT_TRUE((uint32_t)n->word_id <= g->trie_word_count);
    }
    for (uint32_t i = 0; i < g->trie_edge_count; i++)
        ASSERT_TRUE(g->trie_edges[i].child < g->trie_node_count);
    for (uint32_t i = 0; i < g->trie_prog_count; i++) {
        const BrdLexVmTrieProg *tp = &g->trie_progs[i];
        ASSERT_TRUE(tp->trie < g->trie_count);
        ASSERT_TRUE(tp->lbset == UINT32_MAX || tp->lbset < g->lbset_count);
        ASSERT_TRUE(tp->tail_mask == UINT32_MAX
                    || tp->tail_mask < g->mask_count);
        ASSERT_TRUE(tp->flags <= 127);
    }
    for (uint32_t i = 0; i < g->xml_begin_count; i++) {
        const BrdLexVmXmlBegin *x = &g->xml_begin[i];
        ASSERT_TRUE(x->g1 == 0xFF || x->g1 < BRD_LEX_VM_MAX_SLOTS);
        ASSERT_TRUE(x->g2 == 0xFF || x->g2 < BRD_LEX_VM_MAX_SLOTS);
        ASSERT_TRUE(x->g3 == 0xFF || x->g3 < BRD_LEX_VM_MAX_SLOTS);
        ASSERT_TRUE(x->g4 == 0xFF || x->g4 < BRD_LEX_VM_MAX_SLOTS);
        ASSERT_TRUE(x->g5 == 0xFF || x->g5 < BRD_LEX_VM_MAX_SLOTS);
    }
    for (uint32_t i = 0; i < g->fence_family_count; i++) {
        const BrdLexVmFenceFamily *f = &g->fence_families[i];
        ASSERT_TRUE(f->rule_count > 0);
        ASSERT_TRUE((uint64_t)f->rule_first + f->rule_count <= g->rule_count);
        ASSERT_TRUE(f->trie < g->trie_count);
        ASSERT_TRUE((uint64_t)f->special_first + f->special_count
                    <= g->fence_special_count);
        ASSERT_TRUE(f->ws_mask < g->mask_count);
        ASSERT_TRUE(f->tail_mask < g->mask_count);
        ASSERT_TRUE(f->forbid_mask < g->mask_count);
        ASSERT_TRUE(f->indent_slot > 0
                    && f->indent_slot < BRD_LEX_VM_MAX_CAPS);
        ASSERT_TRUE(f->fence_slot > 0 && f->fence_slot < BRD_LEX_VM_MAX_CAPS);
        ASSERT_TRUE(f->fence_a != f->fence_b);
        ASSERT_TRUE(f->min_fence >= 1);
        ASSERT_TRUE(f->unknown_off == 0xFFFF || f->unknown_off < f->rule_count);
        ASSERT_TRUE(f->orig_prog < g->prog_count);
        ASSERT_TRUE(low_kind(g->progs[g->rules[f->rule_first].prog].simple_kind)
                    == 8);
        for (uint32_t w = 0; w < g->tries[f->trie].word_count; w++) {
            uint32_t wi = g->tries[f->trie].word_first + w;
            ASSERT_TRUE(g->trie_words[wi].payload < f->rule_count);
        }
    }
    for (uint32_t i = 0; i < g->fence_special_count; i++) {
        const BrdLexVmFenceSpecial *s = &g->fence_specials[i];
        ASSERT_TRUE((uint64_t)s->gate_off + s->gate_len <= g->str_data_len);
        ASSERT_TRUE(s->need_len >= 1);
    }
}

UTEST(lex_a_tables, json)
{
    check_grammar(utest_result, BRD_LANG_JSON, "json");
}

UTEST(lex_a_tables, ini)
{
    check_grammar(utest_result, BRD_LANG_INI, "ini");
}

UTEST(lex_a_tables, bat)
{
    check_grammar(utest_result, BRD_LANG_BAT, "bat");
}

UTEST(lex_a_tables, html)
{
    check_grammar(utest_result, BRD_LANG_HTML, "html");
}

UTEST(lex_a_tables, js)
{
    check_grammar(utest_result, BRD_LANG_JS, "js");
}

UTEST(lex_a_tables, css)
{
    check_grammar(utest_result, BRD_LANG_CSS, "css");
}

UTEST(lex_a_tables, xml)
{
    check_grammar(utest_result, BRD_LANG_XML, "xml");
}

UTEST(lex_a_tables, markdown)
{
    check_grammar(utest_result, BRD_LANG_MD, "md");
}

UTEST(lex_a_tables, php)
{
    check_grammar(utest_result, BRD_LANG_PHP, "php");
}

UTEST(lex_a_tables, ts)
{
    check_grammar(utest_result, BRD_LANG_TS, "ts");
}

UTEST(lex_a_tables, cs)
{
    check_grammar(utest_result, BRD_LANG_CS, "cs");
}

UTEST(lex_a_tables, ps)
{
    check_grammar(utest_result, BRD_LANG_PS, "ps");
}

UTEST(lex_a_tables, yaml)
{
    check_grammar(utest_result, BRD_LANG_YAML, "yaml");
}

UTEST(lex_a_tables, shaderlab)
{
    check_grammar(utest_result, BRD_LANG_SHADERLAB, "shaderlab");
}

UTEST(lex_a_tables, hlsl)
{
    check_grammar(utest_result, BRD_LANG_HLSL, "hlsl");
}

UTEST(lex_a_tables, haxe)
{
    check_grammar(utest_result, BRD_LANG_HAXE, "haxe");
}

UTEST(lex_a_tables, as3)
{
    check_grammar(utest_result, BRD_LANG_AS3, "as3");
}

UTEST(lex_a_tables, cpp)
{
    check_grammar(utest_result, BRD_LANG_CPP, "cpp");
}

UTEST(lex_a_tables, python)
{
    check_grammar(utest_result, BRD_LANG_PYTHON, "python");
}

UTEST(lex_a_tables, reg)
{
    check_grammar(utest_result, BRD_LANG_REG, "reg");
}

UTEST(lex_a_tables, cmake)
{
    check_grammar(utest_result, BRD_LANG_CMAKE, "cmake");
}

UTEST(lex_a_tables, sh)
{
    check_grammar(utest_result, BRD_LANG_SH, "sh");
}

UTEST(lex_a_tables, swift)
{
    check_grammar(utest_result, BRD_LANG_SWIFT, "swift");
}

UTEST(lex_a_tables, diff)
{
    check_grammar(utest_result, BRD_LANG_DIFF, "diff");
}

UTEST(lex_a_tables, git_commit)
{
    check_grammar(utest_result, BRD_LANG_GIT_COMMIT, "git_commit");
}

UTEST(lex_a_tables, git_rebase)
{
    check_grammar(utest_result, BRD_LANG_GIT_REBASE, "git_rebase");
}

UTEST(lex_a_tables, docker)
{
    check_grammar(utest_result, BRD_LANG_DOCKER, "docker");
}

UTEST(lex_a_tables, make)
{
    check_grammar(utest_result, BRD_LANG_MAKE, "make");
}

UTEST(lex_a_tables, systemverilog)
{
    check_grammar(utest_result, BRD_LANG_SYSTEMVERILOG, "systemverilog");
}

UTEST(lex_a_tables, tcl)
{
    check_grammar(utest_result, BRD_LANG_TCL, "tcl");
}

UTEST(lex_a_tables, latex)
{
    check_grammar(utest_result, BRD_LANG_LATEX, "latex");
}

UTEST(lex_a_tables, unsupported_languages)
{
    static const BrdLang unsupported[] = {
        BRD_LANG_NONE,
        BRD_LANG_CSV,
        BRD_LANG_SCSV,
        BRD_LANG_TSV,
        BRD_LANG_WINSCP,
        BRD_LANG_NGINX,
        BRD_LANG_APACHE,
        BRD_LANG_SAMBA,
        BRD_LANG_SYSTEMD,
        BRD_LANG_SSH,
        BRD_LANG_SURFER,
        BRD_LANG_LSDYNA,
        BRD_LANG_LSPREPOST,
    };
    for (size_t i = 0; i < sizeof(unsupported) / sizeof(unsupported[0]); i++)
        ASSERT_TRUE(brd_lex_vm_grammar(unsupported[i]) == NULL);
}

UTEST(lex_a_tables, stable_registry)
{
    ASSERT_TRUE(brd_lex_vm_grammar(BRD_LANG_JSON)
                == brd_lex_vm_grammar(BRD_LANG_JSON));
    ASSERT_TRUE(brd_lex_vm_grammar(BRD_LANG_BAT)
                != brd_lex_vm_grammar(BRD_LANG_JSON));
}

#if defined(FLO_DEBUG_MODE) && FLO_DEBUG_MODE > 0
extern const BrdLexVmBlob brd_lex_vm_blob_json;

static BrdLexVmBlob g_fake_blob;

static const BrdLexVmBlob *fake_provider(BrdLang lang)
{
    (void)lang;
    return &g_fake_blob;
}

static void put_u16le(unsigned char *p, unsigned v)
{
    p[0] = (unsigned char)(v & 0xFFu);
    p[1] = (unsigned char)((v >> 8) & 0xFFu);
}

static void put_u32le(unsigned char *p, unsigned v)
{
    p[0] = (unsigned char)(v & 0xFFu);
    p[1] = (unsigned char)((v >> 8) & 0xFFu);
    p[2] = (unsigned char)((v >> 16) & 0xFFu);
    p[3] = (unsigned char)((v >> 24) & 0xFFu);
}

static size_t stored_block(unsigned char *dst, const unsigned char *src,
                           size_t n)
{
    dst[0] = 0x01;
    dst[1] = (unsigned char)(n & 0xFFu);
    dst[2] = (unsigned char)((n >> 8) & 0xFFu);
    dst[3] = (unsigned char)(~dst[1] & 0xFFu);
    dst[4] = (unsigned char)(~dst[2] & 0xFFu);
    memcpy(dst + 5, src, n);
    return n + 5;
}

UTEST(lex_a_tables, corrupt_blob_rejected)
{
    unsigned char img[172];
    unsigned char comp[177];
    size_t clen;

    ASSERT_TRUE(brd_lex_vm_grammar(BRD_LANG_JSON) != NULL);
    memset(img, 0, sizeof(img));
    put_u16le(img + 4, 1u);
    put_u16le(img + 6, 1u);
    put_u32le(img + 8, (unsigned)sizeof(img));
    clen = stored_block(comp, img, sizeof(img));
    g_fake_blob.data = comp;
    g_fake_blob.comp_size = (uint32_t)clen;
    g_fake_blob.raw_size = (uint32_t)sizeof(img);
    brd_lex_vm_debug_set_blob_provider(fake_provider);
    brd_lex_vm_debug_reset_cache();
    ASSERT_TRUE(brd_lex_vm_grammar(BRD_LANG_JSON) == NULL);
    brd_lex_vm_debug_set_blob_provider(NULL);
    brd_lex_vm_debug_reset_cache();
    ASSERT_TRUE(brd_lex_vm_grammar(BRD_LANG_JSON) != NULL);
}

UTEST(lex_a_tables, truncated_blob_rejected)
{
    ASSERT_TRUE(brd_lex_vm_grammar(BRD_LANG_JSON) != NULL);
    g_fake_blob = brd_lex_vm_blob_json;
    g_fake_blob.comp_size /= 2;
    brd_lex_vm_debug_set_blob_provider(fake_provider);
    brd_lex_vm_debug_reset_cache();
    ASSERT_TRUE(brd_lex_vm_grammar(BRD_LANG_JSON) == NULL);
    brd_lex_vm_debug_set_blob_provider(NULL);
    brd_lex_vm_debug_reset_cache();
    ASSERT_TRUE(brd_lex_vm_grammar(BRD_LANG_JSON) != NULL);
}

UTEST(lex_a_tables, size_mismatch_rejected)
{
    ASSERT_TRUE(brd_lex_vm_grammar(BRD_LANG_JSON) != NULL);
    g_fake_blob = brd_lex_vm_blob_json;
    g_fake_blob.raw_size += 1;
    brd_lex_vm_debug_set_blob_provider(fake_provider);
    brd_lex_vm_debug_reset_cache();
    ASSERT_TRUE(brd_lex_vm_grammar(BRD_LANG_JSON) == NULL);
    brd_lex_vm_debug_set_blob_provider(NULL);
    brd_lex_vm_debug_reset_cache();
    ASSERT_TRUE(brd_lex_vm_grammar(BRD_LANG_JSON) != NULL);
}

UTEST(lex_a_tables, reload_after_reset)
{
    const BrdLexVmGrammar *g1 = brd_lex_vm_grammar(BRD_LANG_MD);
    uint32_t ins;
    uint32_t states;
    const BrdLexVmGrammar *g2;

    ASSERT_TRUE(g1 != NULL);
    ins = g1->ins_count;
    states = g1->state_count;
    brd_lex_vm_debug_reset_cache();
    g2 = brd_lex_vm_grammar(BRD_LANG_MD);
    ASSERT_TRUE(g2 != NULL);
    ASSERT_TRUE(g2->ins_count == ins);
    ASSERT_TRUE(g2->state_count == states);
    ASSERT_TRUE(brd_lex_vm_grammar(BRD_LANG_MD) == g2);
}
#endif

UTEST_MAIN();
