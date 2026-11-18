import Bred4Core
import CoreGraphics

/* Pixel-space layout shared by painting and hit-testing: physical
 * pixels, origin at the view's top-left corner, y down. Padding matches
 * the D2D renderer (PAD_LEFT_PX / PAD_TOP_PX). */
enum EditGeometry {
    static let padLeft = GridMetrics.padLeftPx
    static let padTop = GridMetrics.padTopPx

    /* Scroll headroom past the last row/column, as on Windows. */
    static let scrollMarginRows = 3
    static let scrollMarginCells = 4

    static func visibleRows(pxH: CGFloat, metrics: GridMetrics) -> Int {
        max(1, Int((pxH - padTop) / metrics.lineH))
    }

    static func visibleCells(pxW: CGFloat, metrics: GridMetrics) -> Int {
        max(1, Int((pxW - padLeft) / metrics.cellW))
    }

    static func maxScrollV(lineCount: Int, visibleRows: Int) -> Int {
        let base = lineCount - visibleRows
        return base > 0 ? base + scrollMarginRows : 0
    }

    static func maxScrollH(maxCells: Int, visibleCells: Int) -> Int {
        let base = maxCells - visibleCells
        return base > 0 ? base + scrollMarginCells : 0
    }

    static func row(pxY: CGFloat, metrics: GridMetrics) -> Int {
        max(0, Int(((pxY - padTop) / metrics.lineH).rounded(.down)))
    }

    static func cell(pxX: CGFloat, metrics: GridMetrics) -> Int {
        max(0, Int(((pxX - padLeft) / metrics.cellW).rounded(.down)))
    }

    /* Caret rect in painter coordinates (y-up, origin at the bottom-left). */
    static func caretRect(row: Int, cell: Int, metrics: GridMetrics,
                          hScroll: Int, vScroll: Int, viewPxH: CGFloat,
                          width: CGFloat) -> CGRect {
        let x = padLeft + (CGFloat(cell) - CGFloat(hScroll)) * metrics.cellW
        let top = padTop + (CGFloat(row) - CGFloat(vScroll)) * metrics.lineH
        return CGRect(x: x, y: viewPxH - top - metrics.lineH,
                      width: width, height: metrics.lineH)
    }

    /* Selection rect of one row in painter coordinates; spans cells
     * cell0..cell1 of that screen row. Width may be zero. */
    static func selectionRect(row: Int, cell0: Int, cell1: Int,
                              metrics: GridMetrics, hScroll: Int,
                              viewPxH: CGFloat, screenRow: Int) -> CGRect {
        let x0 = padLeft + (CGFloat(cell0) - CGFloat(hScroll)) * metrics.cellW
        let x1 = padLeft + (CGFloat(cell1) - CGFloat(hScroll)) * metrics.cellW
        let top = padTop + CGFloat(screenRow) * metrics.lineH
        return CGRect(x: x0, y: viewPxH - top - metrics.lineH,
                      width: max(0, x1 - x0), height: metrics.lineH)
    }
}
