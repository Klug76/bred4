import Bred4Core
import Foundation

/* Editing state machine over the core document: caret, stream selection,
 * scroll offsets, undo/redo. No AppKit here — the view feeds events in and
 * the headless tests drive the same API. Viewport sizes arrive as
 * arguments because the state machine owns no pixels.
 *
 * Caret columns are byte offsets at cluster boundaries; vertical movement
 * keeps a goal column in CELLS, like the Win32 layer (BrdView.caret_cell
 * stays -1 while virtual space is off). */
final class EditState {
    enum Move {
        case left, right, wordLeft, wordRight
        case lineUp, lineDown, lineStart, lineEnd
        case documentStart, documentEnd, pageUp, pageDown
    }

    private let doc: UnsafeMutablePointer<BrdDoc>
    private(set) var view = BrdView()
    private(set) var dirty = false
    private var savedOnce = false

    private var anchorRow: Int32 = 0
    private var anchorCol: Int32 = 0
    private var goalCell: Int32 = 0

    init(doc: UnsafeMutablePointer<BrdDoc>) {
        self.doc = doc
        view.doc = doc
        view.sel_mode = BRD_SEL_NONE
        view.has_selection = false
        view.caret_cell = -1
        view.caret_voff = 0
        goalOfCaret()
    }

    /* MARK: - Queries */

    var lineCount: Int32 { Int32(doc.pointee.line_count) }
    var tabSize: Int32 { Int32(doc.pointee.tab_size) }
    var hasSelection: Bool { view.has_selection }
    var canUndo: Bool { brd_doc_can_undo(doc) }
    var canRedo: Bool { brd_doc_can_redo(doc) }
    var showInvisibles: Bool { view.show_invisibles }
    var showCrosshair: Bool { view.show_crosshair }

    func setShowInvisibles(_ on: Bool) { view.show_invisibles = on }
    func setCrosshair(_ on: Bool) { view.show_crosshair = on }

    /* Status-bar projection: 1-based logical line and cluster column,
     * mirroring win_edit_get_caret (byte columns when the map is too
     * large to measure). */
    func charColumn() -> (line: Int32, column: Int32) {
        var column = Int32(max(0, view.caret_col))
        if view.caret_cell >= 0 {
            column = view.caret_cell
        } else if let map = brd_grid_ensure_map_whole(doc, view.caret_row) {
            let c = brd_grid_char_col(map, UInt32(max(0, view.caret_col)))
            if c != UInt32.max { column = Int32(c) }
        }
        return (view.caret_row + 1, column + 1)
    }

    /* Codepoints of the cluster at the caret (up to two, like the Win32
     * status bar); a U+DCxx byte escape is returned raw for "byte 0xNN". */
    func caretCodepoints() -> [UInt32] {
        let bytes = brd_doc_line_bytes(doc, view.caret_row)
        guard let ptr = bytes.ptr else { return [] }
        let start = UInt32(max(0, view.caret_col))
        guard start < bytes.len else { return [] }

        var end = start + brd_sesc_seq_len(ptr + Int(start),
                                           Int(bytes.len - start))
        var cluster = BrdCluster()
        if brd_cluster_next(ptr, bytes.len, start, doc.pointee.tab_size, 0,
                            &cluster) {
            end = start + cluster.byte_len
        }
        var off = start
        var out: [UInt32] = []
        while off < end && out.count < 2 {
            let cp = brd_sesc_cp_at(ptr + Int(off), Int(bytes.len - off))
            let len = brd_sesc_seq_len(ptr + Int(off), Int(bytes.len - off))
            if len == 0 { break }
            out.append(cp)
            off += len
        }
        return out
    }

    func lineLength(_ row: Int32) -> UInt32 { brd_doc_line_len(doc, row) }

    func caretCell() -> Int32 {
        if view.caret_cell >= 0 { return view.caret_cell }
        return Int32(brd_grid_cell_of_col(doc, view.caret_row,
                                          UInt32(max(0, view.caret_col))))
    }

    func cellOf(row: Int32, col: Int32) -> Int32 {
        Int32(brd_grid_cell_of_col(doc, row, UInt32(max(0, col))))
    }

