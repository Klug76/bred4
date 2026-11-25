import Bred4Core
import Foundation

extension EditState {
    func openGroup() {
        guard !wasGroupOpen else { return }
        var pre = captureSnapshot()
        brd_doc_begin_group_pre(doc, &pre)
        wasGroupOpen = true
    }

    /* MARK: - Undo / redo */

    @discardableResult
    func undo() -> Bool {
        guard brd_doc_can_undo(doc) else { return false }
        return stepHistory(redo: false)
    }

    @discardableResult
    func redo() -> Bool {
        guard brd_doc_can_redo(doc) else { return false }
        return stepHistory(redo: true)
    }

    /* Idle grouping: typing coalesces in the core history until the entry
     * is sealed (Windows arms the same 1.5 s timer on caret moves). */
    func sealUndo() {
        brd_doc_undo_seal(doc)
    }

    private func stepHistory(redo: Bool) -> Bool {
        var more = false
        var range = BrdGroupRange()
        var snap = BrdOpSelSnap()
        var lastRow = view.caret_row
        var lastCol = view.caret_col
        var applied = false
        repeat {
            var ei = BrdEditInfo()
            var newRow: Int32 = 0
            var newCol: Int32 = 0
            let ok = redo
                ? brd_doc_redo(doc, &ei, &newRow, &newCol, &more, &range, &snap)
                : brd_doc_undo(doc, &ei, &newRow, &newCol, &more, &range, &snap)
            if !ok { break }
            applied = true
            lastRow = newRow
            lastCol = newCol
            noteHistoryStep(ei)
        } while more
        guard applied else { return false }
        brd_doc_undo_seal(doc)
        if !restoreSelection(snap) {
            blockStarted = false
            brd_view_clear_selection(&core.pointee.view)
            setCaret(row: lastRow, col: UInt32(max(0, lastCol)), updateGoal: true)
        }
        goalOfCaret()
        refreshDirty()
        return true
    }

    /* MARK: - Edit plumbing */

    func openReplaceGroup(isInsert: Bool = true) {
        guard view.has_selection else { return }
        var pre = captureSnapshot()
        brd_doc_begin_group_range(doc, view.sel_row0, view.sel_col0,
                                  view.sel_row1, view.sel_col1,
                                  isInsert, &pre)
        wasGroupOpen = true
    }

    func closeReplaceGroup() {
        guard wasGroupOpen else { return }
        brd_doc_end_group(doc)
        wasGroupOpen = false
    }

    func deleteSelectionRaw(_ ei: inout BrdEditInfo) -> Bool {
        let ok = brd_doc_delete_range(doc, view.sel_row0, view.sel_col0,
                                      view.sel_row1, view.sel_col1, &ei)
        if ok {
            view.caret_row = view.sel_row0
            view.caret_col = view.sel_col0
            view.caret_cell = -1
            view.caret_voff = 0
            brd_view_clear_selection(&core.pointee.view)
            noteEdit(ei)
        }
        return ok
    }

    func noteEdit(_ ei: BrdEditInfo) {
        wrapNoteEdit(ei)
        refreshDirty()
        var step = ei
        withUnsafePointer(to: &step) { onEdit?($0) }
    }

    /* Undo/redo steps reach the same wrap update and sibling fan-out but
     * must not touch the dirty flag until the whole group is applied. */
    private func noteHistoryStep(_ ei: BrdEditInfo) {
        wrapNoteEdit(ei)
        var step = ei
        withUnsafePointer(to: &step) { onEdit?($0) }
    }

    /* Sibling-pane fan-out: map this pane's caret, selection and anchor
     * through an edit made elsewhere, then keep its layout in sync. */
    func applyForeignEdit(_ ei: BrdEditInfo) {
        var step = ei
        brd_view_apply_edit(&core.pointee.view, &step)
        brd_view_apply_edit_point(&core.pointee.view, &step, &anchorRow, &anchorCol)
        if wrapEnabled, let wrap = wrapLayout {
            applyWrapEdit(step, wrap: wrap)
            wrapReconcile(at: step.row, wrap: wrap)
        }
        if view.sel_mode != BRD_SEL_BLOCK { blockStarted = false }
        clampToDocument()
    }

