import Bred4Core
import CoreText
import CoreGraphics
import Foundation

/* Draws one printable page into an imageable-local y-up context measured
 * in PrintPageGeometry units. Rows come from the layout clone through
 * brd_glyphs_build (the same cluster walk as the screen) and the
 * shared CoreTextGrid painter, so wrap rows place identically on paper
 * and on screen. */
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
            let lb = brd_print_layout_line_bytes(context.layout, row.line)
            guard let text = lb.ptr, row.start_byte <= row.end_byte,
                  row.end_byte <= lb.len else { continue }
            let sliceLen = row.end_byte - row.start_byte
            if sliceLen == 0 { continue }

            let rowBottom = g.imgH - CGFloat(index + 1) * g.lineH
            let baseline = rowBottom + g.descent

            var out16 = [UniChar](repeating: 0, count: Int(sliceLen) * 2 + 8)
            var raw = [BrdDisplayCluster](repeating: BrdDisplayCluster(),
                                          count: Int(sliceLen) + 8)
            let n = brd_glyphs_build(text + Int(row.start_byte), sliceLen,
                                          Int32(geom.tab_size),
                                          row.start_cell, false,
                                          &out16, UInt32(out16.count),
                                          &raw, UInt32(raw.count))
            if n == 0 { continue }

            var clusters = [RowDisplayData.Cluster]()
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
                clusters.append(cluster)
            }

            var styles = [UInt8](repeating: 0, count: clusters.count)
            if let spans = spans, spanCount > 0 {
                applyStyles(spans: spans, count: spanCount, line: row.line,
                            rowStartByte: row.start_byte,
                            clusters: clusters, styles: &styles)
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

    /* Span coordinates are line-relative; the builder's byte_off is
     * relative to the printed row slice, so compare absolute positions
     * (brd_print_apply_span_styles in core does the same). */
    private static func applyStyles(spans: UnsafeMutablePointer<BrdPrintSpanStyle>,
                                    count: UInt32, line: Int32,
                                    rowStartByte: UInt32,
                                    clusters: [RowDisplayData.Cluster],
                                    styles: inout [UInt8]) {
        for s in 0..<Int(count) {
            let span = spans[s]
            if span.line >= 0 && span.line != line { continue }
            let spanStart = max(span.byte_off, rowStartByte)
            let spanEnd = span.byte_off + span.byte_len
            if spanEnd <= rowStartByte { continue }
            var lo = 0, hi = clusters.count
            while lo < hi {
                let mid = (lo + hi) / 2
                if rowStartByte + clusters[mid].byteOff < spanStart {
                    lo = mid + 1
                } else {
                    hi = mid
                }
            }
            var i = lo
            while i < clusters.count,
                  rowStartByte + clusters[i].byteOff < spanEnd {
                styles[i] = span.style
                i += 1
            }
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
