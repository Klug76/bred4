import Bred4Core
import CoreText
import CoreGraphics
import Foundation

/* Draws one printable page into an imageable-local y-up context measured
 * in PrintPageGeometry units. Rows come from the core print-row helper
 * (the same walk as the D2D and GDI printers), lex spans arrive in the
 * page context (the job caches them per layout/page), and the shared
 * CoreTextGrid painter places the clusters, so wrap rows sit identically
 * on paper and on screen. */
enum PrintPainter {
    struct PageContext {
        let layout: OpaquePointer
        let page: UInt64
        let totalPages: UInt64
        let geometry: PrintPageGeometry
        let style: BrdPrintStyle
        let fontName: String
        let fontPt: CGFloat
        let spans: UnsafeMutablePointer<BrdPrintSpanStyle>?
        let spanCount: UInt32
    }

    static func drawPage(ctx: CGContext, context: PageContext) {
        drawPage(ctx: ctx, context: context,
                 cache: CoreTextGrid.UnitShapeCache(),
                 batch: CoreTextGrid.GlyphBatch())
    }

    static func drawPage(ctx: CGContext, context: PageContext,
                         cache: CoreTextGrid.UnitShapeCache?) {
        drawPage(ctx: ctx, context: context, cache: cache,
                 batch: CoreTextGrid.GlyphBatch())
    }

    static func drawPage(ctx: CGContext, context: PageContext,
                         cache: CoreTextGrid.UnitShapeCache?,
                         batch: CoreTextGrid.GlyphBatch?) {
        let g = context.geometry
        let theme = RowPainter.Theme()

        ctx.setFillColor(CGColor(gray: 1, alpha: 1))
        ctx.fill(CGRect(x: 0, y: 0, width: g.imgW, height: g.imgH))

        let geom = brd_print_layout_geom(context.layout)
        let ink = context.style.syntax_colors ? theme.fg
                                         : CGColor(gray: 0, alpha: 1)

        let spans = context.style.syntax_colors ? context.spans : nil
        let spanCount = context.style.syntax_colors ? context.spanCount : 0

        let metrics = GridMetrics.make(fontName: context.fontName,
                                       size: context.fontPt,
                                       scale: PrintPageGeometry.units)

        var out16: [UniChar] = []
        var raw: [BrdDisplayCluster] = []
        var clusters: [RowDisplayData.Cluster] = []
        var styles: [UInt8] = []

        for index in 0..<geom.rows_per_page {
            var row = BrdWrapRow()
            if !brd_print_row_at(context.layout, context.page, index, &row) {
                break
            }
            let sliceLen = row.end_byte >= row.start_byte
                ? row.end_byte - row.start_byte : 0
            if sliceLen == 0 { continue }

            let rowBottom = g.textH + g.insetY - CGFloat(index + 1) * g.lineH
            let baseline = rowBottom + g.descent

            let u16Need = Int(sliceLen) * 2 + 8
            if out16.count < u16Need {
                out16 = [UniChar](repeating: 0, count: u16Need)
            }
            let rawNeed = Int(sliceLen) + 8
            if raw.count < rawNeed {
                raw = [BrdDisplayCluster](repeating: BrdDisplayCluster(),
                                          count: rawNeed)
            }
            let n = brd_print_row_clusters(
                context.layout, context.page, index, spans, spanCount,
                &out16, UInt32(out16.count), &raw, UInt32(raw.count))
            if n == 0 { continue }

            clusters.removeAll(keepingCapacity: true)
            styles.removeAll(keepingCapacity: true)
            clusters.reserveCapacity(Int(n))
            styles.reserveCapacity(Int(n))
            for i in 0..<Int(n) {
                let c = raw[i]
                var cluster = RowDisplayData.Cluster(
                    byteOff: c.byte_off,
                    firstCell: c.first_cell,
                    cells: UInt16(truncatingIfNeeded: c.cells),
                    u16Off: c.u16_off,
                    u16Len: c.u16_len)
                if c.comp_count > 1 {
                    cluster.compCells = withUnsafeBytes(of: c.comp_cells) { b in
                        Array(b.bindMemory(to: UInt16.self)
                            .prefix(Int(c.comp_count)))
                    }
                    cluster.compU16 = withUnsafeBytes(of: c.comp_u16) { b in
                        Array(b.bindMemory(to: UInt8.self)
                            .prefix(Int(c.comp_count)))
                    }
                }
                styles.append(c.style)
                clusters.append(cluster)
            }

            CoreTextGrid.drawClusters(
                ctx: ctx, metrics: metrics,
                u16: out16, clusters: clusters, styles: styles,
                originX: g.insetX, baselineY: baseline,
                cellBase: row.start_cell, hScroll: 0,
                clipEndCell: row.end_cell,
                cache: cache, batch: batch,
                colorForStyle: { style in
                    context.style.syntax_colors
                        ? RowPainter.syntaxColor(style: style, theme: theme) : ink
                })
        }

        batch?.flush(ctx: ctx)
        if context.style.page_numbers {
            drawFooter(ctx: ctx, context: context, color: ink)
        }
    }

    static func footerWidth(fontName: String, fontPt: CGFloat,
                            page: UInt64, totalPages: UInt64) -> CGFloat {
        guard let line = footerLine(fontName: fontName, fontPt: fontPt,
                                    page: page, totalPages: totalPages)
        else { return 0 }
        return CGFloat(CTLineGetTypographicBounds(line, nil, nil, nil))
    }

    private static func footerLine(fontName: String, fontPt: CGFloat,
                                   page: UInt64,
                                   totalPages: UInt64) -> CTLine? {
        let font = CTFontCreateWithName(fontName as CFString,
                                        fontPt * PrintPageGeometry.units,
                                        nil)
        let text = "\(page) / \(totalPages)"
        let attrs = [kCTFontAttributeName: font] as CFDictionary
        guard let attr = CFAttributedStringCreate(nil, text as CFString, attrs)
        else { return nil }
        return CTLineCreateWithAttributedString(attr)
    }

    private static func drawFooter(ctx: CGContext, context: PageContext,
                                   color: CGColor) {
        let g = context.geometry
        guard let line = footerLine(fontName: context.fontName,
                                    fontPt: context.fontPt,
                                    page: context.page,
                                    totalPages: context.totalPages)
        else { return }
        let width = CGFloat(CTLineGetTypographicBounds(line, nil, nil, nil))
        guard width <= g.textW else { return }
        ctx.textMatrix = .identity
        ctx.textPosition = CGPoint(x: g.imgW - g.insetX - width,
                                   y: g.insetY + g.footerGap + g.descent)
        ctx.setFillColor(color)
        CTLineDraw(line, ctx)
    }
}
