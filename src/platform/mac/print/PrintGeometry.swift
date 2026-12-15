import AppKit
import Bred4Core
import CoreGraphics
import Foundation

/* User print margins in millimetres: left/right and top/bottom, 0..50.
 * They inset the text area inside the imageable rect, so the paper margin
 * is the printer's hardware margin plus the setting. */
struct PrintMargins: Equatable {
    static let maxMM: Int32 = 50
    static let standard = PrintMargins(xMM: 20, yMM: 15)
    static let zero = PrintMargins(xMM: 0, yMM: 0)

    var xMM, yMM: Int32

    init(xMM: Int32, yMM: Int32) {
        self.xMM = Self.clamp(xMM)
        self.yMM = Self.clamp(yMM)
    }

    static func clamp(_ value: Int32) -> Int32 {
        min(max(value, 0), maxMM)
    }

    /* Field text to millimetres: blanks are ignored, digits clamp to
     * 0..maxMM, empty or unparsable text keeps `fallback`. */
    static func parseMM(_ text: String, fallback: Int32) -> Int32 {
        let trimmed = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return fallback }
        var value: Int64 = 0
        for scalar in trimmed.unicodeScalars {
            guard scalar.value >= 0x30, scalar.value <= 0x39 else {
                return fallback
            }
            value = min((value * 10) + Int64(scalar.value - 0x30),
                        Int64(maxMM))
        }
        return Int32(value)
    }
}

/* Printable page geometry in imageable-local units. AppKit places the
 * page view at the imageable top-left, so the origin here is the
 * imageable bottom-left and paper coordinates never enter pagination.
 * Units are 1/s points: GridMetrics rounds ascent/descent up at the
 * measuring scale, so s = 4 keeps lineH within ~0.25 pt of the natural
 * font metric while the painter scales the context back down. */
struct PrintPageGeometry {
    static let units: CGFloat = 4
    static let footerGapPoints: CGFloat = 6
    static let pointsPerMM: CGFloat = 72 / 25.4

    let paperW, paperH: CGFloat          /* points, log/fallback only */
    let imgW, imgH: CGFloat              /* imageable size, units     */
    let textW, textH: CGFloat            /* imageable minus margins   */
    let insetX, insetY: CGFloat          /* user margins, units       */
    let cellW, lineH, ascent, descent: CGFloat  /* units             */
    let footerGap: CGFloat               /* units                     */
    let margins: PrintMargins

    init(paper: CGSize, imageable: CGRect, metrics: GridMetrics,
         margins: PrintMargins = .zero) {
        let s = Self.units
        paperW = paper.width
        paperH = paper.height
        cellW = metrics.cellW
        lineH = metrics.lineH
        ascent = metrics.ascent
        descent = metrics.descent
        footerGap = Self.footerGapPoints * s
        self.margins = margins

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

        let insets = brd_print_margins_fit(
            Double(w), Double(h), Double(metrics.cellW / s),
            Double(metrics.lineH / s), Double(Self.footerGapPoints),
            Double(CGFloat(margins.xMM) * Self.pointsPerMM),
            Double(CGFloat(margins.yMM) * Self.pointsPerMM))
        insetX = CGFloat(insets.x) * s
        insetY = CGFloat(insets.y) * s
        imgW = w * s
        imgH = h * s
        textW = imgW - 2 * insetX
        textH = imgH - 2 * insetY
    }

    /* Single construction point from the AppKit print info. */
    static func make(info: NSPrintInfo, metrics: GridMetrics,
                     margins: PrintMargins) -> PrintPageGeometry {
        PrintPageGeometry(paper: info.paperSize,
                          imageable: info.imageablePageBounds,
                          metrics: metrics, margins: margins)
    }

    var columns: UInt32 { brdGeom(tabSize: 1).columns }

    var rowsPerPage: UInt32 { brdGeom(tabSize: 1).rows_per_page }

    /* brd_print_geom_fit floors in double and keeps the corrupt-printInfo
     * clamp (at least one cell, BRD_PRINT_FIT_MAX at most). */
    func brdGeom(tabSize: UInt32) -> BrdPrintGeom {
        brd_print_geom_fit(Double(textW), Double(textH), Double(cellW),
                           Double(lineH), Double(footerGap),
                           max(1, tabSize))
    }

    /* Diagnostics use the job's tab, the same one the layout measures
     * with, so the logged columns/rows match the real layout. */
    func description(tabSize: UInt32) -> String {
        let g = brdGeom(tabSize: tabSize)
        return String(format: "margins %d/%dmm img %.1fx%.1fpt "
                      + "inset %.1f/%.1fpt text %.1fx%.1fpt "
                      + "paper %.0fx%.0fpt columns %u rows %u tab %u",
                      margins.xMM, margins.yMM,
                      imgW / Self.units, imgH / Self.units,
                      insetX / Self.units, insetY / Self.units,
                      textW / Self.units, textH / Self.units,
                      paperW, paperH,
                      g.columns, g.rows_per_page, g.tab_size)
    }
}
