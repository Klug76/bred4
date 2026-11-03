#define _CRT_SECURE_NO_WARNINGS
#include "win_dlg_open.h"
#include "dlg_ids.h"
#include "win_edit.h"
#include "win_log.h"
#include "win_file_io.h"
#include "core/brd_detect.h"
#include "core/brd_doc.h"
#include "core/brd_file.h"
#include "core/brd_grid.h"
#include <commdlg.h>
#include <uxtheme.h>
#include <wchar.h>
#include <string.h>
#include <stdlib.h>

/*
 * Open dialog: legacy GetOpenFileName + custom template with the stc32
 * placeholder (bred3 scheme): the standard content docks into the
 * template rectangle, the right strip is the preview column (a real
 * Bred4EditCtrl from the template), the strip below stc32 holds the
 * charset row. The combo is live: WM_COMMAND reaches the hook, so the
 * preview re-decodes on every change. No windows are moved.
 */

/* The combo mirrors the core's encoding list (stable order); the only
 * places a combo INDEX exists are the two helpers below (shared with
 * the Save As dialog). */

int win_enc_combo_index(BrdEncoding e)
{
    const BrdEncoding *list;
    size_t n = 0;
    brd_enc_list(&list, &n);
    for (size_t i = 0; i < n; i++)
        if (list[i] == e) return (int)i;
    return 0;   /* unknown enc -> UTF-8 (first) */
}

BrdEncoding win_enc_at_combo_index(int i)
{
    const BrdEncoding *list;
    size_t n = 0;
    brd_enc_list(&list, &n);
    return (i >= 0 && (size_t)i < n) ? list[i] : BRD_ENC_UTF8;
}

BrdEncHint win_dlg_ext_hint(const WCHAR *path)
{
    const WCHAR *dot = wcsrchr(path, L'.');
    if (!dot) return BRD_HINT_NONE;
    static const WCHAR *const utf8ext[] = {
        L".md", L".json", L".yml", L".yaml",
    };
    static const WCHAR *const batext[] = { L".bat", L".cmd" };
    for (size_t i = 0; i < 4; i++)
        if (_wcsicmp(dot, utf8ext[i]) == 0) return BRD_HINT_UTF8;
    for (size_t i = 0; i < 2; i++)
        if (_wcsicmp(dot, batext[i]) == 0) return BRD_HINT_CP866;
    return BRD_HINT_NONE;
}

void win_dlg_enc_name_w(BrdEncoding e, WCHAR *out, size_t cap)
{
    /* the core brd_enc_name is the single source; widen it on the fly */
    if (!out || cap == 0) return;
    out[0] = 0;
    MultiByteToWideChar(CP_UTF8, 0, brd_enc_name(e), -1, out, (int)cap);
    out[cap - 1] = 0;
}

/* ── per-hook state (module static: one dialog at a time) ───────────── */

static FloPool  *g_pool;
static BrdFile  *g_prev_file;
static BrdDoc   *g_prev_doc;
static bool      g_detect;       /* checkbox state */
static bool      g_preview_ok;   /* layout sanity for the log */
static BrdEncoding g_manual_enc; /* the combo's encoding (UTF-8 init) */

static void empty_preview(HWND hdlg);

static void close_preview(void)
{
    if (g_prev_doc)  { brd_doc_close(g_prev_doc);  g_prev_doc  = NULL; }
    if (g_prev_file) { brd_file_close(g_prev_file); g_prev_file = NULL; }
}

/* stretch_preview — bred3's on_WM_SIZE: in screen coordinates
 * combo.top - preview.top is the full preview column height */
