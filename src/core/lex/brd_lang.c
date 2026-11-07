#include "brd_lang.h"
#include <stddef.h>

typedef struct {
    const char *ext;
    BrdLang     lang;
} ExtMap;

static const ExtMap k_ext[] = {
    { "json",       BRD_LANG_JSON },
    { "jsonc",      BRD_LANG_JSON },
    { "js",         BRD_LANG_JS },
    { "mjs",        BRD_LANG_JS },
    { "cjs",        BRD_LANG_JS },
    { "jsx",        BRD_LANG_JS },
    { "ts",         BRD_LANG_TS },
    { "mts",        BRD_LANG_TS },
    { "cts",        BRD_LANG_TS },
    { "tsx",        BRD_LANG_TS },
    { "css",        BRD_LANG_CSS },
    { "md",         BRD_LANG_MD },
    { "markdown",   BRD_LANG_MD },
    { "mdown",      BRD_LANG_MD },
    { "cs",         BRD_LANG_CS },
    { "ps1",        BRD_LANG_PS },
    { "psm1",       BRD_LANG_PS },
    { "psd1",       BRD_LANG_PS },
    { "html",       BRD_LANG_HTML },
    { "htm",        BRD_LANG_HTML },
    { "xhtml",      BRD_LANG_HTML },
    { "xml",        BRD_LANG_XML },
    { "xsl",        BRD_LANG_XML },
    { "xsd",        BRD_LANG_XML },
    { "ini",        BRD_LANG_INI },
    { "conf",       BRD_LANG_INI },
    { "properties", BRD_LANG_INI },
    { "bat",        BRD_LANG_BAT },
    { "cmd",        BRD_LANG_BAT },
    { "php",        BRD_LANG_PHP },
    { "php3",       BRD_LANG_PHP },
    { "php4",       BRD_LANG_PHP },
    { "php5",       BRD_LANG_PHP },
    { "phtml",      BRD_LANG_PHP },
    { "csv",        BRD_LANG_CSV },
};

static int ext_eq(const char *a, const char *b)
{
    while (*a && *b) {
        unsigned char ca = (unsigned char)*a++;
        unsigned char cb = (unsigned char)*b++;
        if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca + 32);
        if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb + 32);
        if (ca != cb) return 0;
    }
    return *a == 0 && *b == 0;
}

BrdLang brd_lang_from_path(const char *utf8_path)
{
    if (!utf8_path) return BRD_LANG_NONE;

    const char *base = utf8_path;
    for (const char *p = utf8_path; *p; p++)
        if (*p == '/' || *p == '\\') base = p + 1;

    const char *dot = NULL;
    for (const char *p = base; *p; p++)
        if (*p == '.') dot = p;
    if (!dot || dot[1] == 0) return BRD_LANG_NONE;

    const char *ext = dot + 1;
    for (size_t i = 0; i < sizeof(k_ext) / sizeof(k_ext[0]); i++)
        if (ext_eq(ext, k_ext[i].ext)) return k_ext[i].lang;
    return BRD_LANG_NONE;
}

const char *brd_lang_name(BrdLang lang)
{
    switch (lang) {
    case BRD_LANG_JSON: return "json";
    case BRD_LANG_JS:   return "js";
    case BRD_LANG_TS:   return "ts";
    case BRD_LANG_CSS:  return "css";
    case BRD_LANG_MD:   return "md";
    case BRD_LANG_CS:   return "cs";
    case BRD_LANG_PS:   return "ps";
    case BRD_LANG_HTML: return "html";
    case BRD_LANG_XML:  return "xml";
    case BRD_LANG_INI:  return "ini";
    case BRD_LANG_BAT:  return "bat";
    case BRD_LANG_CSV:  return "csv";
    case BRD_LANG_PHP:  return "php";
    default:            return "none";
    }
}
