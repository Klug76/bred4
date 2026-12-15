import Foundation

enum FileDropPolicy {
    static let itemLimit = 512

    struct Selection: Equatable {
        enum Refusal: Equatable {
            case tooMany
        }

        var files: [URL] = []
        var folders: [URL] = []
        var refusal: Refusal?

        var file: URL? { files.first }
    }

    private static func isLocalFileURL(_ url: URL) -> Bool {
        guard url.isFileURL else { return false }
        if let host = url.host, !host.isEmpty, host != "localhost" {
            return false
        }
        return true
    }

    static func localURLCount(in urls: [URL]) -> Int {
        urls.reduce(0) { $0 + (isLocalFileURL($1) ? 1 : 0) }
    }

    static func hasLocalFileURL(in urls: [URL]) -> Bool {
        urls.contains(where: isLocalFileURL)
    }

    /* No count for an empty or over-limit drag: the default badge is
     * better than a "0 items" or a number the drop will refuse. */
    static func badgeCount(forLocalItems count: Int) -> Int? {
        count >= 1 && count <= itemLimit ? count : nil
    }

    static func select(from urls: [URL]) -> Selection {
        let local = urls.filter(isLocalFileURL)
        guard local.count <= itemLimit else {
            return Selection(refusal: .tooMany)
        }
        var pick = Selection()
        var seen = Set<String>()
        for url in local {
            guard seen.insert(url.standardizedFileURL.path).inserted else {
                continue
            }
            if MacFileStat.isDirectory(url.path) {
                pick.folders.append(url)
            } else {
                pick.files.append(url)
            }
        }
        return pick
    }

    static func targetsCurrent(path: String, currentPath: String?) -> Bool {
        guard let currentPath = currentPath else { return false }
        return MacFileStat.sameFile(path, currentPath)
    }
}
