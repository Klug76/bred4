import Bred4Core
import CoreText
import CoreGraphics
import Foundation

/* Draws one printable page into an imageable-local y-up context measured
 * in PrintPageGeometry units. Rows and their lex styles come from the core
 * print-row helper (the same walk as the D2D and GDI printers), and the
 * shared CoreTextGrid painter places the clusters, so wrap rows sit
 * identically on paper and on screen. */
enum PrintPainter {
    struct PageContext {
        let layout: OpaquePointer
        let page: UInt64
        let totalPages: UInt64
        let geometry: PrintPageGeometry
        let style: BrdPrintStyle
        let fontName: String
        let fontPt: CGFloat
    }

    static func drawPage(ctx: CGContext, context: PageContext) {
        let g = context.geometry
        let theme = RowPainter.Theme()

        ctx.setFillColor(CGColor(gray: 1, alpha: 1))
        ctx.fill(CGRect(x: 0, y: 0, width: g.imgW, height: g.imgH))

        let geom = brd_print_layout_geom(context.layout)
        let ink = context.style.monochrome ? CGColor(gray: 0, alpha: 1)
                                          : theme.fg

        var spans: UnsafeMutablePointer<BrdPrintSpanStyle>? = nil
        var spanCount: UInt32 = 0
        if !context.style.monochrome {
            let r = brd_print_page_spans(context.layout, context.page,
                                         &spans, &spanCount)
            if r != BRD_PRINT_SPANS_OK {
                spanCount = 0
            }
        }
        defer { free(spans) }

        let metrics = GridMetrics.make(fontName: context.fontName,
                                       size: context.fontPt,
                                       scale: PrintPageGeometry.units)

        for index in 0..<geom.rows_per_page {
            var row = BrdWrapRow()
            if !brd_print_row_at(context.layout, context.page, index, &row) {
                break
            }
            let sliceLen = row.end_byte >= row.start_byte
                ? row.end_byte - row.start_byte : 0
            if sliceLen == 0 { continue }

            let rowBottom = g.imgH - CGFloat(index + 1) * g.lineH
            let baseline = rowBottom + g.descent

            var out16 = [UniChar](repeating: 0, count: Int(sliceLen) * 2 + 8)
            var raw = [BrdDisplayCluster](repeating: BrdDisplayCluster(),
                                          count: Int(sliceLen) + 8)
            let n = brd_print_row_clusters(
                context.layout, context.page, index, spans, spanCount,
                &out16, UInt32(out16.count), &raw, UInt32(raw.count))
            if n == 0 { continue }

            var clusters = [RowDisplayData.Cluster]()
            var styles = [UInt8](repeating: 0, count: Int(n))
            clusters.reserveCapacity(Int(n))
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
                styles[i] = c.style
                clusters.append(cluster)
            }

            CoreTextGrid.drawClusters(
                ctx: ctx, metrics: metrics,
                u16: out16, clusters: clusters, styles: styles,
                originX: 0, baselineY: baseline,
                cellBase: row.start_cell, hScroll: 0,
                clipEndCell: row.end_cell,
                colorForStyle: { style in
                    context.style.monochrome
                        ? ink : RowPainter.syntaxColor(style: style, theme: theme)
                })
        }

        if context.style.page_numbers {
            drawFooter(ctx: ctx, context: context, color: ink)
        }
    }

    private static func drawFooter(ctx: CGContext, context: PageContext,
                                   color: CGColor) {
        let g = context.geometry
        let font = CTFontCreateWithName(context.fontName as CFString,
                                        context.fontPt * PrintPageGeometry.units,
                                        nil)
        let text = "\(context.page) / \(context.totalPages)"
        let attrs = [kCTFontAttributeName: font] as CFDictionary
        let s = text as CFString
        guard let attr = CFAttributedStringCreate(nil, s, attrs) else { return }
        let line = CTLineCreateWithAttributedString(attr)
        let width = CGFloat(CTLineGetTypographicBounds(line, nil, nil, nil))
        ctx.textMatrix = .identity
        ctx.textPosition = CGPoint(x: g.imgW - width,
                                   y: g.footerGap + g.descent)
        ctx.setFillColor(color)
        CTLineDraw(line, ctx)
    }
}
