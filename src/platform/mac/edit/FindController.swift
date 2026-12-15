import Bred4Core
import Foundation

/* Headless find/replace over the core search: navigation runs the partial
 * scan, the N-of-M total comes from the core count cache (seeded by the
 * highlight collect or one count pass), and the highlight list is a capped
 * collect — so next/previous never pays a full document pass. The panel is
 * a thin AppKit shell around this class; the tests drive it without
 * NSApplication. */
final class FindController {
    /* Match highlight cap: a pathological query ("e" in a megabyte file)
     * must not turn every frame into a full scan of the list. */
    static let highlightCap = 20000

    private let state: EditState
    private(set) var queryBytes: [UInt8] = []
    private(set) var matches: [BrdFindMatch] = []
    /* The core caches the hit and drops it when the document version
     * moves; a query/range change clears it explicitly. */
    var current: BrdFindMatch? { state.findHit() }
    private(set) var total = 0
    private(set) var rank = 0
    private var collectedVersion: UInt32 = 0
    private var collectFresh = false
    /* The collect or the count failed (OOM): the panel must say
     * "unknown" instead of claiming there are no matches. */
    private var collectFailed = false
    /* Find in Selection: a snapshot of the pane's stream selection taken
     * when the toggle is turned on; any edit, pane switch or panel close
     * drops it, like the win widget. */
    private(set) var range = BrdFindRange()
    var inSelection: Bool { range.active }

    /* Test-visible pass counter: one options change must not run two
     * collects. */
    private(set) var collectCount = 0
    private var batching = false

    var query = "" {
        didSet { rebuild() }
    }
    var matchCase = false {
        didSet { if !batching { rebuild() } }
    }
    var wholeWord = false {
        didSet { if !batching { rebuild() } }
    }

    /* One collect for a whole options change (the panel sets both boxes). */
    func setOptions(matchCase: Bool, wholeWord: Bool) {
        guard matchCase != self.matchCase || wholeWord != self.wholeWord
        else { return }
        batching = true
        self.matchCase = matchCase
        self.wholeWord = wholeWord
        batching = false
        rebuild()
    }

    init(state: EditState) {
        self.state = state
    }

    func setFindRange(_ r: BrdFindRange) {
        range = r
        rebuild()
    }

    /* rebuild=false keeps the current list: the caller is about to edit
     * the document and its debounced refresh will recollect anyway. */
    func clearFindRange(rebuild: Bool = true) {
        guard range.active else { return }
        range = BrdFindRange()
        state.findClear()
        if rebuild { self.rebuild() }
    }

    var hasQuery: Bool { !queryBytes.isEmpty }

    var status: String {
        guard hasQuery else { return "" }
        if collectFailed { return "\u{2014}" }
        if total == 0 { return rank > 0 ? "\(rank) of ?" : "No results" }
        return "\(rank) of \(total)"
    }

    /* MARK: - Navigation */

    @discardableResult
    func next() -> Bool { find(backward: false) }

    @discardableResult
    func previous() -> Bool { find(backward: true) }

    @discardableResult
    func find(backward: Bool) -> Bool {
        guard hasQuery else {
            state.findClear()
            collect()
            return false
        }
        if !matchesFresh { collect() }
        let result = queryBytes.withUnsafeBufferPointer { bp -> BrdEditFind in
            let q = BrdFindQuery(flags: flags, bytes: bp.baseAddress,
                                 len: UInt32(bp.count), range: range)
            return state.findNext(q, backward: backward, wrap: true)
        }
        rank = Int(result.rank)
        total = Int(result.total)
        if total == Int(BRD_FIND_TOTAL_UNKNOWN) {
            let counted = queryBytes.withUnsafeBufferPointer { bp -> Int32? in
                let q = BrdFindQuery(flags: flags, bytes: bp.baseAddress,
                                     len: UInt32(bp.count), range: range)
                return state.findTotal(q)
            }
            if let counted = counted {
                total = Int(counted)
                collectFailed = false
            } else {
                total = 0
                collectFailed = true
            }
        }
        return result.found
    }

    /* MARK: - Replace */

    enum ReplaceFailure: Equatable {
        case none
        case invalidText       /* CR in the replacement */
        case multiLineMatch    /* a pattern spanning lines has no replace path */
        case editFailed
    }
    private(set) var replaceFailure: ReplaceFailure = .none

    @discardableResult
    func replaceCurrent(with text: String) -> Bool {
        replaceFailure = .none
        guard let hit = current else { return false }
        guard let replacement = replacementBytes(text) else {
            replaceFailure = .invalidText
            return false
        }
        guard hit.end_row == hit.row else {
            replaceFailure = .multiLineMatch
            return false
        }
        if replacement.contains(0x0A) {
            guard state.replaceMatches([hit], newBytes: replacement) else {
                replaceFailure = .editFailed
                return false
            }
        } else {
            guard state.replaceSpan(row: hit.row, col: hit.col,
                                    oldLen: hit.len,
                                    newBytes: replacement) else {
                replaceFailure = .editFailed
                return false
            }
        }
        state.findClear()
        rank = 0
        collect()
        return true
    }

