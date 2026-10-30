#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include "win_edit.h"
#include "win_file_io.h"
#include "win_recovery.h"
#include "win_mru.h"
#include "win_toast.h"
#include "win_log.h"
#include "win_vmem.h"
#include "win_dlg_open.h"
#include "win_dlg_save.h"
#include "core/brd_file.h"
#include "core/brd_doc.h"
#include "core/brd_save.h"
#include "core/brd_detect.h"
#include "core/brd_grid.h"
#include "core/brd_oom.h"
#include "core/flo_pool.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#define MAIN_WND_CLASS   L"Bred4MainWnd"
#define DOC_MARKER_CLASS L"Bred4DocPath"
#define IDM_ASSET_FIRST  100
#define IDM_FILE_FIRST   200
#define APP_VERSION      L"0.1"

/* File menu command ids. */
typedef enum {
    IDM_FILE_NEW = IDM_FILE_FIRST,
    IDM_FILE_OPEN,
    IDM_FILE_SAVE,
    IDM_FILE_SAVE_AS,
    IDM_FILE_EXIT,
    IDM_RELOAD_FIRST,           /* submenu: AUTO first, then the encodings */
    IDM_RELOAD_AUTO = IDM_RELOAD_FIRST,
    IDM_RELOAD_UTF8,
    IDM_RELOAD_UTF16_LE,
    IDM_RELOAD_UTF16_BE,
    IDM_RELOAD_CP1251,
    IDM_RELOAD_CP866,
    IDM_RELOAD_KOI8R,
    IDM_RELOAD_MENU,
    IDM_FILE_MRU_CLEAR = 300,
    IDM_FILE_MRU_EMPTY,
    IDM_FILE_MRU_FIRST = 310,
    IDM_FILE_MRU_LAST  = IDM_FILE_MRU_FIRST + BRD_MRU_CAP - 1,
    IDM_SEARCH_NEXT_UNDECODABLE = 400,
    IDM_SEARCH_PREV_UNDECODABLE,
    IDM_VIEW_WRAP = 500,
    IDM_VIEW_INVIS,
} WinMainCmd;

/* Serialization state of the current document: path/encoding/BOM live
 * here, not in BrdFile, so a File New document has them too. */
typedef struct {
    WCHAR        path[MAX_PATH];        /* empty = NoName */
    WCHAR        canon[MAX_PATH];       /* path captured while the file is hot */
    int32_t      mru_encoding;          /* requested encoding or BRD_MRU_ENC_AUTO */
    BrdEncoding  encoding;
    bool         bom;
    BrdEol       eol_policy;            /* BRD_EOL_NONE = as-is */
    bool         dirty;
    bool         saved_once;            /* dirty becomes sticky after it */
    bool         notified_changed;      /* activation prompt/toast once per state */
    WinFileStat  disk;                  /* mtime/size of the loaded file */
} DocMeta;

#ifndef BRED4_ASSETS_DIR
#define BRED4_ASSETS_DIR L"assets"
#endif

static HWND       g_toolbar, g_status, g_main;
static HWND       g_marker;
static HWND       g_panes[2];
static HWND       g_active_pane;
static bool       g_split_on;
static UINT       g_dpi = 96;
static HINSTANCE  g_inst;
static FloPool   *g_pool;
static BrdFile   *g_file;
static BrdDoc     *g_doc;
static DocMeta    g_meta;
static WCHAR    **g_asset_paths;
static int        g_asset_count;
static HACCEL     g_accel;

/* Options are compiled in until a settings UI exists (see PLAN backlog). */
typedef struct {
    bool prompt_reload_on_activate;
} WinOptions;

static WinOptions g_opt = { .prompt_reload_on_activate = true };
static int        g_dlg_depth;

static BrdMru     g_mru;
static bool       g_mru_loaded;
static HMENU      g_recent_menu;
static HMENU      g_file_menu;
static HMENU      g_search_menu;
static HMENU      g_view_menu;
static size_t     g_mru_cmd_entry[BRD_MRU_CAP];
static size_t     g_mru_cmd_count;

/* Recovery state: the tracked file is the one this window rewrites at
 * session end; the pending view/placement belong to a just-restored
 * document and are applied once the final geometry exists. */
static WCHAR      g_recovery_file[MAX_PATH];
static BrdView    g_pending_view;
static bool       g_has_pending_view;
static WINDOWPLACEMENT g_pending_placement;
static bool       g_has_pending_placement;

static void panes_set_doc(BrdDoc *doc)
{
    for (int i = 0; i < 2; i++)
        if (g_panes[i]) win_edit_set_doc(g_panes[i], doc);
}

static void panes_set_dpi(UINT dpi)
{
    for (int i = 0; i < 2; i++)
        if (g_panes[i]) win_edit_set_dpi(g_panes[i], dpi);
}

static int pane_index(HWND pane)
{
    for (int i = 0; i < 2; i++)
        if (g_panes[i] == pane) return i;
    return -1;
}

static void free_doc(void)
{
    if (g_doc) {
        brd_doc_close(g_doc);
        g_doc = NULL;
    }
    if (g_file) {
        brd_file_close(g_file);
        g_file = NULL;
    }
}

static void recovery_forget(void)
{
    if (!g_recovery_file[0]) return;
    win_recovery_delete(g_recovery_file);
    win_log(WIN_LOG_INFO, "recovery: dropped %ls", g_recovery_file);
    g_recovery_file[0] = 0;
}

static double qpc_ms(LARGE_INTEGER from, LARGE_INTEGER to)
{
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    return (double)(to.QuadPart - from.QuadPart) * 1000.0
         / (double)freq.QuadPart;
}

/* -1 = auto-detect (the ext hint feeds the detector); otherwise an
 * explicit BrdEncoding for a no-BOM file (Reload As). */
static void update_status_doc(void);
static bool doc_load_enc(const WCHAR *path, int enc);
static bool doc_load_enc_err(const WCHAR *path, int enc, DWORD *out_err);
static void mru_capture_view(void);
static void mru_touch_current(void);

enum {
    DLG_BTN_RELOAD = 100,
    DLG_BTN_OVERWRITE,
    DLG_BTN_RESTORE,
    DLG_BTN_OPEN_DISK,
    DLG_BTN_SAVE,
    DLG_BTN_DISCARD,
    DLG_BTN_RELOAD_NOW,
};

/* Explicit button labels instead of Yes/No; Esc, close and a failed
 * dialog all return cancel_id (a safe no-op for every caller). */
static int dlg_buttons(PCWSTR icon, const WCHAR *instruction,
                       const WCHAR *content,
                       const TASKDIALOG_BUTTON *btns, UINT n,
                       int default_id, int cancel_id)
{
    TASKDIALOGCONFIG cfg = { 0 };
    cfg.cbSize = sizeof cfg;
    cfg.hwndParent = g_main;
    cfg.hInstance = g_inst;
    cfg.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION
                | TDF_POSITION_RELATIVE_TO_WINDOW;
    cfg.pszWindowTitle = L"Bred4";
    cfg.pszMainIcon = icon;
    cfg.pszMainInstruction = instruction;
    cfg.pszContent = content;
    cfg.pButtons = btns;
    cfg.cButtons = n;
    cfg.nDefaultButton = default_id;

    int rc = cancel_id;
    g_dlg_depth++;
    HRESULT hr = TaskDialogIndirect(&cfg, &rc, NULL, NULL);
    g_dlg_depth--;
    if (FAILED(hr)) {
        win_log(WIN_LOG_ERROR, "task dialog failed: 0x%08X", (unsigned)hr);
        return cancel_id;
    }
    return rc;
}

static const WCHAR *file_name_only(const WCHAR *path)
{
    const WCHAR *slash = wcsrchr(path, L'\\');
    const WCHAR *slash2 = wcsrchr(path, L'/');
    if (slash2 > slash) slash = slash2;
    return slash ? slash + 1 : path;
}

static void dir_name_only(const WCHAR *path, WCHAR out[MAX_PATH])
{
    out[0] = 0;
    if (!path || !path[0]) return;
    wcsncpy(out, path, MAX_PATH - 1);
    out[MAX_PATH - 1] = 0;
    WCHAR *slash = wcsrchr(out, L'\\');
    WCHAR *slash2 = wcsrchr(out, L'/');
    if (slash2 > slash) slash = slash2;
    if (slash) *slash = 0;
    size_t n = wcslen(out);
    if (n == 2 && out[1] == L':') {
        out[2] = L'\\';
        out[3] = 0;
    }
}

static void update_title(void)
{
    WCHAR buf[MAX_PATH + 64];
    const WCHAR *name = g_meta.path[0] ? file_name_only(g_meta.path)
                                       : L"NoName";
    swprintf(buf, MAX_PATH + 64, L"%ls%ls - Bred4.%ls",
             g_meta.dirty ? L"*" : L"", name, APP_VERSION);
    SetWindowTextW(g_main, buf);
}

/* Hidden child carrying the canonical document path: another instance
 * finds it with FindWindowExW + GetWindowTextW (documented cross-process
 * caption read, no SendMessage and no UIPI dependency). */
static void update_doc_marker(void)
{
    if (!g_marker) return;
    SetWindowTextW(g_marker, g_meta.canon);
}

