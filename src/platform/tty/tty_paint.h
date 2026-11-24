#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/*
 * tty_paint.h — cell back-buffer + diff → SGR byte stream. The terminal
 * is never touched here: tests snapshot the emitted bytes, T3 writes
 * them to the tty. Cells carry what the caller built from the core
 * pipeline (the core owns East-Asian widths); a wide glyph occupies two
 * cells, the second is a continuation (cp 0, width 0) the painter skips.
 *
 * seq/seq_hash (T3.1): a cell may carry the whole cluster's bytes
 * (base + combining marks, ZWJ chains) to emit verbatim — control
 * codepoints are never part of it (tty_paint_cp_safe); the terminal
 * never advances the layout, every run starts at an explicit CUP. The
 * bytes are borrowed from the caller's frame buffer and are only read
 * during the diff emit; prev-frame copies keep a stale pointer that is
 * never dereferenced (cell_eq compares seq_len + seq_hash).
 */

#define BRD_TTY_COLOR_DEFAULT 0xFFFFFFFFu

#define BRD_TTY_CF_BOLD      0x01u
#define BRD_TTY_CF_DIM       0x02u
#define BRD_TTY_CF_ITALIC    0x04u
#define BRD_TTY_CF_UNDERLINE 0x08u
#define BRD_TTY_CF_REVERSE   0x10u

typedef struct {
    uint32_t cp;        /* UCS-4; 0 = blank */
    uint32_t fg, bg;    /* BRD_TTY_COLOR_DEFAULT = terminal default */
    uint8_t  flags;     /* BRD_TTY_CF_* */
    uint8_t  width;     /* 1, 2 or 0 (continuation half) */
    const uint8_t *seq; /* cluster bytes to emit verbatim; NULL = utf8(cp) */
    uint8_t  seq_len;
    uint64_t seq_hash;  /* FNV-1a 64 of the seq bytes; the diff identity */
} BrdTtyCell;

typedef struct {
    int32_t     rows, cols;
    BrdTtyCell *cells;  /* rows*cols */
} BrdTtyScreen;

/* Growable byte buffer the diff writes into. */
typedef struct {
    uint8_t *p;
    size_t   len, cap;
} BrdTtyOut;

void tty_screen_init(BrdTtyScreen *s);
bool tty_screen_resize(BrdTtyScreen *s, int32_t rows, int32_t cols);
void tty_screen_close(BrdTtyScreen *s);
BrdTtyCell *tty_screen_at(BrdTtyScreen *s, int32_t row, int32_t col);

/* false for C0, DEL and C1: a terminal executes those instead of drawing
 * them, so no cell may put one into the stream. */
bool tty_paint_cp_safe(uint32_t cp);

void tty_out_init(BrdTtyOut *o);
void tty_out_close(BrdTtyOut *o);
void tty_out_clear(BrdTtyOut *o);

/* Where the terminal cursor and SGR state sit across diffs: T3 owns the
 * struct, the painter updates it after every emit. A fresh (init) state
 * forces a CUP + SGR on the first run. color256 quantizes truecolor
 * fg/bg into xterm-256 SGR (38;5;n) — for terminals without 24-bit
 * color; the cell keeps its RGB either way. */
typedef struct {
    int32_t  crow, ccol;
    bool     have_pos;
    uint32_t fg, bg;        /* BRD_TTY_COLOR_DEFAULT = terminal default */
    uint8_t  flags;
    bool     have_attr;
    bool     color256;
} BrdTtyPaintState;

void tty_paint_state_init(BrdTtyPaintState *st);
void tty_paint_set_color256(BrdTtyPaintState *st, bool on);

/* Diff cur against prev: the minimal CUP/SGR/text byte stream that turns
 * prev into cur. After the call prev holds a copy of cur (so the next
 * diff is incremental) and st reflects the terminal cursor/SGR state. A
 * size change falls back to a full repaint. */
void tty_paint_diff(const BrdTtyScreen *cur, BrdTtyScreen *prev,
                    BrdTtyPaintState *st, BrdTtyOut *out);
