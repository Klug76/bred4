import Bred4Core
import AppKit
import Foundation

/* Random op-stream monkey for the mac edit view. It runs the same op
 * categories as tests/monkey_common.c (typing, editing, movement,
 * selection, BLOCK, paste, undo/redo, scroll, zoom, wrap, resize) through
 * the headless seams, then checks the document invariants and that undo
 * takes every edit back to the bytes loaded from disk. */
@main
struct TestMonkeyMac {
    static func main() {
        let env = ProcessInfo.processInfo.environment
        let ops = max(50, Int(env["BRED4_MONKEY_OPS"] ?? "") ?? 1200)
        let seed = UInt32(env["BRED4_MONKEY_SEED"] ?? "") ?? 0x9E37_79B9
        let only = env["BRED4_MONKEY_CHAIN"]
        if only == nil || only == "base" {
            run(seed: seed, ops: ops, blockChain: false, split: false)
        }
        if only == nil || only == "block" {
            run(seed: seed ^ 0xA5A5_5A5A, ops: max(50, ops / 2),
                blockChain: true, split: false)
        }
        if only == nil || only == "split" {
            run(seed: seed ^ 0x5A5A_A5A5, ops: max(50, ops / 2),
                blockChain: false, split: true)
        }
        MacTest.finish()
    }

    /* MARK: - Rig */

    final class Rig {
        let session: MacSession
        let dir: URL
        let original: [UInt8]
        let views: [EditView]
        let blockChain: Bool
        let trace: Bool
        var rng: UInt32
        var cur = 0
        var vspace = false
        var wrap = false
        var opNo = 0

        init?(seed: UInt32, blockChain: Bool, split: Bool) {
            guard let session = Rig.makeSession() else { return nil }
            self.session = session
            self.dir = Rig.lastDir!
            self.original = Rig.lastOriginal!
            self.blockChain = blockChain
            self.rng = seed
            self.trace = ProcessInfo.processInfo.environment[
                "BRED4_MONKEY_TRACE"] != nil

            guard let first = Rig.makeView(session: session,
                                           state: session.state) else {
                return nil
            }
            if split, let doc = session.doc {
                let state = EditState(doc: doc,
                                      dirtyState: session.state?.sharedDirty
                                          ?? DocumentDirty())
                guard let second = Rig.makeView(session: session,
                                                state: state) else {
                    return nil
                }
                if let firstState = first.state {
                    let vp = second.viewport()
                    _ = state.copyViewFrom(firstState, rows: vp.rows,
                                           cells: vp.cells)
                    second.refreshAfterForeignEdit()
                }
                self.views = [first, second]
            } else {
                self.views = [first]
            }
            if views.count == 2 {
                wire(views[0], to: views[1])
                wire(views[1], to: views[0])
            }
        }

        private static var lastDir: URL?
        private static var lastOriginal: [UInt8]?

        private static func makeSession() -> MacSession? {
            let dir = FileManager.default.temporaryDirectory
                .appendingPathComponent("bred4_monkey_\(UUID().uuidString)",
                                        isDirectory: true)
            try? FileManager.default.createDirectory(
                at: dir, withIntermediateDirectories: true)
            let url = dir.appendingPathComponent("monkey.txt")
            let text = fixture()
            guard let data = text.data(using: .utf8),
                  (try? data.write(to: url)) != nil else { return nil }
            lastDir = dir
            lastOriginal = [UInt8](data)
            return MacSession.open(path: url.path)
        }

        private static func makeView(session: MacSession,
                                     state: EditState?) -> EditView? {
            let view = EditView(
                frame: NSRect(x: 0, y: 0, width: 900, height: 500),
                session: session, state: state, fontSize: 13,
                lineNumbers: true, wordWrap: false)
            view.attach(session: session, state: state)
            view.debugInstallClipboard()
            view.debugFocus(true)
            view.debugResize(width: 900, height: 500)
            return view
        }

        private func wire(_ pane: EditView, to sibling: EditView) {
            pane.state?.onDocNote = { [weak pane, weak sibling] note in
                guard let pane = pane, let sibling = sibling else { return }
                pane.documentDidChange()
                sibling.state?.applyForeignNote(note)
                sibling.refreshAfterForeignEdit()
            }
        }

        func close() {
            for view in views {
                view.debugFocus(false)
                view.stopTimers()
                view.detachSession()
            }
            session.close()
            try? FileManager.default.removeItem(at: dir)
        }

