import Bred4Core
import AppKit
import CoreGraphics
import Foundation

/* Perf gates for the mac layer (M9.8): offscreen paint and a hidden
 * EditView, no windows, no desktop focus, no system clipboard. Budgets
 * are asserted only under BRED4_STRICT_TIMING=1 (mac_perf.swift); the
 * blocking gate prints the baseline. */
@main
struct TestPerfMac {
    static func main() {
        guard let mega = asset("sample_minified.js"),
              let lang = asset("sample_lang.json") else {
            print("perf assets not found")
            MacTest.expect(false, "perf assets")
            MacTest.finish()
        }
        testRenderHScroll(mega)
        testRenderVScroll(lang)
        testMegaCaret(mega)
        testTypingMegaLine(mega)
        testPasteUndo(lang)
        testLexScan(mega)
        testPrintPage(lang)
        testPrintPageProse()
        testPrintPageCJK()
        MacTest.finish()
    }

    private static func asset(_ name: String) -> String? {
        for sub in ["", "perf/"] {
            for prefix in ["assets/", "../assets/", "../../assets/",
                           "../../../assets/"] {
                let path = prefix + sub + name
                if FileManager.default.fileExists(atPath: path) { return path }
            }
        }
        return nil
    }

    private static func key(_ scalar: Int) -> String {
        guard let scalar = UnicodeScalar(scalar) else { return "" }
        return String(Character(scalar))
    }

