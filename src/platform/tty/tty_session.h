#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "core/brd_doc.h"
#include "core/brd_file.h"
#include "platform/tty/tty_file_io.h"

/*
 * tty_session.h — document lifecycle of the TTY target: open (read →
 * decode → doc → language/diag attach → staleness baseline) and save
 * (serialize → atomic write → committed). UTF-8 paths; the file/doc
 * pair mirrors WinSession without MRU, recovery or per-type prefs
 * (those are T4).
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
    bool        lang_manual;  /* the language came from the Syntax menu */
    bool        saved_once;
    TtyFileStat disk;       /* the baseline of the bytes on disk */
} TtySession;

void tty_session_init(TtySession *s);
void tty_session_close(TtySession *s);

/* A fresh empty document (brd_doc_new + install + no language). */
void tty_session_install_new(struct BrdTtyApp *a);

/* Full open into the app (switches the doc, attaches language and
 * diagnostics, squeezes the pool). false = a.msg carries the reason. */
bool tty_session_open_file(struct BrdTtyApp *a, const char *path);

/* Serialize + atomic write + committed bookkeeping. false = a.msg. */
bool tty_session_save(struct BrdTtyApp *a);

/* true when the bytes on disk no longer match the open/save baseline. */
bool tty_session_disk_changed(struct BrdTtyApp *a);

/* Ctrl+S / menu Save: a changed disk asks first (the overwrite confirm). */
void tty_session_save_flow(struct BrdTtyApp *a);

/* Re-read the current path, keeping both panes' caret/scroll/wrap. */
bool tty_session_reload(struct BrdTtyApp *a);

/* Re-detect language and diagnostics for a new path (Save As): the
 * extension decides the grammar, the doc's head feeds the shebang. */
void tty_session_apply_language(struct BrdTtyApp *a);

/* View → Syntax: -1 = auto (re-detect), 0 = off, else a BrdLang. The
 * choice is persisted in the MRU entry of the current path. */
void tty_session_set_language(struct BrdTtyApp *a, int lang);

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
