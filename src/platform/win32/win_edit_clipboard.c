#include "win_edit_internal.h"
#include "core/brd_eaw.h"
#include "core/diag/brd_json_dom.h"
#include <limits.h>

/* Clipboard commands: copy/cut, paste source and blob assembly. */

static size_t clip_units_of(const uint8_t *bytes, uint32_t len, WCHAR *w)
{
    size_t units = 0;
    uint32_t off = 0;
    while (off < len) {
        uint32_t cp = brd_sesc_cp_at(bytes + off, len - off);
        uint32_t n  = brd_sesc_seq_len(bytes + off, len - off);
        if (!n) n = 1;
        if (cp == 0x0Du || cp == 0x0Au) {
            /* a CRLF pair in the stream is one terminator: skip both */
            if (cp == 0x0Du && off + n < len && bytes[off + n] == 0x0A)
                n += brd_sesc_seq_len(bytes + off + n, len - off - n);
            off += n;
            if (w) {
                w[units]     = 0x0Du;
                w[units + 1] = 0x0Au;
            }
            units += 2;
            continue;
        }
        off += n;
        if (cp >= 0xD800u && cp <= 0xDFFFu) cp = 0xFFFDu;
        if (cp > 0xFFFFu) {
            cp -= 0x10000u;
            if (w) {
                w[units]     = (WCHAR)(0xD800u + (cp >> 10));
                w[units + 1] = (WCHAR)(0xDC00u + (cp & 0x3FFu));
            }
            units += 2;
        } else {
            if (w) w[units] = (WCHAR)cp;
            units += 1;
        }
    }
    return units;
}

size_t win_edit_debug_clip_units(const uint8_t *bytes, uint32_t len,
                                 WCHAR *out, size_t cap)
{
    size_t need = clip_units_of(bytes, len, NULL);
    if (out && cap >= need) clip_units_of(bytes, len, out);
    return need;
}

