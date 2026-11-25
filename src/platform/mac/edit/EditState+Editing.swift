import Bred4Core
import Foundation

extension EditState {
    /* MARK: - Editing */

    /* Typed/pasted text arrives as UTF-8 but the line model has no embedded
     * EOLs: line breaks become Enter, tabs become tab stops, and the rest of
     * the C0 range (plus DEL) is dropped. */
    @discardableResult
    func insertText(_ text: String) -> Bool {
        var changed = false
        var chunk = String.UnicodeScalarView()
        var lastWasCR = false

        func flush() -> Bool {
            guard !chunk.isEmpty else { return false }
            let piece = String(chunk)
            chunk.removeAll(keepingCapacity: true)
            return insertPlainText(piece)
        }

        for scalar in text.unicodeScalars {
            if scalar.value == 0x0A && lastWasCR {
                lastWasCR = false
                continue
            }
            lastWasCR = scalar.value == 0x0D
            switch scalar.value {
            case 0x0A, 0x0D:
                changed = flush() || changed
                changed = insertNewline() || changed
            case 0x09:
                changed = flush() || changed
                changed = insertTab() || changed
            case 0x00...0x1F, 0x7F:
                continue
            default:
                chunk.append(scalar)
            }
        }
        changed = flush() || changed
        return changed
    }

    @discardableResult
    private func insertPlainText(_ text: String) -> Bool {
        let bytes = Array(text.utf8)
        guard !bytes.isEmpty else { return false }
        if view.sel_mode == BRD_SEL_BLOCK { return blockInsert(bytes) }
        if view.has_selection {
            openReplaceGroup()
            var del = BrdEditInfo()
            let deleted = deleteSelectionRaw(&del)
            let inserted = deleted ? insertBytes(bytes) : false
            closeReplaceGroup()
            return inserted
        }
        if view.overwrite { return overwriteText(bytes) }
        if caretIsVirtual { return insertVirtualBytes(bytes) }
        return insertBytes(bytes)
    }

    private func insertBytes(_ bytes: [UInt8]) -> Bool {
        var ei = BrdEditInfo()
        var newRow = view.caret_row
        var newCol = view.caret_col
        let ok = bytes.withUnsafeBufferPointer { bp in
            brd_doc_insert_external_bytes(doc, view.caret_row, view.caret_col,
                                          bp.baseAddress, UInt32(bp.count),
                                          &ei, &newRow, &newCol)
        }
        guard ok else { return false }
        setCaret(row: newRow, col: UInt32(max(0, newCol)), updateGoal: true)
        brd_view_clear_selection(&core.pointee.view)
        noteEdit(ei)
        return true
    }

    /* Virtual caret: the padding is real spaces and belongs to the same
     * history record as the typed text. */
    private func insertVirtualBytes(_ bytes: [UInt8]) -> Bool {
        let pad = max(0, virtualPad())
        var payload = [UInt8](repeating: 0x20, count: pad)
        payload.append(contentsOf: bytes)
        var ei = BrdEditInfo()
        var newRow = view.caret_row
        var newCol = view.caret_col
        let ok = payload.withUnsafeBufferPointer { bp in
            brd_doc_insert_bytes(doc, view.caret_row,
                                 max(0, view.caret_col),
                                 bp.baseAddress, UInt32(bp.count),
                                 &ei, &newRow, &newCol)
        }
        guard ok else { return false }
        setCaret(row: newRow, col: UInt32(max(0, newCol)), updateGoal: true)
        brd_view_clear_selection(&core.pointee.view)
        noteEdit(ei)
        return true
    }

    /* Overwrite walks the scalars of one typed chunk; each replaces the
     * cluster at the caret. On a virtual position there is nothing to
     * overwrite, so the padding path runs. */
    private func overwriteText(_ bytes: [UInt8]) -> Bool {
        if caretIsVirtual { return insertVirtualBytes(bytes) }
        openGroup()
        var off = 0
        var changed = false
        while off < bytes.count {
            let seqLen = bytes.withUnsafeBufferPointer {
                Int(brd_sesc_seq_len($0.baseAddress! + off, bytes.count - off))
            }
            let len = seqLen > 0 ? seqLen : 1
            var cp: UInt32 = 0xFFFD
            bytes.withUnsafeBufferPointer {
                cp = brd_sesc_cp_at($0.baseAddress! + off,
                                    bytes.count - off)
            }
            if overwriteOne(cp: cp, bytes: Array(bytes[off..<(off + len)])) {
                changed = true
            }
            off += len
        }
        closeReplaceGroup()
        return changed
    }

