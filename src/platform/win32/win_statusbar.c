#define _CRT_SECURE_NO_WARNINGS
#include "win_statusbar.h"
#include "core/diag/brd_diag.h"
#include "win_edit.h"
#include "win_enc_ui.h"
#include <commctrl.h>
#include <wchar.h>

HWND win_statusbar_create(HWND parent, HINSTANCE inst)
{
    return CreateWindowExW(0, STATUSCLASSNAMEW, NULL,
        WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP,
        0, 0, 0, 0, parent, NULL, inst, NULL);
}

int win_statusbar_height(HWND bar)
{
    if (!bar) return 0;
    RECT r;
    if (!GetWindowRect(bar, &r)) return 0;
    return r.bottom - r.top;
}

int win_statusbar_layout(HWND bar, int width, UINT dpi)
{
    if (!bar) return 0;
    SendMessageW(bar, WM_SIZE, 0, 0);

    /* Edges are 96-dpi base sizes scaled up; on a narrow window the
     * weighted fallback keeps the two-codepoint cell readable. The pending
     * part takes the remaining width. */
    static const int base[WIN_STATUS_PARTS - 1] = { 170, 350, 500, 570, 700 };
    static const int pct[WIN_STATUS_PARTS - 1]  = { 18, 24, 20, 11, 13 };
    int edges[WIN_STATUS_PARTS];
    for (int i = 0; i < WIN_STATUS_PARTS - 1; i++)
        edges[i] = MulDiv(base[i], (int)dpi, 96);
    edges[WIN_STATUS_PARTS - 1] = -1;
    if (width < edges[WIN_STATUS_PARTS - 2]) {
        int acc = 0;
        for (int i = 0; i < WIN_STATUS_PARTS - 1; i++) {
            acc += pct[i];
            edges[i] = width * acc / 100;
        }
        edges[WIN_STATUS_PARTS - 1] = -1;
    }
    SendMessageW(bar, SB_SETPARTS, WIN_STATUS_PARTS, (LPARAM)edges);
    return win_statusbar_height(bar);
}

void win_statusbar_set_caret(HWND bar, HWND pane)
{
    if (!bar || !pane) return;
    int ln, col;
    win_edit_get_caret(pane, &ln, &col);
    WCHAR buf[64];
    swprintf(buf, 64, L"Ln %d, Col %d", ln, col);
    SendMessageW(bar, SB_SETTEXTW, 0, (LPARAM)buf);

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
                int w = swprintf(hex + used, 32 - used,
                                 cp_n ? L"+U+%04X" : L"U+%04X", cp);
                if (w < 0 || (size_t)w >= 32 - used) {
                    hex[used] = 0;
                    break;
                }
                used += (size_t)w;
                pos += units;
            }
        }
    }
    SendMessageW(bar, SB_SETTEXTW, 1, (LPARAM)hex);
}

/* wide-name table: brd_eol_name is a core UTF-8 helper, unusable in %ls */
static const WCHAR *w_eol_name(BrdEol e)
{
    switch (e) {
    case BRD_EOL_LF:   return L"LF";
    case BRD_EOL_CR:   return L"CR";
    case BRD_EOL_CRLF: return L"CRLF";
    default:           return L"CRLF";
    }
}

static const WCHAR *doc_eol_summary(const BrdDoc *doc)
{
    if (!doc) return L"CRLF";
    return doc->is_mixed_eol ? L"Mixed" : w_eol_name(doc->paste_eol);
}

void win_statusbar_set_doc(HWND bar, const WinSession *session)
{
    if (!bar) return;
    if (!session) {
        SendMessageW(bar, SB_SETTEXTW, 2, (LPARAM)L"");
        SendMessageW(bar, SB_SETTEXTW, 3, (LPARAM)L"");
        SendMessageW(bar, SB_SETTEXTW, 4, (LPARAM)L"");
        SendMessageW(bar, SB_SETTEXTW, 5, (LPARAM)L"");
        return;
    }

    WCHAR enc[40];
    WCHAR nm[24];
    win_enc_name_w(session->meta.encoding, nm, ARRAYSIZE(nm));
    swprintf(enc, 40, L"%ls%ls", nm, session->meta.bom ? L", BOM" : L"");
    SendMessageW(bar, SB_SETTEXTW, 2, (LPARAM)enc);
    SendMessageW(bar, SB_SETTEXTW, 3, (LPARAM)doc_eol_summary(session->doc));

    WCHAR diag[64] = L"";
    if (session->doc && session->doc->escape_count)
        swprintf(diag, ARRAYSIZE(diag), L"\u00D7%u",
                 session->doc->escape_count);
    if (session->file && session->file->is_binary) {
        size_t used = wcslen(diag);
        wcsncat(diag, used ? L" bin" : L"bin",
                ARRAYSIZE(diag) - used - 1);
    }
    uint32_t errors = 0, warnings = 0;
    if (session->doc)
        brd_diag_counts(session->doc, &errors, &warnings);
    bool cut = session->doc && brd_diag_truncated(session->doc);
    if (errors) {
        WCHAR e[24];
        swprintf(e, ARRAYSIZE(e), cut ? L"%u+ err" : L"%u err", errors);
        size_t used = wcslen(diag);
        wcsncat(diag, used ? L" " : L"", ARRAYSIZE(diag) - used - 1);
        used = wcslen(diag);
        wcsncat(diag, e, ARRAYSIZE(diag) - used - 1);
    }
    if (warnings) {
        WCHAR e[24];
        swprintf(e, ARRAYSIZE(e), cut ? L"%u+ warn" : L"%u warn", warnings);
        size_t used = wcslen(diag);
        wcsncat(diag, used ? L" " : L"", ARRAYSIZE(diag) - used - 1);
        used = wcslen(diag);
        wcsncat(diag, e, ARRAYSIZE(diag) - used - 1);
    }
    SendMessageW(bar, SB_SETTEXTW, 4, (LPARAM)diag);

    const WCHAR *pending = L"";
    if (session->meta.has_notified)
        pending = session->meta.notified.exists ? L"changed on disk"
                                                : L"file deleted";
    else if (session->meta.rec_failed)
        pending = L"recovery failed";
    else if (session->meta.rec_paused)
        pending = L"recovery off: large file";
    SendMessageW(bar, SB_SETTEXTW, 5, (LPARAM)pending);
}
