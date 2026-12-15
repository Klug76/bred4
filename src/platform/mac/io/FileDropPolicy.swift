import Foundation

enum FileDropPolicy {
    struct Selection: Equatable {
        var file: URL?
        var folders: Int = 0
    }

    private static func isLocalFileURL(_ url: URL) -> Bool {
        guard url.isFileURL else { return false }
        if let host = url.host, !host.isEmpty, host != "localhost" {
            return false
        }
        return true
    }

    static func hasLocalFileURL(in urls: [URL]) -> Bool {
        urls.contains(where: isLocalFileURL)
    }

    static func select(from urls: [URL]) -> Selection {
        var pick = Selection()
        for url in urls where isLocalFileURL(url) {
            if MacFileStat.isDirectory(url.path) {
                pick.folders += 1
            } else if pick.file == nil {
                pick.file = url
            }
        }
        return pick
    }

    static func targetsCurrent(path: String, currentPath: String?) -> Bool {
        guard let currentPath = currentPath else { return false }
        return MacFileStat.sameFile(path, currentPath)
    }
}
