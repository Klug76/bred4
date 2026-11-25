import Bred4Core
import Foundation

extension EditState {
    /* MARK: - Zero-width axis */

    var isBlockAxis: Bool { blockIsAxis() }
    var hasBlockSelection: Bool { blockActive }

    func axisRowInsertSpan(row: Int32, cell: Int32,
                                   payload: [UInt8]) -> BlockSpan? {
        let known = lineCellsBounded(row)
        let lineLen = brd_doc_line_len(doc, row)
        if let cells = known, cell >= cells {
            var nb = blockSpaces(cell - cells)
            nb.append(contentsOf: payload)
            return BlockSpan(row: row, col: lineLen, oldLen: 0, newBytes: nb)
        }

        var cl = BrdGridCluster()
        if brd_grid_cluster_at_cell(doc, row, cell, &cl) {
            let first = Int32(cl.first_cell)
            let end = first + Int32(cl.cells)
            if cl.kind == UInt8(BRD_CLUSTER_TAB) && cell > first && cell < end {
                var nb = blockSpaces(cell - first)
                nb.append(contentsOf: payload)
                nb.append(contentsOf: blockSpaces(end - cell))
                return BlockSpan(row: row, col: cl.byte_off,
                                 oldLen: cl.byte_len, newBytes: nb)
            }
            let col: UInt32
            if cell <= first {
                col = cl.byte_off
            } else if cell >= end {
                col = cl.byte_off + cl.byte_len
            } else {
                col = 2 * (cell - first) < Int32(cl.cells)
                    ? cl.byte_off : cl.byte_off + cl.byte_len
            }
            return BlockSpan(row: row, col: col, oldLen: 0,
                             newBytes: payload)
        }
        return BlockSpan(row: row, col: blockColOfCell(row: row, cell: cell),
                         oldLen: 0, newBytes: payload)
    }

    func axisApply(_ spans: [BlockSpan], ends: [Int32]) -> Bool {
        guard !spans.isEmpty else { return false }
        let r0 = view.blk_r0
        let r1 = view.blk_r1
        let activeRow = min(max(view.caret_row, r0), r1)
        let active = Int(activeRow - r0)
        let activeEnd = ends[active]
        let same = ends.allSatisfy { $0 == activeEnd }

        openGroup()
        guard applySpansRaw(spans) else {
            closeReplaceGroup()
            return false
        }
        brd_view_clear_selection(&core.pointee.view)
        if same {
            brd_view_set_block(&core.pointee.view, r0, activeEnd, r1, activeEnd)
            blockStarted = true
            blockAnchorCell = activeEnd
            _ = setCaretCell(row: activeRow, cell: activeEnd,
                             byteCol: Int32(blockColOfCell(row: activeRow,
                                                           cell: activeEnd)),
                             updateGoal: true, forceCell: true)
        } else {
            blockStarted = false
            setCaret(row: activeRow,
                     col: blockColOfCell(row: activeRow, cell: activeEnd),
                     updateGoal: true)
        }
        closeReplaceGroup()
        var post = captureSnapshot()
        brd_doc_group_post_sel(doc, &post)
        return true
    }
}
