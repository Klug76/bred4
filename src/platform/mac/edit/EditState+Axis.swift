import Bred4Core
import Foundation

extension EditState {
    /* MARK: - Zero-width axis */

    var isBlockAxis: Bool { blockIsAxis() }
    var hasBlockSelection: Bool { blockActive }

    func axisRowInsertSpan(row: Int32, cell: Int32,
                                   payload: [UInt8]) -> BlockSpan? {
        let known = lineCellsBounded(row)
        let lineLen = brd_doc_line_len(doc, row)
        if let cells = known, cell >= cells {
            var nb = blockSpaces(cell - cells)
            nb.append(contentsOf: payload)
            return BlockSpan(row: row, col: lineLen, oldLen: 0, newBytes: nb)
        }

        var cl = BrdGridCluster()
        if brd_grid_cluster_at_cell(doc, row, cell, &cl) {
            let first = Int32(cl.first_cell)
            let end = first + Int32(cl.cells)
            if cl.kind == UInt8(BRD_CLUSTER_TAB) && cell > first && cell < end {
                var nb = blockSpaces(cell - first)
                nb.append(contentsOf: payload)
                nb.append(contentsOf: blockSpaces(end - cell))
                return BlockSpan(row: row, col: cl.byte_off,
                                 oldLen: cl.byte_len, newBytes: nb)
            }
            let col: UInt32
            if cell <= first {
                col = cl.byte_off
            } else if cell >= end {
                col = cl.byte_off + cl.byte_len
            } else {
                col = 2 * (cell - first) < Int32(cl.cells)
                    ? cl.byte_off : cl.byte_off + cl.byte_len
            }
            return BlockSpan(row: row, col: col, oldLen: 0,
                             newBytes: payload)
        }
        return BlockSpan(row: row, col: blockColOfCell(row: row, cell: cell),
                         oldLen: 0, newBytes: payload)
    }

    func axisApply(_ spans: [BlockSpan], ends: [Int32]) -> Bool {
        guard !spans.isEmpty else { return false }
        let r0 = view.blk_r0
        let r1 = view.blk_r1
        let activeRow = min(max(view.caret_row, r0), r1)
        let active = Int(activeRow - r0)
        let activeEnd = ends[active]
        let same = ends.allSatisfy { $0 == activeEnd }

        openGroup()
        guard applySpansRaw(spans) else {
            closeReplaceGroup()
            return false
        }
        brd_view_clear_selection(&core.pointee.view)
        if same {
            brd_view_set_block(&core.pointee.view, r0, activeEnd, r1, activeEnd)
            blockStarted = true
            blockAnchorCell = activeEnd
            _ = setCaretCell(row: activeRow, cell: activeEnd,
                             byteCol: Int32(blockColOfCell(row: activeRow,
                                                           cell: activeEnd)),
                             updateGoal: true, forceCell: true)
        } else {
            blockStarted = false
            setCaret(row: activeRow,
                     col: blockColOfCell(row: activeRow, cell: activeEnd),
                     updateGoal: true)
        }
        closeReplaceGroup()
        var post = captureSnapshot()
        brd_doc_group_post_sel(doc, &post)
        return true
    }

    func axisInsert(_ payload: [UInt8]) -> Bool {
        guard blockIsAxis() else { return false }
        let cell = view.blk_c0
        let end = cell + blockPayloadCells(payload)
        var spans: [BlockSpan] = []
        var ends: [Int32] = []
        var row = view.blk_r0
        while row <= view.blk_r1 {
            guard let span = axisRowInsertSpan(row: row, cell: cell,
                                               payload: payload) else {
                return false
            }
            spans.append(span)
            ends.append(end)
            row += 1
        }
        return axisApply(spans, ends: ends)
    }