static void clamp_placement(WINDOWPLACEMENT *wp)
{
    RECT *r = &wp->rcNormalPosition;
    if (r->right <= r->left || r->bottom <= r->top) return;

    HMONITOR mon = MonitorFromRect(r, MONITOR_DEFAULTTONULL);
    if (!mon)
        mon = MonitorFromPoint((POINT){ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) return;

    const RECT w = mi.rcWork;
    int width  = r->right - r->left;
    int height = r->bottom - r->top;
    if (width > w.right - w.left) width = w.right - w.left;
    if (height > w.bottom - w.top) height = w.bottom - w.top;

    if (r->left < w.left) r->left = w.left;
    if (r->top < w.top) r->top = w.top;
    r->right  = r->left + width;
    r->bottom = r->top + height;
    if (r->right > w.right) {
        r->right = w.right;
        r->left = r->right - width;
    }
    if (r->bottom > w.bottom) {
        r->bottom = w.bottom;
        r->top = r->bottom - height;
    }
}

static void apply_pending_placement(void)
{
    if (!g_has_pending_placement) return;
    g_has_pending_placement = false;
    clamp_placement(&g_pending_placement);
    SetWindowPlacement(g_main, &g_pending_placement);
}

static void apply_pending_view(void)
{
    if (!g_has_pending_view) return;
    g_has_pending_view = false;
    if (!g_active_pane) g_active_pane = g_panes[0];
    if (!g_active_pane) return;
    win_edit_restore_view_at_cell(g_active_pane, &g_pending_view,
                                  g_pending_view.caret_cell);
    SendMessageW(g_main, BRED4WM_CARET, (WPARAM)g_active_pane, 0);
}

/* A primary restore keeps its claim until the fan-out is done: the claim
 * is invisible to the *.brd scan, so the same document cannot be spawned
 * into a second window. */
static void recovery_unclaim_tracked(void)
{
    if (!g_recovery_file[0]) return;
    WCHAR base[MAX_PATH];
    if (win_recovery_unclaim(g_recovery_file, base)) {
        wcsncpy(g_recovery_file, base, MAX_PATH - 1);
        g_recovery_file[MAX_PATH - 1] = 0;
        win_log(WIN_LOG_INFO, "recovery: tracking %ls", g_recovery_file);
    }
}

/* Replaces the current document with a claimed recovery. use_placement
 * is true only for startup restores; Open/DnD keeps the window geometry.
 * The claim stays tracked until the caller finishes its startup work. */
static bool recovery_install(const WCHAR *claim, bool use_placement,
                             WinRecoveryLoadStatus *out_status)
{
    RecoveryInfo info;
    BrdFile *file = NULL;
    BrdDoc *doc = win_recovery_load_ex(claim, g_pool, &info, &file,
                                       out_status);
    if (!doc) {
        win_log(WIN_LOG_ERROR, "recovery: load failed: %ls", claim);
        win_toast_show(L"A recovered document could not be restored.");
        return false;
    }

    brd_grid_recompute_max_cells(doc);
    recovery_forget();
    free_doc();
    flo_squeeze(g_pool);
    g_file = file;
    g_doc  = doc;
    panes_set_doc(doc);

    wcsncpy(g_meta.path, info.path, MAX_PATH - 1);
    g_meta.path[MAX_PATH - 1] = 0;
    wcsncpy(g_meta.canon, info.path, MAX_PATH - 1);
    g_meta.canon[MAX_PATH - 1] = 0;
    g_meta.encoding   = info.save_encoding;
    g_meta.mru_encoding = info.save_encoding;
    g_meta.bom        = info.save_bom;
    g_meta.eol_policy = info.eol_policy;
    g_meta.disk       = info.disk;
    g_meta.dirty      = true;
    g_meta.saved_once = true;
    g_meta.notified_changed = false;
    if (info.eol_policy != BRD_EOL_NONE)
        g_doc->paste_eol = info.eol_policy;

    memset(&g_pending_view, 0, sizeof(g_pending_view));
    g_pending_view.doc        = g_doc;
    g_pending_view.caret_row  = info.caret_row;
    g_pending_view.caret_col  = info.caret_col;
    g_pending_view.caret_cell = info.caret_cell;
    g_pending_view.h_scroll   = info.h_scroll;
    g_pending_view.v_scroll   = info.v_scroll;
    g_has_pending_view = true;

    g_has_pending_placement = false;
    if (use_placement) {
        g_pending_placement = info.placement;
        g_has_pending_placement = true;
    }

    wcsncpy(g_recovery_file, claim, MAX_PATH - 1);
    g_recovery_file[MAX_PATH - 1] = 0;

    update_title();
    update_status_doc();
    update_doc_marker();
    win_log(WIN_LOG_INFO, "recovery: restored %ls (%d lines, claim %ls)",
            info.path[0] ? info.path : L"NoName", g_doc->line_count,
            g_recovery_file);
    return true;
}

/* A failed restore must not destroy the snapshot: put the claim back under
 * its .brd name and move it out of the scan namespace. A pool-budget
 * refusal is kept as .oversize, any other failure as .bad. */
static void recovery_quarantine_claim(const WCHAR *claim,
                                      WinRecoveryLoadStatus status)
{
    WCHAR file[MAX_PATH];
    if (!win_recovery_unclaim(claim, file)) {
        win_recovery_quarantine(claim, L"bad", NULL);
        return;
    }
    win_recovery_quarantine(file,
        status == WIN_RECOVERY_LOAD_NO_POOL ? L"oversize" : L"bad", NULL);
}

static void recovery_write_if_dirty(void)
{
    if (!g_doc || !g_meta.dirty) {
        recovery_forget();
        return;
    }

    RecoveryInfo info;
    memset(&info, 0, sizeof(info));
    if (g_meta.canon[0]) {
        wcsncpy(info.path, g_meta.canon, MAX_PATH - 1);
        info.path[MAX_PATH - 1] = 0;
    } else if (g_meta.path[0]) {
        if (!win_path_lexical(g_meta.path, info.path)) {
            wcsncpy(info.path, g_meta.path, MAX_PATH - 1);
            info.path[MAX_PATH - 1] = 0;
        }
    }
    info.save_encoding = g_meta.encoding;
    info.save_bom      = g_meta.bom;
    info.eol_policy    = g_meta.eol_policy;
    info.disk          = g_meta.disk;

    HWND pane = g_active_pane ? g_active_pane : g_panes[0];
    if (pane) {
        BrdView v;
        memset(&v, 0, sizeof(v));
        win_edit_get_view(pane, &v);
        info.caret_row  = v.caret_row;
        info.caret_col  = v.caret_col;
        info.caret_cell = v.caret_cell;
        info.h_scroll   = v.h_scroll;
        info.v_scroll   = v.v_scroll;
    }
    if (g_main) {
        info.placement.length = (UINT)sizeof(WINDOWPLACEMENT);
        GetWindowPlacement(g_main, &info.placement);
    }

    if (!win_recovery_write(g_doc, &info, g_recovery_file))
        win_log(WIN_LOG_ERROR, "recovery: write failed");
}

/* Restore a minimized window and ask the shell for the foreground.
 * Returns false when the request was refused. */
static bool main_bring_to_front(HWND h)
{
    if (IsIconic(h)) ShowWindowAsync(h, SW_RESTORE);
    return SetForegroundWindow(h) != 0;
}

/* CLI startup: a second launch of a file that is already open brings the
 * existing window up instead of creating another one. Marker titles are
 * canonical, so comparing them against the lexical CLI path first avoids
 * opening any file at all; the canonical pass is the 8.3/symlink fallback. */
static bool activate_matching(const WCHAR *target)
{
    for (HWND h = FindWindowExW(NULL, NULL, MAIN_WND_CLASS, NULL); h;
         h = FindWindowExW(NULL, h, MAIN_WND_CLASS, NULL)) {
        if (h == g_main) continue;
        HWND marker = FindWindowExW(h, NULL, DOC_MARKER_CLASS, NULL);
        if (!marker) continue;
        WCHAR title[MAX_PATH];
        int n = GetWindowTextW(marker, title, MAX_PATH);
        if (n <= 0) continue;
        if (CompareStringOrdinal(title, -1, target, -1, TRUE) != CSTR_EQUAL)
            continue;

        if (!main_bring_to_front(h)) {
            FLASHWINFO fi;
            memset(&fi, 0, sizeof(fi));
            fi.cbSize  = (UINT)sizeof(fi);
            fi.hwnd    = h;
            fi.dwFlags = FLASHW_ALL | FLASHW_TIMERNOFG;
            FlashWindowEx(&fi);
        }
        win_log(WIN_LOG_INFO, "activate: existing window for %ls", target);
        return true;
    }
    return false;
}

static bool activate_existing(const WCHAR *path)
{
    WCHAR lex[MAX_PATH];
    if (!win_path_lexical(path, lex) || !lex[0]) return false;
    if (activate_matching(lex)) return true;

    WCHAR canon[MAX_PATH];
    if (!win_path_canonical(path, canon) || !canon[0]) return false;
    if (CompareStringOrdinal(canon, -1, lex, -1, TRUE) == CSTR_EQUAL)
        return false;
    return activate_matching(canon);
}

/* The fan-out parent is a bred4 process: find its main window so a child
 * can insert itself directly below it instead of covering it. */
static HWND find_main_window_for_pid(DWORD pid)
{
    if (!pid) return NULL;
    for (HWND h = FindWindowExW(NULL, NULL, MAIN_WND_CLASS, NULL); h;
         h = FindWindowExW(NULL, h, MAIN_WND_CLASS, NULL)) {
        if (h == g_main) continue;
        DWORD wpid = 0;
        GetWindowThreadProcessId(h, &wpid);
        if (wpid == pid) return h;
    }
    return NULL;
}

static void meta_after_load(const WCHAR *path, BrdEncoding enc, bool bom)
{
    if (path) {
        wcsncpy(g_meta.path, path, MAX_PATH - 1);
        g_meta.path[MAX_PATH - 1] = 0;
        /* CMake-style source paths carry forward slashes; the file APIs
         * accept them but the file dialogs reject the name outright
         * (FNERR_INVALIDFILENAME) */
        for (WCHAR *p = g_meta.path; *p; p++)
            if (*p == L'/') *p = L'\\';
    } else {
        g_meta.path[0] = 0;
    }
    if (g_meta.path[0]) {
        if (!win_path_canonical(g_meta.path, g_meta.canon)) {
            wcsncpy(g_meta.canon, g_meta.path, MAX_PATH - 1);
            g_meta.canon[MAX_PATH - 1] = 0;
        }
    } else {
        g_meta.canon[0] = 0;
    }
    g_meta.encoding   = enc;
    g_meta.bom        = bom;
    g_meta.eol_policy = BRD_EOL_NONE;
    g_meta.dirty      = false;
    g_meta.saved_once = false;
    g_meta.notified_changed = false;
    g_meta.disk       = win_file_stat(g_meta.path);
    update_title();
    update_status_doc();
    update_doc_marker();
}

static void meta_after_new(void)
{
    g_meta.path[0]    = 0;
    g_meta.canon[0]   = 0;
    g_meta.mru_encoding = BRD_MRU_ENC_AUTO;
    g_meta.encoding   = BRD_ENC_UTF8;
    g_meta.bom        = false;
    g_meta.eol_policy = BRD_EOL_NONE;
    g_meta.dirty      = false;
    g_meta.saved_once = false;
    g_meta.notified_changed = false;
    g_meta.disk.exists = false;
    if (g_doc) g_doc->paste_eol = BRD_EOL_CRLF;
    update_title();
    update_status_doc();
    update_doc_marker();
}

static bool doc_load_enc_err(const WCHAR *path, int enc, DWORD *out_err)
{
    if (out_err) *out_err = 0;

    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);

    bool enc_auto = enc == BRD_DET_AUTO;

    uint8_t *buf = NULL;
    size_t len = 0;
    if (!win_file_read_bytes(path, &buf, &len, out_err)) {
        win_log(WIN_LOG_ERROR, "open failed: %ls", path);
        win_toast_show_path(L"Cannot open file: ", path);
        return false;
    }

    if (enc == BRD_DET_AUTO) {
        size_t slice = len < BRD_DETECT_SLICE ? len : BRD_DETECT_SLICE;
        enc = (int)brd_detect_no_bom(buf, slice, win_dlg_ext_hint(path));
    }

    /* auto keeps BOM priority; an explicit pick overrides it (force) */
    bool auto_enc = enc_auto;
    BrdFile *file = auto_enc
        ? brd_file_from_mem_enc(buf, len, (BrdEncoding)enc)
        : brd_file_from_mem_force(buf, len, (BrdEncoding)enc);
    if (!file) return false;
    BrdDoc *doc = brd_doc_from_file(file, g_pool);
    if (!doc) {
        size_t need = brd_doc_line_array_bytes(file->line_count);
        if (need > flo_avail(g_pool)) {
            win_log(WIN_LOG_ERROR,
                    "open: line index does not fit the pool: %d lines, "
                    "need %Iu B, avail %Iu B: %ls",
                    file->line_count, need, flo_avail(g_pool), path);
            win_toast_show(L"File is too large to open: not enough memory "
                           L"for its line index.");
        } else {
            win_log(WIN_LOG_ERROR, "open: document create failed: %ls", path);
            win_toast_show_path(L"Cannot open file: ", path);
        }
        brd_file_close(file);
        return false;
    }

    LARGE_INTEGER tscan;
    QueryPerformanceCounter(&tscan);
    brd_grid_recompute_max_cells(doc);

    QueryPerformanceCounter(&t1);
    win_log(WIN_LOG_INFO,
            "loaded %ls: %Iu bytes, %d lines, max_cells=%u, %.1f ms",
            path, len, doc->line_count, doc->max_cells, qpc_ms(t0, t1));
    if (win_log_prof())
        win_log(WIN_LOG_INFO, "prof: load doc %.1f ms / maxscan %.1f ms",
                qpc_ms(t0, tscan), qpc_ms(tscan, t1));

    recovery_forget();
    free_doc();
    flo_squeeze(g_pool);   /* old doc's RAM back; the new doc already lives in the pool */
    g_file = file;
    g_doc  = doc;
    panes_set_doc(doc);
    meta_after_load(path, file->encoding, file->bom_len != 0);
    g_meta.mru_encoding = enc_auto ? BRD_MRU_ENC_AUTO : enc;
    if (file->odd_tail)
        win_toast_show(L"Odd file size: the last byte is shown as '\u00D7'.");
    if (file->is_binary && file->encoding != BRD_ENC_UTF16_LE
        && file->encoding != BRD_ENC_UTF16_BE)
        win_toast_show(L"Binary file shown as text.");
    return true;
}

