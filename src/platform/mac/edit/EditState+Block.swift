import Bred4Core
import Foundation

extension EditState {
    /* MARK: - Block selection */

    var blockActive: Bool {
        view.sel_mode == BRD_SEL_BLOCK && view.has_selection
    }

    func blockIsAxis() -> Bool {
        blockActive && view.blk_c0 == view.blk_c1
            && view.blk_r0 < view.blk_r1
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
        blockStarted = true
        var vp = coreViewportNow()
        return brd_edit_move(core, coreCmd, false, nowUs(), &vp)
    }

    @discardableResult
    func blockPage(up: Bool, rows: Int) -> Bool {
        guard !wrapEnabled, rows > 0 else { return false }
        blockStarted = true
        var vp = coreViewportNow()
        vp.rows = Int32(rows)
        let cmd = up ? BRD_EDIT_MOVE_BLOCK_PAGE_UP
                     : BRD_EDIT_MOVE_BLOCK_PAGE_DOWN
        return brd_edit_move(core, cmd, false, nowUs(), &vp)
    }

    @discardableResult
    func beginBlock(row: Int32, cell: Int32) -> Bool {
        blockStarted = true
        return brd_edit_begin_block(core, row, cell)
    }

    @discardableResult
    func extendBlock(row: Int32, cell: Int32) -> Bool {
        blockStarted = true
        return brd_edit_extend_block(core, row, cell)
    }