        var view: EditView { views[min(cur, views.count - 1)] }
        var doc: UnsafeMutablePointer<BrdDoc> { session.doc! }

        /* MARK: - RNG */

        func next() -> UInt32 {
            rng ^= rng << 13
            rng ^= rng >> 17
            rng ^= rng << 5
            return rng
        }

        func below(_ bound: Int) -> Int {
            Int(next() % UInt32(max(1, bound)))
        }

        /* MARK: - Op chains */

        func step() {
            opNo += 1
            if views.count > 1, below(6) == 0 {
                cur = 1 - cur
            }
            let roll = below(100)
            if trace {
                let v = view.debugView()
                var hex = ""
                let bytes = brd_doc_line_bytes(doc, v.caret_row)
                if let ptr = bytes.ptr {
                    hex = UnsafeBufferPointer(start: ptr,
                                              count: Int(min(bytes.len, 16)))
                        .map { String(format: "%02X", $0) }
                        .joined(separator: " ")
                }
                print("op \(opNo) roll \(roll) pane \(cur) "
                      + "caret \(v.caret_row):\(v.caret_col) "
                      + "cell \(v.caret_cell) voff \(v.caret_voff) "
                      + "sel \(v.has_selection ? 1 : 0) "
                      + "lines \(doc.pointee.line_count) row [\(hex)]")
            }
            if blockChain {
                opBlock(roll)
            } else {
                opBase(roll)
            }
            if opNo % 25 == 0 || trace {
                _ = checkInvariants("op \(opNo)")
            }
        }

        private func opBase(_ roll: Int) {
            switch roll {
            case 0..<24:
                typeRandom()
            case 24..<27:
                view.debugKey(characters: "\r", keyCode: 36)
            case 27..<29:
                view.debugKey(characters: "\t", keyCode: 48)
            case 29..<36:
                view.debugKey(characters: "\u{7F}", keyCode: 51)
            case 36..<39:
                if below(2) == 0 {
                    view.debugKey(characters: "\u{7F}", keyCode: 51,
                                  option: true)
                } else {
                    view.debugKey(characters: TestMonkeyMac.scalarString(
                        NSDeleteFunctionKey), keyCode: 117, option: true)
                }
            case 39..<49:
                view.debugKey(characters: TestMonkeyMac.scalarString(
                    NSDeleteFunctionKey), keyCode: 117)
            case 49..<61:
                moveKey(shift: below(4) == 0)
            case 61..<65:
                clickRandom()
            case 65..<68:
                wheelRandom()
            case 68..<69:
                view.debugZoom(delta: below(2) == 0 ? 1 : -1)
            case 69..<71:
                if below(2) == 0 {
                    view.debugKey(characters: "a", keyCode: 0, command: true)
                } else {
                    view.debugKey(characters: "\u{1B}", keyCode: 53)
                }
            case 71..<76:
                view.debugKey(characters: "z", keyCode: 6, command: true)
            case 76..<81:
                view.debugKey(characters: "z", keyCode: 6, command: true,
                              shift: true)
            case 81..<82:
                view.debugKey(characters: TestMonkeyMac.scalarString(
                    NSInsertFunctionKey), keyCode: 114)
            case 82..<84:
                view.debugKey(characters: "\u{19}", keyCode: 0)
            case 84..<86:
                blockMoveKey()
            case 86..<87:
                if below(2) == 0 {
                    _ = view.debugCopyText()
                } else {
                    _ = view.debugCut()
                }
            case 87..<88:
                wrap = !wrap
                view.debugSetWrap(wrap)
                view.debugAdvanceMs(60)
            case 88..<89:
                resizeRandom()
            case 89..<91:
                pasteRandom(column: false)
            case 91..<95:
                viewScrollKey()
            case 95..<97:
                vspace = !vspace
                view.debugSetVspace(vspace)
            default:
                editKey()
            }
        }

