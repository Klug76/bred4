import Bred4Core
import Foundation

extension EditState {
    /* Place the caret from a point in scroll space: a logical row without
     * wrap, a visual row with it. `cell` is the screen cell; the view has
     * already added h_scroll to it. Kept for the mouse hit-test until the
     * click slice moves it behind BrdEditHit. */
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

    /* MARK: - Movement */

    private func coreMove(_ cmd: Move) -> BrdEditMove {
        switch cmd {
        case .left: return BRD_EDIT_MOVE_CHAR_LEFT
        case .right: return BRD_EDIT_MOVE_CHAR_RIGHT
        case .wordLeft: return BRD_EDIT_MOVE_WORD_LEFT
        case .wordRight: return BRD_EDIT_MOVE_WORD_RIGHT
        case .lineUp: return BRD_EDIT_MOVE_LINE_UP
        case .lineDown: return BRD_EDIT_MOVE_LINE_DOWN
        case .pageUp: return BRD_EDIT_MOVE_PAGE_UP
        case .pageDown: return BRD_EDIT_MOVE_PAGE_DOWN
        case .lineStart: return BRD_EDIT_MOVE_LINE_START
        case .lineEnd: return BRD_EDIT_MOVE_LINE_END
        case .documentStart: return BRD_EDIT_MOVE_DOC_START
        case .documentEnd: return BRD_EDIT_MOVE_DOC_END
        }
    }

    @discardableResult
    func move(_ cmd: Move, extend: Bool, visibleRows: Int,
              visibleCells: Int = 0) -> Bool {
        syncWrap(widthCells: visibleCells, visibleRows: visibleRows)
        if blockStarted || view.sel_mode == BRD_SEL_BLOCK { dropBlock() }
        var vp = coreViewport(rows: visibleRows, cells: visibleCells)
        return brd_edit_move(core, coreMove(cmd), extend, nowUs(), &vp)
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
        var vp = coreViewport(rows: max(1, viewportRows),
                              cells: max(1, viewportCells))
        return brd_edit_move(core, BRD_EDIT_MOVE_SELECT_ALL, false,
                             nowUs(), &vp)
    }
}
