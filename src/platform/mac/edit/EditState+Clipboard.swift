import AppKit
import Bred4Core
import Foundation

/* The system pasteboard: plain text plus the vscode-editor-data JSON
 * that carries the column marker. The only AppKit touchpoint of the
 * clipboard layer. */
final class SystemClipboard: MacClipboardBackend {
    private static let vscodeType =
        NSPasteboard.PasteboardType("vscode-editor-data")

    func readClipboard() -> (bytes: [UInt8], column: Bool)? {
        let pb = NSPasteboard.general
        guard let text = pb.string(forType: .string) else { return nil }
        return (Array(text.utf8), Self.isColumn(pb))
    }

    func writeClipboard(_ bytes: [UInt8], column: Bool) -> Bool {
        guard let text = String(bytes: bytes, encoding: .utf8) else {
            return false
        }
        let pb = NSPasteboard.general
        pb.clearContents()
        guard pb.setString(text, forType: .string) else { return false }
        if column, let json = Self.vscodeJSON(text) {
            _ = pb.setString(json, forType: Self.vscodeType)
        }
        return true
    }

    private static func isColumn(_ pb: NSPasteboard) -> Bool {
        let json = pb.string(forType: vscodeType)
            ?? pb.data(forType: vscodeType).flatMap {
                String(data: $0, encoding: .utf8)
            }
        guard let json, let data = json.data(using: .utf8),
              let obj = try? JSONSerialization.jsonObject(with: data)
                  as? [String: Any] else { return false }
        return obj["isBlock"] as? Bool == true
    }

    private static func vscodeJSON(_ text: String) -> String? {
        let rows = text.components(separatedBy: "\n")
        let json: [String: Any] = [
            "version": 1,
            "isFromEmptySelection": false,
            "isBlock": true,
            "multicursorText": rows,
            "mode": NSNull(),
        ]
        guard let data = try? JSONSerialization.data(withJSONObject: json)
        else { return nil }
        return String(data: data, encoding: .utf8)
    }
}

extension EditState {
    /* MARK: - Clipboard */

    /* Core copy: the returned internal bytes are decoded for the
     * platform (escapes become U+FFFD, every line separator an LF). */
    @discardableResult
    func copy() -> Bool {
        brd_edit_copy(core, nil, nil, nil)
    }

    @discardableResult
    func cut() -> Bool {
        var vp = coreViewportNow()
        return brd_edit_cut(core, nowUs(), &vp)
    }

    func selectedText() -> String? {
        var bytes: UnsafeMutablePointer<UInt8>?
        var len: UInt32 = 0
        var column = false
        guard brd_edit_copy(core, &bytes, &len, &column) else { return nil }
        guard let bytes else { return "" }
        defer { free(bytes) }
        return String(decoding: externalClipBytes(bytes, len: Int(len)),
                      as: UTF8.self)
    }

    /* Env clip_set: internal bytes -> external UTF-8 for the backend.
     * An empty copy is a successful no-op (the clipboard keeps its old
     * contents, like the Win32 engine). */
    func writeClipboard(_ bytes: UnsafePointer<UInt8>?, len: Int,
                        column: Bool) -> Bool {
        if len == 0 { return true }
        guard let backend = clipboardBackend else { return false }
        return backend.writeClipboard(externalClipBytes(bytes, len: len),
                                      column: column)
    }

    private func externalClipBytes(_ bytes: UnsafePointer<UInt8>?,
                                   len: Int) -> [UInt8] {
        guard let bytes, len > 0 else { return [] }
        var out = [UInt8]()
        out.reserveCapacity(len + 8)
        var off = 0
        while off < len {
            let cp = brd_sesc_cp_at(bytes + off, len - off)
            let n = Int(brd_sesc_seq_len(bytes + off, len - off))
            let step = n > 0 ? n : 1
            if cp == 0x0D || cp == 0x0A {
                /* one line separator: a CRLF pair counts once */
                if cp == 0x0D && off + step < len
                    && bytes[off + step] == 0x0A {
                    off += step + 1
                } else {
                    off += step
                }
                out.append(0x0A)
                continue
            }
            let scalar = (cp >= 0xDC00 && cp <= 0xDCFF) ? 0xFFFD : cp
            var scratch = [UInt8](repeating: 0, count: 4)
            let wrote = scratch.withUnsafeMutableBufferPointer {
                brd_sesc_put_cp($0.baseAddress, scalar)
            }
            if wrote > 0 {
                out.append(contentsOf: scratch[0..<Int(wrote)])
            } else {
                out.append(contentsOf: [0xEF, 0xBF, 0xBD])
            }
            off += step
        }
        return out
    }

