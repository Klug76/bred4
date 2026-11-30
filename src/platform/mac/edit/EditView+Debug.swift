import AppKit
import Bred4Core

/* Headless test surface for EditView. The tests never show a window, never
 * read the desktop focus or the system clipboard: they drive the view
 * through these seams, exactly like win_edit_debug_* drives the Win32
 * control. The seam keys skip interpretKeyEvents (no input context
 * headless); the real keyDown keeps the IME path. */
extension EditView {
    /* MARK: - Focus and time */

    func debugFocus(_ focused: Bool) {
        debugFocusOverride = focused
        state?.setFocused(isEditorFocused)
        needsDisplay = true
    }

    /* Virtual clock: one scan tick per 15 ms, caret blink per 500 ms and
     * the undo seal after 1.5 s, mirroring the real timers. */
    func debugAdvanceMs(_ ms: Int) {
        var remaining = max(0, ms)
        while remaining > 0 {
            let step = min(remaining, 15)
            state?.advanceClock(ms: step)
            stepScans()
            debugSealAccumMs += step
            debugBlinkAccumMs += step
            while debugBlinkAccumMs >= 500 {
                debugBlinkAccumMs -= 500
                debugSetCaretVisible(!caretVisible)
            }
            if debugSealAccumMs >= 1500 {
                debugSealAccumMs = 0
                state?.tick()
                state?.sealUndo()
            }
            remaining -= step
        }
        needsDisplay = true
    }

    func debugTimerTick() {
        stepScans()
    }

    func debugResize(width: CGFloat, height: CGFloat) {
        setFrameSize(NSSize(width: max(1, width), height: max(1, height)))
        needsDisplay = true
    }

    /* MARK: - Keyboard */

    func debugKey(characters: String?, keyCode: UInt16 = 0,
                  command: Bool = false, control: Bool = false,
                  option: Bool = false, shift: Bool = false) {
        var flags: NSEvent.ModifierFlags = []
        if command { flags.insert(.command) }
        if control { flags.insert(.control) }
        if option { flags.insert(.option) }
        if shift { flags.insert(.shift) }
        let key = KeyStroke(characters: characters,
                            charactersIgnoringModifiers: characters,
                            keyCode: keyCode, modifiers: flags)
        handleKey(key, useInputContext: false, event: nil)
    }

    /* Typed text goes through the input-client callback, the same path the
     * input context uses in the live app. */
    func debugType(_ text: String) {
        insertText(text, replacementRange: NSRange(location: NSNotFound,
                                                   length: 0))
    }

    /* MARK: - Mouse */

    func debugClickCell(row: Int, cell: Int, shift: Bool = false,
                        option: Bool = false, clicks: Int = 1) {
        let vp = viewport()
        let scale = metrics.scale
        let h = CGFloat(state?.view.h_scroll ?? 0)
        let v = CGFloat(state?.view.v_scroll ?? 0)
        let pxX = vp.gutter + EditGeometry.padLeft
            + (CGFloat(cell) - h + 0.5) * metrics.cellW
        let pxY = EditGeometry.padTop
            + (CGFloat(row) - v + 0.5) * metrics.lineH
        var flags: NSEvent.ModifierFlags = []
        if shift { flags.insert(.shift) }
        if option { flags.insert(.option) }
        performMouseDown(at: NSPoint(x: pxX / scale, y: pxY / scale),
                         flags: flags, clickCount: clicks)
    }

    func debugDragCell(row: Int, cell: Int) {
        let vp = viewport()
        let scale = metrics.scale
        let h = CGFloat(state?.view.h_scroll ?? 0)
        let v = CGFloat(state?.view.v_scroll ?? 0)
        let pxX = vp.gutter + EditGeometry.padLeft
            + (CGFloat(cell) - h + 0.5) * metrics.cellW
        let pxY = EditGeometry.padTop
            + (CGFloat(row) - v + 0.5) * metrics.lineH
        performMouseDragged(at: NSPoint(x: pxX / scale, y: pxY / scale))
    }

    /* Drag autoscroll without a run loop: the test drives the same tick. */
    func debugAutoscrollStep() {
        autoscrollStep()
    }

    func debugEndDrag() {
        stopAutoscroll()
    }

    func debugScroll(dx: CGFloat = 0, dy: CGFloat = 0,
                     precise: Bool = false, shift: Bool = false,
                     control: Bool = false) {
        performScroll(dx: dx, dy: dy, precise: precise, shift: shift,
                      control: control)
    }

    func debugZoom(delta: CGFloat) {
        setFontSize(fontSize + delta)
    }

    func debugSetOverwrite(_ on: Bool) {
        state?.setOverwrite(on)
        needsDisplay = true
    }