    /* MARK: - Caret */

    private func goalOfCaret() {
        goalCell = caretCell()
    }

    @discardableResult
    private func setCaret(row: Int32, col: UInt32, updateGoal: Bool) -> Bool {
        let last = max(0, lineCount - 1)
        let r = min(max(0, row), last)
        let len = brd_doc_line_len(doc, r)
        var c = min(col, len)
        if c > 0 && c < len { c = brd_doc_join_col(doc, r, c) }
        view.caret_row = r
        view.caret_col = Int32(c)
        view.caret_cell = -1
        view.caret_voff = 0
        if updateGoal { goalOfCaret() }
        return true
    }

    private func colOfCell(row: Int32, cell: Int32) -> UInt32 {
        let c = brd_grid_col_of_cell(doc, row, cell)
        return c == UInt32.max ? brd_doc_line_len(doc, row) : c
    }

    private func collapseSelection(toStart: Bool) {
        guard view.has_selection, view.sel_mode == BRD_SEL_STREAM else { return }
        let row = toStart ? view.sel_row0 : view.sel_row1
        let col = toStart ? view.sel_col0 : view.sel_col1
        brd_view_clear_selection(&view)
        setCaret(row: row, col: UInt32(max(0, col)), updateGoal: true)
    }

    /* MARK: - Movement */

    @discardableResult
    func move(_ cmd: Move, extend: Bool, visibleRows: Int) -> Bool {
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
        var row = view.caret_row
        var col = UInt32(max(0, view.caret_col))
        var vertical = false

        switch cmd {
        case .left:
            if col > 0 {
                col = brd_doc_col_step(doc, row, col, -1)
            } else if row > 0 {
                row -= 1
                col = brd_doc_line_len(doc, row)
            }
        case .right:
            if col < brd_doc_line_len(doc, row) {
                col = brd_doc_col_step(doc, row, col, +1)
            } else if row < lastRow {
                row += 1
                col = 0
            }
        case .wordLeft:
            (row, col) = wordStep(dir: -1)
        case .wordRight:
            (row, col) = wordStep(dir: +1)
        case .lineUp, .lineDown:
            vertical = true
            let target = row + (cmd == .lineUp ? -1 : 1)
            if target < 0 {
                col = 0
            } else if target > lastRow {
                col = brd_doc_line_len(doc, row)
            } else {
                row = target
                col = colOfCell(row: row, cell: goalCell)
            }
        case .pageUp, .pageDown:
            vertical = true
            let delta = Int32(cmd == .pageUp ? -visibleRows : visibleRows)
            row = min(max(0, row + delta), lastRow)
            col = colOfCell(row: row, cell: goalCell)
        case .lineStart:
            col = 0
        case .lineEnd:
            col = brd_doc_line_len(doc, row)
        case .documentStart:
            row = 0
            col = 0
        case .documentEnd:
            row = lastRow
            col = brd_doc_line_len(doc, row)
        }

        setCaret(row: row, col: col, updateGoal: !vertical)
        if extend {
            brd_view_set_stream(&view, anchorRow, anchorCol,
                                view.caret_row, view.caret_col)
        } else {
            brd_view_clear_selection(&view)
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
        let target = min(max(0, row), max(0, lineCount - 1))
        setCaret(row: target, col: colOfCell(row: target, cell: cell),
                 updateGoal: true)
        brd_view_clear_selection(&view)
        anchorRow = view.caret_row
        anchorCol = view.caret_col
        return true
    }

    @discardableResult
    func shiftClick(row: Int32, cell: Int32) -> Bool {
        if !view.has_selection {
            anchorRow = view.caret_row
            anchorCol = view.caret_col
        }
        return extendSelection(toRow: row, cell: cell)
    }

    @discardableResult
    func dragTo(row: Int32, cell: Int32) -> Bool {
        extendSelection(toRow: row, cell: cell)
    }

    @discardableResult
    private func extendSelection(toRow row: Int32, cell: Int32) -> Bool {
        let target = min(max(0, row), max(0, lineCount - 1))
        setCaret(row: target, col: colOfCell(row: target, cell: cell),
                 updateGoal: true)
        brd_view_set_stream(&view, anchorRow, anchorCol,
                            view.caret_row, view.caret_col)
        return true
    }

    @discardableResult
    func selectAll() -> Bool {
        let last = max(0, lineCount - 1)
        let len = Int32(brd_doc_line_len(doc, last))
        anchorRow = 0
        anchorCol = 0
        view.caret_row = last
        view.caret_col = len
        view.caret_cell = -1
        view.caret_voff = 0
        brd_view_set_stream(&view, 0, 0, last, len)
        goalOfCaret()
        return true
    }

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
        if view.has_selection { openReplaceGroup() }

        var ok = true
        if view.has_selection {
            var del = BrdEditInfo()
            ok = deleteSelectionRaw(&del)
        }
        var ei = BrdEditInfo()
        var newRow = view.caret_row
        var newCol = view.caret_col
        if ok {
            ok = bytes.withUnsafeBufferPointer { bp in
                brd_doc_insert_external_bytes(doc, view.caret_row, view.caret_col,
                                              bp.baseAddress, UInt32(bp.count),
                                              &ei, &newRow, &newCol)
            }
        }
        closeReplaceGroup()
        guard ok else { return false }
        setCaret(row: newRow, col: UInt32(max(0, newCol)), updateGoal: true)
        brd_view_clear_selection(&view)
        noteEdit(ei)
        return true
    }

