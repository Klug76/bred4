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
/* Dirty is per document: split panes share one flag and the document's
 * history depth decides the pre-save state. */
final class DocumentDirty {
    var savedOnce = false
    var dirty = false
}

/* Core env callbacks carry no context: the owning EditState travels in
 * `ud` unretained (the state owns the core state, not the reverse). */
private let macEditOnCaret: @convention(c) (UnsafeMutableRawPointer?) -> Void = {
    ud in
    guard let ud else { return }
    Unmanaged<EditState>.fromOpaque(ud).takeUnretainedValue().handleCoreCaret()
}

private let macEditOnDocNote: @convention(c) (UnsafeMutableRawPointer?,
                                              UnsafePointer<BrdEditNote>?) -> Void = {
    ud, note in
    guard let ud, let note else { return }
    Unmanaged<EditState>.fromOpaque(ud).takeUnretainedValue()
        .handleCoreNote(note)
}

final class EditState {
    enum Move {
        case left, right, wordLeft, wordRight
        case lineUp, lineDown, lineStart, lineEnd
        case documentStart, documentEnd, pageUp, pageDown
    }

    let doc: UnsafeMutablePointer<BrdDoc>
    private let dirtyState: DocumentDirty
    /* The portable part of the state (caret, selection, scroll, wrap,
     * goal, anchors) lives in the core BrdEditState; `view` is the same
     * BrdView the core mutates, not a copy. */
    let core: UnsafeMutablePointer<BrdEditState>
    var view: BrdView {
        get { core.pointee.view }
        set { core.pointee.view = newValue }
    }
    var dirty: Bool { dirtyState.dirty }
    var sharedDirty: DocumentDirty { dirtyState }

    var anchorRow: Int32 = 0
    var anchorCol: Int32 = 0
    var blockAnchorRow: Int32 = 0
    var blockAnchorCell: Int32 = 0
    var blockStarted = false
    var goalCell: Int32 = 0

    /* Viewport in cells/rows, refreshed by the view. Movement and the
     * wrap layout read it; the headless tests pass the same values
     * through finishCaret/move. */
    var viewportRows = 0
    var viewportCells = 0

    var wrapEnabled = false
    var wrapLayout: OpaquePointer?
    var wrapDocId: UInt32 = 0
    var wrapScanDone = true

    /* Fired for every applied edit step. The split sibling maps its caret
     * and selection through the same BrdEditInfo; the pointer is valid
     * only for the duration of the call (chain pointers included). */
    var onEdit: ((UnsafePointer<BrdEditInfo>) -> Void)?

    /* Core notifications: the caret moved inside the core machine, or an
     * edit transaction has to reach the sibling panes. */
    var onCaret: (() -> Void)?
    var onDocNote: ((UnsafePointer<BrdEditNote>) -> Void)?

    func handleCoreCaret() {
        onCaret?()
    }

    func handleCoreNote(_ note: UnsafePointer<BrdEditNote>) {
        onDocNote?(note)
    }

    init(doc: UnsafeMutablePointer<BrdDoc>,
         dirtyState: DocumentDirty = DocumentDirty()) {
        self.doc = doc
        self.dirtyState = dirtyState
        core = UnsafeMutablePointer<BrdEditState>.allocate(capacity: 1)
        var env = BrdEditEnv()
        env.ud = Unmanaged.passUnretained(self).toOpaque()
        env.on_caret = macEditOnCaret
        env.on_doc_note = macEditOnDocNote
        brd_edit_state_init(core, doc, &env)
        brd_edit_set_focus(core, false)
        brd_edit_set_highlight_brackets(core, false)
        brd_edit_set_clip_eol(core, BRD_EOL_LF)
        goalOfCaret()
    }

    deinit {
        brd_edit_state_close(core)
        core.deallocate()
        if let wrap = wrapLayout { brd_wrap_destroy(wrap) }
    }

    func setFocused(_ on: Bool) {
        brd_edit_set_focus(core, on)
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
        return cellOf(row: view.caret_row, col: view.caret_col)
    }

    /* Byte column -> cell, resolving through the wrap breaks first: an
     * exact multi-row line maps inside the target visual row, so a deep
     * column does not rescan the line prefix. */
    func cellOf(row: Int32, col: Int32) -> Int32 {
        var cell: UInt32 = 0
        if wrapEnabled, let wrap = wrapLayout,
           brd_wrap_byte_cell(wrap, doc, row, UInt32(max(0, col)), &cell) {
            return Int32(cell)
        }
        return Int32(brd_grid_cell_of_col(doc, row, UInt32(max(0, col))))
    }

