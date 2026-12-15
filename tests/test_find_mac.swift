import Bred4Core
import Foundation

/* Headless find/replace tests: the shared enumeration drives next,
 * previous, the N-of-M counter and replace-all; no NSApplication. */
@main
struct TestFindMac {
    static func main() {
        testNavigation()
        testNavigationRefreshesStaleMatches()
        testCaseAndWord()
        testOptionsBatch()
        testReplaceOne()
        testReplaceAll()
        testReplaceMultiline()
        testCollectFailureShowsUnknown()
        testMultiLinePattern()
        testFindInSelection()
        MacTest.finish()
    }

    private static func withDoc(_ text: String, _ body: (UnsafeMutablePointer<BrdDoc>) -> Void) {
        guard let pool = flo_pool_create(64, posix_vmem_ops()) else {
            MacTest.expect(false, "fixture pool")
            return
        }
        defer { flo_pool_destroy(pool) }

        let bytes = Array(text.utf8)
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

    private static func testNavigation() {
        withDoc("foo bar foo\nFOO foo") { doc in
            let state = EditState(doc: doc)
            let find = FindController(state: state)
            find.query = "foo"
            MacTest.expectEq(find.matches.count, 4, "collect finds every match")
            MacTest.expectEq(find.total, 4, "collect counts the document")
            MacTest.expectEq(find.rank, 0, "no current hit before navigation")

            MacTest.expect(find.next(), "next finds the first match")
            MacTest.expectEq(find.current?.row, Int32(0), "first match row")
            MacTest.expectEq(find.current?.col, UInt32(0), "first match col")
            MacTest.expectEq(find.rank, 1, "first match rank")
            MacTest.expectEq(state.view.sel_col0, Int32(0), "selection starts at the match")
            MacTest.expectEq(state.view.sel_col1, Int32(3), "selection covers the match")
            MacTest.expectEq(state.view.caret_col, Int32(3), "forward caret at the match end")

            MacTest.expect(find.next(), "second match")
            MacTest.expectEq(find.current?.col, UInt32(8), "second match col")
            MacTest.expectEq(find.rank, 2, "second match rank")
            MacTest.expect(find.next(), "third match")
            MacTest.expectEq(find.current?.row, Int32(1), "third match row")
            MacTest.expectEq(find.current?.col, UInt32(0), "third match col")
            MacTest.expect(find.next(), "fourth match")
            MacTest.expectEq(find.current?.col, UInt32(4), "fourth match col")
            MacTest.expectEq(find.rank, 4, "fourth match rank")
            MacTest.expect(find.next(), "next wraps")
            MacTest.expectEq(find.current?.row, Int32(0), "wrap returns to the first row")
            MacTest.expectEq(find.rank, 1, "wrap returns to rank 1")

            MacTest.expect(find.previous(), "previous wraps backwards")
            MacTest.expectEq(find.current?.row, Int32(1), "previous lands on the last row")
            MacTest.expectEq(find.current?.col, UInt32(4), "previous lands on the last match")
            MacTest.expectEq(find.rank, 4, "previous rank")
            MacTest.expectEq(state.view.caret_col, Int32(4),
                             "backward caret at the match start")
            MacTest.expectEq(find.status, "4 of 4", "status shows rank and total")
        }
    }

    /* Navigation reuses the highlight list while the document is unchanged;
     * an edit the panel has not seen yet must still refresh it. */
    private static func testNavigationRefreshesStaleMatches() {
        withDoc("foo foo foo\nfoo") { doc in
            let state = EditState(doc: doc)
            let find = FindController(state: state)
            find.query = "foo"
            MacTest.expectEq(find.matches.count, 4, "initial collect")
            MacTest.expect(find.next(), "first hit")
            MacTest.expectEq(find.matches.count, 4, "navigation keeps the list")
            MacTest.expectEq(find.total, 4, "navigation keeps the total")

            var ei = BrdEditInfo()
            var row: Int32 = 0
            var col: Int32 = 0
            let added: [UInt8] = Array("foo ".utf8)
            let inserted = added.withUnsafeBufferPointer { bp in
                brd_doc_insert_bytes(doc, 1, 0, bp.baseAddress,
                                     UInt32(bp.count), &ei, &row, &col)
            }
            MacTest.expect(inserted, "fixture edit")

            MacTest.expect(find.next(), "next after an unseen edit")
            MacTest.expectEq(find.total, 5, "stale list recollects by version")
            MacTest.expectEq(find.matches.count, 5, "highlights follow the edit")
        }
    }

    private static func testCaseAndWord() {
        withDoc("foo foobar FOO\nfoo") { doc in
            let state = EditState(doc: doc)
            let find = FindController(state: state)
            find.query = "foo"
            MacTest.expectEq(find.total, 4, "caseless total")

            find.matchCase = true
            MacTest.expectEq(find.total, 3, "case-sensitive total drops FOO")

            find.wholeWord = true
            MacTest.expectEq(find.total, 2, "whole word drops the foobar prefix")

            find.matchCase = false
            MacTest.expectEq(find.total, 3, "caseless whole word keeps FOO")

            find.wholeWord = false
            find.query = "missing"
            MacTest.expectEq(find.total, 0, "absent query")
            MacTest.expect(!find.next(), "absent query finds nothing")
            MacTest.expectEq(find.status, "No results", "absent query status")
        }
    }

    /* One options change is one collect; direct setters keep their own
     * rebuild for the existing tests. */
    private static func testOptionsBatch() {
        withDoc("foo FOO foobar\nfoo") { doc in
            let state = EditState(doc: doc)
            let find = FindController(state: state)
            find.query = "foo"
            let base = find.collectCount
            find.setOptions(matchCase: true, wholeWord: true)
            MacTest.expectEq(find.collectCount - base, 1,
                             "batched options collect once")
            MacTest.expectEq(find.total, 2, "batched options total")
            let after = find.collectCount
            find.matchCase = false
            find.wholeWord = false
            MacTest.expectEq(find.collectCount - after, 2,
                             "direct setters still collect per change")
            MacTest.expectEq(find.total, 4,
                             "direct setters restore the broad total")
        }
    }

    private static func testReplaceOne() {
        withDoc("foo bar foo") { doc in
            let state = EditState(doc: doc)
            let find = FindController(state: state)
            find.query = "foo"
            MacTest.expect(find.next(), "replace fixture hit")
            MacTest.expect(find.replaceCurrent(with: "X"), "replace the first match")
            MacTest.expectEq(line(doc, 0), "X bar foo", "first replacement")
            MacTest.expectEq(find.total, 1, "one match remains")
            MacTest.expectEq(state.view.caret_col, Int32(1),
                             "caret follows the replacement")
            MacTest.expect(state.dirty, "replacement dirties the document")

            MacTest.expect(find.next(), "find the remaining match")
            MacTest.expect(find.replaceCurrent(with: ""), "delete the remaining match")
            MacTest.expectEq(line(doc, 0), "X bar ", "empty replacement deletes")
            MacTest.expectEq(find.total, 0, "no matches after replace")
            MacTest.expectEq(find.status, "No results", "empty result status")

            MacTest.expect(state.undo(), "undo the deletion")
            MacTest.expectEq(line(doc, 0), "X bar foo", "undo restores one replacement")
            MacTest.expect(state.undo(), "undo the replacement")
            MacTest.expectEq(line(doc, 0), "foo bar foo", "undo restores the fixture")
            MacTest.expect(state.dirty,
                           "undo before the first save keeps dirty (win rule)")

            MacTest.expect(find.replaceCurrent(with: "a\rb") == false,
                           "CR replacement is rejected")
            MacTest.expectEq(line(doc, 0), "foo bar foo",
                             "rejected replacement leaves the text intact")
        }
    }

    private static func testReplaceAll() {
        withDoc("foo FOO\nfoo") { doc in
            let state = EditState(doc: doc)
            let find = FindController(state: state)
            find.query = "foo"
            MacTest.expectEq(find.replaceAll(with: "z"), 3, "replace-all count")
            MacTest.expectEq(line(doc, 0), "z z", "replace-all first line")
            MacTest.expectEq(line(doc, 1), "z", "replace-all second line")
            MacTest.expectEq(find.total, 0, "replace-all clears matches")
            MacTest.expect(state.undo(), "replace-all is one history entry")
            MacTest.expectEq(line(doc, 0), "foo FOO", "undo restores the first line")
            MacTest.expectEq(line(doc, 1), "foo", "undo restores the second line")

            MacTest.expect(find.replaceAll(with: "a\rb") == -1,
                           "CR replacement-all is rejected")
            MacTest.expectEq(line(doc, 0), "foo FOO", "rejected replace-all changes nothing")

            find.matchCase = true
            find.query = "FOO"
            MacTest.expectEq(find.replaceAll(with: "я"), 1,
                             "replace-all uses sanitized UTF-8")
            MacTest.expectEq(line(doc, 0), "foo я", "cyrillic replacement")
        }
    }

    private static func testReplaceMultiline() {
        withDoc("foo bar foo\nfoo") { doc in
            let state = EditState(doc: doc)
            let find = FindController(state: state)
            find.query = "foo"
            MacTest.expectEq(find.replaceAll(with: "X\\nY"), 3,
                             "multi-line replace-all count")
            MacTest.expectEq(Int(doc.pointee.line_count), 5,
                             "replace-all grows the line count")
            MacTest.expectEq(line(doc, 0), "X", "split head")
            MacTest.expectEq(line(doc, 1), "Y bar X", "split middle")
            MacTest.expectEq(line(doc, 2), "Y", "split tail")
            MacTest.expectEq(line(doc, 3), "X", "second row head")
            MacTest.expectEq(line(doc, 4), "Y", "second row tail")
            MacTest.expectEq(find.total, 0, "no matches after replace")

            MacTest.expect(state.undo(), "multi-line replace is one undo")
            MacTest.expectEq(Int(doc.pointee.line_count), 2,
                             "undo restores the line count")
            MacTest.expectEq(line(doc, 0), "foo bar foo", "undo row 0")
            MacTest.expectEq(line(doc, 1), "foo", "undo row 1")

            MacTest.expect(find.replaceAll(with: "a\rb") == -1,
                           "CR replacement is rejected")
        }

        withDoc("foo bar") { doc in
            let state = EditState(doc: doc)
            let find = FindController(state: state)
            find.query = "foo"
            MacTest.expect(find.next(), "replace-one fixture hit")
            MacTest.expect(find.replaceCurrent(with: "a\\nb"),
                           "multi-line replace one")
            MacTest.expectEq(line(doc, 0), "a", "replace-one split head")
            MacTest.expectEq(line(doc, 1), "b bar", "replace-one split tail")
            MacTest.expectEq(find.total, 0, "replace-one clears matches")
            MacTest.expect(state.undo(), "replace-one is one undo")
            MacTest.expectEq(line(doc, 0), "foo bar", "replace-one undo")
        }
    }

    /* An OOM in the match collection is "unknown", not "no matches". */
    private static func testCollectFailureShowsUnknown() {
        withDoc("foo bar foo\nFOO foo") { doc in
            let state = EditState(doc: doc)
            let find = FindController(state: state)
            find.query = "foo"
            MacTest.expectEq(find.status, "0 of 4", "counted status")

            brd_search_debug_fail_collect_once()
            find.invalidate()
            MacTest.expectEq(find.status, "\u{2014}", "collect OOM is unknown")

            find.invalidate()
            MacTest.expectEq(find.status, "0 of 4",
                             "the failure seam is one-shot")

            brd_search_debug_fail_collect_once()
            MacTest.expect(find.replaceAll(with: "z") == -3,
                           "replace-all reports a failed collect")
            MacTest.expect(find.replaceFailure == .editFailed,
                           "replace-all failure reason")
            MacTest.expectEq(line(doc, 0), "foo bar foo",
                             "failed replace-all changes nothing")
        }
    }

    /* A pattern with "\n" (typed as the two visible characters) matches
     * across line breaks; navigation selects the whole span. Replace is
     * refused: a spanning match needs its own core op. */
    private static func testMultiLinePattern() {
        withDoc("foo\nbar\nkeep\nfoo\nbar") { doc in
            let state = EditState(doc: doc)
            let find = FindController(state: state)
            find.query = "foo\\nbar"
            MacTest.expectEq(find.total, 2, "multi-line pattern total")
            MacTest.expectEq(find.matches.count, 2, "multi-line highlight count")

            MacTest.expect(find.next(), "first multi-line hit")
            MacTest.expectEq(find.current?.row, Int32(0), "hit starts on row 0")
            MacTest.expectEq(find.current?.end_row, Int32(1), "hit ends on row 1")
            MacTest.expectEq(find.current?.end_col, UInt32(3), "hit covers bar")
            MacTest.expectEq(state.view.sel_row0, Int32(0), "selection start row")
            MacTest.expectEq(state.view.sel_row1, Int32(1), "selection end row")
            MacTest.expectEq(state.view.sel_col1, Int32(3), "selection end col")
            MacTest.expectEq(state.view.caret_row, Int32(1), "caret end row")
            MacTest.expectEq(state.view.caret_col, Int32(3), "caret end col")

            MacTest.expect(find.next(), "second multi-line hit")
            MacTest.expectEq(find.current?.row, Int32(3), "second hit row")
            MacTest.expectEq(find.rank, 2, "second hit rank")

            MacTest.expect(find.next(), "multi-line next wraps")
            MacTest.expectEq(find.rank, 1, "wrap rank")
            MacTest.expectEq(find.status, "1 of 2", "status counts spans")

            /* a real LF in the query means the same thing */
            find.query = "foo\nbar"
            MacTest.expectEq(find.total, 2, "real LF query total")

            let version = doc.pointee.content_version
            MacTest.expect(find.next(), "hit before replace")
            MacTest.expect(find.replaceCurrent(with: "X") == false,
                           "replace refuses a spanning match")
            MacTest.expectEq(find.replaceFailure, .multiLineMatch,
                             "replace failure is reported")
            MacTest.expectEq(doc.pointee.content_version, version,
                             "refused replace leaves the document alone")

            MacTest.expectEq(find.replaceAll(with: "X"), -2,
                             "replace-all refuses spanning matches")
            MacTest.expectEq(doc.pointee.content_version, version,
                             "refused replace-all leaves the document alone")
            MacTest.expectEq(line(doc, 0), "foo", "row 0 untouched")
            MacTest.expectEq(line(doc, 1), "bar", "row 1 untouched")
        }

        /* The core reveals the hit itself, not just the caret: a viewport
         * scrolled to the end comes back to the spanning match. */
        withDoc("foo\nbar\nkeep\nkeep\nkeep\nkeep\nkeep\nfoo\nbar") { doc in
            let state = EditState(doc: doc)
            let find = FindController(state: state)
            find.query = "foo\\nbar"
            state.finishCaret(rows: 2, cells: 20)
            state.setScroll(vScroll: 7, hScroll: 0)
            MacTest.expect(find.next(), "reveal fixture hit")
            let top = Int(state.view.v_scroll)
            let visual = state.caretVisualRow()
            MacTest.expect(visual >= top && visual < top + 2,
                           "find reveals the match")
        }
    }

    private static func testFindInSelection() {
        withDoc("foo bar\nfoo x\nfoo") { doc in
            let state = EditState(doc: doc)
            let find = FindController(state: state)
            find.query = "foo"
            MacTest.expectEq(find.total, 3, "whole document total")

            state.view.has_selection = true
            state.view.sel_mode = BRD_SEL_STREAM
            state.view.sel_row0 = 0
            state.view.sel_col0 = 0
            state.view.sel_row1 = 1
            state.view.sel_col1 = 5
            state.view.caret_row = 0
            state.view.caret_col = 0
            var range = BrdFindRange()
            range.active = true
            range.row0 = 0
            range.col0 = 0
            range.row1 = 1
            range.col1 = 5
            find.setFindRange(range)
            MacTest.expectEq(find.total, 2, "selection total")

            MacTest.expect(find.next(), "first match in selection")
            MacTest.expectEq(find.current?.row, 0, "first match row")
            MacTest.expectEq(find.current?.col, 0, "first match col")
            MacTest.expect(find.next(), "second match in selection")
            MacTest.expectEq(find.current?.row, 1, "second match row")
            MacTest.expect(find.next(), "wrap stays in the selection")
            MacTest.expectEq(find.current?.row, 0, "wrap returns to the first row")
            MacTest.expectEq(find.rank, 1, "wrap rank")

            MacTest.expectEq(find.replaceAll(with: "Z"), 2,
                             "replace-all uses the range")
            MacTest.expectEq(line(doc, 0), "Z bar", "row 0 replaced")
            MacTest.expectEq(line(doc, 1), "Z x", "row 1 replaced")
            MacTest.expectEq(line(doc, 2), "foo", "row 2 is outside the selection")
            MacTest.expect(state.undo(), "replace-all in selection is one undo")

            find.clearFindRange()
            MacTest.expectEq(find.total, 3,
                             "dropping the range searches the whole document")
        }
    }
}