    /* External clipboard text as one insert_block: line breaks become rows
     * (never bytes inside a line), so a multi-line paste costs one history
     * record and one copy of the old tail. */
    @discardableResult
    func pasteText(_ text: String, column: Bool = false,
                   forceFull: Bool = false) -> Bool {
        var bytes = Array(text.utf8)
        if !bytes.isEmpty {
            var length = 0
            let raw = bytes.withUnsafeBufferPointer {
                brd_sesc_sanitize_external($0.baseAddress, $0.count, &length)
            }
            guard let raw = raw else { return false }
            bytes = Array(UnsafeBufferPointer(start: raw, count: length))
            free(raw)
        }

        if view.sel_mode == BRD_SEL_BLOCK {
            return blockPasteText(bytes, column: column,
                                  forceFull: forceFull)
        }
        if column {
            if bytes.isEmpty && !view.has_selection { return false }
            return columnPasteText(bytes, pasteSegments(bytes),
                                   hadSelection: view.has_selection)
        }
        if bytes.isEmpty && !view.has_selection { return false }

        let hadSelection = view.has_selection
        if view.overwrite && !hadSelection && !caretIsVirtual {
            return overwritePasteStream(bytes)
        }
        if !hadSelection && !bytes.isEmpty && caretIsVirtual {
            let pad = max(0, virtualPad())
            bytes.insert(contentsOf: [UInt8](repeating: 0x20, count: pad),
                         at: 0)
        }
        if hadSelection { openReplaceGroup() }
        var ok = true
        if hadSelection {
            var del = BrdEditInfo()
            ok = deleteSelectionRaw(&del)
        }
        if ok && !bytes.isEmpty {
            ok = insertPasteBlock(bytes)
        }
        closeReplaceGroup()
        if !ok { return false }
        return hadSelection || !bytes.isEmpty
    }

    private func pasteSegments(_ bytes: [UInt8]) -> [(off: Int, len: Int)] {
        var segments: [(off: Int, len: Int)] = []
        var i = 0
        while true {
            var end = i
            while end < bytes.count && bytes[end] != 0x0D && bytes[end] != 0x0A {
                end += 1
            }
            segments.append((i, end - i))
            if end >= bytes.count { break }
            i = end + ((bytes[end] == 0x0D && end + 1 < bytes.count
                        && bytes[end + 1] == 0x0A) ? 2 : 1)
        }
        return segments
    }

    private func overwritePasteStream(_ bytes: [UInt8]) -> Bool {
        let segments = pasteSegments(bytes)
        guard let first = segments.first else { return false }
        let row = view.caret_row
        let col = UInt32(max(0, view.caret_col))
        let len = brd_doc_line_len(doc, row)
        var end = col
        var off = first.off
        /* One pasted codepoint consumes one DOCUMENT cluster: stepping by
         * the payload's byte length would split a wide cluster (CJK,
         * emoji) when the clip is narrower than the text it replaces. */
        while off < first.off + first.len && end < len {
            let next = brd_doc_col_step(doc, row, end, +1)
            if next <= end { break }
            end = next
            let step = bytes.withUnsafeBufferPointer {
                Int(brd_sesc_seq_len($0.baseAddress! + off, bytes.count - off))
            }
            off += step > 0 ? step : 1
        }
        if end > len { end = len }

        openGroup()
        if end > col {
            var del = BrdEditInfo()
            if !brd_doc_delete_range(doc, row, Int32(col),
                                     row, Int32(end), &del) {
                closeReplaceGroup()
                return false
            }
            noteEdit(del)
        }
        let ok = insertPasteBlock(bytes)
        closeReplaceGroup()
        if ok {
            var post = captureSnapshot()
            brd_doc_group_post_sel(doc, &post)
        }
        return ok
    }

