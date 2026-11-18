import Bred4Core
import CoreGraphics
import Foundation

/* Headless tests for the mac editing skeleton: caret movement over
 * clusters, goal columns, click placement, selection replacement,
 * undo/redo snapshots, dirty state and pixel geometry. No NSApplication. */
@main
struct TestEditMac {
    static func main() {
        testClusterSteps()
        testVerticalGoal()
        testClickMapping()
        testTypingAndUndo()
        testSelectionReplace()
        testLineBoundaryEdits()
        testInputSanitizing()
        testDirty()
        testStatusProjection()
        testGeometry()
        testWrapLayout()
        testWrapBreaks()
        testWrapEdits()
        testWrapPersistence()
        testWrapScan()
        testWrapScrollUnits()
        testSiblingSync()
        MacTest.finish()
    }

    /* MARK: - Fixtures */

    private static func withDoc(_ text: String, _ body: (UnsafeMutablePointer<BrdDoc>) -> Void) {
        guard let pool = flo_pool_create(64, posix_vmem_ops()) else {
            MacTest.expect(false, "fixture pool")
            return
        }
        defer { flo_pool_destroy(pool) }

        let bytes = Array(text.utf8)
        guard !bytes.isEmpty else {
            MacTest.expect(false, "fixture needs bytes")
            return
        }
        let buf = malloc(bytes.count)!
        _ = bytes.withUnsafeBufferPointer { src in
            memcpy(buf, src.baseAddress!, bytes.count)
        }
        guard let file = brd_file_from_mem(buf.assumingMemoryBound(to: UInt8.self),
                                           bytes.count) else {
            MacTest.expect(false, "fixture file")
            return
        }
        defer { brd_file_close(file) }
        guard let doc = brd_doc_from_file(file, pool) else {
            MacTest.expect(false, "fixture doc")
            return
        }
        brd_cells_max_prime(doc)
        body(doc)
        brd_doc_close(doc)
    }

    private static func line(_ doc: UnsafeMutablePointer<BrdDoc>, _ row: Int32) -> String {
        let bytes = brd_doc_line_bytes(doc, row)
        return String(decoding: UnsafeBufferPointer(start: bytes.ptr, count: Int(bytes.len)),
                      as: UTF8.self)
    }

    /* MARK: - Caret movement */

    private static func testClusterSteps() {
        withDoc("a你b\nx") { doc in
            let state = EditState(doc: doc)
            state.move(.right, extend: false, visibleRows: 10)
            MacTest.expectEq(state.view.caret_col, Int32(1), "right over ASCII")
            state.move(.right, extend: false, visibleRows: 10)
            MacTest.expectEq(state.view.caret_col, Int32(4), "right steps the whole CJK cluster")
            state.move(.right, extend: false, visibleRows: 10)
            MacTest.expectEq(state.view.caret_col, Int32(5), "right to line end")
            state.move(.right, extend: false, visibleRows: 10)
            MacTest.expectEq(state.view.caret_row, Int32(1), "right crosses the line break")
            MacTest.expectEq(state.view.caret_col, Int32(0), "right lands at the next line start")
            state.move(.left, extend: false, visibleRows: 10)
            MacTest.expectEq(state.view.caret_row, Int32(0), "left crosses back")
            MacTest.expectEq(state.view.caret_col, Int32(5), "left lands at the previous line end")

            state.click(row: 0, cell: 2)
            MacTest.expectEq(state.view.caret_col, Int32(4), "click right half of a wide cluster")
            MacTest.expect(state.backspace(), "backspace cluster")
            MacTest.expectEq(line(doc, 0), "ab", "backspace removes the whole CJK cluster")
            MacTest.expectEq(state.view.caret_col, Int32(1), "backspace caret")
        }

        withDoc("a你b") { doc in
            let state = EditState(doc: doc)
            state.click(row: 0, cell: 1)
            MacTest.expect(state.deleteForward(), "delete cluster")
            MacTest.expectEq(line(doc, 0), "ab", "delete-forward removes the whole cluster")
            MacTest.expectEq(state.view.caret_col, Int32(1), "delete-forward keeps the caret")
            state.move(.wordRight, extend: false, visibleRows: 10)
            MacTest.expectEq(state.view.caret_col, Int32(2), "word right to the line end")
            state.move(.wordLeft, extend: false, visibleRows: 10)
            MacTest.expectEq(state.view.caret_col, Int32(0), "word left to the line start")
        }
    }

