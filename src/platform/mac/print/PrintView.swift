import AppKit
import Bred4Core

/* Printing view in imageable-local stripes: page 1 is the bottom stripe
 * (not flipped). AppKit asks knowsPageRange/rectForPage/draw for the
 * panel preview and the final job; every callback re-reads the current
 * operation printInfo so paper changes relayout from the snapshot. */
final class PrintView: NSView {
    private let job: PrintJob
    private let metrics: GridMetrics
    var fallbackInfo: NSPrintInfo
    private var pageGeometry: PrintPageGeometry?

    init(frame: NSRect, job: PrintJob, printInfo: NSPrintInfo) {
        self.job = job
        self.fallbackInfo = printInfo
        metrics = GridMetrics.make(fontName: job.fontName, size: job.fontPt,
                                   scale: PrintPageGeometry.units)
        super.init(frame: frame)
    }

    required init?(coder: NSCoder) {
        fatalError("PrintView is created programmatically")
    }

    override var isFlipped: Bool { false }

    @discardableResult
    func sync() -> Bool {
        precondition(Thread.isMainThread, "PrintView is main-thread only")
        let info = NSPrintOperation.current?.printInfo ?? fallbackInfo
        let g = PrintPageGeometry.make(info: info, metrics: metrics,
                                      margins: job.margins)
        guard job.update(geometry: g) else { return false }
        pageGeometry = g
        let size = NSSize(width: g.imgW / PrintPageGeometry.units,
                          height: g.imgH / PrintPageGeometry.units
                              * CGFloat(max(1, job.pageCount)))
        if frame.size != size {
            setFrameSize(size)
        }
        if job.pageCount > 0, !job.footerSkipLogged,
           PrintPainter.footerWidth(fontName: job.fontName, fontPt: job.fontPt,
                                    page: job.pageCount,
                                    totalPages: job.pageCount) > g.textW {
            job.footerSkipLogged = true
            MacLog.event("print: footer wider than the text area, skipped")
        }
        return job.pageCount > 0
    }

    override func knowsPageRange(_ range: NSRangePointer) -> Bool {
        guard sync() else { return false }
        range.pointee = NSRange(location: 1, length: Int(job.pageCount))
        return true
    }

    override func rectForPage(_ page: Int) -> NSRect {
        guard sync(), let g = pageGeometry else { return .zero }
        let count = max(1, Int(job.pageCount))
        let n = min(max(page, 1), count)
        let s = PrintPageGeometry.units
        return NSRect(x: 0, y: CGFloat(n - 1) * g.imgH / s,
                      width: g.imgW / s, height: g.imgH / s)
    }

    override func draw(_ dirtyRect: NSRect) {
        guard sync(), let g = pageGeometry, let layout = job.layout,
              dirtyRect.height > 0 else { return }
        let s = PrintPageGeometry.units
        let pageH = g.imgH / s
        guard pageH > 0 else { return }
        let total = Int(job.pageCount)
        let first = max(1, Int((dirtyRect.minY / pageH).rounded(.down)) + 1)
        let last = min(total, Int((dirtyRect.maxY / pageH).rounded(.up)))
        guard first <= last else { return }
        guard let ctx = NSGraphicsContext.current?.cgContext else { return }

        let color = job.style.syntax_colors
        for page in first...last {
            ctx.saveGState()
            ctx.scaleBy(x: 1 / s, y: 1 / s)
            ctx.translateBy(x: 0, y: CGFloat(page - 1) * g.imgH)
            var spans: UnsafeMutablePointer<BrdPrintSpanStyle>? = nil
            var spanCount: UInt32 = 0
            if color {
                let cached = job.pageSpans(UInt64(page))
                spans = cached.spans
                spanCount = cached.count
            }
            PrintPainter.drawPage(ctx: ctx, context: .init(
                layout: layout, page: UInt64(page),
                totalPages: job.pageCount, geometry: g,
                style: job.style, fontName: job.fontName, fontPt: job.fontPt,
                spans: spans, spanCount: spanCount))
            ctx.restoreGState()
        }
    }
}
