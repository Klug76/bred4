import AppKit
import Darwin
import Foundation

/* Cross-process open-file registry. The drop flow checks it before
 * spawning and each instance claims its path before creating a window, so
 * one file never gets two windows (О6). State lives in Application Support;
 * every mutation is atomic and best-effort: a lock timeout or a bad file
 * only costs a possible duplicate window, never the drop itself. */
final class OpenFileRegistry {
    private let fileURL: URL
    private let lockURL: URL
    private let bundleID: String
    private let pid: Int32 = getpid()

    init?(fileURL: URL? = nil) {
        if let fileURL = fileURL {
            self.fileURL = fileURL
        } else {
            guard let base = FileManager.default.urls(
                for: .applicationSupportDirectory, in: .userDomainMask).first
            else { return nil }
            self.fileURL = base
                .appendingPathComponent("Bred4", isDirectory: true)
                .appendingPathComponent("open.json")
        }
        lockURL = self.fileURL.appendingPathExtension("lock")
        bundleID = Bundle.main.bundleIdentifier ?? "com.bred4.app"
    }

    @discardableResult
    func setCurrent(path: String?) -> Bool {
        withLock { entries in
            store(OpenRegistryPolicy.replacingSelf(
                OpenRegistryPolicy.prune(entries, isLive: isLive),
                pid: pid, bundle: bundleID, path: path))
        } ?? false
    }

    /* A live other instance owns the path: its pid comes back so the caller
     * can activate it; otherwise the path is claimed here. */
    func claim(path: String) -> Int32? {
        withLock { entries in
            let live = OpenRegistryPolicy.prune(entries, isLive: isLive)
            if let owner = OpenRegistryPolicy.owner(of: path, in: live,
                                                    selfPid: pid,
                                                    isSamePath: samePath) {
                return owner.pid
            }
            _ = store(OpenRegistryPolicy.replacingSelf(
                live, pid: pid, bundle: bundleID, path: path))
            return nil
        }
    }

    func owner(of path: String) -> Int32? {
        withLock { entries in
            OpenRegistryPolicy.owner(
                of: path,
                in: OpenRegistryPolicy.prune(entries, isLive: isLive),
                selfPid: pid, isSamePath: samePath)?.pid
        }
    }

    private func withLock<T>(_ body: ([OpenRegistryPolicy.Entry]) -> T?) -> T? {
        try? FileManager.default.createDirectory(
            at: fileURL.deletingLastPathComponent(),
            withIntermediateDirectories: true)
        let fd = open(lockURL.path, O_CREAT | O_RDWR, 0o600)
        guard fd >= 0 else { return nil }
        defer { close(fd) }
        guard acquire(fd) else {
            MacLog.event("registry: lock busy")
            return nil
        }
        defer { flock(fd, LOCK_UN) }
        return body(load())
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

    private func load() -> [OpenRegistryPolicy.Entry] {
        guard let data = try? Data(contentsOf: fileURL),
              let entries = OpenRegistryPolicy.decode(data) else { return [] }
        return entries
    }

    @discardableResult
    private func store(_ entries: [OpenRegistryPolicy.Entry]) -> Bool {
        guard let data = OpenRegistryPolicy.encode(entries) else { return false }
        try? FileManager.default.createDirectory(
            at: fileURL.deletingLastPathComponent(),
            withIntermediateDirectories: true)
        do {
            try data.write(to: fileURL, options: .atomic)
            return true
        } catch {
            MacLog.event("registry: write failed")
            return false
        }
    }

    private func isLive(_ entry: OpenRegistryPolicy.Entry) -> Bool {
        if entry.pid == pid { return true }
        if kill(entry.pid, 0) != 0 && errno != EPERM { return false }
        guard let app = NSRunningApplication(processIdentifier: entry.pid)
        else { return false }
        return app.bundleIdentifier == entry.bundle
    }

    private func samePath(_ a: String, _ b: String) -> Bool {
        let sa = (a as NSString).standardizingPath
        let sb = (b as NSString).standardizingPath
        if sa.caseInsensitiveCompare(sb) == .orderedSame { return true }
        return MacFileStat.sameFile(a, b)
    }
}