    private static func makeContext(width: Int, height: Int) -> CGContext? {
        CGContext(data: nil, width: width, height: height,
                  bitsPerComponent: 8, bytesPerRow: 0,
                  space: CGColorSpace(name: CGColorSpace.sRGB)!,
                  bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
    }

    private final class DocFixture {
        let file: UnsafeMutablePointer<BrdFile>
        let pool: OpaquePointer
        let doc: UnsafeMutablePointer<BrdDoc>

        init?(path: String) {
            guard let data = FileManager.default.contents(atPath: path),
                  !data.isEmpty else { return nil }
            let buffer = malloc(data.count)!
            data.copyBytes(to: buffer.assumingMemoryBound(to: UInt8.self),
                           count: data.count)
            guard let file = brd_file_from_mem(
                buffer.assumingMemoryBound(to: UInt8.self), data.count) else {
                return nil
            }
            guard let pool = flo_pool_create(64, posix_vmem_ops()) else {
                brd_file_close(file)
                return nil
            }
            guard let doc = brd_doc_from_file(file, pool) else {
                brd_file_close(file)
                flo_pool_destroy(pool)
                return nil
            }
            brd_cells_max_prime(doc)
            self.file = file
            self.pool = pool
            self.doc = doc
        }

        init?(text: String) {
            let bytes = Array(text.utf8)
            guard !bytes.isEmpty, let buffer = malloc(bytes.count) else {
                return nil
            }
            bytes.withUnsafeBytes { raw in
                guard let base = raw.baseAddress else { return }
                memcpy(buffer, base, bytes.count)
            }
            guard let file = brd_file_from_mem(
                buffer.assumingMemoryBound(to: UInt8.self), bytes.count) else {
                return nil
            }
            guard let pool = flo_pool_create(64, posix_vmem_ops()) else {
                brd_file_close(file)
                return nil
            }
            guard let doc = brd_doc_from_file(file, pool) else {
                brd_file_close(file)
                flo_pool_destroy(pool)
                return nil
            }
            brd_cells_max_prime(doc)
            self.file = file
            self.pool = pool
            self.doc = doc
        }

        deinit {
            brd_doc_close(doc)
            brd_file_close(file)
            flo_pool_destroy(pool)
        }
    }

    private static func paintRows(doc: UnsafeMutablePointer<BrdDoc>,
                                  firstRow: Int, rows count: Int,
                                  firstCell: UInt32, span: UInt32,
                                  ctx: CGContext, metrics: GridMetrics) {
        var rows: [PaintRow] = []
        let last = min(firstRow + count, Int(doc.pointee.line_count))
        for r in firstRow..<last {
            guard let data = RowSource.fetch(doc: doc, row: r,
                                             firstCell: firstCell,
                                             spanCells: span) else { continue }
            rows.append(PaintRow(screenRow: r - firstRow, line: r,
                                 isLineStart: true, endCell: 0, data: data))
        }
        RowPainter.draw(ctx: ctx, metrics: metrics, hScroll: 0, rows: rows,
                        theme: RowPainter.Theme(),
                        viewPxW: CGFloat(ctx.width), viewPxH: CGFloat(ctx.height))
    }

    /* Mega-line h-scroll: the Win32 perf sweep on sample_minified.js. */
    private static func testRenderHScroll(_ path: String) {
        guard let fixture = DocFixture(path: path),
              let ctx = makeContext(width: 1920, height: 1280) else {
            MacTest.expect(false, "perf render fixture")
            return
        }
        let metrics = GridMetrics.make(size: 13, scale: 2)
        let span = UInt32(1920.0 / metrics.cellW) + 2
        var times: [Double] = []
        for step in 0..<16 {
            let offset = UInt32(step) * 100_000
            let (_, ms) = MacPerf.measure {
                paintRows(doc: fixture.doc, firstRow: 0, rows: 40,
                          firstCell: offset, span: span,
                          ctx: ctx, metrics: metrics)
            }
            times.append(ms)
        }
        MacPerf.check("render_hscroll median", MacPerf.median(times), under: 100)
        MacPerf.check("render_hscroll worst", times.max() ?? .infinity,
                      under: 250)
        print(String(format: "perf render_hscroll: %d frames, 2.35 MB line",
                     16))
    }

    /* Multi-line v-scroll: fresh fetch+paint of a 40-row viewport. */
    private static func testRenderVScroll(_ path: String) {
        guard let fixture = DocFixture(path: path),
              let ctx = makeContext(width: 1920, height: 1280) else {
            MacTest.expect(false, "perf vscroll fixture")
            return
        }
        let metrics = GridMetrics.make(size: 13, scale: 2)
        let span = UInt32(1920.0 / metrics.cellW) + 2
        var times: [Double] = []
        for start in [0, 500, 1000, 1500, 2000, 2500] {
            let (_, ms) = MacPerf.measure {
                paintRows(doc: fixture.doc, firstRow: start, rows: 40,
                          firstCell: 0, span: span,
                          ctx: ctx, metrics: metrics)
            }
            times.append(ms)
        }
        MacPerf.check("render_vscroll median", MacPerf.median(times), under: 100)
        MacPerf.check("render_vscroll worst", times.max() ?? .infinity,
                      under: 300)
    }

    private static func withView(_ path: String,
                                 _ body: (EditView, MacSession) -> Void) {
        guard let session = MacSession.open(path: path) else {
            MacTest.expect(false, "perf session open")
            return
        }
        let view = EditView(frame: NSRect(x: 0, y: 0, width: 960, height: 640),
                            session: session, fontSize: 13,
                            lineNumbers: true, wordWrap: false)
        view.attach(session: session)
        view.debugFocus(true)
        view.debugResize(width: 960, height: 640)
        defer {
            view.debugFocus(false)
            view.stopTimers()
            view.detachSession()
            session.close()
        }
        body(view, session)
    }

    /* A stale mega-line count must not send the caret to EOL: one step
     * back from the placed cell would then snap from the line start on
     * every key (the M9.8b finding). */
    private static func testMegaCaret(_ path: String) {
        withView(path) { view, _ in
            var times: [Double] = []
            let left = key(NSLeftArrowFunctionKey)
            for cell in 0..<12 {
                view.debugSetCaretCell(row: 0, cell: Int32(cell))
                let (_, ms) = MacPerf.measure {
                    view.debugKey(characters: left, keyCode: 123)
                }
                times.append(ms)
            }
            MacPerf.check("mega_caret median", MacPerf.median(times), under: 20)
            MacPerf.check("mega_caret worst", times.max() ?? .infinity,
                          under: 100)
        }
    }

    private static func testTypingMegaLine(_ path: String) {
        withView(path) { view, session in
            guard let doc = session.doc else {
                MacTest.expect(false, "perf typing doc")
                return
            }
            let original = brd_doc_line_len(doc, 0)
            var times: [Double] = []
            for _ in 0..<120 {
                let (_, ms) = MacPerf.measure { view.debugType("a") }
                times.append(ms)
            }
            MacPerf.check("typing median", MacPerf.median(times), under: 30)
            MacPerf.check("typing worst", times.max() ?? .infinity, under: 150)

            view.debugKey(characters: key(NSHomeFunctionKey), keyCode: 115)
            var moves: [Double] = []
            let right = key(NSRightArrowFunctionKey)
            for _ in 0..<200 {
                let (_, ms) = MacPerf.measure {
                    view.debugKey(characters: right, keyCode: 124)
                }
                moves.append(ms)
            }
            MacPerf.check("caret_move median", MacPerf.median(moves), under: 10)

            let (_, undoMs) = MacPerf.measure {
                view.debugKey(characters: "z", keyCode: 6, command: true)
            }
            MacPerf.check("typing_undo", undoMs, under: 300)
            MacTest.expectEq(brd_doc_line_len(doc, 0), original,
                             "typing undo restores the line")
        }
    }

    private static func testPasteUndo(_ path: String) {
        withView(path) { view, session in
            guard let doc = session.doc else {
                MacTest.expect(false, "perf paste doc")
                return
            }
            let originalRows = doc.pointee.line_count
            let line = String(repeating: "x", count: 120) + "\n"
            let block = String(repeating: line, count: 512)
            let (_, pasteMs) = MacPerf.measure {
                view.debugPaste(block)
            }
            MacPerf.check("paste_64k", pasteMs, under: 150)
            let (_, undoMs) = MacPerf.measure {
                view.debugKey(characters: "z", keyCode: 6, command: true)
            }
            MacPerf.check("paste_undo", undoMs, under: 300)
            MacTest.expectEq(doc.pointee.line_count, originalRows,
                             "paste undo restores the row count")
        }
    }

    /* Full JS lex scan through the production chunked driver. */
    private static func testLexScan(_ path: String) {
        withView(path) { view, session in
            guard let doc = session.doc else {
                MacTest.expect(false, "perf lex doc")
                return
            }
            var ticks = 0
            let (_, ms) = MacPerf.measure {
                while brd_lex_scan_pending(doc) && ticks < 2000 {
                    view.debugAdvanceMs(15)
                    ticks += 1
                }
            }
            MacTest.expect(!brd_lex_scan_pending(doc),
                           "lex scan completes")
            MacTest.expect(brd_lex_valid_to(doc) > 0, "lex publishes rows")
            let attrs = try? FileManager.default.attributesOfItem(atPath: path)
            let bytes = (attrs?[.size] as? NSNumber)?.intValue ?? 0
            let mb = Double(bytes) / 1_048_576
            let rate = ms > 0 ? mb / (ms / 1000) : 0
            print(String(format: "perf lex_scan: %.2f ms, %d ticks, %.1f MB/s",
                         ms, ticks, rate))
            MacPerf.check("lex_scan", ms, under: 3000)
        }
    }

    /* Print page paint: the same CoreText painter the print job uses. */
    private static func testPrintPage(_ path: String) {
        guard let fixture = DocFixture(path: path) else {
            MacTest.expect(false, "perf print fixture")
            return
        }
        measurePrintPage(fixture, "print_page")
    }

    private static func testPrintPageProse() {
        var lines: [String] = []
        for i in 0..<2000 {
            lines.append("line \(i): the quick brown fox \(i % 89) jumps "
                         + "over \(i % 7) lazy dogs, packet \(i * 37 % 1000).")
        }
        guard let fixture = DocFixture(text: lines.joined(separator: "\n"))
        else {
            MacTest.expect(false, "perf print prose fixture")
            return
        }
        measurePrintPage(fixture, "print_page_prose")
    }

    private static func testPrintPageCJK() {
        var lines: [String] = []
        for i in 0..<2000 {
            var line = ""
            for j in 0..<40 {
                let value = 0x4E00 + (i * 40 + j) % 20000
                line.unicodeScalars.append(UnicodeScalar(value)!)
            }
            lines.append(line)
        }
        guard let fixture = DocFixture(text: lines.joined(separator: "\n"))
        else {
            MacTest.expect(false, "perf print cjk fixture")
            return
        }
        measurePrintPage(fixture, "print_page_cjk",
                         checkRatio: false, budget: 60)
    }

    private static func measurePrintPage(_ fixture: DocFixture,
                                         _ label: String,
                                         checkRatio: Bool = true,
                                         budget: Double = 12) {
        let metrics = GridMetrics.make(fontName: "Menlo", size: 12,
                                       scale: PrintPageGeometry.units)
        let geometry = PrintPageGeometry(
            paper: CGSize(width: 595, height: 842),
            imageable: CGRect(x: 18, y: 41, width: 559, height: 783),
            metrics: metrics)
        var geom = geometry.brdGeom(tabSize: 4)
        guard let layout = brd_print_layout_create(fixture.doc, &geom, nil,
                                                   posix_vmem_ops()) else {
            MacTest.expect(false, "perf print layout")
            return
        }
        defer { brd_print_layout_destroy(layout) }
        let pages = brd_print_page_count(layout)
        guard pages > 0 else {
            MacTest.expect(false, "perf print pages")
            return
        }
        let s = PrintPageGeometry.units
        let width = max(1, Int(geometry.imgW / s))
        let height = max(1, Int(geometry.imgH / s))
        guard let ctx = makeContext(width: width, height: height) else {
            MacTest.expect(false, "perf print context")
            return
        }
        ctx.scaleBy(x: 1 / s, y: 1 / s)
        let style = BrdPrintStyle(syntax_colors: false, page_numbers: true)
        var cached: [Double] = []
        var uncached: [Double] = []
        for i in 0..<10 {
            let page = UInt64(i % Int(pages))
            let context = PrintPainter.PageContext(
                layout: layout, page: page, totalPages: pages,
                geometry: geometry, style: style,
                fontName: "Menlo", fontPt: 12,
                spans: nil, spanCount: 0)
            /* Resolve fallback fonts for this page before either timing:
             * the first draw otherwise pays a one-off font lookup. */
            PrintPainter.drawPage(ctx: ctx, context: context, cache: nil)
            let (_, on) = MacPerf.measure {
                PrintPainter.drawPage(ctx: ctx, context: context)
            }
            cached.append(on)
            let (_, off) = MacPerf.measure {
                PrintPainter.drawPage(ctx: ctx, context: context, cache: nil)
            }
            uncached.append(off)
        }
        let on = MacPerf.median(cached)
        let off = MacPerf.median(uncached)
        if off > 0 {
            print(String(format: "perf %@ ratio: %.2fx (cached %.2f, "
                         + "uncached %.2f)", label, off / on, on, off))
        }
        MacPerf.check("\(label) cached median", on, under: budget)
        MacPerf.check("\(label) uncached median", off, under: 30)
        MacPerf.check("\(label) cached worst",
                      cached.max() ?? .infinity, under: 100)
        if checkRatio && MacPerf.strict() {
            MacTest.expect(on <= off * 0.75, "\(label) cache ratio")
        }
    }
}
