import AppKit
import Bred4Core

/* Owns the app-level print info (Page Setup writes here) and one active
 * sheet operation. The job owns the only snapshot; abort cancels the
 * sheet and frees the job, so a session that must not outlive its
 * document cannot keep the sheet busy forever. A late didRun only tears
 * down the session it belongs to. */
final class PrintController: NSObject {
    private let pageSetupInfo: NSPrintInfo
    private var active: (operation: NSPrintOperation, view: PrintView,
                         job: PrintJob)?

    override init() {
        pageSetupInfo = (NSPrintInfo.shared.copy() as? NSPrintInfo)
            ?? NSPrintInfo()
        super.init()
        Self.normalize(pageSetupInfo)
    }

    /* Fallback owner: when AppKit never calls didRun, deallocating the
     * controller still releases the job and its snapshot. */
    deinit {
        active?.job.destroy()
    }

    var isActive: Bool { active != nil }

    func pageSetup() {
        precondition(Thread.isMainThread, "PrintController is main-thread only")
        guard active == nil else { return }
        let response = NSPageLayout().runModal(with: pageSetupInfo)
        Self.normalize(pageSetupInfo)
        MacLog.event("print: page setup \(response)")
    }

    func printDocument(window: NSWindow, session: MacSession,
                       settings: SettingsStore?) {
        precondition(Thread.isMainThread, "PrintController is main-thread only")
        guard active == nil, let doc = session.doc,
              brd_doc_has_text(doc) else { return }
        let values = settings?.values ?? MacSettings()
        let style = BrdPrintStyle(syntax_colors: values.printSyntaxColors,
                                  page_numbers: values.printPageNumbers)
        let margins = PrintMargins(xMM: values.printMarginXmm,
                                   yMM: values.printMarginYmm)
        let job = PrintJob(doc: doc, fontName: "Menlo",
                           fontPt: CGFloat(values.fontPt), style: style,
                           margins: margins)
        job.onRelayout = { [weak job] geom, ms in
            let geometry = job?.geometry?.description(tabSize: geom.tab_size)
                ?? "columns \(geom.columns)x\(geom.rows_per_page)"
            MacLog.event("print: relayout \(geometry) "
                         + "ms=\(String(format: "%.1f", ms))")
        }
        let info = (pageSetupInfo.copy() as? NSPrintInfo) ?? pageSetupInfo
        Self.normalize(info)

        let started = CFAbsoluteTimeGetCurrent()
        guard job.update(geometry: geometry(for: info, job: job)),
              let g = job.geometry else {
            MacLog.event("print: layout failed")
            presentError("Could not prepare the document for printing.")
            job.destroy()
            return
        }
        if job.pageCount == 0 {
            MacLog.event("print: nothing to print")
            presentError("Nothing to print.")
            job.destroy()
            return
        }

        let s = PrintPageGeometry.units
        let view = PrintView(
            frame: NSRect(x: 0, y: 0, width: g.imgW / s,
                          height: g.imgH / s * CGFloat(job.pageCount)),
            job: job, printInfo: info)
        let operation = NSPrintOperation(view: view, printInfo: info)
        view.fallbackInfo = operation.printInfo
        /* The operation's printInfo is authoritative (AppKit may have
         * adjusted it); a failed relayout must not fall back to the
         * first geometry silently. */
        guard job.update(geometry: geometry(for: operation.printInfo, job: job)),
              let final = job.geometry, job.pageCount > 0 else {
            MacLog.event("print: layout failed for the operation geometry")
            presentError("Could not prepare the document for printing.")
            job.destroy()
            return
        }
        view.setFrameSize(NSSize(width: final.imgW / s,
                                 height: final.imgH / s * CGFloat(job.pageCount)))

        operation.canSpawnSeparateThread = false
        operation.showsPrintPanel = true
        operation.showsProgressPanel = true
        operation.jobTitle = session.displayName
        operation.printPanel.options.remove(.showsPrintSelection)

        let accessory = PrintAccessoryController(style: job.style,
                                                 margins: job.margins)
        accessory.onChange = { [weak self, weak operation] style, margins,
                               redraw in
            guard let self, let operation else { return }
            self.apply(style: style, margins: margins, redraw: redraw,
                       operation: operation, settings: settings)
        }
        operation.printPanel.addAccessoryController(accessory)

        /* Policy (REQUIREMENTS T16, ARCHITECTURE §13): the sheet prints
         * the snapshot taken when it opens; later edits neither print
         * nor cancel the job, so there is no version comparison. */
        MacLog.event("print: snapshot policy, edits after open are not printed")
        let ms = (CFAbsoluteTimeGetCurrent() - started) * 1000
        MacLog.event("print: start pages=\(job.pageCount) "
                     + "geometry=\(final.description(tabSize: job.tabSize)) "
                     + "ms=\(String(format: "%.1f", ms))")

        active = (operation, view, job)
        precondition(!operation.canSpawnSeparateThread,
                     "print sheet must stay on the main thread")
        operation.runModal(for: window, delegate: self,
                           didRun: #selector(printOperationDidRun(_:success:contextInfo:)),
                           contextInfo: nil)
    }