    private func overwriteOne(cp: UInt32, bytes: [UInt8]) -> Bool {
        let row = view.caret_row
        let col = UInt32(max(0, view.caret_col))
        if col >= brd_doc_line_len(doc, row) { return insertBytes(bytes) }

        let cell = caretCell()
        var gc = BrdGridCluster()
        guard brd_grid_cluster_at_cell(doc, row, cell, &gc) else {
            return insertBytes(bytes)
        }
        let newCells = max(1, Int32(brd_width_cells(cp)))
        let first = Int32(gc.first_cell)

        if gc.kind == UInt8(BRD_CLUSTER_TAB) {
            let inner = max(0, cell - first)
            let spaces = [UInt8](repeating: 0x20, count: Int(gc.cells))
            if !replaceSpan(row: row, col: gc.byte_off, oldLen: gc.byte_len,
                            newBytes: spaces) { return false }
            return replaceSpan(row: row, col: gc.byte_off + UInt32(inner),
                               oldLen: 1, newBytes: bytes,
                               caretCell: first + inner + newCells)
        }

        return replaceSpan(row: row, col: gc.byte_off, oldLen: gc.byte_len,
                           newBytes: bytes,
                           caretCell: first + newCells)
    }

    func replaceSpan(row: Int32, col: UInt32, oldLen: UInt32,
                             newBytes: [UInt8],
                             caretCell: Int32? = nil) -> Bool {
        var ei = BrdEditInfo()
        var ok = false
        newBytes.withUnsafeBufferPointer { np in
            var span = BrdReplaceSpan(row: row, col: col, old_len: oldLen,
                                      new_bytes: np.baseAddress,
                                      new_len: UInt32(np.count))
            withUnsafePointer(to: &span) {
                ok = brd_doc_replace_spans(doc, $0, 1,
                                           view.caret_row, view.caret_col, &ei)
            }
        }
        guard ok else { return false }
        let newCol = Int32(col) + Int32(newBytes.count)
        if let target = caretCell {
            setCaretCell(row: row, cell: target, byteCol: newCol,
                         updateGoal: true)
        } else {
            setCaret(row: row, col: UInt32(max(0, newCol)), updateGoal: true)
        }
        noteEdit(ei)
        return true
    }

    private static let autoindentMaxBytes: UInt32 = 4096

    /* Leading spaces/tabs of `row` when Enter may copy them: the caret must
     * not sit inside the run (E5 rule; a whitespace-only line copies it). */
    private func autoindentPrefix(row: Int32) -> [UInt8] {
        let run = brd_doc_leading_ws(doc, row, nil, 0, nil)
        if run == 0 || UInt32(max(0, view.caret_col)) < run { return [] }
        let len = min(Int(run), Int(Self.autoindentMaxBytes))
        var buf = [UInt8](repeating: 0, count: len)
        buf.withUnsafeMutableBufferPointer {
            _ = brd_doc_leading_ws(doc, row, $0.baseAddress, UInt32(len), nil)
        }
        return buf
    }

    @discardableResult
    func insertNewline() -> Bool {
        if blockIsAxis() { return axisEnter() }
        if view.sel_mode == BRD_SEL_BLOCK { dropBlock() }
        let hadSelection = view.has_selection
        if hadSelection { openReplaceGroup() }

        var ok = true
        if hadSelection {
            var del = BrdEditInfo()
            ok = deleteSelectionRaw(&del)
        }
        let prefix = ok ? autoindentPrefix(row: view.caret_row) : []
        if ok && !prefix.isEmpty { openGroup() }

        var ei = BrdEditInfo()
        var newRow = view.caret_row
        var newCol = view.caret_col
        if ok {
            ok = brd_doc_enter(doc, view.caret_row, view.caret_col,
                               &ei, &newRow, &newCol)
        }
        guard ok else {
            closeReplaceGroup()
            return false
        }
        setCaret(row: newRow, col: UInt32(max(0, newCol)), updateGoal: true)
        brd_view_clear_selection(&core.pointee.view)
        noteEdit(ei)

        if !prefix.isEmpty {
            var ind = BrdEditInfo()
            var indRow = newRow
            var indCol = newCol
            let inserted = prefix.withUnsafeBufferPointer {
                brd_doc_insert_bytes(doc, newRow, 0, $0.baseAddress,
                                     UInt32($0.count), &ind, &indRow, &indCol)
            }
            if inserted {
                setCaret(row: indRow, col: UInt32(max(0, indCol)),
                         updateGoal: true)
                noteEdit(ind)
            }
        }
        closeReplaceGroup()
        return true
    }