    func clampToDocument() {
        let last = max(0, lineCount - 1)
        let row = min(max(0, view.caret_row), last)
        let maxCol = brd_doc_line_len(doc, row)
        let col = brd_doc_snap_col(doc, row,
                                   min(UInt32(max(0, view.caret_col)), maxCol))
        let keepCell = view.vspace && !wrapEnabled && view.caret_cell >= 0
        view.caret_row = row
        view.caret_col = Int32(col)
        if keepCell {
            let cells = lineCells(row)
            let voff = max(0, view.caret_voff)
            if voff > 0 || view.caret_cell > cells {
                view.caret_cell = cells + voff
                view.caret_voff = voff
            } else {
                view.caret_cell = min(view.caret_cell, max(0, cells - 1))
                view.caret_voff = 0
            }
        } else {
            view.caret_cell = -1
            view.caret_voff = 0
        }
        if view.has_selection && view.sel_mode == BRD_SEL_BLOCK {
            /* A sibling edit keeps the block: cells stay cell-ordered, only
             * the rows are clamped to the document. */
            view.blk_r0 = min(max(0, view.blk_r0), last)
            view.blk_r1 = min(max(0, view.blk_r1), last)
            view.blk_c0 = max(0, view.blk_c0)
            view.blk_c1 = max(0, view.blk_c1)
        } else if view.has_selection {
            let r0 = min(max(0, view.sel_row0), last)
            let r1 = min(max(0, view.sel_row1), last)
            let c0 = brd_doc_snap_col(
                doc, r0,
                min(UInt32(max(0, view.sel_col0)), brd_doc_line_len(doc, r0)))
            let c1 = brd_doc_snap_col(
                doc, r1,
                min(UInt32(max(0, view.sel_col1)), brd_doc_line_len(doc, r1)))
            brd_view_set_stream(&core.pointee.view, r0, Int32(c0), r1, Int32(c1))
        }
    }

    /* MARK: - Selection snapshots (undo/redo) */

    /* Manual little-endian layout inside BrdOpSelSnap.data[52]; the Win32
     * layer keeps its own struct there, the core only copies bytes. */
    private struct Snapshot {
        var hasSelection = false
        var isBlock = false
        var selRow0: Int32 = 0
        var selCol0: Int32 = 0
        var selRow1: Int32 = 0
        var selCol1: Int32 = 0
        var blkR0: Int32 = 0
        var blkC0: Int32 = 0
        var blkR1: Int32 = 0
        var blkC1: Int32 = 0
        var caretRow: Int32 = 0
        var caretCol: Int32 = 0
        var caretCell: Int32 = 0
        var affinity: UInt8 = 0
    }

    func captureSnapshot() -> BrdOpSelSnap {
        var s = Snapshot()
        s.hasSelection = view.has_selection
        s.isBlock = view.has_selection && view.sel_mode == BRD_SEL_BLOCK
        s.selRow0 = view.sel_row0
        s.selCol0 = view.sel_col0
        s.selRow1 = view.sel_row1
        s.selCol1 = view.sel_col1
        s.blkR0 = view.blk_r0
        s.blkC0 = view.blk_c0
        s.blkR1 = view.blk_r1
        s.blkC1 = view.blk_c1
        s.caretRow = view.caret_row
        s.caretCol = view.caret_col
        s.caretCell = view.caret_cell
        s.affinity = view.caret_affinity
        return encodeSnapshot(s)
    }