    private func pasteCellsFrom(_ startCell: Int32, _ bytes: [UInt8],
                                _ off: Int, _ len: Int) -> Int32 {
        var cell = startCell
        var i = off
        let end = off + len
        let tab = max(1, Int32(tabSize))
        while i < end {
            var cp: UInt32 = 0x20
            bytes.withUnsafeBufferPointer {
                cp = brd_sesc_cp_at($0.baseAddress! + i, bytes.count - i)
            }
            if cp == 0x09 {
                cell += tab - cell % tab
            } else {
                cell += Int32(max(1, brd_width_cells(cp)))
            }
            let n = bytes.withUnsafeBufferPointer {
                Int(brd_sesc_seq_len($0.baseAddress! + i, bytes.count - i))
            }
            i += n > 0 ? n : 1
        }
        return cell
    }

    func pasteRowsBlob(_ rows: [[UInt8]], eol: BrdEol,
                               padFirst: Int) -> [UInt8] {
        var blob = [UInt8]()
        blob.reserveCapacity(4 + padFirst
            + rows.reduce(0) { $0 + 5 + $1.count })
        func putU32(_ value: UInt32) {
            blob.append(UInt8(value & 0xFF))
            blob.append(UInt8((value >> 8) & 0xFF))
            blob.append(UInt8((value >> 16) & 0xFF))
            blob.append(UInt8((value >> 24) & 0xFF))
        }
        putU32(UInt32(rows.count))
        for (index, row) in rows.enumerated() {
            let pad = index == 0 ? padFirst : 0
            putU32(UInt32(row.count + pad))
            if pad > 0 {
                blob.append(contentsOf:
                    [UInt8](repeating: 0x20, count: pad))
            }
            blob.append(contentsOf: row)
            blob.append(index + 1 < rows.count
                        ? UInt8(eol.rawValue)
                        : UInt8(BRD_EOL_NONE.rawValue))
        }
        return blob
    }

    private func extendEof(_ need: Int) -> Bool {
        guard need > 0 else { return true }
        let last = max(0, lineCount - 1)
        let tail = brd_doc_line_len(doc, last)
        let count = UInt32(need + 1)
        var blob = [UInt8]()
        blob.reserveCapacity(4 + Int(count) * 5)
        func putU32(_ value: UInt32) {
            blob.append(UInt8(value & 0xFF))
            blob.append(UInt8((value >> 8) & 0xFF))
            blob.append(UInt8((value >> 16) & 0xFF))
            blob.append(UInt8((value >> 24) & 0xFF))
        }
        putU32(count)
        for i in 0..<Int(count) {
            putU32(0)
            blob.append(i + 1 < Int(count)
                        ? UInt8(doc.pointee.paste_eol.rawValue)
                        : UInt8(BRD_EOL_NONE.rawValue))
        }
        var ei = BrdEditInfo()
        var newRow = last
        var newCol = Int32(tail)
        let ok = blob.withUnsafeBufferPointer {
            brd_doc_insert_block(doc, last, tail, $0.baseAddress,
                                 UInt32($0.count), &ei, &newRow, &newCol)
        }
        if ok {
            ei.is_range = true
            ei.split_col = newCol
            noteEdit(ei)
        }
        return ok
    }

    /* Byte position for a column insert: a tab under the cell is split
     * into spaces first, a wide glyph snaps to its nearest edge. */
    func columnInsertPos(row: Int32, cell: Int32) -> UInt32? {
        var cl = BrdGridCluster()
        if brd_grid_cluster_at_cell(doc, row, cell, &cl),
           cl.kind == UInt8(BRD_CLUSTER_TAB) {
            let first = Int32(cl.first_cell)
            let end = first + Int32(cl.cells)
            if cell > first && cell < end {
                let spaces = blockSpaces(Int32(cl.cells))
                if !replaceSpan(row: row, col: cl.byte_off,
                                oldLen: cl.byte_len, newBytes: spaces) {
                    return nil
                }
                return cl.byte_off + UInt32(cell - first)
            }
        }
        return blockColOfCell(row: row, cell: cell)
    }

