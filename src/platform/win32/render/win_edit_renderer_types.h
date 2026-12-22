#pragma once
#include <windows.h>

/* Renderer-seam types shared by the vtable and its backends. This header
 * must stay free of D2D/DWrite declarations. */

/* One drawn glyph as the diagnostics rewrite places it. x is
 * window-relative px (the origin_x passed to draw subtracted); valid_* is
 * the slot the glyph belongs to: its component's cell run, or the whole
 * cluster span when the cluster has no component table. y is the sub-run's
 * own baseline. */
typedef struct {
    float   x, adv;
    float   valid_left, valid_right;
    float   y;
    UINT32  text_pos;
    UINT8   style;      /* syntax class as BrdGlyphCluster.style */
} BrdGlyphPos;

/* One visible diagnostic run of a row: window-relative px. */
typedef struct {
    float   x0, x1;
    float   y;          /* squiggle base line */
    float   amp, step, width;
    UINT32  row;
    UINT8   severity;
    UINT8   pad[3];
} BrdDiagRun;

/* One gutter diagnostic badge: window-relative px. */
typedef struct {
    float   x, y, w, h;
    UINT32  row;
    UINT8   severity;
    UINT8   pad[3];
} BrdGutterMark;
