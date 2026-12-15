import AppKit

/* Window-modal sheet for a drop of four or more items. All decision state
 * lives in DropSelectionModel; this controller renders it, forwards the
 * key actions and reports the checked file URLs. Folders are listed grey
 * and never open. */
final class DropListSheet: NSObject, NSTableViewDataSource, NSTableViewDelegate {
    private struct Item {
        let url: URL
        let isFolder: Bool
    }

    private let items: [Item]
    private let fileCount: Int
    private var model: DropSelectionModel
    private let panel = DropSheetPanel(
        contentRect: NSRect(x: 0, y: 0, width: 640, height: 420),
        styleMask: [.titled], backing: .buffered, defer: false)
    private let table = DropSheetTable()
    private let header = NSTextField(labelWithString: "")
    private let warning = NSTextField(labelWithString: "")
    private let openButton = NSButton()
    private let bulkButton = NSButton()
    private var completion: (([URL]) -> Void)?

    init(files: [URL], folders: [URL]) {
        items = files.map { Item(url: $0, isFolder: false) }
            + folders.map { Item(url: $0, isFolder: true) }
        fileCount = files.count
        model = DropSelectionModel(fileCount: files.count)
        super.init()
        build()
        refresh()
    }

    func present(over window: NSWindow,
                 completion: @escaping ([URL]) -> Void) {
        self.completion = completion
        panel.isReleasedWhenClosed = false
        window.beginSheet(panel)
        window.makeFirstResponder(table)
    }

