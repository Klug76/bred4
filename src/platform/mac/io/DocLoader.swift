import Bred4Core
import Foundation

/* File → BrdDoc load sequence, replicating win_doc_build_from_mem:
 * the platform reads the bytes, detection picks the encoding (BOM wins
 * inside brd_file), the doc adopts the file, max_cells is primed. Close
 * order: doc, then file. */
enum DocLoader {
    struct Loaded {
        let pool: OpaquePointer
        let file: UnsafeMutablePointer<BrdFile>?   /* nil for a new document */
        let doc: UnsafeMutablePointer<BrdDoc>
    }

    /* BRD_MAX_FILE_SIZE (brd_file.h) and BRD_DETECT_SLICE (brd_detect.h)
     * are expression macros — they do not import into Swift. */
    private static let maxFileSize = 256 * 1024 * 1024
    private static let detectSlice = 64 * 1024

    /* Throws the NSError the system gave (classified by FileErrors);
     * core-side failures map onto POSIX errno so the reason keeps the
     * same fixed wording. */
    static func load(path: String) throws -> Loaded {
        let data = try Data(contentsOf: URL(fileURLWithPath: path))
        guard data.count <= maxFileSize else {
            throw NSError(domain: NSPOSIXErrorDomain, code: Int(EFBIG))
        }
        if data.isEmpty {
            guard let empty = createEmpty() else {
                throw NSError(domain: NSPOSIXErrorDomain, code: Int(ENOMEM))
            }
            return empty
        }

        let buf = malloc(data.count)!
        data.copyBytes(to: buf.assumingMemoryBound(to: UInt8.self), count: data.count)
        let bytes = buf.assumingMemoryBound(to: UInt8.self)

        let pick = brd_detect_no_bom(bytes, min(data.count, detectSlice),
                                     hint(ext: path))
        /* from_mem_enc owns the buffer on success and failure alike. */
        guard let file = brd_file_from_mem_enc(bytes, data.count, pick) else {
            throw NSError(domain: NSPOSIXErrorDomain, code: Int(EIO))
        }

        let pool = flo_pool_create(512, posix_vmem_ops())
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
        return Loaded(pool: pool, file: file, doc: doc)
    }

    /* New, unsaved document: the pool exists so editing works from the
     * first keystroke; no BrdFile until the first save (M9.3). */
    static func createEmpty() -> Loaded? {
        guard let pool = flo_pool_create(512, posix_vmem_ops()) else { return nil }
        guard let doc = brd_doc_new(pool) else {
            flo_pool_destroy(pool)
            return nil
        }
        return Loaded(pool: pool, file: nil, doc: doc)
    }

    /* Extension hint for detection: bat/cmd lean CP866 (win_file_type),
     * md/json/yml lean UTF-8, everything else neutral. */
    private static func hint(ext path: String) -> BrdEncHint {
        let ext = (path as NSString).pathExtension.lowercased()
        switch ext {
        case "bat", "cmd": return BRD_HINT_CP866
        case "md", "json", "yml", "yaml": return BRD_HINT_UTF8
        default: return BRD_HINT_NONE
        }
    }
}
