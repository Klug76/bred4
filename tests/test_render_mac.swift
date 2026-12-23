import Bred4Core
import AppKit
import CoreText
import CoreGraphics
import Foundation

/* Numeric render tests for the mac skeleton (no NSApplication —
 * CoreText/CoreGraphics + core only, safe on headless CI). */
@main
struct TestRenderMac {
    static func main() {
        testMetrics()
        testGlyphPolicyInterop()
        testSlicing()
        testLoadSequence()
        testOverlayPainting()
        testBracketFill()
        testWrapRendering()
        testWrapContinuationPaint()
        testContinuationSlice()
        testSyntaxStyles()
        testSyntaxStylesWrap()
        testDiagPainting()
        testDiagWarningPainting()
        testDiagErrorWinsOverWarning()
        testMarkedUnderline()
        testGridAlignment()
        testUnitSlotFit()
        testEscapeCell()
        testEolMarks()
        dumpPNGIfRequested()
        MacTest.finish()
    }

    private static func testMetrics() {
        let a = GridMetrics.make(size: 13, scale: 2)
        let b = GridMetrics.make(size: 13, scale: 2)
        MacTest.expect(a.cellW > 0 && a.lineH > a.ascent, "metrics positive")
        MacTest.expectEq(a.cellW, b.cellW, "cell_w deterministic")
        MacTest.expect(fmod(a.cellW * 3, 1) < 0.001, "cell_w snapped to 1/3 px")

        let font = a.font
        func advance(of c: Character) -> CGFloat {
            let scalar = c.unicodeScalars.first!
            var ch = [UniChar(UInt16(scalar.value))]
            var g: [CGGlyph] = [0]
            precondition(CTFontGetGlyphsForCharacters(font, &ch, &g, 1))
            var adv = [CGSize](repeating: .zero, count: 1)
            _ = CTFontGetAdvancesForGlyphs(font, .horizontal, &g, &adv, 1)
            return adv[0].width
        }
        MacTest.expect(advance(of: "M") == advance(of: "W"), "monospace M==W")
        MacTest.expectEq(RowPainter.Theme().syntax.count, 15,
                         "light syntax palette covers every kind")
        MacTest.expectEq(RowPainter.Theme.dark().syntax.count, 15,
                         "dark syntax palette covers every kind")

        /* Style bytes are kind + 1 (0 = plain), so the palette lookup is
         * style - 2 — the same rule as the Windows renderer. */
        let theme = RowPainter.Theme()
        func same(_ a: CGColor, _ b: CGColor) -> Bool {
            guard let ca = a.components, let cb = b.components else {
                return false
            }
            return ca == cb
        }
        MacTest.expect(
            same(RowPainter.syntaxColor(style: 2, theme: theme),
                 theme.syntax[0]),
            "style 2 is the comment slot")
        MacTest.expect(
            same(RowPainter.syntaxColor(
                     style: Int(BRD_LEX_K_MARKUP.rawValue) + 1, theme: theme),
                 theme.syntax[13]),
            "markup keeps its slot")
        MacTest.expect(
            same(RowPainter.syntaxColor(
                     style: Int(BRD_LEX_K_INVALID.rawValue) + 1, theme: theme),
                 theme.syntax[14]),
            "invalid keeps its slot")
        MacTest.expect(
            same(RowPainter.syntaxColor(style: 1, theme: theme), theme.fg),
            "style 1 falls back to the text colour")
    }

    /* Swift↔C glyph-policy interop: the exact substitution pattern from
     * test_render_glyphs.c (substitutions_show_on), plus grid cells. */
    private static func testGlyphPolicyInterop() {
        let bytes: [UInt8] = [0x61, 0x20, 0x62, 0x09, 0xE4, 0xBD, 0xA0,
                              0xED, 0xB3, 0xBF,
                              0xF0, 0x9F, 0x9A, 0x80]
        var u16 = [UniChar](repeating: 0, count: 32)
        var cls = [BrdDisplayCluster](repeating: BrdDisplayCluster(), count: 32)
        let count = brd_glyphs_build(bytes, UInt32(bytes.count), 4, 0, true,
                                          &u16, UInt32(u16.count), &cls, UInt32(cls.count))
        MacTest.expectEq(count, UInt32(7), "glyph build cluster count")
        let want: [UniChar] = [0x61, 0xB7, 0x62, 0x2192, 0x4F60, 0xD7,
                               0xD83D, 0xDE80]
        var got: [UniChar] = []
        for i in 0..<Int(count) {
            let c = cls[i]
            got.append(contentsOf: u16[Int(c.u16_off)..<Int(c.u16_off) + Int(c.u16_len)])
        }
        MacTest.expectEq(got, want, "glyph build u16 sequence")

        // Grid cells of the same bytes via the core cluster walk.
        var cell: UInt32 = 0
        var off: UInt32 = 0
        var hits: [UInt16] = []
        while off < bytes.count {
            var cl = BrdCluster()
            guard brd_cluster_next(bytes, UInt32(bytes.count), off, 4, cell, &cl) else { break }
            hits.append(cl.cells)
            off = cl.byte_off + cl.byte_len
            cell += UInt32(cl.cells)
        }
        MacTest.expectEq(hits, [1, 1, 1, 1, 2, 1, 2], "cluster cells a,sp,b,tab,CJK,esc,emoji")
    }

    private static func testSlicing() {
        guard let pool = flo_pool_create(64, posix_vmem_ops()) else {
            MacTest.expect(false, "slicing pool"); return
        }
        defer { flo_pool_destroy(pool) }
        guard let doc = brd_doc_new(pool) else {
            MacTest.expect(false, "slicing doc"); return
        }
        defer { brd_doc_close(doc) }

        var ei = BrdEditInfo()
        var nr: Int32 = 0
        var nc: Int32 = 0
        let longLen = 8500
        for i in 0..<longLen {
            let ch = UInt32(UInt8(97 + (i % 26)))
            let inserted = brd_doc_insert_cp(doc, 0, Int32(i), ch, &ei, &nr, &nc)
            assert(inserted)
        }

        var whole: UInt32 = 0
        let gotCells = brd_grid_line_cells_bounded(doc, 0, UInt32.max, &whole)
        MacTest.expect(gotCells && whole == UInt32(longLen), "line cells == len for ASCII")

        let map = brd_grid_ensure_map(doc, 0, 100, 80)
        MacTest.expect(map != nil, "windowed map built")
        if let map = map {
            MacTest.expect(map.pointee.all_simple, "ASCII map all_simple")
            var off: UInt32 = 0
            var len: UInt32 = 0
            brd_grid_slice(map, 100, 80, 4, &off, &len)
            MacTest.expect(len > 0 && off > 0, "slice covers window")
            var aligned = false
            for i in 0..<Int(map.pointee.count) {
                if map.pointee.clusters[i].byte_off == off { aligned = true; break }
            }
            MacTest.expect(aligned, "slice starts on a cluster boundary")
        }
    }

    /* The DocLoader sequence against in-memory bytes: from_mem → doc →
     * max_prime → read back. */
    private static func testLoadSequence() {
        let text = "hello\nмир\n"
        let bytes = Array(text.utf8)
        let buf = malloc(bytes.count)!
        memcpy(buf, bytes, bytes.count)

        guard let file = brd_file_from_mem(buf.assumingMemoryBound(to: UInt8.self),
                                           bytes.count) else {
            MacTest.expect(false, "load file"); return
        }
        guard let pool = flo_pool_create(16, posix_vmem_ops()) else {
            brd_file_close(file)
            MacTest.expect(false, "load pool"); return
        }
        defer { flo_pool_destroy(pool) }
        defer { brd_file_close(file) }
        guard let doc = brd_doc_from_file(file, pool) else {
            brd_file_close(file)
            MacTest.expect(false, "load doc"); return
        }
        brd_cells_max_prime(doc)
        defer { brd_doc_close(doc) }

        MacTest.expectEq(Int(doc.pointee.line_count), 3, "trailing empty line after EOL")
        let lb = brd_doc_line_bytes(doc, 1)
        let line1 = String(decoding: UnsafeBufferPointer(start: lb.ptr, count: Int(lb.len)),
                           as: UTF8.self)
        MacTest.expectEq(line1, "мир", "line 1 bytes round-trip")
        /* Prime is an upper bound: internal bytes count as cells. */
        MacTest.expectEq(doc.pointee.max_cells, UInt32(6), "max_cells primed")
    }

