import Bred4Core
import AppKit

/* Settings page (M9.5c): the master switches, the view display toggles
 * plus the syntax and diagnostics policy for one file type. Every change
 * is written through SettingsStore immediately and the controller
 * reapplies it to the open session. */
final class SettingsWindowController: NSWindowController, NSTextFieldDelegate {
    private let settings: SettingsStore
    var onChange: (() -> Void)?
    /* Fired after the font size field is committed (Enter): the store has
     * already clamped and persisted the value. */
    var onFontSizeChange: ((Int32) -> Void)?

    private let syntaxBox = NSButton(
        checkboxWithTitle: "Syntax highlighting", target: nil, action: nil)
    private let diagBox = NSButton(
        checkboxWithTitle: "Structural diagnostics", target: nil, action: nil)
    private let tipsBox = NSButton(
        checkboxWithTitle: "Error tooltips", target: nil, action: nil)
    private let lineNumbersBox = NSButton(
        checkboxWithTitle: "Line Numbers", target: nil, action: nil)
    private let wrapBox = NSButton(
        checkboxWithTitle: "Word Wrap", target: nil, action: nil)
    private let invisiblesBox = NSButton(
        checkboxWithTitle: "Show Invisibles", target: nil, action: nil)
    private let extField = NSTextField(string: "")
    private let fontField = NSTextField(string: "")
    private let marginXField = NSTextField(string: "")
    private let marginYField = NSTextField(string: "")
    private let syntaxPopup = NSPopUpButton(frame: .zero, pullsDown: false)
    private let diagPopup = NSPopUpButton(frame: .zero, pullsDown: false)
    private var ext = "txt"

    init(settings: SettingsStore) {
        self.settings = settings
        let window = NSWindow(
            contentRect: NSRect(x: 0, y: 0, width: 520, height: 460),
            styleMask: [.titled, .closable], backing: .buffered, defer: false)
        window.title = "Settings"
        window.isReleasedWhenClosed = false
        super.init(window: window)
        build()
    }

    required init?(coder: NSCoder) { fatalError("not supported") }

    func show(forPath path: String?) {
        ext = SettingsStore.extensionKey(forPath: path)
        let values = settings.values
        syntaxBox.state = values.syntaxEnabled ? .on : .off
        diagBox.state = values.diagnosticsEnabled ? .on : .off
        tipsBox.state = values.diagTips ? .on : .off
        syncViewToggles()
        fontField.stringValue = String(values.fontPt)
        marginXField.stringValue = String(values.printMarginXmm)
        marginYField.stringValue = String(values.printMarginYmm)
        loadOverrides()
        window?.makeKeyAndOrderFront(nil)
    }

    /* View-menu toggles change the same store fields while this window
     * may stay open; keep the checkboxes in step. */
    func syncViewToggles() {
        let values = settings.values
        lineNumbersBox.state = values.lineNumbers ? .on : .off
        wrapBox.state = values.wrap ? .on : .off
        invisiblesBox.state = values.invisibles ? .on : .off
    }

    private func loadOverrides() {
        extField.stringValue = ext
        if let value = settings.syntaxValue(forExtension: ext) {
            syntaxPopup.selectItem(withTag: Int(value))
        } else {
            syntaxPopup.selectItem(withTag: -1)
        }
        diagPopup.selectItem(withTag: Int(settings.diagValue(forExtension: ext)))
    }

