import Bred4Core
import CoreText
import CoreGraphics
import Foundation

/* Shared CoreText cluster drawing for the screen and print painters.
 * Cluster origins come from the core cluster map (grid truth); a GB11
 * chain draws per component inside the cluster box. Every unit uses its
 * natural CoreText glyph positions and ink bounds: ink centers/clamps in
 * its cell box and scales/clips to it when wider (plus the 1/3-px cell
 * snap tolerance). The context is y-up; the caller supplies the row base
 * (`cellBase`) and horizontal offset. */
enum CoreTextGrid {
    /* cellW snaps to 1/3 px, so an ordinary advance can exceed the
     * snapped box by up to 1/6 px per cell; that residue is not rescaled. */
    private static let fitTol: CGFloat = 0.5
    /* Shaped cluster: glyphs, advances, natural positions, ink bounds and
     * fallback runs depend only on the font and the UTF-16 text. */
    struct UnitShape {
        let glyphs: [CGGlyph]
        let advances: [CGSize]
        let runs: [(font: CTFont, start: Int, count: Int)]
        let offsets: [CGPoint]
        let advance: CGFloat
        let inkMinX: CGFloat
        let inkMaxX: CGFloat

        init(glyphs: [CGGlyph], advances: [CGSize],
             runs: [(font: CTFont, start: Int, count: Int)],
             offsets: [CGPoint]? = nil, advance: CGFloat? = nil,
             inkMinX: CGFloat? = nil, inkMaxX: CGFloat? = nil) {
            self.glyphs = glyphs
            self.advances = advances
            self.runs = runs
            let total = advance ?? advances.reduce(0) { $0 + $1.width }
            if let offsets = offsets, offsets.count == glyphs.count {
                self.offsets = offsets
            } else {
                var x: CGFloat = 0
                var natural: [CGPoint] = []
                natural.reserveCapacity(advances.count)
                for a in advances {
                    natural.append(CGPoint(x: x, y: 0))
                    x += a.width
                }
                self.offsets = natural
            }
            self.advance = total
            self.inkMinX = inkMinX ?? 0
            self.inkMaxX = inkMaxX ?? max(0, total)
        }
    }

    struct ShapeKey: Hashable {
        let font: ObjectIdentifier
        let u16: [UniChar]
    }

    /* Page-local memo of UnitShape. The cache is closed once full so a
     * page of unique clusters degrades to the uncached path. */
    final class UnitShapeCache {
        private var shapes: [ShapeKey: UnitShape] = [:]
        private let capacity: Int
        private var closed = false

        init(capacity: Int = 8192) {
            self.capacity = capacity
        }

        var count: Int { shapes.count }

        func shape(for u16: [UniChar], font: CTFont,
                   make: () -> UnitShape?) -> UnitShape? {
            if closed { return make() }
            let key = ShapeKey(font: ObjectIdentifier(font), u16: u16)
            if let shape = shapes[key] { return shape }
            guard shapes.count < capacity else {
                closed = true
                return make()
            }
            guard let shape = make() else { return nil }
            /* Fallback runs carry per-line CTFont objects; retaining
             * thousands of them costs more than re-shaping the cluster. */
            if shape.runs.count == 1, CFEqual(shape.runs[0].font, font) {
                shapes[key] = shape
            }
            return shape
        }
    }

    final class GlyphBatch {
        private var glyphs: [CGGlyph] = []
        private var positions: [CGPoint] = []
        private var scratch: [CGPoint] = []
        private var currentFont: CTFont?
        private(set) var drawCalls = 0
        private(set) var glyphCount = 0

        func append(shape: UnitShape, x: CGFloat, baselineY: CGFloat,
                    ctx: CGContext) {
            let total = shape.glyphs.count
            guard total > 0, !shape.runs.isEmpty else { return }
            if total == 1 {
                use(font: shape.runs[0].font, ctx: ctx)
                glyphs.append(shape.glyphs[0])
                let off = shape.offsets[0]
                positions.append(CGPoint(x: x + off.x, y: baselineY + off.y))
                return
            }
            if scratch.count < total {
                scratch = [CGPoint](repeating: .zero, count: total)
            }
            scratch.withUnsafeMutableBufferPointer { buf in
                for i in 0..<total {
                    let off = shape.offsets[i]
                    buf[i] = CGPoint(x: x + off.x, y: baselineY + off.y)
                }
            }
            for run in shape.runs {
                use(font: run.font, ctx: ctx)
                let start = run.start
                let end = start + run.count
                glyphs.append(contentsOf: shape.glyphs[start..<end])
                positions.append(contentsOf: scratch[start..<end])
            }
        }

