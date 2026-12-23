import Bred4Core
import AppKit
import CoreText
import CoreGraphics
import Foundation
import PDFKit

/* Headless print-slice tests: imageable-local geometry, pagination from
 * the core layout, the CoreText painter pixels (footer, mono/colour,
 * wrap continuation) and the far-page lex warm-up. No NSApplication. */
@main
struct TestPrintMac {
    static func main() {
        testGeometry()
        testGeometryFallbacks()
        testMarginsParse()
        testGeometryWithMargins()
        testMarginsClamp()
        testJobLRUInsets()
        testPageCountGrowsWithMargins()
        testPainterMargins()
        testFooterSkip()
        testPagination()
        testPainterPixels()
        testShapeCacheHitsAndCap()
        testShapeCacheFallbackBypass()
        testShapeCacheIntegration()
        testPainterCacheParity()
        testGlyphBatchParity()
        testGlyphBatchSplits()
        testGlyphBatchMultiRun()
        testGlyphBatchPDFExtraction()
        testContinuationRow()
        testSyntaxColors()
        testWrappedRowSpans()
        testFarPageSpans()
        testSnapshotVersion()
        testJobLRU()
        testJobLRURefresh()
        testDestroyOffMain()
        testSpansCache()
        testJobVersion()
        testViewContract()
        testViewContractMargins()
        testSettingsPrint()
        testE2EPDF()
        testE2ERange()
        testPaperSwap()
        testSnapshotRelayout()
        testSnapshotApi()
        testJobSharesSnapshot()
        testBinaryControls()
        testDestroyTwice()
        testBigDocBaseline()
        testFullPDFBaseline()
        MacTest.finish()
    }

    // MARK: - Fixtures

    struct Fixture {
        let pool: OpaquePointer
        let file: UnsafeMutablePointer<BrdFile>
        let doc: UnsafeMutablePointer<BrdDoc>
    }

    static func makeFixture(_ text: String) -> Fixture? {
        let bytes = Array(text.utf8)
        guard let buf = malloc(bytes.count + 2) else { return nil }
        let p = buf.assumingMemoryBound(to: UInt8.self)
        p.initialize(from: bytes, count: bytes.count)
        p[bytes.count] = 0
        p[bytes.count + 1] = 0
        guard let file = brd_file_from_mem_enc(p, bytes.count,
                                               BRD_ENC_UTF8) else { return nil }
        guard let pool = flo_pool_create(64, mac_vmem_ops()) else {
            brd_file_close(file)
            return nil
        }
        guard let doc = brd_doc_from_file(file, pool) else {
            brd_file_close(file)
            flo_pool_destroy(pool)
            return nil
        }
        return Fixture(pool: pool, file: file, doc: doc)
    }

    static func close(_ f: Fixture) {
        brd_doc_close(f.doc)
        brd_file_close(f.file)
        flo_pool_destroy(f.pool)
    }

    static func makeLayout(_ f: Fixture, _ g: BrdPrintGeom,
                           lang: BrdLang? = nil) -> OpaquePointer? {
        if let lang = lang {
            _ = brd_lex_attach_ex(f.doc, lang)
        }
        var geom = g
        return brd_print_layout_create(f.doc, &geom, nil, mac_vmem_ops())
    }

    static let paper = CGSize(width: 595, height: 842)
    static let imageable = CGRect(x: 18, y: 41, width: 559, height: 783)

    static func geometry() -> PrintPageGeometry {
        let metrics = GridMetrics.make(size: 12, scale: PrintPageGeometry.units)
        return PrintPageGeometry(paper: paper, imageable: imageable,
                                 metrics: metrics)
    }

