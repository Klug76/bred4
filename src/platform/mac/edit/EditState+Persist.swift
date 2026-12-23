import Bred4Core
import Foundation

extension EditState {
    private var affinity: BrdWrapAffinity {
        view.caret_affinity == 1 ? BRD_WRAP_AFFINITY_END
                                 : BRD_WRAP_AFFINITY_START
    }

    /* MARK: - Wrap layout */

    /* Toggle soft wrap: the core owns the layout, the top-line pin and
     * the caret remap. The caller runs finishCaret with the reveal width
     * afterwards; the core's own clamp uses the layout width. */
    func setWrap(_ on: Bool) {
        var vp = wrapViewport(rows: max(1, viewportRows),
                              cells: max(1, viewportCells))
        _ = brd_edit_set_wrap(core, on, &vp)
    }

    /* Reconcile the core layout with the pane width and document shape.
     * The width is the pane's floor so a wrapped row always has room for
     * a cluster; reveal and scan paths use coreViewport (floor + 1). */
    func syncWrap(widthCells: Int, visibleRows: Int) {
        viewportCells = max(0, widthCells)
        viewportRows = max(0, visibleRows)
        guard wrapEnabled else { return }
        var vp = wrapViewport(rows: max(1, visibleRows),
                              cells: max(1, widthCells))
        _ = brd_edit_wrap_sync(core, &vp)
        measureViewport()
    }

    /* The core measures lazily on paint; the platform's scroll extents
     * and the tests read totalRows before the next frame, so the visible
     * rows are measured here (win paint does the same). */
    private func measureViewport() {
        guard wrapEnabled, let wrap = wrapLayout, viewportRows > 0 else { return }
        for k in 0..<viewportRows {
            var wr = BrdWrapRow()
            if !brd_wrap_visual_to_row(wrap, doc,
                                       Int64(view.v_scroll) + Int64(k), &wr) {
                break
            }
        }
    }

    /* One bounded background pass: the core runs one wrap step and one
     * max-cells step with its anchor and clamps inside. The platform
     * keeps the wall-clock budget. */
    @discardableResult
    func wrapScanStep(budget: TimeInterval = 0.002) -> Bool {
        let start = ProcessInfo.processInfo.systemUptime
        var any = false
        var vp = coreViewportNow()
        while true {
            guard brd_edit_scan_step(core, &vp) else { break }
            any = true
            if ProcessInfo.processInfo.systemUptime - start >= budget { break }
        }
        return any
    }

    private var wrapCaretCell: UInt32 {
        if view.caret_cell >= 0 { return UInt32(max(0, view.caret_cell)) }
        return UInt32(max(0, cellOf(row: view.caret_row, col: view.caret_col)))
    }

    func visualRow(ofRow row: Int32, col: UInt32) -> Int? {
        guard wrapEnabled, let wrap = wrapLayout else { return nil }
        let vr = brd_wrap_cell_to_visual(wrap, doc, row, col,
                                         BRD_WRAP_AFFINITY_START)
        return vr > UInt64(Int.max) ? Int.max : Int(vr)
    }

    func caretVisualRow() -> Int {
        guard wrapEnabled, let wrap = wrapLayout else { return Int(view.caret_row) }
        let vr = brd_wrap_cell_to_visual(wrap, doc, view.caret_row,
                                         wrapCaretCell, affinity)
        return vr > UInt64(Int.max) ? Int.max : Int(vr)
    }

    var wrapScanPending: Bool { brd_edit_wrap_scan_pending(core) }

    func wrapRow(_ visualRow: Int) -> BrdWrapRow? {
        guard wrapEnabled, let wrap = wrapLayout else { return nil }
        var wr = BrdWrapRow()
        guard brd_wrap_visual_to_row(wrap, doc, Int64(visualRow), &wr) else {
            return nil
        }
        return wr
    }

    var vspaceEnabled: Bool { view.vspace }

    /* The core drops the virtual cell on the way out and clamps the
     * scroll; the caller's finishCaret then reveals the new caret. */
    func setVspace(_ on: Bool) {
        var vp = coreViewportNow()
        brd_edit_set_vspace(core, on, &vp)
    }

    /* A tab-size change rewrites the document cells; restore the cell-first
     * caret and goal mirroring win_edit_set_tab_size. */
    func repairAfterTabChange() {
        var v = view
        if v.sel_mode == BRD_SEL_BLOCK && v.caret_cell >= 0 {
            if let col = colOfCellWrapped(row: v.caret_row,
                                          cell: UInt32(v.caret_cell)) {
                v.caret_col = Int32(col)
            }
        } else if v.caret_cell >= 0 {
            if let cells = lineCellsBounded(v.caret_row),
               v.caret_cell > cells {
                v.caret_voff = v.caret_cell - cells
            } else {
                brd_edit_set_caret(core, v.caret_row, v.caret_col, false)
                v = view
            }
        }
        view = v
        if v.caret_cell >= 0 || lineCellsBounded(v.caret_row) != nil {
            brd_edit_goal_sync(core)
        }
    }

    /* MARK: - View persistence */

    /* The MRU/recovery block: caret, cell projection, scroll and, when
     * the caller passes the file's save options, the raw-source anchor.
     * Under wrap the core stores the logical line of the top row. */
    func capturePersist(diskOpts: BrdSaveOpts? = nil) -> BrdViewPersist? {
        var p = BrdViewPersist()
        let ok: Bool
        if var opts = diskOpts {
            ok = brd_edit_capture_persist(core, &opts, &p)
        } else {
            ok = brd_edit_capture_persist(core, nil, &p)
        }
        return ok ? p : nil
    }

    /* Restore a saved view against the pane geometry (the caller syncs
     * the wrap layout first): the source anchor wins, else the virtual
     * cell or the byte caret; under wrap the caret pins the viewport. */
    func restorePersist(_ source: BrdViewPersist) {
        var p = source
        var vp = wrapViewport(rows: max(1, viewportRows),
                              cells: max(1, viewportCells))
        _ = brd_edit_restore_persist(core, &p, &vp)
    }

    /* Reload capture: the raw-source anchor survives a re-decode and is
     * the win oracle for "same place in the file". A failed capture falls
     * back to the plain persist (logic row/byte caret). */
    func captureReloadView(diskOpts: BrdSaveOpts? = nil) -> BrdViewPersist? {
        var p = BrdViewPersist()
        var sticky = false
        let ok: Bool
        if var opts = diskOpts {
            ok = brd_edit_capture_reload(core, &opts, &p, &sticky)
        } else {
            ok = brd_edit_capture_reload(core, nil, &p, &sticky)
        }
        guard ok else { return capturePersist(diskOpts: diskOpts) }
        return p
    }

    /* Restore after a doc reload. The viewport is the wrap-layout floor
     * (win_edit_wrap_viewport), not the reveal floor + 1; the caller runs
     * syncWrap first so the layout is valid for the new document. */
    func restoreReloadView(_ source: BrdViewPersist) {
        var p = source
        var vp = wrapViewport(rows: max(1, viewportRows),
                              cells: max(1, viewportCells))
        brd_edit_restore_reload(core, &p, &vp)
    }
}