    private static func testVerticalGoal() {
        withDoc("abcdef\nab\nabcd") { doc in
            let state = EditState(doc: doc)
            state.click(row: 0, cell: 4)
            MacTest.expectEq(state.view.caret_col, Int32(4), "vertical fixture start")
            state.move(.lineDown, extend: false, visibleRows: 10)
            MacTest.expectEq(state.view.caret_row, Int32(1), "down to the short row")
            MacTest.expectEq(state.view.caret_col, Int32(2), "short row clamps to its end")
            state.move(.lineDown, extend: false, visibleRows: 10)
            MacTest.expectEq(state.view.caret_col, Int32(4), "down restores the goal column")
            state.move(.lineUp, extend: false, visibleRows: 10)
            MacTest.expectEq(state.view.caret_col, Int32(2), "up keeps the goal over the short row")
            state.move(.lineUp, extend: false, visibleRows: 10)
            MacTest.expectEq(state.view.caret_col, Int32(4), "up returns to the goal")

            state.click(row: 0, cell: 4)
            state.move(.lineEnd, extend: false, visibleRows: 10)
            MacTest.expectEq(state.view.caret_col, Int32(6), "end of line")
            state.move(.documentStart, extend: false, visibleRows: 10)
            MacTest.expectEq(state.view.caret_row, Int32(0), "document start row")
            MacTest.expectEq(state.view.caret_col, Int32(0), "document start col")
            state.move(.documentEnd, extend: false, visibleRows: 10)
            MacTest.expectEq(state.view.caret_row, Int32(2), "document end row")
            MacTest.expectEq(state.view.caret_col, Int32(4), "document end col")
        }

        /* Cells, not bytes: the goal after a wide cluster is cell 3. */
        withDoc("a你b\nabcdef") { doc in
            let state = EditState(doc: doc)
            state.click(row: 0, cell: 3)
            MacTest.expectEq(state.view.caret_col, Int32(4), "caret after the wide cluster")
            state.move(.lineDown, extend: false, visibleRows: 10)
            MacTest.expectEq(state.view.caret_col, Int32(3), "vertical move uses cells")
        }
    }

    private static func testClickMapping() {
        withDoc("a你b") { doc in
            let state = EditState(doc: doc)
            state.click(row: 0, cell: 1)
            MacTest.expectEq(state.view.caret_col, Int32(1), "click left half of a wide cluster")
            state.click(row: 0, cell: 2)
            MacTest.expectEq(state.view.caret_col, Int32(4), "click right half of a wide cluster")
            state.click(row: 0, cell: 3)
            MacTest.expectEq(state.view.caret_col, Int32(4), "click the last cluster")
            state.click(row: 0, cell: 99)
            MacTest.expectEq(state.view.caret_col, Int32(5), "click past EOL clamps to line end")
            state.click(row: 99, cell: 0)
            MacTest.expectEq(state.view.caret_row, Int32(0), "click past the last row clamps")
        }
    }

    /* MARK: - Editing */

