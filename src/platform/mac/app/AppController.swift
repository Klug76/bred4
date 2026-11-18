import Bred4Core
import AppKit

/* Window controller and owner of the document session: File menu, file
 * dialogs, dirty prompts and the window title. The edit view only borrows
 * the session. One window = one file (ARCHITECTURE §9). */
final class AppController: NSObject, NSApplicationDelegate, NSWindowDelegate,
                         NSMenuItemValidation {
    private var window: NSWindow?
    private var view: EditView?
    private var session: MacSession?
    private let mru: MruStore? = MruStore()
    private let settings: SettingsStore? = SettingsStore()
    private var recentMenu: NSMenu?
    private var statusBar: StatusBarView?
    /* Set when the user already answered the save prompt, so the second
     * close path (window close during termination) does not ask again. */
    private var closeConfirmed = false

    func applicationDidFinishLaunching(_ notification: Notification) {
        buildMenu()

        let argPath = CommandLine.arguments.count > 1 ? CommandLine.arguments[1] : nil
        var session = argPath.flatMap { MacSession.open(path: $0) }
        let failedPath = argPath != nil && session == nil ? argPath : nil
        if session == nil { session = MacSession.untitled() }
        guard let session = session else { return }
        self.session = session

        let values = settings?.values ?? MacSettings()
        applyAppearance()

        let rect = NSRect(x: 0, y: 0, width: 960, height: 640)
        let view = EditView(frame: rect, session: session,
                            fontSize: CGFloat(values.fontPt),
                            lineNumbers: values.lineNumbers,
                            wordWrap: values.wrap)
        session.state?.setShowInvisibles(values.invisibles)
        session.state?.setCrosshair(values.crosshair)

        let status = StatusBarView(frame: .zero)
        let container = NSView(frame: rect)
        view.translatesAutoresizingMaskIntoConstraints = false
        status.translatesAutoresizingMaskIntoConstraints = false
        container.addSubview(view)
        container.addSubview(status)
        NSLayoutConstraint.activate([
            view.topAnchor.constraint(equalTo: container.topAnchor),
            view.leadingAnchor.constraint(equalTo: container.leadingAnchor),
            view.trailingAnchor.constraint(equalTo: container.trailingAnchor),
            view.bottomAnchor.constraint(equalTo: status.topAnchor),
            status.leadingAnchor.constraint(equalTo: container.leadingAnchor),
            status.trailingAnchor.constraint(equalTo: container.trailingAnchor),
            status.bottomAnchor.constraint(equalTo: container.bottomAnchor),
            status.heightAnchor.constraint(equalToConstant: StatusBarView.barHeight),
        ])
        statusBar = status
        view.onStatusChanged = { [weak status] info in status?.update(info) }

        let win = NSWindow(contentRect: rect,
                           styleMask: [.titled, .closable, .miniaturizable, .resizable],
                           backing: .buffered, defer: false)
        win.contentView = container
        win.isReleasedWhenClosed = false
        win.delegate = self
        win.center()
        win.makeKeyAndOrderFront(nil)
        win.makeFirstResponder(view)
        view.refreshStatus()

        window = win
        self.view = view
        if let path = session.path { mru?.touch(path: path) }
        rebuildRecentMenu()
        updateTitle()
        NSApp.activate(ignoringOtherApps: true)

        if let failedPath = failedPath {
            showError("Could not open “\((failedPath as NSString).lastPathComponent)”.",
                      "The file could not be read.")
        }
    }

    func windowWillClose(_ notification: Notification) {
        closeSession()
    }

    func applicationWillTerminate(_ notification: Notification) {
        closeSession()
    }

    func windowShouldClose(_ sender: NSWindow) -> Bool {
        closeConfirmed || confirmDestructiveAction()
    }

    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        confirmDestructiveAction() ? .terminateNow : .terminateCancel
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool {
        true
    }

    /* MARK: - File actions */

    @objc func newDocument(_ sender: Any?) {
        guard let fresh = MacSession.untitled() else { return }
        guard confirmDestructiveAction() else {
            fresh.close()
            return
        }
        install(fresh)
    }

    /* The file is opened before the dirty prompt: answering "Don't Save"
     * and then cancelling the panel must not leave the current document
     * armed for a silent close. */
    @objc func openDocument(_ sender: Any?) {
        let panel = NSOpenPanel()
        panel.canChooseFiles = true
        panel.canChooseDirectories = false
        panel.allowsMultipleSelection = false
        guard panel.runModal() == .OK, let url = panel.url else { return }
        guard let opened = MacSession.open(path: url.path) else {
            showError("Could not open “\(url.lastPathComponent)”.",
                      "The file could not be read.")
            return
        }
        guard confirmDestructiveAction() else {
            opened.close()
            return
        }
        install(opened)
    }

    @objc func saveDocument(_ sender: Any?) {
        _ = save()
    }

    @objc func saveDocumentAs(_ sender: Any?) {
        _ = saveAs()
    }

    @objc func closeDocument(_ sender: Any?) {
        window?.performClose(nil)
    }

    @objc func openRecent(_ sender: NSMenuItem) {
        guard let path = sender.representedObject as? String else { return }
        guard let opened = MacSession.open(path: path) else {
            mru?.remove(path: path)
            rebuildRecentMenu()
            showError("Could not open “\((path as NSString).lastPathComponent)”.",
                      "The file could not be read.")
            return
        }
        guard confirmDestructiveAction() else {
            opened.close()
            return
        }
        install(opened)
    }

    @objc func clearRecent(_ sender: Any?) {
        mru?.clear()
        rebuildRecentMenu()
    }

    /* MARK: - View actions */

    @objc func toggleLineNumbers(_ sender: Any?) {
        guard let view = view else { return }
        view.setShowLineNumbers(!view.showLineNumbers)
        settings?.update { $0.lineNumbers = view.showLineNumbers }
    }

    @objc func toggleInvisibles(_ sender: Any?) {
        guard let state = session?.state else { return }
        state.setShowInvisibles(!state.showInvisibles)
        view?.needsDisplay = true
        view?.refreshStatus()
        settings?.update { $0.invisibles = state.showInvisibles }
    }

    @objc func toggleCrosshair(_ sender: Any?) {
        guard let state = session?.state else { return }
        state.setCrosshair(!state.showCrosshair)
        view?.needsDisplay = true
        settings?.update { $0.crosshair = state.showCrosshair }
    }

    @objc func toggleWordWrap(_ sender: Any?) {
        guard let view = view else { return }
        view.setWordWrap(!view.wordWrap)
        settings?.update { $0.wrap = view.wordWrap }
    }

    @objc func zoomIn(_ sender: Any?) {
        guard let view = view else { return }
        setZoom(view.fontSize + 1)
    }

    @objc func zoomOut(_ sender: Any?) {
        guard let view = view else { return }
        setZoom(view.fontSize - 1)
    }

    @objc func zoomActualSize(_ sender: Any?) {
        setZoom(13)
    }

    private func setZoom(_ points: CGFloat) {
        guard let view = view else { return }
        _ = view.setFontSize(points)
        settings?.update { $0.fontPt = Int32(view.fontSize) }
    }

    @objc func selectAppearance(_ sender: NSMenuItem) {
        settings?.update { $0.theme = Int32(sender.tag) }
        applyAppearance()
    }

    private func applyAppearance() {
        switch settings?.values.theme ?? 0 {
        case 1: NSApp.appearance = NSAppearance(named: .aqua)
        case 2: NSApp.appearance = NSAppearance(named: .darkAqua)
        default: NSApp.appearance = nil
        }
    }

    private func save() -> Bool {
        guard let session = session else { return false }
        guard let target = session.path else { return saveAs() }
        return write(session, to: target)
    }

    private func saveAs() -> Bool {
        guard let session = session else { return false }
        let panel = NSSavePanel()
        panel.canCreateDirectories = true
        panel.nameFieldStringValue = session.path == nil ? "Untitled.txt" : session.displayName
        guard panel.runModal() == .OK, let url = panel.url else { return false }
        return write(session, to: url.path)
    }

    private func write(_ session: MacSession, to target: String) -> Bool {
        guard let stats = session.save(to: target) else {
            showError("Could not save “\((target as NSString).lastPathComponent)”.",
                      "Check the path and permissions.")
            return false
        }
        updateTitle()
        mru?.touch(path: target)
        rebuildRecentMenu()
        reportSave(stats, session: session)
        return true
    }

    /* The save layer replaces characters the target encoding cannot carry;
     * that is a silent data change, so it gets an explicit warning. */
    private func reportSave(_ stats: BrdSaveStats, session: MacSession) {
        var notes: [String] = []
        let encoding = String(cString: brd_enc_name(session.encoding))
        if stats.unrepr_count > 0 {
            notes.append("\(stats.unrepr_count) character(s) do not exist in "
                         + "\(encoding) and were saved as '?'.")
        }
        if stats.escape_count > 0 {
            notes.append("\(stats.escape_count) undecodable byte(s) from the "
                         + "original encoding were saved as '?' in \(encoding).")
        }
        if stats.odd_tail_shifted {
            notes.append("An undecodable byte inside a UTF-16 unit may change "
                         + "the text when the file is reopened.")
        }
        guard !notes.isEmpty else { return }
        let alert = NSAlert()
        alert.alertStyle = .warning
        alert.messageText = "Saved with replacements."
        alert.informativeText = notes.joined(separator: " ")
        alert.addButton(withTitle: "OK")
        alert.runModal()
    }

    /* MARK: - Session plumbing */

    private func install(_ fresh: MacSession) {
        view?.detachSession()
        session?.close()
        session = fresh
        fresh.state?.setShowInvisibles(settings?.values.invisibles ?? false)
        fresh.state?.setCrosshair(settings?.values.crosshair ?? false)
        fresh.state?.setWrap(view?.wordWrap ?? false)
        view?.attach(session: fresh)
        closeConfirmed = false
        if let path = fresh.path { mru?.touch(path: path) }
        rebuildRecentMenu()
        updateTitle()
        window?.makeFirstResponder(view)
    }

    private func closeSession() {
        view?.detachSession()
        session?.close()
        session = nil
    }

    private func updateTitle() {
        guard let window = window, let session = session else { return }
        if let path = session.path {
            window.representedURL = URL(fileURLWithPath: path)
            window.title = (path as NSString).lastPathComponent
        } else {
            window.representedURL = nil
            window.title = "Untitled"
        }
        window.isDocumentEdited = session.dirty
    }

    private func confirmDestructiveAction() -> Bool {
        guard let session = session, session.dirty else { return true }
        let alert = NSAlert()
        alert.messageText = "Do you want to save the changes made to "
                          + "“\(session.displayName)”?"
        alert.informativeText = "Your changes will be lost if you don’t save them."
        alert.addButton(withTitle: "Save")
        alert.addButton(withTitle: "Cancel")
        let discard = alert.addButton(withTitle: "Don’t Save")
        discard.hasDestructiveAction = true
        switch alert.runModal() {
        case .alertFirstButtonReturn:
            guard save() else { return false }
            closeConfirmed = true
            return true
        case .alertThirdButtonReturn:
            closeConfirmed = true
            return true
        default:
            return false
        }
    }

    private func showError(_ message: String, _ informative: String) {
        let alert = NSAlert()
        alert.alertStyle = .warning
        alert.messageText = message
        alert.informativeText = informative
        alert.addButton(withTitle: "OK")
        alert.runModal()
    }

    /* MARK: - Menu */

    func validateMenuItem(_ item: NSMenuItem) -> Bool {
        if item.action == #selector(saveDocument(_:)) {
            return session?.dirty ?? false
        }
        if item.action == #selector(toggleLineNumbers(_:)) {
            item.state = (view?.showLineNumbers ?? true) ? .on : .off
        } else if item.action == #selector(toggleInvisibles(_:)) {
            item.state = (session?.state?.showInvisibles ?? false) ? .on : .off
        } else if item.action == #selector(toggleCrosshair(_:)) {
            item.state = (session?.state?.showCrosshair ?? false) ? .on : .off
        } else if item.action == #selector(toggleWordWrap(_:)) {
            item.state = (view?.wordWrap ?? false) ? .on : .off
        } else if item.action == #selector(selectAppearance(_:)) {
            item.state = (settings?.values.theme ?? 0) == Int32(item.tag) ? .on : .off
        } else if item.action == #selector(zoomIn(_:)) {
            return (view?.fontSize ?? 13) < 72
        } else if item.action == #selector(zoomOut(_:)) {
            return (view?.fontSize ?? 13) > 6
        }
        return true
    }

    private func buildMenu() {
        let main = NSMenu()

        let appItem = NSMenuItem()
        main.addItem(appItem)
        let appMenu = NSMenu()
        appMenu.addItem(NSMenuItem(title: "Quit bred4",
                                   action: #selector(NSApplication.terminate(_:)),
                                   keyEquivalent: "q"))
        appItem.submenu = appMenu

        let fileItem = NSMenuItem()
        main.addItem(fileItem)
        let fileMenu = NSMenu(title: "File")
        addFileItem(fileMenu, "New", #selector(newDocument(_:)), "n")
        addFileItem(fileMenu, "Open…", #selector(openDocument(_:)), "o")
        let recentItem = NSMenuItem(title: "Open Recent", action: nil, keyEquivalent: "")
        let recent = NSMenu(title: "Open Recent")
        recentItem.submenu = recent
        fileMenu.addItem(recentItem)
        recentMenu = recent
        fileMenu.addItem(.separator())
        addFileItem(fileMenu, "Save", #selector(saveDocument(_:)), "s")
        let saveAs = fileMenuItem("Save As…", #selector(saveDocumentAs(_:)), "s")
        saveAs.keyEquivalentModifierMask = [.command, .shift]
        fileMenu.addItem(saveAs)
        fileMenu.addItem(.separator())
        addFileItem(fileMenu, "Close", #selector(closeDocument(_:)), "w")
        fileItem.submenu = fileMenu

        let viewItem = NSMenuItem()
        main.addItem(viewItem)
        let viewMenu = NSMenu(title: "View")
        let lineNumbers = NSMenuItem(title: "Line Numbers",
                                     action: #selector(toggleLineNumbers(_:)),
                                     keyEquivalent: "l")
        lineNumbers.keyEquivalentModifierMask = [.command, .shift]
        lineNumbers.target = self
        viewMenu.addItem(lineNumbers)
        let invisibles = NSMenuItem(title: "Show Invisibles",
                                    action: #selector(toggleInvisibles(_:)),
                                    keyEquivalent: "i")
        invisibles.keyEquivalentModifierMask = [.command, .shift]
        invisibles.target = self
        viewMenu.addItem(invisibles)
        let crosshair = NSMenuItem(title: "Crosshair",
                                   action: #selector(toggleCrosshair(_:)),
                                   keyEquivalent: "")
        crosshair.target = self
        viewMenu.addItem(crosshair)
        let wrap = NSMenuItem(title: "Word Wrap",
                              action: #selector(toggleWordWrap(_:)),
                              keyEquivalent: "")
        wrap.target = self
        viewMenu.addItem(wrap)
        viewMenu.addItem(.separator())
        let zoomIn = NSMenuItem(title: "Zoom In", action: #selector(zoomIn(_:)),
                                keyEquivalent: "=")
        zoomIn.target = self
        viewMenu.addItem(zoomIn)
        let zoomOut = NSMenuItem(title: "Zoom Out", action: #selector(zoomOut(_:)),
                                 keyEquivalent: "-")
        zoomOut.target = self
        viewMenu.addItem(zoomOut)
        let actualSize = NSMenuItem(title: "Actual Size",
                                    action: #selector(zoomActualSize(_:)),
                                    keyEquivalent: "0")
        actualSize.target = self
        viewMenu.addItem(actualSize)
        viewMenu.addItem(.separator())
        let appearanceItem = NSMenuItem(title: "Appearance", action: nil,
                                        keyEquivalent: "")
        let appearance = NSMenu(title: "Appearance")
        for (title, tag) in [("System", 0), ("Light", 1), ("Dark", 2)] {
            let item = NSMenuItem(title: title,
                                  action: #selector(selectAppearance(_:)),
                                  keyEquivalent: "")
            item.target = self
            item.tag = tag
            appearance.addItem(item)
        }
        appearanceItem.submenu = appearance
        viewMenu.addItem(appearanceItem)
        viewItem.submenu = viewMenu

        /* Standard mac bindings; Ctrl aliases for the Windows habit live in
         * EditView.keyDown. Validation follows the responder chain. */
        let editItem = NSMenuItem()
        main.addItem(editItem)
        let editMenu = NSMenu(title: "Edit")
        editMenu.addItem(NSMenuItem(title: "Undo",
                                    action: #selector(EditView.undo(_:)),
                                    keyEquivalent: "z"))
        let redo = NSMenuItem(title: "Redo",
                              action: #selector(EditView.redo(_:)),
                              keyEquivalent: "z")
        redo.keyEquivalentModifierMask = [.command, .shift]
        editMenu.addItem(redo)
        editMenu.addItem(.separator())
        editMenu.addItem(NSMenuItem(title: "Select All",
                                    action: #selector(EditView.selectAll(_:)),
                                    keyEquivalent: "a"))
        editItem.submenu = editMenu

        NSApp.mainMenu = main
        rebuildRecentMenu()
    }

    private func rebuildRecentMenu() {
        guard let menu = recentMenu else { return }
        menu.removeAllItems()
        let paths = Array((mru?.paths ?? []).prefix(10))
        if paths.isEmpty {
            let empty = NSMenuItem(title: "No Recent Files", action: nil,
                                   keyEquivalent: "")
            empty.isEnabled = false
            menu.addItem(empty)
            return
        }
        for path in paths {
            let item = NSMenuItem(title: (path as NSString).lastPathComponent,
                                  action: #selector(openRecent(_:)),
                                  keyEquivalent: "")
            item.target = self
            item.representedObject = path
            menu.addItem(item)
        }
        menu.addItem(.separator())
        let clear = NSMenuItem(title: "Clear Menu",
                               action: #selector(clearRecent(_:)),
                               keyEquivalent: "")
        clear.target = self
        menu.addItem(clear)
    }

    private func addFileItem(_ menu: NSMenu, _ title: String, _ action: Selector,
                             _ key: String) {
        menu.addItem(fileMenuItem(title, action, key))
    }

    private func fileMenuItem(_ title: String, _ action: Selector,
                              _ key: String) -> NSMenuItem {
        let item = NSMenuItem(title: title, action: action, keyEquivalent: key)
        item.target = self
        return item
    }
}
