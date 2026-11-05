#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/*
 * brd_ini.h — the line-oriented text form shared by the app-state stores.
 *
 * A file starts with "version=<N>"; the rest is flat sections ("[name]") and
 * lines. A line is either "key=value" or a raw record (no '='). Blank lines
 * and lines starting with ';' or '#' are ignored. Percent escaping is the
 * only binary-safe form: '%', control bytes and 0x7f become %HH; bytes >=
 * 0x80 stay raw so UTF-8 paths remain readable. Not a general INI parser.
 */

typedef struct {
    char  *p;
    size_t len;
    size_t cap;
    bool   ok;
} BrdIniWriter;

void brd_ini_w_init(BrdIniWriter *w);
void brd_ini_w_free(BrdIniWriter *w);
void brd_ini_w_header(BrdIniWriter *w, uint32_t version);
void brd_ini_w_section(BrdIniWriter *w, const char *name);
void brd_ini_w_raw(BrdIniWriter *w, const char *s, size_t n);
void brd_ini_w_escaped(BrdIniWriter *w, const uint8_t *s, size_t n);
void brd_ini_w_key_i32(BrdIniWriter *w, const char *key, int32_t v);
void brd_ini_w_key_u32(BrdIniWriter *w, const char *key, uint32_t v);
void brd_ini_w_key_u64_hex(BrdIniWriter *w, const char *key, uint64_t v);
void brd_ini_w_key_escaped(BrdIniWriter *w, const char *key,
                           const uint8_t *text, size_t len);
/* Transfers ownership; *out_len excludes the terminator. NULL on failure. */
char *brd_ini_w_finish(BrdIniWriter *w, size_t *out_len);

#define BRD_INI_SECTION_MAX 24

typedef struct {
    const char *text;
    size_t      len;
    size_t      pos;
    char        section[BRD_INI_SECTION_MAX];
} BrdIniReader;

typedef struct {
    const char *raw;       /* the whole line, always */
    size_t      raw_len;
    const char *key;       /* NULL when the line has no '=' */
    size_t      key_len;
    const char *value;     /* the whole line when key == NULL */
    size_t      value_len;
} BrdIniLine;

/* Validates that the first meaningful line is exactly "version=<version>".
 * Section headers are consumed; r->section names the current one. */
bool brd_ini_r_init(BrdIniReader *r, const char *text, size_t len,
                    uint32_t version);
bool brd_ini_r_next(BrdIniReader *r, BrdIniLine *line);

bool brd_ini_parse_i32(const char *s, size_t n, int32_t *out);
bool brd_ini_parse_u32(const char *s, size_t n, uint32_t *out);
bool brd_ini_parse_u64_hex(const char *s, size_t n, uint64_t *out);
/* malloc'd NUL-terminated; rejects invalid/truncated escapes and %00. */
char *brd_ini_unescape(const char *s, size_t n);
