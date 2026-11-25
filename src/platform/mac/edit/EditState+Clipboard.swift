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

    func hasClipboard() -> Bool {
        NSPasteboard.general.string(forType: .string) != nil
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
                  as? [String: Any],
              let version = obj["version"] as? NSNumber,
              version.intValue == 1 else { return false }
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
        let version = doc.pointee.content_version
        var vp = coreViewportNow()
        let ok = brd_edit_cut(core, nowUs(), &vp)
        /* A partial-wide BLOCK covers no whole cluster: the command
         * executes but deletes nothing, and the old contract is false. */
        return ok && doc.pointee.content_version != version
    }

    /* Read-only view of the selection: the bytes path must not write the
     * system pasteboard, so the store hook is muted for the call. */
    func selectedText() -> String? {
        var bytes: UnsafeMutablePointer<UInt8>?
        var len: UInt32 = 0
        var column = false
        let store = core.pointee.env.clip_set
        core.pointee.env.clip_set = nil
        defer { core.pointee.env.clip_set = store }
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

    /* An empty clip changes nothing unless it covers a rectangle (which
     * it clears); a bare caret and a zero-width axis are no-ops. */
    private func emptyPasteNoop() -> Bool {
        if !view.has_selection { return true }
        return view.sel_mode == BRD_SEL_BLOCK && blockIsAxis()
    }

    /* External clipboard text as one core paste transaction: line breaks
     * become rows (never bytes inside a line), so a multi-line paste
     * costs one history record and one copy of the old tail. */
    @discardableResult
    func pasteText(_ text: String, column: Bool = false,
                   forceFull: Bool = false) -> Bool {
        let bytes = Array(text.utf8)
        if bytes.isEmpty && emptyPasteNoop() { return false }
        var vp = coreViewportNow()
        return bytes.withUnsafeBufferPointer {
            brd_edit_paste_bytes(core, $0.baseAddress, UInt32($0.count),
                                 column, forceFull, nowUs(), &vp)
        }
    }

    /* Paste from the platform clipboard (the core reads it through the
     * env clip_get backend). `plain` ignores the column marker and
     * forces the full-duplicate block path. */
    @discardableResult
    func paste(plain: Bool = false) -> Bool {
        guard let clip = clipboardBackend?.readClipboard() else { return false }
        if clip.bytes.isEmpty && emptyPasteNoop() { return false }
        var vp = coreViewportNow()
        return brd_edit_paste(core, plain, nowUs(), &vp)
    }
}