static bool doc_load_enc(const WCHAR *path, int enc)
{
    return doc_load_enc_err(path, enc, NULL);
}

/* Open/DnD: a recovery for the chosen path wins over the disk copy when
 * its base stat still matches; a changed file asks first. Debug assets,
 * Reload As and mtime reloads never come here. */
static bool doc_open_with_recovery(const WCHAR *path, int enc,
                                   bool *out_from_recovery, DWORD *out_err)
{
    if (out_from_recovery) *out_from_recovery = false;
    if (out_err) *out_err = 0;

    WCHAR claim[MAX_PATH];
    if (!win_recovery_claim_next(path, claim))
        return doc_load_enc_err(path, enc, out_err);

    RecoveryInfo info;
    if (!win_recovery_peek(claim, &info)) {
        recovery_quarantine_claim(claim, WIN_RECOVERY_LOAD_INVALID);
        return doc_load_enc_err(path, enc, out_err);
    }

    WinFileStat cur = win_file_stat(path);
    if (!win_file_stat_equal(&cur, &info.disk)) {
        static const TASKDIALOG_BUTTON btns[] = {
            { DLG_BTN_RESTORE, L"Restore Buffer" },
            { DLG_BTN_OPEN_DISK, L"Open from Disk" },
            { IDCANCEL, L"Cancel" },
        };
        int rc = dlg_buttons(TD_WARNING_ICON,
            L"The file has changed on disk since the unsaved changes "
            L"were captured.",
            L"Choose which copy to keep.",
            btns, (UINT)ARRAYSIZE(btns), IDCANCEL, IDCANCEL);
        if (rc == IDCANCEL) {
            WCHAR back[MAX_PATH];
            win_recovery_unclaim(claim, back);
            return false;
        }
        if (rc != DLG_BTN_RESTORE) {
            if (doc_load_enc_err(path, enc, out_err)) {
                win_recovery_delete(claim);
                return true;
            }
            WCHAR back[MAX_PATH];
            win_recovery_unclaim(claim, back);
            return false;
        }
    }

    WinRecoveryLoadStatus status = WIN_RECOVERY_LOAD_INVALID;
    if (recovery_install(claim, false, &status)) {
        recovery_unclaim_tracked();
        apply_pending_view();
        if (out_from_recovery) *out_from_recovery = true;
        return true;
    }
    recovery_quarantine_claim(claim, status);
    return doc_load_enc_err(path, enc, out_err);
}

/* ── save / new / reload ────────────────────────────────────────────── */

static bool save_as_flow(void);
static bool doc_save(void);

/* the single dirty prompt: Save / Don't save / Cancel. Only paths that
 * replace or close the document reach it. */
static bool prompt_save_changes(void)
{
    if (!g_meta.dirty) return true;
    const WCHAR *name = g_meta.path[0] ? file_name_only(g_meta.path)
                                       : L"NoName";
    WCHAR text[600];
    swprintf(text, 600, L"Do you want to save changes to %ls?", name);
    static const TASKDIALOG_BUTTON btns[] = {
        { DLG_BTN_SAVE, L"Save" },
        { DLG_BTN_DISCARD, L"Don't Save" },
        { IDCANCEL, L"Cancel" },
    };
    int rc = dlg_buttons(TD_WARNING_ICON, text, NULL,
                         btns, (UINT)ARRAYSIZE(btns),
                         DLG_BTN_SAVE, IDCANCEL);
    if (rc == DLG_BTN_DISCARD) return true;
    if (rc == IDCANCEL) return false;
    return doc_save();
}

/* Every close entry funnels here; WM_CLOSE owns the unsaved prompt. */
static void app_close_request(void)
{
    PostMessageW(g_main, WM_CLOSE, 0, 0);
}

static void doc_new(void)
{
    mru_capture_view();

    /* create first: on failure the current document, panes and recovery
     * tracker stay untouched (they used to be freed before this call) */
    BrdDoc *nd = brd_doc_new(g_pool);
    if (!nd) {
        win_log(WIN_LOG_ERROR, "new doc: create failed");
        win_toast_show(L"Cannot create a new document: out of memory.");
        return;
    }

    recovery_forget();
    free_doc();
    flo_squeeze(g_pool);
    g_file = NULL;
    g_doc = nd;
    panes_set_doc(g_doc);
    meta_after_new();
    win_log(WIN_LOG_INFO, "new doc: UTF-8, no BOM, CRLF");
}

/* Reload the current path keeping the caret/scroll of each visible pane. */
static bool doc_reload_preserve_view(int enc)
{
    BrdView snap[2];
    int32_t snap_cell[2] = { 0, 0 };
    bool snap_ok[2] = { false, false };
    for (int i = 0; i < 2; i++) {
        if (!g_panes[i]) continue;
        if (i == 1 && !g_split_on) continue;
        win_edit_get_view(g_panes[i], &snap[i]);
        if (g_doc && snap[i].caret_col >= 0)
            snap_cell[i] = (int32_t)brd_grid_cell_of_col(
                g_doc, snap[i].caret_row, (uint32_t)snap[i].caret_col);
        snap_ok[i] = true;
    }

    if (!doc_load_enc(g_meta.path, enc)) return false;
    for (int i = 0; i < 2; i++)
        if (snap_ok[i])
            win_edit_restore_view_at_cell(g_panes[i], &snap[i], snap_cell[i]);
    if (g_active_pane)
        SendMessageW(g_main, BRED4WM_CARET, (WPARAM)g_active_pane, 0);
    return true;
}

