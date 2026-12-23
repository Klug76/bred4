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
        testEmojiFlagCaret()
        testVerticalGoal()
        testClickMapping()
        testWordLineClicks()
        testLineClickReplace()
        testGoToLine()
        testDeleteLine()
        testBracketHighlight()
        testMegaLineCellFallbacks()
        testTypingAndUndo()
        testEditFailureNotice()
        testSelectionReplace()
        testLineBoundaryEdits()
        testInputSanitizing()
        testDirty()
        testLoadedBaseline()
        testStatusProjection()
        testDiagnostics()
        testDiagnosticsWrap()
        testGeometry()
        testWrapLayout()
        testWrapBreaks()
        testWrapEdits()
        testWrapPersistence()
        testWrapScan()
        testWrapScrollUnits()
        testSiblingSync()
        testSplitCopy()
        testCopySelection()
        testPasteText()
        testPasteReadsClipboardOnce()
        testAutoindent()
        testSmartTab()
        testVspace()
        testOverwrite()
        testOverwritePasteClusters()
        testSiblingBlockMapping()
        testBlock()
        testColumnClipboard()
        testAxis()
        testComposition()
        testCompositionWrap()
        testCompositionEdges()
        testCompositionCancel()
        testReplacementRange()
        testMarkedReplacement()
        testByteCoordinates()
        testSubstringEOL()
        testWordDelete()
        testChunkEdits()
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

    /* Left arrow must enter the position before a flag (the first RI is a
     * cluster boundary) instead of bouncing back to the flag end. */
    private static func testEmojiFlagCaret() {
        withDoc("a🇯🇵 b") { doc in
            let state = EditState(doc: doc)
            state.setCaret(row: 0, col: 11, updateGoal: true)
            state.move(.left, extend: false, visibleRows: 10)
            MacTest.expectEq(state.view.caret_col, Int32(10),
                             "left to the last char")
            state.move(.left, extend: false, visibleRows: 10)
            MacTest.expectEq(state.view.caret_col, Int32(9),
                             "left to the space after the flag")
            state.move(.left, extend: false, visibleRows: 10)
            MacTest.expectEq(state.view.caret_col, Int32(1),
                             "left enters before the flag")
            state.move(.left, extend: false, visibleRows: 10)
            MacTest.expectEq(state.view.caret_col, Int32(0),
                             "left to the line start")
        }

        let line = "Line 06: Emoji: 🚀 🌟 🔥 💻 🐍 🇯🇵 🇨🇳 🇷🇺 🇺🇸 ✅ ❌ ⚠️"
        withDoc(line) { doc in
            let state = EditState(doc: doc)
            state.setCaret(row: 0, col: brd_doc_line_len(doc, 0),
                           updateGoal: true)
            var previous = state.view.caret_col
            var steps = 0
            while previous > 0 && steps < 200 {
                state.move(.left, extend: false, visibleRows: 10)
                let now = state.view.caret_col
                if now >= previous {
                    MacTest.expect(false, "left stuck at byte \(previous)")
                    break
                }
                previous = now
                steps += 1
            }
            MacTest.expectEq(previous, Int32(0),
                             "left reaches the emoji line start")
        }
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

    /* Double/triple click wrappers over the core click kinds: the word
     * selection anchors at its start and the drag expands by words; the
     * line click owns the whole logical row. */
    private static func testWordLineClicks() {
        withDoc("foo bar baz") { doc in
            let state = EditState(doc: doc)
            state.wordClick(row: 0, cell: 5)
            MacTest.expectEq(state.view.sel_col0, Int32(4), "word click start")
            MacTest.expectEq(state.view.sel_col1, Int32(7), "word click end")
            MacTest.expectEq(state.view.caret_col, Int32(7), "word click caret")
            state.dragTo(row: 0, cell: 9)
            MacTest.expectEq(state.view.sel_col1, Int32(11),
                             "word drag forward")
            state.dragTo(row: 0, cell: 2)
            MacTest.expectEq(state.view.sel_col0, Int32(0),
                             "word drag backward")
            state.dragEnd()
        }
        withDoc("abc\ndef") { doc in
            let state = EditState(doc: doc)
            state.lineClick(row: 1, cell: 1)
            MacTest.expectEq(state.view.sel_row0, Int32(1), "line click row0")
            MacTest.expectEq(state.view.sel_row1, Int32(1), "line click row1")
            MacTest.expectEq(state.view.sel_col0, Int32(0), "line click start")
            MacTest.expectEq(state.view.sel_col1, Int32(3), "line click end")
        }
    }

    /* A triple-click selection replaced by typing must not move the line
     * structure: the caret sits wherever the preceding click left it, and
     * the selection owns only the row bytes. */
    private static func testLineClickReplace() {
        withDoc("one\ntwo\nthree") { doc in
            let state = EditState(doc: doc)
            state.click(row: 1, cell: 2)
            state.lineClick(row: 1, cell: 2)
            state.insertText("Z")
            MacTest.expectEq(Int(doc.pointee.line_count), 3,
                             "line replace keeps the line count")
            MacTest.expectEq(line(doc, 0), "one", "line replace row 0")
            MacTest.expectEq(line(doc, 1), "Z", "line replace row 1")
            MacTest.expectEq(line(doc, 2), "three", "line replace row 2")
        }
    }

    private static func testGoToLine() {
        withDoc("one\ntwo\nthree") { doc in
            let state = EditState(doc: doc)
            state.click(row: 0, cell: 0)
            state.shiftClick(row: 1, cell: 1)
            MacTest.expect(state.view.has_selection, "goto fixture selection")
            MacTest.expect(state.goToLine(2), "goto line 2")
            MacTest.expectEq(state.view.caret_row, Int32(1), "goto row")
            MacTest.expectEq(state.view.caret_col, Int32(0), "goto col 0")
            MacTest.expect(!state.view.has_selection, "goto clears selection")
            state.goToLine(0)
            MacTest.expectEq(state.view.caret_row, Int32(0), "goto clamps low")
            state.goToLine(999)
            MacTest.expectEq(state.view.caret_row, Int32(2), "goto clamps high")
            MacTest.expect(!state.canUndo, "goto is not an edit")
        }
    }

    private static func testDeleteLine() {
        withDoc("one\ntwo\nthree") { doc in
            let state = EditState(doc: doc)
            state.setCaret(row: 1, col: 1, updateGoal: true)
            MacTest.expect(state.deleteLine(), "delete middle line")
            MacTest.expectEq(line(doc, 1), "three", "middle line removed")
            MacTest.expectEq(Int(doc.pointee.line_count), 2,
                             "line count after delete")
            MacTest.expect(state.canUndo, "delete line is undoable")
            state.undo()
            MacTest.expectEq(line(doc, 1), "two", "undo restores the line")
        }
        withDoc("a\nb\nc") { doc in
            let state = EditState(doc: doc)
            state.click(row: 0, cell: 0)
            state.shiftClick(row: 1, cell: 1)
            MacTest.expect(state.deleteLine(), "delete selected rows")
            MacTest.expectEq(Int(doc.pointee.line_count), 1,
                             "two rows removed")
            MacTest.expectEq(line(doc, 0), "c", "remaining row after delete")
        }
        withDoc("abc\ndef") { doc in
            let state = EditState(doc: doc)
            state.setCaret(row: 1, col: 0, updateGoal: true)
            MacTest.expect(state.deleteLine(), "delete the last line")
            MacTest.expectEq(line(doc, 1), "",
                             "last line is cleared, not merged")
            MacTest.expectEq(Int(doc.pointee.line_count), 2,
                             "last line still exists")
        }
    }

    /* Core owns the pair cache: the mac wrapper only forwards the setting
     * and focus. A pair is absent without a language, hidden when the
     * pane is unfocused and rebuilt on refocus. */
    private static func testBracketHighlight() {
        withDoc("x(a)") { doc in
            let state = EditState(doc: doc)
            state.setFocused(true)
            state.setHighlightBrackets(true)
            state.setCaret(row: 0, col: 2, updateGoal: true)
            MacTest.expectEq(state.view.brk_kind, UInt8(0),
                             "no pair without a language")
            guard brd_lex_attach(doc, BRD_LANG_CPP) else {
                MacTest.expect(false, "bracket lex attach")
                return
            }
            state.refreshBrackets()
            MacTest.expect(state.view.brk_kind != 0, "pair under the caret")
            MacTest.expectEq(state.view.brk_row0, Int32(0), "open row")
            MacTest.expectEq(state.view.brk_col0, Int32(1), "open col")
            MacTest.expectEq(state.view.brk_col1, Int32(3), "close col")
            state.setHighlightBrackets(false)
            MacTest.expectEq(state.view.brk_kind, UInt8(0),
                             "setting hides the pair")
            state.setHighlightBrackets(true)
            MacTest.expect(state.view.brk_kind != 0,
                           "setting restores the pair")
            state.setFocused(false)
            MacTest.expectEq(state.view.brk_kind, UInt8(0),
                             "unfocused pane hides the pair")
            state.setFocused(true)
            MacTest.expect(state.view.brk_kind != 0,
                           "refocus rebuilds the pair")
        }
    }

    /* A stale mega-line cell count is "unknown", not zero: cell-first
     * placement must not collapse to EOL (M9.8b finding). */
    private static func testMegaLineCellFallbacks() {
        withDoc(String(repeating: "x", count: 300_000)) { doc in
            let state = EditState(doc: doc)
            MacTest.expect(state.setCaretCell(row: 0, cell: 0, byteCol: -1,
                                              updateGoal: true),
                           "mega line cell 0 accepted")
            MacTest.expectEq(state.view.caret_col, Int32(0),
                             "mega line cell 0 is the line start")
            MacTest.expect(!state.caretIsVirtual,
                           "mega line cell 0 is not virtual")

            MacTest.expect(state.setCaretCell(row: 0, cell: 5, byteCol: -1,
                                              updateGoal: true),
                           "mega line cell 5 accepted")
            MacTest.expectEq(state.view.caret_col, Int32(5),
                             "mega line cell 5 maps through the window")

            let before = state.view.caret_col
            MacTest.expect(!state.setCaretCell(row: 0, cell: 5_000_000,
                                               byteCol: -1, updateGoal: true),
                           "unresolvable cell is refused")
            MacTest.expectEq(state.view.caret_col, before,
                             "refused cell keeps the caret")

            MacTest.expect(state.setCaretCell(row: 0, cell: 7, byteCol: 9,
                                              updateGoal: true),
                           "known byte column accepted")
            MacTest.expectEq(state.view.caret_col, Int32(9),
                             "known byte column wins over the cell")

            state.setVspace(true)
            MacTest.expect(state.setCaretCell(row: 0, cell: 0, byteCol: -1,
                                              updateGoal: true),
                           "vspace cell 0 accepted")
            MacTest.expectEq(state.view.caret_cell, Int32(0),
                             "vspace cell 0 keeps the cell")
            MacTest.expectEq(state.view.caret_voff, Int32(0),
                             "vspace cell 0 has no padding")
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
            MacTest.expectEq(line(doc, 1), "\t",
                             "tab follows the document indent style")
        }
    }

    private static func testEditFailureNotice() {
        withDoc("abc") { doc in
            let state = EditState(doc: doc)
            var seen: BrdOomKind?
            state.onEditFailure = { seen = $0 }

            brd_doc_debug_set_budget(doc, 64 * 1024 * 1024,
                                     UInt64(flo_avail(doc.pointee.pool)))
            MacTest.expect(!state.insertText("X"), "typing fails under pressure")
            MacTest.expect(seen == BRD_OOM_KIND_MEMORY, "memory notice")
            MacTest.expectEq(line(doc, 0), "abc", "document untouched")

            seen = nil
            brd_doc_debug_set_budget(doc, brd_doc_text_bytes(doc), 0)
            let big = String(repeating: "a", count: 4096)
            _ = state.pasteText(big)
            MacTest.expect(seen == BRD_OOM_KIND_DOC_LIMIT, "size notice")

            seen = nil
            brd_doc_debug_set_budget(doc, 64 * 1024 * 1024, 0)
            brd_doc_debug_set_history_cap(doc, 0)
            MacTest.expect(!state.insertText("Y"),
                           "typing stops at the undo history cap")
            MacTest.expect(seen == BRD_OOM_KIND_HISTORY, "history notice")
            MacTest.expectEq(line(doc, 0), "abc", "document untouched")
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
            MacTest.expectEq(line(doc, 1), "b\tc", "tab expands, control char dropped")
            state.move(.documentEnd, extend: false, visibleRows: 10)
            MacTest.expect(!state.insertText("\u{1}\u{7F}"), "control-only input is a no-op")
            MacTest.expectEq(line(doc, 1), "b\tc", "control-only input leaves the text intact")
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
            MacTest.expect(state.dirty,
                           "undo before the first save keeps dirty (win rule)")

            state.insertText("d")
            brd_doc_mark_saved(doc)
            MacTest.expect(!state.dirty, "a save clears dirty")
            state.insertText("e")
            MacTest.expect(state.dirty, "editing after a save is dirty again")
            state.undo()
            MacTest.expect(!state.dirty,
                           "undo back to the saved state is clean")
            state.redo()
            MacTest.expect(state.dirty, "redo past the saved state is dirty")
        }
    }

    /* The P1 repro: a pathful load stamps the baseline, so undo back to
     * the loaded text is clean without an intermediate save. */
    private static func testLoadedBaseline() {
        withDoc("abc") { doc in
            brd_doc_mark_loaded(doc)
            let state = EditState(doc: doc)
            MacTest.expect(!state.dirty, "a loaded document is clean")
            state.move(.documentEnd, extend: false, visibleRows: 10)
            state.insertText("d")
            MacTest.expect(state.dirty, "editing after load dirties")
            state.undo()
            MacTest.expect(!state.dirty,
                           "undo back to the loaded text is clean")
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

    private static func testDiagnostics() {
        withDoc("{\"a\": }") { doc in
            let state = EditState(doc: doc)
            _ = brd_diag_attach_limit(doc, BRD_DIAG_JSON,
                                      BRD_DIAG_JSON_STRICT.rawValue, 100)
            var steps = 0
            while brd_diag_pending(doc) && steps < 1000 {
                _ = brd_diag_scan_step(doc, 65536)
                steps += 1
            }
            MacTest.expect(brd_diag_count(doc) > 0, "diagnostics published")
            var expected = BrdDiagSpan()
            MacTest.expect(brd_diag_next(doc, 0, 0, 1, &expected),
                           "diagnostic span available")
            MacTest.expect(state.goToDiagnostic(backward: false),
                           "next problem found")
            MacTest.expectEq(state.view.caret_row, Int32(expected.row),
                             "caret on the error row")
            MacTest.expect(state.view.has_selection, "error span is selected")
            MacTest.expect(state.goToDiagnostic(backward: true),
                           "previous problem found")
        }
    }

    private static func testDiagnosticsWrap() {
        let text = "{\"long\":\"" + String(repeating: "a", count: 40)
            + "\",\"bad\": }"
        withDoc(text) { doc in
            let state = EditState(doc: doc)
            state.setWrap(true)
            state.syncWrap(widthCells: 16, visibleRows: 10)
            _ = brd_diag_attach_limit(doc, BRD_DIAG_JSON,
                                      BRD_DIAG_JSON_STRICT.rawValue, 100)
            var steps = 0
            while brd_diag_pending(doc) && steps < 1000 {
                _ = brd_diag_scan_step(doc, 65536)
                steps += 1
            }
            var expected = BrdDiagSpan()
            MacTest.expect(brd_diag_next(doc, 0, 0, 1, &expected),
                           "wrapped diagnostic span available")
            MacTest.expect(state.goToDiagnostic(backward: false),
                           "wrapped next problem found")
            MacTest.expect(state.wrapEnabled, "wrap stays on after navigation")
            MacTest.expectEq(state.view.caret_row, Int32(expected.row),
                             "wrapped caret on the error row")
            MacTest.expect(state.view.has_selection,
                           "wrapped error span is selected")
            MacTest.expect(state.caretVisualRow() >= 0,
                           "wrapped caret has a visual row")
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
        let gutterOne = EditGeometry.gutterWidth(lineCount: 1, metrics: metrics,
                                                 showLineNumbers: true)
        let gutterOff = EditGeometry.gutterWidth(lineCount: 9, metrics: metrics,
                                                 showLineNumbers: false)
        MacTest.expect(gutter1 > 0 && metrics.digitW > 0, "gutter and digit width")
        MacTest.expect(abs((gutter2 - gutter1) - metrics.digitW) < 0.001,
                       "gutter grows by one digit cell")
        let rule = EditGeometry.gutterRule
        MacTest.expect(abs(gutterOne - (4 * metrics.digitW + rule)) < 0.001,
                       "single-line gutter keeps one spare digit cell")
        MacTest.expect(abs(gutter1 - (4 * metrics.digitW + rule)) < 0.001,
                       "nine-line gutter width rule")
        MacTest.expect(abs(gutter2 - (5 * metrics.digitW + rule)) < 0.001,
                       "ten-line gutter width rule")
        let metrics1x = GridMetrics.make(size: 13, scale: 1)
        let gutter1x = EditGeometry.gutterWidth(lineCount: 100,
                                                metrics: metrics1x,
                                                showLineNumbers: true)
        let gutter2x = EditGeometry.gutterWidth(lineCount: 100,
                                                metrics: metrics,
                                                showLineNumbers: true)
        MacTest.expect(abs((gutter2x - rule) / 2 - (gutter1x - rule)) < 0.01,
                       "gutter width scales with the backing scale")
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

        let view = EditGeometry.viewRect(fromPainter: caret, viewPxH: pxH,
                                         scale: scale)
        MacTest.expectEq(view.minY, (pxH - caret.maxY) / scale,
                         "painter rect flips into view coordinates")
        MacTest.expect(view.minY < pxH / 2, "a top row maps near the top")
        let low = EditGeometry.caretRect(row: rows - 2, cell: 0, metrics: metrics,
                                         hScroll: 0, vScroll: 0, viewPxH: pxH,
                                         width: 2 * scale)
        let lowView = EditGeometry.viewRect(fromPainter: low, viewPxH: pxH,
                                            scale: scale)
        MacTest.expect(lowView.minY > view.minY,
                       "lower rows map below the top row")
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

    /* Place the caret by logical byte through the wrap layout: `click`
     * takes a visual row and a row-local cell. */
    private static func wrapPlace(_ state: EditState, row: Int32, col: Int32) {
        let cell = state.cellOf(row: row, col: col)
        for visual in 0..<state.totalRows {
            guard let wr = state.wrapRow(visual) else { continue }
            let start = Int32(wr.start_cell)
            let end = Int32(wr.end_cell)
            if cell >= start && cell <= end {
                state.click(row: Int32(visual), cell: cell - start)
                return
            }
        }
        MacTest.expect(false, "wrap place target")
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
            MacTest.expect(persist != nil, "wrap persist captures")
            guard let persist = persist else { return }
            MacTest.expectEq(persist.caret_row, Int32(0), "persist keeps the logical row")
            MacTest.expectEq(persist.caret_col, Int32(21), "persist keeps the byte caret")
            MacTest.expectEq(persist.v_scroll, Int32(0),
                             "persist stores the top logical line under wrap")
            MacTest.expectEq(persist.h_scroll, Int32(0),
                             "persist drops the wrap h offset")

            let restored = wrapState(doc)
            restored.restorePersist(persist)
            restored.finishCaret(rows: 1, cells: 16)
            MacTest.expectEq(restored.view.caret_row, Int32(0), "restore logical row")
            MacTest.expectEq(restored.view.caret_col, Int32(21), "restore caret col")
            MacTest.expectEq(restored.view.v_scroll, Int32(1),
                             "wrapped restore pins the caret row")

            let plain = EditState(doc: doc)
            plain.restorePersist(persist)
            MacTest.expectEq(plain.view.caret_col, Int32(21),
                             "a non-wrap pane restores the same caret")
            MacTest.expectEq(plain.view.v_scroll, Int32(0),
                             "a non-wrap pane restores the logical scroll")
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
            let a = EditState(doc: doc)
            let b = EditState(doc: doc)
            a.onDocNote = { note in b.applyForeignNote(note) }

            b.click(row: 0, cell: 1)
            a.click(row: 0, cell: 0)
            MacTest.expect(a.insertText("XX"), "sibling insert")
            MacTest.expectEq(line(doc, 0), "XXabcdef", "inserted text")
            MacTest.expectEq(b.view.caret_col, Int32(3),
                             "sibling caret moved with the insert")
            MacTest.expect(b.dirty, "sibling shares the document dirty flag")
            brd_doc_mark_saved(doc)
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

        /* The note's step chain is applied once: a point right of a
         * replaced selection must not shift twice. */
        withDoc("abcdef") { doc in
            let a = EditState(doc: doc)
            let b = EditState(doc: doc)
            a.onDocNote = { note in b.applyForeignNote(note) }
            b.setCaret(row: 0, col: 5, updateGoal: true)
            a.setCaret(row: 0, col: 1, updateGoal: true)
            a.shiftClick(row: 0, cell: 2)
            MacTest.expect(a.insertText("XY"), "sibling replacement chunk")
            MacTest.expectEq(line(doc, 0), "aXYcdef", "replacement chunk text")
            MacTest.expectEq(b.view.caret_col, Int32(6),
                             "sibling maps the chain exactly once")
        }

        /* Undo of a multi-step group carries a NET wrap record: the
         * sibling must apply it once, not step by step. */
        let wide = String(repeating: "a", count: 24) + "\n"
                 + String(repeating: "b", count: 24)
        withDoc(wide) { doc in
            let a = wrapState(doc, rows: 4, cells: 16)
            let b = wrapState(doc, rows: 4, cells: 16)
            a.onDocNote = { note in b.applyForeignNote(note) }
            MacTest.expectEq(b.totalRows, 4, "sibling wrap fixture")
            a.selectAll()
            MacTest.expect(a.insertText("x\ny"), "wrap sibling chunk replace")
            MacTest.expectEq(doc.pointee.line_count, 2,
                             "wrap sibling chunk lines")
            MacTest.expectEq(b.totalRows, 2, "sibling wrap follows the chunk")
            MacTest.expect(a.undo(), "wrap sibling chunk undo")
            MacTest.expectEq(doc.pointee.line_count, 2,
                             "wrap sibling undo lines")
            while a.wrapScanPending { _ = a.wrapScanStep(budget: 0.05) }
            while b.wrapScanPending { _ = b.wrapScanStep(budget: 0.05) }
            MacTest.expectEq(b.totalRows, 4,
                             "sibling wrap applies the undo record")
        }
    }

    /* Split: the new pane starts with the source pane's portable view,
     * while its own display flags and wrap layout stay untouched. */
    private static func testSplitCopy() {
        withDoc("one\ntwo\nthree\nfour") { doc in
            let a = EditState(doc: doc)
            let b = EditState(doc: doc)
            a.finishCaret(rows: 2, cells: 40)
            a.click(row: 1, cell: 0)
            a.shiftClick(row: 2, cell: 2)
            a.setScroll(vScroll: 1, hScroll: 0)
            a.setShowInvisibles(true)
            a.toggleOverwrite()
            MacTest.expect(a.view.has_selection, "split fixture selection")
            MacTest.expect(b.copyViewFrom(a, rows: 2, cells: 40),
                           "split copies the view")
            MacTest.expectEq(b.view.caret_row, a.view.caret_row,
                             "split caret row")
            MacTest.expectEq(b.view.caret_col, a.view.caret_col,
                             "split caret column")
            MacTest.expectEq(b.view.v_scroll, Int32(1), "split scroll")
            MacTest.expectEq(b.view.sel_row0, a.view.sel_row0,
                             "split selection start row")
            MacTest.expectEq(b.view.sel_col0, a.view.sel_col0,
                             "split selection start column")
            MacTest.expectEq(b.view.sel_row1, a.view.sel_row1,
                             "split selection end row")
            MacTest.expectEq(b.view.sel_col1, a.view.sel_col1,
                             "split selection end column")
            MacTest.expectEq(b.anchorRow, a.anchorRow, "split anchor row")
            MacTest.expectEq(b.anchorCol, a.anchorCol, "split anchor column")
            MacTest.expectEq(b.goalCell, a.goalCell, "split goal cell")
            MacTest.expect(!b.showInvisibles,
                           "split keeps the destination display flags")
            MacTest.expect(!b.overwriteEnabled,
                           "split keeps the destination overwrite mode")

            _ = a.move(.left, extend: false, visibleRows: 2, visibleCells: 40)
            MacTest.expect(b.view.has_selection,
                           "split panes stay independent")
            MacTest.expectEq(b.view.caret_row, Int32(2),
                             "sibling move does not touch the copy")
        }

        withDoc("abcd\nefgh") { doc in
            let a = EditState(doc: doc)
            let b = EditState(doc: doc)
            a.beginBlock(row: 0, cell: 1)
            a.extendBlock(row: 1, cell: 2)
            MacTest.expect(b.copyViewFrom(a, rows: 4, cells: 40),
                           "split copies a block selection")
            MacTest.expectEq(b.view.sel_mode, BRD_SEL_BLOCK,
                             "split block mode")
            MacTest.expectEq(b.view.blk_r0, Int32(0), "split block row 0")
            MacTest.expectEq(b.view.blk_c0, Int32(1), "split block cell 0")
            MacTest.expectEq(b.view.blk_r1, Int32(1), "split block row 1")
            MacTest.expectEq(b.view.blk_c1, Int32(2), "split block cell 1")
            MacTest.expectEq(b.view.caret_row, a.view.caret_row,
                             "split block caret row")
        }

        let text = String(repeating: "a", count: 24) + "\n"
                 + String(repeating: "b", count: 24)
        withDoc(text) { doc in
            let a = wrapState(doc, rows: 2, cells: 16)
            let b = wrapState(doc, rows: 2, cells: 16)
            a.click(row: 2, cell: 0)
            a.setScroll(vScroll: 2, hScroll: 0)
            MacTest.expect(a.view.v_scroll > 0, "split wrap fixture scroll")
            MacTest.expect(b.copyViewFrom(a, rows: 2, cells: 16),
                           "split copies a wrapped view")
            MacTest.expectEq(b.view.v_scroll, a.view.v_scroll,
                             "split wrapped scroll")
            MacTest.expectEq(b.totalRows, a.totalRows,
                             "split wrapped row count")
            MacTest.expectEq(b.wrapWidthCells, 16, "split wrap width")
            MacTest.expect(b.wrapLayout != a.wrapLayout,
                           "split keeps its own wrap layout")
        }
    }

    /* MARK: - Clipboard */

    private static func testCopySelection() {
        withDoc("one\ntwo\nthree") { doc in
            let state = EditState(doc: doc)
            MacTest.expect(state.selectedText() == nil, "copy needs a selection")
            state.click(row: 0, cell: 1)
            state.shiftClick(row: 1, cell: 2)
            MacTest.expectEq(state.selectedText() ?? "", "ne\ntw",
                             "copy joins rows with LF")
            state.click(row: 0, cell: 0)
            state.shiftClick(row: 2, cell: 0)
            MacTest.expectEq(state.selectedText() ?? "", "one\ntwo\n",
                             "copy ending at a line start keeps the trailing LF")
            state.selectAll()
            MacTest.expectEq(state.selectedText() ?? "", "one\ntwo\nthree",
                             "copy all")
        }
        withDoc("\tx 你\nz") { doc in
            let state = EditState(doc: doc)
            state.selectAll()
            MacTest.expectEq(state.selectedText() ?? "", "\tx 你\nz",
                             "copy keeps tabs and wide text")
        }
        withDoc("a\r\nb\rc") { doc in
            let state = EditState(doc: doc)
            state.selectAll()
            MacTest.expectEq(state.selectedText() ?? "", "a\nb\nc",
                             "copy publishes LF for CRLF and CR documents")
        }
    }

    private static func testPasteText() {
        withDoc("ab") { doc in
            let state = EditState(doc: doc)
            state.click(row: 0, cell: 1)
            MacTest.expect(state.pasteText("XY"), "paste single line")
            MacTest.expectEq(line(doc, 0), "aXYb", "paste inserts at the caret")
            MacTest.expectEq(state.view.caret_col, Int32(3),
                             "paste caret after the text")
            MacTest.expect(state.dirty, "paste dirties the document")
            MacTest.expect(state.undo(), "undo paste")
            MacTest.expectEq(line(doc, 0), "ab", "undo paste text")
            MacTest.expectEq(state.view.caret_col, Int32(1), "undo paste caret")
            MacTest.expect(!state.canUndo, "paste is one undo record")
            MacTest.expect(state.redo(), "redo paste")
            MacTest.expectEq(line(doc, 0), "aXYb", "redo paste text")
        }

        withDoc("ab\ncd") { doc in
            let state = EditState(doc: doc)
            state.click(row: 0, cell: 1)
            MacTest.expect(state.pasteText("1\n2\n3"), "paste multi-line")
            MacTest.expectEq(doc.pointee.line_count, 4, "paste adds rows")
            MacTest.expectEq(line(doc, 0), "a1", "first pasted line joins the head")
            MacTest.expectEq(line(doc, 1), "2", "middle pasted line")
            MacTest.expectEq(line(doc, 2), "3b", "tail joins the last pasted line")
            MacTest.expectEq(line(doc, 3), "cd", "rows below are preserved")
            MacTest.expectEq(state.view.caret_row, Int32(2), "paste caret row")
            MacTest.expectEq(state.view.caret_col, Int32(1), "paste caret col")
            MacTest.expect(state.undo(), "undo multi-line paste")
            MacTest.expectEq(doc.pointee.line_count, 2, "undo removes pasted rows")
            MacTest.expectEq(line(doc, 0), "ab", "undo restores the first line")
            MacTest.expectEq(line(doc, 1), "cd", "undo restores the second line")
            MacTest.expectEq(state.view.caret_row, Int32(0),
                             "undo restores the caret row")
            MacTest.expectEq(state.view.caret_col, Int32(1),
                             "undo restores the caret col")
            MacTest.expect(!state.canUndo, "multi-line paste is one undo record")
            MacTest.expect(state.redo(), "redo multi-line paste")
            MacTest.expectEq(state.view.caret_row, Int32(2),
                             "redo restores the caret row")
        }

        withDoc("ab") { doc in
            let state = EditState(doc: doc)
            state.move(.documentEnd, extend: false, visibleRows: 10)
            MacTest.expect(state.pasteText("X\n"), "paste with a trailing break")
            MacTest.expectEq(doc.pointee.line_count, 2, "trailing break adds a row")
            MacTest.expectEq(line(doc, 0), "abX", "text before the trailing break")
            MacTest.expectEq(line(doc, 1), "", "trailing break leaves an empty row")
        }

        withDoc("ab") { doc in
            let state = EditState(doc: doc)
            state.move(.documentEnd, extend: false, visibleRows: 10)
            MacTest.expect(state.pasteText("1\r\n2\rX"), "paste normalizes CRLF/CR")
            MacTest.expectEq(doc.pointee.line_count, 3, "CRLF and CR split rows")
            MacTest.expectEq(line(doc, 0), "ab1", "CRLF first line")
            MacTest.expectEq(line(doc, 1), "2", "CR line")
            MacTest.expectEq(line(doc, 2), "X", "bare CR line")
        }

        withDoc("\ta") { doc in
            brd_doc_set_indent_mode(doc, BRD_INDENT_TABS)
            let state = EditState(doc: doc)
            state.click(row: 0, cell: 0)
            MacTest.expect(state.pasteText("    x"), "indent conversion paste")
            MacTest.expectEq(line(doc, 0), "\tx\ta",
                             "the pasted indent adopts the document style")
            MacTest.expect(state.undo(), "indent conversion undo")
            MacTest.expectEq(line(doc, 0), "    x\ta",
                             "undo reverts the conversion")
            MacTest.expect(state.undo(), "indent conversion paste undo")
            MacTest.expectEq(line(doc, 0), "\ta", "undo reverts the paste")
        }

        withDoc("hello world") { doc in
            let state = EditState(doc: doc)
            state.click(row: 0, cell: 0)
            state.shiftClick(row: 0, cell: 5)
            MacTest.expect(state.pasteText("bye\nworld"), "paste over a selection")
            MacTest.expectEq(doc.pointee.line_count, 2, "replacement adds a row")
            MacTest.expectEq(line(doc, 0), "bye", "replacement first line")
            MacTest.expectEq(line(doc, 1), "world world", "replacement tail")
            MacTest.expectEq(state.view.caret_row, Int32(1),
                             "replacement caret row")
            MacTest.expect(state.undo(), "undo replacement paste")
            MacTest.expectEq(line(doc, 0), "hello world", "undo restores the text")
            MacTest.expect(state.hasSelection, "undo restores the selection")
            MacTest.expectEq(state.view.sel_col1, Int32(5),
                             "undo restores the selection end")
            MacTest.expect(!state.canUndo, "replacement paste is one undo record")
        }

        withDoc("hello") { doc in
            let state = EditState(doc: doc)
            state.click(row: 0, cell: 0)
            state.shiftClick(row: 0, cell: 5)
            MacTest.expect(state.pasteText(""), "empty paste clears the selection")
            MacTest.expectEq(line(doc, 0), "", "selection deleted")
            MacTest.expect(state.undo(), "undo empty paste")
            MacTest.expectEq(line(doc, 0), "hello", "undo restores the text")
        }

        withDoc("abc") { doc in
            let state = EditState(doc: doc)
            state.click(row: 0, cell: 1)
            MacTest.expect(!state.pasteText(""),
                           "empty paste without a selection is a no-op")
            MacTest.expectEq(line(doc, 0), "abc", "empty paste leaves the text")
            MacTest.expect(!state.canUndo, "empty paste writes no history")
        }

        withDoc("x") { doc in
            let state = EditState(doc: doc)
            state.move(.documentEnd, extend: false, visibleRows: 10)
            MacTest.expect(state.pasteText("😀你"), "paste astral and wide text")
            MacTest.expectEq(line(doc, 0), "x😀你", "Unicode paste text")
        }

        withDoc("abcdefghijklmnop\nsecond") { doc in
            let state = wrapState(doc)
            state.click(row: 0, cell: 3)
            let before = state.totalRows
            MacTest.expect(state.pasteText("X\nY\nZ"), "paste under wrap")
            MacTest.expectEq(doc.pointee.line_count, 4, "wrap paste adds rows")
            MacTest.expectEq(line(doc, 0), "abcX", "wrap paste first line")
            MacTest.expectEq(line(doc, 1), "Y", "wrap paste second line")
            MacTest.expectEq(line(doc, 2), "Zdefghijklmnop",
                             "wrap paste tail")
            MacTest.expectEq(line(doc, 3), "second", "wrap paste keeps rows below")
            MacTest.expectEq(state.totalRows, before + 2,
                             "wrap layout follows pasted rows")
            let visual = state.caretVisualRow()
            MacTest.expect(visual >= 0 && visual < state.totalRows,
                           "wrap caret maps into the layout")
            MacTest.expect(state.undo(), "undo wrap paste")
            MacTest.expectEq(doc.pointee.line_count, 2, "undo wrap paste rows")
            MacTest.expectEq(state.totalRows, before,
                             "undo restores the wrap layout")
            MacTest.expectEq(state.caretVisualRow(), 0,
                             "undo restores the wrap caret")
        }

        withDoc("abcdef") { doc in
            let a = EditState(doc: doc)
            let b = EditState(doc: doc)
            a.onDocNote = { note in b.applyForeignNote(note) }
            b.click(row: 0, cell: 6)
            a.click(row: 0, cell: 2)
            MacTest.expect(a.pasteText("X\nY"), "sibling paste")
            MacTest.expectEq(line(doc, 0), "abX", "sibling paste first line")
            MacTest.expectEq(line(doc, 1), "Ycdef", "sibling paste tail")
            MacTest.expectEq(b.view.caret_row, Int32(1),
                             "sibling caret maps through the range insert")
            MacTest.expectEq(b.view.caret_col, Int32(5),
                             "sibling caret keeps its offset from the tail")
            MacTest.expect(a.undo(), "sibling paste undo")
            MacTest.expectEq(b.view.caret_row, Int32(0),
                             "sibling caret returns after undo")
            MacTest.expectEq(b.view.caret_col, Int32(6),
                             "sibling caret column restored")
        }
    }

    /* MARK: - Indentation */

    private final class CountingClipboard: MacClipboardBackend {
        var bytes: [UInt8] = []
        var column = false
        var reads = 0

        func readClipboard() -> (bytes: [UInt8], column: Bool)? {
            reads += 1
            return (bytes, column)
        }

        func writeClipboard(_ bytes: [UInt8], json: [UInt8]?,
                            column: Bool) -> Bool {
            self.bytes = bytes
            self.column = column
            return true
        }

        func hasClipboard() -> Bool { !bytes.isEmpty }
    }

    /* The paste path reads the platform clipboard once: the bytes go
     * straight into the core transaction, column marker included. */
    private static func testPasteReadsClipboardOnce() {
        withDoc("ab") { doc in
            let state = EditState(doc: doc)
            let clip = CountingClipboard()
            clip.bytes = Array("XY".utf8)
            state.clipboardBackend = clip
            state.click(row: 0, cell: 1)
            MacTest.expect(state.paste(), "backend paste")
            MacTest.expectEq(clip.reads, 1, "backend paste reads once")
            MacTest.expectEq(line(doc, 0), "aXYb", "backend paste inserts")
        }

        withDoc("ab\ncd") { doc in
            let state = EditState(doc: doc)
            let clip = CountingClipboard()
            clip.bytes = Array("X\nY\nZ".utf8)
            clip.column = true
            state.clipboardBackend = clip
            state.click(row: 0, cell: 1)
            MacTest.expect(state.paste(), "backend column paste")
            MacTest.expectEq(clip.reads, 1, "backend column paste reads once")
            MacTest.expectEq(line(doc, 0), "aXb", "backend column row 0")
            MacTest.expectEq(line(doc, 1), "cYd", "backend column row 1")
            MacTest.expectEq(line(doc, 2), " Z", "backend column grows EOF")
        }

        withDoc("abc") { doc in
            let state = EditState(doc: doc)
            let clip = CountingClipboard()
            state.clipboardBackend = clip
            state.click(row: 0, cell: 1)
            MacTest.expect(!state.paste(), "empty backend paste is a no-op")
            MacTest.expectEq(clip.reads, 1, "empty backend paste reads once")
            MacTest.expectEq(line(doc, 0), "abc", "empty backend keeps the text")
        }
    }

    private static func testAutoindent() {
        withDoc("    abc") { doc in
            let state = EditState(doc: doc)
            state.move(.documentEnd, extend: false, visibleRows: 10)
            MacTest.expect(state.insertNewline(), "enter indented line")
            MacTest.expectEq(doc.pointee.line_count, 2, "enter splits")
            MacTest.expectEq(line(doc, 0), "    abc", "head keeps the text")
            MacTest.expectEq(line(doc, 1), "    ", "new line copies the indent")
            MacTest.expectEq(state.view.caret_row, Int32(1), "indent caret row")
            MacTest.expectEq(state.view.caret_col, Int32(4), "indent caret col")
            MacTest.expect(state.undo(), "undo indent enter")
            MacTest.expectEq(doc.pointee.line_count, 1, "undo merges the rows")
            MacTest.expectEq(line(doc, 0), "    abc", "undo restores the text")
            MacTest.expectEq(state.view.caret_col, Int32(7),
                             "undo restores the caret")
            MacTest.expect(!state.canUndo, "indent enter is one undo record")
        }

        withDoc("\tabc") { doc in
            let state = EditState(doc: doc)
            state.move(.documentEnd, extend: false, visibleRows: 10)
            state.insertNewline()
            MacTest.expectEq(line(doc, 1), "\t", "tab indent is copied as-is")
        }

        withDoc("    abc") { doc in
            let state = EditState(doc: doc)
            state.click(row: 0, cell: 6)
            state.insertNewline()
            MacTest.expectEq(line(doc, 0), "    ab", "middle split head")
            MacTest.expectEq(line(doc, 1), "    c", "middle split copies the indent")
            MacTest.expectEq(state.view.caret_col, Int32(4), "middle split caret")
        }

        withDoc("    abc") { doc in
            let state = EditState(doc: doc)
            state.click(row: 0, cell: 2)
            state.insertNewline()
            MacTest.expectEq(line(doc, 0), "  ", "split inside the indent head")
            MacTest.expectEq(line(doc, 1), "  abc", "split inside the indent tail")
            MacTest.expectEq(state.view.caret_col, Int32(0),
                             "no double indent inside the run")
        }

        withDoc("    ") { doc in
            let state = EditState(doc: doc)
            state.move(.documentEnd, extend: false, visibleRows: 10)
            state.insertNewline()
            MacTest.expectEq(line(doc, 0), "    ", "whitespace-only head")
            MacTest.expectEq(line(doc, 1), "    ",
                             "whitespace-only line copies the run")
            MacTest.expectEq(state.view.caret_col, Int32(4),
                             "whitespace-only caret")
        }

        withDoc("a\n\nb") { doc in
            let state = EditState(doc: doc)
            state.click(row: 1, cell: 0)
            state.insertNewline()
            MacTest.expectEq(doc.pointee.line_count, 4, "empty line still splits")
            MacTest.expectEq(line(doc, 1), "", "empty line head")
            MacTest.expectEq(line(doc, 2), "", "empty line gets no indent")
            MacTest.expectEq(state.view.caret_col, Int32(0), "empty line caret")
        }

        withDoc("  one two") { doc in
            let state = EditState(doc: doc)
            state.click(row: 0, cell: 6)
            state.shiftClick(row: 0, cell: 9)
            state.insertNewline()
            MacTest.expectEq(line(doc, 0), "  one ",
                             "selection deleted before enter")
            MacTest.expectEq(line(doc, 1), "  ", "indent copied after the delete")
            MacTest.expectEq(state.view.caret_col, Int32(2),
                             "selection enter caret")
            MacTest.expect(state.undo(), "undo selection enter")
            MacTest.expectEq(line(doc, 0), "  one two",
                             "undo restores the selection text")
            MacTest.expect(state.hasSelection,
                           "undo restores the selection")
        }

        withDoc("  abc\ndef") { doc in
            let state = wrapState(doc)
            state.click(row: 0, cell: 5)
            state.insertNewline()
            MacTest.expectEq(line(doc, 1), "  ", "wrap enter copies the indent")
            MacTest.expectEq(state.totalRows, 3,
                             "wrap layout follows split and indent")
            MacTest.expectEq(state.caretVisualRow(), 1,
                             "wrap caret lands on the new row")
        }

        let longLine = "    " + String(repeating: "a", count: 60)
        withDoc(longLine) { doc in
            let state = wrapState(doc)
            wrapPlace(state, row: 0, col: 50)
            MacTest.expectEq(state.view.caret_col, Int32(50),
                             "long line caret byte")
            state.insertNewline()
            MacTest.expectEq(line(doc, 1),
                             "    " + String(repeating: "a", count: 14),
                             "long wrapped tail copies the indent")
            MacTest.expectEq(state.totalRows, 6,
                             "wrap layout counts the copied indent")
            MacTest.expectEq(state.caretVisualRow(), 5,
                             "wrap caret lands on the indented tail row")
        }

        withDoc("  abc") { doc in
            let a = EditState(doc: doc)
            let b = EditState(doc: doc)
            a.onDocNote = { note in b.applyForeignNote(note) }
            b.click(row: 0, cell: 5)
            a.click(row: 0, cell: 5)
            a.insertNewline()
            MacTest.expectEq(b.view.caret_row, Int32(1),
                             "sibling follows the autoindent split")
            MacTest.expectEq(b.view.caret_col, Int32(0),
                             "sibling stays at the indent start")
        }
    }

    private static func testSmartTab() {
        withDoc("a\nb\nc") { doc in
            brd_doc_set_indent_mode(doc, BRD_INDENT_SPACES)
            let state = EditState(doc: doc)
            state.click(row: 0, cell: 0)
            state.shiftClick(row: 2, cell: 1)
            MacTest.expect(state.insertTab(), "tab indents the selection")
            MacTest.expectEq(line(doc, 0), "    a", "indent row 0")
            MacTest.expectEq(line(doc, 1), "    b", "indent row 1")
            MacTest.expectEq(line(doc, 2), "    c", "indent row 2")
            MacTest.expectEq(state.view.sel_col0, Int32(0),
                             "indent keeps the top at line start")
            MacTest.expectEq(state.view.sel_col1, Int32(5),
                             "indent shifts the selection end")
            MacTest.expectEq(state.view.caret_col, Int32(5),
                             "indent shifts the caret")

            MacTest.expect(state.insertTab(outdent: true),
                           "shift-tab outdents the selection")
            MacTest.expectEq(line(doc, 0), "a", "outdent row 0")
            MacTest.expectEq(line(doc, 1), "b", "outdent row 1")
            MacTest.expectEq(line(doc, 2), "c", "outdent row 2")
            MacTest.expectEq(state.view.sel_col1, Int32(1),
                             "outdent restores the selection end")
            MacTest.expectEq(state.view.caret_col, Int32(1),
                             "outdent restores the caret")

            MacTest.expect(state.undo(), "undo outdent")
            MacTest.expectEq(line(doc, 0), "    a", "undo restores the indent")
            MacTest.expect(state.undo(), "undo indent")
            MacTest.expectEq(line(doc, 0), "a", "undo restores the row")
            MacTest.expect(!state.canUndo, "indent is one undo record")
        }

        withDoc("    a\nb") { doc in
            brd_doc_set_indent_mode(doc, BRD_INDENT_SPACES)
            let state = EditState(doc: doc)
            state.click(row: 0, cell: 0)
            state.move(.lineEnd, extend: false, visibleRows: 10)
            MacTest.expect(state.insertTab(outdent: true),
                           "shift-tab outdents the caret line")
            MacTest.expectEq(line(doc, 0), "a", "caret line outdented")
            MacTest.expectEq(line(doc, 1), "b", "other rows untouched")
            MacTest.expectEq(state.view.caret_col, Int32(1),
                             "outdent shifts the caret")
        }

        withDoc("abc") { doc in
            let state = EditState(doc: doc)
            state.click(row: 0, cell: 0)
            MacTest.expect(!state.insertTab(outdent: true),
                           "outdent without whitespace is a no-op")
            MacTest.expectEq(line(doc, 0), "abc", "no-op leaves the text")
            MacTest.expect(!state.canUndo, "no-op writes no history")
        }

        withDoc("a\nb") { doc in
            brd_doc_set_indent_mode(doc, BRD_INDENT_SPACES)
            let state = wrapState(doc)
            state.selectAll()
            MacTest.expect(state.insertTab(), "tab indents under wrap")
            MacTest.expectEq(line(doc, 0), "    a", "wrap indent row 0")
            MacTest.expectEq(line(doc, 1), "    b", "wrap indent row 1")
            MacTest.expectEq(state.totalRows, 2, "wrap layout keeps the row count")
        }

        withDoc("abc") { doc in
            brd_doc_set_indent_mode(doc, BRD_INDENT_SPACES)
            let state = EditState(doc: doc)
            state.click(row: 0, cell: 1)
            state.shiftClick(row: 0, cell: 2)
            MacTest.expect(state.insertTab(),
                           "tab replaces a one-line selection")
            MacTest.expectEq(line(doc, 0), "a   c",
                             "one-line selection tab inserts a tab step")
            MacTest.expect(state.undo(), "one-line selection tab undo")
            MacTest.expectEq(line(doc, 0), "abc",
                             "one-line selection tab undo text")
        }
    }

    /* MARK: - Virtual space */

    private static func testVspace() {
        withDoc("ab\ncd") { doc in
            let state = EditState(doc: doc)
            state.setVspace(true)
            state.click(row: 0, cell: 5)
            MacTest.expectEq(state.view.caret_col, Int32(2), "vspace click col")
            MacTest.expectEq(state.view.caret_cell, Int32(5), "vspace click cell")
            MacTest.expectEq(state.view.caret_voff, Int32(3), "vspace click offset")
            MacTest.expectEq(state.charColumn().column, Int32(6),
                             "vspace status shows the cell")

            state.move(.right, extend: false, visibleRows: 10)
            MacTest.expectEq(state.view.caret_cell, Int32(6), "vspace right cell")
            state.move(.left, extend: false, visibleRows: 10)
            MacTest.expectEq(state.view.caret_cell, Int32(5), "vspace left cell")
            state.move(.left, extend: false, visibleRows: 10)
            state.move(.left, extend: false, visibleRows: 10)
            state.move(.left, extend: false, visibleRows: 10)
            MacTest.expectEq(state.view.caret_cell, Int32(2),
                             "vspace left reaches the line end")
            state.move(.left, extend: false, visibleRows: 10)
            MacTest.expectEq(state.view.caret_col, Int32(1),
                             "vspace left re-enters the text")
            MacTest.expectEq(state.view.caret_cell, Int32(1),
                             "vspace left keeps the cell")
        }

        withDoc("abcdef\nab\nabcdef") { doc in
            let state = EditState(doc: doc)
            state.setVspace(true)
            state.click(row: 0, cell: 5)
            state.move(.lineDown, extend: false, visibleRows: 10)
            MacTest.expectEq(state.view.caret_row, Int32(1), "vspace down row")
            MacTest.expectEq(state.view.caret_cell, Int32(5),
                             "vspace down keeps the goal cell")
            MacTest.expectEq(state.view.caret_col, Int32(2),
                             "vspace down clamps the byte col")
            state.move(.lineDown, extend: false, visibleRows: 10)
            MacTest.expectEq(state.view.caret_cell, Int32(5),
                             "vspace down returns to the long line")
            MacTest.expectEq(state.view.caret_col, Int32(5),
                             "vspace down byte col follows the cell")
            state.move(.lineUp, extend: false, visibleRows: 10)
            MacTest.expectEq(state.view.caret_row, Int32(1), "vspace up row")
            MacTest.expectEq(state.view.caret_cell, Int32(5),
                             "vspace up keeps the goal cell")
            MacTest.expectEq(state.view.caret_voff, Int32(3),
                             "vspace up stays virtual")

            state.move(.lineEnd, extend: false, visibleRows: 10)
            MacTest.expectEq(state.view.caret_col, Int32(2),
                             "vspace End returns to the text end")
            MacTest.expectEq(state.view.caret_cell, Int32(-1),
                             "vspace End clears the cell")
        }

        withDoc("ab") { doc in
            let state = EditState(doc: doc)
            state.setVspace(true)
            state.click(row: 0, cell: 5)
            MacTest.expect(state.insertText("X"), "vspace typing")
            MacTest.expectEq(line(doc, 0), "ab   X", "vspace typing pads")
            MacTest.expectEq(state.view.caret_col, Int32(6),
                             "vspace typing caret")
            MacTest.expect(state.undo(), "vspace typing undo")
            MacTest.expectEq(line(doc, 0), "ab", "vspace typing undo text")
            MacTest.expect(!state.canUndo, "vspace typing is one undo record")

            state.click(row: 0, cell: 5)
            MacTest.expect(state.pasteText("XY"), "vspace paste")
            MacTest.expectEq(line(doc, 0), "ab   XY", "vspace paste pads")
            MacTest.expect(state.undo(), "vspace paste undo")
            MacTest.expectEq(line(doc, 0), "ab", "vspace paste undo text")

            state.click(row: 0, cell: 5)
            MacTest.expect(state.insertTab(), "vspace tab")
            MacTest.expectEq(line(doc, 0), "ab   \t", "vspace tab pads to the stop")
            MacTest.expectEq(state.caretCell(), Int32(8),
                             "vspace tab stops at cell 8")
            state.undo()

            state.click(row: 0, cell: 5)
            MacTest.expect(state.insertNewline(), "vspace enter")
            MacTest.expectEq(doc.pointee.line_count, 2, "vspace enter splits")
            MacTest.expectEq(line(doc, 0), "ab", "vspace enter leaves no padding")
            MacTest.expectEq(line(doc, 1), "", "vspace enter creates an empty row")
            MacTest.expectEq(state.view.caret_row, Int32(1), "vspace enter row")
            MacTest.expectEq(state.view.caret_col, Int32(0), "vspace enter col")
        }

        withDoc("ab\ncd") { doc in
            let state = EditState(doc: doc)
            state.setVspace(true)
            state.click(row: 0, cell: 5)
            MacTest.expect(state.backspace(), "vspace backspace 1")
            MacTest.expectEq(state.view.caret_cell, Int32(4), "vspace backspace cell")
            state.backspace()
            state.backspace()
            MacTest.expectEq(state.view.caret_cell, Int32(-1),
                             "vspace backspace reaches the line end")
            MacTest.expectEq(state.view.caret_col, Int32(2),
                             "vspace backspace keeps the text")
            MacTest.expectEq(line(doc, 0), "ab", "vspace backspace does not edit")

            state.click(row: 0, cell: 5)
            MacTest.expect(state.deleteForward(), "vspace delete merges")
            MacTest.expectEq(doc.pointee.line_count, 1, "vspace delete merges rows")
            MacTest.expectEq(line(doc, 0), "abcd", "vspace delete text")
        }

        withDoc("abcdefghijklmnopqrst") { doc in
            let state = EditState(doc: doc)
            state.setVspace(true)
            state.click(row: 0, cell: 22)
            MacTest.expectEq(state.view.caret_voff, Int32(2), "wrap policy virtual")
            state.setWrap(true)
            MacTest.expectEq(state.view.caret_cell, Int32(-1),
                             "wrap clears virtuality")
            MacTest.expectEq(state.view.caret_col, Int32(20),
                             "wrap clamps to the line end")
            state.click(row: 1, cell: 30)
            MacTest.expectEq(state.view.caret_col, Int32(20),
                             "wrap click clamps to the wrapped row end")
        }

        withDoc("\tb") { doc in
            let state = EditState(doc: doc)
            state.setVspace(true)
            state.click(row: 0, cell: 2)
            let persist = state.capturePersist()
            guard let persist = persist else {
                MacTest.expect(false, "vspace persist captures")
                return
            }
            let restored = EditState(doc: doc)
            restored.setVspace(true)
            restored.restorePersist(persist)
            MacTest.expectEq(restored.view.caret_cell, Int32(2),
                             "vspace restore intra-tab cell")
        }

        withDoc("ab") { doc in
            let state = EditState(doc: doc)
            state.setVspace(true)
            state.click(row: 0, cell: 5)
            let persist = state.capturePersist()
            guard let persist = persist else {
                MacTest.expect(false, "vspace persist captures")
                return
            }
            MacTest.expectEq(persist.caret_cell, Int32(5),
                             "vspace persist cell")
            let restored = EditState(doc: doc)
            restored.setVspace(true)
            restored.restorePersist(persist)
            MacTest.expectEq(restored.view.caret_cell, Int32(5),
                             "vspace restore cell")
            MacTest.expectEq(restored.view.caret_voff, Int32(3),
                             "vspace restore offset")
            MacTest.expectEq(restored.view.caret_col, Int32(2),
                             "vspace restore byte col")
        }

        withDoc("ab") { doc in
            let a = EditState(doc: doc)
            let b = EditState(doc: doc)
            a.setVspace(true)
            b.setVspace(true)
            a.onDocNote = { note in b.applyForeignNote(note) }
            b.click(row: 0, cell: 5)
            a.click(row: 0, cell: 0)
            MacTest.expect(a.insertText("X"), "vspace sibling insert")
            MacTest.expectEq(line(doc, 0), "Xab", "vspace sibling text")
            MacTest.expectEq(b.view.caret_col, Int32(3),
                             "vspace sibling byte col")
            MacTest.expectEq(b.view.caret_cell, Int32(6),
                             "vspace sibling keeps the offset")
            MacTest.expectEq(b.view.caret_voff, Int32(3),
                             "vspace sibling offset")
        }
    }

    /* MARK: - Overwrite */

    private static func testOverwrite() {
        withDoc("abc") { doc in
            let state = EditState(doc: doc)
            state.setOverwrite(true)
            MacTest.expect(state.insertText("X"), "overwrite ASCII")
            MacTest.expectEq(line(doc, 0), "Xbc", "overwrite replaces a cluster")
            MacTest.expectEq(state.view.caret_col, Int32(1),
                             "overwrite caret")
            MacTest.expect(state.undo(), "overwrite undo")
            MacTest.expectEq(line(doc, 0), "abc", "overwrite undo text")
            MacTest.expect(!state.canUndo, "overwrite is one undo record")
        }

        withDoc("你b") { doc in
            let state = EditState(doc: doc)
            state.setOverwrite(true)
            MacTest.expect(state.insertText("a"), "overwrite wide")
            MacTest.expectEq(line(doc, 0), "ab", "overwrite removes the wide cluster")
        }

        withDoc("\tb") { doc in
            let state = EditState(doc: doc)
            state.setVspace(true)
            state.setOverwrite(true)
            state.click(row: 0, cell: 2)
            MacTest.expectEq(state.view.caret_cell, Int32(2),
                             "overwrite intra-tab cell")
            MacTest.expect(state.insertText("X"), "overwrite intra-tab")
            MacTest.expectEq(line(doc, 0), "  X b",
                             "overwrite splits the tab")
            MacTest.expect(state.undo(), "overwrite intra-tab undo")
            MacTest.expectEq(line(doc, 0), "\tb", "overwrite restores the tab")
            MacTest.expect(!state.canUndo, "overwrite intra-tab is one undo record")
        }

        withDoc("ab") { doc in
            let state = EditState(doc: doc)
            state.setOverwrite(true)
            state.click(row: 0, cell: 0)
            MacTest.expect(state.insertTab(), "overwrite tab")
            MacTest.expectEq(line(doc, 0), "\tb",
                             "overwrite tab replaces the cluster")
            MacTest.expectEq(state.view.caret_col, Int32(1),
                             "overwrite tab caret")
        }

        withDoc("\tb") { doc in
            let state = EditState(doc: doc)
            state.setVspace(true)
            state.click(row: 0, cell: 2)
            MacTest.expect(state.insertTab(), "vspace intra-tab")
            MacTest.expectEq(line(doc, 0), "  \t  b", "intra-tab tab split")
            MacTest.expectEq(state.caretCell(), Int32(4),
                             "intra-tab tab caret")
        }

        withDoc("ab") { doc in
            let state = EditState(doc: doc)
            state.setVspace(true)
            state.setOverwrite(true)
            state.click(row: 0, cell: 5)
            MacTest.expect(state.insertText("X"), "overwrite virtual")
            MacTest.expectEq(line(doc, 0), "ab   X",
                             "overwrite on a virtual cell inserts")
        }

        withDoc("abcdef") { doc in
            let state = EditState(doc: doc)
            state.setOverwrite(true)
            state.click(row: 0, cell: 1)
            MacTest.expect(state.pasteText("XY"), "overwrite paste")
            MacTest.expectEq(line(doc, 0), "aXYdef", "overwrite paste text")
            MacTest.expect(state.undo(), "overwrite paste undo")
            MacTest.expectEq(line(doc, 0), "abcdef", "overwrite paste undo text")
            MacTest.expect(!state.canUndo, "overwrite paste is one undo record")
        }

        withDoc("ab") { doc in
            let state = EditState(doc: doc)
            state.setOverwrite(true)
            state.click(row: 0, cell: 1)
            MacTest.expect(state.pasteText("WXYZ"), "overwrite paste past EOL")
            MacTest.expectEq(line(doc, 0), "aWXYZ",
                             "overwrite paste keeps the EOL")
        }

        withDoc("abcd\nefgh") { doc in
            let state = EditState(doc: doc)
            state.setOverwrite(true)
            state.click(row: 0, cell: 1)
            MacTest.expect(state.pasteText("XY\nZW", column: true),
                           "overwrite column paste")
            MacTest.expectEq(line(doc, 0), "aXYd", "overwrite column row 0")
            MacTest.expectEq(line(doc, 1), "eZWh", "overwrite column row 1")
        }
    }

    /* MARK: - Block selection */

    private static func testBlock() {
        withDoc("abcdef\nab\nabcdef") { doc in
            let state = EditState(doc: doc)
            state.click(row: 0, cell: 1)
            state.beginBlock(row: 0, cell: 1)
            state.extendBlock(row: 2, cell: 4)
            MacTest.expectEq(state.view.sel_mode, BRD_SEL_BLOCK,
                             "block mode")
            MacTest.expectEq(state.view.blk_r0, Int32(0), "block top")
            MacTest.expectEq(state.view.blk_c0, Int32(1), "block left")
            MacTest.expectEq(state.view.blk_r1, Int32(2), "block bottom")
            MacTest.expectEq(state.view.blk_c1, Int32(4), "block right")
            MacTest.expectEq(state.view.caret_row, Int32(2),
                             "block active row")
            MacTest.expectEq(state.view.caret_cell, Int32(4),
                             "block active cell")
            MacTest.expectEq(state.selectedText() ?? "", "bcd\nb\nbcd",
                             "block copy clips short rows")

            MacTest.expect(state.deleteSelection(), "block delete")
            MacTest.expectEq(line(doc, 0), "aef", "block delete row 0")
            MacTest.expectEq(line(doc, 1), "a", "block delete short row")
            MacTest.expectEq(line(doc, 2), "aef", "block delete row 2")
            MacTest.expect(!state.hasSelection, "block delete clears selection")
            MacTest.expectEq(state.view.caret_row, Int32(2),
                             "block delete caret stays on the active row")
            MacTest.expectEq(state.caretCell(), Int32(1),
                             "block delete caret lands on the left cell")
            MacTest.expect(state.undo(), "block delete undo")
            MacTest.expectEq(line(doc, 0), "abcdef", "undo restores row 0")
            MacTest.expectEq(line(doc, 1), "ab", "undo restores the short row")
            MacTest.expectEq(state.view.sel_mode, BRD_SEL_BLOCK,
                             "undo restores the block")
            MacTest.expectEq(state.view.blk_c0, Int32(1), "undo block left")
            MacTest.expectEq(state.view.blk_c1, Int32(4), "undo block right")
            MacTest.expect(!state.canUndo, "block delete is one undo record")

            state.beginBlock(row: 0, cell: 1)
            state.extendBlock(row: 2, cell: 4)
            MacTest.expect(state.insertText("X"), "block typing")
            MacTest.expectEq(line(doc, 0), "aXef", "block typing row 0")
            MacTest.expectEq(line(doc, 1), "aX", "block typing short row")
            MacTest.expectEq(line(doc, 2), "aXef", "block typing row 2")
            MacTest.expectEq(state.view.caret_row, Int32(2),
                             "block typing caret stays on the active row")
            MacTest.expectEq(state.caretCell(), Int32(2),
                             "block typing caret follows the payload")
            MacTest.expect(state.undo(), "block typing undo")
            MacTest.expectEq(line(doc, 0), "abcdef", "typing undo row 0")
            MacTest.expectEq(state.view.sel_mode, BRD_SEL_BLOCK,
                             "typing undo restores the block")

            state.beginBlock(row: 0, cell: 1)
            state.extendBlock(row: 2, cell: 4)
            MacTest.expect(state.insertText("XY"), "block chunk typing")
            MacTest.expectEq(line(doc, 0), "aXYef", "chunk row 0")
            MacTest.expectEq(line(doc, 1), "aXY", "chunk short row")
            MacTest.expectEq(line(doc, 2), "aXYef", "chunk row 2")
            MacTest.expectEq(state.view.caret_row, Int32(2),
                             "chunk caret active row")
            MacTest.expectEq(state.caretCell(), Int32(3),
                             "chunk caret after the payload")
            MacTest.expect(state.undo(), "block chunk undo")
            MacTest.expectEq(line(doc, 0), "abcdef", "chunk undo row 0")
            MacTest.expectEq(state.view.sel_mode, BRD_SEL_BLOCK,
                             "chunk undo restores the block")
        }

        withDoc("abcdef\nab") { doc in
            let state = EditState(doc: doc)
            state.setVspace(true)
            state.beginBlock(row: 0, cell: 1)
            state.extendBlock(row: 1, cell: 4)
            MacTest.expectEq(state.selectedText() ?? "", "bcd\nb  ",
                             "block copy pads with vspace")
        }

        withDoc("abcdef\nab") { doc in
            let state = EditState(doc: doc)
            state.beginBlock(row: 0, cell: 1)
            state.extendBlock(row: 1, cell: 4)
            MacTest.expect(state.pasteText("X"), "block paste")
            MacTest.expectEq(line(doc, 0), "aXef", "block paste row 0")
            MacTest.expectEq(line(doc, 1), "aX", "block paste short row")
            MacTest.expect(state.undo(), "block paste undo")
            MacTest.expectEq(line(doc, 0), "abcdef", "paste undo row 0")
            MacTest.expectEq(state.view.sel_mode, BRD_SEL_BLOCK,
                             "paste undo restores the block")
        }

        withDoc("a\tb") { doc in
            let state = EditState(doc: doc)
            state.beginBlock(row: 0, cell: 1)
            state.extendBlock(row: 0, cell: 4)
            MacTest.expectEq(state.selectedText() ?? "", "\t",
                             "block copy keeps a full tab")
        }

        withDoc("a你b") { doc in
            let state = EditState(doc: doc)
            state.beginBlock(row: 0, cell: 1)
            state.extendBlock(row: 0, cell: 3)
            MacTest.expectEq(state.selectedText() ?? "", "你",
                             "block copy keeps a full wide glyph")
            state.beginBlock(row: 0, cell: 1)
            state.extendBlock(row: 0, cell: 2)
            MacTest.expectEq(state.selectedText() ?? "", " ",
                             "block copy turns a partial wide glyph into a space")
            MacTest.expect(!state.deleteSelection(), "partial wide delete is a no-op")
            MacTest.expectEq(line(doc, 0), "a你b",
                             "partial wide delete keeps the glyph")
            state.beginBlock(row: 0, cell: 1)
            state.extendBlock(row: 0, cell: 2)
            MacTest.expect(!state.backspace(),
                           "partial wide backspace is a no-op")
            MacTest.expectEq(line(doc, 0), "a你b",
                             "partial wide backspace keeps the glyph")
            state.beginBlock(row: 0, cell: 1)
            state.extendBlock(row: 0, cell: 2)
            MacTest.expect(!state.deleteForward(),
                           "partial wide deleteForward is a no-op")
            MacTest.expectEq(line(doc, 0), "a你b",
                             "partial wide deleteForward keeps the glyph")
            state.beginBlock(row: 0, cell: 1)
            state.extendBlock(row: 0, cell: 3)
            MacTest.expect(state.deleteSelection(), "full wide delete")
            MacTest.expectEq(line(doc, 0), "ab", "full wide delete text")
            MacTest.expect(state.undo(), "full wide delete undo")
            MacTest.expectEq(line(doc, 0), "a你b", "full wide delete undo text")
        }

        withDoc("a\tb") { doc in
            let state = EditState(doc: doc)
            state.beginBlock(row: 0, cell: 1)
            state.extendBlock(row: 0, cell: 4)
            MacTest.expect(state.deleteSelection(), "block tab delete")
            MacTest.expectEq(line(doc, 0), "ab", "block tab delete text")
            MacTest.expect(state.undo(), "block tab delete undo")
            MacTest.expectEq(line(doc, 0), "a\tb", "block tab undo text")
            MacTest.expectEq(state.view.sel_mode, BRD_SEL_BLOCK,
                             "block tab undo restores the block")
        }

        withDoc("a\tb") { doc in
            let state = EditState(doc: doc)
            state.beginBlock(row: 0, cell: 1)
            state.extendBlock(row: 0, cell: 4)
            MacTest.expect(state.insertText("X"), "block tab typing")
            MacTest.expectEq(line(doc, 0), "aXb",
                             "block typing replaces the full tab")
        }

        withDoc("a\tb") { doc in
            let state = EditState(doc: doc)
            state.beginBlock(row: 0, cell: 2)
            state.extendBlock(row: 0, cell: 3)
            MacTest.expectEq(state.selectedText() ?? "", " ",
                             "partial tab copy is a space")
            MacTest.expect(state.deleteSelection(), "partial tab delete")
            MacTest.expectEq(line(doc, 0), "a  b",
                             "partial tab delete splits the tab")
        }

        withDoc("a\tb") { doc in
            let state = EditState(doc: doc)
            state.beginBlock(row: 0, cell: 2)
            state.extendBlock(row: 0, cell: 3)
            MacTest.expect(state.insertText("X"), "partial tab typing")
            MacTest.expectEq(line(doc, 0), "a X b",
                             "partial tab typing splits around the cell")
        }

        withDoc((0..<10).map(String.init).joined(separator: "\n")) { doc in
            let state = EditState(doc: doc)
            state.click(row: 0, cell: 1)
            MacTest.expect(state.blockPage(up: false, rows: 5),
                           "block page down")
            MacTest.expectEq(state.view.blk_r1, Int32(5),
                             "block page down active row")
            MacTest.expect(state.blockPage(up: true, rows: 3),
                           "block page up")
            MacTest.expectEq(state.view.blk_r0, Int32(0),
                             "block page up top row")
            MacTest.expectEq(state.view.blk_r1, Int32(2),
                             "block page up active row")
        }

        withDoc("abcdef\nab") { doc in
            let state = EditState(doc: doc)
            state.click(row: 0, cell: 0)
            MacTest.expect(state.blockMove(.right), "block move starts")
            MacTest.expectEq(state.view.blk_c0, Int32(0), "block move anchor")
            MacTest.expectEq(state.view.blk_c1, Int32(1), "block move corner")
            MacTest.expect(state.blockMove(.lineDown), "block move row")
            MacTest.expectEq(state.view.blk_r0, Int32(0), "block rows top")
            MacTest.expectEq(state.view.blk_r1, Int32(1), "block rows bottom")

            state.move(.right, extend: false, visibleRows: 10)
            MacTest.expect(!state.hasSelection, "plain move drops the block")
            MacTest.expectEq(state.view.sel_mode, BRD_SEL_NONE,
                             "plain move leaves stream mode")
        }

        withDoc("abc\ndef") { doc in
            let state = EditState(doc: doc)
            state.beginBlock(row: 0, cell: 0)
            state.extendBlock(row: 1, cell: 2)
            state.setWrap(true)
            MacTest.expect(!state.hasSelection, "wrap drops the block")
        }

        withDoc("abcd\nefgh") { doc in
            let state = EditState(doc: doc)
            state.setVspace(true)
            state.beginBlock(row: 0, cell: 1)
            state.extendBlock(row: 1, cell: 3)
            MacTest.expect(state.deleteSelection(), "block wrap undo fixture")
            state.setWrap(true)
            MacTest.expect(state.undo(), "block wrap undo")
            MacTest.expectEq(line(doc, 0), "abcd", "block wrap undo text")
            MacTest.expect(!state.hasSelection,
                           "block snapshot does not return under wrap")
        }

        withDoc("abcdef\ndef") { doc in
            let state = EditState(doc: doc)
            state.beginBlock(row: 1, cell: 1)
            state.extendBlock(row: 0, cell: 4)
            MacTest.expectEq(state.view.caret_cell, Int32(4),
                             "block active top-right cell")
            MacTest.expect(state.deleteSelection(), "block top-right delete")
            MacTest.expect(state.undo(), "block top-right undo")
            MacTest.expectEq(state.view.sel_mode, BRD_SEL_BLOCK,
                             "block top-right undo restores mode")
            MacTest.expect(state.blockMove(.left), "block top-right move")
            MacTest.expectEq(state.view.blk_c0, Int32(1),
                             "block top-right anchor left")
            MacTest.expectEq(state.view.blk_c1, Int32(3),
                             "block top-right active left")
            MacTest.expectEq(state.view.blk_r0, Int32(0),
                             "block top-right keeps the top row")
            MacTest.expectEq(state.view.blk_r1, Int32(1),
                             "block top-right keeps the bottom row")
        }

        withDoc("abc") { doc in
            let state = EditState(doc: doc)
            state.beginBlock(row: 0, cell: 0)
            state.extendBlock(row: 0, cell: 10)
            var vp = state.coreViewport(rows: 10, cells: 5)
            brd_edit_ensure_caret_visible(state.core, &vp)
            state.clampScroll(rows: 10, cells: 5)
            MacTest.expect(state.view.h_scroll > 0,
                           "block caret scrolls past max_cells")
        }

        let longText = String(repeating: "a", count: 10000)
        withDoc(longText) { doc in
            let state = EditState(doc: doc)
            state.beginBlock(row: 0, cell: 9000)
            state.extendBlock(row: 0, cell: 9005)
            MacTest.expectEq(state.selectedText() ?? "", "aaaaa",
                             "long-line block copy")
            MacTest.expect(state.deleteSelection(), "long-line block delete")
            MacTest.expectEq(brd_doc_line_len(doc, 0), UInt32(9995),
                             "long-line block delete length")
            MacTest.expect(state.undo(), "long-line block delete undo")
            MacTest.expectEq(brd_doc_line_len(doc, 0), UInt32(10000),
                             "long-line block undo length")
        }

        withDoc(longText) { doc in
            let state = EditState(doc: doc)
            state.setVspace(true)
            state.beginBlock(row: 0, cell: 9995)
            state.extendBlock(row: 0, cell: 10005)
            MacTest.expectEq(state.selectedText() ?? "",
                             "aaaaa     ",
                             "long-line block copy pads with vspace")
        }

        withDoc("abcd") { doc in
            let state = EditState(doc: doc)
            state.setVspace(true)
            state.beginBlock(row: 0, cell: 3)
            state.extendBlock(row: 0, cell: 4)
            state.setVspace(false)
            MacTest.expectEq(state.view.caret_cell, Int32(4),
                             "block keeps the cell when vspace goes off")
            MacTest.expectEq(state.view.sel_mode, BRD_SEL_BLOCK,
                             "vspace toggle keeps the block")
        }

        withDoc("  a\n  b") { doc in
            brd_doc_set_indent_mode(doc, BRD_INDENT_SPACES)
            let state = EditState(doc: doc)
            state.beginBlock(row: 0, cell: 0)
            state.extendBlock(row: 1, cell: 2)
            MacTest.expect(state.insertTab(), "block indent zone tab")
            MacTest.expectEq(line(doc, 0), "      a", "indent zone row 0")
            MacTest.expectEq(line(doc, 1), "      b", "indent zone row 1")
            MacTest.expectEq(state.view.blk_c0, Int32(4),
                             "indent zone shifts the block")
            MacTest.expectEq(state.view.blk_c1, Int32(6),
                             "indent zone shifts the right edge")

            MacTest.expect(state.insertTab(outdent: true),
                           "block indent zone outdent")
            MacTest.expectEq(line(doc, 0), "  a", "outdent zone row 0")
            MacTest.expectEq(state.view.blk_c0, Int32(0),
                             "outdent zone shifts the block back")
            MacTest.expect(state.undo(), "outdent zone undo")
            MacTest.expectEq(line(doc, 0), "      a", "outdent zone undo row")
            MacTest.expect(state.undo(), "indent zone undo")
            MacTest.expectEq(line(doc, 0), "  a", "indent zone undo row")
        }

        withDoc("  a\n  b") { doc in
            let state = EditState(doc: doc)
            state.beginBlock(row: 0, cell: 2)
            state.extendBlock(row: 1, cell: 4)
            MacTest.expect(state.insertTab(outdent: true),
                           "block outdent left")
            MacTest.expectEq(line(doc, 0), "a", "outdent left row 0")
            MacTest.expectEq(line(doc, 1), "b", "outdent left row 1")
            MacTest.expectEq(state.view.blk_c0, Int32(0),
                             "outdent left shifts the block")
            MacTest.expect(state.undo(), "outdent left undo")
            MacTest.expectEq(line(doc, 0), "  a", "outdent left undo row")
            MacTest.expectEq(state.view.blk_c0, Int32(2),
                             "outdent left undo block")
        }

        withDoc("abcdef\nabcdef") { doc in
            let state = EditState(doc: doc)
            state.beginBlock(row: 0, cell: 1)
            state.extendBlock(row: 1, cell: 4)
            MacTest.expect(state.pasteText("X\nY", column: false,
                                           forceFull: true),
                           "block plain paste forces full")
            MacTest.expectEq(doc.pointee.line_count, 4,
                             "plain full grows the rows")
            MacTest.expectEq(line(doc, 0), "aX", "plain full row 0")
            MacTest.expectEq(line(doc, 1), "Yef", "plain full row 1")
            MacTest.expectEq(line(doc, 2), "aX", "plain full row 2")
            MacTest.expectEq(line(doc, 3), "Yef", "plain full row 3")
        }

        withDoc("abcdef") { doc in
            let state = EditState(doc: doc)
            state.setVspace(true)
            state.beginBlock(row: 0, cell: 1)
            state.extendBlock(row: 0, cell: 4)
            MacTest.expect(state.deleteSelection(), "vspace block delete")
            MacTest.expectEq(line(doc, 0), "aef", "vspace block delete text")
            MacTest.expect(state.undo(), "vspace block delete undo")
            MacTest.expectEq(line(doc, 0), "abcdef", "vspace block undo text")
            MacTest.expectEq(state.view.sel_mode, BRD_SEL_BLOCK,
                             "vspace block undo restores the block")
            MacTest.expectEq(state.view.blk_c0, Int32(1), "vspace block left")
            MacTest.expectEq(state.view.blk_c1, Int32(4), "vspace block right")
            MacTest.expectEq(state.view.caret_cell, Int32(4),
                             "vspace block undo keeps the active cell")
        }
    }

    /* MARK: - Column clipboard */

    private static func testColumnClipboard() {
        withDoc("ab\ncd") { doc in
            let state = EditState(doc: doc)
            state.click(row: 0, cell: 1)
            MacTest.expect(state.pasteText("X\nY\nZ", column: true),
                           "column paste grows EOF")
            MacTest.expectEq(doc.pointee.line_count, 3, "column paste rows")
            MacTest.expectEq(line(doc, 0), "aXb", "column paste row 0")
            MacTest.expectEq(line(doc, 1), "cYd", "column paste row 1")
            MacTest.expectEq(line(doc, 2), " Z", "column paste grows EOF")
            MacTest.expectEq(state.view.caret_row, Int32(2),
                             "column paste caret row")
            MacTest.expectEq(state.view.caret_col, Int32(2),
                             "column paste caret col")
            MacTest.expect(state.undo(), "column paste undo")
            MacTest.expectEq(doc.pointee.line_count, 2, "column paste undo rows")
            MacTest.expectEq(line(doc, 0), "ab", "column paste undo row 0")
            MacTest.expect(!state.canUndo, "column paste is one undo record")
        }

        withDoc("ab\ncd") { doc in
            let state = EditState(doc: doc)
            state.click(row: 0, cell: 1)
            MacTest.expect(state.pasteText("X\nYY", column: true),
                           "column paste pads right")
            MacTest.expectEq(line(doc, 0), "aX b", "column paste right pad")
            MacTest.expectEq(line(doc, 1), "cYYd", "column paste wide row")
        }

        withDoc("ab\ncd") { doc in
            let state = EditState(doc: doc)
            state.click(row: 0, cell: 1)
            state.shiftClick(row: 0, cell: 2)
            MacTest.expect(state.pasteText("X\nY", column: true),
                           "column paste over selection")
            MacTest.expectEq(line(doc, 0), "aX", "selection deleted before column")
            MacTest.expectEq(line(doc, 1), "cYd", "column paste after selection")
            MacTest.expect(state.undo(), "selection column undo")
            MacTest.expectEq(line(doc, 0), "ab", "selection restored text")
            MacTest.expect(state.hasSelection, "selection restored")
        }

        withDoc("abcdef\nabcdef") { doc in
            let state = EditState(doc: doc)
            state.beginBlock(row: 0, cell: 1)
            state.extendBlock(row: 1, cell: 4)
            MacTest.expect(state.pasteText("X\nY", column: true),
                           "block paste N==M")
            MacTest.expectEq(line(doc, 0), "aXef", "block paste row 0")
            MacTest.expectEq(line(doc, 1), "aYef", "block paste row 1")
            MacTest.expect(state.undo(), "block paste undo")
            MacTest.expectEq(line(doc, 0), "abcdef", "block paste undo row 0")
            MacTest.expectEq(state.view.sel_mode, BRD_SEL_BLOCK,
                             "block paste undo restores the block")
        }

        withDoc("abcdef\nabcdef") { doc in
            let state = EditState(doc: doc)
            state.beginBlock(row: 0, cell: 1)
            state.extendBlock(row: 1, cell: 4)
            MacTest.expect(state.pasteText("Z", column: true),
                           "block paste N==1")
            MacTest.expectEq(line(doc, 0), "aZef", "block paste N==1 row 0")
            MacTest.expectEq(line(doc, 1), "aZef", "block paste N==1 row 1")
        }

        withDoc("abcdef\nabcdef") { doc in
            let a = EditState(doc: doc)
            let b = EditState(doc: doc)
            a.onDocNote = { note in b.applyForeignNote(note) }
            b.click(row: 1, cell: 6)
            a.beginBlock(row: 0, cell: 1)
            a.extendBlock(row: 1, cell: 4)
            MacTest.expect(a.pasteText("1\n2\n3", column: true),
                           "sibling full duplicate")
            MacTest.expectEq(b.view.caret_row, Int32(5),
                             "sibling full duplicate caret row")
            MacTest.expectEq(b.view.caret_col, Int32(3),
                             "sibling full duplicate caret col")
        }

        withDoc("abcdef\nabcdef") { doc in
            let state = EditState(doc: doc)
            state.beginBlock(row: 0, cell: 1)
            state.extendBlock(row: 1, cell: 4)
            MacTest.expect(state.pasteText("1\n2\n3", column: true),
                           "block paste full duplicate")
            MacTest.expectEq(doc.pointee.line_count, 6,
                             "full duplicate grows the rows")
            MacTest.expectEq(line(doc, 0), "a1", "duplicate row 0")
            MacTest.expectEq(line(doc, 1), "2", "duplicate row 1")
            MacTest.expectEq(line(doc, 2), "3ef", "duplicate row 2")
            MacTest.expectEq(line(doc, 3), "a1", "duplicate row 3")
            MacTest.expectEq(line(doc, 4), "2", "duplicate row 4")
            MacTest.expectEq(line(doc, 5), "3ef", "duplicate row 5")
            MacTest.expectEq(state.view.caret_row, Int32(5),
                             "duplicate caret row")
            MacTest.expectEq(state.view.caret_col, Int32(1),
                             "duplicate caret at the fragment end")
            MacTest.expect(state.undo(), "duplicate undo")
            MacTest.expectEq(doc.pointee.line_count, 2, "duplicate undo rows")
            MacTest.expectEq(line(doc, 0), "abcdef", "duplicate undo row 0")
            MacTest.expectEq(state.view.sel_mode, BRD_SEL_BLOCK,
                             "duplicate undo restores the block")
        }

        withDoc("abcdef\nabcdef") { doc in
            let state = EditState(doc: doc)
            state.beginBlock(row: 0, cell: 1)
            state.extendBlock(row: 1, cell: 4)
            MacTest.expect(state.pasteText("X\n", column: true),
                           "marker keeps the trailing empty row")
            MacTest.expectEq(line(doc, 0), "aXef", "marker trailing row 0")
            MacTest.expectEq(line(doc, 1), "aef", "marker trailing row 1")
        }

        withDoc("abcdef\nabcdef") { doc in
            let state = EditState(doc: doc)
            state.beginBlock(row: 0, cell: 1)
            state.extendBlock(row: 1, cell: 4)
            MacTest.expect(state.pasteText("X\n", column: false),
                           "plain block paste strips the trailing EOL")
            MacTest.expectEq(line(doc, 0), "aXef", "plain trailing row 0")
            MacTest.expectEq(line(doc, 1), "aXef", "plain trailing row 1")
        }

        withDoc("ab") { doc in
            let state = EditState(doc: doc)
            state.setVspace(true)
            state.click(row: 0, cell: 3)
            MacTest.expect(state.pasteText("X\nY", column: true),
                           "column paste at a virtual cell")
            MacTest.expectEq(doc.pointee.line_count, 2,
                             "virtual column paste grows rows")
            MacTest.expectEq(line(doc, 0), "ab X", "virtual column first row")
            MacTest.expectEq(line(doc, 1), "   Y", "virtual column second row")
        }

        withDoc("\tb\n\tc") { doc in
            let state = EditState(doc: doc)
            state.setVspace(true)
            state.click(row: 0, cell: 2)
            MacTest.expect(state.pasteText("X\nY", column: true),
                           "column paste splits a tab")
            MacTest.expectEq(line(doc, 0), "  X  b", "tab split row 0")
            MacTest.expectEq(line(doc, 1), "  Y  c", "tab split row 1")
        }

        withDoc("ab") { doc in
            let state = EditState(doc: doc)
            state.click(row: 0, cell: 0)
            MacTest.expect(!state.pasteText("", column: true),
                           "empty column clip is a no-op")
            MacTest.expectEq(line(doc, 0), "ab", "empty column clip text")
        }

        withDoc("ab\ncd") { doc in
            let a = EditState(doc: doc)
            let b = EditState(doc: doc)
            a.onDocNote = { note in b.applyForeignNote(note) }
            b.click(row: 1, cell: 2)
            a.click(row: 0, cell: 1)
            MacTest.expect(a.pasteText("X\nY", column: true),
                           "sibling column paste")
            MacTest.expectEq(b.view.caret_row, Int32(1),
                             "sibling column caret row")
            MacTest.expectEq(b.view.caret_col, Int32(3),
                             "sibling column caret col")
        }

        withDoc("ab\ncd") { doc in
            let state = wrapState(doc)
            state.click(row: 0, cell: 1)
            MacTest.expect(state.pasteText("X\nY", column: true),
                           "column paste under wrap")
            MacTest.expectEq(line(doc, 0), "aXb", "wrap column row 0")
            MacTest.expectEq(line(doc, 1), "cYd", "wrap column row 1")
        }
    }

    /* MARK: - Zero-width axis */

    private static func testAxis() {
        withDoc("abc\ndef\nghi") { doc in
            let state = EditState(doc: doc)
            state.click(row: 0, cell: 1)
            MacTest.expect(state.blockMove(.lineDown), "axis starts")
            MacTest.expect(state.blockMove(.lineDown), "axis grows")
            MacTest.expect(state.isBlockAxis, "axis detected")
            MacTest.expectEq(state.view.blk_r0, Int32(0), "axis top")
            MacTest.expectEq(state.view.blk_r1, Int32(2), "axis bottom")
            MacTest.expectEq(state.view.blk_c0, Int32(1), "axis cell")
            MacTest.expect(!state.canCopy, "zero-width axis is not copyable")
            MacTest.expect(!state.pasteText(""),
                           "empty paste on a zero-width axis is a no-op")
            MacTest.expect(state.isBlockAxis,
                           "empty paste keeps the axis")
        }

        withDoc("abc\ndef\nghi") { doc in
            let state = EditState(doc: doc)
            state.beginBlock(row: 0, cell: 1)
            state.extendBlock(row: 2, cell: 1)
            MacTest.expect(state.insertText("X"), "axis typing")
            MacTest.expectEq(line(doc, 0), "aXbc", "axis typing row 0")
            MacTest.expectEq(line(doc, 1), "dXef", "axis typing row 1")
            MacTest.expectEq(line(doc, 2), "gXhi", "axis typing row 2")
            MacTest.expectEq(state.view.blk_c0, Int32(2), "axis cell advances")
            MacTest.expectEq(state.view.blk_c1, Int32(2), "axis stays zero width")
            MacTest.expect(state.undo(), "axis typing undo")
            MacTest.expectEq(line(doc, 0), "abc", "axis typing undo row 0")
            MacTest.expectEq(state.view.blk_c0, Int32(1),
                             "axis undo restores the cell")
            MacTest.expect(state.isBlockAxis, "axis undo restores the axis")
        }

        withDoc("abc\ndef\nghi") { doc in
            let state = EditState(doc: doc)
            state.click(row: 2, cell: 1)
            state.blockMove(.lineUp)
            state.blockMove(.lineUp)
            MacTest.expect(state.insertText("X"), "axis anchor typing")
            MacTest.expect(state.blockMove(.lineDown),
                           "axis anchor moves back")
            MacTest.expectEq(state.view.blk_r0, Int32(1),
                             "axis keeps the original anchor row top")
            MacTest.expectEq(state.view.blk_r1, Int32(2),
                             "axis keeps the original anchor row bottom")
        }

        withDoc("abc\nd") { doc in
            let state = EditState(doc: doc)
            state.setVspace(true)
            state.beginBlock(row: 0, cell: 2)
            state.extendBlock(row: 1, cell: 2)
            MacTest.expect(state.insertText("X"), "axis typing past EOL")
            MacTest.expectEq(line(doc, 0), "abXc", "axis long row")
            MacTest.expectEq(line(doc, 1), "d X", "axis pads the short row")
            MacTest.expectEq(state.view.blk_c0, Int32(3), "axis padded cell")
        }

        withDoc("abc\ndef") { doc in
            let state = EditState(doc: doc)
            state.beginBlock(row: 0, cell: 1)
            state.extendBlock(row: 1, cell: 1)
            MacTest.expect(state.insertNewline(), "axis enter")
            MacTest.expectEq(doc.pointee.line_count, 4, "axis enter rows")
            MacTest.expectEq(line(doc, 0), "a", "axis enter row 0")
            MacTest.expectEq(line(doc, 1), "bc", "axis enter row 1")
            MacTest.expectEq(line(doc, 2), "d", "axis enter row 2")
            MacTest.expectEq(line(doc, 3), "ef", "axis enter row 3")
            MacTest.expect(!state.hasSelection, "axis enter collapses")
            MacTest.expectEq(state.view.caret_row, Int32(3),
                             "axis enter caret row")
            MacTest.expectEq(state.view.caret_col, Int32(0),
                             "axis enter caret col")
            MacTest.expect(state.undo(), "axis enter undo")
            MacTest.expectEq(doc.pointee.line_count, 2, "axis enter undo rows")
            MacTest.expectEq(line(doc, 0), "abc", "axis enter undo row 0")
            MacTest.expect(state.isBlockAxis, "axis enter undo restores the axis")
        }

        withDoc("abc\ndef") { doc in
            let state = EditState(doc: doc)
            state.beginBlock(row: 0, cell: 1)
            state.extendBlock(row: 1, cell: 3)
            MacTest.expect(state.blockEnd(), "rectangle End")
            MacTest.expectEq(state.view.blk_c0, Int32(3),
                             "rectangle End cell")
            MacTest.expectEq(state.view.blk_c1, Int32(3),
                             "rectangle End width")
            MacTest.expect(state.isBlockAxis,
                           "rectangle End becomes an axis")
            MacTest.expect(state.blockHome(), "rectangle Home")
            MacTest.expectEq(state.view.blk_c0, Int32(0),
                             "rectangle Home cell")
            MacTest.expect(state.isBlockAxis,
                           "rectangle Home stays an axis")
        }

        withDoc("    abc\n    def") { doc in
            let state = EditState(doc: doc)
            state.beginBlock(row: 0, cell: 6)
            state.extendBlock(row: 1, cell: 7)
            MacTest.expect(state.blockHome(), "indented Home")
            MacTest.expectEq(state.view.blk_c0, Int32(4),
                             "Home lands on the first non-space cell")
            MacTest.expectEq(state.view.caret_cell, Int32(4),
                             "Home caret cell")
            MacTest.expect(state.blockHome(), "indented Home again")
            MacTest.expectEq(state.view.blk_c0, Int32(0),
                             "the second Home goes to the line start")
        }

        withDoc("abc\nde\nfghi") { doc in
            let state = EditState(doc: doc)
            state.beginBlock(row: 0, cell: 1)
            state.extendBlock(row: 2, cell: 1)
            MacTest.expect(state.blockEnd(), "axis End")
            MacTest.expectEq(state.view.blk_c0, Int32(4), "axis End cell")
            MacTest.expectEq(state.view.blk_c1, Int32(4), "axis End width")
            MacTest.expectEq(state.view.caret_cell, Int32(4),
                             "axis End caret")
        }

        withDoc("abc\ndef") { doc in
            let state = EditState(doc: doc)
            state.beginBlock(row: 0, cell: 1)
            state.extendBlock(row: 1, cell: 1)
            MacTest.expectEq(state.view.blk_c0, Int32(1),
                             "axis paste start cell")
            MacTest.expect(state.pasteText("X\nY", column: true),
                           "axis paste N==M")
            MacTest.expectEq(line(doc, 0), "aXbc", "axis paste row 0")
            MacTest.expectEq(line(doc, 1), "dYef", "axis paste row 1")
            MacTest.expectEq(state.view.blk_c0, Int32(2),
                             "axis paste keeps the axis")
            MacTest.expect(state.isBlockAxis, "axis paste stays zero width")
            MacTest.expect(state.undo(), "axis paste undo")
            MacTest.expectEq(line(doc, 0), "abc", "axis paste undo row 0")
            MacTest.expect(state.isBlockAxis, "axis paste undo restores the axis")

            MacTest.expect(state.pasteText("Z", column: true),
                           "axis paste N==1")
            MacTest.expectEq(line(doc, 0), "aZbc", "axis paste N==1 row 0")
            MacTest.expectEq(line(doc, 1), "dZef", "axis paste N==1 row 1")
            MacTest.expect(state.isBlockAxis,
                           "axis paste N==1 keeps the axis")
        }

        withDoc("abc\ndef") { doc in
            let state = EditState(doc: doc)
            state.beginBlock(row: 0, cell: 1)
            state.extendBlock(row: 1, cell: 1)
            MacTest.expect(state.pasteText("X\nYY", column: true),
                           "axis paste ragged widths")
            MacTest.expectEq(line(doc, 0), "aXbc", "ragged axis row 0")
            MacTest.expectEq(line(doc, 1), "dYYef", "ragged axis row 1")
            MacTest.expect(!state.hasSelection,
                           "ragged axis widths collapse the axis")
        }

        withDoc("abc\ndef") { doc in
            let state = EditState(doc: doc)
            state.beginBlock(row: 0, cell: 1)
            state.extendBlock(row: 1, cell: 1)
            MacTest.expect(state.pasteText("1\n2\n3", column: true),
                           "axis full duplicate")
            MacTest.expectEq(doc.pointee.line_count, 6,
                             "axis duplicate rows")
            MacTest.expectEq(line(doc, 0), "a1", "axis duplicate row 0")
            MacTest.expectEq(line(doc, 1), "2", "axis duplicate row 1")
            MacTest.expectEq(line(doc, 2), "3bc", "axis duplicate row 2")
            MacTest.expectEq(line(doc, 3), "d1", "axis duplicate row 3")
            MacTest.expectEq(line(doc, 4), "2", "axis duplicate row 4")
            MacTest.expectEq(line(doc, 5), "3ef", "axis duplicate row 5")
            MacTest.expectEq(state.view.caret_row, Int32(5),
                             "axis duplicate caret row")
            MacTest.expect(!state.hasSelection, "axis duplicate collapses")
            MacTest.expect(state.undo(), "axis duplicate undo")
            MacTest.expectEq(doc.pointee.line_count, 2,
                             "axis duplicate undo rows")
            MacTest.expect(state.isBlockAxis, "axis duplicate undo restores the axis")
        }

        withDoc("abc\ndef") { doc in
            let state = EditState(doc: doc)
            state.beginBlock(row: 0, cell: 1)
            state.extendBlock(row: 1, cell: 1)
            MacTest.expect(state.insertTab(), "axis tab")
            MacTest.expectEq(line(doc, 0), "a\tbc", "axis tab row 0")
            MacTest.expectEq(line(doc, 1), "d\tef", "axis tab row 1")
            MacTest.expectEq(state.view.blk_c0, Int32(4), "axis tab cell")
            MacTest.expect(state.isBlockAxis, "axis tab keeps the axis")
        }

        withDoc("abcd\nefgh\nijkl") { doc in
            let state = EditState(doc: doc)
            state.beginBlock(row: 0, cell: 2)
            state.extendBlock(row: 2, cell: 2)
            MacTest.expect(state.backspace(), "axis backspace")
            MacTest.expectEq(line(doc, 0), "acd", "axis backspace row 0")
            MacTest.expectEq(line(doc, 1), "egh", "axis backspace row 1")
            MacTest.expectEq(line(doc, 2), "ikl", "axis backspace row 2")
            MacTest.expectEq(state.view.blk_c0, Int32(1),
                             "axis backspace moves the cell")
            MacTest.expect(state.isBlockAxis, "axis backspace keeps the axis")
            MacTest.expect(state.undo(), "axis backspace undo")
            MacTest.expectEq(line(doc, 0), "abcd", "axis backspace undo row 0")
            MacTest.expectEq(state.view.blk_c0, Int32(2),
                             "axis backspace undo cell")
        }

        withDoc("abcd\nefgh") { doc in
            let state = EditState(doc: doc)
            state.beginBlock(row: 0, cell: 1)
            state.extendBlock(row: 1, cell: 1)
            MacTest.expect(state.deleteForward(), "axis delete")
            MacTest.expectEq(line(doc, 0), "acd", "axis delete row 0")
            MacTest.expectEq(line(doc, 1), "egh", "axis delete row 1")
            MacTest.expectEq(state.view.blk_c0, Int32(1),
                             "axis delete keeps the cell")
            MacTest.expect(state.isBlockAxis, "axis delete keeps the axis")
            MacTest.expect(state.undo(), "axis delete undo")
            MacTest.expectEq(line(doc, 0), "abcd", "axis delete undo row 0")
            MacTest.expectEq(state.view.blk_c0, Int32(1),
                             "axis delete undo cell")
        }

        withDoc("abc\ndef\nghi") { doc in
            let state = EditState(doc: doc)
            state.beginBlock(row: 0, cell: 0)
            state.extendBlock(row: 2, cell: 0)
            MacTest.expect(state.backspace(), "axis backspace join")
            MacTest.expectEq(doc.pointee.line_count, 1,
                             "axis backspace joins every row")
            MacTest.expectEq(line(doc, 0), "abcdefghi",
                             "axis backspace joined text")
            MacTest.expect(!state.hasSelection,
                           "axis backspace join collapses the axis")
            MacTest.expectEq(state.view.caret_row, Int32(0),
                             "axis backspace join caret row")
            MacTest.expectEq(state.view.caret_col, Int32(6),
                             "axis backspace join caret col")
            MacTest.expect(state.undo(), "axis backspace join undo")
            MacTest.expectEq(doc.pointee.line_count, 3,
                             "axis backspace join undo rows")
            MacTest.expectEq(line(doc, 0), "abc", "axis join undo row 0")
            MacTest.expect(state.isBlockAxis,
                           "axis backspace join undo restores the axis")
        }

        withDoc("abc\ndef\nghi") { doc in
            let state = EditState(doc: doc)
            state.beginBlock(row: 0, cell: 3)
            state.extendBlock(row: 2, cell: 3)
            MacTest.expect(state.deleteForward(), "axis delete join")
            MacTest.expectEq(doc.pointee.line_count, 1,
                             "axis delete joins every row")
            MacTest.expectEq(line(doc, 0), "abcdefghi",
                             "axis delete joined text")
            MacTest.expect(!state.hasSelection,
                           "axis delete join collapses the axis")
            MacTest.expectEq(state.view.caret_row, Int32(0),
                             "axis delete join caret row")
            MacTest.expectEq(state.view.caret_col, Int32(9),
                             "axis delete join caret col")
            MacTest.expect(state.undo(), "axis delete join undo")
            MacTest.expectEq(doc.pointee.line_count, 3,
                             "axis delete join undo rows")
            MacTest.expectEq(line(doc, 0), "abc", "axis delete undo row 0")
            MacTest.expect(state.isBlockAxis,
                           "axis delete join undo restores the axis")
        }

        withDoc("abcd\nef\nghij") { doc in
            let state = EditState(doc: doc)
            state.beginBlock(row: 0, cell: 3)
            state.extendBlock(row: 2, cell: 3)
            MacTest.expect(state.deleteForward(), "axis delete mixed rows")
            MacTest.expectEq(doc.pointee.line_count, 2,
                             "axis delete mixed keeps two rows")
            MacTest.expectEq(line(doc, 0), "abc",
                             "axis delete mixed short rows")
            MacTest.expectEq(line(doc, 1), "efghi",
                             "axis delete mixed long rows")
            MacTest.expect(!state.hasSelection,
                           "axis delete mixed collapses the axis")
        }
    }

    /* Overwrite paste consumes DOCUMENT clusters, not payload bytes: a
     * narrow clip must not split a wide cluster. */
    private static func testOverwritePasteClusters() {
        withDoc("日🚀x") { doc in
            let state = EditState(doc: doc)
            state.setOverwrite(true)
            state.setCaret(row: 0, col: 0, updateGoal: true)
            MacTest.expect(state.pasteText("a"), "overwrite paste one char")
            MacTest.expectEq(line(doc, 0), "a🚀x",
                             "one clip char replaces one wide cluster")
            let bytes = brd_doc_line_bytes(doc, 0)
            var audit = BrdTextAudit()
            MacTest.expect(bytes.ptr != nil
                           && brd_sesc_audit(bytes.ptr!, Int(bytes.len),
                                             &audit),
                           "overwrite paste keeps valid text")

            state.setCaret(row: 0, col: 1, updateGoal: true)
            MacTest.expect(state.pasteText("bc"),
                           "overwrite paste two chars")
            MacTest.expectEq(line(doc, 0), "abc",
                             "two clip chars replace two clusters")
        }

        /* Column paste with overwrite: each clip cell replaces one
         * document cluster, including wide ones. */
        withDoc("日🚀x") { doc in
            let state = EditState(doc: doc)
            state.setOverwrite(true)
            state.setCaret(row: 0, col: 0, updateGoal: true)
            MacTest.expect(state.pasteText("a\nb\nc", column: true),
                           "column overwrite paste")
            MacTest.expectEq(line(doc, 0), "a🚀x",
                             "column paste replaces one wide cluster")
            MacTest.expectEq(line(doc, 1), "b", "column paste row 1")
            MacTest.expectEq(line(doc, 2), "c", "column paste row 2")
            for row in 0..<3 {
                let bytes = brd_doc_line_bytes(doc, Int32(row))
                var audit = BrdTextAudit()
                MacTest.expect(bytes.ptr != nil
                               && brd_sesc_audit(bytes.ptr!,
                                                 Int(bytes.len), &audit),
                               "column overwrite row \(row) stays valid")
            }
        }
    }

    /* The core mapping drops a BLOCK on a foreign edit (stale cell ranges
     * cannot be mapped); clampToDocument must not resurrect it as a stream
     * selection. */
    private static func testSiblingBlockMapping() {
        withDoc("abcdef") { doc in
            let first = EditState(doc: doc)
            let second = EditState(doc: doc)
            first.onDocNote = { [weak second] note in
                second?.applyForeignNote(note)
            }
            second.beginBlock(row: 0, cell: 1)
            second.extendBlock(row: 0, cell: 3)
            MacTest.expectEq(second.view.sel_mode, BRD_SEL_BLOCK,
                             "sibling block fixture")
            first.setCaret(row: 0, col: 0, updateGoal: true)
            MacTest.expect(first.insertText("XY"), "sibling edit")
            MacTest.expectEq(line(doc, 0), "XYabcdef", "sibling text")
            MacTest.expect(!second.view.has_selection,
                           "foreign edit clears the stale BLOCK")
            MacTest.expectEq(second.view.sel_mode, BRD_SEL_NONE,
                             "no stream selection replaces the BLOCK")
            MacTest.expect(second.view.caret_col >= 0,
                           "sibling caret stays valid")
        }
    }

    /* MARK: - IME composition */

    private static func testComposition() {
        withDoc("abc") { doc in
            let state = EditState(doc: doc)
            state.setCaret(row: 0, col: 1, updateGoal: true)
            MacTest.expect(state.setMarkedText("に"), "composition starts")
            MacTest.expect(state.hasMarkedText, "marked text active")
            MacTest.expectEq(line(doc, 0), "aにbc", "marked text inserted")
            guard let marked = state.markedText else {
                MacTest.expect(false, "marked range present")
                return
            }
            MacTest.expectEq(marked.row0, Int32(0), "marked start row")
            MacTest.expectEq(marked.col0, Int32(1), "marked start col")
            MacTest.expectEq(marked.col1, Int32(4), "marked end col in bytes")

            MacTest.expect(state.setMarkedText("にほ"), "composition updates")
            MacTest.expectEq(line(doc, 0), "aにほbc", "marked text replaced")
            MacTest.expect(state.commitMarkedText("日本"), "composition commits")
            MacTest.expectEq(line(doc, 0), "a日本bc", "committed text")
            MacTest.expect(!state.hasMarkedText, "marking cleared on commit")
            MacTest.expectEq(state.view.caret_col, Int32(7), "caret after commit")
            MacTest.expect(state.undo(), "composition undo")
            MacTest.expectEq(line(doc, 0), "abc",
                             "one undo removes the whole composition")
            MacTest.expectEq(state.view.caret_col, Int32(1),
                             "undo restores the pre-composition caret")
        }

        withDoc("xyz") { doc in
            let state = EditState(doc: doc)
            state.setCaret(row: 0, col: 0, updateGoal: true)
            MacTest.expect(state.setMarkedText("ab"), "same-text composition")
            MacTest.expect(!state.commitMarkedText("ab"),
                           "same text is not rewritten")
            MacTest.expectEq(line(doc, 0), "abxyz", "same-text commit")
            MacTest.expect(state.undo(), "same-text undo")
            MacTest.expectEq(line(doc, 0), "xyz",
                             "same-text composition is one record")
        }
    }

    /* Platform edits (composition, replace) realign the wrap layout
     * through the core note instead of the removed Swift port. */
    private static func testCompositionWrap() {
        let text = String(repeating: "a", count: 24) + "\n"
                 + String(repeating: "b", count: 24)
        withDoc(text) { doc in
            let state = wrapState(doc, rows: 4, cells: 16)
            while state.wrapScanPending { _ = state.wrapScanStep(budget: 0.05) }
            let before = state.totalRows
            state.setCaret(row: 0, col: 0, updateGoal: true)
            MacTest.expect(state.setMarkedText(
                            String(repeating: "x", count: 24)),
                           "wrap composition starts")
            while state.wrapScanPending { _ = state.wrapScanStep(budget: 0.05) }
            MacTest.expect(state.totalRows > before,
                           "wrap layout follows the composition")
            MacTest.expect(state.commitMarkedText(""),
                           "wrap composition cancels")
            while state.wrapScanPending { _ = state.wrapScanStep(budget: 0.05) }
            MacTest.expectEq(state.totalRows, before,
                             "wrap layout restored after the cancel")
        }

        withDoc(String(repeating: "c", count: 20)) { doc in
            let state = wrapState(doc, rows: 4, cells: 16)
            while state.wrapScanPending { _ = state.wrapScanStep(budget: 0.05) }
            let before = state.totalRows
            let replacement = Array(String(repeating: "d", count: 40).utf8)
            MacTest.expect(state.replaceSpan(row: 0, col: 0, oldLen: 10,
                                             newBytes: replacement),
                           "wrap replace applies")
            while state.wrapScanPending { _ = state.wrapScanStep(budget: 0.05) }
            MacTest.expect(state.totalRows > before,
                           "wrap layout follows the replace")
            MacTest.expect(state.undo(), "wrap replace undo")
            while state.wrapScanPending { _ = state.wrapScanStep(budget: 0.05) }
            MacTest.expectEq(state.totalRows, before,
                             "wrap layout restored after the replace undo")
        }
    }

    private static func testCompositionEdges() {
        withDoc("abc") { doc in
            let state = EditState(doc: doc)
            state.setCaret(row: 0, col: 1, updateGoal: true)
            MacTest.expect(state.setMarkedText("zz"), "cancel setup")
            MacTest.expect(state.setMarkedText(""), "empty marked text cancels")
            MacTest.expect(!state.hasMarkedText, "cancel clears the marking")
            MacTest.expectEq(line(doc, 0), "abc", "cancel restores the text")
            MacTest.expectEq(state.view.caret_col, Int32(1),
                             "cancel restores the caret")
        }

        withDoc("hello") { doc in
            let state = EditState(doc: doc)
            MacTest.expect(state.selectAll(), "composition selection setup")
            MacTest.expect(state.setMarkedText("に"),
                           "composition over a selection")
            MacTest.expectEq(line(doc, 0), "に",
                             "selection replaced by marked text")
            MacTest.expect(state.commitMarkedText("本"), "commit over selection")
            MacTest.expectEq(line(doc, 0), "本",
                             "selection replaced by the commit")
            MacTest.expect(state.undo(), "selection composition undo")
            MacTest.expectEq(line(doc, 0), "hello",
                             "undo restores the selected text")
            MacTest.expect(state.hasSelection, "undo restores the selection")
        }

        withDoc("abcd\nefgh") { doc in
            let state = EditState(doc: doc)
            state.beginBlock(row: 0, cell: 1)
            state.extendBlock(row: 1, cell: 2)
            MacTest.expect(state.setMarkedText("Q"),
                           "composition drops the block")
            MacTest.expect(state.view.sel_mode != BRD_SEL_BLOCK,
                           "block mode dropped at composition start")
            MacTest.expect(state.commitMarkedText(""),
                           "empty commit cancels the block composition")
            MacTest.expectEq(line(doc, 0), "abcd",
                             "block composition cancelled on row 0")
            MacTest.expectEq(line(doc, 1), "efgh",
                             "block composition cancelled on row 1")
        }

        withDoc("ab\ncd") { doc in
            let state = EditState(doc: doc)
            state.setCaret(row: 0, col: 1, updateGoal: true)
            MacTest.expect(state.setMarkedText("x\ny"), "multiline composition")
            MacTest.expectEq(doc.pointee.line_count, 3,
                             "marked newline splits the line")
            MacTest.expectEq(line(doc, 0), "ax", "multiline marked head")
            MacTest.expectEq(line(doc, 1), "yb", "multiline marked tail")
            state.unmarkText()
            MacTest.expect(!state.hasMarkedText, "unmark clears the marking")
            MacTest.expectEq(line(doc, 1), "yb", "unmark keeps the text")
            MacTest.expect(state.undo(), "multiline composition undo")
            MacTest.expectEq(doc.pointee.line_count, 2,
                             "undo restores the line count")
            MacTest.expectEq(line(doc, 0), "ab", "undo restores row 0")
            MacTest.expectEq(line(doc, 1), "cd", "undo restores row 1")
        }

        withDoc("ab") { doc in
            let state = EditState(doc: doc)
            state.setVspace(true)
            state.setCaretCell(row: 0, cell: 5, byteCol: 2,
                               updateGoal: true)
            MacTest.expect(state.caretIsVirtual, "virtual caret fixture")
            MacTest.expect(state.setMarkedText("x"),
                           "composition at a virtual caret")
            MacTest.expectEq(line(doc, 0), "ab   x",
                             "marking covers the materialized padding")
            MacTest.expect(state.setMarkedText(""), "cancel virtual composition")
            MacTest.expectEq(line(doc, 0), "ab",
                             "cancel removes the padding too")
        }

        withDoc("abc") { doc in
            let state = EditState(doc: doc)
            state.setCaret(row: 0, col: 1, updateGoal: true)
            MacTest.expect(state.setMarkedText("q"), "esc composition setup")
            MacTest.expect(state.cancelMarkedText(), "cancelMarkedText removes it")
            MacTest.expectEq(line(doc, 0), "abc", "cancelMarkedText restores text")
            MacTest.expect(!state.clearSelection(), "nothing selected after cancel")
        }
    }

    /* Canceling a composition reverts the whole group: no net-zero undo
     * entry, and text replaced by the marking (a stream selection) comes
     * back with its selection. */
    private static func testCompositionCancel() {
        withDoc("abc") { doc in
            let state = EditState(doc: doc)
            MacTest.expect(state.selectAll(), "cancel fixture selection")
            MacTest.expect(state.setMarkedText("か"),
                           "composition over a selection")
            MacTest.expectEq(line(doc, 0), "か",
                             "marked text replaces the selection")
            MacTest.expect(state.cancelMarkedText(), "cancel the composition")
            MacTest.expectEq(line(doc, 0), "abc",
                             "cancel restores the selected text")
            MacTest.expect(state.view.has_selection,
                           "cancel restores the selection")
            MacTest.expect(!state.canUndo, "cancel leaves no undo entry")
            MacTest.expect(!state.canRedo, "cancel leaves no redo entry")
        }

        withDoc("x") { doc in
            let state = EditState(doc: doc)
            state.setCaret(row: 0, col: 1, updateGoal: true)
            MacTest.expect(state.insertText("a"), "prior edit")
            state.sealUndo()
            MacTest.expect(state.setMarkedText("b"),
                           "composition after the prior edit")
            MacTest.expect(state.cancelMarkedText(), "cancel keeps the prior edit")
            MacTest.expectEq(line(doc, 0), "xa",
                             "cancel restores the pre-composition text")
            MacTest.expect(state.canUndo, "prior edit remains undoable")
            MacTest.expect(!state.canRedo, "canceled composition is not redoable")
            MacTest.expect(state.undo(), "undo the prior edit")
            MacTest.expectEq(line(doc, 0), "x", "undo removes only the prior edit")
            MacTest.expect(!state.canUndo, "no net-zero step hides below")
        }
    }

    /* replacementRange outside a composition (autocorrect/dictation):
     * one undo group for the delete and the insert. */
    private static func testReplacementRange() {
        withDoc("hello world") { doc in
            let state = EditState(doc: doc)
            MacTest.expect(state.replaceText(byteRange: NSRange(location: 6,
                                                                length: 5),
                                             with: "there"),
                           "replacement range applies")
            MacTest.expectEq(line(doc, 0), "hello there", "replacement text")
            MacTest.expectEq(state.view.caret_col, Int32(11),
                             "caret after the replacement")
            MacTest.expect(state.undo(), "replacement undo")
            MacTest.expectEq(line(doc, 0), "hello world",
                             "undo restores the replaced range")
            MacTest.expect(state.redo(), "replacement redo")
            MacTest.expectEq(line(doc, 0), "hello there",
                             "redo reapplies the replacement")
        }

        withDoc("hello world") { doc in
            let state = EditState(doc: doc)
            MacTest.expect(state.replaceText(
                byteRange: NSRange(location: 1, length: Int.max), with: "X"),
                "overflow length replacement")
            MacTest.expectEq(line(doc, 0), "hX", "overflow length clamps")
        }

        withDoc("hello world") { doc in
            let state = EditState(doc: doc)
            MacTest.expect(state.replaceText(
                byteRange: NSRange(location: Int.max - 1, length: Int.max),
                with: "!"), "overflow location replacement")
            MacTest.expectEq(line(doc, 0), "hello world!",
                             "overflow location clamps to the end")
        }

        withDoc("hello world") { doc in
            let state = EditState(doc: doc)
            let r1 = state.substring(byteRange: NSRange(location: 1,
                                                        length: Int.max))
            MacTest.expectEq(r1?.text, "ello world", "substring length clamps")
            let r2 = state.substring(byteRange: NSRange(location: Int.max - 1,
                                                        length: 2))
            MacTest.expectEq(r2?.text, "", "substring location clamps")
        }

        withDoc("aa\nbb\ncc") { doc in
            let state = EditState(doc: doc)
            MacTest.expect(state.replaceText(byteRange: NSRange(location: 1,
                                                                length: 4),
                                             with: "X"),
                           "multiline replacement applies")
            MacTest.expectEq(line(doc, 0), "aX", "multiline replacement row 0")
            MacTest.expectEq(line(doc, 1), "cc", "multiline replacement row 1")
            MacTest.expect(state.undo(), "multiline replacement undo")
            MacTest.expectEq(line(doc, 0), "aa", "undo restores row 0")
            MacTest.expectEq(line(doc, 1), "bb", "undo restores row 1")
            MacTest.expectEq(line(doc, 2), "cc", "undo restores row 2")
        }

        withDoc("one two") { doc in
            let state = EditState(doc: doc)
            MacTest.expect(state.replaceText(byteRange: NSRange(location: 4,
                                                                length: 3),
                                             with: "a\nb"),
                           "replacement with a newline applies")
            MacTest.expectEq(line(doc, 0), "one a", "replacement line 0")
            MacTest.expectEq(line(doc, 1), "b", "replacement line 1")
            MacTest.expect(state.undo(), "newline replacement undo")
            MacTest.expectEq(doc.pointee.line_count, 1,
                             "undo merges the replacement lines")
            MacTest.expectEq(line(doc, 0), "one two",
                             "undo restores the single line")
        }
    }

    /* MARK: - Input-client byte coordinates */

    /* The input method may ask the composition to replace a byte range;
     * the replacement joins the composition group, so cancel restores it
     * and commit leaves one history entry. */
    private static func testMarkedReplacement() {
        withDoc("hello world") { doc in
            let state = EditState(doc: doc)
            MacTest.expect(state.setMarkedText(
                "abc", replacing: NSRange(location: 0, length: 5)),
                "marked replacement starts")
            MacTest.expectEq(line(doc, 0), "abc world",
                             "marked replacement text")
            MacTest.expectEq(state.markedText?.row0 ?? -1, Int32(0),
                             "marked replacement row")
            MacTest.expectEq(state.markedText?.col0 ?? -1, Int32(0),
                             "marked replacement column")
            MacTest.expect(state.cancelMarkedText(),
                           "marked replacement cancel")
            MacTest.expectEq(line(doc, 0), "hello world",
                             "cancel restores the replaced text")
            MacTest.expect(!state.canUndo, "cancel leaves no history")
        }

        withDoc("hello world") { doc in
            let state = EditState(doc: doc)
            MacTest.expect(state.setMarkedText(
                "abc", replacing: NSRange(location: 6, length: 5)),
                "marked tail replacement")
            MacTest.expectEq(line(doc, 0), "hello abc",
                             "tail replacement text")
            _ = state.commitMarkedText("abc")
            MacTest.expectEq(line(doc, 0), "hello abc",
                             "commit keeps the text")
            MacTest.expect(state.canUndo, "commit records the replacement")
            MacTest.expect(state.undo(), "commit undo")
            MacTest.expectEq(line(doc, 0), "hello world",
                             "undo restores the tail")
            MacTest.expect(!state.canUndo,
                           "replacement is one history entry")
        }

        withDoc("abc") { doc in
            let state = EditState(doc: doc)
            MacTest.expect(state.setMarkedText(
                "X", replacing: NSRange(location: 3, length: 0)),
                "empty range starts a composition at its position")
            MacTest.expectEq(line(doc, 0), "abcX", "empty range position")
            _ = state.cancelMarkedText()
            MacTest.expectEq(line(doc, 0), "abc", "empty range cancel")
        }

        withDoc("🇯🇵x") { doc in
            let state = EditState(doc: doc)
            MacTest.expect(state.setMarkedText(
                "y", replacing: NSRange(location: 1, length: 2)),
                "cluster-snapped replacement starts")
            MacTest.expectEq(state.markedText?.col0 ?? -1, Int32(0),
                             "replacement start snaps to the cluster")
            _ = state.cancelMarkedText()
            MacTest.expectEq(line(doc, 0), "🇯🇵x",
                             "cluster-snapped cancel restores the flag")
        }

        withDoc("ab") { doc in
            let state = EditState(doc: doc)
            MacTest.expect(state.setMarkedText("X"), "plain composition")
            MacTest.expect(state.setMarkedText(
                "Y", replacing: NSRange(location: 0, length: 0)),
                "replacement range during a composition is ignored")
            MacTest.expectEq(line(doc, 0), "Yab",
                             "live composition replaces in place")
            _ = state.cancelMarkedText()
        }
    }

    /* The IME context query serves exact EOL bytes and empty lines, so the
     * served text covers the reported byte range. */
    private static func testSubstringEOL() {
        withDoc("a\r\nb") { doc in
            let state = EditState(doc: doc)
            MacTest.expectEq(
                state.substring(byteRange: NSRange(location: 0,
                                                   length: 4))?.text,
                "a\r\nb", "substring keeps CRLF")
            MacTest.expectEq(
                state.substring(byteRange: NSRange(location: 0,
                                                   length: 2))?.text,
                "a\r", "substring stops inside CRLF")
            MacTest.expectEq(
                state.substring(byteRange: NSRange(location: 2,
                                                   length: 2))?.text,
                "\nb", "substring starts inside CRLF")
            let whole = state.substring(byteRange: NSRange(location: 0,
                                                           length: 4))
            MacTest.expectEq(whole?.actual.length, 4,
                             "substring actual covers CRLF")
        }

        withDoc("a\rb") { doc in
            let state = EditState(doc: doc)
            MacTest.expectEq(
                state.substring(byteRange: NSRange(location: 0,
                                                   length: 3))?.text,
                "a\rb", "substring keeps CR")
        }

        withDoc("a\nb") { doc in
            let state = EditState(doc: doc)
            MacTest.expectEq(
                state.substring(byteRange: NSRange(location: 0,
                                                   length: 3))?.text,
                "a\nb", "substring keeps LF")
        }

        withDoc("a\n\nb") { doc in
            let state = EditState(doc: doc)
            let sub = state.substring(byteRange: NSRange(location: 0,
                                                         length: 4))
            MacTest.expectEq(sub?.text, "a\n\nb",
                             "substring crosses an empty line")
            MacTest.expectEq(sub?.actual.length, 4,
                             "empty line actual range")
        }
    }

    private static func testByteCoordinates() {
        withDoc("a\nбв\r\nc") { doc in
            let state = EditState(doc: doc)
            MacTest.expectEq(state.byteOffset(row: 0, col: 0), 0,
                             "offset of row 0")
            MacTest.expectEq(state.byteOffset(row: 1, col: 0), 2,
                             "offset after the LF")
            MacTest.expectEq(state.byteOffset(row: 1, col: 4), 6,
                             "offset of the Cyrillic row end")
            MacTest.expectEq(state.byteOffset(row: 2, col: 0), 8,
                             "offset after the CRLF")
            MacTest.expectEq(state.byteOffset(row: 2, col: 1), 9,
                             "offset of the last byte")

            MacTest.expectEq(state.bytePosition(atByteOffset: 3)?.row, Int32(1),
                             "position row")
            MacTest.expectEq(state.bytePosition(atByteOffset: 3)?.col, Int32(1),
                             "position column")
            MacTest.expectEq(state.bytePosition(atByteOffset: 7)?.row, Int32(1),
                             "position inside the CRLF clamps to the line")

            let sub = state.substring(byteRange: NSRange(location: 0, length: 6))
            MacTest.expectEq(sub?.text, "a\nбв", "substring joins lines")
            MacTest.expectEq(sub?.actual.length, 6, "substring actual range")
            let tail = state.substring(byteRange: NSRange(location: 8, length: 1))
            MacTest.expectEq(tail?.text, "c", "substring tail")
        }
    }

    private static func testWordDelete() {
        withDoc("alpha beta gamma") { doc in
            let state = EditState(doc: doc)
            state.setCaret(row: 0, col: 8, updateGoal: true)
            MacTest.expect(state.deleteWordBackward(), "word delete backward")
            MacTest.expectEq(line(doc, 0), "alpha ta gamma",
                             "backward word run removed")
            MacTest.expect(state.undo(), "word delete undo")
            MacTest.expectEq(line(doc, 0), "alpha beta gamma",
                             "undo restores the word")
            MacTest.expect(!state.clearSelection(),
                           "core word delete restores no selection")
            state.setCaret(row: 0, col: 6, updateGoal: true)
            MacTest.expect(state.deleteWordForward(), "word delete forward")
            MacTest.expectEq(line(doc, 0), "alpha  gamma",
                             "forward word run removed")
        }

        withDoc("alpha beta") { doc in
            let state = EditState(doc: doc)
            state.beginBlock(row: 0, cell: 6)
            state.extendBlock(row: 0, cell: 10)
            MacTest.expect(state.deleteWordBackward(),
                           "word delete drops the block (win parity)")
            MacTest.expectEq(line(doc, 0), "alpha ",
                             "block word delete removes the run")
        }

        withDoc("abc") { doc in
            let state = EditState(doc: doc)
            state.setCaret(row: 0, col: 0, updateGoal: true)
            MacTest.expect(state.deleteWordBackward(),
                           "word delete at the start is a no-op")
            MacTest.expect(!state.clearSelection(), "nothing to clear")
        }
    }

    /* A whole chunk of typed text must coalesce into one undo record and
     * keep the pre-edit selection, regardless of how many core commands
     * the chunk expands to. */
    private static func testChunkEdits() {
        withDoc("hello world") { doc in
            let state = EditState(doc: doc)
            state.click(row: 0, cell: 0)
            state.shiftClick(row: 0, cell: 5)
            MacTest.expect(state.insertText("ABC"), "chunk replaces the selection")
            MacTest.expectEq(line(doc, 0), "ABC world", "chunk replace text")
            MacTest.expect(state.undo(), "chunk replace undo")
            MacTest.expectEq(line(doc, 0), "hello world", "chunk replace restored")
            MacTest.expect(state.hasSelection, "chunk replace keeps the selection")
            MacTest.expectEq(state.view.sel_col1, Int32(5),
                             "chunk replace selection end")
            MacTest.expect(!state.canUndo, "chunk replace is one record")
        }

        withDoc("abcdef") { doc in
            let state = EditState(doc: doc)
            state.setOverwrite(true)
            state.click(row: 0, cell: 1)
            MacTest.expect(state.insertText("XY"), "overwrite chunk")
            MacTest.expectEq(line(doc, 0), "aXYdef", "overwrite chunk text")
            MacTest.expect(state.undo(), "overwrite chunk undo")
            MacTest.expectEq(line(doc, 0), "abcdef", "overwrite chunk restored")
            MacTest.expect(!state.canUndo, "overwrite chunk is one record")
        }

        withDoc("ab") { doc in
            let state = EditState(doc: doc)
            state.setVspace(true)
            state.click(row: 0, cell: 5)
            MacTest.expect(state.insertText("XY"), "vspace chunk")
            MacTest.expectEq(line(doc, 0), "ab   XY", "vspace chunk pads once")
            MacTest.expectEq(state.caretCell(), Int32(7), "vspace chunk caret")
            MacTest.expect(state.undo(), "vspace chunk undo")
            MacTest.expectEq(line(doc, 0), "ab", "vspace chunk restored")
            MacTest.expect(!state.canUndo, "vspace chunk is one record")
        }

        withDoc("one two") { doc in
            let state = EditState(doc: doc)
            state.click(row: 0, cell: 4)
            state.shiftClick(row: 0, cell: 7)
            MacTest.expect(state.insertText("a\nb"), "selection chunk with break")
            MacTest.expectEq(line(doc, 0), "one a", "chunk break head")
            MacTest.expectEq(line(doc, 1), "b", "chunk break tail")
            MacTest.expect(state.undo(), "chunk break undo")
            MacTest.expectEq(doc.pointee.line_count, 1, "chunk break undo rows")
            MacTest.expectEq(line(doc, 0), "one two", "chunk break restored")
            MacTest.expect(state.hasSelection, "chunk break keeps the selection")
            MacTest.expect(!state.canUndo, "chunk break is one record")
        }

        withDoc("abcd") { doc in
            let state = EditState(doc: doc)
            state.setOverwrite(true)
            state.click(row: 0, cell: 0)
            MacTest.expect(state.insertText("X"), "overwrite step X")
            MacTest.expect(state.insertText("Y"), "overwrite step Y")
            MacTest.expectEq(line(doc, 0), "XYcd", "overwrite steps text")
            MacTest.expect(state.undo(), "overwrite step undo")
            MacTest.expectEq(line(doc, 0), "Xbcd",
                             "separate overwrite steps stay separate")
            MacTest.expect(state.undo(), "overwrite step undo 2")
            MacTest.expectEq(line(doc, 0), "abcd", "overwrite steps restored")
        }
    }
}
