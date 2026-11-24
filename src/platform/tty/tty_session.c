#include "tty_session.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/brd_find_prefs.h"
#include "core/brd_ini.h"
#include "core/brd_width.h"
#include "core/brd_mru.h"
#include "core/diag/brd_diag.h"
#include "core/flo_pool.h"
#include "core/lex/brd_lang.h"
#include "core/lex/brd_lex.h"
#include "platform/tty/tty_app.h"
#include "platform/tty/tty_paint.h"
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
    a->sess.lang_manual = false;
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

/* A held message owns the status line for TTY_MSG_HOLD_US: a menu click
 * is followed by a mouse release that would wipe a plain message before
 * it can be read. */
static void session_message(BrdTtyApp *a, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(a->msg, sizeof a->msg, fmt, ap);
    va_end(ap);
    a->msg_hold_us = a->now_us + TTY_MSG_HOLD_US;
    a->needs_paint = true;
}

static void session_set_error(BrdTtyApp *a, const char *what,
                              const char *path, uint32_t err)
{
    char tail[96];
    snprintf(tail, sizeof tail, " (%s, %u)", strerror((int)err),
             (unsigned)err);
    size_t cap = a->cur.cols > 0 ? (size_t)a->cur.cols : 80u;
    if (cap > sizeof a->msg - 1) cap = sizeof a->msg - 1;
    size_t lead = strlen(what) + 2;          /* ": " */
    size_t plen = strlen(path);
    size_t tlen = strlen(tail);
    if (lead + plen + tlen <= cap) {
        session_message(a, "%s: %s%s", what, path, tail);
        return;
    }
    /* keep the tail of the path (the file name) and the reason; the
     * directory prefix is the part we can afford to drop */
    size_t room = cap > lead + tlen + 4 ? cap - lead - tlen - 4 : 1;
    if (room > plen) room = plen;
    session_message(a, "%s: …%s%s", what, path + plen - room, tail);
}

/* MRU and the session path are absolute: a relative name breaks Open
 * Recent from another cwd and duplicates entries. */
static void session_abs_path(TtySession *s)
{
    char *abs = realpath(s->path, NULL);
    if (!abs) return;
    snprintf(s->path, sizeof s->path, "%s", abs);
    free(abs);
}

/* MRU keys are absolute paths: "x", "./x" and the absolute spelling of
 * one file must not become separate entries. */
static bool mru_canon(char *out, size_t cap, const char *path)
{
    char *abs = realpath(path, NULL);
    if (!abs) return false;
    size_t n = strlen(abs);
    if (n >= cap) {
        free(abs);
        return false;
    }
    memcpy(out, abs, n + 1);
    free(abs);
    return true;
}

static void mru_touch_path(BrdTtyApp *a, const char *path)
{
    char abs[sizeof a->sess.path];
    const char *key = mru_canon(abs, sizeof abs, path) ? abs : path;
    brd_mru_touch(&a->mru, key, NULL);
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
        session_set_error(a, "Cannot open file", path, err);
        return false;
    }
    /* from_mem owns raw (and frees it on every failure path). */
    BrdFile *file = brd_file_from_mem(raw, raw_len);
    if (!file) {
        session_message(a, "open: decode failed");
        return false;
    }
    BrdDoc *doc = brd_doc_from_file(file, a->pool);
    if (!doc) {
        brd_file_close(file);
        session_message(a, "open: document does not fit the pool");
        return false;
    }
    brd_cells_max_prime(doc);

    tty_app_install(a, file, doc, path);
    session_abs_path(&a->sess);
    /* the persisted view first: the scan primes against the restored
     * viewport, not a default one */
    mru_touch_path(a, s->path);
    BrdLang manual = BRD_LANG_NONE;
    bool has_manual = false;
    for (size_t i = 0; i < a->mru.count; i++) {
        if (strcmp(a->mru.items[i].path, s->path) != 0) continue;
        brd_edit_restore_persist(&a->edit[a->pane], &a->mru.items[i].view,
                                 &a->vp[a->pane]);
        const char *name = a->mru.items[i].lang;
        if (name[0]) {
            if (strcmp(name, "none") == 0) {
                has_manual = true;
            } else {
                manual = brd_lang_from_name(name);
                has_manual = manual != BRD_LANG_NONE;
            }
        }
        break;
    }

    size_t head_len = file->text_len < BRD_LANG_HEAD_BYTES
                          ? file->text_len
                          : BRD_LANG_HEAD_BYTES;
    if (has_manual && !file->is_binary) {
        s->lang = manual;
        s->lang_manual = true;
        brd_lex_attach(s->doc, manual);
        diag_attach(a, manual, path);
    } else {
        attach_language(a, path, (const char *)file->text_buf, head_len,
                        file->is_binary);
    }
    tty_scan_prime(a);
    s->disk = st;
    flo_squeeze(a->pool);
    /* win parity: NUL is normal in UTF-16 text, so those are not flagged */
    if (file->is_binary && file->encoding != BRD_ENC_UTF16_LE
        && file->encoding != BRD_ENC_UTF16_BE)
        session_message(a, "Binary file shown as text.");
    a->needs_paint = true;
    return true;
}

