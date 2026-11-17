import Bred4Core
import CoreText
import CoreGraphics
import Foundation

/* CoreText row painter: one CTLine per cluster-aligned row slice, glyphs
 * repositioned on the grid — the CoreText port of the d2d_two_lines1
 * recipe. Cluster origins come from the core cluster map (grid truth);
 * intra-cluster glyphs keep natural advances with the first-glyph
 * adjustment so the cluster fills exactly cells*cell_w. Draws into any
 * CGContext (view or offscreen PNG dump). */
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
                    data: data, baselineY: baselineY, theme: theme)
        }
    }

    private static func drawRow(ctx: CGContext, metrics: GridMetrics,
                                hScroll: UInt32, data: RowDisplayData,
                                baselineY: CGFloat, theme: Theme) {
        let cfStr = data.u16.withUnsafeBufferPointer { bp -> CFString in
            CFStringCreateWithCharacters(nil, bp.baseAddress, data.u16.count)
        }
        let attrs = [kCTFontAttributeName: metrics.font] as CFDictionary
        guard let attrStr = CFAttributedStringCreate(nil, cfStr, attrs) else { return }
        let line = CTLineCreateWithAttributedString(attrStr)

        let runs = CTLineGetGlyphRuns(line) as! [CTRun]
        var clusterIdx = 0

        for run in runs {
            let n = CTRunGetGlyphCount(run)
            guard n > 0 else { continue }
            let range = CFRange(location: 0, length: n)
            var glyphs = [CGGlyph](repeating: 0, count: n)
            CTRunGetGlyphs(run, range, &glyphs)
            var advances = [CGSize](repeating: .zero, count: n)
            CTRunGetAdvances(run, range, &advances)
            var indices = [CFIndex](repeating: 0, count: n)
            CTRunGetStringIndices(run, range, &indices)
            let positions = runPositions(run, n, advances, indices,
                                         &clusterIdx, metrics, hScroll,
                                         data, baselineY)
            let ctFont = (CTRunGetAttributes(run) as NSDictionary)[kCTFontAttributeName] as! CTFont
            glyphs.withUnsafeBufferPointer { gp in
                positions.withUnsafeBufferPointer { pp in
                    CTFontDrawGlyphs(ctFont, gp.baseAddress!, pp.baseAddress!, n, ctx)
                }
            }
        }
    }

    private static func runPositions(_ run: CTRun, _ n: Int,
                                     _ advances: [CGSize], _ indices: [CFIndex],
                                     _ clusterIdx: inout Int,
                                     _ metrics: GridMetrics, _ hScroll: UInt32,
                                     _ data: RowDisplayData,
                                     _ baselineY: CGFloat) -> [CGPoint] {
        var positions = [CGPoint](repeating: .zero, count: n)
        var cur: RowDisplayData.Cluster? = nil
        var clusterX: CGFloat = 0

        var i = 0
        while i < n {
            let u16i = UInt32(indices[i])
            while clusterIdx < data.clusters.count {
                let c = data.clusters[clusterIdx]
                if u16i >= c.u16Off + UInt32(c.u16Len) {
                    clusterIdx += 1
                    cur = nil
                } else {
                    break
                }
            }
            guard clusterIdx < data.clusters.count else { i += 1; continue }
            let c = data.clusters[clusterIdx]
            if cur == nil || u16i == c.u16Off {
                cur = c
                clusterX = (CGFloat(c.firstCell) - CGFloat(hScroll)) * metrics.cellW
            }
            guard u16i >= c.u16Off else { i += 1; continue }

            // Contiguous glyphs of this cluster inside this run.
            var j = i
            while j < n, UInt32(indices[j]) < c.u16Off + UInt32(c.u16Len) { j += 1 }
            let k = j - i
            positions[i] = CGPoint(x: clusterX, y: baselineY)
            if k > 1 {
                var suffix: CGFloat = 0
                for t in (i + 1..<j).reversed() {
                    suffix += advances[t].width
                    positions[t] = CGPoint(x: clusterX + CGFloat(c.cells) * metrics.cellW - suffix,
                                           y: baselineY)
                }
            }
            i = j
        }
        return positions
    }
}