        private func opBlock(_ roll: Int) {
            switch roll {
            case 0..<10:
                typeRandom()
            case 10..<15:
                view.debugKey(characters: "\r", keyCode: 36)
            case 15..<22:
                view.debugKey(characters: below(2) == 0 ? "\t" : "\u{19}",
                              keyCode: 0)
            case 22..<31:
                randomBlock()
            case 31..<37:
                blockMoveKey()
            case 37..<42:
                randomStreamSelection()
            case 42..<45:
                _ = view.debugCopyText()
            case 45..<47:
                _ = view.debugCut()
            case 47..<53:
                pasteRandom(column: below(2) == 0)
            case 53..<59:
                if below(2) == 0 {
                    view.debugKey(characters: "\u{7F}", keyCode: 51)
                } else {
                    view.debugKey(characters: TestMonkeyMac.scalarString(
                        NSDeleteFunctionKey), keyCode: 117)
                }
            case 59..<66:
                view.debugKey(characters: "z", keyCode: 6, command: true)
            case 66..<70:
                view.debugKey(characters: "z", keyCode: 6, command: true,
                              shift: true)
            case 70..<75:
                clickRandom()
            case 75..<78:
                wheelRandom()
            case 78..<81:
                if below(2) == 0 {
                    view.debugKey(characters: "a", keyCode: 0, command: true)
                } else {
                    view.debugKey(characters: "\u{1B}", keyCode: 53)
                }
            case 81..<86:
                moveKey(shift: below(4) == 0)
            case 86..<88:
                view.debugKey(characters: TestMonkeyMac.scalarString(
                    NSInsertFunctionKey), keyCode: 114)
            case 88..<90:
                vspace = !vspace
                view.debugSetVspace(vspace)
            case 90..<93:
                resizeRandom()
            case 93..<97:
                viewScrollKey()
            default:
                editKey()
            }
        }

        /* MARK: - Op helpers */

        private func typeRandom() {
            for _ in 0..<(1 + below(3)) {
                let cp: UInt32
                switch below(20) {
                case 0..<8: cp = 0x20 + UInt32(below(0x5F))
                case 8..<12: cp = 0x0410 + UInt32(below(0x40))
                case 12..<16: cp = 0x3041 + UInt32(below(0x56))
                case 16..<18: cp = 0x4E00 + UInt32(below(0x2000))
                default: cp = 0x1F300 + UInt32(below(0x100))
                }
                if let scalar = UnicodeScalar(cp) {
                    view.debugType(String(Character(scalar)))
                }
            }
        }

        private func moveKey(shift: Bool) {
            let keys: [Int] = [
                NSLeftArrowFunctionKey, NSRightArrowFunctionKey,
                NSUpArrowFunctionKey, NSDownArrowFunctionKey,
                NSHomeFunctionKey, NSEndFunctionKey,
                NSPageUpFunctionKey, NSPageDownFunctionKey,
            ]
            let key = keys[below(keys.count)]
            view.debugKey(characters: TestMonkeyMac.scalarString(key),
                          keyCode: 0, shift: shift)
        }

        private func blockMoveKey() {
            let keys: [Int] = [
                NSLeftArrowFunctionKey, NSRightArrowFunctionKey,
                NSUpArrowFunctionKey, NSDownArrowFunctionKey,
            ]
            view.debugKey(characters:
                            TestMonkeyMac.scalarString(keys[below(keys.count)]),
                          keyCode: 0, option: true, shift: true)
        }

        private func editKey() {
            let keys: [Int] = [NSDeleteFunctionKey, NSInsertFunctionKey]
            let key = keys[below(keys.count)]
            view.debugKey(characters: TestMonkeyMac.scalarString(key),
                          keyCode: 0)
        }

        private func viewScrollKey() {
            switch below(4) {
            case 0:
                view.debugScroll(dy: below(2) == 0 ? 1 : -1, shift: true)
            case 1:
                view.debugScroll(dy: below(2) == 0 ? 1 : -1, precise: true)
            default:
                view.debugScroll(dy: below(2) == 0 ? 1 : -1)
            }
        }

        private func clickRandom() {
            let lines = max(1, Int(view.debugLineCount()))
            view.debugClickCell(row: below(lines + 4), cell: below(80))
            if below(3) == 0 {
                view.debugDragCell(row: below(lines + 4), cell: below(80))
            }
        }

        private func wheelRandom() {
            switch below(3) {
            case 0:
                view.debugScroll(dy: below(2) == 0 ? 1 : -1)
            case 1:
                view.debugScroll(dy: below(2) == 0 ? 1 : -1, shift: true)
            default:
                view.debugScroll(dy: below(2) == 0 ? 1 : -1, control: true)
            }
        }

        private func resizeRandom() {
            view.debugResize(width: CGFloat(300 + below(900)),
                             height: CGFloat(120 + below(500)))
        }

