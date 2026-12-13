import Bred4Core
import Foundation

/* Headless file-error tests: the NSError -> BrdFileErrorKind mapper and
 * the open/save failures it classifies, with the fixed English reason
 * phrases shared with the Windows toasts. No NSAlert: only Foundation,
 * the core and the mapper. */
@main
struct TestFileErrorsMac {
    static func main() {
        let dir = FileManager.default.temporaryDirectory
            .appendingPathComponent("bred4-file-errors-\(UUID().uuidString)")
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: dir) }

        testMapper()
        testGoneClassifier()
        testOpenMissing(dir)
        testOpenDirectory(dir)
        testSaveAccessDenied(dir)
        testUnknownError()
        MacTest.finish()
    }

    /* MARK: - Helpers */

    private static func posix(_ code: Int32) -> NSError {
        NSError(domain: NSPOSIXErrorDomain, code: Int(code))
    }

    private static func cocoa(_ code: Int, posixCode: Int32? = nil) -> NSError {
        var info: [String: Any] = [:]
        if let posixCode = posixCode {
            info[NSUnderlyingErrorKey] = posix(posixCode)
        }
        return NSError(domain: NSCocoaErrorDomain, code: code, userInfo: info)
    }

    private static func expectKind(_ error: NSError, _ writing: Bool,
                                   _ kind: BrdFileErrorKind, _ reason: String,
                                   _ name: String) {
        MacTest.expectEq(FileErrors.kind(error, writing: writing), kind, name)
        MacTest.expectEq(FileErrors.reason(error, writing: writing), reason, name)
    }

    /* MARK: - Tests */

    private static func testMapper() {
        expectKind(posix(ENOENT), false, BRD_FILE_ERR_NOT_FOUND,
                   "file not found", "posix enoent")
        expectKind(posix(EACCES), false, BRD_FILE_ERR_ACCESS_DENIED,
                   "access is denied", "posix eacces read")
        expectKind(posix(EPERM), true, BRD_FILE_ERR_ACCESS_DENIED,
                   "access is denied", "posix eperm write")
        expectKind(posix(EISDIR), false, BRD_FILE_ERR_IS_DIRECTORY,
                   "the path is a directory", "posix eisdir")
        expectKind(posix(ENOTDIR), false, BRD_FILE_ERR_PATH_NOT_FOUND,
                   "path not found", "posix enotdir")
        expectKind(posix(EROFS), true, BRD_FILE_ERR_READ_ONLY,
                   "the disk or file is write-protected", "posix erofs")
        expectKind(posix(ENOSPC), true, BRD_FILE_ERR_DISK_FULL,
                   "the disk is full", "posix enospc")
        expectKind(posix(EFBIG), false, BRD_FILE_ERR_TOO_LARGE,
                   "the file is too large", "posix efbig")
        expectKind(posix(ENAMETOOLONG), false, BRD_FILE_ERR_NAME_TOO_LONG,
                   "the file name or path is too long", "posix enametoolong")
        expectKind(posix(ELOOP), false, BRD_FILE_ERR_BAD_NAME,
                   "the file name or path is not valid", "posix eloop")
        expectKind(posix(EBUSY), false, BRD_FILE_ERR_IN_USE,
                   "the file is in use by another program", "posix ebusy")
        expectKind(posix(ETXTBSY), true, BRD_FILE_ERR_IN_USE,
                   "the file is in use by another program", "posix etxtbsy")
        expectKind(posix(EEXIST), true, BRD_FILE_ERR_EXISTS,
                   "a file with this name already exists", "posix eexist")
        expectKind(posix(ENOMEM), false, BRD_FILE_ERR_OUT_OF_MEMORY,
                   "not enough memory", "posix enomem")
        expectKind(posix(EIO), false, BRD_FILE_ERR_READ_FAILED,
                   "the file could not be read", "posix eio read")
        expectKind(posix(EIO), true, BRD_FILE_ERR_WRITE_FAILED,
                   "the file could not be written", "posix eio write")
        expectKind(posix(EHOSTUNREACH), false, BRD_FILE_ERR_NETWORK,
                   "the network path is unavailable", "posix ehostunreach")

        expectKind(cocoa(NSFileReadNoSuchFileError), false,
                   BRD_FILE_ERR_NOT_FOUND, "file not found", "cocoa read 260")
        expectKind(cocoa(NSFileReadTooLargeError), false,
                   BRD_FILE_ERR_TOO_LARGE, "the file is too large",
                   "cocoa read too large")
        expectKind(cocoa(NSFileReadUnknownError), false,
                   BRD_FILE_ERR_READ_FAILED, "the file could not be read",
                   "cocoa read unknown")
        expectKind(cocoa(NSFileWriteNoPermissionError), true,
                   BRD_FILE_ERR_ACCESS_DENIED, "access is denied",
                   "cocoa write no permission")
        expectKind(cocoa(NSFileWriteOutOfSpaceError), true,
                   BRD_FILE_ERR_DISK_FULL, "the disk is full",
                   "cocoa write out of space")
        expectKind(cocoa(NSFileWriteVolumeReadOnlyError), true,
                   BRD_FILE_ERR_READ_ONLY,
                   "the disk or file is write-protected", "cocoa volume ro")
        expectKind(cocoa(NSFileWriteFileExistsError), true,
                   BRD_FILE_ERR_EXISTS,
                   "a file with this name already exists", "cocoa write exists")
        expectKind(cocoa(641 /* NSFileWriteNoSuchFileError */), true,
                   BRD_FILE_ERR_PATH_NOT_FOUND, "path not found",
                   "cocoa write no such file")
        expectKind(cocoa(NSFileWriteUnknownError), true,
                   BRD_FILE_ERR_WRITE_FAILED, "the file could not be written",
                   "cocoa write unknown")

        /* The Cocoa code wins only when the underlying errno says nothing. */
        expectKind(cocoa(NSFileReadUnknownError, posixCode: EISDIR), false,
                   BRD_FILE_ERR_IS_DIRECTORY, "the path is a directory",
                   "underlying errno wins")
    }

    /* Only "file/path is gone" removes a Recent entry; network, access and
     * device failures keep the path for a retry. */
    private static func testGoneClassifier() {
        MacTest.expect(FileErrors.isGone(BRD_FILE_ERR_NOT_FOUND),
                       "gone not found")
        MacTest.expect(FileErrors.isGone(BRD_FILE_ERR_PATH_NOT_FOUND),
                       "gone path not found")
        MacTest.expect(!FileErrors.isGone(BRD_FILE_ERR_NETWORK),
                       "gone keeps network out")
        MacTest.expect(!FileErrors.isGone(BRD_FILE_ERR_ACCESS_DENIED),
                       "gone keeps access out")
        MacTest.expect(!FileErrors.isGone(BRD_FILE_ERR_DEVICE_NOT_READY),
                       "gone keeps device out")
        MacTest.expect(!FileErrors.isGone(BRD_FILE_ERR_OTHER),
                       "gone keeps other out")
        MacTest.expect(MacRecentPolicy.forgets(BRD_FILE_ERR_NOT_FOUND),
                       "recent forgets a missing file")
        MacTest.expect(!MacRecentPolicy.forgets(BRD_FILE_ERR_NETWORK),
                       "recent keeps a network path")
        MacTest.expect(!MacRecentPolicy.forgets(BRD_FILE_ERR_ACCESS_DENIED),
                       "recent keeps a denied path")
    }

    private static func testOpenMissing(_ dir: URL) {
        let missing = dir.appendingPathComponent("missing.txt")
        do {
            _ = try MacSession.openChecked(path: missing.path)
            MacTest.expect(false, "missing file open throws")
        } catch {
            let err = error as NSError
            MacTest.expectEq(FileErrors.kind(err, writing: false),
                             BRD_FILE_ERR_NOT_FOUND, "open missing kind")
            MacTest.expectEq(FileErrors.reason(err, writing: false),
                             "file not found", "open missing reason")
        }
    }

    private static func testOpenDirectory(_ dir: URL) {
        let sub = dir.appendingPathComponent("adir")
        try? FileManager.default.createDirectory(at: sub,
                                                 withIntermediateDirectories: false)
        do {
            _ = try MacSession.openChecked(path: sub.path)
            MacTest.expect(false, "directory open throws")
        } catch {
            let err = error as NSError
            MacTest.expectEq(FileErrors.kind(err, writing: false),
                             BRD_FILE_ERR_IS_DIRECTORY, "open directory kind")
        }
    }

    private static func testSaveAccessDenied(_ dir: URL) {
        let roDir = dir.appendingPathComponent("ro")
        try? FileManager.default.createDirectory(at: roDir,
                                                 withIntermediateDirectories: false)
        try? FileManager.default.setAttributes(
            [.posixPermissions: 0o555], ofItemAtPath: roDir.path)
        defer {
            try? FileManager.default.setAttributes(
                [.posixPermissions: 0o755], ofItemAtPath: roDir.path)
        }
        guard let session = MacSession.untitled() else {
            MacTest.expect(false, "untitled session for save")
            return
        }
        defer { session.close() }
        session.state?.move(.documentEnd, extend: false, visibleRows: 10)
        _ = session.state?.insertText("x")
        MacTest.expect(session.dirty, "edit makes untitled dirty")
        let target = roDir.appendingPathComponent("out.txt")
        do {
            _ = try session.saveChecked(to: target.path)
            MacTest.expect(false, "save into read-only dir throws")
        } catch {
            let err = error as NSError
            MacTest.expectEq(FileErrors.kind(err, writing: true),
                             BRD_FILE_ERR_ACCESS_DENIED, "save denied kind")
            MacTest.expectEq(FileErrors.reason(err, writing: true),
                             "access is denied", "save denied reason")
        }
        MacTest.expect(session.path == nil, "failed save keeps path")
        MacTest.expect(session.dirty, "failed save keeps dirty")
    }

    private static func testUnknownError() {
        let unknown = NSError(domain: "com.bred4.test", code: 12345)
        expectKind(unknown, false, BRD_FILE_ERR_OTHER, "system error 12345",
                   "unknown domain")
        MacTest.expectEq(FileErrors.systemCode(posix(ELOOP)), Int(ELOOP),
                         "system code is the errno")
    }
}
