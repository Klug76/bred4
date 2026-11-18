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

final class EditState {
    enum Move {
        case left, right, wordLeft, wordRight
        case lineUp, lineDown, lineStart, lineEnd
        case documentStart, documentEnd, pageUp, pageDown
    }

    private let doc: UnsafeMutablePointer<BrdDoc>
    private let dirtyState: DocumentDirty
    private(set) var view = BrdView()
    var dirty: Bool { dirtyState.dirty }
    var sharedDirty: DocumentDirty { dirtyState }

    private var anchorRow: Int32 = 0
    private var anchorCol: Int32 = 0
    private var blockAnchorRow: Int32 = 0
    private var blockAnchorCell: Int32 = 0
    private var blockStarted = false
    private var goalCell: Int32 = 0

    /* Viewport in cells/rows, refreshed by the view. Movement and the
     * wrap layout read it; the headless tests pass the same values
     * through finishCaret/move. */
    private var viewportRows = 0
    private var viewportCells = 0

    private(set) var wrapEnabled = false
    private var wrapLayout: OpaquePointer?
    private var wrapDocId: UInt32 = 0
    private var wrapScanDone = true

    /* Fired for every applied edit step. The split sibling maps its caret
     * and selection through the same BrdEditInfo; the pointer is valid
     * only for the duration of the call (chain pointers included). */
    var onEdit: ((UnsafePointer<BrdEditInfo>) -> Void)?

    init(doc: UnsafeMutablePointer<BrdDoc>,
         dirtyState: DocumentDirty = DocumentDirty()) {
        self.doc = doc
        self.dirtyState = dirtyState
        view.doc = doc
        view.sel_mode = BRD_SEL_NONE
        view.has_selection = false
        view.caret_cell = -1
        view.caret_voff = 0
        goalOfCaret()
    }

