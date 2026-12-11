import AppKit
import CoreServices
import Darwin

/* Why the process is terminating. A quit Apple Event may carry
 * kAEQuitReason (logout/shutdown/restart), but macOS can omit it and some
 * quits have no attribute at all (Cmd+Q, Dock Quit). The workspace
 * power-off notification is the second session-ending signal. BRED4_QUIT_REASON
 * (a four-char code) is the test seam for a live session-end check without
 * logging out. */
enum MacQuitPolicy {
    static let reasonEnv = "BRED4_QUIT_REASON"

    static func code(_ text: String) -> UInt32? {
        let bytes = Array(text.utf8)
        guard bytes.count == 4 else { return nil }
        return bytes.reduce(0) { ($0 << 8) | UInt32($1) }
    }

    static func currentReason() -> UInt32? {
        if let raw = env(reasonEnv), let code = code(raw) {
            return code
        }
        guard let event = NSAppleEventManager.shared().currentAppleEvent,
              let why = event.attributeDescriptor(forKeyword: kAEQuitReason),
              why.descriptorType == Self.enumerationType else { return nil }
        return why.enumCodeValue
    }

    /* kAEQuitAll stays a regular quit: it may be a user-initiated Quit All
     * and is confirmed by logging a real logout. */
    static func isSessionEnding(_ reason: UInt32?) -> Bool {
        guard let reason = reason else { return false }
        return reason == UInt32(kAEReallyLogOut)
            || reason == UInt32(kAEShutDown)
            || reason == UInt32(kAERestart)
    }

    /* A power-off notification means the session is ending even when the
     * quit event carries no kAEQuitReason. */
    static func sessionEnding(_ reason: UInt32?, powerOffPending: Bool) -> Bool {
        powerOffPending || isSessionEnding(reason)
    }

    static func name(_ reason: UInt32?) -> String {
        guard let reason = reason else { return "none" }
        switch reason {
        case UInt32(kAEReallyLogOut): return "logout"
        case UInt32(kAEShutDown): return "shutdown"
        case UInt32(kAERestart): return "restart"
        case UInt32(kAEQuitAll): return "quit-all"
        default:
            let bytes = [UInt8((reason >> 24) & 0xFF),
                         UInt8((reason >> 16) & 0xFF),
                         UInt8((reason >> 8) & 0xFF),
                         UInt8(reason & 0xFF)]
            if bytes.allSatisfy({ $0 >= 0x20 && $0 < 0x7F }) {
                return String(decoding: bytes, as: UTF8.self)
            }
            return String(format: "0x%08x", reason)
        }
    }

    /* 'enum' from AEDataModel.h; imported through CoreServices but spelled
     * out so the descriptor type check does not depend on the import. */
    private static let enumerationType: DescType = 0x656e_756d

    private static func env(_ name: String) -> String? {
        guard let raw = getenv(name) else { return nil }
        return String(cString: raw)
    }
}
