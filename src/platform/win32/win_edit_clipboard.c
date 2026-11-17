#include "win_edit_internal.h"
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
    BrdView *v = &st->view;
    if (v->has_selection) {
        if (v->sel_mode == BRD_SEL_BLOCK)
            snprintf(buf, cap,
                     " (pane %d, caret %d:%d c%d goal %d"
                     " scroll %d:%d, blk %d:%d-%d:%d)",
                     st->pane, v->caret_row, v->caret_col, v->caret_cell,
                     st->goal_cell, v->h_scroll, v->v_scroll,
                     v->blk_r0, v->blk_c0, v->blk_r1, v->blk_c1);
        else
            snprintf(buf, cap,
                     " (pane %d, caret %d:%d goal %d scroll %d:%d,"
                     " sel %d:%d-%d:%d)",
                     st->pane, v->caret_row, v->caret_col, st->goal_cell,
                     v->h_scroll, v->v_scroll,
                     v->sel_row0, v->sel_col0, v->sel_row1, v->sel_col1);
    } else {
        snprintf(buf, cap,
                 " (pane %d, caret %d:%d goal %d scroll %d:%d)",
                 st->pane, v->caret_row, v->caret_col, st->goal_cell,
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
static bool     g_clip_fake      = false;
static uint8_t *g_clip_fake_text = NULL;
static uint32_t g_clip_fake_len  = 0;

void win_edit_use_fake_clipboard(const uint8_t *bytes, uint32_t len)
{
    g_clip_fake      = bytes != NULL;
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
        g_clip_fake_text = copy;
        g_clip_fake_len  = (uint32_t)(bytes - 1);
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

/* Copies the stream selection to the clipboard. True when the text really
 * reached the buffer (or there was nothing to copy), so a cut can delete
 * the selection only after the copy succeeded. */
static bool copy_selection(EditState *st, bool cut)
{
    BrdDoc *doc = st->view.doc;
    if (!doc || !st->view.has_selection) return false;

    uint32_t len = 0;
    uint8_t *bytes = NULL;
    if (st->view.sel_mode == BRD_SEL_BLOCK) {
        if (!win_block_copy_text(st, &bytes, &len)) {
            win_log(WIN_LOG_ERROR, "clipboard: cannot read the block");
            return false;
        }
    } else {
        if (st->view.sel_mode != BRD_SEL_STREAM) return false;
        if (st->view.sel_row0 == st->view.sel_row1
            && st->view.sel_col0 == st->view.sel_col1)
            return true;   /* empty selection: nothing to copy or lose */

        bytes = brd_doc_get_text_range(doc,
            st->view.sel_row0, st->view.sel_col0,
            st->view.sel_row1, st->view.sel_col1, &len);
        if (!bytes) {
            win_log(WIN_LOG_ERROR, "clipboard: cannot read the selection");
            return false;
        }
    }

    if (g_clip_fake) {
        free(g_clip_fake_text);
        g_clip_fake_text = NULL;
        g_clip_fake_len  = 0;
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
    }
    CloseClipboard();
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
    bool has_sel = st->view.has_selection;
    bool stream_sel = has_sel && st->view.sel_mode == BRD_SEL_STREAM;
    bool block_sel  = has_sel && st->view.sel_mode == BRD_SEL_BLOCK;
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
    win_edit_after_edit(st, st->view.caret_row, st->view.caret_col);
}

/* ── paste: source, segmentation, blob ─────────────────────────────── */

struct PasteSeg { uint32_t off, len; };

/* Clip source as internal bytes (malloc'd, caller frees). Returns false
 * when there is nothing to paste at all (no format, OOM); an EMPTY clip
 * is true with *out_bytes == NULL / *out_len == 0 — the paste still runs
 * (an empty clip pasted over a selection yields one undoable delete). */
static bool paste_source_bytes(EditState *st, uint8_t **out_bytes,
                               uint32_t *out_len)
{
    *out_bytes = NULL;
    *out_len   = 0;

    if (g_clip_fake) {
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

void win_edit_cmd_paste(EditState *st)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc) return;

    uint8_t *bytes = NULL;
    uint32_t n = 0;
    if (!paste_source_bytes(st, &bytes, &n)) return;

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

    BrdOpSelSnap pre = sel_snap_of(st);   /* before drop_block */
    drop_block(st);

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
                                                  conv_spaces,
                                                  v->caret_row, v->caret_col,
                                                  &cei);
            brd_doc_end_group(doc);
            if (!conv_ok) {
                win_log(WIN_LOG_ERROR,
                        "paste: indent conversion failed (r%d..%d)",
                        conv_r0, conv_r1);
                win_toast_show(L"Paste: indentation conversion failed.");
            } else if (cei.is_series) {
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