static void stretch_preview(HWND hdlg)
{
    HWND pv = GetDlgItem(hdlg, IDC_PREVIEW);
    HWND combo = GetDlgItem(hdlg, IDC_ENC_COMBO);
    if (!pv || !combo) return;
    RECT r, r2;
    GetWindowRect(combo, &r);
    GetWindowRect(pv, &r2);
    int h = r.top - r2.top;
    if (h > 0) g_preview_ok = true;
    SetWindowPos(pv, NULL, 0, 0, r2.right - r2.left, h,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

static void set_detected(HWND hdlg, const BrdFile *file, bool manual)
{
    WCHAR det[192];
    WCHAR nm[24];
    if (manual) {
        win_dlg_enc_name_w(g_manual_enc, nm, ARRAYSIZE(nm));
        swprintf(det, 192, L"Selected: %ls%s", nm,
                 file->bom_len ? L" (BOM bytes skipped)" : L"");
    } else {
        win_dlg_enc_name_w(file->encoding, nm, ARRAYSIZE(nm));
        swprintf(det, 192, L"Detected: %ls%s", nm,
                 file->bom_len ? L", BOM" : L"");
        /* soft deviation hint when the ext table disagrees */
        WCHAR ext_path[MAX_PATH];
        if (SendMessageW(GetParent(hdlg), CDM_GETFILEPATH, MAX_PATH,
                         (LPARAM)ext_path) > 0) {
            BrdEncHint hint = win_dlg_ext_hint(ext_path);
            const WCHAR *extname = NULL;
            if (hint == BRD_HINT_UTF8
                && file->encoding != BRD_ENC_UTF8)
                extname = L"UTF-8";
            else if (hint == BRD_HINT_CP866
                     && file->encoding != BRD_ENC_CP866)
                extname = L"OEM-866";
            if (extname) {
                WCHAR tail[64];
                swprintf(tail, 64, L" (type expects %ls)", extname);
                wcsncat(det, tail, 60);
                det[191] = 0;
            }
        }
    }
    SetWindowTextW(GetDlgItem(hdlg, IDC_ENC_DETECTED), det);
}

static void load_preview(HWND hdlg)
{
    HWND pv = GetDlgItem(hdlg, IDC_PREVIEW);
    if (!pv || !g_pool) return;

    WCHAR path[MAX_PATH];
    path[0] = 0;
    if (!SendMessageW(GetParent(hdlg), CDM_GETFILEPATH, MAX_PATH,
                      (LPARAM)path) || !path[0])
        return;

    /* a folder or an incomplete typed path is not a preview candidate:
     * CreateFileW would fail on a directory and the WRN would be noise */
    DWORD attrs = GetFileAttributesW(path);
    if (attrs == INVALID_FILE_ATTRIBUTES
        || (attrs & FILE_ATTRIBUTE_DIRECTORY)) {
        empty_preview(hdlg);
        return;
    }

    HANDLE h = CreateFileW(path, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE
                           | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        win_log(WIN_LOG_WARN, "open-dlg: read failed: %ls", path);
        return;
    }
    LARGE_INTEGER sz = { 0 };
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart < 0) {
        CloseHandle(h);
        return;
    }
    size_t n = (unsigned long long)sz.QuadPart < BRD_DETECT_SLICE
             ? (size_t)sz.QuadPart : BRD_DETECT_SLICE;
    uint8_t *buf = (uint8_t *)malloc(n + 2);
    DWORD rd = 0;
    if (buf && !ReadFile(h, buf, (DWORD)n, &rd, NULL)) rd = 0;
    if (!buf) { CloseHandle(h); return; }
    CloseHandle(h);
    buf[rd] = 0;
    buf[rd + 1] = 0;

    BrdEncoding enc = BRD_ENC_UTF8;
    if (g_detect) {
        enc = brd_detect_no_bom(buf, rd, win_dlg_ext_hint(path));
    } else {
        enc = g_manual_enc;
    }

    /* a preview cut mid-unit must not render a phantom escape; auto
     * respects a BOM, a manual pick forces its encoding */
    if ((unsigned long long)sz.QuadPart > rd) {
        uint8_t bom_len = 0;
        BrdEncoding bom_enc = brd_file_detect_bom(buf, rd, &bom_len);
        BrdEncoding trim_enc = (g_detect && bom_len) ? bom_enc : enc;
        rd = (DWORD)brd_file_slice_complete_len(trim_enc, buf, rd);
    }

    /* auto keeps BOM priority; a manual pick overrides it (force) */
    BrdFile *file = g_detect
        ? brd_file_from_mem_enc(buf, rd, enc)
        : brd_file_from_mem_force(buf, rd, enc);
    if (!file) return;   /* from_mem_* consumed the buffer */
    BrdDoc *doc = brd_doc_from_file(file, g_pool);
    if (!doc) {
        brd_file_close(file);
        return;
    }
    brd_grid_recompute_max_cells(doc);
    win_edit_set_doc(pv, doc);
    set_detected(hdlg, file, !g_detect);

    /* swap-after-dock: the pane never stands without a document */
    close_preview();
    g_prev_file = file;
    g_prev_doc  = doc;
    win_log(WIN_LOG_INFO,
            "open-dlg: preview %ls (%Iu bytes, %d lines, enc %d)",
            path, rd, doc->line_count, (int)file->encoding);
}

static void empty_preview(HWND hdlg)
{
    HWND pv = GetDlgItem(hdlg, IDC_PREVIEW);
    uint8_t *empty = (uint8_t *)malloc(2);   /* brd_file takes ownership */
    if (!empty || !pv) { free(empty); return; }
    SetWindowTextW(GetDlgItem(hdlg, IDC_ENC_DETECTED), L"");
    empty[0] = 0;
    empty[1] = 0;
    BrdFile *f0 = brd_file_from_mem(empty, 0);
    if (!f0) return;   /* from_mem consumed the buffer */
    BrdDoc *d0 = brd_doc_from_file(f0, g_pool);
    if (d0) {
        brd_grid_recompute_max_cells(d0);
        win_edit_set_doc(pv, d0);
        win_edit_set_preview(pv, true);
        close_preview();
        g_prev_file = f0;
        g_prev_doc  = d0;
    } else {
        brd_file_close(f0);
    }
}

static UINT_PTR CALLBACK open_hook(HWND hdlg, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_INITDIALOG:
        EnableThemeDialogTexture(GetParent(hdlg), ETDT_ENABLE);
        {
            HWND combo = GetDlgItem(hdlg, IDC_ENC_COMBO);
            const BrdEncoding *list;
            size_t n = 0;
            brd_enc_list(&list, &n);
            for (size_t i = 0; i < n; i++) {
                WCHAR nm[24];
                win_dlg_enc_name_w(list[i], nm, ARRAYSIZE(nm));
                SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)nm);
            }
            g_manual_enc = BRD_ENC_UTF8;
            SendMessageW(combo, CB_SETCURSEL,
                         win_enc_combo_index(g_manual_enc), 0);
            HWND chk = GetDlgItem(hdlg, IDC_AUTO_DETECT);
            SendMessageW(chk, BM_SETCHECK, BST_CHECKED, 0);
            EnableWindow(combo, FALSE);
            SetWindowTextW(GetDlgItem(hdlg, IDC_ENC_DETECTED), L"");

            empty_preview(hdlg);
            g_detect = true;
        }
        return 0;
    case WM_SIZE:
        stretch_preview(hdlg);
        return 0;
    case WM_NOTIFY: {
        OFNOTIFYW *on = (OFNOTIFYW *)lp;
        if (on->hdr.code == CDN_INITDONE) {
            g_preview_ok = false;
            stretch_preview(hdlg);
            win_log(WIN_LOG_INFO,
                    "open-dlg: initdone (stretch %d)", (int)g_preview_ok);
        } else if (on->hdr.code == CDN_SELCHANGE) {
            load_preview(hdlg);
        }
        return 0;
    }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_ENC_COMBO:
            if (HIWORD(wp) == CBN_SELCHANGE) {
                g_detect = false;
                SendMessageW(GetDlgItem(hdlg, IDC_AUTO_DETECT),
                             BM_SETCHECK, BST_UNCHECKED, 0);
                g_manual_enc = win_enc_at_combo_index(
                    (int)SendMessageW((HWND)lp, CB_GETCURSEL, 0, 0));
                load_preview(hdlg);
            }
            break;
        case IDC_AUTO_DETECT:
            if (HIWORD(wp) == BN_CLICKED) {
                g_detect = SendMessageW((HWND)lp, BM_GETCHECK, 0, 0)
                           == BST_CHECKED;
                EnableWindow(GetDlgItem(hdlg, IDC_ENC_COMBO), !g_detect);
                load_preview(hdlg);
            }
            break;
        }
        return 0;
    }
    return 0;
}

