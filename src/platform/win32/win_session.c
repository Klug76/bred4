#define _CRT_SECURE_NO_WARNINGS
#include "win_session.h"
#include "win_log.h"
#include "core/lex/brd_lang.h"
#include "core/lex/brd_lex.h"
#include "core/diag/brd_diag.h"
#include <stdio.h>
#include <string.h>
#include <wchar.h>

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

/* VSCode treats these as JSON-with-comments even though the extension is
 * plain .json; everything else JSON-family is strict unless .jsonc. */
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

static uint32_t json_mode_for_path(const char *path)
{
    if (!path) return BRD_DIAG_JSON_STRICT;
    const char *base = path;
    for (const char *p = path; *p; p++)
        if (*p == '\\' || *p == '/') base = p + 1;
    const char *dot = strrchr(base, '.');
    if (dot) {
        if (eq_ci(dot + 1, "jsonc")) return BRD_DIAG_JSONC;
        if (eq_ci(dot + 1, "jsonl")) return BRD_DIAG_JSONL;
        if (eq_ci(dot + 1, "code-workspace")) return BRD_DIAG_JSONC;
    }
    if (jsonc_basename(base)) return BRD_DIAG_JSONC;
    return BRD_DIAG_JSON_STRICT;
}

static BrdDiagLang diag_lang_for(BrdLang lang)
{
    switch (lang) {
    case BRD_LANG_JSON: return BRD_DIAG_JSON;
    case BRD_LANG_HTML: return BRD_DIAG_HTML;
    case BRD_LANG_XML: return BRD_DIAG_XML;
    default: return BRD_DIAG_NONE;
    }
}

static uint32_t diag_mode_for(BrdDiagLang lang, const char *path_utf8)
{
    if (lang == BRD_DIAG_JSON) return json_mode_for_path(path_utf8);
    return 0;
}

static void diag_sync(WinSession *s, BrdLang lang, const char *path_utf8)
{
    s->diag_lang = diag_lang_for(lang);
    if (s->diag_lang != BRD_DIAG_NONE)
        s->diag_mode = diag_mode_for(s->diag_lang, path_utf8);
    if (s->diag_enabled && brd_diag_supports(s->diag_lang))
        brd_diag_attach_limit(s->doc, s->diag_lang, s->diag_mode,
                              s->diag_limit);
    else
        brd_diag_detach(s->doc);
}

static void attach_lang(WinSession *s, BrdLang lang, const char *path_utf8)
{
    brd_lex_attach(s->doc, lang);
    diag_sync(s, lang, path_utf8);
}

static size_t session_head(BrdDoc *doc, char *buf, size_t cap)
{
    if (!doc || !buf || cap == 0) return 0;
    int rows = doc->line_count;
    if (rows > (int)BRD_LANG_HEAD_LINES) rows = (int)BRD_LANG_HEAD_LINES;
    size_t n = 0;
    for (int r = 0; r < rows && n < cap; r++) {
        BrdLineBytes lb = brd_doc_line_bytes(doc, r);
        size_t take = lb.len;
        if (take > cap - n) take = cap - n;
        if (take) memcpy(buf + n, lb.ptr, take);
        n += take;
        if (r + 1 < rows && n < cap) buf[n++] = '\n';
    }
    return n;
}

/* Per-file language wins; "" means auto (name, then head sniff, with
 * the .csv delimiter dialect selected from the first line). Binary files
 * never get an automatic language (Unity .asset/.meta). */
static void attach_language(WinSession *s, const WCHAR *path,
                            const char *lang_name, bool is_binary)
{
    if (!s || !s->doc) return;
    s->auto_lang = BRD_LANG_NONE;
    char utf8[MAX_PATH * 3];
    const char *path_utf8 = NULL;
    if (path && path[0]) {
        int n = WideCharToMultiByte(CP_UTF8, 0, path, -1, utf8,
                                    (int)sizeof(utf8), NULL, NULL);
        if (n > 1) path_utf8 = utf8;
    }
    if (lang_name && lang_name[0]) {
        if (strcmp(lang_name, "none") == 0)
            attach_lang(s, BRD_LANG_NONE, path_utf8);
        else
            attach_lang(s, brd_lang_from_name(lang_name), path_utf8);
        return;
    }
    if (is_binary) {
        attach_lang(s, BRD_LANG_NONE, path_utf8);
        return;
    }
    char head[BRD_LANG_HEAD_BYTES];
    size_t head_len = session_head(s->doc, head, sizeof head);
    BrdLang lang = brd_lang_detect(path_utf8, head, head_len);
    s->auto_lang = lang;
    attach_lang(s, lang, path_utf8);
}

static void session_release(WinSession *s)
{
    if (s->doc) {
        brd_doc_close(s->doc);
        s->doc = NULL;
    }
    if (s->file) {
        brd_file_close(s->file);
        s->file = NULL;
    }
}

