import Bred4Core
import Darwin
import Foundation

/* Recent-files list kept in Application Support. The core owns the text
 * format (brd_mru_serialize/parse); this store owns the location and the
 * file access, and is one of the few mac modules allowed to touch the
 * filesystem (see check_fs_policy_mac.cmake). Every mutation takes the
 * inter-process lock and merges the disk list first, so several instances
 * never overwrite each other's entries. */
final class MruStore {
    private(set) var mru = BrdMru()
    private let fileURL: URL
    private let lockURL: URL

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
        lockURL = self.fileURL.appendingPathExtension("lock")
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
        commit {
            if let view = view {
                var entry = BrdMruEntry()
                entry.encoding = encoding
                entry.view = view
                _ = path.withCString { brd_mru_touch(&mru, $0, &entry) }
            } else {
                _ = path.withCString { brd_mru_touch(&mru, $0, nil) }
            }
        }
    }

    /* One lock and one save for a whole batch; the reverse order leaves the
     * first path on top. */
    func touchBatch(paths: [String]) {
        guard !paths.isEmpty else { return }
        commit {
            for path in DropBatchPolicy.stampOrder(paths) {
                _ = path.withCString { brd_mru_touch(&mru, $0, nil) }
            }
        }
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
        commit(memoryOnLockFailure: false) {
            _ = path.withCString { brd_mru_remove(&mru, $0) }
        }
    }

    /* An explicit Clear wipes the shared list; merging here would resurrect
     * the entries another instance wrote. */
    func clear() {
        commit(merge: false, memoryOnLockFailure: false) {
            brd_mru_clear(&mru)
        }
    }

    /* MARK: - Persistence */

    private func load() {
        guard let data = try? Data(contentsOf: fileURL), !data.isEmpty,
              let bytes = data.withUnsafeBytes({ $0.baseAddress }) else { return }
        _ = brd_mru_parse(&mru, bytes.assumingMemoryBound(to: CChar.self), data.count)
    }

    private func mergeDisk() {
        guard let data = try? Data(contentsOf: fileURL), !data.isEmpty,
              let bytes = data.withUnsafeBytes({ $0.baseAddress }) else {
            return
        }
        var disk = BrdMru()
        brd_mru_init(&disk)
        brd_mru_set_fold_case(&disk, true)
        defer { brd_mru_free(&disk) }
        guard brd_mru_parse(&disk, bytes.assumingMemoryBound(to: CChar.self),
                            data.count), disk.count > 0 else { return }
        brd_mru_merge(&mru, &disk)
    }

    private func commit(merge: Bool = true, memoryOnLockFailure: Bool = true,
                        _ mutate: () -> Void) {
        let written = withStateLock { () -> Bool in
            if merge { mergeDisk() }
            mutate()
            return writeLocked()
        }
        if written == nil {
            /* touch keeps its entry in memory like the Win32 list; clear and
             * remove must not: the next merge would resurrect them. */
            if memoryOnLockFailure {
                mutate()
                MacLog.event("mru: lock unavailable, memory only")
            } else {
                MacLog.event("mru: lock unavailable, skipped")
            }
        } else if written != true {
            MacLog.event("mru: save skipped")
        }
    }

    private func withStateLock<T>(_ body: () -> T?) -> T? {
        try? FileManager.default.createDirectory(
            at: fileURL.deletingLastPathComponent(),
            withIntermediateDirectories: true)
        let fd = open(lockURL.path, O_CREAT | O_RDWR, 0o600)
        guard fd >= 0 else { return nil }
        defer { close(fd) }
        guard acquire(fd) else { return nil }
        defer { flock(fd, LOCK_UN) }
        return body()
    }

    private func acquire(_ fd: Int32) -> Bool {
        let deadline = DispatchTime.now().uptimeNanoseconds + 250_000_000
        while true {
            if flock(fd, LOCK_EX | LOCK_NB) == 0 { return true }
            if errno != EWOULDBLOCK && errno != EAGAIN { return false }
            if DispatchTime.now().uptimeNanoseconds >= deadline { return false }
            usleep(10_000)
        }
    }

    @discardableResult
    private func writeLocked() -> Bool {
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