void tty_session_capture_view(BrdTtyApp *a)
{
    if (!a->sess.has_path || !a->sess.doc || !a->mru.count) return;
    for (size_t i = 0; i < a->mru.count; i++) {
        if (strcmp(a->mru.items[i].path, a->sess.path) != 0) continue;
        BrdSaveOpts opts = { a->sess.encoding, BRD_EOL_NONE, a->sess.bom };
        BrdViewPersist view;
        brd_edit_capture_persist(&a->edit[a->pane], &opts, &view);
        a->mru.items[i].view = view;
        return;
    }
}

bool tty_session_save(BrdTtyApp *a)
{
    TtySession *s = &a->sess;
    if (!s->has_path) {
        session_message(a, "save: no file name");
        return false;
    }
    BrdSaveOpts opts = { s->encoding, BRD_EOL_NONE, s->bom };
    size_t len = 0;
    BrdSaveStats stats;
    uint8_t *bytes = brd_doc_serialize(s->doc, &opts, &len, &stats);
    if (!bytes) {
        session_message(a, "save: serialize failed");
        return false;
    }
    uint32_t werr = 0;
    bool ok = tty_file_write_atomic(s->path, bytes, len, &werr);
    free(bytes);
    if (!ok) {
        session_set_error(a, "Cannot save file", s->path, werr);
        return false;
    }
    session_abs_path(s);
    tty_file_stat_ex(s->path, &s->disk);
    s->saved_once = true;
    brd_doc_mark_saved(s->doc);
    mru_touch_path(a, s->path);
    flo_squeeze(a->pool);
    return true;
}

bool tty_session_disk_changed(BrdTtyApp *a)
{
    TtySession *s = &a->sess;
    if (!s->has_path || !s->disk.exists) return false;
    TtyFileStat cur;
    if (!tty_file_stat_ex(s->path, &cur)) return true;
    return !tty_file_stat_equal(&s->disk, &cur);
}

void tty_session_save_flow(BrdTtyApp *a)
{
    if (tty_session_disk_changed(a)) {
        a->confirm_goal = TTY_CONFIRM_OVERWRITE;
        a->mode = TTY_MODE_CONFIRM;
        a->needs_paint = true;
        return;
    }
    (void)tty_session_save(a);
}

void tty_session_apply_language(BrdTtyApp *a)
{
    BrdDoc *doc = a->sess.doc;
    if (!doc) return;
    uint8_t head[BRD_LANG_HEAD_BYTES];
    size_t n = 0;
    for (int row = 0; row < 8 && row < doc->line_count && n < sizeof head;
         row++) {
        BrdLineBytes lb = brd_doc_line_bytes(doc, row);
        size_t take = lb.len < sizeof head - n ? lb.len : sizeof head - n;
        memcpy(head + n, lb.ptr, take);
        n += take;
        if (n >= sizeof head || take < lb.len) break;
        head[n++] = '\n';
    }
    attach_language(a, a->sess.path, (const char *)head, n, false);
    if (a->sess.has_path)
        (void)brd_mru_set_lang(&a->mru, a->sess.path, "");
    tty_scan_prime(a);
}