    /* Leave BLOCK for a plain caret, keeping the active corner's cell
     * when virtual space is on and clamping to the line otherwise. */
    func dropBlock() {
        let wasBlock = view.sel_mode == BRD_SEL_BLOCK
        blockStarted = false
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

    struct BlockSpan {
        var row: Int32
        var col: UInt32
        var oldLen: UInt32
        var newBytes: [UInt8]
    }

    func blockSpaces(_ count: Int32) -> [UInt8] {
        [UInt8](repeating: 0x20, count: Int(max(0, count)))
    }

    /* One row of a block replace/delete: keep bytes outside the rectangle,
     * split an intersecting tab around the selected cells and never cut a
     * wide glyph. */
    private func blockRowSpan(row: Int32, c0: Int32, c1: Int32,
                              replace: Bool, payload: [UInt8],
                              spans: inout [BlockSpan]) -> Bool {
        let known = lineCellsBounded(row)
        let lineLen = brd_doc_line_len(doc, row)
        if let cells = known, c0 >= cells {
            guard replace && !payload.isEmpty else { return true }
            var nb = blockSpaces(c0 - cells)
            nb.append(contentsOf: payload)
            spans.append(BlockSpan(row: row, col: lineLen, oldLen: 0,
                                   newBytes: nb))
            return true
        }

        let width = max(1, c1 - c0)
        guard let deriv = brd_grid_ensure_map(doc, row, UInt32(max(0, c0)),
                                              UInt32(width)) else {
            return false
        }
        let lb = brd_doc_line_bytes(doc, row)
        guard let ptr = lb.ptr, let clusters = deriv.pointee.clusters else {
            return true
        }

        var nb = [UInt8]()
        var haveSpan = false
        var spanStart: UInt32 = 0
        var spanEnd: UInt32 = 0
        var payloadDone = false
        var lastCellEnd = c0

        for i in 0..<Int(deriv.pointee.count) {
            let cl = clusters[i]
            let clStart = Int32(cl.first_cell)
            let clEnd = clStart + Int32(cl.cells)
            if clStart >= c1 { break }
            if let cells = known, clStart >= cells { break }
            let cs = max(clStart, c0)
            var ce = min(clEnd, c1)
            if let cells = known, ce > cells { ce = cells }
            if ce <= cs { continue }
            let full = cs == clStart && ce == clEnd

            if !haveSpan {
                spanStart = cl.byte_off
                haveSpan = true
            }
            spanEnd = cl.byte_off + cl.byte_len
            lastCellEnd = ce

            if cl.kind == UInt8(BRD_CLUSTER_TAB) {
                nb.append(contentsOf: blockSpaces(cs - clStart))
                if replace && !payloadDone {
                    nb.append(contentsOf: payload)
                    payloadDone = true
                }
                nb.append(contentsOf: blockSpaces(clEnd - ce))
            } else if cl.cells > 1 && !full {
                nb.append(contentsOf:
                    UnsafeBufferPointer(start: ptr + Int(cl.byte_off),
                                        count: Int(cl.byte_len)))
            } else if replace && !payloadDone {
                nb.append(contentsOf: payload)
                payloadDone = true
            }
        }

        if replace && !payloadDone {
            let pastEol: Bool
            if let cells = known {
                pastEol = c1 > cells
            } else {
                pastEol = haveSpan && spanEnd == lb.len && c1 > lastCellEnd
            }
            if pastEol {
                nb.append(contentsOf: payload)
                payloadDone = true
            }
        }
        guard haveSpan else { return true }

        let oldLen = spanEnd - spanStart
        if oldLen > 0 && nb.count == Int(oldLen) {
            let old = Array(UnsafeBufferPointer(start: ptr + Int(spanStart),
                                                count: Int(oldLen)))
            if old == nb { return true }
        }
        spans.append(BlockSpan(row: row, col: spanStart, oldLen: oldLen,
                               newBytes: nb))
        return true
    }

    func blockBuildSpans(r0: Int32, r1: Int32, c0: Int32, c1: Int32,
                                 replace: Bool, payload: [UInt8],
                                 rowPayloads: [[UInt8]]? = nil) -> [BlockSpan]? {
        var spans: [BlockSpan] = []
        var row = r0
        while row <= r1 {
            let index = Int(row - r0)
            let pl = rowPayloads?[index] ?? payload
            if !blockRowSpan(row: row, c0: c0, c1: c1, replace: replace,
                             payload: pl, spans: &spans) {
                return nil
            }
            row += 1
        }
        return spans
    }

    func applySpansRaw(_ spans: [BlockSpan]) -> Bool {
        guard !spans.isEmpty else { return true }
        var arena = [UInt8]()
        for s in spans { arena.append(contentsOf: s.newBytes) }
        var ei = BrdEditInfo()
        let ok = arena.withUnsafeBufferPointer { ab in
            var cspans: [BrdReplaceSpan] = []
            cspans.reserveCapacity(spans.count)
            var off = 0
            for s in spans {
                cspans.append(BrdReplaceSpan(
                    row: s.row, col: s.col, old_len: s.oldLen,
                    new_bytes: s.newBytes.isEmpty ? nil : ab.baseAddress! + off,
                    new_len: UInt32(s.newBytes.count)))
                off += s.newBytes.count
            }
            return cspans.withUnsafeBufferPointer {
                brd_doc_replace_spans(doc, $0.baseAddress, Int32($0.count),
                                      view.caret_row, view.caret_col, &ei)
            }
        }
        if ok { noteEdit(ei) }
        return ok
    }

    /* Full duplicate: delete the rectangle, then insert the whole clip
     * into every row bottom-up, growing by (N-1)*M rows in one group. */
    func blockPasteFull(_ rows: [[UInt8]], activeRow: Int32) -> Bool {
        let r0 = view.blk_r0
        let r1 = view.blk_r1
        let c0 = view.blk_c0
        let zero = c0 == view.blk_c1
        guard let delSpans = blockBuildSpans(r0: r0, r1: r1, c0: c0,
                                             c1: view.blk_c1,
                                             replace: false, payload: [])
        else { return false }
        openGroup()
        guard applySpansRaw(delSpans) else {
            closeReplaceGroup()
            return false
        }
        let eol = doc.pointee.paste_eol
        var caretCol: UInt32 = 0
        var r = r1
        while r >= r0 {
            let cells = lineCellsBounded(r) ?? 0
            let pad = UInt32(max(0, c0 - cells))
            let insPos: UInt32
            if zero {
                guard let pos = columnInsertPos(row: r, cell: c0) else {
                    closeReplaceGroup()
                    return false
                }
                insPos = pos
            } else {
                insPos = blockColOfCell(row: r, cell: c0)
            }
            let blob = pasteRowsBlob(rows, eol: eol, padFirst: Int(pad))
            var ei = BrdEditInfo()
            var newRow = r
            var newCol = Int32(insPos)
            let ok = blob.withUnsafeBufferPointer {
                brd_doc_insert_block(doc, r, insPos, $0.baseAddress,
                                     UInt32($0.count), &ei, &newRow, &newCol)
            }
            if !ok {
                closeReplaceGroup()
                return false
            }
            ei.is_range = true
            ei.split_col = newCol
            noteEdit(ei)
            if r == activeRow {
                caretCol = rows.count > 1
                    ? UInt32(rows[rows.count - 1].count)
                    : insPos + pad + UInt32(rows[0].count)
            }
            if r == 0 { break }
            r -= 1
        }
        brd_view_clear_selection(&core.pointee.view)
        blockStarted = false
        let finalRow = activeRow + (activeRow - r0 + 1)
            * Int32(max(0, rows.count - 1))
        setCaret(row: finalRow, col: caretCol, updateGoal: true)
        closeReplaceGroup()
        var post = captureSnapshot()
        brd_doc_group_post_sel(doc, &post)
        return true
    }

    /* Apply the per-row spans as one history entry, leave BLOCK and put
     * the caret on `caretCell` of the active row. */
    func blockApplySpans(_ spans: [BlockSpan], activeRow: Int32,
                                 caretCell: Int32) -> Bool {
        guard !spans.isEmpty else { return false }
        var arena = [UInt8]()
        for s in spans { arena.append(contentsOf: s.newBytes) }
        var ei = BrdEditInfo()
        openGroup()
        let ok = arena.withUnsafeBufferPointer { ab in
            var cspans: [BrdReplaceSpan] = []
            cspans.reserveCapacity(spans.count)
            var off = 0
            for s in spans {
                cspans.append(BrdReplaceSpan(
                    row: s.row, col: s.col, old_len: s.oldLen,
                    new_bytes: s.newBytes.isEmpty ? nil : ab.baseAddress! + off,
                    new_len: UInt32(s.newBytes.count)))
                off += s.newBytes.count
            }
            return cspans.withUnsafeBufferPointer {
                brd_doc_replace_spans(doc, $0.baseAddress, Int32($0.count),
                                      view.caret_row, view.caret_col, &ei)
            }
        }
        closeReplaceGroup()
        guard ok else { return false }

        brd_view_clear_selection(&core.pointee.view)
        blockStarted = false
        let row = min(max(0, activeRow), max(0, lineCount - 1))
        if view.vspace && !wrapEnabled {
            _ = setCaretCell(row: row, cell: caretCell,
                             byteCol: Int32(blockColOfCell(row: row, cell: caretCell)),
                             updateGoal: true)
        } else {
            setCaret(row: row,
                     col: blockColOfCell(row: row, cell: caretCell),
                     updateGoal: true)
        }
        noteEdit(ei)
        var post = captureSnapshot()
        brd_doc_group_post_sel(doc, &post)
        return true
    }

    @discardableResult
    func blockDelete() -> Bool {
        guard blockActive, view.blk_c1 > view.blk_c0 else { return false }
        let c0 = view.blk_c0
        let activeRow = view.caret_row
        guard let spans = blockBuildSpans(r0: view.blk_r0, r1: view.blk_r1,
                                          c0: c0, c1: view.blk_c1,
                                          replace: false, payload: []) else {
            return false
        }
        if spans.isEmpty {
            dropBlock()
            return false
        }
        return blockApplySpans(spans, activeRow: activeRow, caretCell: c0)
    }
}
