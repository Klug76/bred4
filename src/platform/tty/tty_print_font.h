#pragma once
#include <stdint.h>
#include <stdbool.h>

/*
 * tty_print_font.h — minimal TrueType reader for the print pipeline.
 *
 * The PDF writer embeds the font as FontFile2 and the viewer renders the
 * outlines, so this module never parses glyf: it exposes the table
 * directory, head/hhea metrics, hmtx advances and the Unicode->glyph
 * map (cmap formats 4 and 12). Table extents and cmap glyph offsets are
 * bounds-checked; a font that fails validation is rejected as a whole.
 */

typedef struct {
    const uint8_t *data;
    uint32_t len;
    uint32_t hmtx_off;
    uint32_t cmap_sub;      /* selected cmap subtable offset */
    uint32_t cmap_end;      /* end of the cmap table (exclusive) */
    uint16_t cmap_fmt;      /* 4 or 12 */
    uint16_t units_per_em;
    int16_t  ascent;        /* hhea */
    int16_t  descent;       /* hhea, negative */
    int16_t  x_min, y_min, x_max, y_max;  /* head bbox, font units */
    uint16_t num_glyphs;
    uint16_t num_h_metrics;
    uint16_t advance_max;   /* hhea advanceWidthMax */
} TtyPrintFont;

/* Validates the sfnt and locates the required tables. False when the
 * data is not a TrueType font (OTTO/CFF is rejected) or malformed. */
bool tty_print_font_init(TtyPrintFont *f, const uint8_t *data, uint32_t len);

/* Glyph id for a code point; 0 (.notdef) when the font has no glyph. */
uint16_t tty_print_font_gid(const TtyPrintFont *f, uint32_t cp);

/* Advance width in font units (hmtx with the numberOfHMetrics tail). */
uint16_t tty_print_font_advance(const TtyPrintFont *f, uint16_t gid);
