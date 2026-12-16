import AppKit
import Bred4Core

/* The print panel accessory keeps its single row on one baseline: a plain
 * label draws its text from its cell's top while a bezeled field draws it
 * lower, so hand-placed frames leave the margin captions above the field
 * text. No NSApplication, no window. */
@main
struct TestPrintAccessoryMac {
    static func main() {
        testRowSharesOneBaseline()
        testRowStaysInPanelStrip()
        MacTest.finish()
    }

    private static func makeAccessory() -> (NSView, NSStackView) {
        let controller = PrintAccessoryController(
            style: BrdPrintStyle(syntax_colors: true, page_numbers: true),
            margins: .standard)
        let host = controller.view
        host.layoutSubtreeIfNeeded()
        guard let row = host.subviews.compactMap({ $0 as? NSStackView }).first
        else {
            MacTest.expect(false, "accessory view holds a stack row")
            MacTest.finish()
        }
        return (host, row)
    }

    /* Resolves a control's first baseline through a zero-height probe:
     * the constraint anchors are the same ones the row aligns with. */
    private static func baseline(of control: NSView, in host: NSView) -> CGFloat {
        let probe = NSView()
        probe.translatesAutoresizingMaskIntoConstraints = false
        host.addSubview(probe)
        NSLayoutConstraint.activate([
            probe.leadingAnchor.constraint(equalTo: host.leadingAnchor),
            probe.widthAnchor.constraint(equalToConstant: 1),
            probe.heightAnchor.constraint(equalToConstant: 0),
            probe.bottomAnchor.constraint(equalTo: control.firstBaselineAnchor),
        ])
        host.layoutSubtreeIfNeeded()
        let y = probe.frame.minY
        probe.removeFromSuperview()
        return y
    }

    private static func testRowSharesOneBaseline() {
        let (host, row) = makeAccessory()
        MacTest.expectEq(row.alignment, .firstBaseline,
                         "accessory row uses baseline alignment")
        let controls = row.arrangedSubviews
        MacTest.expectEq(controls.count, 7, "accessory row control count")
        let reference = baseline(of: controls[0], in: host)
        for control in controls {
            let y = baseline(of: control, in: host)
            MacTest.expect(abs(y - reference) < 0.01,
                           "\(type(of: control)) sits on the row baseline")
        }
        for label in controls.compactMap({ $0 as? NSTextField })
            where !label.isEditable {
            MacTest.expect(label.frame.width + 0.5
                           >= label.intrinsicContentSize.width,
                           "label \"\(label.stringValue)\" is not truncated")
        }
    }

    private static func testRowStaysInPanelStrip() {
        let (host, row) = makeAccessory()
        MacTest.expect(row.frame.maxX <= host.bounds.maxX + 0.01,
                       "accessory row fits the view width")
        MacTest.expect(row.frame.maxY <= host.bounds.maxY + 0.01,
                       "accessory row starts below the view top")
        /* The panel clips the accessory area from below: the row has to
         * stay in its visible top strip. */
        MacTest.expect(row.frame.minY >= 20,
                       "accessory row stays in the visible strip")
    }
}