static void clip_preview(const WCHAR *text, size_t units, char out[200])
{
    size_t n = 0;
    bool truncated = false;
    for (size_t i = 0; i < units; i++) {
        uint32_t cp = text[i];
        if (cp >= 0xD800u && cp <= 0xDBFFu && i + 1 < units
            && text[i + 1] >= 0xDC00u && text[i + 1] <= 0xDFFFu)
            cp = 0x10000u + ((cp - 0xD800u) << 10)
               + (uint32_t)text[++i] - 0xDC00u;
        else if (cp >= 0xD800u && cp <= 0xDFFFu)
            cp = 0xFFFDu;
        if (n + 8 > 196) {
            truncated = true;
            break;
        }
        switch (cp) {
        case '\r': out[n++] = '\\'; out[n++] = 'r'; break;
        case '\n': out[n++] = '\\'; out[n++] = 'n'; break;
        case '\t': out[n++] = '\\'; out[n++] = 't'; break;
        default:
            if (cp < 0x20u || cp == 0x7Fu) {
                out[n++] = '?';
            } else if (cp < 0x80u) {
                out[n++] = (char)cp;
            } else if (cp < 0x800u) {
                out[n++] = (char)(0xC0u | (cp >> 6));
                out[n++] = (char)(0x80u | (cp & 0x3Fu));
            } else if (cp < 0x10000u) {
                out[n++] = (char)(0xE0u | (cp >> 12));
                out[n++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
                out[n++] = (char)(0x80u | (cp & 0x3Fu));
            } else {
                out[n++] = (char)(0xF0u | (cp >> 18));
                out[n++] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
                out[n++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
                out[n++] = (char)(0x80u | (cp & 0x3Fu));
            }
        }
    }
    if (truncated) {
        out[n++] = '.';
        out[n++] = '.';
        out[n++] = '.';
    }
    out[n] = '\0';
}

const char *pos_suffix(EditState *st, char *buf, size_t cap)
{
    BrdView *v = &st->core.view;
    if (v->has_selection) {
        if (v->sel_mode == BRD_SEL_BLOCK)
            snprintf(buf, cap,
                     " (pane %d, caret %d:%d c%d goal %d"
                     " scroll %d:%d, blk %d:%d-%d:%d)",
                     st->pane, v->caret_row, v->caret_col, v->caret_cell,
                     st->core.goal_cell, v->h_scroll, v->v_scroll,
                     v->blk_r0, v->blk_c0, v->blk_r1, v->blk_c1);
        else
            snprintf(buf, cap,
                     " (pane %d, caret %d:%d goal %d scroll %d:%d,"
                     " sel %d:%d-%d:%d)",
                     st->pane, v->caret_row, v->caret_col, st->core.goal_cell,
                     v->h_scroll, v->v_scroll,
                     v->sel_row0, v->sel_col0, v->sel_row1, v->sel_col1);
    } else {
        snprintf(buf, cap,
                 " (pane %d, caret %d:%d goal %d scroll %d:%d)",
                 st->pane, v->caret_row, v->caret_col, st->core.goal_cell,
                 v->h_scroll, v->v_scroll);
    }
    return buf;
}

/* ── fake clipboard (headless tests) ────────────────────────────────── */

/* While the fake is on, copy/paste bypass the Win32 clipboard entirely —
 * every test run otherwise wipes the user's real clipboard with its
 * own EmptyClipboard calls. The fake stores the text as internal bytes;
 * NULL bytes in win_edit_use_fake_clipboard switches back to the
 * system clipboard. */
static bool     g_clip_fake        = false;
static bool     g_clip_fake_column = false;
static uint8_t *g_clip_fake_text   = NULL;
static uint32_t g_clip_fake_len    = 0;

static UINT g_cf_column = 0;
static UINT g_cf_vscode = 0;
static bool g_cf_ready  = false;

static void clip_formats_ensure(void)
{
    if (g_cf_ready) return;
    g_cf_column = RegisterClipboardFormatW(L"MSDEVColumnSelect");
    g_cf_vscode = RegisterClipboardFormatW(L"vscode-editor-data");
    g_cf_ready  = true;
}

UINT win_edit_debug_clip_format_column(void)
{
    clip_formats_ensure();
    return g_cf_column;
}

UINT win_edit_debug_clip_format_vscode(void)
{
    clip_formats_ensure();
    return g_cf_vscode;
}

void win_edit_use_fake_clipboard(const uint8_t *bytes, uint32_t len)
{
    win_edit_use_fake_clipboard_ex(bytes, len, false);
}

void win_edit_use_fake_clipboard_ex(const uint8_t *bytes, uint32_t len,
                                    bool column)
{
    g_clip_fake        = bytes != NULL;
    g_clip_fake_column = column;
    free(g_clip_fake_text);
    g_clip_fake_text = NULL;
    g_clip_fake_len  = 0;
    if (g_clip_fake && len) {
        g_clip_fake_text = (uint8_t *)malloc((size_t)len);
        if (g_clip_fake_text) {
            memcpy(g_clip_fake_text, bytes, (size_t)len);
            g_clip_fake_len = len;
        }
    }
}

bool win_edit_fake_clipboard_is_column(void)
{
    return g_clip_fake && g_clip_fake_column;
}

uint8_t *win_edit_fake_clipboard_copy(uint32_t *out_len)
{
    *out_len = 0;
    if (!g_clip_fake || !g_clip_fake_len) return NULL;
    uint8_t *copy = (uint8_t *)malloc((size_t)g_clip_fake_len);
    if (!copy) return NULL;
    memcpy(copy, g_clip_fake_text, (size_t)g_clip_fake_len);
    *out_len = g_clip_fake_len;
    return copy;
}

bool win_edit_can_paste(HWND edit)
{
    (void)edit;
    if (g_clip_fake) return g_clip_fake_len > 0;
    return IsClipboardFormatAvailable(CF_UNICODETEXT) != FALSE;
}

bool win_edit_clipboard_set_text(HWND owner, const WCHAR *text)
{
    if (!text) return false;
    size_t n = wcslen(text);

    if (g_clip_fake) {
        int bytes = WideCharToMultiByte(CP_UTF8, 0, text, -1, NULL, 0,
                                        NULL, NULL);
        if (bytes <= 0) return false;
        uint8_t *copy = (uint8_t *)malloc((size_t)bytes);
        if (!copy) {
            brd_oom_report("malloc", "win_edit.clipboard_set_text.fake",
                           (size_t)bytes, NULL);
            return false;
        }
        WideCharToMultiByte(CP_UTF8, 0, text, -1, (char *)copy, bytes,
                            NULL, NULL);
        free(g_clip_fake_text);
        g_clip_fake_text   = copy;
        g_clip_fake_len    = (uint32_t)(bytes - 1);
        g_clip_fake_column = false;
        return true;
    }

    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (n + 1) * sizeof(WCHAR));
    if (!g) {
        brd_oom_report("malloc", "win_edit.clipboard_set_text.GlobalAlloc",
                       (n + 1) * sizeof(WCHAR), NULL);
        return false;
    }
    WCHAR *w = (WCHAR *)GlobalLock(g);
    if (!w) {
        win_log(WIN_LOG_ERROR, "clipboard: GlobalLock failed (err %lu)",
                GetLastError());
        GlobalFree(g);
        return false;
    }
    memcpy(w, text, (n + 1) * sizeof(WCHAR));
    GlobalUnlock(g);
    if (!OpenClipboard(owner)) {
        win_log(WIN_LOG_ERROR, "clipboard: open failed (err %lu)",
                GetLastError());
        GlobalFree(g);
        return false;
    }
    EmptyClipboard();
    bool placed = SetClipboardData(CF_UNICODETEXT, g) != NULL;
    if (!placed) {
        win_log(WIN_LOG_ERROR, "clipboard: SetClipboardData failed (err %lu)",
                GetLastError());
        GlobalFree(g);
    }
    CloseClipboard();
    return placed;
}

typedef struct { uint8_t *p; uint32_t len, cap; } ClipJson;

static bool cj_reserve(ClipJson *b, uint32_t extra)
{
    if (b->len + extra <= b->cap) return true;
    uint32_t cap = b->cap ? b->cap : 128;
    while (cap < b->len + extra) cap *= 2;
    uint8_t *p = (uint8_t *)realloc(b->p, cap);
    if (!p) {
        brd_oom_report("malloc", "win_edit.clip.json", cap, NULL);
        return false;
    }
    b->p = p;
    b->cap = cap;
    return true;
}

static bool cj_add(ClipJson *b, const void *p, uint32_t n)
{
    if (!n) return true;
    if (!cj_reserve(b, n)) return false;
    memcpy(b->p + b->len, p, n);
    b->len += n;
    return true;
}

static bool cj_ch(ClipJson *b, char c)
{
    return cj_add(b, &c, 1);
}

static bool cj_cp(ClipJson *b, uint32_t cp)
{
    uint8_t u[4];
    uint32_t n;
    if (cp < 0x80u) {
        u[0] = (uint8_t)cp;
        n = 1;
    } else if (cp < 0x800u) {
        u[0] = (uint8_t)(0xC0u | (cp >> 6));
        u[1] = (uint8_t)(0x80u | (cp & 0x3Fu));
        n = 2;
    } else if (cp < 0x10000u) {
        u[0] = (uint8_t)(0xE0u | (cp >> 12));
        u[1] = (uint8_t)(0x80u | ((cp >> 6) & 0x3Fu));
        u[2] = (uint8_t)(0x80u | (cp & 0x3Fu));
        n = 3;
    } else {
        u[0] = (uint8_t)(0xF0u | (cp >> 18));
        u[1] = (uint8_t)(0x80u | ((cp >> 12) & 0x3Fu));
        u[2] = (uint8_t)(0x80u | ((cp >> 6) & 0x3Fu));
        u[3] = (uint8_t)(0x80u | (cp & 0x3Fu));
        n = 4;
    }
    return cj_add(b, u, n);
}

static bool cj_string(ClipJson *b, const WCHAR *s, size_t units)
{
    if (!cj_ch(b, '"')) return false;
    for (size_t i = 0; i < units; i++) {
        uint32_t cp = s[i];
        if (cp >= 0xD800u && cp <= 0xDBFFu && i + 1 < units
            && s[i + 1] >= 0xDC00u && s[i + 1] <= 0xDFFFu) {
            cp = 0x10000u + ((cp - 0xD800u) << 10)
               + (uint32_t)s[++i] - 0xDC00u;
        } else if (cp >= 0xD800u && cp <= 0xDFFFu) {
            cp = 0xFFFDu;
        }
        if (cp == '"' || cp == '\\') {
            if (!cj_ch(b, '\\') || !cj_ch(b, (char)cp)) return false;
        } else if (cp < 0x20u) {
            char esc[6] = { '\\', 'u', '0', '0', 0, 0 };
            static const char hex[] = "0123456789abcdef";
            esc[4] = hex[(cp >> 4) & 0xFu];
            esc[5] = hex[cp & 0xFu];
            if (!cj_add(b, esc, 6)) return false;
        } else if (!cj_cp(b, cp)) {
            return false;
        }
    }
    return cj_ch(b, '"');
}

/* vscode-editor-data payload for a block copy: the same lines as the
 * plain text, split by the CRLF terminator clip_units_of produces. */
static uint8_t *clip_vscode_json(const WCHAR *text, size_t units,
                                 uint32_t *out_len)
{
    ClipJson b = {0};
    static const char head[] =
        "{\"version\":1,\"isFromEmptySelection\":false,\"isBlock\":true,"
        "\"multicursorText\":[";
    static const char tail[] = "],\"mode\":null}";
    bool ok = cj_add(&b, head, (uint32_t)(sizeof head - 1));
    size_t i = 0;
    uint32_t line = 0;
    while (ok) {
        size_t start = i;
        while (i < units && text[i] != 0x0Du && text[i] != 0x0Au) i++;
        if (line++) ok = cj_ch(&b, ',');
        if (ok) ok = cj_string(&b, text + start, i - start);
        if (!ok || i >= units) break;
        i += (text[i] == 0x0Du && i + 1 < units && text[i + 1] == 0x0Au)
             ? 2 : 1;
    }
    if (ok) ok = cj_add(&b, tail, (uint32_t)(sizeof tail - 1));
    if (!ok) {
        free(b.p);
        return NULL;
    }
    *out_len = b.len;
    return b.p;
}

/* The clipboard must be open. Best effort: a failed format write is
 * logged, the plain text stays. */
static void clip_put_column_formats(const uint8_t *json, uint32_t json_len)
{
    clip_formats_ensure();
    if (g_cf_column) {
        HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, 1);
        if (!g) {
            brd_oom_report("malloc", "win_edit.copy.column", 1, NULL);
        } else {
            uint8_t *p = (uint8_t *)GlobalLock(g);
            if (p) {
                *p = 0;
                GlobalUnlock(g);
                if (!SetClipboardData(g_cf_column, g)) {
                    win_log(WIN_LOG_ERROR,
                            "clipboard: MSDEVColumnSelect failed (err %lu)",
                            GetLastError());
                    GlobalFree(g);
                }
            } else {
                GlobalFree(g);
            }
        }
    }
    if (g_cf_vscode && json && json_len) {
        HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, json_len);
        if (!g) {
            brd_oom_report("malloc", "win_edit.copy.vscode", json_len, NULL);
        } else {
            uint8_t *p = (uint8_t *)GlobalLock(g);
            if (p) {
                memcpy(p, json, json_len);
                GlobalUnlock(g);
                if (!SetClipboardData(g_cf_vscode, g)) {
                    win_log(WIN_LOG_ERROR,
                            "clipboard: vscode-editor-data failed (err %lu)",
                            GetLastError());
                    GlobalFree(g);
                }
            } else {
                GlobalFree(g);
            }
        }
    }
}

