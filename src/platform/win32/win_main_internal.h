#pragma once
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include "win_edit.h"
#include "win_ui.h"
#include "win_statusbar.h"
#include "win_file_io.h"
#include "win_doc_load.h"
#include "win_recovery.h"
#include "win_recovery_spawn.h"
#include "win_session.h"
#include "win_mru.h"
#include "win_toast.h"
#include "win_log.h"
#include "win_vmem.h"
#include "win_dlg_open.h"
#include "win_dlg_save.h"
#include "win_print.h"
#include "win_file_type.h"
#include "win_find.h"
#include "core/brd_file.h"
#include "core/brd_doc.h"
#include "core/brd_save.h"
#include "core/brd_detect.h"
#include "core/brd_grid.h"
#include "core/lex/brd_lex.h"
#include "core/brd_oom.h"
#include "core/flo_pool.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#define MAIN_WND_CLASS   L"Bred4MainWnd"
#define DOC_MARKER_CLASS L"Bred4DocPath"
#define IDM_FILE_FIRST   200
#ifndef BRED4_PRODUCT_VERSION
#define BRED4_PRODUCT_VERSION "dev"
#endif
#define BRED4_WIDE_LITERAL_(s) L##s
#define BRED4_WIDE_LITERAL(s)  BRED4_WIDE_LITERAL_(s)
#define APP_VERSION            BRED4_WIDE_LITERAL(BRED4_PRODUCT_VERSION)
#define MRU_MENU_PATH_CHARS  65
#define TITLE_PATH_CHARS     128

typedef enum {
    IDM_FILE_NEW = IDM_FILE_FIRST,
    IDM_FILE_OPEN,
    IDM_FILE_SAVE,
    IDM_FILE_SAVE_AS,
    IDM_FILE_PRINT,
    IDM_FILE_COPY_PATH,
    IDM_FILE_EXIT,
    IDM_RELOAD_FIRST,           /* submenu: AUTO first, then the encodings */
    IDM_RELOAD_AUTO = IDM_RELOAD_FIRST,
    IDM_RELOAD_ENC_FIRST,
    IDM_RELOAD_ENC_LAST = IDM_RELOAD_ENC_FIRST + 31,
    IDM_RELOAD_MENU = IDM_RELOAD_ENC_LAST + 1,
    IDM_FILE_MRU_CLEAR = 300,
    IDM_FILE_MRU_EMPTY,
    IDM_FILE_MRU_FIRST = 310,
    IDM_FILE_MRU_LAST  = IDM_FILE_MRU_FIRST + BRD_MRU_CAP - 1,
    IDM_SEARCH_NEXT_UNDECODABLE = 400,
    IDM_SEARCH_PREV_UNDECODABLE,
    IDM_SEARCH_NEXT_ERROR,
    IDM_SEARCH_PREV_ERROR,
    IDM_SEARCH_FIND,
    IDM_SEARCH_REPLACE,
    IDM_SEARCH_FIND_NEXT,
    IDM_SEARCH_FIND_PREV,
    IDM_SEARCH_GOTO,
    IDM_VIEW_WRAP = 500,
    IDM_VIEW_INVIS,
    IDM_VIEW_SPLIT,
    IDM_VIEW_LINE_NUMBERS,
    IDM_VIEW_SYNTAX,
    IDM_VIEW_SYNTAX_AUTO,
    IDM_VIEW_SYNTAX_OFF,
    IDM_VIEW_SYNTAX_FIRST = 530,
    IDM_VIEW_SYNTAX_LAST  = IDM_VIEW_SYNTAX_FIRST + 63,
    IDM_EDIT_UNDO = 600,
    IDM_EDIT_REDO,
    IDM_EDIT_CUT,
    IDM_EDIT_COPY,
    IDM_EDIT_PASTE,
    IDM_EDIT_PASTE_PLAIN,
    IDM_EDIT_DELETE,
    IDM_EDIT_SELECT_ALL,
    IDM_EDIT_CONVERT_SPACES,
    IDM_EDIT_CONVERT_TABS,
    IDM_EDIT_CONVERT_MENU,          /* popup id: greys the whole submenu  */
    IDM_EDIT_TRIM_TRAILING,
    IDM_TOOLS_SETTINGS = 700,
    IDM_TOOLS_SETTINGS_TYPE,        /* Alt+Enter: dialog on Current type */
    IDM_HELP_ABOUT = 800,
    IDM_HELP_UPDATE,
} WinMainCmd;

/* The syntax menu maps language N to IDM_VIEW_SYNTAX_FIRST + N - 1;
 * BrdLang is append-only, so the id block has to cover every language. */
_Static_assert(BRD_LANG_COUNT - 1 <= IDM_VIEW_SYNTAX_LAST - IDM_VIEW_SYNTAX_FIRST + 1,
               "syntax menu outgrew its command-id block");

