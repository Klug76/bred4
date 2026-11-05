#pragma once
#include <windows.h>
#include <stdbool.h>

typedef struct {
    RECT panes[2];
    RECT divider;
} WinSplitLayout;

/* Fills pane and divider rectangles; false when split is off. */
bool win_main_split_rects(int client_w, int client_h,
                          int toolbar_h, int status_h,
                          WinSplitLayout *out);

bool win_main_split_hit(int y);
bool win_main_split_drag_begin(int y);

/* Moves the preview line; panes are relaid out only on drag end. */
void win_main_split_drag_move(int y);

/* Returns true when the ratio changed during the drag. `relayout` applies
 * the final ratio if the deferred pass did not already do it. */
bool win_main_split_drag_end(bool relayout);
bool win_main_split_dragging(void);
