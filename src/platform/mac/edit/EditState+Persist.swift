import Bred4Core
import Foundation

extension EditState {
    private var affinity: BrdWrapAffinity {
        view.caret_affinity == 1 ? BRD_WRAP_AFFINITY_END
                                 : BRD_WRAP_AFFINITY_START
    }

    /* MARK: - Wrap layout */

    /* Toggle soft wrap. The layout keeps its measured rows while wrap is
     * off; re-enabling resets it to estimates, which the viewport measure
     * and the background scan refine. */
    func setWrap(_ on: Bool) {
        guard on != wrapEnabled else { return }
        if on { dropBlock() }
        if on && view.vspace && view.caret_cell >= 0 {
            setCaret(row: view.caret_row,
                     col: UInt32(max(0, view.caret_col)), updateGoal: true)
        }
        if on {
            let logicalTop = Int32(max(0, view.v_scroll))
            if let wrap = wrapLayout {
                _ = brd_wrap_reset(wrap, lineCount)
                brd_wrap_note_version(wrap, doc.pointee.content_version)
                wrapDocId = doc.pointee.doc_id
                wrapScanDone = false
            }
            wrapEnabled = true
            view.wrap = true
            view.wrap_state = wrapLayout
            view.h_scroll = 0
            syncWrap(widthCells: viewportCells, visibleRows: viewportRows)
            /* v_scroll switches units: keep the top logical line. */
            if logicalTop > 0, let wrap = wrapLayout {
                let first = brd_wrap_line_first_row(wrap, logicalTop)
                view.v_scroll = Int32(min(first, UInt64(Int32.max)))
            }
            goalOfCaret()
        } else {
            /* The top visual row maps back to its logical line. */
            if let top = wrapRow(Int(view.v_scroll)) {
                view.v_scroll = top.line
            }
            wrapEnabled = false
            view.wrap = false
            view.wrap_state = nil
            view.caret_affinity = 0
            view.h_scroll = 0
            goalOfCaret()
        }
    }

    /* Bring the layout in line with the document shape and pane width.
     * The width is the pane's text cells floored at the wrap minimum, so
     * a wrapped row always has room for at least one cluster. */
    func syncWrap(widthCells: Int, visibleRows: Int) {
        viewportCells = max(0, widthCells)
        viewportRows = max(0, visibleRows)
        guard wrapEnabled else { return }

        let wrap: OpaquePointer
        if let existing = wrapLayout {
            wrap = existing
        } else if let created = brd_wrap_create() {
            wrapLayout = created
            wrap = created
            _ = brd_wrap_reset(wrap, lineCount)
            brd_wrap_note_version(wrap, doc.pointee.content_version)
            wrapDocId = doc.pointee.doc_id
            wrapScanDone = false
        } else {
            wrapEnabled = false
            view.wrap = false
            view.wrap_state = nil
            return
        }

        let tab = doc.pointee.tab_size
        if brd_wrap_tab_size(wrap) != tab {
            _ = brd_wrap_set_tab_size(wrap, lineCount, tab)
            brd_wrap_note_version(wrap, doc.pointee.content_version)
            wrapScanDone = false
        }

        if wrapDocId != doc.pointee.doc_id
            || brd_wrap_line_count(wrap) != lineCount
            || brd_wrap_content_version(wrap) != doc.pointee.content_version {
            /* A shape change drops every break; pin the top line while the
             * estimates converge instead of jumping to the caret line. */
            let top = view.v_scroll > 0
                ? wrapRow(Int(view.v_scroll)) : nil
            _ = brd_wrap_reset(wrap, lineCount)
            brd_wrap_note_version(wrap, doc.pointee.content_version)
            wrapDocId = doc.pointee.doc_id
            wrapScanDone = false
            if let top = top {
                let first = brd_wrap_line_first_row(wrap, top.line)
                let target = first + UInt64(top.row)
                view.v_scroll = Int32(min(target, UInt64(Int32.max)))
            } else {
                view.v_scroll = 0
            }
        }

        let width = UInt32(max(16, viewportCells))
        if brd_wrap_width(wrap) != width {
            var top = BrdWrapRow()
            let haveTop = view.v_scroll > 0
                && brd_wrap_visual_to_row(wrap, doc, Int64(view.v_scroll), &top)
            if brd_wrap_set_width(wrap, lineCount, width) {
                brd_wrap_note_version(wrap, doc.pointee.content_version)
                wrapScanDone = false
                if haveTop {
                    let row = brd_wrap_row_of_cell(wrap, doc, top.line,
                                                   top.start_cell,
                                                   BRD_WRAP_AFFINITY_START)
                    let first = brd_wrap_line_first_row(wrap, top.line)
                    let target = first + UInt64(row)
                    view.v_scroll = Int32(min(target, UInt64(Int32.max)))
                }
            }
        }

        view.wrap = true
        view.wrap_state = wrap
        measureViewport()
    }