    @discardableResult
    func insertNewline() -> Bool {
        let hadSelection = view.has_selection
        if hadSelection { openReplaceGroup() }

        var ok = true
        if hadSelection {
            var del = BrdEditInfo()
            ok = deleteSelectionRaw(&del)
        }
        var ei = BrdEditInfo()
        var newRow = view.caret_row
        var newCol = view.caret_col
        if ok {
            ok = brd_doc_enter(doc, view.caret_row, view.caret_col,
                               &ei, &newRow, &newCol)
        }
        closeReplaceGroup()
        guard ok else { return false }
        setCaret(row: newRow, col: UInt32(max(0, newCol)), updateGoal: true)
        brd_view_clear_selection(&view)
        noteEdit(ei)
        return true
    }

    @discardableResult
    func insertTab() -> Bool {
        let tab = max(1, Int(tabSize))
        let row = view.has_selection ? view.sel_row0 : view.caret_row
        let col = view.has_selection ? UInt32(max(0, view.sel_col0))
                                     : UInt32(max(0, view.caret_col))
        let cell = Int(brd_grid_cell_of_col(doc, row, col))
        let stop = (cell / tab + 1) * tab
        return insertText(String(repeating: " ", count: max(1, stop - cell)))
    }

    @discardableResult
    func backspace() -> Bool {
        if view.has_selection { return deleteSelection() }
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
        brd_view_clear_selection(&view)
        noteEdit(ei)
        return true
    }

    @discardableResult
    func deleteForward() -> Bool {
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
        brd_view_clear_selection(&view)
        noteEdit(ei)
        return true
    }