    private static func testTypingAndUndo() {
        withDoc("x") { doc in
            let state = EditState(doc: doc)
            state.move(.documentEnd, extend: false, visibleRows: 10)
            MacTest.expect(state.insertText("a"), "insert a")
            MacTest.expect(state.insertText("b"), "insert b")
            MacTest.expectEq(line(doc, 0), "xab", "typed text lands at the caret")
            MacTest.expectEq(state.view.caret_col, Int32(3), "caret follows typing")
            MacTest.expect(state.canUndo, "typing leaves an undoable step")
            MacTest.expect(state.undo(), "undo typing")
            MacTest.expect(state.canRedo, "undo leaves a redoable step")
            MacTest.expectEq(line(doc, 0), "x", "coalesced typing undoes as one step")
            MacTest.expectEq(state.view.caret_col, Int32(1), "undo restores the caret")
            MacTest.expect(state.redo(), "redo typing")
            MacTest.expect(state.canUndo, "redo leaves an undoable step")
            MacTest.expectEq(line(doc, 0), "xab", "redo returns the text")
            MacTest.expectEq(state.view.caret_col, Int32(3), "redo restores the caret")

            state.insertNewline()
            MacTest.expectEq(doc.pointee.line_count, 2, "enter splits the line")
            MacTest.expectEq(state.view.caret_row, Int32(1), "enter moves to the new line")
            state.insertTab()
            MacTest.expectEq(line(doc, 1), String(repeating: " ", count: Int(state.tabSize)),
                             "tab inserts spaces to the next stop")
        }
    }

    private static func testSelectionReplace() {
        withDoc("hello world\nsecond") { doc in
            let state = EditState(doc: doc)
            state.selectAll()
            MacTest.expect(state.hasSelection, "select all")
            MacTest.expectEq(state.view.sel_row1, Int32(1), "select all spans both rows")
            MacTest.expectEq(state.view.sel_col1, Int32(6), "select all ends at the document end")
            MacTest.expect(state.insertText("X"), "replace the selection")
            MacTest.expectEq(line(doc, 0), "X", "selection replaced across rows")
            MacTest.expectEq(doc.pointee.line_count, 1, "replacement deletes the covered rows")
            MacTest.expectEq(state.view.caret_col, Int32(1), "replacement caret")
            MacTest.expect(!state.hasSelection, "selection cleared after typing")

            MacTest.expect(state.undo(), "undo replacement")
            MacTest.expectEq(line(doc, 0), "hello world", "undo restores the first line")
            MacTest.expectEq(doc.pointee.line_count, 2, "undo restores the line count")
            MacTest.expect(state.hasSelection, "undo restores the selection")
            MacTest.expectEq(state.view.sel_row0, Int32(0), "restored selection start row")
            MacTest.expectEq(state.view.sel_col0, Int32(0), "restored selection start col")
            MacTest.expectEq(state.view.sel_col1, Int32(6), "restored selection end col")
            MacTest.expectEq(state.view.caret_row, Int32(1), "restored caret row")
            MacTest.expectEq(state.view.caret_col, Int32(6), "restored caret")

            MacTest.expect(state.redo(), "redo replacement")
            MacTest.expectEq(line(doc, 0), "X", "redo re-applies the replacement")
            MacTest.expect(!state.hasSelection, "redo leaves no selection")
        }

        withDoc("one\ntwo\nthree") { doc in
            let state = EditState(doc: doc)
            state.selectAll()
            MacTest.expect(state.backspace(), "backspace deletes the selection")
            MacTest.expectEq(doc.pointee.line_count, 1, "selection delete leaves one line")
            MacTest.expectEq(line(doc, 0), "", "whole document cleared")
            MacTest.expect(state.undo(), "undo selection delete")
            MacTest.expectEq(doc.pointee.line_count, 3, "undo restores every line")
            MacTest.expect(state.hasSelection, "undo restores the selection after a delete")
            MacTest.expectEq(state.view.sel_row1, Int32(2), "restored span covers all rows")
        }
    }