    deinit {
        if let wrap = wrapLayout { brd_wrap_destroy(wrap) }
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

    /* Cell -> byte column, through the wrap breaks when they are exact. */
    private func colOfCellWrapped(row: Int32, cell: UInt32) -> UInt32 {
        var col: UInt32 = 0
        if wrapEnabled, let wrap = wrapLayout,
           brd_wrap_cell_col(wrap, doc, row, cell, &col) {
            return col
        }
        let c = brd_grid_col_of_cell(doc, row, Int32(cell))
        return c == UInt32.max ? brd_doc_line_len(doc, row) : c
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

    private var affinity: BrdWrapAffinity {
        view.caret_affinity == 1 ? BRD_WRAP_AFFINITY_END
                                 : BRD_WRAP_AFFINITY_START
    }

    /* MARK: - Wrap layout */

    /* Toggle soft wrap. The layout keeps its measured rows while wrap is
     * off; re-enabling resets it to estimates, which the viewport measure
     * and the background scan refine. */
    func setWrap(_ on: Bool) {
        guard on != wrapEnabled else { return }
        if on { dropBlock() }
        if on && view.vspace && view.caret_cell >= 0 {
            setCaret(row: view.caret_row,
                     col: UInt32(max(0, view.caret_col)), updateGoal: true)
        }
        if on {
            let logicalTop = Int32(max(0, view.v_scroll))
            if let wrap = wrapLayout {
                _ = brd_wrap_reset(wrap, lineCount)
                brd_wrap_note_version(wrap, doc.pointee.content_version)
                wrapDocId = doc.pointee.doc_id
                wrapScanDone = false
            }
            wrapEnabled = true
            view.wrap = true
            view.wrap_state = wrapLayout
            view.h_scroll = 0
            syncWrap(widthCells: viewportCells, visibleRows: viewportRows)
            /* v_scroll switches units: keep the top logical line. */
            if logicalTop > 0, let wrap = wrapLayout {
                let first = brd_wrap_line_first_row(wrap, logicalTop)
                view.v_scroll = Int32(min(first, UInt64(Int32.max)))
            }
            goalOfCaret()
        } else {
            /* The top visual row maps back to its logical line. */
            if let top = wrapRow(Int(view.v_scroll)) {
                view.v_scroll = top.line
            }
            wrapEnabled = false
            view.wrap = false
            view.wrap_state = nil
            view.caret_affinity = 0
            view.h_scroll = 0
            goalOfCaret()
        }
    }

    /* Bring the layout in line with the document shape and pane width.
     * The width is the pane's text cells floored at the wrap minimum, so
     * a wrapped row always has room for at least one cluster. */
    func syncWrap(widthCells: Int, visibleRows: Int) {
        viewportCells = max(0, widthCells)
        viewportRows = max(0, visibleRows)
        guard wrapEnabled else { return }

        let wrap: OpaquePointer
        if let existing = wrapLayout {
            wrap = existing
        } else if let created = brd_wrap_create() {
            wrapLayout = created
            wrap = created
            _ = brd_wrap_reset(wrap, lineCount)
            brd_wrap_note_version(wrap, doc.pointee.content_version)
            wrapDocId = doc.pointee.doc_id
            wrapScanDone = false
        } else {
            wrapEnabled = false
            view.wrap = false
            view.wrap_state = nil
            return
        }

        let tab = doc.pointee.tab_size
        if brd_wrap_tab_size(wrap) != tab {
            _ = brd_wrap_set_tab_size(wrap, lineCount, tab)
            brd_wrap_note_version(wrap, doc.pointee.content_version)
            wrapScanDone = false
        }

        if wrapDocId != doc.pointee.doc_id
            || brd_wrap_line_count(wrap) != lineCount
            || brd_wrap_content_version(wrap) != doc.pointee.content_version {
            /* A shape change drops every break; pin the top line while the
             * estimates converge instead of jumping to the caret line. */
            let top = view.v_scroll > 0
                ? wrapRow(Int(view.v_scroll)) : nil
            _ = brd_wrap_reset(wrap, lineCount)
            brd_wrap_note_version(wrap, doc.pointee.content_version)
            wrapDocId = doc.pointee.doc_id
            wrapScanDone = false
            if let top = top {
                let first = brd_wrap_line_first_row(wrap, top.line)
                let target = first + UInt64(top.row)
                view.v_scroll = Int32(min(target, UInt64(Int32.max)))
            } else {
                view.v_scroll = 0
            }
        }

        let width = UInt32(max(16, viewportCells))
        if brd_wrap_width(wrap) != width {
            var top = BrdWrapRow()
            let haveTop = view.v_scroll > 0
                && brd_wrap_visual_to_row(wrap, doc, Int64(view.v_scroll), &top)
            if brd_wrap_set_width(wrap, lineCount, width) {
                brd_wrap_note_version(wrap, doc.pointee.content_version)
                wrapScanDone = false
                if haveTop {
                    let row = brd_wrap_row_of_cell(wrap, doc, top.line,
                                                   top.start_cell,
                                                   BRD_WRAP_AFFINITY_START)
                    let first = brd_wrap_line_first_row(wrap, top.line)
                    let target = first + UInt64(row)
                    view.v_scroll = Int32(min(target, UInt64(Int32.max)))
                }
            }
        }

        view.wrap = true
        view.wrap_state = wrap
        measureViewport()
    }

    private func measureViewport() {
        guard wrapEnabled, let wrap = wrapLayout, viewportRows > 0 else { return }
        for k in 0..<viewportRows {
            var wr = BrdWrapRow()
            if !brd_wrap_visual_to_row(wrap, doc,
                                       Int64(view.v_scroll) + Int64(k), &wr) {
                break
            }
        }
    }

    /* One bounded background refinement pass; the view timer calls this
     * while the layout still holds estimates. Mirrors the Win32 budget:
     * 64 lines / 8192 clusters per step, repeated until the wall-clock
     * budget is spent. */
    @discardableResult
    func wrapScanStep(budget: TimeInterval = 0.002) -> Bool {
        guard wrapEnabled, !wrapScanDone, let wrap = wrapLayout else {
            return false
        }
        if wrapDocId != doc.pointee.doc_id
            || brd_wrap_line_count(wrap) != lineCount
            || brd_wrap_content_version(wrap) != doc.pointee.content_version {
            syncWrap(widthCells: viewportCells, visibleRows: viewportRows)
            return true
        }
        let start = ProcessInfo.processInfo.systemUptime
        while true {
            var done = false
            guard brd_wrap_scan_step(wrap, doc, 64, 8192, &done) else { break }
            if done {
                wrapScanDone = true
                break
            }
            if ProcessInfo.processInfo.systemUptime - start >= budget { break }
        }
        measureViewport()
        return true
    }

    private var wrapCaretCell: UInt32 {
        if view.caret_cell >= 0 { return UInt32(max(0, view.caret_cell)) }
        return UInt32(max(0, cellOf(row: view.caret_row, col: view.caret_col)))
    }

    func visualRow(ofRow row: Int32, col: UInt32) -> Int? {
        guard wrapEnabled, let wrap = wrapLayout else { return nil }
        let vr = brd_wrap_cell_to_visual(wrap, doc, row, col,
                                         BRD_WRAP_AFFINITY_START)
        return vr > UInt64(Int.max) ? Int.max : Int(vr)
    }

    func caretVisualRow() -> Int {
        guard wrapEnabled, let wrap = wrapLayout else { return Int(view.caret_row) }
        let vr = brd_wrap_cell_to_visual(wrap, doc, view.caret_row,
                                         wrapCaretCell, affinity)
        return vr > UInt64(Int.max) ? Int.max : Int(vr)
    }

    var wrapScanPending: Bool { wrapEnabled && !wrapScanDone }

    func wrapRow(_ visualRow: Int) -> BrdWrapRow? {
        guard wrapEnabled, let wrap = wrapLayout else { return nil }
        var wr = BrdWrapRow()
        guard brd_wrap_visual_to_row(wrap, doc, Int64(visualRow), &wr) else {
            return nil
        }
        return wr
    }

    /* The top visible content, used to hold the viewport still while the
     * background scan turns estimates of the lines above it into rows. */
    struct WrapTopAnchor {
        var line: Int32
        var row: UInt32
    }

    func captureWrapTopAnchor() -> WrapTopAnchor? {
        guard wrapEnabled, let top = wrapRow(Int(view.v_scroll)) else {
            return nil
        }
        return WrapTopAnchor(line: top.line, row: top.row)
    }

    func applyWrapTopAnchor(_ anchor: WrapTopAnchor) {
        guard wrapEnabled, let wrap = wrapLayout else { return }
        let first = brd_wrap_line_first_row(wrap, anchor.line)
        let target = first + UInt64(anchor.row)
        view.v_scroll = Int32(min(target, UInt64(Int32.max)))
    }

    /* MARK: - Caret */

    private func goalOfCaret() {
        if wrapEnabled, let wr = wrapRow(caretVisualRow()) {
            /* A wrapped row keeps an offset inside its own cell window:
             * the next row starts a new line of screen columns. */
            goalCell = max(0, caretCell() - Int32(wr.start_cell))
        } else {
            goalCell = caretCell()
        }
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
        colOfCellWrapped(row: row, cell: UInt32(max(0, cell)))
    }

    private static let gridMarkCells: UInt32 = 65536

    /* Whole-line cell count with the long-line budget: a stale mega line
     * may refuse instead of walking every cluster. */
    private func lineCellsBounded(_ row: Int32) -> Int32? {
        var cells: UInt32 = 0
        guard brd_grid_line_cells_bounded(doc, row, Self.gridMarkCells,
                                          &cells) else { return nil }
        return Int32(min(cells, UInt32(Int32.max)))
    }

    private func lineCells(_ row: Int32) -> Int32 {
        if let cells = lineCellsBounded(row) { return cells }
        if row == view.caret_row && view.caret_cell >= 0 {
            return max(0, view.caret_cell - view.caret_voff)
        }
        let col = brd_grid_cell_of_col(doc, row, brd_doc_line_len(doc, row))
        return Int32(min(col, UInt32(Int32.max)))
    }

    /* Cell-first caret: inside a tab/wide cluster the exact cell is kept
     * while vspace is on; past EOL it becomes a virtual position. */
    @discardableResult
    private func setCaretCell(row: Int32, cell: Int32, byteCol: Int32,
                              updateGoal: Bool,
                              forceCell: Bool = false) -> Bool {
        let last = max(0, lineCount - 1)
        let r = min(max(0, row), last)
        let len = Int32(brd_doc_line_len(doc, r))
        let c = max(0, cell)

        var cells: Int32
        if let bounded = lineCellsBounded(r) {
            cells = bounded
        } else if r == view.caret_row && view.caret_cell >= 0 {
            cells = max(0, view.caret_cell - view.caret_voff)
        } else if byteCol >= 0 && byteCol < len {
            cells = c + 1
        } else {
            cells = c
        }

        let keepCell = (view.vspace || forceCell) && !wrapEnabled
        if c < cells {
            if !keepCell {
                let col = (byteCol >= 0 && byteCol <= len)
                    ? byteCol : Int32(colOfCell(row: r, cell: c))
                return setCaret(row: r, col: UInt32(max(0, col)),
                                updateGoal: updateGoal)
            }
            var col = byteCol
            if col < 0 || col > len {
                col = Int32(colOfCell(row: r, cell: c))
            }
            view.caret_row = r
            view.caret_col = min(max(0, col), len)
            view.caret_cell = c
            view.caret_voff = 0
            view.caret_affinity = 0
            if updateGoal { goalOfCaret() }
            return true
        }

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

    var vspaceEnabled: Bool { view.vspace }

    func setVspace(_ on: Bool) {
        guard view.vspace != on else { return }
        view.vspace = on
        if !on && view.caret_cell >= 0
            && view.sel_mode != BRD_SEL_BLOCK {
            setCaret(row: view.caret_row,
                     col: UInt32(max(0, view.caret_col)), updateGoal: true)
        }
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

    private var caretIsVirtual: Bool {
        view.vspace && !wrapEnabled && view.caret_cell >= 0
            && view.caret_voff > 0
    }

    private func virtualPad() -> Int {
        if view.caret_voff > 0 { return Int(view.caret_voff) }
        guard view.caret_cell >= 0 else { return 0 }
        return max(0, Int(view.caret_cell) - Int(lineCells(view.caret_row)))
    }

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
        view.caret_affinity = (cell == Int64(wr.end_cell)
                               && wr.end_cell > wr.start_cell) ? 1 : 0
        return (wr.line, colOfCellWrapped(row: wr.line, cell: UInt32(cell)),
                boundJump)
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
            view.caret_affinity = (absCell >= Int(wr.end_cell)
                                   && wr.end_cell > wr.start_cell) ? 1 : 0
            return setCaret(row: wr.line,
                            col: colOfCellWrapped(row: wr.line,
                                                  cell: UInt32(absCell)),
                            updateGoal: updateGoal)
        }
        let target = min(max(0, scrollRow), max(0, lineCount - 1))
        if view.vspace {
            let c = max(0, cell)
            if c >= lineCells(target) {
                return setCaretCell(row: target, cell: c,
                                    byteCol: Int32(brd_doc_line_len(doc, target)),
                                    updateGoal: updateGoal)
            }
            let col = colOfCell(row: target, cell: c)
            return setCaretCell(row: target, cell: c,
                                byteCol: Int32(col), updateGoal: updateGoal)
        }
        return setCaret(row: target, col: colOfCell(row: target, cell: cell),
                        updateGoal: updateGoal)
    }

    private func collapseSelection(toStart: Bool) {
        guard view.has_selection, view.sel_mode == BRD_SEL_STREAM else { return }
        let row = toStart ? view.sel_row0 : view.sel_row1
        let col = toStart ? view.sel_col0 : view.sel_col1
        brd_view_clear_selection(&view)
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
                    } else {
                        col = colOfCell(row: row, cell: goalCell)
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
                } else {
                    col = colOfCell(row: row, cell: goalCell)
                }
            }
        case .lineStart:
            if wrapEnabled, let wr = wrapRow(caretVisualRow()) {
                view.caret_affinity = 0
                row = wr.line
                col = colOfCellWrapped(row: wr.line, cell: wr.start_cell)
            } else {
                col = 0
            }
        case .lineEnd:
            if wrapEnabled, let wr = wrapRow(caretVisualRow()) {
                view.caret_affinity = wr.end_cell > wr.start_cell ? 1 : 0
                row = wr.line
                col = colOfCellWrapped(row: wr.line, cell: wr.end_cell)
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
            let byte = colOfCell(row: row, cell: tc)
            setCaretCell(row: row, cell: tc, byteCol: Int32(byte),
                         updateGoal: !vertical)
        } else {
            setCaret(row: row, col: col, updateGoal: !vertical)
        }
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
        if blockStarted || view.sel_mode == BRD_SEL_BLOCK { dropBlock() }
        placeCaret(scrollRow: row, cell: cell, updateGoal: true)
        brd_view_clear_selection(&view)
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
        brd_view_set_stream(&view, anchorRow, anchorCol,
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
        brd_view_set_stream(&view, 0, 0, last, len)
        goalOfCaret()
        return true
    }

    /* MARK: - Block selection */

    private var blockActive: Bool {
        view.sel_mode == BRD_SEL_BLOCK && view.has_selection
    }

    private func blockIsAxis() -> Bool {
        blockActive && view.blk_c0 == view.blk_c1
            && view.blk_r0 < view.blk_r1
    }

    /* Cell -> byte column without a whole-line walk (the same midpoint
     * rule as brd_grid_col_of_cell, with the bounded scalar deciding the
     * past-EOL case). */
    private func blockColOfCell(row: Int32, cell: Int32) -> UInt32 {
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

    private func blockSetActive(row: Int32, cell: Int32) {
        let last = max(0, lineCount - 1)
        let r = min(max(0, row), last)
        let c = max(0, cell)
        _ = setCaretCell(row: r, cell: c, byteCol: -1,
                         updateGoal: true, forceCell: true)
        brd_view_set_block(&view, blockAnchorRow, blockAnchorCell, r, c)
        if !view.has_selection {
            /* A degenerate block is still a cell-first caret. */
            view.sel_mode = BRD_SEL_NONE
        }
    }

    /* Alt+Shift+arrows: start a block at the caret, then move its active
     * corner by cells/rows. Under wrap the block is unavailable. */
    @discardableResult
    func blockMove(_ cmd: Move) -> Bool {
        guard !wrapEnabled else { return false }
        var row = view.caret_row
        var cell = caretCell()
        if !blockActive {
            blockAnchorRow = row
            blockAnchorCell = cell
        }
        blockStarted = true
        switch cmd {
        case .left: cell -= 1
        case .right: cell += 1
        case .lineUp: row -= 1
        case .lineDown: row += 1
        default: return false
        }
        blockSetActive(row: row, cell: cell)
        return true
    }

    @discardableResult
    func blockPage(up: Bool, rows: Int) -> Bool {
        guard !wrapEnabled, rows > 0 else { return false }
        var row = view.caret_row
        let cell = caretCell()
        if !blockActive {
            blockAnchorRow = row
            blockAnchorCell = cell
        }
        blockStarted = true
        row += up ? -Int32(rows) : Int32(rows)
        blockSetActive(row: row, cell: cell)
        return true
    }

    @discardableResult
    func beginBlock(row: Int32, cell: Int32) -> Bool {
        guard !wrapEnabled else { return false }
        blockAnchorRow = min(max(0, row), max(0, lineCount - 1))
        blockAnchorCell = max(0, cell)
        blockStarted = true
        blockSetActive(row: blockAnchorRow, cell: blockAnchorCell)
        return true
    }

    @discardableResult
    func extendBlock(row: Int32, cell: Int32) -> Bool {
        guard blockActive || blockStarted else { return false }
        blockSetActive(row: row, cell: cell)
        return true
    }

    /* Leave BLOCK for a plain caret, keeping the active corner's cell
     * when virtual space is on and clamping to the line otherwise. */
    private func dropBlock() {
        let wasBlock = view.sel_mode == BRD_SEL_BLOCK
        blockStarted = false
        guard wasBlock else { return }
        let row = view.caret_row
        let cell = view.caret_cell >= 0 ? view.caret_cell : caretCell()
        brd_view_clear_selection(&view)
        if view.vspace && !wrapEnabled {
            _ = setCaretCell(row: row, cell: cell, byteCol: -1,
                             updateGoal: true)
        } else {
            let col = blockColOfCell(row: row, cell: cell)
            setCaret(row: row, col: col, updateGoal: true)
        }
    }

    /* MARK: - Clipboard */

    /* Stream selection as plain text: logical lines joined with "\n".
     * Internal byte escapes decode to U+FFFD; tabs stay tabs. */
    func selectedText() -> String? {
        if view.has_selection && view.sel_mode == BRD_SEL_BLOCK {
            return blockText()
        }
        guard view.has_selection, view.sel_mode == BRD_SEL_STREAM else {
            return nil
        }
        let r0 = view.sel_row0
        let r1 = view.sel_row1
        if r0 == r1 {
            return lineSlice(row: r0, from: view.sel_col0, to: view.sel_col1)
        }
        var out = lineSlice(row: r0, from: view.sel_col0,
                            to: Int32(brd_doc_line_len(doc, r0)))
        out += "\n"
        var row = r0 + 1
        while row < r1 {
            out += lineSlice(row: row, from: 0,
                             to: Int32(brd_doc_line_len(doc, row)))
            out += "\n"
            row += 1
        }
        out += lineSlice(row: r1, from: 0, to: view.sel_col1)
        return out
    }

    /* Block copy: cells [c0, c1) of every row. A full tab stays a tab;
     * a tab or wide glyph cut by the rectangle turns into spaces. Short
     * rows are padded only when virtual space is on. */
    private func blockText() -> String? {
        guard blockActive else { return nil }
        let c0 = view.blk_c0
        let c1 = view.blk_c1
        if c1 <= c0 { return "" }
        var rows: [String] = []
        var row = view.blk_r0
        while row <= view.blk_r1 {
            rows.append(blockRowText(row: row, c0: c0, c1: c1))
            row += 1
        }
        return rows.joined(separator: "\n")
    }

    private func blockRowText(row: Int32, c0: Int32, c1: Int32) -> String {
        let startCell = max(0, c0)
        let endCell = max(startCell, c1)
        guard endCell > startCell else { return "" }
        let knownCells = lineCellsBounded(row)
        if let cells = knownCells, startCell >= cells {
            return view.vspace
                ? String(repeating: " ", count: Int(endCell - startCell)) : ""
        }
        let stop = knownCells.map { min(endCell, $0) } ?? endCell
        var out = [UInt8]()
        out.reserveCapacity(Int(stop - startCell))

        guard let deriv = brd_grid_ensure_map(doc, row, UInt32(startCell),
                                              UInt32(max(1, stop - startCell))) else {
            let lb = brd_doc_line_bytes(doc, row)
            if let ptr = lb.ptr {
                let b0 = brd_grid_col_of_cell(doc, row, startCell)
                let b1 = brd_grid_col_of_cell(doc, row, stop)
                if b1 > b0 {
                    out.append(contentsOf:
                        UnsafeBufferPointer(start: ptr + Int(b0),
                                            count: Int(b1 - b0)))
                }
            }
            let cells = knownCells ?? lineCells(row)
            if view.vspace && endCell > cells {
                out.append(contentsOf: [UInt8](repeating: 0x20,
                                               count: Int(endCell - cells)))
            }
            return String(decoding: out, as: UTF8.self)
        }

        let lb = brd_doc_line_bytes(doc, row)
        var cell = startCell
        if let clusters = deriv.pointee.clusters, let ptr = lb.ptr {
            for i in 0..<Int(deriv.pointee.count) {
                let cl = clusters[i]
                let clStart = Int32(cl.first_cell)
                let clEnd = clStart + Int32(cl.cells)
                let cs = max(clStart, startCell)
                let ce = min(clEnd, stop)
                if ce <= cs { continue }
                if cs == clStart && ce == clEnd {
                    if cl.kind == UInt8(BRD_CLUSTER_TAB) {
                        out.append(0x09)
                    } else {
                        out.append(contentsOf:
                            UnsafeBufferPointer(start: ptr + Int(cl.byte_off),
                                                count: Int(cl.byte_len)))
                    }
                } else {
                    out.append(contentsOf: [UInt8](repeating: 0x20,
                                                   count: Int(ce - cs)))
                }
                cell = ce
            }
        }
        if cell < stop && (knownCells != nil || view.vspace) {
            out.append(contentsOf: [UInt8](repeating: 0x20,
                                           count: Int(stop - cell)))
        }
        if view.vspace, let cells = knownCells {
            let from = max(cells, startCell)
            if endCell > from {
                out.append(contentsOf: [UInt8](repeating: 0x20,
                                               count: Int(endCell - from)))
            }
        }
        return String(decoding: out, as: UTF8.self)
    }

    private struct BlockSpan {
        var row: Int32
        var col: UInt32
        var oldLen: UInt32
        var newBytes: [UInt8]
    }

    private func blockSpaces(_ count: Int32) -> [UInt8] {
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

    private func blockBuildSpans(r0: Int32, r1: Int32, c0: Int32, c1: Int32,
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

    private func applySpansRaw(_ spans: [BlockSpan]) -> Bool {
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
    private func blockPasteFull(_ rows: [[UInt8]], activeRow: Int32) -> Bool {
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
        brd_view_clear_selection(&view)
        blockStarted = false
        let finalRow = activeRow + (activeRow - r0 + 1)
            * Int32(max(0, rows.count - 1))
        setCaret(row: finalRow, col: caretCol, updateGoal: true)
        closeReplaceGroup()
        var post = captureSnapshot()
        brd_doc_group_post_sel(doc, &post)
        return true
    }

    private func rowLeadingWhitespaceUntil(_ row: Int32, _ c1: Int32) -> Bool {
        var end = c1
        if let cells = lineCellsBounded(row) { end = min(end, cells) }
        if end <= 0 { return true }
        guard let deriv = brd_grid_ensure_map(doc, row, 0, UInt32(end)) else {
            return false
        }
        let lb = brd_doc_line_bytes(doc, row)
        guard let ptr = lb.ptr, let clusters = deriv.pointee.clusters else {
            return true
        }
        for i in 0..<Int(deriv.pointee.count) {
            let cl = clusters[i]
            let clEnd = Int32(cl.first_cell) + Int32(cl.cells)
            if Int32(cl.first_cell) >= end { break }
            if cl.kind == UInt8(BRD_CLUSTER_TAB) { continue }
            if clEnd > end { return false }
            for b in Int(cl.byte_off)..<Int(cl.byte_off + cl.byte_len) {
                if ptr[b] != 0x20 { return false }
            }
        }
        return true
    }

    private func blockRowsInIndentZone() -> Bool {
        var row = view.blk_r0
        while row <= view.blk_r1 {
            if !rowLeadingWhitespaceUntil(row, view.blk_c1) { return false }
            row += 1
        }
        return true
    }

    private func blockIndentZone(_ outdent: Bool) -> Bool {
        let r0 = view.blk_r0
        let r1 = view.blk_r1
        let n = Int(r1 - r0 + 1)
        let activeRow = view.caret_row
        let activeCell = view.caret_cell
        let cellsBefore = lineCellsBounded(activeRow) ?? 0
        var deltas = [Int8](repeating: 0, count: n)
        var ei = BrdEditInfo()
        openGroup()
        var ok = false
        deltas.withUnsafeMutableBufferPointer {
            ok = brd_doc_indent_range(doc, r0, r1, outdent,
                                      view.caret_row, view.caret_col,
                                      $0.baseAddress, &ei)
        }
        guard ok else {
            closeReplaceGroup()
            return false
        }
        noteEdit(ei)
        var cellDelta: Int32 = 0
        if !outdent {
            cellDelta = Int32(max(1, tabSize))
        } else if let after = lineCellsBounded(activeRow) {
            cellDelta = after - cellsBefore
        }
        let c0 = max(0, view.blk_c0 + cellDelta)
        let c1 = max(c0, view.blk_c1 + cellDelta)
        blockAnchorCell = max(0, blockAnchorCell + cellDelta)
        let active = max(0, activeCell + cellDelta)
        brd_view_set_block(&view, r0, c0, r1, c1)
        blockStarted = true
        _ = setCaretCell(row: activeRow, cell: active,
                         byteCol: Int32(blockColOfCell(row: activeRow,
                                                       cell: active)),
                         updateGoal: true, forceCell: true)
        closeReplaceGroup()
        var post = captureSnapshot()
        brd_doc_group_post_sel(doc, &post)
        return true
    }

    private func rowInWhitespaceRange(_ row: Int32, _ target: Int32,
                                      _ c0: Int32) -> Bool {
        if let cells = lineCellsBounded(row), target >= cells {
            return false
        }
        guard let deriv = brd_grid_ensure_map(doc, row, UInt32(target),
                                              UInt32(max(1, c0 - target)))
        else { return false }
        let lb = brd_doc_line_bytes(doc, row)
        guard let ptr = lb.ptr, let clusters = deriv.pointee.clusters else {
            return true
        }
        for i in 0..<Int(deriv.pointee.count) {
            let cl = clusters[i]
            let clStart = Int32(cl.first_cell)
            let clEnd = clStart + Int32(cl.cells)
            let cs = max(clStart, target)
            let ce = min(clEnd, c0)
            if ce <= cs { continue }
            if clStart >= c0 { break }
            if cl.kind == UInt8(BRD_CLUSTER_TAB) { continue }
            for b in Int(cl.byte_off)..<Int(cl.byte_off + cl.byte_len) {
                if ptr[b] != 0x20 { return false }
            }
        }
        return true
    }

    private func blockOutdentLeft() -> Bool {
        let c0 = view.blk_c0
        let tab = max(1, Int(tabSize))
        var step = Int(c0) % tab
        if step == 0 { step = tab }
        step = min(step, Int(c0))
        if step == 0 { return false }
        let target = c0 - Int32(step)

        var spans: [BlockSpan] = []
        var row = view.blk_r0
        while row <= view.blk_r1 {
            if rowInWhitespaceRange(row, target, c0) {
                _ = blockRowSpan(row: row, c0: target, c1: c0,
                                 replace: false, payload: [], spans: &spans)
            }
            row += 1
        }
        if spans.isEmpty { return false }

        let activeRow = view.caret_row
        let activeCell = view.caret_cell
        openGroup()
        guard applySpansRaw(spans) else {
            closeReplaceGroup()
            return false
        }
        let c0n = max(0, view.blk_c0 - Int32(step))
        let c1n = max(c0n, view.blk_c1 - Int32(step))
        blockAnchorCell = max(0, blockAnchorCell - Int32(step))
        let active = max(0, activeCell - Int32(step))
        brd_view_set_block(&view, view.blk_r0, c0n,
                           view.blk_r1, c1n)
        blockStarted = true
        _ = setCaretCell(row: activeRow, cell: active,
                         byteCol: Int32(blockColOfCell(row: activeRow,
                                                       cell: active)),
                         updateGoal: true, forceCell: true)
        closeReplaceGroup()
        var post = captureSnapshot()
        brd_doc_group_post_sel(doc, &post)
        return true
    }

    /* MARK: - Zero-width axis */

    var isBlockAxis: Bool { blockIsAxis() }
    var hasBlockSelection: Bool { blockActive }

    private func axisRowInsertSpan(row: Int32, cell: Int32,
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

    private func axisApply(_ spans: [BlockSpan], ends: [Int32]) -> Bool {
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
        brd_view_clear_selection(&view)
        if same {
            brd_view_set_block(&view, r0, activeEnd, r1, activeEnd)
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

    private func axisInsert(_ payload: [UInt8]) -> Bool {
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

    private func axisEnter() -> Bool {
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
            brd_view_clear_selection(&view)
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
        brd_view_clear_selection(&view)
        brd_view_set_block(&view, view.blk_r0, cell, view.blk_r1, cell)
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
        brd_view_clear_selection(&view)
        brd_view_set_block(&view, view.blk_r0, 0, view.blk_r1, 0)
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
                    brd_view_apply_edit_point(&view, &ei, &mrow, &mcol)
                }
            }
            if row == 0 { break }
            row -= 1
        }
        brd_view_clear_selection(&view)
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
                    brd_view_apply_edit_point(&view, &ei, &mrow, &mcol)
                }
            } else if row < lineCount - 1 {
                let len = Int32(brd_doc_line_len(doc, row))
                var ei = BrdEditInfo()
                if brd_doc_delete_fwd(doc, row, len, 1, &ei) {
                    noteEdit(ei)
                    brd_view_apply_edit_point(&view, &ei, &mrow, &mcol)
                }
            }
            if row == 0 { break }
            row -= 1
        }
        brd_view_clear_selection(&view)
        blockStarted = false
        setCaret(row: max(0, mrow), col: UInt32(max(0, mcol)),
                 updateGoal: true)
        closeReplaceGroup()
        var post = captureSnapshot()
        brd_doc_group_post_sel(doc, &post)
        return true
    }

    private func axisBackspace() -> Bool {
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
        brd_view_clear_selection(&view)
        brd_view_set_block(&view, view.blk_r0, target,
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

    private func axisDelete() -> Bool {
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
        brd_view_clear_selection(&view)
        brd_view_set_block(&view, view.blk_r0, cell, view.blk_r1, cell)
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

    /* Apply the per-row spans as one history entry, leave BLOCK and put
     * the caret on `caretCell` of the active row. */
    private func blockApplySpans(_ spans: [BlockSpan], activeRow: Int32,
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

        brd_view_clear_selection(&view)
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

    private func blockPayloadCells(_ payload: [UInt8]) -> Int32 {
        var cells: Int32 = 0
        var off = 0
        while off < payload.count {
            var cp: UInt32 = 0x20
            payload.withUnsafeBufferPointer {
                cp = brd_sesc_cp_at($0.baseAddress! + off,
                                    payload.count - off)
            }
            cells += Int32(max(1, brd_width_cells(cp)))
            let n = payload.withUnsafeBufferPointer {
                Int(brd_sesc_seq_len($0.baseAddress! + off,
                                     payload.count - off))
            }
            off += n > 0 ? n : 1
        }
        return cells
    }

    @discardableResult
    private func blockDelete() -> Bool {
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

    @discardableResult
    private func blockInsert(_ payload: [UInt8]) -> Bool {
        guard blockActive else { return false }
        if blockIsAxis() { return axisInsert(payload) }
        let c0 = view.blk_c0
        let activeRow = view.caret_row
        guard let spans = blockBuildSpans(r0: view.blk_r0, r1: view.blk_r1,
                                          c0: c0, c1: view.blk_c1,
                                          replace: true,
                                          payload: payload) else {
            return false
        }
        if spans.isEmpty {
            dropBlock()
            return false
        }
        return blockApplySpans(spans, activeRow: activeRow,
                               caretCell: c0 + blockPayloadCells(payload))
    }

    private func lineSlice(row: Int32, from: Int32, to: Int32) -> String {
        let bytes = brd_doc_line_bytes(doc, row)
        guard let ptr = bytes.ptr, bytes.len > 0 else { return "" }
        let start = max(0, min(Int(from), Int(bytes.len)))
        let end = max(start, min(Int(to), Int(bytes.len)))
        return String(decoding:
            UnsafeBufferPointer(start: ptr + start, count: end - start),
            as: UTF8.self)
    }

    /* External clipboard text as one insert_block: line breaks become rows
     * (never bytes inside a line), so a multi-line paste costs one history
     * record and one copy of the old tail. */
    @discardableResult
    func pasteText(_ text: String, column: Bool = false,
                   forceFull: Bool = false) -> Bool {
        var bytes = Array(text.utf8)
        if !bytes.isEmpty {
            var length = 0
            let raw = bytes.withUnsafeBufferPointer {
                brd_sesc_sanitize_external($0.baseAddress, $0.count, &length)
            }
            guard let raw = raw else { return false }
            bytes = Array(UnsafeBufferPointer(start: raw, count: length))
            free(raw)
        }

        if view.sel_mode == BRD_SEL_BLOCK {
            return blockPasteText(bytes, column: column,
                                  forceFull: forceFull)
        }
        if column {
            if bytes.isEmpty && !view.has_selection { return false }
            return columnPasteText(bytes, pasteSegments(bytes),
                                   hadSelection: view.has_selection)
        }
        if bytes.isEmpty && !view.has_selection { return false }

        let hadSelection = view.has_selection
        if view.overwrite && !hadSelection && !caretIsVirtual {
            return overwritePasteStream(bytes)
        }
        if !hadSelection && !bytes.isEmpty && caretIsVirtual {
            let pad = max(0, virtualPad())
            bytes.insert(contentsOf: [UInt8](repeating: 0x20, count: pad),
                         at: 0)
        }
        if hadSelection { openReplaceGroup() }
        var ok = true
        if hadSelection {
            var del = BrdEditInfo()
            ok = deleteSelectionRaw(&del)
        }
        if ok && !bytes.isEmpty {
            ok = insertPasteBlock(bytes)
        }
        closeReplaceGroup()
        if !ok { return false }
        return hadSelection || !bytes.isEmpty
    }

    private func pasteSegments(_ bytes: [UInt8]) -> [(off: Int, len: Int)] {
        var segments: [(off: Int, len: Int)] = []
        var i = 0
        while true {
            var end = i
            while end < bytes.count && bytes[end] != 0x0D && bytes[end] != 0x0A {
                end += 1
            }
            segments.append((i, end - i))
            if end >= bytes.count { break }
            i = end + ((bytes[end] == 0x0D && end + 1 < bytes.count
                        && bytes[end + 1] == 0x0A) ? 2 : 1)
        }
        return segments
    }

    private func overwritePasteStream(_ bytes: [UInt8]) -> Bool {
        let segments = pasteSegments(bytes)
        guard let first = segments.first else { return false }
        let row = view.caret_row
        let col = UInt32(max(0, view.caret_col))
        let len = brd_doc_line_len(doc, row)
        var end = col
        var off = first.off
        while off < first.off + first.len && end < len {
            let step = bytes.withUnsafeBufferPointer {
                Int(brd_sesc_seq_len($0.baseAddress! + off, bytes.count - off))
            }
            let n = step > 0 ? step : 1
            end += UInt32(n)
            off += n
        }
        if end > len { end = len }

        openGroup()
        if end > col {
            var del = BrdEditInfo()
            if !brd_doc_delete_range(doc, row, Int32(col),
                                     row, Int32(end), &del) {
                closeReplaceGroup()
                return false
            }
            noteEdit(del)
        }
        let ok = insertPasteBlock(bytes)
        closeReplaceGroup()
        if ok {
            var post = captureSnapshot()
            brd_doc_group_post_sel(doc, &post)
        }
        return ok
    }

    private func pasteCellsFrom(_ startCell: Int32, _ bytes: [UInt8],
                                _ off: Int, _ len: Int) -> Int32 {
        var cell = startCell
        var i = off
        let end = off + len
        let tab = max(1, Int32(tabSize))
        while i < end {
            var cp: UInt32 = 0x20
            bytes.withUnsafeBufferPointer {
                cp = brd_sesc_cp_at($0.baseAddress! + i, bytes.count - i)
            }
            if cp == 0x09 {
                cell += tab - cell % tab
            } else {
                cell += Int32(max(1, brd_width_cells(cp)))
            }
            let n = bytes.withUnsafeBufferPointer {
                Int(brd_sesc_seq_len($0.baseAddress! + i, bytes.count - i))
            }
            i += n > 0 ? n : 1
        }
        return cell
    }

    private func pasteRowsBlob(_ rows: [[UInt8]], eol: BrdEol,
                               padFirst: Int) -> [UInt8] {
        var blob = [UInt8]()
        blob.reserveCapacity(4 + padFirst
            + rows.reduce(0) { $0 + 5 + $1.count })
        func putU32(_ value: UInt32) {
            blob.append(UInt8(value & 0xFF))
            blob.append(UInt8((value >> 8) & 0xFF))
            blob.append(UInt8((value >> 16) & 0xFF))
            blob.append(UInt8((value >> 24) & 0xFF))
        }
        putU32(UInt32(rows.count))
        for (index, row) in rows.enumerated() {
            let pad = index == 0 ? padFirst : 0
            putU32(UInt32(row.count + pad))
            if pad > 0 {
                blob.append(contentsOf:
                    [UInt8](repeating: 0x20, count: pad))
            }
            blob.append(contentsOf: row)
            blob.append(index + 1 < rows.count
                        ? UInt8(eol.rawValue)
                        : UInt8(BRD_EOL_NONE.rawValue))
        }
        return blob
    }

    private func extendEof(_ need: Int) -> Bool {
        guard need > 0 else { return true }
        let last = max(0, lineCount - 1)
        let tail = brd_doc_line_len(doc, last)
        let count = UInt32(need + 1)
        var blob = [UInt8]()
        blob.reserveCapacity(4 + Int(count) * 5)
        func putU32(_ value: UInt32) {
            blob.append(UInt8(value & 0xFF))
            blob.append(UInt8((value >> 8) & 0xFF))
            blob.append(UInt8((value >> 16) & 0xFF))
            blob.append(UInt8((value >> 24) & 0xFF))
        }
        putU32(count)
        for i in 0..<Int(count) {
            putU32(0)
            blob.append(i + 1 < Int(count)
                        ? UInt8(doc.pointee.paste_eol.rawValue)
                        : UInt8(BRD_EOL_NONE.rawValue))
        }
        var ei = BrdEditInfo()
        var newRow = last
        var newCol = Int32(tail)
        let ok = blob.withUnsafeBufferPointer {
            brd_doc_insert_block(doc, last, tail, $0.baseAddress,
                                 UInt32($0.count), &ei, &newRow, &newCol)
        }
        if ok {
            ei.is_range = true
            ei.split_col = newCol
            noteEdit(ei)
        }
        return ok
    }

    /* Byte position for a column insert: a tab under the cell is split
     * into spaces first, a wide glyph snaps to its nearest edge. */
    private func columnInsertPos(row: Int32, cell: Int32) -> UInt32? {
        var cl = BrdGridCluster()
        if brd_grid_cluster_at_cell(doc, row, cell, &cl),
           cl.kind == UInt8(BRD_CLUSTER_TAB) {
            let first = Int32(cl.first_cell)
            let end = first + Int32(cl.cells)
            if cell > first && cell < end {
                let spaces = blockSpaces(Int32(cl.cells))
                if !replaceSpan(row: row, col: cl.byte_off,
                                oldLen: cl.byte_len, newBytes: spaces) {
                    return nil
                }
                return cl.byte_off + UInt32(cell - first)
            }
        }
        return blockColOfCell(row: row, cell: cell)
    }

    private func columnPasteText(_ bytes: [UInt8],
                                 _ segments: [(off: Int, len: Int)],
                                 hadSelection: Bool) -> Bool {
        openGroup()
        if hadSelection {
            var del = BrdEditInfo()
            guard deleteSelectionRaw(&del) else {
                closeReplaceGroup()
                return false
            }
        }
        let ok = columnInsert(bytes, segments, hadSelection: hadSelection)
        closeReplaceGroup()
        if ok {
            var post = captureSnapshot()
            brd_doc_group_post_sel(doc, &post)
        }
        return ok
    }

    private func columnInsert(_ bytes: [UInt8],
                              _ segments: [(off: Int, len: Int)],
                              hadSelection: Bool) -> Bool {
        guard !segments.isEmpty else { return !view.has_selection }
        let row = view.caret_row
        let col = view.caret_col
        let c0: Int32
        if view.vspace && !wrapEnabled && view.caret_cell >= 0 {
            c0 = view.caret_cell
        } else {
            c0 = cellOf(row: row, col: col)
        }

        let need = segments.count - (Int(lineCount) - Int(row))
        if need > 0 && !extendEof(need) { return false }

        var maxEnd = c0
        for seg in segments {
            maxEnd = max(maxEnd,
                         pasteCellsFrom(c0, bytes, seg.off, seg.len))
        }

        let finRow = row + Int32(segments.count) - 1
        var finCol = UInt32(max(0, col))
        for (i, seg) in segments.enumerated() {
            let r = row + Int32(i)
            let cells = lineCells(r)
            let padLeft = max(0, c0 - cells)
            let endCell = pasteCellsFrom(c0, bytes, seg.off, seg.len)
            let padRight = max(0, maxEnd - endCell)
            guard let insPos = columnInsertPos(row: r, cell: c0) else {
                return false
            }
            if view.overwrite && !hadSelection {
                let len = brd_doc_line_len(doc, r)
                var endPos = insPos
                var off = seg.off
                while off < seg.off + seg.len && endPos < len {
                    let step = bytes.withUnsafeBufferPointer {
                        Int(brd_sesc_seq_len($0.baseAddress! + off,
                                             bytes.count - off))
                    }
                    let n = step > 0 ? step : 1
                    endPos += UInt32(n)
                    off += n
                }
                if endPos > len { endPos = len }
                if endPos > insPos {
                    var del = BrdEditInfo()
                    if !brd_doc_delete_range(doc, r, Int32(insPos),
                                             r, Int32(endPos), &del) {
                        return false
                    }
                    noteEdit(del)
                }
            }
            var buf = blockSpaces(padLeft)
            if seg.len > 0 {
                buf.append(contentsOf: bytes[seg.off..<(seg.off + seg.len)])
            }
            buf.append(contentsOf: blockSpaces(padRight))
            if !buf.isEmpty {
                var ei = BrdEditInfo()
                var newRow = r
                var newCol = Int32(insPos)
                let ok = buf.withUnsafeBufferPointer {
                    brd_doc_insert_bytes(doc, r, Int32(insPos),
                                         $0.baseAddress, UInt32($0.count),
                                         &ei, &newRow, &newCol)
                }
                if !ok { return false }
                noteEdit(ei)
            }
            if r == finRow {
                finCol = insPos + UInt32(buf.count)
            }
        }
        setCaret(row: finRow, col: finCol, updateGoal: true)
        brd_view_clear_selection(&view)
        return true
    }

    /* Block target: N==M (or N==1) replaces row by row; other N>1
     * fragments will use the full-duplicate path. */
    private func blockPasteText(_ bytes: [UInt8], column: Bool,
                                forceFull: Bool) -> Bool {
        var segments = pasteSegments(bytes)
        if !column && segments.count > 1, segments.last!.len == 0 {
            segments.removeLast()
        }
        if bytes.isEmpty
            || (segments.count == 1 && segments[0].len == 0) {
            return blockDelete()
        }

        let m = Int(view.blk_r1 - view.blk_r0 + 1)
        let n = segments.count
        let rows = segments.map { Array(bytes[$0.off..<($0.off + $0.len)]) }
        if view.blk_c0 == view.blk_c1 {
            if forceFull || (n > 1 && n != m) {
                return blockPasteFull(rows, activeRow: view.caret_row)
            }
            var spans: [BlockSpan] = []
            var ends: [Int32] = []
            var row = view.blk_r0
            while row <= view.blk_r1 {
                let index = Int(row - view.blk_r0)
                let payload = n == 1 ? rows[0] : rows[index]
                guard let span = axisRowInsertSpan(row: row,
                                                   cell: view.blk_c0,
                                                   payload: payload) else {
                    return false
                }
                spans.append(span)
                ends.append(pasteCellsFrom(view.blk_c0, payload, 0,
                                           payload.count))
                row += 1
            }
            return axisApply(spans, ends: ends)
        }
        if forceFull || (n > 1 && n != m) {
            return blockPasteFull(rows, activeRow: view.caret_row)
        }
        if n == m || n == 1 {
            let payload = n == 1 ? rows[0] : []
            guard let spans = blockBuildSpans(
                r0: view.blk_r0, r1: view.blk_r1,
                c0: view.blk_c0, c1: view.blk_c1,
                replace: true, payload: payload,
                rowPayloads: n == 1 ? nil : rows) else {
                return false
            }
            if spans.isEmpty {
                dropBlock()
                return false
            }
            let active = min(max(0, Int(view.caret_row - view.blk_r0)),
                             max(0, m - 1))
            let activeBytes = n == 1 ? rows[0] : rows[active]
            let target = view.blk_c0
                + pasteCellsFrom(view.blk_c0, activeBytes, 0,
                                 activeBytes.count)
            return blockApplySpans(spans, activeRow: view.caret_row,
                                   caretCell: target)
        }
        return false
    }

    private func insertPasteBlock(_ bytes: [UInt8]) -> Bool {
        let segments = pasteSegments(bytes)

        var blob = [UInt8]()
        blob.reserveCapacity(4 + segments.reduce(0) { $0 + 5 + $1.len })
        func putU32(_ value: UInt32) {
            blob.append(UInt8(value & 0xFF))
            blob.append(UInt8((value >> 8) & 0xFF))
            blob.append(UInt8((value >> 16) & 0xFF))
            blob.append(UInt8((value >> 24) & 0xFF))
        }
        putU32(UInt32(segments.count))
        let eol = UInt8(doc.pointee.paste_eol.rawValue)
        for (index, seg) in segments.enumerated() {
            putU32(UInt32(seg.len))
            if seg.len > 0 {
                blob.append(contentsOf: bytes[seg.off..<(seg.off + seg.len)])
            }
            blob.append(index + 1 < segments.count
                        ? eol : UInt8(BRD_EOL_NONE.rawValue))
        }

        var ei = BrdEditInfo()
        var newRow = view.caret_row
        var newCol = view.caret_col
        let ok = blob.withUnsafeBufferPointer {
            brd_doc_insert_block(doc, view.caret_row,
                                 UInt32(max(0, view.caret_col)),
                                 $0.baseAddress, UInt32($0.count),
                                 &ei, &newRow, &newCol)
        }
        guard ok else { return false }
        /* insert_block leaves the net record unmarked; the sibling pane and
         * the wrap layout need the range shape (the undo path sets it). */
        ei.is_range = true
        ei.split_col = newCol
        setCaret(row: newRow, col: UInt32(max(0, newCol)), updateGoal: true)
        brd_view_clear_selection(&view)
        noteEdit(ei)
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
        brd_view_clear_selection(&view)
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
        brd_view_clear_selection(&view)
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

    private func replaceSpan(row: Int32, col: UInt32, oldLen: UInt32,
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

    private func openGroup() {
        guard !wasGroupOpen else { return }
        var pre = captureSnapshot()
        brd_doc_begin_group_pre(doc, &pre)
        wasGroupOpen = true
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
        brd_view_clear_selection(&view)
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
            brd_view_shift_rows(&view, r0, r1, $0.baseAddress)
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
        brd_view_clear_selection(&view)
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
        brd_view_clear_selection(&view)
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

    /* MARK: - Find / replace */

    var documentPointer: UnsafeMutablePointer<BrdDoc> { doc }

    /* Put the caret on the far edge of a find hit and select the match;
     * backward search keeps the caret at its start. */
    func selectMatch(row: Int32, col: UInt32, len: UInt32, backward: Bool) {
        blockStarted = false
        let start = col
        let end = col + len
        anchorRow = row
        anchorCol = Int32(backward ? end : start)
        view.caret_affinity = 0
        setCaret(row: row, col: backward ? start : end, updateGoal: true)
        brd_view_set_stream(&view, row, Int32(start), row, Int32(end))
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
        brd_view_clear_selection(&view)
        noteEdit(ei)
        return true
    }

    /* Replace-all is one series history entry; map this pane's caret and
     * selection through the series before notifying the siblings. */
    @discardableResult
    func replaceMatches(_ matches: [BrdFindMatch], newBytes: [UInt8]) -> Bool {
        guard !matches.isEmpty else { return false }
        var ei = BrdEditInfo()
        let ok = matches.withUnsafeBufferPointer { mp in
            newBytes.withUnsafeBufferPointer { bp in
                brd_doc_replace_matches(doc, mp.baseAddress, Int32(mp.count),
                                         bp.baseAddress, UInt32(bp.count),
                                         view.caret_row, view.caret_col, &ei)
            }
        }
        guard ok else { return false }
        var step = ei
        brd_view_apply_edit(&view, &step)
        brd_view_apply_edit_point(&view, &step, &anchorRow, &anchorCol)
        if view.sel_mode != BRD_SEL_BLOCK { blockStarted = false }
        view.caret_affinity = 0
        clampToDocument()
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
            noteHistoryStep(ei)
        } while more
        guard applied else { return false }
        brd_doc_undo_seal(doc)
        if !restoreSelection(snap) {
            blockStarted = false
            brd_view_clear_selection(&view)
            setCaret(row: lastRow, col: UInt32(max(0, lastCol)), updateGoal: true)
        }
        goalOfCaret()
        refreshDirty()
        return true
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

    private func refreshDirty() {
        dirtyState.dirty = dirtyState.savedOnce ? true : doc.pointee.hist.pos > 0
    }

    /* MARK: - View persistence */

    /* The MRU/recovery block: caret, an optional cell projection and the
     * scroll offsets. With wrap v_scroll is a visual row, exactly as the
     * layout and the renderer define it. */
    func capturePersist() -> BrdViewPersist {
        var p = BrdViewPersist()
        brd_view_persist_init(&p)
        p.flags = Self.viewHasCaret | Self.viewHasScroll
        p.caret_row = view.caret_row
        p.caret_col = view.caret_col
        p.caret_cell = caretCell()
        if p.caret_cell >= 0 { p.flags |= Self.viewHasCell }
        p.caret_affinity = view.caret_affinity
        p.h_scroll = view.h_scroll
        p.v_scroll = view.v_scroll
        return p
    }

    /* Restore a saved view after the wrap layout has the pane's width
     * (the caller syncs it first); clamp is the document truth. */
    func restorePersist(_ source: BrdViewPersist) {
        var p = source
        guard brd_view_persist_valid(&p) else { return }
        let last = max(0, lineCount - 1)
        let row = min(max(0, p.caret_row), last)
        let col = min(UInt32(max(0, p.caret_col)), brd_doc_line_len(doc, row))
        view.caret_row = row
        view.caret_col = Int32(col)
        view.caret_cell = -1
        view.caret_voff = 0
        view.caret_affinity = p.caret_affinity == 1 ? 1 : 0
        view.h_scroll = max(0, p.h_scroll)
        view.v_scroll = max(0, p.v_scroll)
        anchorRow = row
        anchorCol = Int32(col)
        if view.vspace && !wrapEnabled
            && (p.flags & Self.viewHasCell) != 0 && p.caret_cell >= 0 {
            setCaretCell(row: row, cell: p.caret_cell, byteCol: Int32(col),
                         updateGoal: false)
        } else {
            clampToDocument()
        }
        goalOfCaret()
    }

    private static let viewHasCaret: UInt32 = 0x1
    private static let viewHasCell: UInt32 = 0x4
    private static let viewHasScroll: UInt32 = 0x8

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
            noteEdit(ei)
        }
        return ok
    }

    private func noteEdit(_ ei: BrdEditInfo) {
        wrapNoteEdit(ei)
        refreshDirty()
        var step = ei
        withUnsafePointer(to: &step) { onEdit?($0) }
    }

    /* Undo/redo steps reach the same wrap update and sibling fan-out but
     * must not touch the dirty flag until the whole group is applied. */
    private func noteHistoryStep(_ ei: BrdEditInfo) {
        wrapNoteEdit(ei)
        var step = ei
        withUnsafePointer(to: &step) { onEdit?($0) }
    }

    /* Port of win_edit_view.c wrap_note_edit: apply one edit record to
     * this pane's breaks, reconcile the line count with the document,
     * then publish the new content version. */
    private func wrapNoteEdit(_ ei: BrdEditInfo) {
        guard wrapEnabled, let wrap = wrapLayout else { return }
        applyWrapEdit(ei, wrap: wrap)
        wrapReconcile(at: ei.row, wrap: wrap)
    }

    private func wrapReconcile(at row: Int32, wrap: OpaquePointer) {
        let diff = Int(lineCount) - Int(brd_wrap_line_count(wrap))
        var at = Int(row) + 1
        let count = Int(brd_wrap_line_count(wrap))
        if at >= count { at = count - 1 }
        if at < 0 { at = 0 }
        if diff > 0 {
            _ = brd_wrap_lines_inserted(wrap, Int32(at), Int32(diff))
        } else if diff < 0 {
            _ = brd_wrap_lines_removed(wrap, Int32(at), Int32(-diff))
        }
        brd_wrap_note_version(wrap, doc.pointee.content_version)
        wrapDocId = doc.pointee.doc_id
        wrapScanDone = false
    }

    private func applyWrapEdit(_ ei: BrdEditInfo, wrap: OpaquePointer) {
        if ei.is_series {
            for i in 0..<Int(ei.series_count) {
                let row = Int32(bitPattern: seriesField(ei, span: i, field: 0))
                if row >= 0 && row < lineCount {
                    brd_wrap_line_invalidate(wrap, row)
                }
            }
            return
        }
        if ei.is_line_prefix {
            var r1 = ei.row + (ei.delta_rows > 0 ? ei.delta_rows : 0)
            if r1 >= lineCount { r1 = lineCount - 1 }
            var row = max(0, ei.row)
            while row <= r1 {
                brd_wrap_line_invalidate(wrap, row)
                row += 1
            }
            return
        }
        if ei.is_range {
            if ei.delta_rows > 0 {
                _ = brd_wrap_lines_inserted(wrap, ei.row + 1, ei.delta_rows)
                var r1 = ei.row + ei.delta_rows
                if r1 >= lineCount { r1 = lineCount - 1 }
                var row = max(0, ei.row)
                while row <= r1 {
                    brd_wrap_line_invalidate(wrap, row)
                    row += 1
                }
            } else if ei.delta_rows < 0 {
                _ = brd_wrap_lines_removed(wrap, ei.row + 1, -ei.delta_rows)
                brd_wrap_line_invalidate(wrap, ei.row)
            } else if ei.range_len_known
                        && brd_wrap_line_exact(wrap, ei.row) {
                let editByte = UInt32(max(0, ei.col))
                let editCell = UInt32(max(0, cellOf(row: ei.row,
                                                    col: Int32(editByte))))
                brd_wrap_line_edited(wrap, doc, ei.row, editCell, editByte,
                                     ei.range_old_len, ei.range_new_len)
            } else {
                brd_wrap_line_invalidate(wrap, ei.row)
            }
            return
        }
        if ei.delta_rows > 0 {
            _ = brd_wrap_line_split(wrap, doc, ei.row, UInt32(max(0, ei.col)))
            return
        }
        if ei.delta_rows < 0 {
            _ = brd_wrap_line_merge(wrap, doc, ei.row, UInt32(max(0, ei.col)))
            return
        }

        var oldLen: UInt32 = 0
        var newLen: UInt32 = 0
        if ei.range_len_known {
            oldLen = ei.range_old_len
            newLen = ei.range_new_len
        } else if ei.delta_cols > 0 {
            newLen = UInt32(ei.delta_cols)
        } else if ei.delta_cols < 0 {
            oldLen = UInt32(-ei.delta_cols)
        } else {
            brd_wrap_line_invalidate(wrap, ei.row)
            return
        }
        if !brd_wrap_line_exact(wrap, ei.row) { return }
        let editByte = UInt32(max(0, ei.col))
        let editCell = UInt32(max(0, cellOf(row: ei.row, col: Int32(editByte))))
        brd_wrap_line_edited(wrap, doc, ei.row, editCell, editByte,
                             oldLen, newLen)
    }

    /* Five u32 fields per replace-all span, little-endian. */
    private func seriesField(_ ei: BrdEditInfo, span: Int, field: Int) -> UInt32 {
        guard let p = ei.series else { return 0 }
        let off = span * 20 + field * 4
        return UInt32(p[off]) | (UInt32(p[off + 1]) << 8)
             | (UInt32(p[off + 2]) << 16) | (UInt32(p[off + 3]) << 24)
    }

    /* Sibling-pane fan-out: map this pane's caret, selection and anchor
     * through an edit made elsewhere, then keep its layout in sync. */
    func applyForeignEdit(_ ei: BrdEditInfo) {
        var step = ei
        brd_view_apply_edit(&view, &step)
        brd_view_apply_edit_point(&view, &step, &anchorRow, &anchorCol)
        if wrapEnabled, let wrap = wrapLayout {
            applyWrapEdit(step, wrap: wrap)
            wrapReconcile(at: step.row, wrap: wrap)
        }
        if view.sel_mode != BRD_SEL_BLOCK { blockStarted = false }
        clampToDocument()
    }

    private func clampToDocument() {
        let last = max(0, lineCount - 1)
        let row = min(max(0, view.caret_row), last)
        let col = min(UInt32(max(0, view.caret_col)), brd_doc_line_len(doc, row))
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
        if view.has_selection {
            let r0 = min(max(0, view.sel_row0), last)
            let r1 = min(max(0, view.sel_row1), last)
            let c0 = min(UInt32(max(0, view.sel_col0)), brd_doc_line_len(doc, r0))
            let c1 = min(UInt32(max(0, view.sel_col1)), brd_doc_line_len(doc, r1))
            brd_view_set_stream(&view, r0, Int32(c0), r1, Int32(c1))
        }
    }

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
        guard s.hasSelection else { return false }
        let lastRow = max(0, lineCount - 1)
        if s.isBlock {
            if wrapEnabled {
                blockStarted = false
                brd_view_clear_selection(&view)
                let row = min(max(0, s.caretRow), lastRow)
                let col = min(UInt32(max(0, s.caretCol)),
                              brd_doc_line_len(doc, row))
                setCaret(row: row, col: col, updateGoal: true)
                view.caret_affinity = s.affinity
                return true
            }
            let r0 = min(max(0, s.blkR0), lastRow)
            let r1 = min(max(r0, s.blkR1), lastRow)
            let c0 = max(0, s.blkC0)
            let c1 = max(c0, s.blkC1)
            brd_view_set_block(&view, r0, c0, r1, c1)
            blockStarted = true
            let row = min(max(0, s.caretRow), lastRow)
            let col = min(UInt32(max(0, s.caretCol)),
                          brd_doc_line_len(doc, row))
            view.caret_row = row
            view.caret_col = Int32(col)
            view.caret_cell = s.caretCell >= 0 ? s.caretCell : -1
            if view.caret_cell >= 0 {
                let cells = lineCells(row)
                view.caret_voff = view.vspace
                    ? max(0, view.caret_cell - cells) : 0
            } else {
                view.caret_voff = 0
            }
            view.caret_affinity = s.affinity
            blockAnchorRow = row == r0 ? r1 : r0
            blockAnchorCell = view.caret_cell == c0 ? c1 : c0
            return true
        }
        blockStarted = false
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
        view.caret_cell = -1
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
