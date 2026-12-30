#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "core/brd_doc.h"
#include "core/brd_file.h"
#include "core/brd_indent.h"
#include "core/brd_save.h"
#include "platform/tty/tty_file_io.h"

/*
 * tty_session.h — document lifecycle of the TTY target: open (read →
 * decode → doc → language/diag attach → staleness baseline) and save
 * (serialize → atomic write → committed). UTF-8 paths; the file/doc
 * pair mirrors WinSession without recovery or per-type prefs. The MRU
 * carries the per-path encoding; open/save keep it current.
 */

struct BrdTtyApp;   /* tty_app.h defines it; session edits through it */

typedef struct {
    BrdFile    *file;       /* NULL for a fresh document */
    BrdDoc     *doc;
    char        path[4096];
    bool        has_path;
    BrdEncoding encoding;   /* what the file was decoded as / saves as */
    bool        bom;
    BrdEol      eol_policy;
    BrdLang     lang;
    BrdLang     auto_lang;    /* what the name/head detected before policies */
    bool        lang_manual;  /* the language came from the Syntax menu */
    bool        saved_once;
    bool        recovered;    /* restored from a container: dirty until save */
    TtyFileStat disk;       /* the baseline of the bytes on disk */
} TtySession;

/* The dirty marker: a restored buffer stays modified until its first save
 * (win/mac recovered parity). */
bool tty_session_dirty(const struct BrdTtyApp *a);

void tty_session_init(TtySession *s);
void tty_session_close(TtySession *s);

/* A fresh empty document (brd_doc_new + install + no language). */
void tty_session_install_new(struct BrdTtyApp *a);

/* Full open into the app (switches the doc, attaches language and
 * diagnostics, squeezes the pool). false = a.msg carries the reason. */
bool tty_session_open_file(struct BrdTtyApp *a, const char *path);

/* Same, with an explicit encoding: BRD_ENC_AUTO re-detects; a valid
 * concrete encoding is forced (BOM matching consumed, foreign BOM is
 * data). The actual encoding lands in the MRU entry. */
bool tty_session_open_file_enc(struct BrdTtyApp *a, const char *path,
                               int encoding);

typedef enum {
    TTY_SAVE_OK = 0,
    TTY_SAVE_FAILED,
    TTY_SAVE_NEED_ELEVATE,
    TTY_SAVE_NOT_DURABLE
} TtySaveResult;

/* Serialize + atomic write + committed bookkeeping. FAILED = a.msg; on a
 * permission error NEED_ELEVATE means the guard accepted the elevated
 * path and pending.canonical/requested are ready for the dialog. */
TtySaveResult tty_session_save(struct BrdTtyApp *a);

/* One-line warning for lossy serialization stats; empty when clean. */
void tty_session_save_warning_text(const BrdSaveStats *stats,
                                   BrdEncoding enc, char *out, size_t cap);

/* Save As: write to `path` with the chosen options; the session adopts
 * them only after the write succeeds (or is NOT_DURABLE). On NEED_ELEVATE
 * the target/options live in a.elev.pending_* until the dialog answers. */
TtySaveResult tty_session_save_as(struct BrdTtyApp *a, const char *path,
                                  BrdEncoding encoding, bool bom, BrdEol eol);

/* Enter the TTY_CONFIRM_ELEVATE dialog after NEED_ELEVATE. resume_confirm
 * runs tty_keys_confirm_resume after a committed save (restoring the
 * original confirm_goal); apply_language is the Save As step. */
void tty_session_elevate_enter(struct BrdTtyApp *a, bool resume_confirm,
                               bool apply_language);

/* Drop the pending dirty-action goal of a save/resume chain. */
void tty_session_resume_clear(struct BrdTtyApp *a);

/* User answered the elevation dialog: yes=false cancels; yes=true runs the
 * suspended elevated flow, verifies and commits or rolls back Save As. */
void tty_session_elevate_answer(struct BrdTtyApp *a, bool yes);

/* true when the bytes on disk no longer match the open/save baseline. */
bool tty_session_disk_changed(struct BrdTtyApp *a);

