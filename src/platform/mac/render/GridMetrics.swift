import CoreText
import CoreGraphics
import Foundation

/* Font-independent grid metrics in physical pixels: the grid, not the
 * font, is the layout truth (ARCHITECTURE §5). One instance per
 * (font, size, backing scale); rebuilds on zoom — never transforms. */
struct GridMetrics {
    let font: CTFont
    let scale: CGFloat     // backing scale factor the metrics are measured at
    let cellW: CGFloat     // snapped to 1/3 physical px (keeps 3 glyph phases)
    let digitW: CGFloat    // advance of '0' (gutter numbers, monospace)
    let lineH: CGFloat     // whole physical px, rows land on integer y
    let ascent: CGFloat
    let descent: CGFloat

    /* Layout padding in physical pixels, the D2D renderer's PAD_LEFT_PX /
     * PAD_TOP_PX: the first row's ascenders keep a margin from the edge. */
    static let padLeftPx: CGFloat = 4
    static let padTopPx: CGFloat = 3

    static func make(fontName: String = "Menlo", size: CGFloat,
                     scale: CGFloat) -> GridMetrics {
        let pxSize = size * scale
        let font = CTFontCreateWithName(fontName as CFString, pxSize, nil)

        let cellW = snappedCellWidth(font: font)
        let digitW = advanceWidth(font: font, of: "0")
        let ascent = CGFloat(CTFontGetAscent(font)).rounded(.up)
        let descent = CGFloat(CTFontGetDescent(font)).rounded(.up)
        return GridMetrics(font: font, scale: scale,
                           cellW: cellW, digitW: digitW, lineH: ascent + descent,
                           ascent: ascent, descent: descent)
    }

    private static func advanceWidth(font: CTFont, of character: Character) -> CGFloat {
        guard let scalar = character.unicodeScalars.first else { return 0 }
        var chars = [UniChar(UInt16(scalar.value))]
        var glyphs = [CGGlyph](repeating: 0, count: 1)
        guard CTFontGetGlyphsForCharacters(font, &chars, &glyphs, 1) else { return 0 }
        var advance = [CGSize](repeating: .zero, count: 1)
        _ = CTFontGetAdvancesForGlyphs(font, .horizontal, &glyphs, &advance, 1)
        return advance[0].width
    }

    private static func snappedCellWidth(font: CTFont) -> CGFloat {
        var glyphs = [CGGlyph](repeating: 0, count: 12)
        let chars = [UniChar](repeating: UniChar(UInt16(UnicodeScalar("M").value)), count: 12)
        chars.withUnsafeBufferPointer { cp in
            glyphs.withUnsafeMutableBufferPointer { gp in
                _ = CTFontGetGlyphsForCharacters(font, cp.baseAddress!, gp.baseAddress!, 12)
            }
        }
        var advances = [CGSize](repeating: .zero, count: 12)
        let total = CTFontGetAdvancesForGlyphs(font, .horizontal, &glyphs, &advances, 12)
        let natural = CGFloat(total) / 12
        return (natural * 3).rounded() / 3
    }
}
