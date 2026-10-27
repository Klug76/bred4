#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include "win_edit.h"
#include "win_file_io.h"
#include "win_recovery.h"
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
} WinMainCmd;

/* Serialization state of the current document: path/encoding/BOM live
 * here, not in BrdFile, so a File New document has them too. */
typedef struct {
    WCHAR        path[MAX_PATH];        /* empty = NoName */
    BrdEncoding  encoding;
    bool         bom;
    BrdEol       eol_policy;            /* BRD_EOL_NONE = as-is */
    bool         dirty;
    bool         saved_once;            /* dirty becomes sticky after it */
    bool         notified_changed;      /* activation toasts once per state */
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

static const WCHAR *file_name_only(const WCHAR *path)
{
    const WCHAR *slash = wcsrchr(path, L'\\');
    const WCHAR *slash2 = wcsrchr(path, L'/');
    if (slash2 > slash) slash = slash2;
    return slash ? slash + 1 : path;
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
    WCHAR canon[MAX_PATH];
    if (g_meta.path[0]) {
        if (!win_path_canonical(g_meta.path, canon)) {
            wcsncpy(canon, g_meta.path, MAX_PATH - 1);
            canon[MAX_PATH - 1] = 0;
        }
    } else {
        canon[0] = 0;
    }
    SetWindowTextW(g_marker, canon);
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
static bool recovery_install(const WCHAR *claim, bool use_placement)
{
    RecoveryInfo info;
    BrdFile *file = NULL;
    BrdDoc *doc = win_recovery_load(claim, g_pool, &info, &file);
    if (!doc) {
        win_log(WIN_LOG_ERROR, "recovery: load failed: %ls", claim);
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
    g_meta.encoding   = info.save_encoding;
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

static void recovery_write_if_dirty(void)
{
    if (!g_doc || !g_meta.dirty) {
        recovery_forget();
        return;
    }

    RecoveryInfo info;
    memset(&info, 0, sizeof(info));
    if (g_meta.path[0]) {
        if (!win_path_canonical(g_meta.path, info.path)) {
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

/* CLI startup: a second launch of a file that is already open brings the
 * existing window up instead of creating another one. */
static bool activate_existing(const WCHAR *path)
{
    WCHAR target[MAX_PATH];
    if (!win_path_canonical(path, target) || !target[0]) return false;

    for (HWND h = FindWindowExW(NULL, NULL, MAIN_WND_CLASS, NULL); h;
         h = FindWindowExW(NULL, h, MAIN_WND_CLASS, NULL)) {
        if (h == g_main) continue;
        HWND marker = FindWindowExW(h, NULL, DOC_MARKER_CLASS, NULL);
        if (!marker) continue;
        WCHAR title[MAX_PATH];
        int n = GetWindowTextW(marker, title, MAX_PATH);
        if (n <= 0) continue;
        if (!win_path_equal(title, target)) continue;

        if (IsIconic(h)) ShowWindowAsync(h, SW_RESTORE);
        if (!SetForegroundWindow(h)) {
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

static bool doc_load_enc(const WCHAR *path, int enc)
{
    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);

    bool enc_auto = enc == BRD_DET_AUTO;

    uint8_t *buf = NULL;
    size_t len = 0;
    if (!win_file_read_bytes(path, &buf, &len)) {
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
    if ((file->encoding == BRD_ENC_UTF16_LE
         || file->encoding == BRD_ENC_UTF16_BE) && (len & 1) != 0)
        win_toast_show(L"Odd file size: the last byte is shown as '\u00D7'.");
    if (file->is_binary)
        win_toast_show(L"Binary file shown as text.");
    return true;
}

/* Open/DnD: a recovery for the chosen path wins over the disk copy when
 * its base stat still matches; a changed file asks first. Debug assets,
 * Reload As and mtime reloads never come here. */
static bool doc_open_with_recovery(const WCHAR *path, int enc)
{
    WCHAR claim[MAX_PATH];
    if (!win_recovery_claim_next(path, claim))
        return doc_load_enc(path, enc);

    RecoveryInfo info;
    if (!win_recovery_peek(claim, &info)) {
        win_recovery_delete(claim);
        return doc_load_enc(path, enc);
    }

    WinFileStat cur = win_file_stat(path);
    if (!win_file_stat_equal(&cur, &info.disk)) {
        int rc = MessageBoxW(g_main,
            L"The file has changed on disk since the unsaved changes "
            L"were captured.\n\n"
            L"Yes = restore the unsaved buffer\n"
            L"No = open the file from disk (the buffer is discarded)\n"
            L"Cancel = do nothing",
            L"Bred4", MB_YESNOCANCEL | MB_ICONWARNING);
        if (rc == IDCANCEL) {
            WCHAR back[MAX_PATH];
            win_recovery_unclaim(claim, back);
            return false;
        }
        if (rc != IDYES) {
            if (doc_load_enc(path, enc)) {
                win_recovery_delete(claim);
                return true;
            }
            WCHAR back[MAX_PATH];
            win_recovery_unclaim(claim, back);
            return false;
        }
    }

    if (recovery_install(claim, false)) {
        recovery_unclaim_tracked();
        apply_pending_view();
        return true;
    }
    win_recovery_delete(claim);
    return doc_load_enc(path, enc);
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
    int rc = MessageBoxW(g_main, text, L"Bred4",
                         MB_YESNOCANCEL | MB_ICONWARNING);
    if (rc == IDNO) return true;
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
    recovery_forget();
    free_doc();
    flo_squeeze(g_pool);
    g_file = NULL;
    g_doc = brd_doc_new(g_pool);
    if (!g_doc) return;
    panes_set_doc(g_doc);
    meta_after_new();
    win_log(WIN_LOG_INFO, "new doc: UTF-8, no BOM, CRLF");
}

static void disk_changed_reload(void)
{
    doc_load_enc(g_meta.path, (int)g_meta.encoding);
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
    if (!bytes) return false;
    bool ok = win_file_write_bytes(path, bytes, len);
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
    g_meta.encoding = enc;
    g_meta.bom = bom;
    g_meta.eol_policy = eol;
    /* the chosen EOL policy drives new line breaks from now on */
    if (eol != BRD_EOL_NONE && g_doc) g_doc->paste_eol = eol;
    g_meta.disk = win_file_stat(g_meta.path);
    g_meta.saved_once = true;
    g_meta.dirty = false;
    recovery_forget();
    update_title();
    update_status_doc();
    update_doc_marker();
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
    return true;
}

static bool doc_save(void)
{
    if (!g_meta.path[0]) return save_as_flow();

    /* mtime conflict: the user decides with an explicit dialog */
    WinFileStat cur = win_file_stat(g_meta.path);
    if (!win_file_stat_equal(&cur, &g_meta.disk)) {
        int rc = MessageBoxW(g_main,
            L"The file has been changed on disk.\n\n"
            L"Yes = reload from disk (edits are lost)\n"
            L"No = save over the newer file\n"
            L"Cancel = do nothing",
            L"Bred4", MB_YESNOCANCEL | MB_ICONWARNING);
        if (rc == IDYES) {
            disk_changed_reload();
            return false;    /* the save itself is abandoned */
        }
        if (rc == IDCANCEL) return false;
        /* IDNO: overwrite the newer file as the user asked */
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

    if (!doc_load_enc(g_meta.path, enc)) return;
    /* the encoding changed, so restore the visual cell, not the byte */
    for (int i = 0; i < 2; i++)
        if (snap_ok[i])
            win_edit_restore_view_at_cell(g_panes[i], &snap[i],
                                          snap_cell[i]);
    if (g_active_pane)
        SendMessageW(g_main, BRED4WM_CARET, (WPARAM)g_active_pane, 0);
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
    AppendMenuW(file, MF_STRING, IDM_FILE_NEW, L"&New\tCtrl+N");
    AppendMenuW(file, MF_STRING, IDM_FILE_OPEN, L"&Open...\tCtrl+O");
    AppendMenuW(file, MF_STRING, IDM_FILE_SAVE, L"&Save\tCtrl+S");
    AppendMenuW(file, MF_STRING, IDM_FILE_SAVE_AS,
                L"Save &As...\tCtrl+Shift+S");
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
    AppendMenuW(file, MF_SEPARATOR, 0, NULL);
    AppendMenuW(file, MF_STRING, IDM_FILE_EXIT, L"E&xit");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)(HMENU)file, L"&File");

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
    /* part 2: encoding [+BOM], part 3: EOL */
    WCHAR enc[40];
    WCHAR nm[24];
    win_dlg_enc_name_w(g_meta.encoding, nm, ARRAYSIZE(nm));
    swprintf(enc, 40, L"%ls%ls", nm, g_meta.bom ? L", BOM" : L"");
    SendMessageW(g_status, SB_SETTEXTW, 2, (LPARAM)enc);
    SendMessageW(g_status, SB_SETTEXTW, 3, (LPARAM)doc_eol_summary());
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

    /* status parts: [Ln/Col][char at caret][encoding][EOL][rest].
     * Edges are 96-dpi base sizes scaled up; on a narrow window the
     * parts fall back to proportional quarters. */
    static const int base[4] = { 150, 260, 410, 500 };
    int edges[4];
    for (int i = 0; i < 4; i++)
        edges[i] = MulDiv(base[i], (int)g_dpi, 96);
    if (w < edges[3]) {
        edges[0] = w / 4;
        edges[1] = w / 2;
        edges[2] = w * 3 / 4;
        edges[3] = w;
    }
    SendMessageW(g_status, SB_SETPARTS, 4, (LPARAM)edges);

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

    WCHAR ch[4];
    win_edit_get_char_at_caret(pane, ch, 4);
    WCHAR hex[16] = L"";
    if (ch[0]) {
        uint32_t cp = ch[0];
        if (cp >= 0xD800u && cp <= 0xDBFFu
            && ch[1] >= 0xDC00u && ch[1] <= 0xDFFFu)
            cp = 0x10000u + ((cp - 0xD800u) << 10) + (ch[1] - 0xDC00u);
        swprintf(hex, 16, L"U+%04X", cp);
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
    if (!win_dlg_open_file(g_main, g_pool, path, &enc)) return;
    doc_open_with_recovery(path, enc);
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

    case WM_COMMAND: {
        int id = LOWORD(wp);
        win_log(WIN_LOG_DEBUG, "cmd: %d", id);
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
            doc_save();
            break;
        case IDM_FILE_SAVE_AS:
            save_as_flow();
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
        default:
            break;
        }
        return 0;
    }

    case WM_DROPFILES: {
        WCHAR path[MAX_PATH];
        if (DragQueryFileW((HDROP)wp, 0, path, MAX_PATH)
            && prompt_save_changes())
            doc_open_with_recovery(path, BRD_DET_AUTO);
        DragFinish((HDROP)wp);
        return 0;
    }

    case WM_CLOSE:
        if (!prompt_save_changes()) return 0;
        recovery_forget();
        win_log(WIN_LOG_INFO, "close: exiting");
        DestroyWindow(wnd);
        return 0;

    case WM_QUERYENDSESSION:
        win_log(WIN_LOG_INFO, "endsession: query lParam=0x%08lx",
                (unsigned long)lp);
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
        return 0;
    }

    case BRED4WM_SCAN_PUBLISHED:
        for (int i = 0; i < 2; i++)
            if (g_panes[i])
                SendMessageW(g_panes[i], BRED4WM_SCAN_PUBLISHED, 0, 0);
        return 0;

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
        if (g_meta.path[0] && LOWORD(wp) != WA_INACTIVE
            && !g_meta.notified_changed) {
            WinFileStat cur = win_file_stat(g_meta.path);
            if (!win_file_stat_equal(&cur, &g_meta.disk)) {
                g_meta.notified_changed = true;
                win_toast_show(L"The file has changed on disk.");
                win_log(WIN_LOG_INFO, "mtime: changed on disk: %ls",
                        g_meta.path);
            }
        }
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

    win_recovery_cleanup();

    WCHAR child_claim[MAX_PATH];
    if (win_recovery_child_file(child_claim)) {
        child_mode = true;
        if (recovery_install(child_claim, true)) {
            recovery_unclaim_tracked();
            restored = 1;
            primary_restored = true;
        } else {
            win_recovery_delete(child_claim);
            win_log(WIN_LOG_ERROR, "recovery: child restore failed: %ls",
                    child_claim);
            app_shutdown();
            return 0;
        }
    } else {
        WCHAR claim[MAX_PATH];
        if (cli_path[0]) {
            if (win_recovery_claim_next(cli_path, claim)) {
                if (recovery_install(claim, true)) {
                    restored = 1;
                    primary_restored = true;
                } else {
                    win_recovery_delete(claim);
                    doc_load_enc(cli_path, BRD_DET_AUTO);
                }
            } else {
                doc_load_enc(cli_path, BRD_DET_AUTO);
            }
        } else {
            /* the newest recovery becomes the primary window; a broken
             * one is dropped and the next is tried */
            while (win_recovery_claim_next(NULL, claim)) {
                if (recovery_install(claim, true)) {
                    restored = 1;
                    primary_restored = true;
                    break;
                }
                win_recovery_delete(claim);
            }
        }

        if (!g_doc) {
            /* no file at startup: an empty NoName document */
            g_doc = brd_doc_new(g_pool);
            if (g_doc) {
                panes_set_doc(g_doc);
                meta_after_new();
            }
        }

        /* one window per dirty document, silently */
        while (win_recovery_claim_next(NULL, claim)) {
            if (win_recovery_spawn(claim)) restored++;
        }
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