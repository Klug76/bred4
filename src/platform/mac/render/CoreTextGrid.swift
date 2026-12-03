import Bred4Core
import CoreText
import CoreGraphics
import Foundation

/* Shared CoreText cluster drawing for the screen and print painters.
 * Cluster origins come from the core cluster map (grid truth); a GB11
 * chain draws per component inside the cluster box. The context is y-up;
 * the caller supplies the row base (`cellBase`) and horizontal offset. */
enum CoreTextGrid {
    static func drawClusters(ctx: CGContext, metrics: GridMetrics,
                             u16: [UniChar],
                             clusters: [RowDisplayData.Cluster],
                             styles: [UInt8],
                             originX: CGFloat, baselineY: CGFloat,
                             cellBase: UInt32,
                             compCellOffset: UInt32 = 0,
                             hScroll: UInt32,
                             clipEndCell: UInt32,
                             colorForStyle: (Int) -> CGColor) {
        var lastStyle = -1
        for (index, c) in clusters.enumerated() {
            if c.firstCell >= clipEndCell { break }
            let style = index < styles.count ? Int(styles[index]) : 0
            if style != lastStyle {
                ctx.setFillColor(colorForStyle(style))
                lastStyle = style
            }
            let clusterX = originX
                + (CGFloat(c.firstCell) - CGFloat(cellBase)
                   - CGFloat(hScroll)) * metrics.cellW
            if c.compCells.count > 1 {
                var u16Base = Int(c.u16Off)
                var cell = Int(compCellOffset)
                for k in 0..<c.compCells.count {
                    let len = Int(c.compU16[k])
                    let cells = max(Int(c.compCells[k]), 1)
                    if len > 0 {
                        drawUnit(ctx: ctx, metrics: metrics,
                                 u16: Array(u16[u16Base..<u16Base + len]),
                                 x: clusterX + CGFloat(cell) * metrics.cellW,
                                 boxW: CGFloat(cells) * metrics.cellW,
                                 baselineY: baselineY)
                        u16Base += len
                    }
                    cell += cells
                }
            } else {
                drawUnit(ctx: ctx, metrics: metrics,
                         u16: Array(u16[Int(c.u16Off)..<Int(c.u16Off) + Int(c.u16Len)]),
                         x: clusterX,
                         boxW: CGFloat(c.cells) * metrics.cellW,
                         baselineY: baselineY)
            }
        }
    }

    /* One cluster (or GB11 component): shape its UTF-16 as its own line
     * so font fallback picks one glyph set for the unit; the first glyph
     * lands at x, trailing glyphs fill the box with suffix sums. Fallback
     * may split the unit into several runs: glyphs are flattened across
     * runs and positioned as one sequence, then drawn per run. */
    static func drawUnit(ctx: CGContext, metrics: GridMetrics,
                         u16: [UniChar], x: CGFloat, boxW: CGFloat,
                         baselineY: CGFloat) {
        guard !u16.isEmpty else { return }
        let cfStr = u16.withUnsafeBufferPointer { bp -> CFString in
            CFStringCreateWithCharacters(nil, bp.baseAddress, u16.count)
        }
        let attrs = [kCTFontAttributeName: metrics.font] as CFDictionary
        guard let attrStr = CFAttributedStringCreate(nil, cfStr, attrs) else { return }
        let line = CTLineCreateWithAttributedString(attrStr)

        var glyphs: [CGGlyph] = []
        var advances: [CGSize] = []
        var runs: [(font: CTFont, start: Int, count: Int)] = []
        for run in CTLineGetGlyphRuns(line) as! [CTRun] {
            let n = CTRunGetGlyphCount(run)
            guard n > 0 else { continue }
            let range = CFRange(location: 0, length: n)
            var g = [CGGlyph](repeating: 0, count: n)
            var a = [CGSize](repeating: .zero, count: n)
            CTRunGetGlyphs(run, range, &g)
            CTRunGetAdvances(run, range, &a)
            let attrs = CTRunGetAttributes(run) as NSDictionary
            let font = attrs[kCTFontAttributeName] as! CTFont
            runs.append((font, glyphs.count, n))
            glyphs.append(contentsOf: g)
            advances.append(contentsOf: a)
        }
        let total = glyphs.count
        guard total > 0 else { return }

        var positions = [CGPoint](repeating: .zero, count: total)
        positions[0] = CGPoint(x: x, y: baselineY)
        if total > 1 {
            var suffix: CGFloat = 0
            for i in (1..<total).reversed() {
                suffix += advances[i].width
                positions[i] = CGPoint(x: x + boxW - suffix, y: baselineY)
            }
        }
        for run in runs {
            let slice = run.start..<(run.start + run.count)
            ctx.textMatrix = .identity
            ctx.textPosition = .zero
            glyphs[slice].withUnsafeBufferPointer { gp in
                positions[slice].withUnsafeBufferPointer { pp in
                    CTFontDrawGlyphs(run.font, gp.baseAddress!, pp.baseAddress!,
                                     run.count, ctx)
                }
            }
        }
    }
}
