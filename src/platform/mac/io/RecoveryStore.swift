import Bred4Core
import Foundation
import Darwin

/* Session recovery containers: the core document snapshot wrapped in the
 * mac save metadata (UTF-8 path, encoding/BOM/EOL policy, disk baseline,
 * pane view). Files live in Application Support/Bred4/Recovery (override:
 * BRED4_RECOVERY_DIR) and are replaced atomically. This store is the only
 * mac module that touches the recovery directory; it never stats a path
 * taken from a container header (see check_fs_policy_mac.cmake). */
final class RecoveryStore {
    struct Info {
        var path = ""
        var encoding: BrdEncoding = BRD_ENC_UTF8
        var bom = false
        var eolPolicy: BrdEol = BRD_EOL_NONE
        var disk: MacFileStat = .inaccessible
        var view = BrdViewPersist()
        var timeUnix: UInt64 = 0
    }

    struct Candidate {
        let url: URL
        let info: Info
    }

    struct Loaded {
        let url: URL
        let info: Info
        let pool: OpaquePointer
        let file: UnsafeMutablePointer<BrdFile>?
        let doc: UnsafeMutablePointer<BrdDoc>
    }

    /* "MCR4" — deliberately different from the Win32 container magic. */
    private static let magic: UInt32 = 0x3452_434D
    private static let version: UInt16 = 2
    private static let legacyVersion: UInt16 = 1
    /* v1: through path_len; v2 inserts the header CRC after path_len. */
    private static let preSizeV1 = 28
    private static let preSize = 32
    private static let postSize = 88
    private static let pathCap = 64 * 1024
    /* The internal form may be up to 3x the raw file (every byte an
     * escape), plus the container and snapshot headers. */
    private static let maxBytes = 3 * 256 * 1024 * 1024 + 4096
    private static let staleTempSecs: TimeInterval = 86400

    private(set) var directory: URL?

    init(directory: URL? = nil) {
        if let directory = directory {
            self.directory = Self.normalized(directory)
        } else if let raw = Self.environment("BRED4_RECOVERY_DIR"), !raw.isEmpty {
            self.directory = Self.normalized(
                URL(fileURLWithPath: raw, isDirectory: true))
        } else if let base = FileManager.default
                    .urls(for: .applicationSupportDirectory,
                          in: .userDomainMask).first {
            self.directory = Self.normalized(
                base.appendingPathComponent("Bred4", isDirectory: true)
                    .appendingPathComponent("Recovery", isDirectory: true))
        } else {
            self.directory = nil
        }
    }

    /* MARK: - Queries */

    func newest() -> Candidate? {
        candidates().first
    }

    /* Paths are compared as stored strings, never through the filesystem:
     * a header path is metadata (fs policy class 3). The comparison is
     * case-insensitive like the Win32 ordinal compare and precomposed so
     * an NFD path from a panel still matches an NFC one. */
    func newest(forPath path: String) -> Candidate? {
        candidates().first { Self.samePath($0.info.path, path) }
    }

    static func samePath(_ stored: String, _ requested: String) -> Bool {
        guard !stored.isEmpty, !requested.isEmpty else { return false }
        let a = stored.precomposedStringWithCanonicalMapping
        let b = requested.precomposedStringWithCanonicalMapping
        return a.compare(b, options: .caseInsensitive) == .orderedSame
    }

    /* MARK: - Load */

    func load(_ candidate: Candidate) -> Loaded? {
        guard let (info, blob) = Self.readFile(candidate.url) else {
            MacLog.event("recovery: unreadable \(candidate.url.lastPathComponent)")
            return nil
        }
        guard let pool = flo_pool_create(512, mac_vmem_ops()) else {
            MacLog.event("recovery: pool create failed")
            return nil
        }
        let doc = blob.withUnsafeBytes { raw -> UnsafeMutablePointer<BrdDoc>? in
            guard let base = raw.baseAddress else { return nil }
            return brd_doc_from_snapshot(base.assumingMemoryBound(to: UInt8.self),
                                         raw.count, pool)
        }
        guard let doc = doc else {
            flo_pool_destroy(pool)
            MacLog.event("recovery: snapshot rejected by core")
            return nil
        }
        brd_cells_max_prime(doc)
        return Loaded(url: candidate.url, info: info, pool: pool,
                      file: doc.pointee.file, doc: doc)
    }

