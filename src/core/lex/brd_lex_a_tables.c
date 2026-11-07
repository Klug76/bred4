#include "brd_lex_a_tables.h"

/* Generated per-language tables (tools/gen_lex_a.py). */
extern const BrdLexAGrammar brd_lex_a_json;
extern const BrdLexAGrammar brd_lex_a_ini;
extern const BrdLexAGrammar brd_lex_a_bat;
extern const BrdLexAGrammar brd_lex_a_csv;
extern const BrdLexAGrammar brd_lex_a_html;
extern const BrdLexAGrammar brd_lex_a_js;
extern const BrdLexAGrammar brd_lex_a_css;
extern const BrdLexAGrammar brd_lex_a_xml;
extern const BrdLexAGrammar brd_lex_a_md;
extern const BrdLexAGrammar brd_lex_a_php;

const BrdLexAGrammar *brd_lex_a_grammar(BrdLang lang)
{
    switch (lang) {
    case BRD_LANG_JSON: return &brd_lex_a_json;
    case BRD_LANG_INI:  return &brd_lex_a_ini;
    case BRD_LANG_BAT:  return &brd_lex_a_bat;
    case BRD_LANG_CSV:  return &brd_lex_a_csv;
    case BRD_LANG_HTML: return &brd_lex_a_html;
    case BRD_LANG_JS:   return &brd_lex_a_js;
    case BRD_LANG_CSS:  return &brd_lex_a_css;
    case BRD_LANG_XML:  return &brd_lex_a_xml;
    case BRD_LANG_MD:   return &brd_lex_a_md;
    case BRD_LANG_PHP:  return &brd_lex_a_php;
    default:            return NULL;
    }
}