static void meta_canon(WinDocMeta *m)
{
    if (!win_path_canonical(m->path, m->canon)) {
        wcsncpy(m->canon, m->path, MAX_PATH - 1);
        m->canon[MAX_PATH - 1] = 0;
    }
}

static void meta_set_load_path(WinDocMeta *m, const WCHAR *path)
{
    if (path) {
        wcsncpy(m->path, path, MAX_PATH - 1);
        m->path[MAX_PATH - 1] = 0;
        /* CMake-style source paths carry forward slashes; the file APIs
         * accept them but the file dialogs reject the name outright
         * (FNERR_INVALIDFILENAME) */
        for (WCHAR *p = m->path; *p; p++)
            if (*p == L'/') *p = L'\\';
    } else {
        m->path[0] = 0;
    }
    if (m->path[0])
        meta_canon(m);
    else
        m->canon[0] = 0;
}

void win_session_init(WinSession *s)
{
    memset(s, 0, sizeof(*s));
    s->meta.mru_encoding = BRD_ENC_AUTO;
    s->diag_enabled = true;
    s->diag_limit = BRD_DIAG_MAX_SPANS_DEFAULT;
    s->diag_lang = BRD_DIAG_NONE;
}

void win_session_destroy(WinSession *s)
{
    if (!s) return;
    session_release(s);
    memset(s, 0, sizeof(*s));
}

void win_session_install_new(WinSession *s, BrdDoc *doc)
{
    session_release(s);
    s->file = NULL;
    s->doc = doc;
    memset(&s->meta, 0, sizeof(s->meta));
    s->meta.mru_encoding = BRD_ENC_AUTO;
    s->meta.encoding = BRD_ENC_UTF8;
    s->meta.eol_policy = BRD_EOL_NONE;
    if (doc) doc->paste_eol = BRD_EOL_CRLF;
    attach_language(s, NULL, NULL, false);
}

void win_session_install_file(WinSession *s, BrdFile *file, BrdDoc *doc,
                              const WCHAR *path, BrdEncoding enc, bool bom,
                              int32_t mru_encoding, const char *lang,
                              const WinFileStat *disk)
{
    /* doc_reload passes s->meta.path itself: copy before the meta reset */
    WCHAR path_copy[MAX_PATH] = L"";
    if (path) {
        wcsncpy(path_copy, path, MAX_PATH - 1);
        path_copy[MAX_PATH - 1] = 0;
    }
    session_release(s);
    s->file = file;
    s->doc = doc;
    memset(&s->meta, 0, sizeof(s->meta));
    meta_set_load_path(&s->meta, path_copy);
    s->meta.encoding = enc;
    s->meta.bom = bom;
    s->meta.eol_policy = BRD_EOL_NONE;
    s->meta.mru_encoding = mru_encoding;
    if (lang) {
        strncpy(s->meta.lang, lang, sizeof(s->meta.lang) - 1);
        s->meta.lang[sizeof(s->meta.lang) - 1] = 0;
    }
    s->meta.disk = disk ? *disk : win_file_stat(s->meta.path);
    attach_language(s, s->meta.path, s->meta.lang,
                    file && file->is_binary);
}

void win_session_install_recovery(WinSession *s, BrdFile *file, BrdDoc *doc,
                                  const RecoveryInfo *info)
{
    session_release(s);
    s->file = file;
    s->doc = doc;
    memset(&s->meta, 0, sizeof(s->meta));
    if (info->path[0]) {
        WCHAR norm[MAX_PATH];
        if (win_path_is_absolute_lexical(info->path)
            && win_path_lexical(info->path, norm)) {
            wcsncpy(s->meta.path, norm, MAX_PATH - 1);
            s->meta.path[MAX_PATH - 1] = 0;
            wcsncpy(s->meta.canon, norm, MAX_PATH - 1);
            s->meta.canon[MAX_PATH - 1] = 0;
        }
    }
    s->meta.encoding = info->save_encoding;
    s->meta.mru_encoding = info->save_encoding;
    s->meta.bom = info->save_bom;
    s->meta.eol_policy = info->eol_policy;
    strncpy(s->meta.lang, info->lang, sizeof(s->meta.lang) - 1);
    s->meta.lang[sizeof(s->meta.lang) - 1] = 0;
    s->meta.disk = info->disk;
    s->meta.dirty = true;
    s->meta.saved_once = true;
    if (doc && info->eol_policy != BRD_EOL_NONE)
        doc->paste_eol = info->eol_policy;
    attach_language(s, s->meta.path, s->meta.lang,
                    file && file->is_binary);
}