    /* MARK: - Write / delete */

    /* Writes the document with its metadata and view. A tracked file is
     * replaced in place so a restored session keeps one recovery file;
     * otherwise a fresh rec-<pid>-<time>.brd is picked. */
    func write(doc: UnsafeMutablePointer<BrdDoc>, info: Info,
               replacing existing: URL?) -> URL? {
        guard let directory = preparedDirectory(create: true) else { return nil }

        var view = info.view
        if !brd_view_persist_valid(&view) {
            brd_view_persist_init(&view)
            view.flags = BRD_VIEW_HAS_CARET
        }

        let pathBytes = Array(info.path.utf8)
        guard pathBytes.count <= Self.pathCap else { return nil }
        let headerSize = Self.preSize + pathBytes.count + Self.postSize

        var snapLen = 0
        guard let snap = brd_doc_snapshot(doc, &snapLen), snapLen > 0 else {
            MacLog.event("recovery: snapshot failed")
            return nil
        }
        defer { free(snap) }
        guard snapLen <= Self.maxBytes,
              headerSize + snapLen <= Self.maxBytes else {
            MacLog.event("recovery: snapshot too large (\(snapLen) bytes)")
            return nil
        }

        var header = Data()
        header.reserveCapacity(headerSize)
        Self.appendU32(&header, Self.magic)
        Self.appendU16(&header, Self.version)
        Self.appendU16(&header, 0)
        Self.appendU32(&header, UInt32(headerSize))
        Self.appendU32(&header, UInt32(snapLen))
        Self.appendU64(&header, UInt64(Date().timeIntervalSince1970))
        Self.appendU32(&header, UInt32(pathBytes.count))
        Self.appendU32(&header, 0)          /* header CRC, patched below */
        header.append(contentsOf: pathBytes)
        Self.appendU32(&header, info.encoding.rawValue)
        Self.appendU32(&header, info.bom ? 1 : 0)
        Self.appendU32(&header, info.eolPolicy.rawValue)
        Self.appendU32(&header, Self.diskCode(info.disk.state))
        Self.appendU64(&header, info.disk.size)
        Self.appendI64(&header, info.disk.mtimeSec)
        Self.appendI64(&header, info.disk.mtimeNsec)
        Self.appendU32(&header, view.flags)
        Self.appendI32(&header, view.caret_row)
        Self.appendI32(&header, view.caret_col)
        Self.appendI32(&header, view.caret_cell)
        Self.appendU64(&header, view.src_off)
        Self.appendU64(&header, view.src_line_off)
        Self.appendU32(&header, UInt32(view.src_at_eol))
        Self.appendU32(&header, UInt32(view.caret_affinity))
        Self.appendI32(&header, view.h_scroll)
        Self.appendI32(&header, view.v_scroll)
        guard header.count == headerSize else { return nil }
        var headerBytes = [UInt8](header)
        var crc = Self.headerCrc(headerBytes).littleEndian
        withUnsafeBytes(of: &crc) {
            headerBytes.replaceSubrange(Self.preSizeV1..<Self.preSize,
                                        with: $0)
        }

        let target = existing ?? Self.newFileURL(in: directory)
        guard let target = target else {
            MacLog.event("recovery: cannot pick a file name")
            return nil
        }

        var template = Array((directory.path + "/.rec-tmp.XXXXXX").utf8CString)
        let fd = template.withUnsafeMutableBufferPointer { buf -> Int32 in
            guard let base = buf.baseAddress else { return -1 }
            return mkstemp(base)
        }
        guard fd >= 0 else {
            MacLog.event("recovery: temp create failed")
            return nil
        }
        let temp = URL(fileURLWithPath: String(cString: template))

        var ok = Self.writeAll(fd, Data(headerBytes))
        if ok {
            ok = snapLen == 0 || Self.writeAll(
                fd, UnsafeRawBufferPointer(start: snap, count: snapLen))
        }
        if ok && !Self.flushToMedia(fd) { ok = false }
        if close(fd) != 0 { ok = false }
        if ok { ok = Self.rename(temp, target) }
        if !ok {
            _ = Self.unlink(temp)
            MacLog.event("recovery: write failed: \(target.lastPathComponent)")
            return nil
        }
        Self.fsyncDirectory(directory)
        return target
    }

