#include "tty_session.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/brd_detect.h"
#include "core/brd_file_types.h"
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
#include "platform/tty/tty_print.h"
#include "platform/tty/tty_scan.h"
#include "platform/tty/tty_elevate.h"
#include "platform/tty/tty_file_error.h"
#include "platform/tty/tty_sha256.h"
#include "tty_keys.h"
#include "tty_prompt.h"

/* The JSON schema layer stays win-side until T4; the BrdLang → BrdDiagLang
 * mapping itself lives in core (brd_diag_lang_for). */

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
        if (*p == '/' || *p == '\\') base = p + 1;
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

/* The [syntax] key of a path: a lowercase extension without the dot, or
 * "untitled" when the name carries none. Characters that would split an
 * INI line fold to '_', the rule the GUI applies when it writes a key. */
static void type_key_from_path(const char *path, char *out, size_t cap)
{
    out[0] = 0;
    if (!path || !path[0]) {
        snprintf(out, cap, "untitled");
        return;
    }
    const char *base = utf8_basename(path);
    const char *dot = strrchr(base, '.');
    if (!dot || dot == base || !dot[1]) {
        snprintf(out, cap, "untitled");
        return;
    }
    size_t n = 0;
    for (const char *p = dot + 1; *p && n + 1 < cap; p++) {
        unsigned char c = (unsigned char)*p;
        if (c >= 'A' && c <= 'Z') c = (unsigned char)(c + 32);
        if (c == '=' || c < 0x20 || c == 0x7f) c = '_';
        out[n++] = (char)c;
    }
    out[n] = 0;
    if (!n) snprintf(out, cap, "untitled");
}

static void type_pref_defaults(TtyTypePref *p)
{
    memset(p, 0, sizeof *p);
    p->syntax = -1;
    p->indent = -1;
    p->vspace = -1;
}

static bool type_pref_is_default(const TtyTypePref *p)
{
    return p->syntax < 0 && p->diag == 0 && p->tab_size == 0
        && p->indent < 0 && p->vspace < 0;
}

static TtyTypePref *type_pref_find(BrdTtyApp *a, const char *ext, bool create)
{
    for (int i = 0; i < a->type_pref_count; i++)
        if (strcmp(a->type_prefs[i].ext, ext) == 0)
            return &a->type_prefs[i];
    if (!create || a->type_pref_count >= TTY_TYPE_PREFS_MAX) return NULL;
    TtyTypePref *p = &a->type_prefs[a->type_pref_count++];
    type_pref_defaults(p);
    snprintf(p->ext, sizeof p->ext, "%s", ext);
    return p;
}

static const TtyTypePref *type_pref_get(const BrdTtyApp *a, const char *ext)
{
    for (int i = 0; i < a->type_pref_count; i++)
        if (strcmp(a->type_prefs[i].ext, ext) == 0)
            return &a->type_prefs[i];
    return NULL;
}

static void type_pref_drop(BrdTtyApp *a, int idx)
{
    memmove(&a->type_prefs[idx], &a->type_prefs[idx + 1],
            (size_t)(a->type_pref_count - idx - 1) * sizeof a->type_prefs[0]);
    a->type_pref_count--;
}

/* An entry with every field back at its default carries no information;
 * dropping it keeps the settings file and the fixed table clean. */
static void type_pref_prune(BrdTtyApp *a, TtyTypePref *p)
{
    if (!type_pref_is_default(p)) return;
    type_pref_drop(a, (int)(p - a->type_prefs));
}

static void type_pref_prune_all(BrdTtyApp *a)
{
    for (int i = a->type_pref_count - 1; i >= 0; i--)
        if (type_pref_is_default(&a->type_prefs[i])) type_pref_drop(a, i);
}

static void diag_apply(BrdTtyApp *a, BrdLang lang, bool on)
{
    BrdDiagLang dlang = brd_diag_lang_for(lang);
    if (on && brd_diag_supports(dlang))
        brd_diag_attach_limit(a->sess.doc, dlang,
                              diag_mode_for(lang, dlang, a->sess.path),
                              BRD_DIAG_MAX_SPANS_DEFAULT);
    else
        brd_diag_detach(a->sess.doc);
}

void tty_session_type_key(const BrdTtyApp *a, char *out, size_t cap)
{
    type_key_from_path(a->sess.path, out, cap);
}

int tty_session_type_syntax(const BrdTtyApp *a)
{
    char key[TTY_TYPE_EXT_MAX];
    type_key_from_path(a->sess.path, key, sizeof key);
    const TtyTypePref *p = type_pref_get(a, key);
    return p ? p->syntax : -1;
}

int tty_session_type_diag(const BrdTtyApp *a)
{
    char key[TTY_TYPE_EXT_MAX];
    type_key_from_path(a->sess.path, key, sizeof key);
    const TtyTypePref *p = type_pref_get(a, key);
    return p ? p->diag : 0;
}

int tty_session_syntax_choice(const BrdTtyApp *a)
{
    if (a->sess.lang_manual) return (int)a->sess.lang;
    return tty_session_type_syntax(a);
}

void tty_session_set_type_syntax(BrdTtyApp *a, int syntax)
{
    if (syntax < -1 || syntax >= BRD_LANG_COUNT) return;
    char key[TTY_TYPE_EXT_MAX];
    type_key_from_path(a->sess.path, key, sizeof key);
    TtyTypePref *p = type_pref_find(a, key, true);
    if (!p) return;
    p->syntax = syntax;
    type_pref_prune(a, p);
    tty_session_apply_policy(a);
}

void tty_session_set_type_diag(BrdTtyApp *a, int diag)
{
    if (diag < 0 || diag > 2) return;
    char key[TTY_TYPE_EXT_MAX];
    type_key_from_path(a->sess.path, key, sizeof key);
    TtyTypePref *p = type_pref_find(a, key, true);
    if (!p) return;
    p->diag = diag;
    type_pref_prune(a, p);
    tty_session_apply_policy(a);
}

BrdIndentPrefs tty_session_indent(const BrdTtyApp *a)
{
    char key[TTY_TYPE_EXT_MAX];
    type_key_from_path(a->sess.path, key, sizeof key);
    const TtyTypePref *p = type_pref_get(a, key);
    BrdLang base = a->sess.lang != BRD_LANG_NONE ? a->sess.lang
                                                 : a->sess.auto_lang;
    BrdIndentPrefs in = brd_indent_defaults(base);
    if (p) {
        if (p->tab_size > 0) in.tab_size = p->tab_size;
        if (p->indent >= 0) in.mode = (BrdIndentMode)p->indent;
        if (p->vspace >= 0) in.vspace = p->vspace != 0;
    }
    return in;
}

void tty_session_set_type_tab_size(BrdTtyApp *a, int size)
{
    if (size < 1 || size > BRD_INDENT_TAB_SIZE_MAX) return;
    char key[TTY_TYPE_EXT_MAX];
    type_key_from_path(a->sess.path, key, sizeof key);
    TtyTypePref *p = type_pref_find(a, key, true);
    if (!p) return;
    p->tab_size = size;
    tty_session_apply_policy(a);
}

void tty_session_set_type_indent(BrdTtyApp *a, int mode)
{
    if (mode < -1 || mode > BRD_INDENT_TABS) return;
    char key[TTY_TYPE_EXT_MAX];
    type_key_from_path(a->sess.path, key, sizeof key);
    TtyTypePref *p = type_pref_find(a, key, true);
    if (!p) return;
    p->indent = mode;
    type_pref_prune(a, p);
    tty_session_apply_policy(a);
}

void tty_session_set_type_vspace(BrdTtyApp *a, bool on)
{
    char key[TTY_TYPE_EXT_MAX];
    type_key_from_path(a->sess.path, key, sizeof key);
    TtyTypePref *p = type_pref_find(a, key, true);
    if (!p) return;
    p->vspace = on ? 1 : 0;
    tty_session_apply_policy(a);
}

