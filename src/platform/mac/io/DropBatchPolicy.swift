import Foundation

/* Pure multi-drop decisions: dispatch mode, the checked-state model of the
 * N>=4 sheet and the open-file registry record codec. No FS, no UI. */
enum DropBatchPolicy {
    static let checkedLimit = 32
    static let warningAt = 16

    enum Mode: Equatable {
        case none
        case current
        case windows
        case dialog
    }

    static func mode(files: Int) -> Mode {
        if files < 1 { return .none }
        if files == 1 { return .current }
        if files <= 3 { return .windows }
        return .dialog
    }

    static func defaultChecked(_ files: Int) -> Int {
        min(checkedLimit, max(0, files))
    }

    static func stampOrder(_ paths: [String]) -> [String] {
        paths.reversed()
    }
}

struct DropSelectionModel {
    private(set) var checked: [Bool]

    init(fileCount: Int) {
        checked = Array(repeating: true,
                        count: DropBatchPolicy.defaultChecked(fileCount))
            + Array(repeating: false,
                    count: max(0, fileCount - DropBatchPolicy.checkedLimit))
    }

    var count: Int { checked.count }
    var openCount: Int { checked.lazy.filter { $0 }.count }
    var canOpen: Bool { openCount > 0 }
    var warning: Bool { openCount >= DropBatchPolicy.warningAt }
    var allChecked: Bool {
        openCount == min(count, DropBatchPolicy.checkedLimit)
    }

    var selectAllTitle: String {
        allChecked ? "Clear All" : "Select All"
    }

    mutating func toggle(_ index: Int) {
        guard checked.indices.contains(index) else { return }
        if checked[index] {
            checked[index] = false
        } else if openCount < DropBatchPolicy.checkedLimit {
            checked[index] = true
        }
    }

    mutating func selectAll() {
        choose(true)
    }

    mutating func clearAll() {
        choose(false)
    }

    private mutating func choose(_ on: Bool) {
        for index in checked.indices {
            checked[index] = on && index < DropBatchPolicy.checkedLimit
        }
    }

    var paths: [Int] {
        checked.indices.filter { checked[$0] }
    }
}

enum OpenRegistryPolicy {
    struct Entry: Codable, Equatable {
        var pid: Int32
        var bundle: String
        var path: String
    }

    private struct Snapshot: Codable {
        var version: Int
        var entries: [Entry]
    }

    static func encode(_ entries: [Entry]) -> Data? {
        try? JSONEncoder().encode(Snapshot(version: 1, entries: entries))
    }

    static func decode(_ data: Data) -> [Entry]? {
        (try? JSONDecoder().decode(Snapshot.self, from: data))?.entries
    }

    static func prune(_ entries: [Entry],
                      isLive: (Entry) -> Bool) -> [Entry] {
        entries.filter(isLive)
    }

    static func replacingSelf(_ entries: [Entry], pid: Int32,
                              bundle: String, path: String?) -> [Entry] {
        var next = entries.filter { $0.pid != pid }
        if let path = path {
            next.append(Entry(pid: pid, bundle: bundle, path: path))
        }
        return next
    }

    static func owner(of path: String, in entries: [Entry],
                      selfPid: Int32,
                      isSamePath: (String, String) -> Bool) -> Entry? {
        entries.first {
            $0.pid != selfPid && isSamePath($0.path, path)
        }
    }

    /* Case-sensitive on purpose: only the inode fallback may fold case
     * (a case-insensitive volume resolves both spellings to one file). */
    static func isSameLexicalPath(_ a: String, _ b: String) -> Bool {
        (a as NSString).standardizingPath == (b as NSString).standardizingPath
    }
}
