import Bred4Core
import AppKit
import Foundation

/* Headless EditView tests: a hidden view without NSApplication, driven by
 * the mac_edit_debug_* seams. No window is shown, no desktop focus or
 * system clipboard is touched. */
@main
struct TestViewMac {
    static func main() {
        testKeyRouting()
        testMouse()
        testWordLineClicks()
        testCommandsAndBrackets()
        testDragAutoscroll()
        testReplacementRangeRoute()
        testMarkedTextReplacementRoute()
        testScrollAndZoom()
        testResizeAndWrap()
        testVirtualSpace()
        testVirtualTime()
        testOverwriteCaret()
        testSplitPins()
        testSettingsDisplaySync()
        testIndentSettingsApply()
        testClipboardCut()
        testPersistSource()
        testEditNotice()
        testDiagWarnStatusAndTooltip()
        testDropSheetTable()
        testFileDropView()
        MacTest.finish()
    }

    /* MARK: - Fixtures */

    private static func withView(_ text: String, file: String = "fixture.txt",
                                 wrap: Bool = false,
                                 _ body: (EditView, MacSession) -> Void) {
        let dir = FileManager.default.temporaryDirectory
            .appendingPathComponent("bred4_view_\(UUID().uuidString)",
                                    isDirectory: true)
        try? FileManager.default.createDirectory(at: dir,
                                                 withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: dir) }
        let url = dir.appendingPathComponent(file)
        guard let data = text.data(using: .utf8),
              (try? data.write(to: url)) != nil else {
            MacTest.expect(false, "view fixture write")
            return
        }
        guard let session = MacSession.open(path: url.path) else {
            MacTest.expect(false, "view fixture open")
            return
        }
        let view = EditView(frame: NSRect(x: 0, y: 0, width: 800, height: 600),
                            session: session, fontSize: 13,
                            lineNumbers: true, wordWrap: wrap)
        view.attach(session: session)
        view.debugInstallClipboard()
        view.debugFocus(true)
        view.debugResize(width: 800, height: 600)
        defer {
            view.debugFocus(false)
            view.stopTimers()
            view.detachSession()
            session.close()
        }
        body(view, session)
    }

    private static func line(_ session: MacSession, _ row: Int32) -> String {
        guard let doc = session.doc else { return "" }
        let bytes = brd_doc_line_bytes(doc, row)
        guard let ptr = bytes.ptr else { return "" }
        return String(decoding: UnsafeBufferPointer(start: ptr,
                                                    count: Int(bytes.len)),
                      as: UTF8.self)
    }

    private static func key(_ scalar: Int) -> String {
        guard let u = UnicodeScalar(scalar) else { return "" }
        return String(Character(u))
    }

    /* Two panes on one document, each with its own tier-A pin: the far
     * sweep of the second pane must not evict the first pane's band even
     * though sweep rows 1024+i map to the slots of the pinned rows i. */
    private static func testSplitPins() {
        withSplit(2200) { first, second, session in
            guard let doc = session.doc else {
                MacTest.expect(false, "split fixture doc")
                return
            }
            first.debugTimerTick()
            MacTest.expect(brd_lex_row_spans_ready(doc, 10),
                           "first band scanned")
            MacTest.expect(brd_lex_row_spans_ready(doc, 40),
                           "first band scanned to the viewport end")

            second.debugSetCaretCell(row: 2010, cell: 0)
            var ticks = 0
            while !brd_lex_row_spans_ready(doc, 2010) && ticks < 400 {
                second.debugTimerTick()
                ticks += 1
            }
            MacTest.expect(brd_lex_row_spans_ready(doc, 2010),
                           "second band scanned")

            let band = first.debugViewport().rows
            for r in 0..<band {
                MacTest.expect(brd_lex_row_spans_ready(doc, Int32(r)),
                               "pinned band row \(r) survived the sweep")
            }
            MacTest.expect(!brd_lex_row_spans_ready(doc, 1024),
                           "sweep row colliding with the pin was skipped")
        }
    }

    /* Display switches from the Settings window reach both split panes;
     * the View menu reads the same pane values back. */
    private static func testSettingsDisplaySync() {
        withSplit(4) { first, second, _ in
            for (lineNumbers, wrap, invisibles, crosshair, brackets) in [
                (false, true, true, true, false),
                (true, false, false, false, true),
            ] {
                for pane in [first, second] {
                    pane.applyDisplay(lineNumbers: lineNumbers, wrap: wrap,
                                      invisibles: invisibles,
                                      crosshair: crosshair,
                                      brackets: brackets)
                }
                for pane in [first, second] {
                    let tag = pane === first ? "first" : "second"
                    MacTest.expectEq(pane.showLineNumbers, lineNumbers,
                                     "\(tag) pane line numbers \(lineNumbers)")
                    MacTest.expectEq(pane.wordWrap, wrap,
                                     "\(tag) pane wrap \(wrap)")
                    MacTest.expectEq(pane.state?.showInvisibles ?? false,
                                     invisibles,
                                     "\(tag) pane invisibles \(invisibles)")
                    MacTest.expectEq(pane.state?.showCrosshair ?? false,
                                     crosshair,
                                     "\(tag) pane crosshair \(crosshair)")
                    MacTest.expectEq(pane.state?.showHighlightBrackets ?? false,
                                     brackets,
                                     "\(tag) pane brackets \(brackets)")
                }
            }
            /* Crosshair/brackets apply even when invisibles stays put. */
            let state = first.state
            first.applyDisplay(lineNumbers: true, wrap: false,
                               invisibles: false, crosshair: true,
                               brackets: false)
            MacTest.expect(state?.showCrosshair == true
                           && state?.showHighlightBrackets == false,
                           "display toggles apply independently of invisibles")
        }
    }

    private static func testIndentSettingsApply() {
        withView("a\tb", file: "fixture.c") { view, session in
            guard let state = view.state, let doc = session.doc else {
                MacTest.expect(false, "indent view fixture")
                return
            }
            state.setCaret(row: 0, col: 2, updateGoal: true)
            MacTest.expectEq(state.caretCell(), 4,
                             "tab size 4 places caret at cell 4")
            var prefs = brd_indent_defaults(BRD_LANG_CPP)
            prefs.tab_size = 8
            prefs.mode = BRD_INDENT_SPACES
            prefs.vspace = false
            let tabChanged = session.applyIndent(prefs)
            view.applyIndent(vspace: false, tabChanged: tabChanged,
                             caretWasVisible: true)
            MacTest.expect(tabChanged, "indent policy reports tab change")
            MacTest.expectEq(state.tabSize, Int32(8), "view reads new tab size")
            MacTest.expectEq(doc.pointee.indent_mode,
                             UInt8(truncatingIfNeeded:
                                    BRD_INDENT_SPACES.rawValue),
                             "view applies indent mode")
            MacTest.expectEq(state.view.caret_col, 2,
                             "tab change keeps the caret byte column")
            MacTest.expectEq(state.caretCell(), 8,
                             "tab change remaps the caret cell")
        }

        withView("\ta", file: "fixture.c") { view, session in
            guard let state = view.state, let doc = session.doc else { return }
            view.setVirtualSpace(true)
            MacTest.expect(state.setCaretCell(row: 0, cell: 7, byteCol: -1,
                                              updateGoal: true),
                           "virtual caret placement")
            MacTest.expectEq(state.view.caret_cell, 7, "virtual caret cell")
            MacTest.expectEq(state.view.caret_voff, 2, "virtual offset at tab 4")
            var prefs = brd_indent_defaults(BRD_LANG_CPP)
            prefs.tab_size = 2
            prefs.mode = BRD_INDENT_AUTO
            prefs.vspace = true
            let tabChanged = session.applyIndent(prefs)
            view.applyIndent(vspace: true, tabChanged: tabChanged,
                             caretWasVisible: false)
            MacTest.expectEq(doc.pointee.tab_size, Int32(2), "narrow tab size")
            MacTest.expectEq(state.view.caret_cell, 7,
                             "virtual caret stays at its cell")
            MacTest.expectEq(state.view.caret_voff, 4,
                             "virtual offset is repaired after tab change")
        }

        withView("\tabc\n\tabc", file: "fixture.c") { view, session in
            guard let state = view.state, let doc = session.doc else { return }
            MacTest.expect(state.beginBlock(row: 0, cell: 1),
                           "block start")
            MacTest.expect(state.extendBlock(row: 1, cell: 5),
                           "block extend")
            MacTest.expectEq(state.view.sel_mode, BRD_SEL_BLOCK,
                             "block mode before tab change")
            MacTest.expectEq(state.view.caret_cell, 5,
                             "block corner cell before tab change")
            MacTest.expectEq(state.view.caret_col, 2,
                             "block corner byte column at tab 4")
            var prefs = brd_indent_defaults(BRD_LANG_CPP)
            prefs.tab_size = 2
            prefs.mode = BRD_INDENT_AUTO
            prefs.vspace = false
            let tabChanged = session.applyIndent(prefs)
            view.applyIndent(vspace: false, tabChanged: tabChanged,
                             caretWasVisible: false)
            MacTest.expectEq(doc.pointee.tab_size, Int32(2),
                             "block case narrow tab size")
            MacTest.expectEq(state.view.sel_mode, BRD_SEL_BLOCK,
                             "block mode survives tab change")
            MacTest.expect(state.view.has_selection,
                           "block rectangle survives tab change")
            MacTest.expectEq(state.view.caret_cell, 5,
                             "block corner keeps its cell")
            MacTest.expectEq(state.view.caret_col, 4,
                             "block corner byte column remapped past EOL")
            prefs.tab_size = 4
            let widened = session.applyIndent(prefs)
            view.applyIndent(vspace: false, tabChanged: widened,
                             caretWasVisible: false)
            MacTest.expectEq(state.view.caret_col, 2,
                             "block corner byte column maps back at tab 4")
            MacTest.expectEq(state.view.sel_mode, BRD_SEL_BLOCK,
                             "block mode survives widening tab")
        }

        let longLine = String(repeating: "a", count: 85) + "\t123456789"
        withView(longLine, wrap: true) { view, session in
            guard let state = view.state, let doc = session.doc else { return }
            let vp = view.debugViewport()
            state.syncWrap(widthCells: vp.cells, visibleRows: vp.rows)
            MacTest.expectEq(brd_grid_line_cells(doc, 0), UInt32(97),
                             "tab 4 line cells")
            let beforeRows = state.totalRows
            var prefs = brd_indent_defaults(BRD_LANG_NONE)
            prefs.tab_size = 16
            prefs.mode = BRD_INDENT_AUTO
            prefs.vspace = false
            let tabChanged = session.applyIndent(prefs)
            view.applyIndent(vspace: false, tabChanged: tabChanged,
                             caretWasVisible: false)
            MacTest.expectEq(brd_grid_line_cells(doc, 0), UInt32(105),
                             "tab 16 line cells")
            MacTest.expectEq(brd_grid_line_cells(doc, 0) > UInt32(vp.cells),
                             true, "tab 16 exceeds the wrap width")
            MacTest.expect(state.totalRows > beforeRows,
                           "tab change re-syncs the wrap layout")
        }

        withSplit(4) { first, second, session in
            var prefs = brd_indent_defaults(BRD_LANG_NONE)
            prefs.tab_size = 8
            prefs.mode = BRD_INDENT_SPACES
            prefs.vspace = true
            let tabChanged = session.applyIndent(prefs)
            for pane in [first, second] {
                pane.applyIndent(vspace: true, tabChanged: tabChanged,
                                 caretWasVisible: false)
            }
            for pane in [first, second] {
                MacTest.expectEq(pane.state?.tabSize, Int32(8),
                                 "split pane adopts tab size")
                MacTest.expect(pane.state?.vspaceEnabled == true,
                               "split pane adopts virtual space")
                MacTest.expectEq(pane.state?.doc.pointee.indent_mode,
                                 UInt8(truncatingIfNeeded:
                                        BRD_INDENT_SPACES.rawValue),
                                 "split pane sees indent mode")
            }
        }
    }

    /* The MRU capture carries the raw-source anchor (win parity): the
     * restore lands on it through the file's byte offsets. */
    private static func testPersistSource() {
        withView("alpha\nbeta\ngamma") { view, _ in
            guard let state = view.state else {
                MacTest.expect(false, "persist source state")
                return
            }
            state.setCaret(row: 2, col: 3, updateGoal: true)
            guard let persist = view.capturePersist() else {
                MacTest.expect(false, "persist source capture")
                return
            }
            MacTest.expect((persist.flags & UInt32(BRD_VIEW_HAS_SOURCE)) != 0,
                           "persist carries the source anchor")
            state.setCaret(row: 0, col: 0, updateGoal: true)
            view.restorePersist(persist)
            MacTest.expectEq(state.view.caret_row, Int32(2),
                             "source restore row")
            MacTest.expectEq(state.view.caret_col, Int32(3),
                             "source restore column")
        }
    }

    private static func withSplit(_ lineCount: Int,
                                  _ body: (EditView, EditView, MacSession)
                                      -> Void) {
        let dir = FileManager.default.temporaryDirectory
            .appendingPathComponent("bred4_split_\(UUID().uuidString)",
                                    isDirectory: true)
        try? FileManager.default.createDirectory(at: dir,
                                                 withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: dir) }
        let url = dir.appendingPathComponent("fixture.ini")
        var text = ""
        for i in 0..<lineCount { text += "k\(i)=1\n" }
        guard let data = text.data(using: .utf8),
              (try? data.write(to: url)) != nil else {
            MacTest.expect(false, "split fixture write")
            return
        }
        guard let session = MacSession.open(path: url.path) else {
            MacTest.expect(false, "split fixture open")
            return
        }
        let frame = NSRect(x: 0, y: 0, width: 800, height: 600)
        let first = EditView(frame: frame, session: session, fontSize: 13,
                             lineNumbers: true, wordWrap: false)
        first.attach(session: session)
        let secondState = EditState(doc: session.doc!)
        let second = EditView(frame: frame, session: session,
                              state: secondState, fontSize: 13,
                              lineNumbers: true, wordWrap: false)
        second.pinOwner = 1
        second.attach(session: session, state: secondState)
        first.debugFocus(true)
        first.debugResize(width: 800, height: 600)
        second.debugFocus(true)
        second.debugResize(width: 800, height: 600)
        defer {
            first.debugFocus(false)
            first.stopTimers()
            first.detachSession()
            second.debugFocus(false)
            second.stopTimers()
            second.detachSession()
            session.close()
        }
        body(first, second, session)
    }

    /* Overwrite paints a block over the cluster the next keystroke
     * replaces; insert mode keeps the 2-px bar. */
    private static func testOverwriteCaret() {
        withView("ab漢字\nxy") { view, _ in
            let cellW = view.metrics.cellW
            view.debugSetOverwrite(true)

            view.debugSetCaretCell(row: 0, cell: 0)
            var paint = view.debugCaretPaint()
            MacTest.expect(paint?.block == true, "overwrite caret is a block")
            MacTest.expect(paint != nil
                           && abs(paint!.width - cellW) < 0.5,
                           "block covers one ascii cell")

            view.debugSetCaretCell(row: 0, cell: 2)
            paint = view.debugCaretPaint()
            MacTest.expect(paint != nil
                           && abs(paint!.width - cellW * 2) < 0.5,
                           "block covers the wide cluster")

            view.debugSetCaretCell(row: 0, cell: 4)
            paint = view.debugCaretPaint()
            MacTest.expect(paint != nil
                           && abs(paint!.width - cellW * 2) < 0.5,
                           "block covers the second wide cluster")

            view.debugSetCaretCell(row: 0, cell: 6)
            paint = view.debugCaretPaint()
            MacTest.expect(paint != nil
                           && abs(paint!.width - cellW) < 0.5,
                           "line end keeps a one-cell block")

            view.debugSetOverwrite(false)
            view.debugSetCaretCell(row: 0, cell: 0)
            paint = view.debugCaretPaint()
            MacTest.expect(paint?.block == false, "insert caret is a bar")
            MacTest.expect(paint != nil && paint!.width < cellW,
                           "bar is narrower than a cell")
            MacTest.expect(paint != nil
                           && abs(paint!.height - view.metrics.lineH) < 0.5,
                           "caret spans the line height")
        }
    }

    /* MARK: - Keys */

    private static func testKeyRouting() {
        withView("alpha\nbeta") { view, session in
            view.debugType("X")
            MacTest.expectEq(line(session, 0), "Xalpha", "hidden view types")
            MacTest.expectEq(view.debugView().caret_col, Int32(1),
                             "typing advances the caret")

            view.debugKey(characters: "\r", keyCode: 36)
            MacTest.expectEq(line(session, 0), "X", "Enter splits the line")
            MacTest.expectEq(line(session, 1), "alpha", "Enter moves the tail")
            MacTest.expectEq(view.debugView().caret_row, Int32(1),
                             "Enter moves the caret down")

            view.debugKey(characters: "\t", keyCode: 48)
            MacTest.expectEq(line(session, 1), "\talpha",
                             "Tab follows the document indent style")

            view.debugKey(characters: key(NSLeftArrowFunctionKey), keyCode: 123)
            MacTest.expectEq(view.debugView().caret_col, Int32(0),
                             "left moves one cluster")
            view.debugKey(characters: key(NSLeftArrowFunctionKey), keyCode: 123,
                          shift: true)
            MacTest.expect(view.debugView().has_selection,
                           "shift+left extends the selection")
            view.debugKey(characters: key(NSRightArrowFunctionKey), keyCode: 124)
            MacTest.expect(!view.debugView().has_selection,
                           "right collapses the selection")

            view.debugKey(characters: key(NSHomeFunctionKey), keyCode: 115)
            MacTest.expectEq(view.debugView().caret_col, Int32(0),
                             "Home goes to the line start")
            view.debugKey(characters: key(NSEndFunctionKey), keyCode: 119)
            MacTest.expectEq(view.debugView().caret_col, Int32(6),
                             "End goes to the line end")
            view.debugKey(characters: key(NSUpArrowFunctionKey), keyCode: 126)
            MacTest.expectEq(view.debugView().caret_row, Int32(0),
                             "up crosses the line break")

            view.debugKey(characters: key(NSHomeFunctionKey), keyCode: 115)
            view.debugKey(characters: key(NSRightArrowFunctionKey), keyCode: 124)
            let before = line(session, 0)
            view.debugType("Q")
            MacTest.expectEq(line(session, 0), before + "Q",
                             "typing lands at the caret")
            view.debugKey(characters: "z", keyCode: 6, command: true)
            MacTest.expectEq(line(session, 0), before,
                             "Cmd+Z undoes the last run")
            view.debugKey(characters: "z", keyCode: 6, command: true,
                          shift: true)
            MacTest.expectEq(line(session, 0), before + "Q",
                             "Shift+Cmd+Z redoes the run")
            view.debugKey(characters: "z", keyCode: 6, command: true)
            MacTest.expectEq(line(session, 0), before, "undo again")

            view.debugKey(characters: "a", keyCode: 0, command: true)
            MacTest.expect(view.debugView().has_selection,
                           "Cmd+A selects everything")
            view.debugKey(characters: "\u{1B}", keyCode: 53)
            MacTest.expect(!view.debugView().has_selection,
                           "Escape clears the selection")
            MacTest.expectEq(line(session, 0), before,
                             "Escape does not edit the text")

            view.debugKey(characters: key(NSInsertFunctionKey), keyCode: 114)
            MacTest.expect(view.debugView().overwrite,
                           "Insert toggles overwrite")
            view.debugKey(characters: key(NSInsertFunctionKey), keyCode: 114)
            MacTest.expect(!view.debugView().overwrite,
                           "Insert toggles overwrite back")

            view.debugClickCell(row: 0, cell: 0)
            view.debugKey(characters: key(NSRightArrowFunctionKey), keyCode: 124)
            view.debugKey(characters: "\u{7F}", keyCode: 51)
            MacTest.expectEq(line(session, 0), "",
                             "Backspace removes the character before the caret")
        }
    }

    /* MARK: - Mouse */

    private static func testMouse() {
        withView("abcdef\nghijkl\nmnopqr") { view, session in
            view.debugClickCell(row: 0, cell: 2)
            MacTest.expectEq(view.debugView().caret_row, Int32(0),
                             "click row")
            MacTest.expectEq(view.debugView().caret_col, Int32(2),
                             "click column")

            view.debugClickCell(row: 0, cell: 5, shift: true)
            let v = view.debugView()
            MacTest.expect(v.has_selection, "shift-click selects")
            MacTest.expectEq(v.sel_col0, Int32(2), "selection anchor")
            MacTest.expectEq(v.sel_col1, Int32(5), "selection caret")

            view.debugClickCell(row: 1, cell: 1, option: true)
            view.debugDragCell(row: 1, cell: 3)
            MacTest.expectEq(view.debugView().sel_mode, BRD_SEL_BLOCK,
                             "option-drag starts a block")

            view.debugClickCell(row: 2, cell: 3)
            MacTest.expectEq(view.debugView().sel_mode, BRD_SEL_NONE,
                             "plain click drops the block")
            view.debugClickCell(row: 2, cell: 0)
            view.debugDragCell(row: 2, cell: 4)
            let drag = view.debugView()
            MacTest.expect(drag.has_selection, "drag selects")
            MacTest.expectEq(drag.sel_col1, Int32(4), "drag reaches the cell")
            _ = session
        }
    }

    /* AppKit delivers the click count; the view maps 2 to a word and 3+
     * to the logical line. The drag after a word click stays word-wise
     * because the core owns the drag mode. */
    private static func testWordLineClicks() {
        withView("foo bar baz\nsecond line") { view, _ in
            view.debugClickCell(row: 0, cell: 5, clicks: 2)
            var v = view.debugView()
            MacTest.expect(v.has_selection, "double click selects a word")
            MacTest.expectEq(v.sel_col0, Int32(4), "word start")
            MacTest.expectEq(v.sel_col1, Int32(7), "word end")
            MacTest.expectEq(v.caret_col, Int32(7), "word caret")
            view.debugDragCell(row: 0, cell: 9)
            v = view.debugView()
            MacTest.expectEq(v.sel_col1, Int32(11),
                             "word drag expands by words")
            view.debugEndDrag()

            view.debugClickCell(row: 0, cell: 2, clicks: 3)
            v = view.debugView()
            MacTest.expectEq(v.sel_col0, Int32(0), "line click start")
            MacTest.expectEq(v.sel_col1, Int32(11), "line click end")

            view.debugClickCell(row: 1, cell: 1, shift: true)
            MacTest.expect(view.debugView().has_selection,
                           "shift-click still extends")
        }
    }

    /* View-level commands and the bracket overlay geometry: the pair is
     * painted only for a focused pane without a selection. */
    private static func testCommandsAndBrackets() {
        withView("one\ntwo\nthree") { view, session in
            view.goToLine(3)
            let v = view.debugView()
            MacTest.expectEq(v.caret_row, Int32(2), "goToLine row")
            MacTest.expectEq(v.caret_col, Int32(0), "goToLine column")
            view.deleteLine(nil)
            MacTest.expectEq(view.debugLineCount(), Int32(3),
                             "last line is cleared, not removed")
            MacTest.expectEq(line(session, 2), "",
                             "last line content cleared")
        }
        withView("x(a)", file: "fixture.cpp") { view, _ in
            view.debugClickCell(row: 0, cell: 2)
            let rects = view.debugBracketRects()
            MacTest.expectEq(rects.count, 2, "pair fills both literals")
            if rects.count == 2 {
                MacTest.expect(abs(rects[0].width - view.metrics.cellW) < 0.5,
                               "bracket fill is one cell wide")
            }
            view.debugClickCell(row: 0, cell: 0, shift: true)
            MacTest.expectEq(view.debugBracketRects().count, 0,
                             "selection hides the pair")
        }
    }

    /* MARK: - Scroll, zoom */

    private static func testScrollAndZoom() {
        let long = String(repeating: "word ", count: 80)
        let lines = (0..<120).map { "\($0) \(long)" }.joined(separator: "\n")
        withView(lines) { view, _ in
            view.debugScroll(dy: -1)
            MacTest.expect(view.debugView().v_scroll > 0,
                           "wheel scrolls vertically")
            let v1 = view.debugView().v_scroll
            view.debugScroll(dy: 1)
            MacTest.expect(view.debugView().v_scroll < v1,
                           "wheel scrolls back")

            view.debugScroll(dy: -1, shift: true)
            MacTest.expect(view.debugView().h_scroll > 0,
                           "shift+wheel scrolls horizontally")
            view.debugScroll(dy: 1, shift: true)
            MacTest.expectEq(view.debugView().h_scroll, Int32(0),
                             "horizontal scroll clamps at zero")

            let before = view.fontSize
            view.debugScroll(dy: 1, control: true)
            MacTest.expectEq(view.fontSize, before + 1, "ctrl+wheel zooms in")
            view.debugScroll(dy: -1, control: true)
            MacTest.expectEq(view.fontSize, before, "ctrl+wheel zooms out")
        }
    }

    /* MARK: - Resize, wrap */

    private static func testResizeAndWrap() {
        let text = (0..<80).map { "line \($0) " + String(repeating: "x", count: 40) }
            .joined(separator: "\n")
        withView(text) { view, _ in
            view.debugScroll(dy: 10)
            let wide = view.debugViewport().rows
            view.debugResize(width: 500, height: 180)
            let small = view.debugViewport().rows
            MacTest.expect(small < wide, "resize shrinks the viewport")
            MacTest.expect(view.debugView().v_scroll >= 0,
                           "scroll stays clamped after resize")

            view.debugSetWrap(true)
            let info = view.debugWrapInfo()
            MacTest.expect(info.width > 0, "wrap width published")
            MacTest.expect(info.rows >= Int(view.debugLineCount()),
                           "wrap rows cover every line")
            view.debugAdvanceMs(300)
            let settled = view.debugWrapInfo()
            MacTest.expect(settled.caretVisual >= 0,
                           "wrap caret visual row")
            MacTest.expect(settled.caretVisual < settled.rows,
                           "wrap caret inside the layout")
            view.debugSetWrap(false)
            MacTest.expectEq(view.debugWrapInfo().rows,
                             Int(view.debugLineCount()),
                             "unwrapped rows equal the line count")
        }
    }

    /* MARK: - Virtual space */

    private static func testVirtualSpace() {
        withView("ab") { view, session in
            view.debugSetVspace(true)
            view.debugSetCaretCell(row: 0, cell: 6)
            MacTest.expect(view.state?.caretIsVirtual ?? false,
                           "cell caret becomes virtual")
            view.debugType("z")
            MacTest.expectEq(line(session, 0), "ab    z",
                             "typing materializes the padding")
            view.debugSetVspace(false)
            MacTest.expect(!(view.state?.caretIsVirtual ?? true),
                           "disabling vspace drops the virtual offset")
        }
    }

    /* MARK: - Virtual time */

    private static func testDragAutoscroll() {
        let lines = (0..<300).map { "line \($0)" }.joined(separator: "\n")
        withView(lines) { view, _ in
            view.debugResize(width: 400, height: 120)
            view.debugClickCell(row: 0, cell: 0)
            let before = view.debugView().v_scroll
            view.debugDragCell(row: 299, cell: 0)
            MacTest.expectEq(view.debugView().v_scroll, before,
                             "drag alone does not scroll")
            view.debugAutoscrollStep()
            view.debugAutoscrollStep()
            let after = view.debugView().v_scroll
            MacTest.expect(after > before, "autoscroll moves the viewport")
            MacTest.expect(view.debugView().has_selection,
                           "autoscroll extends the selection")
            view.debugEndDrag()
            view.debugAutoscrollStep()
            MacTest.expectEq(view.debugView().v_scroll, after,
                             "ending the drag stops autoscroll")

            /* Upward: reach a scrolled viewport, then drag above it. */
            view.debugClickCell(row: 150, cell: 0)
            let scrolled = view.debugView().v_scroll
            MacTest.expect(scrolled > 0, "scrolled fixture")
            view.debugDragCell(row: Int(scrolled) - 2, cell: 0)
            view.debugAutoscrollStep()
            view.debugAutoscrollStep()
            MacTest.expect(view.debugView().v_scroll < scrolled,
                           "autoscroll moves up")
            view.debugEndDrag()

            let top = view.debugView().v_scroll
            view.debugClickCell(row: Int(top), cell: 0)
            let inside = view.debugView().v_scroll
            view.debugDragCell(row: Int(inside) + 1, cell: 1)
            view.debugAutoscrollStep()
            MacTest.expectEq(view.debugView().v_scroll, inside,
                             "drag inside the viewport does not autoscroll")
            view.debugEndDrag()
        }

        /* Leftward on a horizontally scrolled long line. */
        let wide = String(repeating: "x", count: 400)
        withView(wide) { view, _ in
            view.debugResize(width: 400, height: 120)
            view.debugClickCell(row: 0, cell: 300)
            let scrolledH = view.debugView().h_scroll
            MacTest.expect(scrolledH > 0, "h-scroll fixture")
            view.debugDragCell(row: 0, cell: Int(scrolledH) - 3)
            view.debugAutoscrollStep()
            view.debugAutoscrollStep()
            MacTest.expect(view.debugView().h_scroll < scrolledH,
                           "autoscroll moves left")
            view.debugEndDrag()
        }
    }

    private static func testReplacementRangeRoute() {
        withView("hello world") { view, session in
            view.insertText("there", replacementRange: NSRange(location: 6,
                                                               length: 5))
            MacTest.expectEq(line(session, 0), "hello there",
                             "view routes replacementRange")
            view.debugKey(characters: "z", keyCode: 6, command: true)
            MacTest.expectEq(line(session, 0), "hello world",
                             "replacement undo restores the text")
        }
    }

    /* The protocol's replacementRange reaches the composition, not a plain
     * insert at the caret. */
    private static func testMarkedTextReplacementRoute() {
        withView("hello world") { view, session in
            view.setMarkedText(
                "abc", selectedRange: NSRange(location: 0, length: 0),
                replacementRange: NSRange(location: 0, length: 5))
            MacTest.expectEq(line(session, 0), "abc world",
                             "view routes the marked replacement range")
            MacTest.expect(view.hasMarkedText(), "view keeps the composition")
            view.setMarkedText(
                "", selectedRange: NSRange(location: 0, length: 0),
                replacementRange: NSRange(location: NSNotFound, length: 0))
            MacTest.expectEq(line(session, 0), "hello world",
                             "cancel restores the replaced range")
            MacTest.expect(!view.hasMarkedText(),
                           "cancel ends the composition")
        }
    }

    private static func testVirtualTime() {
        withView("base") { view, session in
            view.debugType("a")
            view.debugAdvanceMs(1600)
            view.debugType("b")
            MacTest.expectEq(line(session, 0), "abbase",
                             "both runs landed")
            view.debugKey(characters: "z", keyCode: 6, command: true)
            MacTest.expectEq(line(session, 0), "abase",
                             "undo removes only the second run")
            view.debugKey(characters: "z", keyCode: 6, command: true,
                          shift: true)
            MacTest.expectEq(line(session, 0), "abbase",
                             "redo restores the second run")
        }

        let json = (0..<40).map { "  \"key\($0)\": \($0)," }
            .joined(separator: "\n")
        withView("{\n\(json)\n  \"last\": }\n", file: "fixture.json") { view, session in
            view.debugAdvanceMs(500)
            guard let doc = session.doc else {
                MacTest.expect(false, "json doc")
                return
            }
            MacTest.expect(!brd_lex_scan_pending(doc),
                           "lex scan settles under virtual time")
            MacTest.expect(brd_lex_valid_to(doc) > 0,
                           "lex published rows")
            MacTest.expect(!brd_diag_pending(doc),
                           "diagnostics settle under virtual time")
            MacTest.expect(brd_diag_count(doc) > 0,
                           "broken JSON reports a diagnostic")
        }
    }

    /* The fixture installs a memory clipboard, so cut runs its whole
     * copy-then-delete path without touching the system pasteboard. */
    private static func testClipboardCut() {
        withView("abcd") { view, session in
            view.debugKey(characters: key(NSRightArrowFunctionKey),
                          keyCode: 124)
            view.debugKey(characters: key(NSRightArrowFunctionKey),
                          keyCode: 124, shift: true)
            MacTest.expect(view.debugView().has_selection,
                           "cut fixture selection")
            MacTest.expect(view.debugCut(), "cut through the memory clipboard")
            MacTest.expectEq(line(session, 0), "acd",
                             "cut deletes the selection")
            MacTest.expect(!view.debugView().has_selection,
                           "cut clears the selection")
        }
    }

    /* The 7 s dismissal is wall-clock and stays outside the test (same as
     * the OOM notice); only the status projection is asserted. */
    private static func testEditNotice() {
        withView("notice") { view, _ in
            var status = StatusInfo()
            view.onStatusChanged = { status = $0 }
            view.showNotice("2 folders skipped")
            MacTest.expectEq(status.pending, "2 folders skipped",
                             "drop notice reaches the status bar")
            view.showNotice("folder skipped")
            MacTest.expectEq(status.pending, "folder skipped",
                             "a newer notice replaces the old text")
        }
    }

    private static func testDiagWarnStatusAndTooltip() {
        withView("a,b,c\nx,y\n", file: "fixture.csv") { view, session in
            var status = StatusInfo()
            view.onStatusChanged = { status = $0 }
            view.debugAdvanceMs(500)
            view.refreshStatus()
            guard let doc = session.doc else {
                MacTest.expect(false, "csv warning doc")
                return
            }
            var errors: UInt32 = 0
            var warnings: UInt32 = 0
            brd_diag_counts(doc, &errors, &warnings)
            MacTest.expectEq(errors, 0, "csv mismatch counted as warning")
            MacTest.expectEq(warnings, 1, "csv warning count")
            MacTest.expectEq(status.diagnostics, "1 warn",
                             "status shows warning count")

            let scale = view.backingScale
            let vp = view.debugViewport()
            let m = view.metrics
            let yRow1 = (EditGeometry.padTop + 1.5 * m.lineH) / scale
            let xSpan = (vp.gutter + EditGeometry.padLeft + 0.5 * m.cellW)
                / scale
            let tip = view.view(view, stringForToolTip: 0,
                                point: NSPoint(x: xSpan, y: yRow1),
                                userData: nil)
            MacTest.expectEq(tip,
                             "Field count differs from the previous records",
                             "tooltip over the warning span")
            let gTip = view.view(view, stringForToolTip: 0,
                                 point: NSPoint(x: 1 / scale, y: yRow1),
                                 userData: nil)
            MacTest.expectEq(gTip,
                             "Field count differs from the previous records",
                             "gutter tooltip for the warning row")
        }

        withView("<div><legend>x\n", file: "fixture.html") { view, session in
            var status = StatusInfo()
            view.onStatusChanged = { status = $0 }
            view.debugAdvanceMs(500)
            view.refreshStatus()
            guard let doc = session.doc else {
                MacTest.expect(false, "html warning doc")
                return
            }
            var errors: UInt32 = 0
            var warnings: UInt32 = 0
            brd_diag_counts(doc, &errors, &warnings)
            MacTest.expectEq(errors, 2, "html error count")
            MacTest.expectEq(warnings, 1, "html warning count")
            MacTest.expectEq(status.diagnostics, "2 err 1 warn",
                             "status shows error and warning counts")

            let scale = view.backingScale
            let vp = view.debugViewport()
            let m = view.metrics
            let yRow0 = (EditGeometry.padTop + 0.5 * m.lineH) / scale
            let xOverlap = (vp.gutter + EditGeometry.padLeft + 5.5 * m.cellW)
                / scale
            let tip = view.view(view, stringForToolTip: 0,
                                point: NSPoint(x: xOverlap, y: yRow0),
                                userData: nil)
            MacTest.expectEq(tip, "Unclosed tag",
                             "tooltip prefers error over warning")
            let gTip = view.view(view, stringForToolTip: 0,
                                 point: NSPoint(x: 1 / scale, y: yRow0),
                                 userData: nil)
            MacTest.expectEq(gTip, "Unclosed tag",
                             "gutter tooltip prefers error")
        }
    }

    /* The sheet table replaces NSTableView's row-select-all with the box
     * check, and must keep the shared Edit menu item enabled. */
    private static func testDropSheetTable() {
        let table = DropSheetTable(frame: .zero)
        var hits = 0
        table.onSelectAll = { hits += 1 }
        table.selectAll(nil)
        MacTest.expectEq(hits, 1,
                         "sheet table selectAll reaches the handler")
        let item = NSMenuItem(
            title: "Select All",
            action: #selector(DropSheetTable.selectAll(_:)),
            keyEquivalent: "a")
        MacTest.expect(table.validateMenuItem(item),
                       "sheet table validates Select All")
        let plain = NSTableView(frame: .zero)
        plain.allowsMultipleSelection = false
        MacTest.expect(!plain.validateUserInterfaceItem(item),
                       "single-selection table rejects Select All")
    }

    private static func testFileDropView() {
        let dir = FileManager.default.temporaryDirectory
            .appendingPathComponent("bred4_drop_\(UUID().uuidString)",
                                    isDirectory: true)
        try? FileManager.default.createDirectory(at: dir,
                                                 withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: dir) }
        let file1 = dir.appendingPathComponent("a.txt")
        let file2 = dir.appendingPathComponent("b.txt")
        let folder = dir.appendingPathComponent("folder", isDirectory: true)
        try? Data("a".utf8).write(to: file1)
        try? Data("b".utf8).write(to: file2)
        try? FileManager.default.createDirectory(at: folder,
                                                 withIntermediateDirectories: true)

        let view = FileDropView(
            frame: NSRect(x: 0, y: 0, width: 100, height: 100))
        MacTest.expect(view.registeredDraggedTypes.contains(.fileURL),
                       "file drop view registers file URLs")
        var picks: [FileDropPolicy.Selection] = []
        view.onDrop = { picks.append($0) }
        MacTest.expect(view.acceptDropURLs([folder]),
                       "drop accepts a folder-only selection")
        MacTest.expectEq(picks.count, 1, "folder-only callback once")
        MacTest.expectEq(picks.last?.folders.count ?? -1, 1,
                         "folder-only counts the folder")
        MacTest.expect(picks.last?.file == nil, "folder-only has no file")
        MacTest.expect(view.acceptDropURLs([folder, file1]),
                       "drop accepts a folder and a file")
        MacTest.expectEq(picks.count, 2, "folder and file callback once")
        MacTest.expectEq(picks.last?.file?.path ?? "", file1.path,
                         "folder and file opens the file")
        MacTest.expectEq(picks.last?.folders.count ?? -1, 1,
                         "folder and file counts the folder")
        MacTest.expect(view.acceptDropURLs([file1, folder]),
                       "drop accepts a file and a folder")
        MacTest.expectEq(picks.last?.file?.path ?? "", file1.path,
                         "file before folder keeps the file")
        MacTest.expectEq(picks.last?.folders.count ?? -1, 1,
                         "file before folder still counts the folder")
        MacTest.expect(view.acceptDropURLs([file1, file2]),
                       "drop accepts multiple files")
        MacTest.expectEq(picks.last?.file?.path ?? "", file1.path,
                         "drop picks the first of multiple files")
        MacTest.expectEq(picks.last?.files.count ?? -1, 2,
                         "drop keeps both files")
        MacTest.expectEq(picks.last?.folders.count ?? -1, 0,
                         "multiple files have no folders")
        MacTest.expect(!view.acceptDropURLs([]), "drop rejects an empty list")
        MacTest.expect(!view.acceptDropURLs(
            [URL(string: "https://example.com/x")!]),
                       "drop rejects a non-file URL")
        MacTest.expectEq(picks.count, 4, "rejected drops have no callback")

        let overflow = (0...FileDropPolicy.itemLimit).map {
            dir.appendingPathComponent("bulk-\($0).txt")
        }
        MacTest.expect(view.acceptDropURLs(overflow),
                       "drop reports the intake overflow")
        MacTest.expectEq(picks.last?.refusal ?? nil, .tooMany,
                         "overflow selection carries the refusal")
        MacTest.expect(picks.last?.files.isEmpty == true,
                       "overflow selection has no files")
        MacTest.expectEq(picks.count, 5, "overflow callback once")
        view.canAcceptDrop = { false }
        MacTest.expect(!view.acceptDropURLs([file1]),
                       "drop blocked by the predicate")
        MacTest.expect(!view.acceptDropURLs([folder]),
                       "folder drop blocked by the predicate")
        MacTest.expectEq(picks.count, 5, "blocked drops have no callback")
        view.canAcceptDrop = nil
        view.onDrop = nil
        MacTest.expect(!view.acceptDropURLs([file1]),
                       "drop without a handler is rejected")
        MacTest.expect(!view.acceptDropURLs([folder]),
                       "folder drop without a handler is rejected")
    }
}