    @discardableResult
    func insertTab(outdent: Bool = false) -> Bool {
        if view.sel_mode == BRD_SEL_BLOCK {
            if view.blk_c0 == 0 && blockRowsInIndentZone() {
                return blockIndentZone(outdent)
            }
            if outdent { return blockOutdentLeft() }
            let c0 = view.blk_c0
            let tab = max(1, Int(tabSize))
            let stop = (Int(c0) / tab + 1) * tab
            return blockInsert(blockSpaces(Int32(stop - Int(c0))))
        }
        if outdent || view.has_selection {
            return indentRows(outdent: outdent)
        }
        let tab = max(1, Int(tabSize))
        let cell = caretCell()
        let stop = (Int(cell) / tab + 1) * tab
        let n = Int32(max(1, stop - Int(cell)))

        if caretIsVirtual {
            return insertVirtualBytes(blockSpaces(n))
        }

        var cl = BrdGridCluster()
        if view.vspace,
           brd_grid_cluster_at_cell(doc, view.caret_row, cell, &cl),
           cl.kind == UInt8(BRD_CLUSTER_TAB) {
            let first = Int32(cl.first_cell)
            let end = first + Int32(cl.cells)
            if cell >= first && cell < end {
                var nb = blockSpaces(cell - first)
                nb.append(contentsOf: blockSpaces(n))
                nb.append(contentsOf: blockSpaces(end - cell))
                return replaceSpan(row: view.caret_row, col: cl.byte_off,
                                   oldLen: cl.byte_len, newBytes: nb,
                                   caretCell: cell + n)
            }
        }
        return insertBytes(blockSpaces(n))
    }

    /* Tab/Shift+Tab over a stream selection, or Shift+Tab on the caret row:
     * one bulk core op with per-row deltas; endpoints that sat at line start
     * stay there so the new indent joins the selection. */
    @discardableResult
    private func indentRows(outdent: Bool) -> Bool {
        let sel = view.has_selection
        let first = sel ? view.sel_row0 : view.caret_row
        let last = sel ? (view.sel_col1 > 0 ? view.sel_row1 : view.sel_row1 - 1)
                       : view.caret_row
        let r0 = max(0, first)
        let r1 = min(max(r0, last), lineCount - 1)
        guard r1 >= r0 else { return false }
        let count = Int(r1 - r0 + 1)
        guard count > 0 else { return false }

        let caretRow = view.caret_row
        let caretCol = view.caret_col
        let topAtStart = sel && view.sel_row0 == r0 && view.sel_col0 == 0
        let caretAtStart = view.caret_row == r0 && view.caret_col == 0
        let anchorAtStart = anchorRow == r0 && anchorCol == 0

        openGroup()
        var deltas = [Int8](repeating: 0, count: count)
        var ei = BrdEditInfo()
        var ok = false
        deltas.withUnsafeMutableBufferPointer {
            ok = brd_doc_indent_range(doc, r0, r1, outdent,
                                      caretRow, caretCol,
                                      $0.baseAddress, &ei)
        }
        guard ok else {
            closeReplaceGroup()
            return false
        }
        if anchorRow >= r0 && anchorRow <= r1 {
            let delta = Int(deltas[Int(anchorRow - r0)])
            let len = Int(brd_doc_line_len(doc, anchorRow))
            anchorCol = Int32(max(0, min(Int(anchorCol) + delta, len)))
        }
        deltas.withUnsafeBufferPointer {
            brd_view_shift_rows(&core.pointee.view, r0, r1, $0.baseAddress)
        }
        if topAtStart { view.sel_col0 = 0 }
        if caretAtStart { view.caret_col = 0 }
        if anchorAtStart { anchorCol = 0 }
        noteEdit(ei)
        closeReplaceGroup()
        return true
    }

