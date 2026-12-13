/*
 * tests/test_edit_replay_spikes.c — hand-written replay cases for the ops
 * the git-derived corpus never reaches: block selection, explicit
 * UNDO/REDO, plain paste and column paste.
 *
 * Expected documents are computed by hand from the documented semantics,
 * not recorded from the engine, so the replay stays an independent oracle.
 */

#include <stddef.h>

#include "test_edit_replay_data.h"

/* A block delete removes the rectangle rows 0..1, columns [1, 2). */
static const EditReplayOp spike_block_delete_ops[] = {
    { REPLAY_SELECT_BLOCK, 0, 1, 1, 2, NULL },
    { REPLAY_DELETE_SEL,   0, 0, 0, 0, NULL },
};
static const EditReplayStep spike_block_delete_steps[] = {
    { spike_block_delete_ops, 2, "ac\ndf\nghi\n", "abc\ndef\nghi\n", 1 },
};

/* A block CUT keeps the column flag in the clip; pasting it back at the
 * cut corner restores the document exactly. */
static const EditReplayOp spike_column_cut_ops[] = {
    { REPLAY_SELECT_BLOCK, 0, 1, 1, 3, NULL },
    { REPLAY_CUT,          0, 0, 0, 0, NULL },
};
static const EditReplayOp spike_column_paste_ops[] = {
    { REPLAY_CARET,        0, 1, 0, 0, NULL },
    { REPLAY_PASTE_CLIP,   0, 0, 0, 0, NULL },
};
static const EditReplayStep spike_column_steps[] = {
    { spike_column_cut_ops,   2, "ad\neh\nijkl\n", "abcd\nefgh\nijkl\n", 1 },
    { spike_column_paste_ops, 2, "abcd\nefgh\nijkl\n", "ad\neh\nijkl\n", 1 },
};

/* Explicit undo and redo steps: each lands exactly on the neighbouring
 * revision of the insert. */
static const EditReplayOp spike_insert_ops[] = {
    { REPLAY_CARET,  0, 3, 0, 0, NULL },
    { REPLAY_INSERT, 0, 0, 0, 0, "!" },
};
static const EditReplayOp spike_undo_ops[] = {
    { REPLAY_UNDO, 0, 0, 0, 0, NULL },
};
static const EditReplayOp spike_redo_ops[] = {
    { REPLAY_REDO, 0, 0, 0, 0, NULL },
};
static const EditReplayStep spike_undo_steps[] = {
    { spike_insert_ops, 2, "one!\ntwo\n", "one\ntwo\n", 1 },
    { spike_undo_ops,   1, "one\ntwo\n",  "one!\ntwo\n", 0 },
    { spike_redo_ops,   1, "one!\ntwo\n", "one\ntwo\n",  0 },
};

/* A plain paste inserts the clip bytes literally: no indentation
 * conversion, and the EOLs come from the clip text. */
static const EditReplayOp spike_plain_paste_ops[] = {
    { REPLAY_CARET,       0, 1, 0, 0, NULL },
    { REPLAY_PASTE_PLAIN, 0, 0, 0, 0, " X\r\n\tY" },
};
static const EditReplayStep spike_plain_paste_steps[] = {
    { spike_plain_paste_ops, 2, "a X\r\n\tYa\r\nbb\r\n", "aa\r\nbb\r\n", 1 },
};

const EditReplayCase replay_spike_cases[] = {
    { "spike_block_delete", "abc\ndef\nghi\n",
      spike_block_delete_steps,
      (int)(sizeof spike_block_delete_steps / sizeof spike_block_delete_steps[0]) },
    { "spike_column_roundtrip", "abcd\nefgh\nijkl\n",
      spike_column_steps,
      (int)(sizeof spike_column_steps / sizeof spike_column_steps[0]) },
    { "spike_undo_redo", "one\ntwo\n",
      spike_undo_steps,
      (int)(sizeof spike_undo_steps / sizeof spike_undo_steps[0]) },
    { "spike_plain_paste", "aa\r\nbb\r\n",
      spike_plain_paste_steps,
      (int)(sizeof spike_plain_paste_steps / sizeof spike_plain_paste_steps[0]) },
};

const int replay_spike_case_count =
    (int)(sizeof replay_spike_cases / sizeof replay_spike_cases[0]);