    static func render(_ layout: OpaquePointer, page: UInt64, total: UInt64,
                       geometry: PrintPageGeometry,
                       syntaxColors: Bool,
                       pageNumbers: Bool = true) -> NSBitmapImageRep? {
        let s = PrintPageGeometry.units
        let w = max(1, Int(geometry.imgW / s))
        let h = max(1, Int(geometry.imgH / s))
        guard let ctx = CGContext(
            data: nil, width: w, height: h, bitsPerComponent: 8,
            bytesPerRow: 0,
            space: CGColorSpace(name: CGColorSpace.sRGB)!,
            bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
        else { return nil }
        ctx.scaleBy(x: 1 / s, y: 1 / s)
        let style = BrdPrintStyle(syntax_colors: syntaxColors,
                                  page_numbers: pageNumbers)
        var spans: UnsafeMutablePointer<BrdPrintSpanStyle>? = nil
        var spanCount: UInt32 = 0
        if syntaxColors {
            if brd_print_page_spans(layout, page, &spans, &spanCount)
                != BRD_PRINT_SPANS_OK {
                spanCount = 0
            }
        }
        defer { free(spans) }
        PrintPainter.drawPage(ctx: ctx, context: .init(
            layout: layout, page: page, totalPages: total,
            geometry: geometry, style: style,
            fontName: "Menlo", fontPt: 12,
            spans: spans, spanCount: spanCount))
        guard let image = ctx.makeImage() else { return nil }
        return NSBitmapImageRep(cgImage: image)
    }

    /* Raw page pixels with injected shape cache and glyph batch
     * (nil = uncached / unbatched). */
    static func rawPage(_ layout: OpaquePointer, page: UInt64, total: UInt64,
                        geometry: PrintPageGeometry, syntaxColors: Bool,
                        pageNumbers: Bool,
                        cache: CoreTextGrid.UnitShapeCache?,
                        batch: CoreTextGrid.GlyphBatch? =
                            CoreTextGrid.GlyphBatch()) -> [UInt8]? {
        let s = PrintPageGeometry.units
        let w = max(1, Int(geometry.imgW / s))
        let h = max(1, Int(geometry.imgH / s))
        var data = [UInt8](repeating: 0, count: w * h * 4)
        let style = BrdPrintStyle(syntax_colors: syntaxColors,
                                  page_numbers: pageNumbers)
        var spans: UnsafeMutablePointer<BrdPrintSpanStyle>? = nil
        var spanCount: UInt32 = 0
        if syntaxColors {
            if brd_print_page_spans(layout, page, &spans, &spanCount)
                != BRD_PRINT_SPANS_OK {
                spanCount = 0
            }
        }
        defer { free(spans) }
        let ok = data.withUnsafeMutableBytes { raw -> Bool in
            guard let ctx = CGContext(
                data: raw.baseAddress, width: w, height: h,
                bitsPerComponent: 8, bytesPerRow: w * 4,
                space: CGColorSpace(name: CGColorSpace.sRGB)!,
                bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
            else { return false }
            ctx.scaleBy(x: 1 / s, y: 1 / s)
            PrintPainter.drawPage(ctx: ctx, context: .init(
                layout: layout, page: page, totalPages: total,
                geometry: geometry, style: style,
                fontName: "Menlo", fontPt: 12,
                spans: spans, spanCount: spanCount),
                cache: cache, batch: batch)
            return true
        }
        return ok ? data : nil
    }

    static func bitmapBytes(width: Int, height: Int,
                            _ draw: (CGContext) -> Void) -> [UInt8]? {
        var data = [UInt8](repeating: 0, count: width * height * 4)
        let ok = data.withUnsafeMutableBytes { raw -> Bool in
            guard let ctx = CGContext(
                data: raw.baseAddress, width: width, height: height,
                bitsPerComponent: 8, bytesPerRow: width * 4,
                space: CGColorSpace(name: CGColorSpace.sRGB)!,
                bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
            else { return false }
            draw(ctx)
            return true
        }
        return ok ? data : nil
    }

    struct Ink {
        var r: CGFloat = 0
        var g: CGFloat = 0
        var b: CGFloat = 0
        var count = 0
    }

    static func ink(_ rep: NSBitmapImageRep,
                    x0: Int, y0: Int, x1: Int, y1: Int) -> Ink {
        var out = Ink()
        for y in max(0, y0)..<min(rep.pixelsHigh, y1) {
            for x in max(0, x0)..<min(rep.pixelsWide, x1) {
                guard let c = rep.colorAt(x: x, y: y)?
                    .usingColorSpace(.sRGB) else { continue }
                let lum = 0.2126 * c.redComponent + 0.7152 * c.greenComponent
                    + 0.0722 * c.blueComponent
                if lum < 0.8 {
                    out.r += c.redComponent
                    out.g += c.greenComponent
                    out.b += c.blueComponent
                    out.count += 1
                }
            }
        }
        if out.count > 0 {
            out.r /= CGFloat(out.count)
            out.g /= CGFloat(out.count)
            out.b /= CGFloat(out.count)
        }
        return out
    }

    // MARK: - Geometry

    static func testGeometry() {
        let metrics = GridMetrics.make(size: 12, scale: PrintPageGeometry.units)
        let g = PrintPageGeometry(paper: paper, imageable: imageable,
                                  metrics: metrics)
        let s = PrintPageGeometry.units
        MacTest.expectEq(g.imgW, 559 * s, "imageable width in units")
        MacTest.expectEq(g.imgH, 783 * s, "imageable height in units")
        MacTest.expectEq(g.margins, .zero, "default geometry has no margins")
        MacTest.expectEq(g.insetX, 0, "zero margins inset nothing horizontally")
        MacTest.expectEq(g.insetY, 0, "zero margins inset nothing vertically")
        MacTest.expectEq(g.textW, g.imgW, "zero margins keep the full text width")
        MacTest.expectEq(g.textH, g.imgH, "zero margins keep the full text height")
        let wantCols = UInt32((559 * s / metrics.cellW).rounded(.down))
        let wantRows = UInt32(((783 * s - metrics.lineH
                                - PrintPageGeometry.footerGapPoints * s)
                               / metrics.lineH).rounded(.down))
        MacTest.expectEq(g.columns, wantCols, "columns from imageable width")
        MacTest.expectEq(g.rowsPerPage, wantRows,
                         "rows from imageable height minus footer")
        let brd = g.brdGeom(tabSize: 4)
        MacTest.expectEq(brd.columns, wantCols, "brd geom columns")
        MacTest.expectEq(brd.rows_per_page, wantRows, "brd geom rows")
        MacTest.expect(g.columns > 0 && g.rowsPerPage > 0,
                       "printable geometry non-empty")
    }

    static func testMarginsParse() {
        MacTest.expectEq(PrintMargins.standard.xMM, Int32(20),
                         "standard x margin")
        MacTest.expectEq(PrintMargins.standard.yMM, Int32(15),
                         "standard y margin")
        MacTest.expectEq(PrintMargins.zero.xMM, Int32(0), "zero x margin")
        MacTest.expectEq(PrintMargins.zero.yMM, Int32(0), "zero y margin")
        MacTest.expectEq(PrintMargins(xMM: -1, yMM: 99).xMM, Int32(0),
                         "negative margin clamps to zero")
        MacTest.expectEq(PrintMargins(xMM: -1, yMM: 99).yMM, Int32(50),
                         "large margin clamps to the maximum")

        MacTest.expectEq(PrintMargins.parseMM("20", fallback: 7), Int32(20),
                         "plain digits parse")
        MacTest.expectEq(PrintMargins.parseMM(" 20 ", fallback: 7), Int32(20),
                         "blanks are ignored")
        MacTest.expectEq(PrintMargins.parseMM("0", fallback: 7), Int32(0),
                         "zero parses")
        MacTest.expectEq(PrintMargins.parseMM("50", fallback: 7), Int32(50),
                         "maximum parses")
        MacTest.expectEq(PrintMargins.parseMM("51", fallback: 7), Int32(50),
                         "above maximum clamps")
        MacTest.expectEq(PrintMargins.parseMM("999999999999999999",
                                              fallback: 7), Int32(50),
                         "huge digits clamp without overflow")
        MacTest.expectEq(PrintMargins.parseMM("", fallback: 7), Int32(7),
                         "empty text keeps the fallback")
        MacTest.expectEq(PrintMargins.parseMM("   ", fallback: 7), Int32(7),
                         "blank text keeps the fallback")
        MacTest.expectEq(PrintMargins.parseMM("20x", fallback: 7), Int32(7),
                         "trailing garbage keeps the fallback")
        MacTest.expectEq(PrintMargins.parseMM("-1", fallback: 7), Int32(7),
                         "negative text keeps the fallback")
    }

    static func testGeometryWithMargins() {
        let metrics = GridMetrics.make(size: 12, scale: PrintPageGeometry.units)
        let s = PrintPageGeometry.units
        let zero = PrintPageGeometry(paper: paper, imageable: imageable,
                                     metrics: metrics)
        let g = PrintPageGeometry(paper: paper, imageable: imageable,
                                  metrics: metrics, margins: .standard)
        let cellWpt = metrics.cellW / s
        let lineHpt = metrics.lineH / s
        let wantX = min(CGFloat(20) * PrintPageGeometry.pointsPerMM,
                        (559 - cellWpt) / 2)
        let wantY = min(CGFloat(15) * PrintPageGeometry.pointsPerMM,
                        (783 - 2 * lineHpt
                         - PrintPageGeometry.footerGapPoints) / 2)
        MacTest.expect(abs(g.insetX / s - wantX) < 0.001,
                       "20 mm inset the text area horizontally")
        MacTest.expect(abs(g.insetY / s - wantY) < 0.001,
                       "15 mm inset the text area vertically")
        MacTest.expectEq(g.imgW, zero.imgW, "margins keep the imageable width")
        MacTest.expectEq(g.imgH, zero.imgH, "margins keep the imageable height")
        MacTest.expect(abs(g.textW - (g.imgW - 2 * g.insetX)) < 0.001,
                       "text width is the imageable width minus both insets")
        MacTest.expect(abs(g.textH - (g.imgH - 2 * g.insetY)) < 0.001,
                       "text height is the imageable height minus both insets")
        let wantCols = UInt32((g.textW / metrics.cellW).rounded(.down))
        let wantRows = UInt32(((g.textH - metrics.lineH - g.footerGap)
                               / metrics.lineH).rounded(.down))
        MacTest.expectEq(g.columns, wantCols, "columns from the text width")
        MacTest.expectEq(g.rowsPerPage, wantRows, "rows from the text height")
        MacTest.expect(g.columns < zero.columns, "margins reduce columns")
        MacTest.expect(g.rowsPerPage < zero.rowsPerPage, "margins reduce rows")
    }

    static func testMarginsClamp() {
        let metrics = GridMetrics.make(size: 12, scale: PrintPageGeometry.units)
        let s = PrintPageGeometry.units
        let cellWpt = metrics.cellW / s
        let lineHpt = metrics.lineH / s
        let small = CGRect(x: 0, y: 0, width: 100, height: 100)
        let g = PrintPageGeometry(paper: paper, imageable: small,
                                  metrics: metrics,
                                  margins: PrintMargins(xMM: 50, yMM: 50))
        MacTest.expect(abs(g.insetX - ((100 - cellWpt) / 2) * s) < 0.001,
                       "x margin clamps to one cell")
        MacTest.expect(abs(g.textW - cellWpt * s) < 0.001,
                       "clamped x leaves one cell")
        let band = (2 * lineHpt + PrintPageGeometry.footerGapPoints) * s
        MacTest.expect(abs(g.textH - band) < 0.001,
                       "clamped y leaves a body row and the footer band")
        MacTest.expectEq(g.columns, 1, "small page keeps one column")
        MacTest.expectEq(g.rowsPerPage, 1, "small page keeps one row")
        MacTest.expect(g.textH >= 2 * metrics.lineH + g.footerGap - 0.001,
                       "one body row and the footer band fit")

        let degenerate = PrintPageGeometry(
            paper: paper, imageable: CGRect(x: 0, y: 0, width: 20, height: 20),
            metrics: metrics, margins: .standard)
        MacTest.expect(abs(degenerate.textW - metrics.cellW) < 0.001,
                       "degenerate imageable clamps x to one cell")
        MacTest.expectEq(degenerate.insetY, 0,
                         "degenerate imageable cannot hold y margins")
        MacTest.expectEq(degenerate.textH, degenerate.imgH,
                         "degenerate imageable keeps the full height")
        MacTest.expect(degenerate.rowsPerPage >= 1,
                       "degenerate print still holds one row")
    }

    static func testGeometryFallbacks() {
        let metrics = GridMetrics.make(size: 12, scale: PrintPageGeometry.units)
        let s = PrintPageGeometry.units

        let degenerate = PrintPageGeometry(
            paper: paper, imageable: CGRect(x: 0, y: 0, width: 0, height: 0),
            metrics: metrics)
        MacTest.expectEq(degenerate.imgW, paper.width * s,
                         "degenerate imageable falls back to paper width")
        MacTest.expectEq(degenerate.imgH, paper.height * s,
                         "degenerate imageable falls back to paper height")

        let wide = PrintPageGeometry(
            paper: paper, imageable: CGRect(x: -10, y: -10, width: 700, height: 900),
            metrics: metrics)
        MacTest.expectEq(wide.imgW, paper.width * s,
                         "imageable wider than paper is clipped")
        MacTest.expectEq(wide.imgH, paper.height * s,
                         "imageable taller than paper is clipped")

        let nanGeom = PrintPageGeometry(
            paper: paper,
            imageable: CGRect(x: 0, y: 0, width: CGFloat.nan,
                              height: CGFloat.nan),
            metrics: metrics)
        MacTest.expectEq(nanGeom.imgW, paper.width * s,
                         "NaN imageable falls back")
        MacTest.expectEq(nanGeom.imgH, paper.height * s,
                         "NaN imageable height falls back")

        let tiny = PrintPageGeometry(
            paper: paper, imageable: CGRect(x: 0, y: 0, width: 20, height: 20),
            metrics: metrics)
        MacTest.expect(tiny.columns >= 1 && tiny.rowsPerPage >= 1,
                       "tiny imageable keeps one cell/row")
    }

    static func testJobLRUInsets() {
        guard let f = makeFixture(String(repeating: "line\n", count: 30)) else {
            MacTest.expect(false, "inset LRU fixture"); return
        }
        defer { close(f) }
        let metrics = GridMetrics.make(size: 12, scale: PrintPageGeometry.units)
        let s = PrintPageGeometry.units
        let cellWpt = metrics.cellW / s
        let lineHpt = metrics.lineH / s
        let marginPt = CGFloat(1) * PrintPageGeometry.pointsPerMM
        let slackX = (cellWpt + 2 * marginPt) / 2
        let slackY = (lineHpt + 2 * marginPt) / 2
        let w = 40 * cellWpt + slackX
        let h = 20 * lineHpt + lineHpt
            + PrintPageGeometry.footerGapPoints + slackY
        let rect = CGRect(x: 0, y: 0, width: w, height: h)
        let g0 = PrintPageGeometry(paper: paper, imageable: rect,
                                   metrics: metrics)
        let g1 = PrintPageGeometry(paper: paper, imageable: rect,
                                   metrics: metrics,
                                   margins: PrintMargins(xMM: 1, yMM: 1))
        let a = g0.brdGeom(tabSize: 4)
        let b = g1.brdGeom(tabSize: 4)
        MacTest.expectEq(a.columns, b.columns, "small margin keeps columns")
        MacTest.expectEq(a.rows_per_page, b.rows_per_page,
                         "small margin keeps rows")
        MacTest.expect(g1.insetX > 0 && g1.insetY > 0,
                       "small margin is applied")

        let job = makeJob(f)
        defer { job.destroy() }
        MacTest.expect(job.update(geometry: g0), "job zero-margin layout")
        let first = job.layout
        MacTest.expect(job.update(geometry: g1), "job margin layout")
        MacTest.expect(job.layout == first, "same grid shares the layout")
        MacTest.expect((job.geometry?.insetX ?? 0) > 0,
                       "job keeps the margin geometry")
    }

    static func testPageCountGrowsWithMargins() {
        guard let f = makeFixture(String(repeating: "line\n", count: 200)) else {
            MacTest.expect(false, "page count fixture"); return
        }
        defer { close(f) }
        let metrics = GridMetrics.make(size: 12, scale: PrintPageGeometry.units)
        let g0 = PrintPageGeometry(paper: paper, imageable: imageable,
                                   metrics: metrics)
        let g1 = PrintPageGeometry(paper: paper, imageable: imageable,
                                   metrics: metrics,
                                   margins: PrintMargins(xMM: 50, yMM: 50))
        let job = makeJob(f)
        defer { job.destroy() }
        MacTest.expect(job.update(geometry: g0), "page count base layout")
        let base = job.pageCount
        MacTest.expect(job.update(geometry: g1), "page count margin layout")
        MacTest.expect(job.pageCount > base,
                       "larger margins increase the page count")
    }

    // MARK: - Pagination

    static func testPagination() {
        guard let f = makeFixture("one\ntwo\nthree\nfour\nfive") else {
            MacTest.expect(false, "pagination fixture"); return
        }
        defer { close(f) }
        var g = BrdPrintGeom(columns: 40, rows_per_page: 2, tab_size: 4)
        guard let l = brd_print_layout_create(f.doc, &g, nil, mac_vmem_ops()) else {
            MacTest.expect(false, "pagination layout"); return
        }
        defer { brd_print_layout_destroy(l) }
        let captured = brd_print_layout_geom(l)
        MacTest.expectEq(captured.columns, 40, "layout columns captured")
        MacTest.expectEq(captured.rows_per_page, 2, "layout rows captured")
        MacTest.expectEq(brd_print_page_count(l), UInt64(3), "three pages")

        let empty = makeFixture("")
        if let empty = empty {
            defer { close(empty) }
            var eg = BrdPrintGeom(columns: 40, rows_per_page: 2, tab_size: 4)
            if let el = brd_print_layout_create(empty.doc, &eg, nil,
                                                mac_vmem_ops()) {
                MacTest.expectEq(brd_print_page_count(el), UInt64(0),
                                 "empty document has no pages")
                brd_print_layout_destroy(el)
            } else {
                MacTest.expect(false, "empty layout")
            }
        } else {
            MacTest.expect(false, "empty fixture")
        }
    }

    // MARK: - Painter

    static func testPainterPixels() {
        guard let f = makeFixture("A\nB") else {
            MacTest.expect(false, "painter fixture"); return
        }
        defer { close(f) }
        let g = geometry()
        let geom = g.brdGeom(tabSize: 4)
        guard let l = makeLayout(f, geom) else {
            MacTest.expect(false, "painter layout"); return
        }
        defer { brd_print_layout_destroy(l) }

        guard let rep = render(l, page: 1, total: 1, geometry: g,
                               syntaxColors: false) else {
            MacTest.expect(false, "painter render"); return
        }
        let metrics = GridMetrics.make(size: 12, scale: PrintPageGeometry.units)
        let cellW = metrics.cellW / PrintPageGeometry.units
        let lineH = metrics.lineH / PrintPageGeometry.units
        let inkA = ink(rep, x0: 0, y0: 0,
                       x1: Int(cellW * 2) + 1, y1: Int(lineH) + 1)
        MacTest.expect(inkA.count > 4, "first row glyph painted at imageable top")
        MacTest.expect(inkA.r < 0.5 && inkA.g < 0.5 && inkA.b < 0.5,
                       "mono ink is black")

        let bg = ink(rep, x0: rep.pixelsWide / 2, y0: Int(lineH * 4),
                     x1: rep.pixelsWide / 2 + 20, y1: Int(lineH * 4) + 10)
        MacTest.expectEq(bg.count, 0, "blank page area stays white")

        let footerBand = Int((PrintPageGeometry.footerGapPoints + lineH))
        let footerOn = ink(rep, x0: rep.pixelsWide * 3 / 4,
                           y0: rep.pixelsHigh - footerBand,
                           x1: rep.pixelsWide,
                           y1: rep.pixelsHigh)
        MacTest.expect(footerOn.count > 2, "footer N / M painted")

        guard let offRep = render(l, page: 1, total: 1, geometry: g,
                                  syntaxColors: false, pageNumbers: false) else {
            MacTest.expect(false, "footer off render"); return
        }
        let footerOff = ink(offRep, x0: rep.pixelsWide * 3 / 4,
                            y0: rep.pixelsHigh - footerBand,
                            x1: rep.pixelsWide,
                            y1: rep.pixelsHigh)
        MacTest.expectEq(footerOff.count, 0,
                         "footer band reserved but blank when off")
    }

    static func testPainterMargins() {
        guard let f = makeFixture("A\nB") else {
            MacTest.expect(false, "margin painter fixture"); return
        }
        defer { close(f) }
        let metrics = GridMetrics.make(size: 12, scale: PrintPageGeometry.units)
        let g = PrintPageGeometry(paper: paper, imageable: imageable,
                                  metrics: metrics, margins: .standard)
        guard let l = makeLayout(f, g.brdGeom(tabSize: 4)) else {
            MacTest.expect(false, "margin painter layout"); return
        }
        defer { brd_print_layout_destroy(l) }
        guard let rep = render(l, page: 1, total: 1, geometry: g,
                               syntaxColors: false) else {
            MacTest.expect(false, "margin painter render"); return
        }
        let s = PrintPageGeometry.units
        let height = rep.pixelsHigh
        let width = rep.pixelsWide
        let left = Int((g.insetX / s).rounded(.down))
        let insetY = Int((g.insetY / s).rounded(.down))
        let textRight = Int(((g.imgW - g.insetX) / s).rounded(.up))
        MacTest.expectEq(ink(rep, x0: 0, y0: 0,
                             x1: max(0, left - 1), y1: height).count, 0,
                         "left margin stays white")
        MacTest.expectEq(ink(rep, x0: 0, y0: 0, x1: width,
                             y1: max(0, insetY - 1)).count, 0,
                         "top margin stays white")
        MacTest.expectEq(ink(rep, x0: 0, y0: height - max(0, insetY - 1),
                             x1: width, y1: height).count, 0,
                         "bottom margin stays white")
        MacTest.expectEq(ink(rep, x0: textRight + 1, y0: 0,
                             x1: width, y1: height).count, 0,
                         "right margin stays white")

        let textTop = Int(((g.textH + g.insetY) / s).rounded(.up))
        let rowBottom = Int(((g.textH + g.insetY - g.lineH) / s)
            .rounded(.down))
        let firstRow = ink(rep, x0: left, y0: height - textTop,
                           x1: left + Int((2 * g.cellW / s).rounded(.up)),
                           y1: height - rowBottom)
        MacTest.expect(firstRow.count > 4,
                       "first row starts at the x inset")

        let footerY1 = height - insetY
        let footerY0 = height
            - Int(((g.insetY + g.footerGap + g.lineH) / s).rounded(.up))
        let footerX0 = textRight - Int((8 * g.cellW / s).rounded(.up))
        MacTest.expect(ink(rep, x0: footerX0, y0: footerY0,
                           x1: textRight, y1: footerY1).count > 2,
                       "footer sits inside the text area")
        MacTest.expectEq(ink(rep, x0: textRight + 1, y0: footerY0,
                             x1: width, y1: footerY1).count, 0,
                         "footer stays left of the right margin")
    }

    static func testFooterSkip() {
        guard let f = makeFixture("A") else {
            MacTest.expect(false, "footer skip fixture"); return
        }
        defer { close(f) }
        let metrics = GridMetrics.make(size: 12, scale: PrintPageGeometry.units)
        let narrow = CGRect(x: 0, y: 0, width: 200, height: 783)
        let g = PrintPageGeometry(paper: paper, imageable: narrow,
                                  metrics: metrics,
                                  margins: PrintMargins(xMM: 50, yMM: 0))
        MacTest.expect(g.textW < 3 * g.cellW,
                       "clamped margin leaves one narrow column")
        guard let l = makeLayout(f, g.brdGeom(tabSize: 4)) else {
            MacTest.expect(false, "footer skip layout"); return
        }
        defer { brd_print_layout_destroy(l) }
        guard let rep = render(l, page: 1, total: 12, geometry: g,
                               syntaxColors: false) else {
            MacTest.expect(false, "footer skip render"); return
        }
        let s = PrintPageGeometry.units
        let height = rep.pixelsHigh
        let y0 = height - Int(((g.footerGap + g.lineH) / s).rounded(.up))
        MacTest.expectEq(ink(rep, x0: 0, y0: y0,
                             x1: rep.pixelsWide, y1: height).count, 0,
                         "too-wide footer is not drawn")

        let g0 = PrintPageGeometry(paper: paper, imageable: narrow,
                                   metrics: metrics)
        guard let l0 = makeLayout(f, g0.brdGeom(tabSize: 4)) else {
            MacTest.expect(false, "footer control layout"); return
        }
        defer { brd_print_layout_destroy(l0) }
        guard let rep0 = render(l0, page: 1, total: 12, geometry: g0,
                                syntaxColors: false) else {
            MacTest.expect(false, "footer control render"); return
        }
        let h0 = rep0.pixelsHigh
        let c0 = h0 - Int(((g0.footerGap + g0.lineH) / s).rounded(.up))
        MacTest.expect(ink(rep0, x0: 0, y0: c0,
                           x1: rep0.pixelsWide, y1: h0).count > 0,
                       "control footer draws on a wide page")
    }

    static func testShapeCacheHitsAndCap() {
        let font = CTFontCreateWithName("Menlo" as CFString, 12, nil)
        let cache = CoreTextGrid.UnitShapeCache(capacity: 2)
        let dummy = CoreTextGrid.UnitShape(
            glyphs: [0], advances: [.zero], runs: [(font, 0, 1)])
        var made = 0
        func shape(_ units: [UniChar]) -> CoreTextGrid.UnitShape? {
            cache.shape(for: units, font: font) {
                made += 1
                return dummy
            }
        }
        _ = shape([65])
        _ = shape([65])
        MacTest.expectEq(made, 1, "shape cache reuses a hit")
        MacTest.expectEq(cache.count, 1, "shape cache holds one entry")
        _ = shape([66])
        _ = shape([67])
        MacTest.expectEq(cache.count, 2, "shape cache stops at capacity")
        _ = shape([68])
        MacTest.expectEq(made, 4, "closed cache still shapes misses")
        MacTest.expectEq(cache.count, 2, "closed cache does not grow")
    }

    static func testShapeCacheFallbackBypass() {
        let font = CTFontCreateWithName("Menlo" as CFString, 12, nil)
        guard let shape = CoreTextGrid.makeShape([0x4E2D], font: font) else {
            MacTest.expect(false, "fallback shape")
            return
        }
        let cache = CoreTextGrid.UnitShapeCache()
        var made = 0
        _ = cache.shape(for: [0x4E2D], font: font) {
            made += 1
            return shape
        }
        MacTest.expectEq(made, 1, "fallback shape shaped once")
        MacTest.expectEq(cache.count, 0, "fallback shape is not cached")
    }

    static func testShapeCacheIntegration() {
        guard let f = makeFixture("aaaaaaaa\n") else {
            MacTest.expect(false, "cache integration fixture")
            return
        }
        defer { close(f) }
        let g = geometry()
        guard let l = makeLayout(f, g.brdGeom(tabSize: 4)) else {
            MacTest.expect(false, "cache integration layout")
            return
        }
        defer { brd_print_layout_destroy(l) }
        let cache = CoreTextGrid.UnitShapeCache()
        MacTest.expect(rawPage(l, page: 1, total: 1, geometry: g,
                               syntaxColors: false, pageNumbers: false,
                               cache: cache) != nil,
                       "cache integration render")
        MacTest.expectEq(cache.count, 1, "drawPage consults the shape cache")
    }

    static func testPainterCacheParity() {
        func parity(_ text: String, _ lang: BrdLang?, _ colors: Bool,
                    _ name: String) {
            guard let f = makeFixture(text) else {
                MacTest.expect(false, "\(name) fixture")
                return
            }
            defer { close(f) }
            let g = geometry()
            guard let l = makeLayout(f, g.brdGeom(tabSize: 4), lang: lang) else {
                MacTest.expect(false, "\(name) layout")
                return
            }
            defer { brd_print_layout_destroy(l) }
            guard let off = rawPage(l, page: 1, total: 1, geometry: g,
                                    syntaxColors: colors, pageNumbers: false,
                                    cache: nil),
                  let on = rawPage(l, page: 1, total: 1, geometry: g,
                                   syntaxColors: colors, pageNumbers: false,
                                   cache: CoreTextGrid.UnitShapeCache()) else {
                MacTest.expect(false, "\(name) render")
                return
            }
            MacTest.expect(off == on, "\(name) cache pixels identical")
        }
        parity("A а 中 e\u{301} 👍🏽 \u{7} A\n", nil, false, "unicode")
        parity("int a = 42; // k\n", BRD_LANG_CS, true, "styled")
    }

    static func testGlyphBatchParity() {
        func parity(_ text: String, _ lang: BrdLang?, _ colors: Bool,
                    _ numbers: Bool, _ name: String) {
            guard let f = makeFixture(text) else {
                MacTest.expect(false, "\(name) fixture")
                return
            }
            defer { close(f) }
            let g = geometry()
            guard let l = makeLayout(f, g.brdGeom(tabSize: 4), lang: lang) else {
                MacTest.expect(false, "\(name) layout")
                return
            }
            defer { brd_print_layout_destroy(l) }
            var base: [UInt8]? = nil
            var index = 0
            for cacheOn in [false, true] {
                for batchOn in [false, true] {
                    guard let raw = rawPage(
                        l, page: 1, total: 1, geometry: g,
                        syntaxColors: colors, pageNumbers: numbers,
                        cache: cacheOn
                            ? CoreTextGrid.UnitShapeCache() : nil,
                        batch: batchOn ? CoreTextGrid.GlyphBatch() : nil)
                    else {
                        MacTest.expect(false, "\(name) render \(index)")
                        return
                    }
                    if let b = base {
                        MacTest.expect(raw == b,
                                       "\(name) batch/cache matrix \(index)")
                    } else {
                        base = raw
                    }
                    index += 1
                }
            }
        }
        parity("A а 中 e\u{301} 👍🏽 \u{7} A\n", nil, false, false, "unicode")
        parity("A а 中 e\u{301} 👨‍👩‍👧 \u{7} A\n", nil, false, false, "gb11")
        parity("A \u{0604} B\n", nil, false, false, "wide fallback")
        parity("int a = 42; // k\n", BRD_LANG_CS, true, false, "styled")
        parity("int a = 42;\n\n// trailing comment\n",
               BRD_LANG_CS, true, true, "rows-footer")
    }

    static func testGlyphBatchSplits() {
        func pageBatch(_ text: String, lang: BrdLang?, colors: Bool,
                       numbers: Bool) -> CoreTextGrid.GlyphBatch? {
            guard let f = makeFixture(text) else {
                MacTest.expect(false, "batch split fixture")
                return nil
            }
            defer { close(f) }
            let g = geometry()
            guard let l = makeLayout(f, g.brdGeom(tabSize: 4), lang: lang) else {
                MacTest.expect(false, "batch split layout")
                return nil
            }
            defer { brd_print_layout_destroy(l) }
            let batch = CoreTextGrid.GlyphBatch()
            guard rawPage(l, page: 1, total: 1, geometry: g,
                          syntaxColors: colors, pageNumbers: numbers,
                          cache: CoreTextGrid.UnitShapeCache(),
                          batch: batch) != nil else {
                MacTest.expect(false, "batch split render")
                return nil
            }
            return batch
        }
        let mono = pageBatch("aaaaaaaaaa\n", lang: nil, colors: false,
                             numbers: false)
        MacTest.expectEq(mono?.drawCalls, 1, "mono row is one draw call")
        MacTest.expectEq(mono?.glyphCount, 10, "mono row glyph count")

        let rows = pageBatch("aaaa\n\nbbbb\n", lang: nil, colors: false,
                             numbers: false)
        MacTest.expectEq(rows?.drawCalls, 2,
                         "blank row skipped, non-empty rows flush")
        MacTest.expectEq(rows?.glyphCount, 8, "multi-row glyph count")

        let styled = pageBatch("int a = 42; // k\n", lang: BRD_LANG_CS,
                               colors: true, numbers: false)
        MacTest.expectEq(styled?.glyphCount, 16, "styled glyph count")
        if let styled = styled {
            MacTest.expect(styled.drawCalls > 1,
                           "styled row splits on style changes")
            MacTest.expect(styled.drawCalls < styled.glyphCount,
                           "styled row still batches within a style")
        }

        let gb11 = pageBatch("👨‍👩‍👧\n", lang: nil, colors: false,
                             numbers: false)
        MacTest.expect((gb11?.glyphCount ?? 0) > 1,
                       "GB11 cluster draws more than one glyph")

        let metrics = GridMetrics.make(size: 12,
                                       scale: PrintPageGeometry.units)
        let u16: [UniChar] = [65, 66, 67, 68]
        var clusters: [RowDisplayData.Cluster] = []
        for i in 0..<4 {
            clusters.append(RowDisplayData.Cluster(
                byteOff: UInt32(i), firstCell: UInt32(i), cells: 1,
                u16Off: UInt32(i), u16Len: 1))
        }
        let color = CGColor(gray: 0, alpha: 1)
        let batch = CoreTextGrid.GlyphBatch()
        guard let _ = bitmapBytes(width: 100, height: 40, { ctx in
            CoreTextGrid.drawClusters(
                ctx: ctx, metrics: metrics, u16: u16,
                clusters: clusters, styles: [1, 1, 2, 2],
                originX: 0, baselineY: 20, cellBase: 0,
                hScroll: 0, clipEndCell: 10, cache: nil, batch: batch,
                colorForStyle: { _ in color })
        }) else {
            MacTest.expect(false, "style split context")
            return
        }
        MacTest.expectEq(batch.drawCalls, 1,
                         "style change flushes first segment")
        MacTest.expectEq(batch.glyphCount, 2, "first segment glyph count")
        guard let _ = bitmapBytes(width: 100, height: 40, { ctx in
            batch.flush(ctx: ctx)
        }) else { return }
        MacTest.expectEq(batch.drawCalls, 2,
                         "two style segments, two draw calls")
        MacTest.expectEq(batch.glyphCount, 4, "two segments glyph count")
        guard let _ = bitmapBytes(width: 100, height: 40, { ctx in
            batch.flush(ctx: ctx)
        }) else { return }
        MacTest.expectEq(batch.drawCalls, 2, "empty flush is a no-op")
        MacTest.expectEq(batch.glyphCount, 4, "empty flush keeps count")
    }

    static func testGlyphBatchMultiRun() {
        let fontSmall = CTFontCreateWithName("Menlo" as CFString, 12, nil)
        let fontBig = CTFontCreateWithName("Menlo" as CFString, 18, nil)
        guard let sA = CoreTextGrid.makeShape([65], font: fontSmall),
              let sB = CoreTextGrid.makeShape([66], font: fontBig),
              let gA = sA.glyphs.first, let gB = sB.glyphs.first,
              let aA = sA.advances.first, let aB = sB.advances.first else {
            MacTest.expect(false, "multi-run shapes")
            return
        }
        let w = 120, h = 60
        let x: CGFloat = 10, boxW: CGFloat = 60, baseline: CGFloat = 30
        let shape = CoreTextGrid.UnitShape(
            glyphs: [gA, gB], advances: [aA, aB],
            runs: [(fontSmall, 0, 1), (fontBig, 1, 1)],
            offsets: [CGPoint(x: 0, y: 0),
                      CGPoint(x: boxW - aB.width, y: 0)])
        let color = CGColor(gray: 0, alpha: 1)
        guard let batched = bitmapBytes(width: w, height: h, { ctx in
            ctx.setFillColor(color)
            let batch = CoreTextGrid.GlyphBatch()
            batch.append(shape: shape, x: x, baselineY: baseline, ctx: ctx)
            batch.flush(ctx: ctx)
        }), let legacy = bitmapBytes(width: w, height: h, { ctx in
            ctx.setFillColor(color)
            ctx.textMatrix = .identity
            ctx.textPosition = .zero
            var g0 = gA
            var p0 = CGPoint(x: x, y: baseline)
            CTFontDrawGlyphs(fontSmall, &g0, &p0, 1, ctx)
            var g1 = gB
            var p1 = CGPoint(x: x + boxW - aB.width, y: baseline)
            CTFontDrawGlyphs(fontBig, &g1, &p1, 1, ctx)
        }) else {
            MacTest.expect(false, "multi-run contexts")
            return
        }
        MacTest.expect(batched == legacy, "multi-run positions match")
    }

    static func testGlyphBatchPDFExtraction() {
        guard let f = makeFixture("int a = 42; // k\n") else {
            MacTest.expect(false, "batch PDF fixture")
            return
        }
        defer { close(f) }
        let g = geometry()
        guard let l = makeLayout(f, g.brdGeom(tabSize: 4),
                                 lang: BRD_LANG_CS) else {
            MacTest.expect(false, "batch PDF layout")
            return
        }
        defer { brd_print_layout_destroy(l) }
        func text(_ batch: CoreTextGrid.GlyphBatch?) -> String? {
            let url = tempPDF("batch")
            defer { try? FileManager.default.removeItem(at: url) }
            let s = PrintPageGeometry.units
            var box = CGRect(x: 0, y: 0, width: g.imgW / s,
                             height: g.imgH / s)
            guard let ctx = CGContext(url as CFURL, mediaBox: &box, nil)
            else { return nil }
            var spans: UnsafeMutablePointer<BrdPrintSpanStyle>? = nil
            var spanCount: UInt32 = 0
            if brd_print_page_spans(l, 1, &spans, &spanCount)
                != BRD_PRINT_SPANS_OK {
                spanCount = 0
            }
            defer { free(spans) }
            ctx.beginPDFPage(nil)
            ctx.scaleBy(x: 1 / s, y: 1 / s)
            let style = BrdPrintStyle(syntax_colors: true,
                                      page_numbers: true)
            PrintPainter.drawPage(ctx: ctx, context: .init(
                layout: l, page: 1, totalPages: 1,
                geometry: g, style: style,
                fontName: "Menlo", fontPt: 12,
                spans: spans, spanCount: spanCount),
                cache: CoreTextGrid.UnitShapeCache(), batch: batch)
            ctx.endPDFPage()
            ctx.closePDF()
            return PDFDocument(url: url)?.string
        }
        let legacy = text(nil)
        let batched = text(CoreTextGrid.GlyphBatch())
        MacTest.expect(legacy != nil && batched != nil,
                       "batch PDF text extracted")
        MacTest.expect(legacy == batched,
                       "batch PDF extraction identical")
        if let legacy = legacy {
            MacTest.expect(legacy.contains("int a = 42"),
                           "batch PDF keeps spaces and words")
        }
    }

    static func testContinuationRow() {
        let g = geometry()
        let geom = g.brdGeom(tabSize: 4)
        let text = String(repeating: "M", count: Int(geom.columns) + 8) + "\n"
        guard let f = makeFixture(text) else {
            MacTest.expect(false, "wrap fixture"); return
        }
        defer { close(f) }
        guard let l = makeLayout(f, geom) else {
            MacTest.expect(false, "wrap layout"); return
        }
        defer { brd_print_layout_destroy(l) }

        var row = BrdWrapRow()
        MacTest.expect(brd_print_row_at(l, 1, 1, &row),
                       "long line wraps to a continuation row")
        MacTest.expectEq(row.start_cell, geom.columns,
                         "continuation starts at the wrap cell")

        guard let rep = render(l, page: 1, total: 1, geometry: g,
                               syntaxColors: false, pageNumbers: false) else {
            MacTest.expect(false, "wrap render"); return
        }
        let metrics = GridMetrics.make(size: 12, scale: PrintPageGeometry.units)
        let cellW = metrics.cellW / PrintPageGeometry.units
        let lineH = metrics.lineH / PrintPageGeometry.units
        let inkRow1 = ink(rep, x0: 0, y0: Int(lineH) + 1,
                          x1: Int(cellW * 2) + 1, y1: Int(lineH * 2) + 1)
        MacTest.expect(inkRow1.count > 4,
                       "continuation row is rebased to the page left edge")
    }

    static func testSyntaxColors() {
        guard let f = makeFixture("int a = 42; // k\n") else {
            MacTest.expect(false, "syntax fixture"); return
        }
        defer { close(f) }
        let g = geometry()
        let geom = g.brdGeom(tabSize: 4)
        guard let l = makeLayout(f, geom, lang: BRD_LANG_CS) else {
            MacTest.expect(false, "syntax layout"); return
        }
        defer { brd_print_layout_destroy(l) }

        let metrics = GridMetrics.make(size: 12, scale: PrintPageGeometry.units)
        let cellW = metrics.cellW / PrintPageGeometry.units
        let lineH = metrics.lineH / PrintPageGeometry.units
        let x0 = Int(cellW * 12), x1 = Int(cellW * 20)
        let y0 = 0, y1 = Int(lineH) + 1

        guard let color = render(l, page: 1, total: 1, geometry: g,
                                 syntaxColors: true, pageNumbers: false) else {
            MacTest.expect(false, "colour render"); return
        }
        let cInk = ink(color, x0: x0, y0: y0, x1: x1, y1: y1)
        MacTest.expect(cInk.count > 4, "comment spans painted in colour")
        MacTest.expect(cInk.g > cInk.r + 0.03 && cInk.g > cInk.b + 0.03,
                       "comment uses the green syntax slot")

        guard let mono = render(l, page: 1, total: 1, geometry: g,
                                syntaxColors: false, pageNumbers: false) else {
            MacTest.expect(false, "mono render"); return
        }
        let mInk = ink(mono, x0: x0, y0: y0, x1: x1, y1: y1)
        MacTest.expect(mInk.count > 4, "mono comment still has ink")
        let spread = max(mInk.r, max(mInk.g, mInk.b))
            - min(mInk.r, min(mInk.g, mInk.b))
        MacTest.expect(spread < 0.06, "mono ink is neutral black")
    }

    /* A wrap continuation inside a block comment keeps the lex style:
     * the row slice offset and the span's line scoping both go through
     * brd_print_row_clusters. */
    static func testWrappedRowSpans() {
        let metrics = GridMetrics.make(size: 12, scale: PrintPageGeometry.units)
        let narrow = CGRect(x: 18, y: 41,
                            width: 20 * metrics.cellW / PrintPageGeometry.units
                                   + 0.5,
                            height: 783)
        let g = PrintPageGeometry(paper: paper, imageable: narrow,
                                  metrics: metrics)
        let geom = g.brdGeom(tabSize: 4)
        MacTest.expectEq(geom.columns, 20, "narrow grid holds 20 columns")

        let text = "/*\n" + String(repeating: "x", count: 45) + "\n*/\n"
        guard let f = makeFixture(text) else {
            MacTest.expect(false, "wrapped span fixture"); return
        }
        defer { close(f) }
        guard let l = makeLayout(f, geom, lang: BRD_LANG_CS) else {
            MacTest.expect(false, "wrapped span layout"); return
        }
        defer { brd_print_layout_destroy(l) }

        var row = BrdWrapRow()
        MacTest.expect(brd_print_row_at(l, 1, 2, &row),
                       "comment line wraps to a continuation row")
        MacTest.expectEq(row.line, 1, "row 2 belongs to the comment line")
        MacTest.expectEq(row.start_cell, geom.columns,
                         "continuation starts at the wrap cell")

        let cellW = metrics.cellW / PrintPageGeometry.units
        let lineH = metrics.lineH / PrintPageGeometry.units
        let x0 = 0, x1 = Int(cellW * 4) + 1
        let y0 = Int(lineH * 2) + 1, y1 = Int(lineH * 3) + 1

        guard let color = render(l, page: 1, total: 1, geometry: g,
                                 syntaxColors: true, pageNumbers: false) else {
            MacTest.expect(false, "wrapped span render"); return
        }
        let cInk = ink(color, x0: x0, y0: y0, x1: x1, y1: y1)
        MacTest.expect(cInk.count > 4, "continuation row has ink")
        MacTest.expect(cInk.g > cInk.r + 0.03 && cInk.g > cInk.b + 0.03,
                       "wrapped comment keeps its green span")

        guard let mono = render(l, page: 1, total: 1, geometry: g,
                                syntaxColors: false, pageNumbers: false) else {
            MacTest.expect(false, "wrapped mono render"); return
        }
        let mInk = ink(mono, x0: x0, y0: y0, x1: x1, y1: y1)
        let spread = max(mInk.r, max(mInk.g, mInk.b))
            - min(mInk.r, min(mInk.g, mInk.b))
        MacTest.expect(mInk.count > 4 && spread < 0.06,
                       "wrapped row mono ink stays neutral")
    }

    // MARK: - Far page lex state

    static func testFarPageSpans() {
        var text = "/*\n"
        for _ in 1..<3000 { text += "x\n" }
        text += "*/"
        guard let f = makeFixture(text) else {
            MacTest.expect(false, "far page fixture"); return
        }
        defer { close(f) }
        var geom = BrdPrintGeom(columns: 20, rows_per_page: 10, tab_size: 4)
        _ = brd_lex_attach_ex(f.doc, BRD_LANG_CS)
        guard let l = brd_print_layout_create(f.doc, &geom, nil,
                                              mac_vmem_ops()) else {
            MacTest.expect(false, "far page layout"); return
        }
        defer { brd_print_layout_destroy(l) }
        MacTest.expect(brd_print_page_count(l) >= 251, "far page exists")

        var spans: UnsafeMutablePointer<BrdPrintSpanStyle>? = nil
        var n: UInt32 = 0
        let r = brd_print_page_spans(l, 250, &spans, &n)
        MacTest.expectEq(r.rawValue, BRD_PRINT_SPANS_OK.rawValue,
                         "far page spans OK")
        var found = 0
        for i in 0..<Int(n) {
            if let s = spans, s[i].style == 2,
               s[i].line >= 2490, s[i].line <= 2499 {
                found += 1
            }
        }
        MacTest.expect(found >= 10,
                       "far page requested first keeps its block comment")
        free(spans)
    }

    // MARK: - Snapshot

    static func testSnapshotVersion() {
        guard let f = makeFixture("x\ny") else {
            MacTest.expect(false, "snapshot fixture"); return
        }
        defer { close(f) }
        var g = BrdPrintGeom(columns: 20, rows_per_page: 2, tab_size: 4)
        guard let l = brd_print_layout_create(f.doc, &g, nil, mac_vmem_ops()) else {
            MacTest.expect(false, "snapshot layout"); return
        }
        defer { brd_print_layout_destroy(l) }
        let version = brd_print_content_version(l)
        MacTest.expectEq(version, f.doc.pointee.content_version,
                         "layout captures the source version")

        var ei = BrdEditInfo()
        var nr: Int32 = 0
        var nc: Int32 = 0
        MacTest.expect(brd_doc_insert_cp(f.doc, 0, 0, 0x41, &ei, &nr, &nc),
                       "source edit after snapshot")
        MacTest.expect(f.doc.pointee.content_version != version,
                       "source version moved")
        MacTest.expectEq(brd_print_content_version(l), version,
                         "layout version stays at the snapshot")
        var row = BrdWrapRow()
        MacTest.expect(brd_print_row_at(l, 1, 0, &row), "snapshot row readable")
        MacTest.expectEq(row.end_byte, UInt32(1), "snapshot keeps the old text")
    }

    // MARK: - Frontend

    static func makeJob(_ f: Fixture, style: BrdPrintStyle =
                        BrdPrintStyle(syntax_colors: false, page_numbers: true))
        -> PrintJob {
        PrintJob(doc: f.doc, fontName: "Menlo", fontPt: 12, style: style)
    }

    static func pdfInfo(_ url: URL, first: Int? = nil, last: Int? = nil)
        -> NSPrintInfo {
        let info = NSPrintInfo()
        info.paperSize = NSSize(width: 595, height: 842)
        info.topMargin = 0
        info.bottomMargin = 0
        info.leftMargin = 0
        info.rightMargin = 0
        info.isHorizontallyCentered = false
        info.isVerticallyCentered = false
        info.horizontalPagination = .clip
        info.verticalPagination = .clip
        info.jobDisposition = .save
        info.dictionary()[NSPrintInfo.AttributeKey.jobSavingURL] = url
        if let first = first {
            info.dictionary()[NSPrintInfo.AttributeKey.firstPage] = first
        }
        if let last = last {
            info.dictionary()[NSPrintInfo.AttributeKey.lastPage] = last
        }
        return info
    }

    static func geometry(for info: NSPrintInfo,
                         margins: PrintMargins = .zero) -> PrintPageGeometry {
        let metrics = GridMetrics.make(size: 12, scale: PrintPageGeometry.units)
        return PrintPageGeometry.make(info: info, metrics: metrics,
                                      margins: margins)
    }

    static func testJobLRU() {
        guard let f = makeFixture(String(repeating: "line\n", count: 30)) else {
            MacTest.expect(false, "job fixture"); return
        }
        defer { close(f) }
        let job = makeJob(f)
        defer { job.destroy() }
        let a = geometry()
        let metrics = GridMetrics.make(size: 12, scale: PrintPageGeometry.units)
        let b = PrintPageGeometry(
            paper: CGSize(width: 500, height: 600),
            imageable: CGRect(x: 0, y: 0, width: 500, height: 600),
            metrics: metrics)

        MacTest.expect(job.update(geometry: a), "job first layout")
        let first = job.layout
        MacTest.expect(first != nil && job.pageCount > 0, "job pages")
        MacTest.expect(job.update(geometry: a), "job same geometry")
        MacTest.expect(job.layout == first, "job reuses the same layout")

        MacTest.expect(job.update(geometry: b), "job second geometry")
        let second = job.layout
        MacTest.expect(second != nil && second != first, "job builds a new layout")
        MacTest.expect(job.update(geometry: a), "job returns to the first geometry")
        MacTest.expect(job.layout == first, "job LRU serves the base layout")
    }

    /* The controller's deinit fallback may run off the main thread; the
     * job frees its private core objects on the calling thread. */
    static func testDestroyOffMain() {
        guard let f = makeFixture(String(repeating: "line\n", count: 30)) else {
            MacTest.expect(false, "off-main destroy fixture"); return
        }
        defer { close(f) }
        let job = makeJob(f)
        MacTest.expect(job.update(geometry: geometry()),
                       "off-main destroy layout")
        MacTest.expect(job.layout != nil, "off-main destroy has a layout")
        let done = DispatchSemaphore(value: 0)
        DispatchQueue.global().async {
            job.destroy()
            job.destroy()
            done.signal()
        }
        _ = done.wait(timeout: .now() + 5)
        MacTest.expect(job.layout == nil, "off-main destroy clears the layout")
        MacTest.expectEq(job.pageCount, 0, "off-main destroy clears pages")
    }

    /* A cache hit refreshes the entry: the cold geometry is evicted, not
     * the one used a moment ago. Relayout counts are the signal — a freed
     * layout's address can be reused by the rebuild. */
    static func testJobLRURefresh() {
        guard let f = makeFixture(String(repeating: "line\n", count: 30)) else {
            MacTest.expect(false, "lru refresh fixture"); return
        }
        defer { close(f) }
        let job = makeJob(f)
        defer { job.destroy() }
        var relayouts = 0
        job.onRelayout = { _, _ in relayouts += 1 }
        let metrics = GridMetrics.make(size: 12, scale: PrintPageGeometry.units)
        func page(_ w: CGFloat, _ h: CGFloat) -> PrintPageGeometry {
            PrintPageGeometry(paper: CGSize(width: w, height: h),
                              imageable: CGRect(x: 0, y: 0, width: w, height: h),
                              metrics: metrics)
        }
        let a = geometry()
        let b = page(500, 600)
        let c = page(450, 650)
        let d = page(400, 500)

        MacTest.expect(job.update(geometry: a), "lru base")
        MacTest.expect(job.update(geometry: b), "lru second")
        let layoutB = job.layout
        MacTest.expect(job.update(geometry: c), "lru third")
        let afterThree = relayouts
        MacTest.expect(afterThree == 3, "three layouts measured")

        MacTest.expect(job.update(geometry: b), "lru hit b")
        MacTest.expect(job.layout == layoutB, "lru hit serves the cached layout")
        MacTest.expect(relayouts == afterThree, "a cache hit does not relayout")

        MacTest.expect(job.update(geometry: d), "lru fourth evicts the cold one")
        let afterFour = relayouts
        MacTest.expect(afterFour == afterThree + 1, "new geometry relayouts")

        MacTest.expect(job.update(geometry: b), "lru b survives the eviction")
        MacTest.expect(job.layout == layoutB, "lru refreshed b stayed cached")
        MacTest.expect(relayouts == afterFour, "refreshed b is still a hit")

        MacTest.expect(job.update(geometry: c), "lru c was evicted")
        MacTest.expect(relayouts == afterFour + 1,
                       "evicted geometry relayouts")
    }

    /* The job keeps the last page's syntax spans: the panel preview
     * redraws the same page, and the core would rebuild the array on
     * every call. Another page or a new layout drops the cache. */
    static func testSpansCache() {
        var text = ""
        for i in 0..<120 { text += "int v\(i) = \(i); // comment \(i)\n" }
        guard let f = makeFixture(text) else {
            MacTest.expect(false, "spans cache fixture"); return
        }
        defer { close(f) }
        _ = brd_lex_attach_ex(f.doc, BRD_LANG_CS)
        let job = makeJob(f, style: BrdPrintStyle(syntax_colors: true,
                                                  page_numbers: true))
        defer { job.destroy() }
        let g = geometry()
        MacTest.expect(job.update(geometry: g), "spans cache layout")
        MacTest.expect(job.pageCount >= 3, "spans cache needs three pages")

        let first = job.pageSpans(1)
        MacTest.expect(first.count > 0, "page 1 has syntax spans")
        let again = job.pageSpans(1)
        MacTest.expect(again.spans == first.spans && again.count == first.count,
                       "same page reuses the cached spans")

        let last = job.pageSpans(job.pageCount)
        MacTest.expect(last.count > 0 && last.count != first.count,
                       "another page rebuilds the spans")

        /* A geometry switch drops the cache: the narrow page holds fewer
         * source lines, so its span set differs. */
        let metrics = GridMetrics.make(size: 12, scale: PrintPageGeometry.units)
        let narrow = PrintPageGeometry(
            paper: paper,
            imageable: CGRect(x: 18, y: 41,
                              width: 20 * metrics.cellW
                                  / PrintPageGeometry.units + 0.5,
                              height: 783),
            metrics: metrics)
        MacTest.expect(job.update(geometry: narrow), "spans cache relayout")
        let narrowFirst = job.pageSpans(1)
        MacTest.expect(narrowFirst.count > 0 && narrowFirst.count != first.count,
                       "new layout rebuilds the spans")
        let narrowAgain = job.pageSpans(1)
        MacTest.expect(narrowAgain.spans == narrowFirst.spans,
                       "new layout caches its own spans")

        if let layout = job.layout {
            let cachedStart = CFAbsoluteTimeGetCurrent()
            for _ in 0..<100 { _ = job.pageSpans(1) }
            let cachedMs = (CFAbsoluteTimeGetCurrent() - cachedStart) * 1000
            var direct: UnsafeMutablePointer<BrdPrintSpanStyle>? = nil
            var count: UInt32 = 0
            let directStart = CFAbsoluteTimeGetCurrent()
            for _ in 0..<100 {
                _ = brd_print_page_spans(layout, 1, &direct, &count)
                free(direct)
            }
            let directMs = (CFAbsoluteTimeGetCurrent() - directStart) * 1000
            print("print spans: cached100="
                  + "\(String(format: "%.2f", cachedMs))ms direct100="
                  + "\(String(format: "%.2f", directMs))ms")
        }
    }

    static func testJobVersion() {
        guard let f = makeFixture("x\ny") else {
            MacTest.expect(false, "job version fixture"); return
        }
        defer { close(f) }
        let job = makeJob(f)
        defer { job.destroy() }
        let g = geometry()
        MacTest.expect(job.update(geometry: g), "job version layout")
        let version = job.snapshotVersion
        let pages = job.pageCount

        var ei = BrdEditInfo()
        var nr: Int32 = 0
        var nc: Int32 = 0
        MacTest.expect(brd_doc_insert_cp(f.doc, 0, 0, 0x41, &ei, &nr, &nc),
                       "job source edit")
        MacTest.expect(job.update(geometry: g), "job survives a source edit")
        MacTest.expectEq(job.snapshotVersion, version, "job snapshot version fixed")
        MacTest.expectEq(job.pageCount, pages, "job page count stays on the snapshot")
    }

    static func testViewContract() {
        guard let f = makeFixture(String(repeating: "line\n", count: 120)) else {
            MacTest.expect(false, "view fixture"); return
        }
        defer { close(f) }
        let job = makeJob(f)
        defer { job.destroy() }
        let url = FileManager.default.temporaryDirectory
            .appendingPathComponent("bred4-print-contract.pdf")
        let info = pdfInfo(url)
        let view = PrintView(frame: .zero, job: job, printInfo: info)

        var range = NSRange()
        MacTest.expect(view.knowsPageRange(&range), "view knows its page range")
        MacTest.expectEq(range.location, 1, "view range is 1-based")
        MacTest.expectEq(range.length, Int(job.pageCount), "view range length")
        MacTest.expect(job.pageCount >= 2, "view contract needs two pages")

        let g = geometry(for: info)
        let pageH = g.imgH / PrintPageGeometry.units
        MacTest.expectEq(view.rectForPage(1).minY, 0, "page 1 starts at the bottom")
        MacTest.expectEq(view.rectForPage(2).minY, pageH,
                         "page 2 is the next stripe")
        MacTest.expectEq(view.rectForPage(1).height, pageH, "stripe height")
        MacTest.expectEq(view.frame.height, pageH * CGFloat(job.pageCount),
                         "frame height covers every page")
    }

    static func testViewContractMargins() {
        guard let f = makeFixture(String(repeating: "line\n", count: 120)) else {
            MacTest.expect(false, "margin view fixture"); return
        }
        defer { close(f) }
        let job = makeJob(f)
        defer { job.destroy() }
        job.margins = .standard
        let url = FileManager.default.temporaryDirectory
            .appendingPathComponent("bred4-print-contract-margins.pdf")
        let info = pdfInfo(url)
        let view = PrintView(frame: .zero, job: job, printInfo: info)

        var range = NSRange()
        MacTest.expect(view.knowsPageRange(&range),
                       "margin view knows its page range")
        MacTest.expect(job.pageCount >= 2, "margin view needs two pages")
        let g = geometry(for: info, margins: .standard)
        MacTest.expect(g.insetX > 0 && g.insetY > 0,
                       "margin view geometry has insets")
        let s = PrintPageGeometry.units
        let pageH = g.imgH / s
        MacTest.expectEq(view.rectForPage(1).minY, 0,
                         "margin page 1 starts at the bottom")
        MacTest.expectEq(view.rectForPage(2).minY, pageH,
                         "margin page 2 is the next stripe")
        MacTest.expectEq(view.rectForPage(1).height, pageH,
                         "margin stripe height stays the imageable height")
        MacTest.expectEq(view.rectForPage(1).width, g.imgW / s,
                         "margin stripe width stays the imageable width")
        MacTest.expectEq(view.frame.height, pageH * CGFloat(job.pageCount),
                         "margin frame covers every page")
    }

    static func testSettingsPrint() {
        let dir = FileManager.default.temporaryDirectory
            .appendingPathComponent("bred4-print-settings-\(UUID().uuidString)")
        try? FileManager.default.createDirectory(at: dir,
                                                 withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: dir) }
        let file = dir.appendingPathComponent("settings.ini")
        guard let store = SettingsStore(fileURL: file) else {
            MacTest.expect(false, "print settings store"); return
        }
        MacTest.expect(!store.values.printSyntaxColors, "print syntax colors default off")
        MacTest.expect(store.values.printPageNumbers, "print footer default on")
        MacTest.expectEq(store.values.printMarginXmm, PrintMargins.standard.xMM,
                         "print margin x default")
        MacTest.expectEq(store.values.printMarginYmm, PrintMargins.standard.yMM,
                         "print margin y default")
        store.update {
            $0.printSyntaxColors = true
            $0.printPageNumbers = false
            $0.printMarginXmm = 33
            $0.printMarginYmm = 12
        }
        guard let reloaded = SettingsStore(fileURL: file) else {
            MacTest.expect(false, "print settings reload"); return
        }
        MacTest.expect(reloaded.values.printSyntaxColors, "print syntax colors persisted")
        MacTest.expect(!reloaded.values.printPageNumbers, "print footer persisted")
        MacTest.expectEq(reloaded.values.printMarginXmm, Int32(33),
                         "print margin x persisted")
        MacTest.expectEq(reloaded.values.printMarginYmm, Int32(12),
                         "print margin y persisted")

        let raw = (try? String(contentsOf: file, encoding: .utf8)) ?? ""
        let printSection = raw.components(separatedBy: "[print]\n").last ?? ""
        MacTest.expect(printSection.contains("print_margin_x_mm=33"),
                       "print margin x is written under [print]")
        MacTest.expect(printSection.contains("print_margin_y_mm=12"),
                       "print margin y is written under [print]")

        store.update {
            $0.printMarginXmm = 51
            $0.printMarginYmm = -1
        }
        guard let clamped = SettingsStore(fileURL: file) else {
            MacTest.expect(false, "print margin clamp reload"); return
        }
        MacTest.expectEq(clamped.values.printMarginXmm, Int32(50),
                         "programmatic margin clamps high")
        MacTest.expectEq(clamped.values.printMarginYmm, Int32(0),
                         "programmatic margin clamps low")

        let invalid = dir.appendingPathComponent("invalid-margins.ini")
        let invalidText = "version=1\n[print]\n"
            + "print_margin_x_mm=51\nprint_margin_y_mm=-1\n"
        try? Data(invalidText.utf8).write(to: invalid)
        guard let invalidStore = SettingsStore(fileURL: invalid) else {
            MacTest.expect(false, "invalid margins store"); return
        }
        MacTest.expectEq(invalidStore.values.printMarginXmm,
                         PrintMargins.standard.xMM,
                         "out-of-range margin keeps the default")
        MacTest.expectEq(invalidStore.values.printMarginYmm,
                         PrintMargins.standard.yMM,
                         "negative margin keeps the default")

        let garbage = dir.appendingPathComponent("garbage-margins.ini")
        let garbageText = "version=1\n[print]\n"
            + "print_margin_x_mm=abc\nprint_margin_y_mm=999999999999999999\n"
        try? Data(garbageText.utf8).write(to: garbage)
        guard let garbageStore = SettingsStore(fileURL: garbage) else {
            MacTest.expect(false, "garbage margins store"); return
        }
        MacTest.expectEq(garbageStore.values.printMarginXmm,
                         PrintMargins.standard.xMM,
                         "garbage margin keeps the default")
        MacTest.expectEq(garbageStore.values.printMarginYmm,
                         PrintMargins.standard.yMM,
                         "overflow margin keeps the default")
    }

    static func runPDF(text: String, url: URL, first: Int? = nil,
                       last: Int? = nil) -> (Bool, PrintJob?, Fixture?) {
        guard let f = makeFixture(text) else { return (false, nil, nil) }
        let job = makeJob(f)
        let info = pdfInfo(url, first: first, last: last)
        guard job.update(geometry: geometry(for: info)) else {
            job.destroy()
            return (false, job, f)
        }
        let view = PrintView(frame: .zero, job: job, printInfo: info)
        let op = NSPrintOperation(view: view, printInfo: info)
        view.fallbackInfo = op.printInfo
        op.showsPrintPanel = false
        op.showsProgressPanel = false
        let ok = op.run()
        return (ok, job, f)
    }

    static func testE2EPDF() {
        let url = FileManager.default.temporaryDirectory
            .appendingPathComponent("bred4-print-e2e-\(UUID().uuidString).pdf")
        defer { try? FileManager.default.removeItem(at: url) }
        let (ok, job, fixture) = runPDF(text: "Hello\nмир\n你好\n", url: url)
        guard let job = job, let fixture = fixture else {
            MacTest.expect(false, "e2e fixture"); return
        }
        defer {
            job.destroy()
            close(fixture)
        }
        MacTest.expect(ok, "e2e NSPrintOperation.run")
        guard let pdf = PDFDocument(url: url) else {
            MacTest.expect(false, "e2e PDF document"); return
        }
        MacTest.expect(pdf.pageCount >= 1, "e2e PDF has pages")
        let text = pdf.string ?? ""
        let compact = text.filter { !$0.isWhitespace }
        MacTest.expect(text.contains("Hello"), "e2e PDF keeps Latin text")
        MacTest.expect(text.contains("мир"), "e2e PDF keeps Cyrillic text")
        MacTest.expect(compact.contains("你好"), "e2e PDF keeps CJK text")
        MacTest.expect(text.contains("1 / \(job.pageCount)"),
                       "e2e PDF keeps the footer")
    }

    static func tempPDF(_ tag: String) -> URL {
        FileManager.default.temporaryDirectory
            .appendingPathComponent("bred4-print-\(tag)-\(UUID().uuidString).pdf")
    }

    static func rangeText() -> String {
        let info = pdfInfo(tempPDF("probe"))
        let g = geometry(for: info)
        let rows = max(2, Int(g.rowsPerPage))
        var lines: [String] = []
        for i in 0..<(rows * 3) {
            if i == 0 {
                lines.append("page1")
            } else if i == rows {
                lines.append("page2")
            } else if i == rows * 2 {
                lines.append("page3")
            } else {
                lines.append("filler \(i)")
            }
        }
        return lines.joined(separator: "\n")
    }

    static func testE2ERange() {
        let url = tempPDF("range")
        defer { try? FileManager.default.removeItem(at: url) }
        let (ok, job, fixture) = runPDF(text: rangeText(), url: url,
                                        first: 2, last: 2)
        guard let job = job, let fixture = fixture else {
            MacTest.expect(false, "range fixture"); return
        }
        defer {
            job.destroy()
            close(fixture)
        }
        MacTest.expect(ok, "range NSPrintOperation.run")
        MacTest.expectEq(job.pageCount, UInt64(3), "range source has three pages")
        guard let pdf = PDFDocument(url: url) else {
            MacTest.expect(false, "range PDF document"); return
        }
        MacTest.expectEq(pdf.pageCount, 1, "range PDF has one sheet")
        let text = pdf.string ?? ""
        MacTest.expect(text.contains("page2"), "range PDF keeps page 2")
        MacTest.expect(!text.contains("page1"), "range PDF drops page 1")
        MacTest.expect(!text.contains("page3"), "range PDF drops page 3")
        MacTest.expect(text.contains("2 / \(job.pageCount)"),
                       "range footer is absolute")

        let clampURL = tempPDF("clamp")
        defer { try? FileManager.default.removeItem(at: clampURL) }
        let (clampOK, clampJob, clampFixture) = runPDF(
            text: rangeText(), url: clampURL, first: 2, last: 99)
        guard let clampJob = clampJob, let clampFixture = clampFixture else {
            MacTest.expect(false, "clamp fixture"); return
        }
        defer {
            clampJob.destroy()
            close(clampFixture)
        }
        MacTest.expect(clampOK, "clamp NSPrintOperation.run")
        guard let clampPDF = PDFDocument(url: clampURL) else {
            MacTest.expect(false, "clamp PDF document"); return
        }
        MacTest.expectEq(clampPDF.pageCount, 2, "clamp keeps pages 2 and 3")
        let clampText = clampPDF.string ?? ""
        MacTest.expect(clampText.contains("page2") && clampText.contains("page3"),
                       "clamp PDF keeps selected tail")
        MacTest.expect(clampText.contains("2 / \(clampJob.pageCount)")
                       && clampText.contains("3 / \(clampJob.pageCount)"),
                       "clamp footer is absolute")

        /* Out-of-document range (99–99) makes AppKit show its own modal
         * alert and aborts the run; an automated run would hang on it, so
         * the behavior is pinned by the headless probe (docs/notes/
         * plan_print_mac_m4_2026-12-03.md §2) and checked at acceptance.
         * Reversed 4–2 is AppKit's "print all", also acceptance-only. */
    }

    static func testPaperSwap() {
        guard let f = makeFixture(String(repeating: "line\n", count: 120)) else {
            MacTest.expect(false, "paper fixture"); return
        }
        defer { close(f) }
        let job = makeJob(f)
        defer { job.destroy() }
        let metrics = GridMetrics.make(size: 12, scale: PrintPageGeometry.units)
        let portrait = geometry()
        let landscape = PrintPageGeometry(
            paper: CGSize(width: 842, height: 595),
            imageable: CGRect(x: 41, y: 18, width: 783, height: 559),
            metrics: metrics)

        MacTest.expect(job.update(geometry: portrait), "portrait layout")
        let base = job.layout
        let portraitPages = job.pageCount
        let portraitCols = job.geometry?.columns ?? 0
        MacTest.expect(job.update(geometry: landscape), "landscape layout")
        MacTest.expect(job.layout != nil && job.layout != base,
                       "landscape builds a new layout")
        MacTest.expect(job.pageCount != portraitPages,
                       "landscape changes the page count")
        MacTest.expect((job.geometry?.columns ?? 0) != portraitCols,
                       "landscape changes the column count")
        MacTest.expect(job.update(geometry: portrait), "portrait again")
        MacTest.expect(job.layout == base, "portrait layout is cached")
    }

    static func lineText(_ layout: OpaquePointer, _ line: Int32) -> String {
        let lb = brd_print_layout_line_bytes(layout, line)
        guard let p = lb.ptr else { return "" }
        return String(decoding: UnsafeBufferPointer(start: p, count: Int(lb.len)),
                      as: UTF8.self)
    }

    static func testSnapshotRelayout() {
        guard let f = makeFixture("x\ny") else {
            MacTest.expect(false, "snapshot relayout fixture"); return
        }
        defer { close(f) }
        let job = makeJob(f)
        defer { job.destroy() }
        let metrics = GridMetrics.make(size: 12, scale: PrintPageGeometry.units)
        let landscape = PrintPageGeometry(
            paper: CGSize(width: 842, height: 595),
            imageable: CGRect(x: 41, y: 18, width: 783, height: 559),
            metrics: metrics)
        MacTest.expect(job.update(geometry: geometry()), "snapshot base layout")

        var ei = BrdEditInfo()
        var nr: Int32 = 0
        var nc: Int32 = 0
        MacTest.expect(brd_doc_insert_cp(f.doc, 0, 0, 0x41, &ei, &nr, &nc),
                       "source edit before relayout")
        MacTest.expect(job.update(geometry: landscape),
                       "relayout from the snapshot clone")
        guard let layout = job.layout else {
            MacTest.expect(false, "relayout layout"); return
        }
        MacTest.expectEq(lineText(layout, 0), "x",
                         "relayout keeps the snapshot text")
        MacTest.expectEq(brd_print_content_version(layout),
                         job.snapshotVersion,
                         "relayout keeps the snapshot version")
    }

    /* One snapshot, several layouts: the shared-clone API keeps one
     * copy of the document, and a destroyed layout does not take the
     * snapshot away from its siblings. */
    static func testSnapshotApi() {
        guard let f = makeFixture("alpha\nbeta") else {
            MacTest.expect(false, "snapshot api fixture"); return
        }
        defer { close(f) }
        guard let snap = brd_print_layout_create_snapshot(f.doc,
                                                          mac_vmem_ops()) else {
            MacTest.expect(false, "snapshot create"); return
        }
        var ga = BrdPrintGeom(columns: 20, rows_per_page: 2, tab_size: 4)
        var gb = BrdPrintGeom(columns: 40, rows_per_page: 5, tab_size: 4)
        guard let la = brd_print_layout_measure(snap, &ga, nil),
              let lb = brd_print_layout_measure(snap, &gb, nil) else {
            MacTest.expect(false, "snapshot measure"); return
        }
        MacTest.expect(brd_print_layout_doc(la) == brd_print_layout_doc(lb),
                       "layouts share the snapshot clone")
        MacTest.expectEq(brd_print_snapshot_version(snap),
                         brd_print_content_version(la),
                         "snapshot and layout agree on the version")
        MacTest.expectEq(brd_print_layout_geom(lb).columns, 40,
                         "second geometry captured")

        brd_print_layout_destroy(la)
        MacTest.expect(brd_print_layout_rows(lb) > 0,
                       "sibling survives a layout destroy")
        brd_print_snapshot_release(snap)
        MacTest.expect(brd_print_layout_rows(lb) > 0,
                       "layout keeps its own snapshot reference")
        brd_print_layout_destroy(lb)
    }

    /* The job takes one clone for every geometry it tries. */
    static func testJobSharesSnapshot() {
        guard let f = makeFixture(String(repeating: "line\n", count: 30)) else {
            MacTest.expect(false, "job snapshot fixture"); return
        }
        defer { close(f) }
        let job = makeJob(f)
        defer { job.destroy() }
        MacTest.expect(job.update(geometry: geometry()), "job snapshot base")
        guard let first = job.layout else {
            MacTest.expect(false, "job snapshot base layout"); return
        }
        let metrics = GridMetrics.make(size: 12, scale: PrintPageGeometry.units)
        let landscape = PrintPageGeometry(
            paper: CGSize(width: 842, height: 595),
            imageable: CGRect(x: 41, y: 18, width: 783, height: 559),
            metrics: metrics)
        MacTest.expect(job.update(geometry: landscape),
                       "job snapshot relayout")
        guard let second = job.layout else {
            MacTest.expect(false, "job snapshot relayout layout"); return
        }
        MacTest.expect(second != first, "relayout builds a new layout")
        MacTest.expect(brd_print_layout_doc(first) == brd_print_layout_doc(second),
                       "two geometries share one clone")
        MacTest.expectEq(brd_print_content_version(second), job.snapshotVersion,
                         "shared layout keeps the snapshot version")
    }

    static func testBinaryControls() {
        guard let f = makeFixture("\u{1}ABC\n") else {
            MacTest.expect(false, "binary control fixture"); return
        }
        defer { close(f) }
        let job = makeJob(f)
        defer { job.destroy() }
        let g = geometry()
        MacTest.expect(job.update(geometry: g), "binary control layout")
        guard let layout = job.layout, job.pageCount > 0 else {
            MacTest.expect(false, "binary control pages"); return
        }
        guard let rep = render(layout, page: 1, total: job.pageCount,
                               geometry: g, syntaxColors: false,
                               pageNumbers: false) else {
            MacTest.expect(false, "binary control render"); return
        }
        let cellW = GridMetrics.make(size: 12, scale: PrintPageGeometry.units).cellW
            / PrintPageGeometry.units
        let lineH = GridMetrics.make(size: 12, scale: PrintPageGeometry.units).lineH
            / PrintPageGeometry.units
        let inkControl = ink(rep, x0: 0, y0: 0,
                             x1: Int(cellW * 4) + 1, y1: Int(lineH) + 1)
        MacTest.expect(inkControl.count > 2,
                       "control characters still paint their substitutions")
    }

    static func testDestroyTwice() {
        guard let f = makeFixture("x") else {
            MacTest.expect(false, "destroy fixture"); return
        }
        defer { close(f) }
        let job = makeJob(f)
        let g = geometry()
        MacTest.expect(job.update(geometry: g), "destroy layout")
        job.destroy()
        job.destroy()
        MacTest.expect(job.layout == nil, "destroy clears the layout")
        MacTest.expect(!job.update(geometry: g),
                       "destroyed job refuses a relayout")
    }

    static func testBigDocBaseline() {
        var lines: [String] = []
        for i in 0..<2000 { lines.append("row \(i) tail of the line here") }
        guard let f = makeFixture(lines.joined(separator: "\n")) else {
            MacTest.expect(false, "big doc fixture"); return
        }
        defer { close(f) }
        let job = makeJob(f)
        defer { job.destroy() }
        var layoutMs = 0.0
        job.onRelayout = { _, ms in layoutMs = ms }
        let started = CFAbsoluteTimeGetCurrent()
        MacTest.expect(job.update(geometry: geometry()), "big doc layout")
        let totalMs = (CFAbsoluteTimeGetCurrent() - started) * 1000
        MacTest.expect(job.pageCount > 30, "big doc has many pages")
        guard let layout = job.layout, let g = job.geometry else {
            MacTest.expect(false, "big doc layout pointer"); return
        }
        let drawStart = CFAbsoluteTimeGetCurrent()
        let rep = render(layout, page: job.pageCount, total: job.pageCount,
                         geometry: g, syntaxColors: false, pageNumbers: false)
        let drawMs = (CFAbsoluteTimeGetCurrent() - drawStart) * 1000
        let cellW = GridMetrics.make(size: 12, scale: PrintPageGeometry.units).cellW
            / PrintPageGeometry.units
        let lineH = GridMetrics.make(size: 12, scale: PrintPageGeometry.units).lineH
            / PrintPageGeometry.units
        if let rep = rep {
            let lastInk = ink(rep, x0: 0, y0: 0,
                              x1: Int(cellW * 4) + 1, y1: Int(lineH) + 1)
            MacTest.expect(lastInk.count > 2, "big doc last page paints")
        } else {
            MacTest.expect(false, "big doc last page render")
        }
        print("print baseline: pages=\(job.pageCount) "
              + "layout=\(String(format: "%.1f", layoutMs))ms "
              + "total=\(String(format: "%.1f", totalMs))ms "
              + "lastDraw=\(String(format: "%.1f", drawMs))ms")
    }

    static func testFullPDFBaseline() {
        var lines: [String] = []
        for i in 0..<2000 { lines.append("row \(i) tail of the line here") }
        guard let f = makeFixture(lines.joined(separator: "\n")) else {
            MacTest.expect(false, "full PDF fixture"); return
        }
        defer { close(f) }
        let job = makeJob(f)
        defer { job.destroy() }
        var layoutMs = 0.0
        job.onRelayout = { _, ms in layoutMs = ms }
        let url = tempPDF("full-baseline")
        defer { try? FileManager.default.removeItem(at: url) }
        let info = pdfInfo(url)
        MacTest.expect(job.update(geometry: geometry(for: info)),
                       "full PDF layout")
        let view = PrintView(frame: .zero, job: job, printInfo: info)
        let op = NSPrintOperation(view: view, printInfo: info)
        view.fallbackInfo = op.printInfo
        op.showsPrintPanel = false
        op.showsProgressPanel = false
        let started = CFAbsoluteTimeGetCurrent()
        let ok = op.run()
        let totalMs = (CFAbsoluteTimeGetCurrent() - started) * 1000
        MacTest.expect(ok, "full PDF run")
        guard let pdf = PDFDocument(url: url) else {
            MacTest.expect(false, "full PDF document"); return
        }
        MacTest.expectEq(pdf.pageCount, Int(job.pageCount), "full PDF pages")
        let compact = (pdf.string ?? "").filter { !$0.isWhitespace }
        MacTest.expect(compact.contains("row0tail"), "full PDF keeps first row")
        MacTest.expect(compact.contains("row1999tail"),
                       "full PDF keeps last row")
        let perPage = totalMs / Double(max(1, job.pageCount))
        print("print full PDF: pages=\(job.pageCount) "
              + "layout=\(String(format: "%.1f", layoutMs))ms "
              + "total=\(String(format: "%.1f", totalMs))ms "
              + "perPage=\(String(format: "%.1f", perPage))ms")
    }
}