    private static func testLineBoundaryEdits() {
        withDoc("ab\ncd") { doc in
            let state = EditState(doc: doc)
            state.click(row: 1, cell: 0)
            MacTest.expect(state.backspace(), "backspace at line start")
            MacTest.expectEq(doc.pointee.line_count, 1, "backspace merges the line")
            MacTest.expectEq(line(doc, 0), "abcd", "merged text")
            MacTest.expectEq(state.view.caret_col, Int32(2), "merge caret")

            state.insertNewline()
            MacTest.expectEq(doc.pointee.line_count, 2, "enter splits again")
            MacTest.expectEq(line(doc, 0), "ab", "head line")
            MacTest.expectEq(line(doc, 1), "cd", "tail line")
            MacTest.expectEq(state.view.caret_row, Int32(1), "enter caret row")
            MacTest.expectEq(state.view.caret_col, Int32(0), "enter caret col")

            state.click(row: 0, cell: 2)
            MacTest.expect(state.deleteForward(), "delete at line end")
            MacTest.expectEq(doc.pointee.line_count, 1, "delete merges the next line")
            MacTest.expectEq(line(doc, 0), "abcd", "delete merge text")
            MacTest.expectEq(state.view.caret_col, Int32(2), "delete merge keeps the caret")
        }
    }

    private static func testInputSanitizing() {
        withDoc("x") { doc in
            let state = EditState(doc: doc)
            state.move(.documentEnd, extend: false, visibleRows: 10)
            MacTest.expect(state.insertText("a\r\nb\tc\u{7}"), "multi-line input accepted")
            MacTest.expectEq(doc.pointee.line_count, 2, "a line break becomes Enter")
            MacTest.expectEq(line(doc, 0), "xa", "text before the break")
            MacTest.expectEq(line(doc, 1), "b   c", "tab expands, control char dropped")
            state.move(.documentEnd, extend: false, visibleRows: 10)
            MacTest.expect(!state.insertText("\u{1}\u{7F}"), "control-only input is a no-op")
            MacTest.expectEq(line(doc, 1), "b   c", "control-only input leaves the text intact")
        }
    }

    private static func testDirty() {
        withDoc("abc") { doc in
            let state = EditState(doc: doc)
            MacTest.expect(!state.dirty, "fresh document is clean")
            state.move(.documentEnd, extend: false, visibleRows: 10)
            state.insertText("d")
            MacTest.expect(state.dirty, "an edit makes the document dirty")
            state.undo()
            MacTest.expect(!state.dirty, "undo back to the load point clears dirty")

            state.insertText("d")
            state.noteSaved()
            MacTest.expect(!state.dirty, "a save clears dirty")
            state.insertText("e")
            MacTest.expect(state.dirty, "editing after a save is dirty again")
            state.undo()
            MacTest.expect(state.dirty, "dirty stays set after the first save")
        }
    }

    /* MARK: - Geometry */

    private static func testStatusProjection() {
        withDoc("a你b\nxyz") { doc in
            let state = EditState(doc: doc)
            state.move(.documentStart, extend: false, visibleRows: 10)
            var pos = state.charColumn()
            MacTest.expectEq(pos.line, Int32(1), "status line")
            MacTest.expectEq(pos.column, Int32(1), "status column start")
            MacTest.expectEq(state.caretCodepoints(), [0x61], "status codepoints ASCII")

            state.move(.right, extend: false, visibleRows: 10)
            pos = state.charColumn()
            MacTest.expectEq(pos.column, Int32(2), "status column after ASCII")
            MacTest.expectEq(state.caretCodepoints(), [0x4F60], "status codepoints CJK")

            state.move(.right, extend: false, visibleRows: 10)
            pos = state.charColumn()
            MacTest.expectEq(pos.column, Int32(3), "status column after the wide cluster")
            MacTest.expectEq(state.caretCodepoints(), [0x62], "status codepoints last cluster")

            state.move(.lineDown, extend: false, visibleRows: 10)
            pos = state.charColumn()
            MacTest.expectEq(pos.line, Int32(2), "status line after Down")
            MacTest.expectEq(pos.column, Int32(4), "vertical move keeps the goal column")
            MacTest.expectEq(state.caretCodepoints(), [],
                             "status has no codepoint at the line end")
            state.move(.lineStart, extend: false, visibleRows: 10)
            pos = state.charColumn()
            MacTest.expectEq(pos.column, Int32(1), "status column at the line start")
            MacTest.expectEq(state.caretCodepoints(), [0x78], "status codepoints next line")

            MacTest.expect(!state.showInvisibles, "invisibles default off")
            state.setShowInvisibles(true)
            MacTest.expect(state.showInvisibles, "invisibles toggle")
            MacTest.expect(!state.showCrosshair, "crosshair default off")
            state.setCrosshair(true)
            MacTest.expect(state.showCrosshair, "crosshair toggle")
        }

        withDoc("🚀x") { doc in
            let state = EditState(doc: doc)
            state.move(.documentStart, extend: false, visibleRows: 10)
            MacTest.expectEq(state.caretCodepoints(), [0x1F680],
                             "status codepoints astral")
            let pos = state.charColumn()
            MacTest.expectEq(pos.column, Int32(1), "astral cluster is one column")
        }
    }

