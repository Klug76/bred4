import Foundation

enum FileDropPolicy {
    private static func isLocalFileURL(_ url: URL) -> Bool {
        guard url.isFileURL else { return false }
        if let host = url.host, !host.isEmpty, host != "localhost" {
            return false
        }
        return true
    }

    static func firstFileURL(from urls: [URL]) -> URL? {
        for url in urls where isLocalFileURL(url) {
            if MacFileStat.isDirectory(url.path) { continue }
            return url
        }
        return nil
    }

    static func firstDropURL(from urls: [URL]) -> URL? {
        if let file = firstFileURL(from: urls) { return file }
        return urls.first { isLocalFileURL($0) }
    }

    static func targetsCurrent(path: String, currentPath: String?) -> Bool {
        guard let currentPath = currentPath else { return false }
        return MacFileStat.sameFile(path, currentPath)
    }
}
