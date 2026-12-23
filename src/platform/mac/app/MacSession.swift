import Bred4Core
import Foundation

enum MacSaveConflict: Error {
    case changed
    case removed
    case unverified
}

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
    private(set) var disk: MacFileStat = .inaccessible
    /* false when the file changed during the load: the baseline may not
     * describe the buffer, so the first same-path save asks. */
    private(set) var diskVerified = true
    /* A session restored from a recovery container stays dirty until the
     * first save, even though its history is empty. */
    private(set) var recovered = false
    /* The container this session rewrites; nil until the first snapshot. */
    private(set) var recoveryURL: URL?
    /* The pane view captured with the container (applied once the window
     * has its real geometry). */
    private(set) var recoveryView: BrdViewPersist?
    /* Snapshot the user was already told about (Keep/Not Now/missing);
     * a newer snapshot asks again. Cleared by a successful save. */
    var lastDiskNotice: MacFileStat?
    private(set) var encoding: BrdEncoding = BRD_ENC_UTF8
    private(set) var bom = false
    private(set) var eolPolicy: BrdEol = BRD_EOL_NONE
    private(set) var language: BrdLang = BRD_LANG_NONE
    private(set) var autoLanguage: BrdLang = BRD_LANG_NONE
    private var syntaxEnabled = true
    private var syntaxOverride: Int32?
    private var diagEnabled = true
    private var diagOverride: Int32?
    private var diagLimit: UInt32 = 100
    private var appliedDiagOn = false
    private var appliedDiagLang: BrdDiagLang = BRD_DIAG_NONE
    private var appliedDiagMode: UInt32 = 0
    private var appliedDiagLimit: UInt32 = 0
    private var closed = false

    init?(loaded: DocLoader.Loaded, path: String?) {
        pool = loaded.pool
        file = loaded.file
        doc = loaded.doc
        disk = loaded.disk
        diskVerified = loaded.diskVerified
        self.path = path
        if let file = file {
            encoding = file.pointee.encoding
            bom = file.pointee.bom_len > 0
        }
        guard let doc = doc else {
            close()
            return nil
        }
        if path != nil { brd_doc_mark_loaded(doc) }
        state = EditState(doc: doc, clipboard: SystemClipboard())
        autoLanguage = Self.detectLanguage(path: self.path, doc: doc,
                                           isBinary: file?.pointee.is_binary ?? false)
        applyLanguage()
    }

    /* A restored buffer borrows the snapshot's document and file but takes
     * the save metadata from the container header. mark_loaded is not
     * called: the dirty marker must stay set until the first save. */
    init?(recovered loaded: RecoveryStore.Loaded, path: String?) {
        pool = loaded.pool
        file = loaded.file
        doc = loaded.doc
        disk = loaded.info.disk
        self.path = path
        recovered = true
        recoveryURL = loaded.url
        recoveryView = loaded.info.view
        encoding = loaded.info.encoding
        bom = loaded.info.bom
        eolPolicy = loaded.info.eolPolicy
        guard let doc = doc else {
            close()
            return nil
        }
        if eolPolicy != BRD_EOL_NONE { _ = brd_doc_set_paste_eol(doc, eolPolicy) }
        state = EditState(doc: doc, clipboard: SystemClipboard())
        autoLanguage = Self.detectLanguage(path: self.path, doc: doc,
                                           isBinary: file?.pointee.is_binary ?? false)
        applyLanguage()
    }

    static func untitled() -> MacSession? {        guard let loaded = DocLoader.createEmpty() else { return nil }
        return MacSession(loaded: loaded, path: nil)
    }

    static func open(path: String) -> MacSession? {
        try? openChecked(path: path)
    }

    /* Throwing variant for callers that surface the failure reason; the
     * plain open keeps the optional contract used across tests. */
    static func openChecked(path: String) throws -> MacSession {
        try openChecked(path: path, encoding: nil)
    }

    /* Explicit encoding is a user choice (Recent, Reload As): the core
     * force-decoder treats a foreign BOM as data, like Win32. nil means
     * auto-detect. */
    static func openChecked(path: String,
                            encoding: BrdEncoding?) throws -> MacSession {
        let loaded = try DocLoader.load(path: path, encoding: encoding)
        guard let session = MacSession(loaded: loaded, path: path) else {
            throw NSError(domain: NSPOSIXErrorDomain, code: Int(ENOMEM))
        }
        return session
    }

    /* The saved marker lives in the document, so this answers for every
     * pane of the session. A recovered buffer has no saved state id yet:
     * saved_once is the sticky dirty marker Win32 also installs. */
    var dirty: Bool { doc.map { brd_edit_dirty($0, recovered) } ?? false }
    /* A divergence the user was already told about but never resolved;
     * Save stays available even when the content is clean. */
    var diskPending: Bool {
        MacDiskPolicy.diskPending(baseline: disk, lastNotice: lastDiskNotice)
    }
    /* The baseline is the snapshot taken with the loaded bytes; an
     * unknown baseline (untitled, or a hand-built test fixture) never
     * reports a conflict. */
    func diskMatches(_ current: MacFileStat) -> Bool {
        disk.state == .ok && disk == current
    }
    var displayName: String {
        path.map { ($0 as NSString).lastPathComponent } ?? "Untitled"
    }
    var isBinary: Bool { file?.pointee.is_binary ?? false }
    var escapeCount: UInt32 { doc?.pointee.escape_count ?? 0 }
    var diagCount: UInt32 { doc.map { brd_diag_count($0) } ?? 0 }
    var diagCounts: (errors: UInt32, warnings: UInt32) {
        guard let doc = doc else { return (0, 0) }
        var errors: UInt32 = 0
        var warnings: UInt32 = 0
        brd_diag_counts(doc, &errors, &warnings)
        return (errors, warnings)
    }
    var diagTruncated: Bool { doc.map { brd_diag_truncated($0) } ?? false }

    /* The session owns the language policy: auto detection by name/first
     * lines plus the per-extension syntax/diagnostics overrides. */
    func applyPolicies(syntaxEnabled: Bool, syntaxOverride: Int32?,
                       diagEnabled: Bool, diagOverride: Int32?,
                       diagLimit: UInt32 = 100) {
        self.syntaxEnabled = syntaxEnabled
        self.syntaxOverride = syntaxOverride
        self.diagEnabled = diagEnabled
        self.diagOverride = diagOverride
        self.diagLimit = diagLimit
        refreshAutoLanguage()
        applyLanguage()
    }

    /* Save As changes the extension: re-detect and reattach. */
    func pathDidChange() {
        refreshAutoLanguage()
        applyLanguage()
    }

    /* Indent defaults follow the language that would highlight the file
     * (the manual choice, else auto-detection), like the TTY layer. */
    var indentLanguage: BrdLang {
        language != BRD_LANG_NONE ? language : autoLanguage
    }

    /* Per-type indentation lives on the shared document; the caller
     * refreshes each pane's wrap/caret when the tab stop width changed. */
    func applyIndent(_ prefs: BrdIndentPrefs) -> Bool {
        guard let doc = doc else { return false }
        let size = Int32(prefs.tab_size)
        let tabChanged = doc.pointee.tab_size != size
        if tabChanged { brd_doc_set_tab_size(doc, size) }
        if doc.pointee.indent_mode != UInt8(prefs.mode.rawValue) {
            brd_doc_set_indent_mode(doc, prefs.mode)
        }
        return tabChanged
    }

    private func refreshAutoLanguage() {
        guard let doc = doc else { return }
        autoLanguage = Self.detectLanguage(path: path, doc: doc,
                                           isBinary: file?.pointee.is_binary ?? false)
    }

    /* A per-type On/Off entry wins over the master switch; Auto falls
     * through to it, mirroring win_prefs_highlight_for_path_ex. */
    private func effectiveLanguage() -> BrdLang {
        if let value = syntaxOverride {
            if value == 0 { return BRD_LANG_NONE }
            if value > 0 { return BrdLang(UInt32(value)) }
        }
        return syntaxEnabled ? autoLanguage : BRD_LANG_NONE
    }

    /* Diagnostics follow the detected/manual language, not the highlight
     * switch: win_main's diag_policy_apply does the same. */
    private func diagnosticLanguage() -> BrdLang {
        if let value = syntaxOverride, value > 0 {
            return BrdLang(UInt32(value))
        }
        return autoLanguage
    }

    private func applyLanguage() {
        guard let doc = doc else { return }
        let lang = effectiveLanguage()
        language = lang
        /* Re-attaching the same language resets the tier-A store and the
         * watermark; keep the scan progress when only diagnostics change. */
        if brd_lex_lang(doc) != lang {
            _ = brd_lex_attach(doc, lang)
        }
        let diagLang = diagnosticLanguage()
        guard diagAllowed(for: diagLang) else {
            brd_diag_detach(doc)
            appliedDiagOn = false
            return
        }
        let dlang = Self.diagLang(for: diagLang)
        let mode = Self.diagMode(for: diagLang, path: path)
        if appliedDiagOn && appliedDiagLang == dlang && appliedDiagMode == mode
            && appliedDiagLimit == diagLimit {
            return
        }
        appliedDiagOn = brd_diag_attach_limit(doc, dlang, mode, diagLimit)
        appliedDiagLang = dlang
        appliedDiagMode = mode
        appliedDiagLimit = diagLimit
    }

    private func diagAllowed(for lang: BrdLang) -> Bool {
        if diagOverride == 2 { return false }
        if diagOverride != 1 && !diagEnabled { return false }
        return brd_diag_supports(Self.diagLang(for: lang))
    }

    private static let headLines = 16
    private static let headCap = 4096

    private static func detectLanguage(path: String?,
                                       doc: UnsafeMutablePointer<BrdDoc>,
                                       isBinary: Bool) -> BrdLang {
        if isBinary { return BRD_LANG_NONE }
        var head: [UInt8] = []
        let rows = min(Int(doc.pointee.line_count), headLines)
        for r in 0..<rows {
            let lb = brd_doc_line_bytes(doc, Int32(r))
            guard let ptr = lb.ptr else { continue }
            let take = min(Int(lb.len), headCap - head.count)
            if take > 0 {
                head.append(contentsOf:
                    UnsafeBufferPointer(start: ptr, count: take))
            }
            if r + 1 < rows && head.count < headCap { head.append(0x0A) }
            if head.count >= headCap { break }
        }
        return head.withUnsafeBufferPointer { buffer in
            let raw = buffer.baseAddress
            func detect(_ pathPtr: UnsafePointer<CChar>?) -> BrdLang {
                guard let raw = raw else {
                    return brd_lang_detect(pathPtr, nil, 0)
                }
                return raw.withMemoryRebound(to: CChar.self,
                                             capacity: buffer.count) {
                    brd_lang_detect(pathPtr, $0, buffer.count)
                }
            }
            if let path = path, !path.isEmpty {
                return path.withCString { detect($0) }
            }
            return detect(nil)
        }
    }

    private static func diagLang(for lang: BrdLang) -> BrdDiagLang {
        return brd_diag_lang_for(lang)
    }

    private static func diagMode(for lang: BrdLang, path: String?) -> UInt32 {
        if lang == BRD_LANG_JSON { return jsonMode(path).rawValue }
        if lang == BRD_LANG_SCSV { return BRD_DIAG_CSV_SEMICOLON.rawValue }
        if lang == BRD_LANG_TSV { return BRD_DIAG_CSV_TAB.rawValue }
        if lang == BRD_LANG_CSV { return BRD_DIAG_CSV_COMMA.rawValue }
        return 0
    }

    private static func jsonMode(_ path: String?) -> BrdDiagJsonMode {
        guard let path = path else { return BRD_DIAG_JSON_STRICT }
        let name = (path as NSString).lastPathComponent.lowercased()
        let ext = (path as NSString).pathExtension.lowercased()
        if ext == "jsonc" || ext == "code-workspace" {
            return BRD_DIAG_JSONC
        }
        if ext == "jsonl" { return BRD_DIAG_JSONL }
        switch name {
        case "tsconfig.json", "jsconfig.json", "settings.json",
             "tasks.json", "launch.json":
            return BRD_DIAG_JSONC
        default:
            return BRD_DIAG_JSON_STRICT
        }
    }
    var eolSummary: String {
        guard let doc = doc else { return "" }
        if doc.pointee.is_mixed_eol { return "Mixed" }
        return String(cString: brd_eol_name(doc.pointee.paste_eol))
    }

    /* What the pool still held when the session closed: everything the
     * document owned must be back by then, so a non-zero report is a leak
     * (win/tty print the same line). */
    private(set) var exitReport: (blocks: Int, bytes: Int)?

    func close() {
        guard !closed else { return }
        closed = true
        state = nil
        if let doc = doc { brd_doc_close(doc) }
        if let file = file { brd_file_close(file) }
        if let pool = pool {
            var blocks = 0
            var bytes = 0
            flo_live_state(pool, &blocks, &bytes)
            var kinds = [Int](repeating: 0, count: Int(FLO_KIND_COUNT.rawValue))
            kinds.withUnsafeMutableBufferPointer { kp in
                flo_live_state_kind(pool, kp.baseAddress, nil)
            }
            exitReport = (blocks, bytes)
            MacLog.poolExit(blocks: blocks, bytes: bytes, kinds: kinds)
            flo_pool_destroy(pool)
        }
        doc = nil
        file = nil
        pool = nil
    }

    /* Serialize in the file's own encoding (escapes stay byte-exact) and
     * replace the target atomically; keeps per-line EOLs. Save As may
     * override the encoding/BOM, and a successful write adopts them as
     * the session's new file metadata. The throwing variant surfaces the
     * NSError for the reason; a throw leaves the metadata untouched. */
    @discardableResult
    func saveChecked(to target: String, encoding newEncoding: BrdEncoding? = nil,
                     bom newBom: Bool? = nil,
                     overwrite: Bool = false) throws -> BrdSaveStats {
        guard let doc = doc else {
            throw NSError(domain: NSPOSIXErrorDomain, code: Int(EIO))
        }
        if !overwrite, let path = path, MacFileStat.sameFile(path, target) {
            guard diskVerified else { throw MacSaveConflict.unverified }
            switch disk.state {
            case .ok:
                let current = MacFileStat.capture(target)
                switch current.state {
                case .missing:
                    throw MacSaveConflict.removed
                case .ok where current != disk:
                    throw MacSaveConflict.changed
                case .ok:
                    break
                case .inaccessible:
                    /* cannot verify the target: ask instead of writing blind */
                    throw MacSaveConflict.unverified
                }
            case .missing:
                /* The baseline was captured while the file was gone
                 * (recovered buffer): a reappeared file is a conflict. */
                if MacFileStat.capture(target).state != .missing {
                    throw MacSaveConflict.changed
                }
            case .inaccessible:
                break
            }
        }
        let targetEncoding = newEncoding ?? encoding
        let targetBom = newBom ?? bom
        var opts = BrdSaveOpts()
        opts.encoding = targetEncoding
        opts.eol_override = eolPolicy
        opts.bom = targetBom
        var len = 0
        var stats = BrdSaveStats()
        stats.unrepr_row0 = -1
        guard let raw = brd_doc_serialize(doc, &opts, &len, &stats) else {
            throw NSError(domain: NSPOSIXErrorDomain, code: Int(EIO))
        }
        let data = Data(bytes: raw, count: len)
        free(raw)
        try FileWriter.write(data, to: target)
        path = target
        encoding = targetEncoding
        bom = targetBom
        disk = MacFileStat.capture(target)
        diskVerified = true
        lastDiskNotice = nil
        brd_doc_mark_saved(doc)
        pathDidChange()
        return stats
    }

    func save(to target: String, encoding newEncoding: BrdEncoding? = nil,
              bom newBom: Bool? = nil) -> BrdSaveStats? {
        try? saveChecked(to: target, encoding: newEncoding, bom: newBom)
    }

    /* The container metadata for the current buffer; the caller supplies
     * the view captured from the active pane. */
    func recoveryInfo(view: BrdViewPersist) -> RecoveryStore.Info {
        var info = RecoveryStore.Info()
        info.path = path ?? ""
        info.encoding = encoding
        info.bom = bom
        info.eolPolicy = eolPolicy
        info.disk = disk
        info.view = view
        return info
    }

    /* Deletes this session's container. A failed delete keeps the URL so a
     * later transition retries instead of leaking the file. */
    func discardRecovery(_ store: RecoveryStore) {
        guard let url = recoveryURL else { return }
        if store.delete(url) { recoveryURL = nil }
    }

    func noteRecoveryWritten(_ url: URL) {
        recoveryURL = url
    }

    /* A second pane over this session's document: its own view/anchor
     * state, the session's clipboard backend (stateless) and the shared
     * document. */
    func makePaneState() -> EditState? {
        guard let doc = doc else { return nil }
        return EditState(doc: doc, clipboard: state?.clipboardBackend
                                             ?? SystemClipboard())
    }
}
