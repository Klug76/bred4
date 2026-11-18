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
        /* A failed or empty load still yields an editable empty document. */
        let loaded = path.flatMap { DocLoader.load(path: $0) } ?? DocLoader.createEmpty()
        pool = loaded?.pool
        file = loaded?.file
        doc = loaded?.doc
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
        /* One user unit is one physical pixel past this scale, so the
         * flip pivots on pxH — not on the height in points. */
        ctx.scaleBy(x: 1 / scale, y: 1 / scale)
        ctx.translateBy(x: 0, y: pxH)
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
        var dx = event.scrollingDeltaX
        var dy = event.scrollingDeltaY
        /* Shift turns a vertical wheel into horizontal scrolling (Windows
         * habit); a trackpad's own horizontal delta always works. */
        if event.modifierFlags.contains(.shift) && dx == 0 {
            swap(&dx, &dy)
        }
        let precise = event.hasPreciseScrollingDeltas
        if dx != 0 {
            hScrollF -= precise ? dx * backingScale / metrics.cellW : dx * 3
        }
        if dy != 0 {
            vScrollF -= precise ? dy * backingScale / metrics.lineH : dy * 3
        }
        clampScroll()
        needsDisplay = true
    }

    override func setFrameSize(_ newSize: NSSize) {
        super.setFrameSize(newSize)
        clampScroll()
    }

    private var backingScale: CGFloat { window?.backingScaleFactor ?? 2 }

    /* Keep both scroll offsets inside the document; called after the wheel,
     * a resize and every caret reveal. */
    private func clampScroll() {
        guard let doc = doc else { return }
        let lineCount = Int(doc.pointee.line_count)
        let visibleRows = max(1, Int(bounds.height * backingScale / metrics.lineH))
        let visibleCells = max(1, Int(bounds.width * backingScale / metrics.cellW))
        let maxV = max(0, lineCount - visibleRows)
        let maxH = max(0, Int(doc.pointee.max_cells) - visibleCells)
        vScrollF = min(max(0, vScrollF), CGFloat(maxV))
        hScrollF = min(max(0, hScrollF), CGFloat(maxH))
        vScroll = UInt32(vScrollF.rounded(.down))
        hScroll = UInt32(hScrollF.rounded(.down))
    }
}
