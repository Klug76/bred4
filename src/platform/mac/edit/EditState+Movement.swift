import Bred4Core
import Foundation

extension EditState {
    /* A wrap break is one arrow position seen from two sides: the end of
     * the upper row and the start of the lower one. A step onto the break
     * lands on the side it came from; the next step of the same direction
     * crosses to the other side without moving the logical position. */
    private func wrapStepHoriz(row: inout Int32, col: inout UInt32,
                               dir: Int32) {
        guard let wr = wrapRow(caretVisualRow()) else {
            col = brd_doc_col_step(doc, row, col, dir)
            view.caret_affinity = 0
            return
        }
        let endAffinity = view.caret_affinity == 1
        if dir > 0 && endAffinity && wr.end_byte > wr.start_byte
            && col == wr.end_byte {
            view.caret_affinity = 0
            return
        }
        if dir < 0 && !endAffinity && wr.start_cell > 0
            && col == wr.start_byte {
            view.caret_affinity = 1
            return
        }
        col = brd_doc_col_step(doc, row, col, dir)
        if dir > 0 && wr.end_byte > wr.start_byte && col == wr.end_byte {
            view.caret_affinity = 1
        } else {
            view.caret_affinity = 0
        }
    }

    /* Move to visual row `target`: the goal is a screen column inside the
     * row, so the caret keeps its offset across continuation rows and
     * clamps to the row ends; the affinity follows the clamp. */
    private func wrapMoveToVisual(_ target: Int) -> (Int32, UInt32, Bool) {
        let total = totalRows
        guard total > 0, let wrap = wrapLayout else {
            return (view.caret_row, UInt32(max(0, view.caret_col)), false)
        }
        var v = target
        var boundJump = false
        if v < 0 { v = 0; boundJump = true }
        if v >= total { v = total - 1; boundJump = true }
        var wr = BrdWrapRow()
        guard brd_wrap_visual_to_row(wrap, doc, Int64(v), &wr) else {
            return (view.caret_row, UInt32(max(0, view.caret_col)), boundJump)
        }
        var cell = Int64(wr.start_cell) + Int64(goalCell)
        if cell < Int64(wr.start_cell) { cell = Int64(wr.start_cell) }
        if cell > Int64(wr.end_cell) { cell = Int64(wr.end_cell) }
        guard let col = colOfCellWrapped(row: wr.line, cell: UInt32(cell)) else {
            return (view.caret_row, UInt32(max(0, view.caret_col)), boundJump)
        }
        view.caret_affinity = (cell == Int64(wr.end_cell)
                               && wr.end_cell > wr.start_cell) ? 1 : 0
        return (wr.line, col, boundJump)
    }

    /* Place the caret from a point in scroll space: a logical row without
     * wrap, a visual row with it. `cell` is the screen cell; the view has
     * already added h_scroll to it. */
    @discardableResult
    private func placeCaret(scrollRow: Int32, cell: Int32,
                            updateGoal: Bool) -> Bool {
        if wrapEnabled {
            let total = totalRows
            let vr = min(max(0, Int(scrollRow)), max(0, total - 1))
            guard let wr = wrapRow(vr) else { return false }
            let start = Int(wr.start_cell)
            let absCell = min(max(start, start + max(0, Int(cell))),
                              Int(wr.end_cell))
            guard let col = colOfCellWrapped(row: wr.line,
                                             cell: UInt32(absCell)) else {
                return false
            }
            view.caret_affinity = (absCell >= Int(wr.end_cell)
                                   && wr.end_cell > wr.start_cell) ? 1 : 0
            return setCaret(row: wr.line, col: col, updateGoal: updateGoal)
        }
        let target = min(max(0, scrollRow), max(0, lineCount - 1))
        if view.vspace {
            let c = max(0, cell)
            if let cells = lineCellsBounded(target), c >= cells {
                return setCaretCell(row: target, cell: c,
                                    byteCol: Int32(brd_doc_line_len(doc, target)),
                                    updateGoal: updateGoal)
            }
            guard let col = colOfCell(row: target, cell: c) else { return false }
            return setCaretCell(row: target, cell: c,
                                byteCol: Int32(min(col, UInt32(Int32.max))),
                                updateGoal: updateGoal)
        }
        guard let col = colOfCell(row: target, cell: cell) else { return false }
        return setCaret(row: target, col: col, updateGoal: updateGoal)
    }