void win_session_save_committed(WinSession *s, const WCHAR *path,
                                BrdEncoding enc, bool bom, BrdEol eol)
{
    bool path_changed = path && wcscmp(s->meta.path, path) != 0;
    wcsncpy(s->meta.path, path, MAX_PATH - 1);
    s->meta.path[MAX_PATH - 1] = 0;
    meta_canon(&s->meta);
    s->meta.encoding = enc;
    s->meta.mru_encoding = enc;
    s->meta.bom = bom;
    s->meta.eol_policy = eol;
    if (eol != BRD_EOL_NONE && s->doc)
        s->doc->paste_eol = eol;
    WinFileStat st;
    if (win_file_stat_ex(s->meta.path, &st))
        s->meta.disk = st;
    else
        win_log(WIN_LOG_WARN, "save: disk stat failed, keeping the old "
                "baseline: %ls", s->meta.path);
    s->meta.notified_changed = false;
    s->meta.saved_once = true;
    s->meta.dirty = false;
    if (path_changed && !s->meta.lang[0])
        attach_language(s, s->meta.path, NULL,
                        s->file && s->file->is_binary);
}

bool win_session_note_doc_changed(WinSession *s)
{
    bool d = s->meta.saved_once || (s->doc && s->doc->hist.pos > 0);
    if (d == s->meta.dirty) return false;
    s->meta.dirty = d;
    return true;
}

bool win_session_dirty(const WinSession *s)
{
    return s->meta.dirty;
}

bool win_session_has_text(const WinSession *s)
{
    if (!s || !s->doc) return false;
    return s->doc->line_count > 1 || brd_doc_line_len(s->doc, 0) > 0;
}

bool win_session_disk_matches(const WinSession *s, const WinFileStat *cur)
{
    return win_file_stat_equal(cur, &s->meta.disk);
}

WinActivateAction win_session_activate_action(const WinSession *s,
                                              const WinFileStat *cur,
                                              WinReloadOnActivate mode,
                                              bool modal_open)
{
    if (!s || !cur || !s->meta.path[0] || s->meta.notified_changed
        || modal_open)
        return WIN_ACT_NONE;
    if (win_session_disk_matches(s, cur))
        return WIN_ACT_NONE;

    bool clean = !win_session_dirty(s);
    switch (mode) {
    case WIN_RELOAD_TOAST:
        return WIN_ACT_TOAST;
    case WIN_RELOAD_AUTO:
        return clean ? WIN_ACT_AUTO_RELOAD : WIN_ACT_ASK_DIRTY;
    case WIN_RELOAD_ASK:
    default:
        return clean ? WIN_ACT_ASK_CLEAN : WIN_ACT_ASK_DIRTY;
    }
}

void win_session_fill_recovery_info(const WinSession *s, RecoveryInfo *info)
{
    if (s->meta.canon[0]) {
        wcsncpy(info->path, s->meta.canon, MAX_PATH - 1);
        info->path[MAX_PATH - 1] = 0;
    } else if (s->meta.path[0]) {
        if (!win_path_lexical(s->meta.path, info->path)) {
            wcsncpy(info->path, s->meta.path, MAX_PATH - 1);
            info->path[MAX_PATH - 1] = 0;
        }
    } else {
        info->path[0] = 0;
    }
    info->save_encoding = s->meta.encoding;
    info->save_bom = s->meta.bom;
    info->eol_policy = s->meta.eol_policy;
    strncpy(info->lang, s->meta.lang, sizeof(info->lang) - 1);
    info->lang[sizeof(info->lang) - 1] = 0;
    info->disk = s->meta.disk;
}

bool win_session_set_language(WinSession *s, BrdLang lang)
{
    if (!s || !s->doc) return false;
    snprintf(s->meta.lang, sizeof(s->meta.lang), "%s", brd_lang_name(lang));
    attach_language(s, s->meta.path, s->meta.lang,
                    s->file && s->file->is_binary);
    return true;
}

bool win_session_configure_diagnostics(WinSession *s, bool enabled,
                                       uint32_t max_spans)
{
    if (!s) return false;
    bool changed = s->diag_enabled != enabled || s->diag_limit != max_spans;
    s->diag_enabled = enabled;
    s->diag_limit = max_spans;
    if (!changed || !s->doc) return false;
    if (enabled && brd_diag_supports(s->diag_lang))
        brd_diag_attach_limit(s->doc, s->diag_lang, s->diag_mode, max_spans);
    else
        brd_diag_detach(s->doc);
    return true;
}

void win_session_refresh_language(WinSession *s)
{
    if (!s || !s->doc) return;
    attach_language(s, s->meta.path, s->meta.lang,
                    s->file && s->file->is_binary);
}

void win_session_set_language_auto(WinSession *s)
{
    if (!s || !s->doc) return;
    s->meta.lang[0] = 0;
    attach_language(s, s->meta.path, NULL,
                    s->file && s->file->is_binary);
}

int32_t win_session_mru_encoding(const WinSession *s)
{
    return s->meta.mru_encoding;
}