    private func columnPasteText(_ bytes: [UInt8],
                                 _ segments: [(off: Int, len: Int)],
                                 hadSelection: Bool) -> Bool {
        openGroup()
        if hadSelection {
            var del = BrdEditInfo()
            guard deleteSelectionRaw(&del) else {
                closeReplaceGroup()
                return false
            }
        }
        let ok = columnInsert(bytes, segments, hadSelection: hadSelection)
        closeReplaceGroup()
        if ok {
            var post = captureSnapshot()
            brd_doc_group_post_sel(doc, &post)
        }
        return ok
    }

    private func columnInsert(_ bytes: [UInt8],
                              _ segments: [(off: Int, len: Int)],
                              hadSelection: Bool) -> Bool {
        guard !segments.isEmpty else { return !view.has_selection }
        let row = view.caret_row
        let col = view.caret_col
        let c0: Int32
        if view.vspace && !wrapEnabled && view.caret_cell >= 0 {
            c0 = view.caret_cell
        } else {
            c0 = cellOf(row: row, col: col)
        }

        let need = segments.count - (Int(lineCount) - Int(row))
        if need > 0 && !extendEof(need) { return false }

        var maxEnd = c0
        for seg in segments {
            maxEnd = max(maxEnd,
                         pasteCellsFrom(c0, bytes, seg.off, seg.len))
        }

        let finRow = row + Int32(segments.count) - 1
        var finCol = UInt32(max(0, col))
        for (i, seg) in segments.enumerated() {
            let r = row + Int32(i)
            let cells = lineCells(r)
            let padLeft = max(0, c0 - cells)
            let endCell = pasteCellsFrom(c0, bytes, seg.off, seg.len)
            let padRight = max(0, maxEnd - endCell)
            guard let insPos = columnInsertPos(row: r, cell: c0) else {
                return false
            }
            if view.overwrite && !hadSelection {
                let len = brd_doc_line_len(doc, r)
                var endPos = insPos
                var off = seg.off
                /* One clip codepoint consumes one document cluster; byte
                 * lengths would split a wide cluster. */
                while off < seg.off + seg.len && endPos < len {
                    let next = brd_doc_col_step(doc, r, endPos, +1)
                    if next <= endPos { break }
                    endPos = next
                    let step = bytes.withUnsafeBufferPointer {
                        Int(brd_sesc_seq_len($0.baseAddress! + off,
                                             bytes.count - off))
                    }
                    off += step > 0 ? step : 1
                }
                if endPos > len { endPos = len }
                if endPos > insPos {
                    var del = BrdEditInfo()
                    if !brd_doc_delete_range(doc, r, Int32(insPos),
                                             r, Int32(endPos), &del) {
                        return false
                    }
                    noteEdit(del)
                }
            }
            var buf = blockSpaces(padLeft)
            if seg.len > 0 {
                buf.append(contentsOf: bytes[seg.off..<(seg.off + seg.len)])
            }
            buf.append(contentsOf: blockSpaces(padRight))
            if !buf.isEmpty {
                var ei = BrdEditInfo()
                var newRow = r
                var newCol = Int32(insPos)
                let ok = buf.withUnsafeBufferPointer {
                    brd_doc_insert_bytes(doc, r, Int32(insPos),
                                         $0.baseAddress, UInt32($0.count),
                                         &ei, &newRow, &newCol)
                }
                if !ok { return false }
                noteEdit(ei)
            }
            if r == finRow {
                finCol = insPos + UInt32(buf.count)
            }
        }
        setCaret(row: finRow, col: finCol, updateGoal: true)
        brd_view_clear_selection(&core.pointee.view)
        return true
    }