void tty_session_set_language(BrdTtyApp *a, int lang)
{
    if (!a->sess.doc) return;
    if (lang < 0) {                      /* Auto: re-detect by path + head */
        tty_session_apply_language(a);
        a->needs_paint = true;
        return;
    }
    if (lang >= BRD_LANG_COUNT) return;
    a->sess.lang = (BrdLang)lang;
    a->sess.lang_manual = true;
    brd_lex_attach(a->sess.doc, a->sess.lang);
    diag_attach(a, a->sess.lang, a->sess.path);
    if (a->sess.has_path)
        (void)brd_mru_set_lang(&a->mru, a->sess.path,
                               brd_lang_name(a->sess.lang));
    tty_scan_prime(a);
    a->needs_paint = true;
}

bool tty_session_reload(BrdTtyApp *a)
{
    if (!a->sess.has_path) {
        session_message(a, "reload: no file name");
        return false;
    }
    BrdViewPersist snap[2];
    bool have[2];
    for (int i = 0; i < 2; i++) {
        have[i] = a->edit[i].view.doc != NULL;
        if (have[i]) brd_edit_capture_persist(&a->edit[i], NULL, &snap[i]);
    }
    char path[sizeof a->sess.path];
    snprintf(path, sizeof path, "%s", a->sess.path);
    if (!tty_session_open_file(a, path)) return false;
    for (int i = 0; i < 2; i++) {
        if (!have[i] || (i == 1 && !a->split)) continue;
        brd_edit_restore_persist(&a->edit[i], &snap[i], &a->vp[i]);
    }
    snprintf(a->msg, sizeof a->msg, "reloaded");
    a->msg_hold_us = 0;
    a->needs_paint = true;
    return true;
}

void tty_session_load_mru(BrdTtyApp *a)
{
    char dir[1024], path[1200];
    if (!tty_file_config_dir(dir, sizeof dir)) return;
    snprintf(path, sizeof path, "%s/mru.ini", dir);
    uint8_t *bytes = NULL;
    size_t len = 0;
    if (!tty_file_read_bytes(path, &bytes, &len, NULL, NULL)) return;
    brd_mru_parse(&a->mru, (const char *)bytes, len);
    free(bytes);
    /* legacy entries may spell one file differently; canonicalize and
     * collapse them before the menu is built */
    char abs[sizeof a->sess.path];
    for (size_t i = 0; i < a->mru.count; i++) {
        if (!mru_canon(abs, sizeof abs, a->mru.items[i].path)) continue;
        if (strcmp(abs, a->mru.items[i].path) == 0) continue;
        (void)brd_mru_rekey(&a->mru, i, abs);
    }
    brd_mru_dedupe(&a->mru);
}

void tty_session_clear_mru(BrdTtyApp *a)
{
    brd_mru_clear(&a->mru);
    char dir[1024], path[1200];
    if (!tty_file_config_dir(dir, sizeof dir)) return;
    snprintf(path, sizeof path, "%s/mru.ini", dir);
    size_t len = 0;
    char *text = brd_mru_serialize(&a->mru, &len);
    if (!text) return;
    tty_file_make_dir(dir);
    tty_file_write_atomic(path, (const uint8_t *)text, len, NULL);
    free(text);
}

void tty_session_commit_mru(BrdTtyApp *a)
{
    if (!a->mru.count) return;
    char dir[1024], path[1200];
    if (!tty_file_config_dir(dir, sizeof dir)) return;
    snprintf(path, sizeof path, "%s/mru.ini", dir);
    BrdMru disk;
    brd_mru_init(&disk);
    uint8_t *bytes = NULL;
    size_t len = 0;
    if (tty_file_read_bytes(path, &bytes, &len, NULL, NULL)) {
        brd_mru_parse(&disk, (const char *)bytes, len);
        free(bytes);
    }
    brd_mru_merge(&a->mru, &disk);
    brd_mru_free(&disk);
    size_t out_len = 0;
    char *text = brd_mru_serialize(&a->mru, &out_len);
    if (!text) return;
    tty_file_make_dir(dir);
    tty_file_write_atomic(path, (const uint8_t *)text, out_len, NULL);
    free(text);
}