        func flush(ctx: CGContext) {
            guard !glyphs.isEmpty else { return }
            assert(glyphs.count == positions.count)
            guard let font = currentFont else {
                assertionFailure("GlyphBatch flush without a font")
                glyphs.removeAll(keepingCapacity: true)
                positions.removeAll(keepingCapacity: true)
                return
            }
            ctx.textMatrix = .identity
            ctx.textPosition = .zero
            glyphs.withUnsafeBufferPointer { gp in
                positions.withUnsafeBufferPointer { pp in
                    CTFontDrawGlyphs(font, gp.baseAddress!, pp.baseAddress!,
                                     glyphs.count, ctx)
                }
            }
            drawCalls += 1
            glyphCount += glyphs.count
            glyphs.removeAll(keepingCapacity: true)
            positions.removeAll(keepingCapacity: true)
        }

        private func use(font: CTFont, ctx: CGContext) {
            if let current = currentFont {
                if ObjectIdentifier(current) == ObjectIdentifier(font)
                    || CFEqual(current, font) {
                    return
                }
                flush(ctx: ctx)
            }
            currentFont = font
        }
    }

    static func drawClusters(ctx: CGContext, metrics: GridMetrics,
                             u16: [UniChar],
                             clusters: [RowDisplayData.Cluster],
                             styles: [UInt8],
                             originX: CGFloat, baselineY: CGFloat,
                             cellBase: UInt32,
                             compCellOffset: UInt32 = 0,
                             hScroll: UInt32,
                             clipEndCell: UInt32,
                             cache: UnitShapeCache? = nil,
                             batch: GlyphBatch? = nil,
                             colorForStyle: (Int) -> CGColor) {
        var lastStyle = -1
        for (index, c) in clusters.enumerated() {
            if c.firstCell >= clipEndCell { break }
            let style = index < styles.count ? Int(styles[index]) : 0
            if style != lastStyle {
                batch?.flush(ctx: ctx)
                ctx.setFillColor(colorForStyle(style))
                lastStyle = style
            }
            let clusterX = originX
                + (CGFloat(c.firstCell) - CGFloat(cellBase)
                   - CGFloat(hScroll)) * metrics.cellW
            if c.compCells.count > 1 {
                var u16Base = Int(c.u16Off)
                var cell = Int(compCellOffset)
                for k in 0..<c.compCells.count {
                    let len = Int(c.compU16[k])
                    let cells = max(Int(c.compCells[k]), 1)
                    if len > 0 {
                        drawUnit(ctx: ctx, metrics: metrics,
                                 u16: Array(u16[u16Base..<u16Base + len]),
                                 x: clusterX + CGFloat(cell) * metrics.cellW,
                                 boxW: CGFloat(cells) * metrics.cellW,
                                 baselineY: baselineY, cache: cache,
                                 batch: batch)
                        u16Base += len
                    }
                    cell += cells
                }
            } else {
                drawUnit(ctx: ctx, metrics: metrics,
                         u16: Array(u16[Int(c.u16Off)..<Int(c.u16Off) + Int(c.u16Len)]),
                         x: clusterX,
                         boxW: CGFloat(c.cells) * metrics.cellW,
                         baselineY: baselineY, cache: cache, batch: batch)
            }
        }
    }

    static func slotFit(advance: CGFloat,
                        boxW: CGFloat) -> (xOffset: CGFloat, scale: CGFloat) {
        slotFit(advance: advance, inkMin: 0, inkMax: advance, boxW: boxW)
    }

    /* One cluster (or GB11 component) fits its cell box by advance and
     * ink: advance centering first, then a minimal shift or ink-based
     * scale/clip when the glyph contours leave the slot. */
    static func slotFit(advance: CGFloat, inkMin: CGFloat, inkMax: CGFloat,
                        boxW: CGFloat) -> (xOffset: CGFloat, scale: CGFloat) {
        guard boxW > 0 else { return (0, 1) }
        let hasInk = inkMax > inkMin
        let minX = hasInk ? inkMin : 0
        let maxX = hasInk ? inkMax : max(0, advance)
        let inkW = maxX - minX
        if advance > 0 && advance <= boxW {
            let dx = (boxW - advance) / 2
            if inkW <= 0 || (minX + dx >= 0 && maxX + dx <= boxW) {
                return (dx, 1)
            }
            if inkW <= boxW {
                return (clampShift(dx, minX: minX, maxX: maxX, boxW: boxW), 1)
            }
            let scale = boxW / inkW
            return (-minX * scale, scale)
        }
        if advance > 0 && advance <= boxW + fitTol {
            if inkW <= 0 || (minX >= -fitTol && maxX <= boxW + fitTol) {
                return (0, 1)
            }
            if inkW <= boxW {
                return (clampShift(0, minX: minX, maxX: maxX, boxW: boxW), 1)
            }
            let scale = boxW / inkW
            return (-minX * scale, scale)
        }
        if advance <= 0 {
            if inkW <= 0 { return (0, 1) }
            if inkW <= boxW {
                return ((boxW - inkW) / 2 - minX, 1)
            }
            let scale = boxW / inkW
            return (-minX * scale, scale)
        }
        let span = max(advance, inkW)
        let scale = boxW / span
        return (inkW > advance ? -minX * scale : 0, scale)
    }