    /* Block target: N==M (or N==1) replaces row by row; other N>1
     * fragments will use the full-duplicate path. */
    private func blockPasteText(_ bytes: [UInt8], column: Bool,
                                forceFull: Bool) -> Bool {
        var segments = pasteSegments(bytes)
        if !column && segments.count > 1, segments.last!.len == 0 {
            segments.removeLast()
        }
        if bytes.isEmpty
            || (segments.count == 1 && segments[0].len == 0) {
            return blockDelete()
        }

        let m = Int(view.blk_r1 - view.blk_r0 + 1)
        let n = segments.count
        let rows = segments.map { Array(bytes[$0.off..<($0.off + $0.len)]) }
        if view.blk_c0 == view.blk_c1 {
            if forceFull || (n > 1 && n != m) {
                return blockPasteFull(rows, activeRow: view.caret_row)
            }
            var spans: [BlockSpan] = []
            var ends: [Int32] = []
            var row = view.blk_r0
            while row <= view.blk_r1 {
                let index = Int(row - view.blk_r0)
                let payload = n == 1 ? rows[0] : rows[index]
                guard let span = axisRowInsertSpan(row: row,
                                                   cell: view.blk_c0,
                                                   payload: payload) else {
                    return false
                }
                spans.append(span)
                ends.append(pasteCellsFrom(view.blk_c0, payload, 0,
                                           payload.count))
                row += 1
            }
            return axisApply(spans, ends: ends)
        }
        if forceFull || (n > 1 && n != m) {
            return blockPasteFull(rows, activeRow: view.caret_row)
        }
        if n == m || n == 1 {
            let payload = n == 1 ? rows[0] : []
            guard let spans = blockBuildSpans(
                r0: view.blk_r0, r1: view.blk_r1,
                c0: view.blk_c0, c1: view.blk_c1,
                replace: true, payload: payload,
                rowPayloads: n == 1 ? nil : rows) else {
                return false
            }
            if spans.isEmpty {
                dropBlock()
                return false
            }
            let active = min(max(0, Int(view.caret_row - view.blk_r0)),
                             max(0, m - 1))
            let activeBytes = n == 1 ? rows[0] : rows[active]
            let target = view.blk_c0
                + pasteCellsFrom(view.blk_c0, activeBytes, 0,
                                 activeBytes.count)
            return blockApplySpans(spans, activeRow: view.caret_row,
                                   caretCell: target)
        }
        return false
    }

    private func insertPasteBlock(_ bytes: [UInt8]) -> Bool {
        let segments = pasteSegments(bytes)

        var blob = [UInt8]()
        blob.reserveCapacity(4 + segments.reduce(0) { $0 + 5 + $1.len })
        func putU32(_ value: UInt32) {
            blob.append(UInt8(value & 0xFF))
            blob.append(UInt8((value >> 8) & 0xFF))
            blob.append(UInt8((value >> 16) & 0xFF))
            blob.append(UInt8((value >> 24) & 0xFF))
        }
        putU32(UInt32(segments.count))
        let eol = UInt8(doc.pointee.paste_eol.rawValue)
        for (index, seg) in segments.enumerated() {
            putU32(UInt32(seg.len))
            if seg.len > 0 {
                blob.append(contentsOf: bytes[seg.off..<(seg.off + seg.len)])
            }
            blob.append(index + 1 < segments.count
                        ? eol : UInt8(BRD_EOL_NONE.rawValue))
        }

        var ei = BrdEditInfo()
        var newRow = view.caret_row
        var newCol = view.caret_col
        let ok = blob.withUnsafeBufferPointer {
            brd_doc_insert_block(doc, view.caret_row,
                                 UInt32(max(0, view.caret_col)),
                                 $0.baseAddress, UInt32($0.count),
                                 &ei, &newRow, &newCol)
        }
        guard ok else { return false }
        /* insert_block leaves the net record unmarked; the sibling pane and
         * the wrap layout need the range shape (the undo path sets it). */
        ei.is_range = true
        ei.split_col = newCol
        setCaret(row: newRow, col: UInt32(max(0, newCol)), updateGoal: true)
        brd_view_clear_selection(&core.pointee.view)
        noteEdit(ei)
        return true
    }
}
