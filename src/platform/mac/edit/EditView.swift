import Bred4Core
import AppKit
import CoreText
import CoreGraphics
import Foundation

/* The edit control: borrows the document and the pane's core edit state
 * from the session, feeds AppKit events in and renders rows through the
 * RowSource/RowPainter pair. The core owns every editing decision; this
 * class keeps the platform half — key table, NSTextInputClient (IME),
 * timers, pixel hit-test, geometry, scroll accumulators and test seams. */
final class EditView: NSView, NSMenuItemValidation, NSViewToolTipOwner,
                      NSTextInputClient {
    private(set) var session: MacSession?
    /* Owner key of the tier-A pin: split panes pin their viewports under
     * their own key so one pane's scan cannot evict the other's band. */
    var pinOwner: UInt = 0
    /* The pane owns its editing state; a split sibling has its own state
     * over the same document. */
    private(set) var state: EditState?
    private(set) var metrics: GridMetrics
    private(set) var fontSize: CGFloat
    private(set) var showLineNumbers: Bool
    private(set) var wordWrap: Bool
    /* Headless tests drive the view without a window; nil follows the
     * window's first responder. */
    var debugFocusOverride: Bool?
    /* Virtual-clock accumulators for the headless seams. */
    var debugBlinkAccumMs = 0
    var debugSealAccumMs = 0

    /* The status bar pulls its five parts through this callback. */
    var onStatusChanged: ((StatusInfo) -> Void)?
    private var noticeText: String?
    private var noticeGeneration = 0
    /* The controller uses it to route the shared status bar and the
     * split-pane sibling sync. */
    var onFocus: ((EditView) -> Void)?

    /* Find highlights: byte spans are mapped to visible rows per frame. */
    var findHighlights: [BrdFindMatch] = []
    var currentMatch: BrdFindMatch?
    var diagTipsEnabled = true
    private var knownContentVersion: UInt32 = 0
    private let rowCache = RowCache()

    private var doc: UnsafeMutablePointer<BrdDoc>? { session?.doc }

    /* Fractional scroll accumulators; the integer scroll lives in BrdView. */
    private var hScrollF: CGFloat = 0
    private var vScrollF: CGFloat = 0

    private var blinkTimer: Timer?
    private var sealTimer: Timer?
    private var scanTimer: Timer?
    private var lexChunk: UInt32 = 16384
    private(set) var caretVisible = true
    /* Focus returns from a dialog without pulling a scrolled-away caret
     * back; keyboard pane activation still reveals a pulled caret. */
    private var revealCaretOnFocus = true
    private var blockDrag = false
    private var dragAutoscrollTimer: Timer?
    private var dragAutoscrollDX = 0
    private var dragAutoscrollDY = 0
    private var dragCellRow: Int32 = 0
    private var dragCellCol: Int32 = 0

    init(frame: NSRect, session: MacSession, state: EditState? = nil,
         fontSize: CGFloat = 13, lineNumbers: Bool = true,
         wordWrap: Bool = false) {
        self.session = session
        self.state = state ?? session.state
        self.fontSize = fontSize
        self.showLineNumbers = lineNumbers
        self.wordWrap = wordWrap
        metrics = GridMetrics.make(size: fontSize, scale: 2)
        super.init(frame: frame)
        wantsLayer = true
        refreshToolTipRect()
        wireEditFailure()
    }

    private func refreshToolTipRect() {
        removeAllToolTips()
        addToolTip(bounds, owner: self, userData: nil)
    }

    required init?(coder: NSCoder) { fatalError("not supported") }

    deinit {
        stopTimers()
    }

    /* Called by the controller before the old session is closed and after
     * a new one is installed (New/Open). */
    func stopTimers() {
        blinkTimer?.invalidate()
        sealTimer?.invalidate()
        scanTimer?.invalidate()
        blinkTimer = nil
        sealTimer = nil
        scanTimer = nil
        stopAutoscroll()
    }

    /* Drop the borrowed session before its document is closed. */
    func detachSession() {
        if let doc = session?.doc {
            brd_lex_pin_clear(doc, pinOwner)
        }
        session = nil
        state = nil
        stopTimers()
        needsDisplay = true
    }

    func attach(session: MacSession, state: EditState? = nil) {
        self.session = session
        self.state = state ?? session.state
        wireEditFailure()
        hScrollF = 0
        vScrollF = 0
        lexChunk = 16384
        let vp = viewport()
        knownContentVersion = session.doc?.pointee.content_version ?? 0
        rowCache.clear()
        findHighlights = []
        currentMatch = nil
        self.state?.setWrap(wordWrap)
        self.state?.finishCaret(rows: vp.rows, cells: vp.cells)
        self.state?.setFocused(isEditorFocused)
        self.state?.onCaret = { [weak self] in self?.coreCaretMoved() }
        applyScrollFloats()
        pullScrollFromState()
        updateStatus()
        restartBlink()
        restartSeal()
        startScanTimer()
        needsDisplay = true
    }

    override var isFlipped: Bool { true }
    override var acceptsFirstResponder: Bool { true }

    override func becomeFirstResponder() -> Bool {
        caretVisible = true
        inputContext?.activate()
        if let state = state {
            state.setFocused(true)
            let vp = viewport()
            if revealCaretOnFocus {
                state.finishCaret(rows: vp.rows, cells: vp.cells)
            } else {
                state.syncWrap(widthCells: vp.cells, visibleRows: vp.rows)
                state.clampScroll(rows: vp.rows, cells: vp.cells)
            }
            pullScrollFromState()
        }
        restartBlink()
        onFocus?(self)
        updateStatus()
        needsDisplay = true
        return true
    }

    override func resignFirstResponder() -> Bool {
        commitComposition()
        inputContext?.deactivate()
        if let state = state {
            let vp = viewport()
            revealCaretOnFocus = state.caretInViewport(rows: vp.rows,
                                                       cells: vp.cells)
        }
        state?.setFocused(false)
        blinkTimer?.invalidate()
        blinkTimer = nil
        caretVisible = false
        needsDisplay = true
        return true
    }

    override func viewDidChangeBackingProperties() {
        super.viewDidChangeBackingProperties()
        metrics = GridMetrics.make(size: fontSize, scale: backingScale)
        applyScrollFloats()
        needsDisplay = true
    }

    override func viewDidMoveToWindow() {
        super.viewDidMoveToWindow()
        if window != nil { restartBlink() }
    }

    var backingScale: CGFloat { window?.backingScaleFactor ?? 2 }

    var isEditorFocused: Bool {
        if let focused = debugFocusOverride { return focused }
        return window?.firstResponder === self
    }

    func debugSetCaretVisible(_ visible: Bool) {
        caretVisible = visible
        needsDisplay = true
    }

    private func gutterWidth(_ state: EditState) -> CGFloat {
        EditGeometry.gutterWidth(lineCount: Int(state.lineCount),
                                 metrics: metrics,
                                 showLineNumbers: showLineNumbers)
    }

    func viewport() -> (rows: Int, cells: Int, gutter: CGFloat) {
        let scale = backingScale
        let gutter = state.map { gutterWidth($0) } ?? 0
        return (EditGeometry.visibleRows(pxH: bounds.height * scale,
                                         metrics: metrics),
                EditGeometry.visibleCells(pxW: bounds.width * scale,
                                          gutter: gutter, metrics: metrics),
                gutter)
    }

    /* MARK: - Painting */

    override func draw(_ dirtyRect: NSRect) {
        guard let ctx = NSGraphicsContext.current?.cgContext,
              let state = state, let doc = doc else { return }
        let scale = backingScale
        let pxW = bounds.width * scale
        let pxH = bounds.height * scale
        let vp = viewport()
        let gutter = vp.gutter

        ctx.saveGState()
        /* One user unit is one physical pixel past this scale, so the
         * flip pivots on pxH — not on the height in points. */
        ctx.scaleBy(x: 1 / scale, y: 1 / scale)
        ctx.translateBy(x: 0, y: pxH)
        ctx.scaleBy(x: 1, y: -1)

        state.syncWrap(widthCells: vp.cells, visibleRows: vp.rows)
        let first = Int(state.view.v_scroll)
        let total = state.totalRows
        let last = min(total, first + vp.rows)
        let hScroll = UInt32(max(0, state.view.h_scroll))
        var rows: [PaintRow] = []
        rows.reserveCapacity(vp.rows)

        if first < last {
            if state.wrapEnabled {
                for v in first..<last {
                    guard let wr = state.wrapRow(v) else { break }
                    let line = Int(wr.line)
                    let lineLen = state.lineLength(wr.line)
                    let isLast = wr.end_byte >= lineLen
                    let marks = state.showInvisibles && isLast
                        ? eolMarks(doc: doc, row: line) : []
                    let span = max(1, wr.end_cell - wr.start_cell)
                    let visual = rowCache.row(
                        doc: doc, row: line, firstCell: wr.start_cell,
                        spanCells: span, showInvis: state.showInvisibles,
                        fontVersion: fontVersion,
                        seedCell: wr.start_cell, seedByte: wr.start_byte)
                    let data = visual?.data
                        ?? RowDisplayData(row: line, u16: [], clusters: [])
                    let diag = diagnostics(doc: doc, state: state, line: line,
                                           byteFrom: wr.start_byte,
                                           byteTo: wr.end_byte)
                    rows.append(PaintRow(
                        screenRow: v - first, line: line,
                        isLineStart: wr.row == 0,
                        endCell: wr.end_cell, eolMarks: marks,
                        clipEndCell: wr.end_cell, cellBase: wr.start_cell,
                        data: data,
                        styles: visual?.styles ?? [], diags: diag.marks,
                        diagSeverity: diag.severity))
                }
            } else {
                for row in first..<last {
                    let visual = rowCache.row(
                        doc: doc, row: row, firstCell: hScroll,
                        spanCells: UInt32(vp.cells + 2),
                        showInvis: state.showInvisibles,
                        fontVersion: fontVersion)
                    let data = visual?.data
                        ?? RowDisplayData(row: row, u16: [], clusters: [])
                    let marks = state.showInvisibles
                        ? eolMarks(doc: doc, row: row) : []
                    let endCell = marks.isEmpty ? 0
                        : brd_grid_line_cells(doc, Int32(row))
                    let diag = diagnostics(doc: doc, state: state, line: row,
                                           byteFrom: 0, byteTo: nil)
                    rows.append(PaintRow(screenRow: row - first, line: row,
                                         isLineStart: true, endCell: endCell,
                                         eolMarks: marks, data: data,
                                         styles: visual?.styles ?? [],
                                         diags: diag.marks,
                                         diagSeverity: diag.severity))
                }
            }
        }

        if let marked = state.markedText {
            applyMarkedCells(rows: &rows, marked: marked, state: state)
        }

        var selection: [CGRect] = []
        if state.view.has_selection && state.view.sel_mode == BRD_SEL_STREAM {
            let row0 = Int(state.view.sel_row0)
            let row1 = Int(state.view.sel_row1)
            if state.wrapEnabled {
                if first < last {
                    for v in first..<last {
                        guard let wr = state.wrapRow(v) else { break }
                        let line = Int(wr.line)
                        if line < row0 || line > row1 { continue }
                        let lineLen = state.lineLength(wr.line)
                        let s0 = line == row0 ? UInt32(max(0, state.view.sel_col0)) : 0
                        let s1 = line == row1 ? UInt32(max(0, state.view.sel_col1))
                                              : lineLen
                        let a0 = max(wr.start_byte, s0)
                        let a1 = min(wr.end_byte, min(s1, lineLen))
                        if a0 >= a1 { continue }
                        let cell0 = Int(state.cellOf(row: wr.line, col: Int32(a0)))
                        let cell1 = Int(state.cellOf(row: wr.line, col: Int32(a1)))
                        var rect = EditGeometry.selectionRect(
                            row: v, cell0: cell0 - Int(wr.start_cell),
                            cell1: cell1 - Int(wr.start_cell), metrics: metrics,
                            hScroll: Int(state.view.h_scroll), viewPxH: pxH,
                            screenRow: v - first, gutter: gutter)
                        if state.showInvisibles && wr.end_byte >= lineLen
                            && line < row1 {
                            rect.size.width += CGFloat(eolMarks(doc: doc, row: line).count)
                                * metrics.cellW
                        }
                        selection.append(rect)
                    }
                }
            } else {
                let from = max(first, row0)
                let to = min(last, row1 + 1)
                if from < to {
                    for row in from..<to {
                        let col0 = row == row0 ? UInt32(max(0, state.view.sel_col0)) : 0
                        let col1 = row == row1 ? UInt32(max(0, state.view.sel_col1))
                                               : state.lineLength(Int32(row))
                        if col1 <= col0 { continue }
                        let cell0 = Int(brd_grid_cell_of_col(doc, Int32(row), col0))
                        let cell1 = Int(brd_grid_cell_of_col(doc, Int32(row), col1))
                        var rect = EditGeometry.selectionRect(
                            row: row, cell0: cell0, cell1: cell1, metrics: metrics,
                            hScroll: Int(state.view.h_scroll), viewPxH: pxH,
                            screenRow: row - first, gutter: gutter)
                        if state.showInvisibles && row < row1 {
                            rect.size.width += CGFloat(eolMarks(doc: doc, row: row).count)
                                * metrics.cellW
                        }
                        selection.append(rect)
                    }
                }
            }
        }

        if state.view.has_selection
            && state.view.sel_mode == BRD_SEL_BLOCK && !state.wrapEnabled {
            let row0 = max(first, Int(state.view.blk_r0))
            let row1 = min(last, Int(state.view.blk_r1) + 1)
            if row0 < row1 && state.view.blk_c1 > state.view.blk_c0 {
                for row in row0..<row1 {
                    selection.append(EditGeometry.selectionRect(
                        row: row, cell0: Int(state.view.blk_c0),
                        cell1: Int(state.view.blk_c1), metrics: metrics,
                        hScroll: Int(state.view.h_scroll), viewPxH: pxH,
                        screenRow: row - first, gutter: gutter))
                }
            }
        }

        var axisCarets: [CGRect] = []
        if state.view.has_selection
            && state.view.sel_mode == BRD_SEL_BLOCK
            && !state.wrapEnabled
            && state.view.blk_c0 == state.view.blk_c1
            && state.view.blk_r0 < state.view.blk_r1 {
            let row0 = max(first, Int(state.view.blk_r0))
            let row1 = min(last, Int(state.view.blk_r1) + 1)
            if row0 < row1 {
                for row in row0..<row1 {
                    axisCarets.append(EditGeometry.caretRect(
                        row: row, cell: Int(state.view.blk_c0),
                        metrics: metrics, hScroll: Int(state.view.h_scroll),
                        vScroll: first, viewPxH: pxH, width: 2 * scale,
                        gutter: gutter))
                }
            }
        }

        let findRects = matchRects(state: state, doc: doc, first: first,
                                   last: last, gutter: gutter, pxH: pxH)
        let matchRects = findRects.matches
        let currentRect = findRects.current
        let bracketFills = bracketRects(state: state, doc: doc, first: first,
                                        last: last, gutter: gutter, pxH: pxH)
        let bracketErrors = bracketErrorRects(state: state, doc: doc,
                                              first: first, last: last,
                                              gutter: gutter, pxH: pxH)

        var caret: CGRect?
        var caretBlock: CGRect?
        var caretScreenRow = -1
        var caretScreenCell = -1
        if let paint = caretPaint(first: first, vp: vp, pxH: pxH,
                                  scale: scale, respectBlink: true) {
            caretScreenRow = paint.screenRow
            caretScreenCell = paint.screenCell
            if let rect = paint.rect {
                if paint.block { caretBlock = rect } else { caret = rect }
            }
        }

        RowPainter.draw(ctx: ctx, metrics: metrics, hScroll: hScroll,
                        rows: rows, theme: currentTheme(),
                        viewPxW: pxW, viewPxH: pxH,
                        selection: selection, caret: caret,
                        caretBlock: caretBlock,
                        axisCarets: axisCarets,
                        matches: matchRects, currentMatch: currentRect,
                        brackets: bracketFills,
                        bracketErrors: bracketErrors,
                        gutter: gutter,
                        visibleRows: vp.rows,
                        caretLine: Int(state.view.caret_row),
                        caretScreenRow: caretScreenRow,
                        caretScreenCell: caretScreenCell,
                        showCrosshair: state.showCrosshair)
        ctx.restoreGState()
    }

    /* Paint geometry of the caret. In overwrite mode the rect is a block
     * over the cluster the next keystroke replaces (one cell inside a
     * multi-cell cluster and at a line end, so the position stays visible);
     * otherwise the 2-px insertion bar. The screen row/cell come back even
     * for a hidden caret: the crosshair bands use them. `respectBlink`
     * gates on the blink phase; the debug seam passes false. */
    func caretPaint(first: Int, vp: (rows: Int, cells: Int, gutter: CGFloat),
                    pxH: CGFloat, scale: CGFloat, respectBlink: Bool)
            -> (screenRow: Int, screenCell: Int, rect: CGRect?, block: Bool)? {
        guard let state = state else { return nil }
        let shown = !respectBlink || (caretVisible && isEditorFocused)
        if state.wrapEnabled {
            let visual = state.caretVisualRow()
            guard let wr = state.wrapRow(visual) else { return nil }
            let screenRow = visual - first
            let screenCell = Int(state.caretCell()) - Int(wr.start_cell)
                - Int(state.view.h_scroll)
            var rect: CGRect? = nil
            if shown, screenRow >= 0, screenRow < vp.rows {
                rect = EditGeometry.caretRect(
                    row: visual, cell: Int(state.caretCell()) - Int(wr.start_cell),
                    metrics: metrics, hScroll: Int(state.view.h_scroll),
                    vScroll: first, viewPxH: pxH,
                    width: state.overwriteEnabled
                        ? overwriteBlockWidth(row: Int32(wr.line),
                                              cell: state.caretCell())
                        : 2 * scale,
                    gutter: vp.gutter)
            }
            return (screenRow, screenCell, rect, state.overwriteEnabled)
        }
        let screenRow = Int(state.view.caret_row) - first
        let screenCell = Int(state.caretCell()) - Int(state.view.h_scroll)
        var rect: CGRect? = nil
        if shown, screenRow >= 0, screenRow < vp.rows {
            rect = EditGeometry.caretRect(
                row: Int(state.view.caret_row), cell: Int(state.caretCell()),
                metrics: metrics, hScroll: Int(state.view.h_scroll),
                vScroll: first, viewPxH: pxH,
                width: state.overwriteEnabled
                    ? overwriteBlockWidth(row: state.view.caret_row,
                                          cell: state.caretCell())
                    : 2 * scale,
                gutter: vp.gutter)
        }
        return (screenRow, screenCell, rect, state.overwriteEnabled)
    }

    /* Width of the overwrite block at the caret: the whole cluster the next
     * keystroke replaces when the caret sits at its first cell, one cell
     * otherwise (mirrors the Win32 renderer). */
    private func overwriteBlockWidth(row: Int32, cell: Int32) -> CGFloat {
        var cl = BrdGridCluster()
        if let doc = session?.doc,
           brd_grid_cluster_at_cell(doc, row, cell, &cl),
           cell == Int32(cl.first_cell), cl.cells > 1 {
            return CGFloat(cl.cells) * metrics.cellW
        }
        return metrics.cellW
    }

    private static let eolLF: UInt8 = 1
    private static let eolCR: UInt8 = 2
    private static let eolCRLF: UInt8 = 3

    /* One logical-row byte span as screen rects; a span crossing a wrap
     * break yields one rect per visual row. */
    private func spanRects(state: EditState,
                           doc: UnsafeMutablePointer<BrdDoc>,
                           row: Int32, from: UInt32, to: UInt32,
                           first: Int, last: Int, gutter: CGFloat,
                           pxH: CGFloat) -> [CGRect] {
        guard to > from, first < last else { return [] }
        let hScroll = Int(state.view.h_scroll)
        if state.wrapEnabled {
            var rects: [CGRect] = []
            for v in first..<last {
                guard let wr = state.wrapRow(v), wr.line == row else {
                    continue
                }
                let s = max(from, wr.start_byte)
                let e = min(to, wr.end_byte)
                if s >= e { continue }
                let cell0 = Int(state.cellOf(row: row, col: Int32(s)))
                    - Int(wr.start_cell)
                let cell1 = Int(state.cellOf(row: row, col: Int32(e)))
                    - Int(wr.start_cell)
                rects.append(EditGeometry.selectionRect(
                    row: v, cell0: cell0, cell1: cell1, metrics: metrics,
                    hScroll: hScroll, viewPxH: pxH,
                    screenRow: v - first, gutter: gutter))
            }
            return rects
        }
        guard Int(row) >= first, Int(row) < last else { return [] }
        let cell0 = Int(brd_grid_cell_of_col(doc, row, from))
        let cell1 = Int(brd_grid_cell_of_col(doc, row, to))
        return [EditGeometry.selectionRect(
            row: Int(row), cell0: cell0, cell1: cell1, metrics: metrics,
            hScroll: hScroll, viewPxH: pxH,
            screenRow: Int(row) - first, gutter: gutter)]
    }

    /* Matched pair under the caret, one rect per literal; Win32 hides
     * the pair while a selection exists. */
    func bracketRects(state: EditState,
                      doc: UnsafeMutablePointer<BrdDoc>,
                      first: Int, last: Int, gutter: CGFloat,
                      pxH: CGFloat) -> [CGRect] {
        let view = state.view
        guard view.brk_kind == UInt8(BRD_BRACKET_MATCH.rawValue),
              !view.has_selection else { return [] }
        let len0 = max(1, Int(view.brk_len0))
        let len1 = max(1, Int(view.brk_len1))
        let col0 = UInt32(max(0, view.brk_col0))
        let col1 = UInt32(max(0, view.brk_col1))
        return spanRects(state: state, doc: doc, row: view.brk_row0,
                         from: col0, to: col0 + UInt32(len0),
                         first: first, last: last, gutter: gutter, pxH: pxH)
            + spanRects(state: state, doc: doc, row: view.brk_row1,
                        from: col1, to: col1 + UInt32(len1),
                        first: first, last: last, gutter: gutter, pxH: pxH)
    }

    /* Unmatched bracket under the caret: one side only, error color. */
    func bracketErrorRects(state: EditState,
                           doc: UnsafeMutablePointer<BrdDoc>,
                           first: Int, last: Int, gutter: CGFloat,
                           pxH: CGFloat) -> [CGRect] {
        let view = state.view
        guard view.brk_kind == UInt8(BRD_BRACKET_UNMATCHED.rawValue),
              !view.has_selection else { return [] }
        var rects: [CGRect] = []
        if view.brk_row0 >= 0 {
            let col0 = UInt32(max(0, view.brk_col0))
            rects += spanRects(state: state, doc: doc, row: view.brk_row0,
                               from: col0,
                               to: col0 + UInt32(max(1, Int(view.brk_len0))),
                               first: first, last: last, gutter: gutter,
                               pxH: pxH)
        }
        if view.brk_row1 >= 0 {
            let col1 = UInt32(max(0, view.brk_col1))
            rects += spanRects(state: state, doc: doc, row: view.brk_row1,
                               from: col1,
                               to: col1 + UInt32(max(1, Int(view.brk_len1))),
                               first: first, last: last, gutter: gutter,
                               pxH: pxH)
        }
        return rects
    }

    /* Find spans as screen rects, bucketed by logical line so a frame only
     * touches the matches of the visible rows. A match crossing a wrap
     * break or a multi-line match yields one rect per visual row. */
    private func matchRects(state: EditState,
                            doc: UnsafeMutablePointer<BrdDoc>, first: Int,
                            last: Int, gutter: CGFloat,
                            pxH: CGFloat) -> (matches: [CGRect], current: CGRect?) {
        var matches: [CGRect] = []
        var currentRect: CGRect?
        guard !findHighlights.isEmpty || currentMatch != nil else {
            return (matches, currentRect)
        }
        guard first < last else { return (matches, currentRect) }

        func isCurrent(_ hit: BrdFindMatch) -> Bool {
            guard let current = currentMatch else { return false }
            return hit.row == current.row && hit.col == current.col
                && hit.len == current.len && hit.end_row == current.end_row
                && hit.end_col == current.end_col
        }

        /* One segment per logical row: a multi-line match owns the rest of
         * its start row, whole rows in between, and a prefix of its last. */
        var byRow: [Int32: [(s: UInt32, e: UInt32, cur: Bool)]] = [:]
        func addHit(_ hit: BrdFindMatch, current: Bool) {
            let stop = max(hit.end_row, hit.row)
            var r = hit.row
            while r <= stop {
                let s = r == hit.row ? hit.col : 0
                let e = r == hit.end_row ? hit.end_col : state.lineLength(r)
                if e > s {
                    byRow[r, default: []].append((s, e, current))
                }
                r += 1
            }
        }
        for hit in findHighlights { addHit(hit, current: isCurrent(hit)) }
        if let cur = currentMatch,
           !findHighlights.contains(where: { isCurrent($0) }) {
            /* The current hit may be outside the highlight cap. */
            addHit(cur, current: true)
        }
        let hScroll = Int(state.view.h_scroll)

        if state.wrapEnabled {
            for v in first..<last {
                guard let wr = state.wrapRow(v),
                      let segs = byRow[wr.line] else { continue }
                for seg in segs {
                    let s = max(seg.s, wr.start_byte)
                    let e = min(seg.e, wr.end_byte)
                    if s >= e { continue }
                    let cell0 = Int(state.cellOf(row: wr.line, col: Int32(s)))
                        - Int(wr.start_cell)
                    let cell1 = Int(state.cellOf(row: wr.line, col: Int32(e)))
                        - Int(wr.start_cell)
                    let rect = EditGeometry.selectionRect(
                        row: v, cell0: cell0, cell1: cell1, metrics: metrics,
                        hScroll: hScroll, viewPxH: pxH,
                        screenRow: v - first, gutter: gutter)
                    matches.append(rect)
                    if seg.cur && currentRect == nil { currentRect = rect }
                }
            }
        } else {
            for v in first..<last {
                guard let segs = byRow[Int32(v)] else { continue }
                for seg in segs {
                    let cell0 = Int(brd_grid_cell_of_col(doc, Int32(v), seg.s))
                    let cell1 = Int(brd_grid_cell_of_col(doc, Int32(v), seg.e))
                    let rect = EditGeometry.selectionRect(
                        row: v, cell0: cell0, cell1: cell1, metrics: metrics,
                        hScroll: hScroll, viewPxH: pxH,
                        screenRow: v - first, gutter: gutter)
                    matches.append(rect)
                    if seg.cur && currentRect == nil { currentRect = rect }
                }
            }
        }
        return (matches, currentRect)
    }

    /* MARK: - Find */

    func setFindHighlights(_ matches: [BrdFindMatch], current: BrdFindMatch?) {
        findHighlights = matches
        currentMatch = current
        if let doc = doc {
            knownContentVersion = doc.pointee.content_version
        }
        needsDisplay = true
    }

    func clearFindHighlights() {
        if !findHighlights.isEmpty || currentMatch != nil {
            findHighlights = []
            currentMatch = nil
            needsDisplay = true
        }
    }

    /* The find/replace action moved the caret or changed the document;
     * reveal it and refresh the shared status line. */
    func refreshAfterFind() {
        guard let state = state else { return }
        if let doc = doc {
            knownContentVersion = doc.pointee.content_version
        }
        let vp = viewport()
        state.finishCaret(rows: vp.rows, cells: vp.cells)
        pullScrollFromState()
        updateStatus()
        restartBlink()
        startScanTimer()
        needsDisplay = true
    }

    /* A reload installed a fresh state and restored its view anchor; sync
     * the derived rows/status without revealing the caret, so an inactive
     * pane keeps its restored scroll (the core reveal already ran for the
     * focused pane and for wrap). */
    func settleAfterViewRestore() {
        guard let doc = doc else { return }
        knownContentVersion = doc.pointee.content_version
        rowCache.clear()
        pullScrollFromState()
        syncHighlightsWithDocument()
        updateStatus()
        restartBlink()
        startScanTimer()
        needsDisplay = true
    }

    private func eolMarks(doc: UnsafeMutablePointer<BrdDoc>, row: Int) -> [UInt32] {
        let eol = brd_doc_line(doc, Int32(row)).pointee.eol
        var marks: [UInt32] = []
        if eol == Self.eolLF || eol == Self.eolCRLF {
            marks.append(0x2193)
        }
        if eol == Self.eolCR || eol == Self.eolCRLF {
            marks.append(0x2190)
        }
        return marks
    }

    /* Project the composed byte range onto the visible rows: each visual
     * row keeps only the part of the range that falls inside its own line
     * window, so a wrap break splits the underline. */
    private func applyMarkedCells(rows: inout [PaintRow],
                                  marked: EditState.MarkedTextRange,
                                  state: EditState) {
        for i in rows.indices {
            let line = Int32(rows[i].line)
            guard line >= marked.row0 && line <= marked.row1 else { continue }
            let len = Int(state.lineLength(line))
            let from = marked.row0 == line ? Int(marked.col0) : 0
            let to = marked.row1 == line ? Int(marked.col1) : len
            guard to > from else { continue }
            let c0 = max(Int(state.cellOf(row: line, col: Int32(from))),
                         Int(rows[i].cellBase))
            let c1 = min(Int(state.cellOf(row: line, col: Int32(to))),
                         Int(rows[i].clipEndCell))
            if c1 > c0 {
                rows[i].markedCell0 = c0
                rows[i].markedCell1 = c1
            }
        }
    }

    /* MARK: - Scrolling */

    override func scrollWheel(with event: NSEvent) {
        performScroll(dx: event.scrollingDeltaX,
                      dy: event.scrollingDeltaY,
                      precise: event.hasPreciseScrollingDeltas,
                      shift: event.modifierFlags.contains(.shift),
                      control: event.modifierFlags.contains(.control))
    }

    func performScroll(dx: CGFloat, dy: CGFloat, precise: Bool,
                       shift: Bool, control: Bool) {
        /* Control+wheel is zoom (Windows habit); a trackpad pinch also
         * arrives as a scroll with control. */
        if control && dy != 0 {
            setFontSize(fontSize + (dy > 0 ? 1 : -1))
            return
        }
        var dx = dx
        var dy = dy
        /* Shift turns a vertical wheel into horizontal scrolling (Windows
         * habit); a trackpad's own horizontal delta always works. */
        if shift && dx == 0 {
            swap(&dx, &dy)
        }
        if dx != 0 {
            hScrollF -= precise ? dx * backingScale / metrics.cellW : dx * 3
        }
        if dy != 0 {
            vScrollF -= precise ? dy * backingScale / metrics.lineH : dy * 3
        }
        applyScrollFloats()
        startScanTimer()
        needsDisplay = true
    }

    override func setFrameSize(_ newSize: NSSize) {
        super.setFrameSize(newSize)
        refreshToolTipRect()
        applyScrollFloats()
        startScanTimer()
    }

    /* Clamp the fractional accumulators against the document and publish
     * the integer offsets into BrdView. With wrap the extent is visual
     * rows and the horizontal range only exists below the width floor. */
    private func applyScrollFloats() {
        guard let state = state else { return }
        let vp = viewport()
        let oldV = state.view.v_scroll
        let oldH = state.view.h_scroll
        state.syncWrap(widthCells: vp.cells, visibleRows: vp.rows)
        /* A width/shape change re-pins the viewport; the fractional
         * accumulators must follow it instead of restoring the old row. */
        if state.view.v_scroll != oldV || state.view.h_scroll != oldH {
            vScrollF = CGFloat(state.view.v_scroll)
            hScrollF = CGFloat(state.view.h_scroll)
        }
        let maxV = EditGeometry.maxScrollV(rows: state.totalRows,
                                           visibleRows: vp.rows)
        let maxH: Int
        if state.wrapEnabled {
            maxH = max(0, state.wrapWidthCells - vp.cells)
        } else {
            var maxCells = Int(doc?.pointee.max_cells ?? 0)
            if (state.view.vspace || state.view.sel_mode == BRD_SEL_BLOCK)
                && state.view.caret_cell >= 0 {
                maxCells = max(maxCells, Int(state.view.caret_cell) + 1)
            }
            maxH = EditGeometry.maxScrollH(maxCells: maxCells,
                                           visibleCells: vp.cells)
        }
        vScrollF = min(max(0, vScrollF), CGFloat(maxV))
        hScrollF = min(max(0, hScrollF), CGFloat(maxH))
        state.setScroll(vScroll: Int32(vScrollF.rounded(.down)),
                        hScroll: Int32(hScrollF.rounded(.down)))
    }

    private func pullScrollFromState() {
        guard let state = state else { return }
        hScrollF = CGFloat(state.view.h_scroll)
        vScrollF = CGFloat(state.view.v_scroll)
    }

    /* MARK: - View options */

    @discardableResult
    func setFontSize(_ points: CGFloat) -> CGFloat {
        let clamped = min(max(points, 6), 72)
        guard clamped != fontSize else { return fontSize }
        fontSize = clamped
        metrics = GridMetrics.make(size: clamped, scale: backingScale)
        if let state = state {
            let vp = viewport()
            state.finishCaret(rows: vp.rows, cells: vp.cells)
        }
        pullScrollFromState()
        updateStatus()
        startScanTimer()
        needsDisplay = true
        return fontSize
    }

    /* Virtual-space policy is per pane; a toggle can clamp a virtual
     * caret, so scroll and status are settled immediately. */
    func setVirtualSpace(_ on: Bool) {
        guard let state = state, state.vspaceEnabled != on else { return }
        state.setVspace(on)
        let vp = viewport()
        state.finishCaret(rows: vp.rows, cells: vp.cells)
        pullScrollFromState()
        updateStatus()
        startScanTimer()
        needsDisplay = true
    }

    func setShowLineNumbers(_ on: Bool) {
        guard on != showLineNumbers else { return }
        showLineNumbers = on
        if let state = state {
            let vp = viewport()
            state.finishCaret(rows: vp.rows, cells: vp.cells)
        }
        pullScrollFromState()
        updateStatus()
        startScanTimer()
        needsDisplay = true
    }

    /* Soft wrap toggle: the layout is rebuilt for the current pane width
     * and a visible caret is revealed again; a caret parked off screen
     * keeps the viewport content in place. */
    func setWordWrap(_ on: Bool) {
        guard on != wordWrap else { return }
        wordWrap = on
        guard let state = state else { return }
        let vp = viewport()
        let reveal = state.caretInViewport(rows: vp.rows, cells: vp.cells)
        state.setWrap(on)
        if reveal {
            state.finishCaret(rows: vp.rows, cells: vp.cells)
        } else {
            state.syncWrap(widthCells: vp.cells, visibleRows: vp.rows)
            state.clampScroll(rows: vp.rows, cells: vp.cells)
        }
        pullScrollFromState()
        updateStatus()
        startScanTimer()
        needsDisplay = true
    }

    /* Settings-window display switches write the same store fields as the
     * View menu; the controller fans the values out to every pane. */
    func applyDisplay(lineNumbers: Bool, wrap: Bool, invisibles: Bool,
                      crosshair: Bool, brackets: Bool) {
        setShowLineNumbers(lineNumbers)
        setWordWrap(wrap)
        guard let state = state else { return }
        var changed = false
        if state.showInvisibles != invisibles {
            state.setShowInvisibles(invisibles)
            changed = true
        }
        if state.showCrosshair != crosshair {
            state.setCrosshair(crosshair)
            changed = true
        }
        if state.showHighlightBrackets != brackets {
            state.setHighlightBrackets(brackets)
            changed = true
        }
        if changed {
            refreshStatus()
            needsDisplay = true
        }
    }

    func caretInViewport() -> Bool {
        guard let state = state else { return false }
        let vp = viewport()
        return state.caretInViewport(rows: vp.rows, cells: vp.cells)
    }

    /* Per-type indentation policy: virtual space is per pane; a tab-size
     * change rewrites document cells, so repair the caret and re-sync wrap. */
    func applyIndent(vspace: Bool, tabChanged: Bool, caretWasVisible: Bool) {
        setVirtualSpace(vspace)
        guard let state = state, tabChanged else { return }
        rowCache.clear()
        state.repairAfterTabChange()
        let vp = viewport()
        if caretWasVisible && isEditorFocused {
            state.finishCaret(rows: vp.rows, cells: vp.cells)
        } else {
            state.syncWrap(widthCells: vp.cells, visibleRows: vp.rows)
            state.clampScroll(rows: vp.rows, cells: vp.cells)
        }
        pullScrollFromState()
        startScanTimer()
        updateStatus()
        needsDisplay = true
    }

    /* MARK: - View persistence */

    func capturePersist() -> BrdViewPersist? {
        guard let state = state else { return nil }
        guard let session = session else { return state.capturePersist() }
        var opts = BrdSaveOpts()
        opts.encoding = session.encoding
        opts.eol_override = session.eolPolicy
        opts.bom = session.bom
        return state.capturePersist(diskOpts: opts)
    }

    func restorePersist(_ persist: BrdViewPersist) {
        guard let state = state else { return }
        let vp = viewport()
        state.syncWrap(widthCells: vp.cells, visibleRows: vp.rows)
        state.restorePersist(persist)
        state.finishCaret(rows: vp.rows, cells: vp.cells)
        hScrollF = CGFloat(state.view.h_scroll)
        vScrollF = CGFloat(state.view.v_scroll)
        applyScrollFloats()
        pullScrollFromState()
        updateStatus()
        startScanTimer()
        needsDisplay = true
    }

    /* A sibling pane edited the shared document: its EditState has already
     * mapped the caret/selection; reveal it and repaint. */
    func refreshAfterForeignEdit() {
        guard let state = state else { return }
        syncHighlightsWithDocument()
        /* A sibling pane's scroll is platform-owned: keep it (clamped)
         * instead of revealing the mapped caret. */
        let vp = viewport()
        state.syncWrap(widthCells: vp.cells, visibleRows: vp.rows)
        state.clampScroll(rows: vp.rows, cells: vp.cells)
        pullScrollFromState()
        updateStatus()
        startScanTimer()
        needsDisplay = true
    }

    /* MARK: - Background layout scans */

    /* A document edit invalidates byte spans of the previous search. */
    private func syncHighlightsWithDocument() {
        guard let doc = doc else { return }
        let version = doc.pointee.content_version
        guard version != knownContentVersion else { return }
        knownContentVersion = version
        rowCache.clear()
        findHighlights = []
        currentMatch = nil
        startScanTimer()
    }

    /* Edit hook for the controller and afterCommand: the document head
     * may have moved the language detector, and the scans and the row
     * cache must follow the new version. */
    func documentDidChange() {
        syncHighlightsWithDocument()
        state?.refreshBrackets()
        startScanTimer()
        updateStatus()
        needsDisplay = true
    }

    private func startScanTimer() {
        guard state != nil, scanTimer == nil else { return }
        scanTimer = Timer.scheduledTimer(withTimeInterval: 0.015, repeats: true) {
            [weak self] _ in
            self?.stepScans()
        }
    }

    private func stopScanTimer() {
        scanTimer?.invalidate()
        scanTimer = nil
    }

    func stepScans() {
        guard let state = state, let doc = doc else {
            stopScanTimer()
            return
        }
        var more = false
        let vp0 = viewport()
        state.syncWrap(widthCells: vp0.cells, visibleRows: vp0.rows)
        let beforeTotal = state.totalRows
        let wrapWas = state.wrapScanPending
        let maxBefore = doc.pointee.max_cells
        if wrapWas || doc.pointee.max_scan_active {
            _ = state.wrapScanStep()
            if state.totalRows != beforeTotal
                || state.wrapScanPending != wrapWas
                || doc.pointee.max_cells != maxBefore {
                state.clampScroll(rows: vp0.rows, cells: vp0.cells)
                pullScrollFromState()
                applyScrollFloats()
                needsDisplay = true
            }
            more = more || state.wrapScanPending || doc.pointee.max_scan_active
        }
        let vp2 = viewport()
        let lines = visibleLineRange(state, rows: vp2.rows)
        brd_lex_pin_rows_for(doc, pinOwner, Int32(lines.0), Int32(lines.1))
        let validBefore = brd_lex_valid_to(doc)
        if brd_lex_scan_pending(doc) {
            let target = validBefore < UInt32(lines.1 + 1)
                ? Int32(lines.1 + max(1, vp2.rows)) : -1
            let start = ProcessInfo.processInfo.systemUptime
            while true {
                let call = ProcessInfo.processInfo.systemUptime
                let done = brd_lex_scan_to(doc, target, lexChunk)
                let dt = ProcessInfo.processInfo.systemUptime - call
                if dt > 0.004 {
                    lexChunk = max(4096, lexChunk / 2)
                } else if dt < 0.001 && lexChunk < 65536 {
                    lexChunk = min(65536, lexChunk * 2)
                }
                if done || ProcessInfo.processInfo.systemUptime - start >= 0.005 {
                    break
                }
            }
        }
        let repaired = brd_lex_republish_rows(doc, Int32(lines.0),
                                              Int32(lines.1), 128)
        if brd_lex_valid_to(doc) != validBefore || repaired > 0 {
            state.refreshBrackets()
            needsDisplay = true
        }
        if brd_lex_scan_pending(doc)
            || lexVisibleMissing(doc: doc, first: lines.0, last: lines.1) {
            more = true
        }
        if brd_diag_pending(doc) {
            let gen = brd_diag_gen(doc)
            let start = ProcessInfo.processInfo.systemUptime
            while true {
                _ = brd_diag_scan_step(doc, 32768)
                if !brd_diag_pending(doc) { break }
                if ProcessInfo.processInfo.systemUptime - start >= 0.002 {
                    break
                }
            }
            if brd_diag_gen(doc) != gen {
                updateStatus()
                needsDisplay = true
            }
            more = more || brd_diag_pending(doc)
        }
        if !more { stopScanTimer() }
    }

    private func currentTheme() -> RowPainter.Theme {
        effectiveAppearance.bestMatch(from: [.darkAqua, .aqua]) == .darkAqua
            ? .dark() : RowPainter.Theme()
    }

    private var fontVersion: Int { Int(fontSize * 100) }

    private func visibleLineRange(_ state: EditState, rows: Int)
        -> (Int, Int) {
        let lastLine = max(0, Int(state.lineCount) - 1)
        let first = min(max(0, Int(state.view.v_scroll)), lastLine)
        if state.wrapEnabled {
            guard let top = state.wrapRow(first) else { return (0, 0) }
            var last = Int(top.line)
            if rows > 1, let bottom = state.wrapRow(first + rows - 1) {
                last = Int(bottom.line)
            }
            return (Int(top.line), max(Int(top.line), last))
        }
        let last = min(Int(state.lineCount) - 1, first + max(0, rows - 1))
        return (first, max(first, last))
    }

    /* Doc-row band currently visible: the keep zone for deriv eviction. */
    func visibleBand() -> (Int32, Int32)? {
        guard let state = state else { return nil }
        let vp = viewport()
        let lines = visibleLineRange(state, rows: vp.rows)
        return (Int32(lines.0), Int32(lines.1))
    }

    /* The tier-A row store is direct-mapped: a long scan evicts the
     * viewport, and a scroll into evicted rows must be repaired by the
     * timer even when no scan is pending. Mirrors lex_visible_missing. */
    private func lexVisibleMissing(doc: UnsafeMutablePointer<BrdDoc>,
                                   first: Int, last: Int) -> Bool {
        guard !brd_lex_scan_failed(doc) else { return false }
        let validTo = brd_lex_valid_to(doc)
        var row = max(0, first)
        while row <= last {
            if UInt32(row) < validTo,
               !brd_lex_row_spans_ready(doc, Int32(row)),
               brd_doc_line_len(doc, Int32(row)) <= 32768,
               brd_doc_line(doc, Int32(row)).pointee.pad != 0xFFFF {
                return true
            }
            row += 1
        }
        return false
    }

    /* Published diagnostics of one logical line, clipped to a wrapped
     * visual row. `severity` covers the whole logical line so a wrapped
     * continuation keeps the gutter marker for diagnostics outside the
     * row's byte window. */
    private func diagnostics(doc: UnsafeMutablePointer<BrdDoc>,
                             state: EditState, line: Int,
                             byteFrom: UInt32, byteTo: UInt32?)
        -> (marks: [DiagMark], severity: UInt8?) {
        var spans: UnsafePointer<BrdDiagSpan>?
        var count: UInt32 = 0
        guard brd_diag_line_view(doc, Int32(line), &spans, &count) > 0,
              let spans = spans else { return ([], nil) }
        let warn = UInt8(BRD_DIAG_SEV_WARN.rawValue)
        var lineSeverity: UInt8?
        var marks: [DiagMark] = []
        for i in 0..<Int(count) {
            let span = spans[i]
            if lineSeverity == nil || span.severity != warn {
                lineSeverity = span.severity
            }
            var a = Int(span.start)
            var b = Int(span.end)
            if b <= a { b = a + 1 }
            if let to = byteTo {
                if a >= Int(to) { continue }
                b = min(b, Int(to))
            }
            if b <= Int(byteFrom) { continue }
            a = max(a, Int(byteFrom))
            if b <= a { continue }
            let c0 = Int(state.cellOf(row: Int32(line), col: Int32(a)))
            var c1 = Int(state.cellOf(row: Int32(line), col: Int32(b)))
            if c1 <= c0 { c1 = c0 + 1 }
            marks.append(DiagMark(cell0: c0, cell1: c1,
                                  severity: span.severity))
        }
        return (marks, lineSeverity)
    }

    override func viewDidChangeEffectiveAppearance() {
        super.viewDidChangeEffectiveAppearance()
        needsDisplay = true
    }

    /* MARK: - Status bar */

    private func updateStatus() {
        guard let session = session, let state = state else {
            onStatusChanged?(StatusInfo())
            return
        }
        var info = StatusInfo()
        let pos = state.charColumn()
        info.position = (state.overwriteEnabled ? "OVR  " : "")
            + "Ln \(pos.line), Col \(pos.column)"
        info.character = Self.formatCodepoints(state.caretCodepoints())
        info.encoding = String(cString: brd_enc_name(session.encoding))
            + (session.bom ? ", BOM" : "")
        info.eol = session.eolSummary
        var diagnostics = ""
        if session.escapeCount > 0 {
            diagnostics = "×\(session.escapeCount)"
        }
        if session.isBinary {
            diagnostics += diagnostics.isEmpty ? "bin" : " bin"
        }
        let counts = session.diagCounts
        let cut = session.diagTruncated
        if counts.errors > 0 {
            let count = cut ? "\(counts.errors)+" : "\(counts.errors)"
            diagnostics += diagnostics.isEmpty ? "\(count) err"
                                                : " \(count) err"
        }
        if counts.warnings > 0 {
            let count = cut ? "\(counts.warnings)+" : "\(counts.warnings)"
            diagnostics += diagnostics.isEmpty ? "\(count) warn"
                                                : " \(count) warn"
        }
        info.diagnostics = diagnostics
        if let notice = noticeText {
            info.pending = notice
        } else if session.diskPending {
            switch session.lastDiskNotice?.state {
            case .missing?: info.pending = "file deleted"
            case .inaccessible?: info.pending = "disk unreadable"
            default: info.pending = "changed on disk"
            }
        }
        onStatusChanged?(info)
    }

    func refreshStatus() { updateStatus() }

    private func wireEditFailure() {
        state?.onEditFailure = { [weak self] kind in
            self?.showEditFailure(kind)
        }
    }

    private func showEditFailure(_ kind: BrdOomKind) {
        let text: String
        if kind == BRD_OOM_KIND_MEMORY {
            text = "not enough memory"
        } else if kind == BRD_OOM_KIND_DOC_LIMIT {
            text = "document size limit"
        } else if kind == BRD_OOM_KIND_HISTORY {
            text = "undo history limit"
        } else {
            return
        }
        showNotice(text)
    }

    /* One transient status notice; a newer one wins and resets the timer. */
    func showNotice(_ text: String) {
        noticeGeneration += 1
        let generation = noticeGeneration
        noticeText = text
        updateStatus()
        DispatchQueue.main.asyncAfter(deadline: .now() + Self.noticeSeconds) {
            [weak self] in
            guard let self, self.noticeGeneration == generation else { return }
            self.noticeText = nil
            self.updateStatus()
        }
    }

    private static let noticeSeconds = 7.0

    @objc func nextProblem(_ sender: Any?) { gotoProblem(backward: false) }

    @objc func previousProblem(_ sender: Any?) { gotoProblem(backward: true) }

    private func gotoProblem(backward: Bool) {
        commitComposition()
        guard let state = state else { return }
        guard state.goToDiagnostic(backward: backward) else {
            NSSound.beep()
            return
        }
        afterCommand(state)
    }

    @objc func nextUndecodable(_ sender: Any?) {
        gotoUndecodable(backward: false)
    }

    @objc func previousUndecodable(_ sender: Any?) {
        gotoUndecodable(backward: true)
    }

    private func gotoUndecodable(backward: Bool) {
        commitComposition()
        guard let state = state else { return }
        guard state.goToUndecodable(backward: backward) else {
            NSSound.beep()
            return
        }
        afterCommand(state)
    }

    @objc func convertIndentToSpaces(_ sender: Any?) {
        runLineCommand { $0.convertIndent(spaces: true) }
    }

    @objc func convertIndentToTabs(_ sender: Any?) {
        runLineCommand { $0.convertIndent(spaces: false) }
    }

    @objc func trimTrailingWhitespace(_ sender: Any?) {
        runLineCommand { $0.trimTrailingWhitespace() }
    }

    @objc func deleteLine(_ sender: Any?) {
        runLineCommand { $0.deleteLine() }
    }

    /* Controller-side prompt target: the caller parsed and clamped the
     * 1-based line number. */
    func goToLine(_ line: Int) {
        runLineCommand { $0.goToLine(line) }
    }

    private func runLineCommand(_ run: (EditState) -> Bool) {
        commitComposition()
        guard let state = state else { return }
        guard run(state) else {
            NSSound.beep()
            return
        }
        afterCommand(state)
    }

    /* Tooltip over an error span (or anywhere in the error's gutter row).
     * The mapping mirrors the mouse hit-test, including wrap and h-scroll. */
    func view(_ view: NSView, stringForToolTip tag: NSView.ToolTipTag,
              point: NSPoint, userData data: UnsafeMutableRawPointer?) -> String {
        guard diagTipsEnabled, let state = state, let doc = doc else {
            return ""
        }
        let scale = backingScale
        let gutter = gutterWidth(state)
        let pxX = point.x * scale
        let pxY = point.y * scale
        let visual = Int(EditGeometry.row(pxY: pxY, metrics: metrics)
                         + Int(state.view.v_scroll))
        guard visual < state.totalRows else { return "" }
        let line: Int32
        var cell: Int32
        if state.wrapEnabled {
            guard let wr = state.wrapRow(visual) else { return "" }
            line = wr.line
            cell = Int32(EditGeometry.cell(pxX: pxX, gutter: gutter,
                                           metrics: metrics))
                + Int32(wr.start_cell) + state.view.h_scroll
        } else {
            line = Int32(max(0, visual))
            cell = Int32(EditGeometry.cell(pxX: pxX, gutter: gutter,
                                           metrics: metrics))
                + state.view.h_scroll
        }
        var spans: UnsafePointer<BrdDiagSpan>?
        var count: UInt32 = 0
        guard brd_diag_line_view(doc, line, &spans, &count) > 0,
              let spans = spans else { return "" }
        let warn = UInt8(BRD_DIAG_SEV_WARN.rawValue)
        if pxX < gutter {
            var best = spans[0]
            for i in 0..<Int(count) where spans[i].severity != warn {
                best = spans[i]
                break
            }
            return String(cString: brd_diag_message(best.code))
        }
        guard let col = state.colOfCell(row: line, cell: max(0, cell)) else {
            return ""
        }
        var hit: BrdDiagSpan?
        for i in 0..<Int(count) {
            let span = spans[i]
            let covers: Bool
            if span.end <= span.start {
                covers = col == span.start
            } else {
                covers = col >= span.start && col < span.end
            }
            if !covers { continue }
            if hit == nil || (hit!.severity == warn && span.severity != warn) {
                hit = span
            }
        }
        if let hit = hit {
            return String(cString: brd_diag_message(hit.code))
        }
        return ""
    }

    private static func formatCodepoints(_ codepoints: [UInt32]) -> String {
        guard !codepoints.isEmpty else { return "" }
        return codepoints.map { cp -> String in
            if cp >= 0xDC00 && cp <= 0xDCFF {
                return String(format: "byte 0x%02X", cp - 0xDC00)
            }
            return String(format: "U+%04X", cp)
        }.joined(separator: "+")
    }

    /* MARK: - Keyboard */

    /* Event fields the key logic needs; the debug seam builds one without
     * an NSEvent, the real handler copies them from the event. */
    struct KeyStroke {
        var characters: String?
        var charactersIgnoringModifiers: String?
        var keyCode: UInt16
        var modifiers: NSEvent.ModifierFlags
    }

    override func keyDown(with event: NSEvent) {
        let key = KeyStroke(
            characters: event.characters,
            charactersIgnoringModifiers: event.charactersIgnoringModifiers,
            keyCode: event.keyCode,
            modifiers: event.modifierFlags
                .intersection(.deviceIndependentFlagsMask))
        handleKey(key, useInputContext: true, event: event)
    }

    func handleKey(_ key: KeyStroke, useInputContext: Bool,
                   event: NSEvent?) {
        guard let state = state else {
            if let event = event { super.keyDown(with: event) }
            return
        }
        let flags = key.modifiers
        let extend = flags.contains(.shift)
        let vp = viewport()
        let scalar = Int(key.charactersIgnoringModifiers?
            .unicodeScalars.first?.value ?? 0)
        if scalar == NSF8FunctionKey {
            commitComposition()
            gotoProblem(backward: flags.contains(.shift))
            return
        }

        /* A live composition owns the keyboard: arrows, Enter, Escape and
         * Delete edit the marked text, not the document. Application
         * chords still win — they commit the composition first so undo and
         * the clipboard never run over an open group. */
        if state.hasMarkedText {
            if flags.contains(.command) || flags.contains(.control) {
                state.unmarkText()
                needsDisplay = true
            } else if let event = event {
                interpretKeyEvents([event])
                return
            }
        }

        /* Navigation runs before the Cmd/Ctrl branches: Cmd+arrows are
         * real commands (line/doc start and end), not text shortcuts. */
        if handleNavigation(scalar, state: state, flags: flags, extend: extend,
                            vp: vp) {
            afterCommand(state)
            return
        }

        /* Command/Control chords never fall through to text input: an
         * unhandled shortcut must not type its letter. */
        if flags.contains(.command) {
            if handleCommandKey(key, flags: flags) { afterCommand(state) }
            else if let event = event { super.keyDown(with: event) }
            return
        }
        if flags.contains(.control) {
            if handleControlKey(key, flags: flags) { afterCommand(state) }
            else if let event = event { super.keyDown(with: event) }
            return
        }

        switch scalar {
        case NSInsertFunctionKey:
            state.toggleOverwrite()
        case NSDeleteFunctionKey:
            if flags.contains(.option) { state.deleteWordForward() }
            else { state.deleteForward() }
        case 0x7F, 0x08:
            if flags.contains(.option) { state.deleteWordBackward() }
            else { state.backspace() }
        case 0x0D, 0x0A, 0x03:
            state.insertNewline()
        case 0x09:
            state.insertTab(outdent: flags.contains(.shift))
        case 0x19: /* NSBackTabCharacter: Shift+Tab on mac */
            state.insertTab(outdent: true)
        case 0x1B:
            if useInputContext, let event = event {
                interpretKeyEvents([event])
            } else {
                let cancelled = state.cancelMarkedText()
                if !cancelled { _ = state.clearSelection() }
                afterCommand(state)
            }
            return
        default:
            if useInputContext, let event = event {
                /* The input context shapes dead keys, Option alternatives
                 * and every keyboard layout; it calls back through
                 * insertText. */
                interpretKeyEvents([event])
            } else {
                state.insertText(key.characters ?? "")
                afterCommand(state)
            }
            return
        }
        afterCommand(state)
    }

    private func handleNavigation(_ scalar: Int, state: EditState,
                                  flags: NSEvent.ModifierFlags,
                                  extend: Bool,
                                  vp: (rows: Int, cells: Int, gutter: CGFloat)) -> Bool {
        switch scalar {
        case NSLeftArrowFunctionKey:
            if flags.contains(.option) && extend {
                state.blockMove(.left)
            } else if flags.contains(.option) {
                state.move(.wordLeft, extend: extend, visibleRows: vp.rows,
                           visibleCells: vp.cells)
            } else if flags.contains(.command) {
                state.move(.lineStart, extend: extend, visibleRows: vp.rows,
                           visibleCells: vp.cells)
            } else {
                state.move(.left, extend: extend, visibleRows: vp.rows,
                           visibleCells: vp.cells)
            }
        case NSRightArrowFunctionKey:
            if flags.contains(.option) && extend {
                state.blockMove(.right)
            } else if flags.contains(.option) {
                state.move(.wordRight, extend: extend, visibleRows: vp.rows,
                           visibleCells: vp.cells)
            } else if flags.contains(.command) {
                state.move(.lineEnd, extend: extend, visibleRows: vp.rows,
                           visibleCells: vp.cells)
            } else {
                state.move(.right, extend: extend, visibleRows: vp.rows,
                           visibleCells: vp.cells)
            }
        case NSUpArrowFunctionKey:
            if flags.contains(.command) {
                state.move(.documentStart, extend: extend, visibleRows: vp.rows,
                           visibleCells: vp.cells)
            } else if flags.contains(.option) && extend {
                state.blockMove(.lineUp)
            } else if flags.contains(.option) {
                state.move(.pageUp, extend: extend, visibleRows: vp.rows,
                           visibleCells: vp.cells)
            } else {
                state.move(.lineUp, extend: extend, visibleRows: vp.rows,
                           visibleCells: vp.cells)
            }
        case NSDownArrowFunctionKey:
            if flags.contains(.command) {
                state.move(.documentEnd, extend: extend, visibleRows: vp.rows,
                           visibleCells: vp.cells)
            } else if flags.contains(.option) && extend {
                state.blockMove(.lineDown)
            } else if flags.contains(.option) {
                state.move(.pageDown, extend: extend, visibleRows: vp.rows,
                           visibleCells: vp.cells)
            } else {
                state.move(.lineDown, extend: extend, visibleRows: vp.rows,
                           visibleCells: vp.cells)
            }
        case NSHomeFunctionKey:
            if state.blockActive {
                state.blockHome()
            } else {
                state.move(.lineStart, extend: extend, visibleRows: vp.rows,
                           visibleCells: vp.cells)
            }
        case NSEndFunctionKey:
            if state.blockActive {
                state.blockEnd()
            } else {
                state.move(.lineEnd, extend: extend, visibleRows: vp.rows,
                           visibleCells: vp.cells)
            }
        case NSPageUpFunctionKey:
            if flags.contains(.option) && extend {
                state.blockPage(up: true, rows: vp.rows)
            } else {
                state.move(.pageUp, extend: extend, visibleRows: vp.rows,
                           visibleCells: vp.cells)
            }
        case NSPageDownFunctionKey:
            if flags.contains(.option) && extend {
                state.blockPage(up: false, rows: vp.rows)
            } else {
                state.move(.pageDown, extend: extend, visibleRows: vp.rows,
                           visibleCells: vp.cells)
            }
        default:
            return false
        }
        return true
    }

    /* Cmd is the mac binding (the Edit menu carries the same shortcuts);
     * the keyDown path stays as a fallback for a disabled menu item. */
    private func handleCommandKey(_ key: KeyStroke,
                                  flags: NSEvent.ModifierFlags) -> Bool {
        guard let state = state else { return false }
        if isLetter(key, "z", ansiCode: 6) {
            return flags.contains(.shift) ? state.redo() : state.undo()
        }
        if isLetter(key, "a", ansiCode: 0) {
            return state.selectAll()
        }
        if isLetter(key, "c", ansiCode: 8) { return performCopy() }
        if isLetter(key, "x", ansiCode: 7) { return performCut() }
        if isLetter(key, "v", ansiCode: 9) {
            return flags.contains(.shift) ? performPaste(forcePlain: true)
                                          : performPaste()
        }
        return false
    }

    /* Windows habit: Ctrl+Z / Ctrl+Shift+Z / Ctrl+Y work as aliases. */
    private func handleControlKey(_ key: KeyStroke,
                                  flags: NSEvent.ModifierFlags) -> Bool {
        guard let state = state else { return false }
        if isLetter(key, "z", ansiCode: 6) {
            return flags.contains(.shift) ? state.redo() : state.undo()
        }
        if isLetter(key, "y", ansiCode: 16) {
            return state.redo()
        }
        if isLetter(key, "c", ansiCode: 8) { return performCopy() }
        if isLetter(key, "x", ansiCode: 7) { return performCut() }
        if isLetter(key, "v", ansiCode: 9) {
            return flags.contains(.shift) ? performPaste(forcePlain: true)
                                          : performPaste()
        }
        return false
    }

    /* Shortcut letters arrive layout-dependent: on a Cyrillic layout the
     * produced character is not Latin, so fall back to the ANSI position.
     * A Latin character from a non-ANSI layout still matches by character. */
    private func isLetter(_ key: KeyStroke, _ letter: Character,
                          ansiCode: UInt16) -> Bool {
        let chars = key.charactersIgnoringModifiers?.lowercased() ?? ""
        if chars == String(letter) { return true }
        if let scalar = chars.unicodeScalars.first, scalar.value > 0x7F {
            return key.keyCode == ansiCode
        }
        return false
    }

    /* MARK: - Input client */

    /* Any non-IME command keeps the composed text but ends the marking,
     * so the open undo group never spans an unrelated edit. */
    func commitComposition() {
        guard let state = state, state.hasMarkedText else { return }
        state.unmarkText()
        afterCommand(state)
    }

    /* Window key loss ends the composition; the input context has to drop
     * its session too, or the IME keeps composing what the client has
     * already committed. */
    func discardComposition() {
        inputContext?.discardMarkedText()
        guard let state = state, state.hasMarkedText else { return }
        state.unmarkText()
        afterCommand(state)
    }

    private func composedString(_ string: Any) -> String {
        if let s = string as? String { return s }
        if let a = string as? NSAttributedString { return a.string }
        return ""
    }

    func insertText(_ string: Any, replacementRange: NSRange) {
        guard let state = state else { return }
        if state.hasMarkedText {
            _ = state.commitMarkedText(composedString(string))
        } else if replacementRange.location != NSNotFound {
            _ = state.replaceText(byteRange: replacementRange,
                                  with: composedString(string))
        } else {
            _ = state.insertText(composedString(string))
        }
        afterCommand(state)
    }

    func setMarkedText(_ string: Any, selectedRange: NSRange,
                       replacementRange: NSRange) {
        guard let state = state else { return }
        _ = state.setMarkedText(composedString(string),
                                replacing: replacementRange)
        afterCommand(state)
    }

    func unmarkText() {
        guard let state = state else { return }
        state.unmarkText()
        afterCommand(state)
    }

    func hasMarkedText() -> Bool {
        state?.hasMarkedText ?? false
    }

    func markedRange() -> NSRange {
        guard let state = state, let range = state.markedText else {
            return NSRange(location: NSNotFound, length: 0)
        }
        let start = state.byteOffset(row: range.row0, col: range.col0)
        let end = state.byteOffset(row: range.row1, col: range.col1)
        return NSRange(location: start, length: max(0, end - start))
    }

    func selectedRange() -> NSRange {
        guard let state = state else { return NSRange(location: 0, length: 0) }
        if let range = state.markedText {
            /* The caret sits at the composed text's end; clause selection
             * inside the marked range is not rendered yet. */
            let end = state.byteOffset(row: range.row1, col: range.col1)
            return NSRange(location: end, length: 0)
        }
        if state.view.has_selection && state.view.sel_mode == BRD_SEL_STREAM {
            let start = state.byteOffset(row: state.view.sel_row0,
                                         col: state.view.sel_col0)
            let end = state.byteOffset(row: state.view.sel_row1,
                                       col: state.view.sel_col1)
            return NSRange(location: start, length: max(0, end - start))
        }
        return NSRange(location: state.byteOffset(row: state.view.caret_row,
                                                  col: state.view.caret_col),
                       length: 0)
    }

    func attributedSubstring(forProposedRange range: NSRange,
                             actualRange: NSRangePointer?) -> NSAttributedString? {
        guard let state = state,
              let (text, used) = state.substring(byteRange: range) else {
            return nil
        }
        actualRange?.pointee = used
        return NSAttributedString(string: text)
    }

    func validAttributesForMarkedText() -> [NSAttributedString.Key] { [] }

    func firstRect(forCharacterRange range: NSRange,
                   actualRange: NSRangePointer?) -> NSRect {
        guard let state = state, let window = window else { return .zero }
        let offset = range.location == NSNotFound
            ? selectedRange().location : range.location
        guard let pos = state.bytePosition(atByteOffset: offset) else {
            return .zero
        }
        if range.location == NSNotFound {
            actualRange?.pointee = NSRange(location: offset, length: 0)
        } else {
            actualRange?.pointee = range
        }
        let scale = backingScale
        let vp = viewport()
        let cell = state.cellOf(row: pos.row, col: pos.col)
        let px = EditGeometry.caretRect(
            row: Int(pos.row), cell: Int(cell), metrics: metrics,
            hScroll: Int(state.view.h_scroll),
            vScroll: Int(state.view.v_scroll),
            viewPxH: bounds.height * scale, width: 2 * scale,
            gutter: vp.gutter)
        let local = EditGeometry.viewRect(fromPainter: px,
                                          viewPxH: bounds.height * scale,
                                          scale: scale)
        let top = convert(NSPoint(x: local.minX, y: local.minY), to: nil)
        let bottom = convert(NSPoint(x: local.minX, y: local.maxY),
                             to: nil)
        let screenTop = window.convertPoint(toScreen: top)
        let screenBottom = window.convertPoint(toScreen: bottom)
        let height = max(abs(screenTop.y - screenBottom.y),
                         metrics.lineH / scale)
        return NSRect(x: screenTop.x, y: min(screenTop.y, screenBottom.y),
                      width: 2, height: height)
    }

    func characterIndex(for point: NSPoint) -> Int {
        guard let state = state, let window = window else { return 0 }
        let inWindow = window.convertPoint(fromScreen: point)
        let p = pointCell(at: convert(inWindow, from: nil))
        let row = min(max(0, p.row), max(0, state.lineCount - 1))
        let cell = max(0, p.cell)
        guard let col = state.colOfCell(row: row, cell: cell) else {
            return state.byteOffset(row: state.view.caret_row,
                                    col: state.view.caret_col)
        }
        return state.byteOffset(row: row, col: Int32(min(col, UInt32(Int32.max))))
    }

    override func doCommand(by selector: Selector) {
        guard let state = state else {
            super.doCommand(by: selector)
            return
        }
        let name = NSStringFromSelector(selector)
        if name == "cancelOperation:" {
            let cancelled = state.cancelMarkedText()
            let cleared = cancelled ? true : state.clearSelection()
            if cancelled || cleared { afterCommand(state) }
            return
        }
        /* Movement and editing selectors arrive while an input method
         * declined a key: keep the composed text and end the marking. */
        if state.hasMarkedText { state.unmarkText() }
        let vp = viewport()
        var changed = false
        switch name {
        case "insertNewline:", "insertParagraphSeparator:", "insertLineBreak:":
            changed = state.insertNewline()
        case "insertTab:":
            changed = state.insertTab()
        case "insertBacktab:":
            changed = state.insertTab(outdent: true)
        case "deleteBackward:", "deleteBackwardByDecomposingPreviousCharacter:":
            changed = state.backspace()
        case "deleteForward:":
            changed = state.deleteForward()
        case "deleteWordBackward:":
            changed = state.deleteWordBackward()
        case "deleteWordForward:":
            changed = state.deleteWordForward()
        case "moveLeft:":
            changed = state.move(.left, extend: false, visibleRows: vp.rows,
                                 visibleCells: vp.cells)
        case "moveRight:":
            changed = state.move(.right, extend: false, visibleRows: vp.rows,
                                 visibleCells: vp.cells)
        case "moveUp:":
            changed = state.move(.lineUp, extend: false, visibleRows: vp.rows,
                                 visibleCells: vp.cells)
        case "moveDown:":
            changed = state.move(.lineDown, extend: false, visibleRows: vp.rows,
                                 visibleCells: vp.cells)
        case "moveWordLeft:":
            changed = state.move(.wordLeft, extend: false,
                                 visibleRows: vp.rows, visibleCells: vp.cells)
        case "moveWordRight:":
            changed = state.move(.wordRight, extend: false,
                                 visibleRows: vp.rows, visibleCells: vp.cells)
        case "moveToBeginningOfLine:":
            changed = state.move(.lineStart, extend: false,
                                 visibleRows: vp.rows, visibleCells: vp.cells)
        case "moveToEndOfLine:":
            changed = state.move(.lineEnd, extend: false,
                                 visibleRows: vp.rows, visibleCells: vp.cells)
        case "moveToBeginningOfDocument:":
            changed = state.move(.documentStart, extend: false,
                                 visibleRows: vp.rows, visibleCells: vp.cells)
        case "moveToEndOfDocument:":
            changed = state.move(.documentEnd, extend: false,
                                 visibleRows: vp.rows, visibleCells: vp.cells)
        case "pageUp:":
            changed = state.move(.pageUp, extend: false, visibleRows: vp.rows,
                                 visibleCells: vp.cells)
        case "pageDown:":
            changed = state.move(.pageDown, extend: false, visibleRows: vp.rows,
                                 visibleCells: vp.cells)
        case "selectAll:":
            changed = state.selectAll()
        default:
            super.doCommand(by: selector)
            return
        }
        if changed { afterCommand(state) }
    }

    /* MARK: - Clipboard */

    private func performCopy() -> Bool {
        guard let state = state, state.canCopy else { return false }
        return state.copy()
    }

    private func performCut() -> Bool {
        guard let state = state, state.canCopy else { return false }
        return state.cut()
    }

    private func performPaste(forcePlain: Bool = false) -> Bool {
        guard let state = state else { return false }
        return state.paste(plain: forcePlain)
    }

    /* MARK: - Menu commands */

    @objc func undo(_ sender: Any?) {
        commitComposition()
        if let state = state, state.undo() { afterCommand(state) }
    }

    @objc func redo(_ sender: Any?) {
        commitComposition()
        if let state = state, state.redo() { afterCommand(state) }
    }

    @objc override func selectAll(_ sender: Any?) {
        commitComposition()
        if let state = state, state.selectAll() { afterCommand(state) }
    }

    @objc func toggleOverwrite(_ sender: Any?) {
        commitComposition()
        if let state = state {
            _ = state.toggleOverwrite()
            afterCommand(state)
        }
    }

    @objc func copy(_ sender: Any?) {
        commitComposition()
        if let state = state, performCopy() { afterCommand(state) }
    }

    @objc func cut(_ sender: Any?) {
        commitComposition()
        if let state = state, performCut() { afterCommand(state) }
    }

    @objc func paste(_ sender: Any?) {
        commitComposition()
        if let state = state, performPaste() { afterCommand(state) }
    }

    @objc func pastePlain(_ sender: Any?) {
        commitComposition()
        if let state = state, performPaste(forcePlain: true) {
            afterCommand(state)
        }
    }

    func validateMenuItem(_ menuItem: NSMenuItem) -> Bool {
        guard let state = state else { return false }
        if menuItem.action == #selector(undo(_:)) { return state.canUndo }
        if menuItem.action == #selector(redo(_:)) { return state.canRedo }
        if menuItem.action == #selector(selectAll(_:)) { return true }
        if menuItem.action == #selector(copy(_:))
            || menuItem.action == #selector(cut(_:)) {
            return state.canCopy
        }
        if menuItem.action == #selector(paste(_:))
            || menuItem.action == #selector(pastePlain(_:)) {
            return state.canPaste
        }
        if menuItem.action == #selector(toggleOverwrite(_:)) {
            menuItem.state = state.overwriteEnabled ? .on : .off
        }
        if menuItem.action == #selector(nextProblem(_:))
            || menuItem.action == #selector(previousProblem(_:)) {
            return (session?.diagCount ?? 0) > 0
        }
        if menuItem.action == #selector(nextUndecodable(_:))
            || menuItem.action == #selector(previousUndecodable(_:)) {
            return (session?.escapeCount ?? 0) > 0
        }
        if menuItem.action == #selector(convertIndentToSpaces(_:))
            || menuItem.action == #selector(convertIndentToTabs(_:))
            || menuItem.action == #selector(trimTrailingWhitespace(_:))
            || menuItem.action == #selector(deleteLine(_:)) {
            guard let doc else { return false }
            return brd_doc_has_text(doc)
        }
        return true
    }

    /* Every command tail: reveal the caret, keep the scroll in range,
     * restart the caret blink and the undo grouping window. */
    func afterCommand(_ state: EditState) {
        syncHighlightsWithDocument()
        let vp = viewport()
        state.finishCaret(rows: vp.rows, cells: vp.cells)
        pullScrollFromState()
        updateStatus()
        inputContext?.invalidateCharacterCoordinates()
        restartSeal()
        restartBlink()
        startScanTimer()
        needsDisplay = true
    }

    /* Core notification: the caret moved inside the core state. */
    private func coreCaretMoved() {
        updateStatus()
        inputContext?.invalidateCharacterCoordinates()
        restartBlink()
        needsDisplay = true
    }

    private func restartBlink() {
        blinkTimer?.invalidate()
        caretVisible = true
        blinkTimer = Timer.scheduledTimer(withTimeInterval: 0.5, repeats: true) {
            [weak self] _ in
            guard let self = self, self.isEditorFocused else { return }
            self.caretVisible.toggle()
            self.needsDisplay = true
        }
    }

    /* Windows seals the undo entry after UNDO_SEAL_MS on caret moves. */
    private func restartSeal() {
        sealTimer?.invalidate()
        sealTimer = Timer.scheduledTimer(withTimeInterval: 1.5, repeats: false) {
            [weak self] _ in
            self?.state?.tick()
            self?.state?.sealUndo()
        }
    }

    /* MARK: - Mouse */

    private func pointCell(at local: NSPoint,
                           clamped: Bool = true) -> (row: Int32, cell: Int32) {
        let scale = backingScale
        let row = EditGeometry.row(pxY: local.y * scale, metrics: metrics,
                                   clamped: clamped)
        let gutter = state.map { gutterWidth($0) } ?? 0
        let cell = EditGeometry.cell(pxX: local.x * scale, gutter: gutter,
                                     metrics: metrics, clamped: clamped)
        let hScroll = Int(state?.view.h_scroll ?? 0)
        let vScroll = Int(state?.view.v_scroll ?? 0)
        return (Int32(row + vScroll), Int32(cell + hScroll))
    }

    override func mouseDown(with event: NSEvent) {
        window?.makeFirstResponder(self)
        performMouseDown(at: convert(event.locationInWindow, from: nil),
                         flags: event.modifierFlags,
                         clickCount: event.clickCount)
    }

    func performMouseDown(at local: NSPoint, flags: NSEvent.ModifierFlags,
                          clickCount: Int = 1) {
        onFocus?(self)
        commitComposition()
        guard let state = state else { return }
        stopAutoscroll()
        let p = pointCell(at: local)
        dragCellRow = max(0, p.row)
        dragCellCol = max(0, p.cell)
        if flags.contains(.option) && !state.wrapEnabled {
            blockDrag = true
            state.beginBlock(row: p.row, cell: p.cell)
            let vp = viewport()
            state.finishCaret(rows: vp.rows, cells: vp.cells)
        } else if flags.contains(.shift) {
            blockDrag = state.view.sel_mode == BRD_SEL_BLOCK
            state.shiftClick(row: p.row, cell: p.cell)
            if blockDrag {
                let vp = viewport()
                state.finishCaret(rows: vp.rows, cells: vp.cells)
            }
        } else {
            blockDrag = false
            if clickCount >= 3 {
                state.lineClick(row: p.row, cell: p.cell)
            } else if clickCount == 2 {
                state.wordClick(row: p.row, cell: p.cell)
            } else {
                state.click(row: p.row, cell: p.cell)
            }
        }
        pullScrollFromState()
        updateStatus()
        restartSeal()
        restartBlink()
        needsDisplay = true
    }

    override func mouseDragged(with event: NSEvent) {
        performMouseDragged(at: convert(event.locationInWindow, from: nil))
    }

    override func mouseUp(with event: NSEvent) {
        stopAutoscroll()
        state?.dragEnd()
        super.mouseUp(with: event)
    }

    func performMouseDragged(at local: NSPoint) {
        guard let state = state else { return }
        let p = pointCell(at: local, clamped: false)
        let vp = viewport()
        let top = Int(state.view.v_scroll)
        let left = Int(state.view.h_scroll)
        let last = max(0, Int(state.totalRows) - 1)
        let bottom = min(top + vp.rows - 1, last)
        let right = left + vp.cells - 1
        var dx = 0
        if Int(p.cell) < left { dx = -1 } else if Int(p.cell) > right { dx = 1 }
        var dy = 0
        if Int(p.row) < top { dy = top > 0 ? -1 : 0 }
        else if Int(p.row) > bottom { dy = bottom < last ? 1 : 0 }
        setAutoscroll(dx: dx, dy: dy)
        let row = min(max(Int(p.row), top), bottom)
        let cell = min(max(Int(p.cell), left), right)
        dragCellRow = Int32(row)
        dragCellCol = Int32(max(0, cell))
        applyDrag(state: state, row: dragCellRow, cell: dragCellCol)
        updateStatus()
        needsDisplay = true
    }

    private func applyDrag(state: EditState, row: Int32, cell: Int32) {
        if blockDrag {
            if !state.extendBlock(row: row, cell: cell) {
                state.dragTo(row: row, cell: cell)
            }
        } else {
            state.dragTo(row: row, cell: cell)
        }
    }

    private func setAutoscroll(dx: Int, dy: Int) {
        dragAutoscrollDX = dx
        dragAutoscrollDY = dy
        guard dx != 0 || dy != 0 else {
            stopAutoscroll()
            return
        }
        guard dragAutoscrollTimer == nil else { return }
        dragAutoscrollTimer = Timer.scheduledTimer(withTimeInterval: 0.05,
                                                   repeats: true) {
            [weak self] _ in self?.autoscrollStep()
        }
    }

    func stopAutoscroll() {
        dragAutoscrollTimer?.invalidate()
        dragAutoscrollTimer = nil
        dragAutoscrollDX = 0
        dragAutoscrollDY = 0
    }

    /* One autoscroll tick: move the viewport by a row/cell and pull the
     * selection (or the BLOCK corner) to the new edge. */
    func autoscrollStep() {
        guard let state = state,
              dragAutoscrollDX != 0 || dragAutoscrollDY != 0 else { return }
        let vp = viewport()
        state.setScroll(vScroll: state.view.v_scroll + Int32(dragAutoscrollDY),
                        hScroll: state.view.h_scroll + Int32(dragAutoscrollDX))
        state.clampScroll(rows: vp.rows, cells: vp.cells)
        pullScrollFromState()
        let top = Int(state.view.v_scroll)
        let left = Int(state.view.h_scroll)
        let last = max(0, Int(state.totalRows) - 1)
        var row = Int(dragCellRow)
        if dragAutoscrollDY != 0 {
            row = dragAutoscrollDY > 0 ? top + vp.rows - 1 : top
        }
        row = min(max(0, row), last)
        var cell = Int(dragCellCol)
        if dragAutoscrollDX != 0 {
            cell = dragAutoscrollDX > 0 ? left + vp.cells - 1 : left
        }
        cell = max(0, cell)
        dragCellRow = Int32(row)
        dragCellCol = Int32(cell)
        applyDrag(state: state, row: dragCellRow, cell: dragCellCol)
        updateStatus()
        needsDisplay = true
    }
}
