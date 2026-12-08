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
    struct LayoutKey: Hashable {
        let width: Int
        let height: Int
    }

    private var sourceDoc: UnsafeMutablePointer<BrdDoc>?
    private var snapshot: OpaquePointer?
    let snapshotVersion: UInt32
    let tabSize: UInt32
    let fontName: String
    let fontPt: CGFloat
    var style: BrdPrintStyle
    var onRelayout: ((LayoutKey, Double) -> Void)?
    private(set) var geometry: PrintPageGeometry?
    private(set) var pageCount: UInt64 = 0
    private var base: OpaquePointer?
    private var baseKey: LayoutKey?
    private var extras: [(key: LayoutKey, layout: OpaquePointer)] = []
    private var current: OpaquePointer?

    init(doc: UnsafeMutablePointer<BrdDoc>, fontName: String, fontPt: CGFloat,
         style: BrdPrintStyle) {
        sourceDoc = doc
        snapshotVersion = doc.pointee.content_version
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
        let key = LayoutKey(width: Int(g.imgW.rounded()),
                            height: Int(g.imgH.rounded()))
        if let cached = layout(for: key) {
            current = cached
            geometry = g
            pageCount = brd_print_page_count(cached)
            return true
        }

        guard let snap = snapshot ?? makeSnapshot() else { return false }

        var geom = g.brdGeom(tabSize: tabSize)
        let started = CFAbsoluteTimeGetCurrent()
        guard let fresh = brd_print_layout_measure(snap, &geom, nil) else {
            return false
        }
        let ms = (CFAbsoluteTimeGetCurrent() - started) * 1000
        if base == nil {
            base = fresh
            baseKey = key
        } else {
            if extras.count == 2 {
                brd_print_layout_destroy(extras.removeFirst().layout)
            }
            extras.append((key, fresh))
        }
        current = fresh
        geometry = g
        pageCount = brd_print_page_count(fresh)
        onRelayout?(key, ms)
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
        pageCount = 0
    }

    private func layout(for key: LayoutKey) -> OpaquePointer? {
        if key == baseKey { return base }
        return extras.first(where: { $0.key == key })?.layout
    }
}
