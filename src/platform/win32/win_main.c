#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include "win_edit.h"
#include "win_file_io.h"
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
#include <wchar.h>

#define MAIN_WND_CLASS   L"Bred4MainWnd"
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
        win_toast_show(L"Cannot open file.");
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

    free_doc();
    flo_squeeze(g_pool);   /* old doc's RAM back; the new doc already lives in the pool */
    g_file = file;
    g_doc  = doc;
    panes_set_doc(doc);
    meta_after_load(path, file->encoding, file->bom_len != 0);
    if (file->is_binary)
        win_toast_show(L"Binary file shown as text.");
    return true;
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

static void doc_new(void)
{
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
        win_toast_show(L"Write failed.");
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
    update_title();
    update_status_doc();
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

    WinFileStat s = win_file_stat(g_meta.path);
    if ((enc == BRD_ENC_UTF16_LE || enc == BRD_ENC_UTF16_BE)
        && (s.size & 1) != 0) {
        win_toast_show(L"Odd file size: UTF-16 cannot fit.");
        return;
    }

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

static HMENU g_reload_sub;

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
    g_reload_sub = CreatePopupMenu();
    AppendMenuW(g_reload_sub, MF_STRING, IDM_RELOAD_AUTO,
                L"Auto-detect");
    AppendMenuW(g_reload_sub, MF_STRING, IDM_RELOAD_UTF8,
                L"UTF-8");
    AppendMenuW(g_reload_sub, MF_STRING, IDM_RELOAD_UTF16_LE,
                L"UTF-16 LE");
    AppendMenuW(g_reload_sub, MF_STRING, IDM_RELOAD_UTF16_BE,
                L"UTF-16 BE");
    AppendMenuW(g_reload_sub, MF_STRING, IDM_RELOAD_CP1251,
                L"windows-1251");
    AppendMenuW(g_reload_sub, MF_STRING, IDM_RELOAD_CP866,
                L"OEM-866");
    AppendMenuW(g_reload_sub, MF_STRING, IDM_RELOAD_KOI8R,
                L"KOI8-R");
    AppendMenuW(file, MF_POPUP, (UINT_PTR)g_reload_sub, L"Reload As");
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
    doc_load_enc(path, enc);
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
            DestroyWindow(wnd);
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

    case WM_INITMENUPOPUP:
        /* UTF-16 targets are meaningless for odd-sized files */
        if (g_reload_sub && (HMENU)wp == g_reload_sub) {
            bool allow = g_meta.disk.exists && (g_meta.disk.size & 1) == 0;
            EnableMenuItem(g_reload_sub, IDM_RELOAD_UTF16_LE,
                           MF_BYCOMMAND | (allow ? MF_ENABLED : MF_GRAYED));
            EnableMenuItem(g_reload_sub, IDM_RELOAD_UTF16_BE,
                           MF_BYCOMMAND | (allow ? MF_ENABLED : MF_GRAYED));
        }
        break;

    case WM_DROPFILES: {
        WCHAR path[MAX_PATH];
        if (DragQueryFileW((HDROP)wp, 0, path, MAX_PATH)
            && prompt_save_changes())
            doc_load_enc(path, BRD_DET_AUTO);
        DragFinish((HDROP)wp);
        return 0;
    }

    case WM_CLOSE:
        if (!prompt_save_changes()) return 0;
        win_log(WIN_LOG_INFO, "close: exiting");
        DestroyWindow(wnd);
        return 0;

    case WM_QUERYENDSESSION:
        if (!prompt_save_changes()) return FALSE;
        win_log(WIN_LOG_INFO, "endsession: accepted");
        return TRUE;

    case WM_ENDSESSION:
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
    return RegisterClassExW(&wc);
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

    /* command line: file names only, the first one wins */
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        if (argc >= 2)
            doc_load_enc(argv[1], BRD_DET_AUTO);
        LocalFree(argv);
    }
    if (!g_doc) {
        /* no file at startup: an empty NoName document */
        g_doc = brd_doc_new(g_pool);
        if (g_doc) {
            panes_set_doc(g_doc);
            meta_after_new();
        }
    }
    PROF_TMARK("autoload");

    RECT rc;
    GetClientRect(g_main, &rc);
    SendMessageW(g_main, WM_SIZE, SIZE_RESTORED,
                 MAKELPARAM(rc.right, rc.bottom));

    ShowWindow(g_main, show);
    UpdateWindow(g_main);
    PROF_TMARK("shown");
#undef PROF_TMARK
    SetFocus(g_active_pane);

    MSG msg;
    BOOL got;
    while ((got = GetMessageW(&msg, NULL, 0, 0)) > 0) {
        if (g_accel && TranslateAcceleratorW(g_main, g_accel, &msg))
            continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    free_doc();

    size_t live_blocks = 0, live_bytes = 0;
    flo_live_state(g_pool, &live_blocks, &live_bytes);
    win_log_set_level(WIN_LOG_INFO);
    win_log(live_blocks ? WIN_LOG_ERROR : WIN_LOG_INFO,
            "flo exit: %Iu live blocks, %Iu bytes%s",
            live_blocks, live_bytes, live_blocks ? " - LEAK" : "");

    for (int i = 0; i < g_asset_count; i++)
        free(g_asset_paths[i]);
    free(g_asset_paths);
    flo_pool_destroy(g_pool);
    win_log_shutdown();
    if (got < 0) return 1;          /* GetMessage error: msg is undefined */
    return (int)msg.wParam;
}