void tty_session_load_prefs(BrdTtyApp *a)
{
    char dir[1024], path[1200];
    if (!tty_file_config_dir(dir, sizeof dir)) return;
    snprintf(path, sizeof path, "%s/find.ini", dir);
    uint8_t *bytes = NULL;
    size_t len = 0;
    if (!tty_file_read_bytes(path, &bytes, &len, NULL, NULL)) return;
    brd_find_prefs_parse(&a->prefs, (const char *)bytes, len);
    free(bytes);
}

void tty_settings_apply(BrdTtyApp *a)
{
    for (int i = 0; i < 2; i++) {
        if (a->settings_invis_set)
            a->edit[i].view.show_invisibles = a->settings_invis_on;
        if (a->settings_wrap_set)
            brd_edit_set_wrap(&a->edit[i], a->settings_wrap_on, &a->vp[i]);
    }
}

void tty_session_load_settings(BrdTtyApp *a)
{
    char dir[1024], path[1200];
    if (!tty_file_config_dir(dir, sizeof dir)) return;
    snprintf(path, sizeof path, "%s/settings.ini", dir);
    uint8_t *bytes = NULL;
    size_t len = 0;
    if (tty_file_read_bytes(path, &bytes, &len, NULL, NULL)) {
        BrdIniReader r;
        if (brd_ini_r_init(&r, (const char *)bytes, len, 1)) {
            BrdIniLine l;
            while (brd_ini_r_next(&r, &l)) {
                if (strcmp(r.section, "tty") != 0 || !l.key) continue;
                bool on = l.value_len == 2
                          && strncmp(l.value, "on", 2) == 0;
                bool off = l.value_len == 3
                           && strncmp(l.value, "off", 3) == 0;
                if (l.key_len == 5 && strncmp(l.key, "color", 5) == 0) {
                    if (l.value_len == 3
                        && strncmp(l.value, "256", 3) == 0)
                        a->color256 = true;
                } else if (l.key_len == 10
                           && strncmp(l.key, "invisibles", 10) == 0) {
                    if (on || off) {
                        a->settings_invis_set = true;
                        a->settings_invis_on = on;
                    }
                } else if (l.key_len == 4
                           && strncmp(l.key, "wrap", 4) == 0) {
                    if (on || off) {
                        a->settings_wrap_set = true;
                        a->settings_wrap_on = on;
                    }
                } else if (l.key_len == 6
                           && strncmp(l.key, "gutter", 6) == 0) {
                    if (on) a->gutter = true;
                    if (off) a->gutter = false;
                } else if (l.key_len == 9
                           && strncmp(l.key, "ambiwidth", 9) == 0) {
                    if (l.value_len == 6
                        && strncmp(l.value, "narrow", 6) == 0) {
                        brd_width_set_ambiwidth(1);
                        a->settings_ambi_narrow = true;
                    }
                    if (l.value_len == 7
                        && strncmp(l.value, "default", 7) == 0) {
                        brd_width_set_ambiwidth(0);
                        a->settings_ambi_narrow = false;
                    }
                }
            }
        }
        free(bytes);
    }
    const char *env = getenv("BR4_TTY_COLOR");
    if (env && env[0]) a->color256 = strncmp(env, "256", 3) == 0;
    tty_paint_set_color256(&a->paint, a->color256);
    const char *amb = getenv("BR4_TTY_AMBIWIDTH");
    if (amb && amb[0]) {
        bool narrow = strncmp(amb, "narrow", 6) == 0;
        brd_width_set_ambiwidth(narrow);
        a->settings_ambi_narrow = narrow;
    }
    tty_settings_apply(a);
}

static bool buf_add(char **out, size_t *n, size_t *cap, const char *s,
                    size_t len)
{
    if (*n + len + 1 > *cap) {
        size_t nc = *cap ? *cap * 2 : 256;
        while (nc < *n + len + 1) nc *= 2;
        char *p = (char *)realloc(*out, nc);
        if (!p) return false;
        *out = p;
        *cap = nc;
    }
    memcpy(*out + *n, s, len);
    *n += len;
    (*out)[*n] = 0;
    return true;
}

