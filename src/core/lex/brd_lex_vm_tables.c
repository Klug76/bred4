#include "brd_lex_vm_tables.h"

/* Generated per-language tables (tools/gen_lex_a.py). */
extern const BrdLexVmGrammar brd_lex_vm_json;
extern const BrdLexVmGrammar brd_lex_vm_ini;
extern const BrdLexVmGrammar brd_lex_vm_bat;
extern const BrdLexVmGrammar brd_lex_vm_csv;
extern const BrdLexVmGrammar brd_lex_vm_html;
extern const BrdLexVmGrammar brd_lex_vm_js;
extern const BrdLexVmGrammar brd_lex_vm_css;
extern const BrdLexVmGrammar brd_lex_vm_xml;
extern const BrdLexVmGrammar brd_lex_vm_md;
extern const BrdLexVmGrammar brd_lex_vm_php;

const BrdLexVmGrammar *brd_lex_vm_grammar(BrdLang lang)
{
    switch (lang) {
    case BRD_LANG_JSON: return &brd_lex_vm_json;
    case BRD_LANG_INI:  return &brd_lex_vm_ini;
    case BRD_LANG_BAT:  return &brd_lex_vm_bat;
    case BRD_LANG_CSV:  return &brd_lex_vm_csv;
    case BRD_LANG_HTML: return &brd_lex_vm_html;
    case BRD_LANG_JS:   return &brd_lex_vm_js;
    case BRD_LANG_CSS:  return &brd_lex_vm_css;
    case BRD_LANG_XML:  return &brd_lex_vm_xml;
    case BRD_LANG_MD:   return &brd_lex_vm_md;
    case BRD_LANG_PHP:  return &brd_lex_vm_php;
    default:            return NULL;
    }
}