    /* Selection and caret rects go through the same padding and flip as
     * the glyphs; read the pixels back to prove the overlay lands on the
     * grid. */
    private static func testOverlayPainting() {
        let metrics = GridMetrics.make(size: 13, scale: 2)
        let w = 300, h = 200
        let pxH = CGFloat(h)
        guard let ctx = CGContext(data: nil, width: w, height: h,
                                  bitsPerComponent: 8, bytesPerRow: 0,
                                  space: CGColorSpace(name: CGColorSpace.sRGB)!,
                                  bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
        else {
            MacTest.expect(false, "overlay context")
            return
        }
        let selection = EditGeometry.selectionRect(
            row: 0, cell0: 2, cell1: 5, metrics: metrics,
            hScroll: 0, viewPxH: pxH, screenRow: 0)
        let caret = EditGeometry.caretRect(
            row: 1, cell: 1, metrics: metrics,
            hScroll: 0, vScroll: 0, viewPxH: pxH, width: 4)
        let axisCaret = EditGeometry.caretRect(
            row: 2, cell: 3, metrics: metrics,
            hScroll: 0, vScroll: 0, viewPxH: pxH, width: 4)
        let overwriteBlock = EditGeometry.caretRect(
            row: 3, cell: 2, metrics: metrics,
            hScroll: 0, vScroll: 0, viewPxH: pxH, width: metrics.cellW * 2)
        RowPainter.draw(ctx: ctx, metrics: metrics, hScroll: 0, rows: [],
                        theme: RowPainter.Theme(),
                        viewPxW: CGFloat(w), viewPxH: pxH,
                        selection: [selection], caret: caret,
                        caretBlock: overwriteBlock,
                        axisCarets: [axisCaret])
        let rep = NSBitmapImageRep(cgImage: ctx.makeImage()!)
        func rgb(_ x: Int, _ y: Int) -> (CGFloat, CGFloat, CGFloat) {
            let c = rep.colorAt(x: x, y: y)!.usingColorSpace(.sRGB)!
            return (c.redComponent, c.greenComponent, c.blueComponent)
        }
        let selX = Int(EditGeometry.padLeft + metrics.cellW * 3.5)
        let selY = Int(EditGeometry.padTop + metrics.lineH * 0.5)
        let (sr, _, sb) = rgb(selX, selY)
        MacTest.expect(selX > 0 && selY > 0 && sb > sr, "selection painted on the grid")

        let caretX = Int(EditGeometry.padLeft + metrics.cellW + 1)
        let caretY = Int(EditGeometry.padTop + metrics.lineH * 1.5)
        let (cr, cg, cb) = rgb(caretX, caretY)
        MacTest.expect(cr < 0.2 && cg < 0.2 && cb < 0.2, "caret painted a row below")

        let axisX = Int(EditGeometry.padLeft + metrics.cellW * 3 + 1)
        let axisY = Int(EditGeometry.padTop + metrics.lineH * 2.5)
        let (ar, ag, ab) = rgb(axisX, axisY)
        MacTest.expect(ar < 0.2 && ag < 0.2 && ab < 0.2,
                       "axis caret bar painted on its row")

        let blockX = Int(EditGeometry.padLeft + metrics.cellW * 3)
        let blockY = Int(EditGeometry.padTop + metrics.lineH * 3.5)
        let (blr, blg, blb) = rgb(blockX, blockY)
        MacTest.expect(blr > 0.4 && blr < 0.7 && blg > 0.4 && blg < 0.7
                       && blb > 0.4 && blb < 0.7,
                       "overwrite block blends the caret colour")

        let (br, bg, bb) = rgb(w - 5, h - 5)
        MacTest.expect(br > 0.9 && bg > 0.9 && bb > 0.9, "background outside the overlay")

        /* Gutter and crosshair: the numbers sit in a fixed gutter while the
         * text origin moves, and the crosshair tints the text area only. */
        let gutter: CGFloat = 40
        guard let gctx = CGContext(data: nil, width: w, height: h,
                                   bitsPerComponent: 8, bytesPerRow: 0,
                                   space: CGColorSpace(name: CGColorSpace.sRGB)!,
                                   bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
        else { return }
        let gsel = EditGeometry.selectionRect(
            row: 0, cell0: 2, cell1: 5, metrics: metrics,
            hScroll: 0, viewPxH: pxH, screenRow: 0, gutter: gutter)
        let gcaret = EditGeometry.caretRect(
            row: 1, cell: 1, metrics: metrics,
            hScroll: 0, vScroll: 0, viewPxH: pxH, width: 4, gutter: gutter)
        let gutterRows = (0..<5).map {
            PaintRow(screenRow: $0, line: $0, isLineStart: true, endCell: 0,
                     data: RowDisplayData(row: $0, u16: [], clusters: []))
        }
        RowPainter.draw(ctx: gctx, metrics: metrics, hScroll: 0,
                        rows: gutterRows,
                        theme: RowPainter.Theme(),
                        viewPxW: CGFloat(w), viewPxH: pxH,
                        selection: [gsel], caret: gcaret,
                        gutter: gutter, visibleRows: 5,
                        caretLine: 1, caretScreenRow: 1, caretScreenCell: 1,
                        showCrosshair: true)
        let gout = NSBitmapImageRep(cgImage: gctx.makeImage()!)
        func grgb(_ x: Int, _ y: Int) -> (CGFloat, CGFloat, CGFloat) {
            let c = gout.colorAt(x: x, y: y)!.usingColorSpace(.sRGB)!
            return (c.redComponent, c.greenComponent, c.blueComponent)
        }
        let numberY = Int(EditGeometry.padTop + metrics.lineH * 1.5)
        let numberX = Int(gutter - EditGeometry.gutterPad - metrics.digitW * 0.5)
        let (nr, ng, nb) = grgb(numberX, numberY)
        MacTest.expect(nr < 0.9 && ng < 0.9 && nb < 0.9,
                       "line number painted in the gutter")
        let (xr, xg, xb) = grgb(w - 5, numberY)
        MacTest.expect(xr < 0.99 && xg < 0.99 && xb < 0.99, "crosshair row tint")
        let (pr, _, pb) = grgb(Int(gutter + EditGeometry.padLeft + metrics.cellW * 3.5),
                               Int(EditGeometry.padTop + metrics.lineH * 0.5))
        MacTest.expect(pb > pr, "selection past the gutter")
    }

    /* The bracket fill is painted above the crosshair, so a pair cell
     * inside the crosshair band still reads as the bracket colour. */
    private static func testBracketFill() {
        let metrics = GridMetrics.make(size: 13, scale: 2)
        let w = 300, h = 200
        let pxH = CGFloat(h)
        guard let ctx = CGContext(data: nil, width: w, height: h,
                                  bitsPerComponent: 8, bytesPerRow: 0,
                                  space: CGColorSpace(name: CGColorSpace.sRGB)!,
                                  bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
        else {
            MacTest.expect(false, "bracket context")
            return
        }
        let bracket = EditGeometry.selectionRect(
            row: 0, cell0: 1, cell1: 2, metrics: metrics,
            hScroll: 0, viewPxH: pxH, screenRow: 0)
        RowPainter.draw(ctx: ctx, metrics: metrics, hScroll: 0, rows: [],
                        theme: RowPainter.Theme(),
                        viewPxW: CGFloat(w), viewPxH: pxH,
                        brackets: [bracket],
                        caretScreenRow: 0, caretScreenCell: 1,
                        showCrosshair: true)
        let rep = NSBitmapImageRep(cgImage: ctx.makeImage()!)
        func rgb(_ x: Int, _ y: Int) -> (CGFloat, CGFloat, CGFloat) {
            let c = rep.colorAt(x: x, y: y)!.usingColorSpace(.sRGB)!
            return (c.redComponent, c.greenComponent, c.blueComponent)
        }
        let bx = Int(EditGeometry.padLeft + metrics.cellW * 1.5)
        let by = Int(EditGeometry.padTop + metrics.lineH * 0.5)
        let (br, bg, bb) = rgb(bx, by)
        MacTest.expect(bb > 0.9 && bb > br && bb > bg,
                       "bracket fill survives the crosshair")
        let (nr, _, nb) = rgb(Int(EditGeometry.padLeft + metrics.cellW * 3.5),
                              by)
        MacTest.expect(nr > br && nb > 0.9,
                       "crosshair outside the pair stays light")
    }

    /* A wrapped row stops at its clip cell: the slice margin may carry
     * clusters of the next row, but the painter must not draw them. */
    private static func testWrapRendering() {
        let metrics = GridMetrics.make(size: 13, scale: 2)
        let w = 400, h = 120
        let pxH = CGFloat(h)
        guard let pool = flo_pool_create(64, posix_vmem_ops()) else { return }
        defer { flo_pool_destroy(pool) }
        guard let doc = brd_doc_new(pool) else { return }
        defer { brd_doc_close(doc) }
        var ei = BrdEditInfo()
        var nr: Int32 = 0
        var nc: Int32 = 0
        for i in 0..<20 {
            _ = brd_doc_insert_cp(doc, 0, Int32(i), UInt32(UnicodeScalar("M").value),
                                  &ei, &nr, &nc)
        }
        guard let wrap = brd_wrap_create() else { return }
        defer { brd_wrap_destroy(wrap) }
        _ = brd_wrap_reset(wrap, doc.pointee.line_count)
        _ = brd_wrap_set_width(wrap, doc.pointee.line_count, 16)
        brd_wrap_note_version(wrap, doc.pointee.content_version)
        var wr = BrdWrapRow()
        guard brd_wrap_visual_to_row(wrap, doc, 0, &wr),
              wr.end_cell == 16,
              let data = RowSource.fetch(doc: doc, row: 0,
                                         firstCell: wr.start_cell,
                                         spanCells: wr.end_cell - wr.start_cell)
        else {
            MacTest.expect(false, "wrap fixture")
            return
        }
        MacTest.expectEq(Int(wr.end_cell - wr.start_cell), 16,
                         "wrapped row spans the wrap width")
        var rows: [PaintRow] = []
        rows.append(PaintRow(screenRow: 0, line: 0, isLineStart: true,
                             endCell: wr.end_cell, clipEndCell: wr.end_cell,
                             data: data))
        guard let ctx = CGContext(data: nil, width: w, height: h,
                                  bitsPerComponent: 8, bytesPerRow: 0,
                                  space: CGColorSpace(name: CGColorSpace.sRGB)!,
                                  bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
        else { return }
        RowPainter.draw(ctx: ctx, metrics: metrics, hScroll: 0, rows: rows,
                        theme: RowPainter.Theme(),
                        viewPxW: CGFloat(w), viewPxH: pxH)
        let rep = NSBitmapImageRep(cgImage: ctx.makeImage()!)
        func rgb(_ x: Int, _ y: Int) -> (CGFloat, CGFloat, CGFloat) {
            let c = rep.colorAt(x: x, y: y)!.usingColorSpace(.sRGB)!
            return (c.redComponent, c.greenComponent, c.blueComponent)
        }
        let y = Int(EditGeometry.padTop + metrics.lineH * 0.5)
        let inside = Int(EditGeometry.padLeft + metrics.cellW * 15.5)
        let clipped = Int(EditGeometry.padLeft + metrics.cellW * 16.5)
        let (ir, ig, ib) = rgb(inside, y)
        let (cr, cg, cb) = rgb(clipped, y)
        MacTest.expect(ir < 0.5 && ig < 0.5 && ib < 0.5,
                       "row glyph inside the clip painted")
        MacTest.expect(cr > 0.9 && cg > 0.9 && cb > 0.9,
                       "clusters past end_cell stay unpainted")
    }

    /* Numeric grid test: every cluster starts in its own cell box, CJK and
     * emoji cover two cells, and an h-scroll slice lands at the origin. */
    private static func testGridAlignment() {
        let metrics = GridMetrics.make(size: 13, scale: 2)
        let w = 300, h = 60
        withDoc("A你🚀x") { doc in
            func render(hScroll: UInt32, firstCell: UInt32,
                        span: UInt32) -> NSBitmapImageRep? {
                guard let data = RowSource.fetch(doc: doc, row: 0,
                                                 firstCell: firstCell,
                                                 spanCells: span),
                      let ctx = CGContext(
                        data: nil, width: w, height: h, bitsPerComponent: 8,
                        bytesPerRow: 0,
                        space: CGColorSpace(name: CGColorSpace.sRGB)!,
                        bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
                else { return nil }
                let row = PaintRow(screenRow: 0, line: 0, isLineStart: true,
                                   endCell: 6, data: data)
                RowPainter.draw(ctx: ctx, metrics: metrics, hScroll: hScroll,
                                rows: [row], theme: RowPainter.Theme(),
                                viewPxW: CGFloat(w), viewPxH: CGFloat(h))
                guard let image = ctx.makeImage() else { return nil }
                return NSBitmapImageRep(cgImage: image)
            }
            func inkMask(_ rep: NSBitmapImageRep) -> [Bool] {
                var mask = [Bool](repeating: false, count: w)
                for y in 0..<h {
                    for x in 0..<w {
                        let c = rep.colorAt(x: x, y: y)!
                            .usingColorSpace(.sRGB)!
                        if c.redComponent < 0.95
                            || c.greenComponent < 0.95
                            || c.blueComponent < 0.95 {
                            mask[x] = true
                        }
                    }
                }
                return mask
            }
            guard let rep = render(hScroll: 0, firstCell: 0, span: 8) else {
                MacTest.expect(false, "grid render")
                return
            }
            let mask = inkMask(rep)
            let origin = Int(EditGeometry.padLeft)
            let cell = metrics.cellW
            func cellStart(_ c: Int) -> Int {
                origin + Int(CGFloat(c) * cell)
            }
            func hasInk(_ from: Int, _ to: Int) -> Bool {
                let a = max(0, from)
                let b = min(w, to)
                guard a < b else { return false }
                for x in a..<b where mask[x] { return true }
                return false
            }
            let first = mask.firstIndex(of: true) ?? -1
            MacTest.expect(first >= origin - 1 && first < origin + Int(cell),
                           "ASCII starts in cell 0")
            MacTest.expect(hasInk(cellStart(1), cellStart(3)),
                           "CJK inks its 2-cell box")
            MacTest.expect(hasInk(cellStart(2) + 1, cellStart(3)),
                           "CJK reaches the second cell")
            MacTest.expect(hasInk(cellStart(3), cellStart(5)),
                           "emoji inks its 2-cell box")
            MacTest.expect(hasInk(cellStart(4) + 1, cellStart(5)),
                           "emoji reaches the second cell")
            MacTest.expect(hasInk(cellStart(5), cellStart(6)),
                           "trailing ASCII cell painted")
            let lastInk = mask.lastIndex(of: true) ?? w
            MacTest.expect(lastInk < cellStart(6) + 2,
                           "no ink past the last cluster")

            guard let scrolled = render(hScroll: 3, firstCell: 3, span: 3) else {
                MacTest.expect(false, "grid slice render")
                return
            }
            let smask = inkMask(scrolled)
            let scrollFirst = smask.firstIndex(of: true) ?? -1
            MacTest.expect(scrollFirst >= origin - 1
                           && scrollFirst < origin + Int(cell),
                           "h-scroll slice starts at the text origin")
        }
    }

    /* Single-glyph units fit their cell slot: narrow units center, wide
     * units scale and clip to the slot (the cell snap residue does not
     * trigger scaling). */
    private static func testUnitSlotFit() {
        func eq(_ a: CGFloat, _ b: CGFloat) -> Bool { abs(a - b) < 0.0001 }
        let center = CoreTextGrid.slotFit(advance: 10, boxW: 20)
        MacTest.expect(eq(center.xOffset, 5) && eq(center.scale, 1),
                       "slot fit centers a narrower unit")
        let equal = CoreTextGrid.slotFit(advance: 20, boxW: 20)
        MacTest.expect(eq(equal.xOffset, 0) && eq(equal.scale, 1),
                       "slot fit equal advance has no offset")
        let snapped = CoreTextGrid.slotFit(advance: 20.25, boxW: 20)
        MacTest.expect(eq(snapped.xOffset, 0) && eq(snapped.scale, 1),
                       "slot fit absorbs the cell snap residue")
        let wide = CoreTextGrid.slotFit(advance: 40, boxW: 20)
        MacTest.expect(eq(wide.xOffset, 0) && eq(wide.scale, 0.5),
                       "slot fit scales a wider unit")
        let zeroBox = CoreTextGrid.slotFit(advance: 10, boxW: 0)
        MacTest.expect(eq(zeroBox.xOffset, 0) && eq(zeroBox.scale, 1),
                       "slot fit ignores an empty box")
        let zeroAdv = CoreTextGrid.slotFit(advance: 0, boxW: 10)
        MacTest.expect(eq(zeroAdv.xOffset, 0) && eq(zeroAdv.scale, 1),
                       "slot fit ignores a zero advance")
        let inkShift = CoreTextGrid.slotFit(advance: 10, inkMin: 0,
                                            inkMax: 16, boxW: 20)
        MacTest.expect(eq(inkShift.xOffset, 4) && eq(inkShift.scale, 1),
                       "ink overhang shifts inside the slot")
        let inkScale = CoreTextGrid.slotFit(advance: 10, inkMin: 2,
                                            inkMax: 25, boxW: 20)
        MacTest.expect(eq(inkScale.xOffset, -2 * 20 / 23)
                       && eq(inkScale.scale, 20 / 23),
                       "ink wider than the slot scales and stays inside")
        let zeroInk = CoreTextGrid.slotFit(advance: 0, inkMin: 1,
                                           inkMax: 16, boxW: 10)
        MacTest.expect(eq(zeroInk.xOffset, -10 / 15)
                       && eq(zeroInk.scale, 10 / 15),
                       "zero-advance wide ink scales and stays inside")
        let zeroNarrow = CoreTextGrid.slotFit(advance: 0, inkMin: 1,
                                              inkMax: 5, boxW: 10)
        MacTest.expect(eq(zeroNarrow.xOffset, 2)
                       && eq(zeroNarrow.scale, 1),
                       "zero-advance narrow ink centers by ink")
        let wideInk = CoreTextGrid.slotFit(advance: 40, inkMin: 0,
                                           inkMax: 50, boxW: 20)
        MacTest.expect(eq(wideInk.xOffset, 0) && eq(wideInk.scale, 0.4),
                       "wide ink beyond wide advance sets the scale")

        let sizes: [(CGFloat, CGFloat)] = [
            (13, 1), (13, 2), (13, 3), (12, 2), (15, 2),
            (10, 4), (12, 4), (13, 4),
        ]
        for (size, scale) in sizes {
            let m = GridMetrics.make(size: size, scale: scale)
            guard let shape = CoreTextGrid.makeShape([0x4D], font: m.font),
                  let adv = shape.advances.first?.width else {
                MacTest.expect(false, "ASCII shape \(Int(size))@\(Int(scale))")
                continue
            }
            let fit = CoreTextGrid.slotFit(advance: adv, boxW: m.cellW)
            MacTest.expect(eq(fit.scale, 1),
                           "ASCII scale stays 1 at \(Int(size))@\(Int(scale))")
        }

        let metrics = GridMetrics.make(size: 13, scale: 2)
        let w = 160, h = 80
        func renderUnit(_ u16: [UniChar], metrics: GridMetrics,
                        x: CGFloat, boxW: CGFloat, baseline: CGFloat,
                        batch: CoreTextGrid.GlyphBatch?) -> [UInt8]? {
            var data = [UInt8](repeating: 0, count: w * h * 4)
            let ok = data.withUnsafeMutableBytes { raw -> Bool in
                guard let ctx = CGContext(
                    data: raw.baseAddress, width: w, height: h,
                    bitsPerComponent: 8, bytesPerRow: w * 4,
                    space: CGColorSpace(name: CGColorSpace.sRGB)!,
                    bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
                else { return false }
                ctx.setFillColor(CGColor(gray: 0, alpha: 1))
                CoreTextGrid.drawUnit(ctx: ctx, metrics: metrics, u16: u16,
                                      x: x, boxW: boxW, baselineY: baseline,
                                      batch: batch)
                batch?.flush(ctx: ctx)
                return true
            }
            return ok ? data : nil
        }
        func inkRange(_ data: [UInt8]) -> (minX: Int, maxX: Int, count: Int) {
            var minX = w, maxX = -1, count = 0
            for y in 0..<h {
                for x in 0..<w where data[(y * w + x) * 4 + 3] != 0 {
                    minX = min(minX, x)
                    maxX = max(maxX, x)
                    count += 1
                }
            }
            return (minX, maxX, count)
        }
        func inside(_ r: (minX: Int, maxX: Int, count: Int),
                    x: CGFloat, boxW: CGFloat) -> Bool {
            r.count > 0 && CGFloat(r.minX) >= x - 0.001
                && CGFloat(r.maxX) < x + boxW
        }

        let x: CGFloat = 20, baseline: CGFloat = 40
        let cell = metrics.cellW
        let mU16: [UniChar] = [0x4D]
        guard let mShape = CoreTextGrid.makeShape(mU16, font: metrics.font),
              let mAdv = mShape.advances.first?.width else {
            MacTest.expect(false, "M shape")
            return
        }

        let halfBox = cell / 2
        let narrowFit = CoreTextGrid.slotFit(advance: mAdv, boxW: halfBox)
        MacTest.expect(narrowFit.scale < 1, "half-cell box scales M")
        let narrowBatch = CoreTextGrid.GlyphBatch()
        if let narrow = renderUnit(mU16, metrics: metrics, x: x,
                                   boxW: halfBox, baseline: baseline,
                                   batch: narrowBatch) {
            let r = inkRange(narrow)
            MacTest.expect(inside(r, x: x, boxW: halfBox),
                           "scaled glyph ink stays in its slot")
            MacTest.expect(narrowBatch.drawCalls == 0
                           && narrowBatch.glyphCount == 0,
                           "scaled unit bypasses the batch")
        } else {
            MacTest.expect(false, "scaled M render")
        }

        let wideBox = cell * 2
        if let centered = renderUnit(mU16, metrics: metrics, x: x,
                                     boxW: wideBox, baseline: baseline,
                                     batch: nil) {
            let r = inkRange(centered)
            let gotCenter = (CGFloat(r.minX) + CGFloat(r.maxX) + 1) / 2
            MacTest.expect(inside(r, x: x, boxW: wideBox)
                           && abs(gotCenter - (x + wideBox / 2)) <= 1.5,
                           "narrower glyph centers in its slot")
        }
        let centerBatch = CoreTextGrid.GlyphBatch()
        _ = renderUnit(mU16, metrics: metrics, x: x, boxW: wideBox,
                       baseline: baseline, batch: centerBatch)
        MacTest.expect(centerBatch.drawCalls == 1
                       && centerBatch.glyphCount == 1,
                       "centered glyph stays batched")

        if let shape = CoreTextGrid.makeShape([0x2200], font: metrics.font),
           let adv = shape.advances.first?.width {
            let fit = CoreTextGrid.slotFit(advance: adv, boxW: wideBox)
            MacTest.expect(eq(fit.scale, 1) && fit.xOffset > 1,
                           "narrow glyph in a 2-cell slot is centered")
            if let data = renderUnit([0x2200], metrics: metrics, x: x,
                                     boxW: wideBox, baseline: baseline,
                                     batch: nil) {
                let r = inkRange(data)
                let gotCenter = (CGFloat(r.minX) + CGFloat(r.maxX) + 1) / 2
                MacTest.expect(inside(r, x: x, boxW: wideBox)
                               && abs(gotCenter - (x + wideBox / 2)) <= 2,
                               "U+2200 ink centers in its 2-cell slot")
            }
        }

        let emoji: [UniChar] = [0xD83D, 0xDE02]
        if let eshape = CoreTextGrid.makeShape(emoji, font: metrics.font),
           let eadv = eshape.advances.first?.width {
            if let data = renderUnit(emoji, metrics: metrics, x: x,
                                     boxW: wideBox, baseline: baseline,
                                     batch: nil) {
                let r = inkRange(data)
                MacTest.expect(inside(r, x: x, boxW: wideBox),
                               "emoji ink stays inside its 2-cell slot")
            }
            let oneFit = CoreTextGrid.slotFit(advance: eadv, boxW: cell)
            MacTest.expect(oneFit.scale < 1,
                           "color emoji wider than a 1-cell box scales")
            let eBatch = CoreTextGrid.GlyphBatch()
            if let data = renderUnit(emoji, metrics: metrics, x: x,
                                     boxW: cell, baseline: baseline,
                                     batch: eBatch) {
                let r = inkRange(data)
                MacTest.expect(inside(r, x: x, boxW: cell)
                               && eBatch.drawCalls == 0,
                               "scaled color emoji ink stays in its slot")
            }
        }

        if let shape = CoreTextGrid.makeShape([0x0104], font: metrics.font) {
            let fit = CoreTextGrid.slotFit(advance: shape.advance,
                                           inkMin: shape.inkMinX,
                                           inkMax: shape.inkMaxX, boxW: cell)
            MacTest.expect(eq(fit.scale, 1)
                           && shape.inkMinX + fit.xOffset >= -0.001
                           && shape.inkMaxX + fit.xOffset <= cell + 0.001,
                           "ink-only glyph U+0104 stays inside its cell")
        }
        if let shape = CoreTextGrid.makeShape([0x20DE], font: metrics.font) {
            let fit = CoreTextGrid.slotFit(advance: shape.advance,
                                           inkMin: shape.inkMinX,
                                           inkMax: shape.inkMaxX, boxW: cell)
            MacTest.expect(fit.scale < 1,
                           "wide-ink combining mark scales")
            if let data = renderUnit([0x20DE], metrics: metrics, x: x,
                                     boxW: cell, baseline: baseline,
                                     batch: nil) {
                MacTest.expect(inside(inkRange(data), x: x, boxW: cell),
                               "wide-ink combining mark stays inside its cell")
            }
        }
        let combining: [UniChar] = [0x78, 0x0301]
        if let shape = CoreTextGrid.makeShape(combining, font: metrics.font) {
            MacTest.expect(shape.glyphs.count > 1,
                           "combining cluster shapes to multiple glyphs")
            let fit = CoreTextGrid.slotFit(advance: shape.advance,
                                           inkMin: shape.inkMinX,
                                           inkMax: shape.inkMaxX, boxW: cell)
            MacTest.expect(eq(fit.scale, 1),
                           "combining cluster does not scale")
            if let data = renderUnit(combining, metrics: metrics, x: x,
                                     boxW: cell, baseline: baseline,
                                     batch: nil) {
                MacTest.expect(inside(inkRange(data), x: x, boxW: cell),
                               "combining cluster ink stays inside its cell")
            }
        }
        let woman: [UniChar] = [0xD83D, 0xDC69]
        let zwjWoman: [UniChar] = [0x200D, 0xD83D, 0xDC69]
        if let single = renderUnit(woman, metrics: metrics, x: x,
                                   boxW: wideBox, baseline: baseline,
                                   batch: nil),
           let joined = renderUnit(zwjWoman, metrics: metrics, x: x,
                                   boxW: wideBox, baseline: baseline,
                                   batch: nil) {
            MacTest.expect(single == joined,
                           "GB11 ZWJ component matches the centered emoji")
            let joinedBatch = CoreTextGrid.GlyphBatch()
            if let batched = renderUnit(zwjWoman, metrics: metrics, x: x,
                                        boxW: wideBox, baseline: baseline,
                                        batch: joinedBatch) {
                MacTest.expect(batched == joined
                               && joinedBatch.drawCalls == 1
                               && joinedBatch.glyphCount == 2,
                               "GB11 ZWJ component batch parity")
            }
        }

        if let shape = CoreTextGrid.makeShape([0x0604], font: metrics.font),
           let adv = shape.advances.first?.width {
            let fit = CoreTextGrid.slotFit(advance: adv, boxW: wideBox)
            MacTest.expect(fit.scale < 1,
                           "wide fallback glyph U+0604 scales")
            let fBatch = CoreTextGrid.GlyphBatch()
            if let data = renderUnit([0x0604], metrics: metrics, x: x,
                                     boxW: wideBox, baseline: baseline,
                                     batch: fBatch) {
                let r = inkRange(data)
                MacTest.expect(inside(r, x: x, boxW: wideBox)
                               && fBatch.drawCalls == 0,
                               "scaled fallback glyph ink stays in its slot")
            }
        }

        let m1 = GridMetrics.make(size: 13, scale: 1)
        let ascii1 = CoreTextGrid.GlyphBatch()
        if let data = renderUnit([0x4D], metrics: m1, x: x, boxW: m1.cellW,
                                 baseline: baseline, batch: ascii1) {
            let r = inkRange(data)
            MacTest.expect(ascii1.drawCalls == 1 && ascii1.glyphCount == 1,
                           "1x ASCII stays batched, not scaled")
            MacTest.expect(r.count > 0
                           && CGFloat(r.maxX - r.minX + 1) > 0.75 * m1.cellW,
                           "1x ASCII ink is not clipped away")
        }

        func renderSeq(_ batch: CoreTextGrid.GlyphBatch?) -> [UInt8]? {
            var data = [UInt8](repeating: 0, count: w * h * 4)
            let ok = data.withUnsafeMutableBytes { raw -> Bool in
                guard let ctx = CGContext(
                    data: raw.baseAddress, width: w, height: h,
                    bitsPerComponent: 8, bytesPerRow: w * 4,
                    space: CGColorSpace(name: CGColorSpace.sRGB)!,
                    bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
                else { return false }
                ctx.setFillColor(CGColor(gray: 0, alpha: 1))
                CoreTextGrid.drawUnit(ctx: ctx, metrics: metrics,
                                      u16: [0x41], x: x, boxW: cell,
                                      baselineY: baseline, batch: batch)
                CoreTextGrid.drawUnit(ctx: ctx, metrics: metrics,
                                      u16: [0x4D], x: x + cell,
                                      boxW: halfBox, baselineY: baseline,
                                      batch: batch)
                CoreTextGrid.drawUnit(ctx: ctx, metrics: metrics,
                                      u16: [0x42], x: x + cell * 2,
                                      boxW: cell, baselineY: baseline,
                                      batch: batch)
                batch?.flush(ctx: ctx)
                return true
            }
            return ok ? data : nil
        }
        if let plain = renderSeq(nil), let batched = renderSeq(
            CoreTextGrid.GlyphBatch()) {
            MacTest.expect(plain == batched,
                           "batch and direct paths match around a scaled unit")
        } else {
            MacTest.expect(false, "batch parity render")
        }

        withDoc("👨‍👩‍👧‍👦") { doc in
            guard let data = RowSource.fetch(doc: doc, row: 0, firstCell: 0,
                                             spanCells: 12) else {
                MacTest.expect(false, "GB11 fixture")
                return
            }
            let row = PaintRow(screenRow: 0, line: 0, isLineStart: true,
                               endCell: 8, data: data)
            let fw = 220, fh = 80
            var pixels = [UInt8](repeating: 0, count: fw * fh * 4)
            let ok = pixels.withUnsafeMutableBytes { raw -> Bool in
                guard let ctx = CGContext(
                    data: raw.baseAddress, width: fw, height: fh,
                    bitsPerComponent: 8, bytesPerRow: fw * 4,
                    space: CGColorSpace(name: CGColorSpace.sRGB)!,
                    bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
                else { return false }
                RowPainter.draw(ctx: ctx, metrics: metrics, hScroll: 0,
                                rows: [row], theme: RowPainter.Theme(),
                                viewPxW: CGFloat(fw), viewPxH: CGFloat(fh))
                return true
            }
            guard ok else {
                MacTest.expect(false, "GB11 render")
                return
            }
            var minX = fw, maxX = -1
            for y in 0..<fh {
                for x in 0..<fw {
                    let i = (y * fw + x) * 4
                    if pixels[i] < 245 || pixels[i + 1] < 245
                        || pixels[i + 2] < 245 {
                        minX = min(minX, x)
                        maxX = max(maxX, x)
                    }
                }
            }
            let origin = Int(EditGeometry.padLeft)
            MacTest.expect(maxX >= 0 && minX >= origin - 1,
                           "GB11 family ink starts at the text origin")
            MacTest.expect(CGFloat(maxX) < CGFloat(origin) + 8 * cell,
                           "GB11 family ink stays inside its 8 cells")
        }
    }

    /* An escape cluster (undecodable byte) paints one cell, not two. */
    private static func testEscapeCell() {
        let metrics = GridMetrics.make(size: 13, scale: 2)
        let w = 200, h = 60
        guard let pool = flo_pool_create(64, posix_vmem_ops()) else { return }
        defer { flo_pool_destroy(pool) }
        guard let doc = brd_doc_new(pool) else { return }
        defer { brd_doc_close(doc) }
        let bytes: [UInt8] = [0x41, 0xED, 0xB3, 0xBF, 0x20]
        var ei = BrdEditInfo()
        var nr: Int32 = 0
        var nc: Int32 = 0
        let ok = bytes.withUnsafeBufferPointer {
            brd_doc_insert_bytes(doc, 0, 0, $0.baseAddress, UInt32($0.count),
                                 &ei, &nr, &nc)
        }
        guard ok,
              let data = RowSource.fetch(doc: doc, row: 0, firstCell: 0,
                                         spanCells: 8),
              let ctx = CGContext(
                data: nil, width: w, height: h, bitsPerComponent: 8,
                bytesPerRow: 0,
                space: CGColorSpace(name: CGColorSpace.sRGB)!,
                bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
        else {
            MacTest.expect(false, "escape cell fixture")
            return
        }
        let row = PaintRow(screenRow: 0, line: 0, isLineStart: true,
                           endCell: 3, data: data)
        RowPainter.draw(ctx: ctx, metrics: metrics, hScroll: 0,
                        rows: [row], theme: RowPainter.Theme(),
                        viewPxW: CGFloat(w), viewPxH: CGFloat(h))
        let rep = NSBitmapImageRep(cgImage: ctx.makeImage()!)
        let origin = Int(EditGeometry.padLeft)
        let cell = Int(metrics.cellW)
        func hasInk(_ from: Int, _ to: Int) -> Bool {
            for y in 0..<h {
                for x in max(0, from)..<min(w, to) {
                    let c = rep.colorAt(x: x, y: y)!.usingColorSpace(.sRGB)!
                    if c.redComponent < 0.95 || c.greenComponent < 0.95
                        || c.blueComponent < 0.95 {
                        return true
                    }
                }
            }
            return false
        }
        MacTest.expect(hasInk(origin + cell, origin + 2 * cell),
                       "escape glyph paints its cell")
        MacTest.expect(!hasInk(origin + 2 * cell, origin + 3 * cell),
                       "escape does not spill into the next cell")
    }

    /* Invisibles' EOL arrows sit in the cells after the last cluster. */
    private static func withDoc(_ text: String,
                                _ body: (UnsafeMutablePointer<BrdDoc>) -> Void) {
        guard let pool = flo_pool_create(64, posix_vmem_ops()) else { return }
        defer { flo_pool_destroy(pool) }
        guard let doc = brd_doc_new(pool) else { return }
        defer { brd_doc_close(doc) }
        let bytes = Array(text.utf8)
        guard !bytes.isEmpty else { return }
        var ei = BrdEditInfo()
        var nr: Int32 = 0
        var nc: Int32 = 0
        _ = bytes.withUnsafeBufferPointer {
            brd_doc_insert_external_bytes(doc, 0, 0, $0.baseAddress,
                                          UInt32($0.count), &ei, &nr, &nc)
        }
        body(doc)
    }

    /* A continuation row draws from the text origin: the slice cells are
     * line-absolute, the painter rebases them by the wrap break. */
    private static func testWrapContinuationPaint() {
        let metrics = GridMetrics.make(size: 13, scale: 2)
        let w = 400, h = 120
        guard let pool = flo_pool_create(64, posix_vmem_ops()) else { return }
        defer { flo_pool_destroy(pool) }
        guard let doc = brd_doc_new(pool) else { return }
        defer { brd_doc_close(doc) }
        var ei = BrdEditInfo()
        var nr: Int32 = 0
        var nc: Int32 = 0
        for i in 0..<40 {
            _ = brd_doc_insert_cp(doc, 0, Int32(i), 77, &ei, &nr, &nc)
        }
        guard let wrap = brd_wrap_create() else { return }
        defer { brd_wrap_destroy(wrap) }
        _ = brd_wrap_reset(wrap, doc.pointee.line_count)
        _ = brd_wrap_set_width(wrap, doc.pointee.line_count, 16)
        brd_wrap_note_version(wrap, doc.pointee.content_version)
        while true {
            var done = false
            guard brd_wrap_scan_step(wrap, doc, 64, 8192, &done) else { break }
            if done { break }
        }
        var wr = BrdWrapRow()
        guard brd_wrap_visual_to_row(wrap, doc, 1, &wr),
              let data = RowSource.fetch(doc: doc, row: 0,
                                         firstCell: wr.start_cell,
                                         spanCells: wr.end_cell - wr.start_cell,
                                         seedCell: wr.start_cell,
                                         seedByte: wr.start_byte) else {
            MacTest.expect(false, "continuation paint fixture")
            return
        }
        let rows = [PaintRow(screenRow: 0, line: 0, isLineStart: false,
                             endCell: wr.end_cell, clipEndCell: wr.end_cell,
                             cellBase: wr.start_cell, data: data)]
        guard let ctx = CGContext(data: nil, width: w, height: h,
                                  bitsPerComponent: 8, bytesPerRow: 0,
                                  space: CGColorSpace(name: CGColorSpace.sRGB)!,
                                  bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
        else { return }
        RowPainter.draw(ctx: ctx, metrics: metrics, hScroll: 0, rows: rows,
                        theme: RowPainter.Theme(),
                        viewPxW: CGFloat(w), viewPxH: CGFloat(h))
        let rep = NSBitmapImageRep(cgImage: ctx.makeImage()!)
        let y = Int(EditGeometry.padTop + metrics.lineH * 0.5)
        var minX = w
        var maxX = -1
        for x in 0..<w {
            let c = rep.colorAt(x: x, y: y)!.usingColorSpace(.sRGB)!
            if c.redComponent < 0.5 && c.greenComponent < 0.5 {
                minX = min(minX, x)
                maxX = max(maxX, x)
            }
        }
        let origin = CGFloat(EditGeometry.padLeft)
        MacTest.expect(CGFloat(minX) <= origin + metrics.cellW,
                       "continuation starts at the text origin")
        MacTest.expect(CGFloat(maxX) < origin + 16 * metrics.cellW,
                       "continuation stops at the wrap break")
    }

    /* IME marked text: the underline covers exactly the marked cells and
     * leaves the rest of the row untouched. */
    private static func testMarkedUnderline() {
        let metrics = GridMetrics.make(size: 13, scale: 2)
        let w = 240, h = 60
        withDoc("abcdef") { doc in
            guard let data = RowSource.fetch(doc: doc, row: 0, firstCell: 0,
                                             spanCells: 8) else {
                MacTest.expect(false, "marked fixture")
                return
            }
            func render(marked: Bool) -> NSBitmapImageRep? {
                guard let ctx = CGContext(
                    data: nil, width: w, height: h, bitsPerComponent: 8,
                    bytesPerRow: 0,
                    space: CGColorSpace(name: CGColorSpace.sRGB)!,
                    bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
                else { return nil }
                var row = PaintRow(screenRow: 0, line: 0, isLineStart: true,
                                   endCell: 6, data: data)
                if marked {
                    row.markedCell0 = 1
                    row.markedCell1 = 4
                }
                RowPainter.draw(ctx: ctx, metrics: metrics, hScroll: 0,
                                rows: [row], theme: RowPainter.Theme(),
                                viewPxW: CGFloat(w), viewPxH: CGFloat(h))
                guard let image = ctx.makeImage() else { return nil }
                return NSBitmapImageRep(cgImage: image)
            }
            guard let plain = render(marked: false),
                  let marked = render(marked: true) else {
                MacTest.expect(false, "marked render")
                return
            }
            func rgb(_ rep: NSBitmapImageRep, _ x: Int,
                     _ y: Int) -> (CGFloat, CGFloat, CGFloat) {
                let c = rep.colorAt(x: x, y: y)!.usingColorSpace(.sRGB)!
                return (c.redComponent, c.greenComponent, c.blueComponent)
            }
            var diff = 0
            var minX = w
            var maxX = -1
            for y in 0..<h {
                for x in 0..<w {
                    let a = rgb(plain, x, y)
                    let b = rgb(marked, x, y)
                    if abs(a.0 - b.0) > 0.01 || abs(a.1 - b.1) > 0.01
                        || abs(a.2 - b.2) > 0.01 {
                        diff += 1
                        minX = min(minX, x)
                        maxX = max(maxX, x)
                    }
                }
            }
            MacTest.expect(diff > 0, "marked underline painted")
            let origin = CGFloat(EditGeometry.padLeft)
            MacTest.expect(CGFloat(minX) >= origin + metrics.cellW - 2,
                           "underline starts at the first marked cell")
            MacTest.expect(CGFloat(maxX) <= origin + 4 * metrics.cellW + 2,
                           "underline ends at the last marked cell")
        }
    }

    /* A wrapped continuation row must keep line-absolute cluster cells:
     * the slice starts four cells before the wrap break. */
    private static func testContinuationSlice() {
        withDoc(String(repeating: "M", count: 40)) { doc in
            guard let wrap = brd_wrap_create() else { return }
            defer { brd_wrap_destroy(wrap) }
            _ = brd_wrap_reset(wrap, doc.pointee.line_count)
            _ = brd_wrap_set_width(wrap, doc.pointee.line_count, 16)
            brd_wrap_note_version(wrap, doc.pointee.content_version)
            while true {
                var done = false
                guard brd_wrap_scan_step(wrap, doc, 64, 8192, &done) else {
                    break
                }
                if done { break }
            }
            var wr = BrdWrapRow()
            guard brd_wrap_visual_to_row(wrap, doc, 1, &wr) else {
                MacTest.expect(false, "continuation row")
                return
            }
            MacTest.expectEq(wr.start_cell, 16, "second visual row starts at 16")
            guard let data = RowSource.fetch(
                doc: doc, row: 0, firstCell: wr.start_cell,
                spanCells: wr.end_cell - wr.start_cell) else {
                MacTest.expect(false, "continuation slice")
                return
            }
            MacTest.expectEq(Int(data.clusters.first?.firstCell ?? 0), 12,
                             "slice starts at the margin cluster")
            let cells = data.clusters.map { Int($0.firstCell) }
            MacTest.expect(cells == cells.sorted(), "cluster cells ascend")
            MacTest.expectEq(Set(cells).count, cells.count,
                             "cluster cells are distinct")
        }
    }

    /* Syntax spans colour whole clusters: a JSON key is STRING and a digit
     * is NUMBER, and both survive the RowCache. */
    private static func testSyntaxStyles() {
        withDoc("{\"key\": 1}") { doc in
            _ = brd_lex_attach(doc, BRD_LANG_JSON)
            let cache = RowCache()
            guard let row = cache.row(doc: doc, row: 0, firstCell: 0,
                                      spanCells: 20, showInvis: false,
                                      fontVersion: 0) else {
                MacTest.expect(false, "syntax row")
                return
            }
            MacTest.expect(row.styles.contains { $0 != 0 },
                           "syntax styles applied")
            func style(atByte byte: Int) -> UInt8? {
                guard let i = row.data.clusters.firstIndex(where: {
                    $0.byteOff == UInt32(byte)
                }) else { return nil }
                return row.styles[i]
            }
            MacTest.expectEq(style(atByte: 2),
                             UInt8(BRD_LEX_K_TYPE.rawValue) + 1,
                             "JSON key cluster is a type")
            MacTest.expectEq(style(atByte: 8),
                             UInt8(BRD_LEX_K_NUMBER.rawValue) + 1,
                             "digit cluster is a number")
        }
    }

    /* A string span that crosses a wrap break keeps colouring the
     * continuation row: style mapping uses line-absolute byte offsets. */
    private static func testSyntaxStylesWrap() {
        let text = "{\"k\": \"" + String(repeating: "a", count: 40) + "\"}"
        withDoc(text) { doc in
            _ = brd_lex_attach(doc, BRD_LANG_JSON)
            guard let wrap = brd_wrap_create() else { return }
            defer { brd_wrap_destroy(wrap) }
            _ = brd_wrap_reset(wrap, doc.pointee.line_count)
            _ = brd_wrap_set_width(wrap, doc.pointee.line_count, 16)
            brd_wrap_note_version(wrap, doc.pointee.content_version)
            while true {
                var done = false
                guard brd_wrap_scan_step(wrap, doc, 64, 8192, &done) else {
                    break
                }
                if done { break }
            }
            var wr = BrdWrapRow()
            guard brd_wrap_visual_to_row(wrap, doc, 1, &wr) else {
                MacTest.expect(false, "style continuation row")
                return
            }
            let cache = RowCache()
            guard let row = cache.row(
                doc: doc, row: 0, firstCell: wr.start_cell,
                spanCells: wr.end_cell - wr.start_cell, showInvis: false,
                fontVersion: 0, seedCell: wr.start_cell,
                seedByte: wr.start_byte) else {
                MacTest.expect(false, "style continuation slice")
                return
            }
            MacTest.expect(row.styles.contains { $0 != 0 },
                           "string style crosses the wrap break")
        }
    }

    /* Diagnostics paint a red zigzag under the span and a rounded tint
     * behind the line number, both from the published span list. */
    private static func testDiagPainting() {
        withDoc("{\"a\": }") { doc in
            _ = brd_diag_attach_limit(doc, BRD_DIAG_JSON,
                                      BRD_DIAG_JSON_STRICT.rawValue, 100)
            var steps = 0
            while brd_diag_pending(doc) && steps < 1000 {
                _ = brd_diag_scan_step(doc, 65536)
                steps += 1
            }
            var spans: UnsafePointer<BrdDiagSpan>?
            var count: UInt32 = 0
            guard brd_diag_line_view(doc, 0, &spans, &count) > 0,
                  let spans = spans else {
                MacTest.expect(false, "diagnostics published")
                return
            }
            let span = spans[0]
            let c0 = Int(brd_grid_cell_of_col(doc, 0, span.start))
            var c1 = Int(brd_grid_cell_of_col(doc, 0,
                                              span.end > span.start
                                                  ? span.end
                                                  : span.start + 1))
            if c1 <= c0 { c1 = c0 + 1 }
            guard let data = RowSource.fetch(doc: doc, row: 0, firstCell: 0,
                                             spanCells: 32) else {
                MacTest.expect(false, "diag row")
                return
            }
            var row = PaintRow(screenRow: 0, line: 0, isLineStart: true,
                               endCell: 0, data: data)
            row.diags = [DiagMark(cell0: c0, cell1: c1)]
            row.diagSeverity = UInt8(BRD_DIAG_SEV_ERROR.rawValue)

            let metrics = GridMetrics.make(size: 13, scale: 2)
            let w = 500, h = 120
            let pxH = CGFloat(h)
            let gutter = EditGeometry.gutterWidth(lineCount: 1,
                                                  metrics: metrics,
                                                  showLineNumbers: true)
            guard let ctx = CGContext(
                data: nil, width: w, height: h, bitsPerComponent: 8,
                bytesPerRow: 0,
                space: CGColorSpace(name: CGColorSpace.sRGB)!,
                bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
            else { return }
            RowPainter.draw(ctx: ctx, metrics: metrics, hScroll: 0,
                            rows: [row], theme: RowPainter.Theme(),
                            viewPxW: CGFloat(w), viewPxH: pxH,
                            gutter: gutter, visibleRows: 4, caretLine: 0)
            guard let image = ctx.makeImage() else { return }
            let rep = NSBitmapImageRep(cgImage: image)
            func rgb(_ x: Int, _ y: Int) -> (CGFloat, CGFloat, CGFloat)? {
                guard x >= 0, x < w, y >= 0, y < h,
                      let c = rep.colorAt(x: x, y: y)?
                          .usingColorSpace(.sRGB) else { return nil }
                return (c.redComponent, c.greenComponent, c.blueComponent)
            }
            func isRed(_ x: Int, _ y: Int) -> Bool {
                guard let (r, g, b) = rgb(x, y) else { return false }
                return r > 0.5 && g < 0.5 && b < 0.5
            }
            func isRedTint(_ x: Int, _ y: Int) -> Bool {
                guard let (r, g, b) = rgb(x, y) else { return false }
                return r > g + 0.08 && r > b + 0.08 && r > 0.85
            }
            func isWhite(_ x: Int, _ y: Int) -> Bool {
                guard let (r, g, b) = rgb(x, y) else { return false }
                return r > 0.97 && g > 0.97 && b > 0.97
            }
            var zigzag = false
            var zigzagHigh = false
            let x0 = Int(EditGeometry.textOrigin(gutter: gutter)
                         + CGFloat(c0) * metrics.cellW) + 2
            let yBase = Int(EditGeometry.padTop + metrics.lineH)
            for dx in -2...4 {
                for dy in -9...2 where isRed(x0 + dx, yBase + dy) {
                    zigzag = true
                    if dy <= -5 { zigzagHigh = true }
                }
            }
            MacTest.expect(zigzag, "diagnostic zigzag painted")
            MacTest.expect(zigzagHigh, "diagnostic zigzag strengthened")

            let rightEdge = gutter - EditGeometry.gutterPad
            let unit = max(1, metrics.scale)
            let padY = unit
            let midY = Int(EditGeometry.padTop + metrics.lineH * 0.5)
            let xRight = Int(rightEdge) + 1
            MacTest.expect(isWhite(1, midY), "no left-edge gutter marker")
            MacTest.expect(isRedTint(xRight, midY),
                           "diagnostic badge behind the line number")
            MacTest.expect(isRedTint(xRight, Int(EditGeometry.padTop + padY) + 3),
                           "diagnostic badge reaches the top of the number")
            MacTest.expect(isWhite(xRight, Int(EditGeometry.padTop)),
                           "diagnostic badge stays inside the row")
            MacTest.expect(
                isWhite(xRight, Int(EditGeometry.padTop + metrics.lineH) - 1),
                "diagnostic badge clears the row bottom")
            var darkDigit = false
            let numberX = Int(rightEdge - metrics.digitW)
            let badgeTop = Int(EditGeometry.padTop) + Int(padY)
            let badgeBottom = Int(EditGeometry.padTop + metrics.lineH)
            for x in numberX..<Int(rightEdge) {
                for y in badgeTop..<badgeBottom {
                    if let (r, g, b) = rgb(x, y),
                       r < 0.75, g < 0.75, b < 0.75 {
                        darkDigit = true
                    }
                }
            }
            MacTest.expect(darkDigit, "line number painted over the badge")
        }
    }

    private static func testDiagWarningPainting() {
        withDoc("/ x") { doc in
            _ = brd_diag_attach(doc, BRD_DIAG_SYSTEMVERILOG, 0)
            var steps = 0
            while brd_diag_pending(doc) && steps < 1000 {
                _ = brd_diag_scan_step(doc, 65536)
                steps += 1
            }
            var errors: UInt32 = 0
            var warnings: UInt32 = 0
            brd_diag_counts(doc, &errors, &warnings)
            MacTest.expectEq(errors, 0, "single slash has no errors")
            MacTest.expectEq(warnings, 1, "single slash is a warning")
            var spans: UnsafePointer<BrdDiagSpan>?
            var count: UInt32 = 0
            guard brd_diag_line_view(doc, 0, &spans, &count) > 0,
                  let spans = spans else {
                MacTest.expect(false, "warning diagnostics published")
                return
            }
            let span = spans[0]
            let warnSev = UInt8(BRD_DIAG_SEV_WARN.rawValue)
            MacTest.expectEq(span.severity, warnSev, "span carries warning")
            let c0 = Int(brd_grid_cell_of_col(doc, 0, span.start))
            var c1 = Int(brd_grid_cell_of_col(doc, 0,
                                              span.end > span.start
                                                  ? span.end
                                                  : span.start + 1))
            if c1 <= c0 { c1 = c0 + 1 }
            guard let data = RowSource.fetch(doc: doc, row: 0, firstCell: 0,
                                             spanCells: 32) else {
                MacTest.expect(false, "warning row")
                return
            }
            var row = PaintRow(screenRow: 0, line: 0, isLineStart: true,
                               endCell: 0, data: data)
            row.diags = [DiagMark(cell0: c0, cell1: c1, severity: warnSev)]
            row.diagSeverity = warnSev

            let metrics = GridMetrics.make(size: 13, scale: 2)
            let w = 500, h = 120
            let pxH = CGFloat(h)
            let gutter = EditGeometry.gutterWidth(lineCount: 1,
                                                  metrics: metrics,
                                                  showLineNumbers: true)
            guard let ctx = CGContext(
                data: nil, width: w, height: h, bitsPerComponent: 8,
                bytesPerRow: 0,
                space: CGColorSpace(name: CGColorSpace.sRGB)!,
                bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
            else { return }
            RowPainter.draw(ctx: ctx, metrics: metrics, hScroll: 0,
                            rows: [row], theme: RowPainter.Theme(),
                            viewPxW: CGFloat(w), viewPxH: pxH,
                            gutter: gutter, visibleRows: 4, caretLine: 0)
            guard let image = ctx.makeImage() else { return }
            let rep = NSBitmapImageRep(cgImage: image)
            func rgb(_ x: Int, _ y: Int) -> (CGFloat, CGFloat, CGFloat)? {
                guard x >= 0, x < w, y >= 0, y < h,
                      let c = rep.colorAt(x: x, y: y)?
                          .usingColorSpace(.sRGB) else { return nil }
                return (c.redComponent, c.greenComponent, c.blueComponent)
            }
            func isYellow(_ x: Int, _ y: Int) -> Bool {
                guard let (r, g, b) = rgb(x, y) else { return false }
                return r > g + 0.03 && g > b + 0.15 && b < 0.92
            }
            func isYellowTint(_ x: Int, _ y: Int) -> Bool {
                guard let (r, g, b) = rgb(x, y) else { return false }
                return r > 0.85 && g > b + 0.05 && r > g
            }
            func isRedTint(_ x: Int, _ y: Int) -> Bool {
                guard let (r, g, b) = rgb(x, y) else { return false }
                return r > g + 0.08 && r > b + 0.08 && r > 0.85
            }
            var zigzag = false
            let x0 = Int(EditGeometry.textOrigin(gutter: gutter)
                         + CGFloat(c0) * metrics.cellW) + 2
            let yBase = Int(EditGeometry.padTop + metrics.lineH)
            for dx in -2...4 {
                for dy in -9...2 where isYellow(x0 + dx, yBase + dy) {
                    zigzag = true
                }
            }
            MacTest.expect(zigzag, "warning zigzag painted yellow")

            let rightEdge = gutter - EditGeometry.gutterPad
            let midY = Int(EditGeometry.padTop + metrics.lineH * 0.5)
            let xRight = Int(rightEdge) + 1
            MacTest.expect(isYellowTint(xRight, midY),
                           "warning badge behind the line number")
            MacTest.expect(!isRedTint(xRight, midY),
                           "warning badge is not red")
        }
    }

    private static func testDiagErrorWinsOverWarning() {
        withDoc("<div><legend>x\n") { doc in
            _ = brd_diag_attach(doc, BRD_DIAG_HTML, 0)
            var steps = 0
            while brd_diag_pending(doc) && steps < 1000 {
                _ = brd_diag_scan_step(doc, 65536)
                steps += 1
            }
            var errors: UInt32 = 0
            var warnings: UInt32 = 0
            brd_diag_counts(doc, &errors, &warnings)
            MacTest.expectEq(errors, 2, "html fixture has two errors")
            MacTest.expectEq(warnings, 1, "html fixture has one warning")
            var spans: UnsafePointer<BrdDiagSpan>?
            var count: UInt32 = 0
            guard brd_diag_line_view(doc, 0, &spans, &count) > 0,
                  let spans = spans else {
                MacTest.expect(false, "html diagnostics published")
                return
            }
            var marks: [DiagMark] = []
            for i in 0..<Int(count) {
                let span = spans[i]
                let c0 = Int(brd_grid_cell_of_col(doc, 0, span.start))
                var c1 = Int(brd_grid_cell_of_col(doc, 0,
                                                  span.end > span.start
                                                      ? span.end
                                                      : span.start + 1))
                if c1 <= c0 { c1 = c0 + 1 }
                marks.append(DiagMark(cell0: c0, cell1: c1,
                                      severity: span.severity))
            }
            guard let data = RowSource.fetch(doc: doc, row: 0, firstCell: 0,
                                             spanCells: 32) else {
                MacTest.expect(false, "html warning row")
                return
            }
            let errSev = UInt8(BRD_DIAG_SEV_ERROR.rawValue)
            var row = PaintRow(screenRow: 0, line: 0, isLineStart: true,
                               endCell: 0, data: data)
            row.diags = marks
            row.diagSeverity = errSev

            let metrics = GridMetrics.make(size: 13, scale: 2)
            let w = 500, h = 120
            let pxH = CGFloat(h)
            let gutter = EditGeometry.gutterWidth(lineCount: 1,
                                                  metrics: metrics,
                                                  showLineNumbers: true)
            guard let ctx = CGContext(
                data: nil, width: w, height: h, bitsPerComponent: 8,
                bytesPerRow: 0,
                space: CGColorSpace(name: CGColorSpace.sRGB)!,
                bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
            else { return }
            RowPainter.draw(ctx: ctx, metrics: metrics, hScroll: 0,
                            rows: [row], theme: RowPainter.Theme(),
                            viewPxW: CGFloat(w), viewPxH: pxH,
                            gutter: gutter, visibleRows: 4, caretLine: 0)
            guard let image = ctx.makeImage() else { return }
            let rep = NSBitmapImageRep(cgImage: image)
            func rgb(_ x: Int, _ y: Int) -> (CGFloat, CGFloat, CGFloat)? {
                guard x >= 0, x < w, y >= 0, y < h,
                      let c = rep.colorAt(x: x, y: y)?
                          .usingColorSpace(.sRGB) else { return nil }
                return (c.redComponent, c.greenComponent, c.blueComponent)
            }
            func isRed(_ x: Int, _ y: Int) -> Bool {
                guard let (r, g, b) = rgb(x, y) else { return false }
                return r > 0.5 && g < 0.5 && b < 0.5
            }
            func isYellow(_ x: Int, _ y: Int) -> Bool {
                guard let (r, g, b) = rgb(x, y) else { return false }
                return r > g + 0.03 && g > b + 0.15 && b < 0.92
            }
            func isRedTint(_ x: Int, _ y: Int) -> Bool {
                guard let (r, g, b) = rgb(x, y) else { return false }
                return r > g + 0.08 && r > b + 0.08 && r > 0.85
            }
            func isYellowTint(_ x: Int, _ y: Int) -> Bool {
                guard let (r, g, b) = rgb(x, y) else { return false }
                return r > 0.85 && g > b + 0.05 && r > g
            }
            let yBase = Int(EditGeometry.padTop + metrics.lineH)
            var red = false
            var yellow = false
            let xStart = Int(EditGeometry.textOrigin(gutter: gutter))
            for x in xStart..<min(w, xStart + Int(12 * metrics.cellW)) {
                for dy in -9...2 {
                    if isRed(x, yBase + dy) { red = true }
                    if isYellow(x, yBase + dy) { yellow = true }
                }
            }
            MacTest.expect(red, "error zigzag painted over the overlap")
            MacTest.expect(!yellow, "warning zigzag suppressed by error")

            let rightEdge = gutter - EditGeometry.gutterPad
            let midY = Int(EditGeometry.padTop + metrics.lineH * 0.5)
            let xRight = Int(rightEdge) + 1
            MacTest.expect(isRedTint(xRight, midY),
                           "error badge wins over warning")
            MacTest.expect(!isYellowTint(xRight, midY),
                           "warning badge not painted when error present")
        }
    }

    private static func testEolMarks() {
        let metrics = GridMetrics.make(size: 13, scale: 2)
        let w = 300, h = 120
        let pxH = CGFloat(h)
        guard let ctx = CGContext(data: nil, width: w, height: h,
                                  bitsPerComponent: 8, bytesPerRow: 0,
                                  space: CGColorSpace(name: CGColorSpace.sRGB)!,
                                  bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
        else { return }
        let row = PaintRow(screenRow: 0, line: 0, isLineStart: true,
                           endCell: 2, eolMarks: [0x2193, 0x2190],
                           data: RowDisplayData(row: 0, u16: [], clusters: []))
        RowPainter.draw(ctx: ctx, metrics: metrics, hScroll: 0, rows: [row],
                        theme: RowPainter.Theme(),
                        viewPxW: CGFloat(w), viewPxH: pxH)
        let rep = NSBitmapImageRep(cgImage: ctx.makeImage()!)
        func rgb(_ x: Int, _ y: Int) -> (CGFloat, CGFloat, CGFloat) {
            let c = rep.colorAt(x: x, y: y)!.usingColorSpace(.sRGB)!
            return (c.redComponent, c.greenComponent, c.blueComponent)
        }
        let y = Int(EditGeometry.padTop + metrics.lineH * 0.5)
        let first = Int(EditGeometry.padLeft + metrics.cellW * 2.5)
        let second = Int(EditGeometry.padLeft + metrics.cellW * 3.5)
        let (ar, ag, ab) = rgb(first, y)
        let (br, bg, bb) = rgb(second, y)
        MacTest.expect(ar < 0.95 && ag < 0.95 && ab < 0.95,
                       "LF marker painted after the line")
        MacTest.expect(br < 0.95 && bg < 0.95 && bb < 0.95,
                       "CR marker painted after the LF marker")
    }

    private static func dumpPNGIfRequested() {
        guard let path = ProcessInfo.processInfo.environment["BRED4_MAC_PNG"] else { return }
        let metrics = GridMetrics.make(size: 13, scale: 2)
        let w = 900, h = 500
        let spanCells = UInt32(Double(w) / metrics.cellW) + 2

        var rows: [PaintRow] = []
        if let src = ProcessInfo.processInfo.environment["BRED4_MAC_PNG_FILE"] {
            guard let data = try? Data(contentsOf: URL(fileURLWithPath: src)),
                  !data.isEmpty else { return }
            let buf = malloc(data.count)!
            data.copyBytes(to: buf.assumingMemoryBound(to: UInt8.self), count: data.count)
            guard let file = brd_file_from_mem(buf.assumingMemoryBound(to: UInt8.self),
                                               data.count) else { return }
            guard let pool = flo_pool_create(64, posix_vmem_ops()) else {
                brd_file_close(file); return
            }
            defer { flo_pool_destroy(pool) }
            defer { brd_file_close(file) }
            guard let doc = brd_doc_from_file(file, pool) else {
                brd_file_close(file); return
            }
            brd_cells_max_prime(doc)
            defer { brd_doc_close(doc) }
            for r in 0..<Int(doc.pointee.line_count) {
                if let d = RowSource.fetch(doc: doc, row: r, firstCell: 0,
                                           spanCells: spanCells) {
                    rows.append(PaintRow(screenRow: r, line: r,
                                         isLineStart: true, endCell: 0, data: d))
                }
            }
        } else {
            let lines = ["[int] таблица | 12345", "你好 emoji: 🚀 + 🛠 spaces", "tab:\twidths"]
            let text = lines.joined(separator: "\n") + "\n"
            let bytes = Array(text.utf8)
            let buf = malloc(bytes.count)!
            memcpy(buf, bytes, bytes.count)
            guard let file = brd_file_from_mem(buf.assumingMemoryBound(to: UInt8.self),
                                               bytes.count) else { return }
            guard let pool = flo_pool_create(64, posix_vmem_ops()) else {
                brd_file_close(file); return
            }
            defer { flo_pool_destroy(pool) }
            defer { brd_file_close(file) }
            guard let doc = brd_doc_from_file(file, pool) else { brd_file_close(file); return }
            brd_cells_max_prime(doc)
            defer { brd_doc_close(doc) }
            for r in 0..<Int(doc.pointee.line_count) {
                if let d = RowSource.fetch(doc: doc, row: r, firstCell: 0,
                                           spanCells: spanCells) {
                    rows.append(PaintRow(screenRow: r, line: r,
                                         isLineStart: true, endCell: 0, data: d))
                }
            }
        }

        guard let ctx = CGContext(data: nil, width: w, height: h,
                                  bitsPerComponent: 8, bytesPerRow: 0,
                                  space: CGColorSpace(name: CGColorSpace.sRGB)!,
                                  bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
        else { return }
        RowPainter.draw(ctx: ctx, metrics: metrics, hScroll: 0, rows: rows,
                        theme: RowPainter.Theme(),
                        viewPxW: CGFloat(w), viewPxH: CGFloat(h))
        guard let img = ctx.makeImage() else { return }
        let rep = NSBitmapImageRep(cgImage: img)
        guard let png = rep.representation(using: .png, properties: [:]) else { return }
        try? png.write(to: URL(fileURLWithPath: path))
    }
}
