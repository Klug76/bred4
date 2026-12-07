import Bred4Core
import Foundation

extension EditState {
    /* MARK: - Editing */

    /* Typed text arrives as UTF-8: the core turns CR/CRLF/LF into Enter,
     * Tab into the tab command, drops the rest of the C0 range and types
     * the remaining codepoints one by one. A BLOCK rectangle takes the
     * chunk as a whole (one insert per row), otherwise the first codepoint
     * would replace the rectangle and the rest would land as stream text. */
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
            /* A stream selection opens a range group (the undo net record
             * then covers every touched row). */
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
        _ = bytes.withUnsafeBufferPointer { buf in
            coreEdit {
                brd_edit_text(core, buf.baseAddress, UInt32(buf.count),
                              nowUs(), &vp)
            }
        }
        if grouped { brd_doc_end_group(doc) }
        /* A partially applied chunk (an edit landed, the next one failed)
         * is still a change: the version, not the command result, is the
         * authoritative "content moved" flag. */
        return doc.pointee.content_version != version
    }

    /* Chunk typing over a rectangle: plain runs go to the block engine as
     * one payload (all rows in one history record); a line break or a tab
     * inside the chunk is its own command, after which the block is gone
     * and the rest of the chunk types as stream text. */
    private func insertBlockText(_ text: String) -> Bool {
        let version = doc.pointee.content_version
        var chunk = [UInt8]()
        chunk.reserveCapacity(text.utf8.count)
        var lastWasCR = false
        let grouped = text.unicodeScalars.count > 1 && hasActionableScalar(text)
        if grouped {
            var pre = captureSnapshot()
            brd_doc_begin_group_pre(doc, &pre)
        }

        func flush() -> Bool {
            guard !chunk.isEmpty else { return false }
            defer { chunk.removeAll(keepingCapacity: true) }
            var vp = coreViewportNow()
            if view.sel_mode == BRD_SEL_BLOCK {
                return chunk.withUnsafeBufferPointer { buf in
                    coreEdit {
                        brd_edit_block_insert(core, buf.baseAddress,
                                              UInt32(buf.count), nowUs(), &vp)
                    }
                }
            }
            return chunk.withUnsafeBufferPointer { buf in
                coreEdit {
                    brd_edit_text(core, buf.baseAddress, UInt32(buf.count),
                                  nowUs(), &vp)
                }
            }
        }

        for scalar in text.unicodeScalars {
            if scalar.value == 0x0A && lastWasCR {
                lastWasCR = false
                continue
            }
            lastWasCR = scalar.value == 0x0D
            switch scalar.value {
            case 0x0A, 0x0D:
                _ = flush()
                _ = insertNewline()
            case 0x09:
                _ = flush()
                _ = insertTab()
            case 0x00...0x1F, 0x7F:
                continue
            default:
                chunk.append(contentsOf: String(scalar).utf8)
            }
        }
        _ = flush()
        if grouped { brd_doc_end_group(doc) }
        return doc.pointee.content_version != version
    }

    private func hasActionableScalar(_ text: String) -> Bool {
        text.unicodeScalars.contains {
            $0.value == 0x09 || $0.value == 0x0A || $0.value == 0x0D
                || ($0.value >= 0x20 && $0.value != 0x7F)
        }
    }

    @discardableResult
    func insertNewline() -> Bool {
        /* A rectangle is dropped by the platform so the active cell
         * survives under virtual space (the core drop clears it, and an
         * Enter inside a tab must split at the cell). The axis goes to
         * the core, which breaks every row itself. */
        if view.sel_mode == BRD_SEL_BLOCK && !isBlockAxis { dropBlock() }
        var vp = coreViewportNow()
        return coreEdit { brd_edit_enter(core, nowUs(), &vp) }
    }

    @discardableResult
    func insertTab(outdent: Bool = false) -> Bool {
        let version = doc.pointee.content_version
        var vp = coreViewportNow()
        _ = coreEdit { brd_edit_tab(core, outdent, nowUs(), &vp) }
        return doc.pointee.content_version != version
    }

    @discardableResult
    func backspace() -> Bool {
        let blockNoop = view.sel_mode == BRD_SEL_BLOCK
        let version = doc.pointee.content_version
        var vp = coreViewportNow()
        let ok = coreEdit {
            brd_edit_cmd(core, BRD_EDIT_CMD_DELETE_BACK, nowUs(), &vp)
        }
        if blockNoop && doc.pointee.content_version == version { return false }
        return ok
    }

    @discardableResult
    func deleteForward() -> Bool {
        let blockNoop = view.sel_mode == BRD_SEL_BLOCK
        let version = doc.pointee.content_version
        var vp = coreViewportNow()
        let ok = coreEdit {
            brd_edit_cmd(core, BRD_EDIT_CMD_DELETE_FWD, nowUs(), &vp)
        }
        if blockNoop && doc.pointee.content_version == version { return false }
        return ok
    }

    @discardableResult
    func deleteSelection() -> Bool {
        guard view.has_selection else { return false }
        let version = doc.pointee.content_version
        var vp = coreViewportNow()
        _ = coreEdit {
            brd_edit_cmd(core, BRD_EDIT_CMD_DELETE_BACK, nowUs(), &vp)
        }
        /* A BLOCK rectangle can cover only part of a wide glyph: the
         * command executes but nothing changes, and the old contract is
         * false for that no-op. */
        return doc.pointee.content_version != version
    }

    /* Option+Delete / Option+Fn+Delete: the core deletes what one
     * word-move press crosses (Win32 Ctrl+Delete parity). */
    @discardableResult
    func deleteWordBackward() -> Bool {
        var vp = coreViewportNow()
        return coreEdit {
            brd_edit_cmd(core, BRD_EDIT_CMD_DELETE_WORD_BACK, nowUs(), &vp)
        }
    }

    @discardableResult
    func deleteWordForward() -> Bool {
        var vp = coreViewportNow()
        return coreEdit {
            brd_edit_cmd(core, BRD_EDIT_CMD_DELETE_WORD_FWD, nowUs(), &vp)
        }
    }

    /* Esc: drop a stream selection or the block/axis mode. */
    @discardableResult
    func clearSelection() -> Bool {
        if view.sel_mode == BRD_SEL_BLOCK {
            dropBlock()
            return true
        }
        guard view.has_selection else { return false }
        var vp = coreViewportNow()
        return brd_edit_move(core, BRD_EDIT_MOVE_CLEAR_SELECTION, false,
                             nowUs(), &vp)
    }

    /* MARK: - Find / replace */

    /* F8/Shift+F8: the core finds the next diagnostic, drops BLOCK,
     * selects its span and reveals it (win parity). */
    @discardableResult
    func goToDiagnostic(backward: Bool) -> Bool {
        var vp = coreViewportNow()
        return coreEdit {
            brd_edit_cmd(core,
                         backward ? BRD_EDIT_CMD_PREV_ERROR
                                  : BRD_EDIT_CMD_NEXT_ERROR,
                         nowUs(), &vp)
        }
    }

    /* Search → Next/Previous Undecodable (win parity): false means there
     * is no escaped byte in that direction. */
    @discardableResult
    func goToUndecodable(backward: Bool) -> Bool {
        var vp = coreViewportNow()
        return coreEdit {
            brd_edit_cmd(core,
                         backward ? BRD_EDIT_CMD_PREV_UNDECODABLE
                                  : BRD_EDIT_CMD_NEXT_UNDECODABLE,
                         nowUs(), &vp)
        }
    }

    /* Edit → Convert Indentation / Trim Trailing Whitespace: one core
     * line-series command over the stream selection, BLOCK or the whole
     * document (win/tty parity). */
    @discardableResult
    func convertIndent(spaces: Bool) -> Bool {
        var vp = coreViewportNow()
        return coreEdit {
            brd_edit_cmd(core, spaces ? BRD_EDIT_CMD_CONVERT_SPACES
                                      : BRD_EDIT_CMD_CONVERT_TABS,
                         nowUs(), &vp)
        }
    }

    @discardableResult
    func trimTrailingWhitespace() -> Bool {
        var vp = coreViewportNow()
        return coreEdit {
            brd_edit_cmd(core, BRD_EDIT_CMD_TRIM_TRAILING, nowUs(), &vp)
        }
    }

    /* Ctrl+Y win parity: the caret line, or the rows a stream selection
     * touches, as one undo step; the last document line is only cleared. */
    @discardableResult
    func deleteLine() -> Bool {
        var vp = coreViewportNow()
        return coreEdit {
            brd_edit_cmd(core, BRD_EDIT_CMD_DELETE_LINE, nowUs(), &vp)
        }
    }

    /* Go to Line (win parity): 1-based and clamped; drops the selection
     * and BLOCK, puts the caret at byte column 0, reveals it and leaves
     * no undo record. */
    @discardableResult
    func goToLine(_ line: Int) -> Bool {
        guard doc.pointee.line_count > 0 else { return false }
        var vp = coreViewportNow()
        brd_edit_goto_line(core, Int32(clamping: line), nowUs(), &vp)
        return true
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
            return coreEdit {
                brd_doc_replace_spans(doc, &span, 1, view.caret_row,
                                      view.caret_col, &ei)
            }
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
                    return coreEdit {
                        brd_doc_replace_block(doc, mp.baseAddress,
                                              Int32(mp.count),
                                              bp.baseAddress,
                                              UInt32(bp.count),
                                              view.caret_row, view.caret_col,
                                              &ei)
                    }
                }
                return coreEdit {
                    brd_doc_replace_matches(doc, mp.baseAddress,
                                            Int32(mp.count),
                                            bp.baseAddress,
                                            UInt32(bp.count),
                                            view.caret_row, view.caret_col,
                                            &ei)
                }
            }
        }
        guard ok else { return false }
        var step = ei
        brd_view_apply_edit(&core.pointee.view, &step)
        brd_view_apply_edit_point(&core.pointee.view, &step, &anchorRow, &anchorCol)
        view.caret_affinity = 0
        noteEdit(ei)
        return true
    }
}
