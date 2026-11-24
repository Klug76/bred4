import Bred4Core
import Foundation

/* Per-pane cache of display rows and their syntax styles. The key follows
 * the Win32 RowKey: a row is rebuilt when the document version, the slice,
 * the font/invisibles/tab or the tier-A span generation changes. Lex spans
 * come from brd_lex_line_view, so painting never runs the VM. */
struct RowVisual {
    var data: RowDisplayData
    var styles: [UInt8]
}

final class RowCache {
    private struct Key: Hashable {
        var docId: UInt32
        var row: Int
        var firstCell: UInt32
        var spanCells: UInt32
        var invis: Bool
        var fontVersion: Int
        var tabSize: Int32
        var lexId: UInt32
        var spanGen: UInt32
    }

    private struct Identity: Equatable {
        var docId: UInt32
        var version: UInt32
        var lexId: UInt32
        var invis: Bool
        var fontVersion: Int
        var tabSize: Int32
    }

    private struct Entry {
        var visual: RowVisual
        var used: UInt64
    }

    private var entries: [Key: Entry] = [:]
    private var identity: Identity?
    private var stamp: UInt64 = 0
    var limit = 512

    func clear() {
        entries.removeAll(keepingCapacity: true)
    }

    func row(doc: UnsafeMutablePointer<BrdDoc>, row: Int,
             firstCell: UInt32, spanCells: UInt32,
             showInvis: Bool, fontVersion: Int,
             seedCell: UInt32? = nil, seedByte: UInt32? = nil) -> RowVisual? {
        let ident = Identity(docId: doc.pointee.doc_id,
                             version: doc.pointee.content_version,
                             lexId: brd_lex_state_id(doc),
                             invis: showInvis,
                             fontVersion: fontVersion,
                             tabSize: doc.pointee.tab_size)
        if identity != ident {
            identity = ident
            clear()
        }
        let key = Key(docId: ident.docId, row: row, firstCell: firstCell,
                      spanCells: spanCells, invis: showInvis,
                      fontVersion: fontVersion, tabSize: ident.tabSize,
                      lexId: ident.lexId,
                      spanGen: brd_lex_row_span_gen(doc, Int32(row)))
        stamp += 1
        if var hit = entries[key] {
            hit.used = stamp
            entries[key] = hit
            return hit.visual
        }
        guard let visual = Self.build(doc: doc, row: row,
                                      firstCell: firstCell,
                                      spanCells: spanCells,
                                      showInvis: showInvis,
                                      seedCell: seedCell,
                                      seedByte: seedByte) else {
            return nil
        }
        if entries.count >= limit,
           let oldest = entries.min(by: { $0.value.used < $1.value.used })?.key {
            entries.removeValue(forKey: oldest)
        }
        entries[key] = Entry(visual: visual, used: stamp)
        return visual
    }

    private static func build(doc: UnsafeMutablePointer<BrdDoc>, row: Int,
                              firstCell: UInt32, spanCells: UInt32,
                              showInvis: Bool, seedCell: UInt32?,
                              seedByte: UInt32?) -> RowVisual? {
        guard let data = RowSource.fetch(doc: doc, row: row,
                                         firstCell: firstCell,
                                         spanCells: spanCells,
                                         showInvis: showInvis,
                                         seedCell: seedCell,
                                         seedByte: seedByte) else {
            return nil
        }
        return RowVisual(data: data,
                         styles: styles(doc: doc, row: row, data: data))
    }

    private static let lexLineMax: UInt32 = 32768

    /* Lex spans are line-absolute byte ranges; a cluster belongs to a span
     * when its first byte is inside it, the same rule as the D2D renderer. */
    private static func styles(doc: UnsafeMutablePointer<BrdDoc>, row: Int,
                               data: RowDisplayData) -> [UInt8] {
        let count = data.clusters.count
        var styles = [UInt8](repeating: 0, count: count)
        guard count > 0 else { return styles }

        let lineLen = brd_doc_line_len(doc, Int32(row))
        let start: UInt32
        let end: UInt32
        if lineLen <= lexLineMax {
            start = 0
            end = lineLen
        } else {
            start = data.clusters[0].byteOff
            let last = data.clusters[count - 1]
            end = last.byteOff + max(1, last.byteLen)
        }

        var spans: UnsafePointer<BrdLexSpan>?
        let n = brd_lex_line_view(doc, Int32(row), start, end, &spans, nil)
        guard n > 0, let spans = spans else { return styles }
        for s in 0..<Int(n) {
            let span = spans[s]
            let style = UInt8(min(Int(span.kind), 15) + 1)
            var lo = 0
            var hi = count
            while lo < hi {
                let mid = (lo + hi) / 2
                if data.clusters[mid].byteOff < span.start {
                    lo = mid + 1
                } else {
                    hi = mid
                }
            }
            var i = lo
            while i < count && data.clusters[i].byteOff < span.end {
                styles[i] = style
                i += 1
            }
        }
        return styles
    }
}
