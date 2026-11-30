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
