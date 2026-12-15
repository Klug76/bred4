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

    func writeClipboard(_ bytes: [UInt8], json: [UInt8]?,
                        column: Bool) -> Bool {
        guard let text = String(bytes: bytes, encoding: .utf8) else {
            return false
        }
        let pb = NSPasteboard.general
        pb.clearContents()
        guard pb.setString(text, forType: .string) else { return false }
        if column, let json {
            _ = pb.setString(String(decoding: json, as: UTF8.self),
                             forType: Self.vscodeType)
        }
        return true
    }

    /* The column marker probe is the shared core one (win parity,
     * including the 64 KiB cap). */
    private static func isColumn(_ pb: NSPasteboard) -> Bool {
        var json = pb.string(forType: vscodeType)
        if json == nil, let data = pb.data(forType: vscodeType) {
            json = String(data: data, encoding: .utf8)
        }
        guard let json else { return false }
        let bytes = Array(json.utf8)
        return bytes.withUnsafeBufferPointer {
            brd_clip_vscode_is_block($0.baseAddress, UInt32($0.count))
        }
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
        let ok = coreEdit { brd_edit_cut(core, nowUs(), &vp) }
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
        guard let ext = externalClipBytes(bytes, len: Int(len)) else {
            return nil
        }
        return String(decoding: ext, as: UTF8.self)
    }

    /* Env clip_set: internal bytes -> external UTF-8 (and the column JSON)
     * for the backend. An empty copy is a successful no-op (the clipboard
     * keeps its old contents, like the Win32 engine). */
    func writeClipboard(_ bytes: UnsafePointer<UInt8>?, len: Int,
                        column: Bool) -> Bool {
        if len == 0 { return true }
        guard let backend = clipboardBackend,
              let ext = externalClipBytes(bytes, len: len) else { return false }
        let json = column ? vscodeClipJson(bytes, len: len) : nil
        return backend.writeClipboard(ext, json: json, column: column)
    }

    /* Core helper: escapes become U+FFFD, row separators LF. */
    private func externalClipBytes(_ bytes: UnsafePointer<UInt8>?,
                                   len: Int) -> [UInt8]? {
        guard let bytes, len > 0 else { return [] }
        var out: UnsafeMutablePointer<UInt8>?
        var outLen: UInt32 = 0
        guard brd_clip_external_bytes(bytes, UInt32(len), BRD_EOL_LF,
                                      &out, &outLen) else { return nil }
        defer { free(out) }
        guard let out, outLen > 0 else { return [] }
        return Array(UnsafeBufferPointer(start: out, count: Int(outLen)))
    }

    private func vscodeClipJson(_ bytes: UnsafePointer<UInt8>?,
                                len: Int) -> [UInt8]? {
        guard let bytes, len > 0 else { return nil }
        var out: UnsafeMutablePointer<UInt8>?
        var outLen: UInt32 = 0
        guard brd_clip_vscode_json(bytes, UInt32(len), &out, &outLen) else {
            return nil
        }
        defer { free(out) }
        guard let out, outLen > 0 else { return [] }
        return Array(UnsafeBufferPointer(start: out, count: Int(outLen)))
    }

    /* An empty clip clears a stream or rectangle selection; a block axis
     * and a bare caret are no-ops. */
    private func emptyPasteNoop() -> Bool {
        if !view.has_selection { return true }
        return view.sel_mode == BRD_SEL_BLOCK && isBlockAxis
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
        return bytes.withUnsafeBufferPointer { buf in
            coreEdit {
                brd_edit_paste_bytes(core, buf.baseAddress, UInt32(buf.count),
                                     column, forceFull, nowUs(), &vp)
            }
        }
    }

    /* Paste from the platform clipboard. One read: the bytes go straight to
     * the core paste transaction instead of being fetched again through
     * env.clip_get. `plain` ignores the column marker and forces the
     * full-duplicate block path. */
    @discardableResult
    func paste(plain: Bool = false) -> Bool {
        guard let clip = clipboardBackend?.readClipboard() else { return false }
        let bytes = clip.bytes
        if bytes.isEmpty && emptyPasteNoop() { return false }
        guard bytes.count <= Int(UInt32.max) else { return false }
        var vp = coreViewportNow()
        return bytes.withUnsafeBufferPointer { buf in
            coreEdit {
                brd_edit_paste_bytes(core, buf.baseAddress, UInt32(buf.count),
                                     clip.column, plain, nowUs(), &vp)
            }
        }
    }
}
