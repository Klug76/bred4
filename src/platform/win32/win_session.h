#pragma once
#include <windows.h>
#include <stdbool.h>
#include <stdint.h>
#include "win_file_io.h"
#include "win_recovery.h"
#include "win_prefs.h"
#include "core/brd_file.h"
#include "core/brd_doc.h"
#include "core/lex/brd_lang.h"
#include "core/diag/brd_diag.h"

/*
 * win_session.h — the single owner of the current document and its
 * serialization state.
 *
 * A session owns one BrdDoc and the BrdFile behind it (doc->file == file;
 * file is NULL for a new document) plus the metadata that has no home in
 * either: path/canon, the save target encoding/BOM/EOL policy, the
 * requested MRU encoding, the disk stat of the loaded file. Documents are
 * replaced only through win_session_install_*(), which close the outgoing
 * doc and then its file.
 *
 * dirty follows the core rule (brd_edit_dirty): the document state is the
 * history state id compared with the saved baseline, so undo back to it is
 * clean again; untitled and recovery stay sticky until the first save. A
 * save stamps the baseline (brd_doc_mark_saved), a pathful load stamps it
 * without sealing (brd_doc_mark_loaded). The field is written only by this
 * module; callers ask win_session_dirty().
 *
 * diskPending is a separate axis: a disk divergence was reported and has
 * not been resolved by a save or reload. It keeps Save available on a
 * clean buffer and drives the status-bar notice, but it never makes the
 * document dirty and adds no quit prompt.
 *
 * One documented exception: the open dialog's preview owns a transient
 * BrdDoc/BrdFile pair outside the session (PreviewDoc in win_dlg_open.c).
 * It is never dirty, saved, listed in MRU or captured into recovery.
 */

typedef struct {
    WCHAR        path[MAX_PATH];        /* empty = NoName */
    WCHAR        canon[MAX_PATH];       /* path captured while the file is hot */
    int32_t      mru_encoding;          /* requested encoding or BRD_ENC_AUTO */
    BrdEncoding  encoding;
    bool         bom;
    BrdEol       eol_policy;            /* BRD_EOL_NONE = as-is */
    char         lang[16];              /* per-file syntax or "" = auto */
    bool         dirty;
    bool         saved_once;            /* dirty becomes sticky after it */
    bool         recovered;             /* installed from a recovery container */
    uint64_t     recovered_time_ft;     /* container timestamp (FILETIME) */
    bool         rec_paused;            /* autosave off: snapshot over the cap */
    bool         rec_failed;            /* the last autosave write failed */
    WinFileStat  notified;              /* disk state already reported */
    bool         has_notified;          /* notified is valid */
    WinFileStat  disk;                  /* mtime/size of the loaded file */
} WinDocMeta;

/* Called on the thread that installs or destroys the session (UI), before
 * the outgoing document is closed: the app tears down anything that still
 * reads the old BrdDoc (the print session). */
typedef void (*WinSessionReplaceHook)(void *ud);

typedef struct {
    WinDocMeta meta;
    BrdFile   *file;
    BrdDoc    *doc;
    bool       diag_enabled;   /* per-type policy for the current doc */
    uint32_t   diag_limit;     /* 0 = no cap */
    BrdDiagLang diag_lang;     /* validator of the current doc */
    uint32_t   diag_mode;      /* language-specific mode */
    char       diag_schema_key[MAX_PATH * 3];   /* JSON schema; "" = none */
    BrdLang    auto_lang;      /* detected before the per-type policy */
    WinSessionReplaceHook replace_hook;
    void                 *replace_ud;
} WinSession;

void win_session_init(WinSession *s);

void win_session_set_replace_hook(WinSession *s, WinSessionReplaceHook fn,
                                  void *ud);

/* Closes the document, then the file. */
void win_session_destroy(WinSession *s);

/* Installs adopt both objects; the outgoing pair is closed. */
void win_session_install_new(WinSession *s, BrdDoc *doc);
void win_session_install_file(WinSession *s, BrdFile *file, BrdDoc *doc,
                              const WCHAR *path, BrdEncoding enc, bool bom,
                              int32_t mru_encoding, const char *lang,
                              const WinFileStat *disk);
void win_session_install_recovery(WinSession *s, BrdFile *file, BrdDoc *doc,
                                  const RecoveryInfo *info);

/* A committed save makes path/encoding/BOM/EOL the new target and turns
 * the document clean; saved_once keeps later unsaved edits dirty. */
void win_session_save_committed(WinSession *s, const WCHAR *path,
                                BrdEncoding enc, bool bom, BrdEol eol);

/* Re-applies the dirty rule after BRED4WM_DOC_CHANGED. Returns true when
 * the state flipped and the title needs an update. */
bool win_session_note_doc_changed(WinSession *s);

bool win_session_dirty(const WinSession *s);

/* A reported disk divergence is still unresolved. */
bool win_session_disk_pending(const WinSession *s);

/* Save availability: unsaved content or an unresolved disk divergence. */
bool win_session_save_enabled(const WinSession *s);

/* Records the stat the user has just been told about. */
void win_session_note_disk_notice(WinSession *s, const WinFileStat *cur);

/* Manual per-file language; BRD_LANG_NONE stores an explicit "off" and
 * re-attaches immediately. The choice is persisted with MRU/recovery. */
bool win_session_set_language(WinSession *s, BrdLang lang);

/* Applies the per-type diagnostics policy to the current document.
 * Returns true when the pass was attached or detached. */
bool win_session_configure_diagnostics(WinSession *s, bool enabled,
                                       uint32_t max_spans);
/* Re-attaches from the stored per-file choice, or re-runs detection when
 * it is empty; used after a settings change. */
void win_session_refresh_language(WinSession *s);
/* Auto = forget the per-file choice and re-detect; the caller then applies
 * the per-type/global settings policy. */
void win_session_set_language_auto(WinSession *s);

/* True when the document contains anything selectable or searchable:
 * more than one line, or a non-empty first line. A fresh NoName document
 * (one empty line) is empty. */
bool win_session_has_text(const WinSession *s);

/* Compares a fresh stat of the document path with the loaded one. */
bool win_session_disk_matches(const WinSession *s, const WinFileStat *cur);

typedef enum {
    WIN_SAVE_OK = 0,        /* the baseline still describes the disk */
    WIN_SAVE_CHANGED,       /* the file exists with another stat */
    WIN_SAVE_REMOVED,       /* the file is gone */
} WinSaveConflict;

/* Classifies a fresh stat of the save target against the baseline. */
WinSaveConflict win_session_save_conflict(const WinSession *s,
                                          const WinFileStat *cur);

/* What the frame should do on activation after a disk-change check. A
 * return to the baseline clears the recorded notice (self-heal); any other
 * answer leaves it to the caller, which records the new snapshot with
 * win_session_note_disk_notice() before showing UI. */
typedef enum {
    WIN_ACT_NONE = 0,       /* no path, already notified, modal, or unchanged */
    WIN_ACT_TOAST,
    WIN_ACT_ASK_CLEAN,
    WIN_ACT_ASK_DIRTY,
    WIN_ACT_AUTO_RELOAD,
} WinActivateAction;

WinActivateAction win_session_activate_action(WinSession *s,
                                              const WinFileStat *cur,
                                              WinReloadOnActivate mode,
                                              bool modal_open);

/* Fills the session-owned half of a recovery record (path, save target,
 * base disk stat); view/placement stay with the caller. */
void win_session_fill_recovery_info(const WinSession *s, RecoveryInfo *info);

int32_t win_session_mru_encoding(const WinSession *s);