static void disk_changed_reload(void)
{
    doc_reload_preserve_view((int)g_meta.encoding);
}

/* soft warnings for the ext table; toasts, never blocking */
static void save_ext_warnings(const WCHAR *path, BrdEncoding enc, bool bom)
{
    BrdEncHint hint = win_dlg_ext_hint(path);
    if (hint == BRD_HINT_UTF8 && enc != BRD_ENC_UTF8) {
        win_toast_show(L"Saved under a different encoding than the type "
                       L"expects (UTF-8).");
    }
    if (hint == BRD_HINT_UTF8 && enc == BRD_ENC_UTF8 && bom) {
        win_toast_show(L"BOM is unusual for this file type.");
    }
    if (hint == BRD_HINT_CP866 && enc != BRD_ENC_CP866) {
        win_toast_show(L"Saved under a different encoding than the type "
                       L"expects (OEM-866).");
    }
}

/* Serialize, write and commit the document metadata for one save
 * operation (both Ctrl+S and Save As converge here). Toasts on failure
 * and on unrepresentable characters. */
static bool write_and_commit_meta(const WCHAR *path, BrdEncoding enc,
                                  BrdEol eol, bool bom, const char *what)
{
    LARGE_INTEGER t0;
    QueryPerformanceCounter(&t0);
    BrdSaveOpts o = { enc, eol, bom };
    size_t len = 0;
    BrdSaveStats st = { .unrepr_row0 = -1 };
    uint8_t *bytes = g_doc ? brd_doc_serialize(g_doc, &o, &len, &st) : NULL;
    if (!bytes) {
        /* OOM already went through brd_oom_report; the toast is the user's
         * only signal for any serialize failure */
        win_log(WIN_LOG_ERROR, "%s: serialize failed: %ls", what, path);
        win_toast_show_path(L"Save failed: ", path);
        return false;
    }
    bool ok = win_file_write_atomic(path, bytes, len);
    free(bytes);
    if (!ok) {
        win_log(WIN_LOG_ERROR, "%s failed: %ls", what, path);
        win_toast_show_path(L"Write failed: ", path);
        return false;
    }
    LARGE_INTEGER t1;
    QueryPerformanceCounter(&t1);

    wcsncpy(g_meta.path, path, MAX_PATH - 1);
    g_meta.path[MAX_PATH - 1] = 0;
    if (!win_path_canonical(g_meta.path, g_meta.canon)) {
        wcsncpy(g_meta.canon, g_meta.path, MAX_PATH - 1);
        g_meta.canon[MAX_PATH - 1] = 0;
    }
    g_meta.encoding = enc;
    g_meta.mru_encoding = enc;
    g_meta.bom = bom;
    g_meta.eol_policy = eol;
    /* the chosen EOL policy drives new line breaks from now on */
    if (eol != BRD_EOL_NONE && g_doc) g_doc->paste_eol = eol;
    g_meta.disk = win_file_stat(g_meta.path);
    g_meta.notified_changed = false;
    g_meta.saved_once = true;
    g_meta.dirty = false;
    recovery_forget();
    update_title();
    update_status_doc();
    update_doc_marker();
    mru_touch_current();
    save_ext_warnings(g_meta.path, enc, bom);
    win_log(WIN_LOG_INFO,
            "%s %ls: %Iu bytes, enc %d, eol %d, bom %d, %.1f ms",
            what, g_meta.path, len, (int)enc, (int)eol, (int)bom,
            qpc_ms(t0, t1));
    if (st.unrepr_count > 0 || st.escape_count > 0) {
        WCHAR nm[24];
        win_dlg_enc_name_w(enc, nm, ARRAYSIZE(nm));
        if (st.unrepr_count > 0) {
            WCHAR t[160];
            swprintf(t, 160, L"%d character(s) do not exist in %ls and were "
                     L"saved as '?'.", st.unrepr_count, nm);
            win_toast_show(t);
        }
        if (st.escape_count > 0) {
            WCHAR t[160];
            swprintf(t, 160, L"%d undecodable byte(s) from the original "
                     L"encoding were saved as '?' in %ls.",
                     st.escape_count, nm);
            win_toast_show(t);
        }
    }
    if (st.odd_tail_shifted) {
        win_toast_show(L"The saved file has an undecodable byte inside a "
                       L"UTF-16 unit; the text after it will change when "
                       L"reopened.");
    }
    return true;
}

static bool doc_save(void)
{
    if (!g_meta.path[0]) return save_as_flow();

    /* mtime conflict: the user decides with an explicit dialog */
    WinFileStat cur = win_file_stat(g_meta.path);
    if (!win_file_stat_equal(&cur, &g_meta.disk)) {
        static const TASKDIALOG_BUTTON btns[] = {
            { DLG_BTN_RELOAD, L"Reload from Disk" },
            { DLG_BTN_OVERWRITE, L"Save Over" },
            { IDCANCEL, L"Cancel" },
        };
        int rc = dlg_buttons(TD_WARNING_ICON,
                             L"The file has changed on disk.",
                             L"Choose which copy to keep.",
                             btns, (UINT)ARRAYSIZE(btns), IDCANCEL, IDCANCEL);
        if (rc == DLG_BTN_RELOAD) {
            disk_changed_reload();
            return false;    /* the save itself is abandoned */
        }
        if (rc != DLG_BTN_OVERWRITE) return false;
        /* DLG_BTN_OVERWRITE: overwrite the newer file as the user asked */
    }

    return write_and_commit_meta(g_meta.path, g_meta.encoding,
                                 g_meta.eol_policy, g_meta.bom, "saved");
}

static bool save_as_flow(void)
{
    WCHAR path[MAX_PATH] = L"";
    if (g_meta.path[0]) {
        wcsncpy(path, g_meta.path, MAX_PATH - 1);
        path[MAX_PATH - 1] = 0;
    }

    BrdEncoding old_enc = g_meta.encoding;
    win_dlg_save_context(old_enc, g_meta.bom);
    win_log(WIN_LOG_DEBUG, "save-as: opening dialog (cur enc %d)",
            (int)old_enc);
    BrdEncoding enc = old_enc;
    BrdEol eol = BRD_EOL_NONE;
    bool bom = g_meta.bom;
    if (!win_dlg_save_as(g_main, path, &enc, &eol, &bom)) return false;

    return write_and_commit_meta(path, enc, eol, bom, "save-as");
}

/* Reload As: reload the same path under an explicit encoding (or auto),
 * dirty prompt first, caret/scroll position restored */
static void reload_as_flow(int enc)
{
    if (!g_meta.path[0]) return;
    if (!prompt_save_changes()) return;
    if (!doc_reload_preserve_view(enc)) return;
    win_log(WIN_LOG_INFO, "reload-as: %ls enc %d", g_meta.path, enc);
}

/* ── menus and accelerators ─────────────────────────────────────────── */

static void append_asset(const WCHAR *dir, const WIN32_FIND_DATAW *fd)
{
    WCHAR **paths = (WCHAR **)realloc(
        g_asset_paths, (size_t)(g_asset_count + 1) * sizeof(WCHAR *));
    if (!paths) return;
    g_asset_paths = paths;

    size_t n = wcslen(dir) + wcslen(fd->cFileName) + 2;
    WCHAR *full = (WCHAR *)malloc(n * sizeof(WCHAR));
    if (!full) return;
    wcscpy(full, dir);
    wcscat(full, L"\\");
    wcscat(full, fd->cFileName);
    g_asset_paths[g_asset_count++] = full;
}

