import Bred4Core
import AppKit

/* Utility panel: Esc closes it and drops the match highlights. Cmd+Enter
 * writes a visible "\n" into the query or replacement field — the
 * controller turns it into a line break. Key-equivalent level is used
 * because AppKit maps the chord to insertNewlineIgnoringFieldEditor:,
 * which a single-line field editor silently drops. */
final class FindPanel: NSPanel {
    var onCancel: (() -> Void)?
    var cmdReturnFields: [NSTextField] = []

    override func performKeyEquivalent(with event: NSEvent) -> Bool {
        if event.modifierFlags.contains(.command),
           event.charactersIgnoringModifiers == "\r" {
            for field in cmdReturnFields {
                if let editor = field.currentEditor() as? NSTextView {
                    editor.insertText("\\n",
                                      replacementRange: editor.selectedRange())
                    return true
                }
            }
        }
        return super.performKeyEquivalent(with: event)
    }

    override func cancelOperation(_ sender: Any?) {
        onCancel?()
        orderOut(nil)
    }
}

/* Window controller and owner of the document session: File menu, file
 * dialogs, dirty prompts and the window title. The edit view only borrows
 * the session. One window = one file (ARCHITECTURE §9). */
final class AppController: NSObject, NSApplicationDelegate, NSWindowDelegate,
                         NSMenuItemValidation, NSTextFieldDelegate {
    private var window: NSWindow?
    private var splitView: NSSplitView?
    private var panes: [EditView] = []
    private weak var activePane: EditView?
    private var view: EditView? { panes.first }
    private var session: MacSession?
    private let mru: MruStore? = MruStore()
    private let settings: SettingsStore? = SettingsStore()
    private let registry: OpenFileRegistry? = OpenFileRegistry()
    private var dropSheet: DropListSheet?
    private var dropChild = false
    private var spawnPending = 0
    private var spawnFailed = 0
    private var settingsWindow: SettingsWindowController?
    private let printController = PrintController()
    private var recentMenu: NSMenu?
    private var statusBar: StatusBarView?
    private var saveEncodingPopup: NSPopUpButton?
    private var saveBOMBox: NSButton?
    private var saveBomPolicy: SaveBomPolicy?

    private var findController: FindController?
    private var findPanel: FindPanel?
    private var findField: NSTextField?
    private var replaceField: NSTextField?
    private var findStatus: NSTextField?
    private var findCaseBox: NSButton?
    private var findWordBox: NSButton?
    private var findSelBox: NSButton?
    /* Typing is debounced like the win panel (FIND_LIVE_MS): one pass per
     * pause instead of one per keystroke. The highlight list gets the same
     * treatment after document edits. */
    private var findQueryTimer: Timer?
    private var findRefreshTimer: Timer?
    /* Set when the user already answered the save prompt, so the second
     * close path (window close during termination) does not ask again. */
    private var closeConfirmed = false
    /* The quit event may lack kAEQuitReason; the power-off notification
     * still marks the session as ending. */
    private var powerOffPending = false
    private var evictTimer: Timer?
    private var diskCheckInProgress = false
    private var lastReloadMode: MacReloadMode = .auto
    private let recovery = RecoveryStore()
    private var recoveryTimer: Timer?
    private var recoveryWriteInProgress = false

    private var appName: String {
        (Bundle.main.object(forInfoDictionaryKey: "CFBundleName") as? String)
            ?? "Bred4"
    }

    func applicationWillFinishLaunching(_ notification: Notification) {
        buildMenu()
    }

    func applicationDidFinishLaunching(_ notification: Notification) {
        /* Undo buffers and recovery must survive logout: keep the process
         * on the normal termination path instead of sudden termination. */
        ProcessInfo.processInfo.disableSuddenTermination()
        dropChild = ProcessInfo.processInfo.environment[
            "BRED4_OPEN_DROP_CHILD"] == "1"
        if dropChild { unsetenv("BRED4_OPEN_DROP_CHILD") }
        let argPath = StartupPathPolicy.path(arguments: CommandLine.arguments)
        if let argPath = argPath, let owner = registry?.claim(path: argPath),
           owner != getpid() {
            activateExisting(owner)
            MacLog.event("drop: activate existing: "
                         + PathBrief.brief(argPath, maxChars: 60))
            exit(0)
        }
        var launchFailure: NSError?
        let launched: MacSession?
        if let argPath = argPath {
            launched = startupSession(requested: argPath, failure: &launchFailure)
        } else {
            launched = startupUntitled()
        }
        guard let session = launched ?? MacSession.untitled() else { return }
        self.session = session
        syncRegistry()
        observePowerEvents()
        applySessionPolicies(to: session)

        let values = settings?.values ?? MacSettings()
        applyAppearance()

        let rect = NSRect(x: 0, y: 0, width: 960, height: 640)
        let view = EditView(frame: rect, session: session,
                            fontSize: CGFloat(values.fontPt),
                            lineNumbers: values.lineNumbers,
                            wordWrap: values.wrap)
        session.state?.setShowInvisibles(values.invisibles)
        session.state?.setCrosshair(values.crosshair)
        session.state?.setHighlightBrackets(values.highlightBrackets)
        let indent = settings?.indent(forPath: session.path,
                                      language: session.indentLanguage)
            ?? SettingsStore.defaultIndent(forPath: session.path)
        session.state?.setVspace(indent.vspace)
        lastReloadMode = settings?.reloadMode ?? .auto

        let status = StatusBarView(frame: .zero)
        let split = NSSplitView(frame: rect)
        split.isVertical = true
        split.dividerStyle = .thin
        split.translatesAutoresizingMaskIntoConstraints = false
        split.addArrangedSubview(view)

        let container = FileDropView(frame: rect)
        status.translatesAutoresizingMaskIntoConstraints = false
        container.addSubview(split)
        container.addSubview(status)
        NSLayoutConstraint.activate([
            split.topAnchor.constraint(equalTo: container.topAnchor),
            split.leadingAnchor.constraint(equalTo: container.leadingAnchor),
            split.trailingAnchor.constraint(equalTo: container.trailingAnchor),
            split.bottomAnchor.constraint(equalTo: status.topAnchor),
            status.leadingAnchor.constraint(equalTo: container.leadingAnchor),
            status.trailingAnchor.constraint(equalTo: container.trailingAnchor),
            status.bottomAnchor.constraint(equalTo: container.bottomAnchor),
            status.heightAnchor.constraint(equalToConstant: StatusBarView.barHeight),
        ])
        statusBar = status
        splitView = split
        panes = [view]
        activePane = view
        wirePane(view)
        view.attach(session: session)

        let win = NSWindow(contentRect: rect,
                           styleMask: [.titled, .closable, .miniaturizable, .resizable],
                           backing: .buffered, defer: false)
        win.contentView = container
        container.canAcceptDrop = { [weak self] in
            guard let self = self else { return false }
            return self.session != nil && self.window?.isVisible == true
                && !self.printController.isActive && NSApp.modalWindow == nil
        }
        container.onDrop = { [weak self] pick in
            DispatchQueue.main.async { [weak self] in
                self?.handleDrop(pick)
            }
        }
        win.isReleasedWhenClosed = false
        win.delegate = self
        win.center()
        if dropChild {
            win.orderFront(nil)
        } else {
            win.makeKeyAndOrderFront(nil)
        }
        win.makeFirstResponder(view)
        view.refreshStatus()

        window = win
        makeFindController()
        if let persist = session.recoveryView {
            view.restorePersist(persist)
        } else if let path = session.path {
            if let persist = mru?.view(for: path) {
                view.restorePersist(persist)
            }
            if !dropChild { saveViewState() }
        }
        rebuildRecentMenu()
        updateTitle()
        startEvictTimer()
        if !dropChild { NSApp.activate(ignoringOtherApps: true) }

        if let failure = launchFailure, let argPath = argPath {
            showFileError("Could not open",
                          name: (argPath as NSString).lastPathComponent,
                          error: failure, writing: false)
        }
    }

    func windowWillClose(_ notification: Notification) {
        guard let closing = notification.object as? NSWindow else { return }
        if closing === window {
            closeSession()
        } else if closing === findPanel {
            cancelFindQuery()
            cancelFindRefresh()
            findController?.clearFindRange(rebuild: false)
            findSelBox?.state = .off
            clearAllFindHighlights()
        }
    }

    /* A selection made while the panel was open enables Find in Selection
     * only after the panel becomes key again. The document window also
     * checks whether the file changed on disk; app activation covers the
     * case where the window stayed key. */
    func windowDidBecomeKey(_ notification: Notification) {
        guard let key = notification.object as? NSWindow else { return }
        if key === findPanel {
            updateFindSelectionToggle()
            return
        }
        if key === window {
            checkDiskOnActivate()
        }
    }

    func applicationDidBecomeActive(_ notification: Notification) {
        checkDiskOnActivate()
    }

    /* The find panel takes key while the editor stays first responder of its
     * own window, so the composition must end there. An input-method
     * candidate window is another process: NSApp.keyWindow is not our panel
     * and the composition has to survive its key. */
    func windowDidResignKey(_ notification: Notification) {
        guard let key = notification.object as? NSWindow, key === window,
              let panel = findPanel, NSApp.keyWindow === panel else { return }
        discardComposition()
    }

    /* A quick snapshot whenever the app loses focus: the debounce timer may
     * still be waiting when the system starts a logout. */
    func applicationDidResignActive(_ notification: Notification) {
        flushRecovery(trigger: .background)
    }

    func applicationWillTerminate(_ notification: Notification) {
        closeSession()
    }

    func windowShouldClose(_ sender: NSWindow) -> Bool {
        closeConfirmed || confirmDestructiveAction()
    }

    /* A session end must never show a modal prompt: it would cancel the
     * logout. The quit event may carry kAEQuitReason, or only the workspace
     * power-off notification tells us the session is ending. */
    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        printController.abort()
        let reason = MacQuitPolicy.currentReason()
        let sessionEnding = MacQuitPolicy.sessionEnding(
            reason, powerOffPending: powerOffPending)
        if reason != nil || powerOffPending {
            let why = powerOffPending ? " (workspace power off)" : ""
            MacLog.event("quit reason: \(MacQuitPolicy.name(reason))"
                         + " session-ending=\(sessionEnding)\(why)")
        }
        if sessionEnding {
            if documentDirty { flushRecovery(trigger: .sessionEnd) }
            closeConfirmed = true
            return .terminateNow
        }
        return confirmDestructiveAction() ? .terminateNow : .terminateCancel
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool {
        true
    }

    /* Record the snapshot the user was told about; the status segment
     * shows the unresolved divergence until save/reload. */
    private func setDiskNotice(_ snapshot: MacFileStat, for session: MacSession) {
        session.lastDiskNotice = snapshot
        activePane?.refreshStatus()
    }

    /* Disk-change check on window/app activation. `lastDiskNotice` is set
     * before any alert or reload so a modal loop cannot ask twice; a clean
     * file reloads silently (win AUTO parity), a dirty one asks. */
    private func checkDiskOnActivate() {
        guard !diskCheckInProgress,
              let session = session,
              let path = session.path,
              let window = window,
              window.isKeyWindow,
              NSApp.modalWindow == nil,
              findPanel?.isKeyWindow != true else { return }
        let current = MacFileStat.capture(path)
        if current == session.disk, session.lastDiskNotice != nil {
            /* the disk came back to the baseline: drop the stale notice */
            session.lastDiskNotice = nil
            activePane?.refreshStatus()
        }
        let mode = settings?.reloadMode ?? .auto
        let action = MacDiskPolicy.activation(
            baseline: session.disk,
            current: current,
            dirty: documentDirty,
            mode: mode,
            lastNotice: session.lastDiskNotice)
        switch action {
        case .none:
            return
        case .notify:
            setDiskNotice(current, for: session)
            MacLog.event("disk check: changed (notify) "
                         + PathBrief.brief(path, maxChars: 60))
            return
        case .inaccessible:
            setDiskNotice(current, for: session)
            MacLog.event("disk check: cannot stat "
                         + PathBrief.brief(path, maxChars: 60))
            return
        case .missing:
            setDiskNotice(current, for: session)
            MacLog.event("disk check: deleted "
                         + PathBrief.brief(path, maxChars: 60))
            showError("The file was deleted on disk.",
                      "Use Save to recreate it or Save As to keep a copy elsewhere.")
            return
        case .autoReload, .askClean, .askDirty:
            break
        }

        diskCheckInProgress = true
        defer { diskCheckInProgress = false }

        switch action {
        case .autoReload:
            if reloadDocument(encoding: session.encoding,
                              confirmDirty: false) {
                MacLog.event("reload on activate: "
                             + PathBrief.brief(path, maxChars: 60))
            } else {
                setDiskNotice(current, for: session)
            }
        case .askClean:
            setDiskNotice(current, for: session)
            if runDiskPrompt(style: .informational,
                             message: "The file has changed on disk.",
                             informative: "Reload it now? "
                                 + "The editor has no unsaved changes.",
                             keep: "Cancel", action: "Reload") {
                _ = reloadDocument(encoding: session.encoding,
                                   confirmDirty: false)
            }
        case .askDirty:
            setDiskNotice(current, for: session)
            if runDiskPrompt(style: .warning,
                             message: "The file has changed on disk.",
                             informative: "Reload and discard your unsaved changes?",
                             keep: "Keep Changes",
                             action: "Reload and Discard",
                             destructive: true) {
                _ = reloadDocument(encoding: session.encoding,
                                   confirmDirty: false)
            }
        case .none, .notify, .inaccessible, .missing:
            break
        }
    }

    /* MARK: - Recovery */

    private enum RecoveryChoice {
        case restore
        case disk
        case cancel
    }

    private enum PrepareOutcome {
        case prepared(MacSession, deleteCandidate: URL?)
        case cancelled
        case failed(NSError)
    }

    /* Startup with a path: a container for that exact path wins; a
     * changed/missing disk baseline asks which copy to keep. The header
     * path is never stat-ed, only the requested one. */
    private func startupSession(requested: String,
                                failure: inout NSError?) -> MacSession? {
        guard let candidate = recovery.newest(forPath: requested) else {
            return openDisk(requested, failure: &failure)
        }
        let current = MacFileStat.capture(requested)
        let choice = MacRestorePolicy.decide(
            hasCandidate: true, requested: true,
            diskMatches: current == candidate.info.disk)
        switch promptRecovery(diverged: choice == .offerBufferSwap,
                              allowCancel: true) {
        case .restore:
            if let restored = recover(candidate, path: requested) {
                MacLog.event("recovery: restored "
                             + PathBrief.brief(requested, maxChars: 60))
                return restored
            }
            return openDisk(requested, failure: &failure)
        case .disk:
            guard let disk = openDisk(requested, failure: &failure) else {
                return nil
            }
            _ = recovery.delete(candidate.url)
            return disk
        case .cancel:
            /* "Not now": keep the bytes but retire the container so the
             * next launch does not offer a stale buffer. */
            guard let disk = openDisk(requested, failure: &failure) else {
                return nil
            }
            _ = recovery.retire(candidate.url)
            return disk
        }
    }

    /* No-arg launch: the newest container is offered as Restore/Discard.
     * Its stored path becomes the save target after Restore but is not
     * stat-ed (it is metadata, fs policy class 3). */
    private func startupUntitled() -> MacSession? {
        guard let candidate = recovery.newest() else { return nil }
        switch promptRecovery(diverged: false, allowCancel: true) {
        case .restore:
            let path = candidate.info.path.isEmpty ? nil : candidate.info.path
            if let restored = recover(candidate, path: path) {
                MacLog.event("recovery: restored untitled")
                return restored
            }
        case .disk:
            _ = recovery.delete(candidate.url)
        case .cancel:
            break
        }
        return nil
    }

    private func promptRecovery(diverged: Bool,
                                allowCancel: Bool) -> RecoveryChoice {
        if window == nil { NSApp.activate(ignoringOtherApps: true) }
        let alert = NSAlert()
        alert.alertStyle = .warning
        if diverged {
            alert.messageText = "The file has changed on disk since the "
                + "unsaved changes were captured."
            alert.informativeText = "Choose which copy to keep."
            alert.addButton(withTitle: "Restore Buffer")
            alert.addButton(withTitle: "Open from Disk")
        } else {
            alert.messageText = "Unsaved changes were recovered."
            alert.informativeText = "Restore the recovered buffer?"
            alert.addButton(withTitle: "Restore")
            alert.addButton(withTitle: "Discard")
        }
        if allowCancel {
            alert.addButton(withTitle: "Cancel")
        }
        switch alert.runModal() {
        case .alertFirstButtonReturn: return .restore
        case .alertSecondButtonReturn: return .disk
        default: return .cancel
        }
    }

    private func recover(_ candidate: RecoveryStore.Candidate,
                         path: String?) -> MacSession? {
        guard let loaded = recovery.load(candidate) else {
            reportRecoveryLost(quarantined: recovery.quarantine(candidate.url))
            return nil
        }
        return MacSession(recovered: loaded, path: path)
    }

    /* The container header was readable but the snapshot did not load.
     * Quarantine is best-effort, so the message does not promise a name. */
    private func reportRecoveryLost(quarantined: Bool) {
        MacLog.event("recovery: lost container (quarantine "
                     + (quarantined ? "ok" : "failed") + ")")
        if window == nil { NSApp.activate(ignoringOtherApps: true) }
        let alert = NSAlert()
        alert.alertStyle = .warning
        alert.messageText = "The recovered buffer could not be restored."
        alert.informativeText = quarantined
            ? "The recovery container was set aside instead of being deleted."
            : "The recovery container could not be moved aside."
        alert.addButton(withTitle: "OK")
        alert.runModal()
    }

    /* Open/Recent: decide the recovery question and load the chosen copy
     * before the dirty prompt, so a cancelled prompt never arms a silent
     * close. The candidate is deleted only after the user confirmed the
     * replacement. */
    private func prepareOpen(path: String, encoding: BrdEncoding?,
                             name: String) -> PrepareOutcome {
        guard let candidate = recovery.newest(forPath: path) else {
            do {
                return .prepared(
                    try MacSession.openChecked(path: path, encoding: encoding),
                    deleteCandidate: nil)
            } catch {
                showFileError("Could not open", name: name, error: error,
                              writing: false)
                return .failed(error as NSError)
            }
        }
        let current = MacFileStat.capture(path)
        let choice = MacRestorePolicy.decide(
            hasCandidate: true, requested: true,
            diskMatches: current == candidate.info.disk)
        switch promptRecovery(diverged: choice == .offerBufferSwap,
                              allowCancel: true) {
        case .cancel:
            return .cancelled
        case .restore:
            if let restored = recover(candidate, path: path) {
                MacLog.event("recovery: restored "
                             + PathBrief.brief(path, maxChars: 60))
                return .prepared(restored, deleteCandidate: nil)
            }
            /* The container was quarantined: use the disk copy. */
            do {
                return .prepared(
                    try MacSession.openChecked(path: path, encoding: encoding),
                    deleteCandidate: nil)
            } catch {
                showFileError("Could not open", name: name, error: error,
                              writing: false)
                return .failed(error as NSError)
            }
        case .disk:
            do {
                let disk = try MacSession.openChecked(path: path,
                                                      encoding: encoding)
                return .prepared(disk, deleteCandidate: candidate.url)
            } catch {
                showFileError("Could not open", name: name, error: error,
                              writing: false)
                return .failed(error as NSError)
            }
        }
    }

    private func openDisk(_ path: String,
                          failure: inout NSError?) -> MacSession? {
        do {
            return try MacSession.openChecked(path: path)
        } catch {
            failure = error as NSError
            return nil
        }
    }

    /* The invariant is "a container exists while the document is dirty":
     * a clean buffer deletes it, a dirty one rewrites it in place. */
    @discardableResult
    private func flushRecovery(trigger: MacRecoveryTrigger = .periodic) -> Bool {
        guard !recoveryWriteInProgress,
              let session = session, let doc = session.doc else { return false }
        guard documentDirty else {
            session.discardRecovery(recovery)
            return true
        }
        /* A periodic snapshot must not end an IME composition: the marked
         * text is already part of the document. Deactivation and session
         * end do commit, because the input session ends there. */
        if trigger != .periodic { commitComposition() }
        let bytes = brd_doc_text_bytes(doc)
        guard MacRecoveryPolicy.shouldSnapshot(bytes: bytes,
                                               trigger: trigger) else {
            MacLog.event("recovery: skipped \(bytes) bytes (\(trigger))")
            return false
        }
        let pane = activePane ?? view
        var persist = pane?.capturePersist() ?? BrdViewPersist()
        if !brd_view_persist_valid(&persist) {
            brd_view_persist_init(&persist)
            persist.flags = BRD_VIEW_HAS_CARET
        }
        recoveryWriteInProgress = true
        defer { recoveryWriteInProgress = false }
        guard let url = recovery.write(doc: doc,
                                       info: session.recoveryInfo(view: persist),
                                       replacing: session.recoveryURL) else {
            return false
        }
        session.noteRecoveryWritten(url)
        return true
    }

    private func scheduleRecovery() {
        recoveryTimer?.invalidate()
        let timer = Timer(timeInterval: 3.0, repeats: false) { [weak self] _ in
            guard let self = self else { return }
            self.recoveryTimer = nil
            self.flushRecovery()
        }
        RunLoop.main.add(timer, forMode: .common)
        recoveryTimer = timer
    }

    private func cancelRecoveryTimer() {
        recoveryTimer?.invalidate()
        recoveryTimer = nil
    }

    private func discardRecovery() {
        cancelRecoveryTimer()
        session?.discardRecovery(recovery)
    }

    private func observePowerEvents() {
        let center = NSWorkspace.shared.notificationCenter
        center.addObserver(self, selector: #selector(workspaceWillPowerOff(_:)),
                           name: NSWorkspace.willPowerOffNotification,
                           object: nil)
        center.addObserver(self,
                           selector: #selector(workspaceSessionResigned(_:)),
                           name: NSWorkspace.sessionDidResignActiveNotification,
                           object: nil)
    }

    /* power-off cannot be vetoed: this is the last chance to snapshot and a
     * session-ending signal even when the quit event has no reason. */
    @objc private func workspaceWillPowerOff(_ notification: Notification) {
        powerOffPending = true
        MacLog.event("workspace: power off")
        flushRecovery(trigger: .sessionEnd)
        discardComposition()
    }

    /* Fast user switching: the process keeps running, no termination. */
    @objc private func workspaceSessionResigned(_ notification: Notification) {
        flushRecovery(trigger: .sessionEnd)
        discardComposition()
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

    /* The chosen copy is loaded before the dirty prompt: answering "Don't
     * Save" and then cancelling a later step must not leave the current
     * document armed for a silent close. */
    @objc func openDocument(_ sender: Any?) {
        let panel = NSOpenPanel()
        panel.canChooseFiles = true
        panel.canChooseDirectories = false
        panel.allowsMultipleSelection = false
        guard panel.runModal() == .OK, let url = panel.url else { return }
        _ = openRequested(path: url.path, encoding: nil,
                          name: url.lastPathComponent)
    }

    @discardableResult
    private func openRequested(path: String, encoding: BrdEncoding?,
                               name: String) -> Bool {
        switch prepareOpen(path: path, encoding: encoding, name: name) {
        case .cancelled, .failed:
            return false
        case .prepared(let opened, let deleteCandidate):
            guard confirmDestructiveAction() else {
                opened.close()
                return false
            }
            if let url = deleteCandidate { _ = recovery.delete(url) }
            install(opened)
            return true
        }
    }

    private func handleDrop(_ pick: FileDropPolicy.Selection) {
        guard session != nil, window?.isVisible == true,
              !printController.isActive, NSApp.modalWindow == nil else {
            return
        }
        guard window?.attachedSheet == nil else {
            (activePane ?? view)?.showNotice("Finish the current dialog first")
            return
        }
        if pick.refusal != nil {
            MacLog.event("drop: too many items")
            (activePane ?? view)?.showNotice("Too many items")
            return
        }
        if !pick.folders.isEmpty {
            showDroppedFolders(pick.folders.count)
        }
        guard !pick.files.isEmpty else { return }
        MacLog.event("drop: \(pick.files.count) file(s), "
                     + "\(pick.folders.count) folder(s)")
        if pick.files.count == 1 {
            openDroppedFile(pick.files[0])
            return
        }
        NSApp.activate()
        switch DropBatchPolicy.mode(files: pick.files.count) {
        case .dialog:
            presentDropSheet(files: pick.files, folders: pick.folders)
        case .windows:
            executeDrop(files: pick.files)
        case .current, .none:
            break
        }
    }

    private func presentDropSheet(files: [URL], folders: [URL]) {
        guard let window = window, dropSheet == nil else { return }
        let sheet = DropListSheet(files: files, folders: folders)
        dropSheet = sheet
        let captured = session
        sheet.present(over: window) { [weak self] picked in
            guard let self = self else { return }
            self.dropSheet = nil
            /* A menu command or an activation disk check may have replaced
             * the session while the sheet was up. */
            guard self.window?.attachedSheet == nil,
                  self.session === captured,
                  !self.printController.isActive,
                  NSApp.modalWindow == nil else {
                MacLog.event("drop: sheet result discarded")
                return
            }
            guard !picked.isEmpty else { return }
            self.executeDrop(files: picked)
        }
    }

    private func executeDrop(files: [URL]) {
        guard let session = session else { return }
        var pending = files
        if let currentPath = session.path,
           let index = pending.firstIndex(where: {
               FileDropPolicy.targetsCurrent(path: $0.path,
                                             currentPath: currentPath)
           }) {
            let same = pending.remove(at: index)
            sameFileDrop(path: same.path)
        }
        /* The same-file alert may have reloaded the session. */
        guard let live = self.session else { return }
        var blankFirst: URL?
        if isBlankHost(live), !pending.isEmpty {
            blankFirst = pending.removeFirst()
        }
        if !pending.isEmpty {
            mru?.touchBatch(paths: pending.map { $0.path })
        }
        if let first = blankFirst {
            _ = openRequested(path: first.path, encoding: nil,
                              name: first.lastPathComponent)
        }
        MacLog.event("drop: \(pending.count) window(s) queued")
        for url in pending {
            if let owner = registry?.owner(of: url.path), owner != getpid(),
               activateExisting(owner) {
                MacLog.event("drop: activate existing: "
                             + PathBrief.brief(url.path, maxChars: 60))
                continue
            }
            spawnDropChild(url.path)
        }
    }

    private func isBlankHost(_ session: MacSession) -> Bool {
        guard session.path == nil, !session.dirty, let doc = session.doc
        else { return false }
        return !brd_doc_has_text(doc)
    }

    /* NSWorkspace delivers the completion on a concurrent queue; failures
     * are counted per batch and reported once. */
    private func spawnDropChild(_ path: String) {
        let config = NSWorkspace.OpenConfiguration()
        config.createsNewApplicationInstance = true
        config.activates = false
        config.addsToRecentItems = false
        config.promptsUserIfNeeded = false
        config.arguments = ["--open-path", path]
        var env = ProcessInfo.processInfo.environment
        env["BRED4_OPEN_DROP_CHILD"] = "1"
        config.environment = env
        spawnPending += 1
        NSWorkspace.shared.openApplication(
            at: Bundle.main.bundleURL, configuration: config) {
            [weak self] _, error in
            DispatchQueue.main.async {
                guard let self = self else { return }
                self.spawnPending -= 1
                if let error = error {
                    self.spawnFailed += 1
                    MacLog.event("drop: spawn failed "
                                 + PathBrief.brief(path, maxChars: 60)
                                 + ": \(error.localizedDescription)")
                } else {
                    MacLog.event("drop: spawned "
                                 + PathBrief.brief(path, maxChars: 60))
                }
                if self.spawnPending == 0 && self.spawnFailed > 0 {
                    let failed = self.spawnFailed
                    self.spawnFailed = 0
                    (self.activePane ?? self.view)?.showNotice(
                        "Could not open \(failed) file(s) in new windows.")
                    MacLog.event("drop: \(failed) spawn(s) failed")
                }
            }
        }
    }

    @discardableResult
    private func activateExisting(_ pid: Int32) -> Bool {
        guard let app = NSRunningApplication(processIdentifier: pid) else {
            return false
        }
        app.unhide()
        return app.activate(options: [.activateAllWindows])
    }

    private func syncRegistry() {
        registry?.setCurrent(path: session?.path)
    }

    private func showDroppedFolders(_ count: Int) {
        MacLog.event("drop: \(count) folder(s) skipped")
        if !NSApp.isActive { NSApp.activate(ignoringOtherApps: true) }
        (activePane ?? view)?.showNotice(count == 1
            ? "folder skipped" : "\(count) folders skipped")
    }

    private func openDroppedFile(_ url: URL) {
        guard session != nil, window?.isVisible == true,
              !printController.isActive, NSApp.modalWindow == nil else {
            return
        }
        let path = url.path
        /* Same-file first: an explicit activation here would let the
         * activation disk check reload the file before the drop decision;
         * the alert itself activates the app. */
        if FileDropPolicy.targetsCurrent(path: path,
                                         currentPath: session?.path) {
            sameFileDrop(path: path)
            return
        }
        NSApp.activate(ignoringOtherApps: true)
        let opened = openRequested(path: path, encoding: nil,
                                   name: url.lastPathComponent)
        if opened, let session = session {
            MacLog.event("open dropped: \(PathBrief.brief(path, maxChars: 60))"
                         + " enc \(String(cString: brd_enc_name(session.encoding)))")
        }
    }

    /* A drop of the already-open file keeps the buffer authoritative: an
     * unchanged disk copy only informs, a changed one asks before reload. */
    private func sameFileDrop(path: String) {
        guard let session = session else { return }
        let current = MacFileStat.capture(path)
        let dirty = documentDirty
        switch MacDropSameFileAlert.action(diskMatches: current == session.disk,
                                           dirty: dirty) {
        case .unchangedClean:
            showDropInfo("This file is already open.",
                         "The disk copy is unchanged.")
        case .unchangedDirty:
            showDropInfo("This file is already open with unsaved changes.",
                         "The disk copy is unchanged; your edits are kept.")
        case .changedClean:
            setDiskNotice(current, for: session)
            if runDiskPrompt(style: .informational,
                             message: "The file has changed on disk.",
                             informative: "Reload it now?",
                             keep: "Keep Current", action: "Reload") {
                reloadDroppedFile(path: path)
            }
        case .changedDirty:
            setDiskNotice(current, for: session)
            if runDiskPrompt(style: .warning,
                             message: "The file has changed on disk.",
                             informative: "Reload and discard your unsaved changes?",
                             keep: "Keep Current",
                             action: "Reload and Discard",
                             destructive: true) {
                reloadDroppedFile(path: path)
            }
        }
    }

    private func reloadDroppedFile(path: String) {
        guard let session = session else { return }
        if reloadDocument(encoding: session.encoding, confirmDirty: false,
                          recordRecent: false) {
            MacLog.event("drop: same file reloaded: "
                         + PathBrief.brief(path, maxChars: 60))
        } else {
            MacLog.event("drop: same file reload failed: "
                         + PathBrief.brief(path, maxChars: 60))
        }
    }

    private func showDropInfo(_ message: String, _ informative: String) {
        let alert = NSAlert()
        alert.alertStyle = .informational
        alert.messageText = message
        alert.informativeText = informative
        alert.addButton(withTitle: "OK")
        alert.runModal()
    }

    /* Escape is the second NSAlert button by default; a disk prompt must
     * not reload or discard on it. */
    @discardableResult
    private func runDiskPrompt(style: NSAlert.Style, message: String,
                               informative: String, keep: String,
                               action: String,
                               destructive: Bool = false) -> Bool {
        let alert = NSAlert()
        alert.alertStyle = style
        alert.messageText = message
        alert.informativeText = informative
        _ = alert.addButton(withTitle: keep)
        let proceed = alert.addButton(withTitle: action)
        proceed.keyEquivalent = ""
        proceed.hasDestructiveAction = destructive
        return alert.runModal() == .alertSecondButtonReturn
    }

    @objc func saveDocument(_ sender: Any?) {
        _ = save()
    }

    @objc func saveDocumentAs(_ sender: Any?) {
        _ = saveAs()
    }

    @objc func pageSetup(_ sender: Any?) {
        printController.pageSetup()
    }

    @objc func printDocument(_ sender: Any?) {
        guard let window = window, let session = session else { return }
        printController.printDocument(window: window, session: session,
                                      settings: settings)
    }

    /* File → Copy Full Path (win parity): the document's path only. */
    @objc func copyFullPath(_ sender: Any?) {
        guard let path = session?.path else { return }
        let pb = NSPasteboard.general
        pb.clearContents()
        pb.setString(path, forType: .string)
    }

    @objc func openRecent(_ sender: NSMenuItem) {
        guard let path = sender.representedObject as? String else { return }
        let stored = mru?.encoding(for: path) ?? -1
        let encoding: BrdEncoding? = brd_enc_is_valid(Int32(stored))
            ? BrdEncoding(UInt32(stored)) : nil
        switch prepareOpen(path: path, encoding: encoding,
                           name: PathBrief.brief(path, maxChars: 60)) {
        case .cancelled:
            return
        case .failed(let error):
            if MacRecentPolicy.forgets(FileErrors.kind(error, writing: false)) {
                mru?.remove(path: path)
                rebuildRecentMenu()
            }
            return
        case .prepared(let opened, let deleteCandidate):
            MacLog.event("open recent: \(PathBrief.brief(path, maxChars: 60))"
                         + " enc \(String(cString: brd_enc_name(opened.encoding)))")
            guard confirmDestructiveAction() else {
                opened.close()
                return
            }
            if let url = deleteCandidate { _ = recovery.delete(url) }
            install(opened)
        }
    }

    @objc func clearRecent(_ sender: Any?) {
        mru?.clear()
        rebuildRecentMenu()
    }

    /* File → Reload re-reads the path with the session's current encoding;
     * Reload As passes nil for Auto-detect or an explicit encoding. A
     * successful reload replaces the session but keeps every pane's source
     * anchor (caret/scroll) and the active pane. */
    @objc func reloadDocument(_ sender: Any?) {
        _ = reloadDocument(encoding: session?.encoding, confirmDirty: true)
    }

    @objc func reloadAs(_ sender: NSMenuItem) {
        let tag = Int32(sender.tag)
        let encoding = tag < 0 ? nil
            : (brd_enc_is_valid(tag) ? BrdEncoding(UInt32(tag)) : nil)
        _ = reloadDocument(encoding: encoding, confirmDirty: true)
    }

    @discardableResult
    private func reloadDocument(encoding: BrdEncoding?,
                                confirmDirty: Bool,
                                recordRecent: Bool = true) -> Bool {
        guard let session = session, let path = session.path else {
            NSSound.beep()
            return false
        }
        commitComposition()
        if confirmDirty && documentDirty {
            guard confirmDestructiveAction() else { return false }
        }
        guard let old = self.session, old.path == path else { return false }

        var opts = BrdSaveOpts()
        opts.encoding = old.encoding
        opts.eol_override = old.eolPolicy
        opts.bom = old.bom
        let views = panes.map { $0.state?.captureReloadView(diskOpts: opts) }
        let activeIndex = panes.firstIndex { $0 === activePane } ?? 0

        let fresh: MacSession
        do {
            fresh = try MacSession.openChecked(path: path, encoding: encoding)
        } catch {
            showFileError("Could not reload",
                          name: (path as NSString).lastPathComponent,
                          error: error, writing: false)
            /* The prompt may have authorized discarding; the document is
             * still the live one, so dis-arm the close and restore its
             * container. */
            closeConfirmed = false
            flushRecovery(trigger: .background)
            return false
        }
        cancelRecoveryTimer()
        old.discardRecovery(recovery)
        install(fresh, restoreViews: views, activeIndex: activeIndex,
                recordRecent: recordRecent)
        MacLog.event("reload: \(PathBrief.brief(path, maxChars: 60))"
                     + " enc \(String(cString: brd_enc_name(fresh.encoding)))")
        return true
    }

    /* The session policy: language masters + per-type overrides, indent
     * defaults/overrides (effective language), display flags and vspace,
     * applied to the shared document and every open pane. */
    private func applySessionPolicies(to session: MacSession) {
        let values = settings?.values ?? MacSettings()
        session.applyPolicies(
            syntaxEnabled: values.syntaxEnabled,
            syntaxOverride: settings?.syntaxValue(forPath: session.path),
            diagEnabled: values.diagnosticsEnabled,
            diagOverride: settings?.diagValue(forPath: session.path))
        let language = session.indentLanguage
        let indent = settings?.indent(forPath: session.path, language: language)
            ?? SettingsStore.defaultIndent(forPath: session.path)
        let reveals = panes.map { $0.caretInViewport() }
        let tabChanged = session.applyIndent(indent)
        for (index, pane) in panes.enumerated() {
            pane.diagTipsEnabled = values.diagTips
            pane.applyDisplay(lineNumbers: values.lineNumbers,
                              wrap: values.wrap,
                              invisibles: values.invisibles,
                              crosshair: values.crosshair,
                              brackets: values.highlightBrackets)
            pane.applyIndent(vspace: indent.vspace, tabChanged: tabChanged,
                             caretWasVisible: index < reveals.count
                                 && reveals[index])
            pane.documentDidChange()
        }
        settingsWindow?.refreshSession(path: session.path,
                                       language: language)
    }

    @objc func selectSyntax(_ sender: NSMenuItem) {
        guard let session = session else { return }
        let tag = Int32(sender.tag)
        settings?.setSyntax(tag < 0 ? nil : tag, forPath: session.path)
        applySessionPolicies(to: session)
    }

    @objc func openSettings(_ sender: Any?) {
        commitComposition()
        guard let settings = settings else { return }
        if settingsWindow == nil {
            let controller = SettingsWindowController(settings: settings)
            controller.onChange = { [weak self] in self?.settingsChanged() }
            controller.onFontSizeChange = { [weak self] size in
                self?.applyFontSize(CGFloat(size))
            }
            settingsWindow = controller
        }
        settingsWindow?.show(forPath: session?.path,
                             language: session?.indentLanguage)
    }

    private func settingsChanged() {
        guard let session = session else { return }
        let mode = settings?.reloadMode ?? .auto
        if mode != lastReloadMode {
            lastReloadMode = mode
            if session.lastDiskNotice != nil {
                session.lastDiskNotice = nil
                activePane?.refreshStatus()
            }
            checkDiskOnActivate()
        }
        applySessionPolicies(to: session)
        activePane?.needsDisplay = true
    }

    /* MARK: - View actions */

    private var documentDirty: Bool { session?.dirty ?? false }

    @objc func toggleLineNumbers(_ sender: Any?) {
        guard let view = view else { return }
        let on = !view.showLineNumbers
        for pane in panes { pane.setShowLineNumbers(on) }
        settings?.update { $0.lineNumbers = on }
        settingsWindow?.syncViewToggles()
    }

    @objc func toggleInvisibles(_ sender: Any?) {
        guard session != nil else { return }
        let current = activePane?.state?.showInvisibles
            ?? session?.state?.showInvisibles ?? false
        let on = !current
        for pane in panes {
            pane.state?.setShowInvisibles(on)
            pane.needsDisplay = true
            pane.refreshStatus()
        }
        settings?.update { $0.invisibles = on }
        settingsWindow?.syncViewToggles()
    }

    @objc func toggleCrosshair(_ sender: Any?) {
        guard session != nil else { return }
        let current = activePane?.state?.showCrosshair
            ?? session?.state?.showCrosshair ?? false
        let on = !current
        for pane in panes {
            pane.state?.setCrosshair(on)
            pane.needsDisplay = true
        }
        settings?.update { $0.crosshair = on }
        settingsWindow?.syncViewToggles()
    }

    @objc func toggleHighlightBrackets(_ sender: Any?) {
        guard session != nil else { return }
        let on = !(settings?.values.highlightBrackets ?? true)
        for pane in panes {
            pane.state?.setHighlightBrackets(on)
            pane.needsDisplay = true
        }
        settings?.update { $0.highlightBrackets = on }
        settingsWindow?.syncViewToggles()
    }

    @objc func toggleWordWrap(_ sender: Any?) {
        guard let view = view else { return }
        let on = !view.wordWrap
        for pane in panes { pane.setWordWrap(on) }
        settings?.update { $0.wrap = on }
        settingsWindow?.syncViewToggles()
    }

    /* Virtual space is a per-extension preference: the menu shows the
     * active pane's effective value and writes an override for this
     * file's extension. */
    @objc func toggleVirtualSpace(_ sender: Any?) {
        guard let session = session else { return }
        let current = activePane?.state?.vspaceEnabled
            ?? session.state?.vspaceEnabled ?? false
        let language = session.indentLanguage
        settings?.setVspace(!current, forPath: session.path,
                            language: language)
        let on = settings?.vspace(forPath: session.path, language: language)
            ?? SettingsStore.defaultIndent(forPath: session.path).vspace
        for pane in panes { pane.setVirtualSpace(on) }
        activePane?.refreshStatus()
        settingsWindow?.syncIndent(forPath: session.path, language: language)
    }

    /* Two panes over one document: the second view owns its own EditState
     * (caret, selection, wrap layout) while the session keeps the pool,
     * file and doc. */
    @objc func toggleSplit(_ sender: Any?) {
        if panes.count > 1 { hideSplit() } else { showSplit() }
    }

    /* Win32 F6 / tty Ctrl+W: split-off creates the second pane (with the
     * active view) and focuses it; split-on moves the first responder. */
    @objc func focusOtherPane(_ sender: Any?) {
        commitComposition()
        guard session != nil else { return }
        if panes.count < 2 {
            showSplit()
            return
        }
        guard let other = panes.first(where: { $0 !== activePane }) else {
            return
        }
        window?.makeFirstResponder(other)
    }

    /* Edit → Go to Line…: the win prompt prefilled with the current line,
     * values clamped to the document; the active pane is the target. */
    @objc func promptGoToLine(_ sender: Any?) {
        commitComposition()
        guard let pane = activePane, let state = pane.state,
              let doc = session?.doc, brd_doc_has_text(doc) else {
            NSSound.beep()
            return
        }
        let count = max(1, Int(state.lineCount))
        var current = min(max(1, Int(state.charColumn().line)), count)
        while true {
            let alert = NSAlert()
            alert.messageText = "Go to Line"
            alert.informativeText = "Line number (1 - \(count)):"
            alert.addButton(withTitle: "Go")
            alert.addButton(withTitle: "Cancel")
            let field = NSTextField(string: String(current))
            field.frame = NSRect(x: 0, y: 0, width: 120, height: 24)
            field.alignment = .right
            alert.accessoryView = field
            alert.window.initialFirstResponder = field
            guard alert.runModal() == .alertFirstButtonReturn else { return }
            let text = field.stringValue
                .trimmingCharacters(in: .whitespaces)
            guard let value = Int(text) else {
                NSSound.beep()
                continue
            }
            current = min(max(value, 1), count)
            pane.goToLine(current)
            return
        }
    }

    private func showSplit() {
        commitComposition()
        guard let session = session,
              let split = splitView, panes.count == 1,
              let first = panes.first,
              let state = session.makePaneState() else { return }
        state.setShowInvisibles(settings?.values.invisibles ?? false)
        state.setCrosshair(settings?.values.crosshair ?? false)
        state.setHighlightBrackets(settings?.values.highlightBrackets ?? true)
        state.setWrap(first.wordWrap)
        let indent = settings?.indent(forPath: session.path,
                                      language: session.indentLanguage)
            ?? SettingsStore.defaultIndent(forPath: session.path)
        state.setVspace(indent.vspace)
        let second = EditView(frame: first.frame, session: session,
                              state: state,
                              fontSize: first.fontSize,
                              lineNumbers: first.showLineNumbers,
                              wordWrap: first.wordWrap)
        second.pinOwner = 1
        split.addArrangedSubview(second)
        panes.append(second)
        wirePane(second)
        second.attach(session: session, state: state)
        split.adjustSubviews()
        if split.bounds.width > 0 {
            split.setPosition(split.bounds.width / 2, ofDividerAt: 0)
        }
        /* The second pane starts with the first pane's view (win
         * parity): caret, selection, anchors and scroll are copied once
         * the split has given it the real viewport. */
        if let firstState = first.state {
            let vp = second.viewport()
            if state.copyViewFrom(firstState, rows: vp.rows,
                                  cells: vp.cells) {
                second.refreshAfterForeignEdit()
            }
        }
        activePane = second
        window?.makeFirstResponder(second)
        second.refreshStatus()
        makeFindController()
        updateTitle()
    }

    private func hideSplit() {
        guard panes.count > 1 else { return }
        let second = panes.removeLast()
        second.state?.onDocNote = nil
        second.detachSession()
        second.removeFromSuperview()
        splitView?.adjustSubviews()
        activePane = panes.first
        window?.makeFirstResponder(panes.first)
        panes.first?.refreshStatus()
        makeFindController()
        updateTitle()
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
        applyFontSize(points)
    }

    /* One font size for every pane, persisted to settings.ini. */
    private func applyFontSize(_ points: CGFloat) {
        guard !panes.isEmpty else { return }
        var applied = points
        for pane in panes { applied = pane.setFontSize(points) }
        settings?.update { $0.fontPt = Int32(applied) }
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
        commitComposition()
        guard let session = session else { return false }
        guard let target = session.path else { return saveAs() }
        return write(session, to: target)
    }

    private func saveAs() -> Bool {
        commitComposition()
        guard let session = session else { return false }
        let panel = NSSavePanel()
        panel.canCreateDirectories = true
        panel.nameFieldStringValue = session.path == nil ? "Untitled.txt" : session.displayName
        panel.accessoryView = makeSaveAccessory(session)
        defer {
            saveEncodingPopup = nil
            saveBOMBox = nil
            saveBomPolicy = nil
        }
        guard panel.runModal() == .OK, let url = panel.url else { return false }
        let tag = saveEncodingPopup?.selectedTag() ?? Int(session.encoding.rawValue)
        let encoding = brd_enc_is_valid(Int32(tag))
            ? BrdEncoding(UInt32(tag)) : session.encoding
        let bom = (saveBOMBox?.state == .on) && SaveBomPolicy.hasBOM(encoding)
        return write(session, to: url.path, encoding: encoding, bom: bom)
    }

    /* UTF-16 always writes a BOM (otherwise the file reopens as a
     * codepage), legacy codepages never do, UTF-8 leaves the choice. */
    private func makeSaveAccessory(_ session: MacSession) -> NSView {
        let view = NSView(frame: NSRect(x: 0, y: 0, width: 360, height: 58))
        let label = NSTextField(labelWithString: "Encoding:")
        label.frame = NSRect(x: 0, y: 31, width: 74, height: 20)
        view.addSubview(label)

        let popup = NSPopUpButton(frame: NSRect(x: 78, y: 27, width: 282, height: 26),
                                  pullsDown: false)
        var list: UnsafePointer<BrdEncoding>?
        var count = 0
        brd_enc_list(&list, &count)
        if let list = list {
            for i in 0..<count {
                let encoding = list[i]
                popup.addItem(withTitle: String(cString: brd_enc_name(encoding)))
                popup.lastItem?.tag = Int(encoding.rawValue)
            }
        }
        popup.selectItem(withTag: Int(session.encoding.rawValue))
        popup.target = self
        popup.action = #selector(saveEncodingChanged(_:))
        view.addSubview(popup)

        let box = NSButton(checkboxWithTitle: "Write BOM", target: self,
                           action: #selector(saveBOMToggled(_:)))
        box.frame = NSRect(x: 78, y: 4, width: 200, height: 20)
        view.addSubview(box)

        saveEncodingPopup = popup
        saveBOMBox = box
        saveBomPolicy = SaveBomPolicy(preferred: session.bom)
        updateBOMBox(for: session.encoding)
        return view
    }

    @objc private func saveEncodingChanged(_ sender: Any?) {
        guard let popup = saveEncodingPopup,
              brd_enc_is_valid(Int32(popup.selectedTag())) else { return }
        updateBOMBox(for: BrdEncoding(UInt32(popup.selectedTag())))
    }

    @objc private func saveBOMToggled(_ sender: Any?) {
        guard let box = saveBOMBox, var policy = saveBomPolicy else { return }
        policy.userToggled(box.state == .on, enabled: box.isEnabled)
        saveBomPolicy = policy
    }

    private func updateBOMBox(for encoding: BrdEncoding) {
        guard let box = saveBOMBox, let policy = saveBomPolicy else { return }
        let state = policy.apply(encoding)
        box.state = state.on ? .on : .off
        box.isEnabled = state.enabled
    }

    private func write(_ session: MacSession, to target: String,
                       encoding: BrdEncoding? = nil,
                       bom: Bool? = nil,
                       overwrite: Bool = false) -> Bool {
        let stats: BrdSaveStats
        do {
            stats = try session.saveChecked(to: target, encoding: encoding,
                                            bom: bom, overwrite: overwrite)
        } catch let conflict as MacSaveConflict {
            return handleSaveConflict(conflict, session: session,
                                      target: target,
                                      encoding: encoding, bom: bom)
        } catch {
            showFileError("Could not save",
                          name: (target as NSString).lastPathComponent,
                          error: error, writing: true)
            return false
        }
        cancelRecoveryTimer()
        session.discardRecovery(recovery)
        applySessionPolicies(to: session)
        updateTitle()
        activePane?.refreshStatus()
        saveViewState()
        syncRegistry()
        rebuildRecentMenu()
        reportSave(stats, session: session)
        return true
    }

    /* The user decides which copy wins. Cancel is the default button.
     * Reload abandons the save and keeps the window open (win behaviour);
     * Save Over retries with the conflict guard disarmed. */
    private func handleSaveConflict(_ conflict: MacSaveConflict,
                                    session: MacSession, target: String,
                                    encoding: BrdEncoding?,
                                    bom: Bool?) -> Bool {
        let alert = NSAlert()
        alert.alertStyle = .warning
        MacLog.event("save conflict: "
                     + PathBrief.brief(target, maxChars: 60)
                     + " \(conflict)")
        switch conflict {
        case .removed:
            alert.messageText = "The file was deleted on disk."
            alert.informativeText = "Save over to recreate it?"
            _ = alert.addButton(withTitle: "Cancel")
            let save = alert.addButton(withTitle: "Save Over")
            save.hasDestructiveAction = true
            if alert.runModal() == .alertSecondButtonReturn {
                return write(session, to: target, encoding: encoding,
                             bom: bom, overwrite: true)
            }
            return false
        case .changed:
            alert.messageText = "The file has changed on disk."
            alert.informativeText = "Choose which copy to keep. "
                + "Reload from Disk discards your changes."
            _ = alert.addButton(withTitle: "Cancel")
            _ = alert.addButton(withTitle: "Reload from Disk")
            let save = alert.addButton(withTitle: "Save Over")
            save.hasDestructiveAction = true
            switch alert.runModal() {
            case .alertSecondButtonReturn:
                _ = reloadDocument(encoding: session.encoding,
                                   confirmDirty: false)
                return false
            case .alertThirdButtonReturn:
                return write(session, to: target, encoding: encoding,
                             bom: bom, overwrite: true)
            default:
                return false
            }
        case .unverified:
            alert.messageText = "The file could not be checked."
            alert.informativeText = "Save over to keep this copy, "
                + "or cancel and try again."
            _ = alert.addButton(withTitle: "Cancel")
            let save = alert.addButton(withTitle: "Save Over")
            save.hasDestructiveAction = true
            if alert.runModal() == .alertSecondButtonReturn {
                return write(session, to: target, encoding: encoding,
                             bom: bom, overwrite: true)
            }
            return false
        }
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

    /* MARK: - Find / replace */

    private func makeFindController() {
        cancelFindQuery()
        cancelFindRefresh()
        clearAllFindHighlights()
        guard let state = activePane?.state else {
            findController = nil
            return
        }
        let find = FindController(state: state)
        let query = findField?.stringValue ?? ""
        find.matchCase = findCaseBox?.state == .on
        find.wholeWord = findWordBox?.state == .on
        if !query.isEmpty { find.query = query }
        findController = find
        findSelBox?.state = .off
        updateFindSelectionToggle()
        refreshFindHighlights()
    }

    private func clearAllFindHighlights() {
        for pane in panes { pane.clearFindHighlights() }
    }

    @objc func showFindPanel(_ sender: Any?) {
        presentFindPanel(replace: false)
    }

    @objc func showReplacePanel(_ sender: Any?) {
        presentFindPanel(replace: true)
    }

    private func presentFindPanel(replace: Bool) {
        commitComposition()
        flushFindQuery()
        applyFindQuery()
        let panel = ensureFindPanel()
        updateFindSelectionToggle()
        panel.makeKeyAndOrderFront(nil)
        if replace {
            panel.makeFirstResponder(replaceField)
        } else {
            panel.makeFirstResponder(findField)
            findField?.selectText(nil)
        }
        refreshFindHighlights()
    }

    @objc func findNextAction(_ sender: Any?) {
        runFind(backward: false)
    }

    @objc func findPreviousAction(_ sender: Any?) {
        runFind(backward: true)
    }

    private func runFind(backward: Bool) {
        commitComposition()
        flushFindQuery()
        cancelFindRefresh()
        guard let find = findController else { return }
        guard find.hasQuery else {
            presentFindPanel(replace: false)
            return
        }
        if backward { _ = find.previous() } else { _ = find.next() }
        activePane?.refreshAfterFind()
        refreshFindHighlights()
    }

    @objc func replaceAction(_ sender: Any?) {
        commitComposition()
        flushFindQuery()
        flushFindRefresh()
        guard let find = findController else { return }
        if find.current == nil {
            if find.hasQuery { _ = find.next() } else {
                presentFindPanel(replace: true)
                return
            }
        }
        guard find.current != nil else { return }
        if find.replaceCurrent(with: replaceField?.stringValue ?? "") {
            cancelFindRefresh()
            activePane?.refreshAfterFind()
            refreshFindHighlights()
        } else {
            reportReplaceFailure(find.replaceFailure)
        }
    }

    @objc func replaceAllAction(_ sender: Any?) {
        commitComposition()
        flushFindQuery()
        cancelFindRefresh()
        guard let find = findController else { return }
        let count = find.replaceAll(with: replaceField?.stringValue ?? "")
        guard count >= 0 else {
            reportReplaceFailure(find.replaceFailure)
            return
        }
        cancelFindRefresh()
        activePane?.refreshAfterFind()
        refreshFindHighlights()
    }

    @objc func findOptionsChanged(_ sender: NSButton) {
        flushFindQuery()
        cancelFindRefresh()
        findController?.setOptions(matchCase: findCaseBox?.state == .on,
                                   wholeWord: findWordBox?.state == .on)
        refreshFindHighlights()
    }

    /* Find in Selection: the tick snapshots the pane's stream selection;
     * a block selection or no selection refuses the toggle, like win. */
    @objc func findSelectionChanged(_ sender: NSButton) {
        flushFindQuery()
        cancelFindRefresh()
        guard let find = findController else {
            sender.state = .off
            return
        }
        if sender.state == .on {
            guard let captured = captureFindRange() else {
                sender.state = .off
                NSSound.beep()
                find.clearFindRange()
                updateFindSelectionToggle()
                refreshFindHighlights()
                return
            }
            find.setFindRange(captured)
        } else {
            find.clearFindRange()
        }
        updateFindSelectionToggle()
        refreshFindHighlights()
    }

    private func currentStreamSelection() -> BrdView? {
        guard let v = activePane?.state?.view else { return nil }
        guard v.has_selection, v.sel_mode == BRD_SEL_STREAM else { return nil }
        guard v.sel_row0 < v.sel_row1
              || (v.sel_row0 == v.sel_row1 && v.sel_col0 < v.sel_col1)
        else { return nil }
        return v
    }

    private func captureFindRange() -> BrdFindRange? {
        guard let v = currentStreamSelection() else { return nil }
        var r = BrdFindRange()
        r.active = true
        r.row0 = v.sel_row0
        r.col0 = UInt32(v.sel_col0)
        r.row1 = v.sel_row1
        r.col1 = UInt32(v.sel_col1)
        return r
    }

    private func updateFindSelectionToggle() {
        guard let box = findSelBox else { return }
        box.state = findController?.inSelection == true ? .on : .off
        box.isEnabled = findController?.inSelection == true
                     || currentStreamSelection() != nil
    }

    func controlTextDidChange(_ obj: Notification) {
        guard let field = obj.object as? NSTextField, field === findField else {
            return
        }
        scheduleFindQuery()
    }

    private func scheduleFindQuery() {
        findQueryTimer?.invalidate()
        let timer = Timer(timeInterval: 0.15, repeats: false) { [weak self] _ in
            guard let self else { return }
            self.findQueryTimer = nil
            self.applyFindQuery()
        }
        RunLoop.main.add(timer, forMode: .common)
        findQueryTimer = timer
    }

    private func cancelFindQuery() {
        findQueryTimer?.invalidate()
        findQueryTimer = nil
    }

    /* A run of edits recollects the highlight list once, on the pause. */
    private func scheduleFindRefresh() {
        guard findController?.hasQuery == true else { return }
        findRefreshTimer?.invalidate()
        let timer = Timer(timeInterval: 0.15, repeats: false) { [weak self] _ in
            guard let self else { return }
            self.findRefreshTimer = nil
            self.findController?.invalidate()
            self.refreshFindHighlights()
        }
        RunLoop.main.add(timer, forMode: .common)
        findRefreshTimer = timer
    }

    private func cancelFindRefresh() {
        findRefreshTimer?.invalidate()
        findRefreshTimer = nil
    }

    /* Commands that read `current` need the list caught up first. */
    private func flushFindRefresh() {
        guard findRefreshTimer != nil else { return }
        cancelFindRefresh()
        findController?.invalidate()
        refreshFindHighlights()
    }

    /* A pending keystroke must land before a command reads the query. */
    private func flushFindQuery() {
        guard let timer = findQueryTimer else { return }
        timer.invalidate()
        findQueryTimer = nil
        applyFindQuery()
    }

    private func applyFindQuery() {
        guard let find = findController, let field = findField else { return }
        if find.query != field.stringValue { find.query = field.stringValue }
        refreshFindHighlights()
    }

    private func refreshFindHighlights() {
        guard let find = findController else {
            clearAllFindHighlights()
            updateFindStatus()
            return
        }
        activePane?.setFindHighlights(find.matches, current: find.current)
        updateFindStatus()
    }

    /* Replace is refused for a match spanning lines: the pattern is
     * search-only until a core op exists. */
    private func reportReplaceFailure(_ failure: FindController.ReplaceFailure) {
        switch failure {
        case .multiLineMatch:
            findStatus?.stringValue = "Multi-line: search only"
        case .editFailed:
            findStatus?.stringValue = "Replace failed"
        case .none, .invalidText:
            updateFindStatus()
        }
        NSSound.beep()
    }

    private func updateFindStatus() {
        findStatus?.stringValue = findController?.status ?? ""
    }

    private func ensureFindPanel() -> FindPanel {
        if let panel = findPanel { return panel }
        let panel = FindPanel(
            contentRect: NSRect(x: 0, y: 0, width: 500, height: 184),
            styleMask: [.titled, .closable, .utilityWindow],
            backing: .buffered, defer: false)
        panel.title = "Find and Replace"
        panel.isReleasedWhenClosed = false
        panel.isFloatingPanel = true
        panel.hidesOnDeactivate = false
        panel.delegate = self
        panel.onCancel = { [weak self] in
            self?.cancelFindQuery()
            self?.cancelFindRefresh()
            self?.findController?.clearFindRange(rebuild: false)
            self?.findSelBox?.state = .off
            self?.clearAllFindHighlights()
        }

        let findLabel = NSTextField(labelWithString: "Find:")
        let findField = NSTextField(string: findController?.query ?? "")
        findField.delegate = self
        findField.placeholderString = "Search text (\\n = new line)"
        findField.target = self
        findField.action = #selector(findNextAction(_:))
        let status = NSTextField(labelWithString: "")
        status.font = NSFont.monospacedDigitSystemFont(ofSize: 11, weight: .regular)
        status.textColor = .secondaryLabelColor
        status.alignment = .right
        status.widthAnchor.constraint(equalToConstant: 110).isActive = true
        findField.widthAnchor.constraint(greaterThanOrEqualToConstant: 280).isActive = true

        let findRow = NSStackView(views: [findLabel, findField, status])
        findRow.orientation = .horizontal
        findRow.spacing = 8
        findLabel.setContentHuggingPriority(.required, for: .horizontal)

        let replaceLabel = NSTextField(labelWithString: "Replace:")
        let replaceField = NSTextField(string: "")
        replaceField.placeholderString = "Replace (\\n = new line)"
        panel.cmdReturnFields = [findField, replaceField]
        replaceField.target = self
        replaceField.action = #selector(replaceAction(_:))
        replaceField.widthAnchor.constraint(greaterThanOrEqualToConstant: 280).isActive = true
        let replaceRow = NSStackView(views: [replaceLabel, replaceField])
        replaceRow.orientation = .horizontal
        replaceRow.spacing = 8
        replaceLabel.setContentHuggingPriority(.required, for: .horizontal)

        let caseBox = NSButton(checkboxWithTitle: "Case",
                               target: self,
                               action: #selector(findOptionsChanged(_:)))
        let wordBox = NSButton(checkboxWithTitle: "Whole Word",
                               target: self,
                               action: #selector(findOptionsChanged(_:)))
        let selBox = NSButton(checkboxWithTitle: "Selection",
                              target: self,
                              action: #selector(findSelectionChanged(_:)))
        caseBox.state = findController?.matchCase == true ? .on : .off
        wordBox.state = findController?.wholeWord == true ? .on : .off
        selBox.state = findController?.inSelection == true ? .on : .off
        let spacer = NSView()
        spacer.setContentHuggingPriority(.defaultLow, for: .horizontal)
        let previous = NSButton(title: "Previous", target: self,
                                action: #selector(findPreviousAction(_:)))
        let next = NSButton(title: "Next", target: self,
                            action: #selector(findNextAction(_:)))
        let replace = NSButton(title: "Replace", target: self,
                               action: #selector(replaceAction(_:)))
        let replaceAll = NSButton(title: "Replace All", target: self,
                                  action: #selector(replaceAllAction(_:)))
        let checkRow = NSStackView(views: [caseBox, wordBox, selBox, spacer])
        checkRow.orientation = .horizontal
        checkRow.spacing = 8
        let buttonRow = NSStackView(views: [previous, next, replace, replaceAll])
        buttonRow.orientation = .horizontal
        buttonRow.spacing = 8
        let buttonSpacer = NSView()
        buttonSpacer.setContentHuggingPriority(.defaultLow, for: .horizontal)
        let buttonsRow = NSStackView(views: [buttonSpacer, buttonRow])
        buttonsRow.orientation = .horizontal
        buttonsRow.spacing = 8

        let stack = NSStackView(views: [findRow, replaceRow, checkRow, buttonsRow])
        stack.orientation = .vertical
        stack.alignment = .leading
        stack.spacing = 10
        stack.translatesAutoresizingMaskIntoConstraints = false
        let content = NSView()
        content.addSubview(stack)
        NSLayoutConstraint.activate([
            stack.topAnchor.constraint(equalTo: content.topAnchor, constant: 10),
            stack.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 12),
            stack.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -12),
            stack.bottomAnchor.constraint(equalTo: content.bottomAnchor, constant: -10),
        ])
        panel.contentView = content

        findPanel = panel
        self.findField = findField
        self.replaceField = replaceField
        findStatus = status
        findCaseBox = caseBox
        findWordBox = wordBox
        findSelBox = selBox
        updateFindStatus()
        return panel
    }

    /* MARK: - Session plumbing */

    /* Replace the document session. `restoreViews` is the reload path:
     * every pane gets its captured reload anchor; nil keeps the regular
     * Open behaviour (first pane restores its MRU view). `activeIndex`
     * keeps the pane the user was editing. */
    private func install(_ fresh: MacSession,
                         restoreViews: [BrdViewPersist?]? = nil,
                         activeIndex: Int? = nil,
                         recordRecent: Bool = true) {
        printController.abort()
        cancelRecoveryTimer()
        /* A dropped same-file reload must not reorder the MRU; its view
         * entry is refreshed by the next Save/Open. */
        if recordRecent { saveViewState() }
        for pane in panes {
            pane.state?.onDocNote = nil
            pane.detachSession()
        }
        session?.close()
        session = fresh
        applySessionPolicies(to: fresh)

        let invis = settings?.values.invisibles ?? false
        let cross = settings?.values.crosshair ?? false
        let brackets = settings?.values.highlightBrackets ?? true
        let wrap = view?.wordWrap ?? false
        let indent = settings?.indent(forPath: fresh.path,
                                      language: fresh.indentLanguage)
            ?? SettingsStore.defaultIndent(forPath: fresh.path)
        let vspace = indent.vspace
        fresh.state?.setShowInvisibles(invis)
        fresh.state?.setCrosshair(cross)
        fresh.state?.setHighlightBrackets(brackets)
        fresh.state?.setWrap(wrap)
        fresh.state?.setVspace(vspace)

        if let first = panes.first {
            first.attach(session: fresh, state: fresh.state)
            wirePane(first)
        }
        if panes.count > 1, let state = fresh.makePaneState() {
            state.setShowInvisibles(invis)
            state.setCrosshair(cross)
            state.setHighlightBrackets(brackets)
            state.setWrap(panes[1].wordWrap)
            state.setVspace(vspace)
            panes[1].attach(session: fresh, state: state)
            wirePane(panes[1])
        }
        if let index = activeIndex, index >= 0, index < panes.count {
            activePane = panes[index]
        } else {
            activePane = panes.first
        }
        makeFindController()
        closeConfirmed = false

        if let views = restoreViews {
            for (index, pane) in panes.enumerated() {
                guard index < views.count, let persist = views[index],
                      let state = pane.state else { continue }
                let vp = pane.viewport()
                state.syncWrap(widthCells: vp.cells, visibleRows: vp.rows)
                state.restoreReloadView(persist)
                pane.settleAfterViewRestore()
            }
        } else if let persist = fresh.recoveryView {
            view?.restorePersist(persist)
        } else if let path = fresh.path {
            if let persist = mru?.view(for: path) {
                view?.restorePersist(persist)
            }
        }
        if recordRecent, fresh.path != nil {
            saveViewState()
        }
        rebuildRecentMenu()
        updateTitle()
        window?.makeFirstResponder(activePane ?? view)
        activePane?.refreshStatus()
        syncRegistry()
    }

    private func closeSession() {
        dropSheet?.abandon()
        dropSheet = nil
        printController.abort()
        cancelRecoveryTimer()
        evictTimer?.invalidate()
        evictTimer = nil
        cancelFindQuery()
        cancelFindRefresh()
        saveViewState()
        for pane in panes {
            pane.state?.onDocNote = nil
            pane.detachSession()
        }
        session?.close()
        session = nil
        syncRegistry()
        findController = nil
        findPanel?.orderOut(nil)
    }

    /* Settled cluster maps above the watermark evict away from every
     * pane's visible band; revisited rows just re-walk their line. */
    private func startEvictTimer() {
        guard evictTimer == nil else { return }
        evictTimer = Timer.scheduledTimer(withTimeInterval: 1.0, repeats: true) {
            [weak self] _ in self?.evictDerivs()
        }
    }

    private func evictDerivs() {
        guard let doc = session?.doc else { return }
        var bands: [BrdDerivBand] = []
        for pane in panes {
            if let band = pane.visibleBand() {
                bands.append(BrdDerivBand(first: band.0, last: band.1))
            }
        }
        bands.withUnsafeBufferPointer { buf in
            _ = brd_doc_deriv_evict(doc, buf.baseAddress,
                                    Int32(buf.count), 4096)
        }
    }

    /* MARK: - Panes */

    private func wirePane(_ pane: EditView) {
        pane.diagTipsEnabled = settings?.values.diagTips ?? true
        pane.onStatusChanged = { [weak self, weak pane] info in
            guard let self = self, let pane = pane,
                  self.activePane === pane else { return }
            self.statusBar?.update(info)
        }
        pane.onFocus = { [weak self] focused in
            self?.paneFocused(focused)
        }
        pane.state?.onDocNote = { [weak self, weak pane] note in
            guard let self = self, let pane = pane else { return }
            self.paneNoteEdited(pane, note: note)
        }
    }

    private func paneFocused(_ pane: EditView) {
        guard activePane !== pane else {
            pane.refreshStatus()
            return
        }
        activePane = pane
        makeFindController()
        pane.refreshStatus()
        updateTitle()
    }

    /* Fan an edit out to the split sibling: its caret, selection, anchor
     * and wrap layout map through the note's step chain (the wrap record
     * covers undo groups), then it repaints. */
    private func paneNoteEdited(_ pane: EditView,
                                note: UnsafePointer<BrdEditNote>) {
        pane.documentDidChange()
        for other in panes where other !== pane {
            other.state?.applyForeignNote(note)
            other.refreshAfterForeignEdit()
        }
        updateTitle()
        scheduleRecovery()
        if activePane === pane { pane.refreshStatus() }
        if findController?.inSelection == true {
            /* byte columns of the snapshot no longer anchor after an edit */
            findController?.clearFindRange(rebuild: false)
            findSelBox?.state = .off
        }
        if findController?.hasQuery == true {
            scheduleFindRefresh()
        }
    }

    /* The MRU entry carries the pane view so the next open restores the
     * caret and scroll; called on save, open and close. */
    private func saveViewState() {
        guard let session = session, let path = session.path else { return }
        mru?.touch(path: path, view: view?.capturePersist(),
                   encoding: Int32(session.encoding.rawValue))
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
        window.isDocumentEdited = documentDirty
    }

    /* Menu commands reach the controller without a keyDown: finish any IME
     * composition so no command runs over an open undo group. */
    private func commitComposition() {
        (activePane ?? view)?.commitComposition()
    }

    /* Ending the composition through the input context as well keeps the
     * IME session from outliving the client's marked range. */
    private func discardComposition() {
        (activePane ?? view)?.discardComposition()
    }

    private func confirmDestructiveAction() -> Bool {
        commitComposition()
        guard let session = session, documentDirty else { return true }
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
            discardRecovery()
            closeConfirmed = true
            return true
        default:
            return false
        }
    }

    /* File open/save failure: the lead sentence stays, the informative
     * line carries the fixed-English reason (Windows toast wording). */
    private func showFileError(_ lead: String, name: String,
                               error: Error, writing: Bool) {
        showError("\(lead) “\(name)”.",
                  FileErrors.reason(error as NSError, writing: writing))
    }

    private func showError(_ message: String, _ informative: String) {
        if !NSApp.isActive { NSApp.activate(ignoringOtherApps: true) }
        let alert = NSAlert()
        alert.alertStyle = .warning
        alert.messageText = message
        alert.informativeText = informative
        alert.addButton(withTitle: "OK")
        alert.runModal()
    }

    /* MARK: - Menu */

    func validateMenuItem(_ item: NSMenuItem) -> Bool {
        if item.action == #selector(pageSetup(_:)) {
            return session != nil && !printController.isActive
        }
        if item.action == #selector(printDocument(_:)) {
            guard let doc = session?.doc else { return false }
            return !printController.isActive && brd_doc_has_text(doc)
        }
        if printController.isActive {
            let blocked: [Selector] = [
                #selector(newDocument(_:)), #selector(openDocument(_:)),
                #selector(openRecent(_:)), #selector(reloadDocument(_:)),
                #selector(reloadAs(_:)), #selector(saveDocument(_:)),
                #selector(saveDocumentAs(_:)),
            ]
            if let action = item.action, blocked.contains(action) {
                return false
            }
        }
        if window?.attachedSheet != nil {
            let blocked: [Selector] = [
                #selector(newDocument(_:)), #selector(openDocument(_:)),
                #selector(openRecent(_:)), #selector(reloadDocument(_:)),
                #selector(reloadAs(_:)), #selector(saveDocumentAs(_:)),
            ]
            if let action = item.action, blocked.contains(action) {
                return false
            }
        }
        if item.action == #selector(saveDocument(_:)) {
            return MacDiskPolicy.saveEnabled(
                dirty: documentDirty,
                pending: session?.diskPending ?? false)
        }
        if item.action == #selector(reloadDocument(_:))
            || item.action == #selector(reloadAs(_:)) {
            return session?.path != nil
        }
        if item.action == #selector(copyFullPath(_:)) {
            return session?.path != nil
        }
        if item.action == #selector(promptGoToLine(_:)) {
            guard let doc = session?.doc else { return false }
            return brd_doc_has_text(doc)
        }
        if item.action == #selector(toggleLineNumbers(_:)) {
            item.state = (view?.showLineNumbers ?? true) ? .on : .off
        } else if item.action == #selector(toggleInvisibles(_:)) {
            let current = activePane?.state?.showInvisibles
                ?? session?.state?.showInvisibles ?? false
            item.state = current ? .on : .off
        } else if item.action == #selector(toggleCrosshair(_:)) {
            let current = activePane?.state?.showCrosshair
                ?? session?.state?.showCrosshair ?? false
            item.state = current ? .on : .off
        } else if item.action == #selector(toggleHighlightBrackets(_:)) {
            item.state = (settings?.values.highlightBrackets ?? true)
                ? .on : .off
        } else if item.action == #selector(toggleWordWrap(_:)) {
            item.state = (view?.wordWrap ?? false) ? .on : .off
        } else if item.action == #selector(toggleVirtualSpace(_:)) {
            let on = activePane?.state?.vspaceEnabled
                ?? session?.state?.vspaceEnabled ?? false
            item.state = on ? .on : .off
        } else if item.action == #selector(toggleSplit(_:)) {
            item.state = panes.count > 1 ? .on : .off
        } else if item.action == #selector(selectAppearance(_:)) {
            item.state = (settings?.values.theme ?? 0) == Int32(item.tag) ? .on : .off
        } else if item.action == #selector(selectSyntax(_:)) {
            let value = settings?.syntaxValue(forPath: session?.path)
            if item.tag < 0 {
                item.state = value == nil ? .on : .off
            } else {
                item.state = (value ?? -2) == Int32(item.tag) ? .on : .off
            }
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
        appMenu.addItem(NSMenuItem(
            title: "About \(appName)",
            action: #selector(NSApplication.orderFrontStandardAboutPanel(_:)),
            keyEquivalent: ""))
        appMenu.addItem(.separator())
        let settingsItem = NSMenuItem(title: "Settings…",
                                      action: #selector(openSettings(_:)),
                                      keyEquivalent: ",")
        settingsItem.target = self
        appMenu.addItem(settingsItem)
        appMenu.addItem(.separator())
        let servicesItem = NSMenuItem(title: "Services", action: nil,
                                      keyEquivalent: "")
        let services = NSMenu(title: "Services")
        servicesItem.submenu = services
        appMenu.addItem(servicesItem)
        NSApp.servicesMenu = services
        appMenu.addItem(.separator())
        appMenu.addItem(NSMenuItem(
            title: "Hide \(appName)",
            action: #selector(NSApplication.hide(_:)),
            keyEquivalent: "h"))
        let hideOthers = NSMenuItem(
            title: "Hide Others",
            action: #selector(NSApplication.hideOtherApplications(_:)),
            keyEquivalent: "h")
        hideOthers.keyEquivalentModifierMask = [.command, .option]
        appMenu.addItem(hideOthers)
        appMenu.addItem(NSMenuItem(
            title: "Show All",
            action: #selector(NSApplication.unhideAllApplications(_:)),
            keyEquivalent: ""))
        appMenu.addItem(.separator())
        appMenu.addItem(NSMenuItem(title: "Quit \(appName)",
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
        fileMenu.addItem(fileMenuItem("Reload",
                                      #selector(reloadDocument(_:)), ""))
        let reloadAsItem = NSMenuItem(title: "Reload As", action: nil,
                                      keyEquivalent: "")
        let reloadAsMenu = NSMenu(title: "Reload As")
        let autoDetect = NSMenuItem(title: "Auto-detect",
                                    action: #selector(reloadAs(_:)),
                                    keyEquivalent: "")
        autoDetect.tag = -1
        autoDetect.target = self
        reloadAsMenu.addItem(autoDetect)
        reloadAsMenu.addItem(.separator())
        var encList: UnsafePointer<BrdEncoding>?
        var encCount = 0
        brd_enc_list(&encList, &encCount)
        if let encList = encList {
            for i in 0..<encCount {
                let encoding = encList[i]
                let item = NSMenuItem(
                    title: String(cString: brd_enc_name(encoding)),
                    action: #selector(reloadAs(_:)), keyEquivalent: "")
                item.tag = Int(encoding.rawValue)
                item.target = self
                reloadAsMenu.addItem(item)
            }
        }
        reloadAsItem.submenu = reloadAsMenu
        fileMenu.addItem(reloadAsItem)
        fileMenu.addItem(.separator())
        addFileItem(fileMenu, "Save", #selector(saveDocument(_:)), "s")
        let saveAs = fileMenuItem("Save As…", #selector(saveDocumentAs(_:)), "s")
        saveAs.keyEquivalentModifierMask = [.command, .shift]
        fileMenu.addItem(saveAs)
        fileMenu.addItem(fileMenuItem("Copy Full Path",
                                      #selector(copyFullPath(_:)), ""))
        fileMenu.addItem(.separator())
        let pageSetupItem = fileMenuItem("Page Setup…",
                                         #selector(pageSetup(_:)), "p")
        pageSetupItem.keyEquivalentModifierMask = [.command, .shift]
        fileMenu.addItem(pageSetupItem)
        fileMenu.addItem(fileMenuItem("Print…", #selector(printDocument(_:)), "p"))
        fileMenu.addItem(.separator())
        fileMenu.addItem(NSMenuItem(title: "Close",
                                    action: #selector(NSWindow.performClose(_:)),
                                    keyEquivalent: "w"))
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
        let brackets = NSMenuItem(title: "Highlight Brackets",
                                  action: #selector(toggleHighlightBrackets(_:)),
                                  keyEquivalent: "")
        brackets.target = self
        viewMenu.addItem(brackets)
        let wrap = NSMenuItem(title: "Word Wrap",
                              action: #selector(toggleWordWrap(_:)),
                              keyEquivalent: "")
        wrap.target = self
        viewMenu.addItem(wrap)
        let virtualSpace = NSMenuItem(title: "Virtual Space",
                                      action: #selector(toggleVirtualSpace(_:)),
                                      keyEquivalent: "")
        virtualSpace.target = self
        viewMenu.addItem(virtualSpace)
        let syntaxItem = NSMenuItem(title: "Syntax", action: nil,
                                    keyEquivalent: "")
        let syntaxMenu = NSMenu(title: "Syntax")
        let syntaxAuto = NSMenuItem(title: "Auto",
                                    action: #selector(selectSyntax(_:)),
                                    keyEquivalent: "")
        syntaxAuto.tag = -1
        syntaxAuto.target = self
        syntaxMenu.addItem(syntaxAuto)
        let syntaxOff = NSMenuItem(title: "Off",
                                   action: #selector(selectSyntax(_:)),
                                   keyEquivalent: "")
        syntaxOff.tag = 0
        syntaxOff.target = self
        syntaxMenu.addItem(syntaxOff)
        syntaxMenu.addItem(.separator())
        for gi in 0..<brd_lang_group_count() {
            guard let group = brd_lang_group_at(gi),
                  let langs = group.pointee.langs else { continue }
            let title = String(cString: group.pointee.display)
            let groupItem = NSMenuItem(title: title, action: nil,
                                       keyEquivalent: "")
            let groupMenu = NSMenu(title: title)
            for li in 0..<Int(group.pointee.count) {
                let raw = Int(langs[li])
                let lang = BrdLang(UInt32(raw))
                let item = NSMenuItem(
                    title: String(cString: brd_lang_display_name(lang)),
                    action: #selector(selectSyntax(_:)), keyEquivalent: "")
                item.tag = raw
                item.target = self
                groupMenu.addItem(item)
            }
            groupItem.submenu = groupMenu
            syntaxMenu.addItem(groupItem)
        }
        syntaxItem.submenu = syntaxMenu
        viewMenu.addItem(syntaxItem)
        let split = NSMenuItem(title: "Split",
                               action: #selector(toggleSplit(_:)),
                               keyEquivalent: "")
        split.target = self
        viewMenu.addItem(split)
        let focusOther = NSMenuItem(title: "Focus Other Pane",
                                    action: #selector(focusOtherPane(_:)),
                                    keyEquivalent: "w")
        focusOther.keyEquivalentModifierMask = [.control]
        focusOther.target = self
        viewMenu.addItem(focusOther)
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
        editMenu.addItem(NSMenuItem(title: "Cut",
                                    action: #selector(EditView.cut(_:)),
                                    keyEquivalent: "x"))
        editMenu.addItem(NSMenuItem(title: "Copy",
                                    action: #selector(EditView.copy(_:)),
                                    keyEquivalent: "c"))
        editMenu.addItem(NSMenuItem(title: "Paste",
                                    action: #selector(EditView.paste(_:)),
                                    keyEquivalent: "v"))
        let pastePlain = NSMenuItem(title: "Paste as Plain Text",
                                    action: #selector(EditView.pastePlain(_:)),
                                    keyEquivalent: "v")
        pastePlain.keyEquivalentModifierMask = [.command, .shift]
        editMenu.addItem(pastePlain)
        let overwrite = NSMenuItem(title: "Overwrite Mode",
                                   action: #selector(EditView.toggleOverwrite(_:)),
                                   keyEquivalent: "o")
        overwrite.keyEquivalentModifierMask = [.command, .option]
        editMenu.addItem(overwrite)
        editMenu.addItem(.separator())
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
        editMenu.addItem(.separator())
        let convert = NSMenuItem(title: "Convert Indentation", action: nil,
                                 keyEquivalent: "")
        let convertMenu = NSMenu(title: "Convert Indentation")
        convertMenu.addItem(NSMenuItem(
            title: "To Spaces",
            action: #selector(EditView.convertIndentToSpaces(_:)),
            keyEquivalent: ""))
        convertMenu.addItem(NSMenuItem(
            title: "To Tabs",
            action: #selector(EditView.convertIndentToTabs(_:)),
            keyEquivalent: ""))
        convert.submenu = convertMenu
        editMenu.addItem(convert)
        editMenu.addItem(NSMenuItem(
            title: "Trim Trailing Whitespace",
            action: #selector(EditView.trimTrailingWhitespace(_:)),
            keyEquivalent: ""))
        let deleteLine = NSMenuItem(
            title: "Delete Line",
            action: #selector(EditView.deleteLine(_:)),
            keyEquivalent: "k")
        deleteLine.keyEquivalentModifierMask = [.command, .shift]
        editMenu.addItem(deleteLine)
        editMenu.addItem(.separator())
        let find = fileMenuItem("Find…", #selector(showFindPanel(_:)), "f")
        editMenu.addItem(find)
        let findNext = fileMenuItem("Find Next", #selector(findNextAction(_:)), "g")
        editMenu.addItem(findNext)
        let findPrevious = fileMenuItem("Find Previous",
                                        #selector(findPreviousAction(_:)), "g")
        findPrevious.keyEquivalentModifierMask = [.command, .shift]
        editMenu.addItem(findPrevious)
        let replace = fileMenuItem("Replace…", #selector(showReplacePanel(_:)), "f")
        replace.keyEquivalentModifierMask = [.command, .option]
        editMenu.addItem(replace)
        let goToLine = fileMenuItem("Go to Line…",
                                    #selector(promptGoToLine(_:)), "l")
        editMenu.addItem(goToLine)
        editMenu.addItem(.separator())
        /* Problem navigation is menu-only: hardware F8/F6-class keys are
         * system actions on macOS (Music, Focus), the events never reach
         * the app. EditView.handleKey still honors NSF8 for keyboards
         * that deliver it. */
        editMenu.addItem(NSMenuItem(
            title: "Next Problem", action: #selector(EditView.nextProblem(_:)),
            keyEquivalent: ""))
        editMenu.addItem(NSMenuItem(
            title: "Previous Problem",
            action: #selector(EditView.previousProblem(_:)),
            keyEquivalent: ""))
        editMenu.addItem(NSMenuItem(
            title: "Next Undecodable Byte",
            action: #selector(EditView.nextUndecodable(_:)),
            keyEquivalent: ""))
        editMenu.addItem(NSMenuItem(
            title: "Previous Undecodable Byte",
            action: #selector(EditView.previousUndecodable(_:)),
            keyEquivalent: ""))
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
            /* A shortened path, not just the file name: same-named files
             * from different folders must be distinguishable; the hover
             * tooltip still shows the full path. */
            let item = NSMenuItem(title: PathBrief.brief(path, maxChars: 65),
                                  action: #selector(openRecent(_:)),
                                  keyEquivalent: "")
            item.target = self
            item.representedObject = path
            item.toolTip = path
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
