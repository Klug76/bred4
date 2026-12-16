import AppKit
import Bred4Core

/* The print panel accessory stacks its controls in two rows: the toggles
 * and then the margins, each row on one text baseline. A plain label
 * draws its text from its cell's top while a bezeled field draws it
 * lower, so hand-placed frames put the margin captions above the field
 * text. No NSApplication, no window. */
@main
struct TestPrintAccessoryMac {
    static func main() {
        testRowsShareBaselines()
        testRowsFitTheView()
        MacTest.finish()
    }

    private static func makeAccessory() -> (NSView, [NSStackView]) {
        let controller = PrintAccessoryController(
            style: BrdPrintStyle(syntax_colors: true, page_numbers: true),
            margins: .standard)
        let host = controller.view
        host.layoutSubtreeIfNeeded()
        let rows = host.subviews.compactMap { $0 as? NSStackView }
            .sorted { $0.frame.minY > $1.frame.minY }
        guard rows.count == 2 else {
            MacTest.expect(false, "accessory view holds two stack rows")
            MacTest.finish()
        }
        return (host, rows)
    }

    /* Resolves a control's first baseline through a zero-height probe:
     * the constraint anchors are the same ones the rows align with. */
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

    private static func testRowsShareBaselines() {
        let (host, rows) = makeAccessory()
        MacTest.expectEq(rows[0].arrangedSubviews.count, 2,
                         "toggle row control count")
        MacTest.expectEq(rows[1].arrangedSubviews.count, 5,
                         "margin row control count")
        for row in rows {
            MacTest.expectEq(row.alignment, .firstBaseline,
                             "row uses baseline alignment")
            let controls = row.arrangedSubviews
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
    }

    private static func testRowsFitTheView() {
        let (host, rows) = makeAccessory()
        let toggles = rows[0]
        let margins = rows[1]
        print("accessory layout: view=\(host.bounds.size) "
              + "toggles=\(toggles.frame) margins=\(margins.frame)")
        MacTest.expect(toggles.frame.maxY <= host.bounds.maxY + 0.01,
                       "toggle row starts below the view top")
        MacTest.expect(toggles.frame.minY >= margins.frame.maxY,
                       "rows do not overlap")
        MacTest.expect(margins.frame.minY >= -0.01,
                       "margin row stays inside the view")
        for row in rows {
            MacTest.expect(row.frame.maxX <= host.bounds.maxX + 0.01,
                           "row fits the view width")
        }
        /* The initial print sheet clips about 29 pt above the view's
         * bottom; the slack in loadView keeps both rows above that fold. */
        MacTest.expect(host.bounds.height >= 78,
                       "view leaves room for the initial sheet fold")
    }
}
