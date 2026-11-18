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
        var gutterText = CGColor(red: 0.62, green: 0.62, blue: 0.62, alpha: 1)
        var gutterActive = CGColor(red: 0.25, green: 0.25, blue: 0.25, alpha: 1)
        var gutterSeparator = CGColor(red: 0.88, green: 0.88, blue: 0.88, alpha: 1)
        var crosshair = CGColor(red: 0, green: 0, blue: 0, alpha: 0.05)

        static func dark() -> Theme {
            Theme(bg: CGColor(red: 0.12, green: 0.12, blue: 0.12, alpha: 1),
                  fg: CGColor(red: 0.83, green: 0.83, blue: 0.83, alpha: 1),
                  selection: CGColor(red: 0.15, green: 0.31, blue: 0.47, alpha: 1),
                  caret: CGColor(red: 0.90, green: 0.90, blue: 0.90, alpha: 1),
                  gutterText: CGColor(red: 0.45, green: 0.45, blue: 0.45, alpha: 1),
                  gutterActive: CGColor(red: 0.80, green: 0.80, blue: 0.80, alpha: 1),
                  gutterSeparator: CGColor(red: 0.24, green: 0.24, blue: 0.24, alpha: 1),
                  crosshair: CGColor(red: 1, green: 1, blue: 1, alpha: 0.06))
        }
    }

    /* screenRow: 0 = topmost visible row. Context is in physical pixels
     * (1 user unit = 1 px), y-up. Pass order follows ARCHITECTURE §6:
     * background, selection, crosshair, glyphs, gutter, caret. */
    static func draw(ctx: CGContext, metrics: GridMetrics,
                     hScroll: UInt32,
                     rows: [(screenRow: Int, data: RowDisplayData)],
                     theme: Theme, viewPxW: CGFloat, viewPxH: CGFloat,
                     selection: [CGRect] = [], caret: CGRect? = nil,
                     gutter: CGFloat = 0, firstRow: Int = 0,
                     visibleRows: Int = 0, lineCount: Int = 0,
                     caretRow: Int = -1, caretCell: Int = -1,
                     showCrosshair: Bool = false) {
        ctx.setFillColor(theme.bg)
        ctx.fill(CGRect(x: 0, y: 0, width: viewPxW, height: viewPxH))

        if !selection.isEmpty {
            ctx.setFillColor(theme.selection)
            for rect in selection { ctx.fill(rect) }
        }

        let textOrigin = EditGeometry.textOrigin(gutter: gutter)
        if showCrosshair {
            ctx.setFillColor(theme.crosshair)
            let areaTop = viewPxH - GridMetrics.padTopPx
            if caretRow >= firstRow && caretRow < firstRow + visibleRows {
                let rowTop = GridMetrics.padTopPx
                    + CGFloat(caretRow - firstRow) * metrics.lineH
                ctx.fill(CGRect(x: textOrigin,
                                y: viewPxH - rowTop - metrics.lineH,
                                width: max(0, viewPxW - textOrigin),
                                height: metrics.lineH))
            }
            let cellX = textOrigin
                + (CGFloat(caretCell) - CGFloat(hScroll)) * metrics.cellW
            if caretCell >= 0 && cellX + metrics.cellW > textOrigin {
                ctx.fill(CGRect(x: cellX, y: 0, width: metrics.cellW,
                                height: areaTop))
            }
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
                    textOrigin: textOrigin, data: data, baselineY: baselineY)
        }

        if gutter > 0 {
            drawGutter(ctx: ctx, metrics: metrics, theme: theme, gutter: gutter,
                       firstRow: firstRow, visibleRows: visibleRows,
                       lineCount: lineCount, caretRow: caretRow,
                       viewPxH: viewPxH)
        }

        if let caret = caret {
            ctx.setFillColor(theme.caret)
            ctx.fill(caret)
        }
    }

    /* Line numbers do not scroll horizontally: the gutter is fixed while
     * the text origin moves with hScroll. */
    private static func drawGutter(ctx: CGContext, metrics: GridMetrics,
                                   theme: Theme, gutter: CGFloat,
                                   firstRow: Int, visibleRows: Int,
                                   lineCount: Int, caretRow: Int,
                                   viewPxH: CGFloat) {
        ctx.setFillColor(theme.gutterSeparator)
        ctx.fill(CGRect(x: gutter - EditGeometry.gutterRule, y: 0,
                        width: EditGeometry.gutterRule, height: viewPxH))
        guard visibleRows > 0 else { return }
        let rightEdge = gutter - EditGeometry.gutterPad
        for screenRow in 0..<visibleRows {
            let row = firstRow + screenRow
            if row >= lineCount { break }
            let rowBottom = viewPxH - GridMetrics.padTopPx
                - CGFloat(screenRow + 1) * metrics.lineH
            drawNumber(ctx: ctx, metrics: metrics, value: row + 1,
                       rightEdge: rightEdge,
                       baselineY: rowBottom + metrics.descent,
                       color: row == caretRow ? theme.gutterActive
                                              : theme.gutterText)
        }
    }

    /* Digits are monospace, so each one advances by metrics.digitW and the
     * number is right-aligned against the gutter's padding. */
    private static func drawNumber(ctx: CGContext, metrics: GridMetrics,
                                   value: Int, rightEdge: CGFloat,
                                   baselineY: CGFloat, color: CGColor) {
        var u16 = Array(String(value).utf16)
        guard !u16.isEmpty else { return }
        var glyphs = [CGGlyph](repeating: 0, count: u16.count)
        guard CTFontGetGlyphsForCharacters(metrics.font, &u16, &glyphs,
                                           u16.count) else { return }
        var positions = [CGPoint](repeating: .zero, count: u16.count)
        for i in 0..<u16.count {
            positions[i] = CGPoint(
                x: rightEdge - CGFloat(u16.count - i) * metrics.digitW,
                y: baselineY)
        }
        ctx.setFillColor(color)
        glyphs.withUnsafeBufferPointer { gp in
            positions.withUnsafeBufferPointer { pp in
                CTFontDrawGlyphs(metrics.font, gp.baseAddress!, pp.baseAddress!,
                                 u16.count, ctx)
            }
        }
    }

    private static func drawRow(ctx: CGContext, metrics: GridMetrics,
                                hScroll: UInt32, textOrigin: CGFloat,
                                data: RowDisplayData, baselineY: CGFloat) {
        for c in data.clusters {
            let clusterX = textOrigin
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