static void build_menus(HINSTANCE inst)
{
    HMENU bar = CreateMenu();

    /* File */
    HMENU file = CreatePopupMenu();
    g_file_menu = file;
    AppendMenuW(file, MF_STRING, IDM_FILE_NEW, L"&New\tCtrl+N");
    AppendMenuW(file, MF_STRING, IDM_FILE_OPEN, L"&Open...\tCtrl+O");
    g_recent_menu = CreatePopupMenu();
    AppendMenuW(file, MF_POPUP, (UINT_PTR)g_recent_menu, L"Open &Recent");
    AppendMenuW(file, MF_SEPARATOR, 0, NULL);
    HMENU sub = CreatePopupMenu();
    AppendMenuW(sub, MF_STRING, IDM_RELOAD_AUTO,
                L"Auto-detect");
    AppendMenuW(sub, MF_STRING, IDM_RELOAD_UTF8,
                L"UTF-8");
    AppendMenuW(sub, MF_STRING, IDM_RELOAD_UTF16_LE,
                L"UTF-16 LE");
    AppendMenuW(sub, MF_STRING, IDM_RELOAD_UTF16_BE,
                L"UTF-16 BE");
    AppendMenuW(sub, MF_STRING, IDM_RELOAD_CP1251,
                L"windows-1251");
    AppendMenuW(sub, MF_STRING, IDM_RELOAD_CP866,
                L"OEM-866");
    AppendMenuW(sub, MF_STRING, IDM_RELOAD_KOI8R,
                L"KOI8-R");
    AppendMenuW(file, MF_POPUP, (UINT_PTR)sub, L"Reload As");
    MENUITEMINFO mii;
    memset(&mii, 0, sizeof mii);
    mii.cbSize = (UINT)sizeof mii;
    mii.fMask  = MIIM_ID;
    mii.wID    = IDM_RELOAD_MENU;
    SetMenuItemInfoW(file, (UINT)GetMenuItemCount(file) - 1, TRUE, &mii);
    AppendMenuW(file, MF_SEPARATOR, 0, NULL);
    AppendMenuW(file, MF_STRING, IDM_FILE_SAVE, L"&Save\tCtrl+S");
    AppendMenuW(file, MF_STRING, IDM_FILE_SAVE_AS,
                L"Save &As...\tCtrl+Shift+S");
    AppendMenuW(file, MF_SEPARATOR, 0, NULL);
    AppendMenuW(file, MF_STRING, IDM_FILE_EXIT, L"E&xit");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)(HMENU)file, L"&File");

    /* View: window-wide display options; the rest of the menu arrives
     * with M7 */
    HMENU view = CreatePopupMenu();
    g_view_menu = view;
    AppendMenuW(view, MF_STRING, IDM_VIEW_WRAP, L"&Word Wrap\tAlt+Z");
    AppendMenuW(view, MF_STRING, IDM_VIEW_INVIS,
                L"Show &Invisibles\tCtrl+8");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)view, L"&View");

    /* Search: Find/Replace land here later; the two diagnostics entries
     * stay flat and have no accelerators (F3 is reserved for Find). */
    HMENU search = CreatePopupMenu();
    g_search_menu = search;
    AppendMenuW(search, MF_STRING, IDM_SEARCH_NEXT_UNDECODABLE,
                L"&Next Undecodable Byte");
    AppendMenuW(search, MF_STRING, IDM_SEARCH_PREV_UNDECODABLE,
                L"&Previous Undecodable Byte");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)search, L"&Search");

    /* Debug menu: every file under the assets directory, capped by the
     * command id range reserved for it */
    HMENU dbg = CreatePopupMenu();
    WCHAR pattern[MAX_PATH];
    wcscpy(pattern, BRED4_ASSETS_DIR);
    wcscat(pattern, L"\\*");

    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            if (g_asset_count >= IDM_FILE_FIRST - IDM_ASSET_FIRST) {
                static bool warned;
                if (!warned) {
                    warned = true;
                    win_log(WIN_LOG_ERROR,
                            "debug menu full: %ls skipped", fd.cFileName);
                }
                continue;
            }
            append_asset(BRED4_ASSETS_DIR, &fd);
            AppendMenuW(dbg, MF_STRING,
                        IDM_ASSET_FIRST + g_asset_count - 1,
                        fd.cFileName);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)(HMENU)dbg, L"&Debug");
    SetMenu(g_main, bar);

    ACCEL acc[] = {
        { FVIRTKEY | FCONTROL,          'N', IDM_FILE_NEW },
        { FVIRTKEY | FCONTROL,          'O', IDM_FILE_OPEN },
        { FVIRTKEY | FCONTROL,          'S', IDM_FILE_SAVE },
        { FVIRTKEY | FCONTROL | FSHIFT, 'S', IDM_FILE_SAVE_AS },
    };
    g_accel = CreateAcceleratorTableW(acc, 4);
    (void)inst;
}