    /* Cell -> byte column, through the wrap breaks when they are exact.
     * nil means the cell is not resolvable right now (a stale mega-line
     * map): callers keep the current column instead of assuming EOL. */
    func colOfCellWrapped(row: Int32, cell: UInt32) -> UInt32? {
        var col: UInt32 = 0
        if wrapEnabled, let wrap = wrapLayout,
           brd_wrap_cell_col(wrap, doc, row, cell, &col) {
            return col
        }
        let c = brd_grid_col_of_cell(doc, row, Int32(cell))
        return c == UInt32.max ? nil : c
    }

    var totalRows: Int {
        if wrapEnabled, let wrap = wrapLayout {
            let total = brd_wrap_total_rows(wrap)
            return total > UInt64(Int.max) ? Int.max : Int(total)
        }
        return Int(lineCount)
    }

    var wrapWidthCells: Int {
        guard wrapEnabled, let wrap = wrapLayout else { return 0 }
        return Int(brd_wrap_width(wrap))
    }

    var wasGroupOpen = false
    let snapshotBytes = 52

    /* Active IME composition: the document byte range that holds the
     * marked text. The text lives in the document so layout, wrap and the
     * scans see it; the range lets the input client replace it. */
    struct MarkedTextRange {
        var row0: Int32
        var col0: Int32
        var row1: Int32
        var col1: Int32
        /* Document byte offset of row0's line start; composition edits
         * never move it, so the input client keeps O(1) queries. */
        var base: Int
    }
    var markedText: MarkedTextRange?
    /* History position at the composition start; cancel reverts this
     * group and discards its redo tail. */
    var compositionMark: Int32 = 0

    /* Cached document byte offset of a line start. The input client's
     * coordinate space is byte offsets; composition edits seed the cache
     * at their own row, other edits fall back to a walk from row 0. */
    var textAnchorRow: Int32 = 0
    var textAnchorByte: Int = 0
    var textAnchorVersion: UInt32 = 0

    /* MARK: - Caret */

    func goalOfCaret() {
        if wrapEnabled, let wr = wrapRow(caretVisualRow()) {
            /* A wrapped row keeps an offset inside its own cell window:
             * the next row starts a new line of screen columns. */
            goalCell = max(0, caretCell() - Int32(wr.start_cell))
        } else {
            goalCell = caretCell()
        }
    }

