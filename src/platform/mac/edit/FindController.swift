import Bred4Core
import Foundation

/* Headless find/replace over the core search: one linear pass answers
 * next/previous, the N-of-M counter and the highlight list, so they can
 * never disagree. The panel is a thin AppKit shell around this class; the
 * tests drive it without NSApplication. */
final class FindController {
    /* Match highlight cap: a pathological query ("e" in a megabyte file)
     * must not turn every frame into a full scan of the list. */
    static let highlightCap = 20000

    private let state: EditState
    private(set) var queryBytes: [UInt8] = []
    private(set) var matches: [BrdFindMatch] = []
    private(set) var current: BrdFindMatch?
    private(set) var total = 0
    private(set) var rank = 0
    private var collectedVersion: UInt32 = 0
    private var collectFresh = false
    /* Find in Selection: a snapshot of the pane's stream selection taken
     * when the toggle is turned on; any edit, pane switch or panel close
     * drops it, like the win widget. */
    private(set) var range = BrdFindRange()
    var inSelection: Bool { range.active }

    var query = "" {
        didSet { rebuild() }
    }
    var matchCase = false {
        didSet { rebuild() }
    }
    var wholeWord = false {
        didSet { rebuild() }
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
        if rebuild { self.rebuild() }
    }

    var hasQuery: Bool { !queryBytes.isEmpty }

    var status: String {
        guard hasQuery else { return "" }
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
        guard !queryBytes.isEmpty else {
            matches = []
            total = 0
            rank = 0
            current = nil
            return false
        }
        if !matchesFresh { collect() }
        var hit = BrdFindMatch()
        var rank: Int32 = 0
        let flags = self.flags
        let doc = state.documentPointer
        var fromRow = state.view.caret_row
        var fromCol = UInt32(max(0, state.view.caret_col))
        /* The caret sits on the far edge of the current hit; next starts
         * after the hit, previous before it, like win_edit_find. */
        if let hit = current,
           (fromRow > hit.row || (fromRow == hit.row && fromCol >= hit.col)),
           (fromRow < hit.end_row
            || (fromRow == hit.end_row && fromCol <= hit.end_col)) {
            fromRow = backward ? hit.row : hit.end_row
            fromCol = backward ? hit.col : hit.end_col
        }

        var found = queryBytes.withUnsafeBufferPointer { bp -> Bool in
            var q = BrdFindQuery(flags: flags, bytes: bp.baseAddress, len: UInt32(bp.count), range: range)
            return brd_find_next(doc, &q, fromRow, fromCol, backward,
                                 &hit, &rank)
        }
        if !found {
            let wrapRow: Int32
            let wrapCol: UInt32
            if range.active {
                /* wrap stays inside the captured selection */
                wrapRow = backward ? range.row1 : range.row0
                wrapCol = backward ? range.col1 : range.col0
            } else {
                wrapRow = backward ? state.lineCount : 0
                wrapCol = 0
            }
            found = queryBytes.withUnsafeBufferPointer { bp -> Bool in
                var q = BrdFindQuery(flags: flags, bytes: bp.baseAddress, len: UInt32(bp.count), range: range)
                return brd_find_next(doc, &q, wrapRow, wrapCol, backward,
                                     &hit, &rank)
            }
        }
        self.rank = Int(rank)
        guard found else {
            /* Both the caret-to-edge and the wrap pass missed: no match. */
            total = 0
            rank = 0
            current = nil
            return false
        }
        current = hit
        state.selectMatch(row: hit.row, col: hit.col, endRow: hit.end_row,
                          endCol: hit.end_col, backward: backward)
        return true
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
        current = nil
        rank = 0
        collect()
        return true
    }

    /* Returns the number of replacements, -1 when the replacement text is
     * not representable in the line model, or -2 when a match spans lines
     * (a multi-line pattern is search-only). */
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
        let doc = state.documentPointer
        let ok = queryBytes.withUnsafeBufferPointer { bp -> Bool in
            var q = BrdFindQuery(flags: flags, bytes: bp.baseAddress, len: UInt32(bp.count), range: range)
            return brd_find_collect(doc, &q, &raw, &count)
        }
        guard ok, let all = raw else { return 0 }
        let hits = Array(UnsafeBufferPointer(start: all, count: Int(count)))
        free(raw)
        guard !hits.isEmpty else { return 0 }
        if hits.contains(where: { $0.end_row != $0.row }) {
            replaceFailure = .multiLineMatch
            return -2
        }
        guard state.replaceMatches(hits, newBytes: replacement) else {
            replaceFailure = .editFailed
            return 0
        }
        current = nil
        rank = 0
        collect()
        return hits.count
    }

    /* MARK: - Matches */

    /* Recollect after a document change; the panel calls it before using
     * `matches` and the view can call it after its own edits. */
    func invalidate() {
        collect()
    }

    private func rebuild() {
        queryBytes = sanitize(query, allowEmpty: true) ?? []
        current = nil
        rank = 0
        collect()
    }

    private func collect() {
        guard !queryBytes.isEmpty else {
            matches = []
            total = 0
            rank = 0
            current = nil
            collectedVersion = state.documentPointer.pointee.content_version
            collectFresh = true
            return
        }
        var raw: UnsafeMutablePointer<BrdFindMatch>?
        var count: Int32 = 0
        let flags = self.flags
        let doc = state.documentPointer
        let ok = queryBytes.withUnsafeBufferPointer { bp -> Bool in
            var q = BrdFindQuery(flags: flags, bytes: bp.baseAddress, len: UInt32(bp.count), range: range)
            return brd_find_collect(doc, &q, &raw, &count)
        }
        guard ok, let all = raw else {
            matches = []
            total = 0
            collectFresh = false
            return
        }
        let n = Int(count)
        let keep = min(n, Self.highlightCap)
        matches = Array(UnsafeBufferPointer(start: all, count: keep))
        free(raw)
        total = n
        collectedVersion = doc.pointee.content_version
        collectFresh = true
        if let hit = current,
           !matches.contains(where: { same($0, hit) }) {
            current = nil
            rank = 0
        }
    }

    /* The match list depends on the query, the flags and the document, and
     * all three recollect on change; a navigation press only moves `rank`. */
    private var matchesFresh: Bool {
        collectFresh
            && collectedVersion == state.documentPointer.pointee.content_version
    }

    private var flags: UInt32 {
        var value: UInt32 = 0
        if matchCase { value |= 1 }     /* BRD_FIND_MATCH_CASE */
        if wholeWord { value |= 2 }     /* BRD_FIND_WHOLE_WORD */
        return value
    }

    private func same(_ a: BrdFindMatch, _ b: BrdFindMatch) -> Bool {
        a.row == b.row && a.col == b.col && a.len == b.len
            && a.end_row == b.end_row && a.end_col == b.end_col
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
