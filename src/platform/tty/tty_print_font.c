#include <stddef.h>
#include <string.h>

#include "platform/tty/tty_print_font.h"

enum {
    k_head = 54,
    k_hhea = 36,
    k_maxp = 6
};

static uint16_t rd16(const uint8_t *d, uint32_t o)
{
    return (uint16_t)((uint16_t)d[o] << 8 | d[o + 1]);
}

static int16_t rds16(const uint8_t *d, uint32_t o)
{
    return (int16_t)rd16(d, o);
}

static uint32_t rd32(const uint8_t *d, uint32_t o)
{
    return (uint32_t)d[o] << 24 | (uint32_t)d[o + 1] << 16
         | (uint32_t)d[o + 2] << 8 | d[o + 3];
}

static bool table(const uint8_t *d, uint32_t len, uint16_t count,
                  const char *tag, uint32_t *off, uint32_t *tlen)
{
    for (uint16_t i = 0; i < count; i++) {
        uint32_t e = 12u + 16u * i;
        if (memcmp(d + e, tag, 4) != 0)
            continue;
        uint32_t o = rd32(d, e + 8);
        uint32_t n = rd32(d, e + 12);
        if (o > len || n > len - o)
            return false;
        *off = o;
        *tlen = n;
        return true;
    }
    return false;
}

/* Accepts a format 4 or 12 subtable; 12 wins when both exist. */
static bool cmap_pick(const uint8_t *d, uint32_t len, uint32_t cmap,
                      uint32_t cmap_len, uint32_t *sub, uint16_t *fmt)
{
    uint16_t n = rd16(d, cmap + 2);
    if (4u + 8u * n > cmap_len)
        return false;
    uint32_t best4 = 0, best12 = 0;
    for (uint16_t i = 0; i < n; i++) {
        uint32_t e = cmap + 4u + 8u * i;
        uint16_t pid = rd16(d, e);
        uint16_t eid = rd16(d, e + 2);
        uint32_t off = rd32(d, e + 4);
        if (off + 2 > cmap_len)
            continue;
        uint16_t f = rd16(d, cmap + off);
        bool unicode = pid == 0 || (pid == 3 && (eid == 1 || eid == 10));
        if (!unicode)
            continue;
        if (f == 12)
            best12 = off;
        else if (f == 4 && best4 == 0)
            best4 = off;
    }
    if (best12) {
        uint32_t o = cmap + best12;
        uint32_t groups = rd32(d, o + 12);
        if (o + 16u > cmap + cmap_len || groups > (cmap_len - (o + 16 - cmap)) / 12)
            return false;
        *sub = o;
        *fmt = 12;
        return true;
    }
    if (best4) {
        uint32_t o = cmap + best4;
        if (best4 + 14 > cmap_len)
            return false;
        uint32_t seg2 = rd16(d, o + 6);
        uint32_t end = o + 14;
        uint32_t start = end + seg2 + 2;
        uint32_t delta = start + seg2;
        uint32_t range = delta + seg2;
        if (range + seg2 > cmap + cmap_len)
            return false;
        *sub = o;
        *fmt = 4;
        return true;
    }
    (void)len;
    return false;
}