    @discardableResult
    func backspace() -> Bool {
        if blockIsAxis() { return axisBackspace() }
        if view.has_selection { return deleteSelection() }
        if caretIsVirtual {
            let row = view.caret_row
            let cells = lineCells(row)
            let cell = caretCell()
            let target = cell - 1
            if target > cells {
                setCaretCell(row: row, cell: target,
                             byteCol: Int32(brd_doc_line_len(doc, row)),
                             updateGoal: true)
            } else {
                setCaret(row: row, col: brd_doc_line_len(doc, row),
                         updateGoal: true)
            }
            return true
        }
        let row = view.caret_row
        let col = view.caret_col
        var count: Int32 = 1
        if col > 0 {
            let prev = brd_doc_col_step(doc, row, UInt32(col), -1)
            count = max(1, col - Int32(prev))
        }
        var ei = BrdEditInfo()
        var newRow = row
        var newCol = col
        guard brd_doc_backspace(doc, row, col, count, &ei, &newRow, &newCol)
        else { return false }
        setCaret(row: newRow, col: UInt32(max(0, newCol)), updateGoal: true)
        brd_view_clear_selection(&core.pointee.view)
        noteEdit(ei)
        return true
    }

    @discardableResult
    func deleteForward() -> Bool {
        if blockIsAxis() { return axisDelete() }
        if view.has_selection { return deleteSelection() }
        let row = view.caret_row
        let col = view.caret_col
        let len = Int32(brd_doc_line_len(doc, row))
        var count: Int32 = 1
        if col < len {
            let next = brd_doc_col_step(doc, row, UInt32(col), +1)
            count = max(1, Int32(next) - col)
        }
        var ei = BrdEditInfo()
        guard brd_doc_delete_fwd(doc, row, col, count, &ei) else { return false }
        brd_view_clear_selection(&core.pointee.view)
        noteEdit(ei)
        return true
    }

    @discardableResult
    func deleteSelection() -> Bool {
        if view.sel_mode == BRD_SEL_BLOCK { return blockDelete() }
        guard view.has_selection else { return false }
        openReplaceGroup(isInsert: false)
        var ei = BrdEditInfo()
        let ok = deleteSelectionRaw(&ei)
        closeReplaceGroup()
        guard ok else { return false }
        setCaret(row: view.caret_row, col: UInt32(max(0, view.caret_col)),
                 updateGoal: true)
        return true
    }

    /* Option+Delete / Option+Fn+Delete on mac: select the word run in the
     * direction, then delete it in one record (the Windows Ctrl+Delete). */
    @discardableResult
    func deleteWordBackward() -> Bool {
        if view.has_selection { return deleteSelection() }
        move(.wordLeft, extend: true, visibleRows: max(1, viewportRows),
             visibleCells: viewportCells)
        guard view.has_selection else { return false }
        return deleteSelection()
    }

    @discardableResult
    func deleteWordForward() -> Bool {
        if view.has_selection { return deleteSelection() }
        move(.wordRight, extend: true, visibleRows: max(1, viewportRows),
             visibleCells: viewportCells)
        guard view.has_selection else { return false }
        return deleteSelection()
    }

    /* Esc: drop a stream selection or the block/axis mode. */
    @discardableResult
    func clearSelection() -> Bool {
        if view.sel_mode == BRD_SEL_BLOCK {
            dropBlock()
            return true
        }
        guard view.has_selection else { return false }
        blockStarted = false
        var vp = coreViewport(rows: max(1, viewportRows),
                              cells: max(1, viewportCells))
        return brd_edit_move(core, BRD_EDIT_MOVE_CLEAR_SELECTION, false,
                             nowUs(), &vp)
    }

    /* MARK: - Find / replace */

    var documentPointer: UnsafeMutablePointer<BrdDoc> { doc }