    @discardableResult
    func setCaret(row: Int32, col: UInt32, updateGoal: Bool) -> Bool {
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

    func colOfCell(row: Int32, cell: Int32) -> UInt32? {
        colOfCellWrapped(row: row, cell: UInt32(max(0, cell)))
    }

    private static let gridMarkCells: UInt32 = 65536

    /* Whole-line cell count with the long-line budget: a stale mega line
     * may refuse instead of walking every cluster. */
    func lineCellsBounded(_ row: Int32) -> Int32? {
        var cells: UInt32 = 0
        guard brd_grid_line_cells_bounded(doc, row, Self.gridMarkCells,
                                          &cells) else { return nil }
        return Int32(min(cells, UInt32(Int32.max)))
    }

    func lineCells(_ row: Int32) -> Int32 {
        if let cells = lineCellsBounded(row) { return cells }
        if row == view.caret_row && view.caret_cell >= 0 {
            return max(0, view.caret_cell - view.caret_voff)
        }
        let col = brd_grid_cell_of_col(doc, row, brd_doc_line_len(doc, row))
        return Int32(min(col, UInt32(Int32.max)))
    }

    /* Known byte column, line start, or the goal-anchored window; nil when
     * a stale mega-line map cannot resolve the cell. */
    private func resolvedCol(row r: Int32, cell c: Int32, byteCol: Int32,
                             len: Int32) -> Int32? {
        if byteCol >= 0 && byteCol <= len { return byteCol }
        if c == 0 { return 0 }
        guard let col = colOfCell(row: r, cell: c) else { return nil }
        return Int32(min(col, UInt32(Int32.max)))
    }

    /* Cell-first caret: inside a tab/wide cluster the exact cell is kept
     * while vspace is on; past EOL it becomes a virtual position. The
     * stale count of a mega line is unknown, not zero: such a position is
     * placed from a known byte column or the goal window, never by
     * pretending the cell is past EOL. */
    @discardableResult
    func setCaretCell(row: Int32, cell: Int32, byteCol: Int32,
                              updateGoal: Bool,
                              forceCell: Bool = false) -> Bool {
        let last = max(0, lineCount - 1)
        let r = min(max(0, row), last)
        let len = Int32(brd_doc_line_len(doc, r))
        let c = max(0, cell)
        let knownCells = lineCellsBounded(r)
        let keepCell = (view.vspace || forceCell) && !wrapEnabled

        if let cells = knownCells, c < cells {
            guard let col = resolvedCol(row: r, cell: c, byteCol: byteCol,
                                        len: len) else { return false }
            if !keepCell {
                return setCaret(row: r, col: UInt32(max(0, col)),
                                updateGoal: updateGoal)
            }
            view.caret_row = r
            view.caret_col = min(max(0, col), len)
            view.caret_cell = c
            view.caret_voff = 0
            view.caret_affinity = 0
            if updateGoal { goalOfCaret() }
            return true
        }

        if let cells = knownCells {
            var col = byteCol
            if col < 0 || col > len { col = len }
            view.caret_row = r
            view.caret_col = col
            view.caret_cell = c
            view.caret_voff = c > cells ? c - cells : 0
            view.caret_affinity = 0
            if updateGoal { goalOfCaret() }
            return true
        }

        guard let col = resolvedCol(row: r, cell: c, byteCol: byteCol,
                                    len: len) else { return false }
        if !keepCell {
            return setCaret(row: r, col: UInt32(max(0, col)),
                            updateGoal: updateGoal)
        }
        view.caret_row = r
        view.caret_col = min(max(0, col), len)
        view.caret_cell = c
        view.caret_voff = 0
        view.caret_affinity = 0
        if updateGoal { goalOfCaret() }
        return true
    }

    var canCopy: Bool {
        guard view.has_selection else { return false }
        if view.sel_mode == BRD_SEL_BLOCK {
            return view.blk_c1 > view.blk_c0
        }
        return true
    }

    var overwriteEnabled: Bool { view.overwrite }

    @discardableResult
    func toggleOverwrite() -> Bool {
        view.overwrite.toggle()
        return view.overwrite
    }

    func setOverwrite(_ on: Bool) { view.overwrite = on }

    var caretIsVirtual: Bool {
        view.vspace && !wrapEnabled && view.caret_cell >= 0
            && view.caret_voff > 0
    }

    func virtualPad() -> Int {
        if view.caret_voff > 0 { return Int(view.caret_voff) }
        guard view.caret_cell >= 0 else { return 0 }
        return max(0, Int(view.caret_cell) - Int(lineCells(view.caret_row)))
    }

    /* MARK: - Scrolling */

    /* Windows reveal rules: settle one column short of the last visible
     * cell so the caret never sits on the edge. With wrap the units are
     * visual rows and row-local cells. */
    func ensureVisible(rows: Int, cells: Int) {
        guard rows > 0, cells > 0 else { return }
        if wrapEnabled {
            let visual = caretVisualRow()
            if visual < Int(view.v_scroll) {
                view.v_scroll = Int32(visual)
            } else if visual >= Int(view.v_scroll) + rows {
                view.v_scroll = Int32(visual - rows + 1)
            }
            if let wr = wrapRow(visual) {
                let local = Int(caretCell()) - Int(wr.start_cell)
                if local < Int(view.h_scroll) {
                    view.h_scroll = Int32(max(0, local))
                } else if local >= Int(view.h_scroll) + cells - 1 {
                    view.h_scroll = Int32(max(0, local - cells + 2))
                }
                let maxH = max(0, wrapWidthCells - cells)
                view.h_scroll = Int32(min(max(0, Int(view.h_scroll)), maxH))
            }
            return
        }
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
        let maxV = EditGeometry.maxScrollV(rows: totalRows, visibleRows: rows)
        let maxH: Int
        if wrapEnabled {
            maxH = max(0, wrapWidthCells - cells)
        } else {
            var maxCells = Int(doc.pointee.max_cells)
            if (view.vspace || view.sel_mode == BRD_SEL_BLOCK)
                && view.caret_cell >= 0 {
                maxCells = max(maxCells, Int(view.caret_cell) + 1)
            }
            maxH = EditGeometry.maxScrollH(maxCells: maxCells,
                                           visibleCells: cells)
        }
        view.v_scroll = Int32(min(max(0, Int(view.v_scroll)), maxV))
        view.h_scroll = Int32(min(max(0, Int(view.h_scroll)), maxH))
    }

    func finishCaret(rows: Int, cells: Int) {
        syncWrap(widthCells: cells, visibleRows: rows)
        clampScroll(rows: rows, cells: cells)
        ensureVisible(rows: rows, cells: cells)
    }

    /* MARK: - Dirty flag */

    /* Windows rule: dirty is a stored flag. Before the first save it
     * mirrors the history depth (undo back to the load point cleans it);
     * after it, any edit or history step keeps the document dirty until
     * the next save. */
    func noteSaved() {
        dirtyState.savedOnce = true
        dirtyState.dirty = false
    }

    func refreshDirty() {
        dirtyState.dirty = dirtyState.savedOnce ? true : doc.pointee.hist.pos > 0
    }
}
