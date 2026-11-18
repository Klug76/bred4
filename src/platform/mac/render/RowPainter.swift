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
        var selection = CGColor(red: 0.70, green: 0.80, blue: 0.98, alpha: 1)
        var caret = CGColor(red: 0.05, green: 0.05, blue: 0.05, alpha: 1)
    }

    /* screenRow: 0 = topmost visible row. Context is in physical pixels
     * (1 user unit = 1 px), y-up. Pass order follows ARCHITECTURE §6:
     * background, selection, glyphs, caret. */
    static func draw(ctx: CGContext, metrics: GridMetrics,
                     hScroll: UInt32,
                     rows: [(screenRow: Int, data: RowDisplayData)],
                     theme: Theme, viewPxW: CGFloat, viewPxH: CGFloat,
                     selection: [CGRect] = [], caret: CGRect? = nil) {
        ctx.setFillColor(theme.bg)
        ctx.fill(CGRect(x: 0, y: 0, width: viewPxW, height: viewPxH))

        if !selection.isEmpty {
            ctx.setFillColor(theme.selection)
            for rect in selection { ctx.fill(rect) }
        }
        ctx.setFillColor(theme.fg)

        for (screenRow, data) in rows {
            guard !data.u16.isEmpty else { continue }
            let rowBottom = viewPxH - GridMetrics.padTopPx
                - CGFloat(screenRow + 1) * metrics.lineH
            /* Baseline sits a descent above the row's bottom edge so
             * ascenders stay inside the row box (y-up space). */
            let baselineY = rowBottom + metrics.descent
            drawRow(ctx: ctx, metrics: metrics, hScroll: hScroll,
                    data: data, baselineY: baselineY)
        }

        if let caret = caret {
            ctx.setFillColor(theme.caret)
            ctx.fill(caret)
        }
    }

    private static func drawRow(ctx: CGContext, metrics: GridMetrics,
                                hScroll: UInt32, data: RowDisplayData,
                                baselineY: CGFloat) {
        for c in data.clusters {
            let clusterX = GridMetrics.padLeftPx
                + (CGFloat(c.firstCell) - CGFloat(hScroll)) * metrics.cellW
            if c.compCells.count > 1 {
                var u16Base = Int(c.u16Off)
                var cellBase = 0
                for k in 0..<c.compCells.count {
                    let len = Int(c.compU16[k])
                    let cells = max(Int(c.compCells[k]), 1)
                    if len > 0 {
                        drawUnit(ctx: ctx, metrics: metrics,
                                 u16: Array(data.u16[u16Base..<u16Base + len]),
                                 x: clusterX + CGFloat(cellBase) * metrics.cellW,
                                 boxW: CGFloat(cells) * metrics.cellW,
                                 baselineY: baselineY)
                        u16Base += len
                    }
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
     * lands at x, trailing glyphs fill the box with suffix sums. Fallback
     * may split the unit into several runs: glyphs are flattened across
     * runs and positioned as one sequence, then drawn per run. */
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
            glyphs[slice].withUnsafeBufferPointer { gp in
                positions[slice].withUnsafeBufferPointer { pp in
                    CTFontDrawGlyphs(run.font, gp.baseAddress!, pp.baseAddress!,
                                     run.count, ctx)
                }
            }
        }
    }
}
