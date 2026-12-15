import Bred4Core
import Foundation

/* IME composition over the document. Marked text is real document text
 * inside one undo group: layout, wrap, scans and the split sibling see it
 * exactly like typed text, and commit turns the composition into a single
 * history record. The input client's coordinate space is document byte
 * offsets; the anchor cache keeps the row walk local to the cursor. */
extension EditState {
    /* MARK: - Marked text */

    var hasMarkedText: Bool { markedText != nil }

    /* First call starts the group and may consume a stream selection or an
     * input-method replacement range; later calls replace the marked range
     * in place. Empty text cancels. */
    @discardableResult
    func setMarkedText(_ text: String, replacing range: NSRange? = nil) -> Bool {
        if text.isEmpty { return cancelMarkedText() }
        if markedText != nil { return replaceMarkedText(with: text) }

        if view.sel_mode == BRD_SEL_BLOCK { dropBlock() }
        var replaced: (row0: Int32, col0: Int32, row1: Int32, col1: Int32)?
        if let range, range.location != NSNotFound, range.location >= 0,
           range.length >= 0 {
            let total = Int(brd_doc_text_bytes(doc))
            let (start, end) = Self.clampedByteRange(range, total: total)
            if let p0 = bytePosition(atByteOffset: start),
               let p1 = bytePosition(atByteOffset: end) {
                /* The IME range is byte-based; snap both ends onto cluster
                 * boundaries so a mid-cluster range cannot cut a glyph. */
                let c0 = brd_doc_snap_col(doc, p0.row, UInt32(max(0, p0.col)))
                let c1 = brd_doc_snap_col(doc, p1.row, UInt32(max(0, p1.col)))
                replaced = (p0.row, Int32(min(c0, UInt32(Int32.max))),
                            p1.row, Int32(min(c1, UInt32(Int32.max))))
            }
        }

        var startRow: Int32
        var startCol: Int32
        compositionMark = brd_doc_history_pos(doc)
        openGroup()
        if let r = replaced {
            brd_view_clear_selection(&core.pointee.view)
            if r.row1 > r.row0 || r.col1 > r.col0 {
                var del = BrdEditInfo()
                guard coreEdit({
                    brd_doc_delete_range(doc, r.row0, r.col0,
                                         r.row1, r.col1, &del)
                }) else {
                    closeReplaceGroup()
                    return false
                }
                noteEdit(del)
            }
            setCaret(row: r.row0, col: UInt32(max(0, r.col0)),
                     updateGoal: true)
            startRow = view.caret_row
            startCol = view.caret_col
        } else {
            if view.has_selection {
                var del = BrdEditInfo()
                guard deleteSelectionRaw(&del) else {
                    closeReplaceGroup()
                    return false
                }
            }
            startRow = view.caret_row
            startCol = view.caret_col
        }
        guard materializeVirtualPad() else {
            closeReplaceGroup()
            return false
        }
        let base = byteOffset(row: startRow, col: 0)
        _ = composeInsert(text)
        markedText = MarkedTextRange(row0: startRow, col0: startCol,
                                     row1: view.caret_row,
                                     col1: view.caret_col, base: base)
        seedTextAnchor(row: startRow, byte: base)
        return true
    }

    /* The input method commits its string: replace the marked range with
     * it and close the group. A no-op rewrite still ends the composition. */
    @discardableResult
    func commitMarkedText(_ text: String) -> Bool {
        guard let range = markedText else { return insertText(text) }
        let changed: Bool
        if text.isEmpty {
            changed = deleteMarkedRange(range)
        } else if markedTextMatches(text, range: range) {
            changed = false
        } else {
            changed = replaceMarkedText(with: text)
        }
        markedText = nil
        closeReplaceGroup()
        seedTextAnchor(row: range.row0, byte: range.base)
        return changed
    }

    /* Drop the marking but keep the text (dead key resolved, focus loss). */
    func unmarkText() {
        guard let range = markedText else { return }
        markedText = nil
        closeReplaceGroup()
        seedTextAnchor(row: range.row0, byte: range.base)
    }

