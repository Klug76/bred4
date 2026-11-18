import Bred4Core
import AppKit
import CoreText
import CoreGraphics
import Foundation

/* The edit control: borrows the document from the session and renders it.
 * M9.2 scope: caret, typing over core primitives, mouse placement, stream
 * selection, undo/redo. Wrap, block selection, clipboard and the input
 * method client arrive in later stages. */
final class EditView: NSView, NSMenuItemValidation {
    private(set) var session: MacSession?
    private var metrics: GridMetrics
    private(set) var fontSize: CGFloat
    private(set) var showLineNumbers: Bool

    /* The status bar pulls its five parts through this callback. */
    var onStatusChanged: ((StatusInfo) -> Void)?

    private var state: EditState? { session?.state }
    private var doc: UnsafeMutablePointer<BrdDoc>? { session?.doc }

    /* Fractional scroll accumulators; the integer scroll lives in BrdView. */
    private var hScrollF: CGFloat = 0
    private var vScrollF: CGFloat = 0

    private var blinkTimer: Timer?
    private var sealTimer: Timer?
    private var caretVisible = true

    init(frame: NSRect, session: MacSession, fontSize: CGFloat = 13,
         lineNumbers: Bool = true) {
        self.session = session
        self.fontSize = fontSize
        self.showLineNumbers = lineNumbers
        metrics = GridMetrics.make(size: fontSize, scale: 2)
        super.init(frame: frame)
        wantsLayer = true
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
        blinkTimer = nil
        sealTimer = nil
    }

    /* Drop the borrowed session before its document is closed. */
    func detachSession() {
        session = nil
        stopTimers()
        needsDisplay = true
    }

    func attach(session: MacSession) {
        self.session = session
        hScrollF = 0
        vScrollF = 0
        applyScrollFloats()
        let vp = viewport()
        session.state?.finishCaret(rows: vp.rows, cells: vp.cells)
        pullScrollFromState()
        window?.isDocumentEdited = session.dirty
        updateStatus()
        restartBlink()
        restartSeal()
        needsDisplay = true
    }

    override var isFlipped: Bool { true }
    override var acceptsFirstResponder: Bool { true }

    override func becomeFirstResponder() -> Bool {
        caretVisible = true
        restartBlink()
        needsDisplay = true
        return true
    }

    override func resignFirstResponder() -> Bool {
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

    private var backingScale: CGFloat { window?.backingScaleFactor ?? 2 }

    private func gutterWidth(_ state: EditState) -> CGFloat {
        EditGeometry.gutterWidth(lineCount: Int(state.lineCount),
                                 metrics: metrics,
                                 showLineNumbers: showLineNumbers)
    }

    private func viewport() -> (rows: Int, cells: Int, gutter: CGFloat) {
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

        let first = Int(state.view.v_scroll)
        let last = min(Int(state.lineCount), first + vp.rows)
        var rows: [(screenRow: Int, data: RowDisplayData)] = []
        rows.reserveCapacity(vp.rows)
        if first < last {
            for row in first..<last {
                if let data = RowSource.fetch(doc: doc, row: row,
                                              firstCell: UInt32(max(0, state.view.h_scroll)),
                                              spanCells: UInt32(vp.cells + 2),
                                              showInvis: state.showInvisibles) {
                    rows.append((screenRow: row - first, data: data))
                }
            }
        }

        var selection: [CGRect] = []
        if state.view.has_selection && state.view.sel_mode == BRD_SEL_STREAM {
            let row0 = Int(state.view.sel_row0)
            let row1 = Int(state.view.sel_row1)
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
                    selection.append(EditGeometry.selectionRect(
                        row: row, cell0: cell0, cell1: cell1, metrics: metrics,
                        hScroll: Int(state.view.h_scroll), viewPxH: pxH,
                        screenRow: row - first, gutter: gutter))
                }
            }
        }

        var caret: CGRect?
        let caretScreenRow = Int(state.view.caret_row) - first
        if caretVisible, window?.firstResponder === self,
           caretScreenRow >= 0, caretScreenRow < vp.rows {
            caret = EditGeometry.caretRect(
                row: Int(state.view.caret_row), cell: Int(state.caretCell()),
                metrics: metrics, hScroll: Int(state.view.h_scroll),
                vScroll: first, viewPxH: pxH, width: 2 * scale,
                gutter: gutter)
        }