void tty_session_apply_policy(BrdTtyApp *a)
{
    BrdDoc *doc = a->sess.doc;
    if (!doc) return;
    char key[TTY_TYPE_EXT_MAX];
    type_key_from_path(a->sess.path, key, sizeof key);
    const TtyTypePref *p = type_pref_get(a, key);

    BrdLang lang;
    if (a->sess.lang_manual)
        lang = a->sess.lang;
    else if (p && p->syntax >= 0)
        lang = p->syntax == 0 ? BRD_LANG_NONE : (BrdLang)p->syntax;
    else
        lang = a->settings_syntax ? a->sess.auto_lang : BRD_LANG_NONE;
    if (brd_lex_lang(doc) != lang) brd_lex_attach(doc, lang);
    a->sess.lang = lang;

    /* Diagnostics follow the language that would highlight the file, not
     * the highlight switch itself: a per-type Off still leaves them on. */
    BrdLang dlang;
    if (a->sess.lang_manual && a->sess.lang != BRD_LANG_NONE)
        dlang = a->sess.lang;
    else if (p && p->syntax > 0)
        dlang = (BrdLang)p->syntax;
    else
        dlang = a->sess.auto_lang;
    bool on = p && p->diag == 2 ? false
            : p && p->diag == 1 ? true : a->settings_diag;
    diag_apply(a, dlang, on);

    BrdIndentPrefs in = tty_session_indent(a);
    bool tab_changed = doc->tab_size != in.tab_size
                    || doc->indent_mode != in.mode;
    brd_doc_set_tab_size(doc, in.tab_size);
    brd_doc_set_indent_mode(doc, in.mode);
    for (int i = 0; i < 2; i++)
        if (a->edit[i].view.doc == doc)
            brd_edit_set_vspace(&a->edit[i], in.vspace, &a->vp[i]);
    if (tab_changed) tty_app_relayout(a);
    tty_scan_prime(a);
    a->needs_paint = true;
}