    /* Put the caret on the far edge of a find hit and select the match;
     * backward search keeps the caret at its start. A multi-line pattern
     * yields a span across rows. */
    func selectMatch(row: Int32, col: UInt32, endRow: Int32, endCol: UInt32,
                     backward: Bool) {
        blockStarted = false
        let lastRow = max(0, lineCount - 1)
        let startRow = min(max(0, row), lastRow)
        let stopRow = min(max(startRow, endRow), lastRow)
        let start = min(col, brd_doc_line_len(doc, startRow))
        let stop = min(endCol, brd_doc_line_len(doc, stopRow))
        anchorRow = backward ? stopRow : startRow
        anchorCol = Int32(backward ? stop : start)
        view.caret_affinity = 0
        setCaret(row: backward ? startRow : stopRow,
                 col: backward ? start : stop, updateGoal: true)
        brd_view_set_stream(&core.pointee.view, startRow, Int32(start),
                            stopRow, Int32(stop))
    }

    /* F8/Shift+F8: put the selection on the span reported by brd_diag_next
     * and leave the caret at its end, like the Win32 search command. */
    @discardableResult
    func goToDiagnostic(backward: Bool) -> BrdDiagSpan? {
        var span = BrdDiagSpan()
        let dir: Int32 = backward ? -1 : 1
        guard brd_diag_next(doc, view.caret_row,
                            UInt32(max(0, view.caret_col)), dir, &span)
        else { return nil }
        dropBlock()
        brd_view_clear_selection(&core.pointee.view)
        let row = Int32(span.row)
        let len = brd_doc_line_len(doc, row)
        let start = min(span.start, len)
        var end = span.end > start ? span.end : start + 1
        if end > len { end = len }
        anchorRow = row
        anchorCol = Int32(start)
        view.caret_affinity = 0
        setCaret(row: row, col: UInt32(end), updateGoal: true)
        brd_view_set_stream(&core.pointee.view, row, Int32(start), row, Int32(end))
        return span
    }

    /* One same-line replacement as its own history entry. The caret lands
     * after the replacement so the next search advances. */
    @discardableResult
    func replaceSpan(row: Int32, col: UInt32, oldLen: UInt32,
                     newBytes: [UInt8]) -> Bool {
        var span = BrdReplaceSpan()
        span.row = row
        span.col = col
        span.old_len = oldLen
        span.new_len = UInt32(newBytes.count)
        var ei = BrdEditInfo()
        let ok = newBytes.withUnsafeBufferPointer { bp in
            span.new_bytes = bp.baseAddress
            return brd_doc_replace_spans(doc, &span, 1,
                                          view.caret_row, view.caret_col, &ei)
        }
        guard ok else { return false }
        view.caret_affinity = 0
        setCaret(row: row, col: col + UInt32(newBytes.count), updateGoal: true)
        brd_view_clear_selection(&core.pointee.view)
        noteEdit(ei)
        return true
    }

    /* Replace-all is one history entry; map this pane's caret and
     * selection through it before notifying the siblings. A replacement
     * with a line break goes through the block path (runs of rows). */
    @discardableResult
    func replaceMatches(_ matches: [BrdFindMatch], newBytes: [UInt8]) -> Bool {
        guard !matches.isEmpty else { return false }
        let multiline = newBytes.contains(0x0A)
        var ei = BrdEditInfo()
        let ok = matches.withUnsafeBufferPointer { mp in
            newBytes.withUnsafeBufferPointer { bp in
                if multiline {
                    return brd_doc_replace_block(doc, mp.baseAddress,
                                                 Int32(mp.count),
                                                 bp.baseAddress,
                                                 UInt32(bp.count),
                                                 view.caret_row, view.caret_col,
                                                 &ei)
                }
                return brd_doc_replace_matches(doc, mp.baseAddress,
                                               Int32(mp.count),
                                               bp.baseAddress,
                                               UInt32(bp.count),
                                               view.caret_row, view.caret_col,
                                               &ei)
            }
        }
        guard ok else { return false }
        var step = ei
        brd_view_apply_edit(&core.pointee.view, &step)
        brd_view_apply_edit_point(&core.pointee.view, &step, &anchorRow, &anchorCol)
        if view.sel_mode != BRD_SEL_BLOCK { blockStarted = false }
        view.caret_affinity = 0
        clampToDocument()
        noteEdit(ei)
        return true
    }
}
