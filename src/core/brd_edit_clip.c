#include "brd_edit_state_internal.h"

#include "brd_alloc.h"
#include "brd_cluster.h"
#include "brd_oom.h"
#include "brd_sesc.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

/* ── clipboard engine (T1.3) ────────────────────────────────────────── */

typedef struct {
    uint32_t off, len;
} EsPasteSeg;

/* Copy the active selection: block → the cell-rectangle text; stream →
 * each line keeps its own EOL. An empty stream selection is a no-op. */
static bool es_copy_selection(BrdEditState *st, uint8_t **out_bytes,
                              uint32_t *out_len, bool *out_column)
{
    BrdDoc *doc = st->view.doc;
    *out_bytes = NULL;
    *out_len = 0;
    *out_column = false;
    if (!doc || !st->view.has_selection) return false;

    bool is_block = st->view.sel_mode == BRD_SEL_BLOCK;
    uint32_t len = 0;
    uint8_t *bytes = NULL;
    if (is_block) {
        if (!es_block_copy_text(st, &bytes, &len)) return false;
    } else {
        if (st->view.sel_mode != BRD_SEL_STREAM) return false;
        if (st->view.sel_row0 == st->view.sel_row1
            && st->view.sel_col0 == st->view.sel_col1)
            return true;   /* empty selection: nothing to copy or lose */

        bytes = brd_doc_get_text_range(doc,
            st->view.sel_row0, st->view.sel_col0,
            st->view.sel_row1, st->view.sel_col1, &len);
        if (!bytes) return false;
    }
    *out_bytes = bytes;
    *out_len = len;
    *out_column = is_block;
    return true;
}

bool brd_edit_can_copy(const BrdEditState *st)
{
    if (!st->view.has_selection) return false;
    if (st->view.sel_mode == BRD_SEL_BLOCK)
        return st->view.blk_c1 > st->view.blk_c0;
    return true;
}

bool brd_edit_copy(BrdEditState *st, uint8_t **out_bytes, uint32_t *out_len,
                   bool *out_column)
{
    uint8_t *bytes = NULL;
    uint32_t len = 0;
    bool column = false;
    if (!es_copy_selection(st, &bytes, &len, &column)) return false;
    bool packed = true;
    if (st->env.clip_set)
        packed = st->env.clip_set(st->env.ud, bytes, len, column);
    if (out_bytes) {
        *out_bytes = bytes;
    } else {
        free(bytes);
    }
    if (out_len) *out_len = len;
    if (out_column) *out_column = column;
    /* a caller that asked for the bytes still gets them; a clipboard-only
     * call reports the pack failure so the platform can surface it */
    return packed || out_bytes != NULL;
}

bool brd_edit_cut(BrdEditState *st, uint64_t now_us,
                  const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    bool has_sel = v->has_selection;
    bool stream_sel = has_sel && v->sel_mode == BRD_SEL_STREAM;
    bool block_sel  = has_sel && v->sel_mode == BRD_SEL_BLOCK;
    uint8_t *bytes = NULL;
    uint32_t len = 0;
    bool column = false;
    if (!es_copy_selection(st, &bytes, &len, &column)) return false;
    bool packed = true;
    if (st->env.clip_set)
        packed = st->env.clip_set(st->env.ud, bytes, len, column);
    free(bytes);
    /* never delete text that did not reach the clipboard */
    if (!packed) return false;
    if (!has_sel) return true;
    if (block_sel) return es_block_delete(st, now_us, vp);
    if (!stream_sel) return true;
    if (!es_delete_selection(st, vp, now_us)) return false;
    es_after_edit(st, v->caret_row, v->caret_col, now_us, vp);
    return true;
}

/* Split internal bytes into paste lines: a plain CR/LF byte scan (UTF-8
 * keeps 0x0D/0x0A bytes only inside line breaks). Returns the segment
 * count; fills seg when non-NULL (must hold the counted number). */
