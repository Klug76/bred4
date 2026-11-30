import Bred4Core
import CoreText
import CoreGraphics
import Foundation

/* CoreText row painter — the CoreText port of the d2d_two_lines1 recipe.
 * Cluster origins come from the core cluster map (grid truth); GB11
 * chains draw per component (comp_cells/comp_u16), like the D2D
 * renderer. Intra-unit glyphs keep natural advances with the first-glyph
 * adjustment so the unit fills its cell box. Draws into any CGContext.
 *
 * The context is in physical pixels (1 user unit = 1 px), y-up. Pass
 * order follows ARCHITECTURE §6: background, selection, crosshair,
 * glyphs, gutter, caret. Text-area layers are clipped to the right of
 * the gutter so a horizontally scrolled selection or caret never tints
 * the line numbers. */
enum RowPainter {
    struct Theme {
        var bg = CGColor(red: 1, green: 1, blue: 1, alpha: 1)
        var fg = CGColor(red: 0.12, green: 0.12, blue: 0.12, alpha: 1)
        var selection = CGColor(red: 0.70, green: 0.80, blue: 0.98, alpha: 1)
        var caret = CGColor(red: 0.05, green: 0.05, blue: 0.05, alpha: 1)
        var caretBlock = CGColor(red: 0.05, green: 0.05, blue: 0.05, alpha: 0.45)
        var gutterText = CGColor(red: 0.62, green: 0.62, blue: 0.62, alpha: 1)
        var gutterActive = CGColor(red: 0.25, green: 0.25, blue: 0.25, alpha: 1)
        var gutterSeparator = CGColor(red: 0.88, green: 0.88, blue: 0.88, alpha: 1)
        var crosshair = CGColor(red: 0, green: 0, blue: 0, alpha: 0.05)
        var findMatch = CGColor(red: 1.0, green: 0.93, blue: 0.55, alpha: 1)
        var findCurrent = CGColor(red: 1.0, green: 0.70, blue: 0.25, alpha: 1)
        var bracket = CGColor(red: 0.80, green: 0.88, blue: 0.98, alpha: 1)
        var error = CGColor(red: 0.804, green: 0.192, blue: 0.192, alpha: 1)
        /* Indexed by BrdLexKind: comment, string, keyword, number, const,
         * type, function, variable, punct, operator, preproc, tag, attr,
         * markup, invalid. */
        var syntax: [CGColor] = [
            CGColor(red: 0.00, green: 0.50, blue: 0.00, alpha: 1),
            CGColor(red: 0.64, green: 0.08, blue: 0.08, alpha: 1),
            CGColor(red: 0.00, green: 0.00, blue: 0.80, alpha: 1),
            CGColor(red: 0.00, green: 0.50, blue: 0.50, alpha: 1),
            CGColor(red: 0.35, green: 0.10, blue: 0.60, alpha: 1),
            CGColor(red: 0.00, green: 0.45, blue: 0.60, alpha: 1),
            CGColor(red: 0.55, green: 0.35, blue: 0.00, alpha: 1),
            CGColor(red: 0.25, green: 0.25, blue: 0.55, alpha: 1),
            CGColor(red: 0.38, green: 0.38, blue: 0.38, alpha: 1),
            CGColor(red: 0.38, green: 0.38, blue: 0.38, alpha: 1),
            CGColor(red: 0.50, green: 0.25, blue: 0.50, alpha: 1),
            CGColor(red: 0.45, green: 0.10, blue: 0.10, alpha: 1),
            CGColor(red: 0.55, green: 0.25, blue: 0.05, alpha: 1),
            CGColor(red: 0.42, green: 0.42, blue: 0.42, alpha: 1),
            CGColor(red: 0.804, green: 0.192, blue: 0.192, alpha: 1),
        ]

