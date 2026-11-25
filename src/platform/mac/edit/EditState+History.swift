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
        var vp = coreViewportNow()
        return brd_edit_cmd(core, BRD_EDIT_CMD_UNDO, nowUs(), &vp)
    }

    @discardableResult
    func redo() -> Bool {
        var vp = coreViewportNow()
        return brd_edit_cmd(core, BRD_EDIT_CMD_REDO, nowUs(), &vp)
    }

    /* Idle grouping: typing coalesces in the core history until the entry
     * is sealed (Windows arms the same 1.5 s timer on caret moves). */
    func sealUndo() {
        brd_doc_undo_seal(doc)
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

    /* The core owns the snapshot layout: brd_doc_undo decodes the same
     * bytes, so every platform-recorded group stays restorable. */
    func captureSnapshot() -> BrdOpSelSnap {
        var snap = BrdOpSelSnap()
        brd_edit_sel_snap(core, &snap)
        return snap
    }
}