/* Copies the stream selection to the clipboard. True when the text really
 * reached the buffer (or there was nothing to copy), so a cut can delete
 * the selection only after the copy succeeded. */
static bool copy_selection(EditState *st, bool cut)
{
    BrdDoc *doc = st->core.view.doc;
    if (!doc || !st->core.view.has_selection) return false;

    bool is_block = st->core.view.sel_mode == BRD_SEL_BLOCK;
    uint32_t len = 0;
    uint8_t *bytes = NULL;
    if (is_block) {
        if (!win_block_copy_text(st, &bytes, &len)) {
            win_log(WIN_LOG_ERROR, "clipboard: cannot read the block");
            return false;
        }
    } else {
        if (st->core.view.sel_mode != BRD_SEL_STREAM) return false;
        if (st->core.view.sel_row0 == st->core.view.sel_row1
            && st->core.view.sel_col0 == st->core.view.sel_col1)
            return true;   /* empty selection: nothing to copy or lose */

        bytes = brd_doc_get_text_range(doc,
            st->core.view.sel_row0, st->core.view.sel_col0,
            st->core.view.sel_row1, st->core.view.sel_col1, &len);
        if (!bytes) {
            win_log(WIN_LOG_ERROR, "clipboard: cannot read the selection");
            return false;
        }
    }

    if (g_clip_fake) {
        free(g_clip_fake_text);
        g_clip_fake_text   = NULL;
        g_clip_fake_len    = 0;
        g_clip_fake_column = is_block;
        if (len) {
            g_clip_fake_text = (uint8_t *)malloc((size_t)len);
            if (!g_clip_fake_text) {
                brd_oom_report("malloc", "win_edit.copy.fake", len, NULL);
                free(bytes);
                return false;
            }
            memcpy(g_clip_fake_text, bytes, (size_t)len);
            g_clip_fake_len = len;
        }
        free(bytes);
        return true;
    }

    size_t units = clip_units_of(bytes, len, NULL);
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (units + 1) * sizeof(WCHAR));
    if (!g) {
        brd_oom_report("malloc", "win_edit.copy.GlobalAlloc",
                       (units + 1) * sizeof(WCHAR), NULL);
        free(bytes);
        return false;
    }
    WCHAR *w = (WCHAR *)GlobalLock(g);
    if (!w) {
        win_log(WIN_LOG_ERROR, "clipboard: GlobalLock failed (err %lu)",
                GetLastError());
        GlobalFree(g);
        free(bytes);
        return false;
    }
    size_t n = clip_units_of(bytes, len, w);
    w[n] = 0;
    char prev[200];
    clip_preview(w, n, prev);
    uint8_t *json = NULL;
    uint32_t json_len = 0;
    if (is_block) json = clip_vscode_json(w, n, &json_len);
    GlobalUnlock(g);
    if (!OpenClipboard(st->self)) {
        win_log(WIN_LOG_ERROR, "clipboard: open failed (err %lu)",
                GetLastError());
        GlobalFree(g);
        free(bytes);
        return false;
    }
    EmptyClipboard();
    bool placed = SetClipboardData(CF_UNICODETEXT, g) != NULL;
    if (!placed) {
        win_log(WIN_LOG_ERROR, "clipboard: SetClipboardData failed (err %lu)",
                GetLastError());
        GlobalFree(g);
    } else if (is_block) {
        clip_put_column_formats(json, json_len);
    }
    CloseClipboard();
    free(json);
    if (placed && !st->headless) {
        char sbuf[160];
        win_log(WIN_LOG_INFO, "clipboard: %s %Iu chars%s: \"%s\"",
                cut ? "cut" : "copy", n,
                pos_suffix(st, sbuf, sizeof sbuf), prev);
    }
    free(bytes);
    return placed;
}

