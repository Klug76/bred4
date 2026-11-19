import CoreGraphics
import CoreText
import Foundation
import ImageIO

/* Regenerates the macOS app icon: a 1024 px master PNG plus a full
 * .iconset compiled by /usr/bin/iconutil. The motif follows the Win32
 * icon (res/ico1.ico): a document page with a folded corner, text lines
 * and a red bookmark carrying the "4". Usage:
 *
 *   swift tools/make_icon_mac.swift res/bred4_1024.png res/bred4.icns
 */

func color(_ hex: UInt32, _ alpha: CGFloat = 1) -> CGColor {
    CGColor(srgbRed: CGFloat((hex >> 16) & 0xFF) / 255,
            green: CGFloat((hex >> 8) & 0xFF) / 255,
            blue: CGFloat(hex & 0xFF) / 255,
            alpha: alpha)
}

func roundedRect(_ rect: CGRect, _ radius: CGFloat) -> CGPath {
    CGPath(roundedRect: rect, cornerWidth: radius, cornerHeight: radius,
           transform: nil)
}

func pagePath(rect: CGRect, fold: CGFloat, radius: CGFloat) -> CGPath {
    let path = CGMutablePath()
    let left = rect.minX, top = rect.minY
    let right = rect.maxX, bottom = rect.maxY
    path.move(to: CGPoint(x: left + radius, y: top))
    path.addLine(to: CGPoint(x: right - fold, y: top))
    path.addLine(to: CGPoint(x: right, y: top + fold))
    path.addLine(to: CGPoint(x: right, y: bottom - radius))
    path.addArc(tangent1End: CGPoint(x: right, y: bottom),
                tangent2End: CGPoint(x: right - radius, y: bottom),
                radius: radius)
    path.addLine(to: CGPoint(x: left + radius, y: bottom))
    path.addArc(tangent1End: CGPoint(x: left, y: bottom),
                tangent2End: CGPoint(x: left, y: bottom - radius),
                radius: radius)
    path.addLine(to: CGPoint(x: left, y: top + radius))
    path.addArc(tangent1End: CGPoint(x: left, y: top),
                tangent2End: CGPoint(x: left + radius, y: top),
                radius: radius)
    path.closeSubpath()
    return path
}

func fillGradient(_ ctx: CGContext, _ path: CGPath, from: CGColor, to: CGColor,
                  start: CGPoint, end: CGPoint) {
    ctx.saveGState()
    ctx.addPath(path)
    ctx.clip()
    let space = CGColorSpaceCreateDeviceRGB()
    let gradient = CGGradient(colorsSpace: space, colors: [from, to] as CFArray,
                              locations: [0, 1])!
    ctx.drawLinearGradient(gradient, start: start, end: end,
                           options: [.drawsBeforeStartLocation,
                                     .drawsAfterEndLocation])
    ctx.restoreGState()
}

func drawFour(_ ctx: CGContext, center: CGPoint, size: CGFloat) {
    var font = CTFontCreateUIFontForLanguage(.system, size, nil)
        ?? CTFontCreateWithName("Helvetica" as CFString, size, nil)
    font = CTFontCreateCopyWithSymbolicTraits(font, size, nil,
                                              .boldTrait, .boldTrait) ?? font
    let attributes: [CFString: Any] = [
        kCTFontAttributeName: font,
        kCTForegroundColorAttributeName: color(0xFFFFFF, 0.97),
    ]
    let string = CFAttributedStringCreate(nil, "4" as CFString,
                                          attributes as CFDictionary)!
    let line = CTLineCreateWithAttributedString(string)
    let bounds = CTLineGetBoundsWithOptions(line, .useGlyphPathBounds)
    ctx.saveGState()
    ctx.translateBy(x: center.x - bounds.width / 2 - bounds.origin.x,
                    y: center.y + bounds.height / 2 + bounds.origin.y)
    ctx.scaleBy(x: 1, y: -1)
    ctx.textPosition = .zero
    CTLineDraw(line, ctx)
    ctx.restoreGState()
}