/* Runtime options; both are persisted in [settings]. */
extern HWND g_toolbar, g_status, g_main;
extern HWND g_marker;
extern HWND g_panes[2];
extern HWND g_active_pane;
extern bool g_split_on;
extern WinUiState g_ui;
extern UINT g_dpi;
extern HINSTANCE g_inst;
extern FloPool *g_pool;
/* Loading builds the new document in a fresh pool; the old pool is
 * destroyed only after the session has closed its document and adopted
 * the new one. */
FloPool *win_pool_create(void);
void     win_pool_replace(FloPool *new_pool);
extern WinSession g_session;

void win_main_layout(void);
void win_main_toast_relayout(void);
HWND win_toolbar_create(HWND parent, HINSTANCE inst, UINT dpi);
void win_toolbar_set_dpi(UINT dpi);
void win_toolbar_update_state(void);
void win_toolbar_refresh_clipboard(void);
void win_toolbar_tip(int cmd, WCHAR *out, int cap);
void win_toolbar_destroy(void);
extern HACCEL g_accel;
extern int g_dlg_depth;

/* Modal-dialog depth: activation disk checks are suppressed while > 0. */
void win_modal_enter(void);
void win_modal_leave(void);
extern BrdMru g_mru;
extern bool g_mru_loaded;
extern HMENU g_recent_menu;
extern HMENU g_file_menu;
extern HMENU g_search_menu;
extern HMENU g_view_menu;
extern HMENU g_edit_menu;
extern size_t g_mru_cmd_entry[BRD_MRU_CAP];
extern size_t g_mru_cmd_count;
extern WCHAR g_recovery_file[MAX_PATH];
extern BrdViewPersist g_pending_view;
extern bool g_has_pending_view;
extern WINDOWPLACEMENT g_pending_placement;
extern bool g_has_pending_placement;

enum {
    DLG_BTN_RELOAD = 100,
    DLG_BTN_OVERWRITE,
    DLG_BTN_RESTORE,
    DLG_BTN_OPEN_DISK,
    DLG_BTN_SAVE,
    DLG_BTN_DISCARD,
    DLG_BTN_RELOAD_NOW,
    DLG_BTN_ELEVATE,
    DLG_BTN_ELEVATE_SAVE_AS,
};

/* Functions used across the win_main TUs. */
void panes_detach_doc(void);
void panes_set_doc(BrdDoc *doc);
void win_main_apply_language_policy(void);
void recovery_forget(void);
double qpc_ms(LARGE_INTEGER from, LARGE_INTEGER to);
int dlg_buttons(PCWSTR icon, const WCHAR *instruction, const WCHAR *content, const TASKDIALOG_BUTTON *btns, UINT n, int default_id, int cancel_id);
const WCHAR *file_name_only(const WCHAR *path);
void doc_ui_refresh(void);
void apply_pending_placement(void);
void apply_pending_view(void);
void recovery_unclaim_tracked(void);
bool recovery_install(const WCHAR *claim, bool use_placement, WinRecoveryLoadStatus *out_status);
void recovery_quarantine_claim(const WCHAR *claim, WinRecoveryLoadStatus status);
bool recovery_write_if_dirty(void);
void recovery_note_edit(void);
void recovery_flush_background(void);
void recovery_drop_current(void);
void recovery_shutdown(void);
void recovery_session_end_unblock(void);
bool doc_load_enc(const WCHAR *path, int enc);
bool doc_load_enc_lang(const WCHAR *path, int enc, const char *lang);
bool doc_open_with_recovery(const WCHAR *path, int enc, const char *lang,
                            bool *out_from_recovery, DWORD *out_err);
bool prompt_save_changes(void);
void app_close_request(void);
void doc_new(void);
bool doc_reload_preserve_view(int enc);
bool doc_save(void);
bool save_as_flow(void);
bool save_as_flow_at(const WCHAR *initial_path);
void reload_as_flow(int enc);
void build_menus(HINSTANCE inst);
HMENU win_main_menu_help(void);
void file_menu_update_state(void);
void edit_menu_update_state(void);
void search_menu_update_state(void);
void view_menu_update_state(void);
void syntax_menu_update_state(void);
void syntax_show_dropdown(const NMTOOLBARW *nmtb);
void win_edit_context_menu_show(HWND pane, POINT pt);
void mru_ensure_loaded(void);
void mru_capture_view(void);
void mru_touch_current(void);
void mru_fill_menu(HMENU menu);
void mru_show_dropdown(const NMTOOLBARW *nmtb);
void mru_open_entry(size_t idx);
void activate_disk_check(void);
void recovery_toast(int restored, bool primary_restored, bool child);