    private static func clampShift(_ dx: CGFloat, minX: CGFloat,
                                   maxX: CGFloat, boxW: CGFloat) -> CGFloat {
        max(-minX, min(dx, boxW - maxX))
    }

    static func drawUnit(ctx: CGContext, metrics: GridMetrics,
                         u16: [UniChar], x: CGFloat, boxW: CGFloat,
                         baselineY: CGFloat,
                         cache: UnitShapeCache? = nil,
                         batch: GlyphBatch? = nil) {
        guard !u16.isEmpty else { return }
        let shape: UnitShape?
        if let cache = cache {
            shape = cache.shape(for: u16, font: metrics.font) {
                makeShape(u16, font: metrics.font)
            }
        } else {
            shape = makeShape(u16, font: metrics.font)
        }
        guard let shape = shape else { return }
        let fit = slotFit(advance: shape.advance,
                          inkMin: shape.inkMinX, inkMax: shape.inkMaxX,
                          boxW: boxW)
        if fit.scale < 1 {
            batch?.flush(ctx: ctx)
            ctx.saveGState()
            ctx.clip(to: CGRect(x: x, y: baselineY - metrics.descent,
                                width: boxW, height: metrics.lineH))
            ctx.translateBy(x: x + fit.xOffset, y: baselineY)
            ctx.scaleBy(x: fit.scale, y: fit.scale)
            ctx.translateBy(x: -x, y: -baselineY)
            drawShape(ctx: ctx, shape: shape, x: x, baselineY: baselineY)
            ctx.restoreGState()
            return
        }
        let drawX = x + fit.xOffset
        if let batch = batch {
            batch.append(shape: shape, x: drawX, baselineY: baselineY,
                         ctx: ctx)
        } else {
            drawShape(ctx: ctx, shape: shape, x: drawX, baselineY: baselineY)
        }
    }

    static func makeShape(_ u16: [UniChar], font: CTFont) -> UnitShape? {
        guard !u16.isEmpty else { return nil }
        let cfStr = u16.withUnsafeBufferPointer { bp -> CFString in
            CFStringCreateWithCharacters(nil, bp.baseAddress, u16.count)
        }
        let attrs = [kCTFontAttributeName: font] as CFDictionary
        guard let attrStr = CFAttributedStringCreate(nil, cfStr, attrs) else {
            return nil
        }
        let line = CTLineCreateWithAttributedString(attrStr)

        var glyphs: [CGGlyph] = []
        var advances: [CGSize] = []
        var offsets: [CGPoint] = []
        var runs: [(font: CTFont, start: Int, count: Int)] = []
        for run in CTLineGetGlyphRuns(line) as! [CTRun] {
            let n = CTRunGetGlyphCount(run)
            guard n > 0 else { continue }
            let range = CFRange(location: 0, length: n)
            var g = [CGGlyph](repeating: 0, count: n)
            var a = [CGSize](repeating: .zero, count: n)
            var p = [CGPoint](repeating: .zero, count: n)
            CTRunGetGlyphs(run, range, &g)
            CTRunGetAdvances(run, range, &a)
            CTRunGetPositions(run, range, &p)
            let attrs = CTRunGetAttributes(run) as NSDictionary
            let font = attrs[kCTFontAttributeName] as! CTFont
            runs.append((font, glyphs.count, n))
            glyphs.append(contentsOf: g)
            advances.append(contentsOf: a)
            offsets.append(contentsOf: p)
        }
        guard !glyphs.isEmpty else { return nil }
        let advance = CGFloat(CTLineGetTypographicBounds(line, nil, nil, nil))
        let ink = CTLineGetBoundsWithOptions(line, .useGlyphPathBounds)
        var inkMin: CGFloat = 0
        var inkMax: CGFloat = advance
        if !ink.isNull && ink.width > 0 {
            inkMin = ink.minX
            inkMax = ink.maxX
        }
        return UnitShape(glyphs: glyphs, advances: advances, runs: runs,
                         offsets: offsets, advance: advance,
                         inkMinX: inkMin, inkMaxX: inkMax)
    }

    private static func drawShape(ctx: CGContext, shape: UnitShape,
                                  x: CGFloat, baselineY: CGFloat) {
        let positions = shape.offsets.map {
            CGPoint(x: x + $0.x, y: baselineY + $0.y)
        }
        for run in shape.runs {
            let slice = run.start..<(run.start + run.count)
            ctx.textMatrix = .identity
            ctx.textPosition = .zero
            shape.glyphs[slice].withUnsafeBufferPointer { gp in
                positions[slice].withUnsafeBufferPointer { pp in
                    CTFontDrawGlyphs(run.font, gp.baseAddress!, pp.baseAddress!,
                                     run.count, ctx)
                }
            }
        }
    }
}
