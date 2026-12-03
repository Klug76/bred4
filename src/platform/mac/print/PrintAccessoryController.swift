import AppKit
import Bred4Core

/* Print panel accessory: the two content toggles shared with win. KVO
 * key paths make the built-in preview redraw on change; onChange persists
 * the style immediately, matching win print_style_persist. */
final class PrintAccessoryController: NSViewController, NSPrintPanelAccessorizing {
    @objc dynamic var monochrome: Bool
    @objc dynamic var pageNumbers: Bool
    var onChange: ((BrdPrintStyle) -> Void)?

    init(style: BrdPrintStyle) {
        monochrome = style.monochrome
        pageNumbers = style.page_numbers
        super.init(nibName: nil, bundle: nil)
    }

    required init?(coder: NSCoder) {
        fatalError("PrintAccessoryController is created programmatically")
    }

    override func loadView() {
        let root = NSView(frame: NSRect(x: 0, y: 0, width: 300, height: 52))
        let mono = NSButton(checkboxWithTitle: "Black & white text",
                            target: self, action: #selector(monoToggled(_:)))
        mono.frame = NSRect(x: 0, y: 28, width: 300, height: 20)
        mono.state = monochrome ? .on : .off
        let numbers = NSButton(checkboxWithTitle: "Page numbers",
                               target: self, action: #selector(numbersToggled(_:)))
        numbers.frame = NSRect(x: 0, y: 4, width: 300, height: 20)
        numbers.state = pageNumbers ? .on : .off
        root.addSubview(mono)
        root.addSubview(numbers)
        view = root
    }

    func localizedSummaryItems() -> [[NSPrintPanel.AccessorySummaryKey: String]] {
        [[.itemName: "Black & white text",
          .itemDescription: monochrome ? "On" : "Off"],
         [.itemName: "Page numbers",
          .itemDescription: pageNumbers ? "On" : "Off"]]
    }

    func keyPathsForValuesAffectingPreview() -> Set<String> {
        ["monochrome", "pageNumbers"]
    }

    @objc private func monoToggled(_ sender: NSButton) {
        monochrome = sender.state == .on
        notifyChange()
    }

    @objc private func numbersToggled(_ sender: NSButton) {
        pageNumbers = sender.state == .on
        notifyChange()
    }

    private func notifyChange() {
        onChange?(BrdPrintStyle(monochrome: monochrome,
                                page_numbers: pageNumbers))
    }
}