/* settings.ini is shared with the GUI: keep every section except [tty]
 * and append the current tty block. A read that fails for anything but
 * "missing" leaves the file alone: rewriting it would drop the other
 * sections. */
void tty_session_commit_settings(BrdTtyApp *a)
{
    char dir[1024], path[1200];
    if (!tty_file_config_dir(dir, sizeof dir)) return;
    snprintf(path, sizeof path, "%s/settings.ini", dir);
    uint8_t *bytes = NULL;
    size_t len = 0;
    uint32_t rerr = 0;
    if (!tty_file_read_bytes(path, &bytes, &len, NULL, &rerr)
        && rerr != ENOENT) {
        session_message(a, "settings: %s (%u)", strerror((int)rerr),
                  (unsigned)rerr);
        return;
    }

    char *out = NULL;
    size_t n = 0, cap = 0;
    bool build_ok = true;
    bool have_header = false;
    bool in_tty = false;
    size_t i = 0;
    while (i < len) {
        size_t j = i;
        while (j < len && bytes[j] != '\n') j++;
        size_t next = j < len ? j + 1 : j;
        size_t k = i;
        while (k < j && (bytes[k] == ' ' || bytes[k] == '\t')) k++;
        if (!in_tty && j - k >= 8 && memcmp(bytes + k, "version=", 8) == 0)
            have_header = true;
        if (k < j && bytes[k] == '[') {
            in_tty = j - k >= 5 && memcmp(bytes + k, "[tty]", 5) == 0;
            size_t t = k + 5;
            while (t < j && (bytes[t] == ' ' || bytes[t] == '\t'
                             || bytes[t] == '\r'))
                t++;
            if (in_tty && t != j) in_tty = false;   /* [tty-extra] */
        }
        if (!in_tty)
            build_ok = buf_add(&out, &n, &cap, (const char *)bytes + i,
                               next - i) && build_ok;
        i = next;
    }
    free(bytes);

    if (!have_header)
        build_ok = buf_add(&out, &n, &cap, "version=1\n", 10) && build_ok;
    if (n > 0 && out[n - 1] != '\n')
        build_ok = buf_add(&out, &n, &cap, "\n", 1) && build_ok;
    char sect[160];
    int sn = snprintf(sect, sizeof sect,
                      "[tty]\ncolor=%s\ninvisibles=%s\nwrap=%s\n"
                      "gutter=%s\nambiwidth=%s\n",
                      a->color256 ? "256" : "truecolor",
                      a->edit[a->pane].view.show_invisibles ? "on" : "off",
                      a->edit[a->pane].view.wrap ? "on" : "off",
                      a->gutter ? "on" : "off",
                      a->settings_ambi_narrow ? "narrow" : "default");
    if (sn > 0)
        build_ok = buf_add(&out, &n, &cap, sect, (size_t)sn) && build_ok;
    if (!build_ok || !out) {
        free(out);
        session_message(a, "settings: out of memory");
        return;
    }
    tty_file_make_dir(dir);
    uint32_t werr = 0;
    if (!tty_file_write_atomic(path, (const uint8_t *)out, n, &werr))
        session_message(a, "settings: %s (%u)", strerror((int)werr),
                  (unsigned)werr);
    free(out);
}

void tty_session_commit_prefs(BrdTtyApp *a)
{    char dir[1024], path[1200];
    if (!tty_file_config_dir(dir, sizeof dir)) return;
    snprintf(path, sizeof path, "%s/find.ini", dir);
    BrdFindPrefs disk;
    brd_find_prefs_init(&disk);
    uint8_t *bytes = NULL;
    size_t len = 0;
    if (tty_file_read_bytes(path, &bytes, &len, NULL, NULL)) {
        brd_find_prefs_parse(&disk, (const char *)bytes, len);
        free(bytes);
    }
    brd_find_prefs_merge(&a->prefs, &disk);
    size_t out_len = 0;
    char *text = brd_find_prefs_serialize(&a->prefs, &out_len);
    if (!text) return;
    tty_file_make_dir(dir);
    tty_file_write_atomic(path, (const uint8_t *)text, out_len, NULL);
    free(text);
}