    private static func testGeometry() {
        let metrics = GridMetrics.make(size: 13, scale: 2)
        let scale: CGFloat = 2
        let pxW: CGFloat = 900
        let pxH: CGFloat = 500
        let rows = EditGeometry.visibleRows(pxH: pxH, metrics: metrics)
        let cells = EditGeometry.visibleCells(pxW: pxW, metrics: metrics)
        MacTest.expect(rows > 0 && cells > 0, "viewport counts")
        MacTest.expectEq(EditGeometry.cell(pxX: EditGeometry.padLeft + metrics.cellW * 3.5,
                                           metrics: metrics),
                         3, "cell hit test")
        MacTest.expectEq(EditGeometry.row(pxY: EditGeometry.padTop + metrics.lineH * 2.5,
                                          metrics: metrics),
                         2, "row hit test")
        MacTest.expectEq(EditGeometry.maxScrollV(rows: 100, visibleRows: 10),
                         93, "vertical scroll margin")
        MacTest.expectEq(EditGeometry.maxScrollV(rows: 3, visibleRows: 10),
                         0, "no vertical scroll for a short document")
        MacTest.expectEq(EditGeometry.maxScrollH(maxCells: 100, visibleCells: 10),
                         94, "horizontal scroll margin")

        let caret = EditGeometry.caretRect(row: 2, cell: 3, metrics: metrics,
                                           hScroll: 1, vScroll: 1, viewPxH: pxH,
                                           width: 2 * scale)
        MacTest.expectEq(caret.minX, EditGeometry.padLeft + 2 * metrics.cellW,
                         "caret x on the grid")

        let gutter1 = EditGeometry.gutterWidth(lineCount: 9, metrics: metrics,
                                               showLineNumbers: true)
        let gutter2 = EditGeometry.gutterWidth(lineCount: 10, metrics: metrics,
                                               showLineNumbers: true)
        let gutterOff = EditGeometry.gutterWidth(lineCount: 9, metrics: metrics,
                                                 showLineNumbers: false)
        MacTest.expect(gutter1 > 0 && metrics.digitW > 0, "gutter and digit width")
        MacTest.expect(abs((gutter2 - gutter1) - metrics.digitW) < 0.001,
                       "gutter grows by one digit cell")
        MacTest.expectEq(gutterOff, 0, "gutter disabled")
        MacTest.expectEq(EditGeometry.cell(
            pxX: gutter1 + EditGeometry.padLeft + metrics.cellW * 3.5,
            gutter: gutter1, metrics: metrics), 3, "cell hit test past the gutter")
        let gutterCaret = EditGeometry.caretRect(
            row: 2, cell: 3, metrics: metrics, hScroll: 1, vScroll: 1,
            viewPxH: pxH, width: 2 * scale, gutter: gutter1)
        MacTest.expectEq(gutterCaret.minX,
                         gutter1 + EditGeometry.padLeft + 2 * metrics.cellW,
                         "caret x past the gutter")
        MacTest.expectEq(caret.height, metrics.lineH, "caret height is one row")
        let caretTop = EditGeometry.padTop + (2 - 1) * metrics.lineH
        MacTest.expectEq(caret.minY, pxH - caretTop - metrics.lineH,
                         "caret y from the top padding and scroll")
        MacTest.expectEq(MemoryLayout<BrdOpSelSnap>.size, 52,
                         "selection snapshot fits the core payload")
    }

