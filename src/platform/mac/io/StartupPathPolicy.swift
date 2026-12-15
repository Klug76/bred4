import Foundation

/* Launch arguments: `--open-path` is explicit and trusted (a missing file
 * becomes the usual open error). The legacy bare first argument is what
 * `open --args <file>` passes, so it stays, but only for an existing path:
 * a dashless service argument must not open as a document. */
enum StartupPathPolicy {
    static func path(arguments: [String],
                     fileExists: (String) -> Bool = {
                         MacFileStat.capture($0).state != .missing
                     }) -> String? {
        if let index = arguments.firstIndex(of: "--open-path") {
            guard index + 1 < arguments.count else { return nil }
            return arguments[index + 1]
        }
        guard arguments.count > 1, !arguments[1].hasPrefix("-") else {
            return nil
        }
        let candidate = arguments[1]
        return fileExists(candidate) ? candidate : nil
    }
}
