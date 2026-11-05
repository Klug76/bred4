#pragma once

/*
 * win_split.h — split-view ratio policy.
 *
 * The ratio is stored in permille of the available pane height (client
 * area minus toolbar, status bar and divider), so it survives resizes and
 * DPI changes. Values outside [MIN, MAX] are invalid and fall back to the
 * default; the layout additionally enforces a pixel minimum per pane.
 */

#define WIN_SPLIT_PERMILLE_DEFAULT 500
#define WIN_SPLIT_PERMILLE_MIN     50
#define WIN_SPLIT_PERMILLE_MAX     950

#define WIN_SPLIT_GRIP_DP     6
#define WIN_SPLIT_MIN_PANE_DP 40

int win_split_permille_or_default(int permille);
int win_split_permille_clamp(int permille);

/* Height of the upper pane for the available height (divider excluded). */
int win_split_half(int avail, int permille, int min_pane);

/* Inverse of win_split_half; rounds to the nearest permille. */
int win_split_permille_at_half(int avail, int half);
