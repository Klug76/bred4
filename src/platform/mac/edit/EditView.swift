import Bred4Core
import AppKit
import CoreText
import CoreGraphics
import Foundation

/* The edit control: owns the pool/doc pair, scroll state and painting.
 * M9.1 scope: draw the file, wheel scrolling (Shift = horizontal in
 * cells), resize. No caret, no input, no wrap (M9.2+). */
final class EditView: NSView {
    /* FloPool is an opaque C struct — Swift imports it as OpaquePointer. */
    private var pool: OpaquePointer?
    private var file: UnsafeMutablePointer<BrdFile>?
    private var doc: UnsafeMutablePointer<BrdDoc>?
    private var metrics: GridMetrics
    private let theme = RowPainter.Theme()

    /* vScroll — first visible row, hScroll — first visible cell. */
    private var vScroll: UInt32 = 0
    private var hScroll: UInt32 = 0
    private var vScrollF: CGFloat = 0
    private var hScrollF: CGFloat = 0

    init(frame: NSRect, path: String?) {
        metrics = GridMetrics.make(size: 13, scale: 2)
        super.init(frame: frame)
        wantsLayer = true
        if let path = path {
            let loaded = DocLoader.load(path: path)
            pool = loaded?.pool
            file = loaded?.file
            doc = loaded?.doc
        } else {
            pool = flo_pool_create(512, posix_vmem_ops())
            if let pool = pool {
                doc = brd_doc_new(pool)
            }
        }
    }

    required init?(coder: NSCoder) { fatalError("not supported") }

    func shutDown() {
        if let doc = doc { brd_doc_close(doc) }
        if let file = file { brd_file_close(file) }
        if let pool = pool { flo_pool_destroy(pool) }
        doc = nil
        file = nil
        pool = nil
    }

    override var isFlipped: Bool { true }

    override func viewDidChangeBackingProperties() {
        super.viewDidChangeBackingProperties()
        let scale = window?.backingScaleFactor ?? 2
        metrics = GridMetrics.make(size: 13, scale: scale)
        needsDisplay = true
    }

    override func draw(_ dirtyRect: NSRect) {
        guard let ctx = NSGraphicsContext.current?.cgContext else { return }
        let scale = window?.backingScaleFactor ?? 2
        let pxW = bounds.width * scale
        let pxH = bounds.height * scale

        ctx.saveGState()
        ctx.scaleBy(x: 1 / scale, y: 1 / scale)
        ctx.translateBy(x: 0, y: bounds.height)
        ctx.scaleBy(x: 1, y: -1)

        let lineCount = doc.map { Int($0.pointee.line_count) } ?? 0
        let visibleRows = max(0, Int(pxH / metrics.lineH))
        let first = Int(vScroll)
        let last = min(lineCount, first + visibleRows)

        var rows: [(screenRow: Int, data: RowDisplayData)] = []
        rows.reserveCapacity(visibleRows)
        let spanCells = UInt32(pxW / metrics.cellW) + 2
        for row in first..<last {
            if let data = doc.flatMap({ RowSource.fetch(doc: $0, row: row,
                                                         firstCell: hScroll,
                                                         spanCells: spanCells) }) {
                rows.append((screenRow: row - first, data: data))
            }
        }
        RowPainter.draw(ctx: ctx, metrics: metrics, hScroll: hScroll,
                        rows: rows, theme: theme,
                        viewPxW: pxW, viewPxH: pxH)
        ctx.restoreGState()
    }

    override func scrollWheel(with event: NSEvent) {
        let scale = window?.backingScaleFactor ?? 2
        let lineCount = doc.map { Int($0.pointee.line_count) } ?? 0
        let visibleRows = max(1, Int(bounds.height * scale / metrics.lineH))
        let visibleCells = max(1, Int(bounds.width * scale / metrics.cellW))
        let maxCells = doc.map { $0.pointee.max_cells } ?? 0

        if event.modifierFlags.contains(.shift) && event.deltaX != 0 {
            hScrollF = event.hasPreciseScrollingDeltas
                ? hScrollF - event.deltaX * scale / metrics.cellW
                : hScrollF - event.deltaX * 3
        } else {
            vScrollF = event.hasPreciseScrollingDeltas
                ? vScrollF - event.deltaY * scale / metrics.lineH
                : vScrollF - event.deltaY * 3
        }

        vScroll = clamp(UInt32(max(0, vScrollF.rounded(.down))),
                        max: UInt32(max(0, lineCount - visibleRows)))
        hScroll = clamp(UInt32(max(0, hScrollF.rounded(.down))),
                        max: maxCells > UInt32(visibleCells)
                            ? maxCells - UInt32(visibleCells) : 0)
        needsDisplay = true
    }

    private func clamp(_ value: UInt32, max: UInt32) -> UInt32 {
        value > max ? max : value
    }
}
