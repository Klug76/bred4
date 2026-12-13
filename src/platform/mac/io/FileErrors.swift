import Bred4Core
import Foundation

/* NSError -> BrdFileErrorKind for open/save failures. The underlying
 * POSIX errno wins, then the top-level domain; unmapped codes stay OTHER.
 * Reason phrases copy the fixed English Windows toast texts
 * (win_file_io.c) so both platforms alert with the same words — no
 * localizedDescription, the text must not follow the OS UI language. */
enum FileErrors {
    static func kind(_ error: NSError, writing: Bool) -> BrdFileErrorKind {
        if let posix = underlyingPosix(error) {
            let kind = posixKind(posix, writing: writing)
            if kind != BRD_FILE_ERR_OTHER { return kind }
        }
        if error.domain == NSPOSIXErrorDomain {
            let kind = posixKind(Int32(clamping: error.code), writing: writing)
            if kind != BRD_FILE_ERR_OTHER { return kind }
        }
        if error.domain == NSCocoaErrorDomain {
            let kind = cocoaKind(error.code, writing: writing)
            if kind != BRD_FILE_ERR_OTHER { return kind }
        }
        return BRD_FILE_ERR_OTHER
    }

    static func reason(_ error: NSError, writing: Bool) -> String {
        if let text = text(kind(error, writing: writing)) { return text }
        return "system error \(systemCode(error))"
    }

    /* The path points at nothing: the file or its directory is gone.
     * Network, access and device failures may be temporary. */
    static func isGone(_ kind: BrdFileErrorKind) -> Bool {
        kind == BRD_FILE_ERR_NOT_FOUND || kind == BRD_FILE_ERR_PATH_NOT_FOUND
    }

    /* The errno-like number for unmapped failures: the errno when the
     * system gave one, otherwise the Cocoa code. */
    static func systemCode(_ error: NSError) -> Int {
        underlyingPosix(error).map(Int.init) ?? error.code
    }

    static func posixKind(_ code: Int32, writing: Bool) -> BrdFileErrorKind {
        switch code {
        case ENOENT: return BRD_FILE_ERR_NOT_FOUND
        case EACCES, EPERM: return BRD_FILE_ERR_ACCESS_DENIED
        case EISDIR: return BRD_FILE_ERR_IS_DIRECTORY
        case ENOTDIR: return BRD_FILE_ERR_PATH_NOT_FOUND
        case EROFS: return BRD_FILE_ERR_READ_ONLY
        case ENOSPC: return BRD_FILE_ERR_DISK_FULL
        case EFBIG: return BRD_FILE_ERR_TOO_LARGE
        case ENAMETOOLONG: return BRD_FILE_ERR_NAME_TOO_LONG
        case ELOOP: return BRD_FILE_ERR_BAD_NAME
        case EBUSY, ETXTBSY: return BRD_FILE_ERR_IN_USE
        case EEXIST: return BRD_FILE_ERR_EXISTS
        case ENOMEM: return BRD_FILE_ERR_OUT_OF_MEMORY
        case ENODEV, ENXIO: return BRD_FILE_ERR_DEVICE_NOT_READY
        case ENETDOWN, ENETUNREACH, ENETRESET, ECONNABORTED, ECONNRESET,
             EHOSTDOWN, EHOSTUNREACH, ETIMEDOUT: return BRD_FILE_ERR_NETWORK
        case EIO: return writing ? BRD_FILE_ERR_WRITE_FAILED
                                 : BRD_FILE_ERR_READ_FAILED
        default: return BRD_FILE_ERR_OTHER
        }
    }

    private static func cocoaKind(_ code: Int, writing: Bool) -> BrdFileErrorKind {
        switch code {
        case NSFileNoSuchFileError, NSFileReadNoSuchFileError:
            return BRD_FILE_ERR_NOT_FOUND
        case NSFileReadNoPermissionError, NSFileWriteNoPermissionError:
            return BRD_FILE_ERR_ACCESS_DENIED
        case NSFileReadInvalidFileNameError, NSFileWriteInvalidFileNameError:
            return BRD_FILE_ERR_BAD_NAME
        case NSFileReadTooLargeError: return BRD_FILE_ERR_TOO_LARGE
        case NSFileWriteFileExistsError: return BRD_FILE_ERR_EXISTS
        case NSFileWriteOutOfSpaceError: return BRD_FILE_ERR_DISK_FULL
        case 641 /* NSFileWriteNoSuchFileError */: return BRD_FILE_ERR_PATH_NOT_FOUND
        case NSFileWriteVolumeReadOnlyError: return BRD_FILE_ERR_READ_ONLY
        case NSFileReadUnknownError, NSFileReadCorruptFileError,
             NSFileReadInapplicableStringEncodingError,
             NSFileReadUnknownStringEncodingError:
            return writing ? BRD_FILE_ERR_WRITE_FAILED
                           : BRD_FILE_ERR_READ_FAILED
        case NSFileWriteUnknownError,
             NSFileWriteInapplicableStringEncodingError:
            return BRD_FILE_ERR_WRITE_FAILED
        default: return BRD_FILE_ERR_OTHER
        }
    }

    private static func underlyingPosix(_ error: NSError) -> Int32? {
        guard let under = error.userInfo[NSUnderlyingErrorKey] as? NSError,
              under.domain == NSPOSIXErrorDomain else { return nil }
        return Int32(clamping: under.code)
    }

    private static func text(_ kind: BrdFileErrorKind) -> String? {
        switch kind {
        case BRD_FILE_ERR_NONE: return "no error"
        case BRD_FILE_ERR_NOT_FOUND: return "file not found"
        case BRD_FILE_ERR_PATH_NOT_FOUND: return "path not found"
        case BRD_FILE_ERR_ACCESS_DENIED: return "access is denied"
        case BRD_FILE_ERR_CANNOT_CREATE: return "the file could not be created"
        case BRD_FILE_ERR_IN_USE: return "the file is in use by another program"
        case BRD_FILE_ERR_DISK_FULL: return "the disk is full"
        case BRD_FILE_ERR_READ_ONLY: return "the disk or file is write-protected"
        case BRD_FILE_ERR_TOO_LARGE: return "the file is too large"
        case BRD_FILE_ERR_BAD_NAME: return "the file name or path is not valid"
        case BRD_FILE_ERR_NAME_TOO_LONG: return "the file name or path is too long"
        case BRD_FILE_ERR_READ_FAILED: return "the file could not be read"
        case BRD_FILE_ERR_WRITE_FAILED: return "the file could not be written"
        case BRD_FILE_ERR_DEVICE_NOT_READY: return "the drive is not ready"
        case BRD_FILE_ERR_NETWORK: return "the network path is unavailable"
        case BRD_FILE_ERR_OUT_OF_MEMORY: return "not enough memory"
        case BRD_FILE_ERR_EXISTS: return "a file with this name already exists"
        case BRD_FILE_ERR_IS_DIRECTORY: return "the path is a directory"
        default: return nil
        }
    }
}