    private func measureViewport() {
        guard wrapEnabled, let wrap = wrapLayout, viewportRows > 0 else { return }
        for k in 0..<viewportRows {
            var wr = BrdWrapRow()
            if !brd_wrap_visual_to_row(wrap, doc,
                                       Int64(view.v_scroll) + Int64(k), &wr) {
                break
            }
        }
    }

    /* One bounded background refinement pass; the view timer calls this
     * while the layout still holds estimates. Mirrors the Win32 budget:
     * 64 lines / 8192 clusters per step, repeated until the wall-clock
     * budget is spent. */
    @discardableResult
    func wrapScanStep(budget: TimeInterval = 0.002) -> Bool {
        guard wrapEnabled, !wrapScanDone, let wrap = wrapLayout else {
            return false
        }
        if wrapDocId != doc.pointee.doc_id
            || brd_wrap_line_count(wrap) != lineCount
            || brd_wrap_content_version(wrap) != doc.pointee.content_version {
            syncWrap(widthCells: viewportCells, visibleRows: viewportRows)
            return true
        }
        let start = ProcessInfo.processInfo.systemUptime
        while true {
            var done = false
            guard brd_wrap_scan_step(wrap, doc, 64, 8192, &done) else { break }
            if done {
                wrapScanDone = true
                break
            }
            if ProcessInfo.processInfo.systemUptime - start >= budget { break }
        }
        measureViewport()
        return true
    }

    private var wrapCaretCell: UInt32 {
        if view.caret_cell >= 0 { return UInt32(max(0, view.caret_cell)) }
        return UInt32(max(0, cellOf(row: view.caret_row, col: view.caret_col)))
    }

    func visualRow(ofRow row: Int32, col: UInt32) -> Int? {
        guard wrapEnabled, let wrap = wrapLayout else { return nil }
        let vr = brd_wrap_cell_to_visual(wrap, doc, row, col,
                                         BRD_WRAP_AFFINITY_START)
        return vr > UInt64(Int.max) ? Int.max : Int(vr)
    }

    func caretVisualRow() -> Int {
        guard wrapEnabled, let wrap = wrapLayout else { return Int(view.caret_row) }
        let vr = brd_wrap_cell_to_visual(wrap, doc, view.caret_row,
                                         wrapCaretCell, affinity)
        return vr > UInt64(Int.max) ? Int.max : Int(vr)
    }

    var wrapScanPending: Bool { wrapEnabled && !wrapScanDone }

    func wrapRow(_ visualRow: Int) -> BrdWrapRow? {
        guard wrapEnabled, let wrap = wrapLayout else { return nil }
        var wr = BrdWrapRow()
        guard brd_wrap_visual_to_row(wrap, doc, Int64(visualRow), &wr) else {
            return nil
        }
        return wr
    }

    /* The top visible content, used to hold the viewport still while the
     * background scan turns estimates of the lines above it into rows. */
    struct WrapTopAnchor {
        var line: Int32
        var row: UInt32
    }

