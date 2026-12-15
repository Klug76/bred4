import Foundation

/* What the window should do after a disk check. Pure: no FS, no UI, no
 * session mutation; the controller logs, prompts and reloads. */
enum MacReloadMode {
    case auto
    case ask
}

enum MacDiskAction: Equatable {
    case none
    case autoReload
    case askClean
    case askDirty
    case missing
    case inaccessible
}

/* Which same-file drop alert the controller shows. `diskMatches` is the
 * literal snapshot comparison against the session baseline. */
enum MacDropSameFileAlert: Equatable {
    case unchangedClean
    case unchangedDirty
    case changedClean
    case changedDirty

    static func action(diskMatches: Bool, dirty: Bool) -> Self {
        if diskMatches { return dirty ? .unchangedDirty : .unchangedClean }
        return dirty ? .changedDirty : .changedClean
    }
}

enum MacDiskPolicy {
    /* `lastNotice` is the snapshot the user was already told about (Keep,
     * Not Now, a missing-file alert, or an unreadable file); the same
     * snapshot never asks twice, a newer one does. */
    static func activation(baseline: MacFileStat,
                           current: MacFileStat,
                           dirty: Bool,
                           mode: MacReloadMode,
                           lastNotice: MacFileStat?) -> MacDiskAction {
        guard baseline.state == .ok else { return .none }
        if let lastNotice = lastNotice, lastNotice == current { return .none }
        if current == baseline { return .none }
        switch current.state {
        case .missing:
            return .missing
        case .inaccessible:
            return .inaccessible
        case .ok:
            switch mode {
            case .ask:
                return dirty ? .askDirty : .askClean
            case .auto:
                return dirty ? .askDirty : .autoReload
            }
        }
    }

    /* A divergence the user was already told about (Keep/Not Now/missing)
     * but never resolved: Save stays available even when the content is
     * clean, so the buffer can be written or reloaded. */
    static func diskPending(baseline: MacFileStat,
                            lastNotice: MacFileStat?) -> Bool {
        baseline.state == .ok && lastNotice != nil && lastNotice != baseline
    }

    static func saveEnabled(dirty: Bool, pending: Bool) -> Bool {
        dirty || pending
    }
}
