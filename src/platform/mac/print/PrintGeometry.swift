import Bred4Core
import CoreGraphics
import Foundation

/* Printable page geometry in imageable-local units. AppKit places the
 * page view at the imageable top-left, so the origin here is the
 * imageable bottom-left and paper coordinates never enter pagination.
 * Units are 1/s points: GridMetrics rounds ascent/descent up at the
 * measuring scale, so s = 4 keeps lineH within ~0.25 pt of the natural
 * font metric while the painter scales the context back down. */
struct PrintPageGeometry {
    static let units: CGFloat = 4
    static let footerGapPoints: CGFloat = 6

    let paperW, paperH: CGFloat          /* points, log/fallback only */
    let imgW, imgH: CGFloat              /* imageable size, units     */
    let cellW, lineH, ascent, descent: CGFloat  /* units             */
    let footerGap: CGFloat               /* units                     */

    init(paper: CGSize, imageable: CGRect, metrics: GridMetrics) {
        let s = Self.units
        paperW = paper.width
        paperH = paper.height
        cellW = metrics.cellW
        lineH = metrics.lineH
        ascent = metrics.ascent
        descent = metrics.descent
        footerGap = Self.footerGapPoints * s

        var w = imageable.width
        var h = imageable.height
        if !w.isFinite || !h.isFinite || w <= 0 || h <= 0 {
            w = paper.width
            h = paper.height
        } else {
            let x0 = max(0, imageable.minX)
            let y0 = max(0, imageable.minY)
            let x1 = min(paper.width, imageable.maxX)
            let y1 = min(paper.height, imageable.maxY)
            w = x1 - x0
            h = y1 - y0
            if !w.isFinite || !h.isFinite || w < 1 || h < 1 {
                w = paper.width
                h = paper.height
            }
        }
        imgW = w * s
        imgH = h * s
    }

    var columns: UInt32 { Self.cells(imgW / cellW) }

    var rowsPerPage: UInt32 {
        Self.cells((imgH - lineH - footerGap) / lineH)
    }

    func brdGeom(tabSize: UInt32) -> BrdPrintGeom {
        BrdPrintGeom(columns: columns, rows_per_page: rowsPerPage,
                     tab_size: max(1, tabSize))
    }

    var description: String {
        String(format: "img %.1fx%.1fpt paper %.0fx%.0fpt columns %u rows %u",
               imgW / Self.units, imgH / Self.units, paperW, paperH,
               columns, rowsPerPage)
    }

    /* Swift traps on NaN/inf/negative UInt32 casts; the grid needs at
     * least one cell, and the clamp keeps a corrupt printInfo bounded. */
    private static func cells(_ units: CGFloat) -> UInt32 {
        guard units.isFinite, units > 0 else { return 1 }
        let n = min(units.rounded(.down), 1_000_000)
        return n < 1 ? 1 : UInt32(n)
    }
}