    /* Paint geometry of the caret: the overwrite block or the 2-px bar.
     * Ignores the blink phase. */
    func debugCaretPaint() -> (x: CGFloat, width: CGFloat, height: CGFloat,
                               block: Bool)? {
        let scale = backingScale
        let vp = viewport()
        guard let paint = caretPaint(first: Int(state?.view.v_scroll ?? 0),
                                     vp: vp, pxH: bounds.height * scale,
                                     scale: scale, respectBlink: false),
              let rect = paint.rect else { return nil }
        return (rect.minX, rect.width, rect.height, paint.block)
    }

    /* Bracket fills the next frame would paint (empty when hidden). */
    func debugBracketRects() -> [CGRect] {
        guard let state = state else { return [] }
        let vp = viewport()
        let first = Int(state.view.v_scroll)
        let last = min(state.totalRows, first + vp.rows)
        return bracketRects(state: state, doc: state.doc, first: first,
                            last: last, gutter: vp.gutter,
                            pxH: bounds.height * backingScale)
    }

    /* MARK: - Selection and view state */

    func debugView() -> BrdView {
        state?.view ?? BrdView()
    }

    func debugLineCount() -> Int32 {
        state?.lineCount ?? 0
    }

    func debugViewport() -> (rows: Int, cells: Int, gutter: CGFloat) {
        viewport()
    }

    func debugWrapInfo() -> (width: Int, rows: Int, caretVisual: Int) {
        guard let state = state else { return (0, 0, -1) }
        return (state.wrapWidthCells, state.totalRows,
                state.caretVisualRow())
    }

    func debugSetSelection(anchorRow: Int32, anchorCol: Int32,
                           caretRow: Int32, caretCol: Int32) {
        guard let state = state else { return }
        let doc = state.doc
        let last = max(0, state.lineCount - 1)
        let row = min(max(0, caretRow), last)
        let rowLen = brd_doc_line_len(doc, row)
        let col = brd_doc_snap_col(doc, row,
                                   min(UInt32(max(0, caretCol)), rowLen))
        let ar = min(max(0, anchorRow), last)
        let arLen = brd_doc_line_len(doc, ar)
        let ac = brd_doc_snap_col(doc, ar,
                                  min(UInt32(max(0, anchorCol)), arLen))
        state.setCaret(row: row, col: col, updateGoal: true)
        state.anchorRow = ar
        state.anchorCol = Int32(ac)
        brd_view_set_stream(&state.view, ar, Int32(ac), row, Int32(col))
        state.goalOfCaret()
        afterCommand(state)
    }

    func debugSetBlock(anchorRow: Int32, anchorCell: Int32,
                       row: Int32, cell: Int32) {
        guard let state = state else { return }
        state.beginBlock(row: anchorRow, cell: anchorCell)
        state.extendBlock(row: row, cell: cell)
        afterCommand(state)
    }

    func debugSetCaretCell(row: Int32, cell: Int32) {
        guard let state = state else { return }
        let r = min(max(0, row), max(0, state.lineCount - 1))
        state.setCaretCell(row: r, cell: cell, byteCol: -1,
                           updateGoal: true)
        afterCommand(state)
    }

    func debugSetWrap(_ on: Bool) {
        setWordWrap(on)
    }

    func debugSetVspace(_ on: Bool) {
        setVirtualSpace(on)
    }

    /* MARK: - Clipboard (engine paths, no system pasteboard) */

    /* A memory clipboard for the debug seams: the core engine runs its
     * whole env path without touching NSPasteboard. One instance per
     * pane, so a copied selection stays visible to a later paste. */
    private final class DebugClipboard: MacClipboardBackend {
        var bytes: [UInt8] = []
        var column = false

        func readClipboard() -> (bytes: [UInt8], column: Bool)? {
            (bytes, column)
        }

        func writeClipboard(_ bytes: [UInt8], json: [UInt8]?,
                            column: Bool) -> Bool {
            self.bytes = bytes
            self.column = column
            return true
        }

        func hasClipboard() -> Bool { !bytes.isEmpty }
    }

    /* Fixtures call this once: every clipboard path of the pane,
     * including keyboard commands and menu validation, then stays off
     * the system pasteboard. */
    func debugInstallClipboard() {
        _ = debugClip()
    }

    private func debugClip() -> DebugClipboard? {
        guard let state = state else { return nil }
        if let clip = state.clipboardBackend as? DebugClipboard {
            return clip
        }
        let clip = DebugClipboard()
        state.clipboardBackend = clip
        return clip
    }

    func debugPaste(_ text: String, column: Bool = false) {
        guard let state = state, let clip = debugClip() else { return }
        clip.bytes = Array(text.utf8)
        clip.column = column
        _ = state.paste(plain: false)
        afterCommand(state)
    }

    func debugCopyText() -> String? {
        guard let state = state, let clip = debugClip() else { return nil }
        guard state.copy() else { return nil }
        return String(decoding: clip.bytes, as: UTF8.self)
    }

    @discardableResult
    func debugCut() -> Bool {
        guard let state = state else { return false }
        guard debugClip() != nil else { return false }
        guard state.cut() else { return false }
        afterCommand(state)
        return true
    }
}
