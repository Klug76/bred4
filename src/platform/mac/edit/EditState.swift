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
/* Dirty is per document: the core predicate reads the document's saved
 * marker, so split panes share it; only the save history is mirrored. */
final class DocumentDirty {
    var savedOnce = false
}

/* Clipboard backend: external UTF-8 plus the column marker. The system
 * implementation packs NSPasteboard; tests install a memory backend so
 * they never touch the desktop clipboard. */
protocol MacClipboardBackend: AnyObject {
    func readClipboard() -> (bytes: [UInt8], column: Bool)?
    func writeClipboard(_ bytes: [UInt8], column: Bool) -> Bool
    func hasClipboard() -> Bool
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
    var dirty: Bool { brd_edit_dirty(doc, dirtyState.savedOnce) }
    var sharedDirty: DocumentDirty { dirtyState }

    var anchorRow: Int32 {
        get { core.pointee.anchor_row }
        set { core.pointee.anchor_row = newValue }
    }
    var anchorCol: Int32 {
        get { core.pointee.anchor_col }
        set { core.pointee.anchor_col = newValue }
    }
    var blockAnchorRow: Int32 {
        get { core.pointee.banchor_row }
        set { core.pointee.banchor_row = newValue }
    }
    var blockAnchorCell: Int32 {
        get { core.pointee.banchor_cell }
        set { core.pointee.banchor_cell = newValue }
    }
    var goalCell: Int32 { brd_edit_goal(core) }
    private var clockBaseUs: UInt64 = 0

    /* Viewport in cells/rows, refreshed by the view. Movement and the
     * wrap layout read it; the headless tests pass the same values
     * through finishCaret/move. */
    var viewportRows = 0
    var viewportCells = 0

    /* The core owns the wrap layout and its scan; these read the same
     * state the renderer and the tests consume. */
    var wrapEnabled: Bool { view.wrap && view.wrap_state != nil }
    var wrapLayout: OpaquePointer? { brd_edit_wrap(core) }

    /* Core notifications: the caret moved inside the core machine, or an
     * edit transaction has to reach the sibling panes. The note (steps +
     * wrap record) is valid only for the duration of the call. */
    var onCaret: (() -> Void)?
    var onDocNote: ((UnsafePointer<BrdEditNote>) -> Void)?

    /* NULL means "no clipboard": headless states copy bytes into the
     * caller's buffer and paste only explicit bytes. */
    var clipboardBackend: MacClipboardBackend?

    func handleCoreCaret() {
        onCaret?()
    }

    func handleCoreNote(_ note: UnsafePointer<BrdEditNote>) {
        /* The core already mapped the edit into this pane's wrap layout
         * and re-armed its scan; the platform hands the whole note to
         * the fan-out. */
        onDocNote?(note)
    }

    /* Sibling-pane path of an edit notification: the core maps the caret,
     * selection and anchors through every step (clamping once at the end)
     * and applies the note's wrap record — the steps themselves are not
     * valid wrap records for undo groups, whose intermediate rows may be
     * gone from the final document. */
    func applyForeignNote(_ note: UnsafePointer<BrdEditNote>) {
        var vp = coreViewportNow()
        brd_edit_apply_foreign(core, note, &vp)
    }

    init(doc: UnsafeMutablePointer<BrdDoc>,
         dirtyState: DocumentDirty = DocumentDirty(),
         clipboard: MacClipboardBackend? = nil) {
        self.doc = doc
        self.dirtyState = dirtyState
        self.clipboardBackend = clipboard
        core = UnsafeMutablePointer<BrdEditState>.allocate(capacity: 1)
        var env = BrdEditEnv()
        env.ud = Unmanaged.passUnretained(self).toOpaque()
        env.on_caret = macEditOnCaret
        env.on_doc_note = macEditOnDocNote
        env.clip_get = { ud, outBytes, outLen, outColumn in
            guard let ud else { return false }
            let state = Unmanaged<EditState>.fromOpaque(ud)
                .takeUnretainedValue()
            guard let clip = state.clipboardBackend?.readClipboard() else {
                return false
            }
            let count = clip.bytes.count
            guard count <= Int(UInt32.max),
                  let raw = malloc(max(1, count)) else { return false }
            let buf = raw.assumingMemoryBound(to: UInt8.self)
            if count > 0 {
                _ = clip.bytes.withUnsafeBufferPointer {
                    memcpy(buf, $0.baseAddress!, count)
                }
            }
            outBytes?.pointee = buf
            outLen?.pointee = UInt32(count)
            outColumn?.pointee = clip.column
            return true
        }
        env.clip_set = { ud, bytes, len, column in
            guard let ud else { return false }
            let state = Unmanaged<EditState>.fromOpaque(ud)
                .takeUnretainedValue()
            return state.writeClipboard(bytes, len: Int(len), column: column)
        }
        brd_edit_state_init(core, doc, &env)
        brd_edit_set_focus(core, false)
        brd_edit_set_highlight_brackets(core, false)
        brd_edit_set_clip_eol(core, BRD_EOL_LF)
        goalOfCaret()
    }

