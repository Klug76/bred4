#pragma once
#include <stddef.h>
#include <stdint.h>

/*
 * brd_lang.h — file name / path / first line to syntax language mapping.
 *
 * The registry (extensions, exact file names, directory hints, first-line
 * prefixes) is generated from tools/langdefs.py into brd_lang_table.h.
 * Directory hints only override the neutral extension results (unknown
 * and ini): a concrete language named by the extension always wins.
 * The platform owns manual selection and per-type overrides; this layer
 * answers what the name and the first line look like.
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
    BRD_LANG_YAML,
    BRD_LANG_SHADERLAB,
    BRD_LANG_HLSL,
    BRD_LANG_HAXE,
    BRD_LANG_AS3,
    BRD_LANG_CPP,
    BRD_LANG_SCSV,
    BRD_LANG_TSV,
    BRD_LANG_PYTHON,
    BRD_LANG_REG,
    BRD_LANG_CMAKE,
    BRD_LANG_WINSCP,
    BRD_LANG_SH,
    BRD_LANG_SWIFT,
    BRD_LANG_DIFF,
    BRD_LANG_GIT_COMMIT,
    BRD_LANG_GIT_REBASE,
    BRD_LANG_DOCKER,
    BRD_LANG_MAKE,
    BRD_LANG_NGINX,
    BRD_LANG_APACHE,
    BRD_LANG_SAMBA,
    BRD_LANG_SYSTEMD,
    BRD_LANG_SSH,
    BRD_LANG_SYSTEMVERILOG,
    BRD_LANG_TCL,
    BRD_LANG_SURFER,
    BRD_LANG_LSDYNA,
    BRD_LANG_LSPREPOST,
    BRD_LANG_LATEX,
    BRD_LANG_COUNT
} BrdLang;

#define BRD_LANG_HEAD_BYTES 4096u
#define BRD_LANG_HEAD_LINES 16u

#define BRD_BRACKET_PAIR_COMMENT 0x01u
#define BRD_BRACKET_PAIR_WORD    0x02u

typedef struct {
    const char *open;
    const char *close;
    uint8_t     open_len;
    uint8_t     close_len;
    uint8_t     flags;      /* BRD_BRACKET_PAIR_* */
} BrdLangBracketPair;

typedef struct {
    const char *open;
    const char *close;
    uint8_t     open_len;
    uint8_t     close_len;
    uint8_t     not_in;
} BrdLangAutoPair;

/* UTF-8 path or basename; returns BRD_LANG_NONE for unknown names. */
BrdLang brd_lang_from_path(const char *utf8_path);

/* Head heuristic for nameless files; `head` need not be NUL-terminated.
 * `head` prefixes are matched on any of the first BRD_LANG_HEAD_LINES
 * lines; `first` prefixes only on the first line.  Leading spaces/tabs are
 * ignored, prefixes are matched case-insensitively. */
BrdLang brd_lang_sniff(const char *head, size_t len);

/* Path wins; the head is consulted when the name says nothing, and for
 * .csv the first line selects the delimiter dialect (comma/semicolon/tab). */
BrdLang brd_lang_detect(const char *utf8_path, const char *head,
                        size_t head_len);

/* Persistent id <-> BrdLang ("json", "js", ..., "none"). */
const char *brd_lang_name(BrdLang lang);
BrdLang brd_lang_from_name(const char *name);
/* Menu label ("JSON", "JavaScript", ...); "Plain Text" for NONE. */
const char *brd_lang_display_name(BrdLang lang);
/* Lowercase extensions without the dot, NULL-terminated; NULL when the
 * language is selected by exact file names or first-line sniffing only. */
const char *const *brd_lang_exts(BrdLang lang);

/* Menu grouping of the selectable languages (BRD_LANG_NONE is not a
 * member: platforms render "Auto"/"Off" above the groups). The order is
 * the curated menu order; generated from tools/langdefs.py. */
typedef struct {
    const char *name;      /* stable id, e.g. "programming" */
    const char *display;   /* menu label, e.g. "Programming" */
    const uint8_t *langs;  /* BrdLang values in menu order */
    uint8_t count;
} BrdLangGroupEntry;

size_t brd_lang_group_count(void);
const BrdLangGroupEntry *brd_lang_group_at(size_t index);

/* Bracket pairs from the VS Code language configuration; NULL when the
 * language has none. */
const BrdLangBracketPair *brd_lang_brackets(BrdLang lang, int *count);

/* Auto-closing pairs from the same source. not_in is a bit mask:
 * 1 = string, 2 = comment. */
const BrdLangAutoPair *brd_lang_auto_pairs(BrdLang lang, int *count);