void win_edit_cmd_copy(EditState *st, bool cut)
{
    bool has_sel = st->core.view.has_selection;
    bool stream_sel = has_sel && st->core.view.sel_mode == BRD_SEL_STREAM;
    bool block_sel  = has_sel && st->core.view.sel_mode == BRD_SEL_BLOCK;
    if (!copy_selection(st, cut)) {
        if (has_sel)
            win_toast_show(L"Clipboard unavailable: the selection was not "
                           L"copied.");
        return;
    }
    if (!cut) return;
    if (block_sel) {
        if (!win_block_delete(st))
            win_log(WIN_LOG_ERROR, "cut: block delete failed");
        return;
    }
    if (!stream_sel) return;
    if (!win_edit_delete_selection(st)) return;
    win_edit_after_edit(st, st->core.view.caret_row, st->core.view.caret_col);
}

/* ── paste: source, segmentation, blob ─────────────────────────────── */

struct PasteSeg { uint32_t off, len; };

uint8_t *win_edit_debug_clip_vscode_json(const uint8_t *bytes, uint32_t len,
                                         uint32_t *out_len)
{
    *out_len = 0;
    size_t units = clip_units_of(bytes, len, NULL);
    WCHAR *w = (WCHAR *)malloc((units + 1) * sizeof(WCHAR));
    if (!w) return NULL;
    clip_units_of(bytes, len, w);
    uint8_t *json = clip_vscode_json(w, units, out_len);
    free(w);
    return json;
}

/* Clipboard is open. vscode-editor-data is a small JSON object; only
 * version 1 with isBlock true marks a column. */
static bool clip_vscode_is_block(void)
{
    if (!g_cf_vscode) return false;
    HANDLE h = GetClipboardData(g_cf_vscode);
    if (!h) return false;
    SIZE_T sz = GlobalSize(h);
    if (sz == 0 || sz > 65536) return false;
    const char *src = (const char *)GlobalLock(h);
    if (!src) return false;
    char *text = (char *)malloc(sz + 1);
    bool block = false;
    if (text) {
        memcpy(text, src, sz);
        text[sz] = 0;
        BrdJsonDom *dom = NULL;
        if (brd_json_dom_parse(text, sz, &dom)) {
            BrdJsonNode ver = brd_json_member(dom, 0, "version");
            BrdJsonNode blk = brd_json_member(dom, 0, "isBlock");
            if (brd_json_type(dom, ver) == BRD_JSON_NUMBER
                && brd_json_num(dom, ver) == 1.0
                && brd_json_type(dom, blk) == BRD_JSON_BOOL
                && brd_json_bool(dom, blk))
                block = true;
            brd_json_dom_free(dom);
        }
        free(text);
    }
    GlobalUnlock(h);
    return block;
}

/* Clip source as internal bytes (malloc'd, caller frees). Returns false
 * when there is nothing to paste at all (no format, OOM); an EMPTY clip
 * is true with *out_bytes == NULL / *out_len == 0 — the paste still runs
 * (an empty clip pasted over a selection yields one undoable delete).
 * *out_column is the MSDEVColumnSelect / vscode-editor-data isBlock
 * marker. */