    @discardableResult
    func delete(_ url: URL) -> Bool {
        if Self.unlink(url) { return true }
        if errno == ENOENT || errno == ENOTDIR { return true }
        MacLog.event("recovery: delete failed: \(url.lastPathComponent)")
        return false
    }

    /* Moves a file out of the scan namespace; never deletes. */
    @discardableResult
    func quarantine(_ url: URL) -> Bool {
        return moveOut(url, suffix: ".bad", verb: "quarantined")
    }

    /* A declined ("Not now") container: keep the bytes but stop offering
     * it on every launch. */
    @discardableResult
    func retire(_ url: URL) -> Bool {
        return moveOut(url, suffix: ".notnow", verb: "retired")
    }

    private func moveOut(_ url: URL, suffix base: String, verb: String) -> Bool {
        for attempt in 0..<64 {
            let suffix = attempt == 0 ? base : "\(base).\(attempt)"
            let dst = URL(fileURLWithPath: url.path + suffix)
            if Self.rename(url, dst) {
                MacLog.event("recovery: \(verb) \(url.lastPathComponent)\(suffix)")
                return true
            }
        }
        MacLog.event("recovery: \(verb) failed: \(url.lastPathComponent)")
        return false
    }

    /* MARK: - Scan */

    private func candidates() -> [Candidate] {
        guard let directory = preparedDirectory(create: false) else { return [] }
        Self.dropStaleTemps(directory)

        let urls = (try? FileManager.default.contentsOfDirectory(
            at: directory,
            includingPropertiesForKeys: [.isRegularFileKey],
            options: [.skipsHiddenFiles])) ?? []
        var result: [Candidate] = []
        for url in urls where url.pathExtension.lowercased() == "brd" {
            let regular = (try? url.resourceValues(forKeys: [.isRegularFileKey]))?
                .isRegularFile ?? false
            guard regular else { continue }
            guard let parsed = Self.readHeader(url) else {
                _ = quarantine(url)
                continue
            }
            result.append(Candidate(url: url, info: parsed.info))
        }
        result.sort { a, b in
            if a.info.timeUnix != b.info.timeUnix {
                return a.info.timeUnix > b.info.timeUnix
            }
            return a.url.lastPathComponent > b.url.lastPathComponent
        }
        return result
    }

    private static func dropStaleTemps(_ directory: URL) {
        let urls = (try? FileManager.default.contentsOfDirectory(
            at: directory,
            includingPropertiesForKeys: [.contentModificationDateKey],
            options: [])) ?? []
        let now = Date()
        for url in urls where url.lastPathComponent.hasPrefix(".rec-tmp.") {
            let date = (try? url.resourceValues(
                forKeys: [.contentModificationDateKey]))?.contentModificationDate
            guard let date = date,
                  now.timeIntervalSince(date) > staleTempSecs else { continue }
            _ = unlink(url)
        }
    }

    private static func newFileURL(in directory: URL) -> URL? {
        let pid = UInt32(getpid())
        let now = UInt64(Date().timeIntervalSince1970)
        for attempt in 0..<64 {
            let name = attempt == 0
                ? "rec-\(pid)-\(now).brd"
                : "rec-\(pid)-\(now)-\(attempt).brd"
            let url = directory.appendingPathComponent(name)
            if !FileManager.default.fileExists(atPath: url.path) { return url }
        }
        return nil
    }