static void file_menu_update_state(void)
{
    if (!g_file_menu) return;
    EnableMenuItem(g_file_menu, IDM_FILE_SAVE, MF_BYCOMMAND
                   | (g_meta.dirty ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(g_file_menu, IDM_RELOAD_MENU, MF_BYCOMMAND
                   | (g_meta.path[0] ? MF_ENABLED : MF_GRAYED));
}

/* Both display flags are window-wide: any pane reports the same state. */
static void view_menu_update_state(void)
{
    if (!g_view_menu) return;
    bool wrap = g_active_pane && win_edit_get_wrap(g_active_pane);
    CheckMenuItem(g_view_menu, IDM_VIEW_WRAP,
                  MF_BYCOMMAND | (wrap ? MF_CHECKED : MF_UNCHECKED));
    bool invis = g_active_pane && win_edit_get_invisibles(g_active_pane);
    CheckMenuItem(g_view_menu, IDM_VIEW_INVIS,
                  MF_BYCOMMAND | (invis ? MF_CHECKED : MF_UNCHECKED));
}

/* document EOL line for the status bar (wide-name table: brd_eol_name
 * is a core UTF-8 helper, unusable in %ls formatting) */
static const WCHAR *w_eol_name(BrdEol e)
{
    switch (e) {
    case BRD_EOL_LF:   return L"LF";
    case BRD_EOL_CR:   return L"CR";
    case BRD_EOL_CRLF: return L"CRLF";
    default:           return L"CRLF";
    }
}

static const WCHAR *doc_eol_summary(void)
{
    if (!g_doc) return L"CRLF";
    return g_doc->is_mixed_eol ? L"Mixed"
                               : w_eol_name(g_doc->paste_eol);
}

static void update_status_doc(void)
{
    if (!g_status) return;
    /* part 2: encoding [+BOM], part 3: EOL, part 4: load diagnostics */
    WCHAR enc[40];
    WCHAR nm[24];
    win_dlg_enc_name_w(g_meta.encoding, nm, ARRAYSIZE(nm));
    swprintf(enc, 40, L"%ls%ls", nm, g_meta.bom ? L", BOM" : L"");
    SendMessageW(g_status, SB_SETTEXTW, 2, (LPARAM)enc);
    SendMessageW(g_status, SB_SETTEXTW, 3, (LPARAM)doc_eol_summary());

    WCHAR diag[32] = L"";
    if (g_doc && g_doc->escape_count) {
        swprintf(diag, ARRAYSIZE(diag), L"\u00D7%u", g_doc->escape_count);
    }
    if (g_file && g_file->is_binary) {
        size_t used = wcslen(diag);
        wcsncat(diag, used ? L" bin" : L"bin",
                ARRAYSIZE(diag) - used - 1);
    }
    SendMessageW(g_status, SB_SETTEXTW, 4, (LPARAM)diag);
}

/* ── layout ─────────────────────────────────────────────────────────── */

static void layout_children(void)
{
    RECT rc;
    GetClientRect(g_main, &rc);
    int w = rc.right;
    int h = rc.bottom;

    SendMessageW(g_toolbar, WM_SIZE, 0, 0);
    SendMessageW(g_status, WM_SIZE, 0, 0);

    /* status parts: [Ln/Col][char at caret][encoding][EOL][diagnostics].
     * Edges are 96-dpi base sizes scaled up; on a narrow window the
     * weighted fallback keeps the two-codepoint cell readable. */
    static const int base[5] = { 170, 350, 500, 570, 640 };
    static const int pct[5]  = { 20, 28, 22, 15, 15 };   /* cumulative */
    int edges[5];
    for (int i = 0; i < 5; i++)
        edges[i] = MulDiv(base[i], (int)g_dpi, 96);
    if (w < edges[4]) {
        int acc = 0;
        for (int i = 0; i < 5; i++) {
            acc += pct[i];
            edges[i] = w * acc / 100;
        }
    }
    SendMessageW(g_status, SB_SETPARTS, 5, (LPARAM)edges);

    RECT rt = { 0 }, rs = { 0 };
    GetWindowRect(g_toolbar, &rt);
    GetWindowRect(g_status, &rs);
    int th = rt.bottom - rt.top;
    int sh = rs.bottom - rs.top;
    win_toast_layout(g_main, w, th + (h - th - sh));
    if (!g_panes[0]) return;
    if (!g_split_on) {
        MoveWindow(g_panes[0], 0, th, w, h - th - sh, TRUE);
        return;
    }
    /* stacked 50/50 with a thin dpi-scaled divider gap between the panes */
    int div = MulDiv(4, (int)g_dpi, 96);
    int half = (h - th - sh - div) / 2;
    MoveWindow(g_panes[0], 0, th, w, half, TRUE);
    MoveWindow(g_panes[1], 0, th + half + div, w,
               h - th - sh - half - div, TRUE);
}

/* The toast is an owned popup, so it does not follow the main window
 * automatically; WM_MOVE re-anchors it above the status bar. */
static void toast_relayout(void)
{
    if (!g_main || !g_toolbar || !g_status) return;
    RECT rc = { 0 }, rt = { 0 }, rs = { 0 };
    GetClientRect(g_main, &rc);
    GetWindowRect(g_toolbar, &rt);
    GetWindowRect(g_status, &rs);
    int th = rt.bottom - rt.top;
    int sh = rs.bottom - rs.top;
    win_toast_layout(g_main, rc.right, th + (rc.bottom - th - sh));
}

/* ── main window ────────────────────────────────────────────────────── */

static void statusbar_from_pane(HWND pane)
{
    if (!pane || !g_status) return;
    int ln, col;
    win_edit_get_caret(pane, &ln, &col);
    WCHAR buf[64];
    swprintf(buf, 64, L"Ln %d, Col %d", ln, col);
    SendMessageW(g_status, SB_SETTEXTW, 0, (LPARAM)buf);

    WCHAR ch[32];
    win_edit_get_char_at_caret(pane, ch, 32);
    WCHAR hex[32] = L"";
    if (ch[0]) {
        if (ch[0] >= 0xDC00u && ch[0] <= 0xDCFFu) {
            swprintf(hex, 32, L"byte 0x%02X", ch[0] - 0xDC00u);
        } else {
            /* base plus the first combining mark/ZWJ component, e.g.
             * U+0065+U+0301; longer chains do not fit the part */
            size_t used = 0;
            for (int pos = 0, cp_n = 0; ch[pos] && cp_n < 2; cp_n++) {
                uint32_t cp = ch[pos];
                int units = 1;
                if (cp >= 0xD800u && cp <= 0xDBFFu
                    && ch[pos + 1] >= 0xDC00u && ch[pos + 1] <= 0xDFFFu) {
                    cp = 0x10000u + ((cp - 0xD800u) << 10)
                       + (ch[pos + 1] - 0xDC00u);
                    units = 2;
                }
                used += (size_t)swprintf(hex + used, 32 - used,
                                         cp_n ? L"+U+%04X" : L"U+%04X", cp);
                pos += units;
            }
        }
    }
    SendMessageW(g_status, SB_SETTEXTW, 1, (LPARAM)hex);
}

/* Reveal the hidden pane with the active pane's view state handed over;
 * the caller owns focus — it may move only after layout_children(). */
static void split_reveal_pane(void)
{
    if (!g_panes[1]) return;
    /* size the sibling before the hand-over: the copy's clamp must see
     * the final stack geometry, and a later WM_SIZE cannot undo a
     * shrink done against stale (pre-layout) metrics */
    layout_children();
    win_edit_copy_view(g_panes[1],
                       g_panes[1] == g_active_pane ? g_panes[0]
                                                   : g_active_pane);
    ShowWindow(g_panes[1], SW_SHOWNOACTIVATE);
}

/* dirty per the 24.10 rule: until the first save dirty ⇔ the history
 * has applied ops (undo back to zero clears it); after the first save
 * any edit dirties and only save/load/new clean up (sticky, safe side) */
static void doc_dirty_recheck(void)
{
    bool d = g_meta.saved_once || (g_doc && g_doc->hist.pos > 0);
    if (d != g_meta.dirty) {
        g_meta.dirty = d;
        update_title();
    }
}

static void open_flow(void)
{
    WCHAR path[MAX_PATH] = L"";
    int enc = BRD_DET_AUTO;
    WCHAR dir[MAX_PATH];
    dir_name_only(g_meta.path, dir);
    if (!win_dlg_open_file(g_main, g_pool, path, &enc,
                           dir[0] ? dir : NULL))
        return;
    mru_capture_view();
    if (doc_open_with_recovery(path, enc, NULL, NULL))
        mru_touch_current();
}

/* ── MRU ────────────────────────────────────────────────────────────── */

static void mru_ensure_loaded(void)
{
    if (g_mru_loaded) return;
    g_mru_loaded = true;
    win_mru_load(&g_mru);
}

static bool mru_current_view(BrdView *out)
{
    HWND pane = g_active_pane ? g_active_pane : g_panes[0];
    if (!pane || !g_doc) return false;
    win_edit_get_view(pane, out);
    return out->doc == g_doc;
}

static void mru_capture_view(void)
{
    if (!g_meta.path[0] || !g_doc) return;
    BrdView v;
    if (!mru_current_view(&v)) return;
    mru_ensure_loaded();
    if (win_mru_capture_entry(&g_mru, g_meta.path, &v, g_meta.mru_encoding))
        win_mru_save(&g_mru);
}

static void mru_touch_current(void)
{
    if (!g_meta.path[0]) return;
    mru_ensure_loaded();
    BrdView v;
    bool has_view = mru_current_view(&v);
    if (!win_mru_touch(&g_mru, g_meta.path, has_view ? &v : NULL,
                       g_meta.mru_encoding))
        return;
    win_mru_save(&g_mru);
}

static void mru_fill_menu(void)
{
    while (GetMenuItemCount(g_recent_menu) > 0)
        DeleteMenu(g_recent_menu, 0, MF_BYPOSITION);
    g_mru_cmd_count = 0;

    mru_ensure_loaded();

    for (size_t i = 0; i < g_mru.count; i++) {
        WCHAR path[MAX_PATH], brief[MAX_PATH], text[MAX_PATH + 16];
        if (!win_mru_path_to_wide(g_mru.items[i].path, path)) continue;
        win_mru_brief_path(path, brief);
        WCHAR label[2];
        label[0] = i < 10 ? (WCHAR)(L'0' + i) : (WCHAR)(L'a' + (i - 10));
        label[1] = 0;
        int k = swprintf(text, MAX_PATH + 16, L"%ls  %ls", label, brief);
        if (k <= 0 || k >= MAX_PATH + 16) continue;
        UINT id = IDM_FILE_MRU_FIRST + (UINT)g_mru_cmd_count;
        AppendMenuW(g_recent_menu, MF_STRING, id, text);
        g_mru_cmd_entry[g_mru_cmd_count++] = i;
    }

    if (g_mru_cmd_count == 0)
        AppendMenuW(g_recent_menu, MF_STRING | MF_GRAYED,
                    IDM_FILE_MRU_EMPTY, L"(empty)");
    AppendMenuW(g_recent_menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(g_recent_menu,
                MF_STRING | (g_mru_cmd_count ? 0 : MF_GRAYED),
                IDM_FILE_MRU_CLEAR, L"Clear List");
}

static void mru_open_entry(size_t idx)
{
    if (idx >= g_mru.count || !g_mru.items[idx].path) return;

    BrdMruEntry e = g_mru.items[idx];
    int open_enc = e.encoding == BRD_MRU_ENC_AUTO
                 ? BRD_DET_AUTO : (int)e.encoding;
    if (open_enc != BRD_DET_AUTO
        && (open_enc < 0 || open_enc > (int)BRD_ENC_KOI8_R))
        open_enc = BRD_DET_AUTO;
    size_t n = strlen(e.path) + 1;
    char *want = (char *)malloc(n);
    if (!want) return;
    memcpy(want, e.path, n);

    WCHAR path[MAX_PATH];
    bool converted = win_mru_path_to_wide(want, path);
    if (!converted || !prompt_save_changes()) {
        free(want);
        return;
    }

    mru_capture_view();

    bool from_recovery = false;
    DWORD err = 0;
    if (!doc_open_with_recovery(path, open_enc, &from_recovery, &err)) {
        if (win_mru_error_is_gone(err)) {
            brd_mru_remove(&g_mru, want);
            win_mru_save_exact(&g_mru);
        }
        free(want);
        return;
    }

    if (!from_recovery) {
        BrdView v;
        memset(&v, 0, sizeof v);
        v.doc        = g_doc;
        v.caret_row  = e.caret_row;
        v.caret_col  = e.caret_col;
        v.caret_cell = e.caret_cell;
        v.h_scroll   = e.h_scroll;
        v.v_scroll   = e.v_scroll;
        HWND pane = g_active_pane ? g_active_pane : g_panes[0];
        if (pane && g_doc) {
            win_edit_restore_view_at_cell(pane, &v, e.caret_cell);
            SendMessageW(g_main, BRED4WM_CARET, (WPARAM)pane, 0);
        }
    }

    mru_touch_current();
    free(want);
}

/* A clean buffer asks before replacing its contents; a dirty one only
 * gets the toast (a reload would lose edits). notified_changed is set
 * before the dialog: TaskDialog pumps messages and can deliver another
 * WM_ACTIVATE, and a prompt must not re-enter itself. */
static void activate_disk_check(void)
{
    if (!g_meta.path[0] || g_meta.notified_changed || g_dlg_depth > 0)
        return;

    WinFileStat cur = win_file_stat(g_meta.path);
    if (win_file_stat_equal(&cur, &g_meta.disk)) return;

    g_meta.notified_changed = true;
    win_log(WIN_LOG_INFO, "mtime: changed on disk: %ls", g_meta.path);

    if (g_opt.prompt_reload_on_activate && !g_meta.dirty) {
        static const TASKDIALOG_BUTTON btns[] = {
            { DLG_BTN_RELOAD_NOW, L"Reload" },
            { IDCANCEL, L"Not Now" },
        };
        int rc = dlg_buttons(TD_INFORMATION_ICON,
                             L"The file has changed on disk.",
                             L"Reload it now? The editor has no unsaved changes.",
                             btns, (UINT)ARRAYSIZE(btns),
                             DLG_BTN_RELOAD_NOW, IDCANCEL);
        if (rc == DLG_BTN_RELOAD_NOW) {
            if (doc_reload_preserve_view((int)g_meta.encoding))
                win_log(WIN_LOG_INFO, "mtime: reloaded: %ls", g_meta.path);
            return;
        }
    }
    win_toast_show(L"The file has changed on disk.");
}

static LRESULT CALLBACK main_wnd_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_SIZE:
        layout_children();
        return 0;

    case WM_MOVE:
        toast_relayout();
        return 0;

    case WM_INITMENUPOPUP:
        if ((HMENU)wp == g_file_menu) file_menu_update_state();
        if ((HMENU)wp == g_recent_menu) mru_fill_menu();
        if ((HMENU)wp == g_view_menu) view_menu_update_state();
        if ((HMENU)wp == g_search_menu) {
            bool has = g_doc && g_doc->escape_count > 0;
            UINT state = MF_BYCOMMAND | (has ? MF_ENABLED : MF_GRAYED);
            EnableMenuItem(g_search_menu, IDM_SEARCH_NEXT_UNDECODABLE, state);
            EnableMenuItem(g_search_menu, IDM_SEARCH_PREV_UNDECODABLE, state);
        }
        return 0;

    case WM_COMMAND: {
        int id = LOWORD(wp);
        win_log(WIN_LOG_DEBUG, "cmd: %d", id);
        if (id >= IDM_FILE_MRU_FIRST && id <= IDM_FILE_MRU_LAST) {
            size_t k = (size_t)(id - IDM_FILE_MRU_FIRST);
            if (k < g_mru_cmd_count) mru_open_entry(g_mru_cmd_entry[k]);
            return 0;
        }
        if (id >= IDM_ASSET_FIRST && id < IDM_FILE_FIRST
            && id < IDM_ASSET_FIRST + g_asset_count) {
            if (prompt_save_changes())
                doc_load_enc(g_asset_paths[id - IDM_ASSET_FIRST],
                             BRD_DET_AUTO);
        } else switch (id) {
        case IDM_FILE_NEW:
            if (prompt_save_changes()) doc_new();
            break;
        case IDM_FILE_OPEN:
            if (prompt_save_changes()) open_flow();
            break;
        case IDM_FILE_SAVE:
            if (g_meta.dirty) doc_save();
            break;
        case IDM_FILE_SAVE_AS:
            save_as_flow();
            break;
        case IDM_FILE_MRU_CLEAR:
            mru_ensure_loaded();
            brd_mru_clear(&g_mru);
            win_mru_save_exact(&g_mru);
            break;
        case IDM_FILE_MRU_EMPTY:
            break;
        case IDM_FILE_EXIT:
            win_log(WIN_LOG_INFO, "exit: by menu");
            app_close_request();
            break;
        case IDM_RELOAD_AUTO:    reload_as_flow(BRD_DET_AUTO);       break;
        case IDM_RELOAD_UTF8:    reload_as_flow((int)BRD_ENC_UTF8);    break;
        case IDM_RELOAD_UTF16_LE: reload_as_flow((int)BRD_ENC_UTF16_LE); break;
        case IDM_RELOAD_UTF16_BE: reload_as_flow((int)BRD_ENC_UTF16_BE); break;
        case IDM_RELOAD_CP1251: reload_as_flow((int)BRD_ENC_CP1251);  break;
        case IDM_RELOAD_CP866:  reload_as_flow((int)BRD_ENC_CP866);   break;
        case IDM_RELOAD_KOI8R:  reload_as_flow((int)BRD_ENC_KOI8_R);  break;
        case IDM_SEARCH_NEXT_UNDECODABLE:
            if (g_active_pane)
                win_edit_exec_command(g_active_pane,
                                      BRED4CMD_NEXT_UNDECODABLE, false);
            break;
        case IDM_SEARCH_PREV_UNDECODABLE:
            if (g_active_pane)
                win_edit_exec_command(g_active_pane,
                                      BRED4CMD_PREV_UNDECODABLE, false);
            break;
        case IDM_VIEW_WRAP: {
            bool on = g_active_pane && win_edit_get_wrap(g_active_pane);
            for (int i = 0; i < 2; i++)
                if (g_panes[i]) win_edit_set_wrap(g_panes[i], !on);
            view_menu_update_state();
            break;
        }
        case IDM_VIEW_INVIS: {
            bool on = g_active_pane && win_edit_get_invisibles(g_active_pane);
            for (int i = 0; i < 2; i++)
                if (g_panes[i]) win_edit_set_invisibles(g_panes[i], !on);
            view_menu_update_state();
            break;
        }
        default:
            break;
        }
        return 0;
    }

    case WM_DROPFILES: {
        WCHAR path[MAX_PATH];
        if (DragQueryFileW((HDROP)wp, 0, path, MAX_PATH)
            && prompt_save_changes()) {
            mru_capture_view();
            if (doc_open_with_recovery(path, BRD_DET_AUTO, NULL, NULL))
                mru_touch_current();
        }
        DragFinish((HDROP)wp);
        return 0;
    }

    case WM_CLOSE:
        if (!IsWindowEnabled(wnd)) {
            /* a modal dialog disables the owner: raise the dialog instead */
            HWND popup = GetLastActivePopup(wnd);
            if (popup && popup != wnd) {
                if (IsIconic(popup)) ShowWindow(popup, SW_RESTORE);
                SetForegroundWindow(popup);
            }
            win_log(WIN_LOG_INFO, "close: ignored, modal popup raised");
            return 0;
        }
        if (g_meta.dirty) {
            /* the taskbar close button does not activate the window: bring
             * it up so the save prompt is visible */
            if (IsIconic(wnd)) ShowWindow(wnd, SW_RESTORE);
            if (!SetForegroundWindow(wnd)) {
                /* foreground lock: flash the taskbar button */
                FLASHWINFO fi;
                memset(&fi, 0, sizeof(fi));
                fi.cbSize  = (UINT)sizeof(fi);
                fi.hwnd    = wnd;
                fi.dwFlags = FLASHW_TRAY | FLASHW_TIMERNOFG;
                fi.uCount  = 3;
                FlashWindowEx(&fi);
            }
        }
        if (!prompt_save_changes()) return 0;
        mru_capture_view();
        recovery_forget();
        win_log(WIN_LOG_INFO, "close: exiting");
        DestroyWindow(wnd);
        return 0;

    case WM_QUERYENDSESSION:
        win_log(WIN_LOG_INFO, "endsession: query lParam=0x%08lx",
                (unsigned long)lp);
        mru_capture_view();
        recovery_write_if_dirty();
        return TRUE;

    case WM_ENDSESSION:
        win_log(WIN_LOG_INFO, "endsession: wParam=%d", (int)wp);
        return 0;

    case BRED4WM_CARET:
        statusbar_from_pane((HWND)wp);
        return 0;

    case BRED4WM_PANE_FOCUSED:
        g_active_pane = (HWND)wp;
        statusbar_from_pane(g_active_pane);
        view_menu_update_state();
        return 0;

    case BRED4WM_DOC_CHANGED: {
        /* synchronous fan-out: lp points to a stack BrdEditInfo of the
         * sending pane and must reach every sibling before the sender's
         * call frame unwinds */
        HWND src = (HWND)wp;
        if (!src) src = g_active_pane;
        for (int i = 0; i < 2; i++)
            if (g_panes[i] && g_panes[i] != src)
                SendMessageW(g_panes[i], BRED4WM_DOC_APPLY, 0, lp);
        doc_dirty_recheck();
        update_status_doc();
        return 0;
    }

    case BRED4WM_SCAN_PUBLISHED:
        for (int i = 0; i < 2; i++)
            if (g_panes[i])
                SendMessageW(g_panes[i], BRED4WM_SCAN_PUBLISHED, 0, 0);
        return 0;

    case BRED4WM_SET_WRAP: {
        /* the pane's Alt+Z / the View menu ask for one window-wide state;
         * each pane keeps its own width-dependent layout */
        bool on = wp != 0;
        for (int i = 0; i < 2; i++)
            if (g_panes[i]) win_edit_set_wrap(g_panes[i], on);
        view_menu_update_state();
        return 0;
    }

    case BRED4WM_SET_INVIS: {
        bool on = wp != 0;
        for (int i = 0; i < 2; i++)
            if (g_panes[i]) win_edit_set_invisibles(g_panes[i], on);
        view_menu_update_state();
        return 0;
    }

    case BRED4WM_TOGGLE_SPLIT:
        g_split_on = !g_split_on;
        if (g_split_on) {
            split_reveal_pane();
            if (g_panes[1]) SetFocus(g_panes[1]);
        } else {
            /* unsplit keeps the active pane's state: if it was the lower
             * one, hand its view to the pane that stays on screen */
            bool lower = g_panes[1] && g_active_pane == g_panes[1];
            if (lower) win_edit_copy_view(g_panes[0], g_panes[1]);
            if (g_panes[1]) ShowWindow(g_panes[1], SW_HIDE);
            if (lower) SetFocus(g_panes[0]);
            layout_children();
        }
        win_log(WIN_LOG_INFO, "split: %d (pane %d)",
                (int)g_split_on, pane_index(g_active_pane));
        return 0;

    case BRED4WM_FOCUS_NEXT_PANE:
        if (!g_split_on) {
            g_split_on = true;
            split_reveal_pane();
            win_log(WIN_LOG_INFO, "split: %d (pane %d)",
                    (int)g_split_on, pane_index(g_active_pane));
        }
        SetFocus(g_active_pane == g_panes[0] ? g_panes[1] : g_panes[0]);
        return 0;

    case WM_DPICHANGED: {
        UINT dpi = LOWORD(wp);
        const RECT *sug = (const RECT *)lp;
        SetWindowPos(wnd, NULL, sug->left, sug->top,
                     sug->right - sug->left, sug->bottom - sug->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        g_dpi = dpi;
        panes_set_dpi(dpi);
        return 0;
    }

    case WM_ACTIVATE:
        win_log(WIN_LOG_DEBUG, "main activate: state=%u min=%d",
                (unsigned)LOWORD(wp), (int)(short)HIWORD(wp));
        if (LOWORD(wp) != WA_INACTIVE)
            activate_disk_check();
        break;

    case WM_SETFOCUS:
        win_log(WIN_LOG_DEBUG, "focus: main set");
        if (g_active_pane) SetFocus(g_active_pane);
        return 0;

    case WM_ACTIVATEAPP:
        win_log(WIN_LOG_DEBUG, "main activateapp: %d", (int)wp);
        win_toast_notify_app_active(wp != 0);
        for (int i = 0; i < 2; i++)
            if (g_panes[i])
                win_edit_notify_app_active(g_panes[i], wp != 0);
        return 0;

    case WM_SETTINGCHANGE:
        for (int i = 0; i < 2; i++)
            if (g_panes[i])
                win_edit_notify_settings_changed(g_panes[i]);
        return 0;

    case WM_DESTROY:
        g_main = NULL;
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}

static ATOM register_main_class(HINSTANCE inst)
{
    WNDCLASSEXW wc = { 0 };
    wc.cbSize        = sizeof(wc);
    wc.style          = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc    = main_wnd_proc;
    wc.hInstance      = inst;
    wc.hIcon          = LoadIconW(NULL, IDI_APPLICATION);
    wc.hIconSm        = wc.hIcon;
    wc.hCursor        = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground  = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName  = MAIN_WND_CLASS;
    if (!RegisterClassExW(&wc)) return 0;

    WNDCLASSEXW mc = { 0 };
    mc.cbSize       = sizeof(mc);
    mc.lpfnWndProc  = DefWindowProcW;
    mc.hInstance    = inst;
    mc.lpszClassName = DOC_MARKER_CLASS;
    if (!RegisterClassExW(&mc)) return 0;
    return 1;
}

static HWND create_toolbar(HWND parent)
{
    HWND tb = CreateWindowExW(0, TOOLBARCLASSNAMEW, NULL,
        WS_CHILD | WS_VISIBLE | TBSTYLE_FLAT | TBSTYLE_TOOLTIPS,
        0, 0, 0, 0, parent, NULL, GetModuleHandleW(NULL), NULL);
    if (tb)
        SendMessageW(tb, TB_BUTTONSTRUCTSIZE, (WPARAM)sizeof(TBBUTTON), 0);
    return tb;
}

static HWND create_statusbar(HWND parent)
{
    return CreateWindowExW(0, STATUSCLASSNAMEW, NULL,
        WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP,
        0, 0, 0, 0, parent, NULL, GetModuleHandleW(NULL), NULL);
}

static void app_oom_report(const char *source, const char *site,
                           size_t bytes, const char *detail)
{
    win_log(WIN_LOG_ERROR, "OOM: %s %s %Iu bytes%s",
            source, site, bytes, detail ? detail : "");
}

static void recovery_toast(int restored, bool primary_restored, bool child)
{
    if (child || restored <= 0) return;
    if (restored == 1 && primary_restored) {
        if (g_meta.path[0])
            win_toast_show_path(L"Restored unsaved changes: ", g_meta.path);
        else
            win_toast_show(L"Restored unsaved changes.");
        return;
    }
    WCHAR text[96];
    swprintf(text, 96, L"Restored %d unsaved document(s).", restored);
    win_toast_show(text);
}

static void app_shutdown(void)
{
    if (g_main) {
        DestroyWindow(g_main);
        g_main = NULL;
    }
    free_doc();

    if (g_pool) {
        size_t live_blocks = 0, live_bytes = 0;
        flo_live_state(g_pool, &live_blocks, &live_bytes);
        win_log_set_level(WIN_LOG_INFO);
        win_log(live_blocks ? WIN_LOG_ERROR : WIN_LOG_INFO,
                "flo exit: %Iu live blocks, %Iu bytes%s",
                live_blocks, live_bytes, live_blocks ? " - LEAK" : "");
    }

    for (int i = 0; i < g_asset_count; i++)
        free(g_asset_paths[i]);
    free(g_asset_paths);
    g_asset_paths = NULL;
    g_asset_count = 0;
    brd_mru_free(&g_mru);
    if (g_pool) {
        flo_pool_destroy(g_pool);
        g_pool = NULL;
    }
    win_log_shutdown();
}

int APIENTRY wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmdline, int show)
{
    (void)prev;
    (void)cmdline;

    win_log_init();
    brd_oom_set_hook(app_oom_report);
    LARGE_INTEGER pt0;
    QueryPerformanceCounter(&pt0);
#define PROF_TMARK(name)                                                  \
    do { if (win_log_prof())                                              \
             win_log(WIN_LOG_INFO, "prof: t+%7.0f ms %s",                 \
                     win_log_prof_ms(pt0), name); } while (0)

    INITCOMMONCONTROLSEX icc = {
        sizeof(icc), ICC_BAR_CLASSES | ICC_STANDARD_CLASSES
    };
    InitCommonControlsEx(&icc);

    if (!register_main_class(inst) || !win_edit_register(inst))
        return 1;
    PROF_TMARK("classes");

    g_pool = flo_pool_create(512, win_vmem_ops());
    if (!g_pool) return 1;

    g_main = CreateWindowExW(0, MAIN_WND_CLASS, L"NoName - Bred4.0.1",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1000, 700,
        NULL, NULL, inst, NULL);
    if (!g_main) {
        flo_pool_destroy(g_pool);
        return 1;
    }
    g_inst = inst;
    g_marker = CreateWindowExW(0, DOC_MARKER_CLASS, L"", WS_CHILD,
                               0, 0, 0, 0, g_main, NULL, inst, NULL);
    if (!g_marker)
        win_log(WIN_LOG_ERROR, "marker: create failed");

    PROF_TMARK("main window");

    g_toolbar = create_toolbar(g_main);
    g_status  = create_statusbar(g_main);
    {
        HDC hdc = GetDC(g_main);
        g_dpi = (UINT)GetDeviceCaps(hdc, LOGPIXELSX);
        ReleaseDC(g_main, hdc);
    }
    win_toast_init(g_main, inst);

    /* both panes exist from the start; the sibling only shows on
     * Ctrl+Divide */
    g_panes[0] = win_edit_create(g_main, inst);
    g_panes[1] = win_edit_create(g_main, inst);
    if (g_panes[0]) win_edit_set_pane_index(g_panes[0], 0);
    if (g_panes[1]) win_edit_set_pane_index(g_panes[1], 1);
    g_active_pane = g_panes[0];
    if (g_panes[1])
        ShowWindow(g_panes[1], g_split_on ? SW_SHOWNOACTIVATE : SW_HIDE);
    PROF_TMARK("edit (fonts, 2 panes)");

    build_menus(inst);
    PROF_TMARK("menu");

    /* drops land on the main window or either pane */
    DragAcceptFiles(g_main, TRUE);
    DragAcceptFiles(g_panes[0], TRUE);
    DragAcceptFiles(g_panes[1], TRUE);

    /* command line: file names only, the first one wins; the path is
     * kept because activation/recovery run before any document exists */
    WCHAR cli_path[MAX_PATH] = L"";
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        if (argc >= 2 && argv[1][0]) {
            wcsncpy(cli_path, argv[1], MAX_PATH - 1);
            cli_path[MAX_PATH - 1] = 0;
        }
        LocalFree(argv);
    }

    bool child_mode = false;
    int restored = 0;
    bool primary_restored = false;

    if (cli_path[0] && activate_existing(cli_path)) {
        win_log(WIN_LOG_INFO, "activate: exiting");
        app_shutdown();
        return 0;
    }

    WCHAR child_claim[MAX_PATH];
    child_mode = win_recovery_child_file(child_claim);
    if (!child_mode) win_recovery_cleanup();

    if (child_mode) {
        WinRecoveryLoadStatus status = WIN_RECOVERY_LOAD_INVALID;
        if (recovery_install(child_claim, true, &status)) {
            recovery_unclaim_tracked();
            restored = 1;
            primary_restored = true;
        } else {
            recovery_quarantine_claim(child_claim, status);
            win_log(WIN_LOG_ERROR, "recovery: child restore failed: %ls",
                    child_claim);
            app_shutdown();
            return 0;
        }
    } else {
        WCHAR claim[MAX_PATH];
        if (cli_path[0]) {
            if (win_recovery_claim_next(cli_path, claim)) {
                WinRecoveryLoadStatus status = WIN_RECOVERY_LOAD_INVALID;
                if (recovery_install(claim, true, &status)) {
                    restored = 1;
                    primary_restored = true;
                } else {
                    recovery_quarantine_claim(claim, status);
                    doc_load_enc(cli_path, BRD_DET_AUTO);
                }
            } else {
                doc_load_enc(cli_path, BRD_DET_AUTO);
            }
        } else {
            /* the newest recovery becomes the primary window; a broken
             * one is quarantined and the next is tried */
            while (win_recovery_claim_next(NULL, claim)) {
                WinRecoveryLoadStatus status = WIN_RECOVERY_LOAD_INVALID;
                if (recovery_install(claim, true, &status)) {
                    restored = 1;
                    primary_restored = true;
                    break;
                }
                recovery_quarantine_claim(claim, status);
            }
        }

        if (cli_path[0] && g_meta.path[0])
            mru_touch_current();

        if (!g_doc) {
            /* no file at startup: an empty NoName document */
            g_doc = brd_doc_new(g_pool);
            if (g_doc) {
                panes_set_doc(g_doc);
                meta_after_new();
            }
        }

        /* one window per dirty document, silently; a spawn failure stops
         * the fan-out and leaves the rest of the .brd files for the next
         * launch instead of re-claiming them in a loop */
        restored += win_recovery_spawn_all(win_recovery_spawn);
        recovery_unclaim_tracked();
    }
    PROF_TMARK("autoload");

    UINT placement_show = 0;
    if (g_has_pending_placement)
        placement_show = g_pending_placement.showCmd;
    apply_pending_placement();

    RECT rc;
    GetClientRect(g_main, &rc);
    SendMessageW(g_main, WM_SIZE, SIZE_RESTORED,
                 MAKELPARAM(rc.right, rc.bottom));

    apply_pending_view();

    if (placement_show == SW_SHOWMINIMIZED
        || placement_show == SW_SHOWMAXIMIZED)
        ShowWindow(g_main, (int)placement_show);
    else
        ShowWindow(g_main, show);

    /* Children start after the parent has shown; insert them directly
     * below it so the initiating window stays on top. */
    if (child_mode) {
        HWND parent = find_main_window_for_pid(win_recovery_child_parent());
        if (parent
            && !SetWindowPos(g_main, parent, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE)) {
            win_log(WIN_LOG_WARN, "recovery: z-order failed (err %lu)",
                    GetLastError());
            SetWindowPos(g_main, HWND_BOTTOM, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
    }
    UpdateWindow(g_main);
    PROF_TMARK("shown");
#undef PROF_TMARK
    if (!child_mode) SetFocus(g_active_pane);
    recovery_toast(restored, primary_restored, child_mode);

    MSG msg;
    BOOL got;
    while ((got = GetMessageW(&msg, NULL, 0, 0)) > 0) {
        if (g_accel && TranslateAcceleratorW(g_main, g_accel, &msg))
            continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    app_shutdown();
    if (got < 0) return 1;          /* GetMessage error: msg is undefined */
    return (int)msg.wParam;
}