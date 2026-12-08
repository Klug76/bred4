import Bred4Core
import Foundation
import os

/* The mac diagnostics seam: the core reports out-of-memory events through
 * brd_oom_set_hook, and a closing session reports what the pool still
 * holds. Both sinks are swappable so the headless tests capture the
 * reports; the defaults write stderr (the win/tty convention) and the
 * unified log. Neither sink touches the filesystem (see the fs policy). */
enum MacLog {
    private static let logger = Logger(subsystem: "com.bred4.app",
                                       category: "core")

    /* Captured by the tests; production keeps the defaults below. */
    static var oomSink: (String, String, Int, String?) -> Void = {
        defaultOom($0, $1, $2, $3)
    }
    static var poolExitSink: (String, Bool) -> Void = {
        defaultPoolExit($0, $1)
    }

    static func oomLine(source: String, site: String, bytes: Int,
                        detail: String?) -> String {
        var line = "out of memory: \(source) \(site) \(bytes) bytes"
        if let detail, !detail.isEmpty { line += ": \(detail)" }
        return line
    }

    static func poolExitLine(blocks: Int, bytes: Int,
                             kinds: [Int] = []) -> String {
        var line = "flo exit: \(blocks) live blocks, \(bytes) bytes"
        guard blocks > 0 else { return line }
        line += " - LEAK"
        if kinds.count == Int(FLO_KIND_COUNT.rawValue) {
            line += " (lines \(kinds[Int(FLO_KIND_LINES.rawValue)]),"
                  + " gap \(kinds[Int(FLO_KIND_GAP.rawValue)]),"
                  + " undo \(kinds[Int(FLO_KIND_UNDO.rawValue)]),"
                  + " other \(kinds[Int(FLO_KIND_OTHER.rawValue)]))"
        }
        return line
    }

    static func poolExit(blocks: Int, bytes: Int, kinds: [Int] = []) {
        poolExitSink(poolExitLine(blocks: blocks, bytes: bytes, kinds: kinds),
                     blocks > 0)
    }

    /* App-level file-lifecycle lines (reload, conflicts, actual encoding).
     * Same unified-log level as a clean exit so the last line of a run
     * survives the process. */
    static func event(_ line: String) {
        fputs(line + "\n", stderr)
        logger.notice("\(line, privacy: .public)")
    }

    static func installOomHook() { brd_oom_set_hook(macOomHook) }
    static func removeOomHook() { brd_oom_set_hook(nil) }

    /* The hook runs inside a failed allocation: format and report only;
     * never call back into the core and never throw. */
    fileprivate static func reportOOM(source: UnsafePointer<CChar>?,
                                      site: UnsafePointer<CChar>?,
                                      bytes: Int,
                                      detail: UnsafePointer<CChar>?) {
        oomSink(source.map { String(cString: $0) } ?? "?",
                site.map { String(cString: $0) } ?? "?",
                bytes,
                detail.map { String(cString: $0) })
    }

    private static func defaultOom(_ source: String, _ site: String,
                                   _ bytes: Int, _ detail: String?) {
        let line = oomLine(source: source, site: site, bytes: bytes,
                           detail: detail)
        fputs(line + "\n", stderr)
        logger.fault("\(line, privacy: .public)")
    }

    /* A clean exit is logged at notice level: info-only entries are not
     * persisted once the process is gone, so the last line of a run would
     * be lost exactly when a support report needs it. */
    private static func defaultPoolExit(_ line: String, _ leak: Bool) {
        fputs(line + "\n", stderr)
        if leak {
            logger.fault("\(line, privacy: .public)")
        } else {
            logger.notice("\(line, privacy: .public)")
        }
    }
}

private let macOomHook: @convention(c) (UnsafePointer<CChar>?,
                                        UnsafePointer<CChar>?,
                                        Int,
                                        UnsafePointer<CChar>?) -> Void = {
    source, site, bytes, detail in
    MacLog.reportOOM(source: source, site: site, bytes: bytes, detail: detail)
}
