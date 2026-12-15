import Bred4Core
import CoreGraphics
import Foundation

/* Owns the print snapshot: one immutable clone per job, and every
 * geometry is a layout over that clone — relayouts never copy the
 * document again. Base layout stays cached; two more geometries live in
 * a small LRU. The job never touches the source document after the
 * snapshot.
 *
 * Main thread only for layout and drawing: the print sheet runs with
 * canSpawnSeparateThread false, so AppKit's draw callbacks and the
 * controller share this state. destroy() only frees the job's private core
 * objects, so the deinit fallback may run on any thread. */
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
    var margins: PrintMargins
    var footerSkipLogged = false
    var onRelayout: ((BrdPrintGeom, Double) -> Void)?
    private(set) var geometry: PrintPageGeometry?
    private(set) var pageCount: UInt64 = 0
    private var base: OpaquePointer?
    private var baseKey: LayoutKey?
    private var extras: [(key: LayoutKey, layout: OpaquePointer)] = []
    private var current: OpaquePointer?
    private var spansPage: UInt64 = 0
    private var spansPtr: UnsafeMutablePointer<BrdPrintSpanStyle>?
    private var spansCount: UInt32 = 0

    init(doc: UnsafeMutablePointer<BrdDoc>, fontName: String, fontPt: CGFloat,
         style: BrdPrintStyle, margins: PrintMargins = .zero) {
        sourceDoc = doc
        tabSize = UInt32(max(1, doc.pointee.tab_size))
        self.fontName = fontName
        self.fontPt = fontPt
        self.style = style
        self.margins = margins
    }

    deinit { destroy() }

    var layout: OpaquePointer? { current }

    @discardableResult
    func update(geometry g: PrintPageGeometry) -> Bool {
        precondition(Thread.isMainThread, "PrintJob is main-thread only")
        let geom = g.brdGeom(tabSize: tabSize)
        let key = LayoutKey(geom)
        if let cached = layout(for: key) {
            if current != cached { clearPageSpans() }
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
        clearPageSpans()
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

    /* Syntax spans of one page of the current layout. The core rebuilds
     * the array on every call, while the panel preview redraws the same
     * page repeatedly, so the job keeps the last page's spans. */
    func pageSpans(_ page: UInt64)
        -> (spans: UnsafeMutablePointer<BrdPrintSpanStyle>?, count: UInt32) {
        guard let layout = current else { return (nil, 0) }
        if spansPage == page { return (spansPtr, spansCount) }
        clearPageSpans()
        var out: UnsafeMutablePointer<BrdPrintSpanStyle>? = nil
        var count: UInt32 = 0
        if brd_print_page_spans(layout, page, &out, &count) == BRD_PRINT_SPANS_OK {
            spansPtr = out
            spansCount = count
        }
        spansPage = page
        return (spansPtr, spansCount)
    }

    private func clearPageSpans() {
        free(spansPtr)
        spansPtr = nil
        spansCount = 0
        spansPage = 0
    }

    func destroy() {
        let base = self.base
        let extras = self.extras
        let snapshot = self.snapshot
        self.base = nil
        self.baseKey = nil
        self.extras.removeAll()
        self.current = nil
        self.sourceDoc = nil
        self.snapshot = nil
        self.geometry = nil
        self.pageCount = 0
        clearPageSpans()
        if let base = base { brd_print_layout_destroy(base) }
        for extra in extras { brd_print_layout_destroy(extra.layout) }
        /* Layouts hold the snapshot: release theirs first, then ours. */
        if let snap = snapshot { brd_print_snapshot_release(snap) }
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