static bool paste_source_bytes(EditState *st, uint8_t **out_bytes,
                               uint32_t *out_len, bool *out_column)
{
    *out_bytes  = NULL;
    *out_len    = 0;
    *out_column = false;

    if (g_clip_fake) {
        *out_column = g_clip_fake_column;
        if (!g_clip_fake_len) return true;
        uint8_t *bytes = (uint8_t *)malloc((size_t)g_clip_fake_len);
        if (!bytes) {
            brd_oom_report("malloc", "win_edit.paste.fake",
                           (size_t)g_clip_fake_len, NULL);
            return false;
        }
        memcpy(bytes, g_clip_fake_text, (size_t)g_clip_fake_len);
        *out_bytes = bytes;
        *out_len   = g_clip_fake_len;
        return true;
    }

    if (!IsClipboardFormatAvailable(CF_UNICODETEXT)) return false;
    if (!OpenClipboard(st->self)) return false;
    clip_formats_ensure();
    bool column = g_cf_column
               && IsClipboardFormatAvailable(g_cf_column) != FALSE;
    if (!column) column = clip_vscode_is_block();
    *out_column = column;

    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (!h) { CloseClipboard(); return false; }
    SIZE_T sz = GlobalSize(h);
    WCHAR *src = (WCHAR *)GlobalLock(h);
    if (!src) { CloseClipboard(); return false; }

    /* own copy: the clipboard block dies at CloseClipboard. A malformed
     * source may hand out an odd byte count — round down to whole units
     * and force a terminator so wcslen stays inside */
    size_t cap = sz / sizeof(WCHAR);
    if (cap == 0) cap = 1;
    WCHAR *text = (WCHAR *)malloc(cap * sizeof(WCHAR));
    if (!text) {
        brd_oom_report("malloc", "win_edit.paste.clip_copy",
                       cap * sizeof(WCHAR), NULL);
        GlobalUnlock(h);
        CloseClipboard();
        return false;
    }
    memcpy(text, src, cap * sizeof(WCHAR));
    GlobalUnlock(h);
    CloseClipboard();
    text[cap - 1] = 0;
    size_t wlen = wcslen(text);
    if (!st->headless) {
        char prev[200];
        char sbuf[160];
        clip_preview(text, wlen, prev);
        win_log(WIN_LOG_INFO, "clipboard: paste %Iu chars%s: \"%s\"",
                wlen, pos_suffix(st, sbuf, sizeof sbuf), prev);
    }

    /* UTF-16 -> internal bytes; lone surrogates (incl. the escape range)
     * become U+FFFD */
    uint8_t *bytes = (uint8_t *)malloc(wlen * 4u + 4u);
    if (!bytes) {
        brd_oom_report("malloc", "win_edit.paste.utf8", wlen * 4u + 4u, NULL);
        free(text);
        return false;
    }
    uint32_t n = 0;
    for (size_t k = 0; k < wlen; k++) {
        uint32_t cp = (uint32_t)text[k];
        if (cp >= 0xD800u && cp <= 0xDBFFu) {
            if (k + 1 < wlen && text[k + 1] >= 0xDC00u
                             && text[k + 1] <= 0xDFFFu) {
                cp = 0x10000u + ((cp - 0xD800u) << 10)
                   + (uint32_t)(text[k + 1] - 0xDC00u);
                k++;
            } else {
                cp = 0xFFFDu;
            }
        } else if (cp >= 0xDC00u && cp <= 0xDFFFu) {
            cp = 0xFFFDu;
        }
        int nw = brd_sesc_put_cp(bytes + n, cp);
        n += nw > 0 ? (uint32_t)nw
                    : (uint32_t)brd_sesc_put_cp(bytes + n, 0xFFFDu);
    }
    free(text);
    *out_bytes = bytes;
    *out_len   = n;
    return true;
}

/* Split internal bytes into paste lines: a plain CR/LF byte scan (UTF-8
 * keeps 0x0D/0x0A bytes only inside line breaks). Returns the segment
 * count; fills seg when non-NULL (must hold the counted number). */
static uint32_t paste_segments(const uint8_t *bytes, uint32_t n,
                               struct PasteSeg *seg)
{
    uint32_t count = 0, i = 0;
    for (;;) {
        uint32_t end = i;
        while (end < n && bytes[end] != 0x0D && bytes[end] != 0x0A)
            end++;
        if (seg) {
            seg[count].off = i;
            seg[count].len = end - i;
        }
        count++;
        if (end >= n) break;
        i = end + ((bytes[end] == 0x0D && end + 1 < n
                    && bytes[end + 1] == 0x0A) ? 2u : 1u);
    }
    return count;
}

/* Piece-format blob (see brd_doc.h insert_block): every segment with its
 * own EOL marker, the last one BRD_EOL_NONE; pad_first spaces are prepended
 * to the first segment and pad_last appended to the last (virtual-space /
 * split-tab materialization in one undo step). NULL on OOM. */
static uint8_t *paste_blob_build(const struct PasteSeg *seg, uint32_t nseg,
                                 const uint8_t *bytes, BrdEol eol,
                                 uint32_t pad_first, uint32_t pad_last,
                                 uint32_t *out_len)
{
    uint32_t len = 4 + pad_first + pad_last;
    for (uint32_t s = 0; s < nseg; s++)
        len += 5 + seg[s].len;
    uint8_t *blob = (uint8_t *)malloc(len);
    if (!blob) {
        brd_oom_report("malloc", "win_edit.paste.blob", len, NULL);
        return NULL;
    }
    uint8_t *p = blob;
    *p++ = (uint8_t)nseg;
    *p++ = (uint8_t)(nseg >> 8);
    *p++ = (uint8_t)(nseg >> 16);
    *p++ = (uint8_t)(nseg >> 24);
    for (uint32_t s = 0; s < nseg; s++) {
        uint32_t seg_len = seg[s].len;
        uint32_t first = s == 0 ? pad_first : 0;
        uint32_t last  = s + 1 == nseg ? pad_last : 0;
        uint32_t sl = seg_len + first + last;
        *p++ = (uint8_t)sl;
        *p++ = (uint8_t)(sl >> 8);
        *p++ = (uint8_t)(sl >> 16);
        *p++ = (uint8_t)(sl >> 24);
        if (first) {
            memset(p, ' ', first);
            p += first;
        }
        if (seg_len) memcpy(p, bytes + seg[s].off, seg_len);
        p += seg_len;
        if (last) {
            memset(p, ' ', last);
            p += last;
        }
        *p++ = (s + 1 < nseg) ? (uint8_t)eol : (uint8_t)BRD_EOL_NONE;
    }
    *out_len = len;
    return blob;
}

/* Cells taken by `len` payload bytes starting at start_cell. */
static uint32_t clip_cells_from(uint32_t start_cell, const uint8_t *p,
                                uint32_t len, int tab_size)
{
    if (tab_size < 1) tab_size = 1;
    uint32_t cell = start_cell;
    uint32_t off = 0;
    while (off < len) {
        uint32_t cp = brd_sesc_cp_at(p + off, len - off);
        uint32_t n  = brd_sesc_seq_len(p + off, len - off);
        if (!n) n = 1;
        off += n;
        if (cp == '\t')
            cell += (uint32_t)tab_size - cell % (uint32_t)tab_size;
        else
            cell += brd_eaw_cells(cp);
    }
    return cell;
}

static uint32_t clip_clusters(const uint8_t *p, uint32_t len)
{
    uint32_t count = 0, off = 0;
    while (off < len) {
        uint32_t n = brd_sesc_seq_len(p + off, len - off);
        if (!n) n = 1;
        off += n;
        count++;
    }
    return count;
}

