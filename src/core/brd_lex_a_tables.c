#include "brd_lex_a_tables.h"

/* Generated per-language tables (tools/gen_lex_a.py). */
extern const BrdLexAGrammar brd_lex_a_json;
extern const BrdLexAGrammar brd_lex_a_ini;
extern const BrdLexAGrammar brd_lex_a_bat;
extern const BrdLexAGrammar brd_lex_a_csv;

const BrdLexAGrammar *brd_lex_a_grammar(BrdLang lang)
{
    switch (lang) {
    case BRD_LANG_JSON: return &brd_lex_a_json;
    case BRD_LANG_INI:  return &brd_lex_a_ini;
    case BRD_LANG_BAT:  return &brd_lex_a_bat;
    case BRD_LANG_CSV:  return &brd_lex_a_csv;
    default:            return NULL;
    }
}
