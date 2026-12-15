import AppKit
import Bred4Core

/* Print panel accessory: the two content toggles and the user margins.
 * KVO key paths make the built-in preview redraw on commit; margin text
 * changes reach the job immediately (so a direct Print click is correct)
 * but redraw only on Enter or focus loss. The panel clips the bottom of
 * the accessory area, so every control stays in the first row. */
final class PrintAccessoryController: NSViewController, NSPrintPanelAccessorizing,
                                      NSTextFieldDelegate {
    @objc dynamic var syntaxColors: Bool
    @objc dynamic var pageNumbers: Bool
    @objc dynamic var marginXMM: Int
    @objc dynamic var marginYMM: Int
    var onChange: ((BrdPrintStyle, PrintMargins, Bool) -> Void)?

    private let marginXField = NSTextField(string: "")
    private let marginYField = NSTextField(string: "")
    private var pendingX: Int
    private var pendingY: Int

    init(style: BrdPrintStyle, margins: PrintMargins) {
        syntaxColors = style.syntax_colors
        pageNumbers = style.page_numbers
        marginXMM = Int(margins.xMM)
        marginYMM = Int(margins.yMM)
        pendingX = Int(margins.xMM)
        pendingY = Int(margins.yMM)
        super.init(nibName: nil, bundle: nil)
    }

    required init?(coder: NSCoder) {
        fatalError("PrintAccessoryController is created programmatically")
    }

    override func loadView() {
        let root = NSView(frame: NSRect(x: 0, y: 0, width: 460, height: 48))
        let syntax = NSButton(checkboxWithTitle: "Syntax colors",
                             target: self, action: #selector(syntaxToggled(_:)))
        syntax.frame = NSRect(x: 0, y: 24, width: 124, height: 20)
        syntax.state = syntaxColors ? .on : .off
        let numbers = NSButton(checkboxWithTitle: "Page numbers",
                               target: self, action: #selector(numbersToggled(_:)))
        numbers.frame = NSRect(x: 128, y: 24, width: 116, height: 20)
        numbers.state = pageNumbers ? .on : .off

        for field in [marginXField, marginYField] {
            field.delegate = self
            field.target = self
            field.action = #selector(marginFieldAction(_:))
            field.alignment = .right
        }
        marginXField.stringValue = String(marginXMM)
        marginYField.stringValue = String(marginYMM)

        let caption = NSTextField(labelWithString: "Margins (mm):")
        caption.frame = NSRect(x: 248, y: 25, width: 84, height: 20)
        let xLabel = NSTextField(labelWithString: "L/R")
        xLabel.frame = NSRect(x: 334, y: 25, width: 22, height: 20)
        marginXField.frame = NSRect(x: 358, y: 22, width: 34, height: 22)
        let yLabel = NSTextField(labelWithString: "T/B")
        yLabel.frame = NSRect(x: 396, y: 25, width: 22, height: 20)
        marginYField.frame = NSRect(x: 420, y: 22, width: 34, height: 22)

        root.addSubview(syntax)
        root.addSubview(numbers)
        root.addSubview(caption)
        root.addSubview(xLabel)
        root.addSubview(marginXField)
        root.addSubview(yLabel)
        root.addSubview(marginYField)
        view = root
    }

    func localizedSummaryItems() -> [[NSPrintPanel.AccessorySummaryKey: String]] {
        [[.itemName: "Print syntax colors",
          .itemDescription: syntaxColors ? "On" : "Off"],
         [.itemName: "Page numbers",
          .itemDescription: pageNumbers ? "On" : "Off"],
         [.itemName: "Margins",
          .itemDescription: "\(marginXMM) / \(marginYMM) mm"]]
    }

    func keyPathsForValuesAffectingPreview() -> Set<String> {
        ["syntaxColors", "pageNumbers", "marginXMM", "marginYMM"]
    }

    func controlTextDidChange(_ obj: Notification) {
        guard let field = obj.object as? NSTextField else { return }
        if field === marginXField {
            pendingX = Int(PrintMargins.parseMM(field.stringValue,
                                                fallback: Int32(pendingX)))
        } else if field === marginYField {
            pendingY = Int(PrintMargins.parseMM(field.stringValue,
                                                fallback: Int32(pendingY)))
        } else {
            return
        }
        notifyChange(redraw: false)
    }

    func controlTextDidEndEditing(_ obj: Notification) {
        guard let field = obj.object as? NSTextField,
              field === marginXField || field === marginYField else { return }
        commitMargins()
    }

    func control(_ control: NSControl, textView: NSTextView,
                 doCommandBy commandSelector: Selector) -> Bool {
        guard control === marginXField || control === marginYField else {
            return false
        }
        if commandSelector == #selector(NSResponder.insertNewline(_:))
            || commandSelector
                == #selector(NSResponder.insertNewlineIgnoringFieldEditor(_:)) {
            commitMargins()
            return true
        }
        return false
    }

    @objc private func marginFieldAction(_ sender: NSTextField) {
        commitMargins()
    }

    @objc private func syntaxToggled(_ sender: NSButton) {
        syntaxColors = sender.state == .on
        notifyChange(redraw: true)
    }

    @objc private func numbersToggled(_ sender: NSButton) {
        pageNumbers = sender.state == .on
        notifyChange(redraw: true)
    }

    private func commitMargins() {
        pendingX = Int(PrintMargins.parseMM(marginXField.stringValue,
                                            fallback: Int32(pendingX)))
        pendingY = Int(PrintMargins.parseMM(marginYField.stringValue,
                                            fallback: Int32(pendingY)))
        marginXMM = pendingX
        marginYMM = pendingY
        marginXField.stringValue = String(pendingX)
        marginYField.stringValue = String(pendingY)
        notifyChange(redraw: true)
    }

    private func notifyChange(redraw: Bool) {
        onChange?(BrdPrintStyle(syntax_colors: syntaxColors,
                                page_numbers: pageNumbers),
                  PrintMargins(xMM: Int32(pendingX), yMM: Int32(pendingY)),
                  redraw)
    }
}