    /* MARK: - Container */

    private static func readFile(_ url: URL) -> (Info, Data)? {
        guard let parsed = readHeader(url) else { return nil }
        guard let handle = try? FileHandle(forReadingFrom: url) else { return nil }
        defer { try? handle.close() }
        do {
            try handle.seek(toOffset: UInt64(parsed.headerSize))
        } catch {
            return nil
        }
        guard let blob = try? readExactly(handle, parsed.snapshotLen) else {
            return nil
        }
        return (parsed.info, blob)
    }

    private static func readHeader(_ url: URL)
        -> (info: Info, headerSize: Int, snapshotLen: Int)? {
        guard let handle = try? FileHandle(forReadingFrom: url) else { return nil }
        defer { try? handle.close() }
        let size: UInt64
        do {
            size = try handle.seekToEnd()
            try handle.seek(toOffset: 0)
        } catch {
            return nil
        }
        guard size >= UInt64(preSizeV1),
              let pre = try? readExactly(handle, preSizeV1) else { return nil }
        var r = Reader([UInt8](pre), 0)
        let fileMagic = r.u32()
        let fileVersion = r.u16()
        _ = r.u16()
        let headerSize = r.u32()
        let snapLen = r.u32()
        let time = r.u64()
        let pathLen = r.u32()
        guard r.ok, fileMagic == magic,
              fileVersion == version || fileVersion == legacyVersion else {
            return nil
        }
        guard pathLen <= UInt32(pathCap) else { return nil }
        let preLen = fileVersion == version ? Self.preSize : Self.preSizeV1
        let expected = preLen + Int(pathLen) + postSize
        guard headerSize == UInt32(expected) else { return nil }
        guard snapLen >= 32, snapLen <= UInt32(maxBytes) else { return nil }
        guard UInt64(expected) <= size,
              UInt64(expected) + UInt64(snapLen) <= size else { return nil }
        guard let rest = try? readExactly(handle, expected - preSizeV1) else {
            return nil
        }
        let all = [UInt8](pre) + [UInt8](rest)
        if fileVersion == version {
            let stored = UInt32(all[preSizeV1])
                | (UInt32(all[preSizeV1 + 1]) << 8)
                | (UInt32(all[preSizeV1 + 2]) << 16)
                | (UInt32(all[preSizeV1 + 3]) << 24)
            guard stored == Self.headerCrc(all) else { return nil }
        }

        var p = Reader(all, preLen + Int(pathLen))
        let encodingRaw = p.u32()
        let bomRaw = p.u32()
        let eolRaw = p.u32()
        let diskRaw = p.u32()
        let diskSize = p.u64()
        let mtimeSec = p.i64()
        let mtimeNsec = p.i64()
        let flags = p.u32()
        let caretRow = p.i32()
        let caretCol = p.i32()
        let caretCell = p.i32()
        let srcOff = p.u64()
        let srcLineOff = p.u64()
        let srcAtEol = p.u32()
        let affinity = p.u32()
        let hScroll = p.i32()
        let vScroll = p.i32()
        guard p.ok, p.off == all.count else { return nil }
        /* brd_enc_is_valid takes the signed C enum. */
        guard brd_enc_is_valid(Int32(bitPattern: encodingRaw)) else { return nil }
        guard bomRaw <= 1, eolRaw <= BRD_EOL_CRLF.rawValue, diskRaw <= 2,
              srcAtEol <= 1, affinity <= 1 else { return nil }

        var path = ""
        if pathLen > 0 {
            let raw = Data(all[preLen..<(preLen + Int(pathLen))])
            guard let text = String(data: raw, encoding: .utf8),
                  !text.utf8.contains(0) else { return nil }
            /* A relative header path cannot be a save target; Win32 also
             * drops non-lexical paths and keeps the buffer untitled. */
            if text.hasPrefix("/") { path = text }
        }

        let diskState: MacFileStat.State
        switch diskRaw {
        case 0: diskState = .ok
        case 1: diskState = .missing
        default: diskState = .inaccessible
        }

        var view = BrdViewPersist()
        brd_view_persist_init(&view)
        view.flags = flags
        view.caret_row = caretRow
        view.caret_col = caretCol
        view.caret_cell = caretCell
        view.src_off = srcOff
        view.src_line_off = srcLineOff
        view.src_at_eol = UInt8(srcAtEol)
        view.caret_affinity = UInt8(affinity)
        view.h_scroll = hScroll
        view.v_scroll = vScroll
        guard brd_view_persist_valid(&view) else { return nil }

        var info = Info()
        info.path = path
        info.encoding = BrdEncoding(encodingRaw)
        info.bom = bomRaw != 0
        info.eolPolicy = BrdEol(eolRaw)
        info.disk = MacFileStat(state: diskState, size: diskSize,
                                mtimeSec: mtimeSec, mtimeNsec: mtimeNsec)
        info.view = view
        info.timeUnix = time
        return (info, expected, Int(snapLen))
    }

