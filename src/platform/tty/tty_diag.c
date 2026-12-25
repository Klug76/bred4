#include "tty_diag.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

static FILE *g_out;
static FILE *g_err;

void tty_diag_set_streams(FILE *out, FILE *err)
{
    g_out = out;
    g_err = err;
}

static bool utf8_scalar(const uint8_t *p, size_t avail, size_t *adv,
                        uint32_t *cp)
{
    uint8_t b = p[0];
    if (b < 0x80u) {
        *cp = b;
        *adv = 1;
        return true;
    }
    uint32_t need, min, v;
    if (b >= 0xC2u && b <= 0xDFu) {
        need = 1;
        v = b & 0x1Fu;
        min = 0x80u;
    } else if (b >= 0xE0u && b <= 0xEFu) {
        need = 2;
        v = b & 0x0Fu;
        min = 0x800u;
    } else if (b >= 0xF0u && b <= 0xF4u) {
        need = 3;
        v = b & 0x07u;
        min = 0x10000u;
    } else {
        return false;
    }
    if (avail < need + 1) return false;
    for (uint32_t k = 1; k <= need; k++) {
        uint8_t c = p[k];
        if ((c & 0xC0u) != 0x80u) return false;
        v = (v << 6) | (uint32_t)(c & 0x3Fu);
    }
    if (v < min || v > 0x10FFFFu || (v >= 0xD800u && v <= 0xDFFFu))
        return false;
    *cp = v;
    *adv = need + 1;
    return true;
}

size_t tty_diag_sanitize(const uint8_t *in, size_t len, uint8_t *out,
                         size_t cap)
{
    static const char hex[] = "0123456789abcdef";
    if (!out || cap == 0) return 0;
    size_t w = 0;
    size_t i = 0;
    while (i < len) {
        uint8_t b = in[i];
        if (b == '\n') {
            if (w + 1 < cap) out[w] = b;
            w++;
            i++;
            continue;
        }
        if (b >= 0x20u && b < 0x7Fu) {
            if (w + 1 < cap) out[w] = b;
            w++;
            i++;
            continue;
        }
        if (b >= 0x80u) {
            size_t adv = 0;
            uint32_t cp = 0;
            if (utf8_scalar(in + i, len - i, &adv, &cp) && cp >= 0xA0u) {
                if (w + adv < cap)
                    memcpy(out + w, in + i, adv);
                w += adv;
                i += adv;
                continue;
            }
        }
        if (w + 4 < cap) {
            out[w] = '\\';
            out[w + 1] = 'x';
            out[w + 2] = (uint8_t)hex[(b >> 4) & 0x0Fu];
            out[w + 3] = (uint8_t)hex[b & 0x0Fu];
        }
        w += 4;
        i++;
    }
    if (w < cap) out[w] = 0;
    else out[cap - 1] = 0;
    return w;
}

static void diag_vemit(FILE *stream, const char *fmt, va_list ap)
{
    if (!stream) stream = stdout;
    if (!fmt) return;
    va_list cp;
    va_copy(cp, ap);
    int need = vsnprintf(NULL, 0, fmt, cp);
    va_end(cp);
    if (need < 0) return;
    size_t n = (size_t)need;
    if (n > ((size_t)-1 - 1) / 4) return;
    uint8_t *raw = (uint8_t *)malloc(n + 1);
    uint8_t *clean = (uint8_t *)malloc(n * 4 + 1);
    if (!raw || !clean) {
        free(raw);
        free(clean);
        return;
    }
    va_copy(cp, ap);
    vsnprintf((char *)raw, n + 1, fmt, cp);
    va_end(cp);
    size_t w = tty_diag_sanitize(raw, n, clean, n * 4 + 1);
    if (w) fwrite(clean, 1, w, stream);
    free(clean);
    free(raw);
}

void tty_diag_printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    diag_vemit(g_out ? g_out : stdout, fmt, ap);
    va_end(ap);
}

void tty_diag_eprintf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    diag_vemit(g_err ? g_err : stderr, fmt, ap);
    va_end(ap);
}
