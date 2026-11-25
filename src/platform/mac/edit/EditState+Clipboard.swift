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

    /* External clipboard text as one core paste transaction: line breaks
     * become rows (never bytes inside a line), so a multi-line paste
     * costs one history record and one copy of the old tail. */
    @discardableResult
    func pasteText(_ text: String, column: Bool = false,
                   forceFull: Bool = false) -> Bool {
        let bytes = Array(text.utf8)
        let hadSelection = view.has_selection
        var vp = coreViewportNow()
        let ok = bytes.withUnsafeBufferPointer {
            brd_edit_paste_bytes(core, $0.baseAddress, UInt32($0.count),
                                 column, forceFull, nowUs(), &vp)
        }
        /* The core treats an empty clip with nothing selected as a
         * successful no-op; the platform contract is false for it. */
        return ok && (hadSelection || !bytes.isEmpty)
    }

    /* Paste from the platform clipboard (the core reads it through the
     * env clip_get backend). `plain` ignores the column marker and
     * forces the full-duplicate block path. */
    @discardableResult
    func paste(plain: Bool = false) -> Bool {
        var vp = coreViewportNow()
        return brd_edit_paste(core, plain, nowUs(), &vp)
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
}