    private static func diskCode(_ state: MacFileStat.State) -> UInt32 {
        switch state {
        case .ok: return 0
        case .missing: return 1
        case .inaccessible: return 2
        }
    }

    private struct Reader {
        let bytes: [UInt8]
        var off: Int
        var ok = true

        init(_ bytes: [UInt8], _ off: Int) {
            self.bytes = bytes
            self.off = off
        }

        mutating func u8() -> UInt8 {
            guard ok, off + 1 <= bytes.count else { ok = false; return 0 }
            defer { off += 1 }
            return bytes[off]
        }

        mutating func u16() -> UInt16 {
            let a = u8()
            let b = u8()
            return UInt16(a) | (UInt16(b) << 8)
        }

        mutating func u32() -> UInt32 {
            let a = u8()
            let b = u8()
            let c = u8()
            let d = u8()
            return UInt32(a) | (UInt32(b) << 8)
                | (UInt32(c) << 16) | (UInt32(d) << 24)
        }

        mutating func u64() -> UInt64 {
            let lo = u32()
            let hi = u32()
            return UInt64(lo) | (UInt64(hi) << 32)
        }

        mutating func i32() -> Int32 { Int32(bitPattern: u32()) }
        mutating func i64() -> Int64 { Int64(bitPattern: u64()) }
    }

    /* The CRC covers the header with its own field (28..32) skipped. */
    private static func headerCrc(_ header: [UInt8]) -> UInt32 {
        guard header.count >= preSize else { return 0 }
        var crc = header.withUnsafeBytes { raw in
            brd_crc32_update(0xFFFF_FFFF, raw.baseAddress, preSizeV1)
        }
        if header.count > preSize {
            crc = header.withUnsafeBytes { raw in
                brd_crc32_update(crc,
                                 raw.baseAddress!.advanced(by: preSize),
                                 header.count - preSize)
            }
        }
        return brd_crc32_final(crc)
    }

    private static func appendU16(_ data: inout Data, _ value: UInt16) {
        var v = value.littleEndian
        withUnsafeBytes(of: &v) { data.append(contentsOf: $0) }
    }

    private static func appendU32(_ data: inout Data, _ value: UInt32) {
        var v = value.littleEndian
        withUnsafeBytes(of: &v) { data.append(contentsOf: $0) }
    }

    private static func appendU64(_ data: inout Data, _ value: UInt64) {
        var v = value.littleEndian
        withUnsafeBytes(of: &v) { data.append(contentsOf: $0) }
    }

    private static func appendI32(_ data: inout Data, _ value: Int32) {
        appendU32(&data, UInt32(bitPattern: value))
    }