    @discardableResult
    func deleteSelection() -> Bool {
        guard view.has_selection else { return false }
        openReplaceGroup(isInsert: false)
        var ei = BrdEditInfo()
        let ok = deleteSelectionRaw(&ei)
        closeReplaceGroup()
        guard ok else { return false }
        setCaret(row: view.caret_row, col: UInt32(max(0, view.caret_col)),
                 updateGoal: true)
        noteEdit(ei)
        return true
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
        } while more
        guard applied else { return false }
        brd_doc_undo_seal(doc)
        if !restoreSelection(snap) {
            brd_view_clear_selection(&view)
            setCaret(row: lastRow, col: UInt32(max(0, lastCol)), updateGoal: true)
        }
        goalOfCaret()
        refreshDirty()
        return true
    }

    /* MARK: - Scrolling */

    /* Windows reveal rules: settle one column short of the last visible
     * cell so the caret never sits on the edge. */
    func ensureVisible(rows: Int, cells: Int) {
        let row = Int(view.caret_row)
        if row < Int(view.v_scroll) {
            view.v_scroll = Int32(row)
        } else if row >= Int(view.v_scroll) + rows {
            view.v_scroll = Int32(row - rows + 1)
        }
        let cell = Int(caretCell())
        if cell < Int(view.h_scroll) {
            view.h_scroll = Int32(max(0, cell))
        } else if cell >= Int(view.h_scroll) + cells - 1 {
            view.h_scroll = Int32(max(0, cell - cells + 2))
        }
    }

    func setScroll(vScroll: Int32, hScroll: Int32) {
        view.v_scroll = vScroll
        view.h_scroll = hScroll
    }

    func clampScroll(rows: Int, cells: Int) {
        let maxV = EditGeometry.maxScrollV(lineCount: Int(lineCount),
                                           visibleRows: rows)
        let maxH = EditGeometry.maxScrollH(maxCells: Int(doc.pointee.max_cells),
                                           visibleCells: cells)
        view.v_scroll = Int32(min(max(0, Int(view.v_scroll)), maxV))
        view.h_scroll = Int32(min(max(0, Int(view.h_scroll)), maxH))
    }

    func finishCaret(rows: Int, cells: Int) {
        clampScroll(rows: rows, cells: cells)
        ensureVisible(rows: rows, cells: cells)
    }

    /* MARK: - Dirty flag */

    /* Windows rule: dirty is a stored flag. Before the first save it
     * mirrors the history depth (undo back to the load point cleans it);
     * after it, any edit or history step keeps the document dirty until
     * the next save. */
    func noteSaved() {
        savedOnce = true
        dirty = false
    }

    private func refreshDirty() {
        dirty = savedOnce ? true : doc.pointee.hist.pos > 0
    }

    /* MARK: - Edit plumbing */

    private var wasGroupOpen = false

    private func openReplaceGroup(isInsert: Bool = true) {
        guard view.has_selection else { return }
        var pre = captureSnapshot()
        brd_doc_begin_group_range(doc, view.sel_row0, view.sel_col0,
                                  view.sel_row1, view.sel_col1,
                                  isInsert, &pre)
        wasGroupOpen = true
    }

    private func closeReplaceGroup() {
        guard wasGroupOpen else { return }
        brd_doc_end_group(doc)
        wasGroupOpen = false
    }

    private func deleteSelectionRaw(_ ei: inout BrdEditInfo) -> Bool {
        let ok = brd_doc_delete_range(doc, view.sel_row0, view.sel_col0,
                                      view.sel_row1, view.sel_col1, &ei)
        if ok {
            view.caret_row = view.sel_row0
            view.caret_col = view.sel_col0
            view.caret_cell = -1
            view.caret_voff = 0
            brd_view_clear_selection(&view)
        }
        return ok
    }

    private func noteEdit(_ ei: BrdEditInfo) {
        wrapNoteEdit(ei)
        refreshDirty()
    }

    /* Wrap layout hook: wrap_note_edit must run after every edit and
     * before the caret reveal. Wrap is off in M9.2 (M9.4 fills this in). */
    private func wrapNoteEdit(_ ei: BrdEditInfo) {}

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

    private func captureSnapshot() -> BrdOpSelSnap {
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
        guard s.hasSelection, !s.isBlock else { return false }
        let lastRow = max(0, lineCount - 1)
        let row0 = min(max(0, s.selRow0), lastRow)
        let row1 = min(max(0, s.selRow1), lastRow)
        let col0 = min(UInt32(max(0, s.selCol0)), brd_doc_line_len(doc, row0))
        let col1 = min(UInt32(max(0, s.selCol1)), brd_doc_line_len(doc, row1))
        brd_view_set_stream(&view, row0, Int32(col0), row1, Int32(col1))

        let caretRow = min(max(0, s.caretRow), lastRow)
        let caretCol = min(UInt32(max(0, s.caretCol)),
                           brd_doc_line_len(doc, caretRow))
        view.caret_row = caretRow
        view.caret_col = Int32(caretCol)
        view.caret_cell = s.caretCell >= 0 ? s.caretCell : -1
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

    private let snapshotBytes = 52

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