static void attach_language(BrdTtyApp *a, const char *path,
                            const char *head, size_t head_len, bool binary)
{
    BrdLang lang = binary ? BRD_LANG_NONE
                          : brd_lang_detect(path, head, head_len);
    a->sess.auto_lang = lang;
    a->sess.lang = lang;
    a->sess.lang_manual = false;
    tty_session_apply_policy(a);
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

bool tty_session_dirty(const struct BrdTtyApp *a)
{
    if (!a || !a->sess.doc) return false;
    return brd_edit_dirty(a->sess.doc,
                          a->sess.saved_once || a->sess.recovered);
}

/* A held message owns the status line for TTY_MSG_HOLD_US: a menu click
 * is followed by a mouse release that would wipe a plain message before
 * it can be read. */
static void session_message(BrdTtyApp *a, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    tty_app_notice_v(a, false, fmt, ap);
    va_end(ap);
}

static void session_message_err(BrdTtyApp *a, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    tty_app_notice_v(a, true, fmt, ap);
    va_end(ap);
}

static const char *save_refuse_text(TtyFileRefuseReason r)
{
    switch (r) {
    case TTY_FILE_REFUSE_OWNER: return "file owner cannot be preserved";
    case TTY_FILE_REFUSE_GROUP: return "file group cannot be preserved";
    case TTY_FILE_REFUSE_MODE: return "file mode cannot be preserved";
    case TTY_FILE_REFUSE_ACL: return "file ACL cannot be preserved";
    case TTY_FILE_REFUSE_XATTR: return "file attributes cannot be preserved";
    case TTY_FILE_REFUSE_HARDLINK: return "file has multiple hard links";
    case TTY_FILE_REFUSE_SPECIAL: return "file has special permission bits";
    case TTY_FILE_REFUSE_SECURITY: return "file has security attributes";
    case TTY_FILE_REFUSE_UNREADABLE: return "file metadata cannot be read";
    case TTY_FILE_REFUSE_CHANGED: return "file changed on disk while saving";
    default: return NULL;
    }
}

static void warn_append(char *out, size_t cap, size_t *pos, const char *text)
{
    if (!out || cap == 0 || *pos >= cap - 1) return;
    if (*pos && out[*pos - 1]) {
        out[(*pos)++] = ' ';
        if (*pos >= cap - 1) {
            out[cap - 1] = 0;
            return;
        }
    }
    size_t len = strlen(text);
    if (len > cap - 1 - *pos) len = cap - 1 - *pos;
    memcpy(out + *pos, text, len);
    *pos += len;
    out[*pos] = 0;
}

void tty_session_save_warning_text(const BrdSaveStats *stats, BrdEncoding enc,
                                   char *out, size_t cap)
{
    if (!out || cap == 0) return;
    out[0] = 0;
    if (!stats) return;
    size_t pos = 0;
    char clause[160];
    if (stats->unrepr_count > 0) {
        snprintf(clause, sizeof clause,
                 "%d character(s) do not exist in %s and were saved as '?'.",
                 stats->unrepr_count, brd_enc_name(enc));
        warn_append(out, cap, &pos, clause);
    }
    if (stats->escape_count > 0) {
        snprintf(clause, sizeof clause,
                 "%d undecodable byte(s) from the original encoding were "
                 "saved as '?' in %s.", stats->escape_count,
                 brd_enc_name(enc));
        warn_append(out, cap, &pos, clause);
    }
    if (stats->odd_tail_shifted)
        warn_append(out, cap, &pos,
                    "The saved file has an undecodable byte inside a UTF-16 "
                    "unit; text after it will change when reopened.");
}

/* Reason text from the portable kind: fixed English phrases (win toast
 * parity, no strerror — it follows the OS locale) or "system error <N>"
 * when the code is unmapped. */
static void file_reason(char *out, size_t cap, uint32_t err, bool writing)
{
    const char *text = tty_file_error_text(tty_file_error_kind(err, writing));
    if (text) snprintf(out, cap, "%s", text);
    else snprintf(out, cap, "system error %u", (unsigned)err);
}

static void session_set_error(BrdTtyApp *a, const char *what,
                              const char *path, uint32_t err, bool writing)
{
    char lead[160];
    char reason[64];
    file_reason(reason, sizeof reason, err, writing);
    snprintf(lead, sizeof lead, "%s (%s)", what, reason);
    size_t cap = a->cur.cols > 0 ? (size_t)a->cur.cols : 80u;
    size_t badge = (size_t)tty_app_badge_cells(a->cur.cols);
    if (cap > badge) cap -= badge;
    if (cap > sizeof a->msg - 1) cap = sizeof a->msg - 1;
    size_t leadlen = strlen(lead) + 2;       /* ": " */
    size_t plen = strlen(path);
    if (leadlen + plen <= cap) {
        session_message_err(a, "%s: %s", lead, path);
        return;
    }
    /* the reason sits beside the lead (win toast order), so only the
     * directory prefix of the path is what we can afford to drop */
    size_t room = cap > leadlen + 3 ? cap - leadlen - 3 : 1;
    if (room > plen) room = plen;
    session_message_err(a, "%s: …%s", lead, path + plen - room);
}

/* The session path is absolute: a relative name breaks Open Recent from
 * another cwd. Resolving it here — while the file is actually opened or
 * saved — is the only filesystem access a path gets; MRU entries are
 * compared as stored strings. */
static void session_abs_path(TtySession *s)
{
    char abs[sizeof s->path];
    if (tty_file_canonical(s->path, abs, sizeof abs))
        snprintf(s->path, sizeof s->path, "%s", abs);
}

void tty_session_install_new(BrdTtyApp *a)
{
    BrdDoc *doc = brd_doc_new(a->pool);
    if (!doc) {
        session_message(a, "New document: out of memory");
        a->failed = true;
        return;
    }
    tty_app_install(a, NULL, doc, NULL);
    attach_language(a, NULL, NULL, 0, false);
    tty_scan_prime(a);
    a->needs_paint = true;
}

/* The entry exists after the touch: copy it, override only the encoding
 * and put it back, so the persisted view/language stay intact. */
static void mru_set_encoding(BrdTtyApp *a, const char *path,
                             BrdEncoding encoding)
{
    if (!path || !path[0]) return;
    for (size_t i = 0; i < a->mru.count; i++) {
        if (strcmp(a->mru.items[i].path, path) != 0) continue;
        BrdMruEntry entry = a->mru.items[i];
        entry.encoding = (int32_t)encoding;
        (void)brd_mru_touch(&a->mru, path, &entry);
        return;
    }
}

bool tty_session_open_file(BrdTtyApp *a, const char *path)
{
    return tty_session_open_file_enc(a, path, BRD_ENC_AUTO);
}

bool tty_session_open_file_enc(BrdTtyApp *a, const char *path, int encoding)
{
    TtySession *s = &a->sess;
    uint8_t *raw = NULL;
    size_t raw_len = 0;
    TtyFileStat st;
    uint32_t err = 0;
    if (!tty_file_read_bytes(path, &raw, &raw_len, &st, &err)) {
        session_set_error(a, "Cannot open file", path, err, false);
        return false;
    }
    /* from_mem owns raw (and frees it on every failure path). A concrete
     * stored encoding is forced: a matching BOM is consumed, a foreign
     * one is data. AUTO (or a stale/invalid value) detects without a BOM
     * and lets a BOM override the verdict. */
    BrdFile *file = NULL;
    if (encoding != BRD_ENC_AUTO && brd_enc_is_valid(encoding)) {
        file = brd_file_from_mem_force(raw, raw_len, (BrdEncoding)encoding);
    } else {
        size_t slice = raw_len < BRD_DETECT_SLICE ? raw_len : BRD_DETECT_SLICE;
        BrdEncoding pick = brd_detect_no_bom(raw, slice,
                                             brd_file_hint_for_path(path));
        file = brd_file_from_mem_enc(raw, raw_len, pick);
    }
    if (!file) {
        session_message_err(a, "open: decode failed");
        return false;
    }
    BrdDoc *doc = brd_doc_from_file(file, a->pool);
    if (!doc) {
        brd_file_close(file);
        session_message_err(a, "open: document does not fit the pool");
        return false;
    }
    brd_cells_max_prime(doc);

    tty_app_install(a, file, doc, path);
    brd_doc_mark_loaded(s->doc);
    session_abs_path(&a->sess);
    tty_session_note_path(a, s->path);
    /* the persisted view first: the scan primes against the restored
     * viewport, not a default one */
    brd_mru_touch(&a->mru, s->path, NULL);
    mru_set_encoding(a, s->path, s->encoding);
    BrdLang manual = BRD_LANG_NONE;
    bool has_manual = false;
    for (size_t i = 0; i < a->mru.count; i++) {
        if (strcmp(a->mru.items[i].path, s->path) != 0) continue;
        brd_edit_restore_persist(&a->edit[a->pane], &a->mru.items[i].view,
                                 &a->vp_reveal[a->pane]);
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
    s->auto_lang = file->is_binary
                       ? BRD_LANG_NONE
                       : brd_lang_detect(path, (const char *)file->text_buf,
                                         head_len);
    if (has_manual && !file->is_binary) {
        s->lang = manual;
        s->lang_manual = true;
    } else {
        s->lang = s->auto_lang;
        s->lang_manual = false;
    }
    tty_session_apply_policy(a);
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

static void session_disk_commit(BrdTtyApp *a, bool have_final,
                                const TtyFileIdent *final)
{
    TtySession *s = &a->sess;
    session_abs_path(s);
    tty_session_note_path(a, s->path);
    if (have_final) {
        s->disk.exists = true;
        s->disk.size = final->size;
        s->disk.mtime_ns = (uint64_t)final->mtime_ns;
    } else {
        tty_file_stat_ex(s->path, &s->disk);
    }
}

static void session_saved_commit(BrdTtyApp *a, bool have_final,
                                 const TtyFileIdent *final)
{
    TtySession *s = &a->sess;
    session_disk_commit(a, have_final, final);
    s->saved_once = true;
    brd_doc_mark_saved(s->doc);
    tty_recovery_drop(a);
    brd_mru_touch(&a->mru, s->path, NULL);
    mru_set_encoding(a, s->path, s->encoding);
    flo_squeeze(a->pool);
}

static void session_apply_options(BrdTtyApp *a, const char *path,
                                  BrdEncoding enc, bool bom, BrdEol eol)
{
    TtySession *s = &a->sess;
    s->has_path = path && path[0];
    s->path[0] = 0;
    if (s->has_path) snprintf(s->path, sizeof s->path, "%s", path);
    s->encoding = enc;
    s->bom = bom;
    s->eol_policy = eol;
}

static void elev_set_pending(BrdTtyApp *a, const char *path, BrdEncoding enc,
                             bool bom, BrdEol eol)
{
    snprintf(a->elev.pending_path, sizeof a->elev.pending_path, "%s", path);
    a->elev.pending_enc = enc;
    a->elev.pending_bom = bom;
    a->elev.pending_eol = eol;
}

static bool session_serialize_write(BrdTtyApp *a, const char *path,
                                    BrdEncoding enc, bool bom, BrdEol eol,
                                    TtyFileWriteResult *out_res,
                                    uint32_t *out_err, BrdSaveStats *out_stats,
                                    TtyFileRefuseReason *out_refuse)
{
    *out_res = TTY_FILE_WRITE_FAILED;
    *out_err = 0;
    if (out_refuse) *out_refuse = TTY_FILE_REFUSE_NONE;
    BrdSaveOpts opts = { enc, eol, bom };
    size_t len = 0;
    BrdSaveStats stats = { .unrepr_row0 = -1 };
    uint8_t *bytes = brd_doc_serialize(a->sess.doc, &opts, &len, &stats);
    if (out_stats) *out_stats = stats;
    if (!bytes) return false;
    *out_res = tty_file_write_atomic_reason(path, bytes, len, out_err,
                                            out_refuse);
    free(bytes);
    return true;
}

static bool elev_request(BrdTtyApp *a, const char *path, uint32_t werr,
                         BrdEncoding enc, bool bom, BrdEol eol,
                         const char *meta_reason)
{
    char canon[sizeof a->elev.canonical];
    canon[0] = 0;
    TtyElevPre pre = tty_elevate_preflight(path, canon, sizeof canon);
    if (pre == TTY_ELEV_PRE_OK && canon[0]) {
        snprintf(a->elev.requested, sizeof a->elev.requested, "%s", path);
        snprintf(a->elev.canonical, sizeof a->elev.canonical, "%s", canon);
        elev_set_pending(a, path, enc, bom, eol);
        tty_app_msg_clear(a);
        return true;
    }
    if (meta_reason && meta_reason[0]) {
        session_message_err(a, "Cannot save file: %s; use Save As", meta_reason);
        return false;
    }
    const char *m = tty_elevate_pre_message(pre);
    if (m) session_message_err(a, "%s", m);
    else session_set_error(a, "Cannot save file", path, werr, true);
    return false;
}

static TtySaveResult session_handle_write(BrdTtyApp *a, const char *path,
                                          BrdEncoding enc, bool bom,
                                          BrdEol eol, TtyFileWriteResult wr,
                                          uint32_t werr, bool apply_now,
                                          const BrdSaveStats *stats,
                                          TtyFileRefuseReason refuse)
{
    if (wr == TTY_FILE_WRITE_FAILED) {
        const char *rt = save_refuse_text(refuse);
        bool meta_elev = refuse == TTY_FILE_REFUSE_OWNER
                      || refuse == TTY_FILE_REFUSE_GROUP
                      || refuse == TTY_FILE_REFUSE_MODE
                      || refuse == TTY_FILE_REFUSE_ACL
                      || refuse == TTY_FILE_REFUSE_XATTR;
        if (meta_elev) {
            if (elev_request(a, path, werr, enc, bom, eol, rt))
                return TTY_SAVE_NEED_ELEVATE;
            return TTY_SAVE_FAILED;
        }
        if (refuse != TTY_FILE_REFUSE_NONE) {
            if (!rt) rt = "file metadata mismatch";
            if (refuse == TTY_FILE_REFUSE_CHANGED)
                session_message_err(a, "Cannot save file: %s; reload and retry",
                                    rt);
            else
                session_message_err(a, "Cannot save file: %s; use Save As", rt);
            return TTY_SAVE_FAILED;
        }
        if (werr == EACCES || werr == EPERM) {
            if (elev_request(a, path, werr, enc, bom, eol, NULL))
                return TTY_SAVE_NEED_ELEVATE;
            return TTY_SAVE_FAILED;
        }
        session_set_error(a, "Cannot save file", path, werr, true);
        return TTY_SAVE_FAILED;
    }
    if (apply_now) session_apply_options(a, path, enc, bom, eol);
    char warn[256];
    tty_session_save_warning_text(stats, enc, warn, sizeof warn);
    if (wr == TTY_FILE_WRITE_NOT_DURABLE) {
        session_disk_commit(a, false, NULL);
        if (warn[0]) {
            char msg[640];
            snprintf(msg, sizeof msg,
                     "%s Saved but directory sync failed; file may not be "
                     "durable.", warn);
            tty_app_notice(a, msg);
        } else {
            session_message(a, "Saved but directory sync failed; file may "
                               "not be durable");
        }
        return TTY_SAVE_NOT_DURABLE;
    }
    session_saved_commit(a, false, NULL);
    if (warn[0]) tty_app_notice(a, warn);
    return TTY_SAVE_OK;
}

TtySaveResult tty_session_save(BrdTtyApp *a)
{
    TtySession *s = &a->sess;
    if (!s->has_path) {
        session_message_err(a, "save: no file name");
        return TTY_SAVE_FAILED;
    }
    TtyFileWriteResult wr;
    uint32_t werr = 0;
    BrdSaveStats stats;
    TtyFileRefuseReason refuse = TTY_FILE_REFUSE_NONE;
    if (!session_serialize_write(a, s->path, s->encoding, s->bom,
                                 s->eol_policy, &wr, &werr, &stats,
                                 &refuse)) {
        session_message_err(a, "save: serialize failed");
        return TTY_SAVE_FAILED;
    }
    return session_handle_write(a, s->path, s->encoding, s->bom, s->eol_policy,
                                wr, werr, false, &stats, refuse);
}

TtySaveResult tty_session_save_as(BrdTtyApp *a, const char *path,
                                  BrdEncoding enc, bool bom, BrdEol eol)
{
    if (!path || !path[0]) {
        session_message_err(a, "save: no file name");
        return TTY_SAVE_FAILED;
    }
    TtyFileWriteResult wr;
    uint32_t werr = 0;
    BrdSaveStats stats;
    TtyFileRefuseReason refuse = TTY_FILE_REFUSE_NONE;
    if (!session_serialize_write(a, path, enc, bom, eol, &wr, &werr, &stats,
                                 &refuse)) {
        session_message_err(a, "save: serialize failed");
        return TTY_SAVE_FAILED;
    }
    return session_handle_write(a, path, enc, bom, eol, wr, werr, true, &stats,
                                refuse);
}

bool tty_session_disk_changed(BrdTtyApp *a)
{
    TtySession *s = &a->sess;
    if (!s->has_path || !s->disk.exists) return false;
    TtyFileStat cur;
    if (!tty_file_stat_ex(s->path, &cur)) return true;
    return !tty_file_stat_equal(&s->disk, &cur);
}

void tty_session_resume_clear(BrdTtyApp *a)
{
    if (!a) return;
    a->has_save_resume_goal = false;
    a->save_resume_goal = TTY_CONFIRM_QUIT;
    a->save_resume_keep_confirm = false;
}

void tty_session_elevate_enter(BrdTtyApp *a, bool resume_confirm,
                               bool apply_language)
{
    if (!a || !a->elev.canonical[0]) return;
    a->elev.active = true;
    a->elev.goal = a->confirm_goal;
    a->elev.resume_confirm = resume_confirm;
    a->elev.apply_language = apply_language;
    a->confirm_goal = TTY_CONFIRM_ELEVATE;
    a->mode = TTY_MODE_CONFIRM;
    a->needs_paint = true;
}

void tty_session_elevate_answer(BrdTtyApp *a, bool yes)
{
    if (!a || !a->elev.active) return;
    TtySession *s = &a->sess;
    TtyConfirmGoal goal = a->elev.goal;
    bool apply_lang = a->elev.apply_language;
    bool resume_confirm = a->elev.resume_confirm;
    char path[sizeof a->elev.pending_path];
    snprintf(path, sizeof path, "%s",
             a->elev.pending_path[0] ? a->elev.pending_path : s->path);
    BrdEncoding penc = a->elev.pending_path[0] ? a->elev.pending_enc
                                               : s->encoding;
    bool pbom = a->elev.pending_path[0] ? a->elev.pending_bom : s->bom;
    BrdEol peol = a->elev.pending_path[0] ? a->elev.pending_eol
                                          : s->eol_policy;
    a->mode = TTY_MODE_NONE;
    if (!yes) {
        a->confirm_goal = goal;
        tty_session_resume_clear(a);
        a->elev.active = false;
        session_message(a, "Save cancelled");
        return;
    }
    BrdSaveOpts opts = { penc, peol, pbom };
    size_t len = 0;
    BrdSaveStats stats = { .unrepr_row0 = -1 };
    uint8_t *bytes = brd_doc_serialize(s->doc, &opts, &len, &stats);
    if (!bytes) {
        a->confirm_goal = goal;
        tty_session_resume_clear(a);
        a->elev.active = false;
        session_message_err(a, "save: serialize failed");
        return;
    }
    char warn[256];
    tty_session_save_warning_text(&stats, penc, warn, sizeof warn);
    (void)tty_recovery_flush(a, TTY_REC_FLUSH_SUSPEND);
    (void)tty_app_suspend(a);
    TtyElevOutcome out;
    memset(&out, 0, sizeof out);
    tty_elevate_run(a->elev.canonical, a->elev.requested, bytes, len, &out);
    tty_secure_zero(bytes, len);
    free(bytes);
    if (!tty_app_resume(a)) {
        a->confirm_goal = goal;
        tty_session_resume_clear(a);
        a->elev.active = false;
        return;
    }
    bool committed = out.result == TTY_ELEV_RES_OK
                  || out.result == TTY_ELEV_RES_UNVERIFIED
                  || out.result == TTY_ELEV_RES_UNVERIFIED_NO_STAT;
    if (committed) {
        session_apply_options(a, path, penc, pbom, peol);
        session_saved_commit(a, true, &out.final_ident);
        if (apply_lang) tty_session_apply_language(a);
        a->confirm_goal = goal;
        tty_session_resume_clear(a);
        a->elev.active = false;
        const char *base = out.result == TTY_ELEV_RES_UNVERIFIED
                               ? "Saved (elevated; verified by child)"
                           : out.result == TTY_ELEV_RES_UNVERIFIED_NO_STAT
                               ? "Saved (elevated; verified by child; parent "
                                 "read-back unavailable)"
                               : "";
        if (warn[0]) {
            char msg[640];
            if (base[0]) snprintf(msg, sizeof msg, "%s %s", base, warn);
            else snprintf(msg, sizeof msg, "%s", warn);
            tty_app_notice(a, msg);
        } else if (base[0]) {
            session_message(a, "%s", base);
        } else {
            tty_app_msg_clear(a);
        }
        a->needs_paint = true;
        if (resume_confirm) tty_keys_confirm_resume(a);
        return;
    }
    switch (out.result) {
    case TTY_ELEV_RES_NOT_DURABLE:
        session_apply_options(a, path, penc, pbom, peol);
        session_disk_commit(a, true, &out.final_ident);
        if (warn[0]) {
            char msg[640];
            snprintf(msg, sizeof msg,
                     "%s Saved (elevated) but directory sync failed; file "
                     "may not be durable.", warn);
            tty_app_notice(a, msg);
        } else {
            session_message(a, "Saved (elevated) but directory sync failed; "
                               "file may not be durable");
        }
        break;
    case TTY_ELEV_RES_CHANGED:
        session_message_err(a, "The file changed on disk and was not saved. "
                               "Press Ctrl+S again to resolve.");
        break;
    case TTY_ELEV_RES_CANCELLED:
        session_message(a, "Save cancelled");
        break;
    case TTY_ELEV_RES_SUDO_FAILED:
        session_message_err(a, "Cannot save file: sudo authentication or "
                               "execution failed");
        break;
    case TTY_ELEV_RES_UNKNOWN:
        session_message_err(a, "Cannot save file: elevated save result unknown; "
                               "file may have changed on disk");
        break;
    case TTY_ELEV_RES_CONFLICT:
        session_message_err(a, "Cannot save file: file changed on disk after "
                               "the save");
        break;
    case TTY_ELEV_RES_REFUSED: {
        const char *m = tty_elevate_pre_message(out.pre);
        if (m) session_message(a, "%s", m);
        else if (out.err_no)
            session_set_error(a, "Cannot save file", path, out.err_no, true);
        else
            session_message_err(a, "Cannot save elevated: refused");
        break;
    }
    case TTY_ELEV_RES_FAILED:
    default: {
        if (out.err_no == (uint32_t)ETIMEDOUT) {
            session_message_err(a, "elevated save timed out; nothing was saved");
            break;
        }
        if (out.err_no == (uint32_t)EINTR) {
            session_message(a, "elevated save cancelled");
            break;
        }
        const char *m = tty_elevate_pre_message(out.pre);
        if (out.pre != TTY_ELEV_PRE_OK && m)
            session_message(a, "%s", m);
        else if (out.err_no)
            session_set_error(a, "Cannot save file", path, out.err_no, true);
        else
            session_message_err(a, "Cannot save file: elevated save failed");
        break;
    }
    }
    a->confirm_goal = goal;
    tty_session_resume_clear(a);
    a->elev.active = false;
    a->needs_paint = true;
}

void tty_session_save_flow(BrdTtyApp *a)
{
    if (!a->sess.has_path) {
        tty_minibuf_begin(a, TTY_MB_SAVE_AS, "");
        return;
    }
    bool resume = a->has_save_resume_goal;
    bool keep_confirm = a->save_resume_keep_confirm;
    TtyConfirmGoal goal = a->save_resume_goal;
    if (tty_session_disk_changed(a)) {
        a->confirm_goal = TTY_CONFIRM_OVERWRITE;
        a->mode = TTY_MODE_CONFIRM;
        a->needs_paint = true;
        return;
    }
    TtySaveResult r = tty_session_save(a);
    if (r == TTY_SAVE_OK) {
        tty_session_resume_clear(a);
        if (resume) {
            a->mode = TTY_MODE_NONE;
            a->confirm_goal = goal;
            tty_keys_confirm_resume(a);
        }
    } else if (r == TTY_SAVE_NEED_ELEVATE) {
        tty_session_resume_clear(a);
        if (resume) a->confirm_goal = goal;
        tty_session_elevate_enter(a, resume, false);
    } else if (r == TTY_SAVE_NOT_DURABLE) {
        tty_session_resume_clear(a);
        if (resume) {
            a->mode = TTY_MODE_NONE;
            a->confirm_goal = goal;
        }
    } else {
        tty_session_resume_clear(a);
        if (resume) {
            a->confirm_goal = goal;
            a->mode = keep_confirm ? TTY_MODE_CONFIRM : TTY_MODE_NONE;
            a->needs_paint = true;
        }
    }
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
        if (take) memcpy(head + n, lb.ptr, take);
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
    tty_session_apply_policy(a);
    if (a->sess.has_path)
        (void)brd_mru_set_lang(&a->mru, a->sess.path,
                               brd_lang_name(a->sess.lang));
    tty_scan_prime(a);
    a->needs_paint = true;
}

bool tty_session_reload(BrdTtyApp *a)
{
    return tty_session_reload_as(a, (int)a->sess.encoding);
}

bool tty_session_reload_as(BrdTtyApp *a, int encoding)
{
    if (!a->sess.has_path) {
        session_message_err(a, "reload: no file name");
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
    if (!tty_session_open_file_enc(a, path, encoding)) return false;
    for (int i = 0; i < 2; i++) {
        if (!have[i] || (i == 1 && !a->split)) continue;
        brd_edit_restore_persist(&a->edit[i], &snap[i], &a->vp_reveal[i]);
    }
    tty_app_msg(a, "reloaded");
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
    /* A relative record cannot be reopened from another cwd; resolving
     * it here would touch a file nobody asked for, so it is dropped. The
     * case rule has already collapsed legacy spellings while parsing. */
    size_t kept = 0;
    for (size_t i = 0; i < a->mru.count; i++) {
        if (a->mru.items[i].path[0] != '/') {
            free(a->mru.items[i].path);
            continue;
        }
        if (kept != i) a->mru.items[kept] = a->mru.items[i];
        kept++;
    }
    a->mru.count = kept;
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
    TtyFileLock lock;
    bool locked = tty_file_lock_acquire(dir, &lock);
    if (!locked) session_message(a, "state: lock unavailable");
    tty_file_make_dir(dir);
    uint32_t werr = 0;
    if (!tty_file_write_atomic(path, (const uint8_t *)text, len, &werr)) {
        char reason[64];
        file_reason(reason, sizeof reason, werr, true);
        session_message(a, "mru: %s", reason);
    }
    if (locked) tty_file_lock_release(&lock);
    free(text);
}

void tty_session_commit_mru(BrdTtyApp *a)
{
    if (!a->mru.count) return;
    char dir[1024], path[1200];
    if (!tty_file_config_dir(dir, sizeof dir)) return;
    snprintf(path, sizeof path, "%s/mru.ini", dir);
    TtyFileLock lock;
    bool locked = tty_file_lock_acquire(dir, &lock);
    if (!locked) {
        session_message(a, "state: lock unavailable");
        return;
    }
    BrdMru disk;
    brd_mru_init(&disk);
    brd_mru_set_fold_case(&disk, tty_file_names_fold_case());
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
    if (text) {
        tty_file_make_dir(dir);
        uint32_t werr = 0;
        if (!tty_file_write_atomic(path, (const uint8_t *)text, out_len,
                                   &werr)) {
            char reason[64];
            file_reason(reason, sizeof reason, werr, true);
            session_message(a, "state: %s", reason);
        }
        free(text);
    }
    tty_file_lock_release(&lock);
}

static void parse_paths(TtyPathHist *h, char *last_dir, size_t last_cap,
                        const char *text, size_t len)
{
    BrdIniReader r;
    if (!brd_ini_r_init(&r, text, len, 1)) return;
    BrdIniLine l;
    while (brd_ini_r_next(&r, &l)) {
        if (!l.key || strcmp(r.section, "paths") != 0) continue;
        if (l.key_len == 1 && l.key[0] == 'p') {
            char *raw = brd_ini_unescape(l.value, l.value_len);
            if (raw) {
                tty_path_hist_append(h, raw);
                free(raw);
            }
        } else if (l.key_len == 8 && memcmp(l.key, "last_dir", 8) == 0
                   && !last_dir[0]) {
            char *dir = brd_ini_unescape(l.value, l.value_len);
            if (dir) {
                if (dir[0] == '/') snprintf(last_dir, last_cap, "%s", dir);
                free(dir);
            }
        }
    }
}

static char *serialize_paths(const TtyPathHist *h, const char *last_dir,
                             size_t *out_len)
{
    BrdIniWriter w;
    brd_ini_w_init(&w);
    brd_ini_w_header(&w, 1);
    brd_ini_w_section(&w, "paths");
    if (last_dir && last_dir[0])
        brd_ini_w_key_escaped(&w, "last_dir",
                              (const uint8_t *)last_dir, strlen(last_dir));
    for (uint32_t i = 0; i < h->count; i++) {
        const char *p = tty_path_hist_at(h, i);
        brd_ini_w_key_escaped(&w, "p", (const uint8_t *)p, strlen(p));
    }
    return brd_ini_w_finish(&w, out_len);
}

void tty_session_load_paths(BrdTtyApp *a)
{
    char dir[1024], path[1200];
    if (!tty_file_config_dir(dir, sizeof dir)) return;
    snprintf(path, sizeof path, "%s/paths.ini", dir);
    uint8_t *bytes = NULL;
    size_t len = 0;
    if (!tty_file_read_bytes(path, &bytes, &len, NULL, NULL)) return;
    parse_paths(&a->path_hist, a->path_last_dir, sizeof a->path_last_dir,
                (const char *)bytes, len);
    free(bytes);
}

void tty_session_commit_paths(BrdTtyApp *a)
{
    if (!a->path_hist.count && !a->path_last_dir[0]) return;
    char dir[1024], path[1200];
    if (!tty_file_config_dir(dir, sizeof dir)) return;
    snprintf(path, sizeof path, "%s/paths.ini", dir);
    TtyFileLock lock;
    bool locked = tty_file_lock_acquire(dir, &lock);
    if (!locked) session_message(a, "state: lock unavailable");

    TtyPathHist disk;
    tty_path_hist_init(&disk, tty_file_names_fold_case());
    char disk_last[sizeof a->path_last_dir];
    disk_last[0] = 0;
    uint8_t *bytes = NULL;
    size_t len = 0;
    if (tty_file_read_bytes(path, &bytes, &len, NULL, NULL)) {
        parse_paths(&disk, disk_last, sizeof disk_last, (const char *)bytes,
                    len);
        free(bytes);
    }

    TtyPathHist merged;
    tty_path_hist_init(&merged, tty_file_names_fold_case());
    for (uint32_t i = 0; i < a->path_hist.count; i++)
        tty_path_hist_append(&merged, tty_path_hist_at(&a->path_hist, i));
    for (uint32_t i = 0; i < disk.count; i++)
        tty_path_hist_append(&merged, tty_path_hist_at(&disk, i));
    const char *last_dir = a->path_last_dir[0] ? a->path_last_dir : disk_last;

    size_t out_len = 0;
    char *text = serialize_paths(&merged, last_dir, &out_len);
    if (text) {
        tty_file_make_dir(dir);
        uint32_t werr = 0;
        if (!tty_file_write_atomic(path, (const uint8_t *)text, out_len,
                                   &werr)) {
            char reason[64];
            file_reason(reason, sizeof reason, werr, true);
            session_message(a, "state: %s", reason);
        }
        free(text);
    }
    tty_path_hist_free(&merged);
    tty_path_hist_free(&disk);
    if (locked) tty_file_lock_release(&lock);
}

void tty_session_note_path(BrdTtyApp *a, const char *file_path)
{
    if (!file_path || !file_path[0]) return;
    char canon[sizeof a->sess.path];
    if (!tty_file_canonical(file_path, canon, sizeof canon))
        snprintf(canon, sizeof canon, "%s", file_path);
    const char *slash = strrchr(canon, '/');
    if (!slash) {
        snprintf(a->path_last_dir, sizeof a->path_last_dir, ".");
    } else if (slash == canon) {
        snprintf(a->path_last_dir, sizeof a->path_last_dir, "/");
    } else {
        size_t n = (size_t)(slash - canon);
        if (n >= sizeof a->path_last_dir)
            n = sizeof a->path_last_dir - 1;
        memcpy(a->path_last_dir, canon, n);
        a->path_last_dir[n] = 0;
    }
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
    tty_session_apply_policy(a);
}

static bool ini_value_u32(const BrdIniLine *l, uint32_t max, uint32_t *out)
{
    uint32_t v = 0;
    if (!l->value_len) return false;
    for (uint32_t i = 0; i < l->value_len; i++) {
        char c = l->value[i];
        if (c < '0' || c > '9' || v > 1000) return false;
        v = v * 10 + (uint32_t)(c - '0');
    }
    if (v > max) return false;
    *out = v;
    return true;
}

/* A [syntax] suffix is used as a key, so the same rule as the GUI: an
 * empty suffix and one carrying '=' or a control character are dropped. */
static bool type_ext_from_key(const char *key, size_t len, char *out,
                              size_t cap)
{
    if (!len || len >= cap) return false;
    size_t n = 0;
    for (; n < len; n++) {
        unsigned char c = (unsigned char)key[n];
        if (c == '=' || c < 0x20 || c == 0x7f) return false;
        if (c >= 'A' && c <= 'Z') c = (unsigned char)(c + 32);
        out[n] = (char)c;
    }
    out[n] = 0;
    return true;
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
                if (!l.key) continue;
                bool on = l.value_len == 2
                          && strncmp(l.value, "on", 2) == 0;
                bool off = l.value_len == 3
                           && strncmp(l.value, "off", 3) == 0;
                bool one = l.value_len == 1 && l.value[0] == '1';
                bool zero = l.value_len == 1 && l.value[0] == '0';
                bool yes = on || one;
                bool no = off || zero;
                if (strcmp(r.section, "syntax") == 0
                    || strcmp(r.section, "diagnostics") == 0) {
                    if (l.key_len == 6
                        && strncmp(l.key, "syntax", 6) == 0
                        && (yes || no)) {
                        a->settings_syntax = yes;
                    } else if (l.key_len == 11
                               && strncmp(l.key, "diagnostics", 11) == 0
                               && (yes || no)) {
                        a->settings_diag = yes;
                    } else if (l.key_len > 7
                               && strncmp(l.key, "syntax.", 7) == 0) {
                        char ext[TTY_TYPE_EXT_MAX];
                        uint32_t v = 0;
                        if (type_ext_from_key(l.key + 7, l.key_len - 7, ext,
                                              sizeof ext)
                            && ini_value_u32(&l,
                                             (uint32_t)BRD_LANG_COUNT - 1, &v)) {
                            TtyTypePref *p = type_pref_find(a, ext, true);
                            if (p) p->syntax = (int)v;
                        }
                    } else if (l.key_len > 5
                               && strncmp(l.key, "diag.", 5) == 0) {
                        char ext[TTY_TYPE_EXT_MAX];
                        uint32_t v = 0;
                        if (type_ext_from_key(l.key + 5, l.key_len - 5, ext,
                                              sizeof ext)
                            && ini_value_u32(&l, 2, &v)) {
                            TtyTypePref *p = type_pref_find(a, ext, true);
                            if (p) p->diag = (int)v;
                        }
                    }
                    continue;
                }
                if (strcmp(r.section, "indent") == 0) {
                    char ext[TTY_TYPE_EXT_MAX];
                    if (l.key_len > 4
                        && strncmp(l.key, "tab.", 4) == 0) {
                        uint32_t v = 0;
                        if (type_ext_from_key(l.key + 4, l.key_len - 4, ext,
                                              sizeof ext)
                            && ini_value_u32(&l, BRD_INDENT_TAB_SIZE_MAX,
                                             &v)
                            && v >= 1) {
                            TtyTypePref *p = type_pref_find(a, ext, true);
                            if (p) p->tab_size = (int)v;
                        }
                    } else if (l.key_len > 7
                               && strncmp(l.key, "indent.", 7) == 0) {
                        if (type_ext_from_key(l.key + 7, l.key_len - 7, ext,
                                              sizeof ext)) {
                            int mode = -2;
                            if (l.value_len == 4
                                && strncmp(l.value, "auto", 4) == 0)
                                mode = -1;
                            else if (l.value_len == 6
                                     && strncmp(l.value, "spaces", 6) == 0)
                                mode = BRD_INDENT_SPACES;
                            else if (l.value_len == 4
                                     && strncmp(l.value, "tabs", 4) == 0)
                                mode = BRD_INDENT_TABS;
                            if (mode != -2) {
                                TtyTypePref *p =
                                    type_pref_find(a, ext, true);
                                if (p) p->indent = mode;
                            }
                        }
                    } else if (l.key_len > 7
                               && strncmp(l.key, "vspace.", 7) == 0) {
                        if (type_ext_from_key(l.key + 7, l.key_len - 7, ext,
                                              sizeof ext)
                            && (yes || no)) {
                            TtyTypePref *p = type_pref_find(a, ext, true);
                            if (p) p->vspace = yes ? 1 : 0;
                        }
                    }
                    continue;
                }
                if (strcmp(r.section, "print") == 0) {
                    if (l.key_len == 19
                        && strncmp(l.key, "print_syntax_colors", 19) == 0
                        && (yes || no))
                        a->settings_print_syntax = yes;
                    else if (l.key_len == 18
                             && strncmp(l.key, "print_page_numbers", 18) == 0
                             && (yes || no))
                        a->settings_print_pn = yes;
                    else if (l.key_len == 13
                             && strncmp(l.key, "print_font_pt", 13) == 0) {
                        uint32_t v = 0;
                        bool digits = l.value_len > 0;
                        for (uint32_t i = 0; i < l.value_len && digits; i++) {
                            char c = l.value[i];
                            if (c < '0' || c > '9' || v > 1000)
                                digits = false;
                            else
                                v = v * 10 + (uint32_t)(c - '0');
                        }
                        if (digits && v >= 6 && v <= 24)
                            a->settings_print_pt = v;
                    } else if (l.key_len == 11
                               && strncmp(l.key, "print_paper", 11) == 0) {
                        TtyPrintPaper paper;
                        if (tty_print_paper_from_name(l.value, l.value_len,
                                                      &paper))
                            a->settings_print_paper = (uint32_t)paper;
                    } else if (l.key_len == 17
                               && strncmp(l.key, "print_orientation", 17) == 0) {
                        if (l.value_len == 9
                            && strncmp(l.value, "landscape", 9) == 0)
                            a->settings_print_landscape = true;
                        if (l.value_len == 8
                            && strncmp(l.value, "portrait", 8) == 0)
                            a->settings_print_landscape = false;
                    } else if (l.key_len == 17
                               && (strncmp(l.key, "print_margin_x_mm", 17) == 0
                                   || strncmp(l.key, "print_margin_y_mm", 17) == 0)) {
                        uint32_t v = 0;
                        bool digits = l.value_len > 0;
                        for (uint32_t i = 0; i < l.value_len && digits; i++) {
                            char c = l.value[i];
                            if (c < '0' || c > '9' || v > 100)
                                digits = false;
                            else
                                v = v * 10 + (uint32_t)(c - '0');
                        }
                        if (digits && v <= TTY_PRINT_MARGIN_MAX_MM) {
                            if (l.key[13] == 'x')
                                a->settings_print_margin_x_mm = v;
                            else
                                a->settings_print_margin_y_mm = v;
                        }
                    }
                    continue;
                }
                if (strcmp(r.section, "tty") != 0) continue;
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
    type_pref_prune_all(a);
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

static bool buf_addf(char **out, size_t *n, size_t *cap, const char *fmt, ...)
{
    char line[96];
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (k <= 0 || (size_t)k >= sizeof line) return false;
    return buf_add(out, n, cap, line, (size_t)k);
}

/* The [syntax] keys owned by tty: the two masters plus the per-type
 * overrides. A foreign line (diag_tips, a comment, an unknown key) stays
 * where it is. */
static bool syntax_owned_line(const uint8_t *p, size_t len)
{
    size_t k = 0;
    while (k < len && (p[k] == ' ' || p[k] == '\t')) k++;
    const uint8_t *s = p + k;
    size_t m = len - k;
    while (m && s[m - 1] == '\r') m--;
    if (m > 6 && memcmp(s, "syntax", 6) == 0
        && (s[6] == '=' || s[6] == '.'))
        return true;
    if (m >= 11 && memcmp(s, "diagnostics", 11) == 0
        && (m == 11 || s[11] == '='))
        return true;
    return m >= 5 && memcmp(s, "diag.", 5) == 0;
}

static bool indent_owned_line(const uint8_t *p, size_t len)
{
    size_t k = 0;
    while (k < len && (p[k] == ' ' || p[k] == '\t')) k++;
    const uint8_t *s = p + k;
    size_t m = len - k;
    while (m && s[m - 1] == '\r') m--;
    const char *prefix = NULL;
    size_t plen = 0;
    if (m > 4 && memcmp(s, "tab.", 4) == 0) {
        prefix = "tab.";
        plen = 4;
    } else if (m > 7 && memcmp(s, "indent.", 7) == 0) {
        prefix = "indent.";
        plen = 7;
    } else if (m > 7 && memcmp(s, "vspace.", 7) == 0) {
        prefix = "vspace.";
        plen = 7;
    }
    (void)prefix;
    if (!plen) return false;
    /* win stores per-syntax variants as "<kind>.<ext>@<syntax>"; those
     * belong to the GUI settings and stay untouched */
    return memchr(s + plen, '@', m - plen) == NULL;
}

static int type_pref_order(const BrdTtyApp *a, const TtyTypePref **order)
{
    int oc = 0;
    for (int i = 0; i < a->type_pref_count; i++)
        order[oc++] = &a->type_prefs[i];
    for (int i = 1; i < oc; i++) {
        const TtyTypePref *cur = order[i];
        int j = i - 1;
        while (j >= 0 && strcmp(order[j]->ext, cur->ext) > 0) {
            order[j + 1] = order[j];
            j--;
        }
        order[j + 1] = cur;
    }
    return oc;
}

static bool syntax_block(BrdTtyApp *a, char **out, size_t *n, size_t *cap,
                          bool header)
{
    bool ok = !header || buf_add(out, n, cap, "[syntax]\n", 9);
    ok = buf_addf(out, n, cap, "syntax=%d\n",
                  a->settings_syntax ? 1 : 0) && ok;
    ok = buf_addf(out, n, cap, "diagnostics=%d\n",
                  a->settings_diag ? 1 : 0) && ok;
    const TtyTypePref *order[TTY_TYPE_PREFS_MAX];
    int oc = type_pref_order(a, order);
    for (int i = 0; i < oc && ok; i++)
        if (order[i]->syntax >= 0)
            ok = buf_addf(out, n, cap, "syntax.%s=%d\n", order[i]->ext,
                          order[i]->syntax);
    for (int i = 0; i < oc && ok; i++)
        if (order[i]->diag != 0)
            ok = buf_addf(out, n, cap, "diag.%s=%d\n", order[i]->ext,
                          order[i]->diag);
    return ok;
}

static bool indent_block(BrdTtyApp *a, char **out, size_t *n, size_t *cap,
                          bool header)
{
    bool ok = !header || buf_add(out, n, cap, "[indent]\n", 9);
    const TtyTypePref *order[TTY_TYPE_PREFS_MAX];
    int oc = type_pref_order(a, order);
    for (int i = 0; i < oc && ok; i++)
        if (order[i]->tab_size > 0)
            ok = buf_addf(out, n, cap, "tab.%s=%d\n", order[i]->ext,
                          order[i]->tab_size);
    for (int i = 0; i < oc && ok; i++)
        if (order[i]->indent >= 0) {
            const char *v = order[i]->indent == BRD_INDENT_SPACES ? "spaces"
                          : order[i]->indent == BRD_INDENT_TABS ? "tabs"
                          : "auto";
            ok = buf_addf(out, n, cap, "indent.%s=%s\n", order[i]->ext, v);
        }
    for (int i = 0; i < oc && ok; i++)
        if (order[i]->vspace >= 0)
            ok = buf_addf(out, n, cap, "vspace.%s=%d\n", order[i]->ext,
                          order[i]->vspace ? 1 : 0);
    return ok;
}

/* settings.ini is shared with the GUI: keep every section except [tty]
 * and [print] (rewritten below), keep foreign [syntax] keys, and append
 * the current tty blocks. A read that fails for anything but "missing"
 * leaves the file alone: rewriting it would drop the other sections. */
void tty_session_commit_settings(BrdTtyApp *a)
{
    char dir[1024], path[1200];
    if (!tty_file_config_dir(dir, sizeof dir)) return;
    snprintf(path, sizeof path, "%s/settings.ini", dir);
    TtyFileLock lock;
    bool locked = tty_file_lock_acquire(dir, &lock);
    if (!locked) session_message(a, "settings: lock unavailable");
    uint8_t *bytes = NULL;
    size_t len = 0;
    uint32_t rerr = 0;
    if (!tty_file_read_bytes(path, &bytes, &len, NULL, &rerr)
        && rerr != ENOENT) {
        char reason[64];
        file_reason(reason, sizeof reason, rerr, false);
        session_message(a, "settings: %s", reason);
        if (locked) tty_file_lock_release(&lock);
        return;
    }

    char *out = NULL;
    size_t n = 0, cap = 0;
    bool build_ok = true;
    bool have_header = false;
    bool in_tty = false, in_print = false, in_syntax = false;
    bool in_diag = false, in_indent = false;
    bool have_syntax = false, have_indent = false;
    size_t i = 0;
    while (i < len) {
        size_t j = i;
        while (j < len && bytes[j] != '\n') j++;
        size_t next = j < len ? j + 1 : j;
        size_t k = i;
        while (k < j && (bytes[k] == ' ' || bytes[k] == '\t')) k++;
        bool syn_header = false, indent_header = false;
        if (!in_tty && !in_print && j - k >= 8
            && memcmp(bytes + k, "version=", 8) == 0)
            have_header = true;
        if (k < j && bytes[k] == '[') {
            in_tty = j - k >= 5 && memcmp(bytes + k, "[tty]", 5) == 0;
            in_print = j - k >= 7 && memcmp(bytes + k, "[print]", 7) == 0;
            in_syntax = j - k >= 8 && memcmp(bytes + k, "[syntax]", 8) == 0;
            in_indent = j - k >= 8 && memcmp(bytes + k, "[indent]", 8) == 0;
            in_diag = j - k >= 13
                      && memcmp(bytes + k, "[diagnostics]", 13) == 0;
            size_t t = k;
            if (in_tty) t = k + 5;
            else if (in_print) t = k + 7;
            else if (in_syntax || in_indent) t = k + 8;
            else if (in_diag) t = k + 13;
            while (t < j && (bytes[t] == ' ' || bytes[t] == '\t'
                             || bytes[t] == '\r'))
                t++;
            if (in_tty && t != j) in_tty = false;     /* [tty-extra] */
            if (in_print && t != j) in_print = false; /* [print-extra] */
            if (in_syntax && t != j) in_syntax = false;
            if (in_indent && t != j) in_indent = false;
            if (in_diag && t != j) in_diag = false;
            if (in_syntax) {
                have_syntax = true;
                syn_header = true;
            }
            if (in_indent) {
                have_indent = true;
                indent_header = true;
            }
        }
        if ((in_syntax || in_diag) && syntax_owned_line(bytes + i, j - i)) {
            i = next;
            continue;
        }
        if (in_indent && indent_owned_line(bytes + i, j - i)) {
            i = next;
            continue;
        }
        if (!in_tty && !in_print)
            build_ok = buf_add(&out, &n, &cap, (const char *)bytes + i,
                               next - i) && build_ok;
        if (syn_header)
            build_ok = syntax_block(a, &out, &n, &cap, false) && build_ok;
        if (indent_header)
            build_ok = indent_block(a, &out, &n, &cap, false) && build_ok;
        i = next;
    }
    free(bytes);

    if (!have_header)
        build_ok = buf_add(&out, &n, &cap, "version=1\n", 10) && build_ok;
    if (n > 0 && out[n - 1] != '\n')
        build_ok = buf_add(&out, &n, &cap, "\n", 1) && build_ok;
    if (!have_syntax)
        build_ok = syntax_block(a, &out, &n, &cap, true) && build_ok;
    if (!have_indent)
        build_ok = indent_block(a, &out, &n, &cap, true) && build_ok;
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
    char psect[256];
    int ps = snprintf(psect, sizeof psect,
                      "[print]\nprint_syntax_colors=%d\n"
                      "print_page_numbers=%d\nprint_font_pt=%u\n"
                      "print_paper=%s\nprint_orientation=%s\n"
                      "print_margin_x_mm=%u\nprint_margin_y_mm=%u\n",
                      a->settings_print_syntax ? 1 : 0,
                      a->settings_print_pn ? 1 : 0,
                      (unsigned)a->settings_print_pt,
                      tty_print_paper_name(
                          (TtyPrintPaper)a->settings_print_paper),
                      a->settings_print_landscape ? "landscape"
                                                  : "portrait",
                      (unsigned)a->settings_print_margin_x_mm,
                      (unsigned)a->settings_print_margin_y_mm);
    if (ps > 0)
        build_ok = buf_add(&out, &n, &cap, psect, (size_t)ps) && build_ok;
    if (!build_ok || !out) {
        free(out);
        session_message(a, "settings: out of memory");
        if (locked) tty_file_lock_release(&lock);
        return;
    }
    tty_file_make_dir(dir);
    uint32_t werr = 0;
    if (!tty_file_write_atomic(path, (const uint8_t *)out, n, &werr)) {
        char reason[64];
        file_reason(reason, sizeof reason, werr, true);
        session_message(a, "settings: %s", reason);
    } else {
        a->settings_dirty = false;
    }
    free(out);
    if (locked) tty_file_lock_release(&lock);
}

void tty_session_commit_prefs(BrdTtyApp *a)
{
    char dir[1024], path[1200];
    if (!tty_file_config_dir(dir, sizeof dir)) return;
    snprintf(path, sizeof path, "%s/find.ini", dir);
    TtyFileLock lock;
    bool locked = tty_file_lock_acquire(dir, &lock);
    if (!locked) session_message(a, "find: lock unavailable");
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
    if (text) {
        tty_file_make_dir(dir);
        uint32_t werr = 0;
        if (!tty_file_write_atomic(path, (const uint8_t *)text, out_len,
                                   &werr)) {
            char reason[64];
            file_reason(reason, sizeof reason, werr, true);
            session_message(a, "state: %s", reason);
        }
        free(text);
    }
    if (locked) tty_file_lock_release(&lock);
}

void tty_session_commit_exit(BrdTtyApp *a)
{
    tty_session_capture_view(a);
    tty_session_commit_mru(a);
    tty_session_commit_paths(a);
    tty_session_commit_prefs(a);
    if (a->settings_dirty)
        tty_session_commit_settings(a);
}
