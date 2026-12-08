import Bred4Core
import CoreGraphics
import Foundation

/* Owns the print snapshot: one immutable clone per job, and every
 * geometry is a layout over that clone — relayouts never copy the
 * document again. Base layout stays cached; two more geometries live in
 * a small LRU. The job never touches the source document after the
 * snapshot.
 *
 * Main thread only: the print sheet runs with canSpawnSeparateThread
 * false, so AppKit's draw callbacks and the controller share this state. */
final class PrintJob {
    /* Pagination depends only on the measured geometry: two paper sizes
     * that fit the same columns/rows share one layout. */
    struct LayoutKey: Hashable {
        let columns: UInt32
        let rowsPerPage: UInt32
        let tabSize: UInt32

        init(_ geom: BrdPrintGeom) {
            columns = geom.columns
            rowsPerPage = geom.rows_per_page
            tabSize = geom.tab_size
        }
    }

    private var sourceDoc: UnsafeMutablePointer<BrdDoc>?
    private var snapshot: OpaquePointer?
    private(set) var snapshotVersion: UInt32 = 0
    let tabSize: UInt32
    let fontName: String
    let fontPt: CGFloat
    var style: BrdPrintStyle
    var onRelayout: ((BrdPrintGeom, Double) -> Void)?
    private(set) var geometry: PrintPageGeometry?
    private(set) var pageCount: UInt64 = 0
    private var base: OpaquePointer?
    private var baseKey: LayoutKey?
    private var extras: [(key: LayoutKey, layout: OpaquePointer)] = []
    private var current: OpaquePointer?

    init(doc: UnsafeMutablePointer<BrdDoc>, fontName: String, fontPt: CGFloat,
         style: BrdPrintStyle) {
        sourceDoc = doc
        tabSize = UInt32(max(1, doc.pointee.tab_size))
        self.fontName = fontName
        self.fontPt = fontPt
        self.style = style
    }

    deinit { destroy() }

    var layout: OpaquePointer? { current }

    @discardableResult
    func update(geometry g: PrintPageGeometry) -> Bool {
        precondition(Thread.isMainThread, "PrintJob is main-thread only")
        let geom = g.brdGeom(tabSize: tabSize)
        let key = LayoutKey(geom)
        if let cached = layout(for: key) {
            current = cached
            geometry = g
            pageCount = brd_print_page_count(cached)
            return true
        }

        guard let snap = snapshot ?? makeSnapshot() else { return false }

        var measured = geom
        let started = CFAbsoluteTimeGetCurrent()
        guard let fresh = brd_print_layout_measure(snap, &measured, nil) else {
            return false
        }
        let ms = (CFAbsoluteTimeGetCurrent() - started) * 1000
        if base == nil {
            base = fresh
            baseKey = key
            snapshotVersion = brd_print_content_version(fresh)
        } else {
            if extras.count == 2 {
                brd_print_layout_destroy(extras.removeFirst().layout)
            }
            extras.append((key, fresh))
        }
        current = fresh
        geometry = g
        pageCount = brd_print_page_count(fresh)
        onRelayout?(geom, ms)
        return true
    }

    /* Called once: the first layout takes the job's only clone. The
     * returned reference is owned by the job. */
    private func makeSnapshot() -> OpaquePointer? {
        guard let doc = sourceDoc,
              let snap = brd_print_layout_create_snapshot(doc, mac_vmem_ops())
        else { return nil }
        snapshot = snap
        sourceDoc = nil
        return snap
    }

    func destroy() {
        precondition(Thread.isMainThread, "PrintJob is main-thread only")
        if let base = base { brd_print_layout_destroy(base) }
        for extra in extras { brd_print_layout_destroy(extra.layout) }
        base = nil
        baseKey = nil
        extras.removeAll()
        current = nil
        sourceDoc = nil
        /* Layouts hold the snapshot: release theirs first, then ours. */
        if let snap = snapshot { brd_print_snapshot_release(snap) }
        snapshot = nil
        geometry = nil
        pageCount = 0
    }

    private func layout(for key: LayoutKey) -> OpaquePointer? {
        if key == baseKey { return base }
        guard let index = extras.firstIndex(where: { $0.key == key }) else {
            return nil
        }
        /* LRU, not FIFO: a hit refreshes the entry so a cold geometry is
         * the one evicted next. */
        let hit = extras.remove(at: index)
        extras.append(hit)
        return hit.layout
    }
}