    /* MARK: - Wrap */

    private static func wrapState(_ doc: UnsafeMutablePointer<BrdDoc>,
                                  rows: Int = 10,
                                  cells: Int = 16) -> EditState {
        let state = EditState(doc: doc)
        state.setWrap(true)
        state.finishCaret(rows: rows, cells: cells)
        return state
    }

    private static func testWrapLayout() {
        withDoc("abcdefghijklmnopqrstuvwxyz0123\nshort") { doc in
            let state = wrapState(doc)
            MacTest.expect(state.wrapEnabled, "wrap enabled")
            MacTest.expectEq(state.totalRows, 3, "30 chars at 16 cells is two rows")
            MacTest.expectEq(state.caretVisualRow(), 0, "caret starts on row 0")

            state.click(row: 1, cell: 4)
            MacTest.expectEq(state.view.caret_col, Int32(20), "click maps the second visual row")
            MacTest.expectEq(state.caretVisualRow(), 1, "cell 20 lives on the second row")

            state.move(.lineDown, extend: false, visibleRows: 10, visibleCells: 16)
            MacTest.expectEq(state.view.caret_row, Int32(1), "down leaves the wrapped line")
            MacTest.expectEq(state.view.caret_col, Int32(4),
                             "goal keeps the 4-cell row offset")
            state.move(.lineUp, extend: false, visibleRows: 10, visibleCells: 16)
            MacTest.expectEq(state.view.caret_row, Int32(0), "up returns to the first line")
            MacTest.expectEq(state.view.caret_col, Int32(20), "up restores the goal")

            state.click(row: 0, cell: 0)
            state.move(.lineDown, extend: false, visibleRows: 10, visibleCells: 16)
            MacTest.expectEq(state.view.caret_col, Int32(16),
                             "down from the row start lands on the break")
            state.move(.lineDown, extend: false, visibleRows: 10, visibleCells: 16)
            MacTest.expectEq(state.view.caret_row, Int32(1), "second down reaches line 1")
            state.move(.lineUp, extend: false, visibleRows: 10, visibleCells: 16)
            MacTest.expectEq(state.view.caret_row, Int32(0), "up crosses back")
            MacTest.expectEq(state.view.caret_col, Int32(16), "up restores the break cell")
        }
    }