/* Byte column after `count` clusters from byte column col (line end as
 * the cap: an overwrite never eats the EOL). */
static uint32_t clip_advance_clusters(BrdDoc *doc, int row, uint32_t col,
                                      uint32_t count)
{
    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    uint32_t off = col;
    while (count-- && off < lb.len) {
        uint32_t n = brd_sesc_seq_len(lb.ptr + off, lb.len - off);
        if (!n) n = 1;
        off += n;
    }
    return off;
}

/* 1 = split, 0 = no tab edge at the cell, -1 = allocation/edit failure. */
static int split_tab_at(EditState *st, int row, uint32_t cell,
                        BrdEditInfo *out)
{
    BrdDoc *doc = st->core.view.doc;
    BrdGridCluster cl;
    if (!brd_grid_cluster_at_cell(doc, row, (int32_t)cell, &cl)) return 0;
    if (cl.kind != BRD_CLUSTER_TAB) return 0;
    if (cell <= cl.first_cell
        || cell >= cl.first_cell + cl.cells) return 0;
    uint8_t *sp = (uint8_t *)malloc(cl.cells ? cl.cells : 1);
    if (!sp) {
        brd_oom_report("malloc", "win_edit.paste.tabsplit", cl.cells, NULL);
        return -1;
    }
    memset(sp, ' ', cl.cells);
    BrdReplaceSpan span = {
        .row = row,
        .col = cl.byte_off,
        .old_len = cl.byte_len,
        .new_bytes = sp,
        .new_len = cl.cells,
    };
    bool ok = brd_doc_replace_spans(doc, &span, 1,
                                    st->core.view.caret_row, st->core.view.caret_col,
                                    out);
    free(sp);
    return ok ? 1 : -1;
}

/* Append `need` empty lines at EOF as one insert_block op. */
static bool paste_extend_eof(BrdDoc *doc, int need, BrdEditInfo *out)
{
    if (need <= 0) return true;
    int last = doc->line_count - 1;
    uint32_t tail = brd_doc_line_len(doc, last);
    uint32_t count = (uint32_t)need + 1;
    uint32_t len = 4 + count * 5;
    uint8_t *blob = (uint8_t *)malloc(len);
    if (!blob) {
        brd_oom_report("malloc", "win_edit.paste.eof", len, NULL);
        return false;
    }
    uint8_t *p = blob;
    *p++ = (uint8_t)count;
    *p++ = (uint8_t)(count >> 8);
    *p++ = (uint8_t)(count >> 16);
    *p++ = (uint8_t)(count >> 24);
    for (uint32_t i = 0; i < count; i++) {
        *p++ = 0;
        *p++ = 0;
        *p++ = 0;
        *p++ = 0;
        *p++ = i + 1 < count ? (uint8_t)doc->paste_eol
                             : (uint8_t)BRD_EOL_NONE;
    }
    int nr = last, nc = (int)tail;
    bool ok = brd_doc_insert_block(doc, last, tail, blob, len, out, &nr, &nc);
    free(blob);
    return ok;
}

/* Column insert at the caret (or at the start of a deleted stream
 * selection): one line per clip row, left padding to the caret cell,
 * right padding to the widest row, EOF grown as needed. */
static bool paste_column(EditState *st, const uint8_t *bytes,
                         const struct PasteSeg *seg, uint32_t nseg,
                         BrdOpSelSnap pre)
{
    BrdView *v = &st->core.view;
    BrdDoc *doc = v->doc;
    if (!nseg) return false;

    EditTxn tx;
    edit_txn_begin(&tx, st, pre, true, true);
    if (!edit_txn_delete(&tx)) {
        edit_txn_end(&tx);
        return false;
    }

    int row = v->caret_row, col = v->caret_col;
    note_caret_cell(st);
    uint32_t c0 = (!wrap_on(st) && v->caret_cell >= 0)
                ? (uint32_t)v->caret_cell
                : edit_cell_of_col(st, row, (uint32_t)col);

    BrdEditInfo *steps = (BrdEditInfo *)calloc((size_t)nseg * 3 + 2,
                                               sizeof *steps);
    if (!steps) {
        brd_oom_report("malloc", "win_edit.paste.colsteps",
                       ((size_t)nseg * 3 + 2) * sizeof *steps, NULL);
        edit_txn_end(&tx);
        return false;
    }
    int nsteps = 0;
    bool failed = false;

    int need = (int)nseg - (doc->line_count - row);
    if (need > 0) {
        if (paste_extend_eof(doc, need, &steps[nsteps])) {
            nsteps++;
        } else {
            failed = true;
        }
    }

    uint32_t max_end = c0;
    if (!failed) {
        for (uint32_t i = 0; i < nseg; i++) {
            uint32_t end = clip_cells_from(c0, bytes + seg[i].off,
                                           seg[i].len, doc->tab_size);
            if (end > max_end) max_end = end;
        }
    }

    int fin_row = row + (int)nseg - 1;
    int fin_col = col;
    for (uint32_t i = 0; !failed && i < nseg; i++) {
        int r = row + (int)i;
        uint32_t cells = brd_grid_line_cells(doc, r);
        uint32_t pad_left = c0 > cells ? c0 - cells : 0;
        uint32_t end_cell = clip_cells_from(c0, bytes + seg[i].off,
                                            seg[i].len, doc->tab_size);
        uint32_t pad_right = max_end > end_cell ? max_end - end_cell : 0;

        BrdEditInfo sp_ei;
        int sp = split_tab_at(st, r, c0, &sp_ei);
        if (sp < 0) {
            failed = true;
            break;
        }
        if (sp) steps[nsteps++] = sp_ei;
        uint32_t ins_pos = brd_grid_col_of_cell(doc, r, (int32_t)c0);

        if (v->overwrite && !tx.had_sel) {
            uint32_t ncl = clip_clusters(bytes + seg[i].off, seg[i].len);
            uint32_t end_pos = clip_advance_clusters(doc, r, ins_pos, ncl);
            if (end_pos > ins_pos) {
                BrdEditInfo de;
                if (!brd_doc_delete_range(doc, r, (int)ins_pos,
                                          r, (int)end_pos, &de)) {
                    failed = true;
                    break;
                }
                steps[nsteps++] = de;
            }
        }
        if (failed) break;

        uint32_t total = pad_left + seg[i].len + pad_right;
        uint8_t *buf = (uint8_t *)malloc(total ? total : 1);
        if (!buf) {
            brd_oom_report("malloc", "win_edit.paste.colrow",
                           total ? total : 1, NULL);
            failed = true;
            break;
        }
        uint8_t *p = buf;
        if (pad_left) {
            memset(p, ' ', pad_left);
            p += pad_left;
        }
        if (seg[i].len) {
            memcpy(p, bytes + seg[i].off, seg[i].len);
            p += seg[i].len;
        }
        if (pad_right) {
            memset(p, ' ', pad_right);
            p += pad_right;
        }
        if (total) {
            BrdEditInfo ie;
            int nr = r, nc = (int)ins_pos;
            bool ok = brd_doc_insert_bytes(doc, r, ins_pos, buf, total,
                                           &ie, &nr, &nc);
            free(buf);
            if (!ok) {
                failed = true;
                break;
            }
            steps[nsteps++] = ie;
        } else {
            free(buf);
        }
        if (r == fin_row) fin_col = (int)(ins_pos + total);
    }
    edit_txn_end(&tx);

    for (int i = 0; i + 1 < nsteps; i++) steps[i].next = &steps[i + 1];
    const BrdEditInfo *chain = nsteps ? &steps[0] : NULL;
    edit_txn_note_delete(&tx);
    edit_txn_finish(&tx, chain, fin_row, fin_col, false);
    free(steps);
    if (failed) {
        win_log(WIN_LOG_ERROR, "paste: column insert failed");
        win_toast_show(L"Cannot paste: out of memory.");
    }
    return !failed;
}