    /* Canceling reverts the whole composition group: the marked text and
     * any text the marking replaced (a stream selection) come back, and
     * the group is dropped from history instead of leaving a net-zero
     * undo entry (or a redoable canceled composition). */
    @discardableResult
    func cancelMarkedText() -> Bool {
        guard let range = markedText else { return false }
        let mark = compositionMark
        markedText = nil
        closeReplaceGroup()
        if brd_doc_history_pos(doc) > mark && undo() {
            brd_doc_discard_redo(doc)
            seedTextAnchor(row: range.row0, byte: range.base)
            return true
        }
        let changed = deleteMarkedRange(range)
        seedTextAnchor(row: range.row0, byte: range.base)
        return changed
    }

    /* NSTextInputClient replacementRange outside a composition
     * (autocorrect, dictation): replace the byte range and insert the text
     * as one undo group. The text goes through composeInsert because
     * insertText's newline/Tab commands close the outer group. */
    /* Clamp an input-method byte range without overflowing Int: the length
     * is bounded by the remaining bytes before it is added. */
    private static func clampedByteRange(_ range: NSRange,
                                         total: Int) -> (start: Int, end: Int) {
        let start = min(max(0, range.location), total)
        let end = start + min(range.length, total - start)
        return (start, end)
    }

    @discardableResult
    func replaceText(byteRange range: NSRange, with text: String) -> Bool {
        guard range.location != NSNotFound, range.location >= 0,
              range.length >= 0 else { return insertText(text) }
        let total = Int(brd_doc_text_bytes(doc))
        let (start, end) = Self.clampedByteRange(range, total: total)
        guard start < end else {
            if let pos = bytePosition(atByteOffset: start) {
                setCaret(row: pos.row, col: UInt32(max(0, pos.col)),
                         updateGoal: true)
                brd_view_clear_selection(&core.pointee.view)
            }
            return insertText(text)
        }
        guard let p0 = bytePosition(atByteOffset: start),
              let p1 = bytePosition(atByteOffset: end) else {
            return insertText(text)
        }
        if view.sel_mode == BRD_SEL_BLOCK { dropBlock() }
        openGroup()
        var del = BrdEditInfo()
        guard coreEdit({
            brd_doc_delete_range(doc, p0.row, p0.col, p1.row, p1.col, &del)
        }) else {
            closeReplaceGroup()
            return false
        }
        setCaret(row: p0.row, col: UInt32(max(0, p0.col)), updateGoal: true)
        brd_view_clear_selection(&core.pointee.view)
        noteEdit(del)
        _ = composeInsert(text)
        closeReplaceGroup()
        return true
    }

    private func replaceMarkedText(with text: String) -> Bool {
        guard let range = markedText else { return false }
        guard deleteMarkedRange(range) else { return false }
        _ = composeInsert(text)
        markedText = MarkedTextRange(row0: range.row0, col0: range.col0,
                                     row1: view.caret_row,
                                     col1: view.caret_col, base: range.base)
        seedTextAnchor(row: range.row0, byte: range.base)
        return true
    }

