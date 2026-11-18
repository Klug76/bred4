import Bred4Core
import Foundation

/* Document lifetime owner: pool → BrdFile → BrdDoc, the path on disk and
 * the save metadata (encoding, BOM, EOL policy). The edit view borrows the
 * document through the session; file dialogs and prompts live in
 * AppController. Close order is doc, file, pool, and close is idempotent. */
final class MacSession {
    private(set) var pool: OpaquePointer?
    private(set) var file: UnsafeMutablePointer<BrdFile>?
    private(set) var doc: UnsafeMutablePointer<BrdDoc>?
    private(set) var state: EditState?
    private(set) var path: String?
    private(set) var encoding: BrdEncoding = BRD_ENC_UTF8
    private(set) var bom = false
    private(set) var eolPolicy: BrdEol = BRD_EOL_NONE
    private var closed = false

    init?(loaded: DocLoader.Loaded, path: String?) {
        pool = loaded.pool
        file = loaded.file
        doc = loaded.doc
        self.path = path
        if let file = file {
            encoding = file.pointee.encoding
            bom = file.pointee.bom_len > 0
        }
        guard let doc = doc else {
            close()
            return nil
        }
        state = EditState(doc: doc)
    }

    static func untitled() -> MacSession? {
        guard let loaded = DocLoader.createEmpty() else { return nil }
        return MacSession(loaded: loaded, path: nil)
    }

    static func open(path: String) -> MacSession? {
        guard let loaded = DocLoader.load(path: path) else { return nil }
        return MacSession(loaded: loaded, path: path)
    }

    var dirty: Bool { state?.dirty ?? false }
    var displayName: String {
        path.map { ($0 as NSString).lastPathComponent } ?? "Untitled"
    }
    var isBinary: Bool { file?.pointee.is_binary ?? false }
    var escapeCount: UInt32 { doc?.pointee.escape_count ?? 0 }
    var eolSummary: String {
        guard let doc = doc else { return "" }
        if doc.pointee.is_mixed_eol { return "Mixed" }
        return String(cString: brd_eol_name(doc.pointee.paste_eol))
    }

    func close() {
        guard !closed else { return }
        closed = true
        state = nil
        if let doc = doc { brd_doc_close(doc) }
        if let file = file { brd_file_close(file) }
        if let pool = pool { flo_pool_destroy(pool) }
        doc = nil
        file = nil
        pool = nil
    }

    /* Serialize in the file's own encoding (escapes stay byte-exact) and
     * replace the target atomically; keeps per-line EOLs. Returns the save
     * stats on success, nil when serialization or the write failed. */
    func save(to target: String) -> BrdSaveStats? {
        guard let doc = doc else { return nil }
        var opts = BrdSaveOpts()
        opts.encoding = encoding
        opts.eol_override = eolPolicy
        opts.bom = bom
        var len = 0
        var stats = BrdSaveStats()
        stats.unrepr_row0 = -1
        guard let raw = brd_doc_serialize(doc, &opts, &len, &stats) else {
            return nil
        }
        let data = Data(bytes: raw, count: len)
        free(raw)
        do {
            try data.write(to: URL(fileURLWithPath: target), options: .atomic)
        } catch {
            return nil
        }
        path = target
        state?.noteSaved()
        return stats
    }
}