    /* Returns the number of replacements, -1 when the replacement text is
     * not representable in the line model, -2 when a match spans lines
     * (a multi-line pattern is search-only), or -3 when the match
     * collection or the replacement failed (replaceFailure is
     * .editFailed). */
    @discardableResult
    func replaceAll(with text: String) -> Int {
        replaceFailure = .none
        guard hasQuery else { return 0 }
        guard let replacement = replacementBytes(text) else {
            replaceFailure = .invalidText
            return -1
        }
        var raw: UnsafeMutablePointer<BrdFindMatch>?
        var count: Int32 = 0
        let flags = self.flags
        let doc = state.doc
        let ok = queryBytes.withUnsafeBufferPointer { bp -> Bool in
            var q = BrdFindQuery(flags: flags, bytes: bp.baseAddress, len: UInt32(bp.count), range: range)
            return brd_find_collect(doc, &q, &raw, &count)
        }
        guard ok else {
            replaceFailure = .editFailed
            return -3
        }
        guard let all = raw else { return 0 }
        let hits = Array(UnsafeBufferPointer(start: all, count: Int(count)))
        free(raw)
        guard !hits.isEmpty else { return 0 }
        if hits.contains(where: { $0.end_row != $0.row }) {
            replaceFailure = .multiLineMatch
            return -2
        }
        guard state.replaceMatches(hits, newBytes: replacement) else {
            replaceFailure = .editFailed
            return -3
        }
        state.findClear()
        rank = 0
        collect()
        return hits.count
    }

    /* MARK: - Matches */

    /* Recollect after a document change; the panel calls it before using
     * `matches` and the view can call it after its own edits. */
    func invalidate() {
        state.findClear()
        collect()
    }

    private func rebuild() {
        queryBytes = sanitize(query, allowEmpty: true) ?? []
        state.findClear()
        rank = 0
        collect()
    }

    private func collect() {
        collectCount += 1
        guard !queryBytes.isEmpty else {
            matches = []
            total = 0
            rank = 0
            collectFailed = false
            collectedVersion = state.doc.pointee.content_version
            collectFresh = true
            return
        }
        let collected = queryBytes.withUnsafeBufferPointer {
            bp -> (matches: [BrdFindMatch], total: Int32)? in
            let q = BrdFindQuery(flags: flags, bytes: bp.baseAddress,
                                 len: UInt32(bp.count), range: range)
            return state.findCollect(q, cap: Int32(Self.highlightCap))
        }
        guard let collected else {
            matches = []
            total = 0
            collectFailed = true
            collectFresh = false
            return
        }
        collectFailed = false
        matches = collected.matches
        total = Int(collected.total)
        collectedVersion = state.doc.pointee.content_version
        collectFresh = true
        if state.findHit() == nil { rank = 0 }
    }

    /* The match list depends on the query, the flags and the document, and
     * all three recollect on change; a navigation press only moves `rank`. */
    private var matchesFresh: Bool {
        collectFresh
            && collectedVersion == state.doc.pointee.content_version
    }

    private var flags: UInt32 {
        var value: UInt32 = 0
        if matchCase { value |= 1 }     /* BRD_FIND_MATCH_CASE */
        if wholeWord { value |= 2 }     /* BRD_FIND_WHOLE_WORD */
        return value
    }

    /* Query and replacement share one convention: a literal "\n" (what
     * Cmd+Enter inserts) and a real LF both stand for a line break; "\\"
     * yields one backslash. CR is rejected. */
    private func unescaped(_ text: String) -> [UInt8]? {
        let raw = Array(text.utf8)
        var bytes: [UInt8] = []
        bytes.reserveCapacity(raw.count)
        var i = 0
        while i < raw.count {
            let b = raw[i]
            if b == 0x5C, i + 1 < raw.count {
                let next = raw[i + 1]
                if next == 0x6E { bytes.append(0x0A); i += 2; continue }
                if next == 0x5C { bytes.append(0x5C); i += 2; continue }
            }
            if b == 0x0D { return nil }
            bytes.append(b)
            i += 1
        }
        return bytes
    }

    /* Replacement text through the external sanitizer. */
    private func replacementBytes(_ text: String) -> [UInt8]? {
        guard let bytes = unescaped(text) else { return nil }
        if bytes.isEmpty { return [] }
        var length = 0
        let out = bytes.withUnsafeBufferPointer {
            brd_sesc_sanitize_external($0.baseAddress, $0.count, &length)
        }
        guard let out else { return nil }
        defer { free(out) }
        return Array(UnsafeBufferPointer(start: out, count: length))
    }

    /* External UTF-8 -> internal bytes (escapes are invisible to search
     * and safe for replacement). An empty text is an absent query. */
    private func sanitize(_ text: String, allowEmpty: Bool) -> [UInt8]? {
        guard let bytes = unescaped(text) else { return nil }
        if bytes.isEmpty { return allowEmpty ? [] : nil }
        var length = 0
        let raw = bytes.withUnsafeBufferPointer {
            brd_sesc_sanitize_external($0.baseAddress, $0.count, &length)
        }
        guard let raw = raw else { return nil }
        let out = Array(UnsafeBufferPointer(start: raw, count: length))
        free(raw)
        if out.isEmpty && !allowEmpty { return nil }
        return out
    }
}