    private static func appendI64(_ data: inout Data, _ value: Int64) {
        appendU64(&data, UInt64(bitPattern: value))
    }

    /* MARK: - POSIX plumbing */

    private static func readExactly(_ handle: FileHandle,
                                    _ count: Int) throws -> Data {
        guard count > 0 else { return Data() }
        var data = Data()
        data.reserveCapacity(count)
        while data.count < count {
            guard let chunk = try handle.read(upToCount: count - data.count),
                  !chunk.isEmpty else {
                throw NSError(domain: NSPOSIXErrorDomain, code: Int(EIO))
            }
            data.append(chunk)
        }
        return data
    }

    private static func writeAll(_ fd: Int32, _ data: Data) -> Bool {
        data.withUnsafeBytes { writeAll(fd, $0) }
    }

    private static func writeAll(_ fd: Int32,
                                 _ raw: UnsafeRawBufferPointer) -> Bool {
        guard let base = raw.baseAddress else { return true }
        var off = 0
        while off < raw.count {
            let n = Darwin.write(fd, base.advanced(by: off), raw.count - off)
            if n < 0 {
                if errno == EINTR { continue }
                return false
            }
            if n == 0 { return false }
            off += n
        }
        return true
    }

    @discardableResult
    private static func unlink(_ url: URL) -> Bool {
        url.path.withCString { Darwin.unlink($0) == 0 }
    }

    private static func rename(_ from: URL, _ to: URL) -> Bool {
        from.path.withCString { src in
            to.path.withCString { dst in Darwin.rename(src, dst) == 0 }
        }
    }

    /* fsync stops at the drive cache on macOS; F_FULLFSYNC is the only
     * request that survives power loss. Some filesystems reject it. */
    private static func flushToMedia(_ fd: Int32) -> Bool {
        if fcntl(fd, F_FULLFSYNC) == 0 { return true }
        return fsync(fd) == 0
    }

    private static func fsyncDirectory(_ directory: URL) {
        let fd = directory.path.withCString { Darwin.open($0, O_RDONLY) }
        guard fd >= 0 else { return }
        _ = Darwin.fsync(fd)
        _ = Darwin.close(fd)
    }

    private static func isDirectory(_ url: URL) -> Bool {
        var isDir: ObjCBool = false
        return FileManager.default.fileExists(atPath: url.path,
                                              isDirectory: &isDir)
            && isDir.boolValue
    }

    /* /var is the /private/var symlink on macOS: normalize once so the
     * URL a session tracks equals the one the scan returns. URL's
     * resolvingSymlinksInPath leaves /var alone, so use realpath. A
     * directory created on the first write is resolved then. */
    private func preparedDirectory(create: Bool) -> URL? {
        guard let directory = directory else { return nil }
        if let resolved = Self.realpathURL(directory) {
            self.directory = resolved
            return resolved
        }
        guard create, Self.ensureDirectory(directory) else { return nil }
        if let resolved = Self.realpathURL(directory) {
            self.directory = resolved
            return resolved
        }
        return directory
    }

    private static func normalized(_ url: URL) -> URL {
        realpathURL(url) ?? url.standardizedFileURL
    }

    private static func realpathURL(_ url: URL) -> URL? {
        guard let resolved = url.path.withCString({ realpath($0, nil) }) else {
            return nil
        }
        defer { free(resolved) }
        return URL(fileURLWithPath: String(cString: resolved),
                   isDirectory: true)
    }

    /* getenv, not ProcessInfo.environment: the snapshot of the environment
     * Foundation keeps can go stale for tests that set the override. */
    private static func environment(_ name: String) -> String? {
        guard let raw = getenv(name) else { return nil }
        return String(cString: raw)
    }

    private static func ensureDirectory(_ url: URL) -> Bool {
        if isDirectory(url) { return true }
        do {
            try FileManager.default.createDirectory(at: url,
                                                    withIntermediateDirectories: true)
            return true
        } catch {
            return false
        }
    }
}
