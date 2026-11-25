import Bred4Core
import Foundation

extension EditState {
    /* MARK: - Editing */

    /* Typed text arrives as UTF-8: the core turns CR/CRLF/LF into Enter,
     * Tab into the tab command, drops the rest of the C0 range and types
     * the remaining codepoints one by one. BLOCK typing stays on the block
     * engine until the block slice. */
    @discardableResult
    func insertText(_ text: String) -> Bool {
        if view.sel_mode == BRD_SEL_BLOCK { return insertBlockText(text) }
        let bytes = Array(text.utf8)
        guard !bytes.isEmpty else { return false }
        let version = doc.pointee.content_version

        /* The core types a chunk codepoint by codepoint: a selection
         * replace and consecutive overwrite steps would each become their
         * own record. The platform commits the chunk as one undo record,
         * like the replaced-selection and overwrite paths always did. */
        let grouped = (view.has_selection || view.overwrite)
            && text.unicodeScalars.count > 1 && hasActionableScalar(text)
        if grouped {
            /* A range group, like the core's own replace transactions:
             * the undo net record then covers every touched row. */
            var pre = captureSnapshot()
            brd_doc_begin_group_range(doc,
                                      view.has_selection ? view.sel_row0
                                                         : view.caret_row,
                                      view.has_selection ? view.sel_col0
                                                         : view.caret_col,
                                      view.has_selection ? view.sel_row1
                                                         : view.caret_row,
                                      view.has_selection ? view.sel_col1
                                                         : view.caret_col,
                                      true, &pre)
        }
        var vp = coreViewportNow()
        _ = bytes.withUnsafeBufferPointer {
            brd_edit_text(core, $0.baseAddress, UInt32($0.count), nowUs(), &vp)
        }
        if grouped { brd_doc_end_group(doc) }
        /* A partially applied chunk (an edit landed, the next one failed)
         * is still a change: the version, not the command result, is the
         * authoritative "content moved" flag. */
        return doc.pointee.content_version != version
    }

    private func hasActionableScalar(_ text: String) -> Bool {
        text.unicodeScalars.contains {
            $0.value == 0x09 || $0.value == 0x0A || $0.value == 0x0D
                || ($0.value >= 0x20 && $0.value != 0x7F)
        }
    }

    private func insertBlockText(_ text: String) -> Bool {
        var changed = false
        var chunk = String.UnicodeScalarView()
        var lastWasCR = false

        func flush() -> Bool {
            guard !chunk.isEmpty else { return false }
            let piece = Array(String(chunk).utf8)
            chunk.removeAll(keepingCapacity: true)
            return blockInsert(piece)
        }

        for scalar in text.unicodeScalars {
            if scalar.value == 0x0A && lastWasCR {
                lastWasCR = false
                continue
            }
            lastWasCR = scalar.value == 0x0D
            switch scalar.value {
            case 0x0A, 0x0D:
                changed = flush() || changed
                changed = insertNewline() || changed
            case 0x09:
                changed = flush() || changed
                changed = insertTab() || changed
            case 0x00...0x1F, 0x7F:
                continue
            default:
                chunk.append(scalar)
            }
        }
        changed = flush() || changed
        return changed
    }

    @discardableResult
    func insertNewline() -> Bool {
        if blockIsAxis() { return axisEnter() }
        if view.sel_mode == BRD_SEL_BLOCK { dropBlock() }
        var vp = coreViewportNow()
        return brd_edit_enter(core, nowUs(), &vp)
    }

    @discardableResult
    func insertTab(outdent: Bool = false) -> Bool {
        if view.sel_mode == BRD_SEL_BLOCK { return insertBlockTab(outdent) }
        let version = doc.pointee.content_version
        var vp = coreViewportNow()
        _ = brd_edit_tab(core, outdent, nowUs(), &vp)
        return doc.pointee.content_version != version
    }

    private func insertBlockTab(_ outdent: Bool) -> Bool {
        if view.blk_c0 == 0 && blockRowsInIndentZone() {
            return blockIndentZone(outdent)
        }
        if outdent { return blockOutdentLeft() }
        let c0 = view.blk_c0
        let tab = max(1, Int(tabSize))
        let stop = (Int(c0) / tab + 1) * tab
        return blockInsert(blockSpaces(Int32(stop - Int(c0))))
    }

    @discardableResult
    func backspace() -> Bool {
        if blockIsAxis() { return axisBackspace() }
        if view.has_selection { return deleteSelection() }
        var vp = coreViewportNow()
        return brd_edit_cmd(core, BRD_EDIT_CMD_DELETE_BACK, nowUs(), &vp)
    }

    @discardableResult
    func deleteForward() -> Bool {
        if blockIsAxis() { return axisDelete() }
        if view.has_selection { return deleteSelection() }
        var vp = coreViewportNow()
        return brd_edit_cmd(core, BRD_EDIT_CMD_DELETE_FWD, nowUs(), &vp)
    }

    @discardableResult
    func deleteSelection() -> Bool {
        if view.sel_mode == BRD_SEL_BLOCK { return blockDelete() }
        guard view.has_selection else { return false }
        var vp = coreViewportNow()
        return brd_edit_cmd(core, BRD_EDIT_CMD_DELETE_BACK, nowUs(), &vp)
    }