bool tty_print_font_init(TtyPrintFont *f, const uint8_t *data, uint32_t len)
{
    memset(f, 0, sizeof *f);
    if (!data || len < 12)
        return false;
    uint32_t sfnt = rd32(data, 0);
    if (sfnt != 0x00010000u && sfnt != 0x74727565u)
        return false;
    uint16_t count = rd16(data, 4);
    if (count == 0 || 12u + 16u * count > len)
        return false;

    uint32_t head, head_len, hhea, hhea_len, maxp, maxp_len;
    uint32_t hmtx, hmtx_len, cmap, cmap_len;
    if (!table(data, len, count, "head", &head, &head_len) || head_len < k_head)
        return false;
    if (!table(data, len, count, "hhea", &hhea, &hhea_len) || hhea_len < k_hhea)
        return false;
    if (!table(data, len, count, "maxp", &maxp, &maxp_len) || maxp_len < k_maxp)
        return false;
    if (!table(data, len, count, "hmtx", &hmtx, &hmtx_len))
        return false;
    if (!table(data, len, count, "cmap", &cmap, &cmap_len) || cmap_len < 4)
        return false;

    uint16_t units = rd16(data, head + 18);
    uint16_t glyphs = rd16(data, maxp + 4);
    uint16_t metrics = rd16(data, hhea + 34);
    if (units == 0 || glyphs == 0 || metrics == 0 || metrics > glyphs)
        return false;
    uint32_t hmtx_need = (uint32_t)metrics * 4u
                       + (uint32_t)(glyphs - metrics) * 2u;
    if (hmtx_len < hmtx_need)
        return false;

    uint32_t sub;
    uint16_t fmt;
    if (!cmap_pick(data, len, cmap, cmap_len, &sub, &fmt))
        return false;

    f->data = data;
    f->len = len;
    f->hmtx_off = hmtx;
    f->cmap_sub = sub;
    f->cmap_end = cmap + cmap_len;
    f->cmap_fmt = fmt;
    f->units_per_em = units;
    f->ascent = rds16(data, hhea + 4);
    f->descent = rds16(data, hhea + 6);
    f->x_min = rds16(data, head + 36);
    f->y_min = rds16(data, head + 38);
    f->x_max = rds16(data, head + 40);
    f->y_max = rds16(data, head + 42);
    f->num_glyphs = glyphs;
    f->num_h_metrics = metrics;
    f->advance_max = rd16(data, hhea + 10);
    return true;
}

static uint16_t gid4(const TtyPrintFont *f, uint32_t cp)
{
    const uint8_t *d = f->data;
    uint32_t o = f->cmap_sub;
    uint16_t seg2 = rd16(d, o + 6);
    uint16_t segs = (uint16_t)(seg2 / 2);
    uint32_t end = o + 14;
    uint32_t start = end + seg2 + 2;
    uint32_t delta = start + seg2;
    uint32_t range = delta + seg2;
    int32_t lo = 0, hi = (int32_t)segs - 1;
    while (lo <= hi) {
        int32_t mid = (lo + hi) / 2;
        if (cp <= rd16(d, end + 2u * (uint32_t)mid))
            hi = mid - 1;
        else
            lo = mid + 1;
    }
    if (lo >= (int32_t)segs)
        return 0;
    uint16_t first = rd16(d, start + 2u * lo);
    if (cp < first)
        return 0;
    int16_t delta_v = rds16(d, delta + 2u * lo);
    uint16_t ro = rd16(d, range + 2u * lo);
    uint16_t g;
    if (ro == 0) {
        g = (uint16_t)((cp + (uint16_t)delta_v) & 0xFFFFu);
    } else {
        uint64_t off = (uint64_t)range + 2u * lo + ro + 2u * (cp - first);
        if (off + 2u > f->cmap_end)
            return 0;
        g = rd16(d, (uint32_t)off);
        if (g)
            g = (uint16_t)((g + (uint16_t)delta_v) & 0xFFFFu);
    }
    return g;
}

static uint16_t gid12(const TtyPrintFont *f, uint32_t cp)
{
    const uint8_t *d = f->data;
    uint32_t o = f->cmap_sub;
    uint32_t groups = rd32(d, o + 12);
    uint32_t lo = 0, hi = groups - 1;
    while (lo <= hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        uint32_t g = o + 16 + 12 * mid;
        uint32_t first = rd32(d, g);
        uint32_t last = rd32(d, g + 4);
        if (cp < first)
            hi = mid - 1;
        else if (cp > last)
            lo = mid + 1;
        else
            return (uint16_t)(rd32(d, g + 8) + (cp - first));
    }
    return 0;
}

uint16_t tty_print_font_gid(const TtyPrintFont *f, uint32_t cp)
{
    if (f->cmap_fmt == 12)
        return gid12(f, cp);
    if (cp > 0xFFFFu)
        return 0;
    return gid4(f, cp);
}

uint16_t tty_print_font_advance(const TtyPrintFont *f, uint16_t gid)
{
    uint16_t idx = gid < f->num_h_metrics ? gid
                 : (uint16_t)(f->num_h_metrics - 1);
    return rd16(f->data, f->hmtx_off + 4u * idx);
}
