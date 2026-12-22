import Bred4Core
import CoreText
import Foundation

/* Adapter from core to drawing: fetches one row's cluster-aligned display
 * data for the cell window [firstCell, firstCell + spanCells). Pool
 * pointers are never stored — everything is re-fetched per frame, per
 * the BrdDoc_line_bytes contract (the view dies from any pool call). */
struct RowDisplayData {
    struct Cluster {
        var byteOff: UInt32
        var byteLen: UInt32 = 0
        var firstCell: UInt32
        var cells: UInt16
        var u16Off: UInt32
        var u16Len: UInt16
        /* GB11 drawing split (comp_count > 1): components drawn side by
         * side inside the cluster box; sums match cells / u16Len. */
        var compCells: [UInt16] = []
        var compU16: [UInt8] = []
    }
    var row: Int
    var u16: [UniChar]
    var clusters: [Cluster]
}

/* One painted screen row: the fetched clusters plus the geometry the
 * gutter, the row clip and the EOL markers need. Without wrap one row is
 * one logical line; with wrap several rows share a line and only the
 * first carries the number. */
struct DiagMark {
    var cell0: Int
    var cell1: Int
    var severity: UInt8 = UInt8(BRD_DIAG_SEV_ERROR.rawValue)
}

struct PaintRow {
    var screenRow: Int
    var line: Int
    var isLineStart: Bool
    var endCell: UInt32          /* absolute line cell of the row's end */
    var eolMarks: [UInt32] = []
    var clipEndCell: UInt32 = .max
    /* Absolute line cell shown at the row's left edge: the wrap break
     * point for continuation rows, 0 otherwise. */
    var cellBase: UInt32 = 0
    var data: RowDisplayData
    var styles: [UInt8] = []
    var diags: [DiagMark] = []
    var diagSeverity: UInt8? = nil
    var markedCell0: Int = -1
    var markedCell1: Int = -1
}

enum RowSource {
    /* Cluster map margin in cells (matches the D2D slice margin). */
    static let sliceMargin: UInt32 = 4

    static func fetch(doc: UnsafeMutablePointer<BrdDoc>, row: Int,
                      firstCell: UInt32, spanCells: UInt32,
                      showInvis: Bool = false,
                      seedCell: UInt32? = nil,
                      seedByte: UInt32? = nil) -> RowDisplayData? {
        let tabSize = Int32(doc.pointee.tab_size)
        let deriv: UnsafeMutablePointer<BrdDeriv>?
        if let seedCell = seedCell, let seedByte = seedByte {
            deriv = brd_grid_ensure_map_seeded(doc, Int32(row), firstCell,
                                               spanCells, seedCell, seedByte)
        } else {
            deriv = brd_grid_ensure_map(doc, Int32(row), firstCell, spanCells)
        }
        guard let deriv = deriv else { return nil }
        var off: UInt32 = 0
        var len: UInt32 = 0
        brd_grid_slice(deriv, firstCell, spanCells, sliceMargin, &off, &len)
        if len == 0 { return nil }

        var sliceFirstCell: UInt32 = firstCell
        guard let clusters = deriv.pointee.clusters else { return nil }
        for i in 0..<Int(deriv.pointee.count) {
            if clusters[i].byte_off == off {
                sliceFirstCell = clusters[i].first_cell
                break
            }
        }

        let lb = brd_doc_line_bytes(doc, Int32(row))
        if off > lb.len { return nil }

        let text = lb.ptr + Int(off)
        let textLen = min(len, lb.len - off)

        let u16Cap = UInt32(textLen) * 2 + 8
        var u16 = [UniChar](repeating: 0, count: Int(u16Cap))
        let clCap = UInt32(textLen) + 8
        var cls = [BrdDisplayCluster](repeating: BrdDisplayCluster(), count: Int(clCap))

        let count = brd_glyphs_build(text, textLen, tabSize, sliceFirstCell,
                                          showInvis, &u16, u16Cap, &cls, clCap)
        if count == 0 { return nil }

        var out = RowDisplayData(row: row, u16: [], clusters: [])
        out.u16.reserveCapacity(Int(count * 2))
        for i in 0..<Int(count) {
            let c = cls[i]
            let absOff = off + c.byte_off
            let mapCell = mapEntry(deriv: deriv, byteOff: absOff)
            out.u16.append(contentsOf: u16[Int(c.u16_off)..<Int(c.u16_off + UInt32(c.u16_len))])
            var cluster = RowDisplayData.Cluster(
                byteOff: absOff,
                byteLen: mapCell?.byte_len ?? 0,
                firstCell: mapCell?.first_cell ?? sliceFirstCell,
                cells: mapCell?.cells ?? 1,
                u16Off: c.u16_off,
                u16Len: c.u16_len)
            if c.comp_count > 1 {
                /* Fixed-size C arrays import as tuples — read the bytes. */
                cluster.compCells = withUnsafeBytes(of: c.comp_cells) { raw in
                    Array(raw.bindMemory(to: UInt16.self).prefix(Int(c.comp_count)))
                }
                cluster.compU16 = withUnsafeBytes(of: c.comp_u16) { raw in
                    Array(raw.bindMemory(to: UInt8.self).prefix(Int(c.comp_count)))
                }
            }
            out.clusters.append(cluster)
        }
        return out
    }

    private static func mapEntry(deriv: UnsafeMutablePointer<BrdDeriv>,
                                 byteOff: UInt32) -> BrdCmapEntry? {
        guard let clusters = deriv.pointee.clusters else { return nil }
        let count = Int(deriv.pointee.count)
        var lo = 0, hi = count
        while lo < hi {
            let mid = (lo + hi) / 2
            if clusters[mid].byte_off < byteOff { lo = mid + 1 } else { hi = mid }
        }
        guard lo < count, clusters[lo].byte_off == byteOff else { return nil }
        return clusters[lo]
    }
}
