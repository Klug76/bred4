import AppKit

/* Window controller: one top-level window = one file (ARCHITECTURE §9);
 * the file path comes from argv[1] — dialogs arrive in M9.3. */
final class AppController: NSObject, NSApplicationDelegate, NSWindowDelegate {
    private var window: NSWindow?
    private var editView: EditView?

    func applicationDidFinishLaunching(_ notification: Notification) {
        buildMenu()
        let path = CommandLine.arguments.count > 1 ? CommandLine.arguments[1] : nil

        let rect = NSRect(x: 0, y: 0, width: 960, height: 640)
        let view = EditView(frame: rect, path: path)
        let win = NSWindow(contentRect: rect,
                           styleMask: [.titled, .closable, .miniaturizable, .resizable],
                           backing: .buffered, defer: false)
        win.title = path.map { ( $0 as NSString).lastPathComponent } ?? "bred4"
        win.contentView = view
        win.isReleasedWhenClosed = false
        win.delegate = self
        win.center()
        win.makeKeyAndOrderFront(nil)
        win.makeFirstResponder(view)

        window = win
        editView = view
        NSApp.activate(ignoringOtherApps: true)
    }

    func windowWillClose(_ notification: Notification) {
        editView?.shutDown()
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool {
        true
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
        NSApp.mainMenu = main
    }
}
