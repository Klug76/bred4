import Bred4Core
import CoreText
import CoreGraphics
import Foundation

/* CoreText row painter — the CoreText port of the d2d_two_lines1 recipe.
 * Cluster origins come from the core cluster map (grid truth); GB11
 * chains draw per component (comp_cells/comp_u16), like the D2D
 * renderer. Intra-unit glyphs keep natural advances with the first-glyph
 * adjustment so the unit fills its cell box. Draws into any CGContext. */
enum RowPainter {
    struct Theme {
        var bg = CGColor(red: 1, green: 1, blue: 1, alpha: 1)
        var fg = CGColor(red: 0.12, green: 0.12, blue: 0.12, alpha: 1)
    }

    /* screenRow: 0 = topmost visible row. Context is in physical pixels
     * (1 user unit = 1 px), y-up. */
    static func draw(ctx: CGContext, metrics: GridMetrics,
                     hScroll: UInt32,
                     rows: [(screenRow: Int, data: RowDisplayData)],
                     theme: Theme, viewPxW: CGFloat, viewPxH: CGFloat) {
        ctx.setFillColor(theme.bg)
        ctx.fill(CGRect(x: 0, y: 0, width: viewPxW, height: viewPxH))
        ctx.setFillColor(theme.fg)

        for (screenRow, data) in rows {
            guard !data.u16.isEmpty else { continue }
            let rowBottom = viewPxH - CGFloat(screenRow + 1) * metrics.lineH
            /* Baseline sits a descent above the row's bottom edge so
             * ascenders stay inside the row box (y-up space). */
            let baselineY = rowBottom + metrics.descent
            drawRow(ctx: ctx, metrics: metrics, hScroll: hScroll,
                    data: data, baselineY: baselineY)
        }
    }

    private static func drawRow(ctx: CGContext, metrics: GridMetrics,
                                hScroll: UInt32, data: RowDisplayData,
                                baselineY: CGFloat) {
        for c in data.clusters {
            let clusterX = (CGFloat(c.firstCell) - CGFloat(hScroll)) * metrics.cellW
            if c.compCells.count > 1 {
                var u16Base = Int(c.u16Off)
                var cellBase = 0
                for k in 0..<c.compCells.count {
                    let len = Int(c.compU16[k])
                    guard len > 0 else { continue }
                    let cells = max(Int(c.compCells[k]), 1)
                    drawUnit(ctx: ctx, metrics: metrics,
                             u16: Array(data.u16[u16Base..<u16Base + len]),
                             x: clusterX + CGFloat(cellBase) * metrics.cellW,
                             boxW: CGFloat(cells) * metrics.cellW,
                             baselineY: baselineY)
                    u16Base += len
                    cellBase += cells
                }
            } else {
                drawUnit(ctx: ctx, metrics: metrics,
                         u16: Array(data.u16[Int(c.u16Off)..<Int(c.u16Off) + Int(c.u16Len)]),
                         x: clusterX,
                         boxW: CGFloat(c.cells) * metrics.cellW,
                         baselineY: baselineY)
            }
        }
    }

    /* One cluster (or GB11 component): shape its UTF-16 as its own line
     * so font fallback picks one glyph set for the unit; the first glyph
     * lands at x, trailing glyphs fill the box with suffix sums. */
    private static func drawUnit(ctx: CGContext, metrics: GridMetrics,
                                 u16: [UniChar], x: CGFloat, boxW: CGFloat,
                                 baselineY: CGFloat) {
        guard !u16.isEmpty else { return }
        let cfStr = u16.withUnsafeBufferPointer { bp -> CFString in
            CFStringCreateWithCharacters(nil, bp.baseAddress, u16.count)
        }
        let attrs = [kCTFontAttributeName: metrics.font] as CFDictionary
        guard let attrStr = CFAttributedStringCreate(nil, cfStr, attrs) else { return }
        let line = CTLineCreateWithAttributedString(attrStr)

        for run in CTLineGetGlyphRuns(line) as! [CTRun] {
            let n = CTRunGetGlyphCount(run)
            guard n > 0 else { continue }
            let range = CFRange(location: 0, length: n)
            var glyphs = [CGGlyph](repeating: 0, count: n)
            CTRunGetGlyphs(run, range, &glyphs)
            var advances = [CGSize](repeating: .zero, count: n)
            CTRunGetAdvances(run, range, &advances)

            var positions = [CGPoint](repeating: .zero, count: n)
            positions[0] = CGPoint(x: x, y: baselineY)
            if n > 1 {
                var suffix: CGFloat = 0
                for i in (1..<n).reversed() {
                    suffix += advances[i].width
                    positions[i] = CGPoint(x: x + boxW - suffix, y: baselineY)
                }
            }
            let ctFont = (CTRunGetAttributes(run) as NSDictionary)[kCTFontAttributeName] as! CTFont
            glyphs.withUnsafeBufferPointer { gp in
                positions.withUnsafeBufferPointer { pp in
                    CTFontDrawGlyphs(ctFont, gp.baseAddress!, pp.baseAddress!, n, ctx)
                }
            }
        }
    }
}