    func captureWrapTopAnchor() -> WrapTopAnchor? {
        guard wrapEnabled, let top = wrapRow(Int(view.v_scroll)) else {
            return nil
        }
        return WrapTopAnchor(line: top.line, row: top.row)
    }

    func applyWrapTopAnchor(_ anchor: WrapTopAnchor) {
        guard wrapEnabled, let wrap = wrapLayout else { return }
        let first = brd_wrap_line_first_row(wrap, anchor.line)
        let target = first + UInt64(anchor.row)
        view.v_scroll = Int32(min(target, UInt64(Int32.max)))
    }

    var vspaceEnabled: Bool { view.vspace }

    func setVspace(_ on: Bool) {
        guard view.vspace != on else { return }
        view.vspace = on
        if !on && view.caret_cell >= 0
            && view.sel_mode != BRD_SEL_BLOCK {
            setCaret(row: view.caret_row,
                     col: UInt32(max(0, view.caret_col)), updateGoal: true)
        }
    }

    /* MARK: - View persistence */

    /* The MRU/recovery block: caret, an optional cell projection and the
     * scroll offsets. With wrap v_scroll is a visual row, exactly as the
     * layout and the renderer define it. */
    func capturePersist() -> BrdViewPersist {
        var p = BrdViewPersist()
        brd_view_persist_init(&p)
        p.flags = Self.viewHasCaret | Self.viewHasScroll
        p.caret_row = view.caret_row
        p.caret_col = view.caret_col
        p.caret_cell = caretCell()
        if p.caret_cell >= 0 { p.flags |= Self.viewHasCell }
        p.caret_affinity = view.caret_affinity
        p.h_scroll = view.h_scroll
        p.v_scroll = view.v_scroll
        return p
    }

    /* Restore a saved view after the wrap layout has the pane's width
     * (the caller syncs it first); clamp is the document truth. */
    func restorePersist(_ source: BrdViewPersist) {
        var p = source
        guard brd_view_persist_valid(&p) else { return }
        let last = max(0, lineCount - 1)
        let row = min(max(0, p.caret_row), last)
        let col = min(UInt32(max(0, p.caret_col)), brd_doc_line_len(doc, row))
        view.caret_row = row
        view.caret_col = Int32(col)
        view.caret_cell = -1
        view.caret_voff = 0
        view.caret_affinity = p.caret_affinity == 1 ? 1 : 0
        view.h_scroll = max(0, p.h_scroll)
        view.v_scroll = max(0, p.v_scroll)
        anchorRow = row
        anchorCol = Int32(col)
        if view.vspace && !wrapEnabled
            && (p.flags & Self.viewHasCell) != 0 && p.caret_cell >= 0 {
            setCaretCell(row: row, cell: p.caret_cell, byteCol: Int32(col),
                         updateGoal: false)
        } else {
            clampToDocument()
        }
        goalOfCaret()
    }

    private static let viewHasCaret: UInt32 = 0x1
    private static let viewHasCell: UInt32 = 0x4
    private static let viewHasScroll: UInt32 = 0x8

    /* Port of win_edit_view.c wrap_note_edit: apply one edit record to
     * this pane's breaks, reconcile the line count with the document,
     * then publish the new content version. */
    func wrapNoteEdit(_ ei: BrdEditInfo) {
        guard wrapEnabled, let wrap = wrapLayout else { return }
        applyWrapEdit(ei, wrap: wrap)
        wrapReconcile(at: ei.row, wrap: wrap)
    }

    func wrapReconcile(at row: Int32, wrap: OpaquePointer) {
        let diff = Int(lineCount) - Int(brd_wrap_line_count(wrap))
        var at = Int(row) + 1
        let count = Int(brd_wrap_line_count(wrap))
        if at >= count { at = count - 1 }
        if at < 0 { at = 0 }
        if diff > 0 {
            _ = brd_wrap_lines_inserted(wrap, Int32(at), Int32(diff))
        } else if diff < 0 {
            _ = brd_wrap_lines_removed(wrap, Int32(at), Int32(-diff))
        }
        brd_wrap_note_version(wrap, doc.pointee.content_version)
        wrapDocId = doc.pointee.doc_id
        wrapScanDone = false
    }