    deinit {
        brd_edit_state_close(core)
        core.deallocate()
    }

    func setFocused(_ on: Bool) {
        brd_edit_set_focus(core, on)
    }

    /* Split: the new pane starts with the source pane's portable view
     * (caret, selection, anchors, scroll); the destination keeps its
     * display flags and its own wrap layout. */
    @discardableResult
    func copyViewFrom(_ source: EditState, rows: Int, cells: Int) -> Bool {
        var vp = coreViewport(rows: rows, cells: cells)
        return brd_edit_copy_view_from(core, source.core, &vp)
    }

    /* MARK: - Find */

    /* One navigation press: the core starts after its cached hit, wraps
     * on request, selects the match and reveals it. The cached hit is
     * only query-fresh by document version, so a new query/range must
     * call findClear first. */
    @discardableResult
    func find(_ query: BrdFindQuery, backward: Bool, wrap: Bool,
              restart: Bool = false) -> BrdEditFind {
        var q = query
        var out = BrdEditFind()
        var vp = coreViewportNow()
        _ = brd_edit_find(core, &q, backward, wrap, restart, nowUs(), &vp, &out)
        return out
    }

    func findHit() -> BrdFindMatch? {
        guard let hit = brd_edit_find_hit(core) else { return nil }
        return hit.pointee
    }

    func findClear() {
        brd_edit_find_clear(core)
    }

    /* ── time and viewport ─────────────────────────────────────────────── */

    func nowUs() -> UInt64 {
        clockBaseUs + DispatchTime.now().uptimeNanoseconds / 1000
    }

    /* Headless tests advance the base so core seal deadlines and the
     * platform tick stay on the same virtual clock. */
    func advanceClock(ms: Int) {
        clockBaseUs += UInt64(max(0, ms)) * 1000
    }

    func tick() {
        brd_edit_tick(core, nowUs())
    }

    /* Core reveal/scroll convention: cells = floor + 1 (win
     * visible_cells). The wrap layout takes the floor width instead. */
    func coreViewport(rows: Int, cells: Int) -> BrdEditViewport {
        BrdEditViewport(rows: Int32(max(1, rows)),
                        cells: Int32(max(1, cells + 1)))
    }

    func wrapViewport(rows: Int, cells: Int) -> BrdEditViewport {
        BrdEditViewport(rows: Int32(max(1, rows)),
                        cells: Int32(max(1, cells)))
    }

    /* The viewport of the last layout pass, in the core convention. */
    func coreViewportNow() -> BrdEditViewport {
        coreViewport(rows: max(1, viewportRows), cells: max(1, viewportCells))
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
        brd_edit_goal_sync(core)
    }

    @discardableResult
    func setCaret(row: Int32, col: UInt32, updateGoal: Bool) -> Bool {
        brd_edit_set_caret(core, row, Int32(col), updateGoal)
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
                              updateGoal: Bool) -> Bool {
        let last = max(0, lineCount - 1)
        let r = min(max(0, row), last)
        let len = Int32(brd_doc_line_len(doc, r))
        let c = max(0, cell)
        let knownCells = lineCellsBounded(r)
        let keepCell = view.vspace && !wrapEnabled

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

    /* Advisory gate for the Paste menu: the backend decides, so a split
     * pane and a test fake answer like the pane's own clipboard. */
    var canPaste: Bool { clipboardBackend?.hasClipboard() ?? false }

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

    /* Windows reveal rules live in core: settle one column short of the
     * last visible cell so the caret never sits on the edge; with wrap the
     * units are visual rows and row-local cells. */
    func ensureVisible(rows: Int, cells: Int) {
        guard rows > 0, cells > 0 else { return }
        var vp = coreViewport(rows: rows, cells: cells)
        brd_edit_ensure_caret_visible(core, &vp)
    }

    func setScroll(vScroll: Int32, hScroll: Int32) {
        var vp = coreViewport(rows: max(1, viewportRows),
                              cells: max(1, viewportCells))
        brd_edit_set_scroll(core, vScroll, hScroll, &vp)
    }

    func clampScroll(rows: Int, cells: Int) {
        var vp = coreViewport(rows: rows, cells: cells)
        brd_edit_clamp_scroll(core, &vp)
    }

    func finishCaret(rows: Int, cells: Int) {
        syncWrap(widthCells: cells, visibleRows: rows)
        var vp = coreViewport(rows: rows, cells: cells)
        brd_edit_finish_caret(core, &vp, nowUs())
    }

    /* MARK: - Dirty flag */

    /* Windows rule: the document's content version against the saved
     * marker is the predicate. savedOnce only carries the "a save has
     * happened" fact for the session; the marker itself lives in the doc. */
    func noteSaved() {
        dirtyState.savedOnce = true
        brd_doc_mark_saved(doc)
    }
}
