import Foundation
import Darwin

/* Disk snapshot of a document path. `stat` follows symlinks, so the
 * baseline describes the file the bytes came from; ENOENT/ENOTDIR mean
 * "gone", any other failure is treated as "cannot tell". */
struct MacFileStat: Equatable {
    enum State: Equatable {
        case ok
        case missing
        case inaccessible
    }

    var state: State
    var size: UInt64
    var mtimeSec: Int64
    var mtimeNsec: Int64

    static let missing = MacFileStat(state: .missing, size: 0,
                                     mtimeSec: 0, mtimeNsec: 0)
    static let inaccessible = MacFileStat(state: .inaccessible, size: 0,
                                          mtimeSec: 0, mtimeNsec: 0)

    static func capture(_ path: String) -> MacFileStat {
        var st = stat()
        let rc = path.withCString { stat($0, &st) }
        guard rc == 0 else {
            if errno == ENOENT || errno == ENOTDIR { return .missing }
            return .inaccessible
        }
        let size = st.st_size > 0 ? UInt64(st.st_size) : 0
        return MacFileStat(state: .ok, size: size,
                           mtimeSec: Int64(st.st_mtimespec.tv_sec),
                           mtimeNsec: Int64(st.st_mtimespec.tv_nsec))
    }

    static func from(_ st: stat) -> MacFileStat {
        let size = st.st_size > 0 ? UInt64(st.st_size) : 0
        return MacFileStat(state: .ok, size: size,
                           mtimeSec: Int64(st.st_mtimespec.tv_sec),
                           mtimeNsec: Int64(st.st_mtimespec.tv_nsec))
    }

    /* Snapshot through an open descriptor: the same handle that produced
     * the bytes, so the baseline cannot drift to a later path stat. */
    static func capture(descriptor: Int32) throws -> MacFileStat {
        var st = stat()
        guard fstat(descriptor, &st) == 0 else {
            throw NSError(domain: NSPOSIXErrorDomain, code: Int(errno))
        }
        return from(st)
    }

    static func isDirectory(_ path: String) -> Bool {
        var st = stat()
        guard path.withCString({ stat($0, &st) }) == 0 else { return false }
        return (st.st_mode & S_IFMT) == S_IFDIR
    }

    static func isDirectory(descriptor: Int32) throws -> Bool {
        var st = stat()
        guard fstat(descriptor, &st) == 0 else {
            throw NSError(domain: NSPOSIXErrorDomain, code: Int(errno))
        }
        return (st.st_mode & S_IFMT) == S_IFDIR
    }
}
