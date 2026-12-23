import Bred4Core
import Darwin
import Foundation

/* Headless session tests: open → edit → save round-trips that keep the
 * original encoding, BOM and per-line EOLs; Save As; the dirty flag; an
 * empty file; and the save stats for characters the target cannot carry.
 * No NSApplication: only Foundation and the core. */
@main
struct TestSessionMac {
    static func main() {
        let dir = FileManager.default.temporaryDirectory
            .appendingPathComponent("bred4-session-\(UUID().uuidString)")
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: dir) }

        testUtf8RoundTrip(dir)
        testLoadBaselineUndoCleans(dir)
        testDiskPending(dir)
        testFileState(dir)
        testExplicitEncoding(dir)
        testSnapshotBaseline(dir)
        testReloadAnchor(dir)
        testSaveConflict(dir)
        testSaveConflictAlias(dir)
        testFileWriterAttributes(dir)
        testSaveAsAndDirty(dir)
        testFailedSaveKeepsDirty(dir)
        testSaveAsEncodingOverride(dir)
        testSaveBomPolicy()
        testCp1251RoundTrip(dir)
        testUtf16Bom(dir)
        testEmptyFile(dir)
        testCloseIdempotent(dir)
        testCoreDiagnostics(dir)
        testMruStore(dir)
        testMruBatch(dir)
        testMruEncoding(dir)
        testMruLockUnavailable(dir)
        testStartupPathPolicy(dir)
        testDiskPolicy()
        testFileDropPolicy(dir)
        testUnverifiedSave(dir)
        testDropBatchPolicy()
        testOpenRegistryPolicy()
        testPathBrief()
        testSettingsStore(dir)
        testSettingsIndentStore(dir)
        testSettingsMerge(dir)
        testIndentApply(dir)
        testLanguagePolicy(dir)
        MacTest.finish()
    }

    /* MARK: - Path brief */

    /* The Recent menu shows a shortened path (win_path_brief rules with
     * "…/"): the same-named files from different folders must not look
     * identical. */
    private static func testPathBrief() {
        let short = "/Users/gladiator/work/cpp/bred4/README.md"
        MacTest.expectEq(PathBrief.brief(short, maxChars: 65), short,
                         "brief fits unchanged")

        let long = "/a/b/c/d/e/file.txt"
        MacTest.expectEq(long.count, 19, "fixture path length")
        let brief = PathBrief.brief(long, maxChars: 14)
        MacTest.expectEq(brief, "/a/b…/file.txt", "brief head and tail")
        MacTest.expectEq(brief.count, 14, "brief exact budget")

        /* the leaf always survives whole */
        let deep = "/root/one/two/three/four/five/six/seven/file.md"
        let deepBrief = PathBrief.brief(deep, maxChars: 24)
        MacTest.expect(deepBrief.hasSuffix("/file.md"), "brief keeps the leaf")
        MacTest.expect(deepBrief.contains("…/"), "brief marks the cut")
        MacTest.expectEq(deepBrief.count, 24, "deep brief exact budget")

        /* a leaf longer than the budget keeps its end (and extension) */
        let fatLeaf = "/x/" + String(repeating: "n", count: 40) + ".txt"
        let fatBrief = PathBrief.brief(fatLeaf, maxChars: 20)
        MacTest.expect(fatBrief.hasPrefix("/…/"), "fat leaf keeps the root")
        MacTest.expect(fatBrief.hasSuffix(".txt"), "fat leaf keeps extension")
        MacTest.expectEq(fatBrief.count, 20, "fat leaf exact budget")

        /* the tail grows by whole components up to 60% of the space */
        let comps = "/aa/bb/cc/dd/ee/ff/gg/file.txt"
        let compsBrief = PathBrief.brief(comps, maxChars: 22)
        MacTest.expect(!compsBrief.contains("//"), "brief no double slash")
        MacTest.expect(compsBrief.hasSuffix("file.txt"), "brief whole leaf")

        /* characters, not bytes: Cyrillic counts like ASCII */
        let cyr = "/данные/проекты/документы/файл.txt"
        let cyrBrief = PathBrief.brief(cyr, maxChars: 18)
        MacTest.expectEq(cyrBrief.count, 18, "cyrillic exact budget")
        MacTest.expect(cyrBrief.hasSuffix("файл.txt") || cyrBrief.contains("файл"),
                       "cyrillic leaf survives")

        /* tiny budgets fall back to the suffix */
        MacTest.expectEq(PathBrief.brief(long, maxChars: 3), "txt",
                         "tiny budget suffix")
    }

    private static func testFileDropPolicy(_ dir: URL) {
        let file1 = url(dir, "drop-file-one.txt")
        let file2 = url(dir, "drop file two ü.txt")
        let folder = url(dir, "drop-folder")
        let folder2 = url(dir, "drop-folder-two")
        try? FileManager.default.createDirectory(at: folder,
                                                 withIntermediateDirectories: true)
        try? FileManager.default.createDirectory(at: folder2,
                                                 withIntermediateDirectories: true)
        MacTest.expect(write(Array("one".utf8), to: file1),
                       "drop fixture file one")
        MacTest.expect(write(Array("two".utf8), to: file2),
                       "drop fixture file two")

        func pick(_ urls: [URL]) -> FileDropPolicy.Selection {
            FileDropPolicy.select(from: urls)
        }

        MacTest.expectEq(pick([]), FileDropPolicy.Selection(),
                         "drop empty list selects nothing")
        MacTest.expectEq(pick([file1, file2]),
                         FileDropPolicy.Selection(files: [file1, file2]),
                         "drop keeps both files in order")
        MacTest.expectEq(pick([folder, file1]),
                         FileDropPolicy.Selection(files: [file1], folders: [folder]),
                         "drop counts the leading folder")
        MacTest.expectEq(pick([file1, folder]),
                         FileDropPolicy.Selection(files: [file1], folders: [folder]),
                         "drop counts a trailing folder")
        MacTest.expectEq(pick([file1, folder, file2]),
                         FileDropPolicy.Selection(files: [file1, file2],
                                                  folders: [folder]),
                         "drop keeps file order around a folder")
        MacTest.expectEq(pick([folder, file2, folder2]),
                         FileDropPolicy.Selection(files: [file2],
                                                  folders: [folder, folder2]),
                         "drop collects the file and both folders")
        MacTest.expectEq(pick([folder, folder2]),
                         FileDropPolicy.Selection(folders: [folder, folder2]),
                         "drop folder-only counts folders")
        MacTest.expectEq(pick([file1, file1]),
                         FileDropPolicy.Selection(files: [file1]),
                         "drop dedupes an exact duplicate")
        MacTest.expectEq(pick([file1, URL(fileURLWithPath: file1.path)]),
                         FileDropPolicy.Selection(files: [file1]),
                         "drop dedupes the standardized twin")

        MacTest.expectEq(
            pick([URL(string: "https://example.com/a.txt")!]),
            FileDropPolicy.Selection(),
            "drop non-file URL ignored")
        MacTest.expectEq(
            pick([URL(string: "file://server/share/x.txt")!]),
            FileDropPolicy.Selection(),
            "drop non-local file URL ignored")

        if let remoteFolder = URL(string: "file://server" + folder.path),
           remoteFolder.host == "server",
           remoteFolder.path == folder.path {
            MacTest.expectEq(
                pick([remoteFolder]), FileDropPolicy.Selection(),
                "drop non-local URL is rejected before the stat")
        } else {
            MacTest.expect(false, "drop non-local folder fixture URL")
        }

        let missing = url(dir, "drop-missing-ü.txt")
        MacTest.expectEq(pick([missing]),
                         FileDropPolicy.Selection(files: [missing]),
                         "missing path reaches open error path")

        let folderLink = url(dir, "drop-folder-link")
        let fileLink = url(dir, "drop-file-link")
        try? FileManager.default.createSymbolicLink(
            atPath: folderLink.path, withDestinationPath: folder.path)
        try? FileManager.default.createSymbolicLink(
            atPath: fileLink.path, withDestinationPath: file1.path)
        MacTest.expectEq(pick([folderLink]),
                         FileDropPolicy.Selection(folders: [folderLink]),
                         "drop symlink to folder counted as folder")
        MacTest.expectEq(pick([fileLink]),
                         FileDropPolicy.Selection(files: [fileLink]),
                         "drop symlink to file accepted")

        let encoded = URL(fileURLWithPath: file2.path)
        guard let reparsed = URL(string: encoded.absoluteString) else {
            MacTest.expect(false, "drop percent URL parse")
            return
        }
        MacTest.expectEq(reparsed.path, file2.path,
                         "percent URL decodes to file path")
        MacTest.expectEq(pick([reparsed]),
                         FileDropPolicy.Selection(files: [reparsed]),
                         "drop percent URL accepted")

        MacTest.expectEq(
            pick([URL(string: folder.absoluteString + "/")!]),
            FileDropPolicy.Selection(
                folders: [URL(string: folder.absoluteString + "/")!]),
            "drop folder with trailing slash counted")

        let overflow = (0...FileDropPolicy.itemLimit).map {
            url(dir, "drop-bulk-\($0).txt")
        }
        MacTest.expectEq(FileDropPolicy.localURLCount(in: overflow),
                         FileDropPolicy.itemLimit + 1,
                         "local count sees the overflow")
        MacTest.expectEq(pick(overflow).refusal, .tooMany,
                         "drop over the item limit is refused")
        MacTest.expect(pick(overflow).files.isEmpty,
                       "too many items classify nothing")
        MacTest.expectEq(
            pick(Array(overflow.prefix(FileDropPolicy.itemLimit))).refusal, nil,
            "drop at the item limit is accepted")

        MacTest.expectEq(FileDropPolicy.localURLCount(in: [file1, folder]), 2,
                         "local count includes folders")
        MacTest.expectEq(FileDropPolicy.localURLCount(
            in: [URL(string: "https://example.com/a.txt")!]), 0,
                         "local count ignores web URLs")

        MacTest.expect(!FileDropPolicy.hasLocalFileURL(in: []),
                       "local drop check rejects empty")
        MacTest.expect(FileDropPolicy.hasLocalFileURL(in: [folder]),
                       "local drop check accepts a folder")
        MacTest.expect(FileDropPolicy.hasLocalFileURL(in: [file1]),
                       "local drop check accepts a file")
        MacTest.expect(!FileDropPolicy.hasLocalFileURL(
            in: [URL(string: "https://example.com/a.txt")!]),
                       "local drop check rejects a web URL")
        MacTest.expect(!FileDropPolicy.hasLocalFileURL(
            in: [URL(string: "file://server/share/x.txt")!]),
                       "local drop check rejects a non-local file URL")

        MacTest.expect(!FileDropPolicy.targetsCurrent(path: file1.path,
                                                      currentPath: nil),
                       "same-target nil current is false")
        MacTest.expect(FileDropPolicy.targetsCurrent(path: file1.path,
                                                      currentPath: file1.path),
                       "same-target exact path")
        MacTest.expect(FileDropPolicy.targetsCurrent(path: fileLink.path,
                                                      currentPath: file1.path),
                       "same-target symlink")
        MacTest.expect(!FileDropPolicy.targetsCurrent(path: file2.path,
                                                       currentPath: file1.path),
                       "same-target different file")

        MacTest.expect(FileDropPolicy.badgeCount(forLocalItems: 0) == nil,
                       "drop badge skips an empty drag")
        MacTest.expectEq(FileDropPolicy.badgeCount(forLocalItems: 1), 1,
                         "drop badge shows one item")
        MacTest.expectEq(
            FileDropPolicy.badgeCount(forLocalItems: FileDropPolicy.itemLimit),
            FileDropPolicy.itemLimit, "drop badge shows the limit")
        MacTest.expect(
            FileDropPolicy.badgeCount(
                forLocalItems: FileDropPolicy.itemLimit + 1) == nil,
            "drop badge skips an over-limit drag")
    }

    private static func testUnverifiedSave(_ dir: URL) {
        let file = url(dir, "unverified.txt")
        MacTest.expect(write(Array("abc".utf8), to: file),
                       "unverified fixture")
        let disk = MacFileStat.capture(file.path)
        guard let loaded = DocLoader.createEmpty(disk: disk, verified: false),
              let session = MacSession(loaded: loaded, path: file.path) else {
            MacTest.expect(false, "unverified session")
            return
        }
        defer { session.close() }
        do {
            _ = try session.saveChecked(to: file.path)
            MacTest.expect(false, "unverified baseline must ask first")
        } catch MacSaveConflict.unverified {
            MacTest.expect(true, "unverified baseline asks first")
        } catch {
            MacTest.expect(false, "unverified save failed: \(error)")
        }
        let stats = try? session.saveChecked(to: file.path, overwrite: true)
        MacTest.expect(stats != nil, "save over accepts the buffer")
        MacTest.expect(session.diskVerified,
                       "save over verifies the baseline")
    }

    private static func testDropBatchPolicy() {        MacTest.expectEq(DropBatchPolicy.mode(files: 0), .none,
                         "drop batch empty mode")
        MacTest.expectEq(DropBatchPolicy.mode(files: 1), .current,
                         "drop batch one replaces current")
        MacTest.expectEq(DropBatchPolicy.mode(files: 2), .windows,
                         "drop batch two windows")
        MacTest.expectEq(DropBatchPolicy.mode(files: 3), .windows,
                         "drop batch three windows")
        MacTest.expectEq(DropBatchPolicy.mode(files: 4), .dialog,
                         "drop batch four opens the sheet")
        MacTest.expectEq(DropBatchPolicy.defaultChecked(0), 0,
                         "drop checked empty")
        MacTest.expectEq(DropBatchPolicy.defaultChecked(3), 3,
                         "drop checked small batch")
        MacTest.expectEq(DropBatchPolicy.defaultChecked(40), 32,
                         "drop checked cap")
        MacTest.expectEq(DropBatchPolicy.stampOrder(["a", "b", "c"]),
                         ["c", "b", "a"], "drop stamp order reversed")

        var model = DropSelectionModel(fileCount: 4)
        MacTest.expectEq(model.openCount, 4, "sheet model starts checked")
        MacTest.expectEq(model.selectAllTitle, "Clear All",
                         "bulk action clears when all checked")
        model.toggle(1)
        MacTest.expectEq(model.openCount, 3, "sheet toggle off")
        MacTest.expectEq(model.selectAllTitle, "Select All",
                         "bulk action selects when some unchecked")
        model.toggle(1)
        MacTest.expectEq(model.openCount, 4, "sheet toggle on")
        model.clearAll()
        MacTest.expectEq(model.openCount, 0, "sheet clear all")
        MacTest.expect(!model.canOpen, "sheet cannot open zero")
        model.selectAll()
        MacTest.expectEq(model.openCount, 4, "sheet select all")
        MacTest.expectEq(model.paths, [0, 1, 2, 3], "sheet checked paths")

        var capped = DropSelectionModel(fileCount: 40)
        MacTest.expectEq(capped.openCount, 32, "sheet caps the default")
        capped.toggle(35)
        MacTest.expectEq(capped.openCount, 32, "sheet vetoes the 33rd check")
        capped.selectAll()
        MacTest.expectEq(capped.openCount, 32, "select all stays capped")
        capped.toggle(0)
        MacTest.expectEq(capped.openCount, 31, "sheet unchecks after cap")
        capped.toggle(35)
        MacTest.expectEq(capped.openCount, 32, "sheet allows back under cap")

        let short = DropSelectionModel(fileCount: 15)
        MacTest.expect(!short.warning, "sheet no warning below 16")
        var warn = DropSelectionModel(fileCount: 16)
        MacTest.expect(warn.warning, "sheet warns at 16")
        warn.toggle(0)
        MacTest.expect(!warn.warning,
                       "sheet warning follows the checked count")
    }

    private static func testOpenRegistryPolicy() {
        let a = OpenRegistryPolicy.Entry(pid: 10, bundle: "com.bred4.app",
                                         path: "/tmp/bred4-a.txt")
        let b = OpenRegistryPolicy.Entry(pid: 20, bundle: "com.bred4.app",
                                         path: "/private/tmp/bred4-b.txt")
        guard let data = OpenRegistryPolicy.encode([a, b]),
              let decoded = OpenRegistryPolicy.decode(data) else {
            MacTest.expect(false, "registry codec roundtrip")
            return
        }
        MacTest.expectEq(decoded, [a, b], "registry codec roundtrip")
        MacTest.expect(OpenRegistryPolicy.decode(Data("broken".utf8)) == nil,
                       "registry rejects broken json")

        let pruned = OpenRegistryPolicy.prune([a, b]) { $0.pid != 20 }
        MacTest.expectEq(pruned, [a], "registry prunes dead pids")

        let moved = OpenRegistryPolicy.Entry(pid: 10,
                                             bundle: "com.bred4.app",
                                             path: "/tmp/bred4-c.txt")
        MacTest.expectEq(
            OpenRegistryPolicy.replacingSelf([a, b], pid: 10,
                                             bundle: "com.bred4.app",
                                             path: moved.path),
            [b, moved], "registry replaces the self entry")
        MacTest.expectEq(
            OpenRegistryPolicy.replacingSelf([a, b], pid: 10,
                                             bundle: "com.bred4.app",
                                             path: nil),
            [b], "registry removes the self entry")

        let own = OpenRegistryPolicy.owner(of: "/TMP/BRED4-A.TXT", in: [a, b],
                                           selfPid: 99) {
            $0.caseInsensitiveCompare($1) == .orderedSame
        }
        MacTest.expectEq(own, a,
                         "registry owner matches case-insensitively")
        MacTest.expect(OpenRegistryPolicy.owner(of: a.path, in: [a],
                                                selfPid: 10) { $0 == $1 } == nil,
                       "registry owner excludes self")
        MacTest.expect(OpenRegistryPolicy.isSameLexicalPath("/tmp/a",
                                                            "/tmp/./a"),
                       "registry lexical compare standardizes")
        MacTest.expect(!OpenRegistryPolicy.isSameLexicalPath("/tmp/A.txt",
                                                             "/tmp/a.txt"),
                       "registry lexical compare keeps the case")
    }

    /* MARK: - Helpers */
    private static func url(_ dir: URL, _ name: String) -> URL {
        dir.appendingPathComponent(name)
    }

    private static func write(_ bytes: [UInt8], to url: URL) -> Bool {
        do {
            try Data(bytes).write(to: url)
            return true
        } catch {
            return false
        }
    }

    private static func read(_ url: URL) -> [UInt8] {
        (try? Data(contentsOf: url)).map { Array($0) } ?? []
    }

    private static func text(_ bytes: [UInt8]) -> String {
        String(decoding: bytes, as: UTF8.self)
    }

    private static func line(_ doc: UnsafeMutablePointer<BrdDoc>, _ row: Int32) -> String {
        let bytes = brd_doc_line_bytes(doc, row)
        return String(decoding: UnsafeBufferPointer(start: bytes.ptr, count: Int(bytes.len)),
                      as: UTF8.self)
    }

    /* Forced-decode fixture: the detection heuristic is not what these
     * tests are about. */
    private static func forcedSession(path: String, encoding: BrdEncoding) -> MacSession? {
        guard let data = try? Data(contentsOf: URL(fileURLWithPath: path)) else { return nil }
        let buf = malloc(data.count)!
        _ = data.withUnsafeBytes { src in
            memcpy(buf, src.baseAddress!, data.count)
        }
        guard let file = brd_file_from_mem_force(buf.assumingMemoryBound(to: UInt8.self),
                                                 data.count, encoding) else { return nil }
        guard let pool = flo_pool_create(64, posix_vmem_ops()) else {
            brd_file_close(file)
            return nil
        }
        guard let doc = brd_doc_from_file(file, pool) else {
            brd_file_close(file)
            flo_pool_destroy(pool)
            return nil
        }
        brd_cells_max_prime(doc)
        return MacSession(loaded: DocLoader.Loaded(pool: pool, file: file, doc: doc),
                          path: path)
    }

    private static func append(_ session: MacSession, _ text: String) {
        session.state?.move(.documentEnd, extend: false, visibleRows: 10)
        _ = session.state?.insertText(text)
    }

    /* MARK: - Tests */

    private static func testUtf8RoundTrip(_ dir: URL) {
        let file = url(dir, "roundtrip.txt")
        MacTest.expect(write(Array("one\ntwo\r\nthree".utf8), to: file), "fixture written")
        guard let session = MacSession.open(path: file.path) else {
            MacTest.expect(false, "utf8 open")
            return
        }
        defer { session.close() }
        MacTest.expectEq(session.encoding, BRD_ENC_UTF8, "utf8 detected")
        MacTest.expect(!session.bom, "utf8 has no bom")
        MacTest.expect(!session.dirty, "loaded document is clean")
        MacTest.expectEq(session.doc?.pointee.line_count, 3, "three lines")

        session.state?.move(.documentStart, extend: false, visibleRows: 10)
        _ = session.state?.insertText("A")
        MacTest.expect(session.dirty, "edit makes it dirty")
        guard let stats = session.save(to: file.path) else {
            MacTest.expect(false, "utf8 save")
            return
        }
        MacTest.expectEq(stats.unrepr_count, 0, "utf8 save has no replacements")
        MacTest.expect(!session.dirty, "save clears dirty")
        MacTest.expectEq(text(read(file)), "Aone\ntwo\r\nthree", "mixed EOLs preserved")

        guard let reopened = MacSession.open(path: file.path) else {
            MacTest.expect(false, "utf8 reopen")
            return
        }
        defer { reopened.close() }
        MacTest.expectEq(reopened.doc?.pointee.line_count, 3, "reopened line count")
        if let doc = reopened.doc {
            MacTest.expectEq(line(doc, 0), "Aone", "reopened line 0")
            MacTest.expectEq(line(doc, 1), "two", "reopened line 1")
            MacTest.expectEq(line(doc, 2), "three", "reopened line 2")
        }
    }

    /* Disk snapshots and the explicit-vs-auto encoding split. */
    private static func testFileState(_ dir: URL) {
        let file = url(dir, "file-state.txt")
        MacTest.expect(write(Array("abcd".utf8), to: file), "file-state fixture")
        let first = MacFileStat.capture(file.path)
        MacTest.expectEq(first.state, .ok, "stat ok")
        MacTest.expectEq(first.size, 4, "stat size")
        MacTest.expect(MacFileStat.capture(file.path) == first,
                       "unchanged stat matches")

        MacTest.expect(write(Array("abcdef".utf8), to: file), "file-state rewrite")
        let second = MacFileStat.capture(file.path)
        MacTest.expect(first != second, "rewritten file differs")

        try? FileManager.default.removeItem(at: file)
        MacTest.expectEq(MacFileStat.capture(file.path).state, .missing,
                         "removed file is missing")
        MacTest.expectEq(
            MacFileStat.capture(dir.appendingPathComponent("nope").path).state,
            .missing, "uncreated path is missing")
    }

    private static func testExplicitEncoding(_ dir: URL) {
        let cp = url(dir, "explicit-cp1251.txt")
        guard let cpBytes = "Привет".data(using: .windowsCP1251) else {
            MacTest.expect(false, "cp1251 encoder")
            return
        }
        MacTest.expect(write(Array(cpBytes), to: cp), "cp1251 fixture")
        do {
            let session = try MacSession.openChecked(path: cp.path,
                                                     encoding: BRD_ENC_CP1251)
            defer { session.close() }
            MacTest.expectEq(session.encoding, BRD_ENC_CP1251,
                             "explicit cp1251 adopted")
            if let doc = session.doc {
                MacTest.expectEq(line(doc, 0), "Привет",
                                 "explicit cp1251 text")
            }
        } catch {
            MacTest.expect(false, "explicit cp1251 open")
        }

        /* Explicit encoding treats a foreign BOM as data (win force
         * semantics); auto-detection still consumes it. */
        let bom = url(dir, "bom-force.txt")
        let bomBytes: [UInt8] = [0xEF, 0xBB, 0xBF] + Array("abc".utf8)
        MacTest.expect(write(bomBytes, to: bom), "bom fixture")
        do {
            let forced = try MacSession.openChecked(path: bom.path,
                                                    encoding: BRD_ENC_CP1251)
            defer { forced.close() }
            MacTest.expectEq(forced.encoding, BRD_ENC_CP1251,
                             "forced cp1251 keeps the encoding")
            MacTest.expect(!forced.bom, "foreign BOM is data under force")
            if let doc = forced.doc {
                MacTest.expectEq(line(doc, 0), "п»їabc",
                                 "foreign BOM bytes decoded as cp1251")
            }
        } catch {
            MacTest.expect(false, "forced cp1251 open")
        }
        do {
            let auto = try MacSession.openChecked(path: bom.path)
            defer { auto.close() }
            MacTest.expectEq(auto.encoding, BRD_ENC_UTF8, "auto detects bom")
            MacTest.expect(auto.bom, "auto keeps the bom flag")
            if let doc = auto.doc {
                MacTest.expectEq(line(doc, 0), "abc", "bom stripped by auto")
            }
        } catch {
            MacTest.expect(false, "auto bom open")
        }
    }

    private static func testSnapshotBaseline(_ dir: URL) {
        let file = url(dir, "baseline.txt")
        MacTest.expect(write(Array("abc".utf8), to: file), "baseline fixture")
        guard let session = MacSession.open(path: file.path) else {
            MacTest.expect(false, "baseline open")
            return
        }
        defer { session.close() }
        MacTest.expectEq(session.disk.state, .ok, "baseline state")
        MacTest.expectEq(session.disk.size, 3, "baseline size")
        MacTest.expect(session.disk == MacFileStat.capture(file.path),
                       "baseline matches the path snapshot")
        MacTest.expect(session.diskMatches(MacFileStat.capture(file.path)),
                       "diskMatches accepts the same snapshot")
    }

    /* Reload keeps the raw-source anchor: after a prefix is inserted the
     * caret follows the old byte offset, not the old logical row. */
    private static func testReloadAnchor(_ dir: URL) {
        let file = url(dir, "reload-anchor.txt")
        MacTest.expect(write(Array("one\ntwo\nthree\n".utf8), to: file),
                       "reload fixture")
        guard let old = MacSession.open(path: file.path) else {
            MacTest.expect(false, "reload open")
            return
        }
        defer { old.close() }
        MacTest.expect(old.state?.setCaret(row: 1, col: 1, updateGoal: true)
                       == true, "reload caret")
        var opts = BrdSaveOpts()
        opts.encoding = old.encoding
        opts.eol_override = old.eolPolicy
        opts.bom = old.bom
        guard let view = old.state?.captureReloadView(diskOpts: opts) else {
            MacTest.expect(false, "reload capture")
            return
        }
        MacTest.expect((view.flags & UInt32(BRD_VIEW_HAS_SOURCE)) != 0,
                       "reload capture has a source anchor")
        let srcOff = view.src_off

        MacTest.expect(write(Array("x\none\ntwo\nthree\n".utf8), to: file),
                       "reload rewrite")
        guard let fresh = MacSession.open(path: file.path) else {
            MacTest.expect(false, "reload reopen")
            return
        }
        defer { fresh.close() }
        fresh.state?.syncWrap(widthCells: 40, visibleRows: 10)
        fresh.state?.restoreReloadView(view)

        var row: Int32 = -1
        var col: UInt32 = 0
        if let brdFile = fresh.doc?.pointee.file,
           brd_file_source_point(brdFile, Int(srcOff), &row, &col, nil) {
            MacTest.expectEq(fresh.state?.view.caret_row ?? -999, row,
                             "reload caret row follows the source offset")
            MacTest.expectEq(fresh.state?.view.caret_col ?? -999, Int32(col),
                             "reload caret col follows the source offset")
        } else {
            MacTest.expect(false, "reload source point")
        }
        MacTest.expect(fresh.state?.view.caret_row != 1
                       || fresh.state?.view.caret_col != 1,
                       "reload ignores the old logical row")
    }

    /* A save over a newer file is refused until the user asks for the
     * overwrite; a successful overwrite refreshes the baseline. */
    private static func testSaveConflict(_ dir: URL) {
        let file = url(dir, "conflict.txt")
        MacTest.expect(write(Array("one".utf8), to: file), "conflict fixture")
        guard let session = MacSession.open(path: file.path) else {
            MacTest.expect(false, "conflict open")
            return
        }
        defer { session.close() }
        append(session, "x")
        MacTest.expect(write(Array("external".utf8), to: file),
                       "conflict external write")
        do {
            _ = try session.saveChecked(to: file.path)
            MacTest.expect(false, "conflict is detected")
        } catch let conflict as MacSaveConflict {
            if case .changed = conflict {
                MacTest.expect(true, "conflict is changed")
            } else {
                MacTest.expect(false, "conflict is changed")
            }
        } catch {
            MacTest.expect(false, "conflict is an error")
        }
        MacTest.expect(session.dirty, "refused save keeps dirty")

        do {
            try session.saveChecked(to: file.path, overwrite: true)
            MacTest.expectEq(text(read(file)), "onex", "overwrite writes the buffer")
            MacTest.expect(!session.dirty, "overwrite clears dirty")
            MacTest.expect(session.disk == MacFileStat.capture(file.path),
                           "overwrite refreshes the baseline")
        } catch {
            MacTest.expect(false, "overwrite save")
        }
        do {
            try session.saveChecked(to: file.path)
            MacTest.expect(true, "second save sees no conflict")
        } catch {
            MacTest.expect(false, "second save sees no conflict")
        }

        /* A removed file is its own conflict; Save Over recreates it. */
        try? FileManager.default.removeItem(at: file)
        append(session, "y")
        do {
            _ = try session.saveChecked(to: file.path)
            MacTest.expect(false, "removed file is detected")
        } catch let conflict as MacSaveConflict {
            if case .removed = conflict {
                MacTest.expect(true, "removed file conflict")
            } else {
                MacTest.expect(false, "removed file conflict")
            }
        } catch {
            MacTest.expect(false, "removed file conflict")
        }
        do {
            try session.saveChecked(to: file.path, overwrite: true)
            MacTest.expectEq(text(read(file)), "onexy", "removed file recreated")
        } catch {
            MacTest.expect(false, "removed file recreated")
        }

        /* Save As to a new path is not a conflict even when the original
         * file changed on disk. */
        let copy = url(dir, "conflict-copy.txt")
        MacTest.expect(write(Array("newer".utf8), to: file),
                       "conflict newer original")
        do {
            try session.saveChecked(to: copy.path)
            MacTest.expectEq(text(read(copy)), "onexy", "save as skips the guard")
        } catch {
            MacTest.expect(false, "save as skips the guard")
        }
    }

    /* A symlink or hard link to the open file is the same target: the
     * changed-on-disk guard must run even though the strings differ. */
    private static func testSaveConflictAlias(_ dir: URL) {
        let original = url(dir, "alias-original.txt")
        MacTest.expect(write(Array("one".utf8), to: original), "alias fixture")
        guard let session = MacSession.open(path: original.path) else {
            MacTest.expect(false, "alias open")
            return
        }
        defer { session.close() }
        append(session, "x")
        MacTest.expect(write(Array("external".utf8), to: original),
                       "alias external")

        let symlink = url(dir, "alias-link.txt")
        do {
            try FileManager.default.createSymbolicLink(
                atPath: symlink.path, withDestinationPath: original.path)
        } catch {
            MacTest.expect(false, "alias symlink fixture")
            return
        }
        expectChanged(session, to: symlink.path, "symlink")
        do {
            try session.saveChecked(to: symlink.path, overwrite: true)
            MacTest.expectEq(text(read(original)), "onex",
                             "symlink overwrite writes the target")
        } catch {
            MacTest.expect(false, "symlink overwrite")
        }

        let hardTarget = url(dir, "alias-hard.txt")
        MacTest.expect(write(Array("hard".utf8), to: hardTarget),
                       "alias hard fixture")
        guard let second = MacSession.open(path: hardTarget.path) else {
            MacTest.expect(false, "alias hard open")
            return
        }
        defer { second.close() }
        append(second, "y")
        MacTest.expect(write(Array("hard-external".utf8), to: hardTarget),
                       "alias hard external")
        let hard = url(dir, "alias-hard-link.txt")
        let rc = hardTarget.path.withCString { src in
            hard.path.withCString { dst in link(src, dst) }
        }
        MacTest.expectEq(rc, 0, "alias hardlink fixture")
        expectChanged(second, to: hard.path, "hardlink")
        do {
            try second.saveChecked(to: hard.path, overwrite: true)
            MacTest.expectEq(text(read(hard)), "hardy",
                             "hardlink overwrite writes the alias")
        } catch {
            MacTest.expect(false, "hardlink overwrite")
        }
    }

    private static func expectChanged(_ session: MacSession, to path: String,
                                      _ name: String) {
        do {
            _ = try session.saveChecked(to: path)
            MacTest.expect(false, "\(name) conflict detected")
        } catch let conflict as MacSaveConflict {
            if case .changed = conflict {
                MacTest.expect(true, "\(name) conflict is changed")
            } else {
                MacTest.expect(false, "\(name) conflict is changed")
            }
        } catch {
            MacTest.expect(false, "\(name) conflict is an error")
        }
    }

    /* Atomic write keeps the symlink and the existing mode; user xattrs are
     * copied best-effort. A dangling link is an error, not a replacement. */
    private static func testFileWriterAttributes(_ dir: URL) {
        let target = url(dir, "writer-target.txt")
        let link = url(dir, "writer-link.txt")
        MacTest.expect(write(Array("old".utf8), to: target), "writer fixture")
        try? FileManager.default.setAttributes([.posixPermissions: 0o640],
                                               ofItemAtPath: target.path)
        _ = target.path.withCString { path in
            "value".withCString { value in
                "user.test".withCString { name in
                    setxattr(path, name, value, 5, 0, 0)
                }
            }
        }
        try? FileManager.default.removeItem(at: link)
        do {
            try FileManager.default.createSymbolicLink(at: link,
                                                       withDestinationURL: target)
        } catch {
            MacTest.expect(false, "writer symlink fixture")
            return
        }

        do {
            try FileWriter.write(Data("new".utf8), to: link.path)
        } catch {
            MacTest.expect(false, "writer symlink save")
            return
        }
        let isLink = (try? FileManager.default.destinationOfSymbolicLink(
            atPath: link.path)) != nil
        MacTest.expect(isLink, "writer keeps the symlink")
        MacTest.expectEq(text(read(target)), "new", "writer writes the target")
        let attrs = try? FileManager.default.attributesOfItem(atPath: target.path)
        let mode = (attrs?[.posixPermissions] as? NSNumber)?.intValue ?? -1
        MacTest.expectEq(mode, 0o640, "writer keeps the mode")

        let xlen = target.path.withCString { path in
            "user.test".withCString { name in
                getxattr(path, name, nil, 0, 0, 0)
            }
        }
        MacTest.expectEq(xlen, 5, "writer copies user xattrs")

        let dangling = url(dir, "writer-dangling.txt")
        let gone = url(dir, "writer-gone.txt")
        try? FileManager.default.removeItem(at: dangling)
        try? FileManager.default.createSymbolicLink(at: dangling,
                                                    withDestinationURL: gone)
        do {
            try FileWriter.write(Data("x".utf8), to: dangling.path)
            MacTest.expect(false, "dangling symlink is an error")
        } catch {
            MacTest.expectEq(FileErrors.kind(error as NSError, writing: true),
                             BRD_FILE_ERR_BAD_NAME, "dangling symlink kind")
        }
    }

    private static func testSaveAsAndDirty(_ dir: URL) {
        let file = url(dir, "saveas.txt")
        let copy = url(dir, "saveas-copy.txt")
        MacTest.expect(write(Array("abc".utf8), to: file), "saveas fixture")
        guard let session = MacSession.open(path: file.path) else {
            MacTest.expect(false, "saveas open")
            return
        }
        defer { session.close() }
        append(session, "d")
        MacTest.expect(session.dirty, "dirty before save as")
        guard let stats = session.save(to: copy.path) else {
            MacTest.expect(false, "save as")
            return
        }
        MacTest.expectEq(stats.unrepr_count, 0, "save as replaces nothing")
        MacTest.expectEq(session.path ?? "", copy.path, "session follows the new path")
        MacTest.expect(!session.dirty, "save as clears dirty")
        MacTest.expectEq(text(read(file)), "abc", "original untouched")
        MacTest.expectEq(text(read(copy)), "abcd", "save as content")
        append(session, "e")
        MacTest.expect(session.dirty, "editing after save as is dirty")
    }

    /* Save As may switch the target encoding: the bytes follow the choice
     * and the session adopts the new metadata for the next ⌘S. */
    /* The saved marker is stamped only after a successful write: a save
     * that failed on disk leaves the document dirty. */
    private static func testFailedSaveKeepsDirty(_ dir: URL) {
        let file = url(dir, "failsave.txt")
        MacTest.expect(write(Array("abc".utf8), to: file), "failsave fixture")
        guard let session = MacSession.open(path: file.path) else {
            MacTest.expect(false, "failsave open")
            return
        }
        defer { session.close() }
        append(session, "d")
        MacTest.expect(session.dirty, "failsave dirty before the write")
        let missing = dir.appendingPathComponent("no-such-dir/out.txt")
        MacTest.expect(session.save(to: missing.path) == nil,
                       "save into a missing directory fails")
        MacTest.expect(session.dirty, "a failed save keeps dirty")
        MacTest.expectEq(session.path ?? "", file.path,
                         "a failed save keeps the path")
    }

    private static func testSaveAsEncodingOverride(_ dir: URL) {
        let file = url(dir, "encoding-src.txt")
        let utf16 = url(dir, "encoding-utf16.txt")
        let cp = url(dir, "encoding-cp1251.txt")
        MacTest.expect(write(Array("привет\r\nмир".utf8), to: file),
                       "encoding fixture")
        guard let session = MacSession.open(path: file.path) else {
            MacTest.expect(false, "encoding open")
            return
        }
        defer { session.close() }

        guard let stats = session.save(to: utf16.path,
                                       encoding: BRD_ENC_UTF16_LE,
                                       bom: true) else {
            MacTest.expect(false, "utf16 save as")
            return
        }
        MacTest.expectEq(stats.unrepr_count, 0, "utf16 save replaces nothing")
        let utf16Bytes = read(utf16)
        MacTest.expect(utf16Bytes.count >= 2 && utf16Bytes[0] == 0xFF
                       && utf16Bytes[1] == 0xFE, "utf16 bom written")
        MacTest.expectEq(session.encoding, BRD_ENC_UTF16_LE,
                         "session adopts utf16")
        MacTest.expect(session.bom, "session adopts the bom")
        MacTest.expectEq(session.path ?? "", utf16.path,
                         "session follows the utf16 path")
        guard let reopened = MacSession.open(path: utf16.path) else {
            MacTest.expect(false, "utf16 reopen")
            return
        }
        defer { reopened.close() }
        MacTest.expectEq(reopened.encoding, BRD_ENC_UTF16_LE, "utf16 detected")
        if let doc = reopened.doc {
            MacTest.expectEq(line(doc, 0), "привет", "utf16 line 0")
            MacTest.expectEq(line(doc, 1), "мир", "utf16 line 1")
        }

        guard session.save(to: cp.path, encoding: BRD_ENC_CP1251,
                           bom: false) != nil else {
            MacTest.expect(false, "cp1251 save as")
            return
        }
        let cpBytes: [UInt8] = [0xEF, 0xF0, 0xE8, 0xE2, 0xE5, 0xF2,
                                0x0D, 0x0A, 0xEC, 0xE8, 0xF0]
        MacTest.expectEq(read(cp), cpBytes, "cp1251 bytes")
        MacTest.expectEq(session.encoding, BRD_ENC_CP1251,
                         "session adopts cp1251")
        MacTest.expect(!session.bom, "cp1251 has no bom")
    }

    /* The save-panel BOM box: UTF-16 forces on, legacy forces off, and the
     * user's UTF-8 choice survives those disabled trips. */
    private static func testSaveBomPolicy() {
        var policy = SaveBomPolicy(preferred: true)
        let state = policy.apply(BRD_ENC_UTF8)
        MacTest.expect(state.on && state.enabled, "bom utf8 initial on")
        policy.userToggled(false, enabled: true)
        MacTest.expect(!policy.apply(BRD_ENC_UTF8).on, "bom utf8 user off")
        policy.userToggled(true, enabled: false)
        MacTest.expect(!policy.apply(BRD_ENC_UTF8).on,
                       "bom disabled toggle ignored")

        policy = SaveBomPolicy(preferred: true)
        let legacy = policy.apply(BRD_ENC_CP866)
        MacTest.expect(!legacy.on && !legacy.enabled, "bom legacy off")
        let back = policy.apply(BRD_ENC_UTF8)
        MacTest.expect(back.on && back.enabled, "bom utf8 survives legacy")
        let cp1251 = policy.apply(BRD_ENC_CP1251)
        MacTest.expect(!cp1251.on && !cp1251.enabled, "bom cp1251 off")
        for encoding in [BRD_ENC_UTF16_LE, BRD_ENC_UTF16_BE] {
            let utf16 = policy.apply(encoding)
            MacTest.expect(utf16.on && !utf16.enabled, "bom utf16 forced")
        }
        MacTest.expect(SaveBomPolicy.hasBOM(BRD_ENC_UTF8), "bom has utf8")
        MacTest.expect(SaveBomPolicy.hasBOM(BRD_ENC_UTF16_BE), "bom has utf16")
        MacTest.expect(!SaveBomPolicy.hasBOM(BRD_ENC_CP866), "bom lacks cp866")
    }

    private static func testCp1251RoundTrip(_ dir: URL) {
        let file = url(dir, "cp1251.txt")
        let cp1251: [UInt8] = [0xCF, 0xF0, 0xE8, 0xE2, 0xE5, 0xF2,
                               0x2C, 0x20, 0xEC, 0xE8, 0xF0, 0x21]
        MacTest.expect(write(cp1251, to: file), "cp1251 fixture")
        guard let session = forcedSession(path: file.path, encoding: BRD_ENC_CP1251) else {
            MacTest.expect(false, "cp1251 session")
            return
        }
        defer { session.close() }
        MacTest.expectEq(session.encoding, BRD_ENC_CP1251, "cp1251 metadata")
        if let doc = session.doc {
            MacTest.expectEq(line(doc, 0), "Привет, мир!", "cp1251 decoded")
        }

        append(session, " 🙂")
        guard let stats = session.save(to: file.path) else {
            MacTest.expect(false, "cp1251 save")
            return
        }
        MacTest.expectEq(stats.unrepr_count, 1, "emoji is unrepresentable in cp1251")
        let saved = read(file)
        MacTest.expect((saved.first ?? 0) == 0xCF, "cp1251 bytes stay cp1251")
        MacTest.expect((saved.last ?? 0) == 0x3F, "unrepresentable character becomes '?'")

        guard let reopened = forcedSession(path: file.path, encoding: BRD_ENC_CP1251) else {
            MacTest.expect(false, "cp1251 reopen")
            return
        }
        defer { reopened.close() }
        if let doc = reopened.doc {
            MacTest.expectEq(line(doc, 0), "Привет, мир! ?", "cp1251 round-trip text")
        }
    }

    private static func testUtf16Bom(_ dir: URL) {
        let file = url(dir, "utf16.txt")
        var bytes: [UInt8] = [0xFF, 0xFE]
        for unit in Array("Hi\n".utf16) {
            bytes.append(UInt8(unit & 0xFF))
            bytes.append(UInt8(unit >> 8))
        }
        MacTest.expect(write(bytes, to: file), "utf16 fixture")
        guard let session = MacSession.open(path: file.path) else {
            MacTest.expect(false, "utf16 open")
            return
        }
        defer { session.close() }
        MacTest.expectEq(session.encoding, BRD_ENC_UTF16_LE, "utf16le detected")
        MacTest.expect(session.bom, "utf16 bom flag")
        session.state?.move(.documentEnd, extend: false, visibleRows: 10)
        _ = session.state?.insertText("!")
        guard session.save(to: file.path) != nil else {
            MacTest.expect(false, "utf16 save")
            return
        }
        let saved = read(file)
        MacTest.expectEq(Array(saved.prefix(2)), [0xFF, 0xFE], "utf16 bom preserved")
        let body = Array(saved.dropFirst(2))
        var units: [UInt16] = []
        var i = 0
        while i + 1 < body.count {
            units.append(UInt16(body[i]) | (UInt16(body[i + 1]) << 8))
            i += 2
        }
        MacTest.expectEq(String(decoding: units, as: UTF16.self), "Hi\n!",
                         "utf16 content round-trip")
    }

    private static func testEmptyFile(_ dir: URL) {
        let file = url(dir, "empty.txt")
        MacTest.expect(write([], to: file), "empty fixture")
        guard let session = MacSession.open(path: file.path) else {
            MacTest.expect(false, "empty open")
            return
        }
        defer { session.close() }
        MacTest.expectEq(session.doc?.pointee.line_count, 1, "empty file is one empty line")
        MacTest.expect(!session.dirty, "empty file is clean")
        _ = session.state?.insertText("hi")
        MacTest.expect(session.save(to: file.path) != nil, "empty file saved")
        MacTest.expectEq(text(read(file)), "hi", "empty file gained the text")
        guard let reopened = MacSession.open(path: file.path) else {
            MacTest.expect(false, "empty reopen")
            return
        }
        defer { reopened.close() }
        if let doc = reopened.doc {
            MacTest.expectEq(line(doc, 0), "hi", "saved empty file reopens")
        }
    }

    private static func testMruStore(_ dir: URL) {
        let file = url(dir, "mru.ini")
        guard let store = MruStore(fileURL: file) else {
            MacTest.expect(false, "mru store")
            return
        }
        store.touch(path: "/tmp/a.txt")
        store.touch(path: "/tmp/b.txt")
        MacTest.expectEq(store.paths, ["/tmp/b.txt", "/tmp/a.txt"],
                         "mru lifts the newest to the front")
        store.touch(path: "/tmp/a.txt")
        MacTest.expectEq(store.paths, ["/tmp/a.txt", "/tmp/b.txt"],
                         "re-touch refreshes the entry")
        store.remove(path: "/tmp/a.txt")
        MacTest.expectEq(store.paths, ["/tmp/b.txt"], "mru remove")
        store.clear()
        MacTest.expectEq(store.paths, [], "mru clear")

        /* View state: flags caret | cell | scroll, no raw-file anchor. */
        var persist = BrdViewPersist()
        brd_view_persist_init(&persist)
        persist.flags = 0x1 | 0x4 | 0x8
        persist.caret_row = 3
        persist.caret_col = 7
        persist.caret_cell = 9
        persist.h_scroll = 1
        persist.v_scroll = 2
        store.touch(path: "/tmp/c.txt", view: persist, encoding: 1)
        MacTest.expect(store.view(for: "/tmp/c.txt") != nil, "mru view stored")
        MacTest.expect(store.view(for: "/tmp/missing.txt") == nil,
                       "mru view is per path")

        guard let reloaded = MruStore(fileURL: file) else {
            MacTest.expect(false, "mru reload")
            return
        }
        MacTest.expectEq(reloaded.paths, ["/tmp/c.txt"], "mru persists across instances")
        if var view = reloaded.view(for: "/tmp/c.txt") {
            MacTest.expect(brd_view_persist_equal(&view, &persist),
                           "mru view round-trips")
            MacTest.expectEq(view.caret_col, Int32(7), "mru view caret col")
            MacTest.expectEq(view.v_scroll, Int32(2), "mru view scroll")
        } else {
            MacTest.expect(false, "mru view survives reload")
        }

        /* Name identity follows macOS (case-insensitive), and a matching
         * entry adopts the caller's spelling. */
        reloaded.touch(path: "/tmp/MiXeD.txt", view: persist, encoding: 1)
        reloaded.touch(path: "/tmp/mixed.TXT", view: persist, encoding: 1)
        MacTest.expectEq(reloaded.paths.first, "/tmp/mixed.TXT",
                         "mru folds the name case and keeps the last spelling")
        MacTest.expect(reloaded.view(for: "/tmp/MIXED.txt") != nil,
                       "mru view lookup folds the name case")

        /* Paths are stored, never resolved: a link and its target are two
         * entries by design. */
        let target = url(dir, "target.txt")
        let link = url(dir, "link.txt")
        try? "x".write(to: target, atomically: true, encoding: .utf8)
        try? FileManager.default.createSymbolicLink(at: link,
                                                   withDestinationURL: target)
        reloaded.touch(path: link.path)
        reloaded.touch(path: target.path)
        let aliases = reloaded.paths.filter {
            $0 == link.path || $0 == target.path
        }
        MacTest.expectEq(aliases.count, 2, "mru keeps a link and its target apart")
    }

    private static func testMruBatch(_ dir: URL) {
        let file = url(dir, "mru-batch.ini")
        guard let first = MruStore(fileURL: file),
              let second = MruStore(fileURL: file) else {
            MacTest.expect(false, "mru batch stores")
            return
        }
        first.touchBatch(paths: ["/tmp/b1.txt", "/tmp/b2.txt",
                                 "/tmp/b3.txt"])
        MacTest.expectEq(first.paths,
                         ["/tmp/b1.txt", "/tmp/b2.txt", "/tmp/b3.txt"],
                         "mru batch leaves the first path on top")

        second.touch(path: "/tmp/b4.txt")
        guard let reread = MruStore(fileURL: file) else {
            MacTest.expect(false, "mru batch reread")
            return
        }
        MacTest.expectEq(reread.paths,
                         ["/tmp/b4.txt", "/tmp/b1.txt", "/tmp/b2.txt",
                          "/tmp/b3.txt"],
                         "mru merge keeps a concurrent writer")

        first.touch(path: "/tmp/b5.txt")
        guard let after = MruStore(fileURL: file) else {
            MacTest.expect(false, "mru merge reread")
            return
        }
        MacTest.expectEq(after.paths.first, "/tmp/b5.txt",
                         "mru merge lifts the newest local touch")
        MacTest.expect(after.paths.contains("/tmp/b4.txt"),
                       "mru merge keeps the other writer's entry")

        let nested = dir.appendingPathComponent("nested/mru.ini")
        guard let fresh = MruStore(fileURL: nested) else {
            MacTest.expect(false, "mru nested store")
            return
        }
        fresh.touch(path: "/tmp/nested.txt")
        MacTest.expectEq(fresh.paths, ["/tmp/nested.txt"],
                         "mru creates its directory before the lock")
    }

    private static func testMruEncoding(_ dir: URL) {
        let file = url(dir, "mru-encoding.ini")
        guard let store = MruStore(fileURL: file) else {
            MacTest.expect(false, "mru encoding store")
            return
        }
        var view = BrdViewPersist()
        brd_view_persist_init(&view)
        store.touch(path: "/tmp/Encoded.TXT", view: view,
                    encoding: Int32(BRD_ENC_CP1251.rawValue))
        MacTest.expectEq(store.encoding(for: "/tmp/encoded.txt") ?? -999,
                         Int32(BRD_ENC_CP1251.rawValue),
                         "mru encoding lookup folds the name case")
        MacTest.expect(store.encoding(for: "/tmp/missing.txt") == nil,
                       "mru encoding is per path")
        store.touch(path: "/tmp/NoEncoding.txt", view: view)
        MacTest.expectEq(store.encoding(for: "/tmp/noencoding.txt") ?? -999, -1,
                         "mru stores -1 when the caller has no encoding")
    }

    /* A second instance holding the lock makes a touch memory-only. clear
     * and remove skip both memory and disk: a later merge would bring the
     * disk entries back. */
    private static func testMruLockUnavailable(_ dir: URL) {
        let file = url(dir, "mru-lock.ini")
        let lock = file.appendingPathExtension("lock")
        guard let store = MruStore(fileURL: file) else {
            MacTest.expect(false, "mru lock store")
            return
        }
        try? FileManager.default.createDirectory(
            at: lock, withIntermediateDirectories: true)
        store.touch(path: "/tmp/locked.txt")
        MacTest.expectEq(store.paths, ["/tmp/locked.txt"],
                         "mru touch keeps memory without the lock")
        MacTest.expect(!FileManager.default.fileExists(atPath: file.path),
                       "mru touch skips disk without the lock")

        try? FileManager.default.removeItem(at: lock)
        store.touch(path: "/tmp/written.txt")
        MacTest.expectEq(Array(store.paths.prefix(2)),
                         ["/tmp/written.txt", "/tmp/locked.txt"],
                         "mru writes the memory-only touch later")
        guard let reread = MruStore(fileURL: file) else {
            MacTest.expect(false, "mru lock reread")
            return
        }
        MacTest.expectEq(reread.paths,
                         ["/tmp/written.txt", "/tmp/locked.txt"],
                         "mru persists the memory-only touch")

        try? FileManager.default.removeItem(at: lock)
        try? FileManager.default.createDirectory(
            at: lock, withIntermediateDirectories: true)
        store.remove(path: "/tmp/written.txt")
        MacTest.expect(store.paths.contains("/tmp/written.txt"),
                       "mru remove skips memory without the lock")
        store.clear()
        MacTest.expectEq(store.paths.count, 2,
                         "mru clear skips memory without the lock")
        try? FileManager.default.removeItem(at: lock)

        guard let unchanged = MruStore(fileURL: file) else {
            MacTest.expect(false, "mru lock disk reread")
            return
        }
        MacTest.expect(unchanged.paths.contains("/tmp/written.txt"),
                       "mru remove leaves the disk list intact")
    }

    private static func testStartupPathPolicy(_ dir: URL) {
        let exists: (String) -> Bool = { $0.hasPrefix("/exists") }
        MacTest.expectEq(StartupPathPolicy.path(arguments: ["bred4"],
                                                fileExists: exists),
                         nil, "startup ignores no arguments")
        MacTest.expectEq(
            StartupPathPolicy.path(
                arguments: ["bred4", "--open-path", "/nowhere.txt"],
                fileExists: exists),
            "/nowhere.txt", "startup trusts --open-path")
        MacTest.expectEq(
            StartupPathPolicy.path(arguments: ["bred4", "/exists/a.txt"],
                                   fileExists: exists),
            "/exists/a.txt", "startup accepts an existing bare path")
        MacTest.expectEq(
            StartupPathPolicy.path(arguments: ["bred4", "/missing/a.txt"],
                                   fileExists: exists),
            nil, "startup ignores a missing bare path")
        MacTest.expectEq(
            StartupPathPolicy.path(arguments: ["bred4", "-psn_0_1"],
                                   fileExists: exists),
            nil, "startup ignores a service argument")
        MacTest.expectEq(
            StartupPathPolicy.path(arguments: ["bred4", "--open-path"],
                                   fileExists: exists),
            nil, "startup ignores a valueless --open-path")
        MacTest.expectEq(
            StartupPathPolicy.path(
                arguments: ["bred4", "/exists/a.txt",
                            "--open-path", "/nowhere.txt"],
                fileExists: exists),
            "/nowhere.txt", "startup prefers --open-path")
        MacTest.expectEq(
            StartupPathPolicy.path(arguments: ["bred4", "/exists/dir"],
                                   fileExists: { _ in true }),
            "/exists/dir", "startup accepts an existing directory")

        let real = url(dir, "startup-real.txt")
        MacTest.expect(write(Array("x".utf8), to: real),
                       "startup fixture")
        MacTest.expectEq(StartupPathPolicy.path(arguments: ["bred4", real.path]),
                         real.path, "startup default existence check")
        MacTest.expectEq(
            StartupPathPolicy.path(
                arguments: ["bred4", url(dir, "startup-missing.txt").path]),
            nil, "startup default rejects a missing path")
    }

    /* The P1 repro at the session level: a pathful load stamps the
     * baseline, so undo back to the loaded text is clean. */
    private static func testLoadBaselineUndoCleans(_ dir: URL) {
        let file = url(dir, "loadbaseline.txt")
        guard write(Array("abc".utf8), to: file) else {
            MacTest.expect(false, "load-baseline fixture written")
            return
        }
        guard let session = MacSession.open(path: file.path) else {
            MacTest.expect(false, "load-baseline open")
            return
        }
        defer { session.close() }
        MacTest.expect(!session.dirty, "loaded document is clean")
        session.state?.move(.documentEnd, extend: false, visibleRows: 10)
        _ = session.state?.insertText("d")
        MacTest.expect(session.dirty, "edit after load dirties")
        _ = session.state?.undo()
        MacTest.expect(!session.dirty,
                       "undo back to the loaded text is clean (P1)")
    }

    /* A notified divergence keeps Save available on a clean document and
     * is cleared by a successful save. */
    private static func testDiskPending(_ dir: URL) {
        let file = url(dir, "pending.txt")
        guard write(Array("abc".utf8), to: file) else {
            MacTest.expect(false, "pending fixture written")
            return
        }
        guard let session = MacSession.open(path: file.path) else {
            MacTest.expect(false, "pending open")
            return
        }
        defer { session.close() }
        MacTest.expect(!session.diskPending, "fresh load has no pending")
        let baseline = session.disk
        let changed = MacFileStat(state: .ok, size: 4,
                                  mtimeSec: baseline.mtimeSec + 1,
                                  mtimeNsec: baseline.mtimeNsec)
        session.lastDiskNotice = changed
        MacTest.expect(session.diskPending, "a notified change is pending")
        MacTest.expect(MacDiskPolicy.saveEnabled(dirty: session.dirty,
                                                 pending: session.diskPending),
                       "pending alone enables Save")
        session.lastDiskNotice = .missing
        MacTest.expect(session.diskPending, "a missing notice is pending")
        session.lastDiskNotice = baseline
        MacTest.expect(!session.diskPending,
                       "a notice equal to the baseline is not pending")
        session.lastDiskNotice = changed
        MacTest.expect(session.save(to: file.path) != nil, "clean save accepted")
        MacTest.expect(!session.diskPending, "a successful save clears pending")
    }

    private static func testDiskPolicy() {
        let base = MacFileStat(state: .ok, size: 3, mtimeSec: 10,
                               mtimeNsec: 0)
        let changed = MacFileStat(state: .ok, size: 4, mtimeSec: 11,
                                  mtimeNsec: 0)
        MacTest.expectEq(
            MacDiskPolicy.activation(baseline: base, current: base,
                                     dirty: false, mode: .auto,
                                     lastNotice: nil), .none,
            "disk policy unchanged")
        MacTest.expectEq(
            MacDiskPolicy.activation(baseline: base, current: changed,
                                     dirty: false, mode: .auto,
                                     lastNotice: nil), .autoReload,
            "disk policy clean auto reload")
        MacTest.expectEq(
            MacDiskPolicy.activation(baseline: base, current: changed,
                                     dirty: true, mode: .auto,
                                     lastNotice: nil), .askDirty,
            "disk policy dirty auto asks")
        MacTest.expectEq(
            MacDiskPolicy.activation(baseline: base, current: changed,
                                     dirty: false, mode: .ask,
                                     lastNotice: nil), .askClean,
            "disk policy clean ask")
        MacTest.expectEq(
            MacDiskPolicy.activation(baseline: base, current: changed,
                                     dirty: true, mode: .ask,
                                     lastNotice: nil), .askDirty,
            "disk policy dirty ask")
        MacTest.expectEq(
            MacDiskPolicy.activation(baseline: base,
                                     current: .missing, dirty: false,
                                     mode: .auto, lastNotice: nil), .missing,
            "disk policy missing")
        MacTest.expectEq(
            MacDiskPolicy.activation(baseline: base,
                                     current: .inaccessible, dirty: false,
                                     mode: .auto, lastNotice: nil),
            .inaccessible, "disk policy inaccessible")
        MacTest.expectEq(
            MacDiskPolicy.activation(baseline: base, current: changed,
                                     dirty: false, mode: .auto,
                                     lastNotice: changed), .none,
            "disk policy suppresses the told snapshot")
        MacTest.expectEq(
            MacDiskPolicy.activation(baseline: base,
                                     current: .missing, dirty: false,
                                     mode: .auto,
                                     lastNotice: changed), .missing,
            "disk policy asks for a newer snapshot")
        MacTest.expectEq(
            MacDiskPolicy.activation(baseline: .inaccessible,
                                     current: changed, dirty: false,
                                     mode: .auto, lastNotice: nil), .none,
            "disk policy unknown baseline is quiet")

        MacTest.expect(!MacDiskPolicy.diskPending(baseline: base,
                                                  lastNotice: nil),
                       "no notice means no pending")
        MacTest.expect(MacDiskPolicy.diskPending(baseline: base,
                                                 lastNotice: changed),
                       "a diverged notice means pending")
        MacTest.expect(!MacDiskPolicy.diskPending(baseline: base,
                                                  lastNotice: base),
                       "a baseline notice means no pending")
        MacTest.expect(MacDiskPolicy.diskPending(baseline: base,
                                                 lastNotice: .missing),
                       "a missing notice means pending")
        MacTest.expect(!MacDiskPolicy.diskPending(baseline: .inaccessible,
                                                  lastNotice: changed),
                       "an unknown baseline never pends")
        MacTest.expect(!MacDiskPolicy.saveEnabled(dirty: false, pending: false),
                       "clean and resolved disables Save")
        MacTest.expect(MacDiskPolicy.saveEnabled(dirty: false, pending: true),
                       "pending enables Save")
        MacTest.expect(MacDiskPolicy.saveEnabled(dirty: true, pending: false),
                       "dirty enables Save")

        MacTest.expectEq(MacDropSameFileAlert.action(diskMatches: true,
                                                     dirty: false),
                         .unchangedClean, "drop same-file unchanged clean")
        MacTest.expectEq(MacDropSameFileAlert.action(diskMatches: true,
                                                     dirty: true),
                         .unchangedDirty, "drop same-file unchanged dirty")
        MacTest.expectEq(MacDropSameFileAlert.action(diskMatches: false,
                                                     dirty: false),
                         .changedClean, "drop same-file changed clean")
        MacTest.expectEq(MacDropSameFileAlert.action(diskMatches: false,
                                                     dirty: true),
                         .changedDirty, "drop same-file changed dirty")

        for dirty in [false, true] {
            MacTest.expectEq(
                MacDiskPolicy.activation(baseline: base, current: changed,
                                         dirty: dirty, mode: .notify,
                                         lastNotice: nil), .notify,
                "disk policy notify clean/dirty \(dirty)")
            MacTest.expectEq(
                MacDiskPolicy.activation(baseline: base, current: .missing,
                                         dirty: dirty, mode: .notify,
                                         lastNotice: nil), .notify,
                "disk policy notify missing \(dirty)")
            MacTest.expectEq(
                MacDiskPolicy.activation(baseline: base, current: .inaccessible,
                                         dirty: dirty, mode: .notify,
                                         lastNotice: nil), .notify,
                "disk policy notify inaccessible \(dirty)")
        }
        MacTest.expectEq(
            MacDiskPolicy.activation(baseline: base, current: changed,
                                     dirty: false, mode: .notify,
                                     lastNotice: changed), .none,
            "disk policy notify suppresses the told snapshot")
        MacTest.expectEq(
            MacDiskPolicy.activation(baseline: base, current: .missing,
                                     dirty: false, mode: .notify,
                                     lastNotice: changed), .notify,
            "disk policy notify reports a newer missing snapshot")

        MacTest.expectEq(MacReloadMode(setting: 0), .notify,
                         "reload setting 0 is notify")
        MacTest.expectEq(MacReloadMode(setting: 1), .ask,
                         "reload setting 1 is ask")
        MacTest.expectEq(MacReloadMode(setting: 2), .auto,
                         "reload setting 2 is auto")
        MacTest.expectEq(MacReloadMode(setting: 9), .auto,
                         "reload setting fallback is auto")
        for mode in [MacReloadMode.notify, .ask, .auto] {
            MacTest.expectEq(MacReloadMode(setting: mode.settingValue), mode,
                             "reload setting round-trip \(mode)")
        }
        MacTest.expectEq(MacSettings().reloadMode, Int32(2),
                         "reload default is auto (2)")
    }

    private static func testSettingsIndentStore(_ dir: URL) {
        let file = url(dir, "settings-indent.ini")
        guard let store = SettingsStore(fileURL: file) else {
            MacTest.expect(false, "indent store")
            return
        }
        MacTest.expectEq(store.tabSize(forPath: "/tmp/a.txt"), Int32(4),
                         "indent default tab size")
        MacTest.expectEq(store.indentMode(forPath: "/tmp/a.txt"),
                         BRD_INDENT_AUTO, "indent default mode auto")
        MacTest.expect(!store.indent(forPath: "/tmp/a.txt").vspace,
                       "indent default vspace txt off")
        MacTest.expect(store.indent(forPath: "/tmp/a.c").vspace,
                       "indent default vspace C on")
        MacTest.expect(store.indent(forPath: "/tmp/Makefile").vspace,
                       "indent default follows exact filename language")
        MacTest.expect(store.indent(forPath: "/tmp/.gitconfig").vspace,
                       "indent default follows dotfile language")
        MacTest.expect(!store.indent(forExtension: "untitled",
                                     language: BRD_LANG_NONE).vspace,
                       "indent extension untitled default off")
        MacTest.expect(store.indent(forExtension: "untitled",
                                    language: BRD_LANG_MAKE).vspace,
                       "indent explicit language default on")
        MacTest.expect(store.indent(forExtension: "foo",
                                    language: BRD_LANG_PYTHON).vspace,
                       "indent syntax override language default on")

        store.setTabSize(8, forPath: "/tmp/a.txt")
        store.setIndentMode(BRD_INDENT_SPACES, forPath: "/tmp/a.txt")
        store.setVspace(true, forPath: "/tmp/a.txt")
        store.setReloadMode(.notify)
        guard let reloaded = SettingsStore(fileURL: file) else {
            MacTest.expect(false, "indent store reload")
            return
        }
        MacTest.expectEq(reloaded.values.tabSizeOverrides["txt"], Int32(8),
                         "tab size override persisted")
        MacTest.expectEq(reloaded.values.indentOverrides["txt"], Int32(1),
                         "indent override persisted")
        MacTest.expect(reloaded.values.vspaceOverrides["txt"] == true,
                       "vspace override persisted")
        MacTest.expectEq(reloaded.values.reloadMode, Int32(0),
                         "reload notify persisted")
        let raw = text(read(file))
        MacTest.expect(raw.contains("tab.txt=8"), "tab key written")
        MacTest.expect(raw.contains("indent.txt=spaces"),
                       "indent key written as string")
        MacTest.expect(raw.contains("vspace.txt=1"), "vspace key written")
        MacTest.expect(raw.contains("reload_on_activate=0"),
                       "reload key written")
        let resolved = reloaded.indent(forPath: "/tmp/a.txt")
        MacTest.expectEq(resolved.tab_size, Int32(8), "resolved tab size")
        MacTest.expectEq(resolved.mode, BRD_INDENT_SPACES, "resolved mode")
        MacTest.expect(resolved.vspace, "resolved vspace")

        reloaded.setTabSize(99, forPath: "/tmp/a.txt")
        MacTest.expectEq(reloaded.values.tabSizeOverrides["txt"], Int32(16),
                         "setter clamps tab size high")
        reloaded.setTabSize(0, forPath: "/tmp/a.txt")
        MacTest.expectEq(reloaded.values.tabSizeOverrides["txt"], Int32(1),
                         "setter clamps tab size low")
        reloaded.setTabSize(4, forPath: "/tmp/a.txt")
        MacTest.expect(reloaded.values.tabSizeOverrides["txt"] == nil,
                       "default tab size prunes the override")
        reloaded.setIndentMode(BRD_INDENT_AUTO, forPath: "/tmp/a.txt")
        MacTest.expect(reloaded.values.indentOverrides["txt"] == nil,
                       "auto indent prunes the override")
        reloaded.setVspace(false, forPath: "/tmp/a.txt")
        MacTest.expect(reloaded.values.vspaceOverrides["txt"] == nil,
                       "default vspace prunes the override")

        reloaded.setSyntax(Int32(BRD_LANG_JSON.rawValue), forExtension: "json")
        reloaded.setDiag(2, forExtension: "json")
        reloaded.setTabSize(8, forExtension: "json")
        reloaded.setIndentMode(BRD_INDENT_TABS, forExtension: "json")
        reloaded.setVspace(false, forExtension: "json")
        reloaded.clearTypeOverrides(forExtension: "json")
        guard let cleared = SettingsStore(fileURL: file) else {
            MacTest.expect(false, "indent cleared reload")
            return
        }
        MacTest.expect(cleared.syntaxValue(forExtension: "json") == nil
                       && cleared.diagValue(forExtension: "json") == 0
                       && cleared.values.tabSizeOverrides["json"] == nil
                       && cleared.values.indentOverrides["json"] == nil
                       && cleared.values.vspaceOverrides["json"] == nil,
                       "clear removes all five type overrides")

        reloaded.setTabSize(7, forExtension: "a/b")
        reloaded.setTypeOverrides(
            forExtension: "md", language: BRD_LANG_MD,
            syntax: Int32(BRD_LANG_MD.rawValue), diag: 1,
            tabSize: 2, mode: BRD_INDENT_TABS, vspace: false)
        guard let typed = SettingsStore(fileURL: file) else {
            MacTest.expect(false, "typed overrides reload")
            return
        }
        MacTest.expectEq(typed.values.tabSizeOverrides["a_b"], Int32(7),
                         "slash extension key folds to underscore")
        MacTest.expectEq(typed.syntaxValue(forExtension: "md"),
                         Int32(BRD_LANG_MD.rawValue), "typed syntax")
        MacTest.expectEq(typed.diagValue(forExtension: "md"), Int32(1),
                         "typed diag")
        MacTest.expectEq(typed.values.tabSizeOverrides["md"], Int32(2),
                         "typed tab size")
        MacTest.expectEq(typed.values.indentOverrides["md"], Int32(2),
                         "typed indent tabs")
        MacTest.expect(typed.values.vspaceOverrides["md"] == false,
                       "typed vspace override")

        let fixture = url(dir, "indent-read.ini")
        let ini = "version=1\n[indent]\n"
            + "tab.txt=7\nindent.txt=spaces\nindent.txt=auto\n"
            + "vspace.txt=on\ntab.c=99\nindent.c=weird\n"
            + "tab.bad/x=3\nvspace.c=off\n"
            + "[settings]\nreload_on_activate=1\n"
        MacTest.expect(write(Array(ini.utf8), to: fixture), "indent read fixture")
        guard let fixtureStore = SettingsStore(fileURL: fixture) else {
            MacTest.expect(false, "indent read store")
            return
        }
        MacTest.expectEq(fixtureStore.values.tabSizeOverrides["txt"], Int32(7),
                         "read tab size")
        MacTest.expect(fixtureStore.values.indentOverrides["txt"] == nil,
                       "auto after spaces clears indent override")
        MacTest.expect(fixtureStore.values.vspaceOverrides["txt"] == true,
                       "read vspace on")
        MacTest.expect(fixtureStore.values.tabSizeOverrides["c"] == nil,
                       "read ignores out-of-range tab size")
        MacTest.expect(fixtureStore.values.indentOverrides["c"] == nil,
                       "read ignores invalid indent value")
        MacTest.expect(fixtureStore.values.vspaceOverrides["c"] == false,
                       "read vspace off")
        MacTest.expect(fixtureStore.values.tabSizeOverrides["bad/x"] == nil,
                       "read rejects slash extension key")
        MacTest.expectEq(fixtureStore.values.reloadMode, Int32(1),
                         "read reload ask")

        let invalid = url(dir, "indent-invalid.ini")
        MacTest.expect(write(Array(
            ("version=1\n[indent]\ntab.txt=0\nvspace.txt=maybe\n"
             + "[settings]\nreload_on_activate=9\n").utf8),
            to: invalid), "indent invalid fixture")
        guard let invalidStore = SettingsStore(fileURL: invalid) else {
            MacTest.expect(false, "indent invalid store")
            return
        }
        MacTest.expect(invalidStore.values.tabSizeOverrides["txt"] == nil,
                       "read ignores zero tab size")
        MacTest.expect(invalidStore.values.vspaceOverrides["txt"] == nil,
                       "read ignores bad vspace value")
        MacTest.expectEq(invalidStore.values.reloadMode, Int32(2),
                         "read ignores invalid reload mode")

        MacTest.expectEq(SettingsStore.parseTabSize("8"), Int32(8),
                         "parse tab size")
        MacTest.expectEq(SettingsStore.parseTabSize(" 99 "), Int32(16),
                         "parse tab size clamps")
        MacTest.expectEq(SettingsStore.parseTabSize("-2"), Int32(1),
                         "parse tab size clamps low")
        MacTest.expect(SettingsStore.parseTabSize("abc") == nil,
                       "parse tab size rejects text")
        MacTest.expect(SettingsStore.parseTabSize("") == nil,
                       "parse tab size rejects empty")
    }

    private static func testIndentApply(_ dir: URL) {
        let file = url(dir, "indent-apply.c")
        MacTest.expect(write(Array("a\tb\n".utf8), to: file), "indent fixture")
        guard let session = MacSession.open(path: file.path),
              let doc = session.doc else {
            MacTest.expect(false, "indent apply open")
            return
        }
        defer { session.close() }
        MacTest.expectEq(doc.pointee.tab_size, Int32(4), "initial tab size")
        MacTest.expectEq(doc.pointee.indent_mode, UInt8(0), "initial indent auto")
        MacTest.expectEq(brd_grid_line_cells(doc, 0), UInt32(5),
                         "initial tab cells")
        var prefs = brd_indent_defaults(BRD_LANG_CPP)
        prefs.tab_size = 8
        prefs.mode = BRD_INDENT_SPACES
        prefs.vspace = false
        let changed = session.applyIndent(prefs)
        MacTest.expect(changed, "apply indent reports tab change")
        MacTest.expectEq(doc.pointee.tab_size, Int32(8), "apply tab size")
        MacTest.expectEq(doc.pointee.indent_mode,
                         UInt8(truncatingIfNeeded: BRD_INDENT_SPACES.rawValue),
                         "apply indent mode")
        MacTest.expectEq(brd_grid_line_cells(doc, 0), UInt32(9),
                         "apply tab changes cells")
        MacTest.expect(!session.applyIndent(prefs),
                       "same tab size is not a change")
        prefs.mode = BRD_INDENT_TABS
        MacTest.expect(!session.applyIndent(prefs),
                       "mode-only change is not a tab change")
        MacTest.expectEq(doc.pointee.indent_mode,
                         UInt8(truncatingIfNeeded: BRD_INDENT_TABS.rawValue),
                         "mode-only change applied")
    }

    private static func testSettingsStore(_ dir: URL) {
        let file = url(dir, "settings.ini")
        guard let store = SettingsStore(fileURL: file) else {
            MacTest.expect(false, "settings store")
            return
        }
        MacTest.expect(store.values.lineNumbers, "settings default line numbers")
        MacTest.expect(!store.values.invisibles, "settings default invisibles")
        MacTest.expect(!store.values.crosshair, "settings default crosshair")
        MacTest.expect(store.values.highlightBrackets,
                       "settings default brackets")
        MacTest.expect(!store.values.wrap, "settings default wrap")
        MacTest.expectEq(store.values.fontPt, Int32(13), "settings default font")
        MacTest.expectEq(store.values.theme, Int32(0), "settings default theme")
        MacTest.expect(!store.vspace(forPath: "/tmp/a.txt"),
                       "vspace default for txt is off")
        MacTest.expect(store.vspace(forPath: "/tmp/a.c"),
                       "vspace default for C is on")
        MacTest.expect(!store.vspace(forPath: nil),
                       "vspace default for untitled is off")
        store.setVspace(true, forPath: "/tmp/a.txt")
        store.setVspace(false, forPath: "/tmp/a.c")

        store.update {
            $0.lineNumbers = false
            $0.invisibles = true
            $0.crosshair = true
            $0.highlightBrackets = false
            $0.wrap = true
            $0.fontPt = 24
            $0.theme = 2
        }
        guard let reloaded = SettingsStore(fileURL: file) else {
            MacTest.expect(false, "settings reload")
            return
        }
        MacTest.expect(!reloaded.values.lineNumbers, "settings line numbers persisted")
        MacTest.expect(reloaded.values.invisibles, "settings invisibles persisted")
        MacTest.expect(reloaded.values.crosshair, "settings crosshair persisted")
        MacTest.expect(!reloaded.values.highlightBrackets,
                       "settings brackets persisted")
        MacTest.expect(reloaded.values.wrap, "settings wrap persisted")
        MacTest.expectEq(reloaded.values.fontPt, Int32(24), "settings font persisted")
        MacTest.expectEq(reloaded.values.theme, Int32(2), "settings theme persisted")
        MacTest.expect(reloaded.values.vspaceOverrides["txt"] == true,
                       "vspace txt override persisted")
        MacTest.expect(reloaded.values.vspaceOverrides["c"] == false,
                       "vspace C override persisted")
        MacTest.expect(reloaded.vspace(forPath: "/tmp/a.txt"),
                       "vspace txt resolves the override")
        MacTest.expect(!reloaded.vspace(forPath: "/tmp/a.c"),
                       "vspace C resolves the override")

        reloaded.setSyntax(Int32(BRD_LANG_JSON.rawValue), forExtension: "json")
        reloaded.setDiag(2, forExtension: "json")
        reloaded.update {
            $0.syntaxEnabled = false
            $0.diagTips = false
        }
        guard let syntaxReloaded = SettingsStore(fileURL: file) else {
            MacTest.expect(false, "syntax settings reload")
            return
        }
        MacTest.expectEq(syntaxReloaded.syntaxValue(forExtension: "json"),
                         Int32(BRD_LANG_JSON.rawValue),
                         "syntax override persisted")
        MacTest.expectEq(syntaxReloaded.diagValue(forExtension: "json"),
                         Int32(2), "diagnostics override persisted")
        MacTest.expect(!syntaxReloaded.values.syntaxEnabled,
                       "syntax master persisted")
        MacTest.expect(!syntaxReloaded.values.diagTips,
                       "diag tips persisted")
        MacTest.expect(syntaxReloaded.values.diagnosticsEnabled,
                       "diagnostics master stays on")

        reloaded.update {
            $0.fontPt = 100
            $0.theme = 9
        }
        MacTest.expectEq(reloaded.values.fontPt, Int32(72), "font size clamped")
        MacTest.expectEq(reloaded.values.theme, Int32(2), "theme clamped")
        reloaded.update { $0.fontPt = 5 }
        MacTest.expectEq(reloaded.values.fontPt, Int32(6), "font size clamped low")

        let weird = "/tmp/name.tx\nt"
        let weirdKey = SettingsStore.extensionKey(forPath: weird)
        MacTest.expectEq(weirdKey, "tx_t", "settings sanitizes extension keys")
        store.setSyntax(Int32(BRD_LANG_JSON.rawValue), forPath: weird)
        store.setDiag(2, forPath: weird)
        store.setVspace(true, forPath: weird)
        guard let weirdReloaded = SettingsStore(fileURL: file) else {
            MacTest.expect(false, "settings weird reload")
            return
        }
        MacTest.expectEq(weirdReloaded.syntaxValue(forExtension: weirdKey),
                         Int32(BRD_LANG_JSON.rawValue),
                         "settings weird syntax round-trip")
        MacTest.expectEq(weirdReloaded.diagValue(forExtension: weirdKey), 2,
                         "settings weird diag round-trip")
        MacTest.expect(weirdReloaded.values.vspaceOverrides[weirdKey] == true,
                       "settings weird vspace round-trip")

        let emptyKeys = url(dir, "empty-keys.ini")
        MacTest.expect(write(Array("version=1\nvspace.=1\nsyntax.=1\ndiag.=2\n".utf8),
                             to: emptyKeys), "empty key fixture")
        guard let emptyStore = SettingsStore(fileURL: emptyKeys) else {
            MacTest.expect(false, "empty key store")
            return
        }
        MacTest.expect(emptyStore.values.vspaceOverrides[""] == nil,
                       "settings empty vspace dropped")
        MacTest.expect(emptyStore.values.syntaxOverrides[""] == nil,
                       "settings empty syntax dropped")
        MacTest.expect(emptyStore.values.diagOverrides[""] == nil,
                       "settings empty diag dropped")

        let broken = url(dir, "broken.ini")
        MacTest.expect(write(Array("not an ini".utf8), to: broken), "broken settings fixture")
        guard let defaults = SettingsStore(fileURL: broken) else {
            MacTest.expect(false, "broken settings store")
            return
        }
        MacTest.expectEq(defaults.values.fontPt, Int32(13),
                         "broken settings fall back to defaults")
    }

    /* Two instances loaded before either writes must merge their fields
     * instead of replacing the whole file. */
    private static func testSettingsMerge(_ dir: URL) {
        let file = url(dir, "settings-merge.ini")
        guard let a = SettingsStore(fileURL: file),
              let b = SettingsStore(fileURL: file),
              let stale = SettingsStore(fileURL: file) else {
            MacTest.expect(false, "settings merge stores")
            return
        }
        a.update { $0.theme = 2 }
        b.update {
            $0.fontPt = 24
            $0.printMarginXmm = 40
            $0.printMarginYmm = 30
        }
        guard let merged = SettingsStore(fileURL: file) else {
            MacTest.expect(false, "settings merge reload")
            return
        }
        MacTest.expectEq(merged.values.theme, Int32(2),
                         "other instance theme survives")
        MacTest.expectEq(merged.values.fontPt, Int32(24),
                         "other instance font survives")
        MacTest.expectEq(merged.values.printMarginXmm, Int32(40),
                         "other instance margin x survives")
        MacTest.expectEq(merged.values.printMarginYmm, Int32(30),
                         "other instance margin y survives")

        a.update { $0.theme = 1 }
        stale.update { $0.theme = 2 }
        guard let last = SettingsStore(fileURL: file) else {
            MacTest.expect(false, "settings last writer reload")
            return
        }
        MacTest.expectEq(last.values.theme, Int32(2),
                         "last writer wins one field")

        a.setVspace(true, forPath: "/tmp/settings-merge.txt")
        b.setSyntax(Int32(BRD_LANG_JSON.rawValue), forExtension: "json")
        guard let dicts = SettingsStore(fileURL: file) else {
            MacTest.expect(false, "settings dictionary reload")
            return
        }
        MacTest.expect(dicts.values.vspaceOverrides["txt"] == true,
                       "vspace override survives another field")
        MacTest.expectEq(dicts.syntaxValue(forExtension: "json"),
                         Int32(BRD_LANG_JSON.rawValue),
                         "syntax override survives another field")

        guard let remove = SettingsStore(fileURL: file) else {
            MacTest.expect(false, "settings removal store")
            return
        }
        remove.setSyntax(nil, forExtension: "json")
        guard let removed = SettingsStore(fileURL: file) else {
            MacTest.expect(false, "settings removal reload")
            return
        }
        MacTest.expect(removed.syntaxValue(forExtension: "json") == nil,
                       "removed override stays removed")

        guard let noop = SettingsStore(fileURL: file) else {
            MacTest.expect(false, "settings no-op store")
            return
        }
        let before = try? Data(contentsOf: file)
        let font = noop.values.fontPt
        noop.update { $0.fontPt = font }
        let after = try? Data(contentsOf: file)
        MacTest.expect(before == after, "no-op update does not rewrite the file")

        let lockFile = url(dir, "settings-lock.ini")
        guard let locked = SettingsStore(fileURL: lockFile) else {
            MacTest.expect(false, "settings lock store")
            return
        }
        let lockDir = lockFile.appendingPathExtension("lock")
        try? FileManager.default.createDirectory(
            at: lockDir, withIntermediateDirectories: true)
        locked.update { $0.theme = 2 }
        MacTest.expectEq(locked.values.theme, Int32(2),
                         "lock failure keeps the change in memory")
        MacTest.expect(!FileManager.default.fileExists(atPath: lockFile.path),
                       "lock failure does not write the file")
        try? FileManager.default.removeItem(at: lockDir)
        locked.update { $0.fontPt = 24 }
        guard let flushed = SettingsStore(fileURL: lockFile) else {
            MacTest.expect(false, "settings flush reload")
            return
        }
        MacTest.expectEq(flushed.values.theme, Int32(2),
                         "pending theme flushes on the next save")
        MacTest.expectEq(flushed.values.fontPt, Int32(24),
                         "next change flushes with the pending one")

        a.setTabSize(8, forPath: "/tmp/settings-merge.txt")
        b.setIndentMode(BRD_INDENT_TABS, forPath: "/tmp/settings-merge.txt")
        b.setReloadMode(.notify)
        guard let mergedIndent = SettingsStore(fileURL: file) else {
            MacTest.expect(false, "settings indent merge reload")
            return
        }
        MacTest.expectEq(mergedIndent.values.tabSizeOverrides["txt"], Int32(8),
                         "merged tab size survives another instance")
        MacTest.expectEq(mergedIndent.values.indentOverrides["txt"], Int32(2),
                         "merged indent mode survives another instance")
        MacTest.expectEq(mergedIndent.values.reloadMode, Int32(0),
                         "merged reload mode")
        b.setReloadMode(.auto)
        guard let mergedReload = SettingsStore(fileURL: file) else {
            MacTest.expect(false, "settings reload merge reload")
            return
        }
        MacTest.expectEq(mergedReload.values.reloadMode, Int32(2),
                         "last reload mode writer wins")
    }

    private static func scanDiagnostics(_ session: MacSession) {
        guard let doc = session.doc else { return }
        var steps = 0
        while brd_diag_pending(doc) && steps < 1000 {
            _ = brd_diag_scan_step(doc, 65536)
            steps += 1
        }
    }

    private static func testLanguagePolicy(_ dir: URL) {
        let broken = url(dir, "broken.json")
        MacTest.expect(write(Array("{\"a\": }".utf8), to: broken),
                       "json fixture")
        guard let session = MacSession.open(path: broken.path) else {
            MacTest.expect(false, "json open")
            return
        }
        defer { session.close() }
        MacTest.expectEq(session.language, BRD_LANG_JSON,
                         "json language detected")
        scanDiagnostics(session)
        MacTest.expect(session.diagCount > 0, "json diagnostics published")
        MacTest.expect(!session.diagTruncated, "diagnostics not truncated")

        session.applyPolicies(syntaxEnabled: false, syntaxOverride: nil,
                              diagEnabled: true, diagOverride: nil)
        MacTest.expectEq(session.language, BRD_LANG_NONE,
                         "syntax master disables highlighting")
        scanDiagnostics(session)
        MacTest.expect(session.diagCount > 0,
                       "diagnostics survive the syntax master switch")

        session.applyPolicies(syntaxEnabled: false,
                              syntaxOverride: Int32(BRD_LANG_JSON.rawValue),
                              diagEnabled: true, diagOverride: nil)
        MacTest.expectEq(session.language, BRD_LANG_JSON,
                         "per-type syntax wins over the master switch")

        session.applyPolicies(syntaxEnabled: true,
                              syntaxOverride: Int32(BRD_LANG_JSON.rawValue),
                              diagEnabled: true, diagOverride: 2)
        MacTest.expectEq(session.language, BRD_LANG_JSON,
                         "manual syntax override")
        scanDiagnostics(session)
        MacTest.expectEq(session.diagCount, 0,
                         "per-type diagnostics off detaches the validator")
        session.applyPolicies(syntaxEnabled: true, syntaxOverride: 0,
                              diagEnabled: true, diagOverride: nil)
        MacTest.expectEq(session.language, BRD_LANG_NONE,
                         "per-type off disables highlighting")
        scanDiagnostics(session)
        MacTest.expect(session.diagCount > 0,
                       "diagnostics survive a per-type syntax Off")

        let sniff = url(dir, "script.txt")
        MacTest.expect(write(Array("#!/usr/bin/env python\nprint(1)\n".utf8),
                             to: sniff), "sniff fixture")
        guard let sniffed = MacSession.open(path: sniff.path) else {
            MacTest.expect(false, "sniff open")
            return
        }
        defer { sniffed.close() }
        MacTest.expectEq(sniffed.language, BRD_LANG_PYTHON,
                         "first line selects the language")

        let plain = url(dir, "payload.txt")
        MacTest.expect(write(Array("hello\n".utf8), to: plain),
                       "save-as fixture")
        guard let saveAs = MacSession.open(path: plain.path) else {
            MacTest.expect(false, "save-as open")
            return
        }
        defer { saveAs.close() }
        MacTest.expectEq(saveAs.language, BRD_LANG_NONE,
                         "plain text stays plain")
        let target = url(dir, "payload.json")
        MacTest.expect(saveAs.save(to: target.path) != nil, "save as json")
        MacTest.expectEq(saveAs.language, BRD_LANG_JSON,
                         "save as re-detects the language")
    }

    private static func testCloseIdempotent(_ dir: URL) {
        let file = url(dir, "close.txt")
        MacTest.expect(write(Array("x".utf8), to: file), "close fixture")
        guard let session = MacSession.open(path: file.path) else {
            MacTest.expect(false, "close open")
            return
        }
        session.close()
        session.close()
        MacTest.expect(true, "double close is safe")
    }

    /* The core diagnostics seams: the OOM hook reaches the swappable sink
     * and is removed again; the pool exit report is the leak gate (no
     * stderr parsing). */
    private static func testCoreDiagnostics(_ dir: URL) {
        var reports: [(String, String, Int, String?)] = []
        var exits: [(String, Bool)] = []
        let oomStore = MacLog.oomSink
        let exitStore = MacLog.poolExitSink
        MacLog.oomSink = { reports.append(($0, $1, $2, $3)) }
        MacLog.poolExitSink = { exits.append(($0, $1)) }
        MacLog.installOomHook()
        defer {
            MacLog.removeOomHook()
            MacLog.oomSink = oomStore
            MacLog.poolExitSink = exitStore
        }

        brd_oom_report("malloc", "test.site", 4096, "detail")
        MacTest.expectEq(reports.count, 1, "oom hook reaches the sink")
        if reports.count == 1 {
            MacTest.expectEq(reports[0].0, "malloc", "oom source")
            MacTest.expectEq(reports[0].1, "test.site", "oom site")
            MacTest.expectEq(reports[0].2, 4096, "oom bytes")
            MacTest.expectEq(reports[0].3, "detail", "oom detail")
        }
        brd_oom_report("flo", "pool", 0, nil)
        MacTest.expectEq(reports.count, 2, "oom without detail reaches the sink")
        if reports.count == 2 {
            MacTest.expect(reports[1].3 == nil, "oom detail is nil")
        }
        MacTest.expectEq(
            MacLog.oomLine(source: "malloc", site: "s", bytes: 12,
                           detail: "d"),
            "out of memory: malloc s 12 bytes: d", "oom line format")
        MacTest.expectEq(MacLog.poolExitLine(blocks: 0, bytes: 0),
                         "flo exit: 0 live blocks, 0 bytes", "clean pool line")
        MacTest.expectEq(MacLog.poolExitLine(blocks: 2, bytes: 64),
                         "flo exit: 2 live blocks, 64 bytes - LEAK",
                         "leak pool line")
        MacTest.expectEq(
            MacLog.poolExitLine(blocks: 2, bytes: 64, kinds: [1, 2, 3, 4]),
            "flo exit: 2 live blocks, 64 bytes - LEAK"
                + " (lines 2, gap 3, undo 4, other 1)",
            "leak pool line with block kinds")

        /* Every editing path hands the pool back empty: one session per
         * operation, closed after the edits; the exit report is the gate. */
        let cases: [(String, (EditState) -> Void)] = [
            ("typing", { st in st.insertText("abc\ndef") }),
            ("undo", { st in st.insertText("abc"); _ = st.undo() }),
            ("paste", { st in st.pasteText("one\ntwo") }),
            ("wrap", { st in
                st.setWrap(true)
                st.finishCaret(rows: 4, cells: 16)
            }),
            ("composition", { st in
                _ = st.setMarkedText("に")
                _ = st.commitMarkedText("本")
            }),
            ("replace", { st in
                _ = st.replaceSpan(row: 0, col: 0, oldLen: 3,
                                   newBytes: Array("x".utf8))
            }),
        ]
        for (index, item) in cases.enumerated() {
            let file = url(dir, "poolexit-\(index).txt")
            MacTest.expect(write(Array("abcdef\nxy".utf8), to: file),
                           "pool exit fixture \(item.0)")
            guard let session = MacSession.open(path: file.path),
                  let state = session.state else {
                MacTest.expect(false, "pool exit open \(item.0)")
                continue
            }
            item.1(state)
            let before = exits.count
            session.close()
            MacTest.expectEq(exits.count, before + 1,
                             "pool exit report \(item.0)")
            if exits.count > before {
                MacTest.expect(!exits[before].1,
                               "pool exits clean after \(item.0)")
            }
            MacTest.expectEq(session.exitReport?.blocks ?? -1, 0,
                             "pool exit blocks after \(item.0)")
        }
    }
}
