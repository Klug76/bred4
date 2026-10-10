#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "brd_doc.h"

/*
 * brd_view.h — snapshot of one pane's state. The pane (Bred4EditCtrl)
 * owns a BrdView and hands it to the renderer; sibling panes of the
 * same document each carry their own view.
 */

typedef struct {
    BrdDoc *doc;           /* borrowed */
    int32_t h_scroll;      /* cells                                     */
    int32_t v_scroll;      /* logical rows                              */
    int32_t caret_row;
    int32_t caret_col;     /* byte offset in the line                   */
    bool    show_invisibles;
} BrdView;