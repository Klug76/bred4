#pragma once

/*
 * brd_lang.h — file name to syntax language mapping.
 *
 * The mapping is extension based and intentionally small: the wave's
 * languages only. The platform owns manual selection and per-type
 * overrides; this layer answers "what does the name look like".
 */

typedef enum {
    BRD_LANG_NONE = 0,
    BRD_LANG_JSON,
    BRD_LANG_JS,
    BRD_LANG_TS,
    BRD_LANG_CSS,
    BRD_LANG_MD,
    BRD_LANG_CS,
    BRD_LANG_PS,
    BRD_LANG_HTML,
    BRD_LANG_XML,
    BRD_LANG_INI,
    BRD_LANG_BAT,
    BRD_LANG_CSV,
    BRD_LANG_PHP,
    BRD_LANG_COUNT
} BrdLang;

/* UTF-8 path or basename; returns BRD_LANG_NONE for unknown names. */
BrdLang brd_lang_from_path(const char *utf8_path);

const char *brd_lang_name(BrdLang lang);