    /* Composed text is inserted with the low-level primitives only: the
     * outer undo group must stay open across line breaks and tabs (the
     * EditState commands manage their own groups and would close it). */
    private func composeInsert(_ text: String) -> Bool {
        var changed = false
        var chunk: [UInt8] = []
        var lastWasCR = false

        func flush() -> Bool {
            guard !chunk.isEmpty else { return false }
            defer { chunk.removeAll(keepingCapacity: true) }
            var ei = BrdEditInfo()
            var newRow = view.caret_row
            var newCol = view.caret_col
            let ok = chunk.withUnsafeBufferPointer { bp in
                coreEdit {
                    brd_doc_insert_external_bytes(doc, view.caret_row,
                                                  view.caret_col,
                                                  bp.baseAddress,
                                                  UInt32(bp.count), &ei,
                                                  &newRow, &newCol)
                }
            }
            guard ok else { return false }
            setCaret(row: newRow, col: UInt32(max(0, newCol)),
                     updateGoal: true)
            brd_view_clear_selection(&core.pointee.view)
            noteEdit(ei)
            return true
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
                var ei = BrdEditInfo()
                var newRow = view.caret_row
                var newCol = view.caret_col
                if coreEdit({
                    brd_doc_enter(doc, view.caret_row, view.caret_col,
                                  &ei, &newRow, &newCol)
                }) {
                    setCaret(row: newRow, col: UInt32(max(0, newCol)),
                             updateGoal: true)
                    brd_view_clear_selection(&core.pointee.view)
                    noteEdit(ei)
                    changed = true
                }
            case 0x09:
                changed = flush() || changed
                let tab = max(1, Int(tabSize))
                let stop = (Int(caretCell()) / tab + 1) * tab
                let count = max(1, stop - Int(caretCell()))
                chunk.append(contentsOf: [UInt8](repeating: 0x20, count: count))
            case 0x00...0x1F, 0x7F:
                continue
            default:
                chunk.append(contentsOf: String(scalar).utf8)
            }
        }
        changed = flush() || changed
        return changed
    }

    /* A virtual caret materializes its padding as real spaces inside the
     * marked range, so cancelling the composition removes them too. */
    private func materializeVirtualPad() -> Bool {
        let pad = virtualPad()
        guard pad > 0 else { return true }
        let spaces = [UInt8](repeating: 0x20, count: pad)
        var ei = BrdEditInfo()
        var newRow = view.caret_row
        var newCol = view.caret_col
        let ok = spaces.withUnsafeBufferPointer { bp in
            coreEdit {
                brd_doc_insert_bytes(doc, view.caret_row,
                                     max(0, view.caret_col),
                                     bp.baseAddress, UInt32(bp.count), &ei,
                                     &newRow, &newCol)
            }
        }
        guard ok else { return false }
        setCaret(row: newRow, col: UInt32(max(0, newCol)), updateGoal: true)
        brd_view_clear_selection(&core.pointee.view)
        noteEdit(ei)
        return true
    }

    /* Deletes the marked bytes and parks the caret at their start. The
     * selection (if any) was consumed at composition start. */
    private func deleteMarkedRange(_ range: MarkedTextRange) -> Bool {
        brd_view_clear_selection(&core.pointee.view)
        setCaret(row: range.row0, col: UInt32(max(0, range.col0)),
                 updateGoal: true)
        if range.row0 == range.row1 && range.col1 <= range.col0 {
            return true
        }
        var ei = BrdEditInfo()
        guard coreEdit({
            brd_doc_delete_range(doc, range.row0, range.col0,
                                 range.row1, range.col1, &ei)
        }) else {
            return false
        }
        setCaret(row: range.row0, col: UInt32(max(0, range.col0)),
                 updateGoal: true)
        noteEdit(ei)
        return true
    }

    private func markedTextMatches(_ text: String, range: MarkedTextRange) -> Bool {
        guard range.row0 == range.row1 else { return false }
        let bytes = brd_doc_line_bytes(doc, range.row0)
        guard let ptr = bytes.ptr, range.col0 >= 0,
              range.col1 >= range.col0,
              range.col1 <= Int32(bytes.len) else { return false }
        let len = Int(range.col1 - range.col0)
        let current = String(decoding: UnsafeBufferPointer(
            start: ptr + Int(range.col0), count: len), as: UTF8.self)
        return current == text
    }

    /* MARK: - Byte coordinates (NSTextInputClient space) */

    private static let eolCRLF: UInt8 = 3
    private static let substringCap = 4096

    private func eolByteWidth(row: Int32) -> Int {
        let eol = brd_doc_line(doc, row).pointee.eol
        switch eol {
        case 1, 2: return 1
        case Self.eolCRLF: return 2
        default: return 0
        }
    }

    private func syncTextAnchor() {
        let version = doc.pointee.content_version
        if textAnchorVersion != version {
            textAnchorRow = 0
            textAnchorByte = 0
            textAnchorVersion = version
        }
    }

    func seedTextAnchor(row: Int32, byte: Int) {
        textAnchorRow = row
        textAnchorByte = byte
        textAnchorVersion = doc.pointee.content_version
    }

    func byteOffset(row: Int32, col: Int32) -> Int {
        syncTextAnchor()
        let last = max(0, lineCount - 1)
        let target = min(max(0, row), last)
        var r = textAnchorRow
        var base = textAnchorByte
        while r < target {
            base += Int(brd_doc_line_len(doc, r)) + eolByteWidth(row: r)
            r += 1
        }
        while r > target {
            r -= 1
            base -= Int(brd_doc_line_len(doc, r)) + eolByteWidth(row: r)
        }
        textAnchorRow = r
        textAnchorByte = base
        let len = Int(brd_doc_line_len(doc, target))
        return base + min(max(0, Int(col)), len)
    }

    func bytePosition(atByteOffset offset: Int) -> (row: Int32, col: Int32)? {
        guard offset >= 0 else { return nil }
        let total = Int(brd_doc_text_bytes(doc))
        let target = min(offset, total)
        syncTextAnchor()
        var row = textAnchorRow
        var base = textAnchorByte
        if target < base {
            row = 0
            base = 0
        }
        let last = max(0, lineCount - 1)
        while row <= last {
            let len = Int(brd_doc_line_len(doc, row))
            if target <= base + len {
                textAnchorRow = row
                textAnchorByte = base
                return (row, Int32(max(0, target - base)))
            }
            let eol = eolByteWidth(row: row)
            if target < base + len + eol {
                textAnchorRow = row
                textAnchorByte = base
                return (row, Int32(len))
            }
            base += len + eol
            row += 1
        }
        textAnchorRow = last
        textAnchorByte = total - Int(brd_doc_line_len(doc, last))
            - eolByteWidth(row: last)
        return (last, Int32(brd_doc_line_len(doc, last)))
    }

    private func eolBytes(_ row: Int32) -> [UInt8] {
        switch brd_doc_line(doc, row).pointee.eol {
        case 1: return [0x0A]
        case 2: return [0x0D]
        case 3: return [0x0D, 0x0A]
        default: return []
        }
    }

    /* Plain document text for a byte range (IME context queries). The EOL
     * bytes and empty lines are served exactly, so the returned text covers
     * actual for valid UTF-8; escape sequences and the protocol's UTF-16
     * origin remain an approximation. Returns the text and the range
     * actually served. */
    func substring(byteRange range: NSRange) -> (text: String, actual: NSRange)? {
        guard range.location != NSNotFound, range.location >= 0,
              range.length >= 0 else { return nil }
        let total = Int(brd_doc_text_bytes(doc))
        let (start, clampedEnd) = Self.clampedByteRange(range, total: total)
        let end = min(clampedEnd, start + Self.substringCap)
        guard let pos = bytePosition(atByteOffset: start) else { return nil }
        guard end > start else {
            return ("", NSRange(location: start, length: 0))
        }

        var pieces: [String] = []
        var row = pos.row
        var base = byteOffset(row: row, col: 0)
        var off = start
        while row < lineCount && off < end {
            let bytes = brd_doc_line_bytes(doc, row)
            let len = Int(bytes.len)
            let lineEnd = base + len
            if off < lineEnd, let ptr = bytes.ptr {
                let from = max(0, off - base)
                let to = min(len, end - base)
                if to > from {
                    let slice = UnsafeBufferPointer(start: ptr + from,
                                                    count: to - from)
                    pieces.append(String(decoding: slice, as: UTF8.self))
                    off = base + to
                }
            }
            if off >= end { break }
            let eol = eolBytes(row)
            if !eol.isEmpty && off < lineEnd + eol.count {
                let within = off - lineEnd
                let take = min(eol.count - within, end - off)
                if take > 0 {
                    pieces.append(String(
                        decoding: eol[within..<(within + take)],
                        as: UTF8.self))
                    off += take
                }
            }
            base = lineEnd + eol.count
            row += 1
        }
        return (pieces.joined(), NSRange(location: start, length: off - start))
    }
}
