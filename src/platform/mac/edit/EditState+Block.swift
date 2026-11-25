import Bred4Core
import Foundation

extension EditState {
    /* MARK: - Block selection */

    var blockActive: Bool {
        view.sel_mode == BRD_SEL_BLOCK && view.has_selection
    }

    func blockIsAxis() -> Bool {
        brd_edit_block_is_axis(core)
    }

    /* Cell -> byte column without a whole-line walk (the same midpoint
     * rule as brd_grid_col_of_cell, with the bounded scalar deciding the
     * past-EOL case). */
    func blockColOfCell(row: Int32, cell: Int32) -> UInt32 {
        if cell <= 0 { return 0 }
        if let cells = lineCellsBounded(row), cell >= cells {
            return brd_doc_line_len(doc, row)
        }
        var cl = BrdGridCluster()
        guard brd_grid_cluster_at_cell(doc, row, cell, &cl) else {
            return brd_doc_line_len(doc, row)
        }
        let first = Int32(cl.first_cell)
        if 2 * (cell - first) < Int32(cl.cells) {
            return cl.byte_off
        }
        return cl.byte_off + cl.byte_len
    }

    private func blockCoreMove(_ cmd: Move) -> BrdEditMove? {
        switch cmd {
        case .left: return BRD_EDIT_MOVE_BLOCK_CHAR_LEFT
        case .right: return BRD_EDIT_MOVE_BLOCK_CHAR_RIGHT
        case .lineUp: return BRD_EDIT_MOVE_BLOCK_LINE_UP
        case .lineDown: return BRD_EDIT_MOVE_BLOCK_LINE_DOWN
        default: return nil
        }
    }

    /* Alt+Shift+arrows: start a block at the caret, then move its active
     * corner by cells/rows. Under wrap the block is unavailable. */
    @discardableResult
    func blockMove(_ cmd: Move) -> Bool {
        guard !wrapEnabled, let coreCmd = blockCoreMove(cmd) else {
            return false
        }
        var vp = coreViewportNow()
        return brd_edit_move(core, coreCmd, false, nowUs(), &vp)
    }

    @discardableResult
    func blockPage(up: Bool, rows: Int) -> Bool {
        guard !wrapEnabled, rows > 0 else { return false }
        var vp = coreViewportNow()
        vp.rows = Int32(rows)
        let cmd = up ? BRD_EDIT_MOVE_BLOCK_PAGE_UP
                     : BRD_EDIT_MOVE_BLOCK_PAGE_DOWN
        return brd_edit_move(core, cmd, false, nowUs(), &vp)
    }

    @discardableResult
    func beginBlock(row: Int32, cell: Int32) -> Bool {
        return brd_edit_begin_block(core, row, cell)
    }

    @discardableResult
    func extendBlock(row: Int32, cell: Int32) -> Bool {
        return brd_edit_extend_block(core, row, cell)
    }

    /* Leave BLOCK for a plain caret, keeping the active corner's cell
     * when virtual space is on and clamping to the line otherwise. */
    func dropBlock() {
        let wasBlock = view.sel_mode == BRD_SEL_BLOCK
        guard wasBlock else {
            brd_edit_drop_block(core)
            return
        }
        let row = view.caret_row
        let cell = view.caret_cell >= 0 ? view.caret_cell : caretCell()
        let col = blockColOfCell(row: row, cell: cell)
        brd_edit_drop_block(core)
        if view.vspace && !wrapEnabled {
            _ = setCaretCell(row: row, cell: cell, byteCol: Int32(col),
                             updateGoal: true)
        } else {
            setCaret(row: row, col: col, updateGoal: true)
        }
    }

    /* End/Home collapse any BLOCK into a zero-width axis on the active
     * row's line, keeping the row set (Windows E6); the core picks the
     * target cell (Home: first non-space, then the line start). */
    @discardableResult
    func blockEnd() -> Bool { blockCollapse(toEnd: true) }

    @discardableResult
    func blockHome() -> Bool { blockCollapse(toEnd: false) }

    @discardableResult
    func axisEnd() -> Bool { blockEnd() }

    @discardableResult
    func axisHome() -> Bool { blockHome() }

    private func blockCollapse(toEnd: Bool) -> Bool {
        guard blockActive else { return false }
        var vp = coreViewportNow()
        let cmd = toEnd ? BRD_EDIT_MOVE_LINE_END : BRD_EDIT_MOVE_LINE_START
        return brd_edit_move(core, cmd, false, nowUs(), &vp)
    }

    var isBlockAxis: Bool { blockIsAxis() }
    var hasBlockSelection: Bool { blockActive }
}
