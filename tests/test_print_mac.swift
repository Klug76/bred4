import Bred4Core
import AppKit
import CoreText
import CoreGraphics
import Foundation

/* Headless print-slice tests: imageable-local geometry, pagination from
 * the core layout, the CoreText painter pixels (footer, mono/colour,
 * wrap continuation) and the far-page lex warm-up. No NSApplication. */
@main
struct TestPrintMac {
    static func main() {
        testGeometry()
        testGeometryFallbacks()
        testPagination()
        testPainterPixels()
        testContinuationRow()
        testMonoAndColor()
        testFarPageSpans()
        testSnapshotVersion()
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
                       monochrome: Bool,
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
        let style = BrdPrintStyle(monochrome: monochrome,
                                  page_numbers: pageNumbers)
        PrintPainter.drawPage(ctx: ctx, context: .init(
            layout: layout, page: page, totalPages: total,
            geometry: geometry, style: style,
            fontName: "Menlo", fontPt: 12))
        guard let image = ctx.makeImage() else { return nil }
        return NSBitmapImageRep(cgImage: image)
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
                               monochrome: true) else {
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
                                  monochrome: true, pageNumbers: false) else {
            MacTest.expect(false, "footer off render"); return
        }
        let footerOff = ink(offRep, x0: rep.pixelsWide * 3 / 4,
                            y0: rep.pixelsHigh - footerBand,
                            x1: rep.pixelsWide,
                            y1: rep.pixelsHigh)
        MacTest.expectEq(footerOff.count, 0,
                         "footer band reserved but blank when off")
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
                               monochrome: true, pageNumbers: false) else {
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

    static func testMonoAndColor() {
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
                                 monochrome: false, pageNumbers: false) else {
            MacTest.expect(false, "colour render"); return
        }
        let cInk = ink(color, x0: x0, y0: y0, x1: x1, y1: y1)
        MacTest.expect(cInk.count > 4, "comment spans painted in colour")
        MacTest.expect(cInk.g > cInk.r + 0.03 && cInk.g > cInk.b + 0.03,
                       "comment uses the green syntax slot")

        guard let mono = render(l, page: 1, total: 1, geometry: g,
                                monochrome: true, pageNumbers: false) else {
            MacTest.expect(false, "mono render"); return
        }
        let mInk = ink(mono, x0: x0, y0: y0, x1: x1, y1: y1)
        MacTest.expect(mInk.count > 4, "mono comment still has ink")
        let spread = max(mInk.r, max(mInk.g, mInk.b))
            - min(mInk.r, min(mInk.g, mInk.b))
        MacTest.expect(spread < 0.06, "mono ink is neutral black")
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
}
