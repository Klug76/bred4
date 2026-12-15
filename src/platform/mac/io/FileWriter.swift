import Foundation
import Darwin

/* Document save owner: write to a temp file in the target directory,
 * fsync it, then rename over the target. The target path may be a symlink
 * (the link stays, the target file is replaced); the existing mode is
 * copied and setuid/setgid bits are dropped. Extended attributes are
 * copied best-effort; ACLs, ownership and hard links are not preserved. */
enum FileWriter {
    static func write(_ data: Data, to path: String) throws {
        let target = try resolveTarget(path)

        var st = stat()
        let exists = target.withCString { stat($0, &st) } == 0
        if exists && (st.st_mode & S_IFMT) == S_IFDIR {
            throw posix(EISDIR)
        }
        let mode: mode_t
        if exists {
            mode = st.st_mode & 0o777
        } else {
            let mask = umask(0)
            umask(mask)
            mode = 0o666 & ~mask
        }

        var template = Array((target + ".tmp.XXXXXX").utf8CString)
        let fd = template.withUnsafeMutableBufferPointer { buf -> Int32 in
            guard let base = buf.baseAddress else { return -1 }
            return mkstemp(base)
        }
        guard fd >= 0 else { throw posix(errno) }
        let temp = String(cString: template)

        var err: Int32 = 0
        if fchmod(fd, mode) != 0 { err = errno }
        if err == 0 {
            data.withUnsafeBytes { raw in
                guard let base = raw.baseAddress else { return }
                var off = 0
                while off < data.count {
                    let n = Darwin.write(fd, base.advanced(by: off),
                                         data.count - off)
                    if n < 0 {
                        if errno == EINTR { continue }
                        err = errno
                        return
                    }
                    off += n
                }
            }
        }
        if err == 0 && !flushToMedia(fd) { err = errno }
        if close(fd) != 0 && err == 0 { err = errno }
        if err == 0 && exists {
            copyXattrs(from: target, to: temp)
        }
        if err == 0 {
            let rc = temp.withCString { src in
                target.withCString { dst in rename(src, dst) }
            }
            if rc != 0 { err = errno }
        }
        if err != 0 {
            temp.withCString { _ = unlink($0) }
            throw posix(err)
        }
        fsyncDirectory(target)
    }

    /* realpath follows the whole link chain; a dangling link is an error
     * rather than a silent replacement of the link by a regular file. */
    private static func resolveTarget(_ path: String) throws -> String {
        if let resolved = path.withCString({ realpath($0, nil) }) {
            defer { free(resolved) }
            return String(cString: resolved)
        }
        let err = errno
        var st = stat()
        let lrc = path.withCString { lstat($0, &st) }
        if lrc == 0 && (st.st_mode & S_IFMT) == S_IFLNK {
            throw posix(ELOOP)
        }
        if err == ENOENT || err == ENOTDIR { return path }
        throw posix(err)
    }

    private static func copyXattrs(from source: String, to destination: String) {
        let size = source.withCString { listxattr($0, nil, 0, 0) }
        guard size > 0 else { return }
        var names = [CChar](repeating: 0, count: size)
        let got = names.withUnsafeMutableBufferPointer { buf in
            source.withCString { listxattr($0, buf.baseAddress, size, 0) }
        }
        guard got == size else { return }
        names.withUnsafeBufferPointer { buf in
            guard let base = buf.baseAddress else { return }
            var cursor = 0
            while cursor < got {
                let name = String(cString: base + cursor)
                cursor += name.utf8.count + 1
                let vlen = source.withCString { src in
                    name.withCString { getxattr(src, $0, nil, 0, 0, 0) }
                }
                guard vlen > 0 else { continue }
                var value = [UInt8](repeating: 0, count: vlen)
                let read = value.withUnsafeMutableBytes { vbuf in
                    source.withCString { src in
                        name.withCString {
                            getxattr(src, $0, vbuf.baseAddress, vlen, 0, 0)
                        }
                    }
                }
                guard read == vlen else { continue }
                _ = value.withUnsafeBytes { vbuf in
                    destination.withCString { dst in
                        name.withCString {
                            setxattr(dst, $0, vbuf.baseAddress, vlen, 0, 0)
                        }
                    }
                }
            }
        }
    }

    /* fsync stops at the drive cache on macOS; F_FULLFSYNC is the only
     * request that survives power loss. Some filesystems reject it. */
    private static func flushToMedia(_ fd: Int32) -> Bool {
        if fcntl(fd, F_FULLFSYNC) == 0 { return true }
        return fsync(fd) == 0
    }

    private static func fsyncDirectory(_ target: String) {
        let dir = (target as NSString).deletingLastPathComponent
        let fd = dir.withCString { open($0, O_RDONLY) }
        guard fd >= 0 else { return }
        _ = fsync(fd)
        _ = close(fd)
    }

    private static func posix(_ code: Int32) -> NSError {
        NSError(domain: NSPOSIXErrorDomain, code: Int(code))
    }
}
