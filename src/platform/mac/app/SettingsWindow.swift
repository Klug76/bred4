import Bred4Core
import AppKit

/* Settings page (M9.5c): the master switches, view display toggles,
 * activation reload policy and per-type syntax/diagnostics/indentation.
 * Every change is written through SettingsStore immediately and the
 * controller reapplies it to the open session. */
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
    private let crosshairBox = NSButton(
        checkboxWithTitle: "Crosshair", target: nil, action: nil)
    private let bracketsBox = NSButton(
        checkboxWithTitle: "Highlight Brackets", target: nil, action: nil)
    private let reloadPopup = NSPopUpButton(frame: .zero, pullsDown: false)
    private let extField = NSTextField(string: "")
    private let fontField = NSTextField(string: "")
    private let marginXField = NSTextField(string: "")
    private let marginYField = NSTextField(string: "")
    private let tabField = NSTextField(string: "")
    private let syntaxPopup = NSPopUpButton(frame: .zero, pullsDown: false)
    private let diagPopup = NSPopUpButton(frame: .zero, pullsDown: false)
    private let indentPopup = NSPopUpButton(frame: .zero, pullsDown: false)
    private let vspaceBox = NSButton(
        checkboxWithTitle: "Virtual space", target: nil, action: nil)
    private var ext = "txt"
    private var sessionPath: String?
    private var sessionLanguage: BrdLang?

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

    func show(forPath path: String?, language: BrdLang?) {
        sessionPath = path
        sessionLanguage = language
        ext = SettingsStore.extensionKey(forPath: path)
        let values = settings.values
        syntaxBox.state = values.syntaxEnabled ? .on : .off
        diagBox.state = values.diagnosticsEnabled ? .on : .off
        tipsBox.state = values.diagTips ? .on : .off
        reloadPopup.selectItem(withTag: Int(values.reloadMode))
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
        crosshairBox.state = values.crosshair ? .on : .off
        bracketsBox.state = values.highlightBrackets ? .on : .off
    }

    func syncIndent(forPath path: String?, language: BrdLang?) {
        sessionPath = path
        sessionLanguage = language
        loadIndentFields()
    }

    /* Save As can change the path/extension/language while Settings is
     * open; keep the controls in step with the new file type. */
    func refreshSession(path: String?, language: BrdLang?) {
        sessionPath = path
        sessionLanguage = language
        guard window?.isVisible == true else { return }
        let newExt = SettingsStore.extensionKey(forPath: path)
        if newExt != ext {
            ext = newExt
            extField.stringValue = ext
            loadOverrides()
        } else {
            loadIndentFields()
            reloadPopup.selectItem(withTag: Int(settings.values.reloadMode))
            syncViewToggles()
        }
    }

    private func effectiveLanguage(for ext: String) -> BrdLang? {
        if let path = sessionPath,
           SettingsStore.extensionKey(forPath: path) == ext {
            return sessionLanguage
        }
        return nil
    }

    private static func indentTag(_ mode: BrdIndentMode) -> Int {
        if mode == BRD_INDENT_SPACES { return 1 }
        if mode == BRD_INDENT_TABS { return 2 }
        return 0
    }

    private static func indentMode(forTag tag: Int) -> BrdIndentMode {
        if tag == 1 { return BRD_INDENT_SPACES }
        if tag == 2 { return BRD_INDENT_TABS }
        return BRD_INDENT_AUTO
    }

    private func loadIndentFields() {
        let indent = settings.indent(forExtension: ext,
                                     language: effectiveLanguage(for: ext))
        tabField.stringValue = String(indent.tab_size)
        indentPopup.selectItem(withTag: Self.indentTag(indent.mode))
        vspaceBox.state = indent.vspace ? .on : .off
    }

    private func loadOverrides() {
        extField.stringValue = ext
        if let value = settings.syntaxValue(forExtension: ext) {
            syntaxPopup.selectItem(withTag: Int(value))
        } else {
            syntaxPopup.selectItem(withTag: -1)
        }
        diagPopup.selectItem(withTag: Int(settings.diagValue(forExtension: ext)))
        loadIndentFields()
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
        reloadPopup.addItem(withTitle: "Reload automatically")
        reloadPopup.lastItem?.tag = Int(MacReloadMode.auto.settingValue)
        reloadPopup.addItem(withTitle: "Ask before reloading")
        reloadPopup.lastItem?.tag = Int(MacReloadMode.ask.settingValue)
        reloadPopup.addItem(withTitle: "Notify only")
        reloadPopup.lastItem?.tag = Int(MacReloadMode.notify.settingValue)
        indentPopup.addItem(withTitle: "Auto")
        indentPopup.lastItem?.tag = 0
        indentPopup.addItem(withTitle: "Spaces")
        indentPopup.lastItem?.tag = 1
        indentPopup.addItem(withTitle: "Tabs")
        indentPopup.lastItem?.tag = 2

        syntaxBox.target = self
        syntaxBox.action = #selector(masterChanged)
        diagBox.target = self
        diagBox.action = #selector(masterChanged)
        tipsBox.target = self
        tipsBox.action = #selector(masterChanged)
        for box in [lineNumbersBox, wrapBox, invisiblesBox,
                    crosshairBox, bracketsBox] {
            box.target = self
            box.action = #selector(displayChanged)
        }
        reloadPopup.target = self
        reloadPopup.action = #selector(reloadChanged)
        extField.delegate = self
        extField.target = self
        extField.action = #selector(extensionCommitted)
        fontField.target = self
        fontField.action = #selector(fontChanged)
        fontField.widthAnchor.constraint(equalToConstant: 48).isActive = true
        tabField.delegate = self
        tabField.alignment = .right
        tabField.widthAnchor.constraint(equalToConstant: 40).isActive = true

        for field in [marginXField, marginYField] {
            field.delegate = self
            field.target = self
            field.action = #selector(marginChanged)
            field.alignment = .right
            field.widthAnchor.constraint(equalToConstant: 40).isActive = true
        }

        let reloadRow = NSStackView(views: [
            NSTextField(labelWithString: "Changed on disk:"), reloadPopup,
        ])
        reloadRow.orientation = .horizontal
        reloadRow.spacing = 6
        reloadRow.alignment = .firstBaseline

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

        let indentRow = NSStackView(views: [
            NSTextField(labelWithString: "Indentation:  tab size"), tabField,
            NSTextField(labelWithString: "indent"), indentPopup,
            vspaceBox,
        ])
        indentRow.orientation = .horizontal
        indentRow.spacing = 6
        indentRow.alignment = .firstBaseline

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
            reloadRow,
            NSBox.separator(),
            NSStackView(views: [lineNumbersBox]),
            NSStackView(views: [wrapBox]),
            NSStackView(views: [invisiblesBox]),
            NSStackView(views: [crosshairBox]),
            NSStackView(views: [bracketsBox]),
            fontRow,
            marginRow,
            marginHint,
            columns,
            indentRow,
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
        let fit = stack.fittingSize
        window.setContentSize(NSSize(width: max(520, fit.width + 32),
                                     height: max(460, fit.height + 32)))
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
        guard let field = obj.object as? NSTextField else { return }
        if field === marginXField || field === marginYField {
            marginChanged()
        } else if field === extField {
            extensionCommitted()
        } else if field === tabField {
            if let tab = SettingsStore.parseTabSize(field.stringValue) {
                field.stringValue = String(tab)
            } else {
                loadIndentFields()
            }
        }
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
            $0.crosshair = crosshairBox.state == .on
            $0.highlightBrackets = bracketsBox.state == .on
        }
        onChange?()
    }

    @objc private func reloadChanged() {
        let mode = MacReloadMode(setting: Int32(reloadPopup.selectedTag()))
        settings.setReloadMode(mode)
        onChange?()
    }

    @objc private func extensionCommitted() {
        guard let name = enteredExtension(), name != ext else { return }
        ext = name
        extField.stringValue = ext
        loadOverrides()
    }

    private func enteredExtension() -> String? {
        var name = extField.stringValue.trimmingCharacters(in: .whitespaces)
            .lowercased()
        if name.hasPrefix(".") { name.removeFirst() }
        guard !name.isEmpty else { return nil }
        for scalar in name.unicodeScalars
            where scalar.value == 0x3D || scalar.value == 0x2F
                || scalar.value == 0x5C || scalar.value < 0x20
                || scalar.value == 0x7F {
            return nil
        }
        return name
    }

    @objc private func applyOverride() {
        guard let name = enteredExtension() else { return }
        if name != ext {
            ext = name
            extField.stringValue = ext
            loadOverrides()
        }
        guard let tab = SettingsStore.parseTabSize(tabField.stringValue) else {
            loadIndentFields()
            return
        }
        let syntaxTag = syntaxPopup.selectedTag()
        let mode = Self.indentMode(forTag: indentPopup.selectedTag())
        settings.setTypeOverrides(
            forExtension: ext, language: effectiveLanguage(for: ext),
            syntax: syntaxTag < 0 ? nil : Int32(syntaxTag),
            diag: Int32(diagPopup.selectedTag()),
            tabSize: tab, mode: mode, vspace: vspaceBox.state == .on)
        tabField.stringValue = String(tab)
        loadOverrides()
        onChange?()
    }

    @objc private func removeOverride() {
        guard let name = enteredExtension() else { return }
        ext = name
        extField.stringValue = ext
        settings.clearTypeOverrides(forExtension: ext)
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