        private func randomBlock() {
            guard !view.wordWrap else { return }
            let lines = max(1, Int(view.debugLineCount()))
            let r0 = below(lines)
            let r1 = min(lines - 1, r0 + below(4))
            let c0 = below(40)
            let c1 = (r1 > r0 && below(4) == 0)
                ? c0 : c0 + 1 + below(40)
            view.debugSetBlock(anchorRow: Int32(r0), anchorCell: Int32(c0),
                               row: Int32(r1), cell: Int32(c1))
        }

        private func randomStreamSelection() {
            let lines = max(1, Int(view.debugLineCount()))
            var r0 = below(lines)
            var r1 = below(lines)
            if r1 < r0 { swap(&r0, &r1) }
            let c0 = below(Int(brd_doc_line_len(doc, Int32(r0))) + 1)
            let c1 = below(Int(brd_doc_line_len(doc, Int32(r1))) + 1)
            view.debugSetSelection(anchorRow: Int32(r0),
                                   anchorCol: Int32(c0),
                                   caretRow: Int32(r1),
                                   caretCol: Int32(c1))
        }

        private func pasteRandom(column: Bool) {
            let clip = randomClip()
            if trace {
                let v = view.debugView()
                print("  paste column=\(column) overwrite="
                      + "\(view.state?.overwriteEnabled ?? false) "
                      + "caret=\(v.caret_row):\(v.caret_col) "
                      + "clip=\(clip.debugDescription)")
            }
            view.debugPaste(clip, column: column)
            if trace {
                let v = view.debugView()
                print("  paste end caret=\(v.caret_row):\(v.caret_col) "
                      + "lines=\(doc.pointee.line_count)")
            }
        }

        private func randomClip() -> String {
            var lines: [String] = []
            for _ in 0..<(1 + below(4)) {
                let indent = String(repeating: below(2) == 0 ? " " : "\t",
                                    count: below(4))
                let body = String(Character(UnicodeScalar(
                    0x41 + UInt32(below(26)))!))
                lines.append(indent + body)
            }
            var text = lines.joined(separator: "\n")
            if below(2) == 0 { text += "\n" }
            return text
        }

        /* MARK: - Verification */

        func checkInvariants(_ label: String) -> Bool {
            var ok = true
            for (pane, view) in views.enumerated() {
                let v = view.debugView()
                let lines = doc.pointee.line_count
                func fail(_ why: String) {
                    print("monkey \(label): pane \(pane): \(why)")
                    ok = false
                }
                if lines < 1 { fail("no lines"); continue }
                if v.caret_row < 0 || v.caret_row >= lines {
                    fail("caret row outside the document")
                    continue
                }
                if v.caret_col < 0
                    || v.caret_col > Int32(brd_doc_line_len(doc, v.caret_row)) {
                    fail("caret column outside the line")
                }
                if v.has_selection && v.sel_mode != BRD_SEL_STREAM
                    && v.sel_mode != BRD_SEL_BLOCK {
                    fail("unknown selection mode")
                }
                if v.has_selection && v.sel_mode == BRD_SEL_STREAM {
                    if v.sel_row0 < 0 || v.sel_row1 < v.sel_row0
                        || v.sel_row1 >= lines {
                        fail("selection rows out of range")
                    } else if v.sel_col0 < 0
                        || v.sel_col0 > Int32(brd_doc_line_len(doc,
                                                               v.sel_row0))
                        || v.sel_col1 < 0
                        || v.sel_col1 > Int32(brd_doc_line_len(doc,
                                                               v.sel_row1)) {
                        fail("selection columns out of range")
                    }
                }
                if v.has_selection && v.sel_mode == BRD_SEL_BLOCK {
                    if v.wrap { fail("BLOCK selection under wrap") }
                    if v.blk_r0 < 0 || v.blk_r1 < v.blk_r0
                        || v.blk_r1 >= lines {
                        fail("block rows out of range")
                    }
                    if v.blk_c0 < 0 || v.blk_c1 < v.blk_c0 {
                        fail("block cells incoherent")
                    }
                    if v.caret_cell < 0 { fail("block caret cell unset") }
                }
                if v.wrap {
                    let info = view.debugWrapInfo()
                    if info.width < 1 || info.rows < Int(lines)
                        || info.caretVisual < 0
                        || info.caretVisual >= info.rows {
                        fail("wrap layout incoherent")
                    }
                }
                if v.caret_row >= 0 && v.caret_row < lines
                    && brd_doc_snap_col(doc, v.caret_row,
                                        UInt32(v.caret_col))
                        != UInt32(v.caret_col) {
                    fail("caret is not on a cluster boundary")
                }
                if v.has_selection && v.sel_mode == BRD_SEL_STREAM
                    && v.sel_row0 >= 0 && v.sel_row1 < lines {
                    if brd_doc_snap_col(doc, v.sel_row0, UInt32(v.sel_col0))
                            != UInt32(v.sel_col0)
                        || brd_doc_snap_col(doc, v.sel_row1,
                                            UInt32(v.sel_col1))
                            != UInt32(v.sel_col1) {
                        fail("selection edge is not a cluster boundary")
                    }
                }
            }
            let last = doc.pointee.line_count - 1
            if last < 0 || brd_doc_line(doc, last).pointee.eol != 0 {
                print("monkey \(label): final line has an EOL")
                ok = false
            }
            if ok && !checkTextValid(label) { ok = false }
            return ok
        }