    func axisEnter() -> Bool {
        guard blockIsAxis() else { return false }
        let r0 = view.blk_r0
        let r1 = view.blk_r1
        let cell = view.blk_c0
        let activeRow = min(max(view.caret_row, r0), r1)
        openGroup()
        var ok = true
        var row = r1
        while row >= r0 {
            guard let col = columnInsertPos(row: row, cell: cell) else {
                ok = false
                break
            }
            var ei = BrdEditInfo()
            var newRow = row
            var newCol = Int32(col)
            if !brd_doc_enter(doc, row, Int32(col), &ei, &newRow, &newCol) {
                ok = false
                break
            }
            noteEdit(ei)
            if row == 0 { break }
            row -= 1
        }
        if ok {
            brd_view_clear_selection(&core.pointee.view)
            blockStarted = false
            let finalRow = activeRow + (activeRow - r0 + 1)
            setCaret(row: finalRow, col: 0, updateGoal: true)
        }
        closeReplaceGroup()
        if ok {
            var post = captureSnapshot()
            brd_doc_group_post_sel(doc, &post)
        }
        return ok
    }

    /* End/Home collapse any BLOCK into a zero-width axis on the active
     * row's line, keeping the row set (Windows E6). */
    @discardableResult
    func blockEnd() -> Bool {
        guard blockActive else { return false }
        let row = view.caret_row
        let cell = lineCells(row)
        brd_view_clear_selection(&core.pointee.view)
        brd_view_set_block(&core.pointee.view, view.blk_r0, cell, view.blk_r1, cell)
        blockStarted = true
        blockAnchorCell = cell
        _ = setCaretCell(row: row, cell: cell,
                         byteCol: Int32(brd_doc_line_len(doc, row)),
                         updateGoal: true, forceCell: true)
        return true
    }

    @discardableResult
    func blockHome() -> Bool {
        guard blockActive else { return false }
        let row = view.caret_row
        brd_view_clear_selection(&core.pointee.view)
        brd_view_set_block(&core.pointee.view, view.blk_r0, 0, view.blk_r1, 0)
        blockStarted = true
        blockAnchorCell = 0
        _ = setCaretCell(row: row, cell: 0, byteCol: 0,
                         updateGoal: true, forceCell: true)
        return true
    }

    @discardableResult
    func axisEnd() -> Bool { blockEnd() }

    @discardableResult
    func axisHome() -> Bool { blockHome() }

    private func axisRowCellSpan(row: Int32, cell: Int32,
                                 backspace: Bool) -> BlockSpan? {
        guard cell >= 0 else { return nil }
        if let cells = lineCellsBounded(row), cell >= cells {
            return nil
        }
        var cl = BrdGridCluster()
        guard brd_grid_cluster_at_cell(doc, row, cell, &cl) else {
            return nil
        }
        let first = Int32(cl.first_cell)
        let end = first + Int32(cl.cells)
        if cl.kind == UInt8(BRD_CLUSTER_TAB) {
            let left = max(0, cell - first)
            let right = max(0, end - cell - 1)
            var nb = blockSpaces(left)
            nb.append(contentsOf: blockSpaces(right))
            return BlockSpan(row: row, col: cl.byte_off,
                             oldLen: cl.byte_len, newBytes: nb)
        }
        return BlockSpan(row: row, col: cl.byte_off, oldLen: cl.byte_len,
                         newBytes: [])
    }

    private func axisBackspaceJoin() -> Bool {
        let r0 = view.blk_r0
        let r1 = view.blk_r1
        var mrow = view.caret_row
        var mcol = view.caret_col
        openGroup()
        var row = r1
        while row >= r0 {
            if row > 0 {
                var ei = BrdEditInfo()
                var newRow = row
                var newCol: Int32 = 0
                if brd_doc_backspace(doc, row, 0, 1, &ei,
                                     &newRow, &newCol) {
                    noteEdit(ei)
                    brd_view_apply_edit_point(&core.pointee.view, &ei, &mrow, &mcol)
                }
            }
            if row == 0 { break }
            row -= 1
        }
        brd_view_clear_selection(&core.pointee.view)
        blockStarted = false
        setCaret(row: max(0, mrow), col: UInt32(max(0, mcol)),
                 updateGoal: true)
        closeReplaceGroup()
        var post = captureSnapshot()
        brd_doc_group_post_sel(doc, &post)
        return true
    }

