import Foundation

/* Short path for menus and alerts: the Win32 win_path_brief rules with
 * the tty glyphs — the root, "…/" and a tail grown backwards by whole
 * path components up to 60% of the content budget; the leaf always
 * survives whole (when even it does not fit, the end of the leaf does,
 * keeping its extension). The budget counts characters, not bytes.
 */
enum PathBrief {
    static func brief(_ path: String, maxChars: Int) -> String {
        let chars = Array(path)
        if chars.count <= maxChars { return path }
        if maxChars <= 3 { return String(chars.suffix(max(0, maxChars))) }
        let root = path.hasPrefix("/") ? "/" : ""
        let rootLen = root.count
        /* "…/" costs two of the budget; head and tail share the rest. */
        let avail = maxChars - 2
        guard avail > rootLen else {
            return String(chars.suffix(maxChars))
        }
        guard let lastSlash = path.lastIndex(of: "/") else {
            return String(chars.suffix(maxChars))
        }
        let leafStart = path.index(after: lastSlash)
        let leaf = Array(path[leafStart...])
        if leaf.count > avail {
            /* Even the leaf is too long: its end wins, so the extension
             * survives. */
            let endBudget = maxChars - rootLen - 2
            return root + "…/" + String(leaf.suffix(max(0, endBudget)))
        }
        var tail = String(leaf)
        var tailLen = leaf.count
        let target = avail * 3 / 5
        /* The leaf's own separator already carries the joining "/", so
         * the first component starts before it. */
        var from = lastSlash
        while tailLen < target, let slash = prevSlash(path, before: from) {
            let component = String(path[path.index(after: slash)..<from])
            let add = component.count + 1   /* the joining separator */
            if tailLen + add > target { break }
            tail = component + "/" + tail
            tailLen += add
            from = slash
        }
        let headAvail = avail - tailLen
        let head = headAvail > rootLen ? String(chars.prefix(headAvail)) : root
        return head + "…/" + tail
    }

    private static func prevSlash(_ path: String,
                                  before i: String.Index) -> String.Index? {
        path[..<i].lastIndex(of: "/")
    }
}