    private func build() {
        guard let window = window, let content = window.contentView else {
            return
        }
        syntaxPopup.addItem(withTitle: "Auto")
        syntaxPopup.lastItem?.tag = -1
        syntaxPopup.addItem(withTitle: "Off")
        syntaxPopup.lastItem?.tag = 0
        for raw in 1..<Int(BRD_LANG_COUNT.rawValue) {
            let lang = BrdLang(UInt32(raw))
            syntaxPopup.addItem(
                withTitle: String(cString: brd_lang_display_name(lang)))
            syntaxPopup.lastItem?.tag = raw
        }
        diagPopup.addItem(withTitle: "Default")
        diagPopup.lastItem?.tag = 0
        diagPopup.addItem(withTitle: "On")
        diagPopup.lastItem?.tag = 1
        diagPopup.addItem(withTitle: "Off")
        diagPopup.lastItem?.tag = 2

        syntaxBox.target = self
        syntaxBox.action = #selector(masterChanged)
        diagBox.target = self
        diagBox.action = #selector(masterChanged)
        tipsBox.target = self
        tipsBox.action = #selector(masterChanged)
        for box in [lineNumbersBox, wrapBox, invisiblesBox] {
            box.target = self
            box.action = #selector(displayChanged)
        }
        fontField.target = self
        fontField.action = #selector(fontChanged)
        fontField.widthAnchor.constraint(equalToConstant: 48).isActive = true

        for field in [marginXField, marginYField] {
            field.delegate = self
            field.target = self
            field.action = #selector(marginChanged)
            field.alignment = .right
            field.widthAnchor.constraint(equalToConstant: 40).isActive = true
        }

        let marginRow = NSStackView(views: [
            NSTextField(labelWithString: "Print margins (mm):"),
            NSTextField(labelWithString: "L/R"), marginXField,
            NSTextField(labelWithString: "T/B"), marginYField,
        ])
        marginRow.orientation = .horizontal
        marginRow.spacing = 6
        marginRow.alignment = .firstBaseline

        let marginHint = NSTextField(labelWithString:
            "Margins count from the printable area; the paper margin is the "
            + "printer's hardware margin plus this value.")
        marginHint.lineBreakMode = .byWordWrapping
        marginHint.maximumNumberOfLines = 0
        marginHint.preferredMaxLayoutWidth = 480

        let apply = NSButton(title: "Apply", target: self,
                             action: #selector(applyOverride))
        let remove = NSButton(title: "Remove", target: self,
                              action: #selector(removeOverride))
        let columns = NSStackView(views: [
            NSTextField(labelWithString: "File type:"), extField,
            NSTextField(labelWithString: "Syntax:"), syntaxPopup,
            NSTextField(labelWithString: "Diagnostics:"), diagPopup,
            apply, remove,
        ])
        columns.orientation = .horizontal
        columns.spacing = 6
        columns.alignment = .firstBaseline
        extField.widthAnchor.constraint(equalToConstant: 64).isActive = true

        let fontRow = NSStackView(views: [
            NSTextField(labelWithString: "Font size:"), fontField,
        ])
        fontRow.orientation = .horizontal
        fontRow.spacing = 6
        fontRow.alignment = .firstBaseline
        let stack = NSStackView(views: [
            NSStackView(views: [syntaxBox]),
            NSStackView(views: [diagBox]),
            NSStackView(views: [tipsBox]),
            NSBox.separator(),
            NSStackView(views: [lineNumbersBox]),
            NSStackView(views: [wrapBox]),
            NSStackView(views: [invisiblesBox]),
            fontRow,
            marginRow,
            marginHint,
            columns,
            NSTextField(labelWithString:
                "The overrides apply to files with the extension above; "
                + "Apply writes them, Remove restores Auto/Default."),
        ])
        stack.orientation = .vertical
        stack.alignment = .leading
        stack.spacing = 10
        stack.translatesAutoresizingMaskIntoConstraints = false
        content.addSubview(stack)
        NSLayoutConstraint.activate([
            stack.leadingAnchor.constraint(equalTo: content.leadingAnchor,
                                           constant: 16),
            stack.trailingAnchor.constraint(equalTo: content.trailingAnchor,
                                            constant: -16),
            stack.topAnchor.constraint(equalTo: content.topAnchor, constant: 16),
        ])
    }

    @objc private func fontChanged() {
        let parsed = fontField.stringValue.trimmingCharacters(in: .whitespaces)
        guard let size = Int(parsed) else {
            fontField.stringValue = String(settings.values.fontPt)
            return
        }
        settings.update { $0.fontPt = Int32(clamping: size) }
        fontField.stringValue = String(settings.values.fontPt)
        onFontSizeChange?(settings.values.fontPt)
    }

    @objc private func marginChanged() {
        let x = PrintMargins.parseMM(marginXField.stringValue,
                                     fallback: settings.values.printMarginXmm)
        let y = PrintMargins.parseMM(marginYField.stringValue,
                                     fallback: settings.values.printMarginYmm)
        settings.update {
            $0.printMarginXmm = x
            $0.printMarginYmm = y
        }
        marginXField.stringValue = String(settings.values.printMarginXmm)
        marginYField.stringValue = String(settings.values.printMarginYmm)
    }

    func controlTextDidEndEditing(_ obj: Notification) {
        guard let field = obj.object as? NSTextField,
              field === marginXField || field === marginYField else { return }
        marginChanged()
    }

    @objc private func masterChanged() {
        settings.update {
            $0.syntaxEnabled = syntaxBox.state == .on
            $0.diagnosticsEnabled = diagBox.state == .on
            $0.diagTips = tipsBox.state == .on
        }
        onChange?()
    }

    @objc private func displayChanged() {
        settings.update {
            $0.lineNumbers = lineNumbersBox.state == .on
            $0.wrap = wrapBox.state == .on
            $0.invisibles = invisiblesBox.state == .on
        }
        onChange?()
    }

    private func enteredExtension() -> String? {
        var name = extField.stringValue.trimmingCharacters(in: .whitespaces)
            .lowercased()
        if name.hasPrefix(".") { name.removeFirst() }
        return name.isEmpty ? nil : name
    }

    @objc private func applyOverride() {
        guard let name = enteredExtension() else { return }
        ext = name
        let syntax = syntaxPopup.selectedTag()
        settings.setSyntax(syntax < 0 ? nil : Int32(syntax),
                           forExtension: ext)
        settings.setDiag(Int32(diagPopup.selectedTag()), forExtension: ext)
        loadOverrides()
        onChange?()
    }

    @objc private func removeOverride() {
        guard let name = enteredExtension() else { return }
        ext = name
        settings.setSyntax(nil, forExtension: ext)
        settings.setDiag(0, forExtension: ext)
        loadOverrides()
        onChange?()
    }
}

private extension NSBox {
    static func separator() -> NSBox {
        let box = NSBox()
        box.boxType = .separator
        return box
    }
}
