import Bred4Core
import CoreGraphics

/* Pixel-space layout shared by painting and hit-testing: physical
 * pixels, origin at the view's top-left corner, y down. Padding matches
 * the D2D renderer (PAD_LEFT_PX / PAD_TOP_PX); line numbers add a fixed
 * gutter that the text and the horizontal scroll never enter. */
enum EditGeometry {
    static let padLeft = GridMetrics.padLeftPx
    static let padTop = GridMetrics.padTopPx
    static let gutterRule: CGFloat = 1

    /* Scroll headroom past the last row/column, as on Windows. */
    static let scrollMarginRows = 3
    static let scrollMarginCells = 4

    /* Width of the line-number gutter: as many digit cells as the largest
     * row number needs, one spare digit cell, one cell of padding on each
     * side, and the separator rule. */
    static func gutterWidth(lineCount: Int, metrics: GridMetrics,
                            showLineNumbers: Bool) -> CGFloat {
        guard showLineNumbers else { return 0 }
        let digits = max(1, String(max(1, lineCount)).count) + 1
        return CGFloat(digits + 2) * metrics.digitW + gutterRule
    }

    static func textOrigin(gutter: CGFloat) -> CGFloat {
        gutter + padLeft
    }

    static func visibleRows(pxH: CGFloat, metrics: GridMetrics) -> Int {
        max(1, Int((pxH - padTop) / metrics.lineH))
    }

    static func visibleCells(pxW: CGFloat, gutter: CGFloat = 0,
                             metrics: GridMetrics) -> Int {
        max(1, Int((pxW - gutter - padLeft) / metrics.cellW))
    }

    /* `rows` is the total scroll extent: logical lines without wrap,
     * visual rows with it. */
    static func maxScrollV(rows: Int, visibleRows: Int) -> Int {
        let base = rows - visibleRows
        return base > 0 ? base + scrollMarginRows : 0
    }

    static func maxScrollH(maxCells: Int, visibleCells: Int) -> Int {
        let base = maxCells - visibleCells
        return base > 0 ? base + scrollMarginCells : 0
    }

    static func row(pxY: CGFloat, metrics: GridMetrics,
                    clamped: Bool = true) -> Int {
        let row = Int(((pxY - padTop) / metrics.lineH).rounded(.down))
        return clamped ? max(0, row) : row
    }

    static func cell(pxX: CGFloat, gutter: CGFloat = 0,
                     metrics: GridMetrics, clamped: Bool = true) -> Int {
        let cell = Int(((pxX - gutter - padLeft) / metrics.cellW).rounded(.down))
        return clamped ? max(0, cell) : cell
    }

    /* Caret rect in painter coordinates (y-up, origin at the bottom-left). */
    static func caretRect(row: Int, cell: Int, metrics: GridMetrics,
                          hScroll: Int, vScroll: Int, viewPxH: CGFloat,
                          width: CGFloat, gutter: CGFloat = 0) -> CGRect {
        let x = textOrigin(gutter: gutter)
            + (CGFloat(cell) - CGFloat(hScroll)) * metrics.cellW
        let top = padTop + (CGFloat(row) - CGFloat(vScroll)) * metrics.lineH
        return CGRect(x: x, y: viewPxH - top - metrics.lineH,
                      width: width, height: metrics.lineH)
    }

    /* Painter coordinates (y-up) to the flipped view's local points
     * (y-down), with pixels scaled back to points. */
    static func viewRect(fromPainter px: CGRect, viewPxH: CGFloat,
                         scale: CGFloat) -> CGRect {
        return CGRect(x: px.minX / scale,
                      y: (viewPxH - px.maxY) / scale,
                      width: px.width / scale, height: px.height / scale)
    }

    /* Selection rect of one row in painter coordinates; spans cells
     * cell0..cell1 of that screen row. Width may be zero. */
    static func selectionRect(row: Int, cell0: Int, cell1: Int,
                              metrics: GridMetrics, hScroll: Int,
                              viewPxH: CGFloat, screenRow: Int,
                              gutter: CGFloat = 0) -> CGRect {
        let origin = textOrigin(gutter: gutter)
        let x0 = origin + (CGFloat(cell0) - CGFloat(hScroll)) * metrics.cellW
        let x1 = origin + (CGFloat(cell1) - CGFloat(hScroll)) * metrics.cellW
        let top = padTop + CGFloat(screenRow) * metrics.lineH
        return CGRect(x: x0, y: viewPxH - top - metrics.lineH,
                      width: max(0, x1 - x0), height: metrics.lineH)
    }
}
