import Bred4Core
import Foundation

/* File → BrdDoc load sequence, replicating win_doc_build_from_mem:
 * the platform reads the bytes, detection picks the encoding (BOM wins
 * inside brd_file), the doc adopts the file, max_cells is primed. Close
 * order: doc, then file.
 *
 * The bytes and the disk baseline come from one descriptor: a separate
 * path stat could describe a later file than the buffer we decoded. */
enum DocLoader {
    struct Loaded {
        let pool: OpaquePointer
        let file: UnsafeMutablePointer<BrdFile>?   /* nil for a new document */
        let doc: UnsafeMutablePointer<BrdDoc>
        var disk: MacFileStat = .inaccessible
        /* false: the file kept changing while it was read, so `disk` may
         * not describe the bytes in the buffer; the first save asks. */
        var diskVerified = true
    }

    /* BRD_MAX_FILE_SIZE (brd_file.h) and BRD_DETECT_SLICE (brd_detect.h)
     * are expression macros — they do not import into Swift. */
    private static let maxFileSize = 256 * 1024 * 1024
    private static let detectSlice = 64 * 1024

    private struct Snapshot {
        let data: Data
        let before: MacFileStat
        let after: MacFileStat
    }

    /* Throws the NSError the system gave (classified by FileErrors);
     * core-side failures map onto POSIX errno so the reason keeps the
     * same fixed wording. `encoding` nil means auto-detect. */
    static func load(path: String, encoding: BrdEncoding? = nil) throws -> Loaded {
        var snapshot = try readSnapshot(path)
        var attempts = 0
        while snapshot.before != snapshot.after && attempts < 3 {
            snapshot = try readSnapshot(path)
            attempts += 1
        }
        let verified = snapshot.before == snapshot.after
        if !verified {
            MacLog.event("open: file kept changing; save will ask first")
        }
        let data = snapshot.data
        let disk = snapshot.after

        if data.isEmpty {
            guard let empty = createEmpty(disk: disk, verified: verified) else {
                throw NSError(domain: NSPOSIXErrorDomain, code: Int(ENOMEM))
            }
            return empty
        }

        guard let buf = malloc(data.count) else {
            throw NSError(domain: NSPOSIXErrorDomain, code: Int(ENOMEM))
        }
        data.copyBytes(to: buf.assumingMemoryBound(to: UInt8.self),
                       count: data.count)
        let bytes = buf.assumingMemoryBound(to: UInt8.self)

        let explicit = encoding.flatMap {
            brd_enc_is_valid(Int32($0.rawValue)) ? $0 : nil
        }
        let file: UnsafeMutablePointer<BrdFile>?
        if let explicit = explicit {
            file = brd_file_from_mem_force(bytes, data.count, explicit)
        } else {
            let pick = brd_detect_no_bom(bytes,
                                         min(data.count, detectSlice),
                                         hint(ext: path))
            /* from_mem_enc owns the buffer on success and failure alike. */
            file = brd_file_from_mem_enc(bytes, data.count, pick)
        }
        guard let file = file else {
            throw NSError(domain: NSPOSIXErrorDomain, code: Int(EIO))
        }

        let pool = flo_pool_create(512, mac_vmem_ops())
        guard let pool = pool else {
            brd_file_close(file)
            throw NSError(domain: NSPOSIXErrorDomain, code: Int(ENOMEM))
        }

        guard let doc = brd_doc_from_file(file, pool) else {
            brd_file_close(file)
            flo_pool_destroy(pool)
            throw NSError(domain: NSPOSIXErrorDomain, code: Int(EIO))
        }
        brd_cells_max_prime(doc)
        return Loaded(pool: pool, file: file, doc: doc, disk: disk,
                      diskVerified: verified)
    }

    /* New, unsaved document: the pool exists so editing works from the
     * first keystroke; no BrdFile until the first save (M9.3). */
    static func createEmpty(disk: MacFileStat = .inaccessible,
                            verified: Bool = true) -> Loaded? {
        guard let pool = flo_pool_create(512, mac_vmem_ops()) else { return nil }
        guard let doc = brd_doc_new(pool) else {
            flo_pool_destroy(pool)
            return nil
        }
        return Loaded(pool: pool, file: nil, doc: doc, disk: disk,
                      diskVerified: verified)
    }

    private static func readSnapshot(_ path: String) throws -> Snapshot {
        if MacFileStat.isDirectory(path) {
            throw NSError(domain: NSPOSIXErrorDomain, code: Int(EISDIR))
        }
        let handle: FileHandle
        do {
            handle = try FileHandle(forReadingFrom: URL(fileURLWithPath: path))
        } catch {
            throw error
        }
        defer { try? handle.close() }

        let before = try MacFileStat.capture(descriptor: handle.fileDescriptor)
        if try MacFileStat.isDirectory(descriptor: handle.fileDescriptor) {
            throw NSError(domain: NSPOSIXErrorDomain, code: Int(EISDIR))
        }
        guard before.size <= UInt64(maxFileSize) else {
            throw NSError(domain: NSPOSIXErrorDomain, code: Int(EFBIG))
        }
        let data: Data
        do {
            data = try handle.readToEnd() ?? Data()
        } catch {
            throw error
        }
        let after = try MacFileStat.capture(descriptor: handle.fileDescriptor)
        guard after.size <= UInt64(maxFileSize), data.count <= maxFileSize else {
            throw NSError(domain: NSPOSIXErrorDomain, code: Int(EFBIG))
        }
        return Snapshot(data: data, before: before, after: after)
    }

    /* Extension hint for detection from the shared generated table
     * (bat/cmd lean CP866, text formats lean UTF-8, else neutral). */
    private static func hint(ext path: String) -> BrdEncHint {
        brd_file_hint_for_path(path)
    }
}