    private static func testWrapBreaks() {
        withDoc("abcdefghijklmnopqrstuvwxyz") { doc in
            let state = wrapState(doc)
            state.click(row: 0, cell: 15)
            MacTest.expectEq(state.view.caret_col, Int32(15), "caret before the break")
            state.move(.right, extend: false, visibleRows: 10, visibleCells: 16)
            MacTest.expectEq(state.view.caret_col, Int32(16), "right lands on the break")
            MacTest.expectEq(state.caretVisualRow(), 0,
                             "an END-affinity break belongs to the upper row")
            state.move(.right, extend: false, visibleRows: 10, visibleCells: 16)
            MacTest.expectEq(state.view.caret_col, Int32(16),
                             "the next right crosses the break without moving")
            MacTest.expectEq(state.caretVisualRow(), 1,
                             "the crossing lands on the lower row")
            state.move(.right, extend: false, visibleRows: 10, visibleCells: 16)
            MacTest.expectEq(state.view.caret_col, Int32(17), "then advances on the lower row")
            MacTest.expectEq(state.caretVisualRow(), 1, "and stays there")

            state.click(row: 0, cell: 16)
            MacTest.expectEq(state.view.caret_col, Int32(16),
                             "click past the row end clamps to the break")
            MacTest.expectEq(state.caretVisualRow(), 0,
                             "a click on the upper row keeps END affinity")
            state.move(.left, extend: false, visibleRows: 10, visibleCells: 16)
            MacTest.expectEq(state.view.caret_col, Int32(15),
                             "left from END affinity steps into the upper row")

            /* END (upper row end) -> START (lower row start) is the crossing
             * step; both positions keep the same logical byte. */
            state.move(.right, extend: false, visibleRows: 10, visibleCells: 16)
            state.move(.right, extend: false, visibleRows: 10, visibleCells: 16)
            MacTest.expectEq(state.view.caret_col, Int32(16),
                             "the crossing step keeps the byte")
            MacTest.expectEq(state.caretVisualRow(), 1,
                             "the crossing step lands on the lower row")
            state.move(.left, extend: false, visibleRows: 10, visibleCells: 16)
            MacTest.expectEq(state.view.caret_col, Int32(16),
                             "left crosses back without moving")
            MacTest.expectEq(state.caretVisualRow(), 0,
                             "and lands on the upper row")
            state.move(.left, extend: false, visibleRows: 10, visibleCells: 16)
            MacTest.expectEq(state.view.caret_col, Int32(15),
                             "break round-trip does not lose a position")
        }
    }

    private static func testWrapEdits() {
        withDoc("abcdefghijklmnopqrstuvwxyz") { doc in
            let state = wrapState(doc)
            state.click(row: 0, cell: 5)
            MacTest.expect(state.insertText(String(repeating: "x", count: 12)),
                           "insert grows the line")
            MacTest.expectEq(state.totalRows, 3, "36 chars need three rows")
            MacTest.expectEq(state.view.caret_col, Int32(17), "caret follows the insert")

            for _ in 0..<12 {
                _ = state.backspace()
            }
            MacTest.expectEq(state.totalRows, 2, "deleting shrinks the layout back")
            MacTest.expectEq(line(doc, 0), "abcdefghijklmnopqrstuvwxyz",
                             "text returns to the fixture")

            state.click(row: 0, cell: 8)
            MacTest.expect(state.insertNewline(), "enter splits the wrapped line")
            MacTest.expectEq(doc.pointee.line_count, 2, "split line count")
            MacTest.expectEq(state.totalRows, 3, "two short wrapped lines")
            MacTest.expect(state.backspace(), "backspace merges the split")
            MacTest.expectEq(doc.pointee.line_count, 1, "merge line count")
            MacTest.expectEq(state.totalRows, 2, "merge restores the wrapped rows")

            MacTest.expect(state.undo(), "undo merge")
            MacTest.expectEq(doc.pointee.line_count, 2, "undo restores the split")
            MacTest.expectEq(state.totalRows, 3, "undo restores the wrapped rows")
        }
    }

    private static func testWrapPersistence() {
        withDoc("abcdefghijklmnopqrstuvwxyz0123456789") { doc in
            let state = wrapState(doc)
            state.finishCaret(rows: 1, cells: 16)
            state.click(row: 1, cell: 5)
            state.setScroll(vScroll: 1, hScroll: 0)
            let persist = state.capturePersist()
            MacTest.expectEq(persist.caret_row, Int32(0), "persist keeps the logical row")
            MacTest.expectEq(persist.caret_col, Int32(21), "persist keeps the byte caret")
            MacTest.expectEq(persist.v_scroll, Int32(1), "persist keeps the visual scroll")

            let restored = wrapState(doc)
            restored.restorePersist(persist)
            restored.finishCaret(rows: 1, cells: 16)
            MacTest.expectEq(restored.view.caret_row, Int32(0), "restore logical row")
            MacTest.expectEq(restored.view.caret_col, Int32(21), "restore caret col")
            MacTest.expectEq(restored.view.v_scroll, Int32(1), "restore visual scroll")

            let plain = EditState(doc: doc)
            plain.restorePersist(persist)
            MacTest.expectEq(plain.view.caret_col, Int32(21),
                             "a non-wrap pane restores the same caret")
            MacTest.expectEq(plain.view.v_scroll, Int32(1),
                             "a non-wrap pane restores the same scroll")
        }
    }

