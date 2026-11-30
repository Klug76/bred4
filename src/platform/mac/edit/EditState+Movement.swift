import Bred4Core
import Foundation

extension EditState {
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
        if view.sel_mode == BRD_SEL_BLOCK { dropBlock() }
        var vp = coreViewport(rows: visibleRows, cells: visibleCells)
        return brd_edit_move(core, coreMove(cmd), extend, nowUs(), &vp)
    }

    /* MARK: - Mouse */

    /* Resolve a scroll-space point (a visual row under wrap) to the core
     * hit: logical row and byte column are authoritative, `cell` is set
     * only without wrap, and `affinity` carries the wrapped-row edge. */
    func hitTest(scrollRow: Int32, cell: Int32) -> BrdEditHit? {
        var hit = BrdEditHit()
        hit.cell = -1
        hit.affinity = UInt8(BRD_WRAP_AFFINITY_START.rawValue)
        if wrapEnabled {
            let total = totalRows
            let vr = min(max(0, Int(scrollRow)), max(0, total - 1))
            guard let wr = wrapRow(vr) else { return nil }
            let start = Int(wr.start_cell)
            let absCell = min(max(start, start + max(0, Int(cell))),
                              Int(wr.end_cell))
            guard let col = colOfCellWrapped(row: wr.line,
                                             cell: UInt32(absCell)) else {
                return nil
            }
            hit.row = wr.line
            hit.col = Int32(min(col, UInt32(Int32.max)))
            hit.affinity = (absCell >= Int(wr.end_cell)
                            && wr.end_cell > wr.start_cell)
                ? UInt8(BRD_WRAP_AFFINITY_END.rawValue)
                : UInt8(BRD_WRAP_AFFINITY_START.rawValue)
            return hit
        }
        let row = min(max(0, scrollRow), max(0, lineCount - 1))
        hit.row = row
        hit.cell = max(0, cell)
        let c = max(0, cell)
        if view.vspace, let cells = lineCellsBounded(row), c >= cells {
            hit.col = Int32(brd_doc_line_len(doc, row))
            return hit
        }
        guard let col = colOfCell(row: row, cell: c) else { return nil }
        hit.col = Int32(min(col, UInt32(Int32.max)))
        return hit
    }

    private func clickCore(_ kind: BrdEditClick, row: Int32,
                           cell: Int32) -> Bool {
        guard var hit = hitTest(scrollRow: row, cell: cell) else {
            return false
        }
        var vp = coreViewportNow()
        return brd_edit_click(core, kind, &hit, nowUs(), &vp)
    }

    @discardableResult
    func click(row: Int32, cell: Int32) -> Bool {
        clickCore(BRD_EDIT_CLICK, row: row, cell: cell)
    }

    @discardableResult
    func wordClick(row: Int32, cell: Int32) -> Bool {
        clickCore(BRD_EDIT_CLICK_WORD, row: row, cell: cell)
    }

    @discardableResult
    func lineClick(row: Int32, cell: Int32) -> Bool {
        clickCore(BRD_EDIT_CLICK_LINE, row: row, cell: cell)
    }

    @discardableResult
    func shiftClick(row: Int32, cell: Int32) -> Bool {
        if view.sel_mode == BRD_SEL_BLOCK {
            return extendBlock(row: row, cell: cell)
        }
        return clickCore(BRD_EDIT_CLICK_EXTEND, row: row, cell: cell)
    }

    @discardableResult
    func dragTo(row: Int32, cell: Int32) -> Bool {
        if view.sel_mode == BRD_SEL_BLOCK {
            return extendBlock(row: row, cell: cell)
        }
        guard var hit = hitTest(scrollRow: row, cell: cell) else {
            return false
        }
        var vp = coreViewportNow()
        brd_edit_drag_to(core, &hit, nowUs(), &vp)
        return true
    }

    func dragEnd() {
        brd_edit_drag_end(core)
    }

    @discardableResult
    func selectAll() -> Bool {
        var vp = coreViewport(rows: max(1, viewportRows),
                              cells: max(1, viewportCells))
        return brd_edit_move(core, BRD_EDIT_MOVE_SELECT_ALL, false,
                             nowUs(), &vp)
    }
}
