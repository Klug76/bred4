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
        let syntax = NSButton(checkboxWithTitle: "Syntax colors",
                             target: self, action: #selector(syntaxToggled(_:)))
        syntax.state = syntaxColors ? .on : .off
        let numbers = NSButton(checkboxWithTitle: "Page numbers",
                               target: self, action: #selector(numbersToggled(_:)))
        numbers.state = pageNumbers ? .on : .off

        for field in [marginXField, marginYField] {
            field.delegate = self
            field.target = self
            field.action = #selector(marginFieldAction(_:))
            field.alignment = .right
            field.widthAnchor.constraint(equalToConstant: 34).isActive = true
        }
        marginXField.stringValue = String(marginXMM)
        marginYField.stringValue = String(marginYMM)

        let caption = NSTextField(labelWithString: "Margins (mm):")
        let xLabel = NSTextField(labelWithString: "L/R")
        let yLabel = NSTextField(labelWithString: "T/B")

        /* A label draws its text from its cell's top, a bezeled field
         * draws it lower: hand-placed frames leave the captions above
         * the field text, first-baseline alignment cannot. Two rows keep
         * the margins from reading as a continuation of the toggles. */
        let toggles = NSStackView(views: [syntax, numbers])
        toggles.orientation = .horizontal
        toggles.alignment = .firstBaseline
        toggles.spacing = 6
        let margins = NSStackView(views: [caption, xLabel, marginXField,
                                          yLabel, marginYField])
        margins.orientation = .horizontal
        margins.alignment = .firstBaseline
        margins.spacing = 6
        toggles.translatesAutoresizingMaskIntoConstraints = false
        margins.translatesAutoresizingMaskIntoConstraints = false

        /* The panel sizes its sheet from this view's frame, but the
         * accessory section clips about 29 pt above the view's bottom on
         * the first layout: the slack keeps both rows above that fold
         * instead of letting Margins open hidden. */
        let inset: CGFloat = 2
        let gap: CGFloat = 6
        let foldSlack: CGFloat = 36
        let height = inset * 2 + toggles.fittingSize.height
            + gap + margins.fittingSize.height + foldSlack
        let root = NSView(frame: NSRect(x: 0, y: 0, width: 460, height: height))
        root.addSubview(toggles)
        root.addSubview(margins)
        NSLayoutConstraint.activate([
            toggles.leadingAnchor.constraint(equalTo: root.leadingAnchor),
            toggles.topAnchor.constraint(equalTo: root.topAnchor,
                                         constant: inset),
            margins.leadingAnchor.constraint(equalTo: root.leadingAnchor),
            margins.topAnchor.constraint(equalTo: toggles.bottomAnchor,
                                         constant: gap),
        ])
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