    /* Option+Delete / Option+Fn+Delete: the core deletes what one
     * word-move press crosses (Win32 Ctrl+Delete parity). */
    @discardableResult
    func deleteWordBackward() -> Bool {
        var vp = coreViewportNow()
        return brd_edit_cmd(core, BRD_EDIT_CMD_DELETE_WORD_BACK, nowUs(), &vp)
    }

    @discardableResult
    func deleteWordForward() -> Bool {
        var vp = coreViewportNow()
        return brd_edit_cmd(core, BRD_EDIT_CMD_DELETE_WORD_FWD, nowUs(), &vp)
    }

    /* Esc: drop a stream selection or the block/axis mode. */
    @discardableResult
    func clearSelection() -> Bool {
        if view.sel_mode == BRD_SEL_BLOCK {
            dropBlock()
            return true
        }
        guard view.has_selection else { return false }
        blockStarted = false
        var vp = coreViewportNow()
        return brd_edit_move(core, BRD_EDIT_MOVE_CLEAR_SELECTION, false,
                             nowUs(), &vp)
    }

    /* MARK: - Find / replace */

    var documentPointer: UnsafeMutablePointer<BrdDoc> { doc }

    /* Put the caret on the far edge of a find hit and select the match;
     * backward search keeps the caret at its start. A multi-line pattern
     * yields a span across rows. */
    func selectMatch(row: Int32, col: UInt32, endRow: Int32, endCol: UInt32,
                     backward: Bool) {
        blockStarted = false
        let lastRow = max(0, lineCount - 1)
        let startRow = min(max(0, row), lastRow)
        let stopRow = min(max(startRow, endRow), lastRow)
        let start = min(col, brd_doc_line_len(doc, startRow))
        let stop = min(endCol, brd_doc_line_len(doc, stopRow))
        anchorRow = backward ? stopRow : startRow
        anchorCol = Int32(backward ? stop : start)
        view.caret_affinity = 0
        setCaret(row: backward ? startRow : stopRow,
                 col: backward ? start : stop, updateGoal: true)
        brd_view_set_stream(&core.pointee.view, startRow, Int32(start),
                            stopRow, Int32(stop))
    }

    /* F8/Shift+F8: put the selection on the span reported by brd_diag_next
     * and leave the caret at its end, like the Win32 search command. */
    @discardableResult
    func goToDiagnostic(backward: Bool) -> BrdDiagSpan? {
        var span = BrdDiagSpan()
        let dir: Int32 = backward ? -1 : 1
        guard brd_diag_next(doc, view.caret_row,
                            UInt32(max(0, view.caret_col)), dir, &span)
        else { return nil }
        dropBlock()
        brd_view_clear_selection(&core.pointee.view)
        let row = Int32(span.row)
        let len = brd_doc_line_len(doc, row)
        let start = min(span.start, len)
        var end = span.end > start ? span.end : start + 1
        if end > len { end = len }
        anchorRow = row
        anchorCol = Int32(start)
        view.caret_affinity = 0
        setCaret(row: row, col: UInt32(end), updateGoal: true)
        brd_view_set_stream(&core.pointee.view, row, Int32(start), row, Int32(end))
        return span
    }

    /* One same-line replacement as its own history entry. The caret lands
     * after the replacement so the next search advances. */
    @discardableResult
    func replaceSpan(row: Int32, col: UInt32, oldLen: UInt32,
                     newBytes: [UInt8]) -> Bool {
        var span = BrdReplaceSpan()
        span.row = row
        span.col = col
        span.old_len = oldLen
        span.new_len = UInt32(newBytes.count)
        var ei = BrdEditInfo()
        let ok = newBytes.withUnsafeBufferPointer { bp in
            span.new_bytes = bp.baseAddress
            return brd_doc_replace_spans(doc, &span, 1,
                                          view.caret_row, view.caret_col, &ei)
        }
        guard ok else { return false }
        view.caret_affinity = 0
        setCaret(row: row, col: col + UInt32(newBytes.count), updateGoal: true)
        brd_view_clear_selection(&core.pointee.view)
        noteEdit(ei)
        return true
    }

    /* Replace-all is one history entry; map this pane's caret and
     * selection through it before notifying the siblings. A replacement
     * with a line break goes through the block path (runs of rows). */
    @discardableResult
    func replaceMatches(_ matches: [BrdFindMatch], newBytes: [UInt8]) -> Bool {
        guard !matches.isEmpty else { return false }
        let multiline = newBytes.contains(0x0A)
        var ei = BrdEditInfo()
        let ok = matches.withUnsafeBufferPointer { mp in
            newBytes.withUnsafeBufferPointer { bp in
                if multiline {
                    return brd_doc_replace_block(doc, mp.baseAddress,
                                                 Int32(mp.count),
                                                 bp.baseAddress,
                                                 UInt32(bp.count),
                                                 view.caret_row, view.caret_col,
                                                 &ei)
                }
                return brd_doc_replace_matches(doc, mp.baseAddress,
                                               Int32(mp.count),
                                               bp.baseAddress,
                                               UInt32(bp.count),
                                               view.caret_row, view.caret_col,
                                               &ei)
            }
        }
        guard ok else { return false }
        var step = ei
        brd_view_apply_edit(&core.pointee.view, &step)
        brd_view_apply_edit_point(&core.pointee.view, &step, &anchorRow, &anchorCol)
        if view.sel_mode != BRD_SEL_BLOCK { blockStarted = false }
        view.caret_affinity = 0
        clampToDocument()
        noteEdit(ei)
        return true
    }
}