        RowPainter.draw(ctx: ctx, metrics: metrics,
                        hScroll: UInt32(max(0, state.view.h_scroll)),
                        rows: rows, theme: currentTheme(),
                        viewPxW: pxW, viewPxH: pxH,
                        selection: selection, caret: caret,
                        gutter: gutter, firstRow: first,
                        visibleRows: vp.rows, lineCount: Int(state.lineCount),
                        caretRow: Int(state.view.caret_row),
                        caretCell: Int(state.caretCell()),
                        showCrosshair: state.showCrosshair)
        ctx.restoreGState()
    }

    /* MARK: - Scrolling */

    override func scrollWheel(with event: NSEvent) {
        var dx = event.scrollingDeltaX
        var dy = event.scrollingDeltaY
        /* Shift turns a vertical wheel into horizontal scrolling (Windows
         * habit); a trackpad's own horizontal delta always works. */
        if event.modifierFlags.contains(.shift) && dx == 0 {
            swap(&dx, &dy)
        }
        let precise = event.hasPreciseScrollingDeltas
        if dx != 0 {
            hScrollF -= precise ? dx * backingScale / metrics.cellW : dx * 3
        }
        if dy != 0 {
            vScrollF -= precise ? dy * backingScale / metrics.lineH : dy * 3
        }
        applyScrollFloats()
        needsDisplay = true
    }

    override func setFrameSize(_ newSize: NSSize) {
        super.setFrameSize(newSize)
        applyScrollFloats()
    }

    /* Clamp the fractional accumulators against the document and publish
     * the integer offsets into BrdView. */
    private func applyScrollFloats() {
        guard let state = state else { return }
        let vp = viewport()
        let maxV = EditGeometry.maxScrollV(lineCount: Int(state.lineCount),
                                           visibleRows: vp.rows)
        let maxH = EditGeometry.maxScrollH(maxCells: Int(doc?.pointee.max_cells ?? 0),
                                           visibleCells: vp.cells)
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
        applyScrollFloats()
        pullScrollFromState()
        updateStatus()
        needsDisplay = true
        return fontSize
    }

    func setShowLineNumbers(_ on: Bool) {
        guard on != showLineNumbers else { return }
        showLineNumbers = on
        if let state = state {
            let vp = viewport()
            state.finishCaret(rows: vp.rows, cells: vp.cells)
        }
        applyScrollFloats()
        pullScrollFromState()
        updateStatus()
        needsDisplay = true
    }

    private func currentTheme() -> RowPainter.Theme {
        effectiveAppearance.bestMatch(from: [.darkAqua, .aqua]) == .darkAqua
            ? .dark() : RowPainter.Theme()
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
        info.position = "Ln \(pos.line), Col \(pos.column)"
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
        info.diagnostics = diagnostics
        onStatusChanged?(info)
    }

    func refreshStatus() { updateStatus() }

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

    override func keyDown(with event: NSEvent) {
        guard let state = state else {
            super.keyDown(with: event)
            return
        }
        let flags = event.modifierFlags.intersection(.deviceIndependentFlagsMask)
        let extend = flags.contains(.shift)

        /* Command/Control chords never fall through to text input: an
         * unhandled shortcut must not type its letter. */
        if flags.contains(.command) {
            if handleCommandKey(event, flags: flags) { afterCommand(state) }
            else { super.keyDown(with: event) }
            return
        }
        if flags.contains(.control) {
            if handleControlKey(event, flags: flags) { afterCommand(state) }
            else { super.keyDown(with: event) }
            return
        }

        let vp = viewport()
        let scalar = Int(event.charactersIgnoringModifiers?.unicodeScalars.first?.value ?? 0)
        switch scalar {
        case NSLeftArrowFunctionKey:
            if flags.contains(.option) {
                state.move(.wordLeft, extend: extend, visibleRows: vp.rows)
            } else if flags.contains(.command) {
                state.move(.lineStart, extend: extend, visibleRows: vp.rows)
            } else {
                state.move(.left, extend: extend, visibleRows: vp.rows)
            }
        case NSRightArrowFunctionKey:
            if flags.contains(.option) {
                state.move(.wordRight, extend: extend, visibleRows: vp.rows)
            } else if flags.contains(.command) {
                state.move(.lineEnd, extend: extend, visibleRows: vp.rows)
            } else {
                state.move(.right, extend: extend, visibleRows: vp.rows)
            }
        case NSUpArrowFunctionKey:
            if flags.contains(.command) {
                state.move(.documentStart, extend: extend, visibleRows: vp.rows)
            } else if flags.contains(.option) {
                state.move(.pageUp, extend: extend, visibleRows: vp.rows)
            } else {
                state.move(.lineUp, extend: extend, visibleRows: vp.rows)
            }
        case NSDownArrowFunctionKey:
            if flags.contains(.command) {
                state.move(.documentEnd, extend: extend, visibleRows: vp.rows)
            } else if flags.contains(.option) {
                state.move(.pageDown, extend: extend, visibleRows: vp.rows)
            } else {
                state.move(.lineDown, extend: extend, visibleRows: vp.rows)
            }
        case NSHomeFunctionKey:
            state.move(.lineStart, extend: extend, visibleRows: vp.rows)
        case NSEndFunctionKey:
            state.move(.lineEnd, extend: extend, visibleRows: vp.rows)
        case NSPageUpFunctionKey:
            state.move(.pageUp, extend: extend, visibleRows: vp.rows)
        case NSPageDownFunctionKey:
            state.move(.pageDown, extend: extend, visibleRows: vp.rows)
        case NSDeleteFunctionKey:
            state.deleteForward()
        case 0x7F, 0x08:
            state.backspace()
        case 0x0D, 0x0A, 0x03:
            state.insertNewline()
        case 0x09:
            state.insertTab()
        default:
            guard let chars = event.characters, !chars.isEmpty else {
                super.keyDown(with: event)
                return
            }
            state.insertText(chars)
        }
        afterCommand(state)
    }

    /* Cmd is the mac binding (the Edit menu carries the same shortcuts);
     * the keyDown path stays as a fallback for a disabled menu item. */
    private func handleCommandKey(_ event: NSEvent, flags: NSEvent.ModifierFlags) -> Bool {
        guard let state = state else { return false }
        if isLetter(event, "z", ansiCode: 6) {
            return flags.contains(.shift) ? state.redo() : state.undo()
        }
        if isLetter(event, "a", ansiCode: 0) {
            return state.selectAll()
        }
        return false
    }

    /* Windows habit: Ctrl+Z / Ctrl+Shift+Z / Ctrl+Y work as aliases. */
    private func handleControlKey(_ event: NSEvent, flags: NSEvent.ModifierFlags) -> Bool {
        guard let state = state else { return false }
        if isLetter(event, "z", ansiCode: 6) {
            return flags.contains(.shift) ? state.redo() : state.undo()
        }
        if isLetter(event, "y", ansiCode: 16) {
            return state.redo()
        }
        return false
    }

    /* Shortcut letters arrive layout-dependent: on a Cyrillic layout the
     * produced character is not Latin, so fall back to the ANSI position.
     * A Latin character from a non-ANSI layout still matches by character. */
    private func isLetter(_ event: NSEvent, _ letter: Character, ansiCode: UInt16) -> Bool {
        let chars = event.charactersIgnoringModifiers?.lowercased() ?? ""
        if chars == String(letter) { return true }
        if let scalar = chars.unicodeScalars.first, scalar.value > 0x7F {
            return event.keyCode == ansiCode
        }
        return false
    }

    /* MARK: - Menu commands */

    @objc func undo(_ sender: Any?) {
        if let state = state, state.undo() { afterCommand(state) }
    }

    @objc func redo(_ sender: Any?) {
        if let state = state, state.redo() { afterCommand(state) }
    }

    @objc override func selectAll(_ sender: Any?) {
        if let state = state, state.selectAll() { afterCommand(state) }
    }

    func validateMenuItem(_ menuItem: NSMenuItem) -> Bool {
        guard let state = state else { return false }
        if menuItem.action == #selector(undo(_:)) { return state.canUndo }
        if menuItem.action == #selector(redo(_:)) { return state.canRedo }
        if menuItem.action == #selector(selectAll(_:)) { return true }
        return true
    }

    /* Every command tail: reveal the caret, keep the scroll in range,
     * restart the caret blink and the undo grouping window. */
    private func afterCommand(_ state: EditState) {
        let vp = viewport()
        state.finishCaret(rows: vp.rows, cells: vp.cells)
        pullScrollFromState()
        window?.isDocumentEdited = state.dirty
        updateStatus()
        restartSeal()
        restartBlink()
        needsDisplay = true
    }

    private func restartBlink() {
        blinkTimer?.invalidate()
        caretVisible = true
        blinkTimer = Timer.scheduledTimer(withTimeInterval: 0.5, repeats: true) {
            [weak self] _ in
            guard let self = self, self.window?.firstResponder === self else { return }
            self.caretVisible.toggle()
            self.needsDisplay = true
        }
    }

    /* Windows seals the undo entry after UNDO_SEAL_MS on caret moves. */
    private func restartSeal() {
        sealTimer?.invalidate()
        sealTimer = Timer.scheduledTimer(withTimeInterval: 1.5, repeats: false) {
            [weak self] _ in
            self?.state?.sealUndo()
        }
    }

    /* MARK: - Mouse */

    private func pointCell(_ event: NSEvent) -> (row: Int32, cell: Int32) {
        let local = convert(event.locationInWindow, from: nil)
        let scale = backingScale
        let row = EditGeometry.row(pxY: local.y * scale, metrics: metrics)
        let gutter = state.map { gutterWidth($0) } ?? 0
        let cell = EditGeometry.cell(pxX: local.x * scale, gutter: gutter,
                                     metrics: metrics)
        let hScroll = Int(state?.view.h_scroll ?? 0)
        let vScroll = Int(state?.view.v_scroll ?? 0)
        return (Int32(row + vScroll), Int32(cell + hScroll))
    }

    override func mouseDown(with event: NSEvent) {
        window?.makeFirstResponder(self)
        guard let state = state else { return }
        let p = pointCell(event)
        if event.modifierFlags.contains(.shift) {
            state.shiftClick(row: p.row, cell: p.cell)
        } else {
            state.click(row: p.row, cell: p.cell)
        }
        let vp = viewport()
        state.finishCaret(rows: vp.rows, cells: vp.cells)
        pullScrollFromState()
        updateStatus()
        restartSeal()
        restartBlink()
        needsDisplay = true
    }

    override func mouseDragged(with event: NSEvent) {
        guard let state = state else { return }
        let p = pointCell(event)
        let row = min(max(0, p.row), max(0, state.lineCount - 1))
        let cell = max(0, p.cell)
        state.dragTo(row: row, cell: cell)
        updateStatus()
        needsDisplay = true
    }
}
