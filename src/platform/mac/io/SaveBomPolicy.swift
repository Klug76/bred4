import Bred4Core

/* Save-panel BOM checkbox state: the box is disabled for encodings that
 * force or forbid a BOM, so the user's UTF-8 choice has to survive those
 * trips instead of being overwritten by the forced state. */
struct SaveBomPolicy {
    private(set) var preferred: Bool

    init(preferred: Bool) {
        self.preferred = preferred
    }

    mutating func userToggled(_ on: Bool, enabled: Bool) {
        guard enabled else { return }
        preferred = on
    }

    func apply(_ encoding: BrdEncoding) -> (on: Bool, enabled: Bool) {
        switch encoding {
        case BRD_ENC_UTF16_LE, BRD_ENC_UTF16_BE:
            return (true, false)
        case BRD_ENC_UTF8:
            return (preferred, true)
        default:
            return (false, false)
        }
    }

    static func hasBOM(_ encoding: BrdEncoding) -> Bool {
        encoding == BRD_ENC_UTF8 || encoding == BRD_ENC_UTF16_LE
            || encoding == BRD_ENC_UTF16_BE
    }
}