    func applyWrapEdit(_ ei: BrdEditInfo, wrap: OpaquePointer) {
        if ei.is_block {
            /* Multi-line replace: line counts change per run; a clean
             * layout re-measures lazily. */
            _ = brd_wrap_reset(wrap, lineCount)
            return
        }
        if ei.is_series {
            for i in 0..<Int(ei.series_count) {
                let row = Int32(bitPattern: seriesField(ei, span: i, field: 0))
                if row >= 0 && row < lineCount {
                    brd_wrap_line_invalidate(wrap, row)
                }
            }
            return
        }
        if ei.is_line_prefix {
            var r1 = ei.row + (ei.delta_rows > 0 ? ei.delta_rows : 0)
            if r1 >= lineCount { r1 = lineCount - 1 }
            var row = max(0, ei.row)
            while row <= r1 {
                brd_wrap_line_invalidate(wrap, row)
                row += 1
            }
            return
        }
        if ei.is_range {
            if ei.delta_rows > 0 {
                _ = brd_wrap_lines_inserted(wrap, ei.row + 1, ei.delta_rows)
                var r1 = ei.row + ei.delta_rows
                if r1 >= lineCount { r1 = lineCount - 1 }
                var row = max(0, ei.row)
                while row <= r1 {
                    brd_wrap_line_invalidate(wrap, row)
                    row += 1
                }
            } else if ei.delta_rows < 0 {
                _ = brd_wrap_lines_removed(wrap, ei.row + 1, -ei.delta_rows)
                brd_wrap_line_invalidate(wrap, ei.row)
            } else if ei.range_len_known
                        && brd_wrap_line_exact(wrap, ei.row) {
                let editByte = UInt32(max(0, ei.col))
                let editCell = UInt32(max(0, cellOf(row: ei.row,
                                                    col: Int32(editByte))))
                brd_wrap_line_edited(wrap, doc, ei.row, editCell, editByte,
                                     ei.range_old_len, ei.range_new_len)
            } else {
                brd_wrap_line_invalidate(wrap, ei.row)
            }
            return
        }
        if ei.delta_rows > 0 {
            _ = brd_wrap_line_split(wrap, doc, ei.row, UInt32(max(0, ei.col)))
            return
        }
        if ei.delta_rows < 0 {
            _ = brd_wrap_line_merge(wrap, doc, ei.row, UInt32(max(0, ei.col)))
            return
        }

        var oldLen: UInt32 = 0
        var newLen: UInt32 = 0
        if ei.range_len_known {
            oldLen = ei.range_old_len
            newLen = ei.range_new_len
        } else if ei.delta_cols > 0 {
            newLen = UInt32(ei.delta_cols)
        } else if ei.delta_cols < 0 {
            oldLen = UInt32(-ei.delta_cols)
        } else {
            brd_wrap_line_invalidate(wrap, ei.row)
            return
        }
        if !brd_wrap_line_exact(wrap, ei.row) { return }
        let editByte = UInt32(max(0, ei.col))
        let editCell = UInt32(max(0, cellOf(row: ei.row, col: Int32(editByte))))
        brd_wrap_line_edited(wrap, doc, ei.row, editCell, editByte,
                             oldLen, newLen)
    }

    /* Five u32 fields per replace-all span, little-endian. */
    private func seriesField(_ ei: BrdEditInfo, span: Int, field: Int) -> UInt32 {
        guard let p = ei.series else { return 0 }
        let off = span * 20 + field * 4
        return UInt32(p[off]) | (UInt32(p[off + 1]) << 8)
             | (UInt32(p[off + 2]) << 16) | (UInt32(p[off + 3]) << 24)
    }
}