    private static func testWrapScan() {
        let text = Array(repeating: String(repeating: "x", count: 100),
                         count: 100).joined(separator: "\n")
        withDoc(text) { doc in
            let state = wrapState(doc)
            while state.wrapScanPending {
                _ = state.wrapScanStep(budget: 0.05)
            }
            MacTest.expectEq(state.totalRows, 700,
                             "background scan converts every estimate")
        }
    }

    private static func testWrapScrollUnits() {
        withDoc("ab\nabcdefghijklmnopqrstuvwxyz") { doc in
            let state = EditState(doc: doc)
            state.click(row: 1, cell: 0)
            state.setScroll(vScroll: 1, hScroll: 0)
            state.setWrap(true)
            state.finishCaret(rows: 1, cells: 16)
            MacTest.expectEq(state.view.v_scroll, Int32(1),
                             "wrap-on keeps the top logical line")
            state.setScroll(vScroll: 2, hScroll: 0)
            state.setWrap(false)
            MacTest.expectEq(state.view.v_scroll, Int32(1),
                             "wrap-off maps the top visual row to its line")
        }
    }

    /* Two panes over one document: the editing pane's callback maps the
     * sibling caret and selection through every edit step. */
    private static func testSiblingSync() {
        withDoc("abcdef") { doc in
            let dirty = DocumentDirty()
            let a = EditState(doc: doc, dirtyState: dirty)
            let b = EditState(doc: doc, dirtyState: dirty)
            a.onEdit = { ei in b.applyForeignEdit(ei.pointee) }

            b.click(row: 0, cell: 1)
            a.click(row: 0, cell: 0)
            MacTest.expect(a.insertText("XX"), "sibling insert")
            MacTest.expectEq(line(doc, 0), "XXabcdef", "inserted text")
            MacTest.expectEq(b.view.caret_col, Int32(3),
                             "sibling caret moved with the insert")
            MacTest.expect(b.dirty, "sibling shares the document dirty flag")
            b.noteSaved()
            MacTest.expect(!a.dirty, "save in one pane clears both")

            a.click(row: 0, cell: 1)
            MacTest.expect(a.backspace(), "sibling delete")
            MacTest.expectEq(b.view.caret_col, Int32(2),
                             "sibling caret follows the delete")

            MacTest.expect(a.undo(), "sibling undo")
            MacTest.expectEq(b.view.caret_col, Int32(3),
                             "sibling caret follows undo")
            MacTest.expect(a.redo(), "sibling redo")
            MacTest.expectEq(b.view.caret_col, Int32(2),
                             "sibling caret follows redo")

            a.click(row: 0, cell: 1)
            MacTest.expect(a.insertNewline(), "sibling split")
            MacTest.expectEq(b.view.caret_col, Int32(1),
                             "sibling caret lands on the split line")
            MacTest.expectEq(b.view.caret_row, Int32(1),
                             "sibling caret row follows the split")
            MacTest.expect(a.backspace(), "sibling merge")
            MacTest.expectEq(b.view.caret_row, Int32(0),
                             "sibling caret returns after the merge")
            MacTest.expectEq(b.view.caret_col, Int32(2),
                             "sibling caret column restored")

            b.setWrap(true)
            b.finishCaret(rows: 2, cells: 16)
            let rowsBefore = b.totalRows
            a.click(row: 0, cell: 0)
            _ = a.insertText(String(repeating: "z", count: 20))
            MacTest.expect(b.totalRows > rowsBefore,
                           "sibling wrap layout follows the edit")
        }
    }
}
