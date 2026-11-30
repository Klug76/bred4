import AppKit

/* Status-bar model: the same projections as win_statusbar.c plus the
 * unresolved disk divergence, filled by EditView after every caret/
 * selection edit. */
struct StatusInfo {
    var position = ""
    var character = ""
    var encoding = ""
    var eol = ""
    var diagnostics = ""
    var pending = ""
}

/* Six-part status line. Parts use the Windows width fractions; text is
 * truncated inside its part. The pending part is drawn in the warning
 * color. Accessibility exposes the composed line so the status is
 * readable without pixels. */
final class StatusBarView: NSView {
    static let barHeight: CGFloat = 22

    private var info = StatusInfo()

    override var isFlipped: Bool { true }

    override init(frame frameRect: NSRect) {
        super.init(frame: frameRect)
        setAccessibilityElement(true)
        setAccessibilityRole(.staticText)
        setAccessibilityLabel("Status")
        setAccessibilityValue("")
    }

    required init?(coder: NSCoder) { fatalError("not supported") }

    func update(_ info: StatusInfo) {
        self.info = info
        setAccessibilityValue(composed)
        needsDisplay = true
    }

    private var composed: String {
        let parts = [info.position, info.character, info.encoding, info.eol,
                     info.diagnostics, info.pending]
        return parts.filter { !$0.isEmpty }.joined(separator: "   ")
    }

    override func draw(_ dirtyRect: NSRect) {
        NSColor.controlBackgroundColor.setFill()
        bounds.fill()
        NSColor.separatorColor.setFill()
        NSRect(x: 0, y: 0, width: bounds.width, height: 1).fill()

        let parts = [info.position, info.character, info.encoding, info.eol,
                     info.diagnostics, info.pending]
        let fractions: [CGFloat] = [0.18, 0.24, 0.20, 0.11, 0.13, 0.14]
        let font = NSFont.monospacedDigitSystemFont(ofSize: 11, weight: .regular)
        let style = NSMutableParagraphStyle()
        style.lineBreakMode = .byTruncatingTail
        let attrs: [NSAttributedString.Key: Any] = [
            .font: font,
            .foregroundColor: NSColor.secondaryLabelColor,
            .paragraphStyle: style,
        ]
        let textHeight: CGFloat = 14
        let textY = (bounds.height - textHeight) / 2
        var x: CGFloat = 0
        for (index, part) in parts.enumerated() {
            let width = bounds.width * fractions[index]
            if index > 0 {
                NSColor.separatorColor.setFill()
                NSRect(x: x - 1, y: 3, width: 1, height: bounds.height - 6).fill()
            }
            let textRect = NSRect(x: x + 6, y: textY,
                                  width: max(0, width - 12), height: textHeight)
            var partAttrs = attrs
            if index == parts.count - 1 && !info.pending.isEmpty {
                partAttrs[.foregroundColor] = NSColor.systemOrange
            }
            (part as NSString).draw(in: textRect, withAttributes: partAttrs)
            x += width
        }
    }
}