void win_edit_cmd_paste(EditState *st)
{
    win_edit_cmd_paste_ex(st, false);
}

void win_edit_cmd_paste_ex(EditState *st, bool plain)
{
    BrdView *v = &st->core.view;
    BrdDoc *doc = v->doc;
    if (!doc) return;

    uint8_t *bytes = NULL;
    uint32_t n = 0;
    bool column = false;
    if (!paste_source_bytes(st, &bytes, &n, &column)) return;
    if (plain) column = false;

    /* An empty clip with nothing selected has nothing to paste; a bulk
     * insert of zero bytes would leave a zero-length undo op behind. */
    if (n == 0 && !v->has_selection) {
        free(bytes);
        return;
    }

    uint32_t nseg = 0;
    struct PasteSeg *seg = NULL;
    if (n > 0) {
        nseg = paste_segments(bytes, n, NULL);
        seg = (struct PasteSeg *)malloc((size_t)nseg * sizeof *seg);
        if (!seg) {
            brd_oom_report("malloc", "win_edit.paste.segments",
                           (size_t)nseg * sizeof *seg, NULL);
            free(bytes);
            return;
        }
        paste_segments(bytes, n, seg);
    }

    BrdOpSelSnap pre = sel_snap_of(st);
    bool block = v->has_selection && v->sel_mode == BRD_SEL_BLOCK;
    if (block) {
        /* External clips almost always end with an EOL; a marked clip
         * does not, so its trailing empty line is intentional. */
        if (!column && nseg > 1 && seg[nseg - 1].len == 0) nseg--;
        if (n == 0) nseg = 1;
        static const uint8_t empty_row = 0;
        const uint8_t **rows = (const uint8_t **)calloc(
            (size_t)nseg, sizeof *rows);
        uint32_t *lens = (uint32_t *)calloc((size_t)nseg, sizeof *lens);
        if (!rows || !lens) {
            brd_oom_report("malloc", "win_edit.paste.rows",
                           (size_t)nseg * (sizeof *rows + sizeof *lens),
                           NULL);
            free(rows);
            free(lens);
            free(seg);
            free(bytes);
            win_toast_show(L"Cannot paste: out of memory.");
            return;
        }
        for (uint32_t i = 0; i < nseg; i++) {
            rows[i] = n ? bytes + seg[i].off : &empty_row;
            lens[i] = n ? seg[i].len : 0;
        }
        bool ok = win_block_paste_rows(st, rows, lens, (int)nseg, plain);
        free(rows);
        free(lens);
        free(seg);
        free(bytes);
        if (!ok) {
            win_log(WIN_LOG_ERROR, "paste: block edit failed");
            win_toast_show(L"Cannot paste: out of memory.");
        }
        return;
    }

    if (column && nseg > 0) {
        bool ok = paste_column(st, bytes, seg, nseg, pre);
        free(seg);
        free(bytes);
        if (!ok) win_log(WIN_LOG_ERROR, "paste: column edit failed");
        return;
    }

    brd_edit_drop_block(&st->core);

    int row = v->caret_row, col = v->caret_col;
    BrdEditInfo ei;
    int nr, nc;
    EditTxn tx;
    edit_txn_begin(&tx, st, pre, true, true);
    bool del_ok = edit_txn_delete(&tx);
    if (!del_ok) {
        edit_txn_end(&tx);
        free(seg);
        free(bytes);
        win_log(WIN_LOG_ERROR, "paste: selection delete failed");
        win_toast_show(L"Cannot paste: out of memory.");
        return;
    }
    row = v->caret_row;
    col = v->caret_col;
    nr = row;
    nc = col;
    note_caret_cell(st);

    /* The target indent style is fixed before any inserted bytes exist:
     * AUTO that finds no non-empty sample must not guess. */
    bool conv_spaces = false;
    bool conv_style = brd_doc_indent_style(doc, row, &conv_spaces);

    uint32_t pad_first = 0, pad_last = 0;
    BrdGridCluster tabcl;
    bool tab_split = caret_cluster_strict(st, row, &tabcl)
                  && tabcl.kind == BRD_CLUSTER_TAB;
    if (tab_split) {
        pad_first = (uint32_t)(v->caret_cell - (int32_t)tabcl.first_cell);
        pad_last  = tabcl.cells - pad_first;
    } else if (!v->has_selection && v->vspace && !wrap_on(st)
               && v->caret_cell
                  > (int32_t)brd_grid_line_cells(doc, row)) {
        pad_first = (uint32_t)(v->caret_cell
                    - (int32_t)brd_grid_line_cells(doc, row));
    }

    BrdEditInfo tab_del;
    bool have_tab_del = false;
    uint32_t ins_col = (uint32_t)col;
    if (tab_split) {
        if (brd_doc_delete_fwd(doc, row, (int)tabcl.byte_off,
                               (int)tabcl.byte_len, &tab_del)) {
            have_tab_del = true;
            ins_col = tabcl.byte_off;
        } else {
            tab_split = false;
            pad_first = pad_last = 0;
        }
    }

    /* Overwrite: replace as many clusters as the first clip line carries,
     * never past the EOL. A selection was already deleted above (selection
     * wins over overtype), and the tab-split branch above is itself an
     * overwrite of the tab. */
    BrdEditInfo ovr_del;
    bool have_ovr_del = false;
    if (v->overwrite && !tx.had_sel && !tab_split && nseg > 0) {
        uint32_t ncl = clip_clusters(bytes + seg[0].off, seg[0].len);
        uint32_t end = clip_advance_clusters(doc, row, ins_col, ncl);
        if (end > ins_col
            && brd_doc_delete_range(doc, row, (int)ins_col, row, (int)end,
                                    &ovr_del))
            have_ovr_del = true;
    }

    /* One bulk insert op: a split per clip line copied the whole remaining
     * tail of a huge line into a fresh pool block every time (a 26 KB
     * paste into a 2.3 MB line was enough to exhaust the pool). */
    bool inserted = false;
    if (n > 0) {
        uint32_t blob_len = 0;
        uint8_t *blob = paste_blob_build(seg, nseg, bytes, doc->paste_eol,
                                         pad_first, pad_last, &blob_len);
        if (blob) {
            inserted = brd_doc_insert_block(doc, row, ins_col, blob,
                                            blob_len, &ei, &nr, &nc);
            if (!inserted) {
                /* the selection/tab delete above may have landed already;
                 * multi-step rollback is out of scope */
                win_log(WIN_LOG_ERROR, "paste: edit failed");
                win_toast_show(L"Cannot paste: out of memory.");
                nr = row, nc = (int)ins_col;
            } else if (pad_last) {
                nc -= (int)pad_last;
                if (nc < 0) nc = 0;
            }
            free(blob);
        } else {
            win_log(WIN_LOG_ERROR, "paste: blob build failed");
            win_toast_show(L"Cannot paste: out of memory.");
            nr = row, nc = (int)ins_col;
        }
    }
    bool clip_ends_with_eol = nseg > 1 && seg[nseg - 1].len == 0;
    edit_txn_end(&tx);

    free(seg);
    free(bytes);
    edit_txn_note_delete(&tx);
    BrdEditInfo rins;
    bool have_rins = false;
    if (inserted) {
        uint32_t new_len = 0;
        rins = range_insert_bytes(&ei, &new_len)
            ? range_ei_len(row, (int)ins_col, nr, nc, true, 0, new_len)
            : range_ei(row, (int)ins_col, nr, nc, true);
        have_rins = true;
    }
    const BrdEditInfo *ins_note = NULL;
    if (have_tab_del) {
        if (have_rins) tab_del.next = &rins;
        ins_note = &tab_del;
    } else if (have_ovr_del) {
        if (have_rins) ovr_del.next = &rins;
        ins_note = &ovr_del;
    } else if (have_rins) {
        ins_note = &rins;
    }
    edit_txn_finish(&tx, ins_note, nr, nc, false);

    /* Second undo record: normalize the leading run of the inserted lines.
     * The first line only counts when the paste itself started at col 0;
     * every following inserted line starts at col 0 by construction. A clip
     * ending with an EOL leaves its last segment empty: the last line keeps
     * the receiver's tail and got no pasted bytes at col 0, so it is not
     * converted (the tab-split padding appended to it is a separate case). */
    if (inserted && conv_style && nseg > 0
        && nseg <= (uint32_t)(INT_MAX - row)) {
        bool tail_is_receiver = clip_ends_with_eol && pad_last == 0;
        int conv_r1 = row + (int)nseg - 1 - (tail_is_receiver ? 1 : 0);
        if (conv_r1 >= doc->line_count) conv_r1 = doc->line_count - 1;
        int conv_r0 = row + (ins_col == 0 ? 0 : 1);
        if (conv_r0 <= conv_r1) {
            BrdOpSelSnap cpre = sel_snap_of(st);
            brd_doc_begin_group_pre(doc, &cpre);
            BrdEditInfo cei;
            bool conv_ok = brd_doc_convert_indent(doc, conv_r0, conv_r1,
                                                  conv_spaces, false,
                                                  v->caret_row, v->caret_col,
                                                  &cei);
            brd_doc_end_group(doc);
            if (!conv_ok) {
                win_log(WIN_LOG_ERROR,
                        "paste: indent conversion failed (r%d..%d)",
                        conv_r0, conv_r1);
                win_toast_show(L"Paste: indentation conversion failed.");
            } else if (cei.is_series) {
                /* The insert note measured the pasted rows under the clip's
                 * own byte lengths; conversion moved them. Invalidate those
                 * rows now: otherwise the next layout sync sees a stale
                 * content version and drops the whole wrap layout. */
                wrap_note_edit(st, &cei);
                int cr = v->caret_row, cc = v->caret_col;
                BrdView tmp = { 0 };
                tmp.doc = doc;
                brd_view_apply_edit_point(&tmp, &cei, &cr, &cc);
                win_edit_after_edit(st, cr, cc);
                BrdOpSelSnap cpost = sel_snap_of(st);
                brd_doc_group_post_sel(doc, &cpost);
                win_edit_notify_doc_changed(st, &cei);
            }
        }
    }
}