        static func dark() -> Theme {
            Theme(bg: CGColor(red: 0.12, green: 0.12, blue: 0.12, alpha: 1),
                  fg: CGColor(red: 0.83, green: 0.83, blue: 0.83, alpha: 1),
                  selection: CGColor(red: 0.15, green: 0.31, blue: 0.47, alpha: 1),
                  caret: CGColor(red: 0.90, green: 0.90, blue: 0.90, alpha: 1),
                  caretBlock: CGColor(red: 0.90, green: 0.90, blue: 0.90, alpha: 0.45),
                  gutterText: CGColor(red: 0.45, green: 0.45, blue: 0.45, alpha: 1),
                  gutterActive: CGColor(red: 0.80, green: 0.80, blue: 0.80, alpha: 1),
                  gutterSeparator: CGColor(red: 0.24, green: 0.24, blue: 0.24, alpha: 1),
                  crosshair: CGColor(red: 1, green: 1, blue: 1, alpha: 0.06),
                  findMatch: CGColor(red: 0.45, green: 0.40, blue: 0.10, alpha: 1),
                  findCurrent: CGColor(red: 0.68, green: 0.44, blue: 0.12, alpha: 1),
                  bracket: CGColor(red: 0.220, green: 0.420, blue: 0.620, alpha: 1),
                  error: CGColor(red: 0.957, green: 0.278, blue: 0.278, alpha: 1),
                  syntax: [
                      CGColor(red: 0.416, green: 0.600, blue: 0.333, alpha: 1),
                      CGColor(red: 0.808, green: 0.569, blue: 0.471, alpha: 1),
                      CGColor(red: 0.337, green: 0.612, blue: 0.839, alpha: 1),
                      CGColor(red: 0.710, green: 0.808, blue: 0.659, alpha: 1),
                      CGColor(red: 0.310, green: 0.757, blue: 1.000, alpha: 1),
                      CGColor(red: 0.306, green: 0.788, blue: 0.690, alpha: 1),
                      CGColor(red: 0.863, green: 0.863, blue: 0.667, alpha: 1),
                      CGColor(red: 0.612, green: 0.863, blue: 0.996, alpha: 1),
                      CGColor(red: 0.831, green: 0.831, blue: 0.831, alpha: 1),
                      CGColor(red: 0.831, green: 0.831, blue: 0.831, alpha: 1),
                      CGColor(red: 0.773, green: 0.525, blue: 0.753, alpha: 1),
                      CGColor(red: 0.337, green: 0.612, blue: 0.839, alpha: 1),
                      CGColor(red: 0.612, green: 0.863, blue: 0.996, alpha: 1),
                      CGColor(red: 0.843, green: 0.729, blue: 0.490, alpha: 1),
                      CGColor(red: 0.957, green: 0.278, blue: 0.278, alpha: 1),
                  ])
        }
    }

    /* screenRow: 0 = topmost visible row. `caretScreenRow` and
     * `caretScreenCell` are in the same row/cell space (h_scroll already
     * subtracted); caretLine is the logical line for the gutter accent. */
    static func draw(ctx: CGContext, metrics: GridMetrics,
                     hScroll: UInt32,
                     rows: [PaintRow],
                     theme: Theme, viewPxW: CGFloat, viewPxH: CGFloat,
                     selection: [CGRect] = [], caret: CGRect? = nil,
                     caretBlock: CGRect? = nil,
                     axisCarets: [CGRect] = [],
                     matches: [CGRect] = [], currentMatch: CGRect? = nil,
                     brackets: [CGRect] = [],
                     gutter: CGFloat = 0,
                     visibleRows: Int = 0, caretLine: Int = -1,
                     caretScreenRow: Int = -1, caretScreenCell: Int = -1,
                     showCrosshair: Bool = false) {
        ctx.setFillColor(theme.bg)
        ctx.fill(CGRect(x: 0, y: 0, width: viewPxW, height: viewPxH))

        let textOrigin = EditGeometry.textOrigin(gutter: gutter)
        let textWidth = max(0, viewPxW - textOrigin)

        ctx.saveGState()
        ctx.clip(to: CGRect(x: textOrigin, y: 0,
                            width: textWidth, height: viewPxH))

        if !matches.isEmpty {
            ctx.setFillColor(theme.findMatch)
            for rect in matches { ctx.fill(rect) }
        }
        if let currentMatch = currentMatch {
            ctx.setFillColor(theme.findCurrent)
            ctx.fill(currentMatch)
        }
        if !selection.isEmpty {
            ctx.setFillColor(theme.selection)
            for rect in selection { ctx.fill(rect) }
        }

        let caretVisible = caretScreenRow >= 0
            && caretScreenRow < visibleRows
        if showCrosshair && caretVisible {
            ctx.setFillColor(theme.crosshair)
            let areaTop = viewPxH - GridMetrics.padTopPx
            let rowTop = GridMetrics.padTopPx
                + CGFloat(caretScreenRow) * metrics.lineH
            ctx.fill(CGRect(x: textOrigin,
                            y: viewPxH - rowTop - metrics.lineH,
                            width: textWidth, height: metrics.lineH))
            if caretScreenCell >= 0 {
                let cellX = textOrigin + CGFloat(caretScreenCell) * metrics.cellW
                if cellX + metrics.cellW > textOrigin && cellX < viewPxW {
                    ctx.fill(CGRect(x: cellX, y: 0, width: metrics.cellW,
                                    height: areaTop))
                }
            }
        }

        /* Win32 order: the pair survives the crosshair and stays legible
         * under the glyphs. */
        if !brackets.isEmpty {
            ctx.setFillColor(theme.bracket)
            for rect in brackets { ctx.fill(rect) }
        }

        for row in rows {
            let rowBottom = viewPxH - GridMetrics.padTopPx
                - CGFloat(row.screenRow + 1) * metrics.lineH
            let baselineY = rowBottom + metrics.descent
            if !row.data.u16.isEmpty {
                drawRow(ctx: ctx, metrics: metrics, hScroll: hScroll,
                        textOrigin: textOrigin, data: row.data,
                        styles: row.styles, theme: theme,
                        baselineY: baselineY, clipEndCell: row.clipEndCell,
                        cellBase: row.cellBase)
            }
            if row.markedCell0 >= 0 {
                drawMarked(ctx: ctx, metrics: metrics, hScroll: hScroll,
                           textOrigin: textOrigin, row: row,
                           rowBottom: rowBottom, color: theme.fg,
                           viewPxW: viewPxW)
            }
            if !row.eolMarks.isEmpty {
                ctx.setFillColor(theme.gutterText)
                drawMarks(ctx: ctx, metrics: metrics, hScroll: hScroll,
                          textOrigin: textOrigin, endCell: row.endCell,
                          marks: row.eolMarks, baselineY: baselineY,
                          cellBase: row.cellBase)
            }
            if !row.diags.isEmpty {
                drawDiags(ctx: ctx, metrics: metrics, hScroll: hScroll,
                          textOrigin: textOrigin, row: row, rowBottom: rowBottom,
                          color: theme.error, viewPxW: viewPxW)
            }
        }

        if !axisCarets.isEmpty {
            ctx.setFillColor(theme.caret)
            for rect in axisCarets { ctx.fill(rect) }
        }
        if let caret = caret {
            ctx.setFillColor(theme.caret)
            ctx.fill(caret)
        }
        if let caretBlock = caretBlock {
            ctx.setFillColor(theme.caretBlock)
            ctx.fill(caretBlock)
        }
        ctx.restoreGState()

        if gutter > 0 {
            drawGutter(ctx: ctx, metrics: metrics, theme: theme, gutter: gutter,
                       rows: rows, visibleRows: visibleRows,
                       caretLine: caretLine, viewPxH: viewPxH)
        }
    }

