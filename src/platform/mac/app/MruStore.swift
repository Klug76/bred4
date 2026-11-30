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
        brd_mru_set_fold_case(&mru, true)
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

    /* Store the path with the pane view (caret, affinity, scroll) and the
     * encoding when the caller has them; a nil view keeps whatever the
     * existing entry carried. */
    func touch(path: String, view: BrdViewPersist? = nil,
               encoding: Int32 = -1) {
        if let view = view {
            var entry = BrdMruEntry()
            entry.encoding = encoding
            entry.view = view
            _ = path.withCString { brd_mru_touch(&mru, $0, &entry) }
        } else {
            _ = path.withCString { brd_mru_touch(&mru, $0, nil) }
        }
        save()
    }

    func view(for path: String) -> BrdViewPersist? {
        guard let items = mru.items else { return nil }
        for index in 0..<Int(mru.count) {
            guard let stored = items[index].path else { continue }
            let candidate = String(cString: stored)
            if candidate.compare(path, options: .caseInsensitive) != .orderedSame {
                continue
            }
            var view = items[index].view
            return brd_view_persist_valid(&view) ? view : nil
        }
        return nil
    }

    /* The encoding last used for this path (or -1/AUTO for entries written
     * without one); callers validate it before passing it to DocLoader. */
    func encoding(for path: String) -> Int32? {
        guard let items = mru.items else { return nil }
        for index in 0..<Int(mru.count) {
            guard let stored = items[index].path else { continue }
            let candidate = String(cString: stored)
            if candidate.compare(path, options: .caseInsensitive) != .orderedSame {
                continue
            }
            return items[index].encoding
        }
        return nil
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