        private func checkTextValid(_ label: String) -> Bool {
            for row in 0..<doc.pointee.line_count {
                let bytes = brd_doc_line_bytes(doc, row)
                guard let ptr = bytes.ptr, bytes.len > 0 else { continue }
                var audit = BrdTextAudit()
                if !brd_sesc_audit(ptr, Int(bytes.len), &audit) {
                    let hex = UnsafeBufferPointer(start: ptr,
                                                  count: Int(bytes.len))
                        .map { String(format: "%02X", $0) }
                        .joined(separator: " ")
                    print("monkey \(label): invalid text row \(row) "
                          + "off \(audit.bad_off): \(hex)")
                    return false
                }
            }
            return true
        }

        func undoAllAndCompare() -> Bool {
            guard let state = views[0].state else { return false }
            var guardCount = 0
            while state.undo() {
                guardCount += 1
                if guardCount > 1_000_000 { return false }
            }
            let got = TestMonkeyMac.docBytes(doc)
            if got != original {
                print("monkey: undo-to-file mismatch (got \(got.count) "
                      + "bytes, want \(original.count))")
                let limit = min(got.count, original.count)
                for i in 0..<limit where got[i] != original[i] {
                    print("monkey: first diff at byte \(i): "
                          + "\(got[i]) != \(original[i])")
                    break
                }
                return false
            }
            return !state.canUndo && !state.dirty
        }
    }

    /* MARK: - Fixture and helpers */

    private static func fixture() -> String {
        var lines: [String] = []
        for i in 0..<24 {
            switch i % 6 {
            case 0: lines.append("line \(i) alpha beta gamma")
            case 1: lines.append("    indented \(i) with spaces")
            case 2: lines.append("\tTAB \(i) таб")
            case 3: lines.append("кириллица \(i) строка")
            case 4: lines.append("CJK \(i) 日本語テキスト")
            default: lines.append("emoji \(i) 🚀🎉 and more")
            }
        }
        return lines.joined(separator: "\n") + "\n"
    }

    private static func scalarString(_ value: Int) -> String {
        guard let scalar = UnicodeScalar(value) else { return "" }
        return String(Character(scalar))
    }

    private static func docBytes(_ doc: UnsafeMutablePointer<BrdDoc>) -> [UInt8] {
        let last = doc.pointee.line_count - 1
        guard last >= 0 else { return [] }
        var len: UInt32 = 0
        guard let ptr = brd_doc_get_text_range(
            doc, 0, 0, last, Int32(brd_doc_line_len(doc, last)), &len),
              len > 0 else { return [] }
        defer { free(ptr) }
        return Array(UnsafeBufferPointer(start: ptr, count: Int(len)))
    }

    private static func run(seed: UInt32, ops: Int, blockChain: Bool,
                            split: Bool) {
        guard let rig = Rig(seed: seed, blockChain: blockChain,
                            split: split) else {
            MacTest.expect(false, "monkey rig (seed \(seed))")
            return
        }
        defer { rig.close() }
        for _ in 0..<ops {
            rig.step()
            if rig.opNo % 100 == 0 {
                rig.view.debugAdvanceMs(30)
            }
        }
        rig.view.debugAdvanceMs(200)
        let label = blockChain ? "block" : (split ? "split" : "base")
        MacTest.expect(rig.checkInvariants("\(label) final"),
                       "\(label): invariants after \(ops) ops")
        MacTest.expect(rig.undoAllAndCompare(),
                       "\(label): undo restores the loaded bytes")
    }
}
