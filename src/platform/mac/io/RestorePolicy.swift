import Bred4Core
import Foundation

/* What the open path offers when a recovery candidate exists. Pure: the
 * caller stats the requested path (an explicit user action, fs policy
 * class 2) and owns the dialogs. A no-arg launch has no requested path, so
 * the stored baseline is never compared with the filesystem. */
enum MacRestoreChoice: Equatable {
    case none
    case offerRestore
    case offerBufferSwap
}

enum MacRestorePolicy {
    static func decide(hasCandidate: Bool, requested: Bool,
                       diskMatches: Bool) -> MacRestoreChoice {
        guard hasCandidate else { return .none }
        if !requested { return .offerRestore }
        return diskMatches ? .offerRestore : .offerBufferSwap
    }
}

/* Why a recovery snapshot is being written: the debounce must stay cheap,
 * losing focus may snapshot more, and a session end must not drop work. */
enum MacRecoveryTrigger {
    case periodic
    case background
    case sessionEnd
}

enum MacRecoveryPolicy {
    static let periodicLimit: UInt64 = 16 * 1024 * 1024
    static let backgroundLimit: UInt64 = 64 * 1024 * 1024

    static func shouldSnapshot(bytes: UInt64,
                               trigger: MacRecoveryTrigger) -> Bool {
        switch trigger {
        case .periodic: return bytes <= periodicLimit
        case .background: return bytes <= backgroundLimit
        case .sessionEnd: return true
        }
    }
}

/* A Recent entry is forgotten only when the path is gone; a temporary
 * network or access failure must keep a live path in the list. */
enum MacRecentPolicy {
    static func forgets(_ kind: BrdFileErrorKind) -> Bool {
        FileErrors.isGone(kind)
    }
}