    private func applyBlockSpanRaw(_ span: BlockSpan) -> BrdEditInfo? {
        var ei = BrdEditInfo()
        var ok = false
        span.newBytes.withUnsafeBufferPointer { np in
            var s = BrdReplaceSpan(row: span.row, col: span.col,
                                   old_len: span.oldLen,
                                   new_bytes: span.newBytes.isEmpty
                                       ? nil : np.baseAddress,
                                   new_len: UInt32(span.newBytes.count))
            withUnsafePointer(to: &s) {
                ok = brd_doc_replace_spans(doc, $0, 1,
                                           view.caret_row, view.caret_col,
                                           &ei)
            }
        }
        return ok ? ei : nil
    }

    private func axisDeleteJoin() -> Bool {
        let r0 = view.blk_r0
        let r1 = view.blk_r1
        let cell = view.blk_c0
        var mrow = view.caret_row
        var mcol = view.caret_col
        openGroup()
        var row = r1
        while row >= r0 {
            let cells = lineCells(row)
            if cell < cells {
                if let span = axisRowCellSpan(row: row, cell: cell,
                                              backspace: false),
                   var ei = applyBlockSpanRaw(span) {
                    noteEdit(ei)
                    brd_view_apply_edit_point(&core.pointee.view, &ei, &mrow, &mcol)
                }
            } else if row < lineCount - 1 {
                let len = Int32(brd_doc_line_len(doc, row))
                var ei = BrdEditInfo()
                if brd_doc_delete_fwd(doc, row, len, 1, &ei) {
                    noteEdit(ei)
                    brd_view_apply_edit_point(&core.pointee.view, &ei, &mrow, &mcol)
                }
            }
            if row == 0 { break }
            row -= 1
        }
        brd_view_clear_selection(&core.pointee.view)
        blockStarted = false
        setCaret(row: max(0, mrow), col: UInt32(max(0, mcol)),
                 updateGoal: true)
        closeReplaceGroup()
        var post = captureSnapshot()
        brd_doc_group_post_sel(doc, &post)
        return true
    }

    func axisBackspace() -> Bool {
        guard blockIsAxis() else { return false }
        let cell = view.blk_c0
        if cell <= 0 { return axisBackspaceJoin() }
        let target = cell - 1
        var spans: [BlockSpan] = []
        var row = view.blk_r0
        while row <= view.blk_r1 {
            if let span = axisRowCellSpan(row: row, cell: target,
                                          backspace: true) {
                spans.append(span)
            }
            row += 1
        }
        let activeRow = view.caret_row
        openGroup()
        if !applySpansRaw(spans) {
            closeReplaceGroup()
            return false
        }
        brd_view_clear_selection(&core.pointee.view)
        brd_view_set_block(&core.pointee.view, view.blk_r0, target,
                           view.blk_r1, target)
        blockStarted = true
        blockAnchorRow = view.blk_r0
        blockAnchorCell = target
        _ = setCaretCell(row: activeRow, cell: target,
                         byteCol: Int32(blockColOfCell(row: activeRow,
                                                       cell: target)),
                         updateGoal: true, forceCell: true)
        closeReplaceGroup()
        var post = captureSnapshot()
        brd_doc_group_post_sel(doc, &post)
        return true
    }

    func axisDelete() -> Bool {
        guard blockIsAxis() else { return false }
        let cell = view.blk_c0
        var structural = false
        var probe = view.blk_r0
        while probe <= view.blk_r1 {
            if cell >= lineCells(probe) { structural = true; break }
            probe += 1
        }
        if structural { return axisDeleteJoin() }
        var spans: [BlockSpan] = []
        var row = view.blk_r0
        while row <= view.blk_r1 {
            if let span = axisRowCellSpan(row: row, cell: cell,
                                          backspace: false) {
                spans.append(span)
            }
            row += 1
        }
        let activeRow = view.caret_row
        openGroup()
        if !applySpansRaw(spans) {
            closeReplaceGroup()
            return false
        }
        brd_view_clear_selection(&core.pointee.view)
        brd_view_set_block(&core.pointee.view, view.blk_r0, cell, view.blk_r1, cell)
        blockStarted = true
        blockAnchorCell = cell
        _ = setCaretCell(row: activeRow, cell: cell,
                         byteCol: Int32(blockColOfCell(row: activeRow,
                                                       cell: cell)),
                         updateGoal: true, forceCell: true)
        closeReplaceGroup()
        var post = captureSnapshot()
        brd_doc_group_post_sel(doc, &post)
        return true
    }
}
