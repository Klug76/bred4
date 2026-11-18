import Bred4Core
import Foundation

/* Recent-files list kept in Application Support. The core owns the text
 * format (brd_mru_serialize/parse); this store owns the location and the
 * file access, and is one of the few mac modules allowed to touch the
 * filesystem (see check_fs_policy_mac.cmake). */
final class MruStore {
    private(set) var mru = BrdMru()
    private let fileURL: URL

    init?(fileURL: URL? = nil) {
        if let fileURL = fileURL {
            self.fileURL = fileURL
        } else {
            guard let base = FileManager.default.urls(for: .applicationSupportDirectory,
                                                      in: .userDomainMask).first
            else { return nil }
            self.fileURL = base
                .appendingPathComponent("Bred4", isDirectory: true)
                .appendingPathComponent("mru.ini")
        }
        brd_mru_init(&mru)
        load()
    }

    deinit {
        brd_mru_free(&mru)
    }

    /* MARK: - Queries */

    var paths: [String] {
        guard let items = mru.items else { return [] }
        return (0..<Int(mru.count)).compactMap { index in
            guard let path = items[index].path else { return nil }
            return String(cString: path)
        }
    }

    /* MARK: - Mutations (each one persists) */

    func touch(path: String) {
        _ = path.withCString { brd_mru_touch(&mru, $0, nil) }
        save()
    }

    func remove(path: String) {
        _ = path.withCString { brd_mru_remove(&mru, $0) }
        save()
    }

    func clear() {
        brd_mru_clear(&mru)
        save()
    }

    /* MARK: - Persistence */

    private func load() {
        guard let data = try? Data(contentsOf: fileURL), !data.isEmpty,
              let bytes = data.withUnsafeBytes({ $0.baseAddress }) else { return }
        _ = brd_mru_parse(&mru, bytes.assumingMemoryBound(to: CChar.self), data.count)
    }

    @discardableResult
    private func save() -> Bool {
        var len = 0
        guard let raw = brd_mru_serialize(&mru, &len) else { return false }
        let data = Data(bytes: raw, count: len)
        free(raw)
        try? FileManager.default.createDirectory(at: fileURL.deletingLastPathComponent(),
                                                 withIntermediateDirectories: true)
        do {
            try data.write(to: fileURL, options: .atomic)
        } catch {
            return false
        }
        return true
    }
}