    private func collapseSelection(toStart: Bool) {
        guard view.has_selection, view.sel_mode == BRD_SEL_STREAM else { return }
        let row = toStart ? view.sel_row0 : view.sel_row1
        let col = toStart ? view.sel_col0 : view.sel_col1
        brd_view_clear_selection(&core.pointee.view)
        view.caret_affinity = 0
        setCaret(row: row, col: UInt32(max(0, col)), updateGoal: true)
    }

    /* MARK: - Movement */

    @discardableResult
    func move(_ cmd: Move, extend: Bool, visibleRows: Int,
              visibleCells: Int = 0) -> Bool {
        syncWrap(widthCells: visibleCells, visibleRows: visibleRows)
        if blockStarted || view.sel_mode == BRD_SEL_BLOCK { dropBlock() }
        if !extend && view.has_selection {
            let toStart: Bool
            switch cmd {
            case .left, .wordLeft, .lineUp, .pageUp, .lineStart, .documentStart:
                toStart = true
            default:
                toStart = false
            }
            collapseSelection(toStart: toStart)
            if cmd == .left || cmd == .right { return true }
        }
        if extend && !view.has_selection {
            anchorRow = view.caret_row
            anchorCol = view.caret_col
        }

        let lastRow = max(0, lineCount - 1)
        let cellMode = view.vspace && !wrapEnabled
        var row = view.caret_row
        var col = UInt32(max(0, view.caret_col))
        var vertical = false
        var targetCell: Int32? = nil

        switch cmd {
        case .left:
            if wrapEnabled && col > 0 {
                wrapStepHoriz(row: &row, col: &col, dir: -1)
            } else if cellMode {
                let current = view.caret_cell >= 0
                    ? view.caret_cell : cellOf(row: row, col: Int32(col))
                if current > 0 {
                    targetCell = current - 1
                    view.caret_affinity = 0
                } else if row > 0 {
                    row -= 1
                    col = brd_doc_line_len(doc, row)
                    view.caret_affinity = 0
                }
            } else if col > 0 {
                col = brd_doc_col_step(doc, row, col, -1)
            } else if row > 0 {
                row -= 1
                col = brd_doc_line_len(doc, row)
                view.caret_affinity = 0
            }
        case .right:
            if wrapEnabled && col < brd_doc_line_len(doc, row) {
                wrapStepHoriz(row: &row, col: &col, dir: +1)
            } else if cellMode {
                let current = view.caret_cell >= 0
                    ? view.caret_cell : cellOf(row: row, col: Int32(col))
                targetCell = current + 1
                view.caret_affinity = 0
            } else if col < brd_doc_line_len(doc, row) {
                col = brd_doc_col_step(doc, row, col, +1)
            } else if row < lastRow {
                row += 1
                col = 0
                view.caret_affinity = 0
            }
        case .wordLeft:
            view.caret_affinity = 0
            if cellMode && caretIsVirtual {
                setCaret(row: row, col: brd_doc_line_len(doc, row),
                         updateGoal: false)
            }
            (row, col) = wordStep(dir: -1)
        case .wordRight:
            view.caret_affinity = 0
            if cellMode && caretIsVirtual {
                setCaret(row: row, col: brd_doc_line_len(doc, row),
                         updateGoal: false)
            }
            (row, col) = wordStep(dir: +1)
        case .lineUp, .lineDown:
            vertical = true
            if wrapEnabled {
                let (r, c, _) = wrapMoveToVisual(
                    caretVisualRow() + (cmd == .lineUp ? -1 : 1))
                row = r
                col = c
            } else {
                let target = row + (cmd == .lineUp ? -1 : 1)
                if target < 0 || target > lastRow {
                    targetCell = goalCell
                } else {
                    row = target
                    if cellMode {
                        targetCell = goalCell
                    } else if let mapped = colOfCell(row: row, cell: goalCell) {
                        col = mapped
                    }
                }
            }
        case .pageUp, .pageDown:
            vertical = true
            if wrapEnabled {
                let (r, c, _) = wrapMoveToVisual(
                    caretVisualRow() + (cmd == .pageUp ? -visibleRows : visibleRows))
                row = r
                col = c
            } else {
                let delta = Int32(cmd == .pageUp ? -visibleRows : visibleRows)
                row = min(max(0, row + delta), lastRow)
                if cellMode {
                    targetCell = goalCell
                } else if let mapped = colOfCell(row: row, cell: goalCell) {
                    col = mapped
                }
            }
        case .lineStart:
            if wrapEnabled, let wr = wrapRow(caretVisualRow()) {
                view.caret_affinity = 0
                row = wr.line
                col = wr.start_byte
            } else {
                col = 0
            }
        case .lineEnd:
            if wrapEnabled, let wr = wrapRow(caretVisualRow()) {
                view.caret_affinity = wr.end_cell > wr.start_cell ? 1 : 0
                row = wr.line
                col = wr.end_byte
            } else {
                col = brd_doc_line_len(doc, row)
            }
        case .documentStart:
            view.caret_affinity = 0
            row = 0
            col = 0
        case .documentEnd:
            view.caret_affinity = 0
            row = lastRow
            col = brd_doc_line_len(doc, row)
        }

        if let tc = targetCell {
            if let byte = colOfCell(row: row, cell: tc) {
                setCaretCell(row: row, cell: tc,
                             byteCol: Int32(min(byte, UInt32(Int32.max))),
                             updateGoal: !vertical)
            } else {
                setCaretCell(row: row, cell: tc, byteCol: -1,
                             updateGoal: !vertical)
            }
        } else {
            setCaret(row: row, col: col, updateGoal: !vertical)
        }
        if extend {
            brd_view_set_stream(&core.pointee.view, anchorRow, anchorCol,
                                view.caret_row, view.caret_col)
        } else {
            brd_view_clear_selection(&core.pointee.view)
        }
        return true
    }

