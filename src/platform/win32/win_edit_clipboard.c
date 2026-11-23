#include "win_edit_internal.h"
#include "win_toast.h"
#include "core/diag/brd_json_dom.h"
#include "core/brd_oom.h"
#include "core/brd_sesc.h"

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

/* env.clip_set (BrdEditEnv): pack the core engine's internal bytes into
 * the Win32 formats. An empty stream copy never reached the clipboard in
 * the win engine, so len == 0 stays a no-op success. */
bool win_edit_clip_set(void *ud, const uint8_t *bytes, uint32_t len,
                       bool column)
{
    EditState *st = (EditState *)ud;
    if (!bytes || len == 0) return true;

    if (g_clip_fake) {
        free(g_clip_fake_text);
        g_clip_fake_text   = NULL;
        g_clip_fake_len    = 0;
        g_clip_fake_column = column;
        g_clip_fake_text = (uint8_t *)malloc((size_t)len);
        if (!g_clip_fake_text) {
            brd_oom_report("malloc", "win_edit.clip.set.fake", len, NULL);
            return false;
        }
        memcpy(g_clip_fake_text, bytes, (size_t)len);
        g_clip_fake_len = len;
        return true;
    }

    size_t units = clip_units_of(bytes, len, NULL);
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (units + 1) * sizeof(WCHAR));
    if (!g) {
        brd_oom_report("malloc", "win_edit.clip.set.GlobalAlloc",
                       (units + 1) * sizeof(WCHAR), NULL);
        return false;
    }
    WCHAR *w = (WCHAR *)GlobalLock(g);
    if (!w) {
        win_log(WIN_LOG_ERROR, "clipboard: GlobalLock failed (err %lu)",
                GetLastError());
        GlobalFree(g);
        return false;
    }
    size_t n = clip_units_of(bytes, len, w);
    w[n] = 0;
    char prev[200];
    clip_preview(w, n, prev);
    uint8_t *json = NULL;
    uint32_t json_len = 0;
    if (column) json = clip_vscode_json(w, n, &json_len);
    GlobalUnlock(g);
    if (!OpenClipboard(st->self)) {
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
    } else if (column) {
        clip_put_column_formats(json, json_len);
    }
    CloseClipboard();
    free(json);
    if (placed && !st->headless) {
        char sbuf[160];
        win_log(WIN_LOG_INFO, "clipboard: set %Iu chars%s: \"%s\"",
                n, pos_suffix(st, sbuf, sizeof sbuf), prev);
    }
    return placed;
}

void win_edit_cmd_copy(EditState *st, bool cut)
{
    bool has_sel = st->core.view.has_selection;
    BrdEditViewport vp = win_edit_viewport(st);
    bool ok = cut
        ? brd_edit_cut(&st->core, win_edit_now_us(st), &vp)
        : brd_edit_copy(&st->core, NULL, NULL, NULL);
    if (!ok && has_sel)
        win_toast_show(L"Clipboard unavailable: the selection was not "
                       L"copied.");
}

/* ── paste source ───────────────────────────────────────────────────── */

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

/* env.clip_get (BrdEditEnv): the clip source as internal bytes. */
bool win_edit_clip_get(void *ud, uint8_t **out_bytes, uint32_t *out_len,
                       bool *out_column)
{
    return paste_source_bytes((EditState *)ud, out_bytes, out_len,
                              out_column);
}

void win_edit_cmd_paste(EditState *st)
{
    win_edit_cmd_paste_ex(st, false);
}

void win_edit_cmd_paste_ex(EditState *st, bool plain)
{
    if (!st->core.view.doc) return;
    BrdEditViewport vp = win_edit_viewport(st);
    if (brd_edit_paste(&st->core, plain, win_edit_now_us(st), &vp)) return;
    if (!win_edit_can_paste(st->self)) return;
    win_log(WIN_LOG_ERROR, "paste: edit failed");
    win_toast_show(L"Cannot paste.");
}
