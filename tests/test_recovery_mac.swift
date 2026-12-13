import Bred4Core
import Foundation
import Darwin

/* Headless recovery tests: the container round-trip, atomic replace,
 * corruption quarantine, candidate ordering, the env override, and the
 * quit/restore classifiers. Files go to a temp directory only; no
 * Application Support, no NSApplication. */
@main
struct TestRecoveryMac {
    static func main() {
        let dir = FileManager.default.temporaryDirectory
            .appendingPathComponent("bred4-recovery-\(UUID().uuidString)")
        try? FileManager.default.createDirectory(at: dir,
                                                 withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: dir) }

        testRoundTrip(dir)
        testV1Container(dir)
        testNoName(dir)
        testAtomicReplace(dir)
        testCorrupt(dir)
        testCorruptSnapshot(dir)
        testNewest(dir)
        testNewestForPath(dir)
        testDelete(dir)
        testRetire(dir)
        testEnvOverride(dir)
        testQuitPolicy()
        testRestorePolicy()
        testRecoveryPolicy()
        testRecoveredSession(dir)
        testReappearedFile(dir)
        MacTest.finish()
    }

    /* MARK: - Container */

    private static func testRoundTrip(_ dir: URL) {
        let store = RecoveryStore(directory: dir)
        let path = dir.appendingPathComponent("roundtrip.txt").path
        guard let session = makeDoc("hello\nworld"), let doc = session.doc else {
            MacTest.expect(false, "roundtrip doc")
            return
        }
        defer { session.close() }

        let info = self.info(path)
        guard let url = store.write(doc: doc, info: info, replacing: nil) else {
            MacTest.expect(false, "roundtrip write")
            return
        }
        MacTest.expect(FileManager.default.fileExists(atPath: url.path),
                       "container exists")
        MacTest.expectEq(url.pathExtension, "brd", "container extension")

        guard let candidate = store.newest() else {
            MacTest.expect(false, "roundtrip newest")
            return
        }
        MacTest.expectEq(candidate.url, url, "newest is the written file")
        expectInfo(candidate.info, info, "roundtrip header")
        MacTest.expect(candidate.info.timeUnix > 0, "header time set")

        guard let restored = restore(store, candidate, path: path) else {
            MacTest.expect(false, "roundtrip load")
            return
        }
        defer { restored.close() }
        MacTest.expectEq(restored.doc?.pointee.line_count, 2, "restored lines")
        if let doc = restored.doc {
            MacTest.expectEq(line(doc, 0), "hello", "restored line 0")
            MacTest.expectEq(line(doc, 1), "world", "restored line 1")
        }
        MacTest.expectEq(restored.encoding, info.encoding,
                         "restored encoding from header")
        MacTest.expectEq(restored.bom, info.bom, "restored BOM from header")
        MacTest.expectEq(restored.eolPolicy, info.eolPolicy,
                         "restored EOL from header")
        MacTest.expectEq(restored.disk, info.disk, "restored disk baseline")
        MacTest.expectEq(restored.path, path, "restored path")
        MacTest.expect(restored.recovered, "restored flag")
        MacTest.expect(restored.dirty, "restored document is dirty")
        MacTest.expect(restored.doc?.pointee.has_saved == false,
                       "restored document has no saved marker")
        expectView(restored.recoveryView, info.view, "restored view")
    }

    /* A v1 container (pre-CRC header) is still offered and loads: its
     * prefix is 28 bytes and carries no CRC field. */
    private static func testV1Container(_ dir: URL) {
        let store = RecoveryStore(directory: dir.appendingPathComponent("v1"))
        let v2 = validContainer()
        guard v2.count >= 32 else {
            MacTest.expect(false, "v1 fixture")
            return
        }
        func u32(_ off: Int) -> Int {
            Int(v2[off]) | Int(v2[off + 1]) << 8
                | Int(v2[off + 2]) << 16 | Int(v2[off + 3]) << 24
        }
        let pathLen = u32(24)
        let headerSize = u32(8)
        guard headerSize == 32 + pathLen + 88, headerSize <= v2.count else {
            MacTest.expect(false, "v1 header")
            return
        }
        var v1 = v2
        v1.removeSubrange(28..<32)
        v1[4] = 1
        v1[5] = 0
        var hs = UInt32(headerSize - 4).littleEndian
        withUnsafeBytes(of: &hs) { v1.replaceSubrange(8..<12, with: $0) }
        let file = dir.appendingPathComponent("v1")
            .appendingPathComponent("legacy.brd")
        try? FileManager.default.createDirectory(
            at: file.deletingLastPathComponent(),
            withIntermediateDirectories: true)
        guard (try? Data(v1).write(to: file)) != nil else {
            MacTest.expect(false, "v1 write")
            return
        }
        guard let candidate = store.newest() else {
            MacTest.expect(false, "v1 scans")
            return
        }
        guard let restored = restore(store, candidate, path: "/tmp/v.txt") else {
            MacTest.expect(false, "v1 loads")
            return
        }
        defer { restored.close() }
        MacTest.expectEq(restored.doc.map { line($0, 0) }, "valid", "v1 body")
    }

    private static func testNoName(_ dir: URL) {
        let store = RecoveryStore(directory: dir.appendingPathComponent("noname"))
        guard let session = makeDoc("untitled"), let doc = session.doc else {
            MacTest.expect(false, "noname doc")
            return
        }
        defer { session.close() }
        var info = self.info("")
        info.bom = false
        guard let url = store.write(doc: doc, info: info, replacing: nil),
              let candidate = store.newest() else {
            MacTest.expect(false, "noname write")
            return
        }
        MacTest.expectEq(candidate.url, url, "noname candidate")
        MacTest.expectEq(candidate.info.path, "", "noname stored path")
        guard let restored = restore(store, candidate, path: nil) else {
            MacTest.expect(false, "noname load")
            return
        }
        defer { restored.close() }
        MacTest.expect(restored.path == nil, "noname session path")
        MacTest.expect(restored.dirty, "noname restored dirty")
    }

    private static func testAtomicReplace(_ dir: URL) {
        let store = RecoveryStore(directory: dir.appendingPathComponent("atomic"))
        guard let first = makeDoc("one"), let firstDoc = first.doc,
              let second = makeDoc("two"), let secondDoc = second.doc else {
            MacTest.expect(false, "atomic docs")
            return
        }
        defer {
            first.close()
            second.close()
        }
        guard let url = store.write(doc: firstDoc, info: info("/tmp/a.txt"),
                                    replacing: nil) else {
            MacTest.expect(false, "atomic first write")
            return
        }
        let replacement = InfoBuilder(path: "/tmp/b.txt")
        guard store.write(doc: secondDoc, info: replacement.value,
                          replacing: url) != nil else {
            MacTest.expect(false, "atomic replace")
            return
        }
        MacTest.expectEq(store.newest()?.url, url, "replace keeps the name")
        MacTest.expectEq(countFiles(store.directory, suffix: ".brd"), 1,
                         "one brd after replace")
        MacTest.expectEq(countFiles(store.directory, prefix: ".rec-tmp."), 0,
                         "no temp leftovers")
        if let candidate = store.newest(), let restored = restore(store, candidate,
                                                                  path: "/tmp/b.txt") {
            defer { restored.close() }
            MacTest.expectEq(restored.doc.map { line($0, 0) }, "two",
                             "replace stores the new body")
            MacTest.expectEq(restored.path, "/tmp/b.txt", "replace path")
        } else {
            MacTest.expect(false, "atomic reload")
        }

        /* The tracked file may be gone (external removal): replacing it
         * recreates the same name atomically. */
        guard let tracked = store.newest()?.url else {
            MacTest.expect(false, "atomic tracked")
            return
        }
        _ = store.delete(tracked)
        MacTest.expect(store.write(doc: firstDoc, info: info("/tmp/a.txt"),
                                   replacing: tracked) != nil,
                       "write recreates a deleted container")
        MacTest.expect(store.newest() != nil, "recreated container scanned")
    }

    private static func testCorrupt(_ dir: URL) {
        let store = RecoveryStore(directory: dir.appendingPathComponent("corrupt"))
        let bad = dir.appendingPathComponent("corrupt")
        try? FileManager.default.createDirectory(at: bad,
                                                 withIntermediateDirectories: true)

        let valid = validContainer()
        MacTest.expect(valid.count > 100, "valid container fixture")
        var cases: [(String, [UInt8])] = []
        cases.append(("short", [0x01, 0x02, 0x03]))
        var foreign = valid
        foreign[0] = 0x00
        cases.append(("magic", foreign))
        var version = valid
        version[4] = 3
        version[5] = 0
        cases.append(("version", version))
        var crc = valid
        crc[16] ^= 0x01            /* header time: valid range, bad CRC */
        cases.append(("crc", crc))
        cases.append(("truncated", Array(valid.dropLast(16))))
        var flags = valid
        let pathLen = Int(flags[24]) | Int(flags[25]) << 8
        let flagsOffset = 32 + pathLen + 40
        if flagsOffset < flags.count {
            flags[flagsOffset] = 0x80   /* unknown view flag */
        }
        cases.append(("view", flags))

        for (name, bytes) in cases {
            let file = bad.appendingPathComponent("\(name).brd")
            try? Data(bytes).write(to: file)
            MacTest.expect(store.newest() == nil, "\(name) rejected")
            MacTest.expect(!FileManager.default.fileExists(atPath: file.path),
                           "\(name) removed from scan")
            MacTest.expect(FileManager.default.fileExists(
                atPath: file.path + ".bad"), "\(name) quarantined")
        }

        /* A foreign magic/version in the recovery directory is not ours:
         * it is quarantined, not loaded. */
        MacTest.expect(store.newest() == nil, "corrupt dir empty")
    }

    /* A readable container header with a damaged snapshot body: the scan
     * still lists it, the load rejects it, and load itself does not
     * quarantine (that is the controller policy). */
    private static func testCorruptSnapshot(_ dir: URL) {
        let store = RecoveryStore(directory: dir.appendingPathComponent("badsnap"))
        let valid = validContainer()
        guard valid.count > 64 else {
            MacTest.expect(false, "badsnap fixture")
            return
        }
        func u32(_ off: Int) -> Int {
            return Int(valid[off]) | Int(valid[off + 1]) << 8
                | Int(valid[off + 2]) << 16 | Int(valid[off + 3]) << 24
        }
        let headerSize = u32(8)
        let snapLen = u32(12)
        guard headerSize > 0, snapLen > 32,
              headerSize + snapLen <= valid.count else {
            MacTest.expect(false, "badsnap header")
            return
        }
        var broken = valid
        broken[headerSize] ^= 0x10   /* a valid UTF-8 byte, wrong CRC */
        let badDir = dir.appendingPathComponent("badsnap")
        try? FileManager.default.createDirectory(at: badDir,
                                                 withIntermediateDirectories: true)
        let file = badDir.appendingPathComponent("badsnap.brd")
        guard (try? Data(broken).write(to: file)) != nil else {
            MacTest.expect(false, "badsnap write")
            return
        }
        guard let candidate = store.newest() else {
            MacTest.expect(false, "badsnap scans")
            return
        }
        MacTest.expect(store.load(candidate) == nil, "badsnap rejected")
        MacTest.expect(FileManager.default.fileExists(atPath: file.path),
                       "badsnap not quarantined by load")
    }

    /* MARK: - Selection */

    private static func testNewest(_ dir: URL) {
        let store = RecoveryStore(directory: dir.appendingPathComponent("newest"))
        guard let a = makeDoc("a"), let ad = a.doc,
              let b = makeDoc("b"), let bd = b.doc else {
            MacTest.expect(false, "newest docs")
            return
        }
        defer {
            a.close()
            b.close()
        }
        guard let first = store.write(doc: ad, info: info("/tmp/a.txt"),
                                      replacing: nil),
              let second = store.write(doc: bd, info: info("/tmp/b.txt"),
                                       replacing: nil) else {
            MacTest.expect(false, "newest write")
            return
        }
        setTime(first, 100)
        setTime(second, 200)
        MacTest.expectEq(store.newest()?.url, second, "newest by header time")
        setTime(first, 300)
        MacTest.expectEq(store.newest()?.url, first, "newest after rewrite")
    }

    private static func testNewestForPath(_ dir: URL) {
        let store = RecoveryStore(directory: dir.appendingPathComponent("bypath"))
        guard let a = makeDoc("a"), let ad = a.doc,
              let b = makeDoc("b"), let bd = b.doc else {
            MacTest.expect(false, "bypath docs")
            return
        }
        defer {
            a.close()
            b.close()
        }
        guard let first = store.write(doc: ad, info: info("/tmp/Case.txt"),
                                      replacing: nil),
              store.write(doc: bd, info: info("/tmp/other.txt"),
                          replacing: nil) != nil else {
            MacTest.expect(false, "bypath write")
            return
        }
        setTime(first, 100)
        MacTest.expectEq(store.newest(forPath: "/tmp/Case.txt")?.url, first,
                         "path match ignores a newer file")
        MacTest.expectEq(store.newest(forPath: "/tmp/case.txt")?.url, first,
                         "path match is case-insensitive")
        MacTest.expect(store.newest(forPath: "/tmp/missing.txt") == nil,
                       "no candidate for another path")
        MacTest.expect(MacRestoreChoice.none == MacRestorePolicy.decide(
            hasCandidate: store.newest(forPath: "/tmp/missing.txt") != nil,
            requested: true, diskMatches: false), "missing path opens disk")
    }

    private static func testDelete(_ dir: URL) {
        let store = RecoveryStore(directory: dir.appendingPathComponent("delete"))
        guard let session = makeDoc("x"), let doc = session.doc else {
            MacTest.expect(false, "delete doc")
            return
        }
        defer { session.close() }
        guard let url = store.write(doc: doc, info: info("/tmp/d.txt"),
                                    replacing: nil) else {
            MacTest.expect(false, "delete write")
            return
        }
        MacTest.expect(store.delete(url), "delete succeeds")
        MacTest.expect(!FileManager.default.fileExists(atPath: url.path),
                       "delete removes the file")
        MacTest.expect(store.delete(url), "delete missing is success")
    }

    private static func testRetire(_ dir: URL) {
        let store = RecoveryStore(directory: dir.appendingPathComponent("retire"))
        guard let session = makeDoc("r"), let doc = session.doc else {
            MacTest.expect(false, "retire doc")
            return
        }
        defer { session.close() }
        guard let url = store.write(doc: doc, info: info("/tmp/r.txt"),
                                    replacing: nil) else {
            MacTest.expect(false, "retire write")
            return
        }
        MacTest.expect(store.newest(forPath: "/tmp/r.txt") != nil,
                       "candidate before retire")
        MacTest.expect(store.retire(url), "retire succeeds")
        MacTest.expect(store.newest(forPath: "/tmp/r.txt") == nil,
                       "retired candidate is not offered")
        MacTest.expect(FileManager.default.fileExists(atPath: url.path + ".notnow"),
                       "retire keeps the bytes")
    }

    private static func testEnvOverride(_ dir: URL) {
        let env = dir.appendingPathComponent("env")
        try? FileManager.default.createDirectory(at: env,
                                                 withIntermediateDirectories: true)
        setenv("BRED4_RECOVERY_DIR", env.path, 1)
        defer { unsetenv("BRED4_RECOVERY_DIR") }
        let store = RecoveryStore()
        MacTest.expectEq(store.directory?.standardizedFileURL,
                         env.standardizedFileURL, "env override directory")

        guard let session = makeDoc("env"), let doc = session.doc else {
            MacTest.expect(false, "env doc")
            return
        }
        defer { session.close() }
        guard let url = store.write(doc: doc, info: info("/tmp/env.txt"),
                                    replacing: nil) else {
            MacTest.expect(false, "env write")
            return
        }
        MacTest.expectEq(url.deletingLastPathComponent().standardizedFileURL,
                         env.standardizedFileURL, "env write location")
        MacTest.expect(store.newest() != nil, "env scan")
    }

    /* MARK: - Policies */

    private static func testQuitPolicy() {
        MacTest.expectEq(MacQuitPolicy.code("rlgo"), 0x726c_676f,
                         "code rlgo")
        MacTest.expectEq(MacQuitPolicy.code("quia"), 0x7175_6961,
                         "code quia")
        MacTest.expect(MacQuitPolicy.code("rl") == nil, "short code rejected")
        MacTest.expect(MacQuitPolicy.code("rlgoo") == nil, "long code rejected")

        MacTest.expect(!MacQuitPolicy.isSessionEnding(nil), "nil is a quit")
        MacTest.expect(MacQuitPolicy.isSessionEnding(
            MacQuitPolicy.code("rlgo")), "logout ends the session")
        MacTest.expect(MacQuitPolicy.isSessionEnding(
            MacQuitPolicy.code("shut")), "shutdown ends the session")
        MacTest.expect(MacQuitPolicy.isSessionEnding(
            MacQuitPolicy.code("rest")), "restart ends the session")
        MacTest.expect(!MacQuitPolicy.isSessionEnding(
            MacQuitPolicy.code("quia")), "quit-all stays a regular quit")
        MacTest.expect(!MacQuitPolicy.isSessionEnding(
            MacQuitPolicy.code("zzzz")), "unknown reason is a regular quit")
        MacTest.expect(MacQuitPolicy.sessionEnding(nil, powerOffPending: true),
                       "power off ends the session")
        MacTest.expect(!MacQuitPolicy.sessionEnding(nil, powerOffPending: false),
                       "a regular quit is not a session end")
        MacTest.expect(MacQuitPolicy.sessionEnding(
            MacQuitPolicy.code("rlgo"), powerOffPending: false),
            "logout ends the session without power off")

        setenv("BRED4_QUIT_REASON", "rlgo", 1)
        MacTest.expectEq(MacQuitPolicy.currentReason(),
                         MacQuitPolicy.code("rlgo"), "env reason seam")
        MacTest.expect(MacQuitPolicy.isSessionEnding(
            MacQuitPolicy.currentReason()), "env session end")
        setenv("BRED4_QUIT_REASON", "quia", 1)
        MacTest.expect(!MacQuitPolicy.isSessionEnding(
            MacQuitPolicy.currentReason()), "env quit-all")
        unsetenv("BRED4_QUIT_REASON")
        MacTest.expect(MacQuitPolicy.currentReason() == nil,
                       "no Apple Event outside a quit")
    }

    private static func testRestorePolicy() {
        MacTest.expectEq(MacRestorePolicy.decide(hasCandidate: false,
                                                 requested: true,
                                                 diskMatches: false),
                         .none, "no candidate")
        MacTest.expectEq(MacRestorePolicy.decide(hasCandidate: true,
                                                 requested: false,
                                                 diskMatches: false),
                         .offerRestore, "no-arg restore")
        MacTest.expectEq(MacRestorePolicy.decide(hasCandidate: true,
                                                 requested: true,
                                                 diskMatches: true),
                         .offerRestore, "matching baseline")
        MacTest.expectEq(MacRestorePolicy.decide(hasCandidate: true,
                                                 requested: true,
                                                 diskMatches: false),
                         .offerBufferSwap, "diverged baseline")
    }

    /* The snapshot budget is per trigger: the timer stays cheap, losing
     * focus may write more, a session end writes whatever fits. */
    private static func testRecoveryPolicy() {
        let mb: UInt64 = 1024 * 1024
        MacTest.expect(MacRecoveryPolicy.shouldSnapshot(bytes: 16 * mb,
                                                        trigger: .periodic),
                       "periodic boundary included")
        MacTest.expect(!MacRecoveryPolicy.shouldSnapshot(bytes: 16 * mb + 1,
                                                         trigger: .periodic),
                       "periodic above boundary skipped")
        MacTest.expect(MacRecoveryPolicy.shouldSnapshot(bytes: 64 * mb,
                                                        trigger: .background),
                       "background boundary included")
        MacTest.expect(!MacRecoveryPolicy.shouldSnapshot(bytes: 64 * mb + 1,
                                                         trigger: .background),
                       "background above boundary skipped")
        MacTest.expect(MacRecoveryPolicy.shouldSnapshot(bytes: 3 * 256 * mb,
                                                        trigger: .sessionEnd),
                       "session end has no cap")
    }

    /* MARK: - Recovered session */

    private static func testRecoveredSession(_ dir: URL) {
        let work = dir.appendingPathComponent("session")
        try? FileManager.default.createDirectory(at: work,
                                                 withIntermediateDirectories: true)
        let store = RecoveryStore(directory: work.appendingPathComponent("rec"))
        let target = work.appendingPathComponent("target.txt")
        MacTest.expect((try? Data("disk".utf8).write(to: target)) != nil,
                       "session fixture")
        guard let source = MacSession.open(path: target.path),
              let sourceDoc = source.doc else {
            MacTest.expect(false, "session source open")
            return
        }
        _ = source.state?.insertText("!")
        var info = source.recoveryInfo(view: source.state?.capturePersist()
                                       ?? BrdViewPersist())
        info.encoding = BRD_ENC_CP1251
        info.bom = false
        info.eolPolicy = BRD_EOL_CRLF
        let disk = source.disk
        guard let url = store.write(doc: sourceDoc, info: info, replacing: nil) else {
            MacTest.expect(false, "session write")
            source.close()
            return
        }
        source.close()

        guard let candidate = store.newest() else {
            MacTest.expect(false, "session newest")
            return
        }
        guard let restored = restore(store, candidate, path: target.path) else {
            MacTest.expect(false, "session restore")
            return
        }
        MacTest.expect(restored.recovered, "session recovered flag")
        MacTest.expect(restored.dirty, "restored session dirty")
        MacTest.expect(restored.doc?.pointee.has_saved == false,
                       "restored session has no saved marker")
        MacTest.expectEq(restored.encoding, BRD_ENC_CP1251,
                         "restored encoding from header")
        MacTest.expect(!restored.bom, "restored BOM flag")
        MacTest.expectEq(restored.eolPolicy, BRD_EOL_CRLF,
                         "restored EOL policy")
        MacTest.expectEq(restored.disk, disk, "restored disk baseline")
        MacTest.expectEq(restored.recoveryURL, url, "restored tracks the file")

        guard restored.save(to: target.path) != nil else {
            MacTest.expect(false, "restored save")
            return
        }
        MacTest.expect(!restored.dirty, "save clears dirty")
        MacTest.expect(restored.doc?.pointee.has_saved == true,
                       "save stamps the marker")
        restored.discardRecovery(store)
        MacTest.expect(!FileManager.default.fileExists(atPath: url.path),
                       "save path deletes the container")

        /* A fresh container for the requested-path check: the restored
         * session writes its own snapshot, then closes. */
        guard let doc = restored.doc,
              store.write(doc: doc,
                          info: restored.recoveryInfo(view: BrdViewPersist()),
                          replacing: nil) != nil else {
            MacTest.expect(false, "session rewrite")
            restored.close()
            return
        }
        _ = restored.state?.insertText("x")
        MacTest.expect(restored.dirty, "edit after save dirties again")
        restored.close()

        /* The requested path wins over the stored one on a requested
         * restore (explicit user action); the header path is only metadata. */
        let requested = work.appendingPathComponent("requested.txt").path
        guard let again = store.newest(forPath: target.path),
              let loaded = store.load(again) else {
            MacTest.expect(false, "requested restore load")
            return
        }
        guard let renamed = MacSession(recovered: loaded, path: requested) else {
            MacTest.expect(false, "requested restore session")
            return
        }
        MacTest.expectEq(renamed.path, requested, "requested path wins")
        renamed.close()
    }

    /* A container captured after the file disappeared still knows the
     * missing baseline: a file that reappeared is a save conflict, not a
     * silent overwrite. */
    private static func testReappearedFile(_ dir: URL) {
        let work = dir.appendingPathComponent("reappeared")
        try? FileManager.default.createDirectory(at: work,
                                                 withIntermediateDirectories: true)
        let store = RecoveryStore(directory: work.appendingPathComponent("rec"))
        let target = work.appendingPathComponent("reappeared.txt")
        guard let source = makeDoc("buffer"), let doc = source.doc else {
            MacTest.expect(false, "reappeared source")
            return
        }
        var info = self.info(target.path)
        info.disk = .missing
        guard let url = store.write(doc: doc, info: info, replacing: nil) else {
            MacTest.expect(false, "reappeared write")
            source.close()
            return
        }
        source.close()
        guard let candidate = store.newest(),
              let restored = restore(store, candidate, path: target.path) else {
            MacTest.expect(false, "reappeared restore")
            return
        }
        defer { restored.close() }
        MacTest.expectEq(restored.disk.state, .missing, "missing baseline")

        MacTest.expect((try? Data("disk".utf8).write(to: target)) != nil,
                       "reappeared fixture")
        do {
            _ = try restored.saveChecked(to: target.path)
            MacTest.expect(false, "reappeared save must ask")
        } catch MacSaveConflict.changed {
            MacTest.expect(true, "reappeared save asks")
        } catch {
            MacTest.expect(false, "reappeared save reason")
        }

        try? FileManager.default.removeItem(at: target)
        MacTest.expect((try? restored.saveChecked(to: target.path)) != nil,
                       "missing target is recreated")
        MacTest.expect(store.delete(url), "reappeared container cleanup")
    }

    /* MARK: - Helpers */

    private static func makeDoc(_ text: String) -> MacSession? {
        guard let session = MacSession.untitled() else { return nil }
        _ = session.state?.insertText(text)
        return session
    }

    private struct InfoBuilder {
        let value: RecoveryStore.Info
        init(path: String) {
            var info = RecoveryStore.Info()
            info.path = path
            info.encoding = BRD_ENC_UTF8
            info.bom = true
            info.eolPolicy = BRD_EOL_CRLF
            info.disk = MacFileStat(state: .ok, size: 123,
                                    mtimeSec: 456, mtimeNsec: 789)
            var view = BrdViewPersist()
            brd_view_persist_init(&view)
            view.flags = BRD_VIEW_HAS_CARET | BRD_VIEW_HAS_CELL
                | BRD_VIEW_HAS_SOURCE | BRD_VIEW_HAS_SCROLL
            view.caret_row = 1
            view.caret_col = 3
            view.caret_cell = 2
            view.src_off = 42
            view.src_line_off = 40
            view.src_at_eol = 1
            view.caret_affinity = 1
            view.h_scroll = 5
            view.v_scroll = 7
            info.view = view
            value = info
        }
    }

    private static func info(_ path: String) -> RecoveryStore.Info {
        InfoBuilder(path: path).value
    }

    private static func expectInfo(_ got: RecoveryStore.Info,
                                   _ want: RecoveryStore.Info, _ name: String) {
        MacTest.expectEq(got.path, want.path, "\(name) path")
        MacTest.expectEq(got.encoding, want.encoding, "\(name) encoding")
        MacTest.expectEq(got.bom, want.bom, "\(name) bom")
        MacTest.expectEq(got.eolPolicy, want.eolPolicy, "\(name) eol")
        MacTest.expectEq(got.disk, want.disk, "\(name) disk")
        expectView(got.view, want.view, "\(name) view")
    }

    private static func expectView(_ got: BrdViewPersist?,
                                   _ want: BrdViewPersist, _ name: String) {
        guard let got = got else {
            MacTest.expect(false, "\(name) missing")
            return
        }
        MacTest.expectEq(got.flags, want.flags, "\(name) flags")
        MacTest.expectEq(got.caret_row, want.caret_row, "\(name) row")
        MacTest.expectEq(got.caret_col, want.caret_col, "\(name) col")
        MacTest.expectEq(got.caret_cell, want.caret_cell, "\(name) cell")
        MacTest.expectEq(got.src_off, want.src_off, "\(name) src")
        MacTest.expectEq(got.src_line_off, want.src_line_off,
                         "\(name) src line")
        MacTest.expectEq(got.src_at_eol, want.src_at_eol, "\(name) eol flag")
        MacTest.expectEq(got.caret_affinity, want.caret_affinity,
                         "\(name) affinity")
        MacTest.expectEq(got.h_scroll, want.h_scroll, "\(name) h scroll")
        MacTest.expectEq(got.v_scroll, want.v_scroll, "\(name) v scroll")
    }

    private static func restore(_ store: RecoveryStore,
                                _ candidate: RecoveryStore.Candidate,
                                path: String?) -> MacSession? {
        guard let loaded = store.load(candidate) else { return nil }
        return MacSession(recovered: loaded, path: path)
    }

    private static func validContainer() -> [UInt8] {
        let dir = FileManager.default.temporaryDirectory
            .appendingPathComponent("bred4-recovery-src-\(UUID().uuidString)")
        try? FileManager.default.createDirectory(at: dir,
                                                 withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: dir) }
        let store = RecoveryStore(directory: dir)
        guard let session = makeDoc("valid"), let doc = session.doc else {
            return []
        }
        guard let url = store.write(doc: doc, info: info("/tmp/v.txt"),
                                    replacing: nil),
              let data = try? Data(contentsOf: url) else {
            session.close()
            return []
        }
        session.close()
        return Array(data)
    }

    @discardableResult
    private static func setTime(_ url: URL, _ seconds: UInt64) -> Bool {
        guard var data = try? Data(contentsOf: url), data.count >= 32 else {
            return false
        }
        var value = seconds.littleEndian
        withUnsafeBytes(of: &value) { data.replaceSubrange(16..<24, with: $0) }
        guard patchHeaderCrc(&data) else { return false }
        return (try? data.write(to: url)) != nil
    }

    /* The time field sits inside the CRC-covered header: patching it must
     * refresh the v2 trailer. */
    private static func patchHeaderCrc(_ data: inout Data) -> Bool {
        var bytes = [UInt8](data)
        guard bytes.count >= 32 else { return false }
        let headerSize = Int(bytes[8]) | Int(bytes[9]) << 8
            | Int(bytes[10]) << 16 | Int(bytes[11]) << 24
        guard headerSize > 32, headerSize <= bytes.count else { return false }
        var crc = bytes.withUnsafeBytes { raw in
            brd_crc32_update(0xFFFF_FFFF, raw.baseAddress, 28)
        }
        crc = bytes.withUnsafeBytes { raw in
            brd_crc32_update(crc, raw.baseAddress!.advanced(by: 32),
                             headerSize - 32)
        }
        var le = brd_crc32_final(crc).littleEndian
        withUnsafeBytes(of: &le) { bytes.replaceSubrange(28..<32, with: $0) }
        data = Data(bytes)
        return true
    }

    private static func countFiles(_ dir: URL?, suffix: String) -> Int {
        guard let dir = dir else { return 0 }
        let urls = (try? FileManager.default.contentsOfDirectory(
            at: dir, includingPropertiesForKeys: nil, options: [])) ?? []
        return urls.filter { $0.lastPathComponent.hasSuffix(suffix) }.count
    }

    private static func countFiles(_ dir: URL?, prefix: String) -> Int {
        guard let dir = dir else { return 0 }
        let urls = (try? FileManager.default.contentsOfDirectory(
            at: dir, includingPropertiesForKeys: nil, options: [])) ?? []
        return urls.filter { $0.lastPathComponent.hasPrefix(prefix) }.count
    }

    private static func line(_ doc: UnsafeMutablePointer<BrdDoc>,
                             _ row: Int32) -> String {
        let bytes = brd_doc_line_bytes(doc, row)
        return String(decoding: UnsafeBufferPointer(start: bytes.ptr,
                                                    count: Int(bytes.len)),
                      as: UTF8.self)
    }
}