    /* The sheet must not outlive the session (quit, document replaced,
     * close). AppKit owns the sheet and offers no programmatic cancel,
     * so the job and the busy flag are dropped here: the view then
     * refuses to draw (sync fails), and a late didRun finds no active
     * session. */
    func abort() {
        precondition(Thread.isMainThread, "PrintController is main-thread only")
        guard let session = active else { return }
        MacLog.event("print: abort, dropping the sheet's job")
        active = nil
        session.job.destroy()
    }

    @objc private func printOperationDidRun(_ operation: NSPrintOperation,
                                            success: Bool,
                                            contextInfo: UnsafeMutableRawPointer?) {
        precondition(Thread.isMainThread, "PrintController is main-thread only")
        if let session = active, session.operation === operation {
            session.job.destroy()
            active = nil
        }
        MacLog.event("print: done success=\(success)")
    }

    private func apply(style: BrdPrintStyle, margins: PrintMargins,
                       redraw: Bool, operation: NSPrintOperation,
                       settings: SettingsStore?) {
        precondition(Thread.isMainThread, "PrintController is main-thread only")
        if let settings,
           settings.values.printSyntaxColors != style.syntax_colors
            || settings.values.printPageNumbers != style.page_numbers
            || settings.values.printMarginXmm != margins.xMM
            || settings.values.printMarginYmm != margins.yMM {
            settings.update {
                $0.printSyntaxColors = style.syntax_colors
                $0.printPageNumbers = style.page_numbers
                $0.printMarginXmm = margins.xMM
                $0.printMarginYmm = margins.yMM
            }
        }
        guard let session = active, session.operation === operation else {
            return
        }
        session.job.style = style
        session.job.margins = margins
        if redraw {
            if !session.view.sync() {
                MacLog.event("print: relayout failed after a margin change")
            }
            session.view.needsDisplay = true
        }
    }

    private func geometry(for info: NSPrintInfo,
                          job: PrintJob) -> PrintPageGeometry {
        let metrics = GridMetrics.make(fontName: job.fontName,
                                       size: job.fontPt,
                                       scale: PrintPageGeometry.units)
        return PrintPageGeometry.make(info: info, metrics: metrics,
                                      margins: job.margins)
    }

    private func presentError(_ message: String) {
        let alert = NSAlert()
        alert.alertStyle = .warning
        alert.messageText = message
        alert.addButton(withTitle: "OK")
        alert.runModal()
    }

    private static func normalize(_ info: NSPrintInfo) {
        info.topMargin = 0
        info.bottomMargin = 0
        info.leftMargin = 0
        info.rightMargin = 0
        info.isHorizontallyCentered = false
        info.isVerticallyCentered = false
        info.horizontalPagination = .clip
        info.verticalPagination = .clip
    }
}