    private func restoreSelection(_ snap: BrdOpSelSnap) -> Bool {
        let s = decodeSnapshot(snap)
        guard s.hasSelection else { return false }
        let lastRow = max(0, lineCount - 1)
        if s.isBlock {
            if wrapEnabled {
                blockStarted = false
                brd_view_clear_selection(&core.pointee.view)
                let row = min(max(0, s.caretRow), lastRow)
                let col = min(UInt32(max(0, s.caretCol)),
                              brd_doc_line_len(doc, row))
                setCaret(row: row, col: col, updateGoal: true)
                view.caret_affinity = s.affinity
                return true
            }
            let r0 = min(max(0, s.blkR0), lastRow)
            let r1 = min(max(r0, s.blkR1), lastRow)
            let c0 = max(0, s.blkC0)
            let c1 = max(c0, s.blkC1)
            brd_view_set_block(&core.pointee.view, r0, c0, r1, c1)
            blockStarted = true
            let row = min(max(0, s.caretRow), lastRow)
            let col = min(UInt32(max(0, s.caretCol)),
                          brd_doc_line_len(doc, row))
            view.caret_row = row
            view.caret_col = Int32(col)
            view.caret_cell = s.caretCell >= 0 ? s.caretCell : -1
            if view.caret_cell >= 0 {
                let cells = lineCells(row)
                view.caret_voff = view.vspace
                    ? max(0, view.caret_cell - cells) : 0
            } else {
                view.caret_voff = 0
            }
            view.caret_affinity = s.affinity
            blockAnchorRow = row == r0 ? r1 : r0
            blockAnchorCell = view.caret_cell == c0 ? c1 : c0
            return true
        }
        blockStarted = false
        let row0 = min(max(0, s.selRow0), lastRow)
        let row1 = min(max(0, s.selRow1), lastRow)
        let col0 = min(UInt32(max(0, s.selCol0)), brd_doc_line_len(doc, row0))
        let col1 = min(UInt32(max(0, s.selCol1)), brd_doc_line_len(doc, row1))
        brd_view_set_stream(&core.pointee.view, row0, Int32(col0), row1, Int32(col1))

        let caretRow = min(max(0, s.caretRow), lastRow)
        let caretCol = min(UInt32(max(0, s.caretCol)),
                           brd_doc_line_len(doc, caretRow))
        view.caret_row = caretRow
        view.caret_col = Int32(caretCol)
        view.caret_cell = -1
        view.caret_voff = 0
        view.caret_affinity = s.affinity
        if caretRow == view.sel_row0 && Int32(caretCol) == view.sel_col0 {
            anchorRow = view.sel_row1
            anchorCol = view.sel_col1
        } else {
            anchorRow = view.sel_row0
            anchorCol = view.sel_col0
        }
        return true
    }

    private func encodeSnapshot(_ s: Snapshot) -> BrdOpSelSnap {
        var bytes = [UInt8](repeating: 0, count: snapshotBytes)
        bytes[0] = (s.hasSelection ? 1 : 0) | (s.isBlock ? 2 : 0)
        bytes[1] = s.affinity
        let fields: [Int32] = [s.selRow0, s.selCol0, s.selRow1, s.selCol1,
                               s.blkR0, s.blkC0, s.blkR1, s.blkC1,
                               s.caretRow, s.caretCol, s.caretCell]
        for (i, value) in fields.enumerated() {
            let u = UInt32(bitPattern: value)
            let o = 4 + i * 4
            bytes[o] = UInt8(u & 0xFF)
            bytes[o + 1] = UInt8((u >> 8) & 0xFF)
            bytes[o + 2] = UInt8((u >> 16) & 0xFF)
            bytes[o + 3] = UInt8((u >> 24) & 0xFF)
        }
        var snap = BrdOpSelSnap()
        withUnsafeMutableBytes(of: &snap.data) { dst in
            for i in 0..<snapshotBytes { dst[i] = bytes[i] }
        }
        return snap
    }

    private func decodeSnapshot(_ snap: BrdOpSelSnap) -> Snapshot {
        var bytes = [UInt8](repeating: 0, count: snapshotBytes)
        withUnsafeBytes(of: snap.data) { src in
            for i in 0..<snapshotBytes { bytes[i] = src[i] }
        }
        var s = Snapshot()
        s.hasSelection = bytes[0] & 1 != 0
        s.isBlock = bytes[0] & 2 != 0
        s.affinity = bytes[1]
        var fields: [Int32] = []
        for i in 0..<11 {
            let o = 4 + i * 4
            let u = UInt32(bytes[o]) | (UInt32(bytes[o + 1]) << 8)
                  | (UInt32(bytes[o + 2]) << 16) | (UInt32(bytes[o + 3]) << 24)
            fields.append(Int32(bitPattern: u))
        }
        s.selRow0 = fields[0]
        s.selCol0 = fields[1]
        s.selRow1 = fields[2]
        s.selCol1 = fields[3]
        s.blkR0 = fields[4]
        s.blkC0 = fields[5]
        s.blkR1 = fields[6]
        s.blkC1 = fields[7]
        s.caretRow = fields[8]
        s.caretCol = fields[9]
        s.caretCell = fields[10]
        return s
    }
}
