#include "tty_session.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/diag/brd_diag.h"
#include "core/flo_pool.h"
#include "core/lex/brd_lang.h"
#include "core/lex/brd_lex.h"
#include "platform/tty/tty_app.h"
#include "platform/tty/tty_scan.h"

/* The BrdLang → BrdDiagLang mapping and mode rules mirror
 * win_session.c (diag_lang_for/diag_mode_for); the JSON schema layer
 * stays win-side until T4. */

static BrdDiagLang diag_lang_for(BrdLang lang)
{
    switch (lang) {
    case BRD_LANG_JSON: return BRD_DIAG_JSON;
    case BRD_LANG_HTML: return BRD_DIAG_HTML;
    case BRD_LANG_XML:  return BRD_DIAG_XML;
    case BRD_LANG_CSS:  return BRD_DIAG_CSS;
    case BRD_LANG_CSV:
    case BRD_LANG_SCSV:
    case BRD_LANG_TSV:  return BRD_DIAG_CSV;
    default:            return BRD_DIAG_NONE;
    }
}

static bool eq_ci(const char *a, const char *b)
{
    while (*a && *b) {
        char ca = *a >= 'A' && *a <= 'Z' ? (char)(*a + 32) : *a;
        char cb = *b >= 'A' && *b <= 'Z' ? (char)(*b + 32) : *b;
        if (ca != cb) return false;
        a++;
        b++;
    }
    return *a == *b;
}

static bool jsonc_basename(const char *base)
{
    static const char *const names[] = {
        "tsconfig.json", "jsconfig.json", "settings.json",
        "tasks.json", "launch.json", NULL
    };
    for (int i = 0; names[i]; i++)
        if (eq_ci(base, names[i])) return true;
    return false;
}

static const char *utf8_basename(const char *path)
{
    const char *base = path;
    for (const char *p = path; p && *p; p++)
        if (*p == '\\') base = p + 1;
    return base;
}

static uint32_t json_mode_for_path(const char *path)
{
    if (!path) return BRD_DIAG_JSON_STRICT;
    const char *base = utf8_basename(path);
    const char *dot = strrchr(base, '.');
    if (dot) {
        if (eq_ci(dot + 1, "jsonc")) return BRD_DIAG_JSONC;
        if (eq_ci(dot + 1, "jsonl")) return BRD_DIAG_JSONL;
        if (eq_ci(dot + 1, "code-workspace")) return BRD_DIAG_JSONC;
    }
    if (jsonc_basename(base)) return BRD_DIAG_JSONC;
    return BRD_DIAG_JSON_STRICT;
}

static uint32_t diag_mode_for(BrdLang lang, BrdDiagLang dlang,
                              const char *path)
{
    if (dlang == BRD_DIAG_JSON) return json_mode_for_path(path);
    if (dlang == BRD_DIAG_CSV) {
        switch (lang) {
        case BRD_LANG_SCSV: return BRD_DIAG_CSV_SEMICOLON;
        case BRD_LANG_TSV:  return BRD_DIAG_CSV_TAB;
        default:            return BRD_DIAG_CSV_COMMA;
        }
    }
    return 0;
}

static void diag_attach(BrdTtyApp *a, BrdLang lang, const char *path)
{
    BrdDiagLang dlang = diag_lang_for(lang);
    uint32_t mode = diag_mode_for(lang, dlang, path);
    if (brd_diag_supports(dlang))
        brd_diag_attach_limit(a->sess.doc, dlang, mode,
                              BRD_DIAG_MAX_SPANS_DEFAULT);
    else
        brd_diag_detach(a->sess.doc);
}

static void attach_language(BrdTtyApp *a, const char *path,
                            const char *head, size_t head_len, bool binary)
{
    BrdLang lang = binary ? BRD_LANG_NONE
                          : brd_lang_detect(path, head, head_len);
    a->sess.lang = lang;
    brd_lex_attach(a->sess.doc, lang);
    diag_attach(a, lang, path);
}

void tty_session_init(TtySession *s)
{
    memset(s, 0, sizeof *s);
    s->encoding = BRD_ENC_UTF8;
}

void tty_session_close(TtySession *s)
{
    if (s->doc) brd_doc_close(s->doc);
    if (s->file) brd_file_close(s->file);
    memset(s, 0, sizeof *s);
}

static void session_set_error(BrdTtyApp *a, const char *what, uint32_t err)
{
    snprintf(a->msg, sizeof a->msg, "%s: %s (%u)", what, strerror((int)err),
             (unsigned)err);
}

void tty_session_install_new(BrdTtyApp *a)
{
    BrdDoc *doc = brd_doc_new(a->pool);
    tty_app_install(a, NULL, doc, NULL);
    attach_language(a, NULL, NULL, 0, false);
    tty_scan_prime(a);
    a->needs_paint = true;
}

bool tty_session_open_file(BrdTtyApp *a, const char *path)
{
    TtySession *s = &a->sess;
    uint8_t *raw = NULL;
    size_t raw_len = 0;
    TtyFileStat st;
    uint32_t err = 0;
    if (!tty_file_read_bytes(path, &raw, &raw_len, &st, &err)) {
        session_set_error(a, "open", err);
        return false;
    }
    /* from_mem owns raw (and frees it on every failure path). */
    BrdFile *file = brd_file_from_mem(raw, raw_len);
    if (!file) {
        snprintf(a->msg, sizeof a->msg, "open: decode failed");
        return false;
    }
    BrdDoc *doc = brd_doc_from_file(file, a->pool);
    if (!doc) {
        brd_file_close(file);
        snprintf(a->msg, sizeof a->msg,
                 "open: document does not fit the pool");
        return false;
    }
    brd_cells_max_prime(doc);

    tty_app_install(a, file, doc, path);

    size_t head_len = file->text_len < BRD_LANG_HEAD_BYTES
                          ? file->text_len
                          : BRD_LANG_HEAD_BYTES;
    attach_language(a, path, (const char *)file->text_buf, head_len,
                    file->is_binary);
    tty_scan_prime(a);
    s->disk = st;
    flo_squeeze(a->pool);
    a->needs_paint = true;
    return true;
}

bool tty_session_save(BrdTtyApp *a)
{
    TtySession *s = &a->sess;
    if (!s->has_path) {
        snprintf(a->msg, sizeof a->msg, "save: no file name");
        return false;
    }
    BrdSaveOpts opts = { s->encoding, BRD_EOL_NONE, s->bom };
    size_t len = 0;
    BrdSaveStats stats;
    uint8_t *bytes = brd_doc_serialize(s->doc, &opts, &len, &stats);
    if (!bytes) {
        snprintf(a->msg, sizeof a->msg, "save: serialize failed");
        return false;
    }
    bool ok = tty_file_write_atomic(s->path, bytes, len);
    free(bytes);
    if (!ok) {
        session_set_error(a, "save", errno);
        return false;
    }
    tty_file_stat_ex(s->path, &s->disk);
    s->saved_once = true;
    brd_doc_mark_saved(s->doc);
    flo_squeeze(a->pool);
    return true;
}