    private func build() {
        panel.title = "Open Files"
        header.stringValue = "Open \(fileCount) files in separate windows?"
        header.font = NSFont.systemFont(ofSize: 13, weight: .semibold)
        warning.textColor = .systemOrange

        let nameColumn = NSTableColumn(identifier: .nameColumn)
        nameColumn.title = "Name"
        nameColumn.width = 280
        let folderColumn = NSTableColumn(identifier: .folderColumn)
        folderColumn.title = "Folder"
        folderColumn.width = 300
        table.addTableColumn(nameColumn)
        table.addTableColumn(folderColumn)
        table.headerView = NSTableHeaderView()
        table.rowHeight = 24
        table.usesAlternatingRowBackgroundColors = true
        table.allowsMultipleSelection = false
        table.dataSource = self
        table.delegate = self
        table.setAccessibilityLabel("Files to open")
        table.onSpace = { [weak self] in self?.toggleSelected() }
        table.onSelectAll = { [weak self] in self?.selectAll() }
        table.onOpen = { [weak self] in self?.openTapped() }
        table.onCancel = { [weak self] in self?.cancelTapped() }

        let scroll = NSScrollView()
        scroll.documentView = table
        scroll.hasVerticalScroller = true
        scroll.borderType = .bezelBorder
        scroll.translatesAutoresizingMaskIntoConstraints = false
        scroll.heightAnchor.constraint(equalToConstant: 280).isActive = true

        bulkButton.bezelStyle = .rounded
        bulkButton.target = self
        bulkButton.action = #selector(bulkTapped)
        let cancel = NSButton(title: "Cancel", target: self,
                              action: #selector(cancelTapped))
        cancel.bezelStyle = .rounded
        cancel.keyEquivalent = "\u{1b}"
        openButton.bezelStyle = .rounded
        openButton.keyEquivalent = "\r"
        openButton.target = self
        openButton.action = #selector(openTapped)

        let spacer = NSView()
        spacer.setContentHuggingPriority(.defaultLow, for: .horizontal)
        let buttons = NSStackView(views: [bulkButton, spacer, cancel, openButton])
        buttons.orientation = .horizontal
        buttons.spacing = 8

        let stack = NSStackView(views: [header, warning, scroll, buttons])
        stack.orientation = .vertical
        stack.alignment = .leading
        stack.spacing = 12
        stack.translatesAutoresizingMaskIntoConstraints = false
        guard let content = panel.contentView else { return }
        content.addSubview(stack)
        NSLayoutConstraint.activate([
            stack.topAnchor.constraint(equalTo: content.topAnchor, constant: 16),
            stack.leadingAnchor.constraint(equalTo: content.leadingAnchor,
                                           constant: 16),
            stack.trailingAnchor.constraint(equalTo: content.trailingAnchor,
                                            constant: -16),
            stack.bottomAnchor.constraint(equalTo: content.bottomAnchor,
                                          constant: -16),
            scroll.widthAnchor.constraint(equalTo: stack.widthAnchor),
            buttons.widthAnchor.constraint(equalTo: stack.widthAnchor),
        ])
        panel.onCancel = { [weak self] in self?.cancelTapped() }
    }

    private func refresh() {
        openButton.title = "Open (\(model.openCount))"
        openButton.isEnabled = model.canOpen
        bulkButton.title = model.selectAllTitle
        warning.stringValue = model.warning
            ? "Opening \(model.openCount) files may be slow." : ""
        warning.isHidden = !model.warning
        let row = table.selectedRow
        table.reloadData()
        if row >= 0 && row < table.numberOfRows {
            table.selectRowIndexes(IndexSet(integer: row),
                                   byExtendingSelection: false)
        }
    }

    private func toggleSelected() {
        let row = table.selectedRow
        guard row >= 0 && row < fileCount else { return }
        model.toggle(row)
        refresh()
    }

    private func selectAll() {
        if model.allChecked { model.clearAll() } else { model.selectAll() }
        refresh()
    }

    @objc private func toggleRow(_ sender: NSButton) {
        guard sender.tag >= 0 && sender.tag < fileCount else { return }
        model.toggle(sender.tag)
        refresh()
    }

    @objc private func bulkTapped() {
        selectAll()
    }

    @objc private func openTapped() {
        guard model.canOpen else {
            NSSound.beep()
            return
        }
        finish(model.paths.map { items[$0].url })
    }

    @objc private func cancelTapped() {
        finish([])
    }

    private func finish(_ picked: [URL]) {
        guard let window = panel.sheetParent else { return }
        window.endSheet(panel)
        let callback = completion
        completion = nil
        callback?(picked)
    }

    func numberOfRows(in tableView: NSTableView) -> Int {
        items.count
    }

    func tableView(_ tableView: NSTableView,
                   viewFor tableColumn: NSTableColumn?, row: Int) -> NSView? {
        guard let id = tableColumn?.identifier, row < items.count else {
            return nil
        }
        let item = items[row]
        let cell = NSTableCellView()
        if id == .nameColumn {
            let name = item.url.lastPathComponent
            if item.isFolder {
                let label = NSTextField(labelWithString: name + " (folder)")
                label.textColor = .secondaryLabelColor
                label.lineBreakMode = .byTruncatingMiddle
                pin(label, in: cell)
            } else {
                let box = NSButton(checkboxWithTitle: name, target: self,
                                   action: #selector(toggleRow(_:)))
                box.tag = row
                box.state = model.checked[row] ? .on : .off
                box.setAccessibilityLabel("\(name), \(item.url.path)")
                pin(box, in: cell)
            }
        } else {
            let label = NSTextField(
                labelWithString: item.url.deletingLastPathComponent().path)
            label.textColor = .secondaryLabelColor
            label.lineBreakMode = .byTruncatingMiddle
            pin(label, in: cell)
        }
        return cell
    }

    private func pin(_ view: NSView, in cell: NSView) {
        view.translatesAutoresizingMaskIntoConstraints = false
        cell.addSubview(view)
        NSLayoutConstraint.activate([
            view.leadingAnchor.constraint(equalTo: cell.leadingAnchor,
                                          constant: 4),
            view.trailingAnchor.constraint(lessThanOrEqualTo: cell.trailingAnchor,
                                           constant: -4),
            view.centerYAnchor.constraint(equalTo: cell.centerYAnchor),
        ])
    }
}

private extension NSUserInterfaceItemIdentifier {
    static let nameColumn = NSUserInterfaceItemIdentifier("name")
    static let folderColumn = NSUserInterfaceItemIdentifier("folder")
}

/* Sheet-local table: Space toggles, Cmd+A bulk-selects, Return opens,
 * Escape cancels; the panel repeats Escape for a focused control. */
final class DropSheetTable: NSTableView {
    var onSpace: (() -> Void)?
    var onSelectAll: (() -> Void)?
    var onOpen: (() -> Void)?
    var onCancel: (() -> Void)?

    override func keyDown(with event: NSEvent) {
        if event.modifierFlags.contains(.command),
           event.charactersIgnoringModifiers?.lowercased() == "a" {
            onSelectAll?()
            return
        }
        if event.charactersIgnoringModifiers == " " {
            onSpace?()
            return
        }
        switch event.keyCode {
        case 36, 76:
            onOpen?()
        case 53:
            onCancel?()
        default:
            super.keyDown(with: event)
        }
    }

    override func cancelOperation(_ sender: Any?) {
        onCancel?()
    }
}

final class DropSheetPanel: NSPanel {
    var onCancel: (() -> Void)?

    override func cancelOperation(_ sender: Any?) {
        onCancel?()
    }
}