    private func wordStep(dir: Int32) -> (Int32, UInt32) {
        var row = view.caret_row
        var col = UInt32(max(0, view.caret_col))
        let len = brd_doc_line_len(doc, row)
        if dir < 0 {
            if col == 0 {
                if row > 0 {
                    row -= 1
                    col = brd_doc_line_len(doc, row)
                }
            } else {
                let bytes = brd_doc_line_bytes(doc, row)
                col = brd_word_prev(bytes.ptr, bytes.len, col)
            }
        } else if col >= len {
            if row < lineCount - 1 {
                row += 1
                col = 0
            }
        } else {
            let bytes = brd_doc_line_bytes(doc, row)
            col = brd_word_next(bytes.ptr, bytes.len, col)
        }
        return (row, col)
    }

    /* MARK: - Mouse */

    @discardableResult
    func click(row: Int32, cell: Int32) -> Bool {
        if blockStarted || view.sel_mode == BRD_SEL_BLOCK { dropBlock() }
        placeCaret(scrollRow: row, cell: cell, updateGoal: true)
        brd_view_clear_selection(&core.pointee.view)
        anchorRow = view.caret_row
        anchorCol = view.caret_col
        return true
    }

    @discardableResult
    func shiftClick(row: Int32, cell: Int32) -> Bool {
        if view.sel_mode == BRD_SEL_BLOCK {
            return extendBlock(row: row, cell: cell)
        }
        if !view.has_selection {
            anchorRow = view.caret_row
            anchorCol = view.caret_col
        }
        return extendSelection(toRow: row, cell: cell)
    }

    @discardableResult
    func dragTo(row: Int32, cell: Int32) -> Bool {
        if view.sel_mode == BRD_SEL_BLOCK {
            return extendBlock(row: row, cell: cell)
        }
        return extendSelection(toRow: row, cell: cell)
    }

    @discardableResult
    private func extendSelection(toRow row: Int32, cell: Int32) -> Bool {
        placeCaret(scrollRow: row, cell: cell, updateGoal: true)
        brd_view_set_stream(&core.pointee.view, anchorRow, anchorCol,
                            view.caret_row, view.caret_col)
        return true
    }

    @discardableResult
    func selectAll() -> Bool {
        blockStarted = false
        let last = max(0, lineCount - 1)
        let len = Int32(brd_doc_line_len(doc, last))
        anchorRow = 0
        anchorCol = 0
        view.caret_row = last
        view.caret_col = len
        view.caret_cell = -1
        view.caret_voff = 0
        view.caret_affinity = 0
        brd_view_set_stream(&core.pointee.view, 0, 0, last, len)
        goalOfCaret()
        return true
    }
}