    /* Line numbers do not scroll horizontally: the gutter is fixed while
     * the text origin moves with hScroll. A wrapped line keeps its number
     * on the first visual row only. */
    private static func drawGutter(ctx: CGContext, metrics: GridMetrics,
                                   theme: Theme, gutter: CGFloat,
                                   rows: [PaintRow], visibleRows: Int,
                                   caretLine: Int, viewPxH: CGFloat) {
        ctx.setFillColor(theme.gutterSeparator)
        ctx.fill(CGRect(x: gutter - EditGeometry.gutterRule, y: 0,
                        width: EditGeometry.gutterRule, height: viewPxH))
        guard visibleRows > 0 else { return }
        let rightEdge = gutter - EditGeometry.gutterPad
        for row in rows where row.screenRow < visibleRows {
            let rowBottom = viewPxH - GridMetrics.padTopPx
                - CGFloat(row.screenRow + 1) * metrics.lineH
            if row.isLineStart {
                drawNumber(ctx: ctx, metrics: metrics, value: row.line + 1,
                           rightEdge: rightEdge,
                           baselineY: rowBottom + metrics.descent,
                           color: row.line == caretLine ? theme.gutterActive
                                                        : theme.gutterText)
            }
            if row.hasDiag {
                drawDiagMarker(ctx: ctx, metrics: metrics,
                               rowBottom: rowBottom, color: theme.error)
            }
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

    /* A small filled square at the left edge of the gutter marks a row
     * with diagnostics; the size follows the cell width like Win32. */
    private static func drawDiagMarker(ctx: CGContext, metrics: GridMetrics,
                                       rowBottom: CGFloat, color: CGColor) {
        var size = metrics.cellW * 0.5
        if size < 3 { size = 3 }
        if size > 8 { size = 8 }
        let x = max(0, (metrics.cellW - size) / 2)
        let y = rowBottom + (metrics.lineH - size) / 2
        ctx.setFillColor(color)
        ctx.fill(CGRect(x: x, y: y, width: size, height: size))
    }

    /* Invisibles' EOL marks (↓/←) sit in the cells right after the row's
     * last cluster, in the dim gutter colour like the Win32 renderer. */
    private static func drawMarks(ctx: CGContext, metrics: GridMetrics,
                                  hScroll: UInt32, textOrigin: CGFloat,
                                  endCell: UInt32, marks: [UInt32],
                                  baselineY: CGFloat,
                                  cellBase: UInt32) {
        for (i, mark) in marks.enumerated() {
            let cell = Int(endCell) + i - Int(cellBase) - Int(hScroll)
            guard cell >= 0 else { continue }
            let x = textOrigin + CGFloat(cell) * metrics.cellW
            let u16 = [UniChar(mark <= 0xFFFF ? UInt16(mark) : 0xFFFD)]
            drawUnit(ctx: ctx, metrics: metrics, u16: u16, x: x,
                     boxW: metrics.cellW, baselineY: baselineY)
        }
    }

    /* Diagnostics zigzag: a 4 px sawtooth under the span, clipped to the
     * row window (wrap) and to the visible text area. */
    private static func drawDiags(ctx: CGContext, metrics: GridMetrics,
                                  hScroll: UInt32, textOrigin: CGFloat,
                                  row: PaintRow, rowBottom: CGFloat,
                                  color: CGColor, viewPxW: CGFloat) {
        ctx.setStrokeColor(color)
        ctx.setLineWidth(1)
        let y = rowBottom + 1
        for mark in row.diags {
            let endCell = min(row.clipEndCell, UInt32(max(0, mark.cell1)))
            let startCell = min(UInt32(max(0, mark.cell0)), endCell)
            if endCell <= startCell { continue }
            var x = textOrigin
                + (CGFloat(startCell) - CGFloat(row.cellBase)
                   - CGFloat(hScroll)) * metrics.cellW
            var xEnd = textOrigin
                + (CGFloat(endCell) - CGFloat(row.cellBase)
                   - CGFloat(hScroll)) * metrics.cellW
            if xEnd <= textOrigin || x >= viewPxW { continue }
            x = max(x, textOrigin)
            xEnd = min(xEnd, viewPxW)
            while x < xEnd {
                let mid = min(x + 2, xEnd)
                let end = min(x + 4, xEnd)
                ctx.move(to: CGPoint(x: x, y: y))
                ctx.addLine(to: CGPoint(x: mid, y: y + 1))
                if end > mid {
                    ctx.addLine(to: CGPoint(x: end, y: y))
                }
                x = end
            }
        }
        ctx.strokePath()
    }

    /* IME marked text: a solid underline under the composed cells, the
     * mac convention (NSTextView markedTextAttributes). */
    private static func drawMarked(ctx: CGContext, metrics: GridMetrics,
                                   hScroll: UInt32, textOrigin: CGFloat,
                                   row: PaintRow, rowBottom: CGFloat,
                                   color: CGColor, viewPxW: CGFloat) {
        let endCell = min(row.clipEndCell, UInt32(max(0, row.markedCell1)))
        let startCell = min(UInt32(max(0, row.markedCell0)), endCell)
        if endCell <= startCell { return }
        var x = textOrigin
            + (CGFloat(startCell) - CGFloat(row.cellBase)
               - CGFloat(hScroll)) * metrics.cellW
        var xEnd = textOrigin
            + (CGFloat(endCell) - CGFloat(row.cellBase)
               - CGFloat(hScroll)) * metrics.cellW
        if xEnd <= textOrigin || x >= viewPxW { return }
        x = max(x, textOrigin)
        xEnd = min(xEnd, viewPxW)
        let height = max(1, metrics.scale)
        ctx.setFillColor(color)
        ctx.fill(CGRect(x: x, y: rowBottom + 1, width: xEnd - x, height: height))
    }

    /* Style bytes are span kind + 1 (0 = plain), the same convention the
     * Windows renderer uses; the palette is indexed from the comment slot. */
    static func syntaxColor(style: Int, theme: Theme) -> CGColor {
        if style >= 2 {
            let index = style - 2
            if index < theme.syntax.count { return theme.syntax[index] }
        }
        return theme.fg
    }

    private static func drawRow(ctx: CGContext, metrics: GridMetrics,
                                hScroll: UInt32, textOrigin: CGFloat,
                                data: RowDisplayData, styles: [UInt8],
                                theme: Theme, baselineY: CGFloat,
                                clipEndCell: UInt32 = .max,
                                cellBase: UInt32 = 0) {
        var lastStyle = -1
        for (index, c) in data.clusters.enumerated() {
            if c.firstCell >= clipEndCell { break }
            let style = index < styles.count ? Int(styles[index]) : 0
            if style != lastStyle {
                ctx.setFillColor(syntaxColor(style: style, theme: theme))
                lastStyle = style
            }
            let clusterX = textOrigin
                + (CGFloat(c.firstCell) - CGFloat(cellBase)
                   - CGFloat(hScroll)) * metrics.cellW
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