func drawIcon(_ ctx: CGContext) {
    // Top-left origin for the layout below.
    ctx.translateBy(x: 0, y: 1024)
    ctx.scaleBy(x: 1, y: -1)

    let plate = roundedRect(CGRect(x: 112, y: 112, width: 800, height: 800),
                             184)
    ctx.saveGState()
    ctx.setShadow(offset: CGSize(width: 0, height: 18), blur: 40,
                  color: color(0x000000, 0.22))
    ctx.addPath(plate)
    ctx.setFillColor(color(0xF4F6F9))
    ctx.fillPath()
    ctx.restoreGState()
    fillGradient(ctx, plate, from: color(0xFDFDFE), to: color(0xE1E5EB),
                 start: CGPoint(x: 512, y: 112), end: CGPoint(x: 512, y: 912))
    ctx.addPath(plate)
    ctx.setStrokeColor(color(0x000000, 0.07))
    ctx.setLineWidth(2)
    ctx.strokePath()

    let pageRect = CGRect(x: 300, y: 176, width: 456, height: 660)
    let fold: CGFloat = 112
    let page = pagePath(rect: pageRect, fold: fold, radius: 26)
    ctx.saveGState()
    ctx.setShadow(offset: CGSize(width: 0, height: 16), blur: 30,
                  color: color(0x1A2230, 0.22))
    ctx.addPath(page)
    ctx.setFillColor(color(0xFFFFFF))
    ctx.fillPath()
    ctx.restoreGState()
    ctx.addPath(page)
    ctx.setStrokeColor(color(0x1A2230, 0.10))
    ctx.setLineWidth(2)
    ctx.strokePath()

    let flap = CGMutablePath()
    flap.move(to: CGPoint(x: pageRect.maxX - fold, y: pageRect.minY))
    flap.addLine(to: CGPoint(x: pageRect.maxX - fold,
                             y: pageRect.minY + fold))
    flap.addLine(to: CGPoint(x: pageRect.maxX, y: pageRect.minY + fold))
    flap.closeSubpath()
    ctx.addPath(flap)
    ctx.setFillColor(color(0xEDF0F4))
    ctx.fillPath()
    ctx.addPath(flap)
    ctx.setStrokeColor(color(0x1A2230, 0.10))
    ctx.strokePath()

    let lineColor = color(0xB7BEC7)
    let widths: [CGFloat] = [240, 344, 316, 344, 288, 336, 250, 320, 210]
    var y: CGFloat = 252
    for width in widths {
        ctx.addPath(roundedRect(CGRect(x: 356, y: y, width: width, height: 24),
                                 12))
        ctx.setFillColor(lineColor)
        ctx.fillPath()
        y += 56
    }

    let tabRect = CGRect(x: 196, y: 424, width: 152, height: 288)
    let tab = roundedRect(tabRect, 26)
    ctx.saveGState()
    ctx.setShadow(offset: CGSize(width: 0, height: 10), blur: 24,
                  color: color(0x5A0C08, 0.30))
    ctx.addPath(tab)
    ctx.setFillColor(color(0xD8352C))
    ctx.fillPath()
    ctx.restoreGState()
    fillGradient(ctx, tab, from: color(0xF3564D), to: color(0xC01F18),
                 start: CGPoint(x: tabRect.midX, y: tabRect.minY),
                 end: CGPoint(x: tabRect.midX, y: tabRect.maxY))
    ctx.addPath(tab)
    ctx.setStrokeColor(color(0x8E120D, 0.55))
    ctx.setLineWidth(2)
    ctx.strokePath()
    ctx.addPath(roundedRect(CGRect(x: tabRect.minX + 8, y: tabRect.minY + 8,
                                   width: tabRect.width - 16, height: 62),
                             20))
    ctx.setFillColor(color(0xFFFFFF, 0.14))
    ctx.fillPath()
    drawFour(ctx, center: CGPoint(x: tabRect.midX, y: tabRect.midY + 6),
             size: 156)
}

func makeMaster() -> CGImage {
    let space = CGColorSpaceCreateDeviceRGB()
    let ctx = CGContext(data: nil, width: 1024, height: 1024,
                        bitsPerComponent: 8, bytesPerRow: 0, space: space,
                        bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
    ctx.setAllowsAntialiasing(true)
    ctx.interpolationQuality = .high
    drawIcon(ctx)
    return ctx.makeImage()!
}

func scaled(_ image: CGImage, _ size: Int) -> CGImage {
    let space = CGColorSpaceCreateDeviceRGB()
    let ctx = CGContext(data: nil, width: size, height: size,
                        bitsPerComponent: 8, bytesPerRow: 0, space: space,
                        bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
    ctx.interpolationQuality = .high
    ctx.draw(image, in: CGRect(x: 0, y: 0, width: size, height: size))
    return ctx.makeImage()!
}

func writePNG(_ image: CGImage, to url: URL) {
    guard let destination = CGImageDestinationCreateWithURL(
        url as CFURL, "public.png" as CFString, 1, nil) else {
        fatalError("cannot write \(url.path)")
    }
    CGImageDestinationAddImage(destination, image, nil)
    guard CGImageDestinationFinalize(destination) else {
        fatalError("cannot finalize \(url.path)")
    }
}

let arguments = CommandLine.arguments
guard arguments.count == 3 else {
    FileHandle.standardError.write(
        "usage: swift tools/make_icon_mac.swift <master.png> <out.icns>\n"
            .data(using: .utf8)!)
    exit(2)
}
let masterURL = URL(fileURLWithPath: arguments[1])
let icnsURL = URL(fileURLWithPath: arguments[2])

let master = makeMaster()
writePNG(master, to: masterURL)

let iconset = FileManager.default.temporaryDirectory
    .appendingPathComponent("bred4-\(UUID().uuidString).iconset")
try FileManager.default.createDirectory(at: iconset,
                                        withIntermediateDirectories: true)
let entries: [(String, Int)] = [
    ("icon_16x16.png", 16), ("icon_16x16@2x.png", 32),
    ("icon_32x32.png", 32), ("icon_32x32@2x.png", 64),
    ("icon_128x128.png", 128), ("icon_128x128@2x.png", 256),
    ("icon_256x256.png", 256), ("icon_256x256@2x.png", 512),
    ("icon_512x512.png", 512), ("icon_512x512@2x.png", 1024),
]
for (name, size) in entries {
    writePNG(scaled(master, size), to: iconset.appendingPathComponent(name))
}

let iconutil = Process()
iconutil.executableURL = URL(fileURLWithPath: "/usr/bin/iconutil")
iconutil.arguments = ["-c", "icns", iconset.path, "-o", icnsURL.path]
try iconutil.run()
iconutil.waitUntilExit()
try? FileManager.default.removeItem(at: iconset)
guard iconutil.terminationStatus == 0 else {
    fatalError("iconutil failed with status \(iconutil.terminationStatus)")
}
print("wrote \(masterURL.path) and \(icnsURL.path)")