/* Ctrl+S / menu Save: a changed disk asks first (the overwrite confirm). */
void tty_session_save_flow(struct BrdTtyApp *a);

/* Re-read the current path under the session encoding, keeping both
 * panes' caret/scroll/wrap. */
bool tty_session_reload(struct BrdTtyApp *a);

/* Re-read the current path under `encoding` (BRD_ENC_AUTO re-detects);
 * the session and MRU adopt the actual encoding. */
bool tty_session_reload_as(struct BrdTtyApp *a, int encoding);

/* Re-detect language and diagnostics for a new path (Save As): the
 * extension decides the grammar, the doc's head feeds the shebang. */
void tty_session_apply_language(struct BrdTtyApp *a);

/* View → Syntax: -1 = auto (re-detect), 0 = off, else a BrdLang. The
 * choice is persisted in the MRU entry of the current path. */
void tty_session_set_language(struct BrdTtyApp *a, int lang);

/* The current file's [syntax] key: a lowercase extension without the dot,
 * "untitled" when there is no path. */
void tty_session_type_key(const struct BrdTtyApp *a, char *out, size_t cap);

/* Per-type overrides of the current file: syntax is -1 auto, 0 off, else a
 * BrdLang; diag is 0 default, 1 on, 2 off. */
int tty_session_type_syntax(const struct BrdTtyApp *a);
int tty_session_type_diag(const struct BrdTtyApp *a);
void tty_session_set_type_syntax(struct BrdTtyApp *a, int syntax);
void tty_session_set_type_diag(struct BrdTtyApp *a, int diag);

/* Effective indentation of the current file: the per-type overrides over
 * brd_indent_defaults for the effective (or detected) language. */
BrdIndentPrefs tty_session_indent(const struct BrdTtyApp *a);
void tty_session_set_type_tab_size(struct BrdTtyApp *a, int size);
void tty_session_set_type_indent(struct BrdTtyApp *a, int mode);
void tty_session_set_type_vspace(struct BrdTtyApp *a, bool on);

/* The effective menu choice: per-file manual, then the per-type override,
 * then -1 for auto. */
int tty_session_syntax_choice(const struct BrdTtyApp *a);

/* Reattach syntax and diagnostics under the global switches, the per-type
 * override and the manual per-file language. */
void tty_session_apply_policy(struct BrdTtyApp *a);

/* ${config}/bred4/mru.ini → a->mru (a missing file leaves it empty). */
void tty_session_load_mru(struct BrdTtyApp *a);

/* Drop every recent entry and overwrite mru.ini (no merge with disk). */
void tty_session_clear_mru(struct BrdTtyApp *a);

/* Merge a->mru with the disk copy and commit it. */
void tty_session_commit_mru(struct BrdTtyApp *a);

/* ${config}/bred4/paths.ini → a->path_hist and a->path_last_dir. */
void tty_session_load_paths(struct BrdTtyApp *a);

/* Union a->path_hist with the disk copy (local first) and commit it. */
void tty_session_commit_paths(struct BrdTtyApp *a);

/* The directory of a completed file operation becomes the last_dir. */
void tty_session_note_path(struct BrdTtyApp *a, const char *file_path);

/* ${config}/bred4/find.ini → a->prefs; commit merges and writes. */
void tty_session_load_prefs(struct BrdTtyApp *a);
void tty_session_commit_prefs(struct BrdTtyApp *a);

/* ${config}/bred4/settings.ini [tty] applied to the fresh app; the
 * BR4_TTY_COLOR env wins over the file. */
void tty_session_load_settings(struct BrdTtyApp *a);
/* Rewrite the [tty] block; other sections stay (shared settings.ini). */
void tty_session_commit_settings(struct BrdTtyApp *a);
/* The persisted view settings onto a fresh pair of edit states (a
 * document install recreates them). */
void tty_settings_apply(struct BrdTtyApp *a);

/* The pane view into the current MRU entry (exit path). */
void tty_session_capture_view(struct BrdTtyApp *a);
/* Normal shutdown: view/MRU/paths/find plus dirty settings. */
void tty_session_commit_exit(struct BrdTtyApp *a);