bool win_dlg_open_file(HWND owner, FloPool *pool, WCHAR *out_path,
                       int *out_encoding, const WCHAR *initial_dir)
{
    g_pool = pool;
    g_detect = true;
    g_manual_enc = BRD_ENC_UTF8;
    g_preview_ok = false;

    WCHAR path[MAX_PATH];
    path[0] = 0;
    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof ofn);
    ofn.lStructSize   = sizeof ofn;
    ofn.hwndOwner     = owner;
    ofn.hInstance     = (HINSTANCE)GetModuleHandleW(NULL);
    ofn.lpstrFilter   = L"All files\0*.*\0"
                        L"Text\0*.txt;*.md;*.c;*.h;*.cpp;*.json\0";
    ofn.lpstrFile     = path;
    ofn.nMaxFile      = MAX_PATH;
    ofn.nFilterIndex  = 1;
    ofn.lpstrInitialDir = initial_dir;
    ofn.lpfnHook      = open_hook;
    ofn.lpTemplateName = MAKEINTRESOURCEW(IDD_OPEN_PREVIEW);
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY |
                OFN_EXPLORER | OFN_ENABLESIZING | OFN_ENABLEHOOK |
                OFN_ENABLETEMPLATE | OFN_NOCHANGEDIR;

    BOOL ok = GetOpenFileNameW(&ofn);
    bool chosen = ok && path[0];
    if (chosen) {
        wcsncpy(out_path, path, MAX_PATH - 1);
        out_path[MAX_PATH - 1] = 0;
        *out_encoding = g_detect ? BRD_DET_AUTO : (int)g_manual_enc;
        win_log(WIN_LOG_INFO, "open-dlg -> %ls (enc %d)",
                out_path, *out_encoding);
    } else {
        win_log(WIN_LOG_INFO, "open-dlg -> <cancel>");
    }
    close_preview();
    g_pool = NULL;
    return chosen;
}