static uint32_t es_paste_segments(const uint8_t *bytes, uint32_t n,
                                  EsPasteSeg *seg)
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
 * own EOL marker, the last one BRD_EOL_NONE; pad_first spaces are
 * prepended to the first segment and pad_last appended to the last
 * (virtual-space / split-tab materialization in one undo step). */
bool brd_edit_paste_blob_fits(uint32_t nseg, uint64_t sum_len, uint64_t pads,
                              uint64_t *out_total)
{
    const uint64_t total = 4u + (uint64_t)nseg * 5u + pads + sum_len;
    if (out_total) *out_total = total;
    if (total > UINT32_MAX) return false;
    if (sum_len + pads > BRD_MAX_DOC_BYTES) return false;
    return true;
}

static uint8_t *es_paste_blob_build(const EsPasteSeg *seg, uint32_t nseg,
                                    const uint8_t *bytes, BrdEol eol,
                                    uint32_t pad_first, uint32_t pad_last,
                                    uint32_t *out_len)
{
    uint64_t sum_len = 0;
    for (uint32_t s = 0; s < nseg; s++)
        sum_len += seg[s].len;
    uint64_t total = 0;
    if (!brd_edit_paste_blob_fits(nseg, sum_len,
                                  (uint64_t)pad_first + pad_last, &total)) {
        brd_oom_report("limit", "brd_edit.paste.blob", (size_t)total,
                       "paste blob exceeds the document cap");
        return NULL;
    }
    uint32_t len = (uint32_t)total;
    uint8_t *blob = (uint8_t *)malloc(len);
    if (!blob) {
        brd_oom_report("malloc", "brd_edit.paste.blob", len, NULL);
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

static uint32_t es_clip_cells_from(uint32_t start_cell, const uint8_t *p,
                                   uint32_t len, int tab_size)
{
    return es_paste_cells_from(start_cell, p, len, tab_size);
}

static uint32_t es_clip_clusters(const uint8_t *p, uint32_t len)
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
static uint32_t es_clip_advance_clusters(BrdDoc *doc, int row, uint32_t col,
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
static int es_split_tab_at(BrdEditState *st, int row, uint32_t cell,
                           BrdEditInfo *out)
{
    BrdDoc *doc = st->view.doc;
    BrdGridCluster cl;
    if (!brd_grid_cluster_at_cell(doc, row, (int32_t)cell, &cl)) return 0;
    if (cl.kind != BRD_CLUSTER_TAB) return 0;
    if (cell <= cl.first_cell
        || cell >= cl.first_cell + cl.cells) return 0;
    uint8_t *sp = (uint8_t *)malloc(cl.cells ? cl.cells : 1);
    if (!sp) {
        brd_oom_report("malloc", "brd_edit.paste.tabsplit", cl.cells, NULL);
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
                                    st->view.caret_row,
                                    st->view.caret_col, out);
    free(sp);
    return ok ? 1 : -1;
}

/* Append `need` empty lines at EOF as one insert_block op. */
static bool es_paste_extend_eof(BrdDoc *doc, int need, BrdEditInfo *out)
{
    if (need <= 0) return true;
    int last = doc->line_count - 1;
    uint32_t tail = brd_doc_line_len(doc, last);
    uint32_t count = (uint32_t)need + 1;
    uint32_t len = 4 + count * 5;
    uint8_t *blob = (uint8_t *)malloc(len);
    if (!blob) {
        brd_oom_report("malloc", "brd_edit.paste.eof", len, NULL);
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
    bool ok = brd_doc_insert_block(doc, last, tail, blob, len, out,
                                   &nr, &nc);
    free(blob);
    return ok;
}

/* Column insert at the caret (or at the start of a deleted stream
 * selection): one line per clip row, left padding to the caret cell,
 * right padding to the widest row, EOF grown as needed. */
static bool es_paste_column(BrdEditState *st, const uint8_t *bytes,
                            const EsPasteSeg *seg, uint32_t nseg,
                            BrdOpSelSnap pre, uint64_t now_us,
                            const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!nseg) return false;

    EsTxn tx;
    es_txn_begin(&tx, st, pre, true, true);
    if (!es_txn_delete(&tx)) {
        es_txn_end(&tx);
        return false;
    }

    int row = v->caret_row, col = v->caret_col;
    uint32_t c0 = (!es_wrap_on(st) && v->caret_cell >= 0)
                ? (uint32_t)v->caret_cell
                : es_edit_cell_of_col(st, row, (uint32_t)col);

    BrdEditInfo *steps = (BrdEditInfo *)brd_calloc((size_t)nseg * 3 + 2,
                                                   sizeof *steps);
    if (!steps) {
        brd_oom_report("malloc", "brd_edit.paste.colsteps",
                       ((size_t)nseg * 3 + 2) * sizeof *steps, NULL);
        es_txn_end(&tx);
        /* The selection delete already landed: report its real delta. */
        es_txn_note_delete(&tx);
        es_txn_finish(&tx, NULL, v->caret_row, v->caret_col, false,
                      now_us, vp);
        return false;
    }
    uint64_t arena_need = (uint64_t)nseg * SERIES_QUAD_BYTES;
    BrdEiArena arena;
    if (arena_need > SIZE_MAX
        || !brd_ei_arena_init(&arena, (size_t)arena_need)) {
        free(steps);
        es_txn_end(&tx);
        es_txn_note_delete(&tx);
        es_txn_finish(&tx, NULL, v->caret_row, v->caret_col, false,
                      now_us, vp);
        return false;
    }
    int nsteps = 0;
    bool failed = false;

    int need = (int)nseg - (doc->line_count - row);
    if (need > 0) {
        if (es_paste_extend_eof(doc, need, &steps[nsteps])) {
            nsteps++;
        } else {
            failed = true;
        }
    }

    uint32_t max_end = c0;
    if (!failed) {
        for (uint32_t i = 0; i < nseg; i++) {
            uint32_t end = es_clip_cells_from(c0, bytes + seg[i].off,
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
        uint32_t end_cell = es_clip_cells_from(c0, bytes + seg[i].off,
                                               seg[i].len, doc->tab_size);
        uint32_t pad_right = max_end > end_cell ? max_end - end_cell : 0;

        BrdEditInfo sp_ei;
        int sp = es_split_tab_at(st, r, c0, &sp_ei);
        if (sp < 0) {
            failed = true;
            break;
        }
        if (sp) {
            steps[nsteps] = sp_ei;
            if (!brd_ei_arena_pin(&arena, &steps[nsteps])) {
                failed = true;
                break;
            }
            nsteps++;
        }
        uint32_t ins_pos = brd_grid_col_of_cell(doc, r, (int32_t)c0);
        if (ins_pos == UINT32_MAX) {
            failed = true;
            break;
        }

        if (v->overwrite && !tx.had_sel) {
            uint32_t ncl = es_clip_clusters(bytes + seg[i].off, seg[i].len);
            uint32_t end_pos = es_clip_advance_clusters(doc, r, ins_pos,
                                                        ncl);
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
            brd_oom_report("malloc", "brd_edit.paste.colrow",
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
    es_txn_end(&tx);

    for (int i = 0; i + 1 < nsteps; i++) steps[i].next = &steps[i + 1];
    const BrdEditInfo *chain = nsteps ? &steps[0] : NULL;
    es_txn_note_delete(&tx);
    es_txn_finish(&tx, chain, fin_row, fin_col, false, now_us, vp);
    brd_ei_arena_free(&arena);
    free(steps);
    return !failed;
}

/* ── paste dispatch (T1.3) ──────────────────────────────────────────── */

static bool es_paste_ex(BrdEditState *st, const uint8_t *bytes, uint32_t n,
                        bool column, bool plain, uint64_t now_us,
                        const BrdEditViewport *vp)
{
    BrdView *v = &st->view;
    BrdDoc *doc = v->doc;
    if (!doc) return false;
    if (plain) column = false;

    /* An empty clip with nothing selected has nothing to paste; a bulk
     * insert of zero bytes would leave a zero-length undo op behind. An
     * empty axis is a no-op too (mac emptyPasteNoop); a rectangle is
     * cleared below as one operation. */
    if (n == 0) {
        if (!v->has_selection) return true;
        if (es_block_is_axis(st)) return true;
    }

    uint32_t nseg = 0;
    EsPasteSeg *seg = NULL;
    if (n > 0) {
        nseg = es_paste_segments(bytes, n, NULL);
        seg = (EsPasteSeg *)malloc((size_t)nseg * sizeof *seg);
        if (!seg) {
            brd_oom_report("malloc", "brd_edit.paste.segments",
                           (size_t)nseg * sizeof *seg, NULL);
            return false;
        }
        es_paste_segments(bytes, n, seg);
    }

    BrdOpSelSnap pre = es_sel_snap_of(st);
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
            brd_oom_report("malloc", "brd_edit.paste.rows",
                           (size_t)nseg * (sizeof *rows + sizeof *lens),
                           NULL);
            free(rows);
            free(lens);
            free(seg);
            return false;
        }
        for (uint32_t i = 0; i < nseg; i++) {
            rows[i] = n ? bytes + seg[i].off : &empty_row;
            lens[i] = n ? seg[i].len : 0;
        }
        bool force_full = plain && n > 0;
        bool ok = es_block_paste_rows(st, rows, lens, (int)nseg, force_full,
                                      now_us, vp);
        free(rows);
        free(lens);
        free(seg);
        return ok;
    }

    if (column && nseg > 0) {
        bool ok = es_paste_column(st, bytes, seg, nseg, pre, now_us, vp);
        free(seg);
        return ok;
    }

    es_drop_block(st);

    int row = v->caret_row, col = v->caret_col;
    BrdEditInfo ei;
    int nr, nc;
    EsTxn tx;
    es_txn_begin(&tx, st, pre, true, true);
    bool del_ok = es_txn_delete(&tx);
    if (!del_ok) {
        es_txn_end(&tx);
        free(seg);
        return false;
    }
    row = v->caret_row;
    col = v->caret_col;
    nr = row;
    nc = col;

    /* The target indent style is fixed before any inserted bytes exist:
     * AUTO that finds no non-empty sample must not guess. */
    bool conv_spaces = false;
    bool conv_style = brd_doc_indent_style(doc, row, &conv_spaces);

    uint32_t pad_first = 0, pad_last = 0;
    BrdGridCluster tabcl;
    bool tab_split = es_caret_cluster_strict(st, row, &tabcl)
                  && tabcl.kind == BRD_CLUSTER_TAB;
    if (tab_split) {
        pad_first = (uint32_t)(v->caret_cell - (int32_t)tabcl.first_cell);
        pad_last  = tabcl.cells - pad_first;
    } else if (!v->has_selection && v->vspace && !es_wrap_on(st)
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
        uint32_t ncl = es_clip_clusters(bytes + seg[0].off, seg[0].len);
        uint32_t end = es_clip_advance_clusters(doc, row, ins_col, ncl);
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
        uint8_t *blob = es_paste_blob_build(seg, nseg, bytes,
                                            doc->paste_eol,
                                            pad_first, pad_last, &blob_len);
        if (blob) {
            inserted = brd_doc_insert_block(doc, row, ins_col, blob,
                                            blob_len, &ei, &nr, &nc);
            if (!inserted) {
                /* the selection/tab delete above may have landed already;
                 * multi-step rollback is out of scope */
                nr = row, nc = (int)ins_col;
            } else if (pad_last) {
                nc -= (int)pad_last;
                if (nc < 0) nc = 0;
            }
            free(blob);
        } else {
            nr = row, nc = (int)ins_col;
        }
    }
    bool clip_ends_with_eol = nseg > 1 && seg[nseg - 1].len == 0;
    es_txn_end(&tx);

    free(seg);
    es_txn_note_delete(&tx);
    BrdEditInfo rins;
    bool have_rins = false;
    if (inserted) {
        uint32_t new_len = 0;
        rins = es_range_insert_bytes(&ei, &new_len)
            ? es_range_ei_len(row, (int)ins_col, nr, nc, true, 0, new_len)
            : es_range_ei(row, (int)ins_col, nr, nc, true);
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
    es_txn_finish(&tx, ins_note, nr, nc, false, now_us, vp);

    /* Second undo record: normalize the leading run of the inserted lines.
     * The first line only counts when the paste itself started at col 0;
     * every following inserted line starts at col 0 by construction. A
     * clip ending with an EOL leaves its last segment empty: the last
     * line keeps the receiver's tail and got no pasted bytes at col 0, so
     * it is not converted (the tab-split padding appended to it is a
     * separate case). */
    if (inserted && conv_style && nseg > 0
        && nseg <= (uint32_t)(INT_MAX - row)) {
        bool tail_is_receiver = clip_ends_with_eol && pad_last == 0;
        int conv_r1 = row + (int)nseg - 1 - (tail_is_receiver ? 1 : 0);
        if (conv_r1 >= doc->line_count) conv_r1 = doc->line_count - 1;
        int conv_r0 = row + (ins_col == 0 ? 0 : 1);
        if (conv_r0 <= conv_r1) {
            BrdOpSelSnap cpre = es_sel_snap_of(st);
            brd_doc_begin_group_pre(doc, &cpre);
            BrdEditInfo cei;
            bool conv_ok = brd_doc_convert_indent(doc, conv_r0, conv_r1,
                                                  conv_spaces, false,
                                                  v->caret_row, v->caret_col,
                                                  &cei);
            brd_doc_end_group(doc);
            if (conv_ok && cei.is_series) {
                /* the insert note measured the pasted rows under the clip's
                 * own byte lengths; conversion moved them, so realign the
                 * local wrap layout before the caret tail */
                es_wrap_note_edit(st, &cei);
                int cr = v->caret_row, cc = v->caret_col;
                BrdView tmp = { 0 };
                tmp.doc = doc;
                brd_view_apply_edit_point(&tmp, &cei, &cr, &cc);
                es_after_edit(st, cr, cc, now_us, vp);
                BrdOpSelSnap cpost = es_sel_snap_of(st);
                brd_doc_group_post_sel(doc, &cpost);
                es_notify_doc_changed(st, &cei);
            }
        }
    }
    return true;
}

bool brd_edit_paste_bytes(BrdEditState *st, const uint8_t *bytes,
                          uint32_t len, bool column, bool plain,
                          uint64_t now_us, const BrdEditViewport *vp)
{
    if (!st->view.doc) return false;
    uint8_t *clean = NULL;
    const uint8_t *src = bytes;
    if (bytes && len) {
        size_t clen = 0;
        clean = brd_sesc_sanitize_external(bytes, len, &clen);
        if (!clean) return false;
        src = clean;
        len = (uint32_t)clen;
    }
    bool ok = es_paste_ex(st, src, len, column, plain, now_us, vp);
    free(clean);
    return ok;
}

bool brd_edit_paste(BrdEditState *st, bool plain, uint64_t now_us,
                    const BrdEditViewport *vp)
{
    if (!st->env.clip_get) return false;
    uint8_t *bytes = NULL;
    uint32_t len = 0;
    bool column = false;
    if (!st->env.clip_get(st->env.ud, &bytes, &len, &column)) return false;
    bool ok = brd_edit_paste_bytes(st, bytes, len, column, plain,
                                   now_us, vp);
    free(bytes);
    return ok;
}

