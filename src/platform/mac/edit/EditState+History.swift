import Bred4Core
import Foundation

extension EditState {
    func openGroup() {
        guard !wasGroupOpen else { return }
        var pre = captureSnapshot()
        brd_doc_begin_group_pre(doc, &pre)
        wasGroupOpen = true
    }

    /* MARK: - Undo / redo */

    @discardableResult
    func undo() -> Bool {
        var vp = coreViewportNow()
        return coreEdit { brd_edit_cmd(core, BRD_EDIT_CMD_UNDO, nowUs(), &vp) }
    }

    @discardableResult
    func redo() -> Bool {
        var vp = coreViewportNow()
        return coreEdit { brd_edit_cmd(core, BRD_EDIT_CMD_REDO, nowUs(), &vp) }
    }

    /* Idle grouping: typing coalesces in the core history until the entry
     * is sealed (Windows arms the same 1.5 s timer on caret moves). */
    func sealUndo() {
        brd_doc_undo_seal(doc)
    }

    /* MARK: - Edit plumbing */

    func closeReplaceGroup() {
        guard wasGroupOpen else { return }
        brd_doc_end_group(doc)
        wasGroupOpen = false
    }

    func deleteSelectionRaw(_ ei: inout BrdEditInfo) -> Bool {
        let ok = coreEdit {
            brd_doc_delete_range(doc, view.sel_row0, view.sel_col0,
                                 view.sel_row1, view.sel_col1, &ei)
        }
        if ok {
            view.caret_row = view.sel_row0
            view.caret_col = view.sel_col0
            view.caret_cell = -1
            view.caret_voff = 0
            brd_view_clear_selection(&core.pointee.view)
            noteEdit(ei)
        }
        return ok
    }

    func noteEdit(_ ei: BrdEditInfo) {
        var edit = ei
        brd_edit_wrap_note(core, &edit)
        var step = ei
        step.next = nil
        withUnsafeMutablePointer(to: &step) { p in
            var note = BrdEditNote(steps: p, wrap: p)
            onDocNote?(&note)
        }
    }

    /* MARK: - Selection snapshots (undo/redo) */

    /* The core owns the snapshot layout: brd_doc_undo decodes the same
     * bytes, so every platform-recorded group stays restorable. */
    func captureSnapshot() -> BrdOpSelSnap {
        var snap = BrdOpSelSnap()
        brd_edit_sel_snap(core, &snap)
        return snap
    }
}
